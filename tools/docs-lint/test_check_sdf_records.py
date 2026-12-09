"""Tests for check_sdf_records: each rejection case is the control for one rule."""

import copy
import json
import shutil
import tempfile
import unittest
from pathlib import Path

import check_sdf_records as records

REPO = Path(__file__).resolve().parents[2]
RECORD = {
    "schema_version": 1,
    "pattern": "sample",
    "title": "A sample pattern",
    "registration": "retrospective",
    "state": "delivered",
    "design": ["docs/adr/ADR-043-sample.md"],
    "components": ["Label"],
    "issues": ["#1"],
    "requirements": [{"id": "REQ-S-01", "title": "t", "source_clause": "IEC 62304:2006 §5.2 Analysis",
                      "verification_intent": "i"}],
    "hazards": [{"id": "HAZ-LIST-001", "description": "d", "controlled_by": ["REQ-S-01"]}],
    "open_hazards": [],
    "verification_cases": [{"id": "VER-S-01", "requirement_id": "REQ-S-01", "method": "test",
                            "evidence_refs": ["evidence.txt"], "passed": False}],
}


class CheckTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for path in (records.SCHEMAS, records.RECORDS, "docs/adr", "docs/medui"):
            (self.root / path).mkdir(parents=True)
        for schema in records.COLLECTIONS.values():
            shutil.copy(REPO / records.SCHEMAS / schema, self.root / records.SCHEMAS / schema)
        (self.root / records.GRAMMAR).write_text(json.dumps({"components": [{"name": "Label"}]}))
        (self.root / "docs/adr/ADR-043-sample.md").write_text("`HAZ-LIST-001`")
        (self.root / "evidence.txt").write_text("")
        self.record = copy.deepcopy(RECORD)

    def findings(self, name="sample"):
        (self.root / records.RECORDS / f"{name}.json").write_text(json.dumps(self.record))
        return records.check(self.root)

    def assertFinding(self, text):
        found = self.findings()
        self.assertTrue(any(text in finding for finding in found), found)

    def test_accepts_the_sample(self):
        self.assertEqual(self.findings(), [])

    def test_refuses_a_missing_evidence_path(self):
        self.record["verification_cases"][0]["evidence_refs"] = ["gone.cpp"]
        self.assertFinding("does not exist")

    def test_refuses_a_path_outside_the_repository(self):
        self.record["design"] = ["../x"]
        self.assertFinding("leaves the repository")

    def test_refuses_an_uncontrolled_hazard_reference(self):
        self.record["hazards"][0]["controlled_by"] = ["REQ-S-99"]
        self.assertFinding("which no record defines")

    def test_refuses_an_unverified_requirement(self):
        self.record["requirements"].append(dict(self.record["requirements"][0], id="REQ-S-02"))
        self.assertFinding("has no verification case")

    def test_refuses_an_unregistered_adr_hazard(self):
        (self.root / "docs/adr/ADR-044-more.md").write_text("`HAZ-BTN-001` to `HAZ-BTN-002`")
        found = self.findings()
        self.assertTrue(any("HAZ-BTN-002" in finding for finding in found), found)

    def test_refuses_a_duplicate_id_across_files(self):
        self.findings()
        self.record["pattern"] = "second"
        found = self.findings("second")
        self.assertTrue(any("already defined" in finding for finding in found), found)

    def test_refuses_a_claimed_pass(self):
        self.record["verification_cases"][0]["passed"] = True
        self.assertFinding("'passed' stays false")

    def test_refuses_a_delivered_pattern_without_a_test(self):
        self.record["verification_cases"][0]["method"] = "review"
        self.assertFinding("method 'test'")

    def test_refuses_a_delivered_requirement_covered_only_by_review(self):
        self.record["requirements"].append(dict(self.record["requirements"][0], id="REQ-S-02"))
        self.record["verification_cases"].append(
            dict(self.record["verification_cases"][0], id="VER-S-02", requirement_id="REQ-S-02", method="review"))
        self.assertFinding("REQ-S-02 is delivered")

    def plan(self):
        self.record.update(registration="prospective", state="planned")
        self.record["requirements"][0]["verification_intent"] = "Planned: tests."
        self.record["verification_cases"][0].update(method="review",
                                                    evidence_refs=["docs/adr/ADR-043-sample.md"])

    def test_accepts_a_planned_record(self):
        self.plan()
        self.assertEqual(self.findings(), [])

    def test_refuses_a_planned_record_claiming_a_test(self):
        self.plan()
        self.record["verification_cases"][0]["method"] = "test"
        self.assertFinding("only method 'review'")

    def test_refuses_a_planned_intent_not_said_planned(self):
        self.plan()
        self.record["requirements"][0]["verification_intent"] = "tests."
        self.assertFinding("starts with 'Planned:'")

    def test_refuses_an_unregistered_interaction_pattern_hazard(self):
        (self.root / "docs/adr/ADR-060-later.md").write_text("`HAZ-IP-NEW-01`")
        self.assertTrue(any("HAZ-IP-NEW-01" in finding for finding in self.findings()))

    def test_refuses_a_retrospective_planned_record(self):
        self.record["state"] = "planned"
        self.assertFinding("retrospective")

    def test_refuses_an_unknown_component(self):
        self.record["components"] = ["Nothing"]
        self.assertFinding("does not accept")

    def test_refuses_an_unapproved_clause(self):
        self.record["requirements"][0]["source_clause"] = "ISO 9001:2015 §1 Scope"
        self.assertFinding("source_clause")

    def test_refuses_a_schema_violation(self):
        self.record["requirements"][0]["extra"] = "x"
        self.assertFinding("extra")

    def test_an_open_hazard_counts_as_registered(self):
        (self.root / "docs/adr/ADR-044-more.md").write_text("`HAZ-BTN-001`")
        self.record["open_hazards"] = [{"id": "HAZ-BTN-001", "description": "no control"}]
        self.assertEqual(self.findings(), [])

    def test_accepts_a_pattern_whose_hazards_are_all_open(self):
        self.record["hazards"] = []
        self.record["open_hazards"] = [{"id": "HAZ-LIST-001", "description": "no control"}]
        self.assertEqual(self.findings(), [])

    def test_refuses_an_open_hazard_that_claims_a_control(self):
        self.record["open_hazards"] = [{"id": "HAZ-BTN-001", "description": "d", "controlled_by": ["REQ-S-01"]}]
        self.assertFinding("exactly a HAZ id and a description")

    def test_refuses_a_hazard_both_controlled_and_open(self):
        self.record["open_hazards"] = [{"id": "HAZ-LIST-001", "description": "no control"}]
        self.assertFinding("already defined")

    def test_the_committed_register_is_consistent(self):
        self.assertEqual(records.check(REPO), [])


if __name__ == "__main__":
    unittest.main()
