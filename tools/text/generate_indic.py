#!/usr/bin/env python3
"""Writes the generated table of Indic.cpp from the committed Unicode 16.0.0 Indic category data (ADR-090).

`IndicSyllabicCategory.txt` and `IndicPositionalCategory.txt` give each code point of the Devanagari and Thai blocks the
category the syllable clusterer and the mark-stacking rules read. The table holds the two blocks only (U+0900..U+097F and
U+0E00..U+0E7F): any other code point is Other / NA by the files' own `@missing` lines, which this generator applies and
nowhere else, so nothing is looked up from a platform. A value a file uses that the C++ enumerations do not name stops the
generator rather than being dropped.

    generate_indic.py          rewrites Indic.cpp
    generate_indic.py --check  fails when Indic.cpp is not what the data produces
"""

import hashlib
import pathlib
import sys

UCD = pathlib.Path(__file__).with_name("unicode") / "16.0.0"
BEGIN = "// BEGIN GENERATED\n"
END = "// END GENERATED\n"
BLOCKS = ((0x0900, 0x097F), (0x0E00, 0x0E7F))
FILES = ("IndicSyllabicCategory.txt", "IndicPositionalCategory.txt")
# Every value the two files use, in the order of the C++ enumerations (Indic.cppm).
SYLLABIC = ("Other", "Avagraha", "Bindu", "Brahmi_Joining_Number", "Cantillation_Mark", "Consonant", "Consonant_Dead",
            "Consonant_Final", "Consonant_Head_Letter", "Consonant_Initial_Postfixed", "Consonant_Killer", "Consonant_Medial",
            "Consonant_Placeholder", "Consonant_Preceding_Repha", "Consonant_Prefixed", "Consonant_Subjoined",
            "Consonant_Succeeding_Repha", "Consonant_With_Stacker", "Gemination_Mark", "Invisible_Stacker", "Joiner",
            "Modifying_Letter", "Non_Joiner", "Nukta", "Number", "Number_Joiner", "Pure_Killer", "Register_Shifter",
            "Reordering_Killer", "Syllable_Modifier", "Tone_Letter", "Tone_Mark", "Virama", "Visarga", "Vowel",
            "Vowel_Dependent", "Vowel_Independent")
POSITIONAL = ("NA", "Bottom", "Bottom_And_Left", "Bottom_And_Right", "Left", "Left_And_Right", "Overstruck", "Right", "Top",
              "Top_And_Bottom", "Top_And_Bottom_And_Left", "Top_And_Bottom_And_Right", "Top_And_Left", "Top_And_Left_And_Right",
              "Top_And_Right", "Visual_Order_Left")


def span(field):
    first, _, last = field.strip().partition("..")
    return int(first, 16), int(last or first, 16)


def column(name, allowed, default):
    """Value of every code point of the two blocks, from one file."""
    values = {}
    for line in (UCD / name).read_text(encoding="utf-8").splitlines():
        text = line.split("#")[0].strip()
        if not text:
            continue
        field, value = (part.strip() for part in text.split(";"))
        if value not in allowed:
            raise SystemExit(f"{name}: value {value} is not in the enumeration of Indic.cppm")
        first, last = span(field)
        for point in range(first, last + 1):
            if any(low <= point <= high for low, high in BLOCKS):
                values[point] = value
    return lambda point: values.get(point, default)


def table():
    syllabic = column(FILES[0], SYLLABIC, "Other")
    positional = column(FILES[1], POSITIONAL, "NA")
    rows = []
    for low, high in BLOCKS:
        for point in range(low, high + 1):
            row = (syllabic(point), positional(point))
            if rows and tuple(rows[-1][1:]) == row and rows[-1][0] == point - 1:
                rows[-1][0] = point
            else:
                rows.append([point, *row])
    return rows


def main() -> int:
    rows = table()
    generated = "".join(f'constexpr std::string_view {name}Digest = "{hashlib.sha256((UCD / file).read_bytes()).hexdigest()}";\n'
                        for name, file in (("syllabic", FILES[0]), ("positional", FILES[1])))
    camel = lambda name: name.replace("_", "")  # Vowel_Dependent is Syllabic::VowelDependent
    body = "".join(f"    {{0x{last:04X}, Syllabic::{camel(isc)}, Positional::{camel(ipc)}}},\n" for last, isc, ipc in rows)
    generated += f"constexpr std::array<Row, {len(rows)}> rows{{{{\n{body}}}}};\n"
    target = pathlib.Path(__file__).with_name("Indic.cpp")
    text = target.read_text()
    head, rest = text.split(BEGIN)
    updated = head + BEGIN + generated + END + rest.split(END)[1]
    if "--check" in sys.argv:
        if updated != text:
            print("tools/text/Indic.cpp is not what generate_indic.py writes from the committed data", file=sys.stderr)
            return 1
        return 0
    target.write_text(updated)
    return 0


if __name__ == "__main__":
    sys.exit(main())
