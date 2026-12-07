// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.tools.iconbake
// Role: Host-only baker from symbol bitmaps to a symbol package.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-036 Icons over a baked symbol package
// LLM: Read ADR-036 and recipes/icon/ui-symbols.toml. A source is rows of '#' (ink) and '.' (none); the baker
//      refuses a bitmap whose ink stops short of an edge rather than trimming it, so the size is the author's.

module;

export module mdux.tools.iconbake;

import std;
import mdux.evidence.json;
import mdux.icon.schema;
import mdux.medui.schema;
import mdux.tools.cli;

export namespace mdux::tools::iconbake {

inline constexpr std::string_view toolName = "mdux-iconbake";

/// One symbol at one size, as the recipe states it.
struct RecipeSymbol {
    std::string id;
    std::string source;  ///< repository-relative bitmap
    bool        directional{false};
    std::string licence;
    std::string origin;
};

struct Recipe {
    std::string               id;
    std::vector<RecipeSymbol> symbols;

    [[nodiscard]] mdux::evidence::json::Value toOptions() const;
};

struct BakeOutputs {
    std::string packageJson;
    std::string reportJson;
    std::string packageId;
};

[[nodiscard]] std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path);
[[nodiscard]] std::optional<Recipe> parseRecipe(std::string_view text, std::string_view recipePath, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);

/// Decomposes one bitmap into rectangles: maximal horizontal runs, merged down while identical.
[[nodiscard]] std::optional<mdux::icon::Symbol>
rasterSymbol(std::string_view bitmap, std::string_view sourcePath, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);

/// `root` is the directory the recipe's source paths resolve against.
[[nodiscard]] std::optional<BakeOutputs> run(const Recipe&                              recipe,
                                             std::string_view                           recipePath,
                                             std::span<const std::byte>                 recipeBytes,
                                             const std::filesystem::path&               root,
                                             std::vector<mdux::tools::cli::Diagnostic>& diagnostics);
[[nodiscard]] bool write(const BakeOutputs& outputs, const std::filesystem::path& outputDir, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);
[[nodiscard]] bool verify(const BakeOutputs&                         outputs,
                          const std::filesystem::path&               packagePath,
                          const std::filesystem::path&               reportPath,
                          std::vector<mdux::tools::cli::Diagnostic>& diagnostics);

}  // namespace mdux::tools::iconbake
