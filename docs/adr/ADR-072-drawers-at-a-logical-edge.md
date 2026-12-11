# ADR-072: Drawers at a logical edge

## Status
Proposed

## Context
Epic #388 child D3 (#534, drafted as A2-DRAFT-D3) adds a drawer: content the host shows and hides at an edge of the
screen. It is a popup, like an open `Dropdown` list (ADR-043), but its content is authored nodes rather than rows of
one node. Questions needing a decision: where a drawer may be written, what it may lie over, what takes input while
it is open, and how it is verified.

## Medical Device Considerations
- IEC 62366: an open drawer hides part of the screen. The compiler refuses the parts it knows must stay visible; it
  cannot tell whether the rest matters to a use step. That stays a review item, recorded as an open hazard.
- IEC 62304: the compile-time refusals, press resolution, focus and no-allocation are covered by tests in
  `tests/medui/`, the rendered states by `verify.screen.gallery-drawers`, `verify.screen.drawer-panel` and the
  `drawer-panel-close` scenario.
- Risk management: records in `software_development_file/records/menus-and-drawers.json`.
- Cybersecurity: no change.
- Nothing here establishes certification or compliance.

## Decision
1. **Local extension** (ADR-027 D3): `Drawer` declares `edge`, one of `Start` and `End`, `source`, `width`, `height`,
   and optionally `spacing`, `requirement` and a transition. It holds children as a `Column` does, inside 8 px.
2. **At an edge of an Overlay.** A drawer is an unpositioned direct child of an `Overlay`, anchored to the logical
   edge it names; `valign` places it vertically. Anywhere else is `MDUX-X043`, as is a node painted after it that
   shares a pixel with it, and a drawer on a product's frame screen or on a modal layer. The right-to-left variant mirrors it with the
   layout (ADR-056). The product compile also refuses (`MDUX-X043`) a drawer whose rectangle shares a pixel with
   any node of the product's frame, in either arrangement. Giving the frame priority instead was rejected: the
   packages fix no order between the frame's draw commands and the screen's, so a frame control under an open drawer
   could be hidden while still answering, or answer a press the operator meant for the drawer.
   A modal layer (ADR-059) holds none because it already takes every press and the keyboard's focus: a drawer
   inside it would need a second rule for a press outside the drawer but outside the layer too, which would
   otherwise be refused as beneath the layer and never ask the drawer to close. Refusing it keeps one popup at a
   time; a product that needs the content can put the drawer on the screen or the content on the layer.
3. **Open is host state.** A `PageSlot` for the drawer at page 0 is open; none is closed. Nothing on the device opens
   or closes a drawer. A button naming the same `source` is how the host usually learns it should.
4. **One covering rule.** The drawer's whole rectangle may not lie over a node the compiler would refuse under an open
   `Dropdown` list: `MDUX-X010`, with that code's list of live components widened to the scalar indicators, charts,
   tables, marks and activity indicator.
5. **Content that must stay visible is refused inside it** (`MDUX-X039`), as is a `Dropdown`: a drawer is closed most
   of the time and is itself a popup. A screen has at most one of `Tabs`, `Pager` and `Drawer` (`MDUX-X040`). A
   `Menu` is allowed and is the usual content.
6. **Input while open** follows ADR-043 decision 4: the drawer's content and a `CriticalButton` resolve; any other
   press on the surface returns a `Cancel` for the drawer, which asks the host to close it. The keyboard's focus is
   confined the same way and `Cancel` closes. A product's frame `CriticalButton`, which no drawer can lie over (decision 2), still resolves.
7. **Fade only, where declared** (ADR-058). The host starts an `ActiveTransition` when it opens or closes the
   drawer, with `fromFirst` 0; the state left is the one not now bound. While it runs nothing is activatable, and no transition may be declared
   where a `CriticalButton` can be on screen (`MDUX-X037`), so a drawer beside one opens at once.
8. **Verified closed and open.** `mdux-verify-ui` checks the screen with the drawer closed and then open. The open
   frame is rendered as the runtime renders it: every node, then the drawer over what it touches. No check of a
   node the drawer touches is made in that view, not even where it is only partly covered: its text, ink, localized
   presence and contrast checks measure the node's whole rectangle, which then holds drawer pixels. Those nodes are
   checked in the closed view, and none can carry a golden (decision 4). A scenario capture of a screen with a
   drawer does not check the colour or words of a node the drawer can lie over, only that its rectangle is painted.

## Alternatives Considered
- **A drawer as a modal layer** (ADR-059). Rejected: a layer is a screen of the product with its own navigation edge,
  while the issue asks for a bound state of one screen.
- **A drawer anchored to the surface rather than an Overlay.** Rejected: the Overlay already is the only place where
  rectangles may share pixels, and it keeps the covering rule a rectangle test.
- **Top and bottom edges.** Not asked for; the set is closed and can grow by a later decision.
- **A slide transition.** ADR-058 has `Fade` only.
- **Letting the host decide what may be covered.** Rejected by the issue and ADR-043.

## Consequences
- Positive: what an open drawer can hide is decided at build time, and both states are rendered and compared.
- Negative: a drawer cannot hold a live reading, and a screen with a drawer cannot also have tabs.
- The replayed-scenario gate is weaker on nodes under a drawer than on other nodes (decision 8).

## References
- [A2-DRAFT-D3](../parity/dictionary-extension/A2-DRAFT-D-containers.md)
- ADR-027, ADR-043, ADR-056, ADR-058, ADR-060, ADR-070, ADR-071
