#!/usr/bin/env python3
"""Writes the generated table of LineBreak.cpp from the committed Unicode 16.0.0 data (ADR-089).

UAX #14 reads, for every code point, its Line_Break class (`LineBreak.txt`), whether its East_Asian_Width is F, W or H
(`EastAsianWidth.txt`), whether it is Extended_Pictographic and unassigned (`emoji-data.txt`, `UnicodeData.txt`), and
whether its General_Category is Pi or Pf, and whether it is a mark that canonical ordering may move (Canonical_Combining_Class
not 0) which the algorithm does not treat as a combining mark, and whether it is a decimal digit (General_Category Nd). Rule LB1 is applied here, so the table holds only resolved classes: AI, SG and
XX become AL, SA becomes CM for a nonspacing or spacing mark and AL otherwise, and CJ becomes NS (the strict
line-breaking of ADR-089 decision 3). Defaults the data files state in prose or in `@missing` lines are applied here and
nowhere else, so a code point no file lists is classed as the data says and nothing is looked up from a platform.

    generate_linebreak.py          rewrites LineBreak.cpp
    generate_linebreak.py --check  fails when LineBreak.cpp is not what the data produces
"""

import hashlib
import pathlib
import re
import sys

UCD = pathlib.Path(__file__).with_name("unicode") / "16.0.0"
BEGIN = "// BEGIN GENERATED\n"
END = "// END GENERATED\n"
LAST = 0x10FFFF
FILES = ("LineBreak.txt", "EastAsianWidth.txt", "emoji-data.txt", "UnicodeData.txt")
# The classes a table row may hold: every Line_Break value that LB1 leaves.
CLASSES = ("BK", "CR", "LF", "CM", "NL", "WJ", "ZW", "GL", "SP", "ZWJ", "B2", "BA", "BB", "HY", "CB", "CL", "CP", "EX",
           "IN", "NS", "OP", "QU", "IS", "NU", "PO", "PR", "SY", "AK", "AL", "AP", "AS", "EB", "EM", "H2", "H3", "HL",
           "ID", "JL", "JV", "JT", "RI", "VF", "VI")
# The prose defaults of LineBreak.txt's header, for code points the file does not list.
PROSE_DEFAULTS = ((0x3400, 0x4DBF, "ID"), (0x4E00, 0x9FFF, "ID"), (0xF900, 0xFAFF, "ID"), (0x20000, 0x2FFFD, "ID"),
                  (0x30000, 0x3FFFD, "ID"), (0x1F000, 0x1FAFF, "ID"), (0x1FC00, 0x1FFFD, "ID"), (0x20A0, 0x20CF, "PR"))


def span(field):
    first, _, last = field.strip().partition("..")
    return int(first, 16), int(last or first, 16)


def data(name):
    for line in (UCD / name).read_text(encoding="utf-8").splitlines():
        text = line.split("#")[0].strip()
        if text:
            yield text


def line_break():
    """(class of each code point, set of code points the file lists)."""
    classes = ["XX"] * (LAST + 1)
    listed = bytearray(LAST + 1)
    for text in data("LineBreak.txt"):
        field, value = (part.strip() for part in text.split(";"))
        first, last = span(field)
        for point in range(first, last + 1):
            classes[point] = value
            listed[point] = 1
    for first, last, value in PROSE_DEFAULTS:
        for point in range(first, last + 1):
            if not listed[point]:
                classes[point] = value
    return classes


def categories():
    """General_Category and Canonical_Combining_Class of each code point; Cn and 0 for those UnicodeData.txt does not list."""
    result = ["Cn"] * (LAST + 1)
    combining = [0] * (LAST + 1)
    first = None
    for text in data("UnicodeData.txt"):
        fields = text.split(";")
        point, name, category = int(fields[0], 16), fields[1], fields[2]
        if name.endswith(", First>"):
            first = point
            continue
        for each in range(first if name.endswith(", Last>") and first is not None else point, point + 1):
            result[each] = category
            combining[each] = int(fields[3])
        first = None
    return result, combining


def wide():
    """East_Asian_Width F, W or H, over the file's own @missing lines (later lines over earlier ones)."""
    values = ["N"] * (LAST + 1)
    for line in (UCD / "EastAsianWidth.txt").read_text(encoding="utf-8").splitlines():
        if match := re.match(r"# @missing: ([0-9A-F.]+); (\w+)", line):
            first, last = span(match.group(1))
            for point in range(first, last + 1):
                values[point] = match.group(2)
    for text in data("EastAsianWidth.txt"):
        field, value = (part.strip() for part in text.split(";"))
        first, last = span(field)
        for point in range(first, last + 1):
            values[point] = value.split()[0]
    return [value in ("F", "W", "H") for value in values]


def pictographic():
    result = [False] * (LAST + 1)
    for text in data("emoji-data.txt"):
        field, value = (part.strip() for part in text.split(";"))
        if value == "Extended_Pictographic":
            first, last = span(field)
            for point in range(first, last + 1):
                result[point] = True
    return result


def table():
    classes = line_break()
    (general, combining), east, pictograph = categories(), wide(), pictographic()
    rows = []
    for point in range(LAST + 1):
        cls = classes[point]
        category = general[point]
        if cls in ("AI", "SG", "XX"):
            cls = "AL"
        elif cls == "SA":
            cls = "CM" if category in ("Mn", "Mc") else "AL"
        elif cls == "CJ":
            cls = "NS"
        flags = ((1 if east[point] else 0) | (2 if pictograph[point] and category == "Cn" else 0)
                 | (4 if category == "Pi" else 0) | (8 if category == "Pf" else 0)
                 | (16 if combining[point] != 0 and cls != "CM" else 0) | (32 if category == "Nd" else 0))
        if rows and rows[-1][1] == cls and rows[-1][2] == flags:
            rows[-1][0] = point
        else:
            rows.append([point, cls, flags])
    return rows


def main() -> int:
    rows = table()
    names = {"LineBreak.txt": "lineBreakDigest", "EastAsianWidth.txt": "eastAsianWidthDigest",
             "emoji-data.txt": "emojiDataDigest", "UnicodeData.txt": "unicodeDataDigest"}
    generated = "".join(f'constexpr std::string_view {names[name]} = "{hashlib.sha256((UCD / name).read_bytes()).hexdigest()}";\n'
                        for name in FILES)
    body = "".join(f"    {{0x{last:05X}, Class::{cls}, {flags}}},\n" for last, cls, flags in rows)
    generated += f"constexpr std::array<Row, {len(rows)}> rows{{{{\n{body}}}}};\n"
    target = pathlib.Path(__file__).with_name("LineBreak.cpp")
    text = target.read_text()
    head, rest = text.split(BEGIN)
    updated = head + BEGIN + generated + END + rest.split(END)[1]
    if "--check" in sys.argv:
        if updated != text:
            print("tools/text/LineBreak.cpp is not what generate_linebreak.py writes from the committed data", file=sys.stderr)
            return 1
        return 0
    target.write_text(updated)
    return 0


if __name__ == "__main__":
    sys.exit(main())
