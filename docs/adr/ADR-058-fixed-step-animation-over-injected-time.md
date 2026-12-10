# ADR-058: Fixed-step animation over injected time

- **Status:** Proposed (maintainer acceptance)
- **Date:** 2026-12-09
- **Issue:** #531 (epic #388, child A9)

## Context

Nothing on a screen moved. Page changes of a `Table`, `List` or `OptionList` were instantaneous and the
`ActivityIndicator` was a still face. A transition or a periodic indicator must not cost the properties the
screen already has: time is injected ([ADR-018](ADR-018-bounded-input-and-update-order.md) clause 6), a replay
reproduces every frame, layout is measured at build time, and the frame path allocates nothing.

## Decision

1. **Time model.** The governed module `mdux.medui.motion` computes every phase from the time the host passes in
   `MotionView::nowMs`, in whole steps of 20 ms. It holds no state and reads no clock.
2. **What moves.** One transition kind, `Fade`, on a page change of `Table`, `List` and `OptionList`: the page
   left fades out over the first half, the page arrived at fades in over the second. No frame mixes the two, so
   the draw cost of a frame is that of one end, never their sum. One periodic motion: the `ActivityIndicator`
   turns once per period. Both interpolate between shapes the compiler measured; nothing is laid out or measured
   on the device.
3. **Closed sets.** Easing is `Linear`, `EaseIn`, `EaseOut` or `EaseInOut`, evaluated in integer fixed point.
   A transition lasts 100 to 500 ms in whole steps. A period is 500, 1000 or 2000 ms; duty cycles are 25, 50
   or 75 percent. Two elements of one period are in phase, because the phase depends on the time alone.
4. **Reduced motion** is a run-time setting of the host, like its theme. A transition becomes an immediate
   change; the indicator draws its still face, the first step of its turn. A flash an alarm standard mandates is
   not covered by this setting: its period belongs to the alarm priority work (E1), which must say so when it
   arrives. No alarm exists here.
5. **What never animates.** A displayed value is never tweened. A `@safety_critical` node declares no motion
   without `animation_requirement` (`MDUX-X020`). A duration or period outside the sets is `MDUX-X021`; an
   unknown easing or transition is `MEDUI-E034`.
6. **Nothing is activatable while a transition runs**, by pointer or keyboard, including a `CriticalButton`.
   So that no critical action waits, **no transition is declared where a `CriticalButton` can be on screen**
   (`MDUX-X037`, decided by the maintainer on 2026-12-10; `HAZ-IP-ANIM-04`). A screen holding one declares no
   `transition`. The product compile applies the same rule across screens: the frame, a layer and what it opens
   over, every screen a change names, and every screen where the change names no other end (`Back` from a screen,
   `Next`, `Previous`, a control of the frame).
7. **Evidence.** `mdux-verify-ui` renders the start, middle and end of each declared transition, with and without
   reduced motion, and a periodic node at two phases and a whole period (`VUI018`). A scenario selects reduced
   motion (`motion <full|reduced>`) and expects a named phase (`expect motion <node> <settled|outgoing|incoming>`).
   The claim for an intermediate frame is the weakest one that holds: it differs from both ends only inside the
   node's own rectangle. No intermediate frame is pinned to a golden.

## Alternatives not taken

- **Animating from a wall clock or a frame counter.** A replay would not reproduce the frames.
- **Free-form keyframes or author-defined curves.** Their cost and their end states could not be bounded or
  reviewed from the source.
- **Tweening values** (a bar or a number gliding to its new value). A frame would show a value nobody measured.
- **Cross-fading or sliding both pages at once.** Twice the draw budget, and a frame readable as neither page.

## Consequences and limits

- A screen with a `CriticalButton` has no animated page change, and a frame holding one leaves the product with
  none. An `ActivityIndicator`'s period blocks no press and stays allowed.
- Compiled packages carry motion members only where declared, so screens without motion are byte-identical.
- `A7` (#529) is expected to reuse the transition model for pages and layers; nothing here provides either.
- No usability review of durations, periods or the still face has been made, and nothing here is a
  certification or compliance claim.
