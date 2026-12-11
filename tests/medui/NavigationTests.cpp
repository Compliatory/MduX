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
import mdux.core.units;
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

const mdux::spec::Register drawerBesideAFrame{
    "A press on the frame's critical control is not taken for closing the screen's drawer",
    "unit",
    [] {
        return scenario("medui-navigation-drawer-frame", [](mdux::spec::Checks& checks) {
            static constexpr std::array<ms::CompiledNode, 1> home{ms::CompiledNode{.id      = "side",
                                                                                   .bounds  = {300, 0, 200, 300},
                                                                                   .payload = ms::DrawerSpec{.edge = ms::DrawerEdge::End, .source = "view.drawer"},
                                                                                   .page    = {.owner = 1, .child = ms::drawerChild}}};
            static constexpr std::array<ms::CompiledNode, 1> shell{ms::CompiledNode{
                .id      = "halt",
                .bounds  = {0, 0, 96, 48},
                .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .labelKey = "STR-H", .onPress = ms::SystemEvent::TriggerHalt}}};
            const ms::ScreenPackage                          screen{.id = "home", .surfaceWidth = 500, .surfaceHeight = 300, .nodes = home};
            const ms::ScreenPackage                          frame{.id = "shell", .surfaceWidth = 500, .surfaceHeight = 300, .nodes = shell};
            const std::array<ms::PageSlot, 1>                open{ms::PageSlot{.nodeId = "side", .page = 0}};
            const auto                                       pages = ms::PageBinding::create(screen, open);
            checks.expect(pages.has_value(), "the drawer binds open");
            const ms::Navigator navigator{product};
            const auto          at = [&](mdux::core::Px x, mdux::core::Px y) {
                return ms::resolveProductPress(navigator,
                                               &frame,
                                               screen,
                                               nullptr,
                                               x,
                                               y,
                                               false,
                                               0,
                                               ms::LockBinding::unbound(screen),
                                               false,
                                               pages.value_or(ms::PageBinding{}));
            };
            const auto halt = at(mdux::core::Px{10}, mdux::core::Px{10});
            checks.expect(halt.has_value() && halt->has_value() && (*halt)->frame && (*halt)->press.nodeId == "halt", "the critical control resolves");
            const auto elsewhere = at(mdux::core::Px{10}, mdux::core::Px{200});
            checks.expect(elsewhere.has_value() && elsewhere->has_value() && !(*elsewhere)->frame && (*elsewhere)->press.nodeId == "side",
                          "a press elsewhere asks to close the drawer");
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

constexpr std::array<std::string_view, 3> pages{"home", "first", "second"};
constexpr std::array<std::string_view, 2> pagerPages{"first", "second"};
constexpr std::array layerList{ms::ModalLayer{.screen = "notice", .extent = {.x = 100, .y = 100, .width = 200, .height = 100}, .mirroredExtent = {.x = 340, .y = 100, .width = 200, .height = 100}}};
constexpr std::array pagerList{ms::Pager{.id = "data", .pages = pagerPages, .transition = fade}};
constexpr std::array layered{
    ms::NavigationEdge{.from = "home", .nodeId = "open", .action = ms::NavigationAction::Show, .target = "notice", .requirement = "REQ-1", .transition = fade},
    ms::NavigationEdge{.from = "home", .nodeId = "go", .action = ms::NavigationAction::Show, .target = "first", .requirement = "REQ-1"},
    ms::NavigationEdge{.from = "notice", .nodeId = "close", .action = ms::NavigationAction::Back, .requirement = "REQ-1", .transition = fade},
    ms::NavigationEdge{.from = "shell", .nodeId = "next", .action = ms::NavigationAction::Next, .requirement = "REQ-1"},
};
constexpr ms::ProductPackage modal{.id = "m", .start = "home", .frame = "shell", .screens = pages, .edges = layered, .layers = layerList, .pagers = pagerList};
static_assert(modal.consistent());

const mdux::spec::Register layers{
    "A modal layer takes every press but a CriticalButton's and closes by its own control",
    "unit",
    [] {
        return scenario("medui-navigation-layer", [](mdux::spec::Checks& checks) {
            ms::Navigator navigator{modal};
            checks.expect(navigator.region(150, 150) == ms::PressRegion::Screens, "no layer, no region");
            const auto opened = navigator.follow(press("open", ms::NavigationAction::Show, "notice"), false, 0);
            checks.expect(opened.has_value() && *opened == "home" && navigator.layer() == "notice", "the layer opens over the screen");
            checks.expect(navigator.view(50, false).running && navigator.view(50, false).layer.empty(), "nothing of it in the outgoing half");
            checks.expect(navigator.view(150, false).layer == "notice" && navigator.view(150, false).screen == "home", "it fades in over the screen");
            checks.expect(navigator.view(300, false).layer == "notice" && navigator.view(300, false).opacity == 255, "and stays, the screen unfaded");
            checks.expect(navigator.region(150, 150) == ms::PressRegion::Layer, "inside its extent");
            checks.expect(navigator.region(50, 150) == ms::PressRegion::BeneathLayer, "outside it");
            checks.expect(navigator.region(400, 150, true) == ms::PressRegion::Layer, "the right-to-left arrangement has its own extent");
            checks.expect(!ms::reachesBeneathLayer(press("go", ms::NavigationAction::Show, "first")), "a button beneath is not reached");
            ms::PressAction halt{.nodeId = "halt", .requirement = "REQ-1", .event = ms::SystemEvent::TriggerHalt};
            checks.expect(ms::reachesBeneathLayer(halt), "a CriticalButton is");
            const auto frame = navigator.follow(press("next", ms::NavigationAction::Next), true, 300);
            checks.expect(!frame.has_value() && frame.error() == ms::NavigationError::BeneathLayer, "the frame navigates nowhere under it");
            const auto beneath = navigator.follow(press("go", ms::NavigationAction::Show, "first"), false, 300);
            checks.expect(!beneath.has_value() && beneath.error() == ms::NavigationError::UnknownEdge, "nor does the screen beneath");
            const auto closed = navigator.follow(press("close", ms::NavigationAction::Back), false, 300);
            checks.expect(closed.has_value() && *closed == "home" && navigator.layer().empty(), "its own control closes it");
            checks.expect(navigator.view(350, false).layer == "notice", "it fades out");
            checks.expect(navigator.view(500, false).layer.empty(), "and is gone");
        });
    }};

const mdux::spec::Register paging{
    "A pager shows the page asked for and refuses an index outside its count",
    "unit",
    [] {
        return scenario("medui-navigation-pager", [](mdux::spec::Checks& checks) {
            ms::Navigator navigator{modal};
            const auto away = navigator.showPage("data", 0, 0);
            checks.expect(!away.has_value() && away.error() == ms::NavigationError::UnknownPager, "not from a screen outside it");
            static_cast<void>(navigator.follow(press("go", ms::NavigationAction::Show, "first"), false, 0));
            const auto past = navigator.showPage("data", 2, 0);
            checks.expect(!past.has_value() && past.error() == ms::NavigationError::PageOutOfRange && navigator.screen() == "first", "never clamped");
            const auto turned = navigator.showPage("data", 1, 0);
            checks.expect(turned.has_value() && *turned == "second" && navigator.view(0, false).running, "the page turns with its transition");
            const auto early = navigator.showPage("data", 0, 100);
            checks.expect(!early.has_value() && early.error() == ms::NavigationError::Running, "not mid-change");
            const auto still = navigator.showPage("data", 0, 300, true);
            checks.expect(still.has_value() && *still == "first" && !navigator.view(300, true).running, "reduced motion changes at once");
        });
    }};

}  // namespace
