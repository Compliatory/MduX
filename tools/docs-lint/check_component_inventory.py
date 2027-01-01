#!/usr/bin/env python3
"""Fails when the component inventory disagrees with the compiler, with ADR-026, or with the tree.

Host-only tool (ADR-004): standard library only, no third-party dependencies.

`docs/medui/component-inventory.json` records every component epic #388 names against the twelve
admission criteria ADR-026 defines. Half of that file is judgement - whether a criterion is met -
and no script can check a judgement. This one checks the half that is mechanical, which is also the
half that goes stale without anyone noticing:

- the `admitted` and `provisional` components together are exactly the components
  `docs/medui/grammar.json` lists, so the inventory cannot claim a component the compiler rejects
  or omit one it accepts;
- the floor is the one ADR-026 fixes, and no component in the dictionary falls short of it;
- an `admitted` component records no shortfall and a `provisional` one records at least one, so
  neither status can be claimed for a component the criteria describe differently;
- the criteria are exactly the `AC-NN` headings ADR-026 carries, in order;
- a component in the dictionary states every criterion, with a status from the closed set;
- a `met` names evidence, and every evidence path exists;
- a `not-applicable` is recorded only against a criterion ADR-026 makes conditional, and states
  why in `reason`; a universal criterion - one whose requirement holds for every entry of the
  dictionary, AC-01, AC-02 and AC-04 among them - is never `not-applicable`, so the status cannot
  be used to step around the floor or to reach `admitted` without evidence;
- a `partial` or `unmet` names the epic child that closes it - or the children, as a list, when
  what is owed falls to more than one - and each is declared;
- a `proposed` component names a declared workstream and asserts no criteria, because nobody can
  have met a criterion for a component that has not been designed;
- a `declined` component records why;
- AC-01 names the rule it reads, and that rule exists;
- a met AC-03 cites the one cost function every component is costed by and the test that holds its
  estimate to what a screen draws (ADR-068), so it cannot rest on any other file;
- a met AC-12 names only interaction-pattern records under `software_development_file/records/`
  (ADR-057), each delivered and each listing that component;
- every component in the dictionary states its `contract`, `pinned` or `local-extension`, and a
  local extension is labelled in all three places ADR-027 D3 names - an entry of `local_extensions` in
  `medui-conformance.toml`, a row of the register in `docs/parity/requirements.md`, and this file -
  each naming the same MedUI issue, the register and this file the same draft record, one issue for
  each draft, the register filling every column - while a pinned one appears in neither; no label
  names anything else, and a local extension is never `admitted`;
- the same holds for a local entry *inside* a pinned component - a field (`Button.repeat`), a member
  of a closed set (`CriticalButton.on_press=PauseAudio`) or an implementation-local diagnostic
  (`MDUX-X001`) - listed under the inventory's `localEntries`, and the component owning one is never
  `admitted` either.

Usage:
    python3 tools/docs-lint/check_component_inventory.py [--repo-root PATH]

Exit status 0 when the inventory is consistent, 1 otherwise.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

INVENTORY = "docs/medui/component-inventory.json"
GRAMMAR = "docs/medui/grammar.json"
DECISION = "docs/adr/ADR-026-component-admission-criteria.md"
MANIFEST = "medui-conformance.toml"
RECORDS = "software_development_file/records/"
COST_EVIDENCE = ("include/mdux/medui/Cost.cppm", "tests/verify_ui/CostTests.cpp")
REGISTER = "docs/parity/requirements.md"
REGISTER_HEADING = "## Local dictionary extensions"
# Component, draft record, upstream state, introducing child (ADR-027 D3).
REGISTER_COLUMNS = 4
# A draft's upstream state (#648). "Filed" is a proposal and no more; what follows a `;` may say what became of it.
# There is no state for an unfiled draft with an entry: the contract's manifest key requires the proposal.
UPSTREAM_STATE = re.compile(
    r"filed: \[MedUI#(?P<issue>[1-9]\d*)\]\(https://github\.com/Compliatory/MedUI/issues/(?P=issue)\)(?:; .+)?"
)
UPSTREAM_ISSUE = re.compile(r"Compliatory/MedUI#(?P<issue>[1-9]\d*)(?:; .+)?")
NAMED_VALUE_DOMAIN = "a member of namedValues."
MARKDOWN_LINK = re.compile(r"\[(?P<text>[^\]]+)\]\([^)]*\)")

COMPONENT_STATUSES = frozenset({"admitted", "provisional", "proposed", "declined"})
IN_DICTIONARY = frozenset({"admitted", "provisional"})
# ADR-026's floor: the criteria a component may not fall short of in any status. Fixed here rather
# than read from the inventory alone, so that editing the file cannot lower it.
FLOOR = ("AC-01", "AC-02", "AC-04", "AC-05")
# The criteria whose subject a component may simply lack: a value bound at run time (AC-05), an
# interaction (AC-06), an interaction or data-quality state (AC-07), a drawn face (AC-08). Every
# other criterion is universal, and that is the default on purpose: a criterion added to ADR-026
# cannot be waived until someone lists it here, in a reviewed change to this file.
CONDITIONAL = frozenset({"AC-05", "AC-06", "AC-07", "AC-08"})
SHORTFALLS = frozenset({"partial", "unmet"})
CRITERION_STATUSES = frozenset({"met", "partial", "unmet", "not-applicable"})
CONTRACTS = frozenset({"pinned", "local-extension"})
# ADR-027 D3's entry forms: a component, a field of one, a member of a field's closed set, or an
# implementation-local diagnostic `MDUX-X###`. Never a `MEDUI-E###`: MEDUI-DEC-010 keeps that namespace.
ENTRY_FORM = re.compile(
    r"(?P<component>[A-Z][A-Za-z0-9]*)(?:\.(?P<field>[a-z][a-z0-9_]*)(?:=(?P<member>[A-Z][A-Za-z0-9]*))?)?"
    r"|(?P<diagnostic>MDUX-X\d{3})"
)
PROPOSAL_ISSUE = re.compile(r"https://github\.com/Compliatory/MedUI/issues/(?P<issue>[1-9]\d*)")
# The comment that labelled an entry before the pin defined `local_extensions`. A branch written then must not
# bring one back: nothing reads it, so the entry would be labelled for its author alone.
RETIRED_LABEL = re.compile(r"^\s*#\s*local-extension\s*:")
CRITERION_HEADING = re.compile(r"^### (?P<id>AC-\d{2}) (?P<title>.+?)\s*$", re.MULTILINE)
PREFIX = "mdux-component-inventory"
GALLERY_MATRIX = "docs/medui/gallery-matrix.json"


def decision_criteria(text: str) -> list[tuple[str, str]]:
    """Return the (id, title) pairs ADR-026 defines, in document order."""
    return [(match["id"], match["title"]) for match in CRITERION_HEADING.finditer(text)]


def manifest_extensions(text: str) -> tuple[list[tuple[str, str]], list[str]]:
    """Return the (entry, MedUI issue) pairs `medui-conformance.toml` declares, and what is wrong with the others.

    `conformance_spec` holds the whole file to the contract's own schema; this reads what the three labels share.
    """
    problems = [
        f"comment {line.strip()!r} labels nothing; declare the entry under local_extensions"
        for line in text.splitlines() if RETIRED_LABEL.match(line)
    ]
    try:
        declared = tomllib.loads(text).get("local_extensions", [])
    except tomllib.TOMLDecodeError as error:
        return [], [*problems, f"is not valid TOML: {error}"]
    if not isinstance(declared, list):
        return [], [*problems, "local_extensions must be an array"]
    labels: list[tuple[str, str]] = []
    for item in declared:
        entry, proposal = (item.get("entry"), item.get("proposal")) if isinstance(item, dict) else (None, None)
        issue = PROPOSAL_ISSUE.fullmatch(proposal) if isinstance(proposal, str) else None
        if isinstance(entry, str) and ENTRY_FORM.fullmatch(entry) and issue:
            labels.append((entry, issue["issue"]))
        else:
            problems.append(f"malformed local extension {item!r}; write "
                            '{ entry = "<Entry>", proposal = "https://github.com/Compliatory/MedUI/issues/<N>" }')
    return labels, problems


def register_cell(cell: str) -> str:
    """Return a register cell's plain text: a Markdown link's text, without code spans or padding."""
    cell = cell.strip()
    if link := MARKDOWN_LINK.fullmatch(cell):
        cell = link["text"]
    return cell.strip().strip("`").strip()


def register_extensions(text: str) -> tuple[list[tuple[str, str, str]], list[str]] | None:
    """Return the register's (name, draft, upstream state) entries and its malformed rows, or None without its section.

    A row is malformed unless it fills every column ADR-027 D3 names: the component, its draft
    record, its upstream state and the child that introduced it.
    """
    lines = text.splitlines()
    try:
        start = lines.index(REGISTER_HEADING)
    except ValueError:
        return None
    rows: list[str] = []
    for line in lines[start + 1:]:
        if line.startswith("## "):
            break
        if line.startswith("|"):
            rows.append(line)
    entries: list[tuple[str, str, str]] = []
    malformed: list[str] = []
    # The first table row is the header, the second its separator; everything after is an entry.
    for row in rows[2:]:
        cells = [register_cell(cell) for cell in row.strip().strip("|").split("|")]
        if len(cells) != REGISTER_COLUMNS or not all(cells):
            malformed.append(row)
            continue
        entries.append((cells[0], cells[1], cells[2]))
    return entries, malformed


def check_upstream(rows: list[tuple[str, str, str]], recorded: dict[str, object], declared: dict[str, str]) -> list[str]:
    """Check each draft's upstream state (#648): well formed, one per draft, and the same issue in all three places."""
    findings: list[str] = []
    states: dict[str, str] = {}
    for name, draft, state in rows:
        form = UPSTREAM_STATE.fullmatch(state)
        if form is None:
            findings.append(f"{REGISTER}: {name} has upstream state {state!r}; write "
                            "'filed: [MedUI#N](https://github.com/Compliatory/MedUI/issues/N)'")
            continue
        if states.setdefault(draft, state) != state:
            findings.append(f"{REGISTER}: {name} gives {draft} another upstream state than the rows above it")
        if declared.get(name, form["issue"]) != form["issue"]:
            findings.append(f"{name}: {MANIFEST} names MedUI#{declared[name]} as its proposal and {REGISTER} {state!r}")
        if name not in recorded:
            continue  # reported as a label the inventory does not carry
        upstream = recorded[name]
        named = UPSTREAM_ISSUE.fullmatch(upstream) if isinstance(upstream, str) else None
        if (named["issue"] if named else upstream) != form["issue"]:
            findings.append(f"{name}: upstream is {upstream!r} in the inventory and {state!r} in {REGISTER}")
    return findings


def grammar_accepts(grammar: dict, form: re.Match) -> bool:
    """Say whether the compiler's published grammar accepts the field, member or diagnostic `form` names."""
    if form["diagnostic"]:
        return any(item.get("code") == form["diagnostic"] for item in grammar.get("diagnostics", []))
    component = next((item for item in grammar.get("components", []) if item.get("name") == form["component"]), None)
    field = next((item for item in (component or {}).get("fields", []) if item.get("name") == form["field"]), None)
    if field is None:
        return False
    if form["member"] is None:
        return True
    # A field reaches its closed set through its domain, never through its own name: the published
    # form of such a domain is "a member of namedValues.<set>", as medui_tools_spec reads it too.
    domain = next((item for item in grammar.get("fieldDomains", []) if item.get("name") == field.get("domain")), {})
    form_text = domain.get("form", "")
    if not isinstance(form_text, str) or not form_text.startswith(NAMED_VALUE_DOMAIN):
        return False
    return form["member"] in grammar.get("namedValues", {}).get(form_text.removeprefix(NAMED_VALUE_DOMAIN), [])


def check_contracts(
    components: list, criteria: list, local_entries: object, grammar: dict, manifest: str, register: str, root: Path
) -> list[str]:
    """Check ADR-027 D3: every local extension is labelled in all three places, alike, and nothing else is."""
    findings: list[str] = []
    ac01 = next((item for item in criteria if item.get("id") == "AC-01"), {})
    rule = ac01.get("rule")
    if rule is None:
        findings.append("AC-01: names no rule; it reads ADR-027's local-extension rule")
    elif problem := evidence_problem(root, rule):
        findings.append(f"AC-01: rule {problem.removeprefix('evidence path ')}")

    labelled, malformed = manifest_extensions(manifest)
    findings.extend(f"{MANIFEST}: {problem}" for problem in malformed)
    parsed = register_extensions(register)
    if parsed is None:
        findings.append(f"{REGISTER}: has no '{REGISTER_HEADING}' section")
        rows: list[tuple[str, str, str]] = []
    else:
        rows, malformed_rows = parsed
        findings.extend(
            f"{REGISTER}: register row {row!r} must fill all {REGISTER_COLUMNS} columns" for row in malformed_rows
        )
    registered = [(name, draft) for name, draft, _ in rows]
    # What each place says of an entry: the manifest its MedUI issue, the register its draft record.
    labels_of: dict[str, dict[str, str]] = {}
    for source, labels in ((MANIFEST, labelled), (REGISTER, registered)):
        names = [name for name, _ in labels]
        for name in sorted({name for name in names if names.count(name) > 1}):
            findings.append(f"{source}: labels {name} more than once")
        labels_of[source] = dict(labels)

    local: dict[str, object] = {}
    upstream: dict[str, object] = {}
    for component in components:
        name, status = component.get("name"), component.get("status")
        if not isinstance(name, str) or status not in COMPONENT_STATUSES:
            continue
        contract = component.get("contract")
        if status not in IN_DICTIONARY:
            if contract is not None:
                findings.append(f"{name}: a '{status}' component states a contract; only a dictionary entry has one")
            continue
        if contract not in CONTRACTS:
            findings.append(f"{name}: contract {contract!r} is not one of {sorted(CONTRACTS)}")
            continue
        criterion = component.get("criteria", {}).get("AC-01", {}) if isinstance(component.get("criteria"), dict) else {}
        evidence = criterion.get("evidence") if isinstance(criterion, dict) else None
        evidence = evidence if isinstance(evidence, list) else []
        if contract == "pinned":
            if MANIFEST not in evidence:
                findings.append(f"{name}: a pinned entry's AC-01 evidence must name {MANIFEST}")
            if "proposal" in component:
                findings.append(f"{name}: a pinned entry names no proposal; it is already in the contract")
            continue
        # ADR-027 D4: admission needs AC-10's upstream cases, which a local extension cannot have.
        if status == "admitted":
            findings.append(f"{name}: a local extension cannot be 'admitted'; it is admitted only once a pinned release defines it")
        proposal = component.get("proposal")
        local[name] = proposal
        upstream[name] = component.get("upstream")
        if not isinstance(proposal, str) or not proposal.strip():
            findings.append(f"{name}: a local extension must name its draft record in proposal")
        for required in (MANIFEST, REGISTER):
            if required not in evidence:
                findings.append(f"{name}: a local extension's AC-01 evidence must name {required}")

    # Entries inside a pinned component (ADR-027 D3). Their owner keeps `contract: pinned`, since
    # the rest of it is the contract's, but owes the same evidence and the same bar on admission.
    in_dictionary = {
        component.get("name"): component for component in components
        if isinstance(component.get("name"), str) and component.get("status") in IN_DICTIONARY
    }
    entries = local_entries if isinstance(local_entries, list) else []
    if not isinstance(local_entries, list):
        findings.append("localEntries: must be a list")
    owners: set[str] = set()
    for item in entries:
        entry = item.get("entry") if isinstance(item, dict) else None
        form = ENTRY_FORM.fullmatch(entry) if isinstance(entry, str) else None
        if form is None or (form["component"] and not form["field"]):
            findings.append(
                f"localEntries: {entry!r} is not a field, member or diagnostic entry; "
                "a whole component is labelled by its own contract"
            )
            continue
        if entry in local:
            findings.append(f"localEntries: {entry} is listed more than once")
        proposal = item.get("proposal")
        local[entry] = proposal
        upstream[entry] = item.get("upstream")
        if not isinstance(proposal, str) or not proposal.strip():
            findings.append(f"localEntries: {entry} must name its draft record in proposal")
        # A label for something the compiler does not accept is stale, or names an entry that was
        # never built; either way it is a claim about the dictionary the dictionary does not bear out.
        if not grammar_accepts(grammar, form):
            findings.append(f"localEntries: {entry} is not accepted by the compiler according to {GRAMMAR}")
        if form["diagnostic"]:
            continue
        owner = in_dictionary.get(form["component"])
        if owner is None:
            findings.append(f"localEntries: {entry} extends {form['component']}, which is not in the dictionary")
        elif owner.get("contract") != "pinned":
            findings.append(
                f"localEntries: {entry} extends {form['component']}, a local extension already; "
                "its fields are part of it"
            )
        else:
            owners.add(form["component"])
    for name in sorted(owners):
        owner = in_dictionary[name]
        criterion = owner.get("criteria", {}).get("AC-01", {}) if isinstance(owner.get("criteria"), dict) else {}
        evidence = criterion.get("evidence") if isinstance(criterion, dict) else None
        evidence = evidence if isinstance(evidence, list) else []
        if REGISTER not in evidence:
            findings.append(f"{name}: owns a local entry, so its AC-01 evidence must name {REGISTER}")
        if owner.get("status") == "admitted":
            findings.append(f"{name}: owns a local entry and cannot be 'admitted' until a pinned release defines it")

    findings.extend(check_upstream(rows, upstream, labels_of[MANIFEST]))
    for source, labels in labels_of.items():
        for name in sorted(set(local) - set(labels)):
            findings.append(f"{name}: a local extension the inventory records is not labelled in {source}")
        for name in sorted(set(labels) - set(local)):
            findings.append(f"{name}: labelled a local extension in {source} but not one in the inventory")
    for name in sorted(set(local) & set(labels_of[REGISTER])):
        if isinstance(local[name], str) and labels_of[REGISTER][name] != local[name]:
            findings.append(
                f"{name}: {REGISTER} names draft record {labels_of[REGISTER][name]!r}, the inventory {local[name]!r}"
            )
    return findings


def evidence_problem(root: Path, path: object) -> str | None:
    """Say why `path` is not evidence in the repository under `root`, or None when it is.

    Relative and contained, as well as present: `root / "/"` is the filesystem root and
    `root / "../x"` is somebody else's file, and both exist.
    """
    if not isinstance(path, str) or not path.strip():
        return f"evidence path {path!r} is not a path"
    if Path(path).is_absolute():
        return f"evidence path {path!r} is absolute; evidence is named relative to the repository"
    resolved = (root / path).resolve()
    if not resolved.is_relative_to(root.resolve()):
        return f"evidence path {path!r} leaves the repository"
    if not resolved.exists():
        return f"evidence path {path!r} does not exist"
    return None


def check_criterion(name: str, criterion: str, entry: object, children: set[str], root: Path) -> list[str]:
    """Check one criterion entry of one component in the dictionary."""
    where = f"{name} {criterion}"
    if not isinstance(entry, dict):
        return [f"{where}: must be an object"]
    status = entry.get("status")
    if status not in CRITERION_STATUSES:
        return [f"{where}: status {status!r} is not one of {sorted(CRITERION_STATUSES)}"]
    findings: list[str] = []
    # Checked for every status that may carry it, not only `met`: a `partial` entry citing a file
    # that is not there is the same false statement, made about half a criterion.
    evidence = entry.get("evidence")
    if evidence is not None and status != "not-applicable":
        if not isinstance(evidence, list):
            findings.append(f"{where}: evidence must be a list of repository paths")
        else:
            findings.extend(f"{where}: {problem}" for path in evidence if (problem := evidence_problem(root, path)))
    if status == "met":
        if not isinstance(evidence, list) or not evidence:
            findings.append(f"{where}: 'met' names no evidence")
    elif status in SHORTFALLS:
        if criterion in FLOOR:
            findings.append(f"{where}: a floor criterion cannot be '{status}'; the component may not be in the dictionary")
        closed_by = entry.get("closedBy")
        owners = closed_by if isinstance(closed_by, list) else [closed_by]
        if not owners or len(set(map(str, owners))) != len(owners) or any(owner not in children for owner in owners):
            findings.append(f"{where}: '{status}' must name a declared child in closedBy, found {closed_by!r}")
        if not entry.get("note"):
            findings.append(f"{where}: '{status}' must say what is missing in note")
    else:
        if criterion not in CONDITIONAL:
            findings.append(
                f"{where}: 'not-applicable' is not available for a universal criterion; "
                f"only {sorted(CONDITIONAL)} may not apply"
            )
        reason = entry.get("reason")
        if not isinstance(reason, str) or not reason.strip():
            findings.append(f"{where}: 'not-applicable' must say why in reason")
        if "evidence" in entry or "closedBy" in entry:
            findings.append(f"{where}: 'not-applicable' claims nothing and owes nothing; it carries only a reason")
    return findings


def check_cost(name: str, entry: object) -> list[str]:
    """A met AC-03 cites the shared cost function and the test that holds it to the drawing (ADR-068)."""
    if not isinstance(entry, dict) or entry.get("status") != "met":
        return []
    evidence = entry.get("evidence")
    cited = evidence if isinstance(evidence, list) else []
    return [f"{name} AC-03: evidence does not cite {path}" for path in COST_EVIDENCE if path not in cited]


def check_records(name: str, entry: object, root: Path) -> list[str]:
    """A met AC-12 rests on records that exist, describe delivered behaviour and list the component."""
    if not isinstance(entry, dict) or entry.get("status") != "met":
        return []
    evidence = entry.get("evidence")
    findings: list[str] = []
    for path in evidence if isinstance(evidence, list) else []:
        # Only files directly in the records directory: the ones check_sdf_records.py and the C++ test validate.
        if not (isinstance(path, str) and path.startswith(RECORDS) and path.endswith(".json")
                and "/" not in path[len(RECORDS):]):
            findings.append(f"{name} AC-12: evidence {path!r} is not a record under {RECORDS}")
            continue
        try:
            record = json.loads((root / path).read_text(encoding="utf-8"))
            components, state = record["components"], record["state"]
        except (OSError, UnicodeDecodeError, json.JSONDecodeError, KeyError, TypeError):
            findings.append(f"{name} AC-12: {path} cannot be read as a record")
            continue
        if state != "delivered" or name not in components:
            findings.append(f"{name} AC-12: {path} is not a delivered record listing {name}")
    return findings


def check(root: Path) -> list[str]:
    """Return every finding for the inventory under `root`; empty when it is consistent."""
    try:
        inventory = json.loads((root / INVENTORY).read_text(encoding="utf-8"))
        grammar = json.loads((root / GRAMMAR).read_text(encoding="utf-8"))
        decision = (root / DECISION).read_text(encoding="utf-8")
        manifest = (root / MANIFEST).read_text(encoding="utf-8")
        register = (root / REGISTER).read_text(encoding="utf-8")
    except (OSError, json.JSONDecodeError) as error:
        return [f"cannot read an input: {error}"]

    findings: list[str] = []

    declared = [(item.get("id"), item.get("title")) for item in inventory.get("criteria", [])]
    defined = decision_criteria(decision)
    if declared != defined:
        findings.append(
            f"criteria differ from the headings of {DECISION}: inventory has {declared}, the decision defines {defined}"
        )
    criterion_ids = [identifier for identifier, _ in declared]

    if tuple(inventory.get("floor", ())) != FLOOR:
        findings.append(f"floor is {inventory.get('floor')!r}; {DECISION} fixes it at {list(FLOOR)}")
    # The floor is fixed here, so it must also be *declared*: a floor criterion deleted from the
    # decision, the inventory's list and every component at once would otherwise leave all three in
    # agreement and nothing checking it.
    if missing := [identifier for identifier in FLOOR if identifier not in criterion_ids]:
        findings.append(f"floor criteria {missing} are not among the declared criteria; the floor cannot be removed by omission")

    children = {item.get("id") for item in inventory.get("children", [])}
    if len(children) != len(inventory.get("children", [])):
        findings.append("children: an id is declared twice")

    components = inventory.get("components", [])
    names = [component.get("name") for component in components]
    for name in sorted({name for name in names if names.count(name) > 1}, key=str):
        findings.append(f"{name}: listed more than once")

    in_dictionary = {c.get("name") for c in components if c.get("status") in IN_DICTIONARY}
    in_grammar = {component["name"] for component in grammar.get("components", [])}
    for name in sorted(in_grammar - in_dictionary):
        findings.append(f"{name}: in {GRAMMAR} but neither 'admitted' nor 'provisional' in the inventory")
    for name in sorted(in_dictionary - in_grammar):
        findings.append(f"{name}: in the dictionary according to the inventory but absent from {GRAMMAR}")

    for component in components:
        name = component.get("name")
        status = component.get("status")
        if not isinstance(name, str) or not name:
            findings.append("a component has no name")
            continue
        if status not in COMPONENT_STATUSES:
            findings.append(f"{name}: status {status!r} is not one of {sorted(COMPONENT_STATUSES)}")
            continue
        criteria = component.get("criteria")
        if status in IN_DICTIONARY:
            if not isinstance(criteria, dict) or list(criteria) != criterion_ids:
                findings.append(f"{name}: must state exactly the criteria {criterion_ids}, in order")
                continue
            for criterion, entry in criteria.items():
                findings.extend(check_criterion(name, criterion, entry, children, root))
                if criterion == "AC-03":
                    findings.extend(check_cost(name, entry))
                if criterion == "AC-12":
                    findings.extend(check_records(name, entry, root))
            owed = sorted(
                criterion
                for criterion, entry in criteria.items()
                if isinstance(entry, dict) and entry.get("status") in SHORTFALLS
            )
            if status == "admitted" and owed:
                findings.append(f"{name}: 'admitted' but {owed} are not met; it is 'provisional'")
            if status == "provisional" and not owed:
                findings.append(f"{name}: 'provisional' but records no shortfall; it is 'admitted'")
            continue
        if criteria is not None:
            findings.append(f"{name}: a '{status}' component asserts criteria")
        if status == "proposed" and component.get("workstream") not in children:
            findings.append(f"{name}: workstream {component.get('workstream')!r} is not a declared child")
        if status == "declined" and not component.get("reason"):
            findings.append(f"{name}: 'declined' records no reason")
    findings.extend(check_gallery_matrix([c for c in components if c.get("status") in IN_DICTIONARY], root))
    findings.extend(check_state_carriers(components, grammar))
    findings.extend(check_quality_applicability(grammar))
    findings.extend(
        check_contracts(
            components, inventory.get("criteria", []), inventory.get("localEntries", []), grammar, manifest, register,
            root,
        )
    )
    return findings


def check_state_carriers(components: list[dict], grammar: dict) -> list[str]:
    """ADR-034: each dictionary entry records the non-colour carriers the compiler's grammar states for it."""
    stated = {
        component["name"]: sorted({entry.get("carrier") for entry in component.get("stateCarriers", [])})
        for component in grammar.get("components", [])
    }
    findings: list[str] = []
    for component in components:
        name = component.get("name")
        if component.get("status") not in IN_DICTIONARY or name not in stated:
            continue
        recorded = component.get("stateCarriers")
        if not isinstance(recorded, list) or not all(isinstance(item, str) for item in recorded):
            findings.append(f"{name}: must record stateCarriers, a list that is empty for a component with no state")
        elif sorted(recorded) != stated[name]:
            findings.append(f"{name}: records stateCarriers {sorted(recorded)}, but {GRAMMAR} states {stated[name]}")
    return findings


def check_quality_applicability(grammar: dict) -> list[str]:
    """ADR-063: the grammar states, for every component, whether it takes a data quality, and why not if not."""
    findings = []
    for component in grammar.get("components", []):
        name = component.get("name")
        declared = component.get("dataQuality")
        if not isinstance(declared, dict) or declared.get("applicability") not in ("node", "cell", "excluded"):
            findings.append(f"{GRAMMAR}: {name} declares no data-quality applicability (node, cell or excluded)")
        elif declared["applicability"] == "excluded" and not str(declared.get("reason", "")).strip():
            findings.append(f"{GRAMMAR}: {name} is excluded from data quality without a reason")
    return findings


def check_gallery_matrix(components: list[dict], root: Path) -> list[str]:
    """AC-11's gallery clause is mechanical (#560, ADR-092): `met` rests on the generated matrix and on nothing else.

    A component records AC-11 `met` only when it cites the matrix and the matrix shows no `missing` cell for it, and a
    component the matrix has a gap for may not claim it. The other clauses of AC-11 - documented, in the grammar,
    serialised, offered by the editor, a preview fixture - are gated by their own checks and by review.
    """
    claimed = [c for c in components if isinstance(c.get("criteria"), dict) and isinstance(c["criteria"].get("AC-11"), dict)
               and c["criteria"]["AC-11"].get("status") == "met"]
    if not claimed:
        return []
    path = root / GALLERY_MATRIX
    if not path.is_file():
        return [f"{GALLERY_MATRIX} is missing: AC-11's gallery clause has nothing to rest on"]
    try:
        matrix = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        return [f"{GALLERY_MATRIX} is not JSON: {error}"]
    gaps = {
        entry["name"]: sum(row["cells"].count("M") for row in entry["states"] if row["status"] == "cells")
        for entry in matrix.get("components", [])
    }
    findings = []
    for component in components:
        criteria = component.get("criteria")
        entry = criteria.get("AC-11") if isinstance(criteria, dict) else None
        if not isinstance(entry, dict) or entry.get("status") != "met":
            continue
        name = component["name"]
        if GALLERY_MATRIX not in entry.get("evidence", []):
            findings.append(f"{name}: AC-11 'met' does not cite {GALLERY_MATRIX}")
        if name not in gaps:
            findings.append(f"{name}: AC-11 'met' but {GALLERY_MATRIX} has no entry for it")
        elif gaps[name]:
            findings.append(f"{name}: AC-11 'met' but {GALLERY_MATRIX} has {gaps[name]} missing cell(s) for it")
    return findings


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parents[2])
    arguments = parser.parse_args(argv)
    findings = check(arguments.repo_root)
    for finding in findings:
        print(f"{PREFIX}: {finding}", file=sys.stderr)
    if findings:
        print(f"{PREFIX}: {len(findings)} finding(s)", file=sys.stderr)
        return 1
    print(f"{PREFIX}: {INVENTORY} is consistent")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
