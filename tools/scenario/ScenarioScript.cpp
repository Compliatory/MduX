// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-09
//
// MduX — mdux.tools.scenario.script
// Role: Implementation of the `.scenario` line parser and its validation.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// LLM: Read ScenarioScript.cppm and tests/scenario/ScenarioScriptTests.cpp first. The directive set is closed and must
//      match TrustSC's scenario shape; accepting an unknown directive silently changes what a scenario asserts.

module;

module mdux.tools.scenario.script;

import std;
import mdux.core.units;
import mdux.medui.scenario;
import mdux.medui.input;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;

namespace mdux::tools::scenario {

namespace ms = mdux::medui;

namespace {

/// Whether a screen package's node `kind` carries an interaction state, or, with `interaction`
/// false, a data quality (ADR-031 decision 1). Comparisons rather than a table: GCC 16 fails to load
/// a namespace-scope `std::array` in this translation unit ("recursive lazy load").
[[nodiscard]] bool carries(std::string_view kind, bool interaction) {
    if (interaction) {
        return kind == "Button" || kind == "CriticalButton" || kind == "ConfirmAction" || kind == "QuantityInput" || kind == "TextInput" || kind == "TextArea" || kind == "Keyboard"
               || kind == "NumericKeypad";
    }
    return kind == "NumericDisplay" || kind == "Clock" || kind == "StatusIndicator" || kind == "DeviceStatus" || kind == "SignalTrace" || kind == "SweepWaveform" || kind == "VulkanViewport" || kind == "ParameterTile"
           || kind == "QuantityInput";
}

// Stable diagnostic codes. See docs/governance/schemas/diagnostic.schema.json.
constexpr std::string_view unknownToken       = "SCN001";
constexpr std::string_view headerFault        = "SCN002";
constexpr std::string_view boundExceeded      = "SCN003";
constexpr std::string_view unsupportedVersion = "SCN004";
constexpr std::string_view unknownTarget      = "SCN005";
constexpr std::string_view malformedValue     = "SCN006";
constexpr std::string_view badArity           = "SCN007";
constexpr std::string_view danglingBatch      = "SCN008";

void report(std::vector<cli::Diagnostic>& diagnostics, std::string_view path, std::size_t line,
            std::string_view code, std::string message, std::string fixHint = {}) {
    diagnostics.push_back(cli::Diagnostic{.file     = std::string{path},
                                          .line     = line,
                                          .code     = std::string{code},
                                          .severity = cli::Severity::Error,
                                          .message  = std::move(message),
                                          .fixHint  = std::move(fixHint)});
}

/// Splits `line` into whitespace-separated fields, honouring one level of `"…"` quoting for the
/// last operand only (`text "AB C"`, `expect field "AB C"`). A `#` outside quotes ends the line.
[[nodiscard]] std::vector<std::string> tokenize(std::string_view line) {
    std::vector<std::string> fields;
    std::size_t              i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i >= line.size() || line[i] == '#') {
            break;
        }
        if (line[i] == '"') {
            ++i;
            std::string quoted;
            while (i < line.size() && line[i] != '"') {
                quoted.push_back(line[i]);
                ++i;
            }
            if (i < line.size()) {
                ++i;  // closing quote
            }
            fields.push_back("\"" + quoted + "\"");  // keep the marker so the caller knows it was quoted
            continue;
        }
        std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '#') {
            ++i;
        }
        fields.emplace_back(line.substr(start, i - start));
    }
    return fields;
}

[[nodiscard]] bool isQuoted(std::string_view field) {
    return field.size() >= 2 && field.front() == '"' && field.back() == '"';
}
[[nodiscard]] std::string_view unquote(std::string_view field) {
    return isQuoted(field) ? field.substr(1, field.size() - 2) : field;
}

/// Parses a non-negative decimal integer that fits `std::uint32_t`.
[[nodiscard]] std::optional<std::uint32_t> parseU32(std::string_view text) {
    std::uint32_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// Parses a decimal integer (possibly negative) that fits `std::int64_t`.
[[nodiscard]] std::optional<std::int64_t> parseI64(std::string_view text) {
    std::int64_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// `YYYY-MM-DD` into the three fields, or nullopt.
[[nodiscard]] std::optional<std::array<std::uint32_t, 3>> parseDate(std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return std::nullopt;
    }
    const auto y = parseU32(text.substr(0, 4));
    const auto m = parseU32(text.substr(5, 2));
    const auto d = parseU32(text.substr(8, 2));
    if (!y || !m || !d) {
        return std::nullopt;
    }
    return std::array{*y, *m, *d};
}

/// `HH:MM:SS` into the three fields, or nullopt.
[[nodiscard]] std::optional<std::array<std::uint32_t, 3>> parseTime(std::string_view text) {
    if (text.size() != 8 || text[2] != ':' || text[5] != ':') {
        return std::nullopt;
    }
    const auto h = parseU32(text.substr(0, 2));
    const auto mi = parseU32(text.substr(3, 2));
    const auto s = parseU32(text.substr(6, 2));
    if (!h || !mi || !s) {
        return std::nullopt;
    }
    return std::array{*h, *mi, *s};
}

/// A REQ-ID: `[A-Z0-9-]+` starting with a letter, so a typo like a lowercase id or a bare number
/// is caught rather than committed.
[[nodiscard]] bool isRequirementId(std::string_view text) {
    if (text.empty() || !(text.front() >= 'A' && text.front() <= 'Z')) {
        return false;
    }
    for (const char ch : text) {
        const bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// A scenario id: a lowercase slug `[a-z0-9]([a-z0-9-]*[a-z0-9])?`. The emitter maps every
/// non-alphanumeric character to `_` when it forms a C++ identifier, so if `.`, `_` or a
/// trailing/leading `-` were allowed here two distinct ids could render the same module name.
/// Restricting the source id the way a screen or recipe id is already restricted removes that
/// collision at the door.
[[nodiscard]] bool isScenarioId(std::string_view text) {
    if (text.empty() || text.front() == '-' || text.back() == '-') {
        return false;
    }
    for (const char ch : text) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// Decodes a UTF-8 string to a `std::u32string`, or nullopt on malformed input. `\u{0302}` names a
/// scalar by number, so a script says which of two equal-looking forms it types (#497).
[[nodiscard]] std::optional<std::u32string> decodeUtf8(std::string_view text) {
    std::u32string out;
    std::size_t    i = 0;
    while (i < text.size()) {
        if (text.substr(i).starts_with("\\u{")) {
            const std::size_t close = text.find('}', i + 3);
            std::uint32_t     value = 0;
            if (close == std::string_view::npos) {
                return std::nullopt;
            }
            const char* const first   = text.data() + i + 3;
            const char* const last    = text.data() + close;
            const auto [end, error]   = std::from_chars(first, last, value, 16);
            if (error != std::errc{} || end != last || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
                return std::nullopt;
            }
            out.push_back(static_cast<char32_t>(value));
            i = close + 1;
            continue;
        }
        const auto b0 = static_cast<unsigned char>(text[i]);
        char32_t   cp = 0;
        std::size_t extra = 0;
        if (b0 < 0x80u) {
            cp = b0;
        } else if ((b0 & 0xE0u) == 0xC0u) {
            cp = b0 & 0x1Fu;
            extra = 1;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            cp = b0 & 0x0Fu;
            extra = 2;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            cp = b0 & 0x07u;
            extra = 3;
        } else {
            return std::nullopt;
        }
        if (i + extra >= text.size()) {
            return std::nullopt;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto bx = static_cast<unsigned char>(text[i + k]);
            if ((bx & 0xC0u) != 0x80u) {
                return std::nullopt;
            }
            cp = (cp << 6) | (bx & 0x3Fu);
        }
        out.push_back(cp);
        i += extra + 1;
    }
    return out;
}

[[nodiscard]] const ScreenNode* findNode(std::span<const ScreenNode> nodes, std::string_view id) {
    for (const ScreenNode& node : nodes) {
        if (node.id == id) {
            return &node;
        }
    }
    return nullptr;
}

[[nodiscard]] bool isSelection(std::string_view kind) {
    return kind == "Dropdown" || kind == "WheelPicker" || kind == "OptionList";
}
[[nodiscard]] bool isDialog(std::string_view kind) {
    return kind == "Dialog" || kind == "MessageBox";
}

[[nodiscard]] bool isTable(std::string_view kind) {
    return kind == "Table" || kind == "List";
}
[[nodiscard]] bool isExclusiveChoice(std::string_view kind) {
    return kind == "RadioGroup" || kind == "SegmentedControl";
}
[[nodiscard]] bool isBooleanChoice(std::string_view kind) {
    return kind == "Checkbox" || kind == "Switch" || kind == "ToggleButton";
}

[[nodiscard]] bool isDateControl(std::string_view kind) {
    return ms::dateTimeKindFromWire(kind).has_value();
}

[[nodiscard]] bool isPaged(std::string_view kind) {
    return kind == "Tabs" || kind == "Pager" || kind == "Wizard";
}

/// Whether `part` names a pressable part of `node`.
[[nodiscard]] bool hasPart(const ScreenNode& node, std::string_view part) {
    // A table's rows and cells are not pressed (ADR-047); its pager is, as the two buttons of a `Pager` and a
    // `Wizard` are. A `Checklist`'s items are pressed by index; one value cannot spell them, so none is bound.
    if (isTable(node.kind) || node.kind == "Pager" || node.kind == "Wizard") {
        return part == "back" || part == "forward";
    }
    // A menu's items by their index, and its two paging buttons (#534).
    if (node.kind == "Menu") {
        const auto item = parseU32(part);
        return part == "back" || part == "forward" || (item.has_value() && *item < node.entries);
    }
    // A region by its index (#549); `<index>-off` is the point just past its right edge, and `caption` the band the
    // selected region's name is drawn in, neither of which may be in any region.
    if (node.kind == "RegionSelector") {
        const auto region = parseU32(part.ends_with("-off") ? part.substr(0, part.size() - 4) : part);
        return part == "caption" || (region.has_value() && *region < node.entries);
    }
    // Where an unlock gesture starts, and along a slide's track (#548).
    if (node.kind == "ScreenLock") {
        return part == "handle" || (node.entries != 0 && (part == "middle" || part == "end"));
    }
    // Along a slide's track (#540); no other confirmed action has parts.
    if (node.kind == "ConfirmAction") {
        return node.entries != 0 && (part == "middle" || part == "end");
    }
    // The two answers of a quantity's read-back (#541).
    // A limit editor's tracks (#542), at their middles or ends, and the answers of an edit.
    if (node.kind == "LimitEditor") {
        return part == "low" || part == "high" || part == "low-start" || part == "low-end" || part == "high-start" || part == "high-end"
               || part == "confirm" || part == "cancel";
    }
    if (node.kind == "QuantityInput") {
        return part == "confirm" || part == "cancel";
    }
    // A date control's parts are named by what they do (#489): the locale decides which column a field is in.
    if (node.kind == "DatePicker") {
        return part == "day-up" || part == "day-down" || part == "month-up" || part == "month-down" || part == "year-up" || part == "year-down";
    }
    if (node.kind == "TimePicker") {
        return part == "hour-up" || part == "hour-down" || part == "minute-up" || part == "minute-down";
    }
    if (node.kind == "Calendar") {
        const auto day = part.starts_with('d') ? parseU32(part.substr(1)) : std::nullopt;
        return part == "back" || part == "forward" || (day.has_value() && *day >= 1 && *day <= 31);
    }
    if (node.kind == "Keyboard" || node.kind == "NumericKeypad") {
        if (const auto key = parseU32(part); key.has_value()) {
            return *key < node.entries;
        }
        if (node.kind == "NumericKeypad") {
            return part == "delete" || part == "commit";
        }
        return part == "shift" || part == "delete" || part == "newline" || part == "commit" || part == "space";
    }
    if (const auto index = parseU32(part); index.has_value()) {
        // A wheel's rows are not pressed (ADR-043); its two buttons are.
        return *index < node.entries && node.kind != "WheelPicker";
    }
    if (isSelection(node.kind)) {
        return part == "back" || part == "forward" || (part == "face" && node.kind == "Dropdown");
    }
    if (node.kind == "Stepper") {
        return part == "decrease" || part == "increase";
    }
    // The track of either limit of a `RangeSlider` (#561). It cannot be bound, so a press on one is counted and nothing more.
    if (node.kind == "RangeSlider") {
        return part == "low" || part == "high";
    }
    return false;
}

/// The value `text` spells for `node`, or nullopt where the control could never hold it.
[[nodiscard]] std::optional<std::int64_t> parseValue(const ScreenNode& node, std::string_view text) {
    if (isSelection(node.kind)) {
        std::int64_t  set   = 0;
        std::uint32_t count = 0;
        for (const auto piece : std::views::split(text, ',')) {
            const auto index = parseU32(std::string_view{piece.begin(), piece.end()});
            if (!index.has_value() || *index >= node.entries || *index >= 63 || (set & (std::int64_t{1} << *index)) != 0) {
                return std::nullopt;
            }
            set |= std::int64_t{1} << *index;
            ++count;
        }
        return count >= 1 && count <= node.maxSelected ? std::optional{set} : std::nullopt;
    }
    const auto value = parseI64(text);
    if (!value.has_value()) {
        return std::nullopt;
    }
    // A duration in milliseconds (#545): bound, it runs from the injected time of its batch.
    if (ms::durationKindFromWire(node.kind).has_value()) {
        return *value >= 0 && *value <= node.maximum ? value : std::nullopt;
    }
    // A lock is locked (1) or open (0).
    if (node.kind == "ScreenLock") {
        return *value == 0 || *value == 1 ? value : std::nullopt;
    }
    if (node.kind == "Toast") {
        return *value >= 0 && *value < node.entries ? value : std::nullopt;
    }
    if (node.kind == "TimePicker") {
        const bool onGrid = *value >= 0 && *value / 100 < 24 && *value % 100 < 60 && node.step > 0 && *value % 100 % node.step == 0;
        return onGrid ? value : std::nullopt;
    }
    if (isDateControl(node.kind)) {
        const bool inRange = ms::decodeDate(*value).has_value() && *value >= node.minimum && *value <= node.maximum;
        return inRange ? value : std::nullopt;
    }
    // The value of a table is how many rows the host holds.
    if (isTable(node.kind)) {
        return *value >= 0 && *value <= static_cast<std::int64_t>(node.entries) ? value : std::nullopt;
    }
    // A `Tabs`, `Pager` or `Wizard` holds the page or step shown, from zero.
    if (isPaged(node.kind)) {
        return *value >= 0 && *value < static_cast<std::int64_t>(node.entries) ? value : std::nullopt;
    }
    if (node.kind == "Menu") {
        return *value >= 0 && *value <= node.maximum ? value : std::nullopt;
    }
    // A drawer is open (0) or bound to nothing (#534).
    if (node.kind == "Drawer") {
        return *value == 0 ? value : std::nullopt;
    }
    if (node.kind == "QuantityInput") {
        return *value >= node.minimum && *value <= node.maximum ? value : std::nullopt;
    }
    if (node.kind == "Slider" || node.kind == "Stepper" || node.kind == "LimitEditor") {
        const bool onGrid = node.step > 0 && *value >= node.minimum && *value <= node.maximum && (*value - node.minimum) % node.step == 0;
        return onGrid ? value : std::nullopt;
    }
    const std::int64_t members = isBooleanChoice(node.kind) ? 2 : static_cast<std::int64_t>(node.entries);
    return *value >= 0 && *value < members ? value : std::nullopt;
}

/// The controls a `bind` or `expect value` may name. A `RangeSlider` holds two limits, which one value
/// cannot spell, so it is not one: a scenario naming it is `SCN005`.
[[nodiscard]] bool holdsValue(std::string_view kind) {
    return isSelection(kind) || isTable(kind) || isExclusiveChoice(kind) || isBooleanChoice(kind) || isDateControl(kind) || isPaged(kind) || kind == "Menu"
           || kind == "Drawer" || kind == "Toast" || kind == "Slider" || ms::durationKindFromWire(kind).has_value()
           || kind == "Stepper" || kind == "QuantityInput" || kind == "LimitEditor" || kind == "ScreenLock" || kind == "RegionSelector";
}

}  // namespace

std::optional<Script> parseScript(std::string_view              text,
                                  std::string_view              scriptPath,
                                  std::string_view              expectedScreen,
                                  std::span<const ScreenNode>   nodes,
                                  std::vector<cli::Diagnostic>& diagnostics,
                                  const ProductNames&           product,
                                  std::span<const std::string>  locales) {
    const bool overProduct = !product.id.empty();
    const auto listed      = [](const std::vector<std::string>& names, std::string_view name) {
        return std::ranges::find(names, name) != names.end();
    };
    Script script;
    bool   sawScenario = false;
    bool   sawScreen   = false;
    bool   sawVersion  = false;
    bool   sawClock    = false;
    bool   inSteps     = false;   // a step directive has appeared; header lines are now closed
    std::size_t pendingEvents = 0;  // events queued since the last `advance`
    std::size_t batchBinds    = 0;  // `bind` steps since the last `advance`
    std::vector<std::string> stateNodes;  // distinct nodes given a state, for the bound
    std::size_t expectCount   = 0;
    bool        sawAdvance    = false;  // an `expect`/`capture` before the first `advance` checks nothing

    const std::size_t before = diagnostics.size();
    const auto        failed = [&] { return diagnostics.size() != before; };

    std::size_t lineNo = 0;
    for (const auto part : std::views::split(text, '\n')) {
        ++lineNo;
        const std::string_view       rawLine{part.data(), part.size()};
        const std::vector<std::string> f = tokenize(rawLine);
        if (f.empty()) {
            continue;
        }
        const std::string& directive = f[0];

        // ------- header directives -------
        if (directive == "scenario") {
            if (inSteps || sawScenario || f.size() != 2) {
                report(diagnostics, scriptPath, lineNo, headerFault,
                       "`scenario <id>` must appear once, before any step", "Put it on the first line.");
                return std::nullopt;
            }
            script.id = unquote(f[1]);
            if (!isScenarioId(script.id)) {
                report(diagnostics, scriptPath, lineNo, headerFault,
                       std::format("'{}' is not a scenario id (a lowercase slug [a-z0-9-], no leading or trailing '-')",
                                   script.id),
                       "Match the recipe's `id` and the screen id convention.");
                return std::nullopt;
            }
            sawScenario = true;
            continue;
        }
        if (directive == "product" && !inSteps) {
            if (sawScreen || f.size() != 2 || !overProduct || unquote(f[1]) != product.id) {
                report(diagnostics, scriptPath, lineNo, unknownTarget, "`product <id>` must appear once and match the recipe's `product`");
                return std::nullopt;
            }
            script.productId = product.id;
            script.screenId  = expectedScreen;
            sawScreen        = true;
            continue;
        }
        if (directive == "screen") {
            if (overProduct) {
                report(diagnostics, scriptPath, lineNo, unknownTarget, "the recipe declares a product, so the script names `product`, not `screen`");
                return std::nullopt;
            }
            if (inSteps || sawScreen || f.size() != 2) {
                report(diagnostics, scriptPath, lineNo, headerFault, "`screen <id>` must appear once, in the header");
                return std::nullopt;
            }
            script.screenId = unquote(f[1]);
            if (script.screenId != expectedScreen) {
                report(diagnostics, scriptPath, lineNo, unknownTarget,
                       std::format("the script names screen '{}' but the recipe declares '{}'", script.screenId, expectedScreen),
                       "Make the `screen` line match the recipe's `screen` key.");
                return std::nullopt;
            }
            sawScreen = true;
            continue;
        }
        if (directive == "version") {
            if (inSteps || sawVersion || f.size() != 2) {
                report(diagnostics, scriptPath, lineNo, headerFault, "`version <N>` must appear once, in the header");
                return std::nullopt;
            }
            const auto v = parseU32(f[1]);
            if (!v) {
                report(diagnostics, scriptPath, lineNo, malformedValue, "`version` is not a non-negative integer");
                return std::nullopt;
            }
            script.version = *v;
            if (script.version != ms::currentScenarioSchemaVersion) {
                report(diagnostics, scriptPath, lineNo, unsupportedVersion,
                       std::format("scenario version {} is not the one this compiler implements ({})", script.version,
                                   ms::currentScenarioSchemaVersion),
                       "Regenerate the script against this toolchain, or bump the compiler.");
                return std::nullopt;
            }
            sawVersion = true;
            continue;
        }
        if (directive == "clock") {
            if (inSteps || sawClock || f.size() != 3) {
                report(diagnostics, scriptPath, lineNo, headerFault, "`clock <YYYY-MM-DD> <HH:MM:SS>` must appear once, in the header");
                return std::nullopt;
            }
            const auto date = parseDate(f[1]);
            const auto time = parseTime(f[2]);
            if (!date || !time) {
                report(diagnostics, scriptPath, lineNo, malformedValue, "`clock` is not `YYYY-MM-DD HH:MM:SS`");
                return std::nullopt;
            }
            script.clock = ms::CivilTime{.year   = static_cast<std::int32_t>((*date)[0]),
                                         .month  = static_cast<std::uint8_t>((*date)[1]),
                                         .day    = static_cast<std::uint8_t>((*date)[2]),
                                         .hour   = static_cast<std::uint8_t>((*time)[0]),
                                         .minute = static_cast<std::uint8_t>((*time)[1]),
                                         .second = static_cast<std::uint8_t>((*time)[2])};
            if (script.clock.month < 1 || script.clock.month > 12 || script.clock.day < 1 || script.clock.day > 31
                || script.clock.hour > 23 || script.clock.minute > 59 || script.clock.second > 59) {
                report(diagnostics, scriptPath, lineNo, malformedValue, "`clock` has an out-of-range field");
                return std::nullopt;
            }
            sawClock = true;
            continue;
        }
        if (directive == "sample") {
            if (inSteps || f.size() < 2 || f.size() > 3) {
                report(diagnostics, scriptPath, lineNo, headerFault, "`sample <beatPeriod> [<warmupFrames>]` belongs in the header");
                return std::nullopt;
            }
            const auto period = parseU32(f[1]);
            if (!period || *period == 0) {
                report(diagnostics, scriptPath, lineNo, malformedValue, "`sample` beat period must be a positive integer");
                return std::nullopt;
            }
            script.sampleSeed.beatPeriod = *period;
            if (f.size() == 3) {
                const auto warmup = parseU32(f[2]);
                if (!warmup) {
                    report(diagnostics, scriptPath, lineNo, malformedValue, "`sample` warmup frames must be a non-negative integer");
                    return std::nullopt;
                }
                script.sampleSeed.warmupFrames = *warmup;
            }
            continue;
        }
        if (directive == "requirement") {
            if (inSteps || f.size() < 2) {
                report(diagnostics, scriptPath, lineNo, headerFault, "`requirement <REQ-ID> ...` belongs in the header");
                return std::nullopt;
            }
            for (std::size_t i = 1; i < f.size(); ++i) {
                if (!isRequirementId(f[i])) {
                    report(diagnostics, scriptPath, lineNo, malformedValue,
                           std::format("'{}' is not a requirement id ([A-Z][A-Z0-9-]*)", f[i]));
                    return std::nullopt;
                }
                if (std::ranges::find(script.requirements, f[i]) == script.requirements.end()) {
                    script.requirements.push_back(f[i]);
                }
            }
            if (script.requirements.size() > ms::maxScenarioRequirements) {
                report(diagnostics, scriptPath, lineNo, boundExceeded,
                       std::format("more than {} distinct requirements", ms::maxScenarioRequirements));
                return std::nullopt;
            }
            continue;
        }

        // Any other directive is a step. The header is now closed.
        if (!sawScenario || !sawScreen || !sawVersion || !sawClock) {
            report(diagnostics, scriptPath, lineNo, headerFault,
                   "every scenario needs `scenario`, `screen`, `version` and `clock` before its first step");
            return std::nullopt;
        }
        inSteps = true;

        ScriptStep step;
        step.line = lineNo;

        const bool productExpect = directive == "expect" && f.size() >= 2
                                   && (f[1] == "screen" || f[1] == "layer" || f[1] == "navigation" || f[1] == "answer");
        const bool allowed = !overProduct
                                 ? directive != "turn" && !productExpect
                                 : directive == "pointer" || directive == "focus" || directive == "turn" || directive == "wait" || directive == "motion"
                                       || directive == "advance" || productExpect
                                       || (directive == "expect" && f.size() >= 2 && (f[1] == "action" || f[1] == "button" || f[1] == "latch"));
        if (!allowed) {
            report(diagnostics, scriptPath, lineNo, unknownTarget,
                   std::format("`{}{}` does not apply to a script over a {}", directive,
                               directive == "expect" && f.size() >= 2 ? " " + f[1] : "", overProduct ? "product" : "screen"));
            return std::nullopt;
        }
        if (overProduct && directive == "pointer" && f.size() >= 3 && f[2].find('/') == std::string::npos) {
            report(diagnostics, scriptPath, lineNo, unknownTarget, "a product script presses `<screen>/<node>`");
            return std::nullopt;
        }

        if (directive == "turn") {
            const auto page = f.size() == 3 ? parseU32(f[2]) : std::nullopt;
            if (!page.has_value()) {
                report(diagnostics, scriptPath, lineNo, badArity, "`turn <pager> <index>`");
                return std::nullopt;
            }
            if (!listed(product.pagers, f[1])) {
                report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the product has no pager '{}'", f[1]));
                return std::nullopt;
            }
            step.kind      = ms::StepKind::Turn;
            step.stateNode = f[1];
            step.bound     = *page;
            ++pendingEvents;
        } else if (directive == "pointer") {
            if (f.size() < 2 || f.size() > 4) {
                report(diagnostics, scriptPath, lineNo, badArity, "`pointer <down|up|move|cancel> [<node> [<part>]]`");
                return std::nullopt;
            }
            const auto kind = ms::pointerKindFromWire(
                f[1] == "down" ? "Down" : f[1] == "up" ? "Up" : f[1] == "move" ? "Move" : f[1] == "cancel" ? "Cancel" : "");
            if (!kind) {
                report(diagnostics, scriptPath, lineNo, unknownToken, std::format("'{}' is not a pointer transition", f[1]));
                return std::nullopt;
            }
            step.kind         = ms::StepKind::Pointer;
            step.pointer.kind = *kind;
            if (*kind == ms::PointerKind::Cancel) {
                if (f.size() != 2) {
                    report(diagnostics, scriptPath, lineNo, badArity, "`pointer cancel` takes no node");
                    return std::nullopt;
                }
            } else {
                if (f.size() < 3) {
                    report(diagnostics, scriptPath, lineNo, badArity, "`pointer down|up|move` needs a node");
                    return std::nullopt;
                }
                const ScreenNode* node = findNode(nodes, f[2]);
                if (node == nullptr) {
                    report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", f[2]));
                    return std::nullopt;
                }
                if (f.size() == 4) {
                    // Located at replay: where a row is depends on the page and on whether a list is open.
                    // Over a product only a dialog's answers and the items of a menu that does not page are named:
                    // no state moves the place of either.
                    const bool unpagedItem = node->kind == "Menu" && node->maximum == 0 && f[3] != "back" && f[3] != "forward";
                    if (!hasPart(*node, f[3]) || (overProduct && !isDialog(node->kind) && !unpagedItem)) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget,
                               std::format("'{}' is a {}, which has no part '{}'", f[2], node->kind, f[3]));
                        return std::nullopt;
                    }
                    step.stateNode = f[2];
                    step.part      = f[3];
                } else {
                    step.pointer.x = node->centreX;
                    step.pointer.y = node->centreY;
                }
            }
            ++pendingEvents;
        } else if (directive == "key") {
            std::string_view codeText = f.size() >= 2 ? std::string_view{f[1]} : std::string_view{};
            ms::KeyKind      keyKind  = ms::KeyKind::Down;
            std::size_t      expected = 2;
            if (f.size() == 3 && (f[1] == "down" || f[1] == "up")) {
                keyKind  = f[1] == "up" ? ms::KeyKind::Up : ms::KeyKind::Down;
                codeText = f[2];
                expected = 3;
            }
            if (f.size() != expected) {
                report(diagnostics, scriptPath, lineNo, badArity, "`key [down|up] <KeyCode>`");
                return std::nullopt;
            }
            const auto code = ms::keyCodeFromWire(codeText);
            if (!code) {
                report(diagnostics, scriptPath, lineNo, unknownToken,
                       std::format("'{}' is not a KeyCode (see ADR-018: Commit, Cancel, CaretLeft, …)", codeText));
                return std::nullopt;
            }
            step.kind     = ms::StepKind::Key;
            step.key.kind = keyKind;
            step.key.key  = *code;
            ++pendingEvents;
        } else if (directive == "text") {
            if (f.size() != 2) {
                report(diagnostics, scriptPath, lineNo, badArity, "`text <scalar>` or `text \"<run>\"`");
                return std::nullopt;
            }
            const auto decoded = decodeUtf8(unquote(f[1]));
            if (!decoded || decoded->empty()) {
                report(diagnostics, scriptPath, lineNo, malformedValue, "`text` operand is empty or not valid UTF-8");
                return std::nullopt;
            }
            // A run expands to one `Text` step per scalar; a bare operand must be exactly one scalar.
            if (!isQuoted(f[1]) && decoded->size() != 1) {
                report(diagnostics, scriptPath, lineNo, badArity, "`text` with no quotes takes exactly one scalar; quote a run");
                return std::nullopt;
            }
            for (const char32_t scalar : *decoded) {
                ScriptStep textStep;
                textStep.line        = lineNo;
                textStep.kind        = ms::StepKind::Text;
                textStep.text.scalar = scalar;
                script.steps.push_back(textStep);
                ++pendingEvents;
            }
            if (script.steps.size() > ms::maxScenarioSteps) {
                report(diagnostics, scriptPath, lineNo, boundExceeded, std::format("more than {} steps", ms::maxScenarioSteps));
                return std::nullopt;
            }
            continue;  // already pushed
        } else if (directive == "interaction" || directive == "quality") {
            const bool interaction = directive == "interaction";
            if (f.size() != 3) {
                report(diagnostics, scriptPath, lineNo, badArity, std::format("`{} <node> <state>`", directive));
                return std::nullopt;
            }
            const ScreenNode* node = findNode(nodes, f[1]);
            if (node == nullptr) {
                report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", f[1]));
                return std::nullopt;
            }
            // The kinds `mdux::medui::StateBinding::create()` accepts, refused here so a scenario
            // that compiles cannot be refused for it at replay.
            if (!carries(node->kind, interaction)) {
                report(diagnostics, scriptPath, lineNo, unknownTarget,
                       std::format("'{}' is a {}, which shows no {}", f[1], node->kind, interaction ? "interaction state" : "data quality"));
                return std::nullopt;
            }
            const std::size_t          members = interaction ? ms::interactionStateCount : ms::dataQualityCount;
            std::optional<std::size_t> value;
            for (std::size_t member = 0; member < members && !value.has_value(); ++member) {
                const std::string_view spelt = interaction ? ms::name(static_cast<ms::InteractionState>(member))
                                                           : ms::name(static_cast<ms::DataQuality>(member));
                if (spelt == f[2]) {
                    value = member;
                }
            }
            if (!value.has_value()) {
                report(diagnostics, scriptPath, lineNo, unknownToken,
                       std::format("'{}' is not a {}", f[2], interaction ? "InteractionState" : "DataQuality"));
                return std::nullopt;
            }
            if (!std::ranges::contains(stateNodes, std::string{f[1]})) {
                stateNodes.emplace_back(f[1]);
                if (stateNodes.size() > ms::maxScenarioStateNodes) {
                    report(diagnostics, scriptPath, lineNo, boundExceeded,
                           std::format("more than {} nodes are given a state", ms::maxScenarioStateNodes));
                    return std::nullopt;
                }
            }
            step.kind       = interaction ? ms::StepKind::Interaction : ms::StepKind::Quality;
            step.stateNode  = f[1];
            step.stateValue = static_cast<std::uint8_t>(*value);
            ++pendingEvents;
        } else if (directive == "bind") {
            const ScreenNode* const named  = f.size() >= 2 ? findNode(nodes, f[1]) : nullptr;
            const bool              limits = f.size() == 4 && named != nullptr && named->kind == "LimitEditor";
            if (f.size() != 3 && !limits) {
                report(diagnostics, scriptPath, lineNo, badArity, "`bind <node> <value|none>`, or `bind <LimitEditor> <low> <high>`");
                return std::nullopt;
            }
            const ScreenNode* node = findNode(nodes, f[1]);
            if (node == nullptr || !holdsValue(node->kind)) {
                report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no control '{}' that holds a value", f[1]));
                return std::nullopt;
            }
            if (limits) {
                // Both limits or neither, and the low one strictly below: a pair the runtime would refuse is refused here.
                const auto low  = parseValue(*node, f[2]);
                const auto high = parseValue(*node, f[3]);
                if (!low.has_value() || !high.has_value() || *low >= *high) {
                    report(diagnostics, scriptPath, lineNo, malformedValue,
                           std::format("'{}' and '{}' are not a low and a high limit the LimitEditor '{}' can hold", f[2], f[3], f[1]));
                    return std::nullopt;
                }
                step.hasBound   = true;
                step.bound      = *low;
                step.boundUpper = *high;
            } else if (node->kind == "LimitEditor" && f[2] != "none") {
                report(diagnostics, scriptPath, lineNo, malformedValue, std::format("the LimitEditor '{}' takes two limits or `none`", f[1]));
                return std::nullopt;
            } else if (f[2] != "none") {
                const auto value = parseValue(*node, f[2]);
                if (!value.has_value()) {
                    report(diagnostics, scriptPath, lineNo, malformedValue,
                           std::format("'{}' is not a value the {} '{}' can hold", f[2], node->kind, f[1]));
                    return std::nullopt;
                }
                step.hasBound = true;
                step.bound    = *value;
            } else if (node->kind == "Toast") {
                // A bind posts a notice; one already posted is not taken back (ADR-074).
                report(diagnostics, scriptPath, lineNo, malformedValue, std::format("the Toast '{}' takes a message index, not `none`", f[1]));
                return std::nullopt;
            }
            step.kind      = ms::StepKind::Bind;
            step.stateNode = f[1];
            if (++batchBinds > ms::maxScenarioBatchBinds) {
                report(diagnostics, scriptPath, lineNo, boundExceeded, std::format("more than {} binds in one batch", ms::maxScenarioBatchBinds));
                return std::nullopt;
            }
            ++pendingEvents;
        } else if (directive == "wait") {
            const auto wait = f.size() == 2 ? parseU32(f[1]) : std::nullopt;
            if (!wait.has_value() || *wait == 0 || *wait > ms::maxScenarioWaitMs) {
                report(diagnostics, scriptPath, lineNo, malformedValue,
                       std::format("`wait <milliseconds>` takes 1..{}", ms::maxScenarioWaitMs));
                return std::nullopt;
            }
            step.kind   = ms::StepKind::Wait;
            step.waitMs = *wait;
            ++pendingEvents;
        } else if (directive == "rotate") {
            // `rotate [push] <signed detents>`
            const bool         pushed = f.size() == 3 && f[1] == "push";
            std::string_view   amount   = f.size() == (pushed ? 3U : 2U) ? std::string_view{f[f.size() - 1]} : std::string_view{};
            const bool         back   = amount.starts_with('-');
            const auto         count  = parseU32(back ? amount.substr(1) : amount);
            if (!count || *count == 0 || *count > 100) {
                report(diagnostics, scriptPath, lineNo, badArity, "`rotate [push] <detents>`, from -100 to 100 and not 0");
                return std::nullopt;
            }
            step.kind   = ms::StepKind::Rotary;
            step.rotary = {.kind    = pushed ? ms::RotaryKind::PushTurn : ms::RotaryKind::Turn,
                           .detents = back ? -static_cast<std::int32_t>(*count) : static_cast<std::int32_t>(*count)};
            ++pendingEvents;
        } else if (directive == "locale") {
            // `locale <tag>`: select a member of the screen's approved locale set (#557). First in its batch.
            const auto at = f.size() == 2 ? std::ranges::find(locales, f[1]) : locales.end();
            if (f.size() != 2 || at == locales.end()) {
                report(diagnostics, scriptPath, lineNo, f.size() != 2 ? badArity : unknownTarget,
                       f.size() != 2 ? "`locale <tag>`" : std::format("the screen does not approve the locale '{}'", f[1]));
                return std::nullopt;
            }
            if (pendingEvents != 0) {
                report(diagnostics, scriptPath, lineNo, danglingBatch,
                       "`locale` comes first in its batch: the switch is made before any event of it, so write it straight after an `advance`");
                return std::nullopt;
            }
            step.kind       = ms::StepKind::Locale;
            step.stateNode  = f[1];
            step.stateValue = static_cast<std::uint8_t>(at - locales.begin());
            ++pendingEvents;
        } else if (directive == "motion") {
            if (f.size() != 2 || (f[1] != "full" && f[1] != "reduced")) {
                report(diagnostics, scriptPath, lineNo, badArity, "`motion <full|reduced>`");
                return std::nullopt;
            }
            step.kind       = ms::StepKind::Motion;
            step.stateValue = f[1] == "reduced" ? 1 : 0;
            ++pendingEvents;
        } else if (directive == "focus") {
            if (f.size() != 3 || (f[1] != "enter" && f[1] != "leave")) {
                report(diagnostics, scriptPath, lineNo, badArity, "`focus <enter|leave> <node>`");
                return std::nullopt;
            }
            const ScreenNode* node = findNode(nodes, f[2]);
            if (node == nullptr) {
                report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", f[2]));
                return std::nullopt;
            }
            step.kind          = ms::StepKind::Focus;
            step.focusKind     = f[1] == "enter" ? ms::FocusKind::Enter : ms::FocusKind::Leave;
            step.focusNode     = f[2];
            ++pendingEvents;
        } else if (directive == "advance") {
            if (f.size() > 2) {
                report(diagnostics, scriptPath, lineNo, badArity, "`advance [<N>]`");
                return std::nullopt;
            }
            std::uint32_t frames = 1;
            if (f.size() == 2) {
                const auto n = parseU32(f[1]);
                if (!n || *n == 0) {
                    report(diagnostics, scriptPath, lineNo, malformedValue, "`advance` count must be a positive integer");
                    return std::nullopt;
                }
                frames = *n;
            }
            step.kind   = ms::StepKind::Advance;
            step.frames = frames;
            pendingEvents = 0;
            batchBinds    = 0;
            sawAdvance    = true;
        } else if (directive == "capture") {
            if (!sawAdvance) {
                report(diagnostics, scriptPath, lineNo, danglingBatch,
                       "`capture` before the first `advance` has no settled frame to capture",
                       "Put an `advance` ahead of it.");
                return std::nullopt;
            }
            if (pendingEvents != 0) {
                report(diagnostics, scriptPath, lineNo, danglingBatch,
                       "`capture` must directly follow an `advance`, not events that have not been advanced",
                       "Move it after the next `advance`.");
                return std::nullopt;
            }
            if (f.size() != 2) {
                report(diagnostics, scriptPath, lineNo, badArity, "`capture <name>`");
                return std::nullopt;
            }
            const std::string name{unquote(f[1])};
            if (std::ranges::find(script.captureNames, name) != script.captureNames.end()) {
                report(diagnostics, scriptPath, lineNo, badArity, std::format("capture name '{}' is used twice", name));
                return std::nullopt;
            }
            script.captureNames.push_back(name);
            if (script.captureNames.size() > ms::maxScenarioCaptures) {
                report(diagnostics, scriptPath, lineNo, boundExceeded, std::format("more than {} captures", ms::maxScenarioCaptures));
                return std::nullopt;
            }
            step.kind    = ms::StepKind::Capture;
            step.capture = name;
        } else if (directive == "expect") {
            if (!sawAdvance) {
                report(diagnostics, scriptPath, lineNo, danglingBatch,
                       "`expect` before the first `advance` checks state no batch has settled",
                       "Put an `advance` ahead of it.");
                return std::nullopt;
            }
            if (pendingEvents != 0) {
                report(diagnostics, scriptPath, lineNo, danglingBatch,
                       "`expect` must directly follow an `advance`, not events that have not been advanced "
                       "- it would check state a queued batch will still change",
                       "Move it after the next `advance`.");
                return std::nullopt;
            }
            if (f.size() < 2) {
                report(diagnostics, scriptPath, lineNo, badArity, "`expect <kind> <args>`");
                return std::nullopt;
            }
            const auto kind = ms::expectKindFromWire(f[1]);
            if (!kind) {
                report(diagnostics, scriptPath, lineNo, unknownToken, std::format("'{}' is not an expect kind", f[1]));
                return std::nullopt;
            }
            step.kind         = ms::StepKind::Expect;
            step.expect.kind  = *kind;
            const auto args   = std::span{f}.subspan(2);
            const auto arity  = [&](std::size_t lo, std::size_t hi) {
                if (args.size() < lo || args.size() > hi) {
                    report(diagnostics, scriptPath, lineNo, badArity,
                           std::format("`expect {}` takes {}..{} arguments, got {}", f[1], lo, hi, args.size()));
                    return false;
                }
                return true;
            };
            switch (*kind) {
                case ms::ExpectKind::Clock: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    const auto time = parseTime(args[0]);
                    if (!time) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect clock <HH:MM:SS>`");
                        return std::nullopt;
                    }
                    step.expect.clock        = script.clock;
                    step.expect.clock.hour   = static_cast<std::uint8_t>((*time)[0]);
                    step.expect.clock.minute = static_cast<std::uint8_t>((*time)[1]);
                    step.expect.clock.second = static_cast<std::uint8_t>((*time)[2]);
                    break;
                }
                case ms::ExpectKind::Field: {
                    if (!arity(1, 3)) {
                        return std::nullopt;
                    }
                    const auto value = decodeUtf8(unquote(args[0]));
                    if (!value) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect field` value is not valid UTF-8");
                        return std::nullopt;
                    }
                    step.expect.fieldValue = *value;
                    if (args.size() == 3 && args[1] == "caret") {
                        const auto c = parseU32(args[2]);
                        if (!c) {
                            report(diagnostics, scriptPath, lineNo, malformedValue, "`caret` needs a non-negative integer");
                            return std::nullopt;
                        }
                        step.expect.fieldHasCaret = true;
                        step.expect.caret         = *c;
                    } else if (args.size() != 1) {
                        report(diagnostics, scriptPath, lineNo, badArity, "`expect field \"<value>\" [caret <N>]`");
                        return std::nullopt;
                    }
                    break;
                }
                case ms::ExpectKind::RefusedEdits: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    const auto n = parseU32(args[0]);
                    if (!n) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect refused <N>`");
                        return std::nullopt;
                    }
                    step.expect.count = *n;
                    break;
                }
                case ms::ExpectKind::Action: {
                    // `expect action <node> <event> <requirement> [mode]`; the mode of a `ConfirmAction` (#540).
                    if (!arity(3, 4)) {
                        return std::nullopt;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    if (node == nullptr) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", args[0]));
                        return std::nullopt;
                    }
                    const auto event = ms::systemEventFromWire(args[1]);
                    if (!event) {
                        report(diagnostics, scriptPath, lineNo, unknownToken,
                               std::format("'{}' is not a SystemEvent (NoOp, TriggerHalt, AcknowledgeAlarm, PauseAudio)", args[1]));
                        return std::nullopt;
                    }
                    if (!isRequirementId(args[2])) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect action` needs a requirement id");
                        return std::nullopt;
                    }
                    step.expect.nodeId      = args[0];
                    step.expect.event       = *event;
                    step.expect.requirement = args[2];
                    if (args.size() == 4) {
                        step.expect.mode = ms::confirmModeFromWire(args[3]);
                        if (!step.expect.mode) {
                            report(diagnostics, scriptPath, lineNo, unknownToken,
                                   std::format("'{}' is not a confirm mode (TwoStep, HoldToConfirm, SlideToConfirm)", args[3]));
                            return std::nullopt;
                        }
                    }
                    break;
                }
                case ms::ExpectKind::Answer: {
                    // `expect answer <node> <Ok|Cancel|Yes|No|Confirm>`, or `expect answer -` for none.
                    if (!arity(1, 2)) {
                        return std::nullopt;
                    }
                    if (args.size() == 1) {
                        if (args[0] != "-") {
                            report(diagnostics, scriptPath, lineNo, badArity, "`expect answer <node> <name>` or `expect answer -`");
                            return std::nullopt;
                        }
                        break;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    if (node == nullptr || !isDialog(node->kind)) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no dialog '{}'", args[0]));
                        return std::nullopt;
                    }
                    constexpr std::array<std::string_view, 5> answers{"Ok", "Cancel", "Yes", "No", "Confirm"};
                    if (std::ranges::find(answers, std::string_view{args[1]}) == answers.end()) {
                        report(diagnostics, scriptPath, lineNo, unknownToken, std::format("'{}' is not a dialog answer", args[1]));
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.source = args[1];
                    break;
                }
                case ms::ExpectKind::ButtonSource: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    if (node == nullptr) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", args[0]));
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.source = unquote(args[1]);
                    break;
                }
                case ms::ExpectKind::Reading: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    if (findNode(nodes, args[0]) == nullptr) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", args[0]));
                        return std::nullopt;
                    }
                    const auto v = parseI64(args[1]);
                    if (!v) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect reading <node> <int>`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.value  = *v;
                    break;
                }
                case ms::ExpectKind::State: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    if (findNode(nodes, args[0]) == nullptr) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", args[0]));
                        return std::nullopt;
                    }
                    const auto idx = parseU32(args[1]);
                    if (!idx) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect state <node> <index>`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.count  = *idx;
                    break;
                }
                case ms::ExpectKind::LatchArmed: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    if (args[0] != "-") {
                        if (findNode(nodes, args[0]) == nullptr) {
                            report(diagnostics, scriptPath, lineNo, unknownTarget,
                                   std::format("the screen has no node '{}'", args[0]));
                            return std::nullopt;
                        }
                        step.expect.nodeId = args[0];
                    }
                    break;
                }
                case ms::ExpectKind::FrameStat: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    const auto field = ms::frameStatFieldFromWire(args[0]);
                    if (!field) {
                        report(diagnostics, scriptPath, lineNo, unknownToken,
                               std::format("'{}' is not a FrameStats field", args[0]));
                        return std::nullopt;
                    }
                    const auto n = parseU32(args[1]);
                    if (!n) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect frame <field> <N>`");
                        return std::nullopt;
                    }
                    step.expect.statField = *field;
                    step.expect.count     = *n;
                    break;
                }
                case ms::ExpectKind::Overflow: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    if (args[0] != "true" && args[0] != "false") {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect overflow <true|false>`");
                        return std::nullopt;
                    }
                    step.expect.flag = args[0] == "true";
                    break;
                }
                case ms::ExpectKind::Value: {
                    if (!arity(2, 3)) {
                        return std::nullopt;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    const bool        pair = node != nullptr && node->kind == "LimitEditor";
                    if (pair ? (args[1] == "none") != (args.size() == 2) : args.size() != 2) {
                        report(diagnostics, scriptPath, lineNo, badArity, "`expect value <node> <value|none>`, or `<LimitEditor> <low> <high>`");
                        return std::nullopt;
                    }
                    if (node == nullptr || !holdsValue(node->kind)) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget,
                               std::format("the screen has no control '{}' that holds a value", args[0]));
                        return std::nullopt;
                    }
                    if (args[1] != "none") {
                        const auto value = parseValue(*node, args[1]);
                        if (!value.has_value()) {
                            report(diagnostics, scriptPath, lineNo, malformedValue,
                                   std::format("'{}' is not a value the {} '{}' can hold", args[1], node->kind, args[0]));
                            return std::nullopt;
                        }
                        step.expect.flag  = true;
                        step.expect.value = *value;
                        if (pair) {
                            const auto high = parseValue(*node, args[2]);
                            if (!high.has_value()) {
                                report(diagnostics, scriptPath, lineNo, malformedValue,
                                       std::format("'{}' is not a value the {} '{}' can hold", args[2], node->kind, args[0]));
                                return std::nullopt;
                            }
                            step.expect.upper = *high;
                        }
                    }
                    step.expect.nodeId = args[0];
                    break;
                }
                case ms::ExpectKind::View: {
                    if (!arity(3, 3)) {
                        return std::nullopt;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    // A calendar's view is the month it shows, as YYYYMM.
                    if (node == nullptr || (!isSelection(node->kind) && !isTable(node->kind) && node->kind != "Calendar")) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no selection control, table, list or calendar '{}'", args[0]));
                        return std::nullopt;
                    }
                    const auto first = parseU32(args[1]);
                    if (!first || (args[2] != "open" && args[2] != "closed")) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect view <node> <first> <open|closed>`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.count  = *first;
                    step.expect.flag   = args[2] == "open";
                    break;
                }
                case ms::ExpectKind::Activations: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    if (findNode(nodes, args[0]) == nullptr) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", args[0]));
                        return std::nullopt;
                    }
                    const auto n = parseU32(args[1]);
                    if (!n) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect activations <node> <N>`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.count  = *n;
                    break;
                }
                case ms::ExpectKind::Dropped: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    const ScreenNode* const node = findNode(nodes, args[0]);
                    if (node == nullptr || node->kind != "Toast") {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no Toast '{}'", args[0]));
                        return std::nullopt;
                    }
                    const auto n = parseU32(args[1]);
                    if (!n) {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect dropped <node> <N>`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.count  = *n;
                    break;
                }
                case ms::ExpectKind::Commit: {
                    // `expect commit -`, or `expect commit <node> <value> <within|below|above>` (#541).
                    if (!arity(1, 3)) {
                        return std::nullopt;
                    }
                    if (args.size() == 1 && args[0] == "-") {
                        break;
                    }
                    // A `LimitEditor` (#542) writes `expect commit <node> <value> <low|high>`.
                    const ScreenNode* node   = findNode(nodes, args[0]);
                    const bool        limit  = node != nullptr && node->kind == "LimitEditor";
                    const bool        entered = node != nullptr && node->kind == "QuantityInput";
                    const auto        value  = args.size() == 3 && (limit || entered) ? parseValue(*node, args[1]) : std::nullopt;
                    const bool        said   = value.has_value()
                                     && (limit ? args[2] == "low" || args[2] == "high" : args[2] == "within" || args[2] == "below" || args[2] == "above");
                    if (!said) {
                        report(diagnostics, scriptPath, lineNo, malformedValue,
                               "`expect commit <QuantityInput> <value> <within|below|above>`, `<LimitEditor> <value> <low|high>`, or `-`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.value  = *value;
                    step.expect.source = args[2];
                    break;
                }
                case ms::ExpectKind::Locale: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    if (std::ranges::find(locales, args[0]) == locales.end()) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen does not approve the locale '{}'", args[0]));
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    break;
                }
                case ms::ExpectKind::Entry: {
                    // `expect entry -`, or `expect entry <node> <stage>` (#541).
                    if (!arity(1, 2)) {
                        return std::nullopt;
                    }
                    if (args.size() == 1 && args[0] == "-") {
                        break;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    static constexpr std::array<std::string_view, 5> quantityStages{"idle", "entering", "invalid", "out-of-range", "read-back"};
                    static constexpr std::array<std::string_view, 5> limitStages{"idle", "editing-low", "editing-high", "crossed-low", "crossed-high"};
                    const bool limit = node != nullptr && node->kind == "LimitEditor";
                    if (args.size() != 2 || node == nullptr || (!limit && node->kind != "QuantityInput")
                        || !std::ranges::contains(limit ? limitStages : quantityStages, args[1])) {
                        report(diagnostics,
                               scriptPath,
                               lineNo,
                               malformedValue,
                               "`expect entry <QuantityInput> <idle|entering|invalid|out-of-range|read-back>`, "
                               "`<LimitEditor> <idle|editing-low|editing-high|crossed-low|crossed-high>`, or `-`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.source = args[1];
                    break;
                }
                case ms::ExpectKind::Motion: {
                    if (!arity(2, 2)) {
                        return std::nullopt;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    if (node == nullptr || (!isSelection(node->kind) && !isTable(node->kind))) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no selection control, table or list '{}'", args[0]));
                        return std::nullopt;
                    }
                    if (args[1] != "settled" && args[1] != "outgoing" && args[1] != "incoming") {
                        report(diagnostics, scriptPath, lineNo, malformedValue, "`expect motion <node> <settled|outgoing|incoming>`");
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    step.expect.count  = args[1] == "settled" ? 0U : args[1] == "outgoing" ? 1U : 2U;
                    break;
                }
                case ms::ExpectKind::Screen:
                case ms::ExpectKind::Layer: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    const bool layer = *kind == ms::ExpectKind::Layer;
                    if (!(layer && args[0] == "-")) {
                        if (!listed(layer ? product.layers : product.screens, args[0])) {
                            report(diagnostics, scriptPath, lineNo, unknownTarget,
                                   std::format("the product has no {} '{}'", layer ? "layer" : "screen", args[0]));
                            return std::nullopt;
                        }
                        step.expect.nodeId = args[0];
                    }
                    break;
                }
                case ms::ExpectKind::Navigation: {
                    if (!arity(1, 1)) {
                        return std::nullopt;
                    }
                    constexpr std::array<std::string_view, 9> refusals{"none",       "not-navigation", "unknown-edge",  "nothing-behind", "running",
                                                                       "bad-product", "beneath-layer",  "unknown-pager", "page-out-of-range"};
                    if (std::ranges::find(refusals, std::string_view{args[0]}) == refusals.end()) {
                        report(diagnostics, scriptPath, lineNo, unknownToken, std::format("'{}' is not a navigation refusal", args[0]));
                        return std::nullopt;
                    }
                    if (args[0] != "none") {
                        step.expect.source = args[0];
                    }
                    break;
                }
                case ms::ExpectKind::Focus:
                case ms::ExpectKind::Engaged: {
                    const bool engaged = *kind == ms::ExpectKind::Engaged;
                    if (!arity(1, 2)) {
                        return std::nullopt;
                    }
                    if (args[0] == "-") {
                        break;
                    }
                    const ScreenNode* node = findNode(nodes, args[0]);
                    if (node == nullptr) {
                        report(diagnostics, scriptPath, lineNo, unknownTarget, std::format("the screen has no node '{}'", args[0]));
                        return std::nullopt;
                    }
                    step.expect.nodeId = args[0];
                    if (engaged) {
                        const auto staged = args.size() == 2 ? parseValue(*node, args[1]) : std::nullopt;
                        if (!staged.has_value()) {
                            report(diagnostics, scriptPath, lineNo, malformedValue, "`expect engaged <node|-> <value>`");
                            return std::nullopt;
                        }
                        step.expect.value = *staged;
                    } else if (args.size() == 2) {
                        const auto stop = parseU32(args[1]);
                        if (!stop) {
                            report(diagnostics, scriptPath, lineNo, malformedValue, "`expect focus <node|-> [part]`");
                            return std::nullopt;
                        }
                        step.expect.count = *stop;
                    }
                    break;
                }
                case ms::ExpectKind::Unspecified:
                    report(diagnostics, scriptPath, lineNo, unknownToken, "empty expect kind");
                    return std::nullopt;
            }
            ++expectCount;
            if (expectCount > ms::maxScenarioExpectations) {
                report(diagnostics, scriptPath, lineNo, boundExceeded,
                       std::format("more than {} expectations", ms::maxScenarioExpectations));
                return std::nullopt;
            }
        } else {
            report(diagnostics, scriptPath, lineNo, unknownToken, std::format("'{}' is not a scenario directive", directive));
            return std::nullopt;
        }

        script.steps.push_back(std::move(step));
        if (script.steps.size() > ms::maxScenarioSteps) {
            report(diagnostics, scriptPath, lineNo, boundExceeded, std::format("more than {} steps", ms::maxScenarioSteps));
            return std::nullopt;
        }
    }

    if (failed()) {
        return std::nullopt;
    }

    // Whole-scenario checks the line loop cannot make.
    if (!sawAdvance) {
        report(diagnostics, scriptPath, lineNo, danglingBatch,
               "the scenario never `advance`s a batch, so it verifies nothing", "Add an `advance` after the events.");
        return std::nullopt;
    }
    if (pendingEvents != 0) {
        report(diagnostics, scriptPath, lineNo, danglingBatch,
               std::format("{} event(s) queued after the last `advance` are never consumed", pendingEvents),
               "End the script with an `advance`.");
        return std::nullopt;
    }

    return script;
}

}  // namespace mdux::tools::scenario
