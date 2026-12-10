// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.medui.focus
// Role: Compiles a screen's `focus_order` and `initial_focus` into the order and directional tables the device follows.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-060 Focus order and non-pointer activation
// LLM: Read ADR-060 and tests/medui/FocusTests.cpp first. The set of stops is `focusStopCount()` and
//      `focusStopReachable()` of the runtime: a rule restated here would drift from what the device traverses.

module;

export module mdux.tools.medui.focus;

import std;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.medui.ast;

export namespace mdux::tools::medui {

/// What the compiled screen carries for keyboard and encoder operation. Names are views into the package's nodes.
struct FocusPlan {
    std::vector<mdux::medui::FocusStop>       order{};
    std::string_view                          initial{};
    std::vector<mdux::medui::FocusNeighbours> neighbours{};
    std::vector<mdux::medui::FocusNeighbours> mirroredNeighbours{};
};

/// Checks the declared order against the compiled screen and measures the directional tables. The plan is
/// empty for a screen that declares neither member, or when a diagnostic refused it.
[[nodiscard]] FocusPlan planFocus(const ast::Screen&                      screen,
                                  const mdux::medui::ScreenPackage&       package,
                                  std::string_view                        source,
                                  std::vector<mdux::tools::cli::Diagnostic>& diagnostics);

}  // namespace mdux::tools::medui
