// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling range controls (#450): every refusal, the unit table and the round trip.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-038 Range controls over a baked unit table
// LLM: Every MDUX-X007 case has its own line, matched by a phrase of its message. The unit table admits
//      one unit per quantity: that scenario is the control the risk file names, so do not relax it.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.check;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;
import mdux.tools.unitbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md   = mdux::tools::medui;
namespace unit = mdux::tools::unitbake;
namespace cli  = mdux::tools::cli;
namespace ms   = mdux::medui;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/RangeProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/range-probe.toml";

struct Fields {
    std::string_view component = "Slider";
    std::string_view minimum   = "0";
    std::string_view maximum   = "30";
    std::string_view step      = "1";
    std::string_view unitName  = "mmHg";
    std::string_view extra     = "";
    int              width     = 400;
};

[[nodiscard]] std::string screenWith(const Fields& fields) {
    const std::string_view sources = fields.component == "RangeSlider" ? "low_source: \"L\"; high_source: \"H\";" : "source: \"S\";";
    return std::format("Screen RangeProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 200px;\n"
                       "    {} {{ id: range; width: {}px; height: 96px; requirement: \"REQ-1\"; {}\n"
                       "        min: {}; max: {}; step: {}; unit: unit(\"{}\"); color: Theme.Colors.Title; {}\n    }}\n}}\n",
                       fields.component,
                       fields.width,
                       sources,
                       fields.minimum,
                       fields.maximum,
                       fields.step,
                       fields.unitName,
                       fields.extra);
}

[[nodiscard]] std::string recipe(bool withUnits) {
    std::string text = std::format("[package]\nid = \"range-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 200\n\n", probeSource);
    text            += "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 32\n\n";
    text            += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    text            += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/range-panel-en-us/package.json\", "
                       "\"generated/text/range-panel-fr-fr/package.json\", "
                       "\"generated/text/range-panel-ru-ru/package.json\", \"generated/text/range-panel-vi-vn/package.json\"]\n";
    if (withUnits) {
        text += "\n[units]\ntable = \"generated/unit/ui-units/package.json\"\n";
    }
    return text;
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] std::size_t coded(std::string_view code, std::string_view needle = {}) const {
        return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == code && diagnostic.message.contains(needle);
        }));
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, bool withUnits = true) {
    Compiled          result;
    const std::string recipeText = recipe(withUnits);
    const auto        parsed     = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipeText}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen or a unit table", [] {})
        .When("it is compiled or baked", [] {})
        .Then("the range rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register inconsistent{"Each way a range can contradict itself is MDUX-X007", "evidence-unit", [] {
                                            return scenario("medui-range-inconsistent", [](mdux::spec::Checks& checks) {
                                                const std::initializer_list<std::pair<std::string_view, Fields>> cases{
                                                    {                       "min equals max",                   {.minimum = "30", .maximum = "30"}},
                                                    {                        "min above max",                   {.minimum = "31", .maximum = "30"}},
                                                    {                          "a zero step",                                        {.step = "0"}},
                                                    {                      "a negative step",                                       {.step = "-1"}},
                                                    {"a step that does not divide the range",                                        {.step = "7"}},
                                                    {                          "mixed kinds",                                   {.minimum = "0.0"}},
                                                    {                "mixed fraction digits", {.minimum = "0.0", .maximum = "3.00", .step = "0.5"}},
                                                };
                                                for (const auto& [name, fields] : cases) {
                                                    const md::CheckResult linted = md::checkScreen(screenWith(fields), "range.medui");
                                                    const auto found = std::ranges::count_if(linted.diagnostics, [](const cli::Diagnostic& diagnostic) {
                                                        return diagnostic.code == "MDUX-X007";
                                                    });
                                                    checks.expect(!linted.ok() && found >= 1, std::format("the lint refuses {}", name));
                                                    const Compiled built = compile(screenWith(fields));
                                                    checks.expect(!built.outputs && built.coded("MDUX-X007") >= 1,
                                                                  std::format("the build refuses {}, got {}", name, built.first()));
                                                }
                                            });
                                        }};

const mdux::spec::Register unknownNames{
    "An unknown unit, an unknown wrap policy and a missing table are refused",
    "evidence-unit",
    [] {
        return scenario("medui-range-unknown", [](mdux::spec::Checks& checks) {
            const Compiled unknown = compile(screenWith({.unitName = "kPa"}));
            checks.expect(!unknown.outputs && unknown.coded("MEDUI-E035", "kPa") == 1, std::format("kPa is not in the table, got {}", unknown.first()));
            const Compiled policy = compile(screenWith({.component = "Stepper", .extra = "wrap: Bounce;"}));
            checks.expect(!policy.outputs && policy.coded("MEDUI-E034") == 1, std::format("Bounce is not a policy, got {}", policy.first()));
            const Compiled silent = compile(screenWith({.component = "Stepper"}));
            checks.expect(!silent.outputs && silent.coded("MEDUI-E012") == 1, std::format("a Stepper states its policy, got {}", silent.first()));
            const Compiled tableless = compile(screenWith({}), false);
            checks.expect(!tableless.outputs && tableless.coded("MEDUI-E035") == 1, std::format("no table, no unit, got {}", tableless.first()));
            const Compiled narrow = compile(screenWith({.maximum = "1000", .width = 200}));
            checks.expect(!narrow.outputs && narrow.coded("MEDUI-E051") == 1, std::format("fewer pixels than steps, got {}", narrow.first()));
        });
    }};

const mdux::spec::Register roundTrip{
    "A compiled range control carries its grid, its unit and the rendering that joins them",
    "evidence-unit",
    [] {
        return scenario("medui-range-round-trip", [](mdux::spec::Checks& checks) {
            const Compiled built = compile(screenWith({.component = "Stepper", .minimum = "-5.0", .maximum = "12.5", .step = "0.5", .extra = "wrap: Wrap;"}));
            checks.expect(built.outputs.has_value(), std::format("compiles, got {}", built.first()));
            if (!built.outputs) {
                return;
            }
            const md::PackageReadResult read  = md::readPackage(built.outputs->packageJson, "package.json");
            const ms::ScreenPackage     view  = read.ok() ? read.document.package() : ms::ScreenPackage{};
            const auto*                 node  = view.find("range");
            const auto*                 range = node != nullptr ? std::get_if<ms::RangeSpec>(&node->payload) : nullptr;
            checks.expect(range != nullptr, "the package reads back as a range");
            if (range == nullptr) {
                return;
            }
            checks.expect(range->kind == ms::RangeKind::Stepper && range->wrap == ms::WrapPolicy::Wrap && range->minimum == -50 && range->maximum == 125
                              && range->step == 5 && range->fractionDigits == 1 && range->unitId == "mmHg",
                          "bounds and step are fixed-point in the authored fraction digits");
            checks.expect(range->pattern == " ##.# mmHg", std::format("sign column, digits, point and unit are one string, got '{}'", range->pattern));
            checks.expect(built.outputs->reportJson.contains("generated/unit/ui-units/package.json"), "the report records the unit table");
        });
    }};

const mdux::spec::Register wideQuantities{"A bound may have ten digits: the written-integer limit of a pixel does not apply", "evidence-unit", [] {
    return scenario("medui-range-wide", [](mdux::spec::Checks& checks) {
        const Compiled wide = compile(screenWith({.component = "Stepper", .maximum = "100000", .extra = "wrap: Stop;"}));
        checks.expect(wide.outputs.has_value(), std::format("six digits compile, got {}", wide.first()));
        const Compiled largest = compile(screenWith({.component = "Stepper", .maximum = "9999999999", .extra = "wrap: Stop;"}));
        checks.expect(largest.outputs.has_value(), std::format("ten digits compile, got {}", largest.first()));
        const Compiled beyond = compile(screenWith({.component = "Stepper", .maximum = "10000000000", .extra = "wrap: Stop;"}));
        checks.expect(!beyond.outputs && beyond.coded("MEDUI-E033") == 1, std::format("eleven do not, got {}", beyond.first()));
    });
}};

const mdux::spec::Register oneUnitPerQuantity{"The unit table refuses a second unit for one quantity", "evidence-unit", [] {
                                                  return scenario("medui-unit-table", [](mdux::spec::Checks& checks) {
                                                      const auto refusal = [](std::vector<unit::Unit> units) {
                                                          return unit::refusalOf(unit::Table{.id = "t", .units = std::move(units)});
                                                      };
                                                      const unit::Unit mmHg{.id = "mmHg", .quantity = "pressure", .symbol = "mmHg"};
                                                      checks.expect(refusal({mmHg}).empty(), "one unit");
                                                      checks.expect(!refusal({
                                                                                 mmHg,
                                                                                 {.id = "kPa", .quantity = "pressure", .symbol = "kPa"}
                                                      })
                                                                         .empty(),
                                                                    "mmHg beside kPa");
                                                      checks.expect(!refusal({
                                                                                 mmHg,
                                                                                 {.id = "torr", .quantity = "other", .symbol = "mmHg"}
                                                      })
                                                                         .empty(),
                                                                    "one symbol twice");
                                                      checks.expect(!refusal({mmHg, mmHg}).empty(), "one id twice");
                                                      checks.expect(!refusal({
                                                                                 {.id = "a", .quantity = "q", .symbol = "m g"}
                                                      })
                                                                         .empty(),
                                                                    "a symbol with a space");
                                                      checks.expect(!refusal({
                                                                                 {.id = "a", .quantity = "q", .symbol = "#"}
                                                      })
                                                                         .empty(),
                                                                    "a symbol that is a digit slot");
                                                      checks.expect(!refusal({
                                                                                 {.id = "a", .quantity = "q", .symbol = "\xCE\xBCg"}
                                                      })
                                                                         .empty(),
                                                                    "a Greek mu, which is not the micro sign");
                                                      checks.expect(refusal({
                                                                        {.id = "a", .quantity = "q", .symbol = "\xC2\xB5g"},
                                                                        {.id = "b", .quantity = "r", .symbol = "\xC2\xB0" "C"}
                                                      })
                                                                        .empty(),
                                                                    "the micro and degree signs are admitted");
                                                      checks.expect(!refusal({}).empty(), "an empty table");
                                                  });
                                              }};

}  // namespace
