# ADR-057: Lifecycle records per interaction pattern

## Status
Proposed (maintainer acceptance)

## Context

[ADR-026](ADR-026-component-admission-criteria.md) AC-12 asks that the requirements a component
satisfies and the hazards its failure modes relate to be recorded in `software_development_file/`
before it is admitted, registered prospectively rather than reconstructed. Until now nothing was:
every hazard a component introduced lived in an ADR table and an issue's *Impact* section, and the
risk and design files said that no `Requirement`, `Hazard` or `VerificationCase` instance had been
recorded for MduX. Workstreams D and E of epic #388 add the patterns with the most hazard weight
(dialogs, confirmed actions, quantity entry, alarms) and should not repeat that path (#563).

## Medical Device Considerations

- **`IEC 62304:2006 §5.2 Software requirements analysis`** and **`IEC 62304:2006 §7.2 Risk control
  measures`**: the records give a requirement, its source clause, the hazards it controls and the
  evidence that verifies it one place each. They are engineering records, not a device file.
- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`**: a hazard entry names
  a failure mode of the toolkit. It carries no severity, probability or acceptability; a manufacturer
  assesses it for its own device.
- **`IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`**: the
  use-related patterns are what the usability engineering file points at.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **The unit is the interaction pattern, not the component.** "A value outside a closed set is
   refused" serves several components; one record names them all in `components`.
2. **The register is `software_development_file/records/<pattern>.json`**, one file per pattern, with
   the envelope `schema_version`, `pattern` (the file stem), `title`, `registration`, `state`,
   `design`, `components`, `issues`, `requirements`, `hazards`, `open_hazards` and `verification_cases`.
   `requirements`, `hazards` and `verification_cases` hold objects in exactly the field shapes of `docs/iec62304/schemas/` and `mdux.governance`, so a
   record is the object `ComplianceProgram` reads.
3. **Identifiers.** `REQ-IP-<CODE>-NN` and `VER-IP-<CODE>-NN`; a hazard an ADR already names keeps
   that id (`HAZ-LIST-001`), and one no ADR names is `HAZ-IP-<CODE>-NN`. Ids are unique across files
   and are never reused.
3a. **A hazard is listed as controlled only when a named requirement acts on that failure mode**; what
   that requirement leaves open is said in the description. A hazard with no control at all, including
   one an ADR calls open, goes in `open_hazards` as `{id, description}`. It is registered and shares the
   hazards' id space, but stays outside `ComplianceProgram`, whose `Hazard` requires a control: a
   program built from this register therefore does not contain the open hazards, and a release review
   reads them from the files.
4. **Two fields keep a record honest.** `registration` is `prospective` when the record predates the
   implementation and `retrospective` when it was written after it; it does not change afterwards.
   `state` is `planned` or `delivered`. A delivered pattern has at least one verification case of
   method `test` for each of its requirements, and a component list the compiler accepts.
5. **A planned pattern records planned verification** as a case of method `review` whose evidence is
   the design draft it is planned in, and whose requirement says "Planned:". The change that delivers
   the pattern replaces it with its tests and sets `state` to `delivered`.
6. **No outcome and no classification are recorded.** `passed` is always `false` in the register: the
   outcome of a test is the CI run's, not a file's. A safety class is assigned by a manufacturer for
   its device; the validating test supplies the most demanding class only to run the structural checks.
7. **Two checks.** `tests/governance/RecordRegisterTests.cpp` assembles every file into one
   `ComplianceProgram` and runs `validate()`. `tools/docs-lint/check_sdf_records.py` checks what the
   model cannot: envelopes, ids across files, existing paths, delivered-needs-a-test, and that every
   `HAZ-*` id named by ADR-028 to ADR-056 is registered. A later ADR introducing a hazard widens that
   range.
8. **The inventory points at the records.** A component's AC-12 is `met` when it names delivered
   records that list it; `check_component_inventory.py` refuses anything else. `met` says the record
   exists, not that the analysis in it is complete.

## Alternatives Considered

- **Records in markdown fences inside the risk file**: no program could assemble them, and the file
  would restate what ADRs already say.
- **Records built in C++**: a requirement would need a compile to be read, and a documentation-only
  change would be a code change.
- **One record per component**: 49 near-copies of the same refusal requirement, which drift apart.
- **Recording `passed: true` for green tests**: a committed claim that nothing re-establishes.

## Consequences

### Positive
- AC-12 is checkable, and D and E patterns have records before their first change.
- Every ADR hazard is registered: with its control and a named verification, or as open.

### Negative
- A second place names each hazard; the ADR stays the argument, the register the index.
- Most delivered records are retrospective, written from the decisions after the code.

### Risks
- A record can say less than its component does wrong. Identification and acceptability need review
  by someone with domain competence; nothing here replaces it.

## Implementation Notes
Updating a record is part of the change that touches the pattern. A new pattern adds a file.

## References
- [`software_development_file/README.md`](../../software_development_file/README.md)
- ADR-026, ADR-031, ADR-033 to ADR-056

## Approval
- **Decision Date**: 2026-12-09
- **Approved By**: pending maintainer review
