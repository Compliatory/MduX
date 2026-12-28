# ADR-094: Frame snapshot identity and the frame boundary

## Status

**Accepted**, 2026-12-15, for #437, by maintainer instruction. Acceptance changed no runtime behavior, no compiled
artifact and no shared pin. The implementation follows in steps, recorded under Implementation Notes: the compiler's
required-slot list (decision 4), the snapshot identity, the join and `render()`'s refusal (decisions 1 to 3 and 6) and
`FrameBoundary` (decision 5) exist. The Implementation Notes name the committed screens that declare a required snapshot.

## Context

The pinned MedUI INTERACTION and BINDING vectors (rules I05 and B01) describe a *snapshot*: the set of
values the host binds for one frame, named by an id and a frame number. Three INTERACTION vectors
(`snapshot-boundary`, `snapshot-missing`, `snapshot-mixed`) and one BINDING vector (`mapping-snapshot`)
state what a conforming implementation does with it:

- a frame runs in a fixed order: consume the input, update the application, bind the snapshot, render,
  capture - and what is captured is the frame that was rendered from that one snapshot;
- no snapshot, or a snapshot holding a value that belongs to another snapshot, fails the whole binding
  and publishes nothing.

MduX binds typed slots by node id (`ReadingBinding`, `TextBinding`, `LockBinding` and the others), validates
each on its own, and treats a node with no slot as a normal, drawn state. Nothing names a snapshot, orders
the boundary or compares one value's snapshot with another's (`docs/parity/behavior-matrix.md`, BINDING).
[ADR-018](ADR-018-bounded-input-and-update-order.md) fixes the input, update, render order but
not the identity of what is bound.

## Medical Device Considerations

- A frame drawn from values of two instants is a hazard: a number and its alarm state, or a value and its
  data quality, may disagree on screen. Naming the snapshot makes that mix detectable instead of drawn.
- Risk control: a mixed or missing snapshot draws nothing from it; the previous frame is not presented as
  current.
- No claim of conformity to any standard follows; this is evidence for an engineering decision.

## Decision

1. **A snapshot has an identity**: a `SnapshotId` (a bounded token) and a frame number that rises by one per
   frame. It is host-supplied and never inferred.
2. **A `FrameSnapshot` joins the existing bindings, it does not replace them.** It holds the id and the
   frame number, and each typed binding offered with it carries the *complete* identity it was made for - the id and the frame number - so a stale binding of the previous frame fails even when the host reuses a token. `FrameSnapshot::join()`
   refuses (`SnapshotError`) an absent snapshot, a binding of another id or frame, a frame number that does
   not follow the last, and a binding set that is partial for the screen's required slots.
3. **Whole or nothing.** A refused join yields no frame: `render()` takes a joined snapshot, so there is
   nothing to draw from a refused one, and no partial frame is recorded.
4. **Required slots are declared, which MduX does not do today.** `docs/parity/behavior-matrix.md` records that
   no screen declares binding sources. This ADR therefore adds one: the compiler emits, per screen, the closed
   list of slots a host must bind (node id and slot kind), taken from the nodes that read a bound value, and
   `join()` matches entries against that list. A declared slot with no entry fails the join. A node that reads
   no bound value, and an unbound control that a component's own ADR defines as a normal drawn state (no mark,
   ADR-037 and others), is not in the list, so "unbound" stays distinct from "missing". The declaration is a
   compiled-screen change and a new committed artifact field, to be specified when this ADR is accepted.
5. **The boundary order is a type, not a convention.** `FrameBoundary` exposes `consume`, `update`, `bind`,
   `render`, `capture` as steps that can only be taken in that order, and `capture` returns the snapshot id it
   captured so the verifier compares it with the rendered one. Time text (for example a `Clock`) is read from
   the snapshot's instant, never from a clock.
6. **Governed zone**: all of it in `MduXCore`, std only, no allocation, no exception; a snapshot is a view over
   caller-owned storage.

## Alternatives Considered

- **Leave the vectors as known gaps.** Honest, and what stands today; it keeps INTERACTION and BINDING
  unclaimable.
- **Make the harness simulate a snapshot.** Refused by the repository's own rule: a harness never compensates
  for a missing runtime property.
- **Stamp the id on every slot type only.** Cheaper, but nothing then orders the boundary, and a missing
  slot cannot be told from an unbound control.

## Consequences

### Positive
- A mixed frame becomes a detected error. Four vectors can be run for real.

### Negative
- Every typed binding gains an id field and `render()` gains a parameter; every host and example call site
  changes. This is the cost, and why it needs acceptance first.

### Risks
- B01's "missing fails" can be read as contradicting point 4 above; the corpus owner should confirm the
  reading (a request is drafted for MedUI).

## Implementation Notes

### Decision 4 as specified (#437, 2026-12-23)

Decision 4 left the declaration "to be specified". This is what was built, for the maintainer to confirm or amend:

- **Opt-in per screen.** A recipe states `[snapshot] required = true`; absent, the screen is compiled as before and
  keeps its bytes. This follows [ADR-063](ADR-063-stated-data-quality.md) decision 1, where refusing everywhere was
  rejected because every existing host would stop drawing. It narrows the Negative consequence above: only a host of
  a screen that declares the table has to change.
- **Which nodes.** `slotKindOf()` in `mdux.medui.schema` names the binding a node reads its value from, or none. Its
  set is the one `hasQuality()` already gives for ADR-063 (the nodes that show a bound value) plus `Table` and
  `List`, whose values are cells. `tests/medui/SnapshotSlotTests.cpp` holds the two functions to each other over
  every committed screen. Selections, range values, entry fields, pages and states are not in it: each has an
  unbound appearance that its own ADR defines as normal (ADR-037, ADR-038, ADR-063 decision 4).
- **The artifact field.** `package.json` gains `requiredSlots`, an array of `{ "node", "slot" }` in node order,
  written only when declared; `slot` is a member of `SlotKind` (`Reading`, `Time`, `Status`, `Signal`, `Viewport`,
  `Scalar`, `Chart`, `Trend`, `Table`, `Alarm`, `Parameter`, `Quantity`, `Sweep`, `Duration`, `Patient`). The emitted
  C++ carries the same list as `ScreenPackage::requiredSlots`.
- **The list cannot be partial.** `ScreenPackage::validate()` refuses (`RequiredSlotsInconsistent`) a list that is not
  exactly the screen's value-reading nodes, each once and in node order. The recipe table is refused on a screen where
  no node reads a bound value, because an empty list is how "not declared" is written.
- **Not decided here.** B01's "missing fails" for a screen that does not opt in (the Risk above) is unchanged: such a
  screen still draws an unbound value as its component defines.

`infusion-device` declares the table (five `Status` slots): each of its states is one the host must have stated for
the frame, since an unbound `DeviceStatus` shows an empty face. `quantity-panel` declares it too (two `Quantity` slots,
#643): a new value is typed against the one in force, so a frame has to show both. Its two scenarios replay under it.
`endoscope-monitor` declares it (a clock, a status, a video surface, a reading and a trace), and so does `ecg-panel` (a
status and a trace), the screen `EcgClassifierExample` was given for the two values it measures.

### Decisions 1 to 3, 5 and 6 as built (#437, 2026-12-23)

- **Identity** (`mdux.medui.snapshot`): `SnapshotId` is a token of 1 to 32 letters, digits, `.`, `_` and `-`, held by
  value; `SnapshotStamp` is the id with the frame number. Both are host-supplied.
- **The identity on each binding.** The fourteen typed bindings that can hold a required value derive from
  `SnapshotStamped` and gain `stampedWith(stamp)`. The stamp is a view of the host's `SnapshotStamp`, not a copy
  (decision 6, and a temporary is refused at compile time). Held by value it grew `render()`'s stack frame past the
  4096-byte determinism limit, which is not raised.
- **The join** (`FrameSnapshot::join()`, in `mdux.medui.screen`, where the bindings are): refuses `Absent`,
  `FrameOutOfOrder`, `ForeignBinding`, `Mixed`, `MissingSlot` and `Unstamped`. A stamped binding of another snapshot is
  a mix even when the screen requires nothing of it and even when it holds nothing. A chart needs every series, a
  sweep every channel, and a clock the binding's time.
- **Whole or nothing.** `render()` takes the joined snapshot as its last argument. On a screen with `requiredSlots` it
  refuses `SnapshotRequired` without one joined for that screen, and proves the join again over the bindings it was
  given (`SnapshotChanged`), before anything is recorded. A screen without the list ignores the argument.
- **The boundary.** `FrameBoundary` takes `consume`, `update`, `bind`, `render`, `capture` in that order only;
  `capture()` returns the stamp that was bound, and `lastFrame()` feeds the next `join()`. `abandon()` ends a frame
  whose snapshot was refused. It orders steps and does nothing else: a host that does not call it is not stopped.
- **Tools.** `mdux-verify-ui` and its product composite clear the list in their own copy, as they do for ADR-063
  decision 6, and so does the one-node copy `tests/verify_ui/CostTests.cpp` draws. `mdux-preview` names its fixture as
  one snapshot (`preview-fixture`, frame 1), stamps every binding it made from it and joins them, so a fixture that
  leaves a required value out is refused as a host's frame would be.
- **The scenario replay of a panel** (#643). A replayed frame is one `advance`, however many updates it runs:
  `replayPanelScenario()` settles a snapshot once the batch is applied, and every recording of that advance - the frame
  observed, the frame captured, the frames that isolate a state's mark - states it. The id is `scenario-replay` and the
  number rises by one per advance from 1, so a replay repeats exactly. A required value the scenario leaves unbound is
  not refused by the scenario compiler: the frame is refused at replay by the join, as any host's is, so the rule is
  written once. `mdux-verify-scenario` then stops the run with `VSC008`. `replayMonitorScenario()` does the same for the
  endoscope monitor, whose recorder binds every value of the screen itself.
- **The monitor's window** (#643). `MedicalScreenMonitorExample` settles after `updateMonitor()`, records, and takes the
  capture once the frame has been submitted for presentation. A frame skipped before that is settled again under the
  same number. One submitted to an out-of-date surface keeps its number: the presentation adapter does not tell whether
  it was shown, and a number must not name two frames. `recordMonitorFrame()` stamps the bindings it makes, so its
  callers state a snapshot and never a stamp. The patient field is the operator's text and carries none.
- **A host.** `InfusionApp` (`examples/support/InfusionApp.hpp`) records its frame, page and layer from one snapshot.
  `settle()` (since #643 `SettledFrames`, which the replay shares) takes the boundary's consume and update steps,
  which `pointer()`, `advance()`, `loseFocus()`, `open()` and `show()` did, and names the snapshot of the frame after
  the last captured. Each of those gives up a snapshot settled before it, since the join compares identities and
  cannot tell when a value was read. `recordFrame()` and `recordPage()` stamp their bindings with it and hand it to
  `PanelHost::record()` (`PanelExtras::snapshot`, `lastFrame`), which stamps the tables, durations and quantities it
  holds, joins and renders. `captured()` takes bind, render and capture once the lists are recorded. The boundary's
  bind and render steps are therefore taken after the recording they name, in one call: the host has three screens to
  a frame and one boundary, and the join itself is inside `record()`. A refused join is reported as
  `ScreenError::SnapshotRequired`; the `SnapshotError` behind it is not carried out of `record()`.

### Order of work

Done: the required-slot list, the identity, the join, `render()`'s refusal, `FrameBoundary`, and the three
INTERACTION `snapshot-*` vectors, which run through those types in `tests/conformance/InteractionVectorTests.cpp` and
left `knownGaps`. The vectors' screens require nothing, so they exercise `Absent` and `Mixed`, the order and the
capture; `MissingSlot` is covered by `tests/medui/SnapshotTests.cpp` only. The BINDING vector `mapping-snapshot` is not
run: MduX has no adapter for that profile (`docs/parity/behavior-matrix.md`). A host binds a snapshot since the infusion controller's does, and the preview joins its fixture
as one; the replays of a panel and of the endoscope monitor do since #643, as do the monitor's window and
`EcgClassifierExample`. The screens that show a bound value and declare nothing are the demonstration panels, the
gallery and the other infusion screens; whether each should is a decision for its own author.

## References
- [ADR-018](ADR-018-bounded-input-and-update-order.md), [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md), `docs/parity/behavior-matrix.md`.

## Approval
- **Decision Date**: 2026-12-15
