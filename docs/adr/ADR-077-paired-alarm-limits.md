# ADR-077: Paired alarm limits

## Status
Proposed

## Context
Epic #388 child E6 (#542, drafted as A2-DRAFT-E6) adds the editing of a low and a high alarm limit together.
`RangeSlider` (ADR-038) already draws two thumbs on one grid, but it applies each press at once, and its press names
a value a host can apply directly. A limit set wrongly silences or floods an alarm. Questions needing a decision: what
pair is refused, what an edit that meets the other limit does, how a change is applied, and what ends an edit.

## Medical Device Considerations
- IEC 62366: the failure modes considered are below. The layout, wording, thumb forms, timing and whether a slider
  grid suits a given limit need usability and clinical review. None has been made here.
- IEC 62304: bindings, refusals, interruptions and no-allocation are covered by `tests/medui/`, the rendered states by
  `verify.screen.limit-panel` and `verify.screen.gallery-limits`, and replayed edits by the `limit-panel-pointer` and
  `limit-panel-keys` scenarios.
- Risk management: records in `software_development_file/records/paired-limit-editor.json`.
- Cybersecurity: no change. Who may change a limit is the device's access control.
- IEC 60601-1-8 §6.6 is the corpus pointer this relates to. Its text is not reproduced (ADR-006) and no conformity is
  claimed. Limit values, their defaults and their ranges are a manufacturer's; the committed screens use
  demonstration figures.

| Failure mode | Control |
|---|---|
| Limits set inverted or equal | A pair that is not strictly ordered is refused at binding. |
| One limit pushed or clamped by an edit of the other | An edit that would meet or cross the partner is refused and shown as refused; the partner is never written. |
| A value off the grid or out of range applied | Refused at binding. Nothing is rounded. |
| Limit changed by a touch in passing | A change is a proposal until a separate confirm, at least 300 ms later. |
| Old and new value confused | The value in force stays labelled beside its track; the proposal has its own row with the limit's name. |
| Confirmed by bounce, a stale edit or a later operator | The gap, the cancellations and the idle timeout of decision 6. |
| A host applies a pressed value without the confirmation | A press carries no value and no source. |

## Decision
1. **Local extension** (ADR-027 D3): `LimitEditor` declares `width`, `height`, `low_source`, `high_source`,
   `requirement`, `min`, `max`, `step`, `unit` and `color`. The range, step and unit follow ADR-038 and are
   range-inconsistent (`MDUX-X007`) when they do not describe a grid, or when both sources are one.
2. **Strictly ordered.** The host binds `{low, high}` per node. `low >= high`, a value off the grid or outside the
   range refuses the binding. There is no minimum separation beyond one step; a product needing one checks it itself.
3. **A payload of its own** (`LimitSpec`), not a new `RangeKind`. The geometry, grid and keys reuse the range
   controls', but a host that applies `RangeSlider` presses at once cannot apply these: a `LimitPress` names the part
   and the track position, and `PressAction` has neither `source` nor `value`.
4. **Staged, then confirmed.** A press or drag on a track, or `Enter` on a focused limit, opens an edit of one limit.
   Only `LimitEntry` (`mdux.medui.limits`) yields a `LimitCommit`, which names the node, `source`, `requirement`,
   unit, side, new value, previous value and the unchanged partner. Confirm needs a press down and up on it, or a
   second `Enter`, no sooner than `minLimitConfirmGapMs` (300 ms, provisional) after the proposal last changed; a
   sooner one restarts the gap. Confirming the value in force closes the edit and commits nothing. There is no
   `confirm:` field: no variant applies an edit directly.
5. **Refuse, never push.** A dragged value that would meet or cross the partner sets the proposal back to the value in
   force and shows the refusal's word and an outlined mark; a stepped one keeps the proposal before the step. Neither
   can be confirmed until a valid value is proposed.
6. **An edit starts only on an editor on display** and bound: its package is the shown screen, no modal layer is open
   and nothing is moving, and a commit key must have gone down under the same conditions. A press that will open an
   edit holds what a live edit holds (declaration, screen, locale, both limits) and is dropped by the same changes. **Every doubt cancels** and
   changes neither limit: cancel, `Back`, a cancelled pointer, a dropped batch, a drag released off its track, focus
   moved to another control or to the other limit, focus lost by a keyboard edit, the editor declared otherwise (range,
   unit, source), a press elsewhere, another screen or locale, a modal layer, a running transition, a disabled control,
   injected time going backwards, `limitIdleTimeoutMs` (60 s, provisional) without input, and either bound limit
   changing or being unbound. A pointer edit holds no keyboard focus, so an empty focus ends only an edit the keyboard
   held and the pointer has not since taken over, as in ADR-076; a host that loses its input calls `cancel()`. Every
   call takes the shown screen, and the declaration is compared on each.
7. **Drawing.** The high limit is the upper band and the low one the lower, each with its word, its value in force and
   its own track. The thumb of a value in force is filled and a proposed one is an outline; the edited band is
   outlined, so the side being edited does not rest on a word alone. Cancel and Confirm are shown while an edit is
   open, Confirm only when the proposal differs and is not refused. Colour carries no state (ADR-034).
8. **Words.** Seven package keys (`STR-LIMIT-LOW`, `-HIGH`, `-NEW-LOW`, `-NEW-HIGH`, `-CROSSED`, `-CANCEL`,
   `-CONFIRM`), required in every approved locale and pairwise different as drawn (`MDUX-X052`).
9. **Placement.** As `QuantityInput`: not on a page, step, drawer or dialog (`MDUX-X039`), nor on a product's frame
   screen or a modal layer (`MDUX-X053`), and nothing may cover it. Each part is a touch target. The layout is not
   mirrored right to left. Data quality is excluded (it is a setting, not a measurement); interaction states apply.
10. **Keyboard and encoder.** Two focus stops, low then high. Up and right raise, down and left lower, Home and End
    propose the ends, an encoder steps by detent.
11. **Verification.** `mdux-verify-ui` renders each limit at rest, edited, at each end of its range against the other,
    and refused, in every locale. Scenarios gain `bind <node> <low> <high>`, `expect value`, `expect commit` with
    `low` or `high`, and `expect entry` stages.

## Alternatives Considered
- **A `RangeSlider` field that forbids crossing.** Rejected: it keeps immediate application and a value in the press.
- **Pushing the partner along.** Rejected by the issue: it changes a limit nobody touched.
- **Clamping beside the partner.** Rejected: it proposes a value nobody chose.
- **Editing both limits and confirming once.** Rejected: one confirmation would cover two changes.
- **Two `QuantityInput`s.** Rejected: neither could refuse a value against the other.

## Consequences
- Positive: through `LimitEntry`, one limit changes at a time, only after a second action, and never past the other.
- Negative: a host must hand over its input, time, focus loss and the limits in force. Applying the commit, auditing
  it, restricting who may make it and checking it again in the device remain the host's.
- Moving both limits past each other takes two confirmed edits, in an order that keeps the pair valid.
- A grid with more steps than the track has pixels is refused, so a wide fine range needs a wide editor.
- A horizontal `RangeSlider` draws its low thumb on the upper half (ADR-038); this component draws high on top. The
  existing record REQ-IP-RANGE-04 words that placement differently; neither is changed here.
- The 300 ms gap and 60 s timeout are provisional and unvalidated.

## References
- [A2-DRAFT-E6](../parity/dictionary-extension/A2-DRAFT-E-clinical.md)
- ADR-018, ADR-027, ADR-034, ADR-038, ADR-058, ADR-060, ADR-062, ADR-064, ADR-075, ADR-076
- [`docs/iec60601-1-8/03-alarm-systems.md`](../iec60601-1-8/03-alarm-systems.md) §6.6
