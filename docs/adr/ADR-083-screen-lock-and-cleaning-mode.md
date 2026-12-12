# ADR-083: Screen lock and cleaning mode

## Status
Proposed

## Context
Epic #388 child E12 (#548, drafted as A2-DRAFT-E12) adds a state in which a screen takes no input but a deliberate
unlock gesture, for transport and for wiping the display. Two hazards pull against each other: a wipe that changes a
setting, and a locked screen that hides something, or that an operator takes to be unresponsive. A third follows from
the gesture: a wet cloth, a resting arm or a bouncing contact that performs it.

Questions needing a decision: what "the lock is a layer" means over the compiled screen graph of ADR-059, who holds
the locked state, whether a critical control stays operable, what stays visible, and when a gesture counts.

## Medical Device Considerations
- IEC 62366: the gestures, the hold range, the release window, the wording, the two faces and the decision that a
  critical control is locked too all need usability and clinical review. **None has been made.** Every figure below is
  a provisional engineering proposal.
- IEC 62304: suppression, the gesture, binding refusals, package validation, compile and product checks and
  no-allocation are covered by `tests/medui/`; the committed `lock-panel` and `lock-cleaning-panel` screens are
  verified by `mdux-verify-ui` in every committed theme and locale, and their scenarios are replayed.
- Risk management: records in `software_development_file/records/screen-lock.json`.
- IEC 60601-1-8: the lock is not an alarm control. No conformity to any standard is claimed.

| Failure mode | Control |
|---|---|
| A wipe changes a setting | While locked no press, key, encoder turn, text or focus event reaches a control. |
| A host forgets to bind the lock | A screen with a `ScreenLock` and nothing saying it is open is locked. |
| A host forgets the lock on a screen beneath a frame that holds it | No input call has a default lock, so leaving it out does not compile; a binding of the frame with no slot is engaged for every package it is passed with. |
| A locked screen taken to be unresponsive | The lock draws its state word, a symbol and the gesture area. |
| A cloth or arm resting on the glass unlocks | A hold unlocks only on release, inside a window that closes. |
| Several contacts unlock | A second contact ends the attempt for both. |
| A swipe unlocks | A slide follows the contact along the track, takes at least 500 ms and refuses a leap. |
| A chattering contact unlocks | A press within 300 ms of a release starts nothing and restarts the wait. |
| A press begun while locked completes after unlocking | Its release is taken by the lock. |
| A second press or key after the open lets the first release through | While anything that saw the lock may be down, every press and release of it is taken. |
| A press, repeat or confirmation begun while open completes while locked | Every gate is told the lockout and ends. |
| The lock hides an alarm or a reading | It shares pixels with nothing (`MDUX-X063`). |
| A lock is left behind by navigation | Only a product's frame or a single-screen product's screen holds one (`MDUX-X064`). |

## Decision
1. **One component** (ADR-027 D3, local extension), `ScreenLock`: `mode` (`Lock`, `Cleaning`), `unlock`
   (`HoldToUnlock`, `SlideToUnlock`), `label`, `source`, `requirement`, and `hold` under `HoldToUnlock` only
   (`MDUX-X009`, `MDUX-X007`), 1000 to 10000 ms in steps of 20 ms.
2. **The layer is an input layer, not a screen of the graph.** The issue calls the lock A7's modal layer. A layer of
   ADR-059 is opened by a navigation edge, closed by `Back`, lets a `CriticalButton` beneath it through and cannot sit
   over another layer, so it could not engage over a dialog and would not suppress what this issue asks it to. The
   lock is therefore a node with its own reserved rectangle whose *effect* is modal: while it is locked every entry
   point of the library that turns input into something takes the lock and yields nothing (`resolvePress()`,
   `resolveProductPress()`, every `KeyboardOperator` call, `HeldRepeat`, `ConfirmGate`, `QuantityEntry`,
   `LimitEntry`), and `LockGate` takes the events themselves.
3. **The host holds the state.** `LockBinding` carries `locked` per node; it is true unless the host says otherwise,
   and a screen with a lock and no binding is locked. Silence is never "open": a binding built with no slot for a
   package that holds a lock, and a default-constructed one, are engaged for every package they are passed with.
   Which packages are shown together is the host's knowledge, so the library cannot infer a frame's lock from its
   child: no input call and no gesture context has a default lock. A host passes the binding of the package that holds
   the lock to every call, and says `LockBinding::unbound()` where there is none. `render()` keeps a default, since it
   takes no input and a screen with a lock then draws locked. The component never locks and never unlocks: `LockGate` returns
   an `UnlockRequest` with the node, its `source` and `requirement`, and the host decides. A timeout or a transport
   sensor that locks is the host's. A host that engages the lock cancels what it holds (`releaseHeld()` in the
   reference host); the gates are also told through their contexts.
4. **No exception for a critical control.** A `CriticalButton` and a `ConfirmAction`, including `TriggerHalt`,
   `AcknowledgeAlarm` and `PauseAudio`, are locked with the rest: a wipe must neither halt a therapy nor silence an
   alarm. The cost is that an operator takes the unlock gesture's time first. A host that must offer a halt without
   delay opens the lock itself or provides a hardware control. **This is the decision a reviewer must accept or
   change**; it departs from the rule of ADR-059 for modal layers.
5. **Alarms stay in view.** Nothing shares pixels with a lock, so it covers no alarm region, reading, banner or
   control; they keep being drawn and flashing. Alarm audio is the host's and the lock does not touch it. Every lock
   rule is a never-cover rule in the other direction too: nothing may be drawn over the lock, popups, drawers and
   notices included; a container's own ground painted before it is the one exception. A screen holds one.
6. **On a product** (ADR-059), a lock is on the frame, or on the only screen of a product with one; never on a layer
   and never on both (`MDUX-X064`), since a `LockBinding` names one package and one of the two would stay locked. A locked lock in a binding suppresses every package that binding is passed with, which is how a
   frame's lock covers the screen and any layer.
7. **The face.** `Lock` is drawn on `Theme.Colors.Neutral`, `Cleaning` on `Theme.Colors.PrimaryAction`, each with its
   own symbol and its own word (`STR-LOCK-LOCKED`, `STR-LOCK-CLEANING`), so colour is never the only carrier
   (ADR-034); the words may not draw the same text (`MDUX-X066`). Below them the author's label and the gesture area:
   a bar that fills for a hold, a thumb on a track for a slide. Open, the node draws nothing. Locked with no text bound, `render()` refuses the
   frame (`LockTextUnbound`): a face without its words reads as a dead screen. A golden cannot pin a
   node that draws nothing while open, so `@safety_critical` is refused on it; its `requirement` traces it.
8. **A hold.** One contact on the gesture area, or the commit key, held for `hold`. `advance()` alone makes it ready,
   and the label then reads `STR-LOCK-RELEASE`. The release asks to unlock only within 2000 ms of becoming ready.
   Holding on asks nothing.
9. **A slide.** A drag that starts on the thumb, reaches the end of the track through move events and is released
   there, at least 500 ms after it began. Leaving the track, or one step longer than half the travel (or half the
   thumb, if greater), ends it. There is no keyboard path, so a screen that declares `focus_order` or
   `initial_focus` is refused (`MDUX-X065`).
10. **Held across the open.** Pointer events carry no contact identifier. While any contact that was down under the
    lock may still be down, the open screen receives no pointer press, move or release, until as many releases as
    presses have arrived. Keys are counted per code the same way, repeats included. A release or repeat of a press the
    gate never saw is taken. A pointer `Cancel` forgets the contacts, `focusLost()` the contacts and keys. A host whose
    platform can lose a release must report one of them, or input stays taken: that is the safe direction.
11. **Every doubt cancels** (as ADR-075): a second contact, `Cancel`, any other key, held down however long (no gesture
    starts until it is released, or `focusLost()` forgets it), text, encoder, wheel or focus
    event, `focusLost()`, another screen, layer, frame or locale, a transition, a clock gone back, a changed
    lock (package, node or any member of its declaration, compared by SHA-256 over all of them), and the host opening
    the lock. A press within 300 ms of a release is taken for bounce.

## Admission (ADR-026)
Contract, schema, cost, no-allocation, input, refusals, verification, locales, lifecycle record and tooling are
covered as the component inventory records. No dedicated pixel test pins it and a local extension has no vector in
the pinned corpus, so it stays `provisional`. The INTERACTION cases the issue asks for are this repository's scenarios,
not vectors of the pinned corpus.

## Consequences
- **Residual hazard.** The lock suppresses what goes through this library. A hardware key, or a host handling events
  itself, is outside it. The host passes every event to `LockGate` first.
- **Residual hazard.** The lock counts contacts from the events it is given. ADR-018's pointer events carry no contact
  identifier, so a platform that reports several fingers as one moving pointer defeats the second-contact rule; the
  slide's leap and minimum-time rules and the hold's release window are what remain.
- **Residual hazard.** After `focusLost()` a finger still down is unknown to the gate: if a new press follows and the
  old finger lifts first, its release looks like the new one's.
- **Residual hazard.** Characters a held physical key keeps sending as text after the open carry no mark and are not
  distinguished.
- **Residual hazard.** An acknowledgement or a halt takes the unlock gesture first (decision 4).
- **Residual hazard.** A determined or unlucky wipe that holds one point still for the hold and lifts within the
  window unlocks. The window and the hold are to be validated with users and the cleaning procedure.
- `render()`, `resolvePress()`, every `KeyboardOperator` call and the gate contexts gain a lock argument; a host that
  does not pass one to a screen with a lock gets a locked screen.
- The kind, `lock_mode`, `unlock_gesture` and `MDUX-X063` to `MDUX-X066` need a shared-contract change when pinned.

## Alternatives considered
- **A modal layer screen of ADR-059.** Rejected: see decision 2.
- **Unlocking when the hold elapses, as `HoldToConfirm` does.** Rejected: a cloth left on the glass would unlock.
- **Letting `CriticalButton` through.** Rejected for now: see decision 4.
- **A blocking overlay over the whole screen.** Rejected: it would cover alarms and readings.

## References
- Issue #548; `docs/parity/dictionary-extension/A2-DRAFT-E-clinical.md`
- ADR-018, ADR-034, ADR-044, ADR-058, ADR-059, ADR-060, ADR-062, ADR-072, ADR-075, ADR-082

Note (#557): ADR-091: `LockBinding::speaking()` carries the locale key, and a switch ends an unlock attempt.
