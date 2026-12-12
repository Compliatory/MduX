# ADR-052: Bidirectional text resolved at bake time

## Status
**Proposed** (maintainer acceptance). Epic #388 child F4, issue #498. Implements the Tier 2 bidirectional row of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D2. No contract change.

## Context

`mdux-textbake` laid every run out left to right. A right-to-left string would have been stored in reading order and
drawn backwards, and a value inside it - `120/80 mmHg`, a dose, a bed number - could be reordered by the text
around it. The Unicode Bidirectional Algorithm alone does not prevent that: in a right-to-left paragraph it draws
`120/80 mmHg` as `mmHg 120/80`, the unit detached from its value.

## Decision

1. **The algorithm is written in this repository** (`mdux.tools.bidi`, ADR-028 D1), over the Unicode 16.0.0 data
   files committed beside `UnicodeData.txt`; `generate_bidi.py` writes its tables. It is a host tool: the device
   receives positioned glyphs and no module of the library imports it.
2. **The locale declares the paragraph direction**, by its script subtag, else its language, over closed lists
   (`mdux::text::isRightToLeftLocale`). The first strong character is never read for it. A text package of a
   right-to-left locale records `"direction": "rtl"`; left to right is spelled by absence, so no committed package
   changes. A reader refuses a package whose direction is not its locale's (`DirectionMismatch`).
3. **Values, units and identifiers are isolated by the baker**, before the algorithm runs. In a right-to-left
   string, a span from one left-to-right letter or digit to the last one with no right-to-left letter between is one
   left-to-right isolate, with the signs and symbols written against it (`+`, `-`, `±`, `%`, currency, `°`, also
   `50 %` across one space) and the brackets it opens or closes. A bracket pair with one half inside such a span and
   one outside is refused. The rule is deliberately wide: two values separated only by punctuation stay one piece, in
   left-to-right order.
4. **No directional formatting character is written in a string.** Embeddings, overrides, isolates and marks are
   refused (`TXT026`), so the visual order is a function of the text and the locale alone.
5. **A value is never split.** A line break or a truncation inside an isolated span is a build error (`TXT048`).
   [ADR-089](ADR-089-line-breaking-with-uax-14-and-the-east-asian-prohibitions.md) decision 5 gives East Asian text its own rule.
   The lines of one wrapped run share their right edge.
6. **Mirrored characters** are drawn as their `Bidi_Mirroring_Glyph` at a right-to-left level; a mirrored character
   that no other character depicts is refused (`TXT049`). The font feature `rtlm` is left to F6, should a chosen
   font need it. [ADR-088](ADR-088-arabic-joining-hebrew-points-and-the-first-right-to-left-locale.md) decision 6 settles
   it: `rtlm` is not applied, because no registered face carries it.
7. **Messages are reordered at bake time.** A number or count slot reads as a digit, so it is isolated with what is
   written against it; a word slot is opaque and its words are each ordered on their own. Slot positions stay
   build-time constants, and a word narrower than its box keeps to the right. The locale clock formats of ADR-051
   are messages and follow the same path.
8. **Values the device composes** - a reading, a clock in an ISO 8601 shape, a range control's value, a message's
   number - are written left to right from a position the build fixed, with no right-to-left text inside them: each
   is an isolate by construction. Where such a node sits in a right-to-left screen is F5's decision.
9. **Digit shapes are a recorded decision per locale.** A right-to-left text recipe must declare `[numberFormat]`
   (`TXT050`), `zeroDigit` included. No right-to-left locale is approved today, so none has been decided.
10. **Scope: Hebrew letters and punctuation.** Points and cantillation marks need mark placement the baker does not
    do for Hebrew, and Arabic needs joining (F6); both are refused. Hebrew is refused in a left-to-right locale.
    DejaVu Sans, already registered, draws Hebrew, so no font is added. **No locale is approved by this decision.**

## Alternatives Considered

- **A bidirectional library.** Rejected by ADR-028 D1.
- **Authors mark isolates in the strings.** Rejected: a forgotten pair is exactly the hazard, and invisible
  characters in a translation file cannot be reviewed by eye.
- **Isolate only digits and listed unit symbols.** Rejected: identifiers (`ICU-2`, `SpO2`) and compound units
  (`mmol/L`) would depend on a list being complete.
- **Right-to-left reordering on the device.** Excluded by ADR-010.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.**
  - `HAZ-BIDI-001`: a value or its unit reordered or separated by surrounding right-to-left text, and read as
    another value. Controls: decisions 3, 5 and 7, the conformance files and the clinical corpus.
  - `HAZ-BIDI-002`: a digit misread because the locale's reader expects other digit shapes. Control: decision 9
    forces the choice to be written; whether it is right needs a competent reader and is not established.
  - `HAZ-BIDI-003`: a correct visual order that a reader parses wrongly, for example two values the isolation rule
    keeps in left-to-right order inside a right-to-left sentence. Control: native-reader review of every string
    before a locale is approved. No such review has taken place.

No certification or compliance claim.

## Consequences

- Left-to-right locales bake the same bytes as before.
- Conformance: `BidiTest.txt` and `BidiCharacterTest.txt` run whole in `text_tools_spec`, no case excluded. They
  add about 15 MB to the repository.
- The clinical corpus (`tests/text/BidiTests.cpp`) was written without a reader of Hebrew or Arabic;
  [`tests/vectors/bidi-review.md`](../../tests/vectors/bidi-review.md) records the review still owed.
- The Arabic corpus cases check order only: the baker draws no Arabic yet.
- A run is still drawn from its node's left edge; right alignment within a screen is F5's.

## References

- Issue #498, epic #388; [ADR-010](ADR-010-no-on-device-text-shaping.md),
  [ADR-028](ADR-028-script-support-shaping-in-the-baker.md), [ADR-051](ADR-051-locale-aware-dynamic-values.md)
- Unicode Standard Annex #9, Unicode Bidirectional Algorithm, version 16.0.0
