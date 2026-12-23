// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-21
//
// MduX — mdux.tools.medui.compile
// Role: Implementation of the `.medui` compiler driver.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-033 Declared text contrast minima
// LLM: Read tests/medui/CompileTests.cpp and ADR-012 first. A stage that reports must stop the compile; accumulating
//      diagnostics across stages reports consequences of an already-rejected screen.

module;

module mdux.tools.medui.compile;

import std;
import mdux.tools.input;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.icon.schema;
import mdux.tools.unitbake;
import mdux.image.schema;
import mdux.medui.cost;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.text.draw;
import mdux.text.schema;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.tools.medui.carrier;
import mdux.tools.medui.contrast;
import mdux.tools.medui.touch;
import mdux.tools.medui.legibility;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.goldens;
import mdux.tools.medui.ir;
import mdux.tools.medui.keyboard;
import mdux.tools.kbdbake;
import mdux.tools.medui.layout;
import mdux.tools.medui.focus;
import mdux.tools.medui.package;
import mdux.tools.medui.parser;
import mdux.tools.medui.semantic;
import mdux.tools.medui.textbudget;
import mdux.tools.toml;

namespace mdux::tools::medui {

namespace {

namespace ms = mdux::medui;

void report(std::vector<cli::Diagnostic>& diagnostics, Code code, std::string file, std::size_t line, std::string message, std::string fixHint = {}) {
    diagnostics.push_back(diagnose(code, std::move(file), line, 0, std::move(message), std::move(fixHint)));
}

/// Whether `id` is the lowercase slug an artifact directory, an evidence test name and a generated
/// C++ identifier are all derived from. `mdux_bake_artifact()` enforces the same shape at configure
/// time; this is the half that also holds when the compiler is run directly.
[[nodiscard]] bool isArtifactSlug(std::string_view id) noexcept {
    const auto lower = [](char c) {
        return c >= 'a' && c <= 'z';
    };
    const auto digit = [](char c) {
        return c >= '0' && c <= '9';
    };
    if (id.empty() || (!lower(id.front()) && !digit(id.front()))) {
        return false;
    }
    return std::ranges::all_of(id, [&](char c) {
        return lower(c) || digit(c) || c == '-';
    });
}

/// A screen name and an artifact slug reduced to the one word they must both spell: lowercase, with
/// every separator removed.
///
/// A weaker check than deriving one from the other, and deliberately so. A slug cannot be derived
/// injectively from a screen name - a name may carry `-` and `_`, and lowercasing is not injective
/// across case - which is why ADR-012 has the recipe *record* the mapping rather than compute it.
/// What must not happen is the two drifting apart: `generated/screen/foo/` holding a package that
/// calls itself `bar`. Comparing the reduced forms catches exactly that, and leaves an author free
/// to hyphenate a slug as they like.
[[nodiscard]] std::string reduced(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (c == '-' || c == '_') {
            continue;
        }
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

[[nodiscard]] std::span<const std::byte> asBytes(const std::string& text) noexcept {
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

[[nodiscard]] evidence::FileRecord fileRecord(std::string path, std::span<const std::byte> bytes) {
    return evidence::FileRecord{.path = std::move(path), .sha256 = evidence::sha256(bytes)};
}

/// A path as a report and a diagnostic spell it: forward slashes on every platform, because
/// `BakeReport::validate()` rejects a backslash and would be right to.
///
/// Named for the spelling rather than for the file, because `verify()` takes a `reportPath`
/// parameter and a helper sharing that name would be shadowed at exactly one call site.
[[nodiscard]] std::string displayPath(const std::filesystem::path& path) {
    return path.generic_string();
}

[[nodiscard]] std::string_view textOf(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// Reads a committed package beside the recipe, as text, reporting the path that failed.
[[nodiscard]] std::optional<std::vector<std::byte>>
readInput(const std::filesystem::path& root, const std::string& relative, std::vector<cli::Diagnostic>& diagnostics, const InputReader& reader) {
    std::optional<std::vector<std::byte>> bytes = reader ? reader(root / relative) : readFile(root / relative);
    if (!bytes.has_value()) {
        report(diagnostics, Code::SourceUnreadable, relative, 0, "the file named by the recipe could not be read");
    }
    return bytes;
}

/// Whether a waveform node declares `grid: Calibrated` (#543).
[[nodiscard]] bool calibratedSweep(const ResolvedNode& node) {
    const auto grid = std::ranges::find(node.source.fields, "grid", &ast::Field::name);
    return grid != node.source.fields.end() && grid->value != nullptr && grid->value->text == "Calibrated";
}

/// The most glyph quads the words of a node record in one frame, in whichever approved locale writes them
/// longest (ADR-068). Counted in records, so a blank glyph is counted though it draws nothing.
[[nodiscard]] std::uint32_t glyphBound(const ms::CompiledNode& node, std::span<const mdux::text::TextPackage> texts) {
    std::size_t bound = 0;
    for (const mdux::text::TextPackage& text : texts) {
        const auto run = [&text](std::string_view id) {
            const mdux::text::TextRun* const found = text.find(id);
            return found == nullptr ? std::size_t{0} : static_cast<std::size_t>(found->byteLength / mdux::text::recordSize);
        };
        const auto sum = [&run](std::span<const std::string_view> keys) {
            std::size_t total = 0;
            for (const std::string_view key : keys) {
                total += run(key);
            }
            return total;
        };
        const auto widest = [&run](std::span<const std::string_view> keys) {
            std::size_t most = 0;
            for (const std::string_view key : keys) {
                most = std::max(most, run(key));
            }
            return most;
        };
        // The fullest line a message writes: its longest form, each variant slot at its longest word and each
        // number slot at its pattern.
        const auto message = [&text, &run](std::string_view id) {
            std::size_t                          most  = 0;
            const mdux::text::TextMessage* const found = text.findMessage(id);
            if (found == nullptr) {
                return most;
            }
            for (const auto& form : found->forms) {
                std::size_t line = 0;
                for (const mdux::text::MessageSegment& segment : form) {
                    if (segment.slot < 0) {
                        line += run(segment.run);
                    } else if (const auto& slot = found->slots[static_cast<std::size_t>(segment.slot)]; slot.kind == mdux::text::SlotKind::Variant) {
                        std::size_t word = 0;
                        for (const std::string& variant : segment.variantRuns) {
                            word = std::max(word, run(variant));
                        }
                        line += word;
                    } else {
                        line += slot.pattern.size();
                    }
                }
                most = std::max(most, line);
            }
            return most;
        };
        const auto alarmWords = [&run] {
            std::size_t most = 0;
            for (const ms::AlarmPriority priority : ms::alarmPriorities) {
                most = std::max(most, run(ms::alarmWordKey(priority)));
            }
            return most;
        };

        std::size_t here = 0;
        if (const auto* label = std::get_if<ms::LabelSpec>(&node.payload)) {
            here = run(label->textKey);
        } else if (const auto* paragraph = std::get_if<ms::ParagraphSpec>(&node.payload)) {
            here = run(paragraph->textKey);
        } else if (const auto* button = std::get_if<ms::ButtonSpec>(&node.payload)) {
            here = run(button->labelKey);
        } else if (const auto* critical = std::get_if<ms::CriticalButtonSpec>(&node.payload)) {
            here = run(critical->labelKey);
        } else if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node.payload)) {
            // The state word, and one of the label or the release word that replaces it.
            here = run(ms::lockStateKey(lock->mode))
                   + std::max(run(lock->labelKey), lock->unlock == ms::UnlockGesture::HoldToUnlock ? run(ms::lockReleaseKey) : 0U);
        } else if (const auto* confirm = std::get_if<ms::ConfirmSpec>(&node.payload)) {
            // One word at a time: the armed one replaces the idle one.
            here = std::max(run(confirm->labelKey), confirm->confirmLabelKey.empty() ? 0U : run(confirm->confirmLabelKey));
        } else if (std::holds_alternative<ms::QuantitySpec>(node.payload)) {
            // One word in the header, and the two answers of a read-back.
            std::size_t header = 0;
            for (const ms::QuantityWord which : ms::quantityWords) {
                if (which != ms::QuantityWord::Cancel && which != ms::QuantityWord::Confirm) {
                    header = std::max(header, run(ms::quantityWordKey(which)));
                }
            }
            here = header + run(ms::quantityWordKey(ms::QuantityWord::Cancel)) + run(ms::quantityWordKey(ms::QuantityWord::Confirm));
        } else if (std::holds_alternative<ms::LimitSpec>(node.payload)) {
            // The two limits' words, one word in the status row, and the two answers of an edit.
            std::size_t status = 0;
            for (const ms::LimitWord which : {ms::LimitWord::NewLow, ms::LimitWord::NewHigh, ms::LimitWord::Crossed}) {
                status = std::max(status, run(ms::limitWordKey(which)));
            }
            here = status;
            for (const ms::LimitWord which : {ms::LimitWord::Low, ms::LimitWord::High, ms::LimitWord::Cancel, ms::LimitWord::Confirm}) {
                here += run(ms::limitWordKey(which));
            }
        } else if (const auto* icon = std::get_if<ms::IconButtonSpec>(&node.payload)) {
            here = run(icon->labelKey);
        } else if (const auto* group = std::get_if<ms::ButtonGroupSpec>(&node.payload)) {
            here = sum(group->keys);
        } else if (const auto* card = std::get_if<ms::CardSpec>(&node.payload)) {
            here = card->titleKey.empty() ? 0U : run(card->titleKey);
        } else if (const auto* paged = std::get_if<ms::PagedSpec>(&node.payload)) {
            here = sum(paged->tabKeys);
        } else if (const auto* menu = std::get_if<ms::MenuSpec>(&node.payload)) {
            here = menu->rows * widest(menu->itemKeys);
        } else if (const auto* toast = std::get_if<ms::ToastSpec>(&node.payload)) {
            here = widest(toast->messageKeys);  // one notice at a time
        } else if (const auto* dialog = std::get_if<ms::DialogSpec>(&node.payload)) {
            here = run(dialog->titleKey) + (dialog->kind == ms::DialogKind::MessageBox ? run(dialog->textKey) : 0U);
            for (std::size_t answer = 0; answer < ms::dialogAnswers(dialog->buttons); ++answer) {
                here += run(ms::dialogAnswerKey(dialog->buttons, answer));
            }
        } else if (const auto* status = std::get_if<ms::StatusIndicatorSpec>(&node.payload)) {
            here = widest(status->stateKeys);
        } else if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&node.payload)) {
            here = widest(device->stateKeys);  // one state at a time
        } else if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&node.payload)) {
            // Every caption, and the longer of the two status words; the values are cells, which `mdux.medui.cost` counts.
            here = std::max(run(ms::patientUnconfirmedKey), run(ms::patientUnavailableKey));
            for (const ms::PatientColumn& column : banner->columns) {
                here += run(ms::patientCaptionKey(column.field));
            }
        } else if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&node.payload)) {
            for (const ms::RegionHit& region : selector->regions) {
                here = std::max(here, run(region.textKey));  // the selected region's name, one at a time
            }
        } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node.payload)) {
            // A switch writes the one word of its value; every other choice writes each option's.
            here = choice->kind == ms::ChoiceKind::Switch ? widest(choice->keys) : sum(choice->keys);
        } else if (const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload)) {
            const std::size_t closed = selection->kind == ms::SelectionKind::Dropdown ? 1U : 0U;
            here                     = (closed + selection->visibleRows) * widest(selection->keys);
        } else if (const auto* chart = std::get_if<ms::ChartSpec>(&node.payload)) {
            here = sum(chart->categoryKeys);
            if (chart->kind == ms::ChartKind::TrendChart) {
                // Every event row at the longest label, and the words of every time label and of both dates.
                const std::uint32_t events = chart->markerKeys.empty() ? 0U : static_cast<std::uint32_t>(ms::maxTrendEvents);
                here += events * widest(chart->markerKeys) + (static_cast<std::uint32_t>(chart->xTicks.size()) + events) * message(ms::clockMessageId(chart->timeFormat))
                        + 2U * message(ms::clockMessageId(ms::ClockFormat::DateAbbreviated));
            }
        } else if (const auto* table = std::get_if<ms::TableSpec>(&node.payload)) {
            here = sum(table->columnKeys);
            for (std::size_t column = 0; column < ms::tableColumns(*table); ++column) {
                if (table->columnKinds[column] != ms::CellKind::Numeric) {
                    here += widest(table->columnKinds[column] == ms::CellKind::Text ? table->textKeys : table->stateKeys) * table->rowsPerPage;
                }
            }
        } else if (const auto* alarm = std::get_if<ms::AlarmSpec>(&node.payload)) {
            here = (alarmWords() + widest(alarm->messageKeys)) * alarm->maxRows;
        } else if (const auto* tile = std::get_if<ms::ParameterTileSpec>(&node.payload)) {
            here = run(tile->labelKey) + alarmWords();
        } else if (const auto* sweep = std::get_if<ms::SweepSpec>(&node.payload)) {
            // Each channel's name, and the frozen word for every channel at once. The scale captions are composed
            // from the compiled figures, which `mdux.medui.cost` counts.
            here = sum(sweep->labelKeys) + sweep->streamSources.size() * run(ms::sweepFrozenKey);
        } else if (const auto* line = std::get_if<ms::MessageSpec>(&node.payload)) {
            here = message(line->textKey);
        } else if (const auto* clock = std::get_if<ms::ClockSpec>(&node.payload)) {
            here = ms::localeResolved(clock->format) ? message(std::format("clock.{}", ms::toWire(clock->format))) : 0U;
        } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node.payload)) {
            if (date->kind == ms::DateTimeKind::Calendar) {
                here = message("calendar.title") + ms::calendarColumns * message("calendar.weekday");
            } else {
                const std::size_t value = std::max(message("calendar.month"), message("calendar.monthShort"));
                here = (date->format == ms::ClockFormat::TimeSeconds ? 0U : message(std::format("clock.{}", ms::toWire(date->format))))
                       + ms::pickerColumns(date->kind) * (message("calendar.field") + value);
            }
        }
        bound = std::max(bound, here);
    }
    return static_cast<std::uint32_t>(bound);
}

}  // namespace

std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary | std::ios::ate};
    if (!file) {
        return std::nullopt;
    }
    // tellg() answers -1 on a stream error rather than throwing, and sizing the vector before the
    // check would turn that into a request for 2^64-1 bytes.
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

evidence::json::Value Recipe::toOptions() const {
    using evidence::json::Value;

    const auto put = [](Value& object, std::string key, Value value) {
        if (const auto inserted = object.set(std::move(key), std::move(value)); !inserted.has_value()) {
            throw std::logic_error("canonical JSON refused a recipe option");
        }
    };

    Value budgetValue = Value::emptyObject();
    put(budgetValue, "maxCommands", Value::unsignedInteger(budget.maxCommands));
    put(budgetValue, "maxIndices", Value::unsignedInteger(budget.maxIndices));
    put(budgetValue, "maxVertices", Value::unsignedInteger(budget.maxVertices));

    std::vector<Value> packages;
    packages.reserve(textPackages.size());
    for (const std::string& package : textPackages) {
        packages.push_back(Value::string(package));
    }
    std::vector<Value> images;
    images.reserve(imagePackages.size());
    for (const std::string& package : imagePackages) {
        images.push_back(Value::string(package));
    }
    std::vector<Value> themes;
    themes.reserve(themePackages.size());
    for (const std::string& package : themePackages) {
        themes.push_back(Value::string(package));
    }

    // The table as resolved, so a report shows what a compile was actually checked against rather
    // than the name of a table whose contents nobody can see.
    std::vector<Value> dynamic;
    dynamic.reserve(dynamicText.size());
    for (const DynamicText& rule : dynamicText) {
        std::vector<Value> ranges;
        ranges.reserve(rule.produces.size());
        for (const mdux::font::CharsetRange& range : rule.produces) {
            Value entry = Value::emptyObject();
            put(entry, "first", Value::unsignedInteger(static_cast<std::uint64_t>(range.first)));
            put(entry, "last", Value::unsignedInteger(static_cast<std::uint64_t>(range.last)));
            ranges.push_back(std::move(entry));
        }
        Value named = Value::emptyObject();
        put(named, "name", Value::string(rule.name));
        put(named, "produces", Value::array(std::move(ranges)));
        dynamic.push_back(std::move(named));
    }

    // Likewise, and for the same reason: a report that named `TPL-PRESSURE-MMHG` without recording
    // what it renders as would say which template a screen was measured against and not what that
    // measurement was of.
    std::vector<Value> templates;
    templates.reserve(numericTemplates.size());
    for (const NumericTemplate& rule : numericTemplates) {
        Value named = Value::emptyObject();
        put(named, "name", Value::string(rule.name));
        put(named, "rendering", Value::string(rule.rendering));
        if (!rule.unit.empty()) {
            put(named, "unit", Value::string(rule.unit));
        }
        templates.push_back(std::move(named));
    }

    Value options = Value::emptyObject();
    put(options, "budget", std::move(budgetValue));
    put(options, "dynamicText", Value::array(std::move(dynamic)));
    put(options, "numericTemplates", Value::array(std::move(templates)));
    // The id belongs in the report for the reason every other resolved knob does: it names the
    // directory the artifact lives in, and a report that did not record it would describe a compile
    // without saying which screen it produced.
    put(options, "id", Value::string(id));
    put(options, "fontPackage", Value::string(fontPackage));
    put(options, "imagePackages", Value::array(std::move(images)));
    put(options, "source", Value::string(source));
    put(options, "surfaceHeight", Value::integer(surfaceHeight));
    put(options, "surfaceWidth", Value::integer(surfaceWidth));
    put(options, "textPackages", Value::array(std::move(packages)));
    put(options, "themePackages", Value::array(std::move(themes)));
    // Recorded only where it says something, so a screen with no Icon keeps the report it had.
    if (!iconPackages.empty()) {
        std::vector<Value> icons;
        icons.reserve(iconPackages.size());
        for (const std::string& package : iconPackages) {
            icons.push_back(Value::string(package));
        }
        put(options, "iconPackages", Value::array(std::move(icons)));
    }
    if (!keyboardPackages.empty()) {
        std::vector<Value> layoutNames;
        std::vector<Value> layoutPackages;
        for (std::size_t index = 0; index < keyboardPackages.size(); ++index) {
            layoutNames.push_back(Value::string(keyboardNames[index]));
            layoutPackages.push_back(Value::string(keyboardPackages[index]));
        }
        put(options, "keyboardNames", Value::array(std::move(layoutNames)));
        put(options, "keyboardPackages", Value::array(std::move(layoutPackages)));
    }
    if (!unitTable.empty()) {
        put(options, "unitTable", Value::string(unitTable));
    }
    if (!fontRoles.empty()) {
        std::vector<Value> roles;
        roles.reserve(fontRoles.size());
        for (std::size_t index = 0; index < fontRoles.size(); ++index) {
            Value role = Value::emptyObject();
            put(role, "fontPackage", Value::string(index < rolePackages.size() ? rolePackages[index] : std::string{}));
            put(role, "role", Value::string(fontRoles[index]));
            roles.push_back(std::move(role));
        }
        put(options, "fontRoles", Value::array(std::move(roles)));
    }
    // Likewise only where declared (ADR-082).
    if (patient.has_value()) {
        Value sizes = Value::emptyObject();
        put(sizes, "identifierCells", Value::unsignedInteger(patient->identifierCells));
        put(sizes, "identifierCharset", Value::string(patient->identifierCharset));
        put(sizes, "nameCells", Value::unsignedInteger(patient->nameCells));
        put(sizes, "nameCharset", Value::string(patient->nameCharset));
        put(options, "patientBanner", std::move(sizes));
    }
    if (contrast.has_value()) {
        Value minima = Value::emptyObject();
        put(minima, "safetyCriticalCentiRatio", Value::unsignedInteger(contrast->safetyCriticalCentiRatio));
        put(minima, "textCentiRatio", Value::unsignedInteger(contrast->textCentiRatio));
        put(options, "contrast", std::move(minima));
    }
    if (samples.has_value()) {
        Value declared = Value::emptyObject();
        if (!samples->clock.empty()) {
            put(declared, "clock", Value::string(samples->clock));
            put(declared, "clockColor", Value::string(samples->clockColor));
        }
        // `readings` is added by run(), which knows each NumericDisplay's template.
        put(options, "samples", std::move(declared));
    }
    if (pixelPitchMicrometres.has_value()) {
        Value panel = Value::emptyObject();
        put(panel, "pixelPitchMicrometres", Value::unsignedInteger(*pixelPitchMicrometres));
        put(options, "panel", std::move(panel));
    }
    if (requiresSnapshot) {
        Value snapshot = Value::emptyObject();
        put(snapshot, "required", Value::boolean(true));
        put(options, "snapshot", std::move(snapshot));
    }
    if (requiresStatedQuality) {
        Value quality = Value::emptyObject();
        put(quality, "stated", Value::boolean(true));
        put(options, "dataQuality", std::move(quality));
    }
    // The figures themselves, so a report says what the screen was held to, not only a profile's name.
    if (touchProfile.has_value()) {
        const TouchMinima figures = touchMinima(*touchProfile);
        Value             touch   = Value::emptyObject();
        put(touch, "criticalMinSizeMicrometres", Value::unsignedInteger(figures.criticalSizeMicrometres));
        put(touch, "criticalMinSpacingMicrometres", Value::unsignedInteger(figures.criticalSpacingMicrometres));
        put(touch, "minSizeMicrometres", Value::unsignedInteger(figures.sizeMicrometres));
        put(touch, "minSpacingMicrometres", Value::unsignedInteger(figures.spacingMicrometres));
        put(touch, "profile", Value::string(std::string{touchProfileName(*touchProfile)}));
        put(options, "touch", std::move(touch));
    }
    // Likewise the figures (ADR-050): one pair, shared by every script that has one.
    if (viewingDistanceMillimetres.has_value()) {
        const LegibilityMinima figures = *legibilityMinima(LegibilityScript::Latin);
        Value                  viewing = Value::emptyObject();
        put(viewing, "criticalMinCapHeightArcMinutes", Value::unsignedInteger(figures.criticalArcMinutes));
        put(viewing, "distanceMillimetres", Value::unsignedInteger(*viewingDistanceMillimetres));
        put(viewing, "minCapHeightArcMinutes", Value::unsignedInteger(figures.arcMinutes));
        put(options, "viewing", std::move(viewing));
    }
    if (!accessRoles.empty()) {
        Value roleTable = Value::emptyObject();
        put(roleTable, "active", Value::string(activeRole));
        std::vector<Value> names;
        for (const std::string& name : accessRoles) {
            names.push_back(Value::string(name));
        }
        put(roleTable, "names", Value::array(std::move(names)));
        put(options, "roles", std::move(roleTable));
    }
    return options;
}

std::optional<Recipe> parseRecipe(std::string_view text, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    toml::Document document{};
    try {
        document = toml::parse(text);
    } catch (const toml::TomlError& error) {
        report(diagnostics,
               Code::RecipeUnparsed,
               std::string{recipePath},
               error.line(),
               error.what(),
               "see recipes/screen/ for the accepted shape; there is no [[table]] support");
        return std::nullopt;
    }

    Recipe recipe;

    const toml::Table* package = document.table("package");
    if (package == nullptr) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "recipe has no [package] table",
               "add a [package] table with 'id' and 'source' keys");
        return std::nullopt;
    }

    // Every knob is required, defaults included - which is to say there are none. MEDUI-E002 states
    // the reason: a defaulted knob does not appear in report.json, so changing the default later
    // would leave every report looking unchanged, which ADR-007 forbids.
    try {
        recipe.id            = package->require("id").asString();
        recipe.source        = package->require("source").asString();
        recipe.surfaceWidth  = package->require("surfaceWidth").asInteger();
        recipe.surfaceHeight = package->require("surfaceHeight").asInteger();
    } catch (const toml::TomlError& error) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               error.line(),
               error.what(),
               "[package] needs 'id', 'source', 'surfaceWidth' and 'surfaceHeight'");
        return std::nullopt;
    }

    // The slug shape ADR-012 fixes, checked here rather than left to `mdux_bake_artifact()`'s
    // FATAL_ERROR: the id names the directory, the evidence test and the emitted C++ identifier, and
    // a compile run outside CMake would otherwise write `generated/screen/NeuroSense500/`, which no
    // registration could ever match.
    if (!isArtifactSlug(recipe.id)) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               std::format("the id '{}' is not a lowercase slug", recipe.id),
               "an artifact id matches ^[a-z0-9][a-z0-9-]*$ - it names a directory, a test and a C++ identifier");
        return std::nullopt;
    }

    const toml::Table* budget = document.table("budget");
    if (budget == nullptr) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "recipe has no [budget] table",
               "add a [budget] table with 'maxVertices', 'maxIndices' and 'maxCommands'. The runtime "
               "fails closed against these, so a product declares them rather than inheriting them");
        return std::nullopt;
    }

    try {
        const std::int64_t vertices   = budget->require("maxVertices").asInteger();
        const std::int64_t indices    = budget->require("maxIndices").asInteger();
        const std::int64_t commands   = budget->require("maxCommands").asInteger();
        const std::size_t  budgetLine = budget->require("maxVertices").line();
        for (const std::int64_t value : {vertices, indices, commands}) {
            if (value < 0 || value > std::numeric_limits<std::uint32_t>::max()) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       budget->require("maxVertices").line(),
                       std::format("a draw budget entry is {}, which is outside the range a budget holds", value));
                return std::nullopt;
            }
        }
        // The 16-bit index bound, refused while the recipe can still be told about it. Left to
        // `ScreenPackage::validate()` it becomes `BudgetExceedsIndexWidth` reported to a caller that
        // treats a schema failure as a compiler bug and throws - so an author's extra digit would
        // terminate the tool instead of producing a diagnostic.
        if (vertices > mdux::draw::maxIndexableVertices) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   budgetLine,
                   std::format("maxVertices is {}, and a 16-bit index cannot address more than {}", vertices, mdux::draw::maxIndexableVertices));
            return std::nullopt;
        }
        recipe.budget = mdux::draw::DrawBudget{.maxVertices = static_cast<std::uint32_t>(vertices),
                                               .maxIndices  = static_cast<std::uint32_t>(indices),
                                               .maxCommands = static_cast<std::uint32_t>(commands)};
    } catch (const toml::TomlError& error) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               error.line(),
               error.what(),
               "[budget] needs 'maxVertices', 'maxIndices' and 'maxCommands'");
        return std::nullopt;
    }

    // The text half is optional as a *table*, and the compile refuses later if the screen turns out
    // to need it - see run(). A screen that draws no text has no font to name, and requiring one
    // would mean inventing an approved locale set for a screen that has no text to approve.
    if (const toml::Table* textTable = document.table("text"); textTable != nullptr) {
        try {
            recipe.fontPackage  = textTable->require("fontPackage").asString();
            recipe.textPackages = textTable->require("packages").asStringArray();
            if (textTable->contains("roles") || textTable->contains("rolePackages")) {
                recipe.fontRoles    = textTable->require("roles").asStringArray();
                recipe.rolePackages = textTable->require("rolePackages").asStringArray();
            }
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[text] needs 'fontPackage' and a 'packages' array, one committed text package per approved locale");
            return std::nullopt;
        }
    }

    if (const toml::Table* imageTable = document.table("images"); imageTable != nullptr) {
        try {
            recipe.imagePackages = imageTable->require("packages").asStringArray();
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[images] needs a 'packages' array of committed image package.json files");
            return std::nullopt;
        }
    }

    if (const toml::Table* iconTable = document.table("icons"); iconTable != nullptr) {
        try {
            recipe.iconPackages = iconTable->require("packages").asStringArray();
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[icons] needs a 'packages' array of committed symbol package.json files");
            return std::nullopt;
        }
    }

    if (recipe.fontRoles.size() != recipe.rolePackages.size()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "[text] 'roles' and 'rolePackages' differ in length",
               "list one committed font package per role, in the same order");
        return std::nullopt;
    }

    if (const toml::Table* keyboardTable = document.table("keyboards"); keyboardTable != nullptr) {
        try {
            recipe.keyboardNames    = keyboardTable->require("names").asStringArray();
            recipe.keyboardPackages = keyboardTable->require("packages").asStringArray();
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[keyboards] needs parallel 'names' and 'packages' arrays");
            return std::nullopt;
        }
        if (recipe.keyboardNames.size() != recipe.keyboardPackages.size()) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, "[keyboards] 'names' and 'packages' differ in length");
            return std::nullopt;
        }
    }

    if (const toml::Table* unitTable = document.table("units"); unitTable != nullptr) {
        try {
            recipe.unitTable = unitTable->require("table").asString();
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[units] needs a 'table' naming a committed unit table package.json");
            return std::nullopt;
        }
    }

    // The declared panel density and touch profile (ADR-049). Optional as tables; run() requires both of
    // a screen with a touch target, and neither has a default.
    if (const toml::Table* panelTable = document.table("panel"); panelTable != nullptr) {
        try {
            const toml::Value& pitchValue = panelTable->require("pixelPitchMicrometres");
            const std::int64_t pitch      = pitchValue.asInteger();
            if (pitch < minPixelPitchMicrometres || pitch > maxPixelPitchMicrometres) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       pitchValue.line(),
                       std::format("[panel] declares a pixel pitch of {} um, outside {} to {}", pitch, minPixelPitchMicrometres, maxPixelPitchMicrometres),
                       "give the panel's pixel pitch in micrometres, from its data sheet");
                return std::nullopt;
            }
            recipe.pixelPitchMicrometres = static_cast<std::uint32_t>(pitch);
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[panel] needs 'pixelPitchMicrometres', the panel's pixel pitch as a whole number of micrometres");
            return std::nullopt;
        }
    }
    if (const toml::Table* touchTable = document.table("touch"); touchTable != nullptr) {
        try {
            const toml::Value& profileValue = touchTable->require("profile");
            recipe.touchProfile             = touchProfileFromName(profileValue.asString());
            if (!recipe.touchProfile.has_value()) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       profileValue.line(),
                       std::format("[touch] names the profile '{}', which is neither 'standard' nor 'gloved'", profileValue.asString()),
                       "choose 'standard' or 'gloved'");
                return std::nullopt;
            }
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[touch] needs 'profile', 'standard' or 'gloved'");
            return std::nullopt;
        }
    }

    // The declared viewing distance (ADR-050). Optional as a table; run() requires it, with [panel], of
    // a screen that draws text, and it has no default.
    if (const toml::Table* viewingTable = document.table("viewing"); viewingTable != nullptr) {
        try {
            const toml::Value& distanceValue = viewingTable->require("distanceMillimetres");
            const std::int64_t distance      = distanceValue.asInteger();
            if (distance < minViewingDistanceMillimetres || distance > maxViewingDistanceMillimetres) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       distanceValue.line(),
                       std::format("[viewing] declares a distance of {} mm, outside {} to {}",
                                   distance,
                                   minViewingDistanceMillimetres,
                                   maxViewingDistanceMillimetres),
                       "give the farthest distance an operator reads this screen from, in millimetres");
                return std::nullopt;
            }
            recipe.viewingDistanceMillimetres = static_cast<std::uint32_t>(distance);
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[viewing] needs 'distanceMillimetres', a whole number of millimetres");
            return std::nullopt;
        }
    }

    // The closed role set, and the role this compile is the variant for (#550, ADR-085). Names only: who holds a role is the
    // host's. Absent for a screen no role gates anything on, and then `@roles` finds no name to resolve (MEDUI-E035).
    if (const toml::Table* roleTable = document.table("roles"); roleTable != nullptr) {
        try {
            recipe.accessRoles = roleTable->require("names").asStringArray();
            recipe.activeRole  = roleTable->require("active").asString();
        } catch (const toml::TomlError& error) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, error.line(), error.what(),
                   "[roles] needs 'names', the closed role set, and 'active', the one role this recipe compiles");
            return std::nullopt;
        }
        bool sound = recipe.accessRoles.size() >= 2 && recipe.accessRoles.size() <= mdux::medui::maxRoles
                     && std::ranges::all_of(recipe.accessRoles, [](const std::string& name) { return mdux::medui::isRoleName(name); })
                     && std::ranges::find(recipe.accessRoles, recipe.activeRole) != recipe.accessRoles.end();
        for (std::size_t index = 0; sound && index < recipe.accessRoles.size(); ++index) {
            sound = std::ranges::count(recipe.accessRoles, recipe.accessRoles[index]) == 1;
        }
        // The artifact is `<screen>-<role>`: two roles of one screen can never share an id, and no gesture holds across them.
        if (sound) {
            const std::string suffix = "-" + recipe.activeRole;
            sound = recipe.id.size() > suffix.size() && recipe.id.ends_with(suffix);
        }
        if (!sound) {
            diagnostics.push_back(diagnose(Code::RoleSetMalformed,
                                           std::string{recipePath},
                                           0,
                                           0,
                                           std::format("[roles] declares {} names with '{}' active, for the artifact '{}'", recipe.accessRoles.size(), recipe.activeRole, recipe.id),
                                           "name two to eight distinct roles of lowercase letters and digits, make 'active' one of them, and end the package id in '-' and the active role"));
            return std::nullopt;
        }
    }

    // Whether every frame of the screen needs a complete snapshot of its values (ADR-094). Absent keeps an
    // unbound value a normal, drawn state.
    if (const toml::Table* snapshotTable = document.table("snapshot"); snapshotTable != nullptr) {
        try {
            const toml::Value& required = snapshotTable->require("required");
            if (!required.asBoolean()) {
                report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, required.line(),
                       "[snapshot] is declared with 'required = false'", "remove the table, or state 'required = true'");
                return std::nullopt;
            }
            recipe.requiresSnapshot     = true;
            recipe.requiresSnapshotLine = required.line();
        } catch (const toml::TomlError& error) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, error.line(), error.what(),
                   "[snapshot] needs 'required', the boolean true");
            return std::nullopt;
        }
    }

    // Whether the screen takes an unstated data quality (ADR-063). Absent keeps ADR-031's default.
    if (const toml::Table* qualityTable = document.table("dataQuality"); qualityTable != nullptr) {
        try {
            const toml::Value& stated = qualityTable->require("stated");
            if (!stated.asBoolean()) {
                report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, stated.line(),
                       "[dataQuality] is declared with 'stated = false'", "remove the table, or state 'stated = true'");
                return std::nullopt;
            }
            recipe.requiresStatedQuality = true;
        } catch (const toml::TomlError& error) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, error.line(), error.what(),
                   "[dataQuality] needs 'stated', the boolean true");
            return std::nullopt;
        }
    }

    // The values the verifier draws (#496). Their fit to the screen is checked once it is laid out.
    if (const toml::Table* table = document.table("samples"); table != nullptr) {
        const auto refuse = [&](std::size_t line, std::string message) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, line, std::move(message),
                   "[samples] has parallel 'nodes' and 'values' (each a comma-separated list of whole numbers), and 'clock' "
                   "(YYYY-MM-DDTHH:MM:SS) with 'clockColor' for a screen with a Clock");
        };
        try {
            Samples    samples;
            const auto nodes  = table->require("nodes").asStringArray();
            const auto values = table->require("values").asStringArray();
            if (nodes.size() != values.size()) {
                refuse(0, "[samples] nodes and values are not parallel");
                return std::nullopt;
            }
            for (std::size_t index = 0; index < nodes.size(); ++index) {
                Samples::Reading reading{.nodeId = nodes[index]};
                for (const auto part : std::views::split(std::string_view{values[index]}, ',')) {
                    const std::string_view written{part.begin(), part.end()};
                    std::int64_t           number = 0;
                    const auto [end, error] = std::from_chars(written.data(), written.data() + written.size(), number);
                    if (error != std::errc{} || end != written.data() + written.size()) {
                        refuse(0, std::format("[samples] value '{}' of '{}' is not a list of whole numbers", values[index], nodes[index]));
                        return std::nullopt;
                    }
                    reading.values.push_back(number);
                }
                samples.readings.push_back(std::move(reading));
            }
            if (const toml::Value* clock = table->find("clock"); clock != nullptr) {
                samples.clock      = clock->asString();
                samples.clockColor = table->require("clockColor").asString();
                constexpr std::string_view shape = "0000-00-00T00:00:00";
                const bool shaped = std::ranges::equal(samples.clock, shape, [](char written, char expected) {
                    return expected == '0' ? written >= '0' && written <= '9' : written == expected;
                });
                if (!shaped || samples.clockColor.empty()) {
                    refuse(clock->line(), std::format("[samples] clock '{}' is not YYYY-MM-DDTHH:MM:SS with a clockColor", samples.clock));
                    return std::nullopt;
                }
            }
            recipe.samples = std::move(samples);
        } catch (const toml::TomlError& error) {
            refuse(error.line(), error.what());
            return std::nullopt;
        }
    }

    // The declared contrast minima (ADR-033). Optional as a table; run() requires it of a screen that
    // draws text, and neither figure has a default.
    if (const toml::Table* contrastTable = document.table("contrast"); contrastTable != nullptr) {
        try {
            const toml::Value& textValue     = contrastTable->require("textCentiRatio");
            const std::int64_t textMinimum   = textValue.asInteger();
            const std::int64_t strictMinimum = contrastTable->require("safetyCriticalCentiRatio").asInteger();
            if (textMinimum < 100 || textMinimum > 2100 || strictMinimum < textMinimum || strictMinimum > 2100) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       textValue.line(),
                       std::format("[contrast] declares {} and {}, which are not two ratios in hundredths with the safety-critical one no lower",
                                   textMinimum,
                                   strictMinimum),
                       "each is from 100 (1:1) to 2100 (21:1), and safetyCriticalCentiRatio is at least textCentiRatio");
                return std::nullopt;
            }
            recipe.contrast = ContrastMinimum{.textCentiRatio           = static_cast<std::uint32_t>(textMinimum),
                                              .safetyCriticalCentiRatio = static_cast<std::uint32_t>(strictMinimum)};
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[contrast] needs 'textCentiRatio' and 'safetyCriticalCentiRatio', ratios in hundredths (450 is 4.5:1)");
            return std::nullopt;
        }
    }

    // The closed set of themes, in the order a device selects them by index (#398). Optional: a
    // screen with no [themes] table has the one appearance the governed palette states.
    if (const toml::Table* themeTable = document.table("themes"); themeTable != nullptr) {
        try {
            recipe.themePackages = themeTable->require("packages").asStringArray();
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[themes] needs a 'packages' array of committed theme package.json files, in selector order");
            return std::nullopt;
        }
    }

    // The governed dynamic-text table. Optional as a table for the same reason [text] is: a screen
    // with no `charset:` has no open name to resolve, and the budget stage refuses an unknown name
    // rather than accepting one, so an absent table is fail-closed. A Clock's closed `format:` is
    // measured directly and never resolves through this table.
    if (const toml::Table* dynamicTable = document.table("dynamicText"); dynamicTable != nullptr) {
        std::vector<std::string>  names;
        std::vector<std::int64_t> firstPoints;
        std::vector<std::int64_t> lastPoints;
        std::size_t               namesLine = 0;
        try {
            const toml::Value& namesValue = dynamicTable->require("names");
            namesLine                     = namesValue.line();
            names                         = namesValue.asStringArray();
            firstPoints                   = dynamicTable->require("firstCodePoints").asIntegerArray();
            lastPoints                    = dynamicTable->require("lastCodePoints").asIntegerArray();
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[dynamicText] needs parallel 'names', 'firstCodePoints' and 'lastCodePoints' arrays");
            return std::nullopt;
        }

        if (names.size() != firstPoints.size() || names.size() != lastPoints.size()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   namesLine,
                   std::format("[dynamicText] names has {} entries, firstCodePoints {} and lastCodePoints {}",
                               names.size(),
                               firstPoints.size(),
                               lastPoints.size()),
                   "the arrays are positional: entry N of each describes rule N");
            return std::nullopt;
        }

        for (std::size_t index = 0; index < names.size(); ++index) {
            const std::int64_t first = firstPoints[index];
            const std::int64_t last  = lastPoints[index];
            // Bounded here rather than left to the walk: the budget stage refuses a range outside
            // Unicode, but a recipe naming one should be told which entry it was rather than which
            // glyph the walk stopped at.
            if (first < 0 || last < 0 || first > 0x10FFFF || last > 0x10FFFF) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       namesLine,
                       std::format("[dynamicText] entry '{}' names the range {}..{}, which is outside Unicode", names[index], first, last));
                return std::nullopt;
            }
            // A descending range is refused rather than read as empty, and it is the one entry here
            // that would be fail-open if it were wrong. The budget stage deliberately skips a range
            // with `last < first` - what an author wrote is a name, and the shape of the table behind
            // it is not theirs to fix - so an inverted range produces *no* charset check at all for a
            // Clock or a TextInput using that rule, while this table is the governed upper bound on
            // what the runtime can put on screen.
            if (first > last) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       namesLine,
                       std::format("[dynamicText] entry '{}' names the descending range {}..{}", names[index], first, last),
                       "an inverted range checks nothing, so it is refused rather than read as empty");
                return std::nullopt;
            }
            // A name repeated across entries **accumulates** its ranges rather than starting a
            // second rule, which is how a charset says more than one run of code points: a patient
            // identifier is digits *and* uppercase letters, and one entry can only carry one run.
            //
            // Accumulating is also the fail-closed direction, and the reason is a hole this closes.
            // `checkDynamicText()` resolves a name with `std::ranges::find`, which stops at the
            // first match - so two rules of one name meant the budget stage checked one range and
            // ignored the other, and a screen could produce a character the font cannot draw while
            // the compile stayed green. Two entries are now one set, and the set is what is checked.
            const auto   existing = std::ranges::find(recipe.dynamicText, names[index], &DynamicText::name);
            DynamicText& rule     = existing != recipe.dynamicText.end() ? *existing
                                                                         : recipe.dynamicText.emplace_back(DynamicText{.name = names[index], .produces = {}});
            rule.produces.push_back(mdux::font::CharsetRange{.first = static_cast<char32_t>(first), .last = static_cast<char32_t>(last)});
        }

        // Sorted and disjoint, checked here where a recipe line can be named. The compiled screen's
        // own `validate()` requires both of a `TextInput`'s `charsetRanges` - a set two readers could
        // enumerate differently is not a set - but it would report them as a schema failure with no
        // recipe and no entry attached, which tells an author nothing about the table they wrote.
        for (DynamicText& rule : recipe.dynamicText) {
            std::ranges::sort(rule.produces, {}, &mdux::font::CharsetRange::first);
            for (std::size_t index = 1; index < rule.produces.size(); ++index) {
                if (rule.produces[index].first <= rule.produces[index - 1].last) {
                    report(diagnostics,
                           Code::RecipeMissingMember,
                           std::string{recipePath},
                           namesLine,
                           std::format("[dynamicText] entry '{}' names overlapping ranges U+{:04X}..U+{:04X} and U+{:04X}..U+{:04X}",
                                       rule.name,
                                       static_cast<std::uint32_t>(rule.produces[index - 1].first),
                                       static_cast<std::uint32_t>(rule.produces[index - 1].last),
                                       static_cast<std::uint32_t>(rule.produces[index].first),
                                       static_cast<std::uint32_t>(rule.produces[index].last)),
                           "one name may be repeated to add a range to its set, and the ranges must not overlap");
                    return std::nullopt;
                }
            }
        }
    }

    // The sizes of a patient's name and identifier (ADR-082). Optional as a table; the budget stage requires it
    // of a screen with a `PatientBanner`, and neither size has a default.
    if (const toml::Table* patientTable = document.table("patientBanner"); patientTable != nullptr) {
        try {
            const toml::Value& named          = patientTable->require("nameCharset");
            const std::int64_t nameCells      = patientTable->require("nameCells").asInteger();
            const std::string  nameCharset    = named.asString();
            const std::string  identification = patientTable->require("identifierCharset").asString();
            const std::int64_t identifier     = patientTable->require("identifierCells").asInteger();
            const auto         sized          = [](std::int64_t cells) {
                return cells >= 1 && cells <= static_cast<std::int64_t>(ms::maxPatientCells);
            };
            const auto declared = [&recipe](const std::string& name) {
                return std::ranges::find(recipe.dynamicText, name, &DynamicText::name) != recipe.dynamicText.end();
            };
            if (!sized(nameCells) || !sized(identifier) || !declared(nameCharset) || !declared(identification)) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       named.line(),
                       std::format("[patientBanner] declares {} cells of '{}' and {} cells of '{}'", nameCells, nameCharset, identifier, identification),
                       std::format("each size is from 1 to {} cells, and each charset names a [dynamicText] entry", ms::maxPatientCells));
                return std::nullopt;
            }
            recipe.patient = PatientRule{.nameCharset       = nameCharset,
                                         .nameCells         = static_cast<std::uint8_t>(nameCells),
                                         .identifierCharset = identification,
                                         .identifierCells   = static_cast<std::uint8_t>(identifier)};
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[patientBanner] needs 'nameCharset', 'nameCells', 'identifierCharset' and 'identifierCells'");
            return std::nullopt;
        }
    }

    // The product's numeric-template table (#258). Optional as a table for [dynamicText]'s reason: a
    // screen with no `NumericDisplay` names no template, and the budget stage refuses an unknown
    // name rather than accepting one, so an absent table is fail-closed rather than permissive.
    if (const toml::Table* templateTable = document.table("numericTemplates"); templateTable != nullptr) {
        std::vector<std::string> names;
        std::vector<std::string> renderings;
        std::vector<std::string> templateUnits;
        std::size_t              namesLine = 0;
        try {
            const toml::Value& namesValue = templateTable->require("names");
            namesLine                     = namesValue.line();
            names                         = namesValue.asStringArray();
            renderings                    = templateTable->require("renderings").asStringArray();
            if (const toml::Value* written = templateTable->find("units"); written != nullptr) {
                templateUnits = written->asStringArray();
            }
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   error.line(),
                   error.what(),
                   "[numericTemplates] needs parallel 'names' and 'renderings' arrays, and optionally 'units'");
            return std::nullopt;
        }

        if (!templateUnits.empty() && templateUnits.size() != names.size()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   namesLine,
                   std::format("[numericTemplates] names has {} entries and units {}", names.size(), templateUnits.size()),
                   "the arrays are positional: write \"\" for a template without a unit");
            return std::nullopt;
        }

        if (names.size() != renderings.size()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   namesLine,
                   std::format("[numericTemplates] names has {} entries and renderings {}", names.size(), renderings.size()),
                   "the arrays are positional: entry N of each describes template N");
            return std::nullopt;
        }

        for (std::size_t index = 0; index < names.size(); ++index) {
            // Both bounds are checked here rather than left to the budget stage, so a recipe error
            // names the entry an author wrote instead of the glyph a walk stopped at. An empty
            // rendering is the fail-open one: it measures as zero and would fit any box.
            if (renderings[index].empty()) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       namesLine,
                       std::format("[numericTemplates] entry '{}' renders as nothing", names[index]),
                       "an empty rendering measures as zero width and would fit any node, so it is refused");
                return std::nullopt;
            }
            if (renderings[index].size() > mdux::medui::maxPatternLength) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       namesLine,
                       std::format("[numericTemplates] entry '{}' renders as {} characters, and the runtime draws at most {}",
                                   names[index],
                                   renderings[index].size(),
                                   mdux::medui::maxPatternLength),
                       "the cap is mdux::medui::maxPatternLength, which bounds per-node work on a device");
                return std::nullopt;
            }
            // A name is a lookup key, and the budget stage resolves it with a find-first. Two
            // entries sharing one name therefore make the mapping ambiguous in the quietest way
            // available: the second rendering is simply never measured, so an author who edited the
            // wrong duplicate would see a template that compiles and draws the other one's shape.
            // Refused rather than de-duplicated, because which entry was meant is not knowable here.
            const auto duplicate = std::ranges::find(recipe.numericTemplates, names[index], &NumericTemplate::name);
            if (duplicate != recipe.numericTemplates.end()) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       namesLine,
                       std::format("[numericTemplates] declares '{}' twice, rendering '{}' and '{}'", names[index], duplicate->rendering, renderings[index]),
                       "a template name is a lookup key, so only the first entry would ever be measured");
                return std::nullopt;
            }
            recipe.numericTemplates.push_back(NumericTemplate{
                .name = names[index], .rendering = renderings[index], .unit = templateUnits.empty() ? std::string{} : templateUnits[index]});
        }
    }

    return recipe;
}


// ---------------------------------------------------------------------------
// run(): every stage, in the one order this file fixes
// ---------------------------------------------------------------------------

namespace {

/// One approved locale's committed package and the sidecar its runs address.
struct LoadedLocale {
    mdux::text::TextPackage package;
    std::vector<std::byte>  sidecar;
    evidence::Digest        packageSha256{};
};

struct LoadedImage {
    mdux::image::ImagePackage package;
    evidence::Digest          packageSha256{};
};

[[nodiscard]] std::optional<std::vector<LoadedImage>> loadImages(const Recipe&                      recipe,
                                                                 const std::filesystem::path&       root,
                                                                 std::vector<evidence::FileRecord>& inputs,
                                                                 std::vector<cli::Diagnostic>&      diagnostics,
                                                                 const InputReader&                 reader) {
    std::vector<LoadedImage> images;
    images.reserve(recipe.imagePackages.size());
    for (const std::string& relative : recipe.imagePackages) {
        const auto bytes = readInput(root, relative, diagnostics, reader);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        const evidence::FileRecord packageRecord = fileRecord(relative, *bytes);
        inputs.push_back(packageRecord);
        auto package = mdux::image::ImagePackage::parse(textOf(*bytes));
        if (!package.has_value()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   std::format("the image package is not valid: {}", mdux::image::describe(package.error())));
            return std::nullopt;
        }
        const auto canonical = package->write();
        if (!canonical.has_value() || *canonical != textOf(*bytes)) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   "the image package is valid but its package.json is not canonical",
                   "re-bake the image package instead of editing package.json by hand");
            return std::nullopt;
        }
        const std::filesystem::path sidecarRelative = std::filesystem::path{relative}.parent_path() / package->sidecarPath;
        const auto                  sidecar         = readInput(root, sidecarRelative.generic_string(), diagnostics, reader);
        if (!sidecar.has_value()) {
            return std::nullopt;
        }
        inputs.push_back(fileRecord(sidecarRelative.generic_string(), *sidecar));
        if (sidecar->size() != package->sidecarByteLength || evidence::sha256(*sidecar) != package->sidecarSha256) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   sidecarRelative.generic_string(),
                   0,
                   "the image sidecar does not match its package length and digest");
            return std::nullopt;
        }
        images.push_back(LoadedImage{.package = std::move(*package), .packageSha256 = packageRecord.sha256});
    }
    return images;
}

struct LoadedTheme {
    mdux::theme::ThemePackage package;
    evidence::Digest          packageSha256{};
};

/// Reads the theme packages the recipe lists, in order. Every one must be canonical and must define
/// the whole governed vocabulary, which `ThemePackage::parse()` already enforces.
[[nodiscard]] std::optional<std::vector<LoadedTheme>> loadThemes(const Recipe&                      recipe,
                                                                 const std::filesystem::path&       root,
                                                                 std::vector<evidence::FileRecord>& inputs,
                                                                 std::vector<cli::Diagnostic>&      diagnostics,
                                                                 const InputReader&                 reader) {
    std::vector<LoadedTheme> themes;
    themes.reserve(recipe.themePackages.size());
    for (const std::string& relative : recipe.themePackages) {
        const auto bytes = readInput(root, relative, diagnostics, reader);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        const evidence::FileRecord packageRecord = fileRecord(relative, *bytes);
        inputs.push_back(packageRecord);
        auto package = mdux::theme::ThemePackage::parse(textOf(*bytes));
        if (!package.has_value()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   std::format("the theme package is not valid: {}", mdux::theme::describe(package.error())),
                   "re-bake the theme with mdux-themebake; a theme defines every governed colour token");
            return std::nullopt;
        }
        // The verifier and the build's per-theme tests locate an approved theme by its id, as
        // generated/theme/<id>/package.json, so a package kept anywhere else would be approved here and
        // then not found (or a different file found) there. The convention is enforced at its source.
        if (relative != std::format("generated/theme/{}/package.json", package->header.id)) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   std::format("a theme package must be kept at generated/theme/{}/package.json, the path derived from its id", package->header.id),
                   "bake the theme with mdux_bake_artifact(KIND theme ...) and list that path");
            return std::nullopt;
        }
        const auto canonical = package->write();
        if (!canonical.has_value() || *canonical != textOf(*bytes)) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   "the theme package is valid but its package.json is not canonical",
                   "re-bake the theme package instead of editing package.json by hand");
            return std::nullopt;
        }
        themes.push_back(LoadedTheme{.package = std::move(*package), .packageSha256 = packageRecord.sha256});
    }
    return themes;
}

struct LoadedIcons {
    mdux::icon::IconPackage package;
    evidence::Digest        packageSha256{};
};

/// Reads the symbol packages the recipe lists. Each must be valid and in canonical form: the bytes
/// are what the screen records by digest.
[[nodiscard]] std::optional<std::vector<LoadedIcons>> loadIcons(const Recipe&                      recipe,
                                                                const std::filesystem::path&       root,
                                                                std::vector<evidence::FileRecord>& inputs,
                                                                std::vector<cli::Diagnostic>&      diagnostics,
                                                                const InputReader&                 reader) {
    std::vector<LoadedIcons> icons;
    icons.reserve(recipe.iconPackages.size());
    for (const std::string& relative : recipe.iconPackages) {
        const auto bytes = readInput(root, relative, diagnostics, reader);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        const evidence::FileRecord packageRecord = fileRecord(relative, *bytes);
        inputs.push_back(packageRecord);
        auto package = mdux::icon::IconPackage::parse(textOf(*bytes));
        if (!package.has_value()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   std::format("the symbol package is not valid: {}", mdux::icon::describe(package.error())),
                   "re-bake the package with mdux-iconbake");
            return std::nullopt;
        }
        const auto canonical = package->write();
        if (!canonical.has_value() || *canonical != textOf(*bytes)) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   "the symbol package is valid but its package.json is not canonical",
                   "re-bake the symbol package instead of editing package.json by hand");
            return std::nullopt;
        }
        icons.push_back(LoadedIcons{.package = std::move(*package), .packageSha256 = packageRecord.sha256});
    }
    return icons;
}

/// Reads the font package the recipe names, or reports why it could not.
[[nodiscard]] std::optional<mdux::font::FontPackage> loadFont(const Recipe&                      recipe,
                                                              const std::filesystem::path&       root,
                                                              std::vector<evidence::FileRecord>& inputs,
                                                              std::vector<cli::Diagnostic>&      diagnostics,
                                                              const InputReader&                 reader) {
    const std::optional<std::vector<std::byte>> bytes = readInput(root, recipe.fontPackage, diagnostics, reader);
    if (!bytes.has_value()) {
        return std::nullopt;
    }
    inputs.push_back(fileRecord(recipe.fontPackage, *bytes));

    auto package = mdux::font::FontPackage::parse(textOf(*bytes));
    if (!package.has_value()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               recipe.fontPackage,
               0,
               std::format("the font package is not valid: {}", mdux::font::describe(package.error())));
        return std::nullopt;
    }
    return std::move(*package);
}

/// The font of one role the recipe lists.
struct LoadedRole {
    std::string             token;  ///< `Theme.Typography.<Role>`
    mdux::font::FontPackage font;
};

/**
 * @brief Reads the font of every role the recipe lists, in the governed table's order.
 *
 * That order, `Body` first, is the order the coverage sheet stacks the fonts in, so it does not
 * depend on how the recipe was written. Each font must be the one the role names, at its size, on
 * pages of the Body font's extent - one sheet - and approve every locale the Body font does, so that
 * no approved locale is measured in one role and unapproved in another.
 */
[[nodiscard]] std::optional<std::vector<LoadedRole>> loadRoles(const Recipe&                      recipe,
                                                               const mdux::font::FontPackage&     body,
                                                               std::string_view                   recipePath,
                                                               const std::filesystem::path&       root,
                                                               std::vector<evidence::FileRecord>& inputs,
                                                               std::vector<cli::Diagnostic>&      diagnostics,
                                                               const InputReader&                 reader) {
    const auto refuse = [&](std::string message) {
        report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::move(message));
        return std::nullopt;
    };

    std::vector<LoadedRole> roles;
    for (const ms::ThemeTypography& role : ms::themeTypography) {
        const std::string_view token = role.token;
        const std::string_view name  = token.substr(ms::typographyTokenPrefix.size());
        for (std::size_t index = 0; index < recipe.fontRoles.size(); ++index) {
            if (recipe.fontRoles[index] != name) {
                continue;
            }
            if (token == ms::themeTypography.front().token) {
                return refuse("[text] 'roles' lists Body, which is 'fontPackage'");
            }
            if (!roles.empty() && roles.back().token == token) {
                return refuse(std::format("[text] 'roles' lists '{}' twice", name));
            }
            const std::string&                          path  = recipe.rolePackages[index];
            const std::optional<std::vector<std::byte>> bytes = readInput(root, path, diagnostics, reader);
            if (!bytes.has_value()) {
                return std::nullopt;
            }
            inputs.push_back(fileRecord(path, *bytes));
            auto font = mdux::font::FontPackage::parse(textOf(*bytes));
            if (!font.has_value()) {
                return refuse(std::format("the font package '{}' is not valid: {}", path, mdux::font::describe(font.error())));
            }
            if (font->id != role.fontPackage || font->pixelSize != static_cast<std::uint32_t>(role.pixelSize)) {
                return refuse(std::format("role '{}' is the font '{}' at {}px, and '{}' is '{}' at {}px",
                                          name,
                                          role.fontPackage,
                                          role.pixelSize,
                                          path,
                                          font->id,
                                          font->pixelSize));
            }
            if (font->atlas.width != body.atlas.width || font->atlas.height != body.atlas.height) {
                return refuse(std::format("the font '{}' has {}x{} pages and '{}' has {}x{}; the fonts of one screen share one page extent",
                                          font->id,
                                          font->atlas.width,
                                          font->atlas.height,
                                          body.id,
                                          body.atlas.width,
                                          body.atlas.height));
            }
            for (const std::string& locale : body.locales) {
                if (std::ranges::find(font->locales, locale) == font->locales.end()) {
                    return refuse(std::format("the font '{}' does not approve the locale '{}', which '{}' approves", font->id, locale, body.id));
                }
            }
            roles.push_back(LoadedRole{.token = std::string{token}, .font = std::move(*font)});
        }
    }
    for (const std::string& name : recipe.fontRoles) {
        const bool known = std::ranges::any_of(ms::themeTypography, [&](const ms::ThemeTypography& role) {
            return std::string_view{role.token}.substr(ms::typographyTokenPrefix.size()) == name;
        });
        if (!known) {
            return refuse(std::format("[text] 'roles' names '{}', which is not a typography role", name));
        }
    }

    std::uint64_t pages = body.atlas.pageCount;
    for (const LoadedRole& role : roles) {
        pages += role.font.atlas.pageCount;
    }
    if (pages > mdux::font::maxAtlasPages || pages * body.atlas.height > 4096) {
        return refuse(std::format("the fonts of this screen need {} pages of {} rows, past the sheet's bounds of {} pages and 4096 rows",
                                  pages,
                                  body.atlas.height,
                                  mdux::font::maxAtlasPages));
    }
    return roles;
}

/// Reads every text package the recipe names, with the sidecar each one records.
[[nodiscard]] std::optional<std::vector<LoadedLocale>> loadLocales(const Recipe&                      recipe,
                                                                   const std::filesystem::path&       root,
                                                                   std::vector<evidence::FileRecord>& inputs,
                                                                   std::vector<cli::Diagnostic>&      diagnostics,
                                                                   const InputReader&                 reader) {
    std::vector<LoadedLocale> locales;
    locales.reserve(recipe.textPackages.size());

    for (const std::string& relative : recipe.textPackages) {
        const std::optional<std::vector<std::byte>> bytes = readInput(root, relative, diagnostics, reader);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        const evidence::FileRecord packageRecord = fileRecord(relative, *bytes);
        inputs.push_back(packageRecord);

        auto package = mdux::text::TextPackage::parse(textOf(*bytes));
        if (!package.has_value()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   std::format("the text package is not valid: {}", mdux::text::describe(package.error())));
            return std::nullopt;
        }

        // The device hashes these bytes directly. Accepting a parseable but noncanonical file here
        // would record one digest while the in-memory package denotes the canonical form of another,
        // leaving a package that compiles successfully and can never bind. Diagnose that authoring
        // error on the host, where rebaking it is actionable.
        const auto canonical = package->write();
        if (!canonical.has_value() || *canonical != textOf(*bytes)) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   "the text package is valid but its package.json is not canonical",
                   "re-bake the text package instead of editing package.json by hand");
            return std::nullopt;
        }

        // The sidecar sits beside the package, under the name the package itself records - the same
        // arrangement every other artifact kind uses, so a caller never guesses a filename.
        const std::filesystem::path                 sidecarRelative = std::filesystem::path{relative}.parent_path() / package->sidecarPath;
        const std::optional<std::vector<std::byte>> sidecar         = readInput(root, sidecarRelative.generic_string(), diagnostics, reader);
        if (!sidecar.has_value()) {
            return std::nullopt;
        }
        inputs.push_back(fileRecord(sidecarRelative.generic_string(), *sidecar));

        locales.push_back(LoadedLocale{.package = std::move(*package), .sidecar = *sidecar, .packageSha256 = packageRecord.sha256});
    }
    return locales;
}

/**
 * @brief The cross-package invariants `checkTextBudgets()` would otherwise throw over.
 *
 * Its contract is that `locales` is *exactly* the set the font approves - one entry per tag, none
 * missing, none repeated, none outside it - and that every package addresses that font's atlas. Each
 * of those is decided by paths an author typed into a recipe, so each is a diagnostic here rather
 * than a `std::logic_error` from a library whose caller is supposed to be code.
 *
 * The omission is the dangerous one and the reason the library refuses it: a budget is a claim about
 * the worst approved translation, so a compile checked against only the locale someone happened to
 * list would certify a screen against a set nobody approved - and the missing German or Finnish
 * string is exactly the one that overflows the box.
 */
[[nodiscard]] bool checkLocaleWiring(const mdux::font::FontPackage& font,
                                     std::span<const LoadedLocale>  locales,
                                     std::string_view               recipePath,
                                     std::vector<cli::Diagnostic>&  diagnostics) {
    if (locales.empty()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen draws text and the recipe lists no text package",
               "[text] needs one committed package per locale the font approves");
        return false;
    }

    std::vector<std::string_view> seen;
    seen.reserve(locales.size());
    for (const LoadedLocale& locale : locales) {
        if (locale.package.atlasId != font.id) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("the text package for '{}' was baked against the font '{}', and the recipe names '{}'",
                               locale.package.locale,
                               locale.package.atlasId,
                               font.id),
                   "a package measured against one atlas cannot be checked against another");
            return false;
        }
        if (std::ranges::find(seen, std::string_view{locale.package.locale}) != seen.end()) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("the locale '{}' is listed twice", locale.package.locale));
            return false;
        }
        if (std::ranges::find(font.locales, locale.package.locale) == font.locales.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("the locale '{}' is not one the font package approves", locale.package.locale));
            return false;
        }
        seen.push_back(locale.package.locale);
    }

    for (const std::string& approved : font.locales) {
        if (std::ranges::find(seen, std::string_view{approved}) == seen.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("the font approves '{}' and the recipe lists no text package for it", approved),
                   "a budget checked against fewer locales than were approved is a claim nobody made");
            return false;
        }
    }

    return true;
}

/// `MEDUI-E051` for a scalar indicator, scale or activity face whose node cannot hold it (#490). A
/// property of geometry alone, so checked whether or not the screen has any text to measure.
void checkIndicatorGeometry(const LayoutResult& layout, std::string_view source, std::vector<cli::Diagnostic>& diagnostics) {
    for (const ResolvedNode& node : layout.nodes) {
        // A chart (#491): its plot, its numbers' spacing and its bars. A `TrendChart` is checked here with the
        // narrowest label, and by the text budget with its measured one.
        if (const auto chart = chartGeometry(node); chart.has_value() && !ms::chartFits(*chart)) {
            diagnostics.push_back(diagnose(Code::LayoutOverflow,
                                           std::string{source},
                                           node.source.position.line,
                                           node.source.position.column,
                                           std::format("'{}' is {}x{}px, too small for a {} with these ranges: its plot is {}x{}px",
                                                       node.id,
                                                       node.bounds.width,
                                                       node.bounds.height,
                                                       node.component,
                                                       chart->plot.width,
                                                       chart->plot.height)));
            continue;
        }
        // A table or list (#492): its header, a page of rows and its pager.
        if (const auto table = tableGeometry(node); table.has_value()) {
            const ms::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                      .y      = static_cast<std::int32_t>(node.bounds.y),
                                      .width  = static_cast<std::int32_t>(node.bounds.width),
                                      .height = static_cast<std::int32_t>(node.bounds.height)};
            if (!ms::tableFits(table->spec(), bounds)) {
                diagnostics.push_back(diagnose(Code::LayoutOverflow,
                                               std::string{source},
                                               node.source.position.line,
                                               node.source.position.column,
                                               std::format("'{}' is {}x{}px, too small for a {} with {} column(s) and {} rows a page",
                                                           node.id,
                                                           node.bounds.width,
                                                           node.bounds.height,
                                                           node.component,
                                                           table->kinds.size(),
                                                           table->rowsPerPage)));
            }
            continue;
        }
        // A screen lock (#548): its symbol, two words and the area of its unlock gesture.
        if (node.component == "ScreenLock") {
            const ms::NodeRect area{.x      = static_cast<std::int32_t>(node.bounds.x),
                                    .y      = static_cast<std::int32_t>(node.bounds.y),
                                    .width  = static_cast<std::int32_t>(node.bounds.width),
                                    .height = static_cast<std::int32_t>(node.bounds.height)};
            if (!ms::lockFits(area)) {
                report(diagnostics,
                       Code::LayoutOverflow,
                       std::string{source},
                       node.source.position.line,
                       std::format("'{}' is {}x{}px; a ScreenLock needs {}x{}px", node.id, area.width, area.height, ms::lockLeastWidth, ms::lockLeastHeight));
            }
            continue;
        }
        // A confirmed action (#540): a line for its word and, for a hold or a slide, its bar or track.
        if (node.component == "ConfirmAction") {
            const auto written = std::ranges::find(node.source.fields, "mode", &ast::Field::name);
            const auto mode    = written != node.source.fields.end() && written->value != nullptr ? ms::confirmModeFromWire(written->value->text) : std::nullopt;
            const ms::NodeRect area{.x      = static_cast<std::int32_t>(node.bounds.x),
                                    .y      = static_cast<std::int32_t>(node.bounds.y),
                                    .width  = static_cast<std::int32_t>(node.bounds.width),
                                    .height = static_cast<std::int32_t>(node.bounds.height)};
            if (mode.has_value() && !ms::confirmFits(*mode, area)) {
                report(diagnostics,
                       Code::LayoutOverflow,
                       std::string{source},
                       node.source.position.line,
                       std::format("'{}' is {}x{}px, which cannot hold the word and the bar or track of a {}", node.id, area.width, area.height,
                                   ms::toWire(*mode)));
            }
            continue;
        }
        const auto kind  = ms::scalarKindFromWire(node.component);
        const bool scale = node.component == "Scale";
        if (!kind.has_value() && !scale && node.component != "ActivityIndicator") {
            continue;
        }
        const auto value = [&node](std::string_view name) -> const ast::Value* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() ? nullptr : found->value.get();
        };
        const auto quantity = [&value](std::string_view name) {
            const ast::Value* written = value(name);
            return written == nullptr ? std::int64_t{0} : ast::quantityOf(*written).value_or(ast::Quantity{}).value;
        };
        const auto degrees = [&value](std::string_view name) {
            const ast::Value* written = value(name);
            return written == nullptr ? 0 : static_cast<std::int32_t>(written->number);
        };
        const ast::Value*           orientation = value("orientation");
        const ms::Orientation       axis = orientation != nullptr && orientation->text == "Vertical" ? ms::Orientation::Vertical : ms::Orientation::Horizontal;
        std::vector<ms::ScaleZone>  zones;
        if (const ast::Value* written = value("zones"); written != nullptr) {
            for (const auto& zone : written->list) {
                zones.push_back({.low  = ast::quantityOf(*zone->list[0]).value_or(ast::Quantity{}).value,
                                 .high = ast::quantityOf(*zone->list[1]).value_or(ast::Quantity{}).value});
            }
        }
        const ms::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                  .y      = static_cast<std::int32_t>(node.bounds.y),
                                  .width  = static_cast<std::int32_t>(node.bounds.width),
                                  .height = static_cast<std::int32_t>(node.bounds.height)};
        bool fits = ms::scalarCircle(bounds).radius >= 8;
        if (kind.has_value()) {
            const bool arc = *kind == ms::ScalarKind::ArcGauge;
            fits           = ms::scalarFits({.kind        = *kind,
                                             .orientation = arc ? ms::Orientation::Unspecified : axis,
                                             .minimum     = quantity("min"),
                                             .maximum     = quantity("max"),
                                             .sweepAngle  = arc ? degrees("sweep_angle") : 0,
                                             .zones       = zones},
                                            bounds);
        } else if (scale) {
            const ast::Value* shape  = value("shape");
            const ast::Value* labels = value("labels");
            const bool        radial = shape != nullptr && shape->text == "Radial";
            fits                     = ms::scaleFits({.shape       = radial ? ms::ScaleShape::Radial : ms::ScaleShape::Linear,
                                                      .labels      = labels != nullptr && labels->text == "Major" ? ms::ScaleLabels::Major : ms::ScaleLabels::None,
                                                      .orientation = radial ? ms::Orientation::Unspecified : axis,
                                                      .minimum     = quantity("min"),
                                                      .maximum     = quantity("max"),
                                                      .majorStep   = quantity("major_step"),
                                                      .minorStep   = quantity("minor_step"),
                                                      .startAngle  = radial ? degrees("start_angle") : 0,
                                                      .sweepAngle  = radial ? degrees("sweep_angle") : 0,
                                                      .zones       = zones},
                                                     bounds);
        }
        if (!fits) {
            report(diagnostics,
                   Code::LayoutOverflow,
                   std::string{source},
                   node.source.position.line,
                   std::format("'{}' is {}x{}px, which cannot hold this {} with its zones and ticks", node.id, bounds.width, bounds.height, node.component));
        }
    }
}

}  // namespace

namespace {

/// The report's sample readings, each `NumericDisplay`'s with the rendering its template stands for: the
/// compiled screen carries only the template's name, and the verifier has no recipe.
[[nodiscard]] evidence::json::Value sampledReadings(const Recipe& recipe, const LayoutResult& layout) {
    using evidence::json::Value;
    const auto put = [](Value& object, std::string key, Value value) {
        if (!object.set(std::move(key), std::move(value)).has_value()) {
            throw std::logic_error("canonical JSON refused a sample reading");
        }
    };
    std::vector<Value> readings;
    for (const Samples::Reading& reading : recipe.samples->readings) {
        std::vector<Value> values;
        for (const std::int64_t value : reading.values) {
            values.push_back(Value::integer(value));
        }
        Value entry = Value::emptyObject();
        put(entry, "nodeId", Value::string(reading.nodeId));
        put(entry, "values", Value::array(std::move(values)));
        const auto node = std::ranges::find(layout.nodes, reading.nodeId, &ResolvedNode::id);
        if (node != layout.nodes.end()
            && (node->component == "NumericDisplay" || node->component == "ParameterTile" || node->component == "QuantityInput")) {
            const auto field = std::ranges::find(node->source.fields, "template", &ast::Field::name);
            if (field != node->source.fields.end() && field->value != nullptr) {
                if (const auto rule = std::ranges::find(recipe.numericTemplates, field->value->text, &NumericTemplate::name);
                    rule != recipe.numericTemplates.end()) {
                    put(entry, "rendering", Value::string(rule->rendering));
                }
            }
        }
        readings.push_back(std::move(entry));
    }
    return Value::array(std::move(readings));
}

}  // namespace

namespace {

/// The `id:` a node writes, or empty.
[[nodiscard]] std::string idOf(const ast::Node& node) {
    const auto found = std::ranges::find(node.fields, "id", &ast::Field::name);
    return found == node.fields.end() || found->value == nullptr ? std::string{} : found->value->text;
}

/// Whether `role` may use `node`: it carries no `@roles`, or lists `role` (#550, ADR-085).
[[nodiscard]] bool roleMayUse(const ast::Node& node, std::string_view role) {
    bool gated = false;
    for (const ast::Annotation& annotation : node.annotations) {
        if (annotation.name != "roles") {
            continue;
        }
        gated = true;
        if (std::ranges::any_of(annotation.arguments, [role](const ast::Field& argument) { return argument.value != nullptr && argument.value->text == role; })) {
            return true;
        }
    }
    return !gated;
}

[[nodiscard]] bool anyGate(const std::vector<ast::Node>& nodes) {
    return std::ranges::any_of(nodes, [](const ast::Node& node) {
        return std::ranges::any_of(node.annotations, [](const ast::Annotation& annotation) { return annotation.name == "roles"; }) || anyGate(node.children);
    });
}

/// Removes every node `role` may not use, children with it, and records each one's id. The slot it held was solved from
/// the whole screen, so nothing else moves (see `withoutAbsent()`).
void removeGated(std::vector<ast::Node>& nodes, std::string_view role, std::vector<std::string>& absent) {
    std::erase_if(nodes, [&](const ast::Node& node) {
        if (roleMayUse(node, role)) {
            return false;
        }
        absent.push_back(idOf(node));
        return true;
    });
    for (ast::Node& node : nodes) {
        removeGated(node.children, role, absent);
    }
}

/// Removes the names of absent nodes from a focus order, in either form: a flat list of names, or a list of groups of
/// them. A group left with nothing is dropped, since an empty group is not one the focus planner accepts.
void dropAbsent(ast::Value& list, std::span<const std::string> absent) {
    std::vector<std::shared_ptr<ast::Value>> kept;
    for (const std::shared_ptr<ast::Value>& entry : list.list) {
        if (entry == nullptr) {
            kept.push_back(entry);
        } else if (!entry->list.empty()) {
            // The copy of the screen shares its values with the whole screen's: edit a copy of this group.
            auto group = std::make_shared<ast::Value>(*entry);
            dropAbsent(*group, absent);
            if (!group->list.empty()) {
                kept.push_back(std::move(group));
            }
        } else if (entry->kind == ast::ValueKind::List || !std::ranges::contains(absent, entry->text)) {
            kept.push_back(entry);  // an empty group the author wrote is the semantic stage's to refuse
        }
    }
    list.list = std::move(kept);
}

/// The source `role` is compiled from: a node it may not use is not in it, and the screen's focus order does not name
/// one. A name something else still uses is a dangling reference that the semantic stage then refuses.
[[nodiscard]] ast::Screen forRole(const ast::Screen& full, std::string_view role, std::vector<std::string>& absent) {
    ast::Screen screen = full;
    removeGated(screen.nodes, role, absent);
    for (ast::Field& field : screen.focus) {
        if (field.name == "focus_order" && field.value != nullptr) {
            // The copy of the screen shares its values with the whole screen's: edit a copy of this one.
            field.value = std::make_shared<ast::Value>(*field.value);
            dropAbsent(*field.value, absent);
        }
    }
    return screen;
}

/// The layout solved for the whole screen without the nodes a role may not use (#550). Solving with them keeps their slots
/// empty - every other control stays where it is for every role, so a person who learned one layout meets it again - and
/// dropping them afterwards makes them absent from everything compiled from it: no rectangle, no golden, no focus
/// stop, no draw. A synthetic background's descendant range is renumbered for the nodes taken out of it.
[[nodiscard]] LayoutResult withoutAbsent(LayoutResult layout, std::span<const std::string> absent) {
    std::vector<std::size_t> kept(layout.nodes.size() + 1, 0);
    std::vector<ResolvedNode> nodes;
    nodes.reserve(layout.nodes.size());
    for (std::size_t index = 0; index < layout.nodes.size(); ++index) {
        kept[index] = nodes.size();
        ResolvedNode& node = layout.nodes[index];
        if (!node.synthetic && std::ranges::contains(absent, node.id)) {
            continue;
        }
        nodes.push_back(std::move(node));
    }
    kept[layout.nodes.size()] = nodes.size();
    for (ResolvedNode& node : nodes) {
        if (node.descendantsEnd != 0) {
            node.descendantsEnd = kept[std::min(node.descendantsEnd, layout.nodes.size())];
        }
    }
    layout.nodes = std::move(nodes);
    return layout;
}

}  // namespace

std::optional<CompileOutputs> run(const Recipe&                 recipe,
                                  std::string_view              recipePath,
                                  std::span<const std::byte>    recipeBytes,
                                  const std::filesystem::path&  root,
                                  std::vector<cli::Diagnostic>& diagnostics,
                                  std::string*                  diagnosticIr,
                                  const InputReader&            reader) {
    std::vector<evidence::FileRecord> inputs;

    const std::optional<std::vector<std::byte>> sourceBytes = reader ? reader(root / recipe.source) : readFile(root / recipe.source);
    if (!sourceBytes.has_value()) {
        report(diagnostics, Code::SourceUnreadable, recipe.source, 0, "the .medui source could not be read");
        return std::nullopt;
    }
    inputs.push_back(fileRecord(recipe.source, *sourceBytes));

    // 1. Parse. The lexer decides UTF-8 validity, so MEDUI-E004 comes from there rather than from a
    //    second check here that could disagree with it.
    ParseResult parsed = parse(textOf(*sourceBytes), recipe.source);
    if (!parsed.diagnostics.empty() || !parsed.screen.has_value()) {
        diagnostics.insert(diagnostics.end(), parsed.diagnostics.begin(), parsed.diagnostics.end());
        // Guarded on the parser's own diagnostics, not on the caller's vector: `diagnostics` is an
        // out-parameter a caller may hand over already populated, and then a parse that produced
        // neither a screen nor a reason would have returned nullopt with nothing of its own to say.
        if (parsed.diagnostics.empty()) {
            report(diagnostics, Code::SourceUnreadable, recipe.source, 0, "the source produced no screen and no diagnostic");
        }
        return std::nullopt;
    }
    const ast::Screen& fullScreen = *parsed.screen;

    // A role variant (#550, ADR-085): the screen as this role sees it. Everything after the layout is compiled from it, and
    // the layout from `fullScreen`, so the slots stay.
    const bool                     roleVariant = !recipe.accessRoles.empty();
    std::vector<std::string>       absentNodes;
    const std::optional<ast::Screen> roleScreen = roleVariant ? std::optional<ast::Screen>{forRole(fullScreen, recipe.activeRole, absentNodes)} : std::nullopt;
    const ast::Screen&             screen       = roleVariant ? *roleScreen : fullScreen;
    if (roleVariant && !anyGate(fullScreen.nodes)) {
        report(diagnostics,
               Code::RoleSetMalformed,
               std::string{recipePath},
               0,
               "the recipe declares [roles] and no node of the screen is gated by @roles",
               "a screen nothing is gated on has one compiled form: remove [roles], or gate a node");
        return std::nullopt;
    }

    // The slug and the screen name have to be the same screen. Without this the registration can
    // put outputs in `generated/screen/foo/` while the package inside calls itself `bar`, and every
    // later consumer - the evidence test, the emitted identifier, a requirement trace - follows one
    // of the two names with nothing to say the other exists. A role variant's slug ends in its role (the recipe parser
    // checked that), which is not part of the name.
    const std::string_view slugStem = roleVariant ? std::string_view{recipe.id}.substr(0, recipe.id.size() - recipe.activeRole.size() - 1) : std::string_view{recipe.id};
    if (reduced(slugStem) != reduced(screen.name)) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               std::format("the recipe compiles 'Screen {}' as the artifact '{}', which is a different name", screen.name, recipe.id),
               "the slug is the screen's name in lowercase; hyphenation is free, the word is not");
        return std::nullopt;
    }

    // The recipe has to be complete for *this* screen. Asked of the budget stage's own module rather
    // than answered here, so the two cannot disagree about what counts as text.
    const bool measurable = needsTextBudget(screen);
    if (measurable && recipe.fontPackage.empty()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen draws text, so the recipe needs a [text] table naming the font package and one text package per "
               "approved locale",
               "a screen that draws text and declares no approved locale would be certified against a set nobody approved");
        return std::nullopt;
    }
    if (!measurable && (!recipe.fontPackage.empty() || !recipe.textPackages.empty())) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen carries no measurable text, so its recipe must not declare a [text] table",
               "remove the unused font and locale packages; otherwise the report would name inputs the compiler never authenticated");
        return std::nullopt;
    }

    std::optional<mdux::font::FontPackage> font;
    std::vector<LoadedLocale>              locales;
    std::vector<LoadedRole>                roles;
    if (measurable) {
        font = loadFont(recipe, root, inputs, diagnostics, reader);
        if (!font.has_value()) {
            return std::nullopt;
        }
        std::optional<std::vector<LoadedLocale>> loaded = loadLocales(recipe, root, inputs, diagnostics, reader);
        if (!loaded.has_value()) {
            return std::nullopt;
        }
        locales = std::move(*loaded);

        std::optional<std::vector<LoadedRole>> loadedRoles = loadRoles(recipe, *font, recipePath, root, inputs, diagnostics, reader);
        if (!loadedRoles.has_value()) {
            return std::nullopt;
        }
        roles = std::move(*loadedRoles);

        // `checkTextBudgets()` classifies every one of these as a *caller wiring* error and throws
        // `std::logic_error`, which is right for a library whose caller is code. Here the caller is
        // a recipe an author wrote, so each one is diagnosed instead: a mistyped path or a forgotten
        // locale must produce a report, not terminate the compiler.
        if (!checkLocaleWiring(*font, locales, recipePath, diagnostics)) {
            return std::nullopt;
        }
    }

    std::vector<mdux::text::TextPackage> textPackages;
    textPackages.reserve(locales.size());
    for (const LoadedLocale& locale : locales) {
        textPackages.push_back(locale.package);
    }

    std::vector<ms::TextPackageApproval> approvals;
    approvals.reserve(locales.size());
    for (const LoadedLocale& locale : locales) {
        approvals.push_back(
            ms::TextPackageApproval{.locale = locale.package.locale, .packageId = locale.package.header.id, .packageSha256 = locale.packageSha256});
    }

    const auto loadedImages = loadImages(recipe, root, inputs, diagnostics, reader);
    if (!loadedImages.has_value()) {
        return std::nullopt;
    }
    if (loadedImages->size() > 1) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "S1 supports one RGBA image package per screen",
               "compose artwork into one QOI atlas, or wait for the multi-image atlas follow-up");
        return std::nullopt;
    }
    std::vector<ms::ImagePackageApproval> imageApprovals;
    imageApprovals.reserve(loadedImages->size());
    for (const LoadedImage& image : *loadedImages) {
        if (std::ranges::find_if(imageApprovals,
                                 [&](const ms::ImagePackageApproval& approval) {
                                     return approval.packageId == image.package.header.id;
                                 })
            != imageApprovals.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("the image package '{}' is listed twice", image.package.header.id));
            return std::nullopt;
        }
        imageApprovals.push_back(ms::ImagePackageApproval{.packageId     = image.package.header.id,
                                                          .packageSha256 = image.packageSha256,
                                                          .width         = image.package.width,
                                                          .height        = image.package.height});
    }

    const auto loadedThemes = loadThemes(recipe, root, inputs, diagnostics, reader);
    if (!loadedThemes.has_value()) {
        return std::nullopt;
    }
    if (loadedThemes->size() > ms::maxApprovedThemes) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               std::format("[themes] lists {} packages and a screen approves at most {}", loadedThemes->size(), ms::maxApprovedThemes),
               "a selector with more members than a person can tell apart on a display is not a safety feature");
        return std::nullopt;
    }
    std::vector<ms::ThemeApproval> themeApprovals;
    themeApprovals.reserve(loadedThemes->size());
    for (const LoadedTheme& theme : *loadedThemes) {
        if (std::ranges::find_if(themeApprovals,
                                 [&](const ms::ThemeApproval& approval) {
                                     return approval.id == theme.package.header.id;
                                 })
            != themeApprovals.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("the theme package '{}' is listed twice", theme.package.header.id));
            return std::nullopt;
        }
        themeApprovals.push_back(ms::ThemeApproval{.id = theme.package.header.id, .packageSha256 = theme.packageSha256});
    }

    const auto loadedIcons = loadIcons(recipe, root, inputs, diagnostics, reader);
    if (!loadedIcons.has_value()) {
        return std::nullopt;
    }
    if (loadedIcons->size() > ms::maxApprovedIconPackages) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               std::format("[icons] lists {} packages and a screen approves at most {}", loadedIcons->size(), ms::maxApprovedIconPackages));
        return std::nullopt;
    }
    // One id names one symbol across the approved set, or `icon("ID")` would depend on the order the
    // recipe lists its packages in.
    std::vector<ms::IconPackageApproval> iconApprovals;
    std::vector<mdux::icon::Symbol>      symbols;
    std::vector<std::string_view>        iconIds;
    for (const LoadedIcons& loaded : *loadedIcons) {
        const bool repeated = std::ranges::any_of(iconApprovals, [&](const ms::IconPackageApproval& approval) {
            return approval.packageId == loaded.package.header.id;
        });
        const auto shared   = std::ranges::find_if(loaded.package.symbols, [&](const mdux::icon::Symbol& symbol) {
            return std::ranges::find(iconIds, std::string_view{symbol.id}) != iconIds.end();
        });
        if (repeated || shared != loaded.package.symbols.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   repeated ? std::format("the symbol package '{}' is listed twice", loaded.package.header.id)
                            : std::format("the symbol '{}' is defined by two approved packages", shared->id));
            return std::nullopt;
        }
        for (const mdux::icon::Symbol& symbol : loaded.package.symbols) {
            iconIds.emplace_back(symbol.id);
            symbols.push_back(symbol);
        }
        iconApprovals.push_back(ms::IconPackageApproval{.packageId = loaded.package.header.id, .packageSha256 = loaded.packageSha256});
    }

    // The unit table a range control's `unit:` resolves against (#450). Read whether or not the screen
    // uses it, so that a table that is not the baker's bytes is never silently ignored.
    mdux::tools::unitbake::Table     units;
    std::vector<std::string_view>    unitIds;
    if (!recipe.unitTable.empty()) {
        const auto bytes = readInput(root, recipe.unitTable, diagnostics, reader);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        inputs.push_back(fileRecord(recipe.unitTable, *bytes));
        auto table = mdux::tools::unitbake::readTable(textOf(*bytes));
        if (!table.has_value() || mdux::tools::unitbake::writeTable(*table) != std::optional<std::string>{std::string{textOf(*bytes)}}) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   recipe.unitTable,
                   0,
                   "the unit table is not one mdux-unitbake writes",
                   "re-bake the unit table instead of editing package.json by hand");
            return std::nullopt;
        }
        units = std::move(*table);
        for (const mdux::tools::unitbake::Unit& unit : units.units) {
            unitIds.emplace_back(unit.id);
        }
    }

    // The keyboard layouts `kbd("ID")` resolves against (#488), each the bytes mdux-kbdbake writes.
    std::vector<KeyboardLayoutInput> keyboardLayouts;
    for (std::size_t index = 0; index < recipe.keyboardPackages.size(); ++index) {
        const std::string& relative = recipe.keyboardPackages[index];
        const auto         bytes    = readInput(root, relative, diagnostics, reader);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        inputs.push_back(fileRecord(relative, *bytes));
        auto layout = mdux::tools::kbdbake::readLayout(textOf(*bytes));
        if (!layout.has_value() || mdux::tools::kbdbake::writeLayout(*layout) != std::optional<std::string>{std::string{textOf(*bytes)}}) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   relative,
                   0,
                   "the keyboard layout is not one mdux-kbdbake writes",
                   "re-bake the layout instead of editing package.json by hand");
            return std::nullopt;
        }
        const bool repeated = std::ranges::any_of(keyboardLayouts, [&](const KeyboardLayoutInput& held) {
            return held.id == recipe.keyboardNames[index] && held.layout.locale == layout->locale;
        });
        if (repeated) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("[keyboards] gives '{}' two layouts for {}", recipe.keyboardNames[index], layout->locale));
            return std::nullopt;
        }
        keyboardLayouts.push_back(KeyboardLayoutInput{.id = recipe.keyboardNames[index], .layout = std::move(*layout)});
    }
    std::vector<std::string_view> keyboardIds{recipe.keyboardNames.begin(), recipe.keyboardNames.end()};
    std::vector<ResolvedKeyboard> keyboards;
    std::vector<ResolvedDates>    dates;
    std::vector<ResolvedPatient>  patients;

    // 2. Semantic analysis. The theme tokens are the governed table the schema publishes, not a
    //    second list: `resolveColorToken()` on a device and this check on the host then agree by
    //    construction rather than by review.
    std::vector<std::string_view> themeTokens;
    themeTokens.reserve(ms::themeColors.size());
    for (const ms::ThemeColor& colour : ms::themeColors) {
        themeTokens.push_back(colour.token);
    }

    // The resource identifiers a screen may name: the image packages it approves and the numeric
    // templates the recipe declares. An `img()` or `template:` outside these is `MEDUI-E035`.
    std::vector<std::string_view> imageIds;
    imageIds.reserve(imageApprovals.size());
    for (const ms::ImagePackageApproval& approval : imageApprovals) {
        imageIds.push_back(approval.packageId);
    }
    std::vector<std::string_view> templateNames;
    templateNames.reserve(recipe.numericTemplates.size());
    for (const NumericTemplate& rule : recipe.numericTemplates) {
        templateNames.push_back(rule.name);
    }

    // The character sets are the recipe's `[dynamicText]` names - the same table the budget stage and
    // the package builder resolve a `charset:` through - so a name outside it is `MEDUI-E035` here.
    std::vector<std::string_view> charsetNames;
    charsetNames.reserve(recipe.dynamicText.size());
    for (const DynamicText& rule : recipe.dynamicText) {
        charsetNames.push_back(rule.name);
    }

    std::vector<std::string_view> roleNames{recipe.accessRoles.begin(), recipe.accessRoles.end()};
    const SemanticInputs          semanticInputs{.themeTokens = themeTokens, .textPackages = textPackages, .numericTemplateNames = templateNames, .imageIds = imageIds, .iconIds = iconIds, .unitIds = unitIds, .keyboardIds = keyboardIds, .charsets = charsetNames, .roleNames = roleNames};
    // The whole screen first: every variant answers the same questions of it, the gates included. A role variant is then
    // asked again without what it may not use, and a name another node still leans on is refused there rather than guessed.
    const SemanticResult semantic = analyze(fullScreen, recipe.source, semanticInputs);
    if (!semantic.ok()) {
        diagnostics.insert(diagnostics.end(), semantic.diagnostics.begin(), semantic.diagnostics.end());
        return std::nullopt;
    }
    if (roleVariant) {
        const SemanticResult alone = analyze(screen, recipe.source, semanticInputs);
        if (!alone.ok()) {
            diagnostics.insert(diagnostics.end(), alone.diagnostics.begin(), alone.diagnostics.end());
            return std::nullopt;
        }
    }

    // 3. Annotations, before layout: the shared conformance suite pins MEDUI-E070 on a screen with
    //    no `surface:`, which the solver cannot resolve at all.
    const SafetyResult safety = validateSafetyAnnotations(fullScreen, recipe.source);
    if (!safety.ok()) {
        diagnostics.insert(diagnostics.end(), safety.diagnostics.begin(), safety.diagnostics.end());
        return std::nullopt;
    }

    // 4. Layout, against the surface the recipe declares. The solver checks the source's own
    //    `surface:` against it, so a screen drawn for another panel is a diagnostic rather than a
    //    silently rescaled frame.
    LayoutResult whole = resolveLayout(fullScreen, recipe.source, {.surfaceWidth = recipe.surfaceWidth, .surfaceHeight = recipe.surfaceHeight});
    const LayoutResult layout = roleVariant && whole.ok() ? withoutAbsent(std::move(whole), absentNodes) : std::move(whole);

    // Filled by the budget stage below when this screen carries text, and left empty when it does
    // not - which is a screen with no measurement rather than a screen whose measurement is unknown.
    std::vector<TextMeasurement> measurements;
    std::vector<DrawnText>       drawnText;

    // The working, as soon as there is any. A stage after this one may still refuse the screen, and
    // the box tree is exactly what an author needs to see when it does - so the IR is handed over
    // here rather than only on the success path, and refreshed below once the budgets are in.
    const auto captureIr = [&] {
        if (diagnosticIr != nullptr && layout.ok()) {
            *diagnosticIr = screenIrJson(recipe.id, screen, layout, measurements);
        }
    };
    captureIr();
    if (!layout.ok()) {
        diagnostics.insert(diagnostics.end(), layout.diagnostics.begin(), layout.diagnostics.end());
        return std::nullopt;
    }

    // An alarm region first: it refuses more than the verified-node rule does, and names itself (MDUX-X034).
    const SafetyResult patientBanners = checkPatientBanners(layout, recipe.source);
    if (!patientBanners.diagnostics.empty()) {
        diagnostics.insert(diagnostics.end(), patientBanners.diagnostics.begin(), patientBanners.diagnostics.end());
        return std::nullopt;
    }
    const SafetyResult screenLocks = checkScreenLocks(layout, recipe.source);
    if (!screenLocks.diagnostics.empty()) {
        diagnostics.insert(diagnostics.end(), screenLocks.diagnostics.begin(), screenLocks.diagnostics.end());
        return std::nullopt;
    }
    const SafetyResult alarmRegions = checkAlarmRegions(layout, recipe.source);
    if (!alarmRegions.ok()) {
        diagnostics.insert(diagnostics.end(), alarmRegions.diagnostics.begin(), alarmRegions.diagnostics.end());
        return std::nullopt;
    }

    // A verified node must not be covered by a later one (MEDUI-E072); this needs the rectangles, so it
    // cannot run with the annotation rules above.
    const SafetyResult covered = checkCoveredNodes(layout, recipe.source);
    if (!covered.ok()) {
        diagnostics.insert(diagnostics.end(), covered.diagnostics.begin(), covered.diagnostics.end());
        return std::nullopt;
    }
    const SafetyResult popups = checkPopups(layout, recipe.source);
    if (!popups.ok()) {
        diagnostics.insert(diagnostics.end(), popups.diagnostics.begin(), popups.diagnostics.end());
        return std::nullopt;
    }

    for (const ResolvedNode& node : layout.nodes) {
        if (node.component != "Image") {
            continue;
        }
        const auto sourceField = std::ranges::find_if(node.source.fields, [](const ast::Field& field) {
            return field.name == "source";
        });
        if (sourceField == node.source.fields.end() || sourceField->value == nullptr) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("Image '{}' reached layout without a source", node.id));
            return std::nullopt;
        }
        const std::string_view source   = sourceField->value->text;
        const auto             approval = std::ranges::find_if(imageApprovals, [&](const ms::ImagePackageApproval& candidate) {
            return candidate.packageId == source;
        });
        if (approval == imageApprovals.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("Image '{}' names '{}', which [images] does not approve", node.id, source));
            return std::nullopt;
        }
        if (node.bounds.width != static_cast<std::int64_t>(approval->width) || node.bounds.height != static_cast<std::int64_t>(approval->height)) {
            diagnostics.push_back(diagnose(
                   Code::ImageSizeMismatch,
                   recipe.source,
                   sourceField->value->position.line,
                   sourceField->value->position.column,
                   std::format("Image '{}' resolves to {}x{}, but package '{}' is intrinsically {}x{}",
                               node.id,
                               node.bounds.width,
                               node.bounds.height,
                               source,
                               approval->width,
                               approval->height),
                   "export the QOI at the exact component size; S1 performs no runtime scaling"));
            return std::nullopt;
        }
    }
    // A `RegionSelector`'s image is approved and sized as an `Image`'s is, above its caption band, and every region
    // lies inside it (#549). Collected rather than stopping at the first, so one compile names them all.
    for (const ResolvedNode& node : layout.nodes) {
        if (node.component != "RegionSelector") {
            continue;
        }
        const auto field = [&node](std::string_view name) -> const ast::Value* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() ? nullptr : found->value.get();
        };
        const ast::Value* const image   = field("image");
        const ast::Value* const regions = field("regions");
        if (image == nullptr || regions == nullptr) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("RegionSelector '{}' reached layout incomplete", node.id));
            return std::nullopt;
        }
        const auto approval = std::ranges::find(imageApprovals, std::string_view{image->text}, &ms::ImagePackageApproval::packageId);
        if (approval == imageApprovals.end()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   std::format("RegionSelector '{}' names '{}', which [images] does not approve", node.id, image->text));
            return std::nullopt;
        }
        const std::int64_t width  = approval->width;
        const std::int64_t height = approval->height;
        if (node.bounds.width != width || node.bounds.height != height + ms::regionCaptionHeight) {
            diagnostics.push_back(diagnose(Code::ImageSizeMismatch,
                                           recipe.source,
                                           image->position.line,
                                           image->position.column,
                                           std::format("RegionSelector '{}' resolves to {}x{}, but package '{}' is intrinsically {}x{} and the selected region's "
                                                       "name takes {}px below it",
                                                       node.id,
                                                       node.bounds.width,
                                                       node.bounds.height,
                                                       image->text,
                                                       width,
                                                       height,
                                                       ms::regionCaptionHeight),
                                           std::format("declare width: {}px; height: {}px;", width, height + ms::regionCaptionHeight)));
            return std::nullopt;
        }
        bool inside = true;
        for (const std::shared_ptr<ast::Value>& region : regions->list) {
            const std::int64_t x      = region->list[1]->size.pixels;
            const std::int64_t y      = region->list[2]->size.pixels;
            const std::int64_t across = region->list[3]->size.pixels;
            const std::int64_t down   = region->list[4]->size.pixels;
            // Subtracted from the extent: the written numbers are not trusted to add.
            if (x > width || y > height || across > width - x || down > height - y) {
                diagnostics.push_back(diagnose(Code::RegionOutsideImage,
                                               recipe.source,
                                               region->position.line,
                                               region->position.column,
                                               std::format("RegionSelector '{}': region '{}' at {},{} sized {}x{} leaves the {}x{} image '{}'",
                                                           node.id,
                                                           region->list[0]->text,
                                                           x,
                                                           y,
                                                           across,
                                                           down,
                                                           width,
                                                           height,
                                                           image->text)));
                inside = false;
            }
        }
        if (!inside) {
            return std::nullopt;
        }
    }
    const bool hasImage = std::ranges::any_of(layout.nodes, [](const ResolvedNode& node) {
        return node.component == "Image" || node.component == "RegionSelector";
    });
    if (!hasImage && !imageApprovals.empty()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen carries no Image or RegionSelector, so its recipe must not declare an [images] table");
        return std::nullopt;
    }

    // A mark is encoded here, and must fit its node with the quiet zone at one pixel a module or more
    // (#493, ADR-048).
    for (const ResolvedNode& node : layout.nodes) {
        const auto kind = ms::markKindFromWire(node.component);
        if (!kind.has_value()) {
            continue;
        }
        const auto field = [&node](std::string_view name) -> const ast::Value* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() ? nullptr : found->value.get();
        };
        const ast::Value* payload = field("payload");
        const ast::Value* member  = field(*kind == ms::MarkKind::QrCode ? "error_correction" : "symbology");
        if (payload == nullptr || member == nullptr) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("mark '{}' reached layout without a payload", node.id));
            continue;
        }
        const auto        encoded = encodeMark(*kind, payload->text, member->text);
        const std::string refusal = !encoded.has_value() ? std::format("{} '{}': {}", node.component, node.id, encoded.error())
                                    : ms::markModulePixels(*kind,
                                                           encoded->columns,
                                                           encoded->rows,
                                                           {.x      = 0,
                                                            .y      = 0,
                                                            .width  = static_cast<std::int32_t>(node.bounds.width),
                                                            .height = static_cast<std::int32_t>(node.bounds.height)})
                                          < 1
                                        ? std::format("{} '{}' resolves to {}x{}, and its grid of {} columns with the quiet zone does not fit",
                                                      node.component,
                                                      node.id,
                                                      node.bounds.width,
                                                      node.bounds.height,
                                                      encoded->columns)
                                        : std::string{};
        if (!refusal.empty()) {
            diagnostics.push_back(diagnose(Code::PayloadNotEncodable,
                                           recipe.source,
                                           payload->position.line,
                                           payload->position.column,
                                           refusal,
                                           "shorten the payload or widen the node"));
            return std::nullopt;
        }
    }

    // An Icon is drawn from the bitmap of exactly its size: nothing is scaled (ADR-036).
    for (const ResolvedNode& node : layout.nodes) {
        if (node.component != "Icon") {
            continue;
        }
        const auto field = std::ranges::find(node.source.fields, std::string_view{"icon"}, &ast::Field::name);
        if (field == node.source.fields.end() || field->value == nullptr) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("Icon '{}' reached layout without a symbol", node.id));
            return std::nullopt;
        }
        const std::string& id = field->value->text;
        std::string        sizes;
        bool               baked = false;
        for (const mdux::icon::Symbol& symbol : symbols) {
            if (symbol.id != id) {
                continue;
            }
            sizes += std::format("{}{}x{}", sizes.empty() ? "" : ", ", symbol.width, symbol.height);
            baked  = baked || (symbol.width == node.bounds.width && symbol.height == node.bounds.height);
        }
        if (!baked) {
            diagnostics.push_back(diagnose(Code::IconSizeUnbaked,
                                           recipe.source,
                                           field->value->position.line,
                                           field->value->position.column,
                                           std::format("Icon '{}' resolves to {}x{}, and symbol '{}' is baked at {}",
                                                       node.id,
                                                       node.bounds.width,
                                                       node.bounds.height,
                                                       id,
                                                       sizes),
                                           "use a baked size, or add a bitmap of this size to the symbol recipe"));
            return std::nullopt;
        }
    }
    // An IconButton takes the largest baked size that fits beside its label (ADR-044).
    for (const ResolvedNode& node : layout.nodes) {
        if (node.component != "IconButton") {
            continue;
        }
        const auto icon      = std::ranges::find(node.source.fields, std::string_view{"icon"}, &ast::Field::name);
        const auto placement = std::ranges::find(node.source.fields, std::string_view{"label_placement"}, &ast::Field::name);
        if (icon == node.source.fields.end() || icon->value == nullptr || placement == node.source.fields.end() || placement->value == nullptr) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("IconButton '{}' reached layout without a symbol", node.id));
            return std::nullopt;
        }
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        const auto                  written = mdux::medui::labelPlacementFromWire(placement->value->text).value_or(mdux::medui::LabelPlacement::Unspecified);
        if (iconButtonSymbol(symbols, icon->value->text, bounds, written) == nullptr) {
            const mdux::medui::NodeRect area = mdux::medui::iconButtonIconArea(bounds, written);
            diagnostics.push_back(diagnose(Code::IconSizeUnbaked,
                                           recipe.source,
                                           icon->value->position.line,
                                           icon->value->position.column,
                                           std::format("IconButton '{}' leaves {}x{} for its symbol, and no baked size of '{}' fits it",
                                                       node.id,
                                                       area.width,
                                                       area.height,
                                                       icon->value->text),
                                           "make the button larger, or add a smaller bitmap to the symbol recipe"));
            return std::nullopt;
        }
    }
    // Every symbol of a DeviceStatus fits its symbol area at a baked size, as an IconButton's does (ADR-081).
    for (const ResolvedNode& node : layout.nodes) {
        if (node.component != "DeviceStatus") {
            continue;
        }
        const auto icons = std::ranges::find(node.source.fields, std::string_view{"icons"}, &ast::Field::name);
        if (icons == node.source.fields.end() || icons->value == nullptr) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::format("DeviceStatus '{}' reached layout without symbols", node.id));
            return std::nullopt;
        }
        const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                           .y      = static_cast<std::int32_t>(node.bounds.y),
                                           .width  = static_cast<std::int32_t>(node.bounds.width),
                                           .height = static_cast<std::int32_t>(node.bounds.height)};
        const mdux::medui::NodeRect area = mdux::medui::deviceStatusIconArea(bounds);
        std::vector<mdux::medui::DeviceStatusSymbol> chosen;
        for (const auto& element : icons->value->list) {
            const mdux::icon::Symbol* const symbol =
                element == nullptr ? nullptr : iconButtonSymbol(symbols, element->text, bounds, mdux::medui::LabelPlacement::End);
            if (element != nullptr && symbol == nullptr) {
                diagnostics.push_back(diagnose(Code::IconSizeUnbaked,
                                               recipe.source,
                                               element->position.line,
                                               element->position.column,
                                               std::format("DeviceStatus '{}' leaves {}x{} for a symbol, and no baked size of '{}' fits it",
                                                           node.id,
                                                           area.width,
                                                           area.height,
                                                           element->text),
                                               "make the node taller, or add a smaller bitmap to the symbol recipe"));
                return std::nullopt;
            }
            if (symbol != nullptr) {
                chosen.push_back({.iconId      = element->text,
                                  .directional = symbol->directional,
                                  .width       = static_cast<std::uint16_t>(symbol->width),
                                  .height      = static_cast<std::uint16_t>(symbol->height),
                                  .rects       = symbol->rects});
            }
        }
        // Two ids can name one picture (ADR-081). One id used twice was reported by semantic analysis.
        const auto colors = std::ranges::find(node.source.fields, std::string_view{"colors"}, &ast::Field::name);
        const auto tintOf = [&](std::size_t state) -> std::string_view {
            if (colors == node.source.fields.end() || colors->value == nullptr || state >= colors->value->list.size()
                || colors->value->list[state] == nullptr) {
                return {};
            }
            return colors->value->list[state]->text;
        };
        for (std::size_t later = 1; later < chosen.size(); ++later) {
            for (std::size_t earlier = 0; earlier < later; ++earlier) {
                if (!mdux::medui::deviceStatusSymbolsLookAlike(chosen[earlier], chosen[later])) {
                    continue;
                }
                diagnostics.push_back(diagnose(tintOf(earlier) != tintOf(later) ? Code::ColorOnlyState : Code::DeviceStatesNotDistinct,
                                               recipe.source,
                                               node.source.position.line,
                                               node.source.position.column,
                                               std::format("DeviceStatus '{}': states {} and {} draw the same picture, '{}' and '{}'",
                                                           node.id,
                                                           earlier,
                                                           later,
                                                           chosen[earlier].iconId,
                                                           chosen[later].iconId),
                                               "give each state a symbol of its own drawing"));
                return std::nullopt;
            }
        }
    }
    const bool hasIcon = std::ranges::any_of(layout.nodes, [](const ResolvedNode& node) {
        return node.component == "Icon" || node.component == "IconButton" || node.component == "DeviceStatus";
    });
    if (!hasIcon && !iconApprovals.empty()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen carries no Icon, so its recipe must not declare an [icons] table");
        return std::nullopt;
    }

    const bool hasRange = std::ranges::any_of(layout.nodes, [](const ResolvedNode& node) {
        return ms::rangeKindFromWire(node.component).has_value() || node.component == "LimitEditor"
               || (node.component == "SweepWaveform" && calibratedSweep(node));
    });
    const bool templateHasUnit = std::ranges::any_of(recipe.numericTemplates, [](const NumericTemplate& rule) {
        return !rule.unit.empty();
    });
    if (!hasRange && !templateHasUnit && !recipe.unitTable.empty()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen carries no range control and no template with a unit, so its recipe must not declare a [units] table");
        return std::nullopt;
    }

    // A screen that draws text states how readable that text must be (ADR-033). No default: a figure
    // nobody wrote down would not appear in report.json, and nobody would have chosen it.
    const std::size_t beforeIndicators = diagnostics.size();
    checkIndicatorGeometry(layout, recipe.source, diagnostics);
    if (diagnostics.size() != beforeIndicators) {
        return std::nullopt;
    }

    // Samples cover every value the screen shows, and a Message or a locale-resolved clock (#496) needs them:
    // unbound it draws nothing, and the verifier would pass a frame that never held it.
    const auto isClock = [](const ResolvedNode& node) { return node.component == "Clock"; };
    // A date or time control (#489) is sampled too: unbound it draws nothing. Its one value is the date it
    // holds as YYYYMMDD, or the time as HHMM.
    const auto dated   = [](const ResolvedNode& node) { return ms::dateTimeKindFromWire(node.component).has_value(); };
    const auto duration = [](const ResolvedNode& node) { return ms::durationKindFromWire(node.component).has_value(); };
    const auto sampled  = [&dated, &duration](const ResolvedNode& node) {
        return node.component == "NumericDisplay" || node.component == "Message" || node.component == "ParameterTile"
               || node.component == "QuantityInput" || dated(node) || duration(node);
    };
    const auto drawable = [](const ResolvedNode& node, std::int64_t value) {
        const auto field = [&node](std::string_view name) -> const ast::Value* {
            const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
            return found == node.source.fields.end() ? nullptr : found->value.get();
        };
        if (const auto kind = ms::durationKindFromWire(node.component); kind.has_value()) {
            // A duration's sample is in milliseconds and is drawn running: the other run states are the verifier's own.
            const ast::Value* format = field("format");
            const auto        shape  = format == nullptr ? std::nullopt : ms::durationFormatFromWire(format->text);
            return shape.has_value() && ms::durationShown(*kind, *shape, ms::meaningOf(*kind), ms::DurationRun::Running, value).has_value();
        }
        if (node.component == "TimePicker") {
            const ast::Value* step    = field("step");
            const auto        length  = step == nullptr ? std::nullopt : ast::durationMs(*step);
            const auto        minutes = static_cast<std::int64_t>(length.has_value() ? *length / 60'000 : 1);
            return value >= 0 && value / 100 < 24 && value % 100 < 60 && minutes > 0 && value % 100 % minutes == 0;
        }
        const ast::Value* low   = field("min_date");
        const ast::Value* high  = field("max_date");
        const auto        date  = ms::decodeDate(value);
        const auto        first = low == nullptr ? std::nullopt : ms::dateFromWire(low->text);
        const auto        last  = high == nullptr ? std::nullopt : ms::dateFromWire(high->text);
        return date.has_value() && first.has_value() && last.has_value() && *date >= *first && *date <= *last;
    };
    const bool needsSamples = std::ranges::any_of(layout.nodes, [&dated, &duration](const ResolvedNode& node) {
        return duration(node) || dated(node) || node.component == "Message" || node.component == "ParameterTile" || node.component == "QuantityInput" || (node.component == "Clock" && std::ranges::any_of(node.source.fields, [](const ast::Field& field) {
                   return field.name == "format" && field.value != nullptr
                          && (field.value->text == "Time12" || field.value->text.starts_with("Date"))
                          && field.value->text != "DateTimeSeconds";
               }));
    });
    const auto refuseSamples = [&](std::string message) {
        report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, 0, std::move(message),
               "[samples] names every NumericDisplay, ParameterTile, QuantityInput, Message, Timer, Countdown, Stopwatch and date or time control once, and a "
               "clock exactly when the screen has a Clock");
    };
    if (needsSamples && !recipe.samples.has_value()) {
        refuseSamples("this screen has a Message, a ParameterTile, a QuantityInput, a duration display, a locale-resolved clock or a date or time control, and its recipe "
                      "declares no [samples]");
        return std::nullopt;
    }
    if (recipe.samples.has_value()) {
        const Samples& samples = *recipe.samples;
        for (const ResolvedNode& node : layout.nodes) {
            const auto held = std::ranges::count(samples.readings, node.id, &Samples::Reading::nodeId);
            if (sampled(node) && held != 1) {
                refuseSamples(std::format("[samples] names '{}' {} times", node.id, held));
                return std::nullopt;
            }
        }
        for (const Samples::Reading& reading : samples.readings) {
            const auto node = std::ranges::find(layout.nodes, reading.nodeId, &ResolvedNode::id);
            if (node == layout.nodes.end() || !sampled(*node) || (node->component == "NumericDisplay" && reading.values.size() != 1)
                || (node->component == "ParameterTile" && reading.values.size() != 3)
                || (node->component == "QuantityInput" && (reading.values.size() != 1 || reading.values.front() < 0))) {
                refuseSamples(std::format("[samples] entry '{}' is no NumericDisplay or QuantityInput with one value, ParameterTile with a value, low and high, or Message",
                                          reading.nodeId));
                return std::nullopt;
            }
            if (duration(*node) && (reading.values.size() != 1 || !drawable(*node, reading.values.front()))) {
                refuseSamples(std::format("[samples] entry '{}' is no number of milliseconds a running '{}' can show", reading.nodeId, node->component));
                return std::nullopt;
            }
            if (dated(*node) && (reading.values.size() != 1 || !drawable(*node, reading.values.front()))) {
                refuseSamples(std::format("[samples] entry '{}' is no date (YYYYMMDD) or time (HHMM) that '{}' can hold", reading.nodeId, node->component));
                return std::nullopt;
            }
        }
        if (std::ranges::any_of(layout.nodes, isClock) == samples.clock.empty()) {
            refuseSamples("[samples] declares a clock exactly when the screen has a Clock");
            return std::nullopt;
        }
    }

    const bool hasDrawnText = std::ranges::any_of(layout.nodes, [](const ResolvedNode& node) {
        // A `Scale` draws text only when it numbers its ticks.
        return drawsText(node.component) || (node.component == "Scale" && std::ranges::any_of(node.source.fields, [](const ast::Field& field) {
                   return field.name == "labels" && field.value != nullptr && field.value->text == "Major";
               }));
    });
    if (hasDrawnText && !recipe.contrast.has_value()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen draws text, and its recipe declares no [contrast] minimum",
               "add a [contrast] table with 'textCentiRatio' and 'safetyCriticalCentiRatio' (450 is 4.5:1)");
        return std::nullopt;
    }

    // The build's charset table, as views. Hoisted out of the budget block below because the package
    // builder resolves the same names through the same table (#297): the compile-time check that a
    // charset cannot escape the font and the run-time bound the artifact carries are two readings of
    // one table, and two tables is precisely how they would come to disagree.
    std::vector<DynamicTextRule> dynamicRules;
    dynamicRules.reserve(recipe.dynamicText.size());
    for (const DynamicText& rule : recipe.dynamicText) {
        dynamicRules.push_back(DynamicTextRule{.name = rule.name, .produces = rule.produces});
    }

    // 5. Text budgets, when there is anything to measure.
    if (measurable) {
        std::vector<LocaleText> localeTexts;
        localeTexts.reserve(locales.size());
        for (const LoadedLocale& locale : locales) {
            localeTexts.push_back(LocaleText{.package = &locale.package, .sidecar = locale.sidecar});
        }

        std::vector<NumericTemplateRule> templateRules;
        templateRules.reserve(recipe.numericTemplates.size());
        for (const NumericTemplate& rule : recipe.numericTemplates) {
            templateRules.push_back(NumericTemplateRule{.name = rule.name, .rendering = rule.rendering, .unit = rule.unit});
        }

        // A node's role needs a font, and a listed font needs a node: an unused one would be an input
        // the report names and the compiler never measured anything in.
        // A screen that names any role, Body included, is held to the governed table for Body too: its
        // `fontPackage` must be that font at that size. A screen that names none keeps whatever it lists.
        const bool                 namesARole = std::ranges::any_of(layout.nodes, [](const ResolvedNode& node) {
            return std::ranges::any_of(node.source.fields, [](const ast::Field& field) {
                return field.name == "typography";
            });
        });
        const ms::ThemeTypography& body       = ms::themeTypography.front();
        if ((namesARole || !roles.empty()) && (font->id != body.fontPackage || font->pixelSize != static_cast<std::uint32_t>(body.pixelSize))) {
            report(diagnostics,
                   Code::TypographyRoleUnserved,
                   std::string{recipePath},
                   0,
                   std::format("role 'Body' is the font '{}' at {}px, and [text] 'fontPackage' is '{}' at {}px",
                               body.fontPackage,
                               body.pixelSize,
                               font->id,
                               font->pixelSize));
            return std::nullopt;
        }

        std::vector<bool> used(roles.size(), false);
        bool              unserved{false};
        for (const ResolvedNode& node : layout.nodes) {
            for (const ast::Field& field : node.source.fields) {
                if (field.name != "typography" || field.value == nullptr || field.value->text == ms::themeTypography.front().token) {
                    continue;
                }
                const auto role = std::ranges::find(roles, field.value->text, &LoadedRole::token);
                if (role == roles.end()) {
                    report(diagnostics,
                           Code::TypographyRoleUnserved,
                           recipe.source,
                           field.value->position.line,
                           std::format("'{}' is drawn in '{}', and the recipe lists no font for that role", node.id, field.value->text));
                    unserved = true;
                } else {
                    used[static_cast<std::size_t>(role - roles.begin())] = true;
                }
            }
        }
        if (unserved) {
            return std::nullopt;
        }
        for (std::size_t index = 0; index < roles.size(); ++index) {
            if (!used[index]) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       0,
                       std::format("[text] lists a font for '{}', and no component of this screen is drawn in it", roles[index].token));
                return std::nullopt;
            }
        }

        std::vector<RoleFont> roleFonts;
        roleFonts.reserve(roles.size());
        for (const LoadedRole& role : roles) {
            roleFonts.push_back(RoleFont{.role = role.token, .font = &role.font});
        }

        const TextBudgetResult budgets = checkTextBudgets(layout,
                                                          recipe.source,
                                                          {.patient          = recipe.patient.has_value() ? &*recipe.patient : nullptr,
                                                           .font             = &*font,
                                                           .locales          = localeTexts,
                                                           .dynamicText      = dynamicRules,
                                                           .numericTemplates = templateRules,
                                                           .units            = units.units,
                                                           .roleFonts        = roleFonts});
        if (!budgets.diagnostics.empty()) {
            diagnostics.insert(diagnostics.end(), budgets.diagnostics.begin(), budgets.diagnostics.end());
            return std::nullopt;
        }
        // Kept for the IR (#265). `TextBudgetResult::measurements` is what a `MEDUI-E050` was
        // measured against, and a compiler that discarded it would leave an author inferring the
        // extent that failed from the diagnostic's prose.
        measurements = budgets.measurements;
        drawnText    = budgets.drawn;
        dates        = budgets.dates;
        patients     = budgets.patients;

        std::vector<KeyboardLocaleInput> keyboardLocales;
        for (const mdux::text::TextPackage& text : textPackages) {
            keyboardLocales.push_back({.locale = text.locale, .numberFormat = text.numberFormat});
        }
        KeyboardResult resolved = resolveKeyboards(layout,
                                                   recipe.source,
                                                   {.font = &*font, .locales = keyboardLocales, .layouts = keyboardLayouts, .charsets = dynamicRules});
        if (!resolved.diagnostics.empty()) {
            diagnostics.insert(diagnostics.end(), resolved.diagnostics.begin(), resolved.diagnostics.end());
            return std::nullopt;
        }
        keyboards = std::move(resolved.keyboards);
        drawnText.insert(drawnText.end(), std::make_move_iterator(resolved.drawn.begin()), std::make_move_iterator(resolved.drawn.end()));
        // A listed layout nothing names would be an input the report records and no check ever read.
        for (const std::string& name : recipe.keyboardNames) {
            if (std::ranges::none_of(keyboards, [&](const ResolvedKeyboard& keyboard) { return keyboard.layout == name; })) {
                report(diagnostics,
                       Code::RecipeMissingMember,
                       std::string{recipePath},
                       0,
                       std::format("[keyboards] lists '{}', and no Keyboard of this screen names it", name));
                return std::nullopt;
            }
        }
        captureIr();
    }

    // The budget the recipe declared has to be usable for the screen that came out of the solver.
    // `ScreenPackage::validate()` refuses an empty budget on a screen with nodes - the first
    // rectangle would be turned away and the frame would silently be blank - and `buildPackage()`
    // treats a schema failure as a compiler bug and throws. So the recipe is told here, where it can
    // still be corrected.
    if (!layout.nodes.empty() && (recipe.budget.maxVertices == 0 || recipe.budget.maxIndices == 0 || recipe.budget.maxCommands == 0)) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               std::format("the budget is empty and this screen resolves to {} nodes", layout.nodes.size()),
               "a screen with nodes needs room for at least one rectangle, or every draw call it makes is refused");
        return std::nullopt;
    }

    // 6. Goldens, from the resolved screen. Called rather than re-derived: ADR-012 decision 4 makes
    //    one implementation of the predicate, applied once, the thing that guarantees completeness.
    const std::vector<GoldenReference> goldens = collectGoldens(layout);

    // The sheet, only for a screen with a role besides Body: `Body` first, then the roles in the
    // governed table's order, each on the pages that follow the previous one's.
    std::vector<ms::FontApproval> sheetFonts;
    std::vector<std::string_view> sheetRoles;
    ms::FontSheet                 fontSheet{};
    if (!roles.empty()) {
        std::uint32_t nextPage{0};
        const auto    add = [&](std::string_view token, const mdux::font::FontPackage& sheetFont) {
            sheetRoles.push_back(token);
            sheetFonts.push_back(ms::FontApproval{.packageId    = sheetFont.id,
                                                  .pixelSize    = sheetFont.pixelSize,
                                                  .firstPage    = nextPage,
                                                  .pageCount    = sheetFont.atlas.pageCount,
                                                  .layoutSha256 = mdux::font::layoutDigest(sheetFont)});
            nextPage += sheetFont.atlas.pageCount;
        };
        add(ms::themeTypography.front().token, *font);
        for (const LoadedRole& role : roles) {
            add(role.token, role.font);
        }
        fontSheet = {.pageWidth = font->atlas.width, .pageHeight = font->atlas.height, .fonts = sheetFonts};
    }

    // 7. The compiled screen and its bytes.
    std::vector<NumericTemplateRule> compiledTemplates;
    compiledTemplates.reserve(recipe.numericTemplates.size());
    for (const NumericTemplate& rule : recipe.numericTemplates) {
        compiledTemplates.push_back(NumericTemplateRule{.name = rule.name, .rendering = rule.rendering, .unit = rule.unit});
    }
    // A calibrated grid is drawn at the panel's pitch (ADR-078): without it there is no millimetre to draw.
    if (!recipe.pixelPitchMicrometres.has_value() && std::ranges::any_of(layout.nodes, [](const ResolvedNode& node) {
            return node.component == "SweepWaveform" && calibratedSweep(node);
        })) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               "this screen has a calibrated waveform grid, and its recipe declares no [panel]",
               "add [panel] with 'pixelPitchMicrometres'");
        return std::nullopt;
    }
    // A waveform's channels, marker and grid fit its rectangle, at the declared scale (ADR-078): the grid is
    // never drawn at another one.
    for (const ResolvedNode& node : layout.nodes) {
        const auto sweep = sweepGeometry(node, recipe.pixelPitchMicrometres, units.units);
        if (!sweep.has_value()) {
            continue;
        }
        const ms::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                  .y      = static_cast<std::int32_t>(node.bounds.y),
                                  .width  = static_cast<std::int32_t>(node.bounds.width),
                                  .height = static_cast<std::int32_t>(node.bounds.height)};
        if (ms::sweepFits(*sweep, bounds)) {
            continue;
        }
        const bool calibrated = sweep->grid == ms::WaveformGrid::Calibrated;
        report(diagnostics,
               calibrated ? Code::SweepCalibrationUnfit : Code::LayoutOverflow,
               recipe.source,
               node.source.position.line,
               calibrated ? std::format("'{}' is {}x{}px; {} channel(s) of a {} ms sweep need {} columns and a grid square of {}px, and the node does "
                                        "not hold them with an erase_bar of {}px",
                                        node.id,
                                        bounds.width,
                                        bounds.height,
                                        sweep->streamSources.size(),
                                        sweep->sweepMs,
                                        ms::sweepColumns(*sweep, 0),
                                        ms::sweepSquarePixels(*sweep),
                                        sweep->eraseBar)
                          : std::format("'{}' is {}x{}px, which does not hold {} channel(s) with an erase_bar of {}px",
                                        node.id,
                                        bounds.width,
                                        bounds.height,
                                        sweep->streamSources.size(),
                                        sweep->eraseBar));
        return std::nullopt;
    }
    ScreenDocument          document = buildPackage(layout,
                                                    {.id                    = recipe.id,
                                                     .budget                = recipe.budget,
                                                     .approvedTextPackages  = approvals,
                                                     .approvedImagePackages = imageApprovals,
                                                     .approvedThemes        = themeApprovals,
                                                     .charsets              = dynamicRules,
                                                     .numericTemplates      = compiledTemplates,
                                                     .approvedIconPackages  = iconApprovals,
                                                     .symbols               = symbols,
                                                     .units                 = units.units,
                                                     .keyboards             = keyboards,
                                                     .pixelPitchMicrometres = recipe.pixelPitchMicrometres,
                                                     .dates                 = dates,
                                                     .patients              = patients,
                                                     .fontSheet             = fontSheet,
                                                     .fontRoles             = sheetRoles,
                                                     .labelFont             = font.has_value() ? &*font : nullptr,
                                                     .texts                 = textPackages,
                                                     .roles                 = recipe.accessRoles,
                                                     .role                  = recipe.activeRole});
    // The focus order and its directional tables, measured from the compiled rectangles (ADR-060).
    {
        std::vector<cli::Diagnostic> unordered;
        const FocusPlan              plan = planFocus(screen, document.package(), recipe.source, unordered);
        if (!unordered.empty()) {
            diagnostics.insert(diagnostics.end(), unordered.begin(), unordered.end());
            return std::nullopt;
        }
        document.setFocus(plan.order, plan.initial, plan.neighbours, plan.mirroredNeighbours);
    }
    document.requireStatedQuality(recipe.requiresStatedQuality);
    // The closed list of values a host must bind, one per node that reads a bound value (ADR-094 decision 4).
    if (recipe.requiresSnapshot) {
        const std::vector<ms::RequiredSlot> slots = requiredSlotsOf(document.package());
        if (slots.empty()) {
            report(diagnostics, Code::RecipeMissingMember, std::string{recipePath}, recipe.requiresSnapshotLine,
                   "[snapshot] requires a snapshot of a screen on which no node reads a bound value",
                   "remove the table: there is nothing a host could fail to bind");
            return std::nullopt;
        }
        document.setRequiredSlots(slots);
    }
    // Semantic analysis has refused any other screen annotation, and this one without a banner (ADR-082).
    document.declarePatientData(std::ranges::find(screen.annotations, std::string{"patient_data"}, &ast::Annotation::name)
                                != screen.annotations.end());
    const ms::ScreenPackage package = document.package();

    // Every node at its fullest must fit the budget the recipe declares (ADR-068): the data and the states
    // arrive at run time, and the frame that fills a screen must not be the first to find out. The words are
    // counted here, from the approved text packages; everything else `mdux.medui.cost` reads from the
    // compiled payload, which is the same function the runtime asks.
    {
        std::vector<std::uint32_t> bounds;
        bounds.reserve(package.nodes.size());
        for (const ms::CompiledNode& node : package.nodes) {
            bounds.push_back(glyphBound(node, textPackages));
        }
        for (std::size_t index = 0; index < bounds.size(); ++index) {
            document.setGlyphBound(index, bounds[index]);
        }
    }
    if (!ms::budgetHolds(package)) {
        const mdux::draw::PrimitiveCost need = ms::screenCost(package);
        const ms::CompiledNode&         most = *std::ranges::max_element(package.nodes, {}, [](const ms::CompiledNode& node) {
            return ms::nodeCost(node).vertices;
        });
        report(diagnostics,
               Code::BudgetBelowWorstCase,
               std::string{recipePath},
               0,
               std::format("the screen needs {} vertices, {} indices and {} commands with every value, page and state at its fullest, beyond the declared budget of {}, {} and {}; its heaviest node is '{}' with {} vertices",
                           need.vertices,
                           need.indices,
                           need.commands,
                           recipe.budget.maxVertices,
                           recipe.budget.maxIndices,
                           recipe.budget.maxCommands,
                           most.id,
                           ms::nodeCost(most).vertices),
               "raise [budget] in the recipe, or put less on the screen: fewer rows a page, points, alarm rows or nodes");
        return std::nullopt;
    }

    // 8. Contrast, over the compiled package so that the colours resolve through the same
    //    `ThemeBinding` a device selects with: the governed palette an unbound frame draws, then every
    //    approved theme.
    if (hasDrawnText) {
        std::vector<mdux::theme::ThemePackage> themePackages;
        themePackages.reserve(loadedThemes->size());
        for (const LoadedTheme& theme : *loadedThemes) {
            themePackages.push_back(theme.package);
        }
        std::vector<cli::Diagnostic> illegible = checkContrast(package, layout, *recipe.contrast, themePackages, recipe.source);
        if (!illegible.empty()) {
            diagnostics.insert(diagnostics.end(), illegible.begin(), illegible.end());
            return std::nullopt;
        }
    }

    // 8b. Every rectangle a press can resolve to, in millimetres on the declared panel (ADR-049).
    if (!touchTargets(package).empty()) {
        if (!recipe.pixelPitchMicrometres.has_value() || !recipe.touchProfile.has_value()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   "this screen has a touch target, and its recipe does not declare both [panel] and [touch]",
                   "add [panel] with 'pixelPitchMicrometres' and [touch] with 'profile' ('standard' or 'gloved')");
            return std::nullopt;
        }
        std::vector<cli::Diagnostic> small =
            checkTouchTargets(package, safetyCriticalNodes(layout), *recipe.pixelPitchMicrometres, *recipe.touchProfile, recipe.source);
        if (!small.empty()) {
            diagnostics.insert(diagnostics.end(), small.begin(), small.end());
            return std::nullopt;
        }
    }

    // 8c. Every text, in the font and locale it is drawn in, at the declared viewing distance (ADR-050).
    //     The fonts it points into are the ones the budget stage measured, still loaded here.
    if (!drawnText.empty()) {
        if (!recipe.pixelPitchMicrometres.has_value() || !recipe.viewingDistanceMillimetres.has_value()) {
            report(diagnostics,
                   Code::RecipeMissingMember,
                   std::string{recipePath},
                   0,
                   "this screen draws text, and its recipe does not declare both [panel] and [viewing]",
                   "add [panel] with 'pixelPitchMicrometres' and [viewing] with 'distanceMillimetres'");
            return std::nullopt;
        }
        std::vector<std::string> strict = safetyCriticalNodes(layout);
        for (const ms::CompiledNode& node : package.nodes) {
            // A therapy quantity is read back and answered at the safety-critical minimum (ADR-076).
            if (ms::isCriticalControl(node.payload) || std::holds_alternative<ms::QuantitySpec>(node.payload)
                || std::holds_alternative<ms::LimitSpec>(node.payload)) {
                strict.emplace_back(node.id);
            }
        }
        std::vector<cli::Diagnostic> illegible =
            checkLegibility(drawnText, strict, *recipe.pixelPitchMicrometres, *recipe.viewingDistanceMillimetres, recipe.source);
        if (!illegible.empty()) {
            diagnostics.insert(diagnostics.end(), illegible.begin(), illegible.end());
            return std::nullopt;
        }
    }

    // 9. No state set told apart by colour alone (ADR-034), in what each approved locale actually draws.
    if (measurable) {
        std::vector<LocaleText> carriers;
        carriers.reserve(locales.size());
        for (const LoadedLocale& locale : locales) {
            carriers.push_back(LocaleText{.package = &locale.package, .sidecar = locale.sidecar});
        }
        std::vector<cli::Diagnostic> colourOnly = checkStateCarriers(package, layout, *font, carriers, recipe.source);
        if (!colourOnly.empty()) {
            diagnostics.insert(diagnostics.end(), colourOnly.begin(), colourOnly.end());
            return std::nullopt;
        }
    }

    CompileOutputs outputs;
    outputs.packageJson = writePackage(package);
    outputs.goldensJson = writeGoldens(goldens);
    outputs.screenId    = recipe.id;
    outputs.nodeCount   = package.nodes.size();
    outputs.goldenCount = goldens.size();
    // Built on every compile rather than only when `--dump-ir` asks, so a dump describes *this*
    // compile rather than what a second one would - see `Ir.cppm`. It costs one JSON document per
    // screen and is not written anywhere unless a caller asks for it.
    outputs.irJson = screenIrJson(recipe.id, screen, layout, measurements);

    evidence::BakeReport bakeReport;
    bakeReport.tool        = std::string{compilerToolName};
    bakeReport.toolVersion = MDUX_TOOL_VERSION;
    bakeReport.recipe      = fileRecord(std::string{recipePath}, recipeBytes);
    bakeReport.inputs      = std::move(inputs);
    bakeReport.options     = recipe.toOptions();
    // Which nodes the stricter minimum applies to is a property of the source, which the compiled
    // package does not carry; mdux-verify-ui reads it here to hold the rendered frame to it.
    if (recipe.contrast.has_value()) {
        std::vector<evidence::json::Value> ids;
        for (const std::string& id : safetyCriticalNodes(layout)) {
            ids.push_back(evidence::json::Value::string(id));
        }
        evidence::json::Value options = evidence::json::Value::emptyObject();
        for (const evidence::json::Member& member : bakeReport.options.members()) {
            evidence::json::Value value = member.value;
            if (member.key == "contrast" && !value.set("safetyCriticalNodes", evidence::json::Value::array(ids)).has_value()) {
                throw std::logic_error("canonical JSON refused the safety-critical node list");
            }
            if (member.key == "samples" && !value.set("readings", sampledReadings(recipe, layout)).has_value()) {
                throw std::logic_error("canonical JSON refused the sample readings");
            }
            if (!options.set(member.key, std::move(value)).has_value()) {
                throw std::logic_error("canonical JSON refused a recipe option");
            }
        }
        bakeReport.options = std::move(options);
    }
    // report.json is deliberately absent from its own outputs: a file cannot carry its own digest,
    // for the same reason ADR-007 gives for there being no commit SHA in one.
    bakeReport.outputs = {fileRecord("goldens.json", asBytes(outputs.goldensJson)), fileRecord("package.json", asBytes(outputs.packageJson))};

    auto reportText = bakeReport.write();
    if (!reportText.has_value()) {
        report(diagnostics,
               Code::RecipeMissingMember,
               std::string{recipePath},
               0,
               std::format("the bake report is not valid: {}", evidence::describe(reportText.error())));
        return std::nullopt;
    }
    outputs.reportJson = std::move(*reportText);

    return outputs;
}

// ---------------------------------------------------------------------------
// write() / verify()
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] bool writeText(const std::filesystem::path& path, const std::string& text, std::vector<cli::Diagnostic>& diagnostics) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    if (!file) {
        report(diagnostics, Code::SourceUnreadable, displayPath(path), 0, "cannot open for writing");
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) {
        report(diagnostics, Code::SourceUnreadable, displayPath(path), 0, "write failed");
        return false;
    }
    return true;
}

[[nodiscard]] bool matches(const std::filesystem::path& path, const std::string& expected, std::vector<cli::Diagnostic>& diagnostics) {
    const std::optional<std::vector<std::byte>> committed = readFile(path);
    if (!committed.has_value()) {
        report(diagnostics, Code::SourceUnreadable, displayPath(path), 0, "the committed artifact could not be read");
        return false;
    }
    if (textOf(*committed) != expected) {
        report(diagnostics,
               Code::RecipeMissingMember,
               displayPath(path),
               0,
               "the committed artifact differs from what this compiler produces",
               "run `cmake --build <dir> --target mdux-bake-update` and review the diff; do not hand-edit generated/");
        return false;
    }
    return true;
}

}  // namespace

bool write(const CompileOutputs& outputs, const std::filesystem::path& outputDir, std::vector<cli::Diagnostic>& diagnostics) {
    std::error_code code;
    std::filesystem::create_directories(outputDir, code);
    if (code) {
        report(diagnostics, Code::SourceUnreadable, displayPath(outputDir), 0, std::format("cannot create the output directory: {}", code.message()));
        return false;
    }

    // All three, unconditionally. ADR-012 declares each an add_custom_command OUTPUT, so a compiler
    // that skipped `goldens.json` for a screen with nothing to pin would break the build rather than
    // produce a smaller artifact.
    bool ok = writeText(outputDir / "package.json", outputs.packageJson, diagnostics);
    ok      = writeText(outputDir / "goldens.json", outputs.goldensJson, diagnostics) && ok;
    ok      = writeText(outputDir / "report.json", outputs.reportJson, diagnostics) && ok;
    return ok;
}

bool verify(const CompileOutputs&         outputs,
            const std::filesystem::path&  packagePath,
            const std::filesystem::path&  goldensPath,
            const std::filesystem::path&  reportPath,
            std::vector<cli::Diagnostic>& diagnostics) {
    bool ok = matches(packagePath, outputs.packageJson, diagnostics);
    ok      = matches(goldensPath, outputs.goldensJson, diagnostics) && ok;
    ok      = matches(reportPath, outputs.reportJson, diagnostics) && ok;
    return ok;
}

}  // namespace mdux::tools::medui
