# ADR-037: Binary and exclusive choice controls

## Status
**Proposed** (maintainer acceptance). Epic #388 child B1, issue #449.

## Context

A screen could ask for an action (`Button`, `CriticalButton`) and take typed text (`TextInput`), and
could not show or take a setting: on or off, or one of several. A2-DRAFT-B1 proposes `Checkbox`,
`Switch`, `RadioGroup`, `SegmentedControl` and `ToggleButton`. Each writes device state, so what it
shows can be read as what the device is doing.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A control showing a
  setting the device is not in, or one that cannot be told apart from "off" when nothing is known, can
  lead an operator to act on a wrong state. So can a press that lands on another option than the one
  aimed at. Decisions 3, 4 and 6 address those.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Whether these marks are understood is a usability question; none was evaluated with users.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: no allocation,
  no callable, no value held between frames.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **One payload, five names.** `ChoiceSpec` carries the kind, `source`, `requirement`, the colour
   token, the keys and, for a `RadioGroup`, the orientation (default `Vertical`, resolved by the
   compiler). `requirement` is required on all five.
2. **Cells partition the node.** A boolean control is one cell. A `RadioGroup` and a
   `SegmentedControl` have one per option, at most eight, along the node or down it. The cell is the
   press target, the focus stop and the place the mark and word are drawn. The geometry is in the
   governed schema, so the compiler budgets each word against the rectangle the runtime draws it in.
3. **The value is the host's, and refused when impossible.** `ChoiceBinding` carries 0 or 1 for a
   boolean control and an option's position for an exclusive one. A value outside that is refused
   before anything is drawn, never clamped or defaulted. The runtime changes no value on a press.
4. **Unbound is not off.** A control with no slot draws its face and words (it is still a press
   target) and **no mark**; a `Switch` then shows neither word. A host that does not know a value must
   leave the slot out.
5. **Shape carries the value.** A box and a tick, a ring and a dot, a track with its knob left or
   right (filled when on), a bar outlined or filled, all in the ink paired with the face (#432). A
   `Switch` also says it in words. No state depends on colour (ADR-034).
6. **A press names node and option.** `PressAction` gains `option`; `PressLatch` activates only on a
   release over the armed node **and** option. The keyboard (ADR-018 as amended by #429) stops on every
   option in order, and `Enter` activates the focused one. Arrow keys are not bound.
7. **Two diagnostics, local until the contract defines them.** `MDUX-X005` (a `Switch` with other than
   two states, or more than eight options) and `MDUX-X006` (a key listed twice, or two keys of one list
   that draw the same text in an approved locale). The five components are local extensions
   (ADR-027 D3, A2-DRAFT-B1).
8. **States as for any actionable control, and no data quality.** The five interaction states of
   ADR-031 apply and are rendered over every value and the unbound control by the state matrix. On an
   exclusive control `Focused` and `Pressed` are of one option: `StateSlot::option` names it and the
   mark covers that cell only, so an operator sees what `Enter` or the release will activate. The host
   passes `KeyboardOperator::focusedOption()` or the armed option. The other states mark the node. Data
   quality does not apply, as for `TextInput`: a value whose quality is in doubt is left unbound.

## Consequences

- `mdux-verify-ui` checks each word of a choice control as `<node>/<index>`, through `choiceWord()`,
  and binds every control to its first value for the static frame, plus a second frame for the other
  word of a `Switch`.
- **The verifier has no obligation about a value mark itself.** That off and on differ is held by a
  draw-list test and by a pixel test of the committed `choice-panel`, not per screen by
  `mdux-verify-ui`. A later check could close this.
- A `.scenario` `interaction` step cannot name an option, so through one a focus or press mark lands
  on the first.
- The interaction scenarios (press, release outside, keyboard) are SpecLab scenarios. No committed
  `.scenario` file replays them, because the replay harness is the monitor example's.
- No requirement or hazard record is written per component (admission criterion AC-12, #388 H4).
