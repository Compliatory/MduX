#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""Every component of the `.medui` dictionary appears on a page of the component gallery (#516).

The dictionary is `docs/medui/grammar.json`, which the compiler emits from its own tables. The pages are
the `recipes/screen/gallery-*` sources, which the build compiles. A component added to the dictionary
and shown on no page fails here, which is what keeps the gallery a complete review aid.

A component counts as shown when it opens a block in a page's source. The shell screen does not count:
its controls are the gallery's own and are not there to be looked at.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

SHELL = "gallery-shell"
# A component is a name opening a block at the start of a line. `layout: Vertical {` is a property.
BLOCK_RE = re.compile(r"^\s*([A-Z][A-Za-z0-9]*)\s*\{", re.MULTILINE)
COMMENT_RE = re.compile(r"//[^\n]*")


def dictionary(root: Path) -> set[str]:
    grammar = json.loads((root / "docs/medui/grammar.json").read_text(encoding="utf-8"))
    return {component["name"] for component in grammar["components"]}


def shown(root: Path) -> set[str]:
    found: set[str] = set()
    for folder in sorted((root / "recipes/screen").glob("gallery-*")):
        if not folder.is_dir() or folder.name == SHELL:
            continue
        # A page the build does not compile shows nothing.
        if not (root / "recipes/screen" / f"{folder.name}.toml").is_file():
            continue
        for source in sorted(folder.glob("*.medui")):
            found.update(BLOCK_RE.findall(COMMENT_RE.sub("", source.read_text(encoding="utf-8"))))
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
