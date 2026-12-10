# ADR-064: A parameter's value, unit, limits and alarm state are one compiled node

## Status
**Proposed** (maintainer acceptance; the arrangement also awaits clinical and usability review). Epic #388 child E2,
issue #538. Implements `A2-DRAFT-E2` as a local extension.

## Context

A screen could already show a value with `NumericDisplay`, a label beside it and an alarm elsewhere. Nothing then
holds them together: an edit moves the unit away from its number, or puts one parameter's limits under another's.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** `HAZ-IP-PARAM-01` (wrong unit),
  `-02` (another parameter's limits) and `-03` (a stale tile read as live). No severity or acceptability is
  assigned here.
- **`IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`.** The arrangement has
  had no formative or summative evaluation.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The solver and the refusals are governed code:
  `noexcept`, no allocation, asked before anything of the tile is drawn.
- No conformity to IEC 60601-1-8 is claimed, and this ADR establishes no certification, validation or compliance
  claim.

## Decision

1. **One component, `ParameterTile`, with no children and no part that can be authored on its own.** The
   arrangement is solved from the rectangle alone by `parameterTileLayout()`: label, alarm mark and alarm word in
   the header; the value with its unit at the start of the body; the high limit above the low one at its end, each
   with a bar saying which it is. A rectangle too small for it is refused at build time.
2. **The unit is part of the number.** `unit:` names a unit of the baked table, and the template's rendering must
   end with that unit's symbol; the value is drawn from the template as one run. The host's `ParameterSlot`
   states the rendering it believes it is feeding, and another unit is refused (`ReadingUnitMismatch`).
   The compiled tile carries the template's rendering, and any other shape is refused
   (`ParameterRenderingMismatch`): the same unit with a moved point would show the value at another scale.
   A recipe whose screen holds a tile must declare its `[samples]`, so the verifier always draws it bound.
3. **Limits belong to the node.** The host supplies `low` and `high` in the same slot as the value, keyed by the
   node; `limits_source` names where they come from. They are written in the value's template.
4. **Nothing is adjusted.** A value or limit that is negative or too wide for the template, `low` above `high`, an
   alarm outside `AlarmPriority` or a slot naming no tile is refused, and `render()` asks again of a held binding.
5. **The alarm state is ADR-062's.** The closed priority set, its three words, its mark and its flash period over
   injected time; an acknowledged alarm does not flash and is drawn differently. A tile in alarm with no bound
   text is refused (`ParameterTextUnbound`): an alarm is never drawn without its identifying words.
6. **Data quality covers the whole node**, through `StateBinding` as for any other bound component, and a screen
   declaring `[dataQuality] stated = true` (ADR-063) requires it of every tile.
7. **Absent is not zero.** An unbound tile draws nothing; a slot without a value, limit or alarm draws nothing in
   that place.
8. **Verification.** `mdux-verify-ui` renders each tile bound and unbound, at every alarm priority and flash phase,
   in every approved locale (`VUI022`).

## Alternatives Considered

- **A container of `Label` and `NumericDisplay` children.** Rejected: it is the composition the hazards come from.
- **The tile decides the alarm from the value and its limits.** Rejected: alarm detection belongs to the host
  system, and the device would hold a second, untraced alarm rule.
- **Compile-time limits.** Rejected: limits are adjusted per patient and session.

## Consequences

- The arrangement is fixed; a product wanting another one needs another component.
- The tile does not check that the value lies within its limits, nor that the alarm state agrees with them.
- A `ParameterTile` marked `@safety_critical` is painted only once its parameter is bound; the scenario replay host
  binds none.
- A local extension: the pinned MedUI corpus has no vector for it.

## References

- [`A2-DRAFT-E2`](../parity/dictionary-extension/A2-DRAFT-E-clinical.md), ADR-062, ADR-063.
- `software_development_file/records/parameter-tile.json`.
