#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""Generates docs/medui/gallery-matrix.json, the coverage matrix of the component gallery (#560, ADR-092), and gates it.

Host-only tool (ADR-004): standard library only, Python 3.11+.

    generate_gallery_matrix.py            rewrites the matrix and its index (docs/medui/gallery-matrix.md)
    generate_gallery_matrix.py --check    writes nothing; fails when either is stale, or when any cell is `missing`

The matrix is component x state x theme x approved locale x layout direction. It is *derived*: every cell is read from
artifacts the build committed - the gallery screens' `states.json`, `verification.json` and `appearances.json`, and
`docs/medui/grammar.json` - and none is asserted here. A cell is `verified` only when every piece of evidence it needs
is present and says the obligation held; a cell with no evidence is `missing`, never `verified`, so a new component,
state, theme or locale that nothing renders fails the gate instead of passing it. A cell is `not-applicable` only
where the grammar or the inventory records why, and the reason is carried in the matrix.

What `verified` means, exactly (ADR-092 D2): the screen's obligations were discharged in that theme, locale and
direction (`appearances.json`) and its rendered state marks of that state held (`verification.json`, `states.json`).
It is review evidence of internal consistency between a compiled screen and its render. It is not a usability
validation, a clinical review or a certification, and the matrix says so in its own header.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_gallery_coverage as gallery  # noqa: E402

MATRIX = "docs/medui/gallery-matrix.json"
INDEX = "docs/medui/gallery-matrix.md"
GENERATOR = "tools/docs-lint/generate_gallery_matrix.py"
SCREEN_CPPM = "include/mdux/medui/Screen.cppm"
DIRECTIONS = ("ltr", "rtl")
DEFAULT = "default"
STATE_CHECKS = ("StateMarkPresent", "StateMarkContained", "StateMarkDistinct")
VERIFIED, NOT_APPLICABLE, MISSING = "V", "N", "M"
CLAIM = (
    "Review evidence of internal consistency between each compiled gallery screen and its headless render, in every "
    "approved theme, locale and layout direction. It is not a usability validation, a clinical review, a native-reader "
    "approval, a certification or a statement that any component is ready for production."
)


def load(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def enum_members(root: Path, name: str) -> list[str]:
    text = (root / SCREEN_CPPM).read_text(encoding="utf-8")
    found = re.search(r"enum class " + name + r"\s*:\s*std::uint8_t\s*\{(.*?)\};", text, re.DOTALL)
    if not found:
        raise SystemExit(f"generate_gallery_matrix: cannot find enum {name} in {SCREEN_CPPM}")
    body = re.sub(r"///[^\n]*|//[^\n]*", "", found.group(1))
    return [member.strip() for member in body.split(",") if member.strip()]


def state_vocabulary(root: Path) -> dict[str, list[str]]:
    """The non-default members of the two closed state sets of ADR-031, read from the governed enums."""
    interaction = [m for m in enum_members(root, "InteractionState") if m != "Enabled"]
    quality = [m for m in enum_members(root, "DataQuality") if m != "Valid"]
    return {"interaction": [f"interaction:{m}" for m in interaction], "quality": [f"quality:{m}" for m in quality]}


def themes(root: Path) -> list[str]:
    return sorted(p.parent.name for p in (root / "generated" / "theme").glob("*/package.json"))


def locales(root: Path, pages: list[dict]) -> list[str]:
    """Every locale a gallery screen approves, and every locale the registry marks approved or admitted for use."""
    found: set[str] = set()
    registry = load(root / "docs/i18n/locales.json")
    for entry in registry["locales"]:
        if entry["approved"] or entry["admission"] == "ADR-010":
            found.add(entry["locale"])
    for page in pages:
        found.update(approval["locale"] for approval in page["package"]["approvedTextPackages"])
    return sorted(found)


def digest(outcomes: list[dict], scope: str) -> tuple[str, int, int]:
    """(sha256, held, total) over one scope's outcomes, in the form `mdux-verify-bake` writes into appearances.json."""
    lines = sorted(
        f"{o['check']}\t{o['nodeId']}\t{o.get('state', '')}\t{'Held' if o['finding'] == 'Held' else 'NotHeld'}\n"
        for o in outcomes
        if o["scope"] == scope
    )
    held = sum(1 for line in lines if line.endswith("\tHeld\n"))
    return hashlib.sha256("".join(lines).encode("utf-8")).hexdigest(), held, len(lines)


def page_list(root: Path) -> list[dict]:
    pages = []
    recipes = list(gallery.compiled_pages(root))
    # A page a component is reviewed on elsewhere counts for that component alone, never for the others it also draws.
    only = {recipe: name for name, recipe in gallery.REVIEWED_ELSEWHERE.items() if (root / recipe).is_file()}
    recipes += list(only)
    for recipe in sorted(set(recipes)):
        identifier = Path(recipe).stem
        bundle = root / "generated" / "screen" / identifier
        if not (bundle / "package.json").is_file():
            raise SystemExit(f"generate_gallery_matrix: {recipe} has no committed bundle at {bundle.relative_to(root)}")
        pages.append({
            "id": identifier,
            "recipe": recipe,
            "blocks": {only[recipe]} & set(gallery.blocks(root, recipe)) if recipe in only else set(gallery.blocks(root, recipe)),
            "package": load(bundle / "package.json"),
            "verification": load(bundle / "verification.json"),
            "states": load(bundle / "states.json"),
            "appearances": load(bundle / "appearances.json") if (bundle / "appearances.json").is_file() else None,
        })
    return pages


def appearance_holds(page: dict, theme: str, direction: str, locale: str) -> bool:
    """The page held every obligation in this appearance: the same obligations that hold in the committed
    verification.json for the locale, all `Held` (ADR-092 D2)."""
    runs = page["appearances"]
    if runs is None:
        return False
    run = next((r for r in runs["runs"] if r["theme"] == theme and r["direction"] == direction and r["locale"] == locale), None)
    if run is None:
        return False
    base, held, total = digest(page["verification"]["outcomes"], locale)
    # `passed` is the run's own verdict: a check reported as an error (contrast, an indicator, a table cell) adds no
    # outcome, so a run can hold every outcome and still not pass. Absent means not passed.
    return (run.get("passed") is True and total > 0 and held == total and run["held"] == run["obligations"] == total
            and run["outcomesSha256"] == base)


def state_evidence(page: dict, component: str, state: str) -> dict[str, set[str]]:
    """Nodes of `component` on `page` carrying `state`: {theme: {nodeId}} from states.json with the golden not refused."""
    nodes = {n["id"] for n in page["package"]["nodes"] if n["kind"] == component}
    found: dict[str, set[str]] = {}
    for golden in page["states"]["goldens"]:
        if golden["nodeId"] in nodes and golden["state"].split("@")[0] == state and not golden.get("refused"):
            found.setdefault(golden["theme"], set()).add(golden["nodeId"])
    return found


def state_held(page: dict, node: str, state: str, locale: str) -> bool:
    outcomes = [o for o in page["verification"]["outcomes"]
                if o["nodeId"] == node and o["scope"] == locale and o.get("state", "").split("@")[0] == state]
    if not outcomes:
        return False
    return all(o["finding"] == "Held" for o in outcomes) and all(
        any(o["check"] == check for o in outcomes) for check in STATE_CHECKS)


def exercised_qualities(node: dict, order: list[str]) -> set[str]:
    """The data-quality members the verifier's table check actually exercises on `node`: it marks cell (row, column) with
    member (row * columns + column) % len(order) on the first page and the last page only (tableMismatch, ADR-047)."""
    spec = node.get("spec") or {}
    columns, per_page, rows = len(spec.get("columnKinds", [])), spec.get("rowsPerPage", 0), spec.get("maxRows", 0)
    if not (columns and per_page and rows):
        return set()
    last = (rows - 1) // per_page * per_page
    seen = set()
    for first in (0, last):
        for row in range(first, min(first + per_page, rows)):
            for column in range(columns):
                seen.add(order[(row * columns + column) % len(order)])
    return seen


def cell(page_set: list[dict], cell_quality: dict[str, bool], component: str, state: str, theme: str, direction: str, locale: str,
         quality_order: list[str] | None = None) -> str:
    for page in page_set:
        if component not in page["blocks"]:
            continue
        if not appearance_holds(page, theme, direction, locale):
            continue
        if state == DEFAULT:
            has_node = any(n["kind"] == component for n in page["package"]["nodes"])
            if has_node or component in LAYOUT_ONLY:
                return VERIFIED
            continue
        if state.startswith("quality:") and cell_quality.get(component):
            # Data quality is per cell (ADR-047): there is no node state, and the page run's table check shows a mark of
            # every non-valid member on cells by index and refuses a cell without one (VUI015). Only the members the
            # node's first and last page reach count: a table too small to carry one leaves it missing.
            member = state.split(":", 1)[1]
            if any(n["kind"] == component and member in exercised_qualities(n, quality_order or [])
                   for n in page["package"]["nodes"]):
                return VERIFIED
            continue
        for node in state_evidence(page, component, state).get(theme, set()):
            if state_held(page, node, state, locale):
                return VERIFIED
    return MISSING


# Containers the compiler resolves into their children's rectangles: no node of the kind reaches a package, so the
# page that carries one is the only instance there is (inventory AC-02, AC-08).
LAYOUT_ONLY = {"Row", "Column", "Grid", "Overlay"}


def inapplicable(component: dict, inventory: dict, state: str) -> str | None:
    """Why `state` is not meaningful for `component`, from the grammar and the inventory; None when it is admitted."""
    carriers = {s for carrier in component["stateCarriers"] for s in [carrier["states"]]}
    quality = component["dataQuality"]
    entry = inventory.get(component["name"], {})
    criterion = entry.get("criteria", {}).get("AC-07", {})
    if state == DEFAULT:
        return None
    if state.startswith("interaction:"):
        if "InteractionState" in carriers:
            return None
        why = criterion.get("reason") if criterion.get("status") == "not-applicable" else None
        return why or "grammar.json lists no InteractionState carrier for it: it is not operated and no state mark is drawn on it"
    # Data quality is admitted wherever the grammar says the component shows a bound value (`dataQuality`), whether or
    # not its `stateCarriers` name the closed set (AlarmBanner and AlarmList name their bound priority instead).
    if "DataQuality" in carriers and quality["applicability"] == "excluded":
        raise SystemExit(f"generate_gallery_matrix: {component['name']} lists a DataQuality carrier but its dataQuality is excluded")
    if quality["applicability"] != "excluded":
        return None
    return quality["reason"]


def not_meaningful(pages: list[dict], component: str) -> list[dict]:
    found = {}
    for page in pages:
        nodes = {n["id"] for n in page["package"]["nodes"] if n["kind"] == component}
        for item in page["verification"].get("notMeaningfulUnderState", []):
            if item["nodeId"] in nodes:
                found[(item["check"], item["reason"])] = {"check": item["check"], "reason": item["reason"]}
    return [found[key] for key in sorted(found)]


def unknown_states(root: Path, pages: list[dict], vocabulary: dict[str, list[str]]) -> list[str]:
    allowed = set(vocabulary["interaction"]) | set(vocabulary["quality"])
    bad = set()
    for page in pages:
        for golden in page["states"]["goldens"]:
            if golden["state"].split("@")[0] not in allowed:
                bad.add(f"{page['id']}: state '{golden['state']}' is in neither closed set of {SCREEN_CPPM}")
    return sorted(bad)


def build(root: Path) -> dict:
    grammar = load(root / "docs/medui/grammar.json")
    inventory = {c["name"]: c for c in load(root / "docs/medui/component-inventory.json")["components"]}
    pages = page_list(root)
    vocabulary = state_vocabulary(root)
    axes = {"themes": themes(root), "locales": locales(root, pages), "directions": list(DIRECTIONS)}
    problems = unknown_states(root, pages, vocabulary)
    if problems:
        raise SystemExit("generate_gallery_matrix: " + "; ".join(problems))
    cell_quality = {c["name"]: c["dataQuality"]["applicability"] == "cell" for c in grammar["components"]}
    quality_order = enum_members(root, "DataQuality")
    order = [DEFAULT] + vocabulary["interaction"] + vocabulary["quality"]
    components = []
    totals = {VERIFIED: 0, NOT_APPLICABLE: 0, MISSING: 0}
    for component in sorted(grammar["components"], key=lambda c: c["name"]):
        name = component["name"]
        shown_on = sorted(page["id"] for page in pages if name in page["blocks"])
        rows = []
        for state in order:
            reason = inapplicable(component, inventory, state)
            if reason is not None:
                rows.append({"state": state, "status": "not-applicable", "reason": reason})
                totals[NOT_APPLICABLE] += len(axes["themes"]) * len(axes["locales"]) * len(DIRECTIONS)
                continue
            cells = "".join(
                cell(pages, cell_quality, name, state, theme, direction, locale, quality_order)
                for theme in axes["themes"] for locale in axes["locales"] for direction in DIRECTIONS)
            for flag in (VERIFIED, MISSING):
                totals[flag] += cells.count(flag)
            rows.append({"state": state, "status": "cells", "cells": cells})
        entry = {"name": name, "shownOn": shown_on, "states": rows}
        meaningless = not_meaningful(pages, name)
        if meaningless:
            entry["checksNotMeaningfulUnderState"] = meaningless
        components.append(entry)
    return {
        "schemaVersion": 1,
        "generatedBy": GENERATOR,
        "claim": CLAIM,
        "cellOrder": "theme-major, then locale, then direction; one character per cell",
        "cellKey": {VERIFIED: "verified", MISSING: "missing"},
        "axes": axes,
        "stateOrder": order,
        "totals": {"verified": totals[VERIFIED], "notApplicable": totals[NOT_APPLICABLE], "missing": totals[MISSING]},
        "components": components,
    }


def missing_cells(matrix: dict, limit: int = 25) -> list[str]:
    axes = matrix["axes"]
    found = []
    for component in matrix["components"]:
        for row in component["states"]:
            if row["status"] != "cells":
                continue
            position = 0
            for theme in axes["themes"]:
                for locale in axes["locales"]:
                    for direction in axes["directions"]:
                        if row["cells"][position] == MISSING:
                            found.append(f"{component['name']} / {row['state']} / {theme} / {locale} / {direction}")
                        position += 1
    if len(found) > limit:
        found = found[:limit] + [f"... and {len(found) - limit} more"]
    return found


def render_index(matrix: dict) -> str:
    axes = matrix["axes"]
    cells_per_state = len(axes["themes"]) * len(axes["locales"]) * len(axes["directions"])
    out = [
        "<!-- Generated by tools/docs-lint/generate_gallery_matrix.py from the committed gallery bundles. Do not edit. -->",
        "# Component gallery coverage matrix",
        "",
        matrix["claim"],
        "",
        f"Axes: themes {', '.join(axes['themes'])}; approved locales {', '.join(axes['locales'])}; "
        f"directions {', '.join(axes['directions'])}. Each state of each component has {cells_per_state} cells where it applies. "
        f"Totals: {matrix['totals']['verified']} verified, {matrix['totals']['notApplicable']} not-applicable, "
        f"{matrix['totals']['missing']} missing. The machine-readable form is `gallery-matrix.json` (ADR-092).",
        "",
        "| Component | Shown on | Verified states | Not applicable (state) | Missing cells |",
        "|---|---|---|---|---|",
    ]
    for component in matrix["components"]:
        verified, na, missing = [], [], 0
        for row in component["states"]:
            if row["status"] == "not-applicable":
                na.append(row["state"])
                continue
            missing += row["cells"].count(MISSING)
            if row["cells"].count(VERIFIED) == cells_per_state:
                verified.append(row["state"])
        out.append(f"| {component['name']} | {', '.join(component['shownOn']) or 'nothing'} | {', '.join(verified) or 'none'} | "
                   f"{', '.join(na) or 'none'} | {missing} |")
    out += ["", "Why a state is not applicable, per component, is in `gallery-matrix.json`; the verification of each cell is"
            " described in ADR-092.", ""]
    return "\n".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--check", action="store_true")
    arguments = parser.parse_args()
    root = arguments.root
    matrix = build(root)
    text = json.dumps(matrix, indent=1, sort_keys=True, ensure_ascii=False) + "\n"
    index = render_index(matrix)
    if not arguments.check:
        (root / MATRIX).write_text(text, encoding="utf-8")
        (root / INDEX).write_text(index, encoding="utf-8")
        print(f"generate_gallery_matrix: wrote {MATRIX} and {INDEX} ({matrix['totals']})")
        return 0
    problems = []
    for path, expected in ((MATRIX, text), (INDEX, index)):
        if not (root / path).is_file() or (root / path).read_text(encoding="utf-8") != expected:
            problems.append(f"{path} is not what {GENERATOR} writes from the committed bundles; run it and commit the result")
    missing = missing_cells(matrix)
    if missing:
        problems.append(f"{matrix['totals']['missing']} gallery cell(s) are missing evidence:\n  " + "\n  ".join(missing))
    for problem in problems:
        print(f"generate_gallery_matrix: {problem}", file=sys.stderr)
    if not problems:
        print(f"generate_gallery_matrix: current, and no cell is missing ({matrix['totals']})")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
