#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""Tests for generate_gallery_matrix.py: a cell is verified only by evidence, and a cell without evidence fails."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import generate_gallery_matrix as matrix  # noqa: E402

LOCALES = ["en-US", "fr-FR"]
THEMES = ["dark", "light"]
SCRIPT = Path(__file__).resolve().parent / "generate_gallery_matrix.py"


def write(path: Path, content) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content if isinstance(content, str) else json.dumps(content), encoding="utf-8")


class Tree:
    """A minimal committed tree: one gallery page showing a Button (operated) and a Label (static)."""

    def __init__(self, interaction=("Disabled", "Focused"), quality=("Stale",)) -> None:
        self.root = Path(tempfile.mkdtemp())
        root = self.root
        enum = lambda name, members: f"enum class {name} : std::uint8_t {{\n" + "".join(f"    {m},  ///< x\n" for m in members) + "};\n"
        write(root / "include/mdux/medui/Screen.cppm",
              enum("InteractionState", ("Enabled",) + tuple(interaction)) + enum("DataQuality", ("Valid",) + tuple(quality)))
        write(root / "docs/medui/grammar.json", {"components": [
            {"name": "Button", "stateCarriers": [{"states": "InteractionState"}], "dataQuality": {"applicability": "excluded", "reason": "operated"}},
            {"name": "Label", "stateCarriers": [], "dataQuality": {"applicability": "excluded", "reason": "fixed text"}},
        ]})
        write(root / "docs/medui/component-inventory.json", {"components": [{"name": "Label", "criteria": {}}]})
        write(root / "docs/i18n/locales.json", {"locales": [{"locale": l, "approved": False, "admission": "ADR-010"} for l in LOCALES]})
        for theme in THEMES:
            write(root / f"generated/theme/{theme}/package.json", "{}")
        write(root / "CMakeLists.txt", "mdux_compile_screen(\n    ID gallery-a\n    RECIPE recipes/screen/gallery-a.toml\n)\n")
        write(root / "recipes/screen/gallery-a.toml", '[package]\nsource = "recipes/screen/gallery-a/A.medui"\n')
        write(root / "recipes/screen/gallery-a/A.medui", "Button {\n}\nLabel {\n}\n")
        bundle = root / "generated/screen/gallery-a"
        write(bundle / "package.json", {"approvedTextPackages": [{"locale": l} for l in LOCALES],
                                        "nodes": [{"id": "go", "kind": "Button"}, {"id": "say", "kind": "Label"}]})
        states = [{"nodeId": "go", "state": f"interaction:{s}", "theme": t, "refused": ""} for s in interaction for t in ["", *THEMES]]
        write(bundle / "states.json", {"goldens": states})
        outcomes = [{"check": "InkContainment", "finding": "Held", "nodeId": "say", "scope": l} for l in LOCALES]
        for locale in LOCALES:
            for s in interaction:
                for check in matrix.STATE_CHECKS:
                    outcomes.append({"check": check, "finding": "Held", "nodeId": "go", "scope": locale, "state": f"interaction:{s}"})
        write(bundle / "verification.json", {"outcomes": outcomes, "renderScopes": LOCALES})
        runs = []
        for theme in ["", *THEMES]:
            for direction in matrix.DIRECTIONS:
                for locale in LOCALES:
                    sha, held, total = matrix.digest(outcomes, locale)
                    runs.append({"theme": theme, "direction": direction, "locale": locale, "passed": True, "held": held, "obligations": total, "outcomesSha256": sha})
        write(bundle / "appearances.json", {"runs": runs})

    def edit(self, name: str, change) -> None:
        path = self.root / "generated/screen/gallery-a" / name
        document = json.loads(path.read_text(encoding="utf-8"))
        change(document)
        path.write_text(json.dumps(document), encoding="utf-8")

    def build(self) -> dict:
        return matrix.build(self.root)


def row(built: dict, component: str, state: str) -> dict:
    entry = next(c for c in built["components"] if c["name"] == component)
    return next(r for r in entry["states"] if r["state"] == state)


class GalleryMatrixTests(unittest.TestCase):
    def test_every_cell_with_evidence_is_verified(self):
        built = Tree().build()
        self.assertEqual(built["totals"]["missing"], 0)
        self.assertEqual(row(built, "Button", "interaction:Focused")["cells"], "V" * 8)
        self.assertEqual(matrix.missing_cells(built), [])

    def test_a_state_the_component_does_not_carry_is_not_applicable_with_its_reason(self):
        built = Tree().build()
        reason = row(built, "Label", "interaction:Focused")
        self.assertEqual(reason["status"], "not-applicable")
        self.assertIn("InteractionState", reason["reason"])
        self.assertEqual(row(built, "Label", "quality:Stale")["reason"], "fixed text")

    def test_a_missing_appearance_run_makes_its_cells_missing(self):
        tree = Tree()
        tree.edit("appearances.json", lambda d: d["runs"].remove(next(r for r in d["runs"] if (r["theme"], r["direction"], r["locale"]) == ("dark", "rtl", "fr-FR"))))
        built = tree.build()
        self.assertGreater(built["totals"]["missing"], 0)
        self.assertIn("Button / default / dark / fr-FR / rtl", matrix.missing_cells(built))

    def test_a_missing_appearances_file_is_missing_never_verified(self):
        tree = Tree()
        (tree.root / "generated/screen/gallery-a/appearances.json").unlink()
        self.assertEqual(row(tree.build(), "Button", "default")["cells"], "M" * 8)

    def test_an_appearance_that_did_not_hold_everything_is_not_verified(self):
        tree = Tree()
        tree.edit("appearances.json", lambda d: next(r for r in d["runs"] if r["theme"] == "dark").update(held=0))
        self.assertGreater(tree.build()["totals"]["missing"], 0)

    def test_a_run_that_did_not_pass_is_not_verified_even_if_every_outcome_held(self):
        tree = Tree()
        tree.edit("appearances.json", lambda d: next(r for r in d["runs"] if r["theme"] == "dark").update(passed=False))
        self.assertGreater(tree.build()["totals"]["missing"], 0)

    def test_a_run_with_no_verdict_is_not_verified(self):
        tree = Tree()
        tree.edit("appearances.json", lambda d: [r.pop("passed") for r in d["runs"]])
        self.assertEqual(row(tree.build(), "Button", "default")["cells"], "M" * 8)

    def test_an_appearance_over_other_obligations_than_the_committed_ones_is_not_verified(self):
        tree = Tree()
        tree.edit("appearances.json", lambda d: next(r for r in d["runs"] if r["theme"] == "dark").update(outcomesSha256="0" * 64))
        self.assertGreater(tree.build()["totals"]["missing"], 0)

    def test_a_new_theme_with_no_run_fails(self):
        tree = Tree()
        write(tree.root / "generated/theme/amber/package.json", "{}")
        self.assertIn("amber", tree.build()["axes"]["themes"])
        self.assertGreater(tree.build()["totals"]["missing"], 0)

    def test_a_new_approved_locale_with_no_run_fails(self):
        tree = Tree()
        registry = json.loads((tree.root / "docs/i18n/locales.json").read_text(encoding="utf-8"))
        registry["locales"].append({"locale": "de-DE", "approved": True, "admission": "ADR-099"})
        write(tree.root / "docs/i18n/locales.json", registry)
        self.assertIn("de-DE", tree.build()["axes"]["locales"])
        self.assertGreater(tree.build()["totals"]["missing"], 0)

    def test_a_candidate_locale_nothing_approves_is_not_an_axis(self):
        tree = Tree()
        registry = json.loads((tree.root / "docs/i18n/locales.json").read_text(encoding="utf-8"))
        registry["locales"].append({"locale": "ar-SA", "approved": False, "admission": "ADR-088"})
        write(tree.root / "docs/i18n/locales.json", registry)
        self.assertNotIn("ar-SA", tree.build()["axes"]["locales"])

    def test_a_new_state_in_the_closed_set_with_no_evidence_fails(self):
        tree = Tree()
        write(tree.root / "include/mdux/medui/Screen.cppm",
              "enum class InteractionState : std::uint8_t {\n Enabled,\n Disabled,\n Focused,\n Hovered,\n};\n"
              "enum class DataQuality : std::uint8_t {\n Valid,\n Stale,\n};\n")
        self.assertIn("Button / interaction:Hovered / dark / en-US / ltr", matrix.missing_cells(tree.build()))

    def test_a_state_golden_the_runtime_refused_is_not_a_verified_state(self):
        tree = Tree()
        tree.edit("states.json", lambda d: [g.update(refused="no") for g in d["goldens"] if g["state"] == "interaction:Focused"])
        self.assertEqual(row(tree.build(), "Button", "interaction:Focused")["cells"], "M" * 8)

    def test_a_state_mark_check_that_did_not_hold_is_not_verified(self):
        tree = Tree()
        tree.edit("verification.json", lambda d: next(o for o in d["outcomes"] if o.get("state") == "interaction:Disabled" and o["scope"] == "en-US").update(finding="Failed"))
        self.assertIn("M", row(tree.build(), "Button", "interaction:Disabled")["cells"])

    def test_a_component_shown_on_no_page_has_only_missing_cells(self):
        tree = Tree()
        write(tree.root / "recipes/screen/gallery-a/A.medui", "Label {\n}\n")
        self.assertEqual(row(tree.build(), "Button", "default")["cells"], "M" * 8)

    def test_a_state_outside_both_closed_sets_stops_the_generator(self):
        tree = Tree()
        tree.edit("states.json", lambda d: d["goldens"].append({"nodeId": "go", "state": "interaction:Glowing", "theme": "", "refused": ""}))
        with self.assertRaises(SystemExit):
            tree.build()

    def test_check_fails_for_a_stale_matrix_and_passes_when_current(self):
        tree = Tree()
        run = lambda *extra: subprocess.run([sys.executable, str(SCRIPT), f"--root={tree.root}", *extra], capture_output=True, text=True)
        self.assertNotEqual(run("--check").returncode, 0)
        self.assertEqual(run().returncode, 0)
        self.assertEqual(run("--check").returncode, 0)
        write(tree.root / "docs/medui/gallery-matrix.json", "{}\n")
        self.assertNotEqual(run("--check").returncode, 0)

    def test_check_fails_while_a_cell_is_missing_even_when_the_matrix_is_current(self):
        tree = Tree()
        (tree.root / "generated/screen/gallery-a/appearances.json").unlink()
        run = lambda *extra: subprocess.run([sys.executable, str(SCRIPT), f"--root={tree.root}", *extra], capture_output=True, text=True)
        self.assertEqual(run().returncode, 0)
        checked = run("--check")
        self.assertNotEqual(checked.returncode, 0)
        self.assertIn("missing", checked.stderr)

    def test_data_quality_per_cell_rests_on_the_page_run_and_the_members_the_table_exercises(self):
        tree = Tree(quality=("Stale", "Invalid", "OutOfRange"))
        grammar = json.loads((tree.root / "docs/medui/grammar.json").read_text())
        grammar["components"].append({"name": "Table", "stateCarriers": [{"states": "DataQuality"}], "dataQuality": {"applicability": "cell"}})
        write(tree.root / "docs/medui/grammar.json", grammar)
        write(tree.root / "recipes/screen/gallery-a/A.medui", "Button {\n}\nLabel {\n}\nTable {\n}\n")
        members = ("Stale", "Invalid", "OutOfRange")
        cells = lambda: {m: row(tree.build(), "Table", f"quality:{m}")["cells"] for m in members}
        self.assertEqual(set(cells().values()), {"M" * 8}, "no node of the kind: nothing was drawn")
        # One column, two rows on one page: cells 0 and 1 carry Valid and Stale; Invalid and OutOfRange are never drawn.
        tree.edit("package.json", lambda d: d["nodes"].append(
            {"id": "t", "kind": "Table", "spec": {"columnKinds": ["Text"], "rowsPerPage": 2, "maxRows": 2}}))
        self.assertEqual(cells(), {"Stale": "V" * 8, "Invalid": "M" * 8, "OutOfRange": "M" * 8})
        # Four rows on the first page reach every member.
        tree.edit("package.json", lambda d: next(n for n in d["nodes"] if n["id"] == "t")["spec"].update(rowsPerPage=4, maxRows=4))
        self.assertEqual(cells(), {m: "V" * 8 for m in members})
        # The last page counts too: two columns, one row per page over 3 rows -> pages start at rows 0 and 2.
        tree.edit("package.json", lambda d: next(n for n in d["nodes"] if n["id"] == "t")["spec"].update(columnKinds=["Text", "Text"], rowsPerPage=1, maxRows=3))
        # rows 0 (cells 0,1) and 2 (cells 4,5 -> 0,1): only Stale is reached.
        self.assertEqual(cells(), {"Stale": "V" * 8, "Invalid": "M" * 8, "OutOfRange": "M" * 8})
        tree.edit("package.json", lambda d: next(n for n in d["nodes"] if n["id"] == "t")["spec"].update(rowsPerPage=4, maxRows=4))
        tree.edit("appearances.json", lambda d: next(r for r in d["runs"] if r["theme"] == "light").update(passed=False))
        self.assertIn("M", row(tree.build(), "Table", "quality:Stale")["cells"])

    def test_a_page_reviewed_elsewhere_counts_for_its_one_component_only(self):
        tree = Tree()
        write(tree.root / "recipes/screen/lock-panel.toml", '[package]\nsource = "recipes/screen/lock-panel/L.medui"\n')
        write(tree.root / "recipes/screen/lock-panel/L.medui", "Button {\n}\nScreenLock {\n}\n")
        write(tree.root / "docs/medui/grammar.json", {"components": json.loads((tree.root / "docs/medui/grammar.json").read_text())["components"]
                                                        + [{"name": "ScreenLock", "stateCarriers": [], "dataQuality": {"applicability": "excluded", "reason": "x"}}]})
        shutil_bundle = tree.root / "generated/screen"
        import shutil
        shutil.copytree(shutil_bundle / "gallery-a", shutil_bundle / "lock-panel")
        pkg = json.loads((shutil_bundle / "lock-panel/package.json").read_text())
        pkg["nodes"].append({"id": "lk", "kind": "ScreenLock"})
        (shutil_bundle / "lock-panel/package.json").write_text(json.dumps(pkg))
        built = tree.build()
        lock = next(c for c in built["components"] if c["name"] == "ScreenLock")
        button = next(c for c in built["components"] if c["name"] == "Button")
        self.assertEqual(lock["shownOn"], ["lock-panel"])
        self.assertEqual(button["shownOn"], ["gallery-a"])

    def test_the_output_is_deterministic(self):
        tree = Tree()
        self.assertEqual(json.dumps(tree.build(), sort_keys=True), json.dumps(Tree().build(), sort_keys=True))


if __name__ == "__main__":
    unittest.main()
