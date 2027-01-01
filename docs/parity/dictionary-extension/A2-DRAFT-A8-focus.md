# A2-DRAFT-A8: Focus order and non-pointer activation

**Proposed as [MedUI#95](https://github.com/Compliatory/MedUI/issues/95), not accepted**: the text below is the draft as written; the proposal describes MduX at `cf337e6` and prevails where they differ.
Contract release R7. Implemented ahead of the pin as a local extension of the
MduX compiler (ADR-027 D3); the decision is [ADR-060](../../adr/ADR-060-focus-order-and-non-pointer-activation.md).
This draft establishes no certification or conformity claim.

## Grammar entries

| Field | On | Value |
|---|---|---|
| `focus_order` | `Screen` | a list of node ids, or a list of non-empty lists (focus groups) |
| `initial_focus` | `Screen` | one node id of a stop |

## Event members

`RotaryEvent` (`Turn`, `PushTurn`; signed detents), `WheelEvent` (`Horizontal`, `Vertical`; signed steps),
`TextEvent.repeat`, and the key codes `DirectionUp`, `DirectionDown`, `DirectionLeft`, `DirectionRight`,
`Back`, `FocusGroupNext`, `FocusGroupPrev`.

## Diagnostics

- `MDUX-X026`: the order is not a list of ids or of non-empty groups.
- `MDUX-X027`: a listed node cannot take focus.
- `MDUX-X028`: a node is listed twice.
- `MDUX-X029`: a focusable node is missing.
- `MDUX-X030`: a listed node is reachable by no pointer.
- `MDUX-X031`: the initial focus is not one stop of the screen.

## Conformance cases a claiming consumer must pass

Interaction and keyboard profile vectors, to be written against the contract with the decision record:

1. Each refusal above.
2. Traversal wraps inside a group and a group key crosses it; nothing is focused without an initial focus.
3. A direction reaches the compiled neighbour, and the mirrored one in a right-to-left arrangement.
4. Under a layer, focus reaches only the layer and the critical controls beneath; closing restores.
5. A staged value is asked once on the second `Commit`, and not after `Cancel`, a dropped batch or a changed
   host value.
6. No repeated key or text activates, engages, steps or inserts.
7. A burst of detents applies at most the declared bound per batch.

## Open against the pinned vectors

The pinned I06 vectors `focus-initial` and `focus-traversal` overlap their two nodes completely and expect
both to take focus; MduX lets only a pointer-reachable node do so. The conflict is to be raised on filing.
