// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Menu` (#534): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-071 Menus over the navigation graph
// LLM: A probe screen names targets no product holds: only the product compile checks them (ProductTests.cpp).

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

constexpr std::string_view probeSource = "tests/medui/virtual/MenuProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/menu-probe.toml";

/// A menu of `items` words and `targets` screens, `height` pixels tall.
[[nodiscard]] std::string menu(const std::vector<std::string_view>& items, std::size_t targets, int height = 224) {
    std::string words;
    for (const std::string_view item : items) {
        words += std::format("{}t(\"{}\")", words.empty() ? "" : ", ", item);
    }
    std::string screens;
    for (std::size_t index = 0; index < targets; ++index) {
        screens += std::format("{}screen(\"target-{}\")", index == 0 ? "" : ", ", index);
    }
    return std::format("    Menu {{ id: menu; width: 320px; height: {}px; items: [{}]; targets: [{}]; }}\n", height, words, screens);
}

[[nodiscard]] std::string screen(const std::string& body) {
    return "Screen MenuProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 800px, 600px;\n" + body + "}\n";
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
    std::string recipe = std::format("[package]\nid = \"menu-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register menus{
    "A menu compiles whole or paged, and refuses what it cannot show or lead to",
    "evidence-unit",
    [] {
        return speclab::Test("medui-menu-compile")
            .Given("screens holding a Menu", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks                  checks;
                      const std::vector<std::string_view> three{"STR-GA-PAGE-LAYOUT", "STR-GA-PAGE-ACTIONS", "STR-GA-PAGE-CHOICE"};

                      const auto whole = compile(screen(menu(three, 3)));
                      checks.expect(whole.built, "a menu showing every item compiles: " + whole.first());
                      const auto paged = compile(screen(menu(three, 3, 112)));  // one row and the strip
                      checks.expect(paged.built, "a paged menu compiles: " + paged.first());

                      checks.expect(compile(screen(menu(three, 2))).coded("MDUX-X005"), "fewer targets than items");
                      checks.expect(compile(screen(menu({"STR-GA-PAGE-LAYOUT", "STR-GA-PAGE-LAYOUT"}, 2))).coded("MDUX-X006"), "two items reading the same");
                      checks.expect(compile(screen(menu(std::vector<std::string_view>(33, "STR-GA-PAGE-LAYOUT"), 33))).coded("MDUX-X013"), "33 items");
                      const auto flat = compile(screen(menu(three, 3, 64)));
                      checks.expect(flat.coded("MEDUI-E051"), "no row above the paging strip: " + flat.first());
                      checks.expect(!compile(screen("    Menu { id: menu; width: 320px; height: 224px; items: [t(\"STR-GA-PAGE-LAYOUT\")]; targets: [\"setup\"]; }\n"))
                                         .built,
                                    "a target that is no screen reference");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
