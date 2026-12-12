// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Toast` (#536): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-074 Transient notices restricted to non-safety information
// LLM: MDUX-X044 is the safety restriction; MDUX-X010 here is stricter than a Dropdown list's covering rule.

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

constexpr std::string_view probeSource = "tests/medui/virtual/ToastProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/toast-probe.toml";

/// An 800 x 600 screen: `above`, then an Overlay holding `children` with its Toast at the bottom.
[[nodiscard]] std::string screen(const std::string& children, std::string_view above = "") {
    return std::format("Screen ToastProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 800px, 600px;\n{}"
                       "    Overlay {{\n        id: area; width: 800px; height: 400px; align: Center; valign: Bottom;\n{}    }}\n}}\n",
                       above,
                       children);
}

constexpr std::string_view fields = "width: 400px; height: 64px; messages: [t(\"STR-GA-APPLY\"), t(\"STR-GA-HALT\")]; "
                                    "source: \"view.notice\"; queue: 2; duration: 4000 ms;";

[[nodiscard]] std::string toast(std::string_view declared = fields, std::string_view annotation = "", std::string_view id = "notices") {
    return std::format("        {}Toast {{ id: {}; {} }}\n", annotation, id, declared);
}

[[nodiscard]] std::string with(std::string_view from, std::string_view to) {
    std::string text{fields};
    text.replace(text.find(from), from.size(), to);
    return text;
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
    std::string recipe = std::format("[package]\nid = \"toast-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register toasts{
    "A Toast carries no safety information, is bounded, and covers only static content",
    "evidence-unit",
    [] {
        return speclab::Test("medui-toast-compile")
            .Given("screens holding a Toast", [] {})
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
                      accepted(screen(toast()), "a Toast");
                      accepted(screen(toast(std::string{fields} + " transition: Fade; fade_duration: 200 ms; easing: Linear;")), "a fading Toast");

                      refused(screen(toast(fields, "@safety_critical(cv_check: [Bounds])\n        ")), "MDUX-X044", "an annotated Toast");
                      refused(screen(toast(std::string{fields} + " requirement: \"SRS-1\";")), "MDUX-X044", "a traced Toast");
                      refused(screen(toast(with("queue: 2", "queue: 9"))), "MDUX-X013", "a queue above the limit");
                      refused(screen(toast(with("queue: 2", "queue: 0"))), "MDUX-X013", "an empty queue");
                      refused(screen(toast(with("t(\"STR-GA-HALT\")", "t(\"STR-GA-APPLY\")"))), "MDUX-X006", "a repeated message");
                      refused(screen(toast(with("4000 ms", "1000 ms"))), "MDUX-X021", "a duration too short to read");
                      refused(screen(toast(with("4000 ms", "4010 ms"))), "MDUX-X021", "a duration off the step");

                      constexpr std::string_view button =
                          "        Button { id: go; width: 400px; height: 64px; label: t(\"STR-GA-APPLY\"); color: Theme.Colors.Title; source: \"a\"; }\n";
                      constexpr std::string_view halt =
                          "        @safety_critical(cv_check: [Bounds])\n        CriticalButton { id: halt; width: 400px; height: 64px; "
                          "label: t(\"STR-GA-HALT\"); color: Theme.Colors.PrimaryAction; on_press: TriggerHalt; requirement: \"SRS-1\"; }\n";
                      refused(screen(std::string{button} + toast()), "MDUX-X010", "a Toast over a button");
                      refused(screen(std::string{halt} + toast()), "MEDUI-E072", "a Toast over a critical control");
                      refused(screen("        Clock { id: now; width: 400px; height: 64px; format: TimeSeconds; }\n" + toast()),
                              "MDUX-X010",
                              "a Toast over a live reading");
                      refused(screen(toast() + std::string{button}), "MDUX-X045", "a control drawn over a Toast");
                      refused(screen(toast() + toast(fields, "", "more")), "MDUX-X045", "a second Toast");
                      refused("Screen ToastProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 800px, 600px;\n"
                                  + toast() + "}\n",
                              "MDUX-X045",
                              "a Toast outside an Overlay");
                      // A node that may be hidden holds none: the notice would be hidden with it.
                      refused(screen("        Drawer { id: side; width: 400px; height: 400px; edge: Start; source: \"view.drawer\";\n" + toast()
                                     + "        }\n"),
                              "MDUX-X039",
                              "a Toast in a drawer");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
