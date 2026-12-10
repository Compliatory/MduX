// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tests/medui
// Role: BDD scenarios for the compile-time text contrast check (issue #445).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-033 Declared text contrast minima
// LLM: Screens and altered themes are served from memory through run()'s InputReader; the font, text and theme
//      packages are the committed ones. A scenario must name the theme it expects to fail, or one theme can hide another.

import std;
import speclab;
import mdux.evidence.report;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;

[[nodiscard]] std::filesystem::path repoRoot() {
    return std::filesystem::path{MDUX_REPO_ROOT};
}

constexpr std::string_view probeSource = "tests/medui/virtual/ContrastProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/contrast-probe.toml";

[[nodiscard]] std::string screenWith(std::string_view body) {
    return std::format("Screen ContrastProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 200px;\n{}\n}}\n", body);
}

[[nodiscard]] std::string label(std::string_view color) {
    return std::format("    Label {{ id: title; width: 240px; height: 40px; text: t(\"STR-EM-TITLE\"); color: Theme.Colors.{}; }}", color);
}

[[nodiscard]] std::string recipeWith(std::string_view contrast) {
    std::string recipe = std::format("[package]\nid = \"contrast-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 200\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 16\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/endoscope-monitor-en-us/package.json\", "
              "\"generated/text/endoscope-monitor-fr-fr/package.json\", \"generated/text/endoscope-monitor-ru-ru/package.json\", "
              "\"generated/text/endoscope-monitor-vi-vn/package.json\"]\n\n";
    recipe += "[themes]\npackages = [\"generated/theme/light/package.json\", \"generated/theme/dark/package.json\", "
              "\"generated/theme/high-contrast/package.json\"]\n\n";
    recipe += contrast;
    return recipe;
}

constexpr std::string_view provisional = "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n";

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;
};

/// Compiles `source` with `recipeText`; `themes` replaces committed theme packages by path.
[[nodiscard]] Compiled compile(const std::string& source, const std::string& recipeText, const std::map<std::string, std::string>& themes = {}) {
    Compiled   result;
    const auto recipe = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    if (!recipe.has_value()) {
        return result;
    }
    const auto bytesOf = [](const std::string& text) {
        const auto view = std::as_bytes(std::span{text});
        return std::vector<std::byte>{view.begin(), view.end()};
    };
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const std::string name = path.generic_string();
        if (name.ends_with(probeSource)) {
            return bytesOf(source);
        }
        for (const auto& [suffix, text] : themes) {
            if (name.ends_with(suffix)) {
                return bytesOf(text);
            }
        }
        return md::readFile(path);
    };
    result.outputs = md::run(*recipe, probeRecipe, std::as_bytes(std::span{recipeText}), repoRoot(), result.diagnostics, nullptr, reader);
    return result;
}

/// The committed theme `id` with `token` given the colour of `like`.
[[nodiscard]] std::string themeWith(std::string_view id, std::string_view token, std::string_view like) {
    const auto bytes = md::readFile(repoRoot() / "generated" / "theme" / std::string{id} / "package.json");
    speclab::core::Assertions::require(bytes.has_value(), "the committed theme is readable");
    auto package = mdux::theme::ThemePackage::parse(std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    speclab::core::Assertions::require(package.has_value(), "the committed theme parses");
    const auto source = package->find(std::format("Theme.Colors.{}", like));
    for (auto& entry : package->colors) {
        if (entry.token == std::format("Theme.Colors.{}", token)) {
            entry.rgba8 = *source;
        }
    }
    auto text = package->write();
    speclab::core::Assertions::require(text.has_value(), "the altered theme serialises");
    return *text;
}

[[nodiscard]] std::size_t naming(std::span<const cli::Diagnostic> diagnostics, std::string_view first, std::string_view second = {}) {
    return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == "MDUX-X001" && diagnostic.message.contains(first) && diagnostic.message.contains(second);
    }));
}

[[nodiscard]] std::string firstMessage(std::span<const cli::Diagnostic> diagnostics) {
    return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
}

}  // namespace

const mdux::spec::Register contrastFailsInEachThemeAlone{
    "A pair below the minimum in one approved theme alone fails the build and names that theme",
    "evidence-unit",
    [] {
        return speclab::Test("medui-contrast-each-theme")
            .Given("a Title label, and each approved theme in turn with Title made the colour of Background", [] {})
            .When("the screen is compiled", [] {})
            .Then("exactly one MDUX-X001 names the altered theme", [] {
                mdux::spec::Checks checks;
                const Compiled     clean = compile(screenWith(label("Title")), recipeWith(provisional));
                checks.expect(clean.outputs.has_value(), std::format("the committed themes pass, got {}", firstMessage(clean.diagnostics)));
                for (const std::string_view id : {"light", "dark", "high-contrast"}) {
                    const Compiled broken = compile(screenWith(label("Title")),
                                                    recipeWith(provisional),
                                                    {{std::format("generated/theme/{}/package.json", id), themeWith(id, "Title", "Background")}});
                    checks.expect(!broken.outputs.has_value(), std::format("{} fails the build", id));
                    checks.expect(broken.diagnostics.size() == 1 && naming(broken.diagnostics, std::format("theme '{}'", id), "at 1.00:1") == 1,
                                  std::format("one diagnostic names {}, got {} ({})", id, broken.diagnostics.size(), firstMessage(broken.diagnostics)));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register contrastNamesNodeTokensThemeAndRatio{
    "A contrast diagnostic names the node, both tokens, the theme and the ratio, in every theme that fails",
    "evidence-unit",
    [] {
        return speclab::Test("medui-contrast-message")
            .Given("a label drawn in TopbarBackground on the clear ground", [] {})
            .When("it is compiled", [] {})
            .Then("the governed palette and each of the three themes are reported", [] {
                mdux::spec::Checks checks;
                const Compiled     result = compile(screenWith(label("TopbarBackground")), recipeWith(provisional));
                checks.expect(!result.outputs.has_value() && result.diagnostics.size() == 4,
                              std::format("four refusals, got {} ({})", result.diagnostics.size(), firstMessage(result.diagnostics)));
                for (const std::string_view where : {"the governed palette", "theme 'light'", "theme 'dark'", "theme 'high-contrast'"}) {
                    checks.expect(naming(result.diagnostics, "node 'title' draws Theme.Colors.TopbarBackground on Theme.Colors.Background at ", where) == 1,
                                  std::format("{} is named once", where));
                }
                checks.expect(naming(result.diagnostics, "below the declared minimum 4.50:1") == 4, "each states the minimum");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register contrastSafetyCriticalIsStricter{
    "The safety-critical minimum applies to annotated nodes only, and the report records which they are",
    "evidence-unit",
    [] {
        return speclab::Test("medui-contrast-safety-critical")
            .Given("two buttons on the same Fault face, one a @safety_critical CriticalButton, and a stricter minimum above 5.37:1", [] {})
            .When("the screen is compiled", [] {})
            .Then("only the annotated node is refused where the face reaches less", [] {
                mdux::spec::Checks checks;
                const std::string  source = screenWith(
                    "    Button { id: plain; width: 240px; height: 40px; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; source: \"X\"; }\n"
                     "    Label { id: between; width: 240px; height: 40px; text: t(\"STR-EM-TITLE\"); color: Theme.Colors.Title; }\n"
                     "    @safety_critical(cv_check: [Bounds])\n"
                     "    CriticalButton { id: halt; width: 240px; height: 40px; requirement: \"REQ-X\"; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; "
                     "on_press: TriggerHalt; }");
                const Compiled strict = compile(source, recipeWith("[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 2100\n"));
                checks.expect(!strict.outputs.has_value(), "the build fails");
                checks.expect(naming(strict.diagnostics, "node 'halt' draws white on Theme.Colors.Fault", "for @safety_critical nodes") > 0,
                              std::format("the annotated node is refused ({})", firstMessage(strict.diagnostics)));
                checks.expect(naming(strict.diagnostics, "node 'plain'") == 0, "the other is held to the general minimum");

                const Compiled passing = compile(source, recipeWith(provisional));
                checks.expect(passing.outputs.has_value(), std::format("both pass the provisional minima, got {}", firstMessage(passing.diagnostics)));
                if (passing.outputs.has_value()) {
                    const auto  report  = mdux::evidence::BakeReport::parse(passing.outputs->reportJson);
                    const auto* minima  = report.has_value() ? report->options.find("contrast") : nullptr;
                    const auto* nodes   = minima != nullptr ? minima->find("safetyCriticalNodes") : nullptr;
                    checks.expect(nodes != nullptr && nodes->elements().size() == 1 && nodes->elements().front().asString().value_or("") == "halt",
                                  "report.json records the annotated node");
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register contrastCoversReadingsStatusAndInputs{
    "Readings, status states and unknown grounds are checked",
    "evidence-unit",
    [] {
        return speclab::Test("medui-contrast-components")
            .Given("a reading in Nominal, a status state whose face no ink reads on, and a label over a video surface", [] {})
            .When("each is compiled", [] {})
            .Then("each is refused", [] {
                mdux::spec::Checks checks;
                const std::string  reading = recipeWith(std::format("[numericTemplates]\nnames = [\"TPL\"]\nrenderings = [\"##.#\"]\n\n{}", provisional));
                const Compiled number = compile(screenWith("    NumericDisplay { id: reading; width: 240px; height: 40px; requirement: \"REQ-X\"; template: \"TPL\"; source: \"P\"; "
                                                           "color: Theme.Colors.Nominal; }"),
                                                reading);
                checks.expect(naming(number.diagnostics, "on its own field over Theme.Colors.Background", "the governed palette") == 1,
                              std::format("the reading is measured on its own field ({})", firstMessage(number.diagnostics)));

                const Compiled status = compile(screenWith("    StatusIndicator { id: state; width: 240px; height: 40px; requirement: \"REQ-X\"; source: \"S\"; "
                                                           "states: [t(\"STR-EM-CLASS-0\"), t(\"STR-EM-CLASS-1\")]; "
                                                           "colors: [Theme.Colors.Neutral, Theme.Colors.Fault]; }"),
                                                recipeWith("[contrast]\ntextCentiRatio = 600\nsafetyCriticalCentiRatio = 600\n"));
                checks.expect(naming(status.diagnostics, "on Theme.Colors.Fault", "the governed palette") == 1
                                  && naming(status.diagnostics, "on Theme.Colors.Neutral", "the governed palette") == 0,
                              std::format("only the state below the minimum is named ({})", firstMessage(status.diagnostics)));

                const Compiled video = compile(screenWith("    Overlay { id: stack; width: 400px; height: 100px;\n"
                                                          "        VulkanViewport { id: view; width: 400px; height: 100px; stream_source: \"V\"; }\n"
                                                          "    " + label("Title") + "\n    }"),
                                               recipeWith(provisional));
                checks.expect(!video.outputs.has_value() && naming(video.diagnostics, "over node 'view'", "not known at build time") == 4,
                              std::format("a ground the compiler cannot see is refused in every appearance ({})", firstMessage(video.diagnostics)));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register contrastTableIsRequiredAndBounded{
    "A screen that draws text needs a contrast table of two ordered ratios, and nothing is defaulted",
    "evidence-unit",
    [] {
        return speclab::Test("medui-contrast-recipe")
            .Given("recipes with no table, half a table, and ratios out of order or range", [] {})
            .When("each compiles a screen with a label", [] {})
            .Then("each is refused as MEDUI-E002", [] {
                mdux::spec::Checks checks;
                for (const std::string_view table : {"",
                                                     "[contrast]\ntextCentiRatio = 450\n",
                                                     "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 449\n",
                                                     "[contrast]\ntextCentiRatio = 99\nsafetyCriticalCentiRatio = 455\n",
                                                     "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 2101\n"}) {
                    const Compiled result = compile(screenWith(label("Title")), recipeWith(table));
                    checks.expect(!result.outputs.has_value() && !result.diagnostics.empty() && result.diagnostics.front().code == "MEDUI-E002",
                                  std::format("'{}' is refused, got {}", table, firstMessage(result.diagnostics)));
                }
                checks.raise();
            })
            .Execute();
    }};
