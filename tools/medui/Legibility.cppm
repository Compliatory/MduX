// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.medui.legibility
// Role: The compile-time minimum text height, per script, at the viewing distance a product declares.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-050 Minimum text size at a declared viewing distance
// LLM: Read tests/medui/LegibilityTests.cpp and ADR-050 first. What is checked is `TextBudgetResult::drawn`: a
//      component whose text the budget stage does not record is never held to a minimum.

module;

export module mdux.tools.medui.legibility;

import std;
import mdux.font.schema;
import mdux.tools.cli;
import mdux.tools.medui.textbudget;

export namespace mdux::tools::medui {

/// The scripts the check tells apart. `Common` is digits, punctuation, symbols and combining marks.
enum class LegibilityScript : std::uint8_t {
    Common,
    Latin,
    Greek,
    Cyrillic,
    Han,
    Other,
};

[[nodiscard]] LegibilityScript scriptOf(char32_t codePoint) noexcept;
[[nodiscard]] std::string_view legibilityScriptName(LegibilityScript script) noexcept;

/// The least height of a script's measure, as a visual angle in arc minutes. Provisional: chosen by
/// this project as engineering placeholders, not clinically validated and not taken from a standard
/// (ADR-050).
struct LegibilityMinima {
    std::uint32_t arcMinutes{0};
    std::uint32_t criticalArcMinutes{0};
};

/// Nothing for a script with no recorded figure: its text is refused, never passed.
[[nodiscard]] std::optional<LegibilityMinima> legibilityMinima(LegibilityScript script) noexcept;

/// The viewing distances a recipe may declare: outside them the figure is a typing error.
inline constexpr std::uint32_t minViewingDistanceMillimetres = 100;
inline constexpr std::uint32_t maxViewingDistanceMillimetres = 10000;

/// The height, in micrometres and rounded up, that subtends `arcMinutes` at `distanceMillimetres`.
[[nodiscard]] std::uint64_t heightForAngle(std::uint32_t distanceMillimetres, std::uint32_t arcMinutes) noexcept;

/// The cap height of `font` for `script`, in pixel rows above the baseline of a baked reference capital
/// (or a flat-topped digit where the font holds no capital). Nothing when it holds no reference glyph.
[[nodiscard]] std::optional<std::uint32_t> capHeightRows(const mdux::font::FontPackage& font, LegibilityScript script) noexcept;

/**
 * @brief Refuses every drawn text below the minimum of its script at the declared distance.
 *
 * Reports `MDUX-X016` once per node, typography role (font), locale and script, naming the measured
 * height and the minimum.
 *
 * @param drawn    every text the budget stage measured
 * @param critical the ids of the nodes held to the stricter figure
 */
[[nodiscard]] std::vector<mdux::tools::cli::Diagnostic> checkLegibility(std::span<const DrawnText>   drawn,
                                                                        std::span<const std::string> critical,
                                                                        std::uint32_t                pixelPitchMicrometres,
                                                                        std::uint32_t                viewingDistanceMillimetres,
                                                                        std::string_view             file);

}  // namespace mdux::tools::medui
