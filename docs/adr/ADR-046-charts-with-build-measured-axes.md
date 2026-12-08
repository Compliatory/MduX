# ADR-046: Charts with build-measured axes

## Status
**Proposed** (maintainer acceptance). Epic #388 child C4, issue #491.

## Context

A2-DRAFT-C4 proposes `LineChart`, `BarChart` and `ScatterChart`. A chart is read as a whole: a point
off its value, one series taken for another, or a hole filled in by the drawing would each be read as
data. E8 builds on these and relies on a gap staying a gap.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The failure modes are
  listed in decision 9 as `HAZ-CHT-001` to `HAZ-CHT-005` and pointed at from the risk management file.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Nothing here was evaluated with users; markers, patterns, sizes and limits are provisional.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: caller-owned
  points, a pre-sized vertex budget, no allocation.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Everything but the data is placed at build time.** The plot rectangle is the node less fixed
   margins. Major ticks take the first of 5, 4, 2 or 1 divisions that divides the fixed-point range
   exactly and leaves room for the numbers, so every number is a value the axis really has. Tick
   positions and number boxes are compiled in, and `ScreenPackage::validate()` re-derives them.
2. **Gridlines** are `None`, `Major` (solid) or `MajorMinor` (adds dashed midlines), in `axis_color` at
   reduced alpha, so that no gridline reads as a series or as a line across a gap.
3. **Limits**: 4 series, 256 points, 12 categories, and axis bounds within 2^23 in their fixed-point units,
   so that a `float` sample tells every declared step from its neighbour (`MDUX-X013`). The compiler also holds the recipe's
   budget to what the charts record with every series full: `chartCost()` and the category words in their
   longest locale. What the screen's other nodes record is not counted, as no compiler check counts it.
4. **The binding** is one `ChartSlot` per series over caller-owned `ChartPoint`s, checked at creation
   and again on every frame. Refused: a series outside `series`, more points than `max_points`, a bar
   series not of one entry per category, a non-finite sample, an x outside its axis, and on a
   `LineChart` an x that does not strictly increase. A finite y beyond its range is saturated at the
   rail (ADR-026 AC-05); an x never is, since that would move a point in time.
5. **A gap is a gap.** A point with `present = false` has no marker, no bar and no line to either side.
6. **No data without numbers.** With no font bound nothing is plotted: an axis without its numbers
   would be read against any scale.
7. **Colour is never the only carrier** (ADR-034). Series are told apart by marker (filled square,
   hollow square, cross, two bars) and on a `BarChart` by pattern (solid, 2 px outline, outline with a
   centre stripe, double outline). A bar too short to hold a pattern is solid and is told apart by its
   place in its group. Two series may therefore share a colour.
8. **A bar starts at zero**, so a `BarChart`'s range holds zero (`MDUX-X007`): a bar cut off above zero
   exaggerates every difference. A zero value is one row on the baseline; a gap is nothing.
9. **Failure modes recorded.**

| Id | Failure | Control | Open |
|---|---|---|---|
| `HAZ-CHT-001` | A point or bar not where its value is | Ticks re-derived from values; `mdux-verify-ui` compares gridlines, markers, segments and bars (`VUI015`) | One fixed data set, not every value; resolution is one pixel of the plot |
| `HAZ-CHT-002` | One series read as another | Marker and pattern per series, besides colour | Dense series overlap their markers; short bars are told apart by place only |
| `HAZ-CHT-003` | A gap read as data | No marker, bar or segment; the verifier checks it | A gap in a `ScatterChart` is not visible at all |
| `HAZ-CHT-004` | A saturated sample read as a value at the limit | None beyond the declared range | Saturation is not marked; a host that must show it raises a data-quality state |
| `HAZ-CHT-005` | A series nothing names | Order of `colors`, markers and patterns is fixed | A chart draws no legend: naming the series is the screen author's |

10. **Local extensions**, until the contract defines them (ADR-027 D3, A2-DRAFT-C4). Beyond the draft,
    all three require `axis_color`. Series colours are held to the screen's contrast minima, as icons
    are. Category words stand on faces filled with the axis colour. Charts take the data-quality states
    of ADR-031 and no interaction state.

## Consequences

- `render()` takes a `ChartBinding`, and `NodePayload` gains one alternative.
- A chart has no single tint, so it takes no `ColorHash` golden.
- A screen with a chart declares contrast minima and an approved text package.

## Alternatives considered

- **Choosing the axis range from the data.** Rejected: the numbers would be formatted and laid out on
  the device, and the same value would move between frames.
- **Interpolating a gap, or dashing across it.** Rejected: either is a claim about a value nobody has.
- **Refusing series that share a colour.** Not needed: shape already separates them.
- **Saturating x.** Rejected: see decision 4.

## Scope limits

No ADR in this repository establishes certification, validation, production readiness, or
regulatory compliance. These records document engineering decisions and the reasoning behind them;
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
