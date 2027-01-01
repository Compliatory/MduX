# A2-DRAFT-F5 — Direction-aware layout (R12)

Drafted by [#499](https://github.com/ambroise-leclerc/MduX/issues/499). **Proposed as [MedUI#97](https://github.com/Compliatory/MedUI/issues/97), not accepted**: the text below is the draft as written; the proposal describes MduX at `cf337e6` and prevails where they differ. It carries no
`MEDUI-DEC` number, and nothing here is a conformance claim. The MduX decision it comes from is
[ADR-056](../../adr/ADR-056-right-to-left-layout-variant.md).

## Grammar entries

None. No component, field or closed set is added; `Start` and `End` become direction-relative.

## What the contract would state

1. A compiled screen has a left-to-right and a right-to-left arrangement; the second reflects every node rectangle
   across the surface, and both are budgeted.
2. A closed never-mirror set keeps its own orientation inside its reflected slot: waveforms, viewports, charts,
   readings and clocks, images and machine-readable marks, scalar indicators and range controls, text entry,
   keyboards and key grids, date and time controls, and icons not marked directional.
3. A press is resolved against the arrangement drawn, and names the same node in both.
4. Right-to-left text is not drawn on the left-to-right arrangement.

## Field domains

None. The symbol package's `directional` flag (C2) is what an `Icon` reads.

## Diagnostics

None new at compile time.

## Conformance cases (`MEDUI-PROFILE-RENDERED` and `-INTERACTION`)

| Case | Input | Expected |
|---|---|---|
| reflected slot | any screen, right-to-left | every node rectangle is `W - x - w` |
| unmirrored content | a trace, an image, a non-directional icon | pixels equal to the left-to-right frame, translated |
| directional icon | a directional symbol | pixels reflected |
| press | the same control pressed in both | the same node and option |
| wrong arrangement | a right-to-left text package, left-to-right | refused, nothing drawn |
