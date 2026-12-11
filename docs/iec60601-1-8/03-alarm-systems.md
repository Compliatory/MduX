# IEC 60601-1-8:2006 §6 — Alarm systems

The clause `AlarmBanner` and `AlarmList` (#537) are designed against, and the one
that most needs a boundary drawn through it: most of it describes the device's alarm logic, and a
smaller part describes what the operator sees and does.

Section numbers and headings below were checked against the standard's table of contents; see
[`README.md`](README.md#authorized-source-verification). What each clause *requires* was not
checked, so the prose describes each subject in general terms and says who owns it.

Every section answers the same question: does MduX provide a mechanism for this clause? It either names
what [ADR-062](../adr/ADR-062-alarm-presentation.md) added or says **not provided**. Naming a mechanism is not
a statement that it meets the clause.

## §6.1 Alarm condition
<!-- pointer: A closed priority set, High, Medium and Low, bound by the host (ADR-062); determining a condition and assigning its priority stay with the manufacturer. -->

This clause is understood to cover how an alarm condition is determined and how it is assigned
one of a small, fixed set of priorities, with the priority tied to how quickly the operator must
respond and how severe the potential harm is.

Two halves, two owners. **Determining** that a condition exists and **assigning** its priority are
risk-management judgements about the device, made by the manufacturer under
[`../iso14971/`](../iso14971/); MduX has no basis for them. **Representing** a priority is a presentation
concern: the host binds each alarm with a member of the closed set `AlarmPriority`, no screen authors one,
and a value outside the set is refused rather than drawn in a default style.

## §6.2 Disclosures for intelligent alarm system
<!-- pointer: Not provided: an intelligent alarm system is device logic, and what must be disclosed about it is the manufacturer's to document; MduX has no such logic. -->

This clause is understood to concern what a manufacturer must make known about an alarm system
that decides for itself whether a condition warrants an alarm, rather than comparing a value with
a limit.

MduX provides no mechanism. It contains no alarm logic of any kind, intelligent or otherwise, and
would receive the outcome of a device's decision as an input.

## §6.3 Generation of alarm signals
<!-- pointer: Visual signals are drawn by AlarmBanner and AlarmList, coded by colour, shape and text with flashing over injected time (ADR-062); auditory signals are not provided and not planned. -->

The clause covers how alarm signals are produced. It contains both the visual and the auditory
side, and MduX's position differs sharply between them.

### Visual alarm signals

The standard is understood to require that the visual signal distinguish priorities in more than
one way and be perceivable by an operator at the intended position, with flashing behaviour that
differs by priority; its table of indicator-light characteristics is part of this clause.

`AlarmBanner` and `AlarmList` draw each priority with a colour, a number of bars and a word together, flash
the mark over injected time at a period set by the priority, and keep flashing when the host asks for reduced
motion. The compiler refuses anything that could be drawn over their region (`MDUX-X034`), and
`mdux-verify-ui` renders every priority and phase (`VUI021`). The periods and shapes are demonstration values
with no clinical or usability evaluation. The periods, the duty and the colours sit inside ranges reported by
secondary sources; those ranges have not been checked against the official text, and whether the figures meet
this clause has not been assessed.

What remains with the manufacturer: whether the signal is perceivable at the device's real viewing distance,
angle and ambient light, which depends on the display, its mounting and its environment, and whether a drawn
element satisfies a requirement written for an indicator light. A red `StatusIndicator` is not an alarm signal.

### Auditory alarm signals

The standard gives auditory signals detailed treatment — distinguishable patterns per priority,
and bounds on their characteristics. MduX provides no mechanism, and none is planned: epic #388
lists audio as an explicit non-goal, and sound generation belongs to the host. A pause or acknowledge
event reaches the host, and the host changes what it plays.

## §6.4 Disclosure of delays
<!-- pointer: Not provided: the delays between an alarm condition and its signal are measured and disclosed by the device's manufacturer, since only the whole pipeline can be measured. -->

This clause is understood to concern the delays between a condition arising, being recognised, and
being signalled, and the obligation to make them known.

MduX provides no mechanism. The latency from a device's decision to a frame on screen is partly
MduX's — recording a frame is bounded and allocation-free — but the end-to-end delay the clause
cares about runs through acquisition, processing and the display pipeline, and only the device
can measure or bound it.

## §6.5 Alarm presets
<!-- pointer: Not provided: storing, selecting and restoring alarm presets is device behaviour, and clinical defaults remain the manufacturer's. -->

This clause is understood to cover how sets of alarm settings are stored, selected and restored.

MduX provides no mechanism. Which preset applies to which patient population, and what happens
to presets across a power loss, are clinical and device decisions. A selection control would be an
ordinary component the host binds to its own state.

## §6.6 Alarm limit
<!-- pointer: LimitEditor (ADR-077) presents and constrains an operator's entry of a low and high limit; the values, their defaults and applying them remain the manufacturer's. No conformity is claimed. -->

This clause is understood to cover how alarm limits are set and shown.

MduX provides one presentation mechanism, `LimitEditor`
([ADR-077](../adr/ADR-077-paired-alarm-limits.md)): a low and a high limit shown together, a pair that is
inverted, equal, off its grid or out of range refused, an edit that would meet the other limit refused, and a
change applied only after a separate confirmation. It constrains the operator's entry of a limit; it does not
decide, store, audit or apply one. Which ranges and defaults are clinically right remains with the
manufacturer, as does any other means this clause may expect. No conformity is claimed.

## §6.7 Alarm system security
<!-- pointer: Not provided: restricting who may change alarm settings is a device access-control policy with no MduX mechanism; the security process it belongs to is in docs/iec81001/. -->

This clause is understood to concern protecting alarm settings from unintended or unauthorised
change.

MduX provides no mechanism. Access control over settings is a device policy;
[`../iec81001/`](../iec81001/) covers the security process it belongs to.

## §6.8 Alarm signal inactivation states
<!-- pointer: AcknowledgeAlarm and PauseAudio are closed, traced events delivered to the host, which owns the alarm state; an acknowledged alarm is shown as such (ADR-062). -->

The standard defines how an operator may suspend or acknowledge an alarm signal — for one signal
or all of them, for a bounded time or until the condition changes — and requires that the
inactivated state be visible; it summarises the states in a table.

MduX carries the operator's **intent** and nothing more: a `CriticalButton` whose `on_press` is
`AcknowledgeAlarm` or `PauseAudio` resolves to that closed event with its requirement. The host owns the alarm
state those events change, the timers that end a pause, and the decision whether an inactivation is permitted
at all. An entry the host marks acknowledged stays listed with a steady outlined mark. No indication of an
audio pause is drawn by these components; a host that needs one authors it.

## §6.9 Alarm reset
<!-- pointer: Not provided: no reset event is carried (ADR-062 decision 11). -->

This clause is understood to concern the operator action that clears an alarm signal whose
condition has ended.

The closed set of system events holds no reset: [ADR-062](../adr/ADR-062-alarm-presentation.md) decision 11
leaves it out until the clause has been read. Which alarm state a reset clears would, as
for every other inactivation, be the host's.

## §6.10 Non-latching and latching alarm signals
<!-- pointer: Not provided: whether a signal latches is device state; the alarm components draw whichever alarms the host reports and never infer that one ended. -->

This clause is understood to cover signals that end with their condition and signals that persist
until the operator acts.

MduX provides no mechanism for latching. It is state about an alarm, and the host owns it: a latched signal is
one the host keeps giving to `AlarmBanner` or `AlarmList`, which remove nothing themselves.

## §6.11 Distributed alarm system and distributed information systems about alarm conditions
<!-- pointer: Not provided: alarms delivered to remote equipment or networks are a device and system concern; MduX has no network code. -->

This clause is understood to cover alarm systems spread across more than one piece of equipment,
where a signal is generated or repeated somewhere other than where the condition was detected, and
what happens when that link fails.

MduX provides no mechanism, and none is planned. It has no network code, and whether a remote
display shows an alarm is a system architecture question for the manufacturer. A remote display
built with MduX would receive the alarm state from its host like any other.

## §6.12 Alarm condition system logging
<!-- pointer: Not provided: a record of alarm conditions and operator responses is a device record; the two events are inputs the host can log, not a log. -->

This clause is understood to concern recording alarm conditions and the operator's responses to
them.

MduX provides no mechanism. A log of alarm events is a device record. The acknowledge and
pause events are inputs the host can log, and nothing more.

## §6.13 Alarm system functions
<!-- pointer: Not provided: the clause describes the alarm system as a whole, of which MduX is at most the on-screen part. -->

This clause is understood to describe the functions of an alarm system taken together, which the
standard illustrates with a figure of the whole chain.

MduX is at most one part of that chain, the part that draws a visual signal and carries the
operator's intent back. The functions as a whole belong to the device.
