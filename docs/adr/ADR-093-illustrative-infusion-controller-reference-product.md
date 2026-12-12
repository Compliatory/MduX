# ADR-093: An illustrative infusion controller as the second reference product

## Status
Proposed

## Context
Epic #388 child H3 (#562). `endoscope-monitor` was the only product-shaped example, and it is a monitor: it shows values and
takes few commands. The component dictionary now holds the entry, confirmation, alarm, lock, selection and navigation
components of a device that takes dangerous commands, and nothing yet proves they compose into one coherent set of screens
that a host can run **without drawing a pixel itself**. An infusion controller is a familiar shape for that test. This one is
**fictional**: the drug names (Exemplin, Fictazol, Placebol, Sampladone), quantities, limits, alarms and workflows are invented,
carry no clinical intent, and are not to be read as a statement about any real device, drug or practice.

Questions needing a decision: what shape the product takes, how a "host draws nothing" claim is made checkable, how the
locale acceptance criterion (one approved locale per script tier) is met when most tiers have no locale, and where the gaps the
exercise finds are recorded.

## Medical Device Considerations
- **Illustrative, not clinical, not validated.** Nothing here is a claim of conformity, usability validation, clinical review,
  certification or production readiness. The four text packages are **unreviewed translations**; no locale is approved
  (ADR-010, ADR-066). Every file of the product says so.
- Hazard addressed: a reference product that looks complete while its host quietly supplies what the dictionary lacks (a mark, a
  box, a word), so the screens are credited with behaviour that is the host's. Controls: the host draws nothing and a
  static check refuses a draw primitive in its source; every gap is written down as a finding instead (HAZ-IP-INF-01).
- Hazard: a start or bolus command presented as if the library carried it. The closed `on_press` set has no such member; the
  two confirm controls carry `NoOp` and are recognised by their requirement id, and the report says so (HAZ-IP-INF-02).
- Hazard: a locale or script tier reported as delivered because a directory exists. Controls below, decision 5 (HAZ-IP-INF-03).
- Lifecycle record: `software_development_file/records/infusion-controller.json`.

| Failure mode | Control |
|---|---|
| The host draws something the screens do not | `InfusionApp`/`InfusionControllerExample` call only `ms::render()` and `PanelHost::record()`; `tests/examples/check_host_draws_nothing.py` fails on a `DrawList::add*` call; `--check` records frames only from compiled screens and the compiled budgets bound them |
| A command is carried by an invented event | `NoOp` on `ConfirmAction`, `TriggerHalt` only on the stop `CriticalButton`; the closed set is a finding (G-01) |
| Locale coverage overstated | Four Tier 1 packages, all `approved: false`; no approval record is written; the blocked tiers are listed with their cause |

## Decision
1. **Shape.** One product, `infusion-controller` (`recipes/product/infusion-controller.toml`): a frame screen shown with every page,
   seven pages (home, drug, rate, bolus, limits, alarms, device) and one modal layer (the drug confirmation dialog). All nine are
   `.medui` screens at 1280x800 over one face (`dejavu-infusion`), one unit table (`infusion-units`) and four text packages
   (`infusion-<locale>`). The graph is the compiled `navigate:` edges of the frame's seven buttons and the drug page's apply
   button (ADR-059); nothing else moves between screens.
2. **The frame carries what must always be visible**: the patient banner (`@patient_data`, ADR-082), the alarm banner nothing
   covers (ADR-062, `MDUX-X034`), the device status and the `ScreenLock` (ADR-083, `MDUX-X064`). A screen with a lock is locked
   until the host says otherwise; the host holds the state and the lock gate sees each event first.
3. **Entry** uses `QuantityInput` with its keypad (ADR-076) for rate, volume and bolus dose, `LimitEditor` (ADR-077) for the alarm
   limits, `OptionList` and `Dropdown` (ADR-043) for the drug and concentration, `ConfirmAction` (ADR-075) for start (two steps)
   and bolus (hold), and `Dialog` (ADR-061) for the drug confirmation. A separate unit table is baked because the shared
   `ui-units` has no volume unit and re-baking it would change every screen that cites it.
4. **No host-drawn UI is a checked property.** `InfusionApp` binds values, carries events and records
   `ms::render()` / `PanelHost::record()` output. `example.infusion.check` drives the whole product by pointer with no device,
   `example.infusion.render` draws every page in every locale and theme through the production offscreen renderer, and
   `example.infusion.nohostdraw` reads the host's source. The first two show what runs; the third what could run.
5. **Locales.** The acceptance criterion asks for one approved locale per script tier. What exists: Tier 1 (en-US, fr-FR, ru-RU,
   vi-VN), admitted on ADR-010's terms and approved by nobody. Tier 2: `ar-SA` is a *candidate* (ADR-088) approved by nobody,
   and the verifier's refusal check on the left-to-right arrangement of a right-to-left locale is not implemented; this product
   does not add it, because doing so would present an unapproved candidate as a locale of a medical-style screen set. The
   right-to-left **arrangement** is nevertheless compiled and checked (ADR-056) as a layout preview. Tier 3 (CJK): no font, locale
   or cap-height figure; `TXT026` and `MDUX-X016` refuse (ADR-089). Tier 4 (Devanagari, Thai): no registered font, locale,
   reviewer or figure; `TXT026` refuses (ADR-090). None of these refusals is worked around. The criterion is therefore **not
   met** and is recorded as such in the sufficiency report.
6. **Gaps are findings.** `docs/medui/infusion-controller-sufficiency.md` lists the components used, those needed and absent,
   what was worked around and how, and an issue-worthy list. No GitHub issue is opened from this change.
7. **Data quality** is not stated on the home screen (`[dataQuality] stated` is off): the screen holds a `Countdown`, which the
   runtime counts as a bound value that must state its quality, while the scenario language refuses `quality` on a duration
   (`SCN005`). A screen that required stated quality could not be replayed, so the product does not require it (finding G-08).

## Alternatives Considered
- **Draw the missing parts in the host.** Rejected: it is the failure the exercise exists to expose.
- **Add the missing events (`StartInfusion`, `GiveBolus`) to the closed set.** Rejected here: the set is shared with the pinned
  contract (#219) and a change belongs to its own issue.
- **Re-bake `ui-units` with a volume unit.** Rejected: it would re-bake every screen that cites it for a product that is
  illustrative.
- **Use `ar-SA` for a Tier 2 locale.** Rejected: see decision 5.
- **A window mode.** Deferred: the gallery shows the adapter is reusable; a second window host adds no evidence about the
  screens and one more thing a CI leg could not run.

## Consequences
### Positive
- A product-sized set of screens exists with a full evidence bundle each, replayable scenarios for entry, confirmation, alarm,
  lock, selection and navigation, and a no-allocation case over every screen in every locale and theme.
- The gap list is a concrete, reproducible input for the next dictionary work.
### Negative
- Nine more bundles under `generated/` (and their re-bake cost); four more text packages and a face that need re-baking when
  the committed fonts change.
- The reference host has no interactive window.
### Risks
- Readers may take the product as a design of an infusion pump. It is not one; every file says so.
- The frame lock is not modelled by the product scenario replay (`infusion-frame-lock` replays the frame alone).

## Implementation Notes
Scenarios: `infusion-rate-entry`, `infusion-home-start`, `infusion-bolus-confirm`, `infusion-alarms-requests`, `infusion-limits-edit`,
`infusion-drug-selection`, `infusion-frame-lock`, and the product scenario `infusion-navigation`. Tests: `verify.screen.infusion-*`
(locales, themes, right to left, pseudo-locale), `verify.product.infusion-controller` (and `.rtl`, `.theme.*`), the case
`screen-infusion-controller-no-allocation` in `medui_noheap_spec`, and the three `example.infusion.*` tests.

A change of locale, theme or arrangement in the reference host reopens the page that was shown (with the frame), closes any
modal layer, ends every pending gesture and keeps what the host validated and the lock; the countdown runs from the moment of the
change.

## References
[ADR-010](ADR-010-no-on-device-text-shaping.md), [ADR-026](ADR-026-component-admission-criteria.md),
[ADR-056](ADR-056-right-to-left-layout-variant.md), [ADR-059](ADR-059-screens-layers-and-navigation.md),
[ADR-061](ADR-061-modal-dialogs.md), [ADR-062](ADR-062-alarm-presentation.md), [ADR-066](ADR-066-locale-registry-and-admission.md),
[ADR-075](ADR-075-confirmed-actions.md), [ADR-076](ADR-076-bounded-quantity-entry.md), [ADR-077](ADR-077-paired-alarm-limits.md),
[ADR-082](ADR-082-patient-identity-banner.md), [ADR-083](ADR-083-screen-lock-and-cleaning-mode.md),
[ADR-088](ADR-088-arabic-joining-hebrew-points-and-the-first-right-to-left-locale.md),
[ADR-089](ADR-089-line-breaking-with-uax-14-and-the-east-asian-prohibitions.md),
[ADR-090](ADR-090-devanagari-shaping-thai-mark-stacking-and-baked-thai-break-opportunities.md).

## Approval
Proposed; awaiting maintainer review.
