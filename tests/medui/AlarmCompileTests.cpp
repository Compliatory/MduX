// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `AlarmBanner` and `AlarmList` (#537): what is accepted and each refusal,
//       the occluded alarm region first.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-062 Alarm presentation
// LLM: The source is a virtual file; the font, text and recipe paths are the committed alarm panel's.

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

constexpr std::string_view probeSource = "tests/medui/virtual/AlarmProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/alarm-probe.toml";

constexpr std::string_view messages = "messages: [t(\"STR-AP-MSG-SENSOR\"), t(\"STR-AP-MSG-LIMIT\")];";

[[nodiscard]] std::string banner(std::string_view extra = "source: \"a\"; requirement: \"REQ-1\";", int height = 40) {
    return std::format("AlarmBanner {{ id: banner; width: 480px; height: {}px; {} {} }}\n", height, extra, messages);
}

[[nodiscard]] std::string screen(const std::string& body) {
    return "Screen AlarmProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 480px, 320px;\n" + body + "}\n";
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
    std::string recipe = std::format("[package]\nid = \"alarm-probe\"\nsource = \"{}\"\nsurfaceWidth = 480\nsurfaceHeight = 320\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n";
    recipe += "[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/alarm-panel-en-us/package.json\", "
              "\"generated/text/alarm-panel-fr-fr/package.json\", \"generated/text/alarm-panel-ru-ru/package.json\", "
              "\"generated/text/alarm-panel-vi-vn/package.json\"]\n";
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

const mdux::spec::Register alarms{
    "An alarm component compiles with a closed message list and nothing drawn over it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-alarm-compile")
            .Given("screens holding alarm components", [] {})
            .When("they are compiled", [] {})
            .Then("only the closed forms are accepted and an occluded region is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         ok = compile(screen(banner()));
                      checks.expect(ok.built, "a banner compiles: " + ok.first());
                      const auto untraced = compile(screen(banner("source: \"a\";")));
                      checks.expect(!untraced.built && untraced.coded("MEDUI-E012"), "a requirement is required: " + untraced.first());
                      const auto short_ = compile(screen(banner("source: \"a\"; requirement: \"REQ-1\";", 16)));
                      checks.expect(!short_.built, "a region too short for a row is refused");
                      const auto many = compile(screen(std::format(
                          "AlarmList {{ id: active; width: 480px; height: 300px; source: \"a\"; requirement: \"REQ-1\"; max_rows: 9; {} }}\n",
                          messages)));
                      checks.expect(!many.built, "more rows than are drawn are refused: " + many.first());

                      const auto laid = compile(screen(std::format(
                          "Overlay {{ id: stack; width: 480px; height: 40px; {} Label {{ id: over; width: 100px; height: 20px; text: t(\"STR-AP-ACK\"); color: Theme.Colors.Title; }} }}\n",
                          banner())));
                      checks.expect(!laid.built && laid.coded("MDUX-X034"), "a later node over the region is refused: " + laid.first());

                      const auto listed = compile(screen(std::format(
                          "Dropdown {{ id: pick; width: 480px; height: 28px; source: \"p\"; requirement: \"REQ-1\"; options: [t(\"STR-AP-ACK\"), "
                          "t(\"STR-AP-PAUSE\")]; visible_rows: 2; color: Theme.Colors.Title; }}\n{}",
                          banner())));
                      checks.expect(!listed.built && listed.coded("MDUX-X034"), "an open list over the region is refused: " + listed.first());

                      // A notice may not share the region's place in either order (#536).
                      constexpr std::string_view notice = "Toast { id: note; width: 480px; height: 40px; messages: [t(\"STR-AP-ACK\")]; source: \"n\"; "
                                                          "queue: 1; duration: 4000 ms; }";
                      for (const bool before : {true, false}) {
                          const auto shared = compile(screen(std::format("Overlay {{ id: stack; width: 480px; height: 40px; {} {} }}\n",
                                                                         before ? std::string{notice} : banner(),
                                                                         before ? banner() : std::string{notice})));
                          checks.expect(!shared.built && shared.coded("MDUX-X034"), "a notice over the region is refused: " + shared.first());
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
