// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — tests/medui
// Role: BDD scenarios for the compiled navigation graph (#529): following edges, the way back, the screen change's
//       transition, and what is refused.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Time is a number each case chooses; the product is `constexpr` data like a generated one.

import std;
import speclab;
import mdux.medui.navigation;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::TransitionSpec fade{.kind = ms::TransitionKind::Fade, .durationMs = 200, .easing = ms::Easing::Linear};

constexpr std::array<std::string_view, 3> screens{"home", "detail", "about"};
constexpr std::array edges{
    ms::NavigationEdge{.from = "home", .nodeId = "open", .action = ms::NavigationAction::Show, .target = "detail", .requirement = "REQ-1", .transition = fade},
    ms::NavigationEdge{.from = "detail", .nodeId = "back", .action = ms::NavigationAction::Back, .requirement = "REQ-1"},
    ms::NavigationEdge{.from = "shell", .nodeId = "next", .action = ms::NavigationAction::Next, .requirement = "REQ-1"},
};
constexpr ms::ProductPackage product{.id = "p", .start = "home", .frame = "shell", .screens = screens, .edges = edges};
static_assert(product.consistent());

[[nodiscard]] ms::PressAction press(std::string_view node, ms::NavigationAction action, std::string_view target = {}) {
    return {.nodeId = node, .requirement = "REQ-1", .navigation = {.action = action, .target = target}};
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a compiled product", [] {})
        .When("a control that navigates is pressed", [] {})
        .Then("only a compiled edge moves the operator",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register walking{
    "A press follows a compiled edge and Back returns to the screen left",
    "unit",
    [] {
        return scenario("medui-navigation-walk", [](mdux::spec::Checks& checks) {
            ms::Navigator navigator{product};
            checks.expect(navigator.screen() == "home", "it starts at the start screen");
            const auto shown = navigator.follow(press("open", ms::NavigationAction::Show, "detail"), false, 0);
            checks.expect(shown.has_value() && *shown == "detail", "Show reaches its target");
            checks.expect(navigator.view(0, false).screen == "home" && navigator.view(0, false).running, "the screen left fades out first");
            checks.expect(navigator.view(150, false).screen == "detail", "then the one arrived at fades in");
            checks.expect(!navigator.view(200, false).running, "and it ends settled");
            const auto early = navigator.follow(press("back", ms::NavigationAction::Back), false, 100);
            checks.expect(!early.has_value() && early.error() == ms::NavigationError::Running, "nothing is followed mid-change");
            const auto back = navigator.follow(press("back", ms::NavigationAction::Back), false, 300);
            checks.expect(back.has_value() && *back == "home", "Back returns");
            const auto next = navigator.follow(press("next", ms::NavigationAction::Next), true, 600);
            checks.expect(next.has_value() && *next == "detail", "a frame's Next follows the declared order");
        });
    }};

const mdux::spec::Register opening{
    "A host's choice of screen is where navigation continues from",
    "unit",
    [] {
        return scenario("medui-navigation-open", [](mdux::spec::Checks& checks) {
            ms::Navigator navigator{product};
            checks.expect(navigator.open("about").has_value() && navigator.screen() == "about", "it opens there");
            const auto next = navigator.follow(press("next", ms::NavigationAction::Next), true, 0);
            checks.expect(next.has_value() && *next == "home", "the next press follows from that screen");
            checks.expect(!navigator.open("elsewhere").has_value() && navigator.screen() == "home", "an unknown screen is refused");
        });
    }};

const mdux::spec::Register refusals{
    "A press no compiled edge answers moves nothing",
    "unit",
    [] {
        return scenario("medui-navigation-refusals", [](mdux::spec::Checks& checks) {
            ms::Navigator navigator{product};
            const auto none = navigator.follow(press("open", ms::NavigationAction::Unspecified), false, 0);
            checks.expect(!none.has_value() && none.error() == ms::NavigationError::NotNavigation, "no navigation declared");
            const auto forged = navigator.follow(press("open", ms::NavigationAction::Show, "about"), false, 0);
            checks.expect(!forged.has_value() && forged.error() == ms::NavigationError::UnknownEdge, "a target the edge does not name");
            const auto elsewhere = navigator.follow(press("back", ms::NavigationAction::Back), false, 0);
            checks.expect(!elsewhere.has_value() && elsewhere.error() == ms::NavigationError::UnknownEdge, "another screen's control");
            checks.expect(navigator.screen() == "home", "and nothing moved");
            static constexpr std::array<std::string_view, 1> only{"a"};
            static constexpr ms::ProductPackage       broken{.id = "b", .start = "missing", .screens = only};
            const ms::Navigator                       dead{broken};
            checks.expect(dead.screen().empty(), "an inconsistent product shows nothing");
        });
    }};

}  // namespace
