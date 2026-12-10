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
        self.write("generated/text/panel-en-us/package.json", json.dumps({"locale": "en-US", "atlas": "ui", "runs": []}))
        self.write("generated/shader/ui/package.json", "{}")
        self.write("generated/screen/panel/goldens.json", "{}")
        self.screen()
        self.plan()

    def write(self, relative, text):
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def declare(self, extra="", unimplemented="[]"):
        self.write("docs/i18n/locales.toml",
                   f'[tiers.1]\nshapingFeatures = ["cmap"]\nunimplemented = {unimplemented}\n'
                   '[locales."en-US"]\ntier = 1\nscript = "Latn"\ndirection = "ltr"\nadmission = "ADR-010"\n' + extra)

    def screen(self, sha=None, **extra):
        sha = sha or registry._digest(self.root / "generated/text/panel-en-us/package.json")
        self.write("generated/screen/panel/package.json", json.dumps({
            "approvedTextPackages": [{"locale": "en-US", "packageId": "panel-en-us", "packageSha256": sha}],
            "nodes": [{"kind": "Label"}], **extra}))

    def plan(self, finding="Held", change=None):
        files = [("screenPackage", "panel", "generated/screen/panel/package.json", None),
                 ("goldens", "panel", "generated/screen/panel/goldens.json", None),
                 ("shaderPackage", "ui", "generated/shader/ui/package.json", None),
                 ("textPackage", "panel-en-us", "generated/text/panel-en-us/package.json", "en-US"),
                 ("fontPackage", "ui", "generated/font/ui/package.json", "en-US")]
        document = {"kind": "screen", "id": "panel", "renderScopes": ["en-US"],
                    "inputs": [{"role": role, "id": name, "sha256": registry._digest(self.root / path),
                                **({"locale": locale} if locale else {})} for role, name, path, locale in files],
                    "outcomes": [{"scope": "en-US", "finding": finding}]}
        if change:
            change(document)
        self.write("generated/screen/panel/verification.json", json.dumps(document))

    def test_a_plan_with_something_missing_or_extra_does_not_count(self):
        unverified = "L5: no screen is verified in this locale"
        changes = {
            "no outcomes member": lambda d: d.pop("outcomes"),
            "empty outcomes": lambda d: d.update(outcomes=[]),
            "outcomes of another scope only": lambda d: d.update(outcomes=[{"scope": "fr-FR", "finding": "Held"}]),
            "no inputs member": lambda d: d.pop("inputs"),
            "empty inputs": lambda d: d.update(inputs=[]),
            "no screen package": lambda d: d["inputs"].pop(0),
            "no goldens": lambda d: d["inputs"].pop(1),
            "no shader": lambda d: d["inputs"].pop(2),
            "no text package": lambda d: d["inputs"].pop(3),
            "no font": lambda d: d["inputs"].pop(4),
            "a repeated input": lambda d: d["inputs"].append(dict(d["inputs"][0])),
            "an unknown role": lambda d: d["inputs"].append({"role": "other", "id": "x"}),
            "an unknown role in another locale": lambda d: d["inputs"].append({"role": "other", "id": "x", "locale": "fr-FR"}),
            "a screen package of another screen": lambda d: d["inputs"][0].update(id="elsewhere"),
            "a text input without its locale": lambda d: d["inputs"][3].pop("locale"),
            "no kind": lambda d: d.pop("kind"),
            "another screen's plan": lambda d: d.update(id="elsewhere"),
        }
        self.assertNotIn(unverified, self.entry()["gaps"])
        for what, change in changes.items():
            with self.subTest(what):
                self.plan(change=change)
                self.assertIn(unverified, self.entry()["gaps"])

    def test_a_stale_or_failed_verification_does_not_count(self):
        stale = "L5: no screen is verified in this locale"
        self.assertNotIn(stale, self.entry()["gaps"])
        self.plan("Failed")
        self.assertIn(stale, self.entry()["gaps"])
        for relative in ("generated/screen/panel/package.json", "generated/text/panel-en-us/package.json", "generated/font/ui/package.json"):
            with self.subTest(relative):
                self.plan()
                original = (self.root / relative).read_text(encoding="utf-8")
                self.write(relative, original + " ")
                self.assertIn(stale, self.entry()["gaps"])
                self.write(relative, original)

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
        digest = registry._digest(self.root / "tests/vectors/locales/en-US.json")
        self.record()
        self.declare('approvalRecord = "record.json"\n' + self.review(digest))
        self.assertTrue(self.entry()["approved"])
        self.write("tests/vectors/locales/en-US.json", json.dumps({"font": "ui", "cases": [{}, {}], "provenance": "by hand"}))
        self.assertEqual(self.entry()["gaps"], ["L4: the recorded review is of another corpus"])

    def review(self, corpus):
        names = {kind: f'[{{ id = "{name}", sha256 = "{registry._digest(self.root / "generated" / kind / name / "package.json")}" }}]'
                 for kind, name in (("font", "ui"), ("text", "panel-en-us"))}
        return (f'fixtureReview = {{ reviewer = "R", date = "2026-12-10", corpusSha256 = "{corpus}", '
                f'fonts = {names["font"]}, packages = {names["text"]} }}\n')

    def test_a_rebaked_package_withdraws_the_review(self):
        self.write("tests/vectors/locales/en-US.json", json.dumps({"font": "ui", "cases": [{}], "provenance": "by hand"}))
        self.declare(self.review(registry._digest(self.root / "tests/vectors/locales/en-US.json")))
        stale = "L4: the recorded review is of other packages"
        self.assertNotIn(stale, self.entry()["gaps"])
        self.write("generated/text/panel-en-us/package.json", json.dumps({"locale": "en-US", "changed": True}))
        self.assertIn(stale, self.entry()["gaps"])

    def test_a_screen_approving_an_older_text_package_is_a_gap(self):
        self.screen(sha="0" * 64)
        self.plan()
        self.assertIn("L5: not verified in this locale with its current packages: panel", self.entry()["gaps"])

    def record(self, **changes):
        recipe = self.root / "recipes/text/panel-en-us.toml"
        if not recipe.is_file():
            self.write("recipes/text/panel-en-us.toml", '[package]\nlocale = "en-US"\n[strings]\nkeys = ["STR-A"]\nvalues = ["A"]\n')
        if recipe.is_file():
            self.write("generated/text/panel-en-us/report.json", json.dumps({"recipe": {"path": "recipes/text/panel-en-us.toml", "sha256": registry._digest(recipe)}}))
        packages = {kind: [{"id": name, "sha256": registry._digest(self.root / "generated" / kind / name / "package.json")}]
                    for kind, name in (("font", "ui"), ("text", "panel-en-us"))}
        self.write("record.json", json.dumps({"locale": "en-US", "reviewer": "R", "competence": "synthetic", "date": "2026-12-10",
                                              "fonts": packages["font"], "packages": packages["text"],
                                              "strings": {"panel-en-us": registry.string_digests(recipe)},
                                              **changes}))

    def test_a_changed_string_fails_the_lint_until_approved_again(self):
        self.record()
        self.declare('approvalRecord = "record.json"\n')
        self.assertFalse(any(gap.startswith("L6") for gap in self.entry()["gaps"]))
        self.write("recipes/text/panel-en-us.toml",
                   '[package]\nlocale = "en-US"\n[strings]\nkeys = ["STR-A"]\nvalues = ["Changed"]\n')
        self.write("generated/text/panel-en-us/package.json", json.dumps({"locale": "en-US", "changed": True}))
        built, problems = registry.build(self.root)
        self.assertTrue(any("withdrawn" in problem and "strings:STR-A" in problem for problem in problems), problems)
        self.assertFalse(built["locales"][0]["approved"])

    def test_wording_edited_without_a_re_bake_withdraws_the_approval(self):
        self.record()
        self.declare('approvalRecord = "record.json"\n')
        self.write("recipes/text/panel-en-us.toml",
                   '[package]\nlocale = "en-US"\n[strings]\nkeys = ["STR-A"]\nvalues = ["Changed"]\n')
        _, problems = registry.build(self.root)
        self.assertTrue(any("withdrawn" in problem and "strings:STR-A" in problem for problem in problems), problems)

    def test_a_changed_source_wording_withdraws_a_translation_approval(self):
        recipe = '[package]\nlocale = "{}"\n[strings]\nkeys = ["STR-A"]\nvalues = ["{}"]\n'
        self.write("recipes/text/panel-en-us.toml", recipe.format("en-US", "Stop"))
        source = self.root / "recipes/text/panel-en-us.toml"
        self.write("generated/text/panel-en-us/report.json",
                   json.dumps({"recipe": {"path": "recipes/text/panel-en-us.toml", "sha256": registry._digest(source)}}))
        self.write("recipes/text/panel-fr-fr.toml", recipe.format("fr-FR", "Arrêt"))
        baked = self.root / "recipes/text/panel-fr-fr.toml"
        self.write("generated/text/panel-fr-fr/report.json", json.dumps({"recipe": {"path": "recipes/text/panel-fr-fr.toml", "sha256": registry._digest(baked)}}))
        packages = [{"id": "panel-fr-fr", "sha256": "0"}]
        self.write("record.json", json.dumps({
            "reviewer": "R", "competence": "synthetic", "date": "2026-12-10", "locale": "fr-FR", "fonts": [], "packages": packages,
            "strings": {"panel-fr-fr": registry.string_digests(baked)},
            "sourceStrings": {"panel-en-us": registry.string_digests(self.root / "recipes/text/panel-en-us.toml")}}))
        problems = lambda: registry._record_problems(self.root, self.root / "record.json", "fr-FR", [], packages)
        self.assertEqual(problems(), [])
        self.write("recipes/text/panel-en-us.toml", recipe.format("en-US", "Start"))
        self.assertTrue(any("is gone or not baked" in problem for problem in problems()), problems())
        self.write("generated/text/panel-en-us/report.json",
                   json.dumps({"recipe": {"path": "recipes/text/panel-en-us.toml", "sha256": registry._digest(source)}}))
        self.assertTrue(any("strings:STR-A" in problem for problem in problems()), problems())
        (self.root / "recipes/text/panel-en-us.toml").unlink()
        self.assertTrue(any("is gone or not baked" in problem for problem in problems()), problems())

    def test_a_record_without_a_reviewer_fails_the_lint(self):
        self.record()
        document = json.loads((self.root / "record.json").read_text(encoding="utf-8"))
        del document["reviewer"]
        self.write("record.json", json.dumps(document))
        self.declare('approvalRecord = "record.json"\n')
        _, problems = registry.build(self.root)
        self.assertTrue(any("names no reviewer" in problem for problem in problems), problems)

    def test_an_approval_record_without_a_reviewer_or_a_date_fails_the_lint(self):
        self.declare('approvalRecord = "record.json"\n')
        for changes in ({"reviewer": ""}, {"date": None}, {"date": "today"}):
            with self.subTest(changes):
                self.record(**changes)
                _, problems = registry.build(self.root)
                self.assertTrue(any("withdrawn" in problem for problem in problems), problems)

    def test_a_screen_drawing_the_locale_but_not_verified_in_it_is_a_gap(self):
        self.write("generated/screen/other/package.json", json.dumps({"approvedTextPackages": [{"locale": "en-US"}], "nodes": []}))
        self.write("generated/screen/other/verification.json", json.dumps({"renderScopes": []}))
        self.assertIn("L5: not verified in this locale with its current packages: other", self.entry()["gaps"])

    def test_the_old_admission_covers_no_new_locale(self):
        self.declare('[locales."de-DE"]\ntier = 1\nscript = "Latn"\ndirection = "ltr"\nadmission = "ADR-010"\n')
        _, problems = registry.build(self.root)
        self.assertTrue(any("'de-DE'" in problem for problem in problems), problems)

    def test_a_review_without_a_reviewer_and_date_is_refused(self):
        for review in ('{ corpusSha256 = "' + "0" * 64 + '" }', '{ reviewer = "R", date = "today", corpusSha256 = "' + "0" * 64 + '" }'):
            with self.subTest(review):
                self.declare(f"fixtureReview = {review}\n")
                _, problems = registry.build(self.root)
                self.assertTrue(any("fixtureReview" in problem for problem in problems), problems)

    def test_a_locale_the_registry_does_not_admit_fails(self):
        for relative, text in [("recipes/font/other.toml", '[locales]\nids = ["de-DE"]\n'),
                               ("recipes/text/other.toml", '[package]\nlocale = "de-DE"\n'),
                               ("generated/text/other/package.json", json.dumps({"locale": "de-DE"})),
                               ("generated/keyboard/other/package.json", json.dumps({"locale": "de-DE"}))]:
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
