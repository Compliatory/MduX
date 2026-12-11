// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the compile-time touch target check (issue #494).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-049 Touch target minima in physical units
// LLM: Probe screens are served from memory through run()'s InputReader. The sweep scenario is the one that keeps
//      `touchTargets()` complete: it presses every pixel of every committed screen through `resolvePress()`.

import std;
import speclab;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;
import mdux.tools.medui.touch;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace ms  = mdux::medui;
namespace cli = mdux::tools::cli;

[[nodiscard]] std::filesystem::path repoRoot() {
    return std::filesystem::path{MDUX_REPO_ROOT};
}

constexpr std::string_view probeSource = "tests/medui/virtual/TouchProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/touch-probe.toml";

/// 250 um a pixel, so that the standard 9 mm is 36 px and 1 mm 4 px, and the words still fit.
constexpr std::string_view standardPanel = "[panel]\npixelPitchMicrometres = 250\n\n[touch]\nprofile = \"standard\"\n";
constexpr std::string_view glovedPanel   = "[panel]\npixelPitchMicrometres = 250\n\n[touch]\nprofile = \"gloved\"\n";

[[nodiscard]] std::string screenWith(std::string_view body) {
    return std::format("Screen TouchProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 200px;\n{}\n}}\n", body);
}

[[nodiscard]] std::string button(std::string_view id, int x, int y, int width, int height) {
    return std::format(
        "    Button {{ id: {}; width: {}px; height: {}px; position: {}px, {}px; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; source: \"X\"; }}\n",
        id,
        width,
        height,
        x,
        y);
}

[[nodiscard]] std::string criticalButton(std::string_view id, int x, int y, int width, int height) {
    return std::format("    @safety_critical(cv_check: [Bounds])\n    CriticalButton {{ id: {}; width: {}px; height: {}px; position: {}px, {}px; "
                       "requirement: \"REQ-X\"; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; on_press: TriggerHalt; }}\n",
                       id,
                       width,
                       height,
                       x,
                       y);
}

[[nodiscard]] std::string recipeWith(std::string_view panel) {
    std::string recipe = std::format("[package]\nid = \"touch-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 200\n\n", probeSource);
    recipe += "[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 16\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/endoscope-monitor-en-us/package.json\", "
              "\"generated/text/endoscope-monitor-fr-fr/package.json\", \"generated/text/endoscope-monitor-ru-ru/package.json\", "
              "\"generated/text/endoscope-monitor-vi-vn/package.json\"]\n\n";
    recipe += "[themes]\npackages = [\"generated/theme/light/package.json\", \"generated/theme/dark/package.json\", "
              "\"generated/theme/high-contrast/package.json\"]\n\n";
    recipe += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n[viewing]\ndistanceMillimetres = 100\n\n";
    recipe += panel;
    return recipe;
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
    [[nodiscard]] std::size_t refusals(std::string_view naming) const {
        return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == "MDUX-X015" && diagnostic.message.contains(naming);
        }));
    }
};

[[nodiscard]] Compiled compile(const std::string& source, const std::string& recipeText) {
    Compiled   result;
    const auto recipe = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    if (!recipe.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs = md::run(*recipe, probeRecipe, std::as_bytes(std::span{recipeText}), repoRoot(), result.diagnostics, nullptr, reader);
    return result;
}

[[nodiscard]] Compiled compileOn(std::string_view body, std::string_view panel = standardPanel) {
    return compile(screenWith(body), recipeWith(panel));
}

}  // namespace

const mdux::spec::Register touchSizeInBothProfiles{
    "A target below the selected profile's size fails the build and states its millimetres",
    "evidence-unit",
    [] {
        return speclab::Test("medui-touch-size")
            .Given("buttons either side of 9 mm and of 15 mm on a 250 um panel", [] {})
            .When("the screen is compiled under each profile", [] {})
            .Then("each profile refuses exactly what is below its own minimum", [] {
                mdux::spec::Checks checks;
                const Compiled     exact = compileOn(button("press", 0, 0, 100, 36));
                checks.expect(exact.outputs.has_value(), std::format("36 px is 9 mm and passes, got {}", exact.first()));
                const Compiled low = compileOn(button("press", 0, 0, 100, 35));
                checks.expect(!low.outputs.has_value() && low.refusals("'press' is 25.00 mm by 8.75 mm") == 1 && low.refusals("minimum of 9.00 mm") == 1,
                              std::format("35 px is refused with its size and the minimum, got {}", low.first()));
                const Compiled gloved = compileOn(button("press", 0, 0, 100, 59), glovedPanel);
                checks.expect(!gloved.outputs.has_value() && gloved.refusals("gloved size minimum of 15.00 mm") == 1,
                              std::format("59 px passes standard and fails gloved, got {}", gloved.first()));
                checks.expect(compileOn(button("press", 0, 0, 100, 60), glovedPanel).outputs.has_value(), "60 px is 15 mm");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register touchCriticalIsStricter{
    "A safety-critical control is held to the stricter size and spacing",
    "evidence-unit",
    [] {
        return speclab::Test("medui-touch-critical")
            .Given("a CriticalButton that would pass as an ordinary Button", [] {})
            .When("the screen is compiled", [] {})
            .Then("it is refused, and so is a neighbour closer than the critical spacing", [] {
                mdux::spec::Checks checks;
                const Compiled     small = compileOn(criticalButton("halt", 0, 0, 100, 39));
                checks.expect(!small.outputs.has_value() && small.refusals("safety-critical size minimum of 10.00 mm") == 1,
                              std::format("9.75 mm is below 10 mm, got {}", small.first()));
                const Compiled near = compileOn(criticalButton("halt", 0, 0, 100, 40) + button("press", 107, 0, 100, 40));
                checks.expect(!near.outputs.has_value() && near.refusals("safety-critical spacing minimum of 2.00 mm") == 1,
                              std::format("1.75 mm from a critical control is refused, got {}", near.first()));
                const Compiled apart = compileOn(criticalButton("halt", 0, 0, 100, 40) + button("press", 108, 0, 100, 40));
                checks.expect(apart.outputs.has_value(), std::format("2 mm passes, got {}", apart.first()));
                checks.expect(!compileOn(criticalButton("halt", 0, 0, 100, 71), glovedPanel).outputs.has_value(), "17.75 mm is below the gloved 18 mm");
                checks.expect(compileOn(criticalButton("halt", 0, 0, 100, 72), glovedPanel).outputs.has_value(), "18 mm passes gloved");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register touchSpacing{
    "Two controls closer than the spacing fail the build, and the parts of one control need the key pitch",
    "evidence-unit",
    [] {
        return speclab::Test("medui-touch-spacing")
            .Given("two buttons, and a key matrix whose cells abut", [] {})
            .When("the screen is compiled", [] {})
            .Then("distance between controls and pitch within one are each enforced", [] {
                mdux::spec::Checks checks;
                const Compiled     near = compileOn(button("one", 0, 0, 100, 40) + button("two", 103, 0, 100, 40));
                checks.expect(!near.outputs.has_value() && near.refusals("'one' and 'two' are 0.75 mm apart") == 1,
                              std::format("three quarters of a millimetre is refused, got {}", near.first()));
                checks.expect(compileOn(button("one", 0, 0, 100, 40) + button("two", 104, 0, 100, 40)).outputs.has_value(), "1 mm passes");
                // 9 mm plus 1 mm is a 40 px pitch: two keys of 38 px pass the size and fail the pitch.
                const Compiled tight = compileOn(
                    "    ButtonGroup { id: keys; width: 200px; height: 76px; labels: [t(\"STR-EM-HALT\"), t(\"STR-EM-FREEZE\")]; "
                    "columns: 1; source: \"K\"; color: Theme.Colors.Fault; }\n");
                checks.expect(!tight.outputs.has_value() && tight.refusals("'keys' part 0 and part 1 have centres 9.50 mm apart") == 1
                                  && tight.refusals("minimum pitch of 10.00 mm") == 1 && tight.diagnostics.size() == 1,
                              std::format("only the pitch is refused, got {}", tight.first()));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register touchOpenLists{
    "Two open lists are not measured against each other, and a list over a safety-critical control stays refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-touch-popups")
            .Given("a Dropdown whose list opens over an annotated Button, and two Dropdowns side by side", [] {})
            .When("each screen is compiled", [] {})
            .Then("the covering is refused by MDUX-X010 and the neighbouring lists pass", [] {
                const auto dropdown = [](std::string_view id, int x, bool critical) {
                    return std::format("{}    Dropdown {{ id: {}; width: 150px; height: 48px; position: {}px, 0px; options: [t(\"STR-EM-HALT\"), "
                                       "t(\"STR-EM-FREEZE\")]; source: \"{}\"; requirement: \"REQ-D\"; visible_rows: 2; color: Theme.Colors.Fault; }}\n",
                                       critical ? "    @safety_critical(cv_check: [Bounds])\n" : "",
                                       id,
                                       x,
                                       id);
                };
                mdux::spec::Checks checks;
                const Compiled     covering = compileOn(dropdown("pick", 0, false)
                                                        + "    @safety_critical(cv_check: [Bounds])\n    Button { id: press; width: 150px; height: 48px; "
                                                          "position: 0px, 72px; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; source: \"X\"; "
                                                          "requirement: \"REQ-B\"; }\n");
                checks.expect(!covering.outputs.has_value() && covering.first().starts_with("MDUX-X010"),
                              std::format("refused by the covering rule, got {}", covering.first()));
                // The faces are the critical 2 mm apart. The lists would be too, but only one is ever open.
                const Compiled beside = compileOn(dropdown("left", 0, true) + dropdown("right", 158, false));
                checks.expect(beside.outputs.has_value(), std::format("2 mm apart passes, got {}", beside.first()));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register touchDeclarationRequired{
    "A product that declares no panel density or profile is refused, not passed",
    "evidence-unit",
    [] {
        return speclab::Test("medui-touch-declaration")
            .Given("a screen with a button and recipes missing [panel], [touch], or giving values out of range", [] {})
            .When("the screen is compiled", [] {})
            .Then("each is refused, and a screen with nothing to press needs neither", [] {
                mdux::spec::Checks checks;
                const std::string  press = button("press", 0, 0, 100, 80);
                for (const std::string_view panel : {"", "[panel]\npixelPitchMicrometres = 250\n", "[touch]\nprofile = \"standard\"\n"}) {
                    const Compiled result = compileOn(press, panel);
                    checks.expect(!result.outputs.has_value() && result.first().contains("does not declare both [panel] and [touch]"),
                                  std::format("refused, got {}", result.first()));
                }
                for (const std::string_view panel : {"[panel]\npixelPitchMicrometres = 49\n\n[touch]\nprofile = \"standard\"\n",
                                                     "[panel]\npixelPitchMicrometres = 2001\n\n[touch]\nprofile = \"standard\"\n",
                                                     "[panel]\npixelPitchMicrometres = 250\n\n[touch]\nprofile = \"bare\"\n"}) {
                    checks.expect(!compileOn(press, panel).outputs.has_value(), std::format("refused: {}", panel));
                }
                const Compiled words =
                    compileOn("    Label { id: title; width: 240px; height: 40px; text: t(\"STR-EM-TITLE\"); color: Theme.Colors.Title; }\n",
                              "[panel]\npixelPitchMicrometres = 250\n");
                checks.expect(words.outputs.has_value(), std::format("no target, nothing to declare, got {}", words.first()));
                const Compiled held = compileOn(press, glovedPanel);
                if (held.outputs.has_value()) {
                    const auto  report = mdux::evidence::BakeReport::parse(held.outputs->reportJson);
                    const auto* touch  = report.has_value() ? report->options.find("touch") : nullptr;
                    const auto* size   = touch != nullptr ? touch->find("minSizeMicrometres") : nullptr;
                    checks.expect(size != nullptr && size->asUInt().value_or(0) == 15000, "report.json records the figures applied");
                } else {
                    checks.expect(false, std::format("an 80 px button passes gloved, got {}", held.first()));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register touchTargetsCoverEveryPress{
    "Every pixel of every committed screen that resolves to a press lies in a checked target",
    "evidence-unit",
    [] {
        return speclab::Test("medui-touch-complete")
            .Given("every committed screen recipe, with each Dropdown closed and open", [] {})
            .When("every pixel is pressed through resolvePress()", [] {})
            .Then("the node that answers has a target holding that pixel", [] {
                mdux::spec::Checks checks;
                std::size_t        answered = 0;
                for (const auto& entry : std::filesystem::directory_iterator{repoRoot() / "recipes" / "screen"}) {
                    if (entry.path().extension() != ".toml") {
                        continue;
                    }
                    const std::string name  = std::format("recipes/screen/{}", entry.path().filename().string());
                    const auto        bytes = md::readFile(entry.path());
                    const std::string text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
                    std::vector<cli::Diagnostic> diagnostics;
                    const auto                   recipe  = md::parseRecipe(text, name, diagnostics);
                    const auto                   outputs = recipe.has_value()
                                                               ? md::run(*recipe, name, std::as_bytes(std::span{text}), repoRoot(), diagnostics)
                                                               : std::nullopt;
                    if (!outputs.has_value()) {
                        checks.expect(false, std::format("{} compiles", name));
                        continue;
                    }
                    const md::PackageReadResult read = md::readPackage(outputs->packageJson, name);
                    if (!read.ok()) {
                        checks.expect(false, std::format("{} reads back", name));
                        continue;
                    }
                    const ms::ScreenPackage            screen  = read.document.package();
                    const std::vector<md::TouchTarget> targets = md::touchTargets(screen);

                    std::vector<std::vector<ms::SelectionSlot>> views{{}};
                    for (const ms::CompiledNode& node : screen.nodes) {
                        if (const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload);
                            selection != nullptr && selection->kind == ms::SelectionKind::Dropdown) {
                            views.push_back({ms::SelectionSlot{.nodeId = node.id, .open = true}});
                        }
                    }
                    for (const auto& slots : views) {
                        const auto selections = ms::SelectionBinding::create(screen, slots);
                        speclab::core::Assertions::require(selections.has_value(), "the view binds");
                        std::size_t outside = 0;
                        for (std::int32_t y = 0; y < screen.surfaceHeight; ++y) {
                            for (std::int32_t x = 0; x < screen.surfaceWidth; ++x) {
                                const auto press = ms::resolvePress(screen, x, y, ms::LockBinding::unbound(screen), *selections);
                                if (!press.has_value() || !press->has_value()) {
                                    continue;
                                }
                                // With a list open, a press anywhere else asks the Dropdown to cancel.
                                if ((*press)->command == ms::SelectionCommand::Cancel) {
                                    continue;
                                }
                                ++answered;
                                const bool held = std::ranges::any_of(targets, [&](const md::TouchTarget& target) {
                                    return screen.nodes[target.node].id == (*press)->nodeId && x >= target.area.x && y >= target.area.y
                                           && x < target.area.x + target.area.width && y < target.area.y + target.area.height;
                                });
                                outside += held ? 0 : 1;
                            }
                        }
                        checks.expect(outside == 0, std::format("{}: {} pixels answer outside every target", name, outside));
                    }
                }
                checks.expect(answered > 0, "the committed screens have something to press");
                checks.raise();
            })
            .Execute();
    }};
