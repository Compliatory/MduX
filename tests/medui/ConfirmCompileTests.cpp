// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `ConfirmAction` (#540): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-075 Confirmed actions
// LLM: each mode has exactly its own members; a refusal here is what keeps a confirmation from being a single press.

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

constexpr std::string_view probeSource = "tests/medui/virtual/ConfirmProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/confirm-probe.toml";

/// An 800 x 600 screen holding `children`, with `members` on the Screen itself.
[[nodiscard]] std::string screen(const std::string& children, std::string_view members = "") {
    return std::format("Screen ConfirmProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n{}{}}}\n", members, children);
}

constexpr std::string_view common = "width: 400px; height: 80px; label: t(\"STR-GA-APPLY\"); color: Theme.Colors.PrimaryAction; "
                                    "on_press: TriggerHalt; requirement: \"SRS-1\"; ";
constexpr std::string_view twoStep = "mode: TwoStep; confirm_label: t(\"STR-GA-CONFIRM\"); timeout: 5000 ms;";
constexpr std::string_view hold    = "mode: HoldToConfirm; hold: 2000 ms;";
constexpr std::string_view slide   = "mode: SlideToConfirm;";

[[nodiscard]] std::string action(std::string_view declared, std::string_view id = "go") {
    return std::format("    @safety_critical(cv_check: [Bounds])\n    ConfirmAction {{ id: {}; {}{} }}\n", id, common, declared);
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
    std::string recipe = std::format("[package]\nid = \"confirm-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register confirms{
    "A ConfirmAction declares exactly what its mode needs",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-compile")
            .Given("screens holding a ConfirmAction", [] {})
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
                      accepted(screen(action(twoStep)), "a TwoStep");
                      accepted(screen(action(hold)), "a HoldToConfirm");
                      accepted(screen(action(slide)), "a SlideToConfirm");

                      refused(screen(action("mode: HoldToConfirm;")), "MDUX-X009", "a hold without its duration");
                      refused(screen(action("mode: TwoStep; timeout: 5000 ms;")), "MDUX-X009", "two steps without confirm_label");
                      refused(screen(action("mode: TwoStep; confirm_label: t(\"STR-GA-CONFIRM\");")), "MDUX-X009", "two steps without a timeout");
                      refused(screen(action("mode: DoubleTap;")), "MEDUI-E034", "an unknown mode");
                      refused(screen(action("mode: SlideToConfirm; hold: 2000 ms;")), "MDUX-X007", "a hold on a slide");
                      refused(screen(action("mode: HoldToConfirm; hold: 200 ms;")), "MDUX-X021", "a hold that is no hold");
                      refused(screen(action("mode: HoldToConfirm; hold: 2010 ms;")), "MDUX-X021", "a hold off the step");
                      refused(screen(action("mode: TwoStep; confirm_label: t(\"STR-GA-CONFIRM\"); timeout: 60000 ms;")), "MDUX-X021", "an arm that lasts");
                      refused(screen(action("mode: TwoStep; confirm_label: t(\"STR-GA-APPLY\"); timeout: 5000 ms;")), "MDUX-X046", "one word for both faces");
                      refused(screen(action(std::string{hold} + " repeat: Repeat; repeat_delay: 500 ms; repeat_interval: 200 ms;")),
                              "MDUX-X011",
                              "a repeating confirmation");
                      refused(screen(action(slide), "    focus_order: [go];\n"), "MDUX-X047", "a slide on a screen operated without a pointer");
                      // Nothing that can hide it holds it.
                      refused(screen("    Drawer { id: side; width: 400px; height: 400px; edge: Start; source: \"view.drawer\";\n" + action(hold) + "    }\n"),
                              "MDUX-X039",
                              "a confirmed action in a drawer");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
