// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `ScreenLock` (#548): what is accepted and each refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-083 Screen lock and cleaning mode
// LLM: the refusals here are what keep a locked screen from hiding or covering anything safety needs.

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

constexpr std::string_view probeSource = "tests/medui/virtual/LockProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/lock-probe.toml";

/// An 800 x 600 screen holding `children`, with `members` on the Screen itself.
[[nodiscard]] std::string screen(const std::string& children, std::string_view members = "") {
    return std::format("Screen LockProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n{}{}}}\n", members, children);
}

constexpr std::string_view common = "width: 400px; height: 160px; label: t(\"STR-GA-UNLOCK-HOLD\"); source: \"ui.lock\"; requirement: \"SRS-1\"; ";
constexpr std::string_view byHold  = "mode: Lock; unlock: HoldToUnlock; hold: 2000 ms;";
constexpr std::string_view bySlide = "mode: Cleaning; unlock: SlideToUnlock;";

[[nodiscard]] std::string lockNode(std::string_view declared, std::string_view id = "guard") {
    return std::format("    ScreenLock {{ id: {}; {}{} }}\n", id, common, declared);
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
    std::string recipe = std::format("[package]\nid = \"lock-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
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

const mdux::spec::Register locks{
    "A ScreenLock declares exactly what its gesture needs and shares its pixels with nothing",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-compile")
            .Given("screens holding a ScreenLock", [] {})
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
                      accepted(screen(lockNode(byHold)), "a HoldToUnlock");
                      accepted(screen(lockNode(bySlide)), "a SlideToUnlock");

                      refused(screen(lockNode("mode: Lock; unlock: HoldToUnlock;")), "MDUX-X009", "a hold without its duration");
                      refused(screen(lockNode("mode: Sleep; unlock: SlideToUnlock;")), "MEDUI-E034", "an unknown mode");
                      refused(screen(lockNode("mode: Lock; unlock: Tap;")), "MEDUI-E034", "an unknown gesture");
                      refused(screen(lockNode("mode: Lock; unlock: SlideToUnlock; hold: 2000 ms;")), "MDUX-X007", "a hold on a slide");
                      refused(screen(lockNode("mode: Lock; unlock: HoldToUnlock; hold: 500 ms;")), "MDUX-X021", "a hold that is too short");
                      refused(screen(lockNode("mode: Lock; unlock: HoldToUnlock; hold: 20 s;")), "MDUX-X021", "a hold that is too long");
                      refused(screen(lockNode("mode: Lock; unlock: HoldToUnlock; hold: 2010 ms;")), "MDUX-X021", "a hold off the step");
                      refused(screen("    ScreenLock { id: guard; width: 400px; height: 160px; mode: Lock; unlock: SlideToUnlock; label: "
                                     "t(\"STR-GA-UNLOCK-SLIDE\"); source: \"ui.lock\"; }\n"),
                              "MEDUI-E012",
                              "a lock with no requirement");
                      refused(screen("    @safety_critical(cv_check: [Bounds])\n" + lockNode(byHold)), "MEDUI-E037", "a golden on a lock");
                      refused(screen(lockNode(byHold) + lockNode(bySlide, "second")), "MDUX-X063", "two locks");
                      refused(screen("    Overlay { id: stack; width: 400px; height: 200px;\n" + lockNode(byHold)
                                     + "    Label { id: over; width: 100px; height: 28px; text: t(\"STR-GA-APPLY\"); color: Theme.Colors.Title; }\n    }\n"),
                              "MDUX-X063",
                              "something drawn over a lock");
                      refused(screen("    ScreenLock { id: guard; width: 150px; height: 160px; mode: Lock; unlock: SlideToUnlock; label: "
                                     "t(\"STR-GA-UNLOCK-SLIDE\"); source: \"ui.lock\"; requirement: \"SRS-1\"; }\n"),
                              "MEDUI-E051",
                              "a lock too small for its gesture");
                      refused(screen(lockNode(bySlide), "    focus_order: [];\n"), "MDUX-X065", "a slide on a screen operated without a pointer");
                      refused(screen("    ScreenLock { id: guard; width: 400px; height: 160px; mode: Lock; unlock: HoldToUnlock; hold: 2000 ms; label: "
                                     "t(\"STR-LOCK-RELEASE\"); source: \"ui.lock\"; requirement: \"SRS-1\"; }\n"),
                              "MDUX-X066",
                              "a label that reads as the release word");
                      refused(screen("    Drawer { id: side; width: 400px; height: 400px; edge: Start; source: \"view.drawer\";\n" + lockNode(byHold) + "    }\n"),
                              "MDUX-X039",
                              "a lock in a drawer");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
