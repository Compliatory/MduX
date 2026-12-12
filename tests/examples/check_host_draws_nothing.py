#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
"""Refuse a draw primitive in the infusion controller's host (#562, ADR-093).

The product is compiled screens only: the host binds values, carries events and records what `ms::render()` and
`PanelHost::record()` return. This reads the host's own source and fails on any call that would put a rectangle,
line, arc or glyph into a frame without a compiled screen behind it. It is the static half of the check; the
example's `--check` is the dynamic half.
"""
import re
import sys
from pathlib import Path

FILES = (
    "examples/InfusionControllerExample.cpp",
    "examples/support/InfusionApp.hpp",
)
# A DrawList primitive called on a list, or a primitive spelled by name.
FORBIDDEN = re.compile(r"(?:\.|->)\s*add(?:Rect|SolidRect|SolidQuad|Line|RoundedRect|Border|Arc|Ring|Glyph|Text|Triangle)\s*\(|\bdraw::(?:Rect|Line)Primitive\b")


def strip(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def main(argv: list[str]) -> int:
    root = Path(argv[1]) if len(argv) > 1 else Path(__file__).resolve().parents[2]
    failures = []
    for name in FILES:
        path = root / name
        if not path.is_file():
            failures.append(f"{name}: missing")
            continue
        for number, line in enumerate(strip(path.read_text(encoding="utf-8")).splitlines(), 1):
            if FORBIDDEN.search(line):
                failures.append(f"{name}:{number}: host-drawn primitive: {line.strip()}")
    for failure in failures:
        print(failure, file=sys.stderr)
    if not failures:
        print("check_host_draws_nothing: the infusion host records only what compiled screens draw")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
