// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `QuantityInput` (#541): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-076 Bounded quantity entry
// LLM: every refusal of the issue's list is here; limits are never reordered or rounded into range.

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

constexpr std::string_view probeSource = "tests/medui/virtual/QuantityProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/quantity-probe.toml";

/// An 800 x 600 screen holding `children`.
[[nodiscard]] std::string screen(const std::string& children) {
    return std::format("Screen QuantityProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n{}}}\n", children);
}

constexpr std::string_view limits = "hard_min: 0.1; hard_max: 500.0; soft_min: 1.0; soft_max: 250.0;";

[[nodiscard]] std::string input(std::string_view declared = limits,
                                std::string_view unit     = "mL-per-h",
                                std::string_view shape    = "TPL-RATE",
                                std::string_view confirm  = "confirm: ReadBack;",
                                std::string_view size     = "width: 360px; height: 160px;") {
    return std::format("    @safety_critical(cv_check: [Bounds])\n    QuantityInput {{ id: rate; {} source: \"panel.rate\"; requirement: \"SRS-1\"; "
                       "template: \"{}\"; unit: unit(\"{}\"); {} {} }}\n",
                       size,
                       shape,
                       unit,
                       declared,
                       confirm);
}

[[nodiscard]] std::string keypad(std::string_view keys = "DigitsDecimal", std::string_view id = "rate-keys") {
    return std::format("    NumericKeypad {{ id: {}; width: 288px; height: 208px; keys: {}; target: rate; }}\n", id, keys);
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

/// `renderings` and `units` are the recipe's [numericTemplates], one entry per name.
[[nodiscard]] Compiled compile(const std::string& source) {
    std::string recipe = std::format("[package]\nid = \"quantity-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n";
    recipe += "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += "[units]\ntable = \"generated/unit/ui-units/package.json\"\n\n";
    recipe += "[numericTemplates]\nnames = [\"TPL-RATE\", \"TPL-NARROW\", \"TPL-GROUPED\", \"TPL-PRESSURE\"]\n"
              "renderings = [\"###.# mL/h\", \"#.# mL/h\", \"#,###.# mL/h\", \"###.# mmHg\"]\nunits = [\"mL-per-h\", \"mL-per-h\", \"mL-per-h\", \"mmHg\"]\n\n";
    recipe += "[samples]\nnodes = [\"rate\"]\nvalues = [\"250\"]\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-entry/package.json\"\npackages = [\"generated/text/gallery-entry-en-us/package.json\", "
              "\"generated/text/gallery-entry-fr-fr/package.json\", \"generated/text/gallery-entry-ru-ru/package.json\", "
              "\"generated/text/gallery-entry-vi-vn/package.json\"]\n";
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

const mdux::spec::Register quantities{
    "A QuantityInput's limits, unit, template and keypad describe one quantity",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-compile")
            .Given("screens holding a QuantityInput", [] {})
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
                      const auto limited = [](std::string_view declared) { return screen(input(declared) + keypad()); };

                      accepted(screen(input() + keypad()), "both soft limits");
                      accepted(limited("hard_min: 0.1; hard_max: 500.0; soft_max: 250.0;"), "one soft limit");
                      accepted(limited("hard_min: 0.1; hard_max: 500.0; soft_min: 1.0;"), "the other");
                      accepted(limited("hard_min: 0.1; hard_max: 500.0;"), "none");

                      refused(limited("hard_min: 500.0; hard_max: 0.1;"), "MDUX-X007", "a hard range out of order");
                      refused(limited("hard_min: 5.0; hard_max: 5.0;"), "MDUX-X007", "an empty hard range");
                      // The keys may not be hidden while their input stays.
                      refused(screen(input() + "    Drawer { id: side; width: 400px; height: 300px; edge: Start; source: \"view.drawer\";\n" + keypad()
                                     + "    }\n"),
                              "MDUX-X049",
                              "a keypad in a drawer");
                      refused(screen(input() + "    Tabs { id: tabs; width: 400px; height: 300px; source: \"view.tab\"; tabs: [t(\"STR-GA-APPLY\")]; "
                                               "requirement: \"SRS-2\";\n    Column { id: first; width: Fill; height: Fill; spacing: 0px;\n" + keypad()
                                     + "    }\n    }\n"),
                              "MDUX-X049",
                              "a keypad on a page");
                      refused(limited("hard_min: 0.1; hard_max: 500.0; soft_max: 600.0;"), "MDUX-X007", "a soft limit above the hard range");
                      refused(limited("hard_min: 1.0; hard_max: 500.0; soft_min: 0.5;"), "MDUX-X007", "a soft limit below it");
                      refused(limited("hard_min: 0.1; hard_max: 500.0; soft_min: 300.0; soft_max: 200.0;"), "MDUX-X007", "soft limits inverted");
                      refused(limited("hard_min: 0.1; hard_max: 500;"), "MDUX-X007", "limits of different precision");
                      refused(limited("hard_min: -1.0; hard_max: 500.0;"), "MDUX-X007", "a negative limit");

                      refused(screen(input(limits, "furlong") + keypad()), "MEDUI-E035", "an unknown unit");
                      refused(screen(input(limits, "mmHg") + keypad()), "MDUX-X048", "a unit the template does not write");
                      refused(screen(input(limits, "mL-per-h", "TPL-NARROW") + keypad()), "MDUX-X048", "a template too narrow for hard_max");
                      refused(screen(input(limits, "mL-per-h", "TPL-GROUPED") + keypad()), "MDUX-X048", "a grouped template");
                      refused(screen(input("hard_min: 1; hard_max: 500;") + keypad("Digits")), "MDUX-X048", "limits without the template's fraction");
                      refused(screen(input()), "MDUX-X049", "no keypad");
                      refused(screen(input() + keypad("Digits")), "MDUX-X049", "a keypad without the separator");
                      refused(screen(input() + keypad("DigitsSign")), "MDUX-X049", "a keypad with a sign");
                      refused(screen(input() + keypad() + keypad("DigitsDecimal", "more-keys")), "MDUX-X049", "two keypads");
                      refused(screen(input(limits, "mL-per-h", "TPL-RATE", "") + keypad()), "MEDUI-E012", "no read-back declared");
                      refused(screen(input(limits, "mL-per-h", "TPL-RATE", "confirm: None;") + keypad()), "MEDUI-E034", "an unknown confirmation");
                      refused(screen(input(limits, "mL-per-h", "TPL-RATE", "confirm: ReadBack;", "width: 360px; height: 100px;") + keypad()),
                              "MEDUI-E051",
                              "a node too small for the read-back");
                      refused(screen("    Drawer { id: side; width: 400px; height: 500px; edge: Start; source: \"view.drawer\";\n" + input() + keypad()
                                     + "    }\n"),
                              "MDUX-X039",
                              "an entry in a drawer");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
