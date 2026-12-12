# ADR-088: Arabic joining, Hebrew points and the first right-to-left locale

## Status

**Proposed** (maintainer acceptance), 2026-12-12. Delivers the Tier 2 shaping of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D2 and D7 (F6, #554): the repertoire ranges for Arabic and
Hebrew leave `TXT026`'s refusal, and one right-to-left locale, `ar-SA`, is admitted **as a candidate**. It settles
decision 6 of [ADR-052](ADR-052-bidirectional-text-resolved-at-bake-time.md) (`rtlm`) and the open point of
[ADR-056](ADR-056-right-to-left-layout-variant.md) § 4. **No locale is approved by it**, and none can be by software
alone: the registry (`docs/i18n/locales.json`) lists each missing piece of `ar-SA`, among them every item that needs a
native reader of Arabic.

## Context

[ADR-052](ADR-052-bidirectional-text-resolved-at-bake-time.md) orders right-to-left text and isolates values; it draws
Hebrew letters because they are not joined, and refuses everything that needs more (`TXT026`). Arabic is cursive: a
letter has up to four forms chosen by its neighbours, a lam followed by an alef is one required ligature, and the vowel
signs are marks placed over letters. A baker that drew the isolated form of every letter would print every word wrongly
and look plausible. [ADR-065](ADR-065-glyph-substitution-and-glyph-keyed-font-packages.md) already substitutes glyphs
and bakes glyph-keyed records, [ADR-039](ADR-039-mark-positioning-and-normalisation.md) places marks, and
[ADR-086](ADR-086-kerning-mark-filtering-and-cursive-attachment-in-the-baker.md) reads `curs`. This ADR connects them
for right-to-left text.

## Decision

1. **Joining forms come from pinned Unicode data.** `tools/text/unicode/16.0.0/ArabicShaping.txt` is committed and its
   SHA-256 is recorded in the generated table (`tools/text/generate_joining.py`, module `mdux.tools.joining`); a test
   holds the table to the file. A character `ArabicShaping.txt` does not list is non-joining unless it is a mark or a
   format character (`Mn`, `Me`, `Cf`), which is transparent. A mark between two letters does not part them. The
   report records the data's digest, so a new Unicode version is a visible diff.
2. **Right-to-left text is shaped in logical order, then ordered.** The baker gives each Arabic letter its form
   (isolated, initial, medial, final), runs the font's lookups over the string as it was written, attaches cursively,
   places marks, and only then reorders by the bidirectional rank of each cluster (a letter and the marks after it).
   Latin and digit islands keep their ADR-052 treatment. A character the algorithm mirrors ends a run, whatever the
   font draws it with, so that the substitution of a line depends on its letters alone.
3. **The feature list is closed.** For Arabic: `ccmp`, `locl`, then `isol`, `fina`, `medi`, `init` (each applied only
   where the letter's form selects it), then `rlig`, `calt`, `rclt` and `liga`; then `curs`, `mark` and `mkmk`. Hebrew
   takes `ccmp`, `locl`, `mark` and `mkmk`. Lookup types are those of ADR-065; a lookup type or feature outside the
   list that a string reaches is refused, never skipped.
4. **`liga` is applied for Arabic only.** ADR-028 D2 keeps standard ligatures out of every tier, and that stands for
   Latin, Greek, Cyrillic and Hebrew. DejaVu Sans files some required lam-alef forms (a lam before an alef with a
   hamza, which is a required ligature in Arabic) under `liga` rather than `rlig`; leaving them out would draw
   those words wrongly. The exception is one script's and is recorded in the report's feature list.
5. **Arabic and Hebrew are not kerned.** A font recipe for them states `[kerning] source = "none"`; the pair table of
   a package is a function of its code points, which Arabic letters' joined forms are not (ADR-086). A package that
   kerns nothing says so, and the check that holds a package to its font's kern table skips it by that statement.
6. **`rtlm` is not applied (settles ADR-052 decision 6).** The registered faces carry no `rtlm`. A mirrored character
   is drawn as its `Bidi_Mirroring_Glyph`, or refused (`TXT049`) when no character depicts it; a font that does carry
   `rtlm` does not change what is baked. Applying it is a decision for a font that needs it.
7. **What stays refused (`TXT026`).** The zero-width joiner and non-joiner, the tatweel and Arabic-Indic digits are
   outside the repertoire: each changes a form or a digit by a decision no reviewer has made. Arabic inside a message
   (ADR-051) is refused, and a letter that becomes several glyphs in a right-to-left line is refused rather than
   ordered. Arabic and Hebrew in a left-to-right locale are refused as before. A mark with no letter, or one the font
   anchors nowhere on its base, is `TXT031`; DejaVu Sans anchors one Hebrew point per letter and has no
   `mkmk` under `hebr`, so a second point on a letter is refused rather than stacked. A cursive attachment that the font
   states and the baker cannot honour is `TXT061`, and so is an Arabic or Hebrew letter a fallback face draws: joining,
   `curs` and mark placement use the source face's tables only, so such a line is refused rather than half shaped.
8. **The candidate locale is `ar-SA`, not `he-IL`.** Hebrew needs no joining; Arabic exercises everything this ADR adds,
   and the registered face draws it. The region subtag is the shape the registry's schema requires, not a decision
   about a market. `ar-SA` is admitted by this ADR (`admission = "ADR-088"`); the generator, its schema and
   `docs/i18n/locales.toml` change with it, as [ADR-066](ADR-066-locale-registry-and-admission.md) requires.
   `docs/i18n/locales.toml` gains a tier 2 whose hazard controls are `partial` or `open`, so `approved` is false.
9. **The digit decision is a placeholder.** The `ar-SA` recipe states European digits (`zeroDigit = "0"`) because a
   recipe must state one (`TXT050`) and Arabic-Indic digits are outside the repertoire. Whether an Arabic reader of
   a clinical device expects them is not decided, and `HAZ-SCRIPT-005` is `open` in the registry for it.
10. **A right-to-left locale is baked and verified on the right-to-left arrangement only (ADR-056 § 4).** A text package
    recorded `rtl` is refused on the left-to-right arrangement (`LayoutDirectionMismatch`), which already holds; no
    screen is baked in `ar-SA`, so nothing yet renders it. When one is, `mdux-verify-ui --locales=all` is to render that
    locale on the mirrored arrangement and expect the refusal on the other. **That verifier change is not made here**: it needs
    a screen to exercise it, and nothing approved is rendered until a reviewer approves the locale. ADR-056's open
    question, whether increasing values run toward the End edge, is still put to a reviewer of that locale.
11. **Nothing is approved.** The fixtures are not clinical wording and no native reader has seen them. The registry
    lists `L1` (features not implemented), `L4` (no reviewed corpus), `L5` (no verified screen), `L6` (no approval
    record) and `L7` (the controls above are partial or open) as gaps of `ar-SA`. No approval or review record is
    written (ADR-066, ADR-067).

## Consequences

- A re-bake of `dejavu-ui` or any left-to-right package is unchanged: the new scripts are parsed only for a text
  package of a right-to-left locale, and the committed `generated/` bytes of every earlier package are identical.
- `dejavu-rtl` is a font package of its own so that a script no Tier 1 locale uses cannot change a Tier 1 package.
- The pixel fixtures compose the baked glyph records over the atlas on the CPU and compare them to committed
  goldens; they pin the baker's output and are not an independent check that a word is spelled as an Arabic reader
  expects.
- Diagnostics: `TXT061` is new (a cursive attachment that cannot be honoured); the others reuse the codes of
  [ADR-028](ADR-028-script-support-shaping-in-the-baker.md) and [ADR-052](ADR-052-bidirectional-text-resolved-at-bake-time.md).

## What a human must still do

A native reader of Arabic reviews the fixture corpus (`L4`) and the shaping of every clinical string; a clinical
reviewer approves the wording (`L6`); the digit shape and the direction of increasing values are decided; the Risk file's
controls for `HAZ-SCRIPT-001`, `004`, `005`, `006` and `HAZ-BIDI-001` to `003` are verified; a keyboard layout is designed
if a screen takes entry; screens are baked and verified in the locale. None of that is evidence this change can supply.
