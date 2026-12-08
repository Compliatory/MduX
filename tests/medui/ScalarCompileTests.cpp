// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling the scalar indicators (#490): every refusal and what a package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-045 Scalar indicators and zone bands
// LLM: Each diagnostic of #490 has a case here; add one when a rule is added.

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

constexpr std::string_view probeSource = "tests/medui/virtual/ScalarProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/scalar-probe.toml";

[[nodiscard]] std::string screenOf(std::string_view node) {
    return std::format("Screen ScalarProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 480px, 300px;\n    {}\n}}\n", node);
}

[[nodiscard]] std::string bar(std::string_view range, std::string_view extra = "", int width = 400, int height = 28) {
    return screenOf(std::format("Bar {{ id: b; width: {}px; height: {}px; source: \"S\"; requirement: \"REQ-1\"; {} color: Theme.Colors.Title; {} }}",
                                width,
                                height,
                                range,
                                extra));
}

[[nodiscard]] std::string gauge(std::string_view angles, int side = 120) {
    return screenOf(std::format("ArcGauge {{ id: a; width: {0}px; height: {0}px; source: \"S\"; min: 0; max: 100; {1} color: Theme.Colors.Title; }}",
                                side,
                                angles));
}

[[nodiscard]] std::string scale(std::string_view fields, int width = 400, int height = 40) {
    return screenOf(std::format("Scale {{ id: s; width: {}px; height: {}px; {} color: Theme.Colors.Title; }}", width, height, fields));
}

constexpr std::string_view percent = "min: 0; max: 100;";

[[nodiscard]] std::string recipe(bool text, bool contrast = true) {
    std::string out = std::format("[package]\nid = \"scalar-probe\"\nsource = \"{}\"\nsurfaceWidth = 480\nsurfaceHeight = 300\n\n", probeSource);
    out            += "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 64\n\n";
    if (contrast && text) {
        out += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    }
    if (text) {
        out += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/scalar-panel-en-us/package.json\", "
               "\"generated/text/scalar-panel-fr-fr/package.json\", \"generated/text/scalar-panel-ru-ru/package.json\", "
               "\"generated/text/scalar-panel-vi-vn/package.json\"]\n";
    }
    return out;
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool coded(std::string_view code, std::string_view needle = {}) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == code && diagnostic.message.contains(needle);
        });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, bool text = false, bool contrast = true) {
    Compiled          result;
    const std::string recipeText = recipe(text, contrast);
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
        .Given("a screen with a scalar component", [] {})
        .When("it is compiled", [] {})
        .Then("the indicator rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{
    "Each scalar rule is refused with its diagnostic",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-refusals", [](mdux::spec::Checks& checks) {
            const std::string linear = "shape: Linear; labels: None; min: 0; max: 100; ";
            const std::vector<std::tuple<std::string_view, std::string_view, std::string>> cases{
                {"overlapping zones", "MDUX-X012", bar(percent, "zones: [zone(0, 50, Theme.Colors.Alert), zone(40, 60, Theme.Colors.Fault)];")},
                {"a zone outside the range", "MDUX-X007", bar(percent, "zones: [zone(90, 101, Theme.Colors.Alert)];")},
                {"an empty zone", "MDUX-X007", bar(percent, "zones: [zone(50, 50, Theme.Colors.Alert)];")},
                {"a zone of another precision", "MDUX-X007", bar(percent, "zones: [zone(0.5, 10, Theme.Colors.Alert)];")},
                {"nine zones", "MDUX-X013",
                 bar(percent,
                     "zones: [zone(0, 10, Theme.Colors.Alert), zone(10, 20, Theme.Colors.Alert), zone(20, 30, Theme.Colors.Alert), "
                     "zone(30, 40, Theme.Colors.Alert), zone(40, 50, Theme.Colors.Alert), zone(50, 60, Theme.Colors.Alert), "
                     "zone(60, 70, Theme.Colors.Alert), zone(70, 80, Theme.Colors.Alert), zone(80, 90, Theme.Colors.Alert)];")},
                {"an unknown zone colour", "MEDUI-E030", bar(percent, "zones: [zone(0, 10, Theme.Colors.Nope)];")},
                {"min not below max", "MDUX-X007", bar("min: 10; max: 10;")},
                {"a non-finite bound", "MEDUI-E033", bar("min: 0; max: inf;")},
                {"a bound past ten digits", "MEDUI-E033", bar("min: 0; max: 10000000000;")},
                {"radial ticks too close", "MEDUI-E051",
                 scale("shape: Radial; labels: None; min: 0; max: 100; major_step: 50; minor_step: 1; start_angle: 0; sweep_angle: 1;", 120, 120)},
                {"a zone too narrow to show", "MEDUI-E051", bar(percent, "zones: [zone(0, 1, Theme.Colors.Alert)];", 100)},
                {"a bar too small", "MEDUI-E051", bar(percent, "", 10, 6)},
                {"a gauge too small", "MEDUI-E051", gauge("start_angle: 135; sweep_angle: 270;", 40)},
                {"a sweep of nothing", "MDUX-X007", gauge("start_angle: 135; sweep_angle: 0;")},
                {"a sweep past a turn", "MDUX-X007", gauge("start_angle: 135; sweep_angle: 361;")},
                {"too many ticks", "MDUX-X013", scale("shape: Linear; labels: None; min: 0; max: 200; major_step: 100; minor_step: 1;")},
                {"a major step off the range", "MDUX-X007", scale(linear + "major_step: 30; minor_step: 10;")},
                {"a minor step off the major", "MDUX-X007", scale(linear + "major_step: 50; minor_step: 20;")},
                {"a radial scale without angles", "MDUX-X009", scale("shape: Radial; labels: None; min: 0; max: 100; major_step: 50; minor_step: 10;", 120, 120)},
                {"an angle on a linear scale", "MDUX-X007", scale(linear + "major_step: 50; minor_step: 10; start_angle: 0;")},
                {"an unknown shape", "MEDUI-E034", scale("shape: Round; labels: None; min: 0; max: 100; major_step: 50; minor_step: 10;")},
                {"unknown labels", "MEDUI-E034", scale("shape: Linear; labels: All; min: 0; max: 100; major_step: 50; minor_step: 10;")},
            };
            for (const auto& [name, code, source] : cases) {
                const Compiled result = compile(source);
                checks.expect(result.coded(code) && !result.outputs.has_value(), std::format("{} is {} (first: {})", name, code, result.first()));
            }
            const Compiled crowded = compile(scale("shape: Linear; labels: Major; min: 0; max: 1000; major_step: 100; minor_step: 100;", 200), true);
            checks.expect(crowded.coded("MEDUI-E050"), std::format("numbers that collide are MEDUI-E050 (first: {})", crowded.first()));
        });
    }};

const mdux::spec::Register carried{
    "A compiled package carries sorted zones and the ticks placed and measured at build time",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-package", [](mdux::spec::Checks& checks) {
            const Compiled zoned = compile(bar(percent, "zones: [zone(80, 100, Theme.Colors.Fault), zone(0, 20, Theme.Colors.Alert)];"));
            checks.expect(zoned.outputs.has_value() && zoned.outputs->packageJson.find("Alert") < zoned.outputs->packageJson.find("Fault"),
                          std::format("zones are compiled ascending (first: {})", zoned.first()));
            const std::string numbered = scale("shape: Linear; labels: Major; min: -1.0; max: 1.0; major_step: 1.0; minor_step: 0.5;");
            const Compiled    scaled   = compile(numbered, true);
            checks.expect(scaled.outputs.has_value() && scaled.outputs->packageJson.contains("\"pattern\": \"-#.#\""),
                          std::format("a number is carried as its pattern (first: {})", scaled.first()));
            checks.expect(!compile(numbered, true, false).outputs.has_value(), "a numbered scale declares its contrast minima");
            checks.expect(compile(scale("shape: Linear; labels: None; min: 0; max: 100; major_step: 50; minor_step: 10;")).outputs.has_value(),
                          "an unnumbered one needs neither words nor minima");
        });
    }};

const mdux::spec::Register zonesRoundTrip{
    "A zone list survives the document view MedUI Studio edits",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-document", [](mdux::spec::Checks& checks) {
            const std::string source = bar("min: -1.0; max: 1.0;", "zones: [zone(-1.0, -0.5, Theme.Colors.Alert), zone(0.5, 1.0, Theme.Colors.Fault)];");
            const md::ParseResult parsed = md::parse(source, "probe");
            Assertions::require(parsed.diagnostics.empty() && parsed.screen.has_value(), "the probe parses");
            const auto written = md::sourceFromDocument(md::screenDocument(*parsed.screen));
            checks.expect(written.has_value() && written->contains("zone(-1.0, -0.5, Theme.Colors.Alert)") && compile(*written).outputs.has_value(),
                          "and is written back as the same zones");
        });
    }};

}  // namespace
