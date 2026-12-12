#!/usr/bin/env python3
"""Fails when a dictionary component lacks part of the tooling every component is owed (#561).

Host-only tool (ADR-004): standard library only, no third-party dependencies.

`check_component_inventory.py` holds the inventory to the dictionary; this one holds the tooling to
it, so a component cannot land without it. For every component `docs/medui/grammar.json` lists:

- the authoring skill names it, in code font;
- at least one committed screen under `recipes/screen/` uses it, so it is compiled, serialized and
  verified (the round trip itself is `tests/medui/DocumentTests.cpp`);
- `FIXTURES` below states which preview fixture table binds it, or `None` for a component that binds
  nothing a host supplies. A stated table is one `mdux-preview` accepts, documents and the Studio maps
  the component to.

And every diagnostic code the compiler sources spell is one the grammar lists, so `--explain` answers
it. Which component can raise which diagnostic is not recorded anywhere, so the check is over the set.

Usage:
    python3 tools/docs-lint/check_tooling_parity.py [--repo-root PATH]

Exit status 0 when nothing is missing, 1 otherwise.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

GRAMMAR = "docs/medui/grammar.json"
SKILL = ".agents/skills/medui-authoring/SKILL.md"
SCREENS = "recipes/screen"
PREVIEW = "tools/preview/Preview.cpp"
PREVIEW_DOC = "docs/tools/preview.md"
STUDIO = "tools/preview/studio/studio.js"
SOURCES = "tools/medui"

_BOUND = {
    "readings": ("NumericDisplay",),
    "statuses": ("StatusIndicator", "DeviceStatus"),
    "patients": ("PatientBanner",),
    "fields": ("TextInput", "TextArea"),
    "signals": ("SignalTrace",),
    "sweeps": ("SweepWaveform",),
    "viewports": ("VulkanViewport",),
    "clock": ("Clock",),
    "messages": ("Message",),
    "choices": ("Checkbox", "Switch", "RadioGroup", "SegmentedControl", "ToggleButton", "Checklist", "RegionSelector"),
    "ranges": ("Slider", "Stepper", "RangeSlider"),
    "selections": ("Dropdown", "WheelPicker", "OptionList"),
    "scalars": ("ProgressBar", "Bar", "ArcGauge"),
    "charts": ("LineChart", "BarChart", "ScatterChart"),
    "trends": ("TrendChart",),
    "durations": ("Timer", "Countdown", "Stopwatch"),
    "tables": ("Table", "List"),
    "pages": ("Tabs", "Pager", "Wizard", "Menu", "Drawer"),
    "dates": ("DatePicker", "TimePicker", "Calendar"),
    "parameters": ("ParameterTile",),
    "alarms": ("AlarmBanner", "AlarmList"),
    "notices": ("Toast",),
    "quantities": ("QuantityInput",),
    "limits": ("LimitEditor",),
}
# Nothing a host supplies is bound: layout constructs, words, marks and controls drawn from the screen.
_STATIC = (
    "Row", "Column", "Grid", "Overlay", "Button", "CriticalButton", "IconButton", "ButtonGroup",
    "Label", "Paragraph", "Divider", "Icon", "Image", "Keyboard", "NumericKeypad", "Scale",
    "ActivityIndicator", "QrCode", "Barcode", "Dialog", "MessageBox", "Card",
    # What a ConfirmAction shows is the operator's gesture, not a value a host supplies.
    "ConfirmAction",
    # A ScreenLock's one bound state is closed or open; unbound it is drawn locked, which is what a preview shows.
    "ScreenLock",
)
FIXTURES: dict[str, str | None] = {name: table for table, names in _BOUND.items() for name in names}
FIXTURES.update({name: None for name in _STATIC})


def _read(root: Path, relative: str) -> str:
    return (root / relative).read_text(encoding="utf-8")


def violations(root: Path, fixtures: dict[str, str | None] | None = None) -> list[str]:
    fixtures = FIXTURES if fixtures is None else fixtures
    found: list[str] = []
    grammar = json.loads(_read(root, GRAMMAR))
    names = [component["name"] for component in grammar["components"]]
    skill = _read(root, SKILL)
    screens = "\n".join(p.read_text(encoding="utf-8") for p in sorted((root / SCREENS).rglob("*.medui")))
    preview = _read(root, PREVIEW)
    preview_doc = _read(root, PREVIEW_DOC)
    studio = _read(root, STUDIO)

    for name in names:
        if not re.search(rf"`[^`\n]*\b{name}\b[^`\n]*`", skill):
            found.append(f"{name}: {SKILL} does not name it")
        if not re.search(rf"\b{name}\s*\{{", screens):
            found.append(f"{name}: no committed screen under {SCREENS}/ uses it")
        if name not in fixtures:
            found.append(f"{name}: FIXTURES does not say which preview fixture table binds it, or that none does")
            continue
        table = fixtures[name]
        if table is None:
            continue
        if f'"{table}"' not in preview:
            found.append(f"{name}: {PREVIEW} accepts no '{table}' fixture table")
        if f"| `{table}` |" not in preview_doc:
            found.append(f"{name}: {PREVIEW_DOC} does not document the '{table}' fixture table")
        if not re.search(rf'\b{name}: "{table}"', studio):
            found.append(f"{name}: {STUDIO} does not map it to the '{table}' fixture table")
    found.extend(f"FIXTURES names '{name}', which the grammar does not list" for name in fixtures if name not in names)

    listed = {entry["code"] for entry in grammar["diagnostics"]}
    listed.update(entry if isinstance(entry, str) else entry["code"] for entry in grammar.get("retiredDiagnostics", []))
    for source in sorted((root / SOURCES).glob("*.c*")):
        for code in sorted(set(re.findall(r'"((?:MEDUI-E|MDUX-X)\d{3})"', source.read_text(encoding="utf-8")))):
            if code not in listed:
                found.append(f"{source.relative_to(root).as_posix()}: {code} is not in {GRAMMAR}, so --explain cannot answer it")
    return found


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parents[2])
    root = parser.parse_args(argv).repo_root
    found = violations(root)
    for line in found:
        print(f"check_tooling_parity: {line}", file=sys.stderr)
    if found:
        return 1
    print("check_tooling_parity: every dictionary component has its tooling")
    return 0


if __name__ == "__main__":
    sys.exit(main())
