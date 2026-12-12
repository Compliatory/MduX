# ADR-071: Menus over the compiled navigation graph

## Status
Proposed

## Context
Epic #388 child D3 (#534, drafted as A2-DRAFT-D3) adds a menu whose items lead to screens. ADR-059 compiles a
product's navigation as a closed graph that `Navigator::follow()` follows and nothing else. A menu is the first node
with more than one edge of its own, and the first whose items a host cannot hand-wire safely one button at a time.
Two questions needed a decision: where an item's edge comes from and what is refused, and how a list longer than its
rectangle behaves.

## Medical Device Considerations
- IEC 62366: an item can be labelled for one screen and lead to another. Nothing here checks a label against its
  target; that stays a review item, recorded as an open hazard.
- IEC 62304: the compile-time refusals, the paging and the press resolution are covered by tests in `tests/medui/`
  and by the `gallery-navigation` scenario.
- Risk management: records in `software_development_file/records/menus-and-drawers.json`.
- Cybersecurity: no change.
- Nothing here establishes certification or compliance.

## Decision
1. **Items and targets are two lists.** `Menu` declares `items` (text keys, one word each) and `targets`
   (`screen("...")` references), index for index. Lists of different length are `MDUX-X005`, more than 32 items
   `MDUX-X013`, and two items drawing the same words `MDUX-X006`. It is a local extension (ADR-027 D3).
2. **Every target is an edge.** The product compile (ADR-059) adds one `Show` edge per item. A target that is no
   screen of the product is `MDUX-X042`, a code of its own so that a menu's refusal names the menu rather than a
   button's `navigate:` (`MDUX-X022`). The device has no other way to reach a screen: `Navigator::follow()` matches a
   press against the compiled edges.
3. **No recursion.** A submenu is a screen holding another `Menu`. Nothing in one screen opens a second list.
4. **No requirement is demanded.** A menu changes the screen, not device state, so `requirement` is optional; its
   edges are marked `traceOptional`, and the graph accepts an empty requirement on such an edge only.
5. **Paged, never scrolled.** A row is 56 px. A menu shows as many items as its height holds, with the `Pager`'s strip
   below when they do not all fit; a rectangle that holds no row is `MEDUI-E051`. The host holds the page
   (`PageBinding`), a step past either end is refused by `menuPage()` with no wrap (ADR-047), and an unbound menu
   shows its first page, unlike a `Pager`, since a menu with nothing in it would be a dead end.
6. **A press names an item.** `resolvePress()` returns the node, the item index and the navigation to its target; a
   paging button returns a page command. The keyboard has a stop per row of the page and per button (ADR-060).
7. **The graph says what each menu reaches.** `product.json` carries a `menus` table: for each menu, its direct
   targets and every screen reachable from them by compiled edges other than `Back`.
8. **No transition** is declared on a menu. A page change of the product keeps its own (ADR-058).

## Alternatives Considered
- **A menu as a column of `Button`s with `navigate:`.** Already possible, and it was how the gallery shell steps. It
  cannot page, states one requirement per button, and gives the graph no notion of a menu to document.
- **One list of pairs.** The grammar has no record value; adding one for this alone was not worth a new form.
- **Reuse `MDUX-X022` for an unknown target.** Rejected: the issue asks for a menu-specific refusal.
- **Targets that are layers.** An item may name any screen the product holds, a layer included; no separate rule is
  needed, since the edge is checked as a button's is.

## Consequences
- Positive: an item cannot lead outside the compiled graph, and the artifact lists what every menu reaches.
- Negative: label and target are still tied only by review; a menu cannot show a current-screen mark.
- `product.json` gains `menus` and `traceOptional` only where a product has a menu, so existing artifacts are unchanged.

## References
- [A2-DRAFT-D3](../parity/dictionary-extension/A2-DRAFT-D-containers.md)
- ADR-027, ADR-047, ADR-059, ADR-060, ADR-070
