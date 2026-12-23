// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-21
//
// MduX — mdux.tools.medui.emit
// Role: Implementation of the screen package's two C++ renderings.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/EmitTests.cpp and GeneratedScreenTests.cpp first. Emitted C++ must keep
//      static_assert(screen.validate()), which turns a schema-invalid screen into a consumer build error.

module;

module mdux.tools.medui.emit;

import std;
import mdux.medui.navigation;
import mdux.medui.schema;
import mdux.tools.medui.product;
import mdux.tools.cli;
import mdux.tools.medui.package;

namespace mdux::tools::medui {

namespace {

namespace ms = mdux::medui;

/// Stable diagnostic codes for this tool. A malformed package reports the reader's `SCP0NN` codes
/// instead, since the reader is the thing that found the problem and names it more precisely.
constexpr std::string_view packageUnreadable  = "SCE001";
constexpr std::string_view outputUnwritable   = "SCE002";
constexpr std::string_view identifierReserved = "SCE003";

void report(std::vector<cli::Diagnostic>& diagnostics, std::string file, std::string_view code, std::string message, std::string fixHint = {}) {
    cli::Diagnostic diagnostic;
    diagnostic.file     = std::move(file);
    diagnostic.code     = std::string{code};
    diagnostic.severity = cli::Severity::Error;
    diagnostic.message  = std::move(message);
    diagnostic.fixHint  = std::move(fixHint);
    diagnostics.push_back(std::move(diagnostic));
}

[[nodiscard]] std::optional<std::string> readFile(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary | std::ios::ate};
    if (!file) {
        return std::nullopt;
    }
    // tellg() answers -1 on a stream error rather than throwing, and sizing the string before the
    // check would turn that into a request for 2^64-1 bytes.
    const std::streamoff size = file.tellg();
    if (size < 0 || !file.seekg(0)) {
        return std::nullopt;
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (size > 0) {
        file.read(bytes.data(), size);
        if (!file) {
            return std::nullopt;
        }
    }
    return bytes;
}

/**
 * @brief A validated name as the body of a C++ string literal.
 *
 * Escapes every byte that could end the literal early or change what follows it, rather than only
 * the two that obviously could. That is not defensiveness for its own sake: the `.medui` lexer
 * decodes `\\n` and `\\t` inside a source string, semantic analysis accepts an unrestricted `String`
 * for `requirement`, `source`, `stream_source` and `template`, and the schema then asks only whether
 * a required name is non-empty. A `requirement: "REQ\\nHALT"` is therefore a legal screen whose
 * compiled package is valid, and emitting its decoded newline raw would not merely produce an
 * unhelpful compiler error - it would end the literal and let the rest of the value be read as C++
 * tokens. A code generator must not have that property.
 *
 * Control bytes become three-digit octal escapes rather than `\\xNN`, because a hex escape is greedy:
 * `"\\x0aBC"` is one enormous escape, while `"\\012BC"` is a newline followed by two letters. Bytes at
 * or above 0x80 are left alone - they are continuation bytes of a name that is already valid UTF-8,
 * and the generated file is UTF-8.
 */
[[nodiscard]] std::string escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        switch (character) {
            case '"':
                out += "\\\"";
                continue;
            case '\\':
                out += "\\\\";
                continue;
            case '\n':
                out += "\\n";
                continue;
            case '\r':
                out += "\\r";
                continue;
            case '\t':
                out += "\\t";
                continue;
            default:
                break;
        }
        if (byte < 0x20 || byte == 0x7F) {
            out += std::format("\\{:03o}", byte);
            continue;
        }
        out.push_back(character);
    }
    return out;
}

[[nodiscard]] std::string quoted(std::string_view text) {
    return std::format("\"{}\"", escape(text));
}

/// Appends `.member = "value"` when the name is present. An absent optional name is omitted, which
/// is legal because every spec member carries a default initialiser - #218 made that a property of
/// the type precisely so generated code would not have to spell out what a component did not say.
void appendName(std::string& out, bool& first, std::string_view member, std::string_view value) {
    if (value.empty()) {
        return;
    }
    out  += std::format("{}.{} = {}", first ? "" : ", ", member, quoted(value));
    first = false;
}

/// A closed-set member, emitted as the enumerator rather than as its wire spelling: generated code
/// that named a string would reintroduce the parse this whole path exists to remove. `Unspecified`
/// is never written, because `validate()` has already refused it - so an omitted member here is a
/// screen that would not have compiled.
template <typename Member>
void appendMember(std::string& out, bool& first, std::string_view member, std::string_view type, Member value) {
    const std::string_view spelling = ms::toWire(value);
    if (spelling.empty()) {
        return;
    }
    out  += std::format("{}.{} = mdux::medui::{}::{}", first ? "" : ", ", member, type, spelling);
    first = false;
}

template <typename Number>
void appendNumber(std::string& out, bool& first, std::string_view member, Number value) {
    out  += std::format("{}.{} = {}", first ? "" : ", ", member, value);
    first = false;
}

void appendTransition(std::string& out, bool& first, const ms::TransitionSpec& transition, std::string_view askedBy) {
    if (transition.declared()) {
        out += std::format("{}.transition = {{.kind = mdux::medui::TransitionKind::{}, .durationMs = {}, .easing = mdux::medui::Easing::{}}}",
                           first ? "" : ", ",
                           ms::toWire(transition.kind),
                           unsigned{transition.durationMs},
                           ms::toWire(transition.easing));
        first = false;
    }
    appendName(out, first, "animationRequirement", askedBy);
}

/// Written only for a control that navigates (#529).
void appendNavigation(std::string& out, bool& first, const ms::NavigationSpec& navigation) {
    if (!navigation.declared()) {
        return;
    }
    out  += std::format("{}.navigation = {{.action = mdux::medui::NavigationAction::{}", first ? "" : ", ", ms::toWire(navigation.action));
    first = false;
    bool inner = false;
    appendName(out, inner, "target", navigation.target);
    appendTransition(out, inner, navigation.transition, {});
    out += "}";
}

/// Written only for a control that holds to repeat (#487).
void appendRepeat(std::string& out, bool& first, mdux::medui::HoldRepeat repeat) {
    if (repeat.delayMs == 0 && repeat.intervalMs == 0) {
        return;
    }
    out  += std::format("{}.repeat = {{.delayMs = {}, .intervalMs = {}}}", first ? "" : ", ", repeat.delayMs, repeat.intervalMs);
    first = false;
}

/// Written only for a node drawn in a role other than Body (#452).
void appendFontIndex(std::string& out, bool& first, std::uint8_t fontIndex) {
    if (fontIndex != 0) {
        appendNumber(out, first, "fontIndex", static_cast<unsigned>(fontIndex));
    }
}

void appendSpan(std::string& out, bool& first, std::string_view member, std::string_view arrayName) {
    out  += std::format("{}.{} = {}", first ? "" : ", ", member, arrayName);
    first = false;
}

/// The name of the array holding one node's state keys or per-state tints.
///
/// Indexed by node position rather than by node id: an id may contain `-` and `_`, so sanitising two
/// different ids could produce one array name, and the collision would be a compile error in
/// generated code that names no cause. The node's id goes in a comment beside the array instead.
[[nodiscard]] std::string arrayName(std::string_view what, std::size_t index) {
    return std::format("{}OfNode{}", what, index);
}

/// A scale's measured ticks as one array.
[[nodiscard]] std::string renderScaleTicks(const ms::ScaleSpec& scale, std::string_view name, std::string_view nodeId) {
    std::string out = std::format("/// The ticks of node '{}', measured at build time.\n", escape(nodeId));
    out += std::format("inline constexpr mdux::medui::ScaleTick {}[] = {{\n", name);
    for (const ms::ScaleTick& tick : scale.ticks) {
        out += std::format("    {{.value = {}, .x0 = {}, .y0 = {}, .x1 = {}, .y1 = {}, .major = {}",
                           tick.value,
                           tick.x0,
                           tick.y0,
                           tick.x1,
                           tick.y1,
                           tick.major ? "true" : "false");
        if (!tick.pattern.empty()) {
            out += std::format(", .label = {{.x = {}, .y = {}, .width = {}, .height = {}}}, .pattern = {}",
                               tick.label.x,
                               tick.label.y,
                               tick.label.width,
                               tick.label.height,
                               quoted(tick.pattern));
        }
        out += "},\n";
    }
    return out + "};\n\n";
}

/// One chart axis's measured ticks as one array; nothing for an axis without ticks.
[[nodiscard]] std::string renderChartTicks(std::span<const ms::ChartTick> ticks, std::string_view name, std::string_view nodeId) {
    if (ticks.empty()) {
        return {};
    }
    std::string out = std::format("/// The ticks of one axis of node '{}', measured at build time.\n", escape(nodeId));
    out += std::format("inline constexpr mdux::medui::ChartTick {}[] = {{\n", name);
    for (const ms::ChartTick& tick : ticks) {
        out += std::format("    {{.value = {}, .position = {}, .label = {{.x = {}, .y = {}, .width = {}, .height = {}}}, .pattern = {}}},\n",
                           tick.value,
                           tick.position,
                           tick.label.x,
                           tick.label.y,
                           tick.label.width,
                           tick.label.height,
                           quoted(tick.pattern));
    }
    return out + "};\n\n";
}

/// The `StatusIndicator` and `TextInput` arrays a screen needs, declared before the node table that
/// views them. Both are spans in the schema, so both need storage the generated translation unit
/// owns - which is what makes a compiled screen a value in `.rodata` rather than something built.
[[nodiscard]] std::string renderStateArrays(const ms::ScreenPackage& package) {
    std::string out;
    for (std::size_t index = 0; index < package.nodes.size(); ++index) {
        if (const auto* input = std::get_if<ms::TextInputSpec>(&package.nodes[index].payload); input != nullptr && !input->charsetRanges.empty()) {
            // The set node '<id>' may display, resolved from its `charset:` name at compile time
            // (#297). Emitted as the ranges rather than the name because a device given the name
            // could only look it up in a table shipped beside the screen, which is the exposure the
            // whole boundary exists to avoid.
            out += std::format("/// The characters node '{}' may display: '{}', resolved.\n", escape(package.nodes[index].id), escape(input->charset));
            out += std::format("inline constexpr mdux::font::CharsetRange {}[] = {{", arrayName("charsetRanges", index));
            for (std::size_t range = 0; range < input->charsetRanges.size(); ++range) {
                out += std::format("{}{{.first = {}, .last = {}}}",
                                   range == 0 ? "" : ", ",
                                   static_cast<std::uint32_t>(input->charsetRanges[range].first),
                                   static_cast<std::uint32_t>(input->charsetRanges[range].last));
            }
            out += "};\n\n";
        }
        if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The fields node '{}' shows, and the characters each may hold.\n", escape(package.nodes[index].id));
            for (std::size_t column = 0; column < banner->columns.size(); ++column) {
                const auto ranges = banner->columns[column].charsetRanges;
                if (ranges.empty()) {
                    continue;
                }
                out += std::format("inline constexpr mdux::font::CharsetRange {}Column{}[] = {{", arrayName("charsetRanges", index), column);
                for (std::size_t range = 0; range < ranges.size(); ++range) {
                    out += std::format("{}{{.first = {}, .last = {}}}",
                                       range == 0 ? "" : ", ",
                                       static_cast<std::uint32_t>(ranges[range].first),
                                       static_cast<std::uint32_t>(ranges[range].last));
                }
                out += "};\n";
            }
            out += std::format("inline constexpr mdux::medui::PatientColumn {}[] = {{\n", arrayName("patientColumns", index));
            for (std::size_t column = 0; column < banner->columns.size(); ++column) {
                const ms::PatientColumn& field = banner->columns[column];
                out += std::format("    {{.field = mdux::medui::PatientField::{}, .cells = {}, .x = {}, .width = {}, .gridWidth = {}{}}},\n",
                                   ms::toWire(field.field),
                                   field.cells,
                                   field.x,
                                   field.width,
                                   field.gridWidth,
                                   field.charsetRanges.empty()
                                       ? std::string{}
                                       : std::format(", .charsetRanges = {}Column{}", arrayName("charsetRanges", index), column));
            }
            out += "};\n\n";
        }
        if (const auto* keyboard = std::get_if<ms::KeyboardSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The keys of node '{}' in every approved locale.\n", escape(package.nodes[index].id));
            std::string locales;
            for (std::size_t held = 0; held < keyboard->locales.size(); ++held) {
                const ms::KeyboardLocale& locale  = keyboard->locales[held];
                const std::string         lengths = arrayName(std::format("rowLengths{}", held), index);
                const std::string         keys    = arrayName(std::format("keys{}", held), index);
                out += std::format("inline constexpr std::uint8_t {}[] = {{", lengths);
                for (std::size_t row = 0; row < locale.rowLengths.size(); ++row) {
                    out += std::format("{}{}", row == 0 ? "" : ", ", locale.rowLengths[row]);
                }
                out += "};\n";
                out += std::format("inline constexpr mdux::medui::KeyboardKey {}[] = {{\n", keys);
                for (const ms::KeyboardKey& key : locale.keys) {
                    out += std::format("    {{.command = mdux::medui::KeyCommand::{}, .scalar = {}, .shifted = {}}},\n",
                                       ms::toWire(key.command),
                                       static_cast<std::uint32_t>(key.scalar),
                                       static_cast<std::uint32_t>(key.shifted));
                }
                out += "};\n";
                locales += std::format("    {{.locale = \"{}\", .rowLengths = {}, .keys = {}}},\n", escape(locale.locale), lengths, keys);
            }
            out += std::format("inline constexpr mdux::medui::KeyboardLocale {}[] = {{\n{}}};\n\n", arrayName("keyboardLocales", index), locales);
        }
        if (const auto* date = std::get_if<ms::DateTimeSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The calendar conventions of node '{}' in every approved locale.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr mdux::medui::DateLocale {}[] = {{\n", arrayName("dateLocales", index));
            for (const ms::DateLocale& locale : date->locales) {
                out += std::format("    {{.locale = \"{}\", .firstWeekday = {}, .order = {{",
                                   escape(locale.locale),
                                   static_cast<unsigned>(locale.firstWeekday));
                for (std::size_t column = 0; column < locale.order.size(); ++column) {
                    out += std::format("{}static_cast<mdux::medui::DateField>({})", column == 0 ? "" : ", ", static_cast<unsigned>(locale.order[column]));
                }
                out += "}},\n";
            }
            out += "};\n\n";
        }
        if (const auto* mark = std::get_if<ms::MarkSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The dark modules of node '{}', as encoded at build time.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr mdux::medui::IconRect {}[] = {{\n", arrayName("markModules", index));
            for (const ms::IconRect& rect : mark->modules) {
                out += std::format("    {{.x = {}, .y = {}, .width = {}, .height = {}}},\n", rect.x, rect.y, rect.width, rect.height);
            }
            out += "};\n\n";
        }
        if (const auto* icon = std::get_if<ms::IconSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The rectangles of node '{}': symbol '{}', as baked.\n", escape(package.nodes[index].id), escape(icon->iconId));
            out += std::format("inline constexpr mdux::medui::IconRect {}[] = {{\n", arrayName("iconRects", index));
            for (const ms::IconRect& rect : icon->rects) {
                out += std::format("    {{.x = {}, .y = {}, .width = {}, .height = {}}},\n", rect.x, rect.y, rect.width, rect.height);
            }
            out += "};\n\n";
        }
        if (const auto* button = std::get_if<ms::IconButtonSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The rectangles of node '{}': symbol '{}', as baked.\n", escape(package.nodes[index].id), escape(button->iconId));
            out += std::format("inline constexpr mdux::medui::IconRect {}[] = {{\n", arrayName("iconRects", index));
            for (const ms::IconRect& rect : button->rects) {
                out += std::format("    {{.x = {}, .y = {}, .width = {}, .height = {}}},\n", rect.x, rect.y, rect.width, rect.height);
            }
            out += "};\n\n";
        }
        const auto*                    scalar = std::get_if<ms::ScalarSpec>(&package.nodes[index].payload);
        const auto*                    scale  = std::get_if<ms::ScaleSpec>(&package.nodes[index].payload);
        std::span<const ms::ScaleZone> zones  = scalar != nullptr ? scalar->zones : scale != nullptr ? scale->zones : std::span<const ms::ScaleZone>{};
        if (!zones.empty()) {
            out += std::format("/// The zone bands of node '{}'.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr mdux::medui::ScaleZone {}[] = {{\n", arrayName("zones", index));
            for (const ms::ScaleZone& zone : zones) {
                out += std::format("    {{.low = {}, .high = {}, .colorToken = {}}},\n", zone.low, zone.high, quoted(zone.colorToken));
            }
            out += "};\n\n";
        }
        if (scale != nullptr) {
            out += renderScaleTicks(*scale, arrayName("ticks", index), package.nodes[index].id);
        }
        if (const auto* table = std::get_if<ms::TableSpec>(&package.nodes[index].payload)) {
            const auto names = [&](std::string_view what, std::span<const std::string_view> items, std::string_view array) {
                if (items.empty()) {
                    return;
                }
                out += std::format("/// The {} of node '{}'.\n", what, escape(package.nodes[index].id));
                out += std::format("inline constexpr std::string_view {}[] = {{", arrayName(array, index));
                for (std::size_t item = 0; item < items.size(); ++item) {
                    out += std::format("{}{}", item == 0 ? "" : ", ", quoted(items[item]));
                }
                out += "};\n\n";
            };
            names("column header keys", table->columnKeys, "tableColumns");
            names("cell word keys", table->textKeys, "tableTexts");
            names("cell state keys", table->stateKeys, "tableStates");
            names("numeric templates", table->templateIds, "tableTemplates");
            names("numeric patterns", table->templatePatterns, "tablePatterns");
            out += std::format("/// The cell kinds of node '{}'.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr mdux::medui::CellKind {}[] = {{", arrayName("tableKinds", index));
            for (std::size_t column = 0; column < table->columnKinds.size(); ++column) {
                out += std::format("{}mdux::medui::CellKind::{}", column == 0 ? "" : ", ", ms::toWire(table->columnKinds[column]));
            }
            out += "};\n\n";
        }
        if (const auto* sweep = std::get_if<ms::SweepSpec>(&package.nodes[index].payload)) {
            const auto names = [&](std::string_view what, std::span<const std::string_view> items, std::string_view array) {
                out += std::format("/// The {} of node '{}'.\n", what, escape(package.nodes[index].id));
                out += std::format("inline constexpr std::string_view {}[] = {{", arrayName(array, index));
                for (std::size_t item = 0; item < items.size(); ++item) {
                    out += std::format("{}{}", item == 0 ? "" : ", ", quoted(items[item]));
                }
                out += "};\n\n";
            };
            names("channel streams", sweep->streamSources, "sweepStreams");
            names("channel name keys", sweep->labelKeys, "sweepLabels");
            names("channel colours", sweep->colorTokens, "sweepColors");
        }
        if (const auto* chart = std::get_if<ms::ChartSpec>(&package.nodes[index].payload)) {
            const auto names = [&](std::string_view what, std::span<const std::string_view> items, std::string_view array) {
                if (items.empty()) {
                    return;
                }
                out += std::format("/// The {} of node '{}'.\n", what, escape(package.nodes[index].id));
                out += std::format("inline constexpr std::string_view {}[] = {{", arrayName(array, index));
                for (std::size_t item = 0; item < items.size(); ++item) {
                    out += std::format("{}{}", item == 0 ? "" : ", ", quoted(items[item]));
                }
                out += "};\n\n";
            };
            names("series colours", chart->colorTokens, "chartColors");
            names("category keys", chart->categoryKeys, "chartKeys");
            names("event marker keys", chart->markerKeys, "chartMarkers");
            out += renderChartTicks(chart->xTicks, arrayName("chartXTicks", index), package.nodes[index].id);
            out += renderChartTicks(chart->yTicks, arrayName("chartYTicks", index), package.nodes[index].id);
        }
        if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The regions of node '{}', each with its own requirement.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr mdux::medui::RegionHit {}[] = {{\n", arrayName("regions", index));
            for (const ms::RegionHit& region : selector->regions) {
                out += std::format("    {{.textKey = {}, .x = {}, .y = {}, .width = {}, .height = {}, .requirement = {}}},\n",
                                   quoted(region.textKey),
                                   region.x,
                                   region.y,
                                   region.width,
                                   region.height,
                                   quoted(region.requirement));
            }
            out += "};\n\n";
        }
        if (const auto* group = std::get_if<ms::ButtonGroupSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The keys of node '{}'.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("groupKeys", index));
            for (std::size_t key = 0; key < group->keys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(group->keys[key]));
            }
            out += "};\n\n";
        }
        if (const auto* choice = std::get_if<ms::ChoiceSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The keys of node '{}'.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("choiceKeys", index));
            for (std::size_t key = 0; key < choice->keys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(choice->keys[key]));
            }
            out += "};\n\n";
        }
        if (const auto* selection = std::get_if<ms::SelectionSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The options of node '{}'.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("selectionKeys", index));
            for (std::size_t key = 0; key < selection->keys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(selection->keys[key]));
            }
            out += "};\n\n";
        }
        if (const auto* toast = std::get_if<ms::ToastSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The notices node '{}' selects among.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("noticeMessages", index));
            for (std::size_t key = 0; key < toast->messageKeys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(toast->messageKeys[key]));
            }
            out += "};\n\n";
        }
        if (const auto* menu = std::get_if<ms::MenuSpec>(&package.nodes[index].payload)) {
            for (const auto& [what, prefix, values] : {std::tuple{"item words", "menuKeys", menu->itemKeys}, std::tuple{"targets", "menuTargets", menu->targets}}) {
                out += std::format("/// The {} of node '{}'.\n", what, escape(package.nodes[index].id));
                out += std::format("inline constexpr std::string_view {}[] = {{", arrayName(prefix, index));
                for (std::size_t key = 0; key < values.size(); ++key) {
                    out += std::format("{}{}", key == 0 ? "" : ", ", quoted(values[key]));
                }
                out += "};\n\n";
            }
        }
        if (const auto* paged = std::get_if<ms::PagedSpec>(&package.nodes[index].payload); paged != nullptr && ms::pagedTitled(paged->kind)) {
            out += std::format("/// The tab or step words of node '{}'.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("tabKeys", index));
            for (std::size_t key = 0; key < paged->tabKeys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(paged->tabKeys[key]));
            }
            out += "};\n\n";
        }
        if (const auto* alarm = std::get_if<ms::AlarmSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The messages node '{}' selects among.\n", escape(package.nodes[index].id));
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("alarmMessages", index));
            for (std::size_t key = 0; key < alarm->messageKeys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(alarm->messageKeys[key]));
            }
            out += "};\n\n";
        }
        if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&package.nodes[index].payload)) {
            out += std::format("/// The states node '{}' shows: their words, symbols and tints.\n", escape(package.nodes[index].id));
            for (std::size_t state = 0; state < device->symbols.size(); ++state) {
                out += std::format("inline constexpr mdux::medui::IconRect {}State{}[] = {{\n", arrayName("statusRects", index), state);
                for (const ms::IconRect& rect : device->symbols[state].rects) {
                    out += std::format("    {{.x = {}, .y = {}, .width = {}, .height = {}}},\n", rect.x, rect.y, rect.width, rect.height);
                }
                out += "};\n";
            }
            out += std::format("inline constexpr mdux::medui::DeviceStatusSymbol {}[] = {{\n", arrayName("statusSymbols", index));
            for (std::size_t state = 0; state < device->symbols.size(); ++state) {
                const ms::DeviceStatusSymbol& symbol = device->symbols[state];
                out += std::format("    {{.iconId = {}, .directional = {}, .width = {}, .height = {}, .rects = {}State{}}},\n",
                                   quoted(symbol.iconId),
                                   symbol.directional ? "true" : "false",
                                   symbol.width,
                                   symbol.height,
                                   arrayName("statusRects", index),
                                   state);
            }
            out += "};\n";
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("stateKeys", index));
            for (std::size_t key = 0; key < device->stateKeys.size(); ++key) {
                out += std::format("{}{}", key == 0 ? "" : ", ", quoted(device->stateKeys[key]));
            }
            out += "};\n";
            if (!device->colorTokens.empty()) {
                out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("colorTokens", index));
                for (std::size_t token = 0; token < device->colorTokens.size(); ++token) {
                    out += std::format("{}{}", token == 0 ? "" : ", ", quoted(device->colorTokens[token]));
                }
                out += "};\n";
            }
            out += "\n";
        }
        const auto* status = std::get_if<ms::StatusIndicatorSpec>(&package.nodes[index].payload);
        if (status == nullptr) {
            continue;
        }
        out += std::format("/// The states node '{}' shows, and the tint each one carries.\n", escape(package.nodes[index].id));
        out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("stateKeys", index));
        for (std::size_t key = 0; key < status->stateKeys.size(); ++key) {
            out += std::format("{}{}", key == 0 ? "" : ", ", quoted(status->stateKeys[key]));
        }
        out += "};\n";
        if (!status->colorTokens.empty()) {
            out += std::format("inline constexpr std::string_view {}[] = {{", arrayName("colorTokens", index));
            for (std::size_t token = 0; token < status->colorTokens.size(); ++token) {
                out += std::format("{}{}", token == 0 ? "" : ", ", quoted(status->colorTokens[token]));
            }
            out += "};\n";
        }
        out += "\n";
    }
    return out;
}

[[nodiscard]] std::string renderApprovals(const ms::ScreenPackage& package) {
    if (package.approvedTextPackages.empty()) {
        return "/// This screen was compiled without text packages.\n"
               "inline constexpr std::span<const mdux::medui::TextPackageApproval> approvedTextPackages{};\n\n";
    }

    std::string out = "/// The exact per-locale text packages measured when this screen was compiled.\n"
                      "inline constexpr mdux::medui::TextPackageApproval approvedTextPackages[] = {\n";
    for (const ms::TextPackageApproval& approval : package.approvedTextPackages) {
        out += std::format("    {{.locale = {}, .packageId = {}, .packageSha256 = {{", quoted(approval.locale), quoted(approval.packageId));
        for (std::size_t index = 0; index < approval.packageSha256.size(); ++index) {
            if (index != 0) {
                out += ", ";
            }
            out += std::to_string(approval.packageSha256[index]);
        }
        out += "}},\n";
    }
    out += "};\n\n";
    return out;
}

[[nodiscard]] std::string renderImageApprovals(const ms::ScreenPackage& package) {
    if (package.approvedImagePackages.empty()) {
        return "/// This screen was compiled without image packages.\n"
               "inline constexpr std::span<const mdux::medui::ImagePackageApproval> approvedImagePackages{};\n\n";
    }
    std::string out = "/// The exact image packages measured when this screen was compiled.\n"
                      "inline constexpr mdux::medui::ImagePackageApproval approvedImagePackages[] = {\n";
    for (const ms::ImagePackageApproval& approval : package.approvedImagePackages) {
        out += std::format("    {{.packageId = {}, .packageSha256 = {{", quoted(approval.packageId));
        for (std::size_t index = 0; index < approval.packageSha256.size(); ++index) {
            if (index != 0)
                out += ", ";
            out += std::to_string(approval.packageSha256[index]);
        }
        out += std::format("}}, .width = {}, .height = {}}},\n", approval.width, approval.height);
    }
    out += "};\n\n";
    return out;
}

[[nodiscard]] std::string renderThemeApprovals(const ms::ScreenPackage& package) {
    if (package.approvedThemes.empty()) {
        return "/// This screen was compiled with one appearance: the governed palette.\n"
               "inline constexpr std::span<const mdux::medui::ThemeApproval> approvedThemes{};\n\n";
    }
    std::string out = "/// The closed, ordered theme set this screen was compiled against; a position is a theme index.\n"
                      "inline constexpr mdux::medui::ThemeApproval approvedThemes[] = {\n";
    for (const ms::ThemeApproval& approval : package.approvedThemes) {
        out += std::format("    {{.id = {}, .packageSha256 = {{", quoted(approval.id));
        for (std::size_t index = 0; index < approval.packageSha256.size(); ++index) {
            if (index != 0)
                out += ", ";
            out += std::to_string(approval.packageSha256[index]);
        }
        out += "}},\n";
    }
    out += "};\n\n";
    return out;
}

/**
 * @brief One node's payload as a spec initialiser.
 *
 * Members are written in declaration order, because a designated initialiser out of order is
 * ill-formed - so this function and `mdux.medui.schema` are coupled, and the `static_assert` in the
 * generated source is what reports a divergence at the point it happens.
 */
/// The font sheet of a screen drawing in several typography roles (#452); empty text otherwise, so a
/// screen drawn in the Body font alone emits what it always did.
[[nodiscard]] std::string renderFontSheet(const ms::ScreenPackage& package) {
    if (package.fontSheet.fonts.empty()) {
        return {};
    }
    std::string out = "/// The fonts of this screen, in the order their pages are stacked in its coverage sheet.\n"
                      "inline constexpr mdux::medui::FontApproval sheetFonts[] = {\n";
    for (const ms::FontApproval& font : package.fontSheet.fonts) {
        out += std::format("    {{.packageId = {}, .pixelSize = {}, .firstPage = {}, .pageCount = {}, .layoutSha256 = {{",
                           quoted(font.packageId),
                           font.pixelSize,
                           font.firstPage,
                           font.pageCount);
        for (std::size_t index = 0; index < font.layoutSha256.size(); ++index) {
            if (index != 0) {
                out += ", ";
            }
            out += std::to_string(font.layoutSha256[index]);
        }
        out += "}},\n";
    }
    out += "};\n\n";
    return out;
}

[[nodiscard]] std::string renderIconApprovals(const ms::ScreenPackage& package) {
    if (package.approvedIconPackages.empty()) {
        return "/// This screen was compiled without symbol packages.\n"
               "inline constexpr std::span<const mdux::medui::IconPackageApproval> approvedIconPackages{};\n\n";
    }
    std::string out = "/// The symbol packages this screen's icons were copied from.\n"
                      "inline constexpr mdux::medui::IconPackageApproval approvedIconPackages[] = {\n";
    for (const ms::IconPackageApproval& approval : package.approvedIconPackages) {
        out += std::format("    {{.packageId = {}, .packageSha256 = {{", quoted(approval.packageId));
        for (std::size_t index = 0; index < approval.packageSha256.size(); ++index) {
            if (index != 0)
                out += ", ";
            out += std::to_string(approval.packageSha256[index]);
        }
        out += "}},\n";
    }
    out += "};\n\n";
    return out;
}

[[nodiscard]] std::string renderPayload(const ms::CompiledNode& node, std::size_t index) {
    std::string out;
    bool        first = true;

    if (const auto* panel = std::get_if<ms::PanelSpec>(&node.payload)) {
        out = "mdux::medui::PanelSpec{";
        appendName(out, first, "colorToken", panel->colorToken);
    } else if (const auto* label = std::get_if<ms::LabelSpec>(&node.payload)) {
        out = "mdux::medui::LabelSpec{";
        appendName(out, first, "textKey", label->textKey);
        appendName(out, first, "colorToken", label->colorToken);
        appendFontIndex(out, first, label->fontIndex);
    } else if (const auto* clock = std::get_if<ms::ClockSpec>(&node.payload)) {
        out = "mdux::medui::ClockSpec{";
        appendMember(out, first, "format", "ClockFormat", clock->format);
        appendFontIndex(out, first, clock->fontIndex);
    } else if (const auto* duration = std::get_if<ms::DurationSpec>(&node.payload)) {
        out = "mdux::medui::DurationSpec{";
        if (!duration->requirement.empty()) {
            appendName(out, first, "requirement", duration->requirement);
        }
        appendName(out, first, "source", duration->source);
        appendName(out, first, "colorToken", duration->colorToken);
        appendMember(out, first, "kind", "DurationKind", duration->kind);
        appendMember(out, first, "format", "DurationFormat", duration->format);
    } else if (const auto* message = std::get_if<ms::MessageSpec>(&node.payload)) {
        out = "mdux::medui::MessageSpec{";
        appendName(out, first, "textKey", message->textKey);
        appendName(out, first, "source", message->source);
        appendName(out, first, "colorToken", message->colorToken);
        appendName(out, first, "requirement", message->requirement);
    } else if (const auto* image = std::get_if<ms::ImageSpec>(&node.payload)) {
        out = "mdux::medui::ImageSpec{";
        appendName(out, first, "source", image->source);
    } else if (const auto* viewport = std::get_if<ms::VulkanViewportSpec>(&node.payload)) {
        out = "mdux::medui::VulkanViewportSpec{";
        appendName(out, first, "streamSource", viewport->streamSource);
    } else if (const auto* sweep = std::get_if<ms::SweepSpec>(&node.payload)) {
        out = "mdux::medui::SweepSpec{";
        appendName(out, first, "requirement", sweep->requirement);
        appendSpan(out, first, "streamSources", arrayName("sweepStreams", index));
        appendSpan(out, first, "labelKeys", arrayName("sweepLabels", index));
        appendSpan(out, first, "colorTokens", arrayName("sweepColors", index));
        appendNumber(out, first, "sweepMs", sweep->sweepMs);
        appendNumber(out, first, "eraseBar", sweep->eraseBar);
        appendMember(out, first, "grid", "WaveformGrid", sweep->grid);
        appendNumber(out, first, "gridTimeMs", sweep->gridTimeMs);
        appendNumber(out, first, "squareMm", sweep->squareMm);
        appendNumber(out, first, "pixelPitchUm", sweep->pixelPitchUm);
        appendNumber(out, first, "gridAmplitude", sweep->gridAmplitude);
        appendNumber(out, first, "amplitudeMin", sweep->amplitudeMin);
        appendNumber(out, first, "fractionDigits", sweep->fractionDigits);
        appendName(out, first, "unitId", sweep->unitId);
        appendName(out, first, "unit", sweep->unit);
    } else if (const auto* trace = std::get_if<ms::SignalTraceSpec>(&node.payload)) {
        out = "mdux::medui::SignalTraceSpec{";
        appendName(out, first, "streamSource", trace->streamSource);
        appendName(out, first, "colorToken", trace->colorToken);
    } else if (const auto* button = std::get_if<ms::ButtonSpec>(&node.payload)) {
        out = "mdux::medui::ButtonSpec{";
        appendName(out, first, "labelKey", button->labelKey);
        appendName(out, first, "colorToken", button->colorToken);
        appendName(out, first, "source", button->source);
        appendName(out, first, "requirement", button->requirement);
        appendRepeat(out, first, button->repeat);
        appendNavigation(out, first, button->navigation);
    } else if (const auto* iconButton = std::get_if<ms::IconButtonSpec>(&node.payload)) {
        out = "mdux::medui::IconButtonSpec{";
        appendName(out, first, "labelKey", iconButton->labelKey);
        appendName(out, first, "colorToken", iconButton->colorToken);
        appendName(out, first, "source", iconButton->source);
        appendName(out, first, "requirement", iconButton->requirement);
        appendMember(out, first, "placement", "LabelPlacement", iconButton->placement);
        appendName(out, first, "iconId", iconButton->iconId);
        out += std::format(", .directional = {}, .iconWidth = {}, .iconHeight = {}",
                           iconButton->directional ? "true" : "false",
                           iconButton->iconWidth,
                           iconButton->iconHeight);
        appendSpan(out, first, "rects", arrayName("iconRects", index));
        appendRepeat(out, first, iconButton->repeat);
        appendNavigation(out, first, iconButton->navigation);
    } else if (const auto* card = std::get_if<ms::CardSpec>(&node.payload)) {
        out = "mdux::medui::CardSpec{";
        appendName(out, first, "titleKey", card->titleKey);
        appendName(out, first, "colorToken", card->colorToken);
        out += std::format("{}.stroke = {}", first ? "" : ", ", unsigned{card->stroke});
        first = false;
    } else if (const auto* drawer = std::get_if<ms::DrawerSpec>(&node.payload)) {
        out = "mdux::medui::DrawerSpec{";
        out += std::format(".edge = mdux::medui::DrawerEdge::{}", ms::toWire(drawer->edge));
        first = false;
        appendName(out, first, "source", drawer->source);
        appendName(out, first, "requirement", drawer->requirement);
        if (drawer->transition.declared()) {
            out += std::format(", .transition = {{.kind = mdux::medui::TransitionKind::{}, .durationMs = {}, .easing = mdux::medui::Easing::{}}}",
                               ms::toWire(drawer->transition.kind),
                               drawer->transition.durationMs,
                               ms::toWire(drawer->transition.easing));
        }
    } else if (const auto* toast = std::get_if<ms::ToastSpec>(&node.payload)) {
        out = "mdux::medui::ToastSpec{";
        appendSpan(out, first, "messageKeys", arrayName("noticeMessages", index));
        appendName(out, first, "source", toast->source);
        out += std::format(", .durationMs = {}, .queue = {}", toast->durationMs, unsigned{toast->queue});
        if (toast->fade.declared()) {
            out += std::format(", .fade = {{.kind = mdux::medui::TransitionKind::{}, .durationMs = {}, .easing = mdux::medui::Easing::{}}}",
                               ms::toWire(toast->fade.kind),
                               toast->fade.durationMs,
                               ms::toWire(toast->fade.easing));
        }
    } else if (const auto* menu = std::get_if<ms::MenuSpec>(&node.payload)) {
        out = "mdux::medui::MenuSpec{";
        appendSpan(out, first, "itemKeys", arrayName("menuKeys", index));
        appendSpan(out, first, "targets", arrayName("menuTargets", index));
        out += std::format(", .rows = {}", unsigned{menu->rows});
        appendName(out, first, "requirement", menu->requirement);
    } else if (const auto* paged = std::get_if<ms::PagedSpec>(&node.payload)) {
        out = "mdux::medui::PagedSpec{";
        appendMember(out, first, "kind", "PagedKind", paged->kind);
        if (ms::pagedTitled(paged->kind)) {
            appendSpan(out, first, "tabKeys", arrayName("tabKeys", index));
        } else {
            out += std::format("{}.pages = {}", first ? "" : ", ", unsigned{paged->pages});
            first = false;
        }
        appendName(out, first, "source", paged->source);
        appendName(out, first, "requirement", paged->requirement);
        appendTransition(out, first, paged->transition, {});
    } else if (const auto* dialog = std::get_if<ms::DialogSpec>(&node.payload)) {
        out = "mdux::medui::DialogSpec{";
        appendMember(out, first, "kind", "DialogKind", dialog->kind);
        appendMember(out, first, "buttons", "DialogButtons", dialog->buttons);
        appendName(out, first, "titleKey", dialog->titleKey);
        appendName(out, first, "textKey", dialog->textKey);
        appendName(out, first, "source", dialog->source);
        appendName(out, first, "requirement", dialog->requirement);
    } else if (const auto* alarm = std::get_if<ms::AlarmSpec>(&node.payload)) {
        out = "mdux::medui::AlarmSpec{";
        // The member's name is not its wire spelling, which is the component's.
        out  += std::format("{}.kind = mdux::medui::AlarmKind::{}", first ? "" : ", ", alarm->kind == ms::AlarmKind::Banner ? "Banner" : "List");
        first = false;
        appendName(out, first, "requirement", alarm->requirement);
        appendName(out, first, "source", alarm->source);
        appendSpan(out, first, "messageKeys", arrayName("alarmMessages", index));
        out += std::format(", .maxRows = {}", unsigned{alarm->maxRows});
    } else if (const auto* group = std::get_if<ms::ButtonGroupSpec>(&node.payload)) {
        out = "mdux::medui::ButtonGroupSpec{";
        appendName(out, first, "colorToken", group->colorToken);
        appendName(out, first, "source", group->source);
        appendName(out, first, "requirement", group->requirement);
        out  += std::format("{}.columns = {}", first ? "" : ", ", unsigned{group->columns});
        first = false;
        appendSpan(out, first, "keys", arrayName("groupKeys", index));
    } else if (const auto* critical = std::get_if<ms::CriticalButtonSpec>(&node.payload)) {
        out = "mdux::medui::CriticalButtonSpec{";
        appendName(out, first, "requirement", critical->requirement);
        appendName(out, first, "labelKey", critical->labelKey);
        appendName(out, first, "colorToken", critical->colorToken);
        appendMember(out, first, "onPress", "SystemEvent", critical->onPress);
    } else if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node.payload)) {
        out = "mdux::medui::ScreenLockSpec{";
        appendName(out, first, "requirement", lock->requirement);
        appendName(out, first, "source", lock->source);
        appendName(out, first, "labelKey", lock->labelKey);
        appendMember(out, first, "mode", "LockMode", lock->mode);
        appendMember(out, first, "unlock", "UnlockGesture", lock->unlock);
        if (lock->holdMs != 0) {
            out  += std::format("{}.holdMs = {}", first ? "" : ", ", lock->holdMs);
            first = false;
        }
    } else if (const auto* confirm = std::get_if<ms::ConfirmSpec>(&node.payload)) {
        out = "mdux::medui::ConfirmSpec{";
        appendName(out, first, "requirement", confirm->requirement);
        appendName(out, first, "labelKey", confirm->labelKey);
        appendName(out, first, "confirmLabelKey", confirm->confirmLabelKey);
        appendName(out, first, "colorToken", confirm->colorToken);
        appendMember(out, first, "onPress", "SystemEvent", confirm->onPress);
        appendMember(out, first, "mode", "ConfirmMode", confirm->mode);
        if (confirm->holdMs != 0) {
            out  += std::format("{}.holdMs = {}", first ? "" : ", ", confirm->holdMs);
            first = false;
        }
        if (confirm->timeoutMs != 0) {
            out  += std::format("{}.timeoutMs = {}", first ? "" : ", ", confirm->timeoutMs);
            first = false;
        }
    } else if (const auto* limit = std::get_if<ms::LimitSpec>(&node.payload)) {
        out = "mdux::medui::LimitSpec{";
        appendName(out, first, "requirement", limit->requirement);
        appendName(out, first, "lowSource", limit->lowSource);
        appendName(out, first, "highSource", limit->highSource);
        appendName(out, first, "colorToken", limit->colorToken);
        appendNumber(out, first, "minimum", limit->minimum);
        appendNumber(out, first, "maximum", limit->maximum);
        appendNumber(out, first, "step", limit->step);
        appendNumber(out, first, "fractionDigits", limit->fractionDigits);
        appendName(out, first, "unitId", limit->unitId);
        appendName(out, first, "pattern", limit->pattern);
    } else if (const auto* quantity = std::get_if<ms::QuantitySpec>(&node.payload)) {
        out = "mdux::medui::QuantitySpec{";
        appendName(out, first, "requirement", quantity->requirement);
        appendName(out, first, "source", quantity->source);
        appendName(out, first, "templateId", quantity->templateId);
        appendName(out, first, "pattern", quantity->pattern);
        appendName(out, first, "unitId", quantity->unitId);
        appendName(out, first, "unit", quantity->unit);
        appendMember(out, first, "confirm", "QuantityConfirm", quantity->confirm);
        out += std::format("{}.fractionDigits = {}, .hasSoftMin = {}, .hasSoftMax = {}, .hardMin = {}, .hardMax = {}, .softMin = {}, .softMax = {}",
                           first ? "" : ", ",
                           unsigned{quantity->fractionDigits},
                           quantity->hasSoftMin,
                           quantity->hasSoftMax,
                           quantity->hardMin,
                           quantity->hardMax,
                           quantity->softMin,
                           quantity->softMax);
        first = false;
    } else if (const auto* tile = std::get_if<ms::ParameterTileSpec>(&node.payload)) {
        out = "mdux::medui::ParameterTileSpec{";
        appendName(out, first, "requirement", tile->requirement);
        appendName(out, first, "labelKey", tile->labelKey);
        appendName(out, first, "templateId", tile->templateId);
        appendName(out, first, "source", tile->source);
        appendName(out, first, "limitsSource", tile->limitsSource);
        appendName(out, first, "colorToken", tile->colorToken);
        if (tile->fontIndex != 0) {
            out += std::format("{}.fontIndex = {}", first ? "" : ", ", unsigned{tile->fontIndex});
            first = false;
        }
        appendName(out, first, "unit", tile->unit);
        appendName(out, first, "pattern", tile->pattern);
    } else if (const auto* numeric = std::get_if<ms::NumericDisplaySpec>(&node.payload)) {
        out = "mdux::medui::NumericDisplaySpec{";
        appendName(out, first, "requirement", numeric->requirement);
        appendName(out, first, "templateId", numeric->templateId);
        appendName(out, first, "source", numeric->source);
        appendName(out, first, "colorToken", numeric->colorToken);
        appendFontIndex(out, first, numeric->fontIndex);
        if (!numeric->unit.empty()) {
            appendName(out, first, "unit", numeric->unit);
        }
        appendName(out, first, "pattern", numeric->pattern);
    } else if (const auto* status = std::get_if<ms::StatusIndicatorSpec>(&node.payload)) {
        out = "mdux::medui::StatusIndicatorSpec{";
        appendName(out, first, "requirement", status->requirement);
        appendName(out, first, "source", status->source);
        appendSpan(out, first, "stateKeys", arrayName("stateKeys", index));
        if (!status->colorTokens.empty()) {
            appendSpan(out, first, "colorTokens", arrayName("colorTokens", index));
        }
    } else if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&node.payload)) {
        out = "mdux::medui::DeviceStatusSpec{";
        appendName(out, first, "requirement", device->requirement);
        appendName(out, first, "source", device->source);
        appendMember(out, first, "kind", "DeviceStatusKind", device->kind);
        appendSpan(out, first, "stateKeys", arrayName("stateKeys", index));
        appendSpan(out, first, "symbols", arrayName("statusSymbols", index));
        if (!device->colorTokens.empty()) {
            appendSpan(out, first, "colorTokens", arrayName("colorTokens", index));
        }
    } else if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&node.payload)) {
        out = "mdux::medui::PatientBannerSpec{";
        appendName(out, first, "requirement", banner->requirement);
        appendName(out, first, "source", banner->source);
        appendSpan(out, first, "columns", arrayName("patientColumns", index));
        out += std::format(", .statusX = {}, .statusWidth = {}", banner->statusX, banner->statusWidth);
    } else if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&node.payload)) {
        out = "mdux::medui::RegionSelectorSpec{";
        appendName(out, first, "image", selector->image);
        appendName(out, first, "source", selector->source);
        appendName(out, first, "requirement", selector->requirement);
        appendSpan(out, first, "regions", arrayName("regions", index));
    } else if (const auto* input = std::get_if<ms::TextInputSpec>(&node.payload)) {
        out = "mdux::medui::TextInputSpec{";
        appendName(out, first, "source", input->source);
        appendName(out, first, "colorToken", input->colorToken);
        out  += std::format("{}.maxLength = {}", first ? "" : ", ", input->maxLength);
        first = false;
        appendName(out, first, "charset", input->charset);
        appendName(out, first, "requirement", input->requirement);
        if (!input->charsetRanges.empty()) {
            appendSpan(out, first, "charsetRanges", arrayName("charsetRanges", index));
        }
        // Designated in the declaration order of the schema.
        if (input->lines > 0) {
            out  += std::format("{}.lines = {}", first ? "" : ", ", input->lines);
            first = false;
        }
        if (input->masked) {
            out  += std::format("{}.masked = true", first ? "" : ", ");
            first = false;
        }
    } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node.payload)) {
        out = "mdux::medui::DateTimeSpec{";
        appendMember(out, first, "kind", "DateTimeKind", date->kind);
        appendName(out, first, "requirement", date->requirement);
        appendName(out, first, "source", date->source);
        appendName(out, first, "colorToken", date->colorToken);
        appendMember(out, first, "format", "ClockFormat", date->format);
        for (const auto& [member, value] : {std::pair{"minDate", date->minDate}, std::pair{"maxDate", date->maxDate}}) {
            out  += std::format("{}.{} = {{.year = {}, .month = {}, .day = {}}}",
                               first ? "" : ", ",
                               member,
                               value.year,
                               static_cast<unsigned>(value.month),
                               static_cast<unsigned>(value.day));
            first = false;
        }
        appendNumber(out, first, "stepMinutes", static_cast<unsigned>(date->stepMinutes));
        appendSpan(out, first, "locales", arrayName("dateLocales", index));
    } else if (const auto* keyboard = std::get_if<ms::KeyboardSpec>(&node.payload)) {
        out = "mdux::medui::KeyboardSpec{";
        appendName(out, first, "target", keyboard->target);
        appendName(out, first, "layout", keyboard->layout);
        appendMember(out, first, "kind", "KeypadKeys", keyboard->kind);
        appendSpan(out, first, "locales", arrayName("keyboardLocales", index));
    } else if (const auto* paragraph = std::get_if<ms::ParagraphSpec>(&node.payload)) {
        out = "mdux::medui::ParagraphSpec{";
        appendName(out, first, "textKey", paragraph->textKey);
        appendName(out, first, "colorToken", paragraph->colorToken);
        out  += std::format("{}.maxLines = {}", first ? "" : ", ", paragraph->maxLines);
        first = false;
        appendMember(out, first, "overflow", "TextOverflow", paragraph->overflow);
        appendName(out, first, "requirement", paragraph->requirement);
    } else if (const auto* divider = std::get_if<ms::DividerSpec>(&node.payload)) {
        out = "mdux::medui::DividerSpec{";
        appendName(out, first, "colorToken", divider->colorToken);
        appendMember(out, first, "orientation", "Orientation", divider->orientation);
        appendName(out, first, "requirement", divider->requirement);
    } else if (const auto* mark = std::get_if<ms::MarkSpec>(&node.payload)) {
        out = "mdux::medui::MarkSpec{";
        appendMember(out, first, "kind", "MarkKind", mark->kind);
        if (mark->correction != ms::QrCorrection::Unspecified) {
            appendMember(out, first, "correction", "QrCorrection", mark->correction);
        }
        if (mark->symbology != ms::Symbology::Unspecified) {
            appendMember(out, first, "symbology", "Symbology", mark->symbology);
        }
        appendName(out, first, "payload", mark->payload);
        out += std::format(", .columns = {}, .rows = {}, .modulePixels = {}", mark->columns, mark->rows, mark->modulePixels);
        appendSpan(out, first, "modules", arrayName("markModules", index));
        appendName(out, first, "requirement", mark->requirement);
    } else if (const auto* icon = std::get_if<ms::IconSpec>(&node.payload)) {
        out = "mdux::medui::IconSpec{";
        appendName(out, first, "iconId", icon->iconId);
        appendName(out, first, "colorToken", icon->colorToken);
        out  += std::format("{}.directional = {}", first ? "" : ", ", icon->directional ? "true" : "false");
        first = false;
        appendSpan(out, first, "rects", arrayName("iconRects", index));
        appendName(out, first, "requirement", icon->requirement);
    } else if (const auto* scalar = std::get_if<ms::ScalarSpec>(&node.payload)) {
        out = "mdux::medui::ScalarSpec{";
        appendMember(out, first, "kind", "ScalarKind", scalar->kind);
        appendName(out, first, "requirement", scalar->requirement);
        appendName(out, first, "source", scalar->source);
        appendName(out, first, "colorToken", scalar->colorToken);
        if (scalar->orientation != ms::Orientation::Unspecified) {
            appendMember(out, first, "orientation", "Orientation", scalar->orientation);
        }
        out += std::format(", .minimum = {}, .maximum = {}, .fractionDigits = {}, .startAngle = {}, .sweepAngle = {}",
                           scalar->minimum,
                           scalar->maximum,
                           unsigned{scalar->fractionDigits},
                           scalar->startAngle,
                           scalar->sweepAngle);
        if (!scalar->zones.empty()) {
            appendSpan(out, first, "zones", arrayName("zones", index));
        }
    } else if (const auto* scale = std::get_if<ms::ScaleSpec>(&node.payload)) {
        out = "mdux::medui::ScaleSpec{";
        appendName(out, first, "requirement", scale->requirement);
        appendName(out, first, "colorToken", scale->colorToken);
        appendMember(out, first, "shape", "ScaleShape", scale->shape);
        appendMember(out, first, "labels", "ScaleLabels", scale->labels);
        if (scale->orientation != ms::Orientation::Unspecified) {
            appendMember(out, first, "orientation", "Orientation", scale->orientation);
        }
        out += std::format(", .minimum = {}, .maximum = {}, .majorStep = {}, .minorStep = {}, .fractionDigits = {}, .startAngle = {}, .sweepAngle = {}",
                           scale->minimum,
                           scale->maximum,
                           scale->majorStep,
                           scale->minorStep,
                           unsigned{scale->fractionDigits},
                           scale->startAngle,
                           scale->sweepAngle);
        if (!scale->zones.empty()) {
            appendSpan(out, first, "zones", arrayName("zones", index));
        }
        appendSpan(out, first, "ticks", arrayName("ticks", index));
    } else if (const auto* chart = std::get_if<ms::ChartSpec>(&node.payload)) {
        out = "mdux::medui::ChartSpec{";
        appendMember(out, first, "kind", "ChartKind", chart->kind);
        appendName(out, first, "requirement", chart->requirement);
        appendName(out, first, "source", chart->source);
        appendName(out, first, "axisColorToken", chart->axisColorToken);
        appendMember(out, first, "grid", "ChartGrid", chart->grid);
        out += std::format(", .series = {}, .maxPoints = {}, .xMinimum = {}, .xMaximum = {}, .yMinimum = {}, .yMaximum = {}, .xFractionDigits = {}, .yFractionDigits = {}",
                           unsigned{chart->series},
                           chart->maxPoints,
                           chart->xMinimum,
                           chart->xMaximum,
                           chart->yMinimum,
                           chart->yMaximum,
                           unsigned{chart->xFractionDigits},
                           unsigned{chart->yFractionDigits});
        out += std::format(", .plot = {{.x = {}, .y = {}, .width = {}, .height = {}}}", chart->plot.x, chart->plot.y, chart->plot.width, chart->plot.height);
        appendSpan(out, first, "colorTokens", arrayName("chartColors", index));
        if (!chart->categoryKeys.empty()) {
            appendSpan(out, first, "categoryKeys", arrayName("chartKeys", index));
        }
        if (!chart->xTicks.empty()) {
            appendSpan(out, first, "xTicks", arrayName("chartXTicks", index));
        }
        appendSpan(out, first, "yTicks", arrayName("chartYTicks", index));
        if (chart->kind == ms::ChartKind::TrendChart) {
            if (!chart->markerKeys.empty()) {
                appendSpan(out, first, "markerKeys", arrayName("chartMarkers", index));
            }
            appendMember(out, first, "timeFormat", "ClockFormat", chart->timeFormat);
            appendNumber(out, first, "maxIntervalS", chart->maxIntervalS);
            appendNumber(out, first, "labelWidth", chart->labelWidth);
            appendNumber(out, first, "dateWidth", chart->dateWidth);
        }
    } else if (const auto* table = std::get_if<ms::TableSpec>(&node.payload)) {
        out = "mdux::medui::TableSpec{";
        appendMember(out, first, "kind", "TableKind", table->kind);
        appendName(out, first, "requirement", table->requirement);
        appendName(out, first, "source", table->source);
        appendName(out, first, "colorToken", table->colorToken);
        out += std::format(", .maxRows = {}, .rowsPerPage = {}", unsigned{table->maxRows}, unsigned{table->rowsPerPage});
        if (!table->columnKeys.empty()) {
            appendSpan(out, first, "columnKeys", arrayName("tableColumns", index));
        }
        appendSpan(out, first, "columnKinds", arrayName("tableKinds", index));
        if (!table->textKeys.empty()) {
            appendSpan(out, first, "textKeys", arrayName("tableTexts", index));
        }
        if (!table->stateKeys.empty()) {
            appendSpan(out, first, "stateKeys", arrayName("tableStates", index));
        }
        if (!table->templateIds.empty()) {
            appendSpan(out, first, "templateIds", arrayName("tableTemplates", index));
            appendSpan(out, first, "templatePatterns", arrayName("tablePatterns", index));
        }
        appendTransition(out, first, table->transition, table->animationRequirement);
    } else if (const auto* activity = std::get_if<ms::ActivityIndicatorSpec>(&node.payload)) {
        out = "mdux::medui::ActivityIndicatorSpec{";
        appendName(out, first, "requirement", activity->requirement);
        appendName(out, first, "colorToken", activity->colorToken);
        if (activity->periodMs != 0) {
            appendNumber(out, first, "periodMs", static_cast<unsigned>(activity->periodMs));
        }
        appendName(out, first, "animationRequirement", activity->animationRequirement);
    } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node.payload)) {
        out = "mdux::medui::ChoiceSpec{";
        appendMember(out, first, "kind", "ChoiceKind", choice->kind);
        appendName(out, first, "requirement", choice->requirement);
        appendName(out, first, "source", choice->source);
        appendName(out, first, "colorToken", choice->colorToken);
        if (choice->orientation != ms::Orientation::Unspecified) {
            appendMember(out, first, "orientation", "Orientation", choice->orientation);
        }
        appendSpan(out, first, "keys", arrayName("choiceKeys", index));
    } else if (const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload)) {
        out = "mdux::medui::SelectionSpec{";
        appendMember(out, first, "kind", "SelectionKind", selection->kind);
        appendName(out, first, "requirement", selection->requirement);
        appendName(out, first, "source", selection->source);
        appendName(out, first, "colorToken", selection->colorToken);
        appendMember(out, first, "mode", "SelectionMode", selection->mode);
        out += std::format(", .maxSelected = {}, .visibleRows = {}", unsigned{selection->maxSelected}, unsigned{selection->visibleRows});
        out += std::format(", .popup = {{.x = {}, .y = {}, .width = {}, .height = {}}}",
                           selection->popup.x,
                           selection->popup.y,
                           selection->popup.width,
                           selection->popup.height);
        appendSpan(out, first, "keys", arrayName("selectionKeys", index));
        appendTransition(out, first, selection->transition, selection->animationRequirement);
    } else if (const auto* range = std::get_if<ms::RangeSpec>(&node.payload)) {
        out = "mdux::medui::RangeSpec{";
        appendMember(out, first, "kind", "RangeKind", range->kind);
        appendName(out, first, "requirement", range->requirement);
        appendName(out, first, "source", range->source);
        appendName(out, first, "highSource", range->highSource);
        appendName(out, first, "colorToken", range->colorToken);
        if (range->orientation != ms::Orientation::Unspecified) {
            appendMember(out, first, "orientation", "Orientation", range->orientation);
        }
        if (range->wrap != ms::WrapPolicy::Unspecified) {
            appendMember(out, first, "wrap", "WrapPolicy", range->wrap);
        }
        appendNumber(out, first, "minimum", range->minimum);
        appendNumber(out, first, "maximum", range->maximum);
        appendNumber(out, first, "step", range->step);
        appendNumber(out, first, "fractionDigits", range->fractionDigits);
        appendName(out, first, "unitId", range->unitId);
        appendName(out, first, "pattern", range->pattern);
        appendRepeat(out, first, range->repeat);
    } else {
        // Unreachable for a package that validated, which is the only kind that reaches here.
        throw std::logic_error("a node carries a payload this emitter does not know");
    }
    out += "}";
    return out;
}

/// The screen value, its compile-time check and its accessor: everything after the node table, which
/// the empty and non-empty branches of `renderBody()` share.
[[nodiscard]] std::string renderTail(const ms::ScreenPackage& package, std::string_view identifier) {
    std::string out;

    out += "/// The screen itself, in read-only memory. A device holds this and parses nothing.\n";
    out += "inline constexpr mdux::medui::ScreenPackage screen{\n";
    out += "    .id = id,\n";
    out += std::format("    .schemaVersion = {},\n", package.schemaVersion);
    out += std::format("    .surfaceWidth = {},\n", package.surfaceWidth);
    out += std::format("    .surfaceHeight = {},\n", package.surfaceHeight);
    out += "    .approvedTextPackages = approvedTextPackages,\n";
    out += "    .approvedImagePackages = approvedImagePackages,\n";
    out += "    .nodes = nodes,\n";
    out += std::format("    .budget = {{.maxVertices = {}, .maxIndices = {}, .maxCommands = {}}},\n",
                       package.budget.maxVertices,
                       package.budget.maxIndices,
                       package.budget.maxCommands);
    out += "    .approvedThemes = approvedThemes,\n";
    out += "    .approvedIconPackages = approvedIconPackages,\n";
    if (!package.fontSheet.fonts.empty()) {
        out += std::format("    .fontSheet = {{.pageWidth = {}, .pageHeight = {}, .fonts = sheetFonts}},\n",
                           package.fontSheet.pageWidth,
                           package.fontSheet.pageHeight);
    }
    if (!package.mirroredNodes.empty()) {
        out += "    .mirroredNodes = mirroredNodes,\n";
    }
    if (!package.focusOrder.empty()) {
        out += "    .focusOrder = focusOrder,\n";
    }
    if (!package.initialFocus.empty()) {
        out += std::format("    .initialFocus = {},\n", quoted(package.initialFocus));
    }
    if (!package.neighbours.empty()) {
        out += "    .neighbours = neighbours,\n";
    }
    if (!package.mirroredNeighbours.empty()) {
        out += "    .mirroredNeighbours = mirroredNeighbours,\n";
    }
    if (package.requiresStatedQuality) {
        out += "    .requiresStatedQuality = true,\n";
    }
    if (package.showsPatientData) {
        out += "    .showsPatientData = true,\n";
    }
    if (!package.roles.empty()) {
        out += "    .roles = roles,\n";
        out += std::format("    .role = {},\n", quoted(package.role));
    }
    if (!package.requiredSlots.empty()) {
        out += "    .requiredSlots = requiredSlots,\n";
    }
    out += "};\n\n";

    out += "// The screen is checked where it is defined, so a malformed one is a build failure in\n";
    out += "// whatever links it rather than a startup failure on a device.\n";
    out += "static_assert(screen.validate().has_value(), \"this compiled screen does not satisfy mdux.medui.schema\");\n\n";
    out += "// The draw budget holds every value, page and state at its fullest (ADR-068), asked of the same function the\n";
    out += "// compiler refused a smaller budget with.\n";
    out += "static_assert(mdux::medui::budgetHolds(screen), \"this compiled screen's draw budget cannot hold its worst case\");\n\n";

    out += "/// The screen, as one value a runtime can take by copy.\n";
    out += "[[nodiscard]] constexpr mdux::medui::ScreenPackage package() noexcept {\n";
    out += "    return screen;\n";
    out += "}\n\n";

    out += std::format("}}  // namespace mdux::medui::generated::{}\n", identifier);
    return out;
}

/// Everything between the module or header preamble and its closing brace. One function, so the two
/// outputs cannot describe different screens or a different contract.
/// The focus order and the directional tables (ADR-060), only for a screen that declares them.
[[nodiscard]] std::string renderFocus(const ms::ScreenPackage& package) {
    std::string out;
    if (!package.focusOrder.empty()) {
        out += "inline constexpr mdux::medui::FocusStop focusOrder[] = {\n";
        for (const ms::FocusStop& stop : package.focusOrder) {
            out += std::format("    {{.nodeId = {}, .group = {}}},\n", quoted(stop.nodeId), unsigned{stop.group});
        }
        out += "};\n\n";
    }
    const auto table = [&out](std::string_view name, std::span<const ms::FocusNeighbours> stops) {
        if (stops.empty()) {
            return;
        }
        out += std::format("inline constexpr mdux::medui::FocusNeighbours {}[] = {{\n", name);
        for (const ms::FocusNeighbours& stop : stops) {
            const std::string view = stop.view == 0 ? std::string{} : std::format(", .view = {}", unsigned{stop.view});
            out += std::format("    {{.nodeId = {}, .part = {}, .towards = {{{}, {}, {}, {}}}{}}},\n",
                               quoted(stop.nodeId),
                               unsigned{stop.part},
                               stop.towards[0],
                               stop.towards[1],
                               stop.towards[2],
                               stop.towards[3],
                               view);
        }
        out += "};\n\n";
    };
    table("neighbours", package.neighbours);
    table("mirroredNeighbours", package.mirroredNeighbours);
    return out;
}

/// The values a host must bind for every frame (#437, ADR-094); empty text for a screen that requires none.
[[nodiscard]] std::string renderRequiredSlots(const ms::ScreenPackage& package) {
    if (package.requiredSlots.empty()) {
        return {};
    }
    std::string out = "/// The values a host binds for every frame of this screen, in node order (ADR-094).\n"
                      "inline constexpr mdux::medui::RequiredSlot requiredSlots[] = {\n";
    for (const ms::RequiredSlot& slot : package.requiredSlots) {
        out += std::format("    {{.nodeId = {}, .kind = mdux::medui::SlotKind::{}}},\n", quoted(slot.nodeId), ms::toWire(slot.kind));
    }
    out += "};\n\n";
    return out;
}

/// A role variant's closed set (#550); empty text for a screen no role gates, so its emission is what it always was.
[[nodiscard]] std::string renderRoles(const ms::ScreenPackage& package) {
    if (package.roles.empty()) {
        return {};
    }
    std::string out = "/// The closed role set of this screen's product, in the order the nodes' gates number them.\n"
                      "inline constexpr std::string_view roles[] = {";
    for (std::size_t index = 0; index < package.roles.size(); ++index) {
        out += std::format("{}{}", index == 0 ? "" : ", ", quoted(package.roles[index]));
    }
    return out + "};\n\n";
}

/// The roles that may use a gated node (#550); every other node says nothing.
[[nodiscard]] std::string gateMember(const ms::CompiledNode& node) {
    return node.gate == 0 ? std::string{} : std::format(",\n     .gate = {}", unsigned{node.gate});
}

/// A node of a tab or page names its holder (#532); every other node says nothing.
[[nodiscard]] std::string pageMember(const ms::CompiledNode& node) {
    return node.page.owner == 0 ? std::string{}
                                : std::format(",\n     .page = {{.owner = {}, .child = {}}}", unsigned{node.page.owner}, unsigned{node.page.child});
}

/// The right-to-left arrangement (ADR-056): the same nodes with their reflected slots. Only a chart's
/// and a scale's measured ticks need arrays of their own, because those hold absolute positions.
[[nodiscard]] std::string renderMirrored(const ms::ScreenPackage& package) {
    if (package.mirroredNodes.empty()) {
        return {};
    }
    std::string out;
    std::string nodes = "/// The same nodes arranged right to left; `screen.variant()` selects between the two.\n"
                        "inline constexpr mdux::medui::CompiledNode mirroredNodes[] = {\n";
    for (std::size_t index = 0; index < package.mirroredNodes.size(); ++index) {
        const ms::CompiledNode& node    = package.mirroredNodes[index];
        std::string             payload = renderPayload(node, index);
        const auto              rename  = [&](std::string_view from, std::string_view to) {
            const std::string name = arrayName(from, index);
            // The whole name only: `ticks_1` must not match inside `ticks_10`.
            for (std::size_t at = payload.find(name); at != std::string::npos; at = payload.find(name, at + 1)) {
                const std::size_t end = at + name.size();
                if (end == payload.size() || (std::isalnum(static_cast<unsigned char>(payload[end])) == 0 && payload[end] != '_')) {
                    payload.replace(at, name.size(), arrayName(to, index));
                }
            }
        };
        if (const auto* scale = std::get_if<ms::ScaleSpec>(&node.payload); scale != nullptr) {
            out += renderScaleTicks(*scale, arrayName("mirroredTicks", index), node.id);
            rename("ticks", "mirroredTicks");
        }
        if (const auto* chart = std::get_if<ms::ChartSpec>(&node.payload); chart != nullptr) {
            out += renderChartTicks(chart->xTicks, arrayName("mirroredChartXTicks", index), node.id);
            out += renderChartTicks(chart->yTicks, arrayName("mirroredChartYTicks", index), node.id);
            rename("chartXTicks", "mirroredChartXTicks");
            rename("chartYTicks", "mirroredChartYTicks");
        }
        nodes += std::format("    {{.id = {},\n", quoted(node.id));
        nodes += std::format("     .bounds = {{.x = {}, .y = {}, .width = {}, .height = {}}},\n",
                             node.bounds.x,
                             node.bounds.y,
                             node.bounds.width,
                             node.bounds.height);
        const std::string glyphs = node.glyphBound == 0 ? std::string{} : std::format(",\n     .glyphBound = {}", node.glyphBound);
        const std::string page   = pageMember(node) + gateMember(node);
        nodes += std::format("     .payload = {},\n     .mirrored = {}{}}},\n", payload, node.mirrored ? "true" : "false", glyphs + page);
    }
    return out + nodes + "};\n\n";
}

[[nodiscard]] std::string renderBody(const ms::ScreenPackage& package, std::string_view identifier) {
    std::string out;

    out += std::format("namespace mdux::medui::generated::{} {{\n\n", identifier);

    out += "/// The package id this screen was generated from.\n";
    out += std::format("inline constexpr std::string_view id = {};\n\n", quoted(package.id));

    out += renderApprovals(package);
    out += renderImageApprovals(package);
    out += renderThemeApprovals(package);
    out += renderIconApprovals(package);
    out += renderFontSheet(package);
    out += renderRoles(package);
    out += renderRequiredSlots(package);
    out += renderStateArrays(package);

    // A screen with nothing to draw is valid - `ScreenPackage::validate()` permits it, with an empty
    // budget, and `medui-schema-budget` pins that. An empty C array is not valid C++, so the empty
    // case is spelled as an empty span, exactly as the shader emitter spells an empty descriptor
    // set. Both branches leave `nodes` convertible to the span `ScreenPackage` holds.
    if (package.nodes.empty()) {
        out += "/// This screen resolves to no nodes.\n";
        out += "inline constexpr std::span<const mdux::medui::CompiledNode> nodes{};\n\n";
        return out + renderTail(package, identifier);
    }

    out += "/// Every node the compiler resolved, in the order the package lists them.\n";
    out += "inline constexpr mdux::medui::CompiledNode nodes[] = {\n";
    for (std::size_t index = 0; index < package.nodes.size(); ++index) {
        const ms::CompiledNode& node = package.nodes[index];
        out                         += std::format("    {{.id = {},\n", quoted(node.id));
        out                         += std::format("     .bounds = {{.x = {}, .y = {}, .width = {}, .height = {}}},\n",
                           node.bounds.x,
                           node.bounds.y,
                           node.bounds.width,
                           node.bounds.height);
        const std::string glyphs     = node.glyphBound == 0 ? std::string{} : std::format(",\n     .glyphBound = {}", node.glyphBound);
        const std::string page       = pageMember(node) + gateMember(node);
        out                         += std::format("     .payload = {}{}}},\n", renderPayload(node, index), glyphs + page);
    }
    out += "};\n\n";

    out += renderMirrored(package);
    out += renderFocus(package);

    return out + renderTail(package, identifier);
}

/**
 * @brief The provenance comment both outputs open with.
 *
 * The id and the path go through the same escaper the string literals use, which is not
 * belt-and-braces: a `//` comment ends at a newline, and a package id is a non-empty string the
 * schema does not otherwise restrict, so an id carrying a control character would end the comment
 * and leave what followed it as generated C++ source. A trailing backslash would do the opposite -
 * splice the *next* line into the comment - and the same escaper removes that too. Escaping a
 * comment is unusual enough to say why here: this is a code generator, so every value it writes out
 * has to be unable to change the structure of what it writes.
 */
[[nodiscard]] std::string preamble(std::string_view packageId, std::string_view packagePath) {
    std::string out;
    out += std::format("// Generated by {} from {}.\n", emitToolName, escape(packagePath));
    out += "//\n";
    out += "// Do not edit, and do not commit: this file is a mechanical rendering of a committed\n";
    out += "// artifact, regenerated on every build. The reviewed source of truth is the JSON beside\n";
    out += "// the digests, not these initialisers. See tools/medui/Emit.cppm.\n";
    out += "//\n";
    out += std::format("// Screen: {}\n", escape(packageId));
    return out;
}

}  // namespace

std::string identifierForScreen(std::string_view packageId) {
    // Unconditionally prefixed, which is what makes the result an identifier rather than merely
    // identifier-shaped. A package id is a slug, and `class`, `namespace`, `module` and `import` are
    // all legal slugs; mapping them to themselves produced a namespace and a module name no compiler
    // accepts, while both implementations of the rule agreed on that invalid answer, so the parity
    // test could not see it. The prefix also removes the leading-digit case an earlier revision
    // handled with a second rule.
    std::string out{"screen_"};
    out.reserve(out.size() + packageId.size());
    for (const char character : packageId) {
        const bool alnum = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9');
        out.push_back(alnum ? character : '_');
    }
    return out;
}

/// A product (#529): its closed screen set and edges as `constexpr` data, `product_<id>`.
[[nodiscard]] std::optional<EmitOutputs>
renderProduct(std::string_view bytes, const std::string& packageDisplay, std::vector<cli::Diagnostic>& diagnostics) {
    const auto product = readProduct(bytes, packageDisplay, diagnostics);
    if (!product.has_value()) {
        return std::nullopt;
    }
    const ms::ProductPackage package = product->package();

    EmitOutputs outputs;
    std::string name{package.id};
    std::ranges::replace_if(name, [](char c) { return !std::isalnum(static_cast<unsigned char>(c)); }, '_');
    outputs.stem       = "product_" + name;
    outputs.moduleName = "mdux.medui.generated." + outputs.stem;

    std::string body = std::format("namespace mdux::medui::generated::{} {{\n\n", outputs.stem);
    body += std::format("// Built-in arrays: GCC cannot load std::array here from an importing module.\ninline constexpr std::string_view screens[{}]{{", package.screens.size());
    for (const std::string_view screen : package.screens) {
        body += std::format("{}, ", quoted(screen));
    }
    body += "};\n\n";
    body += package.edges.empty() ? std::string{"inline constexpr std::span<const mdux::medui::NavigationEdge> edges{};\n\n"}
                                  : std::format("inline constexpr mdux::medui::NavigationEdge edges[{}]{{\n", package.edges.size());
    for (const ms::NavigationEdge& edge : package.edges) {
        body += std::format("    {{.from = {}, .nodeId = {}, .action = mdux::medui::NavigationAction::{}, .target = {}, .requirement = {}",
                            quoted(edge.from),
                            quoted(edge.nodeId),
                            ms::toWire(edge.action),
                            quoted(edge.target),
                            quoted(edge.requirement));
        if (edge.transition.declared()) {
            body += std::format(", .transition = {{.kind = mdux::medui::TransitionKind::{}, .durationMs = {}, .easing = mdux::medui::Easing::{}}}",
                                ms::toWire(edge.transition.kind),
                                unsigned{edge.transition.durationMs},
                                ms::toWire(edge.transition.easing));
        }
        if (edge.traceOptional) {
            body += ", .traceOptional = true";
        }
        body += "},\n";
    }
    if (!package.edges.empty()) {
        body += "};\n\n";
    }
    const auto rect = [](const ms::NodeRect& box) {
        return std::format("{{.x = {}, .y = {}, .width = {}, .height = {}}}", box.x, box.y, box.width, box.height);
    };
    body += package.layers.empty() ? std::string{"inline constexpr std::span<const mdux::medui::ModalLayer> layers{};\n\n"}
                                   : std::format("inline constexpr mdux::medui::ModalLayer layers[{}]{{\n", package.layers.size());
    for (const ms::ModalLayer& modal : package.layers) {
        body += std::format("    {{.screen = {}, .extent = {}, .mirroredExtent = {}}},\n", quoted(modal.screen), rect(modal.extent), rect(modal.mirroredExtent));
    }
    if (!package.layers.empty()) {
        body += "};\n\n";
    }
    for (std::size_t index = 0; index < package.pagers.size(); ++index) {
        body += std::format("inline constexpr std::string_view pages_{}[{}]{{", index, package.pagers[index].pages.size());
        for (const std::string_view page : package.pagers[index].pages) {
            body += std::format("{}, ", quoted(page));
        }
        body += "};\n";
    }
    body += package.pagers.empty() ? std::string{"inline constexpr std::span<const mdux::medui::Pager> pagers{};\n\n"}
                                   : std::format("inline constexpr mdux::medui::Pager pagers[{}]{{\n", package.pagers.size());
    for (std::size_t index = 0; index < package.pagers.size(); ++index) {
        const ms::Pager& pager = package.pagers[index];
        body += std::format("    {{.id = {}, .pages = pages_{}", quoted(pager.id), index);
        if (pager.transition.declared()) {
            body += std::format(", .transition = {{.kind = mdux::medui::TransitionKind::{}, .durationMs = {}, .easing = mdux::medui::Easing::{}}}",
                                ms::toWire(pager.transition.kind),
                                unsigned{pager.transition.durationMs},
                                ms::toWire(pager.transition.easing));
        }
        body += "},\n";
    }
    if (!package.pagers.empty()) {
        body += "};\n\n";
    }
    body += std::format("[[nodiscard]] constexpr mdux::medui::ProductPackage package() noexcept {{\n"
                        "    return {{.id = {}, .start = {}, .frame = {}, .screens = screens, .edges = edges, .layers = layers, .pagers = pagers, .role = {}}};\n}}\n\n",
                        quoted(package.id),
                        quoted(package.start),
                        quoted(package.frame),
                        quoted(package.role));
    body += "static_assert(package().consistent());\n\n";
    body += std::format("}}  // namespace mdux::medui::generated::{}\n", outputs.stem);

    const std::string head = preamble(package.id, packageDisplay);
    outputs.moduleSource   = head + "\nmodule;\n\nexport module " + outputs.moduleName
                           + ";\n\nimport std;\nimport mdux.medui.navigation;\nimport mdux.medui.schema;\n\nexport " + body;
    outputs.headerSource = head + "\n#pragma once\n\n" + body;
    return outputs;
}

std::optional<EmitOutputs> renderScreen(const std::filesystem::path& packagePath, std::vector<cli::Diagnostic>& diagnostics) {
    const std::string packageDisplay = packagePath.generic_string();

    const std::optional<std::string> bytes = readFile(packagePath);
    if (!bytes.has_value()) {
        report(diagnostics,
               packageDisplay,
               packageUnreadable,
               "cannot read package.json",
               "Compile the screen first; a screen's artifacts are produced by mdux-meduic.");
        return std::nullopt;
    }

    // The reader validates what it read, so everything below this point works on a screen that has
    // already satisfied the schema once. The static_assert the rendering carries is the second gate,
    // over the emitted form rather than the parsed one.
    if (bytes->contains("\"kind\": \"product\"") || bytes->contains("\"kind\":\"product\"")) {
        return renderProduct(*bytes, packageDisplay, diagnostics);
    }

    PackageReadResult read = readPackage(*bytes, packageDisplay);
    if (!read.ok()) {
        diagnostics.insert(diagnostics.end(), read.diagnostics.begin(), read.diagnostics.end());
        return std::nullopt;
    }

    const ms::ScreenPackage package = read.document.package();

    EmitOutputs outputs;
    outputs.stem = identifierForScreen(package.id);

    // Two adjacent separators in an id map to `__`, which is reserved to the implementation
    // everywhere in a program. One `_` per separator keeps the mapping injective - collapsing a run
    // would let two screens claim one filename - so the reserved case is refused rather than
    // rewritten, and `mdux_emit_screen_package()` refuses it at configure time for the same reason.
    if (outputs.stem.contains("__")) {
        report(diagnostics,
               packageDisplay,
               identifierReserved,
               std::format("the id '{}' maps to '{}', which is a reserved identifier", package.id, outputs.stem),
               "avoid two adjacent separators in a screen id");
        return std::nullopt;
    }

    outputs.moduleName = "mdux.medui.generated." + outputs.stem;

    const std::string body = renderBody(package, outputs.stem);
    const std::string head = preamble(package.id, packageDisplay);

    outputs.moduleSource = head + "\nmodule;\n\nexport module " + outputs.moduleName + ";\n\nimport std;\nimport mdux.medui.cost;\nimport mdux.medui.schema;\n\nexport " + body;

    outputs.headerSource = head
                           + "\n#pragma once\n\n"
                             "// The header form assumes <span>, <string_view>, mdux.medui.schema and mdux.medui.cost\n"
                             "// are already available to the including translation unit, exactly as the shader emitter's header\n"
                             "// does. A header cannot import a named module, and including <span> here would\n"
                             "// reintroduce the include-before-import ordering this repository keeps avoiding.\n\n"
                           + body;

    return outputs;
}

bool writeScreen(const EmitOutputs& outputs, const std::filesystem::path& outputDir, std::vector<cli::Diagnostic>& diagnostics) {
    std::error_code code;
    std::filesystem::create_directories(outputDir, code);
    if (code) {
        report(diagnostics, outputDir.generic_string(), outputUnwritable, "cannot create output directory: " + code.message());
        return false;
    }

    const auto writeIfChanged = [&](const std::filesystem::path& path, const std::string& content) {
        // Rewriting an unchanged file would restamp it and force every consumer to recompile on
        // every build, which for a module interface is not free.
        if (const std::optional<std::string> existing = readFile(path); existing.has_value() && *existing == content) {
            return true;
        }
        std::ofstream file{path, std::ios::binary | std::ios::trunc};
        if (!file) {
            report(diagnostics, path.generic_string(), outputUnwritable, "cannot open for writing");
            return false;
        }
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!file) {
            report(diagnostics, path.generic_string(), outputUnwritable, "write failed");
            return false;
        }
        return true;
    };

    bool ok = writeIfChanged(outputDir / (outputs.stem + ".cppm"), outputs.moduleSource);
    ok      = writeIfChanged(outputDir / (outputs.stem + ".hpp"), outputs.headerSource) && ok;
    return ok;
}

}  // namespace mdux::tools::medui
