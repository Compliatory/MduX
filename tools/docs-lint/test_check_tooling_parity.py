#!/usr/bin/env python3
"""Tests for check_tooling_parity.py: each kind of gap is reported, and the tree has none."""
import json
import shutil
import tempfile
import unittest
from pathlib import Path

import check_tooling_parity as parity

ROOT = Path(__file__).resolve().parents[2]


class ToolingParity(unittest.TestCase):
    def setUp(self) -> None:
        self._temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self._temporary.cleanup)
        self.root = Path(self._temporary.name)
        for relative in (parity.GRAMMAR, parity.SKILL, parity.PREVIEW, parity.PREVIEW_DOC, parity.STUDIO):
            target = self.root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / relative, target)
        for relative in (parity.SCREENS, parity.SOURCES):
            shutil.copytree(ROOT / relative, self.root / relative)

    def edit(self, relative: str, old: str, new: str) -> None:
        path = self.root / relative
        text = path.read_text(encoding="utf-8")
        self.assertIn(old, text)
        path.write_text(text.replace(old, new), encoding="utf-8")

    def reported(self, needle: str, **kwargs) -> None:
        found = parity.violations(self.root, **kwargs)
        self.assertTrue(any(needle in line for line in found), f"{needle!r} not in {found}")

    def test_the_tree_has_no_gap(self) -> None:
        self.assertEqual(parity.violations(self.root), [])

    def test_a_new_component_must_bring_its_tooling(self) -> None:
        path = self.root / parity.GRAMMAR
        grammar = json.loads(path.read_text(encoding="utf-8"))
        grammar["components"].append({"name": "Novelty"})
        path.write_text(json.dumps(grammar), encoding="utf-8")
        self.reported(f"Novelty: {parity.SKILL}")
        self.reported("Novelty: no committed screen")
        self.reported("Novelty: FIXTURES")

    def test_a_stated_fixture_table_must_exist_everywhere(self) -> None:
        fixtures = dict(parity.FIXTURES, Label="captions")
        self.reported("accepts no 'captions'", fixtures=fixtures)
        self.reported("does not document the 'captions'", fixtures=fixtures)
        self.reported("does not map it", fixtures=fixtures)

    def test_a_stale_entry_is_reported(self) -> None:
        self.reported("which the grammar does not list", fixtures=dict(parity.FIXTURES, Gone=None))

    def test_an_unexplained_code_is_reported(self) -> None:
        (self.root / parity.SOURCES / "Stray.cpp").write_text('report("MDUX-X999");\n', encoding="utf-8")
        self.reported("MDUX-X999")


if __name__ == "__main__":
    unittest.main()
