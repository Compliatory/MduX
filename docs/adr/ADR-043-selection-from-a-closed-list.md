# ADR-043: Selection from a closed list

## Status
**Proposed** (maintainer acceptance). Epic #388 child B3, issue #486.

## Context

A choice of up to eight options is on the screen at once (ADR-037). A longer list does not fit, and
every way of showing part of it hides the rest. A2-DRAFT-B3 proposes `Dropdown`, `WheelPicker` and
`OptionList`. Two things have to be decided before any of them draws: what an open list may cover, and
how an operator reaches the entries that are not shown.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The failure modes this
  decision introduces are listed in decision 10 as `HAZ-LIST-001` to `HAZ-LIST-005` and pointed at
  from the risk management file.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Nothing here was evaluated with users; row height, paging and the wheel's two buttons are usability
  questions.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: no allocation,
  no value and no open or page state held between frames.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **The list is closed and fixed in size.** At most 32 `options` (`MDUX-X005`) and 1 to 8
   `visible_rows`, odd on a `WheelPicker` (`MDUX-X007`). The compiled node carries every key; nothing
   grows at run time.
2. **A `Dropdown`'s list is placed by the compiler.** Rows as high as the node, plus a 24px pager
   strip if the options exceed one page, directly below the node, or above it when below has no room,
   or no screen at all (`MEDUI-E051`). The rectangle is compiled into the node and checked by the
   schema, and it is drawn after every node.
3. **What the list may cover.** Never a `CriticalButton`, `SignalTrace`, `VulkanViewport`,
   `NumericDisplay`, `Clock` or `StatusIndicator` (`popupMayCover()`, in the governed schema), nor any
   node the compiler verifies: one with a golden, `@safety_critical` or an authored `position`
   (`MDUX-X010`). A later alarm layer (E1) forbids its own components by extending `popupMayCover()`.
4. **While a list is open, it is the only thing a press reaches**, with one exception: a
   `CriticalButton` still resolves. A press on a row or a pager acts, and one elsewhere inside the list (an
   empty row of the last page) does nothing; a press outside the list, the face
   included, is a `Cancel` of that list and nothing beneath it. `Cancel` asks the host to close; the
   bound value is not changed. At most one list is open.
5. **Bounded paging, no scrolling.** An `OptionList` and an open `Dropdown` show `visible_rows` entries
   from a page boundary, with a previous and a next button; the host binds the page (`first`). A
   `WheelPicker` shows the selection in its centre row and moves one entry per press of its two
   buttons; its rows are not targets. Neither wraps, and a spent button loses its outline. Animated
   transitions wait for A9.
6. **Values are refused, never repaired.** `SelectionBinding` rejects an index outside the list, more
   than one on a single choice, more than `max_selected`, a page that is not a boundary, and `open` on
   anything but a `Dropdown`. A control with no selection shows no mark and no entry on its face;
   on a wheel the centre row is empty and the list starts under it. `OptionList` states
   `selection: Single` or `Multiple`, and `Multiple` requires `max_selected` (`MDUX-X009`) no larger
   than the options.
7. **Interaction.** `resolvePress()` gives a `SelectionCommand`; `selectionChosen()`,
   `selectionPage()` and `selectionStepped()` compute the host's next value and refuse rather than
   clamp. `PressLatch` activates only over the armed row. The keyboard stops on every part shown, as
   for a choice control (ADR-037): no arrow keys. While a list is open the stops are its parts and the
   critical controls, and `KeyboardOperator::escape()` answers `Cancel`.
8. **Verification.** `mdux-verify-ui` checks every option's words where they can be drawn: in its row
   on its page, at the wheel's centre, and on a `Dropdown`'s face. It renders the further views these
   need, and the state matrix covers the first, middle and last view of each control, open and closed.
9. **Local extensions.** The three components, `MDUX-X009` and `MDUX-X010` and the extended texts of
   `MDUX-X005` to `MDUX-X007` are local until the contract defines them (ADR-027 D3, A2-DRAFT-B3).
   The five interaction states of ADR-031 apply; data quality does not.
10. **Failure modes recorded.**

| Id | Failure | Control | Open |
|---|---|---|---|
| `HAZ-LIST-001` | An entry chosen that was not meant | Release over the armed row, no free scrolling, no wrap, two entries that read the same refused | No confirmation step |
| `HAZ-LIST-002` | A selection shown that is not the device's | Refused rather than clamped; unbound shows no selection | Staleness is the host's decision |
| `HAZ-LIST-003` | An open list hiding what must be seen | Decision 3, checked by the compiler and the schema | A caption or panel may be covered; no alarm layer exists yet |
| `HAZ-LIST-004` | A press falling through an open list, or a halt swallowed by it | Decision 4 | A list the host never closes keeps other controls unreachable |
| `HAZ-LIST-005` | A chosen entry out of sight on another page | None on an `OptionList` | Nothing says that another page holds a chosen entry |

## Consequences

- The verifier binds every list to its first entry, closed at the first page, for the static frame.
- Preview fixtures gain `selections`.
- `render()`, `resolvePress()` and the keyboard operator take a `SelectionBinding`; a caller that
  passes none sees every list closed at its first page.
- The open, choose, cancel, paging and wheel sequences are committed replays
  (`generated/scenario/selection-panel-interaction/`): the `.scenario` language gained `bind`, `wait`,
  a press on a part of a control and the control expectations (ADR-020).

## Alternatives considered

- **A popup sized at run time.** Rejected: what it covers could not be checked before the device runs.
- **Free scrolling.** Rejected: it needs retained position and momentum, and a press would depend on
  when it lands.
- **Letting an open list swallow every press.** Rejected: a halt control must not need two presses.
- **Closing on a press outside and delivering the press beneath.** Rejected: one press would both
  dismiss a list and change a setting the operator could not see.
