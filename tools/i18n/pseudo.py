#!/usr/bin/env python3
"""The pseudo-locale gate (ADR-067): every committed screen, baked and verified with its source strings
accented and expanded.

Host-only tool (ADR-004): standard library only, Python 3.11+. Everything is written under --work, a copy of
`recipes/` and `generated/`: the pseudo strings are never committed, never shipped and never approvable.

    pseudo.py --root <repo> --work <dir> --textbake <exe> --meduic <exe> --verify-bake <exe> --verify <exe>
              --screen <id> [--screen <id> ...] [--factor 1.3]
"""
from __future__ import annotations

import argparse
import json
import math
import shutil
import subprocess
import sys
import tomllib
import unicodedata
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from text_recipes import _PLACEHOLDER, rewrite, units  # noqa: E402

SOURCE_LOCALE = "en-US"
# Accented forms from the approved repertoire; one is used only where the recipe's font bakes it.
ACCENTS = {"a": "á", "c": "ç", "e": "é", "i": "í", "n": "ñ", "o": "ö", "u": "ü", "y": "ý",
           "A": "Á", "C": "Ç", "E": "É", "I": "Í", "N": "Ñ", "O": "Ö", "U": "Ü"}
FACTOR = 1.3
# Abbreviations are bounded by convention, not by the sentence they came from: accented, never lengthened.
ABBREVIATIONS = ("calendar:monthsAbbreviated.", "calendar:weekdaysAbbreviated.", "calendar:dayPeriods.",
                 "calendar:fieldNames.")


def pseudo(text: str, factor: float, glyphs: set[int]) -> str:
    """`text` accented and lengthened to at least `factor` times its letters, placeholders untouched."""
    parts, last = [], 0
    for match in _PLACEHOLDER.finditer(text):
        parts += [(text[last:match.start()], True), (match.group(), False)]
        last = match.end()
    parts.append((text[last:], True))

    letters = sum(1 for part, plain in parts if plain for character in part if character.isalpha())
    extra = math.ceil(letters * factor) - letters
    out = []
    for part, plain in parts:
        if not plain:
            out.append(part)
            continue
        for character in part:
            accented = ACCENTS.get(character, character)
            character = accented if ord(accented) in glyphs else character
            out.append(character)
            # Repeating a letter of the string itself needs no glyph the atlas does not hold.
            if character.isalpha() and extra > 0:
                share = min(extra, math.ceil(factor) - 1 or 1)
                out.append(character * share)
                extra -= share
    return unicodedata.normalize("NFC", "".join(out))


def dressed(identifier: str, text: str, factor: float, glyphs: set[int]) -> str:
    """One unit's pseudo form. A variant slot's words are alternatives, each lengthened on its own."""
    factor = 1.0 if identifier.startswith(ABBREVIATIONS) else factor
    parts = text.split("|") if identifier.startswith("slots:") else [text]
    return "|".join(pseudo(part, factor, glyphs) for part in parts)


def font_glyphs(root: Path, font: str) -> set[int]:
    document = json.loads((root / font).read_text(encoding="utf-8"))
    return {glyph["codePoint"] for glyph in document.get("glyphs", [])}


def _run(command: list[str], cwd: Path) -> str | None:
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode == 0:
        return None
    # Never empty: a silent failure must not read as success to the `or` chain over stale outputs.
    return (result.stdout + result.stderr).strip() or f"{command[0]} exited {result.returncode} and said nothing"


SCRATCH_MARK = ".pseudo-scratch"


def prepare(root: Path, work: Path) -> None:
    # `work` is deleted whole, so only a directory this tool made, or an empty one, is ever deleted.
    target = work.resolve()
    inputs = [(root / name).resolve() for name in ("recipes", "generated", "assets")]
    if root.resolve().is_relative_to(target) or any(target.is_relative_to(each) or each.is_relative_to(target) for each in inputs):
        raise SystemExit(f"error: --work {work} is the source tree, contains it or lies among its inputs")
    if work.exists():
        if not (work / SCRATCH_MARK).is_file() and (not work.is_dir() or any(work.iterdir())):
            raise SystemExit(f"error: --work {work} holds files this tool did not write")
        shutil.rmtree(work)
    work.mkdir(parents=True)
    (work / SCRATCH_MARK).write_text("Made by tools/i18n/pseudo.py, which deletes this directory.\n", encoding="utf-8")
    for name in ("recipes", "generated", "assets"):
        if (root / name).is_dir():
            shutil.copytree(root / name, work / name)


def screen_texts(work: Path, screen: str) -> list[str]:
    """The ids of the source-locale text packages the screen approves."""
    recipe = tomllib.loads((work / "recipes" / "screen" / f"{screen}.toml").read_text(encoding="utf-8"))
    suffix = SOURCE_LOCALE.lower()
    return [Path(path).parent.name for path in recipe.get("text", {}).get("packages", [])
            if Path(path).parent.name.endswith(suffix)]


def bake_text(work: Path, package: str, factor: float, textbake: str) -> str | None:
    """Re-bakes one source-locale package from its pseudo strings, in place of the committed one."""
    recipe = work / "recipes" / "text" / f"{package}.toml"
    source = recipe.read_text(encoding="utf-8")
    document = tomllib.loads(source)
    # A string may be drawn in any of the recipe's role fonts, so an accent has to be baked in all of them.
    fonts = {document["package"]["font"], *document.get("fonts", {}).get("packages", [])}
    glyphs = set.intersection(*(font_glyphs(work, font) for font in fonts))
    values = {unit.id: dressed(unit.id, unit.text, factor, glyphs) for unit in units(source)}
    recipe.write_text(rewrite(source, values), encoding="utf-8", newline="\n")
    return _run([textbake, "bake", f"recipes/text/{package}.toml", f"generated/text/{package}"], work)


def check_screen(work: Path, screen: str, tools: argparse.Namespace) -> str | None:
    out = f"generated/screen/{screen}"
    return (_run([tools.meduic, "bake", f"recipes/screen/{screen}.toml", out], work)
            or _run([tools.verify_bake, "bake", f"recipes/screen/{screen}.toml", out], work)
            or _run([tools.verify, f"--screen={out}", "--locales=all"], work))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--textbake", required=True)
    parser.add_argument("--meduic", required=True)
    parser.add_argument("--verify-bake", required=True)
    parser.add_argument("--verify", required=True)
    parser.add_argument("--screen", action="append", required=True)
    parser.add_argument("--factor", type=float, default=FACTOR)
    arguments = parser.parse_args(argv)

    prepare(arguments.root, arguments.work)
    failures: dict[str, str] = {}
    baked: dict[str, str | None] = {}
    for screen in arguments.screen:
        for package in screen_texts(arguments.work, screen):
            if package not in baked:
                baked[package] = bake_text(arguments.work, package, arguments.factor, arguments.textbake)
            if baked[package] is not None:
                failures[screen] = baked[package]
        if screen not in failures:
            problem = check_screen(arguments.work, screen, arguments)
            if problem is not None:
                failures[screen] = problem
    for screen, problem in failures.items():
        print(f"error: the pseudo-locale (factor {arguments.factor}) does not fit '{screen}':\n{problem}", file=sys.stderr)
    if not failures:
        shutil.rmtree(arguments.work)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
