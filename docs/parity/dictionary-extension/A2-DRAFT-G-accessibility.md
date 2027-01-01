# A2-DRAFT-G: Accessibility diagnostics

Status: **Each record below is proposed in MedUI and none is accepted.** Its issue is named under its heading.
The text here is the draft as written; the issue describes MduX at `cf337e6` and prevails where they differ.
Workstream G of MduX epic
[#388](https://github.com/Compliatory/MduX/issues/388). It inherits the
[common conventions](README.md#conventions-every-family-record-inherits) and is filed in release R2,
as the [sequencing table](README.md#sequencing-table) names. Nothing here is a conformance claim, and
no figure below has been clinically validated or reviewed by anyone with domain competence.

---

## A2-DRAFT-G1 — A declared text contrast minimum (R2)

Proposed as [MedUI#100](https://github.com/Compliatory/MedUI/issues/100).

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

---

## A2-DRAFT-G2 — Colour is never the only carrier of a state (R2)

Proposed as [MedUI#101](https://github.com/Compliatory/MedUI/issues/101).

Implemented by MduX ahead of the pin ([#446](https://github.com/Compliatory/MduX/issues/446),
[ADR-034](../../adr/ADR-034-colour-is-never-the-only-carrier-of-a-state.md)), so a local extension
under ADR-027 D3. It is the colour-only distinction diagnostic [A2-DRAFT-C2](A2-DRAFT-C-display.md)
refers to.

### Grammar

No component, field or named value changes. Each component that shows a closed set of states states,
in its dictionary entry, which non-colour carrier tells the members apart: keyed text, shape, position
or an icon.

### Rule

No two members of a state set may differ only in colour. For a `StatusIndicator`, two states whose
colour tokens differ must draw different text in every approved locale. Text is compared as drawn, so
differences that ink nothing (surrounding spaces) do not count. Two states sharing one colour are
outside this rule: colour carries nothing between them.

### Diagnostics

One new **state-carried-by-colour-alone** diagnostic (safety capability), naming the node, the two
states, their colours and, where it is a translation that coincides, the locale. MduX emits it as
`MDUX-X002`; the `MEDUI-E` code is allocated on filing.

### Conformance cases

- semantics: `status-same-key-two-colors` (rejected), `status-same-key-one-color` (not by this rule).
- safety: `status-keys-read-alike-in-one-locale` (rejected).

### Open for review

Whether two states that cannot be told apart at all (same text, same colour) should be refused; whether
look-alike glyphs count as the same text; and how a component with no text names its carrier.

---

## A2-DRAFT-G3 — Touch target minima in physical units (R2)

Proposed as [MedUI#102](https://github.com/Compliatory/MedUI/issues/102).

Implemented by MduX ahead of the pin ([#494](https://github.com/Compliatory/MduX/issues/494),
[ADR-049](../../adr/ADR-049-touch-target-minima-in-physical-units.md)), so a local extension under
ADR-027 D3.

### Grammar

No component, field or named value changes. The panel's pixel pitch and the touch profile are
properties of the product: a consumer takes them from the build configuration of the screen (MduX: the
recipe's `[panel]` and `[touch]` tables). Neither has a default: a screen with something to press and
either missing is refused.

### Rule

Every rectangle a press resolves to measures at least the profile's size in both directions. Two
controls are at least its spacing apart. Parts of one control may abut, and then their centres are at
least size plus spacing apart. A target partly under a later node is refused. A safety-critical control
is held to stricter figures. The contract does not fix the figures.

### Diagnostics

One new **touch-target-below-minimum** diagnostic (safety capability), naming the node, its size or
distance in physical units, the profile and the minimum. MduX emits it as `MDUX-X015`; the `MEDUI-E`
code is allocated on filing.

### Conformance cases

- safety: a rejection and an acceptance at exactly the minimum for size, for spacing, for the pitch of
  the parts of one control, and for a safety-critical control; a rejection for a missing density.

### Open for review

The figures; whether non-square pixels need two pitches; whether the part heights a component fixes
should follow the density instead of limiting it.

---

## A2-DRAFT-G4 — Minimum text size at a declared viewing distance (R2)

Proposed as [MedUI#103](https://github.com/Compliatory/MedUI/issues/103).

Implemented by MduX ahead of the pin ([#495](https://github.com/Compliatory/MduX/issues/495),
[ADR-050](../../adr/ADR-050-minimum-text-size-at-a-declared-viewing-distance.md)), so a local extension
under ADR-027 D3.

### Grammar

No component, field or named value changes. The viewing distance and the panel's pixel pitch are
properties of the product: a consumer takes them from the build configuration of the screen (MduX: the
recipe's `[viewing]` and `[panel]` tables). Neither has a default.

### Rule

Every text a screen draws, in every approved locale and typography role, measures at least its
script's minimum visual angle at the declared distance, by a measure taken from the font that draws it
(cap height for Latin, Greek and Cyrillic). A safety-critical node is held to a stricter figure. A
script with no recorded figure is refused. The contract does not fix the figures.

### Diagnostics

One new **text-below-legible-size** diagnostic (safety capability), naming the node, role, locale,
script, measured height and minimum. MduX emits it as `MDUX-X016`; the `MEDUI-E` code is allocated on
filing.

### Conformance cases

- safety: a rejection and an acceptance either side of the minimum in a Latin and a Cyrillic locale,
  for a safety-critical node, and a rejection for a missing distance or density.

### Open for review

The figures; whether x-height should be checked beside cap height; the measure and figure of each
script that has none.
