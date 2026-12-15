# ADR-094: Frame snapshot identity and the frame boundary

## Status

**Proposed**, 2026-12-15, for #437. Nothing here is implemented. It changes no runtime behavior, no
compiled artifact and no shared pin until accepted.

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
[ADR-018](ADR-018-bounded-input-update-order-and-action-policy.md) fixes the input, update, render order but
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
   frame number, and each typed binding offered with it carries the id it was made for. `FrameSnapshot::join()`
   refuses (`SnapshotError`) an absent snapshot, a binding of another id, a frame number that does not
   follow the last, and a binding set that is partial for the screen's declared slots.
3. **Whole or nothing.** A refused join yields no frame: `render()` takes a joined snapshot, so there is
   nothing to draw from a refused one, and no partial frame is recorded.
4. **A node with no slot stays a normal drawn state** (unbound controls show no mark, ADR-037 and others).
   "Missing" in B01 means a *declared slot* with no entry, which MduX can state because a screen declares
   its slots; it does not mean every node.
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

Not started. Order of work once accepted: `SnapshotId` and `FrameSnapshot` with unit tests, then the id on
each binding, then `FrameBoundary`, then the four vectors out of `knownGaps`.

## References
- [ADR-018](ADR-018-bounded-input-update-order-and-action-policy.md), [ADR-027](ADR-027-dictionary-extension-and-local-extensions.md), `docs/parity/behavior-matrix.md`.

## Approval
- **Decision Date**: pending maintainer acceptance
