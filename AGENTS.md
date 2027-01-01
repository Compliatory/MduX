# AGENTS.md

Guidance for coding agents, contributors, and maintainers working in this repository.

## 1. Project purpose and maturity

MduX is an **experimental, proof-of-concept** C++23-modules project exploring a pure-Vulkan
complement library for medical-device-oriented graphics/UI infrastructure. It is not a finished
product.

The repository also contains extensive medical-device regulatory reference material (ISO 14971,
ISO 13485, IEC 62304, IEC 62366). **This material documents intent and provides conceptual
scaffolding — it does not, by itself, establish product certification, production readiness, or
legal regulatory compliance.** Do not represent any change as certified, validated, or
production-ready based solely on the presence of this documentation.

## 2. Instruction scope and sources of truth

These root instructions apply to the whole repository unless a more specific nested `AGENTS.md`
exists closer to the files you are changing (none exists today).

When sources disagree, resolve the discrepancy using this precedence order:

1. Active build/CI configuration and the current implementation (`CMakeLists.txt`,
   `CMakePresets.json`, `.github/workflows/`, `include/`, `src/`).
2. Tests (`tests/`).
3. Current ADRs and contributor documentation (`docs/adr/`, `CONTRIBUTING.md`, `README.md`).
4. Historical or reference material (regulatory framework documents under `docs/`,
   `software_development_file/templates/`).

**Do not invent an answer to resolve a contradiction.** If sources conflict in a way that affects
your task, state the contradiction explicitly and ask, or clearly flag the assumption you are
making and why.

Two documents are now the fastest way to resolve a question about current state, and both are
checked against the build rather than written from memory:
[`docs/architecture.md`](docs/architecture.md) for what exists and what is planned, and
[`docs/getting-started.md`](docs/getting-started.md) for supported build and consumption surfaces.

The `README.md` contradiction previously recorded here — an "Implementation Status" table
advertising risk-management and quality-management frameworks with `risk::`, `qms::` and
`lifecycle::` namespaces that do not exist — was fixed by issue `#111`. No such code exists, and
the README now says so rather than claiming otherwise above the table.

### The TrustSC parity programme

MduX has a Rust sibling, [TrustSC](https://github.com/ambroise-leclerc/TrustSC), targeting the same
problem (a medical-device UI SDK with IEC 62304 Class B/C compliance modelling built in) with a more
coherent architecture. MduX is being deliberately steered toward structural parity with it. The full
roadmap is tracked as GitHub epics `#7`-`#19` on `ambroise-leclerc/MduX`, each with child issues.
Three decisions from that programme apply repository-wide:

1. **The HTML/CSS UI story is gone.** `UiFileWatcher`, `MedicalUiContent`, `MedicalUiConfig`,
   `MedicalUiRenderer`, `RenderStatistics` and `VulkanContext` were deleted by issue `#127`. What
   replaces them is `mdux.draw` (a governed description of a frame) plus `mdux.render.vulkan` (the
   adapter that renders it); `.medui` (issue `#15`) will generate the former. Do not reintroduce
   HTML/CSS parsing.
2. **The trust-zone split has landed**: `MduXCore` is a governed target that never receives
   Vulkan's include directories, so `#include <vulkan/vulkan.h>` in governed code is a link-graph
   error `mdux_verify_trust_zones()` reports at configure time (issue `#11`).
3. **Reproduced normative standard text is gone**, from `docs/` and from git history (issue `#7`,
   closed) — see `regulatory-citations` in § 7 and [ADR-006](docs/adr/ADR-006-no-reproduction-of-normative-standard-text.md).
   Do not add new material that reproduces or closely paraphrases a standard's wording.
   `mdux-docs-lint` enforces this in CI.
4. **Evidence is baked and committed** (issue `#12`, closed). Artifacts live under `generated/` —
   see the `evidence-pipeline` skill's own status line for the current count and kinds rather than
   a second copy of it here, which is exactly the number this sentence used to restate and go
   stale by. A normal build never writes into
   the source tree — `mdux-bake-update` is the only path that does, run deliberately by an author
   who commits the diff. CI asserts byte-identity on every toolchain leg that runs the evidence
   label.
5. **Zero-SOUP ML inference has landed** (issue `#18`, closed). `mdux.ml.kernels` is imported by
   both the device runtime and the host baker, and `Classifier1D::create()` fails closed on a
   digest or golden-vector mismatch. See [ADR-008](docs/adr/ADR-008-zero-soup-ml-inference.md).

Waves 1 to 4 of that roadmap have shipped (v0.2.0, v0.3.0, v0.4.0, v0.5.0). Wave 4 was the font
and text pipeline (`#14`), closed by `#162`. Wave 5 is the `.medui` compiler (`#15`), and all
twelve of its children have landed: a screen goes from source to a bounded, budgeted,
golden-annotated set of rectangles, to a committed byte-compared artifact, to `constexpr` C++, to
draw commands recorded without allocating, to a pixel compared under lavapipe. What the wave leaves
behind is component content rather than path: a baked text package now lets the governed runtime
draw a `Label`; `#257` has since given a `SignalTrace` its waveform, expanded on the device from a
caller-owned ring buffer into the screen's pre-sized vertex budget; and `#258` has given a
`NumericDisplay` its digits and a `Clock` its time, which needed an amendment to
[ADR-010](docs/adr/ADR-010-no-on-device-text-shaping.md) decision 4 - read it before touching
`mdux.medui.reading`; Its node holds the compiled pattern, and a reading written in any other shape is refused. `#259` has given a `StatusIndicator` its state, drawn from a list the compiler
closed, with an index outside that list refused rather than drawn blank; `#260` has given a
`TextInput` its value and caret on a fixed-pitch grid, which extended ADR-010 decision 4 a second
time - read that amendment before touching `mdux.medui.field`; and `#261` has given `Button` and
`CriticalButton` a face, a label over it, and `resolvePress()`, which turns a surface coordinate into
the control under it, the requirement that control is traced to, and an action from the set `#219`
closed. That closes `#17`: every component in the dictionary now draws. `#399` has since added closed
interaction-state and data-quality sets, selected by the host through `StateBinding` and drawn over a
node; read [ADR-031](docs/adr/ADR-031-interaction-and-data-quality-states.md) before touching them -
staleness is the host's decision. `#455` made every state reachable from a scenario step and checked it:
`mdux-verify-ui` renders a node x state matrix and each screen bundle commits `states.json`.
`#445` has since made every screen that draws text declare its contrast minima, checked per approved
theme by the compiler and on the rendered frame by the verifier; read
[ADR-033](docs/adr/ADR-033-declared-text-contrast-minima.md) before changing a text colour, a ground or
a recipe's `[contrast]` table. `MDUX-X002` ([ADR-034](docs/adr/ADR-034-colour-is-never-the-only-carrier-of-a-state.md)) likewise refuses two
states of different colours that draw the same text.
`#539` lets a screen require every bound value to state its data quality (`[dataQuality]`, ADR-063): such a screen
refuses a render with an unstated one, and every component declares its applicability in `grammar.json`; read
[ADR-063](docs/adr/ADR-063-stated-data-quality.md) before adding a component that shows a bound value.
`#437` lets a screen declare the values every frame must bind (`[snapshot] required = true`): the package then carries
`requiredSlots`, derived by `slotKindOf()` and held to `hasQuality()` by a test, so a component that starts to show a bound
value reaches both. On such a screen `render()` draws only from a `FrameSnapshot` joined over the bindings it is given: each
typed binding is stamped by the host (`stampedWith()`, a view of the host's `SnapshotStamp`), and an absent, mixed, stale or
partial snapshot draws nothing. A new binding that carries a required value joins `FrameValues` and `join()`. The verifier
holds the rule off in its own copy. `infusion-device` declares it: `InfusionApp` settles one snapshot a frame (`settle()`,
`captured()`), `PanelHost::record()` joins it, and `mdux-preview` previews such a screen from its fixture as one snapshot.
The replay of a panel scenario binds one per `advance` (`SettledFrames`, #643; `quantity-panel` declares the table), so every
`advance` on such a screen needs every required value bound; the endoscope monitor's replay and window do the same over
`recordMonitorFrame()`, and `EcgClassifierExample` joins one over its own `ecg-panel`. Read [ADR-094](docs/adr/ADR-094-frame-snapshot-identity-and-the-frame-boundary.md) before touching it.
`#447` has since added `Paragraph` and `Divider`, both local extensions. Line breaks and truncation are
decided by `mdux-textbake`, never on the device, and a run it shortened is marked in its text package and
refused (`MDUX-X003`) everywhere but a non-critical `Paragraph` that authored the truncation; read
[ADR-035](docs/adr/ADR-035-paragraph-divider-and-build-time-truncation.md) before touching either.
`#448` has added `Icon`, a local extension drawn as solid rectangles from a baked symbol package; the
geometry is copied into the compiled screen, so the device reads no icon package; read
[ADR-036](docs/adr/ADR-036-icons-over-a-baked-symbol-package.md) before touching it.
`#451` has since given `mdux-textbake` NFC normalisation and `GPOS` mark positioning, with marks baked
under a font recipe's `[marks]` and kept out of the restricted charset; read
[ADR-039](docs/adr/ADR-039-mark-positioning-and-normalisation.md) before touching either.
`#551` has since applied `ccmp` and `locl` in the baker, over `GSUB` types 1, 2, 4-7, refusing what is outside that
list when a string reaches it; a font package holds a substituted glyph with no code point as a glyph-keyed record,
baked for its `[subset]` and `[shaping]` texts; read
[ADR-065](docs/adr/ADR-065-glyph-substitution-and-glyph-keyed-font-packages.md) before touching `mdux.tools.gsub`.
`#559` has since generated `docs/i18n/locales.json`, each locale's approval evidence with its gaps, and refuses a
recipe or package naming a locale it does not admit. No locale is `approved`: the four are admitted on ADR-010's
terms. A change to a committed font or text package needs `generate_locale_registry.py` run again; read
[ADR-066](docs/adr/ADR-066-locale-registry-and-admission.md) before adding a locale.
`#558` has added the translation workflow: `tools/i18n/exchange.py` (XLIFF 2.0 export and import, approval records),
a pseudo-locale test per screen (`verify.screen.<id>.pseudo`, en-US accented and lengthened by 1.3, so a new box needs
that slack), `mdux-medui-check --translations` (`MDUX-X035`, `MDUX-X036`, glossaries under `docs/i18n/glossary/`) and a
review catalogue. A changed or re-baked package withdraws an approval record and fails `Lint`; never write one for a
review nobody made. Read [ADR-067](docs/adr/ADR-067-translation-exchange-approval-and-pseudo-locale.md) first.
`#452` has added typography roles (`typography:` on `Label`, `NumericDisplay` and `Clock`, a local extension) over
one baked font per size and weight, and multi-page atlases; a screen's fonts are stacked into one coverage sheet and a
run records the font that positioned it; read
[ADR-040](docs/adr/ADR-040-typography-roles-and-multi-page-atlases.md) before touching any of them.
`#453` has since subset every product atlas to what its strings and declared dynamic ranges need, so a
changed string re-bakes the font; read
[ADR-041](docs/adr/ADR-041-static-text-is-subset-at-bake-time.md) before touching a `[subset]` table.
`#449` has added `Checkbox`, `Switch`, `RadioGroup`, `SegmentedControl` and `ToggleButton`, local
extensions whose values the host binds: a value outside the set is refused and an unbound control shows no
mark, which is not "off"; read [ADR-037](docs/adr/ADR-037-binary-and-exclusive-choice.md) before touching them.
`#450` has added `Slider`, `Stepper` and `RangeSlider`, local extensions over fixed-point values and a baked
unit table with one unit per quantity: a value off its grid is refused and the unit is part of the number;
read [ADR-038](docs/adr/ADR-038-range-controls-over-a-baked-unit-table.md) before touching them or adding a unit.
`#454` has since let a font recipe chain fallback faces, resolved per glyph by `mdux-textbake` inside one package -
the runtime has no fallback and the script repertoire is unchanged; read
[ADR-042](docs/adr/ADR-042-font-fallback-chains-resolved-at-bake-time.md) before touching a `[fallback]` table.
`#496` has since made dynamic values follow the locale - number formats, `Time12` and named dates, units from
the table in numeric templates, and `Message` with plural, variant and number slots - all as selection among
shapes the baker measured; the device formats nothing. Read
[ADR-051](docs/adr/ADR-051-locale-aware-dynamic-values.md) before touching them.
`#498` has since given `mdux-textbake` the Unicode Bidirectional Algorithm and left-to-right isolation of values and
units, with the paragraph direction declared by the locale; no right-to-left locale is approved. Read
[ADR-052](docs/adr/ADR-052-bidirectional-text-resolved-at-bake-time.md) before touching `mdux.tools.bidi`.
`#497` has since fixed one form for entered text - NFC with no combining mark, composed on the device over generated
tables by `mdux.medui.compose` - and designed governed entry for every script tier, implemented for Tier 1 only; read
[ADR-053](docs/adr/ADR-053-governed-text-entry-across-scripts.md) before touching `FieldEditor` or adding a script.
`#488` has added `TextArea`, `mask`, `Keyboard` and `NumericKeypad`, local extensions: nothing wraps, a key types
into its one compiled target, and `mdux-kbdbake` bakes each locale's layout, which the compiled screen copies; read
[ADR-054](docs/adr/ADR-054-text-entry-components.md) before touching them or adding a layout.
`#489` has added `DatePicker`, `TimePicker` and `Calendar`, local extensions: proleptic Gregorian only, field order and
first day of week baked per locale, and a step that carries, wraps or clamps nothing; read
[ADR-055](docs/adr/ADR-055-date-and-time-entry.md) before touching them or adding a calendar.
`#547` has added `PatientBanner` and the `@patient_data` screen annotation, a local extension: a marked screen needs
one banner, nothing may share its pixels, a value is shown whole or refused, and one that is unbound or not `Valid`
shows none; the field set is not clinically reviewed. Read
[ADR-082](docs/adr/ADR-082-patient-identity-banner.md) before touching it.
`#548` has added `ScreenLock`, a local extension: while locked nothing resolves, a `CriticalButton` included. The
host holds the state and passes it to `render()` and every input entry point, a screen with a lock and nothing saying it
is open being locked; no input call or gesture context may default the lock, since a frame's lock cannot be inferred
from its child (`LockBinding::unbound()` where there is none); give `LockGate` (`mdux.medui.lock`) each event first. Nothing may cover a lock. Read
[ADR-083](docs/adr/ADR-083-screen-lock-and-cleaning-mode.md) before touching it or adding an input entry point.
`#549` has added `RegionSelector`, a local extension: a baked picture with a closed set of named, traced regions that
never overlap and are never mirrored, so a side stays that side in a right-to-left screen. It draws and answers only
over the picture it approved, so every input entry point takes the `ImageBinding`. Read
[ADR-084](docs/adr/ADR-084-region-selector-over-a-baked-image.md) before touching it or `regionArea()`.
`#552` has given `mdux-textbake` pair kerning from `GPOS` or the legacy `kern` table (one source per font, a disagreement
refused unless the recipe's `[kerning] source` decides), `GDEF` mark filtering sets and the lookup flags, `MarkToLigature`
and a `Cursive` reader for `curs`; the report states where every pair came from. Read
[ADR-086](docs/adr/ADR-086-kerning-mark-filtering-and-cursive-attachment-in-the-baker.md) before touching `mdux.tools.gpos` or a
font recipe's `[kerning]` table; a re-bake of a font package changes its text packages.
`#553` has since let the baker read CFF and CFF2 outlines (`mdux.tools.cff`): Type 2 charstrings flattened in integers, every
bound declared, a CFF2 font baked at its default instance only, and anything outside the closed operator set refused
(`TXT058`-`TXT060`); no real CFF face is committed. Read [ADR-087](docs/adr/ADR-087-cff-and-cff2-outlines-in-the-baker.md)
before touching `mdux.tools.cff`.
`#554` has given `mdux-textbake` Arabic joining and Hebrew points for a right-to-left locale: forms from the pinned
`ArabicShaping.txt` (`mdux.tools.joining`), shaped in logical order and then ordered, `liga` for Arabic only, no kerning of
Arabic or Hebrew, `rtlm` not applied, and what it cannot draw refused (`TXT026`, `TXT031`, `TXT061`). `ar-SA` is admitted
as a candidate in `docs/i18n/locales.toml` and approved by nobody; its fixtures are not clinical wording and the verifier's
refusal check on the left-to-right arrangement is not implemented. Read
[ADR-088](docs/adr/ADR-088-arabic-joining-hebrew-points-and-the-first-right-to-left-locale.md) before touching
`mdux.tools.joining`, a right-to-left font recipe or the `ar-SA` packages.
`#555` has given `mdux-textbake` UAX #14 (`mdux.tools.linebreak`, generated from the pinned `LineBreak.txt`,
`EastAsianWidth.txt` and `emoji-data.txt`, run against every case of `LineBreakTest.txt`), selected only by a string
holding an East Asian character, so every Latin, Greek, Cyrillic, Hebrew and Arabic package keeps its bytes; strict line
start and end prohibitions, no boundary inside a value and its unit, and truncation of such text refused. **Tier 3 is not
delivered**: no CJK font, locale or minimum Han cap height exists, `TXT026` still refuses Han, Kana and Hangul, and
`MDUX-X016` still refuses a script with no recorded figure. Read
[ADR-089](docs/adr/ADR-089-line-breaking-with-uax-14-and-the-east-asian-prohibitions.md) before touching it.
`#556` has given `mdux-textbake` Devanagari clustering, reordering and the D2 feature sequence (`mdux.tools.indic`, generated from
the pinned `IndicSyllabicCategory.txt` and `IndicPositionalCategory.txt`), Thai mark stacking, and Thai breaks at committed
offsets only (`mdux.tools.thaibreak`, a recipe `[breaks]` table; a Thai string with no list is refused), all selected only by
text holding those scripts, so every committed package keeps its bytes. **Tier 4 is not delivered**: no registered font draws
either script, no locale, native-reader review or cap-height figure exists, `TXT026` still refuses both and `MDUX-X016` still
refuses a script with no figure; the tests use synthetic fonts. Read
[ADR-090](docs/adr/ADR-090-devanagari-shaping-thai-mark-stacking-and-baked-thai-break-opportunities.md) before touching any of it.
`#550` has added role-gated controls: `@roles(...)` on a leaf control, compiled once per role of a closed set so a gated node is
absent from the other roles' packages and its slot stays empty. The host states the role through `LockBinding::operatingAs()`;
a role variant takes nothing while none, or another, is stated, and no role is ever assumed. Read
[ADR-085](docs/adr/ADR-085-role-gated-controls.md) before touching `roleVariant()`, `roleRefused()` or what may be gated.
`#531` has added motion: a page `transition` on `Table`, `List` and `OptionList` and a `period` on
`ActivityIndicator`, local extensions advanced only from injected time, with reduced motion as a host setting and
nothing activatable while a transition runs, so no transition may be declared where a `CriticalButton` can be on
screen (`MDUX-X037`); read
[ADR-058](docs/adr/ADR-058-fixed-step-animation-over-injected-time.md) before animating anything.
`#529` has begun A7: a product recipe names a closed set of screens and `mdux-meduic` bakes their navigation graph,
which `mdux.medui.navigation` follows and nothing else; read
[ADR-059](docs/adr/ADR-059-screens-layers-and-navigation.md) before adding a `navigate:` or a screen. It also has modal
layers (a screen drawn over another, which D2's dialog is placed in) and screen pagers turned by a host-bound index;
ADR-060 adds the swipe and the keyboard confinement under a layer.
`#530` has added A8: a screen may declare `focus_order:` and `initial_focus:`, `KeyboardOperator` works from keys, a rotary
encoder and directions over compiled neighbour tables, a layer confines the focus, and a value adjusted without a pointer
is staged until a second activation; date controls, on-screen keys and table rows stay pointer-only. Read
[ADR-060](docs/adr/ADR-060-focus-order-and-non-pointer-activation.md) before adding a focusable kind.
`#534` has added `Menu`, a local extension: items and `screen(...)` targets, index for index, each target an edge of
the compiled graph (`MDUX-X042` otherwise), paged and never scrolled. Read
[ADR-071](docs/adr/ADR-071-menus-over-the-navigation-graph.md) before touching it.
It has since added `Drawer`, a local extension at the `Start` or `End` edge of an `Overlay`: the host opens it, the
compiler decides what it may cover, and while open only it and a `CriticalButton` answer. Read
[ADR-072](docs/adr/ADR-072-drawers-at-a-logical-edge.md) before touching it.
`#535` has added `Wizard` and `Checklist`, local extensions: the host decides which steps are complete, `wizardStep()`
is the one rule that moves (forward only past complete steps), and nothing else may move a wizard. Read
[ADR-073](docs/adr/ADR-073-guided-flows.md) before touching them.
`#543` has added `SweepWaveform`, a local extension separate from `SignalTrace`: timed samples written behind an erase
bar over a grid drawn only from a complete calibration and the panel pitch, with freeze said in a word and an outline.
Nothing may cover, hide or mirror it. Read [ADR-078](docs/adr/ADR-078-clinical-waveforms.md) before touching it.
`#544` has added `TrendChart`, a local extension and a fourth chart kind: a time axis ending at the instant the host
states, bound by its own `TrendBinding`. Only measured samples at most `max_interval` apart are joined, anything
outside the span refuses the frame, and time never mirrors. Read [ADR-079](docs/adr/ADR-079-trend-charts.md) first.
`#545` has added `Timer`, `Countdown` and `Stopwatch`, local extensions over two fixed duration formats: the host binds
a duration, whether it is elapsed or remaining and its run state; the device keeps no time. A value past its format
refuses the frame, and a countdown is zero exactly when expired. Read
[ADR-080](docs/adr/ADR-080-time-critical-displays.md) before touching them.
`#546` has added `DeviceStatus`, a local extension: one index selects a state's symbol, word and tint, and two states
never differ by tint alone. A status that is unbound or not `Valid` shows an empty face, never a state, so a stale one
is never read as healthy. Read [ADR-081](docs/adr/ADR-081-device-status.md) before touching it.
`#533` has added `Dialog` and `MessageBox`, local extensions: a closed set of answers, one dialog a screen, only as a
modal layer, closed by its answer; `Cancel` from the keyboard answers only a set that has it, and nothing beneath is
dimmed. Read [ADR-061](docs/adr/ADR-061-modal-dialogs.md) before touching them or `dialog_buttons`.
`#537` has added `AlarmBanner` and `AlarmList`, local extensions: the host reports each alarm's priority, message
and acknowledged state in the order shown, flashing follows injected time and reduced motion does not stop it,
nothing may cover an alarm region (`MDUX-X034`), and `AcknowledgeAlarm`/`PauseAudio` are events the host acts on.
`AlarmPriority` in `mdux.medui.schema` is the one closed set (E2 reuses it). No conformity to IEC 60601-1-8 is
claimed. Read [ADR-062](docs/adr/ADR-062-alarm-presentation.md) before touching them.
`#538` has added `ParameterTile`, a local extension: one node for a parameter's label, value with its unit, limits
and alarm state, solved from its rectangle. The host binds all of it, nothing derives the alarm from the value, and an
alarm is never drawn without its word. Read [ADR-064](docs/adr/ADR-064-parameter-tile.md) before touching it.
`#561` has given the draw budget one cost function, `mdux.medui.cost`: `mdux-meduic` refuses a recipe budget below a
screen's worst case (`MDUX-X038`) and the emitted screen asserts the same. A painter that records a new primitive adds
its term there and its fullest slot to `tests/verify_ui/CostTests.cpp`; read
[ADR-068](docs/adr/ADR-068-declared-worst-case-draw-cost.md) first.
`#561` has also closed the AC-03 and most of the AC-10 shortfalls of the inventory: every component is costed (`check_component_inventory.py`
holds a met AC-03 to `mdux.medui.cost` and its test), the choice and range panels replay committed scenarios, a bound reading, clock and
waveform are compared on the pixels, and `noheap` cases draw the container backgrounds, bound images and a streaming viewport. **No component is
`admitted`**: the pinned corpus's `BINDING`, `PRESENTATION` and `PIXELS` profiles are not claimed - MduX has no presentation declaration or snapshot
envelope to run their vectors against - and `docs/parity/behavior-matrix.md` records what stops each family; a local extension is never
admitted (ADR-027 D4), so `Divider` cannot be the first. Read that section before claiming a profile.
`#532` has added `Card`, `Tabs` and `Pager`, local extensions (`Panel` stays the synthesised background node): the host
binds the page shown, a hidden page takes nothing, one switcher a screen, and nothing safety-critical, measured or
alarmed may be hidden (`MDUX-X039`). Read [ADR-070](docs/adr/ADR-070-grouping-containers.md) before touching them or
`mayBeHidden()`.
`#536` has added `Toast`, a local extension: a closed set of notices over a bounded, caller-owned queue that drops the
newest and counts it, timed from injected time only. It carries no safety information (`MDUX-X044`), takes no input
and lies only over static content. Read [ADR-074](docs/adr/ADR-074-transient-notices-restricted-to-non-safety-information.md)
before touching it.
`#540` has added `ConfirmAction`, a local extension: a critical action taking two presses, a hold or a slide. A press on
it carries no event; only `ConfirmGate` (`mdux.medui.confirm`) yields its `ActionTrace`, and every doubt cancels, so
give the gate the host's input, time and focus loss. Read [ADR-075](docs/adr/ADR-075-confirmed-actions.md) before
touching it or `isCriticalControl()`.
`#541` has added `QuantityInput`, a local extension: a dose, rate or volume typed on its keypad in fixed point, read
back with its unit, then confirmed. Only `QuantityEntry` (`mdux.medui.quantity`) yields a value, nothing is rounded or
clamped, and every doubt cancels, so give it the host's input, time, focus loss and values in force. Read
[ADR-076](docs/adr/ADR-076-bounded-quantity-entry.md) before touching it.
`#542` has added `LimitEditor`, a local extension: a low and a high alarm limit on one grid, one edited at a time and
confirmed. An inverted or equal pair and an edit that would cross the other limit are refused, never pushed, and only
`LimitEntry` (`mdux.medui.limits`) yields a value. Read [ADR-077](docs/adr/ADR-077-paired-alarm-limits.md) first.
`#557` has made the locale in force one thing: `LocaleBinding` joins the screen's whole approved set, `render()` takes it,
`select()` moves an index without allocating, and an out-of-set index, a foreign or substituted package, a partial set,
members over different fonts or a right-to-left locale on the left-to-right arrangement is refused with no fallback. A switch
ends every gesture (gates compare a `LocaleKey` through `LockBinding::speaking()`; `PanelHost` cancels `PressLatch` and
`FieldEditor`), and a scenario selects with `locale <tag>`. Read
[ADR-091](docs/adr/ADR-091-runtime-locale-selection-over-the-approved-set.md) before touching it or adding an input entry point.
`#560` has made the component gallery a coverage matrix: `docs/medui/gallery-matrix.json` (and its index) is generated by
`tools/docs-lint/generate_gallery_matrix.py` from the committed `gallery-*` bundles, one cell per component x state x theme x
approved locale x layout direction, `verified`, `not-applicable` with its reason, or `missing`; the Lint step fails on a stale file and
on any `missing` cell, so a new component, state, theme or approved locale must be rendered by the gallery before it lands.
Every screen bundle now commits `appearances.json` (each theme and both directions, per locale: the outcomes held, a digest of
them and the run's verdict), which `mdux-verify-bake` writes at the cost of eight times the renders. AC-11 `met` rests on
the matrix and `check_component_inventory.py` refuses it without. `tools/gallery/catalogue.py` renders the review catalogue
(commit and digests in `provenance.json`); it is never an input to verification and nothing publishes it. This is review
evidence, not a usability validation or any certification. Read
[ADR-092](docs/adr/ADR-092-gallery-coverage-matrix-and-review-catalogue.md) before touching either.
`#562` has added the illustrative infusion controller, a second reference product: nine `.medui` screens (a frame, seven pages and a
drug dialog), `recipes/product/infusion-controller.toml`, one face and unit table of its own and four **unreviewed** Tier 1 text packages.
It is fictional and carries no clinical intent. Its host, `examples/support/InfusionApp.hpp` run by `InfusionControllerExample`, binds
values and carries events and **draws nothing**: `tests/examples/check_host_draws_nothing.py` refuses a draw primitive in it, so what a
component lacks is a finding in `docs/medui/infusion-controller-sufficiency.md`, never a host drawing. Tier 2 to 4 script locales are not
delivered (no approved locale, no font, refusals by `TXT026`/`MDUX-X016`). Read
[ADR-093](docs/adr/ADR-093-illustrative-infusion-controller-reference-product.md) before touching the product or its host.
`#499` has given every compiled screen a right-to-left arrangement the host selects with `ScreenPackage::variant()`:
slots are reflected at build time and only the closed set in `mirrorsContent()` mirrors inside them - a waveform, an image,
a range or a keypad never does; read [ADR-056](docs/adr/ADR-056-right-to-left-layout-variant.md) before adding a component.
`#486` has added `Dropdown`, `WheelPicker` and `OptionList`, local extensions over a closed list shown page by
page: an open list takes every press but a `CriticalButton`'s, and the compiler decides what it may cover; read
[ADR-043](docs/adr/ADR-043-selection-from-a-closed-list.md) before touching them or `layerMayCover()`.
`#487` has added `IconButton`, `ButtonGroup` and `repeat:` on `Button`, `IconButton` and `Stepper`, local
extensions: a symbol never identifies a control alone, and a held control repeats only where declared, over
injected time, never on a safety control; read
[ADR-044](docs/adr/ADR-044-button-families-and-hold-to-repeat.md) before touching them or `HeldRepeat`.
`#490` has added `ProgressBar`, `Bar`, `ArcGauge`, `Scale` and `ActivityIndicator`, local extensions over
fixed-point values: a value outside the range is refused, no value draws no fill, and a zone band annotates the
range without recolouring anything; read [ADR-045](docs/adr/ADR-045-scalar-indicators-and-zone-bands.md) first.
`#491` has added `LineChart`, `BarChart` and `ScatterChart`, local extensions whose axes are measured at build
time: a gap is never bridged, only a finite y is saturated at the rail, and series differ by marker or bar pattern
as well as colour; read [ADR-046](docs/adr/ADR-046-charts-with-build-measured-axes.md) first.
`#492` has added `Table` and `List`, local extensions that are paged and never scrolled: rows above `max_rows`
and a page past either end are refused, an unbound table draws nothing, and data quality is per cell; read
[ADR-047](docs/adr/ADR-047-paged-tables-and-lists-with-per-cell-data-quality.md) first.
`#493` has added `QrCode` and `Barcode`, local extensions encoded by the compiler and drawn dark on light in
every theme; `mdux-verify-ui` decodes the rendered frame, and the device holds no encoder; read
[ADR-048](docs/adr/ADR-048-machine-readable-marks-from-build-time-encoding.md) first.
`#494` has made every screen with something to press declare its panel's pixel pitch (`[panel]`) and a touch
profile (`[touch]`), and refuses a target below the profile's size or spacing in millimetres (`MDUX-X015`). The
figures are provisional. A new actionable component must be added to `touchTargets()`; read
[ADR-049](docs/adr/ADR-049-touch-target-minima-in-physical-units.md) before touching either.
`#495` has likewise made every screen that draws text declare a viewing distance (`[viewing]`) beside its panel,
and refuses a cap height below its script's minimum at that distance (`MDUX-X016`); a script with no recorded
figure is refused. Read [ADR-050](docs/adr/ADR-050-minimum-text-size-at-a-declared-viewing-distance.md).

Treat any AGENTS.md section below that describes current architecture as authoritative for *today's
code*; treat this subsection as the direction that code is moving in.

## 3. Verified architecture summary

**Module layout** (C++23 `import`/`export` modules, verified against `CMakeLists.txt`):

| Module | Interface | Implementation |
|---|---|---|
| `mdux` (facade: version, compliance, Vulkan capability) | `include/mdux/mdux.cppm` | `src/mdux.cpp` |
| `mdux.core.result`, `mdux.core.units` | `include/mdux/core/` | header-only |
| `mdux.evidence.digest`, `.json`, `.report` | `include/mdux/evidence/` | `src/evidence/` |
| `mdux.governance`, `mdux.governance.compliance` | `include/mdux/governance/` | `src/governance/` |
| `mdux.shader.schema` (governed) | `include/mdux/shader/Schema.cppm` | `src/shader/Schema.cpp` |
| `mdux.image.schema` (governed) | `include/mdux/image/Schema.cppm` | `src/image/Schema.cpp` |
| `mdux.theme.schema` (governed) | `include/mdux/theme/Schema.cppm` | `src/theme/Schema.cpp` |
| `mdux.icon.schema` (governed) | `include/mdux/icon/Schema.cppm` | `src/icon/Schema.cpp` |
| `mdux.ml.schema` (governed) | `include/mdux/ml/Schema.cppm` | header-only |
| `mdux.ml.kernels` (governed) | `include/mdux/ml/Kernels.cppm` | `src/ml/Kernels.cpp` |
| `mdux.ml.runtime` (governed) | `include/mdux/ml/Runtime.cppm` | `src/ml/Runtime.cpp` |
| `mdux.draw` (governed) | `include/mdux/draw/Draw.cppm` | `src/draw/Draw.cpp` |
| `mdux.medui.schema` (governed) | `include/mdux/medui/Schema.cppm` | header-only |
| `mdux.medui.motion` (governed) | `include/mdux/medui/Motion.cppm` | header-only |
| `mdux.medui.cost` (governed) | `include/mdux/medui/Cost.cppm` | header-only |
| `mdux.medui.notice` (governed) | `include/mdux/medui/Notice.cppm` | header-only |
| `mdux.medui.snapshot` (governed) | `include/mdux/medui/Snapshot.cppm` | header-only |
| `mdux.medui.confirm` (governed) | `include/mdux/medui/Confirm.cppm` | header-only |
| `mdux.medui.quantity` (governed) | `include/mdux/medui/Quantity.cppm` | header-only |
| `mdux.medui.limits` (governed) | `include/mdux/medui/Limits.cppm` | header-only |
| `mdux.medui.lock` (governed) | `include/mdux/medui/Lock.cppm` | header-only |
| `mdux.medui.screen` (governed) | `include/mdux/medui/Screen.cppm` | `src/medui/Screen.cpp` |
| `mdux.medui.reading` (governed) | `include/mdux/medui/Reading.cppm` | `src/medui/Reading.cpp` |
| `mdux.medui.trace` (governed) | `include/mdux/medui/Trace.cppm` | `src/medui/Trace.cpp` |
| `mdux.medui.sweep` (governed) | `include/mdux/medui/Sweep.cppm` | `src/medui/Sweep.cpp` |
| `mdux.medui.navigation` (governed) | `include/mdux/medui/Navigation.cppm` | `src/medui/Navigation.cpp` |
| `mdux.medui.compose` (governed) | `include/mdux/medui/Compose.cppm` | header-only |
| `mdux.medui.field` (governed) | `include/mdux/medui/Field.cppm` | `src/medui/Field.cpp` |
| `mdux.verify` (governed) | `include/mdux/verify/Verify.cppm` | `src/verify/Verify.cpp` |
| `mdux.render.vulkan`, `mdux.render.offscreen` (adapter) | `include/mdux/render/` | `src/render/` |
| `mdux.vulkansc.memory` | `include/mdux/vulkansc/MemoryPoolManager.cppm` | `src/vulkansc/MemoryPoolManager.cpp` |
| `mdux.vulkansc.objects` (imports `mdux.vulkansc.memory`) | `include/mdux/vulkansc/DeviceObjectManager.cppm` | `src/vulkansc/DeviceObjectManager.cpp` |

Interfaces are declared under `FILE_SET CXX_MODULES` and implementations as plain `PRIVATE`
sources. Note the split: the governed modules belong to `MduXCore` and the adapter ones to `MduX`.
Not every interface has an implementation file - `mdux.core.result` and `mdux.core.units` are
header-only - and `src/governance/Justification.cpp` and `Program.cpp` implement parts of
`mdux.governance` without interfaces of their own.

**Vulkan boundary / caller-owned resources**: `mdux::render::VulkanRenderContext`
(`include/mdux/render/VulkanRenderer.cppm`) is populated by the caller — `VkDevice`,
`VkPhysicalDevice`, `VkRenderPass` and a `VkQueue` are all supplied by the host application, and
every member is initialised so a partially-filled context fails validation rather than faulting.
`mdux::render::UiRenderer` creates and owns its *own* Vulkan resources (shader modules, descriptor
set layout and pool, pipeline layout, pipeline, the two frame buffers and a default atlas) from
that context; it does not create a device, instance, or swapchain.

**Vulkan SC module**: `mdux.vulkansc.memory` and `mdux.vulkansc.objects` implement static
memory-pool and device-lifetime-object management patterns required by Vulkan SC (memory/objects
that cannot be freed until device destruction). These are independent of the `mdux` UI module and
carry their own `Compliance:` header lines and `@compliance` annotations referencing IEC 62304
Class C / ISO 14971.

**Windowing-dependency policy**: the `MduX` library target itself has no windowing dependency.
GLFW is linked only into the examples that open a window (`VulkanSCTriangleExample`,
`MedicalScreenMonitorExample` and `ComponentGalleryExample`; `InfusionControllerExample` links it only for the shared headless
Vulkan boot helper and opens no window), as *one* way a host application can create a
window and Vulkan surface — it is not a library requirement. `MedicalUiExample` deliberately does
not link it: building a frame needs neither a window nor a device, and that is part of what the
example demonstrates. `EcgClassifierExample` links neither Vulkan nor GLFW either — it embeds its
model and weights with `mdux_embed_blob()` and opens no files at all.

Every example in `examples/CMakeLists.txt` is an active build target; there is no inactive
example source left in the tree.

**Current implementation vs. planned/conceptual**: the shader pipeline (`mdux.shader.schema`,
`mdux-shaderbake`, `mdux-shaderemit`), the governed draw types (`mdux.draw`), the Vulkan renderer
and offscreen target (`mdux.render.*`), the compliance-metadata types and the two Vulkan SC
managers are implemented and built today. The
ISO 14971/ISO 13485 risk-management and quality-management framework described in `README.md`
(risk analysis engine, CAPA system, design-control stages) is conceptual/planned and not present
in `include/` or `src/`.

## 4. Repository map

- `include/mdux/*.cppm`, `include/mdux/vulkansc/*.cppm` — C++23 module interfaces (public API surface).
- `src/*.cpp`, `src/vulkansc/*.cpp` — module implementations.
- `tests/` — unit and compliance test executables, driven by `tests/CMakeLists.txt`.
- `examples/` — example programs and their `CMakeLists.txt`. `MedicalUiExample`
  (`SimpleMedicalUiExample.cpp`) builds a frame with no device and no window;
  `VulkanSCTriangleExample` owns a device and a window and renders from the baked shader package.
  `MedicalScreenMonitorExample` runs one compiled screen, and `ComponentGalleryExample` every dictionary
  component (#516), both in a window or headless.
  `examples/*.html` are inactive/legacy mockups nothing consumes; issue #42 tracks their deletion.
- `cmake/` — CMake support modules (compiler settings, warnings, sanitizers, Doxygen, Vulkan
  discovery helpers, etc.), included from the root `CMakeLists.txt`.
- `docs/adr/` — Architecture Decision Records (see § "Verified architecture summary" above for how
  their status matters).
- `docs/iec62304/`, `docs/iso13485/`, `docs/iso14971/`, `docs/iec62366/`, `docs/iec81001/`,
  `docs/iec60601-1-8/` — the regulatory corpus, one directory per standard: clause-range modules, a
  generated per-clause `AI-Reference.md`/`.json` index, and `schemas/*.json` field-aligned with the
  governance types. `tools/docs-lint/` checks all of it in CI. `docs/iec60601-1-8/` (alarm systems,
  issue #389) is the design input for the alarm components (`AlarmBanner`, `AlarmList`, ADR-062); its one schema
  is `alarm-condition.schema.json`, its clause numbers and headings were checked against the table of contents only (the
  maintainer confirmed that review on 2026-12-02), and each pointer says what MduX provides or that it does not.
- `docs/regulatory-compliance.md` — the scope limits this project claims, and the ones it does not.
- `docs/governance/` — the citation convention, the shared `Justification` schema, the SOUP
  register, and `superseded-documents.md`, which records every point-in-time document that was
  retired and why. The three framework monoliths (IEC 62304, ISO 13485, ISO 14971),
  `risk-assessment-templates.md` and the Catch2 implementation plan are all retired there, each
  superseded by the clause corpus above or by an ADR. Read that file before concluding content was
  lost — `git log --follow --diff-filter=D -- <path>` recovers any of them in full.
- `.github/workflows/*.yml` — the authoritative description of what actually gets built/tested in
  CI: `windows-build.yml`, `linux-gcc16-build.yml`, `clang-build.yml`, `sanitizers.yml`,
  `macos-arm64-build.yml` (a Release job and a parallel ASan/UBSan job, sharing
  `.github/actions/setup-macos-toolchain`), `security-analysis.yml`, `compliance-docs.yml`,
  `lint.yml` (every Python lint and the CI classifier's tests, one job), `branch-topology.yml`,
  plus `codeql.yml`/`osv-scanner.yml`/`scorecard.yml`, and `prune-compiler-cache.yml`, which runs
  after a toolchain workflow's `develop` push and deletes all but the newest cppmcache cache of each
  job (#392). The toolchain workflows call the reusable
  `changes.yml` first, which lets a pull request that only edits prose skip their build job
  (`tools/ci/classify_changes.py` holds the rule, and fails toward building); every workflow on a
  pull request cancels the run a newer push supersedes, and none ever cancels a push to `develop`.
  **CI runs in tiers** ([ADR-069](docs/adr/ADR-069-ci-tiers.md)): a pull request to `develop` or a predecessor
  runs Linux GCC and Clang only, a push to `develop` adds Windows and macOS, and a release pull request, a push to
  `master`, the nightly schedule and `workflow_dispatch` add the ASan/UBSan jobs. Where this file says a gate runs
  on "every leg" or "all four", read: every leg of the run. `report-ci-failure.yml` opens an issue when a run on
  `develop` fails.
  CTest runs in parallel on every leg, and each test runs once: the full-suite step excludes the
  labels the named steps assert.
- `CMakePresets.json` — `ninja-msvc`, `ninja-msvc-debug`, `ninja-gcc`, `ninja-gcc-debug`,
  `ninja-clang`, `ninja-macos-clang` and `ninja-macos-clang-debug`.
- `CONTRIBUTING.md` — coding style, formatting, and PR conventions.

## 5. Supported environment and common commands

**Platforms**: Windows 10+, Linux, and Apple Silicon macOS are supported and tested. macOS has one
verified tuple: upstream LLVM/Clang 23.1.6 with libc++, CMake 4.3.6, Ninja, and LunarG Vulkan SDK
1.4.363.1/MoltenVK. `cmake --preset ninja-macos-clang` selects the repository toolchain file, which
also supplies `llvm-ar`, `llvm-ranlib`, the libc++ modules manifest and the active macOS SDK.
AppleClang, GCC on macOS, Intel Macs, and version drift are rejected deliberately. Do not generalise
a result from that tuple into support for an untested macOS configuration.

**Toolchain minimums** (enforced by fatal CMake checks in the root `CMakeLists.txt`):
- MSVC 17.14+ (Visual Studio 2022 version 17.10+)
- GCC 16+
- Clang 20+ on Linux; CI runs LLVM/Clang 23 with libc++ on every push. macOS requires upstream
  Clang 23.1.6 exactly and is automatic CI; that does not verify Linux Clang.
- CMake 4.0-4.3. This is a window, not a floor: the root `CMakeLists.txt` rejects 4.4+ with a
  fatal error until that series' experimental `import std` gate has been reviewed, because the
  gate UUID is version-specific and an unreviewed value silently disables `import std` rather
  than failing. Raise the ceiling deliberately when qualifying a new series.
- Vulkan SDK 1.3+, discoverable by CMake's `find_package(Vulkan REQUIRED)`

**Configuring**: this is an out-of-source-build project (`cmake/PreventInSourceBuilds.cmake`
enforces this). Plain CMake on Linux and Windows:

```bash
mkdir build && cd build
cmake .. -G Ninja
cmake --build .
```

`-G Ninja` is mandatory and checked at configure time: CMake implements C++ modules only for the
Ninja family and Visual Studio 17.4+, and Visual Studio cannot do `import std`. A bare `cmake ..`
takes the platform default and stops with a message naming the generator it found.
`export CMAKE_GENERATOR=Ninja` removes the need for the flag.

On Apple Silicon macOS use the verified preset instead:

```bash
export MDUX_LLVM_ROOT=/path/to/llvm-23.1.6
cmake --preset ninja-macos-clang
cmake --build --preset ninja-macos-clang
ctest --preset ninja-macos-clang --output-on-failure
```

`CMakePresets.json` also defines `ninja-gcc`, `ninja-msvc`, `ninja-clang`,
`ninja-macos-clang` and `-debug` variants.
Those exist so each CI workflow invokes a configuration this repository owns instead of a
look-alike command line; they are not needed to build by hand, and each uses its own binary dir.

**Build options** (`option(...)` in root `CMakeLists.txt`):
- `MDUX_BUILD_EXAMPLES` (default `ON`)
- `MDUX_BUILD_TESTS` (default `ON`)
- `MDUX_BUILD_DOCS` (default `OFF`)
- `MDUX_ENABLE_REGULATORY_DOCS` (default `ON`)

**Targets** (verified in `CMakeLists.txt`, `examples/CMakeLists.txt`, `tests/CMakeLists.txt`):
- Libraries: `MduXCore` (alias `MduX::Core`, governed) and `MduX` (alias `MduX::MduX`, adapter;
  PUBLIC-links `MduXCore`)
- Host-tool libraries and executables: `MduX::ToolsCommon`, `MduX::ShaderBakeLib`,
  `MduX::MlBakeLib`, `MduX::TextBakeLib`, `MduX::ThemeBakeLib`, `MduX::IconBakeLib`, `MduX::UnitBakeLib`, `MduX::KbdBakeLib`, `MduX::MeduiLib`, `MduX::VerifyUiLib`;
  `mdux-shaderbake`, `mdux-shaderemit`, `mdux-mlbake`, `mdux-mlemit`, `mdux-textbake`, `mdux-imagebake`, `mdux-themebake`,
  `mdux-iconbake`, `mdux-unitbake`, `mdux-kbdbake`, `mdux-meduic`, `mdux-medui-check`, `mdux-screenemit`, `mdux-verify-ui`, and `mdux-verify-bake`.
  Not exported.
- Examples: `MedicalUiExample`; `VulkanSCTriangleExample` (built on every supported compiler; the
  GCC 15 ICE guard was removed when the floor rose to GCC 16); `EcgClassifierExample` (epic #18 -
  links `MduX::Core`, needs no Vulkan or window, consumes generated `constexpr` model metadata, and
  embeds only its weight blob with `mdux_embed_blob()`); `MedicalScreenMonitorExample`;
  `ComponentGalleryExample` (the `gallery-*` screens, a review aid); `InfusionControllerExample` (the fictional `infusion-*` product, `--check`/`--render`)
- Spec suites use SpecLab's own facilities: `speclab::Test<State>` for state shared between
  Given/When/Then (state structs at namespace scope, an MSVC 19.44 constraint),
  `Assertions::require(cond, "fmt", args)` for a hard failure, `Assertions::fail` when the message
  must read a failure payload that `require` would evaluate on the success path, and
  `mdux::spec::Checks` for collected expectations. `tests/draw/DrawTests.cpp` is the reference
  pattern; the conversion (#365) is complete. `tests/spec/BridgeSpec.cpp` deliberately retains
  `make_shared` for shared state across its bridge scenarios, including failure propagation.
  Separately, helpers that forward their caller's `std::source_location` retain explicit failure
  calls to preserve that location; these helpers do not use `make_shared`.
- Tests: thirty-eight executables. Eight on the in-repository MduXTest framework, whose module is
  compiled once into `mdux_test_framework` (`core_tests`, `evidence_tests`, `tools_tests`,
  `compliance_tests`, `render_tests`, `offscreen_tests`, `vulkansc_memory_tests`,
  `vulkansc_object_tests`), and twenty-nine on SpecLab (`shader_spec`, `draw_spec`, `draw_noheap_spec`, `tools_spec`,
  `bridge_spec`, `ml_spec`, `ml_tools_spec`, `image_spec`, `image_tools_spec`, `theme_spec`, `theme_tools_spec`, `icon_tools_spec`, `ml_noheap_spec`,
  `font_spec`, `text_spec`, `text_tools_spec`, `medui_spec`, `medui_tools_spec`, `medui_noheap_spec`,
  `input_noheap_spec`, `verify_spec`, `verify_ui_spec`, `verify_scenario_spec`, `conformance_spec`,
  `glfw_translation_spec`, `monitor_loop_spec`, `scenario_spec`, `scenario_tools_spec`,
  `scenario_noheap_spec`) — see ADR-009 — plus the dedicated `verify_ui_pixel_test`.
  `mdux_discover_tests()` registers one CTest
  entry per case, so `ctest -R <scenario>` selects an individual test. In optimised configurations
  the test directory's own code (and SpecLab) compiles at `-O1` (`/Od` on MSVC) while every library
  under test keeps its configuration's flags (#386); the reasoning is at the top of
  `tests/CMakeLists.txt`.
- Test labels, which the CI steps select on: `evidence` (a committed artifact is byte-identical to
  a freshly baked one, and nothing else carries it), `evidence-unit`, `determinism`, `noheap`,
  `pixel`, `regulatory`, `verify` (`mdux-verify-ui` over a committed screen bundle, registered per
  screen by `mdux_compile_screen()`; asserted as a named step on all four CI legs since `#282`, and
  distinct from `evidence` because it compares a frame to a screen rather than bytes to bytes;
  `verify.product.<id>` runs `mdux-verify-ui --product` over a product's composed frames, `#529`. It also
  carries `verify_ui_spec`'s end-to-end check of `--medui-evidence-out`, the derived, uncommitted
  `MEDUI-PROFILE-RENDERED` E01 envelope, since `#314`),
  `conformance` (`conformance_spec` runs the pinned MedUI observation-profile corpus — the
  `MEDUI-PROFILE-RENDERED` and `MEDUI-PROFILE-EVIDENCE` vectors, the `consumer-manifest` and
  `evidence` contract cases, and negative failure-mode fixtures — validated with
  `mdux.tools.schema` (a JSON-Schema-subset engine in `MduX::ToolsCommon`); asserted as a named step
  on all five CI legs since `#314`. It also runs the 103 `MEDUI-PROFILE-INTERACTION` and `-KEYBOARD`
  vectors, both claimed since `#437`: `knownGaps` in `InteractionVectorTests.cpp` is empty, and a vector added to it
  must keep failing and fails the suite until the claim is withdrawn), and `sanitizer-coverage` (registered only when a sanitizer is
  enabled: `sanitizers.coverage` reads `compile_commands.json` and fails if any translation unit
  is not compiled with the sanitizers in effect, evaluating each command's options in order so a
  later `-fno-sanitize=` or `-fsanitize-recover=` counts; its self-test is
  `sanitizers.coverage.selftest`, label `build`; asserted as a named step in `sanitizers.yml` since `#360`, which moved
  those flags from `MduX_options` onto every translation unit so `MduXCore` is instrumented too).
- Optional host service: `mdux-preview`, enabled by `MDUX_BUILD_PREVIEW=ON`; native loopback HTTP,
  explicit locale/fixture data, and production offscreen rendering. `MduXPreviewLib` owns the
  backend; `MduXPreviewTransport` isolates cpp-httplib's C++17 textual headers from the C++23
  module graph. Neither is installed into device libraries. See `docs/tools/preview.md` and ADR-024.
  It also serves the embedded MedUI Studio editor and, with `--proposal-git-dir`, pushes reviewed
  change-proposal branches built with git plumbing outside the served checkout; it never merges
  (ADR-025). Its `preview` CTest label includes HTTP contract, unavailable-device, required GPU pixel
  and git-backed proposal tests; `studio` is the headless-browser workflow test, registered where
  Chrome or Chromium is found.
- Documentation: `doxygen-docs` (only available when `MDUX_BUILD_DOCS=ON`)

**Testing**:
```bash
ctest --test-dir build --output-on-failure
```

Do not commit generated build output; keep the build directory out-of-source and out of version
control (see `.gitignore`).

For the detailed build/test workflow, toolchain diagnosis, and evidence checklist, see
[`.agents/skills/mdux-build-and-test/SKILL.md`](.agents/skills/mdux-build-and-test/SKILL.md).

## 6. Repository-wide working rules

### Branch naming

Work branches use the scheme GitHub's **"Create a branch for this issue"** button generates: the
issue number, a dash, then the slugified issue title.

```
158-hand-parsed-truetype-glyf-only
14-text-schema
```

This is not cosmetic. Every workflow that runs on pull requests filters them on the pattern
`[0-9]+-*` — Scorecard is the one exception, triggering only on pushes and a schedule — and
**those filters match a pull request's base branch, not its head**. A PR whose base matches no
listed pattern reports no checks at all — not failures, *nothing* — which is the failure mode
easiest to miss on review. So:

- Create branches from the issue, with that button or by writing the same name by hand.
- Target `develop`, or the predecessor branch for a stack. The only branches that target `master`
  are same-repository `release/vX.Y.Z` branches; the `Branch Topology` check rejects every other
  source.
- A stacked PR (one targeting its predecessor rather than `develop`, so a reviewer sees one
  issue's diff instead of the cumulative one) is covered automatically, because its base is
  itself an issue branch.
- `master`, `develop` and the older `feat/**` prefix also match. `feat/**` predates this
  convention and is kept only for branches already in flight.
- A branch named anything else (`fix-typo`, `wip`, `my-feature`) gets **no CI on a PR based on
  it**. If you need one, add its pattern to the `branches:` list of every workflow under
  `.github/workflows/` that has a `pull_request:` or `pull_request_target:` trigger.

`branch-topology.yml` is the one workflow on `pull_request_target`, because it is the one that
polices the pull request it runs on: `pull_request` evaluates the head branch's copy of the
definition, so a PR targeting `master` could delete the rule in the same diff the rule exists to
reject. `pull_request_target` is evaluated from the repository's **default branch** — `develop`
here — and not from the pull request's base, so a release PR to `master` and a stacked PR to an
issue branch are both checked by `develop`'s copy rather than by a branch their author controls.
Two things follow. **An edit to that file is checked by `develop`'s version, not yours**, and takes
effect only once merged — which is why the trigger arrived in two stages, `pull_request` retained
alongside it until the trusted definition was on `develop` and could check its own removal. And the
job must never check out or execute a pull request's code, since a privileged trigger is only as
safe as that restraint: do not add a `ref:` to its checkout.

`push:` triggers stay limited to `master` and `develop` deliberately: an open PR already covers its
own branch, and adding work branches there would run every workflow twice per commit.

**An unmergeable PR does not run GitHub's `pull_request` workflows.** It can therefore show a green
review-bot check while every build, test and lint check is absent. Treat missing checks as missing
evidence, never as a pass. Branch protection on `master` requires status checks, so an absent
required check remains pending and blocks the merge. Resolve the conflict and wait for every
required check to report success.

`Branch Topology` is not evidence either, and for the opposite reason: `pull_request_target` needs
no merge commit, so it runs and passes on an unmergeable PR exactly as it does on a healthy one. It
is also required on `master`, which makes it the one required check that can report green while
every other one sits pending — the most visible reassurance on precisely the PR that has earned
none. It says the base branch is legitimate, and nothing whatever about whether the build ran.

A **skipped** toolchain job is a third case, and a deliberate one (#386). The toolchain workflows
first call `changes.yml`, and a pull request whose every changed path is prose that nothing builds
or tests reads skips their build job; GitHub reports that skip to branch protection as a success.
The rule is `tools/ci/classify_changes.py`, and it fails toward building: any source, CMake,
workflow, schema or non-Markdown change, `AGENTS.md`, `docs/getting-started.md`, a skill, or an
unreadable file list selects the full build. Lint still runs on every PR, and a push to `develop`
always builds everything. If a skip surprises you, the job's `Classify changed paths` log lists the
paths it saw.

### Stacked delivery

Branch naming above is what keeps CI *attached* to a stack. This is what keeps a stack *correct*.
The full policy is in [`CONTRIBUTING.md`](CONTRIBUTING.md) § "Stacked delivery"; the rules an agent
has to apply while working are:

- **Declare the base.** A PR states whether it targets `develop` or a predecessor branch, and
  which PR that predecessor is. `.github/pull_request_template.md` has the fields.
- **Never merge a successor before its predecessor.** After the predecessor merges, rebase onto
  current `develop` and re-request review of the final diff against `develop` — not against the
  predecessor.
- **Wait for the post-merge `develop` run**, not just the PR check, before merging the next
  dependent PR. The PR check proves the branch builds; only the `develop` run proves the
  integration does.
- **Resolve a shared-registry conflict as a union by default.** The root `CMakeLists.txt`, the
  `FILE_SET CXX_MODULES` lists, `tools/CMakeLists.txt`, `tests/CMakeLists.txt`, the schemas, the
  generated indexes and the committed artifacts under `generated/` are the files where taking one
  side deletes the other side's work while leaving a build that still compiles and tests that
  still pass. If a conflict genuinely has to be resolved by taking one side, say in the PR
  description which side you took and why — an undocumented one-sided resolution is the Wave 2
  failure, a documented one is a decision.
- **Land canonical types and schemas before their consumers.** Import what the predecessor
  defined; do not restate it on a parallel branch.

This is not general good practice written down for its own sake. Wave 2's stacked PRs lost CMake,
module and test wiring during conflict resolution, and allowed two incompatible governance models
to coexist until integration found them — repaired by #104 and reconciled by #105. Each rule above
is one of the things that would have caught that earlier.

### Conventions

- **Read a C++ file's `//` header before editing it.** Every tracked `.cpp`, `.cppm` and `.hpp`
  opens with one (#406): its module, its `Role`, its trust `Zone`, whether it may allocate
  (`Alloc`) or throw (`Throws`), the ADRs it is written against, and an `LLM:` line saying what to
  read first and which invariant breaks silently. `CONTRIBUTING.md` ("Documentation", "File header") defines the
  fields; `check_file_headers.py` refuses one the build contradicts. A new file takes its own
  header, with a `Role` and an `LLM` line written for it, never copied from a neighbour; when a
  change makes either untrue, update it in the same commit.
- Follow the naming, formatting, and documentation conventions in
  [`CONTRIBUTING.md`](CONTRIBUTING.md): `UpperCamelCase` classes/structs, `lowerCamelCase`
  functions/methods/variables, lowercase namespaces, no macros, 4-space indentation, Doxygen
  `@brief`-first comments on declarations. `.clang-format` and `.clang-tidy` are present at the repository root —
  run them before submitting changes.
- Keep changes focused and proportionate to the task.
- When adding, removing, or moving a `.cppm`/`.cpp` module pair, update the corresponding
  `FILE_SET CXX_MODULES` / source list in the relevant `CMakeLists.txt`.
- Preserve deterministic resource ownership and explicit error handling in safety-relevant code
  (see § 8 and the `mdux-regulated-change` skill for what counts as safety-relevant).
- Add or update unit, compliance, or integration tests proportionate to the change, following the
  existing patterns in `tests/`.
- Update affected documentation and ADRs when behavior or architecture changes.
- Never claim a command, build, or test passed unless you actually ran it in this session. If an
  environment limitation prevents running something, say so precisely instead of guessing at the
  outcome.

## 7. Skill routing table

| Skill | Use when | Covers |
|---|---|---|
| [`mdux-build-and-test`](.agents/skills/mdux-build-and-test/SKILL.md) | Configuring, compiling, testing, running examples, or diagnosing a local build failure. | Toolchain/SDK checks, verified configure/build/test commands, target list, evidence to report. |
| [`mdux-clang-tidy`](.agents/skills/mdux-clang-tidy/SKILL.md) | Running clang-tidy, interpreting its findings, or remediating static-analysis warnings. | Compilation-database selection, focused analysis, reporting, and the limits of clang-tidy on C++ module interfaces. |
| [`mdux-cpp23-vulkan-development`](.agents/skills/mdux-cpp23-vulkan-development/SKILL.md) | Changing module interfaces/implementations, Vulkan or Vulkan SC integration, rendering resources, examples, or public APIs. | Module file placement and CMake registration, import/export conventions, the Vulkan/Vulkan SC resource-ownership model, windowing policy, required test/doc updates. |
| [`mdux-regulated-change`](.agents/skills/mdux-regulated-change/SKILL.md) | A change can affect safety behavior, risk controls, compliance metadata, traceability, auditability, lifecycle documents, or claims about medical-device standards. | Impact classification, affected-artifact identification, proportionate documentation updates, traceability, review/escalation triggers, evidence-vs-intent-vs-certification distinctions. |
| [`regulatory-citations`](.agents/skills/regulatory-citations/SKILL.md) | Writing or reviewing anything that claims alignment with IEC 62304, ISO 13485, ISO 14971, IEC 62366-1, IEC 81001-5-1, or IEC 60601-1-8. | Citation-key format, the `Justification` object, the prohibition on reproducing normative text. **Target convention** — see § 2's parity-programme note. |
| [`evidence-pipeline`](.agents/skills/evidence-pipeline/SKILL.md) | Adding or modifying a baked asset (font, shader, image, `.medui` screen, ML model) or anything under `generated/`. | Recipe→baker→committed-artifact doctrine, canonical-JSON rules, why `generated/` is never hand-edited. Each kind's **resolved** option set is published as `docs/recipes/<kind>.schema.json` (#264) and checked against every committed report. **Live** — `mdux-shaderbake` and `mdux-mlbake` both register through `mdux_bake_artifact()`, and `generated/shader/` and `generated/model/` are committed and byte-verified. |
| [`medui-authoring`](.agents/skills/medui-authoring/SKILL.md) | Authoring or discussing a `.medui` screen. | Grammar, component dictionary, theme tokens, text budgets, `@safety_critical`. The machine-readable form of all of it is `docs/medui/grammar.json`, emitted by `mdux-meduic --grammar` from the compiler's own tables (#263) — read that for the *set* of anything, and `mdux-meduic --explain MEDUI-EXXX` for one diagnostic. **Live** — a `.medui` file compiles to a committed artifact, emits `constexpr` C++, and reaches compared pixels; every component the dictionary names draws (epic `#17`, closed). |
| [`sdf-documents`](.agents/skills/sdf-documents/SKILL.md) | Filling in or reviewing a `software_development_file/` document. | Structure, the summarize-don't-duplicate rule, citing into the corpus. **Live** — `software_development_file/` exists with templates and records (issue `#9`). |

Detailed procedures live in the skill files, not here — this table only routes.

Three machine-readable documents answer "what is here" without reading prose, and each is generated
from the tree rather than written about it: [`docs/tools/manifest.json`](docs/tools/manifest.json)
(every host tool, its grammar, options, diagnostic-code family and the artifacts it bakes),
[`docs/medui/grammar.json`](docs/medui/grammar.json) (the `.medui` contract) and
[`docs/recipes/`](docs/recipes/) (each baker's resolved option set). All three are gated by
`docs-lint`, so one that stops describing the tree fails a build rather than misleading a reader.
`mdux-meduic --dump-ir <recipe>` answers the fourth question — what one compile actually resolved.

A fifth document is partly judgement and says so: [`docs/medui/component-inventory.json`](docs/medui/component-inventory.json)
records every component epic `#388` names against the twelve admission criteria of
[ADR-026](docs/adr/ADR-026-component-admission-criteria.md). A component in the dictionary is
`admitted` when it meets all twelve and `provisional` when it meets the four floor criteria and
still owes others; every component in the dictionary today is provisional.
`check_component_inventory.py` gates the mechanical half (the dictionary set equals the grammar's,
every evidence path exists, the floor is never short, `not-applicable` is refused on the eight universal criteria and needs a
stated reason on the other four, a status matches what the criteria record,
every shortfall names the epic child that closes it); whether a criterion is met is a reviewed
claim. Each dictionary entry also states its `contract`, `pinned` or `local-extension`:
[ADR-027](docs/adr/ADR-027-dictionary-extension-and-local-extensions.md) D3 labels an entry the
pinned MedUI release does not define - a component, or a field, closed-set member or diagnostic
added to a pinned one (`localEntries`) - in `medui-conformance.toml` (`local_extensions`), `docs/parity/requirements.md`
and the inventory, and the same script refuses any disagreement among the three. Each label names the MedUI issue that
proposes the entry, so open that issue before the entry merges. The drafted upstream
records for workstreams B-E, and the contract release each epic child needs, are in
[`docs/parity/dictionary-extension/`](docs/parity/dictionary-extension/README.md); read the
sequencing table there before adding a component. Read it before adding a component, and update it when one
changes status.

`check_tooling_parity.py` (#561) refuses a component without an authoring-skill entry, a committed screen, an entry
in its `FIXTURES` table (the preview fixture table that binds it, or `None`) and an `--explain`able code for what the
compiler spells; add all of these with a component.

Each interaction pattern's requirements, hazards and verification records live in
`software_development_file/records/` ([ADR-057](docs/adr/ADR-057-lifecycle-records-per-interaction-pattern.md)):
add or update one with the change that touches the pattern, before implementing a new one.

## 8. Definition of done

- Relevant build and tests were executed where the environment permits, with results reported
  honestly (including what was skipped and why).
- Public API documentation (Doxygen comments) and architecture documentation (this file, ADRs) are
  updated when the change affects them.
- Safety, risk, compliance, and traceability impact has been considered and recorded for any
  change touching safety-relevant behavior (see the `mdux-regulated-change` skill).
- No unverified certification or regulatory-compliance claim has been introduced or implied.
