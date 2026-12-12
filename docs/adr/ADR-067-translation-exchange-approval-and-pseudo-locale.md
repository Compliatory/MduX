# ADR-067: Translation exchange, approval records, a pseudo-locale gate and a review catalogue

## Status
**Accepted** (2026-12-10, by maintainer instruction). Epic #388 child F13, issue #558. Produces evidence item L6 of
[ADR-028](ADR-028-script-support-shaping-in-the-baker.md) D5. No contract change, no new locale, and no
approval record: nobody has reviewed a translation.

## Context

Translations are TOML text recipes edited by hand. Nothing recorded who reviewed a locale's clinical wording or
against which packages, and a layout's tolerance to a longer translation showed only when one overflowed.

## Decision

1. **The exchange format is XLIFF 2.0**, a subset (`tools/i18n/exchange.py`): one `<file>` per text recipe family,
   one `<unit>` of one `<segment>` per string, with a `context` note giving screen, node, component, box and any
   wrap width and line limit. Import refuses a document type, inline codes, a source that is not the tree's, an
   empty target and changed placeholders, and writes nothing if anything is refused. It rewrites only the literals
   whose value changed, so a round trip changes no byte. It bakes nothing: the baker and the budgets judge as
   before.
2. **An approval record** is `software_development_file/translation-approvals/<locale>.json`: reviewer,
   competence, date, the font, text and keyboard packages with their digests, a digest per string, and a digest per source (en-US) string it translates. `exchange.py record`
   writes it from what a named person states; `docs/i18n/locales.toml` names it. A record that no longer matches
   the locale **fails the `Lint` job** and names the strings that changed. This replaces ADR-066 decision 2's gap
   alone. A re-bake that changes a package's bytes withdraws the approval even when no string changed.
3. **The pseudo-locale is the source locale, transformed**, not a locale of its own: `tools/i18n/pseudo.py` copies
   `recipes/` and `generated/` into the build tree, accents each en-US string with letters the recipe's fonts
   bake, lengthens its letters by **1.3** (abbreviations, day periods and field names are only accented), re-bakes
   the text packages, compiles the screen and runs `mdux-verify-ui` on it. Each committed screen has a
   `verify.screen.<id>.pseudo` test. Nothing it writes is committed, shipped or approvable. The factor is a
   demonstration figure, not a study of any language. It is not wrapped bidirectionally: no right-to-left locale
   exists.
4. **Two lints**, `mdux-medui-check --translations`: `MDUX-X035` for a string left as the source wrote it and
   `MDUX-X036` for a glossary term the translation does not use. `docs/i18n/glossary/<locale>.toml` holds both;
   `medui_tools_spec` runs them over every committed recipe. The glossaries hold no clinical term.
5. **The review catalogue** is `tools/i18n/catalogue.py`: `mdux-verify-ui`'s frames of every screen in every
   locale beside en-US, with both strings, as one local HTML page. It uses the verifier rather than
   `mdux-preview` (ADR-024), which needs the optional preview build and fixtures typed per screen.
6. **No machine translation**, and nothing is sent anywhere.

## Alternatives Considered

- **PO or CSV.** No standard place for context and no declared source and target languages in CSV.
- **A separate pseudo locale id.** It would need a registry admission, plural rules and number formats, for a
  locale that must never exist.

## Consequences

- No locale has an approval record, so none is approved. The maintainer decided on 2026-12-10 to keep the locales
  admitted without records: issue #558's third acceptance item is not delivered and no follow-up is planned.
- The pseudo gate bakes and verifies each screen once more.

## Medical Device Considerations

`ISO 14971:2019 §7.1 Risk control option analysis`: the record and its lint control a silent change of reviewed
wording (`HAZ-SCRIPT-010`). A record is evidence that a review was stated, not the review, and no conformity,
validation or usability claim is made.

## References

- Issues #558, #559; epic #388; [ADR-066](ADR-066-locale-registry-and-admission.md)
