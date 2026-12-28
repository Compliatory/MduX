#!/usr/bin/env python3
"""Exercise the real authenticated server, including production GPU previews."""
import base64
import copy
import concurrent.futures
import threading
import http.client
import hashlib
import json
import os
from pathlib import Path
import secrets
import socket
import time
import shutil
import struct
import subprocess
import sys
import tempfile

binary, repo, mode = sys.argv[1:4]
recipe = "recipes/screen/endoscope-monitor.toml"

def bits(value):
    return {"bits": struct.unpack("<I", struct.pack("<f", value))[0]}

with tempfile.TemporaryDirectory(prefix="mdux-preview-test-") as work:
    work = Path(work)
    token = secrets.token_hex(32)
    token_path = work / "token"
    token_path.write_text(token)
    # Copy input fixtures: the service must never change the working repository.
    root = work / "repo"
    # The catalog lists recipes alphabetically and these scenarios are written around the endoscope
    # monitor being the first, so the container-layout screen (#400) is left out of the copy.
    shutil.copytree(Path(repo) / "recipes/screen", root / "recipes/screen", ignore=shutil.ignore_patterns("container-layout*"))
    shutil.copytree(Path(repo) / "generated", root / "generated")
    env = dict(os.environ)
    if mode == "no-device":
        env["VK_DRIVER_FILES"] = str(work / "absent-icd.json")
        env["VK_ICD_FILENAMES"] = env["VK_DRIVER_FILES"]
    if mode == "contract":
        inside_token = root / "token"
        inside_token.write_text(token)
        rejected_start = subprocess.run([binary, "--root", str(root), "--token-file", str(inside_token)], capture_output=True, text=True, timeout=10)
        assert rejected_start.returncode != 0 and "outside" in rejected_start.stderr
    process = subprocess.Popen([binary, "--root", str(root), "--token-file", str(token_path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    try:
        address = process.stdout.readline().strip()
        assert address.startswith("http://127.0.0.1:"), (address, process.poll(), process.stderr.read() if process.poll() is not None else "")
        port = int(address.rsplit(":", 1)[1])
        def call(route, body=None, headers=None):
            connection = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
            h = {"Authorization": "Bearer " + token, "Content-Type": "application/json"}
            h.update(headers or {})
            connection.request("POST" if body is not None else "GET", "/api/" + route,
                               json.dumps(body) if body is not None else None, h)
            response = connection.getresponse()
            raw = response.read()
            status = response.status
            connection.close()
            return status, json.loads(raw) if raw else None
        assert call("catalog", headers={"Authorization": "Bearer wrong"})[0] == 401
        assert call("catalog", headers={"Origin": "https://example.invalid"})[0] == 403
        assert call("catalog", headers={"Host": "example.invalid"})[0] == 403
        assert call("catalog")[0] == 200
        # The embedded Studio refuses a grammar version it was not written against. Only the browser
        # test would otherwise notice the two drifting, and it is registered only where Chrome is found.
        studio = (Path(__file__).resolve().parents[2] / "tools/preview/studio/studio.js").read_text(encoding="utf-8")
        assert f"grammar?.schemaVersion !== {call('catalog')[1]['grammar']['schemaVersion']} " in studio
        assert recipe in call("screens")[1]["screens"]
        request = {"schemaVersion": 1, "recipe": recipe}
        status, compiled = call("compile", request)
        assert status == 200, compiled
        source = (root / "recipes/screen/endoscope-monitor/EndoscopeMonitor.medui").read_text()
        assert call("compile", {**request, "source": "Screen {"})[0] == 422
        assert call("compile", {**request, "schemaVersion": 2})[0] == 400
        assert call("compile", {**request, "recipe": "recipes/screen/../../outside.toml"})[0] == 403
        assert call("compile", {**request, "recipe": str(root / recipe)})[0] == 403
        # A recipe's indirect source path must be confined too.
        escape = root / "recipes/screen/escape.toml"
        escape.write_text((root / recipe).read_text().replace("recipes/screen/endoscope-monitor/EndoscopeMonitor.medui", "../../outside.medui"))
        assert call("compile", {**request, "recipe": "recipes/screen/escape.toml"})[0] == 403
        try:
            (root / "recipes/screen/link.toml").symlink_to(root / recipe)
        except OSError:
            pass  # Windows hosts without symlink privilege still test traversal.
        else:
            assert call("compile", {**request, "recipe": "recipes/screen/link.toml"})[0] == 403
        assert call("compile", {**request, "source": "x" * 4194304})[0] == 413
        assert call("compile", {**request, "source": "Screen S { Label { x: " + "[" * 100 + "0" + "]" * 100 + "; } }"})[0] == 413
        if mode == "contract":
            for rejected_headers, expected_status in (({"Authorization": "Bearer stale"}, 401),
                                                        ({"Host": "example.invalid"}, 403),
                                                        ({"Origin": "https://example.invalid"}, 403)):
                for _ in range(3):
                    assert call("compile", {**request, "source": "x" * 262144}, rejected_headers)[0] == expected_status
            source_path = root / "recipes/screen/endoscope-monitor/EndoscopeMonitor.medui"
            saved_source = source_path.read_bytes()
            try:
                source_path.write_bytes(b"// Latin-1: caf\xe9\n")
                for route, body in (("screens/detail?recipe=" + recipe, None), ("compile", request)):
                    status, failure = call(route, body)
                    assert status == 422 and "MEDUI-E004" in json.dumps(failure) and "EndoscopeMonitor.medui" in json.dumps(failure), failure
            finally:
                source_path.write_bytes(saved_source)
            # Keep both workers readable with trickled headers/body for longer than
            # the total read deadline. An inactivity timeout alone never frees them.
            header_peer = socket.create_connection(("127.0.0.1", port), timeout=10)
            body_peer = socket.create_connection(("127.0.0.1", port), timeout=10)
            header_peer.sendall(b"GET /api/catalog HTTP/1.1\r\nX-Slow: ")
            body_peer.sendall((f"POST /api/compile HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n"
                               f"Authorization: Bearer {token}\r\nContent-Length: 100000\r\n\r\n").encode())
            stop = threading.Event()
            def trickle():
                while not stop.wait(0.1):
                    for peer in (header_peer, body_peer):
                        try:
                            peer.sendall(b" ")
                        except OSError:
                            pass
            sender = threading.Thread(target=trickle)
            sender.start()
            try:
                time.sleep(0.3)
                start = time.monotonic()
                assert call("catalog")[0] == 200
                assert time.monotonic() - start < 9, "trickled requests retained both workers"
            finally:
                stop.set()
                sender.join(timeout=2)
                header_peer.close()
                body_peer.close()
            assert call("compile", {**request, "source": ""})[0] == 422
            alias_recipe = root / "recipes/screen/alias.toml"
            alias_recipe.write_text((root / recipe).read_text().replace(
                "recipes/screen/endoscope-monitor/EndoscopeMonitor.medui", "recipes/screen/alias.toml"))
            for overlay in ({}, {"source": source}):
                status, failure = call("compile", {**request, "recipe": "recipes/screen/alias.toml", **overlay})
                assert status == 422 and "distinct files" in json.dumps(failure), failure
            empty_recipe = root / "recipes/screen/empty.toml"
            empty_recipe.write_bytes(b"")
            assert call("compile", {**request, "recipe": "recipes/screen/empty.toml"})[0] == 422
            oversized_recipe = root / "recipes/screen/oversized.toml"
            with oversized_recipe.open("wb") as output:
                output.truncate(128 * 1024 * 1024 + 1)
            assert call("compile", {**request, "recipe": "recipes/screen/oversized.toml"})[0] == 413
            # Two HTTP workers enter together; parsing a large comment holds the backend gate. The
            # gate is taken only once a whole body has arrived, so whether two uploads overlap at it
            # depends on scheduling (#410). The property under test is therefore stated per round and
            # the busy path is required to appear within a bounded number of rounds: every outcome is
            # 200 or 503, the gate never refuses both (one compile always runs), and 503 shows up.
            busy_seen = False
            for attempt in range(30):
                barrier = threading.Barrier(2)
                def overlapping(_):
                    barrier.wait(timeout=10)
                    return call("compile", {**request, "source": source + "\n//" + "x" * 2000000})[0]
                with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                    outcomes = sorted(pool.map(overlapping, range(2)))
                assert outcomes in ([200, 200], [200, 503]), outcomes
                if outcomes == [200, 503]:
                    busy_seen = True
                    break
            assert busy_seen, "the busy path (503 PRV007) was never exercised in 30 rounds"
        fixture = {
            "readings": {"insufflation-pressure": 123},
            "statuses": {}, "fields": {},
            "signals": {"ECG_LEAD_II": {"samples": [bits(-0.5), bits(0.5)], "minimum": bits(-1), "maximum": bits(1), "strokeWidth": 2}},
            "viewports": {"ENDOSCOPE_PRIMARY": {"rows": [[bits(0), bits(1)]], "bins": 2, "minimum": bits(0), "maximum": bits(1), "lowColor": {"r": 0, "g": 0, "b": 0, "a": 255}, "highColor": {"r": 255, "g": 0, "b": 0, "a": 255}}},
            "clock": {"year": 2026, "month": 9, "day": 13, "hour": 12, "minute": 0, "second": 0, "colorToken": "Theme.Colors.Nominal"},
        }
        for binding in compiled["requiredBindings"]:
            if binding["kind"] == "StatusIndicator":
                fixture["statuses"][binding["key"]] = 0
            if binding["kind"] == "TextInput":
                fixture["fields"][binding["key"]] = {"text": "ABC123", "caret": 6}
        request.update(locale="en-US", fixture=fixture, clearColor={"r": 0, "g": 0, "b": 0, "a": 255})
        for change in ({"locale": "xx-XX"}, {"fixture": {}}, {"fixture": {**fixture, "readings": {"absent": 1}}}):
            assert call("frame", {**request, **change})[0] == 422
        invalid = copy.deepcopy(request)
        invalid["fixture"]["readings"]["insufflation-pressure"] = 1000000
        assert call("frame", invalid)[0] == 422
        invalid = copy.deepcopy(request)
        invalid["fixture"]["clock"]["day"] = 0
        assert call("frame", invalid)[0] == 422
        invalid = copy.deepcopy(request)
        invalid["fixture"]["signals"]["ECG_LEAD_II"]["samples"] = [{"bits": 0x7f800000}]
        assert call("frame", invalid)[0] == 422
        invalid_status = copy.deepcopy(request)
        status_id = next(iter(fixture["statuses"]))
        invalid_status["fixture"]["statuses"][status_id] = 999
        assert call("frame", invalid_status)[0] == 422
        field_id = next(iter(fixture["fields"]))
        invalid_field = copy.deepcopy(request)
        invalid_field["fixture"]["fields"][field_id]["text"] = "lowercase"
        assert call("frame", invalid_field)[0] == 422
        if mode == "contract":
            for missing in ("generated/font/dejavu-ui/package.json", "generated/font/dejavu-ui/atlas.bin",
                            "generated/text/endoscope-monitor-en-us/package.json", "generated/text/endoscope-monitor-en-us/runs.bin",
                            "generated/image/brand-mark/package.json"):
                absent = root / missing
                saved = absent.read_bytes()
                try:
                    absent.unlink()
                    status, failure = call("frame", request)
                    assert status == 422 and missing in json.dumps(failure), (missing, status, failure)
                finally:
                    absent.write_bytes(saved)
            shader_package = root / "generated/shader/mdux-ui/package.json"
            saved = shader_package.read_bytes()
            try:
                shader_package.write_bytes(b"")
                assert call("frame", request)[0] == 422
            finally:
                shader_package.write_bytes(saved)
        # A screen of Icons (#448): its geometry travels in the screen, so the preview needs no
        # binding and no symbol asset beyond the package the compile reads.
        icons = {"schemaVersion": 1, "recipe": "recipes/screen/icon-panel.toml"}
        status, icon_screen = call("compile", icons)
        assert status == 200 and icon_screen["requiredBindings"] == [], icon_screen
        if mode == "pixel":
            empty = {"readings": {}, "statuses": {}, "fields": {}, "signals": {}, "viewports": {}}
            status, frame = call("frame", {**icons, "locale": None, "fixture": empty, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}})
            assert status == 200 and (frame["width"], frame["height"]) == (168, 48), frame
        # Marks (#493): encoded by the compile, so the preview needs no binding and no locale.
        marks = {"schemaVersion": 1, "recipe": "recipes/screen/mark-panel.toml"}
        status, mark_screen = call("compile", marks)
        assert status == 200 and mark_screen["requiredBindings"] == [], mark_screen
        if mode == "pixel":
            empty = {"readings": {}, "statuses": {}, "fields": {}, "signals": {}, "viewports": {}}
            status, frame = call("frame", {**marks, "locale": None, "fixture": empty, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}})
            assert status == 200 and (frame["width"], frame["height"]) == (360, 240), frame
        # The range controls (#450): each needs its value, and one off the grid or crossed is refused.
        ranged = {"schemaVersion": 1, "recipe": "recipes/screen/range-panel.toml"}
        status, range_screen = call("compile", ranged)
        assert status == 200 and len(range_screen["requiredBindings"]) == 3, range_screen
        positions = {"pressure-limit": {"value": 7}, "flow-rate": {"value": 425}, "alarm-band": {"value": 20, "upper": 85}}
        shown = {**ranged, "locale": "en-US", "fixture": {"ranges": positions}, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        # A fraction is not a value at all: fixtures carry counts, and the server refuses the request.
        assert call("frame", {**shown, "fixture": {"ranges": {**positions, "flow-rate": {"value": 4.5}}}})[0] in (400, 422)
        for refused in ({**positions, "pressure-limit": {"value": 31}}, {**positions, "alarm-band": {"value": 21, "upper": 85}},
                        {**positions, "alarm-band": {"value": 90, "upper": 85}},
                        {k: v for k, v in positions.items() if k != "flow-rate"}):
            assert call("frame", {**shown, "fixture": {"ranges": refused}})[0] == 422, refused
        if mode == "pixel":
            status, before = call("frame", shown)
            assert status == 200, before
            status, after = call("frame", {**shown, "fixture": {"ranges": {**positions, "pressure-limit": {"value": 30}}}})
            assert status == 200 and after["pngBase64"] != before["pngBase64"], after
        # The list controls (#486): each needs its view, and a selection outside it is refused.
        lists = {"schemaVersion": 1, "recipe": "recipes/screen/selection-panel.toml"}
        status, list_screen = call("compile", lists)
        assert status == 200 and len(list_screen["requiredBindings"]) == 3, list_screen
        views = {binding["key"]: {"selected": [0]} for binding in list_screen["requiredBindings"]}
        listed = {**lists, "locale": "en-US", "fixture": {"selections": views}, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        for refused in ({**views, "category": {"selected": [5]}},
                        {**views, "items": {"selected": [0, 1, 2]}},
                        {**views, "items": {"selected": [0], "first": 2}},
                        {**views, "profile": {"selected": [0], "open": True}},
                        {k: v for k, v in views.items() if k != "profile"}):
            assert call("frame", {**listed, "fixture": {"selections": refused}})[0] == 422, refused
        if mode == "pixel":
            status, closed = call("frame", listed)
            assert status == 200, closed
            status, opened = call("frame", {**listed, "fixture": {"selections": {**views, "category": {"selected": [0], "open": True}}}})
            assert status == 200 and opened["pngBase64"] != closed["pngBase64"], opened
        # The button families (#487): only the repeating Stepper is bound; the buttons need no value.
        buttons = {"schemaVersion": 1, "recipe": "recipes/screen/button-panel.toml"}
        status, button_screen = call("compile", buttons)
        assert status == 200 and [b["key"] for b in button_screen["requiredBindings"]] == ["level"], button_screen
        if mode == "pixel":
            status, drawn = call("frame", {**buttons, "locale": "en-US", "fixture": {"ranges": {"level": {"value": 5}}},
                                           "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}})
            assert status == 200, drawn
        # The scalar indicators (#490): each valued one needs its value, and one outside its range is refused.
        scalars = {"schemaVersion": 1, "recipe": "recipes/screen/scalar-panel.toml"}
        status, scalar_screen = call("compile", scalars)
        assert status == 200 and [b["key"] for b in scalar_screen["requiredBindings"]] == ["progress", "level", "gauge"], scalar_screen
        values = {"progress": {"value": 40}, "level": {"value": 40}, "gauge": {"value": 25}}
        shown = {**scalars, "locale": "en-US", "fixture": {"scalars": values}, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        assert call("frame", {**shown, "fixture": {"scalars": {**values, "gauge": {"value": 101}}}})[0] == 422
        if mode == "pixel":
            status, drawn = call("frame", shown)
            assert status == 200, drawn
            status, unbound = call("frame", {**shown, "fixture": {"scalars": {**values, "gauge": None}}})
            assert status == 200 and unbound["pngBase64"] != drawn["pngBase64"], unbound
        # The trends (#544): each needs its history or null, and anything outside the span refuses the frame.
        trends = {"schemaVersion": 1, "recipe": "recipes/screen/trend-panel.toml"}
        status, trend_screen = call("compile", trends)
        assert status == 200 and [b["key"] for b in trend_screen["requiredBindings"]] == ["vitals", "temperature"], trend_screen
        window = {"endS": 100000, "end": {"year": 2026, "month": 3, "day": 5, "hour": 1, "minute": 30, "second": 0}}
        history = {**window, "series": [[[99000, bits(80.0)], [99300, None], [99600, bits(90.0)]]], "events": [[99600, 1]]}
        shown = {**trends, "locale": "en-US", "fixture": {"trends": {"vitals": history, "temperature": None}},
                 "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        for refused in ({**history, "events": [[100001, 0]]},
                        {**history, "events": [[99600, 3]]},
                        {**history, "series": [[[99600, bits(90.0)], [99000, bits(80.0)]]]},
                        {**history, "series": [[[1, bits(80.0)]]]},
                        {**history, "series": [[[99000, {"bits": 0x7fc00000}]]]}):
            assert call("frame", {**shown, "fixture": {"trends": {"vitals": refused, "temperature": None}}})[0] == 422, refused
        if mode == "pixel":
            status, drawn = call("frame", shown)
            assert status == 200, drawn
            status, unbound = call("frame", {**shown, "fixture": {"trends": {"vitals": None, "temperature": None}}})
            assert status == 200 and unbound["pngBase64"] != drawn["pngBase64"], unbound
        # The charts (#491): each needs its series or null, and a series beyond the declared ones is refused.
        charts = {"schemaVersion": 1, "recipe": "recipes/screen/chart-panel.toml"}
        status, chart_screen = call("compile", charts)
        assert status == 200 and [b["key"] for b in chart_screen["requiredBindings"]] == ["trend", "counts", "spread"], chart_screen
        point = {"x": bits(1.0), "y": bits(5.0)}
        data = {"trend": {"series": [[point, None, {"x": bits(30.0), "y": bits(50.0)}]]},
                "counts": {"series": [[{"y": bits(10.0)}, None, {"y": bits(-10.0)}]]}, "spread": {"series": [[point]]}}
        plotted = {**charts, "locale": "en-US", "fixture": {"charts": data}, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        assert call("frame", {**plotted, "fixture": {"charts": {**data, "spread": {"series": [[point], [point]]}}}})[0] == 422
        if mode == "pixel":
            status, drawn = call("frame", plotted)
            assert status == 200, drawn
            status, unbound = call("frame", {**plotted, "fixture": {"charts": {**data, "spread": None}}})
            assert status == 200 and unbound["pngBase64"] != drawn["pngBase64"], unbound
        # The table and the list (#492): rows or null, and more rows than max_rows are refused.
        tables = {"schemaVersion": 1, "recipe": "recipes/screen/table-panel.toml"}
        status, table_screen = call("compile", tables)
        assert status == 200 and [b["key"] for b in table_screen["requiredBindings"]] == ["records", "channels", "pick"], table_screen
        row = [0, 7, {"value": 1, "quality": 1}]
        held = {"records": {"rows": [row] * 10, "first": 4}, "channels": {"rows": [[0], [{"value": None, "quality": 2}]]}}
        picked = {"pick": {"selected": None}}
        paged = {**tables, "locale": "en-US", "fixture": {"tables": held, "selections": picked}, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        for refused in ({"rows": [row] * 11}, {"rows": [row], "first": 4}, {"rows": [[0, 7]]}, {"rows": [[3, 7, 0]]}):
            assert call("frame", {**paged, "fixture": {"tables": {**held, "records": refused}, "selections": picked}})[0] == 422, refused
        if mode == "pixel":
            status, drawn = call("frame", paged)
            assert status == 200, drawn
            status, unbound = call("frame", {**paged, "fixture": {"tables": {**held, "records": None}, "selections": picked}})
            assert status == 200 and unbound["pngBase64"] != drawn["pngBase64"], unbound
        # A screen that takes no unstated data quality (#539): it lists the members it needs, and refuses without them.
        stated = {"schemaVersion": 1, "recipe": "recipes/screen/quality-panel.toml"}
        status, quality_screen = call("compile", stated)
        assert status == 200, quality_screen
        needed = [b["key"] for b in quality_screen["requiredBindings"] if b["kind"] == "DataQuality"]
        assert needed == ["count", "now", "link", "channels"][:3], needed
        shown = {**stated, "locale": "en-US", "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255},
                 "fixture": {"readings": {"count": 7}, "statuses": {"link": 0}, "tables": {"channels": None},
                             "clock": {"year": 2026, "month": 12, "day": 10, "hour": 8, "minute": 0, "second": 0,
                                       "colorToken": "Theme.Colors.Title"},
                             "quality": {key: 0 for key in needed}}}
        for lacking in needed:
            quality = {key: 0 for key in needed if key != lacking}
            refused = call("frame", {**shown, "fixture": {**shown["fixture"], "quality": quality}})
            assert refused[0] == 422 and "data quality" in str(refused[1]), (lacking, refused)
        if mode == "pixel":
            status, drawn = call("frame", shown)
            assert status == 200, drawn
        # A screen that requires a snapshot (#437, ADR-094): the fixture is the snapshot, whole or refused.
        device = {"schemaVersion": 1, "recipe": "recipes/screen/infusion-device.toml"}
        states = ["device-battery", "device-mains", "device-link", "device-line", "device-storage"]
        whole = {**device, "locale": "en-US", "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255},
                 "fixture": {"statuses": {key: 0 for key in states}}}
        for lacking in states:
            partial = {key: None if key == lacking else 0 for key in states}  # null leaves that state unbound
            refused = call("frame", {**whole, "fixture": {"statuses": partial}})
            assert refused[0] == 422 and "whole snapshot" in str(refused[1]), (lacking, refused)
        if mode == "pixel":
            status, drawn = call("frame", whole)
            assert status == 200, drawn
        # The alarm regions (#537): each takes its alarms in the order shown, or null for no binding.
        alarms = {"schemaVersion": 1, "recipe": "recipes/screen/alarm-panel.toml"}
        status, alarm_screen = call("compile", alarms)
        assert status == 200 and [b["key"] for b in alarm_screen["requiredBindings"]] == ["banner", "active"], alarm_screen
        entry = {"priority": "High", "message": 0, "acknowledged": False}
        raised = {**alarms, "locale": "en-US", "fixture": {"alarms": {"banner": [entry], "active": [entry]}},
                  "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        for refused in ({**entry, "priority": "Urgent"}, {**entry, "message": 99}):
            assert call("frame", {**raised, "fixture": {"alarms": {"banner": [refused], "active": None}}})[0] == 422, refused
        assert call("frame", {**raised, "fixture": {"alarms": {"banner": [entry, entry], "active": None}}})[0] == 422
        if mode == "pixel":
            status, drawn = call("frame", raised)
            assert status == 200, drawn
            status, empty = call("frame", {**raised, "fixture": {"alarms": {"banner": [], "active": None}}})
            assert status == 200 and empty["pngBase64"] != drawn["pngBase64"], empty
        # The choice controls (#449): each needs its value, and an impossible one is refused.
        choices = {"schemaVersion": 1, "recipe": "recipes/screen/choice-panel.toml"}
        status, choice_screen = call("compile", choices)
        assert status == 200 and len(choice_screen["requiredBindings"]) == 5, choice_screen
        values = {binding["key"]: 0 for binding in choice_screen["requiredBindings"]}
        chosen = {**choices, "locale": "en-US", "fixture": {"choices": values}, "clearColor": {"r": 0, "g": 0, "b": 0, "a": 255}}
        for refused in ({**values, "mode": 3}, {**values, "lock": 2}, {k: v for k, v in values.items() if k != "view"}):
            assert call("frame", {**chosen, "fixture": {"choices": refused}})[0] == 422, refused
        if mode == "pixel":
            status, off = call("frame", chosen)
            assert status == 200, off
            status, on = call("frame", {**chosen, "fixture": {"choices": {**values, "mode": 2}}})
            assert status == 200 and on["pngBase64"] != off["pngBase64"], on
        if mode == "no-device":
            status, failure = call("frame", request)
            assert status == 503 and "PRV004" in json.dumps(failure), failure
        elif mode == "pixel":
            frames = {}
            for locale in ("en-US", "fr-FR"):
                for _ in range(5):
                    status, frame = call("frame", {**request, "locale": locale})
                    assert status == 200, frame
                    png = base64.b64decode(frame["pngBase64"])
                    assert png.startswith(b"\x89PNG\r\n\x1a\n")
                    assert (frame["width"], frame["height"]) == (1280, 720)
                    assert frame["synthetic"] and frame["backend"]
                    assert locale not in frames or frames[locale] == png
                    frames[locale] = png
                    assert call("frame", invalid)[0] == 422
            assert frames["en-US"] != frames["fr-FR"]
            # Every generic dynamic binding must affect production pixels, not merely metadata.
            variants = []
            for kind in ("readings", "statuses", "fields", "clock", "signals", "viewports"):
                changed = copy.deepcopy(request)
                data = changed["fixture"][kind]
                if kind == "readings": data["insufflation-pressure"] = 456
                elif kind == "statuses": data[status_id] = 1
                elif kind == "fields": data[field_id] = {"text": "XYZ789", "caret": 0}
                elif kind == "clock": data["second"] = 1
                elif kind == "signals": data["ECG_LEAD_II"]["samples"].reverse()
                else: data["ENDOSCOPE_PRIMARY"]["highColor"] = {"r": 0, "g": 0, "b": 255, "a": 255}
                variants.append((kind, changed))
            for kind, changed in variants:
                status, changed_frame = call("frame", changed)
                assert status == 200, (kind, changed_frame)
                assert base64.b64decode(changed_frame["pngBase64"]) != frames["en-US"], kind
            empty_streams = copy.deepcopy(request)
            empty_streams["fixture"]["signals"]["ECG_LEAD_II"]["samples"] = []
            empty_streams["fixture"]["viewports"]["ENDOSCOPE_PRIMARY"]["rows"] = []
            assert call("frame", empty_streams)[0] == 200
            edited = source.replace("height: 96px", "height: 95px")
            status, frame = call("frame", {**request, "source": edited})
            assert status == 200, frame
            assert base64.b64decode(frame["pngBase64"]) != frames["en-US"]
            # Independent production path: the existing verifier reads our compiled bundle,
            # creates its own bindings/draw list/device and writes an unannotated frame.
            static_source = """Screen EndoscopeMonitor {
                layout: Vertical { spacing: 0px; padding: 0px; }
                surface: 1280px, 720px;
                Image {
                    id: logo;
                    width: 240px;
                    height: 72px;
                    source: img("brand-mark");
                }
                Label {
                    id: title;
                    width: 1000px;
                    height: 72px;
                    text: t("STR-EM-TITLE");
                    color: Theme.Colors.Title;
                }
            }"""
            # The verifier clears to the theme's Theme.Colors.Background (#432), not to black; the
            # preview clears to whatever the request names, so the comparison names that ground.
            ground = {"r": 245, "g": 247, "b": 250, "a": 255}
            # This source shows no bound value, so there is no snapshot for its recipe to require (ADR-094).
            static_recipe = (root / recipe).read_text()
            assert static_recipe.count("[snapshot]\nrequired = true\n") == 1
            (root / recipe).write_text(static_recipe.replace("[snapshot]\nrequired = true\n", ""))
            status, static_frame = call("frame", {**request, "source": static_source, "fixture": {}, "clearColor": ground})
            assert status == 200, static_frame
            bundle = root / "generated/screen/endoscope-monitor"
            bundle.mkdir(exist_ok=True)
            for key in ("package", "goldens"):
                (bundle / (key + ".json")).write_bytes((json.dumps(static_frame[key], sort_keys=True, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))
            # The verifier takes the contrast minima from the bundle's report.json, and only from one
            # that records this very package.json (ADR-033).
            report = json.loads((bundle / "report.json").read_text())
            for output in report["outputs"]:
                if output["path"] == "package.json":
                    output["sha256"] = hashlib.sha256((bundle / "package.json").read_bytes()).hexdigest()
            (bundle / "report.json").write_bytes((json.dumps(report, sort_keys=True, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))
            verifier = Path(binary).with_name("mdux-verify-ui" + (".exe" if os.name == "nt" else ""))
            result = subprocess.run([str(verifier), "--screen=" + str(bundle), "--locales=all", "--frame-image-dir=" + str(work / "oracle")], capture_output=True, text=True, timeout=30)
            assert result.returncode == 0, result.stdout + result.stderr
            oracle = work / "oracle/endoscope-monitor.en-US.frame.png"
            assert base64.b64decode(static_frame["pngBase64"]) == oracle.read_bytes()
            (root / recipe).write_text(static_recipe)
        assert (root / "recipes/screen/endoscope-monitor/EndoscopeMonitor.medui").read_text() == source
        print("preview", mode, "passed")
    finally:
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
