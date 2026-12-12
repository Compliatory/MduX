#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""Tests for check_gallery_coverage.py."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import check_gallery_coverage as gallery  # noqa: E402


class GalleryCoverageTests(unittest.TestCase):
    def tree(self, components: list[str], pages: dict[str, str], registered: list[str] | None = None) -> Path:
        root = Path(tempfile.mkdtemp())
        (root / "docs/medui").mkdir(parents=True)
        (root / "docs/medui/grammar.json").write_text(
            json.dumps({"components": [{"name": name} for name in components]}), encoding="utf-8")
        for name, source in pages.items():
            (root / "recipes/screen" / name).mkdir(parents=True)
            (root / "recipes/screen" / name / "Page.medui").write_text(source, encoding="utf-8")
            (root / "recipes/screen" / f"{name}.toml").write_text(
                f'[package]\nsource = "recipes/screen/{name}/Page.medui"\n', encoding="utf-8")
        (root / "CMakeLists.txt").write_text("".join(
            f"mdux_compile_screen(\n    ID {name}\n    RECIPE recipes/screen/{name}.toml\n)\n"
            for name in (pages if registered is None else registered)), encoding="utf-8")
        return root

    def test_a_component_on_a_page_is_covered(self):
        root = self.tree(["Row", "Button"], {"gallery-a": "Row {\n    Button {\n    }\n}\n"})
        self.assertEqual(gallery.check(root), [])

    def test_a_new_component_fails(self):
        root = self.tree(["Button", "Gizmo"], {"gallery-a": "Button {\n}\n"})
        self.assertEqual(gallery.check(root), ["component 'Gizmo' of the dictionary appears on no gallery page"])

    def test_a_comment_does_not_show_a_component(self):
        root = self.tree(["Button"], {"gallery-a": "// Button {\n"})
        self.assertEqual(len(gallery.check(root)), 1)

    def test_the_shell_does_not_count(self):
        root = self.tree(["Button"], {"gallery-shell": "Button {\n}\n"})
        self.assertEqual(len(gallery.check(root)), 1)

    def test_a_page_the_build_does_not_compile_does_not_count(self):
        root = self.tree(["Button"], {"gallery-b": "Button {\n}\n"}, registered=[])
        self.assertEqual(len(gallery.check(root)), 1)

    def test_a_source_no_recipe_names_does_not_count(self):
        root = self.tree(["Button"], {"gallery-a": "Row {\n}\n"})
        (root / "recipes/screen/gallery-a/Unused.medui").write_text("Button {\n}\n", encoding="utf-8")
        self.assertEqual(len(gallery.check(root)), 1)

    def test_a_component_reviewed_elsewhere_still_needs_its_screen(self):
        root = self.tree(["ScreenLock"], {"gallery-a": "Row {\n}\n"})
        self.assertEqual(len(gallery.check(root)), 1)
        screen = root / "recipes/screen/lock-panel"
        screen.mkdir(parents=True)
        (screen / "Page.medui").write_text("ScreenLock {\n}\n", encoding="utf-8")
        (root / "recipes/screen/lock-panel.toml").write_text(
            '[package]\nsource = "recipes/screen/lock-panel/Page.medui"\n', encoding="utf-8")
        self.assertEqual(gallery.check(root), [])

    def test_this_repository_is_covered(self):
        self.assertEqual(gallery.check(Path(__file__).resolve().parents[2]), [])


if __name__ == "__main__":
    unittest.main()
