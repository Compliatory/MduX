# A2-DRAFT-F: Typography

Status: **Each record below is proposed in MedUI and none is accepted.** Its issue is named under its heading.
The text here is the draft as written; the issue describes MduX at `cf337e6` and prevails where they differ.
Workstream F of MduX epic
[#388](https://github.com/Compliatory/MduX/issues/388). It inherits the
[common conventions](README.md#conventions-every-family-record-inherits) and is filed in release R2,
as the [sequencing table](README.md#sequencing-table) names. Nothing here is a conformance claim, and
no size or weight below has been clinically validated or reviewed by anyone with domain competence.

---

## A2-DRAFT-F2 — Typography roles (R2)

Proposed as [MedUI#96](https://github.com/Compliatory/MedUI/issues/96).

Implemented by MduX ahead of the pin ([#452](https://github.com/Compliatory/MduX/issues/452),
[ADR-040](../../adr/ADR-040-typography-roles-and-multi-page-atlases.md)), so a local extension under
ADR-027 D3.

### Grammar

One optional field, `typography`, on `Label`, `NumericDisplay` and `Clock`. Omitted, it is `Body`.

### Field domain

`TypographyToken`: `Theme.Typography.<Role>`.

### Closed named values

`Body`, `Caption`, `Heading`, `Value`. A role is a name a product resolves to a baked font of one size
and weight; the contract does not fix the font, the size or the weight. A value outside the set is
`MEDUI-E034`.

### Diagnostics

One new **typography-role-unserved** diagnostic (semantics capability): a node names a role the build
provides no font for, or a text it draws was positioned against another font. MduX emits it as
`MDUX-X008`; the `MEDUI-E` code is allocated on filing. `MEDUI-E050` is measured in the role's font,
in every approved locale.

### Conformance cases

- semantics: one positive case per role and component, `unknown-typography` (`MEDUI-E034`),
  `typography-on-another-component` (`MEDUI-E011` in this draft; the contract's code for an unknown field is
  `MEDUI-E013`, which the proposal uses), `typography-role-unserved`.
- layout: one text that fits its box in `Body` and not in `Heading`.

### Open for review

Whether the other text-bearing components take a role; whether one key may be drawn in two roles; and
whether a role may be required for a `@safety_critical` value.

---

## A2-DRAFT-F10 — Locale-aware values (R9)

Proposed as [MedUI#68](https://github.com/Compliatory/MedUI/issues/68).

Implemented by MduX ahead of the pin ([#496](https://github.com/Compliatory/MduX/issues/496),
[ADR-051](../../adr/ADR-051-locale-aware-dynamic-values.md)), so a local extension under ADR-027 D3.
No plural form or name below has been reviewed by a competent speaker.

### Grammar

A component `Message`: `source`, `text` (a message key), `color`, `width`, `height`, and optionally
`position` and `requirement`. It is read, not operated.

### Closed named values

`ClockFormat` gains `Time12`, `DateNumeric`, `DateAbbreviated` and `DateFull`. The field order and the
names are the locale's, baked with its text; the contract fixes which fields each format shows:
hour, minute, second and day period for `Time12`; day, month and year for `DateNumeric`; the
abbreviated weekday and month, day and year for `DateAbbreviated`; the full ones for `DateFull`. The
calendar is the proleptic Gregorian one.

### Locale data and units

Each approved locale states its decimal and grouping separators, minus sign and digit zero; a producer
writes numbers with them and has no fallback. A numeric template's unit is an entry of the unit table,
and a unit's symbol is the same in every locale. A message's slots are typed (`number`, `count`,
`variant`), identical across locales, and placed freely by each; plural forms are chosen at build time
into a table the device indexes.

### Diagnostics

A locale lacking a number format, a message or a clock layout the screen needs, or holding other slots,
is refused (`MDUX-X017` here). A line that does not fit in some locale is `MEDUI-E050`. A template that
spells a unit other than its declared one is `MEDUI-E053`.

### Conformance cases

A number drawn with two locales' separators from one screen; a message whose two locales order its
slots differently; a count selecting each plural form; a value outside a variant's list; a locale that
lacks a form, a field or a format.

### Open for review

Whether a message belongs to the dictionary or to the text contract; digit sets other than European;
other calendars; which languages' plural rules the contract fixes.

---

## A2-DRAFT-F13 — Translation lints (R9)

Proposed as [MedUI#99](https://github.com/Compliatory/MedUI/issues/99).

Implemented by MduX ahead of the pin ([#558](https://github.com/Compliatory/MduX/issues/558),
[ADR-067](../../adr/ADR-067-translation-exchange-approval-and-pseudo-locale.md)), so a local extension under ADR-027 D3.
It adds no grammar: the two codes are reported over a product's text recipes, not over a `.medui` source.

### Diagnostics

`MDUX-X035`: a string in another language that is written exactly as the source wrote it, and that the locale's glossary
does not list as identical. `MDUX-X036`: a string that translates a glossary term without the approved word for it.

### Open for review

Whether a translation lint belongs in the shared contract at all, or stays a tool's own concern. No glossary here has
been reviewed by a competent speaker.
