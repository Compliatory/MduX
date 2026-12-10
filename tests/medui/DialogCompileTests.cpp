// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Dialog` and `MessageBox` (#533): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-061 Modal dialogs
// LLM: The source is a virtual file; the font, text and recipe paths are the committed gallery's.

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

constexpr std::string_view probeSource = "tests/medui/virtual/DialogProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/dialog-probe.toml";

[[nodiscard]] std::string dialog(std::string_view id, std::string_view fields, int height = 184) {
    return std::format("    {} {{ id: {}; width: 600px; height: {}px; title: t(\"STR-GA-C-DIALOG\"); source: \"S\";\n        {}\n    }}\n",
                       id == "box" ? "MessageBox" : "Dialog",
                       id,
                       height,
                       fields);
}

[[nodiscard]] std::string screen(const std::string& body) {
    return "Screen DialogProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 800px, 600px;\n" + body + "}\n";
}

struct Compiled {
    std::vector<cli::Diagnostic> diagnostics;
    bool                         built{false};

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) { return each.code == code; });
    }
    [[nodiscard]] bool says(std::string_view needle) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) { return each.message.contains(needle); });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source) {
    std::string recipe = std::format("[package]\nid = \"dialog-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register dialogs{
    "A dialog compiles with a closed answer set and is refused otherwise",
    "evidence-unit",
    [] {
        return speclab::Test("medui-dialog-compile")
            .Given("screens holding dialogs", [] {})
            .When("they are compiled", [] {})
            .Then("only the closed forms are accepted",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  asked = "buttons: OkCancel; requirement: \"REQ-1\";";
                      const auto         ok    = compile(screen(dialog("ask", asked)));
                      checks.expect(ok.built, "a dialog compiles: " + ok.first());
                      const auto box = compile(screen(dialog("box", "buttons: YesNo; text: t(\"STR-GA-DIALOG-TEXT\");")));
                      checks.expect(box.built, "a message box needs no requirement: " + box.first());

                      const auto outside = compile(screen(dialog("ask", "buttons: RetryCancel; requirement: \"REQ-1\";")));
                      checks.expect(!outside.built && outside.says("RetryCancel"), "a member outside the set is refused: " + outside.first());
                      const auto untraced = compile(screen(dialog("ask", "buttons: Ok;")));
                      checks.expect(!untraced.built && untraced.says("requirement"), "a Dialog states a requirement: " + untraced.first());
                      const auto two = compile(screen(dialog("ask", asked) + dialog("more", asked)));
                      checks.expect(!two.built && two.coded("MDUX-X032"), "one dialog a screen: " + two.first());
                      const std::string over = "    Label { id: over; position: 100px, 60px; width: 200px; height: 24px; text: t(\"STR-GA-C-DIALOG\");\n"
                                               "        color: Theme.Colors.Title; }\n";
                      const auto stranger = compile(screen(dialog("ask", asked) + over));
                      checks.expect(!stranger.built, "a positioned sibling over a dialog is refused, though it fits inside it");
                      checks.expect(stranger.says("overlaps"), "and for the overlap: " + stranger.first());
                      const auto small = compile(screen(dialog("ask", asked, 96)));
                      checks.expect(!small.built, "a dialog with no room for a body is refused");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
