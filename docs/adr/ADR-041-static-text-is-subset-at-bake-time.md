# ADR-041: Static text is subset at bake time; dynamic charsets are never subset

## Status
**Proposed** (maintainer acceptance). Epic #388 child F2, issue #453.

## Context

An atlas carried every glyph its recipe approved (589 for `dejavu-ui`), whether or not a committed
string used it, so its size tracked the repertoire rather than the content. That does not scale to the
CJK repertoires of Tier 3.

Two kinds of text draw from one atlas. A static string is fixed at build time. A field's characters, a
reading's digits and unit and a clock are composed on the device, from a set that is declared but
whose use is not known.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A glyph dropped from
  an atlas that a value later needs is a value that cannot be shown. Decisions 2 and 3 are the
  controls: the dynamic set is baked whole, and nothing composed on the device may depend on a glyph
  outside it.
- **`IEC 62304:2006 §5.3 Software architectural design`.** Subsetting is host-only; no governed module
  changes.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **A font recipe opts in with `[subset]`:** `texts`, the text recipes whose strings it draws, and
   the dynamic ranges. `[charset]` and `[marks]` remain the approved repertoire: every code point of
   them must still exist in the face, and a string needing one outside them fails the bake (`TXT039`).
2. **The dynamic ranges are baked whole** and are the package's restricted charset. A field, a numeric
   template, a clock and a range readout may use nothing else: the compiler now refuses a pattern
   that needs a glyph the atlas holds only because a string uses it today (`MEDUI-E053`).
3. **Of the rest, the atlas holds what the listed strings need,** after the same NFC composition the
   text bake applies, plus the ellipsis of a key that may be truncated. A part the build truncates
   away still contributes its glyphs. A recipe not listed fails when it needs a glyph that is absent
   (`TXT024`); a listed recipe that draws nothing in the font is refused (`TXT038`), and a committed
   test requires every committed text recipe to be listed by each subset font it draws in.
4. **The listed recipes are inputs of the font bake,** so a changed string re-bakes the atlas, and
   `report.json` records each glyph with the dynamic range or the strings that required it.
5. **Every font a screen can stack has a fixed page extent** (256×128). A packer-chosen extent would
   change with the strings and could stop matching the screen's other fonts.

The committed declarations: `dejavu-ui` declares printable ASCII dynamic (it covers every committed
field charset, template, unit symbol and clock format); `dejavu-ui-12` and `dejavu-ui-bold-24` declare
space, signs, separators and digits; `dejavu-digits-bold-40` is not subset, all of it being dynamic.

## Alternatives Considered

- **Derive the dynamic set from the screens.** Rejected for now: the font would depend on every screen
  recipe and source while screens depend on the font. A declared set, checked by the compiler against
  each screen, gives the same guarantee without the cycle.
- **Subset the `.ttf`.** Rejected: it would modify a third-party font and engage its naming clause.
  Only the baked atlas is subset.
- **One atlas per locale.** Rejected: it multiplies packages and font-sheet digests for little gain.

## Consequences

### Positive
- `dejavu-ui` holds 176 glyphs in one 256×128 page instead of 589 in 512×256.

### Negative
- Adding or changing a string re-bakes the font, then every text package and screen using it; the
  evidence update may take more than one pass.
- No committed font now needs two pages: the multi-page path (ADR-040) is held by the packer tests and
  the synthetic pixel test, no longer by a committed screen's verification.
- A `TextInput` with no `charset:` now admits the dynamic ranges only, not the whole repertoire.
- Tests that position arbitrary sequences (the shaping corpus) bake an unsubset copy of the font.

### Risks
- A product that composes a character on the device must declare it dynamic; the compiler and the
  field editor refuse it otherwise.

## References
- [ADR-010](ADR-010-no-on-device-text-shaping.md), [ADR-039](ADR-039-mark-positioning-and-normalisation.md),
  [ADR-040](ADR-040-typography-roles-and-multi-page-atlases.md)
- Epic #388, issue #453

## Approval
- **Decision Date**: 2026-12-08 (proposed)
- **Approved By**: pending maintainer review
