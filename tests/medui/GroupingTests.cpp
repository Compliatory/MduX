// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `Card`, `Tabs` and `Pager` (#532): page binding, press, focus and cost.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-070 Grouping containers, ADR-047 Paged tables and lists, ADR-060 Focus order
// LLM: Hand-built nodes: the two page buttons share one rectangle, so what a press reaches is the page shown.

import std;
import speclab;
import mdux.draw;
import mdux.medui.cost;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 3> tabKeys{"STR-A", "STR-B", "STR-C"};
constexpr ms::NodeRect                    pageArea{.x = 10, .y = 80, .width = 200, .height = 56};

constexpr ms::CompiledNode onPage(std::string_view id, std::string_view source, std::uint8_t page) {
    return {.id      = id,
            .bounds  = pageArea,
            .payload = ms::ButtonSpec{.labelKey = "STR-A", .colorToken = "Theme.Colors.PrimaryAction", .source = source},
            .page    = {.owner = 1, .child = page}};
}

constexpr std::array<ms::CompiledNode, 3> tabNodes{
    ms::CompiledNode{.id      = "tabs",
                     .bounds  = {.x = 0, .y = 0, .width = 360, .height = 200},
                     .payload = ms::PagedSpec{.kind = ms::PagedKind::Tabs, .tabKeys = tabKeys, .source = "view.tab"}},
    onPage("first", "FIRST", 0),
    onPage("second", "SECOND", 1)};

constexpr std::array<ms::CompiledNode, 3> pagerNodes{
    ms::CompiledNode{.id      = "steps",
                     .bounds  = {.x = 0, .y = 0, .width = 360, .height = 200},
                     .payload = ms::PagedSpec{.kind = ms::PagedKind::Pager, .pages = 3, .source = "view.step"}},
    onPage("first", "FIRST", 0),
    onPage("second", "SECOND", 1)};

const ms::ScreenPackage tabScreen{.id = "tabs", .surfaceWidth = 360, .surfaceHeight = 200, .nodes = tabNodes};
const ms::ScreenPackage pagerScreen{.id = "pager", .surfaceWidth = 360, .surfaceHeight = 200, .nodes = pagerNodes};

[[nodiscard]] std::optional<ms::PressAction> pressAt(const ms::ScreenPackage& screen, ms::NodeRect area, const ms::PageBinding& pages) {
    const auto press = ms::resolvePress(screen, area.x + area.width / 2, area.y + area.height / 2, ms::LockBinding::unbound(screen), {}, {}, {}, {}, {}, pages);
    return press.has_value() ? *press : std::nullopt;
}

const mdux::spec::Register pageBinding{
    "A page index outside the children is refused and never clamped",
    "evidence-unit",
    [] {
        return speclab::Test("medui-grouping-binding")
            .Given("a Tabs of three children", [] {})
            .When("pages are bound", [] {})
            .Then("only an index it has, once, on a node that pages, is accepted",
                  [] {
                      mdux::spec::Checks               checks;
                      const std::array<ms::PageSlot, 1> last{ms::PageSlot{.nodeId = "tabs", .page = 2}};
                      const std::array<ms::PageSlot, 1> past{ms::PageSlot{.nodeId = "tabs", .page = 3}};
                      const std::array<ms::PageSlot, 1> other{ms::PageSlot{.nodeId = "first", .page = 0}};
                      const std::array<ms::PageSlot, 2> twice{ms::PageSlot{.nodeId = "tabs", .page = 0}, ms::PageSlot{.nodeId = "tabs", .page = 1}};
                      checks.expect(ms::PageBinding::create(tabScreen, last).has_value(), "the last page binds");
                      const auto refused = [&](std::span<const ms::PageSlot> slots, ms::ScreenError error) {
                          const auto made = ms::PageBinding::create(tabScreen, slots);
                          return !made.has_value() && made.error() == error;
                      };
                      checks.expect(refused(past, ms::ScreenError::PageOutOfRange), "an index past the children");
                      checks.expect(refused(other, ms::ScreenError::UnknownPageNode), "a node that holds no page");
                      checks.expect(refused(twice, ms::ScreenError::DuplicatePageSlot), "two slots for one node");

                      const auto& spec = std::get<ms::PagedSpec>(pagerNodes[0].payload);
                      const auto  back = ms::pagerPage(spec, 0, false);
                      const auto  on   = ms::pagerPage(spec, 2, true);
                      checks.expect(!back.has_value() && back.error() == ms::ScreenError::PagerAtEnd, "no wrap before the first page");
                      checks.expect(!on.has_value() && on.error() == ms::ScreenError::PagerAtEnd, "no wrap after the last page");
                      checks.expect(ms::pagerPage(spec, 1, true) == 2U && ms::pagerPage(spec, 1, false) == 0U, "one page either way");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register hiddenPress{
    "A press or a focus step reaches only the page shown",
    "evidence-unit",
    [] {
        return speclab::Test("medui-grouping-press")
            .Given("two buttons of one rectangle on two pages", [] {})
            .When("the place is pressed and traversed under each binding", [] {})
            .Then("the shown page's control answers, and a hidden or unshown one never does",
                  [] {
                      mdux::spec::Checks checks;
                      const std::array<std::string_view, 3> expected{"first", "second", ""};
                      checks.expect(!pressAt(tabScreen, pageArea, {}).has_value(), "with no tab selected the place is empty");
                      for (std::uint32_t page = 0; page < 3; ++page) {
                          const std::array<ms::PageSlot, 1> slots{ms::PageSlot{.nodeId = "tabs", .page = page}};
                          const auto                        pages = ms::PageBinding::create(tabScreen, slots);
                          const auto                        press = pressAt(tabScreen, pageArea, *pages);
                          checks.expect((press ? press->nodeId : std::string_view{}) == expected[page], std::format("page {} answers", page));

                          ms::KeyboardOperator keyboard;
                          std::set<std::string_view> reached;
                          for (int step = 0; step < 8; ++step) {
                              keyboard.focusNext(tabScreen, ms::LockBinding::unbound(tabScreen), {}, {}, {}, *pages);
                              reached.insert(keyboard.focused());
                          }
                          checks.expect(reached.contains("first") == (page == 0) && reached.contains("second") == (page == 1),
                                        std::format("focus on page {} reaches only its control", page));

                          const auto tab = pressAt(tabScreen, ms::controlPressArea(tabNodes[0], page), *pages);
                          checks.expect(tab.has_value() && tab->nodeId == "tabs" && tab->option == page, "a tab press asks for that tab");
                      }
                      checks.expect(!pressAt(pagerScreen, ms::controlPressArea(pagerNodes[0], 1), {}).has_value(), "an unbound pager offers nothing");
                      const std::array<ms::PageSlot, 1> start{ms::PageSlot{.nodeId = "steps", .page = 0}};
                      const auto                        pages = ms::PageBinding::create(pagerScreen, start);
                      const auto                        next  = pressAt(pagerScreen, ms::controlPressArea(pagerNodes[0], 1), *pages);
                      checks.expect(next.has_value() && next->command == ms::SelectionCommand::NextPage, "next asks for the next page");
                      const auto previous = pressAt(pagerScreen, ms::controlPressArea(pagerNodes[0], 0), *pages);
                      checks.expect(previous.has_value() && previous->command == ms::SelectionCommand::PreviousPage,
                                    "previous resolves on the first page too; pagerPage() is what refuses it");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register pageCost{
    "A paged screen is charged its largest page",
    "evidence-unit",
    [] {
        return speclab::Test("medui-grouping-cost")
            .Given("a screen with one control on each of two pages", [] {})
            .When("its worst case is computed", [] {})
            .Then("the pages are not summed",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         whole  = ms::screenCost(tabScreen);
                      const auto         strip  = ms::nodeCost(tabNodes[0]);
                      const auto         button = ms::nodeCost(tabNodes[1]);
                      checks.expect(whole.vertices == strip.vertices + button.vertices, "the strip and one page");
                      checks.expect(whole.indices == strip.indices + button.indices, "in indices too");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
