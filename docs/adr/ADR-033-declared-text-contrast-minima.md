# ADR-033: A screen declares its text contrast minima, checked at build and on the rendered frame

## Status
**Proposed** (maintainer acceptance; the figures are provisional, **not clinically validated**, and
not reviewed by anyone with domain competence). Issue #445.

## Context

Verification proved that a text was where and what it should be, not that it could be read: #428
found labels at 1.46:1 in a frame every check passed. `mdux-verify-ui --min-contrast` (ADR-014,
amendment of 2026-12-06) let a caller ask for a figure, but off by default, on the token pair rather
than the pixels, in whichever theme the run selected, and after the artifact was already committed.
ADR-032 made the committed screens legible; nothing kept them so.

## Medical Device Considerations

A text an operator cannot read is a presentation failure however correct its position. This record
makes the build and the verifier refuse one below a declared figure. It does not establish that a
display is readable where it is used: ambient light, viewing angle, panel and operator are outside
every measurement here, and no usability evaluation has been performed.

## Decision

1. **The recipe declares, nothing defaults.** `[contrast]` holds `textCentiRatio` and
   `safetyCriticalCentiRatio` (hundredths, 100 to 2100, the second never below the first). A screen
   that draws text without the table does not compile. `report.json` records both figures and the ids
   the stricter one applies to, resolved from the source, because the governed package carries no
   annotation and gains no field.
2. **The compiler checks every appearance** - the governed palette and each approved theme - with the
   arithmetic the runtime chooses ink by (`inkContrast()`):
   - `Label`: its colour on every ground that can show beneath it (panels and button faces under it,
     the screen's `Background` where they do not cover it);
   - `Button`, `CriticalButton`: the paired ink on the face;
   - `StatusIndicator`: the paired ink on the face of every state;
   - `TextInput`: its colour on the field the runtime would choose (`inputFillTokenFor()`), and a
     colour with no legible field fails;
   - `NumericDisplay`: its colour on its own field composed over the ground.

   A text with no opaque face over an `Image`, a `VulkanViewport` or a `SignalTrace` is refused: the
   ground cannot be shown. The diagnostic is `MDUX-X001`, naming the node, the two colours, the theme
   and the ratio; it is a local extension (ADR-027 D3, draft
   [A2-DRAFT-G1](../parity/dictionary-extension/A2-DRAFT-G-accessibility.md)).
3. **The verifier measures the pixels.** For each text node it checks, per locale and in the theme the
   run selected, the ground is the commonest colour of the node outside every placed glyph and the ink
   the most contrasting pixel among those whose baked coverage is at least half the run's highest. The
   minimum is the one `report.json` records for that node, raised by `--min-contrast` where that is
   higher. Below it is `VUI013`. A text screen whose bundle declares no minimum, or whose report does
   not record its `package.json`, is `VUI014` and is not verified against an assumed figure.
4. **Evidence binds what was applied.** The per-obligation `configuration` token of the derived
   evidence (ADR-016, #439) includes the declared minimum in force for the node beside `minContrast`.
5. **The figures of the committed screens** are 4.5:1, and 4.55:1 for `@safety_critical` nodes. The
   second is set just under the tightest committed pair (the `ScoreDigits` reading on its own field,
   4.59:1) so that the stricter figure is real without changing the palette. Both are engineering
   placeholders.

## Alternatives Considered

- **A default minimum in the compiler.** Rejected: a product would pass against a figure it never
  chose.
- **A field in the compiled screen.** Rejected: the device has nothing to decide with it, and the
  governed schema would carry a host concern.
- **Keep the rendered check on the token pair.** Rejected: it cannot see a composition or a runtime
  colour choice that differs from the compiler's model of it.
- **Assume a worst-case ground over video or an image.** Rejected: any assumed colour is a claim
  about content the compiler has never seen.

## Consequences

### Positive
- A pair below the minimum in any approved theme fails the build, not a later review.
- The rendered check and the compile-time check are independent: one reads tokens, one reads pixels.

### Negative
- `Clock` takes its colour from the host at run time and is **not checked** at compile time or by the
  verifier.
- Non-text contrast is out of scope: `SignalTrace`, face edges, and the state and data-quality marks
  of ADR-031.
- The rendered check covers nodes with a text key; readings, status states and input values are left
  unbound in a verification run and are covered by the compile-time check only.
- A screen with text drawn directly over video or an image can no longer be built; it needs an opaque
  panel under the text.
- `mdux-medui-check` cannot run the check: a single file names no theme or minimum.

### Risks
- The figures could be read as validated. Mitigation: the recipes, the schema, this record and the
  draft say they are not.

## Implementation Notes

`tools/medui/Contrast.cpp`, `tools/verify/Driver.cpp` (`measureTextContrast()`). The only change in
governed code is that `inputFillTokenFor()` is now exported, with no change of behaviour. Raising a
figure is a recipe edit followed by `mdux-bake-update`.

## References

- [ADR-014](ADR-014-rendered-truth-verification.md), [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md),
  [ADR-030](ADR-030-theme-tokens-and-baked-themes.md), [ADR-032](ADR-032-theme-colour-encoding-and-legible-presentation.md)
- Issues #428, #432, #445
