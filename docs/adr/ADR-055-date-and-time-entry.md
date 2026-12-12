# ADR-055: Date and time entry resolved per locale

## Status
**Proposed** (maintainer acceptance). Epic #388 child B6, issue #489. Local extension A2-DRAFT-B6
([ADR-027](ADR-027-dictionary-extension-and-local-extensions.md)). Builds on the clock and date formats of
[ADR-051](ADR-051-locale-aware-dynamic-values.md).

## Context

A date entered in the wrong order is a recognised use error: `08/12` is a day in December in one locale and in
August in another. The device may not format ([ADR-051](ADR-051-locale-aware-dynamic-values.md))
nor read a clock ([ADR-018](ADR-018-bounded-input-and-update-order.md),
[ADR-020](ADR-020-bounded-interaction-scenarios-and-replay.md)), so the order of the fields, the names and the
first day of the week have to be settled before the frame.

## Decision

### 1. The only calendar is the proleptic Gregorian one

A bound date, a `min_date` and a `max_date` are proleptic Gregorian civil dates, years 1 to 9999. No Hijri,
Persian, Buddhist-era, Japanese-era or other calendar is offered, for display or for entry. Each would need its
own month arithmetic on the device, its own names and its own review, and no committed screen or requirement asks
for one. A product that needs one raises an issue with that use. A locale whose users read another calendar is
**not served** by these components, whatever its words say.

### 2. Three components

`DatePicker` takes `source`, `requirement`, `min_date`, `max_date`, `format` (a date format) and `color`.
`TimePicker` takes `source`, `requirement`, `format` (a clock format), `color` and an optional `step`: whole
minutes that divide an hour, one by default. `Calendar` takes `source`, `requirement`, `min_date`, `max_date` and
`color`. `requirement` is required on all three. An impossible date literal is `MEDUI-E033`, a `format` of another
set `MEDUI-E034`, `min_date` after `max_date` or an uneven `step` `MDUX-X007`.

### 3. Order, names and first day are baked per locale

- A text recipe states `[calendar] firstDay`, the month title and the field captions; the month and weekday names
  are those of ADR-051.
- The order of a `DatePicker`'s fields is the order in which the locale's `clock.<format>` message places day,
  month and year, mirrored in a right-to-left locale. A message that does not place one of each is refused.
- The compiler copies first day and order for every approved locale into the compiled screen. A locale that lacks
  any of this is `MDUX-X017`. A screen author writes none of it.
- A picker shows the whole value in the declared format above its fields, so that the date is also read in the
  form the locale writes it.

### 4. The host binds, the component refuses

`DateTimeBinding` holds one value per control, in caller-owned storage. A date that does not exist or lies outside
the range, a time off the step grid, or a month with no day in the range is refused as a whole. A control nobody
bound draws nothing and takes no press: nothing is defaulted to "today", which the library does not know.

### 5. One step changes one field

A press changes the field it is on by one step, or changes nothing. **Nothing carries, wraps or is clamped**: the
day after 31 December is not reached by stepping the day or the month, 31 January does not become 28 February, and
23:45 does not become 00:00. A silent correction would write a date the operator did not choose. A button whose
step would be refused is drawn without its outline. A `Calendar` writes only days inside its range, turns one month
at a time within it, and turning a month changes no value.

### 6. Pointer only

The parts are not focus stops, as the keys of ADR-054 are not. A product that must be operated without a pointer
offers `TextInput` entry instead until the focus order of workstream A8 exists.

### 7. What is checked

Each cell is measured in every approved locale (`MEDUI-E050`), each button is a touch target
([ADR-049](ADR-049-touch-target-minima-in-physical-units.md)), and the text is held to the contrast and legibility
minima. `mdux-verify-ui` draws every control from the recipe's `[samples]` in each approved locale and compares each
weekday heading and field caption, by shape, with the word the locale's package places there.

## Consequences

- `ScreenPackage` gains `DateTimeSpec`; a press on a picker carries the geometric part in `option` and the field
  and direction in `value`, which is what differs between locales.
- A time is entered to the minute. `TimeSeconds` shows `:00` seconds in the whole-value line.
- A long date format leaves the gaps of the widest month and weekday name (ADR-051).
- The verifier derives the expected order from the text package by the same rule as the compiler. A test pins the
  committed screen's order and first days independently.
- Hazards are in the risk file as `HAZ-DATE-001` to `HAZ-DATE-004`.
- **The committed words are demonstrations.** No native reader has reviewed them; the Russian month title uses the
  form of the name the date formats use. No locale is approved by this ADR, nothing here is validated for use,
  and the change needs maintainer review.

## Alternatives considered

- **Authoring the field order.** One screen serves several locales, so an authored order is wrong in some.
- **Computing order or first day on the device.** That is locale formatting on the device.
- **Carrying or clamping on a step.** Rejected by decision 5.
- **A scrolling wheel per field.** Needs a gesture the input model does not define.

Note (#557): ADR-091: `DateTimeBinding::create(..., LocaleBinding)` takes its locale from the one selection.
