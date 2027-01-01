# ADR-030: Theme token families and baked, selectable themes

## Status
**Proposed** (maintainer acceptance). Epic #388 child A4, issue #398.

## Context

Before #398 the theme was eight colour names (ten since #432, which added `Background` and `Text`) (`Theme.Colors.*`) and one palette, a `constexpr` table
inside `mdux.medui.schema` (`themeColors`). A device that must offer a night mode or a high-contrast
mode could not be specified, and every component added by workstreams B-E would otherwise hard-code
its own sizes. Epic #388 asks for typography, spacing, radius and stroke-width tokens, for themes as
baked committed packages, and for more than one theme per product selected at run time from a closed
set the compiler knows.

Two constraints from earlier decisions bound the answer:

- **Layout is solved at compile time** ([ADR-011](ADR-011-deterministic-medui-compile-boundary.md)).
  A length decides where a rectangle is, so a length that varied with a run-time selection would need
  either a layout per selection or a layout on the device. Neither is permitted.
- **A screen records the identity of every package it was reviewed against**
  ([ADR-012](ADR-012-compiled-screen-artifacts.md), and the text and image manifests). Substituting a
  different, individually valid package after review must fail a check rather than pass quietly.

## Medical Device Considerations

- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.** Colour carries clinical
  meaning here: `Nominal`, `Alert` and `Fault` are the colour coding of a monitored value. A theme
  that changes them changes how an operator reads a reading, so a theme is reviewed by a person
  against the screen it colours, and it is part of the screen's approved identity rather than a
  free parameter. The contrast and colour-redundancy checks (workstream G) are **not** part of this
  change; until they land, "reviewed by eye" is the only check on a theme's legibility and the two
  non-reference themes say so.
- **`ISO 14971:2019 §7.1 Risk control option analysis`.** The hazard this decision creates is a screen shown in a
  theme nobody reviewed, or in the wrong theme because an index was silently defaulted. Both are
  controlled structurally: an index outside the closed set is refused, and a package that is not the
  approved one is refused. They are not controlled by documentation.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The theme package schema and `ThemeBinding`
  are governed code in `MduXCore`, std-only, `noexcept`, and allocate nothing on the paths a device
  runs. The recipe parser and baker are host tools and never enter the device link.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Five token families, two kinds.** *Colour* is selected at run time, by theme index. *Spacing,
   radius, stroke width and typography* are **governed constants resolved at compile time**: each is a
   closed table in `mdux.medui.schema` (`themeSpacing`, `themeRadius`, `themeStroke`,
   `themeTypography`) with a bounded-scan resolver beside it, exactly as `themeColors` and
   `resolveColorToken()` are. `docs/medui/grammar.json` publishes all five under `themeFamilies`,
   each with its resolution time, and `grammarSchemaVersion` is now 2.
   Governed code that draws a length under a token's name reads it from the table, at compile time; it never writes the
   number beside the name. Two functions did, and drew `Theme.Radius.Medium` as 4 px after the table said 6 (#649).
2. **The length and font families are theme-invariant.** Every theme of a product shares them. A theme
   that differed would be a different screen compiled against the same names; the screen's approval
   manifest is what refuses it. This is the consequence of ADR-011, stated as a decision so that a
   later "per-theme spacing" request meets a reason rather than a precedent.
3. **A theme is a baked, committed package.** `recipes/theme/<id>.toml` -> `mdux-themebake` ->
   `generated/theme/<id>/{package.json,report.json}`, byte-compared by `evidence.theme.<id>`
   ([ADR-007](ADR-007-evidence-pipeline-doctrine.md)), with the resolved options published as
   `docs/recipes/theme.schema.json`. A theme defines **every** governed colour token, once, in the
   governed order; the baker refuses a recipe that omits one (`THB005`) and the reader refuses a
   package that does, so nothing is ever completed from the default palette. Colours are RGBA8
   bytes - what a reviewer reads and a golden compares - and convert to the governed table's floats
   by division by 255.
4. **The closed set belongs to the screen.** A recipe's `[themes] packages` lists the approved
   packages in order; the compiler records each one's id and canonical digest in the screen package as
   `approvedThemes` (omitted when empty, so a screen with one appearance is byte-identical to before).
   The position in that list is the **theme index** a device selects with, and at most
   `maxApprovedThemes` (8) are admitted.
5. **Selection is a binding, proved once, by value.** `ThemeBinding::create(screen, themes, index)`
   takes the *whole* closed set, proves each member is the package the screen approved (id, canonical
   digest, order), and only then selects one. An index at or past the size is `UnknownTheme`; a package
   that is not the approved one, a partial set or a reordered set is `ThemeNotApproved`; neither is
   defaulted. The binding keeps the selected theme's colours (ten since #432) by value and no pointer into the
   caller's packages, and `render()` additionally refuses (`ThemeNotApproved`) a binding approved by a
   different screen. Switching theme is a new `create()`, and it - like drawing - allocates nothing:
   the digest is streamed rather than built from `write()`.
6. **An unbound frame is the governed palette**, as every frame was before #398. That is the legacy
   path of a screen compiled with no themes, not a defaulting of a refused selection. The reference
   screens list `light` first, and `light` is the governed palette byte for byte (a test holds it), so
   selecting index 0 changes nothing.
7. **Rendered verification is one run per theme.** `mdux-verify-ui --theme=<id>` renders and checks
   the screen with every token resolved through that committed package, authenticated against the
   manifest first; an id the screen does not approve is `VUI012`. A pass in `dark` is a claim about
   `dark` alone, so CTest registers `verify.screen.<id>.theme.<theme>` for each approved theme beside
   the governed-palette run, and `--theme` cannot be combined with `--medui-evidence-out`, whose
   envelope states the governed palette.
8. **The step names are MEDUI-DEC-013's, and a stroke has one width in every theme** (added for #648). That decision,
   which the pinned 0.4.0 contains, fixes the names of the steps and leaves their values to each product.
   - *Names.* Spacing is `None`, `XSmall`, `Small`, `Medium`, `Large`, `XLarge`; radius `None`, `Small`, `Medium`,
     `Large`; stroke `None`, `Thin`, `Medium`, `Thick`. Spacing lacked `XSmall` (2 px) and `XLarge` (32 px). Stroke
     had `Hairline`, `Thin` and `Thick`, so `Theme.Stroke.Thin` **changed meaning, from 2 px to 1**: what was `Hairline`
     is `Thin` and what was `Thin` is `Medium`, in one change with every use, so no drawn width moved. The typography
     roles still differ; [ADR-040](ADR-040-typography-roles-and-multi-page-atlases.md) decides those.
   - *Themes.* MEDUI-DEC-013 lets radius and stroke vary between themes, drawn inside the node's bounds under a
     product-wide stroke ceiling. It permits the variation and does not require it, so MduX keeps decision 2: every theme
     has the same widths, and proposes no change to MedUI. Nothing asks for a wider border in one theme today, and the
     draw cost and the pixels a state mark may use are computed from one width.
   - *What this leaves unmet.* The contract's view of a theme package lists the radius and stroke tokens of every theme
     and the ceiling. MduX's packages list colours only, and the lengths are in the schema beside them. That is one
     reason `MEDUI-PROFILE-THEMES` is not claimed; claiming it means writing both families and the ceiling into the
     package, and is the occasion to revisit this decision.

## Alternatives Considered

- **Per-theme lengths and fonts.** Rejected by ADR-011 as above. It would also make the closed set
  something a reviewer could not compare by reading one diff of eight colours.
- **A theme as a run-time-parsed file.** Rejected: a parser on the device, and an identity the screen
  could not record. The package is validated once, at start-up, by the same schema the baker used.
- **Letting the theme carry the screen's digest** (so the theme names its screen). Rejected as a cycle:
  the screen already records the theme's digest, and each pointing at the other cannot be baked. The
  screen owning the manifest is also the direction the text and image packages already use.
- **Defaulting an unknown index to theme 0.** Rejected: a device that selected a night mode it does not
  have must say so rather than show a day screen. This is the single clearest requirement in the issue.
- **A verifier that checks every approved theme in one run.** Considered; it multiplies the render
  scopes and so reshapes `verification.json` and the observation corpus built on it. One run per theme
  keeps the evidence artifact's shape and the claim of each run narrow.

## Consequences

### Positive
- A night or high-contrast mode is specifiable, baked, byte-verified and selectable without a rebuild
  of the screen's geometry.
- A theme cannot be swapped, reordered, partially supplied or indexed past its set without a refusal
  that names the cause.
- Theme switching allocates nothing, so a device may do it from a settings screen without a pool.

### Negative
- Typography has one role (`Theme.Typography.Body`, the committed `dejavu-ui` at 16 px), because the
  font pipeline bakes one size; the table and resolver exist so F2's several sizes add rows, not a
  mechanism. A role the product's font packages cannot supply is not listed.
- Nothing in `.medui` can *write* a spacing, radius, stroke or typography token yet. They are published
  and resolvable; the first consumers are the A3-backed components (radius, stroke), F2 (typography)
  and a follow-up to A6 (spacing in a layout block), each of which owes the contract change described
  in [A2-DRAFT-A4](../parity/dictionary-extension/A2-DRAFT-A4-theme.md).
- Two non-reference themes are reviewed by eye. Contrast (G1) and legibility (G4) read these tokens and
  will measure them.

### Risks
- **A theme that is individually valid and clinically wrong** (an alarm colour close to a nominal one).
  Mitigation: the manifest makes the theme part of the reviewed screen, G1/G2 will check it, and
  nothing here claims it is checked today.
- **A device that never selects.** An unbound frame draws the palette. Mitigation: the reference
  screens' index 0 is that palette, so the failure is a screen in the day theme rather than none.

## Implementation Notes

`mdux.theme.schema` (`include/mdux/theme/Schema.cppm`, `src/theme/Schema.cpp`) holds `ThemePackage`;
`ThemeApproval` and the token tables are in `mdux.medui.schema`; `ThemeBinding` is in
`mdux.medui.screen`; `MduX::ThemeBakeLib` and `mdux-themebake` are `tools/theme/`. Scenarios:
`theme_spec`, `theme_tools_spec`, `medui_noheap_spec` ("Selecting a theme and drawing in it allocates
nothing") and the per-theme `verify.screen.endoscope-monitor.theme.*` runs.

## References
- [ADR-007](ADR-007-evidence-pipeline-doctrine.md), [ADR-011](ADR-011-deterministic-medui-compile-boundary.md),
  [ADR-012](ADR-012-compiled-screen-artifacts.md), [ADR-014](ADR-014-rendered-truth-verification.md),
  [ADR-026](ADR-026-component-admission-criteria.md), [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md)
- Epic #388, issue #398

## Approval
- **Decision Date**: 2026-12-06 (proposed)
- **Approved By**: pending maintainer review
