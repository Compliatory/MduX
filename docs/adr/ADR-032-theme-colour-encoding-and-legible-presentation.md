# ADR-032: Theme token values are sRGB-encoded, and a face carries its word in a paired ink

## Status
**Proposed** (maintainer acceptance; the palette and the 4.5:1 threshold are **not reviewed by anyone
with domain competence**, which issue #432's second acceptance criterion requires and this change does
not supply). Issue #432.

## Context

Three things were found by reading the source for issue #432, and one by measuring.

- **The encoding was stated wrongly.** `mdux::medui::ThemeColor` documented its values as *linear*.
  Nothing in the tree treats them so: `quantise()` scales a float to a byte with no transfer function,
  the vertex colour is read by the shader as a plain `0..1` UNORM value, the offscreen target the
  verifier reads back is `R8G8B8A8_UNORM`, and `mdux::verify::contrastRatio()` linearises every byte as
  sRGB before computing a ratio. Every number that has ever been measured treated the values as
  sRGB-encoded; only the comment disagreed.
- **The windowed example then displayed something other than what was verified.**
  `VulkanSCTriangleExample` preferred a `B8G8R8A8_SRGB` swapchain, and neither its shaders nor
  `ui.frag` decode. A value written into an `_SRGB` attachment is treated as linear light and encoded
  on write, so every colour would have been encoded a second time and shown lighter than the bytes
  the verifier measured. (Read from the source; no display was observed. That example draws a triangle
  from the baked `triangle` shader and no theme token, but it is the pattern a host would copy.) The
  monitor's window adapter, `examples/support/GlfwPresentationAdapter.hpp`, did draw theme tokens and
  required `B8G8R8A8_SRGB`, and the monitor cleared to a fixed near-black rather than the ground the
  verifier measures against.
- **The palette could not meet a legible threshold with the presentation it had.** A word drawn in
  the face's own tint over the face dimmed to a quarter measured 1.46:1 (`freeze`) and 2.29:1
  (`emergency-halt`); darker values alone moved the second to 2.58:1. `Fault` as text reached at most
  3.55:1 against any token. The Compliatory/MedUI#46 comment of 2026-12 carries the full table.
- **The verifier assumed one tint per node.** `ColorHash` accepts only blends of the node's tint over
  its ground, and `LocalizedTextPresence` expects glyphs in the node's token. A word in a second colour
  therefore failed both on a correct frame.

MedUI DEC-013 fixes the *names* of ten colour tokens and leaves their values to each product; TrustSC
and MduX agreed that MduX is the reference where the contract is silent, and that an MduX defect is
fixed here rather than reproduced there.

## Medical Device Considerations

- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Legibility of a status word and of a control label is a use-related matter. Nothing here is a
  usability finding: the palette is an engineering proposal and the 4.5:1 figure is TrustSC's
  provisional threshold, not a contract rule. Review by someone with domain competence **remains
  open**, and until it happens this ADR claims no more than "these pairs measure at these ratios".
- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** A label or state that
  cannot be read, and a state told apart only by colour, are hazards a manufacturer assesses in their
  own context. This decision reduces the first and states the second as retained: colour is never the
  only carrier of a state, and `Nominal` against `Alert` is weakly separated for protan vision
  (measured numerically only, no observer testing).
- **`IEC 62304:2006 §5.3 Software architectural design`.** The ink rule is governed, `constexpr`,
  `noexcept` code in `mdux.medui.schema`, shared by the runtime and the verifier so they cannot
  disagree about a theme.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Theme token values are sRGB-encoded.** `themeColors` and every baked theme package hold
   display-referred code values. `quantise()` scales them to bytes and nothing else happens: no shader
   and no render pass applies a transfer function. Verification, the offscreen target and the
   contrast ratio already agreed with this; the documentation now does.
2. **A surface a frame is presented to must not encode again.** A host presents into a UNORM format
   (or an `_SRGB` view that is not asked to encode on write). `VulkanSCTriangleExample` now prefers
   `B8G8R8A8_UNORM` on an `SRGB_NONLINEAR` surface and prints a note if only `_SRGB` is offered; the
   monitor's adapter requires that UNORM pairing and refuses to open a window without it. This
   is the smallest correct change: the alternative, making `ui.frag` decode, would move the offscreen
   bytes away from the verified ones and need a linear-light pipeline end to end (the renderer's
   image-atlas comment already says a linear pipeline "must change every input and output surface
   together").
3. **The palette.** `ScoreDigits` .07 .39 .23 and `Fault` .80 .16 .14 replace their values; `Background`
   .96 .97 .98 and `Text` .10 .12 .16 are added; the other six tokens are unchanged. There are now ten
   tokens, as DEC-013 names, and every theme package defines all ten. The shipped `dark` and
   `high-contrast` themes gained `Background` and `Text` and were otherwise left as they were.
4. **The clear colour is a token.** `ThemeBinding::ground()` is `Theme.Colors.Background` of the
   selected theme (black if a theme somehow defines none), the ground of every node no `Row` paints
   beneath. The verification driver, the monitor window, its offscreen captures and
   `mdux-verify-scenario` all clear to it. The monitor binds no theme and so presents the governed
   palette's. The preview service clears to the colour its request carries, which is the client's
   choice and not covered by this decision.
5. **A face is opaque and its word is ink on it.** A `Button`, a `CriticalButton` and a bound
   `StatusIndicator` draw their token as an opaque rectangle and the word over it in the ink
   `inkOn()` chooses: `Title`, white or `Background`, whichever contrasts most with the face. On the
   default palette that is `Title` on `Nominal`, `Alert`, `Neutral` and `TopbarBackground` and white on
   `Fault` and `PrimaryAction` (`Background` is a near-white there and never wins). The rule is over
   the face, not a table of names, so a baked theme pairs from its own colours; the third candidate is
   what makes the shipped `dark` and `high-contrast` themes pair a light face with their dark
   `Background` rather than with a light `Title`. The ratio is the sRGB relative-luminance ratio of
   MEDUI-DEC-016 L01, read from a literal 256-entry table (`srgbLinear`) so the choice is `constexpr`
   and does not depend on a libm `pow()`. `inkContrast()` is also what `mdux::verify::contrastRatio()`
   computes with, so the runtime and the verifier cannot differ about whether a pair reaches a
   threshold.
6. **A text input is drawn on an opaque `Neutral` field**, so it differs from its ground; its
   `color:` stays the ink (`Title` on `Neutral` is 6.84:1 on the default palette). The field stays
   `Neutral` while the ink reaches 4.5:1 against it, and is otherwise the most contrasting of `Neutral`,
   `Title` and `Background`; if none reaches 4.5:1 the frame is refused as `FieldNotLegible`.
   `Background` is what the light ink of the `dark` and `high-contrast` themes reads on; a field so
   filled does not differ from the screen ground, which the value's legibility takes precedence over. The test is a ratio,
   not whether the colours differ, since ink one channel value from its field differs and is as
   invisible. It uses `inkContrast()`, the arithmetic `mdux-verify-ui` measures with, and the 4.5:1 figure is provisional and unreviewed, as the status above says.
   A state mark is judged against the fill so chosen, or, for an input that is deferred and draws no
   field, against the panels beneath it and, where none covers it whole, the `Background` ground. The field is one rectangle more than the value and caret alone need, which a
   recipe's declared draw budget has to allow for: the compiler does not compute that budget.
   A theme colour is opaque (`ThemePackage::validate()` and the baker refuse any other alpha), because
   faces, ink and the ground are drawn opaque and the verifier measures the token's own colour.
7. **The verifier states two colours where it assumed one.** `GoldenExpectation` for a button carries
   the paired ink; `colorHash()` accepts the ground-to-face blends it always did and also face-to-ink
   blends, refuses a third colour, and still reports `TintAbsent` when the face never appears.
   `TextExpectation` takes the glyph colour from the same `ThemeBinding::inkOnFace()` the runtime
   uses, over a ground that is the face itself. A face is one exact write, so no composite allowance is
   granted for it any more (the driver passed two for a button before).
8. **Not done.** Pressed and focused states are not given the issue's `x0.85` / `x0.80` face: ADR-031's
   marks are unchanged and nothing measures a pressed or focused face's contrast. `Text` is the clock's
   colour in the example loop, but nothing yet makes a text node with no `color:` default to it. No
   state is reachable from a scenario or a rendered golden. A border rule for the weak face-against-
   surround ratios is not added.

## Alternatives Considered

- **Keep "linear" and decode in `ui.frag`.** Rejected: it changes every committed colour a verifier
  compares, and the issue's proposal only meets 4.5:1 read as sRGB (under a linear reading white on
  `Fault` is 3.05:1).
- **A table of ink by token name.** Rejected for the rule in decision 5: a theme with different
  faces would inherit a pairing chosen for another palette. The rule reproduces the issue's pairings
  on the default palette (a `constexpr` test holds the six).
- **Tint the word darker or lighter than the face instead of Title/white.** Rejected: the issue
  fixes the ink; two inks are easier to review than a ramp.
- **Approximate the sRGB curve with gamma 2.** Used first, and rejected: it put black on `#6B6B6B` at
  4.52:1 where the ratio is 3.94:1, so the 4.5:1 field test could accept a pair below it. The three
  shipped themes choose the same ink and field under either arithmetic.
- **Add black and white as fallback marks for ADR-031.** Tried and rejected: it made a theme in which
  no token can be told apart from a face stop refusing, which is the behaviour ADR-031 wants.

## Consequences

### Positive
- What the examples present is encoded and grounded as verification measures it; the documented encoding is the one every
  consumer already assumed.
- With `mdux-verify-ui --min-contrast=4.5` the committed screens pass. Measured on this commit
  (text over the opaque face or ground it is drawn on, theme `light`): `freeze` 6.84:1 (`Title` on
  `Neutral`), `emergency-halt` 5.37:1 (white on `Fault`), `screen-title` 11.28:1 (`Title` on
  `TopbarBackground`), `notice` 15.38:1 (`Title` on `Background`); `container-layout` has no text. The
  `dark` theme measures 13.07, 5.72 and 5.58:1 on the first three and `high-contrast` 15.13, 11.54 and
  5.25:1, all at or above 4.5. Not checked by the verifier, computed from the palette (the
  verification run leaves these nodes unbound): `ScoreDigits` on `Background` 6.81:1 and on its own
  quarter-coverage field over `Background` 4.60:1, `Title` on `Neutral` 6.84:1 for the input, white on
  `PrimaryAction` 4.74:1, `Title` on `Alert` 8.06:1, `Title` on `Nominal` 6.39:1.
- `ColorHash` and `LocalizedTextPresence` stay meaningful: each still names the colours it expects
  and fails on any other.

### Negative
- **Not reviewed.** The palette, the threshold and the pairing rule have had no review by anyone with
  domain competence (issue #432 acceptance criterion 2 stays open) and no usability evaluation.
- **TrustSC and MduX differ on four of ten tokens until TrustSC adopts these**, and `governed
  value-for-value parity` is no longer true of this table.
- The face edge is weak against its surround for the light states (`Nominal` 1.76:1, `Alert` 1.39:1,
  `Neutral` 1.64:1 against the bar). The word is legible, the face boundary is not always.
- An `Invalid` data-quality mark over a `ScoreDigits` readout drawn *on a light panel* is refused as
  `StateNotLegible`: the darker `ScoreDigits` and `Fault` are close in luma and no token clears both
  that and the panel. On the light clear ground, as the committed screen draws it, the mark is drawn in
  `Neutral`, which clears both by the luma rule; that rule is a heuristic, not a measured contrast. In
  the `dark` theme no token clears both the readout and the ground; the mark then takes a colour that
  clears the ground and any panel covering part of the node (the state's own where it does), and is weak where it crosses the digits.
- A `ScoreDigits` readout drawn over the light `TopbarBackground` panel, rather than on the clear
  ground, measures 3.52:1 against its own quarter-coverage field and does not meet 4.5:1. No committed
  screen draws one there (the readout is on `Background`), and the verifier cannot see it because its
  run leaves readings unbound. `Nominal` as a trace colour on `Background` is 2.41:1, which is a
  non-text contrast this change does not address.
- The `dark` and `high-contrast` themes got a `Background` and a `Text` and were not otherwise
  reviewed; they were only measured, on the three screens' text, by the figures above.
- The one unexercised path is a display: no physical panel was observed. The monitor's window was
  only run headless of one (its smoke test under a virtual X server), which shows that the swapchain
  is accepted and presents, not what a panel shows.

### Risks
- A host that presents into an `_SRGB` attachment re-introduces the double encoding. Mitigation:
  decision 2 and the `quantise()` documentation say so; nothing can detect it from inside the library.

## Implementation Notes

Issue #523 added one placement rule to the face composition without changing its colours: the word of a
`Button` or `CriticalButton` is centred on the face by `wordCorner()` (`mdux.medui.screen`), integer
arithmetic on the ink box `measureInk()` already measures, and `mdux.verify` computes the expected
position with the same function. Other captioned faces keep their start corner.

Issue #524 gave a `Button` and a `CriticalButton` face the look of a button without changing what ADR-032
decides about colour: the face stays opaque and the word stays the paired ink. The face is now a rounded
rectangle with a border drawn inside the node's rectangle, from the existing theme-invariant tokens of
[ADR-030](ADR-030-theme-tokens-and-baked-themes.md) decision 2 (`Theme.Radius.Medium`; `Theme.Stroke.Medium`, named `Thin` until #648, and
`Theme.Stroke.Thick` for a critical control so the two differ in shape and not in colour alone). The border is
`Theme.Colors.Title`, not the paired ink: in a dark theme the ink on a red face is the ground itself, which would draw
a border nobody sees and shrink the painted rectangle below the golden's bounds. `ColorHash` admits it through
`GoldenExpectation::hasBorder()`, the evidence configuration token records it, a word must clear `faceInset()` (the
larger of the radius and the stroke) and is looked for only inside it, and the marks of a state are drawn inside the
border so none takes its colour. No per-theme length was added; a theme changes the colour of the border, not its shape.
Draw cost is fixed per button (`roundedRectCost` + `borderCost`, 109 vertices rather than 4); the compiler does not count
controls against `[budget]`, so a recipe is sized by rendering it. Relief (a bevel) was not added: it would need a
lighter and a darker variant of every face colour, which no token supplies. Neither the shape nor the thickness has been
reviewed for legibility by someone with domain competence.

`ThemeColor`/`themeColors`/`inkOn()` are in `include/mdux/medui/Schema.cppm`;
`ThemeBinding::inkOnFace()` and the face composition (`recordCaptionedField()`, the `TextInput` field)
are in `mdux.medui.screen` / `src/medui/Screen.cpp`; `GoldenExpectation::hasInk()`/`ink()` and
`TextExpectation` are in `mdux.verify`; the clear colour is `ThemeBinding::ground()`, which the monitor reads
through `monitorGround()` in `examples/support/MonitorFrame.hpp`.
The committed themes, `endoscope-monitor` and its scenario were re-baked with `mdux-bake-update`.

## References
- [ADR-014](ADR-014-rendered-truth-verification.md), [ADR-016](ADR-016-locally-versioned-observation-profiles.md),
  [ADR-030](ADR-030-theme-tokens-and-baked-themes.md), [ADR-031](ADR-031-interaction-and-data-quality-states.md)
- Issue #432; Compliatory/MedUI#46 (measurements); MedUI DEC-013

## Approval
- **Decision Date**: 2026-12-06 (proposed)
- **Approved By**: pending maintainer review
