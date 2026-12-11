# ADR-082: Patient identity banner

## Status
Proposed

## Context
Epic #388 child E11 (#547, drafted as A2-DRAFT-E11) adds a persistent strip saying whose data a screen shows. The
hazard is acting on another patient's data: through a screen that shows data and no identity, through an identity that
is cut, altered, covered or hidden, or through one that nobody confirmed or that is no longer current. Questions
needing a decision: which identifiers the closed set holds, how a value is measured and refused, how a screen is
known to hold patient data, what a doubted identity draws, and what may share pixels with the banner.

The issue asks that the member set's clinical review be recorded here before any member is compiled. **No clinical
review has been held.** The set below is an engineering proposal and is the first thing a reviewer must accept or
change.

## Medical Device Considerations
- IEC 62366: the field set, the captions, the date format, the size, the two status words and the legibility of a
  fixed-pitch name need usability and clinical review. None has been made here.
- IEC 62304: binding refusals, package validation, compile and product checks and no-allocation are covered by
  `tests/medui/`; the committed `patient-panel` screen is verified by `mdux-verify-ui` in every committed theme and
  locale, left to right and right to left.
- Risk management: records in `software_development_file/records/patient-identification.json`.
- Cybersecurity and privacy: identity is host data, held by reference for a frame, never stored, logged or written to
  an artifact by this library. Committed values are obviously fictitious.
- No conformity to any standard is claimed and no standard's text is reproduced (ADR-006).

| Failure mode | Control |
|---|---|
| Patient data shown with no identity | `@patient_data` without a banner is `MDUX-X058`; `validate()` refuses such a package. |
| An identity cut to fit | A value longer than its cells refuses the binding and the frame. Nothing is truncated, trimmed or substituted. |
| A character shown as another or dropped | A value must be NFC and inside the recipe's charset, or it is refused. |
| A blank or padded identifier | Empty, or beginning or ending with a space, is refused. |
| An impossible date of birth | Refused. |
| Stale or invalid identity read as current | No value is drawn: the word "unavailable" and the ADR-031 mark. |
| An unconfirmed identity taken for confirmed | `confirmed` defaults to false and draws a word and the alert face. |
| Another node over or under the banner | `MDUX-X061`; `validate()` refuses the package. |
| Two banners disagreeing | One per screen, and one shape per product (`MDUX-X062`). |
| One name alone identifying a patient | `Name` and at least one other member (`MDUX-X059`). |

## Decision
1. **One component** (ADR-027 D3, local extension), `PatientBanner`: `fields`, `source`, `requirement`. `fields` is a
   subset of the closed set `patient_field`, drawn in this order whatever the authored one: `Name`, `DateOfBirth`,
   `Identifier`. `Name` and at least one other are required. **Proposed, not clinically reviewed.** Ward, bed, sex,
   photograph and allergy information are left out until a review asks for them.
2. **Sizes come from the recipe.** `[patientBanner]` gives `nameCharset` and `identifierCharset`, each a
   `[dynamicText]` entry, and `nameCells` and `identifierCells`, 1 to 64. There is no default. The compiler measures
   each value at its full capacity on the fixed-pitch grid of `mdux.medui.field` and refuses a node too small
   (`MEDUI-E050`). A name in a script the recipe's charset does not cover is refused on the device, never rendered
   with substitutes.
3. **The date of birth is `YYYY-MM-DD` in every locale** (ISO 8601 numeric order), so one patient's date does not
   read as another's when the locale changes. The host binds a civil date; the device formats those ten cells only.
4. **A screen says it shows patient data** with `@patient_data` before `Screen`. The compiled screen carries
   `showsPatientData`. The mark is the author's declaration: nothing infers patient data from a binding's name.
   **Open review question:** whether a device-settings, service or alarm-limit screen counts as patient data. Until
   it is answered, authors mark any screen showing values that belong to a patient.
5. **The host confirms or the banner says it did not.** A slot carries `confirmed`, false unless set. Confirmed draws
   the values on `Theme.Colors.Neutral` with no status word. Unconfirmed draws them on `Theme.Colors.Alert` with the
   keyed word `STR-PATIENT-UNCONFIRMED`.
6. **No identity, no value.** With no slot, or a data quality other than `Valid` (ADR-031, ADR-063), the banner draws
   its alert face, its captions and `STR-PATIENT-UNAVAILABLE`, and no value. As for ADR-081, a marked but readable
   old name is worse than none. The two status words may not draw the same text (`MDUX-X060`). With no text binding
   only the face is drawn.
7. **Placement.** Nothing may share pixels with a banner: it is outside every layer, popup, drawer and page, and
   `layerMayCover()` is false for it. The one exception is a container's own ground (`Panel`, `Card`) painted before
   it. A screen fade is allowed, since the banner and its data share one opacity. A screen holds one banner.
8. **On a product** (ADR-059), a modal layer may hold no banner; a frame's banner and a screen's banner cannot both
   exist; a frame or screen node or popup may not cover the other's banner; every banner has the same fields, cells and
   charsets.
9. **Right to left** (ADR-056): the slot mirrors and the field order follows the variant. Characters inside a value are
   not reordered; the admitted repertoire has no right-to-left script. A value ends against the reading edge, under its
   caption.

## Admission (ADR-026)
Contract, schema, cost, no-allocation, refusals, verification, locales, lifecycle record and tooling are covered as
the component inventory records; it takes no input. No dedicated pixel test pins it and a local extension has no
vector in the pinned corpus, so it stays `provisional`.

## Consequences
- **Residual hazard.** The device cannot tell that the identity belongs to the data beside it. Both are the host's.
- **Residual hazard.** An unmarked screen needs no banner (decision 4).
- **Residual hazard.** `render()` does not refuse a patient-data screen whose banner is unbound; the frame says
  "unavailable" and the data beside it still draws. A host that stops updating a confirmed identity leaves it looking
  current unless it states `Stale`, or the screen requires stated quality (ADR-063).
- **Legibility to review.** The fixed pitch (ADR-010 decision 4) is as wide as the font's widest admitted glyph, so a
  name reads widely spaced, and the committed banner needs a 1280 pixel surface for 24 name cells.
- The fields are a closed set: adding one changes the grammar, the schema and the shared contract.
- The kind, `patient_field`, `@patient_data` and `MDUX-X058` to `MDUX-X062` need a shared-contract change when pinned.

## Alternatives considered
- **Labels and text inputs composed by the author.** Nothing would require, order, measure or protect them.
- **Proportional text for the name.** Positioning a host string on the device is shaping (ADR-010).
- **Truncation with a mark.** Two patients can share the part that remains.
- **Keeping the last identity under the stale mark** (the ADR-031 default). Refused: it can read as current.
- **Refusing the whole frame when a patient screen has no identity.** The operator would lose the data and the
  statement that it is unidentified; a product that wants this can check the binding before rendering.

## References
- ADR-006, ADR-010, ADR-027, ADR-031, ADR-035, ADR-056, ADR-059, ADR-063, ADR-068.

## Scope limits

No ADR in this repository establishes certification, validation, production readiness, or
regulatory compliance. These records document engineering decisions and the reasoning behind them;
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
