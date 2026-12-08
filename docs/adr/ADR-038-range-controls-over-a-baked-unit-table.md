# ADR-038: Range controls over a baked unit table

## Status
**Proposed** (maintainer acceptance). Epic #388 child B2, issue #450.

## Context

A screen could show a number (`NumericDisplay`) and take a choice from a closed list (ADR-037), and
could not let an operator set a quantity. A2-DRAFT-B2 proposes `Slider`, `Stepper` and `RangeSlider`
over integer or fixed-point bounds with a unit. What such a control shows can be read as a setting of
the device, and what a press asks for can change one.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The failure modes this
  decision introduces are listed in decision 10 as `HAZ-RANGE-001` to `HAZ-RANGE-005` and pointed at
  from the risk management file.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Nothing here was evaluated with users; slider resolution, zero padding and the stacking of two limits
  are usability questions.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: integer
  arithmetic only, no allocation, no value held between frames, no unit table read on a device.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Fixed-point integers.** `min`, `max` and `step` are written with the same number of fraction
   digits (a negative number is allowed) and compiled to `int64` counts of the last digit. The host
   binds integers, so a non-finite value cannot be expressed.
2. **A consistent grid or no screen.** `MDUX-X007` refuses `min` not below `max`, a step that is not
   positive or does not divide the range, and bounds of mixed kinds or fraction digits.
3. **The unit comes from a baked table and is part of the number.** `unit("ID")` names an entry of the
   `unit` evidence kind (`mdux-unitbake`), listed by the screen recipe's `[units]`; an unknown one is
   `MEDUI-E035`. The compiler writes sign column, digit slots, point, space and symbol into one
   `pattern`, so no rendering path draws the number without the unit. Symbols are printable ASCII
   without a space or `#`, plus the degree and micro signs since #496
   ([ADR-051](ADR-051-locale-aware-dynamic-values.md) decision 10). The screen report records the table's digest; the device reads no table.
4. **One unit per quantity.** The baker refuses a table with two units for one quantity name, until
   `HAZ-RANGE-001` is re-evaluated. The shipped table holds `mmHg`, `mL/h`, `%`,
   `°C` and `µg`.
5. **Values are refused, never repaired.** `RangeBinding` rejects a value outside the bounds, off the
   grid, or a low limit above a high one, before anything is drawn. A control with no value (or no
   bound text, hence no font) draws its face and track or buttons, and no number and no thumb.
6. **A `Stepper` states its end behaviour.** `wrap: Stop` or `wrap: Wrap`, required. Under `Stop`,
   `steppedValue()` answers `RangeAtEnd`, an observable refusal, and the spent button loses its
   outline. Hold-to-repeat is not implemented: B4 has not settled it.
7. **A slider is pressed on its track.** `resolvePress()` gives `PressAction::value`, the grid value
   under the coordinate, so a drag takes the value under the release; the number is not a target. A
   `RangeSlider` is two tracks, one per limit, and `PressLatch` activates neither on a drag from one
   to the other. A slider's travel is at least one pixel per grid step (`MEDUI-E051`).
8. **Keyboard.** `rangeKey()` maps `CaretLeft`/`CaretRight` to a step and `CaretHome`/`CaretEnd` to the
   ends, ignoring repeats and modified keys. `Enter` works a `Stepper`'s buttons only. Focus stops are
   one for a `Slider` and two for a `Stepper` and a `RangeSlider`.
9. **Local extensions.** The three components, `MDUX-X007` and the unit table are local until the
   contract defines them (ADR-027 D3, A2-DRAFT-B2). The five interaction states of ADR-031 apply;
   data quality does not, so a value in doubt is left unbound.
10. **Failure modes recorded.**

| Id | Failure | Control | Open |
|---|---|---|---|
| `HAZ-RANGE-001` | A value read in the wrong unit (mmHg taken for kPa) | Unit written with every value; one unit per quantity name in a table | A quantity is a declared name: two names for one quantity pass the baker, and a product's own tables need review |
| `HAZ-RANGE-002` | A value shown that is not the device's | Refused rather than snapped or clamped; unbound shows no number | Staleness is the host's decision |
| `HAZ-RANGE-003` | A setting changed to an unintended value | Track-only target, release value, explicit wrap policy, no repeat | No confirmation step; a 1px-per-step slider is hard to set exactly |
| `HAZ-RANGE-004` | A number misread through its format | Each locale's separators, minus and digits come from its text package, with no fallback (#496, [ADR-051](ADR-051-locale-aware-dynamic-values.md)) | Values are zero-padded (`07 mmHg`); a package declaring a convention its readers do not use passes |
| `HAZ-RANGE-005` | Low and high limits taken for each other | Crossed limits refused; low above, or left of, high | No words name the two limits |

## Consequences

- The verifier binds every range control to its middle value for the static frame, and the state
  matrix renders each state over the minimum, middle and maximum.
- A readout has no text key, so `mdux-verify-ui` compares each with the control drawn alone (painted over
  is a failure) and holds its ink against the screen's declared contrast minimum.
- Preview fixtures gain `ranges`, integers in the control's own counts.
- A recipe that lists `[units]` for a screen with no range control is refused.

## Alternatives considered

- **Floating-point values.** Rejected: rounding would decide whether a value is on the grid.
- **The unit as a separate `Label`.** Rejected: it can be moved, restyled or omitted apart from the
  number.
- **Snapping a bound value to the grid.** Rejected: the screen would show a setting the device is not
  in.
