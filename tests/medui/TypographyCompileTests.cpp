// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling typography roles (#452): the font sheet, the round trip and every refusal.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-040 Typography roles over several baked fonts, and multi-page atlases
// LLM: Compiles variants of the committed typography panel against the committed fonts and runs. The
//      run-baked-with-another-font case is the control against showing other characters; do not relax it.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;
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

constexpr std::string_view panelRecipe = "recipes/screen/typography-panel.toml";
constexpr std::string_view panelSource = "recipes/screen/typography-panel/TypographyPanel.medui";

[[nodiscard]] std::string committed(std::string_view relative) {
    const auto bytes = md::readFile(std::filesystem::path{MDUX_REPO_ROOT} / relative);
    Assertions::require(bytes.has_value(), "'{}' is readable", relative);
    return std::string{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
}

[[nodiscard]] std::string replaced(std::string text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    Assertions::require(at != std::string::npos, "the panel holds '{}'", from);
    return text.replace(at, from.size(), to);
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool refused(std::string_view code, std::string_view needle) const {
        return !outputs && std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == code && diagnostic.message.contains(needle);
        });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

/// `bodyFont`, when given, is served in place of the committed Body font package.
[[nodiscard]] Compiled compile(const std::string& source, const std::string& recipeText, const std::string& bodyFont = {}) {
    Compiled   result;
    const auto parsed = md::parseRecipe(recipeText, panelRecipe, result.diagnostics);
    if (!parsed.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(panelSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        const std::string_view served = path.generic_string().ends_with("font/dejavu-ui/package.json") ? std::string_view{bodyFont} : std::string_view{};
        if (!served.empty()) {
            const auto view = std::as_bytes(std::span{served.data(), served.size()});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*parsed, panelRecipe, std::as_bytes(std::span{recipeText}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("the committed typography panel", [] {})
        .When("a variant of it is compiled", [] {})
        .Then("the typography rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register sheet{"A screen with typography roles records its font sheet and round-trips", "evidence-unit", [] {
                                     return scenario("medui-typography-sheet", [](mdux::spec::Checks& checks) {
                                         const Compiled built = compile(committed(panelSource), committed(panelRecipe));
                                         Assertions::require(built.outputs.has_value(), "the committed panel compiles: {}", built.first());
                                         checks.expect(built.outputs->packageJson == committed("generated/screen/typography-panel/package.json"),
                                                       "the committed bytes");

                                         const md::PackageReadResult read = md::readPackage(built.outputs->packageJson, "typography-panel/package.json");
                                         Assertions::require(read.diagnostics.empty(), "the package reads back");
                                         const ms::ScreenPackage package = read.document.package();
                                         checks.expect(package.fontSheet.fonts.size() == 4, "Body and three roles");
                                         checks.expect(package.fontSheet.pages() == 4, "one page for each subset font");
                                         checks.expect(md::writePackage(package) == built.outputs->packageJson, "writing what was read gives the same bytes");
                                     });
                                 }};

const mdux::spec::Register order{"The sheet's order is the governed table's, whatever the recipe writes", "evidence-unit", [] {
                                     return scenario("medui-typography-order", [](mdux::spec::Checks& checks) {
                                         std::string text     = replaced(committed(panelRecipe),
                                                                     "[\"Caption\", \"Heading\", \"Value\"]",
                                                                     "[\"Heading\", \"Caption\", \"Value\"]");
                                         text                 = replaced(std::move(text), "dejavu-ui-12/package.json\",", "@@\",");
                                         text                 = replaced(std::move(text),
                                                         "dejavu-ui-bold-24/package.json\",\n    \"generated/font/dejavu-digits",
                                                         "dejavu-ui-12/package.json\",\n    \"generated/font/dejavu-digits");
                                         text                 = replaced(std::move(text), "@@\",", "dejavu-ui-bold-24/package.json\",");
                                         const Compiled built = compile(committed(panelSource), text);
                                         Assertions::require(built.outputs.has_value(), "it compiles: {}", built.first());
                                         checks.expect(built.outputs->packageJson == committed("generated/screen/typography-panel/package.json"),
                                                       "the same screen");
                                     });
                                 }};

const mdux::spec::Register refusals{
    "Each way a role can be wrong is refused",
    "evidence-unit",
    [] {
        return scenario("medui-typography-refusals", [](mdux::spec::Checks& checks) {
            const std::string source = committed(panelSource);
            const std::string recipe = committed(panelRecipe);

            const Compiled unknown = compile(replaced(source, "Theme.Typography.Heading", "Theme.Typography.Huge"), recipe);
            checks.expect(unknown.refused("MEDUI-E034", "Theme.Typography.Huge"), std::format("an unknown role: {}", unknown.first()));

            const Compiled unserved = compile(source,
                                              replaced(replaced(recipe, ", \"Value\"]", "]"), "\"generated/font/dejavu-digits-bold-40/package.json\",", ""));
            checks.expect(unserved.refused("MDUX-X008", "lists no font"), std::format("a role with no font: {}", unserved.first()));

            const Compiled unused = compile(replaced(source, "        typography: Theme.Typography.Heading;\n", ""), recipe);
            checks.expect(!unused.outputs
                              && std::ranges::any_of(unused.diagnostics,
                                                     [](const cli::Diagnostic& d) {
                                                         return d.message.contains("no component of this screen");
                                                     }),
                          std::format("a listed font nothing is drawn in: {}", unused.first()));

            // A key drawn in a role other than the one its run was positioned for.
            const Compiled swapped = compile(replaced(source, "typography: Theme.Typography.Heading;", "typography: Theme.Typography.Caption;"),
                                             replaced(replaced(recipe, "\"Heading\", ", ""), "\"generated/font/dejavu-ui-bold-24/package.json\",", ""));
            checks.expect(swapped.refused("MDUX-X008", "STR-TY-HEADING"), std::format("a key drawn in another role: {}", swapped.first()));

            const Compiled wrongFont = compile(
                source,
                replaced(recipe, "\"generated/font/dejavu-ui-12/package.json\"", "\"generated/font/dejavu-ui-bold-24/package.json\""));
            checks.expect(!wrongFont.outputs
                              && std::ranges::any_of(wrongFont.diagnostics,
                                                     [](const cli::Diagnostic& d) {
                                                         return d.message.contains("role 'Caption' is the font");
                                                     }),
                          std::format("a font that is not the role's: {}", wrongFont.first()));

            // The same font id at another size: what a product that swapped its Body baking would look like.
            std::string    resized   = replaced(committed("generated/font/dejavu-ui/package.json"), "\"pixelSize\": 16", "\"pixelSize\": 18");
            const Compiled wrongBody = compile(source, recipe, resized);
            checks.expect(wrongBody.refused("MDUX-X008", "role 'Body' is the font"), std::format("a Body font that is not the table's: {}", wrongBody.first()));

            const Compiled tooSmall = compile(replaced(source, "height: 32px;", "height: 16px;"), recipe);
            checks.expect(tooSmall.refused("MEDUI-E050", "STR-TY-HEADING"), std::format("a box that fits Body and not Heading: {}", tooSmall.first()));
        });
    }};

const mdux::spec::Register binding{
    "A text binding and the schema refuse a font sheet that is not the screen's",
    "evidence-unit",
    [] {
        return scenario("medui-typography-binding", [](mdux::spec::Checks& checks) {
            const md::PackageReadResult read = md::readPackage(committed("generated/screen/typography-panel/package.json"), "typography-panel");
            Assertions::require(read.diagnostics.empty(), "the committed screen reads");
            const ms::ScreenPackage screen = read.document.package();

            const auto font = [](std::string_view id) {
                auto parsed = mdux::font::FontPackage::parse(committed(std::format("generated/font/{}/package.json", id)));
                Assertions::require(parsed.has_value(), "the font '{}' parses", id);
                return std::move(*parsed);
            };
            const mdux::font::FontPackage body    = font("dejavu-ui");
            const mdux::font::FontPackage caption = font("dejavu-ui-12");
            const mdux::font::FontPackage heading = font("dejavu-ui-bold-24");
            const mdux::font::FontPackage value   = font("dejavu-digits-bold-40");
            checks.expect(heading.atlas.width == body.atlas.width && heading.atlas.height == body.atlas.height, "the fonts share one page extent");

            const std::string json = committed("generated/text/typography-panel-en-us/package.json");
            const auto        text = mdux::text::TextPackage::parse(json);
            Assertions::require(text.has_value(), "the text package parses");
            const std::string sidecar = committed("generated/text/typography-panel-en-us/runs.bin");
            const auto        create  = [&](std::span<const mdux::font::FontPackage* const> roles) {
                return ms::TextBinding::create(screen, body, *text, std::as_bytes(std::span{json}), std::as_bytes(std::span{sidecar}), roles);
            };

            const std::array<const mdux::font::FontPackage*, 3> roles{&caption, &heading, &value};
            const auto                                          bound = create(roles);
            Assertions::require(bound.has_value(), "the screen's own fonts bind");
            checks.expect(bound->windowAt(2).firstPage == 2 && bound->windowAt(2).sheetPages == 4, "the heading's page follows the caption's");

            const std::array<const mdux::font::FontPackage*, 3> swapped{&heading, &caption, &value};
            const auto                                          wrong = create(swapped);
            checks.expect(!wrong.has_value() && wrong.error() == ms::ScreenError::FontSheetMismatch, "fonts out of order are refused");
            const auto missing = create({});
            checks.expect(!missing.has_value() && missing.error() == ms::ScreenError::FontSheetMismatch, "missing role fonts are refused");

            // The same id, size and pages, and one glyph that moved: what a re-bake would look like.
            mdux::font::FontPackage rebaked = heading;
            rebaked.glyphs.back().x        += 1;
            const std::array<const mdux::font::FontPackage*, 3> stale{&caption, &rebaked, &value};
            const auto                                          changed = create(stale);
            checks.expect(!changed.has_value() && changed.error() == ms::ScreenError::FontSheetMismatch, "a changed glyph table is refused");

            // A run positioned against another baking of a sheet font is refused even when the fonts are the screen's.
            mdux::text::TextPackage staleText = *text;
            for (mdux::text::TextRun& run : staleText.runs) {
                if (!run.atlas.empty()) {
                    run.atlasLayoutSha256[0] ^= 1U;
                }
            }
            const auto staleJson = staleText.write();
            Assertions::require(staleJson.has_value(), "the altered package serializes");
            std::vector<ms::TextPackageApproval> approvals{screen.approvedTextPackages.begin(), screen.approvedTextPackages.end()};
            approvals.front().packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{*staleJson}));
            ms::ScreenPackage reapproved    = screen;
            reapproved.approvedTextPackages = approvals;
            const auto staleRuns =
                ms::TextBinding::create(reapproved, body, staleText, std::as_bytes(std::span{*staleJson}), std::as_bytes(std::span{sidecar}), roles);
            checks.expect(!staleRuns.has_value() && staleRuns.error() == ms::ScreenError::RunFontMismatch, "a stale run is refused");

            ms::ScreenPackage without = screen;
            without.fontSheet         = {};
            const auto unknown        = without.validate();
            checks.expect(!unknown.has_value() && unknown.error() == ms::SchemaError::UnknownFontIndex, "a font index with no sheet is refused");

            std::vector<ms::FontApproval> fonts{screen.fontSheet.fonts.begin(), screen.fontSheet.fonts.end()};
            fonts[2].firstPage     = 1;
            ms::ScreenPackage torn = screen;
            torn.fontSheet.fonts   = fonts;
            const auto overlapping = torn.validate();
            checks.expect(!overlapping.has_value() && overlapping.error() == ms::SchemaError::MalformedFontSheet, "overlapping pages are refused");
        });
    }};

}  // namespace
