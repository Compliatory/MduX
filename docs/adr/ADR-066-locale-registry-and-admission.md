# ADR-066: A generated locale registry, and admission kept apart from approval

## Status
**Accepted** (2026-12-10, by maintainer instruction). Epic #388 child F14, issue #559. Implements the `docs/i18n/locales.json` of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D5. No contract change, no new locale.

## Context

ADR-028 D5 lists seven pieces of evidence (L1-L7) behind "approved for a locale" and names the file that records
them. Until now approval was a locale id in a font recipe's `[locales]`. D5 expected the evidence of the existing
locales to be complete before a gate checked it. It is not: `GPOS` kerning is not implemented, no native reader has
reviewed a corpus, and approval records are #558. A gate on approval alone would refuse every committed locale.

## Decision

1. **`docs/i18n/locales.json` is generated** by `tools/docs-lint/generate_locale_registry.py` from the recipes, the
   committed font and text packages, the screen bundles and the corpora. What the tree cannot state - tier, script,
   direction, features, hazard control status, a review, an approval record - is written in
   `docs/i18n/locales.toml`. `docs/i18n/locales.schema.json` fixes the shape.
2. **`approved` is computed** and is false while one gap is listed. Nothing writes it by hand. An approval record
   counts only while it is a JSON object with a `reviewer` and a `date` whose `fonts` and `packages` name, with their digests, exactly the
   packages the locale has: a changed one withdraws the approval (ADR-028 D5). L5 holds only when every screen that approves a text
   package of the locale is verified in it, by a plan that records each input the screen needs once, as committed, and
   holds every outcome it has there, and admission covers committed keyboard packages too. A record that no longer
   matches also fails the gate since [ADR-067](ADR-067-translation-exchange-approval-and-pseudo-locale.md), which fixes
   its members.
3. **`admission` is separate.** A recipe or committed package may name only a locale the registry lists with an
   admission. `ADR-010` is the one admission: the four locales approved before this registry, whose evidence is owed.
   It covers those four and no other: a new locale needs a new admission value, which is a change to the generator,
   its schema and an ADR.
4. **The gate is the `Lint` job.** An unlisted locale or a stale registry fails it. The compiler, the preview server
   and the device are unchanged: they read recipes and committed packages, which the gate covers.
5. **Each locale has a fixture corpus**, `tests/vectors/locales/<locale>.json`, which `text_tools_spec` bakes as
   that locale. Its provenance is the baker's own output: it pins behaviour and does not show the shaping is right.
   A review names the corpus digest and the `fonts` and `packages` it was made against, so changing the corpus or
   re-baking a package withdraws it. A locale's `packages` are its text and keyboard packages.
6. **The two rendered obligations are the two mandatory text checks.** `LocalizedTextPresence` holds every glyph to
   the position the build gave it, so a reordered value fails; `InkContainment` holds a run, stacked marks included,
   inside its node. `tests/verify/TextCheckTests.cpp` breaks each. The mirrored arrangement's never-mirror rule is
   `VUI017` (ADR-056).

## Alternatives Considered

- **Refuse every locale whose evidence is short.** It follows D5's wording and leaves nothing buildable.
- **Record the existing locales as approved.** A claim the evidence does not support.
- **Read the registry in the compiler.** A second gate on the same facts, and it would put a documentation file in
  the bake's inputs.

## Consequences

- A change to a committed text or font package changes its digest in the registry: run the generator and commit.
- Open: the line boxes of a wrapped run are not witnessed (a mark may reach the neighbouring line inside the node),
  so `HAZ-SCRIPT-002` stays partial; no right-to-left locale exists to exercise visual order on a committed screen.

## Medical Device Considerations

`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`: the registry records the control status of
`HAZ-SCRIPT-002`, `-009` and `-010` per locale. It is a record of evidence, not an approval, a validation or a
conformity claim.

## References

- Issues #559, #558; epic #388; [ADR-039](ADR-039-mark-positioning-and-normalisation.md),
  [ADR-052](ADR-052-bidirectional-text-resolved-at-bake-time.md), [ADR-056](ADR-056-right-to-left-layout-variant.md)
