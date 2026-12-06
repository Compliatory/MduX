// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — mdux.tools.themebake
// Role: Host-only theme baker: a recipe of eight-bit colours becomes a committed, byte-verified theme package.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-030 Theme tokens and baked themes
// LLM: Read mdux.theme.schema (include/mdux/theme/Schema.cppm) for what the device accepts. The baker refuses a recipe
//      that omits a governed colour token; completing one from the default palette would hide an unreviewed colour.

module;

export module mdux.tools.themebake;

import std;
import mdux.evidence.json;
import mdux.tools.cli;

export namespace mdux::tools::themebake {

inline constexpr std::string_view toolName = "mdux-themebake";

/// One colour of a recipe, as written: the token's suffix after `Theme.Colors.` and its RGBA8 bytes.
struct RecipeColor {
    std::string                 name;
    std::array<std::uint8_t, 4> rgba8{};
};

struct Recipe {
    std::string              id;
    std::vector<RecipeColor> colors;

    [[nodiscard]] mdux::evidence::json::Value toOptions() const;
};

struct BakeOutputs {
    std::string packageJson;
    std::string reportJson;
    std::string packageId;
};

[[nodiscard]] std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path);
[[nodiscard]] std::optional<Recipe> parseRecipe(std::string_view text, std::string_view recipePath, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);
[[nodiscard]] std::optional<BakeOutputs>
run(const Recipe& recipe, std::string_view recipePath, std::span<const std::byte> recipeBytes, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);
[[nodiscard]] bool write(const BakeOutputs& outputs, const std::filesystem::path& outputDir, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);
[[nodiscard]] bool verify(const BakeOutputs&                         outputs,
                          const std::filesystem::path&               packagePath,
                          const std::filesystem::path&               reportPath,
                          std::vector<mdux::tools::cli::Diagnostic>& diagnostics);

}  // namespace mdux::tools::themebake
