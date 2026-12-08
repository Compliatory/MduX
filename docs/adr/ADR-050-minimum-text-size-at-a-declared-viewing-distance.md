# ADR-050: Minimum text size at a declared viewing distance

## Status
**Proposed** (maintainer acceptance). Epic #388 child G4, issue #495.

## Context

[ADR-040](ADR-040-typography-roles-and-multi-page-atlases.md) establishes that each text fits its box,
and says that it does not establish that any size can be read at any distance. Nothing checks that,
and the size a glyph needs differs by script.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** `HAZ-LEGIBLE-001`: an
  operator misreads a clinical value or a control's word because it is drawn too small for the distance
  it is read from. Decisions 3 to 6 control the height. It is not controlled for a product that
  declares the wrong distance or pitch, which nothing here can detect.
- **IEC 62366-1 (usability engineering)** is a design input: whether a size suits a product's users,
  lighting and environment is that product's usability evaluation, which no build check replaces.
- **The figures are provisional.** They are engineering placeholders chosen by this project: not
  clinically validated, not reviewed by anyone with domain competence, and not taken from a standard.

## Decision

1. **The distance is declared**, with the panel of [ADR-049](ADR-049-touch-target-minima-in-physical-units.md).
   A screen recipe states `[viewing] distanceMillimetres` (100 to 10000), the farthest distance an
   operator reads it from, and `[panel] pixelPitchMicrometres`. Neither has a default: a screen that
   draws text and misses either is refused.
2. **The minimum is a visual angle**, converted at the declared distance with the small-angle
   approximation, in integers and rounded up. The figures belong to the compiler, and `report.json`
   records them.

   | script | measure | text | safety-critical |
   |---|---|---|---|
   | Latin, Greek, Cyrillic, digits and punctuation | cap height | 16 arc minutes | 20 arc minutes |
   | Han | ideographic em box | none recorded: refused | refused |
   | every other script | none chosen | refused | refused |

   *Safety-critical* is a node annotated `@safety_critical`, and every `CriticalButton`.
3. **The cap height is read from the baked font**, not from its nominal size: the ink rows above the
   baseline of a flat-topped reference capital of the script (Latin `H I E F K L T X Z`; Greek and
   Cyrillic their own first, then the Latin ones), or of the digit `1`, `4` or `7` in a font that bakes
   no capital. A font baking none of them is refused.
4. **Every text the budget stage measures is checked**: each key in each approved locale, by the code
   points its baked run places; each value composed on the device, by every character its pattern can
   produce; a `TextInput`, by its font's restricted charset. Each is held in the typography role that
   draws it.
5. **A script with no figure is refused, never passed.** A figure is added with the first locale of its
   script, together with the record of how it is measured.
6. The refusal is `MDUX-X016`, a local extension
   ([A2-DRAFT-G4](../parity/dictionary-extension/A2-DRAFT-G-accessibility.md)), naming the node, the
   role, the locale, the script, the measured height and the minimum. The check is host-side; no
   governed module changed.

## Consequences

- The committed screens declare a demonstration distance of 700 mm on the demonstration pitch of
  420 um; both describe no product. All of them pass unchanged, in every approved locale.
- The measure counts whole pixel rows, a partly covered one included, so it can exceed the outline's
  cap height by less than one pixel.
- A glyph borrowed from a fallback face ([ADR-042](ADR-042-font-fallback-chains-resolved-at-bake-time.md))
  is held by the reference capital of its script in the package, which may come from another face.
- Cap height says nothing of x-height, stroke weight, spacing or contrast. Contrast is
  [ADR-033](ADR-033-declared-text-contrast-minima.md); the rest is out of scope.
- Symbols (`Icon`) are not text and are not checked.

## References

- Issue #495; [ADR-049](ADR-049-touch-target-minima-in-physical-units.md) for the declared panel.
- [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md), local extensions.
