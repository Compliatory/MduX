# Risk Management File — MduX

> Filled-in example for MduX itself. See
> `software_development_file/templates/ISO_14971/Risk_Management_File.md` for the blank template,
> `docs/iso14971/README.md` for the underlying clause-by-clause guidance, and
> `docs/iec62304/05-risk-management-process.md` for the software-specific slice of this process.

## Document control

- **Product / software item:** MduX
- **Scope note:** this file documents how MduX's `mdux.governance` types and design
  mechanisms are *intended* to support a manufacturer's own ISO 14971 risk management file for a
  device built on MduX — it is not a risk management file for a specific finished device, since
  MduX has no clinical intended use of its own. Toolkit hazards and their controls are recorded per
  interaction pattern in [`records/`](../../records/) (ADR-057); **no severity, probability or
  acceptability has been estimated for any of them.**

## 1. Risk management plan summary

> `ISO 14971:2019 §4.4 Risk management plan`

An application sets `mdux::ComplianceMetadata.deviceClass` to a free-form string
(`include/mdux/mdux.cppm`) intended to record a safety classification (Class A/B/C — MduX keeps
Class A in scope, unlike TrustSC's Class B/C-only model). **This is not a checked enum**: nothing in
MduX validates that the value is one of `"A"`/`"B"`/`"C"`, and nothing ties it to how much of
`ComplianceProgram::validate()`'s enforcement applies, the way TrustSC's `SafetyClass` does. A
manufacturer should not assume setting `deviceClass` triggers any classification-dependent behavior.

## 2. Risk analysis

> `ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`

`mdux::governance::Hazard { id, description, controlledBy }` (`mdux.governance`, issue #34) is the
type meant to record the outcome of a manufacturer's hazard analysis —
`ComplianceProgram::validate()` rejects a `Hazard` with an empty `controlledBy` list, so a hazard
cannot be recorded without at least one `Requirement` addressing it, and rejects a `controlledBy`
entry naming a `Requirement` that doesn't exist (`UnresolvedHazardControl`). Its fields are
field-aligned with [`docs/iso14971/schemas/risk-record.schema.json`](../../../docs/iso14971/schemas/risk-record.schema.json),
checked by `tools/docs-lint/check_schema_type_drift.py`. The hazards of MduX's
own interaction patterns are recorded under [`records/`](../../records/): those with a control as
`Hazard` records with named verification, which `evidence_tests` validates as one
`ComplianceProgram`, and those with none as `open_hazards`.
There is still no example application showing a device's own risk analysis.

### Failure modes recorded by ADRs

Some design decisions introduce software failure modes before any code that could exhibit them
exists. Those are recorded prospectively in the decision that introduces them, and this file points
at them rather than copying them:

- [ADR-028](../../../docs/adr/ADR-028-script-support-shaping-in-the-baker.md) decision 6 —
  `HAZ-SCRIPT-001` to `HAZ-SCRIPT-010`: mis-shaped, misplaced, reordered or wrongly broken clinical
  text once shaping moves into the font baker for epic #388's script tiers.
- [ADR-029](../../../docs/adr/ADR-029-draw-primitives-by-tessellation.md) decision 7 —
  `HAZ-DRAW-001` to `HAZ-DRAW-005`: a wholly clipped child drawn everywhere, a clamped shape, vertices
  that differ between toolchains, a translucent primitive blended twice, and an aliased thin curve -
  the first four with controls implemented and tested by #397, the fifth open per component.

- [ADR-031](../../../docs/adr/ADR-031-interaction-and-data-quality-states.md) decision 7 —
  `HAZ-STATE-001` to `HAZ-STATE-005`: a stale value read as live, a disabled control (above all a
  critical one) read as enabled, an invalid or out-of-range value read as a reading, a state drawn on
  the wrong node, and marks hiding the value they qualify - the third and fourth with controls
  implemented and tested by #399, the others resting on the host's rule or on contrast checks that do
  not exist yet.
- [ADR-038](../../../docs/adr/ADR-038-range-controls-over-a-baked-unit-table.md) decision 10 —
  `HAZ-RANGE-001` to `HAZ-RANGE-005`: a value read in the wrong unit (the mmHg/kPa confusion, which is
  why a unit table admits one unit per quantity), a shown value that is not the device's, an unintended
  change of a setting, a number misread through its format, and low and high limits taken for each
  other - the first three with controls implemented and tested by #450, the fourth with a control
  added by #496 (locale number formats) and a residual left open, the fifth largely open. A second unit
  for one quantity (mmHg beside kPa, mg/dL beside mmol/L) is refused until the first of these is
  re-evaluated: a number carried across scales differs by a factor an operator may not notice.
- [ADR-051](../../../docs/adr/ADR-051-locale-aware-dynamic-values.md) — `HAZ-LOCALE-001` and
  `HAZ-LOCALE-002`: a value read under another locale's convention, and a sentence that states
  something else through a wrong plural form or a dropped value - structural controls implemented and
  tested by #496, the wording and plural forms unreviewed by a competent speaker.
- [ADR-052](../../../docs/adr/ADR-052-bidirectional-text-resolved-at-bake-time.md) — `HAZ-BIDI-001` to
  `HAZ-BIDI-003`: a value or unit reordered or detached by right-to-left text, a digit shape the reader
  misreads, and a correct order parsed wrongly - the first with controls implemented and tested by #498,
  the other two open until a competent reader reviews each right-to-left locale. None is approved.
- [ADR-088](../../../docs/adr/ADR-088-arabic-joining-hebrew-points-and-the-first-right-to-left-locale.md) —
  `HAZ-SCRIPT-001`, `004`, `005` and `006` for the candidate locale `ar-SA`: joined forms, required ligatures and
  mark placement are implemented and tested against one registered face, and what the baker cannot draw is refused;
  the controls remain **proposed and unverified** (native-reader review, the digit shape, screens verified in the
  locale and the direction of increasing values are all outstanding), and no locale is approved.
- [ADR-089](../../../docs/adr/ADR-089-line-breaking-with-uax-14-and-the-east-asian-prohibitions.md) —
  `HAZ-SCRIPT-008` for East Asian text: line breaking follows the Unicode algorithm checked against its conformance
  file, no boundary is offered inside a value and its unit, and truncation of such text is refused. The control is
  **proposed and unverified**: no native reader has reviewed it, no East Asian font or locale exists, and a value and its
  unit in a left-to-right string broken by the space rule are not protected (an open point of the ADR).
- [ADR-090](../../../docs/adr/ADR-090-devanagari-shaping-thai-mark-stacking-and-baked-thai-break-opportunities.md) —
  `HAZ-SCRIPT-002`, `HAZ-SCRIPT-003` and `HAZ-SCRIPT-008` for Devanagari and Thai: a syllable or feature the baker cannot
  place is refused, a Thai string breaks only at offsets a person committed, and none is accepted inside a value and its
  unit. The controls are **proposed and unverified**: no native reader has reviewed the reordering or any break list, no
  Devanagari or Thai font or locale exists, and the tests use synthetic fonts.
- [ADR-043](../../../docs/adr/ADR-043-selection-from-a-closed-list.md) decision 10 —
  `HAZ-LIST-001` to `HAZ-LIST-005`: an entry chosen that was not meant, a shown selection that is not
  the device's, an open list hiding what must be seen, a press falling through it or a halt swallowed
  by it, and a chosen entry out of sight on another page - the first four with controls implemented
  and tested by #486, the fifth open.
- [ADR-044](../../../docs/adr/ADR-044-button-families-and-hold-to-repeat.md) decision 8 —
  `HAZ-BTN-001` to `HAZ-BTN-004`: a symbol read as another action, the wrong key of a matrix, a value
  stepped past the intent by a held control, and repetition outliving the finger - each with controls
  implemented and tested by #487 and a residual part left open.
- [ADR-045](../../../docs/adr/ADR-045-scalar-indicators-and-zone-bands.md) decision 8 —
  `HAZ-SCA-001` to `HAZ-SCA-004`: no data read as a low value, a fill off its value, a zone band read
  as a state, and a scale that does not line up with its bar - each with a residual part left open.
- [ADR-046](../../../docs/adr/ADR-046-charts-with-build-measured-axes.md) decision 9 —
  `HAZ-CHT-001` to `HAZ-CHT-005`: a point plotted off its value, one series read as another, a gap read
  as data, a saturated sample read as a true limit, and a series nothing names - each with a residual
  part left open.
- [ADR-047](../../../docs/adr/ADR-047-paged-tables-and-lists-with-per-cell-data-quality.md) decision 8 —
  `HAZ-TBL-001` to `HAZ-TBL-005`: a value read on the wrong row, a stale cell taken for current, a row
  on another page taken not to exist, no data read as an empty table, and a word index naming the wrong
  word - each with a residual part left open.
- [ADR-048](../../../docs/adr/ADR-048-machine-readable-marks-from-build-time-encoding.md) —
  `HAZ-MRK-001` to `HAZ-MRK-003`: a mark that encodes something else, a mark that does not scan, and a
  static mark read as describing live state - each with a residual part left open.
- [ADR-053](../../../docs/adr/ADR-053-governed-text-entry-across-scripts.md) — `HAZ-ENTRY-001` to
  `HAZ-ENTRY-005`: a mark attached to a letter it was not typed after, one value held in two forms, a refused
  keystroke the operator does not notice (the host's to show; open), an unjoined or spelled-out entry read wrongly
  (Tiers 2 and 4, designed, not implemented), and a value reordered in a right-to-left field (designed control: such a
  field admits right-to-left letters and the space only).
- [ADR-054](../../../docs/adr/ADR-054-text-entry-components.md) — `HAZ-ENTRY-006` to `HAZ-ENTRY-009`: a key that
  types into a field other than the one the operator is entering (control: one compiled target), a key whose
  legend is not what it types or a layout the locale's users do not expect (no native review; open), a masked
  value entered wrongly and not noticed (open: the mask shows only how many scalars are held), and a note whose
  line break changes how a number reads (control: nothing wraps).
- [ADR-055](../../../docs/adr/ADR-055-date-and-time-entry.md) — `HAZ-DATE-001` to `HAZ-DATE-004`: a date entered or
  read with day and month exchanged because the order is not the one the operator expects (controls: the order is
  the bound locale's own, each field is captioned and the month is shown by name; a device set to the wrong locale
  is the host's to prevent, open), a step that silently changes another field (control: nothing carries, wraps or is
  clamped), a value defaulted to a date nobody chose (control: an unbound control shows nothing), and a reader of
  another calendar taking a Gregorian date for their own (open: only the Gregorian calendar is offered).
- [ADR-056](../../../docs/adr/ADR-056-right-to-left-layout-variant.md) — `HAZ-MIRROR-001` to
  `HAZ-MIRROR-005`: a waveform, time axis or anatomical image reflected, a press resolving to another control
  after mirroring, a screen drawn in the wrong arrangement, and a setting adjusted the wrong way by a reader who
  expects a mirrored slider.

Each of these ids is registered under [`records/`](../../records/) (`check_sdf_records.py` refuses an
unregistered one): under `hazards` with the requirement that controls it and the evidence that
verifies it, its description saying what remains open, or under `open_hazards` where **no control
exists**. Open hazards are not in the `ComplianceProgram` the test validates; read them in the files.
The records carry no severity, probability or acceptability; a manufacturer integrating MduX assesses
them in its own device context.

## 3. Risk evaluation

> `ISO 14971:2019 §6 Risk evaluation`

Not automated by `mdux.governance` — deciding whether an estimated risk is acceptable
as-is is the manufacturer's clinical/regulatory judgment. The types record the *outcome* of that
judgment (which hazards have controls) but do not perform the evaluation itself.

## 4. Risk control

> `ISO 14971:2019 §7.3 Implementation of risk control measures`

Every risk control measure is required to exist as an actual `Requirement`
(`include/mdux/governance/Compliance.cppm`), not a free-floating note — `Hazard.controlledBy` is a
list of requirement IDs. Each such `Requirement` must in turn have at least one `VerificationCase`
discharging it (`ComplianceProgram::validate()`'s `UnverifiedRequirement` check), so a risk control
measure cannot pass structural validation without a defined verification activity. That check does
not prove the activity passed: `VerificationCase.passed` is evaluated separately by
`releaseEvidenceSummary()`, and the caller must also supply the actual `evidenceRefs`.

## 5. Overall residual risk evaluation

> `ISO 14971:2019 §8 Evaluation of overall residual risk`

Not automated — `releaseEvidenceSummary()` gives a release-time snapshot (`requirements_total`,
`requirements_verified`, `validation_passed`) useful as an input to this judgment, but the judgment
itself — whether overall residual risk is acceptable — remains the manufacturer's.

## 6. Risk management review

> `ISO 14971:2019 §9 Risk management review`

`mdux::governance::AuditEvent { category, timestamp, subject }` (issue #34) is the chronological
record this clause wants: `category` is one of Lifecycle, Verification or Change, and `timestamp`
is an ISO 8601 UTC instant in one spelling only, so two entries order by string comparison and the
trail cannot be silently reordered by changing timezone notation.

What it does not do is populate itself. Nothing in this repository appends to an `AuditEvent` trail
automatically, so a manufacturer that wants one either writes the entries as part of its own
process or reconstructs them from git history of the files that build its `ComplianceProgram`.
`ComplianceProgram::validate()` checks each event's shape; it cannot check that the trail is
complete, which is a process obligation rather than a data one.

## 7. Production and post-production activities

> `ISO 14971:2019 §10.2 Collection of information`

`ProblemReport { id, description, closed, affectsRisk }` (`mdux.governance`) is where field
information (via a manufacturer's own complaint/incident intake) would be recorded once triaged —
this project provides the record type, not the intake process, and not a populated instance for
MduX itself. `affectsRisk` is the field that matters here: §9.4 of IEC 62304 requires a problem
that could affect safety to be fed back into risk management, and `releaseEvidenceSummary()`
carries the flag on every still-open report so a release review can see which ones those are.

## Justification records

```jsonc
{
  "justification_id": "JUS-021",
  "standard": "ISO 14971:2019",
  "clause_ref": "ISO 14971:2019 §7.3 Implementation of risk control measures",
  "rationale": "Hazard.controlledBy requires at least one Requirement that must exist (DanglingHazardControl), and that Requirement in turn requires at least one VerificationCase (ComplianceProgram::validate()'s UnverifiedRequirement check). This mechanically guarantees a defined verification activity; releaseEvidenceSummary() separately reports whether its passed flag is true.",
  "evidence_refs": [
    "include/mdux/governance/Compliance.cppm",
    "src/governance/Compliance.cpp",
    "tests/governance/ComplianceTests.cpp"
  ]
}
```
