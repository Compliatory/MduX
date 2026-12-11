// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/scenario
// Role: The committed press scenarios, replayed over both arrangements of their screens (#499).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-020 Interaction scenario recipes
// Compliance: ADR-056 Right-to-left layout as a second compiled arrangement
// LLM: A scenario names controls, never coordinates, so one that passes on both arrangements shows each
//      press reaching the control it names wherever that control now sits.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.field;
import mdux.medui.input;
import mdux.medui.reading;
import mdux.medui.scenario;
import mdux.medui.schema;
import mdux.medui.confirm;
import mdux.medui.limits;
import mdux.medui.lock;
import mdux.medui.quantity;
import mdux.medui.screen;
import mdux.medui.trace;
import mdux.text.schema;
import mdux.medui.viewport;
import mdux.image.schema;
import mdux.medui.generated.screen_button_panel;
import mdux.medui.generated.screen_region_panel;
import mdux.medui.generated.scenario_region_panel_gestures;
import mdux.medui.generated.screen_selection_panel;
import mdux.medui.generated.scenario_button_panel_repeat;
import mdux.medui.generated.scenario_selection_panel_interaction;

#include "../framework/SpecLabBridge.hpp"
#include "../../examples/support/MonitorApp.hpp"
#include "../../examples/support/MonitorFrame.hpp"
#include "../../examples/support/ScenarioReplay.hpp"
#include "../../examples/support/PanelReplay.hpp"

namespace {

namespace ms = mdux::medui;
namespace mx = mdux::examples;

[[nodiscard]] mdux::font::FontPackage committedUiFont() {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / "generated" / "font" / "dejavu-ui" / "package.json", std::ios::binary};
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto              parsed = mdux::font::FontPackage::parse(text);
    speclab::core::Assertions::require(parsed.has_value(), "the committed font did not parse");
    return std::move(*parsed);
}

[[nodiscard]] std::string committed(const std::filesystem::path& relative) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / "generated" / relative, std::ios::binary};
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void replayBothWays(mdux::spec::Checks& checks, const ms::CompiledScenario& scenario, const ms::ScreenPackage& screen,
                    const ms::ImageBinding& images = {}) {
    const mdux::font::FontPackage font = committedUiFont();
    const auto                    rtl  = screen.variant(ms::LayoutDirection::RightToLeft);
    checks.expect(rtl.has_value(), "the screen has a right-to-left arrangement");
    if (!rtl.has_value()) {
        return;
    }
    for (const ms::ScreenPackage* arranged : std::initializer_list<const ms::ScreenPackage*>{&screen, &*rtl}) {
        std::array<ms::StepOutcome, ms::maxScenarioExpectations> storage{};
        const ms::ReplayReport report = mx::replayPanelScenario(scenario, *arranged, font, "en-US", storage, [](const mx::PanelCaptureContext&) {}, {}, {}, images);
        const std::string_view way    = arranged == &screen ? "left-to-right" : "right-to-left";
        checks.expect(report.fault == ms::ReplayFault::None,
                      std::format("{} passes {}: fault {} at step {}", scenario.id, way, ms::describe(report.fault), report.faultStep));
        checks.expect(!report.outcomes.empty(), std::format("{} states expectations", scenario.id));
        for (const ms::StepOutcome& outcome : report.outcomes) {
            checks.expect(outcome.held, std::format("{} {}: step {} ({}) held", scenario.id, way, outcome.stepIndex, ms::toWire(outcome.kind)));
        }
    }
}

const mdux::spec::Register theCommittedPressScenariosPassBothWays{
    "The committed press scenarios reach the same controls on both arrangements",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-replay-direction")
            .Given("two committed scenarios and their compiled screens", [] {})
            .When("each is replayed on the left-to-right and the right-to-left arrangement", [] {})
            .Then("every expectation holds on both",
                  [] {
                      mdux::spec::Checks checks;
                      replayBothWays(checks, ms::generated::scenario_button_panel_repeat::package(), ms::generated::screen_button_panel::package());
                      replayBothWays(checks,
                                     ms::generated::scenario_selection_panel_interaction::package(),
                                     ms::generated::screen_selection_panel::package());
                      // A region is pressed only over its picture, which neither arrangement mirrors (#549).
                      const std::string json    = committed("image/body-map/package.json");
                      const std::string pixels  = committed("image/body-map/pixels.rgba");
                      const auto        picture = mdux::image::ImagePackage::parse(json);
                      speclab::core::Assertions::require(picture.has_value(), "the committed picture parses");
                      const ms::ScreenPackage regions = ms::generated::screen_region_panel::package();
                      const auto              bound   = ms::ImageBinding::create(
                          regions, *picture, std::as_bytes(std::span{json}), std::as_bytes(std::span{pixels}));
                      speclab::core::Assertions::require(bound.has_value(), "the committed picture binds");
                      replayBothWays(checks, ms::generated::scenario_region_panel_gestures::package(), regions, *bound);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theInitialFocusOnARegionIsTakenOverItsPicture{
    "A screen whose initial focus is a RegionSelector starts focused once its picture is shown",
    "evidence-unit",
    [] {
        return speclab::Test("panel-host-initial-region-focus")
            .Given("the committed region panel with the selector named as its initial focus", [] {})
            .When("a host is made with the picture, and another is given it afterwards", [] {})
            .Then("both start on the region, and one that never has it starts on nothing",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string json    = committed("image/body-map/package.json");
                      const std::string pixels  = committed("image/body-map/pixels.rgba");
                      const auto        picture = mdux::image::ImagePackage::parse(json);
                      speclab::core::Assertions::require(picture.has_value(), "the committed picture parses");
                      ms::ScreenPackage screen = ms::generated::screen_region_panel::package();
                      screen.initialFocus      = "site";
                      const auto bound = ms::ImageBinding::create(screen, *picture, std::as_bytes(std::span{json}), std::as_bytes(std::span{pixels}));
                      speclab::core::Assertions::require(bound.has_value(), "the committed picture binds");
                      const mdux::font::FontPackage font = committedUiFont();

                      const mx::PanelHost early{screen, font, "en-US", {}, *bound};
                      checks.expect(early.focused() == "site", "made with its picture, the region is focused");
                      mx::PanelHost late{screen, font, "en-US"};
                      checks.expect(late.focused().empty(), "without the picture there is nothing to focus");
                      late.showImage(*bound);
                      checks.expect(late.focused() == "site", "given the picture, the initial focus is taken");
                      mx::PanelHost never{screen, font, "en-US"};
                      never.showImage({});
                      checks.expect(never.focused().empty(), "never given it, nothing is focused");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
