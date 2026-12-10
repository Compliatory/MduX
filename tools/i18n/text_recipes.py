"""The translatable strings of a `recipes/text/*.toml` recipe, read and rewritten in place (ADR-067).

Host-only tool (ADR-004): standard library only, Python 3.11+. A rewrite changes the string literals it was
asked to change and nothing else, so a recipe whose strings do not change stays byte-identical.
"""
from __future__ import annotations

import json
import re
import tomllib
from dataclasses import dataclass

# [calendar] members that are words. `formats` and `firstDay` are configuration.
CALENDAR = ("patterns", "dayPeriods", "months", "monthsAbbreviated", "weekdays", "weekdaysAbbreviated",
            "fieldNames", "monthTitle")
_PLACEHOLDER = re.compile(r"\{[A-Za-z][A-Za-z0-9]*\}")
_LITERAL = re.compile(r'"(?:[^"\\\n]|\\.)*"')


@dataclass(frozen=True)
class Unit:
    """One translatable string: `id` is stable across locales, `where` is its (table, member, index)."""

    id: str
    text: str
    where: tuple[str, str, int | None]


def placeholders(text: str) -> list[str]:
    return sorted(_PLACEHOLDER.findall(text))


def units(source: str) -> list[Unit]:
    """Every translatable string of a text recipe, in the recipe's order."""
    document = tomllib.loads(source)
    found: list[Unit] = []

    strings = document.get("strings", {})
    for index, (key, value) in enumerate(zip(strings.get("keys", []), strings.get("values", []))):
        found.append(Unit(f"strings:{key}", value, ("strings", "values", index)))

    messages = document.get("messages", {})
    forms = messages.get("forms", [])
    for index, (key, form, value) in enumerate(zip(messages.get("keys", []), forms, messages.get("values", []))):
        found.append(Unit(f"messages:{key}.{form}", value, ("messages", "values", index)))

    slots = document.get("slots", {})
    for index, words in enumerate(slots.get("words", [])):
        if words:
            found.append(Unit(f"slots:{slots['messages'][index]}.{slots['names'][index]}", words, ("slots", "words", index)))

    calendar = document.get("calendar", {})
    formats = calendar.get("formats", [])
    for member in CALENDAR:
        value = calendar.get(member)
        if isinstance(value, str):
            found.append(Unit(f"calendar:{member}", value, ("calendar", member, None)))
        elif value is not None:
            for index, entry in enumerate(value):
                name = formats[index] if member == "patterns" else index
                found.append(Unit(f"calendar:{member}.{name}", entry, ("calendar", member, index)))
    return found


def _span(source: str, where: tuple[str, str, int | None]) -> tuple[int, int]:
    """The offsets of the string literal `where` names."""
    table, member, index = where
    header = re.search(rf"(?m)^\[{re.escape(table)}\][ \t]*(?:#.*)?$", source)
    if header is None:
        raise ValueError(f"no [{table}] table")
    assignment = re.compile(rf"(?m)^{re.escape(member)}[ \t]*=[ \t]*").search(source, header.end())
    following = re.compile(r"(?m)^\[").search(source, header.end())
    if assignment is None or (following is not None and assignment.start() > following.start()):
        raise ValueError(f"no '{member}' in [{table}]")
    position = assignment.end()
    if index is None:
        literal = _LITERAL.match(source, position)
        if literal is None:
            raise ValueError(f"[{table}] {member} is not a basic string")
        return literal.span()
    if source[position:position + 1] != "[":
        raise ValueError(f"[{table}] {member} is not an array")
    position += 1
    for _ in range(index + 1):
        while True:
            skipped = re.compile(r"[ \t\r\n,]+|#[^\n]*").match(source, position)
            if skipped is None:
                break
            position = skipped.end()
        literal = _LITERAL.match(source, position)
        if literal is None:
            raise ValueError(f"[{table}] {member}[{index}] is not a basic string")
        position = literal.end()
    return literal.span()


def rewrite(source: str, values: dict[str, str]) -> str:
    """`source` with the strings named in `values` replaced. A value equal to the current one writes nothing."""
    current = {unit.id: unit for unit in units(source)}
    changes = []
    for identifier, value in values.items():
        unit = current.get(identifier)
        if unit is None:
            raise ValueError(f"the recipe has no string '{identifier}'")
        if unit.text != value:
            changes.append((*_span(source, unit.where), value))
    for start, end, value in sorted(changes, reverse=True):
        source = source[:start] + json.dumps(value, ensure_ascii=False) + source[end:]
    # Fail closed: what was written has to be what was asked, whatever shape the recipe had.
    written = {unit.id: unit.text for unit in units(source)}
    for identifier, value in values.items():
        if written.get(identifier) != value:
            raise ValueError(f"'{identifier}' could not be rewritten")
    return source
