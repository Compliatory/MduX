# ADR-081: Device status as a closed family

## Status
Proposed

## Context
Epic #388 child E10 (#546, drafted as A2-DRAFT-E10) adds the state of the device itself: battery, mains,
connectivity, signal quality and storage. `StatusIndicator` shows a state as a word on a tinted face and `Icon` a
fixed symbol; neither ties a symbol to a state. The hazards are a state told apart by tint alone, and a status that
nobody has reported, or that is old, read as healthy. Questions needing a decision: what an unreported or stale
status draws, whether a kind fixes a minimum state list, what makes two states distinct, and what is refused.

## Medical Device Considerations
- IEC 62366: the symbols, the words, their size and whether each state is read correctly at the intended distance
  need usability and clinical review. None has been made here. The symbols are this project's own drawings and are
  not the symbols of any standard.
- IEC 62304: bindings, refusals, package validation, compile checks and no-allocation are covered by
  `tests/medui/`; one `DeviceStatus` per kind is on the committed `gallery-readings` screen and every state of each is
  verified by `mdux-verify-ui` in every committed theme and locale.
- Risk management: records in `software_development_file/records/device-status.json`.
- Cybersecurity: no change.
- No conformity to any standard is claimed and no standard's text is reproduced (ADR-006).

| Failure mode | Control |
|---|---|
| A state told apart by colour alone | Each state has its own word in every approved locale and its own symbol drawing; both are refused otherwise. |
| An unreported status read as healthy | Unbound draws the neutral face with no symbol, word or tint. It never shows the first state. |
| A stale, invalid or out-of-range status read as healthy | The same empty face under the quality mark; the bound state is withheld. |
| An index outside the list drawn as some state | The binding and the frame are refused. |
| A symbol or word of one state with the tint of another | One index selects all three; the lists are required to have one entry per state. |
| The status hidden by something over it | It may not be covered by a layer or popup, nor held on a page, step or drawer. |

## Decision
1. **One component** (ADR-027 D3, local extension), `DeviceStatus`: `kind`, `source`, `requirement`, `states`
   (text keys) and `icons` (symbol ids), optionally `colors`. `kind` is the closed set `device_status`: `Battery`,
   `Mains`, `Connectivity`, `SignalQuality`, `Storage`. The lists run in step.
2. **No kind fixes a minimum state list.** A product's battery may report two levels or six. At most 8 states are
   accepted (`maxDeviceStates`). Whether a kind should require particular states (for instance that `Battery` has a
   low one) is a clinical review question and is **not decided** here.
3. **The host binds the state** with the `StatusBinding` `StatusIndicator` uses: one index per node. It selects the
   symbol, the word and the tint together.
4. **A status that is not reported, or not vouched for, shows no state.** With no slot, or with a data quality other
   than `Valid`, the node draws its neutral face (`Theme.Colors.Neutral`) and nothing of any state; the ADR-031 mark
   is drawn over it. This is deliberately stricter than ADR-031's default, which marks a value and keeps it: a marked
   "battery full" still reads as a full battery.
5. **Distinctness.** Two states may not share a text key, draw the same text in an approved locale, or share a symbol
   drawing. A drawing is the pixels a symbol covers, not its rectangle list: it is compared aligned on its ink, in both
   the left-to-right and the right-to-left arrangement. The compiler refuses with `MDUX-X002` when their tints differ and `MDUX-X057` otherwise, and `validate()`
   refuses a package with a repeated key or drawing.
6. **`colors` is optional.** Without it every state is on the neutral face and is told apart by symbol and word.
7. **Layout.** A square symbol area at the start of the node, the word in the rest, as an `IconButton` with
   `label_placement: End`. Each symbol is the largest baked size that fits and its geometry is copied into the
   compiled screen (ADR-036), so the device reads no symbol package. Under the right-to-left variant the two areas
   swap; a symbol is reflected only when its recipe marks it `directional` (ADR-056).
8. **Placement.** A device status is a live value: nothing may be drawn over it (`layerMayCover()`), so it may not be
   hidden on a page, step or drawer either. It takes no input and has no focus stop.

## Admission (ADR-026)
Contract, schema, cost, no-allocation, refusals, verification, locales, lifecycle record and tooling are covered as
the component inventory records; it takes no input. No dedicated pixel test pins the symbols, and a local extension
has no vector in the pinned corpus, so it stays `provisional`.

## Consequences
- **Residual hazard.** The device cannot tell that a host has stopped updating: a state bound once and never
  rewritten looks current. Stating `Stale` is the host's responsibility (ADR-031). A screen may require every value to
  state its data quality (`[dataQuality]`, ADR-063).
- **Residual hazard.** Nothing draws attention to a change. A low battery or a lost link that needs attention is an
  alarm condition for the host to raise (ADR-062); this component does not raise one.
- An empty face is quieter than a fault. A product that must be told that a status is unknown needs a state of its
  own that says so, which the host selects.
- The kind set, the member set and `MDUX-X057` need a shared-contract change when pinned.

## Alternatives considered
- **A `StatusIndicator` beside an `Icon`.** The two would be bound apart and could disagree.
- **Keep the last state under the stale mark** (the ADR-031 default). Refused: it can read as healthy.
- **A built-in "unknown" word and symbol.** It would need a string in every product's text packages that the screen
  never authored. The empty face and the mark say that nothing is shown without inventing one.
- **Minimum state lists per kind now.** It would encode a clinical judgement nobody has made.

## References
- ADR-010, ADR-027, ADR-031, ADR-034, ADR-036, ADR-056, ADR-063, ADR-068.
