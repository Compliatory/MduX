// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the compile-time minimum text size check (issue #495).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-050 Minimum text size at a declared viewing distance
// LLM: The probe draws 12 rows of Body cap height on a 250 um panel, 3.00 mm: 16 arc minutes up to 644 mm and 20
//      up to 515 mm. The distances below sit on either side of those two figures.

import std;
import speclab;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.legibility;
import mdux.tools.medui.package;
import mdux.tools.medui.textbudget;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;

[[nodiscard]] std::filesystem::path repoRoot() {
    return std::filesystem::path{MDUX_REPO_ROOT};
}

constexpr std::string_view probeSource = "tests/medui/virtual/LegibilityProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/legibility-probe.toml";

constexpr std::string_view title = "    Label { id: title; width: 240px; height: 40px; text: t(\"STR-EM-TITLE\"); color: Theme.Colors.Title; }\n";
constexpr std::string_view halt = "    Button { id: halt; width: 120px; height: 48px; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; source: \"X\"; }\n";
constexpr std::string_view criticalHalt = "    @safety_critical(cv_check: [Bounds])\n    CriticalButton { id: halt; width: 120px; height: 48px; "
                                          "requirement: \"REQ-X\"; label: t(\"STR-EM-HALT\"); color: Theme.Colors.Fault; on_press: TriggerHalt; }\n";
constexpr std::string_view touch = "\n[touch]\nprofile = \"standard\"\n";

[[nodiscard]] std::string declared(int distance, int pitch = 250) {
    return std::format("[panel]\npixelPitchMicrometres = {}\n\n[viewing]\ndistanceMillimetres = {}\n", pitch, distance);
}

[[nodiscard]] std::string recipeWith(std::string_view tables) {
    std::string recipe = std::format("[package]\nid = \"legibility-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 200\n\n", probeSource);
    recipe += "[budget]\nmaxVertices = 1024\nmaxIndices = 1536\nmaxCommands = 16\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/endoscope-monitor-en-us/package.json\", "
              "\"generated/text/endoscope-monitor-fr-fr/package.json\", \"generated/text/endoscope-monitor-ru-ru/package.json\", "
              "\"generated/text/endoscope-monitor-vi-vn/package.json\"]\n\n";
    recipe += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += tables;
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
            return diagnostic.code == "MDUX-X016" && diagnostic.message.contains(naming);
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

[[nodiscard]] Compiled compileAt(std::string_view body, std::string_view tables) {
    const std::string source =
        std::format("Screen LegibilityProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 200px;\n{}\n}}\n", body);
    return compile(source, recipeWith(tables));
}

}  // namespace

const mdux::spec::Register legibilityPerLocaleScript{
    "Text below its script's minimum at the declared distance fails the build, per locale",
    "evidence-unit",
    [] {
        return speclab::Test("medui-legibility-locales")
            .Given("a Body label, 3.00 mm of cap height on a 250 um panel", [] {})
            .When("it is compiled for 644 mm and for 645 mm", [] {})
            .Then("the first passes and the second names the node, role, script, locale, size and minimum", [] {
                mdux::spec::Checks checks;
                const Compiled     near = compileAt(title, declared(644));
                checks.expect(near.outputs.has_value(), std::format("16 arc minutes at 644 mm is 3.00 mm, got {}", near.first()));
                const Compiled far = compileAt(title, declared(645));
                checks.expect(!far.outputs.has_value(), "645 mm is refused");
                checks.expect(far.refusals("'title' (text key 'STR-EM-TITLE' in Theme.Typography.Body, locale en-US) has a Latin cap height of 3.000 mm") == 1,
                              std::format("the Latin locale is named, got {}", far.first()));
                checks.expect(far.refusals("locale ru-RU) has a Cyrillic cap height of 3.000 mm") == 1, "the Cyrillic locale is named");
                checks.expect(far.refusals("below the text minimum of 3.002 mm (16 arc minutes at 645 mm)") > 0, "the minimum is stated");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register legibilitySafetyCritical{
    "Safety-critical text is held to the stricter minimum",
    "evidence-unit",
    [] {
        return speclab::Test("medui-legibility-critical")
            .Given("the same words on a Button and on a @safety_critical CriticalButton", [] {})
            .When("both are compiled for 600 mm", [] {})
            .Then("only the safety-critical one is refused", [] {
                mdux::spec::Checks checks;
                const Compiled ordinary = compileAt(halt, declared(600) + std::string{touch});
                checks.expect(ordinary.outputs.has_value(), std::format("ordinary text passes at 600 mm, got {}", ordinary.first()));
                const Compiled strict = compileAt(criticalHalt, declared(600) + std::string{touch});
                checks.expect(!strict.outputs.has_value() && strict.refusals("below the safety-critical minimum of 3.491 mm (20 arc minutes") > 0,
                              std::format("refused, got {}", strict.first()));
                const Compiled near = compileAt(criticalHalt, declared(515) + std::string{touch});
                checks.expect(near.outputs.has_value(), std::format("and passes at 515 mm, got {}", near.first()));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register legibilityComposedValues{
    "A value composed on the device is measured like keyed text",
    "evidence-unit",
    [] {
        return speclab::Test("medui-legibility-composed")
            .Given("a screen whose only text is a clock", [] {})
            .When("it is compiled for a distance too large for its digits", [] {})
            .Then("it is refused, naming the digits", [] {
                mdux::spec::Checks     checks;
                constexpr std::string_view clock = "    Clock { id: now; width: 200px; height: 40px; format: TimeSeconds; }\n";
                checks.expect(compileAt(clock, declared(600)).outputs.has_value(), "a clock passes at 600 mm");
                const Compiled far = compileAt(clock, declared(700));
                checks.expect(!far.outputs.has_value() && far.refusals("digits and punctuation cap height") == 1,
                              std::format("refused, got {}", far.first()));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register legibilityDeclarationRequired{
    "A product that declares no viewing distance or panel density is refused, not passed",
    "evidence-unit",
    [] {
        return speclab::Test("medui-legibility-declaration")
            .Given("a screen with a label and recipes missing [viewing], [panel], or giving a distance out of range", [] {})
            .When("the screen is compiled", [] {})
            .Then("each is refused, and the report records the distance and figures applied", [] {
                mdux::spec::Checks checks;
                for (const std::string_view tables : {"", "[panel]\npixelPitchMicrometres = 250\n", "[viewing]\ndistanceMillimetres = 500\n"}) {
                    const Compiled result = compileAt(title, tables);
                    checks.expect(!result.outputs.has_value() && result.first().contains("does not declare both [panel] and [viewing]"),
                                  std::format("refused, got {}", result.first()));
                }
                for (const int distance : {99, 10001}) {
                    checks.expect(!compileAt(title, declared(distance)).outputs.has_value(), std::format("{} mm is refused", distance));
                }
                const Compiled held = compileAt(title, declared(500));
                if (held.outputs.has_value()) {
                    const auto  report  = mdux::evidence::BakeReport::parse(held.outputs->reportJson);
                    const auto* viewing = report.has_value() ? report->options.find("viewing") : nullptr;
                    const auto* angle   = viewing != nullptr ? viewing->find("minCapHeightArcMinutes") : nullptr;
                    checks.expect(angle != nullptr && angle->asUInt().value_or(0) == 16, "report.json records the figures applied");
                } else {
                    checks.expect(false, std::format("500 mm passes, got {}", held.first()));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register legibilityPlaceholderRefuses{
    "A script with no recorded figure, or a font with no reference glyph, is refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-legibility-placeholder")
            .Given("a Han character, a Hebrew one, and a font holding only a full stop", [] {})
            .When("they are checked at a distance nothing else would fail at", [] {})
            .Then("each is refused", [] {
                mdux::spec::Checks      checks;
                mdux::font::FontPackage font;
                font.id     = "probe";
                font.glyphs = {mdux::font::GlyphRecord{.codePoint = U'H', .width = 40, .height = 48, .bitmapOriginY = 48}};
                mdux::font::FontPackage dots = font;
                dots.glyphs                  = {mdux::font::GlyphRecord{.codePoint = U'.', .width = 4, .height = 4, .bitmapOriginY = 4}};
                const auto refused           = [](const mdux::font::FontPackage& with, char32_t point) {
                    const md::DrawnText text{.nodeId = "n", .what = "probe", .role = "Body", .font = &with, .codePoints = {point}};
                    const auto          found = md::checkLegibility(std::span{&text, 1}, {}, 2000, 100, "probe.medui");
                    return found.empty() ? std::string{} : found.front().message;
                };
                checks.expect(refused(font, U'A').empty(), "Latin passes");
                checks.expect(refused(font, U'\u4E2D').contains("of Han, for which no minimum size is recorded"), "Han is refused");
                checks.expect(refused(font, U'\u05D0').contains("no minimum size is recorded"), "Hebrew is refused");
                checks.expect(refused(dots, U'A').contains("bakes no reference capital or digit"), "an unmeasurable font is refused");
                checks.expect(md::heightForAngle(700, 16) == 3258, "16 arc minutes at 700 mm is 3258 um, rounded up");
                checks.raise();
            })
            .Execute();
    }};
