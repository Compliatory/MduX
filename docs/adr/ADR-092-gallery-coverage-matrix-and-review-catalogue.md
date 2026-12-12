# ADR-092: The component gallery's coverage matrix and review catalogue

## Status
Proposed

## Context
Epic #388 child H1 (#560). AC-11 of [ADR-026](ADR-026-component-admission-criteria.md) asks for "an instance in the component
gallery in every state, theme and approved locale", and AC-08 for a golden-annotated instance of every component. #516 gave the
gallery (`ComponentGalleryExample` and the `gallery-*` screens), and `check_gallery_coverage.py` only asks that each
dictionary component *opens a block* on some page. That says nothing about states, themes or locales, and the inventory
(`docs/medui/component-inventory.json`) therefore recorded AC-11 as `partial` for every component.

Two things were already true of the tree and are easy to miss. `mdux_compile_screen()` registers one `verify.screen.<id>.theme.<theme>`
test per approved theme (#398) and a `.rtl` test per screen (ADR-056), so a theme and the right-to-left arrangement *are*
verified on every leg - but the outcome lives in a CTest result and nowhere that can be committed, reviewed or gated. And
`states.json` (#455) already holds the draw-list golden of every state mark in every theme. What was missing is a single
derived statement of *which combinations are evidenced*, a gate that refuses a combination with no evidence, and the images a
reviewer can look at.

Questions needing a decision: what a matrix cell is and what makes it `verified`, how a theme and a direction become
committed evidence without multiplying the bundle, what the catalogue is and where it goes.

## Medical Device Considerations
- This is **verification and review evidence, not product behaviour.** Nothing in the matrix or the catalogue is a
  usability validation, a clinical review, a native-reader approval, a certification or a statement of production readiness
  (IEC 62366 and IEC 62304 work remain the manufacturer's). `verified` means *the compiled screen and its headless render agree
  in that appearance* (ADR-014 decision 4: internal consistency, not truth). The generated matrix says so in its own header.
- The hazard this addresses is a review that looks complete and is not: a state, theme or locale nobody rendered, taken for
  covered because the page "exists". The control is that absence of evidence is `missing` and `missing` fails the gate.
- Risk management: `software_development_file/records/gallery-review-catalogue.json`.

| Failure mode | Control |
|---|---|
| A cell is reported verified on no evidence | A cell is `verified` only when every piece of evidence it names is present and says the obligation held; a run, golden or outcome that is absent, refused, not passed or over other obligations makes it `missing` (`test_generate_gallery_matrix.py` has a case for each). |
| A new component, state, theme or approved locale is silently uncovered | The axes are read from the tree (the closed enums in `Screen.cppm`, `generated/theme/*`, `docs/i18n/locales.json` and each page's approved text packages), so a new member adds `missing` cells and the Lint step fails. A state in `states.json` outside both closed sets stops the generator. |
| A run holds every outcome yet failed | Contrast, indicator and motion checks add no outcome (VUI013, VUI015, VUI018). `appearances.json` records the run's own verdict as `passed`, and a run without one is not evidence. |
| The matrix is stale, or hand-edited | `--check` regenerates it from the committed bundles and compares bytes; it contains no timestamp and no path. |
| The catalogue is read as evidence | It is never an input to verification (D5), carries the commit and artifact digests it was rendered from, and its pages repeat the non-claim. |

## Decision
1. **The matrix is generated and gated.** `tools/docs-lint/generate_gallery_matrix.py` writes `docs/medui/gallery-matrix.json`
   and a human index `docs/medui/gallery-matrix.md`; `--check` (a Lint step) fails when either is not what the generator
   writes, and when any cell is `missing`. Axes: component x state x theme x approved locale x layout direction, where a
   state is `default`, each non-`Enabled` `InteractionState` and each non-`Valid` `DataQuality` (read from the governed enums,
   so a new member is a new row). A cell is `V` verified, `N` not-applicable (the whole state row, with its reason) or `M`
   missing. The pages are those `check_gallery_coverage.py` already names, plus the one screen it records a component as reviewed on
   elsewhere (`ScreenLock`, `lock-panel`).
2. **What `verified` means.** A *default* cell: the component opens a block on a page that has a node of its kind (or is a
   layout container the compiler resolves away: Row, Column, Grid, Overlay) and that page's run in that theme, direction and
   locale held every obligation. A *state* cell additionally needs a node of the component with a `states.json` golden in that
   state and theme, not refused by the runtime, and `StateMarkPresent`, `StateMarkContained` and `StateMarkDistinct` `Held` in
   `verification.json` for that locale. **Data quality of a `Table` or `List` is per cell** (ADR-047): there is no node state,
   so those cells rest on the page run having passed, whose table check shows a mark of every non-valid member on cells by
   index and refuses a cell without one. That check reaches only the cells of the first and the last page, whose member is
   `(row * columns + column) mod 4`, so the generator derives from the node's compiled `columnKinds`, `rowsPerPage` and
   `maxRows` which members those cells carry and leaves the others `missing`: a table too small to show a member is not
   verified for it. That is page-level evidence, stated as such; it is the weakest evidence in the
   matrix and a per-member outcome would be better. Not-applicable states come only from the grammar (`stateCarriers`,
   `dataQuality`) and the inventory's AC-07 reason.
3. **Appearances are committed per bundle.** `mdux-verify-bake` now also runs the screen in every approved theme and in both
   layout directions (the governed palette and each theme, left-to-right and right-to-left) and writes `appearances.json`: per
   run and locale, the count of outcomes that held, the count enumerated, a SHA-256 over the sorted
   `check`/`nodeId`/`state`/finding of all of them, and the run's `passed`. Recording every outcome again would multiply the
   committed bundle by eight; the digest is comparable with the one a reader computes from that locale's outcomes in
   `verification.json`, so equal digests mean the same obligations held in that appearance (the generator does exactly
   that). The issue asks for theme scopes "as locales are today"; this is the compact form of that, chosen for the size of the
   tree. The cost is that a theme-specific outcome cannot be read from the bundle, only whether the set is the same and
   held; a failing appearance is still reported by the bake and by `verify.screen.<id>.theme.<theme>`. **Every screen's bake
   now renders eight times as many scopes**; re-baking every screen took about six minutes on a 24-thread machine (the one measurement made; the cost of CI's cold build on a smaller runner was not measured).
   The `verify.screen.*` tests are kept: they verify the *committed* bundle independently of what the bake recorded.
4. **The locale axis is read, not listed.** Every locale a page's `approvedTextPackages` names, and every locale
   `docs/i18n/locales.json` marks approved or admitted under ADR-010. A candidate nothing approves (`ar-SA`, ADR-088) is not
   an axis; the day one is approved or a gallery page approves it, its cells are `missing` until rendered. The right-to-left
   direction is verified as a layout preview over the approved left-to-right locales (ADR-056): it proves arrangement, not a
   translation, and the matrix does not say otherwise.
5. **The catalogue is deterministic review material and is not published by this change.** `tools/gallery/catalogue.py`
   renders every gallery page with `mdux-verify-ui` (the verifier's own frame readback, so a reviewer sees what was
   checked) in the governed palette in both directions and in each approved theme left-to-right (`--rtl-in-every-theme` adds
   the rest: the matrix verifies them, the pages need not repeat them), and writes an indexed static directory: `index.html`,
   one page per component with its state-by-appearance coverage from the matrix, one page per screen and appearance with
   the frames of every locale, and `provenance.json` with the commit, the digest of every committed bundle file and of the
   matrix. The verifier writes frames with stored deflate blocks (4 MB each; the full set was 4.5 GB), so the generator
   re-encodes them at the best level with the standard library, which is what makes the set small enough to carry: the whole catalogue (25 pages, five appearances each, four locales) is about 16 MB and took about 7.5 minutes to render under lavapipe on the development machine, a cost the Linux GCC leg now pays.
   No timestamp, no absolute path, sorted names; frames are readbacks of a Vulkan device and may differ in a last bit
   from another's, which is why the byte-compared evidence is `generated/` and the catalogue is not. **It is never an input to
   verification**: nothing reads it. A frame per *state* is not rendered; state evidence is the matrix. CI's existing
   `component-gallery` artifact step now also carries the catalogue.
   **Decision for the maintainer - where it is published.** Proposed: a release asset (a `.tar.gz` of the directory) attached
   by a release job that already holds the tag, so the pages for a release are the ones rendered from that tag's commit and
   digests, and nothing is served from the repository. Alternatives: GitHub Pages from a workflow (a public site for
   a device library's review material needs a decision on audience and retention); leaving it as an expiring CI artifact (what
   exists; nothing durable). Nothing has been published, uploaded or released by this change.
6. **The inventory follows the matrix, mechanically.** AC-11 is recorded `met` for a component only if it cites the matrix
   and the matrix has no `missing` cell for it; `check_component_inventory.py` refuses either omission. Whether a criterion is
   met remains a reviewed claim: the other clauses of AC-11 (documented, in the grammar, serialised, offered by the editor,
   a preview fixture) are gated by their own checks and were already recorded as satisfied. AC-08 is moved to `met` only where
   a committed golden now names the component and the entry's own recorded shortfall was that golden and nothing else.
7. **Limitations, recorded rather than worked around.**
   - `Row`'s background is a synthetic panel the golden stage skips and the pinned `Row` has no `requirement:`: AC-08 stays
     `unmet`, needing a contract change nobody has proposed.
   - A golden on `Column`, `Grid` or `Overlay` backgrounds compiles but `mdux-verify-ui` refuses it (`VUI007`: the golden's
     colour token is not the one the named node carries). Closing it is verifier work, not authoring.
   - `Label`, `Clock`, `Keyboard`, `NumericKeypad` and `VulkanViewport` take no `requirement:` in the shared component model, so
     they cannot be `@safety_critical` and cannot carry a golden (`MEDUI-E070`); a contract change is owed.
   - A golden on `Tabs`, `Card`, `Pager`, `Menu` (in a `Drawer`), `Wizard` and `Checklist` is refused by the compiler
     (`MEDUI-E072`, `MDUX-X039`, `MDUX-X020`): the gallery's own caption labels sit over or inside them, and a safety-critical
     node may not be hidden. `Toast` may carry no safety information (`MDUX-X044`), so it cannot carry one either. These
     stay `partial`. `Calendar` is annotatable only below the critical touch pitch (`MDUX-X015`).
   - The gallery pins no value pixels of `NumericDisplay`, `Clock` and `SignalTrace`: shared with H2, still open.
   - State goldens are taken in the left-to-right arrangement; a right-to-left state cell rests on the right-to-left run
     holding the same obligations, not on a right-to-left golden of the mark.
   - Components shown only inside a hidden page (`Tabs`, `Pager`, `Wizard`, `Drawer`) have default-state cells from the page run;
     whether each *page* of a switcher is rendered is not part of the matrix.

## Alternatives Considered
- **Commit every outcome per theme and direction in `verification.json`.** Rejected for size (the bundle is 19 MB and would
  grow eightfold) and because it changes the schema every consumer reads. The digest form keeps `verification.json` as it was.
- **Derive the theme and direction axes from the CTest results.** Rejected: not committed, not reviewable, and Lint has no GPU.
- **A matrix without a gate** (a report). Rejected: the hazard is precisely a review that looks complete.
- **Treat a component shown on a page as covering all its states.** Rejected: it is today's check, and the issue exists because
  it is not enough.
- **Publish from this change.** Out of scope and not mine to decide; see decision 5.

## Admission (ADR-026)
Not a component. Host tooling (`mdux-verify-bake`, three generators and checkers), one new bundle file, `appearances.json`, and
gallery annotations that pin `Bounds` goldens of twelve more controls.

## Consequences
- Every screen bundle gains `appearances.json`; every `report.json` names it. The bake renders eight appearances per screen.
- The Lint job gains `generate_gallery_matrix.py --check`, which fails on a missing cell as well as a stale file.
- A new locale or theme is a Lint failure on its first day until the gallery renders it, which is the point.
- **Residual hazard.** A digest equal to the committed one proves the same obligations held; it does not show a theme-specific
  value, and the obligations themselves are what ADR-014 defines.
- **Residual hazard.** The catalogue's frames come from whichever Vulkan device rendered them.

## References
[ADR-014](ADR-014-rendered-truth-verification.md), [ADR-026](ADR-026-component-admission-criteria.md),
[ADR-030](ADR-030-theme-tokens-and-baked-themes.md), [ADR-031](ADR-031-interaction-and-data-quality-states.md),
[ADR-033](ADR-033-declared-text-contrast-minima.md), [ADR-034](ADR-034-colour-is-never-the-only-carrier-of-a-state.md),
[ADR-047](ADR-047-paged-tables-and-lists-with-per-cell-data-quality.md), [ADR-056](ADR-056-right-to-left-layout-variant.md),
[ADR-066](ADR-066-locale-registry-and-admission.md), [ADR-091](ADR-091-runtime-locale-selection-over-the-approved-set.md).

## Approval
Proposed; awaiting maintainer review.
