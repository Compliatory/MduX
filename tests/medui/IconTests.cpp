// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tests/medui
// Role: BDD scenarios for compiling `Icon` against a baked symbol package (issue #448).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-036 Icons over a baked symbol package
// LLM: The screen and recipe are served from memory through run()'s InputReader; the symbol and theme packages are
//      the committed ones. An unknown symbol must stay MEDUI-E035 and an unbaked size MDUX-X004, never a scaled draw.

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

constexpr std::string_view probeSource = "tests/medui/virtual/IconProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/icon-probe.toml";

[[nodiscard]] std::string screenWith(std::string_view symbol, int size, std::string_view color = "Title") {
    return std::format("Screen IconProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 100px, 100px;\n"
                       "    Icon {{ id: mark; width: {}px; height: {}px; icon: icon(\"{}\"); color: Theme.Colors.{}; }}\n}}\n",
                       size,
                       size,
                       symbol,
                       color);
}

constexpr std::string_view icons    = "[icons]\npackages = [\"generated/icon/ui-symbols/package.json\"]\n\n";
constexpr std::string_view contrast = "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n";

[[nodiscard]] std::string recipeWith(std::string_view tables) {
    return std::format("[package]\nid = \"icon-probe\"\nsource = \"{}\"\nsurfaceWidth = 100\nsurfaceHeight = 100\n\n"
                       "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 1024\nmaxIndices = 1536\nmaxCommands = 8\n\n{}",
                       probeSource,
                       tables);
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
    result.outputs = md::run(*recipe,
                             probeRecipe,
                             std::as_bytes(std::span{recipeText}),
                             std::filesystem::path{MDUX_REPO_ROOT},
                             result.diagnostics,
                             nullptr,
                             reader);
    return result;
}

}  // namespace

const mdux::spec::Register iconResolvesAgainstTheApprovedPackage{
    "An Icon compiles to its symbol's geometry and the package's digest, and survives a round trip (#448)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-icon-compiles")
            .Given("an Icon of the committed warning symbol at 24 pixels", [] {})
            .When("the screen is compiled and its package read back", [] {})
            .Then("the node carries the rectangles, the screen names the package, and the bytes reproduce", [] {
                mdux::spec::Checks checks;
                const Compiled     compiled = compile(screenWith("warning", 24), recipeWith(std::format("{}{}", icons, contrast)));
                speclab::core::Assertions::require(compiled.outputs.has_value(), "the screen compiles");
                const auto read = md::readPackage(compiled.outputs->packageJson, "package.json");
                speclab::core::Assertions::require(read.ok(), "the package reads back");
                const ms::ScreenPackage package = read.document.package();
                const ms::CompiledNode* mark    = package.find("mark");
                speclab::core::Assertions::require(mark != nullptr, "the node is there");
                const auto* icon = std::get_if<ms::IconSpec>(&mark->payload);
                speclab::core::Assertions::require(icon != nullptr, "and is an Icon");
                checks.expect(icon->iconId == "warning" && !icon->directional && !icon->rects.empty(), "with the symbol's id, flag and geometry");
                checks.expect(package.approvedIconPackages.size() == 1 && package.approvedIconPackages[0].packageId == "ui-symbols",
                              "the screen records the package it was compiled from");
                checks.expect(md::writePackage(package) == compiled.outputs->packageJson, "writing what was read reproduces the bytes");
                std::vector<cli::Diagnostic> emitted;
                const auto sources = md::renderScreen(std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/icon-panel/package.json", emitted);
                speclab::core::Assertions::require(sources.has_value(), "the committed icon screen emits");
                checks.expect(sources->headerSource.contains("mdux::medui::IconRect iconRectsOfNode")
                                  && sources->headerSource.contains("mdux::medui::IconSpec{")
                                  && sources->headerSource.contains(".approvedIconPackages = approvedIconPackages"),
                              "and the emitted C++ carries the geometry and the approval");

                const auto parsed = md::parse(screenWith("warning", 24), std::string{probeSource});
                speclab::core::Assertions::require(parsed.ok(), "the source parses");
                checks.expect(md::serializeScreen(*parsed.screen).contains("icon: icon(\"warning\");"), "the canonical serializer writes icon()");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register iconRefusals{
    "An unknown symbol, an unbaked size, an unused table and a low-contrast Icon are each refused (#448)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-icon-refusals")
            .Given("screens and recipes each wrong in one way", [] {})
            .When("each is compiled", [] {})
            .Then("none produces an artifact, and the diagnostic names the reason", [] {
                mdux::spec::Checks checks;
                const std::string  both = std::format("{}{}", icons, contrast);

                const Compiled unknown = compile(screenWith("no-such-symbol", 24), recipeWith(both));
                checks.expect(!unknown.outputs.has_value() && unknown.reports("MEDUI-E035"), "an unknown symbol is MEDUI-E035");
                const Compiled unapproved = compile(screenWith("warning", 24), recipeWith(contrast));
                checks.expect(!unapproved.outputs.has_value() && unapproved.reports("MEDUI-E035"), "so is any symbol with no [icons] table");

                const Compiled size = compile(screenWith("warning", 32), recipeWith(both));
                checks.expect(!size.outputs.has_value() && size.reports("MDUX-X004"), "a size nothing was baked at is MDUX-X004");

                const std::string unused = "Screen IconProbe {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 100px, 100px;\n}\n";
                checks.expect(!compile(unused, recipeWith(both)).outputs.has_value(), "an [icons] table with no Icon is refused");

                checks.expect(!compile(screenWith("warning", 24), recipeWith(icons)).outputs.has_value(), "an Icon needs declared contrast minima");
                const Compiled invisible = compile(screenWith("warning", 24, "Background"), recipeWith(both));
                checks.expect(!invisible.outputs.has_value() && invisible.reports("MDUX-X001"), "a symbol in the ground's colour is MDUX-X001");
                checks.raise();
            })
            .Execute();
    }};
