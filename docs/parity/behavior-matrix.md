# Pinned sibling behavior matrix

**Latest: [re-assessment of 6 December 2026](#re-assessment-of-6-december-2026-421).**
The `#314d` assessment and the [#335 adoption section](#335-paired-adoption-results) below are
preserved at their original immutable inputs and are **superseded where the new section says so**;
their tables still describe the SHAs they name and no others.

Assessed **7 September 2026** for [#312](https://github.com/ambroise-leclerc/MduX/issues/312);
**re-assessed 8 September 2026 for `#314d`** against MduX
[`183a6da`](https://github.com/ambroise-leclerc/MduX/commit/183a6da3190e673c41edbe9050586d4dc0fa4fa4)
(after #314 Stages A–C-emitter merged) and TrustSC
[`4f114dd`](https://github.com/ambroise-leclerc/TrustSC/commit/4f114dd30c64f61d11edb5941e95f422e189f305)
(unchanged since the first assessment). This is an implementation comparison and a proposed
compatibility boundary, not a declaration that the siblings conform to the same rendered or
interactive contract. Prospective requirements, review gates and migration rules are in
[ADR-015](../adr/ADR-015-versioned-sibling-observations.md),
[ADR-016](../adr/ADR-016-locally-versioned-observation-profiles.md),
[ADR-017](../adr/ADR-017-sibling-conformance-gate-status.md) and the
[design records](requirements.md). No runtime behavior changes here; the MduX conformance pin
moved to MedUI `v0.3.0-rc.1` in #314 Stage A. The
[#314 per-capability conformance results](../roadmap.md#314-per-capability-conformance-results)
table in the roadmap is the authoritative per-consumer statement; this matrix is the behavioral
narrative behind it.

## Re-assessment of 6 December 2026 (#421)

Assessed for [#421](https://github.com/ambroise-leclerc/MduX/issues/421) against MduX
[`ddd77e2`](https://github.com/ambroise-leclerc/MduX/commit/ddd77e2e9eaf7bf10afcade00b5a16f403b26ea9)
(`develop`, after #399) and TrustSC
[`0eeff61`](https://github.com/Compliatory/TrustSC/commit/0eeff61945b089d777af2826df2de678c2ea0e6a)
(`main`). The issue text names TrustSC `66eff75`; that head had already moved on by the time of this
assessment, so `0eeff61` is the one recorded and every statement below was read from it. Both
manifests now pin MedUI `0.3.0`, commit `401bdcb69fab413f2926e2965c54d231cff2df3f` - no longer the
`v0.3.0-rc.1` revision the sections below compare. Every statement here is per-consumer; a matching
pin is not a shared result (item 5 of the issue).

| Input | MduX | TrustSC |
|---|---|---|
| Implementation SHA | `ddd77e2e9eaf7bf10afcade00b5a16f403b26ea9` | `0eeff61945b089d777af2826df2de678c2ea0e6a` |
| MedUI SHA | `401bdcb69fab413f2926e2965c54d231cff2df3f` (`0.3.0`) | `401bdcb69fab413f2926e2965c54d231cff2df3f` (`0.3.0`) |
| Claimed phases | syntax, semantics, layout, safety | syntax, semantics, layout, safety |
| Diagnostic positions | full | full |
| Claimed observation profiles | `MEDUI-PROFILE-RENDERED`, `MEDUI-PROFILE-EVIDENCE` | `MEDUI-PROFILE-RENDERED`, `MEDUI-PROFILE-EVIDENCE` |
| Local dictionary extensions | `Column`, `Grid`, `Overlay` (draft `A2-DRAFT-A6`) | `Column`, `Grid`, `Overlay` ([MedUI#32](https://github.com/Compliatory/MedUI/issues/32)), plus diagnostics `TRUSTSC-X001` to `X008` |

### What changed on the TrustSC side since `b21c423`

The rows of the [September tables](#compiler-and-artifact-observations) that say TrustSC claims
syntax only, reports line-only positions, has no RENDERED or EVIDENCE adapter, or has no committed
screen package no longer describe TrustSC. Read from its manifest, ADR list and history at `0eeff61`:

- **Phases and positions.** Its manifest claims all four phases at `positions = "full"`; the nested-Row
  fixture now gives `MEDUI-E015` at line 6, column 9, the position MduX reports. (Re-run below.)
- **Shared diagnostic envelope** ([TrustSC#57](https://github.com/Compliatory/TrustSC/issues/57),
  closed 3 December): Studio findings use the shared diagnostic schema.
- **Observation profiles.** Both profiles are claimed, run by `shared_rendered_profile.rs` and
  `shared_evidence_profile.rs`. Its own ADR-026 gives each local check a versioned identity
  (`trustsc.local/ink-in-bounds` v2, `glyph-area-coverage` v3). TrustSC's own comparison records that
  none of its checks on the equivalent screen maps to a shared rule, so it derives no shared
  envelope - see item 4 below.
- **Themes and tokens.** ADR-023 (themes and token families) is accepted there; MduX's counterpart is
  [ADR-030](../adr/ADR-030-theme-tokens-and-baked-themes.md).
- **Text.** A text contrast check (4.5:1 on rendered text, a provisional value of that project, with
  the label colour paired to the button face), an allocation-free `FrameInputs` write path
  ([#148](https://github.com/Compliatory/TrustSC/issues/148)) and a no-allocator text path (its ADR-024).
- **Input, draw, layout, artifacts.** Bounded input and traced critical action (its ADR-027,
  [TrustSC#80](https://github.com/Compliatory/TrustSC/issues/80) closed), a governed draw list with
  deterministic tessellation (ADR-028), nested containers (ADR-029), committed compiled-screen
  packages and a `verification.json` per screen (TrustSC#87 closed), and multi-line text with
  build-time line breaking.

### What changed on the MduX side since `a722784`

- **Draw primitives** ([ADR-029](../adr/ADR-029-draw-primitives-by-tessellation.md)): rounded
  rectangles, borders, lines, arcs and rings tessellated by deterministic arithmetic.
- **Container layout** (#400): `Column`, `Grid` and `Overlay` as three labelled local extensions
  (below), with logical edges and a depth limit.
- **Multi-line text** (#402): build-time line breaking and a line-count budget in the text baker.
- **Two more locales**, `vi-VN` and `ru-RU`, and the script-support decision
  ([ADR-028](../adr/ADR-028-script-support-shaping-in-the-baker.md)).
- **Themes and states** (#398, #399): baked themes, token families beyond colour, interaction and
  data-quality states.
- **A sixth regulatory corpus**: IEC 60601-1-8, `docs/iec60601-1-8/` (design input for epic #388).
- **Keyboard operation of buttons** (#429).

### Epic status on the TrustSC side

All five epics the issue lists closed on 3-4 December 2026:
[TrustSC#65](https://github.com/Compliatory/TrustSC/issues/65) (claimed phases),
[#72](https://github.com/Compliatory/TrustSC/issues/72) (observation profiles),
[#80](https://github.com/Compliatory/TrustSC/issues/80) (interaction),
[#87](https://github.com/Compliatory/TrustSC/issues/87) (artifacts) and
[#102](https://github.com/Compliatory/TrustSC/issues/102) (containers); so did the parent
[#64](https://github.com/Compliatory/TrustSC/issues/64). The paired table in the roadmap carries the
re-run for each row; this document is its narrative.

### Executed in this re-assessment

A paired selection, run on 6 December 2026 with `MEDUI_CONFORMANCE_DIR` pointing at a checkout of
MedUI `401bdcb`:

```sh
# MduX, GCC Release build
MEDUI_CONFORMANCE_DIR=/path/to/MedUI-401bdcb CI=1 \
  ctest --test-dir build-gcc -R '^(verify_spec|medui_tools_spec|medui_spec|conformance_spec)::' --no-tests=error
# TrustSC at 0eeff61, Rust/Cargo 1.96.0
MEDUI_CONFORMANCE_DIR=/path/to/MedUI-401bdcb CI=1 \
  cargo test --locked -p trustsc-ui-dsl-authoring --test shared_conformance
cargo test --locked -p trustsc-ui-verify
```

Results: MduX **400 tests passed, 0 failed**; TrustSC `shared_conformance` **18 passed**, and
`trustsc-ui-verify` **111 library tests plus its integration tests passed**. Not run: TrustSC's full
workspace build and lavapipe verification, and anything on a GPU. The two selections are not the same
corpus size on purpose - the harness counts differ by what each project asserts.

The [observation probe](trustsc-observation-probe.rs) needed two edits to build against `0eeff61`
(`CompiledScreenPackage` gained `approved_text_packages`, `approved_font_packages` and
`approved_image_packages`) and its first assertion changed because TrustSC now reports a column. It
was re-run against that head:

```text
nested-row: MEDUI-E015 line=6 column=9
empty golden: GoldenBounds=pass ColorHash=no_baseline
```

### The cross-implementation comparison (item 4)

Not executed by this change, and the precondition the issue names is only half met: both manifests
claim RENDERED and EVIDENCE, but TrustSC's own record of its attempt
([`docs/parity/evidence-comparison.md`](https://github.com/Compliatory/TrustSC/blob/0eeff61945b089d777af2826df2de678c2ea0e6a/docs/parity/evidence-comparison.md),
2026-12-04) states that **only one of the two envelopes exists**: MduX derives a shared envelope for
`endoscope-monitor` and none of TrustSC's checks on the equivalent screen maps to a shared rule, so it
derives none. It also records a common reference screen
([`docs/parity/reference-screen`](https://github.com/Compliatory/TrustSC/tree/0eeff61945b089d777af2826df2de678c2ea0e6a/docs/parity/reference-screen))
that both projects compile and that "still yields no comparable row". Until TrustSC can derive a
`MEDUI-PROFILE-RENDERED` envelope for that screen, the identity fields (`profile`, `check`,
obligation) cannot be compared with MduX's, and what cannot agree by construction - `backend` (a
Vulkan device name) and `producer` (a build commit) - is not a finding. PAR-REQ-002/003's
cross-implementation half stays open, and
[#422](https://github.com/ambroise-leclerc/MduX/issues/422) decides what MduX's own side of that
comparison will carry.

### The comparison surface for a port

[`tests/vectors/`](../../tests/vectors/README.md) holds three implementation-neutral files - tessellated
draw vertices, container-layout rectangles and line-breaking lines - that MduX's own suites read and
a sibling port can consume instead of copying numbers out of C++ test bodies. They pin MduX per
consumer, not a shared result. The container-layout and line-breaking files are candidates to move
into the MedUI corpus once [MedUI#32](https://github.com/Compliatory/MedUI/issues/32),
[MedUI#35](https://github.com/Compliatory/MedUI/issues/35) and
[MedUI#34](https://github.com/Compliatory/MedUI/issues/34) are in a pinned release.

### Intentional differences added

- **Scenario format.** MduX scenarios are the `.scenario` DSL; TrustSC's are TOML. Both are
  implementation-local and neither is a shared contract.
- **`Column`, `Grid`, `Overlay`.** Both implement them as local extensions; neither is defined by the
  pinned release. They are not equivalent merely because the names match: whether the same source
  produces the same rectangles is the question
  [#424](https://github.com/ambroise-leclerc/MduX/issues/424)'s reference vectors exist to answer.

## Immutable comparison inputs

| Input | MduX | TrustSC |
|---|---|---|
| Implementation SHA | `183a6da3190e673c41edbe9050586d4dc0fa4fa4` | `4f114dd30c64f61d11edb5941e95f422e189f305` |
| MedUI SHA | `9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb` (`v0.3.0-rc.1`) | `c8cc45ecec2f2dfd84940b9efc17c613e691cc0d` |
| Manifest version label | `0.3.0-rc.1` | `0.1.0-candidate` |
| Claimed phases | syntax, semantics, layout, safety | syntax |
| Claimed observation profiles | `MEDUI-PROFILE-RENDERED`, `MEDUI-PROFILE-EVIDENCE` | none |
| Diagnostic positions | full | line-only |

Sources: [MduX manifest][m-manifest], [TrustSC manifest][t-manifest]. The exact SHA is authoritative;
the label alone does not identify a contract. The two consumers pin **different** contract
revisions, so a matching row is a per-consumer statement, not a shared result. TrustSC's unclaimed
phases and profiles still have local implementations; this assessment does not turn them into
conformance claims. The TrustSC re-pin is [#335](https://github.com/ambroise-leclerc/MduX/issues/335).

## Compiler and artifact observations

| Surface | MduX at its pin | TrustSC at its pin | Compatibility consequence |
|---|---|---|---|
| Parse/phase boundary | Lexer/parser, semantic resolution, bounded layout and safety selection; host checker exposes the four phases. | Line-oriented parser and local compiler; shared checker claims syntax only. | Compare the requested phase and declared precision, not just process exit status. |
| Diagnostics | Stable codes and 1-based UTF-8 byte columns; nested Row gives E015 at 6:9. Re-confirmed at `183a6da` — the fixture blob is unchanged (`3ee73d7e`). | Same nested-Row fixture gives E015 at line 6, absent column (wire position precision is line-only). Re-confirmed at `4f114dd` by the observation probe: `MEDUI-E015 line=6 column=absent`. | Absent precision is not column 1 or a full-position pass. Messages and fix prose are not identity. |
| Closed values | Newer pin includes MEDUI-DEC-006, clock/action domain/member cases E033/E034. | Older shared pin predates that decision, even where local enums agree. | A matching enum is not proof of matching rejection/precedence behavior. |
| Missing fields and references | Local checks exceed the small shared corpus. | Some reference failures remain unregistered; optional safety promotion is disputed. | Resolve [MedUI #2](https://github.com/Compliatory/MedUI/issues/2), [#3](https://github.com/Compliatory/MedUI/issues/3) and [#8](https://github.com/Compliatory/MedUI/issues/8); do not invent a common error code. |
| Layout | Bounded integer rectangles and flat paint-order nodes; positioned layout restrictions. | Corresponding fixed/row layout and flattened nodes. | Compare ordered node IDs/kinds/rectangles and failure cases, not generated C++ versus Rust. Layout issue #2 remains open. |
| Safety/goldens | Compiler rederives obligations; committed golden sidecar; verifier checks complete applicable obligations. | Golden references embedded in compiled package; shared safety phase unclaimed. | Compare selection/deduplication independently of rendered check meaning; annotation/required-field precedence needs #8. |
| Artifact envelope | Screen ID/version, surface extent, text/locale/digest and image approvals, nodes and draw budget; separate golden sidecar. | Screen ID, layout kind/spacing/padding, nodes and golden references. | Normalize logical fields; retain native envelope and provenance. Native bytes/layout are intentionally different. |
| Binding identity | Readings, status and field values bind by node ID; trace binds caller-owned source data. | Frame inputs generally route numbers, text, states and streams by source name. | Normalize screen/node plus declared source mapping. Never assume source and node identifiers are interchangeable. |

The first assessment was written against an 18-case shared corpus (2 syntax, 14 semantics, 1
layout, 1 safety). **MduX now pins `v0.3.0-rc.1` (`9a57f64`)**, whose compiler corpus is 27 cases
(5 syntax, 17 semantics, 3 layout, 2 safety); MduX's shared-conformance harness runs all 27 at
`positions = "full"`, and #314 Stage A fixed four pre-existing MduX compiler defects the larger
corpus exposed. **TrustSC still pins the 18-case `0.1.0-candidate` (`c8cc45e`)**, so the two
consumers are not compiling the same corpus — the [roadmap results
table](../roadmap.md#314-per-capability-conformance-results) records each side's claim on its own
pin, and closing that gap is [#335](https://github.com/ambroise-leclerc/MduX/issues/335). This is
not exhaustive coverage of either compiler. [MedUI #4](https://github.com/Compliatory/MedUI/issues/4)
tracks missing cases. MEDUI-DEC-003/004/005 define compiled observables, golden selection and
diagnostic declarations, respectively; none establishes pixel equivalence. See the pinned
[MedUI decisions][decisions], [MduX schema][m-schema], [MduX compiler][m-compiler],
[TrustSC schema][t-schema] and [TrustSC compiler][t-compiler].

## Component fields, presentation and dynamic data

All nodes have an ID, kind and resolved rectangle. This table lists the payload correspondence;
`requirement` means a source traceability identifier, not a clinical requirement inferred here.
Names are normalized concepts, not new wire keys. The dictionary has eleven pinned authored kinds plus three local extensions (`Column`, `Grid`, `Overlay`);
Panel is an additional synthesized Row-background node, not authored component syntax; the authored framed container is `Card`, a local extension (#532, ADR-070).

| Kind | Logical payload | Observed runtime/presentation difference |
|---|---|---|
| Row → Panel | Row height, spacing, optional background; Panel color | Both flatten the layout and paint an underlay; retain the resulting paint order for occlusion. |
| Label | text key, color | MduX uses an approved baked text run; TrustSC joins baked text packages at startup. Font/placement differences preclude an undeclared pixel claim. |
| Button | label key, color, source, optional requirement | Neither payload is a CriticalButton action. MduX has dimmed face plus label and coordinate resolution; TrustSC adds press/release behavior and pressed appearance. |
| CriticalButton | requirement, label key, color, closed action | Both have NoOp/TriggerHalt; MduX's internal Unspecified sentinel is invalid and not a wire action. MduX returns traced action data; TrustSC's adapter dispatches the halt event and exits. Shutdown policy belongs to the host. |
| NumericDisplay | requirement, template, source, color | MduX accepts caller-bound fixed-point reading/template data; TrustSC updates a source-keyed number. Formatting, scaling and overflow must be specified before replay equivalence. |
| Clock | TimeSeconds or DateTimeSeconds | MduX receives caller-supplied CivilTime and tint; TrustSC adapter normally supplies wall time and scenarios pin it. Compare injected time and explicit tint, not live wall clocks. |
| StatusIndicator | requirement, source, ordered states, optional source colors | TrustSC fills omitted colors with Neutral. MduX compiled color list may remain empty; its live StatusBinding refuses that list. Both need closed, valid state selection; absent-color behavior is a concrete unresolved default. |
| TextInput | source, maximum length, color, optional charset and requirement | MduX stores resolved scalar ranges with the charset name and draws caller-supplied value/caret on a fixed-pitch grid. TrustSC stores a glyph-set ID and u16 length, adds focused/unfocused field chrome and a character-indexed editing model. Compare accepted repertoire and length units, not native integer widths. |
| SignalTrace | stream source, color | MduX expands a caller-owned sample ring within a declared vertex budget; TrustSC streams samples through FrameInputs. Sample order, range and snapshot identity need normalization. |
| VulkanViewport | stream source | MduX draws a bound `VulkanViewport`'s waterfall (#322/#323/#324, ADR-022 Proposed: `mdux.medui.viewport`'s `recordWaterfall()` plus `mdux.medui.screen`'s `ViewportBinding`) — a caller-supplied, row-granularity grid and two-colour ramp, no schema extension; an unbound node stays deferred, unlike a `SignalTrace`'s reserved field. The committed `endoscope-monitor` screen's `endoscope-view` node is now bound to a deterministic synthetic grid in the monitor demonstrator (#324), reaching the window, `--headless-smoke` and the scenario replay/verifier alike, with a `RegionPainted` scenario obligation and a GPU pixel-prediction test as its evidence. TrustSC paints a bounded waterfall via its own native path. |
| Column | children stacked vertically; spacing, padding, `align`, `distribute` | Local extension in both (MduX `A2-DRAFT-A6`, TrustSC [MedUI#32](https://github.com/Compliatory/MedUI/issues/32)); not in the pinned release. Same labelled-extension status, no shared rectangle comparison yet. |
| Grid | fixed column count, row-major cells, partial last row | Local extension in both; the truncation and remainder arithmetic is what a port must reproduce. |
| Overlay | children placed over one another in node order | Local extension in both; later nodes paint over and occlude earlier ones. |
| Image | approved image reference | Both consume baked image data. Preserve approval/digest and resolved rectangle; a matching image ID alone does not establish matching pixels. |

Sources: [MduX payloads][m-schema], [screen renderer/bindings][m-screen],
[TrustSC payloads][t-schema], [compiler defaults][t-compiler], [renderer][t-renderer] and
[input model][t-input]. Dynamic draw bindings existing in MduX do not mean the *static* screen
verification driver (`mdux-verify-ui`, `verify.screen.<id>`) supplies those values - it still does
not, by design (ADR-022 decision 7). The dynamic replay and capture work that does, #319-#321, is
delivered; PAR-REQ-009's exact-pixel disposition for it is still pending the verifier-area domain
review.

## Interaction boundary

MduX [resolvePress()][m-hit] walks nodes in reverse paint order, uses half-open rectangles and
lets every covering node occlude lower nodes. The first covering non-control returns no action.
An ordinary Button resolves its source and optional requirement; a CriticalButton resolves a
closed, traced action. This function neither queues platform events nor executes the action.

The [TrustSC adapter][t-adapter] searches separate button target lists, arms a press and activates
on release within the armed target. It separately manages text focus. This is not MduX's
all-node reverse-order occlusion. Physical-to-authored coordinate scaling also belongs to the
adapter. TrustSC's bounded queue drops the newest event on overflow and saturates a drop counter;
its text model reserves storage at construction. MduX does not yet have that application path.

[MedUI #16](https://github.com/Compliatory/MedUI/issues/16) proposes separate logical interaction
and presentation profiles. The local prospective requirements specify edge/occlusion cases,
cancelled activation, observable overflow, bounded editing and update/capture order. They are
not an instruction to execute a clinical action or to copy TrustSC's host shutdown behavior.

**#315 and #316 fixed the MduX side of this comparison.**
[ADR-018](../adr/ADR-018-bounded-input-and-update-order.md) (Accepted 2026-09-08) and the
`mdux.medui.input` module decide the local event vocabulary, the fail-closed **floor-toward-−∞**
coordinate-normalization rule (a truncating cast would be a latent wrong-target activation once an
out-of-flow `position:` sits at a negative authored coordinate), the drop-newest / saturating /
cancel-the-arm overflow policy, the press-arms / release-activates-same-target model over the
existing `resolvePress()` occlusion, the bounded scalar-indexed editing contract, and the
input→update→render order. #316 delivered `EventQueue` (the caller-owned bounded ring) and
`FieldEditor` (the editing state — both charset bounds, `max_length`, no partial mutation), both
allocation-free. The critical action stays **resolved and traced by MduX, executed by the host**.
TrustSC's observations above are unchanged; the remaining MduX-side work is the platform adapter
(#317) and the assembled monitor (#318), and no `medui-conformance.toml` key claims
`MEDUI-PROFILE-INTERACTION`. PAR-REQ-004–008 dispositions are ratified in ADR-018.

The pinned `v0.3.0-rc.1` checkout carries observation vectors for `MEDUI-PROFILE-INTERACTION`,
`-BINDING`, `-PRESENTATION` and `-PIXELS` as well, but **#314 stops at `MEDUI-PROFILE-RENDERED`
and `MEDUI-PROFILE-EVIDENCE`** — MduX claims only those two, and `conformance_spec` rejects a
manifest that claims a profile with no adapter. The interaction and presentation profiles are
picked up by the input, streaming and authoring work (#315–#327), not here. This section stays a
design-level comparison; #314 changed neither side's interaction code.

**Update (#437).** `conformance_spec` now also runs every `MEDUI-PROFILE-INTERACTION` (68) and
`MEDUI-PROFILE-KEYBOARD` (32) vector at MedUI `0872dfa`, and MduX still claims neither: 22 vectors fail
(selection, paste, repeated insert, the dropped-counter limit, zero capacity, a field's caret across focus,
snapshot identity, and two I06 vectors K01 contradicts). Each is listed in `knownGaps` of
`tests/conformance/InteractionVectorTests.cpp` and must keep failing, and the suite rejects a claim while the
list is not empty. Publishing evidence at the exact commit, which the issue asks before a claim, was not done.

**Update (#437, 2026-12-23).** 4 vectors remain in `knownGaps`, all INTERACTION: `edit-reject-selection`, `focus-press`,
`focus-initial` and `focus-traversal`. The three `snapshot-*` vectors now run through `FrameBoundary`,
`FrameSnapshot::join()` and `clockScalars()` (ADR-094) and pass. Neither profile is claimed. The counts of 22 and 21
in this section are the earlier ones.

**Update (#437, re-pin to MedUI `68e23a6`).** MEDUI-DEC-019 changed those four vectors to start from a state an
implementation can be in, and added three rejection vectors. INTERACTION now has 71 vectors and KEYBOARD 32, and all
103 pass: `knownGaps` is empty. `FieldEditor::enterAt()` gives a field back the caret its host remembered, and a caret
or selection the editor refuses is reported as `valid:false`. `medui-conformance.toml` now claims both profiles, at
that commit and as the `candidate` profiles they are; the statements above that neither is claimed are the earlier
state. The claim covers the vectors, run against MduX's input types; it says nothing of a host's own wiring.

**Update (#561): the BINDING, PRESENTATION and PIXELS profiles are not claimed, and what stops each.** The pinned
`0872dfa` corpus carries 65, 26 and 11 vectors for them (counted by `profile.id` in `conformance/profiles/`), and a
claiming consumer must execute every one. MduX still claims none, because for each profile a vector family has no MduX type
it could be run against, and writing one in the test harness would make the claim a statement about the harness - the
reason `InteractionVectorTests.cpp` keeps a `knownGaps` list instead of compensating. INTERACTION and KEYBOARD were
left to #437, which has since claimed both. No adapter was written for any of the three:

| Profile (vectors) | Family (vectors) | What stops a claim |
|---|---|---|
| BINDING (65) | `mapping` (7), `static` (10) | B01 is a snapshot envelope: entries keyed by screen, node, declared source and snapshot id, a missing entry failing the whole snapshot. MduX binds typed slots by node id with no snapshot id and no declared source, and treats a node with no slot as a normal, drawn state (`ReadingBinding`), so "missing fails" is the opposite of what it does. |
| BINDING | `numeric` (12) | The vectors give a decimal-integer string, a scale and a prefix and suffix, and observe the resulting `text`. MduX takes an `int64` in the compiled pattern's fixed-point units and records glyph rectangles; the prefix and suffix are baked in the template and no text is produced on the device (ADR-010). Negative zero, leading zeros, fractions and floats cannot be expressed in the type, so an adapter's parser, not MduX, would decide those vectors. |
| BINDING | `clock` (5) | `recordClock()` checks only the fields its format draws (`Reading.cppm`), so an impossible date or a five-digit year is drawn under `TimeSeconds`, where `clock-invalid-date` and `clock-year-bound` require a refusal. A divergence to settle first, not decided here. |
| BINDING | `trace` (6) | A sample outside the range is clamped to the rail by design (`Trace.cppm`); `trace-range` requires the bind to fail. MduX has no bind-time range or capacity refusal, and its ring holds `float`s where the contract's samples are integers. |
| BINDING | `viewport` (17) | B04 binds straight RGBA8 pixels and composes them over an RGB8 background. MduX's `VulkanViewport` is fed a caller-owned grid of `float` samples that the screen colours through a two-colour ramp (`mdux.medui.viewport`, ADR-022); it has no RGBA8 bind and no alpha composition to run the vectors against. |
| BINDING | `status` (5), `text` (3) | The closest to a runtime check: `StatusBinding` refuses an index outside its list and `FieldEditor` bounds a value by glyph set and length. Neither was run against the vectors, so nothing is claimed either way; `status-color-count` (colours supplied by the binding) has no MduX counterpart, since the tints come from the compiled node. |
| PRESENTATION (26) | `present` (26) | P01 and P02 are a declaration (theme and font digests, assets, backend, surface, one variant per component and state) and an observation of the selected variant. MduX has no such declaration type: its appearance is the baked screen, font, text and theme packages, and the verifier compares a frame with them. The `presentation-row`, `-column-background`, `-grid-background` and `-overlay-background` vectors observe a container background as a variant, a thing MduX holds only as a synthetic `Panel` the golden stage skips. |
| PIXELS (11) | `pixels` (11) | P03 compares two capture identities (declaration digest, theme, font, assets, backend, surface, locale, scenario, frame) before comparing bytes. `mdux.verify` compares tints and a raw-image digest under `mdux.local/` identities (ADR-016, ADR-021) and has no declaration digest to put in a capture identity, which the same missing PRESENTATION declaration would supply. |

The three claims therefore wait on design, not on a test: a presentation declaration the verifier can emit and compare
(one ADR-sized decision, since it decides what a "variant" is for a baked screen), and a stated position on B01's
missing entry and B03's clamp, which are deliberate runtime behaviour that the profile contradicts. Neither is a decision
this change takes.

## Rendered checks and tolerances

| Check | MduX observation | TrustSC observation | Proposed treatment |
|---|---|---|---|
| Bounds / GoldenBounds | Measured content extent must equal golden rectangle; empty fails. Detection is local to the check region and is not proof of no distant overflow. Named `mdux.local/extent-equality` v1 since #313. | Ink bbox in a clamped region expanded by 8 pixels must be contained in the expected bounds; no ink passes this check. | Separate extent-equality and containment identities, with explicit empty-content and search policies. |
| ColorHash | No hash: common-coverage tint/background composition; fully resolved tint must occur. Missing tint fails. Named `mdux.local/tint-composition` v1 since #313; the raw-pixel-digest observation is `mdux.local/raw-image-digest` v1, implemented but with no committed baseline. | SHA-256 over tightly packed row-major RGBA8 of the golden rectangle. Missing baseline returns NoBaseline, never pass. | Separate tint-composition and RGBA8-digest identities. Never reuse a name to reinterpret old evidence. |
| Color tolerance | One UNORM step per modeled composite; existing two-layer fields need two. Channels share a feasible coverage; arbitrary independent channel slack is not permitted. | Exact hash has zero tolerance; ChromeColor uses ±1 per channel in its sampled edge bands. | Profile/check-specific arithmetic and sampling; no global fuzzy tolerance. |
| TextPresence | Approved atlas coverage and placed glyph checks; ink containment has explicit composite-ground limits. Named `mdux.local/ink-containment` and `mdux.local/ink-coverage`, both v1, since #313. | Glyph-count coverage heuristic (5–70% of estimated glyph area), not a glyph-shape comparison. | Distinct shape/coverage predicates, asset identity and applicability. |
| RegionPainted | Some pixel of a node's rectangle differs from the driver's resolved ground; blank fails, off-frame fails. The weakest honest claim for a scene-driven node (a live `NumericDisplay` value, a typed field) whose exact glyphs a host check cannot predict without on-device shaping (ADR-010). Named `mdux.local/region-painted` v1 since #321. | No sibling. | MduX-local; the pinned *value* is the scenario's binding obligation, not a rendered check (ADR-021 decision 4). |
| Ink/background | Resolved ground/tint and baked placements; bounds and ink checks have documented local limits. | Ink delta threshold 8; containment/search margins 8; local panel/chrome background handling. | Record thresholds, ground resolution and ROI in the profile; do not transfer one sibling's constants into the other silently. |
| Report scope | Artifact provenance and node/check with explicit locale-free or locale scope; driver enforces complete obligations. Each outcome in `verification.json` records an `observationProfile` {id, version}; a `Bounds` or `ColorHash` outcome also records a candidate `candidateProfile` naming the shared `MEDUI-PROFILE-RENDERED` identity beside it (#313). | Check IDs such as node::golden_bounds; locale/scenario/clock also carried by the enclosing report. | A common observation key must include scope and provenance, not just the local check ID. |

Sources: [MduX predicates][m-verify], [implementation arithmetic][m-arithmetic],
[MduX fixtures][m-tests], [TrustSC checks][t-checks], [report types][t-verify] and
[TrustSC fixtures][t-tests]. No committed TrustSC hash baselines exist at this assessed head;
the ability to compute/compare a hash is not evidence of a committed image regression gate.
[MedUI #15](https://github.com/Compliatory/MedUI/issues/15) requests the versioned resolution.

### `#314d` — the MduX side of the "Proposed treatment" column is delivered and gated

The four merged stages of [#314](https://github.com/ambroise-leclerc/MduX/issues/314) turned the
proposal above into running code on the MduX side. TrustSC's observations in the table are
unchanged (`4f114dd`); the delivery is one-sided until [#335](https://github.com/ambroise-leclerc/MduX/issues/335).

- **Separate versioned identities** ([#313](https://github.com/ambroise-leclerc/MduX/issues/313),
  [ADR-016](../adr/ADR-016-locally-versioned-observation-profiles.md)). Each of MduX's four
  rendered checks carries an implementation-local `ObservationProfile` (id + version), recorded per
  outcome in `verification.json`. `mdux.verify::rawImageDigest()` implements the RGBA8 SHA-256
  observation TrustSC's `ColorHash` performs, as its own `mdux.local/raw-image-digest` profile, so
  the two `ColorHash` results are never conflated — with **no committed baseline** (a
  driver-tuple-dependent digest cannot live in a byte-compared artifact, ADR-014 D4), `NoBaseline`
  on every production call, fixture-tested only. The **committed** `verification.json` keeps the
  `mdux.local/` ids and, since the **#313 amendment** (2026-09-09), a `Bounds` or `ColorHash` outcome
  also records a candidate `candidateProfile` — the canonical `MEDUI-PROFILE-RENDERED` `{profile,
  check}` identity (`extent-equality/1`, `tint-composition/1`) — beside its local one, because
  `goldenBounds()` and `colorHash()` compute exactly R01 and R03, so the bundle runs both identities
  together (`spec/profiles.md`). One pure `canonicalRenderedCheckFor()` in `mdux.verify` is the
  mapping. It also names R04's `rgba8-sha256/1` for `mdux.local/raw-image-digest`, but that predicate
  is fixture-only with no committed baseline (above), so no R04 `candidateProfile` reaches
  `verification.json`. `mdux.local/ink-containment` does **not** map — `inkContainment()` is a
  compound predicate stronger than shared R02 (a clipped glyph fails locally while passing R02), so
  it stays implementation-local like `mdux.local/ink-coverage`; both carry no `candidateProfile`, and
  a genuine separately-evaluated R02 obligation is deferred. Dropping the `mdux.local/` half and
  marking `candidateProfile` non-candidate is still gated on a final 0.3.0 release, the
  cross-implementation pass (#335) and a reviewed re-bake — see
  [ADR-017 §3](../adr/ADR-017-sibling-conformance-gate-status.md).
- **The shared RENDERED corpus** (Stage B). `medui-conformance.toml` claims
  `MEDUI-PROFILE-RENDERED`, and `conformance_spec` runs `v0.3.0-rc.1`'s 33 `rendered-check` vectors
  (rules R01–R04) against `mdux.verify`'s own exported predicates — `rectContainedBy`, `inflate`,
  `couldBeBlend` — with the ROI digest from `mdux.evidence`'s `sha256`, plus the 10
  `consumer-manifest` contract cases and committed negative fixtures, on all five CI legs. One
  arithmetic implementation serves both the local profiles and the corpus.
- **The shared EVIDENCE corpus** (Stage C). `medui-conformance.toml` also claims
  `MEDUI-PROFILE-EVIDENCE`; `conformance_spec` runs the 31 `aggregate-evidence` vectors (E01–E03:
  fieldwise identity match, one row per derived obligation, `pass`/`fail`/`unsupported`/`not-run`
  aggregation) and the 29 `evidence` contract documents, every document validated by
  `mdux.tools.schema` — a JSON-Schema-subset engine ported from MedUI's `tools/schema_check.py`
  that fails closed on an unimplemented keyword.
- **MduX's own derived envelope** (Stage C-emitter). `mdux-verify-ui --medui-evidence-out=<dir>`
  writes `<screen>.medui-evidence.json`, the `MEDUI-PROFILE-RENDERED` E01 envelope derived from a
  real verify run — obligations synthesized from the screen and its checks,
  `Bounds`/`ColorHash` mapped to
  `extent-equality`/`tint-composition`; `InkContainment` and `LocalizedTextPresence` excluded and
  counted as implementation-local. (`InkContainment` is stronger than shared R02, ADR-016 §4; since
  #422 the derived envelope and the committed artifact share one mapping table and agree, so no
  residual remains here.) `backend` is the Vulkan `deviceName` and `producer.source` the
  build commit, so the envelope is **derived and uncommitted** (ADR-014 D4, ADR-007 D5). A GPU leg
  checks it is `evidence.schema.json`-valid and aggregates to `pass`. `deriveRenderedEvidence()`
  **fails closed**: one obligation per enumerated obligation (not per report row), refusing an
  incomplete one-to-one pairing (`OutcomeMismatch`), an unrecognised check name (`UnknownCheck` —
  only an implementation-local check, `InkContainment` or `LocalizedTextPresence`, may be excluded) and a run that never rendered (`NotRun`).

[ADR-017](../adr/ADR-017-sibling-conformance-gate-status.md) (Accepted 2026-09-08) records the
ratified PAR-REQ-001/002/003 dispositions this delivery supports — PAR-REQ-001 Accepted,
PAR-REQ-002 Accepted with amendment, PAR-REQ-003 Accepted with a recorded subset limitation. None
of it is a cross-implementation parity claim: the
[roadmap results table](../roadmap.md#314-per-capability-conformance-results) is per-consumer, and
TrustSC has not re-pinned.

## Intentional differences

- MduX keeps its supported Windows/Linux/Apple Silicon tuples and cross-toolchain evidence.
  TrustSC's assessed CI is Linux. A shared language profile does not set platform policy.
- MduX keeps Class A in its A/B/C governance scope; [TrustSC's enum][t-core] models B/C only.
  These record declared classifications. B/C facade metadata wording does not
  confer Rust's unsafe-code prohibition or establish a device classification. C++ trust-zone,
  no-throw and bounded-resource checks remain the actual engineering guarantees. No common
  conformance profile assigns a software safety class or establishes certification.
- The host owns MduX's Vulkan device, presentation and binding storage. Rust-specific lifetime
  types, startup allocation and window ownership are not API requirements for C++. Baked native
  artifacts may differ while declared normalized observables agree.

See [architecture](../architecture.md), [governance types](../../include/mdux/governance/Governance.cppm),
[ADR-004](../adr/ADR-004-trust-zones-in-cpp.md) and
[ADR-005](../adr/ADR-005-error-handling-and-exceptions-policy.md).

## Executed observations and reproduction

**Re-assessed 8 September 2026 for `#314d`.** The configured GCC build ran the selection below
against MduX `183a6da` with `MEDUI_CONFORMANCE_DIR` set: **313 passed, 0 failed** (adds
`conformance_spec` to the earlier selection). This is not a GPU capture comparison; the derived
RENDERED envelope and its `pass` aggregation are exercised on the GPU legs in CI, not here.

```sh
export MEDUI_CONFORMANCE_DIR="$PWD/.medui-conformance"
ctest --test-dir build-gcc -R '^(verify_spec|medui_tools_spec|medui_spec|conformance_spec)::' --no-tests=error --output-on-failure
```

`conformance_spec` reports **33 `rendered-check` vector(s)** and **31 `aggregate-evidence`
vector(s)** at contract `9a57f64`, each run against `mdux.verify`'s own arithmetic or as pure
aggregate list logic, plus the two adapter/aggregate-disagreement negatives and the manifest and
schema validators with their malformed-input negatives. Other notable fixtures: `A golden
rectangle moved by one pixel fails, and an empty one fails differently`, wrong/absent tint,
impossible cross-channel blend, the reduced-coverage field under a full-tint stroke.

TrustSC is unchanged at `4f114dd`. Its verifier crate builds with Rust/Cargo 1.96.0 (**30 tests
passed**, no doc tests); the combined authoring/checker test run still cannot unpack cached
`arrayvec` into the read-only Cargo home and is not reported as passing. The
[observation probe](trustsc-observation-probe.rs) was **re-run on 8 September 2026** against the
`4f114dd` archive and re-confirmed:

```text
nested-row: MEDUI-E015 line=6 column=absent
empty golden: GoldenBounds=pass ColorHash=no_baseline
```

The node-free synthetic package isolates those golden predicates; it does not claim an empty real
screen would pass every applicable check.

The probe in the tree was updated for `0eeff61` (#421): it names package fields `4f114dd` does not
have and expects diagnostic column 9, where `4f114dd` reported none. To reproduce the September
result, first take the probe as it was then: `git show 2934b58^:docs/parity/trustsc-observation-probe.rs > /tmp/probe-4f114dd.rs`
and compile that file in place of `docs/parity/trustsc-observation-probe.rs` below.

To reproduce, extract the exact TrustSC SHA above into `/tmp/trustsc-parity-20260906` (a GitHub
commit archive suffices) and run from MduX. The nested-Row `source.medui` fixture is byte-identical
at every MedUI pin used here (Git blob `3ee73d7e4287b30bbb50d2554a95b414dc71a4b1`), so the pinned
checkout at `.medui-conformance/` can feed the probe directly:

```sh
cargo build --offline --locked --manifest-path /tmp/trustsc-parity-20260906/Cargo.toml \
  --target-dir /tmp/mdux-312-trustsc-target -p trustsc-ui -p trustsc-ui-verify -p trustsc-ui-dsl-authoring
rustc --edition=2024 docs/parity/trustsc-observation-probe.rs \
  --extern trustsc_ui=/tmp/mdux-312-trustsc-target/debug/libtrustsc_ui.rlib \
  --extern trustsc_ui_verify=/tmp/mdux-312-trustsc-target/debug/libtrustsc_ui_verify.rlib \
  --extern trustsc_ui_dsl_authoring=/tmp/mdux-312-trustsc-target/debug/libtrustsc_ui_dsl_authoring.rlib \
  -L dependency=/tmp/mdux-312-trustsc-target/debug/deps -o /tmp/314d-observation-probe
/tmp/314d-observation-probe "$PWD/.medui-conformance/conformance/syntax/rejected-nested-row/source.medui"
```

Offline mode needs the lockfile's dependencies in the local cache. This probe is supporting
evidence; MduX's own `conformance_spec` is the CI gate. Widget/presentation/dynamic comparisons
above are source inspection; no cross-sibling pixel or event-replay equivalence was executed or
established.

## #335 paired adoption results

Re-assessed **8 September 2026** against MduX
[`a722784`](https://github.com/ambroise-leclerc/MduX/commit/a722784de5c958cec9ede7903bdf577eb10fe09f)
and TrustSC
[`b21c423`](https://github.com/ambroise-leclerc/TrustSC/commit/b21c423f590d37c98625e3101ef41787ee4fb13c).
Both manifests pin MedUI `9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb` (`v0.3.0-rc.1`).
The [roadmap's paired results](../roadmap.md#335-paired-adoption-results) are the authoritative
capability table; this section records the behavioral consequences and reproduction.

MduX's implementation is unchanged from `183a6da`: the intervening changes update documentation.
TrustSC's adoption changes the parser/checker, Studio file loading and conformance gate; inspection
of its diff against
`4f114dd` found no runtime, renderer, binding, layout or golden-predicate changes. The component,
interaction, rendering and intentional-difference rows above therefore retain their earlier
assessment. They have not become cross-implementation tests merely because the pins now agree.

The existing [observation probe](trustsc-observation-probe.rs) was also compiled and re-run against
TrustSC `b21c423`: `nested-row: MEDUI-E015 line=6 column=absent` and
`empty golden: GoldenBounds=pass ColorHash=no_baseline`. These remain isolated predicate results,
not whole-screen conformance, and confirm that the earlier rendering limitations still apply.

| Changed observation | Reassessment |
|---|---|
| Contract revision | The adoption branch now reads the same 27 compiler cases as MduX. TrustSC executes the 5 syntax cases and names the remaining 22 as unclaimed; it does not report 27 passes. |
| Duplicate authored IDs | TrustSC refuses them during parsing across root nodes, Rows and children, using final IDs and the later effective declaration's line; overwritten values reserve no names. Its compiled-node check remains for synthetic panel collisions and edited ASTs. The pinned duplicate-ID source gives E014 at line 11 in both siblings. |
| Source encoding | TrustSC's production byte parser, file compiler, checker and Studio file endpoints distinguish invalid UTF-8 (E004) from unreadable source (E003). The pinned invalid-UTF-8 source gives E004 at line 1 in both siblings. |
| Diagnostic precision | The nested-Row source remains E015 at line 6. TrustSC reports no columns for any of the five cases; MduX checks every pinned column. Full-position equivalence remains unestablished. |
| Closed values and later compiler phases | The new pin includes E033/E034/E035 and the newer layout/safety cases. TrustSC does not execute those phases; acquiring their fixtures supplies no semantic, layout or safety conformance evidence. |
| Known safety divergence | An annotation does not promote an optional Button/TextInput requirement to mandatory: E070 is not implemented. This is a behavioral gap in the unclaimed safety phase, not merely a missing diagnostic constant. |
| Shared observation profiles | TrustSC still has no complete RENDERED/EVIDENCE adapters. Native `ColorHash` and native report shapes retain the differences recorded above. No GPU/capture or derived-envelope comparison was executed. |

The paired local selections passed: MduX **313 tests**, TrustSC **70 tests**. The syntax harness
reads all expected results from the contract; its negative test loads the source and runs a positive
control before inverting validity, then checks the exact assertion message. I/O failures cannot
satisfy that negative. Studio's **36 tests** also passed, including file endpoint encoding and I/O
regressions. Another negative proves that adding a phase
without an adapter is refused. The TrustSC gate runs in a named CI step. CI integration and joint
review status are recorded in the roadmap rather than inferred from the local totals.

To reproduce, use checkouts at the two implementation SHAs above and the exact contract SHA:

```sh
# From MduX, with its configured GCC build:
export MEDUI_CONFORMANCE_DIR=/path/to/MedUI-at-9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb
ctest --test-dir build-gcc -R '^(verify_spec|medui_tools_spec|medui_spec|conformance_spec)::' --no-tests=error --output-on-failure

# From TrustSC, retaining the same MEDUI_CONFORMANCE_DIR:
# Copy the already populated registry cache into a fresh writable Cargo home.
mdux335_cargo_source="${CARGO_HOME:-$HOME/.cargo}"
mdux335_cargo_copy="$(mktemp -d /tmp/mdux-335-cargo.XXXXXX)"
cp -R "$mdux335_cargo_source/registry" "$mdux335_cargo_copy/"
chmod -R u+w "$mdux335_cargo_copy"
export CARGO_HOME="$mdux335_cargo_copy"
CI=1 cargo test --offline --locked -p trustsc-ui-dsl-authoring --test shared_conformance -- --nocapture
cargo test --offline --locked -p trustsc-ui-dsl-authoring -p trustsc-medui-check
cargo build --offline --locked --workspace
cargo test --offline --locked --quiet
```

The local TrustSC run used Rust/Cargo 1.96.0, `--offline`, and a writable copy of the Cargo cache
under `/tmp`, as shown above. The source cache must already contain the registry packages required
by the pinned `Cargo.lock` for the selected host; `--offline` does not download missing dependencies. Copying it to a
writable directory allows Cargo to unpack cached packages despite the original read-only Cargo
home, resolving that specific limitation of the historical `#314d` run. These results support common
syntax acceptance and diagnostic codes/lines. They do not change
PAR-REQ-002/003's unverified cross-implementation observations or assign clinical risk controls.
Impact is **potentially safety-relevant conformance documentation**: only the recorded evidence
changes in MduX; no runtime code, baked artifact, safety class or certification claim changes.

[m-manifest]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/medui-conformance.toml
[t-manifest]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/medui-conformance.toml
[decisions]: https://github.com/Compliatory/MedUI/tree/9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb/decisions
[m-schema]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/include/mdux/medui/Schema.cppm
[m-compiler]: https://github.com/ambroise-leclerc/MduX/tree/183a6da3190e673c41edbe9050586d4dc0fa4fa4/tools/medui
[m-screen]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/include/mdux/medui/Screen.cppm
[m-hit]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/src/medui/Screen.cpp
[m-verify]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/include/mdux/verify/Verify.cppm
[m-arithmetic]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/src/verify/Verify.cpp
[m-tests]: https://github.com/ambroise-leclerc/MduX/blob/183a6da3190e673c41edbe9050586d4dc0fa4fa4/tests/verify/GoldenCheckTests.cpp
[t-schema]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc-ui/src/lib.rs
[t-compiler]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc-ui-dsl-authoring/src/lib.rs
[t-renderer]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/adapters/trustsc-vulkan-winit/src/renderer.rs
[t-adapter]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/adapters/trustsc-vulkan-winit/src/lib.rs
[t-input]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc/src/input.rs
[t-checks]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc-ui-verify/src/checks.rs
[t-verify]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc-ui-verify/src/lib.rs
[t-tests]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc-ui-verify/src/tests.rs
[t-core]: https://github.com/ambroise-leclerc/TrustSC/blob/4f114dd30c64f61d11edb5941e95f422e189f305/crates/trustsc-core/src/lib.rs
