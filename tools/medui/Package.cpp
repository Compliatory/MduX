// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-21
//
// MduX — mdux.tools.medui.package
// Role: Implementation of the compiled-screen document and its canonical JSON form.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/PackageTests.cpp and generated/screen/endoscope-monitor/ first. Any change to the canonical
//      JSON must be rebaked with mdux-bake-update, or the evidence CTest byte check fails.

module;

module mdux.tools.medui.package;

import std;
import mdux.draw;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.mark;
import mdux.tools.medui.ast;
import mdux.tools.medui.goldens;
import mdux.tools.medui.layout;
import mdux.icon.schema;
import mdux.tools.medui.textbudget;

namespace mdux::tools::medui {

const mdux::icon::Symbol* iconButtonSymbol(std::span<const mdux::icon::Symbol> symbols,
                                           std::string_view                    id,
                                           mdux::medui::NodeRect               bounds,
                                           mdux::medui::LabelPlacement         placement) noexcept {
    const mdux::medui::NodeRect area = mdux::medui::iconButtonIconArea(bounds, placement);
    const mdux::icon::Symbol*   best = nullptr;
    for (const mdux::icon::Symbol& symbol : symbols) {
        const bool fits = symbol.id == id && static_cast<std::int64_t>(symbol.width) <= area.width && static_cast<std::int64_t>(symbol.height) <= area.height;
        if (fits && (best == nullptr || symbol.width * symbol.height > best->width * best->height)) {
            best = &symbol;
        }
    }
    return best;
}

std::expected<EncodedMark, std::string> encodeMark(mdux::medui::MarkKind kind, std::string_view payload, std::string_view member) {
    namespace mk = mdux::tools::mark;
    const auto encode = [&]() -> std::expected<mk::Grid, std::string> {
        if (kind == mdux::medui::MarkKind::QrCode) {
            const auto correction = mdux::medui::qrCorrectionFromWire(member);
            if (!correction.has_value()) {
                return std::unexpected{std::string{"no error correction level"}};
            }
            // The two enumerations list L, M, Q, H in that order; the schema's leads with Unspecified.
            return mk::encodeQr(payload, static_cast<mk::Correction>(static_cast<std::uint8_t>(*correction) - 1U));
        }
        const auto symbology = mdux::medui::symbologyFromWire(member);
        if (!symbology.has_value()) {
            return std::unexpected{std::string{"no symbology"}};
        }
        return *symbology == mdux::medui::Symbology::GS1_128 ? mk::encodeGs1(payload) : mk::encodeCode128(payload);
    };
    const auto grid = encode();
    if (!grid.has_value()) {
        return std::unexpected{grid.error()};
    }
    EncodedMark mark{.columns = static_cast<std::uint16_t>(grid->columns), .rows = static_cast<std::uint16_t>(grid->rows), .modules = {}};
    std::vector<std::size_t> open;  // the runs of the previous row, by position in `modules`
    for (int y = 0; y < grid->rows; ++y) {
        std::vector<std::size_t> current;
        for (int x = 0; x < grid->columns;) {
            if (!grid->at(x, y)) {
                ++x;
                continue;
            }
            int end = x;
            while (end < grid->columns && grid->at(end, y)) {
                ++end;
            }
            const auto above = std::ranges::find_if(open, [&](std::size_t index) {
                return mark.modules[index].x == x && mark.modules[index].width == end - x;
            });
            if (above != open.end()) {
                ++mark.modules[*above].height;
                current.push_back(*above);
            } else {
                current.push_back(mark.modules.size());
                mark.modules.push_back({.x      = static_cast<std::uint16_t>(x),
                                        .y      = static_cast<std::uint16_t>(y),
                                        .width  = static_cast<std::uint16_t>(end - x),
                                        .height = 1});
            }
            x = end;
        }
        open = std::move(current);
    }
    return mark;
}

namespace {

namespace ms   = mdux::medui;
namespace json = mdux::evidence::json;

/// Stable diagnostic codes for a malformed committed artifact. Local to this tool, as
/// `mdux-shaderemit`'s `SHE0NN` are; see the interface comment for why these are not `MEDUI-E0NN`.
constexpr std::string_view bytesUnparsed = "SCP001";
constexpr std::string_view memberWrong   = "SCP002";
constexpr std::string_view memberUnknown = "SCP003";
constexpr std::string_view kindUnknown   = "SCP004";
constexpr std::string_view schemaRefused = "SCP005";

// ---------------------------------------------------------------------------
// Reading the AST a resolved node carries
// ---------------------------------------------------------------------------

[[nodiscard]] const ast::Field* fieldFor(const ast::Node& node, std::string_view name) noexcept {
    const auto found = std::ranges::find(node.fields, name, &ast::Field::name);
    return found == node.fields.end() ? nullptr : &*found;
}

/// The text a field carries, or empty when the component did not declare it.
///
/// Every name-valued domain - `String`, `TextKey`, `ImageRef`, `ColorToken`, `Identifier` - stores
/// its characters in the same AST member, so one accessor serves all five. A field holding some
/// other domain means semantic analysis did not run, which is a bypassed gate rather than a
/// malformed screen.
[[nodiscard]] std::string_view textOf(const ast::Node& node, std::string_view name) {
    const ast::Field* field = fieldFor(node, name);
    if (field == nullptr || field->value == nullptr) {
        return {};
    }
    switch (field->value->kind) {
        case ast::ValueKind::String:
        case ast::ValueKind::TextKey:
        case ast::ValueKind::ImageRef:
        case ast::ValueKind::IconRef:
        case ast::ValueKind::UnitRef:
        case ast::ValueKind::KeyboardRef:
        case ast::ValueKind::ScreenRef:
        case ast::ValueKind::ColorToken:
        case ast::ValueKind::Identifier:
            return field->value->text;
        default:
            throw std::logic_error(std::format("field '{}' on {} does not hold a name: semantic analysis is a required gate", name, node.component));
    }
}

/// A node's compiled transition and the requirement that asks for its motion (#531). The semantic pass has
/// checked the names and the ranges.
[[nodiscard]] std::pair<ms::TransitionSpec, std::string_view> motionOf(ScreenDocument& document, const ast::Node& source) {
    std::pair<ms::TransitionSpec, std::string_view> motion{};
    motion.second = document.intern(textOf(source, "animation_requirement"));
    if (const auto kind = ms::transitionKindFromWire(textOf(source, "transition")); kind.has_value()) {
        const ast::Field* duration = fieldFor(source, "duration");
        const auto        length   = duration != nullptr && duration->value != nullptr ? ast::durationMs(*duration->value) : std::nullopt;
        motion.first               = {.kind       = *kind,
                                      .durationMs = static_cast<std::uint16_t>(length.value_or(0)),
                                      .easing     = ms::easingFromWire(textOf(source, "easing")).value_or(ms::Easing::Unspecified)};
    }
    return motion;
}

[[nodiscard]] std::int64_t numberOf(const ast::Node& node, std::string_view name) {
    const ast::Field* field = fieldFor(node, name);
    if (field == nullptr || field->value == nullptr) {
        return 0;
    }
    if (field->value->kind != ast::ValueKind::Number) {
        throw std::logic_error(std::format("field '{}' on {} does not hold a number: semantic analysis is a required gate", name, node.component));
    }
    return field->value->number;
}

/// The names in a list-valued field, in source order. Empty when the component declared none.
[[nodiscard]] std::vector<std::string> listOf(const ast::Node& node, std::string_view name) {
    const ast::Field* field = fieldFor(node, name);
    if (field == nullptr || field->value == nullptr) {
        return {};
    }
    if (field->value->kind != ast::ValueKind::List) {
        throw std::logic_error(std::format("field '{}' on {} does not hold a list: semantic analysis is a required gate", name, node.component));
    }
    std::vector<std::string> names;
    names.reserve(field->value->list.size());
    for (const std::shared_ptr<ast::Value>& element : field->value->list) {
        if (element == nullptr) {
            throw std::logic_error(std::format("field '{}' on {} holds an empty list element", name, node.component));
        }
        // Checked for the same reason `textOf()` checks: an element of some other domain carries no
        // text, so taking it silently would put an empty name in a state key and surface as the
        // schema refusing the package - a confusing report of a bypassed gate rather than a clear one.
        switch (element->kind) {
            case ast::ValueKind::String:
            case ast::ValueKind::TextKey:
            case ast::ValueKind::ImageRef:
            case ast::ValueKind::IconRef:
            case ast::ValueKind::ScreenRef:
            case ast::ValueKind::ColorToken:
            case ast::ValueKind::Identifier:
                names.push_back(element->text);
                break;
            default:
                throw std::logic_error(
                    std::format("field '{}' on {} lists a value that is not a name: semantic analysis is a required gate", name, node.component));
        }
    }
    return names;
}

/**
 * @brief The code points a `TextInput`'s `charset:` name stands for (#297).
 *
 * Resolved here rather than carried as a name, which is the whole of what #297 changes: a device
 * handed a name has nothing to compare a character against, while a device handed the ranges needs
 * no table shipped beside the screen.
 *
 * An unresolvable name **throws**, as every other bypassed gate in this file does. The budget stage
 * refuses one with `MEDUI-E053` - "'{}' is not in the governed dynamic-text table, so what '{}' can
 * produce is not bounded" - and a screen carrying a `TextInput` always reaches that stage, because
 * `needsTextBudget()` includes the component. So a name arriving here unresolved means the compile
 * ran without its gates, and the one thing this must not do is quietly emit an empty set: that is a
 * node whose narrowing is silently gone, which is the state before #297 rather than a diagnostic.
 */
[[nodiscard]] std::span<const mdux::font::CharsetRange>
resolveCharset(std::string_view declared, std::span<const DynamicTextRule> charsets, std::string_view nodeId) {
    if (declared.empty()) {
        return {};
    }
    const auto found = std::ranges::find(charsets, declared, &DynamicTextRule::name);
    if (found == charsets.end()) {
        throw std::logic_error(
            std::format("'{}' names charset '{}', which the dynamic-text table does not define: the text-budget stage is a required gate", nodeId, declared));
    }
    return found->produces;
}

/**
 * @brief The typed payload for one resolved node.
 *
 * The mapping from a dictionary field to a spec member is the whole content of this function, and
 * it is spelled once here rather than being derivable: `text` on a `Label` and `label` on a
 * `Button` are both a `textKey`, while `source` means a data stream on one component and an image
 * package on another. A table keyed by field name could not express that.
 */
[[nodiscard]] ms::NodePayload payloadFor(const ResolvedNode&                          resolved,
                                         ScreenDocument&                              document,
                                         std::span<const DynamicTextRule>             charsets,
                                         std::span<const mdux::icon::Symbol>          symbols,
                                         std::span<const mdux::tools::unitbake::Unit> units,
                                         std::span<const std::string_view>            fontRoles,
                                         std::int32_t                                 surfaceHeight,
                                         const mdux::font::FontPackage*               labelFont,
                                         std::span<const NumericTemplateRule>         numericTemplates,
                                         std::span<const ResolvedKeyboard>            keyboards,
                                         std::span<const ResolvedDates>               dates,
                                         std::span<const ResolvedPatient>             patients,
                                         std::optional<std::uint32_t>                 pixelPitchMicrometres,
                                         std::span<const mdux::text::TextPackage>     texts) {
    const ast::Node& source = resolved.source;
    const auto       name   = [&](std::string_view field) {
        return document.intern(textOf(source, field));
    };
    // Semantic analysis has already refused any spelling outside the set with MEDUI-E034, so a
    // failure here would mean the two disagree. `Unspecified` then reaches `validate()`, which
    // refuses it - a loud stop rather than a screen carrying a member it was not given.
    const auto clockFormat = [&](std::string_view field) {
        return ms::clockFormatFromWire(textOf(source, field)).value_or(ms::ClockFormat::Unspecified);
    };
    const auto systemEvent = [&](std::string_view field) {
        return ms::systemEventFromWire(textOf(source, field)).value_or(ms::SystemEvent::Unspecified);
    };

    // The sheet position of the role the node authored; 0, the Body font, when it names none. Compile
    // has already refused a role the sheet does not hold (MDUX-X008).
    const auto fontIndex = [&]() -> std::uint8_t {
        const std::string_view role = textOf(source, "typography");
        for (std::size_t index = 0; index < fontRoles.size(); ++index) {
            if (fontRoles[index] == role) {
                return static_cast<std::uint8_t>(index);
            }
        }
        return 0;
    };

    // The only synthetic node the solver produces, and the only way a Panel is ever compiled: an
    // author cannot write one, because `Panel` is not in the component dictionary.
    if (resolved.component == "Panel") {
        return ms::PanelSpec{.colorToken = name("background")};
    }
    if (resolved.component == "Label") {
        return ms::LabelSpec{.textKey = name("text"), .colorToken = name("color"), .fontIndex = fontIndex()};
    }
    if (resolved.component == "Clock") {
        return ms::ClockSpec{.format = clockFormat("format"), .fontIndex = fontIndex()};
    }
    if (const auto kind = ms::durationKindFromWire(resolved.component); kind.has_value()) {
        return ms::DurationSpec{.requirement = name("requirement"),
                                .source      = name("source"),
                                .colorToken  = name("color"),
                                .kind        = *kind,
                                .format      = ms::durationFormatFromWire(textOf(source, "format")).value_or(ms::DurationFormat::Unspecified)};
    }
    if (resolved.component == "Message") {
        return ms::MessageSpec{.textKey = name("text"), .source = name("source"), .colorToken = name("color"), .requirement = name("requirement")};
    }
    if (resolved.component == "Image") {
        return ms::ImageSpec{.source = name("source")};
    }
    if (resolved.component == "RegionSelector") {
        const ast::Field* const written = fieldFor(source, "regions");
        if (written == nullptr || written->value == nullptr) {
            throw std::logic_error(std::format("RegionSelector '{}' reached lowering without regions: semantic analysis is a required gate", resolved.id));
        }
        std::vector<ms::RegionHit> regions;
        for (const std::shared_ptr<ast::Value>& region : written->value->list) {
            if (region == nullptr || region->list.size() != 6) {
                throw std::logic_error(std::format("RegionSelector '{}' holds a region that is not six values", resolved.id));
            }
            const auto pixels = [&region](std::size_t member) {
                return static_cast<std::int32_t>(region->list[member]->size.pixels);
            };
            regions.push_back({.textKey     = document.intern(region->list[0]->text),
                               .x           = pixels(1),
                               .y           = pixels(2),
                               .width       = pixels(3),
                               .height      = pixels(4),
                               .requirement = document.intern(region->list[5]->text)});
        }
        return ms::RegionSelectorSpec{.image       = name("image"),
                                      .source      = name("source"),
                                      .requirement = name("requirement"),
                                      .regions     = document.internRegions(regions)};
    }
    if (resolved.component == "VulkanViewport") {
        return ms::VulkanViewportSpec{.streamSource = name("stream_source")};
    }
    if (resolved.component == "SweepWaveform") {
        auto geometry = sweepGeometry(resolved, pixelPitchMicrometres, units);
        if (!geometry.has_value()) {
            throw std::logic_error(
                std::format("waveform '{}' reached lowering incomplete: semantic analysis and the recipe checks are required gates", resolved.id));
        }
        geometry->requirement   = name("requirement");
        geometry->streamSources = document.internList(listOf(source, "stream_sources"));
        geometry->labelKeys     = document.internList(listOf(source, "labels"));
        geometry->colorTokens   = document.internList(listOf(source, "colors"));
        // The geometry's unit text views the recipe's table, which the document does not keep.
        geometry->unitId = document.intern(geometry->unitId);
        geometry->unit   = document.intern(geometry->unit);
        return *geometry;
    }
    if (resolved.component == "SignalTrace") {
        return ms::SignalTraceSpec{.streamSource = name("stream_source"), .colorToken = name("color")};
    }
    // Absent or `None` is no repeat; semantic analysis has already required both durations otherwise.
    const auto repeatOf = [&source]() -> ms::HoldRepeat {
        const ast::Field* repeat = fieldFor(source, "repeat");
        if (repeat == nullptr || repeat->value == nullptr || repeat->value->text != "Repeat") {
            return {};
        }
        const auto milliseconds = [&source](std::string_view field) {
            const ast::Field* found  = fieldFor(source, field);
            const auto        length = found != nullptr && found->value != nullptr ? ast::durationMs(*found->value) : std::nullopt;
            if (!length.has_value()) {
                throw std::logic_error(std::format("{} repeats without '{}': semantic analysis is a required gate", source.component, field));
            }
            return static_cast<std::uint32_t>(*length);
        };
        return ms::HoldRepeat{.delayMs = milliseconds("repeat_delay"), .intervalMs = milliseconds("repeat_interval")};
    };
    // `screen("ID")` is `Show`; a bare identifier names one of the other actions (semantic analysis checked it).
    const auto navigationOf = [&source, &document]() -> ms::NavigationSpec {
        const ast::Field* navigate = fieldFor(source, "navigate");
        if (navigate == nullptr || navigate->value == nullptr) {
            return {};
        }
        ms::NavigationSpec navigation;
        if (navigate->value->kind == ast::ValueKind::ScreenRef) {
            navigation.action = ms::NavigationAction::Show;
            navigation.target = document.internTarget(navigate->value->text);
        } else {
            navigation.action = ms::navigationActionFromWire(navigate->value->text).value_or(ms::NavigationAction::Unspecified);
        }
        navigation.transition = motionOf(document, source).first;
        return navigation;
    };
    if (resolved.component == "Button") {
        return ms::ButtonSpec{.labelKey    = name("label"),
                              .colorToken  = name("color"),
                              .source      = name("source"),
                              .requirement = name("requirement"),
                              .repeat      = repeatOf(),
                              .navigation  = navigationOf()};
    }
    if (resolved.component == "IconButton") {
        const std::string_view    id        = name("icon");
        const auto                placement = ms::labelPlacementFromWire(textOf(source, "label_placement")).value_or(ms::LabelPlacement::Unspecified);
        const ms::NodeRect        bounds{.x      = static_cast<std::int32_t>(resolved.bounds.x),
                                         .y      = static_cast<std::int32_t>(resolved.bounds.y),
                                         .width  = static_cast<std::int32_t>(resolved.bounds.width),
                                         .height = static_cast<std::int32_t>(resolved.bounds.height)};
        const mdux::icon::Symbol* symbol = iconButtonSymbol(symbols, id, bounds, placement);
        // The compiler refuses an unknown id (MEDUI-E035) and a symbol no size of which fits (MDUX-X004) first.
        if (symbol == nullptr) {
            throw std::logic_error(std::format("'{}' names no symbol '{}' that fits: symbol resolution is a required gate", resolved.id, id));
        }
        return ms::IconButtonSpec{.labelKey    = name("label"),
                                  .colorToken  = name("color"),
                                  .source      = name("source"),
                                  .requirement = name("requirement"),
                                  .placement   = placement,
                                  .iconId      = id,
                                  .directional = symbol->directional,
                                  .iconWidth   = static_cast<std::uint16_t>(symbol->width),
                                  .iconHeight  = static_cast<std::uint16_t>(symbol->height),
                                  .rects       = document.internIconRects(symbol->rects),
                                  .repeat      = repeatOf(),
                                  .navigation  = navigationOf()};
    }
    if (resolved.component == "Card") {
        const std::string_view stroke = textOf(source, "border");
        return ms::CardSpec{.titleKey   = name("title"),
                            .colorToken = name("background"),
                            .stroke     = static_cast<std::uint8_t>(stroke.empty() ? 0 : ms::resolveStrokeToken(stroke).value_or(0))};
    }
    if (resolved.component == "Drawer") {
        return ms::DrawerSpec{.edge        = ms::drawerEdgeFromWire(textOf(source, "edge")).value_or(ms::DrawerEdge::Unspecified),
                              .source      = name("source"),
                              .requirement = name("requirement"),
                              .transition  = motionOf(document, source).first};
    }
    if (resolved.component == "Toast") {
        const auto length = [&](std::string_view field) {
            const ast::Field* found = fieldFor(source, field);
            return found != nullptr && found->value != nullptr ? ast::durationMs(*found->value).value_or(0) : 0;
        };
        ms::TransitionSpec fade{};
        if (const auto kind = ms::transitionKindFromWire(textOf(source, "transition")); kind.has_value()) {
            fade = {.kind       = *kind,
                    .durationMs = static_cast<std::uint16_t>(length("fade_duration")),
                    .easing     = ms::easingFromWire(textOf(source, "easing")).value_or(ms::Easing::Unspecified)};
        }
        return ms::ToastSpec{.messageKeys = document.internList(listOf(source, "messages")),
                             .source      = name("source"),
                             .durationMs  = static_cast<std::uint32_t>(length("duration")),
                             .queue       = static_cast<std::uint8_t>(numberOf(source, "queue")),
                             .fade        = fade};
    }
    if (resolved.component == "Menu") {
        const std::vector<std::string> items = listOf(source, "items");
        // Role variants name their destinations by stem (#550, ADR-085): each target is that stem's variant for this role.
        const auto menuTargets = [&] {
            std::vector<std::string> targets = listOf(source, "targets");
            for (std::string& target : targets) {
                target = std::string{document.internTarget(target)};
            }
            return targets;
        };
        return ms::MenuSpec{.itemKeys    = document.internList(items),
                            .targets     = document.internList(menuTargets()),
                            .rows        = static_cast<std::uint8_t>(std::min<std::size_t>(
                                ms::menuRows(items.size(), static_cast<std::int32_t>(resolved.bounds.height)), ms::maxMenuItems)),
                            .requirement = name("requirement")};
    }
    if (const auto kind = ms::pagedKindFromWire(resolved.component); kind.has_value()) {
        const bool titled = ms::pagedTitled(*kind);
        return ms::PagedSpec{.kind        = *kind,
                             .tabKeys     = titled ? document.internList(listOf(source, *kind == ms::PagedKind::Wizard ? "steps" : "tabs"))
                                                   : std::span<const std::string_view>{},
                             .pages       = static_cast<std::uint8_t>(titled ? 0 : numberOf(source, "pages")),
                             .source      = name("source"),
                             .requirement = name("requirement"),
                             .transition  = motionOf(document, source).first};
    }
    if (const auto kind = ms::dialogKindFromWire(resolved.component); kind.has_value()) {
        return ms::DialogSpec{.kind        = *kind,
                              .buttons     = ms::dialogButtonsFromWire(textOf(source, "buttons")).value_or(ms::DialogButtons::Unspecified),
                              .titleKey    = name("title"),
                              .textKey     = *kind == ms::DialogKind::MessageBox ? name("text") : std::string_view{},
                              .source      = name("source"),
                              .requirement = name("requirement")};
    }
    if (const auto kind = ms::alarmKindFromWire(resolved.component); kind.has_value()) {
        return ms::AlarmSpec{.kind        = *kind,
                             .requirement = name("requirement"),
                             .source      = name("source"),
                             .messageKeys = document.internList(listOf(source, "messages")),
                             .maxRows     = static_cast<std::uint8_t>(*kind == ms::AlarmKind::Banner ? 1 : numberOf(source, "max_rows"))};
    }
    if (resolved.component == "ButtonGroup") {
        return ms::ButtonGroupSpec{.colorToken  = name("color"),
                                   .source      = name("source"),
                                   .requirement = name("requirement"),
                                   .columns     = static_cast<std::uint8_t>(numberOf(source, "columns")),
                                   .keys        = document.internList(listOf(source, "labels"))};
    }
    if (resolved.component == "CriticalButton") {
        return ms::CriticalButtonSpec{.requirement = name("requirement"),
                                      .labelKey    = name("label"),
                                      .colorToken  = name("color"),
                                      .onPress     = systemEvent("on_press")};
    }
    if (resolved.component == "LimitEditor") {
        const auto quantity = [&](std::string_view field) {
            const ast::Field* found = fieldFor(source, field);
            const auto        read  = found != nullptr && found->value != nullptr ? ast::quantityOf(*found->value) : std::nullopt;
            if (!read.has_value()) {
                throw std::logic_error(std::format("field '{}' on {} does not hold a quantity: semantic analysis is a required gate", field, source.component));
            }
            return *read;
        };
        const std::string_view unitId = textOf(source, "unit");
        const auto             unit   = std::ranges::find(units, unitId, &mdux::tools::unitbake::Unit::id);
        if (unit == units.end()) {
            throw std::logic_error(std::format("unit '{}' of '{}' is not in the table: resolution is a required gate", unitId, resolved.id));
        }
        const ast::Quantity minimum = quantity("min");
        const ast::Quantity maximum = quantity("max");
        return ms::LimitSpec{.requirement    = name("requirement"),
                             .lowSource      = name("low_source"),
                             .highSource     = name("high_source"),
                             .colorToken     = name("color"),
                             .minimum        = minimum.value,
                             .maximum        = maximum.value,
                             .step           = quantity("step").value,
                             .fractionDigits = minimum.fractionDigits,
                             .unitId         = document.intern(unit->id),
                             .pattern        = document.intern(ast::rangePattern(minimum.value, maximum.value, minimum.fractionDigits, unit->symbol))};
    }
    if (resolved.component == "QuantityInput") {
        const std::string_view templateId = name("template");
        const auto             rule       = std::ranges::find(numericTemplates, templateId, &NumericTemplateRule::name);
        const std::string_view unitId     = textOf(source, "unit");
        const auto             unit       = std::ranges::find(units, unitId, &mdux::tools::unitbake::Unit::id);
        if (rule == numericTemplates.end() || unit == units.end()) {
            throw std::logic_error(std::format("'{}' names a template or a unit nothing holds: resolution is a required gate", resolved.id));
        }
        const auto limit = [&](std::string_view field) -> std::optional<ast::Quantity> {
            const ast::Field* found = fieldFor(source, field);
            return found != nullptr && found->value != nullptr ? ast::quantityOf(*found->value) : std::nullopt;
        };
        const auto least = limit("hard_min");
        const auto most  = limit("hard_max");
        const auto soft  = limit("soft_min");
        const auto top   = limit("soft_max");
        if (!least.has_value() || !most.has_value()) {
            throw std::logic_error(std::format("'{}' has no hard range: semantic analysis is a required gate", resolved.id));
        }
        return ms::QuantitySpec{.requirement    = name("requirement"),
                                .source         = name("source"),
                                .templateId     = templateId,
                                .pattern        = document.intern(rule->rendering),
                                .unitId         = document.intern(unit->id),
                                .unit           = document.intern(unit->symbol),
                                .confirm        = ms::quantityConfirmFromWire(textOf(source, "confirm")).value_or(ms::QuantityConfirm::Unspecified),
                                .fractionDigits = least->fractionDigits,
                                .hasSoftMin     = soft.has_value(),
                                .hasSoftMax     = top.has_value(),
                                .hardMin        = least->value,
                                .hardMax        = most->value,
                                .softMin        = soft.value_or(ast::Quantity{}).value,
                                .softMax        = top.value_or(ast::Quantity{}).value};
    }
    if (resolved.component == "ScreenLock") {
        const ast::Field* hold = fieldFor(source, "hold");
        return ms::ScreenLockSpec{
            .requirement = name("requirement"),
            .source      = name("source"),
            .labelKey    = name("label"),
            .mode        = ms::lockModeFromWire(textOf(source, "mode")).value_or(ms::LockMode::Unspecified),
            .unlock      = ms::unlockGestureFromWire(textOf(source, "unlock")).value_or(ms::UnlockGesture::Unspecified),
            .holdMs      = hold != nullptr && hold->value != nullptr ? static_cast<std::uint32_t>(ast::durationMs(*hold->value).value_or(0)) : 0U};
    }
    if (resolved.component == "ConfirmAction") {
        const auto length = [&](std::string_view field) {
            const ast::Field* found = fieldFor(source, field);
            return found != nullptr && found->value != nullptr ? static_cast<std::uint32_t>(ast::durationMs(*found->value).value_or(0)) : 0U;
        };
        return ms::ConfirmSpec{.requirement     = name("requirement"),
                               .labelKey        = name("label"),
                               .confirmLabelKey = name("confirm_label"),
                               .colorToken      = name("color"),
                               .onPress         = systemEvent("on_press"),
                               .mode            = ms::confirmModeFromWire(textOf(source, "mode")).value_or(ms::ConfirmMode::Unspecified),
                               .holdMs          = length("hold"),
                               .timeoutMs       = length("timeout")};
    }
    if (resolved.component == "ParameterTile") {
        const std::string_view templateId = name("template");
        std::string_view       symbol;
        std::string_view       pattern;
        if (const auto rule = std::ranges::find(numericTemplates, templateId, &NumericTemplateRule::name); rule != numericTemplates.end()) {
            pattern = document.intern(rule->rendering);
            if (const auto unit = std::ranges::find(units, rule->unit, &mdux::tools::unitbake::Unit::id); unit != units.end()) {
                symbol = document.intern(unit->symbol);
            }
        }
        if (symbol.empty()) {
            throw std::logic_error(std::format("'{}' has a template without a unit: unit resolution is a required gate", resolved.id));
        }
        return ms::ParameterTileSpec{.requirement  = name("requirement"),
                                     .labelKey     = name("label"),
                                     .templateId   = templateId,
                                     .source       = name("source"),
                                     .limitsSource = name("limits_source"),
                                     .colorToken   = name("color"),
                                     .fontIndex    = fontIndex(),
                                     .unit         = symbol,
                                     .pattern      = pattern};
    }
    if (resolved.component == "NumericDisplay") {
        const std::string_view templateId = name("template");
        std::string_view       symbol;
        std::string_view       pattern;
        if (const auto rule = std::ranges::find(numericTemplates, templateId, &NumericTemplateRule::name); rule != numericTemplates.end()) {
            pattern = document.intern(rule->rendering);
            if (!rule->unit.empty()) {
                const auto unit = std::ranges::find(units, rule->unit, &mdux::tools::unitbake::Unit::id);
                if (unit == units.end()) {
                    throw std::logic_error(std::format("'{}' names no unit '{}': template resolution is a required gate", resolved.id, rule->unit));
                }
                symbol = document.intern(unit->symbol);
            }
        }
        return ms::NumericDisplaySpec{.requirement = name("requirement"),
                                      .templateId  = templateId,
                                      .source      = name("source"),
                                      .colorToken  = name("color"),
                                      .fontIndex   = fontIndex(),
                                      .unit        = symbol,
                                      .pattern     = pattern};
    }
    if (resolved.component == "StatusIndicator") {
        return ms::StatusIndicatorSpec{.requirement = name("requirement"),
                                       .source      = name("source"),
                                       .stateKeys   = document.internList(listOf(source, "states")),
                                       .colorTokens = document.internList(listOf(source, "colors"))};
    }
    if (resolved.component == "DeviceStatus") {
        const ms::NodeRect bounds{.x      = static_cast<std::int32_t>(resolved.bounds.x),
                                  .y      = static_cast<std::int32_t>(resolved.bounds.y),
                                  .width  = static_cast<std::int32_t>(resolved.bounds.width),
                                  .height = static_cast<std::int32_t>(resolved.bounds.height)};
        std::vector<ms::DeviceStatusSymbol> chosen;
        for (const std::string& id : listOf(source, "icons")) {
            const mdux::icon::Symbol* symbol = iconButtonSymbol(symbols, id, bounds, ms::LabelPlacement::End);
            // The compiler refuses an unknown id (MEDUI-E035) and a symbol no size of which fits (MDUX-X004) first.
            if (symbol == nullptr) {
                throw std::logic_error(std::format("'{}' names no symbol '{}' that fits: symbol resolution is a required gate", resolved.id, id));
            }
            chosen.push_back({.iconId      = document.intern(id),
                              .directional = symbol->directional,
                              .width       = static_cast<std::uint16_t>(symbol->width),
                              .height      = static_cast<std::uint16_t>(symbol->height),
                              .rects       = document.internIconRects(symbol->rects)});
        }
        return ms::DeviceStatusSpec{.requirement = name("requirement"),
                                    .source      = name("source"),
                                    .kind        = ms::deviceStatusKindFromWire(textOf(source, "kind")).value_or(ms::DeviceStatusKind::Unspecified),
                                    .stateKeys   = document.internList(listOf(source, "states")),
                                    .symbols     = document.internDeviceSymbols(chosen),
                                    .colorTokens = document.internList(listOf(source, "colors"))};
    }
    if (resolved.component == "PatientBanner") {
        const auto held = std::ranges::find(patients, resolved.id, &ResolvedPatient::nodeId);
        if (held == patients.end()) {
            throw std::logic_error(std::format("PatientBanner '{}' reached packaging without its column layout", resolved.id));
        }
        std::vector<ms::PatientColumn> columns;
        for (const ResolvedPatientColumn& column : held->columns) {
            columns.push_back({.field         = column.field,
                               .cells         = column.cells,
                               .x             = column.x,
                               .width         = column.width,
                               .gridWidth     = column.gridWidth,
                               .charsetRanges = document.internRanges(column.charset.empty()
                                                                          ? std::vector<mdux::font::CharsetRange>{}
                                                                          : resolveCharset(column.charset, charsets, resolved.id))});
        }
        return ms::PatientBannerSpec{.requirement = name("requirement"),
                                     .source      = name("source"),
                                     .columns     = document.internPatientColumns(columns),
                                     .statusX     = held->statusX,
                                     .statusWidth = held->statusWidth};
    }
    if (const auto kind = ms::dateTimeKindFromWire(resolved.component); kind.has_value()) {
        const auto held = std::ranges::find(dates, resolved.id, &ResolvedDates::nodeId);
        if (held == dates.end()) {
            throw std::logic_error(std::format("{} '{}' reached packaging without its calendar conventions", resolved.component, resolved.id));
        }
        std::vector<ms::DateLocale> locales;
        for (const ResolvedDateLocale& locale : held->locales) {
            locales.push_back({.locale = document.intern(locale.locale), .firstWeekday = locale.firstWeekday, .order = locale.order});
        }
        const auto date = [&source](std::string_view field) {
            return ms::dateFromWire(textOf(source, field)).value_or(ms::CivilDate{});
        };
        std::uint8_t step = 0;
        if (*kind == ms::DateTimeKind::TimePicker) {
            const ast::Field* written = fieldFor(source, "step");
            const auto        length  = written != nullptr && written->value != nullptr ? ast::durationMs(*written->value) : std::nullopt;
            step                      = length.has_value() ? static_cast<std::uint8_t>(*length / 60'000) : std::uint8_t{1};
        }
        return ms::DateTimeSpec{.kind        = *kind,
                                .requirement = name("requirement"),
                                .source      = name("source"),
                                .colorToken  = name("color"),
                                .format      = *kind == ms::DateTimeKind::Calendar ? ms::ClockFormat::Unspecified : clockFormat("format"),
                                .minDate     = date("min_date"),
                                .maxDate     = date("max_date"),
                                .stepMinutes = step,
                                .locales     = document.internDateLocales(locales)};
    }
    if (resolved.component == "Keyboard" || resolved.component == "NumericKeypad") {
        const auto keyboard = std::ranges::find(keyboards, resolved.id, &ResolvedKeyboard::nodeId);
        if (keyboard == keyboards.end()) {
            throw std::logic_error(std::format("{} '{}' reached packaging without its keys", resolved.component, resolved.id));
        }
        std::vector<ms::KeyboardLocale> locales;
        for (const ResolvedKeys& keys : keyboard->locales) {
            locales.push_back({.locale     = document.intern(keys.locale),
                               .rowLengths = document.internRowLengths(keys.rowLengths),
                               .keys       = document.internKeys(keys.keys)});
        }
        return ms::KeyboardSpec{.target  = document.intern(keyboard->target),
                                .layout  = document.intern(keyboard->layout),
                                .kind    = keyboard->kind,
                                .locales = document.internKeyboardLocales(locales)};
    }
    if (resolved.component == "TextInput" || resolved.component == "TextArea") {
        const std::string_view declared = name("charset");
        const bool             area     = resolved.component == "TextArea";
        return ms::TextInputSpec{.source        = name("source"),
                                 .colorToken    = name("color"),
                                 .maxLength     = numberOf(source, "max_length"),
                                 .charset       = declared,
                                 .requirement   = name("requirement"),
                                 .charsetRanges = document.internRanges(resolveCharset(declared, charsets, resolved.id)),
                                 .lines         = area ? numberOf(source, "max_lines") : 0,
                                 .masked        = !area && textOf(source, "mask") == "Masked"};
    }
    if (resolved.component == "Paragraph") {
        return ms::ParagraphSpec{.textKey     = name("text"),
                                 .colorToken  = name("color"),
                                 .maxLines    = numberOf(source, "max_lines"),
                                 .overflow    = ms::textOverflowFromWire(textOf(source, "overflow")).value_or(ms::TextOverflow::Unspecified),
                                 .requirement = name("requirement")};
    }
    if (resolved.component == "Divider") {
        // The default is resolved here, so a compiled screen always states the axis.
        const std::string_view written = name("orientation");
        return ms::DividerSpec{.colorToken  = name("color"),
                               .orientation = written.empty() ? ms::Orientation::Horizontal
                                                              : ms::orientationFromWire(written).value_or(ms::Orientation::Unspecified),
                               .requirement = name("requirement")};
    }
    if (const auto kind = ms::markKindFromWire(resolved.component); kind.has_value()) {
        const bool             qr      = *kind == ms::MarkKind::QrCode;
        const std::string_view payload = name("payload");
        const std::string_view member  = textOf(source, qr ? "error_correction" : "symbology");
        const auto             encoded = encodeMark(*kind, payload, member);
        // The compiler refuses what cannot be encoded or does not fit (MDUX-X014) first.
        if (!encoded.has_value()) {
            throw std::logic_error(std::format("'{}' cannot be encoded: mark encoding is a required gate", resolved.id));
        }
        return ms::MarkSpec{.kind         = *kind,
                            .correction   = qr ? ms::qrCorrectionFromWire(member).value_or(ms::QrCorrection::Unspecified) : ms::QrCorrection::Unspecified,
                            .symbology    = qr ? ms::Symbology::Unspecified : ms::symbologyFromWire(member).value_or(ms::Symbology::Unspecified),
                            .payload      = payload,
                            .columns      = encoded->columns,
                            .rows         = encoded->rows,
                            .modulePixels = static_cast<std::uint16_t>(ms::markModulePixels(
                                *kind,
                                encoded->columns,
                                encoded->rows,
                                {.x      = 0,
                                 .y      = 0,
                                 .width  = static_cast<std::int32_t>(resolved.bounds.width),
                                 .height = static_cast<std::int32_t>(resolved.bounds.height)})),
                            .modules      = document.internIconRects(encoded->modules),
                            .requirement  = name("requirement")};
    }
    if (resolved.component == "Icon") {
        const std::string_view id    = name("icon");
        const auto             found = std::ranges::find_if(symbols, [&](const mdux::icon::Symbol& symbol) {
            return symbol.id == id && symbol.width == resolved.bounds.width && symbol.height == resolved.bounds.height;
        });
        // The compiler refuses an unknown id (MEDUI-E035) and an unbaked size (MDUX-X004) first.
        if (found == symbols.end()) {
            throw std::logic_error(std::format("'{}' names no symbol '{}' of its size: symbol resolution is a required gate", resolved.id, id));
        }
        return ms::IconSpec{.iconId      = id,
                            .colorToken  = name("color"),
                            .directional = found->directional,
                            .rects       = document.internIconRects(found->rects),
                            .requirement = name("requirement")};
    }
    if (const auto kind = ms::choiceKindFromWire(resolved.component); kind.has_value()) {
        ms::Orientation orientation = ms::Orientation::Unspecified;
        if (*kind == ms::ChoiceKind::RadioGroup) {
            // The default is resolved here, so a compiled screen always states the axis: a radio group
            // runs down its node unless it says otherwise.
            const std::string_view written = name("orientation");
            orientation = written.empty() ? ms::Orientation::Vertical : ms::orientationFromWire(written).value_or(ms::Orientation::Unspecified);
        }
        std::vector<std::string> keys;
        if (*kind == ms::ChoiceKind::Switch) {
            keys = listOf(source, "states");
        } else if (*kind == ms::ChoiceKind::Checklist) {
            keys = listOf(source, "items");
        } else if (ms::isExclusive(*kind)) {
            keys = listOf(source, "options");
        } else {
            keys.push_back(std::string{textOf(source, "label")});
        }
        return ms::ChoiceSpec{.kind        = *kind,
                              .requirement = name("requirement"),
                              .source      = name("source"),
                              .colorToken  = name("color"),
                              .orientation = orientation,
                              .keys        = document.internList(keys)};
    }
    if (const auto kind = ms::selectionKindFromWire(resolved.component); kind.has_value()) {
        const auto keys = listOf(source, "options");
        const auto rows = static_cast<std::uint8_t>(numberOf(source, "visible_rows"));
        // The mode is an `OptionList`'s to choose; the other two take one entry by what they are.
        const ms::SelectionMode mode = *kind == ms::SelectionKind::OptionList
                                           ? ms::selectionModeFromWire(textOf(source, "selection")).value_or(ms::SelectionMode::Unspecified)
                                           : ms::SelectionMode::Single;
        ms::NodeRect            popup{};
        if (*kind == ms::SelectionKind::Dropdown) {
            const ms::NodeRect bounds{.x      = static_cast<std::int32_t>(resolved.bounds.x),
                                      .y      = static_cast<std::int32_t>(resolved.bounds.y),
                                      .width  = static_cast<std::int32_t>(resolved.bounds.width),
                                      .height = static_cast<std::int32_t>(resolved.bounds.height)};
            const auto         placed = ms::dropdownPopup(bounds, keys.size(), rows, surfaceHeight);
            if (!placed.has_value()) {
                throw std::logic_error(std::format("'{}' has no room for its list: the popup check is a required gate", resolved.id));
            }
            popup = *placed;
        }
        const auto [transition, asked] = motionOf(document, source);
        return ms::SelectionSpec{.kind        = *kind,
                                 .requirement = name("requirement"),
                                 .source      = name("source"),
                                 .colorToken  = name("color"),
                                 .mode        = mode,
                                 .maxSelected = mode == ms::SelectionMode::Multiple ? static_cast<std::uint8_t>(numberOf(source, "max_selected"))
                                                                                    : std::uint8_t{0},
                                 .visibleRows = rows,
                                 .popup       = popup,
                                 .keys        = document.internList(keys),
                                 .transition  = transition,
                                 .animationRequirement = asked};
    }
    if (resolved.component == "ActivityIndicator") {
        const ast::Field* period = fieldFor(source, "period");
        const auto        length = period != nullptr && period->value != nullptr ? ast::durationMs(*period->value) : std::nullopt;
        return ms::ActivityIndicatorSpec{.requirement          = name("requirement"),
                                         .colorToken           = name("color"),
                                         .periodMs             = static_cast<std::uint16_t>(length.value_or(0)),
                                         .animationRequirement = motionOf(document, source).second};
    }
    if (const auto kind = ms::scalarKindFromWire(resolved.component); kind.has_value() || resolved.component == "Scale") {
        const auto quantity = [&](std::string_view field) {
            const ast::Field* found = fieldFor(source, field);
            const auto        read  = found != nullptr && found->value != nullptr ? ast::quantityOf(*found->value) : std::nullopt;
            if (!read.has_value()) {
                throw std::logic_error(std::format("field '{}' on {} does not hold a quantity: semantic analysis is a required gate", field, source.component));
            }
            return *read;
        };
        // Written in any order; compiled ascending, which is what the schema holds them to.
        std::vector<ms::ScaleZone> zones;
        if (const ast::Field* written = fieldFor(source, "zones"); written != nullptr && written->value != nullptr) {
            for (const auto& zone : written->value->list) {
                zones.push_back({.low        = ast::quantityOf(*zone->list[0]).value_or(ast::Quantity{}).value,
                                 .high       = ast::quantityOf(*zone->list[1]).value_or(ast::Quantity{}).value,
                                 .colorToken = document.intern(zone->list[2]->text)});
            }
            std::ranges::sort(zones, {}, &ms::ScaleZone::low);
        }
        const ast::Quantity    minimum     = quantity("min");
        const ast::Quantity    maximum     = quantity("max");
        const std::string_view orientation = textOf(source, "orientation");
        // The default is resolved here, so a compiled indicator always states its axis.
        const ms::Orientation axis = orientation.empty() ? ms::Orientation::Horizontal : ms::orientationFromWire(orientation).value_or(ms::Orientation::Unspecified);
        const auto            degrees = [&](std::string_view field) {
            return static_cast<std::int32_t>(numberOf(source, field));
        };
        if (kind.has_value()) {
            const bool arc = *kind == ms::ScalarKind::ArcGauge;
            return ms::ScalarSpec{.kind           = *kind,
                                  .requirement    = name("requirement"),
                                  .source         = name("source"),
                                  .colorToken     = name("color"),
                                  .orientation    = arc ? ms::Orientation::Unspecified : axis,
                                  .minimum        = minimum.value,
                                  .maximum        = maximum.value,
                                  .fractionDigits = minimum.fractionDigits,
                                  .startAngle     = arc ? degrees("start_angle") : 0,
                                  .sweepAngle     = arc ? degrees("sweep_angle") : 0,
                                  .zones          = document.internZones(zones)};
        }
        const bool    radial = textOf(source, "shape") == "Radial";
        ms::ScaleSpec spec{.requirement    = name("requirement"),
                           .colorToken     = name("color"),
                           .shape          = radial ? ms::ScaleShape::Radial : ms::ScaleShape::Linear,
                           .labels         = ms::scaleLabelsFromWire(textOf(source, "labels")).value_or(ms::ScaleLabels::Unspecified),
                           .orientation    = radial ? ms::Orientation::Unspecified : axis,
                           .minimum        = minimum.value,
                           .maximum        = maximum.value,
                           .majorStep      = quantity("major_step").value,
                           .minorStep      = quantity("minor_step").value,
                           .fractionDigits = minimum.fractionDigits,
                           .startAngle     = radial ? degrees("start_angle") : 0,
                           .sweepAngle     = radial ? degrees("sweep_angle") : 0,
                           .zones          = document.internZones(zones)};
        const ms::NodeRect bounds{.x      = static_cast<std::int32_t>(resolved.bounds.x),
                                  .y      = static_cast<std::int32_t>(resolved.bounds.y),
                                  .width  = static_cast<std::int32_t>(resolved.bounds.width),
                                  .height = static_cast<std::int32_t>(resolved.bounds.height)};
        std::vector<ms::ScaleTick> ticks;
        for (std::size_t index = 0; index < ms::scaleTickCount(spec); ++index) {
            const ms::ScaleTickPlace place = ms::scaleTickPlace(spec, bounds, index);
            ms::ScaleTick            tick{.value = place.value, .x0 = place.x0, .y0 = place.y0, .x1 = place.x1, .y1 = place.y1, .major = place.major};
            if (spec.labels == ms::ScaleLabels::Major && place.major) {
                const ms::ScaleNumber number = ms::scaleNumber(place.value, spec.fractionDigits);
                const auto            extent = labelFont == nullptr ? std::nullopt : scaleLabelExtent(*labelFont, number.view());
                if (!extent.has_value()) {
                    throw std::logic_error(std::format("Scale '{}' reached lowering with a number no font measures: text budgets are a required gate", resolved.id));
                }
                tick.label   = ms::NodeRect{.x      = place.labelCentreX - *extent / 2,
                                            .y      = place.labelCentreY - ms::scaleLabelHeight / 2,
                                            .width  = *extent,
                                            .height = ms::scaleLabelHeight};
                tick.pattern = document.intern(number.view());
            }
            ticks.push_back(tick);
        }
        spec.ticks = document.internTicks(ticks);
        return spec;
    }
    if (const auto geometry = tableGeometry(resolved); geometry.has_value()) {
        std::vector<std::string> patterns;
        for (const std::string& id : listOf(source, "templates")) {
            const auto rule = std::ranges::find(numericTemplates, std::string_view{id}, &NumericTemplateRule::name);
            if (rule == numericTemplates.end()) {
                throw std::logic_error(std::format("table '{}' reached lowering with no template '{}': text budgets are a required gate", resolved.id, id));
            }
            patterns.emplace_back(rule->rendering);
        }
        const auto [transition, asked] = motionOf(document, source);
        return ms::TableSpec{.kind        = geometry->kind,
                             .requirement = name("requirement"),
                             .source      = name("source"),
                             .colorToken  = name("color"),
                             .maxRows     = geometry->maxRows,
                             .rowsPerPage = geometry->rowsPerPage,
                             .columnKeys  = document.internList(geometry->kind == ms::TableKind::Table ? listOf(source, "columns") : std::vector<std::string>{}),
                             .columnKinds = document.internCellKinds(geometry->kinds),
                             .textKeys    = document.internList(listOf(source, "texts")),
                             .stateKeys   = document.internList(listOf(source, "states")),
                             .templateIds      = document.internList(listOf(source, "templates")),
                             .templatePatterns = document.internList(patterns),
                             .transition       = transition,
                             .animationRequirement = asked};
    }
    TrendWidths trendWidth;
    if (ms::chartKindFromWire(resolved.component) == ms::ChartKind::TrendChart) {
        for (const mdux::text::TextPackage& text : texts) {
            if (labelFont == nullptr || !widenTrend(trendWidth, *labelFont, trendTimeFormat(resolved), text)) {
                throw std::logic_error(std::format("trend '{}' reached lowering with a time no locale writes: text budgets are a required gate", resolved.id));
            }
        }
    }
    if (const auto geometry = chartGeometry(resolved, trendWidth); geometry.has_value()) {
        ms::ChartSpec spec = *geometry;
        spec.requirement    = name("requirement");
        spec.source         = name("source");
        spec.axisColorToken = name("axis_color");
        const std::vector<std::string> colors =
            spec.kind == ms::ChartKind::ScatterChart ? std::vector<std::string>{std::string{textOf(source, "color")}} : listOf(source, "colors");
        spec.colorTokens  = document.internList(colors);
        spec.categoryKeys = document.internList(listOf(source, "categories"));
        spec.markerKeys   = document.internList(listOf(source, "markers"));
        const auto axis = [&](bool xAxis, std::int64_t count, std::uint8_t digits) {
            std::vector<ms::ChartTick> ticks;
            for (std::int64_t index = 0; count > 0 && index <= count; ++index) {
                const ms::ChartTickPlace place  = xAxis ? ms::chartXTickPlace(spec, index) : ms::chartYTickPlace(spec, index);
                const ms::ScaleNumber    number = ms::scaleNumber(place.value, digits);
                const auto               extent = labelFont == nullptr ? std::nullopt : scaleLabelExtent(*labelFont, number.view());
                if (!extent.has_value()) {
                    throw std::logic_error(std::format("chart '{}' reached lowering with a number no font measures: text budgets are a required gate", resolved.id));
                }
                ticks.push_back({.value    = place.value,
                                 .position = place.position,
                                 .label    = ms::NodeRect{.x      = place.labelCentreX - *extent / 2,
                                                          .y      = place.labelCentreY - ms::chartLabelHeight / 2,
                                                          .width  = *extent,
                                                          .height = ms::chartLabelHeight},
                                 .pattern  = document.intern(number.view())});
            }
            return document.internChartTicks(ticks);
        };
        spec.yTicks = axis(false, ms::chartYDivisions(spec), spec.yFractionDigits);
        if (spec.kind == ms::ChartKind::TrendChart) {
            // A time tick carries the box its label is centred in and no pattern: the device writes the time.
            std::vector<ms::ChartTick> ticks;
            const std::int64_t         count = ms::chartXDivisions(spec);
            for (std::int64_t index = 0; count > 0 && index <= count; ++index) {
                const ms::ChartTickPlace place = ms::chartXTickPlace(spec, index);
                ticks.push_back({.value    = place.value,
                                 .position = place.position,
                                 .label    = ms::NodeRect{.x      = place.labelCentreX - spec.labelWidth / 2,
                                                          .y      = place.labelCentreY - ms::chartLabelHeight / 2,
                                                          .width  = spec.labelWidth,
                                                          .height = ms::chartLabelHeight},
                                 .pattern  = {}});
            }
            spec.xTicks = document.internChartTicks(ticks);
        } else if (spec.kind != ms::ChartKind::BarChart) {
            spec.xTicks = axis(true, ms::chartXDivisions(spec), spec.xFractionDigits);
        }
        return spec;
    }
    if (const auto kind = ms::rangeKindFromWire(resolved.component); kind.has_value()) {
        const auto quantity = [&](std::string_view field) {
            const ast::Field* found = fieldFor(source, field);
            const auto        read  = found != nullptr && found->value != nullptr ? ast::quantityOf(*found->value) : std::nullopt;
            if (!read.has_value()) {
                throw std::logic_error(std::format("field '{}' on {} does not hold a quantity: semantic analysis is a required gate", field, source.component));
            }
            return *read;
        };
        const std::string_view unitId = textOf(source, "unit");
        const auto             unit   = std::ranges::find(units, unitId, &mdux::tools::unitbake::Unit::id);
        if (unit == units.end()) {
            throw std::logic_error(std::format("{} '{}' names a unit the table does not hold: semantic analysis is a required gate", source.component, resolved.id));
        }
        const ast::Quantity minimum = quantity("min");
        const ast::Quantity maximum = quantity("max");
        const bool          stepper = *kind == ms::RangeKind::Stepper;
        // The default is resolved here, so a compiled slider always states its axis.
        const std::string_view written = textOf(source, "orientation");
        const ms::Orientation  orientation =
            stepper ? ms::Orientation::Unspecified
                    : (written.empty() ? ms::Orientation::Horizontal : ms::orientationFromWire(written).value_or(ms::Orientation::Unspecified));
        const bool pair = *kind == ms::RangeKind::RangeSlider;
        return ms::RangeSpec{.kind           = *kind,
                             .requirement    = name("requirement"),
                             .source         = name(pair ? "low_source" : "source"),
                             .highSource     = pair ? name("high_source") : std::string_view{},
                             .colorToken     = name("color"),
                             .orientation    = orientation,
                             .wrap           = stepper ? ms::wrapPolicyFromWire(textOf(source, "wrap")).value_or(ms::WrapPolicy::Unspecified)
                                                       : ms::WrapPolicy::Unspecified,
                             .minimum        = minimum.value,
                             .maximum        = maximum.value,
                             .step           = quantity("step").value,
                             .fractionDigits = minimum.fractionDigits,
                             .unitId         = name("unit"),
                             .pattern        = document.intern(ast::rangePattern(minimum.value, maximum.value, minimum.fractionDigits, unit->symbol)),
                             .repeat         = repeatOf()};
    }
    // `Row` reaches here only if the solver stopped flattening: a Row contributes its children and
    // at most one synthetic background, never itself. Anything else is a component semantic
    // analysis would have refused.
    throw std::logic_error(std::format("no compiled payload for component '{}': semantic analysis is a required gate", resolved.component));
}

/// Narrows a solved coordinate to what the compiled schema carries.
///
/// The layout solver already refuses a surface wider than `std::int32_t` and every rectangle it
/// resolves lies inside that surface, so a value out of range here means layout was bypassed.
[[nodiscard]] std::int32_t narrow(std::int64_t value, std::string_view what) {
    if (value < std::numeric_limits<std::int32_t>::min() || value > std::numeric_limits<std::int32_t>::max()) {
        throw std::logic_error(std::format("{} is {}, which a compiled screen cannot carry: layout is a required gate", what, value));
    }
    return static_cast<std::int32_t>(value);
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

/// Inserts a member, turning the writer's `Result` into the exception a host tool may throw.
void put(json::Value& object, std::string key, json::Value value) {
    if (const auto inserted = object.set(std::move(key), std::move(value)); !inserted.has_value()) {
        throw std::logic_error(std::format("canonical JSON refused a member: {}", json::describe(inserted.error().code)));
    }
}

void putName(json::Value& object, std::string_view key, std::string_view value) {
    // An optional name the component did not declare is omitted rather than written empty, as
    // `goldens.json` omits an absent `textKey`. A required name is never empty in a validated
    // package, so this cannot drop one.
    if (value.empty()) {
        return;
    }
    put(object, std::string{key}, json::Value::string(std::string{value}));
}

/// One rectangle, from the compiled schema's `NodeRect` or from the solver's `LayoutRect`.
///
/// A template rather than two overloads: the two types spell their members identically and differ
/// only in integer width, so two bodies would be two places for the member names of a byte-compared
/// artifact to drift apart.
template <typename Rect>
[[nodiscard]] json::Value writeRect(const Rect& bounds) {
    json::Value object = json::Value::emptyObject();
    put(object, "x", json::Value::integer(bounds.x));
    put(object, "y", json::Value::integer(bounds.y));
    put(object, "width", json::Value::integer(bounds.width));
    put(object, "height", json::Value::integer(bounds.height));
    return object;
}

/// A pager's declared transition and what asks for it (#531); nothing when the node declares no motion.
void writeTransition(json::Value& spec, const ms::TransitionSpec& transition, std::string_view askedBy) {
    putName(spec, "animationRequirement", askedBy);
    if (transition.declared()) {
        put(spec, "transitionDurationMs", json::Value::unsignedInteger(transition.durationMs));
        putName(spec, "transitionEasing", ms::toWire(transition.easing));
        putName(spec, "transitionKind", ms::toWire(transition.kind));
    }
}

[[nodiscard]] json::Value writeNames(std::span<const std::string_view> names) {
    std::vector<json::Value> elements;
    elements.reserve(names.size());
    for (const std::string_view name : names) {
        elements.push_back(json::Value::string(std::string{name}));
    }
    return json::Value::array(std::move(elements));
}

/// A resolved charset, as the font package's own `restrictedCharset` is written: `first` and `last`
/// per range, and the ranges in the order the set is read in. One spelling for one shape, so a
/// reader of either file needs one reader.
[[nodiscard]] json::Value writeRanges(std::span<const mdux::font::CharsetRange> ranges) {
    std::vector<json::Value> elements;
    elements.reserve(ranges.size());
    for (const mdux::font::CharsetRange& range : ranges) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "first", json::Value::unsignedInteger(static_cast<std::uint64_t>(range.first)));
        put(entry, "last", json::Value::unsignedInteger(static_cast<std::uint64_t>(range.last)));
        elements.push_back(std::move(entry));
    }
    return json::Value::array(std::move(elements));
}

[[nodiscard]] std::string hexOf(const mdux::evidence::Digest& digest) {
    const std::array<char, 64> hex = mdux::evidence::toHex(digest);
    return {hex.data(), hex.size()};
}

[[nodiscard]] json::Value writeApprovals(std::span<const ms::TextPackageApproval> approvals) {
    std::vector<json::Value> entries;
    entries.reserve(approvals.size());
    for (const ms::TextPackageApproval& approval : approvals) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "locale", json::Value::string(std::string{approval.locale}));
        put(entry, "packageId", json::Value::string(std::string{approval.packageId}));
        put(entry, "packageSha256", json::Value::string(hexOf(approval.packageSha256)));
        entries.push_back(std::move(entry));
    }
    return json::Value::array(std::move(entries));
}

[[nodiscard]] json::Value writeImageApprovals(std::span<const ms::ImagePackageApproval> approvals) {
    std::vector<json::Value> entries;
    entries.reserve(approvals.size());
    for (const ms::ImagePackageApproval& approval : approvals) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "height", json::Value::unsignedInteger(approval.height));
        put(entry, "packageId", json::Value::string(std::string{approval.packageId}));
        put(entry, "packageSha256", json::Value::string(hexOf(approval.packageSha256)));
        put(entry, "width", json::Value::unsignedInteger(approval.width));
        entries.push_back(std::move(entry));
    }
    return json::Value::array(std::move(entries));
}

[[nodiscard]] json::Value writeIconApprovals(std::span<const ms::IconPackageApproval> approvals) {
    std::vector<json::Value> entries;
    entries.reserve(approvals.size());
    for (const ms::IconPackageApproval& approval : approvals) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "packageId", json::Value::string(std::string{approval.packageId}));
        put(entry, "packageSha256", json::Value::string(hexOf(approval.packageSha256)));
        entries.push_back(std::move(entry));
    }
    return json::Value::array(std::move(entries));
}

/// A symbol's rectangles, each as `[x, y, width, height]`, as the symbol package writes them.
/// Hold-to-repeat is written only where it is declared, so a screen without it is unchanged.
void putNavigation(json::Value& spec, const ms::NavigationSpec& navigation) {
    if (navigation.declared()) {
        putName(spec, "navigationAction", ms::toWire(navigation.action));
        putName(spec, "navigationTarget", navigation.target);
        writeTransition(spec, navigation.transition, {});
    }
}

void putRepeat(json::Value& spec, ms::HoldRepeat repeat) {
    if (repeat.delayMs != 0 || repeat.intervalMs != 0) {
        put(spec, "repeatDelayMs", json::Value::unsignedInteger(repeat.delayMs));
        put(spec, "repeatIntervalMs", json::Value::unsignedInteger(repeat.intervalMs));
    }
}

[[nodiscard]] json::Value writeIconRects(std::span<const ms::IconRect> rects) {
    std::vector<json::Value> elements;
    elements.reserve(rects.size());
    for (const ms::IconRect& rect : rects) {
        std::vector<json::Value> four;
        four.reserve(4);
        for (const std::uint16_t part : {rect.x, rect.y, rect.width, rect.height}) {
            four.push_back(json::Value::unsignedInteger(part));
        }
        elements.push_back(json::Value::array(std::move(four)));
    }
    return json::Value::array(std::move(elements));
}

[[nodiscard]] json::Value writeZones(std::span<const ms::ScaleZone> zones) {
    std::vector<json::Value> elements;
    elements.reserve(zones.size());
    for (const ms::ScaleZone& zone : zones) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "colorToken", json::Value::string(std::string{zone.colorToken}));
        put(entry, "high", json::Value::integer(zone.high));
        put(entry, "low", json::Value::integer(zone.low));
        elements.push_back(std::move(entry));
    }
    return json::Value::array(std::move(elements));
}

/// One tick: its line as `[x0, y0, x1, y1]`, and, where it carries a number, the box and pattern.
[[nodiscard]] json::Value writeTicks(std::span<const ms::ScaleTick> ticks) {
    std::vector<json::Value> elements;
    elements.reserve(ticks.size());
    for (const ms::ScaleTick& tick : ticks) {
        json::Value entry = json::Value::emptyObject();
        std::vector<json::Value> line;
        for (const std::int32_t part : {tick.x0, tick.y0, tick.x1, tick.y1}) {
            line.push_back(json::Value::integer(part));
        }
        if (!tick.pattern.empty()) {
            put(entry, "label", writeRect(tick.label));
            put(entry, "pattern", json::Value::string(std::string{tick.pattern}));
        }
        put(entry, "line", json::Value::array(std::move(line)));
        put(entry, "major", json::Value::boolean(tick.major));
        put(entry, "value", json::Value::integer(tick.value));
        elements.push_back(std::move(entry));
    }
    return json::Value::array(std::move(elements));
}

[[nodiscard]] json::Value writeChartTicks(std::span<const ms::ChartTick> ticks) {
    std::vector<json::Value> elements;
    elements.reserve(ticks.size());
    for (const ms::ChartTick& tick : ticks) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "label", writeRect(tick.label));
        put(entry, "pattern", json::Value::string(std::string{tick.pattern}));
        put(entry, "position", json::Value::integer(tick.position));
        put(entry, "value", json::Value::integer(tick.value));
        elements.push_back(std::move(entry));
    }
    return json::Value::array(std::move(elements));
}

[[nodiscard]] json::Value writeThemeApprovals(std::span<const ms::ThemeApproval> approvals) {
    std::vector<json::Value> entries;
    entries.reserve(approvals.size());
    for (const ms::ThemeApproval& approval : approvals) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "id", json::Value::string(std::string{approval.id}));
        put(entry, "packageSha256", json::Value::string(hexOf(approval.packageSha256)));
        entries.push_back(std::move(entry));
    }
    return json::Value::array(std::move(entries));
}

/// The `spec` object for one payload: the component's own fields, and nothing shared.
/// Written only for a node drawn in a role other than Body (#452).
void putFontIndex(json::Value& spec, std::uint8_t fontIndex) {
    if (fontIndex != 0) {
        put(spec, "fontIndex", json::Value::unsignedInteger(fontIndex));
    }
}

[[nodiscard]] json::Value writeSpec(const ms::NodePayload& payload) {
    json::Value spec = json::Value::emptyObject();

    if (const auto* panel = std::get_if<ms::PanelSpec>(&payload)) {
        putName(spec, "colorToken", panel->colorToken);
    } else if (const auto* label = std::get_if<ms::LabelSpec>(&payload)) {
        putName(spec, "colorToken", label->colorToken);
        putName(spec, "textKey", label->textKey);
        putFontIndex(spec, label->fontIndex);
    } else if (const auto* clock = std::get_if<ms::ClockSpec>(&payload)) {
        putName(spec, "format", ms::toWire(clock->format));
        putFontIndex(spec, clock->fontIndex);
    } else if (const auto* duration = std::get_if<ms::DurationSpec>(&payload)) {
        putName(spec, "colorToken", duration->colorToken);
        putName(spec, "format", ms::toWire(duration->format));
        putName(spec, "requirement", duration->requirement);
        putName(spec, "source", duration->source);
    } else if (const auto* message = std::get_if<ms::MessageSpec>(&payload)) {
        putName(spec, "colorToken", message->colorToken);
        putName(spec, "requirement", message->requirement);
        putName(spec, "source", message->source);
        putName(spec, "textKey", message->textKey);
    } else if (const auto* image = std::get_if<ms::ImageSpec>(&payload)) {
        putName(spec, "source", image->source);
    } else if (const auto* viewport = std::get_if<ms::VulkanViewportSpec>(&payload)) {
        putName(spec, "streamSource", viewport->streamSource);
    } else if (const auto* trace = std::get_if<ms::SignalTraceSpec>(&payload)) {
        putName(spec, "colorToken", trace->colorToken);
        putName(spec, "streamSource", trace->streamSource);
    } else if (const auto* sweep = std::get_if<ms::SweepSpec>(&payload)) {
        // The calibration members are written only for a calibrated grid, so an uncalibrated screen states none.
        if (sweep->grid == ms::WaveformGrid::Calibrated) {
            put(spec, "amplitudeMin", json::Value::integer(sweep->amplitudeMin));
            put(spec, "fractionDigits", json::Value::unsignedInteger(sweep->fractionDigits));
            put(spec, "gridAmplitude", json::Value::integer(sweep->gridAmplitude));
            put(spec, "gridTimeMs", json::Value::unsignedInteger(sweep->gridTimeMs));
            put(spec, "pixelPitchUm", json::Value::unsignedInteger(sweep->pixelPitchUm));
            put(spec, "squareMm", json::Value::unsignedInteger(sweep->squareMm));
            putName(spec, "unit", sweep->unit);
            putName(spec, "unitId", sweep->unitId);
        }
        put(spec, "colorTokens", writeNames(sweep->colorTokens));
        put(spec, "eraseBar", json::Value::integer(sweep->eraseBar));
        putName(spec, "grid", ms::toWire(sweep->grid));
        put(spec, "labelKeys", writeNames(sweep->labelKeys));
        putName(spec, "requirement", sweep->requirement);
        put(spec, "streamSources", writeNames(sweep->streamSources));
        put(spec, "sweepMs", json::Value::unsignedInteger(sweep->sweepMs));
    } else if (const auto* button = std::get_if<ms::ButtonSpec>(&payload)) {
        putName(spec, "colorToken", button->colorToken);
        putName(spec, "labelKey", button->labelKey);
        putRepeat(spec, button->repeat);
        putNavigation(spec, button->navigation);
        putName(spec, "requirement", button->requirement);
        putName(spec, "source", button->source);
    } else if (const auto* iconButton = std::get_if<ms::IconButtonSpec>(&payload)) {
        putName(spec, "colorToken", iconButton->colorToken);
        put(spec, "directional", json::Value::boolean(iconButton->directional));
        put(spec, "iconHeight", json::Value::unsignedInteger(iconButton->iconHeight));
        putName(spec, "iconId", iconButton->iconId);
        put(spec, "iconWidth", json::Value::unsignedInteger(iconButton->iconWidth));
        putName(spec, "labelKey", iconButton->labelKey);
        putName(spec, "placement", ms::toWire(iconButton->placement));
        put(spec, "rects", writeIconRects(iconButton->rects));
        putRepeat(spec, iconButton->repeat);
        putNavigation(spec, iconButton->navigation);
        putName(spec, "requirement", iconButton->requirement);
        putName(spec, "source", iconButton->source);
    } else if (const auto* card = std::get_if<ms::CardSpec>(&payload)) {
        putName(spec, "colorToken", card->colorToken);
        put(spec, "stroke", json::Value::unsignedInteger(card->stroke));
        putName(spec, "titleKey", card->titleKey);
    } else if (const auto* drawer = std::get_if<ms::DrawerSpec>(&payload)) {
        put(spec, "edge", json::Value::string(std::string{ms::toWire(drawer->edge)}));
        putName(spec, "requirement", drawer->requirement);
        putName(spec, "source", drawer->source);
        writeTransition(spec, drawer->transition, {});
    } else if (const auto* toast = std::get_if<ms::ToastSpec>(&payload)) {
        put(spec, "durationMs", json::Value::unsignedInteger(toast->durationMs));
        put(spec, "messageKeys", writeNames(toast->messageKeys));
        put(spec, "queue", json::Value::unsignedInteger(toast->queue));
        putName(spec, "source", toast->source);
        writeTransition(spec, toast->fade, {});
    } else if (const auto* menu = std::get_if<ms::MenuSpec>(&payload)) {
        put(spec, "itemKeys", writeNames(menu->itemKeys));
        putName(spec, "requirement", menu->requirement);
        put(spec, "rows", json::Value::unsignedInteger(menu->rows));
        put(spec, "targets", writeNames(menu->targets));
    } else if (const auto* paged = std::get_if<ms::PagedSpec>(&payload)) {
        if (paged->kind == ms::PagedKind::Pager) {
            put(spec, "pages", json::Value::unsignedInteger(paged->pages));
        }
        putName(spec, "requirement", paged->requirement);
        putName(spec, "source", paged->source);
        writeTransition(spec, paged->transition, {});
        if (ms::pagedTitled(paged->kind)) {
            std::vector<json::Value> keys;
            for (const std::string_view key : paged->tabKeys) {
                keys.push_back(json::Value::string(std::string{key}));
            }
            put(spec, paged->kind == ms::PagedKind::Wizard ? "stepKeys" : "tabKeys", json::Value::array(std::move(keys)));
        }
    } else if (const auto* dialog = std::get_if<ms::DialogSpec>(&payload)) {
        putName(spec, "buttons", ms::toWire(dialog->buttons));
        putName(spec, "requirement", dialog->requirement);
        putName(spec, "source", dialog->source);
        putName(spec, "textKey", dialog->textKey);
        putName(spec, "titleKey", dialog->titleKey);
    } else if (const auto* quantity = std::get_if<ms::QuantitySpec>(&payload)) {
        putName(spec, "confirm", ms::toWire(quantity->confirm));
        put(spec, "fractionDigits", json::Value::unsignedInteger(quantity->fractionDigits));
        put(spec, "hardMax", json::Value::integer(quantity->hardMax));
        put(spec, "hardMin", json::Value::integer(quantity->hardMin));
        putName(spec, "pattern", quantity->pattern);
        putName(spec, "requirement", quantity->requirement);
        if (quantity->hasSoftMax) {
            put(spec, "softMax", json::Value::integer(quantity->softMax));
        }
        if (quantity->hasSoftMin) {
            put(spec, "softMin", json::Value::integer(quantity->softMin));
        }
        putName(spec, "source", quantity->source);
        putName(spec, "templateId", quantity->templateId);
        putName(spec, "unit", quantity->unit);
        putName(spec, "unitId", quantity->unitId);
    } else if (const auto* tile = std::get_if<ms::ParameterTileSpec>(&payload)) {
        putName(spec, "colorToken", tile->colorToken);
        putFontIndex(spec, tile->fontIndex);
        putName(spec, "labelKey", tile->labelKey);
        putName(spec, "limitsSource", tile->limitsSource);
        putName(spec, "pattern", tile->pattern);
        putName(spec, "requirement", tile->requirement);
        putName(spec, "source", tile->source);
        putName(spec, "templateId", tile->templateId);
        putName(spec, "unit", tile->unit);
    } else if (const auto* alarm = std::get_if<ms::AlarmSpec>(&payload)) {
        put(spec, "maxRows", json::Value::unsignedInteger(alarm->maxRows));
        put(spec, "messageKeys", writeNames(alarm->messageKeys));
        putName(spec, "requirement", alarm->requirement);
        putName(spec, "source", alarm->source);
    } else if (const auto* group = std::get_if<ms::ButtonGroupSpec>(&payload)) {
        putName(spec, "colorToken", group->colorToken);
        put(spec, "columns", json::Value::unsignedInteger(group->columns));
        put(spec, "keys", writeNames(group->keys));
        putName(spec, "requirement", group->requirement);
        putName(spec, "source", group->source);
    } else if (const auto* critical = std::get_if<ms::CriticalButtonSpec>(&payload)) {
        putName(spec, "colorToken", critical->colorToken);
        putName(spec, "labelKey", critical->labelKey);
        putName(spec, "onPress", ms::toWire(critical->onPress));
        putName(spec, "requirement", critical->requirement);
    } else if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&payload)) {
        if (lock->holdMs != 0) {
            put(spec, "holdMs", json::Value::unsignedInteger(lock->holdMs));
        }
        putName(spec, "labelKey", lock->labelKey);
        putName(spec, "mode", ms::toWire(lock->mode));
        putName(spec, "requirement", lock->requirement);
        putName(spec, "source", lock->source);
        putName(spec, "unlock", ms::toWire(lock->unlock));
    } else if (const auto* confirm = std::get_if<ms::ConfirmSpec>(&payload)) {
        putName(spec, "colorToken", confirm->colorToken);
        putName(spec, "confirmLabelKey", confirm->confirmLabelKey);
        if (confirm->holdMs != 0) {
            put(spec, "holdMs", json::Value::unsignedInteger(confirm->holdMs));
        }
        putName(spec, "labelKey", confirm->labelKey);
        putName(spec, "mode", ms::toWire(confirm->mode));
        putName(spec, "onPress", ms::toWire(confirm->onPress));
        putName(spec, "requirement", confirm->requirement);
        if (confirm->timeoutMs != 0) {
            put(spec, "timeoutMs", json::Value::unsignedInteger(confirm->timeoutMs));
        }
    } else if (const auto* numeric = std::get_if<ms::NumericDisplaySpec>(&payload)) {
        putName(spec, "colorToken", numeric->colorToken);
        putName(spec, "requirement", numeric->requirement);
        putName(spec, "source", numeric->source);
        putName(spec, "templateId", numeric->templateId);
        putName(spec, "unit", numeric->unit);
        putName(spec, "pattern", numeric->pattern);
        putFontIndex(spec, numeric->fontIndex);
    } else if (const auto* status = std::get_if<ms::StatusIndicatorSpec>(&payload)) {
        // Written even when empty, unlike a name: an empty list is the component declaring no
        // per-state tint, which is a different statement from a name it does not have.
        put(spec, "colorTokens", writeNames(status->colorTokens));
        putName(spec, "requirement", status->requirement);
        putName(spec, "source", status->source);
        put(spec, "stateKeys", writeNames(status->stateKeys));
    } else if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&payload)) {
        put(spec, "colorTokens", writeNames(device->colorTokens));
        putName(spec, "requirement", device->requirement);
        putName(spec, "source", device->source);
        put(spec, "stateKeys", writeNames(device->stateKeys));
        putName(spec, "statusKind", ms::toWire(device->kind));
        std::vector<json::Value> symbols;
        for (const ms::DeviceStatusSymbol& symbol : device->symbols) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "directional", json::Value::boolean(symbol.directional));
            put(entry, "height", json::Value::unsignedInteger(symbol.height));
            putName(entry, "iconId", symbol.iconId);
            put(entry, "rects", writeIconRects(symbol.rects));
            put(entry, "width", json::Value::unsignedInteger(symbol.width));
            symbols.push_back(std::move(entry));
        }
        put(spec, "symbols", json::Value::array(std::move(symbols)));
    } else if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&payload)) {
        std::vector<json::Value> columns;
        for (const ms::PatientColumn& column : banner->columns) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "cells", json::Value::unsignedInteger(column.cells));
            if (!column.charsetRanges.empty()) {
                put(entry, "charsetRanges", writeRanges(column.charsetRanges));
            }
            put(entry, "field", json::Value::string(std::string{ms::toWire(column.field)}));
            put(entry, "gridWidth", json::Value::integer(column.gridWidth));
            put(entry, "width", json::Value::integer(column.width));
            put(entry, "x", json::Value::integer(column.x));
            columns.push_back(std::move(entry));
        }
        put(spec, "columns", json::Value::array(std::move(columns)));
        putName(spec, "requirement", banner->requirement);
        putName(spec, "source", banner->source);
        put(spec, "statusWidth", json::Value::integer(banner->statusWidth));
        put(spec, "statusX", json::Value::integer(banner->statusX));
    } else if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&payload)) {
        std::vector<json::Value> regions;
        for (const ms::RegionHit& region : selector->regions) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "height", json::Value::integer(region.height));
            putName(entry, "requirement", region.requirement);
            putName(entry, "textKey", region.textKey);
            put(entry, "width", json::Value::integer(region.width));
            put(entry, "x", json::Value::integer(region.x));
            put(entry, "y", json::Value::integer(region.y));
            regions.push_back(std::move(entry));
        }
        putName(spec, "image", selector->image);
        put(spec, "regions", json::Value::array(std::move(regions)));
        putName(spec, "requirement", selector->requirement);
        putName(spec, "source", selector->source);
    } else if (const auto* input = std::get_if<ms::TextInputSpec>(&payload)) {
        putName(spec, "charset", input->charset);
        // Omitted with the name rather than written empty, for `putName()`'s reason and one more:
        // `validate()` refuses a node carrying one of the pair without the other, so an artifact in
        // which they could disagree is one this writer must not be able to produce.
        if (!input->charsetRanges.empty()) {
            put(spec, "charsetRanges", writeRanges(input->charsetRanges));
        }
        putName(spec, "colorToken", input->colorToken);
        // Both are written only when they are not the default, so a screen without them keeps its bytes.
        if (input->lines > 0) {
            put(spec, "lines", json::Value::integer(input->lines));
        }
        if (input->masked) {
            put(spec, "masked", json::Value::boolean(true));
        }
        put(spec, "maxLength", json::Value::integer(input->maxLength));
        putName(spec, "requirement", input->requirement);
        putName(spec, "source", input->source);
    } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&payload)) {
        std::vector<json::Value> locales;
        for (const ms::DateLocale& locale : date->locales) {
            std::vector<json::Value> order;
            for (const ms::DateField field : locale.order) {
                order.push_back(json::Value::unsignedInteger(static_cast<std::uint64_t>(field)));
            }
            json::Value entry = json::Value::emptyObject();
            put(entry, "firstWeekday", json::Value::unsignedInteger(locale.firstWeekday));
            putName(entry, "locale", locale.locale);
            put(entry, "order", json::Value::array(std::move(order)));
            locales.push_back(std::move(entry));
        }
        putName(spec, "colorToken", date->colorToken);
        put(spec, "format", json::Value::string(std::string{ms::toWire(date->format)}));
        put(spec, "locales", json::Value::array(std::move(locales)));
        put(spec, "maxDate", json::Value::integer(ms::encodeDate(date->maxDate)));
        put(spec, "minDate", json::Value::integer(ms::encodeDate(date->minDate)));
        putName(spec, "requirement", date->requirement);
        putName(spec, "source", date->source);
        put(spec, "stepMinutes", json::Value::unsignedInteger(date->stepMinutes));
    } else if (const auto* keyboard = std::get_if<ms::KeyboardSpec>(&payload)) {
        std::vector<json::Value> locales;
        for (const ms::KeyboardLocale& locale : keyboard->locales) {
            std::vector<json::Value> rows;
            std::size_t              first = 0;
            for (const std::uint8_t length : locale.rowLengths) {
                std::vector<json::Value> row;
                for (const ms::KeyboardKey& key : locale.keys.subspan(first, length)) {
                    json::Value entry = json::Value::emptyObject();
                    put(entry, "command", json::Value::string(std::string{ms::toWire(key.command)}));
                    put(entry, "scalar", json::Value::unsignedInteger(key.scalar));
                    put(entry, "shifted", json::Value::unsignedInteger(key.shifted));
                    row.push_back(std::move(entry));
                }
                first += length;
                rows.push_back(json::Value::array(std::move(row)));
            }
            json::Value entry = json::Value::emptyObject();
            putName(entry, "locale", locale.locale);
            put(entry, "rows", json::Value::array(std::move(rows)));
            locales.push_back(std::move(entry));
        }
        putName(spec, "keys", ms::toWire(keyboard->kind));
        putName(spec, "layout", keyboard->layout);
        put(spec, "locales", json::Value::array(std::move(locales)));
        putName(spec, "target", keyboard->target);
    } else if (const auto* paragraph = std::get_if<ms::ParagraphSpec>(&payload)) {
        putName(spec, "colorToken", paragraph->colorToken);
        put(spec, "maxLines", json::Value::integer(paragraph->maxLines));
        putName(spec, "overflow", ms::toWire(paragraph->overflow));
        putName(spec, "requirement", paragraph->requirement);
        putName(spec, "textKey", paragraph->textKey);
    } else if (const auto* divider = std::get_if<ms::DividerSpec>(&payload)) {
        putName(spec, "colorToken", divider->colorToken);
        putName(spec, "orientation", ms::toWire(divider->orientation));
        putName(spec, "requirement", divider->requirement);
    } else if (const auto* mark = std::get_if<ms::MarkSpec>(&payload)) {
        // The node's `kind` already says which of the two this is.
        put(spec, "columns", json::Value::unsignedInteger(mark->columns));
        putName(spec, "correction", ms::toWire(mark->correction));
        put(spec, "modulePixels", json::Value::unsignedInteger(mark->modulePixels));
        put(spec, "modules", writeIconRects(mark->modules));
        putName(spec, "payload", mark->payload);
        putName(spec, "requirement", mark->requirement);
        put(spec, "rows", json::Value::unsignedInteger(mark->rows));
        putName(spec, "symbology", ms::toWire(mark->symbology));
    } else if (const auto* icon = std::get_if<ms::IconSpec>(&payload)) {
        putName(spec, "colorToken", icon->colorToken);
        put(spec, "directional", json::Value::boolean(icon->directional));
        putName(spec, "iconId", icon->iconId);
        put(spec, "rects", writeIconRects(icon->rects));
        putName(spec, "requirement", icon->requirement);
    } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&payload)) {
        // The node's `kind` already says which of the five this is.
        putName(spec, "colorToken", choice->colorToken);
        put(spec, "keys", writeNames(choice->keys));
        putName(spec, "orientation", ms::toWire(choice->orientation));
        putName(spec, "requirement", choice->requirement);
        putName(spec, "source", choice->source);
    } else if (const auto* range = std::get_if<ms::RangeSpec>(&payload)) {
        putName(spec, "colorToken", range->colorToken);
        put(spec, "fractionDigits", json::Value::unsignedInteger(range->fractionDigits));
        putName(spec, "highSource", range->highSource);
        put(spec, "maximum", json::Value::integer(range->maximum));
        put(spec, "minimum", json::Value::integer(range->minimum));
        putName(spec, "orientation", ms::toWire(range->orientation));
        putName(spec, "pattern", range->pattern);
        putRepeat(spec, range->repeat);
        putName(spec, "requirement", range->requirement);
        putName(spec, "source", range->source);
        put(spec, "step", json::Value::integer(range->step));
        putName(spec, "unitId", range->unitId);
        putName(spec, "wrap", ms::toWire(range->wrap));
    } else if (const auto* limit = std::get_if<ms::LimitSpec>(&payload)) {
        putName(spec, "colorToken", limit->colorToken);
        put(spec, "fractionDigits", json::Value::unsignedInteger(limit->fractionDigits));
        putName(spec, "highSource", limit->highSource);
        putName(spec, "lowSource", limit->lowSource);
        put(spec, "maximum", json::Value::integer(limit->maximum));
        put(spec, "minimum", json::Value::integer(limit->minimum));
        putName(spec, "pattern", limit->pattern);
        putName(spec, "requirement", limit->requirement);
        put(spec, "step", json::Value::integer(limit->step));
        putName(spec, "unitId", limit->unitId);
    } else if (const auto* table = std::get_if<ms::TableSpec>(&payload)) {
        putName(spec, "colorToken", table->colorToken);
        put(spec, "columnKeys", writeNames(table->columnKeys));
        std::vector<std::string_view> kinds;
        for (const ms::CellKind cell : table->columnKinds) {
            kinds.push_back(ms::toWire(cell));
        }
        put(spec, "columnKinds", writeNames(kinds));
        put(spec, "maxRows", json::Value::unsignedInteger(table->maxRows));
        putName(spec, "requirement", table->requirement);
        put(spec, "rowsPerPage", json::Value::unsignedInteger(table->rowsPerPage));
        putName(spec, "source", table->source);
        put(spec, "stateKeys", writeNames(table->stateKeys));
        put(spec, "templateIds", writeNames(table->templateIds));
        put(spec, "templatePatterns", writeNames(table->templatePatterns));
        put(spec, "textKeys", writeNames(table->textKeys));
        writeTransition(spec, table->transition, table->animationRequirement);
    } else if (const auto* selection = std::get_if<ms::SelectionSpec>(&payload)) {
        // The node's `kind` already says which of the three this is.
        putName(spec, "colorToken", selection->colorToken);
        put(spec, "keys", writeNames(selection->keys));
        put(spec, "maxSelected", json::Value::unsignedInteger(selection->maxSelected));
        putName(spec, "mode", ms::toWire(selection->mode));
        put(spec, "popup", writeRect(selection->popup));
        putName(spec, "requirement", selection->requirement);
        putName(spec, "source", selection->source);
        put(spec, "visibleRows", json::Value::unsignedInteger(selection->visibleRows));
        writeTransition(spec, selection->transition, selection->animationRequirement);
    } else if (const auto* scalar = std::get_if<ms::ScalarSpec>(&payload)) {
        // The node's `kind` already says which of the three this is.
        putName(spec, "colorToken", scalar->colorToken);
        put(spec, "fractionDigits", json::Value::unsignedInteger(scalar->fractionDigits));
        put(spec, "maximum", json::Value::integer(scalar->maximum));
        put(spec, "minimum", json::Value::integer(scalar->minimum));
        putName(spec, "orientation", ms::toWire(scalar->orientation));
        putName(spec, "requirement", scalar->requirement);
        putName(spec, "source", scalar->source);
        put(spec, "startAngle", json::Value::integer(scalar->startAngle));
        put(spec, "sweepAngle", json::Value::integer(scalar->sweepAngle));
        put(spec, "zones", writeZones(scalar->zones));
    } else if (const auto* chart = std::get_if<ms::ChartSpec>(&payload)) {
        // The node's `kind` already says which of the three this is.
        putName(spec, "axisColorToken", chart->axisColorToken);
        put(spec, "categoryKeys", writeNames(chart->categoryKeys));
        put(spec, "colorTokens", writeNames(chart->colorTokens));
        putName(spec, "grid", ms::toWire(chart->grid));
        put(spec, "maxPoints", json::Value::unsignedInteger(chart->maxPoints));
        put(spec, "plot", writeRect(chart->plot));
        putName(spec, "requirement", chart->requirement);
        put(spec, "series", json::Value::unsignedInteger(chart->series));
        putName(spec, "source", chart->source);
        put(spec, "xFractionDigits", json::Value::unsignedInteger(chart->xFractionDigits));
        put(spec, "xMaximum", json::Value::integer(chart->xMaximum));
        put(spec, "xMinimum", json::Value::integer(chart->xMinimum));
        put(spec, "xTicks", writeChartTicks(chart->xTicks));
        put(spec, "yFractionDigits", json::Value::unsignedInteger(chart->yFractionDigits));
        put(spec, "yMaximum", json::Value::integer(chart->yMaximum));
        put(spec, "yMinimum", json::Value::integer(chart->yMinimum));
        put(spec, "yTicks", writeChartTicks(chart->yTicks));
        // Written for a `TrendChart` alone, so that no other chart's committed bytes change (#544).
        if (chart->kind == ms::ChartKind::TrendChart) {
            put(spec, "dateWidth", json::Value::integer(chart->dateWidth));
            put(spec, "labelWidth", json::Value::integer(chart->labelWidth));
            put(spec, "markerKeys", writeNames(chart->markerKeys));
            put(spec, "maxIntervalS", json::Value::unsignedInteger(chart->maxIntervalS));
            putName(spec, "timeFormat", ms::toWire(chart->timeFormat));
        }
    } else if (const auto* scale = std::get_if<ms::ScaleSpec>(&payload)) {
        putName(spec, "colorToken", scale->colorToken);
        put(spec, "fractionDigits", json::Value::unsignedInteger(scale->fractionDigits));
        putName(spec, "labels", ms::toWire(scale->labels));
        put(spec, "majorStep", json::Value::integer(scale->majorStep));
        put(spec, "maximum", json::Value::integer(scale->maximum));
        put(spec, "minimum", json::Value::integer(scale->minimum));
        put(spec, "minorStep", json::Value::integer(scale->minorStep));
        putName(spec, "orientation", ms::toWire(scale->orientation));
        putName(spec, "requirement", scale->requirement);
        putName(spec, "shape", ms::toWire(scale->shape));
        put(spec, "startAngle", json::Value::integer(scale->startAngle));
        put(spec, "sweepAngle", json::Value::integer(scale->sweepAngle));
        put(spec, "ticks", writeTicks(scale->ticks));
        put(spec, "zones", writeZones(scale->zones));
    } else if (const auto* activity = std::get_if<ms::ActivityIndicatorSpec>(&payload)) {
        putName(spec, "colorToken", activity->colorToken);
        putName(spec, "requirement", activity->requirement);
        if (activity->periodMs != 0) {
            put(spec, "periodMs", json::Value::unsignedInteger(activity->periodMs));
        }
        putName(spec, "animationRequirement", activity->animationRequirement);
    } else {
        // Unreachable for a validated package: `validate()` refuses an unknown payload, and
        // `writePackage()` validates before rendering.
        throw std::logic_error("a node carries a payload this writer does not know");
    }
    return spec;
}

}  // namespace

// ---------------------------------------------------------------------------
// ScreenDocument
// ---------------------------------------------------------------------------

std::string_view ScreenDocument::intern(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    return text_.emplace_back(text);
}

std::span<const mdux::font::CharsetRange> ScreenDocument::internRanges(std::span<const mdux::font::CharsetRange> ranges) {
    if (ranges.empty()) {
        // A node that narrows nothing owns no set, exactly as `intern()` stores nothing for an
        // absent name. `admits()` reads the empty span as "this node declared no charset", which is
        // the reading `ScreenPackage::validate()` keeps honest.
        return {};
    }
    std::vector<mdux::font::CharsetRange>& stored = charsets_.emplace_back(ranges.begin(), ranges.end());
    return stored;
}

std::span<const ms::ScaleZone> ScreenDocument::internZones(std::span<const ms::ScaleZone> zones) {
    std::vector<ms::ScaleZone>& stored = storedZones.emplace_back(zones.begin(), zones.end());
    return stored;
}

std::span<const ms::ChartTick> ScreenDocument::internChartTicks(std::span<const ms::ChartTick> ticks) {
    return storedChartTicks.emplace_back(ticks.begin(), ticks.end());
}

std::span<const std::uint8_t> ScreenDocument::internRowLengths(std::span<const std::uint8_t> lengths) {
    return storedRowLengths.emplace_back(lengths.begin(), lengths.end());
}

std::span<const ms::KeyboardKey> ScreenDocument::internKeys(std::span<const ms::KeyboardKey> keys) {
    return storedKeys.emplace_back(keys.begin(), keys.end());
}

std::span<const ms::KeyboardLocale> ScreenDocument::internKeyboardLocales(std::span<const ms::KeyboardLocale> locales) {
    return storedKeyboardLocales.emplace_back(locales.begin(), locales.end());
}

std::span<const ms::DateLocale> ScreenDocument::internDateLocales(std::span<const ms::DateLocale> locales) {
    return storedDateLocales.emplace_back(locales.begin(), locales.end());
}

std::span<const ms::CellKind> ScreenDocument::internCellKinds(std::span<const ms::CellKind> kinds) {
    return storedCellKinds.emplace_back(kinds.begin(), kinds.end());
}

std::span<const ms::ScaleTick> ScreenDocument::internTicks(std::span<const ms::ScaleTick> ticks) {
    std::vector<ms::ScaleTick>& stored = storedTicks.emplace_back(ticks.begin(), ticks.end());
    return stored;
}

std::span<const ms::IconRect> ScreenDocument::internIconRects(std::span<const ms::IconRect> rects) {
    std::vector<ms::IconRect>& stored = storedIconRects.emplace_back(rects.begin(), rects.end());
    return stored;
}

std::span<const ms::DeviceStatusSymbol> ScreenDocument::internDeviceSymbols(std::span<const ms::DeviceStatusSymbol> symbols) {
    return storedDeviceSymbols.emplace_back(symbols.begin(), symbols.end());
}

std::span<const ms::RegionHit> ScreenDocument::internRegions(std::span<const ms::RegionHit> regions) {
    return storedRegions_.emplace_back(regions.begin(), regions.end());
}

std::span<const ms::PatientColumn> ScreenDocument::internPatientColumns(std::span<const ms::PatientColumn> columns) {
    return storedPatientColumns_.emplace_back(columns.begin(), columns.end());
}

std::span<const std::string_view> ScreenDocument::internList(std::span<const std::string> items) {
    std::vector<std::string_view>& views = lists_.emplace_back();
    views.reserve(items.size());
    for (const std::string& item : items) {
        views.push_back(intern(item));
    }
    return views;
}

void ScreenDocument::setHeader(std::string_view                          id,
                               std::int32_t                              surfaceWidth,
                               std::int32_t                              surfaceHeight,
                               mdux::draw::DrawBudget                    budget,
                               std::span<const ms::TextPackageApproval>  approvedTextPackages,
                               std::span<const ms::ImagePackageApproval> approvedImagePackages,
                               std::span<const ms::ThemeApproval>        approvedThemes,
                               std::span<const ms::IconPackageApproval>  approvedIconPackages) {
    id_            = intern(id);
    surfaceWidth_  = surfaceWidth;
    surfaceHeight_ = surfaceHeight;
    budget_        = budget;
    // Build before replacing: `approvedTextPackages` may be a span returned by this document's own
    // `package()`, so clearing first would invalidate the input we are still reading.
    std::vector<ms::TextPackageApproval> replacements;
    replacements.reserve(approvedTextPackages.size());
    for (const ms::TextPackageApproval& approval : approvedTextPackages) {
        replacements.push_back(
            ms::TextPackageApproval{.locale = intern(approval.locale), .packageId = intern(approval.packageId), .packageSha256 = approval.packageSha256});
    }
    approvedTextPackages_ = std::move(replacements);
    std::vector<ms::ImagePackageApproval> imageReplacements;
    imageReplacements.reserve(approvedImagePackages.size());
    for (const ms::ImagePackageApproval& approval : approvedImagePackages) {
        imageReplacements.push_back(ms::ImagePackageApproval{.packageId     = intern(approval.packageId),
                                                             .packageSha256 = approval.packageSha256,
                                                             .width         = approval.width,
                                                             .height        = approval.height});
    }
    storedImagePackages = std::move(imageReplacements);
    std::vector<ms::ThemeApproval> themeReplacements;
    themeReplacements.reserve(approvedThemes.size());
    for (const ms::ThemeApproval& approval : approvedThemes) {
        themeReplacements.push_back(ms::ThemeApproval{.id = intern(approval.id), .packageSha256 = approval.packageSha256});
    }
    storedThemes = std::move(themeReplacements);
    std::vector<ms::IconPackageApproval> iconReplacements;
    iconReplacements.reserve(approvedIconPackages.size());
    for (const ms::IconPackageApproval& approval : approvedIconPackages) {
        iconReplacements.push_back(ms::IconPackageApproval{.packageId = intern(approval.packageId), .packageSha256 = approval.packageSha256});
    }
    storedIconPackages = std::move(iconReplacements);
}

void ScreenDocument::setFontSheet(const ms::FontSheet& sheet) {
    std::vector<ms::FontApproval> replacements;
    replacements.reserve(sheet.fonts.size());
    for (const ms::FontApproval& font : sheet.fonts) {
        replacements.push_back(ms::FontApproval{.packageId    = intern(font.packageId),
                                                .pixelSize    = font.pixelSize,
                                                .firstPage    = font.firstPage,
                                                .pageCount    = font.pageCount,
                                                .layoutSha256 = font.layoutSha256});
    }
    fontPageWidth  = sheet.pageWidth;
    fontPageHeight = sheet.pageHeight;
    storedFonts    = std::move(replacements);
}

std::string_view ScreenDocument::internTarget(std::string_view stem) {
    if (role_.empty() || stem.empty()) {
        return intern(stem);
    }
    return intern(std::format("{}-{}", stem, role_));
}

void ScreenDocument::declareRoles(std::span<const std::string> names, std::string_view active) {
    std::vector<std::string_view> interned;
    interned.reserve(names.size());
    for (const std::string& name : names) {
        interned.push_back(intern(name));
    }
    roles_ = std::move(interned);
    role_  = intern(active);
}

void ScreenDocument::addNode(ms::CompiledNode node) {
    nodes_.push_back(std::move(node));
}

void ScreenDocument::setGlyphBound(std::size_t index, std::uint32_t bound) {
    nodes_.at(index).glyphBound = bound;
    if (index < mirrored_.size()) {
        mirrored_[index].glyphBound = bound;
    }
}

void ScreenDocument::arrangeMirrored() {
    mirrored_.clear();
    mirrored_.reserve(nodes_.size());
    for (const ms::CompiledNode& node : nodes_) {
        ms::CompiledNode other = node;
        other.bounds           = ms::reflectedAcross(node.bounds, surfaceWidth_);
        other.mirrored         = ms::mirrorsContent(node.payload);
        // Wide arithmetic: the reader arranges a package before `validate()` has bounded its coordinates.
        const std::int64_t shift  = static_cast<std::int64_t>(other.bounds.x) - node.bounds.x;
        const auto         offset = [shift](std::int32_t& value) {
            value = static_cast<std::int32_t>(value + shift);
        };
        const auto move = [&offset](ms::NodeRect& rect) {
            if (rect != ms::NodeRect{}) {
                offset(rect.x);
            }
        };
        if (auto* selection = std::get_if<ms::SelectionSpec>(&other.payload); selection != nullptr) {
            if (selection->popup != ms::NodeRect{}) {
                selection->popup = ms::reflectedAcross(selection->popup, surfaceWidth_);
            }
        } else if (auto* chart = std::get_if<ms::ChartSpec>(&other.payload); chart != nullptr) {
            move(chart->plot);
            std::vector<ms::ChartTick> across{chart->xTicks.begin(), chart->xTicks.end()};
            for (ms::ChartTick& tick : across) {
                offset(tick.position);
                move(tick.label);
            }
            std::vector<ms::ChartTick> up{chart->yTicks.begin(), chart->yTicks.end()};
            for (ms::ChartTick& tick : up) {
                move(tick.label);
            }
            chart->xTicks = internChartTicks(across);
            chart->yTicks = internChartTicks(up);
        } else if (auto* scale = std::get_if<ms::ScaleSpec>(&other.payload); scale != nullptr) {
            std::vector<ms::ScaleTick> ticks{scale->ticks.begin(), scale->ticks.end()};
            for (ms::ScaleTick& tick : ticks) {
                offset(tick.x0);
                offset(tick.x1);
                move(tick.label);
            }
            scale->ticks = internTicks(ticks);
        }
        mirrored_.push_back(std::move(other));
    }
}

void ScreenDocument::setFocus(std::span<const ms::FocusStop>       order,
                              std::string_view                     initial,
                              std::span<const ms::FocusNeighbours> neighbours,
                              std::span<const ms::FocusNeighbours> mirroredNeighbours) {
    focusOrder_.clear();
    for (const ms::FocusStop& stop : order) {
        focusOrder_.push_back({.nodeId = intern(stop.nodeId), .group = stop.group});
    }
    const auto interned = [this](std::span<const ms::FocusNeighbours> table) {
        std::vector<ms::FocusNeighbours> copy{table.begin(), table.end()};
        for (ms::FocusNeighbours& stop : copy) {
            stop.nodeId = intern(stop.nodeId);
        }
        return copy;
    };
    neighbours_         = interned(neighbours);
    mirroredNeighbours_ = interned(mirroredNeighbours);
    initialFocus_       = intern(initial);
}

void ScreenDocument::setRequiredSlots(std::span<const ms::RequiredSlot> slots) {
    requiredSlots_.clear();
    for (const ms::RequiredSlot& slot : slots) {
        requiredSlots_.push_back({.nodeId = intern(slot.nodeId), .kind = slot.kind});
    }
}

std::vector<ms::RequiredSlot> requiredSlotsOf(const ms::ScreenPackage& package) {
    std::vector<ms::RequiredSlot> slots;
    for (const ms::CompiledNode& node : package.nodes) {
        if (const auto kind = ms::slotKindOf(node.payload); kind.has_value()) {
            slots.push_back({.nodeId = node.id, .kind = *kind});
        }
    }
    return slots;
}

ms::ScreenPackage ScreenDocument::package() const noexcept {
    return ms::ScreenPackage{
        .id                    = id_,
        .schemaVersion         = mdux::evidence::kSchemaVersion,
        .surfaceWidth          = surfaceWidth_,
        .surfaceHeight         = surfaceHeight_,
        .approvedTextPackages  = approvedTextPackages_,
        .approvedImagePackages = storedImagePackages,
        .nodes                 = nodes_,
        .budget                = budget_,
        .approvedThemes        = storedThemes,
        .approvedIconPackages  = storedIconPackages,
        .fontSheet             = {.pageWidth = fontPageWidth, .pageHeight = fontPageHeight, .fonts = storedFonts},
        .mirroredNodes         = mirrored_,
        .focusOrder            = focusOrder_,
        .initialFocus          = initialFocus_,
        .neighbours            = neighbours_,
        .mirroredNeighbours    = mirroredNeighbours_,
        .requiresStatedQuality = requiresStatedQuality_,
        .showsPatientData      = showsPatientData_,
        .roles                 = roles_,
        .role                  = role_,
        .requiredSlots         = requiredSlots_
    };
}

// ---------------------------------------------------------------------------
// Building from a resolved layout
// ---------------------------------------------------------------------------

ScreenDocument buildPackage(const LayoutResult& layout, PackageInputs inputs) {
    if (!layout.ok()) {
        throw std::logic_error("buildPackage was given a layout that did not resolve: layout is a required gate");
    }

    ScreenDocument document;
    document.setHeader(inputs.id,
                       narrow(layout.surfaceWidth, "surface width"),
                       narrow(layout.surfaceHeight, "surface height"),
                       inputs.budget,
                       inputs.approvedTextPackages,
                       inputs.approvedImagePackages,
                       inputs.approvedThemes,
                       inputs.approvedIconPackages);
    document.setFontSheet(inputs.fontSheet);
    document.declareRoles(inputs.roles, inputs.role);

    for (const ResolvedNode& resolved : layout.nodes) {
        // The roles that may use the node (#550): a bit per name of the recipe's set. The semantic stage has refused a name
        // outside it, a repeat and an empty list, so a miss here is a gate that was bypassed.
        std::uint8_t gate = 0;
        for (const ast::Annotation& annotation : resolved.source.annotations) {
            if (annotation.name != "roles") {
                continue;
            }
            for (const ast::Field& argument : annotation.arguments) {
                const auto found = argument.value == nullptr ? inputs.roles.end() : std::ranges::find(inputs.roles, argument.value->text);
                if (found == inputs.roles.end()) {
                    throw std::logic_error("buildPackage met a role the recipe does not declare: semantic analysis is a required gate");
                }
                gate = static_cast<std::uint8_t>(gate | (1U << (found - inputs.roles.begin())));
            }
        }
        // The holder precedes its pages in paint order, so its 1-based position is already known.
        ms::PageRef page{};
        if (!resolved.pageOf.empty()) {
            const auto holder = std::ranges::find(layout.nodes, resolved.pageOf, &ResolvedNode::id);
            page              = {.owner = static_cast<std::uint16_t>(holder - layout.nodes.begin() + 1), .child = static_cast<std::uint8_t>(resolved.page)};
        }
        document.addNode(ms::CompiledNode{
            .id      = document.intern(resolved.id),
            .bounds  = ms::NodeRect{.x      = narrow(resolved.bounds.x, "node x"),
                                    .y      = narrow(resolved.bounds.y, "node y"),
                                    .width  = narrow(resolved.bounds.width, "node width"),
                                    .height = narrow(resolved.bounds.height, "node height")},
            .payload = payloadFor(resolved,
                                  document,
                                  inputs.charsets,
                                  inputs.symbols,
                                  inputs.units,
                                  inputs.fontRoles,
                                  narrow(layout.surfaceHeight, "surface height"),
                                  inputs.labelFont,
                                  inputs.numericTemplates,
                                  inputs.keyboards,
                                  inputs.dates,
                                  inputs.patients,
                                  inputs.pixelPitchMicrometres,
                                  inputs.texts),
            .page = page,
            .gate = gate
        });
    }
    document.arrangeMirrored();

    if (const auto valid = document.package().validate(); !valid.has_value()) {
        throw std::logic_error(std::format("the compiled screen does not satisfy its own schema: {}", ms::describe(valid.error())));
    }
    return document;
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

std::string writePackage(const ms::ScreenPackage& package) {
    if (const auto valid = package.validate(); !valid.has_value()) {
        throw std::logic_error(std::format("refusing to write a screen the schema rejects: {}", ms::describe(valid.error())));
    }

    if (package.direction != ms::LayoutDirection::LeftToRight) {
        throw std::logic_error("a screen artifact is written from its left-to-right arrangement");
    }
    std::vector<json::Value> nodes;
    nodes.reserve(package.nodes.size());
    for (const ms::CompiledNode& node : package.nodes) {
        json::Value entry = json::Value::emptyObject();
        put(entry, "bounds", writeRect(node.bounds));
        if (node.glyphBound != 0) {
            put(entry, "glyphBound", json::Value::unsignedInteger(node.glyphBound));
        }
        put(entry, "id", json::Value::string(std::string{node.id}));
        put(entry, "kind", json::Value::string(std::string{ms::kindName(node)}));
        // The right-to-left slot (ADR-056). Its content rule follows from the kind, so it is not stored.
        put(entry, "mirroredBounds", writeRect(ms::reflectedAcross(node.bounds, package.surfaceWidth)));
        // Written only for a node of a tab or page (#532), so every other screen keeps its bytes.
        if (node.page.owner != 0) {
            json::Value page = json::Value::emptyObject();
            put(page, "child", json::Value::unsignedInteger(node.page.child));
            put(page, "owner", json::Value::unsignedInteger(node.page.owner));
            put(entry, "page", std::move(page));
        }
        // The roles that may use a gated node, in the package's order (#550); omitted for a node of every role.
        if (node.gate != 0) {
            std::vector<json::Value> allowed;
            for (std::size_t role = 0; role < package.roles.size(); ++role) {
                if (((node.gate >> role) & 1U) != 0) {
                    allowed.push_back(json::Value::string(std::string{package.roles[role]}));
                }
            }
            put(entry, "roles", json::Value::array(std::move(allowed)));
        }
        put(entry, "spec", writeSpec(node.payload));
        nodes.push_back(std::move(entry));
    }

    json::Value budget = json::Value::emptyObject();
    put(budget, "maxCommands", json::Value::unsignedInteger(package.budget.maxCommands));
    put(budget, "maxIndices", json::Value::unsignedInteger(package.budget.maxIndices));
    put(budget, "maxVertices", json::Value::unsignedInteger(package.budget.maxVertices));

    json::Value root = json::Value::emptyObject();
    put(root, "approvedTextPackages", writeApprovals(package.approvedTextPackages));
    put(root, "approvedImagePackages", writeImageApprovals(package.approvedImagePackages));
    // Written only when the screen has themes, so a screen compiled without any is byte-identical
    // to what it was before #398 and its committed artifact does not move.
    if (!package.approvedThemes.empty()) {
        put(root, "approvedThemes", writeThemeApprovals(package.approvedThemes));
    }
    if (!package.approvedIconPackages.empty()) {
        put(root, "approvedIconPackages", writeIconApprovals(package.approvedIconPackages));
    }
    put(root, "budget", std::move(budget));
    // Written only for a screen drawing in several typography roles (#452).
    if (!package.fontSheet.fonts.empty()) {
        std::vector<json::Value> fonts;
        fonts.reserve(package.fontSheet.fonts.size());
        for (const ms::FontApproval& font : package.fontSheet.fonts) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "firstPage", json::Value::unsignedInteger(font.firstPage));
            put(entry, "layoutSha256", json::Value::string(hexOf(font.layoutSha256)));
            put(entry, "packageId", json::Value::string(std::string{font.packageId}));
            put(entry, "pageCount", json::Value::unsignedInteger(font.pageCount));
            put(entry, "pixelSize", json::Value::unsignedInteger(font.pixelSize));
            fonts.push_back(std::move(entry));
        }
        json::Value sheet = json::Value::emptyObject();
        put(sheet, "fonts", json::Value::array(std::move(fonts)));
        put(sheet, "pageHeight", json::Value::unsignedInteger(package.fontSheet.pageHeight));
        put(sheet, "pageWidth", json::Value::unsignedInteger(package.fontSheet.pageWidth));
        put(root, "fontSheet", std::move(sheet));
    }
    // Written for a screen with something to focus (ADR-060): its directions, and the order and initial focus it
    // declares, either of which may be empty.
    if (!package.focusOrder.empty() || !package.initialFocus.empty() || !package.neighbours.empty()) {
        const auto table = [](std::span<const ms::FocusNeighbours> stops) {
            std::vector<json::Value> entries;
            for (const ms::FocusNeighbours& stop : stops) {
                std::vector<json::Value> towards;
                for (const std::uint16_t next : stop.towards) {
                    towards.push_back(json::Value::integer(next == ms::noFocusNeighbour ? -1 : std::int64_t{next}));
                }
                json::Value entry = json::Value::emptyObject();
                put(entry, "node", json::Value::string(std::string{stop.nodeId}));
                put(entry, "part", json::Value::unsignedInteger(stop.part));
                put(entry, "towards", json::Value::array(std::move(towards)));
                if (stop.view != 0) {
                    put(entry, "view", json::Value::unsignedInteger(stop.view));
                }
                entries.push_back(std::move(entry));
            }
            return json::Value::array(std::move(entries));
        };
        std::vector<json::Value> order;
        for (const ms::FocusStop& stop : package.focusOrder) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "group", json::Value::unsignedInteger(stop.group));
            put(entry, "node", json::Value::string(std::string{stop.nodeId}));
            order.push_back(std::move(entry));
        }
        json::Value focus = json::Value::emptyObject();
        put(focus, "initial", json::Value::string(std::string{package.initialFocus}));
        put(focus, "mirroredNeighbours", table(package.mirroredNeighbours));
        put(focus, "neighbours", table(package.neighbours));
        put(focus, "order", json::Value::array(std::move(order)));
        put(root, "focus", std::move(focus));
    }
    put(root, "id", json::Value::string(std::string{package.id}));
    put(root, "kind", json::Value::string(std::string{ms::packageKind}));
    put(root, "nodes", json::Value::array(std::move(nodes)));
    // A role variant states its closed set and the role it is for (#550); every other screen keeps its bytes.
    if (!package.roles.empty()) {
        std::vector<json::Value> names;
        for (const std::string_view name : package.roles) {
            names.push_back(json::Value::string(std::string{name}));
        }
        put(root, "role", json::Value::string(std::string{package.role}));
        put(root, "roles", json::Value::array(std::move(names)));
    }
    // Written only when declared (ADR-094), so a screen without it keeps its bytes.
    if (!package.requiredSlots.empty()) {
        std::vector<json::Value> slots;
        for (const ms::RequiredSlot& slot : package.requiredSlots) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "node", json::Value::string(std::string{slot.nodeId}));
            put(entry, "slot", json::Value::string(std::string{ms::toWire(slot.kind)}));
            slots.push_back(std::move(entry));
        }
        put(root, "requiredSlots", json::Value::array(std::move(slots)));
    }
    // Written only when declared (ADR-063), so a screen without it keeps its bytes.
    if (package.requiresStatedQuality) {
        put(root, "requiresStatedQuality", json::Value::boolean(true));
    }
    put(root, "schemaVersion", json::Value::unsignedInteger(package.schemaVersion));
    // Likewise only when declared (ADR-082).
    if (package.showsPatientData) {
        put(root, "showsPatientData", json::Value::boolean(true));
    }
    put(root, "surfaceHeight", json::Value::integer(package.surfaceHeight));
    put(root, "surfaceWidth", json::Value::integer(package.surfaceWidth));

    auto written = json::write(root);
    if (!written.has_value()) {
        throw std::logic_error(std::format("canonical JSON refused the screen: {}", json::describe(written.error().code)));
    }
    return std::move(*written);
}

std::string writeGoldens(std::span<const GoldenReference> goldens) {
    std::vector<json::Value> entries;
    entries.reserve(goldens.size());
    for (const GoldenReference& golden : goldens) {
        std::vector<json::Value> checks;
        checks.reserve(golden.cvChecks.size());
        for (const CvCheck check : golden.cvChecks) {
            checks.push_back(json::Value::string(std::string{spell(check)}));
        }

        json::Value entry = json::Value::emptyObject();
        put(entry, "bounds", writeRect(golden.bounds));
        putName(entry, "colorToken", golden.colorToken);
        put(entry, "cvChecks", json::Value::array(std::move(checks)));
        put(entry, "nodeId", json::Value::string(golden.nodeId));
        putName(entry, "textKey", golden.textKey);
        entries.push_back(std::move(entry));
    }

    // An empty array rather than no file: ADR-012 makes all three outputs unconditional, because
    // `mdux_bake_artifact()` declares each as a build output and a skipped one breaks the
    // byte-comparison test rather than meaning "this screen pins nothing".
    auto written = json::write(json::Value::array(std::move(entries)));
    if (!written.has_value()) {
        throw std::logic_error(std::format("canonical JSON refused the golden references: {}", json::describe(written.error().code)));
    }
    return std::move(*written);
}


// ---------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------

namespace {

/// Where a read failure goes, and the file it names.
///
/// Every helper returns false or nullopt after reporting, so a caller stops at the first failure.
/// Deliberately not an accumulating pass like the authoring stages: those report on a source a
/// human is editing, where a list of problems saves round trips. This reads a generated, reviewed,
/// byte-compared artifact - if it is malformed at all, the first place it stops being canonical is
/// the actionable fact.
class Sink {
public:
    Sink(std::string file, std::vector<mdux::tools::cli::Diagnostic>& diagnostics) : file_{std::move(file)}, diagnostics_{&diagnostics} {}

    bool fail(std::string_view code, std::string message, std::string fixHint = {}) const {
        diagnostics_->push_back(mdux::tools::cli::Diagnostic{.file     = file_,
                                                             .code     = std::string{code},
                                                             .severity = mdux::tools::cli::Severity::Error,
                                                             .message  = std::move(message),
                                                             .fixHint  = std::move(fixHint)});
        return false;
    }

private:
    std::string                                file_;
    std::vector<mdux::tools::cli::Diagnostic>* diagnostics_;
};

/// Checks that `value` is an object and carries no member outside `allowed`.
///
/// Rejecting an unknown member is the fail-closed direction for a reviewed artifact: a member this
/// reader ignored would be one a reviewer believed was doing something.
[[nodiscard]] bool expectObject(const json::Value& value, std::string_view what, std::span<const std::string_view> allowed, const Sink& sink) {
    if (value.kind() != json::Value::Kind::Object) {
        return sink.fail(memberWrong, std::format("{} is not an object", what));
    }
    for (const json::Member& member : value.members()) {
        if (std::ranges::find(allowed, member.key) == allowed.end()) {
            return sink.fail(memberUnknown,
                             std::format("{} carries a member '{}' the compiled-screen format does not define", what, member.key),
                             "the format is fixed by ADR-012; a member that is not in it means the file was hand-edited or written by "
                             "another tool");
        }
    }
    return true;
}

[[nodiscard]] std::optional<std::string> readName(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const json::Value* member = object.find(key);
    if (member == nullptr) {
        return std::string{};
    }
    const auto text = member->asString();
    if (!text.has_value()) {
        sink.fail(memberWrong, std::format("{} member '{}' is not a string", what, key));
        return std::nullopt;
    }
    return std::string{*text};
}

[[nodiscard]] std::optional<mdux::evidence::Digest> readDigest(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const json::Value* member = object.find(key);
    if (member == nullptr) {
        sink.fail(memberWrong, std::format("{} is missing the member '{}'", what, key));
        return std::nullopt;
    }
    const auto text = member->asString();
    if (!text.has_value()) {
        sink.fail(memberWrong, std::format("{} member '{}' is not a string", what, key));
        return std::nullopt;
    }
    auto digest = mdux::evidence::digestFromHex(*text);
    if (!digest.has_value()) {
        sink.fail(memberWrong, std::format("{} member '{}' is not 64 lowercase hexadecimal digits", what, key));
        return std::nullopt;
    }
    return *digest;
}

[[nodiscard]] std::optional<std::int64_t> readInteger(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const json::Value* member = object.find(key);
    if (member == nullptr) {
        sink.fail(memberWrong, std::format("{} is missing the member '{}'", what, key));
        return std::nullopt;
    }
    const auto number = member->asInt();
    if (!number.has_value()) {
        sink.fail(memberWrong, std::format("{} member '{}' is not an integer", what, key));
        return std::nullopt;
    }
    return *number;
}

[[nodiscard]] std::optional<std::int32_t> readInt32(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const auto number = readInteger(object, key, what, sink);
    if (!number.has_value()) {
        return std::nullopt;
    }
    if (*number < std::numeric_limits<std::int32_t>::min() || *number > std::numeric_limits<std::int32_t>::max()) {
        sink.fail(memberWrong, std::format("{} member '{}' is {}, which a compiled screen cannot carry", what, key, *number));
        return std::nullopt;
    }
    return static_cast<std::int32_t>(*number);
}

[[nodiscard]] std::optional<std::uint32_t> readUInt32(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const auto number = readInteger(object, key, what, sink);
    if (!number.has_value()) {
        return std::nullopt;
    }
    if (*number < 0 || *number > std::numeric_limits<std::uint32_t>::max()) {
        sink.fail(memberWrong, std::format("{} member '{}' is {}, which is outside a draw budget's range", what, key, *number));
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(*number);
}

/// Both repeat durations, or neither; their bounds are `validate()`'s to check.
[[nodiscard]] std::optional<ms::HoldRepeat> readRepeat(const json::Value& spec, std::string_view what, const Sink& sink) {
    ms::HoldRepeat repeat{};
    if (spec.find("repeatDelayMs") == nullptr && spec.find("repeatIntervalMs") == nullptr) {
        return repeat;
    }
    const auto delay    = readUInt32(spec, "repeatDelayMs", what, sink);
    const auto interval = readUInt32(spec, "repeatIntervalMs", what, sink);
    if (!delay.has_value() || !interval.has_value()) {
        return std::nullopt;
    }
    repeat.delayMs    = *delay;
    repeat.intervalMs = *interval;
    return repeat;
}

/// `writeTransition()`'s members read back: all three of a transition, or none.
[[nodiscard]] std::optional<std::pair<ms::TransitionSpec, std::string_view>>
readTransition(ScreenDocument& document, const json::Value& spec, std::string_view what, const Sink& sink) {
    std::pair<ms::TransitionSpec, std::string_view> read{};
    const auto asked = readName(spec, "animationRequirement", what, sink);
    if (!asked.has_value()) {
        return std::nullopt;
    }
    read.second = document.intern(*asked);
    if (spec.find("transitionKind") == nullptr && spec.find("transitionDurationMs") == nullptr && spec.find("transitionEasing") == nullptr) {
        return read;
    }
    const auto kind     = readName(spec, "transitionKind", what, sink);
    const auto easing   = readName(spec, "transitionEasing", what, sink);
    const auto duration = readUInt32(spec, "transitionDurationMs", what, sink);
    if (!kind.has_value() || !easing.has_value() || !duration.has_value()) {
        return std::nullopt;
    }
    const auto knownKind   = ms::transitionKindFromWire(*kind);
    const auto knownEasing = ms::easingFromWire(*easing);
    if (!knownKind.has_value() || !knownEasing.has_value() || !ms::isTransitionDuration(*duration)) {
        sink.fail(memberWrong, std::format("{} declares a transition outside its closed sets", what));
        return std::nullopt;
    }
    read.first = {.kind = *knownKind, .durationMs = static_cast<std::uint16_t>(*duration), .easing = *knownEasing};
    return read;
}

/// `putNavigation()`'s members read back; a control with none navigates nowhere.
[[nodiscard]] std::optional<ms::NavigationSpec>
readNavigation(ScreenDocument& document, const json::Value& spec, std::string_view what, const Sink& sink) {
    ms::NavigationSpec navigation{};
    const auto action = readName(spec, "navigationAction", what, sink);
    const auto target = readName(spec, "navigationTarget", what, sink);
    const auto moving = readTransition(document, spec, what, sink);
    if (!action.has_value() || !target.has_value() || !moving.has_value()) {
        return std::nullopt;
    }
    if (!action->empty()) {
        const auto known = ms::navigationActionFromWire(*action);
        if (!known.has_value()) {
            sink.fail(memberWrong, std::format("{} declares a navigation outside its closed set", what));
            return std::nullopt;
        }
        navigation.action = *known;
    }
    navigation.target     = document.intern(*target);
    navigation.transition = moving->first;
    return navigation;
}

/// A node's `fontIndex`, absent meaning 0, the Body font (#452).
[[nodiscard]] std::optional<std::uint8_t> readFontIndex(const json::Value& object, std::string_view what, const Sink& sink) {
    if (object.find("fontIndex") == nullptr) {
        return std::uint8_t{0};
    }
    const auto number = readUInt32(object, "fontIndex", what, sink);
    if (!number.has_value()) {
        return std::nullopt;
    }
    // The writer omits 0, so a written 0 is not canonical.
    if (*number == 0 || *number >= ms::maxScreenFonts) {
        sink.fail(memberWrong, std::format("{} member 'fontIndex' is {}, which names no font of a sheet", what, *number));
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(*number);
}

/// A list-valued spec member, absent meaning empty.
/// Reads a resolved charset back, or nothing when the member is absent - which is a node that
/// narrowed nothing, exactly as an absent name is a name it does not have.
///
/// Every range is checked against what a code point *is*, before one becomes a `char32_t`. Two
/// shapes, and they fail differently:
///
/// - A value outside 0..U+10FFFF. `char32_t` is unsigned, so a negative `first` cast into one would
///   arrive as a range near the top of the plane - a set the node never declared, silently, in the
///   one file that is supposed to make the set reviewable.
/// - A range admitting a surrogate. Those survive the cast intact, so nothing is lost quietly; what
///   is lost is the diagnostic. `ScreenPackage::validate()` refuses both shapes, but as `SCP005`
///   "the screen the file describes is not valid" - which names neither the member nor the value,
///   and this function's whole reason for existing is that it can name both.
///
/// The surrogate test is the *overlap* `validate()` uses rather than a test on each endpoint, and
/// the difference is not pedantic: `0..65535` contains the whole block while neither end is in it.
[[nodiscard]] std::optional<std::vector<mdux::font::CharsetRange>>
readRanges(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const json::Value* member = object.find(key);
    if (member == nullptr) {
        return std::vector<mdux::font::CharsetRange>{};
    }
    if (member->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, std::format("{} member '{}' is not an array", what, key));
        return std::nullopt;
    }
    std::vector<mdux::font::CharsetRange> ranges;
    ranges.reserve(member->elements().size());
    for (const json::Value& element : member->elements()) {
        static constexpr std::array<std::string_view, 2> allowed{"first", "last"};
        if (!expectObject(element, std::format("{} member '{}'", what, key), allowed, sink)) {
            return std::nullopt;
        }
        const auto first = readInteger(element, "first", what, sink);
        const auto last  = readInteger(element, "last", what, sink);
        if (!first.has_value() || !last.has_value()) {
            return std::nullopt;
        }
        for (const std::int64_t point : {*first, *last}) {
            if (point < 0 || point > static_cast<std::int64_t>(mdux::font::maxCodePoint)) {
                sink.fail(memberWrong, std::format("{} member '{}' names {}, which is past the last Unicode scalar value", what, key, point));
                return std::nullopt;
            }
        }
        if (*first <= static_cast<std::int64_t>(mdux::font::surrogateLast) && *last >= static_cast<std::int64_t>(mdux::font::surrogateFirst)) {
            sink.fail(
                memberWrong,
                std::format("{} member '{}' names the range {}..{}, which admits a surrogate and so is not a set of characters", what, key, *first, *last));
            return std::nullopt;
        }
        ranges.push_back(mdux::font::CharsetRange{.first = static_cast<char32_t>(*first), .last = static_cast<char32_t>(*last)});
    }
    return ranges;
}

[[nodiscard]] std::optional<std::vector<std::string>> readNames(const json::Value& object, std::string_view key, std::string_view what, const Sink& sink) {
    const json::Value* member = object.find(key);
    if (member == nullptr) {
        return std::vector<std::string>{};
    }
    if (member->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, std::format("{} member '{}' is not an array", what, key));
        return std::nullopt;
    }
    std::vector<std::string> names;
    names.reserve(member->elements().size());
    for (const json::Value& element : member->elements()) {
        const auto text = element.asString();
        if (!text.has_value()) {
            sink.fail(memberWrong, std::format("{} member '{}' holds a value that is not a string", what, key));
            return std::nullopt;
        }
        names.emplace_back(*text);
    }
    return names;
}

[[nodiscard]] std::optional<ms::NodeRect> readRect(const json::Value& node, std::string_view what, const Sink& sink, std::string_view name = "bounds") {
    static constexpr std::array<std::string_view, 4> allowed{"height", "width", "x", "y"};
    const json::Value*                               member = node.find(name);
    if (member == nullptr) {
        sink.fail(memberWrong, std::format("{} is missing the member '{}'", what, name));
        return std::nullopt;
    }
    if (!expectObject(*member, std::format("{} {}", what, name), allowed, sink)) {
        return std::nullopt;
    }
    const auto x      = readInt32(*member, "x", what, sink);
    const auto y      = readInt32(*member, "y", what, sink);
    const auto width  = readInt32(*member, "width", what, sink);
    const auto height = readInt32(*member, "height", what, sink);
    if (!x.has_value() || !y.has_value() || !width.has_value() || !height.has_value()) {
        return std::nullopt;
    }
    return ms::NodeRect{.x = *x, .y = *y, .width = *width, .height = *height};
}

[[nodiscard]] std::optional<std::span<const ms::ScaleZone>>
readZones(const json::Value& object, std::string_view what, ScreenDocument& document, const Sink& sink) {
    const json::Value* member = object.find("zones");
    if (member == nullptr || member->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, std::format("{} member 'zones' is missing or is not an array", what));
        return std::nullopt;
    }
    static constexpr std::array<std::string_view, 3> allowed{"colorToken", "high", "low"};
    std::vector<ms::ScaleZone>                       zones;
    for (const json::Value& element : member->elements()) {
        if (!expectObject(element, std::format("{} zone", what), allowed, sink)) {
            return std::nullopt;
        }
        const auto colorToken = readName(element, "colorToken", what, sink);
        const auto high       = readInteger(element, "high", what, sink);
        const auto low        = readInteger(element, "low", what, sink);
        if (!colorToken || !high || !low) {
            return std::nullopt;
        }
        zones.push_back({.low = *low, .high = *high, .colorToken = document.intern(*colorToken)});
    }
    return document.internZones(zones);
}

[[nodiscard]] std::optional<std::span<const ms::ScaleTick>>
readTicks(const json::Value& object, std::string_view what, ScreenDocument& document, const Sink& sink) {
    const json::Value* member = object.find("ticks");
    if (member == nullptr || member->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, std::format("{} member 'ticks' is missing or is not an array", what));
        return std::nullopt;
    }
    static constexpr std::array<std::string_view, 5> allowed{"label", "line", "major", "pattern", "value"};
    std::vector<ms::ScaleTick>                       ticks;
    for (const json::Value& element : member->elements()) {
        if (!expectObject(element, std::format("{} tick", what), allowed, sink)) {
            return std::nullopt;
        }
        const json::Value* line  = element.find("line");
        const json::Value* major = element.find("major");
        const auto         value = readInteger(element, "value", what, sink);
        if (line == nullptr || line->kind() != json::Value::Kind::Array || line->elements().size() != 4 || major == nullptr || !major->asBool().has_value() || !value) {
            sink.fail(memberWrong, std::format("{} holds a tick that is not a value, a line of four numbers and a major flag", what));
            return std::nullopt;
        }
        std::array<std::int32_t, 4> ends{};
        for (std::size_t index = 0; index < ends.size(); ++index) {
            const auto number = line->elements()[index].asInt();
            if (!number.has_value() || *number < std::numeric_limits<std::int32_t>::min() || *number > std::numeric_limits<std::int32_t>::max()) {
                sink.fail(memberWrong, std::format("{} holds a tick line that is not four 32-bit numbers", what));
                return std::nullopt;
            }
            ends[index] = static_cast<std::int32_t>(*number);
        }
        ms::ScaleTick tick{.value = *value, .x0 = ends[0], .y0 = ends[1], .x1 = ends[2], .y1 = ends[3], .major = *major->asBool()};
        if (element.find("pattern") != nullptr) {
            const auto pattern = readName(element, "pattern", what, sink);
            const json::Value* box = element.find("label");
            static constexpr std::array<std::string_view, 4> corners{"height", "width", "x", "y"};
            if (!pattern || box == nullptr || !expectObject(*box, std::format("{} tick label", what), corners, sink)) {
                sink.fail(memberWrong, std::format("{} holds a numbered tick without its label box", what));
                return std::nullopt;
            }
            const auto x      = readInt32(*box, "x", what, sink);
            const auto y      = readInt32(*box, "y", what, sink);
            const auto width  = readInt32(*box, "width", what, sink);
            const auto height = readInt32(*box, "height", what, sink);
            if (!x || !y || !width || !height) {
                return std::nullopt;
            }
            tick.pattern = document.intern(*pattern);
            tick.label   = ms::NodeRect{.x = *x, .y = *y, .width = *width, .height = *height};
        }
        ticks.push_back(tick);
    }
    return document.internTicks(ticks);
}

/// A chart axis's ticks: each a value, a pixel position, and the box and pattern of its number.
[[nodiscard]] std::optional<std::span<const ms::ChartTick>>
readChartTicks(const json::Value& object, std::string_view key, std::string_view what, ScreenDocument& document, const Sink& sink) {
    const json::Value* member = object.find(key);
    if (member == nullptr || member->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, std::format("{} member '{}' is missing or is not an array", what, key));
        return std::nullopt;
    }
    static constexpr std::array<std::string_view, 4> allowed{"label", "pattern", "position", "value"};
    static constexpr std::array<std::string_view, 4> corners{"height", "width", "x", "y"};
    std::vector<ms::ChartTick>                       ticks;
    for (const json::Value& element : member->elements()) {
        if (!expectObject(element, std::format("{} tick", what), allowed, sink)) {
            return std::nullopt;
        }
        const auto         value    = readInteger(element, "value", what, sink);
        const auto         position = readInt32(element, "position", what, sink);
        const auto         pattern  = readName(element, "pattern", what, sink);
        const json::Value* box      = element.find("label");
        if (!value || !position || !pattern || box == nullptr || !expectObject(*box, std::format("{} tick label", what), corners, sink)) {
            sink.fail(memberWrong, std::format("{} holds a tick that is not a value, a position, a pattern and a label box", what));
            return std::nullopt;
        }
        const auto x      = readInt32(*box, "x", what, sink);
        const auto y      = readInt32(*box, "y", what, sink);
        const auto width  = readInt32(*box, "width", what, sink);
        const auto height = readInt32(*box, "height", what, sink);
        if (!x || !y || !width || !height) {
            return std::nullopt;
        }
        ticks.push_back({.value    = *value,
                         .position = *position,
                         .label    = ms::NodeRect{.x = *x, .y = *y, .width = *width, .height = *height},
                         .pattern  = document.intern(*pattern)});
    }
    return document.internChartTicks(ticks);
}

/// A symbol's rectangles, each `[x, y, width, height]` within 16 bits. Whether they lie inside the
/// node is `ScreenPackage::validate()`'s question.
[[nodiscard]] std::optional<std::vector<ms::IconRect>> readIconRects(const json::Value& object,
                                                                      std::string_view   what,
                                                                      const Sink&        sink,
                                                                      std::string_view   name = "rects") {
    const json::Value* member = object.find(name);
    if (member == nullptr || member->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, std::format("{} member '{}' is missing or is not an array", what, name));
        return std::nullopt;
    }
    std::vector<ms::IconRect> rects;
    rects.reserve(member->elements().size());
    for (const json::Value& element : member->elements()) {
        std::array<std::uint16_t, 4> parts{};
        bool                         ok = element.kind() == json::Value::Kind::Array && element.elements().size() == parts.size();
        for (std::size_t index = 0; ok && index < parts.size(); ++index) {
            const auto number = element.elements()[index].asUInt();
            ok                = number.has_value() && *number <= std::numeric_limits<std::uint16_t>::max();
            if (ok) {
                parts[index] = static_cast<std::uint16_t>(*number);
            }
        }
        if (!ok) {
            sink.fail(memberWrong, std::format("{} member '{}' holds an entry that is not [x, y, width, height]", what, name));
            return std::nullopt;
        }
        rects.push_back(ms::IconRect{.x = parts[0], .y = parts[1], .width = parts[2], .height = parts[3]});
    }
    return rects;
}

/**
 * @brief Reads one node's `spec` into the payload its `kind` names.
 *
 * Every name is read as optional here, and that is not laxity: which names a component *must*
 * declare is fixed by the dictionary and enforced by `validatePayload()`, which runs over the whole
 * package a few lines later. Listing the required ones again in this reader would be a second
 * authority on the same question, free to drift from the first.
 */
[[nodiscard]] bool
readSpec(const json::Value& node, std::string_view kind, std::string_view what, ScreenDocument& document, ms::NodePayload& payload, const Sink& sink) {
    const json::Value* spec = node.find("spec");
    if (spec == nullptr) {
        return sink.fail(memberWrong, std::format("{} is missing the member 'spec'", what));
    }
    const std::string where = std::format("{} spec", what);

    // One list per kind, in the order `writeSpec()` writes them. The round-trip scenario in
    // PackageTests executes both directions over one screen, which is what keeps these in step -
    // an assertion on either half alone could not.
    static constexpr std::array<std::string_view, 1> panelMembers{"colorToken"};
    static constexpr std::array<std::string_view, 3> labelMembers{"colorToken", "fontIndex", "textKey"};
    static constexpr std::array<std::string_view, 2> clockMembers{"fontIndex", "format"};
    static constexpr std::array<std::string_view, 4> durationMembers{"colorToken", "format", "requirement", "source"};
    static constexpr std::array<std::string_view, 1> imageMembers{"source"};
    static constexpr std::array<std::string_view, 4> messageMembers{"colorToken", "requirement", "source", "textKey"};
    static constexpr std::array<std::string_view, 1> viewportMembers{"streamSource"};
    static constexpr std::array<std::string_view, 2> traceMembers{"colorToken", "streamSource"};
    static constexpr std::array<std::string_view, 11> buttonMembers{"colorToken",           "labelKey",         "navigationAction",     "navigationTarget",
                                                                  "repeatDelayMs",        "repeatIntervalMs", "requirement",          "source",
                                                                  "transitionDurationMs", "transitionEasing", "transitionKind"};
    static constexpr std::array<std::string_view, 4> criticalMembers{"colorToken", "labelKey", "onPress", "requirement"};
    static constexpr std::array<std::string_view, 7> numericMembers{"colorToken", "fontIndex", "pattern", "requirement", "source", "templateId", "unit"};
    static constexpr std::array<std::string_view, 4> statusMembers{"colorTokens", "requirement", "source", "stateKeys"};
    static constexpr std::array<std::string_view, 8> inputMembers{"charset", "charsetRanges", "colorToken", "maxLength", "requirement", "source", "lines", "masked"};

    static constexpr std::array<std::string_view, 5> paragraphMembers{"colorToken", "maxLines", "overflow", "requirement", "textKey"};
    static constexpr std::array<std::string_view, 3> dividerMembers{"colorToken", "orientation", "requirement"};

    static constexpr std::array<std::string_view, 5> iconMembers{"colorToken", "directional", "iconId", "rects", "requirement"};

    // Interns one spec name. The member set has already been checked by `expectObject()` on the
    // branch that calls this, so what remains is reading the names the kind admits.
    const auto name = [&](std::string_view key) -> std::optional<std::string_view> {
        const auto text = readName(*spec, key, where, sink);
        if (!text.has_value()) {
            return std::nullopt;
        }
        return document.intern(*text);
    };

    if (kind == "Panel") {
        if (!expectObject(*spec, where, panelMembers, sink)) {
            return false;
        }
        const auto colorToken = name("colorToken");
        if (!colorToken.has_value()) {
            return false;
        }
        payload = ms::PanelSpec{.colorToken = *colorToken};
        return true;
    }
    if (kind == "Label") {
        if (!expectObject(*spec, where, labelMembers, sink)) {
            return false;
        }
        const auto textKey    = name("textKey");
        const auto colorToken = name("colorToken");
        if (!textKey.has_value() || !colorToken.has_value()) {
            return false;
        }
        const auto fontIndex = readFontIndex(*spec, where, sink);
        if (!fontIndex.has_value()) {
            return false;
        }
        payload = ms::LabelSpec{.textKey = *textKey, .colorToken = *colorToken, .fontIndex = *fontIndex};
        return true;
    }
    if (kind == "Clock") {
        if (!expectObject(*spec, where, clockMembers, sink)) {
            return false;
        }
        const auto format = name("format");
        if (!format.has_value()) {
            return false;
        }
        // A spelling outside the set fails the read rather than becoming `Unspecified`. The two are
        // different faults - a package written by another tool versus one this reader mangled - and
        // only refusing here keeps them apart.
        const auto clockFormat = ms::clockFormatFromWire(*format);
        if (!clockFormat.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'format' names unknown ClockFormat '{}'", where, *format));
        }
        const auto fontIndex = readFontIndex(*spec, where, sink);
        if (!fontIndex.has_value()) {
            return false;
        }
        payload = ms::ClockSpec{.format = *clockFormat, .fontIndex = *fontIndex};
        return true;
    }
    if (const auto durationKind = ms::durationKindFromWire(kind); durationKind.has_value()) {
        if (!expectObject(*spec, where, durationMembers, sink)) {
            return false;
        }
        const auto colorToken = name("colorToken");
        const auto format     = name("format");
        const auto source     = name("source");
        if (!colorToken.has_value() || !format.has_value() || !source.has_value()) {
            return false;
        }
        const auto durationFormat = ms::durationFormatFromWire(*format);
        if (!durationFormat.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'format' names unknown DurationFormat '{}'", where, *format));
        }
        std::string_view requirement;
        if (spec->find("requirement") != nullptr) {
            const auto written = name("requirement");
            if (!written.has_value()) {
                return false;
            }
            requirement = *written;
        }
        payload = ms::DurationSpec{
            .requirement = requirement, .source = *source, .colorToken = *colorToken, .kind = *durationKind, .format = *durationFormat};
        return true;
    }
    if (kind == "Message") {
        if (!expectObject(*spec, where, messageMembers, sink)) {
            return false;
        }
        const auto textKey     = name("textKey");
        const auto source      = name("source");
        const auto colorToken  = name("colorToken");
        const auto requirement = name("requirement");
        if (!textKey.has_value() || !source.has_value() || !colorToken.has_value() || !requirement.has_value()) {
            return false;
        }
        payload = ms::MessageSpec{.textKey = *textKey, .source = *source, .colorToken = *colorToken, .requirement = *requirement};
        return true;
    }
    if (kind == "Image") {
        if (!expectObject(*spec, where, imageMembers, sink)) {
            return false;
        }
        const auto source = name("source");
        if (!source.has_value()) {
            return false;
        }
        payload = ms::ImageSpec{.source = *source};
        return true;
    }
    if (kind == "VulkanViewport") {
        if (!expectObject(*spec, where, viewportMembers, sink)) {
            return false;
        }
        const auto streamSource = name("streamSource");
        if (!streamSource.has_value()) {
            return false;
        }
        payload = ms::VulkanViewportSpec{.streamSource = *streamSource};
        return true;
    }
    if (kind == "SweepWaveform") {
        static constexpr std::array<std::string_view, 15> sweepMembers{"amplitudeMin", "colorTokens",  "eraseBar",    "fractionDigits", "grid",
                                                                      "gridAmplitude", "gridTimeMs",  "labelKeys",   "pixelPitchUm",   "requirement",
                                                                      "squareMm",      "streamSources", "sweepMs",   "unit",           "unitId"};
        if (!expectObject(*spec, where, sweepMembers, sink)) {
            return false;
        }
        const auto gridName      = name("grid");
        const auto requirement   = name("requirement");
        const auto streamSources = readNames(*spec, "streamSources", where, sink);
        const auto labelKeys     = readNames(*spec, "labelKeys", where, sink);
        const auto colorTokens   = readNames(*spec, "colorTokens", where, sink);
        const auto eraseBar      = readInt32(*spec, "eraseBar", where, sink);
        const auto sweepMs       = readUInt32(*spec, "sweepMs", where, sink);
        if (!gridName || !requirement || !streamSources || !labelKeys || !colorTokens || !eraseBar || !sweepMs) {
            return false;
        }
        const auto grid = ms::waveformGridFromWire(*gridName);
        if (!grid.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'grid' is not a waveform grid", where));
        }
        ms::SweepSpec read{.requirement = *requirement, .sweepMs = *sweepMs, .eraseBar = *eraseBar, .grid = *grid};
        if (*grid == ms::WaveformGrid::Calibrated) {
            const auto unit     = name("unit");
            const auto unitId   = name("unitId");
            const auto low      = readInteger(*spec, "amplitudeMin", where, sink);
            const auto fraction = readInteger(*spec, "fractionDigits", where, sink);
            const auto step     = readInteger(*spec, "gridAmplitude", where, sink);
            const auto time     = readUInt32(*spec, "gridTimeMs", where, sink);
            const auto pitch    = readUInt32(*spec, "pixelPitchUm", where, sink);
            const auto square   = readUInt32(*spec, "squareMm", where, sink);
            if (!unit || !unitId || !low || !fraction || !step || !time || !pitch || !square) {
                return false;
            }
            if (*fraction < 0 || *fraction > static_cast<std::int64_t>(ms::maxSweepFraction)) {
                return sink.fail(memberWrong, std::format("{} member 'fractionDigits' is not 0 to {}", where, ms::maxSweepFraction));
            }
            read.amplitudeMin   = *low;
            read.fractionDigits = static_cast<std::uint8_t>(*fraction);
            read.gridAmplitude  = *step;
            read.gridTimeMs     = *time;
            read.pixelPitchUm   = *pitch;
            read.squareMm       = *square;
            read.unit           = *unit;
            read.unitId         = *unitId;
        }
        read.streamSources = document.internList(*streamSources);
        read.labelKeys     = document.internList(*labelKeys);
        read.colorTokens   = document.internList(*colorTokens);
        payload            = read;
        return true;
    }
    if (kind == "SignalTrace") {
        if (!expectObject(*spec, where, traceMembers, sink)) {
            return false;
        }
        const auto streamSource = name("streamSource");
        const auto colorToken   = name("colorToken");
        if (!streamSource.has_value() || !colorToken.has_value()) {
            return false;
        }
        payload = ms::SignalTraceSpec{.streamSource = *streamSource, .colorToken = *colorToken};
        return true;
    }
    if (kind == "Button") {
        if (!expectObject(*spec, where, buttonMembers, sink)) {
            return false;
        }
        const auto labelKey    = name("labelKey");
        const auto colorToken  = name("colorToken");
        const auto source      = name("source");
        const auto requirement = name("requirement");
        if (!labelKey.has_value() || !colorToken.has_value() || !source.has_value() || !requirement.has_value()) {
            return false;
        }
        const auto repeat     = readRepeat(*spec, where, sink);
        const auto navigation = readNavigation(document, *spec, where, sink);
        if (!repeat.has_value() || !navigation.has_value()) {
            return false;
        }
        payload = ms::ButtonSpec{.labelKey    = *labelKey,
                                 .colorToken  = *colorToken,
                                 .source      = *source,
                                 .requirement = *requirement,
                                 .repeat      = *repeat,
                                 .navigation  = *navigation};
        return true;
    }
    if (kind == "IconButton") {
        static constexpr std::array<std::string_view, 17> iconButtonMembers{"colorToken",
                                                                            "directional",
                                                                            "iconHeight",
                                                                            "iconId",
                                                                            "iconWidth",
                                                                            "labelKey",
                                                                            "placement",
                                                                            "rects",
                                                                            "repeatDelayMs",
                                                                            "repeatIntervalMs",
                                                                            "requirement",
                                                                            "source",
                                                                            "navigationAction",
                                                                            "navigationTarget",
                                                                            "transitionDurationMs",
                                                                            "transitionEasing",
                                                                            "transitionKind"};
        if (!expectObject(*spec, where, iconButtonMembers, sink)) {
            return false;
        }
        const auto         labelKey    = name("labelKey");
        const auto         colorToken  = name("colorToken");
        const auto         source      = name("source");
        const auto         requirement = name("requirement");
        const auto         iconId      = name("iconId");
        const auto         written     = name("placement");
        const auto         rects       = readIconRects(*spec, where, sink);
        const auto         width       = readUInt32(*spec, "iconWidth", where, sink);
        const auto         height      = readUInt32(*spec, "iconHeight", where, sink);
        const auto         repeat      = readRepeat(*spec, where, sink);
        const auto         navigation  = readNavigation(document, *spec, where, sink);
        const json::Value* flag        = spec->find("directional");
        const auto         directional = flag != nullptr ? flag->asBool() : decltype(flag->asBool()){};
        if (!labelKey || !colorToken || !source || !requirement || !iconId || !written || !rects || !width || !height || !repeat || !navigation) {
            return false;
        }
        const auto placement = ms::labelPlacementFromWire(*written);
        if (!placement.has_value() || flag == nullptr || !directional.has_value() || *width > ms::maxIconExtent || *height > ms::maxIconExtent) {
            return sink.fail(memberWrong, std::format("{} names an unknown label placement, symbol extent or 'directional'", where));
        }
        payload = ms::IconButtonSpec{.labelKey    = *labelKey,
                                     .colorToken  = *colorToken,
                                     .source      = *source,
                                     .requirement = *requirement,
                                     .placement   = *placement,
                                     .iconId      = *iconId,
                                     .directional = *directional,
                                     .iconWidth   = static_cast<std::uint16_t>(*width),
                                     .iconHeight  = static_cast<std::uint16_t>(*height),
                                     .rects       = document.internIconRects(*rects),
                                     .repeat      = *repeat,
                                     .navigation  = *navigation};
        return true;
    }
    if (kind == "Card") {
        static constexpr std::array<std::string_view, 3> cardMembers{"colorToken", "stroke", "titleKey"};
        if (!expectObject(*spec, where, cardMembers, sink)) {
            return false;
        }
        const auto colorToken = name("colorToken");
        const auto stroke     = readUInt32(*spec, "stroke", where, sink);
        const auto titleKey   = name("titleKey");
        if (!colorToken || !stroke || !titleKey) {
            return false;
        }
        if (*stroke > std::numeric_limits<std::uint8_t>::max()) {
            return sink.fail(memberWrong, std::format("{} member 'stroke' is not a stroke width", where));
        }
        payload = ms::CardSpec{.titleKey = *titleKey, .colorToken = *colorToken, .stroke = static_cast<std::uint8_t>(*stroke)};
        return true;
    }
    if (const auto pagedKind = ms::pagedKindFromWire(kind); pagedKind.has_value()) {
        const bool titled = ms::pagedTitled(*pagedKind);
        const bool wizard = *pagedKind == ms::PagedKind::Wizard;
        static constexpr std::array<std::string_view, 3> tabsMembers{"requirement", "source", "tabKeys"};
        static constexpr std::array<std::string_view, 3> pagerMembers{"pages", "requirement", "source"};
        static constexpr std::array<std::string_view, 7> wizardMembers{
            "animationRequirement", "requirement", "source", "stepKeys", "transitionDurationMs", "transitionEasing", "transitionKind"};
        if (!expectObject(*spec,
                          where,
                          wizard   ? std::span<const std::string_view>{wizardMembers}
                          : titled ? std::span<const std::string_view>{tabsMembers}
                                   : std::span<const std::string_view>{pagerMembers},
                          sink)) {
            return false;
        }
        const auto requirement = name("requirement");
        const auto source      = name("source");
        if (!requirement || !source) {
            return false;
        }
        ms::PagedSpec paged{.kind = *pagedKind, .source = *source, .requirement = *requirement};
        if (wizard) {
            const auto moving = readTransition(document, *spec, where, sink);
            if (!moving) {
                return false;
            }
            paged.transition = moving->first;
        }
        if (titled) {
            const auto keys = readNames(*spec, wizard ? "stepKeys" : "tabKeys", where, sink);
            if (!keys) {
                return false;
            }
            paged.tabKeys = document.internList(*keys);
        } else {
            const auto pages = readUInt32(*spec, "pages", where, sink);
            if (!pages) {
                return false;
            }
            if (*pages > ms::maxPages) {
                return sink.fail(memberWrong, std::format("{} member 'pages' is above {}", where, ms::maxPages));
            }
            paged.pages = static_cast<std::uint8_t>(*pages);
        }
        payload = paged;
        return true;
    }
    if (const auto dialogKind = ms::dialogKindFromWire(kind); dialogKind.has_value()) {
        static constexpr std::array<std::string_view, 5> dialogMembers{"buttons", "requirement", "source", "textKey", "titleKey"};
        if (!expectObject(*spec, where, dialogMembers, sink)) {
            return false;
        }
        const auto buttons     = name("buttons");
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto textKey     = name("textKey");
        const auto titleKey    = name("titleKey");
        if (!buttons || !requirement || !source || !textKey || !titleKey) {
            return false;
        }
        const auto set = ms::dialogButtonsFromWire(*buttons);
        if (!set.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'buttons' is not a dialog_buttons member", where));
        }
        payload = ms::DialogSpec{.kind        = *dialogKind,
                                 .buttons     = *set,
                                 .titleKey    = *titleKey,
                                 .textKey     = *textKey,
                                 .source      = *source,
                                 .requirement = *requirement};
        return true;
    }
    if (const auto alarmKind = ms::alarmKindFromWire(kind); alarmKind.has_value()) {
        static constexpr std::array<std::string_view, 4> alarmMembers{"maxRows", "messageKeys", "requirement", "source"};
        if (!expectObject(*spec, where, alarmMembers, sink)) {
            return false;
        }
        const auto maxRows     = readUInt32(*spec, "maxRows", where, sink);
        const auto messageKeys = readNames(*spec, "messageKeys", where, sink);
        const auto requirement = name("requirement");
        const auto source      = name("source");
        if (!maxRows || !messageKeys || !requirement || !source) {
            return false;
        }
        // Checked before the narrowing, so an out-of-range count cannot wrap into a small one.
        if (*maxRows > ms::maxAlarmRows) {
            return sink.fail(memberWrong, std::format("{} member 'maxRows' is above {}", where, ms::maxAlarmRows));
        }
        payload = ms::AlarmSpec{.kind        = *alarmKind,
                                .requirement = *requirement,
                                .source      = *source,
                                .messageKeys = document.internList(*messageKeys),
                                .maxRows     = static_cast<std::uint8_t>(*maxRows)};
        return true;
    }
    if (kind == "LimitEditor") {
        static constexpr std::array<std::string_view, 10> limitMembers{
            "colorToken", "fractionDigits", "highSource", "lowSource", "maximum", "minimum", "pattern", "requirement", "step", "unitId"};
        if (!expectObject(*spec, where, limitMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto highSource  = name("highSource");
        const auto lowSource   = name("lowSource");
        const auto pattern     = name("pattern");
        const auto requirement = name("requirement");
        const auto unitId      = name("unitId");
        const auto fraction    = readInteger(*spec, "fractionDigits", where, sink);
        const auto maximum     = readInteger(*spec, "maximum", where, sink);
        const auto minimum     = readInteger(*spec, "minimum", where, sink);
        const auto step        = readInteger(*spec, "step", where, sink);
        if (!colorToken || !highSource || !lowSource || !pattern || !requirement || !unitId || !fraction || !maximum || !minimum || !step) {
            return false;
        }
        if (*fraction < 0 || *fraction > 9) {
            return sink.fail(memberWrong, std::format("{} member 'fractionDigits' is not 0 to 9", where));
        }
        payload = ms::LimitSpec{.requirement    = *requirement,
                                .lowSource      = *lowSource,
                                .highSource     = *highSource,
                                .colorToken     = *colorToken,
                                .minimum        = *minimum,
                                .maximum        = *maximum,
                                .step           = *step,
                                .fractionDigits = static_cast<std::uint8_t>(*fraction),
                                .unitId         = *unitId,
                                .pattern        = *pattern};
        return true;
    }
    if (kind == "QuantityInput") {
        static constexpr std::array<std::string_view, 12> quantityMembers{
            "confirm", "fractionDigits", "hardMax", "hardMin", "pattern", "requirement", "softMax", "softMin", "source", "templateId", "unit", "unitId"};
        if (!expectObject(*spec, where, quantityMembers, sink)) {
            return false;
        }
        const auto confirm     = name("confirm");
        const auto pattern     = name("pattern");
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto templateId  = name("templateId");
        const auto unit        = name("unit");
        const auto unitId      = name("unitId");
        const auto fraction    = readInteger(*spec, "fractionDigits", where, sink);
        const auto maximum     = readInteger(*spec, "hardMax", where, sink);
        const auto minimum     = readInteger(*spec, "hardMin", where, sink);
        if (!confirm || !pattern || !requirement || !source || !templateId || !unit || !unitId || !fraction || !maximum || !minimum) {
            return false;
        }
        const auto member = ms::quantityConfirmFromWire(*confirm);
        if (!member.has_value() || *fraction < 0 || *fraction > 9) {
            return sink.fail(memberWrong, std::format("{} names an unknown confirmation, or 'fractionDigits' is not 0 to 9", where));
        }
        ms::QuantitySpec quantity{.requirement    = *requirement,
                                  .source         = *source,
                                  .templateId     = *templateId,
                                  .pattern        = *pattern,
                                  .unitId         = *unitId,
                                  .unit           = *unit,
                                  .confirm        = *member,
                                  .fractionDigits = static_cast<std::uint8_t>(*fraction),
                                  .hardMin        = *minimum,
                                  .hardMax        = *maximum};
        if (spec->find("softMin") != nullptr) {
            const auto read = readInteger(*spec, "softMin", where, sink);
            if (!read.has_value()) {
                return false;
            }
            quantity.hasSoftMin = true;
            quantity.softMin    = *read;
        }
        if (spec->find("softMax") != nullptr) {
            const auto read = readInteger(*spec, "softMax", where, sink);
            if (!read.has_value()) {
                return false;
            }
            quantity.hasSoftMax = true;
            quantity.softMax    = *read;
        }
        payload = quantity;
        return true;
    }
    if (kind == "ParameterTile") {
        static constexpr std::array<std::string_view, 9> tileMembers{
            "colorToken", "fontIndex", "labelKey", "limitsSource", "pattern", "requirement", "source", "templateId", "unit"};
        if (!expectObject(*spec, where, tileMembers, sink)) {
            return false;
        }
        const auto colorToken   = name("colorToken");
        const auto labelKey     = name("labelKey");
        const auto limitsSource = name("limitsSource");
        const auto requirement  = name("requirement");
        const auto source       = name("source");
        const auto templateId   = name("templateId");
        const auto pattern      = name("pattern");
        const auto unit         = name("unit");
        const auto fontIndex    = readFontIndex(*spec, where, sink);
        if (!colorToken || !labelKey || !limitsSource || !requirement || !source || !templateId || !unit || !pattern || !fontIndex) {
            return false;
        }
        payload = ms::ParameterTileSpec{.requirement  = *requirement,
                                        .labelKey     = *labelKey,
                                        .templateId   = *templateId,
                                        .source       = *source,
                                        .limitsSource = *limitsSource,
                                        .colorToken   = *colorToken,
                                        .fontIndex    = *fontIndex,
                                        .unit         = *unit,
                                        .pattern      = *pattern};
        return true;
    }
    if (kind == "Drawer") {
        static constexpr std::array<std::string_view, 7> drawerMembers{
            "animationRequirement", "edge", "requirement", "source", "transitionDurationMs", "transitionEasing", "transitionKind"};
        if (!expectObject(*spec, where, drawerMembers, sink)) {
            return false;
        }
        const auto edge        = name("edge");
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto moving      = readTransition(document, *spec, where, sink);
        if (!edge || !requirement || !source || !moving) {
            return false;
        }
        const auto side = ms::drawerEdgeFromWire(*edge);
        if (!side.has_value()) {
            return sink.fail(memberWrong, std::format("{} names an edge outside its closed set", where));
        }
        payload = ms::DrawerSpec{.edge = *side, .source = *source, .requirement = *requirement, .transition = moving->first};
        return true;
    }
    if (kind == "Toast") {
        static constexpr std::array<std::string_view, 8> toastMembers{
            "animationRequirement", "durationMs", "messageKeys", "queue", "source", "transitionDurationMs", "transitionEasing", "transitionKind"};
        if (!expectObject(*spec, where, toastMembers, sink)) {
            return false;
        }
        const auto duration    = readUInt32(*spec, "durationMs", where, sink);
        const auto messageKeys = readNames(*spec, "messageKeys", where, sink);
        const auto queue       = readUInt32(*spec, "queue", where, sink);
        const auto source      = name("source");
        const auto fade        = readTransition(document, *spec, where, sink);
        if (!duration || !messageKeys || !queue || !source || !fade) {
            return false;
        }
        // Checked before the narrowing, so an out-of-range queue cannot wrap into a small one.
        if (*queue > ms::maxNoticeQueue) {
            return sink.fail(memberWrong, std::format("{} member 'queue' is above {}", where, ms::maxNoticeQueue));
        }
        payload = ms::ToastSpec{.messageKeys = document.internList(*messageKeys),
                                .source      = *source,
                                .durationMs  = *duration,
                                .queue       = static_cast<std::uint8_t>(*queue),
                                .fade        = fade->first};
        return true;
    }
    if (kind == "Menu") {
        static constexpr std::array<std::string_view, 4> menuMembers{"itemKeys", "requirement", "rows", "targets"};
        if (!expectObject(*spec, where, menuMembers, sink)) {
            return false;
        }
        const auto itemKeys    = readNames(*spec, "itemKeys", where, sink);
        const auto requirement = name("requirement");
        const auto rows        = readUInt32(*spec, "rows", where, sink);
        const auto targets     = readNames(*spec, "targets", where, sink);
        if (!itemKeys || !requirement || !rows || !targets) {
            return false;
        }
        // Checked before the narrowing, so an out-of-range count cannot wrap into a small one.
        if (*rows > ms::maxMenuItems) {
            return sink.fail(memberWrong, std::format("{} member 'rows' is above {}", where, ms::maxMenuItems));
        }
        payload = ms::MenuSpec{.itemKeys    = document.internList(*itemKeys),
                               .targets     = document.internList(*targets),
                               .rows        = static_cast<std::uint8_t>(*rows),
                               .requirement = *requirement};
        return true;
    }
    if (kind == "ButtonGroup") {
        static constexpr std::array<std::string_view, 5> groupMembers{"colorToken", "columns", "keys", "requirement", "source"};
        if (!expectObject(*spec, where, groupMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto columns     = readUInt32(*spec, "columns", where, sink);
        const auto keys        = readNames(*spec, "keys", where, sink);
        const auto requirement = name("requirement");
        const auto source      = name("source");
        if (!colorToken || !columns || !keys || !requirement || !source) {
            return false;
        }
        if (*columns > ms::maxButtonGroupKeys) {
            return sink.fail(memberWrong, std::format("{} member 'columns' is outside a ButtonGroup's bounds", where));
        }
        payload = ms::ButtonGroupSpec{.colorToken  = *colorToken,
                                      .source      = *source,
                                      .requirement = *requirement,
                                      .columns     = static_cast<std::uint8_t>(*columns),
                                      .keys        = document.internList(*keys)};
        return true;
    }
    if (kind == "CriticalButton") {
        if (!expectObject(*spec, where, criticalMembers, sink)) {
            return false;
        }
        const auto requirement = name("requirement");
        const auto labelKey    = name("labelKey");
        const auto colorToken  = name("colorToken");
        const auto onPress     = name("onPress");
        if (!requirement.has_value() || !labelKey.has_value() || !colorToken.has_value() || !onPress.has_value()) {
            return false;
        }
        const auto event = ms::systemEventFromWire(*onPress);
        if (!event.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'onPress' names unknown SystemEvent '{}'", where, *onPress));
        }
        payload = ms::CriticalButtonSpec{.requirement = *requirement, .labelKey = *labelKey, .colorToken = *colorToken, .onPress = *event};
        return true;
    }
    if (kind == "ScreenLock") {
        static constexpr std::array<std::string_view, 6> lockMembers{"holdMs", "labelKey", "mode", "requirement", "source", "unlock"};
        if (!expectObject(*spec, where, lockMembers, sink)) {
            return false;
        }
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto labelKey    = name("labelKey");
        const auto mode        = name("mode");
        const auto unlock      = name("unlock");
        if (!requirement.has_value() || !source.has_value() || !labelKey.has_value() || !mode.has_value() || !unlock.has_value()) {
            return false;
        }
        const auto locking = ms::lockModeFromWire(*mode);
        const auto gesture = ms::unlockGestureFromWire(*unlock);
        if (!locking.has_value() || !gesture.has_value()) {
            return sink.fail(memberWrong, std::format("{} names a mode or a gesture outside its closed set", where));
        }
        ms::ScreenLockSpec lock{.requirement = *requirement, .source = *source, .labelKey = *labelKey, .mode = *locking, .unlock = *gesture};
        if (spec->find("holdMs") != nullptr) {
            const auto number = readUInt32(*spec, "holdMs", where, sink);
            if (!number.has_value()) {
                return false;
            }
            lock.holdMs = *number;
        }
        payload = lock;
        return true;
    }
    if (kind == "ConfirmAction") {
        static constexpr std::array<std::string_view, 8> confirmMembers{
            "colorToken", "confirmLabelKey", "holdMs", "labelKey", "mode", "onPress", "requirement", "timeoutMs"};
        if (!expectObject(*spec, where, confirmMembers, sink)) {
            return false;
        }
        const auto requirement = name("requirement");
        const auto labelKey    = name("labelKey");
        const auto colorToken  = name("colorToken");
        const auto onPress     = name("onPress");
        const auto mode        = name("mode");
        if (!requirement.has_value() || !labelKey.has_value() || !colorToken.has_value() || !onPress.has_value() || !mode.has_value()) {
            return false;
        }
        const auto event  = ms::systemEventFromWire(*onPress);
        const auto chosen = ms::confirmModeFromWire(*mode);
        if (!event.has_value() || !chosen.has_value()) {
            return sink.fail(memberWrong, std::format("{} names an event or a mode outside its closed set", where));
        }
        // The three members one mode each has. `validate()` refuses a combination the mode does not admit.
        ms::ConfirmSpec confirm{.requirement = *requirement, .labelKey = *labelKey, .colorToken = *colorToken, .onPress = *event, .mode = *chosen};
        if (spec->find("confirmLabelKey") != nullptr) {
            const auto armed = name("confirmLabelKey");
            if (!armed.has_value()) {
                return false;
            }
            confirm.confirmLabelKey = *armed;
        }
        for (const auto& [member, into] : {std::pair{std::string_view{"holdMs"}, &confirm.holdMs}, std::pair{std::string_view{"timeoutMs"}, &confirm.timeoutMs}}) {
            if (spec->find(member) == nullptr) {
                continue;
            }
            const auto number = readUInt32(*spec, member, where, sink);
            if (!number.has_value()) {
                return false;
            }
            *into = *number;
        }
        payload = confirm;
        return true;
    }
    if (kind == "NumericDisplay") {
        if (!expectObject(*spec, where, numericMembers, sink)) {
            return false;
        }
        const auto requirement = name("requirement");
        const auto templateId  = name("templateId");
        const auto source      = name("source");
        const auto colorToken  = name("colorToken");
        if (!requirement.has_value() || !templateId.has_value() || !source.has_value() || !colorToken.has_value()) {
            return false;
        }
        const auto fontIndex = readFontIndex(*spec, where, sink);
        if (!fontIndex.has_value()) {
            return false;
        }
        std::string_view unit;
        if (spec->find("unit") != nullptr) {
            const auto written = name("unit");
            if (!written.has_value()) {
                return false;
            }
            unit = *written;
        }
        // Optional as `unit` is: a node without one accepts no reading, so its absence fails closed.
        std::string_view pattern;
        if (spec->find("pattern") != nullptr) {
            const auto written = name("pattern");
            if (!written.has_value()) {
                return false;
            }
            pattern = *written;
        }
        payload = ms::NumericDisplaySpec{.requirement = *requirement,
                                         .templateId  = *templateId,
                                         .source      = *source,
                                         .colorToken  = *colorToken,
                                         .fontIndex   = *fontIndex,
                                         .unit        = unit,
                                         .pattern     = pattern};
        return true;
    }
    if (kind == "StatusIndicator") {
        if (!expectObject(*spec, where, statusMembers, sink)) {
            return false;
        }
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto stateKeys   = readNames(*spec, "stateKeys", where, sink);
        const auto colorTokens = readNames(*spec, "colorTokens", where, sink);
        if (!requirement.has_value() || !source.has_value() || !stateKeys.has_value() || !colorTokens.has_value()) {
            return false;
        }
        payload = ms::StatusIndicatorSpec{.requirement = *requirement,
                                          .source      = *source,
                                          .stateKeys   = document.internList(*stateKeys),
                                          .colorTokens = document.internList(*colorTokens)};
        return true;
    }
    if (kind == "DeviceStatus") {
        static constexpr std::array<std::string_view, 6> deviceMembers{"colorTokens", "requirement", "source", "stateKeys", "statusKind", "symbols"};
        static constexpr std::array<std::string_view, 5> symbolMembers{"directional", "height", "iconId", "rects", "width"};
        if (!expectObject(*spec, where, deviceMembers, sink)) {
            return false;
        }
        const auto         requirement = name("requirement");
        const auto         source      = name("source");
        const auto         written     = name("statusKind");
        const auto         stateKeys   = readNames(*spec, "stateKeys", where, sink);
        const auto         colorTokens = readNames(*spec, "colorTokens", where, sink);
        const json::Value* entries     = spec->find("symbols");
        if (!requirement.has_value() || !source.has_value() || !written.has_value() || !stateKeys.has_value() || !colorTokens.has_value()) {
            return false;
        }
        const auto statusKind = ms::deviceStatusKindFromWire(*written);
        if (!statusKind.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'statusKind' names no device status kind", where));
        }
        if (entries == nullptr || entries->kind() != json::Value::Kind::Array) {
            return sink.fail(memberWrong, std::format("{} member 'symbols' is missing or is not an array", where));
        }
        std::vector<ms::DeviceStatusSymbol> symbols;
        for (const json::Value& entry : entries->elements()) {
            const std::string at = std::format("{} symbol", where);
            if (!expectObject(entry, at, symbolMembers, sink)) {
                return false;
            }
            const json::Value* iconId = entry.find("iconId");
            const auto         iconName = iconId != nullptr ? iconId->asString() : decltype(iconId->asString()){};
            const json::Value* flag     = entry.find("directional");
            const auto         turned   = flag != nullptr ? flag->asBool() : decltype(flag->asBool()){};
            const auto         width    = readUInt32(entry, "width", at, sink);
            const auto         height   = readUInt32(entry, "height", at, sink);
            const auto         rects    = readIconRects(entry, at, sink);
            if (!width.has_value() || !height.has_value() || !rects.has_value()) {
                return false;
            }
            if (!iconName.has_value() || !turned.has_value() || *width > std::numeric_limits<std::uint16_t>::max()
                || *height > std::numeric_limits<std::uint16_t>::max()) {
                return sink.fail(memberWrong, std::format("{} needs a string 'iconId', a boolean 'directional' and 16-bit extents", at));
            }
            symbols.push_back({.iconId      = document.intern(*iconName),
                               .directional = *turned,
                               .width       = static_cast<std::uint16_t>(*width),
                               .height      = static_cast<std::uint16_t>(*height),
                               .rects       = document.internIconRects(*rects)});
        }
        payload = ms::DeviceStatusSpec{.requirement = *requirement,
                                       .source      = *source,
                                       .kind        = *statusKind,
                                       .stateKeys   = document.internList(*stateKeys),
                                       .symbols     = document.internDeviceSymbols(symbols),
                                       .colorTokens = document.internList(*colorTokens)};
        return true;
    }
    if (kind == "PatientBanner") {
        static constexpr std::array<std::string_view, 5> bannerMembers{"columns", "requirement", "source", "statusWidth", "statusX"};
        static constexpr std::array<std::string_view, 6> columnMembers{"cells", "charsetRanges", "field", "gridWidth", "width", "x"};
        if (!expectObject(*spec, where, bannerMembers, sink)) {
            return false;
        }
        const auto         requirement = name("requirement");
        const auto         source      = name("source");
        const auto         statusWidth = readInt32(*spec, "statusWidth", where, sink);
        const auto         statusX     = readInt32(*spec, "statusX", where, sink);
        const json::Value* entries     = spec->find("columns");
        if (!requirement.has_value() || !source.has_value() || !statusWidth.has_value() || !statusX.has_value()) {
            return false;
        }
        if (entries == nullptr || entries->kind() != json::Value::Kind::Array) {
            return sink.fail(memberWrong, std::format("{} member 'columns' is missing or is not an array", where));
        }
        std::vector<ms::PatientColumn> columns;
        for (const json::Value& entry : entries->elements()) {
            const std::string at = std::format("{} column", where);
            if (!expectObject(entry, at, columnMembers, sink)) {
                return false;
            }
            const auto cells     = readUInt32(entry, "cells", at, sink);
            const auto written   = readName(entry, "field", at, sink);
            const auto gridWidth = readInt32(entry, "gridWidth", at, sink);
            const auto width     = readInt32(entry, "width", at, sink);
            const auto x         = readInt32(entry, "x", at, sink);
            const auto ranges    = readRanges(entry, "charsetRanges", at, sink);
            if (!cells.has_value() || !written.has_value() || !gridWidth.has_value() || !width.has_value() || !x.has_value() || !ranges.has_value()) {
                return false;
            }
            const auto field = ms::patientFieldFromWire(*written);
            if (!field.has_value() || *cells > ms::maxPatientCells) {
                return sink.fail(memberWrong, std::format("{} names no patient_field, or too many cells", at));
            }
            columns.push_back({.field         = *field,
                               .cells         = static_cast<std::uint8_t>(*cells),
                               .x             = *x,
                               .width         = *width,
                               .gridWidth     = *gridWidth,
                               .charsetRanges = document.internRanges(*ranges)});
        }
        payload = ms::PatientBannerSpec{.requirement = *requirement,
                                        .source      = *source,
                                        .columns     = document.internPatientColumns(columns),
                                        .statusX     = *statusX,
                                        .statusWidth = *statusWidth};
        return true;
    }
    if (kind == "RegionSelector") {
        static constexpr std::array<std::string_view, 4> selectorMembers{"image", "regions", "requirement", "source"};
        static constexpr std::array<std::string_view, 6> regionMembers{"height", "requirement", "textKey", "width", "x", "y"};
        if (!expectObject(*spec, where, selectorMembers, sink)) {
            return false;
        }
        const auto         image       = name("image");
        const auto         requirement = name("requirement");
        const auto         source      = name("source");
        const json::Value* entries     = spec->find("regions");
        if (!image.has_value() || !requirement.has_value() || !source.has_value()) {
            return false;
        }
        if (entries == nullptr || entries->kind() != json::Value::Kind::Array || entries->elements().size() > ms::maxRegions) {
            return sink.fail(memberWrong, std::format("{} member 'regions' is missing, is not an array or is too long", where));
        }
        std::vector<ms::RegionHit> regions;
        for (const json::Value& entry : entries->elements()) {
            const std::string at = std::format("{} region", where);
            if (!expectObject(entry, at, regionMembers, sink)) {
                return false;
            }
            const auto height  = readInt32(entry, "height", at, sink);
            const auto traced  = readName(entry, "requirement", at, sink);
            const auto textKey = readName(entry, "textKey", at, sink);
            const auto width   = readInt32(entry, "width", at, sink);
            const auto x       = readInt32(entry, "x", at, sink);
            const auto y       = readInt32(entry, "y", at, sink);
            if (!height.has_value() || !traced.has_value() || !textKey.has_value() || !width.has_value() || !x.has_value() || !y.has_value()) {
                return false;
            }
            regions.push_back({.textKey     = document.intern(*textKey),
                               .x           = *x,
                               .y           = *y,
                               .width       = *width,
                               .height      = *height,
                               .requirement = document.intern(*traced)});
        }
        payload = ms::RegionSelectorSpec{.image = *image, .source = *source, .requirement = *requirement, .regions = document.internRegions(regions)};
        return true;
    }
    if (kind == "Keyboard" || kind == "NumericKeypad") {
        static constexpr std::array<std::string_view, 4> keyboardMembers{"keys", "layout", "locales", "target"};
        if (!expectObject(*spec, where, keyboardMembers, sink)) {
            return false;
        }
        const auto         keys    = name("keys");
        const auto         layout  = name("layout");
        const auto         target  = name("target");
        const json::Value* written = spec->find("locales");
        if (!keys.has_value() || !layout.has_value() || !target.has_value()) {
            return false;
        }
        const auto set = ms::keypadKeysFromWire(*keys);
        if (!set.has_value() || (*set == ms::KeypadKeys::Layout) != (kind == "Keyboard") || written == nullptr || written->kind() != json::Value::Kind::Array) {
            return sink.fail(memberWrong, std::format("{} is not a {}: its 'keys' or 'locales' do not fit the kind", where, kind));
        }
        std::vector<ms::KeyboardLocale> locales;
        for (const json::Value& element : written->elements()) {
            static constexpr std::array<std::string_view, 2> localeMembers{"locale", "rows"};
            static constexpr std::array<std::string_view, 3> keyMembers{"command", "scalar", "shifted"};
            if (!expectObject(element, where, localeMembers, sink)) {
                return false;
            }
            const auto         locale = readName(element, "locale", where, sink);
            const json::Value* rows   = element.find("rows");
            if (!locale.has_value() || rows == nullptr || rows->kind() != json::Value::Kind::Array) {
                return sink.fail(memberWrong, std::format("{} holds a locale without its rows", where));
            }
            std::vector<std::uint8_t>    lengths;
            std::vector<ms::KeyboardKey> held;
            for (const json::Value& row : rows->elements()) {
                if (row.kind() != json::Value::Kind::Array || row.elements().size() > ms::maxKeyboardRowKeys) {
                    return sink.fail(memberWrong, std::format("{} holds a row that is no list of at most {} keys", where, ms::maxKeyboardRowKeys));
                }
                lengths.push_back(static_cast<std::uint8_t>(row.elements().size()));
                for (const json::Value& entry : row.elements()) {
                    if (!expectObject(entry, where, keyMembers, sink)) {
                        return false;
                    }
                    const auto         word    = readName(entry, "command", where, sink);
                    const json::Value* scalar  = entry.find("scalar");
                    const json::Value* shifted = entry.find("shifted");
                    const auto         command = word.has_value() ? ms::keyCommandFromWire(*word) : std::nullopt;
                    const auto point = [](const json::Value* value) -> std::optional<char32_t> {
                        const auto number = value == nullptr ? std::nullopt : std::optional{value->asUInt()};
                        if (!number.has_value() || !number->has_value() || **number > 0x10FFFF) {
                            return std::nullopt;
                        }
                        return static_cast<char32_t>(**number);
                    };
                    if (!command.has_value() || !point(scalar).has_value() || !point(shifted).has_value()) {
                        return sink.fail(memberWrong, std::format("{} holds a key that is not a command and two code points", where));
                    }
                    held.push_back({.command = *command, .scalar = *point(scalar), .shifted = *point(shifted)});
                }
            }
            locales.push_back({.locale = document.intern(*locale), .rowLengths = document.internRowLengths(lengths), .keys = document.internKeys(held)});
        }
        payload = ms::KeyboardSpec{.target  = document.intern(*target),
                                   .layout  = document.intern(*layout),
                                   .kind    = *set,
                                   .locales = document.internKeyboardLocales(locales)};
        return true;
    }
    if (kind == "TextInput" || kind == "TextArea") {
        if (!expectObject(*spec, where, inputMembers, sink)) {
            return false;
        }
        const auto source      = name("source");
        const auto colorToken  = name("colorToken");
        const auto maxLength   = readInteger(*spec, "maxLength", where, sink);
        const auto charset     = name("charset");
        const auto requirement = name("requirement");
        const auto ranges      = readRanges(*spec, "charsetRanges", where, sink);
        if (!source.has_value() || !colorToken.has_value() || !maxLength.has_value() || !charset.has_value() || !requirement.has_value()
            || !ranges.has_value()) {
            return false;
        }
        std::int64_t lines = 0;
        if (spec->find("lines") != nullptr) {
            const auto written = readInteger(*spec, "lines", where, sink);
            if (!written.has_value()) {
                return false;
            }
            lines = *written;
        }
        const json::Value* mask     = spec->find("masked");
        bool               isMasked = false;
        if (mask != nullptr) {
            const auto written = mask->asBool();
            // Written only when true.
            if (!written.has_value() || !*written) {
                return sink.fail(memberWrong, std::format("{} member 'masked' is written only as true", where));
            }
            isMasked = true;
        }
        if ((lines > 0) != (kind == "TextArea") || (spec->find("lines") != nullptr && lines <= 0)) {
            return sink.fail(memberWrong, std::format("{} is a {}, and its 'lines' do not fit that", where, kind));
        }
        payload = ms::TextInputSpec{.source        = *source,
                                    .colorToken    = *colorToken,
                                    .maxLength     = *maxLength,
                                    .charset       = *charset,
                                    .requirement   = *requirement,
                                    .charsetRanges = document.internRanges(*ranges),
                                    .lines         = lines,
                                    .masked        = isMasked};
        return true;
    }
    if (kind == "Paragraph") {
        if (!expectObject(*spec, where, paragraphMembers, sink)) {
            return false;
        }
        const auto textKey     = name("textKey");
        const auto colorToken  = name("colorToken");
        const auto maxLines    = readInteger(*spec, "maxLines", where, sink);
        const auto written     = name("overflow");
        const auto requirement = name("requirement");
        if (!textKey.has_value() || !colorToken.has_value() || !maxLines.has_value() || !written.has_value() || !requirement.has_value()) {
            return false;
        }
        const auto overflow = ms::textOverflowFromWire(*written);
        if (!overflow.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'overflow' names unknown TextOverflow '{}'", where, *written));
        }
        payload = ms::ParagraphSpec{.textKey = *textKey, .colorToken = *colorToken, .maxLines = *maxLines, .overflow = *overflow, .requirement = *requirement};
        return true;
    }
    if (kind == "Divider") {
        if (!expectObject(*spec, where, dividerMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto written     = name("orientation");
        const auto requirement = name("requirement");
        if (!colorToken.has_value() || !written.has_value() || !requirement.has_value()) {
            return false;
        }
        const auto orientation = ms::orientationFromWire(*written);
        if (!orientation.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'orientation' names unknown Orientation '{}'", where, *written));
        }
        payload = ms::DividerSpec{.colorToken = *colorToken, .orientation = *orientation, .requirement = *requirement};
        return true;
    }
    if (const auto rangeKind = ms::rangeKindFromWire(kind); rangeKind.has_value()) {
        static constexpr std::array<std::string_view, 14> rangeMembers{"colorToken", "fractionDigits", "highSource", "maximum", "minimum",
                                                                       "orientation", "pattern", "repeatDelayMs", "repeatIntervalMs",
                                                                       "requirement", "source", "step", "unitId", "wrap"};
        if (!expectObject(*spec, where, rangeMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto highSource  = name("highSource");
        const auto written     = name("orientation");
        const auto pattern     = name("pattern");
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto unitId      = name("unitId");
        const auto wrap        = name("wrap");
        const auto fraction    = readInteger(*spec, "fractionDigits", where, sink);
        const auto maximum     = readInteger(*spec, "maximum", where, sink);
        const auto minimum     = readInteger(*spec, "minimum", where, sink);
        const auto step        = readInteger(*spec, "step", where, sink);
        if (!colorToken || !highSource || !written || !pattern || !requirement || !source || !unitId || !wrap || !fraction || !maximum || !minimum || !step) {
            return false;
        }
        if (*fraction < 0 || *fraction > 9) {
            return sink.fail(memberWrong, std::format("{} member 'fractionDigits' is not 0 to 9", where));
        }
        const auto orientation = written->empty() ? std::optional{ms::Orientation::Unspecified} : ms::orientationFromWire(*written);
        const auto policy      = wrap->empty() ? std::optional{ms::WrapPolicy::Unspecified} : ms::wrapPolicyFromWire(*wrap);
        if (!orientation || !policy) {
            return sink.fail(memberWrong, std::format("{} names an unknown Orientation or WrapPolicy", where));
        }
        const auto repeat = readRepeat(*spec, where, sink);
        if (!repeat.has_value()) {
            return false;
        }
        payload = ms::RangeSpec{.kind           = *rangeKind,
                                .requirement    = *requirement,
                                .source         = *source,
                                .highSource     = *highSource,
                                .colorToken     = *colorToken,
                                .orientation    = *orientation,
                                .wrap           = *policy,
                                .minimum        = *minimum,
                                .maximum        = *maximum,
                                .step           = *step,
                                .fractionDigits = static_cast<std::uint8_t>(*fraction),
                                .unitId         = *unitId,
                                .pattern        = *pattern,
                                .repeat         = *repeat};
        return true;
    }
    if (const auto choiceKind = ms::choiceKindFromWire(kind); choiceKind.has_value()) {
        static constexpr std::array<std::string_view, 5> choiceMembers{"colorToken", "keys", "orientation", "requirement", "source"};
        if (!expectObject(*spec, where, choiceMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto keys        = readNames(*spec, "keys", where, sink);
        const auto written     = name("orientation");
        const auto requirement = name("requirement");
        const auto source      = name("source");
        if (!colorToken.has_value() || !keys.has_value() || !written.has_value() || !requirement.has_value() || !source.has_value()) {
            return false;
        }
        ms::Orientation orientation = ms::Orientation::Unspecified;
        if (!written->empty()) {
            const auto read = ms::orientationFromWire(*written);
            if (!read.has_value()) {
                return sink.fail(memberWrong, std::format("{} member 'orientation' names unknown Orientation '{}'", where, *written));
            }
            orientation = *read;
        }
        payload = ms::ChoiceSpec{.kind        = *choiceKind,
                                 .requirement = *requirement,
                                 .source      = *source,
                                 .colorToken  = *colorToken,
                                 .orientation = orientation,
                                 .keys        = document.internList(*keys)};
        return true;
    }
    if (const auto selectionKind = ms::selectionKindFromWire(kind); selectionKind.has_value()) {
        static constexpr std::array<std::string_view, 12>
            selectionMembers{"animationRequirement", "colorToken",           "keys",             "maxSelected",    "mode",       "popup",
                             "requirement",          "source",               "transitionDurationMs", "transitionEasing", "transitionKind",
                             "visibleRows"};
        static constexpr std::array<std::string_view, 4> rectMembers{"height", "width", "x", "y"};
        if (!expectObject(*spec, where, selectionMembers, sink)) {
            return false;
        }
        const auto         colorToken  = name("colorToken");
        const auto         keys        = readNames(*spec, "keys", where, sink);
        const auto         maxSelected = readUInt32(*spec, "maxSelected", where, sink);
        const auto         written     = name("mode");
        const auto         requirement = name("requirement");
        const auto         source      = name("source");
        const auto         visible     = readUInt32(*spec, "visibleRows", where, sink);
        const json::Value* popup       = spec->find("popup");
        if (popup == nullptr || !expectObject(*popup, std::format("{} popup", where), rectMembers, sink)) {
            return sink.fail(memberWrong, std::format("{} member 'popup' is missing or not a rectangle", where));
        }
        const auto x      = readInt32(*popup, "x", where, sink);
        const auto y      = readInt32(*popup, "y", where, sink);
        const auto width  = readInt32(*popup, "width", where, sink);
        const auto height = readInt32(*popup, "height", where, sink);
        if (!colorToken || !keys || !maxSelected || !written || !requirement || !source || !visible || !x || !y || !width || !height) {
            return false;
        }
        const auto mode = ms::selectionModeFromWire(*written);
        if (!mode.has_value() || *maxSelected > ms::maxSelectionOptions || *visible > ms::maxVisibleRows) {
            return sink.fail(memberWrong, std::format("{} names an unknown mode or a count outside a selection control's bounds", where));
        }
        const auto moving = readTransition(document, *spec, where, sink);
        if (!moving.has_value()) {
            return false;
        }
        payload = ms::SelectionSpec{
            .kind        = *selectionKind,
            .requirement = *requirement,
            .source      = *source,
            .colorToken  = *colorToken,
            .mode        = *mode,
            .maxSelected = static_cast<std::uint8_t>(*maxSelected),
            .visibleRows = static_cast<std::uint8_t>(*visible),
            .popup       = ms::NodeRect{.x = *x, .y = *y, .width = *width, .height = *height},
            .keys        = document.internList(*keys),
            .transition  = moving->first,
            .animationRequirement = moving->second
        };
        return true;
    }
    if (const auto dateKind = ms::dateTimeKindFromWire(kind); dateKind.has_value()) {
        static constexpr std::array<std::string_view, 8> dateMembers{
            "colorToken", "format", "locales", "maxDate", "minDate", "requirement", "source", "stepMinutes"};
        static constexpr std::array<std::string_view, 3> localeMembers{"firstWeekday", "locale", "order"};
        if (!expectObject(*spec, where, dateMembers, sink)) {
            return false;
        }
        const auto         colorToken  = name("colorToken");
        const auto         format      = name("format");
        const auto         maximum     = readInteger(*spec, "maxDate", where, sink);
        const auto         minimum     = readInteger(*spec, "minDate", where, sink);
        const auto         requirement = name("requirement");
        const auto         source      = name("source");
        const auto         step        = readUInt32(*spec, "stepMinutes", where, sink);
        const json::Value* written     = spec->find("locales");
        if (!colorToken || !format || !maximum || !minimum || !requirement || !source || !step) {
            return false;
        }
        const auto wrong = [&] {
            return sink.fail(memberWrong, std::format("{} holds calendar data outside a date control's bounds", where));
        };
        const auto dateAt = [](std::int64_t encoded) -> std::optional<ms::CivilDate> {
            return encoded == 0 ? std::optional<ms::CivilDate>{ms::CivilDate{}} : ms::decodeDate(encoded);
        };
        const auto low   = dateAt(*minimum);
        const auto high  = dateAt(*maximum);
        const auto named = ms::clockFormatFromWire(*format);
        if (!low || !high || *step > 60 || (!format->empty() && !named.has_value()) || written == nullptr || written->kind() != json::Value::Kind::Array) {
            return wrong();
        }
        std::vector<ms::DateLocale> locales;
        for (const json::Value& element : written->elements()) {
            if (!expectObject(element, where, localeMembers, sink)) {
                return false;
            }
            const auto         first  = readUInt32(element, "firstWeekday", where, sink);
            const json::Value* tag    = element.find("locale");
            const json::Value* order  = element.find("order");
            if (!first || *first > 6 || tag == nullptr || order == nullptr || order->kind() != json::Value::Kind::Array || order->elements().size() != 3) {
                return wrong();
            }
            const auto text = tag->asString();
            if (!text.has_value()) {
                return wrong();
            }
            ms::DateLocale entry{.locale = document.intern(*text), .firstWeekday = static_cast<std::uint8_t>(*first)};
            for (std::size_t column = 0; column < 3; ++column) {
                const auto field = order->elements()[column].asInt();
                if (!field.has_value() || *field < 0 || std::cmp_greater_equal(*field, ms::dateFieldCount)) {
                    return wrong();
                }
                entry.order[column] = static_cast<ms::DateField>(*field);
            }
            locales.push_back(entry);
        }
        payload = ms::DateTimeSpec{.kind        = *dateKind,
                                   .requirement = *requirement,
                                   .source      = *source,
                                   .colorToken  = *colorToken,
                                   .format      = named.value_or(ms::ClockFormat::Unspecified),
                                   .minDate     = *low,
                                   .maxDate     = *high,
                                   .stepMinutes = static_cast<std::uint8_t>(*step),
                                   .locales     = document.internDateLocales(locales)};
        return true;
    }
    if (kind == "ActivityIndicator") {
        static constexpr std::array<std::string_view, 4> activityMembers{"animationRequirement", "colorToken", "periodMs", "requirement"};
        if (!expectObject(*spec, where, activityMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto requirement = name("requirement");
        if (!colorToken.has_value() || !requirement.has_value()) {
            return false;
        }
        const auto period = spec->find("periodMs") == nullptr ? std::optional<std::uint32_t>{0} : readUInt32(*spec, "periodMs", where, sink);
        const auto asked  = name("animationRequirement");
        if (!period.has_value() || !asked.has_value()) {
            return false;
        }
        if (*period != 0 && !ms::isMotionPeriod(*period)) {
            return sink.fail(memberWrong, std::format("{} names a period outside the closed set", where));
        }
        payload = ms::ActivityIndicatorSpec{.requirement          = *requirement,
                                            .colorToken           = *colorToken,
                                            .periodMs             = static_cast<std::uint16_t>(*period),
                                            .animationRequirement = *asked};
        return true;
    }
    if (const auto tableKind = ms::tableKindFromWire(kind); tableKind.has_value()) {
        static constexpr std::array<std::string_view, 15> tableMembers{"animationRequirement",  "colorToken",       "columnKeys",     "columnKinds",
                                                                       "maxRows",               "requirement",      "rowsPerPage",    "source",
                                                                       "stateKeys",             "templateIds",      "templatePatterns", "textKeys",
                                                                       "transitionDurationMs",  "transitionEasing", "transitionKind"};
        if (!expectObject(*spec, where, tableMembers, sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto requirement = name("requirement");
        const auto source      = name("source");
        const auto columns     = readNames(*spec, "columnKeys", where, sink);
        const auto written     = readNames(*spec, "columnKinds", where, sink);
        const auto states      = readNames(*spec, "stateKeys", where, sink);
        const auto templates   = readNames(*spec, "templateIds", where, sink);
        const auto patterns    = readNames(*spec, "templatePatterns", where, sink);
        const auto texts       = readNames(*spec, "textKeys", where, sink);
        const auto maxRows     = readUInt32(*spec, "maxRows", where, sink);
        const auto perPage     = readUInt32(*spec, "rowsPerPage", where, sink);
        if (!colorToken || !requirement || !source || !columns || !written || !states || !templates || !patterns || !texts || !maxRows || !perPage) {
            return false;
        }
        std::vector<ms::CellKind> kinds;
        for (const std::string& cell : *written) {
            const auto member = ms::cellKindFromWire(cell);
            if (!member.has_value()) {
                return sink.fail(memberWrong, std::format("{} names the unknown cell kind '{}'", where, cell));
            }
            kinds.push_back(*member);
        }
        if (*maxRows > ms::maxTableRows || *perPage > ms::maxTableRowsPerPage) {
            return sink.fail(memberWrong, std::format("{} declares more rows than a table can carry", where));
        }
        const auto moving = readTransition(document, *spec, where, sink);
        if (!moving.has_value()) {
            return false;
        }
        payload = ms::TableSpec{.kind        = *tableKind,
                                .requirement = *requirement,
                                .source      = *source,
                                .colorToken  = *colorToken,
                                .maxRows     = static_cast<std::uint8_t>(*maxRows),
                                .rowsPerPage = static_cast<std::uint8_t>(*perPage),
                                .columnKeys  = document.internList(*columns),
                                .columnKinds = document.internCellKinds(kinds),
                                .textKeys    = document.internList(*texts),
                                .stateKeys   = document.internList(*states),
                                .templateIds      = document.internList(*templates),
                                .templatePatterns = document.internList(*patterns),
                                .transition       = moving->first,
                                .animationRequirement = moving->second};
        return true;
    }
    if (const auto chartKind = ms::chartKindFromWire(kind); chartKind.has_value()) {
        static constexpr std::array<std::string_view, 17> chartMembers{"axisColorToken", "categoryKeys", "colorTokens", "grid",     "maxPoints",
                                                                       "plot",           "requirement",  "series",      "source",   "xFractionDigits",
                                                                       "xMaximum",       "xMinimum",     "xTicks",      "yFractionDigits", "yMaximum",
                                                                       "yMinimum",       "yTicks"};
        static constexpr std::array<std::string_view, 22> trendMembers{
            "axisColorToken", "categoryKeys", "colorTokens",     "dateWidth", "grid",     "labelWidth", "markerKeys",  "maxIntervalS",
            "maxPoints",      "plot",         "requirement",     "series",    "source",   "timeFormat", "xFractionDigits", "xMaximum",
            "xMinimum",       "xTicks",       "yFractionDigits", "yMaximum",  "yMinimum", "yTicks"};
        static constexpr std::array<std::string_view, 4>  plotMembers{"height", "width", "x", "y"};
        const bool trend = *chartKind == ms::ChartKind::TrendChart;
        if (!expectObject(*spec, where, trend ? std::span<const std::string_view>{trendMembers} : std::span<const std::string_view>{chartMembers}, sink)) {
            return false;
        }
        std::vector<std::string>      markerKeys;
        ms::ClockFormat               timeFormat   = ms::ClockFormat::Unspecified;
        std::uint32_t                 maxIntervalS = 0;
        std::int32_t                  labelWidth   = 0;
        std::int32_t                  dateWidth    = 0;
        if (trend) {
            const auto markers  = readNames(*spec, "markerKeys", where, sink);
            const auto format   = name("timeFormat");
            const auto interval = readUInt32(*spec, "maxIntervalS", where, sink);
            const auto label    = readInt32(*spec, "labelWidth", where, sink);
            const auto date     = readInt32(*spec, "dateWidth", where, sink);
            if (!markers || !format || !interval || !label || !date) {
                return false;
            }
            const auto parsed = ms::clockFormatFromWire(*format);
            if (!parsed.has_value()) {
                return sink.fail(memberWrong, std::format("{} names an unknown time format", where));
            }
            markerKeys.assign(markers->begin(), markers->end());
            timeFormat   = *parsed;
            maxIntervalS = *interval;
            labelWidth   = *label;
            dateWidth    = *date;
        }
        const auto         axisColor   = name("axisColorToken");
        const auto         written     = name("grid");
        const auto         requirement = name("requirement");
        const auto         source      = name("source");
        const auto         categories  = readNames(*spec, "categoryKeys", where, sink);
        const auto         colors      = readNames(*spec, "colorTokens", where, sink);
        const auto         maxPoints   = readUInt32(*spec, "maxPoints", where, sink);
        const auto         series      = readUInt32(*spec, "series", where, sink);
        const auto         xFraction   = readUInt32(*spec, "xFractionDigits", where, sink);
        const auto         yFraction   = readUInt32(*spec, "yFractionDigits", where, sink);
        const auto         xMinimum    = readInteger(*spec, "xMinimum", where, sink);
        const auto         xMaximum    = readInteger(*spec, "xMaximum", where, sink);
        const auto         yMinimum    = readInteger(*spec, "yMinimum", where, sink);
        const auto         yMaximum    = readInteger(*spec, "yMaximum", where, sink);
        const auto         xTicks      = readChartTicks(*spec, "xTicks", where, document, sink);
        const auto         yTicks      = readChartTicks(*spec, "yTicks", where, document, sink);
        const json::Value* plot        = spec->find("plot");
        if (plot == nullptr || !expectObject(*plot, std::format("{} plot", where), plotMembers, sink)) {
            return sink.fail(memberWrong, std::format("{} member 'plot' is missing or not a rectangle", where));
        }
        const auto x      = readInt32(*plot, "x", where, sink);
        const auto y      = readInt32(*plot, "y", where, sink);
        const auto width  = readInt32(*plot, "width", where, sink);
        const auto height = readInt32(*plot, "height", where, sink);
        if (!axisColor || !written || !requirement || !source || !categories || !colors || !maxPoints || !series || !xFraction || !yFraction || !xMinimum
            || !xMaximum || !yMinimum || !yMaximum || !xTicks || !yTicks || !x || !y || !width || !height) {
            return false;
        }
        const auto grid = ms::chartGridFromWire(*written);
        if (!grid.has_value() || *series > ms::maxChartSeries || *maxPoints > ms::maxChartPoints || *xFraction > 9 || *yFraction > 9) {
            return sink.fail(memberWrong, std::format("{} names an unknown grid, or a count beyond what a chart can carry", where));
        }
        payload = ms::ChartSpec{.kind            = *chartKind,
                                .requirement     = *requirement,
                                .source          = *source,
                                .axisColorToken  = *axisColor,
                                .grid            = *grid,
                                .series          = static_cast<std::uint8_t>(*series),
                                .maxPoints       = static_cast<std::uint16_t>(*maxPoints),
                                .xMinimum        = *xMinimum,
                                .xMaximum        = *xMaximum,
                                .yMinimum        = *yMinimum,
                                .yMaximum        = *yMaximum,
                                .xFractionDigits = static_cast<std::uint8_t>(*xFraction),
                                .yFractionDigits = static_cast<std::uint8_t>(*yFraction),
                                .plot            = ms::NodeRect{.x = *x, .y = *y, .width = *width, .height = *height},
                                .colorTokens     = document.internList(*colors),
                                .categoryKeys    = document.internList(*categories),
                                .xTicks          = *xTicks,
                                .yTicks          = *yTicks,
                                .markerKeys      = document.internList(markerKeys),
                                .timeFormat      = timeFormat,
                                .maxIntervalS    = maxIntervalS,
                                .labelWidth      = labelWidth,
                                .dateWidth       = dateWidth};
        return true;
    }
    if (const auto scalarKind = ms::scalarKindFromWire(kind); scalarKind.has_value() || kind == "Scale") {
        static constexpr std::array<std::string_view, 10> scalarMembers{"colorToken",  "fractionDigits", "maximum",    "minimum",    "orientation",
                                                                        "requirement", "source",         "startAngle", "sweepAngle", "zones"};
        static constexpr std::array<std::string_view, 14> scaleMembers{"colorToken", "fractionDigits", "labels",     "majorStep",  "maximum",
                                                                       "minimum",    "minorStep",      "orientation", "requirement", "shape",
                                                                       "startAngle", "sweepAngle",     "ticks",      "zones"};
        if (!expectObject(*spec,
                          where,
                          scalarKind.has_value() ? std::span<const std::string_view>{scalarMembers} : std::span<const std::string_view>{scaleMembers},
                          sink)) {
            return false;
        }
        const auto colorToken  = name("colorToken");
        const auto requirement = name("requirement");
        const auto written     = name("orientation");
        const auto fraction    = readUInt32(*spec, "fractionDigits", where, sink);
        const auto minimum     = readInteger(*spec, "minimum", where, sink);
        const auto maximum     = readInteger(*spec, "maximum", where, sink);
        const auto start       = readInt32(*spec, "startAngle", where, sink);
        const auto sweep       = readInt32(*spec, "sweepAngle", where, sink);
        const auto zones       = readZones(*spec, where, document, sink);
        if (!colorToken || !requirement || !written || !fraction || !minimum || !maximum || !start || !sweep || !zones) {
            return false;
        }
        if (*fraction > 9) {
            return sink.fail(memberWrong, std::format("{} member 'fractionDigits' is above 9", where));
        }
        ms::Orientation orientation = ms::Orientation::Unspecified;
        if (!written->empty()) {
            const auto read = ms::orientationFromWire(*written);
            if (!read.has_value()) {
                return sink.fail(memberWrong, std::format("{} member 'orientation' names unknown Orientation '{}'", where, *written));
            }
            orientation = *read;
        }
        if (scalarKind.has_value()) {
            const auto source = name("source");
            if (!source.has_value()) {
                return false;
            }
            payload = ms::ScalarSpec{.kind           = *scalarKind,
                                     .requirement    = *requirement,
                                     .source         = *source,
                                     .colorToken     = *colorToken,
                                     .orientation    = orientation,
                                     .minimum        = *minimum,
                                     .maximum        = *maximum,
                                     .fractionDigits = static_cast<std::uint8_t>(*fraction),
                                     .startAngle     = *start,
                                     .sweepAngle     = *sweep,
                                     .zones          = *zones};
            return true;
        }
        const auto shapeName  = name("shape");
        const auto labelsName = name("labels");
        const auto major      = readInteger(*spec, "majorStep", where, sink);
        const auto minor      = readInteger(*spec, "minorStep", where, sink);
        const auto ticks      = readTicks(*spec, where, document, sink);
        if (!shapeName || !labelsName || !major || !minor || !ticks) {
            return false;
        }
        const auto shape  = ms::scaleShapeFromWire(*shapeName);
        const auto labels = ms::scaleLabelsFromWire(*labelsName);
        if (!shape.has_value() || !labels.has_value()) {
            return sink.fail(memberWrong, std::format("{} names an unknown scale shape or labels value", where));
        }
        payload = ms::ScaleSpec{.requirement    = *requirement,
                                .colorToken     = *colorToken,
                                .shape          = *shape,
                                .labels         = *labels,
                                .orientation    = orientation,
                                .minimum        = *minimum,
                                .maximum        = *maximum,
                                .majorStep      = *major,
                                .minorStep      = *minor,
                                .fractionDigits = static_cast<std::uint8_t>(*fraction),
                                .startAngle     = *start,
                                .sweepAngle     = *sweep,
                                .zones          = *zones,
                                .ticks          = *ticks};
        return true;
    }
    if (const auto markKind = ms::markKindFromWire(kind); markKind.has_value()) {
        static constexpr std::array<std::string_view, 8> markMembers{"columns",     "correction", "modulePixels", "modules",
                                                                     "payload",     "requirement", "rows",        "symbology"};
        if (!expectObject(*spec, where, markMembers, sink)) {
            return false;
        }
        const auto payloadText = name("payload");
        const auto requirement = name("requirement");
        const auto correction  = name("correction");
        const auto symbology   = name("symbology");
        const auto modules     = readIconRects(*spec, where, sink, "modules");
        const auto columns     = readUInt32(*spec, "columns", where, sink);
        const auto rows        = readUInt32(*spec, "rows", where, sink);
        const auto pixels      = readUInt32(*spec, "modulePixels", where, sink);
        if (!payloadText || !requirement || !correction || !symbology || !modules || !columns || !rows || !pixels) {
            return false;
        }
        constexpr std::uint32_t most = std::numeric_limits<std::uint16_t>::max();
        if (*columns > most || *rows > most || *pixels > most) {
            return sink.fail(memberWrong, std::format("{} states a mark extent past 65535", where));
        }
        const auto level = correction->empty() ? std::optional{ms::QrCorrection::Unspecified} : ms::qrCorrectionFromWire(*correction);
        const auto code  = symbology->empty() ? std::optional{ms::Symbology::Unspecified} : ms::symbologyFromWire(*symbology);
        if (!level || !code) {
            return sink.fail(memberWrong, std::format("{} names a correction level or symbology outside its set", where));
        }
        payload = ms::MarkSpec{.kind         = *markKind,
                               .correction   = *level,
                               .symbology    = *code,
                               .payload      = *payloadText,
                               .columns      = static_cast<std::uint16_t>(*columns),
                               .rows         = static_cast<std::uint16_t>(*rows),
                               .modulePixels = static_cast<std::uint16_t>(*pixels),
                               .modules      = document.internIconRects(*modules),
                               .requirement  = *requirement};
        return true;
    }
    if (kind == "Icon") {
        if (!expectObject(*spec, where, iconMembers, sink)) {
            return false;
        }
        const auto         iconId      = name("iconId");
        const auto         colorToken  = name("colorToken");
        const auto         requirement = name("requirement");
        const auto         rects       = readIconRects(*spec, where, sink);
        const json::Value* flag        = spec->find("directional");
        if (!iconId.has_value() || !colorToken.has_value() || !requirement.has_value() || !rects.has_value()) {
            return false;
        }
        std::optional<bool> directional;
        if (flag != nullptr) {
            if (const auto read = flag->asBool(); read.has_value()) {
                directional = *read;
            }
        }
        if (!directional.has_value()) {
            return sink.fail(memberWrong, std::format("{} member 'directional' is missing or is not a boolean", where));
        }
        payload = ms::IconSpec{.iconId      = *iconId,
                               .colorToken  = *colorToken,
                               .directional = *directional,
                               .rects       = document.internIconRects(*rects),
                               .requirement = *requirement};
        return true;
    }
    return sink.fail(kindUnknown,
                     std::format("{} names the component '{}', which is not in the dictionary", what, kind),
                     "a compiled node's kind is a member of the component dictionary");
}

/// The `focus` member (ADR-060). Its consistency with the nodes is `validate()`'s.
[[nodiscard]] bool readFocus(const json::Value& focus, ScreenDocument& document, const Sink& sink) {
    static constexpr std::array<std::string_view, 4> members{"initial", "mirroredNeighbours", "neighbours", "order"};
    static constexpr std::array<std::string_view, 2> orderMembers{"group", "node"};
    static constexpr std::array<std::string_view, 4> stopMembers{"node", "part", "towards", "view"};
    if (!expectObject(focus, "the focus", members, sink)) {
        return false;
    }
    std::deque<std::string>       names;
    const auto                    name = [&names](std::string_view text) -> std::string_view { return names.emplace_back(text); };
    std::vector<ms::FocusStop>    order;
    const json::Value*            list = focus.find("order");
    const json::Value*            initial = focus.find("initial");
    if (list == nullptr || list->kind() != json::Value::Kind::Array || initial == nullptr || !initial->asString()) {
        return sink.fail(memberWrong, "the focus needs an 'initial' string and an 'order' array");
    }
    for (const json::Value& entry : list->elements()) {
        if (!expectObject(entry, "a focus stop", orderMembers, sink)) {
            return false;
        }
        const json::Value* node  = entry.find("node");
        const json::Value* group = entry.find("group");
        if (node == nullptr || !node->asString() || group == nullptr || !group->asUInt() || *group->asUInt() > 255) {
            return sink.fail(memberWrong, "a focus stop needs a node and a group below 256");
        }
        order.push_back({.nodeId = name(*node->asString()), .group = static_cast<std::uint8_t>(*group->asUInt())});
    }
    const auto table = [&](std::string_view key, std::vector<ms::FocusNeighbours>& into) {
        const json::Value* stops = focus.find(key);
        if (stops == nullptr || stops->kind() != json::Value::Kind::Array) {
            return sink.fail(memberWrong, std::format("the focus member '{}' is not an array", key));
        }
        for (const json::Value& entry : stops->elements()) {
            if (!expectObject(entry, "a focus neighbour", stopMembers, sink)) {
                return false;
            }
            const json::Value* node    = entry.find("node");
            const json::Value* part    = entry.find("part");
            const json::Value* towards = entry.find("towards");
            if (node == nullptr || !node->asString() || part == nullptr || !part->asUInt() || *part->asUInt() > 255 || towards == nullptr
                || towards->kind() != json::Value::Kind::Array || towards->elements().size() != 4) {
                return sink.fail(memberWrong, "a focus neighbour needs a node, a part and four directions");
            }
            ms::FocusNeighbours stop{.nodeId = name(*node->asString()), .part = static_cast<std::uint8_t>(*part->asUInt())};
            if (const json::Value* view = entry.find("view"); view != nullptr) {
                // Omitted when zero, so zero is not a spelling the writer produced.
                if (!view->asUInt() || *view->asUInt() == 0 || *view->asUInt() > 255) {
                    return sink.fail(memberWrong, "a focus neighbour's view is 1 to 255");
                }
                stop.view = static_cast<std::uint8_t>(*view->asUInt());
            }
            for (std::size_t direction = 0; direction < 4; ++direction) {
                const auto next = towards->elements()[direction].asInt();
                if (!next || *next < -1 || *next >= ms::noFocusNeighbour) {
                    return sink.fail(memberWrong, "a focus direction is -1 or an index of the table");
                }
                stop.towards[direction] = *next < 0 ? ms::noFocusNeighbour : static_cast<std::uint16_t>(*next);
            }
            into.push_back(stop);
        }
        return true;
    };
    std::vector<ms::FocusNeighbours> neighbours;
    std::vector<ms::FocusNeighbours> mirrored;
    if (!table("neighbours", neighbours) || !table("mirroredNeighbours", mirrored)) {
        return false;
    }
    document.setFocus(order, *initial->asString(), neighbours, mirrored);
    return true;
}

}  // namespace

PackageReadResult readPackage(std::string_view text, std::string file) {
    PackageReadResult result;
    const Sink        sink{std::move(file), result.diagnostics};

    auto parsed = json::parse(text);
    if (!parsed.has_value()) {
        sink.fail(bytesUnparsed,
                  std::format("the file is not canonical JSON: {} at byte {}", json::describe(parsed.error().code), parsed.error().offset),
                  "canonical form is what mdux.evidence.json writes; re-bake rather than editing the artifact");
        return result;
    }

    static constexpr std::array<std::string_view, 18> rootMembers{"approvedIconPackages",
                                                                  "requiredSlots",
                                                                  "role",
                                                                  "roles",
                                                                  "showsPatientData",
                                                                  "requiresStatedQuality",
                                                                  "focus",
                                                                  "fontSheet",
                                                                  "approvedImagePackages",
                                                                  "approvedTextPackages",
                                                                  "approvedThemes",
                                                                  "budget",
                                                                  "id",
                                                                  "kind",
                                                                  "nodes",
                                                                  "schemaVersion",
                                                                  "surfaceHeight",
                                                                  "surfaceWidth"};
    static constexpr std::array<std::string_view, 3> budgetMembers{"maxCommands", "maxIndices", "maxVertices"};
    static constexpr std::array<std::string_view, 8> nodeMembers{"bounds", "glyphBound", "id", "kind", "mirroredBounds", "page", "roles", "spec"};
    static constexpr std::array<std::string_view, 3> approvalMembers{"locale", "packageId", "packageSha256"};
    static constexpr std::array<std::string_view, 4> imageApprovalMembers{"height", "packageId", "packageSha256", "width"};
    static constexpr std::array<std::string_view, 2>  themeApprovalMembers{"id", "packageSha256"};
    static constexpr std::array<std::string_view, 2>  iconApprovalMembers{"packageId", "packageSha256"};

    const json::Value& root = *parsed;
    if (!expectObject(root, "the package", rootMembers, sink)) {
        return result;
    }

    const auto id            = readName(root, "id", "the package", sink);
    const auto kind          = readName(root, "kind", "the package", sink);
    const auto schemaVersion = readInteger(root, "schemaVersion", "the package", sink);
    const auto surfaceWidth  = readInt32(root, "surfaceWidth", "the package", sink);
    const auto surfaceHeight = readInt32(root, "surfaceHeight", "the package", sink);
    if (!id.has_value() || !kind.has_value() || !schemaVersion.has_value() || !surfaceWidth.has_value() || !surfaceHeight.has_value()) {
        return result;
    }
    if (*kind != ms::packageKind) {
        sink.fail(memberWrong, std::format("the package names the kind '{}' rather than '{}'", *kind, ms::packageKind));
        return result;
    }
    if (static_cast<std::uint64_t>(*schemaVersion) != mdux::evidence::kSchemaVersion) {
        sink.fail(memberWrong,
                  std::format("the package declares schema version {}, and this build reads version {}", *schemaVersion, mdux::evidence::kSchemaVersion));
        return result;
    }

    const json::Value* budgetValue = root.find("budget");
    if (budgetValue == nullptr) {
        sink.fail(memberWrong, "the package is missing the member 'budget'");
        return result;
    }
    if (!expectObject(*budgetValue, "the budget", budgetMembers, sink)) {
        return result;
    }
    const auto maxVertices = readUInt32(*budgetValue, "maxVertices", "the budget", sink);
    const auto maxIndices  = readUInt32(*budgetValue, "maxIndices", "the budget", sink);
    const auto maxCommands = readUInt32(*budgetValue, "maxCommands", "the budget", sink);
    if (!maxVertices.has_value() || !maxIndices.has_value() || !maxCommands.has_value()) {
        return result;
    }

    const json::Value* approvalsValue = root.find("approvedTextPackages");
    if (approvalsValue == nullptr || approvalsValue->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, "the package member 'approvedTextPackages' is missing or is not an array");
        return result;
    }
    std::vector<ms::TextPackageApproval> approvals;
    std::vector<std::string>             approvalLocales;
    std::vector<std::string>             approvalPackageIds;
    approvals.reserve(approvalsValue->elements().size());
    approvalLocales.reserve(approvalsValue->elements().size());
    approvalPackageIds.reserve(approvalsValue->elements().size());
    for (std::size_t index = 0; index < approvalsValue->elements().size(); ++index) {
        const json::Value& entry = approvalsValue->elements()[index];
        const std::string  what  = std::format("approved text package {}", index);
        if (!expectObject(entry, what, approvalMembers, sink)) {
            return result;
        }
        const auto locale        = readName(entry, "locale", what, sink);
        const auto packageId     = readName(entry, "packageId", what, sink);
        const auto packageSha256 = readDigest(entry, "packageSha256", what, sink);
        if (!locale.has_value() || !packageId.has_value() || !packageSha256.has_value()) {
            return result;
        }
        approvalLocales.push_back(*locale);
        approvalPackageIds.push_back(*packageId);
        approvals.push_back(ms::TextPackageApproval{.locale = approvalLocales.back(), .packageId = approvalPackageIds.back(), .packageSha256 = *packageSha256});
    }

    const json::Value* imageApprovalsValue = root.find("approvedImagePackages");
    if (imageApprovalsValue != nullptr && imageApprovalsValue->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, "the package member 'approvedImagePackages' is not an array");
        return result;
    }
    std::vector<ms::ImagePackageApproval> imageApprovals;
    std::vector<std::string>              imageApprovalPackageIds;
    const std::span<const json::Value>    imageApprovalElements = imageApprovalsValue == nullptr ? std::span<const json::Value>{}
                                                                                                 : imageApprovalsValue->elements();
    imageApprovals.reserve(imageApprovalElements.size());
    imageApprovalPackageIds.reserve(imageApprovalElements.size());
    for (std::size_t index = 0; index < imageApprovalElements.size(); ++index) {
        const json::Value& entry = imageApprovalElements[index];
        const std::string  what  = std::format("approved image package {}", index);
        if (!expectObject(entry, what, imageApprovalMembers, sink)) {
            return result;
        }
        const auto packageId     = readName(entry, "packageId", what, sink);
        const auto packageSha256 = readDigest(entry, "packageSha256", what, sink);
        const auto width         = readUInt32(entry, "width", what, sink);
        const auto height        = readUInt32(entry, "height", what, sink);
        if (!packageId.has_value() || !packageSha256.has_value() || !width.has_value() || !height.has_value()) {
            return result;
        }
        imageApprovalPackageIds.push_back(*packageId);
        imageApprovals.push_back(
            ms::ImagePackageApproval{.packageId = imageApprovalPackageIds.back(), .packageSha256 = *packageSha256, .width = *width, .height = *height});
    }

    // Optional, like the image manifest before it: a package written before #398, or for a screen
    // with one appearance, has no such member and reads as an empty set. Present but not an array is
    // refused, so a hand edit cannot turn the closed theme set into something else quietly.
    const json::Value* themeApprovalsValue = root.find("approvedThemes");
    if (themeApprovalsValue != nullptr && themeApprovalsValue->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, "the package member 'approvedThemes' is not an array");
        return result;
    }
    std::vector<ms::ThemeApproval>     themeApprovals;
    std::vector<std::string>           themeApprovalIds;
    const std::span<const json::Value> themeApprovalElements = themeApprovalsValue == nullptr ? std::span<const json::Value>{}
                                                                                              : themeApprovalsValue->elements();
    themeApprovals.reserve(themeApprovalElements.size());
    themeApprovalIds.reserve(themeApprovalElements.size());
    for (std::size_t index = 0; index < themeApprovalElements.size(); ++index) {
        const json::Value& entry = themeApprovalElements[index];
        const std::string  what  = std::format("approved theme {}", index);
        if (!expectObject(entry, what, themeApprovalMembers, sink)) {
            return result;
        }
        const auto themeId       = readName(entry, "id", what, sink);
        const auto packageSha256 = readDigest(entry, "packageSha256", what, sink);
        if (!themeId.has_value() || !packageSha256.has_value()) {
            return result;
        }
        themeApprovalIds.push_back(*themeId);
        themeApprovals.push_back(ms::ThemeApproval{.id = themeApprovalIds.back(), .packageSha256 = *packageSha256});
    }

    // Optional on the same terms as the theme set.
    const json::Value* iconApprovalsValue = root.find("approvedIconPackages");
    if (iconApprovalsValue != nullptr && iconApprovalsValue->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, "the package member 'approvedIconPackages' is not an array");
        return result;
    }
    std::vector<ms::IconPackageApproval> iconApprovals;
    std::deque<std::string>              iconApprovalIds;
    const std::span<const json::Value>   iconApprovalElements = iconApprovalsValue == nullptr ? std::span<const json::Value>{}
                                                                                              : iconApprovalsValue->elements();
    for (std::size_t index = 0; index < iconApprovalElements.size(); ++index) {
        const json::Value& entry = iconApprovalElements[index];
        const std::string  what  = std::format("approved symbol package {}", index);
        if (!expectObject(entry, what, iconApprovalMembers, sink)) {
            return result;
        }
        const auto packageId     = readName(entry, "packageId", what, sink);
        const auto packageSha256 = readDigest(entry, "packageSha256", what, sink);
        if (!packageId.has_value() || !packageSha256.has_value()) {
            return result;
        }
        iconApprovalIds.push_back(*packageId);
        iconApprovals.push_back(ms::IconPackageApproval{.packageId = iconApprovalIds.back(), .packageSha256 = *packageSha256});
    }

    ScreenDocument document;
    document.setHeader(*id,
                       *surfaceWidth,
                       *surfaceHeight,
                       mdux::draw::DrawBudget{.maxVertices = *maxVertices, .maxIndices = *maxIndices, .maxCommands = *maxCommands},
                       approvals,
                       imageApprovals,
                       themeApprovals,
                       iconApprovals);

    // Optional on the same terms: absent is a screen drawn in the Body font alone (#452).
    if (const json::Value* sheetValue = root.find("fontSheet"); sheetValue != nullptr) {
        static constexpr std::array<std::string_view, 3> sheetMembers{"fonts", "pageHeight", "pageWidth"};
        static constexpr std::array<std::string_view, 5> fontMembers{"firstPage", "layoutSha256", "packageId", "pageCount", "pixelSize"};
        if (!expectObject(*sheetValue, "the font sheet", sheetMembers, sink)) {
            return result;
        }
        const auto         pageWidth  = readUInt32(*sheetValue, "pageWidth", "the font sheet", sink);
        const auto         pageHeight = readUInt32(*sheetValue, "pageHeight", "the font sheet", sink);
        const json::Value* fonts      = sheetValue->find("fonts");
        if (!pageWidth.has_value() || !pageHeight.has_value()) {
            return result;
        }
        if (fonts == nullptr || fonts->kind() != json::Value::Kind::Array || fonts->elements().empty()) {
            sink.fail(memberWrong, "the font sheet member 'fonts' is missing or is not a non-empty array");
            return result;
        }
        std::vector<ms::FontApproval> approved;
        std::deque<std::string>       names;
        for (std::size_t index = 0; index < fonts->elements().size(); ++index) {
            const json::Value& entry = fonts->elements()[index];
            const std::string  what  = std::format("sheet font {}", index);
            if (!expectObject(entry, what, fontMembers, sink)) {
                return result;
            }
            const auto packageId = readName(entry, "packageId", what, sink);
            const auto pixelSize = readUInt32(entry, "pixelSize", what, sink);
            const auto firstPage = readUInt32(entry, "firstPage", what, sink);
            const auto pageCount = readUInt32(entry, "pageCount", what, sink);
            const auto layout    = readDigest(entry, "layoutSha256", what, sink);
            if (!packageId.has_value() || !pixelSize.has_value() || !firstPage.has_value() || !pageCount.has_value() || !layout.has_value()) {
                return result;
            }
            names.push_back(*packageId);
            approved.push_back(ms::FontApproval{.packageId    = names.back(),
                                                .pixelSize    = *pixelSize,
                                                .firstPage    = *firstPage,
                                                .pageCount    = *pageCount,
                                                .layoutSha256 = *layout});
        }
        document.setFontSheet({.pageWidth = *pageWidth, .pageHeight = *pageHeight, .fonts = approved});
    }

    // A role variant (#550): the set and the active role, together or not at all. Validity (names, order, the id) is the
    // schema's, at the end; here the shape is read so that the nodes' gates can be.
    std::vector<std::string> roleNames;
    std::string              activeRole;
    if (const json::Value* rolesValue = root.find("roles"); rolesValue != nullptr) {
        const json::Value* roleValue = root.find("role");
        if (rolesValue->kind() != json::Value::Kind::Array || roleValue == nullptr || !roleValue->asString().has_value()
            || rolesValue->elements().size() > ms::maxRoles) {
            sink.fail(memberWrong, "the package members 'roles' and 'role' are an array of at most eight names and a name, together");
            return result;
        }
        for (const json::Value& entry : rolesValue->elements()) {
            const auto name = entry.asString();
            if (!name.has_value()) {
                sink.fail(memberWrong, "the package member 'roles' holds something that is not a name");
                return result;
            }
            roleNames.emplace_back(*name);
        }
        activeRole = std::string{*roleValue->asString()};
        document.declareRoles(roleNames, activeRole);
    } else if (root.find("role") != nullptr) {
        sink.fail(memberWrong, "the package member 'role' is written only with 'roles'");
        return result;
    }

    const json::Value* nodes = root.find("nodes");
    if (nodes == nullptr || nodes->kind() != json::Value::Kind::Array) {
        sink.fail(memberWrong, "the package member 'nodes' is missing or is not an array");
        return result;
    }

    for (std::size_t index = 0; index < nodes->elements().size(); ++index) {
        const json::Value& entry = nodes->elements()[index];
        const std::string  what  = std::format("node {}", index);
        if (!expectObject(entry, what, nodeMembers, sink)) {
            return result;
        }
        const auto nodeId   = readName(entry, "id", what, sink);
        const auto nodeKind = readName(entry, "kind", what, sink);
        const auto bounds   = readRect(entry, what, sink);
        const auto mirrored = readRect(entry, what, sink, "mirroredBounds");
        if (!nodeId.has_value() || !nodeKind.has_value() || !bounds.has_value() || !mirrored.has_value()) {
            return result;
        }
        if (*mirrored != ms::reflectedAcross(*bounds, document.package().surfaceWidth)) {
            sink.fail(schemaRefused, std::format("{} 'mirroredBounds' is not its 'bounds' reflected across the surface", what),
                      "re-bake the screen from its source rather than editing the artifact");
            return result;
        }
        ms::NodePayload payload;
        if (!readSpec(entry, *nodeKind, what, document, payload, sink)) {
            return result;
        }
        std::uint32_t glyphBound = 0;
        if (entry.find("glyphBound") != nullptr) {
            const auto counted = readInteger(entry, "glyphBound", what, sink);
            if (!counted.has_value()) {
                return result;
            }
            // The writer omits a zero, so one is not a spelling it produced.
            if (*counted <= 0 || *counted > std::numeric_limits<std::uint32_t>::max()) {
                sink.fail(memberWrong, std::format("{} 'glyphBound' is not a positive 32-bit count", what));
                return result;
            }
            glyphBound = static_cast<std::uint32_t>(*counted);
        }
        ms::PageRef page{};
        if (const json::Value* placed = entry.find("page"); placed != nullptr) {
            static constexpr std::array<std::string_view, 2> pageMembers{"child", "owner"};
            if (!expectObject(*placed, what + " page", pageMembers, sink)) {
                return result;
            }
            const auto child = readUInt32(*placed, "child", what, sink);
            const auto owner = readUInt32(*placed, "owner", what, sink);
            if (!child.has_value() || !owner.has_value()) {
                return result;
            }
            // Checked before the narrowing; an owner of zero is omitted, never written.
            if ((*child >= ms::maxPages && *child != ms::drawerChild) || *owner == 0 || *owner > std::numeric_limits<std::uint16_t>::max()) {
                sink.fail(memberWrong, std::format("{} 'page' does not name a page", what));
                return result;
            }
            page = {.owner = static_cast<std::uint16_t>(*owner), .child = static_cast<std::uint8_t>(*child)};
        }
        // The roles that may use the node, listed once each in the package's order (the writer's); a spelling that is
        // not that, or that gates a node nobody may use, is refused so two artifacts never mean one thing.
        std::uint8_t gate = 0;
        if (const json::Value* allowed = entry.find("roles"); allowed != nullptr) {
            std::size_t previous = 0;
            bool        first    = true;
            if (allowed->kind() != json::Value::Kind::Array || allowed->elements().empty()) {
                sink.fail(memberWrong, std::format("{} 'roles' is not a non-empty array of names", what));
                return result;
            }
            for (const json::Value& entryRole : allowed->elements()) {
                const auto name  = entryRole.asString();
                const auto found = name.has_value() ? std::ranges::find(roleNames, std::string{*name}) : roleNames.end();
                const auto position = static_cast<std::size_t>(found - roleNames.begin());
                if (found == roleNames.end() || (!first && position <= previous)) {
                    sink.fail(memberWrong, std::format("{} 'roles' names a role the package does not declare, repeats one or is out of order", what));
                    return result;
                }
                gate     = static_cast<std::uint8_t>(gate | (1U << position));
                previous = position;
                first    = false;
            }
        }
        document.addNode(ms::CompiledNode{.id = document.intern(*nodeId), .bounds = *bounds, .payload = payload, .glyphBound = glyphBound, .page = page, .gate = gate});
    }

    if (const json::Value* stated = root.find("requiresStatedQuality"); stated != nullptr) {
        // The writer emits it only as true, so false is not a spelling it produced.
        if (!stated->asBool().value_or(false)) {
            sink.fail(memberWrong, "the package member 'requiresStatedQuality' is written only as true");
            return result;
        }
        document.requireStatedQuality(true);
    }
    if (const json::Value* required = root.find("requiredSlots"); required != nullptr) {
        // The writer emits the list only when it holds a slot, and `validate()` below holds it to the nodes.
        static constexpr std::array<std::string_view, 2> slotMembers{"node", "slot"};
        if (required->kind() != json::Value::Kind::Array || required->elements().empty()) {
            sink.fail(memberWrong, "the package member 'requiredSlots' is not a non-empty array");
            return result;
        }
        std::vector<std::pair<std::string, ms::SlotKind>> read;
        for (const json::Value& entry : required->elements()) {
            if (!expectObject(entry, "a required slot", slotMembers, sink)) {
                return result;
            }
            const auto slotNode = readName(entry, "node", "a required slot", sink);
            const auto slotName = readName(entry, "slot", "a required slot", sink);
            if (!slotNode.has_value() || !slotName.has_value()) {
                return result;
            }
            const auto slotKind = ms::slotKindFromWire(*slotName);
            if (!slotKind.has_value()) {
                sink.fail(memberWrong, std::format("a required slot names the binding '{}', which is not one", *slotName));
                return result;
            }
            read.emplace_back(*slotNode, *slotKind);
        }
        std::vector<ms::RequiredSlot> slots;
        for (const auto& [readNode, readKind] : read) {
            slots.push_back({.nodeId = readNode, .kind = readKind});
        }
        document.setRequiredSlots(slots);
    }
    if (const json::Value* shows = root.find("showsPatientData"); shows != nullptr) {
        if (!shows->asBool().value_or(false)) {
            sink.fail(memberWrong, "the package member 'showsPatientData' is written only as true");
            return result;
        }
        document.declarePatientData(true);
    }
    document.arrangeMirrored();
    if (const json::Value* focus = root.find("focus"); focus != nullptr && !readFocus(*focus, document, sink)) {
        return result;
    }

    // The same check a device runs, and the reason this reader does not repeat the dictionary's
    // required-name rules itself: one authority decides what a compiled screen must contain.
    if (const auto valid = document.package().validate(); !valid.has_value()) {
        sink.fail(schemaRefused,
                  std::format("the screen the file describes is not valid: {}", ms::describe(valid.error())),
                  "re-bake the screen from its source rather than editing the artifact");
        return result;
    }

    result.document = std::move(document);
    return result;
}

}  // namespace mdux::tools::medui
