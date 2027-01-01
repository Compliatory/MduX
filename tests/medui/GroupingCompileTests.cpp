// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Card`, `Tabs` and `Pager` (#532): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-070 Grouping containers
// LLM: Each probe is a whole screen compiled from memory; a refusal is asserted by its code, so a changed code fails here.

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

constexpr std::string_view probeSource = "tests/medui/virtual/GroupingProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/grouping-probe.toml";

[[nodiscard]] std::string label(std::string_view id) {
    return std::format("Label {{ id: {}; width: 400px; height: 24px; text: t(\"STR-GA-FIRST-PAGE\"); color: Theme.Colors.Title; }}", id);
}

[[nodiscard]] std::string page(std::string_view id, const std::string& body) {
    return std::format("        Column {{ id: {}; width: Fill; height: Fill; {} }}\n", id, body);
}

[[nodiscard]] std::string tabs(std::string_view id, const std::string& pages, std::string_view words = "t(\"STR-GA-TAB-DISPLAY\"), t(\"STR-GA-TAB-SERVICE\")") {
    return std::format("    Tabs {{ id: {}; width: 600px; height: 200px; tabs: [{}]; source: \"S\";\n{}    }}\n", id, words, pages);
}

[[nodiscard]] std::string pager(int count, const std::string& pages) {
    return std::format("    Pager {{ id: steps; width: 600px; height: 200px; pages: {}; source: \"S\";\n{}    }}\n", count, pages);
}

[[nodiscard]] std::string screen(const std::string& body) {
    return "Screen GroupingProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 800px, 600px;\n" + body + "}\n";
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
    std::string recipe = std::format("[package]\nid = \"grouping-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register grouping{
    "Grouping containers compile every child and refuse what a page may not hide",
    "evidence-unit",
    [] {
        return speclab::Test("medui-grouping-compile")
            .Given("screens holding Card, Tabs and Pager", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  two = page("a", label("one")) + page("b", label("two"));

                      const auto card = compile(screen("    Card { id: c; width: 600px; height: 120px; title: t(\"STR-GA-CARD-TITLE\"); "
                                                       "background: Theme.Colors.TopbarBackground; border: Theme.Stroke.Thin;\n        "
                                                       + label("inside") + "\n    }\n"));
                      checks.expect(card.built, "a Card compiles: " + card.first());
                      const auto retired = compile(screen("    Card { id: c; width: 600px; height: 120px; background: Theme.Colors.TopbarBackground; "
                                                          "border: Theme.Stroke.Hairline;\n        "
                                                          + label("inside") + "\n    }\n"));
                      checks.expect(!retired.built && retired.first().contains("Theme.Stroke."),
                                    "a stroke step the contract does not name is refused as a token: " + retired.first());
                      const auto borderless = compile(screen("    Card { id: c; width: 600px; height: 120px; background: Theme.Colors.TopbarBackground; "
                                                             "border: Theme.Stroke.None;\n        "
                                                             + label("inside") + "\n    }\n"));
                      checks.expect(borderless.built, "a Card may state that it has no border: " + borderless.first());
                      const auto tabbed = compile(screen(tabs("t", two)));
                      checks.expect(tabbed.built, "a Tabs compiles: " + tabbed.first());
                      const auto paged = compile(screen(pager(2, two)));
                      checks.expect(paged.built, "a Pager compiles: " + paged.first());

                      checks.expect(compile(screen(pager(3, two))).coded("MDUX-X005"), "pages disagreeing with the children");
                      checks.expect(compile(screen(tabs("t", page("a", label("one"))))).coded("MDUX-X005"), "tabs disagreeing with the children");
                      checks.expect(!compile(screen(tabs("t", page("a", label("one")) + "        " + label("two") + "\n"))).built,
                                    "a page that is no container");

                      const std::string critical = "CriticalButton { id: halt; width: 400px; height: 64px; label: t(\"STR-GA-HALT\"); "
                                                   "color: Theme.Colors.PrimaryAction; on_press: TriggerHalt; requirement: \"R\"; }";
                      const auto hidden = compile(screen(tabs("t", page("a", critical) + page("b", label("two")))));
                      checks.expect(hidden.coded("MDUX-X039"), "a CriticalButton on a tab: " + hidden.first());
                      const auto annotated = compile(screen(pager(2, page("a", "@safety_critical(cv_check: [Bounds])\n" + label("one")) + page("b", label("two")))));
                      checks.expect(annotated.coded("MDUX-X039"), "a safety-critical node on a page: " + annotated.first());

                      const auto second = compile(screen(tabs("t", two) + tabs("u", page("c", label("three")) + page("d", label("four")))));
                      checks.expect(second.coded("MDUX-X040"), "a second switcher: " + second.first());

                      const std::string field  = "TextInput { id: code; width: 400px; height: 48px; source: \"C\"; max_length: 4; color: Theme.Colors.Title; }";
                      const std::string keypad = "NumericKeypad { id: keys; width: 240px; height: 192px; keys: DigitsDecimal; target: code; }";
                      std::string       tall   = pager(2, page("a", field) + page("b", keypad));
                      tall.replace(tall.find("height: 200px"), 13, "height: 300px");
                      const auto apart = compile(screen(tall));
                      checks.expect(apart.coded("MDUX-X041"), "a keypad typing into another page: " + apart.first());
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
