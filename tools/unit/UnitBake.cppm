// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.unitbake
// Role: Host-only baker and reader of the unit table a range control's `unit:` resolves against.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-038 Range controls over a baked unit table
// LLM: Read ADR-038 and recipes/unit/ui-units.toml. One unit per quantity is a risk control (HAZ-RANGE-001), not
//      a tidiness rule: a table with two is refused here, which is the only place that can see both.

module;

export module mdux.tools.unitbake;

import std;
import mdux.evidence.json;
import mdux.tools.cli;

export namespace mdux::tools::unitbake {

inline constexpr std::string_view toolName      = "mdux-unitbake";
inline constexpr std::string_view packageKind   = "unit";
inline constexpr std::size_t      maxSymbolSize = 12;

/// One unit: the name a screen writes in `unit("ID")`, what it measures, and the characters shown
/// beside the value. The symbol is printable ASCII, because a device renders it through a numeric
/// pattern, which is a byte string (ADR-010).
struct Unit {
    std::string id;
    std::string quantity;
    std::string symbol;

    [[nodiscard]] bool operator==(const Unit&) const = default;
};

struct Table {
    std::string       id;
    std::vector<Unit> units;  ///< strictly ascending by id

    [[nodiscard]] const Unit* find(std::string_view unitId) const noexcept;
};

/// Why a table is not one a screen may be compiled against, or empty when it is.
[[nodiscard]] std::string refusalOf(const Table& table);

/// The committed `package.json`. `refusalOf()` must be empty.
[[nodiscard]] std::optional<std::string> writeTable(const Table& table);
/// Reads a committed `package.json`, refusing anything `writeTable()` could not have written.
[[nodiscard]] std::optional<Table> readTable(std::string_view text);

struct Recipe {
    Table table;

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

}  // namespace mdux::tools::unitbake
