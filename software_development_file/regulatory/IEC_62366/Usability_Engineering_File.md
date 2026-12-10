# Usability Engineering File — MduX

> Filled-in example for MduX itself. See
> `software_development_file/templates/IEC_62366/Usability_Engineering_File.md` for the blank
> template, and `docs/iec62366/README.md` for the underlying clause-by-clause guidance.

## Document control

- **Product / software item:** MduX's UI layer — `mdux.draw` (`include/mdux/draw/Draw.cppm`, the
  governed description of a frame) and `mdux.render.vulkan` (`include/mdux/render/`, the adapter
  that renders one)
- **Revision note:** this file previously described an HTML/CSS path — `MedicalUiRenderer`,
  `MedicalUiConfig`, `MedicalUiContent`, `UiFileWatcher`. Issue #127 deleted it. That path never
  rendered anything: `MedicalUiRenderer::render()` recorded no Vulkan commands and nothing parsed
  the HTML, so the mechanisms this file used to cite were not mechanisms.
- **Scope note:** MduX provides UI *building blocks* — bounded, budgeted geometry rendered through
  Vulkan — not a finished device's usability engineering file. A manufacturer's actual use specification, evaluation results, and summative testing are
  theirs to conduct and document. This file states plainly what MduX's mechanisms can and cannot
  feed into that process.

## 1. Use specification

> `IEC 62366-1:2015 §5.1 General`

Not applicable to MduX as a library — intended use, patient population, and use environment are
application-specific and belong to the manufacturer's own use specification.

## 2. Application specification

> `IEC 62366-1:2015 §5.2 Establish application specification`

MduX renders an application-supplied `mdux::draw::DrawList` — rectangles in pixel coordinates,
each carrying a colour and a mode — through a fixed-budget Vulkan pipeline
(`mdux::render::UiRenderer`). This is the mechanism, not the application specification itself: the
application defines what its UI does, by calling the draw list directly or by declaring a screen in
`.medui` (§4).

## 3. Hazard-related use characteristics

> `IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations`

The use-related failure modes of the toolkit's interaction patterns are recorded as hazards, with
the requirements that control them, in [`records/`](../../records/)
([ADR-057](../../../docs/adr/ADR-057-lifecycle-records-per-interaction-pattern.md)): for example a
stale value read as live, a press on a neighbouring control, a value read in the wrong unit, text too
small at the working distance. A `.medui` node's `requirement` string and `@safety_critical`
annotation let a screen name its own requirement, but nothing resolves that string against these
records. A record names a failure mode; it is not a use scenario, and a manufacturer identifies the
hazard-related use scenarios of its device (`IEC 62366-1:2015 §5.4 Identify and describe hazard-related use scenarios`).

## 4. User interface specification

> `IEC 62366-1:2015 §5.6 Establish user interface specification`

A screen is specified declaratively in `.medui`: the closed component dictionary
(`docs/medui/grammar.json`), compiled to a bounded, budgeted artifact whose rectangles, goldens and
declared minima (contrast, touch target, text size) are verified at build time. A host may still
build a `DrawList` directly. Which screens a device has, what each is for and what its users do with
them is the manufacturer's specification, not something MduX holds.

## 5. User interface evaluation plan

> `IEC 62366-1:2015 §5.5 Establish user interface evaluation plan`

Not conducted by MduX itself. What MduX can now do that it could not before is show that a given
frame renders to the pixels it was asked for: `tests/render/PixelTests.cpp` renders offscreen and
compares every pixel against an expectation (issues #125, #126).

That is rendering correctness, not a usability evaluation. It answers "did the rectangle land
where the code said" and says nothing about whether a user can operate the resulting interface
safely — do not read "verification" of the former as evidence for the latter.

## 6. User interface design and implementation

> `IEC 62366-1:2015 §5.6 Perform user interface design and implementation`

Implemented in `mdux.draw` (governed: vertices, indices, draw commands, budget enforcement),
`mdux.render.vulkan` (adapter: shader modules, descriptor set layout, pipeline layout, pipeline,
the frame buffers and the record path) and the Vulkan SC adapter modules
`mdux.vulkansc.memory`/`mdux.vulkansc.objects`.

## 7. Formative evaluation

> `IEC 62366-1:2015 §5.7 Perform formative evaluation`

Not conducted by MduX itself — iterative usability evaluation with representative users is the
manufacturer's own activity, using their own screens as the artifact under test.

## 8. Summative evaluation

> `IEC 62366-1:2015 §5.9 Perform summative evaluation`

Not conducted by MduX itself, and not automated by anything in this repository — summative
evaluation for hazard-related use scenarios requires real representative users and is the
manufacturer's responsibility. See
`docs/iec62366/03-usability-engineering-process.md` for the clause's own note that §5.8 marks a
possible further design iteration rather than a separately numbered activity.

## Justification records

```json
{
  "justification_id": "JUS-018",
  "standard": "IEC 62366-1:2015",
  "clause_ref": "IEC 62366-1:2015 §5.3 Identify known or foreseeable hazards and hazardous situations",
  "rationale": "Toolkit failure modes with a use-related consequence are recorded as Hazard records per interaction pattern and validated as one ComplianceProgram. They carry no severity or probability and are not a device's use scenarios; nothing resolves a screen's requirement string against them.",
  "evidence_refs": [
    "docs/adr/ADR-057-lifecycle-records-per-interaction-pattern.md",
    "tests/governance/RecordRegisterTests.cpp"
  ]
}
```
