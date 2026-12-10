#!/usr/bin/env python3
"""Translation exchange and approval records (ADR-067).

Host-only tool (ADR-004): standard library only, Python 3.11+. It reads and writes files of this tree and
sends nothing anywhere. It translates nothing.

    exchange.py export --locale fr-FR --output fr-FR.xlf
    exchange.py import fr-FR.xlf
    exchange.py record --locale fr-FR --reviewer NAME --competence TEXT --date YYYY-MM-DD

`export` writes an XLIFF 2.0 subset: one <file> per text recipe family, one <unit> per string with its
screen context. `import` writes the targets back into the text recipes; it bakes nothing, so the baker and
the budgets still judge every string. `record` writes the approval record of a review a named person made:
it holds the digests of what was reviewed, and is not itself that review.
"""
from __future__ import annotations

import argparse
import datetime
import functools
import json
import sys
import tomllib
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.sax.saxutils import escape, quoteattr

sys.path.insert(0, str(Path(__file__).resolve().parent))
from text_recipes import placeholders, rewrite, units  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "docs-lint"))
from generate_locale_registry import _packages as registry_packages, source_recipe, string_digests, unbaked  # noqa: E402

SOURCE_LOCALE = "en-US"
NAMESPACE = "urn:oasis:names:tc:xliff:document:2.0"
APPROVALS = "software_development_file/translation-approvals"


def families(root: Path, locale: str) -> list[tuple[str, Path]]:
    suffix = f"-{locale.lower()}.toml"
    return [(path.name.removesuffix(suffix), path) for path in sorted((root / "recipes" / "text").glob(f"*{suffix}"))]


def source_units(root: Path, family: str) -> dict:
    path = root / "recipes" / "text" / f"{family}-{SOURCE_LOCALE.lower()}.toml"
    return {unit.id: unit for unit in units(path.read_text(encoding="utf-8"))}


def source_for(identifier: str, sources: dict):
    """The source string behind `identifier`; a plural form the source language lacks reads its `other`."""
    found = sources.get(identifier)
    if found is None and identifier.startswith("messages:"):
        found = sources.get(identifier.rpartition(".")[0] + ".other")
    return found


def _mentions(value, key: str) -> bool:
    if isinstance(value, dict):
        return any(_mentions(entry, key) for entry in value.values())
    if isinstance(value, list):
        return any(_mentions(entry, key) for entry in value)
    return value == key


@functools.lru_cache(maxsize=None)
def _toml(path: Path) -> dict:
    return tomllib.loads(path.read_text(encoding="utf-8"))


@functools.lru_cache(maxsize=None)
def _nodes(path: Path) -> list:
    return json.loads(path.read_text(encoding="utf-8")).get("nodes", [])


def context(root: Path, family: str, identifier: str) -> list[str]:
    """Where a string is shown: screen, node, component and the box the compiler gave it."""
    table, _, name = identifier.partition(":")
    key = name if table == "strings" else name.rpartition(".")[0]
    if table == "calendar":
        return []
    found = []
    package_id = f"{family}-{SOURCE_LOCALE.lower()}"
    text = _toml(root / "recipes" / "text" / f"{package_id}.toml")
    limits = ""
    wrap, elide = text.get("wrap", {}), text.get("elide", {})
    if key in wrap.get("keys", []):
        limits += f", wrapped at {wrap['maxWidths'][wrap['keys'].index(key)]} px"
    if key in elide.get("keys", []):
        limits += f", at most {elide['maxLines'][elide['keys'].index(key)]} lines"
    for recipe in sorted((root / "recipes" / "screen").glob("*.toml")):
        packages = _toml(recipe).get("text", {}).get("packages", [])
        bundle = root / "generated" / "screen" / recipe.stem / "package.json"
        if not any(Path(path).parent.name == package_id for path in packages) or not bundle.is_file():
            continue
        for node in _nodes(bundle):
            if _mentions(node.get("spec", {}), key):
                bounds = node["bounds"]
                found.append(f"{recipe.stem}/{node['id']} ({node['kind']}) {bounds['width']}x{bounds['height']} px{limits}")
    return found


def export(root: Path, locale: str) -> str:
    out = ['<?xml version="1.0" encoding="UTF-8"?>',
           f'<xliff xmlns="{NAMESPACE}" version="2.0" srcLang="{SOURCE_LOCALE}" trgLang={quoteattr(locale)}>']
    for family, path in families(root, locale):
        sources = source_units(root, family)
        out.append(f"  <file id={quoteattr(family)}>")
        for unit in units(path.read_text(encoding="utf-8")):
            source = source_for(unit.id, sources)
            if source is None:
                raise ValueError(f"{path.name}: '{unit.id}' has no {SOURCE_LOCALE} source")
            out.append(f"    <unit id={quoteattr(unit.id)}>")
            where = context(root, family, unit.id)
            if where:
                out.append("      <notes>")
                out += [f'        <note category="context">{escape(line)}</note>' for line in where]
                out.append("      </notes>")
            out.append(f'      <segment><source xml:space="preserve">{escape(source.text)}</source>'
                       f'<target xml:space="preserve">{escape(unit.text)}</target></segment>')
            out.append("    </unit>")
        out.append("  </file>")
    if len(out) == 2:
        raise ValueError(f"no text recipe for '{locale}'")
    out.append("</xliff>")
    return "\n".join(out) + "\n"


def _text(element) -> str:
    if len(element):
        raise ValueError(f"inline codes are outside the subset ({element[0].tag.rpartition('}')[2]})")
    return element.text or ""


def parse(document: bytes) -> tuple[str, dict[str, dict[str, tuple[str, str]]]]:
    """The target locale and, per family, each unit's (source, target). Anything else is refused."""
    # No document type: the exchange file comes from outside, and entity expansion is how XML attacks.
    if b"<!DOCTYPE" in document or b"<!ENTITY" in document or document.startswith((b"\xff\xfe", b"\xfe\xff")):
        raise ValueError("the file declares a document type or is not UTF-8")
    root = ET.fromstring(document.decode("utf-8-sig").encode("utf-8"))
    tag = "{" + NAMESPACE + "}"
    if root.tag != f"{tag}xliff" or root.get("version") != "2.0" or root.get("srcLang") != SOURCE_LOCALE:
        raise ValueError(f"not an XLIFF 2.0 file from {SOURCE_LOCALE}")
    locale = root.get("trgLang", "")
    found: dict[str, dict[str, tuple[str, str]]] = {}
    for file in root:
        if file.tag != f"{tag}file" or not file.get("id") or file.get("id") in found:
            raise ValueError("expected uniquely named <file> elements")
        entries = found[file.get("id")] = {}
        for unit in file:
            segments = unit.findall(f"{tag}segment")
            if unit.tag != f"{tag}unit" or not unit.get("id") or unit.get("id") in entries or len(segments) != 1:
                raise ValueError(f"{file.get('id')}: expected uniquely named <unit> elements of one <segment>")
            if [child.tag for child in unit] not in ([f"{tag}segment"], [f"{tag}notes", f"{tag}segment"]):
                raise ValueError(f"{file.get('id')}/{unit.get('id')}: a unit holds its notes and one segment, and nothing else")
            # Nothing is skipped over: an element this subset does not read is a refusal, not a silent loss.
            if [child.tag for child in segments[0]] != [f"{tag}source", f"{tag}target"]:
                raise ValueError(f"{file.get('id')}/{unit.get('id')}: a segment holds one source then one target, and nothing else")
            source, target = segments[0]
            entries[unit.get("id")] = (_text(source), _text(target))
    return locale, found


def apply(root: Path, document: bytes) -> list[Path]:
    """Writes the targets into the recipes and returns those that changed. Nothing is written on any refusal."""
    locale, found = parse(document)
    paths = dict(families(root, locale))
    if not paths:
        raise ValueError(f"'{locale}' has no text recipe; a locale is added by hand, with its admission")
    pending: list[tuple[Path, str]] = []
    for family, entries in found.items():
        if family not in paths:
            raise ValueError(f"no text recipe '{family}' for {locale}")
        path = paths[family]
        current = path.read_text(encoding="utf-8")
        sources = source_units(root, family)
        values = {}
        for identifier, (source, target) in entries.items():
            expected = source_for(identifier, sources)
            if expected is None or expected.text != source:
                raise ValueError(f"{family}/{identifier}: the source is not the tree's; export again")
            # Composed or not is left as the translator wrote it: the baker normalises (ADR-039).
            if not target:
                raise ValueError(f"{family}/{identifier}: the target is empty")
            if placeholders(target) != placeholders(source):
                raise ValueError(f"{family}/{identifier}: the target's placeholders are not the source's")
            values[identifier] = target
        written = rewrite(current, values)
        if written != current:
            pending.append((path, written))
    for path, written in pending:
        path.write_text(written, encoding="utf-8", newline="\n")
    return [path for path, _ in pending]


def record(root: Path, locale: str, reviewer: str, competence: str, date: str) -> str:
    if not reviewer.strip() or not competence.strip():
        raise ValueError("a record names its reviewer and their competence")
    datetime.date.fromisoformat(date)
    texts = registry_packages(root, "text", locale)
    if not texts:
        raise ValueError(f"no committed text package for '{locale}'")
    keyboards = registry_packages(root, "keyboard", locale)
    # The source packages too: the catalogue shows what is baked, and the record digests what the recipe says.
    reviewed = [entry["id"] for entry in texts]
    if locale != SOURCE_LOCALE:
        reviewed += [source_recipe(root, entry["id"], locale).stem for entry in texts]
    stale = [name for name in reviewed if unbaked(root, name)]
    stale += [entry["id"] for entry in keyboards if unbaked(root, entry["id"], "keyboard")]
    if stale:
        raise ValueError(f"re-bake before recording: not baked from their recipes: {', '.join(stale)}")
    strings = {entry["id"]: string_digests(root / "recipes" / "text" / f"{entry['id']}.toml") for entry in texts}
    # The keyboard packages carry the locale's keys, so the record approves them with its words (ADR-066).
    packages = texts + keyboards
    document = {"schemaVersion": 1, "locale": locale, "reviewer": reviewer, "competence": competence, "date": date,
                "fonts": registry_packages(root, "font", locale), "packages": packages, "strings": strings}
    if locale != SOURCE_LOCALE:
        sources = [source_recipe(root, entry["id"], locale) for entry in texts]
        document["sourceStrings"] = {path.stem: string_digests(path) for path in sources}
    return json.dumps(document, indent=2, ensure_ascii=False) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    commands = parser.add_subparsers(dest="command", required=True)
    exporting = commands.add_parser("export")
    exporting.add_argument("--locale", required=True)
    exporting.add_argument("--output", type=Path, required=True)
    importing = commands.add_parser("import")
    importing.add_argument("file", type=Path)
    recording = commands.add_parser("record")
    for name in ("locale", "reviewer", "competence", "date"):
        recording.add_argument(f"--{name}", required=True)
    arguments = parser.parse_args(argv)
    try:
        if arguments.command == "export":
            arguments.output.write_text(export(arguments.root, arguments.locale), encoding="utf-8", newline="\n")
        elif arguments.command == "import":
            for path in apply(arguments.root, arguments.file.read_bytes()):
                print(f"wrote {path.relative_to(arguments.root).as_posix()}; re-bake and re-verify before committing")
        else:
            target = arguments.root / APPROVALS / f"{arguments.locale}.json"
            document = record(arguments.root, arguments.locale, arguments.reviewer, arguments.competence, arguments.date)
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(document, encoding="utf-8", newline="\n")
            print(f"wrote {target.relative_to(arguments.root).as_posix()}; name it in docs/i18n/locales.toml")
    except (ValueError, OSError, ET.ParseError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
