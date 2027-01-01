# A2-DRAFT-A9: Fixed-step animation and reduced motion

**Proposed as [MedUI#94](https://github.com/Compliatory/MedUI/issues/94), not accepted**: the text below is the draft as written; the proposal describes MduX at `cf337e6` and prevails where they differ.
Contract release R8. Implemented ahead of the pin as a local extension of the
MduX compiler (ADR-027 D3); the decision is [ADR-058](../../adr/ADR-058-fixed-step-animation-over-injected-time.md).
This draft establishes no certification or conformity claim.

## Grammar entries

| Field | On | Value |
|---|---|---|
| `transition` | `Table`, `List`, `OptionList` | `Fade`; requires `duration` and `easing` |
| `duration` | with `transition` | 100 to 500 ms, in whole steps of 20 ms |
| `easing` | with `transition` | `Linear`, `EaseIn`, `EaseOut`, `EaseInOut` |
| `period` | `ActivityIndicator` | 500, 1000 or 2000 ms |
| `animation_requirement` | a node declaring either motion | the requirement that asks for it |

## Diagnostics

- `MDUX-X020`: a `@safety_critical` node moves and no requirement asks for it.
- `MDUX-X021`: a duration or period outside the closed range.
- `MDUX-X037`: a transition declared where a `CriticalButton` can be on screen, in a screen or across a product.
- An unknown easing or transition is the existing closed-set refusal.

## Conformance cases a claiming consumer must pass

1. Each refusal above.
2. A transition's first phase is the page left, its last the page arrived at, and an intermediate phase differs
   only inside the node.
3. Under reduced motion a transition is immediate and a periodic node is still.
4. No control resolves a press while a transition runs.
5. Two replays of one scenario produce identical captures.
