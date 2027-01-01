# Dictionary-extension proposal (epic #388, child A2)

Drafted for [#395](https://github.com/ambroise-leclerc/MduX/issues/395) on 29 November 2026 against
MduX `develop` at `6cade91` and the MedUI contract pinned in
[`medui-conformance.toml`](../../../medui-conformance.toml): `0.3.0-rc.1`,
[`9a57f64`](https://github.com/Compliatory/MedUI/tree/9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb).
The decision this directory implements is [ADR-027](../../adr/ADR-027-dictionary-extension-and-local-extensions.md).

**Status: every record here is proposed upstream or settled there, and the pinned 0.4.0 defines three of them.**
MEDUI-DEC-010, 011 and 012 came from A2-DRAFT-V, A2-DRAFT-A6 and the F9 text-budget record, and A2-DRAFT-A4's subject
was decided by MEDUI-DEC-013. The other 44 are open MedUI issues since 25 December 2026
([Proposals](#proposals-25-december-2026)). **A proposal is not an acceptance**: none of the 44 is a MedUI decision, no
name in them that is not merged in `develop` is an existing API in either implementation, every entry they describe
stays a local extension until a pinned release defines it, and nothing here is a conformance claim.
A draft carries a local identifier (`A2-DRAFT-…`) and receives a `MEDUI-DEC-NNN` number, and its
diagnostics receive `MEDUI-E###` codes, only when the contract allocates them on filing
(ADR-027 D1). This proposal establishes no certification, conformity or production-readiness
claim.

## The records

| Record | Scope | Contract release |
|---|---|---|
| [A2-DRAFT-V](A2-DRAFT-V-dictionary-versioning.md) | Dictionary versioning, the `local_extensions` manifest key, reserved unknown names | R1 |
| [A2-DRAFT-A8](A2-DRAFT-A8-focus.md) | Focus order, initial focus and the non-pointer event members (a local extension until pinned) | R7 |
| [A2-DRAFT-A9](A2-DRAFT-A9-motion.md) | Motion: transitions, periodic animation and its diagnostics (a local extension until pinned) | R8 |
| [A2-DRAFT-B1 … B6](A2-DRAFT-B-controls.md) | Controls: choice, range, list selection, button families, text entry, date and time | R4, R6, R9 |
| [A2-DRAFT-C1 … C6](A2-DRAFT-C-display.md) | Display and data: text, icons, scalar indicators, charts, tables, machine-readable marks | R3, R4, R5, R6 |
| [A2-DRAFT-D1 … D5](A2-DRAFT-D-containers.md) | Containers and navigation: grouping, dialogs, menus, guided flows, notices | R7, R8 |
| [A2-DRAFT-F2](A2-DRAFT-F-typography.md) | Typography: the `typography` field and its roles (a local extension until pinned) | R2 |
| [A2-DRAFT-F5](A2-DRAFT-F5-direction.md) | Direction-aware layout and the never-mirror set (a local extension until pinned) | R12 |
| [A2-DRAFT-F11](A2-DRAFT-F11-entry.md) | Text entry across scripts: one form for entered text, and which scripts admit entry | R12 |
| [A2-DRAFT-G1](A2-DRAFT-G-accessibility.md) | Accessibility: the declared text contrast minimum and its diagnostic (a local extension until pinned) | R2 |
| [A2-DRAFT-E1 … E14](A2-DRAFT-E-clinical.md) | Clinical components and the cross-cutting E3 and E14 rules | R2, R5, R6, R8-R11 |
| [A2-DRAFT-H2](A2-DRAFT-H2-draw-budget.md) | Tooling: the refusal of a draw budget below a screen's worst case (a local extension until pinned) | not scheduled |

Each family record states, in this order: the grammar entries, the field domains it introduces, the
closed named values it introduces, its diagnostics, and the conformance cases a consumer claiming
the affected capability or profile must pass. Workstreams A, F, G and H are not drafted here: where
they change the contract (A4-A9, F5, F9-F11, G1-G4) the child that designs the change drafts its own
record, and the sequencing table below says which release carries it.

## Conventions every family record inherits

These are stated once so that a family record lists only what is particular to it. Each is itself
part of the proposal.

1. **Common fields.** Every component has `id` (Identifier), `width` and `height` (Size), all
   required, and `position` (Point), optional — exactly as every component at the pin does.
   `MEDUI-E054` applies to a positioned node without fixed dimensions.
2. **A control that writes device state requires `requirement`.** Every component that sets a value
   through `source` (any B or E control, as opposed to a navigation-only control) has `requirement`
   as a *required* field, so its absence is `MEDUI-E012`, not a new code. A navigation-only control
   may carry it optionally, as `Button` does.
3. **Bindings are names, never callables.** `source` and every `*_source` field is a String naming a
   host binding, exactly as for `Button` and `NumericDisplay`. What crosses it is normalised by the
   `MEDUI-PROFILE-BINDING` rules of the release that defines the component.
4. **Text is keyed.** Every displayed string is `t("KEY")` or a list of them, so `MEDUI-E017`,
   `MEDUI-E031`, `MEDUI-E032` and `MEDUI-E050` apply unchanged. A dynamic value is a
   build-measured pattern (`template`), never free text.
5. **Closed sets are pinned both ways.** Every named set a record introduces gets one positive case
   per member and one `unknown-<field>` rejection with `MEDUI-E034`, as MEDUI-DEC-006 requires; a
   value of the wrong kind is `MEDUI-E033`.
6. **Refuse, never degrade.** A bound value outside its documented domain, an index outside its
   closed list, a non-finite number or an ordering violation (low above high) is a rejection vector
   in `MEDUI-PROFILE-BINDING`, never a clamp. The one exception is display saturation of a finite
   continuous sample against a display range, under the conditions of
   [ADR-026](../../adr/ADR-026-component-admission-criteria.md) AC-05, and a record that relies on
   it says so.
7. **Every component is observable.** Each record names the `MEDUI-PROFILE-PRESENTATION` variants
   (face and label rectangles per state of the R2 vocabulary), the `MEDUI-PROFILE-INTERACTION`
   vectors for an actionable component, and the `MEDUI-PROFILE-BINDING` vectors for a bound one.
   The rendered profiles (`RENDERED`, `PIXELS`) need no per-component rule: they apply to every
   drawn node.

### Shared domains and diagnostics, introduced by the first release that needs them

| Domain | Form | First needed | Resolution |
|---|---|---|---|
| `Integer` | a signed decimal integer | R4 | literal |
| `Decimal` | a decimal literal with a fixed number of fraction digits, e.g. `12.5` | R4 | literal; the fraction digits are part of the value |
| `UnitRef` | `unit("ID")` | R4 | resolved against the implementation's baked unit table; unknown is `MEDUI-E035` |
| `IconRef`, `IconRefList` | `icon("ID")`, or a non-empty list of them | R4 | resolved against a baked symbol package (C2); unknown is `MEDUI-E035` |
| `Duration` | `N ms`, `N s`, `N min` or `N h`, with `N` a positive integer | R4 | literal |
| `NodeRef` | an Identifier naming another node of the same screen | R6 | resolved after the node set is known |
| `StringList` | a non-empty list of quoted strings | R5 | literal |
| `ScreenRef`, `ScreenRefList` | `screen("ID")`, or a non-empty list | R7 | resolved against the A7 navigation graph |
| `Date` | `YYYY-MM-DD`, a valid proleptic Gregorian date | R9 | literal |

| New diagnostic (by condition; code allocated on filing) | Capability | First needed |
|---|---|---|
| **range-inconsistent** — `min` not below `max`, a `step` that is not positive or does not divide the range, mismatched fraction digits, a soft limit outside its hard limit, a date range out of order | semantics | R4 |
| **list-length-mismatch** — a list whose length a sibling field or the component fixes (two `states` on a `Switch`, one colour per series) has another length | semantics | R4 |
| **duplicate-list-member** — the same key, identifier or region named twice in one list | semantics | R4 |
| **conditional-field-missing** — a field another field's value makes required is absent (`hold` under `HoldToConfirm`) | semantics | R4 |
| **declared-bound-exceeds-limit** — a count (`max_points`, `max_rows`, `channels`) above the limit the implementation declares | layout | R5 |
| **reference-kind-mismatch** — a `NodeRef` naming no node, or a node of a kind the field does not accept | semantics | R6 |

## Sequencing table

Every child of epic #388, the contract release it needs, and what that release must carry before the
child's first consumer lands. `R0` is the release already pinned. `R1`-`R12` are proposed minor
releases in order; their version numbers are the contract's to assign, so they are named here by
position, not by number. A child needing `R0` needs no contract change and is not blocked by A2.

| Child | Needs | What the release carries for it |
|---|---|---|
| A1 #390 | R0 | nothing: admission criteria are an MduX decision |
| A2 #395 | R1 | A2-DRAFT-V: dictionary versioning, `local_extensions`, reserved unknown names; **filed as MedUI#33, accepted as MEDUI-DEC-010 on `main`, not in the pinned release** |
| A3 #397 | R0 | nothing: draw primitives are below the dictionary; a component exposes them through A4 tokens |
| A4 #398 | R2 | theme token kinds (typography, spacing, radius, stroke width) and the closed theme set; [A2-DRAFT-A4](A2-DRAFT-A4-theme.md) |
| A5 #399 | R2 | the interaction-state and data-quality vocabularies, as PRESENTATION variants and BINDING members; drafted by A5 |
| A6 #400 | R3 | nested containers, a grid, an overlay layer, alignment and logical `start`/`end`; [A2-DRAFT-A6](A2-DRAFT-A6-layout.md), which keeps `MEDUI-E015` for a Row under a Row; retiring it is left to A2-DRAFT-V. **Filed as MedUI#32, accepted as MEDUI-DEC-011 on `main`, not in the pinned release** |
| A7 | R7 | several screens per product and the closed navigation graph, [A2-DRAFT-A7](A2-DRAFT-A7-navigation.md); modal layers and paging still to draft |
| A8 #530 | R7 | [A2-DRAFT-A8](A2-DRAFT-A8-focus.md): compiled focus order and non-pointer activation, implemented ahead of the pin with `MDUX-X026` to `MDUX-X031`; INTERACTION vectors still to write |
| A9 #531 | R8 | [A2-DRAFT-A9](A2-DRAFT-A9-motion.md): fixed-step animation, the closed easing set, reduced motion, implemented ahead of the pin with `MDUX-X020` and `MDUX-X021` |
| B1 | R4 | A2-DRAFT-B1 (reusing the `orientation` set C1 introduces in R3) |
| B2 | R4 | A2-DRAFT-B2 |
| B3 | R6 | A2-DRAFT-B3 (needs R3's overlay layer for `Dropdown`) |
| B4 | R4 | A2-DRAFT-B4 (with C2, which `IconButton` needs) |
| B5 | R9 | A2-DRAFT-B5, after F10's templates and F11's decision on which scripts admit entry |
| B6 | R9 | A2-DRAFT-B6, with F10's extended clock and date formats |
| C1 | R3 | A2-DRAFT-C1, with F9's line-count budgets |
| C2 | R4 | A2-DRAFT-C2 |
| C3 | R5 | A2-DRAFT-C3 |
| C4 | R6 | A2-DRAFT-C4 |
| C5 | R6 | A2-DRAFT-C5 |
| C6 | R6 | A2-DRAFT-C6 (static payloads only; an on-device encoder is a separate decision) |
| D1 | R7 | A2-DRAFT-D1 |
| D2 | R8 | A2-DRAFT-D2 |
| D3 | R7 | A2-DRAFT-D3 |
| D4 | R8 | A2-DRAFT-D4 |
| D5 | R8 | A2-DRAFT-D5 |
| E1 | R11 | A2-DRAFT-E1, after R7's layers and R8's animation; IEC 60601-1-8 is a design input through `docs/iec60601-1-8/` (#389) |
| E2 | R5 | A2-DRAFT-E2 |
| E3 | R2 | A2-DRAFT-E3: the data-quality presentation rule, carried with A5's vocabulary |
| E4 | R10 | A2-DRAFT-E4 |
| E5 | R9 | A2-DRAFT-E5, with F10's unit-bearing templates |
| E6 | R9 | A2-DRAFT-E6 |
| E7 | R10 | A2-DRAFT-E7 |
| E8 | R6 | A2-DRAFT-E8, with C4 |
| E9 | R5 | A2-DRAFT-E9 |
| E10 | R5 | A2-DRAFT-E10 (needs C2 from R4) |
| E11 | R5 | A2-DRAFT-E11 |
| E12 | R8 | A2-DRAFT-E12, after R7's layers |
| E13 | R10 | A2-DRAFT-E13 |
| E14 | R10 | A2-DRAFT-E14 |
| F1 #396 | R0 | nothing: shaping stays in the baker; what a locale approval requires is an MduX record |
| F2 #401, #451, F3, F4, F6, F7, F8 | R0 | nothing: baker, font and fallback work below the dictionary |
| F2 #452 | R2 | [A2-DRAFT-F2](A2-DRAFT-F-typography.md): the `typography` field and its roles, implemented ahead of the pin with `MDUX-X008` |
| F5 #499 | R12 | [A2-DRAFT-F5](A2-DRAFT-F5-direction.md): a second compiled arrangement and the closed never-mirror set ([ADR-056](../../adr/ADR-056-right-to-left-layout-variant.md)) |
| F9 #402 | R3 | height and line-count text budgets, the explicit `overflow` policy; drafted by F9. **Filed as MedUI#35, accepted as MEDUI-DEC-012 on `main`, not in the pinned release** |
| F10 #496 | R9 | [A2-DRAFT-F10](A2-DRAFT-F-typography.md): locale number formats, the extended clock and date format sets, unit-bearing templates and `Message`, implemented ahead of the pin with `MDUX-X017` |
| F11 #497 | R12 | [A2-DRAFT-F11](A2-DRAFT-F11-entry.md): NFC at the input boundary and the per-tier entry decision ([ADR-053](../../adr/ADR-053-governed-text-entry-across-scripts.md)) |
| F13 #558 | R9 | [A2-DRAFT-F13](A2-DRAFT-F-typography.md): the translation lints `MDUX-X035` and `MDUX-X036`, implemented ahead of the pin; no grammar |
| F12, F14 | R0 | nothing: runtime locale selection and locale verification are implementation work |
| G1 #445 | R2 | [A2-DRAFT-G1](A2-DRAFT-G-accessibility.md): the declared contrast minimum and its diagnostic, implemented ahead of the pin as `MDUX-X001` |
| G2-G4 | R2 | contrast, colour-redundancy, touch-target and legibility diagnostics, reading R2's tokens; drafted by G |
| H1, H3, H4 | R0 | nothing |
| H2 | R0, then each | claiming the `BINDING`, `INTERACTION`, `PRESENTATION` and `PIXELS` vectors R0 already carries for the present eleven components (ADR-027 D5), then each later release's vectors for its family |
| H5 #389 | R0 | nothing: the corpus is MduX documentation, delivered |

The releases, by content:

| Release | Content | Children |
|---|---|---|
| R1 | Dictionary versioning | A2 |
| R2 | Appearance foundations: tokens, themes, states, data quality, accessibility diagnostics | A4, A5, E3, G1-G4 |
| R3 | Layout and multi-line text | A6, F9, C1 |
| R4 | Controls I and iconography | B1, B2, B4, C2 |
| R5 | Display I and clinical readouts | C3, E2, E9, E10, E11 |
| R6 | Selection and data | B3, C4, C5, C6, E8 |
| R7 | Navigation and focus | A7, A8, D1, D3 |
| R8 | Modal layers, flows and animation | A9, D2, D4, D5, E12 |
| R9 | Locale-aware values and entry | F10, B5, B6, E5, E6 |
| R10 | Clinical actions, regions and roles | E4, E7, E13, E14 |
| R11 | Alarm presentation | E1 |
| R12 | Direction and script entry | F5, F11 |

The order follows the epic's own delivery order, with two departures recorded here because each is a
dependency the epic text implies: F10's contract half is pulled forward to R9 because B5, B6 and E5
cannot be specified without locale-aware templates and units, and C2 is pulled forward to R4 because
`IconButton` draws an icon. A release may carry less than its row if a family is not ready; it may
not carry a family before the release its dependencies are in.

## Upstream state (6 December 2026)

Reviewed for [#423](https://github.com/ambroise-leclerc/MduX/issues/423) against MedUI `main`
(`0872dfa`) and the merged A6, F9 and A2 behaviour in MduX `develop`. The placeholder upstream issues
were written from this repository's behaviour; on 5 December 2026 each was accepted by the MedUI
maintainer as a decision record and merged to `main`, in the **0.4.0 candidate**. The release the
manifest pins, `0.3.0` at `401bdcb`, does not contain any of them, so **no local extension below is
described as defined by a pinned release**; the re-pin that carries them removes the labels
(MEDUI-DEC-010). That re-pin has happened since: #434 moved the manifest to 0.4.0, which contains all four records, and
the section is kept as it was written.

| Draft here | Upstream issue | Accepted record (MedUI `main`) | In the pinned `0.3.0`? |
|---|---|---|---|
| [A2-DRAFT-A6](A2-DRAFT-A6-layout.md) (`Column`, `Grid`, `Overlay`) | [MedUI#32](https://github.com/Compliatory/MedUI/issues/32) | MEDUI-DEC-011, PR #43 | no |
| [A2-DRAFT-V](A2-DRAFT-V-dictionary-versioning.md) | [MedUI#33](https://github.com/Compliatory/MedUI/issues/33) | MEDUI-DEC-010, PR #42 | no |
| F9 text budget and break rule (no draft file; the record is ADR-028 and `docs/medui/`) | [MedUI#35](https://github.com/Compliatory/MedUI/issues/35) | MEDUI-DEC-012, PR #50 | no |
| compiled observables for accepted screens (the case format A6 and F9 vectors need) | [MedUI#34](https://github.com/Compliatory/MedUI/issues/34) | MEDUI-DEC-009, PR #41 | no |

Nothing in this change opens a MedUI pull request: the three decision records already exist, so the
review of item 1 became a comparison of MduX with what was accepted. What differs, read from the
records and checked against MduX's tree:

- **MEDUI-DEC-011 (containers).** Adds `MEDUI-E072` (a later node covers a node with a golden
  reference or a `CriticalButton`) and `MEDUI-E073` (`ColorHash` on an annotated container). Both
  are implemented since #436, together with the refusals at the container's component name and the
  `<id>-background` id collision. It also fixes the depth limit at 4 as a contract constant, keeps
  `MEDUI-E010` for depth and `MEDUI-E051` for overlap, refines paint order for an `Overlay` (later
  child painted and hit first), and says `Grid` has no `valign`. The draft's field names, closed sets,
  arithmetic and refusals match the accepted text; the two new codes and the cover rule were the gap #436 closed.
- **MEDUI-DEC-012 (multi-line text).** States the break rule with edge cases the draft and the issue
  leave out: a break follows spaces only after another scalar, `-` breaks only between two word
  scalars, trailing spaces are dropped and not measured, a text of spaces is one empty line, U+00A0
  and U+00AD are ordinary, and a word wider than the line is a bake failure with no `MEDUI-E` code.
  It adds `lineMetrics`, `textMeasurements` and `conformance/text/` vectors a consumer claiming
  `layout` runs. Whether MduX's baker agrees on each edge case is what
  [#424](https://github.com/ambroise-leclerc/MduX/issues/424)'s `line-breaking.json` is for; it has
  not been established here.
- **MEDUI-DEC-010 (versioning).** The `local_extensions` manifest key replaces the `# local-extension:`
  comment; its `proposal` must be an issue or pull-request URL or a `MEDUI-DEC-NNN` record. MduX
  keeps the comment until the re-pin, so the draft id stays the label in the three places
  (`medui-conformance.toml`, `docs/parity/requirements.md`, `docs/medui/component-inventory.json`)
  and the upstream issue is recorded beside it in each. Done since: #648 moved the labels to the key.

## Proposals (25 December 2026)

Recorded for [#648](https://github.com/Compliatory/MduX/issues/648). Each draft below is one MedUI issue, which states
what MduX accepts at `cf337e6`; the drafts are older than the code, so where the two differ the issue prevails.

- **They are issues, not decision records.** Step 1 of [How a draft is filed](#how-a-draft-is-filed), the pull request
  with its cases, is still to do for each.
- **The clinical records (E1 to E14) were proposed before the clinical review their draft asks for.** Each issue says so
  and requires that review before acceptance.
- **Typography roles differ from the accepted contract.** MEDUI-DEC-013 fixes `Body`, `Numeric` and `NumericLarge`; MduX
  has `Body`, `Caption`, `Heading` and `Value`. [MedUI#96](https://github.com/Compliatory/MedUI/issues/96) asks which set
  stays; see [ADR-040](../../adr/ADR-040-typography-roles-and-multi-page-atlases.md), "Role names and the contract".

"Entries" counts the local extensions that name the draft. `check_component_inventory.py` refuses a register row
without a link to a MedUI issue, two issues for one draft, and a manifest or an inventory that names another issue.

| Draft | Subject | Entries | Proposal |
|---|---|---|---|
| [A2-DRAFT-C1](A2-DRAFT-C-display.md) | static text blocks and dividers — Paragraph, Divider | 3 | [MedUI#62](https://github.com/Compliatory/MedUI/issues/62) |
| [A2-DRAFT-C2](A2-DRAFT-C-display.md) | icons from a baked symbol set — Icon | 2 | [MedUI#63](https://github.com/Compliatory/MedUI/issues/63) |
| [A2-DRAFT-B1](A2-DRAFT-B-controls.md) | binary and exclusive choice controls — Checkbox, Switch, RadioGroup, SegmentedControl, ToggleButton | 7 | [MedUI#64](https://github.com/Compliatory/MedUI/issues/64) |
| [A2-DRAFT-B2](A2-DRAFT-B-controls.md) | range controls with an inseparable unit — Slider, Stepper, RangeSlider | 4 | [MedUI#65](https://github.com/Compliatory/MedUI/issues/65) |
| [A2-DRAFT-B4](A2-DRAFT-B-controls.md) | icon buttons, button matrices and hold-to-repeat — IconButton, ButtonGroup | 6 | [MedUI#66](https://github.com/Compliatory/MedUI/issues/66) |
| [A2-DRAFT-B3](A2-DRAFT-B-controls.md) | selection from a closed list — Dropdown, WheelPicker, OptionList | 5 | [MedUI#67](https://github.com/Compliatory/MedUI/issues/67) |
| [A2-DRAFT-F10](A2-DRAFT-F-typography.md) | locale-aware values and messages with typed slots — Message | 6 | [MedUI#68](https://github.com/Compliatory/MedUI/issues/68) |
| [A2-DRAFT-B5](A2-DRAFT-B-controls.md) | text entry areas and on-screen keyboards — TextArea, Keyboard, NumericKeypad | 6 | [MedUI#69](https://github.com/Compliatory/MedUI/issues/69) |
| [A2-DRAFT-B6](A2-DRAFT-B-controls.md) | date and time entry — DatePicker, TimePicker, Calendar | 3 | [MedUI#70](https://github.com/Compliatory/MedUI/issues/70) |
| [A2-DRAFT-C3](A2-DRAFT-C-display.md) | scalar indicators and scales — ProgressBar, Bar, ArcGauge, Scale, ActivityIndicator | 7 | [MedUI#71](https://github.com/Compliatory/MedUI/issues/71) |
| [A2-DRAFT-C4](A2-DRAFT-C-display.md) | charts with axes measured at build time — LineChart, BarChart, ScatterChart | 3 | [MedUI#72](https://github.com/Compliatory/MedUI/issues/72) |
| [A2-DRAFT-C5](A2-DRAFT-C-display.md) | paged tables and lists — Table, List | 2 | [MedUI#73](https://github.com/Compliatory/MedUI/issues/73) |
| [A2-DRAFT-C6](A2-DRAFT-C-display.md) | machine-readable marks — QrCode, Barcode | 3 | [MedUI#74](https://github.com/Compliatory/MedUI/issues/74) |
| [A2-DRAFT-D1](A2-DRAFT-D-containers.md) | grouping, tabs and pages — Card, Tabs, Pager | 6 | [MedUI#75](https://github.com/Compliatory/MedUI/issues/75) |
| [A2-DRAFT-D2](A2-DRAFT-D-containers.md) | modal dialogs — Dialog, MessageBox | 4 | [MedUI#76](https://github.com/Compliatory/MedUI/issues/76) |
| [A2-DRAFT-D3](A2-DRAFT-D-containers.md) | menus and drawers — Menu, Drawer | 4 | [MedUI#77](https://github.com/Compliatory/MedUI/issues/77) |
| [A2-DRAFT-D4](A2-DRAFT-D-containers.md) | guided flows and checklists — Wizard, Checklist | 2 | [MedUI#78](https://github.com/Compliatory/MedUI/issues/78) |
| [A2-DRAFT-D5](A2-DRAFT-D-containers.md) | transient notices — Toast | 3 | [MedUI#79](https://github.com/Compliatory/MedUI/issues/79) |
| [A2-DRAFT-E2](A2-DRAFT-E-clinical.md) | parameter tile — ParameterTile | 1 | [MedUI#80](https://github.com/Compliatory/MedUI/issues/80) |
| [A2-DRAFT-E1](A2-DRAFT-E-clinical.md) | alarm presentation — AlarmBanner, AlarmList | 5 | [MedUI#81](https://github.com/Compliatory/MedUI/issues/81) |
| [A2-DRAFT-E4](A2-DRAFT-E-clinical.md) | confirmed actions — ConfirmAction | 3 | [MedUI#82](https://github.com/Compliatory/MedUI/issues/82) |
| [A2-DRAFT-E5](A2-DRAFT-E-clinical.md) | bounded quantity entry with read-back — QuantityInput | 5 | [MedUI#83](https://github.com/Compliatory/MedUI/issues/83) |
| [A2-DRAFT-E6](A2-DRAFT-E-clinical.md) | paired alarm limit editor — LimitEditor | 3 | [MedUI#84](https://github.com/Compliatory/MedUI/issues/84) |
| [A2-DRAFT-E7](A2-DRAFT-E-clinical.md) | swept clinical waveforms — SweepWaveform | 3 | [MedUI#85](https://github.com/Compliatory/MedUI/issues/85) |
| [A2-DRAFT-E8](A2-DRAFT-E-clinical.md) | long-term trends — TrendChart | 2 | [MedUI#86](https://github.com/Compliatory/MedUI/issues/86) |
| [A2-DRAFT-E9](A2-DRAFT-E-clinical.md) | timers, countdowns and stopwatches — Timer, Countdown, Stopwatch | 3 | [MedUI#87](https://github.com/Compliatory/MedUI/issues/87) |
| [A2-DRAFT-E10](A2-DRAFT-E-clinical.md) | device status — DeviceStatus | 2 | [MedUI#88](https://github.com/Compliatory/MedUI/issues/88) |
| [A2-DRAFT-E11](A2-DRAFT-E-clinical.md) | patient identity banner — PatientBanner | 6 | [MedUI#89](https://github.com/Compliatory/MedUI/issues/89) |
| [A2-DRAFT-E12](A2-DRAFT-E-clinical.md) | screen lock and cleaning mode — ScreenLock | 5 | [MedUI#90](https://github.com/Compliatory/MedUI/issues/90) |
| [A2-DRAFT-E13](A2-DRAFT-E-clinical.md) | region selection on a picture — RegionSelector | 5 | [MedUI#91](https://github.com/Compliatory/MedUI/issues/91) |
| [A2-DRAFT-A7](A2-DRAFT-A7-navigation.md) | several screens, layers and a closed navigation graph | 8 | [MedUI#92](https://github.com/Compliatory/MedUI/issues/92) |
| [A2-DRAFT-E3](A2-DRAFT-E-clinical.md) | interaction states and stated data quality | none | [MedUI#93](https://github.com/Compliatory/MedUI/issues/93) |
| [A2-DRAFT-A9](A2-DRAFT-A9-motion.md) | fixed-step motion and reduced motion | 3 | [MedUI#94](https://github.com/Compliatory/MedUI/issues/94) |
| [A2-DRAFT-A8](A2-DRAFT-A8-focus.md) | authored focus order, directional keys and rotary input | 6 | [MedUI#95](https://github.com/Compliatory/MedUI/issues/95) |
| [A2-DRAFT-F2](A2-DRAFT-F-typography.md) | a `typography` field for text | 4 | [MedUI#96](https://github.com/Compliatory/MedUI/issues/96) |
| [A2-DRAFT-F5](A2-DRAFT-F5-direction.md) | right-to-left arrangement of a screen | none | [MedUI#97](https://github.com/Compliatory/MedUI/issues/97) |
| [A2-DRAFT-F11](A2-DRAFT-F11-entry.md) | normal form of entered text and scripts that admit entry | none | [MedUI#98](https://github.com/Compliatory/MedUI/issues/98) |
| [A2-DRAFT-F13](A2-DRAFT-F-typography.md) | translation lints | 2 | [MedUI#99](https://github.com/Compliatory/MedUI/issues/99) |
| [A2-DRAFT-G1](A2-DRAFT-G-accessibility.md) | text contrast checked when a screen is compiled | 1 | [MedUI#100](https://github.com/Compliatory/MedUI/issues/100) |
| [A2-DRAFT-G2](A2-DRAFT-G-accessibility.md) | colour is never the only carrier of a state | 1 | [MedUI#101](https://github.com/Compliatory/MedUI/issues/101) |
| [A2-DRAFT-G3](A2-DRAFT-G-accessibility.md) | minimum size and spacing of touch targets | 1 | [MedUI#102](https://github.com/Compliatory/MedUI/issues/102) |
| [A2-DRAFT-G4](A2-DRAFT-G-accessibility.md) | minimum text size at a declared viewing distance | 1 | [MedUI#103](https://github.com/Compliatory/MedUI/issues/103) |
| [A2-DRAFT-H2](A2-DRAFT-H2-draw-budget.md) | a draw budget that covers the worst case | 1 | [MedUI#104](https://github.com/Compliatory/MedUI/issues/104) |
| [A2-DRAFT-E14](A2-DRAFT-E-clinical.md) | controls reserved to roles | 5 | [MedUI#105](https://github.com/Compliatory/MedUI/issues/105) |

## How a draft is filed

1. The child next in the table refreshes its draft against the code and the contract as they then
   stand, and files it upstream as a decision-record pull request with its cases. An issue that proposes it may come
   first, as it did for the 44 above; it does not replace this step.
2. The contract allocates the `MEDUI-DEC` number and the `MEDUI-E` codes; the draft here is updated to
   name them and link the upstream record, and is then frozen.
3. MduX and TrustSC each pass the candidate commit for every capability and profile they claim
   (`governance/versioning.md` at the pin), and MduX re-pins.
4. The child's components enter the dictionary as pinned entries. A child that cannot wait labels
   its entries local extensions under [ADR-027](../../adr/ADR-027-dictionary-extension-and-local-extensions.md) D3
   and promotes them at the re-pin.
