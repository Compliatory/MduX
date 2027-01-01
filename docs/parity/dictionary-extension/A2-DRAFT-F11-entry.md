# A2-DRAFT-F11 — Text entry across scripts (R12)

Drafted by [#497](https://github.com/ambroise-leclerc/MduX/issues/497). **Proposed as [MedUI#98](https://github.com/Compliatory/MedUI/issues/98), not accepted**: the text below is the draft as written; the proposal describes MduX at `cf337e6` and prevails where they differ. It carries no
`MEDUI-DEC` number, and nothing here is a conformance claim. The MduX decision it comes from is
[ADR-053](../../adr/ADR-053-governed-text-entry-across-scripts.md).

## Grammar entries

None. No component, field or closed set is added; `TextInput` keeps its pinned form.

## What the contract would state

1. A value bound to or entered into a text field is in NFC and holds no combining mark.
2. A combining mark composes with the letter entered by the edit before it, and with no other; marks are reordered
   canonically before composing. A mark with no such letter, or a pair with no single scalar, is refused and the value
   is unchanged.
3. The field's charset judges the composed scalar.
4. Governed entry is offered per script tier as ADR-053's table states; a tier is claimed only with an approved locale.

## Field domains

A keyboard layout reference, `kbd("ID")`, is B5's (A2-DRAFT-B5). Its asset is defined by ADR-053 decision 4.

## Diagnostics

None new at compile time. `MEDUI-E053` still refuses a charset the font cannot draw.

## Conformance cases (`MEDUI-PROFILE-BINDING` and `-INTERACTION`)

| Case | Input | Expected |
|---|---|---|
| precomposed | `ễ` | value `ễ` |
| decomposed | `e`, U+0302, U+0303 | value `ễ` |
| either mark order | `e`, U+0302, U+0323 and `e`, U+0323, U+0302 | value `ệ` |
| lone mark | U+0301 in an empty field | refused, value empty |
| mark after caret move | letter, caret left, caret right, U+0301 | refused, value unchanged |
| no precomposed form | `q`, U+0301 | `q` accepted, mark refused |
| bound decomposed value | `e`, U+0301 | binding refused |
