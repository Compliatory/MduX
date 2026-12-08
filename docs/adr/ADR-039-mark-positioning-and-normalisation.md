# ADR-039: Mark positioning and normalisation in the text baker

## Status
**Proposed** (maintainer acceptance). Epic #388 child F2, issue #451. Implements part of the Tier 1
row of [ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D2.

## Context

A stacked Vietnamese letter drew only because the font carries it precomposed, and a combining mark
failed the bake. A Tier 1 locale was approved on one font's coverage, and the same text in two Unicode
forms was two different outcomes.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** This is where
  ADR-028's `HAZ-SCRIPT-002` (a mark misplaced, dropped or colliding) and `HAZ-SCRIPT-009` (two
  normalisation forms shaping differently) first meet code; decisions 1 and 4 are their controls.
- **`IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`.** A
  diacritic can change the meaning of a word. No native reader has reviewed the positions yet.
- **`IEC 62304:2006 §5.3 Software architectural design`.** Everything is in the host baker. The
  governed runtime draws records at the positions they hold, as before, and gained no shaping,
  normalisation or fallback code; one recorded field (`normalization`) was added to the text package.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **One form: NFC.** Every string is composed before it is measured, broken or positioned, so a
   precomposed and a decomposed spelling bake the same bytes. The text package records
   `"normalization": "NFC"` and a reader refuses any other value; a package without the field, baked
   before this decision, is still read. The tables are generated from the
   Unicode 16.0.0 files committed under `tools/text/unicode/`, and a test holds them to those files.
   A composite the repertoire does not admit (alpha with U+0313, in Greek Extended) is composed and
   then refused, never baked as a decomposed pair.
2. **Marks of U+0300..U+036F only,** on Latin, Greek and Cyrillic. The grapheme joiner and the double
   diacritics, and the Cyrillic block's own marks, stay refused (`TXT026`).
3. **Positions are the font's `GPOS` anchors,** read by `mdux.tools.gpos` from the very file the font
   package was baked from (found through its report and checked by digest; `TXT034` otherwise).
   The first mark of a combining class attaches to the letter (`mark`), a further one of the same
   class to the mark before it (`mkmk`). A lookup's skip flags are applied with the `GDEF` classes; mark
   filtering by class or set is refused. A mark takes no advance. The report of a run that positioned
   a mark lists the font file as an input and the features applied.
4. **Refuse, never approximate.** No anchor, or no letter: `TXT031`. A mark above a soft-dotted letter
   with no precomposed form: `TXT032`, since the dot is not removed. A mark whose box is mostly on
   another mark, or on its letter when it should clear it: `TXT033`. No position is derived from a
   bounding box.
5. **Marks are baked but are not in the restricted charset.** A font recipe lists them under
   `[marks]`. A `TextInput`, a template or a status therefore cannot produce one: the device places
   nothing.
6. **Line breaking and measurement see the shaped line.** A mark stays with its letter, its ink counts
   toward the width, and the line count of a run ignores a mark's off-baseline record.

## Where this differs from a general shaper

- Two marks of one class: HarfBuzz 12 with the same font places the second where the first is, because
  the font's later `mark` lookup overrides `mkmk`. Decision 3 stacks them. Every other positioned case
  of the corpus matches HarfBuzz at 16 px; that comparison was run once, by hand, outside the build.
- `GSUB` (`ccmp`, `locl`) is not applied, so there is no dotless form and no capital mark variant. Of
  ADR-028's Tier 1 list, `ccmp`, `locl`, `GPOS` kerning and mark-filtering sets remain.

## Alternatives Considered

- **Link HarfBuzz in the baker.** Rejected by ADR-028 D1.
- **Refuse any combining mark and require precomposed text.** Rejected: Russian stress marks and many
  Latin sequences have no precomposed form.
- **Record NFD, or both forms.** Rejected: NFC uses the font's designed precomposed glyphs.
- **Place an unanchored mark from the glyph boxes.** Rejected: a position nobody designed.

## Consequences

### Positive
- Decomposed input is accepted and identical to composed input; stacked and stressed text bakes.

### Negative
- Adding 16 mark glyphs re-indexed the atlas, so every committed run and its dependents were re-baked.
- Marks above the line enlarge a run's ink box; a box that fits unmarked text may not fit marked text,
  and the budget says so.
- Some legitimate sequences are refused (for example a second mark above a precomposed `ѐ`).

### Risks
- The positions are checked against the font's anchors and one outside engine, not by a native reader:
  `tests/vectors/text-shaping-review.md` records that review as pending.
- No rendered obligation is specific to stacked marks (ADR-028 L5, F14).

## Implementation Notes

`tools/text/Normalize.cppm`, `tools/text/Gpos.cppm`, `shapeLine()` in `tools/text/TextBake.cpp`;
corpus `tests/vectors/text-shaping.json`; scenarios `tests/text/ShapingTests.cpp`. The `vi-VN` monitor
strings include decomposed text and the `ru-RU` ones stress marks, so `evidence` byte-compares both on
every toolchain.

## References
- [ADR-010](ADR-010-no-on-device-text-shaping.md), [ADR-028](ADR-028-script-support-shaping-in-the-baker.md)
- Epic #388, issue #451

## Approval
- **Decision Date**: 2026-12-08 (proposed)
- **Approved By**: pending maintainer review
