// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.kbdbake
// Role: Host-only baker and reader of the on-screen keyboard layouts a `Keyboard` resolves against (#488).
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-053 Governed text entry across scripts
// Compliance: ADR-054 Text entry components over baked keyboard layouts
// LLM: Read ADR-053 decision 4 first. A key types what NFC writes for a letter, digit or sign, or a combining mark;
//      anything else would be refused at the field, key by key, on the device.

module;

export module mdux.tools.kbdbake;

import std;
import mdux.evidence.json;
import mdux.medui.schema;
import mdux.tools.cli;

export namespace mdux::tools::kbdbake {

inline constexpr std::string_view toolName    = "mdux-kbdbake";
inline constexpr std::string_view packageKind = "keyboard";

/// One locale's layout, row by row in reading order.
struct Layout {
    std::string                           id;
    std::string                           locale;
    std::vector<std::uint8_t>             rowLengths;
    std::vector<mdux::medui::KeyboardKey> keys;
};

/// Why a layout is not one a screen may be compiled against, or empty when it is.
[[nodiscard]] std::string refusalOf(const Layout& layout);

/// The committed `package.json`. `refusalOf()` must be empty.
[[nodiscard]] std::optional<std::string> writeLayout(const Layout& layout);
/// Reads a committed `package.json`, refusing anything `writeLayout()` could not have written.
[[nodiscard]] std::optional<Layout> readLayout(std::string_view text);

struct Recipe {
    Layout layout;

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

}  // namespace mdux::tools::kbdbake
