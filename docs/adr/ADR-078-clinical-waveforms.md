# ADR-078: Swept clinical waveforms

## Status
Proposed

## Context
Epic #388 child E7 (#543, drafted as A2-DRAFT-E7) adds the waveform display of a patient monitor: several named
channels written left to right behind an erase bar, a grid at a stated paper speed and gain, and freeze.
`SignalTrace` (#257) draws one unnamed, untimed ring of samples across its whole node, newest at the right. A
waveform read against a grid is a measurement, and a stopped waveform read as a live one is a hazard. Questions
needing a decision: whether this extends `SignalTrace`, where the calibration figures live, what is refused, how time
places a sample, what freeze and clipping look like, and what the sweep costs.

## Medical Device Considerations
- IEC 62366: the layout, the erase bar width, the frozen wording and outline, the saturation mark and whether any
  paper speed or gain suits a use need usability and clinical review. None has been made here.
- IEC 62304: bindings, refusals, expansion and no-allocation are covered by `tests/medui/`; the grid positions, erase
  bar at several injected times, holes and the frozen state by `mdux-verify-ui` (`VUI024`) on `waveform-panel` and
  `gallery-streaming`.
- Risk management: records in `software_development_file/records/clinical-waveforms.json`.
- Cybersecurity: no change.
- No conformity to any particular standard for monitoring or electrocardiography is claimed, and no such standard's
  text or figures are reproduced (ADR-006). The committed paper speeds, gains and ranges are demonstration figures.

| Failure mode | Control |
|---|---|
| Frozen trace read as live | A word and a dashed outline, neither a colour; the picture is held at the freeze instant. |
| Old data read as current | Samples older than one sweep are not drawn; the erase bar separates new from old. |
| A loss of data drawn as signal | A hole longer than 1.5 sample periods is not joined and its columns stay blank. |
| A clipped trace read as its true amplitude | Saturation at the rail, drawn four rows thick. |
| One channel read as another | A name per channel, distinct keys and distinct drawn text in every locale. |
| A grid that does not mean what it says | Every figure declared and compiled; the grid is refused rather than rescaled. |
| Samples in another unit than the grid's | The host states the unit id with the samples; a mismatch is refused. |
| Waveform covered, hidden or mirrored | Never coverable by a popup or layer, refused inside tabs and drawers, never mirrored. |

## Decision
1. **A component of its own** (ADR-027 D3, local extension): `SweepWaveform`, payload `SweepSpec`, module
   `mdux.medui.sweep`. `SignalTrace` is unchanged and is not a one-channel case: it has no time base, no names and no
   scale, and giving it them would change what committed screens mean.
2. **Fields**: `width`, `height`, `stream_sources`, `labels`, `colors` (1 to 8, equal lengths), `sweep` (1 to 60 s),
   `erase_bar` (at least 4 px, at most a quarter of the plot), `grid` (`None` or `Calibrated`), and optionally
   `requirement`. A stream is bound once per screen; labels are distinct keys and draw distinct text, from each other
   and from the frozen word, in every locale (`MDUX-X006`, `MDUX-X055`).
3. **Calibration lives in the screen.** `grid: Calibrated` requires `grid_time` (per square, 10 ms to 10 s),
   `grid_amplitude` (per square, above zero), `grid_square_mm` (1 to 20), `unit` (from the unit table) and
   `amplitude_min` (the value on the bottom grid line); the recipe's `[panel]` pixel pitch gives the millimetre. Any
   figure missing is refused (`MDUX-X009`, `MEDUI-E002` for the pitch), and any given with `grid: None` is refused.
   The figures are reviewed and byte-verified with the screen. All channels of a node share one scale and unit.
4. **The sweep follows from the calibration**, not from the node: its width is `sweep / grid_time` squares. A node
   that cannot hold it, a square under 4 px or a band shorter than a square is `MDUX-X054`. Nothing is rescaled. Grid
   line `k` is at `k` squares from the left edge and the bottom row, rounded to the nearest pixel from the figures, so
   the error does not accumulate. The grid is true only on a panel of the declared pitch, which the device must ensure.
5. **Timed samples.** The host owns a ring of `{time in microseconds, value}`, strictly increasing, at most 8192 per
   channel, and states the sample period and the unit. A sample's time within the sweep gives its column. Time is the
   injected `MotionView::nowMs`; samples later than it are not drawn. The binding views host storage for one frame.
6. **Erase bar.** The `erase_bar` columns after the write column are blank, wrapping at the right edge. A sample from
   the previous sweep is drawn only ahead of the write column; anything older is not drawn.
7. **Holes stay holes.** Samples further apart than 1.5 periods are not joined, nor are samples of different sweeps.
   One rectangle is drawn per column, spanning its samples, so a spike narrower than a column survives. A hole
   narrower than a column is below what the display shows.
8. **Saturation** clamps at the rail and **is marked**: the clipped column is four rows thick, so a clipped peak is
   not the shape of a peak that reaches the rail. Clipping is decided from the sample against the rail values, before
   rounding to a row, so an excursion of less than half a pixel is marked too. A non-finite sample refuses the whole
   frame.
9. **Without a grid** the host gives a finite `minimum < maximum` with the samples, per channel and per frame, and no
   unit. With one, a host range is refused: the scale is the compiled one.
10. **Freeze** is a bound instant per channel (`frozenAtUs`; absent is live), not a field. The channel is drawn as it
    was at that instant, with the word `STR-SWEEP-FROZEN` and a dashed outline of its plot. An instant later than the
    frame's is refused. The ring must still hold the samples of that sweep: a host that overwrites them shows what is
    left, so freezing a copy is its obligation.
11. **Labelling.** The name is drawn in the channel's colour; a calibrated node writes the grid's `N ms` and
    `N <unit>` per square from the compiled figures, and a one-square marker beside each plot. `mV` joins the unit
    table as the quantity `voltage` (ADR-038).
12. **Unbound.** Without a text binding the node draws nothing, so no trace is shown without its name. A channel with
    no slot shows its grid and name and no line. The node draws a one-pixel frame, which its golden `Bounds` is held to.
13. **Never** mirrored (ADR-056), covered by a popup or modal layer, or placed where it can be hidden.
14. **Cost** (ADR-068): per channel one rectangle per column plus grid, marker, captions and frozen outline, bounded
    from the compiled figures and independent of the sample count.

## Alternatives Considered
- **Extend `SignalTrace`.** Rejected, decision 1.
- **Calibration bound by the host.** Rejected: a speed or gain nobody reviewed, absent from the screen's evidence.
- **Scale the grid to fill the node.** Rejected: the squares would no longer be the declared size.
- **Samples by index at a declared rate.** Rejected: a dropped sample would shift everything after it in time, and a
  loss of data could not be shown as one.
- **Clamp without a mark.** Rejected, decision 8.
- **Freeze by the host ceasing to push samples.** Rejected: the erase bar would sweep the picture away, and nothing
  would say why the trace stopped.

## Consequences
- A screen with a calibrated grid is tied to one panel pitch.
- The absolute level of a grid line (`amplitude_min` and above) is not written on the display; only the scale is.
- There is one grid level, no fine grid.
- Data quality (ADR-063) is stated for the node, not per channel.
- A committed unit table gains a unit, so every artifact that records its digest is re-baked.

## References
- ADR-027, ADR-038, ADR-056, ADR-058, ADR-063, ADR-068; #257, #388, #543.
