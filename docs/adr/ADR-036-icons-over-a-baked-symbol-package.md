# ADR-036: Icons over a baked symbol package

## Status
**Proposed** (maintainer acceptance). Epic #388 child C2, issue #448.

## Context

A screen could show artwork only through `Image`: one RGBA sheet per screen, at its own colours, with
no tint from the theme. A2-DRAFT-C2 proposes `Icon`, with `icon` resolved against a baked symbol
package that records per symbol whether it is directional. The draw list has solid, coverage-sampled
and RGBA-sampled rectangles, and ADR-029 decided that geometry is aliased and that no fragment mode is
added without a decision of its own.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A symbol drawn wrong,
  scaled until a stroke disappears, or tinted like its ground can be read as another symbol or as
  nothing. Decisions 3, 5 and 6 refuse those at build time or in the verification run.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Whether any of these symbols is understood is a usability question; none was evaluated with users,
  and none is an alarm symbol or a symbol taken from a standard.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The baker and the package reader stay on
  the host; the governed runtime gains a loop over rectangles and no new parsing or draw mode.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **The source is a bitmap, one file per size.** Rows of `#` and `.`, listed in
   `recipes/icon/<id>.toml` with the symbol's id, `directional` flag, licence and origin.
   `mdux-iconbake` turns each into solid rectangles (horizontal runs, merged down while identical) and
   commits `generated/icon/<id>/package.json`, byte-compared like every artifact. The committed symbols
   are original artwork under EUPL-1.2 ([original artwork](../governance/original-artwork.md)).
2. **No new draw path.** An `Icon` is `addSolidRect` per rectangle, in the node's colour token. There
   is no anti-aliasing, so every pixel is the tint or the ground and a golden's `Bounds` and
   `ColorHash` checks apply unchanged. A coverage atlas was the alternative: it would have shared the
   one coverage binding with the font atlas, or added a second.
3. **Nothing is scaled.** A node's size must be one the symbol was baked at (`MDUX-X004`), and a
   bitmap's ink must reach all four edges, so the node's rectangle is the drawn rectangle. An unknown
   symbol is `MEDUI-E035`.
4. **The geometry is copied into the compiled screen**, as a `TextInput`'s charset ranges are (#297).
   The screen also records each symbol package's id and digest (`approvedIconPackages`). A device
   reads no symbol package, so there is no second file to authenticate and nothing to substitute at
   run time: what it draws is what the screen artifact holds. The digest is provenance, which the
   evidence comparison of the screen holds to the committed package.
5. **A symbol is held to the text contrast minima** (ADR-033). The recipe's `[contrast]` table is
   required; the compiler checks the tint over its ground in every approved theme (`MDUX-X001`), and
   `mdux-verify-ui` measures the rendered symbol by its least visible pixel, and
   refuses one whose covered pixels are not its tint (`VUI013`). A lower minimum for non-text marks was
   not introduced.
6. **Bounded by named constants:** `maxIconExtent` (64 pixels a side), `maxIconRects` (256 a symbol),
   `maxApprovedIconPackages` (4).

`Icon` and `MDUX-X004` are local extensions (ADR-027).

## Consequences

- A screen's package grows with the symbols it uses, once per node: two nodes drawing one symbol carry
  its rectangles twice.
- A device cannot check a symbol against its package. A host that builds a `ScreenPackage` by hand can
  put any rectangles in an `Icon`, as it can put any value in any other node.
- Each rectangle costs four vertices and six indices of the screen's declared budget; nothing computes
  that budget for the author.
- Edges are aliased. A symbol that needs a smooth diagonal at a given size needs another decision.

## Not covered

Mirroring a directional symbol (F5 reads the flag), symbols bound at run time or chosen by a state,
alarm symbols (epic #388's alarm work), and multi-colour symbols.
