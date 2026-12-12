// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Drawer` (#534): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-072 Drawers at a logical edge
// LLM: MDUX-X010 here is the covering rule of a Dropdown list, applied to the drawer's whole rectangle.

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

constexpr std::string_view probeSource = "tests/medui/virtual/DrawerProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/drawer-probe.toml";

/// An 800 x 600 Overlay holding `children`, under a critical control.
[[nodiscard]] std::string screen(const std::string& children, std::string_view above = "") {
    return std::format("Screen DrawerProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 800px, 600px;\n{}"
                       "    Overlay {{\n        id: area; width: 800px; height: 400px;\n{}    }}\n}}\n",
                       above,
                       children);
}

[[nodiscard]] std::string drawer(std::string_view edge = "Start", std::string_view id = "side", std::string_view content = "") {
    return std::format("        Drawer {{ id: {}; width: 336px; height: 400px; edge: {}; source: \"view.drawer\";\n{}        }}\n", id, edge, content);
}

constexpr std::string_view button = "            Button { id: apply; width: 320px; height: 56px; label: t(\"STR-GA-APPLY\"); color: Theme.Colors.Title; "
                                    "source: \"a\"; }\n";
constexpr std::string_view halt   = "@safety_critical(cv_check: [Bounds])\n            CriticalButton { id: halt; width: 320px; height: 64px; "
                                    "label: t(\"STR-GA-HALT\"); color: Theme.Colors.PrimaryAction; on_press: TriggerHalt; requirement: \"SRS-1\"; }\n";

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
    std::string recipe = std::format("[package]\nid = \"drawer-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register drawers{
    "A drawer sits at an edge of an Overlay and covers nothing that must stay visible",
    "evidence-unit",
    [] {
        return speclab::Test("medui-drawer-compile")
            .Given("screens holding a Drawer", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::string_view edge : {"Start", "End"}) {
                          const auto built = compile(screen(drawer(edge, "side", button)));
                          checks.expect(built.built, std::format("a drawer at the {} edge compiles: {}", edge, built.first()));
                      }
                      const auto refused = [&](const std::string& source, std::string_view code, std::string_view what) {
                          const auto result = compile(source);
                          checks.expect(!result.built && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };
                      refused(screen(drawer("Top", "side", button)), "MEDUI-E034", "an edge outside the closed set");
                      refused("Screen DrawerProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 800px, 600px;\n"
                                  + drawer("Start", "side", button) + "}\n",
                              "MDUX-X043",
                              "a drawer outside an Overlay");
                      refused(screen(drawer("Start", "side", button)
                                     + "        Label { id: over; width: 100px; height: 24px; text: t(\"STR-GA-APPLY\"); color: Theme.Colors.Title; }\n"),
                              "MDUX-X043",
                              "a sibling drawn over the drawer");
                      refused(screen(std::string{halt} + drawer("Start", "side", button)), "MEDUI-E072", "a drawer over a critical control");
                      refused(screen("        Clock { id: now; width: 228px; height: 48px; format: TimeSeconds; }\n" + drawer("Start", "side", button)),
                              "MDUX-X010",
                              "a drawer over a live reading");
                      refused(screen(drawer("Start", "side", halt)), "MDUX-X039", "a critical control inside a drawer");
                      refused(screen(drawer("Start", "side", button) + drawer("End", "other")), "MDUX-X040", "a second drawer");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
