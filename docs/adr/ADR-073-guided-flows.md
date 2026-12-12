# ADR-073: Wizards and checklists, forward only from a completed step

## Status
Proposed

## Context
Epic #388 child D4 (#535, drafted as A2-DRAFT-D4) adds a step indicator with its steps and a checklist. A guided
procedure is where skipping has a clinical consequence, so the questions needing a decision are: what a step is,
who says it is complete, what the toolkit enforces, and what the operator is shown.

## Medical Device Considerations
- IEC 62366: the indicator shows every step, the current one and the ones done, by position and shape. Whether a
  procedure's steps are the right ones is the manufacturer's.
- IEC 62304: refusals, press, focus and the absence of any input sequence that skips a step are covered by
  `tests/medui/WizardTests.cpp` and the `flow-panel-procedure` scenario; rendered states by
  `verify.screen.gallery-flows` and `verify.screen.flow-panel`.
- Risk management: records in `software_development_file/records/guided-flows.json`.
- Cybersecurity: no change.
- Nothing here establishes certification or compliance.

## Decision
1. **Local extensions** (ADR-027 D3). `Wizard` declares `steps` (one text key a step, 2 to 8), `source`,
   `requirement`, `width`, `height` and optionally `spacing` and a transition. `Checklist` declares `items` (1 to 8
   text keys), `source`, `requirement`, `width`, `height` and `color`.
2. **A wizard is a third paged container** (ADR-070). One child container a step, in step order, in one rectangle;
   only the current step is drawn, pressed and focused. It inherits what a page may not hold (`MDUX-X039`), one
   switcher a screen (`MDUX-X040`), per-step measurement, budget and golden verification.
3. **Complete is the host's decision, bound per step.** The host binds a `PageSlot` holding the current step and one
   `completed` boolean per step; a list of another length or a current step outside the list is refused. The toolkit
   decides nothing about what complete means.
4. **What the toolkit enforces.** `wizardStep()` is the one rule: back is refused only at the first step; forward is
   refused at the last step and while any step up to and including the current one is incomplete. A button that is
   not admitted resolves to no press, takes no focus and is not outlined as one. The indicator is not pressable, so
   input has no way to name a step.
5. **The binding is drawn as given.** A host may bind a current step that lies beyond an incomplete one (resuming a
   procedure, or a step it has since invalidated). It is drawn truthfully - the earlier step shows no done mark - and
   forward stays refused until the earlier step is complete again. Refusing the frame instead would blank a procedure
   at the moment the host withdraws a step.
6. **Progress without colour** (ADR-034). Each step shows its word; a done step a ticked box, a step not done an
   empty one; the current step a bar under its word. A wizard bound without completion shows no box, and an unbound
   wizard shows no current step and offers no button.
7. **A checklist is a sixth choice control** (ADR-037) laid out vertically. The host binds one entry per item, each
   true, false or absent; a list of another length is refused. An absent entry draws no mark, which is not
   unchecked. Pressing an item reports the node and the item; the host decides whether it becomes checked.
8. **A transition between steps** is the fade of ADR-058, where declared; nothing is activatable while it runs and
   none may be declared where a `CriticalButton` can be on screen (`MDUX-X037`).
9. **No new diagnostic code.** A repeated or same-text key is `MDUX-X006`, a number of containers other than the steps' is
   `MDUX-X005`, and a list outside its bounds `MDUX-X013`.
10. **Verification.** `mdux-verify-ui` checks every step current, each with the forward button refused and offered,
    and each checklist all unchecked and all checked.

## Alternatives Considered
- **Requiring only the current step to be complete.** Rejected: after the host invalidates an earlier step, input
  could still move on past it.
- **Refusing a binding whose current step lies past an incomplete one.** See decision 5.
- **A pressable indicator that jumps to a completed step.** Rejected: back already reaches it, and an indicator that
  navigates is a second path to keep from skipping.
- **Completion derived from the checklists in a step.** Rejected: a step's completeness is often not a checklist
  (a measurement taken, a device primed), and the toolkit would then be deciding it.
- **A horizontal checklist.** Not asked for.

## Consequences
- Positive: skipping by input is refused in one function that press, keyboard and replay all use.
- Negative: the toolkit cannot tell a step wrongly reported complete from a right one (open hazard).
- A screen with a wizard cannot also have tabs, a pager or a drawer.
- A wizard holds no `CriticalButton`; a procedure whose last step triggers a critical action places it beside the
  wizard, and the host gates it.

## References
- [A2-DRAFT-D4](../parity/dictionary-extension/A2-DRAFT-D-containers.md)
- ADR-027, ADR-034, ADR-037, ADR-058, ADR-060, ADR-070
