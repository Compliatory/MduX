# ADR-034: Colour is never the only carrier of a state

## Status
**Proposed** (maintainer acceptance). Epic #388 child G2, issue #446.

## Context

A state distinguished by tint alone is unreadable for an operator with a colour-vision deficiency, on a
dimmed or monochrome display, or in a theme where two tokens converge (#432 records that `Nominal` and
`Alert` are weakly separated for protan vision). ADR-031 gave every interaction and data-quality state a
mark with a distinct shape. Nothing held an authored state set - a `StatusIndicator`'s `states:` and
`colors:` - to the same rule: the same key could be listed twice in two colours, or two keys could read
alike in one translation.

## Medical Device Considerations

- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  How an operator tells states apart is a use-related matter. This is an engineering rule, not a
  usability finding; nothing was evaluated with users.
- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** Misreading a device or
  alarm state is the hazard. The rule removes one cause at build time and states the one it leaves.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The checks are host-side; the governed runtime
  is unchanged.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Two states whose colour tokens differ must draw different text.** One key in two colours is refused
   by semantic analysis, so `mdux-medui-check` and the compiler both report it. Two different keys are
   compared by the compiler in every approved locale, as drawn: the inked glyphs relative to the ink box,
   which is how the runtime places a run, so surrounding spaces do not tell two states apart.
2. **The diagnostic is `MDUX-X002`**, a local extension (ADR-027 D3, draft A2-DRAFT-G2) until the
   contract allocates a code.
3. **Each dictionary entry states its carriers.** `grammar.json` lists, per component, each closed set of
   states, the non-colour carrier (`keyed-text` or `shape`) and what holds it; the component inventory
   records the same and `check_component_inventory.py` refuses a disagreement. A later component with a
   per-state appearance (choice controls, zone bands, alarm priorities, device status) states its carrier
   there and extends the check with it.
4. **States sharing one colour are not refused.** Colour carries nothing between them, so the rule is
   silent; whether two indistinguishable states are a defect in itself is left to review.
5. **A state bound with no locale is a declared limitation, not a refusal.** The runtime draws such a
   `StatusIndicator` as its opaque tint, and `EcgClassifierExample` does exactly that because it opens no
   files. It is recorded in that program, in `docs/architecture.md` and in the inventory.

## Alternatives Considered

- **Refuse a state bound without a locale at run time.** Stronger, and not done here: it changes the
  governed runtime's behaviour (#255, #259) and needs the demonstrator to bind a text package, for which
  there is no `constexpr` emitter. It remains open.
- **Compare translations as strings in the baker.** Rejected: it would miss differences that ink nothing,
  and the baker does not know which keys form a state set.
- **A simulated colour-vision check of each theme's state tokens.** Optional in the issue and not done: no
  qualified, deterministic transform is available in the tree.

## Consequences

### Positive
- An authored state set that depends on colour no longer compiles.

### Negative
- Glyphs that merely look alike (for example across Latin and Cyrillic) are compared by font glyph index
  and pass.
- Words that differ by very little (`Class 1`, `Class 2`) pass: the rule asks for a difference, not for a
  conspicuous one.
- The run-time gap of decision 5 stays.

### Risks
- A new component with per-state appearance is added without extending the check. Mitigation: its carrier
  must be stated in the grammar and the inventory, which is where a reviewer sees the question.

## Implementation Notes

`tools/medui/Semantic.cpp` (one key, two colours), `tools/medui/Carrier.cpp` (per locale), the carrier
table in `tools/medui/Grammar.cpp` (`grammarSchemaVersion` 3), `tests/medui/CarrierTests.cpp`. The
committed screens pass: `classifier-state` has four distinct words in all four locales.

## References
- [ADR-031](ADR-031-interaction-and-data-quality-states.md), [ADR-032](ADR-032-theme-colour-encoding-and-legible-presentation.md),
  [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md)
- Epic #388, issue #446

## Approval
- **Decision Date**: 2026-12-07 (proposed)
- **Approved By**: pending maintainer review
