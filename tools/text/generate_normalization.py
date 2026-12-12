#!/usr/bin/env python3
"""Writes the tables of tools/text/Normalize.cpp from the committed Unicode Character Database.

The baker needs canonical decomposition, combining class and composition only for what its repertoire
can reach, and links no Unicode library (ADR-028 D1, D3). The inputs are the files under
tools/text/unicode/<version>/, not whatever this Python happens to carry. Run it after changing SCOPE or
the version, and commit the result; tests/text/ShapingTests.cpp holds the tables to the same files.
"""
import pathlib
import sys

UCD = pathlib.Path(__file__).resolve().parent / "unicode/16.0.0"
# What an accepted string can be made of: Latin (with IPA), Greek, Cyrillic, the combining diacriticals, and Hebrew and
# Arabic with their marks (ADR-088) and the Hebrew presentation forms, so that points are put in canonical order and
# Devanagari and Thai with their marks (ADR-090), so that a nukta and Thai marks are too, and
# an alef with a hamza composes. Every
# canonical composite built from these is tabled, wherever it lives (alpha + U+0313 is U+1F00, Greek Extended):
# NFC then composes it, and the baker's repertoire check refuses it, rather than a decomposed pair passing as NFC.
SCOPE = [(0x0020, 0x052F), (0x0590, 0x06FF), (0x0900, 0x097F), (0x0E00, 0x0E7F), (0x1E00, 0x1EFF), (0xFB1D, 0xFB4F)]
BEGIN, END = "// BEGIN GENERATED\n", "// END GENERATED\n"


def main() -> int:
    excluded = set()
    for line in (UCD / "CompositionExclusions.txt").read_text(encoding="utf-8").splitlines():
        if field := line.split("#")[0].strip():
            excluded.add(int(field, 16))
    combining, canonical = {}, {}
    for line in (UCD / "UnicodeData.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split(";")
        point = int(fields[0], 16)
        combining[point] = int(fields[3])
        if fields[5] and not fields[5].startswith("<"):
            canonical[point] = [int(p, 16) for p in fields[5].split()]

    def in_scope(point):
        return any(first <= point <= last for first, last in SCOPE)

    def expanded(point):
        parts = canonical.get(point)
        return [p for part in parts for p in expanded(part)] if parts else [point]

    decompositions, compositions = [], []
    classes = [(point, value) for point, value in combining.items() if value and in_scope(point)]
    for point, parts in canonical.items():
        if not all(in_scope(p) for p in expanded(point)):
            continue
        decompositions.append((point, parts[0], parts[1] if len(parts) > 1 else 0))
        # A primary composite: a pair that is not excluded and does not start with a mark.
        if len(parts) == 2 and point not in excluded and not combining.get(parts[0]) and not combining.get(point):
            compositions.append((parts[0], parts[1], point))
    def table(kind, name, rows):
        body = "".join("    {" + ", ".join(f"0x{v:04X}" for v in row) + "},\n" for row in rows)
        return f"constexpr std::array<{kind}, {len(rows)}> {name}{{{{\n{body}}}}};\n"
    generated = (table("Decomposition", "decompositions", sorted(decompositions))
                 + table("Composition", "compositions", sorted(compositions))
                 + table("CombiningClass", "combiningClasses", sorted(classes)))
    target = pathlib.Path(__file__).with_name("Normalize.cpp")
    text = target.read_text()
    head, rest = text.split(BEGIN)
    target.write_text(head + BEGIN + generated + END + rest.split(END)[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
