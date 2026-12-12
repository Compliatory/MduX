// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling `QrCode` and `Barcode`: what a screen records, and what is refused (#493).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-048 Machine-readable marks from build-time encoding
// LLM: The screen and recipe are served from memory through run()'s InputReader; the theme packages are the
//      committed ones. A payload that cannot be carried or does not fit must stay MDUX-X014, never a smaller draw.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.emit;
import mdux.tools.medui.package;
import mdux.tools.medui.parser;
import mdux.tools.medui.serialize;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace ms  = mdux::medui;
namespace cli = mdux::tools::cli;

constexpr std::string_view probeSource = "tests/medui/virtual/MarkProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/mark-probe.toml";

[[nodiscard]] std::string screenWith(std::string_view component, std::string_view fields, int width = 200, int height = 200) {
    return std::format("Screen MarkProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 400px;\n"
                       "    {} {{ id: mark; width: {}px; height: {}px; {} }}\n}}\n",
                       component,
                       width,
                       height,
                       fields);
}

[[nodiscard]] std::string recipeWith(int vertices = 8192) {
    return std::format("[package]\nid = \"mark-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 400\n\n"
                       "[budget]\nmaxVertices = {}\nmaxIndices = 12288\nmaxCommands = 2048\n\n"
                       "[themes]\npackages = [\"generated/theme/light/package.json\"]\n",
                       probeSource,
                       vertices);
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool reports(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [code](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == code;
        });
    }
};

[[nodiscard]] Compiled compile(const std::string& source, const std::string& recipeText = recipeWith()) {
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
    result.outputs = md::run(*recipe,
                             probeRecipe,
                             std::as_bytes(std::span{recipeText}),
                             std::filesystem::path{MDUX_REPO_ROOT},
                             result.diagnostics,
                             nullptr,
                             reader);
    return result;
}

constexpr std::string_view qr      = "payload: \"MDUX-0001\"; error_correction: Q;";
constexpr std::string_view barcode = "payload: \"MDUX-0001\"; symbology: Code128;";

}  // namespace

const mdux::spec::Register markCompiles{
    "A QrCode and a Barcode compile to their module grids and survive a round trip (#493)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-mark-compiles")
            .Given("a screen with each mark", [] {})
            .When("it is compiled and its package read back", [] {})
            .Then("the node carries the grid at whole pixels per module, and the bytes reproduce", [] {
                mdux::spec::Checks checks;
                for (const auto& [component, fields] : {std::pair{"QrCode", qr}, std::pair{"Barcode", barcode}}) {
                    const Compiled compiled = compile(screenWith(component, fields));
                    speclab::core::Assertions::require(compiled.outputs.has_value(), "the screen compiles");
                    const auto read = md::readPackage(compiled.outputs->packageJson, "package.json");
                    speclab::core::Assertions::require(read.ok(), "the package reads back");
                    const ms::ScreenPackage package = read.document.package();
                    const ms::CompiledNode* node    = package.find("mark");
                    speclab::core::Assertions::require(node != nullptr, "the node is there");
                    const auto* mark = std::get_if<ms::MarkSpec>(&node->payload);
                    speclab::core::Assertions::require(mark != nullptr, "and is a mark");
                    const bool square = mark->kind == ms::MarkKind::QrCode;
                    // Version 1 is 21 modules, 29 with the quiet zone: six pixels each in 200.
                    checks.expect(square ? mark->columns == 21 && mark->rows == 21 && mark->modulePixels == 6 && mark->correction == ms::QrCorrection::Q
                                         : mark->rows == 1 && mark->modulePixels == 200 / (mark->columns + 20) && mark->symbology == ms::Symbology::Code128,
                                  std::format("{} records its grid at the largest whole module size", component));
                    checks.expect(mark->payload == "MDUX-0001" && !mark->modules.empty(), "with its payload and dark runs");
                    checks.expect(package.approvedTextPackages.empty(), "and needs no text package");
                    checks.expect(md::writePackage(package) == compiled.outputs->packageJson, "writing what was read reproduces the bytes");

                    const auto parsed = md::parse(screenWith(component, fields), std::string{probeSource});
                    speclab::core::Assertions::require(parsed.ok(), "the source parses");
                    checks.expect(md::serializeScreen(*parsed.screen).contains("payload: \"MDUX-0001\";"), "the canonical serializer keeps the payload");
                }
                std::vector<cli::Diagnostic> emitted;
                const auto sources = md::renderScreen(std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/mark-panel/package.json", emitted);
                speclab::core::Assertions::require(sources.has_value(), "the committed mark screen emits");
                checks.expect(sources->headerSource.contains("mdux::medui::IconRect markModulesOfNode") && sources->headerSource.contains("mdux::medui::MarkSpec{")
                                  && sources->headerSource.contains("mdux::medui::Symbology::GS1_128"),
                              "and the emitted C++ carries the modules");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register markCompileRefusals{
    "A payload that cannot be carried or does not fit, an unknown member and an overrun budget are refused (#493)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-mark-compile-refusals")
            .Given("screens and recipes each wrong in one way", [] {})
            .When("each is compiled", [] {})
            .Then("none produces an artifact, and the diagnostic names the reason", [] {
                mdux::spec::Checks checks;
                const auto         refused = [&](const std::string& source, std::string_view code, std::string_view why, const std::string& recipe = recipeWith()) {
                    const Compiled compiled = compile(source, recipe);
                    checks.expect(!compiled.outputs.has_value() && compiled.reports(code), std::format("{} is {}", why, code));
                };
                refused(screenWith("QrCode", "payload: \"A\"; error_correction: X;"), "MEDUI-E034", "an unknown correction level");
                refused(screenWith("Barcode", "payload: \"A\"; symbology: EAN13;"), "MEDUI-E034", "an unknown symbology");
                refused(screenWith("QrCode", "payload: \"A\";"), "MEDUI-E012", "a QrCode with no correction level");
                refused(screenWith("Barcode", "payload: 12; symbology: Code128;"), "MEDUI-E033", "a payload that is not a string");
                refused(screenWith("Barcode", "payload: \"(01)09506000134353\"; symbology: GS1_128;", 400, 40), "MDUX-X014", "a wrong GTIN check digit");
                refused(screenWith("QrCode", std::format("payload: \"{}\"; error_correction: H;", std::string(120, 'x'))), "MDUX-X014", "a payload past version 10");
                refused(screenWith("QrCode", qr, 28, 28), "MDUX-X014", "a node one pixel short of the grid and quiet zone");
                refused(screenWith("Barcode", barcode, 60, 40), "MDUX-X014", "a barcode wider than its node");
                refused(screenWith("QrCode", qr), "MDUX-X038", "a budget too small for the dark runs", recipeWith(16));
                // The mark alone fits this budget exactly; one divider beside it does not.
                const Compiled alone = compile(screenWith("QrCode", qr));
                speclab::core::Assertions::require(alone.outputs.has_value(), "the screen compiles");
                const auto read = md::readPackage(alone.outputs->packageJson, "package.json");
                speclab::core::Assertions::require(read.ok(), "the package reads back");
                const ms::ScreenPackage package = read.document.package();
                const ms::CompiledNode* node    = package.find("mark");
                speclab::core::Assertions::require(node != nullptr, "the node is there");
                const int exact = static_cast<int>(ms::markCost(std::get<ms::MarkSpec>(node->payload)).vertices);
                checks.expect(compile(screenWith("QrCode", qr), recipeWith(exact)).outputs.has_value(), "the mark alone fits its own cost");
                std::string beside = screenWith("QrCode", qr);
                beside.insert(beside.rfind('}'), "    Divider { id: rule; width: 20px; height: 2px; color: Theme.Colors.Title; }\n");
                refused(beside, "MDUX-X038", "a divider beside a mark that fills the budget", recipeWith(exact));
                checks.expect(compile(screenWith("QrCode", qr, 29, 29)).outputs.has_value(), "one pixel a module is enough");
                checks.raise();
            })
            .Execute();
    }};
