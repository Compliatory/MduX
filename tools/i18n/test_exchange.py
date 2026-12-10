"""Tests for the exchange format, approval records and pseudo-locale strings (ADR-067)."""
from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import exchange  # noqa: E402
from pseudo import dressed, pseudo  # noqa: E402
from text_recipes import rewrite, units  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]

RECIPE = """[package]
id = "x"

[strings]
keys   = ["STR-A", "STR-B"] # the keys
values = [
    "One, two",  # a comment with a "quote"
    "Quote \\" here",
]

[calendar]
formats    = ["DateFull"]
patterns   = ["{day} {monthName}"]
firstDay   = "monday"
monthTitle = "{monthName} {year}"
"""


class Variants(unittest.TestCase):
    def test_each_alternative_is_lengthened(self):
        written = dressed("slots:K.n", "saline|glucose", 1.3, set()).split("|")
        self.assertEqual(len(written), 2)
        self.assertGreater(len(written[0]), len("saline"))
        self.assertGreater(len(written[1]), len("glucose"))


class Rewriting(unittest.TestCase):
    def test_only_the_named_literal_changes(self):
        written = rewrite(RECIPE, {"strings:STR-B": "Deux", "strings:STR-A": "One, two"})
        self.assertEqual(written, RECIPE.replace('"Quote \\" here"', '"Deux"'))
        self.assertEqual(rewrite(RECIPE, {unit.id: unit.text for unit in units(RECIPE)}), RECIPE)
        self.assertIn('monthTitle = "{year}"', rewrite(RECIPE, {"calendar:monthTitle": "{year}"}))

    def test_an_unknown_string_is_refused(self):
        with self.assertRaises(ValueError):
            rewrite(RECIPE, {"strings:STR-C": "x"})


class Exchange(unittest.TestCase):
    def test_round_trip_changes_no_committed_recipe(self):
        for locale in ("en-US", "fr-FR", "ru-RU", "vi-VN"):
            with self.subTest(locale=locale):
                document = exchange.export(ROOT, locale).encode("utf-8")
                parsed_locale, files = exchange.parse(document)
                self.assertEqual(parsed_locale, locale)
                for family, path in exchange.families(ROOT, locale):
                    current = path.read_text(encoding="utf-8")
                    targets = {key: target for key, (_, target) in files[family].items()}
                    self.assertEqual(set(targets), {unit.id for unit in units(current)})
                    self.assertEqual(rewrite(current, targets), current)

    def test_import_refuses_and_writes_nothing(self):
        document = exchange.export(ROOT, "fr-FR")
        before = {path: path.read_bytes() for _, path in exchange.families(ROOT, "fr-FR")}
        cases = {
            "a stale source": document.replace(">MEDIUM</source>", ">MIDDLE</source>"),
            "an inline code": document.replace(">MOYENNE</target>", '><ph id="1"/></target>'),
            "a second target": document.replace(">MOYENNE</target>", ">MOYENNE</target><target>x</target>"),
            "an ignorable beside the segment": document.replace("</segment>", "</segment><ignorable/>", 1),
            "an empty target": document.replace(">MOYENNE</target>", "></target>"),
            "a document type": document.replace("?>\n", '?>\n<!DOCTYPE x [<!ENTITY a "b">]>\n', 1),
            "a lost placeholder": document.replace("{count} message en attente", "un message en attente"),
        }
        for name, changed in cases.items():
            with self.subTest(name):
                self.assertNotEqual(changed, document)
                with self.assertRaises(ValueError):
                    exchange.apply(ROOT, changed.encode("utf-8"))
        self.assertEqual(before, {path: path.read_bytes() for path in before})

    def test_a_record_names_a_person_and_the_digests(self):
        with self.assertRaises(ValueError):
            exchange.record(ROOT, "fr-FR", " ", "none", "2026-01-01")
        with self.assertRaises(ValueError):
            exchange.record(ROOT, "qps-ploc", "A Person", "nurse", "2026-01-01")
        # The shape the registry's gate reads. Synthetic, and written nowhere.
        document = json.loads(exchange.record(ROOT, "fr-FR", "Nobody", "a test", "2026-01-01"))
        ids = [entry["id"] for entry in document["packages"]]
        self.assertIn("latin-fr-fr", ids)
        self.assertEqual(sorted(document["strings"]), sorted(name for name in ids if (ROOT / "recipes" / "text" / f"{name}.toml").is_file()))
        self.assertTrue(document["fonts"])


class Pseudo(unittest.TestCase):
    def test_expands_by_the_factor_and_keeps_placeholders(self):
        made = pseudo("Ventilation {rate}", 1.3, {ord("é")})
        self.assertIn("{rate}", made)
        self.assertGreaterEqual(sum(c.isalpha() for c in made.replace("{rate}", "")), 15)
        self.assertIn("é", made)
        self.assertNotIn("í", made)


if __name__ == "__main__":
    unittest.main()
