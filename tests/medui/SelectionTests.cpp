// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the list controls (#486): refusals, the view, drawing, press and keyboard.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-043 Selection from a closed list
// LLM: SelectionSpec in Schema.cppm and SelectionBinding in Screen.cppm. A value outside the list or above
//      max_selected is refused, unbound is not "the first entry", and an open list swallows every press
//      outside it except a CriticalButton's: those two are the safety rules, do not relax them.

import std;
import speclab;
import mdux.core.result;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr draw::DrawBudget budget{.maxVertices = 8192, .maxIndices = 12288, .maxCommands = 64};

constexpr std::array<std::string_view, 5> fiveKeys{"STR-1", "STR-2", "STR-3", "STR-4", "STR-5"};
constexpr std::array<std::string_view, 7> sevenKeys{"STR-1", "STR-2", "STR-3", "STR-4", "STR-5", "STR-6", "STR-7"};

constexpr ms::SelectionSpec dropdown{
    .kind        = ms::SelectionKind::Dropdown,
    .requirement = "REQ-DD",
    .source      = "panel.category",
    .colorToken  = "Theme.Colors.Title",
    .mode        = ms::SelectionMode::Single,
    .visibleRows = 3,
    .popup       = {0, 28, 200, 108},
    .keys        = fiveKeys
};
constexpr ms::SelectionSpec      items{.kind        = ms::SelectionKind::OptionList,
                                       .requirement = "REQ-OL",
                                       .source      = "panel.items",
                                       .colorToken  = "Theme.Colors.Title",
                                       .mode        = ms::SelectionMode::Multiple,
                                       .maxSelected = 2,
                                       .visibleRows = 3,
                                       .keys        = sevenKeys};
constexpr ms::SelectionSpec      wheel{.kind        = ms::SelectionKind::WheelPicker,
                                       .requirement = "REQ-WP",
                                       .source      = "panel.profile",
                                       .colorToken  = "Theme.Colors.Title",
                                       .mode        = ms::SelectionMode::Single,
                                       .visibleRows = 3,
                                       .keys        = fiveKeys};
constexpr ms::CriticalButtonSpec halt{.requirement = "REQ-HALT",
                                      .labelKey    = "STR-HALT",
                                      .colorToken  = "Theme.Colors.Title",
                                      .onPress     = ms::SystemEvent::TriggerHalt};

// The dropdown's list (y 28..136) opens over the option list; the halt button beside it stays clear.
constexpr std::array nodes{
    ms::CompiledNode{.id = "category",    .bounds = {0, 0, 200, 28}, .payload = dropdown},
    ms::CompiledNode{   .id = "items",  .bounds = {0, 32, 200, 108},    .payload = items},
    ms::CompiledNode{ .id = "profile", .bounds = {0, 144, 200, 132},    .payload = wheel},
    ms::CompiledNode{    .id = "halt",   .bounds = {210, 0, 60, 28},     .payload = halt},
};

constexpr std::array approvals{
    ms::TextPackageApproval{.locale = "en-US", .packageId = "selection-text", .packageSha256 = {1}}
};

constexpr ms::ScreenPackage screen{.id                    = "selections",
                                   .schemaVersion         = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth          = 270,
                                   .surfaceHeight         = 276,
                                   .approvedTextPackages  = approvals,
                                   .approvedImagePackages = {},
                                   .nodes                 = nodes,
                                   .budget                = budget};
static_assert(screen.validate().has_value(), "the reference screen must be one a device could hold");

/// A frame of the screen with `slots` bound, as the positions it recorded.
struct Frame {
    std::vector<draw::UiVertex>    vertices = std::vector<draw::UiVertex>(budget.maxVertices);
    std::vector<draw::Index>       indices  = std::vector<draw::Index>(budget.maxIndices);
    std::vector<draw::DrawCommand> commands = std::vector<draw::DrawCommand>(budget.maxCommands);
    std::size_t                    recorded = 0;
    std::uint32_t                  drawn    = 0;
    std::optional<ms::ScreenError> refused{};

    explicit Frame(std::span<const ms::SelectionSlot> slots, std::span<const ms::StateSlot> states = {}) {
        auto list    = draw::DrawList::create(vertices, indices, commands, budget);
        auto binding = ms::SelectionBinding::create(screen, slots);
        auto marks   = ms::StateBinding::create(screen, states);
        if (!list.has_value() || !binding.has_value() || !marks.has_value()) {
            throw std::runtime_error("the fixture frame cannot be set up");
        }
        const auto frame = ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, *marks, {}, {}, *binding);
        if (!frame.has_value()) {
            refused = frame.error();
            return;
        }
        recorded = list->vertices().size();
        drawn    = frame->selections;
    }

    [[nodiscard]] std::vector<std::pair<float, float>> shape() const {
        std::vector<std::pair<float, float>> result;
        for (std::size_t index = 0; index < recorded; ++index) {
            result.emplace_back(vertices[index].x, vertices[index].y);
        }
        return result;
    }
};

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen carrying a Dropdown, an OptionList, a WheelPicker and a CriticalButton", [] {})
        .When("they are bound, drawn or pressed", [] {})
        .Then("the selection rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

[[nodiscard]] std::optional<ms::ScreenError> refusalOf(std::initializer_list<ms::SelectionSlot> slots) {
    const std::vector<ms::SelectionSlot> held{slots};
    const auto                           bound = ms::SelectionBinding::create(screen, held);
    return bound.has_value() ? std::optional<ms::ScreenError>{} : std::optional{bound.error()};
}

const mdux::spec::Register refusals{"A selection outside the list, above its limit or a view the control has not is refused, never clamped",
                                    "evidence-unit",
                                    [] {
                                        return scenario("medui-selection-refusals", [](mdux::spec::Checks& checks) {
                                            using E = ms::ScreenError;
                                            checks.expect(refusalOf({
                                                              {.nodeId = "category", .selected = 1U << 5}
                                            })
                                                              == E::SelectionOutOfRange,
                                                          "past a dropdown's list");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "items", .selected = 1U << 7}
                                            })
                                                              == E::SelectionOutOfRange,
                                                          "past an option list");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "items", .selected = 0b111U}
                                            })
                                                              == E::SelectionTooMany,
                                                          "three of at most two");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "category", .selected = 0b11U}
                                            })
                                                              == E::SelectionTooMany,
                                                          "two on a single choice");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "profile", .selected = 0U}
                                            })
                                                              == E::SelectionOutOfRange,
                                                          "a wheel on nothing is left unbound");
                                            checks.expect(!refusalOf({
                                                                         {.nodeId = "items", .selected = 0U}
                                            })
                                                               .has_value(),
                                                          "nothing chosen among several is a value");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "items", .first = 2}
                                            })
                                                              == E::SelectionPageInvalid,
                                                          "not a page boundary");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "items", .first = 9}
                                            })
                                                              == E::SelectionPageInvalid,
                                                          "past the last page");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "profile", .first = 3}
                                            })
                                                              == E::SelectionPageInvalid,
                                                          "a wheel has no pages");
                                            checks.expect(refusalOf({
                                                              {.nodeId = "items", .open = true}
                                            })
                                                              == E::SelectionOpenInvalid,
                                                          "only a Dropdown opens");
                                            checks.expect(refusalOf({{.nodeId = "halt"}}) == E::UnknownSelectionNode, "not a selection control");
                                            checks.expect(refusalOf({{.nodeId = "items"}, {.nodeId = "items"}}) == E::DuplicateSelection, "one node twice");

                                            // A slot changed after create() is refused by render(), which draws nothing.
                                            std::array<ms::SelectionSlot, 1> slots{
                                                ms::SelectionSlot{.nodeId = "items", .selected = 1U}
                                            };
                                            const auto                     binding = ms::SelectionBinding::create(screen, slots);
                                            std::vector<draw::UiVertex>    vertices(budget.maxVertices);
                                            std::vector<draw::Index>       indices(budget.maxIndices);
                                            std::vector<draw::DrawCommand> commands(budget.maxCommands);
                                            auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
                                            checks.expect(binding.has_value() && list.has_value(), "the fixture binds");
                                            if (!binding || !list) {
                                                return;
                                            }
                                            slots[0].selected = 0b111U;
                                            const auto frame  = ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding);
                                            checks.expect(!frame && frame.error() == E::SelectionTooMany && list->vertices().empty(),
                                                          "a refused frame reaches no pixel");
                                        });
                                    }};

const mdux::spec::Register payloads{
    "A compiled list with inconsistent rows, a misplaced or covering popup, or too little room is refused",
    "evidence-unit",
    [] {
        return scenario("medui-selection-payloads", [](mdux::spec::Checks& checks) {
            using E             = ms::SchemaError;
            const auto rejected = [](ms::SelectionSpec spec, ms::NodeRect bounds, ms::NodeRect other = {210, 200, 40, 40}) {
                const std::array<ms::CompiledNode, 2> two{
                    ms::CompiledNode{.id = "c", .bounds = bounds, .payload = spec},
                    ms::CompiledNode{.id = "h",  .bounds = other, .payload = halt}
                };
                ms::ScreenPackage candidate = screen;
                candidate.nodes             = two;
                const auto valid            = candidate.validate();
                return valid.has_value() ? std::optional<ms::SchemaError>{} : std::optional{valid.error()};
            };
            const ms::NodeRect node{0, 0, 200, 28};
            checks.expect(!rejected(dropdown, node).has_value(), "the reference dropdown");
            ms::SelectionSpec moved = dropdown;
            moved.popup.y           = 40;
            checks.expect(rejected(moved, node) == E::SelectionPopupMisplaced, "a popup the node does not put there");
            checks.expect(rejected(dropdown, node, {0, 100, 40, 40}) == E::SelectionPopupCovers, "a popup over a critical button");
            ms::SelectionSpec even = wheel;
            even.visibleRows       = 4;
            checks.expect(rejected(even, {0, 0, 200, 150}) == E::SelectionRowsInconsistent, "an even wheel");
            ms::SelectionSpec limit = items;
            limit.maxSelected       = 8;
            checks.expect(rejected(limit, {0, 0, 200, 108}) == E::SelectionRowsInconsistent, "a limit above the options");
            checks.expect(rejected(items, {0, 0, 200, 90}) == E::SelectionTooSmall, "rows lower than a mark");
            static constexpr std::array<std::string_view, 2> twice{"STR-1", "STR-1"};
            ms::SelectionSpec                                repeated = items;
            repeated.keys                                             = twice;
            repeated.maxSelected                                      = 1;
            checks.expect(rejected(repeated, {0, 0, 200, 108}) == E::DuplicateChoiceKey, "an option twice");
            checks.expect(!ms::dropdownPopup({0, 100, 100, 28}, 5, 8, 276).has_value(), "no room below or above");
            checks.expect(ms::dropdownPopup({0, 240, 100, 28}, 5, 3, 276) == ms::NodeRect{0, 132, 100, 108}, "above when below is short");
        });
    }};

const mdux::spec::Register shapes{"Unbound shows no selection, and each value and page is its own shape", "evidence-unit", [] {
                                      return scenario("medui-selection-shapes", [](mdux::spec::Checks& checks) {
                                          const Frame unbound{{}};
                                          checks.expect(!unbound.refused && unbound.drawn == 0 && unbound.recorded > 0, "unbound controls still draw");
                                          std::vector<std::vector<std::pair<float, float>>> seen{unbound.shape()};
                                          const auto distinct = [&](std::initializer_list<ms::SelectionSlot> slots, std::string_view what) {
                                              const std::vector<ms::SelectionSlot> held{slots};
                                              const Frame                          frame{held};
                                              checks.expect(!frame.refused, std::format("{} draws", what));
                                              checks.expect(!std::ranges::contains(seen, frame.shape()), std::format("{} is a shape of its own", what));
                                              seen.push_back(frame.shape());
                                          };
                                          distinct(
                                              {
                                                  {.nodeId = "items", .selected = 1U}
                                          },
                                              "the first entry chosen");
                                          distinct(
                                              {
                                                  {.nodeId = "items", .selected = 0U}
                                          },
                                              "nothing chosen");
                                          distinct(
                                              {
                                                  {.nodeId = "items", .first = 3}
                                          },
                                              "the middle page");
                                          distinct(
                                              {
                                                  {.nodeId = "items", .first = 6}
                                          },
                                              "the last page");
                                          distinct(
                                              {
                                                  {.nodeId = "profile", .selected = 1U}
                                          },
                                              "the wheel on its first entry");
                                          distinct(
                                              {
                                                  {.nodeId = "profile", .selected = 1U << 4}
                                          },
                                              "the wheel on its last");
                                          distinct(
                                              {
                                                  {.nodeId = "category", .open = true}
                                          },
                                              "the open list");
                                          distinct(
                                              {
                                                  {.nodeId = "category", .selected = 1U << 4, .first = 3, .open = true}
                                          },
                                              "its second page with a choice");

                                          // The open list is drawn after every node, so nothing paints over it.
                                          const std::array<ms::SelectionSlot, 1> open{
                                              ms::SelectionSlot{.nodeId = "category", .open = true}
                                          };
                                          const Frame frame{open};
                                          const auto  shape = frame.shape();
                                          checks.expect(!shape.empty() && shape.back().second <= 136.0F && shape.back().second >= 28.0F,
                                                        "the last primitive is the list's frame");
                                      });
                                  }};

const mdux::spec::Register paging{
    "Pages and wheel steps move by their own unit and are refused at either end",
    "evidence-unit",
    [] {
        return scenario("medui-selection-paging", [](mdux::spec::Checks& checks) {
            const auto first = ms::selectionPage(items, 0, true);
            const auto last  = ms::selectionPage(items, 3, true);
            checks.expect(first && *first == 3 && last && *last == 6, "forward by visible_rows");
            const auto past   = ms::selectionPage(items, 6, true);
            const auto before = ms::selectionPage(items, 0, false);
            checks.expect(!past && past.error() == ms::ScreenError::SelectionAtEnd && !before && before.error() == ms::ScreenError::SelectionAtEnd,
                          "refused at the ends");

            const auto up = ms::selectionStepped(wheel, 1U << 2, true);
            checks.expect(up && *up == 1U << 3, "one row forward");
            const auto none = ms::selectionStepped(wheel, std::nullopt, true);
            checks.expect(none && *none == 1U, "from no selection, forward is the row shown under the centre");
            checks.expect(!ms::selectionStepped(wheel, std::nullopt, false).has_value(), "and backward is nothing");
            checks.expect(!ms::selectionStepped(wheel, 1U << 4, true).has_value() && !ms::selectionStepped(wheel, 1U, false).has_value(), "no wrap");

            const auto added = ms::selectionChosen(items, 1U, 1);
            const auto taken = ms::selectionChosen(items, 0b11U, 0);
            const auto over  = ms::selectionChosen(items, 0b11U, 2);
            const auto only  = ms::selectionChosen(wheel, 1U, 3);
            checks.expect(added && *added == 0b11U && taken && *taken == 0b10U && only && *only == 1U << 3, "toggle among several, replace among one");
            checks.expect(!over && over.error() == ms::ScreenError::SelectionTooMany, "a third entry is refused");
            checks.expect(!ms::selectionChosen(items, std::nullopt, 7).has_value(), "no eighth entry");
        });
    }};

[[nodiscard]] std::optional<ms::PressAction> at(std::int32_t x, std::int32_t y, std::span<const ms::SelectionSlot> slots = {}) {
    const auto binding = ms::SelectionBinding::create(screen, slots);
    const auto press   = ms::resolvePress(screen, x, y, ms::LockBinding::unbound(screen), binding.value_or(ms::SelectionBinding{}));
    return press.has_value() ? *press : std::optional<ms::PressAction>{};
}

const mdux::spec::Register pointer{
    "Open, choose and cancel: an open list takes every press but a critical one, and a release elsewhere activates nothing",
    "evidence-unit",
    [] {
        return scenario("medui-selection-pointer", [](mdux::spec::Checks& checks) {
            using C           = ms::SelectionCommand;
            const auto opened = at(100, 10);
            checks.expect(opened && opened->command == C::Open && opened->nodeId == "category" && opened->requirement == "REQ-DD"
                              && opened->source == "panel.category",
                          "a press on the face opens");

            const std::array<ms::SelectionSlot, 1> open{
                ms::SelectionSlot{.nodeId = "category", .selected = 1U, .open = true}
            };
            const auto chosen = at(100, 60, open);
            checks.expect(chosen && chosen->command == C::Choose && chosen->option == 1 && chosen->nodeId == "category",
                          "the second row of the list, not the option list beneath it");
            const auto next = at(150, 120, open);
            checks.expect(next && next->command == C::NextPage, "the list pages");
            for (const auto& [x, y] : {
                     std::pair{100,  10},
                     std::pair{100, 200},
                     std::pair{250, 200}
            }) {
                const auto cancel = at(x, y, open);
                checks.expect(cancel && cancel->command == C::Cancel && cancel->nodeId == "category", std::format("({}, {}) cancels", x, y));
            }
            const std::array<ms::SelectionSlot, 1> lastPage{
                ms::SelectionSlot{.nodeId = "category", .first = 3, .open = true}
            };
            checks.expect(!at(100, 100, lastPage).has_value(), "an empty row inside the list does nothing, and does not close it");
            const auto spent = at(150, 120, lastPage);
            checks.expect(spent && spent->command == C::NextPage && !ms::selectionPage(dropdown, 3, true).has_value(),
                          "a spent button asks, and the page helper refuses");
            const auto critical = at(220, 10, open);
            checks.expect(critical && critical->nodeId == "halt" && critical->event == ms::SystemEvent::TriggerHalt, "a critical press is never swallowed");

            const auto page = at(150, 130);
            checks.expect(page && page->nodeId == "items" && page->command == C::NextPage, "the option list's pager");
            const std::array<ms::SelectionSlot, 1> second{
                ms::SelectionSlot{.nodeId = "items", .first = 6}
            };
            const auto seventh = at(100, 40, second);
            checks.expect(seventh && seventh->command == C::Choose && seventh->option == 6, "a row chooses the option its page shows");
            checks.expect(!at(100, 70, second).has_value(), "an empty row of the last page chooses nothing");

            const auto back    = at(100, 150);
            const auto forward = at(100, 270);
            checks.expect(back && back->command == C::StepBack && forward && forward->command == C::StepForward, "the wheel's two buttons");
            checks.expect(!at(100, 180).has_value() && !at(100, 240).has_value(), "a wheel row is not pressed");

            const auto activates = [&](std::pair<int, int> down, std::pair<int, int> up) {
                ms::PressLatch latch;
                if (const auto armed = at(down.first, down.second, open)) {
                    latch.arm(armed->nodeId, armed->option);
                }
                const auto released = at(up.first, up.second, open);
                return latch.release(released ? released->nodeId : std::string_view{}, released ? released->option : 0U);
            };
            checks.expect(activates({100, 60}, {120, 62}), "released over the armed row");
            checks.expect(!activates({100, 60}, {100, 90}), "released over another row");
            checks.expect(!activates({100, 60}, {100, 200}), "released outside the list");
        });
    }};

const mdux::spec::Register mutatedViews{"A view changed after it was bound is refused by every input path, not read as something else", "evidence-unit", [] {
                                            return scenario("medui-selection-mutated-input", [](mdux::spec::Checks& checks) {
                                                constexpr ms::KeyEvent           down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                                                constexpr ms::KeyEvent           up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                                                std::array<ms::SelectionSlot, 2> slots{
                                                    ms::SelectionSlot{.nodeId = "items"},
                                                    ms::SelectionSlot{.nodeId = "category", .open = true}
                                                };
                                                const auto binding = ms::SelectionBinding::create(screen, slots);
                                                checks.expect(binding.has_value(), "binds");
                                                if (!binding) {
                                                    return;
                                                }
                                                slots[0].first   = 1;  // no page starts there
                                                const auto press = ms::resolvePress(screen, 100, 60, ms::LockBinding::unbound(screen), *binding);
                                                checks.expect(!press && press.error() == ms::ScreenError::SelectionPageInvalid, "the pointer is refused");
                                                ms::KeyboardOperator keys;
                                                keys.focusNext(screen, ms::LockBinding::unbound(screen), {}, *binding);
                                                (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen), {}, *binding);
                                                const auto enter = keys.enterUp(screen, up, ms::LockBinding::unbound(screen), {}, *binding);
                                                checks.expect(!enter && enter.error() == ms::ScreenError::SelectionPageInvalid, "Enter is refused");
                                                const auto escape = keys.escape(screen,
                                                                                {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel},
                                                                                *binding,
                                                                                ms::LockBinding::unbound(screen));
                                                checks.expect(!escape && escape.error() == ms::ScreenError::SelectionPageInvalid, "Escape is refused");
                                                slots[0].first   = 0;
                                                slots[0].nodeId  = "profile";  // another control's view, which render() refuses
                                                const auto moved = ms::resolvePress(screen, 100, 60, ms::LockBinding::unbound(screen), *binding);
                                                checks.expect(!moved && moved.error() == ms::ScreenError::SlotRetargeted, "a retargeted slot");
                                                slots[0].nodeId = "items";
                                                slots[0].open   = true;
                                                const auto two  = ms::resolvePress(screen, 100, 60, ms::LockBinding::unbound(screen), *binding);
                                                checks.expect(!two && two.error() == ms::ScreenError::SelectionOpenInvalid, "a list that cannot open");
                                            });
                                        }};

const mdux::spec::Register keyboard{"The keyboard stops on the parts shown, stays in an open list, and Escape cancels it", "evidence-unit", [] {
                                        return scenario("medui-selection-keyboard", [](mdux::spec::Checks& checks) {
                                            constexpr ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                                            constexpr ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                                            const auto             walk = [&](const ms::SelectionBinding& view, std::size_t count) {
                                                ms::KeyboardOperator                                    keys;
                                                std::vector<std::pair<std::string_view, std::uint32_t>> stops;
                                                for (std::size_t index = 0; index < count; ++index) {
                                                    keys.focusNext(screen, ms::LockBinding::unbound(screen), {}, view);
                                                    stops.emplace_back(keys.focused(), keys.focusedOption());
                                                }
                                                return stops;
                                            };
                                            using Stops = std::vector<std::pair<std::string_view, std::uint32_t>>;
                                            const Stops closed{
                                                {"category", 7},
                                                {   "items", 0},
                                                {   "items", 1},
                                                {   "items", 2},
                                                {   "items", 7},
                                                {   "items", 8},
                                                { "profile", 5},
                                                { "profile", 6},
                                                {    "halt", 0},
                                                {"category", 7}
                                            };
                                            checks.expect(walk({}, closed.size()) == closed, "closed: face, rows, pager, wheel buttons, critical");

                                            const std::array<ms::SelectionSlot, 1> slots{
                                                ms::SelectionSlot{.nodeId = "category", .open = true}
                                            };
                                            const auto open = ms::SelectionBinding::create(screen, slots);
                                            checks.expect(open.has_value(), "the open view binds");
                                            if (!open) {
                                                return;
                                            }
                                            const Stops inside{
                                                {"category", 0},
                                                {"category", 1},
                                                {"category", 2},
                                                {"category", 5},
                                                {"category", 6},
                                                {"category", 7},
                                                {    "halt", 0},
                                                {"category", 0}
                                            };
                                            checks.expect(walk(*open, inside.size()) == inside, "open: the list and the critical control only");

                                            ms::KeyboardOperator keys;
                                            keys.focusNext(screen, ms::LockBinding::unbound(screen), {}, *open);
                                            keys.focusNext(screen, ms::LockBinding::unbound(screen), {}, *open);
                                            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen), {}, *open);
                                            const auto chosen = keys.enterUp(screen, up, ms::LockBinding::unbound(screen), {}, *open);
                                            checks.expect(chosen && *chosen && (**chosen).command == ms::SelectionCommand::Choose && (**chosen).option == 1,
                                                          "Enter chooses");
                                            const auto cancelled = keys.escape(screen,
                                                                               {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel},
                                                                               *open,
                                                                               ms::LockBinding::unbound(screen));
                                            checks.expect(cancelled && *cancelled && (**cancelled).command == ms::SelectionCommand::Cancel
                                                              && keys.focused() == "category" && keys.focusedOption() == 7,
                                                          "Escape cancels and returns to the face");
                                            const auto idle = keys.escape(screen,
                                                                          {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel},
                                                                          {},
                                                                          ms::LockBinding::unbound(screen));
                                            checks.expect(idle && !*idle, "Escape with nothing open asks nothing");
                                        });
                                    }};

const mdux::spec::Register marks{
    "A focus mark is drawn on the row it is about, in the open list too",
    "evidence-unit",
    [] {
        return scenario("medui-selection-focus-mark", [](mdux::spec::Checks& checks) {
            const std::array<ms::SelectionSlot, 1> open{
                ms::SelectionSlot{.nodeId = "category", .open = true}
            };
            const std::array<ms::StateSlot, 1> focus{
                ms::StateSlot{.nodeId = "category", .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused), .option = 1}
            };
            const Frame plain{open};
            const Frame marked{open, focus};
            checks.expect(!marked.refused && marked.recorded > plain.recorded, "a mark is drawn");
            const auto all = marked.shape();
            float      top = 1000.0F, bottom = -1000.0F;
            for (std::size_t index = plain.recorded; index < all.size(); ++index) {
                top    = std::min(top, all[index].second);
                bottom = std::max(bottom, all[index].second);
            }
            checks.expect(top >= 56.0F && bottom <= 84.0F && bottom > top, std::format("on the second row, got {} to {}", top, bottom));

            const std::array<ms::StateSlot, 1> hidden{
                ms::StateSlot{.nodeId = "items", .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused), .option = 4}
            };
            checks.expect(Frame{{}, hidden}.refused == ms::ScreenError::SelectionOutOfRange, "a row of another page cannot be marked");
        });
    }};

}  // namespace
