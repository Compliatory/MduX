# ADR-074: Transient notices restricted to non-safety information

## Status
Proposed

## Context
Epic #388 child D5 (#536, drafted as A2-DRAFT-D5) adds a toast: a short message shown for a while and then gone. It
disappears whether or not anyone read it, which is why it may carry nothing that matters. Questions needing a
decision: what makes the restriction enforceable, what happens when notices arrive faster than they are shown, where
one may lie, and how time and verification work.

## Medical Device Considerations
- IEC 62366: a notice can be missed. The compiler refuses what it can recognise as safety information, an
  annotation or a requirement; it cannot tell what the words of a message mean. That stays a review item, recorded as
  an open hazard.
- IEC 62304: the refusals, the queue, the time behaviour and no-allocation are covered by tests in `tests/medui/`, the
  rendered notices by `verify.screen.toast-panel`, `verify.screen.gallery-toasts` and the `toast-panel-queue`
  scenario.
- Risk management: records in `software_development_file/records/transient-notices.json`.
- Cybersecurity: no change. The queue is bounded and caller-owned, so posting cannot exhaust memory.
- Nothing here establishes certification or compliance.

## Decision
1. **Local extension** (ADR-027 D3): `Toast` declares `width`, `height`, `messages` (1 to 16 distinct text keys),
   `source`, `queue` (1 to 8) and `duration` (2 000 to 60 000 ms, a multiple of 20), and optionally `transition`,
   `fade_duration` and `easing`, all three together. The messages are the whole set: there is no free text. The
   limits are provisional.
2. **No safety information.** A `Toast` annotated `@safety_critical` or declaring a `requirement` is refused
   (`MDUX-X044`). It takes no `cv_check`, so no golden names it. Safety information belongs to the alarm components
   (ADR-062), which stay until the host clears them; the diagnostic's remedy says so.
3. **Bounded queue, drop newest.** The host gives a `NoticeQueue` storage of exactly `queue` entries. The notice
   shown counts as one. Posting into a full queue drops the new notice and counts it (`droppedCount()`), as
   MEDUI-DEC-008 does for events. An index outside `messages` is refused, never substituted, and is not a drop.
   Accepted notices are shown one after another, each for `duration`.
4. **Time is injected** (ADR-058, ADR-020). What is shown is a function of the posts and the time passed to
   `render()`, so a scenario replays it exactly. The fade is inside `duration`, quantised to the animation step, and
   removed under reduced motion; the notice's time is not.
5. **A notice never gates input.** Its fade is not an `ActiveTransition`, so nothing is withheld while it runs and
   `MDUX-X037` does not apply to it: a screen with a `CriticalButton` may declare a fading notice. A notice takes no
   press and no focus.
6. **Placement.** One `Toast` a screen, an unpositioned direct child of an `Overlay`. It may share pixels only with
   `Label`, `Paragraph`, `Divider`, `Image`, `Icon`, `Card` and container backgrounds that are drawn before it and are
   not verified (`MDUX-X010`; a `CriticalButton` is also `MEDUI-E072`). This is stricter than an open list's rule,
   which also lets it lie over controls: a press under a notice would reach a control the operator cannot see, since
   the notice takes none itself. Nothing may be drawn over it (`MDUX-X045`), an open `Dropdown` list may not reach
   it, and no alarm region may share its place whatever the order (`MDUX-X034`). It is not placed on a page, step or
   drawer (`MDUX-X039`), on a product's frame screen or a modal layer, or over any node of the frame
   (`MDUX-X045`). A modal layer opened over a screen may cover its notice, which is accepted because it carries no
   safety information.
7. **Verified shown and not shown.** `mdux-verify-ui` checks the screen with nothing posted, and one frame per
   message with that message posted, at full opacity.

## Alternatives Considered
- **Drop the oldest, or replace the shown notice.** Rejected: it would cut short a notice the operator may be reading,
  and the issue asks for newest dropped.
- **A press that dismisses a notice.** Rejected: it would make the notice a control, with a target size, a focus
  position and an action.
- **A rule on the words of a message.** Rejected: nothing here can decide whether a sentence is safety information.
- **Anchoring the notice to the surface rather than an Overlay.** Rejected for the reason in ADR-072.

## Consequences
- Positive: how long a notice can be on screen, how many can wait and what it can hide are decided at build time.
- Negative: a screen must reserve a region of static content, or nothing, for its notices.
- A `NoticeQueue` belongs to one screen's `Toast`; a product that navigates keeps one per screen, or rebinds a queue
  only where the node's id and declaration are identical.
- Like a drawer, a scenario capture does not check the colour or words of a node a notice can lie over.

## References
- [A2-DRAFT-D5](../parity/dictionary-extension/A2-DRAFT-D-containers.md)
- ADR-027, ADR-043, ADR-056, ADR-058, ADR-062, ADR-072
