# Reference vectors

Implementation-neutral data that a second implementation can consume to check that it reproduces
MduX's exact arithmetic ([#424](https://github.com/ambroise-leclerc/MduX/issues/424)). Data only:
inputs and expected outputs, no code. The C++ suites below **read** these files and keep no copy of
the numbers, so a vector cannot go stale without a build failing.

| File | Defines | Read by |
|---|---|---|
| `draw-tessellation.json` | vertices (binary32 bit patterns), indices and declared cost of `mdux.draw`'s rounded rectangle, border, line, arc and ring, plus the module's own sine and cosine through unit arcs ([ADR-029](../../docs/adr/ADR-029-draw-primitives-by-tessellation.md)) | `draw_spec` (`draw-tessellation-vectors`, beside the `draw-tessellation-bits` digest, which stays a second witness) |
| `container-layout.json` | a `.medui` source, a surface and the ordered nodes `{id, kind, x, y, w, h}` or the diagnostic codes it is refused with (`Column`, `Grid`, `Overlay`, fill division, alignment, positioned children, depth and overflow) | `medui_tools_spec` (`medui-container-layout-vectors`) |
| `line-breaking.json` | a text, per-scalar advances, a limit and a line advance, and the lines `{start, end, width, y}` or the refusal of a word that does not fit; font-independent | `text_tools_spec` (`text-bake-wrap-vectors`) |

`schemas/*.schema.json` describe each file; `medui_tools_spec` validates all three with
`mdux.tools.schema` (`vectors-schema`). Floats are eight lower-case hex digits of the IEEE-754
binary32 bit pattern, so no decimal round trip is involved on either side. The reader is test code
(`VectorFile.hpp`); no governed module gains a JSON parser.

## What these are not

- Not a conformance claim. They pin what MduX does today; where the accepted MedUI decision records
  say otherwise they are left out, not bent. For line breaking, MduX refuses a text that begins with
  a space and breaks after a hyphen that follows any scalar, where MEDUI-DEC-012 keeps leading
  spaces and requires a word scalar on both sides of the hyphen; no vector covers either case.
- Not a replacement for the pinned MedUI corpus. The container-layout and line-breaking files are
  candidates to move into it once [MedUI#32](https://github.com/Compliatory/MedUI/issues/32),
  [MedUI#35](https://github.com/Compliatory/MedUI/issues/35) and
  [MedUI#34](https://github.com/Compliatory/MedUI/issues/34) are in a pinned release (they are
  accepted as MEDUI-DEC-011, -012 and -009 on MedUI `main`).

## Changing a vector

Deliberately altering one expected value fails the suite that reads it. A vector changes only with
the behaviour it pins, in the same diff, with the reason: for tessellation that also means the
`draw-tessellation-bits` pin, and a sibling port is told, because the comparison surface moved.
