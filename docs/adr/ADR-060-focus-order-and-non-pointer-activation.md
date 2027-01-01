# ADR-060: Focus order and non-pointer activation

- **Status:** Proposed (maintainer acceptance)
- **Date:** 2026-12-10
- **Issue:** #530 (epic #388, child A8)
- **Amends:** [ADR-018](ADR-018-bounded-input-and-update-order.md) clause 1 and its keyboard amendment

## Context

The keyboard amendment of ADR-018 (#429) visits focusable nodes in compiled node order, a side effect of
source order that no one chose or reviewed. A device driven by a rotary encoder or a directional keypad could
not be built: the vocabulary had neither, and ADR-018 clause 1 deferred wheel steps, gestures and the repeat
policy by name. ADR-059 left swipe recognition and the confinement of focus to a modal layer to this record.

## Decision

### 1. The vocabulary (amends ADR-018 clause 1)

| Addition | Members | Meaning |
|---|---|---|
| `RotaryEvent` | `kind` ∈ {`Turn`, `PushTurn`}, signed `detents` | an encoder turned, or turned while pushed |
| `WheelEvent` | `axis` ∈ {`Horizontal`, `Vertical`}, signed `steps` | a scroll wheel, for a pager only |
| `KeyCode` | `DirectionUp`, `DirectionDown`, `DirectionLeft`, `DirectionRight`, `Back`, `FocusGroupNext`, `FocusGroupPrev` | non-text keys |
| `TextEvent` | `repeat` | the platform generated the scalar from a held key |

Each enumeration keeps `Unspecified` as its zero value, with `toWire`/`fromWire` under ADR-018's rule. An
encoder's push is `Commit`. `Space` still activates nothing.

### 2. The focus order is authored and compiled; compiled node order stays the default

A screen declares `focus_order:` as a list of node ids, or a list of non-empty lists, each a group, and may
declare `initial_focus:`. The compiler refuses a value of the wrong shape (`MDUX-X026`), a listed node that
cannot take focus (`X027`), a node listed twice (`X028`), a focusable node left out (`X029`), a listed node
no pointer reaches (`X030`) and an initial focus that is not a stop (`X031`).

A screen declaring no order keeps compiled node order as one group. That default is kept because the
committed screens were reviewed with it, because it is deterministic and in the artifact, and because making
the member mandatory would change every screen without adding a reviewed choice. A screen whose reading order
differs from its source order declares one.

Traversal stays inside a group and wraps; `FocusGroupNext`/`FocusGroupPrev`, or a pushed turn, cross to
the next group's first stop. Nothing is focused at start unless `initial_focus:` says so.

### 3. Directions follow a compiled neighbour table

The compiler measures, per stop and per part, the stop to be reached up, down, left and right, for the
authored arrangement and for its right-to-left variant (ADR-056). Left and right stay within the stops that
share a row; up and down take the nearest stop, weighting sideways distance. The device reads the table and
does no geometry. A direction with no neighbour moves nothing. An open `Dropdown` list is not in the table:
down and up step face, rows and paging buttons.

### 4. A layer confines the focus

`openLayer()` restricts traversal to the layer's stops and to the `CriticalButton`s of the screen beneath,
which stay operable under ADR-059. It focuses the layer's declared initial focus, or nothing. `closeLayer()`
restores the focus that opened it. There is one level, as there is one level of layer.

### 5. Activation and cancel

| Focused | `Commit` (Enter, push) | Turn or direction | `Cancel` / `Back` |
|---|---|---|---|
| `Button`, `CriticalButton`, `IconButton`, `ButtonGroup` key, pager button | arm on down, activate on up | move focus | leave a layer or list |
| Choice option (`Checkbox`, `Switch`, `RadioGroup`, `SegmentedControl`, `ToggleButton`) | ask for the option | move focus | same |
| `Stepper` button, `WheelPicker` button | ask for one step | move focus | same |
| `Slider`, `RangeSlider` handle | engage; again, ask for the staged value | engaged: one declared step per detent or direction press | engaged: drop the staged value |
| `Dropdown` face | ask to open the list | move focus | same |
| Open `Dropdown` row | ask for the row; focus returns to the face | move among face, rows, paging | ask to close; focus returns to the face |
| `OptionList` row | ask for the row | move focus | leave |
| `TextInput`, `TextArea` | `KeyboardCommit` on down | move focus | the field's own |

An engaged value is a staged copy: nothing is asked of the host until the second `Commit`. It is dropped by
`Cancel`, `Back`, a focus change, a pointer press, focus loss, a dropped batch, or a host value that changed
since engagement, which is never written over. A step is the control's declared step, never accelerated, and
at most `maxDetentsPerBatch` (8) detents are applied per accepted batch, the excess discarded, not carried.

### 6. Repeats, long press, wheel and swipe

Only caret motion, deletion and direction keys may repeat (`mayRepeat()`). A repeat never activates, never
engages, never steps a value, and a `TextEvent` marked `repeat` is refused by a field. A safety control is
never activated by a repeat (ADR-044 decision 5). The device manufactures no repeat.

`LongPress` reports a held node once after a duration the caller declares, over injected time; no component
declares one yet. `wheelPageStep()` turns a wheel event into at most one page. `swipePageStep()` recognises a
single-pointer swipe from its press and release positions, so no pointer motion is read and no multi-touch is
needed; the host cancels the armed press when it returns a step. The host feeds the result to
`Navigator::showPage()`.

### 7. Deferred

IME composition and candidate lists; multi-touch and any gesture other than the swipe above; hover; keys on
`Keyboard`, `NumericKeypad` and the date controls, which remain pointer targets (ADR-054, ADR-055);
activation of `Table` and `List` rows, which have no action; keyboard traversal across a screen and the
product frame shown with it, which are separate packages the host would have to compose. No committed screen
or scenario drives the swipe, the wheel or the long press.

## Alternatives not taken

- **A mandatory authored order.** Rejected under decision 2.
- **Directions computed on the device.** Rejected: geometry at run time is neither reviewable nor bounded
  by the artifact.
- **Live value steps while engaged.** Rejected: each detent would change device state; staging gives a
  cancel that restores.
- **Order per container.** Rejected: containers are resolved at build time (ADR-029); a list of groups says
  the same on the screen.

## Medical device considerations

Potentially safety-relevant: focus order and non-pointer activation decide which control an operator acts on,
and an encoder changes a value that may change device state. The record
`software_development_file/records/focus-and-non-touch-operation.json` lists the hazards. The traversal and
engage rules have had no usability review, and no clinical or certification claim is made.

## Consequences

- Every new focusable kind takes a row in the table above and a stop in `focusStopCount()`.
- A screen with an authored order carries a neighbour table in its artifact; others are byte-identical.
- The members are an MduX local extension until a pinned release defines them
  ([A2-DRAFT-A8](../parity/dictionary-extension/A2-DRAFT-A8-focus.md)); the `MEDUI-PROFILE-INTERACTION`
  and `-KEYBOARD` claims made since (#437) do not cover them.

## Approval

- **Proposal date**: 2026-12-10
- **Pending**: maintainer acceptance and usability review.
