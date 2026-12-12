// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `LimitEditor` (#542): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-077 Paired alarm limits
// LLM: every refusal is here; a range is never reordered or rounded into shape.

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

constexpr std::string_view probeSource = "tests/medui/virtual/LimitProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/limit-probe.toml";

/// An 800 x 600 screen holding `children`.
[[nodiscard]] std::string screen(const std::string& children) {
    return std::format("Screen LimitProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n{}}}\n", children);
}

constexpr std::string_view range = "min: 40; max: 240; step: 5;";

[[nodiscard]] std::string editor(std::string_view declared = range,
                                 std::string_view size     = "width: 392px; height: 232px;",
                                 std::string_view sources  = "low_source: \"alarm.low\"; high_source: \"alarm.high\";",
                                 std::string_view unit     = "mmHg") {
    return std::format("    @safety_critical(cv_check: [Bounds])\n    LimitEditor {{ id: limits; {} {} requirement: \"SRS-1\"; unit: unit(\"{}\"); {} "
                       "color: Theme.Colors.Title; }}\n",
                       size,
                       sources,
                       unit,
                       declared);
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

[[nodiscard]] Compiled compile(const std::string& source) {
    std::string recipe = std::format("[package]\nid = \"limit-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n";
    recipe += "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += "[units]\ntable = \"generated/unit/ui-units/package.json\"\n\n";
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
    result.built = md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader)
                       .has_value();
    return result;
}

const mdux::spec::Register limitCompile{
    "A LimitEditor's range, sources, size and place are checked at build time",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-compile")
            .Given("screens holding a LimitEditor", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         accepted = [&](const std::string& source, std::string_view what) {
                          const auto result = compile(source);
                          checks.expect(result.built, std::format("{} compiles: {}", what, result.first()));
                      };
                      const auto refused = [&](const std::string& source, std::string_view code, std::string_view what) {
                          const auto result = compile(source);
                          checks.expect(!result.built && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };

                      accepted(screen(editor()), "a pressure range");
                      accepted(screen(editor("min: -20.0; max: 20.0; step: 0.5;", "width: 392px; height: 232px;",
                                             "low_source: \"a\"; high_source: \"b\";", "degC")),
                               "a signed range with a decimal");
                      refused(screen(editor("min: 240; max: 40; step: 5;")), "MDUX-X007", "a range out of order");
                      refused(screen(editor("min: 40; max: 40; step: 5;")), "MDUX-X007", "an empty range");
                      refused(screen(editor("min: 40; max: 240; step: 0;")), "MDUX-X007", "no step");
                      refused(screen(editor("min: 40; max: 240; step: 3;")), "MDUX-X007", "a step off the grid");
                      refused(screen(editor("min: 40; max: 240; step: 0.5;")), "MDUX-X007", "mixed fraction digits");
                      refused(screen(editor(range, "width: 392px; height: 232px;", "low_source: \"a\"; high_source: \"a\";")), "MDUX-X007", "one source twice");
                      refused(screen(editor(range, "width: 392px; height: 160px;")), "MEDUI-E051", "too low for its two limits and answers");
                      refused(screen(editor("min: 0; max: 100000; step: 1;")), "MEDUI-E051", "more steps than pixels");
                      refused(screen(editor(range, "width: 392px; height: 232px;", "low_source: \"a\"; high_source: \"b\";", "mm")), "MEDUI-E035",
                              "an unknown unit");
                      refused(screen(std::format("    Dialog {{ id: ask; width: 600px; height: 400px; title: t(\"STR-GA-C-DIALOG\"); buttons: Ok;\n{}    }}\n",
                                                 editor())),
                              "MDUX-X053",
                              "an editor inside a dialog");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
