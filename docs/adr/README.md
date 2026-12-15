# Architecture Decision Records (ADRs)

This directory is the authoritative decision trail for MduX. One file per decision, one row per file
in the index below, numbers contiguous from ADR-001.

## ADR Index

| ADR | Title | Status | Date |
|-----|-------|--------|------|
| [ADR-001](ADR-001-multiplatform-graphics-framework.md) | Multiplatform low-level graphics framework selection | Accepted; platform scope superseded by ADR-013 | 2025-07-15 |
| [ADR-002](ADR-002-testing-framework-selection.md) | Testing framework selection (Catch2) | **Superseded by ADR-009** | 2026-08-03 |
| [ADR-003](ADR-003-compiler-modernization.md) | Compiler modernization for C++23 modules | Accepted; macOS toolchain scope superseded by ADR-013 | 2025-07-26 |
| [ADR-004](ADR-004-trust-zones-in-cpp.md) | Trust zones in C++ | Accepted | 2026-07-26 |
| [ADR-005](ADR-005-error-handling-and-exceptions-policy.md) | Error handling and exceptions policy | Accepted | 2026-07-26 |
| [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) | No reproduction of normative standard text | Accepted | 2026-07-26 |
| [ADR-007](ADR-007-evidence-pipeline-doctrine.md) | Evidence pipeline doctrine | Accepted | 2026-07-27 |
| [ADR-008](ADR-008-zero-soup-ml-inference.md) | Zero-SOUP ML inference | Accepted | 2026-08-03 |
| [ADR-009](ADR-009-in-repository-test-framework.md) | In-repository test framework, and SpecLab for BDD | Accepted | 2026-08-03 |
| [ADR-010](ADR-010-no-on-device-text-shaping.md) | No on-device text shaping | Accepted; decision 5 amended by ADR-028 | 2026-08-06 |
| [ADR-011](ADR-011-deterministic-medui-compile-boundary.md) | The deterministic `.medui` compile boundary | Accepted | 2026-08-11 |
| [ADR-012](ADR-012-compiled-screen-artifacts.md) | What a compiled screen emits, and which parts are committed | Accepted | 2026-08-11 |
| [ADR-013](ADR-013-verified-apple-silicon-macos-toolchain.md) | Verified Apple Silicon macOS toolchain | Accepted | 2026-08-23 |
| [ADR-014](ADR-014-rendered-truth-verification.md) | What rendered-truth verification checks, and what it cannot | Accepted | 2026-08-31 |
| [ADR-015](ADR-015-versioned-sibling-observations.md) | Versioned sibling observations | Accepted | 2026-09-07 |
| [ADR-016](ADR-016-locally-versioned-observation-profiles.md) | Locally versioned observation profiles for rendered checks | Accepted (verifier-area domain review open) | 2026-09-09 |
| [ADR-017](ADR-017-sibling-conformance-gate-status.md) | Sibling conformance gate status and PAR-REQ dispositions | Accepted | 2026-09-08 |
| [ADR-018](ADR-018-bounded-input-and-update-order.md) | Bounded input, application update order and action policy | Accepted | 2026-09-08 |
| [ADR-019](ADR-019-windowed-presentation-and-input-adapter.md) | The windowed presentation and input adapter | Accepted | 2026-09-09 |
| [ADR-020](ADR-020-bounded-interaction-scenarios-and-replay.md) | Bounded interaction scenarios and their replay | Accepted | 2026-09-09 |
| [ADR-021](ADR-021-dynamic-scenario-capture-evidence.md) | Dynamic scenario-capture evidence and its CI gate | **Proposed** (verifier-area domain review) | 2026-09-10 |
| [ADR-022](ADR-022-streaming-viewport-data-and-composition-contract.md) | Streaming viewport data and composition contract | **Proposed** (maintainer acceptance, domain review) | 2026-09-12 |
| [ADR-023](ADR-023-medui-host-editing-api-and-round-trip-source-contract.md) | MedUI host editing API and round-trip source contract | **Proposed** (maintainer acceptance) | 2026-09-13 |
| [ADR-024](ADR-024-local-native-preview-service.md) | Local native preview service | **Proposed** (preview-fidelity review) | 2026-09-13 |
| [ADR-025](ADR-025-medui-studio-editing-and-reviewable-change-proposals.md) | MedUI Studio editing and reviewable change proposals | **Proposed** (maintainer acceptance, domain review) | 2026-09-14 |
| [ADR-026](ADR-026-component-admission-criteria.md) | Component admission criteria | **Proposed** (maintainer acceptance) | 2026-11-26 |
| [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md) | Dictionary extension, dictionary versioning and local extensions | **Proposed** (maintainer acceptance) | 2026-11-29 |
| [ADR-028](ADR-028-script-support-shaping-in-the-baker.md) | Script support: shaping moves into the baker, implemented in this repository | **Accepted** (2026-12-08) | 2026-11-29 |
| [ADR-029](ADR-029-draw-primitives-by-tessellation.md) | Draw primitives by tessellation, with gradients and shadows left out | Accepted | 2026-11-30 |
| [ADR-030](ADR-030-theme-tokens-and-baked-themes.md) | Theme token families and baked, selectable themes | **Proposed** (maintainer acceptance) | 2026-12-06 |
| [ADR-031](ADR-031-interaction-and-data-quality-states.md) | Interaction states and data-quality states as closed sets drawn over a node | **Proposed** (maintainer acceptance) | 2026-12-06 |
| [ADR-032](ADR-032-theme-colour-encoding-and-legible-presentation.md) | Theme token values are sRGB-encoded, and a face carries its word in a paired ink | **Proposed** (maintainer acceptance; palette and threshold unreviewed by domain competence) | 2026-12-06 |
| [ADR-033](ADR-033-declared-text-contrast-minima.md) | A screen declares its text contrast minima, checked at build and on the rendered frame | **Proposed** (maintainer acceptance; the figures are provisional and unreviewed by domain competence) | 2026-12-07 |
| [ADR-034](ADR-034-colour-is-never-the-only-carrier-of-a-state.md) | Colour is never the only carrier of a state | **Proposed** (maintainer acceptance) | 2026-12-07 |
| [ADR-035](ADR-035-paragraph-divider-and-build-time-truncation.md) | Paragraphs, dividers, and truncation decided at build time | **Proposed** (maintainer acceptance) | 2026-12-07 |
| [ADR-036](ADR-036-icons-over-a-baked-symbol-package.md) | Icons over a baked symbol package | **Proposed** (maintainer acceptance) | 2026-12-07 |
| [ADR-037](ADR-037-binary-and-exclusive-choice.md) | Binary and exclusive choice controls | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-038](ADR-038-range-controls-over-a-baked-unit-table.md) | Range controls over a baked unit table | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-039](ADR-039-mark-positioning-and-normalisation.md) | Mark positioning and normalisation in the text baker | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-040](ADR-040-typography-roles-and-multi-page-atlases.md) | Typography roles over several baked fonts, and multi-page atlases | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-041](ADR-041-static-text-is-subset-at-bake-time.md) | Static text is subset at bake time; dynamic charsets are never subset | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-042](ADR-042-font-fallback-chains-resolved-at-bake-time.md) | Font fallback chains are resolved at bake time, inside one font package | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-043](ADR-043-selection-from-a-closed-list.md) | Selection from a closed list | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-044](ADR-044-button-families-and-hold-to-repeat.md) | Button families and hold-to-repeat | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-045](ADR-045-scalar-indicators-and-zone-bands.md) | Scalar indicators and zone bands | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-046](ADR-046-charts-with-build-measured-axes.md) | Charts with build-measured axes | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-047](ADR-047-paged-tables-and-lists-with-per-cell-data-quality.md) | Paged tables and lists with per-cell data quality | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-048](ADR-048-machine-readable-marks-from-build-time-encoding.md) | Machine-readable marks from build-time encoding | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-049](ADR-049-touch-target-minima-in-physical-units.md) | Touch target minima in physical units | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-050](ADR-050-minimum-text-size-at-a-declared-viewing-distance.md) | Minimum text size at a declared viewing distance | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-051](ADR-051-locale-aware-dynamic-values.md) | Locale-aware dynamic values | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-052](ADR-052-bidirectional-text-resolved-at-bake-time.md) | Bidirectional text resolved at bake time | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-053](ADR-053-governed-text-entry-across-scripts.md) | Governed text entry across scripts | **Proposed** (maintainer acceptance) | 2026-12-09 |
| [ADR-058](ADR-058-fixed-step-animation-over-injected-time.md) | Fixed-step animation over injected time | **Proposed** (maintainer acceptance) | 2026-12-09 |
| [ADR-059](ADR-059-screens-layers-and-navigation.md) | Screens, navigation and layers | **Accepted** | 2026-12-09 |
| [ADR-060](ADR-060-focus-order-and-non-pointer-activation.md) | Focus order and non-pointer activation | **Proposed** (maintainer acceptance) | 2026-12-10 |
| [ADR-061](ADR-061-modal-dialogs.md) | Dialogs with a closed set of answers | **Accepted** | 2026-12-10 |
| [ADR-062](ADR-062-alarm-presentation.md) | Alarm presentation with a closed priority set and an unoccludable region | **Proposed** (maintainer acceptance) | 2026-12-10 |
| [ADR-063](ADR-063-stated-data-quality.md) | A screen may require every bound value to state its data quality | **Proposed** (maintainer acceptance) | 2026-12-10 |
| [ADR-064](ADR-064-parameter-tile.md) | A parameter's value, unit, limits and alarm state are one compiled node | **Proposed** (maintainer acceptance) | 2026-12-10 |
| [ADR-065](ADR-065-glyph-substitution-and-glyph-keyed-font-packages.md) | `ccmp` and `locl` in the baker, and glyph-keyed font records | **Accepted** | 2026-12-10 |
| [ADR-066](ADR-066-locale-registry-and-admission.md) | A generated locale registry, and admission kept apart from approval | **Accepted** | 2026-12-10 |
| [ADR-067](ADR-067-translation-exchange-approval-and-pseudo-locale.md) | Translation exchange, approval records, a pseudo-locale gate and a review catalogue | **Accepted** | 2026-12-10 |
| [ADR-068](ADR-068-declared-worst-case-draw-cost.md) | Declared worst-case draw cost, shared by compiler and runtime | **Proposed** | 2026-12-10 |
| [ADR-069](ADR-069-ci-tiers.md) | A pull-request tier and a complete run at milestones | **Proposed** | 2026-12-10 |
| [ADR-070](ADR-070-grouping-containers.md) | Grouping containers: Card, Tabs and Pager | **Proposed** | 2026-12-11 |
| [ADR-071](ADR-071-menus-over-the-navigation-graph.md) | Menus over the compiled navigation graph | **Proposed** | 2026-12-11 |
| [ADR-072](ADR-072-drawers-at-a-logical-edge.md) | Drawers at a logical edge | **Proposed** | 2026-12-11 |
| [ADR-073](ADR-073-guided-flows.md) | Wizards and checklists, forward only from a completed step | **Proposed** | 2026-12-11 |
| [ADR-074](ADR-074-transient-notices-restricted-to-non-safety-information.md) | Transient notices restricted to non-safety information | **Proposed** | 2026-12-11 |
| [ADR-075](ADR-075-confirmed-actions.md) | Confirmed actions | **Proposed** | 2026-12-11 |
| [ADR-076](ADR-076-bounded-quantity-entry.md) | Bounded quantity entry | **Proposed** | 2026-12-11 |
| [ADR-077](ADR-077-paired-alarm-limits.md) | Paired alarm limits | **Proposed** | 2026-12-11 |
| [ADR-078](ADR-078-clinical-waveforms.md) | Swept clinical waveforms | **Proposed** | 2026-12-11 |
| [ADR-079](ADR-079-trend-charts.md) | Trend charts over a host-supplied time axis | **Proposed** | 2026-12-11 |
| [ADR-080](ADR-080-time-critical-displays.md) | Time-critical displays over fixed duration formats | **Proposed** | 2026-12-11 |
| [ADR-081](ADR-081-device-status.md) | Device status as a closed family | **Proposed** | 2026-12-11 |
| [ADR-082](ADR-082-patient-identity-banner.md) | Patient identity banner | **Proposed** | 2026-12-11 |
| [ADR-083](ADR-083-screen-lock-and-cleaning-mode.md) | Screen lock and cleaning mode | **Proposed** | 2026-12-11 |
| [ADR-084](ADR-084-region-selector-over-a-baked-image.md) | RegionSelector, named hit regions over a baked image | **Proposed** | 2026-12-11 |
| [ADR-085](ADR-085-role-gated-controls.md) | Role-gated controls compiled as one screen per role | **Proposed** | 2026-12-11 |
| [ADR-086](ADR-086-kerning-mark-filtering-and-cursive-attachment-in-the-baker.md) | Pair kerning, mark filtering sets, mark-to-ligature and cursive attachment in the baker | **Proposed** | 2026-12-11 |
| [ADR-087](ADR-087-cff-and-cff2-outlines-in-the-baker.md) | CFF and CFF2 outlines in the baker | **Proposed** | 2026-12-11 |
| [ADR-088](ADR-088-arabic-joining-hebrew-points-and-the-first-right-to-left-locale.md) | Arabic joining, Hebrew points and the first right-to-left locale | **Proposed** | 2026-12-12 |
| [ADR-089](ADR-089-line-breaking-with-uax-14-and-the-east-asian-prohibitions.md) | Line breaking with UAX #14 and the East Asian prohibitions | **Proposed** | 2026-12-12 |
| [ADR-090](ADR-090-devanagari-shaping-thai-mark-stacking-and-baked-thai-break-opportunities.md) | Devanagari shaping, Thai mark stacking and baked Thai break opportunities | **Proposed** | 2026-12-12 |
| [ADR-091](ADR-091-runtime-locale-selection-over-the-approved-set.md) | Runtime locale selection over the screen's approved set | **Proposed** | 2026-12-12 |
| [ADR-092](ADR-092-gallery-coverage-matrix-and-review-catalogue.md) | The component gallery's coverage matrix and review catalogue | **Proposed** | 2026-12-12 |
| [ADR-093](ADR-093-illustrative-infusion-controller-reference-product.md) | An illustrative infusion controller as the second reference product | **Proposed** | 2026-12-12 |
| [ADR-094](ADR-094-frame-snapshot-identity-and-the-frame-boundary.md) | Frame snapshot identity and the frame boundary | **Accepted** | 2026-12-15 |
| [ADR-054](ADR-054-text-entry-components.md) | Text entry components over baked keyboard layouts | **Proposed** (maintainer acceptance) | 2026-12-09 |
| [ADR-055](ADR-055-date-and-time-entry.md) | Date and time entry resolved per locale | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-056](ADR-056-right-to-left-layout-variant.md) | Right-to-left layout as a second compiled arrangement | **Proposed** (maintainer acceptance) | 2026-12-08 |
| [ADR-057](ADR-057-lifecycle-records-per-interaction-pattern.md) | Lifecycle records per interaction pattern | **Accepted** | 2026-12-09 |

Every number from 001 to 029 appears exactly once. A superseded decision keeps its number and its
file — the trail is only useful if the abandoned turns are still visible.

## What is not here

`ADR-002-implementation-plan.md` was retired by issue #108. It was an integration schedule for
Catch2, not an independent decision, and it shared ADR-002's number — which is what made this index
non-contiguous. Its disposition is recorded in
[`docs/governance/superseded-documents.md`](../governance/superseded-documents.md); `git log
--follow --diff-filter=D` recovers it in full.

It was not renumbered into a new decision. Doing so would have given an implementation schedule for
abandoned work the standing of an architectural decision.

## Format

Each ADR follows the same shape, from [`template.md`](template.md):

- **Title** and a status of `Proposed`, `Accepted`, `Deprecated`, or `Superseded by ADR-NNN`
- **Context** — the situation that forced a decision
- **Medical Device Considerations** — IEC 62304 lifecycle implications, risk-management
  consequences, and traceability requirements
- **Decision** — what was chosen, in enough detail to be argued with
- **Alternatives Considered** — what was rejected and why, so a rejected option is not silently
  re-proposed
- **Consequences** — positive, negative-and-accepted, and risks introduced with their mitigations
- **Implementation Notes**, **References**, **Approval**

The *Alternatives Considered* and *negative consequences* sections are the load-bearing ones. A
decision record that lists only benefits documents an advertisement rather than a decision.

## Writing a new ADR

1. Copy [`template.md`](template.md).
2. Take the next free number from the index above — currently **ADR-094**.
3. Name the file `ADR-NNN-short-description.md`, lowercase and hyphenated.
4. Add a row to the index in this file. An ADR that is not indexed does not exist.
5. If it supersedes an earlier decision, set that ADR's status to `Superseded by ADR-NNN`, link
   forward from it, and link back from the new one. Do not delete the superseded file.

## Scope limits

No ADR in this repository establishes certification, validation, production readiness, or
regulatory compliance. These records document engineering decisions and the reasoning behind them;
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
