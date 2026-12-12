# ADR-056: Right-to-left layout as a second compiled arrangement

## Status
**Proposed** (maintainer acceptance). Epic #388 child F5, issue #499. The choice between the three options below
was made by the maintainer on 2026-12-08; the rest of this record is proposed. Local extension A2-DRAFT-F5
([ADR-027](ADR-027-dictionary-extension-and-local-extensions.md)).

## Context

A screen is compiled once, without a locale, to fixed rectangles
([ADR-011](ADR-011-deterministic-medui-compile-boundary.md)). A right-to-left locale
([ADR-052](ADR-052-bidirectional-text-resolved-at-bake-time.md)) is read from the other side, so the arrangement
has to be able to run the other way without the device laying anything out.

## Options

1. **A second set of rectangles in the compiled screen**, built, measured and budgeted on the host; the device
   selects one. **Chosen by the maintainer.**
2. One compiled screen per direction. Not taken: two artifacts to keep in step, two identities for one screen in
   traceability, goldens and scenarios, and nothing that forces the pair to agree.
3. A mirror transform on the device, `x' = W - x - w`. Not taken: the placement a reviewer approves would exist
   only at run time, and the never-mirror rule would be a runtime branch no artifact states.

## Decision

### 1. One screen, two arrangements

The compiled screen carries `nodes` and `mirroredNodes`; `package.json` states `mirroredBounds` on every node.
Each mirrored slot is the reflection of its left-to-right slot across the surface. The grammar places things only
by logical `Start` and `End`, so the reflection is what a right-to-left solve of the same source would give, and
the overlap, containment and touch-target checks, being symmetric, hold for both. `validate()` and the package
reader refuse a pair that is not exactly that.

`ScreenPackage::variant(direction)` returns the screen with the arrangement asked for. The host binds, draws and
resolves presses against the returned screen; node ids, specs, goldens' identity and requirements are the same.

### 2. The device does one piece of arithmetic

Part rectangles inside a node (a segment, a switch's mark, a stepper button, a table column, a popup's pagers,
state marks) are computed on the device from the node rectangle, as before. In a mirrored node each is taken from
the opposite edge, by one function, `facing(part, within)`: the reflection of `part` inside `within`. No other
layout computation was added to a governed module. A maintainer who reads option 1 as excluding even this has to
say so: the alternative is to bake every part rectangle of both arrangements.

### 3. The never-mirror set is closed

`mirrorsContent()` lists what mirrors inside its slot. Everything else keeps its own orientation while its slot
moves, and a new component keeps it until added to that function.

| Mirrored | Not mirrored, and why |
|---|---|
| `Panel`, `Divider`, `Label`, `Paragraph`, `StatusIndicator` | `SignalTrace`, `VulkanViewport`, charts: time and measured axes |
| `Button`, `CriticalButton`, `IconButton` (its symbol only if directional) | `NumericDisplay`, `Clock`, `Message`: digits and their format are per locale already |
| choice controls (order of options, side of the mark, switch knob) | `Image`, marks (`QrCode`, `Barcode`): a reflection is another picture, or unreadable |
| selection controls, `Table`, `List` | scalar indicators, `Scale`, `ActivityIndicator`, range controls: see below |
| an `Icon` whose symbol is `directional` | any other `Icon` |
| | `TextInput`, `TextArea`: entered text is not reordered ([ADR-053](ADR-053-governed-text-entry-across-scripts.md)) |
| | `Keyboard`, `NumericKeypad`, `ButtonGroup`: key positions are learnt; the compiler cannot tell a number pad from a mode grid |
| | `DatePicker`, `TimePicker`, `Calendar`: field order is baked per locale ([ADR-055](ADR-055-date-and-time-entry.md)); a right-to-left month grid is not designed here |

`RegionSelector` does not exist yet; it falls on the unmirrored side by default.

**Increasing values do not run toward End.** A slider, stepper, range slider or gauge keeps left-to-right or
bottom-to-top, as the measured axes beside it do. The common platform convention mirrors sliders; it is not
followed here because a device screen may show a setting next to a trend of the same quantity, and the two
would then run opposite ways. This is open to the native-reader and usability review that an approved
right-to-left locale will need.

### 4. Locale and arrangement

A text package recorded `rtl` is refused (`LayoutDirectionMismatch`) on the left-to-right arrangement. The
converse is allowed: until a right-to-left locale is approved (F6), the mirrored arrangement is drawn with the
left-to-right locales to prove layout, and nothing says so on the frame. A host is responsible for selecting the
arrangement; the library does not select it. [ADR-088](ADR-088-arabic-joining-hebrew-points-and-the-first-right-to-left-locale.md)
decision 10 records the rule for the first candidate locale (`ar-SA`, not approved) and what is not yet implemented: the
verifier's expectation of the refusal on the other arrangement.

### 5. One budget

Both arrangements record the same primitives at other positions, so the screen's single draw budget bounds both.
Every committed screen is rendered in both against that budget.

### 6. Verification

`mdux-verify-ui --direction=rtl` renders the mirrored arrangement with the goldens reflected, runs the same
obligations, and compares each never-mirrored node with the left-to-right frame (identical in its moved slot) and
each directional `Icon` (reflected), `VUI017` otherwise. CTest runs it for every committed screen
(`verify.screen.<id>.rtl`). Two committed press scenarios are replayed on both arrangements.

## Consequences and limits

- A face drawn from arcs (`ActivityIndicator`, `ArcGauge`, a radial `Scale`) is compared with a tolerance of one
  pixel of position: MoltenVK settles some edge pixels of the same arc differently at another position. A reflected
  arc differs across its whole thickness and is still refused.
- A node another node (other than a panel beneath it) overlaps is not pixel-compared: today the two stacked
  images of `container-layout`. Their rectangles are still checked by `validate()`.
- Lines of a multi-line `Paragraph` are placed from the right as one block; the lines inside keep the alignment
  the baker gave them.
- A number in a mirrored table cell stays left-anchored within its reflected box.
- Right-to-left runs commit no evidence: `verification.json` records the left-to-right arrangement. A screen that
  approves a right-to-left locale cannot be verified or baked left-to-right in that locale; how its evidence
  covers both arrangements is F6's to settle, before such a locale is approved.
- No right-to-left text was rendered in a mirrored screen, and no native reader has reviewed an arrangement.
  Nothing here is a usability, certification or compliance claim.

## Hazards

Recorded for the risk file; the controls are the rules above and their tests.

| Id | Hazard | Control |
|---|---|---|
| HAZ-MIRROR-001 | a waveform or time axis read backwards | closed set; `VUI017`; draw-command test |
| HAZ-MIRROR-002 | an anatomical image reflected, left read as right | closed set; `VUI017` |
| HAZ-MIRROR-003 | a press resolving to another control after mirroring | press resolves from the drawn arrangement; replay on both |
| HAZ-MIRROR-004 | a right-to-left screen left in the left-to-right arrangement, or the reverse | `LayoutDirectionMismatch` for the first; the second is the host's responsibility |
| HAZ-MIRROR-005 | a setting adjusted the wrong way by a reader who expects a mirrored slider | none in software; deferred to the F6 usability review |

Note (#557): ADR-091 selects the locale at run time and keeps decision 4: a right-to-left locale is refused on the left-to-right arrangement.
