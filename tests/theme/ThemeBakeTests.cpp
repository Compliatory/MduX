// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/theme
// Role: mdux-themebake recipe parsing, refusal and determinism scenarios (#398).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// LLM: Host-tool scenarios for the theme baker. A recipe that leaves out a governed token must stay an error: a
//      completed token is a colour that theme's reviewer never saw.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.themebake;
#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;
namespace bake = mdux::tools::themebake;
namespace cli  = mdux::tools::cli;

constexpr std::string_view fullRecipe = R"(
[package]
id = "night"

[colors]
TopbarBackground = "#1E232B"
Title            = "#E6EAF0"
ScoreDigits      = "#3DDC84"
Nominal          = "#3DDC84"
Alert            = "#FFB74D"
Fault            = "#FF5252"
Neutral          = "#8A939E"
PrimaryAction    = "#4C8DFF"
Background       = "#14181E"
Text             = "#E6EAF0"
)";

[[nodiscard]] std::string replaced(std::string text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    Assertions::require(at != std::string::npos, "the recipe fixture contains the text being replaced");
    text.replace(at, from.size(), to);
    return text;
}

[[nodiscard]] bool reports(const std::vector<cli::Diagnostic>& diagnostics, std::string_view code) {
    return std::ranges::any_of(diagnostics, [code](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == code;
    });
}

}  // namespace

const mdux::spec::Register themeBakeIsDeterministic{"Baking the same recipe twice gives the same bytes", "evidence-unit", [] {
                                                        return speclab::Test("themebake-deterministic")
                                                            .Given("a recipe naming every governed colour", [] {})
                                                            .When("it is baked twice", [] {})
                                                            .Then(
                                                                "package and report are byte-identical and the package validates",
                                                                [] {
                                                                    std::vector<cli::Diagnostic> diagnostics;
                                                                    const auto recipe = bake::parseRecipe(fullRecipe, "recipes/theme/night.toml", diagnostics);
                                                                    Assertions::require(recipe.has_value(), "the recipe parses");
                                                                    const auto bytes  = std::as_bytes(std::span{fullRecipe.data(), fullRecipe.size()});
                                                                    const auto first  = bake::run(*recipe, "recipes/theme/night.toml", bytes, diagnostics);
                                                                    const auto second = bake::run(*recipe, "recipes/theme/night.toml", bytes, diagnostics);
                                                                    Assertions::require(first.has_value() && second.has_value(), "both bakes succeed");
                                                                    mdux::spec::Checks checks;
                                                                    checks.expect(first->packageJson == second->packageJson, "the package is reproducible");
                                                                    checks.expect(first->reportJson == second->reportJson, "the report is reproducible");
                                                                    const auto parsed = mdux::theme::ThemePackage::parse(first->packageJson);
                                                                    checks.expect(parsed.has_value() && parsed->header.id == "night",
                                                                                  "the baked package parses back");
                                                                    checks.expect(diagnostics.empty(), "a clean bake reports nothing");
                                                                    checks.raise();
                                                                })
                                                            .Execute();
                                                    }};

const mdux::spec::Register themeBakeRefusals{
    "A theme recipe that is not the whole vocabulary is refused",
    "evidence-unit",
    [] {
        return speclab::Test("themebake-refusals")
            .Given("recipes that omit, invent or malform a colour or name a bad id", [] {})
            .When("each is parsed", [] {})
            .Then("each is refused with its own code and bakes nothing",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         diagnose = [](const std::string& text) {
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = bake::parseRecipe(text, "recipe.toml", diagnostics);
                          return std::pair{recipe.has_value(), diagnostics};
                      };

                      const auto missing = diagnose(replaced(std::string{fullRecipe}, "Neutral          = \"#8A939E\"\n", ""));
                      checks.expect(!missing.first && reports(missing.second, "THB005"), "a missing token is THB005");

                      const auto unknown = diagnose(replaced(std::string{fullRecipe}, "Neutral ", "Neutrall"));
                      checks.expect(!unknown.first && reports(unknown.second, "THB004"), "an unknown token is THB004");

                      const auto malformed = diagnose(replaced(std::string{fullRecipe}, "#8A939E", "8A939E"));
                      checks.expect(!malformed.first && reports(malformed.second, "THB003"), "a colour without # is THB003");

                      const auto shorthand = diagnose(replaced(std::string{fullRecipe}, "#8A939E", "#89E"));
                      checks.expect(!shorthand.first && reports(shorthand.second, "THB003"), "shorthand is THB003");

                      const auto translucent = diagnose(replaced(std::string{fullRecipe}, "#8A939E", "#8A939E80"));
                      checks.expect(!translucent.first && reports(translucent.second, "THB003"), "a translucent colour is THB003");
                      const auto opaqueEight = diagnose(replaced(std::string{fullRecipe}, "#8A939E", "#8A939EFF"));
                      checks.expect(opaqueEight.first, "an explicit opaque alpha is accepted");

                      const auto badId = diagnose(replaced(std::string{fullRecipe}, "id = \"night\"", "id = \"Night Mode\""));
                      checks.expect(!badId.first && reports(badId.second, "THB002"), "an id that is not a slug is THB002");

                      const auto noTable = diagnose("[package]\nid = \"night\"\n");
                      checks.expect(!noTable.first && reports(noTable.second, "THB002"), "a recipe with no [colors] is THB002");

                      const auto unparsed = diagnose("[package\n");
                      checks.expect(!unparsed.first && reports(unparsed.second, "THB001"), "TOML that does not parse is THB001");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register committedThemeRecipesBake{
    "The committed theme recipes bake to what generated/ holds",
    "evidence-unit",
    [] {
        return speclab::Test("themebake-committed")
            .Given("the three recipes under recipes/theme/", [] {})
            .When("each is baked in memory", [] {})
            .Then("the bytes equal the committed package, and `light` is the governed palette",
                  [] {
                      mdux::spec::Checks          checks;
                      const std::filesystem::path root{MDUX_REPO_ROOT};
                      for (const std::string_view id : {"light", "dark", "high-contrast"}) {
                          const std::string recipePath  = std::format("recipes/theme/{}.toml", id);
                          const auto        recipeBytes = bake::readFile(root / recipePath);
                          Assertions::require(recipeBytes.has_value(), "the recipe is readable");
                          const std::string_view       text{reinterpret_cast<const char*>(recipeBytes->data()), recipeBytes->size()};
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = bake::parseRecipe(text, recipePath, diagnostics);
                          Assertions::require(recipe.has_value(), "the committed recipe parses");
                          const auto outputs = bake::run(*recipe, recipePath, *recipeBytes, diagnostics);
                          Assertions::require(outputs.has_value(), "the committed recipe bakes");
                          const auto committed = bake::readFile(root / "generated" / "theme" / std::string{id} / "package.json");
                          Assertions::require(committed.has_value(), "the committed package is readable");
                          const std::string_view committedText{reinterpret_cast<const char*>(committed->data()), committed->size()};
                          checks.expect(outputs->packageJson == committedText, std::format("{} equals its committed package", id));

                          if (id == "light") {
                              const auto parsed = mdux::theme::ThemePackage::parse(outputs->packageJson);
                              Assertions::require(parsed.has_value(), "the light package parses");
                              for (const mdux::medui::ThemeColor& entry : mdux::medui::themeColors) {
                                  checks.expect(parsed->find(entry.token) == mdux::theme::toRgba8(entry.value),
                                                std::format("light holds the governed palette's {}", entry.token));
                              }
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};
