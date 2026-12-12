// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.medui.cost
// Role: The worst-case draw cost of a compiled node and screen, shared by the compiler and the runtime (#561).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-026 Component admission criteria (AC-03)
// Compliance: ADR-068 Declared worst-case draw cost
// LLM: Read ADR-068 first. Every term mirrors a painter in src/medui/Screen.cpp: a painter that records one more
//      primitive without a term here makes an under-estimate, which no compiler check can see. `verify_ui_spec`
//      draws every committed screen at its fullest and compares it node by node; extend it with the painter.

export module mdux.medui.cost;

import std;
import mdux.draw;
import mdux.medui.schema;
import mdux.medui.trace;
import mdux.medui.viewport;

export namespace mdux::medui {

/// Whether a node of this kind has an interaction state to show: the controls an operator acts on.
[[nodiscard]] constexpr bool hasInteraction(const NodePayload& payload) noexcept {
    const auto* table = std::get_if<TableSpec>(&payload);
    return std::holds_alternative<ButtonSpec>(payload) || std::holds_alternative<CriticalButtonSpec>(payload) || std::holds_alternative<TextInputSpec>(payload)
           || std::holds_alternative<ChoiceSpec>(payload) || std::holds_alternative<RangeSpec>(payload) || std::holds_alternative<SelectionSpec>(payload)
           || std::holds_alternative<IconButtonSpec>(payload) || std::holds_alternative<ButtonGroupSpec>(payload) || (table != nullptr && tablePaged(*table))
           || std::holds_alternative<DialogSpec>(payload) || std::holds_alternative<KeyboardSpec>(payload) || std::holds_alternative<DateTimeSpec>(payload)
           || std::holds_alternative<PagedSpec>(payload) || std::holds_alternative<MenuSpec>(payload) || std::holds_alternative<ConfirmSpec>(payload)
           || std::holds_alternative<QuantitySpec>(payload) || std::holds_alternative<LimitSpec>(payload) || std::holds_alternative<RegionSelectorSpec>(payload);
}

/// Whether a node of this kind shows a value whose quality can be qualified: the bound readings.
[[nodiscard]] constexpr bool hasQuality(const NodePayload& payload) noexcept {
    return std::holds_alternative<NumericDisplaySpec>(payload) || std::holds_alternative<ClockSpec>(payload)
           || std::holds_alternative<StatusIndicatorSpec>(payload) || std::holds_alternative<SignalTraceSpec>(payload)
           || std::holds_alternative<VulkanViewportSpec>(payload) || std::holds_alternative<ScalarSpec>(payload)
           || std::holds_alternative<ChartSpec>(payload) || std::holds_alternative<MessageSpec>(payload) || std::holds_alternative<AlarmSpec>(payload)
           || std::holds_alternative<ParameterTileSpec>(payload) || std::holds_alternative<QuantitySpec>(payload) || std::holds_alternative<SweepSpec>(payload)
           || std::holds_alternative<DurationSpec>(payload) || std::holds_alternative<DeviceStatusSpec>(payload)
           || std::holds_alternative<PatientBannerSpec>(payload);
}

/// The most one node can record: its content with every value, page and popup at its fullest, and the heaviest
/// pair of state marks its kind admits. The content depends only on compiled fields; `commands` is one, since no
/// painter changes the clip.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost nodeCost(const CompiledNode& node) noexcept;

/// The most one `render()` of this screen can record. A `render()` starts at most one command, because no node
/// changes the clip, so `commands` does not grow with the number of nodes.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost screenCost(const ScreenPackage& screen) noexcept;

/// Whether the screen's declared budget holds its worst case.
[[nodiscard]] constexpr bool budgetHolds(const ScreenPackage& screen) noexcept {
    const mdux::draw::PrimitiveCost cost = screenCost(screen);
    return cost.vertices <= screen.budget.maxVertices && cost.indices <= screen.budget.maxIndices && cost.commands <= screen.budget.maxCommands;
}

}  // namespace mdux::medui

namespace mdux::medui {

// Module linkage rather than an unnamed namespace: the exported `constexpr` functions below name these.
namespace cost_detail {

using mdux::draw::PrimitiveCost;

[[nodiscard]] constexpr PrimitiveCost times(PrimitiveCost cost, std::size_t count) noexcept {
    return {.vertices = static_cast<std::uint32_t>(cost.vertices * count), .indices = static_cast<std::uint32_t>(cost.indices * count), .commands = 0};
}

[[nodiscard]] constexpr PrimitiveCost quads(std::size_t count) noexcept {
    return times(mdux::draw::quadCost, count);
}

/// A rectangle outline (`addBorder()`), which costs the same at any radius.
[[nodiscard]] constexpr PrimitiveCost borders(std::size_t count) noexcept {
    return times(mdux::draw::borderCost, count);
}

/// A choice or selection mark at its heaviest: a ring and its filled centre.
[[nodiscard]] constexpr PrimitiveCost markPrimitives() noexcept {
    return mdux::draw::borderCost + mdux::draw::roundedRectCost;
}

/// `recordFace()`: the filled rectangle, and the border a rounded face carries.
[[nodiscard]] constexpr PrimitiveCost faceCost(const NodePayload& payload, const NodeRect& bounds) noexcept {
    const FaceLook look = faceLookOf(payload);
    if (look.radius == 0 && look.stroke == 0) {
        return mdux::draw::quadCost;
    }
    const FaceLook fitted = fittedTo(look, bounds);
    return (fitted.radius > 0 ? mdux::draw::roundedRectCost : mdux::draw::quadCost) + borders(fitted.stroke > 0 ? 1 : 0);
}

/// The heaviest interaction mark plus the heaviest data-quality mark: each is at most a scrim and an outline.
/// The scrim follows the face's corners, so it is a fan only on a rounded face.
[[nodiscard]] constexpr PrimitiveCost stateCost(const NodePayload& payload) noexcept {
    const PrimitiveCost mark = (faceLookOf(payload).radius > 0 ? mdux::draw::roundedRectCost : mdux::draw::quadCost) + mdux::draw::borderCost;
    PrimitiveCost cost = times(mark, (hasInteraction(payload) ? 1U : 0U) + (hasQuality(payload) ? 1U : 0U));
    // A selector's focus and press marks are drawn over a ground band of their own (#549).
    if (std::holds_alternative<RegionSelectorSpec>(payload)) {
        cost = cost + mdux::draw::borderCost;
    }
    return cost;
}

/// The rows, buttons and frame of a selection control, closed and, for a `Dropdown`, open.
[[nodiscard]] constexpr PrimitiveCost selectionCost(const SelectionSpec& spec) noexcept {
    // Per row: the framed centre of a wheel, the mark, and the face under its word.
    const PrimitiveCost rows    = times(markPrimitives() + borders(1) + mdux::draw::quadCost, spec.visibleRows);
    const PrimitiveCost buttons = times(borders(1) + quads(2), 2);
    if (spec.kind == SelectionKind::Dropdown) {
        // Closed: face, caption face, chevron. Open: the list's face and frame too.
        return quads(4) + quads(1) + rows + buttons + borders(1);
    }
    return quads(1) + rows + buttons;
}

[[nodiscard]] constexpr PrimitiveCost rangeCost(const RangeSpec& spec) noexcept {
    const PrimitiveCost readout = quads(spec.pattern.size());
    if (spec.kind == RangeKind::Stepper) {
        // Two buttons, each an outline and a bar, the second with its two arms; one readout.
        return quads(1) + borders(2) + quads(4) + readout;
    }
    return quads(1) + times(quads(1) + mdux::draw::roundedRectCost + readout, rangeParts(spec.kind));
}

[[nodiscard]] constexpr PrimitiveCost scalarCost(const ScalarSpec& spec) noexcept {
    const std::size_t zones = spec.zones.size();
    if (spec.kind == ScalarKind::ArcGauge) {
        // Frame, track, per zone its band and two limit strokes, the fill and the needle.
        return quads(4) + times(mdux::draw::arcCost, 2 + zones) + quads(2 * zones + 1);
    }
    return quads(4 + 3 * zones + 2);  // frame, per zone its band and two strokes, fill and marker
}

[[nodiscard]] constexpr PrimitiveCost scaleCost(const ScaleSpec& spec) noexcept {
    std::size_t glyphs = 0;
    for (const ScaleTick& tick : spec.ticks) {
        glyphs += tick.pattern.size();
    }
    const std::size_t zones = spec.zones.size();
    PrimitiveCost     cost  = quads(4 + spec.ticks.size() + glyphs);
    if (spec.shape == ScaleShape::Radial) {
        return cost + times(mdux::draw::arcCost, zones + 1) + quads(2 * zones);
    }
    return cost + quads(3 * zones + 1);
}

[[nodiscard]] constexpr PrimitiveCost dateCost(const DateTimeSpec& spec) noexcept {
    const PrimitiveCost button = borders(1) + quads(2);  // the outline and the chevron's two strokes
    if (spec.kind == DateTimeKind::Calendar) {
        // Face, back and forward, at most 31 days of two digits and the frame of the date held.
        return quads(1) + times(button, 2) + borders(1) + quads(62);
    }
    // Face; the line a `TimeSeconds` value takes (every other format's line is words); per column two buttons
    // and at most four digits.
    const std::size_t columns = pickerColumns(spec.kind);
    return quads(1) + quads(spec.format == ClockFormat::TimeSeconds ? 8U : 0U) + times(button, 2 * columns) + quads(4 * columns);
}

/// Everything a node records beside the words `glyphBound` counts.
[[nodiscard]] constexpr PrimitiveCost contentCost(const CompiledNode& node) noexcept {
    const NodePayload& payload = node.payload;
    if (std::holds_alternative<LabelSpec>(payload) || std::holds_alternative<ParagraphSpec>(payload) || std::holds_alternative<MessageSpec>(payload)) {
        return {};
    }
    if (const auto* clock = std::get_if<ClockSpec>(&payload)) {
        return quads(localeResolved(clock->format) ? 0U : rendering(clock->format).size());
    }
    if (const auto* numeric = std::get_if<NumericDisplaySpec>(&payload)) {
        return quads(1 + numeric->pattern.size());
    }
    if (const auto* duration = std::get_if<DurationSpec>(&payload)) {
        // The field, one quad a character of the pattern, the direction mark's four rows, then the larger status
        // mark (two bars, or an expired countdown's square and the four sides of its frame).
        return quads(1 + rendering(duration->format).size() + 4 + 5);
    }
    if (const auto* input = std::get_if<TextInputSpec>(&payload)) {
        // The field, one quad per cell (a glyph or a mask mark) and the caret.
        const auto cells = input->maxLength <= 0 ? std::size_t{0} : static_cast<std::size_t>(input->maxLength);
        return quads(cells + 2);
    }
    if (std::holds_alternative<SignalTraceSpec>(payload)) {
        // The field, then a cap per sample and a segment between each two.
        return quads(1 + maxSamplesPerTrace + (maxSamplesPerTrace - 1));
    }
    if (std::holds_alternative<VulkanViewportSpec>(payload)) {
        return quads(maxWaterfallRows * maxWaterfallBins);
    }
    if (const auto* alarm = std::get_if<AlarmSpec>(&payload)) {
        return alarmCost(*alarm);
    }
    if (const auto* tile = std::get_if<ParameterTileSpec>(&payload)) {
        // `parameterTileCost()`, and the value and both limits.
        return parameterTileCost() + quads(3 * tile->pattern.size());
    }
    if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload)) {
        // The image, the caption face, two rings per region, and on the selected one two more and four two-colour
        // corner blocks. The name is in `glyphBound`.
        return quads(2) + borders(2 * std::min(selector->regions.size(), maxRegions) + 2) + quads(2 * 4);
    }
    if (const auto* choice = std::get_if<ChoiceSpec>(&payload)) {
        const std::size_t options = std::min<std::size_t>(optionCount(*choice), maxChoiceOptions);
        return quads(1) + times(markPrimitives() + mdux::draw::quadCost, options);
    }
    if (const auto* selection = std::get_if<SelectionSpec>(&payload)) {
        return selectionCost(*selection);
    }
    if (const auto* range = std::get_if<RangeSpec>(&payload)) {
        return rangeCost(*range);
    }
    if (const auto* scalar = std::get_if<ScalarSpec>(&payload)) {
        return scalarCost(*scalar);
    }
    if (const auto* scale = std::get_if<ScaleSpec>(&payload)) {
        return scaleCost(*scale);
    }
    if (std::holds_alternative<ActivityIndicatorSpec>(payload)) {
        return quads(4) + mdux::draw::arcCost;
    }
    if (const auto* chart = std::get_if<ChartSpec>(&payload)) {
        return chartCost(*chart);
    }
    // Per channel: a quad a column (never one a sample), the calibrated grid and markers, the frozen outline.
    if (const auto* sweep = std::get_if<SweepSpec>(&payload)) {
        return sweepCost(*sweep, node.bounds);
    }
    if (const auto* table = std::get_if<TableSpec>(&payload)) {
        // `tableCost()`, and each numeric cell of a full page in its column's template.
        std::size_t digits = 0;
        for (std::size_t column = 0; column < tableColumns(*table); ++column) {
            if (table->columnKinds[column] == CellKind::Numeric) {
                digits += table->templatePatterns[tableNumericIndex(*table, column)].size();
            }
        }
        return tableCost(*table) + quads(digits * table->rowsPerPage);
    }
    if (const auto* date = std::get_if<DateTimeSpec>(&payload)) {
        return dateCost(*date);
    }
    if (const auto* mark = std::get_if<MarkSpec>(&payload)) {
        return markCost(*mark);
    }
    if (const auto* icon = std::get_if<IconSpec>(&payload)) {
        return quads(icon->rects.size());
    }
    if (const auto* button = std::get_if<IconButtonSpec>(&payload)) {
        return quads(2 + button->rects.size());  // the face, the face under its word, the symbol
    }
    if (const auto* dialog = std::get_if<DialogSpec>(&payload)) {
        return quads(dialogAnswers(dialog->buttons));
    }
    if (const auto* card = std::get_if<CardSpec>(&payload)) {
        return quads(1) + borders(card->stroke > 0 ? 1 : 0);
    }
    if (const auto* paged = std::get_if<PagedSpec>(&payload)) {
        if (paged->kind == PagedKind::Wizard) {
            // The rule; per step the face under its word, its box and the bar; two outlined chevrons (#535).
            return quads(1) + times(quads(2) + markPrimitives(), std::min(paged->tabKeys.size(), maxTabs))
                   + times(mdux::draw::borderCost + quads(2), 2);
        }
        if (paged->kind == PagedKind::Tabs) {
            return quads(1 + std::min(paged->tabKeys.size(), maxTabs));  // the rule, and a face or mark per tab
        }
        return quads(2) + times(mdux::draw::borderCost + quads(2), 2);  // track and thumb, and two outlined chevrons
    }
    if (std::holds_alternative<DrawerSpec>(payload) || std::holds_alternative<ToastSpec>(payload)) {
        return quads(1) + mdux::draw::borderCost;  // its ground and its outline; a notice's word is a glyph run
    }
    if (const auto* menu = std::get_if<MenuSpec>(&payload)) {
        // A face and an outline per row, and the `Pager`'s strip where it pages.
        const mdux::draw::PrimitiveCost strip = quads(2) + times(mdux::draw::borderCost + quads(2), 2);
        return times(quads(1) + mdux::draw::borderCost, std::min<std::size_t>(menu->rows, maxMenuItems)) + (menuPaged(*menu) ? strip : mdux::draw::PrimitiveCost{});
    }
    if (const auto* group = std::get_if<ButtonGroupSpec>(&payload)) {
        return quads(std::min<std::size_t>(group->keys.size(), maxButtonGroupKeys));
    }
    if (const auto* keyboard = std::get_if<KeyboardSpec>(&payload)) {
        std::size_t keys = 0;
        for (const KeyboardLocale& locale : keyboard->locales) {
            keys = std::max(keys, locale.keys.size());
        }
        return quads(2 * keys);  // a face and a legend per key
    }
    if (std::holds_alternative<StatusIndicatorSpec>(payload)) {
        return quads(1);
    }
    if (const auto* banner = std::get_if<PatientBannerSpec>(&payload)) {
        // The face, and a glyph per cell of every value; the captions and the status word are in `glyphBound`.
        std::size_t cells = 0;
        for (const PatientColumn& column : banner->columns) {
            cells += column.cells;
        }
        return quads(1 + cells);
    }
    if (const auto* device = std::get_if<DeviceStatusSpec>(&payload)) {
        // The face, the face of the word's area, and the rectangles of the busiest state's symbol; the word's
        // glyphs are in `glyphBound`.
        std::size_t rects = 0;
        for (const DeviceStatusSymbol& symbol : device->symbols) {
            rects = std::max(rects, symbol.rects.size());
        }
        return quads(2 + rects);
    }
    if (std::holds_alternative<ButtonSpec>(payload) || std::holds_alternative<CriticalButtonSpec>(payload)) {
        return faceCost(payload, node.bounds);
    }
    if (const auto* quantity = std::get_if<QuantitySpec>(&payload)) {
        // The ground and its outline, the mark, the two answers; then either the value in its pattern or the entry's
        // cells (the typed characters, a space, the unit and the caret), whichever is the longer.
        return quads(1) + borders(3) + quads(2) + quads(2) + quads(std::max(quantityCapacity(*quantity) + quantity->unit.size() + 2, quantity->pattern.size()));
    }
    if (const auto* limit = std::get_if<LimitSpec>(&payload)) {
        // The face; per limit its rail, thumb, proposed thumb outline and value in force; then the status row's mark
        // and proposed value, and the outlines of the two answers.
        const PrimitiveCost band = quads(1) + mdux::draw::roundedRectCost + borders(1) + quads(limit->pattern.size());
        return quads(1) + times(band, 2) + borders(1) + quads(limit->pattern.size()) + borders(3);
    }
    if (std::holds_alternative<ConfirmSpec>(payload)) {
        // The face, the inner outline of an engaged control, and the bar or track: an outline and one solid.
        return faceCost(payload, node.bounds) + times(mdux::draw::borderCost, 2) + quads(1);
    }
    if (std::holds_alternative<ScreenLockSpec>(payload)) {
        // Locked, at its fullest: the face and its outline, the symbol, the gesture area's outline and its fill or
        // thumb. The words are in `glyphBound`.
        return quads(1 + lockSymbolRects) + times(mdux::draw::borderCost, 2) + quads(1);
    }
    // A panel, row, divider or image: one rectangle. A kind that draws more and has no term above is an
    // under-estimate, which is what the per-node test over every committed screen is there to catch.
    return quads(1);
}

}  // namespace cost_detail

constexpr mdux::draw::PrimitiveCost nodeCost(const CompiledNode& node) noexcept {
    using namespace cost_detail;
    mdux::draw::PrimitiveCost cost = contentCost(node) + quads(node.glyphBound) + stateCost(node.payload);
    cost.commands      = 1;
    return cost;
}

constexpr mdux::draw::PrimitiveCost screenCost(const ScreenPackage& screen) noexcept {
    std::uint64_t vertices = 0;
    std::uint64_t indices  = 0;
    // A frame shows one page of a `Tabs` or `Pager` (#532, ADR-070), so its pages cost the largest of them and not
    // their sum. `validate()` admits one such node, which is why a page's index alone names it.
    std::array<std::uint64_t, maxPages> pageVertices{};
    std::array<std::uint64_t, maxPages> pageIndices{};
    // By value: an emitted screen asserts this at compile time, where GCC with UBSan cannot compare the address of a
    // namespace-scope payload with null, which `get_if` does. A local copy's address it can.
    for (const CompiledNode& committed : screen.nodes) {
        const CompiledNode              node = committed;
        const mdux::draw::PrimitiveCost cost = nodeCost(node);
        if (node.page.owner != 0 && node.page.child < maxPages) {
            pageVertices[node.page.child] += cost.vertices;
            pageIndices[node.page.child] += cost.indices;
        } else {
            vertices += cost.vertices;
            indices  += cost.indices;
        }
    }
    // Largest of each on its own, which is never below the cost of any one page.
    vertices += std::ranges::max(pageVertices);
    indices  += std::ranges::max(pageIndices);
    constexpr std::uint64_t most = std::numeric_limits<std::uint32_t>::max();
    return {.vertices = static_cast<std::uint32_t>(std::min(vertices, most)),
            .indices  = static_cast<std::uint32_t>(std::min(indices, most)),
            .commands = screen.nodes.empty() ? 0U : 1U};
}

}  // namespace mdux::medui
