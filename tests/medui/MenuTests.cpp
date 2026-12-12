// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `Menu` (#534): page binding, what a press resolves, paging and focus.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-071 Menus over the navigation graph, ADR-047 Paged tables and lists
// LLM: A row's rectangle is the same on every page, so what a press resolves is decided by the page bound.

import std;
import speclab;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 5> items{"STR-A", "STR-B", "STR-C", "STR-D", "STR-E"};
constexpr std::array<std::string_view, 5> targets{"home", "setup", "trend", "log", "about"};
constexpr ms::NodeRect                    menuArea{.x = 0, .y = 0, .width = 320, .height = 168};  // two rows and the strip

constexpr std::array<ms::CompiledNode, 1> menuNodes{
    ms::CompiledNode{.id = "menu", .bounds = menuArea, .payload = ms::MenuSpec{.itemKeys = items, .targets = targets, .rows = 2}}};

const ms::ScreenPackage menuScreen{.id = "menus", .surfaceWidth = 320, .surfaceHeight = 168, .nodes = menuNodes};

[[nodiscard]] std::optional<ms::PressAction> pressAt(ms::NodeRect area, const ms::PageBinding& pages) {
    const auto press =
        ms::resolvePress(menuScreen, area.x + area.width / 2, area.y + area.height / 2, ms::LockBinding::unbound(menuScreen), {}, {}, {}, {}, {}, pages);
    return press.has_value() ? *press : std::nullopt;
}

const mdux::spec::Register menuPresses{
    "A press on a menu row resolves to the screen of the item the bound page shows there",
    "evidence-unit",
    [] {
        return speclab::Test("medui-menu-press")
            .Given("a Menu of five items, two to a page", [] {})
            .When("its rows and paging buttons are pressed", [] {})
            .Then("each press names its target or its page, and nothing is clamped",
                  [] {
                      mdux::spec::Checks checks;
                      const auto&        spec = std::get<ms::MenuSpec>(menuNodes[0].payload);
                      checks.expect(ms::menuRows(5, menuArea.height) == 2 && ms::menuPaged(spec) && ms::menuPages(spec) == 3, "five items over three pages");

                      const auto first = pressAt(ms::menuRow(menuArea, 1), {});
                      checks.expect(first.has_value() && first->navigation.action == ms::NavigationAction::Show && first->navigation.target == "setup"
                                        && first->option == 1,
                                    "an unbound menu shows its first page");

                      const std::array<ms::PageSlot, 1> last{ms::PageSlot{.nodeId = "menu", .page = 2}};
                      const auto                        pages = ms::PageBinding::create(menuScreen, last);
                      checks.expect(pages.has_value(), "the last page binds");
                      const auto only = pressAt(ms::menuRow(menuArea, 0), pages.value_or(ms::PageBinding{}));
                      checks.expect(only.has_value() && only->navigation.target == "about" && only->option == 4, "its one item");
                      checks.expect(!pressAt(ms::menuRow(menuArea, 1), pages.value_or(ms::PageBinding{})).has_value(), "a row with no item resolves nothing");

                      const auto forward = pressAt(ms::pagerButton(menuArea, true), {});
                      checks.expect(forward.has_value() && forward->command == ms::SelectionCommand::NextPage && !forward->navigation.declared(),
                                    "a paging button asks for a page, not a screen");

                      const std::array<ms::PageSlot, 1> past{ms::PageSlot{.nodeId = "menu", .page = 3}};
                      checks.expect(!ms::PageBinding::create(menuScreen, past).has_value(), "a page past the last is refused");
                      const auto back = ms::menuPage(spec, 0, false);
                      const auto on   = ms::menuPage(spec, 2, true);
                      checks.expect(!back.has_value() && back.error() == ms::ScreenError::PagerAtEnd, "no wrap before the first page");
                      checks.expect(!on.has_value() && on.error() == ms::ScreenError::PagerAtEnd, "no wrap after the last page");
                      checks.expect(ms::menuPage(spec, 1, true) == 2U && ms::menuPage(spec, 1, false) == 0U, "one page either way");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register menuFocus{
    "The keyboard reaches a menu's rows and paging buttons, and activates what a press would",
    "unit",
    [] {
        return speclab::Test("medui-menu-focus")
            .Given("a Menu of five items, two to a page", [] {})
            .When("it is traversed", [] {})
            .Then("it has a stop per row and per button",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(ms::focusStopCount(menuNodes[0]) == 4, std::format("two rows and two buttons ({})", ms::focusStopCount(menuNodes[0])));
                      ms::KeyboardOperator keyboard;
                      keyboard.focusNext(menuScreen, ms::LockBinding::unbound(menuScreen));
                      keyboard.focusNext(menuScreen, ms::LockBinding::unbound(menuScreen));
                      checks.expect(keyboard.focused() == "menu" && keyboard.focusedOption() == 1, "the second row");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
