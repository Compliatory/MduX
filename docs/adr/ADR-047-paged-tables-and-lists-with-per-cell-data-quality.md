# ADR-047: Paged tables and lists with per-cell data quality

## Status
**Proposed** (maintainer acceptance). Epic #388 child C5, issue #492.

## Context

A2-DRAFT-C5 proposes `Table` and `List`: rows the host holds, shown in cells of a closed kind. A table
is read across a row and down a column, so two failures matter above the rest: a value read on the
wrong row, and a stale cell taken for a current one.

## Medical Device Considerations

- **`ISO 14971:2019 §5.4 Identification of hazards and hazardous situations`.** The failure modes are
  listed in decision 8 as `HAZ-TBL-001` to `HAZ-TBL-005` and pointed at from the risk management file.
- **`IEC 62366-1:2015 §5.9 Perform user interface design, implementation and formative evaluation`.**
  Nothing here was evaluated with users; row height, rules, pager and limits are provisional.
- **`IEC 62304:2006 §5.3 Software architectural design`.** The runtime stays governed: caller-owned
  cells, a worst case declared per page, no allocation.
- This ADR establishes no certification, validation or compliance claim.

## Decision

1. **Cells are of a closed kind, one per column.** `Text` shows a key of the node's `texts`, `State` an
   index into its `states`, `Numeric` an integer in the column's template (`templates`, one per
   `Numeric` column, in order). `texts`, `templates` and `states` are beyond the draft: without them
   neither a word nor a number can be measured at build time. A list the cell kinds do not use is
   refused (`MDUX-X005`), a missing one too (`MDUX-X009`). **`Text` carries no dynamic text**: the
   draft's open question is answered with keys only, which ADR-010 already requires of fixed text.
2. **Everything is measured at build time.** Columns share the width equally; a row is 24 px. Every
   header, every word of either list in the narrowest cell of its kind and every numeric template is
   measured in every approved locale (`MEDUI-E050`). Nothing reflows.
3. **Limits**: 6 columns, 64 rows, 12 rows a page, 32 words per list (`MDUX-X013`);
   `rows_per_page` no larger than `max_rows` (`MDUX-X007`). The recipe's `[budget]` must hold a full
   page: `tableCost()`, with a mark on every cell, and the glyphs of the longest words.
   That check covers the tables and charts only; the compiler has no cost for the rest of a screen. A
   budget too small for the whole frame is refused at run time (`BudgetExhausted`), and
   `mdux-verify-ui`, which renders every node of a committed screen with full tables, fails on it.
   A numeric column's rendering is compiled into the screen: the host supplies the value, not the
   shape it is written in.
4. **The binding** is one `TableSlot` per node over caller-owned `TableCell`s, row-major, exactly
   `rows * columns` of them. Refused: more rows than `max_rows`, a short or long cell array, a `first`
   that is not the start of a page, and in any row, shown or not, a word index outside its list, a
   negative number, a number with more digits than its template, or an unknown data quality. Nothing
   is truncated or clamped. A cell without a value is blank.
5. **Paged, never scrolled.** `tablePage()` moves by one whole page and refuses at either end
   (`TableAtEnd`): no wrap, no partial page. The pager is two buttons and a track whose thumb is the
   shown share of the rows; a button with nowhere to go loses its outline. A press resolves to
   `PreviousPage` or `NextPage`; the host applies it. A table with `max_rows` no larger than
   `rows_per_page` has no pager. Rows are not selectable. Animated page transitions wait for A9.
6. **Unbound is not empty.** A table nobody bound draws nothing at all, and its pager is neither
   pressed nor focused: `resolvePress()` and `KeyboardOperator` take the `TableBinding`; a table bound with no rows
   draws its headers and rules.
7. **Data quality is per cell**, with the marks of ADR-031, inside the cell. The node itself takes no
   data quality (`StateNotApplicable`): one mark over a whole table would not say which value it is
   about. A paged table takes the interaction states on its two buttons.
8. **Failure modes recorded.**

| Id | Failure | Control | Open |
|---|---|---|---|
| `HAZ-TBL-001` | A value read on the wrong row | A rule under every row, filled or not; cells in one grid; a whole page moves, never part of one | No row banding or row numbers; the host's row order is not checked |
| `HAZ-TBL-002` | A stale or invalid cell taken for current | A mark per cell, of a different shape per member | The mark is the host's to ask for: staleness is its decision (ADR-031) |
| `HAZ-TBL-003` | A row on another page taken not to exist | The pager and its thumb; headers stay | No page number or row count; nothing alerts to a cell that matters on a page not shown |
| `HAZ-TBL-004` | No data read as an empty table | Unbound draws nothing; absent value is blank | A blank cell and a value of nothing look alike |
| `HAZ-TBL-005` | A word index naming the wrong word | `State` words differ in every approved locale (`MDUX-X006`); out-of-range is refused | The mapping from the host's meaning to the index is the host's |

9. **What `mdux-verify-ui` checks.** Every header and every word of both lists, by the text
   obligations. On the first and the last page: each data-quality member on some cell shows its mark and
   stays inside that cell, numbers are inked at the declared contrast, and the table is not painted over
   (`VUI015`). Numbers are drawn in the compiled renderings, with values of at most two digits.
10. **Local extensions**, until the contract defines them (ADR-027 D3, A2-DRAFT-C5).

## Consequences

- `render()` takes a `TableBinding`, and `NodePayload` gains one alternative.
- A word cell that is marked `Stale` is dimmed under the mark of ADR-031, which lowers its contrast.
- A screen with a table declares contrast minima and an approved text package.
- A `capture` of a scenario does not check cell words: which row shows which is the host's data.

## Alternatives considered

- **Scrolling.** Rejected by the maintainer: a row half shown, or a list moving under the eye, invites
  `HAZ-TBL-001`.
- **A vocabulary per column.** Not needed yet; one per kind keeps the declaration small. Two columns
  of states with different words share the list.
- **Truncating rows above `max_rows`.** Rejected: a row silently missing is the worst reading of all.
- **Dynamic text in a cell.** Rejected for now: see decision 1.

## Scope limits

No ADR in this repository establishes certification, validation, production readiness, or
regulatory compliance. These records document engineering decisions and the reasoning behind them;
see [`docs/regulatory-compliance.md`](../regulatory-compliance.md) for what this project does and
does not claim, and [ADR-006](ADR-006-no-reproduction-of-normative-standard-text.md) for the rule
that keeps normative standard text out of the tree.
