# A2-DRAFT-G: Accessibility diagnostics

Status: **Draft, not filed.** Workstream G of MduX epic
[#388](https://github.com/Compliatory/MduX/issues/388). It inherits the
[common conventions](README.md#conventions-every-family-record-inherits) and is filed in release R2,
as the [sequencing table](README.md#sequencing-table) names. Nothing here is a conformance claim, and
no figure below has been clinically validated or reviewed by anyone with domain competence.

---

## A2-DRAFT-G1 — A declared text contrast minimum (R2)

Implemented by MduX ahead of the pin ([#445](https://github.com/Compliatory/MduX/issues/445),
[ADR-033](../../adr/ADR-033-declared-text-contrast-minima.md)), so a local extension under ADR-027 D3.

### Grammar

No component, field or named value changes. The minimum is a property of the product, not of the
screen source: a consumer takes it from the build configuration of the screen (MduX: the recipe's
`[contrast]` table), as two ratios - one for every text, one, no lower, for a node annotated
`@safety_critical`. A consumer applies no default: a screen that draws text and declares no minimum
is refused. The contract does not fix the figures.

### What is compared

For every node that draws text, in every appearance the screen approves, the ratio of
MEDUI-DEC-016 L01 between the colour the text is drawn in and every colour that can show beneath it:
the node's own opaque face where it has one, otherwise the backgrounds under it and the screen's
ground. A text over content the compiler does not know (an image, a video surface, a plot) cannot be
shown to meet the minimum and is refused. A colour the host chooses at run time (`Clock`) is outside
the check, and the record says so rather than assuming one.

### Diagnostics

One new **contrast-below-minimum** diagnostic (safety capability), naming the node, the two colours,
the theme and the ratio. MduX emits it as `MDUX-X001`; the `MEDUI-E` code is allocated on filing.

### Conformance cases

- safety: one rejection per component that draws text (`contrast-label`, `contrast-button-face`,
  `contrast-status-state`, `contrast-input`, `contrast-numeric`), `contrast-in-one-theme-only`,
  `contrast-unknown-ground`, and an acceptance at exactly the minimum.
- RENDERED: a text whose rendered ink falls below the minimum fails, whatever the token pair says.

### Open for review

Whether the minimum belongs in the source rather than the build configuration; whether a
non-text mark (a trace, a state mark) owes a second, lower figure; and what a consumer does with a
host-chosen colour.
