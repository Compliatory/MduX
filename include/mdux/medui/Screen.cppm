// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-22
//
// MduX — mdux.medui.screen
// Role: The governed screen runtime: a compiled screen becomes draw commands, with no allocation, no parsing and no
//       work a device cannot bound before it runs.
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only, no Vulkan, no windowing)
// Compliance: ADR-005 Error handling and exceptions policy (Result-returning, noexcept)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// Compliance: ADR-012 What a compiled screen emits, and which parts are committed
// LLM: Read ADR-011/012 and tests/medui/ScreenNoHeapTests.cpp. render() must stay inside the screen's DrawBudget and
//      caller scratch; an unbound live component is deferred, not drawn with guesses.
//
// Part of MduXCore, which is what puts it under `mdux-governed-lint` and
// `governed.noThrow.symbolScan` without either being told about it. The scratch is the caller's, the
// bound is the screen's own `DrawBudget`, and every refusal is a `Result`.
//
// ## What this runtime draws, and what it does not
//
// It draws a `Panel`: a filled rectangle in the colour its token resolves to. It draws a `Label`
// too, when the caller supplies the packages a locale-free screen has to be joined to. Since #255 it
// also draws the **field** a `NumericDisplay` or a `SignalTrace` reserves - the node's whole resolved
// rectangle, in the single colour token that node carries - and since #261 the **face** a `Button`
// or a `CriticalButton` carries, on the same rule. Since #323 it draws a `VulkanViewport`'s
// **waterfall** too, when the caller supplies one - the one live component with no field to fall
// back on, because it has no colour token to reserve one in. What is left visited, counted and
// undrawn is any component whose live content the caller has not bound. That is a stated limit
// rather than an omission, so it is worth saying exactly why for each.
//
// - `Label` draws **text**, and does so through `TextBinding` (#242). A compiled screen carries a
//   `textKey`, not glyphs (ADR-011), so drawing one is a join with a baked text package for the
//   locale the device is running. Without a binding there is nothing to join to and the node is
//   deferred exactly as before, which is also what a screen with no text costs: nothing.
// - `NumericDisplay` draws its field, and since #258 the **digits inside it** as well, when the
//   caller supplies a `ReadingBinding` naming that node. Without one the node is exactly what it was
//   after #255: the opaque field it reserves. The expansion is `mdux.medui.reading`'s, and what a
//   `templateId` stands for arrives with the value rather than out of the artifact - see
//   `ReadingSlot` for why, and for what the runtime re-checks so that cannot go wrong quietly.
// - `SignalTrace` draws its field, and since #257 the **waveform inside it** as well, when the
//   caller supplies a `SignalBinding` naming that node's stream. Without one the node is exactly
//   what it was after #255: the opaque field it reserves. The expansion itself is
//   `mdux.medui.trace`'s, split out for the reason `mdux.text.draw` is - geometry that can be tested
//   against numbers rather than only against a rendered frame.
// - `VulkanViewport` draws nothing until #323, and since then the **waterfall inside it** - one
//   solid-coloured cell per row/bin of a caller-owned `WaterfallGrid` - when the caller supplies a
//   `ViewportBinding` naming that node's stream. Unlike every component above it has no field to
//   fall back on when unbound: `fieldColorToken()` has no case for it, deliberately (ADR-022
//   decision 2 - a continuous numeric stream has no single tint `ColorHash` could check), so an
//   unbound node draws nothing at all rather than an opaque rectangle. The expansion itself is
//   `mdux.medui.viewport`'s `recordWaterfall()`, over the pure composition math
//   (`waterfallCellRect()`/`waterfallCellColor()`) ADR-022 fixed - split out for `mdux.medui.trace`'s
//   reason, and reusing its ring-validated-fresh-every-frame discipline generalised from a scalar to
//   a row.
// - `Button` and `CriticalButton` draw since #261: the face their single token names, and their
//   label's word over it when a locale is bound - `StatusIndicator`'s composition, for
//   `StatusIndicator`'s reason, since a button's label and its face are the same token and a word in
//   the field's own tint over an opaque field of that tint is invisible. This bullet used to say a
//   button "has a face nothing in this project has decided"; the two arguments that decided it are
//   below, under "Why a button's rectangle is its face".
// - `TextInput` draws since #260, when the caller supplies a `TextInputBinding` naming that node:
//   the value's glyphs on the fixed-pitch grid `mdux.medui.field` defines, and a caret when the slot
//   carries one. Display and caret is the whole of it - #17 cuts input-method editing, and ADR-004
//   is why: an IME needs the platform headers a governed module is compiled without. What it does
//   *not* draw is a box or a border, for the reason a `Label`'s box is not filled either: its single
//   token is the text's colour, and no artifact names it a face.
// - `Clock` carries no colour token at all, and a `StatusIndicator` carries one per state, so
//   neither has a single tint a *field* could be painted in while nothing is bound - which is the
//   same reason `collectGoldens()` refuses `ColorHash` for such a node. A `Clock` draws since #258,
//   and draws its **reading and nothing else**: there is no field under it, because there is no
//   token to paint one in. Its tint comes from the `ReadingBinding`, which is the one appearance
//   decision in this module a caller makes rather than an artifact - see `ReadingBinding` for why
//   that contradicts no golden.
// - `StatusIndicator` draws since #259, when the caller supplies a `StatusBinding` naming that node
//   and one of its states. A state resolves the plural the deferral rested on: the node carries one
//   tint *per state*, and a bound state is one state, so this frame has exactly one tint for it -
//   the field in that tint, and the state's own word over it when a locale is bound. Without a slot
//   the node is deferred exactly as before, because a default state is a reading nobody supplied.
//   See `StatusSlot` for why the state is a position in a closed list rather than a name.
// - `DeviceStatus` (#546, ADR-081) draws one bound state as its tint, symbol and word together. With no
//   state bound, or with a data quality other than `Valid`, it draws an empty neutral face: neither an
//   unknown nor a stale device status is shown as any state.
// - `Image` draws when the caller supplies the exact baked package the screen approved (#256).
//   Without an `ImageBinding` it is deferred, just as a Label is without text.
//
// ## Why the field is read off the artifact rather than invented here
//
// This module used to defer `NumericDisplay` and `SignalTrace` too, on the ground that "what they
// paint is a function of a sample this module is not given" - and that remains true of the reading.
// It was never true of the field, and the artifact says so.
//
// `collectGoldens()` applies ADR-011's predicate while the AST still carries its inputs and writes
// one entry per selected node into `goldens.json`: `bounds` is that node's **whole** resolved
// rectangle and `colorToken` is the single token the author gave it. ADR-014 decision 2 makes those
// two values the verifier's expectation, and `mdux::verify::goldenBounds()` reads the first as an
// equality - the content inside the declared rectangle has to *be* that rectangle, edge for edge.
// So the compiled artifact already asserts, on the author's behalf and in a file four CI legs
// byte-compare, that this node's whole rectangle carries that tint. A runtime that painted nothing
// there would not be declining to invent an appearance; it would be disagreeing with the artifact
// its own compiler emitted, which is the state ADR-014's consequences recorded and #255 closes.
//
// What is still deliberately *not* claimed: that a `Label`'s box should be filled with its colour,
// or that a `TextInput`'s should. Neither has a golden that says so - their token is the *text*
// colour and their box is text-sized. Those remain per-component appearance decisions this project
// has not settled, not in the ADRs, which stop at "where each node is and which validated token it
// draws with", and not in the sibling, whose `render_frame` returns frame statistics rather than
// geometry (`crates/trustsc-ui/src/lib.rs:539`). So this module still counts what it cannot decide
// and says so in `FrameStats::deferred`.
//
// ## Why a button's rectangle is its face
//
// This paragraph used to put `Button` in the sentence above, beside `Label`, and #261 moved it out.
// Two arguments do that, and only the pair is sufficient - the first alone would move a `Label` too.
//
// The first is the artifact's, and it is #255's verbatim. A `Button` and a `CriticalButton` each
// carry exactly one `color:`, `mdux::verify::colorTokenOf()` reads it as the node's tint, and
// `collectGoldens()` pairs it with the node's **whole** resolved rectangle for any button an author
// annotates `@safety_critical` or positions. `goldenBounds()` reads that rectangle as an equality,
// so a button that painted only its word could never discharge the golden its own compiler emitted.
//
// The second is the component's, and it is what a `Label` has no version of: **a button's rectangle
// is its hit target.** `resolvePress()` resolves a coordinate against exactly that rectangle and
// against nothing else, so a button drawn as a word floating on the ground is a control whose
// pressable area an operator has to guess at - and guessing wrong on a `CriticalButton` is a press
// that did not happen when someone believes it did. An unpainted face is not a missing decoration
// there; it is the failure that looks most like a working control, which is the same objection
// `StatusBinding` raises against an indicator with no per-state tint.
//
// What that face is *not* is a bevel or a gradient: it fills the rectangle the compiler resolved with
// the token the author gave it, which is the whole of what the screen says about how a button looks.
// Since #524 it is also **rounded and bordered**, from the theme-invariant radius and stroke tokens
// (`faceLookOf()`), in `faceBorderToken`; the border lies inside the rectangle, so the hit target and the
// golden's bounds are unchanged, a word must clear it (`faceInset()`), and a state's marks are drawn
// inside it so a mark never takes the border's colour. A *state* is a different thing and arrived with #399
// (ADR-031): the host selects it through a `StateBinding`, and the runtime draws a fixed set of marks
// over the finished face from theme tokens. The face itself is still never altered, so a node whose
// state is `Enabled` and `Valid` is byte-identical to one drawn before.
//
// **Since #523 a button's word is centred on its face**, horizontally and vertically, on the ink box
// `measureInk()` returns: `wordCorner()` is two integer margins, so the device still shapes nothing
// (ADR-010) and `mdux.verify` computes the expected word position with the same function. A mirrored
// face measures its margin from the right edge, so it is the reflection of the left-to-right one to the
// pixel. Only `Button` and `CriticalButton` centre (`centresWord()`): the word of a table cell, a choice
// option or a chart category is read in a row or column and keeps its start corner.
//
// **Since #432 a button's face is opaque and its word is a second colour.** Everything above about the
// face stands; what changed is the composition on it. The word used to be the face's own tint over the
// face dimmed to `boundFieldCoverage`, which cannot reach 4.5:1 with these hues (1.3:1 to 3.2:1
// measured), so the face is now drawn at full coverage and the word in the ink `inkOn()` pairs with it
// (ADR-032). `ColorHash` therefore sees a face and a blend of face and ink, which `colorHash()` states
// for a node with `hasInk()`; the two-coverage composition below still holds for a trace and a reading,
// whose spec carries one colour and no face.
//
// One consequence of the field rule is worth stating rather than discovering, because it constrains
// #257 and #258 rather than being free. `ColorHash` admits only pixels that are a blend of the
// node's ground and its tint at one coverage, so a reading drawn *inside* a field in some third
// colour fails the golden its own screen was compiled with. A component whose field a golden pins
// with `ColorHash` therefore has two ways to show a reading and no others: in the field's own tint,
// or knocked out of it back to the ground.
//
// #257 met that constraint head on and neither option was available as written. An additive draw
// list cannot knock a stroke back to the ground - there is no erase - and a stroke in the field's
// own tint over an opaque field of that tint is invisible. What was available is the *third* reading
// of the same rule, which the sentence above did not have to spell out because nothing had needed it
// yet: one tint at **two coverages**. A bound trace paints its field at `boundFieldCoverage`
// and its stroke at full tint, so every pixel is still a blend of ground and tint at one coverage -
// what `ColorHash` asks - the stroke supplies the fully covered pixels `ColorHash` additionally
// requires, and the field keeps `goldenBounds()` seeing the node's whole rectangle as painted, which
// a stroke alone would not. An unbound trace is unchanged, which is why the committed screen's
// pixels and its `verify` leg are unchanged too: both render it without signals.
//
// That paragraph is an argument, and arguments about what a check admits belong to the check. So it
// is also a scenario: `verify-golden-two-coverage-composition` in `tests/verify/GoldenCheckTests.cpp`
// paints exactly this composition and asserts that `goldenBounds()` and `colorHash()` both hold -
// and that the field alone, without the stroke, is the `TintAbsent` the stroke exists to answer.
//
// ## Where a label's glyphs go, and why that is not an invention
//
// Drawing text needs one decision this module cannot avoid making: where the run sits inside the
// node's rectangle. The shared component model does not say - it constrains which fields a `Label`
// carries and that its text must fit its box, and stops there - and the font package carries no
// ascent, so there is no baseline metric to derive a placement from either.
//
// The rule here is therefore chosen, and chosen to be the one that is **already validated**: the
// run's *ink* box is placed at the node's top-left corner. #195 measures ink - the union of the
// rectangles the atlas actually paints, blanks skipped - against the node's resolved bounds, and
// refuses the screen when it does not fit. Placing that same box at that same origin makes the
// property the compiler checked and the property the frame has the identical property. Centring, or
// a baseline offset, would leave the build-time guarantee true of a rectangle nobody draws.
//
// That argument holds only while the bound package is the one the compiler measured, and nothing in
// the artifacts says so (see `TextBinding`). So the same box is measured again here and refused as
// `TextOverflowsNode` when it does not fit, which costs one comparison over a walk the placement
// needs anyway. The build-time check remains the one that reports a *useful* diagnostic, at the
// right time, to the person who can fix it; this one exists so that a screen can never draw text
// over its neighbours because it was joined to the wrong package.
//
// Two consequences worth stating rather than discovering. Leading placement means a right-to-left
// locale would need a different rule - and cannot arrive without one, since `mdux-textbake` refuses
// every RTL code point (ADR-010's v1 repertoire). And ink placement means a label whose text has no
// ink at all - a single space - draws nothing and is *not* deferred: it was joined, measured, and
// found to paint nothing, which is a different fact from having no package to join to.
//
// ## Bounded work, and the counter that proves it
//
// Work per frame is the node count times per-node work, both known before the device runs: the node
// count is fixed in the package, and per-node work is bounded by the `DrawBudget` every write fails
// closed against. The source language bans loops and recursion, so nothing can make either factor
// depend on data.
//
// `FrameStats::steps` counts each unit of per-node work this runtime performs, and three tests read
// it: identical screens rendered twice do identical work, *n* and *2n* nodes scale linearly, and -
// the one that carries the weight - two screens with the *same* node count but different geometry
// and different colours do the *same* work. That third case is what would catch work proportional to
// a rectangle's width; the first two would not, since duplicating identical nodes doubles any
// per-node cost whatever it depends on.
//
// What these tests establish is bounded, and the bound is worth stating rather than implying.
// `steps` is self-reported: a future inner loop that performed work without incrementing it would
// leave all three green. What they do establish is that the work this runtime performs scales
// linearly with the node count.
//
// A `Label` is the first component whose per-node work is *not* constant: it is proportional to the
// run's length. This paragraph used to promise the cap that fixes it - "a type-level cap, as TrustSC
// does with `TextRuntime::<MAX_GLYPH_COMMANDS_PER_RUN>`, belonging with the first component whose
// geometry is variable" - and `maxGlyphsPerRun` is it. A run longer than that is refused rather than
// truncated, so per-node work is bounded by a constant a device knows before it runs, and the bound
// on a frame is `nodes * maxGlyphsPerRun` rather than a number that depends on what a translator
// wrote.
//
// ## Two things this deliberately does not do
//
// **It does not validate the screen.** `ScreenPackage::validate()` is `constexpr` and generated code
// carries a `static_assert` over it, so validity is a property of the binary rather than of the
// frame. Re-checking per frame would pay a quadratic id comparison for something already proved.
// What this runtime still refuses is a colour token the governed table does not define, because a
// screen built by hand at run time never met that `static_assert`.
//
// **It does not leave a half-drawn frame.** A refused write rolls the list back to where the frame
// began, so a frame is whole or absent. A partial frame is the worst outcome available on a medical
// display: it looks like a reading.

module;

export module mdux.medui.screen;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.image.schema;
import mdux.medui.field;
import mdux.medui.input;
export import mdux.medui.notice;
export import mdux.medui.snapshot;
import mdux.medui.reading;
import mdux.medui.schema;
export import mdux.medui.sweep;
import mdux.medui.trace;
import mdux.medui.viewport;
import mdux.text.draw;
import mdux.text.schema;
import mdux.theme.schema;

export namespace mdux::medui {

/**
 * @brief The token a node paints its whole resolved rectangle with, or `nullopt` for a node that has
 *        no such rectangle to paint.
 *
 * One spelling of the field rule, so `render()` and any test that wants to name the drawn set read
 * the same function rather than two lists that agree until a component is added to one of them.
 *
 * A `Panel` is here because a `Row` declared a background and a background *is* a filled box. A
 * `NumericDisplay` and a `SignalTrace` are here because the golden entry their own compiler emits
 * pairs their whole rectangle with their single token, and `goldenBounds()` reads that pairing as an
 * equality - see the module comment. A `Button` and a `CriticalButton` are here since #261 for that
 * same reason and for one of their own, which the module comment states under "Why a button's
 * rectangle is its face": that rectangle is the control's hit target, so a face is what tells an
 * operator where the control is rather than how it is decorated. Everything else is deferred: a
 * `Clock` has no token, a `StatusIndicator` has one per state and therefore no single tint until a
 * state is bound - which `render()` settles before it reaches this function - and the rest have an
 * appearance with more than one part that nothing in this project has settled.
 *
 * **`nullopt` and an empty token are different answers**, and collapsing them would lose a refusal.
 * `nullopt` means "this component does not paint a field", which is a deferral. An engaged optional
 * holding an empty string means "this component paints a field and its token is blank", which
 * `validatePayload()` refuses at compile time and `render()` must refuse at run time - a screen built
 * by hand never met that `static_assert`, and a deferral would let it draw a frame that silently
 * omits a node instead.
 */
[[nodiscard]] constexpr std::optional<std::string_view> fieldColorToken(const NodePayload& payload) noexcept {
    if (const auto* panel = std::get_if<PanelSpec>(&payload); panel != nullptr) {
        return panel->colorToken;
    }
    if (const auto* divider = std::get_if<DividerSpec>(&payload); divider != nullptr) {
        return divider->colorToken;
    }
    if (const auto* icon = std::get_if<IconSpec>(&payload); icon != nullptr) {
        return icon->colorToken;
    }
    if (const auto* numeric = std::get_if<NumericDisplaySpec>(&payload); numeric != nullptr) {
        return numeric->colorToken;
    }
    if (const auto* duration = std::get_if<DurationSpec>(&payload); duration != nullptr) {
        return duration->colorToken;
    }
    if (const auto* trace = std::get_if<SignalTraceSpec>(&payload); trace != nullptr) {
        return trace->colorToken;
    }
    if (const auto* button = std::get_if<ButtonSpec>(&payload); button != nullptr) {
        return button->colorToken;
    }
    if (const auto* critical = std::get_if<CriticalButtonSpec>(&payload); critical != nullptr) {
        return critical->colorToken;
    }
    if (const auto* confirm = std::get_if<ConfirmSpec>(&payload); confirm != nullptr) {
        return confirm->colorToken;
    }
    // Unbound, an `IconButton` is its face alone: a symbol without its word would identify a control by
    // a glyph (#487).
    if (const auto* iconButton = std::get_if<IconButtonSpec>(&payload); iconButton != nullptr) {
        return iconButton->colorToken;
    }
    return std::nullopt;
}

/// Everything a frame needs from a button: the key of the word it shows, and the one token it draws
/// both that word and its face in.
struct ButtonFace {
    std::string_view labelKey{};
    std::string_view colorToken{};

    [[nodiscard]] constexpr bool operator==(const ButtonFace&) const noexcept = default;
};

/// The label key and tint a button carries, or `nullopt` for a node that is not one.
///
/// `Button` and `CriticalButton` differ in what a press *does* and not at all in what a frame draws,
/// so the drawing path reads them through one function rather than branching twice on a variant. The
/// difference they do have belongs to `resolvePress()`, which is where it is asked about.
[[nodiscard]] constexpr std::optional<ButtonFace> buttonFace(const NodePayload& payload) noexcept {
    if (const auto* button = std::get_if<ButtonSpec>(&payload); button != nullptr) {
        return ButtonFace{.labelKey = button->labelKey, .colorToken = button->colorToken};
    }
    if (const auto* critical = std::get_if<CriticalButtonSpec>(&payload); critical != nullptr) {
        return ButtonFace{.labelKey = critical->labelKey, .colorToken = critical->colorToken};
    }
    return std::nullopt;
}

/// Whether a node's word is centred on its face (#523): a `Button` and a `CriticalButton`.
///
/// The one place that says so, read by the runtime when it places a word and by `mdux.verify` when it
/// says where the word should be, so the expectation and the frame cannot disagree about a component.
/// Every other captioned face keeps the word at its start corner: a cell of a table, an option of a
/// choice and a category of a chart are read in a row or a column, where an aligned start is the
/// reading, and a `StatusIndicator` is not checked for its word's position.
[[nodiscard]] constexpr bool centresWord(const NodePayload& payload) noexcept {
    return std::holds_alternative<ButtonSpec>(payload) || std::holds_alternative<CriticalButtonSpec>(payload);
}

/// Where the top-left corner of a word's ink box lands on a face.
struct WordCorner {
    mdux::core::Px left{0};
    mdux::core::Px top{0};
};

/**
 * @brief Where a word whose ink box is `inkWidth` x `inkHeight` has that box's corner on a face.
 *
 * Arithmetic on two integers per axis, so the device decides nothing about text (ADR-010): the ink
 * box is what `measureInk()` already returns for a baked run. Not centred, the corner is the face's
 * start corner - its right edge when `mirrored` (ADR-056). Centred, the margin is the same on both
 * sides of an axis, rounded down, and it is measured from the same edge, so a mirrored face is the
 * reflection of its left-to-right one to the pixel rather than within one. A word larger than its
 * face (which `TextOverflowsNode` refuses before this is asked) gets no negative margin.
 */
[[nodiscard]] constexpr WordCorner wordCorner(const NodeRect& bounds, mdux::core::Px inkWidth, mdux::core::Px inkHeight, bool centred, bool mirrored) noexcept {
    const mdux::core::Px spareX  = bounds.width > inkWidth ? bounds.width - inkWidth : 0;
    const mdux::core::Px spareY  = bounds.height > inkHeight ? bounds.height - inkHeight : 0;
    const mdux::core::Px marginX = centred ? spareX / 2 : 0;
    const mdux::core::Px marginY = centred ? spareY / 2 : 0;
    return WordCorner{.left = mirrored ? bounds.x + bounds.width - marginX - inkWidth : bounds.x + marginX, .top = bounds.y + marginY};
}

/// Why a frame was refused. Every one leaves the draw list exactly as it was found.
enum class ScreenError : std::uint8_t {
    MalformedColorToken,           ///< a node's colour is not of the form `Theme.Colors.<Token>`
    UnknownColorToken,             ///< well-formed, and the governed table does not define it
    BudgetExhausted,               ///< a write would exceed a `DrawBudget` this frame is held to
    UnknownTextKey,                ///< a bound text package carries no run for a node's `textKey`
    MalformedTextRun,              ///< a run's range leaves the sidecar, or its bytes are not whole records
    RunTooLong,                    ///< a run holds more than `maxGlyphsPerRun` records
    AtlasMismatch,                 ///< the text package was baked against a different font package
    SidecarMismatch,               ///< the sidecar is not the one the text package describes
    PackageNotApproved,            ///< the screen was not compiled against this locale/package/digest
    TextOverflowsNode,             ///< a run's ink is wider or taller than the node that names it
    ImageSidecarMismatch,          ///< RGBA bytes differ from the baked image package
    ImageNotApproved,              ///< the screen did not approve this image id/digest/extent
    UnknownStreamSource,           ///< a signal slot names a stream no `SignalTrace` on this screen carries
    DuplicateStream,               ///< two signal slots name the same stream
    MissingSampleRing,             ///< a signal slot carries no ring, so its trace could never draw a sample
    UnknownReadingNode,            ///< a reading slot names no `NumericDisplay` on this screen
    DuplicateReading,              ///< two reading slots name the same node
    MalformedPattern,              ///< a reading slot's rendering is empty or longer than `maxPatternLength`
    ReadingRefused,                ///< a reading could not be drawn - see `ReadingError` for which way
    ReadingOverflowsNode,          ///< a drawn reading's ink is wider or taller than the node that holds it
    ReadingUnitMismatch,           ///< a reading's rendering does not write the unit its node declares (#496)
    UnknownStatusNode,             ///< a status slot names no `StatusIndicator` or `DeviceStatus` on this screen
    DuplicateStatus,               ///< two status slots name the same node
    StateOutOfRange,               ///< a slot's state is not a position in that node's closed `states` list
    StatusHasNoTint,               ///< a bound indicator declares no per-state colours, so its states look alike
    UnknownTextInputNode,          ///< a text-input slot names no `TextInput` on this screen
    DuplicateTextInput,            ///< two text-input slots name the same node
    FieldRefused,                  ///< a field could not be drawn - see `FieldError` for which way
    CharacterOutsideFieldCharset,  ///< a value carries a character its `TextInput`'s `charset:` excludes
    TextInputNotNormalised,        ///< a value carries a combining mark or a scalar NFC would replace (ADR-053)
    FieldOverflowsNode,            ///< a drawn field's ink is wider or taller than the node that holds it
    UnknownKeyboardNode,           ///< a keyboard view names no keyboard of this screen
    KeyboardLocaleMismatch,        ///< a keyboard view's locale is not the bound text's, or a keyboard has no keys for it
    UnknownDateNode,               ///< a date slot names no date or time control of this screen
    DuplicateDateSlot,             ///< two date slots name one node
    DateValueRefused,              ///< a date or time that does not exist, or outside what the control admits (#489)
    DateStepRefused,               ///< a step past an end of the range, or to a date that does not exist
    DateLocaleMismatch,            ///< the date binding's locale is not the bound text's, or a control has no entry for it
    LayoutDirectionMismatch,       ///< a right-to-left text package drawn on the left-to-right arrangement (ADR-056)
    KeyboardKeyOutsideFace,        ///< a key legend the bound font cannot draw inside its key
    MalformedTraceStyle,           ///< a slot's sample range is empty or not finite, or its stroke is not 1-3px
    MalformedSampleRing,           ///< a bound ring's oldest index or live count is not a position in it
    NonFiniteSample,               ///< a live sample is a NaN or an infinity
    TraceTooLong,                  ///< a bound ring holds more than `maxSamplesPerTrace` samples
    TraceBandTooSmall,             ///< a bound trace's node is too small to hold its stroke
    UnknownViewportSource,         ///< a viewport slot names a stream no `VulkanViewport` on this screen carries
    DuplicateViewportSource,       ///< two viewport slots name the same stream
    MissingWaterfallGrid,          ///< a viewport slot carries no grid, so its waterfall could never draw a cell
    MalformedWaterfallGrid,        ///< a bound grid's shape does not describe a position in its own storage
    WaterfallTooManyRows,          ///< a bound grid holds more live rows than `maxWaterfallRows` admits
    WaterfallTooManyBins,          ///< a bound grid declares more bins per row than `maxWaterfallBins` admits
    NonFiniteWaterfallSample,      ///< a live waterfall sample is a NaN or an infinity
    MalformedWaterfallStyle,       ///< a viewport slot's numeric range is empty, inverted or not finite
    WaterfallBandTooSmall,         ///< a bound waterfall's node has fewer pixels than its grid has rows or bins
    ScreenNotApproved,             ///< a signal binding built for one screen was offered to another
    ConfirmViewMismatch,           ///< a confirmation view names no `ConfirmAction` of this screen that can show it
    UnknownLockNode,               ///< a lock slot names no `ScreenLock` on this screen (#548)
    DuplicateLockSlot,             ///< two lock slots name the same node
    LockViewMismatch,              ///< an unlock view shows a phase this screen's `ScreenLock` has no gesture for
    LockTextUnbound,               ///< a locked `ScreenLock` with no bound text: it could not say so, nor how to unlock
    RegionTextUnbound,             ///< a `RegionSelector` with a selection and no bound text: it could not name the site (#549)
    RegionNameBlank,               ///< the selected region's name draws nothing, so the selection would go unnamed (#549)
    RoleNotStated,                 ///< a role variant drawn for a host that states no role, or another one (#550, ADR-085)
    UnknownQuantityNode,           ///< a quantity slot names no `QuantityInput` on this screen
    DuplicateQuantitySlot,         ///< two quantity slots name the same node
    QuantityOutOfRange,            ///< a bound quantity lies outside the hard range, refused and never clamped
    QuantityViewMismatch,          ///< an entry view names no `QuantityInput` of this screen, or shows what it cannot
    UnknownLimitNode,              ///< a limit slot names no `LimitEditor` on this screen
    DuplicateLimitSlot,            ///< two limit slots name the same node
    LimitOutOfRange,               ///< a limit lies outside its editor's range, refused and never clamped
    LimitOffGrid,                  ///< a limit is off its editor's step grid, refused and never snapped
    LimitsNotOrdered,              ///< a low limit is not strictly below its high limit, or an edit would make it so
    LimitViewMismatch,             ///< an edit view names no `LimitEditor` of this screen, or shows what it cannot
    UnimplementedEvent,            ///< a pressed `CriticalButton` names no member of the closed `SystemEvent` set
    UntracedCriticalControl,       ///< a pressed `CriticalButton` declares no requirement to trace it to
    SlotRetargeted,                ///< a slot names another node or stream than the one its binding was created for
    UnknownTheme,                  ///< a selected theme index is not a member of the screen's closed set
    ThemeNotApproved,              ///< the theme packages are not the set this screen was compiled against
    UnknownStateNode,              ///< a state slot names no node on this screen that has a state to show
    DuplicateState,                ///< two state slots name the same node
    UnknownInteractionState,       ///< a slot's interaction state is not a member of the closed `InteractionState` set
    UnknownDataQuality,            ///< a slot's data quality is not a member of the closed `DataQuality` set
    StateNotApplicable,            ///< a state is offered to a node of a kind that cannot show it
    StateNodeTooSmall,             ///< a node is too small to hold the mark its state is drawn with
    FieldNotLegible,               ///< a text input's ink reaches 4.5:1 on none of the field fills the theme offers it
    StateNotLegible,               ///< no mark colour in the theme stands clear of the colours the node is drawn in
    UnknownChoiceNode,             ///< a choice slot names no choice control on this screen
    DuplicateChoice,               ///< two choice slots name the same node
    ChoiceOutOfRange,              ///< a choice slot's value is not a boolean, or not a position in the node's options
    UntracedControl,               ///< a pressed choice or range control declares no requirement to trace its action to
    UnknownScalarNode,  ///< a scalar slot names no scalar indicator on this screen
    DuplicateScalar,    ///< two scalar slots name the same node
    ScalarOutOfRange,   ///< a scalar slot's value is outside the indicator's range
    UnknownChartNode,             ///< a chart slot names no chart on this screen
    DuplicateChartSeries,         ///< two chart slots name the same series of the same node
    ChartSeriesOutOfRange,        ///< a chart slot names a series the chart does not declare
    ChartTooManyPoints,           ///< a series holds more points than the chart's `max_points`
    ChartCategoryCountMismatch,   ///< a `BarChart` series is not one entry per category
    ChartNonFiniteSample,         ///< a plotted sample is a NaN or an infinity
    ChartAbscissaOutOfRange,      ///< a point's x lies outside the x axis
    ChartAbscissaNotIncreasing,   ///< a `LineChart` series goes back, or stands still, along x
    UnknownTableNode,             ///< a table slot names no `Table` or `List` on this screen
    UnknownPageNode,              ///< a page slot names no `Tabs`, `Pager`, `Menu` or `Drawer` on this screen
    DuplicatePageSlot,            ///< two page slots name the same node
    PageOutOfRange,               ///< a page index outside the node's children
    PagerAtEnd,                   ///< a step past the first or the last page
    StepListLength,               ///< a `Wizard`'s completion list is not one entry per step, or a list on another node
    StepIncomplete,               ///< forward from a step not complete, or a `Wizard` paged as a `Pager` is
    ChecklistLength,              ///< a `Checklist`'s items are not one entry per item, or items on another control
    UnknownMotionNode,            ///< an active transition names no node with a declared transition, or names one twice
    DuplicateTable,               ///< two table slots name the same node
    TableTooManyRows,             ///< more rows than the node's `max_rows`
    TableCellCountMismatch,       ///< the cells bound are not one per column for each row
    TableCellOutOfRange,          ///< a word or state index past its list, or a number its template cannot hold
    TableRenderingMismatch,       ///< not one usable rendering per `Numeric` column
    TablePageInvalid,             ///< a first row that is not the start of a page holding a row
    TableAtEnd,                   ///< a page step past an end of the rows
    UnknownRangeNode,              ///< a range slot names no range control on this screen
    DuplicateRange,                ///< two range slots name the same node
    RangeValueOutOfBounds,         ///< a range value below the minimum or above the maximum
    RangeValueOffGrid,             ///< a range value between two grid steps
    RangeUpperMismatch,            ///< a `RangeSlider` without an upper limit, or another control with one
    RangeCrossed,                  ///< a `RangeSlider`'s low limit above its high one
    UnknownSelectionNode,          ///< a selection slot names no selection control on this screen
    DuplicateSelection,            ///< two selection slots name the same node
    SelectionOutOfRange,           ///< a selection naming an option past the list, or none where one is needed
    SelectionTooMany,              ///< more options chosen than the control takes
    SelectionPageInvalid,          ///< a first row that is not the start of a page of this list
    SelectionOpenInvalid,          ///< an open flag on a control that does not open, or two open lists
    SelectionAtEnd,                ///< a page or wheel step past an end of the list
    RangeAtEnd,                    ///< a step past an end of a range that does not wrap
    FontSheetMismatch,             ///< the fonts bound are not the ones the screen's font sheet lists, in order
    RunFontMismatch,               ///< a run was positioned against another font than the node draws with
    UnknownAlarmNode,              ///< an alarm slot names no `AlarmBanner` or `AlarmList` on this screen (#537)
    DuplicateAlarmSlot,            ///< two alarm slots name one node
    AlarmPriorityOutOfRange,       ///< an alarm's priority is not a member of the closed set
    AlarmMessageOutOfRange,        ///< an alarm's message is not a position in the node's closed `messages` list
    AlarmRowsExceeded,             ///< more active alarms than the node's rows; never truncated
    AlarmTextUnbound,              ///< an active alarm with no bound text: its word and message cannot be shown
    UnknownParameterNode,          ///< a parameter slot names no `ParameterTile` on this screen
    DuplicateParameterSlot,        ///< two parameter slots name one node
    ParameterRenderingMismatch,    ///< a tile slot's rendering is not the one its template was compiled with
    ReadingRenderingMismatch,      ///< a reading's rendering is not the one its node's template was compiled with
    ParameterValueOffTemplate,     ///< a value or limit does not fit the template; never saturated
    ParameterLimitsInverted,       ///< a low limit above the high limit
    ParameterAlarmOutOfRange,      ///< an alarm state that is not a member of the closed `AlarmPriority` set
    ParameterTextUnbound,          ///< a tile in alarm with no bound text: its label and alarm word cannot be shown
    UnstatedDataQuality,           ///< the screen requires every bound value to state its data quality, and one states none (#539)
    SnapshotRequired,              ///< the screen requires a snapshot of its values and the frame was given none that joined (#437, ADR-094)
    SnapshotChanged,               ///< the bindings of the frame are no longer the ones its snapshot was joined over
    UnknownSweepStream,            ///< a sweep slot names a stream no `SweepWaveform` on this screen carries (#543)
    DuplicateSweepSlot,            ///< two sweep slots name one stream
    MissingSweepRing,              ///< a sweep slot carries no ring
    MalformedSweepSlot,            ///< a period outside 1 us to 1 s, or a range that is empty, not finite or not asked for
    SweepUnitMismatch,             ///< a slot's samples are not stated in the unit a calibrated grid was compiled for
    SweepTimeInvalid,              ///< the injected time has no microsecond, or a channel is frozen in the future
    MalformedSweepRing,            ///< a ring's oldest index or live count is not a position in it
    TooManySweepSamples,           ///< a ring holds more than `maxSweepSamples`; never truncated
    NonFiniteSweepSample,          ///< a live sample is a NaN or an infinity
    UnorderedSweepSamples,         ///< a sample is not later than the one before it
    UnknownTrendNode,              ///< a trend slot names no `TrendChart` on this screen (#544)
    DuplicateTrendSlot,            ///< two trend slots name the same node
    InvalidTrendWindow,            ///< the right edge of a time axis is not an instant and a civil time that can be labelled
    TrendSeriesOutOfRange,         ///< samples are offered for a series the chart does not declare
    TrendTooManyPoints,            ///< a series holds more samples than the chart's `max_points`
    UnstatedTrendSample,           ///< a sample that says neither measured nor missing
    NonFiniteTrendSample,          ///< a measured sample is a NaN or an infinity
    UnorderedTrendSamples,         ///< a sample is not later than the one before it
    TrendSampleOutsideSpan,        ///< a sample is before the left edge of the time axis or after its right edge
    TrendTooManyEvents,            ///< more events than a chart shows; never truncated
    UnknownTrendMarker,            ///< an event's marker is not one of the chart's `markers`
    UnorderedTrendEvents,          ///< an event is earlier than the one before it
    DuplicateTrendEvent,           ///< one event given twice: the same marker at the same instant
    TrendEventOutsideSpan,         ///< an event outside `time_span`; refused, never moved to the edge
    UnknownDurationNode,           ///< a duration slot names no `Timer`, `Countdown` or `Stopwatch` on this screen (#545)
    DuplicateDurationSlot,         ///< two duration slots name the same node
    DurationMeaningMismatch,       ///< an elapsed time bound to a `Countdown`, or a remaining one to a count-up display
    UnknownDurationState,          ///< a slot's run state is not a member of its set, `Unspecified` included
    DurationStateNotApplicable,    ///< `Expired` on a `Timer` or a `Stopwatch`
    DurationNegative,              ///< a duration below zero
    DurationExpiryMismatch,        ///< a `Countdown` at zero that is not `Expired`, or `Expired` with time remaining
    DurationOverflow,              ///< a duration its format cannot show; never wrapped, truncated or saturated
    UnknownPatientNode,            ///< a patient slot names no `PatientBanner` on this screen (#547)
    DuplicatePatientSlot,          ///< two patient slots name the same node
    PatientFieldsDisagree,         ///< a field the node shows has no value, or a value is offered for one it does not
    PatientValueBlank,             ///< a name or identifier of spaces only, or with a space at an end
    PatientValueTooLong,           ///< a name or identifier longer than its field's cells; never cut
    PatientValueRefused,           ///< a character outside the field's charset, or not in the one bound form (ADR-053)
    PatientDateInvalid,            ///< a date of birth that is no date of the calendar
    UnknownLocale,                 ///< a selected locale index is not a member of the screen's closed set (#557, ADR-091)
    LocaleSetMismatch,             ///< the packages offered are not the screen's approved locale set, in its order
    LocalePackageMissing,          ///< a locale of the set was offered no font or text package
    TooManyLocales,                ///< more locales than `maxApprovedLocales`
    LocaleMismatch,                ///< the input state names another locale than the frame is drawn in
    LocaleFontMismatch,            ///< the members of a locale set are drawn from different font atlases
};

// The two token failures are kept apart because the schema keeps them apart, and for its reason: a
// malformed name is a defect in whatever emitted the screen, while an absent one is a table that
// does not define it. Collapsing them would tell an integrator to look in the wrong place.

[[nodiscard]] std::string_view describe(ScreenError error) noexcept;

// `AtlasMismatch` and `SidecarMismatch` are `create()`'s, not a frame's: they are properties of the
// artifacts a caller bound together, decided once. `PackageNotApproved` can also be a frame's when
// a valid binding is offered to a different screen, and `TextOverflowsNode` remains defense in depth
// after package identity is authenticated.

/**
 * @brief The largest run this runtime will draw, in records.
 *
 * The type-level cap the bounded-work section above promises. Its job is not to be generous - it is
 * to make per-node work a constant a device can multiply by its node count before it runs, rather
 * than a number that moves when somebody edits a translation.
 *
 * 256 because it is comfortably past any label a 1280px panel can hold at a legible size - the
 * committed screen's title is 17 - while staying a number a reviewer can multiply in their head
 * against a `DrawBudget`. A run beyond it is `RunTooLong`, never truncated: half a sentence on a
 * medical display reads as a whole one.
 */
inline constexpr std::size_t maxGlyphsPerRun = 256;


/**
 * @brief What a typed binding says about the snapshot its values belong to (#437, ADR-094 decision 2).
 *
 * The base of every binding that carries a value a screen can require (`SlotKind`). A binding is made unstamped, and
 * a host that binds a snapshot stamps each one with `stampedWith()`: the stamp is the host's statement, never
 * inferred, and `FrameSnapshot::join()` refuses a frame whose bindings do not all state the same one.
 */
class SnapshotStamped {
public:
    /// The snapshot this binding's values were said to belong to, or null when the host said nothing. A view of the
    /// caller's stamp, like every slot a binding holds (ADR-094 decision 6).
    [[nodiscard]] constexpr const SnapshotStamp* stamp() const noexcept {
        return stamp_;
    }

protected:
    constexpr SnapshotStamped() noexcept = default;

    const SnapshotStamp* stamp_{nullptr};
};

/**
 * @brief The packages a locale-independent screen layout is joined to, once consistency is proved.
 *
 * A compiled screen carries `textKey` rather than glyphs (ADR-011 as amended by #203), which is what
 * lets one screen serve every approved locale. The join is the device's, once, for the locale it is
 * running - and it is passed rather than looked up because this module performs no I/O and holds no
 * state.
 *
 * ## Why this is not an aggregate
 *
 * Four artifacts have to agree before any of them can be trusted, and none of the agreements can be
 * checked cheaply enough to repeat per frame:
 *
 * - the screen must list this text package's locale, id and canonical-package digest, or a second,
 *   individually valid package could display wording the screen's review never approved;
 * - the text package must be the one baked against *this* font, or the run records index a glyph
 *   table that assigns different shapes to the same numbers, and the frame draws a plausible
 *   sentence made of the wrong letters;
 * - the sidecar must be the one the package describes, which `sidecarByteLength` and
 *   `sidecarSha256` state exactly - a different sidecar of the same length passes every structural
 *   check and renders different words;
 * - every run's range must lie inside it, be a whole number of records, and hash to what the
 *   package recorded.
 *
 * So `create()` proves all of that once and is the only way to obtain a bound `TextBinding`. The
 * binding retains the approved locale/id/digest, and `render()` checks that fixed identity against
 * its target screen before recording anything; this prevents a binding approved by screen A from
 * being reused for screen B. A default-constructed binding is *unbound* and means "this caller has
 * no text": every text node is deferred, exactly as before #242, which is not an error.
 *
 * Nothing here is owned. The packages outlive the frame - on a device they are static - and the span
 * is the caller's storage, so `render()` allocates nothing by construction rather than by
 * discipline.
 */
class TextBinding {
public:
    /// An unbound binding: no text, every text node deferred.
    constexpr TextBinding() noexcept = default;

    /**
     * @brief Proves the screen approved `text`, and that `font`, `text` and `runs` agree.
     *
     * Hashes the canonical package bytes, independently hashes the canonical form represented by
     * `text`, and hashes the sidecar, so approved bytes cannot be paired with different parsed
     * wording. This is linear in their combined size - once, at start-up, never in a frame - and
     * all three hashes are allocation-free.
     *
     * @param screen the compiled screen whose approval manifest authorizes the text package
     * @param font the font package the runs were positioned against
     * @param text the text package for the locale being run
     * @param packageJson the canonical package bytes from which `text` was loaded
     * @param runs the sidecar bytes `text` addresses ranges of
     * @param roleFonts for a screen with a font sheet, the packages of `screen.fontSheet.fonts[1..]` in order;
     *        empty otherwise. `font` is always the Body font (#452).
     */
    [[nodiscard]] static mdux::core::Result<TextBinding, ScreenError> create(const ScreenPackage&                            screen,
                                                                             const mdux::font::FontPackage&                  font,
                                                                             const mdux::text::TextPackage&                  text,
                                                                             std::span<const std::byte>                      packageJson,
                                                                             std::span<const std::byte>                      runs,
                                                                             std::span<const mdux::font::FontPackage* const> roleFonts = {}) noexcept;

    /// Whether this binding carries packages. False for a default-constructed one.
    [[nodiscard]] constexpr bool bound() const noexcept {
        return font_ != nullptr && text_ != nullptr;
    }

    [[nodiscard]] constexpr const mdux::font::FontPackage* font() const noexcept {
        return font_;
    }
    [[nodiscard]] constexpr const mdux::text::TextPackage* text() const noexcept {
        return text_;
    }
    [[nodiscard]] constexpr std::span<const std::byte> runs() const noexcept {
        return runs_;
    }
    /// The locale of the bound package, which is the one an on-screen keyboard shows its keys for.
    [[nodiscard]] constexpr std::string_view locale() const noexcept {
        return locale_;
    }

    /// The font a node of font index `index` is drawn with; the Body font for index 0. Null past the sheet.
    [[nodiscard]] constexpr const mdux::font::FontPackage* fontAt(std::uint8_t index) const noexcept {
        if (index == 0) {
            return font_;
        }
        return index < maxScreenFonts ? roleFonts_[index] : nullptr;
    }

    /// Where `fontAt(index)`'s pages sit in the coverage sheet the renderer was given.
    [[nodiscard]] constexpr mdux::text::draw::SheetWindow windowAt(std::uint8_t index) const noexcept {
        if (index >= sheet_.fonts.size()) {
            return {};
        }
        return {.firstPage = sheet_.fonts[index].firstPage, .sheetPages = sheet_.pages()};
    }

    /// Whether `screen` carries the exact locale/id/digest retained by this binding.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        if (!bound()) {
            return true;
        }
        // The fonts were checked against one sheet layout; another screen's layout would place them elsewhere.
        if (screen.fontSheet.pageWidth != sheet_.pageWidth || screen.fontSheet.pageHeight != sheet_.pageHeight
            || !std::ranges::equal(screen.fontSheet.fonts, sheet_.fonts)) {
            return false;
        }
        for (const TextPackageApproval& candidate : screen.approvedTextPackages) {
            if (candidate.locale == locale_ && candidate.packageId == packageId_ && candidate.packageSha256 == packageSha256_) {
                return true;
            }
        }
        return false;
    }

private:
    constexpr TextBinding(const mdux::font::FontPackage*                             font,
                          const mdux::text::TextPackage*                             text,
                          std::span<const std::byte>                                 runs,
                          mdux::evidence::Digest                                     packageSha256,
                          FontSheet                                                  sheet,
                          std::array<const mdux::font::FontPackage*, maxScreenFonts> roleFonts) noexcept
        : font_{font},
          text_{text},
          runs_{runs},
          locale_{text->locale},
          packageId_{text->header.id},
          packageSha256_{packageSha256},
          sheet_{sheet},
          roleFonts_{roleFonts} {}

    const mdux::font::FontPackage* font_{nullptr};
    const mdux::text::TextPackage* text_{nullptr};
    std::span<const std::byte>     runs_{};
    std::string_view               locale_{};
    std::string_view               packageId_{};
    mdux::evidence::Digest         packageSha256_{};
    FontSheet                      sheet_{};
    /// Indexed by font index; entry 0 is unused, `font_` is the Body font.
    std::array<const mdux::font::FontPackage*, maxScreenFonts> roleFonts_{};
};

// The guarantee `create()` is documented to give, held by the language rather than by discipline.
// A class with private data members is not an aggregate, so `TextBinding{...}` cannot brace-elide
// its way past the checks - and if a future edit makes the members public "for convenience", this
// fails here rather than silently reopening the bypass.
static_assert(!std::is_aggregate_v<TextBinding>, "a TextBinding must only be obtainable through create()");

/// The most locales one screen may approve at run time (#557). A set larger than this is `TooManyLocales`.
inline constexpr std::size_t maxApprovedLocales = 8;

struct KeyboardView;

/**
 * @brief The packages of one approved locale, as `LocaleBinding::create()` is offered them (#557).
 *
 * Pointers rather than references so that a locale left out is a value that can be refused
 * (`LocalePackageMissing`), not an object that cannot be written down. Nothing is owned: these are
 * the arguments of `TextBinding::create()`, one locale's worth, and carry its lifetime rule.
 */
struct LocalePackages {
    const mdux::font::FontPackage*                  font{nullptr};
    const mdux::text::TextPackage*                  text{nullptr};
    std::span<const std::byte>                      packageJson{};
    std::span<const std::byte>                      runs{};
    std::span<const mdux::font::FontPackage* const> roleFonts{};
};

/**
 * @brief What a gesture was begun in: the screen's locale set and the member selected (#557, ADR-091).
 *
 * A value, taken from `LocaleBinding::key()` and compared whole. It holds the SHA-256 that `create()` computed
 * over the screen id, the size of the set, every member's package digest in order and nothing else, plus the index
 * selected, so two keys are equal exactly when they name the same set and the same member. A gesture that was
 * begun under one key and is continued under another ends: a press, a hold, a typed quantity or a confirmation
 * never completes in a language it was not begun in. `none()` is what a host that states no locale carries.
 */
class LocaleKey {
public:
    constexpr LocaleKey() noexcept = default;

    [[nodiscard]] static constexpr LocaleKey none() noexcept {
        return {};
    }
    [[nodiscard]] constexpr bool stated() const noexcept {
        return stated_;
    }
    [[nodiscard]] constexpr bool operator==(const LocaleKey&) const noexcept = default;
    /// What a gate folds into the identity of a gesture: the set's digest (as four words) and the member selected.
    [[nodiscard]] constexpr std::uint64_t setWord(std::size_t index) const noexcept {
        return index == 0 ? w0_ : index == 1 ? w1_ : index == 2 ? w2_ : index == 3 ? w3_ : 0;
    }
    [[nodiscard]] constexpr std::uint32_t selected() const noexcept {
        return selected_;
    }

    /// Taken from `LocaleBinding::key()`. Public because a friend declaration of the binding makes GCC load that class
    /// (and its arrays) while importers are still reading the gesture contexts that hold a key by value.
    constexpr LocaleKey(const mdux::evidence::Digest& set, std::uint32_t selected) noexcept
        : w0_{word(set, 0)}, w1_{word(set, 1)}, w2_{word(set, 2)}, w3_{word(set, 3)}, selected_{selected}, stated_{true} {}

private:
    // Four words rather than an array: the digest is the set's identity and is compared whole, and a class that is
    // held by value in every gesture's context stays free of a template its importers would have to load lazily.
    [[nodiscard]] static constexpr std::uint64_t word(const mdux::evidence::Digest& set, std::size_t index) noexcept {
        std::uint64_t value = 0;
        for (std::size_t byte = 0; byte < 8; ++byte) {
            value = (value << 8U) | set[index * 8 + byte];
        }
        return value;
    }

    std::uint64_t w0_{0};
    std::uint64_t w1_{0};
    std::uint64_t w2_{0};
    std::uint64_t w3_{0};
    std::uint32_t selected_{0};
    bool          stated_{false};
};

/**
 * @brief The locale a frame is drawn and operated in: one member of the screen's closed set, selected by index.
 *
 * `ThemeBinding`'s counterpart for language (ADR-030, ADR-091). `create()` is handed *every* locale the screen
 * approved - font, text package, canonical bytes and sidecar - in the order the screen lists them, proves each
 * through `TextBinding::create()` against the screen's own approval once, off the frame path, and selects one by
 * position. An index past the set is `UnknownLocale`, never the first locale; a package that is not the approved
 * one is `PackageNotApproved`; a missing, extra, reordered or partial set is `LocaleSetMismatch` or
 * `LocalePackageMissing`. Nothing falls back from one locale to another.
 *
 * Everything that depends on the locale follows this one selection: the text package, the number format and the
 * clock, message and date wording the baker put in it (ADR-051), the keyboard layout (`keyboards()`, ADR-054), the
 * date-field order (`DateTimeBinding::create()` takes this binding, ADR-055) and the arrangement (`direction()`,
 * ADR-056). A host cannot select them separately because `render()` takes no other way to name a locale.
 *
 * `select()` switches between frames. It allocates nothing and hashes nothing: every member's `TextBinding` was
 * proved at `create()` and a switch copies the value and moves an index. Nothing is owned either; as for
 * `TextBinding` the packages outlive the binding, which is why they are named here rather than copied.
 *
 * A default-constructed binding is *unbound* and means "this caller has no text": every text node is deferred.
 */
class LocaleBinding {
public:
    constexpr LocaleBinding() noexcept = default;

    /// Proves the packages are exactly the screen's approved set, in its order, and selects member `selected`.
    [[nodiscard]] static mdux::core::Result<LocaleBinding, ScreenError>
    create(const ScreenPackage& screen, std::span<const LocalePackages> packages, std::uint32_t selected) noexcept;

    /// Joins `TextBinding`s that `TextBinding::create()` has already proved, one per approved locale in order.
    /// What `create()` does after proving them; offered for a host that holds bindings already.
    [[nodiscard]] static mdux::core::Result<LocaleBinding, ScreenError>
    from(const ScreenPackage& screen, std::span<const TextBinding> members, std::uint32_t selected) noexcept;

    /// This set with member `index` selected, for the arrangement `screen` is drawn in. Allocates and hashes nothing.
    /// `UnknownLocale` past the set; `LayoutDirectionMismatch` for a right-to-left member on a left-to-right
    /// arrangement; `PackageNotApproved` when `screen` is not the one this set was proved for. Unbound: refused.
    [[nodiscard]] mdux::core::Result<LocaleBinding, ScreenError> select(const ScreenPackage& screen, std::uint32_t index) const noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return count_ != 0;
    }
    /// How many locales the set holds; 0 when unbound.
    [[nodiscard]] constexpr std::size_t count() const noexcept {
        return count_;
    }
    /// The selected member's position in the screen's approved list; 0 when unbound.
    [[nodiscard]] constexpr std::uint32_t selected() const noexcept {
        return selected_;
    }
    /// The selected member's text binding; an unbound one when this is unbound.
    [[nodiscard]] constexpr const TextBinding& text() const noexcept {
        return members_[selected_];
    }
    /// Member `index`'s text binding, or null past the set.
    [[nodiscard]] constexpr const TextBinding* member(std::size_t index) const noexcept {
        return index < count_ ? &members_[index] : nullptr;
    }
    /// The selected locale's tag; empty when unbound.
    [[nodiscard]] constexpr std::string_view locale() const noexcept {
        return text().locale();
    }
    /// Whether the selected locale is written right to left.
    [[nodiscard]] constexpr bool rightToLeft() const noexcept {
        return bound() && text().text() != nullptr && text().text()->direction == "rtl";
    }
    /// The arrangement the selected locale needs at least: right to left for a right-to-left locale, else left to right.
    [[nodiscard]] constexpr LayoutDirection direction() const noexcept {
        return rightToLeft() ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight;
    }
    /// Whether this selection may be drawn on `arrangement`. ADR-056 decision 4: a right-to-left locale only on the
    /// right-to-left arrangement; the converse is admitted, to prove a layout.
    [[nodiscard]] constexpr bool admits(LayoutDirection arrangement) const noexcept {
        return !rightToLeft() || arrangement == LayoutDirection::RightToLeft;
    }
    /// What a gesture begun now is compared with later.
    [[nodiscard]] constexpr LocaleKey key() const noexcept {
        return bound() ? LocaleKey{set_, selected_} : LocaleKey::none();
    }
    /// The keyboard view of the selected locale, `shifted` naming the keyboard showing its shifted keys (#488).
    /// Empty when unbound: no keyboard can be pressed.
    [[nodiscard]] KeyboardView keyboards(std::string_view shifted = {}) const noexcept;

    /// Whether `screen` approved exactly the set this binding proved, in order, with the fonts it was proved with.
    [[nodiscard]] bool approvedBy(const ScreenPackage& screen) const noexcept {
        if (!bound()) {
            return true;
        }
        // The screen's identity, copied at create(): two screens may approve the same packages over the same font sheet,
        // and a set proved for one is no proof for the other. The set's digest (and so a gesture's key) names it too.
        if (screen.id.size() != screenIdLength_ || !std::ranges::equal(screen.id, std::span{screenId_}.first(screenIdLength_))) {
            return false;
        }
        if (screen.approvedTextPackages.size() != count_) {
            return false;
        }
        for (std::size_t index = 0; index < count_; ++index) {
            const TextPackageApproval& approval = screen.approvedTextPackages[index];
            if (!members_[index].approvedBy(screen) || approval.locale != members_[index].locale() || approval.packageSha256 != approved_[index]) {
                return false;
            }
        }
        return true;
    }

private:
    std::size_t                                                 count_{0};
    std::uint32_t                                               selected_{0};
    std::array<char, 64>                                        screenId_{};
    std::uint8_t                                                screenIdLength_{0};
    mdux::evidence::Digest                                      set_{};
    std::array<mdux::evidence::Digest, maxApprovedLocales>      approved_{};
    std::array<TextBinding, maxApprovedLocales>                 members_{};
};

static_assert(!std::is_aggregate_v<LocaleBinding>, "a LocaleBinding must only be obtainable through create() or from()");

/**
 * @brief One authenticated baked image joined to a compiled screen.
 *
 * Creation hashes the canonical package and its RGBA8 sidecar once at start-up. Rendering then
 * compares the retained package digest and intrinsic extent with the approval named by each Image
 * node before recording one full-sheet sampled rectangle. The binding retains values only: it has
 * no pointer or view into the caller's `ImagePackage`, package JSON or pixels, so those inputs may
 * be moved or released after `create()` returns. Recording the governed DrawList does not read the
 * pixels; the Vulkan renderer separately copies its atlas input into an immutable image allocation
 * during renderer creation.
 */
class ImageBinding {
public:
    constexpr ImageBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<ImageBinding, ScreenError> create(const ScreenPackage&             screen,
                                                                              const mdux::image::ImagePackage& image,
                                                                              std::span<const std::byte>       packageJson,
                                                                              std::span<const std::byte>       pixels) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return isBound;
    }

    /// Whether `other` retains the same image identity, or both are unbound.
    [[nodiscard]] constexpr bool sameImageAs(const ImageBinding& other) const noexcept {
        return isBound == other.isBound && packageSha256 == other.packageSha256 && width == other.width && height == other.height;
    }

    /// Whether one screen approval is the immutable identity retained by this binding.
    [[nodiscard]] constexpr bool matches(const ImagePackageApproval& candidate) const noexcept {
        return isBound && candidate.packageSha256 == packageSha256 && candidate.width == width && candidate.height == height;
    }

    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        if (!bound())
            return true;
        return std::ranges::any_of(screen.approvedImagePackages, [this](const ImagePackageApproval& candidate) {
            return matches(candidate);
        });
    }

private:
    constexpr ImageBinding(mdux::evidence::Digest packageDigest, std::uint32_t imageWidth, std::uint32_t imageHeight) noexcept
        : isBound{true}, packageSha256{packageDigest}, width{imageWidth}, height{imageHeight} {}

    bool                   isBound{false};
    mdux::evidence::Digest packageSha256{};
    std::uint32_t          width{0};
    std::uint32_t          height{0};
};

static_assert(!std::is_aggregate_v<ImageBinding>, "an ImageBinding must only be obtainable through create()");

/**
 * @brief The theme a frame is drawn in: one member of the screen's closed set, selected by index.
 *
 * A screen carries colour *names*; this joins them to colours (ADR-030). `create()` is handed the
 * whole closed set the screen approved, in order, and proves each member is the package the screen
 * was compiled against - id and canonical digest - before it selects one by position. An index past
 * the end of the set is `UnknownTheme`, never the first theme, and a package that is not the
 * approved one is `ThemeNotApproved`.
 *
 * The binding keeps the selected theme's colours **by value** (eight RGBA8 entries) and no pointer
 * into the caller's packages, so `render()` reads nothing the caller can change between frames and
 * allocates nothing. Switching theme is a new `create()` over the same set: it re-hashes a few
 * hundred bytes per theme, once, off the frame path.
 *
 * A default-constructed binding is *unbound* and resolves through the governed palette
 * `themeColors`, exactly as every frame did before #398. That is the legacy path rather than a
 * defaulting of a refused selection: a screen compiled with no themes has only that palette to
 * offer, and a caller that selects nothing is not selecting a theme that does not exist.
 */
class ThemeBinding {
public:
    constexpr ThemeBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<ThemeBinding, ScreenError>
    create(const ScreenPackage& screen, std::span<const mdux::theme::ThemePackage> themes, std::uint32_t selected) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return isBound_;
    }

    /// The selected theme's position in the screen's approved list. Zero when unbound.
    [[nodiscard]] constexpr std::uint32_t selected() const noexcept {
        return selected_;
    }

    /// Resolves a colour token for the selected theme, or through the governed palette when unbound.
    [[nodiscard]] mdux::core::Result<std::array<float, 4>, ThemeError> resolve(std::string_view token) const noexcept;

    /// What a surface is cleared to before a frame of the selected theme is recorded onto it, and so the
    /// ground of every node no `Row` paints beneath: `Theme.Colors.Background` (#432, ADR-032). Black
    /// if the theme defines none, which `create()` does not allow. One answer for the host that
    /// presents a frame and the verifier that measures it.
    [[nodiscard]] mdux::core::ColorRgba8 ground() const noexcept;

    /// The ink a word is drawn in over an opaque face of colour `face`: `Title`, white or `Background`,
    /// whichever contrasts most (`inkOn()`, #432). One answer for the runtime that draws the word and
    /// the verifier that expects it, so the two cannot disagree about a theme's pairing.
    [[nodiscard]] mdux::core::Result<mdux::core::ColorRgba8, ThemeError> inkOnFace(mdux::core::ColorRgba8 face) const noexcept;

    /// Whether `screen` approved the exact theme this binding selected, at the position it did.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        if (!isBound_) {
            return true;
        }
        // The whole approved set, not only the selected member: `create()` proved every one, so a
        // binding made for another screen that merely shares the selected theme must not pass.
        if (selected_ >= count_ || screen.approvedThemes.size() != count_) {
            return false;
        }
        for (std::size_t index = 0; index < count_; ++index) {
            const ThemeApproval& approval = screen.approvedThemes[index];
            if (approval.packageSha256 != approved_[index] || approval.id.size() != idLengths_[index]
                || !std::ranges::equal(approval.id, std::span{ids_[index]}.first(idLengths_[index]))) {
                return false;
            }
        }
        return true;
    }

private:
    bool                                                        isBound_{false};
    std::uint32_t                                               selected_{0};
    std::size_t                                                 count_{0};
    std::array<mdux::evidence::Digest, maxApprovedThemes>       approved_{};
    std::array<std::array<char, 64>, maxApprovedThemes>         ids_{};  ///< `isThemeId()` bounds an id to 64 characters
    std::array<std::uint8_t, maxApprovedThemes>                 idLengths_{};
    std::array<std::array<std::uint8_t, 4>, themeColors.size()> colors_{};
};

static_assert(!std::is_aggregate_v<ThemeBinding>, "a ThemeBinding must only be obtainable through create()");

/**
 * @brief The coverage a live component's field is painted at once its reading is on screen.
 *
 * The field is opaque while the component is unbound - that is #255's rule and nothing here changes
 * it - and drops to this coverage of the same tint the moment a reading is drawn over it. The reason
 * is arithmetic rather than taste: a `SignalTraceSpec` and a `NumericDisplaySpec` each carry **one**
 * colour token, so content drawn over an opaque field of that token is the field, pixel for pixel,
 * and the component would have gained a feature nobody could see.
 *
 * Named for the field rather than for the trace since #258, because both live components use it. The
 * argument below was written for a waveform and holds unchanged for a reading: it is about how many
 * tints a spec carries and what an additive draw list can do with them, not about what shape the
 * content is.
 *
 * The module comment above states the constraint this has to live inside: a reading drawn in a third
 * colour fails a `ColorHash` golden, so the only tints available are the node's own and the ground
 * it sits on, and an additive draw list cannot knock a stroke back to the ground. What is left is
 * one tint at two coverages - which is exactly what `ColorHash` admits, since it asks that every
 * pixel be a blend of ground and tint at *some* single coverage, and that a fully covered pixel be
 * the tint exactly. The stroke supplies the second; the field supplies the first and keeps
 * `goldenBounds()` seeing the node's whole rectangle as painted, which a stroke alone would not.
 *
 * A quarter, then, and not a value chosen by eye: low enough that a 1px stroke at full tint is
 * unambiguous against it, and high enough to stay clear of the ground at every quantisation. The
 * number itself is this module's; nothing in the artifacts or the shared contract fixes it, and it is
 * recorded here rather than inlined so a screen's appearance has one place to be argued about.
 */
inline constexpr float boundFieldCoverage = 0.25F;

/**
 * @brief The theme token a `TextInput` whose ink is `inkToken` is filled with (#432, ADR-032).
 *
 * `Neutral` when the value reads on it at 4.5:1, otherwise whichever of `Neutral`, `Title` and
 * `Background` the ink contrasts with most; `FieldNotLegible` when none reaches that ratio. Exported
 * so the compiler's contrast check (ADR-033) asks the rule the drawing path applies rather than a
 * copy of it.
 */
[[nodiscard]] mdux::core::Result<std::string_view, ScreenError> inputFillTokenFor(const ThemeBinding& theme, std::string_view inkToken) noexcept;

/**
 * @brief One live waveform the caller offers this screen: which stream, whose samples, at what scale.
 *
 * `streamSource` is matched against the name a `SignalTrace` node carries - `stream_source:` in the
 * source, `streamSource` in the compiled artifact - so the screen decides *where* the waveform goes
 * and the caller supplies only *what* it is.
 *
 * `ring` is a pointer rather than a value because the producer writes into it between frames: the
 * binding is made once and reads the ring's current `oldest` and `count` on every frame. Nothing is
 * owned; the ring and its storage outlive the frame, exactly as the text packages do.
 */
struct SignalSlot {
    std::string_view  streamSource{};  ///< the stream name the compiled node carries
    const SampleRing* ring{nullptr};   ///< the caller's ring, read afresh each frame
    TraceStyle        style{};         ///< the range those samples are read against, and the stroke
};

/**
 * @brief The live waveforms a screen's `SignalTrace` nodes are joined to, once the join is proved.
 *
 * `TextBinding`'s counterpart for signals, and deliberately a much cheaper object: what it proves is
 * that the caller and the screen agree about *names*, not that four artifacts hash to each other.
 * There is nothing to hash - samples are produced at run time and no committed artifact describes
 * them - so the checks are the ones that are actually available:
 *
 * - every slot names a stream some `SignalTrace` on this screen carries, because a typo in a stream
 *   name is otherwise a trace that silently stays empty, and an empty waveform on a monitor is a
 *   flat line rather than a missing feature;
 * - no two slots name the same stream, because which of them would win is arbitrary and the wrong
 *   answer is undetectable from the frame;
 * - every slot has a ring and a style the expansion can use, checked once here rather than
 *   rediscovered on the first frame of a device's life.
 *
 * A screen need **not** have a slot for every trace. A stream that has not started yet is a normal
 * state, not a broken one, and its node draws the opaque field it reserved - which is exactly what
 * this runtime did for every trace before #257.
 *
 * A default-constructed binding is *unbound* and means "this caller has no live signals": every
 * trace draws its field, which is the behaviour every existing caller already has. That is what
 * keeps `render(screen, list)` and `render(screen, list, text)` meaning what they meant.
 *
 * Nothing here is owned, and the slot span is the caller's storage, so `render()` allocates nothing
 * by construction rather than by discipline.
 */
class SignalBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr SignalBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        SignalBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    SignalBinding stampedWith(SnapshotStamp&&) const = delete;

    /// An unbound binding: no live signals, every trace drawing the field it reserves.
    constexpr SignalBinding() noexcept = default;

    /// Proves every slot names a distinct `SignalTrace` on `screen` and carries a usable ring.
    [[nodiscard]] static mdux::core::Result<SignalBinding, ScreenError> create(const ScreenPackage& screen, std::span<const SignalSlot> slots) noexcept;

    /// Whether this binding carries slots. False for a default-constructed one.
    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }

    [[nodiscard]] constexpr std::span<const SignalSlot> slots() const noexcept {
        return slots_;
    }

    /// The slot for `streamSource`, or nullptr when this caller offers none.
    ///
    /// Linear, for `ScreenPackage::find()`'s reason: a screen holds a handful of traces, and a map
    /// would cost more to build than every lookup it could serve.
    [[nodiscard]] constexpr const SignalSlot* find(std::string_view streamSource) const noexcept {
        for (const SignalSlot& slot : slots_) {
            if (slot.streamSource == streamSource) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// Whether this binding was built for `screen`.
    ///
    /// The identity is the screen's id, which is what an artifact is addressed by: it names a
    /// directory under `generated/`, a CTest entry and a generated C++ identifier, so two screens in
    /// one build cannot share it. Retaining it closes the substitution path `TextBinding::approvedBy()`
    /// closes with a digest - weaker, because there is no digest to hold, and worth having anyway: a
    /// binding whose slots were validated against screen A says nothing about screen B's traces.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }

    /// Whether `other` joins the same nodes or streams, slot for slot, as this binding does.
    ///
    /// `create()` digests the names its slots carry, in slot order, and the binding keeps that
    /// digest by value - the one thing about a slot it does not merely view. `render()` runs
    /// `create()` again over the caller's storage and asks this of the result, so a slot renamed to
    /// another *valid* target is `SlotRetargeted` rather than a value drawn under the wrong node.
    [[nodiscard]] constexpr bool sameTargetsAs(const SignalBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr SignalBinding(std::string_view screenId, std::span<const SignalSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const SignalSlot> slots_{};
    std::string_view            screenId_{};
    mdux::evidence::Digest      targets_{};
};

// The guarantee `create()` is documented to give, held by the language rather than by discipline -
// `TextBinding`'s static_assert, for its reason. A class with private data members is not an
// aggregate, so `SignalBinding{...}` cannot brace-elide its way past the checks.
static_assert(!std::is_aggregate_v<SignalBinding>, "a SignalBinding must only be obtainable through create()");

/**
 * @brief One live waterfall this screen's caller offers: which stream, whose grid, at what scale.
 *
 * `SignalSlot`'s shape, one level up: `streamSource` is matched against a `VulkanViewport` node's
 * `streamSource` exactly as a `SignalTrace`'s is, `grid` is a pointer because the producer writes a
 * new row into it between frames, and `style` is the numeric domain and ramp
 * `mdux::medui::validate()`/`recordWaterfall()` read the grid against - see `mdux.medui.viewport`
 * for why neither is compiled into the screen.
 */
struct ViewportSlot {
    std::string_view     streamSource{};  ///< the stream name the compiled node carries
    const WaterfallGrid* grid{nullptr};   ///< the caller's grid, read afresh each frame
    WaterfallStyle       style{};         ///< the numeric domain those samples are read against, and the ramp
};

/**
 * @brief The live waterfalls a screen's `VulkanViewport` nodes are joined to, once the join is proved.
 *
 * `SignalBinding`'s counterpart for streaming viewports, proving the same two things and for the
 * same reasons: every slot names a `VulkanViewport` this screen actually carries (a typo would
 * otherwise leave that node undrawn forever, indistinguishable from a stream that has not started),
 * and no two slots name the same stream. What it does *not* prove - because it cannot, for
 * `SignalBinding`'s reason - is that the grid or the style is well-formed for any particular node's
 * rectangle: a grid's shape and a style's range are proved fresh every frame by
 * `mdux::medui::validate()`/`recordWaterfall()` inside `render()`, because the producer may move
 * `rowCount` between two calls this binding was not reconstructed between.
 *
 * A default-constructed binding is *unbound*: every `VulkanViewport` node is then left exactly as it
 * is today - visited, counted and undrawn, because unlike every other live component it has no
 * governed colour token to reserve a field in (see the module comment on `fieldColorToken()`).
 */
class ViewportBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr ViewportBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        ViewportBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    ViewportBinding stampedWith(SnapshotStamp&&) const = delete;

    /// An unbound binding: no live waterfalls, every `VulkanViewport` node left undrawn.
    constexpr ViewportBinding() noexcept = default;

    /// Proves every slot names a distinct `VulkanViewport` on `screen` and carries a grid.
    [[nodiscard]] static mdux::core::Result<ViewportBinding, ScreenError> create(const ScreenPackage& screen, std::span<const ViewportSlot> slots) noexcept;

    /// Whether this binding carries slots. False for a default-constructed one.
    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }

    [[nodiscard]] constexpr std::span<const ViewportSlot> slots() const noexcept {
        return slots_;
    }

    /// The slot for `streamSource`, or nullptr when this caller offers none. Linear, for
    /// `SignalBinding::find()`'s reason: a screen holds a handful of viewports, if any.
    [[nodiscard]] constexpr const ViewportSlot* find(std::string_view streamSource) const noexcept {
        for (const ViewportSlot& slot : slots_) {
            if (slot.streamSource == streamSource) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// Whether this binding was built for `screen`. `SignalBinding::approvedBy()`'s rule, verbatim.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }

    /// Whether `other` joins the same nodes or streams, slot for slot, as this binding does.
    ///
    /// `create()` digests the names its slots carry, in slot order, and the binding keeps that
    /// digest by value - the one thing about a slot it does not merely view. `render()` runs
    /// `create()` again over the caller's storage and asks this of the result, so a slot renamed to
    /// another *valid* target is `SlotRetargeted` rather than a value drawn under the wrong node.
    [[nodiscard]] constexpr bool sameTargetsAs(const ViewportBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr ViewportBinding(std::string_view screenId, std::span<const ViewportSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const ViewportSlot> slots_{};
    std::string_view              screenId_{};
    mdux::evidence::Digest        targets_{};
};

// The guarantee `create()` is documented to give, held by the language rather than by discipline -
// `TextBinding`'s static_assert, for its reason.
static_assert(!std::is_aggregate_v<ViewportBinding>, "a ViewportBinding must only be obtainable through create()");

/**
 * @brief One live reading the caller offers a `NumericDisplay`: which node, what shape, what value.
 *
 * `nodeId` rather than the node's `source:` name, and that is worth a sentence. A `SignalTrace` is
 * addressed by its stream because several nodes may legitimately show one stream; a `NumericDisplay`
 * shows one reading in one box, and its id is the name a golden reference, a requirement trace and
 * the layout solver already address it by. Using the same handle means a caller wiring readings and
 * a reviewer reading `goldens.json` are naming the same thing.
 *
 * ## Why the host writes the pattern when the screen already holds it
 *
 * The compiled node carries `templateId` and the `pattern` that name stood for when the build measured the node.
 * The host still states the rendering with the value, because the value is in that rendering's fixed-point units:
 * the two are compared, and a host whose table has drifted is refused as `ReadingRenderingMismatch` rather than
 * showing its number at another scale. The drawn extent is also measured against the node on each frame
 * (`ReadingOverflowsNode`).
 *
 * `value` is in the template's own fixed-point units - `1234` under `###.#` is `123.4` - so no float
 * is formatted on device. That is not only about allocation: a decimal conversion has rounding this
 * project would then have to pin across toolchains, and the host that owns the units has already
 * made that decision once.
 */
struct ReadingSlot {
    std::string_view nodeId{};     ///< the `NumericDisplay` or `Message` node this reading is for
    std::string_view rendering{};  ///< the node's compiled `pattern`, e.g. `###.# mmHg`; empty for a `Message`
    std::int64_t     value{0};     ///< the reading, in the template's own fixed-point units
    /// A `Message`'s slot values, in the order the message declares its slots (#496): a number in fixed-point
    /// units, a count, or the index of a word. Empty for a `NumericDisplay`.
    std::span<const std::int64_t> values{};
};

/**
 * @brief The live readings a screen's `NumericDisplay` and `Clock` nodes are joined to.
 *
 * `TextBinding`'s counterpart for readings, and `SignalBinding`'s sibling. What it proves is that
 * the caller and the screen agree about *nodes* and that each pattern is one the runtime will draw:
 *
 * - every slot names a `NumericDisplay` on this screen, because a mistyped node id is otherwise a
 *   reading that silently never appears while its field goes on being painted;
 * - no two slots name the same node, because which would win is arbitrary and undetectable;
 * - every pattern is non-empty and within `maxPatternLength`, checked once here rather than
 *   rediscovered on the first frame of a device's life.
 *
 * A screen need **not** have a slot for every `NumericDisplay`, and need not carry a time. A reading
 * that has not arrived is a normal state, and its node draws the opaque field it reserved - which is
 * exactly what this runtime did for every such node before #258.
 *
 * ## The clock's two arguments
 *
 * `now` is one time for the whole binding rather than one per node: a screen showing two clocks
 * showing different times is not a screen anybody means to build, and offering the option would make
 * that mistake expressible.
 *
 * `clockColorToken` is the awkward one, and it is stated rather than buried. The shared component
 * model gives `Clock` no `color:` field - `id`, `width`, `height`, `format`, and an optional
 * `position:` - so unlike every other drawn component, the artifact names no tint for it. Something
 * must, and the host is the only other party. It is a *token*, resolved through the governed table
 * exactly as a screen's own would be, so what a host can choose is which approved colour rather than
 * any colour. And it contradicts no artifact: `collectGoldens()` already refuses `ColorHash` for a
 * node with no single declared token, so no golden can ever have pinned a clock's tint.
 *
 * A default-constructed binding is *unbound* and means "this caller has no readings": every such
 * node draws its field, and a `Clock` stays deferred, which is what every existing caller has.
 *
 * ## The font is the text binding's, and that is not an accident of wiring
 *
 * A reading needs glyph metrics and nothing else the text pipeline provides - no translations, no
 * keys, no sidecar - so carrying a `const FontPackage*` here looked like the independent design. It
 * is not the one the schema already chose. `needsTextPackageApproval()` puts `NumericDisplay` and
 * `Clock` among the components whose screen **must** list an approved text package, and
 * `ScreenPackage::validate()` refuses one that does not: a screen carrying either of them and no
 * `Label` is not a screen this project admits. So a `TextBinding` is always obtainable for a screen
 * that has a reading to draw, and taking the font from it means the metrics come from a package
 * whose identity `TextBinding::create()` authenticated against the screen's own approval manifest -
 * rather than from a second font this type would have nothing to check.
 *
 * The consequence a caller meets is therefore real and small: drawing a number requires binding a
 * locale. That is a start-up cost, paid once, on a screen the schema already required to declare
 * one.
 *
 * Nothing here is owned, and the slot span is the caller's storage, so `render()` allocates nothing
 * by construction rather than by discipline.
 */
class ReadingBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr ReadingBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        ReadingBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    ReadingBinding stampedWith(SnapshotStamp&&) const = delete;

    /// An unbound binding: no readings, no time, every such node as it was before #258.
    constexpr ReadingBinding() noexcept = default;

    /// Proves every slot names a distinct `NumericDisplay` on `screen` and carries a usable pattern.
    ///
    /// `now` may be null, which means this caller has no clock and every `Clock` stays deferred.
    /// When it is not null, `clockColorToken` must resolve through the governed colour table.
    [[nodiscard]] static mdux::core::Result<ReadingBinding, ScreenError>
    create(const ScreenPackage& screen, std::span<const ReadingSlot> readings, const CivilTime* now = nullptr, std::string_view clockColorToken = {}) noexcept;

    /// Whether this binding carries anything. False for a default-constructed one.
    [[nodiscard]] constexpr bool bound() const noexcept {
        return !readings_.empty() || now_ != nullptr;
    }

    [[nodiscard]] constexpr std::span<const ReadingSlot> readings() const noexcept {
        return readings_;
    }

    /// The time every `Clock` on this screen shows, or nullptr when this caller has none.
    [[nodiscard]] constexpr const CivilTime* now() const noexcept {
        return now_;
    }

    [[nodiscard]] constexpr std::string_view clockColorToken() const noexcept {
        return clockColorToken_;
    }

    /// The reading for `nodeId`, or nullptr when this caller offers none.
    ///
    /// Linear, for `ScreenPackage::find()`'s reason: a screen holds a handful of readings, and a map
    /// would cost more to build than every lookup it could serve.
    [[nodiscard]] constexpr const ReadingSlot* find(std::string_view nodeId) const noexcept {
        for (const ReadingSlot& slot : readings_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// Whether this binding was built for `screen`. `SignalBinding::approvedBy()`'s rule, verbatim.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }

    /// Whether `other` joins the same nodes, slot for slot, as this binding does.
    ///
    /// `create()` digests the node ids its slots carry, in slot order, and the binding keeps that
    /// digest by value - the one thing about a slot it does not merely view. `render()` runs
    /// `create()` again over the caller's storage and asks this of the result, so a slot renamed to
    /// another *valid* `NumericDisplay` is `SlotRetargeted` rather than a value drawn under the
    /// wrong node.
    [[nodiscard]] constexpr bool sameTargetsAs(const ReadingBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr ReadingBinding(std::string_view              screenId,
                             std::span<const ReadingSlot>  readings,
                             const CivilTime*              now,
                             std::string_view              clockColorToken,
                             const mdux::evidence::Digest& targets) noexcept
        : readings_{readings}, now_{now}, screenId_{screenId}, clockColorToken_{clockColorToken}, targets_{targets} {}

    std::span<const ReadingSlot> readings_{};
    const CivilTime*             now_{nullptr};
    std::string_view             screenId_{};
    std::string_view             clockColorToken_{};
    mdux::evidence::Digest       targets_{};
};

// The guarantee `create()` is documented to give, held by the language rather than by discipline -
// `TextBinding`'s static_assert, for its reason.
static_assert(!std::is_aggregate_v<ReadingBinding>, "a ReadingBinding must only be obtainable through create()");

/**
 * @brief One live state the caller offers a `StatusIndicator` or a `DeviceStatus` (#546): which node, and which
 * of its states.
 *
 * `nodeId` for `ReadingSlot`'s reason: an indicator shows one state in one box, and its id is the
 * handle a golden reference, a requirement trace and the layout solver already address it by. Its
 * `source:` names the live datum the host reads, which is the caller's own business and not a name
 * this screen needs to agree about.
 *
 * `state` is a **position in the node's own `states:` list**, not a name and not an open value. The
 * list is closed at compile time - the compiler validates every key against every approved locale
 * and measures the widest of them against this box (#195) - so the set of things this node can ever
 * show is fixed in the artifact, and an index is the whole of what the host still has to supply. An
 * index outside it is `StateOutOfRange` and refuses the frame; it is never clamped, never wrapped,
 * and never drawn as a blank box, because each of those shows a state the device is not in.
 */
struct StatusSlot {
    std::string_view nodeId{};  ///< the `StatusIndicator` or `DeviceStatus` node this state is for
    std::uint32_t    state{0};  ///< the position in that node's `states:` list, and nothing else
};

/**
 * @brief The identity the host offers a `PatientBanner` (#547, ADR-082).
 *
 * Every field the node shows needs a value and no other may carry one: a banner never shows part of an identity.
 * `confirmed` is the host's statement that this is the identity of the patient whose data the screen shows; it is
 * false unless said, and the banner then says so. The values are the caller's storage, read each frame. A span
 * made from a literal such as `U"DOE"` holds its terminator and is refused: bind a `std::u32string_view`.
 */
struct PatientSlot {
    std::string_view          nodeId{};
    std::span<const char32_t> name{};        ///< decoded by the host, drawn as typed: no case folding or reordering
    std::span<const char32_t> identifier{};  ///< the same rule
    std::optional<CivilDate>  dateOfBirth{};
    bool                      confirmed{false};
};

/**
 * @brief The identities a screen's banners show, once the join is proved.
 *
 * A value longer than its field, or holding a character its field's charset does not admit, is refused: no name is
 * truncated, ellipsised or drawn with a substitute. A refused binding is no binding, so a host that cannot offer
 * the new patient's identity must not keep presenting the previous frame; with no slot the banner draws no
 * identity and says it is unavailable. `render()` proves the slots again. Nothing is owned or retained.
 */
class PatientBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr PatientBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        PatientBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    PatientBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr PatientBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<PatientBinding, ScreenError> create(const ScreenPackage& screen, std::span<const PatientSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const PatientSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const PatientSlot* find(std::string_view nodeId) const noexcept {
        for (const PatientSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const PatientBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr PatientBinding(std::string_view screenId, std::span<const PatientSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const PatientSlot> slots_{};
    std::string_view             screenId_{};
    mdux::evidence::Digest       targets_{};
};

static_assert(!std::is_aggregate_v<PatientBinding>, "a PatientBinding must only be obtainable through create()");

/// One active alarm (#537). The host owns the alarm state: which are active, their order and what is acknowledged.
struct AlarmEntry {
    AlarmPriority priority{AlarmPriority::Unspecified};
    std::uint16_t message{0};  ///< a position in the node's `messages`
    bool          acknowledged{false};
};

/// The active alarms of one `AlarmBanner` or `AlarmList`. An empty span is "the host reports none", which draws an
/// empty region and is not a statement that all is well; no slot at all draws nothing.
struct AlarmSlot {
    std::string_view            nodeId{};
    std::span<const AlarmEntry> entries{};
};

/// The alarms a frame draws, once the join with the screen is proved. `render()` proves them again.
class AlarmBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr AlarmBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        AlarmBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    AlarmBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr AlarmBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<AlarmBinding, ScreenError> create(const ScreenPackage& screen, std::span<const AlarmSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const AlarmSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const AlarmSlot* find(std::string_view nodeId) const noexcept {
        for (const AlarmSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const AlarmBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr AlarmBinding(std::string_view screenId, std::span<const AlarmSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const AlarmSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

static_assert(!std::is_aggregate_v<AlarmBinding>, "an AlarmBinding must only be obtainable through create()");

/// What the host shows in one `ParameterTile` (#538). One slot holds the whole parameter, so a value, its limits
/// and its alarm state cannot come from different tiles. An absent value or limit draws nothing, which is not "no
/// value" or "no limit"; an absent alarm is the host reporting none.
struct ParameterSlot {
    std::string_view             nodeId{};
    std::string_view             rendering{};  ///< what the node's `templateId` stands for, e.g. `### mmHg`
    std::optional<std::int64_t>  value{};      ///< in the template's fixed-point units
    std::optional<std::int64_t>  low{};
    std::optional<std::int64_t>  high{};
    std::optional<AlarmPriority> alarm{};
    bool                         acknowledged{false};  ///< as `AlarmEntry::acknowledged`
};

/// The parameters a frame draws, once the join with the screen is proved. `render()` proves them again.
class ParameterBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr ParameterBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        ParameterBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    ParameterBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr ParameterBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<ParameterBinding, ScreenError> create(const ScreenPackage& screen, std::span<const ParameterSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const ParameterSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const ParameterSlot* find(std::string_view nodeId) const noexcept {
        for (const ParameterSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const ParameterBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr ParameterBinding(std::string_view screenId, std::span<const ParameterSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const ParameterSlot> slots_{};
    std::string_view               screenId_{};
    mdux::evidence::Digest         targets_{};
};

static_assert(!std::is_aggregate_v<ParameterBinding>, "a ParameterBinding must only be obtainable through create()");

/**
 * @brief The live states a screen's `StatusIndicator` nodes are joined to, once the join is proved.
 *
 * `ReadingBinding`'s sibling, and cheap for its reason: what it proves is that the caller and the
 * screen agree about *nodes* and *positions*, not that artifacts hash to each other. The checks are
 * the ones actually available here, and each closes a way a wrong state reaches a screen looking
 * like a right one:
 *
 * - every slot names a `StatusIndicator` or a `DeviceStatus` on this screen, because a mistyped node id is otherwise an
 *   indicator that silently never leaves the state it was born in;
 * - no two slots name the same node, because which of them would win is arbitrary and the wrong
 *   answer is undetectable from the frame;
 * - every `state` is a position in that node's `states:` list, which is the closed-list rule this
 *   type exists for. Checked once here, and again in `render()` before the list is indexed;
 * - every bound `StatusIndicator` declares `colors:`, so its states are told apart on the frame rather
 *   than only in the caller's variable. See below - this is the one refusal that is about appearance. A
 *   `DeviceStatus` may omit them: its states differ by symbol (ADR-081).
 *
 * A screen need **not** have a slot for every indicator. A state that has not arrived is a normal
 * state of a device that is still starting up, and its node is deferred exactly as it was before
 * #259 - not painted in some default state, which would be a reading nobody supplied.
 *
 * ## Why a bound indicator must declare `colors:`
 *
 * `colors:` is optional in the shared component dictionary, and `validatePayload()` admits a node
 * with none. What such a node cannot do is *show* which state it is in: with no per-state tint, the
 * only thing that varies between its states is the word, and the word needs a bound text package
 * this runtime cannot require - a device that has not joined a locale yet still runs. An indicator
 * that painted the same rectangle in every state would be the worst of the failures available here,
 * because it is the one that looks like a working indicator.
 *
 * So a slot naming such a node is `StatusHasNoTint` at `create()`, at start-up, where a caller can
 * still do something about it - rather than a frame that draws and means nothing. The node stays
 * perfectly legal and stays deferred, which is what it was before this issue.
 *
 * ## What a bound indicator draws
 *
 * The state's own tint, and the state's own word when a locale is bound: the field
 * opaque with the word over it in the ink `inkOn()` pairs with that tint (#432; before it, the field
 * at `boundFieldCoverage` under the word in the tint itself), or - with no text binding - the field
 * opaque, which is #255's rule applied to the one tint a bound node has. The word is placed and
 * re-measured exactly as a `Label`'s is, so what #195 proved about the widest state is a property of
 * the rectangle actually drawn. See the module comment for both arguments; neither is new here.
 *
 * Nothing is owned, and the slot span is the caller's storage, so `render()` allocates nothing by
 * construction rather than by discipline.
 */
class StatusBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr StatusBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        StatusBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    StatusBinding stampedWith(SnapshotStamp&&) const = delete;

    /// An unbound binding: no states, every `StatusIndicator` deferred as it was before #259.
    constexpr StatusBinding() noexcept = default;

    /// Proves every slot names a distinct `DeviceStatus` or tinted `StatusIndicator` on `screen` and holds one of
    /// its states.
    [[nodiscard]] static mdux::core::Result<StatusBinding, ScreenError> create(const ScreenPackage& screen, std::span<const StatusSlot> slots) noexcept;

    /// Whether this binding carries slots. False for a default-constructed one.
    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }

    [[nodiscard]] constexpr std::span<const StatusSlot> slots() const noexcept {
        return slots_;
    }

    /// The state for `nodeId`, or nullptr when this caller offers none.
    ///
    /// Linear, for `ScreenPackage::find()`'s reason: a screen holds a handful of indicators, and a
    /// map would cost more to build than every lookup it could serve.
    [[nodiscard]] constexpr const StatusSlot* find(std::string_view nodeId) const noexcept {
        for (const StatusSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// Whether this binding was built for `screen`. `SignalBinding::approvedBy()`'s rule, verbatim.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }

    /// Whether `other` joins the same nodes or streams, slot for slot, as this binding does.
    ///
    /// `create()` digests the names its slots carry, in slot order, and the binding keeps that
    /// digest by value - the one thing about a slot it does not merely view. `render()` runs
    /// `create()` again over the caller's storage and asks this of the result, so a slot renamed to
    /// another *valid* target is `SlotRetargeted` rather than a value drawn under the wrong node.
    [[nodiscard]] constexpr bool sameTargetsAs(const StatusBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr StatusBinding(std::string_view screenId, std::span<const StatusSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const StatusSlot> slots_{};
    std::string_view            screenId_{};
    mdux::evidence::Digest      targets_{};
};

// The guarantee `create()` is documented to give, held by the language rather than by discipline -
// `TextBinding`'s static_assert, for its reason.
static_assert(!std::is_aggregate_v<StatusBinding>, "a StatusBinding must only be obtainable through create()");

/// The live value one choice control shows (#449): 0 or 1 for a `Checkbox`, `Switch` or
/// `ToggleButton` (off, on), and an option's position for a `RadioGroup` or `SegmentedControl`.
struct ChoiceSlot {
    std::string_view nodeId{};
    std::uint32_t    value{0};
    /// A `Checklist`'s items (#535), one each and in order; empty for every other control, and `value` is then 0.
    /// An item with no boolean shows no mark, which is not "unchecked" (ADR-037).
    std::span<const std::optional<bool>> checked{};
};

/**
 * @brief The live values a screen's choice controls show, once the join is proved.
 *
 * `StatusBinding`'s sibling, checked the same way: every slot names a distinct choice control of this
 * screen and carries a value inside `[0, valueCount)`. A value outside it is refused, never clamped,
 * wrapped or defaulted: any of those shows a setting the device is not in. `render()` proves the
 * slots again before it draws, and refuses a slot retargeted since.
 *
 * A control with **no** slot is not deferred: its face and its labels are drawn, because that
 * rectangle is a press target, and **no value mark** at all. That is a different shape from "off",
 * which is an empty box, an empty dot, a knob at rest or an outlined bar.
 */
class ChoiceBinding {
public:
    constexpr ChoiceBinding() noexcept = default;

    /// Proves every slot names a distinct choice control on `screen` and a value it can take.
    [[nodiscard]] static mdux::core::Result<ChoiceBinding, ScreenError> create(const ScreenPackage& screen, std::span<const ChoiceSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const ChoiceSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const ChoiceSlot* find(std::string_view nodeId) const noexcept {
        for (const ChoiceSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    /// Whether `other` joins the same nodes, slot for slot. `StatusBinding::sameTargetsAs()`'s rule.
    [[nodiscard]] constexpr bool sameTargetsAs(const ChoiceBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr ChoiceBinding(std::string_view screenId, std::span<const ChoiceSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const ChoiceSlot> slots_{};
    std::string_view            screenId_{};
    mdux::evidence::Digest      targets_{};
};

static_assert(!std::is_aggregate_v<ChoiceBinding>, "a ChoiceBinding must only be obtainable through create()");

/**
 * @brief The live value one range control shows (#450), in the node's fixed-point units: `125` is 12.5
 *        on a control with one fraction digit.
 *
 * `value` is a `Slider`'s or `Stepper`'s value and a `RangeSlider`'s low limit; `upper` is its high
 * limit and is absent on the other two. Integers, so a value that is not finite cannot be offered.
 */
struct RangeSlot {
    std::string_view            nodeId{};
    std::int64_t                value{0};
    std::optional<std::int64_t> upper{};
};

/// Whether `spec` can show these values: each inside the bounds and on the grid, never snapped or
/// clamped, `upper` given exactly for a `RangeSlider`, and the low limit not above the high one.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkRangeValues(const RangeSpec& spec, std::int64_t value, std::optional<std::int64_t> upper) noexcept;

/**
 * @brief The value one grid step from `current`, which must itself be on the grid.
 *
 * At an end, a `Stepper` that wraps goes to the other end; every other control answers `RangeAtEnd`,
 * which is a refusal the host can show rather than a value that silently did not change.
 */
[[nodiscard]] mdux::core::Result<std::int64_t, ScreenError> steppedValue(const RangeSpec& spec, std::int64_t current, bool increase) noexcept;

/// The grid value under a surface coordinate on slider part `part`: the nearest thumb position. The
/// half thumb beyond each end of the travel reads as that end.
[[nodiscard]] std::int64_t rangeValueAt(const RangeSpec& spec, NodeRect bounds, std::size_t part, std::int32_t x, std::int32_t y) noexcept;

/**
 * @brief What a key asks of a focused range value (#429's vocabulary): `CaretLeft` and `CaretRight` step,
 *        `CaretHome` and `CaretEnd` go to an end.
 *
 * `std::nullopt` for a key that asks nothing: any other key, a release, a repeat (no control here
 * repeats) or a modified one. A step past an end is the refusal `steppedValue()` gives.
 */
[[nodiscard]] mdux::core::Result<std::optional<std::int64_t>, ScreenError>
rangeKey(const RangeSpec& spec, std::int64_t current, const mdux::medui::KeyEvent& event) noexcept;

/**
 * @brief The live values a screen's range controls show, once the join is proved.
 *
 * `ChoiceBinding`'s sibling: every slot names a distinct range control of this screen and values
 * `checkRangeValues()` accepts. `render()` proves the slots again before it draws. A control with no
 * slot draws its face and its track or buttons, and no number and no thumb.
 */
class RangeBinding {
public:
    constexpr RangeBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<RangeBinding, ScreenError> create(const ScreenPackage& screen, std::span<const RangeSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const RangeSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const RangeSlot* find(std::string_view nodeId) const noexcept {
        for (const RangeSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const RangeBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr RangeBinding(std::string_view screenId, std::span<const RangeSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const RangeSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

static_assert(!std::is_aggregate_v<RangeBinding>, "a RangeBinding must only be obtainable through create()");

/**
 * @brief The live value one scalar indicator shows (#490), in the node's fixed-point units.
 *
 * An integer, as a range control's is (ADR-038), so a value that is not finite cannot be offered.
 */
struct ScalarSlot {
    std::string_view nodeId{};
    std::int64_t     value{0};
};

/// Whether `spec` can show `value`: inside `[minimum, maximum]`, never clamped to it. ADR-026 AC-05's
/// saturation is for a continuous sample against a display range, which this is not.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkScalarValue(const ScalarSpec& spec, std::int64_t value) noexcept;

/**
 * @brief The live values a screen's scalar indicators show, once the join is proved.
 *
 * `RangeBinding`'s sibling for the quantities an operator only reads. An indicator with no slot draws
 * its frame and zones and neither fill nor marker, which is not its minimum: a bound minimum has the
 * marker.
 */
class ScalarBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr ScalarBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        ScalarBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    ScalarBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr ScalarBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<ScalarBinding, ScreenError> create(const ScreenPackage& screen, std::span<const ScalarSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const ScalarSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const ScalarSlot* find(std::string_view nodeId) const noexcept {
        for (const ScalarSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const ScalarBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr ScalarBinding(std::string_view screenId, std::span<const ScalarSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const ScalarSlot> slots_{};
    std::string_view            screenId_{};
    mdux::evidence::Digest      targets_{};
};

static_assert(!std::is_aggregate_v<ScalarBinding>, "a ScalarBinding must only be obtainable through create()");

// The most a scalar component can add to a draw list, which is what a screen's declared budget has to
// admit. A scale's numbers add one glyph quad per digit and point on top.

/// A frame is four quads; each zone a band and two boundary strokes.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost scalarCost(const ScalarSpec& spec) noexcept {
    mdux::draw::PrimitiveCost cost{};
    const auto                add = [&cost](const mdux::draw::PrimitiveCost& one, std::size_t times) noexcept {
        for (std::size_t index = 0; index < times; ++index) {
            cost = cost + one;
        }
    };
    if (spec.kind == ScalarKind::ArcGauge) {
        add(mdux::draw::quadCost, 4 + 2 * spec.zones.size() + 1);  // frame, boundaries, needle
        add(mdux::draw::arcCost, 2 + spec.zones.size());           // track, fill, zones
        return cost;
    }
    add(mdux::draw::quadCost, 4 + 3 * spec.zones.size() + 2);  // frame, zones, fill, marker
    return cost;
}

[[nodiscard]] constexpr mdux::draw::PrimitiveCost scaleCost(const ScaleSpec& spec) noexcept {
    mdux::draw::PrimitiveCost cost{};
    const auto                add = [&cost](const mdux::draw::PrimitiveCost& one, std::size_t times) noexcept {
        for (std::size_t index = 0; index < times; ++index) {
            cost = cost + one;
        }
    };
    const bool radial = spec.shape == ScaleShape::Radial;
    add(mdux::draw::quadCost, 4 + spec.ticks.size() + 2 * spec.zones.size() + (radial ? 0 : 1 + spec.zones.size()));
    add(mdux::draw::arcCost, radial ? 1 + spec.zones.size() : 0);
    for (const ScaleTick& tick : spec.ticks) {
        add(mdux::draw::quadCost, tick.pattern.size());
    }
    return cost;
}

inline constexpr mdux::draw::PrimitiveCost activityCost = mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost
                                                          + mdux::draw::arcCost;

/**
 * @brief One datum of a chart series (#491). `present == false` is a gap: nothing is drawn there and no
 *        line crosses it, and `x` and `y` are not read.
 *
 * `x` and `y` are in the axis's own unit - what the screen's `min` and `max` write. A `BarChart` reads
 * `y` only: the entry's position in the series is its category.
 */
struct ChartPoint {
    float x{0.0F};
    float y{0.0F};
    bool  present{true};
};

/// One series of one chart, over storage the caller owns and may rewrite between frames.
struct ChartSlot {
    std::string_view            nodeId{};
    std::uint8_t                series{0};
    std::span<const ChartPoint> points{};
};

/**
 * @brief Whether `spec` can plot this series: a declared series, no more than `max_points` entries
 *        (exactly one per category for a `BarChart`), every present sample finite, every x inside its
 *        axis and, on a `LineChart`, increasing.
 *
 * A finite y beyond the y range is accepted and drawn at the rail it overshot (ADR-026 AC-05).
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkChartSeries(const ChartSpec& spec, const ChartSlot& slot) noexcept;

/**
 * @brief The series a screen's charts plot, once the join is proved.
 *
 * The points stay the caller's, so `render()` runs `create()` again on every frame. A series with no
 * slot plots nothing; so does an empty one.
 */
class ChartBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr ChartBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        ChartBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    ChartBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr ChartBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<ChartBinding, ScreenError> create(const ScreenPackage& screen, std::span<const ChartSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const ChartSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const ChartSlot* find(std::string_view nodeId, std::size_t series) const noexcept {
        for (const ChartSlot& slot : slots_) {
            if (slot.series == series && slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const ChartBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr ChartBinding(std::string_view screenId, std::span<const ChartSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const ChartSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

static_assert(!std::is_aggregate_v<ChartBinding>, "a ChartBinding must only be obtainable through create()");

// ## Trends (#544, ADR-079)

/// What a `TrendSample` says. `Unstated` is the aggregate default and is refused, so that an entry a host forgot
/// to write is never read as a value, and never silently as a gap either.
enum class TrendState : std::uint8_t {
    Unstated,
    Measured,
    Missing,  ///< nobody measured at this instant: nothing is drawn there and no line crosses it
};

/// One instant of one series. `atS` is in seconds on the host's own scale, the one `TrendWindow::endS` is on.
struct TrendSample {
    std::int64_t atS{0};
    float        value{0.0F};  ///< in the y axis's own unit; not read when `Missing`
    TrendState   state{TrendState::Unstated};
};

/// One event on the time axis: when, and which of the chart's `markers` it is.
struct TrendEvent {
    std::int64_t atS{0};
    std::uint8_t marker{0};
};

/**
 * @brief The right edge of a time axis: the instant, on the scale the samples are stamped on, and the civil time
 *        the device's clock shows at it. Both come from the host; nothing here reads a clock.
 *
 * Every other time label is this civil time less a whole number of seconds, so all of one frame's labels are in the
 * UTC offset of the right edge. Across a change of offset a label is the true instant written at the new offset.
 */
struct TrendWindow {
    std::int64_t endS{-1};  ///< 0 to 2^62; the default is refused
    CivilTime    end{};
};

/// What one `TrendChart` shows, over storage the caller owns and may rewrite between frames.
struct TrendSlot {
    std::string_view                                         nodeId{};
    TrendWindow                                              window{};
    std::array<std::span<const TrendSample>, maxChartSeries> series{};
    std::span<const TrendEvent>                              events{};
};

/**
 * @brief Whether `spec` can show this slot: a window that can be labelled; per declared series no more than
 *        `max_points` samples, strictly later one than the next, each stated, inside the span and finite where
 *        measured; at most `maxTrendEvents` events, in time order, inside the span, of a declared marker.
 *
 * A finite value beyond the y range is accepted and drawn at the rail it overshot (ADR-026 AC-05). A time is
 * never moved: a sample or event outside the span is refused.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkTrendSlot(const ChartSpec& spec, const TrendSlot& slot) noexcept;

/// The trends a frame draws, once the join with the screen is proved. `render()` proves them again.
class TrendBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr TrendBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        TrendBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    TrendBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr TrendBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<TrendBinding, ScreenError> create(const ScreenPackage& screen, std::span<const TrendSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const TrendSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const TrendSlot* find(std::string_view nodeId) const noexcept {
        for (const TrendSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const TrendBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr TrendBinding(std::string_view screenId, std::span<const TrendSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const TrendSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

static_assert(!std::is_aggregate_v<TrendBinding>, "a TrendBinding must only be obtainable through create()");

/**
 * @brief The duration the host binds to a `Timer`, a `Countdown` or a `Stopwatch` (#545, ADR-080).
 *
 * `milliseconds` is the duration at the moment of the frame: the component holds no clock and no counter, so a
 * host advances it from its own injected time. `meaning` and `run` have no default. Whether a value has stopped
 * updating is also the host's to say, as `Stale` through a `StateBinding` (ADR-031).
 */
struct DurationSlot {
    std::string_view nodeId{};
    DurationMeaning  meaning{DurationMeaning::Unspecified};
    DurationRun      run{DurationRun::Unspecified};
    std::int64_t     milliseconds{0};
};

/// The durations a frame draws, once the join with the screen is proved. `render()` proves them again.
class DurationBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr DurationBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        DurationBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    DurationBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr DurationBinding() noexcept = default;

    /// Refused: a slot naming no duration display or one named twice, and any value `durationShown()` refuses.
    [[nodiscard]] static mdux::core::Result<DurationBinding, ScreenError> create(const ScreenPackage& screen, std::span<const DurationSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const DurationSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const DurationSlot* find(std::string_view nodeId) const noexcept {
        for (const DurationSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const DurationBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr DurationBinding(std::string_view screenId, std::span<const DurationSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const DurationSlot> slots_{};
    std::string_view              screenId_{};
    mdux::evidence::Digest        targets_{};
};

static_assert(!std::is_aggregate_v<DurationBinding>, "a DurationBinding must only be obtainable through create()");

/**
 * @brief One cell of a table row (#492): its value and how good that value is.
 *
 * `value` is read by the column's kind: an index into the node's `texts` or `states` list, or a
 * non-negative number in the template's fixed-point units. Absent, the cell shows nothing. `quality`
 * is a raw `DataQuality` position, for `StateSlot`'s reason, and is the host's decision: a cell the
 * host does not mark is shown as current.
 */
struct TableCell {
    std::optional<std::int64_t> value{};
    /// Absent reads as `Valid`, except on a screen that declares `requiresStatedQuality`, which refuses a
    /// cell holding a value with no member (#539).
    std::optional<std::uint8_t> quality{};
};

/**
 * @brief The rows one `Table` or `List` shows and where its pages stand, over caller-owned storage.
 *
 * `cells` is row-major, `rows` times the column count. `first` is the first row of the shown page, a
 * multiple of `rows_per_page`. A `Numeric` cell is written in the rendering the compiled screen
 * carries for its column; the host supplies the value only.
 */
struct TableSlot {
    std::string_view                  nodeId{};
    std::span<const TableCell>        cells{};
    std::uint32_t                     rows{0};
    std::uint32_t                     first{0};
};

/// The checks a slot must pass for `spec`. Nothing is clamped, truncated or dropped.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkTable(const TableSpec& spec, const TableSlot& slot) noexcept;

/// The first row of the page before or after `first` among `rows` rows, or `TableAtEnd`.
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError>
tablePage(const TableSpec& spec, std::uint32_t rows, std::uint32_t first, bool forward) noexcept;

/**
 * @brief The rows a screen's tables and lists show, once the join is proved.
 *
 * `render()` proves the slots again before it draws. A node with no slot draws nothing at all: an
 * empty grid would read as "no entries", which is not "not known yet".
 */
class TableBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr TableBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        TableBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    TableBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr TableBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<TableBinding, ScreenError> create(const ScreenPackage& screen, std::span<const TableSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const TableSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const TableSlot* find(std::string_view nodeId) const noexcept {
        for (const TableSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const TableBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr TableBinding(std::string_view screenId, std::span<const TableSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const TableSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

static_assert(!std::is_aggregate_v<TableBinding>, "a TableBinding must only be obtainable through create()");

/**
 * @brief The page one `Tabs`, `Pager` or paged `Menu` shows (#532, #534), or a `Drawer` bound open, held by the host.
 *
 * `page` is a child index. A node nobody bound shows no page at all, which is not "the first page".
 */
struct PageSlot {
    std::string_view nodeId{};
    std::uint32_t    page{0};
    /// A `Wizard`'s completed steps (#535), one per step: the host's decision, which the toolkit enforces and never
    /// makes. Empty for every other node.
    std::span<const bool> completed{};
};

/**
 * @brief The step a `Wizard` moves to, or why it may not (#535, ADR-073).
 *
 * Back is refused only at the first step. Forward is refused at the last, and while any step up to and including
 * the current one is not complete, so a step the host has since invalidated cannot be passed over. A step at a
 * time: no input reaches a further one.
 */
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError> wizardStep(const PagedSpec& spec, const PageSlot& slot, bool forward) noexcept;

/// The page before or after `page`, or `PagerAtEnd`; `PageOutOfRange` for an index the node does not have.
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError> pagerPage(const PagedSpec& spec, std::uint32_t page, bool forward) noexcept;

/// The same for a `Menu` (#534), whose page is bound as a pager's is; a menu nobody bound shows its first page.
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError> menuPage(const MenuSpec& spec, std::uint32_t page, bool forward) noexcept;

/**
 * @brief Which page each `Tabs` and `Pager` of a screen shows, once the join is proved.
 *
 * `render()`, `resolvePress()` and `KeyboardOperator` prove the slots again before using them. An index
 * outside the child count is refused, never clamped.
 */
class PageBinding {
public:
    constexpr PageBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<PageBinding, ScreenError> create(const ScreenPackage& screen, std::span<const PageSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const PageSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const PageSlot* find(std::string_view nodeId) const noexcept {
        for (const PageSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const PageBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr PageBinding(std::string_view screenId, std::span<const PageSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const PageSlot> slots_{};
    std::string_view          screenId_{};
    mdux::evidence::Digest    targets_{};
};

static_assert(!std::is_aggregate_v<PageBinding>, "a PageBinding must only be obtainable through create()");

/// Whether `node` is on screen: outside every `Tabs` and `Pager`, or in the page its holder shows.
[[nodiscard]] constexpr bool nodeShown(const ScreenPackage& screen, const CompiledNode& node, const PageBinding& pages) noexcept {
    if (node.page.owner == 0) {
        return true;
    }
    if (node.page.owner > screen.nodes.size()) {
        return false;
    }
    const PageSlot* slot = pages.find(screen.nodes[node.page.owner - 1U].id);
    // A drawer is open when the host binds it, whose one page is 0 (ADR-072).
    return slot != nullptr && (node.page.inDrawer() || slot->page == node.page.child);
}

/// The `Drawer` the host binds open, or null. A screen has at most one.
[[nodiscard]] const CompiledNode* openDrawer(const ScreenPackage& screen, const PageBinding& pages) noexcept;

/**
 * @brief What one selection control shows (#486): the chosen options and where the list stands.
 *
 * `selected` is the chosen set, bit `i` standing for option `i`; absent means the host does not know
 * it, which shows **no selection**, never the first entry. `first` is the first option of the page
 * an `OptionList` or an open `Dropdown` shows, a multiple of `visibleRows`; `open` opens a
 * `Dropdown`. Both describe the view and change no value.
 */
struct SelectionSlot {
    std::string_view             nodeId{};
    std::optional<std::uint32_t> selected{};
    std::uint32_t                first{0};
    bool                         open{false};
};

/// The checks a slot must pass for `spec`: every chosen bit inside the list, one bit where the control
/// takes one, no more than `maxSelected` where it takes several, a page boundary, and `open` only on a
/// `Dropdown`. Nothing is clamped.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkSelection(const SelectionSpec& spec, const SelectionSlot& slot) noexcept;

/// The first row of the page before or after `first`, or `SelectionAtEnd`.
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError> selectionPage(const SelectionSpec& spec, std::uint32_t first, bool forward) noexcept;

/// The selection after choosing `option`: that option alone, or, on a `Multiple` list, with it added or
/// taken away. Adding past `maxSelected` is `SelectionTooMany`.
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError>
selectionChosen(const SelectionSpec& spec, std::optional<std::uint32_t> selected, std::uint32_t option) noexcept;

/// A `WheelPicker` moved by one row, or `SelectionAtEnd`; the wheel does not wrap. From no selection, a
/// step forward chooses the first option, which is the row shown under the empty centre.
[[nodiscard]] mdux::core::Result<std::uint32_t, ScreenError>
selectionStepped(const SelectionSpec& spec, std::optional<std::uint32_t> selected, bool forward) noexcept;

// A selection control's parts are named by one number, which is `PressAction::option`,
// `StateSlot::option` and `KeyboardOperator::focusedOption()`: an option's own index, then these.
/// The previous-page or step-back button of `spec`.
[[nodiscard]] constexpr std::uint32_t selectionBackPart(const SelectionSpec& spec) noexcept {
    return static_cast<std::uint32_t>(spec.keys.size());
}
/// The next-page or step-forward button.
[[nodiscard]] constexpr std::uint32_t selectionForwardPart(const SelectionSpec& spec) noexcept {
    return static_cast<std::uint32_t>(spec.keys.size()) + 1U;
}
/// A `Dropdown`'s own face.
[[nodiscard]] constexpr std::uint32_t selectionFacePart(const SelectionSpec& spec) noexcept {
    return static_cast<std::uint32_t>(spec.keys.size()) + 2U;
}

/// Where part `part` is while the control stands as `view` says (an empty slot is closed at the first
/// page); nothing for a part that is not shown or cannot be operated now.
[[nodiscard]] std::optional<NodeRect>
selectionPartArea(const SelectionSpec& spec, NodeRect bounds, const SelectionSlot& view, std::uint32_t part, bool mirrored = false) noexcept;

/// The option a row of the control shows under `view`, or nothing for an empty row. On a wheel the
/// centre row is the selection and the rows around it its neighbours; with no selection the centre
/// is empty and the list starts under it.
[[nodiscard]] std::optional<std::uint32_t> selectionRowOption(const SelectionSpec& spec, const SelectionSlot& view, std::size_t row) noexcept;

/**
 * @brief The live values and views of a screen's selection controls, once the join is proved.
 *
 * `ChoiceBinding`'s sibling: every slot names a distinct selection control of this screen and passes
 * `checkSelection()`, and at most one `Dropdown` is open. `render()` proves the slots again before it
 * draws. A control with no slot is closed at its first page with no selection.
 */
class SelectionBinding {
public:
    constexpr SelectionBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<SelectionBinding, ScreenError> create(const ScreenPackage& screen, std::span<const SelectionSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const SelectionSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const SelectionSlot* find(std::string_view nodeId) const noexcept {
        for (const SelectionSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    /// The slot of the open `Dropdown`, or null.
    [[nodiscard]] constexpr const SelectionSlot* open() const noexcept {
        for (const SelectionSlot& slot : slots_) {
            if (slot.open) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const SelectionBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr SelectionBinding(std::string_view screenId, std::span<const SelectionSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const SelectionSlot> slots_{};
    std::string_view               screenId_{};
    mdux::evidence::Digest         targets_{};
};

static_assert(!std::is_aggregate_v<SelectionBinding>, "a SelectionBinding must only be obtainable through create()");


/**
 * @brief The closed set of appearances an actionable control can be in (#399).
 *
 * A **position in a closed set, not a flag word**: a control is in exactly one of these, and the
 * ones that read as opposites (a disabled control that is also pressed) are not expressible. The
 * numeric values are part of the contract - a host stores one - so a member is only ever appended.
 *
 * Every non-`Enabled` state is drawn with a **shape as well as a tint**, because a state told apart
 * by colour alone is not a state a colour-blind operator can read. `Disabled` is the one a clinician
 * must never mistake for `Enabled`, so it is both dimmed and struck through.
 */
/**
 * @brief What one date or time control holds and shows (#489, ADR-055). The caller's storage.
 *
 * A picker is drawn from `date` or from `hour` and `minute`; a `Calendar` shows the month of `shown`
 * (its day is 1) and marks `date` when `hasValue`. A control with no slot draws nothing and takes no
 * press: an unset date is not a date, and no clock is read to invent one.
 */
struct DateTimeSlot {
    std::string_view nodeId{};
    bool             hasValue{false};
    CivilDate        date{};
    std::uint8_t     hour{0};
    std::uint8_t     minute{0};
    CivilDate        shown{};
};

/// Refuses a value the control does not admit: a date that does not exist or lies outside the range, a time
/// off the minute grid, a month with no day in the range. Never clamped and never defaulted.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkDateTime(const DateTimeSpec& spec, const DateTimeSlot& slot) noexcept;

/**
 * @brief What the control holds after a step: `part` is `pickerPart(field, increase)` for a picker (the
 * `value` of its press), and `calendarBack` or `calendarForward` for a calendar.
 *
 * One field changes by one step and no other: a day past the end of its month, a month whose new date
 * would not exist (31 January, one month on), and anything outside the range are refused. On a
 * `Calendar` only the month shown changes. The caller keeps `slot` on an error.
 */
[[nodiscard]] mdux::core::Result<DateTimeSlot, ScreenError> dateTimeStepped(const DateTimeSpec& spec, const DateTimeSlot& slot, std::size_t part) noexcept;

/// The day shown in cell `cell` (0 to 41) of the month `shown`, in a week starting on `firstWeekday`;
/// 0 for a cell of another month.
[[nodiscard]] std::uint8_t calendarDay(CivilDate shown, std::uint8_t firstWeekday, std::size_t cell) noexcept;

/**
 * @brief The slot a host's one integer names (#489): a date as `YYYYMMDD`, a time as `HHMM`.
 *
 * Nothing where the number is no date or time the control can hold. A calendar shows the month of the date.
 */
[[nodiscard]] constexpr std::optional<DateTimeSlot> dateTimeSlot(const DateTimeSpec& spec, std::string_view nodeId, std::int64_t value) noexcept {
    DateTimeSlot slot{};
    slot.nodeId   = nodeId;
    slot.hasValue = true;
    if (spec.kind == DateTimeKind::TimePicker) {
        if (value < 0 || value / 100 >= 24 || value % 100 >= 60 || spec.stepMinutes == 0 || value % 100 % spec.stepMinutes != 0) {
            return std::nullopt;
        }
        slot.hour   = static_cast<std::uint8_t>(value / 100);
        slot.minute = static_cast<std::uint8_t>(value % 100);
        return slot;
    }
    const auto date = decodeDate(value);
    if (!date.has_value() || *date < spec.minDate || *date > spec.maxDate) {
        return std::nullopt;
    }
    slot.date  = *date;
    slot.shown = CivilDate{.year = date->year, .month = date->month, .day = 1};
    return slot;
}

/// The date controls' values, with the locale they are drawn and pressed in.
class DateTimeBinding {
public:
    constexpr DateTimeBinding() noexcept = default;

    /// `locale` is the one selection of the frame (#557): the field order and first weekday of its member are the ones
    /// drawn and pressed, and a control with no entry for it is `DateLocaleMismatch`. An unbound `locale` states none.
    [[nodiscard]] static mdux::core::Result<DateTimeBinding, ScreenError>
    create(const ScreenPackage& screen, std::span<const DateTimeSlot> slots, const LocaleBinding& locale) noexcept;

    /// As above, for a locale named by its tag: a fixture with no text package to select from. `render()` refuses the
    /// frame (`DateLocaleMismatch`) unless the tag is the selection's, so a host that names it separately is told at once.
    [[nodiscard]] static mdux::core::Result<DateTimeBinding, ScreenError>
    create(const ScreenPackage& screen, std::span<const DateTimeSlot> slots, std::string_view locale) noexcept;

    /// This binding proved again over the caller's slots, which may have changed since: what `render()` runs per frame.
    [[nodiscard]] mdux::core::Result<DateTimeBinding, ScreenError> revalidated(const ScreenPackage& screen) const noexcept;

    [[nodiscard]] const DateTimeSlot* find(std::string_view nodeId) const noexcept {
        for (const DateTimeSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::span<const DateTimeSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] std::string_view locale() const noexcept {
        return locale_;
    }
    [[nodiscard]] bool approvedBy(const ScreenPackage& screen) const noexcept {
        return slots_.empty() || screenId_ == screen.id;
    }

    /// Whether two bindings aim their slots at the same nodes in the same order.
    [[nodiscard]] constexpr bool sameTargetsAs(const DateTimeBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    std::string_view              screenId_{};
    std::string_view              locale_{};
    std::span<const DateTimeSlot> slots_{};
    mdux::evidence::Digest        targets_{};
};

enum class InteractionState : std::uint8_t {
    Enabled,   ///< the control as its face is drawn; adds nothing
    Disabled,  ///< dimmed and struck through: the control will not act
    Focused,   ///< a heavy outline in the primary-action colour: the control a keyboard operates
    Pressed,   ///< tinted and outlined: the control is held
    Selected,  ///< a bar down its leading edge and an outline: the control is the chosen one
    Invalid,   ///< an outline and a bar along its foot in the fault colour: the control holds a refused value
};

/// How many members `InteractionState` has. A slot's raw value must be below it.
inline constexpr std::size_t interactionStateCount = 6;

/**
 * @brief The closed set of qualities a bound value can be presented in (#399).
 *
 * The host establishes it, and `render()` never infers it. In particular **staleness is not derived
 * from time here**: the runtime has no clock for it and no policy for how old is too old, and a
 * guess in a governed module would be a safety claim nobody reviewed. The host owns the acquisition
 * time, the freshness limit its device is validated against and the decision that a value has
 * passed it; this type is only how that decision reaches the display. A host that never sets
 * `Stale` shows every value as live, which is why the hazard is registered against the host's rule.
 */
enum class DataQuality : std::uint8_t {
    Valid,       ///< the value as its component draws it; adds nothing
    Stale,       ///< dimmed under an outline: a last known value, not a current one
    Invalid,     ///< struck through with a cross in the fault colour: not a reading at all
    OutOfRange,  ///< a heavy outline and a bar across the top in the alert colour: outside what the device measures
};

/// How many members `DataQuality` has. A slot's raw value must be below it.
inline constexpr std::size_t dataQualityCount = 4;

/// The stable name of a state, for a diagnostic or a golden's label.
[[nodiscard]] std::string_view name(InteractionState state) noexcept;
[[nodiscard]] std::string_view name(DataQuality quality) noexcept;

/**
 * @brief The live state the caller offers one node: which node, and how it is to look.
 *
 * Raw integers rather than the enums, deliberately: the type system would otherwise make an
 * out-of-set value unrepresentable at the call site and so untestable at the boundary that matters.
 * A value read from a host's own state machine, a message or a corrupted word is exactly what
 * `create()` and `render()` must refuse, and an `enum class` would have let it through as undefined
 * behaviour at the switch.
 *
 * `interaction` applies to a `Button`, `CriticalButton`, `TextInput`, choice or range control; `quality` to a
 * `NumericDisplay`, `Clock`, `StatusIndicator`, `SignalTrace` or `VulkanViewport`. A non-default
 * value offered to a node of another kind is `StateNotApplicable`: a "disabled" label would otherwise
 * be accepted and silently never shown.
 */
struct StateSlot {
    std::string_view nodeId{};        ///< the node this state is for
    std::uint8_t     interaction{0};  ///< an `InteractionState` position
    std::uint8_t     quality{0};      ///< a `DataQuality` position
    /// Which option of a `RadioGroup` or `SegmentedControl` a `Focused` or `Pressed` mark is drawn on
    /// (#449): `KeyboardOperator::focusedOption()` or the armed `PressAction::option`. Those two states
    /// are about one option; every other state is about the whole node and takes 0, as every other
    /// node does. A `Stepper`'s buttons and a `RangeSlider`'s limits are such options too (#450).
    std::uint8_t option{0};
};

/**
 * @brief The live interaction and data-quality states a screen's nodes are joined to.
 *
 * `StatusBinding`'s sibling and built the same way, for the same reasons: the caller and the screen
 * agree about *nodes* and *positions*, the slot span is the caller's storage so `render()` allocates
 * nothing, and `render()` proves the slots again, by this type's own `create()`, before it draws -
 * a slot renamed to another valid node is `SlotRetargeted`.
 *
 * A screen need not have a slot for every node. A node with none is drawn as it always was, which
 * is `Enabled` and `Valid`. Note what that means for the two hazards this type exists for: a stale
 * value is shown as live, and a disabled control as enabled, whenever the host fails to say
 * otherwise. The runtime cannot know; the host's rule and its tests are the control.
 */
class StateBinding {
public:
    constexpr StateBinding() noexcept = default;

    /// Proves every slot names a distinct node that can show what it carries, with a state inside
    /// the closed sets.
    [[nodiscard]] static mdux::core::Result<StateBinding, ScreenError> create(const ScreenPackage& screen, std::span<const StateSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }

    [[nodiscard]] constexpr std::span<const StateSlot> slots() const noexcept {
        return slots_;
    }

    /// The slot for `nodeId`, or nullptr when this caller offers none. Linear, for `find()`'s reason.
    [[nodiscard]] constexpr const StateSlot* find(std::string_view nodeId) const noexcept {
        for (const StateSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// Whether this binding was built for `screen`. `StatusBinding::approvedBy()`'s rule, verbatim.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }

    /// Whether `other` joins the same nodes, slot for slot, as this binding does.
    [[nodiscard]] constexpr bool sameTargetsAs(const StateBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr StateBinding(std::string_view screenId, std::span<const StateSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const StateSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

static_assert(!std::is_aggregate_v<StateBinding>, "a StateBinding must only be obtainable through create()");

/**
 * @brief One live value the caller offers a `TextInput`: which node, what it shows, where the caret is.
 *
 * `nodeId` for `ReadingSlot`'s reason: an input shows one value in one box, and its id is the handle
 * a golden reference, a requirement trace and the layout solver already address it by. Its `source:`
 * names the live datum the host reads, which is the host's own business.
 *
 * `text` is **code points, not bytes**, and `mdux.medui.field` says why at length: decoding UTF-8 is
 * parsing, the governed zone does not parse, and a decoder here would be the first step of the
 * on-device text machinery ADR-010 exists to keep out. The span is the caller's storage and is read
 * afresh each frame, exactly as a `SampleRing` is.
 *
 * `caret` is the cell the caret sits *before*, so a caret at `max_length` is the one standing after
 * the last character of a full field. `nullopt` means this field is not being edited and draws no
 * caret - which is a display state, not an error.
 *
 * ## What this deliberately is not
 *
 * It is not an input event, a key, a composition, or a candidate list. #17 cuts input-method editing
 * from this dictionary and ADR-010 records the reason: an IME needs platform, graphics and OS
 * headers, and a governed module is compiled without access to any of them (ADR-004). The host owns
 * the editing; what crosses this boundary is what to *display*.
 */
struct TextInputSlot {
    std::string_view           nodeId{};  ///< the `TextInput` node this value is for
    std::span<const char32_t>  text{};    ///< the value, already decoded by the host
    std::optional<std::size_t> caret{};   ///< the cell the caret precedes, or nullopt for no caret
};

/**
 * @brief The live values a screen's `TextInput` nodes display, once the join is proved.
 *
 * `StatusBinding`'s sibling, and checked the same way: what it proves is that the caller and the
 * screen agree about *nodes*, and that each value is one the field can actually show.
 *
 * - every slot names a `TextInput` on this screen, because a mistyped node id is otherwise a field
 *   that silently stays empty while an operator types into it;
 * - no two slots name the same node, because which of them would win is arbitrary;
 * - every value fits the node's `max_length`, and every caret is a position in that field. Both are
 *   checked here *and* in `recordField()`, for `StatusBinding`'s reason: this one reports at
 *   start-up where a caller can act on it, and that one holds when the two disagree.
 *
 * A screen need **not** have a slot for every input. A field the host has no value for yet is a
 * normal state of a device still starting up, and its node is deferred - not drawn as an empty box,
 * which would say the operator's entry was blank rather than absent.
 *
 * ## What a bound one draws, and what it does not
 *
 * The value's glyphs on the fixed-pitch grid `mdux.medui.field` defines, and a caret when the slot
 * carries one, both in the node's own colour token. **No box, no border and no background**: a
 * `TextInput`'s single token is its *text* colour, exactly as a `Label`'s is, and this module does
 * not invent a face for a component whose artifact names none. That is the same line #255 drew - it
 * painted a field for the two components whose golden entry pins their whole rectangle against one
 * token, and a `TextInput`'s does not.
 *
 * Nothing is owned, and the slot span is the caller's storage, so `render()` allocates nothing by
 * construction rather than by discipline.
 */
class TextInputBinding {
public:
    /// An unbound binding: no values, every `TextInput` deferred as it was before #260.
    constexpr TextInputBinding() noexcept = default;

    /// Proves every slot names a distinct `TextInput` on `screen` and carries a value that fits it.
    [[nodiscard]] static mdux::core::Result<TextInputBinding, ScreenError> create(const ScreenPackage& screen, std::span<const TextInputSlot> slots) noexcept;

    /// Whether this binding carries slots. False for a default-constructed one.
    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }

    [[nodiscard]] constexpr std::span<const TextInputSlot> slots() const noexcept {
        return slots_;
    }

    /// The value for `nodeId`, or nullptr when this caller offers none.
    ///
    /// Linear, for `ScreenPackage::find()`'s reason: a screen holds a handful of inputs, and a map
    /// would cost more to build than every lookup it could serve.
    [[nodiscard]] constexpr const TextInputSlot* find(std::string_view nodeId) const noexcept {
        for (const TextInputSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// Whether this binding was built for `screen`. `SignalBinding::approvedBy()`'s rule, verbatim.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }

    /// Whether `other` joins the same nodes or streams, slot for slot, as this binding does.
    ///
    /// `create()` digests the names its slots carry, in slot order, and the binding keeps that
    /// digest by value - the one thing about a slot it does not merely view. `render()` runs
    /// `create()` again over the caller's storage and asks this of the result, so a slot renamed to
    /// another *valid* target is `SlotRetargeted` rather than a value drawn under the wrong node.
    [[nodiscard]] constexpr bool sameTargetsAs(const TextInputBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr TextInputBinding(std::string_view screenId, std::span<const TextInputSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const TextInputSlot> slots_{};
    std::string_view               screenId_{};
    mdux::evidence::Digest         targets_{};
};

// The guarantee `create()` is documented to give, held by the language rather than by discipline -
// `TextBinding`'s static_assert, for its reason.
static_assert(!std::is_aggregate_v<TextInputBinding>, "a TextInputBinding must only be obtainable through create()");

/**
 * @brief What one frame did, and what it left undone.
 *
 * `deferred` is the honest half: it counts nodes this runtime visited and could not paint at all,
 * for the reasons the module comment gives one by one. A caller that expects a screen to be fully
 * drawn can assert it is zero; today, on a screen carrying an unbound `VulkanViewport` or an unbound
 * `TextInput`, it will not be - and on one carrying text, an unbound `Clock`, an unbound `Image` or
 * an unbound `StatusIndicator` it will not be either unless the matching binding was supplied.
 *
 * A `NumericDisplay` or `SignalTrace` is **not** counted here since #255, nor a `Button` or a
 * `CriticalButton` since #261: their field is drawn even with nothing bound. That distinction is the
 * point of the counter - a node whose rectangle is painted is a node a golden reference can check,
 * whatever it will later show in it. A `Clock` has no such rectangle, so an unbound one is a
 * deferral in the ordinary sense - and a `VulkanViewport`, since #323, is the same case as `Clock`
 * rather than as `SignalTrace`: it has no colour token either, so an unbound one draws nothing and
 * stays deferred, while a bound one draws its waterfall and is not.
 *
 * `readings`, `traces`, `waterfalls`, `states` and `fields` count the nodes whose *live* content was
 * drawn, which is the fact `deferred` cannot carry: a bound and an unbound `NumericDisplay` are both
 * undeferred, and only one of them is showing a number.
 */
struct FrameStats {
    std::uint32_t nodes{0};       ///< nodes visited
    std::uint32_t rects{0};       ///< rectangles recorded
    std::uint32_t deferred{0};    ///< nodes visited and left undrawn
    std::uint32_t steps{0};       ///< units of per-node work, for the bounded-work tests
    std::uint32_t traces{0};      ///< `SignalTrace` nodes whose samples were expanded
    std::uint32_t sweeps{0};      ///< `SweepWaveform` channels whose samples were expanded
    std::uint32_t waterfalls{0};  ///< `VulkanViewport` nodes whose grid was expanded
    std::uint32_t readings{0};    ///< `NumericDisplay`, `Clock` and duration nodes whose value was drawn
    std::uint32_t states{0};      ///< `StatusIndicator` and `DeviceStatus` nodes whose bound state was drawn
    std::uint32_t fields{0};      ///< `TextInput` nodes whose bound value was drawn
    std::uint32_t identities{0};  ///< `PatientBanner` nodes whose identity was drawn (#547)
    std::uint32_t decorated{0};   ///< nodes a non-default interaction state or data quality was drawn on (#399)
    std::uint32_t selections{0};  ///< selection controls whose bound choice was drawn (#486)
    std::uint32_t choices{0};     ///< choice controls whose bound value was drawn (#449)
    std::uint32_t ranges{0};      ///< range controls whose bound value was drawn (#450)
    std::uint32_t scalars{0};     ///< scalar indicators whose bound value was drawn (#490)
    std::uint32_t charts{0};      ///< chart series plotted (#491)
    std::uint32_t tables{0};      ///< tables and lists whose bound page was drawn (#492)
    std::uint32_t dates{0};       ///< date and time controls drawn from a slot (#489)

    [[nodiscard]] constexpr bool operator==(const FrameStats&) const noexcept = default;
};

/**
 * @brief Records one frame of `screen` into `list`.
 *
 * @param screen  a compiled screen, normally the `constexpr` one a generated translation unit holds
 * @param list    a draw list the caller created over storage sized from `screen.budget`
 * @param text    the packages this screen's text keys resolve against; default means "no text", and
 *                every text node is then deferred rather than refused
 * @param image   the authenticated baked image this screen's `Image` nodes resolve against;
 *                default means "no image", and every `Image` node is then deferred
 * @param signals the live rings this screen's stream sources resolve against; default means "no
 *                signals", and every trace then draws the opaque field it reserves
 * @param readings the live values this screen's `NumericDisplay` and `Clock` nodes show; default
 *                means "no readings", and each such node is then what it was before #258
 * @param status  the live states this screen's `StatusIndicator` nodes are in; default means "no
 *                states", and every such node is then deferred as it was before #259
 * @param inputs  the live values this screen's `TextInput` nodes display; default means "no
 *                values", and every such node is then deferred as it was before #260
 * @param theme   the selected member of the screen's closed theme set; default means "unbound",
 *                and every colour token then resolves through the governed palette as before #398
 * @param viewports the live grids this screen's `VulkanViewport` stream sources resolve against;
 *                default means "no viewports", and every such node is then deferred exactly as it
 *                was before #323 - there is no reserved field to fall back on, unlike a trace
 * @param states  the interaction state of each actionable node and the data quality of each bound
 *                one; default means "none offered", and every node is drawn `Enabled` and `Valid` as
 *                it was before #399. A state is drawn **over** the node's own content, in the
 *                theme's colours, within the screen's declared budget
 *
 * Allocation-free and `noexcept`: the list is the only storage written, and it was sized before the
 * first frame. On any error the list is restored to its state at entry.
 *
 * The signal, reading, status, text-input and viewport bindings hold a *view* of slots the caller
 * owns, so each is validated again here, by its own `create()`, before anything is recorded. A slot
 * whose node id, stream, pattern, state or ring was changed after the binding was made refuses the
 * frame with the error `create()` would have returned, rather than silently no longer matching its
 * node. Passing those checks is not enough on its own: a slot renamed to *another* node or stream
 * this screen carries passes every one of them, and would draw its value under the wrong component.
 * So each binding keeps, by value, a digest of the names its slots carried when it was made, in slot
 * order, and a frame whose slots no longer produce that digest is `SlotRetargeted`. The rule is
 * that a slot's target is fixed for the life of its binding; a caller that means to join a slot to
 * a different node makes a new binding, which is where that join is proved. What stays free to
 * change between frames is what a slot *carries* - its value, state, text, caret, ring contents,
 * pattern and style - each validated again as above. The text and image bindings are not re-proved: one holds values only, and the other a baked
 * package authenticated by digest at creation, whose bytes the caller must not change afterwards.
 *
 * Two budgets are in play and both are enforced. `DrawList` fails closed against the budget it was
 * created with, and this function additionally holds the frame to `screen.budget` - the ceiling the
 * screen itself declares - by measuring what it added. A list may legitimately be larger, because one
 * list can carry several screens; without the second check the screen's declared budget would be
 * decorative, and a mistake in a baked budget would be bypassed rather than observed.
 */
/**
 * @brief How the on-screen keyboards of a screen stand (#488, ADR-054): the host's view state.
 *
 * `locale` is the bound `TextBinding`'s, so the keys pressed are the keys drawn; empty means no keyboard
 * can be pressed. `shifted` names the one keyboard showing its shifted keys, or nothing.
 */
struct KeyboardView {
    std::string_view locale{};
    std::string_view shifted{};

    [[nodiscard]] constexpr bool operator==(const KeyboardView&) const noexcept = default;
};

/// What one key of a keyboard asks of the host: a scalar for `target`, or a command on it.
struct KeyStroke {
    mdux::medui::KeyCommand command{mdux::medui::KeyCommand::Scalar};
    char32_t                scalar{0};  ///< what to type, as shifted; 0 for a command
    std::string_view        target{};   ///< the field the keyboard types into, and no other

    [[nodiscard]] constexpr bool operator==(const KeyStroke&) const noexcept = default;
};

/// Key `key` of keyboard `nodeId` as `view` shows it, or nothing where there is no such key. `key` is a
/// press's `PressAction::option`. The host applies it: a press changes nothing by itself.
[[nodiscard]] std::optional<KeyStroke>
keyStroke(const ScreenPackage& screen, std::string_view nodeId, const KeyboardView& view, std::uint32_t key) noexcept;

/// The scalar drawn on a key: what it types, a letter carrying it for a combining mark, an arrow or a
/// pilcrow for a command. 0 for the space bar, which is drawn as a bar.
[[nodiscard]] char32_t keyLegend(const mdux::medui::KeyboardKey& key, bool shifted) noexcept;

/// The quantity a `QuantityInput` shows while nothing is being entered (#541): the value `source` holds, in the
/// template's fixed-point units.
struct QuantitySlot {
    std::string_view nodeId{};
    std::int64_t     value{0};
};

/// The quantities a frame draws, once the join with the screen is proved. `render()` proves them again.
class QuantityBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr QuantityBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        QuantityBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    QuantityBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr QuantityBinding() noexcept = default;

    /// Refused: an unknown or repeated node, and a value outside the node's hard range. Never clamped.
    [[nodiscard]] static mdux::core::Result<QuantityBinding, ScreenError> create(const ScreenPackage& screen, std::span<const QuantitySlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const QuantitySlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const QuantitySlot* find(std::string_view nodeId) const noexcept {
        for (const QuantitySlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const QuantityBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr QuantityBinding(std::string_view screenId, std::span<const QuantitySlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const QuantitySlot> slots_{};
    std::string_view              screenId_{};
    mdux::evidence::Digest        targets_{};
};

/// Where an entry stands (#541). `mdux.medui.quantity` decides it; `render()` draws it.
enum class QuantityStage : std::uint8_t { Idle, Entering, ReadBack };

/// Why an entry cannot go to read-back as it stands. `Invalid` is a character that cannot be part of the number, a
/// digit more than the template holds or more fraction digits than it has; `OutOfRange` is a number outside the hard
/// range. Only deleting or cancelling leaves either.
enum class QuantityRefusal : std::uint8_t { None, Invalid, OutOfRange };

/// What an entry shows. It is a view and applies nothing. A view naming another screen is not this frame's and is
/// ignored. `typed` is what the operator typed, in the locale's characters; `value` is meaningful at `ReadBack`.
struct QuantityView {
    std::string_view                        screenId{};
    std::string_view                        nodeId{};
    QuantityStage                           stage{QuantityStage::Idle};
    QuantityRefusal                         refusal{QuantityRefusal::None};
    std::array<char32_t, maxQuantityEntry>  typed{};
    std::uint8_t                            length{0};
    std::int64_t                            value{0};

    [[nodiscard]] constexpr bool operator==(const QuantityView&) const noexcept = default;
};

/// The part of a `QuantityInput` a press resolved to (#541).
enum class QuantityPart : std::uint8_t { Field, Cancel, Confirm };

/// The two limits a `LimitEditor` shows as in force (#542), in the node's fixed-point units. Both or neither: a
/// pair with one limit missing cannot be offered.
struct LimitSlot {
    std::string_view nodeId{};
    std::int64_t     low{0};
    std::int64_t     high{0};
};

/// Whether `spec` can show this pair: each inside the range and on the grid, never snapped or clamped, and the low
/// one strictly below the high one.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> checkLimitPair(const LimitSpec& spec, std::int64_t low, std::int64_t high) noexcept;

/// `value` for one limit against the other one, which stays where it is. An edit that would meet or cross the partner
/// is `LimitsNotOrdered`: the partner is never moved and the value is never adjusted to fit.
[[nodiscard]] mdux::core::Result<std::int64_t, ScreenError>
proposeLimit(const LimitSpec& spec, LimitSide side, std::int64_t partner, std::int64_t value) noexcept;

/// The limit pairs a frame draws, once the join with the screen is proved. `render()` proves them again.
class LimitBinding {
public:
    constexpr LimitBinding() noexcept = default;

    /// Refused: an unknown or repeated node, and a pair `checkLimitPair()` refuses.
    [[nodiscard]] static mdux::core::Result<LimitBinding, ScreenError> create(const ScreenPackage& screen, std::span<const LimitSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const LimitSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const LimitSlot* find(std::string_view nodeId) const noexcept {
        for (const LimitSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const LimitBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr LimitBinding(std::string_view screenId, std::span<const LimitSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const LimitSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

/// The amplitudes the bottom and top rows of a channel's plot stand for, where the grid is `None`.
struct SweepRange {
    float minimum{0.0F};
    float maximum{1.0F};
};

/**
 * @brief One channel the caller offers a `SweepWaveform` (#543): whose samples, how often, and at what scale.
 *
 * `streamSource` is matched against one of a node's `stream_sources`. With a `Calibrated` grid the scale is
 * compiled and the slot states the unit its samples are in, which must be the compiled one; with `None` the slot
 * states the range, as a `SignalSlot` does. Nothing is owned: the ring is read afresh each frame.
 *
 * `frozenAtUs` freezes the channel: the sweep is drawn as it stood at that instant, no later sample is shown, and
 * the channel says it is frozen in words and by a dashed outline. The host keeps writing to its ring or not as it
 * likes; a sample it overwrites while frozen leaves a hole, never another sample in its place.
 */
struct SweepSlot {
    std::string_view             streamSource{};
    const TimedRing*             ring{nullptr};
    std::uint32_t                periodUs{0};  ///< the nominal time between two samples
    std::optional<SweepRange>    range{};      ///< only with a `None` grid
    std::string_view             unit{};       ///< only with a `Calibrated` grid: the unit's id
    std::optional<std::uint64_t> frozenAtUs{};
};

/// The channels a frame draws, once the join with the screen is proved. `render()` proves them again.
class SweepBinding : public SnapshotStamped {
public:
    /// This binding, said to hold values of the snapshot `stamp` names (ADR-094). `FrameSnapshot::join()` compares it.
    /// `stamp` is viewed, not copied: it is the caller's and outlives the frame, so a temporary is refused.
    [[nodiscard]] constexpr SweepBinding stampedWith(const SnapshotStamp& stamp) const noexcept {
        SweepBinding copy = *this;
        copy.stamp_     = &stamp;
        return copy;
    }
    SweepBinding stampedWith(SnapshotStamp&&) const = delete;

    constexpr SweepBinding() noexcept = default;

    /// Refused: a stream no waveform carries or named twice, a slot with no ring or no period, and a scale that
    /// is not the one the waveform's grid asks for.
    [[nodiscard]] static mdux::core::Result<SweepBinding, ScreenError> create(const ScreenPackage& screen, std::span<const SweepSlot> slots) noexcept;

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !slots_.empty();
    }
    [[nodiscard]] constexpr std::span<const SweepSlot> slots() const noexcept {
        return slots_;
    }
    [[nodiscard]] constexpr const SweepSlot* find(std::string_view streamSource) const noexcept {
        for (const SweepSlot& slot : slots_) {
            if (slot.streamSource == streamSource) {
                return &slot;
            }
        }
        return nullptr;
    }
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return !bound() || screen.id == screenId_;
    }
    [[nodiscard]] constexpr bool sameTargetsAs(const SweepBinding& other) const noexcept {
        return targets_ == other.targets_;
    }

private:
    constexpr SweepBinding(std::string_view screenId, std::span<const SweepSlot> slots, const mdux::evidence::Digest& targets) noexcept
        : slots_{slots}, screenId_{screenId}, targets_{targets} {}

    std::span<const SweepSlot> slots_{};
    std::string_view           screenId_{};
    mdux::evidence::Digest     targets_{};
};

/// What an edit of one limit shows (#542). `mdux.medui.limits` decides it; `render()` draws it, and it applies
/// nothing. A view naming another screen is not this frame's and is ignored. `proposed` never meets or crosses the
/// partner: a refused request sets `crossed` and leaves `proposed` at the last value that was admitted.
struct LimitView {
    std::string_view screenId{};
    std::string_view nodeId{};
    LimitSide        side{LimitSide::Low};
    bool             editing{false};
    bool             crossed{false};
    std::int64_t     proposed{0};

    [[nodiscard]] constexpr bool operator==(const LimitView&) const noexcept = default;
};

/// What a press on a `LimitEditor` resolved to (#542): the part, and on a track the grid value under the pointer.
/// It is not `PressAction::value`, and names no `source`: a press applies nothing, `mdux.medui.limits` does.
struct LimitPress {
    LimitPart    part{LimitPart::Low};
    std::int64_t at{0};

    [[nodiscard]] constexpr bool operator==(const LimitPress&) const noexcept = default;
};

/// Where a `ConfirmAction` stands in its gesture (#540). `mdux.medui.confirm` decides it; `render()` draws it.
enum class ConfirmPhase : std::uint8_t {
    Idle,     ///< no attempt: the unarmed face
    Armed,    ///< `TwoStep` after its first press: the confirmation word
    Holding,  ///< `HoldToConfirm` held: `progress` of the declared time
    Sliding,  ///< `SlideToConfirm` dragged: `progress` of the travel
};

/// What the confirmation control being worked shows. It is a view and executes nothing: drawing an armed or
/// full control is not an activation. A view naming another screen is not this frame's and is ignored.
struct ConfirmView {
    std::string_view screenId{};
    std::string_view nodeId{};
    ConfirmPhase     phase{ConfirmPhase::Idle};
    std::uint32_t    progress{0};  ///< thousandths of the hold or the travel; 0 when idle or armed

    [[nodiscard]] constexpr bool operator==(const ConfirmView&) const noexcept = default;
};

// Screen lock (#548, ADR-083). The host owns the locked state; this module reads it and suppresses input.

/// The host's locked state of one `ScreenLock`. `locked` is true unless the host says otherwise.
struct LockSlot {
    std::string_view nodeId{};
    bool             locked{true};
};

/**
 * @brief The locked state of a screen's `ScreenLock`, once the join with the screen is proved.
 *
 * **Absence is locked.** A screen that holds a `ScreenLock` takes no input, and draws itself locked, unless a binding
 * built for it says that lock is open: a host that forgets to bind one sees a locked screen, never an unprotected one.
 * A binding that holds a locked slot suppresses *every* package it is passed with, which is how a lock on a product's
 * frame covers the screen and layer shown with it (`engaged()`).
 *
 * The slots are the caller's storage and are read at each call, so setting `locked` takes effect at once.
 *
 * **A binding is about one lock: the one of the package it was built for.** Pass the binding of the package that holds
 * the lock to every call, whichever package that call takes: on a product, the frame's when the frame has the lock.
 * While that lock is not stated open the binding is engaged and every package passed with it takes no input. A
 * default-constructed binding states nothing, so it is engaged too. A host with no lock says so with `unbound()`.
 */
class LockBinding {
public:
    /// States nothing: engaged.
    constexpr LockBinding() noexcept = default;

    [[nodiscard]] static mdux::core::Result<LockBinding, ScreenError> create(const ScreenPackage& screen, std::span<const LockSlot> slots) noexcept;

    /// The binding of a host that binds no slot for `owner`: engaged if `owner` has a `ScreenLock`, open if not.
    [[nodiscard]] static LockBinding unbound(const ScreenPackage& owner) noexcept;

    /// Whether input is taken: a bound slot is locked, or the lock this binding is about is not stated open.
    [[nodiscard]] constexpr bool engaged() const noexcept {
        for (const LockSlot& slot : slots_) {
            if (slot.locked) {
                return true;
            }
        }
        return required_ && slots_.empty();
    }
    /// This binding with the role the host is operating as (#550, ADR-085). The role is the host's own state, read at
    /// each call like the slots: pass it on every call, and a package compiled for another role takes nothing.
    /// A binding states no role until this is called, and a package that is not a role variant ignores it.
    [[nodiscard]] constexpr LockBinding operatingAs(std::string_view role) const noexcept {
        LockBinding copy = *this;
        copy.role_       = role;
        return copy;
    }
    /// The role the host stated; empty for none.
    [[nodiscard]] constexpr std::string_view role() const noexcept {
        return role_;
    }
    /// This binding with the locale the host operates in (#557, ADR-091): `LocaleBinding::key()`. Like the role it is the
    /// host's own state, passed on every call; a gesture begun under one key and continued under another ends. A binding
    /// states no locale until this is called, which is `LocaleKey::none()` and never equal to a stated one.
    [[nodiscard]] constexpr LockBinding speaking(const LocaleKey& locale) const noexcept {
        LockBinding copy = *this;
        copy.locale_     = locale;
        return copy;
    }
    [[nodiscard]] constexpr const LocaleKey& localeKey() const noexcept {
        return locale_;
    }
    /// Whether this binding was built for `screen` and says its lock `nodeId` is open.
    [[nodiscard]] constexpr bool opens(const ScreenPackage& screen, std::string_view nodeId) const noexcept {
        if (screen.id != screenId_) {
            return false;
        }
        for (const LockSlot& slot : slots_) {
            if (slot.nodeId == nodeId) {
                return !slot.locked;
            }
        }
        return false;
    }

private:
    constexpr LockBinding(std::string_view screenId, std::span<const LockSlot> slots, bool required) noexcept
        : slots_{slots}, screenId_{screenId}, required_{required} {}

    std::span<const LockSlot> slots_{};
    std::string_view          screenId_{};
    std::string_view          role_{};          ///< the role the host operates as; empty states none
    LocaleKey                 locale_{};        ///< the locale the host operates in; none states none (#557)
    bool                      required_{true};  ///< a slot must say open
};

static_assert(!std::is_aggregate_v<LockBinding>, "a LockBinding must only be obtainable through create()");

/// The screen's `ScreenLock`, or null. `validate()` admits one.
[[nodiscard]] const CompiledNode* lockNode(const ScreenPackage& screen) noexcept;

/// Whether `screen` is a role variant (#550) that `locks` does not state the role of: the host says no role, or another
/// one. A screen that is no role variant is never refused for its role. There is no assumed role.
[[nodiscard]] bool roleRefused(const ScreenPackage& screen, const LockBinding& locks) noexcept;

/// Whether `screen` takes no input now: it is a role variant for a role not stated, a bound lock is engaged, or the
/// screen has a lock nothing says is open.
[[nodiscard]] bool suppressedByLock(const ScreenPackage& screen, const LockBinding& locks) noexcept;

/**
 * @brief What a host tells a gesture object (`ConfirmGate`, `QuantityEntry`, `LimitEntry`, `HeldRepeat`) about the lock.
 *
 * There is no default: a context or call that leaves it out does not compile. Take it from `lockout()`. `NoLock` says
 * that the binding knows of no lock, and is still taken for locked by a gate whose own package has one.
 */
class Lockout {
public:
    enum Value : std::uint8_t { NoLock, Open, Locked };

    constexpr Lockout(Value value) noexcept : value_{value} {}
    constexpr Lockout(Value value, const LocaleKey& locale) noexcept : value_{value}, locale_{locale} {}
    /// Equal when the lock stands the same. The locale a gesture was begun in is `sameLocaleAs()`'s, kept apart so that
    /// `lockout == Lockout::Locked` still asks only about the lock.
    [[nodiscard]] constexpr bool operator==(const Lockout& other) const noexcept {
        return value_ == other.value_;
    }
    /// The locale the host stated with this lock (#557, ADR-091). A gate compares it with what it remembered.
    [[nodiscard]] constexpr const LocaleKey& locale() const noexcept {
        return locale_;
    }
    [[nodiscard]] constexpr bool sameLocaleAs(const Lockout& other) const noexcept {
        return locale_ == other.locale_;
    }

private:
    Value     value_;
    LocaleKey locale_{};
};

[[nodiscard]] Lockout lockout(const ScreenPackage& owner, const LockBinding& locks) noexcept;
/// Whether a control of `owner` may not be worked under `state`.
[[nodiscard]] bool lockedOut(const ScreenPackage& owner, Lockout state) noexcept;

/// Where the unlock gesture stands. `Ready` is a hold that has lasted long enough and waits for the release.
enum class LockPhase : std::uint8_t { Idle, Holding, Ready, Sliding };

/// What the next frame draws of an unlock gesture. It names its screen by a hash, so it holds no view of anything.
/// It is a view and unlocks nothing.
struct LockView {
    std::size_t   screen{0};
    LockPhase     phase{LockPhase::Idle};
    std::uint32_t progress{0};  ///< thousandths of the hold or the travel; 0 when idle

    [[nodiscard]] constexpr bool operator==(const LockView&) const noexcept = default;
};

[[nodiscard]] std::size_t lockScreenKey(std::string_view screenId) noexcept;

/// A transition the host started (#531): which node, when, and the first row or entry it left. The one arrived
/// at is the node's own slot. The host starts one when it changes a page and drops it once elapsed.
///
/// A `Drawer` (ADR-072) has one page, 0, bound while it is open: the host starts a transition when it opens or
/// closes one, with `fromFirst` 0. The state left is the one not now bound, so the value is not read.
struct ActiveTransition {
    std::string_view nodeId{};
    std::uint64_t    startMs{0};
    std::uint32_t    fromFirst{0};
};

/**
 * @brief Where the screen's animations stand: injected time, the host's reduced-motion setting and the
 *        transitions in progress.
 *
 * Nothing is owned and nothing reads a clock: the same view gives the same frame. The default draws every
 * periodic indicator in its still state and every change settled, as before there was motion.
 */
/// A screen change being drawn: its timing and when it started.
struct ScreenFade {
    TransitionSpec transition{};
    std::uint64_t  startMs{0};

    [[nodiscard]] constexpr bool operator==(const ScreenFade&) const noexcept = default;
};

struct MotionView {
    std::uint64_t                     nowMs{0};
    bool                              reducedMotion{false};  ///< the host's setting, like a theme
    std::span<const ActiveTransition> transitions{};
    /// The screen change in progress, from `Navigator::fade()` (#529); nothing is activatable while it runs.
    std::optional<ScreenFade> screenFade{};
};

/// The transition node `nodeId` declares, if it declares one.
[[nodiscard]] std::optional<TransitionSpec> transitionOf(const ScreenPackage& screen, std::string_view nodeId) noexcept;

/// Whether any transition in `motion` is still running on this screen. While one is, `resolvePress()` and
/// `KeyboardOperator` activate nothing, a critical control included (ADR-058).
[[nodiscard]] bool motionRunning(const ScreenPackage& screen, const MotionView& motion) noexcept;

/**
 * @brief The typed bindings a frame offers with its snapshot: every binding that carries a value a screen can require.
 *
 * Views of the caller's bindings; a null member offers nothing of that kind. `render()` builds the same view from its
 * own arguments and proves the join again, so what is drawn is what was joined.
 */
struct FrameValues {
    const ReadingBinding*   readings{nullptr};
    const StatusBinding*    status{nullptr};
    const SignalBinding*    signals{nullptr};
    const ViewportBinding*  viewports{nullptr};
    const ScalarBinding*    scalars{nullptr};
    const ChartBinding*     charts{nullptr};
    const TrendBinding*     trends{nullptr};
    const TableBinding*     tables{nullptr};
    const AlarmBinding*     alarms{nullptr};
    const ParameterBinding* parameters{nullptr};
    const QuantityBinding*  quantities{nullptr};
    const SweepBinding*     sweeps{nullptr};
    const DurationBinding*  durations{nullptr};
    const PatientBinding*   patients{nullptr};
};

/**
 * @brief The snapshot one frame is drawn from, once its bindings are proved to belong to it (#437, ADR-094).
 *
 * `join()` is whole or nothing. It refuses:
 *
 * - `Absent`: no identity was supplied. A snapshot is never inferred;
 * - `FrameOutOfOrder`: `lastFrame` is given and the identity's frame is not the one after it;
 * - `ForeignBinding`: an offered binding that is bound was made for another screen;
 * - `Mixed`: an offered binding carries another stamp, whether another id or another frame of the same id. This
 *   holds for every stamped binding, required or not, and for one that is stamped and holds nothing;
 * - `MissingSlot`: the screen's `requiredSlots` names a value that no offered binding holds. A chart needs every
 *   series, a sweep every channel, a clock the binding's time;
 * - `Unstamped`: a binding that holds a required value carries no stamp.
 *
 * A screen with no `requiredSlots` joins with nothing offered; an unbound value is then a normal, drawn state, as its
 * component defines. On a screen that has them, `render()` takes the joined snapshot and refuses the frame without one
 * (`SnapshotRequired`), and proves the join again over the bindings it is given (`SnapshotChanged`).
 *
 * A default-constructed snapshot is not joined. Nothing is owned: the stamp is held by value and the screen by its id.
 */
class FrameSnapshot {
public:
    constexpr FrameSnapshot() noexcept = default;

    /// @param identity  the snapshot the host bound, or null when it has none
    /// @param values    the bindings offered with it
    /// @param lastFrame `FrameBoundary::lastFrame()`: the frame before, or nullopt when there was none
    [[nodiscard]] static mdux::core::Result<FrameSnapshot, SnapshotError>
    join(const ScreenPackage& screen, const SnapshotStamp* identity, const FrameValues& values, std::optional<std::uint64_t> lastFrame = std::nullopt) noexcept;

    [[nodiscard]] constexpr bool joined() const noexcept {
        return stamp_.has_value();
    }
    /// The identity every offered binding was proved to carry. Only for a joined snapshot.
    [[nodiscard]] constexpr const std::optional<SnapshotStamp>& stamp() const noexcept {
        return stamp_;
    }
    /// Whether this snapshot was joined for `screen`.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        return joined() && screen.id == screenId_;
    }

private:
    constexpr FrameSnapshot(std::string_view screenId, const SnapshotStamp& stamp) noexcept : stamp_{stamp}, screenId_{screenId} {}

    std::optional<SnapshotStamp> stamp_{};
    std::string_view             screenId_{};
};

static_assert(!std::is_aggregate_v<FrameSnapshot>, "a FrameSnapshot must only be obtainable through join()");

[[nodiscard]] mdux::core::Result<FrameStats, ScreenError> render(const ScreenPackage&    screen,
                                                                 mdux::draw::DrawList&   list,
                                                                 const LocaleBinding&    languages  = {},
                                                                 const ImageBinding&     image      = {},
                                                                 const SignalBinding&    signals    = {},
                                                                 const ReadingBinding&   readings   = {},
                                                                 const StatusBinding&    status     = {},
                                                                 const TextInputBinding& inputs     = {},
                                                                 const ViewportBinding&  viewports  = {},
                                                                 const ThemeBinding&     theme      = {},
                                                                 const StateBinding&     states     = {},
                                                                 const ChoiceBinding&    choices    = {},
                                                                 const RangeBinding&     ranges     = {},
                                                                 const SelectionBinding& selections = {},
                                                                 const ScalarBinding&    scalars    = {},
                                                                 const ChartBinding&     charts     = {},
                                                                 const TableBinding&     tables     = {},
                                                                 const KeyboardView&     keyboards  = {},
                                                                 const DateTimeBinding&  dates      = {},
                                                                 const MotionView&       motion     = {},
                                                                 const AlarmBinding&     alarms     = {},
                                                                 const ParameterBinding& parameters = {},
                                                                 const PageBinding&      pages      = {},
                                                                 const NoticeQueue&      notices    = {},
                                                                 const ConfirmView&      confirm    = {},
                                                                 const QuantityBinding&  quantities = {},
                                                                 const QuantityView&     quantityEntry = {},
                                                                 const LimitBinding&     limits     = {},
                                                                 const LimitView&        limitEdit  = {},
                                                                 const SweepBinding&     sweeps     = {},
                                                                 const TrendBinding&     trends     = {},
                                                                 const DurationBinding&  durations  = {},
                                                                 const PatientBinding&   patients   = {},
                                                                 const LockBinding&      locks      = {},
                                                                 const LockView&         unlocking  = {},
                                                                 const FrameSnapshot&    snapshot   = {}) noexcept;

/**
 * @brief What a press on a control resolves to: which node, what it is traced to, and what to do.
 *
 * The whole of what crosses this boundary in the press direction. The host owns the input device,
 * the gesture, the debounce and the confirmation dialogue if it has one; what it does not own is
 * *which control is under a coordinate*, because that is the layout the compiler resolved, and a
 * host that re-derived it would be maintaining a second copy of the screen.
 *
 * ## Why two fields for one action, rather than one
 *
 * `event` is a `CriticalButton`'s and `source` is a `Button`'s, and exactly one of them is ever set.
 * They are not the same kind of thing and folding them into one string would say they were. An
 * `event` is a member of the closed `SystemEvent` set the shared contract fixes (#219), so the host
 * has a finite, enumerable set of behaviours to implement and a compiler can tell it when it has
 * missed one. A `source` is an open name a product chose for its own action table - `"FREEZE"` - and
 * nothing outside that product can say what it means or check that anything implements it. Making
 * the safety-relevant control the one with the closed set is the point of having two components.
 *
 * ## `requirement` travels with the action, and that is the issue's own claim
 *
 * A `CriticalButton` must declare a `requirement:` - the dictionary requires it, `validatePayload()`
 * refuses a compiled node without one, and `resolvePress()` refuses to resolve a press on one that
 * somehow has none. So a host acting on a critical press is holding, in the same value, the id the
 * action is traced to in the software development file. That is what makes the action traceable from
 * the screen rather than by a convention nobody can check: `requirementOf()` reads the same field a
 * traceability matrix export walks, and this hands it to the code that performs the action.
 *
 * A `Button`'s `requirement` is optional in the dictionary and is empty when it declares none.
 */
/// What a press on a selection control asks of the host (#486). The host applies it with
/// `selectionChosen()`, `selectionStepped()` or `selectionPage()`, or opens and closes the list; a
/// press changes nothing by itself.
enum class SelectionCommand : std::uint8_t {
    Open,    ///< a closed `Dropdown`'s face
    Cancel,  ///< leave an open `Dropdown`: its face, a press outside it, or Escape
    Choose,  ///< the option in `PressAction::option`
    PreviousPage,
    NextPage,
    StepBack,  ///< a `WheelPicker` by one row
    StepForward,
};

struct PressAction {
    std::string_view           nodeId{};       ///< the control the press landed on
    std::string_view           requirement{};  ///< empty only for a `Button` that declares none
    std::string_view           source{};       ///< a `Button`'s action name or a control's binding; empty on a critical one
    std::optional<SystemEvent> event{};        ///< a `CriticalButton`'s closed action; `nullopt` otherwise
    /// The option pressed on a `RadioGroup` or `SegmentedControl` (#449); 0 for every other control.
    /// A boolean choice carries no new value: the host owns it and decides what the press means.
    /// On a range control (#450), the part pressed: a `Stepper`'s button (0 decreases, 1 increases) or a
    /// `RangeSlider`'s limit (0 low, 1 high).
    std::uint32_t option{0};
    /// On a `Slider` or `RangeSlider`, the grid value under the pointer, so the release of a drag carries
    /// the value it was released at. Absent for every other control.
    std::optional<std::int64_t> value{};
    /// On a selection control, what is asked; `option` is then the part pressed. Absent otherwise.
    std::optional<SelectionCommand> command{};
    /// Inactive unless the control declares hold-to-repeat (#487); `HeldRepeat` is what honours it.
    HoldRepeat repeat{};
    /// Where a `Button` or `IconButton` leads (#529); `Navigator` resolves it. Undeclared on every other control.
    NavigationSpec navigation{};
    /// The answer pressed on a `Dialog` or `MessageBox` (#533), as its button's name; empty otherwise.
    std::string_view answer{};
    /// On a `ConfirmAction` (#540), how it is confirmed. Such a press carries **no `event`**: it is only the start
    /// of a gesture, and `mdux.medui.confirm` is the one place that action's event comes from.
    std::optional<ConfirmMode> confirm{};
    /// On a `QuantityInput` (#541), what was pressed. It applies nothing: `mdux.medui.quantity` is the one place a
    /// value comes from, after a read-back.
    std::optional<QuantityPart> quantity{};
    /// On a `LimitEditor` pressed by a pointer (#542). Absent for a keyboard activation, which names the node and,
    /// in `option`, the limit.
    std::optional<LimitPress> limit{};
    /// On a `RegionSelector` (#549), the ID of the region pressed; `option` is its position and `requirement` is the
    /// region's own, not the control's. Empty otherwise.
    std::string_view region{};

    [[nodiscard]] constexpr bool operator==(const PressAction&) const noexcept = default;
};

/**
 * @brief Resolves a surface coordinate to the control it presses, or to nothing.
 *
 * @param screen a compiled screen, normally the `constexpr` one a generated translation unit holds
 * @param x      surface x, in the same pixel space `NodeRect` is resolved in
 * @param y      surface y
 *
 * An engaged optional is a press on a control; `nullopt` is a press that landed on no control, which
 * is the ordinary case and not an error - most of a screen is not a button.
 *
 * ## Refusals, and why a press is the wrong place to be lenient
 *
 * `UnimplementedEvent` for a `CriticalButton` whose `on_press` is not a member of the closed
 * `SystemEvent` set, and `UntracedCriticalControl` for one that declares no requirement. Both are
 * already compile errors - `MEDUI-E034` and the dictionary's required-field rule at build time,
 * `validatePayload()` in the `static_assert` a generated screen carries - so neither can reach a
 * device through the normal path. They are here because a screen assembled by hand at run time never
 * met that `static_assert`, and #17 names the failure this closes in as many words: a screen that can
 * name any system event can name one nothing implements, *worst discovered on the press of a critical
 * button*. Returning `NoOp` for an unrecognised event would be exactly that discovery deferred
 * forever - the press would be swallowed, the host would report success, and nothing would halt.
 *
 * ## Overlap resolves to the control on top
 *
 * Nodes are searched from the end of the package, so the last node - the one drawn over its
 * neighbours - wins. Overlap is possible only through `position:`, since flow layout cannot produce
 * it, and the rule is the one an operator's eyes already apply: they press what they can see. Any
 * other answer would resolve a press to a control the frame does not show.
 *
 * The same rule makes every node **opaque to a press**, not only the controls. A label, a viewport
 * or a panel positioned over a button takes the press and yields `nullopt`; the search does not
 * continue through it to the button underneath. Resolving through would fire a control the operator
 * cannot see, which is the one outcome worse than a press that did nothing. Note that a `Row`'s
 * synthetic `Panel` never does this to its own children: the solver emits the panel before them, so
 * a backward search reaches the children first.
 *
 * Bounded, allocation-free and `noexcept`: one pass over the node list, integer comparisons only,
 * and nothing written anywhere. It reads no binding and records no frame, so a host may call it
 * between frames or on a thread that never draws.
 */
///
/// `selections` says where each selection control stands (#486). While a `Dropdown` is open, a press
/// on a row or a pager of its list chooses or pages and one elsewhere inside the list does nothing; a
/// press outside the list resolves to its `Cancel` and to nothing beneath, except a `CriticalButton`, whose action is never swallowed by an open list.
///
/// `locks` is the screen's lock (#548). While it is locked, a `CriticalButton` included, nothing resolves; a screen with
/// a `ScreenLock` and no binding that opens it is locked. The unlock gesture is `mdux.medui.lock`'s and is not a press.
///
/// `image` is the baked image the screen draws. A `RegionSelector` (#549) resolves only while it is bound and is the
/// one the screen approved: without it the picture is not drawn, and a press on an unseen picture would name a
/// site nobody looked at. Pass the binding `render()` is given.
[[nodiscard]] mdux::core::Result<std::optional<PressAction>, ScreenError> resolvePress(const ScreenPackage&    screen,
                                                                                       std::int32_t            x,
                                                                                       std::int32_t            y,
                                                                                       const LockBinding&      locks,
                                                                                       const SelectionBinding& selections = {},
                                                                                       const TableBinding&     tables     = {},
                                                                                       const KeyboardView&     keyboards  = {},
                                                                                       const DateTimeBinding&  dates      = {},
                                                                                       const MotionView&       motion     = {},
                                                                                       const PageBinding&      pages      = {},
                                                                                       const ImageBinding&     image      = {}) noexcept;

/**
 * @brief Hold-to-repeat of one held pointer press, driven by injected time (#487, ADR-044).
 *
 * Only a control that declares `repeat` is held here; every other press stays with `PressLatch` and
 * activates on release. A repeating control activates **at the press**, once more after its delay,
 * then once per interval while the pointer stays on it. Release, cancellation, the pointer leaving
 * the control, the control becoming ineligible and time running backwards all stop it, and nothing
 * resumes it but a new press.
 *
 * `advance()` yields at most one activation per call and never catches up: a host that stalls for ten
 * intervals gets one activation, not ten, so a setting cannot jump further than the operator saw it
 * move. The class reads no clock: `nowMs` is the time the host injects (ADR-018 clause 6).
 *
 * Pointer only. A held `Enter` repeats nothing; the keyboard's repeat policy is A8's to decide.
 *
 * The pointer can stay still while the screen under it changes: a list that opens takes the press. A
 * host therefore calls `moved()` with the held position resolved against its current views before it
 * calls `advance()`.
 *
 * Holds `string_view`s into the screen's storage: `cancel()` before that storage is rebuilt.
 */
class HeldRepeat {
public:
    using Ineligible = std::span<const std::string_view>;

    /// A primary pointer press that resolved to `pressed` at `nowMs`. Returns the activation to perform
    /// now for a repeating control; nothing for any other, which this object then does not hold. `lock` is
    /// `lockout(owner, locks)`: the locale the hold began in is part of it (#557), and a hold goes on in no other.
    [[nodiscard]] std::optional<PressAction> press(const std::optional<PressAction>& pressed, std::uint64_t nowMs, Lockout lock) noexcept {
        cancel();
        if (!pressed.has_value() || !pressed->repeat.active()) {
            return std::nullopt;
        }
        locale_ = lock.locale();
        held_  = pressed;
        last_  = nowMs;
        since_ = nowMs;
        wait_  = pressed->repeat.delayMs;
        return pressed;
    }

    /// Injected time has reached `nowMs`: the held activation if one is due, at most one per call. A locked screen
    /// (#548) ends the hold.
    [[nodiscard]] std::optional<PressAction> advance(std::uint64_t nowMs, Lockout lock, Ineligible ineligible = {}) noexcept {
        if (!held_.has_value()) {
            return std::nullopt;
        }
        if (nowMs < last_ || lock == Lockout::Locked || lock.locale() != locale_ || std::ranges::contains(ineligible, held_->nodeId)) {
            cancel();
            return std::nullopt;
        }
        last_ = nowMs;
        // Elapsed time rather than a deadline, which could wrap and fire at once.
        if (nowMs - since_ < wait_) {
            return std::nullopt;
        }
        // From now, not from when it was due: a late call must not bring the next activation closer.
        since_ = nowMs;
        wait_  = held_->repeat.intervalMs;
        return held_;
    }

    /// The pointer moved and now resolves to `under`: leaving the held control, or its part, stops it.
    void moved(const std::optional<PressAction>& under) noexcept {
        if (held_.has_value() && (!under.has_value() || under->nodeId != held_->nodeId || under->option != held_->option)) {
            cancel();
        }
    }

    /// Release, cancellation, focus loss, a screen-storage rebuild, a dropped batch.
    void release() noexcept {
        cancel();
    }
    void cancel() noexcept {
        held_.reset();
        last_   = 0;
        since_  = 0;
        wait_   = 0;
        locale_ = LocaleKey::none();
    }

    [[nodiscard]] bool holding() const noexcept {
        return held_.has_value();
    }

private:
    std::optional<PressAction> held_{};
    std::uint64_t              last_{0};
    std::uint64_t              since_{0};  ///< the activation the current wait is measured from
    std::uint32_t              wait_{0};
    LocaleKey                  locale_{};  ///< the selection the hold began in (#557)
};

/// How many focus stops a node has: one per separately operated part, and none for a node the keyboard
/// does not operate (a display, an on-screen keyboard, a date control).
[[nodiscard]] std::size_t focusStopCount(const CompiledNode& node) noexcept;

/// Where stop `part` of `node` is while nothing is open or paged; empty for a part only an open list shows.
/// The compiler measures the directional table from these (ADR-060).
[[nodiscard]] std::optional<NodeRect> focusStopArea(const CompiledNode& node, std::size_t part) noexcept;

/// Whether a pointer can reach stop `part` of node `index`, nothing being open.
[[nodiscard]] bool focusStopReachable(const ScreenPackage& screen, std::size_t index, std::size_t part) noexcept;

/// The request a `TextInput` makes when its value is committed from a keyboard. Like a
/// `PressAction`, it is a record for the host and executes nothing.
struct KeyboardCommit {
    std::string_view nodeId{};
    std::string_view source{};

    [[nodiscard]] constexpr bool operator==(const KeyboardCommit&) const noexcept = default;
};

/**
 * @brief Keyboard operation of a compiled screen: which node is focused and which button a held
 *        `Enter` has armed (ADR-018, keyboard amendment).
 *
 * A focusable node is a `Button`, `CriticalButton`, `TextInput` or choice control that is not
 * listed in `ineligible` and that a pointer can reach: at least one pixel of it, inside the surface, is not
 * covered by a later node. Nothing is focused unless the screen declares `initialFocus` and the host calls
 * `enter()`.
 *
 * ADR-060. Traversal follows the screen's authored `focusOrder`, or the compiled node order without one.
 * `focusNext()` and `focusPrevious()` wrap inside the current group; the group calls cross groups. A
 * directional key follows the compiled neighbour table. A slider is *engaged* by `Enter`: a turn or a
 * direction then changes a staged value the host shows and does not apply, a second `Enter` asks for it,
 * and `leave()` drops it. Under a modal layer the stops are the layer's and the `CriticalButton`s beneath.
 *
 * A `RadioGroup` and a `SegmentedControl` are one stop per option, in option order, so `Enter` acts on
 * the option focus names (#449); each option must itself be reachable by a pointer. A `Stepper` is one
 * stop per button and a `RangeSlider` one per limit; `Enter` presses a stepper button, and a focused
 * slider value is set with `rangeKey()` (#450).
 *
 * A selection control (#486) is one stop per part shown now: the rows and paging buttons of an
 * `OptionList`, the two buttons of a `WheelPicker`, a `Dropdown`'s face and, while it is open, its
 * list. While a list is open the stops are its own and the `CriticalButton`s, as for a pointer, and
 * `escape()` asks to cancel it. Every call that depends on the view takes the `SelectionBinding`, and a
 * paged table is a stop only where the `TableBinding` passed binds it: unbound, it is not drawn.
 *
 * The pointer latch stays `PressLatch`; the host reports pointer presses and releases here too,
 * because a press moves focus and a release withdraws a key arm. A key release never touches the
 * pointer latch. Eligibility is the host's: every call that depends on it takes the ids of the
 * nodes that are not eligible now.
 *
 * Every call takes the screen's `LockBinding` (#548). While the screen is locked the operator holds no focus, no arm
 * and no staged value and every call asks nothing; a screen with a `ScreenLock` and no binding that opens it is
 * locked. The unlock by keys is `mdux.medui.lock`'s.
 *
 * Holds `string_view`s into the screen's storage: `blur()` before that storage is rebuilt.
 */
class KeyboardOperator {
public:
    using Ineligible = std::span<const std::string_view>;

    [[nodiscard]] constexpr std::string_view focused() const noexcept {
        return focused_;
    }  ///< empty = none
    [[nodiscard]] constexpr std::string_view armed() const noexcept {
        return armed_;
    }  ///< empty = none
    /// The focused option of a `RadioGroup` or `SegmentedControl`; 0 for any other node or none.
    [[nodiscard]] constexpr std::uint32_t focusedOption() const noexcept {
        return option_;
    }

    /// The baked image the screen draws, as `resolvePress()` takes it: a `RegionSelector`'s regions are stops only
    /// while it is bound and approved (#549), so a host calls this before `enter()`. A change of image drops what was
    /// armed. The binding holds values only, never a view into the caller's pixels.
    void showImage(const ImageBinding& image) noexcept {
        if (!image_.sameImageAs(image)) {
            armed_ = {};
        }
        image_ = image;
    }

    /// Takes the screen's initial focus, or none. Drops what was engaged or armed.
    void enter(const ScreenPackage&    screen,
               const LockBinding&      locks,
               Ineligible              ineligible = {},
               const SelectionBinding& selections = {},
               const TableBinding&     tables     = {},
               const PageBinding&      pages      = {}) noexcept;

    /// A modal layer opened over `beneath`: remembers the focus, confines it to `layer` (later calls pass
    /// `layer` as the screen) and enters it. One layer at a time, as `Navigator` opens them.
    void openLayer(const ScreenPackage&    layer,
                   const ScreenPackage&    beneath,
                   const LockBinding&      locks,
                   Ineligible              ineligible = {},
                   const SelectionBinding& selections = {},
                   const TableBinding&     tables     = {},
                   const PageBinding&      pages      = {}) noexcept;
    /// The layer closed: lifts the confinement and restores the focus that opened it, if still focusable.
    void closeLayer(const ScreenPackage&    screen,
                    const LockBinding&      locks,
                    Ineligible              ineligible = {},
                    const SelectionBinding& selections = {},
                    const TableBinding&     tables     = {},
                    const PageBinding&      pages      = {}) noexcept;

    /// The first stop of the next or previous focus group, wrapping.
    void focusNextGroup(const ScreenPackage&    screen,
                        const LockBinding&      locks,
                        Ineligible              ineligible = {},
                        const SelectionBinding& selections = {},
                        const TableBinding&     tables     = {},
                        const PageBinding&      pages      = {}) noexcept;
    void focusPreviousGroup(const ScreenPackage&    screen,
                            const LockBinding&      locks,
                            Ineligible              ineligible = {},
                            const SelectionBinding& selections = {},
                            const TableBinding&     tables     = {},
                            const PageBinding&      pages      = {}) noexcept;

    /// A directional key (`Direction*`, or `CaretLeft`/`CaretRight` that no field consumed): moves focus by
    /// the compiled table, or steps the engaged value (up and right increase). A repeat moves focus and
    /// never steps a value.
    void move(const ScreenPackage&         screen,
              const mdux::medui::KeyEvent& event,
              const LockBinding&           locks,
              Ineligible                   ineligible = {},
              const SelectionBinding&      selections = {},
              const TableBinding&          tables     = {},
              const MotionView&            motion     = {},
              const PageBinding&           pages      = {}) noexcept;

    /// Starts a new accepted batch: `maxDetentsPerBatch` detents may be applied again.
    constexpr void beginBatch() noexcept {
        detents_ = maxDetentsPerBatch;
    }

    /// An encoder turn: steps the engaged value, or traverses (`PushTurn` crosses groups). Detents past the
    /// batch's budget are dropped. Withdraws the arm.
    void rotate(const ScreenPackage&            screen,
                const mdux::medui::RotaryEvent& event,
                const LockBinding&              locks,
                Ineligible                      ineligible = {},
                const SelectionBinding&         selections = {},
                const TableBinding&             tables     = {},
                const MotionView&               motion     = {},
                const PageBinding&              pages      = {}) noexcept;

    /// The slider being adjusted, or empty, and the value staged for it, which the host shows.
    [[nodiscard]] constexpr std::string_view engaged() const noexcept {
        return engaged_;
    }
    [[nodiscard]] constexpr std::int64_t staged() const noexcept {
        return staged_;
    }
    /// Whether what is staged still answers `slot`: neither its value nor its upper bound moved since engagement.
    [[nodiscard]] constexpr bool engagementHolds(const RangeSlot& slot) const noexcept {
        return slot.nodeId == engaged_ && slot.value == baseline_ && slot.upper == baselineUpper_;
    }
    /// Drops what is staged once the host's binding moved (ADR-060), so it is never shown or stepped in place of
    /// the new value. A host calls it with each frame's binding.
    void revalidateEngagement(const RangeBinding& ranges) noexcept {
        if (engaged_.empty()) {
            return;
        }
        if (const RangeSlot* const slot = ranges.find(engaged_); slot == nullptr || !engagementHolds(*slot)) {
            disengage();
        }
    }
    /// `Cancel` or `Back` while engaged: drops the staged value. False when nothing was engaged.
    constexpr bool leave() noexcept {
        const bool was = !engaged_.empty();
        disengage();
        return was;
    }

    /// Focuses the next focusable node, wrapping, and clears the arm.
    void focusNext(const ScreenPackage&    screen,
                   const LockBinding&      locks,
                   Ineligible              ineligible = {},
                   const SelectionBinding& selections = {},
                   const TableBinding&     tables     = {},
                   const PageBinding&      pages      = {}) noexcept;
    /// `focusNext()` backwards. An MduX addition: the keyboard rules name only the forward step.
    void focusPrevious(const ScreenPackage&    screen,
                       const LockBinding&      locks,
                       Ineligible              ineligible = {},
                       const SelectionBinding& selections = {},
                       const TableBinding&     tables     = {},
                       const PageBinding&      pages      = {}) noexcept;

    /// Focuses `nodeId` on the host's request; clears focus if it names no focusable node.
    void focus(const ScreenPackage&    screen,
               std::string_view        nodeId,
               const LockBinding&      locks,
               Ineligible              ineligible = {},
               const SelectionBinding& selections = {},
               const TableBinding&     tables     = {},
               const PageBinding&      pages      = {}) noexcept;

    /// A primary pointer press at a surface coordinate: focuses the eligible `TextInput` it hits,
    /// and clears focus otherwise.
    void pointerPressed(const ScreenPackage&    screen,
                        std::int32_t            x,
                        std::int32_t            y,
                        const LockBinding&      locks,
                        Ineligible              ineligible = {},
                        const SelectionBinding& selections = {},
                        const KeyboardView&     keyboards  = {},
                        const PageBinding&      pages      = {}) noexcept;
    /// A primary pointer release: withdraws a key arm and never activates it.
    constexpr void pointerReleased() noexcept {
        armed_ = {};
    }

    /// Withdraws the arm and any staged value, and keeps focus: pointer cancellation, a dropped batch, a
    /// remapped surface.
    constexpr void cancel() noexcept {
        armed_ = {};
        disengage();
    }
    /// Clears focus and the arm: focus loss, Escape, a screen-storage rebuild.
    constexpr void blur() noexcept {
        focused_     = {};
        armed_       = {};
        option_      = 0;
        onBeneath_   = false;
        disengage();
    }
    /// Clears focus and the arm if the focused node was removed or is no longer eligible.
    void revalidate(const ScreenPackage&    screen,
                    const LockBinding&      locks,
                    Ineligible              ineligible = {},
                    const SelectionBinding& selections = {},
                    const TableBinding&     tables     = {},
                    const PageBinding&      pages      = {}) noexcept;

    /// `Enter` (`KeyCode::Commit`) going down. Arms a focused button, or returns the commit of a
    /// focused `TextInput`. A repeated or modified press does neither.
    [[nodiscard]] std::optional<KeyboardCommit> enterDown(const ScreenPackage&         screen,
                                                          const mdux::medui::KeyEvent& event,
                                                          const LockBinding&           locks,
                                                          Ineligible                   ineligible = {},
                                                          const SelectionBinding&      selections = {},
                                                          const TableBinding&          tables     = {},
                                                          const MotionView&            motion     = {},
                                                          const PageBinding&           pages      = {}) noexcept;

    /// `Enter` going up. Yields the armed button's action if that button is still focused and
    /// eligible and no modifier is held; clears the arm either way. Refuses a `CriticalButton`
    /// exactly as `resolvePress()` does. On a slider bound in `ranges` it engages, and on the engaged one
    /// it yields the staged value, unless the host's value changed since engagement.
    [[nodiscard]] mdux::core::Result<std::optional<PressAction>, ScreenError> enterUp(const ScreenPackage&         screen,
                                                                                      const mdux::medui::KeyEvent& event,
                                                                                      const LockBinding&           locks,
                                                                                      Ineligible                   ineligible = {},
                                                                                      const SelectionBinding&      selections = {},
                                                                                      const TableBinding&          tables     = {},
                                                                                      const MotionView&            motion     = {},
                                                                                      const RangeBinding&          ranges     = {},
                                                                                      const PageBinding&           pages      = {}) noexcept;

    /// Escape (`KeyCode::Cancel`) going down while a `Dropdown` is open: its `Cancel`. Nothing otherwise.
    [[nodiscard]] mdux::core::Result<std::optional<PressAction>, ScreenError> escape(const ScreenPackage&         screen,
                                                                                     const mdux::medui::KeyEvent& event,
                                                                                     const SelectionBinding&      selections,
                                                                                     const LockBinding&           locks,
                                                                                     const MotionView&            motion = {},
                                                                                     const PageBinding&           pages  = {}) noexcept;

private:
    void traverse(const ScreenPackage& screen, Ineligible ineligible, const SelectionBinding& selections, const TableBinding& tables, const PageBinding& pages, bool forward) noexcept;
    void crossGroup(const ScreenPackage& screen, Ineligible ineligible, const SelectionBinding& selections, const TableBinding& tables, const PageBinding& pages, bool forward) noexcept;
    void take(std::string_view nodeId, std::size_t part, bool beneath) noexcept;
    /// Whether the screen, or the one beneath the open layer, is locked; it then drops everything held.
    [[nodiscard]] bool locked(const ScreenPackage& screen, const LockBinding& locks) noexcept {
        // The role the host operates as is part of what a focus, an arm or a staged value was begun under (#550, ADR-085):
        // when it differs from the one the last call stated, everything held ends. Copied, never viewed, and compared whole.
        // The locale the host operates in is part of it too (#557, ADR-091): a focus, an arm or a staged value begun in
        // one language is not carried into another.
        if (locks.localeKey() != locale_) {
            blur();
            marked_ = {};
            locale_ = locks.localeKey();
        }
        const std::string_view stated = locks.role();
        if (stated != std::string_view{role_.data(), roleLength_}) {
            blur();
            marked_ = {};
            roleLength_ = static_cast<std::uint8_t>(std::min(stated.size(), role_.size()));
            std::ranges::copy_n(stated.begin(), roleLength_, role_.begin());
            // A role longer than any name cannot match a variant, and is held as the empty one so it never compares equal.
            if (stated.size() > role_.size()) {
                roleLength_ = 0;
            }
        }
        if (!suppressedByLock(screen, locks) && !(beneath_.has_value() && suppressedByLock(*beneath_, locks))) {
            return false;
        }
        blur();
        return true;
    }
    [[nodiscard]] const ScreenPackage& owner(const ScreenPackage& screen) const noexcept {
        return onBeneath_ && beneath_.has_value() ? *beneath_ : screen;
    }
    void           step(bool increase) noexcept;
    constexpr void disengage() noexcept {
        engaged_ = {};
        spec_    = nullptr;
    }

    std::string_view focused_{};
    std::string_view armed_{};
    std::uint32_t    option_{0};
    bool             onBeneath_{false};  ///< the focus is a critical control beneath the open layer
    std::int32_t     detents_{maxDetentsPerBatch};
    std::optional<ScreenPackage> beneath_{};
    std::string_view marked_{};  ///< the focus that opened the layer
    std::uint32_t    markedOption_{0};
    std::string_view engaged_{};
    const RangeSpec* spec_{nullptr};
    std::int64_t     staged_{0};
    std::int64_t                baseline_{0};  ///< the host's value when it was engaged
    std::optional<std::int64_t> baselineUpper_{};  ///< and its upper bound: either one moving drops what was staged
    std::int64_t     low_{0};       ///< the staged value's bounds: a RangeSlider's limits never cross
    std::int64_t     high_{0};
    ImageBinding image_{};  ///< what `showImage()` was last given (#549)
    std::array<char, maxRoleNameLength> role_{};  ///< the role the last call stated, copied (#550)
    std::uint8_t                        roleLength_{0};
    LocaleKey                           locale_{};  ///< the locale the last call stated (#557)
};

}  // namespace mdux::medui
