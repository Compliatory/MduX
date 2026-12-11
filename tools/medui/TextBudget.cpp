// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-17
//
// MduX — mdux.tools.medui.textbudget
// Role: Widest-approved-translation measurement and dynamic-text charset validation.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-010 No on-device text shaping
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read tests/medui/TextBudgetTests.cpp and ADR-010 first. Measure against the widest approved translation, not the
//      authoring locale, or a clipped word ships in a language nobody reviewed. The logical-measurement mode
//      (lineMetrics set) reports each axis once from the worst case; the font mode reports per locale. Keep them apart.

module;

module mdux.tools.medui.textbudget;

import std;
import mdux.font.schema;
import mdux.medui.field;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.text.draw;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.layout;
import mdux.tools.medui.semantic;

namespace mdux::tools::medui {

namespace {

/// One component field whose value names a dynamic-text source.
///
/// Both entries are `Identifier`-domain fields in the shared component model, and both describe
/// text the baker never positioned. `NumericDisplay`'s `template:` and every quoted `source:` are
/// absent on purpose - see the module comment for why a product identifier cannot be expanded into
/// code points here.
struct DynamicField {
    std::string_view component;
    std::string_view field;
};

// `Clock` is deliberately absent. Its `format:` is a member of a closed set whose rendering the
// shared contract fixes (MEDUI-DEC-006), so it is measured rather than resolved through a
// product-supplied table. `TextInput`'s `charset:` stays here because a glyph set is still an open
// name, resolved against the packages a build bakes.
constexpr std::array dynamicFields{
    DynamicField{.component = "TextInput", .field = "charset"},
    DynamicField{.component = "TextArea", .field = "charset"}
};

[[nodiscard]] bool namesDynamicText(std::string_view component, std::string_view field) noexcept {
    return std::ranges::any_of(dynamicFields, [component, field](const DynamicField& entry) {
        return entry.component == component && entry.field == field;
    });
}

/// Whether a field carries a fixed rendering the compiler measures without a dynamic-text table.
[[nodiscard]] bool carriesFixedText(std::string_view component, std::string_view field) noexcept {
    return field == "format" && (component == "Clock" || mdux::medui::durationKindFromWire(component).has_value());
}

/// Whether a field names a rendering in the product's numeric-template table (#258).
///
/// Separate from `namesDynamicText()` because the two tables answer different questions. A
/// dynamic-text rule says which code points a name *can produce*, which is a charset claim; a
/// numeric template says what shape a name *renders as*, which is a geometry claim. A single table
/// carrying both would let a rule answer one and be consulted for the other.
[[nodiscard]] bool namesNumericTemplate(std::string_view component, std::string_view field) noexcept {
    return component == "NumericDisplay" && field == "template";
}

/// Whether a field declares how many cells a fixed-pitch text field has (#260).
///
/// A third question again, and separate for the reason the other two are: `max_length` names neither
/// a charset nor a rendering, but a *count* - and what that count costs in pixels is the font
/// package's answer rather than any product table's.
[[nodiscard]] bool namesFieldLength(std::string_view component, std::string_view field) noexcept {
    return (component == "TextInput" || component == "TextArea") && field == "max_length";
}

// The slot model, the pen arithmetic and the worst-case envelope used to live here as
// `isClockDigitSlot()`, `clockSlot()`, `toPixels()` and the walk inside `checkClockFormat()`. They
// are `mdux.medui.reading`'s now (#258), in the governed zone, and this stage imports them.
//
// That move is ADR-008 decision 1's doctrine applied to text, and ADR-010 decision 4's amendment
// depends on it: the runtime places a live reading with this arithmetic, and a compile-time bound
// computed by a *second* copy of it would certify a box the device could still overflow. One
// implementation is what makes the certificate mean something.

/// Finds a component in the dictionary semantic analysis published, rather than a second copy of it.
[[nodiscard]] const ComponentRule* ruleFor(std::string_view component) noexcept {
    const std::span<const ComponentRule> dictionary = componentDictionary();
    const auto                           found      = std::ranges::find(dictionary, component, &ComponentRule::name);
    return found == dictionary.end() ? nullptr : &*found;
}

[[nodiscard]] const FieldRule* ruleFor(const ComponentRule& component, std::string_view field) noexcept {
    const auto found = std::ranges::find(component.fields, field, &FieldRule::name);
    return found == component.fields.end() ? nullptr : &*found;
}

/**
 * @brief The first code point in an ascending range that is not a Unicode scalar value, if any.
 *
 * Two shapes are not characters and cannot be drawn by anything: the surrogate block U+D800..U+DFFF,
 * which exists only to encode other code points in UTF-16, and anything past U+10FFFF. The lowest
 * one a range names is returned, so the diagnostic points at the first offending code point rather
 * than at whichever rule happened to be tested first.
 *
 * `range` is assumed ascending; a descending range names nothing and is the caller's to skip.
 */
[[nodiscard]] std::optional<std::uint32_t> firstNonScalar(mdux::font::CharsetRange range) noexcept {
    constexpr std::uint32_t firstSurrogate  = 0xD800;
    constexpr std::uint32_t lastSurrogate   = 0xDFFF;
    constexpr std::uint32_t lastScalarValue = 0x10FFFF;

    const auto first = static_cast<std::uint32_t>(range.first);
    const auto last  = static_cast<std::uint32_t>(range.last);

    if (first <= lastSurrogate && last >= firstSurrogate) {
        return std::max(first, firstSurrogate);
    }
    if (last > lastScalarValue) {
        return std::max(first, lastScalarValue + 1);
    }
    return std::nullopt;
}

/**
 * @brief Measures the ink one baked run paints.
 *
 * The decode is `mdux::text::draw::decodeRecord()` and the placement arithmetic is
 * `addGlyphRect()`'s: the pen plus the glyph's `bitmapOriginX`, and `bitmapOriginY` *above* the
 * record's baseline. Restating either would be the second path this stage exists to avoid, so what
 * is restated is only the part that has no shared helper - taking the union of the rectangles.
 *
 * Blank glyphs are skipped exactly as `recordRun()` skips them: they paint nothing, so they cannot
 * overflow a box visibly, and counting a trailing space as ink would reject screens that render
 * correctly.
 */
[[nodiscard]] TextExtent measureRun(const mdux::font::FontPackage& fontPackage, std::span<const std::byte> records) {
    if (records.size() % mdux::text::draw::recordSize != 0) {
        throw std::logic_error(
            std::format("text budget received {} bytes, which is not a whole number of {}-byte run records", records.size(), mdux::text::draw::recordSize));
    }

    bool         inked{false};
    std::int64_t left{0};
    std::int64_t right{0};
    std::int64_t top{0};
    std::int64_t bottom{0};

    for (std::size_t offset = 0; offset < records.size(); offset += mdux::text::draw::recordSize) {
        const auto placement = mdux::text::draw::decodeRecord(records.subspan(offset, mdux::text::draw::recordSize));
        if (!placement.has_value()) {
            throw std::logic_error(
                std::format("text budget could not decode the run record at byte {}: {}", offset, mdux::text::draw::describe(placement.error())));
        }
        if (placement->packageIndex >= fontPackage.glyphs.size()) {
            throw std::logic_error(std::format("run record at byte {} names glyph {} but font package '{}' holds {}",
                                               offset,
                                               placement->packageIndex,
                                               fontPackage.id,
                                               fontPackage.glyphs.size()));
        }

        const mdux::font::GlyphRecord& glyph = fontPackage.glyphs[placement->packageIndex];
        if (glyph.isBlank()) {
            continue;
        }

        const std::int64_t glyphLeft   = std::int64_t{placement->x} + glyph.bitmapOriginX;
        const std::int64_t glyphTop    = std::int64_t{placement->y} - glyph.bitmapOriginY;
        const std::int64_t glyphRight  = glyphLeft + glyph.width;
        const std::int64_t glyphBottom = glyphTop + glyph.height;

        if (!inked) {
            inked  = true;
            left   = glyphLeft;
            right  = glyphRight;
            top    = glyphTop;
            bottom = glyphBottom;
            continue;
        }
        left   = std::min(left, glyphLeft);
        right  = std::max(right, glyphRight);
        top    = std::min(top, glyphTop);
        bottom = std::max(bottom, glyphBottom);
    }

    if (!inked) {
        return TextExtent{};
    }
    return TextExtent{.width = right - left, .height = bottom - top};
}

/// How many lines a run occupies: the number of distinct baselines (`y`) among its records, which the
/// baker writes in non-decreasing order, one value per line (#402). A combining mark is placed off its
/// line's baseline (#451), so its record is not one. An empty run is one line. `font` is null only for
/// the logical measurements, which hold no mark.
[[nodiscard]] std::int64_t countLines(const mdux::font::FontPackage* font, std::span<const std::byte> records) {
    std::int64_t lines{0};
    std::optional<std::int64_t> previous;
    for (std::size_t offset = 0; offset + mdux::text::draw::recordSize <= records.size(); offset += mdux::text::draw::recordSize) {
        const auto placement = mdux::text::draw::decodeRecord(records.subspan(offset, mdux::text::draw::recordSize));
        if (!placement.has_value()) {
            continue;
        }
        if (font != nullptr && placement->packageIndex < font->glyphs.size()) {
            if (const char32_t point = font->glyphs[placement->packageIndex].codePoint; point >= 0x0300 && point <= 0x036F) {
                continue;
            }
        }
        const std::int64_t baseline = std::int64_t{placement->y};
        if (!previous.has_value() || *previous != baseline) {
            ++lines;
            previous = baseline;
        }
    }
    return std::max<std::int64_t>(lines, 1);
}

/// One fail-closed budget pass over a resolved screen.
class Checker {
public:
    /// Captures the diagnostic path and the packages a screen is measured against.
    Checker(std::string file, TextBudgetInputs inputs) : file_{std::move(file)}, inputs_{inputs} {
        if (inputs_.lineMetrics.has_value()) {
            // Logical measurements stand in for a font package (MEDUI-DEC-012 item 5), so no font or
            // baked locale is wired; the line metrics themselves must describe a real line.
            if (inputs_.lineMetrics->advance <= 0 || inputs_.lineMetrics->height <= 0) {
                throw std::logic_error("text budget received line metrics that are not positive");
            }
            return;
        }
        if (inputs_.font == nullptr) {
            throw std::logic_error("text budget requires the font package the approved locales were baked into");
        }
        checkFontCharset();
        checkLocaleWiring();
    }

    /// Checks one resolved screen, returning no measurements on any diagnostic.
    [[nodiscard]] TextBudgetResult run(const LayoutResult& layout) {
        for (const ResolvedNode& node : layout.nodes) {
            checkNode(node);
        }
        if (!diagnostics_.empty()) {
            measurements_.clear();
            drawn_.clear();
        }
        return TextBudgetResult{
            .measurements = std::move(measurements_), .diagnostics = std::move(diagnostics_), .drawn = std::move(drawn_), .dates = std::move(dates_), .patients = std::move(patients_)};
    }

private:
    /**
     * @brief Checks that the font package's own charset table is walkable, once.
     *
     * The charset walk in `checkDynamicText()` advances by jumping to the end of the range that
     * admitted a code point. That is only a *step* if the range ends somewhere below the type's
     * maximum: a range ending at `0xFFFFFFFF` would make `last + 1` wrap to zero and select the same
     * range forever, so a malformed table would hang the compiler rather than fail it.
     *
     * `FontPackage::validate()` rejects such a range, but this stage takes the package by pointer
     * and never re-validates it - the same reason the produced ranges are treated as untrusted.
     * Trusting one table while distrusting the other was the inconsistency this check removes.
     *
     * Only what the walk relies on is checked: an ascending range that stops at a Unicode scalar
     * value. Sortedness, overlap and glyph coverage belong to `validate()` and are not restated
     * here, because a second partial copy of that contract is worse than none.
     */
    void checkFontCharset() const {
        constexpr std::uint32_t lastScalarValue = 0x10FFFF;
        if (inputs_.font->unitsPerEm == 0 || inputs_.font->pixelSize == 0) {
            throw std::logic_error(std::format("font package '{}' has no usable font-unit-to-pixel scale", inputs_.font->id));
        }
        for (const mdux::font::CharsetRange& range : inputs_.font->restrictedCharset) {
            if (range.last < range.first) {
                throw std::logic_error(std::format("font package '{}' declares a charset range from U+{:04X} down to U+{:04X}",
                                                   inputs_.font->id,
                                                   static_cast<std::uint32_t>(range.first),
                                                   static_cast<std::uint32_t>(range.last)));
            }
            if (static_cast<std::uint32_t>(range.last) > lastScalarValue) {
                throw std::logic_error(std::format("font package '{}' declares a charset range ending at U+{:04X}, past the last Unicode scalar value",
                                                   inputs_.font->id,
                                                   static_cast<std::uint32_t>(range.last)));
            }
        }
    }

    /**
     * @brief Checks the supplied locales against the set the font package approves, once.
     *
     * A budget is a claim about the *worst* approved translation, so the set it was measured over
     * has to be the approved one. Accepting a subset would let a caller hand over the locale it was
     * looking at and receive a screen certified against a set nobody approved - and the omitted
     * translation is precisely the one that overflows, because a locale nobody measured is a locale
     * nobody sized for.
     *
     * Each package's own wiring is checked here too, rather than at the point some key happens to
     * be measured: identity against the font, and a sidecar whose size is the one the package
     * declares. A truncated sidecar that still contains the first run would otherwise measure that
     * run and mismeasure everything after it, which is the failure this check exists to make loud.
     */
    void checkLocaleWiring() const {
        std::vector<std::string_view> supplied;
        supplied.reserve(inputs_.locales.size());

        for (const LocaleText& locale : inputs_.locales) {
            if (locale.package == nullptr) {
                throw std::logic_error("text budget received an approved locale with no text package");
            }
            const std::string_view tag = locale.package->locale;

            if (locale.package->atlasId != inputs_.font->id) {
                throw std::logic_error(
                    std::format("locale '{}' was baked against font package '{}', not '{}'", tag, locale.package->atlasId, inputs_.font->id));
            }
            if (locale.sidecar.size() != locale.package->sidecarByteLength) {
                throw std::logic_error(std::format("locale '{}' declares a {}-byte sidecar and was given {} bytes",
                                                   tag,
                                                   locale.package->sidecarByteLength,
                                                   locale.sidecar.size()));
            }
            if (std::ranges::any_of(supplied, [tag](std::string_view seen) {
                    return seen == tag;
                })) {
                throw std::logic_error(std::format("locale '{}' was supplied twice", tag));
            }
            if (!std::ranges::any_of(inputs_.font->locales, [tag](std::string_view approved) {
                    return approved == tag;
                })) {
                throw std::logic_error(std::format("locale '{}' is not approved by font package '{}'", tag, inputs_.font->id));
            }
            supplied.push_back(tag);
        }

        for (const std::string& approved : inputs_.font->locales) {
            if (!std::ranges::any_of(supplied, [&approved](std::string_view seen) {
                    return seen == approved;
                })) {
                throw std::logic_error(std::format("font package '{}' approves locale '{}', which was not supplied; a "
                                                   "budget measured over a subset of the approved locales is not a budget",
                                                   inputs_.font->id,
                                                   approved));
            }
        }
    }

    void report(Code code, ast::Position position, std::string message) {
        diagnostics_.push_back(diagnose(code, file_, position.line, position.column, std::move(message)));
    }

    /// The vertical extent of `lines` lines under the supplied metrics, saturating rather than wrapping.
    [[nodiscard]] std::int64_t heightOfLines(std::int64_t lines) const {
        const LineMetrics& metrics = *inputs_.lineMetrics;
        const std::int64_t extra   = std::max<std::int64_t>(lines, 1) - 1;
        constexpr std::int64_t top = std::numeric_limits<std::int64_t>::max();
        if (extra > (top - metrics.height) / metrics.advance) {
            return top;
        }
        return extra * metrics.advance + metrics.height;
    }

    /// The room a node's text has: its rectangle, less `faceInset()` on every side for a button, whose border the
    /// runtime keeps its word clear of (#524) - the same function, so a screen approved here is one the runtime draws.
    [[nodiscard]] std::pair<std::int64_t, std::int64_t> roomOf(const ResolvedNode& node) const {
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        const std::int64_t inset = mdux::medui::faceInset(mdux::medui::faceLookOfComponent(node.source.component), bounds);
        return {node.bounds.width - 2 * inset, node.bounds.height - 2 * inset};
    }

    /// Holds one key to the supplied observations: the widest width and the most lines over every
    /// observed locale, each axis reported once (MEDUI-DEC-012 item 1) at the text value.
    void checkObservedKey(const ResolvedNode& node, const ast::Field& field, const ast::Value& value) {
        if (value.kind != ast::ValueKind::TextKey) {
            return;  // MEDUI-E017 or MEDUI-E033, already reported by analyze()
        }
        std::int64_t width{0};
        std::int64_t lines{1};
        std::string  widest;
        bool         observed{false};
        for (const TextObservation& entry : inputs_.observations) {
            if (entry.key != value.text) {
                continue;
            }
            if (!observed || entry.width > width) {
                width  = entry.width;
                widest = std::string{entry.locale};
            }
            lines    = std::max(lines, entry.lines);
            observed = true;
        }
        if (!observed) {
            throw std::logic_error(std::format("text budget was given no measurement of text key '{}'; the supplied measurements must cover every key", value.text));
        }
        const std::int64_t height = heightOfLines(lines);
        const auto [roomWidth, roomHeight] = roomOf(node);
        if (width > roomWidth) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("text key '{}' needs {}px of width in locale '{}', and '{}' leaves {}px", value.text, width, widest, node.id, roomWidth));
        }
        if (const auto limit = maxLinesOf(node); limit.has_value() && lines > *limit) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("text key '{}' needs {} lines, and '{}' declares max_lines: {}", value.text, lines, node.id, *limit));
        }
        if (height > roomHeight) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("text key '{}' needs {}px of height for {} line(s), and '{}' leaves {}px", value.text, height, lines, node.id, roomHeight));
        }
        measurements_.push_back(TextMeasurement{.nodeId = node.id, .field = field.name, .textKey = value.text, .locale = std::move(widest), .extent = {width, height}, .lines = lines});
    }

    /// Measures one key against the supplied observations when there are any, otherwise against the font.
    void keyed(const ResolvedNode& node, const ast::Field& field, const ast::Value& value) {
        if (inputs_.lineMetrics.has_value()) {
            checkObservedKey(node, field, value);
        } else {
            checkTextKey(node, field, value);
        }
    }

    /// The font a node is measured in: its authored typography role's, otherwise the Body font. A role
    /// with no font is MDUX-X008, which the caller reports before this stage runs.
    [[nodiscard]] const mdux::font::FontPackage* fontOf(const ResolvedNode& node) const {
        for (const ast::Field& field : node.source.fields) {
            if (field.name != "typography" || field.value == nullptr) {
                continue;
            }
            for (const RoleFont& role : inputs_.roleFonts) {
                if (role.role == field.value->text) {
                    return role.font;
                }
            }
        }
        return inputs_.font;
    }

    void checkNode(const ResolvedNode& node) {
        font_ = fontOf(node);
        // An unknown component is MEDUI-E011 and belongs to semantic analysis; a synthetic Row
        // background resolves to its originating Row, which carries no text.
        const ComponentRule* component = ruleFor(node.source.component);
        if (component == nullptr) {
            return;
        }
        if (node.source.component == "SweepWaveform") {
            checkSweep(node);
            return;
        }
        if (node.source.component == "RegionSelector") {
            checkRegionSelector(node);
            return;
        }
        if (const auto kind = mdux::medui::choiceKindFromWire(node.source.component); kind.has_value()) {
            checkChoice(node, *kind);
            return;
        }
        if (const auto kind = mdux::medui::rangeKindFromWire(node.source.component); kind.has_value()) {
            checkRange(node, *kind);
            return;
        }
        if (const auto kind = mdux::medui::selectionKindFromWire(node.source.component); kind.has_value()) {
            checkSelection(node, *kind);
            return;
        }

        if (node.source.component == "LimitEditor") {
            checkLimit(node);
            return;
        }
        if (node.source.component == "IconButton") {
            checkIconButton(node);
            return;
        }
        if (node.source.component == "DeviceStatus") {
            checkDeviceStatus(node);
            return;
        }
        if (node.source.component == "PatientBanner") {
            checkPatientBanner(node);
            return;
        }
        if (node.source.component == "ConfirmAction") {
            checkConfirm(node);
            return;
        }
        if (node.source.component == "ScreenLock") {
            checkScreenLock(node);
            return;
        }
        if (node.source.component == "Card") {
            // The title band is narrower than the card, so the word is measured against it (#532).
            if (const ast::Value* title = fieldValue(node, "title"); title != nullptr) {
                const auto field = std::ranges::find(node.source.fields, "title", &ast::Field::name);
                keyed(boxedIn(node, mdux::medui::cardTitle(rectOf(node))), *field, *title);
            }
            return;
        }
        if (node.source.component == "Tabs" || node.source.component == "Wizard") {
            checkTabs(node);
            return;
        }
        if (node.source.component == "Menu") {
            checkMenu(node);
            return;
        }
        if (node.source.component == "Toast") {
            checkToast(node);
            return;
        }
        if (const auto kind = mdux::medui::dialogKindFromWire(node.source.component); kind.has_value()) {
            checkDialog(node, *kind);
            return;
        }
        if (const auto kind = mdux::medui::alarmKindFromWire(node.source.component); kind.has_value()) {
            checkAlarm(node, *kind);
            return;
        }
        if (node.source.component == "QuantityInput") {
            checkQuantity(node);
            return;
        }
        if (node.source.component == "ParameterTile") {
            checkParameterTile(node);
            return;
        }
        if (node.source.component == "ButtonGroup") {
            checkButtonGroup(node);
            return;
        }
        if (node.source.component == "Scale") {
            checkScale(node);
            return;
        }
        if (mdux::medui::chartKindFromWire(node.source.component).has_value()) {
            checkChart(node);
            return;
        }

        if (mdux::medui::tableKindFromWire(node.source.component).has_value()) {
            checkTable(node);
            return;
        }
        if (const auto kind = mdux::medui::dateTimeKindFromWire(node.source.component); kind.has_value()) {
            if (!inputs_.lineMetrics.has_value()) {
                checkDateTime(node, *kind);
            }
            return;
        }
        if (node.source.component == "Message") {
            // Measured as the whole line its baker laid out, not as a run (#496).
            if (const ast::Value* key = fieldValue(node, "text"); key != nullptr && key->kind == ast::ValueKind::TextKey && !inputs_.lineMetrics.has_value()) {
                checkLine(node, *key, key->text, std::format("message '{}'", key->text));
            }
            return;
        }

        for (const ast::Field& field : node.source.fields) {
            const FieldRule* fieldRule = ruleFor(*component, field.name);
            if (fieldRule == nullptr || field.value == nullptr) {
                continue;
            }
            const bool observed = inputs_.lineMetrics.has_value();
            if (fieldRule->domain == FieldDomain::TextKey) {
                keyed(node, field, *field.value);
            } else if (fieldRule->domain == FieldDomain::TextKeyList) {
                for (const std::shared_ptr<ast::Value>& element : field.value->list) {
                    if (element != nullptr) {
                        keyed(node, field, *element);
                    }
                }
            } else if (observed) {
                continue;  // a font question, which logical measurements do not answer
            } else if (carriesFixedText(node.source.component, field.name)) {
                if (mdux::medui::durationKindFromWire(node.source.component).has_value()) {
                    checkDurationFormat(node, *field.value);
                } else {
                    checkClockFormat(node, field, *field.value);
                }
            } else if (namesNumericTemplate(node.source.component, field.name)) {
                checkNumericTemplate(node, field, *field.value);
            } else if (namesFieldLength(node.source.component, field.name)) {
                checkFieldLength(node, *field.value);
            } else if (namesDynamicText(node.source.component, field.name)) {
                checkDynamicText(field, *field.value);
            }
        }
    }

    /// The rectangle a node resolved to, as the schema's geometry takes it.
    [[nodiscard]] static mdux::medui::NodeRect rectOf(const ResolvedNode& node) noexcept {
        return mdux::medui::NodeRect{.x      = static_cast<std::int32_t>(node.bounds.x),
                                     .y      = static_cast<std::int32_t>(node.bounds.y),
                                     .width  = static_cast<std::int32_t>(node.bounds.width),
                                     .height = static_cast<std::int32_t>(node.bounds.height)};
    }

    [[nodiscard]] static ResolvedNode boxedIn(const ResolvedNode& node, const mdux::medui::NodeRect& box) {
        ResolvedNode boxed  = node;
        boxed.bounds.x      = box.x;
        boxed.bounds.y      = box.y;
        boxed.bounds.width  = box.width;
        boxed.bounds.height = box.height;
        return boxed;
    }

    /// Each region's ID is the key of the name written under the picture when it is selected (#549), so every one
    /// is budgeted against that band.
    void checkRegionSelector(const ResolvedNode& node) {
        const auto field = std::ranges::find(node.source.fields, std::string_view{"regions"}, &ast::Field::name);
        if (field == node.source.fields.end() || field->value == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        const ResolvedNode caption = boxedIn(node, mdux::medui::regionCaptionArea(rectOf(node)));
        for (const std::shared_ptr<ast::Value>& region : field->value->list) {
            if (region == nullptr || region->list.size() != 6) {
                continue;  // MEDUI-E033, already reported
            }
            ast::Value key = *region->list[0];
            key.kind       = ast::ValueKind::TextKey;
            keyed(caption, *field, key);
        }
    }

    /// An `IconButton`'s word is drawn beside or below its symbol (#487), so it is budgeted against
    /// that rectangle. A node with no room for either is `MEDUI-E051`.
    void checkIconButton(const ResolvedNode& node) {
        const ast::Value* written   = fieldValue(node, "label_placement");
        const auto        placement = written != nullptr ? mdux::medui::labelPlacementFromWire(written->text) : std::nullopt;
        if (!placement.has_value()) {
            return;  // MEDUI-E012 or MEDUI-E034, already reported
        }
        const mdux::medui::NodeRect area  = mdux::medui::iconButtonIconArea(rectOf(node), *placement);
        const mdux::medui::NodeRect label = mdux::medui::iconButtonLabel(rectOf(node), *placement);
        if (area.width <= 0 || area.height <= 0 || label.width <= 0 || label.height <= 0) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which leaves no room for a symbol and its label", node.id, node.bounds.width, node.bounds.height));
            return;
        }
        for (const ast::Field& field : node.source.fields) {
            if (field.name == "label" && field.value != nullptr) {
                keyed(boxedIn(node, label), field, *field.value);
            }
        }
    }

    /// A `DeviceStatus` writes each state's word beside its symbol (#546), so each is budgeted against that
    /// rectangle. A node with no room for either is `MEDUI-E051`.
    void checkDeviceStatus(const ResolvedNode& node) {
        const mdux::medui::NodeRect area  = mdux::medui::deviceStatusIconArea(rectOf(node));
        const mdux::medui::NodeRect label = mdux::medui::deviceStatusLabel(rectOf(node));
        if (area.width <= 0 || area.height <= 0 || label.width <= 0 || label.height <= 0) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which leaves no room for a symbol and its word", node.id, node.bounds.width, node.bounds.height));
            return;
        }
        for (const ast::Field& field : node.source.fields) {
            if (field.name != "states" || field.value == nullptr) {
                continue;
            }
            for (const std::shared_ptr<ast::Value>& element : field.value->list) {
                if (element != nullptr) {
                    keyed(boxedIn(node, label), field, *element);
                }
            }
        }
    }

    /// Both words of a confirmed action (#540) fit the area over its bar or track, which is what the runtime
    /// draws them in. A node too small for its mode is the indicator check's `MEDUI-E051`.
    void checkConfirm(const ResolvedNode& node) {
        const ast::Value* written = fieldValue(node, "mode");
        const auto        mode    = written != nullptr ? mdux::medui::confirmModeFromWire(written->text) : std::nullopt;
        if (!mode.has_value() || !mdux::medui::confirmFits(*mode, rectOf(node))) {
            return;
        }
        // The word's area already lies inside the face, so the inset roomOf() takes off a face is given back here.
        mdux::medui::NodeRect box   = mdux::medui::confirmLabelArea(*mode, rectOf(node));
        const std::int32_t    inset = mdux::medui::faceInset(mdux::medui::faceLookOfComponent(node.source.component), box);
        box                         = {.x = box.x - inset, .y = box.y - inset, .width = box.width + 2 * inset, .height = box.height + 2 * inset};
        const ResolvedNode boxed    = boxedIn(node, box);
        for (const ast::Field& field : node.source.fields) {
            if ((field.name == "label" || field.name == "confirm_label") && field.value != nullptr) {
                keyed(boxed, field, *field.value);
            }
        }
    }

    /// The words of a `ScreenLock` (#548) fit the areas the runtime draws them in: the state word of its mode, then
    /// the author's label and, for a hold, the release word that replaces it. A node too small is `MEDUI-E051`.
    void checkScreenLock(const ResolvedNode& node) {
        const ast::Value* written = fieldValue(node, "mode");
        const auto        mode    = written != nullptr ? mdux::medui::lockModeFromWire(written->text) : std::nullopt;
        const auto        label   = std::ranges::find(node.source.fields, "label", &ast::Field::name);
        if (!mode.has_value() || label == node.source.fields.end() || label->value == nullptr || !mdux::medui::lockFits(rectOf(node))) {
            return;
        }
        const auto boxed = [&node](mdux::medui::NodeRect box) {
            // The word's area already lies inside the face, so the inset roomOf() takes off a face is given back here.
            const std::int32_t inset = mdux::medui::faceInset(mdux::medui::faceLookOfComponent(node.source.component), box);
            return boxedIn(node, {.x = box.x - inset, .y = box.y - inset, .width = box.width + 2 * inset, .height = box.height + 2 * inset});
        };
        const auto fixed = [&](mdux::medui::NodeRect box, std::string_view key) {
            ast::Value word = *label->value;
            word.kind       = ast::ValueKind::TextKey;
            word.text       = std::string{key};
            keyed(boxed(box), *label, word);
        };
        fixed(mdux::medui::lockStateArea(rectOf(node)), mdux::medui::lockStateKey(*mode));
        keyed(boxed(mdux::medui::lockLabelArea(rectOf(node))), *label, *label->value);
        if (const ast::Value* unlock = fieldValue(node, "unlock"); unlock != nullptr && unlock->text == "HoldToUnlock") {
            fixed(mdux::medui::lockLabelArea(rectOf(node)), mdux::medui::lockReleaseKey);
        }
    }

    /// Each tab's or wizard step's word fits the label rectangle of its cell (#532, #535).
    void checkTabs(const ResolvedNode& node) {
        const bool wizard = node.source.component == "Wizard";
        const auto field  = std::ranges::find(node.source.fields, wizard ? "steps" : "tabs", &ast::Field::name);
        if (field == node.source.fields.end() || field->value == nullptr || field->value->kind != ast::ValueKind::List) {
            return;  // MEDUI-E012 or MEDUI-E033, already reported
        }
        const std::size_t count = field->value->list.size();
        if (count < mdux::medui::leastPages || count > mdux::medui::maxTabs) {
            return;  // reported as out of bounds
        }
        for (std::size_t tab = 0; tab < count; ++tab) {
            // Equal cells, so only the count matters to their width.
            const std::array<std::string_view, mdux::medui::maxTabs> keys{};
            const mdux::medui::PagedSpec spec{.kind = mdux::medui::PagedKind::Tabs, .tabKeys = std::span{keys}.first(count)};
            const mdux::medui::NodeRect  whole = mdux::medui::tabCell(spec, rectOf(node), tab);
            const mdux::medui::NodeRect  cell  = wizard ? mdux::medui::stepLabel(whole) : mdux::medui::tabLabel(whole);
            if (const std::shared_ptr<ast::Value>& element = field->value->list[tab]; element != nullptr) {
                keyed(boxedIn(node, cell), *field, *element);
            }
        }
    }

    /// A `Menu` (#534) holds at least one row, with its paging strip where its items do not all fit
    /// (`MEDUI-E051`), and every item's word fits the label rectangle of a row.
    void checkMenu(const ResolvedNode& node) {
        const auto field = std::ranges::find(node.source.fields, "items", &ast::Field::name);
        if (field == node.source.fields.end() || field->value == nullptr || field->value->kind != ast::ValueKind::List || field->value->list.empty()
            || field->value->list.size() > mdux::medui::maxMenuItems) {
            return;  // MEDUI-E012, MEDUI-E033 or MDUX-X013, already reported
        }
        const std::size_t                   count = field->value->list.size();
        const mdux::medui::NodeRect         bounds = rectOf(node);
        const std::vector<std::string_view> keys(count);
        const mdux::medui::MenuSpec         spec{.itemKeys = keys,
                                                 .targets  = keys,
                                                 .rows     = static_cast<std::uint8_t>(mdux::medui::menuRows(count, bounds.height))};
        if (!mdux::medui::menuFits(spec, bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' cannot hold a row of {} px{}", node.id, mdux::medui::menuRowHeight,
                               spec.rows < count ? " and its paging buttons and track" : ""));
            return;
        }
        const mdux::medui::NodeRect label = mdux::medui::tabLabel(mdux::medui::menuRow(bounds, 0));
        for (const std::shared_ptr<ast::Value>& element : field->value->list) {
            if (element != nullptr) {
                keyed(boxedIn(node, label), *field, *element);
            }
        }
    }

    /// A `Toast` (#536) holds a label rectangle (`MEDUI-E051`), and every notice's word fits it.
    void checkToast(const ResolvedNode& node) {
        const auto field = std::ranges::find(node.source.fields, "messages", &ast::Field::name);
        if (field == node.source.fields.end() || field->value == nullptr || field->value->kind != ast::ValueKind::List) {
            return;  // MEDUI-E012 or MEDUI-E033, already reported
        }
        const mdux::medui::NodeRect label = mdux::medui::noticeLabel(rectOf(node));
        if (label.width <= 0 || label.height <= 0) {
            report(Code::LayoutOverflow, node.source.position, std::format("'{}' leaves no room for a notice's word", node.id));
            return;
        }
        for (const std::shared_ptr<ast::Value>& element : field->value->list) {
            if (element != nullptr) {
                keyed(boxedIn(node, label), *field, *element);
            }
        }
    }

    /// A dialog's title, a `MessageBox`'s text and each answer's word fit where the runtime draws them (#533).
    /// The answers' keys are fixed by the set, so they are budgeted here although no field names them.
    void checkDialog(const ResolvedNode& node, mdux::medui::DialogKind kind) {
        const ast::Field* title   = nullptr;
        const ast::Field* body    = nullptr;
        const ast::Field* buttons = nullptr;
        for (const ast::Field& field : node.source.fields) {
            if (field.name == "title") {
                title = &field;
            } else if (field.name == "text") {
                body = &field;
            } else if (field.name == "buttons") {
                buttons = &field;
            }
        }
        if (title == nullptr || title->value == nullptr || buttons == nullptr || buttons->value == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        const auto set = mdux::medui::dialogButtonsFromWire(buttons->value->text);
        if (!set.has_value()) {
            return;  // MEDUI-E034, already reported
        }
        const mdux::medui::DialogSpec spec{.kind = kind, .buttons = *set};
        const mdux::medui::NodeRect   bounds = rectOf(node);
        if (!mdux::medui::dialogFits(spec, bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which holds no title, content and {} answer(s)",
                               node.id,
                               bounds.width,
                               bounds.height,
                               mdux::medui::dialogAnswers(*set)));
            return;
        }
        keyed(boxedIn(node, mdux::medui::dialogTitle(bounds)), *title, *title->value);
        if (kind == mdux::medui::DialogKind::MessageBox && body != nullptr && body->value != nullptr) {
            keyed(boxedIn(node, mdux::medui::dialogBody(bounds)), *body, *body->value);
        }
        for (std::size_t answer = 0; answer < mdux::medui::dialogAnswers(*set); ++answer) {
            ast::Value word = *buttons->value;
            word.kind       = ast::ValueKind::TextKey;
            word.text       = std::string{mdux::medui::dialogAnswerKey(*set, answer)};
            keyed(boxedIn(node, mdux::medui::dialogButton(spec, bounds, answer)), *buttons, word);
        }
    }

    /// A swept waveform (#543): each channel's name and the frozen word fit their part of the label row, and the
    /// widest rendering of the two scale captions fits its half of the caption box, in every approved locale.
    /// Whether the plot fits is the compiler's, which holds the panel pitch.
    void checkSweep(const ResolvedNode& node) {
        const auto named = [&node](std::string_view name) -> const ast::Field* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() || found->value == nullptr ? nullptr : &*found;
        };
        const ast::Field* labels = named("labels");
        const ast::Field* streams = named("stream_sources");
        if (labels == nullptr || streams == nullptr || streams->value->list.empty() || streams->value->list.size() > mdux::medui::maxSweepChannels
            || labels->value->list.size() != streams->value->list.size()) {
            return;  // reported by semantic analysis
        }
        static constexpr std::array<std::string_view, mdux::medui::maxSweepChannels> unnamed{};
        const mdux::medui::SweepSpec spec{.streamSources = std::span{unnamed}.first(streams->value->list.size()),
                                          .grid          = mdux::medui::WaveformGrid::None};
        const mdux::medui::SweepBand band = mdux::medui::sweepBand(spec, rectOf(node), 0);
        if (band.label.width <= 0 || band.plot.height < mdux::medui::sweepMinPlotHeight) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which holds no band for {} channel(s)",
                               node.id,
                               node.bounds.width,
                               node.bounds.height,
                               streams->value->list.size()));
            return;
        }
        for (const std::shared_ptr<ast::Value>& element : labels->value->list) {
            if (element != nullptr) {
                keyed(boxedIn(node, band.label), *labels, *element);
            }
        }
        ast::Value word = *labels->value;
        word.kind       = ast::ValueKind::TextKey;
        word.list.clear();
        word.text = std::string{mdux::medui::sweepFrozenKey};
        keyed(boxedIn(node, band.frozen), *labels, word);

        const ast::Value* grid = fieldValue(node, "grid");
        if (grid == nullptr || grid->text != "Calibrated" || inputs_.lineMetrics.has_value()) {
            return;
        }
        // The captions are written from the compiled figures, so they are measured from the same.
        const ast::Value* time = fieldValue(node, "grid_time");
        const ast::Value* per  = fieldValue(node, "grid_amplitude");
        const ast::Value* unit = fieldValue(node, "unit");
        if (time == nullptr || per == nullptr || unit == nullptr) {
            return;
        }
        const auto length = ast::durationMs(*time);
        const auto step   = ast::quantityOf(*per);
        const auto rule   = std::ranges::find(inputs_.units, unit->text, &mdux::tools::unitbake::Unit::id);
        if (!length || !step || rule == inputs_.units.end() || *length > mdux::medui::maxGridTimeMs || step->value <= 0
            || step->value > mdux::medui::sweepAmplitudeLimit || step->fractionDigits > mdux::medui::maxSweepFraction) {
            return;  // MDUX-X007, MEDUI-E033 or MEDUI-E035, already reported
        }
        mdux::medui::SweepSpec scaled = spec;
        scaled.gridTimeMs             = static_cast<std::uint32_t>(*length);
        scaled.gridAmplitude          = step->value;
        scaled.fractionDigits         = step->fractionDigits;
        scaled.unit                   = rule->symbol;
        const std::int32_t half = band.caption.width / 2;
        for (const auto& [caption, value, x] : {std::tuple{mdux::medui::sweepTimeCaption(scaled), time, band.caption.x},
                                                std::tuple{mdux::medui::sweepAmplitudeCaption(scaled), per, band.caption.x + half}}) {
            const std::string rendering{caption.view()};
            measureAgainstNode(boxedIn(node, {.x = x, .y = band.caption.y, .width = half, .height = band.caption.height}),
                               *value,
                               rendering,
                               mdux::medui::PatternKind::Numeric,
                               std::format("scale caption '{}'", rendering));
        }
    }

    /// An alarm row's priority word and message fit where the runtime draws them (#537), in every approved
    /// locale. Rows are equal, so the first one stands for all; the priority words' keys are fixed.
    void checkAlarm(const ResolvedNode& node, mdux::medui::AlarmKind kind) {
        const ast::Field* messages = nullptr;
        for (const ast::Field& field : node.source.fields) {
            if (field.name == "messages") {
                messages = &field;
            }
        }
        const ast::Value* rows = fieldValue(node, "max_rows");
        if (messages == nullptr || messages->value == nullptr
            || (kind == mdux::medui::AlarmKind::List && (rows == nullptr || rows->kind != ast::ValueKind::Number))) {
            return;  // MEDUI-E012 or MEDUI-E033, already reported
        }
        const std::int64_t most = kind == mdux::medui::AlarmKind::Banner ? 1 : rows->number;
        if (most <= 0 || most > static_cast<std::int64_t>(mdux::medui::maxAlarmRows)) {
            return;  // reported as out of range
        }
        const mdux::medui::AlarmSpec spec{.kind = kind, .maxRows = static_cast<std::uint8_t>(most)};
        const mdux::medui::NodeRect  bounds = rectOf(node);
        if (!mdux::medui::alarmFits(spec, bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which holds no {} alarm row(s) with their mark, word and message", node.id, bounds.width, bounds.height, most));
            return;
        }
        const mdux::medui::NodeRect row = mdux::medui::alarmRow(spec, bounds, 0);
        for (const mdux::medui::AlarmPriority priority : mdux::medui::alarmPriorities) {
            ast::Value word = *messages->value;
            word.kind       = ast::ValueKind::TextKey;
            word.list.clear();
            word.text = std::string{mdux::medui::alarmWordKey(priority)};
            keyed(boxedIn(node, mdux::medui::alarmWord(row)), *messages, word);
        }
        for (const std::shared_ptr<ast::Value>& element : messages->value->list) {
            if (element != nullptr) {
                keyed(boxedIn(node, mdux::medui::alarmMessage(row)), *messages, *element);
            }
        }
    }

    /**
     * @brief A `PatientBanner` (#547, ADR-082): lays its columns out for the longest value the recipe admits and
     *        the widest word any approved locale writes, so that nothing is ever cut on the device.
     *
     * A column is as wide as its caption or its value grid, whichever is wider; the status word has its own area
     * after the last column. A node too small for all of it is refused whole.
     */
    void checkPatientBanner(const ResolvedNode& node) {
        const auto        found  = std::ranges::find(node.source.fields, "fields", &ast::Field::name);
        const ast::Value* listed = found == node.source.fields.end() ? nullptr : found->value.get();
        if (listed == nullptr || listed->kind != ast::ValueKind::List) {
            return;  // already reported by analyze()
        }
        std::vector<mdux::medui::PatientField> shown;
        for (const mdux::medui::PatientField field : mdux::medui::patientFields) {
            if (std::ranges::any_of(listed->list, [field](const std::shared_ptr<ast::Value>& element) {
                    return element != nullptr && element->text == mdux::medui::toWire(field);
                })) {
                shown.push_back(field);
            }
        }
        const mdux::medui::NodeRect bounds = rectOf(node);
        const std::size_t           before = diagnostics_.size();
        // The widest of a word over the approved locales, held to `area`; nothing when it was refused.
        const auto word = [&](std::string_view key, const mdux::medui::NodeRect& area) -> std::optional<std::int64_t> {
            ast::Value value = *listed;
            value.kind       = ast::ValueKind::TextKey;
            value.list.clear();
            value.text             = std::string{key};
            const std::size_t seen = measurements_.size();
            keyed(boxedIn(node, area), *found, value);
            if (diagnostics_.size() != before || measurements_.size() == seen) {
                return std::nullopt;
            }
            return measurements_.back().extent.width;
        };
        const mdux::medui::NodeRect upper{.x = bounds.x, .y = bounds.y, .width = bounds.width, .height = bounds.height / 2};
        std::vector<std::int64_t>   captions;
        for (const mdux::medui::PatientField field : shown) {
            const auto width = word(mdux::medui::patientCaptionKey(field), upper);
            if (!width.has_value()) {
                return;
            }
            captions.push_back(*width);
        }
        const auto unconfirmed = word(mdux::medui::patientUnconfirmedKey, bounds);
        const auto unavailable = unconfirmed.has_value() ? word(mdux::medui::patientUnavailableKey, bounds) : std::nullopt;
        if (!unavailable.has_value() || inputs_.lineMetrics.has_value()) {
            return;  // a refused word, or logical measurements, which hold no font question
        }
        const PatientRule* rule = inputs_.patient;
        if (rule == nullptr) {
            report(Code::CharsetEscape,
                   node.source.position,
                   std::format("'{}' shows a patient's name and identifier, and the recipe has no [patientBanner] sizing them", node.id));
            return;
        }

        ResolvedPatient resolved{.nodeId = node.id, .columns = {}};
        std::int64_t    cursor = 0;
        for (std::size_t index = 0; index < shown.size(); ++index) {
            const mdux::medui::PatientField field = shown[index];
            ResolvedPatientColumn           column{.field = field, .cells = static_cast<std::uint8_t>(mdux::medui::patientDateCells)};
            if (field != mdux::medui::PatientField::DateOfBirth) {
                const bool isName = field == mdux::medui::PatientField::Name;
                column.cells      = isName ? rule->nameCells : rule->identifierCells;
                column.charset    = isName ? rule->nameCharset : rule->identifierCharset;
                ast::Value named  = *listed;
                named.kind        = ast::ValueKind::Identifier;
                named.list.clear();
                named.text = column.charset;
                checkDynamicText(*found, named);
                if (diagnostics_.size() != before) {
                    return;
                }
            }
            const auto grid = mdux::medui::measureField(*inputs_.font, column.cells);
            if (!grid.has_value()) {
                report(Code::CharsetEscape,
                       listed->position,
                       std::format("'{}' cannot be drawn on a {}-cell grid in font package '{}': {}",
                                   node.id,
                                   column.cells,
                                   inputs_.font->id,
                                   mdux::medui::describe(grid.error())));
                return;
            }
            if (grid->height > bounds.height - bounds.height / 2) {
                report(Code::TextBudgetExceeded,
                       listed->position,
                       std::format("'{}' is {}px tall, and a value under its caption needs {}px", node.id, bounds.height, 2 * grid->height));
                return;
            }
            // What the device can write in this column: the date's own characters, or the whole of its charset.
            std::vector<char32_t> typed;
            if (field == mdux::medui::PatientField::DateOfBirth) {
                typed = {U'-', U'0', U'1', U'2', U'3', U'4', U'5', U'6', U'7', U'8', U'9'};
                if (std::ranges::any_of(typed, [this](char32_t point) { return !inputs_.font->permits(point); })) {
                    report(Code::CharsetEscape,
                           listed->position,
                           std::format("'{}' writes a date of birth, and font package '{}' lacks a digit or '-'", node.id, inputs_.font->id));
                    return;
                }
            } else {
                const auto produced = std::ranges::find(inputs_.dynamicText, std::string_view{column.charset}, &DynamicTextRule::name);
                for (const mdux::font::CharsetRange& range : produced->produces) {
                    for (std::uint32_t point = range.first; point <= static_cast<std::uint32_t>(range.last); ++point) {
                        typed.push_back(static_cast<char32_t>(point));
                    }
                }
            }
            drew(node, *listed, std::format("patient {}", mdux::medui::toWire(field)), {}, std::move(typed));
            const std::int64_t width = std::max(captions[index], grid->width);
            if (cursor + width > bounds.width) {
                break;  // refused below, with the whole need
            }
            column.x         = static_cast<std::int32_t>(cursor);
            column.width     = static_cast<std::int32_t>(width);
            column.gridWidth = static_cast<std::int32_t>(grid->width);
            cursor += width + mdux::medui::patientColumnGap;
            resolved.columns.push_back(std::move(column));
        }
        const std::int64_t status = std::max(*unconfirmed, *unavailable);
        if (resolved.columns.size() != shown.size() || cursor + status > bounds.width || bounds.height < 2 * mdux::medui::patientLeastRow) {
            report(Code::TextBudgetExceeded,
                   listed->position,
                   std::format("'{}' is {}px wide, which does not hold its fields at their longest values and its status word; widen it, or "
                               "shorten the sizes of [patientBanner] if the product can",
                               node.id,
                               bounds.width));
            return;
        }
        resolved.statusX     = static_cast<std::int32_t>(cursor);
        resolved.statusWidth = static_cast<std::int32_t>(status);
        patients_.push_back(std::move(resolved));
    }

    /// A tile's label and alarm words fit its header, and its template fits the value and limit areas (#538), in
    /// every approved locale. The label, the words and the limits are in the Body font; the value in the node's role.
    void checkParameterTile(const ResolvedNode& node) {
        const mdux::medui::NodeRect bounds = rectOf(node);
        if (!mdux::medui::parameterTileFits(bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which holds no parameter tile: a label row, a value and its limits need {}px of height and a "
                               "{}px value column",
                               node.id,
                               bounds.width,
                               bounds.height,
                               mdux::medui::tileLeastHeight,
                               mdux::medui::tileValueLeast));
            return;
        }
        const mdux::medui::TileLayout layout = mdux::medui::parameterTileLayout(bounds);
        const auto                    named  = [&node](std::string_view name) -> const ast::Field* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() || found->value == nullptr ? nullptr : &*found;
        };
        const ast::Field* label = named("label");
        const ast::Field* shape = named("template");
        const ast::Field* unit  = named("unit");
        if (label == nullptr || shape == nullptr || unit == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        ResolvedNode body = node;
        std::erase_if(body.source.fields, [](const ast::Field& field) { return field.name == "typography"; });
        keyed(boxedIn(body, layout.label), *label, *label->value);
        for (const mdux::medui::AlarmPriority priority : mdux::medui::alarmPriorities) {
            ast::Value word = *label->value;
            word.kind       = ast::ValueKind::TextKey;
            word.list.clear();
            word.text = std::string{mdux::medui::alarmWordKey(priority)};
            keyed(boxedIn(body, layout.word), *label, word);
        }
        if (inputs_.lineMetrics.has_value()) {
            return;  // a font question, which logical measurements do not answer
        }
        // The unit is declared on the tile and is the one its template writes: a value never shows another.
        const auto rule = std::ranges::find(inputs_.numericTemplates, shape->value->text, &NumericTemplateRule::name);
        if (rule != inputs_.numericTemplates.end() && unit->value->kind == ast::ValueKind::UnitRef && rule->unit != unit->value->text) {
            report(Code::CharsetEscape,
                   unit->value->position,
                   std::format("'{}' declares unit '{}', and its template '{}' writes {}",
                               node.id,
                               unit->value->text,
                               shape->value->text,
                               rule->unit.empty() ? std::string{"no unit"} : std::format("'{}'", rule->unit)));
            return;
        }
        checkNumericTemplate(boxedIn(node, layout.value), *shape, *shape->value);
        checkNumericTemplate(boxedIn(body, layout.high), *shape, *shape->value);
        checkNumericTemplate(boxedIn(body, layout.low), *shape, *shape->value);
    }

    /// A `QuantityInput` (#541): its unit is the one its template writes, the template is a quantity's shape that
    /// holds `hard_max` and the limits' fraction, every fixed word fits where it is drawn, and so does the longest
    /// value, both formatted and as typed on the fixed-pitch grid.
    void checkQuantity(const ResolvedNode& node) {
        const mdux::medui::NodeRect bounds = rectOf(node);
        if (!mdux::medui::quantityFits(bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which holds no quantity input: its word, value and answers need {}px of height and answers {}px wide",
                               node.id,
                               bounds.width,
                               bounds.height,
                               mdux::medui::quantityLeastHeight,
                               mdux::medui::quantityLeastButton));
            return;
        }
        const auto named = [&node](std::string_view name) -> const ast::Field* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() || found->value == nullptr ? nullptr : &*found;
        };
        const ast::Field* shape = named("template");
        const ast::Field* unit  = named("unit");
        const ast::Field* least = named("hard_min");
        const ast::Field* most  = named("hard_max");
        if (shape == nullptr || unit == nullptr || least == nullptr || most == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        const auto word = [&](mdux::medui::QuantityWord which, const mdux::medui::NodeRect& area) {
            ast::Value key = *shape->value;
            key.kind       = ast::ValueKind::TextKey;
            key.list.clear();
            key.text = std::string{mdux::medui::quantityWordKey(which)};
            keyed(boxedIn(node, area), *shape, key);
        };
        using mdux::medui::QuantityWord;
        for (const QuantityWord which : {QuantityWord::ReadBack, QuantityWord::BelowSoft, QuantityWord::AboveSoft, QuantityWord::OutOfRange, QuantityWord::Invalid}) {
            word(which, mdux::medui::quantityHeader(bounds));
        }
        word(QuantityWord::Cancel, mdux::medui::quantityAnswerLabel(mdux::medui::quantityCancelFace(bounds)));
        word(QuantityWord::Confirm, mdux::medui::quantityAnswerLabel(mdux::medui::quantityConfirmFace(bounds)));
        if (inputs_.lineMetrics.has_value()) {
            return;  // a font question, which logical measurements do not answer
        }
        const auto rule = std::ranges::find(inputs_.numericTemplates, shape->value->text, &NumericTemplateRule::name);
        if (rule == inputs_.numericTemplates.end()) {
            return;  // MEDUI-E035, reported by analyze()
        }
        const auto mismatch = [&](std::string why) {
            report(Code::QuantityTemplateMismatch,
                   shape->value->position,
                   std::format("'{}' with template '{}' ('{}'): {}", node.id, shape->value->text, rule->rendering, why));
        };
        if (unit->value->kind != ast::ValueKind::UnitRef || rule->unit != unit->value->text) {
            mismatch(std::format("it declares unit '{}', and the template writes {}",
                                 unit->value->text,
                                 rule->unit.empty() ? std::string{"no unit"} : std::format("'{}'", rule->unit)));
            return;
        }
        const auto held = std::ranges::find(inputs_.units, rule->unit, &mdux::tools::unitbake::Unit::id);
        if (held == inputs_.units.end()) {
            report(Code::CharsetEscape, unit->value->position, std::format("'{}' names the unit '{}', which the unit table does not hold", node.id, rule->unit));
            return;
        }
        const auto written = mdux::medui::quantityShape(rule->rendering, held->symbol);
        const auto lower   = ast::quantityOf(*least->value);
        const auto upper   = ast::quantityOf(*most->value);
        if (!written.has_value()) {
            mismatch("a quantity's template is '#' slots, an optional point and slots, a space and the unit's symbol");
            return;
        }
        if (!lower.has_value() || !upper.has_value()) {
            return;  // said of the fields themselves
        }
        if (written->fraction != lower->fractionDigits) {
            mismatch(std::format("it writes {} fraction digits and the limits {}", written->fraction, lower->fractionDigits));
            return;
        }
        std::int64_t capacity = 1;
        for (std::size_t digit = 0; digit < written->whole + written->fraction; ++digit) {
            capacity *= 10;
        }
        if (upper->value >= capacity) {
            mismatch("it has too few slots for 'hard_max'");
            return;
        }
        checkNumericTemplate(boxedIn(node, mdux::medui::quantityValue(bounds)), *shape, *shape->value);
        if (font_ == nullptr) {
            return;
        }
        // What is typed stands on a grid of the font's widest cells (ADR-010 decision 4, as amended by #260), with
        // the unit after it; its characters are the digits, the locale's separator and the unit.
        const mdux::medui::NodeRect value = mdux::medui::quantityValue(bounds);
        for (const auto& [format, locale] : numberFormats(*shape->value)) {
            const mdux::medui::PatternPositions positions = mdux::medui::patternPositions(rule->rendering, mdux::medui::PatternKind::Numeric, format);
            std::size_t                         suffix    = positions.count;
            while (suffix > 0 && !positions.slot[suffix - 1]) {
                --suffix;
            }
            const std::size_t cells = written->whole + written->fraction + 3 + (positions.count - suffix);
            for (const char32_t point : composedBy(rule->rendering, mdux::medui::PatternKind::Numeric, format)) {
                if (!font_->permits(point)) {
                    report(Code::CharsetEscape,
                           shape->value->position,
                           std::format("'{}' types U+{:04X} in {}, which font package '{}' does not admit", node.id, static_cast<std::uint32_t>(point), locale, font_->id));
                    return;
                }
            }
            const auto measured = mdux::medui::measureField(*font_, cells);
            if (!measured.has_value() || measured->width > value.width || measured->height > value.height) {
                report(Code::TextBudgetExceeded,
                       shape->value->position,
                       std::format("'{}' holds {} typed cells in {}, which do not fit {}x{}px", node.id, cells, locale, value.width, value.height));
                return;
            }
        }
    }

    /// A `ButtonGroup`'s words are drawn inside its keys (#487): every key holds a control's least
    /// extent (`MEDUI-E051`), and every word fits the smallest face.
    void checkButtonGroup(const ResolvedNode& node) {
        const ast::Field* labels = nullptr;
        for (const ast::Field& field : node.source.fields) {
            if (field.name == "labels") {
                labels = &field;
            }
        }
        const ast::Value* columns = fieldValue(node, "columns");
        if (labels == nullptr || labels->value == nullptr || columns == nullptr || columns->kind != ast::ValueKind::Number || columns->number <= 0) {
            return;  // MEDUI-E012 or MEDUI-E033, already reported
        }
        const std::size_t count = labels->value->list.size();
        if (!mdux::medui::buttonGroupShaped(count, static_cast<std::size_t>(columns->number))) {
            return;  // MDUX-X005 or MDUX-X007, already reported
        }
        const std::vector<std::string_view> keys(count);
        const mdux::medui::ButtonGroupSpec  spec{.columns = static_cast<std::uint8_t>(columns->number), .keys = keys};
        mdux::medui::NodeRect               smallest = mdux::medui::buttonGroupFace(mdux::medui::buttonGroupCell(spec, rectOf(node), 0), rectOf(node));
        for (std::size_t key = 0; key < count; ++key) {
            const mdux::medui::NodeRect cell = mdux::medui::buttonGroupCell(spec, rectOf(node), key);
            if (cell.width < mdux::medui::choiceCellHeight || cell.height < mdux::medui::choiceCellHeight) {
                report(Code::LayoutOverflow,
                       node.source.position,
                       std::format("'{}' gives a key {}x{}px, and a key needs at least {}x{}px",
                                   node.id,
                                   cell.width,
                                   cell.height,
                                   mdux::medui::choiceCellHeight,
                                   mdux::medui::choiceCellHeight));
                return;
            }
            const mdux::medui::NodeRect face = mdux::medui::buttonGroupFace(cell, rectOf(node));
            smallest.width                   = std::min(smallest.width, face.width);
            smallest.height                  = std::min(smallest.height, face.height);
        }
        for (const std::shared_ptr<ast::Value>& element : labels->value->list) {
            if (element != nullptr) {
                keyed(boxedIn(node, smallest), *labels, *element);
            }
        }
    }

    /// A choice control's words are drawn inside its option cells, not across the node (#449), so
    /// each key is budgeted against the label rectangle the runtime draws it in. A cell too small to
    /// hold its mark is `MEDUI-E051`.
    void checkChoice(const ResolvedNode& node, mdux::medui::ChoiceKind kind) {
        const ast::Field* list = nullptr;
        for (const ast::Field& field : node.source.fields) {
            if (field.name == "label" || field.name == "states" || field.name == "options" || field.name == "items") {
                list = &field;
            }
        }
        if (list == nullptr || list->value == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        std::vector<const ast::Value*> values;
        if (list->value->kind == ast::ValueKind::List) {
            for (const std::shared_ptr<ast::Value>& element : list->value->list) {
                if (element != nullptr) {
                    values.push_back(element.get());
                }
            }
        } else {
            values.push_back(list->value.get());
        }
        if (values.empty() || values.size() > mdux::medui::maxChoiceOptions) {
            return;  // MEDUI-E033 or MDUX-X005, already reported
        }

        const std::vector<std::string_view> keys(values.size());
        const ast::Value*                   written = fieldValue(node, "orientation");
        const mdux::medui::ChoiceSpec       spec{.kind        = kind,
                                                 .orientation = kind != mdux::medui::ChoiceKind::RadioGroup
                                                                    ? mdux::medui::Orientation::Unspecified
                                                                    : (written != nullptr && written->text == "Horizontal" ? mdux::medui::Orientation::Horizontal
                                                                                                                           : mdux::medui::Orientation::Vertical),
                                                 .keys        = keys};
        const mdux::medui::NodeRect         bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                                   .y      = static_cast<std::int32_t>(node.bounds.y),
                                                   .width  = static_cast<std::int32_t>(node.bounds.width),
                                                   .height = static_cast<std::int32_t>(node.bounds.height)};
        for (std::size_t option = 0; option < mdux::medui::optionCount(spec); ++option) {
            const mdux::medui::NodeRect cell = mdux::medui::choiceCell(spec, bounds, option);
            if (cell.width < mdux::medui::choiceCellWidth(kind) || cell.height < mdux::medui::choiceCellHeight) {
                report(Code::LayoutOverflow,
                       node.source.position,
                       std::format("'{}' gives an option {}x{}px, and a {} needs at least {}x{}px for each",
                                   node.id,
                                   cell.width,
                                   cell.height,
                                   node.source.component,
                                   mdux::medui::choiceCellWidth(kind),
                                   mdux::medui::choiceCellHeight));
                return;
            }
        }
        for (std::size_t index = 0; index < values.size(); ++index) {
            const std::size_t           option = mdux::medui::optionCount(spec) > 1 ? index : 0;
            const mdux::medui::NodeRect label  = mdux::medui::choiceLabel(kind, mdux::medui::choiceCell(spec, bounds, option));
            ResolvedNode                boxed  = node;
            boxed.bounds.x                     = label.x;
            boxed.bounds.y                     = label.y;
            boxed.bounds.width                 = label.width;
            boxed.bounds.height                = label.height;
            keyed(boxed, *list, *values[index]);
        }
    }

    /// A selection control (#486): the node holds its rows and buttons (`MEDUI-E051`), and every option
    /// fits the row it is written in, which is as wide as a closed `Dropdown`'s face.
    void checkSelection(const ResolvedNode& node, mdux::medui::SelectionKind kind) {
        const ast::Value* options = fieldValue(node, "options");
        const ast::Value* rows    = fieldValue(node, "visible_rows");
        if (options == nullptr || options->kind != ast::ValueKind::List || rows == nullptr || rows->kind != ast::ValueKind::Number || rows->number <= 0) {
            return;  // MEDUI-E012 or MEDUI-E033, already reported
        }
        const auto visible = static_cast<std::size_t>(rows->number);
        if (options->list.empty() || options->list.size() > mdux::medui::maxSelectionOptions || !mdux::medui::selectionRowsConsistent(kind, visible)) {
            return;  // MDUX-X005 or MDUX-X007, already reported
        }
        const std::vector<std::string_view> keys(options->list.size());
        const mdux::medui::NodeRect         bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                                   .y      = static_cast<std::int32_t>(node.bounds.y),
                                                   .width  = static_cast<std::int32_t>(node.bounds.width),
                                                   .height = static_cast<std::int32_t>(node.bounds.height)};
        const mdux::medui::SelectionSpec    spec{.kind = kind, .visibleRows = static_cast<std::uint8_t>(visible), .keys = keys};
        if (!mdux::medui::selectionFits(spec, bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which cannot hold a {} of {} visible rows at {}px each with its buttons",
                               node.id,
                               bounds.width,
                               bounds.height,
                               node.source.component,
                               visible,
                               mdux::medui::selectionRowHeight));
            return;
        }
        const mdux::medui::NodeRect row   = kind == mdux::medui::SelectionKind::Dropdown ? bounds : mdux::medui::selectionRow(spec, bounds, 0);
        const mdux::medui::NodeRect box   = mdux::medui::selectionLabel(row, false);
        ResolvedNode                boxed = node;
        boxed.bounds.x                    = box.x;
        boxed.bounds.y                    = box.y;
        boxed.bounds.width                = box.width;
        boxed.bounds.height               = box.height;
        for (std::size_t index = 1; index < spec.visibleRows && kind != mdux::medui::SelectionKind::Dropdown; ++index) {
            // Rows divide the node by integers, so the shortest is the one every word must fit.
            const mdux::medui::NodeRect label = mdux::medui::selectionLabel(mdux::medui::selectionRow(spec, bounds, index), false);
            boxed.bounds.height               = std::min<std::int64_t>(boxed.bounds.height, label.height);
        }
        const ast::Field* list = nullptr;
        for (const ast::Field& field : node.source.fields) {
            if (field.name == "options") {
                list = &field;
            }
        }
        for (const std::shared_ptr<ast::Value>& element : options->list) {
            if (element != nullptr && list != nullptr) {
                keyed(boxed, *list, *element);
            }
        }
    }

    /// A numbered `Scale` (#490): every number drawable by the font within the box reserved for it
    /// (`MEDUI-E053`, `MEDUI-E050`), and no two of them, or one and the node's edge, colliding. Its
    /// geometry without numbers is the compiler's indicator check.
    void checkScale(const ResolvedNode& node) {
        const ast::Value* labels = fieldValue(node, "labels");
        const ast::Value* low    = fieldValue(node, "min");
        const ast::Value* high   = fieldValue(node, "max");
        const ast::Value* major  = fieldValue(node, "major_step");
        const ast::Value* minor  = fieldValue(node, "minor_step");
        const ast::Value* shape  = fieldValue(node, "shape");
        if (labels == nullptr || labels->text != "Major" || low == nullptr || high == nullptr || major == nullptr || minor == nullptr || shape == nullptr) {
            return;
        }
        const auto minimum   = ast::quantityOf(*low);
        const auto maximum   = ast::quantityOf(*high);
        const auto majorStep = ast::quantityOf(*major);
        const auto minorStep = ast::quantityOf(*minor);
        if (!minimum || !maximum || !majorStep || !minorStep) {
            return;
        }
        const ast::Value*      written = fieldValue(node, "orientation");
        const ast::Value*      start   = fieldValue(node, "start_angle");
        const ast::Value*      sweep   = fieldValue(node, "sweep_angle");
        const bool             radial  = shape->text == "Radial";
        mdux::medui::ScaleSpec spec{
            .shape          = radial ? mdux::medui::ScaleShape::Radial : mdux::medui::ScaleShape::Linear,
            .labels         = mdux::medui::ScaleLabels::Major,
            .orientation    = radial ? mdux::medui::Orientation::Unspecified
                                     : (written != nullptr && written->text == "Vertical" ? mdux::medui::Orientation::Vertical
                                                                                          : mdux::medui::Orientation::Horizontal),
            .minimum        = minimum->value,
            .maximum        = maximum->value,
            .majorStep      = majorStep->value,
            .minorStep      = minorStep->value,
            .fractionDigits = minimum->fractionDigits,
            .startAngle     = radial && start != nullptr ? static_cast<std::int32_t>(start->number) : 0,
            .sweepAngle     = radial && sweep != nullptr ? static_cast<std::int32_t>(sweep->number) : 0};
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        if (!mdux::medui::scaleFits(spec, bounds)) {
            return;  // MEDUI-E051, reported by the compiler's indicator check
        }
        std::vector<std::pair<std::int64_t, mdux::medui::NodeRect>> placed;
        for (std::size_t index = 0; index < mdux::medui::scaleTickCount(spec); ++index) {
            const mdux::medui::ScaleTickPlace place = mdux::medui::scaleTickPlace(spec, bounds, index);
            if (!place.major) {
                continue;
            }
            const mdux::medui::ScaleNumber number  = mdux::medui::scaleNumber(place.value, spec.fractionDigits);
            std::string                    shown{number.view()};
            ResolvedNode                   boxed = node;
            boxed.bounds.width                   = mdux::medui::scaleLabelWidth;
            boxed.bounds.height                  = mdux::medui::scaleLabelHeight;
            const std::size_t before             = diagnostics_.size();
            measureAgainstNode(boxed, *high, shown, mdux::medui::PatternKind::Numeric, std::format("scale number '{}'", shown));
            const auto extent = scaleLabelExtent(*font_, number.view());
            if (before != diagnostics_.size() || !extent.has_value() || !fitsLabelBox(*high, number.view(), *extent)) {
                return;
            }
            const mdux::medui::NodeRect box{.x      = place.labelCentreX - *extent / 2,
                                            .y      = place.labelCentreY - mdux::medui::scaleLabelHeight / 2,
                                            .width  = *extent,
                                            .height = mdux::medui::scaleLabelHeight};
            const bool inside = box.x >= bounds.x && box.y >= bounds.y && box.x + box.width <= bounds.x + bounds.width
                                && box.y + box.height <= bounds.y + bounds.height;
            const bool crowded = std::ranges::any_of(placed, [&box](const auto& other) {
                return mdux::medui::sharesPixel(box, other.second);
            });
            if (!inside || crowded) {
                report(Code::TextBudgetExceeded,
                       major->position,
                       std::format("the numbers of '{}' {} at {}; use a larger node or a larger major_step",
                                   node.id,
                                   inside ? "collide" : "leave the node",
                                   place.value));
                return;
            }
            placed.emplace_back(place.value, box);
        }
    }

    /// A tick number's box is as wide as its canonical writing, so no locale may write it wider (#496).
    [[nodiscard]] bool fitsLabelBox(const ast::Value& value, std::string_view pattern, std::int32_t extent) {
        for (const auto& [format, locale] : numberFormats(value)) {
            const auto measured = mdux::medui::measurePattern(*font_, pattern, mdux::medui::PatternKind::Numeric, format);
            if (!measured.has_value() || measured->width > extent) {
                report(Code::TextBudgetExceeded,
                       value.position,
                       std::format("the number '{}' is wider in locale '{}' than the {}px box it is placed in", pattern, locale, extent));
                return false;
            }
        }
        return true;
    }

    /// A table or list (#492): every header, cell word and template against the narrowest cell it can
    /// be written in, since any row and any column of its kind may show it. The node's size is the
    /// compiler's `MEDUI-E051`.
    void checkTable(const ResolvedNode& node) {
        const auto geometry = tableGeometry(node);
        if (!geometry.has_value()) {
            return;
        }
        const mdux::medui::TableSpec spec   = geometry->spec();
        const mdux::medui::NodeRect  bounds = rectOf(node);
        if (!mdux::medui::tableFits(spec, bounds)) {
            return;
        }
        const auto fieldNamed = [&node](std::string_view name) -> const ast::Field* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() || found->value == nullptr ? nullptr : &*found;
        };
        // Rows and columns divide the node by integers, so the smallest cell is the one to fit.
        const auto smallest = [&](std::size_t column) {
            mdux::medui::NodeRect box = mdux::medui::tableLabel(mdux::medui::tableCell(spec, bounds, 0, column));
            for (std::size_t row = 1; row < spec.rowsPerPage; ++row) {
                box.height = std::min(box.height, mdux::medui::tableLabel(mdux::medui::tableCell(spec, bounds, row, column)).height);
            }
            return box;
        };
        if (const ast::Field* columns = fieldNamed("columns"); columns != nullptr) {
            for (std::size_t column = 0; column < columns->value->list.size() && column < mdux::medui::tableColumns(spec); ++column) {
                keyed(boxedIn(node, mdux::medui::tableLabel(mdux::medui::tableHeaderCell(spec, bounds, column))), *columns, *columns->value->list[column]);
            }
        }
        for (const auto& [name, kind] : {std::pair{std::string_view{"texts"}, mdux::medui::CellKind::Text},
                                         std::pair{std::string_view{"states"}, mdux::medui::CellKind::State}}) {
            const ast::Field*                    words = fieldNamed(name);
            std::optional<mdux::medui::NodeRect> box;
            for (std::size_t column = 0; column < mdux::medui::tableColumns(spec); ++column) {
                if (spec.columnKinds[column] == kind && (!box.has_value() || smallest(column).width < box->width)) {
                    box = smallest(column);
                }
            }
            if (words == nullptr || !box.has_value()) {
                continue;
            }
            for (const std::shared_ptr<ast::Value>& element : words->value->list) {
                if (element != nullptr) {
                    keyed(boxedIn(node, *box), *words, *element);
                }
            }
        }
        const ast::Field* templates = fieldNamed("templates");
        if (templates == nullptr || inputs_.lineMetrics.has_value()) {
            return;  // a font question, which logical measurements do not answer
        }
        for (std::size_t column = 0; column < mdux::medui::tableColumns(spec); ++column) {
            const std::size_t index = mdux::medui::tableNumericIndex(spec, column);
            if (spec.columnKinds[column] == mdux::medui::CellKind::Numeric && index < templates->value->list.size()) {
                checkNumericTemplate(boxedIn(node, smallest(column)), *templates, *templates->value->list[index]);
            }
        }
    }

    /// A `TrendChart` (#544): every approved locale writes its times and its dates within the widest box the
    /// schema allows, and every event label fits its row. Fills `widths` with what those locales need.
    [[nodiscard]] bool checkTrendWords(const ResolvedNode& node, TrendWidths& widths) {
        const mdux::medui::ClockFormat format = trendTimeFormat(node);
        const ast::Value*              anchor = fieldValue(node, "time_format");
        if (anchor == nullptr || format == mdux::medui::ClockFormat::Unspecified || inputs_.lineMetrics.has_value()) {
            return false;
        }
        const std::size_t before = diagnostics_.size();
        const auto        boxed  = [&node](std::int32_t width) {
            ResolvedNode box  = node;
            box.bounds.width  = width;
            box.bounds.height = mdux::medui::chartLabelHeight;
            return box;
        };
        if (mdux::medui::localeResolved(format)) {
            checkLine(boxed(mdux::medui::trendLabelLimit), *anchor, mdux::medui::clockMessageId(format), "a time label");
        } else {
            measureAgainstNode(boxed(mdux::medui::trendLabelLimit), *anchor, mdux::medui::rendering(format), mdux::medui::PatternKind::Clock, "a time label");
        }
        checkLine(boxed(mdux::medui::trendDateLimit), *anchor, mdux::medui::clockMessageId(mdux::medui::ClockFormat::DateAbbreviated), "a date");
        if (diagnostics_.size() != before) {
            return false;
        }
        for (const LocaleText& locale : inputs_.locales) {
            if (!widenTrend(widths, *font_, format, *locale.package)) {
                report(Code::TextBudgetExceeded,
                       anchor->position,
                       std::format("'{}' cannot write its times in locale '{}'", node.id, locale.package->locale));
                return false;
            }
        }
        const auto markers = std::ranges::find(node.source.fields, std::string_view{"markers"}, &ast::Field::name);
        if (markers == node.source.fields.end() || markers->value == nullptr) {
            return true;
        }
        const std::int32_t room = static_cast<std::int32_t>(node.bounds.width) - mdux::medui::trendEventText - widths.label - mdux::medui::trendLabelGap;
        if (room < mdux::medui::trendLabelMinimum) {
            report(Code::TextBudgetExceeded, markers->value->position, std::format("'{}' is too narrow for an event's label beside its time", node.id));
            return false;
        }
        for (const std::shared_ptr<ast::Value>& key : markers->value->list) {
            if (key != nullptr) {
                ResolvedNode box  = node;
                box.bounds.width  = room;
                box.bounds.height = mdux::medui::trendEventRow;
                keyed(box, *markers, *key);
            }
        }
        return diagnostics_.size() == before;
    }

    /// A chart (#491): every axis number fits its box in the font and stays inside the node, and every
    /// category word fits the face under its bars. The node's size is the compiler's `MEDUI-E051`.
    void checkChart(const ResolvedNode& node) {
        TrendWidths widths;
        if (mdux::medui::chartKindFromWire(node.source.component) == mdux::medui::ChartKind::TrendChart && !checkTrendWords(node, widths)) {
            return;
        }
        const auto spec = chartGeometry(node, widths);
        if (!spec.has_value() || !mdux::medui::chartFits(*spec)) {
            // A `TrendChart`'s plot depends on its measured labels, which only this stage has.
            if (spec.has_value() && spec->kind == mdux::medui::ChartKind::TrendChart) {
                report(Code::TextBudgetExceeded,
                       node.source.position,
                       std::format("'{}' is {}x{}px, which leaves no plot or no room for two time labels of {}px; use a larger node",
                                   node.id,
                                   node.bounds.width,
                                   node.bounds.height,
                                   widths.label));
            }
            return;
        }
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        std::vector<mdux::medui::NodeRect> placed;
        const auto numbers = [&](bool xAxis, std::int64_t count, std::uint8_t digits, const ast::Value& bound) {
            for (std::int64_t index = 0; index <= count; ++index) {
                const mdux::medui::ChartTickPlace place  = xAxis ? mdux::medui::chartXTickPlace(*spec, index) : mdux::medui::chartYTickPlace(*spec, index);
                const mdux::medui::ScaleNumber    number = mdux::medui::scaleNumber(place.value, digits);
                const std::string                 shown{number.view()};
                ResolvedNode                      boxed = node;
                boxed.bounds.width                      = mdux::medui::chartLabelWidth;
                boxed.bounds.height                     = mdux::medui::chartLabelHeight;
                const std::size_t before                = diagnostics_.size();
                measureAgainstNode(boxed, bound, shown, mdux::medui::PatternKind::Numeric, std::format("axis number '{}'", shown));
                const auto extent = scaleLabelExtent(*font_, number.view());
                if (before != diagnostics_.size() || !extent.has_value() || !fitsLabelBox(bound, number.view(), *extent)) {
                    return;
                }
                const mdux::medui::NodeRect box{.x      = place.labelCentreX - *extent / 2,
                                                .y      = place.labelCentreY - mdux::medui::chartLabelHeight / 2,
                                                .width  = *extent,
                                                .height = mdux::medui::chartLabelHeight};
                const bool inside  = box.x >= bounds.x && box.y >= bounds.y && box.x + box.width <= bounds.x + bounds.width
                                     && box.y + box.height <= bounds.y + bounds.height;
                const bool crowded = std::ranges::any_of(placed, [&box](const mdux::medui::NodeRect& other) {
                    return mdux::medui::sharesPixel(box, other);
                });
                if (!inside || crowded) {
                    report(Code::TextBudgetExceeded,
                           bound.position,
                           std::format("the axis numbers of '{}' {} at {}; use a larger node", node.id, inside ? "collide" : "leave the node", shown));
                    return;
                }
                placed.push_back(box);
            }
        };
        if (const ast::Value* high = fieldValue(node, "y_max"); high != nullptr) {
            numbers(false, mdux::medui::chartYDivisions(*spec), spec->yFractionDigits, *high);
        }
        if (spec->kind == mdux::medui::ChartKind::TrendChart) {
            return;
        }
        if (spec->kind != mdux::medui::ChartKind::BarChart) {
            if (const ast::Value* high = fieldValue(node, "x_max"); high != nullptr) {
                numbers(true, mdux::medui::chartXDivisions(*spec), spec->xFractionDigits, *high);
            }
            return;
        }
        const auto categories = std::ranges::find(node.source.fields, std::string_view{"categories"}, &ast::Field::name);
        if (categories == node.source.fields.end() || categories->value == nullptr) {
            return;
        }
        for (std::size_t index = 0; index < categories->value->list.size() && index < spec->categoryKeys.size(); ++index) {
            const mdux::medui::NodeRect face  = mdux::medui::chartCategoryFace(*spec, index);
            ResolvedNode                boxed = node;
            boxed.bounds.x                    = face.x;
            boxed.bounds.y                    = face.y;
            boxed.bounds.width                = face.width;
            boxed.bounds.height               = face.height;
            keyed(boxed, *categories, *categories->value->list[index]);
        }
    }

    /// A `LimitEditor` (#542): the node holds its two limits, its status row and its answers (`MEDUI-E051`), each
    /// word fits its box, and the widest value with its unit fits each place a limit or a proposal is written.
    void checkLimit(const ResolvedNode& node) {
        const ast::Value* minimum = fieldValue(node, "min");
        const ast::Value* maximum = fieldValue(node, "max");
        const ast::Value* step    = fieldValue(node, "step");
        const ast::Value* unit    = fieldValue(node, "unit");
        const auto        found   = std::ranges::find(node.source.fields, "unit", &ast::Field::name);
        if (minimum == nullptr || maximum == nullptr || step == nullptr || unit == nullptr || found == node.source.fields.end()) {
            return;  // MEDUI-E012, already reported
        }
        const auto low  = ast::quantityOf(*minimum);
        const auto high = ast::quantityOf(*maximum);
        const auto grid = ast::quantityOf(*step);
        const auto rule = std::ranges::find(inputs_.units, unit->text, &mdux::tools::unitbake::Unit::id);
        if (!low || !high || !grid || rule == inputs_.units.end()) {
            return;  // MEDUI-E033 or MEDUI-E035, already reported
        }
        const std::string          pattern = ast::rangePattern(low->value, high->value, low->fractionDigits, rule->symbol);
        const mdux::medui::LimitSpec spec{.minimum = low->value, .maximum = high->value, .step = grid->value};
        const mdux::medui::NodeRect  bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                            .y      = static_cast<std::int32_t>(node.bounds.y),
                                            .width  = static_cast<std::int32_t>(node.bounds.width),
                                            .height = static_cast<std::int32_t>(node.bounds.height)};
        if (pattern.empty() || !mdux::medui::rangeGridConsistent(spec.minimum, spec.maximum, spec.step)) {
            return;  // MDUX-X007, already reported
        }
        if (pattern.size() > mdux::medui::maxRangePattern) {
            report(Code::CharsetEscape, unit->position, std::format("'{}' renders '{}', past the longest pattern the runtime draws", node.id, pattern));
            return;
        }
        if (!mdux::medui::limitFits(spec, bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which cannot hold a LimitEditor with {} grid steps: each limit needs {}px of height and one pixel of "
                               "travel per step",
                               node.id,
                               bounds.width,
                               bounds.height,
                               mdux::medui::rangeIntervals(mdux::medui::limitRange(spec)),
                               mdux::medui::limitLeastBand));
            return;
        }
        const auto word = [&](mdux::medui::LimitWord which, const mdux::medui::NodeRect& area) {
            ast::Value key = *unit;
            key.kind       = ast::ValueKind::TextKey;
            key.list.clear();
            key.text = std::string{mdux::medui::limitWordKey(which)};
            keyed(boxedIn(node, area), *found, key);
        };
        using mdux::medui::LimitSide;
        using mdux::medui::LimitWord;
        word(LimitWord::Low, mdux::medui::limitLabel(spec, bounds, LimitSide::Low));
        word(LimitWord::High, mdux::medui::limitLabel(spec, bounds, LimitSide::High));
        word(LimitWord::NewLow, mdux::medui::limitProposalWord(bounds));
        word(LimitWord::NewHigh, mdux::medui::limitProposalWord(bounds));
        word(LimitWord::Crossed, mdux::medui::limitRefusalWord(bounds));
        word(LimitWord::Cancel, mdux::medui::quantityAnswerLabel(mdux::medui::quantityCancelFace(bounds)));
        word(LimitWord::Confirm, mdux::medui::quantityAnswerLabel(mdux::medui::quantityConfirmFace(bounds)));
        // A negative value writes its sign where a positive one leaves a space, so both are measured.
        std::vector<std::string> renderings{pattern};
        if (spec.minimum < 0) {
            renderings.push_back('-' + pattern.substr(1));
        }
        for (const mdux::medui::NodeRect& box : {mdux::medui::limitValue(spec, bounds, LimitSide::Low),
                                                 mdux::medui::limitValue(spec, bounds, LimitSide::High),
                                                 mdux::medui::limitProposalValue(bounds)}) {
            for (const std::string& rendering : renderings) {
                measureAgainstNode(boxedIn(node, box), *maximum, rendering, mdux::medui::PatternKind::Numeric, std::format("limit rendering '{}'", rendering));
            }
        }
    }

    /// A range control (#450): the node holds its readout, buttons or track (`MEDUI-E051`), and the
    /// widest value with its unit fits each readout, measured as the numeric pattern the runtime draws.
    void checkRange(const ResolvedNode& node, mdux::medui::RangeKind kind) {
        const ast::Value* minimum = fieldValue(node, "min");
        const ast::Value* maximum = fieldValue(node, "max");
        const ast::Value* step    = fieldValue(node, "step");
        const ast::Value* unit    = fieldValue(node, "unit");
        if (minimum == nullptr || maximum == nullptr || step == nullptr || unit == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        const auto low  = ast::quantityOf(*minimum);
        const auto high = ast::quantityOf(*maximum);
        const auto grid = ast::quantityOf(*step);
        const auto rule = std::ranges::find(inputs_.units, unit->text, &mdux::tools::unitbake::Unit::id);
        if (!low || !high || !grid || rule == inputs_.units.end()) {
            return;  // MEDUI-E033 or MEDUI-E035, already reported
        }
        const std::string       pattern = ast::rangePattern(low->value, high->value, low->fractionDigits, rule->symbol);
        const ast::Value*       written = fieldValue(node, "orientation");
        const bool              stepper = kind == mdux::medui::RangeKind::Stepper;
        mdux::medui::RangeSpec  spec{.kind        = kind,
                                     .orientation = stepper ? mdux::medui::Orientation::Unspecified
                                                            : (written != nullptr && written->text == "Vertical" ? mdux::medui::Orientation::Vertical
                                                                                                                 : mdux::medui::Orientation::Horizontal),
                                     .minimum     = low->value,
                                     .maximum     = high->value,
                                     .step        = grid->value};
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        if (pattern.empty() || !mdux::medui::rangeGridConsistent(spec.minimum, spec.maximum, spec.step)) {
            return;  // MDUX-X007, already reported
        }
        if (pattern.size() > mdux::medui::maxRangePattern) {
            report(Code::CharsetEscape, unit->position, std::format("'{}' renders '{}', past the longest pattern the runtime draws", node.id, pattern));
            return;
        }
        if (!mdux::medui::rangeFits(spec, bounds)) {
            report(Code::LayoutOverflow,
                   node.source.position,
                   std::format("'{}' is {}x{}px, which cannot hold a {} with {} grid steps: each needs its own pixel of travel",
                               node.id,
                               bounds.width,
                               bounds.height,
                               node.source.component,
                               mdux::medui::rangeIntervals(spec)));
            return;
        }
        // A negative value writes its sign where a positive one leaves a space, so both are measured.
        std::vector<std::string> renderings{pattern};
        if (spec.minimum < 0) {
            renderings.push_back('-' + pattern.substr(1));
        }
        for (std::size_t part = 0; part < (stepper ? 1U : mdux::medui::rangeParts(kind)); ++part) {
            const mdux::medui::NodeRect box   = mdux::medui::rangeReadout(spec, bounds, part);
            ResolvedNode                boxed = node;
            boxed.bounds.x                    = box.x;
            boxed.bounds.y                    = box.y;
            boxed.bounds.width                = box.width;
            boxed.bounds.height               = box.height;
            for (const std::string& rendering : renderings) {
                measureAgainstNode(boxed, *maximum, rendering, mdux::medui::PatternKind::Numeric, std::format("range rendering '{}'", rendering));
            }
        }
    }

    /// The value of one authored field of a node, or null.
    [[nodiscard]] static const ast::Value* fieldValue(const ResolvedNode& node, std::string_view name) {
        for (const ast::Field& field : node.source.fields) {
            if (field.name == name) {
                return field.value.get();
            }
        }
        return nullptr;
    }

    [[nodiscard]] static bool authorsEllipsis(const ResolvedNode& node) {
        const ast::Value* overflow = node.source.component == "Paragraph" ? fieldValue(node, "overflow") : nullptr;
        return overflow != nullptr && overflow->text == "Ellipsis";
    }

    [[nodiscard]] static bool isSafetyCritical(const ResolvedNode& node) {
        return std::ranges::any_of(node.source.annotations, [](const ast::Annotation& annotation) { return annotation.name == "safety_critical"; });
    }

    /// The authored `max_lines` of a `Paragraph`; empty for any other component, and when the field
    /// is missing or malformed, which analyze() has already reported.
    [[nodiscard]] static std::optional<std::int64_t> maxLinesOf(const ResolvedNode& node) {
        const ast::Value* value = node.source.component == "Paragraph" ? fieldValue(node, "max_lines") : nullptr;
        if (value == nullptr || value->kind != ast::ValueKind::Number) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(value->number);
    }

    /**
     * @brief The line limit and the truncation rule for one key in one locale (#447).
     *
     * A run the baker cut short is shown only by a `Paragraph` that authored `overflow: Ellipsis`
     * with the same `max_lines`, and never by a `@safety_critical` node. Everywhere else it is
     * `MDUX-X003`: a shortened text that nobody asked for must not reach a screen.
     */
    void checkLines(const ResolvedNode& node, const ast::Value& value, const LocaleText& locale, std::int64_t lines) {
        const mdux::text::TextRun*        run   = locale.package->find(value.text);
        const std::optional<std::int64_t> limit = maxLinesOf(node);
        if (run->elidedAtLines != 0) {
            if (!authorsEllipsis(node) || isSafetyCritical(node)) {
                report(Code::TextTruncationRefused,
                       value.position,
                       std::format("text key '{}' is truncated in locale '{}', and '{}' does not permit truncation: only a Paragraph with overflow: "
                                   "Ellipsis that is not @safety_critical may show it",
                                   value.text,
                                   locale.package->locale,
                                   node.id));
            } else if (limit.has_value() && std::cmp_not_equal(run->elidedAtLines, *limit)) {
                report(Code::TextTruncationRefused,
                       value.position,
                       std::format("text key '{}' was truncated to {} line(s) in locale '{}', and '{}' declares max_lines: {}",
                                   value.text,
                                   run->elidedAtLines,
                                   locale.package->locale,
                                   node.id,
                                   *limit));
            }
        }
        if (limit.has_value() && lines > *limit) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("text key '{}' in locale '{}' needs {} lines, and '{}' declares max_lines: {}",
                               value.text,
                               locale.package->locale,
                               lines,
                               node.id,
                               *limit));
        }
    }

    /// Measures one key in every approved locale, reporting each locale that does not fit.
    void checkTextKey(const ResolvedNode& node, const ast::Field& field, const ast::Value& value) {
        if (value.kind != ast::ValueKind::TextKey) {
            // MEDUI-E017 or MEDUI-E033, already reported by analyze(): there is no key to measure.
            return;
        }
        if (inputs_.locales.empty()) {
            throw std::logic_error(std::format("text budget was given no approved locale to measure text key '{}' against", value.text));
        }

        TextExtent  worst{};
        std::string widestLocale;
        // An explicit "nothing measured yet" flag rather than `widestLocale.empty()`. The tag would
        // read as a sentinel only for as long as no approved locale has an empty one - and this
        // stage takes packages by pointer without re-validating them, so an unvalidated package
        // with an empty `locale` would make every later locale overwrite the widest measurement
        // with a narrower one. Under-reporting the worst case is the one direction a budget check
        // must not fail in.
        bool measured{false};
        std::int64_t worstLines{1};

        for (const LocaleText& locale : inputs_.locales) {
            // A run's records index one font's glyph table, so measuring or drawing it in another
            // would place other glyphs than the ones baked.
            if (const mdux::text::TextRun* run = locale.package->find(value.text); run != nullptr) {
                const std::string_view baked = run->atlas.empty() ? std::string_view{locale.package->atlasId} : std::string_view{run->atlas};
                if (baked != font_->id) {
                    report(Code::TypographyRoleUnserved,
                           value.position,
                           std::format("text key '{}' in locale '{}' is baked against font '{}', and '{}' draws it in '{}'",
                                       value.text,
                                       locale.package->locale,
                                       baked,
                                       node.id,
                                       font_->id));
                    return;
                }
                if (!run->atlas.empty() && run->atlasLayoutSha256 != mdux::font::layoutDigest(*font_)) {
                    report(Code::TypographyRoleUnserved,
                           value.position,
                           std::format("text key '{}' in locale '{}' was positioned against another baking of font '{}'; re-bake the text package",
                                       value.text,
                                       locale.package->locale,
                                       font_->id));
                    return;
                }
            }
            const TextExtent extent = measure(locale, value.text);
            drew(node, value, std::format("text key '{}'", value.text), std::string{locale.package->locale}, runCodePoints(locale, value.text));
            const std::int64_t lines = linesOf(locale, value.text);
            worstLines              = std::max(worstLines, lines);
            checkLines(node, value, locale, lines);

            const auto [roomWidth, roomHeight] = roomOf(node);
            if (extent.width > roomWidth) {
                report(Code::TextBudgetExceeded,
                       value.position,
                       std::format("text key '{}' in locale '{}' needs {}px of width, and '{}' leaves {}px",
                                   value.text,
                                   locale.package->locale,
                                   extent.width,
                                   node.id,
                                   roomWidth));
            }
            if (extent.height > roomHeight) {
                report(Code::TextBudgetExceeded,
                       value.position,
                       std::format("text key '{}' in locale '{}' needs {}px of height, and '{}' leaves {}px",
                                   value.text,
                                   locale.package->locale,
                                   extent.height,
                                   node.id,
                                   roomHeight));
            }

            if (!measured || extent.width > worst.width) {
                worst.width  = extent.width;
                widestLocale = locale.package->locale;
            }
            worst.height = std::max(worst.height, extent.height);
            measured     = true;
        }

        measurements_.push_back(
            TextMeasurement{.nodeId = node.id, .field = field.name, .textKey = value.text, .locale = std::move(widestLocale), .extent = worst, .lines = worstLines});
    }

    /// Records one text the node draws, in the font the node is being checked in.
    void drew(const ResolvedNode& node, const ast::Value& value, std::string what, std::string locale, std::vector<char32_t> points) {
        std::ranges::sort(points);
        const auto repeats = std::ranges::unique(points);
        points.erase(repeats.begin(), repeats.end());
        const ast::Value* role = fieldValue(node, "typography");
        drawn_.push_back(DrawnText{.nodeId     = node.id,
                                   .what       = std::move(what),
                                   .role       = role != nullptr ? role->text : std::string{"Theme.Typography.Body"},
                                   .locale     = std::move(locale),
                                   .font       = font_,
                                   .codePoints = std::move(points),
                                   .line       = value.position.line,
                                   .column     = value.position.column});
    }

    /// The code points of the glyphs one locale's run places; `measure()` has proved the run in range.
    [[nodiscard]] std::vector<char32_t> runCodePoints(const LocaleText& locale, std::string_view key) const {
        const mdux::text::TextRun* run   = locale.package->find(key);
        const auto                 bytes = locale.sidecar.subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength));
        std::vector<char32_t>      points;
        for (std::size_t offset = 0; offset + mdux::text::recordSize <= bytes.size(); offset += mdux::text::recordSize) {
            const auto placement = mdux::text::draw::decodeRecord(bytes.subspan(offset, mdux::text::recordSize));
            if (placement.has_value() && placement->packageIndex < font_->glyphs.size() && !font_->glyphs[placement->packageIndex].isBlank()) {
                points.push_back(font_->glyphs[placement->packageIndex].codePoint);
            }
        }
        return points;
    }

    /// The line count of one key in one locale; `measure()` has already proved the run is in range.
    [[nodiscard]] std::int64_t linesOf(const LocaleText& locale, std::string_view key) const {
        const mdux::text::TextRun* run = locale.package->find(key);
        return countLines(font_, locale.sidecar.subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength)));
    }

    /// Measures one key against one locale's committed package.
    ///
    /// The package's identity, and that its sidecar is whole, were settled by `checkLocaleWiring()`
    /// before any node was read. What is left here is the range this key actually names.
    [[nodiscard]] TextExtent measure(const LocaleText& locale, std::string_view key) const {
        const mdux::text::TextRun* run = locale.package->find(key);
        if (run == nullptr) {
            throw std::logic_error(std::format("text key '{}' has no run in approved locale '{}'; semantic analysis is a required gate before the budget check",
                                               key,
                                               locale.package->locale));
        }
        if (run->byteEnd() > locale.sidecar.size()) {
            throw std::logic_error(std::format("locale '{}' declares run '{}' at bytes {}..{} of a sidecar that is {} bytes long",
                                               locale.package->locale,
                                               key,
                                               run->byteOffset,
                                               run->byteEnd(),
                                               locale.sidecar.size()));
        }

        return measureRun(*font_, locale.sidecar.subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength)));
    }

    /**
     * @brief Measures a clock against its node, from the rendering its format fixes.
     *
     * This is what closing `ClockFormat` bought. The contract pins each member's rendering, so the
     * widest shape a clock can draw is known here - `HH:MM:SS` is six digit slots and two colons -
     * and the box can be checked at compile time instead of being trusted.
     *
     * The envelope itself is `mdux::medui::measurePattern()`'s since #258, which is the same
     * function the runtime's placement is built on. See the note where this file's local copies used
     * to be for why that sharing is load-bearing rather than tidy.
     */
    void checkClockFormat(const ResolvedNode& node, const ast::Field& field, const ast::Value& value) {
        if (value.kind != ast::ValueKind::Identifier) {
            return;  // MEDUI-E033, already reported by analyze().
        }
        const auto format = mdux::medui::clockFormatFromWire(value.text);
        if (!format.has_value()) {
            return;  // MEDUI-E034, already reported by analyze().
        }

        if (mdux::medui::localeResolved(*format)) {
            // Its field order and its names are each locale's own, baked as a message (#496).
            if (fieldValue(node, "typography") != nullptr) {
                report(Code::TypographyRoleUnserved,
                       value.position,
                       std::format("'{}' is a '{}' clock, which is baked against the Body font only", node.id, value.text));
                return;
            }
            checkLine(node, value, mdux::medui::clockMessageId(*format), std::format("a '{}' clock", value.text));
            return;
        }
        measureAgainstNode(node, value, mdux::medui::rendering(*format), mdux::medui::PatternKind::Clock, std::format("a '{}' clock", value.text));
        static_cast<void>(field);
    }

    /**
     * @brief Measures a duration display (#545, ADR-080): the digits of its format, in every approved locale,
     * beside the two marks and inside the margin its expired frame uses. The cells are `durationLayout()`'s,
     * which is the function the device places them with.
     */
    void checkDurationFormat(const ResolvedNode& node, const ast::Value& value) {
        const auto format = value.kind == ast::ValueKind::Identifier ? mdux::medui::durationFormatFromWire(value.text) : std::nullopt;
        if (!format.has_value()) {
            return;  // MEDUI-E033 or MEDUI-E034, already reported by analyze().
        }
        const auto         pixelSize = static_cast<std::int32_t>(font_->pixelSize);
        const std::int32_t side      = mdux::medui::durationMarkSide(pixelSize);
        const auto         cells     = mdux::medui::durationLayout(
            {.x = 0, .y = 0, .width = static_cast<std::int32_t>(node.bounds.width), .height = static_cast<std::int32_t>(node.bounds.height)}, pixelSize);
        if (cells.digits.width <= 0 || cells.digits.height < side) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("'{}' resolved to {}x{}px, too small for the marks of a {}, which need more than {}x{}px beside any digit",
                               node.id,
                               node.bounds.width,
                               node.bounds.height,
                               node.source.component,
                               mdux::medui::durationChrome(pixelSize),
                               side + 2 * mdux::medui::durationPadding));
            return;
        }
        // The box the digits are drawn in, which is what they are measured against.
        ResolvedNode digits  = node;
        digits.bounds.width  = cells.digits.width;
        digits.bounds.height = cells.digits.height;
        measureAgainstNode(digits,
                           value,
                           mdux::medui::rendering(*format),
                           mdux::medui::PatternKind::Clock,
                           std::format("the digit cell of a '{}' {}", value.text, node.source.component));
    }

    /**
     * @brief Measures a `NumericDisplay`'s template against its node (#258).
     *
     * `template:` is a product identifier, and until this issue the compiler could not expand one:
     * TextBudget.cppm recorded that it "is left for the same reason" as `TextInput`'s `max_length`,
     * namely that no runtime pen rule existed to measure against. ADR-010 decision 4's amendment is
     * that rule, so the template becomes measurable - through the same table mechanism `charset:`
     * already resolves through, and the same envelope a clock is measured with.
     *
     * A template with no rule behind it does not resolve to a baked resource, which since MedUI
     * 0.2.0 is `MEDUI-E035` (unknown resource identifier), reported by `analyze()` at the semantics
     * phase - see ADR-010 decision 4's amendment. This stage measures a template it can find and
     * says nothing about one it cannot, the way `checkFieldLength()` defers a non-positive length
     * to the `MEDUI-E033` `analyze()` already emitted.
     */
    void checkNumericTemplate(const ResolvedNode& node, const ast::Field& field, const ast::Value& value) {
        if (value.kind != ast::ValueKind::Identifier && value.kind != ast::ValueKind::String) {
            return;  // MEDUI-E033, already reported by analyze().
        }

        const auto rule = std::ranges::find(inputs_.numericTemplates, value.text, &NumericTemplateRule::name);
        if (rule == inputs_.numericTemplates.end()) {
            return;  // MEDUI-E035, reported by analyze(): an unknown template does not resolve to a baked resource.
        }

        // Structure before geometry, and through the runtime's own counter rather than a second
        // copy of it. `measurePattern()` answers "does the widest reading fit this box", which a
        // template with no digit slots at all passes trivially - `mmHg` measures fine and can never
        // show a number. `digitsOf()` refuses zero slots and more than `maxDigitsPerField`, so a
        // template outside that range is one the device must refuse on every frame, rolling back the
        // whole screen. Refusing it here makes a compiled template structurally drawable, which is
        // what the compiler's signature on it is supposed to mean.
        const std::size_t slots = mdux::medui::countSlots(rule->rendering, mdux::medui::PatternKind::Numeric);
        if (slots == 0) {
            report(Code::CharsetEscape,
                   value.position,
                   std::format("template '{}' renders '{}', which has no digit slots, so no reading could ever be drawn in it", value.text, rule->rendering));
            return;
        }
        if (slots > mdux::medui::maxDigitsPerField) {
            report(Code::CharsetEscape,
                   value.position,
                   std::format("template '{}' renders '{}', which has {} digit slots; the runtime draws at most {}",
                               value.text,
                               rule->rendering,
                               slots,
                               mdux::medui::maxDigitsPerField));
            return;
        }

        // The unit comes from the baked unit table, never from the rendering's own letters (#496, ADR-038).
        std::string_view digits = rule->rendering;
        if (!rule->unit.empty()) {
            const auto unit = std::ranges::find(inputs_.units, rule->unit, &mdux::tools::unitbake::Unit::id);
            if (unit == inputs_.units.end()) {
                report(Code::CharsetEscape,
                       value.position,
                       std::format("template '{}' names the unit '{}', which the recipe's unit table does not hold", value.text, rule->unit));
                return;
            }
            const std::string suffix = ' ' + unit->symbol;
            if (!digits.ends_with(suffix)) {
                report(Code::CharsetEscape,
                       value.position,
                       std::format("template '{}' renders '{}' and declares the unit '{}', so it must end with '{}'",
                                   value.text,
                                   rule->rendering,
                                   rule->unit,
                                   suffix));
                return;
            }
            digits.remove_suffix(suffix.size());
        }
        if (digits.find_first_not_of("#.,") != std::string_view::npos) {
            report(Code::CharsetEscape,
                   value.position,
                   std::format("template '{}' renders '{}': beside its digits and separators a template holds only the unit it declares in "
                               "[numericTemplates] units",
                               value.text,
                               rule->rendering));
            return;
        }

        measureAgainstNode(node, value, rule->rendering, mdux::medui::PatternKind::Numeric, std::format("template '{}'", value.text));
        static_cast<void>(field);
    }

    /**
     * @brief Measures a `TextInput`'s `max_length` against its node (#260).
     *
     * The check TextBudget.cppm said was "#260's to settle". What settles it is that a field is a
     * *grid*: `mdux.medui.field` places cell *k* at `k * cellWidth(font)`, so the worst case a
     * `max_length` of twelve can produce is twelve of the font's widest permitted glyph plus the
     * caret's column - a number this stage can compute today, from the same package the device will
     * hold, through the same function the device will call.
     *
     * That is why the answer does not need the node's `charset:`. A named charset narrows what may
     * appear and never widens it, so a box that holds the font's widest glyph holds every glyph a
     * narrower set admits. The compiler is conservative in the direction that cannot produce a
     * device-time overflow, and `Field.cppm` records the trade rather than leaving it to be inferred.
     */
    void checkFieldLength(const ResolvedNode& node, const ast::Value& value) {
        if (value.kind != ast::ValueKind::Number) {
            return;  // MEDUI-E033, already reported by analyze().
        }
        if (value.number <= 0) {
            return;  // MEDUI-E035, already reported by analyze(): a non-positive length is not a field.
        }

        // A TextArea (#488) is the same grid, its cells split over `max_lines` lines.
        std::int64_t lines = 0;
        if (node.component == "TextArea") {
            const auto declared = std::ranges::find(node.source.fields, std::string_view{"max_lines"}, &ast::Field::name);
            if (declared == node.source.fields.end() || declared->value == nullptr || declared->value->kind != ast::ValueKind::Number
                || declared->value->number <= 0) {
                return;  // already reported by analyze()
            }
            lines = declared->value->number;
            if (lines > static_cast<std::int64_t>(mdux::medui::maxTextAreaLines) || value.number > static_cast<std::int64_t>(mdux::medui::maxTextAreaLength)
                || lines > value.number) {
                report(Code::DeclaredBoundExceedsLimit,
                       value.position,
                       std::format("'{}' declares max_length {} over {} lines; a TextArea holds at most {} characters over {} lines, each line at least one",
                                   node.id,
                                   value.number,
                                   lines,
                                   mdux::medui::maxTextAreaLength,
                                   mdux::medui::maxTextAreaLines));
                return;
            }
        }
        const std::int64_t columns = mdux::medui::textLineCells(value.number, lines);
        const auto measured = lines > 0 ? mdux::medui::measureTextArea(*font_, static_cast<std::size_t>(columns), static_cast<std::size_t>(lines))
                                        : mdux::medui::measureField(*font_, static_cast<std::size_t>(value.number));
        if (!measured.has_value()) {
            // Structure rather than geometry, and both are refusals the device would make on every
            // frame - so a compiler that signed them would be signing a screen that can never draw.
            //
            // Which *party* they name differs, though, and the message says which. A cell count past
            // the cap is the runtime's limit and no font would change it; the rest are the package
            // failing to serve a field. Blaming the font package for a `max_length` of 200 would
            // send an author to bake a wider font, which cannot help.
            const bool runtimeLimit = measured.error() == mdux::medui::FieldError::TooManyCells;
            report(Code::CharsetEscape,
                   value.position,
                   runtimeLimit ? std::format("'{}' declares max_length {}, and {}", node.id, value.number, mdux::medui::describe(measured.error()))
                                : std::format("'{}' declares max_length {}, which font package '{}' cannot serve: {}",
                                              node.id,
                                              value.number,
                                              font_->id,
                                              mdux::medui::describe(measured.error())));
            return;
        }

        // A field can show whatever its font permits: a narrower `charset:` never adds a character.
        std::vector<char32_t> typed;
        for (const mdux::font::CharsetRange& range : font_->restrictedCharset) {
            for (std::uint32_t point = range.first; point <= static_cast<std::uint32_t>(range.last); ++point) {
                typed.push_back(static_cast<char32_t>(point));
            }
        }
        drew(node, value, "typed text", {}, std::move(typed));

        if (measured->width > node.bounds.width) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("a {}-cell field needs {}px of width in font package '{}', and '{}' resolved to {}px",
                               value.number,
                               measured->width,
                               font_->id,
                               node.id,
                               node.bounds.width));
        }
        if (measured->height > node.bounds.height) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("a {}-cell field needs {}px of height in font package '{}', and '{}' resolved to {}px",
                               value.number,
                               measured->height,
                               font_->id,
                               node.id,
                               node.bounds.height));
        }
    }

    /**
     * @brief The half a clock and a numeric template share: measure the pattern, refuse the node.
     *
     * Both report through the same two codes and the same two sentences, because from an author's
     * side they are the same fact: this shape needs more room than the box you gave it.
     */
    void measureAgainstNode(const ResolvedNode& node, const ast::Value& value, std::string_view pattern, mdux::medui::PatternKind kind, std::string what) {
        // Once per way an approved locale writes a number (#496): the separators and digits differ, so do the widths.
        const std::size_t     before = diagnostics_.size();
        std::vector<char32_t> composed;
        for (const auto& [format, locale] : numberFormats(value)) {
            composed.append_range(composedBy(pattern, kind, format));
            measureAsWritten(node, value, pattern, kind, what, format, locale);
            if (diagnostics_.size() != before) {
                break;
            }
        }
        // Recorded once, whatever the locales: one value, in every glyph any of them writes it with.
        if (!composed.empty()) {
            drew(node, value, what, {}, std::move(composed));
        }
    }

    /// The distinct number formats of the approved locales, each with the first locale that writes it. A locale
    /// without one is `MDUX-X017`: its numbers would be written another locale's way.
    [[nodiscard]] std::vector<std::pair<mdux::text::NumberFormat, std::string>> numberFormats(const ast::Value& value) {
        std::vector<std::pair<mdux::text::NumberFormat, std::string>> formats;
        for (const LocaleText& locale : inputs_.locales) {
            const std::string tag{locale.package->locale};
            if (!locale.package->numberFormat.has_value()) {
                if (std::ranges::find(unformatted_, tag) == unformatted_.end()) {
                    unformatted_.push_back(tag);
                    report(Code::LocaleRenderingMissing,
                           value.position,
                           std::format("the screen draws numbers, and the text package of locale '{}' declares no [numberFormat]", tag));
                }
                continue;
            }
            if (std::ranges::none_of(formats, [&](const auto& held) { return held.first == *locale.package->numberFormat; })) {
                formats.emplace_back(*locale.package->numberFormat, tag);
            }
        }
        if (inputs_.locales.empty()) {
            formats.emplace_back(mdux::text::NumberFormat{}, std::string{});
        }
        return formats;
    }

    /// Every code point a pattern can produce as `format` writes it.
    [[nodiscard]] static std::vector<char32_t>
    composedBy(std::string_view pattern, mdux::medui::PatternKind kind, const mdux::text::NumberFormat& format) {
        const mdux::medui::PatternPositions positions = mdux::medui::patternPositions(pattern, kind, format);
        std::vector<char32_t>               composed;
        for (std::size_t index = 0; index < positions.count; ++index) {
            if (positions.slot[index]) {
                for (char32_t digit = 0; digit < 10; ++digit) {
                    composed.push_back(format.zeroDigit + digit);
                }
            } else {
                composed.push_back(positions.points[index]);
            }
        }
        return composed;
    }

    /// Holding a glyph is not enough: a subset font (#453) also bakes what today's static strings need, outside its
    /// restricted charset, and a value composed on the device must not depend on one.
    [[nodiscard]] bool permitted(const ast::Value& value, const std::vector<char32_t>& composed, std::string_view pattern, std::string_view what) {
        for (const char32_t point : composed) {
            if (!font_->permits(point)) {
                report(Code::CharsetEscape,
                       value.position,
                       std::format("{} renders '{}', which can produce U+{:04X}, outside the restricted charset of font package '{}'",
                                   what,
                                   pattern,
                                   static_cast<std::uint32_t>(point),
                                   font_->id));
                return false;
            }
        }
        return true;
    }

    void measureAsWritten(const ResolvedNode&             node,
                          const ast::Value&               value,
                          std::string_view                pattern,
                          mdux::medui::PatternKind        kind,
                          const std::string&              what,
                          const mdux::text::NumberFormat& format,
                          const std::string&              locale) {
        const auto measured = mdux::medui::measurePattern(*font_, pattern, kind, format);
        if (!measured.has_value()) {
            // Every one of these is the font package failing to serve the pattern rather than the
            // author writing a bad box, so they report as a charset escape and name the package.
            report(Code::CharsetEscape,
                   value.position,
                   std::format("{} renders '{}', which font package '{}' cannot draw: {}", what, pattern, font_->id, mdux::medui::describe(measured.error())));
            return;
        }

        if (!permitted(value, composedBy(pattern, kind, format), pattern, what)) {
            return;
        }

        if (measured->width > node.bounds.width) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("{} renders '{}', which needs {}px of width{}, and '{}' resolved to {}px",
                               what,
                               pattern,
                               measured->width,
                               locale.empty() ? std::string{} : std::format(" in locale '{}'", locale),
                               node.id,
                               node.bounds.width));
        }
        if (measured->height > node.bounds.height) {
            report(Code::TextBudgetExceeded,
                   value.position,
                   std::format("{} renders '{}', which needs {}px of height, and '{}' resolved to {}px",
                               what,
                               pattern,
                               measured->height,
                               node.id,
                               node.bounds.height));
        }
    }


    /**
     * @brief Measures a date or time control (#489) cell by cell and reads each locale's conventions.
     *
     * The first day of the week is what the locale's text package declares; the order of a date's fields
     * is the order the locale's `clock.<format>` message places them in. Neither is authored, and neither
     * is worked out on the device.
     */
    void checkDateTime(const ResolvedNode& node, mdux::medui::DateTimeKind kind) {
        const ast::Value* anchor = fieldValue(node, "source");
        if (anchor == nullptr) {
            return;  // MEDUI-E032, already reported by analyze().
        }
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        if (!mdux::medui::dateTimeFits(kind, bounds)) {
            report(Code::TextBudgetExceeded,
                   anchor->position,
                   std::format("'{}' resolved to {}x{}px, too small for the cells of a {}", node.id, bounds.width, bounds.height, node.source.component));
            return;
        }
        std::optional<mdux::medui::ClockFormat> format;
        if (kind != mdux::medui::DateTimeKind::Calendar) {
            const ast::Value* written = fieldValue(node, "format");
            format = written == nullptr ? std::nullopt : mdux::medui::clockFormatFromWire(written->text);
            if (!format.has_value() || !mdux::medui::dateTimeFormat(kind, *format)) {
                return;  // MEDUI-E032 or E034, already reported by analyze().
            }
        }
        const bool        calendar = kind == mdux::medui::DateTimeKind::Calendar;
        const std::size_t rows     = calendar ? mdux::medui::calendarRows : mdux::medui::pickerRows;
        const std::size_t columns  = calendar ? mdux::medui::calendarColumns : mdux::medui::pickerColumns(kind);
        // The narrowest cell of the grid, less the inset the runtime keeps on each side.
        const auto cell = [&](std::size_t span) {
            ResolvedNode inner = node;
            inner.bounds.width = static_cast<decltype(inner.bounds.width)>(static_cast<std::size_t>(bounds.width) / columns * span - 8);
            inner.bounds.height = static_cast<decltype(inner.bounds.height)>(static_cast<std::size_t>(bounds.height) / rows);
            return inner;
        };
        const std::string what = std::format("a {}", node.source.component);
        if (calendar) {
            constexpr std::size_t calendarTitleSpan = mdux::medui::calendarColumns - 2;
            checkLine(cell(calendarTitleSpan), *anchor, "calendar.title", what);
            checkLine(cell(1), *anchor, "calendar.weekday", what);
            measureAgainstNode(cell(1), *anchor, "##", mdux::medui::PatternKind::Numeric, what);
        } else {
            checkLine(cell(1), *anchor, "calendar.field", what);
            measureAgainstNode(cell(1), *anchor, "##", mdux::medui::PatternKind::Numeric, what);
            if (kind == mdux::medui::DateTimeKind::DatePicker) {
                measureAgainstNode(cell(1), *anchor, "####", mdux::medui::PatternKind::Numeric, what);
                if (*format != mdux::medui::ClockFormat::DateNumeric) {
                    checkLine(cell(1), *anchor, *format == mdux::medui::ClockFormat::DateFull ? "calendar.month" : "calendar.monthShort", what);
                }
            }
            if (*format == mdux::medui::ClockFormat::TimeSeconds) {
                measureAgainstNode(cell(columns), *anchor, mdux::medui::rendering(*format), mdux::medui::PatternKind::Clock, what);
            } else {
                checkLine(cell(columns), *anchor, mdux::medui::clockMessageId(*format), what);
            }
        }

        ResolvedDates resolved{.nodeId = node.id, .locales = {}};
        for (const LocaleText& locale : inputs_.locales) {
            const std::string  tag{locale.package->locale};
            ResolvedDateLocale entry{.locale = tag};
            if (!locale.package->firstWeekday.has_value()) {
                report(Code::LocaleRenderingMissing,
                       anchor->position,
                       std::format("{} needs the first day of the week, and the text package of locale '{}' declares no [calendar] firstDay", what, tag));
                continue;
            }
            entry.firstWeekday = *locale.package->firstWeekday;
            if (kind == mdux::medui::DateTimeKind::DatePicker) {
                // A layout's segments are in the order the locale writes them, whatever each one's slot.
                const mdux::text::TextMessage*        message = locale.package->findMessage(mdux::medui::clockMessageId(*format));
                std::vector<mdux::medui::DateField> placed;
                if (message != nullptr && !message->forms.empty()) {
                    for (const mdux::text::MessageSegment& segment : message->forms.front()) {
                        if (segment.slot < 0 || static_cast<std::size_t>(segment.slot) >= message->slots.size()) {
                            continue;
                        }
                        const std::string_view name = message->slots[static_cast<std::size_t>(segment.slot)].name;
                        if (name == "day") {
                            placed.push_back(mdux::medui::DateField::Day);
                        } else if (name == "month" || name == "monthName" || name == "monthShort") {
                            placed.push_back(mdux::medui::DateField::Month);
                        } else if (name == "year") {
                            placed.push_back(mdux::medui::DateField::Year);
                        }
                    }
                }
                if (placed.size() != 3 || !std::ranges::contains(placed, mdux::medui::DateField::Day)
                    || !std::ranges::contains(placed, mdux::medui::DateField::Month) || !std::ranges::contains(placed, mdux::medui::DateField::Year)) {
                    report(Code::LocaleRenderingMissing,
                           anchor->position,
                           std::format("{} reads the order of a date's fields from '{}', which in locale '{}' does not place one day, one month and one year",
                                       what,
                                       mdux::medui::clockMessageId(*format),
                                       tag));
                    continue;
                }
                if (locale.package->direction == "rtl") {
                    std::ranges::reverse(placed);
                }
                std::ranges::copy(placed, entry.order.begin());
            }
            resolved.locales.push_back(std::move(entry));
        }
        dates_.push_back(std::move(resolved));
    }

    /**
     * @brief Measures a line each locale's baker laid out: a `Message`, or a clock whose field order is the
     * locale's (#496). Every approved locale holds it, with the same slots, and it fits the node in each.
     */
    void checkLine(const ResolvedNode& node, const ast::Value& value, std::string_view key, const std::string& what) {
        const mdux::text::TextMessage* first = nullptr;
        std::string                    firstLocale;
        TextExtent                     worst{};
        std::string                    widest;
        for (const LocaleText& locale : inputs_.locales) {
            const mdux::text::TextMessage* message = locale.package->findMessage(key);
            const std::string              tag{locale.package->locale};
            if (message == nullptr) {
                report(Code::LocaleRenderingMissing,
                       value.position,
                       std::format("{} needs the message '{}', which the text package of locale '{}' does not hold", what, key, tag));
                continue;
            }
            // The host binds one integer per slot, in this order, whatever the locale.
            if (first == nullptr) {
                first       = message;
                firstLocale = tag;
            } else if (first->slots != message->slots) {
                report(Code::LocaleRenderingMissing,
                       value.position,
                       std::format("{} has other slots (name, kind, pattern or number of variants) in locale '{}' than in '{}'", what, tag, firstLocale));
                continue;
            }
            if (locale.package->atlasId != font_->id) {
                report(Code::TypographyRoleUnserved,
                       value.position,
                       std::format("{} is baked against font '{}' in locale '{}', and '{}' draws it in '{}'",
                                   what,
                                   locale.package->atlasId,
                                   tag,
                                   node.id,
                                   font_->id));
                return;
            }
            const mdux::text::NumberFormat format = locale.package->numberFormat.value_or(mdux::text::NumberFormat{});
            std::vector<char32_t>          points;
            for (const auto& segments : message->forms) {
                for (const mdux::text::MessageSegment& segment : segments) {
                    if (!segment.run.empty()) {
                        points.append_range(runCodePoints(locale, segment.run));
                    }
                    for (const std::string& variant : segment.variantRuns) {
                        points.append_range(runCodePoints(locale, variant));
                    }
                }
            }
            for (const mdux::text::MessageSlot& slot : message->slots) {
                if (slot.kind != mdux::text::SlotKind::Variant) {
                    const std::vector<char32_t> composed = composedBy(slot.pattern, mdux::medui::PatternKind::Numeric, format);
                    if (!permitted(value, composed, slot.pattern, what)) {
                        return;
                    }
                    points.append_range(composed);
                }
            }
            drew(node, value, what, tag, std::move(points));
            if (std::cmp_greater(message->width, node.bounds.width) || std::cmp_greater(message->height, node.bounds.height)) {
                report(Code::TextBudgetExceeded,
                       value.position,
                       std::format("{} in locale '{}' needs {}x{}px, and '{}' resolved to {}x{}px",
                                   what,
                                   tag,
                                   message->width,
                                   message->height,
                                   node.id,
                                   node.bounds.width,
                                   node.bounds.height));
            }
            if (widest.empty() || std::cmp_greater(message->width, worst.width)) {
                worst.width = message->width;
                widest      = tag;
            }
            worst.height = std::max<std::int64_t>(worst.height, message->height);
        }
        measurements_.push_back(TextMeasurement{
            .nodeId = node.id, .field = "text", .textKey = std::string{key}, .locale = std::move(widest), .extent = worst, .lines = 1});
    }

    /// Checks that a named dynamic-text source can only produce glyphs the font package holds.
    void checkDynamicText(const ast::Field& field, const ast::Value& value) {
        if (value.kind != ast::ValueKind::Identifier) {
            // MEDUI-E033's, reported by analyze(): there is no name to resolve.
            return;
        }

        // Searched as a `string_view` on both sides: the projection yields one, and comparing it
        // with the AST's `std::string` would rest on a heterogeneous comparison the range concepts
        // do not owe us.
        const auto found = std::ranges::find(inputs_.dynamicText, std::string_view{value.text}, &DynamicTextRule::name);
        if (found == inputs_.dynamicText.end()) {
            report(Code::CharsetEscape,
                   value.position,
                   std::format("'{}' is not in the governed dynamic-text table, so what '{}' can produce is not bounded", value.text, field.name));
            return;
        }

        // One diagnostic per field rather than per code point: a charset that escapes usually
        // escapes over a whole range, and an author fixes the range rather than each character.
        //
        // The walk counts in `std::uint32_t` rather than `char32_t` because a supplied range is not
        // `FontPackage::validate()`'d: `last` may be anything the type holds, and `point <= last`
        // with `last` at the type's maximum would never terminate. `firstNonScalar()` below bounds
        // every range that reaches the walk to U+10FFFF, so the counting type is now belt as well as
        // braces - and it stays, because the bound is one edit away from being someone else's
        // assumption. A descending range produces nothing and is skipped rather than reported: what
        // a `.medui` author wrote is a name, and the shape of the table behind it is not theirs to
        // fix.
        for (const mdux::font::CharsetRange& range : found->produces) {
            if (range.last < range.first) {
                continue;
            }

            // A range that names something which is not a character is reported before it is
            // walked, and reported as what it is. Two shapes qualify: a code point past U+10FFFF,
            // and the surrogate block, which exists only to encode other code points in UTF-16 and
            // is not a scalar value either. Asking `permits()` about those would be asking the
            // wrong question - a font package cannot draw them whatever its table claims, and a
            // package whose table did claim them would answer yes.
            if (const auto offending = firstNonScalar(range)) {
                report(Code::CharsetEscape,
                       value.position,
                       std::format("'{}' can produce U+{:04X}, which is not a Unicode scalar value", value.text, *offending));
                return;
            }

            const auto    last  = static_cast<std::uint32_t>(range.last);
            std::uint32_t point = static_cast<std::uint32_t>(range.first);

            while (point <= last) {
                if (!inputs_.font->permits(static_cast<char32_t>(point))) {
                    report(Code::CharsetEscape,
                           value.position,
                           std::format("'{}' can produce U+{:04X}, which font package '{}' cannot draw", value.text, point, inputs_.font->id));
                    return;
                }
                // `permits()` decides; this only chooses the next point worth asking about. A
                // produced range covering the whole plane would otherwise cost a million binary
                // searches per field, where the answer changes only at a charset-range edge.
                const auto covering = std::ranges::find_if(inputs_.font->restrictedCharset, [point](const mdux::font::CharsetRange& admitted) {
                    return admitted.contains(static_cast<char32_t>(point));
                });
                // The step is strictly forward, and both branches are bounded: `checkFontCharset()`
                // has established that every charset range ends at a scalar value, so `last + 1`
                // cannot wrap, and `point` is itself bounded by `last` above. `permits()` just said
                // yes, so a covering range exists; stepping by one where it does not keeps the walk
                // finite rather than trusting two lookups to agree.
                point = covering == inputs_.font->restrictedCharset.end() ? point + 1 : static_cast<std::uint32_t>(covering->last) + 1;
            }
        }
    }

    std::string                  file_;
    TextBudgetInputs             inputs_;
    const mdux::font::FontPackage* font_{nullptr};  ///< the font of the node being checked
    std::vector<TextMeasurement> measurements_;
    std::vector<cli::Diagnostic> diagnostics_;
    std::vector<std::string>     unformatted_;  ///< locales already reported as having no number format
    std::vector<DrawnText>       drawn_;
    std::vector<ResolvedDates>                dates_;
    std::vector<ResolvedPatient>              patients_;
};

}  // namespace

TextBudgetResult checkTextBudgets(const LayoutResult& layout, std::string file, TextBudgetInputs inputs) {
    return Checker{std::move(file), inputs}.run(layout);
}


std::optional<TableGeometry> tableGeometry(const ResolvedNode& node) {
    namespace ms    = mdux::medui;
    const auto kind = ms::tableKindFromWire(node.component);
    if (!kind.has_value()) {
        return std::nullopt;
    }
    const auto value = [&node](std::string_view name) -> const ast::Value* {
        const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
        return found == node.source.fields.end() ? nullptr : found->value.get();
    };
    const auto names = [&value](std::string_view name) {
        std::vector<std::string_view> out;
        if (const ast::Value* list = value(name); list != nullptr && list->kind == ast::ValueKind::List) {
            for (const std::shared_ptr<ast::Value>& element : list->list) {
                if (element != nullptr) {
                    out.emplace_back(element->text);
                }
            }
        }
        return out;
    };
    const auto bounded = [&value](std::string_view name, std::size_t most) -> std::uint8_t {
        const ast::Value* written = value(name);
        const bool usable = written != nullptr && written->kind == ast::ValueKind::Number && written->number > 0 && written->number <= static_cast<std::int64_t>(most);
        return usable ? static_cast<std::uint8_t>(written->number) : std::uint8_t{0};
    };
    TableGeometry geometry{.kind        = *kind,
                           .maxRows     = bounded("max_rows", ms::maxTableRows),
                           .rowsPerPage = bounded("rows_per_page", ms::maxTableRowsPerPage),
                           .columns     = names("columns"),
                           .texts       = names("texts"),
                           .states      = names("states"),
                           .templates   = names("templates")};
    if (*kind == ms::TableKind::List) {
        const ast::Value* item = value("item_kind");
        geometry.kinds.push_back(item == nullptr ? ms::CellKind::Unspecified : ms::cellKindFromWire(item->text).value_or(ms::CellKind::Unspecified));
        geometry.columns.clear();
    } else {
        for (const std::string_view name : names("column_kinds")) {
            geometry.kinds.push_back(ms::cellKindFromWire(name).value_or(ms::CellKind::Unspecified));
        }
    }
    if (!ms::tableShaped(geometry.spec())) {
        return std::nullopt;
    }
    return geometry;
}

std::optional<mdux::medui::SweepSpec>
sweepGeometry(const ResolvedNode& node, std::optional<std::uint32_t> pixelPitchMicrometres, std::span<const mdux::tools::unitbake::Unit> units) {
    namespace ms = mdux::medui;
    if (node.component != "SweepWaveform") {
        return std::nullopt;
    }
    static constexpr std::array<std::string_view, ms::maxSweepChannels> unnamed{};
    const auto value = [&node](std::string_view name) -> const ast::Value* {
        const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
        return found == node.source.fields.end() ? nullptr : found->value.get();
    };
    const ast::Value* streams = value("stream_sources");
    const ast::Value* sweep   = value("sweep");
    const ast::Value* erase   = value("erase_bar");
    const ast::Value* grid    = value("grid");
    if (streams == nullptr || streams->list.empty() || streams->list.size() > ms::maxSweepChannels || sweep == nullptr || erase == nullptr
        || erase->kind != ast::ValueKind::Size || erase->size.fill || erase->size.pixels < ms::minEraseBar || erase->size.pixels > 1 << 16
        || grid == nullptr) {
        return std::nullopt;
    }
    const auto length = ast::durationMs(*sweep);
    const auto kind   = ms::waveformGridFromWire(grid->text);
    if (!length || *length < ms::minSweepMs || *length > ms::maxSweepMs || !kind) {
        return std::nullopt;
    }
    ms::SweepSpec spec{.streamSources = std::span{unnamed}.first(streams->list.size()),
                       .sweepMs       = static_cast<std::uint32_t>(*length),
                       .eraseBar      = static_cast<std::int32_t>(erase->size.pixels),
                       .grid          = *kind};
    if (*kind != ms::WaveformGrid::Calibrated) {
        return spec;
    }
    const ast::Value* time = value("grid_time");
    const ast::Value* per  = value("grid_amplitude");
    const ast::Value* side = value("grid_square_mm");
    const ast::Value* unit = value("unit");
    const ast::Value* low  = value("amplitude_min");
    if (time == nullptr || per == nullptr || side == nullptr || unit == nullptr || low == nullptr || !pixelPitchMicrometres.has_value()
        || side->kind != ast::ValueKind::Number || side->number < ms::minSquareMm || side->number > ms::maxSquareMm) {
        return std::nullopt;
    }
    const auto step   = ast::quantityOf(*per);
    const auto bottom = ast::quantityOf(*low);
    const auto span   = ast::durationMs(*time);
    const auto rule   = std::ranges::find(units, unit->text, &mdux::tools::unitbake::Unit::id);
    if (!step || !bottom || !span || rule == units.end() || *span < ms::minGridTimeMs || *span > ms::maxGridTimeMs || *span > *length || step->value <= 0
        || step->value > ms::sweepAmplitudeLimit || step->fractionDigits > ms::maxSweepFraction || bottom->fractionDigits != step->fractionDigits
        || bottom->value < -ms::sweepAmplitudeLimit || bottom->value > ms::sweepAmplitudeLimit) {
        return std::nullopt;
    }
    spec.gridTimeMs     = static_cast<std::uint32_t>(*span);
    spec.squareMm       = static_cast<std::uint32_t>(side->number);
    spec.pixelPitchUm   = *pixelPitchMicrometres;
    spec.gridAmplitude  = step->value;
    spec.amplitudeMin   = bottom->value;
    spec.fractionDigits = step->fractionDigits;
    spec.unitId         = rule->id;
    spec.unit           = rule->symbol;
    return spec;
}

bool widenTrend(TrendWidths&                   widths,
                const mdux::font::FontPackage& font,
                mdux::medui::ClockFormat       format,
                const mdux::text::TextPackage& text) noexcept {
    namespace ms = mdux::medui;
    // Even: half a label stands on either side of its tick, and the schema holds the width to it.
    const auto widen = [](std::int32_t& into, std::int64_t width) noexcept {
        const auto even = static_cast<std::int32_t>(width + (width % 2));
        into            = std::max(into, even);
    };
    if (ms::localeResolved(format)) {
        const mdux::text::TextMessage* message = text.findMessage(ms::clockMessageId(format));
        if (message == nullptr || std::cmp_greater(message->width, ms::trendLabelLimit)) {
            return false;
        }
        widen(widths.label, message->width);
    } else {
        const auto extent = ms::measurePattern(font, ms::rendering(format), ms::PatternKind::Clock, text.numberFormat.value_or(mdux::text::NumberFormat{}));
        if (!extent.has_value() || extent->width > ms::trendLabelLimit) {
            return false;
        }
        widen(widths.label, extent->width);
    }
    const mdux::text::TextMessage* date = text.findMessage(ms::clockMessageId(ms::ClockFormat::DateAbbreviated));
    if (date == nullptr || std::cmp_greater(date->width, ms::trendDateLimit)) {
        return false;
    }
    widen(widths.date, date->width);
    return true;
}

mdux::medui::ClockFormat trendTimeFormat(const ResolvedNode& node) {
    namespace ms     = mdux::medui;
    const auto found = std::ranges::find(node.source.fields, std::string_view{"time_format"}, &ast::Field::name);
    if (found == node.source.fields.end() || found->value == nullptr) {
        return ms::ClockFormat::Unspecified;
    }
    const auto format = ms::clockFormatFromWire(found->value->text);
    return format == ms::ClockFormat::TimeSeconds || format == ms::ClockFormat::Time12 ? *format : ms::ClockFormat::Unspecified;
}

std::optional<mdux::medui::ChartSpec> chartGeometry(const ResolvedNode& node, TrendWidths widths) {
    namespace ms    = mdux::medui;
    const auto kind = ms::chartKindFromWire(node.component);
    if (!kind.has_value()) {
        return std::nullopt;
    }
    static constexpr std::array<std::string_view, ms::maxChartCategories> unnamed{};
    static constexpr std::array<std::string_view, ms::maxTrendMarkers>    unnamedMarkers{};
    const auto value = [&node](std::string_view name) -> const ast::Value* {
        const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
        return found == node.source.fields.end() ? nullptr : found->value.get();
    };
    const auto count = [&value](std::string_view name, std::size_t most) -> std::optional<std::size_t> {
        const ast::Value* written = value(name);
        if (written == nullptr || written->kind != ast::ValueKind::Number || written->number <= 0 || written->number > static_cast<std::int64_t>(most)) {
            return std::nullopt;
        }
        return static_cast<std::size_t>(written->number);
    };
    const auto range = [&value](std::string_view low, std::string_view high) -> std::optional<std::pair<ast::Quantity, ast::Quantity>> {
        const ast::Value* from = value(low);
        const ast::Value* to   = value(high);
        const auto        a    = from == nullptr ? std::nullopt : ast::quantityOf(*from);
        const auto        b    = to == nullptr ? std::nullopt : ast::quantityOf(*to);
        if (!a || !b || a->fractionDigits != b->fractionDigits || a->value >= b->value || a->value < -ms::maxRangeMagnitude || b->value > ms::maxRangeMagnitude) {
            return std::nullopt;
        }
        return std::pair{*a, *b};
    };
    const bool bars   = *kind == ms::ChartKind::BarChart;
    const auto series = *kind == ms::ChartKind::ScatterChart ? std::optional<std::size_t>{1} : count("series", ms::maxChartSeries);
    const auto y      = range("y_min", "y_max");
    if (!series || !y) {
        return std::nullopt;
    }
    const ast::Value* grid = value("grid");
    ms::ChartSpec     spec{.kind            = *kind,
                           .grid            = grid == nullptr ? ms::ChartGrid::None : ms::chartGridFromWire(grid->text).value_or(ms::ChartGrid::Unspecified),
                           .series          = static_cast<std::uint8_t>(*series),
                           .yMinimum        = y->first.value,
                           .yMaximum        = y->second.value,
                           .yFractionDigits = y->first.fractionDigits};
    if (*kind == ms::ChartKind::TrendChart) {
        const auto        points   = count("max_points", ms::maxChartPoints);
        const ast::Value* spanned  = value("time_span");
        const ast::Value* joined   = value("max_interval");
        const auto        span     = spanned == nullptr ? std::nullopt : ast::durationMs(*spanned);
        const auto        interval = joined == nullptr ? std::nullopt : ast::durationMs(*joined);
        const ast::Value* markers  = value("markers");
        const std::size_t events   = markers == nullptr || markers->kind != ast::ValueKind::List ? 0 : markers->list.size();
        const auto        format   = trendTimeFormat(node);
        if (!points || !span || !interval || *span % 60'000 != 0 || *span < ms::minTrendSpanS * 1000 || *span > ms::maxTrendSpanS * 1000
            || *interval % 1000 != 0 || *interval > *span || events > ms::maxTrendMarkers || format == ms::ClockFormat::Unspecified) {
            return std::nullopt;
        }
        spec.maxPoints    = static_cast<std::uint16_t>(*points);
        spec.xMinimum     = -(*span / 1000);
        spec.maxIntervalS = static_cast<std::uint32_t>(*interval / 1000);
        spec.timeFormat   = format;
        spec.markerKeys   = std::span{unnamedMarkers}.first(events);
        spec.labelWidth   = widths.label;
        spec.dateWidth    = widths.date;
        spec.plot         = ms::trendPlot(ms::NodeRect{.x      = static_cast<std::int32_t>(node.bounds.x),
                                                       .y      = static_cast<std::int32_t>(node.bounds.y),
                                                       .width  = static_cast<std::int32_t>(node.bounds.width),
                                                       .height = static_cast<std::int32_t>(node.bounds.height)},
                                          events != 0,
                                          widths.label);
        return spec;
    }
    if (bars) {
        const ast::Value* categories = value("categories");
        if (categories == nullptr || categories->kind != ast::ValueKind::List || categories->list.empty() || categories->list.size() > ms::maxChartCategories
            || spec.yMinimum > 0 || spec.yMaximum < 0) {
            return std::nullopt;
        }
        spec.categoryKeys = std::span{unnamed}.first(categories->list.size());
        spec.maxPoints    = static_cast<std::uint16_t>(categories->list.size());
    } else {
        const auto points = count("max_points", ms::maxChartPoints);
        const auto x      = range("x_min", "x_max");
        if (!points || !x) {
            return std::nullopt;
        }
        spec.maxPoints       = static_cast<std::uint16_t>(*points);
        spec.xMinimum        = x->first.value;
        spec.xMaximum        = x->second.value;
        spec.xFractionDigits = x->first.fractionDigits;
    }
    spec.plot = ms::chartPlot(*kind,
                              ms::NodeRect{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)});
    return spec;
}

std::optional<std::int32_t> scaleLabelExtent(const mdux::font::FontPackage& font, std::string_view pattern) noexcept {
    const auto measured = mdux::medui::measurePattern(font, pattern, mdux::medui::PatternKind::Numeric);
    if (!measured.has_value() || measured->width <= 0 || measured->width > mdux::medui::scaleLabelWidth || measured->height > mdux::medui::scaleLabelHeight) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(measured->width);
}

bool needsTextBudget(const ast::Screen& screen) {
    // Walks the authored tree rather than a resolved layout: the question is asked before layout
    // runs, because its answer decides whether the recipe is complete enough to compile at all.
    const auto carriesMeasurableText = [](const ast::Node& node) {
        for (const ast::Field& field : node.fields) {
            // A numbered `Scale` writes its numbers with the font (#490).
            if (node.component == "Scale" && field.name == "labels" && field.value != nullptr && field.value->text == "Major") {
                return true;
            }
            // A table's numbers are written with the font even where it has no word (#492).
            if (mdux::medui::tableKindFromWire(node.component).has_value()) {
                return true;
            }
            // A patient banner writes its captions, its values and its status word (#547).
            if (node.component == "PatientBanner") {
                return true;
            }
            // A region selector's names are its regions' IDs (#549).
            if (node.component == "RegionSelector") {
                return true;
            }
            // A date or time control writes its locale's words and digits (#489).
            if (mdux::medui::dateTimeKindFromWire(node.component).has_value()) {
                return true;
            }
            // A chart numbers its axes (#491).
            if (mdux::medui::chartKindFromWire(node.component).has_value()) {
                return true;
            }
            if (field.value == nullptr) {
                continue;
            }
            if (field.value->kind == ast::ValueKind::TextKey) {
                return true;
            }
            // A range control writes its value and unit with the font (#450).
            if (field.value->kind == ast::ValueKind::UnitRef) {
                return true;
            }
            if (field.value->kind == ast::ValueKind::List) {
                for (const std::shared_ptr<ast::Value>& element : field.value->list) {
                    if (element != nullptr && element->kind == ast::ValueKind::TextKey) {
                        return true;
                    }
                }
            }
            // Asked through the same predicates the measuring pass uses, so a field added to that
            // pass reaches this question without anyone having to remember it. That is the intent;
            // the list below is the part that still has to be extended by hand, and it has been
            // forgotten twice.
            //
            // The numeric template was missing until #258 was reviewed: a screen whose only
            // text-bearing component is a `NumericDisplay` was classified as carrying no measurable
            // text, and `Compile.cpp` then refused its `[text]` table before the template could be
            // measured at all. `max_length` was missing until #260 was reviewed, with a worse
            // symptom - a `TextInput`-only screen had no way to compile at all. With a `[text]`
            // table it was `MEDUI-E002`, "carries no measurable text"; without one it was
            // `MEDUI-E000`, an internal error, because `needsTextPackageApproval()` puts `TextInput`
            // among the components whose screen *must* approve a text package. Two predicates
            // disagreeing about the same component told the author to report a compiler defect
            // whichever way they turned, which is what `medui-compile-textinput-only-screen` pins.
            //
            // The rule for the next component: if the measuring pass consults a field, this must
            // count it, and `needsTextPackageApproval()` in `mdux.medui.schema` must agree about the
            // component. All three are one decision - "this screen needs a font" - asked in three
            // places.
            if (carriesFixedText(node.component, field.name) || namesDynamicText(node.component, field.name) || namesNumericTemplate(node.component, field.name)
                || namesFieldLength(node.component, field.name)) {
                return true;
            }
        }
        return false;
    };

    // Containers nest (A2-DRAFT-A6), so the walk is recursive; the parser bounds its depth.
    const auto any = [&carriesMeasurableText](const auto& self, std::span<const ast::Node> nodes) -> bool {
        return std::ranges::any_of(nodes, [&](const ast::Node& node) {
            return carriesMeasurableText(node) || self(self, node.children);
        });
    };
    return any(any, screen.nodes);
}

}  // namespace mdux::tools::medui
