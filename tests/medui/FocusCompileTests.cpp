// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the compiled focus order, initial focus and directional table (issue #530).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-060 Focus order and non-pointer activation
// LLM: Each focus diagnostic needs its refusal here. The probe screen is virtual: a rule that depends on a
//      recipe's text or theme packages is exercised with the committed endoscope monitor's words.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace ms  = mdux::medui;
namespace cli = mdux::tools::cli;

constexpr std::string_view probeSource = "tests/medui/virtual/FocusProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/focus-probe.toml";

[[nodiscard]] std::string button(std::string_view id, int x, int y) {
    const std::string at = x < 0 ? std::string{} : std::format("position: {}px, {}px; ", x, y);
    return std::format("    Button {{ id: {}; width: 80px; height: 40px; {}label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; source: \"X\"; }}\n", id, at);
}

/// Two buttons side by side, one below the first, and a label.
[[nodiscard]] std::string screenWith(std::string_view members, std::string_view extra = {}) {
    std::string source = "Screen FocusProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 400px, 200px;\n";
    source += members;
    source += button("left", 0, 100) + button("right", 100, 100) + button("below", 0, 150);
    source += extra;
    source += "}\n";
    return source;
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool refusedWith(std::string_view code) const {
        return !outputs.has_value() && std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& d) { return d.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source) {
    std::string recipeText = std::format("[package]\nid = \"focus-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 200\n\n", probeSource);
    recipeText += "[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 16\n\n";
    recipeText += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/endoscope-monitor-en-us/package.json\", "
                  "\"generated/text/endoscope-monitor-fr-fr/package.json\", \"generated/text/endoscope-monitor-ru-ru/package.json\", "
                  "\"generated/text/endoscope-monitor-vi-vn/package.json\"]\n\n";
    recipeText += "[themes]\npackages = [\"generated/theme/light/package.json\", \"generated/theme/dark/package.json\", "
                  "\"generated/theme/high-contrast/package.json\"]\n\n";
    recipeText += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n[viewing]\ndistanceMillimetres = 100\n\n";
    recipeText += "[panel]\npixelPitchMicrometres = 250\n\n[touch]\nprofile = \"standard\"\n";

    Compiled   result;
    const auto recipe = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    if (!recipe.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*recipe, probeRecipe, std::as_bytes(std::span{recipeText}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a probe screen of three buttons", [] {})
        .When("it is compiled", [] {})
        .Then("the focus rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{
    "Every focus order mistake is refused with its own code", "evidence-unit", [] {
        return scenario("medui-focus-refusals", [](mdux::spec::Checks& checks) {
            const auto refused = [&checks](std::string_view code, std::string_view members, std::string_view extra = {}) {
                const Compiled result = compile(screenWith(members, extra));
                checks.expect(result.refusedWith(code), std::format("{} for '{}': {}", code, members, result.first()));
            };
            refused("MDUX-X026", "    focus_order: left;\n");
            refused("MDUX-X026", "    focus_order: [];\n");
            refused("MDUX-X026", "    focus_order: [[left, right, below], below];\n");
            refused("MDUX-X027", "    focus_order: [left, right, below, absent];\n");
            refused("MDUX-X027",
                    "    focus_order: [left, right, below, caption];\n",
                    "    Label { id: caption; width: 80px; height: 20px; position: 200px, 100px; text: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; }\n");
            refused("MDUX-X028", "    focus_order: [[left, right], [below, left]];\n");
            refused("MDUX-X029", "    focus_order: [left, right];\n");
            // A button under a later one in an Overlay is listed and no pointer reaches it.
            refused("MDUX-X030",
                    "    focus_order: [left, right, below, under, over];\n",
                    "    Overlay { id: stack; width: 80px; height: 40px;\n"
                        + button("under", -1, 0) + button("over", -1, 0) + "    }\n");
            refused("MDUX-X031", "    initial_focus: absent;\n");
            refused("MDUX-X031", "    initial_focus: [left];\n");
        });
    }};

const mdux::spec::Register tables{
    "An accepted order is compiled with its groups, initial focus and neighbours in both directions", "evidence-unit", [] {
        return scenario("medui-focus-tables", [](mdux::spec::Checks& checks) {
            const Compiled result = compile(screenWith("    focus_order: [[left, right], [below]];\n    initial_focus: right;\n"));
            checks.expect(result.outputs.has_value(), result.first());
            if (!result.outputs.has_value()) {
                return;
            }
            const auto read = md::readPackage(result.outputs->packageJson, "package.json");
            checks.expect(read.ok(), "the artifact reads back");
            if (!read.ok()) {
                return;
            }
            const ms::ScreenPackage package = read.document.package();
            checks.expect(package.initialFocus == "right", "the initial focus survives");
            checks.expect(package.focusOrder.size() == 3 && package.focusOrder[2].nodeId == "below" && package.focusOrder[2].group == 1, "groups");
            checks.expect(package.neighbours.size() == 3 && package.neighbours[0].towards[ms::towardsRight] == 1
                              && package.neighbours[0].towards[ms::towardsDown] == 2 && package.neighbours[1].towards[ms::towardsDown] == 2,
                          "left to right: right of 'left' is 'right', and down reaches 'below'");
            checks.expect(package.mirroredNeighbours.size() == 3 && package.mirroredNeighbours[0].towards[ms::towardsLeft] == 1
                              && package.mirroredNeighbours[0].towards[ms::towardsRight] == ms::noFocusNeighbour,
                          "right to left: the same neighbour is to the left");

            const Compiled plain = compile(screenWith(""));
            checks.expect(plain.outputs.has_value(), plain.first());
            if (!plain.outputs.has_value()) {
                return;
            }
            const auto defaulted = md::readPackage(plain.outputs->packageJson, "package.json");
            checks.expect(defaulted.ok() && defaulted.document.package().focusOrder.empty() && defaulted.document.package().neighbours.size() == 3,
                          "a screen without an order still carries its directions, over compiled node order");
        });
    }};

}  // namespace
