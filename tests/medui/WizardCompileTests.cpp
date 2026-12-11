// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Wizard` and `Checklist` (#535): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-073 Wizards and checklists
// LLM: A step is a page, so what a page may not hold (MDUX-X039) a step may not either.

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

constexpr std::string_view probeSource = "tests/medui/virtual/WizardProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/wizard-probe.toml";

/// An 800 x 600 screen holding `children`.
[[nodiscard]] std::string screen(const std::string& children) {
    return std::format("Screen WizardProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 800px, 600px;\n{}}}\n", children);
}

[[nodiscard]] std::string wizard(std::string_view steps,
                                 const std::string& content,
                                 std::string_view   requirement = "requirement: \"SRS-1\";",
                                 std::string_view   extra       = "") {
    return std::format("    Wizard {{ id: flow; width: 640px; height: 320px; steps: [{}]; source: \"flow.step\"; {} {}\n{}    }}\n",
                       steps, requirement, extra, content);
}

[[nodiscard]] std::string step(std::string_view id, std::string_view content = "") {
    return std::format("        Column {{ id: {}; width: 640px; height: 208px;\n{}        }}\n", id, content);
}

[[nodiscard]] std::string checklist(std::string_view items) {
    return std::format("            Checklist {{ id: check; width: 400px; height: 128px; items: [{}]; source: \"flow.check\"; "
                       "requirement: \"SRS-2\"; color: Theme.Colors.Title; }}\n", items);
}

constexpr std::string_view two  = "t(\"STR-GA-APPLY\"), t(\"STR-GA-HALT\")";
constexpr std::string_view same = "t(\"STR-GA-APPLY\"), t(\"STR-GA-APPLY\")";
constexpr std::string_view halt = "@safety_critical(cv_check: [Bounds])\n            CriticalButton { id: halt; width: 320px; height: 64px; "
                                  "label: t(\"STR-GA-HALT\"); color: Theme.Colors.PrimaryAction; on_press: TriggerHalt; requirement: \"SRS-3\"; }\n";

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
    std::string recipe = std::format("[package]\nid = \"wizard-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n";
    recipe += "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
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

const mdux::spec::Register wizards{
    "A wizard and a checklist are compiled, and each malformed one is refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-wizard-compile")
            .Given("screens holding a Wizard and a Checklist", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  steps = step("one", checklist(two)) + step("two");
                      const auto         built = compile(screen(wizard(two, steps)));
                      checks.expect(built.built, std::format("a two-step wizard compiles: {}", built.first()));
                      const auto refused = [&](const std::string& source, std::string_view code, std::string_view what) {
                          const auto result = compile(source);
                          checks.expect(!result.built && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };
                      refused(screen(wizard(same, steps)), "MDUX-X006", "a repeated step");
                      refused(screen(wizard(two, step("one", checklist(same)) + step("two"))), "MDUX-X006", "a repeated item");
                      refused(screen(wizard("t(\"STR-GA-APPLY\")", step("one"))), "MDUX-X013", "a single step");
                      refused(screen(wizard(two, step("one"))), "MDUX-X005", "fewer containers than steps");
                      refused(screen(wizard(two, steps, "")), "MEDUI-E012", "a wizard with no requirement");
                      refused(screen(wizard(two, step("one", halt) + step("two"))), "MDUX-X039", "a critical control inside a step");
                      refused(screen(wizard(two, steps) + std::string{halt} + "    Row { id: gap; height: 8px; }\n"
                                     + "    Wizard { id: again; width: 640px; height: 200px; steps: [t(\"STR-GA-APPLY\"), t(\"STR-GA-HALT\")]; source: \"flow.other\"; "
                                       "requirement: \"SRS-4\";\n        Column { id: x; width: 640px; height: 88px; }\n        Column { id: y; width: 640px; height: 88px; }\n    }\n"),
                              "MDUX-X040",
                              "a second switcher");
                      const std::string fade = "transition: Fade; duration: 200 ms; easing: Linear;";
                      refused(screen(std::string{halt} + wizard(two, steps, "requirement: \"SRS-1\";", fade)),
                              "MDUX-X037",
                              "a transition beside a critical control");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
