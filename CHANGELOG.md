# Changelog

Written for a reader deciding whether a version does what they need, and for an auditor asking what
changed between two artefacts they hold. Entries name the issue that owns the work, because the
issue carries the reasoning and this file carries the outcome.

## How to read the earlier entries

This file starts at 0.6.0. **The entries for 0.2.0 through 0.5.0 summarise
[`docs/roadmap.md`](docs/roadmap.md)'s own wave-by-wave record rather than deriving from git
history**, and one boundary is the reason.

`git log v0.2.0..v0.3.0` does not describe what a reader would expect: `v0.2.0` is not an ancestor
of `v0.3.0`, and the two tags differ symmetrically by 462 commits against 475. That discontinuity has
a known cause rather than being a mystery — #23 purged reproduced normative text from git history,
not only from the working tree, so everything before that rewrite sits on a line the current one does
not contain.

Every later boundary is ordinary. `v0.3.0..v0.4.0` and `v0.4.0..v0.5.0` are both linear ranges
(`0 93` and `0 72`), so a reader wanting commit-level detail for 0.4.0 or 0.5.0 can walk them and get
exactly what they expect. These entries stay at wave granularity for consistency with 0.6.0's, not
because the history is unavailable.

---

## Unreleased

### The manifest declares its local extensions under the contract's key (#648)

- `medui-conformance.toml` lists the 152 entries under `local_extensions` (MEDUI-DEC-010), each with its MedUI issue, in
  place of `# local-extension:` comments. Without the key the manifest declared that there were none. `profiles` takes
  the contract's `{ id, version }` form as well.
- **A new local extension needs a MedUI issue before it can merge**: the key requires one.
- `conformance_spec` holds MduX's own list to the contract's rules, and `mdux.tools.toml` reads inline tables inside an
  array. Recipes do not change, and a baker still refuses a table where it expects a string or an integer.

### The dictionary-extension drafts name their MedUI proposals (#648)

- All 152 local extensions are recorded as proposed in MedUI, one issue per draft (MedUI#62 to #105), in
  `docs/parity/requirements.md` and `docs/medui/component-inventory.json`. None is accepted and each stays a local
  extension. `check_component_inventory.py` refuses a malformed state, two states for one draft, and an inventory that
  names another issue.
- ADR-040 records that three of the four typography roles are not the contract's (MEDUI-DEC-013, MedUI#96).

### Spacing and stroke steps have the contract's names (#648)

- **`Theme.Stroke.Thin` is now 1 px; write `Theme.Stroke.Medium` for the 2 px it was.** `Theme.Stroke.Hairline` is gone,
  and a screen that names it is refused. `Theme.Stroke.None` draws no border. These are MEDUI-DEC-013's names.
- `Theme.Spacing.XSmall` (2 px) and `Theme.Spacing.XLarge` (32 px) complete the contract's spacing steps.
- `gallery-content` and `grouping-panel` name the new step. Nothing is drawn differently.
- ADR-030 decision 8 records that stroke widths stay the same in every theme, and what that leaves unmet.

### Thumbs and stepper buttons take their corners from the theme table (#649)

- `Slider`, `RangeSlider` and `LimitEditor` thumbs and `Stepper` buttons are drawn with `Theme.Radius.Medium` as the
  table gives it, 6 px. They wrote 4 px by hand under that name. **Their corners change on screen**; pointer targets and
  draw cost do not.
- Every other length `mdux.medui.screen` draws under a token's name is read from the same tables, with no change in value.

### A nightly job that never had a runner is run again (#652)

- `report-ci-failure` runs such a job again, twice at most, instead of opening an issue as if the commit had failed.
  A report now lists the jobs that did not pass and says which of them were never given a runner.

### A screen that requires a snapshot compiles under the sanitizers again (#653)

- `ScreenPackage::validate()` reads each node's payload from an automatic copy when it checks `requiredSlots`. GCC under
  `-fsanitize=null` does not evaluate `std::get_if` over a generated screen's own node at compile time, so
  `endoscope-monitor` and `quantity-panel` failed their `static_assert` in the nightly ASan and UBSan build. What is
  accepted and refused does not change.

### A scenario can replay on a screen that requires a snapshot (#643)

- The replay of a panel scenario binds one snapshot per `advance`, numbered from 1, and every recording of that advance
  states it. A frame that lacks a required value, or is offered a binding of another frame, is refused by the same join
  as a host's, and `mdux-verify-scenario` stops with `VSC008`, whose message now gives the reason.
- `quantity-panel` declares `[snapshot] required = true` and lists two `Quantity` slots; it and its two scenarios were
  re-baked. No other committed artifact changes.
- `examples/support/SettledFrames.hpp` holds the settle, record and capture order that `InfusionApp` and the replay share.

### The endoscope monitor draws each frame from one snapshot (#643)

- `endoscope-monitor` declares `[snapshot] required = true` and lists five slots; it and its three scenarios were
  re-baked. **A host that draws this screen must now join a snapshot over all five values**, or `render()` refuses the
  frame with `SnapshotRequired`.
- `MedicalScreenMonitorExample` and `replayMonitorScenario()` settle one snapshot a frame, and one an `advance`.
- `ecg-panel` is a new committed screen, a `StatusIndicator` over a `SignalTrace`. `EcgClassifierExample` draws it instead
  of the monitor with three of its values left empty. Its class names are measured in every approved locale, but it has
  no fixed text, so its rendered verification covers no locale: `docs/i18n/locales.json` lists it under L5, as it does
  `infusion-device`.

### Every interaction and keyboard vector passes at MedUI `68e23a6` (#437)

- `medui-conformance.toml` pins MedUI `68e23a6ec0dfe346e706f0bb5c1659da99d4b495`, which carries MEDUI-DEC-019:
  interaction vectors start from a state an implementation can be in.
- `FieldEditor::enterAt(caret)` starts editing at a caret the host remembered and refuses one outside the text
  (`CaretOutOfRange`), changing nothing. `focus()` with `FocusKind::Enter` still puts the caret after the last scalar.
- The conformance harness reads `texts`, gives a remembered caret back through `enterAt()`, and reports a caret or
  selection `FieldEditor` refuses as `valid:false`.
- `MEDUI-PROFILE-INTERACTION` has 71 vectors and `MEDUI-PROFILE-KEYBOARD` 32; all pass and `knownGaps` is empty.
- `medui-conformance.toml` claims both profiles, at that commit. They are `candidate` profiles in MedUI's registry.
  `conformance_spec` fails if a vector of either becomes a known gap while the claim stands.

### A screen can declare the values every frame must bind (#437)

- A screen recipe may state `[snapshot] required = true` (ADR-094 decision 4). `mdux-meduic` then writes
  `requiredSlots` into `package.json`, one entry per node that reads a bound value, in node order, and
  `mdux-screenemit` emits the same list. `ScreenPackage::validate()` refuses a list that is not exactly that set.
- `infusion-device` declares it, so its package now lists five `Status` slots and the product and navigation-scenario
  reports that name its digest were re-baked. Every other committed package and emitted screen keeps its bytes.
- `mdux.medui.snapshot` adds `SnapshotId`, `SnapshotStamp` and `FrameBoundary`, and `mdux.medui.screen` adds
  `FrameSnapshot`. A host stamps each typed binding with `stampedWith()`; `FrameSnapshot::join()` refuses an absent
  snapshot, a binding of another id or frame, a frame number out of order and a required value that is not bound.
- On a screen that declares the table, `render()` takes the joined snapshot as its last argument and draws nothing
  without it (`SnapshotRequired`) or when the bindings changed since the join (`SnapshotChanged`). Every other screen
  and every existing call draws as before.
- The infusion controller's host binds a snapshot: `InfusionApp::settle()` names what the host holds as the snapshot
  of the next frame, every binding of the frame, the page and their `PanelHost` values is stamped with it,
  `PanelHost::record()` joins them (`PanelExtras::snapshot`), and `captured()` makes the frame the last one.
  `InfusionControllerExample --check` records the device page with no snapshot and with a spent one, and both are
  refused.
- `mdux-preview` renders a screen that declares the table from its fixture as one snapshot, and refuses a fixture
  that leaves a required value out.
- `clockScalars()` in `mdux.medui.reading` gives the scalars `recordClock()` draws, through the same walk.
- The three `snapshot-*` vectors of `MEDUI-PROFILE-INTERACTION` now pass and leave `knownGaps`, which holds 4.
  Neither INTERACTION nor KEYBOARD is claimed.

### Compiler cache: three settings that kept CI from using it (#632)

- `MDUX_BUILD_DIAGNOSTIC_SHA` is given to `tools/verify/MeduiEvidence.cpp` alone. On `MduX::BuildInfo` it changed the
  command line of 279 of 698 units at every commit, so each of them was recompiled whatever the commit contained.
- The macOS ASan/UBSan job keeps 2 GiB of cache instead of 1. Its build stores 1135 MiB, and evicting the least recently
  used entries below that left nothing to hit.
- The Linux ASan/UBSan job uses the compiler cache. This shortens its compilation only, not the sanitized baking and
  verification that take most of its build step.

### Vulkan SDK 1.4.370.0 on Windows (#625)

- The Windows leg moves from the 1.4.363.0 headers and loader to 1.4.370.0. The floor MduX requires is unchanged.
- macOS stays on the LunarG SDK 1.4.363.1: the default install of 1.4.370.0 holds the KosmicKrisp driver and no
  MoltenVK, which ADR-013 qualifies.
- The Windows job provides `unzip` when the runner image has none. The SDK install action needs it whenever its cache
  is empty, which the unchanged version had hidden.

### cpp-httplib 0.71.0 in `mdux-preview` (#625)

- The optional preview service moves from cpp-httplib 0.67.0 to 0.71.0. Its API and its request deadline are
  unchanged. Upstream's experimental keep-alive parking stays off.

### Documentation theme and CodeQL (#625)

- The `doxygen-docs` target now applies the doxygen-awesome theme. The theme name was passed as a generator expression,
  which never matched, so the documentation was built unthemed. The theme moves from 1.6.1 to 2.5.0 and its archive is
  pinned by SHA-256.
- `github/codeql-action` moves from 4.39.5 to 4.39.7.

### Compiler cache: cppmcache 0.7.0 (#625)

- CI moves from cppmcache 0.5.1 to 0.7.0: the setup action's commit, the version and the three digests. The archives'
  build provenance attestations were verified.
- Since 0.6.0 a blob of the local cache whose size is wrong is removed instead of served. Its digest is checked only
  with `CPPMCACHE_VERIFY`, which CI does not set, so damage that keeps the size is not detected.
- A cache directory that cannot be used no longer fails a build: the compiler runs without the cache.

### An illustrative infusion controller as the second reference product (#562)

- `infusion-controller` is a fictional product of nine `.medui` screens (a frame, seven pages and a drug dialog), a navigation graph,
  one face, a unit table and four **unreviewed** Tier 1 text packages. Every screen has the full evidence bundle; eight scenarios
  replay entry, confirmation, alarm requests, limits, selection, lock, keyboard and navigation; one no-allocation case draws all nine
  screens in every locale and theme. It is illustrative only and makes no clinical, validation or certification claim.
- `InfusionControllerExample` runs the product with a host that draws nothing: `--check` (no device), `--render=<dir>` (headless),
  and a test that refuses a draw primitive in the host's source.
- `docs/medui/infusion-controller-sufficiency.md` records the components used, those absent and the workarounds, with an issue-worthy
  list (none filed). ADR-093 records the decisions.
- Not done: one approved locale per script tier. Only Tier 1 exists, and no locale is approved; `ar-SA` is a candidate, and CJK,
  Devanagari and Thai are refused (ADR-088 to ADR-090). Keyboard reach of on-screen keys and across the frame is not delivered, and the
  host has no interactive window.

### Tooling parity: tests and the unclaimed profiles (#561)

- Two committed scenarios, `choice-panel-interaction` and `range-panel-interaction`, replay the five choice controls and the
  three range controls. A script may now press either track of a `RangeSlider` with `low` and `high`; the control still cannot be
  bound, since one scenario value cannot name two limits.
- Three pixel tests compare the digits of a bound `NumericDisplay`, the time of a bound `Clock` and the waveform of a bound
  `SignalTrace` with what the committed font and the samples put there. Three `noheap` cases draw the committed gallery-layout
  (the four container backgrounds), the container-layout screen with its five bound images, and a wrapping viewport grid.
- `check_component_inventory.py` refuses a met AC-03 that does not cite `mdux.medui.cost` and `tests/verify_ui/CostTests.cpp`.
- The inventory's AC-10 notes are refreshed: `Column`, `Grid` and `Overlay` are pinned since v0.4.0 and render on committed screens, and
  a local extension's remaining AC-10 shortfall (a vector in a pinned release) is owned by A2 rather than H2.
- Not done: the pinned `BINDING`, `PRESENTATION` and `PIXELS` profiles are not claimed. `docs/parity/behavior-matrix.md` records, per
  vector family, what in MduX stops each (no snapshot envelope or presentation declaration, a trace that clamps where B03 refuses, a clock
  that checks only the fields it draws). No component is `admitted`; no claim of conformance is made.

### The component gallery as the review catalogue (#560, ADR-092)

- New `docs/medui/gallery-matrix.json` and `.md`, generated by `tools/docs-lint/generate_gallery_matrix.py` from the committed
  gallery bundles: component x state x theme x approved locale x layout direction, each cell `verified`, `not-applicable` with
  its reason or `missing`. The Lint job fails on a stale matrix and on any missing cell.
- Every screen bundle gains `appearances.json`: `mdux-verify-bake` now runs the screen in every approved theme and in both
  layout directions and records, per locale, what held, a digest of the outcomes and the run's verdict. A re-bake renders eight
  times as many scopes.
- `check_component_inventory.py` refuses AC-11 `met` unless it cites the matrix and the matrix has no missing cell for the
  component; AC-11 is `met` for every component the matrix covers, and AC-08 for those a committed golden now names.
- Twelve gallery controls gain a `Bounds` golden. The verifier refuses a golden on a container background and on `Message`
  (`VUI007`), and `Label`, `Clock`, `Keyboard`, `NumericKeypad` and `VulkanViewport` cannot carry one (`MEDUI-E070`); recorded
  in the inventory and the ADR, not worked around.
- New `tools/gallery/catalogue.py`: the deterministic review catalogue (pages, frames, `provenance.json`), carried by CI's
  existing gallery artifact. Nothing is published; the mechanism is a maintainer decision in ADR-092.

### Runtime locale selection over the screen's approved set (#557, ADR-091)

- `LocaleBinding` joins every locale a screen approves, proved once, and `render()` takes it in place of a
  `TextBinding`. `select()` moves an index without allocating or hashing; an index past the set, a substituted or
  foreign package, a partial or reordered set, members over different fonts and a right-to-left locale on the
  left-to-right arrangement are each refused, and nothing falls back to another locale.
- A switch ends every gesture and closes what was open: `ConfirmGate`, `QuantityEntry`, `LimitEntry`, `HeldRepeat`,
  `KeyboardOperator` and `LockGate` compare a `LocaleKey` carried in `LockBinding::speaking()`; `HeldRepeat::press()` now
  takes a `Lockout`. `PanelHost` cancels the primitives that are conformance-pinned.
- Scenarios gain `locale <tag>` and `expect locale <tag>`; `mdux-verify-scenario` replays a switching scenario once and
  scopes each step to the locale in force. Two committed scenarios: `locale-panel-switch` (en-US, fr-FR, vi-VN, ru-RU)
  and `entry-panel-locale` (a switch with a field being edited).
- The monitor example takes `--locale=ru-RU|vi-VN`; the gallery, preview and verifier join every approved locale.
- Open for the maintainer: a left-to-right locale on the mirrored arrangement is still admitted (ADR-056 decision 4),
  a host that states no key is not refused, and `QuantityContext`/`LimitContext` still carry host-supplied locale strings.

### Devanagari shaping, Thai mark stacking and baked Thai break opportunities (#556, ADR-090)

- New `mdux.tools.indic` (syllable clustering, reordering and the D2 feature sequence for Devanagari, mark stacking for Thai) over a
  table generated from the pinned `IndicSyllabicCategory.txt` and `IndicPositionalCategory.txt`; `mdux.tools.gsub` and
  `mdux.tools.gpos` gain the `dev2` and `thai` scripts; normalisation covers both blocks. Tested on synthetic fonts only.
- New `mdux.tools.thaibreak` and a recipe `[breaks]` table: Thai breaks only at committed, reviewed offsets and is refused
  without them (`TXT067`, `TXT068`, `TXT062`, `TXT064`, `TXT065`). Every existing package is unchanged.
- **Not Tier 4.** No font, locale, cap-height figure or approval was added; `TXT026` and `MDUX-X016` still refuse.

### Line breaking by UAX #14 for East Asian text (#555, ADR-089)

- New `mdux.tools.linebreak` (host tool): the Unicode 16.0.0 line breaking algorithm over a table generated by
  `tools/text/generate_linebreak.py` from the pinned `LineBreak.txt`, `EastAsianWidth.txt`, `emoji-data.txt` and
  `UnicodeData.txt`, tested against every case of `LineBreakTest.txt` (committed under `tests/text/unicode-16.0.0/`) and for
  canonical equivalence over every canonical decomposition. The Lint job checks the table is what the generator writes.
- `mdux-textbake` breaks a wrapped string holding an East Asian character by it (strict: small kana and the prolonged sound
  mark never start a line), keeps a value with its unit, and refuses a hard break, a full-width number and truncation
  (`TXT029`). Every other string keeps the space-and-hyphen rule: no committed package changed. `BreakStop` gains `Refused`.
- **Not Tier 3.** No CJK font, locale, Han cap-height figure or approval was added; `TXT026` still refuses Han, Kana and Hangul.

### Arabic joining, Hebrew points and a candidate right-to-left locale (#554, ADR-088)

- `mdux-textbake` joins Arabic letters from the pinned Unicode 16.0.0 `ArabicShaping.txt` (`mdux.tools.joining`), shapes a
  right-to-left string in logical order (`isol`, `init`, `medi`, `fina`, `rlig`, `calt`, `rclt`, `liga` for Arabic, `curs`,
  `mark`, `mkmk`) and then orders it; vowel signs and Hebrew points are placed by the font. A string it cannot draw is
  refused: `TXT026` (joiner, non-joiner, tatweel, Arabic-Indic digits, a script in the wrong direction), `TXT031` (a mark
  with no letter or no anchor), new `TXT061` (a cursive attachment it cannot honour). Arabic and Hebrew are not kerned and
  `rtlm` is not applied.
- New `dejavu-rtl` font package and `rtl-fixture-ar-sa` text package, `tests/vectors/locales/ar-SA.json`, and pixel goldens
  under `tests/text/goldens/`. `ar-SA` is admitted as a **candidate** (`ADR-088` in `docs/i18n/locales.toml`); the registry
  reports it as not approved and lists what is missing. No committed left-to-right package changed.

### CFF and CFF2 outlines in the font baker (#553, ADR-087)

- `mdux-textbake` reads `CFF ` and `CFF2` outlines (Type 2 charstrings, subroutines, hints, flex, CID-keyed fonts, CFF2
  `blend` at the default instance) through the new `mdux.tools.cff`, flattening cubics in integers. `CffOutlinesRejected`
  is retired; a CFF2 instance other than the default is refused, as is an `OTTO`/`glyf` conflict (`OutlineTablesConflict`).
- CFF2: `maxstack` in the Top DICT is honoured (at most 513), `vsindex` takes only the top operand, and `blend` adds the
  deltas of regions weighing 1 at the default instance (peak 0 on every axis) instead of dropping them all; a region
  weighed by a fraction there is refused.
- Refusals map to `TXT058` (malformed table), `TXT059` (form not read) and `TXT060` (bound exceeded). No committed
  package changed and no real CFF face is committed.

### Pair kerning, mark filtering sets, mark-to-ligature and cursive attachment (#552, ADR-086)

- `mdux-textbake` bakes kerning pairs into every font package from the font's `GPOS` `kern` feature or its legacy `kern`
  table, states the source in the report (`options.kerning`), and refuses a font whose two tables disagree on a pair the
  package holds (`TXT056`), a kern record that is not one first-glyph advance or a lookup type it does not read
  (`TXT055`), and a mark between a kerned pair whose lookups only partly skip marks (`TXT057`). The font recipe's
  `[kerning] source = "gpos" | "kern" | "none"` records an author's decision.
- Mark lookups honour `IgnoreBaseGlyphs`, `IgnoreLigatures`, `IgnoreMarks`, mark attachment classes and `GDEF` mark
  filtering sets; `MarkToLigature` is read; `mdux.tools.gpos` gains `Cursive` for `curs` (a tool API, not yet wired into
  a script).
- Every committed font package now carries its pairs, so the committed text, screen and scenario artifacts were
  re-baked and `tests/vectors/locales/*.json` updated for the four corpus cases a pair moved.

### Role-gated controls (#550, ADR-085)

- `@roles(NAME, ...)` gates a leaf control to roles of a closed set a screen recipe declares (`[roles]`); the compiler
  emits one package per role, and a gated node is absent from the others, its slot left empty. A product states
  `[product] role`.
- The host states the role with `LockBinding::operatingAs()`; a role variant takes no input and draws nothing while
  none, or another, is stated. `roleVariant()` selects a variant without allocating. `ScreenPackage` gains `roles` and
  `role`, `CompiledNode` gains `gate`, `ScreenError` gains `RoleNotStated`, `SchemaError` gains `RoleInconsistent`.
- New diagnostics `MDUX-X071` to `MDUX-X075`; committed screens `role-panel-clinician` and `role-panel-service`.

### RegionSelector, named hit regions over an image (#549, ADR-084)

- `RegionSelector` is a local extension: `image`, `source`, `requirement` and a `RegionList` of
  `region("ID", Xpx, Ypx, Wpx, Hpx, "REQUIREMENT")`. A press yields the region's ID and its own requirement, or
  nothing. Neither the picture nor a region is mirrored under a right-to-left arrangement.
- `resolvePress()` takes the `ImageBinding`, and `KeyboardOperator` is given it with `showImage()`; without the
  approved image no region resolves. `PressAction` gains `region`. The selection is bound through `ChoiceBinding`.
- New diagnostics `MDUX-X067` to `MDUX-X070`; committed image `body-map` and screen `region-panel` with scenarios.
- The gallery's text and font packages are re-baked for the new words, and every artifact over them with them.

### ScreenLock and cleaning mode (#548, ADR-083)

- `ScreenLock` is a local extension with `mode` (`Lock`, `Cleaning`) and `unlock` (`HoldToUnlock`,
  `SlideToUnlock`). While locked nothing resolves, a `CriticalButton` included; alarms stay drawn and uncovered.
- The host holds the state: `LockBinding`, and `mdux.medui.lock`'s `LockGate`, which is given every input event first
  and returns an `UnlockRequest`. A screen with a lock and nothing saying it is open is locked.
- Breaking: `resolvePress()`, `resolveProductPress()`, every `KeyboardOperator` call that takes a screen,
  `HeldRepeat::advance()` and the confirm, quantity and limit contexts require the lock, with no default; a host with
  none passes `LockBinding::unbound(screen)` or `Lockout::NoLock`. The binding or lockout now precedes the optional
  parameters. `render()` takes it as an optional last-but-one argument.
- New diagnostics `MDUX-X063` to `MDUX-X066`; committed screens `lock-panel` and `lock-cleaning-panel` with scenarios.
- The gallery's text and font packages are re-baked for the new words, and every artifact over them with them.

### PatientBanner, whose data a screen shows (#547, ADR-082)

- `PatientBanner` is a local extension over a closed set of fields (`Name`, `DateOfBirth`, `Identifier`; proposed,
  not clinically reviewed). The new screen annotation `@patient_data` requires one (`MDUX-X058`).
- A value that does not fit or cannot be shown as written is refused, never truncated. An unbound, `Stale`,
  `Invalid` or `OutOfRange` identity shows no value, and one the host has not confirmed says so.
- Nothing may share pixels with the banner, on a screen or a product (`MDUX-X059` to `MDUX-X062`).
- `render()` takes a `PatientBinding` and a recipe may declare `[patientBanner]`. New committed `patient-panel`
  screen and `dejavu-patient` font; the banner is also on a gallery page, whose artifacts are re-baked.

### DeviceStatus, the device's own state (#546, ADR-081)

- `DeviceStatus` is a local extension over a closed set of kinds (`Battery`, `Mains`, `Connectivity`,
  `SignalQuality`, `Storage`). One host-bound index selects a state's symbol, word and tint; an index outside the list
  is refused.
- A status that is unbound, `Stale`, `Invalid` or `OutOfRange` shows an empty neutral face, never a state. Two states
  must differ in word and symbol (`MDUX-X057`).
- Twelve original symbols are added to `ui-symbols`; one `DeviceStatus` per kind is on the `gallery-readings` page.
  The symbol, font, gallery text, screen, product and scenario artifacts are re-baked.

### Timer, Countdown and Stopwatch, time-critical displays (#545, ADR-080)

- `Timer`, `Countdown` and `Stopwatch` are local extensions over a closed set of formats, `MinutesSeconds` and
  `HoursMinutesSeconds`. The host binds the duration in milliseconds, what it measures and its run state; the device
  holds no clock. Elapsed time is truncated to the second and remaining time rounded up.
- A countdown is zero exactly when expired. Direction, stopped and expired are marks that differ by shape. A negative
  value, one past its format or one whose meaning is not the component's refuses the frame.
- `render()` takes a `DurationBinding`, and scenarios may `bind` a duration, which then runs from injected time.
  The three are on the `gallery-readings` page; the gallery text packages are re-baked.

### TrendChart, trends over a time axis (#544, ADR-079)

- `TrendChart` is a local extension: 1 to 4 series over 5 minutes to 24 hours ending at an instant the host states,
  with time labels and dates in the locale's formats and up to four event markers per frame, shown by symbol and words.
- A gap stays empty: only measured samples at most `max_interval` apart are joined, and a missing sample is a state of
  its own. A non-finite, unstated or out-of-order sample, and anything outside the span, refuses the frame.
- `render()` takes a `TrendBinding`; `ChartBinding` refuses a `TrendChart`. `MDUX-X056` refuses markers drawn alike and
  `mdux-verify-ui` checks trends (`VUI025`). The gallery font and text packages are re-baked.

### SweepWaveform, swept clinical waveforms (#543, ADR-078)

- `SweepWaveform` is a local extension: 1 to 8 named channels written left to right behind an erase bar, placed in
  time from injected time, with an optional calibrated grid and freeze per channel. `SignalTrace` is unchanged.
- A calibrated grid is drawn from the declared time, amplitude, square size, unit and the recipe's panel pitch, and
  is refused with a figure missing or a node too small (`MDUX-X054`), never rescaled. Names drawn alike are refused
  (`MDUX-X055`).
- A non-finite or out-of-order sample refuses the frame; a clipped one saturates and is marked; a hole stays blank; a
  frozen channel says so in a word and a dashed outline. The waveform is never mirrored, covered or hidden.
- `mdux-verify-ui` checks grid positions, the erase bar at several times, holes and freeze (`VUI024`); a new
  `waveform-panel` screen is committed and `gallery-streaming` shows it. The unit table gains `mV`, so artifacts that
  record its digest were re-baked. No conformity to any monitoring standard is claimed.

### Wizard and Checklist (#535, ADR-073)

- `Wizard` is a local extension: one container a step, with an indicator of every step, current and done, and back and
  forward buttons. The host binds the step and which steps are complete; forward is refused while any step up to the
  current one is not, back is refused only at the first, and no input can name a step.
- `Checklist` is a local extension: 1 to 8 items drawn as `Checkbox` marks, one bound boolean each; an item with no
  value shows no mark. A binding of another length is refused.
- `mdux-verify-ui` checks every step current, with the forward button refused and offered, and each item unchecked and
  checked; the component gallery gains a page, and `flow-panel-procedure` replays a procedure.

### LimitEditor, paired alarm limits (#542, ADR-077)

- `LimitEditor` is a local extension: a low and a high limit shown together over one grid and unit, each edited on its
  own track and applied only after a separate confirmation.
- A pair that is inverted, equal, off the grid or out of range is refused at binding; an edit that would meet or cross
  the other limit is refused, never pushed or clamped. Focus loss, a screen or layer change, a changed limit or 60 s of
  idle time cancel.
- The new `mdux.medui.limits` module's `LimitEntry` yields the only `LimitCommit`; a press carries no value. New
  build-time refusals `MDUX-X052` and `MDUX-X053`.
- Scenarios bind and assert limit pairs; `mdux-verify-ui` renders every edit and refusal; the component gallery gains a
  page, and `limit-panel-pointer` and `limit-panel-keys` replay edits. No conformity to IEC 60601-1-8 is claimed.

### QuantityInput, bounded quantity entry (#541, ADR-076)

- `QuantityInput` is a local extension for typing a dose, rate or volume in fixed point: hard limits, optional soft
  limits, one unit, one `NumericKeypad` and a required read-back before the value reaches the host.
- The new `mdux.medui.quantity` module's `QuantityEntry` yields the only `QuantityCommit`. A value outside the hard
  range, a naked or second separator or more precision than the template is refused, never rounded or clamped; focus
  loss, a screen or layer change, a changed value in force or 60 s of idle time cancel.
- Inconsistent limits, a unit the template does not write, a missing or wrong keypad and identical words are refused
  at build time (`MDUX-X048` to `MDUX-X051`).
- Scenarios assert `expect commit` and `expect entry`; `mdux-verify-ui` renders every entry and read-back state; the
  component gallery gains a page, and `quantity-panel-entry` and `quantity-panel-limits` replay entries.

### ConfirmAction, confirmed actions (#540, ADR-075)

- `ConfirmAction` is a local extension for an action one press must not perform: `TwoStep` (a second press while
  armed, disarmed after a declared `timeout`), `HoldToConfirm` (a declared `hold` of injected time) or
  `SlideToConfirm` (a drag from the thumb to the end of its track).
- A press on it carries no event. The new `mdux.medui.confirm` module's `ConfirmGate` yields the only `ActionTrace`,
  which now records the mode; early release, focus loss, a press elsewhere, a screen or layer change and a transition
  cancel without one.
- A missing or foreign member of a mode, identical armed and unarmed words (`MDUX-X046`), `repeat`, and a slide on a
  screen with a keyboard focus order (`MDUX-X047`) are refused.
- Scenarios assert `expect action <node> <event> <requirement> <mode>`; `mdux-verify-ui` renders every gesture state;
  the component gallery gains a page, and `confirm-panel-gestures` replays each mode.

### Toast, transient notices over a bounded queue (#536, ADR-074)

- `Toast` is a local extension: a closed set of notices, selected by index, posted into a `NoticeQueue` over
  caller-owned storage and each shown for its declared duration of injected time, with an optional fade.
- It carries no safety information: one annotated `@safety_critical` or declaring a `requirement` is refused
  (`MDUX-X044`).
- A full queue drops the newest notice and counts it; an index outside the set is refused.
- It lies only over static, unverified content in an `Overlay` and takes no input (`MDUX-X010`, `MDUX-X045`).
- Scenarios post with `bind` and read `expect value` and the new `expect dropped`; the preview takes a `notices`
  fixture; the component gallery gains a page.

### Drawer on a logical edge (#534, ADR-072)

- `Drawer` is a local extension: content at the `Start` or `End` edge of an `Overlay`, opened and closed by the host,
  mirrored in the right-to-left variant, with an optional fade.
- What it may cover is decided at build time (`MDUX-X010`); a misplaced one, one on a modal layer or over the product's frame included, is refused (`MDUX-X043`).
- While open, a press elsewhere asks to close it and reaches nothing beneath but a `CriticalButton`.
- `mdux-verify-ui` checks the screen closed and open; the component gallery gains a page.

### Menu over the compiled navigation graph (#534, ADR-071)

- `Menu` is a local extension: items and `screen("...")` targets, index for index, paged by whole pages where they do
  not all fit. A target the product does not contain is refused (`MDUX-X042`).
- Every menu item is an edge of the product's graph, and `product.json` lists the screens reachable from each menu.
- A menu's page is bound with `PageBinding`; `menuPage()` refuses a step past either end.
- Scenarios press a menu's items and paging buttons, over a screen or a product. The component gallery gains a page.

### Card, Tabs and Pager (#532, ADR-070)

- Three local extensions. `Card` is a framed container with a ground, an optional title and border. `Tabs` and `Pager`
  show one child at a time; every child is compiled and verified, and the host binds the page shown (`PageBinding`).
- A hidden page takes no press, focus or key. A pager does not wrap, and an index past the children is refused.
- New diagnostics: `MDUX-X039` (a node that may not be hidden), `MDUX-X040` (a second switcher), `MDUX-X041` (a key
  typing into another page).
- `render()`, `resolvePress()`, `resolveProductPress()` and `KeyboardOperator` take a trailing `PageBinding`.
- `screenCost()` charges a paged screen its largest page, not the sum.
- Scenarios `bind` a `Tabs` or `Pager`, and `mdux-preview` fixtures gain a `pages` table.

### Compiler cache: cppmcache 0.5.1 (#585)

- CI moves to cppmcache 0.5.1, whose setup action installs on a Windows runner that has no `unzip`.

### CI in tiers (#584, ADR-069)

A pull request to `develop` now runs Linux GCC and Clang only. Windows and macOS run after the push to `develop`; the
sanitizers run nightly, on release pull requests, on `master` and on demand, and no longer sanitize the theme variants
of each screen, and compile at `-O1`. A failed run on `develop` opens an issue. A local configure outside CI fetches the pinned MedUI corpus
(`MDUX_FETCH_MEDUI_CONFORMANCE`), and `preview.pixel` has 360 s.

### Draw budget checked against the worst case (#561, ADR-068)

`mdux.medui.cost` states what each node and screen can record at most. `mdux-meduic` refuses a recipe budget below it
(`MDUX-X038`, a local extension) instead of the partial count it made before, and an emitted screen asserts the same at
compile time. Compiled screens gain `glyphBound` and are re-baked; `endoscope-monitor`'s budget grew. A hand-written
recipe whose budget held only the usual frame is now refused. The header form of an emitted screen needs
`import mdux.medui.cost;` before it.

### Alarm figures (#537)

- A `Low` priority mark is now drawn in `Theme.Colors.Alert` instead of `Theme.Colors.PrimaryAction`. Periods and
  duty are unchanged and pinned by a test. They sit inside ranges reported by secondary sources, not checked against
  the official text of any standard.

### A reading keeps its compiled shape (#258)

- A `NumericDisplay` node now carries the `pattern` its template was measured with. A bound rendering written in any
  other shape is refused as `ReadingRenderingMismatch`, and a wrong unit as `ReadingUnitMismatch` when it is bound.
  Hosts must pass the compiled rendering exactly; committed screens that hold a `NumericDisplay` are re-baked.

### Tooling parity gate (#561, first part)

`check_tooling_parity.py` (in `Lint`) refuses a dictionary component without an authoring-skill entry, a committed
screen, a stated preview fixture table or, for any code the compiler spells, a grammar entry `--explain` answers; a new
test round-trips every committed screen through the document form and requires each component on one. `mdux-preview`
binds `AlarmBanner` and `AlarmList` (`alarms`), and the Studio maps them and `TextArea`. The inventory's stale entries
are re-reviewed: AC-09's direction behaviour (delivered by #499) and AC-11's gallery note. The round trip found one defect,
fixed here: the document form refused a `typography:` value. The cost model (AC-03) is
not part of this change, and no component is admitted.

### Translation workflow (#558, ADR-067)

`tools/i18n/` exports and imports XLIFF 2.0 without changing a byte it was not asked to, writes approval records, runs
a pseudo-locale gate (`verify.screen.<id>.pseudo`: en-US accented and lengthened by 1.3, baked and verified) and builds
a review catalogue from the verifier's frames. `mdux-medui-check --translations` refuses untranslated strings
(`MDUX-X035`) and missing glossary terms (`MDUX-X036`). An approval record that no longer matches now fails `Lint`.
Two boxes of `gallery-readings` were resized to absorb the expansion. No locale has a record or is approved.

### Locale registry (#559, ADR-066)

`docs/i18n/locales.json` is generated from the tree and records, for `en-US`, `fr-FR`, `vi-VN` and `ru-RU`, the
evidence of ADR-028 D5 and each gap; none is `approved`. The `Lint` job refuses a stale registry and any recipe or
committed package naming a locale it does not admit. Each locale has a fixture corpus under `tests/vectors/locales/`,
pinned by `text_tools_spec`, unreviewed.

### Glyph substitution (#551, ADR-065)

`mdux-textbake` applies `ccmp` and `locl` by the language system of the text's locale, with `GSUB` lookup types 1, 2,
4, 5, 6 and 7; anything else a string would reach is refused (`TXT051`-`TXT054`). A font package may hold glyph-keyed
records (`shapedGlyphs`, schema version 2), baked for the strings of its `[subset]` and new `[shaping]` texts; the
committed packages are unchanged. A dotless `i` under a mark is now drawn where the font provides it. No locale is
newly approved.

### Parameter tile (#538, ADR-064)

`ParameterTile`, a local extension, draws a parameter's label, value with its unit, high and low limits and alarm
state in one fixed arrangement. The host binds them through `ParameterBinding`; a value or limit off its template,
inverted limits or another unit are refused, and an alarm is never drawn without its word. Nothing derives the alarm
from the value. `mdux-verify-ui` checks it as `VUI022`. No conformity to IEC 60601-1-8 is claimed.

### Stated data quality (#539, ADR-063)

A screen whose recipe declares `[dataQuality] stated = true` refuses to render (`UnstatedDataQuality`) when a value it
shows has no `DataQuality` member from the host; other screens are unchanged. `TableCell::quality` is now optional.
`grammar.json` states for every component whether it takes a data quality, and the inventory check requires it.
Table cell marks are verified by luminance. The `quality-panel` screen and its scenario are committed. The MedUI
conformance vectors the draft rule names are not provided.

### Alarm presentation (#537, ADR-062)

`AlarmBanner` shows the highest alarm the host reports and `AlarmList` the active ones, coded by colour, shape and
keyed priority word over a closed `AlarmPriority` set, flashing over injected time. `CriticalButton` gains
`on_press: AcknowledgeAlarm` and `PauseAudio`, closed events the host acts on. Anything drawn over an alarm region is
refused (`MDUX-X034`). The `alarm-panel` screen and its scenario are committed, and the gallery shows both
components. MduX detects, prioritises, sounds and logs nothing, and claims no conformity to IEC 60601-1-8.

Epic #388 (complete component set and international text), child A4. **The epic is still open**;
nothing here claims it.

### Dialogs (#533, ADR-061)

`Dialog` (holds child content, needs a `requirement`) and `MessageBox` (a title and a text) are placed in a modal
layer and take `buttons`: `Ok`, `OkCancel`, `YesNo` or `ConfirmCancel`. A press yields the member's name to `source`
and closes the layer. A second dialog on a screen (`MDUX-X032`) and a dialog outside a layer (`MDUX-X033`) are
refused; a dialog over a protected node is refused by the existing `MDUX-X025`. The keyboard's `Cancel` answers only
a set that has it. Content beneath is not dimmed. The words come from `STR-DIALOG-*` keys, which every approved
locale of a screen with a dialog must hold. Scenarios take `expect answer`, and a product script may press an answer
and move the focus. The gallery opens one of each. No usability evaluation or native review has taken place.

### Focus order and non-pointer activation (#530, ADR-060)

A screen may declare `focus_order:` (nodes, or focus groups) and `initial_focus:`; mistakes are refused
(`MDUX-X026` to `X031`). A rotary encoder, a directional keypad over neighbour tables measured at build time, and
group keys now operate a screen. A modal layer confines the focus, critical controls beneath staying reachable. A
slider adjusted without a pointer is staged until a second activation. Only caret, delete and direction keys may
repeat, and a repeated `TextEvent` is refused. `swipePageStep()`, `wheelPageStep()` and `LongPress` are available
to a host; no committed screen uses them. Date controls, on-screen keys and table rows remain pointer-only.

### Screens and a compiled navigation graph (#529, ADR-059)

A product recipe (`recipes/product/`) names a closed set of screens, baked to `generated/product/<id>/`. `Button` and
`IconButton` take `navigate:` (`screen("ID")`, `Next`, `Previous`, `Back`), traced to a `requirement`; unknown targets,
unreachable screens and screens with no way back are refused (`MDUX-X022` to `X024`). `mdux.medui.navigation` follows
only compiled edges. A product also names modal `layers` (screens drawn over another, closed by `Back`; only a
`CriticalButton` resolves beneath, and a layer over a protected node is refused, `MDUX-X025`) and `pagers` (screens
turned by a host-bound index, refused outside the count). `popupMayCover()` is renamed `layerMayCover()`. The gallery
follows its product graph and opens one layer. A scenario over a product (`product`, `turn`,
`expect screen|layer|navigation`) replays navigation, paging and a press beneath a layer. `mdux-verify-ui --product`
renders each layer over the screens it opens from and each screen with the frame (`VUI019`, `VUI020`). Not delivered:
a swipe and keyboard confinement under a layer.

### Fixed-step animation over injected time (#531, ADR-058)

`Table`, `List` and `OptionList` may declare a `transition` on a page change (`Fade`, 100 to 500 ms, one of four
integer easings) and `ActivityIndicator` a `period` (500, 1000 or 2000 ms). Every phase is a function of the time
the host injects; reduced motion, a host setting, changes pages at once and leaves the indicator still. Nothing is
activatable while a transition runs, including a `CriticalButton`, so no transition may be declared where a
`CriticalButton` can be on screen (`MDUX-X037`, `HAZ-IP-ANIM-04`). A `@safety_critical` node moves only with `animation_requirement` (`MDUX-X020`, `MDUX-X021`);
`mdux-verify-ui` renders the declared phases (`VUI018`) and scenarios may expect them. `mdux.medui.screen`'s
`render()`, `resolvePress()` and `KeyboardOperator` take a trailing `MotionView`, empty by default. Local
extensions; no certification or compliance claim.

### Lifecycle records per interaction pattern (#563, ADR-057)

`software_development_file/records/` registers the requirements, hazards and verification records of
every delivered interaction pattern (retrospectively, and says so; a hazard with no control is listed as open) and of the planned A7-A9, D and E
patterns before their implementation. `evidence_tests` validates them as one `ComplianceProgram` and
`check_sdf_records.py` gates them; the component inventory's AC-12 entries now name them. Engineering
records only: no severity, acceptability, safety class or verification outcome is claimed.

### Component gallery screens (#516)

Fifteen ordinary `.medui` screens, `gallery-shell` and one page per family, put every component of the
dictionary on a page, in every approved locale and theme, baked, committed and checked by `mdux-verify-ui`
in both arrangements. `check_gallery_coverage.py` fails when the dictionary gains a component no page shows.
The gallery has its own Body face, `dejavu-gallery`, so a change to its words re-bakes no product screen;
`dejavu-ui`, `dejavu-entry` and the two role faces gain the gallery's strings in their subset lists, which
changes their bake reports and no glyph. A review aid: no certification, usability-validation or
production-readiness claim.

`ComponentGalleryExample` shows them in a window, switching page, locale, theme and layout direction without
a restart and logging what each press resolved to. `--render=<dir>` writes every page, locale and theme to
PNG files, which CI attaches to the GCC leg for review. The selected component's value, options, rows, points,
interaction state and data quality are changed from the band; a value the library refuses is taken back and shown
as refused with its reason, never clamped.

### ADR-028 accepted: shaping stays in the baker, written in this repository (#396)

The maintainer accepted [ADR-028](docs/adr/ADR-028-script-support-shaping-in-the-baker.md) on 8 December
2026, settling epic #388's open decision 2: script support is implemented in `mdux-textbake` itself, with no
shaping library in any target, and the device boundary does not move. ADR-010 decision 5 now reads as amended
by it. No code changes; the Tier 1 work already built on the record (#451 to #454) is unaffected. The same day
the maintainer settled open decision 3 (F5 #499: a per-direction layout variant in the compiled screen) and
open decision 4 (F11 #497: governed text entry is offered for joining and stacking scripts, designed by F11's
ADR without shaping on the device); both are recorded in their issues until those ADRs land. Nothing here is a
certification or compliance claim.

### The interaction and keyboard vectors run, and MduX does not claim either profile (#437)

`MEDUI-PROFILE-INTERACTION` and `MEDUI-PROFILE-KEYBOARD` stay **unclaimed**. A committed adapter now runs every
vector of both (68 and 32) against `EventQueue`, `PressLatch`, `KeyboardOperator`, `FieldEditor`, `resolvePress()`
and `normalizeSurfacePoint()` in `conformance_spec`, and 22 of the 100 do not pass. The issue asked for the claim
once all of them did; they do not, so the claim is withheld rather than the failures hidden. Nothing here is a
certification or compliance claim.

- **Passing**: I01, I02, K01 and K02 in full (22, 10, 10, 18 vectors), and most of I03, I04 and I06 and K03.
  `conformance_spec` asserts every one of them.
- **Not satisfied, listed in `knownGaps` and asserted to keep failing** (a gap that starts to pass fails the
  suite until it is removed): selection replacement and collapse (no selection state in `FieldEditor`; 5 vectors
  plus `edit-reject-selection` and `keyboard-commit-preserves`), paste (no paste event, no UTF-8 admission, no
  atomic replacement; 6), a repeated insert (`TextEvent` has no repeat flag), a field's own caret across focus,
  the dropped-counter limit and seed (`EventQueue` saturates at its type's width), a zero-capacity queue
  (accepted, every push drops), and I05's snapshot identity and order (3). Two more, `focus-initial` and
  `focus-traversal`, put two fully overlapping `TextInput`s in an I06 explicit order that K01 replaces: under K01
  the covered one is not reachable, so the two profiles disagree at the pinned commit and this is for MedUI to
  settle.
- **One defect fixed.** Traversal withdrew the key arm but not the pointer latch in `updateMonitor()`, so a press,
  `Tab` and a release still activated the button. I06 says traversal clears the arm; it now cancels the latch
  (`monitor-loop-traversal-withdraws-pointer-arm`).
- The claim would be made against MedUI `0872dfa7e493b474b02005b7d25ec810252dec33`. Publishing the evidence at the
  exact commit is a separate step that remains for a human; none was published. Claiming either profile needs
  `knownGaps` empty and both added to `profiles` and to `runnableProfiles`; the suite refuses a claim before then.

### Theme values are sRGB-encoded, and buttons and states are ink on an opaque face (#432)

An engineering proposal, **not clinically validated**: the palette and the 4.5:1 threshold it was
checked against (TrustSC's provisional figure, not a contract rule) have had no review by anyone with
domain competence, so the issue's second acceptance criterion is **not met** and stays open for a human
reviewer. Nothing here is a certification or compliance claim. [ADR-032](docs/adr/ADR-032-theme-colour-encoding-and-legible-presentation.md).

- **The encoding is stated: token values are sRGB-encoded.** `ThemeColor` documented them as linear,
  which no consumer honoured (`quantise()` adds no transfer function, the offscreen target is
  `R8G8B8A8_UNORM`, the contrast ratio linearises them as sRGB). `VulkanSCTriangleExample` now prefers
  `B8G8R8A8_UNORM` over `_SRGB`, so the window displays the bytes verification measures instead of
  encoding them a second time.
- **Palette.** `ScoreDigits` is .07 .39 .23 and `Fault` .80 .16 .14; `Background` (.96 .97 .98) and `Text`
  (.10 .12 .16) are added, making the ten tokens MedUI DEC-013 names. Every theme package now defines
  all ten (`light`, `dark`, `high-contrast` re-baked; `docs/recipes/theme.schema.json` and
  `docs/medui/grammar.json` follow). TrustSC differs on four tokens until it adopts these.
- **A `Button`, `CriticalButton` and bound `StatusIndicator` is an opaque face with its word in a paired
  ink**: `Title`, white or `Background`, whichever contrasts most (`inkOn()`; `Title` on `Nominal`, `Alert`,
  `Neutral`, `TopbarBackground`, white on `Fault`, `PrimaryAction` on the default palette). A `TextInput`
  is drawn on an opaque `Neutral` field. The verification clear colour is the theme's `Background`.
- **A theme colour is opaque.** `ThemePackage::validate()` refuses a token whose alpha is not 255
  (`SchemaError::NonOpaqueColor`), `mdux-themebake` refuses such a recipe colour as `THB003`, and
  `docs/recipes/theme.schema.json` now requires `#RRGGBBFF`. Faces, ink and the clear colour are drawn
  opaque, so a translucent token would be blended with what is beneath it or leave an ink that cannot be
  seen. No committed theme had a translucent colour.
- **A `TextInput` is drawn on a `Neutral` field, or on a `Title` or `Background` one when the ink
  cannot be read on `Neutral`.** The fill is chosen on contrast, not on whether the two colours differ: `Neutral` while
  the ink reaches 4.5:1 against it (`mdux::medui::inkContrast()`), otherwise the best of the three (`Background` is what light ink reads on in the `dark` and
  `high-contrast` themes). A theme in which none reaches 4.5:1 has no field a value can be told from, and the frame is refused as the new `ScreenError::FieldNotLegible` rather than
  recorded invisible. One function selects the fill for both the drawing path and the state-mark
  legibility check, so a mark is chosen against the field that is drawn; an input that is deferred (no
  value slot, or no text package) draws no field, so its mark is judged against the panels beneath it.
- **A bound `TextInput` now records one more rectangle than before** (its field: 4 vertices, 6 indices
  and up to one command). The compiler does not compute a screen's draw budget - it is the recipe's
  declared ceiling, which `DrawList` holds the frame to at run time - so a recipe whose ceiling was
  sized tightly for an input's glyphs and caret needs that much more headroom per input; the committed
  recipes had it.
- **`inkContrast()` is the sRGB relative-luminance ratio, not an approximation of it.** It reads the
  literal 256-entry `mdux::medui::srgbLinear` table, returns `double`, and is what `inkOn()`, the
  field choice and `mdux::verify::contrastRatio()` all compute with. A gamma-2 luminance, used before,
  put black on `#6B6B6B` at 4.52:1 where the ratio is 3.94:1. The shipped themes choose the same
  pairs either way.
- **The monitor presents what is verified.** It, its offscreen captures and `mdux-verify-scenario`
  clear to the new `ThemeBinding::ground()` (the theme's `Background`, as `mdux-verify-ui` does)
  instead of a fixed near-black, and its window adapter requires `B8G8R8A8_UNORM` instead of
  `B8G8R8A8_SRGB`, which encoded every colour a second time.
- **The verifier no longer assumes one tint per node.** `colorHash()` accepts face-to-ink blends for a
  button (`GoldenExpectation::hasInk()`/`ink()`) and still refuses a third colour; `TextExpectation`
  takes the glyph colour from `ThemeBinding::inkOnFace()` over a ground that is the face. The composite
  allowance for a button is one, not two.
- Measured with `mdux-verify-ui --min-contrast=4.5` over the committed screens, every theme: pass.
  `light`: `freeze` 6.84:1, `emergency-halt` 5.37:1, `screen-title` 11.28:1, `notice` 15.38:1.
- **Not done:** pressed and focused faces (ADR-031's marks are unchanged), a default `Text` colour for
  text with no `color:`, a border rule for weak face edges, anything unbound in a verification run
  (readouts, input, clock, status) being measured, and the review above.

### The derived evidence's `configuration` token binds what the checks measure with (#439)

- **`configurationToken` is per obligation and binds the ink-measurement ground, the ground
  threshold with which a check tells ink from it, the blend tolerance with which it accepts ink as a
  blend of ground and tint, the approved theme and `--min-contrast`**, in addition to the backend,
  readback format, producer version and surface it bound before. Two obligations or runs that differ
  in any of these now carry different tokens, as `spec/profiles.md` requires.
- `mdux::verify::groundThresholdOf()` (zero for both golden checks: a pixel is ink unless it equals
  the ground) and `mdux::verify::blendToleranceOf()` (`Bounds` none, `ColorHash` one step per
  composite) name the two numbers; `goldenBounds()` and `colorHash()` decide with them and the token
  reads them, so they cannot drift. The first revision of this change recorded the composite count as
  the ink threshold, which `colorHash()` never applied: it skips only pixels equal to the ground, and
  the composite count is the tolerance passed to `couldBeBlend()`. `Outcome` records the ground, the
  threshold and the tolerance and `RunResult` the minimum contrast.
- A `ColorHash` obligation whose expectation also accepts the paired ink of a labelled button (#432)
  binds that ink colour as `ink` in the token; `Outcome` records `hasInk` and `ink`. Obligations that
  accept the tint alone keep their token, so runs before and after the revised acceptance rule differ
  exactly where the rule differs.
- No margin is bound: MduX maps no check that takes one (R02 is unmapped). The envelope is derived
  and uncommitted; no committed artifact changed, and no behaviour of a check did.

### Containers, covering rules and text budgets follow the merged contract (#436)

- **A container refusal is `MEDUI-E051` at the container's component name** (MEDUI-DEC-011): a
  `Column` or `Row` whose children do not fit its main or cross axis, a `Grid` with no cell area or a
  child larger than its cell, an `Overlay` smaller than a child, and the top-level flow, which is
  reported at the screen's `layout` keyword. These used to be reported at the child's size, or at
  the `columns` field.
- **`MEDUI-E072`: no later node may cover a node that has a golden reference or a `CriticalButton`.**
  The rule is geometric (a transparent cover is refused too), applies to annotated and positioned
  nodes alike, and is reported once per covered node at the covering node's component name. Paint
  order is the contract's: the later child of an `Overlay` is later, a background is earlier than
  every node it overlaps, and an annotated container's own descendants are exempt over its
  background. `checkCoveredNodes()` needs the resolved rectangles, so `mdux-meduic` and
  `mdux-medui-check` run it straight after layout. No committed screen was refused by it.
- **`MEDUI-E073` replaces `MEDUI-E071` for `ColorHash` on an annotated `Column`, `Grid` or
  `Overlay`.** `ColorHash` on another component with no colour token (a `Clock`, an `Image`) stays
  `MEDUI-E071`, which the contract does not reassign.
- **An annotated container with no `background` is `MEDUI-E012` at the component name, from the
  semantic stage**, as for any missing field; `validateSafetyAnnotations()` on its own no longer
  reports it, at the annotation, a second time.
- **An authored id equal to a container's synthesized `<id>-background` is `MEDUI-E014` from the
  parser**, at the authored `id` value, whichever is written first; the solver keeps its own check
  for a screen built without the parser.
- **Text budgets can be checked from supplied measurements.** `TextBudgetInputs::lineMetrics` and
  `observations` are the contract's `lineMetrics` and `textMeasurements`: a box must hold the widest
  observed width and `(lines - 1) * advance + height`, each the worst over the observed locales, and
  an overflow of either axis is one `MEDUI-E050` at the text value. This mode needs no font package
  and measures keyed text only. `mdux-meduic` supplies neither, so its font-measured behaviour,
  including per-locale reporting, is unchanged.
- The shared-conformance harness passes `lineMetrics` and `textMeasurements` to the budget stage,
  runs the solver and the cover check on a safety case that declares a surface, and has no pending
  case or code left: all 127 pinned cases pass and `MEDUI-E072` and `MEDUI-E073` are registered with
  the pinned summaries. The corpus checks these rules on its cases; nothing here claims more.
- **A background is now emitted before a positioned node written before its container.** The
  solver used to list nodes in document order, so `badge` written above a `Row` with a background came
  out ahead of `band-background` and the runtime, which paints in node order, drew the background over
  it while `checkCoveredNodes()` assumed the opposite. `resolveLayout()` now moves the container (its
  background and everything in it) ahead of the first node it overlaps, other than under a later
  `Overlay` child, and `checkCoveredNodes()` reads the emitted order alone, so the two cannot disagree.

### Values the contract refuses are refused, under the registered codes (#435)

- **A written integer outside its range is `MEDUI-E033` at that value, before any layout
  arithmetic** (MEDUI-DEC-015). Everything is at most 65535; `width`, `height`, the surface
  dimensions, `columns` and `max_length` are at least 1; spacing, padding and coordinates may be 0;
  `spacing: Fill` and `padding: Fill` are not pixel sizes. A `position` or `surface` is reported at the
  offending coordinate, not at the field. These sources used to reach the solver, which reported
  `MEDUI-E051` or `MEDUI-E052` for some of them and accepted the rest.
- **`@safety_critical` on a `Row` is the new `MEDUI-E037`, at the annotation**, from the semantic
  stage. `validateSafetyAnnotations()` called on its own still says `MEDUI-E070` for it, as before.
- **An `Image` that does not resolve to the intrinsic size of the image it names is `MEDUI-E055`
  from the solver, `Fill` included**, when the caller supplies the sizes (`LayoutInputs::imageSizes`).
  An unnamed image and an empty list are not checked there. `mdux-meduic` keeps its own check
  against the recipe's `[images]` table, so its behaviour is unchanged; `mdux-medui-check` has no
  sizes and still cannot report E055.
- **A `TextInput` `charset:` outside the declared character sets is `MEDUI-E035` at the value**
  (MEDUI-DEC-018), through `SemanticInputs::charsets` and the same `resources` policy as `img()` and
  `template:`. `mdux-meduic` supplies the recipe's `[dynamicText]` names, so a charset the recipe
  does not define is now `MEDUI-E035` from the semantic stage instead of `MEDUI-E053` from the
  budget stage; `mdux-medui-check` skips the check, as it does for the other resource names. No
  committed screen or artifact changed.
- The shared-conformance harness passes `charsets` and `imageSizes` to the compiler and no longer
  lists `MEDUI-E037` or any of the value-domain, annotated-row, charset and image-size cases as
  pending. `SEMANTICS-COLUMNS-ABOVE-LIMIT` and `SEMANTICS-CONTAINER-SPACING-FILL`, which #436 had
  listed, now pass as a consequence and are removed too. The cases that need text measurements and
  line metrics, and the covered-node and container-background cases, remain pending under #436.

### A contrast check for text, off unless asked for (#428)

- **`mdux-verify-ui --min-contrast=<ratio>` fails a screen whose text cannot be read.** The ratio is
  the relative-luminance one of MEDUI-DEC-016 L01 (`mdux::verify::contrastRatio()`), taken between a
  node's resolved text colour and the ground under it, once per node. A text below the minimum is a
  `VUI013` error naming the node and its ratio, and the run exits non-zero. On the committed
  endoscope monitor `--min-contrast=4.5` reports `freeze` at 1.46:1 and `emergency-halt` at 2.29:1 (ratios are truncated to hundredths),
  the figures measured in the issue; without the option the run passes exactly as before. The option
  adds no obligation to `verification.json` and so changes no committed artifact. It is opt-in
  because the profile is an optional candidate whose 4.5 figure has had no domain review, and
  because making it default would fail the committed screens: the committed palette does not meet
  it. The pairs measured are text against its ground; the shared profile's per-state button
  checks and a rendered-pixel measurement are not implemented, and no committed theme has been
  changed.

### Invalid input is a diagnostic, not an internal error (#427)

- **Three sources that used to stop `mdux-meduic` with `MEDUI-E000` now draw a positioned
  diagnostic from both tools.** An empty or blank quoted string (`requirement: "";`, `source: "";`,
  `template: ""`, `stream_source: ""`) is `MEDUI-E033` at the value and counts as present, so
  `mdux-medui-check` and `mdux-meduic` report a blank `@safety_critical` requirement once, as E033;
  `validateSafetyAnnotations()` called on its own still refuses it with `MEDUI-E070`. A `colors` list
  that does not match `states` in count is the new `MEDUI-E036` at the `colors` value. An `Image`
  whose size differs from the image it names is the new `MEDUI-E055` at the `img` value, replacing
  the misuse of `MEDUI-E002` (recipe member missing). E036 and E055 come from MEDUI-DEC-015 on MedUI
  `main`, not from the pinned 0.3.0; `mdux-medui-check` cannot report E055, which needs the baked
  image sizes a recipe supplies.

### Identifiers follow the contract's alphabet (#426)

- **`.` is refused in a node id and a leading digit is accepted.** The pinned language says
  identifiers contain ASCII letters, digits, `_` or `-`. `id: a.b;` used to compile and is now
  `MEDUI-E033` at the value (a dotted path remains valid where one is meant: `Theme.Colors.X`,
  `Charset.X`). `id: 1a;` and `id: 12-3;` used to fail with `MEDUI-E010` and now lex as identifiers;
  a digit run followed by a length unit (`1920px`, `10rem`) is still a number, so a unit other than
  `px` keeps its own refusal.

### Screen header strictness (#425)

- **A header that writes something twice, or leaves something out, is now refused with the pinned
  codes** (MEDUI-DEC-014, -015). A second `layout:` or `surface:`, a repeated `layout:` entry and a
  field repeated in one component are `MEDUI-E010` at the repeated name, and the first occurrence
  stays the one that counts. A `layout:` block must hold `spacing` and `padding`: a missing one is
  `MEDUI-E012` at the `layout` keyword, any other entry `MEDUI-E013` at its name. A kind other than
  `Vertical` or `Horizontal` is `MEDUI-E034` at the kind; `Horizontal` still fails compilation as
  `MEDUI-E016`. Previously a missing `spacing` or `padding` silently defaulted to 0px and repeats
  were accepted with the later value winning. A screen that omitted either entry now needs it written.

### Reference vectors for sibling ports (#424)

- **Three data files, read by the suites that used to hold the numbers.** `tests/vectors/` now carries
  `draw-tessellation.json` (82 cases: vertices as binary32 bit patterns, indices, declared cost and
  refusals for rounded rectangles, borders, lines, arcs and rings, plus the module's sine and cosine),
  `container-layout.json` (42 cases of rectangles and refusals) and `line-breaking.json` (26 font-free
  cases), each with a JSON Schema validated by `mdux.tools.schema`. `draw_spec`, `medui_tools_spec`
  and `text_tools_spec` read them; altering one value fails the suite. The `draw-tessellation-bits`
  digest stays as a second witness. `mdux::tools::textbake::breakByAdvance()` publishes the baker's
  break rule over plain advances so the line vectors test the rule and not a rasteriser. No governed
  module gains a JSON parser, and no runtime behaviour or artifact changes.

### Upstream state of the layout, text and versioning drafts (#423)

- **Recorded, not re-filed.** The three placeholder MedUI issues (#32 containers, #33 dictionary
  versioning, #35 multi-line text) were accepted upstream on 5 December 2026 as MEDUI-DEC-011, -010
  and -012, and #34 as MEDUI-DEC-009, all in MedUI's 0.4.0 candidate. The pinned `0.3.0` contains
  none of them, so `Column`, `Grid` and `Overlay` remain local extensions. The upstream issue is now
  recorded beside the draft id in `medui-conformance.toml`, `docs/parity/requirements.md` and
  `docs/medui/component-inventory.json`, and the drafts' sequencing table says which record is
  accepted. The differences between MduX and the accepted records are listed in
  `docs/parity/dictionary-extension/README.md`. Documentation only.

### Verification: one mapping to the shared rendered checks (#422)

- **The derived `MEDUI-PROFILE-RENDERED` envelope no longer reports `InkContainment` as shared R02.**
  `deriveRenderedEvidence()` and the committed `verification.json` now read the one table
  `canonicalRenderedCheckFor()`, so the two cannot disagree; the envelope carries R01 and R03 rows only,
  and `InkContainment` is counted with `LocalizedTextPresence` as implementation-local. A stronger local
  predicate is not reported under a weaker shared id. A genuinely separate R02 obligation stays deferred.
  No committed artifact changes. Decision recorded as an amendment to
  [ADR-016](docs/adr/ADR-016-locally-versioned-observation-profiles.md).

### Verification: faint glyph edges (#420)

- **`InkContainment` no longer fails a correct frame whose glyph edge is too faint to see.** A texel at
  about 3/255 coverage blends back to an exact ground, so the frame's ink was one pixel narrower than
  the metrics' box. The verifier now owns the tolerance: `TextExpectation::visibleInk()` is the box over
  texels that differ from the ground by more than one UNORM step, and the "prediction lies inside what
  the frame painted" half reads it. Displaced and clipped runs still fail. No artifact changes. Recorded
  as an amendment to [ADR-014](docs/adr/ADR-014-rendered-truth-verification.md).

### Interaction and data-quality states (#399)

- **Two closed sets.** `InteractionState` (enabled, disabled, focused, pressed, selected, invalid) for
  `Button`, `CriticalButton` and `TextInput`; `DataQuality` (valid, stale, invalid, out of range) for
  `NumericDisplay`, `Clock`, `StatusIndicator`, `SignalTrace` and `VulkanViewport`. A host supplies them
  through `StateBinding`; `render()` gained a trailing `states` parameter. Staleness is the host's
  decision and is never inferred from time. A value outside either set, a state offered to a node that
  cannot show it, a repeated or retargeted slot, a node too small for the marks and marks past the
  screen's budget each refuse the frame. Drawing in any state allocates nothing.
- **Not claimed.** No state is yet reachable from a scenario step or captured by a rendered golden;
  `mdux-verify-ui` does not vary a state. `StatusIndicator` stays partial under AC-07. See
  [ADR-031](docs/adr/ADR-031-interaction-and-data-quality-states.md), which records `HAZ-STATE-001` to
  `HAZ-STATE-005` prospectively.

### Theme tokens and baked themes (#398)

- **Baked, selectable themes.** `mdux-themebake` turns a recipe of eight-bit colours into a committed
  `generated/theme/<id>/package.json`, byte-compared like every other artifact, with the recipe schema
  published as `docs/recipes/theme.schema.json`. A theme defines every governed colour token or the
  bake fails. `light` (the governed palette, byte for byte), `dark` and `high-contrast` are committed.
- **A closed set per screen.** A recipe's `[themes] packages` becomes the screen's `approvedThemes`
  (id and canonical digest, in order); the position is the theme index. `ThemeBinding::create()`
  refuses an index outside the set (`UnknownTheme`) and any package, set or order that is not the
  approved one (`ThemeNotApproved`); it never defaults. Selecting a theme and drawing in it allocate
  nothing (a `noheap` scenario holds it).
- **Token families beyond colour.** Spacing, radius, stroke width and typography are governed
  compile-time constants with resolvers, published in `docs/medui/grammar.json` under `themeFamilies`
  (`grammarSchemaVersion` is now 2). Nothing in `.medui` writes them yet; see
  [ADR-030](docs/adr/ADR-030-theme-tokens-and-baked-themes.md) and
  [A2-DRAFT-A4](docs/parity/dictionary-extension/A2-DRAFT-A4-theme.md).
- **Per-theme rendered verification.** `mdux-verify-ui --theme=<id>`; the endoscope monitor is verified
  in each of its three themes. Contrast and legibility checks (G1, G4) are not part of this change, so
  the two non-reference themes are reviewed by eye.

## 0.9.0 — 5 December 2026

Phase 2 of the parity programme (epics #307–#311, all sixteen children): a compiled screen becomes an
interactive application and gets an authoring workflow. On top of it, the first steps of epic #388
(complete component set and international text): draw primitives, nested layout, multi-line text and
two more locales. **Epic #388 is still open**; nothing here claims it.

### Phase 2: application and authoring (#307–#311)

- **Shared behaviour and verification contract (#307).** Pinned sibling behaviour matrix, locally
  versioned observation profiles (ADR-015 to ADR-017) and a gate over the MedUI observation corpus
  (`conformance_spec`).
- **Interactive monitor and bounded input (#308).** Closed input vocabulary, bounded `EventQueue` and
  field editing (ADR-018), an optional windowed presentation adapter (ADR-019) and
  `MedicalScreenMonitorExample` with approved locales.
- **Interaction scenarios and dynamic evidence (#309).** Host-compiled scenarios, replay through the
  application's real update path, and the `verify.scenario.<id>` gate (ADR-020, ADR-021).
- **Streaming `VulkanViewport` (#310).** A bounded waterfall drawn inside the compiled viewport,
  checked cell by cell against rendered bytes (ADR-022).
- **Authoring tools (#311).** A host editing API and canonical source serialisation (ADR-023), the
  optional loopback `mdux-preview` service (ADR-024) and the embedded MedUI Studio editor, which
  pushes reviewable change-proposal branches and never merges (ADR-025). Canonical serialisation
  drops `//` comments.

### Fixes

- **Sanitizer builds instrument every translation unit** (#360); `MduXCore` was not instrumented
  before.
- **Wayland teardown no longer segfaults** in `glfwTerminate()` with GLFW 3.4 (#368).

### Keyboard operation of buttons (#429)

- **Buttons can be operated without a pointer.** `mdux.medui.screen` gains `KeyboardOperator`:
  traversal in compiled node order over every control a pointer can reach, `Enter` released on a
  button activating it, and `Enter` on a `TextInput` reporting a `KeyboardCommit`. The rules follow
  MedUI's candidate `MEDUI-PROFILE-KEYBOARD` (MEDUI-DEC-017); MduX claims no interaction or
  keyboard profile.
- **Behaviour changes.** `Enter` no longer focuses the monitor's patient field; `Tab` or a pointer
  press does. A pointer press elsewhere than a `TextInput` now ends editing. `KeyEvent` gains
  `repeat` and `modified`; the GLFW adapter forwards the platform's repeats for caret movement,
  deletion and `Enter`. A deletion at an edge is no longer counted as a refused edit.
- The `endoscope-monitor-basics` scenario focuses the field with a pointer press and was re-baked.

### MedUI pin: `v0.3.0-rc.2` (Compliatory/MedUI#36)

- **`medui-conformance.toml` pins MedUI `v0.3.0-rc.2`** (`401bdcb`), the release candidate at which
  `v0.3.0` is to be tagged once every claiming consumer has passed it. No compiler outcome changes;
  the corpus gains two R02 vectors and the shared check-identity rule (Compliatory/MedUI#37), and
  each profile now has a registry `status`. The RENDERED gate expects 35 `rendered-check` vectors.

### Text: multi-line text with build-time line breaking (#402, F9, partial)

- **`mdux-textbake` breaks lines.** A `[wrap]` table (`lineAdvance`, parallel `keys` / `maxWidths`)
  splits a string at spaces and after hyphens, greedily, into lines no wider than the key's width.
  The breaks are committed as ordinary glyph records with a per-line `y`, so **the governed
  runtime, `mdux.text.draw` and the record format are unchanged**: no line-breaking code reached the
  device (ADR-010 amendment). A word wider than its line is `TXT030`, never split or truncated; a
  malformed table is `TXT029`.
- **The text budget reports line count.** `TextMeasurement` and the IR carry `lines`; width and
  height were already measured over the run's ink, so a multi-line run is checked against its box
  in every approved locale and an overflow is `MEDUI-E050`.
- **`recipes/screen/notice-panel`** is a committed, byte-compared screen carrying `STR-EM-NOTICE`
  in all four locales, rendered and verified (`InkContainment` included) in each.
- **Not done:** a per-node overflow policy for non-critical text (this compiler has no truncation or
  ellipsis, so every overflow is an error, which is the stricter rule), a separate `Paragraph`
  component, and line breaking beyond spaces and hyphens. Notice wording in vi-VN and ru-RU is a
  draft not reviewed by a native reader.

### Fonts: Tier 1 scripts and two new locales (#401, F2, partial)

- **`dejavu-ui` now approves 573 glyphs**: all of Latin Extended-A, the Romanian comma-below and
  Vietnamese horn letters, Latin Extended Additional (the precomposed Vietnamese letters), Greek and
  the Cyrillic block of Russian and Ukrainian. The only font is DejaVu Sans, redistributed unmodified
  under its existing free licence; **no proprietary or restrictively licensed font is used**, and the
  issue now states that as a requirement.
- **Two locales approved end to end**: `vi-VN` and `ru-RU`, each a committed, byte-compared text
  package, rendered and verified in the endoscope-monitor screen and scenario (four locales now).
  Their strings are demonstrator drafts **not reviewed by a native reader** (said in each recipe).
- **Not done, and still open on #401**: GPOS mark positioning, several sizes and weights,
  multi-page atlases, static-text subsetting and bake-time fallback chains. Stacked Vietnamese marks
  work because DejaVu has them as precomposed glyphs, not because marks are positioned.
- The monitor's `patient-id` field grew to 218px and the title gave up 4px: twelve cells of the new
  widest glyph need it.

### Layout: nested containers, Grid, Overlay and logical edges (#400, A6)

- **`Column`, `Grid` and `Overlay` are new `.medui` containers**, and they nest to four deep. All
  three are **local extensions** (ADR-027 D3, draft `A2-DRAFT-A6`): labelled in
  `medui-conformance.toml`, the parity register and the component inventory, and no part of any
  conformance claim. The compiler still solves everything at build time to absolute rectangles with
  integer arithmetic; no runtime layout and no governed-runtime change.
- **Logical edges only.** `align` (`Start | Center | End`), `distribute` and `valign` never say
  left/right, so a mirrored layout (F5) needs no re-authoring. The pinned rule that a `Row` cannot
  hold a `Row` (`MEDUI-E015`) is kept and now applies at any depth.
- **Nodes inside one `Overlay` may overlap**; overlap anywhere else is still `MEDUI-E051`. A
  container nested past four is `MEDUI-E010`; no new diagnostic code was allocated.
- **A container's background can be a golden.** `@safety_critical` on a `Column`, `Grid` or
  `Overlay` names its `<id>-background` node, for `Bounds` only (`ColorHash` is refused: children
  paint over a container's background); without a `background:` it is `MEDUI-E012`. `Row`
  stays unannotatable as at the pin, so Row's AC-08 shortfall is not closed by this change and the
  inventory says what would close it.
- **`recipes/screen/container-layout`** is a new committed, byte-compared and rendered screen using
  a Column, a Grid and an Overlay.

### Compiler cache: cppmcache 0.5.0 (#414)

- **CI moves from cppmcache 0.4.0 to 0.5.0**: the setup action's commit, the version and the three
  SHA-256 digests change in `.github/actions/setup-compiler-cache`, and the SOUP register entry
  becomes `cppmcache-0.5.0`. 0.5.0 adds a remote cache over https, which MduX does not enable.

### Compiler cache: cppmcache 0.4.0 restores, bounds and saves its own cache (#408)

- **CI moves from cppmcache 0.1.3 to 0.4.0**, and `.github/actions/setup-compiler-cache` is now
  cppmcache's setup action alone, pinned by commit and given the release's three SHA-256 digests.
  The restore step, the `du`-then-`cppmcache -C` bound and the five jobs' save steps are gone.
- **Eviction replaces dropping the cache whole.** cppmcache 0.4.0 evicts the entries used least
  recently beyond `max-size` (1G, the limit the jobs already used), and a hit counts as a use: what
  `develop` still builds survives, and what it no longer builds goes.
- **The policy is unchanged in substance:** every run restores the newest cache `develop` saved, and
  only `develop` saves (`save: develop`), so a pull request saves nothing. The key now names the OS,
  the architecture and the compiler with a digest of its version line, followed by a key per job:
  its configure preset, `ninja-macos-clang-release` for the macOS Release job. The action restores
  by prefix, so neither macOS key may begin the other, and the Release and ASan/UBSan jobs, which
  share one clang++, stay apart.
- **A `develop` run whose job fails saves nothing.** The save is `actions/cache`'s post step, which
  runs only when the job succeeds; it used to follow the build directly. The next green `develop`
  run saves. This was chosen over keeping a save step of our own (#408, option 1).
- **`prune-compiler-cache.yml` groups entries by the new key's prefix**, without its run id and
  attempt, keeps the newest of each, and deletes every entry still keyed by commit, which nothing
  restores any more.

### Draw primitives: rounded rectangle, border, line, arc and ring, nested clip, opacity (#397)

- **`mdux.draw` records five new primitives** — `addLine`, `addRoundedRect`, `addBorder`, `addArc`
  and `addRing` — tessellated into the existing `Solid` mode, plus `clipTo()` (a clip narrowed to its
  intersection with the one in force, refused as `EmptyClip` when nothing would stay visible) and
  `setOpacity()` (a constant alpha scale, in integers, per primitive). Everything is allocation-free.
  The five primitives are all-or-nothing and refuse rather than clamp (`DegenerateShape`, or
  `DegenerateRect` for a rectangle with no area); `setOpacity()` cannot fail.
- **Each primitive's worst-case cost is a `constexpr PrimitiveCost`** in the governed module, where
  epic #388's H2 cost model will read it; every one is proved exact by a unit test.
- **[ADR-029](docs/adr/ADR-029-draw-primitives-by-tessellation.md) (Accepted)** argues tessellation
  over analytic shader coverage (pixel stability under exact comparison), records toolchain-independent
  trigonometry (pinned by a `determinism` scenario), leaves gradients and shadows out, and registers
  `HAZ-DRAW-001`-`005`. The baked UI shader and every committed artifact are unchanged.
- Verified by `draw_spec`, the new `draw_noheap_spec` and `draw.noheap.symbolScan`, and eight pixel
  tests under lavapipe whose expectation is the ideal shape's signed distance, not a golden image.

### Script support: shaping moves into the baker (#396)

- **[ADR-028](docs/adr/ADR-028-script-support-shaping-in-the-baker.md) (Proposed)** settles epic
  #388's open decision 2: OpenType shaping for the four script tiers is implemented in the host font
  baker, in this repository, with no shaping library in any target. The device boundary does not
  move — the runtime still draws positioned glyph runs.
- It lists the features each tier requires, the rules that keep shaped packages byte-identical across
  MSVC, GCC and Clang, what "approved for a locale" requires as evidence (written as the fields
  `docs/i18n/locales.json` will carry), and ten prospective failure modes (`HAZ-SCRIPT-001`-`010`),
  pointed at from the ISO 14971 risk management file.
- **ADR-010 decision 5** records the proposed amendment: its refusal becomes a closed list that
  shrinks only as each feature lands with tests and a native-reader-reviewed fixture corpus.
- No runtime, baker or `generated/` change.

### Dictionary extension: upstream drafts, versioning and the local-extension rule (#395)

- **[ADR-027](docs/adr/ADR-027-dictionary-extension-and-local-extensions.md) (Proposed)** decides how
  epic #388's roughly sixty components reach the contract-owned `.medui` dictionary: drafted as MedUI
  decision records first, carried by twelve proposed contract releases in a fixed order, and labelled
  a *local extension* in three places whenever one lands ahead of its release.
- **`docs/parity/dictionary-extension/`** holds the drafts — dictionary versioning (introduce,
  deprecate, retire; a consumer pinned to an older release refuses a newer name with the code an
  unknown one gets) and one record per family of workstreams B-E — and the sequencing table mapping
  every epic child to the release it needs. None is filed upstream or accepted; no name in them is an
  existing API.
- **The component inventory states each entry's `contract`**, AC-01 names the rule it reads, and
  `check_component_inventory.py` refuses a local extension missing from `medui-conformance.toml` or the
  register in `docs/parity/requirements.md`, or a label on a pinned entry. There are no local
  extensions today. No runtime, schema or `generated/` change.

### Regulatory corpus: IEC 60601-1-8 (alarm systems) is the sixth standard (#389)

- **`IEC 60601-1-8:2006` joins the closed set of citation identifiers**, in
  `citation-convention.md`, `mdux-docs-lint`, the `Justification`, `Requirement` and clause-index
  schemas, and `mdux::governance::kApprovedStandards`. The key names the base edition and stands
  for the text as amended in 2012 and 2020; the corpus README records why an amendment suffix is
  not part of it.
- **`docs/iec60601-1-8/`** — README, three modules (§1–§3, §4–§5, §6.1–§6.13) and the generated
  `AI-Reference.md`/`.json`, the design input for epic #388's alarm components (E1). It draws the
  boundary per subject: MduX can at most present visual alarm signals and deliver acknowledge and
  pause as closed events, both planned and neither present; detection, priority assignment, sound,
  limits, distribution and logging stay with the device.
- **Clause numbers and headings are checked against the table of contents** of the consolidated
  edition 2.2 (a free preview); requirement text was not read, and the maintainer confirmed that
  review on 2026-12-02. No `schemas/` yet: the alarm-condition record lands with the E1 governance type it is
  field-aligned with.

### Compiler cache: named-module compilations are cached in CI (#392)

- **CI builds go through [cppmcache](https://github.com/ambroise-leclerc/cppmcache) 0.1.3 on all four
  toolchains**, in place of ccache. ccache could only be trusted with Clang module consumers (#280,
  #386): module interfaces always compiled directly, and on GCC and MSVC every named-module
  compilation bypassed the cache. cppmcache keys a consumer on the content of the BMIs it imports and
  restores the BMI an interface produces, so both are cached on every compiler.
- **`-DCACHE_OPTION=cppmcache`** is the new value of an existing option. ccache stays the default
  for local builds, with unchanged behaviour.
- **`build.cache.namedModuleIntegrity` covers cppmcache**, and with it runs on GCC and MSVC as well
  as Clang. It is the negative case of #280: a changed exported layout must reach a consumer whose
  source did not change, and a content-identical rebuild must be a real cache hit.
- Measured locally with GCC 16.1 on the `ninja-gcc` preset, one run per cell: with the cppmcache
  0.1.0 binary, a clean build takes 60.9 s with an empty cache (53.5 s without a cache) and 9.2 s from
  a clean build directory with a populated one (332 hits); with 0.1.1, the populated-cache build took
  9.5 s and 9.8 s. All 953 tests pass on the build served from the cache. Nothing was measured on
  Clang, MSVC or macOS before this entry was written.
- **0.1.1, not 0.1.0.** cppmcache 0.1.0 did not detect a header created earlier in the search order
  than one a unit included: a pull request adding `include/vulkan/vulkan.h` could have been tested
  with objects compiled against the SDK's header (ambroise-leclerc/cppmcache#24). 0.1.1 detects it,
  and `build.cache.namedModuleIntegrity` now has that negative case: in a fresh build directory with
  a populated cache, a header added earlier in the search order must reach its includer. With 0.1.0
  the check fails.
- The pull-request policy of #386 is unchanged: a pull request restores the cache `develop` saved
  and never saves its own. cppmcache has no eviction, so each workflow drops a restored cache that
  has grown past 1 GiB, and a measurement of that size that fails now fails the step instead of
  reading as 0 MiB. `prune-compiler-cache.yml` runs after each toolchain workflow's `develop` push
  and deletes every cppmcache cache but the newest of each job, so the five jobs' superseded
  per-commit entries do not crowd other caches out of the repository's 10 GB limit. It checks
  nothing out, and holds the `actions: write` permission so that the build jobs, which run pull
  request code, do not.
- **Installed through `.github/actions/setup-compiler-cache`**, shared by the five jobs, with
  cppmcache's setup action pinned by commit and given the archives' SHA-256 digests, which it
  compares with the download before extracting it or running anything from it. Until 0.1.2 the
  action took no digest and checked the archive only against a checksum file from the same release,
  so a release whose two files were replaced together would have run on the runner first
  (ambroise-leclerc/cppmcache#31). 0.1.2 adds that input and changes nothing in the binary but its
  version, which a byte comparison of the two Windows executables confirms.
- **The fixture links MSVC executables in full.** With incremental linking, the Debug default, the
  MSVC leg reported the old layout after a change although every compilation was a correct miss:
  the fixture builds in about a second, and the incremental linker judges a library member by a
  timestamp of one-second resolution. That had nothing to do with the cache, so the fixture now
  links with `/INCREMENTAL:NO`, in every configuration.
- **The fixture's executables stay at the top of its build directory under any generator.** With
  Ninja Multi-Config they went to a per-configuration subdirectory where the test did not look, so
  it failed however the cache behaved; now that cppmcache registers it on every compiler, that
  would have reached any build using that generator.
- **Losing the cache can no longer pass silently.** `-DCACHE_OPTION=cppmcache` fails the configure
  step when cppmcache is missing, not recognised or older than 0.1.3, or when `CACHE_BINARY`
  reports ccache or cppmcache while `CACHE_OPTION` names the other, instead of warning and falling
  back, and
  `build.cache.namedModuleIntegrity` is a named step with `--no-tests=error` on all four toolchains,
  not only on Clang; on macOS the Release job runs it, and the sanitizer job, whose objects differ
  only by instrumentation, excludes it. Its header case also checks, object by object in
  cppmcache's log, that the fresh build directory was served from the populated cache, so it can
  pass neither by missing everything nor on hits counted from other commands.
- **A header that `__has_include` looked for and did not find must reach its includer when it
  appears.** cppmcache 0.1.2 records only the files a compilation read, so such a header, absent
  when the object was cached, was not detected when a pull request created it: the object kept its
  fallback. The integrity test's fresh-build case now creates one, and fails with 0.1.2. 0.1.3
  (ambroise-leclerc/cppmcache#33) watches every place a tested name could resolve, and refuses to
  cache a compilation whose tests it cannot follow: a macro operand, the operator renamed or built by
  token pasting, trigraphs, or an option forwarded with `-Xpreprocessor`. It also moves the cache
  format to 7, so caches saved by 0.1.2 are not read. 0.1.3 is pinned, and `-DCACHE_OPTION=cppmcache`
  refuses anything older.
- cppmcache is recorded in `docs/governance/soup-register.toml` as a build tool.

### Toolchain, CI and dependency versions (#382)

- **CMake 4.3.6 on every CI leg**, where legs had run 4.1.1 or 4.3.1. The qualified window stays
  4.0–4.3. 4.4 and 4.5 were reviewed and refused: with GCC, 4.4 builds sibling-target module imports
  against a different synthesized `std` BMI than their producer ("import 'std' has CRC mismatch"),
  and SpecLab v0.4.0 refuses 4.5. The GCC leg's CMake download is now SHA-256-checked like the
  others.
- **LLVM/Clang 23** on the Linux Clang leg (from 21), and **upstream LLVM 23.1.6** for the verified
  macOS tuple (from 21.1.8), installed from a SHA-256-pinned Homebrew bottle. ADR-013 is amended
  accordingly. The Linux toolchain file is now `cmake/toolchains/linux-clang23-libcxx.cmake`.
- **GCC stays on `gcc:16.1.0`.** `gcc:16.2.0`, the only 16.2 release, still fails to read SpecLab's
  module BMIs ("Bad file data"), retested on this tree (ambroise-leclerc/SpecLab#17).
- **Runners**: the Linux Clang, Windows and macOS legs are pinned to `ubuntu-26.04`,
  `windows-2025-vs2026` and `macos-26` rather than floating, since their toolchains come from the
  image. Container-based and lint jobs stay on `ubuntu-latest`.
- **Vulkan**: LunarG SDK 1.4.363.1 on macOS, 1.4.363.0 headers and loader on Windows (from 1.3.204.0),
  and Windows lavapipe from mesa-dist-win 26.3.1 (SHA-256-pinned).
- **Dependencies**: GLFW 3.5.1 (CPM fallback now pinned by commit), cpp-httplib 0.67.0, CPM.cmake
  0.43.2; SpecLab stays v0.4.0, the latest release. The MedUI corpus stays on `0.3.0-rc.1`, since no
  final 0.3 release exists.
- **Actions**: codeql-action v4.39.5, scorecard-action v2.6.0, osv-scanner-action v2.7.1 (one version
  for both reusable workflows).

### Known limits, stated because they are easy to mistake for defects

- **`mdux-verify-ui` passes screens with unreadable text** (#428): contrast is not a check; button
  labels at 1.46:1 and a title at 1.27:1 pass.
- **`InkContainment` misses faint edge texels** of about 3/255 after blending (#420), and whether the
  derived RENDERED envelope may map it to shared R02 is undecided (#422).
- **`mdux-meduic` has known front-end defects**: an internal error on some invalid sources and a
  misused `MEDUI-E002` (#427); identifiers diverge from the language contract (#426);
  `layout: Horizontal` is refused while repeated or unknown header entries are accepted (#425).
- **Keyboard operation of buttons is undecided** (#429).
- **The host executes critical actions.** Execution, audit and orderly-stop policy for
  `TriggerHalt` stays open for domain review (PAR-REQ-006); the examples only log it.
- **Reviews still open**: ADR-021 to ADR-028 are Proposed, and the verifier-area domain review and
  the joint rendered/evidence sign-off with TrustSC have not happened.
- **vi-VN and ru-RU strings are drafts** not reviewed by a native reader (#401), and there is no
  OpenType shaping, mark positioning or bidirectional text.
- **Layout containers are local extensions**, outside any MedUI conformance claim; the pin is a
  release candidate (`v0.3.0-rc.2`).
- **Verification is still internal consistency, not truth**, and there is no IEC 62304 §5.7 system
  claim, certification or production-readiness claim.

---

## 0.8.0 — 6 September 2026

The rest of the component dictionary (#17, all six children and one follow-on), and the rest of
agent/LLM tooling parity (#19, its last three children). Every component ADR-011 names now draws,
and the `.medui` contract is machine-readable end to end: grammar, per-recipe schemas, and a resolved
IR a compiler can dump.

**This release closes the two biggest limits 0.7.0 published.** 0.7.0 said "seven of eleven
components are still undrawn" and "what remains is the recipe schemas and the IR dump" — both
epics behind those sentences are now closed on GitHub, not merely merged.

### The component dictionary, complete (#17, all six children + #297)

- **`Image`, from a QOI-decoded package** — a host-only decoder (~200 lines, lossless, public
  domain; PNG was cut deliberately, since a hand-written DEFLATE inflater is ~400 lines of much
  subtler code for a format designers can export out of), baked into a committed RGBA8 sidecar the
  device never parses (#256).
- **`SignalTrace` draws its waveform** — expanded on the device from a caller-owned ring buffer into
  the vertex budget the compiled screen already declares, each segment a quad with round-cap
  overdraw rather than mitred joins (#257).
- **`NumericDisplay` and `Clock` draw live values**, through a pattern whose slot positions are
  build-time constants — the bounded exception ADR-010 decision 4 admits, extended from a reading's
  fixed literals to a reading's fixed *shape* (#258).
- **`StatusIndicator` draws its state**, one tint per member of a closed `states:` list; a bound
  indicator without per-state colours is refused at start-up rather than left looking the same in
  every state (#259).
- **`TextInput` draws its value and caret**, on a fixed-pitch grid — cell *k* at `k * cellWidth(font)`
  — because its value is characters from an open-ended charset and no fixed pattern describes what
  an operator types. Display and caret only: no IME, which is a platform concern ADR-004's trust
  boundary excludes (#260).
  - **Follow-on: `charset:` now bounds what the *device* displays, not only what the compiler
    accepts (#297).** A compiled node used to carry the charset's name and nothing else, so a field
    declared for digits displayed a letter a host handed it. The node now carries the resolved
    code-point ranges, checked when a value is bound and again when a frame is drawn — a portability
    difference from any implementation that does not carry them, recorded in ADR-012 rather than
    left to be discovered.
- **`Button` and `CriticalButton` draw a face and resolve a press** — a rectangle is the face,
  since nothing in this project had decided otherwise; a press on a `CriticalButton` resolves to a
  closed `SystemEvent` and the requirement it is traced to, refusing an action outside the set
  #219 closed rather than performing a no-op (#261).

This is the last child of #17: every component the component dictionary names now draws. The epic is
closed.

### Agent & LLM tooling parity, complete (#19, its last three children)

- **A published, machine-readable `.medui` grammar** — `docs/medui/grammar.json`, walked out of the
  compiler's own tables (the closed-set enums, the component dictionary) rather than hand-transcribed,
  so the contract and the parser cannot drift apart. `--grammar` prints it; `--explain <CODE>` answers
  for any registered diagnostic (#263).
- **A committed JSON Schema for every recipe kind** — `docs/recipes/*.schema.json`, validated against
  every committed bake report on every push, so a schema and the reports it describes cannot diverge
  silently (#264).
- **`--dump-ir` and a generated host-tool manifest.** The compiler's resolved intermediate
  representation — the bounded box tree, resolved colours as float bit patterns, text budgets — is
  dumpable as canonical JSON, including for a screen a later stage refused, so an author debugging
  `MEDUI-E050` sees the box that failed rather than nothing. `docs/tools/manifest.json` is generated
  from the build's own tool registration — `add_executable`, `mdux_bake_artifact`, the parser each
  tool actually calls — so a tool cannot go undocumented by existing (#265).

`#19` has no open child left either.

### Two things closed along the way

- **An approved locale tag now has a grammar.** `isLocaleTag()` closes a hole `en/US`,
  `(locale-free)` and a kilobyte of text were all falling through, as a `constexpr` check in the
  artifact schema a generated screen's own `static_assert` enforces (#281).
- **The rendered-truth gate is asserted as a named step on the Windows leg**, matching the other
  three render legs, with the failure-diff image uploaded there too (#282).
- **`ccache` is BMI-aware for Clang modules**, closing the local-build corruption 0.7.0 warned about;
  `-DENABLE_CACHE=OFF` is no longer needed as a workaround (#280).
- **Release-branch topology is guarded mechanically** rather than by habit: a check enforced from a
  trusted workflow definition, run on every push to `master` or `develop` and once a day, catches a
  `master` that carries commits `develop` lacks before a release compounds the drift (#284).

### Known limits, stated because they are easy to mistake for defects

- **Verification is still internal consistency, not truth.** Unchanged since 0.7.0: the expectation
  and the frame come from one source, so no amount of checking shows the screen is the *right*
  screen.
- **No IEC 62304 §5.7 system claim.** This release supplies a complete component dictionary and a
  machine-readable contract; it does not supply the system, the requirements it would be tested
  against, or a representative environment.
- **`charsetRanges` is a portability difference from an implementation that does not carry them
  (#297).** The same `.medui` source would display a character on such an implementation that this
  one refuses. MEDUI-DEC-006 delegates the character sets themselves to the implementation, so this
  is not a contract violation — it is recorded in ADR-012 as the kind of divergence upstream should
  decide on, not papered over here.

---

## 0.7.0 — 3 September 2026

Rendered-truth verification (#16, all five children), and the text path it needed. A committed screen
is now rendered offscreen and checked against the artifact that produced it, on every automatic CI
event, across every approved locale.

**This release closes two of the three limits 0.6.0 published, and narrows the third.** That is the
shortest description of what changed: 0.6.0 shipped a compiler whose output nothing verified and
whose text nothing baked.

### Rendered-truth verification (#16, all five children)

- **The boundary** — ADR-014 fixes what a check is made of, what the verifier may take on trust, what
  `verification.json` may claim, and where its worth to an IEC 62304 §5.7 argument stops. It settles a
  contradiction between the epic and ADR-012 in ADR-012's favour, and for a reason the epic could not
  have known: the golden predicate's inputs are not in `package.json`, so the check the epic asked for
  was unwritable (#251).
- **The checks** — `mdux.verify`, four pure functions over a CPU framebuffer: `goldenBounds()`,
  `colorHash()`, `inkContainment()` and `localizedTextPresence()`. Governed, so they allocate nothing
  and throw nothing, and testable against a framebuffer a unit test painted itself (#252).
- **The driver** — `mdux-verify-ui --screen=generated/screen/<id> --locales=all`. It enumerates the
  complete obligation set before the first frame, renders once per approved locale (or once in an
  explicit locale-free scope), and separates a check that failed from a run that could not be made. A
  locale subset is refused: a verifier whose scope is an argument reports on whatever it was asked
  about, in a file that reads as though it reported on the screen (#253).
- **The artifact** — `verification.json`, a fourth committed file in the screen bundle, re-derived and
  byte-compared on all four toolchain legs. It records one outcome per obligation and no measurement:
  no found rectangle, no sampled colour, no path, no duration, because a byte-compared file holding
  one becomes a property of the driver that produced the frame rather than of its declared inputs
  (#254).
- **The CI gate and the failure diff** — `verify.screen.<id>`, registered beside the screen's own
  evidence test, asserted on the three render legs. A failing check writes a PNG of the frame with
  each failed obligation's expected rectangle in magenta and what was found in cyan, uploaded as a CI
  artifact (#255).

ADR-014 gained a fifth decision on the way. The committed screen's two golden nodes were a
`NumericDisplay` and a `SignalTrace`, both deferred by the runtime, so the gate would have been red on
the day it was added. They now paint the **field** they reserve — the node's whole rectangle in its
single colour token — while the reading inside it waits on #257 and #258. The rule is read off the
golden sidecar rather than invented: `collectGoldens()` already pairs each node's rectangle with its
token, and `goldenBounds()` reads that pairing as an equality, so a runtime painting nothing there was
disagreeing with the artifact its own compiler emitted.

### The text path, completed (#14, #15 follow-ons)

- **A baked text package** — `mdux-textbake` positions a run from a string and emits a per-locale
  package, so a screen carrying `t("STR-KEY")` compiles end to end (#235).
- **A drawn `Label`** — the governed runtime joins a compiled screen to a text package and the glyphs
  reach the display (#242).
- **An authenticated join** — a screen records the digests of the text packages it was compiled
  against; `TextBinding::create()` refuses one it was not, and `render()` refuses a binding another
  screen approved. Without it, a second individually-valid package could display wording the screen's
  review never approved (#244).
- **`ClockFormat` and `SystemEvent` closed** — an open format name can only be looked up, never
  measured, so a `Clock` could not have a text budget. Both are now closed sets fixed by the shared
  contract (#219).

### Platforms and CI

- **Apple Silicon macOS is a verified target** (ADR-013): upstream Clang 21.1.8, libc++, CMake 4.3.1
  and MoltenVK, pinned exactly. AppleClang, GCC on macOS and Intel hardware are rejected at configure
  time rather than tolerated (#241).
- **The Linux Clang leg runs on every pull request.** It earned its place immediately, catching a
  stack-frame guard violation and an install-tree standard-library mismatch that three green legs had
  missed (#246).
- **Four evidence legs, each with a Vulkan device.** Since the bake renders, a leg without one fails
  to build rather than producing a weaker artifact, so Linux/Clang and Windows/MSVC gained software
  rasterizers (#254).
- **`mdux-ml` emits `constexpr` model packages**, the same treatment shaders and screens already had
  (#271).
- **A lint that checks documents name CI mechanisms that actually run** (#249) — added after ADR-005
  was found asserting a lint that did not exist.

### Known limits, stated because they are easy to mistake for defects

- **Verification is internal consistency, not truth.** The expectation and the frame come from one
  source, so no amount of it can show that the screen is the right screen. ADR-014 records this as a
  constraint on the artifact's wording because no amount of checking removes it.
- **The reading inside a field is still deferred.** A green `verification.json` says the two
  safety-critical nodes occupy their declared rectangles in their declared tints. It says nothing
  about what they will display: the digits a template expands to and the excursion a waveform makes
  need a sample the runtime is not given (#257, #258).
- **Seven of eleven components are still undrawn.** `Image`, `VulkanViewport`, `Clock`,
  `StatusIndicator`, `Button`, `CriticalButton` and `TextInput` are visited, counted in
  `FrameStats::deferred`, and left alone (#17). This narrows 0.6.0's "the runtime draws a `Panel`"
  rather than closing it.
- **The gate is not asserted on Windows.** That leg runs `verify.screen.<id>` as an ordinary ctest,
  but no step fails on it, so a lost ICD there would show as a pass on that one check. ADR-007
  decision 6 records the reasoning; #282 asks whether to change it.
- **An approved locale tag has no grammar** in the artifact schema, so `en/US` is accepted today. The
  one consumer that could have been hurt by it is defended; the schema question is #281.
- **`ccache` corrupts local module builds** and its symptoms look like a host miscompilation. CI is
  unaffected — runners have no ccache — but a contributor building locally should configure with
  `-DENABLE_CACHE=OFF` until #280 is resolved.
- **No IEC 62304 §5.7 system claim.** This release supplies a mechanism such an argument could rest
  on; it does not supply the system, the requirements it would be tested against, or a representative
  environment. A verified screen is evidence about a screen.

---

## 0.6.0 — 23 August 2026

Wave 5: the `.medui` compiler, end to end. An authored screen becomes a committed artifact, becomes
`constexpr` C++, and reaches compared pixels.

### The compiler (#15, all twelve children)

- **The boundary and the artifacts** — ADR-011 fixes what a compiled screen is and is not; ADR-012
  fixes the three files a screen emits and which are committed (#190, amended by #203 to keep the
  compiled screen locale-free).
- **Diagnostics** — the shared `MEDUI-E` registry, in the envelope every MduX tool emits (#191).
- **The front end** — lexer, parser, AST and a fixture corpus of real files (#192); semantic
  analysis over the closed component dictionary, field value domains, theme tokens and locale-checked
  strings (#193).
- **Bounded layout** — integer-only resolution to absolute rectangles, with `Row` flattening and a
  synthesised background node (#194).
- **Text budgets** — every resolved box measured against the *widest approved translation*, not the
  authoring one (#195).
- **Golden references** — one entry per `@safety_critical` node and per explicitly positioned node,
  written as a sidecar (#196).
- **The canonical package and two C++ emitters** — a compiled screen as canonical JSON, and as a
  `.cppm` and `.hpp` carrying `static_assert(screen.validate().has_value())`, so a malformed screen
  is a build error rather than a startup failure (#197).
- **`mdux-meduic`** — the compiler driver and `mdux_compile_screen()`, with the first committed
  screen under `generated/screen/endoscope-monitor/`, byte-compared on both toolchain legs (#198).
- **The governed runtime** — a compiled screen becomes draw commands with no allocation, no parsing
  and work bounded by numbers known before the device runs (#199).
- **`mdux-medui-check`** — validates one file without a build, and names the two checks a file on its
  own cannot cover (#200).
- **The first end-to-end screen** — an authored `.medui` file drawn through Vulkan into an offscreen
  target and compared pixel by pixel under lavapipe (#201).

### Enforcement that had been asserted but not run (#11)

- `mdux-governed-lint` over governed source, and `governed.noThrow.symbolScan` over the emitted
  objects. ADR-005 had asserted a lint that did not exist while `src/text/Raster.cpp` — governed,
  shipped in 0.5.0 — contained `try` and three `catch` clauses. The rasteriser moved to the
  host-tools zone, and ADR-004 and ADR-005 were rewritten to describe only mechanisms CI runs (#116).
- A stack-safe PR and post-merge policy (#117).

### Also

- [`docs/release-process.md`](docs/release-process.md), the procedure for cutting a version —
  written before the version it is for.
- Dual licensing under EUPL-1.2.
- A file-header lint, after ten files were found in a documentation order `CONTRIBUTING.md` had
  retired twice (#223).
- SpecLab pinned to its first tagged release.

### Known limits, stated because they are easy to mistake for defects

- **No text package is baked**, so a screen carrying `t("STR-KEY")` cannot be compiled end to end
  ([#235](https://github.com/ambroise-leclerc/MduX/issues/235)). The committed screen is text-free
  and its safety-critical node is a `NumericDisplay`, the one traceable component with no text key.
- **The runtime draws a `Panel`**; every other component is visited, counted in
  `FrameStats::deferred`, and left undrawn. Text needs the package above; live-data components have
  no geometry until a frame exists (#17).
- **The golden sidecar has a static consumer, not a rendered one.** A test cross-checks it against
  the compiled screen; verifying it against a frame is #16, over content #17 teaches to draw.

---

## 0.5.0 — 9 August 2026

Wave 4: the font and text pipeline (#14). Static text bakes to positioned glyph runs per locale;
dynamic text gets a restricted charset table, and the compiler rejects a format that could escape it.
Hand-parsed TrueType, an integer-only rasteriser with coverage antialiasing, an atlas packer, and the
first committed font package.

## 0.4.0 — 4 August 2026

Wave 3: documentation architecture rebuilt from what the build produces (#10); the shader pipeline
and renderer slice, where MduX draws its first pixel from library code (#13); and zero-SOUP ML
inference with a fail-closed golden self-test and no heap in `predict`, verified three ways (#18).

## 0.3.0 — 1 August 2026

Wave 2: a clause-accurate regulatory corpus across five standards with per-clause indexes and JSON
Schemas (#8); governance types, a SOUP register and both Software Development File trees (#9); and
the evidence kernel — SHA-256, canonical JSON, bake reports and `mdux_bake_artifact()`, with
committed artifacts re-derived and byte-compared on both CI legs (#12).

## 0.2.0 — 27 July 2026

Wave 1: copyright remediation, including a purge of reproduced normative text from git history (#7);
and the trust-zone skeleton — `MduXCore`, which never receives Vulkan's include directories, with
link-graph verification at configure time (#11).
