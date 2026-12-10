// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling the button families (#487): every refusal and what a package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-044 Button families and hold-to-repeat
// LLM: Each diagnostic of #487 has a case here. MDUX-X011 is the safety rule: repeat never compiles on a
//      CriticalButton or a @safety_critical node.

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
namespace cli = mdux::tools::cli;
namespace ms  = mdux::medui;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/ButtonProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/button-probe.toml";

[[nodiscard]] std::string screenOf(std::string_view node) {
    return std::format("Screen ButtonProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 480px, 276px;\n    {}\n}}\n", node);
}

[[nodiscard]] std::string button(std::string_view extra, std::string_view annotation = "") {
    return screenOf(std::format("{}Button {{ id: b; width: 480px; height: 32px; label: t(\"STR-BP-HOLD\"); source: \"S\"; requirement: \"REQ-1\"; "
                                "color: Theme.Colors.Title; {} }}",
                                annotation,
                                extra));
}

[[nodiscard]] std::string group(std::string_view labels, std::string_view columns, int height = 64) {
    return screenOf(std::format("ButtonGroup {{ id: g; width: 480px; height: {}px; labels: [{}]; columns: {}; source: \"S\"; color: Theme.Colors.Title; }}",
                                height,
                                labels,
                                columns));
}

[[nodiscard]] std::string iconButton(std::string_view icon, std::string_view placement, int height) {
    return screenOf(std::format("IconButton {{ id: i; width: 480px; height: {}px; icon: icon(\"{}\"); label: t(\"STR-BP-NEXT\"); label_placement: {}; "
                                "source: \"S\"; color: Theme.Colors.Title; }}",
                                height,
                                icon,
                                placement));
}

constexpr std::string_view fourKeys = "t(\"STR-BP-KEY-1\"), t(\"STR-BP-KEY-2\"), t(\"STR-BP-KEY-3\"), t(\"STR-BP-KEY-4\")";

[[nodiscard]] std::string recipe(bool icons, bool contrast = true) {
    std::string text = std::format("[package]\nid = \"button-probe\"\nsource = \"{}\"\nsurfaceWidth = 480\nsurfaceHeight = 276\n\n", probeSource);
    text            += "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 64\n\n";
    if (contrast) {
        text += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    }
    if (icons) {
        text += "[icons]\npackages = [\"generated/icon/ui-symbols/package.json\"]\n\n";
    }
    text += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/button-panel-en-us/package.json\", "
            "\"generated/text/button-panel-fr-fr/package.json\", \"generated/text/button-panel-ru-ru/package.json\", "
            "\"generated/text/button-panel-vi-vn/package.json\"]\n";
    return text;
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool coded(std::string_view code, std::string_view needle = {}) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == code && diagnostic.message.contains(needle);
        });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, bool icons = false, bool contrast = true) {
    Compiled          result;
    const std::string recipeText = recipe(icons, contrast);
    const auto        parsed     = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipeText}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen with a button of one of the families", [] {})
        .When("it is compiled", [] {})
        .Then("the button rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{
    "Each button rule is refused with its diagnostic",
    "evidence-unit",
    [] {
        return scenario("medui-button-refusals", [](mdux::spec::Checks& checks) {
            const std::string repeat   = "repeat: Repeat; repeat_delay: 500 ms; repeat_interval: 200 ms;";
            const std::string critical = screenOf(
                "CriticalButton { id: c; width: 480px; height: 32px; label: t(\"STR-BP-HOLD\"); requirement: \"REQ-1\"; color: Theme.Colors.Title; "
                "on_press: TriggerHalt; repeat: Repeat; }");
            const std::vector<std::tuple<std::string_view, std::string_view, std::string>> cases{
                {"repeat on a CriticalButton", "MDUX-X011", critical},
                {"repeat on a @safety_critical node", "MDUX-X011", button(repeat, "@safety_critical(cv_check: [Bounds]) ")},
                {"Repeat without a delay", "MDUX-X009", button("repeat: Repeat; repeat_interval: 200 ms;")},
                {"Repeat without an interval", "MDUX-X009", button("repeat: Repeat; repeat_delay: 500 ms;")},
                {"a duration without Repeat", "MDUX-X007", button("repeat_delay: 500 ms;")},
                {"a duration with None", "MDUX-X007", button("repeat: None; repeat_interval: 200 ms;")},
                {"an interval too short", "MDUX-X007", button("repeat: Repeat; repeat_delay: 500 ms; repeat_interval: 99 ms;")},
                {"a delay too long", "MDUX-X007", button("repeat: Repeat; repeat_delay: 1 min; repeat_interval: 200 ms;")},
                {"a duration of the wrong kind", "MEDUI-E033", button("repeat: Repeat; repeat_delay: 500; repeat_interval: 200 ms;")},
                {"an unknown repeat", "MEDUI-E034", button("repeat: Always;")},
                {"columns that do not divide", "MDUX-X007", group(fourKeys, "3")},
                {"a key twice", "MDUX-X006", group("t(\"STR-BP-KEY-1\"), t(\"STR-BP-KEY-1\")", "2")},
                {"keys too small to press", "MEDUI-E051", group(fourKeys, "2", 40)},
                {"an unknown label placement", "MEDUI-E034", iconButton("check", "Above", 40)},
            };
            for (const auto& [name, code, source] : cases) {
                const Compiled result = compile(source);
                checks.expect(result.coded(code) && !result.outputs.has_value(), std::format("{} is {} (first: {})", name, code, result.first()));
            }
            const Compiled unknown = compile(iconButton("no-such-symbol", "End", 40), true);
            checks.expect(unknown.coded("MEDUI-E035"), std::format("an unknown symbol is MEDUI-E035 (first: {})", unknown.first()));
            const Compiled tooBig = compile(iconButton("warning", "End", 24), true);
            checks.expect(tooBig.coded("MDUX-X004"), std::format("no baked size that fits is MDUX-X004 (first: {})", tooBig.first()));
        });
    }};

const mdux::spec::Register contrastRequired{
    "A screen whose only words are on these controls still has to declare its contrast minima",
    "evidence-unit",
    [] {
        return scenario("medui-button-contrast", [](mdux::spec::Checks& checks) {
            const Compiled keys = compile(group(fourKeys, "2"), false, false);
            checks.expect(!keys.outputs.has_value(), std::format("a ButtonGroup without [contrast] is refused (first: {})", keys.first()));
            std::string leading = iconButton("check", "End", 40);
            leading.insert(leading.find("source: \"S\""), "navigate: Next; requirement: \"REQ-1\"; ");
            const Compiled navigating = compile(leading, true);
            checks.expect(navigating.outputs.has_value() && navigating.outputs->packageJson.contains("\"navigationAction\": \"Next\""),
                          std::format("an IconButton keeps its navigation (first: {})", navigating.first()));
            const Compiled symbol = compile(iconButton("check", "End", 40), true, false);
            checks.expect(!symbol.outputs.has_value(), std::format("an IconButton without [contrast] is refused (first: {})", symbol.first()));
            checks.expect(compile(group(fourKeys, "2")).outputs.has_value() && compile(iconButton("check", "End", 40), true).outputs.has_value(),
                          "and both compile with one");
        });
    }};

const mdux::spec::Register carried{"A compiled package carries the repeat only where it is declared, and the largest symbol that fits", "evidence-unit", [] {
                                       return scenario("medui-button-package", [](mdux::spec::Checks& checks) {
                                           const Compiled held = compile(button("repeat: Repeat; repeat_delay: 1 s; repeat_interval: 250 ms;"));
                                           checks.expect(held.outputs.has_value() && held.outputs->packageJson.contains("\"repeatDelayMs\": 1000")
                                                             && held.outputs->packageJson.contains("\"repeatIntervalMs\": 250"),
                                                         std::format("the durations are compiled to milliseconds (first: {})", held.first()));
                                           const Compiled plain = compile(button("repeat: None;"));
                                           checks.expect(plain.outputs.has_value() && !plain.outputs->packageJson.contains("repeatDelayMs"),
                                                         "None compiles to no repeat");
                                           const Compiled large = compile(iconButton("warning", "End", 56), true);
                                           checks.expect(large.outputs.has_value() && large.outputs->packageJson.contains("\"iconWidth\": 48"),
                                                         std::format("a node with room takes the 48 px bitmap (first: {})", large.first()));
                                           const Compiled small = compile(iconButton("warning", "End", 40), true);
                                           checks.expect(small.outputs.has_value() && small.outputs->packageJson.contains("\"iconWidth\": 24"),
                                                         std::format("a smaller one takes the 24 px bitmap (first: {})", small.first()));
                                       });
                                   }};

}  // namespace
