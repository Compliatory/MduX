// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `SweepWaveform` (#543): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-078 Swept clinical waveforms
// LLM: a calibrated grid is refused rather than guessed at: a missing figure, an unfit node and a missing pitch.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/SweepProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/sweep-probe.toml";

constexpr std::string_view calibration =
    "grid: Calibrated; grid_time: 200 ms; grid_amplitude: 0.5; grid_square_mm: 5; unit: unit(\"mV\"); amplitude_min: -1.0;";

constexpr std::string_view lists = "stream_sources: [\"a\", \"b\"]; labels: [t(\"STR-GA-ECG-II\"), t(\"STR-GA-ECG-V1\")]; "
                                   "colors: [Theme.Colors.Title, Theme.Colors.Title];";

[[nodiscard]] std::string waveform(std::string_view grid     = calibration,
                                   std::string_view channels = lists,
                                   std::string_view timing   = "sweep: 10 s; erase_bar: 16px;",
                                   std::string_view size     = "width: 760px; height: 300px;") {
    return std::format("Screen SweepProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n"
                       "    SweepWaveform {{ id: ecg; {} {} {} {} }}\n}}\n",
                       size,
                       channels,
                       timing,
                       grid);
}

struct Compiled {
    std::vector<cli::Diagnostic> diagnostics;
    bool                         built{false};

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) {
            return each.code == code;
        });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, bool panel = true, bool units = true) {
    std::string recipe = std::format("[package]\nid = \"sweep-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe            += "[viewing]\ndistanceMillimetres = 700\n\n";
    if (panel) {
        recipe += "[panel]\npixelPitchMicrometres = 420\n\n";
    }
    recipe += "[budget]\nmaxVertices = 32768\nmaxIndices = 49152\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    if (units) {
        recipe += "[units]\ntable = \"generated/unit/ui-units/package.json\"\n\n";
    }
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
              "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
              "\"generated/text/gallery-vi-vn/package.json\"]\n";
    Compiled   result;
    const auto parsed = md::parseRecipe(recipe, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.built =
        md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader).has_value();
    return result;
}

const mdux::spec::Register sweepCompile{
    "A SweepWaveform's lists, grid members, calibration and size are checked at build time",
    "evidence-unit",
    [] {
        return speclab::Test("medui-sweep-compile")
            .Given("screens holding a SweepWaveform", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         accepted = [&](const Compiled& result, std::string_view what) {
                          checks.expect(result.built, std::format("{} compiles: {}", what, result.first()));
                      };
                      const auto refused = [&](const Compiled& result, std::string_view code, std::string_view what) {
                          checks.expect(!result.built && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };

                      accepted(compile(waveform()), "a calibrated waveform");
                      accepted(compile(waveform("grid: None;"), true, false), "one without a grid, which needs no unit table");

                      // Each calibration figure is required: none has a default.
                      for (const std::string_view member :
                           {"grid_time: 200 ms;", "grid_amplitude: 0.5;", "grid_square_mm: 5;", "unit: unit(\"mV\");", "amplitude_min: -1.0;"}) {
                          std::string grid{calibration};
                          grid.erase(grid.find(member), member.size());
                          refused(compile(waveform(grid)), "MDUX-X009", std::format("a calibrated grid without {}", member));
                      }
                      refused(compile(waveform(calibration), false), "MEDUI-E002", "a calibrated grid with no panel pitch");
                      refused(compile(waveform("grid: None; grid_time: 200 ms;")), "MDUX-X007", "a calibration figure without a grid");
                      refused(compile(waveform("grid: Major;")), "MEDUI-E034", "an unknown grid member");
                      refused(compile(waveform(calibration,
                                               "stream_sources: [\"a\", \"b\"]; labels: [t(\"STR-GA-ECG-II\")]; "
                                               "colors: [Theme.Colors.Title, Theme.Colors.Title];")),
                              "MDUX-X005",
                              "one label for two streams");
                      refused(compile(waveform(calibration,
                                               "stream_sources: [\"a\", \"b\"]; labels: [t(\"STR-GA-ECG-II\"), t(\"STR-GA-ECG-V1\")]; "
                                               "colors: [Theme.Colors.Title];")),
                              "MDUX-X005",
                              "one colour for two streams");
                      std::string many = "stream_sources: [";
                      std::string keys = "labels: [";
                      std::string tint = "colors: [";
                      for (int channel = 0; channel < 9; ++channel) {
                          const std::string_view comma = channel == 0 ? "" : ", ";
                          many                        += std::format("{}\"s{}\"", comma, channel);
                          keys                        += std::format("{}t(\"STR-GA-ECG-II\")", comma);
                          tint                        += std::format("{}Theme.Colors.Title", comma);
                      }
                      refused(compile(waveform(calibration, many + "]; " + keys + "]; " + tint + "];")), "MDUX-X013", "nine channels");
                      refused(compile(waveform(calibration,
                                               "stream_sources: [\"a\", \"a\"]; labels: [t(\"STR-GA-ECG-II\"), t(\"STR-GA-ECG-V1\")]; "
                                               "colors: [Theme.Colors.Title, Theme.Colors.Title];")),
                              "MDUX-X006",
                              "one stream twice");
                      refused(compile(waveform(calibration,
                                               "stream_sources: [\"a\", \"b\"]; labels: [t(\"STR-GA-ECG-II\"), t(\"STR-GA-ECG-II\")]; "
                                               "colors: [Theme.Colors.Title, Theme.Colors.Title];")),
                              "MDUX-X006",
                              "one name twice");
                      refused(compile(waveform(calibration, lists, "sweep: 500 ms; erase_bar: 16px;")), "MDUX-X007", "a sweep under a second");
                      refused(compile(waveform(calibration, lists, "sweep: 10 s; erase_bar: 2px;")), "MDUX-X007", "an erase bar too thin to see");
                      refused(compile(waveform(calibration, lists, "sweep: 20 s; erase_bar: 16px;")), "MDUX-X054", "a sweep the node cannot hold");
                      refused(compile(waveform(calibration, lists, "sweep: 10 s; erase_bar: 200px;")), "MDUX-X054", "a bar over a quarter of the sweep");
                      refused(compile(waveform(calibration, lists, "sweep: 10 s; erase_bar: 16px;", "width: 760px; height: 80px;")),
                              "MEDUI-E051",
                              "bands too short to hold a plot");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
