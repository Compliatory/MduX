// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for what the compiler refuses in a date or time control's source (#489).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-055 Date and time entry resolved per locale
// LLM: Read analyzeDateTime() in tools/medui/Semantic.cpp. A date literal is lexed as a name, so an
//      impossible one is refused by its domain (MEDUI-E033), not by the parser.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.medui.compile;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.package;
import mdux.tools.medui.parser;
import mdux.tools.medui.semantic;

#include "../framework/SpecLabBridge.hpp"
#include "../framework/TemporaryDirectory.hpp"

namespace {

namespace md = mdux::tools::medui;
namespace ms = mdux::medui;

[[nodiscard]] std::string contentsOf(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", path.string());
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

const mdux::spec::Register dateSourceRefusals{
    "An impossible date, a backwards range, a foreign format and an uneven step are refused (#489)", "evidence-unit", [] {
        return speclab::Test("medui-date-compile-refusals")
            .Given("a DatePicker and a TimePicker with one thing wrong at a time", [] {})
            .When("each screen is analysed", [] {})
            .Then("each fault is the one diagnostic reported", [] {
                mdux::spec::Checks                    checks;
                const std::array<std::string_view, 1> themes{"Theme.Colors.Title"};
                const auto codes = [&](std::string_view node) {
                    const std::string source = std::format("Screen D {{\n layout: Vertical {{ spacing: 0px; padding: 0px; }}\n {}\n}}\n", node);
                    const md::ParseResult parsed = md::parse(source, "dates.medui");
                    speclab::core::Assertions::require(parsed.screen.has_value(), "the screen parses");
                    return md::analyze(*parsed.screen, "dates.medui", md::SemanticInputs{.themeTokens = themes, .locales = md::LocalePolicy::Skipped})
                        .diagnostics;
                };
                const auto picker = [&](std::string_view low, std::string_view high, std::string_view format) {
                    return codes(std::format("DatePicker {{ id: d; width: 300px; height: 120px; source: \"D\"; requirement: \"R\"; min_date: {}; "
                                             "max_date: {}; format: {}; color: Theme.Colors.Title; }}",
                                             low,
                                             high,
                                             format));
                };
                const auto only = [](const std::vector<mdux::tools::cli::Diagnostic>& found, md::Code code) {
                    return found.size() == 1 && found.front().code == md::id(code);
                };
                checks.expect(picker("2026-01-01", "2027-12-31", "DateNumeric").empty(), "a complete picker is accepted");
                checks.expect(only(picker("2026-02-30", "2027-12-31", "DateNumeric"), md::Code::FieldValueKind), "30 February is no date");
                checks.expect(only(picker("2027-01-01", "2026-12-31", "DateNumeric"), md::Code::RangeInconsistent), "min_date after max_date");
                checks.expect(only(picker("2026-01-01", "2027-12-31", "TimeSeconds"), md::Code::NamedValueOutsideSet), "a clock format on a date");
                const auto time = [&](std::string_view step) {
                    return codes(std::format("TimePicker {{ id: t; width: 100px; height: 120px; source: \"T\"; requirement: \"R\"; format: Time12; "
                                             "step: {}; color: Theme.Colors.Title; }}",
                                             step));
                };
                checks.expect(time("15 min").empty(), "a quarter hour");
                checks.expect(only(time("7 min"), md::Code::RangeInconsistent), "a step that does not divide an hour");
                checks.expect(only(time("30 s"), md::Code::RangeInconsistent), "a step under a minute");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register committedScheduleResolvesEachLocale{
    "The committed schedule screen resolves field order and first day of week per locale (#489)", "evidence-unit", [] {
        return speclab::Test("medui-date-committed-locales")
            .Given("the committed schedule-panel recipe and its four approved locales", [] {})
            .When("it is compiled, read back, and compiled again with one locale's first day removed", [] {})
            .Then("each locale keeps its own order and first day, and a missing one is refused", [] {
                mdux::spec::Checks             checks;
                const std::filesystem::path    repo{MDUX_REPO_ROOT};
                mdux::test::TemporaryDirectory root{"mdux-meduic-schedule"};
                for (const std::string_view relative : {"generated/font/dejavu-ui",
                                                        "generated/text/schedule-panel-en-us",
                                                        "generated/text/schedule-panel-fr-fr",
                                                        "generated/text/schedule-panel-ru-ru",
                                                        "generated/text/schedule-panel-vi-vn",
                                                        "generated/theme/light",
                                                        "generated/theme/dark",
                                                        "generated/theme/high-contrast",
                                                        "recipes/screen/schedule-panel"}) {
                    std::filesystem::create_directories((root.path() / relative).parent_path());
                    std::filesystem::copy(repo / relative, root.path() / relative, std::filesystem::copy_options::recursive);
                }
                const std::string recipeText = contentsOf(repo / "recipes/screen/schedule-panel.toml");
                const auto        recipeBytes = std::as_bytes(std::span{recipeText.data(), recipeText.size()});
                std::vector<mdux::tools::cli::Diagnostic> diagnostics;
                const auto recipe = md::parseRecipe(recipeText, "recipes/screen/schedule-panel.toml", diagnostics);
                speclab::core::Assertions::require(recipe.has_value(), "the committed recipe parses");
                const auto outputs = md::run(*recipe, "recipes/screen/schedule-panel.toml", recipeBytes, root.path(), diagnostics);
                speclab::core::Assertions::require(outputs.has_value(), "it compiles: {}", diagnostics.empty() ? "" : diagnostics.front().message);

                const std::string committed = contentsOf(repo / "generated/screen/schedule-panel/package.json");
                const auto        read      = md::readPackage(committed, "package.json");
                speclab::core::Assertions::require(read.ok(), "the committed package reads back");
                const ms::ScreenPackage package = read.document.package();
                checks.expect(md::writePackage(package) == committed, "and writes the same bytes");
                std::size_t controls = 0;
                for (const ms::CompiledNode& node : package.nodes) {
                    const auto* date = std::get_if<ms::DateTimeSpec>(&node.payload);
                    if (date == nullptr) {
                        continue;
                    }
                    ++controls;
                    for (const ms::DateLocale& locale : date->locales) {
                        const bool monthFirst = locale.locale == "en-US";
                        checks.expect(locale.firstWeekday == (monthFirst ? 6 : 0), std::format("{}: first day of week in {}", node.id, locale.locale));
                        if (date->kind == ms::DateTimeKind::DatePicker) {
                            checks.expect(locale.order[0] == (monthFirst ? ms::DateField::Month : ms::DateField::Day)
                                              && locale.order[1] == (monthFirst ? ms::DateField::Day : ms::DateField::Month)
                                              && locale.order[2] == ms::DateField::Year,
                                          std::format("{}: field order in {}", node.id, locale.locale));
                        }
                    }
                    checks.expect(date->locales.size() == 4, "all four approved locales");
                }
                checks.expect(controls == 3, "a picker of each kind and a calendar");

                const std::filesystem::path text    = root.path() / "generated/text/schedule-panel-en-us/package.json";
                std::string                 without = contentsOf(text);
                const std::string_view      member  = "  \"firstWeekday\": 6,\n";
                const auto                  at      = without.find(member);
                speclab::core::Assertions::require(at != std::string::npos, "the en-US package states its first day");
                without.erase(at, member.size());
                std::ofstream{text, std::ios::binary} << without;
                std::vector<mdux::tools::cli::Diagnostic> refused;
                const auto missing = md::run(*recipe, "recipes/screen/schedule-panel.toml", recipeBytes, root.path(), refused);
                checks.expect(!missing.has_value() && !refused.empty() && refused.front().code == md::id(md::Code::LocaleRenderingMissing),
                              std::format("a locale with no first day is MDUX-X017, got '{}'", refused.empty() ? "" : refused.front().message));
                checks.raise();
            })
            .Execute();
    }};

}  // namespace
