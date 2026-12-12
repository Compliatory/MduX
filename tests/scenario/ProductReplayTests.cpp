// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/scenario
// Role: The committed gallery navigation scenario replayed over the committed gallery product (#529).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read ProductReplay.hpp first. The scenario and the product are the committed artifacts, as generated C++.

import std;
import speclab;
import mdux.medui.input;
import mdux.medui.navigation;
import mdux.medui.scenario;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.generated.product_gallery;
import mdux.medui.generated.scenario_gallery_navigation;
import mdux.medui.generated.screen_gallery_shell;
import mdux.medui.generated.screen_gallery_layout;
import mdux.medui.generated.screen_gallery_actions;
import mdux.medui.generated.screen_gallery_choice;
import mdux.medui.generated.screen_gallery_selection;
import mdux.medui.generated.screen_gallery_range;
import mdux.medui.generated.screen_gallery_entry;
import mdux.medui.generated.screen_gallery_date;
import mdux.medui.generated.screen_gallery_readings;
import mdux.medui.generated.screen_gallery_indicators;
import mdux.medui.generated.screen_gallery_charts;
import mdux.medui.generated.screen_gallery_tables;
import mdux.medui.generated.screen_gallery_content;
import mdux.medui.generated.screen_gallery_marks;
import mdux.medui.generated.screen_gallery_menus;
import mdux.medui.generated.screen_gallery_drawers;
import mdux.medui.generated.screen_gallery_toasts;
import mdux.medui.generated.screen_gallery_confirms;
import mdux.medui.generated.screen_gallery_flows;
import mdux.medui.generated.screen_gallery_streaming;
import mdux.medui.generated.screen_gallery_notice;
import mdux.medui.generated.screen_gallery_dialog;
import mdux.medui.generated.screen_gallery_message;

#include "../framework/SpecLabBridge.hpp"
#include "ProductReplay.hpp"

namespace {

namespace ms = mdux::medui;

const mdux::spec::Register galleryNavigation{
    "The committed navigation scenario holds over the committed gallery product",
    "unit",
    [] {
        return speclab::Test("scenario-product-replay")
            .Given("the gallery product and its compiled navigation scenario", [] {})
            .When("the scenario's presses and page turns are replayed", [] {})
            .Then("screens, layers, paging and the press beneath a layer are as scripted",
                  [] {
                      mdux::spec::Checks                  checks;
                      const mdux::spec::product::GalleryScreens screens{};
                      constexpr ms::CompiledScenario      scenario = ms::generated::scenario_gallery_navigation::package();
                      const ms::ProductPackage            product  = ms::generated::product_gallery::package();
                      std::array<ms::StepOutcome, ms::maxScenarioExpectations> outcomes{};
                      const ms::ReplayReport report = mdux::spec::product::replayProduct(scenario, product, screens, outcomes);
                      checks.expect(report.passed(), std::format("{} at step {}", ms::describe(report.fault), report.faultStep));
                      checks.expect(report.expectationsHeld == report.outcomes.size() && !report.outcomes.empty(), "every expectation held");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
