// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the five choice controls (#449): refusals, drawing, press and keyboard.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-018 Bounded input, application update order and action policy
// LLM: ChoiceSpec in Schema.cppm and ChoiceBinding in Screen.cppm. "Unbound" and "off" must draw
//      different shapes, a value outside the set is refused rather than clamped, and a release over
//      another option of the same control activates nothing.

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

constexpr draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64};

constexpr std::array<std::string_view, 1> oneKey{"STR-A"};
constexpr std::array<std::string_view, 2> twoKeys{"STR-OFF", "STR-ON"};
constexpr std::array<std::string_view, 3> threeKeys{"STR-1", "STR-2", "STR-3"};

[[nodiscard]] constexpr ms::ChoiceSpec
choice(ms::ChoiceKind kind, std::span<const std::string_view> keys, ms::Orientation orientation = ms::Orientation::Unspecified) noexcept {
    return {.kind = kind, .requirement = "REQ-CH", .source = "panel.value", .colorToken = "Theme.Colors.Title", .orientation = orientation, .keys = keys};
}

constexpr std::array nodes{
    ms::CompiledNode{.id = "lock", .bounds = {0, 0, 100, 28}, .payload = choice(ms::ChoiceKind::Checkbox, oneKey)},
    ms::CompiledNode{.id = "lamp", .bounds = {0, 30, 100, 28}, .payload = choice(ms::ChoiceKind::Switch, twoKeys)},
    ms::CompiledNode{.id = "mode", .bounds = {0, 60, 100, 84}, .payload = choice(ms::ChoiceKind::RadioGroup, threeKeys, ms::Orientation::Vertical)},
    ms::CompiledNode{.id = "view", .bounds = {0, 150, 99, 40}, .payload = choice(ms::ChoiceKind::SegmentedControl, threeKeys)},
    ms::CompiledNode{.id = "frozen", .bounds = {0, 195, 40, 40}, .payload = choice(ms::ChoiceKind::ToggleButton, oneKey)},
};

constexpr std::array approvals{
    ms::TextPackageApproval{.locale = "en-US", .packageId = "choice-text", .packageSha256 = {1}}
};

constexpr ms::ScreenPackage screen{.id                    = "choices",
                                   .schemaVersion         = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth          = 100,
                                   .surfaceHeight         = 240,
                                   .approvedTextPackages  = approvals,
                                   .approvedImagePackages = {},
                                   .nodes                 = nodes,
                                   .budget                = budget};
static_assert(screen.validate().has_value(), "the reference screen must be one a device could hold");

/// A frame of the screen with `slots` bound, as the vertices it recorded.
struct Frame {
    std::vector<draw::UiVertex>    vertices = std::vector<draw::UiVertex>(budget.maxVertices);
    std::vector<draw::Index>       indices  = std::vector<draw::Index>(budget.maxIndices);
    std::vector<draw::DrawCommand> commands = std::vector<draw::DrawCommand>(budget.maxCommands);
    std::size_t                    recorded = 0;
    std::uint32_t                  drawn    = 0;
    std::optional<ms::ScreenError> refused{};

    explicit Frame(std::span<const ms::ChoiceSlot> slots) {
        auto list    = draw::DrawList::create(vertices, indices, commands, budget);
        auto binding = ms::ChoiceBinding::create(screen, slots);
        if (!list.has_value() || !binding.has_value()) {
            throw std::runtime_error("the fixture frame cannot be set up");
        }
        const auto frame = ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding);
        if (!frame.has_value()) {
            refused = frame.error();
            return;
        }
        recorded = list->vertices().size();
        drawn    = frame->choices;
    }

    /// The positions recorded, which is the shape: equal colours would not make two shapes equal.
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
        .Given("a screen carrying the five choice controls", [] {})
        .When("they are bound, drawn or pressed", [] {})
        .Then("the choice rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{"A choice value outside what its control can take is refused, never clamped", "evidence-unit", [] {
                                        return scenario("medui-choice-refusals", [](mdux::spec::Checks& checks) {
                                            const auto refusal = [](std::vector<ms::ChoiceSlot> slots) {
                                                const auto bound = ms::ChoiceBinding::create(screen, slots);
                                                return bound.has_value() ? std::optional<ms::ScreenError>{} : std::optional{bound.error()};
                                            };
                                            for (const auto& [id, first] : std::initializer_list<std::pair<std::string_view, std::uint32_t>>{
                                                     {  "lock", 2},
                                                     {  "lamp", 2},
                                                     {  "mode", 3},
                                                     {  "view", 3},
                                                     {"frozen", 2}
                                            }) {
                                                checks.expect(refusal({
                                                                  {.nodeId = id, .value = first}
                                                })
                                                                  == ms::ScreenError::ChoiceOutOfRange,
                                                              std::format("{} takes no {}", id, first));
                                                checks.expect(!refusal({
                                                                           {.nodeId = id, .value = first - 1}
                                                })
                                                                   .has_value(),
                                                              std::format("{} takes {}", id, first - 1));
                                            }
                                            checks.expect(refusal({
                                                              {.nodeId = "absent", .value = 0}
                                            })
                                                              == ms::ScreenError::UnknownChoiceNode,
                                                          "an unknown node");
                                            checks.expect(refusal({
                                                              {.nodeId = "lock", .value = 0},
                                                              {.nodeId = "lock", .value = 1}
                                            })
                                                              == ms::ScreenError::DuplicateChoice,
                                                          "one node twice");

                                            // A slot changed after create() is refused by render(), which draws nothing.
                                            std::array<ms::ChoiceSlot, 1> slots{
                                                ms::ChoiceSlot{.nodeId = "mode", .value = 0}
                                            };
                                            const auto                     binding = ms::ChoiceBinding::create(screen, slots);
                                            std::vector<draw::UiVertex>    vertices(budget.maxVertices);
                                            std::vector<draw::Index>       indices(budget.maxIndices);
                                            std::vector<draw::DrawCommand> commands(budget.maxCommands);
                                            auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
                                            checks.expect(binding.has_value() && list.has_value(), "the fixture binds");
                                            if (!binding || !list) {
                                                return;
                                            }
                                            slots[0].value   = 7;
                                            const auto frame = ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding);
                                            checks.expect(!frame.has_value() && frame.error() == ms::ScreenError::ChoiceOutOfRange && list->vertices().empty(),
                                                          "an out-of-range value reaches no pixel");
                                        });
                                    }};

const mdux::spec::Register payloads{
    "A compiled choice control with the wrong number of keys, a repeated key or no requirement is refused",
    "evidence-unit",
    [] {
        return scenario("medui-choice-payloads", [](mdux::spec::Checks& checks) {
            static constexpr std::array<std::string_view, 2> repeated{"STR-1", "STR-1"};
            static constexpr std::array<std::string_view, 9> nine{"1", "2", "3", "4", "5", "6", "7", "8", "9"};
            const auto                                       rejected = [](ms::ChoiceSpec spec, ms::NodeRect bounds = {0, 0, 100, 40}) {
                const std::array<ms::CompiledNode, 1> one{
                    ms::CompiledNode{.id = "c", .bounds = bounds, .payload = spec}
                };
                ms::ScreenPackage candidate = screen;
                candidate.nodes             = one;
                candidate.surfaceWidth      = 1000;
                const auto valid            = candidate.validate();
                return valid.has_value() ? std::optional<ms::SchemaError>{} : std::optional{valid.error()};
            };
            checks.expect(rejected(choice(ms::ChoiceKind::Switch, oneKey)) == ms::SchemaError::ChoiceKeyCount, "a switch with one state");
            checks.expect(rejected(choice(ms::ChoiceKind::Switch, threeKeys)) == ms::SchemaError::ChoiceKeyCount, "a switch with three");
            checks.expect(rejected(choice(ms::ChoiceKind::SegmentedControl, nine), {0, 0, 900, 40}) == ms::SchemaError::ChoiceKeyCount, "nine options");
            checks.expect(rejected(choice(ms::ChoiceKind::SegmentedControl, repeated)) == ms::SchemaError::DuplicateChoiceKey, "an option twice");
            checks.expect(rejected(choice(ms::ChoiceKind::SegmentedControl, threeKeys), {0, 0, 50, 40}) == ms::SchemaError::ChoiceCellTooSmall,
                          "options too narrow to press");
            ms::ChoiceSpec untraced = choice(ms::ChoiceKind::Checkbox, oneKey);
            untraced.requirement    = {};
            checks.expect(rejected(untraced).has_value(), "no requirement");
        });
    }};

const mdux::spec::Register shapes{"Unbound, off and on are three different shapes on every control", "evidence-unit", [] {
                                      return scenario("medui-choice-shapes", [](mdux::spec::Checks& checks) {
                                          const Frame unbound{{}};
                                          checks.expect(!unbound.refused && unbound.recorded > 0 && unbound.drawn == 0,
                                                        "unbound controls still draw their faces");
                                          for (const std::string_view id : {"lock", "lamp", "mode", "view", "frozen"}) {
                                              const std::array<ms::ChoiceSlot, 1> off{
                                                  ms::ChoiceSlot{.nodeId = id, .value = 0}
                                              };
                                              const std::array<ms::ChoiceSlot, 1> on{
                                                  ms::ChoiceSlot{.nodeId = id, .value = 1}
                                              };
                                              const Frame first{off};
                                              const Frame second{on};
                                              checks.expect(!first.refused && !second.refused && first.drawn == 1, std::format("{} draws", id));
                                              checks.expect(first.shape() != unbound.shape(), std::format("{}: off is not unbound", id));
                                              checks.expect(first.shape() != second.shape(), std::format("{}: the two values differ in shape", id));
                                          }
                                      });
                                  }};

/// What a press at `y` (and `x`) resolves to.
[[nodiscard]] std::optional<ms::PressAction> at(std::int32_t x, std::int32_t y) {
    const auto press = ms::resolvePress(screen, x, y, ms::LockBinding::unbound(screen));
    return press.has_value() ? *press : std::optional<ms::PressAction>{};
}

const mdux::spec::Register pointer{"A press resolves node, option and source, and a release elsewhere activates nothing", "evidence-unit", [] {
                                       return scenario("medui-choice-pointer", [](mdux::spec::Checks& checks) {
                                           const auto second = at(50, 100);
                                           checks.expect(second && second->nodeId == "mode" && second->option == 1 && second->source == "panel.value"
                                                             && second->requirement == "REQ-CH" && !second->event,
                                                         "the second radio option");
                                           const auto third = at(98, 170);
                                           checks.expect(third && third->nodeId == "view" && third->option == 2, "the third segment, to its last pixel");
                                           const auto box = at(99, 0);
                                           checks.expect(box && box->nodeId == "lock" && box->option == 0, "a boolean control has one option");
                                           checks.expect(!at(99, 170).has_value(), "beside the segments is nothing");

                                           const auto activates = [](std::pair<std::int32_t, std::int32_t> down, std::pair<std::int32_t, std::int32_t> up) {
                                               ms::PressLatch latch;
                                               const auto     armed = at(down.first, down.second);
                                               if (armed) {
                                                   latch.arm(armed->nodeId, armed->option);
                                               }
                                               const auto released = at(up.first, up.second);
                                               return latch.release(released ? released->nodeId : std::string_view{}, released ? released->option : 0U);
                                           };
                                           checks.expect(activates({50, 100}, {60, 110}), "released over the armed option");
                                           checks.expect(!activates({50, 100}, {50, 70}), "released over another option of the same group");
                                           checks.expect(!activates({50, 100}, {50, 170}), "released over another control");
                                           checks.expect(!activates({10, 170}, {99, 170}), "released outside");
                                       });
                                   }};

const mdux::spec::Register keyboard{"The keyboard stops on every option, in order, and Enter activates the focused one", "evidence-unit", [] {
                                        return scenario("medui-choice-keyboard", [](mdux::spec::Checks& checks) {
                                            constexpr ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                                            constexpr ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                                            const std::vector<std::pair<std::string_view, std::uint32_t>> stops{
                                                {  "lock", 0},
                                                {  "lamp", 0},
                                                {  "mode", 0},
                                                {  "mode", 1},
                                                {  "mode", 2},
                                                {  "view", 0},
                                                {  "view", 1},
                                                {  "view", 2},
                                                {"frozen", 0}
                                            };
                                            ms::KeyboardOperator keys;
                                            for (const auto& [id, option] : stops) {
                                                keys.focusNext(screen, ms::LockBinding::unbound(screen));
                                                checks.expect(keys.focused() == id && keys.focusedOption() == option,
                                                              std::format("forward to {} option {}", id, option));
                                                (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
                                                const auto action = keys.enterUp(screen, up, ms::LockBinding::unbound(screen));
                                                checks.expect(action && *action && (**action).nodeId == id && (**action).option == option,
                                                              std::format("Enter on {} {}", id, option));
                                            }
                                            for (const auto& [id, option] : stops | std::views::reverse | std::views::drop(1)) {
                                                keys.focusPrevious(screen, ms::LockBinding::unbound(screen));
                                                checks.expect(keys.focused() == id && keys.focusedOption() == option,
                                                              std::format("back to {} option {}", id, option));
                                            }

                                            keys.focus(screen, "mode", ms::LockBinding::unbound(screen));
                                            keys.focusNext(screen, ms::LockBinding::unbound(screen));
                                            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
                                            keys.focusNext(screen, ms::LockBinding::unbound(screen));
                                            const auto moved = keys.enterUp(screen, up, ms::LockBinding::unbound(screen));
                                            checks.expect(moved && !*moved, "moving to another option withdraws the arm");
                                        });
                                    }};

const mdux::spec::Register focusedOption{
    "A focus or press mark is drawn on the option it is about, and nowhere else in the group",
    "evidence-unit",
    [] {
        return scenario("medui-choice-focus-mark", [](mdux::spec::Checks& checks) {
            // The vertices a state adds to the unmarked frame, as their vertical extent.
            const auto markedRows = [&](std::uint8_t option) {
                const std::array<ms::StateSlot, 1> slots{
                    ms::StateSlot{.nodeId = "mode", .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused), .option = option}
                };
                const auto                     states = ms::StateBinding::create(screen, slots);
                const Frame                    plain{{}};
                std::vector<draw::UiVertex>    vertices(budget.maxVertices);
                std::vector<draw::Index>       indices(budget.maxIndices);
                std::vector<draw::DrawCommand> commands(budget.maxCommands);
                auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
                if (!states || !list || !ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, *states)) {
                    return std::pair{0.0F, 0.0F};
                }
                std::multiset<std::pair<float, float>> unmarked;
                for (const auto& [x, y] : plain.shape()) {
                    unmarked.emplace(x, y);
                }
                float top    = 1000.0F;
                float bottom = -1000.0F;
                for (const draw::UiVertex& vertex : list->vertices()) {
                    if (const auto found = unmarked.find({vertex.x, vertex.y}); found != unmarked.end()) {
                        unmarked.erase(found);
                        continue;
                    }
                    top    = std::min(top, vertex.y);
                    bottom = std::max(bottom, vertex.y);
                }
                return std::pair{top, bottom};
            };
            for (std::uint8_t option = 0; option < 3; ++option) {
                const auto  rows = markedRows(option);
                const float from = 60.0F + 28.0F * static_cast<float>(option);
                checks.expect(rows.first >= from && rows.second <= from + 28.0F && rows.second > rows.first,
                              std::format("option {} is marked from {} to {}", option, rows.first, rows.second));
            }

            const auto refusal = [](std::string_view id, ms::InteractionState state, std::uint8_t option) {
                const std::array<ms::StateSlot, 1> slots{
                    ms::StateSlot{.nodeId = id, .interaction = static_cast<std::uint8_t>(state), .option = option}
                };
                const auto bound = ms::StateBinding::create(screen, slots);
                return bound.has_value() ? std::optional<ms::ScreenError>{} : std::optional{bound.error()};
            };
            checks.expect(refusal("mode", ms::InteractionState::Focused, 3) == ms::ScreenError::ChoiceOutOfRange, "no fourth option");
            checks.expect(refusal("mode", ms::InteractionState::Disabled, 1) == ms::ScreenError::StateNotApplicable, "disabled is the control's");
            checks.expect(refusal("lock", ms::InteractionState::Focused, 1) == ms::ScreenError::StateNotApplicable, "a boolean has no options");
        });
    }};

}  // namespace
