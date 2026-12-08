# ADR-042: Font fallback chains are resolved at bake time, inside one font package

## Status
**Proposed** (maintainer acceptance). Epic #388 child F3, issue #454.

## Context

A font package was rasterised from one face. No free face covers every repertoire a product may need,
so which face draws a glyph has to be decided somewhere, and [ADR-010](ADR-010-no-on-device-text-shaping.md)
rules out deciding it on the device. A run's records index one atlas, and the governed runtime draws
them from it.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A glyph drawn by an
  unintended face, a missing glyph, and a borrowed glyph that collides with the line above are the
  hazards. The controls are decisions 2 to 5.
- **`IEC 62304:2006 §5.3 Software architectural design`.** Resolution is host-only; no governed module
  changes.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **The chain belongs to the font recipe.** `[fallback] sources` lists further faces in order, after
   `[package] source`. A locale's chain is that of the font package its text recipe names; two locales
   needing different orders name two packages. The issue asked for a list of packages in the text
   recipe; that would give a run several atlases, and so new records, a new schema and new runtime
   code, for the same resolution.
2. **Each code point is drawn by the first face that maps it.** `report.json` records the face of
   every glyph, and every face is a digested input. A code point no face maps fails the bake
   (`TXT014`); there is no replacement glyph.
3. **One baseline and one line box.** Every face is rasterised at the package's pixel size on the same
   baseline, and horizontal metrics are rescaled to the first face's units per em. A borrowed glyph
   must lie inside the first face's `hhea` ascender and descender, recorded as `lineBox`; otherwise the
   bake fails (`TXT041`). A text recipe chooses its line advance independently, so a wrapped run whose
   positioned ink puts one line on another fails too (`TXT043`), whichever face drew it.
4. **Marks stay with the first face.** A combining mark only a fallback draws is refused (`TXT042`),
   and no mark is placed on a letter a fallback drew (`TXT031`): the baker reads one face's anchors.
5. **A chain does not widen the script model.** The repertoire of `mdux-textbake` is unchanged
   ([ADR-028](ADR-028-script-support-shaping-in-the-baker.md)): a face can supply a glyph, not shaping.
6. **Every face is under the licence rule of #401 and in the SOUP register.** `dejavu-ui` chains Noto
   Sans (SIL OFL 1.1) behind DejaVu Sans, which lacks U+0526..U+0527 and U+052E..U+052F.

## Alternatives Considered

- **Several atlases per run.** Rejected for decision 1's reason.
- **Merging the faces into a new `.ttf`.** Rejected: it modifies third-party fonts and engages their
  reserved-name clauses.
- **Scaling a fallback face to match x-heights.** Rejected: a second size nobody wrote down. The faces
  are compared by eye when a chain is approved.

## Consequences

### Positive
- The runtime, the package schemas and the draw path are unchanged.

### Negative
- A chain is shared by every locale of its package.
- Kerning and mark positioning do not cross faces.
- Weight, x-height and style of two faces may visibly differ; no check measures it.
- Only the typography panel's specimen string exercises the committed chain.

### Risks
- A face added to a chain without review could supply a glyph whose form a reader of that language
  would not accept. The per-glyph face record is what a review reads; no such review has been made.

## References
- [ADR-010](ADR-010-no-on-device-text-shaping.md), [ADR-028](ADR-028-script-support-shaping-in-the-baker.md),
  [ADR-041](ADR-041-static-text-is-subset-at-bake-time.md)
- Epic #388, issue #454

## Approval
- **Decision Date**: 2026-12-08 (proposed)
