# ADR-084: RegionSelector, named hit regions over a baked image

## Status
Proposed

## Context
Epic #388 child E13 (#549, drafted as A2-DRAFT-E13) adds a picture, such as a body map or a device diagram, on which
the operator picks one of a closed set of named areas. The hazard is a selection of the wrong site or the wrong side:
a press that resolves to a neighbouring area, areas that share pixels, a picture mirrored under a right-to-left
locale, a name that does not tell left from right, or a selection mark that cannot be seen on the picture.

## Medical Device Considerations
- IEC 62366: the sizes, the marks, the place of the name and the decisions below need usability and clinical review.
  **None has been made.** The demonstration picture is a schematic, not an anatomical reference.
- IEC 62304: geometry refusals, press resolution, keyboard operation, binding refusals, package validation, compile
  diagnostics and no-allocation are covered by `tests/medui/`; the committed `region-panel` screen is verified by
  `mdux-verify-ui` with each region selected, in both directions, and its scenarios are replayed.
- Risk management: records in `software_development_file/records/region-selection.json`.

| Failure mode | Control |
|---|---|
| A press resolves to two regions | Regions share no pixel (`MDUX-X067`), checked again by `ScreenPackage::validate()`. |
| A press between regions picks the nearest | Nothing is snapped or enlarged: outside every rectangle nothing resolves. |
| A press on one region, released on another, selects | The press latch compares node and region; nothing activates. |
| A region falls off the picture | `MDUX-X068`, and again at package validation. |
| A right-to-left locale swaps the sides | Neither the picture nor a region is mirrored (ADR-056); only the node's slot moves. |
| Two sites read alike | Two regions of a selector may not draw the same name in a locale (`MDUX-X069`). |
| A press on a picture that is not drawn | Without the approved image bound, nothing resolves and no region is a focus stop. |
| The selection is not seen, or only as a colour | A ring and corner blocks in two colours, and the region's name in words. |
| A focus mark disappears into the picture | It is drawn on a band of the ground's own colour. |
| A press or a key reaches a region on a locked screen | The lock is a required argument of every call that presses or keys (ADR-083). |
| A selection is drawn without its name | The frame is refused whole, as ADR-083 refuses a lock with no words: `RegionTextUnbound` with no text bound, `RegionNameBlank` for a name that draws nothing, a missing key or `TextOverflowsNode` for one the band cannot hold. A focus or press mark is a different shape and writes no name. |
| An index the host holds names no region | `ChoiceBinding::create()` refuses it. |

## Decision
1. **One component** (ADR-027 D3, local extension), `RegionSelector`: `image` (`img("ID")`), `source`, `requirement`
   and `regions`, a list of `region("ID", Xpx, Ypx, Wpx, Hpx, "REQUIREMENT")`. At most 16.
2. **The control carries a `requirement` too.** The draft's table lists none, but its README requires one of every
   control that writes device state. Each region's requirement is what a press carries.
3. **A region's ID is the text key of its name.** There is one string to translate and no second list to misalign.
4. **Geometry.** Rectangles are half-open, in image pixels from its top-left corner; neighbours may share an edge.
   Each is at least 32 px by 32 px (`MDUX-X070`) so that its outlines fit. The node is as wide as the image and 32 px
   taller: the selected region's name is written in that band, never over the picture.
5. **Touch targets.** The regions are held to the profile's minima as drawn (ADR-049, `MDUX-X015`), with no
   exemption for anatomy: a site too small to touch needs a larger picture or another control.
6. **Selection is bound by the host**, as a choice is (ADR-037): `ChoiceSlot::value` is the region's position. Unbound
   shows no selection, which is not "none selected". No data quality applies: a selection in doubt is left unbound.
7. **A press** yields `PressAction` with the node, its `source`, the region's ID in `region`, its position in `option`
   and **the region's** requirement. `resolvePress()` takes the `ImageBinding` `render()` takes and
   `resolveProductPress()` and `KeyboardOperator::showImage()`
   likewise; each defaults to unbound, which resolves nothing.
8. **Keyboard and encoder.** Each region is one focus stop, in declaration order.
9. **Appearance.** Every region is outlined, so that what can be pressed is seen; the selected one gains a thicker
   ring and a block in each corner. The marks are the theme's ground and title colours, one inside the other, so that
   one of them stands clear of any picture. No `color:` field: the picture's colours are not the compiler's to know,
   and no contrast figure is claimed for a mark over them. The name is held to the screen's contrast minima.
10. **No mirroring.** `RegionSelector` is not in `mirrorsContent()`.

## Admission (ADR-026)
Contract, schema, cost, no-allocation, input, refusals, verification, locales, lifecycle record and tooling are
covered as the component inventory records. A local extension has no vector in the pinned corpus, so it stays
`provisional`.

## Consequences
- **Residual hazard.** The compiler cannot tell whether a rectangle lies over the anatomy its name says, nor whether
  "left" means the patient's or the viewer's. The names, the picture's side markers and the rectangles need an
  author's review and a clinical one. The verifier shows only that selection `n` marks rectangle `n`.
- **Residual hazard.** `MDUX-X069` compares what is drawn; two different names can still be confused.
- **Residual hazard.** The host decides what the selection means and whether it must be confirmed. A press is one
  activation: where the site is safety critical, follow it with a confirmation (ADR-075).
- A node cannot carry `ColorHash` (it has no single tint). A screen draws one image, so a selector and an `Image` on
  one screen show the same picture.
- `resolvePress()` gains an image argument; a host that passes none gets no region.
- The kind, `RegionList` and `MDUX-X067` to `MDUX-X070` need a shared-contract change when pinned.

## Alternatives considered
- **Polygons or masks for regions.** Rejected for now: rectangles are checked for overlap exactly and a golden of
  them is readable. A shape that needs more is a later decision.
- **Snapping a press to the nearest region.** Rejected: it selects what was not touched.
- **Tinting the selected region.** Rejected: colour alone (ADR-034), over unknown colours.
- **Mirroring the picture with the layout.** Rejected: it swaps left and right.

## References
- Issue #549; `docs/parity/dictionary-extension/A2-DRAFT-E-clinical.md`
- ADR-034, ADR-036, ADR-037, ADR-049, ADR-056, ADR-060, ADR-063, ADR-068, ADR-075, ADR-083
