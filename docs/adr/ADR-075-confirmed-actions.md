# ADR-075: Confirmed actions

## Status
Proposed

## Context
Epic #388 child E4 (#540, drafted as A2-DRAFT-E4) adds an action that one press cannot perform. A `CriticalButton`
is one press from its action, which for some actions is not enough protection against a stray touch. Questions
needing a decision: what completes each mode, what ends an attempt, what the host may mistake for a confirmation,
what a keyboard can do, and how it is traced and verified.

## Medical Device Considerations
- IEC 62366: the hazards are accidental activation, a control left armed and then pressed by someone else, and a
  cancelled attempt read as done. Each has a rule below and a test. Whether two steps, a hold or a slide suits a given
  action, and how long a hold or an armed state should last, are product decisions that need usability and clinical
  review. None has been made here.
- IEC 62304: the gesture, the refusals and no-allocation are covered by `tests/medui/`, the rendered states by
  `verify.screen.confirm-panel` and `verify.screen.gallery-confirms`, and the replayed gestures by the
  `confirm-panel-gestures` scenario.
- Risk management: records in `software_development_file/records/confirmed-actions.json`.
- Cybersecurity: no change.
- PAR-REQ-006 is unchanged: the host executes the action and owns the audit and orderly-stop policy, which stays open
  for domain review. Nothing here establishes certification or compliance.

## Decision
1. **Local extension** (ADR-027 D3): `ConfirmAction` declares `width`, `height`, `label`, `color`, `mode`,
   `on_press` (the closed `SystemEvent` set) and `requirement`, all required. `mode` is `TwoStep`, `HoldToConfirm` or
   `SlideToConfirm`. Each mode has exactly its own members: `confirm_label` and `timeout` for `TwoStep`, `hold` for
   `HoldToConfirm`, none for `SlideToConfirm`. A missing one is `MDUX-X009`, one of another mode `MDUX-X007`. The two
   words of a `TwoStep` must differ, as keys and as drawn in every locale (`MDUX-X046`). `repeat` is refused
   (`MDUX-X011`): a confirmed action is one activation for one deliberate gesture.
2. **Provisional limits**: `hold` 1 000 to 10 000 ms and `timeout` 2 000 to 30 000 ms, both multiples of 20. The
   draft names no timeout field; it is required here rather than given a default nobody chose.
3. **A press carries no event.** `resolvePress()` returns the mode and no `SystemEvent`, so a host that only forwards
   presses performs nothing. `ConfirmGate` (`mdux.medui.confirm`) alone turns a gesture into an `ActionTrace`, which
   records the mode; a single press of a `CriticalButton` records none.
4. **What completes it.**
   - `TwoStep`: press and release arms; a second press and release on the same control, from the same input, activates.
     The second press must come at least 300 ms of injected time after the first release (`minConfirmPressGapMs`,
     provisional). A press sooner is taken for contact bounce: it disarms, starts nothing and restarts the 300 ms, so
     that chatter never arms; the next press after a quiet gap is a first press again. The same holds after a
     confirmation, so a bounce cannot leave the control armed. Keeping the attempt armed was rejected: after a
     contact that has just misbehaved, a later single press would confirm.
   - `HoldToConfirm`: `hold` of injected time after the press, with the press still down. Only `advance()` confirms
     it, so a host hands over its input before time advances, and a release in the same frame cancels.
   - `SlideToConfirm`: a drag that starts on the thumb and reaches the end of the track. A press anywhere else on the
     control is not a press of it.
5. **Every doubt cancels, and a cancelled attempt is traced as nothing.** An attempt starts only on a control of the
   shown screen, the open modal layer or the product's frame, as the host names them in `ConfirmContext`; under a layer
   the screen's and the frame's critical controls stay operable (ADR-059). The pointer leaving the control, between
   the two presses of a pointer `TwoStep` as much as during a press (a touch screen reports no movement without
   contact, and a touch elsewhere is a press elsewhere; for a keyboard attempt the equivalent is its focus leaving,
   and pointer movement is ignored), a release
   short of completion, a press elsewhere, `Cancel`, `Back`, a cancelled pointer, a dropped batch, focus lost or moved,
   another screen, a modal layer opened or closed, a page turned, a running transition, a disabled control, injected
   time going backwards, and for an armed control its `timeout`. The control declared otherwise
   (mode, action, times, place or direction) is a doubt too: every call takes the package of the attempt's control and
   compares the declaration, so a call that brings another package cancels.
6. **Time is injected** (ADR-058, ADR-020). The runtime reads no clock, so a scenario replays every mode.
7. **Keyboard and encoder.** `TwoStep` takes two presses of the commit key and `HoldToConfirm` takes it held; a
   host drops its auto-repeat. A second press from the other input arms again rather than confirming. A
   `SlideToConfirm` has no keyboard path: it is not a focus stop, and a screen that declares `focus_order` or
   `initial_focus` is refused one (`MDUX-X047`), rather than being given a different gesture under the same name.
8. **Placement.** As a `CriticalButton`: it may be on a product's frame screen or a modal layer, it takes no
   transition on its screen (`MDUX-X037`), nothing may cover it, and it is not placed on a page, step or drawer
   (`MDUX-X039`). It meets the critical touch minima (`MDUX-X015`); a slide's target is its thumb.
9. **Visible state.** Armed, held or dragged, the control gains an inner outline; a `TwoStep` changes its word, and a
   hold and a slide show a bar or thumb at the elapsed fraction. Its word is drawn over the bar or track and never
   under it. The vertex cost is fixed (`mdux.medui.cost`).
10. **Verification.** `mdux-verify-ui` renders each control unarmed, armed, and held or dragged at the start, middle
    and end, checks the words of each, and refuses a state that draws outside its node or like another state
    (`VUI023`). No golden pins a text key, since the word changes once armed.

## Alternatives Considered
- **A flag on `CriticalButton`.** Rejected: a screen would then read the same while its protection differed, and a
  host forwarding presses would perform it at once.
- **A dialog in two steps.** `Dialog` (ADR-061) exists for a question; it covers what lies beneath it, which an action
  needed at once cannot.
- **A keyboard equivalent for the slide, such as a hold.** Rejected: it is another mode, and the author can declare it.
- **A default timeout.** Rejected: how long a control stays armed is the product's decision.

## Consequences
- Positive: one stray press, one dropped release and one lost window can no longer perform these actions through
  `ConfirmGate`.
- Negative: a host must hand the gate its input and its time, and tell it of focus loss. A host that stops calling it
  while a control is held, and then resumes without delivering the release or cancelling, can complete a hold nobody
  held; the reference gallery releases a panel it leaves.
- The 300 ms gap is measured on the time the host passes in, not on the contact's own timestamps: a host that stalls
  between delivering two bounced presses can let them through. The figure needs usability and device review.
- A `SlideToConfirm` screen cannot be operated without a pointer; a product needing both uses another mode.
- A `ConfirmAction` on a modal layer needs a host that works the layer's controls with a gate; the reference gallery's
  layers hold none.

## References
- [A2-DRAFT-E4](../parity/dictionary-extension/A2-DRAFT-E-clinical.md)
- ADR-018, ADR-020, ADR-027, ADR-044, ADR-058, ADR-059, ADR-060
