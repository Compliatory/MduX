#!/usr/bin/env python3
"""Writes the generated table of Joining.cpp from the committed Unicode 16.0.0 data (ADR-088).

`ArabicShaping.txt` lists the code points whose Joining_Type is not Non_Joining by default. The file's own header says
the rest: a code point it does not list is Transparent when its General_Category is Mn, Me or Cf, and Non_Joining
otherwise. Both halves are computed here, so the table holds every Joining_Type that is not U and nothing is looked up
from a platform's character database.

    generate_joining.py          rewrites Joining.cpp
    generate_joining.py --check  fails when Joining.cpp is not what the data produces
"""

import hashlib
import pathlib
import sys

UCD = pathlib.Path(__file__).with_name("unicode") / "16.0.0"
BEGIN = "// BEGIN GENERATED\n"
END = "// END GENERATED\n"
NAMES = {"U": "NonJoining", "L": "Left", "R": "Right", "D": "Dual", "C": "JoinCausing", "T": "Transparent"}


def main() -> int:
    types = {}
    for line in (UCD / "ArabicShaping.txt").read_text(encoding="utf-8").splitlines():
        data = line.split("#")[0].strip()
        if not data:
            continue
        point, _name, kind, _group = (part.strip() for part in data.split(";"))
        types[int(point, 16)] = kind
    last_first = None
    for line in (UCD / "UnicodeData.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split(";")
        point, name, category = int(fields[0], 16), fields[1], fields[2]
        if name.endswith(", First>"):
            last_first = point
            continue
        first = last_first if name.endswith(", Last>") and last_first is not None else point
        last_first = None
        if category in ("Mn", "Me", "Cf"):
            for each in range(first, point + 1):
                types.setdefault(each, "T")
    rows = []
    for point in sorted(types):
        kind = types[point]
        if kind == "U":
            continue  # the default, and a binary search that finds nothing says it
        if rows and rows[-1][1] + 1 == point and rows[-1][2] == kind:
            rows[-1][1] = point
        else:
            rows.append([point, point, kind])
    digest = hashlib.sha256((UCD / "ArabicShaping.txt").read_bytes()).hexdigest()
    body = "".join(f"    {{0x{a:04X}, 0x{b:04X}, Type::{NAMES[k]}}},\n" for a, b, k in rows)
    generated = (f'constexpr std::string_view shapingDigest = "{digest}";\n'
                 f"constexpr std::array<Row, {len(rows)}> rows{{{{\n{body}}}}};\n")
    target = pathlib.Path(__file__).with_name("Joining.cpp")
    text = target.read_text()
    head, rest = text.split(BEGIN)
    updated = head + BEGIN + generated + END + rest.split(END)[1]
    if "--check" in sys.argv:
        if updated != text:
            print("tools/text/Joining.cpp is not what generate_joining.py writes from the committed data", file=sys.stderr)
            return 1
        return 0
    target.write_text(updated)
    return 0


if __name__ == "__main__":
    sys.exit(main())
