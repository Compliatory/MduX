# ADR-049: Touch target minima in physical units

## Status
**Proposed** (maintainer acceptance). Epic #388 child G3, issue #494.

## Context

The compiler knows every rectangle a press resolves to, in device pixels, and nothing about how large
a pixel is. Nothing therefore refuses a control too small, or too close to its neighbour, to be
pressed reliably, with or without gloves.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** `HAZ-TOUCH-001`: an
  operator presses a neighbouring control instead of the intended one and changes device state.
  `HAZ-TOUCH-002`: a press on a small target is missed and the operator believes it was taken.
  Decisions 3 to 6 control the geometry. Neither is controlled for a product that declares the wrong
  pitch, which nothing here can detect.
- **IEC 62366-1 (usability engineering)** is a design input: whether these sizes suit a product's
  users, gloves, posture and environment is that product's usability evaluation, which no build check
  replaces.
- **The figures are provisional.** They are engineering placeholders chosen by this project. They are
  not clinically validated, not reviewed by anyone with domain competence, and not taken from a
  standard.

## Decision

1. **The panel is declared.** A screen recipe states `[panel] pixelPitchMicrometres` (50 to 2000,
   square pixels). There is no default. A screen with a touch target and no declaration is refused.
2. **The profile is declared.** `[touch] profile` is `standard` or `gloved`, required with the pitch.
   The figures belong to the compiler, not the recipe, so that a profile's name means one thing;
   `report.json` records the figures applied.

   | | size | spacing | critical size | critical spacing |
   |---|---|---|---|---|
   | `standard` | 9 mm | 1 mm | 10 mm | 2 mm |
   | `gloved` | 15 mm | 3 mm | 18 mm | 5 mm |

   *Critical* is a node annotated `@safety_critical`, and every `CriticalButton`.
3. **The measured rectangle is the one a press resolves to**, not the drawn face: every option of a
   choice, every key of a `ButtonGroup`, the buttons of a `Stepper`, the track of a slider, every row
   and paging button of a list in every page and of an open `Dropdown`, the pager of a `Table`. A
   `TextInput` is included, although a press on it asks for nothing: an operator touches it to type. A
   test presses every pixel of every committed screen and requires the answer to lie in a measured
   rectangle.
4. **Size** applies in both directions.
5. **Spacing** between two controls is the gap between their rectangles. Parts of one control may
   abut, since a gap between them would be a dead zone inside the control; their centres must then be
   at least the minimum size plus the minimum spacing apart. Where one of a pair is critical, the
   stricter figures apply to the pair. An open list is measured against itself and against a
   `CriticalButton`, which are all that can be pressed while it is open.
6. **A target partly under a later node is refused**: what remains to press is not what was measured.
   An open list is the exception: what it may cover is `MDUX-X010`'s rule, which already keeps it off
   every verified node, and so off every `@safety_critical` control.
7. The refusal is `MDUX-X015`, a local extension ([A2-DRAFT-G3](../parity/dictionary-extension/A2-DRAFT-G-accessibility.md)),
   naming the node, its size or distance in millimetres, the profile and the minimum. The check is
   host-side; no governed module changed.

## Consequences

- **Fixed part heights limit the panels a paged or stepped control can be used on.** A paging or step
  button and a table pager are 24 px high and the author cannot enlarge them. Under `standard` they
  need a pitch of at least 375 um (417 um when critical), and under `gloved` at least 625 um (750 um
  when critical). A product with a finer panel cannot use `OptionList`, `WheelPicker`, a paged
  `Table` or `List`, or a paged `Dropdown`. Making those heights follow the node is a change to the
  governed geometry, left to a separate decision.
- The committed screens declare a demonstration pitch of 420 um, coarse enough for those parts. It
  describes no particular product. Five of them needed their layout changed: more space between
  controls, taller slider and radio rows, and on the endoscope monitor the clock moved between
  `freeze` and the halt control.
- Square pixels are assumed. Reach, posture, force and activation timing are out of scope.
- Components added later must be added to `touchTargets()`; the sweep test fails if one answers a
  press outside it, for screens that use it.

## References

- Issue #494; [ADR-033](ADR-033-declared-text-contrast-minima.md) for the same shape of check.
- [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md), local extensions.
