# ADR-068: Declared worst-case draw cost

## Status
Proposed

## Context
A screen's recipe declares a draw budget (`maxVertices`, `maxIndices`, `maxCommands`), and `DrawList` refuses a write
beyond it. Nothing derived the budget from the screen: `mdux-meduic` counted some kinds (charts, tables, dates, button
faces, alarm regions, tiles, marks) as a floor and left the rest, and the first frame that bound a long word, a full
page or a state mark could be the one that did not fit. A refused frame is a blank display at the moment there is most
to show. ADR-026 AC-03 asks for one cost function, shared by compiler and runtime, over compiled fields alone, and
epic #388 child H2 (#561) records that it needed its own design.

## Medical Device Considerations
- IEC 62304: the function is governed code that decides whether a screen is accepted. An under-estimate is the
  hazardous direction; it is tested against real draw lists rather than argued.
- Risk management: records in `software_development_file/records/draw-budget.json`.
- IEC 62366, cybersecurity: no change.
- Nothing here establishes certification or compliance.

## Decision
1. `mdux.medui.cost` (governed) gives `nodeCost()`, `screenCost()` and `budgetHolds()` as `constexpr` functions of a
   compiled screen. The prices of primitives are `mdux.draw`'s constants.
2. **Text is a compiled field.** The number of glyphs a node's words take depends on the approved text packages, which a
   compiled screen does not carry. `mdux-meduic` counts it, the widest over the approved locales, into
   `CompiledNode::glyphBound`. Digits placed by a compiled pattern are read from the payload.
3. **Every state is included.** A node that admits an interaction state or a data quality carries the heaviest mark of
   each, whether or not a host ever binds one. Table cells carry their quality marks.
4. **Data bounds are the runtime's.** A trace is costed at `maxSamplesPerTrace`, a viewport at
   `maxWaterfallRows` × `maxWaterfallBins`, a closed `Dropdown` with its list open.
5. **Commands.** No painter changes the clip, so one `render()` starts at most one command. `screenCost()` says one
   command for a non-empty screen; a painter that clips has to change this.
6. `mdux-meduic` refuses a budget below `screenCost()` with `MDUX-X038`, a local extension (ADR-027 D3).
7. **Runtime assertion.** The emitted screen carries `static_assert(budgetHolds(screen))`, so a device build cannot link
   a screen whose budget does not hold. `render()` keeps its per-frame check against the budget unchanged.

## Alternatives Considered
- **`render()` refuses a screen below its worst case before drawing.** Rejected: a device links only emitted screens,
  which the assertion covers with no run-time cost, and the host verifier has to be able to draw an under-budgeted
  screen to say which state does not fit.
- **`render()` compares each node with `nodeCost()` and refuses an excess.** Rejected: a model defect would then blank a
  frame that fits its budget.
- **Bound text by node width instead of compiling a count.** Rejected: a combining mark has no advance, so width bounds
  nothing, and `maxGlyphsPerRun` per word would inflate budgets past the 16-bit index.
- **Take the largest state over the nodes rather than all of them.** Rejected: a host may bind a state on every node in
  one frame.

## Consequences
### Positive
- A screen compiled and linked cannot exhaust its budget because of what is bound to it.
- AC-03 is met for every component in the dictionary.

### Negative
- The estimate is pessimistic: every state on every node, every cell marked, every popup open at once. Budgets grow
  accordingly, and with them the host's buffers; `endoscope-monitor` went from 4096 to 6144 vertices.
- Every screen with text is re-baked: `package.json` gains `glyphBound`.
- The header form of an emitted screen now needs `import mdux.medui.cost;` before it.

### Risks
- A painter that records a primitive the function does not count. `verify_ui_spec` draws every node of every committed
  screen at its fullest and compares; a new component adds its fullest slot there.
- The bound covers approved locales only. A pseudo-locale, or any package a screen does not approve, may be longer and
  is still held by the per-frame check.
- A screen assembled by hand rather than compiled carries no `glyphBound` unless its author writes one.
- A host that records other content into the same `DrawList` sizes it for both.

## Implementation Notes
`include/mdux/medui/Cost.cppm`; `tools/medui/Compile.cpp` (`glyphBound()`, `MDUX-X038`); `tools/medui/Emit.cpp`.

## References
- ADR-008 decision 1, ADR-026 AC-03, ADR-027 D3, ADR-029.
- Issues #388, #561.

## Approval
- **Decision Date**: pending maintainer review
