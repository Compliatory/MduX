// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — tests/medui
// Role: BDD scenarios for compiling motion (#531): the committed table panel, and each refusal made by
//       changing one line of it.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-058 Fixed-step animation over injected time
// LLM: MDUX-X020 is the safety rule: no @safety_critical node moves without a requirement that asks for it.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;
import mdux.tools.medui.parser;
import mdux.tools.medui.semantic;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view recipePath = "recipes/screen/table-panel.toml";
constexpr std::string_view sourcePath = "recipes/screen/table-panel/TablePanel.medui";

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& diagnostic) { return diagnostic.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

/// The committed screen with the first `from` replaced by `to`.
[[nodiscard]] Compiled compile(std::string_view from, std::string_view to) {
    const std::filesystem::path root{MDUX_REPO_ROOT};
    const auto                  recipeBytes = md::readFile(root / recipePath);
    const auto                  sourceBytes = md::readFile(root / sourcePath);
    Assertions::require(recipeBytes.has_value() && sourceBytes.has_value(), "the table panel is readable");
    std::string source{reinterpret_cast<const char*>(sourceBytes->data()), sourceBytes->size()};
    if (!from.empty()) {
        const std::size_t at = source.find(from);
        Assertions::require(at != std::string::npos, "the screen holds '{}'", from);
        source.replace(at, from.size(), to);
    }
    Compiled               result;
    const std::string_view recipeText{reinterpret_cast<const char*>(recipeBytes->data()), recipeBytes->size()};
    const auto             parsed = md::parseRecipe(recipeText, recipePath, result.diagnostics);
    Assertions::require(parsed.has_value(), "the recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(sourcePath)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs = md::run(*parsed, recipePath, std::span<const std::byte>{*recipeBytes}, root, result.diagnostics, nullptr, reader);
    return result;
}

const mdux::spec::Register criticalScreens{
    "A screen with a CriticalButton declares no transition",
    "evidence-unit",
    [] {
        return speclab::Test("medui-motion-critical")
            .Given("a screen with a CriticalButton", [] {})
            .When("another control of it declares a transition, and when none does", [] {})
            .Then("it is refused with MDUX-X037, and only then",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refusalsWith = [](std::string_view fields) {
                          const std::string source = std::format(
                              "Screen S {{ layout: Vertical {{ spacing: 0px; padding: 0px; }} surface: 640px, 480px; "
                              "CriticalButton {{ id: halt; }} Row {{ id: row; width: Fill; height: 40px; Button {{ id: go; {} }} }} }}",
                              fields);
                          const auto parsed = md::parse(source, "s.medui");
                          Assertions::require(parsed.ok(), "the source parses");
                          const auto found = md::analyze(*parsed.screen, "s.medui", {}).diagnostics;
                          return std::ranges::count(found, "MDUX-X037", &cli::Diagnostic::code);
                      };
                      checks.expect(refusalsWith("transition: Fade; duration: 200 ms; easing: Linear;") == 1, "a nested transition is refused");
                      checks.expect(refusalsWith("") == 0, "without one it is not");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register refusals{
    "Motion outside the closed sets, or unrequested on a critical node, is refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-motion-refusals")
            .Given("the committed table panel", [] {})
            .When("one line of its motion is changed", [] {})
            .Then("it is refused with its diagnostic",
                  [] {
                      mdux::spec::Checks checks;
                      const Compiled     committed = compile({}, {});
                      checks.expect(committed.outputs.has_value() && committed.outputs->packageJson.contains("\"transitionDurationMs\": 200")
                                        && committed.outputs->packageJson.contains("\"periodMs\": 1000"),
                                    std::format("it compiles as committed (first: {})", committed.first()));
                      const std::vector<std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>> cases{
                          {"an unknown easing", "MEDUI-E034", "easing: EaseInOut;", "easing: Bounce;"},
                          {"a duration too long", "MDUX-X021", "duration: 200 ms;", "duration: 520 ms;"},
                          {"a duration too short", "MDUX-X021", "duration: 200 ms;", "duration: 80 ms;"},
                          {"a duration between steps", "MDUX-X021", "duration: 200 ms;", "duration: 210 ms;"},
                          {"a period outside the set", "MDUX-X021", "period: 1000 ms;", "period: 700 ms;"},
                          {"a critical node asked for by nothing",
                           "MDUX-X020",
                           "ActivityIndicator {",
                           "@safety_critical(cv_check: [Bounds]) ActivityIndicator {"},
                          {"a critical table asked for by nothing", "MDUX-X020", "animation_requirement: \"SRS-TB-MOTION\";", ""},
                          {"a critical table asked for by an empty requirement", "MDUX-X020", "\"SRS-TB-MOTION\"", "\"\""},
                      };
                      for (const auto& [name, code, from, to] : cases) {
                          const Compiled result = compile(from, to);
                          checks.expect(result.coded(code) && !result.outputs.has_value(), std::format("{} is {} (first: {})", name, code, result.first()));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
