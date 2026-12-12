# ADR-035: Paragraphs, dividers, and truncation decided at build time

## Status
**Proposed** (maintainer acceptance). Epic #388 child C1, issue #447.

## Context

F9 (#402) broke long strings into lines in the text baker, and a `Label` draws them. A `Label` says
nothing about how many lines its author expects or what should happen when a translation needs more,
and there was no way to draw a separating line other than a container background. A2-DRAFT-C1 proposes
`Paragraph` and `Divider`, with `overflow` closed over `Refuse` and `Ellipsis`.

The hazard in `Ellipsis` is not the component but the string: once a shortened translation exists in a
text package, anything that names its key shows a text with its end missing.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A warning whose end is
  missing can be read as complete. Decisions 3 to 5 refuse that at build time.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Whether three full stops are enough to tell an operator that text is missing is a usability question;
  nothing here was evaluated with users.
- **`IEC 62304:2006 §5.3 Software architectural design`.** Line breaking and truncation stay in the host
  tool; the governed runtime gains no text-processing code.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Lines come from the bake.** A `Paragraph` is drawn exactly as a `Label` is. `max_lines` is checked
   at build time against the baked run of every approved locale (`MEDUI-E050`), as height already was.
2. **`Ellipsis` is resolved by `mdux-textbake`.** An `[elide]` table names `[wrap]` keys and a line
   count. A string needing more lines keeps the first ones; the last keeps as many whole words as fit
   with `...` after them. A word is never split, and a line with no room is a bake error. The mark is
   U+002E three times, not U+2026: the approved font already draws it.
3. **A truncated run says so.** Its entry in the text package carries `elidedAtLines`, written only when
   non-zero, so packages without truncation keep their bytes. The screen approves the package by digest,
   and the digest covers the mark.
4. **Truncation needs authorisation at the point of use** (`MDUX-X003`). Only a `Paragraph` with
   `overflow: Ellipsis` may show a marked run, and only when its `max_lines` equals the run's
   `elidedAtLines`. A `Label`, a button, a state list or a `Paragraph` under `Refuse` is refused.
5. **A `@safety_critical` node is never truncated** (`MDUX-X003`): `overflow: Ellipsis` is refused on
   one even when no locale needed it.
6. **`Divider` is its rectangle filled with its colour.** `orientation` records the axis for a mirrored
   or reflowed layout and changes no pixel; omitted, it is `Horizontal`, and the compiled screen always
   states it. Text drawn over a divider is checked for contrast against it, as over a `Row` background.

Both components and the diagnostic are local extensions (ADR-027).

## Consequences

- The device cannot tell a truncated run from a whole one and does not need to: it accepts only the
  packages the screen approved, and the compiler checked each use. A host that builds a `ScreenPackage`
  by hand is outside that guarantee, as it is outside the text budgets.
- The truncation is a property of a key in a text package, so one key cannot be whole on one screen and
  shortened on another. Two keys are needed.
- The committed `paragraph-panel` screen carries both policies and a divider, in four locales and three
  themes.

## Not covered

New line-breaking rules (F8; F7's are in [ADR-089](ADR-089-line-breaking-with-uax-14-and-the-east-asian-prohibitions.md), which refuses to truncate East Asian text), styled spans, a per-line rectangle observable, and any judgement of
what a shortened sentence still means: a translation can be cut after a negation. Reviewing the elided
text of each locale is the author's responsibility; the records are in `runs.bin`.
