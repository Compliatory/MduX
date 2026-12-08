// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tools/icon
// Role: Command-line entry point for mdux-iconbake.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Wires argv to the symbol baker and to nothing else, so a bake and its verify run the same code the evidence
//      label compares. Read mdux.tools.cli's exitStatus() first; a diagnostic that is not an error must not fail it.

import std;
import mdux.tools.cli;
import mdux.tools.iconbake;

namespace {
namespace cli  = mdux::tools::cli;
namespace bake = mdux::tools::iconbake;

[[nodiscard]] std::optional<bake::BakeOutputs> produce(const std::string& recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    auto bytes = bake::readFile(recipePath);
    if (!bytes.has_value()) {
        diagnostics.push_back({.file     = recipePath,
                               .code     = "ICB000",
                               .severity = cli::Severity::Error,
                               .message  = "cannot read recipe",
                               .fixHint  = "Paths are resolved from the repository root."});
        return std::nullopt;
    }
    const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    auto                   recipe = bake::parseRecipe(text, recipePath, diagnostics);
    if (!recipe.has_value()) {
        return std::nullopt;
    }
    return bake::run(*recipe, recipePath, *bytes, std::filesystem::current_path(), diagnostics);
}
}  // namespace

int main(int argc, char** argv) {
    cli::Invocation invocation;
    try {
        invocation = cli::parse(bake::toolName, argc, argv);
    } catch (const cli::UsageError& error) {
        std::println(std::cerr, "{}", error.what());
        return 2;
    }
    std::vector<cli::Diagnostic> diagnostics;
    const std::string&           recipePath = invocation.mode == cli::Mode::Bake ? invocation.bake.recipe : invocation.verify.recipe;
    std::string                  summary;
    if (auto outputs = produce(recipePath, diagnostics); outputs.has_value()) {
        const bool ok = invocation.mode == cli::Mode::Bake ? bake::write(*outputs, invocation.bake.outputDir, diagnostics)
                                                           : bake::verify(*outputs, invocation.verify.packagePath, invocation.verify.reportPath, diagnostics);
        if (ok) {
            summary = std::format("{}: OK ({} {})", bake::toolName, invocation.mode == cli::Mode::Bake ? "baked" : "verified", outputs->packageId);
        }
    }
    const std::string rendered = cli::render(diagnostics, invocation.format, bake::toolName);
    if (!rendered.empty()) {
        std::print(std::cout, "{}", rendered);
    }
    if (invocation.format == cli::Format::Text && !summary.empty()) {
        std::println(std::cout, "{}", summary);
    }
    return cli::exitStatus(diagnostics);
}
