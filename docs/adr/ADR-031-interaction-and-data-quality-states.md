# ADR-031: Interaction states and data-quality states as closed sets drawn over a node

## Status
**Proposed** (maintainer acceptance). Epic #388 child A5, issue #399.

## Context

A `Button` could not look disabled or pressed, and a `NumericDisplay` drew a frozen, invalid or
saturated value exactly as it drew a live one. For a monitor that is a use-related hazard rather than
polish: a stale number read as current, and a disabled critical control read as available. The
component inventory ([ADR-026](ADR-026-component-admission-criteria.md) AC-07) records the gap against
ten components and names this child as the one that closes it.

Three constraints from earlier decisions shape the answer:

- **The runtime has no clock and no freshness policy.** Whether a value is stale depends on when it
  was acquired and on a limit the device was validated against. Neither is in a compiled screen.
- **A state must not be a colour alone.** A colour-blind operator, a monochrome panel and a
  photocopied screenshot all lose it, and AC-07 says so.
- **A frame is whole or absent** ([ADR-011](ADR-011-deterministic-medui-compile-boundary.md)): a
  half-drawn frame on a medical display looks like a reading.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The hazards this
  decision introduces or controls are recorded prospectively in decision 7. They carry no severity,
  probability or acceptability; a manufacturer integrating MduX assesses them in its own device
  context.
- **`IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`.** Reading
  a disabled critical control as enabled, and a stale value as live, are use-related hazards. The
  marks are chosen so that neither depends on colour, and this ADR makes no claim that they are
  *sufficient*: that is a summative-evaluation finding no test here can supply.
- **`IEC 62304:2006 §5.3 Software architectural design`.** `StateBinding` and the overlay pass are
  governed code in `MduXCore`: std-only, `noexcept`, allocation-free (a `noheap` scenario holds it).
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Two closed sets, with stable numeric positions.** `InteractionState` (`Enabled`, `Disabled`,
   `Focused`, `Pressed`, `Selected`, `Invalid`) applies to a `Button`, `CriticalButton`,
   `TextInput` or, since #449, a choice control ([ADR-037](ADR-037-binary-and-exclusive-choice.md)), or, since #450, a range control
   ([ADR-038](ADR-038-range-controls-over-a-baked-unit-table.md)). `DataQuality` (`Valid`, `Stale`, `Invalid`, `OutOfRange`) applies to a
   `NumericDisplay`, `Clock`, `StatusIndicator`, `SignalTrace` or `VulkanViewport`. A member is only
   ever appended, because a host stores the number.
2. **The host supplies the state; the runtime never infers it.** `StateSlot` carries a node id and two
   raw bytes. In particular **staleness is not derived from time**: the host owns the acquisition time,
   the freshness limit and the decision, and this is only how the decision reaches the display. The
   consequence is stated rather than hidden: a host that never says `Stale` shows every value as live.
   **Amended by [ADR-063](ADR-063-stated-data-quality.md)**: a screen may require every bound value to state a
   member, and then an absent one is refused rather than read as `Valid`.
3. **Raw bytes, refused when outside the set.** A value past either set is `UnknownInteractionState`
   or `UnknownDataQuality` at `create()` and again at `render()`; never clamped, wrapped or drawn as
   the nearest member. An enum in the slot would have made the case unrepresentable and so untestable.
4. **Drawn over the node, from theme tokens, at the node's own place in the stacking order.** Each
   non-default state's marks are recorded immediately after the node they qualify and before the next
   node, resolved through the `ThemeBinding` (A4): `Neutral`, `PrimaryAction`, `Fault` and `Alert`. No new
   token was needed. A later node therefore still covers an earlier node's marks where the two overlap.
   A node whose state is `Enabled` and `Valid` is byte-identical to a frame with no binding (a test holds
   it), and every mark, diagonal strokes included, lies inside its node.
   A mark in the very colour of the face it qualifies is invisible (a `Focused` outline on a
   `PrimaryAction` button, an `Invalid` outline on a `Fault` one), so a mark whose preferred token does
   not differ from every colour the face can take by a clear luminance margin is drawn in the more
   contrasting of the `Title` and `TopbarBackground` tokens. The shape still carries the state; this
   keeps it readable. The check is on the face's *token*, so it does not see a face partly covered by
   content, and a luminance margin is not a contrast-ratio claim: workstream G owns that.
   If no candidate stands clear of the face - a theme whose colours are all alike - the state is
   `StateNotLegible` and the frame is refused, rather than drawing a mark nobody can see. For a node
   with no face of its own (`Clock`, `VulkanViewport`) the face is every earlier `Panel` containing it.
   **Amended by #455**, which the rendered state matrix of decision 8 forced. The face is what the frame
   actually draws: a `StatusIndicator` is judged against the colour of the state it is *showing*, not
   against all of its colours at once - that left no token clear of every one and refused the whole
   frame - and a deferred one as a faceless node; a `NumericDisplay` or `SignalTrace` with nothing bound
   fills its rectangle opaquely in its own token, and is judged against that token, not against the
   ground the field hides. Before, an `OutOfRange` mark on such a field was invisible under the dark
   theme.
   **Not covered**: colours the *host* supplies at run time - a viewport's waterfall ramp, a trace's
   stroke - are not known here, so a uniform ramp in a mark's own colour can still hide that mark.
   This is a heuristic over *tokens*, not a measurement of pixels, and it stops there on purpose. It
   does not composite a translucent field with the panel under it, and does not consider an earlier node
   other than a `Panel` that happens to lie behind a faceless one. Each of those can still leave a mark of the wrong colour for one combination
   of tokens. The shapes (strike-throughs, bands, diagonals) are what carry a state when colour fails,
   and a rendered-pixel contrast check against the real composited frame belongs to workstream G; it
   is not claimed here.
5. **Every non-default state has a shape as well as a tint.** `Disabled` is dimmed *and* struck through;
   `Invalid` data is struck through with a cross; `Stale` is dimmed under an outline; `OutOfRange` has a
   heavy outline and a bar across the top; `Focused`, `Pressed`, `Selected` and `Invalid` control states
   differ in outline weight and in a bar on a different edge. A test requires the marks of every pair of
   members of a set to differ.
6. **A mark that cannot be drawn refuses the frame.** A node under twelve pixels either way - the heavy
   band on both sides and four pixels of content between, so the light and heavy outlines are never
   clamped to the same width and the content is never wholly covered - is `StateNodeTooSmall`; marks beyond the screen's declared budget are `BudgetExhausted`; both roll the
   list back. A state silently not shown is the failure this decision exists to prevent. Because the
   budget is the recipe author's, adding states to a screen is a budget review, as adding a node is.
7. **Hazards recorded prospectively** (not `Hazard` records; see the Risk Management File):
   - `HAZ-STATE-001` a stale value read as live - because the host did not establish staleness, or
     established it against the wrong limit. Control: the rule is the host's and is documented as such;
     the marks make a `Stale` value unmistakable once set.
   - `HAZ-STATE-002` a disabled control, above all a `CriticalButton`, read as enabled - because the host
     did not set `Disabled`, or because the marks were not noticed. Control: a shape cue, not only a tint.
     **Open**: `Disabled` does not stop a press resolving; the host must also withhold the action.
   - `HAZ-STATE-003` an invalid or out-of-range value read as a reading. Control: struck-through or
     alert-framed, never a quiet tint.
   - `HAZ-STATE-004` a state of the wrong node drawn - a slot renamed after binding. Control:
     `SlotRetargeted`.
   - `HAZ-STATE-005` the marks hiding the value they qualify. Control: marks are bands and diagonals over
     the node, and the scrim of `Stale` and `Disabled` is translucent; a legibility measurement belongs
     to the contrast checks of workstream G, which do not exist yet. **Open.**

8. **A state is reachable from a scenario and checked on rendered frames** (#455). Neither route adds
   a state policy to the runtime: both play the host and fill `StateSlot`s.
   - **Scenario.** `interaction <node> <InteractionState>` and `quality <node> <DataQuality>` take
     effect with the batch the next `advance` consumes and persist until changed. A member outside the
     set, a node the screen does not carry, or a node of a kind that cannot hold that state, is refused
     by the compiler. `expect frame decorated <N>` counts the marked nodes.
   - **State matrix.** `mdux-verify-ui` renders every stateful node of a screen in every non-default
     state, per approved locale (a `StatusIndicator` once with no state shown and once per state it can
     show), and owes `StateMarkPresent` (the node differs in luminance from itself unmarked),
     `StateMarkContained` (no pixel outside the node changes), `StateMarkDistinct` (no two states of the
     node look alike in luminance) and, once per scope, `StateWorstCaseBudget` (every stateful node
     marked at once, each with its costliest mark, fits the declared budget). They report under local
     profiles (`mdux.local/state-*`, version 1) and have no shared MedUI equivalent.
   - **Checks that say nothing under a mark** are listed, not skipped silently: `Bounds`, `ColorHash`,
     `InkContainment`, `LocalizedTextPresence` and `RegionPainted` appear with their reason under
     `notMeaningfulUnderState` in `verification.json` and `scenario-verification.json`.
   - **Goldens.** `states.json` in each screen bundle records, per theme (the governed palette and every
     approved theme), node and state, what the mark adds to the draw list: counts, extent, colours and a
     digest. It is taken from the draw list, not from pixels, so it byte-compares on every toolchain
     ([ADR-014](ADR-014-rendered-truth-verification.md) decision 4 keeps measurements out of committed
     evidence). It does not vary by locale: a mark is geometry over the node, not text.
   - **Limits.** `StateMarkDistinct` proves a difference in luminance, not in shape; shape is held by the
     scenarios of `tests/medui/StateTests.cpp` and by the goldens. The worst-case budget is measured over
     the verifier's static content, so it says nothing about the headroom left when live readings, traces
     or a long field value are also drawn. The runtime cannot produce an uncontained mark, so
     `StateMarkContained` is seen to fail only on hand-painted frames.

## Alternatives Considered

- **A state per component compiled into the artifact.** Rejected: the state changes every frame and a
  compiled value would be the state at review, not at use. The *vocabulary* is closed at compile time;
  the selection is the host's.
- **Inferring staleness from a timestamp in the slot.** Rejected as above: it puts a policy in a governed
  module that no reviewer approved, and a timestamp needs a clock this runtime does not have.
- **Flag bits** (disabled | pressed). Rejected: it makes contradictory states expressible and every
  appearance a combination to verify.
- **Per-component appearance tables.** Rejected for now: the same few marks serve eight components, and
  duplicating them eight times would let them drift apart. The cost is that a component with unusual
  needs (a gauge) will want its own, which a later child can add behind the same binding.
- **New theme tokens for each state.** Rejected: the four existing tokens suffice and a larger governed
  vocabulary multiplies every theme package.

## Consequences

### Positive
- A stale, invalid or out-of-range value, and a disabled or pressed control, can be drawn, and cannot
  look like their opposite from colour alone.
- The default is unchanged byte for byte: a frame with no state is the frame it was.
- Since #455 a state is part of the evidence: a committed scenario drives the reference screen through
  them, and a screen whose mark cannot be seen or does not fit fails its bake.

### Negative
- Every screen bundle carries `states.json`, and `verification.json` grows with the matrix: the
  reference screen owes several hundred state obligations and its verification takes seconds longer.
- The per-state goldens are draw-list goldens. A renderer fault that drew a correct list wrongly is the
  rendered checks' to catch, and they judge luminance and containment, not exact pixels.
- `StatusIndicator` is still told apart by tint until a locale is bound; its own states are not this
  decision's, so its AC-07 stays partial.
- A state is drawn on a node whether or not the node drew content. A `Clock` with no time, or a
  `StatusIndicator` or `VulkanViewport` with nothing bound, is deferred and draws nothing, and a state
  the host sets on it is still shown: the host said the datum is stale or invalid, and silently dropping
  that to avoid a mark over an empty box would hide a state it explicitly supplied. The cost is a mark
  where nothing else is drawn, which is the honest picture of a value that is flagged and absent.
- A state is applied after a node is drawn, so a marked node costs more than its unmarked self and the
  screen's budget must carry it.

### Risks
- A host that never calls with `Stale` or `Disabled` is indistinguishable from one that has no such state.
  Mitigation: the hazards above, and the host's own verification against its freshness rule.

## Implementation Notes

`InteractionState`, `DataQuality`, `StateSlot` and `StateBinding` are in `mdux.medui.screen`; `render()`
gained a trailing `const StateBinding& states = {}`. The overlay is `StateMarks` in `src/medui/Screen.cpp`.
Scenarios: `tests/medui/StateTests.cpp` and the `noheap` case in `tests/medui/ScreenNoHeapTests.cpp`.
Since #455: the checks are in `mdux.verify`, the matrix and the goldens in `tools/verify/`, the scenario
steps in `mdux.medui.scenario` and `tools/scenario/`, and the committed scenario is
`recipes/scenario/endoscope-monitor-states/states.scenario`.

## References
- [ADR-011](ADR-011-deterministic-medui-compile-boundary.md), [ADR-026](ADR-026-component-admission-criteria.md),
  [ADR-029](ADR-029-draw-primitives-by-tessellation.md), [ADR-030](ADR-030-theme-tokens-and-baked-themes.md)
- Epic #388, issue #399

## Approval
- **Decision Date**: 2026-12-06 (proposed)
- **Approved By**: pending maintainer review
