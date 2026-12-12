# ADR-091: Runtime locale selection over the screen's approved set

## Status
Proposed

## Context
Epic #388 child F12 (#557). A screen approves a closed set of text packages, one per locale (ADR-018 clause 6), and a
`TextBinding` proves one of them. Until now "the locale in force" was whatever a host happened to hand to each call: the
text binding to `render()`, a locale string to the date binding, to `QuantityContext` and `LimitContext`, to
`LockContext`, a keyboard locale to `KeyboardView`, and a number format to the `PanelHost`. Nothing tied them together,
so a host that changed one and not another drew French words with English separators, and a gesture begun in one
language could finish in another. For a medical device the hazards are an operator reading a screen in a language they
did not select, a value interpreted in another locale's number format, and a language that is silently another one.

Questions needing a decision: what "selecting a locale" is, what it may name, what happens to whatever is under way, and
what the verifier owes.

## Medical Device Considerations
- IEC 62366: which locales a product offers, in what order, and whether switching them in the middle of a task is
  acceptable are usability decisions that need review. **None has been made.** No locale is approved (ADR-066); the four
  committed ones are admitted on ADR-010's terms.
- IEC 62304 and ISO 14971: this is a design input, not a validated implementation. No conformity to any standard is
  claimed.
- Risk management: records in `software_development_file/records/runtime-locale-selection.json`.

| Failure mode | Control |
|---|---|
| A selection names a locale the screen does not approve, or none | `LocaleBinding::select()` returns `UnknownLocale` for an index past the set; nothing is clamped, wrapped or defaulted, and the binding is unchanged. |
| A set proved for one screen is offered to another approving the same packages | The binding copies the screen's id (at most 64 characters) at `create()`; `approvedBy()`, and so `select()`, `render()` and `PanelHost`, refuse another id, and the set's digest, hence a gesture's key, names the screen. |
| A package is substituted, or belongs to another screen | `create()` proves each member with `TextBinding::create()` against the screen's approvals; `select()` and `render()` refuse a screen whose approvals are not the set that was proved (`PackageNotApproved`). |
| The set is partial, reordered, empty or too large | `LocaleSetMismatch` for a different size or order, `LocalePackageMissing` for a null package, `TooManyLocales` above `maxApprovedLocales` (8). |
| One locale needs another font | Every member must share one font and role-font set (`LocaleFontMismatch`), so a switch moves an index and the renderer's atlas is never replaced. |
| A right-to-left locale on the left-to-right arrangement | Refused at `create()`, `select()` and `render()` (`LayoutDirectionMismatch`, ADR-056). |
| A gesture continues in another locale | The host states the selection through `LockBinding::speaking()`; every gate remembers the key it began under and ends on a different one (below). |
| A frame is drawn in a locale other than the one the host states | `render()` refuses it (`LocaleMismatch`) when the host has stated a key that is not the binding's. |
| Number format, date order, keyboard layout and words come from different locales | They are read from the one selection: the text package's number format, `DateTimeBinding::create(screen, slots, languages)`, `LocaleBinding::keyboards()`. |
| The verifier checks one locale and the product shows another | `mdux-verify-ui` renders every approved locale from a set of all of them; `mdux-verify-scenario` replays a switching scenario once and owes each step only what the locale in force at it holds. |

## Decision
1. **`LocaleBinding` (in `mdux.medui.screen`) is the one selection.** It holds every approved locale's `TextBinding`,
   proved once against the screen at `create()` (or `from()`, for a host that holds bindings already), and one index.
   `render()` takes it in place of a `TextBinding`; a default-constructed one is unbound and defers every text node as an
   unbound `TextBinding` did. `select(screen, index)` copies the value and moves the index: it allocates nothing and
   hashes nothing, so a switch is cheap and the frame path stays allocation-free (`noheap` test).
2. **No fallback, anywhere.** An index outside the set is `UnknownLocale`; a locale a screen does not approve is not
   "the nearest one"; a text key absent from the selected package is refused as before. The first member is selected at
   `create()` only because the caller names it.
3. **One font.** A set whose members use different fonts is refused. This costs a product the ability to use one atlas
   per script, which no committed screen does today (the four share `dejavu-*`). Lifting it means the renderer swapping
   an atlas at a switch and the verifier knowing so; a later decision.
4. **Arrangement.** ADR-056 decision 4 stands: a right-to-left locale is refused on the left-to-right arrangement, and a
   left-to-right locale on the mirrored one is *allowed*, because the gallery's `--rtl` preview and every
   `verify.screen.<id>.rtl` render depend on it. **The issue says "and vice versa" should be refused; this ADR does not
   do that, and a maintainer must accept this or change it** (the change is one line in `LocaleBinding::admits()` and
   the committed rtl renders would then need a right-to-left locale to show).
5. **What a switch ends.** At a switch every gesture ends and everything opened closes, and none is reinterpreted in the
   new locale: a press or hold (`PressLatch`, `HeldRepeat`), a screen unlock (`LockGate`), a confirmation (`ConfirmGate`),
   a quantity or a limit being typed (`QuantityEntry`, `LimitEntry`), the keyboard's focus and a staged value
   (`KeyboardOperator`), a shifted on-screen keyboard, an open list and an open drawer. The gates and the operator are
   governed: they compare a `LocaleKey` (the set's digest and the selected index) with the one they began under, carried
   in `Lockout` (and `LockBinding`) which every call already takes (ADR-083). `PressLatch` and `FieldEditor` are
   conformance-pinned primitives and are not changed; the host (`PanelHost`, `GalleryApp`) cancels them in
   `selectLocale()`. `Navigator` takes no `LockBinding`, so the host also closes layers it opened.
6. **A field being edited.** The edit ends and the keyboard focus clears; the text typed so far is the host's value and
   is kept, and a scalar the new locale's font lacks is refused by `TextInputBinding` when it is drawn, never replaced.
   Typing resumes after the field is given the focus again. The committed `entry-panel-locale` scenario pins this.
   A maintainer may prefer to discard the text instead; the host decides, and nothing in the library does it.
7. **An unstated key is not refused.** A host that never calls `LockBinding::speaking()` draws and works as before;
   only a stated key that disagrees is refused. This is compatibility, not safety: a host that wants the gates to
   cancel at a switch must state it, and `PanelHost` does. **A maintainer may want this to be mandatory** (the same shape
   as ADR-083's `LockBinding`, which has no default), at the cost of every existing call site.
8. **A scenario selects a locale with `locale <tag>`**, first in its batch (so the switch precedes the batch's events, and a named key or date part in the batch is located in the new locale's layout and field order, `keyboard-panel-locale` and `schedule-panel-locale`),
   and checks it with `expect locale <tag>`. The tag must be one the screen approves (`SCN005`), and a step after an
   event of its batch is `SCN008`. The replay asks the host to select it; a host that cannot fails the run
   (`ReplayFault::LocaleRefused`). A scenario with a locale step is replayed **once**, from the first approved locale,
   by `mdux-verify-scenario`, which owes each step and capture only what the locale in force there holds; any other
   scenario is replayed once per approved locale as before.
9. **Limitations, stated.** `QuantityContext` and `LimitContext` still carry a `locale` string and a number format that
   the host supplies; the key makes a switch cancel them, but a host can still pass strings inconsistent with the key.
   `DateTimeBinding::create(screen, slots, "tag")` is kept for fixtures and render still compares the tag. The monitor
   replay (`replayMonitorScenario()`) selects the member too, ends the latch, the keyboard focus and the patient field's
   editing at a switch, and refuses a locale step only when it is handed no set.
   **A product script takes no `locale` step** (SCN005, as it takes no screen-only expectation): a product has one locale
   in force across its screens, layers and frame, and neither the product replay nor the verifier, which does not replay
   products, can select one. Supporting it would need every package of the product to approve the same ordered set and a
   product host holding that set; a maintainer may ask for it.

## Admission (ADR-026)
Not a component. Runtime type and refusals in `mdux.medui.screen`, six new `ScreenError` values, the scenario step, the
verifier change, tests (`LocaleSelectionTests`, the gate cases beside each gate, a no-allocation case, the scenario
parser case), two committed scenarios (`locale-panel-switch`, `entry-panel-locale`).

## Consequences
- **Residual hazard.** The host's statement is the host's: a host that selects the wrong index shows the wrong, but
  internally consistent, language.
- **Residual hazard.** Which locale a screen shows at start-up, and how the choice is persisted or made by an operator,
  are outside this library.
- **Residual hazard.** Nothing proves two locales' packages say the same thing; translation review is ADR-067's.
- `render()`'s third parameter changed type, so every caller of it changed; `HeldRepeat::press()` takes a `Lockout`.
- The scenario grammar gains `locale` and `expect locale` and needs a shared-contract change when pinned.

## Alternatives considered
- **A locale string in each call, as before.** Rejected: that is the problem.
- **A `TextBinding` that is swapped by the host.** Rejected: it proves one package, not that the others are the
  screen's set, and gives a gate nothing to compare.
- **Falling back to the first locale on a bad index.** Rejected: showing another language than the one asked for is the
  hazard.
- **Per-locale atlases swapped at a switch.** Deferred (decision 3).

## References
- Issue #557; ADR-010, ADR-018, ADR-020, ADR-030 (the model for a closed set selected by index), ADR-051, ADR-054,
  ADR-055, ADR-056, ADR-066, ADR-083, ADR-085
