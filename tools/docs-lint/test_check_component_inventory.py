"""Tests for check_component_inventory.

Each rejection case is the control for one rule: a checker that accepts the committed file proves
nothing unless the same checker is shown to refuse the file each rule exists to refuse.
"""

import copy
import json
import tempfile
import unittest
from pathlib import Path

import check_component_inventory as inventory

DECISION = "".join(f"### {identifier} {title}\n\ntext\n\n" for identifier, title in (
    ("AC-01", "Contract"), ("AC-02", "Grammar"), ("AC-03", "Cost"), ("AC-04", "Draw"), ("AC-05", "Binding")
))
GRAMMAR = {
    "components": [
        {
            "name": "Label",
            "dataQuality": {"applicability": "excluded", "reason": "static text"},
            "fields": [
                {"name": "repeat", "domain": "Number"},
                {"name": "style", "domain": "StyleName"},
                {"name": "format", "domain": "Number"},
            ],
        }
    ],
    "fieldDomains": [
        {"name": "Number", "form": "a positive integer"},
        {"name": "StyleName", "form": "a member of namedValues.label_style"},
    ],
    "namedValues": {"label_style": ["Compact"], "format": ["Compact"]},
    "diagnostics": [{"code": "MDUX-X001"}],
}
BASE = {
    "criteria": [
        {"id": "AC-01", "title": "Contract", "rule": "rule.md"},
        {"id": "AC-02", "title": "Grammar"},
        {"id": "AC-03", "title": "Cost"},
        {"id": "AC-04", "title": "Draw"},
        {"id": "AC-05", "title": "Binding"},
    ],
    "floor": ["AC-01", "AC-02", "AC-04", "AC-05"],
    "children": [{"id": "A5", "title": "States"}, {"id": "B1", "title": "Choice"}],
    "components": [
        {
            "name": "Label",
            "status": "provisional",
            "contract": "pinned",
            "stateCarriers": [],
            "criteria": {
                "AC-01": {"status": "met", "evidence": ["medui-conformance.toml"]},
                "AC-02": {"status": "met", "evidence": ["evidence.txt"]},
                "AC-03": {"status": "partial", "closedBy": "A5", "note": "no cost function"},
                "AC-04": {"status": "met", "evidence": ["evidence.txt"]},
                "AC-05": {"status": "not-applicable", "reason": "static text; no value is bound at run time"},
            },
        },
        {"name": "Checkbox", "status": "proposed", "workstream": "B1"},
    ],
}
MANIFEST = 'commit = "0"\n# Local dictionary extensions. There are none.\n'
REGISTER = (
    "# Requirements\n\n## Local dictionary extensions\n\n"
    "| Component | Draft record | Upstream state | Introduced by |\n|---|---|---|---|\n\n"
    "## Next\n\n| a | b |\n|---|---|\n| `Other` | x |\n"
)


def declaring(*entries: tuple[str, int]) -> str:
    """Return a manifest whose `local_extensions` declares each (entry, MedUI issue)."""
    rows = "".join(
        f'  {{ entry = "{entry}", proposal = "https://github.com/Compliatory/MedUI/issues/{issue}" }},\n'
        for entry, issue in entries
    )
    return f"{MANIFEST}local_extensions = [\n{rows}]\n"


def filed(issue: int, link: int | None = None) -> str:
    """Return the register's upstream state for a draft proposed as MedUI issue `issue`."""
    return f"filed: [MedUI#{issue}](https://github.com/Compliatory/MedUI/issues/{link or issue})"


LABELLED_MANIFEST = declaring(("Label", 64))


def with_register_row(row: str) -> str:
    """Return the register with `row` as its one entry."""
    return REGISTER.replace("|---|---|---|---|\n\n", f"|---|---|---|---|\n{row}\n\n")


LABELLED_REGISTER = with_register_row(
    f"| `Label` | [A2-DRAFT-B1](dictionary-extension/A2-DRAFT-B-controls.md) | {filed(64)} | B1 |"
)


def as_local_extension(document: dict, name: str = "Label") -> None:
    """Record `name` as a local extension in the inventory half of the three labels."""
    component = next(item for item in document["components"] if item["name"] == name)
    component["contract"] = "local-extension"
    component["proposal"] = "A2-DRAFT-B1"
    component["upstream"] = "Compliatory/MedUI#64"
    component["criteria"]["AC-01"]["evidence"] = ["medui-conformance.toml", "docs/parity/requirements.md"]


class CheckComponentInventoryTests(unittest.TestCase):
    def findings_for(
        self, document: dict, grammar: dict = GRAMMAR, decision: str = DECISION,
        manifest: str = MANIFEST, register: str = REGISTER,
    ) -> list[str]:
        """Write the smallest repository carrying `document` and return the checker's findings."""
        with tempfile.TemporaryDirectory() as raw:
            root = Path(raw)
            (root / "docs" / "medui").mkdir(parents=True)
            (root / "docs" / "adr").mkdir()
            (root / "docs" / "parity").mkdir()
            (root / "evidence.txt").write_text("", encoding="utf-8")
            for cited in inventory.COST_EVIDENCE:
                (root / cited).parent.mkdir(parents=True, exist_ok=True)
                (root / cited).write_text("", encoding="utf-8")
            (root / "rule.md").write_text("", encoding="utf-8")
            (root / inventory.MANIFEST).write_text(manifest, encoding="utf-8")
            (root / inventory.REGISTER).write_text(register, encoding="utf-8")
            (root / inventory.INVENTORY).write_text(json.dumps(document), encoding="utf-8")
            (root / inventory.GRAMMAR).write_text(json.dumps(grammar), encoding="utf-8")
            (root / inventory.DECISION).write_text(decision, encoding="utf-8")
            return inventory.check(root)

    def mutated(self, change) -> dict:
        """Return a deep copy of the accepted document with `change` applied."""
        document = copy.deepcopy(BASE)
        change(document)
        return document

    def assert_one_finding(self, document: dict, fragment: str, **inputs) -> None:
        """Assert the document is refused for the reason `fragment` names."""
        findings = self.findings_for(document, **inputs)
        self.assertTrue(any(fragment in finding for finding in findings), findings)

    def test_accepts_a_consistent_inventory(self) -> None:
        """Accept the base document, so every rejection below is caused by its one change."""
        self.assertEqual(self.findings_for(BASE), [])

    def records_findings(self, evidence: list, record: dict | None) -> list[str]:
        """Return the AC-12 findings for `evidence`, with `record` committed as the one record file."""
        with tempfile.TemporaryDirectory() as raw:
            root = Path(raw)
            (root / inventory.RECORDS).mkdir(parents=True)
            if record is not None:
                (root / inventory.RECORDS / "p.json").write_text(json.dumps(record), encoding="utf-8")
            return inventory.check_records("Label", {"status": "met", "evidence": evidence}, root)

    def test_accepts_a_record_listing_the_component(self) -> None:
        record = {"components": ["Label"], "state": "delivered"}
        self.assertEqual(self.records_findings([inventory.RECORDS + "p.json"], record), [])

    def test_rejects_ac12_evidence_that_is_not_a_record(self) -> None:
        self.assertIn("is not a record", self.records_findings(["docs/x.md"], None)[0])

    def test_rejects_a_record_in_a_subdirectory(self) -> None:
        self.assertIn("is not a record", self.records_findings([inventory.RECORDS + "old/p.json"], None)[0])

    def test_rejects_a_missing_record(self) -> None:
        self.assertIn("cannot be read", self.records_findings([inventory.RECORDS + "p.json"], None)[0])

    def test_rejects_a_record_for_another_component(self) -> None:
        record = {"components": ["Image"], "state": "delivered"}
        self.assertIn("listing Label", self.records_findings([inventory.RECORDS + "p.json"], record)[0])

    def test_rejects_a_planned_record(self) -> None:
        record = {"components": ["Label"], "state": "planned"}
        self.assertIn("delivered record", self.records_findings([inventory.RECORDS + "p.json"], record)[0])

    def test_accepts_a_met_cost_citing_the_function_and_its_test(self) -> None:
        self.assertEqual(inventory.check_cost("Label", {"status": "met", "evidence": list(inventory.COST_EVIDENCE)}), [])

    def test_rejects_a_met_cost_without_the_function_or_its_test(self) -> None:
        findings = inventory.check_cost("Label", {"status": "met", "evidence": ["include/mdux/medui/Cost.cppm"]})
        self.assertEqual(len(findings), 1)
        self.assertIn("tests/verify_ui/CostTests.cpp", findings[0])
        self.assertEqual(len(inventory.check_cost("Label", {"status": "met", "evidence": ["docs/x.md"]})), 2)

    def test_does_not_hold_an_unmet_cost_to_the_evidence_rule(self) -> None:
        self.assertEqual(inventory.check_cost("Label", {"status": "partial", "closedBy": "A5", "note": "x"}), [])

    def test_rejects_a_component_with_no_data_quality_applicability(self) -> None:
        """ADR-063: a component showing a bound value cannot be silent about its data quality."""
        grammar = {"components": [{"name": "Label"}]}
        self.assert_one_finding(BASE, "Label declares no data-quality applicability", grammar=grammar)

    def test_rejects_an_excluded_component_without_a_reason(self) -> None:
        grammar = {"components": [{"name": "Label", "dataQuality": {"applicability": "excluded"}}]}
        self.assert_one_finding(BASE, "Label is excluded from data quality without a reason", grammar=grammar)

    def test_rejects_a_grammar_component_the_inventory_omits(self) -> None:
        """Refuse an inventory that is silent about a component the compiler accepts."""
        grammar = {"components": [{"name": "Label"}, {"name": "Image"}]}
        self.assert_one_finding(BASE, "Image: in docs/medui/grammar.json", grammar=grammar)

    def test_rejects_a_dictionary_component_the_grammar_lacks(self) -> None:
        """Refuse a component recorded as in the dictionary that the compiler does not know."""
        self.assert_one_finding(BASE, "Label: in the dictionary according to the inventory but absent", grammar={"components": []})

    def test_rejects_criteria_that_differ_from_the_decision(self) -> None:
        """Refuse a criterion list the decision record does not define."""
        self.assert_one_finding(BASE, "criteria differ", decision="### AC-01 Contract\n")

    def test_rejects_met_without_existing_evidence(self) -> None:
        """Refuse a met criterion resting on a path that is not there."""
        document = self.mutated(
            lambda d: d["components"][0]["criteria"]["AC-01"].update(evidence=["missing.txt"])
        )
        self.assert_one_finding(document, "evidence path 'missing.txt' does not exist")
        document = self.mutated(lambda d: d["components"][0]["criteria"]["AC-01"].pop("evidence"))
        self.assert_one_finding(document, "'met' names no evidence")

    def test_rejects_missing_evidence_on_a_shortfall(self) -> None:
        """Refuse a partial criterion citing a file that is not there, though it needs none."""
        def change(document: dict) -> None:
            document["components"][0]["criteria"]["AC-03"]["evidence"] = ["missing.txt"]
        self.assert_one_finding(self.mutated(change), "'missing.txt' does not exist")

    def test_a_shortfall_may_cite_existing_evidence(self) -> None:
        """Accept a partial criterion naming the half that is there."""
        def change(document: dict) -> None:
            document["components"][0]["criteria"]["AC-03"]["evidence"] = ["evidence.txt"]
        self.assertEqual(self.findings_for(self.mutated(change)), [])

    def test_rejects_evidence_outside_the_repository(self) -> None:
        """Refuse an absolute path and one that climbs out: both exist and neither is evidence."""
        for path, fragment in (("/", "is absolute"), ("../", "leaves the repository"), ("", "is not a path")):
            with self.subTest(path=path):
                def change(document: dict, path: str = path) -> None:
                    document["components"][0]["criteria"]["AC-01"]["evidence"] = [path]
                self.assert_one_finding(self.mutated(change), fragment)

    def test_rejects_a_floor_criterion_removed_everywhere(self) -> None:
        """Refuse dropping a floor criterion from the decision, the list and every component at once."""
        def change(document: dict) -> None:
            document["criteria"] = [item for item in document["criteria"] if item["id"] != "AC-04"]
            del document["components"][0]["criteria"]["AC-04"]
        decision = DECISION.replace("### AC-04 Draw\n\ntext\n\n", "")
        self.assertNotIn("AC-04", decision)
        findings = self.findings_for(self.mutated(change), decision=decision)
        self.assertEqual(len(findings), 1, findings)
        self.assertIn("cannot be removed by omission", findings[0])

    def test_rejects_a_gap_nobody_owns(self) -> None:
        """Refuse a shortfall with no declared child to close it, or no statement of what it is."""
        document = self.mutated(lambda d: d["components"][0]["criteria"]["AC-03"].update(closedBy="Z9"))
        self.assert_one_finding(document, "must name a declared child")
        document = self.mutated(lambda d: d["components"][0]["criteria"]["AC-03"].pop("note"))
        self.assert_one_finding(document, "must say what is missing")

    def test_a_gap_may_be_owned_by_several_declared_children(self) -> None:
        """Accept a list of declared children; refuse an empty, repeated or partly undeclared one."""
        document = self.mutated(lambda d: d["components"][0]["criteria"]["AC-03"].update(closedBy=["A5", "B1"]))
        self.assertEqual(self.findings_for(document), [])
        for owners in ([], ["A5", "A5"], ["A5", "Z9"]):
            document = self.mutated(lambda d, o=owners: d["components"][0]["criteria"]["AC-03"].update(closedBy=o))
            self.assert_one_finding(document, "must name a declared child")

    def test_rejects_a_dictionary_component_missing_a_criterion(self) -> None:
        """Refuse a component in the dictionary that leaves a criterion unstated."""
        document = self.mutated(lambda d: d["components"][0]["criteria"].pop("AC-02"))
        self.assert_one_finding(document, "must state exactly the criteria")

    def test_rejects_a_shortfall_on_a_floor_criterion(self) -> None:
        """Refuse a component in the dictionary that falls short of the floor, and a lowered floor."""
        document = self.mutated(
            lambda d: d["components"][0]["criteria"].update(
                {"AC-04": {"status": "partial", "closedBy": "A5", "note": "allocates"}}
            )
        )
        self.assert_one_finding(document, "a floor criterion cannot be 'partial'")
        document = self.mutated(lambda d: d.update(floor=["AC-01"]))
        self.assert_one_finding(document, "floor is ['AC-01']")

    def test_rejects_a_status_the_criteria_contradict(self) -> None:
        """Refuse 'admitted' with something owed, and 'provisional' with nothing owed."""
        document = self.mutated(lambda d: d["components"][0].update(status="admitted"))
        self.assert_one_finding(document, "'admitted' but ['AC-03'] are not met")
        document = self.mutated(
            lambda d: d["components"][0]["criteria"].update({"AC-03": {"status": "met", "evidence": list(inventory.COST_EVIDENCE)}})
        )
        self.assert_one_finding(document, "'provisional' but records no shortfall")
        document["components"][0]["status"] = "admitted"
        self.assertEqual(self.findings_for(document), [])

    def test_rejects_not_applicable_on_a_universal_criterion(self) -> None:
        """Refuse waiving a criterion that holds for every entry, floor or not, with or without a reason."""
        for criterion in ("AC-01", "AC-02", "AC-03", "AC-04"):
            document = self.mutated(
                lambda d, c=criterion: d["components"][0]["criteria"].update(
                    {c: {"status": "not-applicable", "reason": "said not to apply"}}
                )
            )
            self.assert_one_finding(document, f"Label {criterion}: 'not-applicable' is not available")

    def test_rejects_admission_by_waiving_every_criterion(self) -> None:
        """Refuse the bypass itself: every criterion waived and the component declared admitted."""
        document = self.mutated(
            lambda d: d["components"][0].update(
                status="admitted",
                criteria={c["id"]: {"status": "not-applicable", "reason": "waived"} for c in d["criteria"]},
            )
        )
        findings = self.findings_for(document)
        for criterion in ("AC-01", "AC-02", "AC-03", "AC-04"):
            self.assertTrue(any(f"Label {criterion}: 'not-applicable' is not available" in f for f in findings), findings)
        self.assertFalse(any(f.startswith("Label AC-05") for f in findings), findings)

    def test_rejects_not_applicable_without_a_reason(self) -> None:
        """Refuse a conditional criterion waived with no reason, a blank one, or a claim attached."""
        for entry in ({"status": "not-applicable"}, {"status": "not-applicable", "reason": "  "},
                      {"status": "not-applicable", "reason": 3}):
            document = self.mutated(lambda d, e=entry: d["components"][0]["criteria"].update({"AC-05": e}))
            self.assert_one_finding(document, "Label AC-05: 'not-applicable' must say why in reason")
        document = self.mutated(
            lambda d: d["components"][0]["criteria"]["AC-05"].update(evidence=["evidence.txt"])
        )
        self.assert_one_finding(document, "it carries only a reason")

    def test_the_conditional_set_never_reaches_the_universal_floor(self) -> None:
        """Hold the constant itself: of the floor, only the binding criterion may not apply."""
        self.assertEqual(inventory.CONDITIONAL & set(inventory.FLOOR), {"AC-05"})

    def test_rejects_an_unknown_status(self) -> None:
        """Refuse statuses outside both closed sets."""
        document = self.mutated(lambda d: d["components"][0]["criteria"]["AC-01"].update(status="done"))
        self.assert_one_finding(document, "status 'done'")
        document = self.mutated(lambda d: d["components"][1].update(status="planned"))
        self.assert_one_finding(document, "status 'planned'")

    def test_rejects_a_proposed_component_that_asserts_criteria_or_no_workstream(self) -> None:
        """Refuse criteria claimed for an undesigned component, and an undeclared workstream."""
        document = self.mutated(lambda d: d["components"][1].update(criteria={}))
        self.assert_one_finding(document, "asserts criteria")
        document = self.mutated(lambda d: d["components"][1].update(workstream="Q1"))
        self.assert_one_finding(document, "is not a declared child")

    def test_rejects_duplicates_and_reasonless_declines(self) -> None:
        """Refuse a name listed twice and a declined component with no recorded reason."""
        document = self.mutated(lambda d: d["components"].append(copy.deepcopy(d["components"][1])))
        self.assert_one_finding(document, "Checkbox: listed more than once")
        document = self.mutated(lambda d: d["components"][1].update(status="declined"))
        self.assert_one_finding(document, "'declined' records no reason")


    def test_accepts_a_local_extension_labelled_in_all_three_places(self) -> None:
        """Accept a local extension the manifest, the register and the inventory all name."""
        document = self.mutated(as_local_extension)
        self.assertEqual(self.findings_for(document, manifest=LABELLED_MANIFEST, register=LABELLED_REGISTER), [])

    def test_rejects_a_local_extension_missing_a_label(self) -> None:
        """Refuse a local extension the manifest or the register is silent about."""
        document = self.mutated(as_local_extension)
        self.assert_one_finding(
            document, "Label: a local extension the inventory records is not labelled in docs/parity/requirements.md",
            manifest=LABELLED_MANIFEST,
        )
        self.assert_one_finding(document, "is not labelled in medui-conformance.toml", register=LABELLED_REGISTER)

    def test_rejects_a_label_on_a_pinned_entry(self) -> None:
        """Refuse a manifest or register label on an entry the inventory records as pinned."""
        self.assert_one_finding(BASE, "Label: labelled a local extension in medui-conformance.toml", manifest=LABELLED_MANIFEST)
        self.assert_one_finding(
            BASE, "Label: labelled a local extension in docs/parity/requirements.md", register=LABELLED_REGISTER
        )

    def test_rejects_a_malformed_or_repeated_manifest_label(self) -> None:
        """Refuse a label that does not parse, so it cannot silently label nothing, and a repeated one."""
        issue = "https://github.com/Compliatory/MedUI/issues/64"
        for item in (
            '"Label"', '{ entry = "Label" }', f'{{ proposal = "{issue}" }}', f'{{ entry = "label", proposal = "{issue}" }}',
            f'{{ entry = "MEDUI-E099", proposal = "{issue}" }}', '{ entry = "Label", proposal = "A2-DRAFT-B1" }',
            '{ entry = "Label", proposal = "https://github.com/Compliatory/MduX/issues/64" }',
        ):
            self.assert_one_finding(BASE, "malformed local extension", manifest=f"{MANIFEST}local_extensions = [{item}]\n")
        self.assert_one_finding(BASE, "local_extensions must be an array", manifest=MANIFEST + 'local_extensions = "Label"\n')
        self.assert_one_finding(BASE, "is not valid TOML", manifest=MANIFEST + "local_extensions = [\n")
        repeated = declaring(("Label", 64), ("Label", 64))
        self.assert_one_finding(self.mutated(as_local_extension), "labels Label more than once", manifest=repeated)

    def test_rejects_the_comment_that_used_to_label_an_entry(self) -> None:
        """Refuse a `# local-extension:` comment, which nothing reads since the manifest has the key (#648)."""
        for line in ("# local-extension: Label A2-DRAFT-B1", "  #local-extension : Label"):
            self.assert_one_finding(BASE, "labels nothing", manifest=f"{MANIFEST}{line}\n")

    def test_rejects_a_missing_or_unknown_contract(self) -> None:
        """Refuse a dictionary entry with no contract, and a proposed component that states one."""
        self.assert_one_finding(self.mutated(lambda d: d["components"][0].pop("contract")), "Label: contract None")
        self.assert_one_finding(
            self.mutated(lambda d: d["components"][1].update(contract="pinned")),
            "Checkbox: a 'proposed' component states a contract",
        )

    def test_rejects_a_pinned_entry_without_the_manifest_as_evidence(self) -> None:
        """Refuse a pinned entry whose AC-01 does not rest on the pin."""
        def change(document: dict) -> None:
            document["components"][0]["criteria"]["AC-01"]["evidence"] = ["evidence.txt"]
        self.assert_one_finding(self.mutated(change), "a pinned entry's AC-01 evidence must name medui-conformance.toml")

    def test_rejects_a_local_extension_without_proposal_or_evidence(self) -> None:
        """Refuse a local extension that names no draft record or does not cite its labels."""
        manifest, register = LABELLED_MANIFEST, LABELLED_REGISTER

        def change(document: dict) -> None:
            as_local_extension(document)
            component = document["components"][0]
            component.pop("proposal")
            component["criteria"]["AC-01"]["evidence"] = ["medui-conformance.toml"]
        findings = self.findings_for(self.mutated(change), manifest=manifest, register=register)
        self.assertTrue(any("must name its draft record" in finding for finding in findings), findings)
        self.assertTrue(any("must name docs/parity/requirements.md" in finding for finding in findings), findings)

    def test_rejects_an_ac01_without_its_rule_or_a_register_without_its_section(self) -> None:
        """Refuse an AC-01 that names no rule, a rule that is not there, and a missing register."""
        self.assert_one_finding(self.mutated(lambda d: d["criteria"][0].pop("rule")), "AC-01: names no rule")
        self.assert_one_finding(self.mutated(lambda d: d["criteria"][0].update(rule="missing.md")), "AC-01: rule 'missing.md' does not exist")
        self.assert_one_finding(BASE, "has no '## Local dictionary extensions' section", register="# Requirements\n")


    def test_rejects_labels_naming_different_draft_records(self) -> None:
        """Refuse labels that agree on the name and disagree on the proposal or the draft record it traces to."""
        document = self.mutated(as_local_extension)
        self.assert_one_finding(
            document, "medui-conformance.toml names MedUI#65 as its proposal",
            manifest=declaring(("Label", 65)), register=LABELLED_REGISTER,
        )
        register = with_register_row(f"| `Label` | A2-DRAFT-C1 | {filed(64)} | B1 |")
        self.assert_one_finding(
            document, "docs/parity/requirements.md names draft record 'A2-DRAFT-C1'",
            manifest=LABELLED_MANIFEST, register=register,
        )

    def test_accepts_a_filed_draft_and_rejects_states_that_disagree(self) -> None:
        """Read a draft's upstream state as one fact, written in the register and in the inventory (#648)."""
        def recorded(upstream: str | None) -> dict:
            document = self.mutated(as_local_extension)
            document["components"][0]["upstream"] = upstream
            return document

        def register(state: str) -> str:
            return with_register_row(f"| `Label` | A2-DRAFT-B1 | {state} | B1 |")

        for upstream, state in (
            ("Compliatory/MedUI#64", filed(64)),
            ("Compliatory/MedUI#64; accepted as MEDUI-DEC-020", filed(64) + "; accepted as MEDUI-DEC-020, in no pinned release"),
        ):
            self.assertEqual(self.findings_for(recorded(upstream), manifest=LABELLED_MANIFEST, register=register(state)), [])
        for upstream, state, fragment in (
            (None, filed(64), "upstream is None in the inventory"),
            ("Compliatory/MedUI#65", filed(64), "upstream is 'Compliatory/MedUI#65' in the inventory"),
            ("Compliatory/MedUI#64", "not filed", "Label has upstream state 'not filed'"),
            ("MedUI issue 64", filed(64), "upstream is 'MedUI issue 64' in the inventory"),
            ("Compliatory/MedUI#64", filed(64, link=65), "Label has upstream state"),
            ("Compliatory/MedUI#64", "filed: MedUI#64", "Label has upstream state"),
            ("Compliatory/MedUI#64", "accepted", "Label has upstream state"),
        ):
            self.assert_one_finding(recorded(upstream), fragment, manifest=LABELLED_MANIFEST, register=register(state))

        def second(document: dict) -> None:
            as_local_extension(document)
            document["localEntries"] = [{"entry": "MDUX-X001", "proposal": "A2-DRAFT-B1", "upstream": "Compliatory/MedUI#65"}]
        rows = f"| `Label` | A2-DRAFT-B1 | {filed(64)} | B1 |\n| `MDUX-X001` | A2-DRAFT-B1 | {filed(65)} | B1 |"
        self.assert_one_finding(
            self.mutated(second), "MDUX-X001 gives A2-DRAFT-B1 another upstream state",
            manifest=declaring(("Label", 64), ("MDUX-X001", 65)), register=with_register_row(rows),
        )

    def test_rejects_a_register_row_with_an_empty_or_missing_column(self) -> None:
        """Refuse a register row that leaves a column ADR-027 D3 names empty, or drops one."""
        document = self.mutated(as_local_extension)
        for row in ("| `Label` | A2-DRAFT-B1 |  | B1 |", f"| `Label` | A2-DRAFT-B1 | {filed(64)} |"):
            self.assert_one_finding(
                document, "must fill all 4 columns", manifest=LABELLED_MANIFEST, register=with_register_row(row)
            )

    def test_rejects_an_admitted_local_extension(self) -> None:
        """Refuse a local extension recorded as admitted, which ADR-027 D4 rules out."""
        def change(document: dict) -> None:
            as_local_extension(document)
            component = document["components"][0]
            component["status"] = "admitted"
            component["criteria"]["AC-03"] = {"status": "met", "evidence": list(inventory.COST_EVIDENCE)}
        self.assert_one_finding(
            self.mutated(change), "a local extension cannot be 'admitted'",
            manifest=LABELLED_MANIFEST, register=LABELLED_REGISTER,
        )


    def labelled_entry(self, entry: str) -> tuple[str, str]:
        """Return a manifest and a register labelling `entry` under draft A2-DRAFT-B4."""
        return (
            declaring((entry, 66)),
            with_register_row(f"| `{entry}` | A2-DRAFT-B4 | {filed(66)} | B4 |"),
        )

    @staticmethod
    def with_local_entry(entry: str, cite_register: bool = True):
        """Return a change listing `entry` under localEntries, citing the register on Label's AC-01."""
        def change(document: dict) -> None:
            document["localEntries"] = [{"entry": entry, "proposal": "A2-DRAFT-B4", "upstream": "Compliatory/MedUI#66"}]
            if cite_register:
                document["components"][0]["criteria"]["AC-01"]["evidence"].append("docs/parity/requirements.md")
        return change

    def test_accepts_local_field_member_and_diagnostic_entries(self) -> None:
        """Accept a field, a closed-set member and a local diagnostic labelled in all three places."""
        for entry in ("Label.repeat", "Label.style=Compact", "MDUX-X001"):
            manifest, register = self.labelled_entry(entry)
            document = self.mutated(self.with_local_entry(entry))
            self.assertEqual(self.findings_for(document, manifest=manifest, register=register), [], entry)

    def test_rejects_an_unlabelled_local_entry_and_a_label_with_no_entry(self) -> None:
        """Refuse a local entry the manifest does not label, and a field label the inventory lacks."""
        manifest, register = self.labelled_entry("Label.repeat")
        document = self.mutated(self.with_local_entry("Label.repeat"))
        self.assert_one_finding(document, "Label.repeat: a local extension the inventory records is not labelled in medui-conformance.toml", register=register)
        self.assert_one_finding(BASE, "Label.repeat: labelled a local extension in medui-conformance.toml", manifest=manifest)

    def test_rejects_a_local_entry_on_an_unknown_or_local_component(self) -> None:
        """Refuse a field of a component outside the dictionary, or of one that is local already."""
        manifest, register = self.labelled_entry("Image.repeat")
        self.assert_one_finding(
            self.mutated(self.with_local_entry("Image.repeat")), "extends Image, which is not in the dictionary",
            manifest=manifest, register=register,
        )
        def local_owner(document: dict) -> None:
            as_local_extension(document)
            self.with_local_entry("Label.repeat", cite_register=False)(document)
        self.assert_one_finding(self.mutated(local_owner), "extends Label, a local extension already")

    def test_rejects_a_whole_component_or_malformed_entry_in_local_entries(self) -> None:
        """Refuse a component listed as an entry, which its contract labels, and an entry of no form."""
        self.assert_one_finding(self.mutated(self.with_local_entry("Label")), "'Label' is not a field, member or diagnostic entry")
        self.assert_one_finding(self.mutated(self.with_local_entry("label.Repeat")), "is not a field, member or diagnostic entry")

    def test_rejects_an_owner_without_register_evidence_or_admitted(self) -> None:
        """Refuse an owner whose AC-01 does not cite the register, and an owner recorded as admitted."""
        manifest, register = self.labelled_entry("Label.repeat")
        self.assert_one_finding(
            self.mutated(self.with_local_entry("Label.repeat", cite_register=False)),
            "Label: owns a local entry, so its AC-01 evidence must name docs/parity/requirements.md",
            manifest=manifest, register=register,
        )
        def admitted(document: dict) -> None:
            self.with_local_entry("Label.repeat")(document)
            component = document["components"][0]
            component["status"] = "admitted"
            component["criteria"]["AC-03"] = {"status": "met", "evidence": list(inventory.COST_EVIDENCE)}
        self.assert_one_finding(
            self.mutated(admitted), "Label: owns a local entry and cannot be 'admitted'",
            manifest=manifest, register=register,
        )


    def test_rejects_a_local_entry_the_compiler_does_not_accept(self) -> None:
        """Refuse a label for a field, member or diagnostic absent from the published grammar."""
        # `Label.format=Compact` names a set by the field's own name; the field's domain is no set.
        for entry in ("Label.colour", "Label.style=Wide", "Label.format=Compact", "MDUX-X002"):
            manifest, register = self.labelled_entry(entry)
            self.assert_one_finding(
                self.mutated(self.with_local_entry(entry)), f"{entry} is not accepted by the compiler",
                manifest=manifest, register=register,
            )

    def test_rejects_state_carriers_the_grammar_does_not_state(self) -> None:
        """Refuse a recorded carrier, or a missing record, that differs from the compiler's entry."""

        def claims_a_shape(document: dict) -> None:
            document["components"][0]["stateCarriers"] = ["shape"]

        self.assert_one_finding(self.mutated(claims_a_shape), "records stateCarriers ['shape']")

        def records_nothing(document: dict) -> None:
            del document["components"][0]["stateCarriers"]

        self.assert_one_finding(self.mutated(records_nothing), "must record stateCarriers")

    def test_ac11_met_rests_on_the_gallery_matrix(self) -> None:
        """AC-11 `met` is refused without the matrix, without citing it, and with a missing cell (#560)."""
        met = {"name": "Label", "criteria": {"AC-11": {"status": "met", "evidence": [inventory.GALLERY_MATRIX]}}}
        partial = {"name": "Label", "criteria": {"AC-11": {"status": "partial", "closedBy": "H1"}}}

        def matrix(cells: str) -> dict:
            return {"components": [{"name": "Label", "states": [{"state": "default", "status": "cells", "cells": cells}]}]}

        with tempfile.TemporaryDirectory() as raw:
            root = Path(raw)
            self.assertEqual(inventory.check_gallery_matrix([partial], root), [])
            self.assertIn("is missing", inventory.check_gallery_matrix([met], root)[0])
            (root / "docs" / "medui").mkdir(parents=True)
            target = root / inventory.GALLERY_MATRIX
            target.write_text(json.dumps(matrix("VVNV")), encoding="utf-8")
            self.assertEqual(inventory.check_gallery_matrix([met], root), [])
            uncited = copy.deepcopy(met)
            uncited["criteria"]["AC-11"]["evidence"] = ["evidence.txt"]
            self.assertIn("does not cite", inventory.check_gallery_matrix([uncited], root)[0])
            target.write_text(json.dumps(matrix("VMNV")), encoding="utf-8")
            self.assertIn("1 missing cell", inventory.check_gallery_matrix([met], root)[0])
            target.write_text(json.dumps({"components": []}), encoding="utf-8")
            self.assertIn("no entry", inventory.check_gallery_matrix([met], root)[0])


if __name__ == "__main__":
    unittest.main()
