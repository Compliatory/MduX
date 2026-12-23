# Sufficiency report: the illustrative infusion controller (#562, ADR-093)

**Illustrative only.** The product is fictional. The drug names (Exemplin, Fictazol, Placebol, Sampladone), quantities, limits,
alarm messages and workflows are invented, carry no clinical intent and must not be read as a design, a recommendation or a
claim about any real infusion device. The text packages are **unreviewed translations**; no locale is approved. Nothing here is
a certification, a usability validation, a clinical review or a statement of production readiness.

The question the exercise answers: *can the shipped dictionary and tools express a product-sized set of screens for a device that
takes dangerous commands, run by a host that draws nothing?* The answer is **mostly yes, with the gaps below**.

## What was built

One product, `infusion-controller`: a frame (`infusion-frame`), seven pages (`infusion-home`, `-drug`, `-rate`, `-bolus`,
`-limits`, `-alarms`, `-device`) and one modal layer (`infusion-drug-dialog`), joined by nine compiled navigation edges. Every
screen is 1280x800 with a declared panel, touch profile, viewing distance, contrast minima, a draw budget (16384 vertices, 24576
indices, 1024 commands, checked against the cost function of ADR-068), three themes and four Tier 1 locales.

| Evidence | Where |
|---|---|
| Committed, byte-verified bundle per screen (package, goldens, report, verification, states, appearances) | `generated/screen/infusion-*/` |
| Product graph and its verification | `generated/product/infusion-controller/`, `verify.product.infusion-controller` (+ `.rtl`, `.theme.*`) |
| Per-screen verification per locale, theme, arrangement and the pseudo-locale | `verify.screen.infusion-*` |
| Scenario replays: entry, confirmation, alarm requests, limits, selection, lock, keyboard, navigation | `generated/scenario/infusion-*/` |
| No-allocation case over all nine screens, four locales, three themes, with bindings | `medui_noheap_spec` case `screen-infusion-controller-no-allocation` |
| The host draws nothing | `example.infusion.check`, `example.infusion.render`, `example.infusion.nohostdraw` |
| The device page draws only from the snapshot the host settled for the frame (ADR-094, #437) | `example.infusion.check`: no snapshot and a spent one are refused |

## Components used

| Screen | Components |
|---|---|
| frame | `PatientBanner`, `AlarmBanner`, `DeviceStatus` x2, `ScreenLock`, `Button` x7 (the graph) |
| home | `ParameterTile` x3, `StatusIndicator` x2, `Countdown`, `ConfirmAction` (two steps), `CriticalButton` |
| drug | `OptionList`, `Dropdown`, `Button`, `Label` |
| drug dialog | `Dialog`, `Label` |
| rate | `QuantityInput` x2, `NumericKeypad` x2, `Label` |
| bolus | `QuantityInput`, `NumericKeypad`, `ConfirmAction` (hold), `Label` |
| limits | `LimitEditor` x2, `Label` |
| alarms | `AlarmList`, `CriticalButton` x2 |
| device | `DeviceStatus` x5 |

## Needed but absent, and what was done about it

The host never filled a gap. Each is either a finding below, or worked around inside the screens.

| ID | Gap | Treatment |
|---|---|---|
| G-01 | The closed `on_press` set (`NoOp`, `TriggerHalt`, `AcknowledgeAlarm`, `PauseAudio`) has no start-infusion or give-bolus event. | `ConfirmAction` carries `NoOp`; the host recognises the command by the requirement id on the `ActionTrace`. Worked around, not solved. |
| G-02 | The shared `ui-units` table has no volume unit, no mass unit and nothing per body weight or per time beyond what it holds; one unit per quantity. | A separate `infusion-units` table (mmHg, mL/h, mL, ug, percent). A product-level unit table per recipe is a pattern worth a decision. |
| G-03 | No component relates two entries (rate, volume and duration), shows a derived value, or supports a second-operator check. | Not attempted: it would be host logic the screens could not show. |
| G-04 | `NumericKeypad` and `Keyboard` keys are pointer-only (ADR-060 decision 7), and focus traversal does not cross from the frame to a page (focus orders are per screen). | Each page declares its focus order and the home page's keys are replayed (`infusion-home-keys`); typing a quantity by keyboard alone, and reaching the frame's navigation from a page by keys, are **not delivered**. The acceptance wording "keyboard/focus operable" is only partly met. |
| G-05 | `@patient_data` is per screen and a `PatientBanner` needs a full-width row to fit its measured width (`MEDUI-E050`); a frame-level identity is a frame design, not a feature. | The frame holds the one banner on its own 1264 px row. |
| G-06 | A `Row` may not contain a `Row` (`MEDUI-E015`); `ScreenLock` needs at least 160x136 (`MEDUI-E051`). | The frame uses columns and separate top-level rows. |
| G-07 | The product scenario replay does not model the frame's lock; `infusion-frame-lock` replays the frame alone, and `PanelHost` holds the state per screen. | The reference host (`InfusionApp`) gates every pointer event on the frame's lock and `--check` exercises the hold-to-unlock. |
| G-08 | A `Countdown`, `Timer` or `Stopwatch` counts as a bound value that must state its data quality on a `[dataQuality] stated` screen, but the scenario language refuses `quality` on a duration (`SCN005`). | The home screen does not require stated quality. Worth an issue: either the runtime or the language is wrong. |
| G-09 | An `AlarmBanner` or `AlarmList` with nothing bound paints nothing, so a `Bounds` pixel check on it fails (`VSC101`), and the scenario language has no way to bind an alarm. | No capture of the frame in the lock scenario; `mdux-verify-ui` renders the locked and open frame. |
| G-10 | A selection's `bind` value is a bit mask in the host and an index in the scenario DSL, which reads as a defect when writing a host. | The host binds masks (`1` is the first entry). Worth documenting or unifying. |
| G-11 | A lock hold abandons after `hold + 2000 ms`, and a press within the bounce gap of a release is dropped; a host that advances time coarsely cannot unlock. | Documented in `InfusionControllerExample --check`'s timing; a host guide would help. |
| G-12 | No interactive window mode in this reference host; `ComponentGalleryExample` shows the adapter is reusable. | `--check` and `--render` only. |
| G-13 | A press reaches the navigator through `resolveProductPress()` and `Navigator::follow()` (frame, open layer, any control that declares a way) and everything else through `PanelHost`; the host chooses the route per press. | `InfusionApp::pointer()` makes that choice; a single entry point would remove it from every host. |

## Issue-worthy list (not filed)

Recorded here for the maintainer to file or discard; no GitHub issue was opened from this change.

1. **Domain events for a confirmed command** (G-01): an extension of the closed set, or a way for a product to name its own, so `NoOp` plus a requirement-id convention is not the contract.
2. **Per-product unit tables** (G-02): a documented pattern, or an extended shared table with volume and mass-based rates.
3. **Keyboard reach for on-screen keys and across the frame** (G-04).
4. **Durations and stated data quality** (G-08): align the runtime's `hasQuality()` with the scenario language, or refuse the combination at compile time.
5. **Binding an alarm in the scenario language** and a pixel check that tolerates an empty alarm region (G-09).
6. **Selection bind value: mask or index** (G-10).
7. **One routing entry point for a product's presses** (G-13): the host chooses today between two routes.
8. **Frame lock in the product scenario replay** (G-07).

## Locales and script tiers

The acceptance criterion asks for one approved locale per script tier. It is **not met**, and the reasons are structural:

| Tier | What exists | Delivered here |
|---|---|---|
| 1 (Latin, Cyrillic) | `en-US`, `fr-FR`, `ru-RU`, `vi-VN`: admitted on ADR-010's terms, `approved: false`. | All four, as **unreviewed** packages. None is approved; no approval or native-reader record was written. |
| 2 (right to left) | `ar-SA` is a candidate (ADR-088) approved by nobody; the verifier's refusal check on the left-to-right arrangement is not implemented. | Not delivered. The right-to-left **arrangement** of every screen is compiled and verified as a layout preview (ADR-056), which is not a locale. |
| 3 (CJK) | No CJK font, locale or minimum cap-height figure; `TXT026` refuses Han, Kana and Hangul, `MDUX-X016` refuses a script with no figure (ADR-089). | Blocked, not worked around. |
| 4 (Devanagari, Thai) | No registered font, locale, native-reader review or cap-height figure; `TXT026` refuses both (ADR-090). | Blocked, not worked around. |

## What was not run or not done

- Clang, libc++ and MSVC builds were not run here; only GCC with lavapipe. The code avoids the known Clang `-Werror` traps but that
  is not evidence.
- No interactive window; no human, clinical, usability or native-reader review of anything in this product.
