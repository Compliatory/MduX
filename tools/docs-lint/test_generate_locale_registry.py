#!/usr/bin/env python3
"""Tests for the locale registry's generator and gate (ADR-066)."""
import json
import shutil
import tempfile
import unittest
from pathlib import Path

import generate_locale_registry as registry

REPO = Path(__file__).resolve().parents[2]


class Registry(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.root)
        self.write("docs/i18n/locales.schema.json", (REPO / registry.SCHEMA).read_text(encoding="utf-8"))
        self.declare()
        self.write("recipes/font/ui.toml", '[locales]\nids = ["en-US"]\n')
        self.write("generated/font/ui/package.json", json.dumps({"locales": ["en-US"]}))
        self.write("generated/text/panel-en-us/package.json", json.dumps({"locale": "en-US"}))
        self.write("generated/screen/panel/verification.json", json.dumps({"renderScopes": ["en-US"]}))
        self.write("generated/screen/panel/package.json", json.dumps({"nodes": [{"kind": "Label"}]}))

    def write(self, relative, text):
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def declare(self, extra="", unimplemented="[]"):
        self.write("docs/i18n/locales.toml",
                   f'[tiers.1]\nshapingFeatures = ["cmap"]\nunimplemented = {unimplemented}\n'
                   '[locales."en-US"]\ntier = 1\nscript = "Latn"\ndirection = "ltr"\nadmission = "ADR-010"\n' + extra)

    def entry(self):
        built, problems = registry.build(self.root)
        self.assertEqual(problems, [])
        return built["locales"][0]

    def test_missing_evidence_is_a_gap_and_not_an_approval(self):
        entry = self.entry()
        self.assertFalse(entry["approved"])
        self.assertEqual(entry["gaps"], ["L4: no fixture corpus", "L4: no native reader has reviewed the corpus", "L6: no approval record"])
        self.assertEqual((entry["verifiedScreens"], entry["components"]), (["panel"], ["Label"]))

    def test_complete_evidence_approves_and_a_changed_corpus_withdraws_it(self):
        self.write("tests/vectors/locales/en-US.json", json.dumps({"font": "ui", "cases": [{}], "provenance": "by hand"}))
        self.write("record.md", "approved\n")
        digest = registry._digest(self.root / "tests/vectors/locales/en-US.json")
        self.declare('approvalRecord = "record.md"\n'
                     f'fixtureReview = {{ reviewer = "R", date = "2026-12-10", corpusSha256 = "{digest}" }}\n')
        self.assertTrue(self.entry()["approved"])
        self.write("tests/vectors/locales/en-US.json", json.dumps({"font": "ui", "cases": [{}, {}], "provenance": "by hand"}))
        self.assertEqual(self.entry()["gaps"], ["L4: the recorded review is of another corpus"])

    def test_a_locale_the_registry_does_not_admit_fails(self):
        for relative, text in [("recipes/font/other.toml", '[locales]\nids = ["de-DE"]\n'),
                               ("recipes/text/other.toml", '[package]\nlocale = "de-DE"\n'),
                               ("generated/text/other/package.json", json.dumps({"locale": "de-DE"}))]:
            with self.subTest(relative):
                self.write(relative, text)
                _, problems = registry.build(self.root)
                self.assertTrue(any("'de-DE'" in problem for problem in problems), problems)
                (self.root / relative).unlink()

    def test_check_refuses_a_stale_registry_and_writes_nothing(self):
        arguments = ["--root", str(self.root)]
        self.assertEqual(registry.main(arguments), 0)
        self.assertEqual(registry.main(arguments + ["--check"]), 0)
        before = (self.root / registry.REGISTRY).read_bytes()
        self.write("generated/text/panel-en-us/package.json", json.dumps({"locale": "en-US", "changed": True}))
        self.assertEqual(registry.main(arguments + ["--check"]), 1)
        self.assertEqual((self.root / registry.REGISTRY).read_bytes(), before)

    def test_the_committed_registry_is_current(self):
        self.assertEqual(registry.main(["--check", "--root", str(REPO)]), 0)


if __name__ == "__main__":
    unittest.main()
