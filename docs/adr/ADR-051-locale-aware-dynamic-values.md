# ADR-051: Locale-aware dynamic values

## Status
**Proposed** (maintainer acceptance). Epic #388 child F10, issue #496. A local extension
([ADR-027](ADR-027-dictionary-extension-and-local-extensions.md)).

## Context

[ADR-010](ADR-010-no-on-device-text-shaping.md) keeps shaping in the baker, with two narrow
exceptions (#258, #260) under which the device places digits and typed characters. Every number was
written with a point, a clock had two ISO 8601 shapes, a unit was spelled by hand in a numeric
template, and no text could carry a value, a plural or a word chosen at run time. A locale that writes
a comma, orders a date differently or inflects a word for a count could not be served.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.**
  - `HAZ-RANGE-004` ([ADR-038](ADR-038-range-controls-over-a-baked-unit-table.md)): a number misread
    through its format. Decisions 2 and 3 write each locale's separators. The zero padding remains.
  - `HAZ-LOCALE-001`: a value shown with another locale's convention, so that `1,5` is read as `15` or
    `03/04` as the wrong day. Controlled by decision 3 (no fallback format) and decision 7. Not
    controlled for a package that declares a convention its readers do not use.
  - `HAZ-LOCALE-002`: a sentence that states something else than the source, through a wrong plural
    form or a translation that drops a value. Decisions 5 and 6 control the structure. The wording and
    the plural forms need review by a competent speaker, which nothing here replaces.
- **IEC 62366-1 (usability engineering)** is a design input: whether a convention suits a product's
  users is that product's usability evaluation.

## Decision

1. **Variation at run time is selection among shapes measured at build time, never formatting.** The
   device gains no format string, no rules engine, no calendar library and no allocation.
2. **A locale's number format is data of its text package**: `[numberFormat]` declares the decimal
   separator, the grouping separator, the minus sign and the digit zero. The device substitutes, in a
   numeric pattern only, `.` and `,` between two digit slots and `-` before one, and writes digit *d*
   as `zeroDigit + d`. Grouping positions are authored in the pattern; the device groups nothing. The
   format is covered by the package digest the screen approves (#244), and range controls, scale and
   axis numbers, table cells, readings and clocks all read it.
3. **No fallback format.** A screen that draws numbers is refused (`MDUX-X017`) unless every approved
   locale declares one; a pattern is measured once per distinct format.
4. **Digit sets.** `zeroDigit` is the mechanism for a script's digits. Every locale approved today
   writes European digits; no other set has been baked, measured or reviewed.
5. **A message is a line the baker laid out**, with typed slots: a `number` (a `#` pattern, with an
   optional unit), a `count` (which selects the plural form and blanks its leading zeros) and a
   `variant` (an index into a closed list of words). Each locale orders its slots freely; the slot
   list - names, kinds, patterns, number of variants - is identical in every locale, so the host binds
   one integer per slot. A slot's box is as wide as the widest thing it can show, so nothing moves
   with a value, at the price of a gap beside a short word. A value outside a slot's set refuses the
   frame; an unbound message draws nothing. The component is `Message`.
6. **The plural rule is applied by the baker**, over the whole numbers the count slot can hold
   (at most three digits), and baked as a run-length table of forms. It knows `en`, `fr`, `ru` and `vi`;
   another language, a missing form and a form never selected are refused.
7. **Locale clock formats** `Time12`, `DateNumeric`, `DateAbbreviated` and `DateFull` are messages
   named `clock.<Format>`, written under `[calendar]` with each locale's field order and day, month and
   day-period names. Each shows every field of its format. The device selects names by index and
   computes only the weekday, from the date, so a name cannot disagree with the date beside it.
8. **Calendar systems: proleptic Gregorian only.** Another calendar needs a conversion whose rules,
   range and clinical meaning are their own decision; a product that needs one is not served.
9. **Units come from the unit table everywhere.** `[numericTemplates] units` names each template's
   unit, and its rendering is digits and separators followed by that symbol; other letters are refused.
   The compiled node carries the symbol, and the device refuses a bound rendering that does not write
   exactly it, or that writes any unit on a node declaring none (`ReadingUnitMismatch`), so a host's table
   cannot drop, swap or invent a unit.
10. **One symbol per unit, in every locale.** A symbol is not translated: two spellings of one unit
    are two things to confuse. The table admits the degree sign (U+00B0) and the micro sign (U+00B5)
    beside printable ASCII. Conversion stays with the host, one unit per quantity
    ([ADR-038](ADR-038-range-controls-over-a-baked-unit-table.md) decision 4); a second unit for a
    quantity (mmHg and kPa, mg/dL and mmol/L) waits for `HAZ-RANGE-001` to be re-evaluated.
11. **Body font only.** Messages and locale clocks are positioned against the text package's font and
    take no `typography` role.

## Alternatives Considered

- **A formatter and plural rules on the device.** Rejected: unbounded text from run-time input is what
  ADR-010 excludes, and its output cannot be measured at build time.
- **One baked run per value.** Exact, but a three-digit number with a decimal needs thousands of runs
  per locale and theme of use.
- **The host supplies the formatted string.** Rejected: nothing could check it against a box or a font.
- **Re-flowing the line around the value.** Rejected: positions would then be computed on the device.

## Consequences

- A text package grows `numberFormat` and `messages`; a package with neither keeps its bytes.
- Numbers in `number` slots and clock fields are zero-padded (`07`, `05 December`); only a `count`
  blanks its zeros.
- A screen recipe's `[samples]` gives the values `mdux-verify-ui` draws: one set per `NumericDisplay` and
  `Message`, and the time every `Clock` shows, with its colour. They are fixed in the recipe and recorded in
  `report.json`; no clock is read. A screen with a `Message` or a locale-resolved clock must declare them, and
  the verifier refuses a value that is painted over or below the declared contrast in any approved locale.
  One set per node is drawn: the other values are covered by the compiler's measurement and by tests.
- A screen without `[samples]` that holds only `NumericDisplay` or ISO 8601 clocks keeps drawing them unbound.

## References

- Issue #496, #203, #244, #258, #260
- [ADR-038](ADR-038-range-controls-over-a-baked-unit-table.md),
  [ADR-011](ADR-011-deterministic-medui-compile-boundary.md)

Note (#557): ADR-091: the date binding and number format now follow one `LocaleBinding` selection.
