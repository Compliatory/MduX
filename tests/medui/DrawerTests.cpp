// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `Drawer` (#534): what an open or closed drawer lets a press resolve.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-072 Drawers at a logical edge
// LLM: Open is a PageSlot for the drawer's id at page 0; nothing bound is closed.

import std;
import speclab;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::NodeRect beneathArea{.x = 0, .y = 0, .width = 160, .height = 56};
constexpr ms::NodeRect insideArea{.x = 308, .y = 8, .width = 160, .height = 56};
constexpr ms::NodeRect haltArea{.x = 0, .y = 200, .width = 160, .height = 56};
constexpr ms::PageRef  held{.owner = 3, .child = ms::drawerChild};

constexpr std::array<ms::CompiledNode, 4> drawerNodes{
    ms::CompiledNode{.id = "beneath", .bounds = beneathArea, .payload = ms::ButtonSpec{.labelKey = "STR-A", .source = "a"}},
    ms::CompiledNode{.id = "halt", .bounds = haltArea, .payload = ms::CriticalButtonSpec{.requirement = "SRS-1", .labelKey = "STR-H", .onPress = ms::SystemEvent::TriggerHalt}},
    ms::CompiledNode{.id      = "drawer",
                     .bounds  = {300, 0, 200, 300},
                     .payload = ms::DrawerSpec{.edge = ms::DrawerEdge::End, .source = "view.drawer"},
                     .page    = held},
    ms::CompiledNode{.id = "inside", .bounds = insideArea, .payload = ms::ButtonSpec{.labelKey = "STR-B", .source = "b"}, .page = held}};

const ms::ScreenPackage drawerScreen{.id = "drawers", .surfaceWidth = 500, .surfaceHeight = 300, .nodes = drawerNodes};

constexpr std::array<ms::PageSlot, 1> openSlots{ms::PageSlot{.nodeId = "drawer", .page = 0}};

[[nodiscard]] std::optional<ms::PressAction> pressAt(ms::NodeRect area, const ms::PageBinding& pages) {
    const auto press = ms::resolvePress(drawerScreen, area.x + area.width / 2, area.y + area.height / 2, {}, {}, {}, {}, {}, pages);
    return press.has_value() ? *press : std::nullopt;
}

const mdux::spec::Register drawerPresses{
    "An open drawer takes the screen's input except the critical control's",
    "evidence-unit",
    [] {
        return speclab::Test("medui-drawer-press")
            .Given("a screen with a Drawer at its End edge", [] {})
            .When("it is pressed closed and open", [] {})
            .Then("nothing beneath an open drawer is reached",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         bound = ms::PageBinding::create(drawerScreen, openSlots);
                      checks.expect(bound.has_value(), "the drawer binds open");
                      const ms::PageBinding open = bound.value_or(ms::PageBinding{});

                      checks.expect(ms::openDrawer(drawerScreen, {}) == nullptr, "unbound is closed");
                      checks.expect(!pressAt(insideArea, {}).has_value(), "a closed drawer's content takes no press");
                      const auto closed = pressAt(beneathArea, {});
                      checks.expect(closed.has_value() && closed->source == "a", "the button beneath answers while closed");

                      const auto outside = pressAt(beneathArea, open);
                      checks.expect(outside.has_value() && outside->nodeId == "drawer" && outside->command == ms::SelectionCommand::Cancel
                                        && outside->source == "view.drawer",
                                    "a press outside asks to close it and reaches nothing beneath");
                      const auto halt = pressAt(haltArea, open);
                      checks.expect(halt.has_value() && halt->nodeId == "halt", "the critical control still resolves");
                      const auto inside = pressAt(insideArea, open);
                      checks.expect(inside.has_value() && inside->source == "b", "its content answers");

                      const std::array<ms::PageSlot, 1> second{ms::PageSlot{.nodeId = "drawer", .page = 1}};
                      checks.expect(!ms::PageBinding::create(drawerScreen, second).has_value(), "a drawer has one state to bind");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawerKeys{
    "The keyboard stays in an open drawer and Cancel asks to close it",
    "unit",
    [] {
        return speclab::Test("medui-drawer-focus")
            .Given("a screen with an open Drawer", [] {})
            .When("it is traversed and cancelled", [] {})
            .Then("only the drawer's content and the critical control take the focus",
                  [] {
                      mdux::spec::Checks    checks;
                      const ms::PageBinding open = ms::PageBinding::create(drawerScreen, openSlots).value_or(ms::PageBinding{});
                      ms::KeyboardOperator  keyboard;
                      std::vector<std::string_view> reached;
                      for (int step = 0; step < 4; ++step) {
                          keyboard.focusNext(drawerScreen, {}, {}, {}, open);
                          reached.push_back(keyboard.focused());
                      }
                      checks.expect(!std::ranges::contains(reached, "beneath"), "nothing beneath");
                      checks.expect(std::ranges::contains(reached, "inside") && std::ranges::contains(reached, "halt"), "its content and the critical control");
                      const auto cancel = keyboard.escape(drawerScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel}, {}, {}, open);
                      checks.expect(cancel.has_value() && cancel->has_value() && (*cancel)->nodeId == "drawer"
                                        && (*cancel)->command == ms::SelectionCommand::Cancel,
                                    "Cancel asks to close");
                      const auto none = keyboard.escape(drawerScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel}, {});
                      checks.expect(none.has_value() && !none->has_value(), "nothing to cancel while closed");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
