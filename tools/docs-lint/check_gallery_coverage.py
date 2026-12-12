#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""Every component of the `.medui` dictionary appears on a page of the component gallery (#516).

The dictionary is `docs/medui/grammar.json`, which the compiler emits from its own tables. The pages are
the screens the build compiles: each `mdux_compile_screen()` call of the root `CMakeLists.txt` naming a
`gallery-*` recipe, and the one `.medui` source that recipe states. A component added to the dictionary
and shown on no page fails here, which is what keeps the gallery a complete review aid.

A component counts as shown when it opens a block in a page's source. The shell screen does not count:
its controls are the gallery's own and are not there to be looked at.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

SHELL = "recipes/screen/gallery-shell.toml"
# Components the gallery cannot hold, each with the committed screen it is reviewed on instead. The gallery is a
# product of many screens, and a ScreenLock may only be on a frame or on a product's only screen (ADR-083).
REVIEWED_ELSEWHERE = {"ScreenLock": "recipes/screen/lock-panel.toml"}
# A component is a name opening a block at the start of a line. `layout: Vertical {` is a property.
BLOCK_RE = re.compile(r"^\s*([A-Z][A-Za-z0-9]*)\s*\{", re.MULTILINE)
COMMENT_RE = re.compile(r"//[^\n]*")
# One screen registration, and the gallery recipe it compiles.
COMPILE_RE = re.compile(r"^mdux_compile_screen\((.*?)^\)", re.DOTALL | re.MULTILINE)
RECIPE_RE = re.compile(r"^\s*RECIPE\s+(recipes/screen/gallery-[A-Za-z0-9-]+\.toml)\s*$", re.MULTILINE)


def dictionary(root: Path) -> set[str]:
    grammar = json.loads((root / "docs/medui/grammar.json").read_text(encoding="utf-8"))
    return {component["name"] for component in grammar["components"]}


def compiled_pages(root: Path) -> list[str]:
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    recipes = [found.group(1) for call in COMPILE_RE.findall(cmake) if (found := RECIPE_RE.search(call))]
    return [recipe for recipe in recipes if recipe != SHELL]


def blocks(root: Path, recipe: str) -> list[str]:
    source = tomllib.loads((root / recipe).read_text(encoding="utf-8"))["package"]["source"]
    return BLOCK_RE.findall(COMMENT_RE.sub("", (root / source).read_text(encoding="utf-8")))


def shown(root: Path) -> set[str]:
    found: set[str] = set()
    for recipe in compiled_pages(root):
        found.update(blocks(root, recipe))
    for name, recipe in REVIEWED_ELSEWHERE.items():
        if (root / recipe).is_file() and name in blocks(root, recipe):
            found.add(name)
    return found


def check(root: Path) -> list[str]:
    missing = sorted(dictionary(root) - shown(root))
    return [f"component '{name}' of the dictionary appears on no gallery page" for name in missing]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    problems = check(parser.parse_args().root)
    for problem in problems:
        print(f"check_gallery_coverage: {problem}", file=sys.stderr)
    if not problems:
        print("check_gallery_coverage: every dictionary component is on a gallery page")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
