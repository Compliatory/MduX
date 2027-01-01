# A2-DRAFT-A4: Theme token families and the closed theme set

Status: **Not filed, and not going to be: MEDUI-DEC-013 decided this subject on 5 December 2026**, and the pinned
0.4.0 contains it. The text below is the draft as written. Where MduX stands against that decision is in
[ADR-030](../../adr/ADR-030-theme-tokens-and-baked-themes.md), decision 8. One family record for child A4
([#398](https://github.com/ambroise-leclerc/MduX/issues/398)) of MduX epic
[#388](https://github.com/ambroise-leclerc/MduX/issues/388), under the conventions of the
[dictionary-extension README](README.md#conventions-every-family-record-inherits). It is a proposal
to [Compliatory/MedUI](https://github.com/Compliatory/MedUI), carried by release R2 in the
[sequencing table](README.md#sequencing-table). None of it is an accepted MedUI decision, and nothing
here is a conformance claim: MduX implements it as a **local extension**
([ADR-027](../../adr/ADR-027-dictionary-extension-and-local-extensions.md) D3) until a pinned release
defines it.

The mechanism is [ADR-030](../../adr/ADR-030-theme-tokens-and-baked-themes.md). This record states
only what the contract would have to define.

Unlike the A6 record, nothing here is a component, a field, a closed-set member or a diagnostic, which
is what `localEntries` in `component-inventory.json` and the `# local-extension:` lines of
`medui-conformance.toml` can label. Theme token families and the theme set are therefore not labelled
there; this record and `docs/parity/requirements.md` are where their local status is stated.

---

## A2-DRAFT-A4 — Theme tokens (R2)

### Token families

| Family | Prefix | Resolution | Today's members |
|---|---|---|---|
| Colour | `Theme.Colors.` | run time, by theme index | the eight the pin defines |
| Spacing | `Theme.Spacing.` | compile time | `None` 0, `Small` 4, `Medium` 8, `Large` 16 px |
| Radius | `Theme.Radius.` | compile time | `None` 0, `Small` 2, `Medium` 6, `Large` 12 px |
| Stroke | `Theme.Stroke.` | compile time | `Hairline` 1, `Thin` 2, `Thick` 4 px |
| Typography | `Theme.Typography.` | compile time | `Body`: package `dejavu-ui`, 16 px, `Regular` |

The values are MduX's and are offered as a starting vocabulary, not as a claim that the contract's
must equal them. What the contract should fix is the **set of names** and the **resolution time** of
each family: a length that varied with the selected theme would need a layout per theme or a layout on
the device, which the contract's compile-time layout rule forbids.

### The closed theme set

A screen approves an ordered list of at most eight theme packages by id and canonical digest. The
position is the run-time selector; an index outside the list is refused, never defaulted. Every theme
defines every colour token. The package shape (`mdux.theme.schema`) and the manifest member
(`approvedThemes`) are MduX's; the contract needs the *observable*: a conformant consumer refuses an
index it was not given a theme for.

### Not proposed here

No `.medui` syntax for writing a spacing, radius, stroke or typography token. The grammar's `Size`
domain would need a second form, and that change belongs with the first consumer of each family
(A6 for spacing, the A3 components for radius and stroke, F2 for typography), so that no token is
proposed without something that uses it.

### Diagnostics

None new. A theme-set failure is a run-time refusal of a frame, not a source diagnostic.

### Conformance cases

- semantics: a frame drawn at each index of a two-theme set carries each theme's colour; an index at
  the size is refused; a theme package whose digest is not the approved one is refused; a set handed
  over in another order is refused.
- evidence: one rendered verification per approved theme, each naming the theme it passed in.
