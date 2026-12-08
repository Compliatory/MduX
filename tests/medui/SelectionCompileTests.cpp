// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling the list controls (#486): every refusal and the round trip.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-043 Selection from a closed list
// LLM: Each new diagnostic has a case here. MDUX-X010 is the covering rule a later alarm layer must be able
//      to tighten; its cases name what may not be covered, so add to them rather than relaxing one.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.check;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
namespace ms  = mdux::medui;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/SelectionProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/selection-probe.toml";

constexpr std::string_view threeOptions = "t(\"STR-SP-CAT-1\"), t(\"STR-SP-CAT-2\"), t(\"STR-SP-CAT-3\")";

struct Fields {
    std::string_view component = "OptionList";
    std::string_view options   = threeOptions;
    std::string_view rows      = "3";
    std::string_view extra     = "selection: Single;";
    int              height    = 96;
    /// Source written after the control, in the same vertical flow.
    std::string_view below = "";
};

[[nodiscard]] std::string screenWith(const Fields& fields) {
    return std::format("Screen SelectionProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 300px;\n"
                       "    {} {{ id: pick; width: 400px; height: {}px; options: [{}]; source: \"S\"; requirement: \"REQ-1\";\n"
                       "        visible_rows: {}; color: Theme.Colors.Title; {}\n    }}\n{}}}\n",
                       fields.component,
                       fields.height,
                       fields.options,
                       fields.rows,
                       fields.extra,
                       fields.below);
}

[[nodiscard]] std::string recipe() {
    std::string text = std::format("[package]\nid = \"selection-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 300\n\n", probeSource);
    text            += "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 4096\nmaxIndices = 6144\nmaxCommands = 32\n\n";
    text            += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    text            += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/selection-panel-en-us/package.json\", "
                       "\"generated/text/selection-panel-fr-fr/package.json\", \"generated/text/selection-panel-ru-ru/package.json\", "
                       "\"generated/text/selection-panel-vi-vn/package.json\"]\n";
    return text;
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] std::size_t coded(std::string_view code, std::string_view needle = {}) const {
        return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == code && diagnostic.message.contains(needle);
        }));
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source) {
    Compiled          result;
    const std::string recipeText = recipe();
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
        .Given("a screen with a list control", [] {})
        .When("it is checked or compiled", [] {})
        .Then("the selection rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register sourceRules{"Each list rule the source alone breaks is refused by the lint and by the build", "evidence-unit", [] {
                                           return scenario("medui-selection-source-rules", [](mdux::spec::Checks& checks) {
                                               const std::initializer_list<std::tuple<std::string_view, std::string_view, Fields>> cases{
                                                   {  "Multiple without max_selected",  "MDUX-X009",                                     {.extra = "selection: Multiple;"}},
                                                   { "max_selected above the options",  "MDUX-X007",                    {.extra = "selection: Multiple; max_selected: 4;"}},
                                                   {    "max_selected on Single list",  "MDUX-X007",                      {.extra = "selection: Single; max_selected: 1;"}},
                                                   {                  "an even wheel",  "MDUX-X007", {.component = "WheelPicker", .rows = "2", .extra = "", .height = 120}},
                                                   {                      "nine rows",  "MDUX-X007",                                                         {.rows = "9"}},
                                                   {                "an option twice",  "MDUX-X006",               {.options = "t(\"STR-SP-CAT-1\"), t(\"STR-SP-CAT-1\")"}},
                                                   {           "an unknown selection", "MEDUI-E034",                                      {.extra = "selection: Several;"}},
                                                   {"an OptionList with no selection", "MEDUI-E012",                                                         {.extra = ""}},
                                               };
                                               for (const auto& [name, code, fields] : cases) {
                                                   const md::CheckResult linted = md::checkScreen(screenWith(fields), "selection.medui");
                                                   const auto found = std::ranges::count_if(linted.diagnostics, [&](const cli::Diagnostic& diagnostic) {
                                                       return diagnostic.code == code;
                                                   });
                                                   checks.expect(!linted.ok() && found >= 1, std::format("the lint refuses {}", name));
                                                   const Compiled built = compile(screenWith(fields));
                                                   checks.expect(!built.outputs && built.coded(code) >= 1,
                                                                 std::format("the build refuses {}, got {}", name, built.first()));
                                               }
                                           });
                                       }};

const mdux::spec::Register layoutRules{
    "A list too small for its rows, or a dropdown whose list has no room or covers what must stay visible, is refused",
    "evidence-unit",
    [] {
        return scenario("medui-selection-layout-rules", [](mdux::spec::Checks& checks) {
            const Compiled small = compile(screenWith({.height = 60}));
            checks.expect(!small.outputs && small.coded("MEDUI-E051") == 1, std::format("three rows in 60px, got {}", small.first()));

            const Fields dropdown{.component = "Dropdown", .extra = "", .height = 28};
            Fields       tall      = dropdown;
            tall.rows              = "8";
            tall.height            = 40;
            const Compiled nowhere = compile(screenWith(tall));
            checks.expect(!nowhere.outputs && nowhere.coded("MEDUI-E051", "neither") == 1, std::format("no room below or above, got {}", nowhere.first()));

            for (const auto& [what, below] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
                     {      "a CriticalButton",
                      "    CriticalButton { id: stop; width: 200px; height: 40px; label: t(\"STR-SP-CAT-1\"); on_press: TriggerHalt;"
                      " requirement: \"REQ-2\"; color: Theme.Colors.Title; }\n"                                                   },
                     {"a safety critical list",
                      "    @safety_critical(cv_check: [Bounds])\n    OptionList { id: other; width: 400px; height: 96px; options: [t(\"STR-SP-CAT-1\")];"
                      " source: \"O\"; requirement: \"REQ-3\"; visible_rows: 3; selection: Single; color: Theme.Colors.Title; }\n"},
                     {          "a live clock",        "    Clock { id: now; width: 200px; height: 24px; format: TimeSeconds; }\n"}
            }) {
                Fields covering      = dropdown;
                covering.below       = below;
                const Compiled built = compile(screenWith(covering));
                checks.expect(!built.outputs && built.coded("MDUX-X010") == 1, std::format("over {}, got {}", what, built.first()));
            }
        });
    }};

const mdux::spec::Register roundTrip{"A compiled dropdown carries its list, its rows and where it opens", "evidence-unit", [] {
                                         return scenario("medui-selection-round-trip", [](mdux::spec::Checks& checks) {
                                             const Compiled built = compile(screenWith({.component = "Dropdown", .rows = "2", .extra = "", .height = 28}));
                                             checks.expect(built.outputs.has_value(), std::format("compiles, got {}", built.first()));
                                             if (!built.outputs) {
                                                 return;
                                             }
                                             const md::PackageReadResult read = md::readPackage(built.outputs->packageJson, "package.json");
                                             const ms::ScreenPackage     view = read.ok() ? read.document.package() : ms::ScreenPackage{};
                                             const auto*                 node = view.find("pick");
                                             const auto*                 spec = node != nullptr ? std::get_if<ms::SelectionSpec>(&node->payload) : nullptr;
                                             checks.expect(spec != nullptr, "the package reads back as a selection");
                                             if (spec == nullptr) {
                                                 return;
                                             }
                                             checks.expect(spec->kind == ms::SelectionKind::Dropdown && spec->mode == ms::SelectionMode::Single
                                                               && spec->maxSelected == 0 && spec->visibleRows == 2 && spec->keys.size() == 3
                                                               && spec->requirement == "REQ-1" && spec->source == "S",
                                                           "the fields are the authored ones");
                                             checks.expect(spec->popup == ms::NodeRect{0, 28, 400, 80},
                                                           "two rows of the node's height and a pager, under the node");
                                         });
                                     }};

}  // namespace
