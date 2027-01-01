# ADR-040: Typography roles over several baked fonts, and multi-page atlases

## Status
**Proposed** (maintainer acceptance). Epic #388 child F2, issue #452.

## Context

A product baked one font at one pixel size into one atlas page, and ADR-030 defined one typography
role. A heading, a large reading and a footnote could not be specified, and a font whose glyphs did
not fit one page could not be baked.

## Medical Device Considerations

- **`IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`.** Size and
  weight decide whether a reading can be read. This decision makes them specifiable and checks that
  each text fits its box; it does **not** establish that any size is legible at any viewing distance.
  No role's size has been validated or reviewed by anyone with domain competence.
- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A run drawn with
  another font's glyph indices shows other characters. Decision 4 is the control.
- **`IEC 62304:2006 §5.3 Software architectural design`.** No scaling, fallback or font selection
  reaches the device: it picks a baked package by an index the compiler wrote.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **One package per (font, size, weight),** each baked from its own recipe with its own evidence
   entry. `themeTypography` names four roles: `Body` (`dejavu-ui`, 16 px), `Caption` (`dejavu-ui-12`),
   `Heading` (`dejavu-ui-bold-24`) and `Value` (`dejavu-digits-bold-40`, digits and `+,-./:` only).
   The bold face is DejaVu Sans Bold of the release the regular one came from, under the same licence.
2. **A font package may hold several pages of one extent.** The font recipe's `[atlas]` table states
   `pageWidth`, `pageHeight` and `maxPages`; the baker fills pages in turn and records the count and
   each glyph's page. A set needing more than `maxPages`, or any package more than sixteen, fails. A
   one-page package is written as before.
3. **A screen's fonts form one coverage sheet.** Their pages, all of one extent, are stacked in the
   order of the governed table, `Body` first, at most sixteen pages and 4096 rows. The compiled screen
   records the fonts, their first pages and a digest of each glyph table (`fontSheet`), and a node its
   `fontIndex`; a binding given a package with another digest is refused. The device
   uploads the concatenated atlases as one R8 image, so the renderer, the draw list and the draw
   budget are unchanged: a glyph is one quad whatever its page. A screen drawn in `Body` alone records
   neither field and its artifact does not move.
4. **A run says which font positioned it.** The text recipe's `[fonts]` table positions chosen keys
   against another font, and the run records its `atlas` and that font's glyph-table digest, which the
   compiler and the binding compare. The compiler refuses a node whose role is not
   the font its run was baked with (`MDUX-X008`), and `TextBinding` and `mdux-verify-ui` refuse the
   same at run time and verification. One key cannot be drawn in two roles.
5. **`typography:` on `Label`, `NumericDisplay` and `Clock` only,** a local extension
   (A2-DRAFT-F2). A screen recipe lists each role's font under `[text]` `roles` and `rolePackages`; a
   role used and not listed is `MDUX-X008`, one listed and not used is refused. Once a screen names any
   role, `fontPackage` must be `Body`'s font at its size.
6. **Budgets are measured per role,** in the role's font, in every approved locale. A role's font must
   approve every locale the `Body` font does.

### Role names and the contract (added for #648)

MEDUI-DEC-013, which the pinned 0.4.0 contains, makes three typography roles contractual: `Body`, `Numeric` and
`NumericLarge`. Of the four above only `Body` is among them, so **a screen that names `Caption`, `Heading` or `Value`
cannot move to another implementation of the contract**. No label said so: A2-DRAFT-F2 covers the `typography:` field
and `MDUX-X008`, and a token name has no label of its own.

The contract is authoritative here until its decision changes. [MedUI#96](https://github.com/Compliatory/MedUI/issues/96),
which proposes the field, asks which set of roles stays: the contract's three, those with `Caption` and `Heading` added,
or MduX's four. The names here do not move before that is answered, because a rename touches `themeTypography`, the
screens that name the role, their recipes and their committed artifacts, and would be its own change.

## Alternatives Considered

- **Scale one atlas at draw time.** Rejected: coverage baked at one size is not the glyph at another.
- **One renderer image per font, selected per command.** Rejected: more descriptor sets, a command
  break at every font change, and a larger `UiRenderer` contract for the same pixels.
- **A texture array.** Rejected for now: a second sampling path for no gain at these extents.
- **A role on every text-bearing component.** Deferred: a button, a status or a field has geometry
  rules of its own over one font, and no consumer has asked.

## Consequences

### Positive
- Headings, readings and footnotes are specifiable, and each is budget-checked and rendered-checked.

### Negative
- The coverage image grows with each role (since the subsetting of ADR-041, the committed panel: four
  256×128 pages).
- Changing a font size means a new package, and every key of that role is re-baked.

### Risks
- A screen drawn in the `Body` font alone still records no digest of it, as before this decision:
  extending the approval there would move every committed screen and is left to a later change.
- The `fr-FR`, `ru-RU` and `vi-VN` demonstrator strings have had no native reader.

## Implementation Notes

`tools/text/AtlasPacker.cppm` (`packPages`), `mdux.font.schema` (`pageCount`, `page`),
`mdux.text.schema` (`TextRun::atlas`), `mdux.text.draw` (`SheetWindow`), `mdux.medui.schema`
(`FontSheet`), `recipes/screen/typography-panel.toml`.

## References
- [ADR-010](ADR-010-no-on-device-text-shaping.md), [ADR-030](ADR-030-theme-tokens-and-baked-themes.md),
  [A2-DRAFT-F2](../parity/dictionary-extension/A2-DRAFT-F-typography.md)
- Epic #388, issue #452

## Approval
- **Decision Date**: 2026-12-08 (proposed)
- **Approved By**: pending maintainer review
