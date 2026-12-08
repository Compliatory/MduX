#!/usr/bin/env python3
"""Writes the tables of include/mdux/medui/Compose.cppm from the committed Unicode Character Database.

The governed input boundary composes a mark onto the letter before it (ADR-053), over Latin, Greek and
Cyrillic only, and links no Unicode library. The inputs are the files under tools/text/unicode/<version>/.
Run it after changing SCOPE or the version, and commit the result; tests/medui/ComposeTests.cpp holds
what it composes to the baker's own normaliser.
"""
import pathlib
import sys

UCD = pathlib.Path(__file__).resolve().parent / "unicode/16.0.0"
TARGET = pathlib.Path(__file__).resolve().parents[2] / "include/mdux/medui/Compose.cppm"
# Marks are listed for every script. The bases composed onto: Latin (with IPA), Greek, Cyrillic, Latin Extended Additional, Greek Extended and the letterlike symbols
# NFC replaces by a letter.
SCOPE = [(0x0020, 0x02FF), (0x0370, 0x052F), (0x1E00, 0x1FFF), (0x2126, 0x212B)]
BEGIN, END = "// BEGIN GENERATED\n", "// END GENERATED\n"


def main() -> int:
    excluded = set()
    for line in (UCD / "CompositionExclusions.txt").read_text(encoding="utf-8").splitlines():
        if field := line.split("#")[0].strip():
            excluded.add(int(field, 16))
    combining, canonical, marks = {}, {}, []
    for line in (UCD / "UnicodeData.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split(";")
        point = int(fields[0], 16)
        combining[point] = int(fields[3])
        # General category M. No range of marks is written in UnicodeData.txt as a First/Last pair.
        if fields[2].startswith("M"):
            if marks and marks[-1][1] == point - 1:
                marks[-1][1] = point
            else:
                marks.append([point, point])
        if fields[5] and not fields[5].startswith("<"):
            canonical[point] = [int(p, 16) for p in fields[5].split()]

    def in_scope(point):
        return any(first <= point <= last for first, last in SCOPE)

    pairs, singletons = [], []
    for point, parts in canonical.items():
        mark_block = 0x0300 <= point <= 0x036F
        if len(parts) == 1 and (in_scope(point) or mark_block):
            singletons.append((point, parts[0]))
        elif len(parts) == 2 and point not in excluded and in_scope(parts[0]) and not combining.get(parts[0]) and 0x0300 <= parts[1] <= 0x036F:
            pairs.append((parts[0], parts[1], point))
    # A singleton may lead to another one; the table gives the end of the chain.
    by_scalar = dict(singletons)
    resolved = []
    for point, replacement in singletons:
        while replacement in by_scalar:
            replacement = by_scalar[replacement]
        resolved.append((point, replacement))

    def table(kind, name, rows):
        body = "".join("    {" + ", ".join(f"0x{v:04X}" for v in row) + "},\n" for row in rows)
        return f"constexpr std::array<{kind}, {len(rows)}> {name}{{{{\n{body}}}}};\n"

    # Letters no NFC text holds: composition exclusions (singletons, the listed ones, and a decomposition that
    # starts with a mark), and the non-marks that compose with what precedes them - the Hangul V and T jamo
    # and the second part of a composite that is not a mark.
    refused = {p for p, parts in canonical.items() if len(parts) == 1 or p in excluded or combining.get(parts[0])}
    refused |= {parts[1] for p, parts in canonical.items() if len(parts) == 2 and p not in excluded}
    refused |= set(range(0x1161, 0x1176)) | set(range(0x11A8, 0x11C3))
    apart = []
    for point in sorted(refused):
        if any(first <= point <= last for first, last in marks):
            continue
        if apart and apart[-1][1] == point - 1:
            apart[-1][1] = point
        else:
            apart.append([point, point])

    classes = [combining.get(point, 0) for point in range(0x0300, 0x0370)]
    rows = "".join("    " + ", ".join(str(v) for v in classes[i:i + 16]) + ",\n" for i in range(0, len(classes), 16))
    generated = ("// clang-format off\n"
                 + table("ScalarRange", "markRanges", marks)
                 + table("ScalarRange", "refusedRanges", apart)
                 + table("CanonicalPair", "canonicalPairs", sorted(pairs))
                 + table("CanonicalSingleton", "singletons", sorted(resolved))
                 + f"constexpr std::array<std::uint8_t, {len(classes)}> combiningClasses{{\n{rows}}};\n"
                 + "// clang-format on\n")
    text = TARGET.read_text(encoding="utf-8")
    head, rest = text.split(BEGIN)
    TARGET.write_text(head + BEGIN + generated + END + rest.split(END)[1], encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
