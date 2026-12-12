# ADR-085: Role-gated controls compiled as one screen per role

## Status
Proposed

## Context
Epic #388 child E14 (#550, drafted as A2-DRAFT-E14) restricts some controls to some operators: a service-only
calibration, a clinician-only workflow step. The hazard is access control that fails open: a control hidden at run time
by a check someone forgot, a role nobody stated treated as "all", a role that changes while a gesture is under way, or
a safety control that a role cannot reach at all.

Questions needing a decision: where absence is decided, who states the role, what a role may gate, and what happens to
the space a gated control leaves.

## Medical Device Considerations
- IEC 62366: which roles exist, which control belongs to which, and whether a gap where a control would be confuses the
  other roles all need usability and clinical review. **None has been made.** The role names in the committed example
  are placeholders.
- IEC 81001-5-1 and IEC 62304: this is a design input for access control, not an implementation of one. How a host
  learns that an operator is a clinician or a service engineer (authentication) is outside this library. No conformity
  to any standard is claimed.
- Risk management: records in `software_development_file/records/role-gated-controls.json`.

| Failure mode | Control |
|---|---|
| A gated control is hidden but still answers | It is not hidden: the compiler drops the node, so the other role's package has no rectangle, draw, focus stop or event for it. |
| The host states no role | A role variant is refused as a whole: `render()` yields `RoleNotStated`, `resolvePress()`, every `KeyboardOperator` call and every gate take nothing. No role is assumed. |
| The host states another role or a near spelling | Compared whole and exactly with the package's role; a mismatch is the same refusal. |
| The role changes between press and release | The role is part of the lockout each gate is told, so a changed role cancels what is held; the operator drops its focus and any staged value when the stated role differs from the last call's. |
| Two variants are mixed up | A package id ends in `-<role>`, so a gate that compares screen ids cancels on a change; `roleVariant()` selects nothing for duplicated roles, differing role sets or a non-variant member. |
| A role not stated unlocks a screen lock | `LockGate` treats a refused role as taken input, not as an engaged lock: it consumes every event and ends any attempt, begins none and yields no `UnlockRequest`, whether the lock's own slot is open or not. |
| A role cannot reach a safety control | `CriticalButton`, `ConfirmAction`, alarms, banners, `ScreenLock` and containers cannot be gated (`MDUX-X074`), nor can a `@safety_critical` node or the screen's initial focus. |
| A control only a gated button opens | A product of one role compiles its navigation graph from that role's variants; a screen that becomes unreachable is refused. |
| A malformed package overflows or doubles | `validate()` refuses an unknown or repeated name, a role outside the set, an id not ending in the role, a gate missing the active role's bit or naming a role beyond the set. |

## Decision
1. **One compiled variant per role** (the issue's first option), each its own package. The role set is closed and
   declared in the screen recipe, `[roles] names = [...], active = "..."`, two to eight names of `[a-z][a-z0-9]{0,15}`;
   the active role is the one this compile is for. A product states `[product] role` and every screen it lists must be
   that role's variant (`MDUX-X075`).
2. **`@roles(NAME, ...)`** is a node annotation with bare names. An unknown name is `MEDUI-E035`, an empty list
   `MDUX-X072`, a repeat `MDUX-X073`, a malformed `[roles]` table, a table nothing is gated by, or an id that does not
   end in `-<active role>` is `MDUX-X071`. It is admitted only on leaf controls (`Button`, `IconButton`, `Label`,
   `Paragraph`, `Divider`, `Checkbox`, `Switch`, `ToggleButton`, `Slider`, `Stepper`) whose ancestors are layout
   containers; everything else is refused (`MDUX-X074`), so a new component is not gateable until someone adds it.
3. **Absence is a compile decision.** The layout is solved on the whole screen and gated nodes are then dropped, so a
   gated node's slot stays empty and every other control is at the same rectangle in every variant. That is what lets
   the acceptance test say "nothing resolves at its rectangle". A `focus_order` entry naming a dropped node is
   removed from that variant; any other reference to it is refused.
4. **The host states the role through `LockBinding::operatingAs(role)`**, the binding every input call already
   requires (ADR-083), so leaving it out is not possible and nothing defaults. A variant with a binding that states no
   role, or another, is locked out. A package that is no variant is unaffected.
5. **`CompiledNode::gate`** records, as a bitmask over the package's role list, who may use a node. It is checked by
   `validate()` and compared by `isMirrorOf`, so the mirrored arrangement cannot disagree.
6. **Destinations are named by stem.** One source is compiled once per role, so a literal destination in it would be
   the same in every variant while the destination packages have role-suffixed ids. In a screen compiled for a role,
   `navigate: screen("detail")` and a `Menu`'s `targets` therefore name the destination's stem, and the compiler
   writes `detail-<role>` into the package, so a role's navigation graph is closed over that role's variants. The
   product recipe names its screens, layers and pagers explicitly and is not rewritten. The cost is that a role
   variant cannot navigate to a screen that is not itself a variant of the same role; a destination the role does not
   hold is refused by the product compile (`MDUX-X022`/`X042`), whose message says how a variant names one.
   `roleVariant()` likewise accepts only variants of one screen: the same stem, so `home-clinician` and
   `settings-service` are two screens. **A maintainer must accept or change this rule.**
7. **Cost.** Each variant is a full screen artifact with its own draw budget, so `mdux.medui.cost` is unchanged; the
   price is artifacts times roles. The in-package mirrored arrangement of ADR-056 is untouched.

## Admission (ADR-026)
Recipe table, annotation, package members, product member, five diagnostics, runtime refusal, tests, no-allocation
test and a committed pair (`role-panel-clinician`, `role-panel-service`) verified by `mdux-verify-ui` as their own
roles. Not a component, so no inventory row beyond the epic child and its `localEntries`.

## Consequences
- **Residual hazard.** The role is the host's statement. Authenticating an operator, and ending a session, are outside
  this library; a host that states the wrong role gets the wrong, but internally consistent, screen.
- **Residual hazard.** A gap where a control would be is left deliberately; whether that confuses another role is a
  usability question not yet asked.
- **Residual hazard.** Each variant is separately verified; nothing proves two variants of one source differ only by
  the gated nodes beyond the tests of the committed pair.
- A host that does not pass a role to a role variant gets a refused screen; non-role packages are unchanged.
- The annotation, `[roles]`, `[product] role` and `MDUX-X071` to `MDUX-X075` need a shared-contract change when pinned.

## Alternatives considered
- **A role mask on one compiled screen.** Rejected: absence would be a run-time check in every entry point, which is
  the failure mode this issue exists to remove.
- **Collapsing the gap.** Rejected for now: controls would move between roles and the absent rectangle could not be
  tested.
- **Defaulting an unstated role to the least privileged.** Rejected: which role that is would be a guess; refusing is
  the safe direction.

## References
- Issue #550; `docs/parity/dictionary-extension/A2-DRAFT-E-clinical.md`
- ADR-006, ADR-027, ADR-056, ADR-059, ADR-083

Note (#557): ADR-091: the locale key is part of the lockout beside the role.
