#!/usr/bin/env python3
"""Checks the interaction-pattern records under software_development_file/records/ (ADR-057).

Host-only tool (ADR-004): standard library only.

Each `<pattern>.json` file groups the `Requirement`, `Hazard` and `VerificationCase` records of one
interaction pattern, in the field shapes of `docs/iec62304/schemas/` and `mdux.governance`. The C++
test `tests/governance/RecordRegisterTests.cpp` assembles them into a `ComplianceProgram` and runs
its `validate()`; this lint checks what that cannot see: the file envelope, that ids are unique
across files, that evidence and design paths exist, that a delivered pattern is verified by a test,
and that every `HAZ-*` id a decision record from ADR-028 on names is registered, either as a
controlled `Hazard` or in `open_hazards`. It says nothing about whether a record is adequate.

Exit status 0 when the register is consistent, 1 otherwise.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

import schema_subset

PREFIX = "mdux-sdf-records"
RECORDS = "software_development_file/records"
SCHEMAS = "docs/iec62304/schemas"
GRAMMAR = "docs/medui/grammar.json"
ADR_FIRST = 28  # the first ADR that records hazards; every later one is scanned
ENVELOPE = ("schema_version", "pattern", "title", "registration", "state", "design", "components", "issues",
            "requirements", "hazards", "open_hazards", "verification_cases")
REGISTRATIONS = ("prospective", "retrospective")
STATES = ("planned", "delivered")
COLLECTIONS = {
    "requirements": "requirement.schema.json",
    "hazards": "hazard.schema.json",
    "verification_cases": "verification-case.schema.json",
}
HAZARD_RE = re.compile(r"HAZ-(?:[A-Z0-9]+-)+\d+")
HAZARD_ID_RE = re.compile(r"HAZ-[A-Z0-9-]+")
HAZARD_RANGE_RE = re.compile(r"(HAZ-(?:[A-Z0-9]+-)+)(\d+)`?\s+to\s+`?\1(\d+)")


def evidence_problem(root: Path, path: object) -> str | None:
    if not isinstance(path, str) or not path.strip():
        return f"path {path!r} is not a path"
    target = path.split("#", 1)[0]
    if Path(target).is_absolute() or not (root / target).resolve().is_relative_to(root.resolve()):
        return f"path {path!r} leaves the repository"
    if not (root / target).exists():
        return f"path {path!r} does not exist"
    return None


def named_hazards(text: str) -> set[str]:
    """Every HAZ id in `text`, with `HAZ-X-001 to HAZ-X-004` expanded."""
    found = set(HAZARD_RE.findall(text))
    for match in HAZARD_RANGE_RE.finditer(text):
        stem, first, last = match.group(1), match.group(2), match.group(3)
        found.update(f"{stem}{number:0{len(first)}d}" for number in range(int(first), int(last) + 1))
    return found


def planned_problems(document: dict) -> list[str]:
    """A planned pattern records planned verification only: a design review per requirement, said to be planned."""
    cases = [case for case in document["verification_cases"] if isinstance(case, dict)]
    problems = [f"{case.get('id')}: a planned pattern records only method 'review' against its design"
                for case in cases
                if case.get("method") != "review"
                or not any(ref in document["design"] for ref in case.get("evidence_refs") or [])]
    problems += [f"{requirement['id']}: verification_intent of a planned requirement starts with 'Planned:'"
                 for requirement in document["requirements"]
                 if isinstance(requirement, dict) and requirement.get("id")
                 and not str(requirement.get("verification_intent", "")).startswith("Planned:")]
    return problems


def check_file(root: Path, path: Path, document: object, schemas: dict, grammar: set[str]) -> list[str]:
    """Findings that one record file shows by itself."""
    where = path.relative_to(root).as_posix()
    if not isinstance(document, dict) or tuple(document) != ENVELOPE:
        return [f"{where}: must be an object with exactly the members {list(ENVELOPE)}, in order"]
    findings: list[str] = []
    if document["schema_version"] != 1:
        findings.append(f"{where}: unknown schema_version {document['schema_version']!r}")
    if document["pattern"] != path.stem:
        findings.append(f"{where}: pattern {document['pattern']!r} differs from the file name")
    if not isinstance(document["title"], str) or not document["title"].strip():
        findings.append(f"{where}: title is empty")
    registration, state = document["registration"], document["state"]
    if registration not in REGISTRATIONS:
        findings.append(f"{where}: registration {registration!r} is not one of {list(REGISTRATIONS)}")
    if state not in STATES:
        findings.append(f"{where}: state {state!r} is not one of {list(STATES)}")
    if registration == "retrospective" and state != "delivered":
        findings.append(f"{where}: a retrospective record describes delivered behaviour")
    for member in ("design", "components", "issues", "requirements", "hazards", "open_hazards", "verification_cases"):
        if not isinstance(document[member], list):
            return [*findings, f"{where}: {member} must be a list"]
    if not document["design"]:
        findings.append(f"{where}: names no design")
    findings.extend(f"{where}: design {problem}" for p in document["design"] if (problem := evidence_problem(root, p)))
    if not all(isinstance(issue, str) and re.fullmatch(r"#\d+", issue) for issue in document["issues"]) or not document["issues"]:
        findings.append(f"{where}: issues must be a non-empty list of '#N'")
    if state == "delivered":
        for name in document["components"]:
            if name not in grammar:
                findings.append(f"{where}: delivered pattern names {name!r}, which {GRAMMAR} does not accept")
    for collection, schema in schemas.items():
        # A pattern may leave every hazard it names without a control; it then lists them as open.
        if not document[collection] and not (collection == "hazards" and document["open_hazards"]):
            findings.append(f"{where}: {collection} is empty")
        for index, record in enumerate(document[collection]):
            problems = schema_subset.violations(record, schema)
            findings.extend(f"{where}: {collection}[{index}]: {problem}" for problem in problems)
            if problems:
                continue
            if collection == "verification_cases":
                findings.extend(f"{where}: {record['id']}: evidence {problem}"
                                for p in record["evidence_refs"] if (problem := evidence_problem(root, p)))
                if record["passed"] is not False:
                    findings.append(f"{where}: {record['id']}: 'passed' stays false; the outcome is the CI run's")
    for index, hazard in enumerate(document["open_hazards"]):
        if not (isinstance(hazard, dict) and tuple(hazard) == ("id", "description")
                and isinstance(hazard["id"], str) and HAZARD_ID_RE.fullmatch(hazard["id"])
                and isinstance(hazard["description"], str) and hazard["description"].strip()):
            findings.append(f"{where}: open_hazards[{index}]: must be exactly a HAZ id and a description")
    if state == "planned":
        findings.extend(f"{where}: {problem}" for problem in planned_problems(document))
    if state == "delivered":
        tested = {case.get("requirement_id") for case in document["verification_cases"]
                  if isinstance(case, dict) and case.get("method") == "test"}
        findings.extend(
            f"{where}: {requirement['id']} is delivered and has no verification case with method 'test'"
            for requirement in document["requirements"]
            if isinstance(requirement, dict) and requirement.get("id") and requirement["id"] not in tested)
    return findings


def check(root: Path) -> list[str]:
    """Return every finding for the register under `root`; empty when it is consistent."""
    try:
        schemas = {name: json.loads((root / SCHEMAS / file).read_text(encoding="utf-8"))
                   for name, file in COLLECTIONS.items()}
        grammar = {c["name"] for c in json.loads((root / GRAMMAR).read_text(encoding="utf-8"))["components"]}
    except (OSError, json.JSONDecodeError, KeyError) as error:
        return [f"cannot read an input: {error}"]
    files = sorted((root / RECORDS).glob("*.json"))
    if not files:
        return [f"{RECORDS}: no record file"]

    findings: list[str] = []
    seen: dict[str, str] = {}
    requirements: set[str] = set()
    controls: list[tuple[str, str]] = []
    covered: set[str] = set()
    for path in files:
        where = path.relative_to(root).as_posix()
        try:
            document = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
            findings.append(f"{where}: cannot be read: {error}")
            continue
        own = check_file(root, path, document, schemas, grammar)
        findings.extend(own)
        if own:
            continue
        # Open hazards are registered too, and share the hazards' id space, so one cannot be both.
        for collection in (*COLLECTIONS, "open_hazards"):
            for record in document[collection]:
                if record["id"] in seen:
                    findings.append(f"{where}: {record['id']} is already defined in {seen[record['id']]}")
                seen[record["id"]] = where
        requirements.update(r["id"] for r in document["requirements"])
        covered.update(case["requirement_id"] for case in document["verification_cases"])
        controls.extend((where, f"{h['id']}|{ref}") for h in document["hazards"] for ref in h["controlled_by"])

    for where, pair in controls:
        hazard, ref = pair.split("|")
        if ref not in requirements:
            findings.append(f"{where}: {hazard} is controlled by {ref}, which no record defines")
    findings.extend(f"{seen[r]}: {r} has no verification case" for r in sorted(requirements - covered))
    findings.extend(f"a verification case names {r}, which no record defines" for r in sorted(covered - requirements))

    for adr in sorted((root / "docs/adr").glob("ADR-*.md")):
        number = re.match(r"ADR-(\d+)-", adr.name)
        if number and int(number.group(1)) >= ADR_FIRST:
            for hazard in sorted(named_hazards(adr.read_text(encoding="utf-8")) - set(seen)):
                findings.append(f"docs/adr/{adr.name} names {hazard}, which no record registers")
    return findings


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args(argv)
    findings = check(args.root)
    for finding in findings:
        print(f"{PREFIX}: {finding}")
    print(f"{PREFIX}: {len(findings)} finding(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
