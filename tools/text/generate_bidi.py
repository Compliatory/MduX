#!/usr/bin/env python3
"""Writes the generated tables of Bidi.cpp from the committed Unicode 16.0.0 data (ADR-052)."""

import pathlib
import re
import sys

UCD = pathlib.Path(__file__).with_name("unicode") / "16.0.0"
BEGIN = "// BEGIN GENERATED\n"
END = "// END GENERATED\n"
LONG = {"Left_To_Right": "L", "Right_To_Left": "R", "Arabic_Letter": "AL", "European_Terminator": "ET",
        "Boundary_Neutral": "BN"}


def lines(name):
    return (UCD / name).read_text(encoding="utf-8").splitlines()


def span(field):
    first, _, last = field.partition("..")
    return int(first, 16), int(last or first, 16)


def ranges(values):
    """Consecutive code points of one value, as (first, last, value)."""
    out = []
    for point in sorted(values):
        value = values[point]
        if out and out[-1][1] + 1 == point and out[-1][2] == value:
            out[-1][1] = point
        else:
            out.append([point, point, value])
    return out


def table(kind, name, rows):
    body = "".join("    {" + ", ".join(row) + "},\n" for row in rows)
    return f"constexpr std::array<{kind}, {len(rows)}> {name}{{{{\n{body}}}}};\n"


def main() -> int:
    classes = {}
    # The @missing lines give unassigned code points their class, later lines over earlier ones; L is the base.
    for line in lines("DerivedBidiClass.txt"):
        if match := re.match(r"# @missing: ([0-9A-F.]+); (\w+)", line):
            first, last = span(match.group(1))
            if match.group(2) != "Left_To_Right":
                classes.update(dict.fromkeys(range(first, last + 1), LONG[match.group(2)]))
            else:
                for point in range(first, last + 1):
                    classes.pop(point, None)
    for line in lines("DerivedBidiClass.txt"):
        if data := line.split("#")[0].strip():
            field, value = (part.strip() for part in data.split(";"))
            first, last = span(field)
            for point in range(first, last + 1):
                if value == "L":
                    classes.pop(point, None)
                else:
                    classes[point] = value

    brackets = []
    for line in lines("BidiBrackets.txt"):
        if data := line.split("#")[0].strip():
            point, pair, kind = (part.strip() for part in data.split(";"))
            brackets.append((int(point, 16), int(pair, 16), kind == "o"))

    mirrors = []
    for line in lines("BidiMirroring.txt"):
        if data := line.split("#")[0].strip():
            point, other = (part.strip() for part in data.split(";"))
            mirrors.append((int(point, 16), int(other, 16)))

    mirrored = {}
    for line in lines("UnicodeData.txt"):
        fields = line.split(";")
        if fields[9] == "Y":
            mirrored[int(fields[0], 16)] = True

    generated = (
        table("ClassRange", "classRanges",
              [(f"0x{a:04X}", f"0x{b:04X}", f"Class::{v}") for a, b, v in ranges(classes)])
        + table("BracketRow", "brackets",
                [(f"0x{p:04X}", f"0x{q:04X}", "true" if o else "false") for p, q, o in sorted(brackets)])
        + table("Mirror", "mirrors", [(f"0x{p:04X}", f"0x{q:04X}") for p, q in sorted(mirrors)])
        + table("Range", "mirroredRanges", [(f"0x{a:04X}", f"0x{b:04X}") for a, b, _ in ranges(mirrored)]))
    target = pathlib.Path(__file__).with_name("Bidi.cpp")
    text = target.read_text()
    head, rest = text.split(BEGIN)
    target.write_text(head + BEGIN + generated + END + rest.split(END)[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
