// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tests/icon
// Role: mdux-iconbake decomposition, refusal, determinism and package-schema scenarios (#448).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-036 Icons over a baked symbol package
// LLM: The decomposition must cover exactly the '#' pixels, once each: a rectangle over a '.' would change a
//      reviewed symbol, and a gap would drop part of it.

import std;
import speclab;
import mdux.icon.schema;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.iconbake;
#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;
namespace bake = mdux::tools::iconbake;
namespace cli  = mdux::tools::cli;

constexpr std::string_view recipeText = R"(
[package]
id = "ui-symbols"

[symbols]
ids         = ["warning", "warning"]
sources     = ["recipes/icon/ui-symbols/warning-48.txt", "recipes/icon/ui-symbols/warning-24.txt"]
directional = [false, false]
licences    = ["EUPL-1.2", "EUPL-1.2"]
origins     = ["original", "original"]
)";

[[nodiscard]] bool reports(const std::vector<cli::Diagnostic>& diagnostics, std::string_view code) {
    return std::ranges::any_of(diagnostics, [code](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == code;
    });
}

[[nodiscard]] std::optional<bake::BakeOutputs> bakeText(std::string_view text, std::vector<cli::Diagnostic>& diagnostics) {
    const auto recipe = bake::parseRecipe(text, "recipes/icon/probe.toml", diagnostics);
    if (!recipe.has_value()) {
        return std::nullopt;
    }
    return bake::run(*recipe,
                     "recipes/icon/probe.toml",
                     std::as_bytes(std::span{text.data(), text.size()}),
                     std::filesystem::path{MDUX_REPO_ROOT},
                     diagnostics);
}

}  // namespace

const mdux::spec::Register decompositionCoversExactlyTheInk{
    "A bitmap decomposes into rectangles covering each ink pixel once", "evidence-unit", [] {
        return speclab::Test("iconbake-decomposition")
            .Given("a small hollow bitmap with CRLF endings", [] {})
            .When("it is rasterised", [] {})
            .Then("the rectangles reproduce it, merged where runs repeat",
                  [] {
                      const std::array<std::string_view, 4> rows{"####", "#..#", "#..#", "####"};
                      std::vector<cli::Diagnostic>          diagnostics;
                      const auto symbol = bake::rasterSymbol("####\r\n#..#\r\n#..#\r\n####\r\n", "square.txt", diagnostics);
                      Assertions::require(symbol.has_value(), "the bitmap is accepted");
                      mdux::spec::Checks checks;
                      std::array<int, 16> painted{};
                      for (const mdux::medui::IconRect& rect : symbol->rects) {
                          for (int y = rect.y; y < rect.y + rect.height; ++y) {
                              for (int x = rect.x; x < rect.x + rect.width; ++x) {
                                  ++painted[static_cast<std::size_t>(y * 4 + x)];
                              }
                          }
                      }
                      for (std::size_t at = 0; at < painted.size(); ++at) {
                          checks.expect(painted[at] == (rows[at / 4][at % 4] == '#' ? 1 : 0), std::format("pixel {} is covered as drawn", at));
                      }
                      checks.expect(symbol->rects.size() == 4, std::format("two bars and two merged sides, got {}", symbol->rects.size()));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register badBitmapsAreRefused{
    "A ragged, empty-edged or oversized bitmap is refused", "evidence-unit", [] {
        return speclab::Test("iconbake-refusals")
            .Given("bitmaps each wrong in one way", [] {})
            .When("each is rasterised", [] {})
            .Then("none yields a symbol",
                  [] {
                      mdux::spec::Checks checks;
                      const auto refused = [](std::string_view bitmap, std::string_view code) {
                          std::vector<cli::Diagnostic> diagnostics;
                          return !bake::rasterSymbol(bitmap, "probe.txt", diagnostics).has_value() && reports(diagnostics, code);
                      };
                      checks.expect(refused("##\n#\n", "ICB004"), "a ragged row");
                      checks.expect(refused("#o\n##\n", "ICB004"), "an unknown character");
                      checks.expect(refused("", "ICB004"), "an empty file");
                      checks.expect(refused(std::string(65, '#'), "ICB004"), "a side past maxIconExtent");
                      checks.expect(refused("#.\n#.\n", "ICB005"), "a blank right edge");
                      checks.expect(refused("..\n##\n", "ICB005"), "a blank top edge");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register bakingIsDeterministicAndCanonical{
    "Baking twice gives the same bytes, sorted by id and size, and the package reads back", "evidence-unit", [] {
        return speclab::Test("iconbake-deterministic")
            .Given("a recipe listing the larger size first", [] {})
            .When("it is baked twice and parsed", [] {})
            .Then("the bytes match, the sizes ascend and a rewrite reproduces them",
                  [] {
                      std::vector<cli::Diagnostic> diagnostics;
                      const auto                   first  = bakeText(recipeText, diagnostics);
                      const auto                   second = bakeText(recipeText, diagnostics);
                      Assertions::require(first.has_value() && second.has_value(), "both bakes succeed");
                      mdux::spec::Checks checks;
                      checks.expect(first->packageJson == second->packageJson && first->reportJson == second->reportJson, "reproducible");
                      const auto package = mdux::icon::IconPackage::parse(first->packageJson);
                      Assertions::require(package.has_value(), "the package parses");
                      checks.expect(package->symbols.size() == 2 && package->symbols[0].width == 24 && package->symbols[1].width == 48,
                                    "ordered by size");
                      const auto again = package->write();
                      checks.expect(again.has_value() && *again == first->packageJson, "canonical");

                      auto unordered = *package;
                      std::ranges::reverse(unordered.symbols);
                      const auto order = unordered.validate();
                      checks.expect(!order.has_value() && order.error() == mdux::icon::SchemaError::UnorderedSymbols, "order is held");
                      auto unlicensed = *package;
                      unlicensed.symbols[0].licence.clear();
                      const auto licence = unlicensed.validate();
                      checks.expect(!licence.has_value() && licence.error() == mdux::icon::SchemaError::UnrecordedLicence,
                                    "a symbol records its licence");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register recipeArraysMustPair{
    "A recipe whose arrays do not pair, or whose source is missing, is refused", "evidence-unit", [] {
        return speclab::Test("iconbake-recipe")
            .Given("a short array and a missing bitmap", [] {})
            .When("each is baked", [] {})
            .Then("ICB002 and ICB003",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        shortArray{recipeText};
                      shortArray.replace(shortArray.find("[false, false]"), 14, "[false]       ");
                      std::vector<cli::Diagnostic> first;
                      checks.expect(!bakeText(shortArray, first).has_value() && reports(first, "ICB002"), "a short array");
                      std::string missing{recipeText};
                      missing.replace(missing.find("warning-48.txt"), 14, "warning-99.txt");
                      std::vector<cli::Diagnostic> second;
                      checks.expect(!bakeText(missing, second).has_value() && reports(second, "ICB003"), "a missing source");
                      checks.raise();
                  })
            .Execute();
    }};
