# ADR-063: A screen may require every bound value to state its data quality

## Status
**Proposed** (maintainer acceptance; the absent-member rule also awaits clinical review). Epic #388 child E3,
issue #539. Amends [ADR-031](ADR-031-interaction-and-data-quality-states.md) decision 2.

## Context

ADR-031 makes an unbound state slot `Valid`: a host that never says `Stale` shows every value as live. The
draft rule `A2-DRAFT-E3` refused an absent member instead. The two disagreed, and which components take a data
quality was a function body (`hasQuality()`) rather than a declared property, so a new component could show a
bound value with no quality and nothing would say so.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** `HAZ-IP-QUALITY-01`: a frozen
  or invalid value taken for a live one. No severity or acceptability is assigned here.
- **`IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`.** The marks differ
  without colour; that they are noticed is a summative-evaluation question this project does not answer.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The refusal is governed code: `noexcept`, no
  allocation, asked before anything is drawn.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **The rule is opted into per screen.** A recipe declaring `[dataQuality] stated = true` compiles a screen with
   `requiresStatedQuality`. The default stays ADR-031's, and a screen without the table keeps its bytes.
2. **On such a screen `render()` refuses an absent member** with `UnstatedDataQuality`, recording nothing:
   - every node that can show a data quality needs a `StateSlot`, whether or not a value is bound to it, so a
     host cannot satisfy the rule by binding nothing and the check does not depend on what each binding kind
     calls "bound";
   - every `Table` or `List` cell holding a value needs `TableCell::quality`, which is now optional. A cell with
     no value shows nothing and states nothing. All bound rows are checked, not only the page shown.
3. **`Valid` is then a statement of the host's.** The runtime still derives nothing from time.
4. **Applicability is declared for every component** in `grammar.json` (`dataQuality`: `node`, `cell`, or
   `excluded` with a reason). `check_component_inventory.py` refuses a component with no declaration or an
   unexplained exclusion, and a test holds the declaration to what `StateBinding` accepts on every committed
   screen. Excluded are components with no bound value, selections and range values that a host leaves unbound
   when in doubt (ADR-037, ADR-038 decision 9), and entry controls, whose value is the operator's own.
5. **A mark is held to luminance.** `StateMarkPresent` already compares luminance for node marks; the table
   check now does too, so each non-valid cell survives grey-scale conversion.
6. **Tools that check pixels hold the rule off.** `mdux-verify-ui` and its product composite render frames with
   no state bound; the flag changes what is refused, never what is drawn, so they clear it in their own copy.
   Hosts do not: the scenario replay and `mdux-preview` state what they are given and are refused otherwise. The
   preview takes an optional `quality` fixture and lists the members it needs.

## Alternatives Considered

- **Refuse everywhere**, as the draft did. Rejected by the maintainer: every existing host would stop drawing.
- **A host-side switch.** Rejected: a requirement of the product belongs to the compiled, reviewed screen.
- **Require a member only for bound nodes.** Rejected: a binding left out by mistake would pass.

## Consequences

- A screen can show that its host stated the quality of everything it displays. It cannot show that the
  statement is true: a host that always says `Valid` satisfies the rule.
- The `MEDUI-PROFILE-BINDING` and `PRESENTATION` vectors the draft names are **not provided**: the pinned MedUI
  release defines none for this rule.

## References
- [ADR-031](ADR-031-interaction-and-data-quality-states.md), [ADR-047](ADR-047-paged-tables-and-lists-with-per-cell-data-quality.md)
- `docs/parity/dictionary-extension/A2-DRAFT-E-clinical.md`, issue #539

## Approval
- **Decision Date**: 2026-12-10 (proposed; the opt-in form chosen by the maintainer)
- **Approved By**: pending maintainer review
