# ADR-062: Alarm presentation with a closed priority set and an unoccludable region

- **Status:** Proposed (maintainer acceptance)
- **Date:** 2026-12-10
- **Issue:** #537 (epic #388, child E1)
- **Builds on:** [ADR-031](ADR-031-interaction-and-data-quality-states.md), [ADR-034](ADR-034-colour-is-never-the-only-carrier-of-a-state.md), [ADR-058](ADR-058-fixed-step-animation-over-injected-time.md), [ADR-059](ADR-059-screens-layers-and-navigation.md)

## Context

A screen has to show the alarms its host reports and carry the operator's two requests back. MduX detects
nothing, assigns no priority, produces no sound and keeps no alarm state. The failure modes this design is held
against are: a priority misread; an alarm covered by something else; an acknowledged alarm read as resolved; a
list read as complete when it was cut; and a stale list read as current.

[`docs/iec60601-1-8/`](../iec60601-1-8/) is the design input. Its clause numbers and headings were checked
against a table of contents only; the text under them was not read. Nothing below states what a clause requires,
and nothing here is a claim of conformity to IEC 60601-1-8.

## Decision

1. **Two components, both local extensions.** `AlarmBanner` shows at most one alarm and `AlarmList` up to
   `max_rows` (at most 8), in the order the host gives. Both state `source`, `requirement` and `messages`, a closed
   list of text keys. Neither has a colour field.
2. **One closed priority set**, `AlarmPriority`: `High`, `Medium`, `Low`. The host binds it with each alarm; a
   screen never authors it. It is defined once, in `mdux.medui.schema`, with its colour, word, shape and period,
   for the later parameter tile (#538) to share.
3. **Three carriers.** Colour (`Theme.Colors.Fault` for `High`, `.Alert` for `Medium` and `Low`), shape (three, two or one upright
   bar) and word (`STR-ALARM-HIGH`, `-MEDIUM`, `-LOW`, required in every approved locale). Words and messages are
   drawn in `Theme.Colors.Title`, never in the priority colour, so their contrast does not depend on it. Two
   priority words, or two messages, that draw alike are `MDUX-X006`.
   A frame holding an active alarm with no bound text is refused (`AlarmTextUnbound`): a mark alone does not say
   which alarm it is.
4. **Flashing is a property of the priority**, over injected time: `High` 500 ms, `Medium` 2000 ms, `Low` steady,
   half of each period filled. Only the mark changes, filled or outlined; the bars and the words stay. **The
   host's reduced-motion setting does not remove it.** Reduced motion (ADR-058) removes movement that carries no
   information; this change of phase carries priority and the fact that an alarm is unacknowledged, and no
   position moves. The figures are demonstration values, not clinically validated. Secondary sources report
   ranges for flashing rate, duty and the colour of a low priority; these periods, the half duty, the steady `Low`
   and its change from blue to `Alert` (decided 2026-12-10; those sources name cyan or yellow, and the themes hold
   no cyan) sit inside them. **The ranges have not been checked against the official text of any standard**, and no
   conformity is claimed. `Medium` and `Low` therefore share a colour and are told apart by bars, word and
   flashing.
5. **Acknowledged is shown, not removed.** The host marks an entry acknowledged: it stays listed with a steady
   outlined mark. The component never infers that a condition has ended; an alarm leaves the list only when the
   host stops giving it.
6. **Refused, never truncated.** An unset or unknown priority, a message outside the list and more alarms than
   rows are refused when bound and again at each frame.
7. **Empty is not "all clear".** With no slot the region draws nothing and counts as deferred. With a slot and no
   alarm it draws its frame alone: the host reports none. No text says that nothing is wrong.
8. **Freshness is the host's.** An alarm node takes the data-quality states of ADR-031, so the host can mark a
   list `Stale`. Nothing on the device times a list out.
9. **The region cannot be covered** (`MDUX-X034`): not by a node painted after it, whatever either is; not by an
   open `Dropdown` list, whatever its paint order; and not by a modal layer, where the product compile reports the
   same code through the one never-cover table, `layerMayCover()`. This is the draft's `alarm-region-occluded`.
10. **Two closed system events**, `AcknowledgeAlarm` and `PauseAudio`, authored on a `CriticalButton`'s
    `on_press` and traced as every `ActionTrace` is. The host applies them or refuses them; audio is the host's.
11. **No reset event.** Whether one belongs in the set depends on what IEC 60601-1-8:2006 §6.9 requires, which
    has not been read. Adding a member later is compatible with every committed screen; removing one is not.

## Clauses, and who answers for them

| Citation | What MduX supports | What stays the manufacturer's |
|---|---|---|
| IEC 60601-1-8:2006 §6.1 Alarm condition | a closed priority set to present | detecting a condition and assigning its priority |
| IEC 60601-1-8:2006 §6.3 Generation of alarm signals | drawing a visual signal with the carriers and phases above | whether it meets the clause on the device; all auditory signals |
| IEC 60601-1-8:2006 §6.8 Alarm signal inactivation states | two traced requests and a shown acknowledged state | the states themselves, their timers and their permission |
| IEC 60601-1-8:2006 §6.9 Alarm reset | nothing | everything |
| IEC 60601-1-8:2006 §6.10 Non-latching and latching alarm signals | drawing what the host still reports | whether a signal latches |
| IEC 60601-1-8:2006 §6.4, §6.5, §6.6, §6.7, §6.11, §6.12 | nothing | delays, presets, limits, security, distribution, logging |

## Failure modes

| Failure | Control | Residual |
|---|---|---|
| Priority misread | colour, bar count and word; verified per theme (`VUI021`) | no usability evaluation; translations not reviewed |
| Alarm covered | `MDUX-X034` at screen and product compile | what a host draws over the surface itself |
| Acknowledged read as resolved | it stays listed, outlined | the difference is one of fill; not evaluated with operators |
| Cut list read as complete | overflow is refused, so the frame is not recorded | the host has to choose what to give, and to say that more exist |
| Stale list read as current | the host may mark it `Stale` | nothing detects staleness on the device |

## Consequences

A screen with an alarm region cannot overlap it, even with decoration. A host with more alarms than rows must
select them itself. A modal layer must be placed clear of the region on every screen it opens from.

No ADR in this repository establishes certification, validation, production readiness, or regulatory compliance.
See [`docs/regulatory-compliance.md`](../regulatory-compliance.md) and
[ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md).
