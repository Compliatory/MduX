# ADR-080: Time-critical displays over fixed duration formats

## Status
Proposed

## Context
Epic #388 child E9 (#545, drafted as A2-DRAFT-E9) adds the elapsed and remaining times a procedure is run by: a timer,
a countdown and a stopwatch. `Clock` shows the time of day and `NumericDisplay` a measurement; neither says whether a
duration counts up or down, whether it is running, or that it has run out. A duration read as the wrong one of those,
a truncated duration and a frozen one read as running are the hazards. Questions needing a decision: the closed set of
formats, what the host states, how elapsed and remaining time are rounded and told apart, what an expired countdown is,
what is refused, and who knows that a value is old.

## Medical Device Considerations
- IEC 62366: the marks, their size, the rounding and whether each state is read correctly at the intended distance
  need usability and clinical review. None has been made here.
- IEC 62304: bindings, refusals, run states, compile checks and no-allocation are covered by `tests/medui/`; each
  component is on the committed `timer-panel` screen and on `gallery-readings` and verified by `mdux-verify-ui`; the scenario
  `timer-panel-boundaries` crosses a minute, an hour and an expiry on injected time.
- Risk management: records in `software_development_file/records/time-critical-displays.json`.
- Cybersecurity: no change.
- No conformity to any standard is claimed and no standard's text is reproduced (ADR-006). The committed values are
  demonstration figures.

| Failure mode | Control |
|---|---|
| Remaining time read as elapsed | The component states the meaning, the host states it again per value and a disagreement refuses the frame; a direction mark is always drawn. |
| Digits truncated or wrapped | A duration past its format refuses the frame; the digits are measured at build time in every approved locale. |
| A stopped or expired time read as running | The run state is bound, never inferred; stopped and expired add a mark of their own shape, expired also a frame. |
| A countdown at 00:00 read as still running | Zero and `Expired` imply each other; time left is rounded up, so 00:00 never shows while time remains. |
| An old value read as current | The host states `Stale` (ADR-031); see the residual hazard under Consequences. |
| Time invented by the device | The component holds no clock, counter or previous value. |

## Decision
1. **Three components** (ADR-027 D3, local extensions): `Timer`, `Countdown` and `Stopwatch`, each with `source`,
   `format`, `color` and optionally `requirement`. They share one payload, `DurationSpec`, one binding and one draw
   path. A `Countdown` shows remaining time; a `Timer` and a `Stopwatch` show elapsed time. `Timer` and `Stopwatch`
   draw alike: they differ in name and in what the product traces to them. There is no `typography` field.
2. **`duration_format`** is closed: `MinutesSeconds` (`MM:SS`, at most 99:59) and `HoursMinutesSeconds` (`HH:MM:SS`,
   at most 99:59:59). The pattern, digits and separator are the locale's (ADR-051), measured at build time as a
   `Clock` pattern, so no new exception to ADR-010 decision 4 is made. The field order is not mirrored or reordered.
3. **The host binds, per node**, a `DurationSlot`: the meaning (`Elapsed` or `Remaining`), the run state (`Running`,
   `Stopped` or `Expired`) and the duration in whole milliseconds. Nothing has a default.
4. **Rounding.** Elapsed time is truncated to the second; remaining time is rounded up to the second.
5. **Expiry** is a state of its own, not just 00:00: a `Countdown` is zero exactly when it is `Expired`, and only a
   `Countdown` can be. It draws 00:00, a solid square mark and a frame around the display. Nothing flashes.
6. **Marks.** A triangle gives the direction (up elapsed, down remaining); two bars mean stopped; the square means
   expired. They are the same colour as the digits and differ by shape (ADR-034). They are rectangles of this
   project's own design, not symbols taken from a standard.
7. **Refusals**, each for the whole frame: a negative duration, one past the format, a meaning that is not the
   component's, an unknown run state, `Expired` outside a countdown, a countdown whose zero and `Expired` disagree,
   a duplicate or unknown node, and a slot that changed target after it was bound. `render()` checks the bound
   values again, so storage rewritten after `create()` is not trusted.
8. **No value** (unbound, or no text bound) draws an opaque field with no digits and no marks, as `NumericDisplay`
   does.
9. **Time is injected.** The component reads no clock. The replay host used by scenarios derives a bound duration
   from the batch time of the bind (ADR-020) and leaves a display unbound if an update is dated before it.
10. **Placement.** A duration is a live value: nothing may be drawn over it (`layerMayCover()`), so it may not be
    hidden on a page or step either. It takes no input and has no focus stop.
11. **Verification of the tint.** A bound duration paints its field at partial coverage and its digits and marks in
    the same tint over it, so a golden `ColorHash` allows two device composites for it, as for a reading bound to a
    sample (#521), in `mdux-verify-ui`'s static and state frames and in `mdux-verify-scenario`'s captures. An unbound
    one keeps one: it is a single opaque write. Drivers round the two blends differently; run these checks under
    lavapipe as well as a hardware driver.

## Admission (ADR-026)
Contract, schema, cost, no-allocation, refusals, verification, locales, lifecycle record and tooling are covered as
the component inventory records; it takes no input. No dedicated pixel test pins the marks, and a local extension has
no vector in the pinned corpus, so all three stay `provisional`.

## Consequences
- **Residual hazard.** The device cannot tell that a host has stopped updating: a value bound `Running` and never
  rewritten looks running. Detecting it, and stating `Stale`, is the host's responsibility (ADR-031). A screen may
  require every value to state its data quality (`[dataQuality]`, ADR-063); this ADR does not make it do so.
- A product needing tenths of a second, days, or a countdown that continues below zero as overtime cannot say so.
- The set of formats, the marks, the rounding and the local diagnostics need a shared-contract change when pinned.

## Alternatives considered
- **A `NumericDisplay` template `##:##`.** It states neither direction nor run state, and the host would format time.
- **The component counting from a start instant.** It needs a clock in the device runtime and makes a stalled source
  look running; the host already owns the time.
- **Expired as 00:00 alone.** A countdown that has just reached zero and one that expired would look the same.
- **Colour or flashing for stopped and expired.** Colour alone is refused by ADR-034; flashing is an alarm
  presentation (ADR-062), which a timer is not.

## References
- ADR-010, ADR-020, ADR-031, ADR-034, ADR-051, ADR-052, ADR-056, ADR-063, ADR-068.
