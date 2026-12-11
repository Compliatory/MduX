# ADR-087: CFF and CFF2 outlines in the baker

## Status

**Proposed** (maintainer acceptance), 2026-12-11. Delivers the outline item of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D7 (F2, #553): the TrueType parser no longer refuses
`CFF ` and `CFF2`, and `CffOutlinesRejected` is retired.

## Context

Many OpenType fonts that cover scripts a device may need ship PostScript outlines only. `mdux.tools.truetype` refused
them, so such a font could not be baked at all. The reader added here is host-tool code (`tools/text/Cff.cppm`,
module `mdux.tools.cff`); the governed runtime still reads a baked bitmap atlas and no outline (ADR-010).

## Decision

1. **Outlines are read, flattened and baked like glyf outlines.** A glyph's Type 2 charstring is interpreted into
   straight edges in whole font units; the rasteriser sees the same `Outline` it sees for a TrueType glyph.
2. **Only a closed set of charstring forms is read**: path, flex, hint and hint-mask operators, local and global
   subroutines, and in CFF2 `vsindex` and `blend`. Arithmetic and storage operators, `seac`-style accents, Type 1
   charstrings, stroked and synthetic fonts and fractional operands are refused, never approximated.
3. **Everything is integer.** Cubics are flattened on an explicit stack in 24.8 fixed point to a tolerance of a quarter
   font unit (vertices rounded to whole units, at most one unit of total error). A cubic still not flat at a stated
   depth is refused (`CurveNotFlat`). No floating point enters a baked value, so results do not depend on the toolchain.
4. **Every parse is bounded before it allocates or computes**: INDEX count (65536) and offset arithmetic in 64 bits,
   DICT operands and entries, charstring stack (48, CFF2 513), subroutine depth (10, explicit frame array, no
   recursion), stems (96), a per-glyph step budget charged per token and per call (so an empty subroutine called forever
   ends), total path points (32768), `int16` coordinates, Font DICTs (256) and variation regions. Every offset is checked
   against its table; a hint mask is sized by the stems declared.
5. **CFF2 is baked at its default instance.** `blend` is evaluated in integers at the default
   instance: each value takes the deltas of the regions whose scalar there is exactly 1 (a region whose axes all have
   peak 0), drops those of regions weighing exactly 0 (an axis whose span misses 0 or only touches it), and a region it
   would weigh by a fraction is refused (`VariationRegionUnsupported`). `vsindex` selects from the top operand only. A
   Top DICT `maxstack` is honoured and bounded by 513; a CFF2 Private DICT operator the format does not define (widths,
   `ForceBold`, `initialRandomSeed`) is refused rather than skipped. An
   instance request (`ParseOptions::instance`, API only: no recipe key and no report field, so no committed package or
   schema changes) is accepted only when it names every axis at the `fvar` default; another value, an unknown or a
   repeated axis, or a cut `fvar` is refused.
6. **The container must agree with its outlines.** `OTTO` carries exactly one of `CFF ` and `CFF2` and no `glyf`; every
   other container word carries `glyf` and neither CFF table; anything else is `OutlineTablesConflict`.
7. **The font matrix must be 1/unitsPerEm**, uniform and untranslated, checked in integers to a thousandth (a Font DICT
   matrix multiplies the top one); otherwise `FontMatrixMismatch`.
8. **Diagnostics.** The reader's refusals map to three codes by class: `TXT058` (a table that is not what its own offsets
   say), `TXT059` (a form it does not read) and `TXT060` (a bound it holds a font to); the message names the character
   and the exact refusal.

## Medical Device Considerations

A wrong outline is a misread glyph (`HAZ-SCRIPT-001`), so the reader refuses rather than approximates: an unknown
operator, a fraction, an out-of-range subroutine, a hint mask without stems and trailing bytes after `endchar` all stop
the bake. Bounds protect the host baker from a malformed font. No governed runtime code changes, no SOUP is added, and
**no real CFF face is committed by this decision**: a face needs its own licence review and SOUP decision first. No
conformity claim follows.

## Consequences

- Committed glyf packages are byte-identical; a CFF font bakes deterministically.
- Strict choices a maintainer may relax: bytes after the glyph-level `endchar` are refused (`TrailingBytes`), fractional
  operands are refused (Linux Libertine, a real CFF face, is refused for this reason today), and `seac` is refused.
- Bounds are constants in `mdux.tools.cff`; raising one is a decision, not a tuning.

## Verification

`tests/text/CffTests.cpp` (`text_tools_spec`): each path operator against hand-computed pieces and a double-precision
oracle, width and hint rules, subroutine bias and budgets, a refusal corpus naming every `CffError` (with a coverage
case), CID and FDSelect forms, CFF2 default-instance and instance refusal, container conflicts, and baker bytes and codes.
