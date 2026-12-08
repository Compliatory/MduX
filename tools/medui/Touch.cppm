// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.medui.touch
// Role: The compile-time size and spacing check of every touch target of a compiled screen, in physical units.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-049 Touch target minima in physical units
// LLM: Read tests/medui/TouchTests.cpp and ADR-049 first. An actionable component missing from `touchTargets()`
//      compiles unchecked; the test that sweeps `resolvePress()` over a screen is what catches it.

module;

export module mdux.tools.medui.touch;

import std;
import mdux.medui.schema;
import mdux.tools.cli;

export namespace mdux::tools::medui {

/// Which provisional set of minima a product holds its targets to.
enum class TouchProfile : std::uint8_t {
    Standard,
    Gloved,
};

[[nodiscard]] std::optional<TouchProfile> touchProfileFromName(std::string_view name) noexcept;
[[nodiscard]] std::string_view            touchProfileName(TouchProfile profile) noexcept;

/// One profile's figures, in micrometres. Provisional: chosen by this project as engineering
/// placeholders, not clinically validated and not taken from a standard (ADR-049).
struct TouchMinima {
    std::uint32_t sizeMicrometres{0};
    std::uint32_t spacingMicrometres{0};
    std::uint32_t criticalSizeMicrometres{0};
    std::uint32_t criticalSpacingMicrometres{0};
};

[[nodiscard]] TouchMinima touchMinima(TouchProfile profile) noexcept;

/// The panel pitches a recipe may declare: outside them the figure is a typing error, not a panel.
inline constexpr std::uint32_t minPixelPitchMicrometres = 50;
inline constexpr std::uint32_t maxPixelPitchMicrometres = 2000;

/// One rectangle a press can resolve to.
struct TouchTarget {
    std::size_t           node{0};       ///< index into the screen's nodes
    std::uint32_t         part{0};       ///< the part of that node, as `PressAction::option` numbers it
    mdux::medui::NodeRect area{};        ///< surface pixels
    bool                  popup{false};  ///< inside an open `Dropdown`'s list
    /// The locale's key set a keyboard's key belongs to (#488); 0 for anything else. Two sets of one
    /// keyboard are never on screen together.
    std::uint32_t         keys{0};
};

/// Every rectangle a press on `screen` can resolve to, in every view of every control, each once.
/// A `TextInput` is included although a press on it asks for nothing: an operator touches it to type.
[[nodiscard]] std::vector<TouchTarget> touchTargets(const mdux::medui::ScreenPackage& screen);

/**
 * @brief Refuses every touch target of `screen` below the profile's size or spacing.
 *
 * Reports `MDUX-X015` per node and cause. A target must measure the minimum in both directions. Two
 * targets of different nodes must be the minimum spacing apart; two parts of one control may abut,
 * and then their centres must be at least the minimum size plus the minimum spacing apart. A target
 * under a later node is refused, since what is left to press is not the rectangle that was measured.
 * Where one of two targets is critical, the stricter figures apply to both.
 *
 * @param critical the ids of the nodes annotated `@safety_critical`; a `CriticalButton` is critical
 *                 whether or not it is listed
 */
[[nodiscard]] std::vector<mdux::tools::cli::Diagnostic> checkTouchTargets(const mdux::medui::ScreenPackage& screen,
                                                                          std::span<const std::string>      critical,
                                                                          std::uint32_t                     pixelPitchMicrometres,
                                                                          TouchProfile                      profile,
                                                                          std::string_view                  file);

}  // namespace mdux::tools::medui
