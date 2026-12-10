# Native-reader review of the shaping corpus

`text-shaping.json` records, for each input, the glyphs and pixel offsets `mdux-textbake` commits
with `dejavu-ui` at 16 px, or the diagnostic it refuses the input with (#451,
[ADR-039](../../docs/adr/ADR-039-mark-positioning-and-normalisation.md)).

**Status: pending.** No native reader has reviewed these renderings. The test suite holds the baker
to the recorded positions; it does not establish that a reader of Vietnamese, Russian or any other
language would find them correct or legible. Issue #451's review criterion stays open until a row
below is filled in by the reviewer or on their word.

| Language / script | Cases | Reviewer | Date | Result |
|---|---|---|---|---|
| Vietnamese | `vi-*` | | | pending |
| Russian (stress marks) | `cyrillic-*` | | | pending |
| Latin Extended combining sequences | `latin-*` | | | pending |

Two rows changed with `ccmp` (ADR-065), and a review should look at them: `cyrillic-soft-dotted-dotless` (the
font draws a dotless `i` under the stress) and `latin-capital-q-diaeresis-macron` (a capital form of the diaeresis).

What a review looks at: each mark sits on the right letter, stacked marks read in the right order,
nothing touches in a way that changes the reading, and the refused cases are acceptable to refuse.
