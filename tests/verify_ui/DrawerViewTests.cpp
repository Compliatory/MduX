// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/verify_ui
// Role: BDD scenarios for the frame mdux-verify-ui renders of an open Drawer (#534).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-072 Drawers at a logical edge
// LLM: The label's words are left of the drawer, so only a frame that still draws the label shows them.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.verify.driver;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"
#include "../framework/TemporaryDirectory.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
namespace vu  = mdux::tools::verify;
using speclab::core::Assertions;

const mdux::spec::Register anOpenDrawerLeavesTheRestDrawn{
    "mdux-verify-ui draws the part of a node an open drawer leaves uncovered (#534)",
    "verify",
    [] {
        return speclab::Test("verify-ui-drawer-partly-covered")
            .Given("a label whose far end a drawer at the End edge covers, its words clear of it", [] {})
            .When("the screen is verified with and without the label", [] {})
            .Then("the open view's frames differ, and nothing is claimed about the touched label there",
                  [] {
                      mdux::spec::Checks             checks;
                      mdux::test::TemporaryDirectory root{"mdux-verify-ui-drawer"};
                      const std::filesystem::path    repo{MDUX_REPO_ROOT};
                      const std::string              recipeText =
                          "[package]\nid = \"drawer-probe\"\nsource = \"virtual/DrawerProbe.medui\"\nsurfaceWidth = 800\nsurfaceHeight = 400\n\n"
                          "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n"
                          "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n"
                          "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
                          "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
                          "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
                          "\"generated/text/gallery-vi-vn/package.json\"]\n";
                      const auto verified = [&](std::string_view beneath, std::string_view folder) {
                          const std::string source = std::format(
                              "Screen DrawerProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 800px, 400px;\n"
                              "    Overlay {{ id: area; width: 800px; height: 400px;\n{}"
                              "        Drawer {{ id: side; width: 336px; height: 400px; edge: End; source: \"view.drawer\";\n"
                              "            Label {{ id: inside; width: 320px; height: 24px; text: t(\"STR-GA-SECOND-PAGE\"); color: Theme.Colors.Title; }}\n"
                              "        }}\n    }}\n}}\n",
                              beneath);
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = md::parseRecipe(recipeText, "virtual/drawer-probe.toml", diagnostics);
                          Assertions::require(recipe.has_value(), "the recipe parses");
                          const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                              if (path.generic_string().ends_with("virtual/DrawerProbe.medui")) {
                                  const auto bytes = std::as_bytes(std::span{source});
                                  return std::vector<std::byte>{bytes.begin(), bytes.end()};
                              }
                              return md::readFile(path);
                          };
                          const auto outputs =
                              md::run(*recipe, "virtual/drawer-probe.toml", std::as_bytes(std::span{recipeText}), repo, diagnostics, nullptr, reader);
                          Assertions::require(outputs.has_value(), "the screen compiles: {}", diagnostics.empty() ? std::string{} : diagnostics.front().message);
                          const std::filesystem::path bundle = root.path() / folder / "screen" / "drawer-probe";
                          Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");
                          return vu::run(bundle, vu::RunOptions{.artifactRoot = repo / "generated", .frameImageDirectory = root.path() / folder / "frames"});
                      };
                      const vu::RunResult with = verified(
                          "        Label { id: beneath; width: 600px; height: 24px; text: t(\"STR-GA-FIRST-PAGE\"); color: Theme.Colors.Title; }\n", "with");
                      const vu::RunResult without = verified("", "without");
                      checks.expect(with.state == vu::RunState::Passed,
                                    std::format("both views hold ({})", with.diagnostics.empty() ? std::string{} : with.diagnostics.front().message));

                      // View 1 is the drawer open.
                      const auto open = [](const vu::RunResult& run) {
                          std::vector<std::string> contents;
                          for (const std::filesystem::path& path : run.frameImages) {
                              if (path.parent_path().filename() == "page-1") {
                                  std::ifstream in{path, std::ios::binary};
                                  contents.emplace_back(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
                              }
                          }
                          return contents;
                      };
                      checks.expect(!open(with).empty() && open(with) != open(without), "the label's uncovered words are in the open frame");
                      checks.expect(std::ranges::none_of(with.obligations, [](const vu::Obligation& each) { return each.nodeId.starts_with("beneath@"); }),
                                    "no check of the label is claimed for the open view");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
