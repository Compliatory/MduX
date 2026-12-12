# ADR-086: Pair kerning, mark filtering sets, mark-to-ligature and cursive attachment in the baker

## Status

**Proposed** (maintainer acceptance), 2026-12-11. Delivers the remainder of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D2's `GPOS` list for Tier 1 (`kern`, mark-filtering sets)
and Tier 2 (`curs`) (#552), and amends [ADR-039](ADR-039-mark-positioning-and-normalisation.md), which refused any
lookup that filtered marks by class or set and baked no kerning, and [ADR-065](ADR-065-glyph-substitution-and-glyph-keyed-font-packages.md),
which left `GPOS` kerning for this record.

## Context

`mdux-textbake` baked an empty `kerning` array into every font package, so a pair the font kerns was drawn unkerned
(`AV`, `To`), and a mark lookup that filtered marks by a `GDEF` set or class was refused outright. Arabic needs `curs`
to join letters on one baseline, and a ligature `GSUB` forms needs `MarkToLigature` for its marks. All of it extends
one reader, `mdux.tools.gpos`.

The committed fonts carry **both** kerning sources: DejaVu Sans and DejaVu Sans Bold have a `GPOS` `kern` feature and
a legacy `kern` table. The tool cannot treat that as an accident of read order.

## Medical Device Considerations

A pair that moves one letter relative to another changes how a clinical word reads and how wide it is
(`HAZ-SCRIPT-001`, `HAZ-SCRIPT-002`); re-kerning changes the committed text packages and so every approval of their
digests (`HAZ-SCRIPT-010`). The controls are: refusal of what cannot be reduced to one honest number, integer font
units bounded before any arithmetic, a statement in the report of which table every pair came from, a byte comparison of
every committed package, and a test that holds each baked pair to the font's own tables in both directions. All of this
is host-tool code (`tools/`); the governed runtime still reads a baked pair table and consults no font table (ADR-010),
and no SOUP is added. No locale is approved by this decision and no conformity claim follows from it.

## Decision

1. **One source wins per font, and a disagreement is refused.** The source is `GPOS` when any of Latin, Greek or
   Cyrillic (or the default script they fall back to) names a `kern` feature, otherwise the legacy `kern` table,
   otherwise none. When `GPOS` wins and the font also has a legacy table, the baker holds the table to `GPOS` for **every
   ordered pair of glyphs the package draws**: any difference, including a pair only the table holds, fails the bake
   (`TXT056`) naming the pair and both numbers. The font's two tables are therefore never reconciled by reading one
   first. A maintainer who has decided which is the font's own writes `[kerning] source = "gpos"` or `"kern"` in the
   font recipe, and the report records the choice and that the other table was ignored (`legacyKern: "ignored"`). The
   With a source chosen the other is not read at all, so a malformed table of it does not block the bake; the report
   still says it was ignored. The committed fonts agree on all 32 004 pairs of `dejavu-ui` (and every other package), so none needs the table.
2. **A pair adjustment is one number: the first glyph's advance.** A `PairPos` record that places a glyph
   (`xPlacement`, `yPlacement`), moves it vertically (`yAdvance`), or carries a second value record (which also consumes
   the second glyph) is reported `unrepresentable`, and a package pair that needs one fails the bake (`TXT055`). Device
   and variation offsets are not read: the baker rasterises unhinted, as ADR-039 decided for anchors. A kern feature
   that names a lookup type other than 2 (`PairPos`, directly or through type 9), a `PairPos` format other than 1 and
   2, reserved value-format bits, a pair set that names a second glyph twice, a coverage and a pair-set count that
   differ, a language system that names other `kern` lookups than the script's default, a feature naming a lookup the
   font lacks, a legacy table that is not version 0 horizontal format 0 (minimum, cross-stream and other formats are
   refused; vertical subtables are not read), a duplicated legacy pair, or a table over the bounds below fails the
   bake with `TXT055`. Several lookups add (as OpenType positions are added); within one lookup the first subtable that
   holds the pair ends it. **A font whose `kern` uses contextual or single positioning cannot be a source:** Noto Sans
   (`kern` lookups of types 1 and 8) is refused unless its recipe says `[kerning] source = "none"`, which bakes no
   kerning and states so in the report (`legacyKern: "unread"`). `none` is an author's decision, never a default.
3. **Which pairs are baked.** Ordered pairs of the code points the package draws from its **source face** that the v1
   repertoire admits, with a non-zero adjustment, sorted by code point. A fallback face's glyphs take none (kerning
   never crosses faces, ADR-042; a fallback face's own lookups are not read), and the report names those faces
   (`unkernedFaces`). A pair of two letters of different scripts takes none, since a shaper sees two runs. The script of
   a pair is its letters' script; a character with no script of its own (digit, punctuation, space) takes its neighbour's,
   and a pair of two such characters is baked only if Latin, Greek and Cyrillic agree on it, else `TXT055`. The text
   bake applies a pair only between two characters of one script run, as `substituteRuns()` assigns them. What
   remains unmodelled: a character with no script joins the run before it, so `1A` after a Greek letter is two runs
   in a shaper and is looked up here as Latin; none of the committed fonts kern across scripts.
   **A kern lookup that skips an endpoint of the pair never applies.** By the same `GDEF` rule (`IgnoreBaseGlyphs`,
   `IgnoreLigatures`, `IgnoreMarks`, a filtering set, an attachment class), a lookup that skips the first or the second
   glyph itself contributes nothing to that pair, and a font whose lookup needs those classes with no `GDEF` is refused
   (`TXT055`), so absence of classes is never read as "skips nothing".
4. **A mark between a kerned pair.** The package's pair says nothing about a mark between its letters. The text bake
   reads the font's kern lookups (it already loads the face for any string with a mark) and asks whether **every**
   lookup skips the marks (`IgnoreMarks`, a filtering set or attachment class that excludes them): then the pair kerns as if
   adjacent; if **none** does, the font kerns nothing across them and neither does the bake; if some do and some do not,
   no single number is the font's and the string is refused (`TXT057`). The legacy table has no flags and blocks.
   The judgement is per lookup that holds the pair, never on the net: two lookups that cancel adjacent but differ across
   a mark are `Mixed` (`TXT057`), and the source is loaded whenever the report names one, even if every baked pair
   cancelled and the array is empty. DejaVu's
   lookups carry no flags, so `T` + macron + `o` is not kerned although `To` is.
5. **Lookup flags and mark filtering sets.** A mark lookup honours `IgnoreBaseGlyphs`, `IgnoreLigatures`,
   `IgnoreMarks`, a mark attachment class and `UseMarkFilteringSet` through the one `GDEF` reader (#551): a mark the
   lookup skips is not anchored by it; the attachee of mark-to-base is held to the ignore bits only, that of
   mark-to-mark to the filters only (as OpenType's own skipping does). A flag that needs `GDEF` with no `GDEF`, a set
   index the `GDEF` does not hold, and a lookup type outside `mark` (4, 5, 9 over them) or `mkmk` (6) are refused as
   before. A coverage and an array that disagree in number are now refused rather than read as the shorter.
6. **`MarkToLigature` (type 5).** A mark on a ligature takes the anchor of one of its components, the **last** by
   default (a mark that follows a ligature in the text), or the one asked for; a component the ligature lacks anchors
   nothing. `GSUB` marks a ligature that skipped a glyph between its components `interleaved`, and a mark placed on one
   is refused (`TXT031`): the mark belongs to a component the font anchors separately and nothing says which. The flag passes from every glyph a later ligature consumes to the ligature, and from a glyph to every glyph a multiple substitution replaces it with.
7. **`CursivePos` (type 3, `curs`).** `Cursive::parse` reads the default language system of a script tag (falling
   back to `DFLT`) and `attach()` chains a run given in logical order, in integer font units, for either direction.
   The arithmetic is the one OpenType shapers use: left to right, the earlier glyph's advance becomes its exit anchor's
   x and the later glyph slides back by its entry x; right to left, the mirror. The vertical step is `exit y - entry y`
   on the later glyph, or `entry y - exit y` on the earlier one under the `RightToLeft` flag, and a glyph's height is
   the sum of its steps along its chain. A run is bounded to 4096 glyphs, so every sum is far inside 32 bits and is
   checked; a chain that returns to a glyph it has passed is refused as a loop. It is **not wired into the text bake**:
   the repertoire still refuses Arabic until F6, and a test bakes an Arabic fixture string through this API only.
8. **Bounds.** Every count read from a font is checked against a budget of 2^20 entries (pairs, class cells,
   anchors, records) before a loop or a container is sized by it, because several offsets may share one large array.
   Format 2 class matrices are checked against the bytes that hold them first. An overrun, a count past a table's end or
   the budget fails the parse, and a failure in one lookup is reported with its own reason.
   A mark subtable with zero mark classes is refused (a row per component would cost nothing), every `PairPos` record is
   checked to lie whole in its table, device offset fields and a second value record included, and class definitions are
   charged to the budget. Every legacy `kern` subtable, one the baker skips (vertical) included, must lie whole in the
   table, and the glyphs all of a `GDEF`'s mark filtering sets hold between them are bounded, because offsets may share one
   large coverage.
9. **The report always states the kerning**: `options.kerning` = `{ source, pairs, legacyKern, legacyPairsCompared?,
   unkernedFaces? }`, and `options.kerningSource` when the recipe chose. `docs/recipes/font.schema.json` describes both.

## What the re-bake changed (HAZ-SCRIPT-010)

Before, every package's `kerning` was empty. After, from DejaVu's `GPOS` `kern` (checked equal to the legacy table for
every pair by `mdux-textbake` itself and, independently, by `text-kerning-committed`, which walks every ordered pair of
the letters of each package and holds the baked value to the font's kern table and to `GPOS`, and the baked set to
theirs, in both directions):

| Package | Pairs | Range (font units, 2048 per em) |
|---|---|---|
| `dejavu-ui` | 495 | -415 to +114 |
| `dejavu-ui-12` | 13 | -292 to -36 |
| `dejavu-ui-bold-24` | 23 | -311 to +47 |
| `dejavu-entry`, `dejavu-patient` | 1076 each | -415 to +114 |
| `dejavu-gallery` | 501 | -415 to +114 |
| `dejavu-digits-bold-40` | 0 | none (digits are tabular and unkerned) |

All pairs are Latin or Latin with punctuation; DejaVu kerns no Greek or Cyrillic pair. The full list of the two small
packages, pair by pair (left right adjustment): `dejavu-ui-12` -y -36, r- -131, r. -188, r: -36, rc -45, re -45, rh -36,
rm -36, rn -36, rr -36, y- -36, y. -292, y: -149; `dejavu-ui-bold-24` -T -301, -V -149, T, -292, T- -301, T. -311, T: -112,
TT +47, Ta -264, Te -272, To -272, Tô -192, V, -264, V- -149, V. -264, V: -92, Va -112, Ve -112, Vi -36, Vo -112, Vô -112,
ke -55, ko -55, kô -55. The larger packages are the same font's pairs among their larger glyph sets; `package.json` is the
pair-by-pair record and the test above its check. The consequence in the committed artifacts is advance changes of up to
three pixels at 16 px after a kerned pair (for example `Acknowledge` loses one pixel before `k` in `en-action`, and
`Température` three pixels in `fr-decomposed`), which moves the width of a run, the draw commands and the pixels of every
screen that draws such a pair; all of `generated/text`, `generated/screen`, `generated/scenario` and two products were
re-baked, and `tests/vectors/locales/*.json` were updated for the four corpus cases a pair changed, each recomputed
independently from the font's `hmtx` and `GPOS` with `fontTools` and found equal to the baker's output. No translation
approval record exists (no locale is approved), so none was withdrawn. The numbers in the corpus pin the baker; they are
not a native reader's review.

## Not covered

- Cursive attachment is a tool API only: the text bake does not apply `curs`, which waits for Arabic shaping (F6).
  Mark-to-ligature is read by `MarkPositioning::offset()`, which the text bake already calls for a mark on a base; no
  committed font and no test string takes a mark onto a `GSUB`-formed ligature, so that path is unit-tested, not baked.
- Kerning across script runs, kerning by language system (a font whose languages kern differently is refused),
  `GPOS` lookup types 1, 7 and 8 under `kern`, and device or variation adjustments.
- Dynamic text on the device uses the baked pairs of the characters it composes, one code point to one glyph (ADR-010).
- Hinted pixel positions; the pen is exact in font units and rounded once.

## Alternatives Considered

- **Let `GPOS` win silently and ignore the legacy table.** Rejected: DejaVu carries both, and a font whose two disagree
  would draw one of them with no record of the choice.
- **Refuse any disagreement with no recipe override.** Rejected: it would leave a maintainer who has decided no way to
  bake the font, and a decision belongs in the recipe, where review sees it.
- **Bake every pair of the font.** Rejected: the package would carry pairs of glyphs it does not draw, and the device
  scans the table linearly.
- **Apply kerning in the text bake from the font file.** Rejected: ADR-010 puts every number the device uses in the
  package, and the dynamic text (a reading, a clock) is composed on the device from it.
- **Treat a mark between a kerned pair as transparent (the previous behaviour of the pen walk).** Rejected: it kerns
  where the font's own lookups would not.

## Consequences

### Positive

- A pair the font kerns through `GPOS` or `kern` is drawn kerned in static and dynamic text, and the report says from which table.
- A lookup with a filtering set positions as the font intends; the closed `GPOS` list is now `mark`, `mkmk`,
  `kern` and (as an API) `curs`, with every other lookup type refused.
- Two kerning sources that disagree can no longer produce a package without a decision on record.

### Negative

- Every committed font, text, screen and scenario artifact changed, and each text approval would be withdrawn.
- Noto Sans cannot be a source face without `[kerning] source = "none"`; its fallback use is unchanged.
- A string with a mark between a kerned pair whose lookups only partly skip marks is refused.

## Implementation Notes

`tools/text/Gpos.{cppm,cpp}` (`MarkPositioning`, `Kerning`, `Cursive`), `tools/text/Gsub.{cppm,cpp}` (`interleaved`),
`tools/text/TextBake.{cppm,cpp}` (`planKerning()`, `[kerning]`, `shapeLine()`); tests in `tests/text/GposTests.cpp`,
`tests/text/ShapingTests.cpp` and the locale corpus; diagnostics `TXT055` to `TXT057`.
