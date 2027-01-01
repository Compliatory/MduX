# A2-DRAFT-A7: Screens, navigation and layers (R7)

> Draft record, proposed as [MedUI#92](https://github.com/Compliatory/MedUI/issues/92), not accepted: the text below is the draft as written; the proposal describes MduX at `cf337e6` and prevails where they differ. Everything here is a local extension of MduX (ADR-027 D3) and no part of any
> conformance claim. Decision record: [ADR-059](../../adr/ADR-059-screens-layers-and-navigation.md).

## Delivered in this draft

| Entry | On | Meaning |
|---|---|---|
| `navigate` | `Button`, `IconButton` | `screen("ID")` shows that screen of the product; `Next` and `Previous` follow the product's declared order; `Back` returns to the screen left. `requirement` becomes required |
| `transition`, `duration`, `easing` | `Button`, `IconButton` with `navigate` | how the screen change is drawn, from the A9 closed sets |
| product recipe | host | a closed set of screens, one start screen, an optional frame shown with every screen, and `terminal` screens |
| `MDUX-X022` | product | a navigation target, a start or a terminal screen outside the product; a screen listed twice |
| `MDUX-X023` | product | a screen no compiled edge reaches from the start |
| `MDUX-X024` | product | a screen with no way back that does not declare itself terminal |
| `layers` | product recipe | screens opened over another as modal layers and closed by `Back`; opaque over their extent; only a `CriticalButton` resolves beneath |
| `pagers` | product recipe | named groups of screens turned by an index the host binds; an index outside the count is refused |
| `MDUX-X025` | product | a modal layer's extent over a node `layerMayCover()` protects, on the frame or a screen that opens it |

## Proposed, not delivered

Automatic splitting of an overflowing container into pages, a swipe gesture and keyboard confinement under a layer
(A8, #530).
