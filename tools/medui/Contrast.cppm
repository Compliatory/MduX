// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.tools.medui.contrast
// Role: The compile-time text contrast check over a compiled screen, per approved theme.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-033 Declared text contrast minima
// LLM: Read tests/medui/ContrastTests.cpp and ADR-033 first. A component that draws text and is missing from
//      `drawsText()` or the pair walk compiles unchecked, with no diagnostic anywhere.

module;

export module mdux.tools.medui.contrast;

import std;
import mdux.medui.schema;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.medui.layout;

export namespace mdux::tools::medui {

/// The declared minima in hundredths of a ratio (450 is 4.5:1). Integers, so a recipe and a report
/// carry them without a float (ADR-007).
struct ContrastMinimum {
    std::uint32_t textCentiRatio{0};
    std::uint32_t safetyCriticalCentiRatio{0};
};

/// Whether a component of this dictionary name puts text or digits on the screen.
[[nodiscard]] bool drawsText(std::string_view component) noexcept;

/// The ids of the resolved nodes annotated `@safety_critical`, in node order.
[[nodiscard]] std::vector<std::string> safetyCriticalNodes(const LayoutResult& layout);

/**
 * @brief Refuses every text/ground pair of `screen` below the declared minimum, in every theme.
 *
 * Reports `MDUX-X001` per node, pair and theme. A `Label` or `NumericDisplay` is checked against
 * every colour that can show beneath it; one over a node whose pixels the compiler does not know
 * (an image, a video surface, a trace) is refused, since no ratio can be shown for it. A `Clock`
 * takes its colour from the host at run time and is not checked.
 *
 * Checked in the governed palette, which an unbound frame draws, and then in every theme of
 * `themes`, each resolved through the `ThemeBinding` a device selects it with.
 *
 * @param screen the compiled package, whose tokens and rectangles are what the device draws
 * @param layout the layout it was built from, for positions and annotations
 * @param themes the screen's approved theme packages, in its manifest's order
 * @throws std::logic_error when `themes` is not the set `screen` approves
 */
[[nodiscard]] std::vector<mdux::tools::cli::Diagnostic> checkContrast(const mdux::medui::ScreenPackage& screen,
                                                                      const LayoutResult&               layout,
                                                                      ContrastMinimum                   minimum,
                                                                      std::span<const mdux::theme::ThemePackage> themes,
                                                                      std::string_view                           file);

}  // namespace mdux::tools::medui
