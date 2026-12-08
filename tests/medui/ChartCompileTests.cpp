// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling the charts (#491): every refusal and what a package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-046 Charts with build-measured axes
// LLM: Each diagnostic of #491 has a case here; add one when a rule is added.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.document;
import mdux.tools.medui.parser;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
namespace ms  = mdux::medui;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/ChartProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/chart-probe.toml";

constexpr std::string_view colours = "colors: [Theme.Colors.Title, Theme.Colors.ScoreDigits];";
constexpr std::string_view axes    = "x_min: 0; x_max: 60; y_min: 0; y_max: 100;";

[[nodiscard]] std::string screenOf(std::string_view node) {
    return std::format("Screen ChartProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 480px, 300px;\n    {}\n}}\n", node);
}

[[nodiscard]] std::string line(std::string_view limits, std::string_view range = axes, std::string_view extra = "", int width = 400, int height = 150) {
    return screenOf(std::format("LineChart {{ id: c; width: {}px; height: {}px; source: \"S\"; {} {} axis_color: Theme.Colors.Title; {} }}",
                                width,
                                height,
                                limits,
                                range,
                                extra));
}

[[nodiscard]] std::string lineOf(std::string_view extra) {
    return line(std::format("series: 2; max_points: 8; {}", colours), axes, extra);
}

[[nodiscard]] std::string bars(std::string_view keys, std::string_view range = "y_min: -50; y_max: 50;", int width = 400) {
    return screenOf(std::format("BarChart {{ id: c; width: {}px; height: 150px; source: \"S\"; categories: [{}]; series: 2; {} {} axis_color: Theme.Colors.Title; }}",
                                width,
                                keys,
                                range,
                                colours));
}

[[nodiscard]] std::string recipe(std::uint32_t commands) {
    return std::format(
        "[package]\nid = \"chart-probe\"\nsource = \"{}\"\nsurfaceWidth = 480\nsurfaceHeight = 300\n\n"
        "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = {}\n\n"
        "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
        "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/chart-panel-en-us/package.json\", "
        "\"generated/text/chart-panel-fr-fr/package.json\", \"generated/text/chart-panel-ru-ru/package.json\", "
        "\"generated/text/chart-panel-vi-vn/package.json\"]\n",
        probeSource,
        commands);
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& diagnostic) { return diagnostic.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, std::uint32_t commands = 4096) {
    Compiled          result;
    const std::string recipeText = recipe(commands);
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
        .Given("a screen with a chart", [] {})
        .When("it is compiled", [] {})
        .Then("the chart rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{
    "Each chart rule is refused with its diagnostic",
    "evidence-unit",
    [] {
        return scenario("medui-chart-refusals", [](mdux::spec::Checks& checks) {
            const std::string two = std::format("series: 2; max_points: 8; {}", colours);
            std::string       thirteen;
            for (int index = 0; index < 13; ++index) {
                thirteen += std::format("{}t(\"STR-CH-A\")", index == 0 ? "" : ", ");
            }
            const std::vector<std::tuple<std::string_view, std::string_view, std::string>> cases{
                {"one colour for two series", "MDUX-X005", line("series: 2; max_points: 8; colors: [Theme.Colors.Title];")},
                {"five series", "MDUX-X013", line(std::format("series: 5; max_points: 8; {}", colours))},
                {"max_points past the limit", "MDUX-X013", line(std::format("series: 2; max_points: 257; {}", colours))},
                {"thirteen categories", "MDUX-X013", bars(thirteen)},
                {"a category named twice", "MDUX-X006", bars("t(\"STR-CH-A\"), t(\"STR-CH-A\")")},
                {"x_min not below x_max", "MDUX-X007", line(two, "x_min: 60; x_max: 60; y_min: 0; y_max: 100;")},
                {"y bounds of different precision", "MDUX-X007", line(two, "x_min: 0; x_max: 60; y_min: 0; y_max: 100.0;")},
                {"bars that do not start at zero", "MDUX-X007", bars("t(\"STR-CH-A\"), t(\"STR-CH-B\")", "y_min: 10; y_max: 50;")},
                {"an unknown grid", "MEDUI-E034", lineOf("grid: Dotted;")},
                {"a grid that is not a name", "MEDUI-E033", lineOf("grid: 1;")},
                {"an unbounded range", "MEDUI-E033", line(two, "x_min: 0; x_max: inf; y_min: 0; y_max: 100;")},
                {"a node too small for a plot", "MEDUI-E051", line(two, axes, "", 100, 60)},
                {"bars too narrow for their patterns", "MEDUI-E051", bars("t(\"STR-CH-A\"), t(\"STR-CH-B\"), t(\"STR-CH-C\")", "y_min: -50; y_max: 50;", 140)},
                {"axis numbers wider than their box", "MEDUI-E050", line(two, "x_min: 0; x_max: 60; y_min: 0; y_max: 4000000;")},
                {"an x range a float sample cannot resolve", "MDUX-X013", line(two, "x_min: 100000.00; x_max: 100000.01; y_min: 0; y_max: 100;")},
                {"a missing y_max", "MEDUI-E012", line(two, "x_min: 0; x_max: 60; y_min: 0;")},
                {"an unknown series colour", "MEDUI-E030", line("series: 1; max_points: 8; colors: [Theme.Colors.Nope];")},
                {"a series colour below the contrast minimum", "MDUX-X001", line("series: 1; max_points: 8; colors: [Theme.Colors.Background];")},
            };
            for (const auto& [what, code, source] : cases) {
                const Compiled result = compile(source);
                checks.expect(!result.outputs.has_value() && result.coded(code), std::format("{}: expected {}, got {}", what, code, result.first()));
            }
        });
    }};

const mdux::spec::Register budgeted{
    "A budget that cannot hold the charts with every series full is refused",
    "evidence-unit",
    [] {
        return scenario("medui-chart-budget", [](mdux::spec::Checks& checks) {
            const Compiled result = compile(lineOf(""), 64);
            checks.expect(!result.outputs.has_value() && result.coded("MDUX-X013"), "the worst case is held to the declared budget: " + result.first());
        });
    }};

const mdux::spec::Register compiled{
    "A compiled chart carries its plot, ticks and numbers, and reads back as written",
    "evidence-unit",
    [] {
        return scenario("medui-chart-package", [](mdux::spec::Checks& checks) {
            for (const std::string_view grid : {"None", "Major", "MajorMinor"}) {
                const Compiled result = compile(lineOf(std::format("grid: {};", grid)));
                checks.expect(result.outputs.has_value(), std::format("grid {} compiles: {}", grid, result.first()));
            }
            const Compiled result = compile(lineOf(""));
            Assertions::require(result.outputs.has_value(), "the line chart compiles: {}", result.first());
            const auto read = md::readPackage(result.outputs->packageJson, "package.json");
            Assertions::require(read.ok(), "the package reads back");
            const ms::ScreenPackage package = read.document.package();
            const auto*             chart   = std::get_if<ms::ChartSpec>(&package.nodes.front().payload);
            Assertions::require(chart != nullptr, "the node is a chart");
            checks.expect(chart->grid == ms::ChartGrid::None, "an omitted grid is None");
            checks.expect(chart->plot == ms::chartPlot(ms::ChartKind::LineChart, package.nodes.front().bounds), "the plot is the node's");
            checks.expect(chart->xTicks.size() == 6 && chart->yTicks.size() == 5, std::format("{} x ticks, {} y ticks", chart->xTicks.size(), chart->yTicks.size()));
            checks.expect(chart->yTicks.back().pattern == "###" && chart->yTicks.back().value == 100, "the top number is 100");

            const Compiled columns = compile(bars("t(\"STR-CH-A\"), t(\"STR-CH-B\")"));
            Assertions::require(columns.outputs.has_value(), "the bar chart compiles: {}", columns.first());
            const auto again = md::readPackage(columns.outputs->packageJson, "package.json");
            Assertions::require(again.ok(), "the bar package reads back");
            const ms::ScreenPackage barred = again.document.package();
            const auto*             spec   = std::get_if<ms::ChartSpec>(&barred.nodes.front().payload);
            Assertions::require(spec != nullptr, "the node is a chart");
            checks.expect(spec->xTicks.empty() && spec->categoryKeys.size() == 2 && spec->maxPoints == 2, "categories stand for the x axis");
        });
    }};

}  // namespace
