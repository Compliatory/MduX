# ADR-065: `ccmp` and `locl` in the baker, and glyph-keyed records in a font package

## Status

**Accepted** (2026-12-10, by maintainer instruction), 2026-12-10. Delivers the first part of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D2 and D7 for Tier 1 (#551). Amends
[ADR-039](ADR-039-mark-positioning-and-normalisation.md): `ccmp` and `locl` are now applied.

## Context

`mdux-textbake` mapped one code point to one glyph through `cmap` and never read `GSUB`, so Romanian, Turkish,
Serbian or Bulgarian forms, and a dotless `i` under a mark, could not be produced. A substituted glyph often has
no code point, and a font package's glyph table was keyed by code point.

## Medical Device Considerations

A wrong substitution makes a clinical word read as another (`HAZ-SCRIPT-001`, `HAZ-SCRIPT-010`, ADR-028 D6), and a
baker change can re-shape approved text. The controls are a closed feature list, refusal of everything outside it,
byte comparison of every committed package, and native-reader review before a locale is approved. No locale is
approved by this decision. The governed runtime reads no font table: the parsers are in `mdux::tools`, and the
trust-zone check and `GOV009` (ADR-028 D8) are unchanged. This establishes
no certification or conformity claim.

## Decision

1. **Features.** `ccmp` and `locl`, together, in `LookupList` order, over each run of one script (Latin, Greek,
   Cyrillic; other characters join their neighbours'). `liga`, `dlig`, `hlig` and every other optional feature stay
   off. Substitution runs on each line of a text, after line breaking has chosen the characters and before marks
   are positioned. With a fallback chain (#454) each face's own lookups apply to the characters it draws, and a
   change of face ends a run.
2. **Language system.** Derived from the locale's language subtag: `az`, `bg`, `ca`, `mk`, `mo`, `ro`, `sr`, `tr`
   select the OpenType tag of the same name; every other locale, and a font that does not declare the tag, takes the
   script's default. There is no recipe override. A text report records `shaping.language` and
   `shaping.features` when a glyph was replaced or the locale selects a language system of its own.
3. **Lookup types.** 1 (single), 2 (multiple), 4 (ligature), 5 and 6 (contextual and chaining, formats 1 to 3) and 7
   (extension), honouring `GDEF` glyph classes, mark attachment classes and mark filtering sets. Parsing and
   application are bounded (table entries, nesting depth, steps, sequence length) because the font is untrusted.
4. **Refusals.** A string that reaches a lookup of type 3 or 8, or a lookup only a *required* feature outside the
   list names, checked in `LookupList` order against what the lookups before it made of the string, fails the bake
   (`TXT052`). Reached means that the lookup's whole context matches under its flags; a type 8 lookup is parsed that
   far and no further. In a contextual rule, a glyph a nested ligature consumed leaves the matched input, which
   later records index; so does a substitution producing a mark from a character that is none.
   A malformed table is `TXT051`. Nothing is skipped silently. `GPOS` keeps its own refusals (ADR-039).
5. **Glyph-keyed records.** A font package may hold `shapedGlyphs`: records with a `glyphIndex` and no code point,
   after the code-point records in face then glyph order; one from a fallback face states its `face`, since a glyph
   index is unique only within a face. Run records index them like any other; `find()` never returns one, so
   dynamic text composed on the device cannot reach them. Such a package states `schemaVersion` 2; a package
   without them is written as version 1, byte for byte as before.
6. **Which glyphs the atlas holds.** The font bake shapes the strings of its `[subset]` texts, and of the texts a
   new `[shaping] texts` table lists, under each text's language, and bakes the glyphs no code-point record holds,
   recording them with what needs them. For a wrapped string it shapes every line the text could be broken or
   truncated into, because a context sees only its line. A text bake that reaches a glyph the package lacks fails (`TXT053`).
7. **When the font file is read.** A text bake reads the face its package was baked from, proven by that package's
   report. A string holding a mark, or a locale with a language system of its own, requires it (`TXT034`); a package
   with no report beside it is otherwise shaped by `cmap` alone, which only hand-built fixtures are. The face is
   recorded as a report input only when it decided a glyph or a position.
8. **`GDEF` is read once** by `mdux.tools.otlayout`, which `GPOS` and `GSUB` share.

## Not covered

- Right-to-left locales are not substituted: substitution follows logical order. That is Tier 2 (F4, F6).
- Dynamic text, patterns and units are not substituted; they stay one code point to one glyph (ADR-010 decision 4).
- Reverse chaining and alternate substitution are refused, not implemented.
- The Turkish and Romanian fixtures show the mechanism (a built font, and Noto Sans for Romanian). No reader of
  either language has reviewed a rendering.

## Alternatives Considered

- **Bake the whole substitution closure of the charset.** No `[shaping]` table, but every atlas of a face with a
  `ccmp` grows by forms no string uses.
- **Bump every package to version 2.** One shape to parse, at the cost of re-baking every font, and through their
  digests every dependent report, for no change in content.
- **Substitute only for locales with a language system.** `ccmp` applies to every language; skipping it would be the
  silent difference this record removes.

## Consequences

### Positive

- The committed packages are unchanged, and Tier 1's `ccmp` and `locl` apply from now on.
- A dotless form under a mark is drawn where the font provides it, instead of refused (`TXT032`).

### Negative

- A static string whose `ccmp` forms the atlas lacks (DejaVu replaces some marks after capitals) now fails until its
  text recipe is listed under `[shaping]`.
- A second parser of untrusted font bytes to maintain.

## Implementation Notes

`tools/text/{OtLayout,Gsub}.{cppm,cpp}`, `tools/text/TextBake.cpp`, `include/mdux/font/Schema.cppm`; tests in
`tests/text/GsubTests.cpp` and the shaping corpus.
