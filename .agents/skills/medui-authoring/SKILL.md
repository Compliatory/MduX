---
name: medui-authoring
description: Use when authoring or reviewing a .medui screen, or discussing MduX's planned UI-description language — the grammar, component dictionary, theme tokens, text budgets, and when @safety_critical / requirement: are mandatory.
---

# MduX `.medui` authoring

Companion to § 3 ("Verified architecture summary") of [`AGENTS.md`](../../../AGENTS.md). This skill
governs the *authoring* of a `.medui` screen; for the baking mechanics behind it see
`evidence-pipeline`, and for the compliance framing of a safety-critical node see
`regulatory-citations`.

## Status: an authored screen reaches pixels, text included up to the draw

**A `.medui` lexer, AST, parser, semantic analyzer, integer-only bounded layout solver, text-budget
check, and golden-reference pass exist** in the host-tools zone (`tools/medui/`). The diagnostic
codes they emit are registered as `MEDUI-E###` (#191). The parser rejects structural violations
(#192); the analyzer checks the closed component dictionary, each field's value domain, theme-token
names, and text-key presence across every approved locale (#193); the solver flattens Vertical/Row
layout to absolute rectangles without floating-point arithmetic (#194); the budget check measures
each resolved box against the widest approved translation and each named dynamic-text source
against the font package's restricted charset (#195); and the golden pass applies the
`@safety_critical` rules and derives the reference set #16's verifier will consume (#196). The AST
keeps names unresolved.

**The back end exists now**, and this paragraph used to say the opposite. `mdux-meduic` compiles a
screen from a recipe into `generated/screen/<id>/` — the compiled package, the golden sidecar and a
bake report, byte-compared across toolchains (#198). Two emitters render that package as a `.cppm`
and a `.hpp` carrying `static_assert(screen.validate().has_value())`, so a malformed screen is a
build error rather than a startup failure (#197). A governed runtime draws one without allocating
(#199), and `mdux-medui-check` validates a single file (#200).

A font package and a text package are both baked (#235), so a screen carrying `t("STR-KEY")` compiles
end to end and its boxes are measured against the widest approved translation. Writing one means
writing three files, not one: the `.medui` source, a `recipes/text/<id>-<locale>.toml` per locale the
font approves, and the screen recipe's `[text]` table naming them — a locale the font approves with
no package listed is a build error, because a budget checked against fewer locales than were approved
is a claim nobody made.

The runtime draws a `Panel` and, given a `TextBinding`, a `Label` (#242) — the join a locale-free
compiled screen needs to reach glyphs: the font package, the text package for the locale the device
is running, and its sidecar. Without one, a label is deferred rather than refused.

It also draws the **field** a `NumericDisplay` or a `SignalTrace` reserves (#255): that node's whole
rectangle, in the single token it carries, which is exactly the pair its golden entry pins.

A `NumericDisplay` draws its **digits** and a `Clock` its **time**, given a `ReadingBinding` (#258).
Three things to know before writing either:

- **A `template:` needs a `[numericTemplates]` entry in the screen recipe**, naming what it renders
  as — `##.# mmHg`, where `#` is a digit slot. Without one the compile fails with `MEDUI-E053`,
  because a template the compiler cannot expand is one whose widest reading it cannot measure against
  your box. A unit is not typed by hand: `units` names it in the unit table (`[units]`), and the
  rendering is digits, `.` and `,`, then a space and that unit's symbol (#496).
- **The value is a fixed-point integer**, in the template's own units: `1234` under `###.#` is
  `123.4`. A value with more digits than its slots is refused, never truncated. The decimal and
  grouping separators written are the locale's, from its text package's `[numberFormat]`; every
  approved locale declares one or the screen is refused (`MDUX-X017`).
- **A `Clock` has no `color:` field**, so its tint comes from the binding rather than from your
  screen. That is the one appearance decision the runtime leaves to the host, and it is why a golden
  never pins a clock's colour.

A `StatusIndicator` draws its **state**, given a `StatusBinding` (#259). Three things to know before
you write one:

- **A bound indicator must declare `colors:`.** The field is optional in the dictionary and stays
  optional here, but a node with no per-state tint cannot be bound at all - `StatusHasNoTint`, at
  start-up. With no tint, the only thing that varies between its states is the word, and the word
  needs a locale a device may not have joined yet; an indicator that paints the same rectangle in
  every state is the failure that looks most like a working one.
- **A state is a position in your `states:` list**, not a name and not an open value. The list is
  closed by the time a device holds it, so an index past the end is `StateOutOfRange` and refuses the
  frame - never clamped to the last state, never wrapped to the first, never drawn blank.
- **Without a slot the node is deferred**, not painted in state 0. A device that has not read its
  first status yet is in a normal state, and a default one would be a reading nobody supplied.

What it draws is the state's own tint over the node's whole rectangle, with the state's word over it
when a `TextBinding` is bound - the field dimming to quarter coverage under the word, exactly as a
bound `NumericDisplay`'s does.

A `TextInput` draws its **value and caret**, given a `TextInputBinding` (#260). Four things to know
before you write one:

- **It is a grid, not a run.** Cell *k* sits at `k * cellWidth(font)`, where the pitch is the widest
  advance the font package's charset admits, so a proportional font comes out looking monospaced.
  That is the price of a placement a compiler can certify - ADR-010 decision 4 forbids a pen whose
  width is computed at run time, and a proportional field is exactly that pen.
- **`max_length` is measured against your box**, since this issue: `max_length` cells of the font's
  widest glyph plus the caret's column must fit, or the screen fails to compile with `MEDUI-E050`.
  A `max_length` past `maxFieldCells` (64) is `MEDUI-E053` instead, because no box makes it drawable.
- **Your `charset:` bounds what the device displays, since [#297](https://github.com/Compliatory/MduX/issues/297).**
  It says which code points this field's data can produce; the compiler checks the font package can
  draw all of them (`MEDUI-E053`) *and* writes the resolved ranges into the compiled node, so the
  runtime holds the field to your set and not only to the font's. A host that sends a letter to a
  digits-only field is refused. Before #297 the node carried the charset's *name* and nothing else,
  so the letter went on screen.
  - The refusal has its own name. `CharacterOutsideFieldCharset` is a character the package draws
    perfectly well that **this node never declared**; `GlyphNotInPackage` is one the font cannot draw
    at all. If you see the second, re-bake the font; if you see the first, either the host is sending
    the wrong data or your `charset:` is narrower than the field's real alphabet.
  - It is checked when a value is **bound**, not only when a frame is drawn.
    `TextInputBinding::create()` refuses the slot, which leaves the previous frame on screen and
    hands your host an error; a violation that reaches `render()` refuses the whole screen instead.
  - The box is still measured against the **font's** charset, not yours, which is conservative in the
    only safe direction: a box sized for the widest glyph the font admits holds every narrower one.
- **The value is NFC, with no combining mark** (#497, ADR-053). A host that edits through
  `FieldEditor` may type a letter precomposed or as a letter and its marks; a mark with no letter
  just typed before it, or no precomposed form, is refused. A bound value holding a mark is refused.
  A field for Vietnamese or Russian needs a font whose restricted charset holds those letters, as
  `dejavu-entry` does.
- **`mask: Masked`** draws a square for each scalar; the value is unchanged. **`TextArea`** (#488,
  ADR-054) adds `max_lines` and needs a `requirement`: a line holds `ceil(max_length / max_lines)`
  scalars, a line ends only where the operator types a break, and nothing wraps.
- **`Keyboard { layout: kbd("ID"); target: NODE }`** and **`NumericKeypad { keys: DigitsDecimal;
  target: NODE }`** type into that one field (`Keyboard` and `NumericKeypad` carry no value of their own). The recipe's `[keyboards]` lists, under `ID`, one baked
  layout per approved locale. Every key must be in the target's charset (`MDUX-X019`); the line-break
  keys of a layout are left out over a `TextInput`. Every key is a touch target: at a 420 um pitch a key
  needs 24 px of width and of height, so size the node for its widest and tallest locale.
- **`DatePicker`, `TimePicker`, `Calendar`** (#489, ADR-055) need a `source` and a `requirement`; dates are
  `YYYY-MM-DD`, proleptic Gregorian only. Field order and first day of week come from each locale's text package
  (`[calendar]` and the `clock.<format>` and `calendar.*` messages), never from the screen. The recipe's
  `[samples]` gives each one a value (`YYYYMMDD` or `HHMM`). A step carries, wraps and clamps nothing.
- **Right-to-left** (#499, ADR-056): nothing is authored. Every screen also compiles a mirrored arrangement; write
  positions as `Start`/`End`. Waveforms, readings, images, marks, ranges, entry, keypads and date controls keep their
  orientation inside the mirrored slot; an `Icon` turns only if its symbol is `directional`.
- **The screen displays; it does not edit.** No candidate window and no editing of its own. The host edits
  the value; the screen shows it. A value longer than the field, or a character the font package's
  restricted charset does not admit, refuses the frame rather than truncating or substituting — the
  charset is the bound, not the glyph table, which may carry more than it declares.

A `SignalTrace` draws its **waveform**, given a `SignalBinding` (#257) — the second join, and
the one whose inputs no artifact carries. A slot names the node's `stream_source`, a caller-owned
ring of samples, and the range those samples are read against; that range is the host's because what
a sample means in millivolts is a property of an amplifier rather than of a layout. Two things to
know before you write one: a ring past `maxSamplesPerTrace` (256) is **refused rather than
truncated**, and a bound trace dims its field so the full-tint stroke over it is visible — an unbound
one is the opaque field #255 draws, unchanged.

`Button` and `CriticalButton` draw a **face and a word**, and resolve a **press** (#261). This
paragraph used to say both were deferred because a button "has a face nothing in this project has
decided"; what decided it is in `Screen.cppm` under "Why a button's rectangle is its face". Four
things to know before you write one:

- **The rectangle is the face.** Both fill their whole box with their one `color:` token, with the
  label's word over it at full tint once a locale is bound - the field dimming to quarter coverage
  under the word, exactly as a bound `StatusIndicator`'s does. Neither is ever deferred, so a button
  is drawn on a device that has joined no locale: an unlabelled face is a control an operator can
  still find, and no face at all is one they cannot.
- **That rectangle is also the hit target.** `resolvePress(screen, x, y)` is the whole of the press
  side: it takes a surface coordinate and returns the control under it, the requirement that control
  is traced to, and either a `SystemEvent` or a `Button`'s `source:`. It resolves to the node drawn
  **last**, and every node is opaque to a press - a label positioned over a button takes the press
  and yields nothing, because firing a control the operator cannot see is worse than firing none.
- **`on_press:` is closed and `requirement:` is mandatory, and both are checked twice.** A name
  outside `{NoOp, TriggerHalt}` is `MEDUI-E034`, and a `CriticalButton` with no `requirement:` is a
  missing-required-field error; both are compile time. A screen built by hand at run time met
  neither check, so `resolvePress()` refuses such a control as `UnimplementedEvent` or
  `UntracedCriticalControl` rather than reporting a no-op. A press is the wrong place to be lenient.
- **What a press does not do is press anything.** This module resolves; the host acts. There is no
  event queue, no focus, no pressed or disabled state, and no appearance for one - those are
  decisions no artifact names and no golden pins.

Annotate a `CriticalButton` `@safety_critical(cv_check: [Bounds, ColorHash])` when you want its
position and tint pinned: the face is what makes both dischargeable, since `Bounds` reads the
rectangle as an equality and only the label's glyphs reach the full tint `ColorHash` requires.

The HTML/CSS path that used to stand in for all of this - `UiFileWatcher::loadContent()`, which
sniffed a file extension and stored the file as a string, with no parsing, layout or rendering
behind it - was deleted by
[issue #127](https://github.com/Compliatory/MduX/issues/127).

What exists now is the layer a `.medui` compiler will target: `mdux.draw` describes a frame as
bounded vertex, index and command buffers with a compiler-computed budget, and
`mdux.render.vulkan` renders one. So the compiler's job is to emit a `DrawList` and a
`DrawBudget`, not to invent a rendering path. `.medui` itself is
[issue #15](https://github.com/Compliatory/MduX/issues/15). The implementation pins the shared
contract in `medui-conformance.toml`. This skill records MduX status and integration; canonical
grammar, component semantics, diagnostics, and portable guidance live in
[`Compliatory/MedUI` at `9a57f64`](https://github.com/Compliatory/MedUI/tree/9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb) (`v0.3.0-rc.1`).
A `.medui` file builds something in MduX today, and it reaches the screen: register it with
`mdux_compile_screen()` and it becomes a committed, byte-compared artifact plus generated C++ a
device links, which the governed runtime draws and `ScreenPixelTests` compares pixel by pixel under
lavapipe. It carries text too, since #235: a `t("STR-KEY")` compiles, and the box holding it is
measured against every approved locale's widest translation. Since #242 the runtime draws it — bind
the packages with `TextBinding::create()` and a label's glyphs reach the frame.

## Grammar shape

```
Screen NeuroSense500 {
    layout: Vertical { spacing: 8px; padding: 0px; }
    surface: 1920px, 1080px;

    @safety_critical(cv_check: [Bounds, ColorHash])
    NumericDisplay {
        id: sedation-index;
        width: 512px;
        height: 512px;
        position: 1392px, 80px;
        requirement: "REQ-NS-001";
        template: "TPL-SEDATION-INDEX-160";
        source: "SEDATION_INDEX";
        color: Theme.Colors.ScoreDigits;
    }
}
```

- Sizes are `Npx` or `Fill`. `position: Xpx, Ypx` takes a node out of flow at exact absolute
  surface coordinates. A top-level positioned node must remain inside the padded content box; a
  positioned Row child must remain inside that Row's already-resolved absolute band.
- **One property per line.** The sibling implementation parses a component body line by line and
  splits each on its first `:`, so `width: 512px; height: 512px;` on one line is read as a width of
  `512px; height: 512px` and rejected. This example previously showed that form; it was condensed
  prose, not a supported shorthand, and TrustSC's own `neurosense.medui` has always had the two on
  separate lines. MduX's parser is token-based and would accept either, so a screen written this
  way stays portable in both directions - which is the reason to write it this way.
- `position` requires fixed `width` and `height`; `Fill` is flow-only, and combining them is a
  compile error in the reference implementation (#194 owns this check in MduX).
- `Row { id; height; background?; spacing? }` is a horizontal group, flattened at compile time — a
  `Row` anywhere under another `Row` is `MEDUI-E015`.
- **Local-extension containers** (A2-DRAFT-A6, never part of a conformance claim): `Column`,
  `Grid` and `Overlay` nest, to four containers deep, and are solved at compile time to absolute
  rectangles with integer arithmetic. `align` (`Start | Center | End`), `distribute`
  (`Start | Center | End | SpaceBetween`, a Column's free space) and `valign`
  (`Top | Center | Bottom`, an Overlay) use **logical** edges, never left/right. A `Grid` takes
  `columns: N` and fills equal cells row by row. Children of an `Overlay` overlap by design;
  overlap anywhere else is `MEDUI-E051`, and a later `Overlay` child may not cover a node with a
  golden reference or a `CriticalButton` (`MEDUI-E072`). A container with `background:` emits a synthetic
  `<id>-background` node, which `@safety_critical` on the container names for a golden (for `Bounds` only, children paint over the background, so `ColorHash` is `MEDUI-E073`; and a
  container annotated without a `background:` is `MEDUI-E012`, at the component name). `recipes/screen/container-layout/`
  is the committed example.
- Text is **always** `t("STR-KEY")` against an approved text package. Hardcoded strings are a
  compile error by design — the compiler validates every key against **every** approved locale and
  rejects a component whose bounds are narrower than the widest approved translation.
- Colors are `Theme.Colors.<Token>` from a governed table. An unknown token is a compile error.
- Forbidden, deliberately: loops, conditionals, recursion, runtime scripting, deep nesting.

## Component dictionary (target)

| Component | Required fields | Optional fields |
|---|---|---|
| `Row` | `id`, `height` | `spacing`, `background` |
| `Column` *(local extension)* | `id`, `width`, `height` | `spacing`, `background`, `align`, `distribute`, `requirement` |
| `Grid` *(local extension)* | `id`, `width`, `height`, `columns` | `spacing`, `background`, `align`, `requirement` |
| `Overlay` *(local extension)* | `id`, `width`, `height` | `background`, `align`, `valign`, `requirement` |
| `CriticalButton` | `id`, `requirement`, `width`, `height`, `label`, `color`, `on_press` | `position` |
| `Button` | `id`, `width`, `height`, `label`, `color`, `source` | `position`, `requirement` |
| `VulkanViewport` | `id`, `width`, `height`, `stream_source` | `position` |
| `SignalTrace` | `id`, `width`, `height`, `stream_source`, `color` | `position` |
| `NumericDisplay` | `id`, `width`, `height`, `requirement`, `template`, `source`, `color` | `position` |
| `StatusIndicator` | `id`, `width`, `height`, `requirement`, `source`, `states` | `position`, `colors` |
| `Label` | `id`, `width`, `height`, `text`, `color` | `position` |
| `Clock` | `id`, `width`, `height`, `format` | `position` |
| `Image` | `id`, `width`, `height`, `source` | `position` |
| `TextInput` | `id`, `width`, `height`, `source`, `max_length`, `color` | `position`, `charset`, `requirement` |
| `Message` *(local extension)* | `id`, `width`, `height`, `source`, `text`, `color` | `position`, `requirement` |
| `Paragraph` *(local extension)* | `id`, `width`, `height`, `text`, `color`, `max_lines`, `overflow` | `position`, `requirement` |
| `Divider` *(local extension)* | `id`, `width`, `height`, `color` | `position`, `orientation`, `requirement` |
| `Icon` *(local extension)* | `id`, `width`, `height`, `icon`, `color` | `position`, `requirement` |
| `ParameterTile` *(local extension)* | `id`, `width`, `height`, `label`, `template`, `unit`, `source`, `limits_source`, `requirement`, `color` | `position`, `typography` |
| `Card` *(local extension)* | `id`, `width`, `height`, `background` | `title`, `border`, `spacing`, `position`, `requirement` |
| `Tabs` *(local extension)* | `id`, `width`, `height`, `tabs`, `source` | `position`, `requirement` |
| `Pager` *(local extension)* | `id`, `width`, `height`, `pages`, `source` | `position`, `requirement` |
| `Menu` *(local extension)* | `id`, `width`, `height`, `items`, `targets` | `position`, `requirement` |

### `ParameterTile`

One node for a parameter: its label, its value with the unit, its high and low limits and its alarm state, in an
arrangement solved from the rectangle (at least 80 px high). `template:` names a `[numericTemplates]` entry whose
rendering ends with the symbol of `unit:`; `[samples]` gives it `value,low,high`. The host binds a `ParameterSlot`;
absent parts draw nothing, and an alarm is never drawn without its `STR-ALARM-*` word, so the screen's text packages
carry those three keys. [ADR-064](../../../docs/adr/ADR-064-parameter-tile.md); `recipes/screen/tile-panel/` is the
example.

### `Message` and locale clocks

A `Message`'s `text:` names a key of the text recipes' `[messages]` (one value per plural form, with
`{slot}` placeholders) described by `[slots]` (`number`, `count` or `variant`). Every locale declares
the same slots in the same order and places them as its grammar needs; the host binds one integer per
slot through a `ReadingSlot`'s `values`. Locale clocks come from `[calendar]`. Both are drawn in the
Body font only, and the device formats nothing. See ADR-051; `recipes/screen/locale-panel/` is the
example.

A screen with either one declares `[samples]` in its recipe: parallel `nodes` and `values` (comma-separated
whole numbers; one entry per `NumericDisplay` and `Message`), and `clock` (`YYYY-MM-DDTHH:MM:SS`) with
`clockColor` when it has a `Clock`. `mdux-verify-ui` draws those fixed values in every approved locale.

### `Paragraph` and `Divider`

```
Paragraph {
    id: advice;
    width: 480px;
    height: 44px;
    text: t("STR-EM-ADVICE");
    color: Theme.Colors.Title;
    max_lines: 2;
    overflow: Ellipsis;
}

Divider { id: rule; width: 480px; height: 2px; color: Theme.Colors.Neutral; }
```

`overflow` is `Refuse` or `Ellipsis`; `orientation` is `Vertical` or `Horizontal` (the default). Lines
are never computed from the screen: the text recipe breaks a key with `[wrap]`, and a locale needing more
than `max_lines` lines, or more height than the box, is `MEDUI-E050`. `Ellipsis` also needs the key in the
text recipe's `[elide]` table, with `maxLines` equal to the paragraph's `max_lines`:

```toml
[elide]
keys     = ["STR-EM-ADVICE"]
maxLines = [2]
```

A shortened run is refused (`MDUX-X003`) in any other component, under `Refuse`, and on a
`@safety_critical` node, which may not declare `Ellipsis` at all. Read each locale's shortened text before
shipping it: the cut falls after a whole word, which says nothing about whether the sentence still means
the same (ADR-035). The committed example is `recipes/screen/paragraph-panel/`.

### `Icon`

```
Icon {
    id: caution;
    width: 48px;
    height: 48px;
    icon: icon("warning");
    color: Theme.Colors.Title;
}
```

The screen recipe approves the symbol packages, and must declare `[contrast]`: a symbol is held to the
text minima.

```toml
[icons]
packages = ["generated/icon/ui-symbols/package.json"]
```

An unknown symbol is `MEDUI-E035`. `width` and `height` must be a size the symbol was baked at
(`MDUX-X004`): nothing is scaled, and spacing around a symbol is the layout's. To add a symbol or a size,
write a bitmap of `#` and `.` whose ink reaches all four edges, list it in `recipes/icon/<id>.toml` with
its licence, origin and `directional` flag, add it to the `mdux_bake_artifact()` sources and run
`mdux-bake-update`. An `Icon` has no state and binds nothing (ADR-036). The committed example is
`recipes/screen/icon-panel/`.

## Choice controls (local extensions, ADR-037)

`Checkbox` and `ToggleButton` take `label`; `Switch` takes `states: [t("..."), t("...")]`, off then on;
`RadioGroup` and `SegmentedControl` take `options: [...]`, at most eight, and a `RadioGroup` may say
`orientation: Horizontal` (it is `Vertical` otherwise). All five require `source`, `requirement` and
`color`, the face their words and marks are drawn on in the paired ink, so they need a `[contrast]` table.

Each option needs a cell of at least 24px of height and enough width for its mark and word
(`MEDUI-E051`); a segment or toggle button also needs room for the bar under its word, so give it about
40px. A wrong list length is `MDUX-X005`, and a repeated key, or two keys that read the same in a locale,
is `MDUX-X006`. The host binds the value (`ChoiceBinding`); the screen never states one. The committed
example is `recipes/screen/choice-panel/`.

## Range controls (local extensions, ADR-038)

`Slider` and `Stepper` take `source`; a `RangeSlider` takes `low_source` and `high_source`. All require
`requirement`, `min`, `max`, `step`, `unit: unit("ID")` and `color`; a `Stepper` also `wrap: Stop` or
`wrap: Wrap`, and a slider may say `orientation: Vertical`. The three numbers have the same number of
fraction digits (`min: -5.0; max: 12.5; step: 0.5;`), and a contradiction among them is `MDUX-X007`.

The unit is an entry of the unit table the recipe names in `[units]` (`mdux-unitbake`; one unit per
quantity). A slider needs at least one pixel of track per step and about 48px of height, a `RangeSlider`
twice that, a `Stepper` about 40px (`MEDUI-E051`). The host binds the value (`RangeBinding`) in counts of
the last digit; an impossible one is refused. The committed example is `recipes/screen/range-panel/`.

## List controls (local extensions, ADR-043)

`Dropdown`, `WheelPicker` and `OptionList` take `options: [...]` (at most 32), `source`, `requirement`,
`visible_rows` (1 to 8, odd on a `WheelPicker`) and `color`; an `OptionList` also `selection: Single` or
`Multiple`, and `Multiple` requires `max_selected` (`MDUX-X009`). Rows need 24px of height
(`MEDUI-E051`): an `OptionList` is its rows plus a 24px pager if paged, a `WheelPicker` its rows plus
two 24px buttons, and a `Dropdown` node is one row. A `Dropdown` opens below its node, else above, and
its list may not cover a critical control, live data or a verified node (`MDUX-X010`). The host binds
the selection, page and open state (`SelectionBinding`). The committed example is
`recipes/screen/selection-panel/`.

## Button families and hold-to-repeat (local extensions, ADR-044)

`IconButton` takes `icon: icon("...")`, a required `label`, `label_placement: Below` or `End`, `source` and
`color`; the compiler picks the largest baked symbol that fits (`MDUX-X004` if none), and the recipe
declares `[icons]`. `ButtonGroup` takes `labels: [...]` (at most 32), `columns`, `source` and `color`; the
labels must fill the matrix (`MDUX-X007`) and cells be 24px high (`MEDUI-E051`). `Button`, `IconButton`
and `Stepper` may state `repeat: Repeat` with `repeat_delay:` (250 ms to 10 s) and `repeat_interval:`
(100 ms to 10 s), for example `500 ms` and `200 ms` (`MDUX-X009` if one is missing); never on a
`CriticalButton` or a `@safety_critical` node (`MDUX-X011`). The host drives it with `HeldRepeat`. The
committed example is `recipes/screen/button-panel/`.

## Scalar indicators (local extensions, ADR-045)

`ProgressBar` and `Bar` take `source`, `min`, `max`, `color` and an optional `orientation`; `ArcGauge` adds
`start_angle` (0 to 359) and `sweep_angle` (1 to 360). `Bar` and `ArcGauge` take `zones: [zone(LOW, HIGH,
Theme.Colors.<Token>), ...]`: half-open, inside the range, disjoint (`MDUX-X012`), at most 8. `Scale` takes
`min`, `max`, `major_step`, `minor_step`, `shape: Linear` or `Radial`, `labels: None` or `Major`, `color` and
optional `zones`; at most 101 ticks (`MDUX-X013`). `ActivityIndicator` takes `color` and is static. Numbers
share the fraction digits of `min`. The host binds values with `ScalarBinding`; outside the range is refused.
A node with `zones` takes no `ColorHash`. The committed example is `recipes/screen/scalar-panel/`.

## Charts (local extensions, ADR-046)

`LineChart` takes `source`, `series` (1 to 4), `max_points` (1 to 256), `x_min`, `x_max`, `y_min`, `y_max`,
`colors` (one per series, `MDUX-X005`) and `axis_color`; `ScatterChart` the same with one `color` and no
`series`; `BarChart` takes `categories: [t("KEY"), ...]` (at most 12) in place of `max_points` and the x range,
and its y range holds zero. Optional: `grid: None`, `Major` or `MajorMinor`, and `requirement`. A chart draws
numbers, so the screen needs a font, text packages and contrast minima; series colours meet them too. Size the
node generously: the margins around the plot are fixed (`MEDUI-E051`). The recipe's `[budget]` must hold every
series full (`MDUX-X013`). The host binds a `ChartSlot` per series; a point with `present = false` is a gap. A
chart draws no legend: name the series with `Label`s. The committed example is `recipes/screen/chart-panel/`.

## Trends (local extension, ADR-079)

`TrendChart` takes `source`, `series` (1 to 4), `max_points` (1 to 256), `time_span` (whole minutes, 5 min to
24 h), `time_format: TimeSeconds` or `Time12`, `max_interval` (whole seconds, at most the span: two samples
further apart are not joined), `y_min`, `y_max`, `colors` (one per series), `axis_color`, and optionally `grid`,
`markers: [t("KEY"), ...]` (at most 8, drawing distinct text in every locale, `MDUX-X056`) and `requirement`.
Neither `max_interval` nor `time_format` has a default. Time runs left to right in every arrangement. The node
needs room for the time labels and the dates, and for four event rows when it declares markers (`MEDUI-E051`).
The host binds one `TrendSlot` per node: the right edge as an instant and its civil time, samples in time order
inside the span, each `Measured` or `Missing`, and at most four events. Anything else refuses the frame.
Nothing is drawn where there is no data. The committed example is `recipes/screen/trend-panel/`.

## Time-critical displays (local extensions, ADR-080)

`Timer`, `Countdown` and `Stopwatch` take `source`, `format: MinutesSeconds` (to 99:59) or `HoursMinutesSeconds`
(to 99:59:59), `color` and optionally `requirement`. A `Countdown` shows remaining time, a `Timer` and a
`Stopwatch` elapsed time. The node needs room for the digits beside two marks (`MEDUI-E050`), and the screen a
font, text packages, contrast minima and, in the recipe, `[samples]` in milliseconds for each display. The host
binds a `DurationSlot`: meaning, run state (`Running`, `Stopped`, `Expired`) and milliseconds. Nothing counts on
the device; a value past its format refuses the frame. The committed example is `recipes/screen/timer-panel/`.

## Device status (local extension, ADR-081)

`DeviceStatus` takes `kind: Battery`, `Mains`, `Connectivity`, `SignalQuality` or `Storage`, `source`, `requirement`,
`states: [t("KEY"), ...]` (at most 8), `icons: [icon("ID"), ...]` and optionally `colors: [Theme.Colors.<Token>, ...]`,
one entry per state in each list. The screen's recipe names the symbol package under `[icons]`. Two states may not
share a word in any locale or a symbol drawing (`MDUX-X057`; `MDUX-X002` if their tints differ). The host binds a
`StatusSlot`. With none, or a data quality other than `Valid`, the face is empty: do not rely on it to say "fault".
The committed examples are on `recipes/screen/gallery-readings/`.

## Patient identity (local extension, ADR-082)

Mark every screen that shows or changes patient data with `@patient_data` before `Screen`; it then needs one
`PatientBanner` (`MDUX-X058`). The mark is yours: nothing infers patient data. `PatientBanner` takes
`fields: [Name, DateOfBirth, Identifier]` (`Name` and at least one other, `MDUX-X059`; drawn in that order),
`source` and `requirement`. The recipe's `[patientBanner]` gives `nameCharset`, `nameCells`, `identifierCharset` and
`identifierCells`, the charsets being `[dynamicText]` entries. Text packages need `STR-PATIENT-NAME`,
`STR-PATIENT-BIRTHDATE`, `STR-PATIENT-ID`, `STR-PATIENT-UNCONFIRMED` and `STR-PATIENT-UNAVAILABLE`, the last two
distinct (`MDUX-X060`). Put nothing over or under the banner (`MDUX-X061`), and give every screen of a product the
same shape of banner (`MDUX-X062`). The host binds a `PatientSlot`: name, identifier, civil date of birth and
`confirmed`. A value that does not fit is refused, never cut. The committed example is `recipes/screen/patient-panel/`.

## Screen lock (local extension, ADR-083)

`ScreenLock` stops a screen taking input until a deliberate gesture. It takes `width`, `height` (160 x 136 or more),
`mode: Lock` or `Cleaning`, `unlock: HoldToUnlock` or `SlideToUnlock`, `hold` (1000 to 10000 ms in steps of 20, under
`HoldToUnlock` only), `label`, `source` and `requirement`; no `@safety_critical`. Text packages need
`STR-LOCK-LOCKED`, `STR-LOCK-CLEANING` and `STR-LOCK-RELEASE`, none reading like another or like the label
(`MDUX-X066`). Give it its own space: one per screen and nothing over it (`MDUX-X063`). In a product it goes on the
frame or on the only screen (`MDUX-X064`). A slide has no keyboard path (`MDUX-X065`). While locked nothing answers,
a `CriticalButton` included. The host holds the state (`LockBinding`), unbound meaning locked, passes every event to
`LockGate` first and passes the binding of the package that holds the lock to everything that takes input, whichever
package that call is given, and to `render()`. No input call defaults it; without a lock, `LockBinding::unbound()`. The committed examples are
`recipes/screen/lock-panel/` and `recipes/screen/lock-cleaning-panel/`.

## Region selector (local extension, ADR-084)

`RegionSelector` is a baked picture with a closed set of named, traced hit regions. It takes `width`, `height`,
`image: img("...")`, `source`, `requirement` and `regions: [region("KEY", x, y, width, height, "REQ"), ...]` (at
most 16). `width` is the picture's width and `height` the picture's height plus 32 px, where the selected region's name
is drawn. The first member of a region is a text key written as a string: it names the region and is what a press
reports, with the region's requirement. Rectangles are in picture pixels, at least 32 px a side and the touch
profile's minimum (`MDUX-X070`, `MDUX-X015`), inside the picture (`MDUX-X068`) and never sharing a pixel
(`MDUX-X067`); names must differ in every locale (`MDUX-X069`). Neither the picture nor a region is mirrored in a
right-to-left arrangement. The host binds the selected index with `ChoiceBinding` (unbound shows none) and passes the
`ImageBinding` to `render()`, `resolvePress()`, `resolveProductPress()` and `KeyboardOperator::showImage()`: without it
nothing is drawn and nothing answers. The committed example is `recipes/screen/region-panel/`.

## Tables and lists (local extensions, ADR-047)

`Table` takes `source`, `columns: [t("KEY"), ...]` (at most 6), `column_kinds: [Text, Numeric, State]` (one
per column, `MDUX-X005`), `max_rows` (at most 64), `rows_per_page` (at most 12 and no more than `max_rows`,
`MDUX-X007`) and `color`; `List` takes `item_kind` in place of the columns. Declare what the kinds use:
`texts: [t(...)]`, `templates: ["COUNT"]` (one per `Numeric` column, from `[numericTemplates]`) and
`states: [t(...)]`. A row is 24 px, a header 26, a pager (only where `max_rows` exceeds `rows_per_page`) 24,
and a column at least 72 px wide (`MEDUI-E051`). The screen needs a font, text packages and contrast minima,
and a budget holding a full page. The host binds a `TableSlot` of exactly `rows * columns` cells and pages with
`tablePage()`. The committed example is `recipes/screen/table-panel/`.

## Machine-readable marks (local extensions, ADR-048)

`QrCode` takes `payload` and `error_correction` (`L`, `M`, `Q`, `H`); `Barcode` takes `payload` and
`symbology` (`Code128`, `GS1_128`). The payload is a fixed string of printable ASCII, encoded by the
compiler: at most version 10 for a QR symbol, 48 data characters for a barcode, and a GS1 payload written
`(01)09506000134352(10)LOT42` with correct check digits. The quiet zone is inside the node, so size it for
the grid plus 8 modules (QR) or 20 modules (barcode width) at a whole number of pixels each (`MDUX-X014`).
A mark is black on white in every theme and takes no `color`. The committed example is
`recipes/screen/mark-panel/`.

## Grouping (local extensions, ADR-070)

`Card` is a framed container: a ground, an optional `title:` and an optional `border:` (a `Theme.Stroke` token). It is
not the `<id>-background` node a `Row` background synthesises, whose kind is `Panel`.

`Tabs` (2 to 8 titles in `tabs:`, one per child) and `Pager` (`pages:` equal to the child count, 2 to 16) show one child
at a time. Every child is a `Column`, `Grid`, `Overlay` or `Card`, and all of them are compiled and verified. The host
binds the page shown (`PageBinding`); an index past the children is refused, no binding shows no page, and a pager does
not wrap. A screen holds one `Tabs` or `Pager` (`MDUX-X040`). A hidden page may not hold what the operator must always
see or be able to reach: a safety-critical node, a measured or alarmed value, or an alarm region (`MDUX-X039`), nor an
on-screen key typing into another page (`MDUX-X041`). The committed examples are `recipes/screen/grouping-panel/` and
`recipes/screen/pager-panel/`.

## Menus (local extension, ADR-071)

`Menu` takes `items` (text keys) and `targets` (`screen("...")`), one target per item (`MDUX-X005`), at most 32
(`MDUX-X013`), each reading differently (`MDUX-X006`). Every target must be a screen of the product (`MDUX-X042`); a
submenu is a screen holding another `Menu`. A row is 56 px; where the items do not all fit the menu pages them, with
the pager's strip below, and the host binds the page (`PageBinding`, unbound shows the first). `requirement` is
optional. The committed example is `recipes/screen/gallery-menus/`.

## Drawers (local extension, ADR-072)

`Drawer` takes `width`, `height`, `edge` (`Start` or `End`, mirrored right to left) and `source`, holds children as a
`Column` does, and takes an optional `requirement`, `spacing` and `Fade` transition. It is an unpositioned direct
child of an `Overlay`, with nothing painted over it and clear of every node of the product's frame; a frame screen or a modal layer holds none (`MDUX-X043`). It may not lie over a node that must stay visible
(`MDUX-X010`) or hold one (`MDUX-X039`), and a screen has one of `Tabs`, `Pager`, `Drawer` (`MDUX-X040`). The host
opens it with a `PageSlot` at page 0; while open, a press elsewhere asks to close it and only a `CriticalButton`
beneath still resolves. Committed examples: `recipes/screen/drawer-panel/` and `recipes/screen/gallery-drawers/`.

## Quantity entry (local extension, ADR-076)

`QuantityInput` takes `width`, `height`, `source`, `requirement`, `template`, `unit`, `hard_min`, `hard_max`,
`confirm: ReadBack` and optionally `soft_min`, `soft_max`. The four limits are written with the template's fraction
digits, non-negative, `hard_min < hard_max` and the soft limits inside (`MDUX-X007`). The template is `#+(.#+)? SYMBOL`
of at most nine digits and writes the declared unit (`MDUX-X048`). Exactly one `NumericKeypad` targets it,
`DigitsDecimal` with a fraction and `Digits` without, not inside a page, drawer or dialog (`MDUX-X049`). Every approved text package carries the seven
`STR-QUANTITY-*` words, all different (`MDUX-X050`). It is not placed on a page, step, drawer or dialog (`MDUX-X039`)
or on a frame screen or modal layer (`MDUX-X051`). It has no golden colour: use `cv_check: [Bounds]`. The host drives
a `QuantityEntry` and applies only the `QuantityCommit` it returns. Committed examples: `recipes/screen/quantity-panel/`
and `recipes/screen/gallery-quantities/`.

## Paired alarm limits (local extension, ADR-077)

`LimitEditor` takes `width`, `height`, `low_source`, `high_source`, `requirement`, `min`, `max`, `step`, `unit` and
`color`, all required. The range follows `Slider`'s rules and the two sources differ (`MDUX-X007`). It needs height for
two limits, a status row and the answers: 232 px is enough. It is not placed on a page, step, drawer or dialog
(`MDUX-X039`) or on a frame screen or modal layer (`MDUX-X053`). Every approved text package carries the seven
`STR-LIMIT-*` words, all different (`MDUX-X052`). Use `cv_check: [Bounds]`. The host binds `{low, high}` (`low < high`,
on the grid), drives a `LimitEntry` and applies only the `LimitCommit` it returns. Committed examples:
`recipes/screen/limit-panel/` and `recipes/screen/gallery-limits/`.

## Swept waveforms (local extension, ADR-078)

`SweepWaveform` takes `width`, `height`, `stream_sources`, `labels`, `colors`, `sweep` (1 to 60 s), `erase_bar` (4 px
to a quarter of the sweep) and `grid`, and optionally `requirement`. One to eight channels, the three lists equally
long, streams and names all different (`MDUX-X005`, `MDUX-X006`, `MDUX-X013`, `MDUX-X055`). `grid: Calibrated`
requires `grid_time` and `grid_amplitude` (per square), `grid_square_mm`, `unit` and `amplitude_min`, plus the
recipe's `[panel]` and `[units]`; its sweep is then `sweep / grid_time` squares wide and a node that cannot hold it is
`MDUX-X054`. `grid: None` takes none of those, and the host gives a range with the samples. Every approved text package
carries `STR-SWEEP-FROZEN`. The host binds timed samples, and `frozenAtUs` to freeze a channel. Use
`cv_check: [Bounds]`. Committed examples: `recipes/screen/waveform-panel/` and `recipes/screen/gallery-streaming/`.

## Confirmed actions (local extension, ADR-075)

`ConfirmAction` is for an action one press must not perform. It takes `width`, `height`, `label`, `color`, `mode`,
`on_press` and `requirement`, and exactly what its mode needs: `mode: TwoStep` takes `confirm_label` (a different word
from `label`, else `MDUX-X046`) and `timeout` (2000 to 30000 ms), `mode: HoldToConfirm` takes `hold` (1000 to 10000 ms),
`mode: SlideToConfirm` takes neither; durations are multiples of 20. A missing member is `MDUX-X009`, a foreign one
`MDUX-X007`, `repeat` is `MDUX-X011`. A slide has no keyboard path, so a screen declaring `focus_order` or
`initial_focus` refuses it (`MDUX-X047`). Placement and touch size are those of a `CriticalButton`. A press carries no
event: the host drives a `ConfirmGate` and acts only on the `ActionTrace` it returns. Committed examples:
`recipes/screen/confirm-panel/` and `recipes/screen/gallery-confirms/`.

## Transient notices (local extension, ADR-074)

`Toast` takes `width`, `height`, `messages` (1 to 16 distinct text keys), `source`, `queue` (1 to 8) and `duration`
(2000 to 60000 ms in steps of 20), and optionally `transition: Fade`, `fade_duration` and `easing` together. It is
**never** for safety information: `@safety_critical` or `requirement` on it is `MDUX-X044`; use `AlarmBanner` or
`AlarmList`. It is the screen's only one, an unpositioned child of an `Overlay`, with nothing drawn over it
(`MDUX-X045`), and it shares pixels only with static, unverified content (`MDUX-X010`). The host posts into a
`NoticeQueue`; a full queue drops the newest and counts it. Committed examples: `recipes/screen/toast-panel/` and
`recipes/screen/gallery-toasts/`.

## Guided flows (local extension, ADR-073)

`Wizard` takes `width`, `height`, `steps` (2 to 8 text keys), `source` and `requirement`, optionally `spacing` and a
transition, and holds one container a step, in step order. Only the current step is shown. The strip at its top shows
every step, a box for done or not done, and a bar under the current one; the back and forward buttons are at its foot.
The host binds `{page, completed}`: back is always allowed, forward only when every step up to the current one is
complete. What `MDUX-X039` refuses on a page it refuses in a step, and a screen has one of `Tabs`, `Pager`, `Wizard`,
`Drawer` (`MDUX-X040`).

`Checklist` takes `width`, `height`, `items` (1 to 8 text keys), `source`, `requirement` and `color`. One mark an item,
as a `Checkbox` draws it; the host binds one boolean or nothing per item, and nothing bound is no mark.

## Dialogs (local extensions, ADR-061)

`Dialog` takes `title` (a text key), `buttons` (a `dialog_buttons` member, the closed set of answers), `source`,
`requirement` and its own children; `MessageBox` is the form with a `text` key instead of children. A screen holds one
dialog, only on a screen a product places as a modal layer, and its answer closes that layer. `Cancel` from the
keyboard answers only a set that has it. The committed examples are `recipes/screen/gallery-dialog/` and
`recipes/screen/gallery-message/`.

## Alarm presentation (local extensions, ADR-062)

`AlarmBanner` and `AlarmList` take `source`, `requirement` and `messages: [t("..."), ...]`, a closed list; `AlarmList`
also takes `max_rows`. The host reports each alarm's priority (`AlarmPriority`), message position and acknowledged
state, in the order shown. Nothing may overlap an alarm region (`MDUX-X034`), flashing follows injected time and
reduced motion does not stop it, and every approved locale carries the priority words `STR-ALARM-HIGH`, `-MEDIUM`
and `-LOW`. `on_press: AcknowledgeAlarm` and `PauseAudio` ask the host to act. The committed example is
`recipes/screen/alarm-panel/`. No conformity to IEC 60601-1-8 is claimed.

## Closed named values: `format:` and `on_press:`

Two fields take a member of a fixed set rather than any identifier. The sets are the shared
contract's (MEDUI-DEC-006), not this compiler's, so the same spellings hold for every
implementation.

| Field | Component | Members | Renders |
|---|---|---|---|
| `format` | `Clock` | `TimeSeconds` | `HH:MM:SS` |
| | | `DateTimeSeconds` | `YYYY-MM-DD HH:MM:SS` |
| | | `Time12`, `DateNumeric`, `DateAbbreviated`, `DateFull` *(local extension)* | each locale's `[calendar]` |
| `on_press` | `CriticalButton` | `NoOp` | nothing |
| | | `TriggerHalt` | the host's halt path |

A well-formed identifier outside the set is **`MEDUI-E034`**, not `MEDUI-E033`. The distinction is
worth knowing because the fix differs: `MEDUI-E033` means the *kind* is wrong (`format: 42`), while
`MEDUI-E034` means the kind is right and only the membership is wrong (`format: HH_MM`).

Because the renderings are fixed above, a clock's box is **measured** rather than declared: the
compiler knows a `TimeSeconds` clock draws eight glyphs and checks them against the node's bounds.
There is no product-supplied table to configure, and a box too narrow for the format is a compile
error.

`charset:` on `TextInput` stays an open **name in the source** — it resolves against the character
sets a build bakes, which the contract does not enumerate. What the *compiled node* carries is the
resolved set as well as the name (#297), so the device enforces it without a table shipped beside the
screen. Write the sets in your screen recipe's `[dynamicText]` table, repeating a name to give it
more than one run of code points:

```toml
[dynamicText]
names           = ["PATIENT-ID", "PATIENT-ID"]
# Decimal: the TOML subset has no hex. 48..57 is U+0030..U+0039, 65..90 is U+0041..U+005A.
firstCodePoints = [48, 65]
lastCodePoints  = [57, 90]
```

The ranges must not overlap, and the compiler refuses the recipe naming the entry if they do. The
resolved set lands in the committed `package.json`, so widening what a field will accept is a re-bake
and a reviewable diff rather than a change in a table nobody reads.

What the field's box must *hold* is still measured against the font package's own charset, for the
reason the `TextInput` notes above give.

## `@safety_critical` — when it's mandatory, and when it's automatic

`@safety_critical(cv_check: [Bounds, ColorHash])` on the line before a component emits a golden
reference (`nodeId`, `bounds`, `textKey?`, `colorToken?`, `cvChecks`) that the rendered-truth
verifier checks against. Rules:

- **A safety-critical component must carry an explicit `requirement:`.** If you're annotating a
  node with `@safety_critical` and it has no `requirement:` field, something is wrong — either the
  annotation or the missing requirement.
- **Any node with an explicit `position:` gets an automatic `Bounds` golden reference**, even
  without `@safety_critical` — a declared position is a safety-relevant claim by itself.
- **A node with both gets exactly one merged entry** (deduplicated `cvChecks`), never two.
- Dynamic content (`NumericDisplay`, `StatusIndicator`, `Clock`, `SignalTrace`) pins its *bounds*
  and *color* but never its varying value — and a `StatusIndicator` carries one colour per state, so
  `ColorHash` is refused for it and only its bounds can be pinned — the golden reference says **where** critical content
  must appear and in what tint, not what the live number is.

## Themes

A colour is written `Theme.Colors.<Token>` and means a *name*; which colour it is depends on the
theme a device selects. A screen approves a closed, ordered set of baked themes in its recipe
(`[themes] packages = [...]`, selector order), and nothing in the `.medui` source changes. Spacing,
radius, stroke and typography tokens (`docs/medui/grammar.json`, `themeFamilies`) are compile-time
constants shared by every theme and cannot yet be written in a screen; read
[ADR-030](../../../docs/adr/ADR-030-theme-tokens-and-baked-themes.md) before relying on one.

## Stated data quality

A recipe may declare that the screen takes no unstated data quality
([ADR-063](../../../docs/adr/ADR-063-stated-data-quality.md)):

```toml
[dataQuality]
stated = true
```

`render()` then refuses a frame unless the host states a `DataQuality` for every node that can show one
(`grammar.json`, `dataQuality.applicability`) and every table cell holding a value. A scenario states `quality
<node> Valid` before its first frame.

## Required snapshot

A recipe may declare that every frame of the screen needs a complete snapshot of its bound values
([ADR-094](../../../docs/adr/ADR-094-frame-snapshot-identity-and-the-frame-boundary.md) decision 4):

```toml
[snapshot]
required = true
```

The compiled package then carries `requiredSlots`: one entry per node that reads a bound value, in node order, naming
the node and the binding it reads from (`Reading`, `Time`, `Status`, `Signal` and the others of `SlotKind`). The set of
nodes is the one that shows a data quality, and a `Table` or `List`. A selection, a range value, an entry field, a page
and a state are never in it. The table is refused on a screen where no node reads a bound value, and `required = false`
is refused: leave the table out. A screen without the table keeps its bytes.

On such a screen `render()` draws only from a `FrameSnapshot` the host joined over stamped bindings, so every host of
the screen must bind one: `infusion-device` is the committed example and `InfusionApp` its host. `mdux-preview` treats
the fixture as the snapshot, so the fixture must bind every listed node. The scenario replay binds no snapshot: do not
declare the table on a screen a scenario replays.

## Text contrast

A screen that draws text declares its minima in its recipe, in hundredths; there is no default
([ADR-033](../../../docs/adr/ADR-033-declared-text-contrast-minima.md)):

```toml
[contrast]
textCentiRatio           = 450
safetyCriticalCentiRatio = 455   # @safety_critical nodes; never below textCentiRatio
```

`mdux-meduic` holds every text, in the governed palette and every approved theme, to that figure and
reports `MDUX-X001` (a local extension) with the node, both colours, the theme and the ratio.
`mdux-verify-ui` then measures the rendered pixels. Text over an `Image`, a `VulkanViewport` or a
`SignalTrace` needs an opaque panel under it. A `Clock`'s colour is the host's and is not checked. The
committed figures are not clinically validated.

**Colour is never the only carrier of a state** (ADR-034). Two `StatusIndicator` states whose `colors:`
differ must read differently in every approved locale; the same key twice, or two keys whose
translations draw alike, is `MDUX-X002` (a local extension). `mdux-medui-check` finds the first from the
file; only a compile through a recipe finds the second. Each component's non-colour carrier is in
`docs/medui/grammar.json` under `stateCarriers`.

## The contract as a file, rather than as this document

`mdux-meduic --grammar` writes the whole language as canonical JSON, and
[`docs/medui/grammar.json`](../../../docs/medui/grammar.json) is that output committed. Read it
rather than this skill when you want the *set* of something — every component, every field a
component admits and whether it is required, every field domain and its written form, both closed
named-value sets, every theme token, and every diagnostic with its summary and fix hint.

Every one of those sections is **read off the compiler's own tables**, so what `--grammar` prints is
never stale: adding a component or a theme token changes the emitted document with nobody editing
anything. The committed file is a separate thing — a snapshot an agent can read without building —
and a snapshot can be stale in a working tree. `medui-grammar-committed-copy-is-current` *detects*
that, it does not prevent it: a file edited or left behind is caught the next time the suite runs,
not at the moment something reads it. If it matters that you have the current one, run
`mdux-meduic --grammar` rather than trusting the checkout.

The one written section is `productions`, the EBNF, and it carries executable examples — sources the
compiler accepts, and sources it rejects with the code each rejection must produce — which a test
runs through the real front end. What that buys is worth knowing precisely: the examples are
verified, the EBNF prose is checked only as far as they reach. What *is* checked mechanically is
that no rule refers to a form the document leaves undefined, so the contract is at least closed.

`mdux-meduic --explain MEDUI-E034` answers for one code:

```console
$ mdux-meduic --explain MEDUI-E034
MEDUI-E034 [error] a named value is outside the closed set its field admits
  fix: use one of the members the shared component model lists for this field. This is not
  MEDUI-E033: the value is a well-formed identifier, so its kind is right and only its
  membership is wrong
```

A code no row names exits 2 and says so, rather than printing an empty explanation — so a script can
tell "this code means nothing here" from "this code means nothing".

## Checking a file without a full build

```console
mdux-medui-check path/to/screen.medui [--format=json|text]
```

Validates one file and writes nothing. Exits non-zero when anything of error severity was found, so
it drops into a pre-commit hook or an agent loop as it stands. `--format=json` emits the same
envelope every MduX tool emits (#118), so a finding is `{file, line, column, code, severity,
message, fixHint}` rather than prose to parse.

**What it checks:** the grammar, the closed component dictionary, each field's value domain,
hardcoded strings in localizable fields, theme tokens against the governed table, the
`@safety_critical` rules including an unknown `cv_check` — and, when the file declares a `surface:`,
bounded layout with its overflow and containment rules plus the golden set that follows.

**What it cannot check, and says so.** Text keys and text budgets need the approved locales a recipe
names, and a single file names none. Rather than reporting every `t("STR-KEY")` as absent from every
locale — a vacuous truth dressed as a finding — the checker skips those and emits a note, `MDC001`.
A screen with no `surface:` gets `MDC002` for the same reason: layout, overflow and golden bounds
went unchecked. `MDC003` is the same statement for `img()` and `template:` identifiers: a standalone
file names no recipe, so there is no baked image-package or numeric-template table to resolve them
against and `MEDUI-E035` could not run. Notes do not fail the run; they are what makes a clean
result visibly *partial* rather than silently so.

For the three it cannot cover, compile the screen through `mdux-meduic` with a recipe carrying a
`[text]` table and the image/template approvals it references: that checks every key against every
approved locale, every box against the widest translation of the text it holds, and every resource
identifier against what the product baked.

## Touch targets (local extension, ADR-049)

A screen with anything to press needs two recipe tables, with no defaults:

```toml
[panel]
pixelPitchMicrometres = 420   # from the panel's data sheet

[touch]
profile = "standard"          # or "gloved"
```

`MDUX-X015` refuses a pressable rectangle below the profile's size, two controls closer than its spacing,
options of one control whose centres are closer than size plus spacing, and a target partly under a later
node. `@safety_critical` and `CriticalButton` get the stricter figures. Paging and step buttons are 24 px
high and fixed, so a fine-pitch panel cannot use the paged controls.

## Legibility (local extension, ADR-050)

A screen that draws text declares its panel and the distance it is read from; neither has a default:

```toml
[panel]
pixelPitchMicrometres = 420

[viewing]
distanceMillimetres = 700
```

`MDUX-X016` refuses a text whose cap height, measured in the baked font that draws it, is below 16 arc
minutes at that distance (20 for `@safety_critical` and `CriticalButton`), and any script with no
recorded figure. Use a larger typography role. The figures are provisional and not clinically validated.

## Role-gated controls (local extension, ADR-085)

`@roles(clinician, service)` before a leaf control (`Button`, `IconButton`, `Label`, `Paragraph`, `Divider`,
`Checkbox`, `Switch`, `ToggleButton`, `Slider`, `Stepper`) restricts it to those roles of the closed set the recipe
declares in `[roles] names = [...] active = "..."` (two to eight names, `[a-z][a-z0-9]{0,15}`). Compile once per role,
each with its own package id ending in `-<role>`; a gated node is absent from the other variants and its slot stays
empty. Refused: an unknown role (`MEDUI-E035`), a bad table or id (`MDUX-X071`), an empty list (`MDUX-X072`), a repeat
(`MDUX-X073`), and a gate on a `CriticalButton`, `@safety_critical` node, container, alarm or the initial focus
(`MDUX-X074`). A product states `[product] role` (`MDUX-X075`). The host passes `LockBinding::operatingAs(role)` to
every call. The committed example is `recipes/screen/role-panel/`.
