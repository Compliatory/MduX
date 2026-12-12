// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-09
//
// MduX — mdux.tools.scenario
// Role: Implementation of the scenario baker's recipe model and bake/verify core.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// LLM: Read Scenario.cppm, ADR-020 and recipes/scenario/endoscope-monitor-basics.toml first. Serialization must stay
//      canonical; any byte change in scenario.json requires re-baking generated/scenario or the evidence test fails.

module;

module mdux.tools.scenario;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.scenario;
import mdux.medui.input;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;
import mdux.tools.scenario.script;
import mdux.tools.toml;

namespace mdux::tools::scenario {

namespace json = mdux::evidence::json;
namespace ms   = mdux::medui;

namespace {

// Stable diagnostic codes for this stage. The script parser owns SCN001-SCN008; the baker's own
// are SCN020+.
constexpr std::string_view recipeUnparsed   = "SCN020";
constexpr std::string_view recipeMissing     = "SCN021";
constexpr std::string_view sourceUnreadable  = "SCN022";
constexpr std::string_view screenUnreadable  = "SCN023";
constexpr std::string_view screenMalformed   = "SCN024";
constexpr std::string_view outputUnwritable  = "SCN025";
constexpr std::string_view artifactMissing   = "SCN026";
constexpr std::string_view artifactDiffers   = "SCN027";
constexpr std::string_view internalError     = "SCN028";

void report(std::vector<cli::Diagnostic>& diagnostics, std::string file, std::size_t line,
            std::string_view code, std::string message, std::string fixHint = {}) {
    diagnostics.push_back(cli::Diagnostic{.file     = std::move(file),
                                          .line     = line,
                                          .code     = std::string{code},
                                          .severity = cli::Severity::Error,
                                          .message  = std::move(message),
                                          .fixHint  = std::move(fixHint)});
}

[[nodiscard]] std::string reportPath(const std::filesystem::path& path) { return path.generic_string(); }

[[nodiscard]] std::span<const std::byte> asBytes(const std::string& text) noexcept {
    return std::as_bytes(std::span{text.data(), text.size()});
}

[[nodiscard]] evidence::FileRecord fileRecord(std::string path, std::span<const std::byte> bytes) {
    return evidence::FileRecord{.path = std::move(path), .sha256 = evidence::sha256(bytes)};
}

/// A `CivilTime` as the canonical `{ year, month, ... }` object.
[[nodiscard]] json::Value clockObject(const ms::CivilTime& c) {
    json::Value o = json::Value::emptyObject();
    static_cast<void>(o.set("year", json::Value::integer(c.year)));
    static_cast<void>(o.set("month", json::Value::unsignedInteger(c.month)));
    static_cast<void>(o.set("day", json::Value::unsignedInteger(c.day)));
    static_cast<void>(o.set("hour", json::Value::unsignedInteger(c.hour)));
    static_cast<void>(o.set("minute", json::Value::unsignedInteger(c.minute)));
    static_cast<void>(o.set("second", json::Value::unsignedInteger(c.second)));
    return o;
}

/// A `std::u32string` as a canonical array of code-point integers - a scalar list, never text, so
/// the reader never has to decode UTF-8 out of an evidence artifact.
[[nodiscard]] json::Value scalarArray(const std::u32string& text) {
    json::Value a = json::Value::array({});
    for (const char32_t cp : text) {
        static_cast<void>(a.push(json::Value::unsignedInteger(static_cast<std::uint64_t>(cp))));
    }
    return a;
}

[[nodiscard]] json::Value expectObject(const ScriptExpect& e) {
    json::Value o = json::Value::emptyObject();
    static_cast<void>(o.set("kind", json::Value::string(std::string{ms::toWire(e.kind)})));
    switch (e.kind) {
        case ms::ExpectKind::Clock:
            static_cast<void>(o.set("clock", clockObject(e.clock)));
            break;
        case ms::ExpectKind::Field:
            static_cast<void>(o.set("value", scalarArray(e.fieldValue)));
            if (e.fieldHasCaret) {
                static_cast<void>(o.set("caret", json::Value::unsignedInteger(e.caret)));
            }
            break;
        case ms::ExpectKind::RefusedEdits:
            static_cast<void>(o.set("count", json::Value::unsignedInteger(e.count)));
            break;
        case ms::ExpectKind::Action:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("event", json::Value::string(std::string{ms::toWire(e.event)})));
            static_cast<void>(o.set("requirement", json::Value::string(e.requirement)));
            if (e.mode) {
                static_cast<void>(o.set("mode", json::Value::string(std::string{ms::toWire(*e.mode)})));
            }
            break;
        case ms::ExpectKind::Commit:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));  // empty = nothing confirmed
            static_cast<void>(o.set("value", json::Value::integer(e.value)));
            static_cast<void>(o.set("limit", json::Value::string(e.source)));
            break;
        case ms::ExpectKind::Locale:
            static_cast<void>(o.set("locale", json::Value::string(e.nodeId)));
            break;
        case ms::ExpectKind::Entry:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));  // empty = no entry
            static_cast<void>(o.set("stage", json::Value::string(e.source)));
            break;
        case ms::ExpectKind::Answer:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("answer", json::Value::string(e.source)));  // empty = none
            break;
        case ms::ExpectKind::ButtonSource:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("source", json::Value::string(e.source)));
            break;
        case ms::ExpectKind::Reading:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("value", json::Value::integer(e.value)));
            break;
        case ms::ExpectKind::State:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("index", json::Value::unsignedInteger(e.count)));
            break;
        case ms::ExpectKind::LatchArmed:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));  // empty = disarmed
            break;
        case ms::ExpectKind::FrameStat:
            static_cast<void>(o.set("field", json::Value::string(std::string{ms::toWire(e.statField)})));
            static_cast<void>(o.set("count", json::Value::unsignedInteger(e.count)));
            break;
        case ms::ExpectKind::Overflow:
            static_cast<void>(o.set("value", json::Value::boolean(e.flag)));
            break;
        case ms::ExpectKind::Value:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            if (e.flag) {
                static_cast<void>(o.set("value", json::Value::integer(e.value)));  // absent = unbound
            }
            if (e.upper.has_value()) {
                static_cast<void>(o.set("upper", json::Value::integer(*e.upper)));
            }
            break;
        case ms::ExpectKind::View:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("first", json::Value::unsignedInteger(e.count)));
            static_cast<void>(o.set("open", json::Value::boolean(e.flag)));
            break;
        case ms::ExpectKind::Activations:
        case ms::ExpectKind::Motion:
        case ms::ExpectKind::Dropped:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));
            static_cast<void>(o.set("count", json::Value::unsignedInteger(e.count)));
            break;
        case ms::ExpectKind::Screen:
        case ms::ExpectKind::Layer:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));  // empty = no layer
            break;
        case ms::ExpectKind::Navigation:
            static_cast<void>(o.set("refusal", json::Value::string(e.source)));  // empty = none
            break;
        case ms::ExpectKind::Focus:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));  // empty = none
            static_cast<void>(o.set("part", json::Value::unsignedInteger(e.count)));
            break;
        case ms::ExpectKind::Engaged:
            static_cast<void>(o.set("node", json::Value::string(e.nodeId)));  // empty = none
            static_cast<void>(o.set("value", json::Value::integer(e.value)));
            break;
        case ms::ExpectKind::Unspecified:
            break;
    }
    return o;
}

[[nodiscard]] json::Value stepObject(const ScriptStep& s) {
    json::Value o = json::Value::emptyObject();
    static_cast<void>(o.set("kind", json::Value::string(std::string{ms::toWire(s.kind)})));
    switch (s.kind) {
        case ms::StepKind::Turn:
            static_cast<void>(o.set("pager", json::Value::string(s.stateNode)));
            static_cast<void>(o.set("page", json::Value::unsignedInteger(static_cast<std::uint64_t>(s.bound))));
            break;
        case ms::StepKind::Advance:
            static_cast<void>(o.set("frames", json::Value::unsignedInteger(s.frames)));
            break;
        case ms::StepKind::Pointer: {
            json::Value p = json::Value::emptyObject();
            static_cast<void>(p.set("transition", json::Value::string(std::string{ms::toWire(s.pointer.kind)})));
            if (s.part.empty()) {
                static_cast<void>(p.set("x", json::Value::integer(s.pointer.x)));
                static_cast<void>(p.set("y", json::Value::integer(s.pointer.y)));
            } else {
                static_cast<void>(p.set("node", json::Value::string(s.stateNode)));
                static_cast<void>(p.set("part", json::Value::string(s.part)));
            }
            static_cast<void>(o.set("pointer", std::move(p)));
            break;
        }
        case ms::StepKind::Key: {
            json::Value k = json::Value::emptyObject();
            static_cast<void>(k.set("transition", json::Value::string(std::string{ms::toWire(s.key.kind)})));
            static_cast<void>(k.set("code", json::Value::string(std::string{ms::toWire(s.key.key)})));
            static_cast<void>(o.set("key", std::move(k)));
            break;
        }
        case ms::StepKind::Text:
            static_cast<void>(o.set("scalar", json::Value::unsignedInteger(static_cast<std::uint64_t>(s.text.scalar))));
            break;
        case ms::StepKind::Focus: {
            json::Value fo = json::Value::emptyObject();
            static_cast<void>(fo.set("transition", json::Value::string(std::string{ms::toWire(s.focusKind)})));
            static_cast<void>(fo.set("node", json::Value::string(s.focusNode)));
            static_cast<void>(o.set("focus", std::move(fo)));
            break;
        }
        case ms::StepKind::Expect:
            static_cast<void>(o.set("expect", expectObject(s.expect)));
            break;
        case ms::StepKind::Capture:
            static_cast<void>(o.set("name", json::Value::string(s.capture)));
            break;
        case ms::StepKind::Interaction:
        case ms::StepKind::Quality:
            static_cast<void>(o.set("node", json::Value::string(s.stateNode)));
            static_cast<void>(o.set("state",
                                    json::Value::string(std::string{s.kind == ms::StepKind::Interaction
                                                                        ? ms::name(static_cast<ms::InteractionState>(s.stateValue))
                                                                        : ms::name(static_cast<ms::DataQuality>(s.stateValue))})));
            break;
        case ms::StepKind::Bind:
            static_cast<void>(o.set("node", json::Value::string(s.stateNode)));
            if (s.hasBound) {
                static_cast<void>(o.set("value", json::Value::integer(s.bound)));  // absent = unbound
            }
            if (s.boundUpper.has_value()) {
                static_cast<void>(o.set("upper", json::Value::integer(*s.boundUpper)));
            }
            break;
        case ms::StepKind::Wait:
            static_cast<void>(o.set("milliseconds", json::Value::unsignedInteger(s.waitMs)));
            break;
        case ms::StepKind::Rotary:
            static_cast<void>(o.set("turn", json::Value::string(std::string{ms::toWire(s.rotary.kind)})));
            static_cast<void>(o.set("detents", json::Value::integer(s.rotary.detents)));
            break;
        case ms::StepKind::Motion:
            static_cast<void>(o.set("reduced", json::Value::boolean(s.stateValue != 0)));
            break;
        case ms::StepKind::Locale:
            static_cast<void>(o.set("locale", json::Value::string(s.stateNode)));
            static_cast<void>(o.set("index", json::Value::unsignedInteger(s.stateValue)));
            break;
    }
    return o;
}

}  // namespace

// ---------------------------------------------------------------------------
// readFile / parseRecipe
// ---------------------------------------------------------------------------

std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary | std::ios::ate};
    if (!file) {
        return std::nullopt;
    }
    const std::streamoff size = file.tellg();
    if (size < 0 || !file.seekg(0)) {
        return std::nullopt;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (size > 0) {
        file.read(reinterpret_cast<char*>(bytes.data()), size);
        if (!file) {
            return std::nullopt;
        }
    }
    return bytes;
}

std::optional<Recipe> parseRecipe(std::string_view text, std::string_view recipePath,
                                  std::vector<cli::Diagnostic>& diagnostics) {
    toml::Document document{};
    try {
        document = toml::parse(text);
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeUnparsed, error.what(),
               "See tools/scenario/Scenario.cppm for the recipe format.");
        return std::nullopt;
    }

    const toml::Table* package = document.table("package");
    if (package == nullptr) {
        report(diagnostics, std::string{recipePath}, 0, recipeMissing, "recipe has no [package] table",
               "Add [package] with id, source and screen keys.");
        return std::nullopt;
    }

    Recipe recipe;
    try {
        recipe.id     = package->require("id").asString();
        recipe.source = package->require("source").asString();
        if (const auto* product = package->find("product"); product != nullptr) {
            recipe.product = product->asString();
        } else {
            recipe.screen = package->require("screen").asString();
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissing, error.what(),
               "[package] needs id, source and screen keys, all strings.");
        return std::nullopt;
    }
    return recipe;
}

// ---------------------------------------------------------------------------
// readScreenNodes
// ---------------------------------------------------------------------------

std::optional<std::vector<ScreenNode>> readScreenNodes(const std::filesystem::path& packagePath,
                                                       std::vector<cli::Diagnostic>& diagnostics) {
    auto bytes = readFile(packagePath);
    if (!bytes.has_value()) {
        report(diagnostics, reportPath(packagePath), 0, screenUnreadable, "cannot read the screen package",
               "Run `cmake --build <dir> --target mdux-bake-update` to stage the screen it names.");
        return std::nullopt;
    }
    const std::string_view textView{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    auto parsed = json::parse(textView);
    if (!parsed.has_value()) {
        report(diagnostics, reportPath(packagePath), 0, screenMalformed,
               std::string{"the screen package is not canonical JSON: "} + std::string{json::describe(parsed.error().code)});
        return std::nullopt;
    }

    const json::Value* nodes = parsed->find("nodes");
    if (nodes == nullptr || nodes->kind() != json::Value::Kind::Array) {
        report(diagnostics, reportPath(packagePath), 0, screenMalformed, "the screen package has no `nodes` array");
        return std::nullopt;
    }

    std::vector<ScreenNode> out;
    for (const json::Value& node : nodes->elements()) {
        const json::Value* id     = node.find("id");
        const json::Value* kind   = node.find("kind");
        const json::Value* bounds = node.find("bounds");
        if (id == nullptr || kind == nullptr || bounds == nullptr) {
            report(diagnostics, reportPath(packagePath), 0, screenMalformed, "a screen node is missing id, kind or bounds");
            return std::nullopt;
        }
        const auto idStr   = id->asString();
        const auto kindStr = kind->asString();
        const json::Value* x = bounds->find("x");
        const json::Value* y = bounds->find("y");
        const json::Value* w = bounds->find("width");
        const json::Value* h = bounds->find("height");
        if (!idStr.has_value() || !kindStr.has_value() || x == nullptr || y == nullptr || w == nullptr || h == nullptr) {
            report(diagnostics, reportPath(packagePath), 0, screenMalformed, "a screen node's fields are malformed");
            return std::nullopt;
        }
        const auto xi = x->asInt();
        const auto yi = y->asInt();
        const auto wi = w->asInt();
        const auto hi = h->asInt();
        if (!xi || !yi || !wi || !hi) {
            report(diagnostics, reportPath(packagePath), 0, screenMalformed, "a screen node's bounds are not integers");
            return std::nullopt;
        }
        ScreenNode read{.id      = std::string{*idStr},
                        .kind    = std::string{*kindStr},
                        .centreX = static_cast<mdux::core::Px>(*xi + *wi / 2),
                        .centreY = static_cast<mdux::core::Px>(*yi + *hi / 2)};
        if (const json::Value* spec = node.find("spec"); spec != nullptr) {
            const auto integer = [&](std::string_view name) {
                const json::Value* found = spec->find(name);
                return found != nullptr ? found->asInt().value_or(0) : std::int64_t{0};
            };
            if (const json::Value* keys = spec->find("keys"); keys != nullptr && keys->kind() == json::Value::Kind::Array) {
                read.entries = static_cast<std::uint32_t>(keys->elements().size());
            }
            // A `RegionSelector`'s parts and values are its regions, by index (#549).
            if (const json::Value* regions = spec->find("regions"); regions != nullptr && regions->kind() == json::Value::Kind::Array) {
                read.entries = static_cast<std::uint32_t>(regions->elements().size());
            }
            // A `Wizard` has a step per title (#535).
            if (const json::Value* steps = spec->find("stepKeys"); steps != nullptr && steps->kind() == json::Value::Kind::Array) {
                read.entries = static_cast<std::uint32_t>(steps->elements().size());
            }
            // A `Tabs` has a tab per title, a `Pager` the pages it declares (#532).
            if (const json::Value* tabs = spec->find("tabKeys"); tabs != nullptr && tabs->kind() == json::Value::Kind::Array) {
                read.entries = static_cast<std::uint32_t>(tabs->elements().size());
            }
            if (read.kind == "Pager") {
                read.entries = static_cast<std::uint32_t>(integer("pages"));
            }
            // A menu's parts are its items (#534); its pages are items over the rows it shows at once.
            if (const json::Value* items = spec->find("itemKeys"); items != nullptr && items->kind() == json::Value::Kind::Array) {
                read.entries = static_cast<std::uint32_t>(items->elements().size());
            }
            // A notice is bound by its index into the closed list (#536).
            if (const json::Value* messages = spec->find("messageKeys");
                read.kind == "Toast" && messages != nullptr && messages->kind() == json::Value::Kind::Array) {
                read.entries = static_cast<std::uint32_t>(messages->elements().size());
            }
            // A slide (#540) is pressed on its thumb, which is not at its node's centre.
            if (const json::Value* mode = spec->find("mode"); read.kind == "ConfirmAction" && mode != nullptr && mode->asString() == "SlideToConfirm") {
                const ms::NodeRect thumb = ms::confirmThumb({.x      = static_cast<std::int32_t>(*xi),
                                                             .y      = static_cast<std::int32_t>(*yi),
                                                             .width  = static_cast<std::int32_t>(*wi),
                                                             .height = static_cast<std::int32_t>(*hi)},
                                                            0);
                read.centreX = static_cast<mdux::core::Px>(thumb.x + thumb.width / 2);
                read.centreY = static_cast<mdux::core::Px>(thumb.y + thumb.height / 2);
                read.entries = 1;  // it has the parts `middle` and `end`
            }
            // A slide to unlock (#548) has the parts `middle` and `end` along its track.
            if (const json::Value* unlock = spec->find("unlock"); read.kind == "ScreenLock" && unlock != nullptr && unlock->asString() == "SlideToUnlock") {
                read.entries = 1;
            }
            // A dialog's parts are its answers (#533).
            if (const json::Value* buttons = spec->find("buttons"); buttons != nullptr) {
                const auto written = buttons->asString();
                const auto set     = written.has_value() ? ms::dialogButtonsFromWire(*written) : std::nullopt;
                read.entries       = static_cast<std::uint32_t>(set.has_value() ? ms::dialogAnswers(*set) : 0U);
            }
            // A keyboard's keys differ between locales: a position every one of them has may be pressed.
            if (const json::Value* locales = spec->find("locales"); locales != nullptr && locales->kind() == json::Value::Kind::Array) {
                std::optional<std::size_t> fewest;
                for (const json::Value& locale : locales->elements()) {
                    std::size_t count = 0;
                    if (const json::Value* rows = locale.find("rows"); rows != nullptr && rows->kind() == json::Value::Kind::Array) {
                        for (const json::Value& row : rows->elements()) {
                            count += row.kind() == json::Value::Kind::Array ? row.elements().size() : 0;
                        }
                    }
                    fewest = fewest.has_value() ? std::min(*fewest, count) : count;
                }
                read.entries = static_cast<std::uint32_t>(fewest.value_or(0));
            }
            read.maxSelected = static_cast<std::uint32_t>(std::max<std::int64_t>(integer("maxSelected"), 1));
            read.minimum     = integer("minimum");
            read.maximum     = integer("maximum");
            read.step        = integer("step");
            // A quantity input (#541) holds a value in its hard range, and has the parts `confirm` and `cancel`.
            if (read.kind == "QuantityInput") {
                const auto limit = [&](const char* name) {
                    const json::Value* found = spec->find(name);
                    return found != nullptr && found->asInt().has_value() ? *found->asInt() : std::int64_t{0};
                };
                read.minimum = limit("hardMin");
                read.maximum = limit("hardMax");
                read.step    = 1;
            }
            // A date control (#489) holds a date as YYYYMMDD within its range, or a time as HHMM on its minute grid.
            if (ms::dateTimeKindFromWire(read.kind).has_value()) {
                read.minimum = integer("minDate");
                read.maximum = integer("maxDate");
                read.step    = integer("stepMinutes");
            }
            // A `Menu` (#534) holds the page shown, from zero.
            if (read.kind == "Menu") {
                const std::int64_t rows = std::max<std::int64_t>(integer("rows"), 1);
                read.maximum            = (static_cast<std::int64_t>(read.entries) + rows - 1) / rows - 1;
            }
            // A duration display (#545) holds milliseconds, up to what its format can write. Elapsed time is truncated
            // to the second, so the largest second keeps its milliseconds; a `Countdown` rounds up and has none.
            if (const auto duration = ms::durationKindFromWire(read.kind); duration.has_value()) {
                const json::Value* written = spec->find("format");
                const auto         name    = written == nullptr ? std::string_view{} : written->asString().value_or(std::string_view{});
                const auto         format  = ms::durationFormatFromWire(name);
                read.minimum               = 0;
                const std::int64_t part    = *duration == ms::DurationKind::Countdown ? 0 : 999;
                read.maximum               = format.has_value() ? ms::maxDurationSeconds(*format) * 1000 + part : 0;
            }
            // A `Table` or `List` holds a row count, bounded by its `maxRows` (#492).
            if (const std::int64_t rows = integer("maxRows"); rows > 0) {
                read.entries = static_cast<std::uint32_t>(rows);
            }
        }
        out.push_back(std::move(read));
    }
    return out;
}

// ---------------------------------------------------------------------------
// renderScenarioJson
// ---------------------------------------------------------------------------

mdux::core::Result<std::string, json::Error> renderScenarioJson(const Script& script) {
    json::Value root = json::Value::emptyObject();
    static_cast<void>(root.set("schemaVersion", json::Value::unsignedInteger(ms::currentScenarioSchemaVersion)));
    static_cast<void>(root.set("kind", json::Value::string("scenario")));
    static_cast<void>(root.set("id", json::Value::string(script.id)));
    static_cast<void>(root.set("screenId", json::Value::string(script.screenId)));
    if (!script.productId.empty()) {
        static_cast<void>(root.set("productId", json::Value::string(script.productId)));
    }
    static_cast<void>(root.set("pinnedClock", clockObject(script.clock)));

    json::Value seed = json::Value::emptyObject();
    static_cast<void>(seed.set("beatPeriod", json::Value::unsignedInteger(script.sampleSeed.beatPeriod)));
    static_cast<void>(seed.set("warmupFrames", json::Value::unsignedInteger(script.sampleSeed.warmupFrames)));
    static_cast<void>(root.set("sampleSeed", std::move(seed)));

    json::Value reqs = json::Value::array({});
    for (const std::string& r : script.requirements) {
        static_cast<void>(reqs.push(json::Value::string(r)));
    }
    static_cast<void>(root.set("requirements", std::move(reqs)));

    json::Value caps = json::Value::array({});
    for (const std::string& c : script.captureNames) {
        static_cast<void>(caps.push(json::Value::string(c)));
    }
    static_cast<void>(root.set("captureNames", std::move(caps)));

    json::Value steps = json::Value::array({});
    for (const ScriptStep& s : script.steps) {
        static_cast<void>(steps.push(stepObject(s)));
    }
    static_cast<void>(root.set("steps", std::move(steps)));

    return json::write(root);
}

// ---------------------------------------------------------------------------
// readScenarioDoc
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] std::optional<ms::CivilTime> clockFrom(const json::Value& o) {
    const auto y  = o.find("year");
    const auto mo = o.find("month");
    const auto d  = o.find("day");
    const auto h  = o.find("hour");
    const auto mi = o.find("minute");
    const auto s  = o.find("second");
    if (y == nullptr || mo == nullptr || d == nullptr || h == nullptr || mi == nullptr || s == nullptr) {
        return std::nullopt;
    }
    const auto yi = y->asInt();
    const auto moi = mo->asUInt();
    const auto di = d->asUInt();
    const auto hi = h->asUInt();
    const auto mii = mi->asUInt();
    const auto si = s->asUInt();
    if (!yi || !moi || !di || !hi || !mii || !si) {
        return std::nullopt;
    }
    return ms::CivilTime{.year   = static_cast<std::int32_t>(*yi),
                         .month  = static_cast<std::uint8_t>(*moi),
                         .day    = static_cast<std::uint8_t>(*di),
                         .hour   = static_cast<std::uint8_t>(*hi),
                         .minute = static_cast<std::uint8_t>(*mii),
                         .second = static_cast<std::uint8_t>(*si)};
}

}  // namespace

std::optional<Script> readScenarioDoc(std::span<const std::byte> scenarioJson, std::string_view scenarioPath,
                                      std::vector<cli::Diagnostic>& diagnostics) {
    const std::string_view textView{reinterpret_cast<const char*>(scenarioJson.data()), scenarioJson.size()};
    auto parsed = json::parse(textView);
    if (!parsed.has_value()) {
        report(diagnostics, std::string{scenarioPath}, 0, screenMalformed,
               std::string{"scenario.json is not canonical JSON: "} + std::string{json::describe(parsed.error().code)});
        return std::nullopt;
    }
    const json::Value& root = *parsed;

    const auto badShape = [&](std::string what) {
        report(diagnostics, std::string{scenarioPath}, 0, screenMalformed, "scenario.json is malformed: " + std::move(what));
        return std::nullopt;
    };

    Script script;
    const auto* schemaVersion = root.find("schemaVersion");
    const auto* id            = root.find("id");
    const auto* screenId      = root.find("screenId");
    const auto* clock         = root.find("pinnedClock");
    const auto* seed          = root.find("sampleSeed");
    const auto* reqs          = root.find("requirements");
    const auto* caps          = root.find("captureNames");
    const auto* steps         = root.find("steps");
    if (schemaVersion == nullptr || id == nullptr || screenId == nullptr || clock == nullptr || seed == nullptr
        || reqs == nullptr || caps == nullptr || steps == nullptr) {
        return badShape("a top-level member is missing");
    }
    if (reqs->kind() != json::Value::Kind::Array || caps->kind() != json::Value::Kind::Array
        || steps->kind() != json::Value::Kind::Array) {
        return badShape("requirements, captureNames and steps must be arrays");
    }
    const auto sv = schemaVersion->asUInt();
    if (!sv) {
        return badShape("schemaVersion is not an integer");
    }
    if (*sv != ms::currentScenarioSchemaVersion) {
        return badShape(std::format("schemaVersion {} is not the one this build implements ({})", *sv,
                                    ms::currentScenarioSchemaVersion));
    }
    script.version = static_cast<std::uint32_t>(*sv);
    if (const auto s = id->asString(); s) {
        script.id = std::string{*s};
    } else {
        return badShape("id is not a string");
    }
    if (const auto s = screenId->asString(); s) {
        script.screenId = std::string{*s};
    } else {
        return badShape("screenId is not a string");
    }
    if (const auto* productId = root.find("productId"); productId != nullptr) {
        const auto s = productId->asString();
        if (!s) {
            return badShape("productId is not a string");
        }
        script.productId = std::string{*s};
    }
    if (auto c = clockFrom(*clock); c) {
        script.clock = *c;
    } else {
        return badShape("pinnedClock is malformed");
    }
    if (const auto* bp = seed->find("beatPeriod"); bp != nullptr) {
        script.sampleSeed.beatPeriod = static_cast<std::uint32_t>(bp->asUInt().value_or(60));
    }
    if (const auto* wf = seed->find("warmupFrames"); wf != nullptr) {
        script.sampleSeed.warmupFrames = static_cast<std::uint32_t>(wf->asUInt().value_or(0));
    }
    for (const json::Value& r : reqs->elements()) {
        if (const auto s = r.asString(); s) {
            script.requirements.emplace_back(*s);
        }
    }
    for (const json::Value& c : caps->elements()) {
        if (const auto s = c.asString(); s) {
            script.captureNames.emplace_back(*s);
        }
    }

    for (const json::Value& stepValue : steps->elements()) {
        const auto* kindV = stepValue.find("kind");
        if (kindV == nullptr || !kindV->asString().has_value()) {
            return badShape("a step has no kind");
        }
        const auto kind = ms::stepKindFromWire(*kindV->asString());
        if (!kind) {
            return badShape("a step has an unknown kind");
        }
        ScriptStep step;
        step.kind = *kind;
        switch (*kind) {
            case ms::StepKind::Advance: {
                const auto* fr = stepValue.find("frames");
                step.frames    = fr != nullptr ? static_cast<std::uint32_t>(fr->asUInt().value_or(1)) : 1;
                break;
            }
            case ms::StepKind::Pointer: {
                const auto* p = stepValue.find("pointer");
                if (p == nullptr) {
                    return badShape("a pointer step has no pointer object");
                }
                const auto trans = p->find("transition");
                const auto x     = p->find("x");
                const auto y     = p->find("y");
                const auto node  = p->find("node");
                const auto part  = p->find("part");
                const bool byPart = node != nullptr && part != nullptr && node->asString() && part->asString();
                if (trans == nullptr || !trans->asString() || (!byPart && (x == nullptr || y == nullptr))) {
                    return badShape("a pointer step is malformed");
                }
                const auto pk = ms::pointerKindFromWire(*trans->asString());
                if (!pk) {
                    return badShape("a pointer step has an unknown transition");
                }
                step.pointer.kind = *pk;
                if (byPart) {
                    step.stateNode = std::string{*node->asString()};
                    step.part      = std::string{*part->asString()};
                } else {
                    step.pointer.x = static_cast<mdux::core::Px>(x->asInt().value_or(0));
                    step.pointer.y = static_cast<mdux::core::Px>(y->asInt().value_or(0));
                }
                break;
            }
            case ms::StepKind::Key: {
                const auto* k = stepValue.find("key");
                if (k == nullptr) {
                    return badShape("a key step has no key object");
                }
                const auto trans = k->find("transition");
                const auto code  = k->find("code");
                if (trans == nullptr || !trans->asString() || code == nullptr || !code->asString()) {
                    return badShape("a key step is malformed");
                }
                const auto kk = ms::keyKindFromWire(*trans->asString());
                const auto kc = ms::keyCodeFromWire(*code->asString());
                if (!kk || !kc) {
                    return badShape("a key step has an unknown transition or code");
                }
                step.key.kind = *kk;
                step.key.key  = *kc;
                break;
            }
            case ms::StepKind::Text: {
                const auto* sc = stepValue.find("scalar");
                if (sc == nullptr || !sc->asUInt()) {
                    return badShape("a text step has no scalar");
                }
                step.text.scalar = static_cast<char32_t>(*sc->asUInt());
                break;
            }
            case ms::StepKind::Focus: {
                const auto* fo = stepValue.find("focus");
                if (fo == nullptr) {
                    return badShape("a focus step has no focus object");
                }
                const auto trans = fo->find("transition");
                const auto node  = fo->find("node");
                if (trans == nullptr || !trans->asString() || node == nullptr || !node->asString()) {
                    return badShape("a focus step is malformed");
                }
                const auto fk = ms::focusKindFromWire(*trans->asString());
                if (!fk) {
                    return badShape("a focus step has an unknown transition");
                }
                step.focusKind      = *fk;
                
                step.focusNode      = std::string{*node->asString()};
                break;
            }
            case ms::StepKind::Expect: {
                const auto* ex = stepValue.find("expect");
                if (ex == nullptr) {
                    return badShape("an expect step has no expect object");
                }
                const auto kindStr = ex->find("kind");
                if (kindStr == nullptr || !kindStr->asString()) {
                    return badShape("an expect step has no kind");
                }
                const auto ek = ms::expectKindFromWire(*kindStr->asString());
                if (!ek) {
                    return badShape("an expect step has an unknown kind");
                }
                step.expect.kind = *ek;

                // Strict operand extraction. `readScenarioDoc` reads MduX's own byte-verified
                // `scenario.json`, so an operand that is absent when the kind needs it, or present
                // with the wrong JSON type, means the bytes are corrupt - defaulting it would
                // silently change the obligation being verified.
                const auto reqStr = [&](const char* key) -> std::optional<std::string> {
                    const auto* v = ex->find(key);
                    if (v == nullptr) {
                        return std::nullopt;
                    }
                    const auto s = v->asString();
                    return s ? std::optional<std::string>{std::string{*s}} : std::nullopt;
                };
                const auto reqUInt = [&](const char* key) -> std::optional<std::uint64_t> {
                    const auto* v = ex->find(key);
                    if (v == nullptr) {
                        return std::nullopt;
                    }
                    const auto n = v->asUInt();
                    return n ? std::optional<std::uint64_t>{*n} : std::nullopt;
                };
                const auto reqInt = [&](const char* key) -> std::optional<std::int64_t> {
                    const auto* v = ex->find(key);
                    if (v == nullptr) {
                        return std::nullopt;
                    }
                    const auto n = v->asInt();
                    return n ? std::optional<std::int64_t>{*n} : std::nullopt;
                };

                switch (*ek) {
                    case ms::ExpectKind::Clock: {
                        const auto* c  = ex->find("clock");
                        auto        cv = c != nullptr ? clockFrom(*c) : std::nullopt;
                        if (!cv) {
                            return badShape("a clock expectation carries no valid clock");
                        }
                        step.expect.clock = *cv;
                        break;
                    }
                    case ms::ExpectKind::Field: {
                        const auto* v = ex->find("value");
                        if (v == nullptr || v->kind() != json::Value::Kind::Array) {
                            return badShape("a field expectation needs a value array");
                        }
                        for (const json::Value& cp : v->elements()) {
                            const auto scalar = cp.asUInt();
                            if (!scalar) {
                                return badShape("a field expectation value has a non-integer code point");
                            }
                            step.expect.fieldValue.push_back(static_cast<char32_t>(*scalar));
                        }
                        if (const auto* c = ex->find("caret"); c != nullptr) {
                            const auto caret = c->asUInt();
                            if (!caret) {
                                return badShape("a field expectation caret is not an integer");
                            }
                            step.expect.fieldHasCaret = true;
                            step.expect.caret         = static_cast<std::uint32_t>(*caret);
                        }
                        break;
                    }
                    case ms::ExpectKind::RefusedEdits: {
                        const auto count = reqUInt("count");
                        if (!count) {
                            return badShape("a refused expectation needs an integer count");
                        }
                        step.expect.count = static_cast<std::uint32_t>(*count);
                        break;
                    }
                    case ms::ExpectKind::Action: {
                        const auto node  = reqStr("node");
                        const auto event = reqStr("event");
                        const auto req   = reqStr("requirement");
                        if (!node || !event || !req) {
                            return badShape("an action expectation needs node, event and requirement strings");
                        }
                        const auto sysEvent = ms::systemEventFromWire(*event);
                        if (!sysEvent) {
                            return badShape("an action expectation names an unknown SystemEvent");
                        }
                        step.expect.nodeId      = *node;
                        step.expect.event       = *sysEvent;
                        step.expect.requirement = *req;
                        if (ex->find("mode") != nullptr) {
                            const auto mode  = reqStr("mode");
                            step.expect.mode = mode ? ms::confirmModeFromWire(*mode) : std::nullopt;
                            if (!step.expect.mode) {
                                return badShape("an action expectation names an unknown confirm mode");
                            }
                        }
                        break;
                    }
                    case ms::ExpectKind::Answer: {
                        const auto node   = reqStr("node");
                        const auto answer = reqStr("answer");
                        if (!node || !answer) {
                            return badShape("an answer expectation needs node and answer strings");
                        }
                        step.expect.nodeId = *node;
                        step.expect.source = *answer;
                        break;
                    }
                    case ms::ExpectKind::ButtonSource: {
                        const auto node   = reqStr("node");
                        const auto source = reqStr("source");
                        if (!node || !source) {
                            return badShape("a button expectation needs node and source strings");
                        }
                        step.expect.nodeId = *node;
                        step.expect.source = *source;
                        break;
                    }
                    case ms::ExpectKind::Reading: {
                        const auto node  = reqStr("node");
                        const auto value = reqInt("value");
                        if (!node || !value) {
                            return badShape("a reading expectation needs a node string and an integer value");
                        }
                        step.expect.nodeId = *node;
                        step.expect.value  = *value;
                        break;
                    }
                    case ms::ExpectKind::State: {
                        const auto node  = reqStr("node");
                        const auto index = reqUInt("index");
                        if (!node || !index) {
                            return badShape("a state expectation needs a node string and an integer index");
                        }
                        step.expect.nodeId = *node;
                        step.expect.count  = static_cast<std::uint32_t>(*index);
                        break;
                    }
                    case ms::ExpectKind::LatchArmed: {
                        const auto node = reqStr("node");  // empty string = disarmed
                        if (!node) {
                            return badShape("a latch expectation needs a node string");
                        }
                        step.expect.nodeId = *node;
                        break;
                    }
                    case ms::ExpectKind::FrameStat: {
                        const auto field = reqStr("field");
                        const auto count = reqUInt("count");
                        if (!field || !count) {
                            return badShape("a frame expectation needs a field string and an integer count");
                        }
                        const auto statField = ms::frameStatFieldFromWire(*field);
                        if (!statField) {
                            return badShape("a frame expectation names an unknown FrameStats field");
                        }
                        step.expect.statField = *statField;
                        step.expect.count     = static_cast<std::uint32_t>(*count);
                        break;
                    }
                    case ms::ExpectKind::Overflow: {
                        const auto* v = ex->find("value");
                        if (v == nullptr) {
                            return badShape("an overflow expectation needs a boolean value");
                        }
                        const auto flag = v->asBool();
                        if (!flag) {
                            return badShape("an overflow expectation value is not a boolean");
                        }
                        step.expect.flag = *flag;
                        break;
                    }
                    case ms::ExpectKind::Value: {
                        const auto node = reqStr("node");
                        if (!node) {
                            return badShape("a value expectation needs a node string");
                        }
                        step.expect.nodeId = *node;
                        if (ex->find("value") != nullptr) {
                            const auto value = reqInt("value");
                            if (!value) {
                                return badShape("a value expectation's value is not an integer");
                            }
                            step.expect.flag  = true;
                            step.expect.value = *value;
                        }
                        if (ex->find("upper") != nullptr) {
                            const auto upper = reqInt("upper");
                            if (!upper || !step.expect.flag) {
                                return badShape("a value expectation's upper value is an integer beside a value");
                            }
                            step.expect.upper = *upper;
                        }
                        break;
                    }
                    case ms::ExpectKind::View: {
                        const auto  node  = reqStr("node");
                        const auto  first = reqUInt("first");
                        const auto* open  = ex->find("open");
                        if (!node || !first || open == nullptr || !open->asBool()) {
                            return badShape("a view expectation needs a node, a first option and an open flag");
                        }
                        step.expect.nodeId = *node;
                        step.expect.count  = static_cast<std::uint32_t>(*first);
                        step.expect.flag   = *open->asBool();
                        break;
                    }
                    case ms::ExpectKind::Commit: {
                        const auto  node  = reqStr("node");
                        const auto  limit = reqStr("limit");
                        const auto* value = ex->find("value");
                        if (!node || !limit || value == nullptr || !value->asInt().has_value()) {
                            return badShape("a commit expectation needs a node, a value and a limit verdict");
                        }
                        step.expect.nodeId = *node;
                        step.expect.value  = *value->asInt();
                        step.expect.source = *limit;
                        break;
                    }
                    case ms::ExpectKind::Locale: {
                        const auto tag = reqStr("locale");
                        if (!tag || tag->empty()) {
                            return badShape("a locale expectation needs the locale's tag");
                        }
                        step.expect.nodeId = *tag;
                        break;
                    }
                    case ms::ExpectKind::Entry: {
                        const auto node  = reqStr("node");
                        const auto stage = reqStr("stage");
                        if (!node || !stage) {
                            return badShape("an entry expectation needs a node and a stage");
                        }
                        step.expect.nodeId = *node;
                        step.expect.source = *stage;
                        break;
                    }
                    case ms::ExpectKind::Motion:
                    case ms::ExpectKind::Dropped:
                    case ms::ExpectKind::Activations: {
                        const auto node  = reqStr("node");
                        const auto count = reqUInt("count");
                        if (!node || !count) {
                            return badShape("an activations expectation needs a node and a count");
                        }
                        step.expect.nodeId = *node;
                        step.expect.count  = static_cast<std::uint32_t>(*count);
                        break;
                    }
                    case ms::ExpectKind::Screen:
                    case ms::ExpectKind::Layer: {
                        const auto node = reqStr("node");
                        if (!node) {
                            return badShape("a screen or layer expectation needs a node string");
                        }
                        step.expect.nodeId = *node;
                        break;
                    }
                    case ms::ExpectKind::Navigation: {
                        const auto refusal = reqStr("refusal");
                        if (!refusal) {
                            return badShape("a navigation expectation needs a refusal string");
                        }
                        step.expect.source = *refusal;
                        break;
                    }
                    case ms::ExpectKind::Focus: {
                        const auto node = reqStr("node");
                        const auto part = reqUInt("part");
                        if (!node || !part) {
                            return badShape("a focus expectation needs a node string and a part");
                        }
                        step.expect.nodeId = *node;
                        step.expect.count  = static_cast<std::uint32_t>(*part);
                        break;
                    }
                    case ms::ExpectKind::Engaged: {
                        const auto  node  = reqStr("node");
                        const auto* value = ex->find("value");
                        if (!node || value == nullptr || !value->asInt()) {
                            return badShape("an engaged expectation needs a node string and a value");
                        }
                        step.expect.nodeId = *node;
                        step.expect.value  = *value->asInt();
                        break;
                    }
                    case ms::ExpectKind::Unspecified:
                        return badShape("an expect step has no kind");
                }
                break;
            }
            case ms::StepKind::Bind: {
                const auto* node = stepValue.find("node");
                if (node == nullptr || !node->asString()) {
                    return badShape("a bind step needs a node");
                }
                step.stateNode = std::string{*node->asString()};
                if (const auto* value = stepValue.find("value"); value != nullptr) {
                    if (!value->asInt()) {
                        return badShape("a bind step's value is not an integer");
                    }
                    step.hasBound = true;
                    step.bound    = *value->asInt();
                }
                if (const auto* upper = stepValue.find("upper"); upper != nullptr) {
                    if (!upper->asInt() || !step.hasBound) {
                        return badShape("a bind step's upper value is an integer beside a value");
                    }
                    step.boundUpper = *upper->asInt();
                }
                break;
            }
            case ms::StepKind::Locale: {
                const auto* tag   = stepValue.find("locale");
                const auto* index = stepValue.find("index");
                if (tag == nullptr || !tag->asString() || tag->asString()->empty() || index == nullptr || !index->asUInt() || *index->asUInt() >= ms::maxScenarioLocales) {
                    return badShape("a locale step needs a tag and its position in the screen's approved list");
                }
                step.stateNode  = std::string{*tag->asString()};
                step.stateValue = static_cast<std::uint8_t>(*index->asUInt());
                break;
            }
            case ms::StepKind::Motion: {
                const auto* reduced = stepValue.find("reduced");
                if (reduced == nullptr || !reduced->asBool()) {
                    return badShape("a motion step needs the reduced flag");
                }
                step.stateValue = *reduced->asBool() ? 1 : 0;
                break;
            }
            case ms::StepKind::Turn: {
                const auto* pager = stepValue.find("pager");
                const auto* page  = stepValue.find("page");
                if (pager == nullptr || !pager->asString() || page == nullptr || !page->asUInt()) {
                    return badShape("a turn step needs a pager and a page");
                }
                step.stateNode = std::string{*pager->asString()};
                step.bound     = static_cast<std::int64_t>(*page->asUInt());
                break;
            }
            case ms::StepKind::Rotary: {
                const auto* turn    = stepValue.find("turn");
                const auto* detents = stepValue.find("detents");
                const auto  turned  = turn == nullptr || !turn->asString() ? std::nullopt : ms::rotaryKindFromWire(*turn->asString());
                // The script's own bounds, checked before narrowing so a figure out of range is never wrapped.
                const auto count = detents == nullptr ? decltype(detents->asInt()){} : detents->asInt();
                if (!turned || detents == nullptr || !count || *count == 0 || *count < -100 || *count > 100) {
                    return badShape("a rotary step needs a turn and a detent count from -100 to 100, not 0");
                }
                step.rotary = {.kind = *turned, .detents = static_cast<std::int32_t>(*count)};
                break;
            }
            case ms::StepKind::Wait: {
                const auto* wait = stepValue.find("milliseconds");
                if (wait == nullptr || !wait->asUInt()) {
                    return badShape("a wait step needs milliseconds");
                }
                step.waitMs = static_cast<std::uint32_t>(*wait->asUInt());
                break;
            }
            case ms::StepKind::Capture: {
                const auto* name = stepValue.find("name");
                if (name == nullptr || !name->asString()) {
                    return badShape("a capture step has no name");
                }
                step.capture = std::string{*name->asString()};
                break;
            }
            case ms::StepKind::Interaction:
            case ms::StepKind::Quality: {
                const auto* node  = stepValue.find("node");
                const auto* state = stepValue.find("state");
                if (node == nullptr || !node->asString() || state == nullptr || !state->asString()) {
                    return badShape("a state step is malformed");
                }
                const bool        interaction = *kind == ms::StepKind::Interaction;
                const std::size_t members     = interaction ? ms::interactionStateCount : ms::dataQualityCount;
                std::size_t       member      = 0;
                while (member < members
                       && std::string_view{*state->asString()}
                              != (interaction ? ms::name(static_cast<ms::InteractionState>(member)) : ms::name(static_cast<ms::DataQuality>(member)))) {
                    ++member;
                }
                if (member == members) {
                    return badShape("a state step names a state outside its closed set");
                }
                step.stateNode  = std::string{*node->asString()};
                step.stateValue = static_cast<std::uint8_t>(member);
                break;
            }
        }
        script.steps.push_back(std::move(step));
    }

    return script;
}

// ---------------------------------------------------------------------------
// run()
// ---------------------------------------------------------------------------

std::optional<BakeOutputs> run(const Recipe& recipe, std::string_view recipePath,
                               std::span<const std::byte> recipeBytes, const std::filesystem::path& root,
                               std::vector<cli::Diagnostic>& diagnostics) {
    const std::filesystem::path scriptFile = root / recipe.source;
    auto scriptBytes = readFile(scriptFile);
    if (!scriptBytes.has_value()) {
        report(diagnostics, recipe.source, 0, sourceUnreadable, "cannot read the .scenario source",
               "Check the recipe's `source` path.");
        return std::nullopt;
    }

    // The screens the script is checked against: the one it names, or every screen of its product.
    std::vector<ScreenNode>           nodes;
    std::vector<evidence::FileRecord> inputs{fileRecord(recipe.source, *scriptBytes)};
    ProductNames                      names;
    std::string                       start = recipe.screen;

    // The locales the script's screen approves, in its order: what a `locale` step names (#557).
    std::vector<std::string> locales;
    const auto readPackage = [&](const std::string& relative) -> std::optional<std::vector<ScreenNode>> {
        auto screenBytes = readFile(root / relative);
        if (!screenBytes.has_value()) {
            report(diagnostics, relative, 0, screenUnreadable, "cannot read the screen package",
                   "Run `cmake --build <dir> --target mdux-bake-update` to stage the screen it names.");
            return std::nullopt;
        }
        inputs.push_back(fileRecord(relative, *screenBytes));
        if (const auto document = json::parse(std::string_view{reinterpret_cast<const char*>(screenBytes->data()), screenBytes->size()}); document.has_value()) {
            const json::Value* const approved = document->find("approvedTextPackages");
            locales.clear();  // a product reads several packages: see below, where a product's set is cleared
            for (const json::Value& row : approved != nullptr ? approved->elements() : std::span<const json::Value>{}) {
                const json::Value* const tag = row.find("locale");
                locales.push_back(tag != nullptr && tag->asString().has_value() ? std::string{*tag->asString()} : std::string{});
            }
        }
        return readScreenNodes(root / relative, diagnostics);
    };
    const auto screenPath = [](std::string_view id) {
        return (std::filesystem::path{"generated"} / "screen" / id / "package.json").generic_string();
    };

    if (recipe.product.empty()) {
        auto read = readPackage(screenPath(recipe.screen));
        if (!read.has_value()) {
            return std::nullopt;
        }
        nodes = std::move(*read);
    } else {
        const std::string relative = (std::filesystem::path{"generated"} / "product" / recipe.product / "product.json").generic_string();
        const auto        bytes    = readFile(root / relative);
        const auto        parsed   = bytes.has_value()
                                         ? json::parse(std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()})
                                         : decltype(json::parse(std::string_view{})){mdux::core::err(json::Error{})};
        if (!parsed.has_value()) {
            report(diagnostics, relative, 0, screenUnreadable, "cannot read the product",
                   "Run `cmake --build <dir> --target mdux-bake-update` to stage the product it names.");
            return std::nullopt;
        }
        inputs.push_back(fileRecord(relative, *bytes));
        const auto text = [](const json::Value* value) {
            return value != nullptr && value->asString().has_value() ? std::string{*value->asString()} : std::string{};
        };
        const auto idsOf = [&](std::string_view member, std::string_view key) {
            std::vector<std::string> ids;
            const json::Value* const rows = parsed->find(member);
            for (const json::Value& row : rows != nullptr ? rows->elements() : std::span<const json::Value>{}) {
                ids.push_back(text(row.find(key)));
            }
            return ids;
        };
        names = ProductNames{.id      = recipe.product,
                             .screens = idsOf("screens", "id"),
                             .layers  = idsOf("layers", "id"),
                             .pagers  = idsOf("pagers", "id")};
        start = text(parsed->find("start"));
        std::vector<std::string> packages = names.screens;
        packages.insert(packages.end(), names.layers.begin(), names.layers.end());
        if (std::string frame = text(parsed->find("frame")); !frame.empty()) {
            packages.push_back(std::move(frame));
        }
        // The digest the product records for each screen, frame and layer.
        const auto recorded = [&](std::string_view id) {
            for (const std::string_view member : {"screens", "layers"}) {
                const json::Value* const rows = parsed->find(member);
                for (const json::Value& row : rows != nullptr ? rows->elements() : std::span<const json::Value>{}) {
                    if (text(row.find("id")) == id) {
                        return text(row.find("sha256"));
                    }
                }
            }
            return std::string{};
        };
        std::vector<ScreenNode> bare;
        for (const std::string& id : packages) {
            auto read = readPackage(screenPath(id));
            if (!read.has_value()) {
                return std::nullopt;
            }
            // The script is read against the screens the product's graph was checked over, or not at all.
            const auto digest = evidence::toHex(inputs.back().sha256);
            if (recorded(id) != std::string_view{digest.data(), digest.size()}) {
                report(diagnostics, screenPath(id), 0, screenMalformed,
                       std::format("the screen '{}' is not the package product '{}' was baked over", id, recipe.product),
                       "Run `cmake --build <dir> --target mdux-bake-update` to bake the product again.");
                return std::nullopt;
            }
            for (ScreenNode node : *read) {
                bare.push_back(node);
                node.id = id + "/" + node.id;
                nodes.push_back(std::move(node));
            }
        }
        nodes.insert(nodes.end(), bare.begin(), bare.end());
        // A product has one locale in force across its screens, layers and frame, and nothing here (nor the product replay,
        // which holds no text) could select one: `locale` is refused over a product by the parser. The set read last must
        // not stand in for it, so a product names no locale at all (#557).
        locales.clear();
    }

    const std::string_view scriptText{reinterpret_cast<const char*>(scriptBytes->data()), scriptBytes->size()};
    auto script = parseScript(scriptText, recipe.source, start, nodes, diagnostics, names, locales);
    if (!script.has_value()) {
        return std::nullopt;
    }
    if (script->id != recipe.id) {
        report(diagnostics, recipe.source, 0, screenMalformed,
               std::format("the script's `scenario` id is '{}' but the recipe declares '{}'", script->id, recipe.id),
               "Make the `scenario` line match the recipe's `id` key.");
        return std::nullopt;
    }

    auto scenarioJson = renderScenarioJson(*script);
    if (!scenarioJson.has_value()) {
        report(diagnostics, recipe.source, 0, internalError,
               std::string{"scenario.json did not serialize: "} + std::string{json::describe(scenarioJson.error().code)});
        return std::nullopt;
    }

    BakeOutputs outputs;
    outputs.scenarioJson = std::move(*scenarioJson);
    outputs.scenarioId   = script->id;
    outputs.stepCount    = script->steps.size();
    outputs.captureCount = script->captureNames.size();

    evidence::BakeReport bakeReport;
    bakeReport.tool        = std::string{toolName};
    bakeReport.toolVersion = MDUX_TOOL_VERSION;
    bakeReport.recipe      = fileRecord(std::string{recipePath}, recipeBytes);
    bakeReport.inputs      = std::move(inputs);
    json::Value options = json::Value::emptyObject();
    static_cast<void>(options.set("id", json::Value::string(recipe.id)));
    static_cast<void>(options.set("source", json::Value::string(recipe.source)));
    if (recipe.product.empty()) {
        static_cast<void>(options.set("screen", json::Value::string(recipe.screen)));
    } else {
        static_cast<void>(options.set("product", json::Value::string(recipe.product)));
    }
    bakeReport.options = std::move(options);
    bakeReport.outputs = {fileRecord("scenario.json", asBytes(outputs.scenarioJson))};

    auto reportText = bakeReport.write();
    if (!reportText.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, internalError,
               std::string{"bake report did not serialize: "} + std::string{evidence::describe(reportText.error())});
        return std::nullopt;
    }
    outputs.reportJson = std::move(*reportText);
    return outputs;
}

// ---------------------------------------------------------------------------
// write() / verify()
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] bool writeBytes(const std::filesystem::path& path, std::span<const std::byte> bytes,
                              std::vector<cli::Diagnostic>& diagnostics) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    if (!file) {
        report(diagnostics, reportPath(path), 0, outputUnwritable, "cannot open for writing");
        return false;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        report(diagnostics, reportPath(path), 0, outputUnwritable, "write failed");
        return false;
    }
    return true;
}

[[nodiscard]] bool compareArtifact(std::string_view label, std::span<const std::byte> produced,
                                   const std::filesystem::path& committedPath, std::vector<cli::Diagnostic>& diagnostics) {
    auto committed = readFile(committedPath);
    if (!committed.has_value()) {
        report(diagnostics, reportPath(committedPath), 0, artifactMissing, std::string{label} + " is missing or unreadable",
               "Run `cmake --build <dir> --target mdux-bake-update` to stage it.");
        return false;
    }
    const std::size_t common = std::min(produced.size(), committed->size());
    for (std::size_t i = 0; i < common; ++i) {
        if (produced[i] != (*committed)[i]) {
            report(diagnostics, reportPath(committedPath), 0, artifactDiffers,
                   std::string{label} + " differs at byte " + std::to_string(i),
                   "Run `cmake --build <dir> --target mdux-bake-update` and review the diff.");
            return false;
        }
    }
    if (produced.size() != committed->size()) {
        report(diagnostics, reportPath(committedPath), 0, artifactDiffers, std::string{label} + " length differs",
               "Run `cmake --build <dir> --target mdux-bake-update` and review the diff.");
        return false;
    }
    return true;
}

}  // namespace

bool write(const BakeOutputs& outputs, const std::filesystem::path& outputDir, std::vector<cli::Diagnostic>& diagnostics) {
    std::error_code code;
    std::filesystem::create_directories(outputDir, code);
    if (code) {
        report(diagnostics, reportPath(outputDir), 0, outputUnwritable, "cannot create output directory: " + code.message());
        return false;
    }
    bool ok = writeBytes(outputDir / "scenario.json", asBytes(outputs.scenarioJson), diagnostics);
    ok = writeBytes(outputDir / "report.json", asBytes(outputs.reportJson), diagnostics) && ok;
    return ok;
}

bool verify(const BakeOutputs& outputs, const std::filesystem::path& scenarioPath, const std::filesystem::path& reportPath,
            std::vector<cli::Diagnostic>& diagnostics) {
    bool ok = compareArtifact("scenario.json", asBytes(outputs.scenarioJson), scenarioPath, diagnostics);
    ok = compareArtifact("report.json", asBytes(outputs.reportJson), reportPath, diagnostics) && ok;
    return ok;
}

}  // namespace mdux::tools::scenario
