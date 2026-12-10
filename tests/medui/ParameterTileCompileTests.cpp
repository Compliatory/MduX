// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `ParameterTile` (#538): what is accepted, an unknown unit, a unit its
//       template does not write and a rectangle that holds no arrangement.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-064 Parameter tile
// LLM: The source is a virtual file; the font, text and unit paths are the committed tile panel's.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.check;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/TileProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/tile-probe.toml";

[[nodiscard]] std::string screen(std::string_view unit, std::string_view shape, int width = 480, int height = 96) {
    return std::format("Screen TileProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 480px, 320px;\n"
                       "ParameterTile {{ id: pressure; width: {}px; height: {}px; requirement: \"REQ-1\"; label: t(\"STR-TP-PRESSURE\"); "
                       "template: \"{}\"; unit: unit(\"{}\"); source: \"a\"; limits_source: \"a.limits\"; color: Theme.Colors.Title; }}\n}}\n",
                       width, height, shape, unit);
}

struct Compiled {
    std::vector<cli::Diagnostic> diagnostics;
    bool                         built{false};

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) { return each.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, bool sampled = true) {
    std::string recipe = std::format("[package]\nid = \"tile-probe\"\nsource = \"{}\"\nsurfaceWidth = 480\nsurfaceHeight = 320\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n";
    recipe += "[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += "[units]\ntable = \"generated/unit/ui-units/package.json\"\n\n[numericTemplates]\nnames = [\"P\", \"PLAIN\"]\n"
              "renderings = [\"### mmHg\", \"###\"]\nunits = [\"mmHg\", \"\"]\n\n";
    if (sampled) {
        recipe += "[samples]\nnodes = [\"pressure\"]\nvalues = [\"128,90,140\"]\n\n";
    }
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/tile-panel-en-us/package.json\", "
              "\"generated/text/tile-panel-fr-fr/package.json\", \"generated/text/tile-panel-ru-ru/package.json\", "
              "\"generated/text/tile-panel-vi-vn/package.json\"]\n";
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
    result.built = md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader)
                       .has_value();
    return result;
}

const mdux::spec::Register tiles{
    "A parameter tile compiles with the unit its template writes and a rectangle that holds it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-parameter-tile-compile")
            .Given("screens holding one tile", [] {})
            .When("they are compiled", [] {})
            .Then("an unknown or mismatched unit and a cramped tile are refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         ok = compile(screen("mmHg", "P"));
                      checks.expect(ok.built, "a tile compiles: " + ok.first());
                      const auto unsampled = compile(screen("mmHg", "P"), false);
                      checks.expect(!unsampled.built, "a tile with no sample would never be verified bound: " + unsampled.first());
                      const auto unknown = compile(screen("furlong", "P"));
                      checks.expect(!unknown.built && unknown.coded("MEDUI-E035"), "an unknown unit is refused: " + unknown.first());
                      const auto other = compile(screen("percent", "P"));
                      checks.expect(!other.built, "a unit the template does not write is refused: " + other.first());
                      const auto plain = compile(screen("mmHg", "PLAIN"));
                      checks.expect(!plain.built, "a template without a unit is refused: " + plain.first());
                      const auto narrow = compile(screen("mmHg", "P", 120));
                      checks.expect(!narrow.built, "a tile too narrow is refused: " + narrow.first());
                      const auto short_ = compile(screen("mmHg", "P", 480, 60));
                      checks.expect(!short_.built, "a tile too short is refused: " + short_.first());
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
