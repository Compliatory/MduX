# ADR-059: Screens, navigation and layers

- **Status:** Proposed (maintainer acceptance)
- **Date:** 2026-12-09
- **Issue:** #529 (epic #388, child A7)

## Context

A product was one compiled screen per artifact. A host with a second screen loaded a second `ScreenPackage` and
decided by convention which control led where, so a wrong transition was neither refused nor traceable. On
8 December 2026 the maintainer decided open decision 5 of #388: **paging with animated transitions**. Pages are the
only resting states, each measured, budgeted and golden-verified at build time; a swipe only changes page, through a
bounded, replayable A9 transition that reduced motion removes; nothing is activatable during a transition; free
kinetic scrolling is not offered, a later addition being possible only with rests aligned to items.

## Decision

1. **A product is a closed set of screens.** `recipes/product/<id>.toml` names the committed screen packages, a start
   screen, an optional *frame* shown with every screen, and the screens that are terminal. `mdux-meduic` bakes it to
   `generated/product/<id>/product.json`, recording each screen by digest. Every screen still compiles to its own
   artifact, budget and goldens.
2. **Navigation is compiled and closed.** A `Button` or `IconButton` names `navigate:` as `screen("ID")`, `Next`,
   `Previous` or `Back`, and must be traced to a `requirement`. `Next` and `Previous` follow the product's declared
   order; `Back` returns to the screen left. The product compile refuses a target outside the product
   (`MDUX-X022`), a screen no edge reaches from the start (`MDUX-X023`) and a screen with no way back that is not
   terminal (`MDUX-X024`). `Back` counts as a way back and never as a way to reach a screen.
3. **The device follows edges, never names.** `mdux.medui.navigation`'s `Navigator` matches a press against the
   compiled edges of the current screen or the frame, refuses any other, and keeps a bounded way back (16 screens,
   the oldest forgotten). It decides which screen to show; the host binds and draws it.
4. **A screen change is an A9 transition.** Declared per edge with `transition`, `duration` and `easing` on the
   control (ADR-058), absent by default and removed by reduced motion. While it runs `Navigator::follow()` refuses,
   and `MotionView::screenFade` makes `resolvePress()` and `KeyboardOperator` activate nothing.
5. **Modal layers and screen-level paging** are R7's other members. They are not delivered by this record yet; the
   reserved-region rule will generalise `popupMayCover()` (ADR-043) into one compiler table rather than add a second.
6. **Gestures.** A horizontal swipe on a pager will mean `Next` (towards the logical start) or `Previous`; recognising
   it needs a pointer-motion rule ADR-018 does not have and belongs to A8 (#530).

## Alternatives not taken

- **Free kinetic scrolling.** A resting position nothing measured or verified; rejected by decision 5.
- **Per-component paging only** (`OptionList`, `Table`, `List`). Leaves a screen's overflow and its transitions to
  each host.
- **Host-driven navigation** by `source` strings. Neither refused nor traceable, which is the state this replaces.

## Consequences

A wrong target is a build error and a control's destination is in a committed, byte-compared artifact beside the
requirement it is traced to. The graph is checked per product: a screen compiled alone does not say its targets
exist. The gallery's page buttons follow its product graph; its other controls remain host code.
