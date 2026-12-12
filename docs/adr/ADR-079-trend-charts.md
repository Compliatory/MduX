# ADR-079: Trend charts over a host-supplied time axis

## Status
Proposed

## Context
Epic #388 child E8 (#544, drafted as A2-DRAFT-E8) adds the history a patient monitor shows beside its live values:
minutes to hours of one or a few measurements against time, with the times something happened. ADR-046's charts have
a numeric x axis fixed at build time; a time axis moves, its labels are written in the locale's way, and an interval
without data must stay empty. A point at the wrong time, a gap read as data and a marker read as data are the hazards.
Questions needing a decision: whether this is a fourth chart kind, who states the instant, how ticks and labels are
chosen, when two samples may be joined, what an event marker is, and what is refused.

## Medical Device Considerations
- IEC 62366: the layout, the symbols, the label formats, the spans and join intervals and whether a history of this
  size can be read at a given distance need usability and clinical review. None has been made here.
- IEC 62304: bindings, refusals, the compiled axis and no-allocation are covered by `tests/medui/`; markers, joined
  and empty columns, events, time labels and the date by `mdux-verify-ui` (`VUI025`) on `trend-panel` and
  `gallery-charts`.
- Risk management: records in `software_development_file/records/trend-charts.json`.
- Cybersecurity: no change.
- No conformity to any monitoring standard is claimed and no standard's text is reproduced (ADR-006). The committed
  series, spans and intervals are demonstration figures.

| Failure mode | Control |
|---|---|
| A gap read as data | Only two measured samples at most `max_interval` apart are joined; a missing sample is a state of its own; nothing is extended to either edge. |
| A point at the wrong time | The column follows from the sample's instant, the bound right edge and the compiled span; labels are formatted from the same edge. |
| A marker read as data | A symbol and a words row above the plot, a dashed line, never a point of a series; told apart by shape and words, not colour. |
| Old data read as current | The right edge is the host's instant, written in time and date; data quality (ADR-031) marks the whole chart. |
| Data of another window shown at an edge | A sample or event outside the span refuses the frame; nothing is clamped. |
| A date taken for another | The right edge's date is always written, the left edge's too when it differs. |
| A history mirrored | The time axis runs left to right in both arrangements (ADR-056). |

## Decision
1. **A fourth `ChartKind`** (ADR-027 D3, local extension): `TrendChart` reuses ADR-046's plot, y axis, grid, series,
   markers and `validate()` re-derivation. Its data is bound by a `TrendBinding` of its own; `ChartBinding` refuses it.
2. **Fields**: `source`, `series` (1 to 4), `max_points` (1 to 256), `time_span` (whole minutes, 5 min to 24 h),
   `time_format` (`TimeSeconds` or `Time12`), `max_interval` (whole seconds, at most the span), `y_min`, `y_max`,
   `colors`, `axis_color`, and optionally `grid`, `markers` (1 to 8 text keys) and `requirement`. `time_format`,
   `max_interval` and `axis_color` are not in the draft. Neither interval nor format has a default.
3. **The host states the right edge** each frame as an instant in seconds on its own scale and the civil time of that
   instant. Samples and events are instants on the same scale. The device converts nothing but the civil time of an
   earlier instant on the proleptic Gregorian calendar, in the right edge's offset from UTC. A change of offset inside
   the span (daylight saving time) therefore labels the earlier times in the later offset.
4. **Ticks are compiled.** The spacing is the first of 1, 2, 5, 10, 15, 20, 30 minutes and 1, 2, 3, 4, 6, 12 hours
   that divides the span exactly, gives at most 6 intervals and leaves a label's width between two ticks; failing all,
   the two ends. `validate()` re-derives positions and label boxes. A label is the compiled box centred on its tick;
   its words are the locale's (ADR-051), measured at build time in every approved locale.
5. **Dates** use `DateAbbreviated`: the right edge's at the right, the left edge's at the left when the day differs.
6. **A sample is `Measured` or `Missing`.** `Unstated`, the aggregate default, is refused. Samples of a series are
   strictly increasing in time; a measured one is finite.
7. **Two samples are joined** only when both are measured and at most `max_interval` apart. The limit is the screen's,
   reviewed with it, not a period the host states: a host that stopped sampling cannot widen it. Every measured sample
   is drawn as its series' marker, so an isolated one is seen.
8. **Events** are `{instant, marker}`, at most 4 a frame, in time order, none twice. Each has a row above the plot with
   its symbol, its keyed words and its time, and a dashed line at its instant under a symbol of the same shape. The
   four symbols belong to the rows, not to the kinds: the words tell the kinds apart, and two kinds drawing the same
   words in a locale are refused (`MDUX-X056`).
9. **Outside the span is refused**, sample or event, and so is an instant after the right edge: the host trims its
   history as the edge moves.
10. **A finite value beyond the y range** is drawn at the rail, as on the other charts, and is not marked.
11. **Unbound** draws the frame, grid, axes and y numbers and no time.
12. **Cost** (ADR-068): bounded from `max_points`, the series, the tick count and the four event rows.

## Alternatives Considered
- **A component of its own**, as `SweepWaveform` is. Rejected: axes, grid, series, marks and their verification are
  those of a chart.
- **Samples at a declared period, by index.** Rejected: a dropped sample would shift all that follow in time.
- **Join across the interval the host states.** Rejected, decision 7.
- **Clamp an event to the nearer edge.** Rejected: it would show an event at a time it did not happen.
- **A symbol per marker kind.** Rejected for now: eight shapes legible at 9 px are not available.
- **Relative times (`-2 h`).** Rejected: events are recorded by clock time.

## Consequences
- The host keeps and trims the history; the device holds none between frames.
- A narrow node has few ticks, as little as the two ends.
- Labels carry seconds, since no locale format without them is among the closed set.
- A clipped value is not told from one at the rail.
- A trend takes no operator input: no cursor, zoom or scroll.

## References
- ADR-027, ADR-031, ADR-046, ADR-051, ADR-056, ADR-058, ADR-063, ADR-068; #388, #491, #544.
