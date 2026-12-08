# ADR-044: Button families and hold-to-repeat

## Status
**Proposed** (maintainer acceptance). Epic #388 child B4, issue #487.

## Context

A symbol button, a key matrix and a control that repeats while held are variations of `Button`.
A2-DRAFT-B4 proposes `IconButton`, `ButtonGroup` and a `repeat` property. The first two raise how a
control is identified; the third lets one gesture produce many activations, which ADR-018 had
deliberately left out.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The failure modes this
  decision introduces are listed in decision 8 as `HAZ-BTN-001` to `HAZ-BTN-004` and pointed at from
  the risk management file.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Nothing here was evaluated with users; the repeat bounds are provisional usability values.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: no allocation
  and no clock of its own; the held state is a value the caller owns and advances with injected time.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **An `IconButton` always carries words.** `label` is required, so no control is identified by a
   glyph alone. `label_placement` is `Below` or `End`; `End` is the logical end of the line and is the
   right-hand side until a direction behaviour exists (F5). A directional symbol is recorded as such
   and not mirrored yet.
2. **The symbol size follows from the node.** The compiler takes the largest baked size of `icon` that
   leaves room for the label under the chosen placement (`MDUX-X004` if none does), and copies its
   rectangles into the screen as `Icon` does (ADR-036).
3. **A `ButtonGroup` is a full matrix.** `labels` row by row and `columns`; at most 32 keys
   (`MDUX-X005`), no two keys reading the same in a locale (`MDUX-X006`), the key count a multiple of
   `columns` (`MDUX-X007`), each cell at least 24px high (`MEDUI-E051`). Keys never wrap or reflow. A
   press resolves to the node and the key index, and each key is a keyboard stop.
4. **Repetition is declared or it does not happen.** `Button`, `IconButton` and `Stepper` take
   `repeat: None` or `Repeat`; `Repeat` requires `repeat_delay` and `repeat_interval` (`MDUX-X009`),
   and a duration without `Repeat` is refused. The delay is 250 ms to 10 s and the interval 100 ms to
   10 s (`MDUX-X007`). These bounds are provisional: no usability evidence supports them.
5. **Never on a safety control.** `repeat` on a `CriticalButton`, and `Repeat` on any
   `@safety_critical` node, are refused (`MDUX-X011`). A key of a `ButtonGroup` does not repeat.
6. **Time is injected.** `HeldRepeat` activates at the press, once after the delay, then once per
   interval, from the milliseconds the caller passes (ADR-018, ADR-020), so a replay reproduces it.
   One call yields at most one activation, and the next is counted from the call that made it: two
   repeats are never closer than the interval, so a stalled or late host produces no burst. A host
   whose calls do not fall on the deadlines therefore repeats slightly slower than authored. Release, cancel, the pointer leaving the pressed part, the control
   becoming ineligible, and time running backwards each end the hold; none of them resumes it.
7. **Pointer hold only.** ADR-018 leaves host key repeat to the platform and A8 owns the keyboard
   policy. A held `Enter` activates once, as before.
8. **Failure modes recorded.**

| Id | Failure | Control | Open |
|---|---|---|---|
| `HAZ-BTN-001` | A symbol read as another action | A label is required and checked on the rendered frame | Symbol and label agreement is a design review |
| `HAZ-BTN-002` | The wrong key of a matrix pressed | Fixed matrix, release over the armed key, two keys that read the same refused | No minimum width or gap from usability evidence |
| `HAZ-BTN-003` | A value stepped far past the intent by a held control | Declared per control, bounded interval, one activation per call, ends on leave and release, never on a safety control | A `Stepper` with `wrap: Wrap` may repeat past its end and round; the author's choice |
| `HAZ-BTN-004` | Repetition continuing after the finger has left | Ends on release, cancel, move off the part, ineligibility | A host that never reports the release keeps repeating |

9. **Local extensions.** The two components, the three `repeat` fields, `MDUX-X011` and the extended
   texts of `MDUX-X005` to `MDUX-X007` and `MDUX-X009` are local until the contract defines them
   (ADR-027 D3, A2-DRAFT-B4). The five interaction states of ADR-031 apply; data quality does not.

## Consequences

- `PressAction` carries the control's `HoldRepeat`; a host that wants repetition passes the action to
  a `HeldRepeat` and calls `advance()` with its time. A host that ignores it gets single presses.
- `NodePayload` gains two alternatives and `ButtonSpec` and `RangeSpec` a member.
- The press, delay, interval, release, cancellation and leaving sequences are a committed replay over
  injected time (`generated/scenario/button-panel-repeat/`, the `wait` directive of ADR-020).
- A golden on an `IconButton`, `Checkbox` or `ToggleButton` no longer expects a `textKey` of the node:
  its words occupy part of it and are checked as words.

## Alternatives considered

- **A symbol-only button with an accessible name.** Rejected: there is no assistive technology to read
  the name, and the operator would see only the glyph.
- **Catching up missed repeats.** Rejected: a stalled frame would apply a burst of steps.
- **Resuming when the pointer returns.** Rejected: a repeat should start with a deliberate press.
- **Repeat as a default on `Stepper`.** Rejected: one touch must stay one step unless authored.

## Scope limits

No ADR in this repository establishes certification, validation, production readiness, or
regulatory compliance. These records document engineering decisions and the reasoning behind them;
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
