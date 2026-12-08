# ADR-045: Scalar indicators and zone bands

## Status
**Proposed** (maintainer acceptance). Epic #388 child C3, issue #490.

## Context

A2-DRAFT-C3 proposes `ProgressBar`, `Bar`, `ArcGauge`, `Scale` and `ActivityIndicator`: a quantity
shown by position against a declared range, with optional tinted `zones`. A position read at a glance
invites two errors: reading an unknown value as a low one, and reading a band's tint as the state of
the value.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The failure modes this
  decision introduces are listed in decision 8 as `HAZ-SCA-001` to `HAZ-SCA-004` and pointed at from
  the risk management file.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Nothing here was evaluated with users; the sizes and limits are provisional.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: no allocation,
  and no floating-point input; angles come from an integer sine table, not from a libm.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Values are fixed-point integers**, as ADR-038: `min`, `max`, steps and zone limits share one
   number of fraction digits, and the host binds a `ScalarSlot`. A non-finite value cannot be written
   or bound.
2. **Outside the range is refused, never saturated** (`ScalarOutOfRange`). ADR-026 AC-05 permits
   saturating a sample against a display range; this is a quantity against its declared range.
3. **No value is not the minimum.** Unbound, a component draws its frame and zones and neither fill
   nor marker. A bound minimum draws the marker at the low end.
4. **A zone band is an annotation of the range, not a state of the value.** Zones are half-open,
   inside `[min, max]` and disjoint (`MDUX-X012` if they share any part), at most 8 (`MDUX-X013`).
   Each is told apart by where it stands and by a stroke at each limit in the component's own colour,
   so none is carried by tint alone (ADR-034). The fill and marker keep the component's colour in
   every zone: nothing changes when the value enters one. A meaning for a band - an alarm, a limit -
   is the alarm system's, which does not exist (#388).
5. **The non-colour carrier of each component** is position: the length of a bar's fill, the angle of
   an arc's fill and needle, where a tick and its number stand. The `ActivityIndicator` carries no
   value; it is a three-quarter ring and stays still until A9 gives animation a policy.
6. **Everything but the value is placed at build time.** Tick lines, number boxes and zone limits are
   compiled into the screen, and `ScreenPackage::validate()` re-derives each tick from the scale's
   own numbers. At most 101 ticks (`MDUX-X013`); numbers that collide or leave the node are
   `MEDUI-E050`, and a node too small to hold the component or to show a zone is `MEDUI-E051`.
7. **What a screen records is bounded**: `scalarCost()`, `scaleCost()` and `activityCost` state the
   worst case of each, whatever the value.
8. **Failure modes recorded.**

| Id | Failure | Control | Open |
|---|---|---|---|
| `HAZ-SCA-001` | No data read as a low value | No fill and no marker without a value; refusal outside the range | A frame with no marker must still be learnt to mean "no value"; data-quality states are the host's |
| `HAZ-SCA-002` | A fill or needle not where the value is | `mdux-verify-ui` renders minimum, middle and maximum and compares pixels (`VUI015`) | Three positions, not every value; resolution is one pixel of the track |
| `HAZ-SCA-003` | A zone band read as an alarm state or as the current value | Static, bounded by strokes, never recolours the fill | The tints are the author's, and `Fault` is available to a band |
| `HAZ-SCA-004` | A scale beside a bar that does not line up with it | Ticks re-derived from values; the committed screen shows the alignment | Alignment of two nodes is the author's: nothing checks it |

9. **Local extensions**, until the contract defines them (ADR-027 D3, A2-DRAFT-C3): the five
   components, `MDUX-X012`, `MDUX-X013` and the extended texts of `MDUX-X007` and `MDUX-X009`. Beyond
   the draft, a `Radial` scale requires `start_angle` and `sweep_angle`, and a `Linear` one accepts
   `orientation`. `ProgressBar`, `Bar` and `ArcGauge` take the data-quality states of ADR-031; none of
   the five takes an interaction state.

## Consequences

- `render()` takes a `ScalarBinding`, and `NodePayload` gains three alternatives.
- A node with zones has no single tint, so it takes no `ColorHash` golden; its bands are checked by
  `VUI015` instead.
- A numbered `Scale` draws text, so its screen declares contrast minima and an approved text package,
  and `mdux-verify-ui` refuses a number painted over or below the minimum (`VUI013`).
  A labelled linear axis is inset further than a bar's track: an author who wants them to line up
  makes the scale wider than the bar by that room, as `scalar-panel` does.
- A scalar indicator's data-quality mark is chosen against what lies beneath it, as for a live trace:
  almost all of the node is ground.

## Alternatives considered

- **Saturating at the ends.** Rejected: a saturated bar is indistinguishable from a true maximum.
- **Recolouring the fill by zone.** Rejected: it would make colour the only carrier of a state the
  device never declared.
- **Labels formatted on the device.** Rejected: every number is known when the screen is compiled.
- **Computing positions with floating point and libm.** Rejected: committed ticks must be identical on
  every toolchain.

## Scope limits

No ADR in this repository establishes certification, validation, production readiness, or
regulatory compliance. These records document engineering decisions and the reasoning behind them;
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
