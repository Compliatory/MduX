// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.tools.medui.carrier
// Role: the compile-time check that no closed set of states is told apart by colour alone, per approved locale.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-034 Colour is never the only carrier of a state
// LLM: Read tests/medui/CarrierTests.cpp. It compares what a run draws (inked glyphs relative to the ink box, as the
//      runtime places it), not the strings: comparing keys or bytes would pass two states that look identical.
//      A new component with per-state appearance must be added here, or it compiles unchecked.

module;

export module mdux.tools.medui.carrier;

import std;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.medui.layout;
import mdux.tools.medui.textbudget;

export namespace mdux::tools::medui {

/**
 * @brief Reports `MDUX-X002` for two states of a `StatusIndicator` that look alike but for their colour.
 *
 * Two states with different keys are the same to an operator when, in some approved locale, their runs
 * ink the same glyphs at the same places once each is moved to its node's corner - leading and trailing
 * spaces therefore do not tell them apart. Glyphs are compared by their index in the font package, so two
 * different glyphs that merely look alike are not detected. States sharing one colour are not reported:
 * nothing is carried by colour there.
 *
 * @param screen  the compiled package
 * @param layout  the layout it was built from, for source positions
 * @param locales the approved text packages with their run sidecars, already validated against `font`
 */
[[nodiscard]] std::vector<mdux::tools::cli::Diagnostic> checkStateCarriers(const mdux::medui::ScreenPackage& screen,
                                                                           const LayoutResult&               layout,
                                                                           const mdux::font::FontPackage&    font,
                                                                           std::span<const LocaleText>       locales,
                                                                           std::string_view                  file);

}  // namespace mdux::tools::medui
