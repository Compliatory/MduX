// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/verify_ui
// Role: BDD scenarios for the views mdux-verify-ui renders of a paged Menu inside Tabs (#534).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-070 Paged containers, ADR-071 Menus over the navigation graph
// LLM: The menu is on the first tab, so the second tab's view removes it and a menu page must still be reached.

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

const mdux::spec::Register aMenuInATabIsSeenPageByPage{
    "mdux-verify-ui renders every page of a menu inside a tab, and keeps the tabs bound where the menu is absent (#534)",
    "verify",
    [] {
        return speclab::Test("verify-ui-menu-in-a-tab")
            .Given("two tabs, the first holding a menu of five items two rows and a strip high", [] {})
            .When("the production driver verifies the compiled screen", [] {})
            .Then("it passes, with obligations for the menu's second page and the second tab",
                  [] {
                      mdux::spec::Checks             checks;
                      mdux::test::TemporaryDirectory root{"mdux-verify-ui-menu-tab"};
                      const std::filesystem::path    repo{MDUX_REPO_ROOT};
                      const std::string              source =
                          "Screen MenuTab {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 800px, 600px;\n"
                          "    Tabs { id: tabs; width: 480px; height: 320px; tabs: [t(\"STR-GA-TAB-DISPLAY\"), t(\"STR-GA-TAB-SERVICE\")]; source: \"view.tab\";\n"
                          "        Column { id: first; width: Fill; height: Fill; spacing: 8px;\n"
                          "            Label { id: lead; width: 300px; height: 24px; text: t(\"STR-GA-FIRST-PAGE\"); color: Theme.Colors.Title; }\n"
                          "            Menu { id: menu; width: 320px; height: 168px; "
                          "items: [t(\"STR-GA-PAGE-LAYOUT\"), t(\"STR-GA-PAGE-ACTIONS\"), t(\"STR-GA-PAGE-CHOICE\"), "
                          "t(\"STR-GA-PAGE-SELECTION\"), t(\"STR-GA-PAGE-RANGE\")]; "
                          "targets: [screen(\"a\"), screen(\"b\"), screen(\"c\"), screen(\"d\"), screen(\"e\")]; }\n"
                          "        }\n"
                          "        Column { id: second; width: Fill; height: Fill;\n"
                          "            Label { id: text; width: 300px; height: 24px; text: t(\"STR-GA-FIRST-PAGE\"); color: Theme.Colors.Title; }\n"
                          "        }\n    }\n}\n";
                      const std::string recipeText =
                          "[package]\nid = \"menu-tab\"\nsource = \"virtual/MenuTab.medui\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n"
                          "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n"
                          "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n"
                          "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
                          "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
                          "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
                          "\"generated/text/gallery-vi-vn/package.json\"]\n";
                      // The same screen with and without the menu: the second tab's view must not tell them apart.
                      const auto verified = [&](const std::string& screen, std::string_view folder) {
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = md::parseRecipe(recipeText, "virtual/menu-tab.toml", diagnostics);
                          Assertions::require(recipe.has_value(), "the recipe parses");
                          const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                              if (path.generic_string().ends_with("virtual/MenuTab.medui")) {
                                  const auto bytes = std::as_bytes(std::span{screen});
                                  return std::vector<std::byte>{bytes.begin(), bytes.end()};
                              }
                              return md::readFile(path);
                          };
                          const auto outputs = md::run(*recipe, "virtual/menu-tab.toml", std::as_bytes(std::span{recipeText}), repo, diagnostics, nullptr, reader);
                          Assertions::require(outputs.has_value(), "the screen compiles: {}", diagnostics.empty() ? std::string{} : diagnostics.front().message);
                          const std::filesystem::path bundle = root.path() / folder / "screen" / "menu-tab";
                          Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");
                          return vu::run(bundle, vu::RunOptions{.artifactRoot = repo / "generated", .frameImageDirectory = root.path() / folder / "frames"});
                      };
                      std::string bare  = source;
                      const auto  begin = bare.find("            Menu {");
                      bare.erase(begin, bare.find('\n', begin) + 1 - begin);

                      const vu::RunResult result = verified(source, "with");
                      const vu::RunResult twin   = verified(bare, "without");
                      checks.expect(result.state == vu::RunState::Passed,
                                    std::format("every view holds ({})", result.diagnostics.empty() ? std::string{} : result.diagnostics.front().message));
                      const auto checked = [&](std::string_view prefix) {
                          return std::ranges::any_of(result.obligations, [&](const vu::Obligation& each) { return each.nodeId.starts_with(prefix); });
                      };
                      // Views are the first tab's three menu pages and then the second tab.
                      checks.expect(checked("menu@1/") && checked("menu@2/"), "the menu's later pages are verified");
                      checks.expect(checked("tabs@3/"), "the second tab is verified");
                      checks.expect(checked("text"), "its own label is verified");

                      // The second tab is the fourth view with the menu and the second without it.
                      const auto frames = [&](const vu::RunResult& run, std::string_view page) {
                          std::vector<std::string> contents;
                          for (const std::filesystem::path& path : run.frameImages) {
                              if (path.parent_path().filename() == page) {
                                  std::ifstream in{path, std::ios::binary};
                                  contents.emplace_back(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
                              }
                          }
                          return contents;
                      };
                      const auto shown = frames(result, "page-3");
                      checks.expect(!shown.empty() && shown == frames(twin, "page-1"), "the tabs stay bound where the menu is absent");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aSharedMenuStaysOnItsFirstPage{
    "mdux-verify-ui leaves a menu outside the tabs on its first page while it walks a menu inside a later tab (#534)",
    "verify",
    [] {
        return speclab::Test("verify-ui-menu-beside-tabs")
            .Given("a paged menu above two tabs, the second holding a paged menu", [] {})
            .When("two screens differing only in the outer menu's later items are verified", [] {})
            .Then("the second tab's frames are the same, the outer menu showing its first page on each",
                  [] {
                      mdux::spec::Checks             checks;
                      mdux::test::TemporaryDirectory root{"mdux-verify-ui-menu-beside"};
                      const std::filesystem::path    repo{MDUX_REPO_ROOT};
                      const std::string              recipeText =
                          "[package]\nid = \"menu-tab\"\nsource = \"virtual/MenuTab.medui\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n"
                          "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n"
                          "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n"
                          "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
                          "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
                          "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
                          "\"generated/text/gallery-vi-vn/package.json\"]\n";
                      const auto menu = [](std::string_view id, std::initializer_list<std::string_view> items) {
                          std::string words;
                          std::string targets;
                          for (const std::string_view item : items) {
                              words   += std::format("{}t(\"STR-GA-PAGE-{}\")", words.empty() ? "" : ", ", item);
                              targets += std::format("{}screen(\"{}\")", targets.empty() ? "" : ", ", item);
                          }
                          return std::format("Menu {{ id: {}; width: 320px; height: 168px; items: [{}]; targets: [{}]; }}\n", id, words, targets);
                      };
                      const auto verified = [&](const std::string& outer, std::string_view folder) {
                          const std::string source =
                              "Screen MenuTab {\n    layout: Vertical { spacing: 8px; padding: 0px; }\n    surface: 800px, 600px;\n    " + outer
                              + "    Tabs { id: tabs; width: 480px; height: 320px; tabs: [t(\"STR-GA-TAB-DISPLAY\"), t(\"STR-GA-TAB-SERVICE\")]; source: \"view.tab\";\n"
                                "        Column { id: first; width: Fill; height: Fill;\n"
                                "            Label { id: text; width: 300px; height: 24px; text: t(\"STR-GA-FIRST-PAGE\"); color: Theme.Colors.Title; }\n"
                                "        }\n"
                                "        Column { id: second; width: Fill; height: Fill; spacing: 8px;\n"
                                "            Label { id: lead; width: 300px; height: 24px; text: t(\"STR-GA-SECOND-PAGE\"); color: Theme.Colors.Title; }\n"
                                "            "
                              + menu("inner", {"LAYOUT", "ACTIONS", "CHOICE", "SELECTION", "RANGE"}) + "        }\n    }\n}\n";
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = md::parseRecipe(recipeText, "virtual/menu-tab.toml", diagnostics);
                          Assertions::require(recipe.has_value(), "the recipe parses");
                          const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                              if (path.generic_string().ends_with("virtual/MenuTab.medui")) {
                                  const auto bytes = std::as_bytes(std::span{source});
                                  return std::vector<std::byte>{bytes.begin(), bytes.end()};
                              }
                              return md::readFile(path);
                          };
                          const auto outputs = md::run(*recipe, "virtual/menu-tab.toml", std::as_bytes(std::span{recipeText}), repo, diagnostics, nullptr, reader);
                          Assertions::require(outputs.has_value(), "the screen compiles: {}", diagnostics.empty() ? std::string{} : diagnostics.front().message);
                          const std::filesystem::path bundle = root.path() / folder / "screen" / "menu-tab";
                          Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");
                          return vu::run(bundle, vu::RunOptions{.artifactRoot = repo / "generated", .frameImageDirectory = root.path() / folder / "frames"});
                      };
                      // The same first page of two items, then different words.
                      const vu::RunResult one   = verified(menu("outer", {"LAYOUT", "ACTIONS", "CHOICE", "SELECTION", "RANGE"}), "one");
                      const vu::RunResult other = verified(menu("outer", {"LAYOUT", "ACTIONS", "RANGE", "CHOICE", "SELECTION"}), "other");
                      checks.expect(one.state == vu::RunState::Passed && other.state == vu::RunState::Passed,
                                    std::format("both hold ({})", one.diagnostics.empty() ? std::string{} : one.diagnostics.front().message));

                      const auto frames = [](const vu::RunResult& run, std::string_view page) {
                          std::vector<std::string> contents;
                          for (const std::filesystem::path& path : run.frameImages) {
                              if (path.parent_path().filename() == page) {
                                  std::ifstream in{path, std::ios::binary};
                                  contents.emplace_back(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
                              }
                          }
                          return contents;
                      };
                      // Views 0 to 2 walk the outer menu on the first tab; 3 to 5 the inner menu on the second.
                      for (const std::string_view page : {"page-3", "page-4", "page-5"}) {
                          const auto shown = frames(one, page);
                          checks.expect(!shown.empty() && shown == frames(other, page), std::format("{}: the outer menu is on its first page", page));
                      }
                      checks.expect(frames(one, "page-1") != frames(other, "page-1"), "its second page is walked on the first tab");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
