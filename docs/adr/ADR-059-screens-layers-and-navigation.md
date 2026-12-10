# ADR-059: Screens, navigation and layers

- **Status:** Accepted (2026-12-10, by maintainer instruction)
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
5. **A modal layer is a screen drawn over another.** The product lists it under `layers`; `screen("ID")` naming it
   opens it and its own `Back` closes it. It is opaque over its extent, the box of its nodes plus 8 px in each
   arrangement, and it fades with the opening control's transition. There is no nested layer. A press inside the
   extent is the layer's; outside it, only a `CriticalButton` of the screen or the frame resolves
   (`reachesBeneathLayer()`), and the graph refuses every other move (`BeneathLayer`). A dialog (D2, #533) is a
   component placed in such a layer, not a second overlay mechanism.
6. **One never-cover table.** ADR-043's `popupMayCover()` is renamed `layerMayCover()` and now answers for both a
   popup and a modal layer. The product compile refuses (`MDUX-X025`) a layer whose extent shares a pixel with a node
   the table protects, on the frame or on any screen that opens it, in either arrangement.
7. **Screen paging is a declared group of screens.** `pagers` names tables of `screens` and an optional transition.
   Each page is an authored screen, measured, budgeted and verified like any other. `Navigator::showPage()` takes the
   index the host binds, refuses one outside the count and never clamps it; turning a page adds nothing to the way
   back.
8. **Gestures.** A horizontal swipe on a pager will mean the next page (towards the logical start) or the previous one;
   recognising it needs a pointer-motion rule ADR-018 does not have and belongs to A8 (#530), as does confining
   keyboard focus to an open layer.

## Alternatives not taken

- **Free kinetic scrolling.** A resting position nothing measured or verified; rejected by decision 5.
- **Per-component paging only** (`OptionList`, `Table`, `List`). Leaves a screen's overflow and its transitions to
  each host.
- **Splitting an overflowing container into pages automatically.** The author would not see where the break falls,
  and a requirement traced to a control would not say which page carries it. Left to the maintainer.
- **A layer declared inside a screen.** It would need a second layout and budget inside one artifact; as a screen it
  reuses the compiler, the goldens and the verifier unchanged.
- **Host-driven navigation** by `source` strings. Neither refused nor traceable, which is the state this replaces.

## Consequences

A wrong target is a build error and a control's destination is in a committed, byte-compared artifact beside the
requirement it is traced to. The graph is checked per product: a screen compiled alone does not say its targets
exist. The gallery's page buttons follow its product graph and its actions page opens layers; none of its screen changes fades,
because that page holds a `CriticalButton` (ADR-058, `MDUX-X037`). Its pager still fades between two pages without one.
Its other controls remain host code.

`mdux-verify-ui --screen` verifies each screen, page and layer on its own. `--product` renders every layer over every
screen it opens from, per locale, theme and direction, and checks that the screen shows unchanged outside the layer,
that nothing shows through it and that it meets no node it may not cover; it also holds every screen, page included, and
the frame to be drawn as each is alone (`VUI020`). The comparisons are exact and use unbound live values. A scenario over a product (`product <id>`, `turn`, `expect screen|layer|navigation`) replays
navigation, paging and the press beneath a layer over the committed graph (`generated/scenario/gallery-navigation`);
it captures no frame. `resolveProductPress()` is the one routing rule that replay and the gallery share.
