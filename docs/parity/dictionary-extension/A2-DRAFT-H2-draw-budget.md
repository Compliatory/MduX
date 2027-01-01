# A2-DRAFT-H2: A draw budget that holds the screen's worst case

**Proposed as [MedUI#104](https://github.com/Compliatory/MedUI/issues/104), not accepted**: the text below is the draft as written; the proposal describes MduX at `cf337e6` and prevails where they differ.
No contract release is assigned. Implemented ahead of the pin as a local extension of the
MduX compiler (ADR-027 D3); the decision is [ADR-068](../../adr/ADR-068-declared-worst-case-draw-cost.md).
This draft establishes no certification or conformity claim.

## Grammar entries

None. The budget is declared by the product's recipe, not by a screen source.

## Diagnostics

- `MDUX-X038`: the declared draw budget cannot hold the screen's worst case, with every value, page, popup and state
  at its fullest.

## Conformance cases a claiming consumer must pass

1. A screen whose budget is one vertex, index or command below its worst case is refused; at the worst case it is
   accepted.
2. No accepted screen records more than its stated worst case, in any approved locale or bound state.

The figures themselves are a consumer's: they follow from how it tessellates, which the contract does not fix.
