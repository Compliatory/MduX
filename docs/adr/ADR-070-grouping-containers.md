# ADR-070: Grouping containers: Card, Tabs and Pager

## Status
Proposed

## Context
Epic #388 child D1 (#532, drafted as A2-DRAFT-D1) adds containers that group content: a framed panel with a title, tabs
and a pager. A tab or a page hides content, which a compiled screen had no way to do short of a second screen (A7,
ADR-059). Three questions needed a decision: what the framed panel is called, since `Panel` already names the node the
compiler synthesises under a container's `background:`; what a hidden child may hold and do; and what a screen with
hidden children costs to draw.

## Medical Device Considerations
- IEC 62366: content on another tab or page can be taken not to exist. The compiler therefore refuses
  to hide a closed set of components; it cannot know which other content matters, and that stays the product's judgement.
- IEC 62304: page selection, the refusals and the press resolution are governed code, tested in
  `tests/medui/`.
- Risk management: records in `software_development_file/records/grouping-panels-and-pagers.json`.
- Cybersecurity: no change.
- Nothing here establishes certification or compliance.

## Decision
1. **Names.** The authored component is `Card`. `Panel` keeps naming the synthesised background node, so no committed
   artifact, golden or behaviour-matrix row changes meaning. `Tabs` and `Pager` are the other two. All three are local
   extensions (ADR-027 D3).
2. **Everything is compiled.** Each child of a `Tabs` or `Pager` is a container (`Column`, `Grid`, `Overlay` or `Card`)
   laid out at build time. The node list stays flat: a node on a page carries `PageRef{owner, child}`. `Tabs` names one
   text key per child (2 to 8); `Pager` declares `pages:` (2 to 16), which must equal the child count (`MDUX-X005`).
3. **The page shown is the host's.** `PageBinding` holds one index per `Tabs` or `Pager`. An index outside the child
   count is refused, never clamped. With no binding no page is shown: `Tabs` draws its tabs with none selected and they
   can be pressed; an unbound `Pager` draws its strip and offers nothing. A tab press asks for that tab; a pager press
   moves one page and is refused at either end, with no wrap (ADR-047).
4. **A hidden child does nothing.** It is not drawn, cannot be pressed or focused, and takes no key. `render()`,
   `resolvePress()` and `KeyboardOperator` take the same `PageBinding`. Values bound to it are still validated. A host
   that changes the page releases what it held on the page left (`HeldRepeat` does not resolve the press again).
5. **What may not be hidden** (`MDUX-X039`): `CriticalButton`, any node marked `@safety_critical`, the components that
   show a measured, bound or alarmed value (`mayBeHidden()` in `mdux.medui.schema` is the closed set), `Message`,
   `Dialog`, `MessageBox`, and a second switcher. An on-screen key may not type into a field on another page
   (`MDUX-X041`). `@safety_critical` is a source annotation the package does not record, so that half is the compiler's
   check alone (ADR-012 decision 4).
6. **One switcher a screen**, never nested (`MDUX-X040`). It keeps the budget rule, focus views and verification to one
   dimension. Lifting it is a change to all three.
7. **Budget.** A frame shows one page, so `screenCost()` (ADR-068) is the cost of the nodes always shown plus the largest
   page, vertices and indices each taken on their own.
8. **Verification.** `mdux-verify-ui` renders and checks a screen once per page. Focus neighbour tables are compiled per
   page (ADR-060). A scenario capture does not check words on a page or on a switcher, since which page a capture shows
   is the replay's; they are listed as not meaningful there.
9. **No transition.** Animating a page change waits for a design with ADR-058's rules.

## Alternatives Considered
- **Name the authored component `Panel` and rename the synthesised node.** Rejected here as the larger change: it
  renames a kind in every committed screen that has a background, in the behaviour matrix and in any consumer of the
  IR. It remains open if the shared contract takes the name `Panel` (the drafted record uses it).
- **A screen per tab (ADR-059).** Already possible; it repeats everything that is not on the tab and needs the host to
  navigate for what is one control's state.
- **A budget as the sum of the pages.** Simpler and safe, and it grows with content no frame can show.
- **Let `@safety_critical` content be hidden with an indicator on the other tab.** Rejected: no design for the indicator
  exists.

## Consequences
- Positive: dense screens can be grouped with every page verified; the host cannot show a page that was not compiled.
- Negative: no transition, one switcher a screen, and a conservative hidden set that refuses some harmless layouts.
- A pager shows position as a track and thumb, not a number: the device formats nothing.
- `mdux-verify-ui --product` composes frames with no page bound, so it does not check page content; the screen's own
  verification does.

## References
- [A2-DRAFT-D1](../parity/dictionary-extension/A2-DRAFT-D-containers.md)
- ADR-027, ADR-037, ADR-047, ADR-059, ADR-060, ADR-068
