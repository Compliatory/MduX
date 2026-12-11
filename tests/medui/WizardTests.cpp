// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `Wizard` and `Checklist` (#535): no input skips a step, refused bindings.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-073 Wizards and checklists
// LLM: The "no input skips a step" case tries every press point and focus stop at every step and completion.

import std;
import speclab;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 3> stepKeys{"STR-A", "STR-B", "STR-C"};
constexpr std::array<std::string_view, 2> itemKeys{"STR-D", "STR-E"};

[[nodiscard]] constexpr ms::PageRef step(std::uint8_t index) {
    return {.owner = 1, .child = index};
}

constexpr std::array<ms::CompiledNode, 5> flowNodes{
    ms::CompiledNode{.id      = "flow",
                     .bounds  = {0, 0, 480, 300},
                     .payload = ms::PagedSpec{.kind = ms::PagedKind::Wizard, .tabKeys = stepKeys, .source = "flow.step", .requirement = "SRS-1"}},
    ms::CompiledNode{.id      = "items",
                     .bounds  = {0, 56, 240, 112},
                     .payload = ms::ChoiceSpec{.kind = ms::ChoiceKind::Checklist, .requirement = "SRS-2", .source = "flow.items", .colorToken = "Theme.Colors.Title", .keys = itemKeys},
                     .page    = step(0)},
    ms::CompiledNode{.id = "first", .bounds = {240, 56, 160, 56}, .payload = ms::ButtonSpec{.labelKey = "STR-A", .colorToken = "Theme.Colors.Title", .source = "a"}, .page = step(0)},
    ms::CompiledNode{.id = "second", .bounds = {240, 56, 160, 56}, .payload = ms::ButtonSpec{.labelKey = "STR-B", .colorToken = "Theme.Colors.Title", .source = "b"}, .page = step(1)},
    ms::CompiledNode{.id = "third", .bounds = {240, 56, 160, 56}, .payload = ms::ButtonSpec{.labelKey = "STR-C", .colorToken = "Theme.Colors.Title", .source = "c"}, .page = step(2)}};

constexpr mdux::draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 8192, .maxCommands = 32};

const ms::ScreenPackage flowScreen{.id            = "flow",
                                   .schemaVersion = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth  = 480,
                                   .surfaceHeight = 300,
                                   .nodes         = flowNodes,
                                   .budget        = budget};

/// Step `at` of the three, with step `i` complete where bit `i` of `done` is set.
struct Bound {
    std::array<bool, 3>         completed{};
    std::array<ms::PageSlot, 1> slots{};
    ms::PageBinding             pages{};

    Bound(std::uint32_t at, unsigned done) {
        for (std::size_t index = 0; index < completed.size(); ++index) {
            completed[index] = (done >> index & 1U) != 0;
        }
        slots[0]   = {.nodeId = "flow", .page = at, .completed = completed};
        auto bound = ms::PageBinding::create(flowScreen, slots);
        speclab::core::Assertions::require(bound.has_value(), "the wizard binds at step {}", at);
        pages = *bound;
    }
    Bound(const Bound&) = delete;
};

/// The step a press asks for, as a host applies it: `wizardStep()` for the wizard's button.
[[nodiscard]] std::optional<std::uint32_t> applied(const ms::PressAction& press, const ms::PageSlot& slot) {
    if (press.nodeId != "flow") {
        return std::nullopt;
    }
    const auto& spec = std::get<ms::PagedSpec>(flowScreen.nodes[0].payload);
    const auto  next = ms::wizardStep(spec, slot, press.option == 1);
    return next.has_value() ? std::optional{*next} : std::nullopt;
}

/// Every step a pointer press anywhere, or the keyboard on any focus stop, moves to from this binding.
[[nodiscard]] std::set<std::uint32_t> reachable(const Bound& bound, mdux::spec::Checks& checks) {
    std::set<std::uint32_t> reached;
    const auto              take = [&](const ms::PressAction& press) {
        if (press.nodeId == "flow") {
            const auto next = applied(press, bound.slots[0]);
            checks.expect(next.has_value(), "a wizard press is one the rule admits");
            if (next) {
                reached.insert(*next);
            }
        }
    };
    for (std::int32_t y = 4; y < 300; y += 8) {
        for (std::int32_t x = 4; x < 480; x += 8) {
            const auto press = ms::resolvePress(flowScreen, x, y, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, {}, bound.pages);
            if (press.has_value() && press->has_value()) {
                take(**press);
            }
        }
    }
    const ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
    const ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
    ms::KeyboardOperator keys;
    for (int stop = 0; stop < 12; ++stop) {
        keys.focusNext(flowScreen, ms::LockBinding::unbound(flowScreen), {}, {}, {}, bound.pages);
        (void)keys.enterDown(flowScreen, down, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, bound.pages);
        const auto press = keys.enterUp(flowScreen, up, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, {}, bound.pages);
        if (press.has_value() && press->has_value()) {
            take(**press);
        }
    }
    return reached;
}

const mdux::spec::Register noSkip{
    "No input skips a step of a wizard",
    "evidence-unit",
    [] {
        return speclab::Test("medui-wizard-no-skip")
            .Given("a three-step wizard", [] {})
            .When("every press point and focus stop is tried at every step with every completion", [] {})
            .Then("back is always admitted, and forward only past complete steps, one at a time",
                  [] {
                      mdux::spec::Checks checks;
                      for (unsigned done = 0; done < 8; ++done) {
                          for (std::uint32_t at = 0; at < 3; ++at) {
                              const Bound             bound{at, done};
                              std::set<std::uint32_t> expected;
                              if (at > 0) {
                                  expected.insert(at - 1);
                              }
                              const unsigned upTo = (2U << at) - 1U;
                              if (at < 2 && (done & upTo) == upTo) {
                                  expected.insert(at + 1);
                              }
                              checks.expect(reachable(bound, checks) == expected, std::format("step {} with completion {:03b}", at, done));
                          }
                      }
                      for (std::int32_t y = 4; y < 300; y += 8) {
                          for (std::int32_t x = 4; x < 480; x += 8) {
                              const auto press = ms::resolvePress(flowScreen, x, y, ms::LockBinding::unbound(flowScreen));
                              checks.expect(press.has_value() && (!press->has_value() || (*press)->nodeId != "flow"),
                                            "an unbound wizard offers no button");
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register itemsByKeys{
    "The keyboard operates each checklist item the pointer does",
    "evidence-unit",
    [] {
        return speclab::Test("medui-checklist-keys")
            .Given("a two-item checklist on a wizard's first step", [] {})
            .When("it is pressed and traversed", [] {})
            .Then("both reach the same items",
                  [] {
                      mdux::spec::Checks      checks;
                      const Bound             bound{0, 0};
                      std::set<std::uint32_t> pointed;
                      std::set<std::uint32_t> keyed;
                      for (std::int32_t y = 60; y < 168; y += 8) {
                          const auto press = ms::resolvePress(flowScreen, 24, y, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, {}, bound.pages);
                          if (press.has_value() && press->has_value() && (*press)->nodeId == "items") {
                              pointed.insert((*press)->option);
                          }
                      }
                      const ms::KeyEvent   down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                      const ms::KeyEvent   up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                      ms::KeyboardOperator keys;
                      for (int stop = 0; stop < 12; ++stop) {
                          keys.focusNext(flowScreen, ms::LockBinding::unbound(flowScreen), {}, {}, {}, bound.pages);
                          (void)keys.enterDown(flowScreen, down, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, bound.pages);
                          const auto press = keys.enterUp(flowScreen, up, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, {}, bound.pages);
                          if (press.has_value() && press->has_value() && (*press)->nodeId == "items") {
                              keyed.insert((*press)->option);
                          }
                      }
                      checks.expect(pointed == std::set<std::uint32_t>{0, 1}, "the pointer reaches both items");
                      checks.expect(keyed == pointed, "and so does the keyboard");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register refusals{
    "A wizard and a checklist refuse a binding of the wrong shape",
    "evidence-unit",
    [] {
        return speclab::Test("medui-wizard-binding")
            .Given("a three-step wizard holding a two-item checklist", [] {})
            .When("they are bound out of their lists", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks               checks;
                      static constexpr std::array<bool, 3> three{};
                      static constexpr std::array<bool, 2> two{};
                      const auto                       pages = [&](ms::PageSlot slot) {
                          const std::array<ms::PageSlot, 1> slots{slot};
                          const auto bound = ms::PageBinding::create(flowScreen, slots);
                          return bound.has_value() ? std::optional<ms::ScreenError>{} : std::optional{bound.error()};
                      };
                      checks.expect(pages({.nodeId = "flow", .page = 3, .completed = three}) == ms::ScreenError::PageOutOfRange, "a step outside the list");
                      checks.expect(pages({.nodeId = "flow", .page = 0, .completed = two}) == ms::ScreenError::StepListLength, "too short a list");
                      checks.expect(pages({.nodeId = "flow", .page = 0}) == ms::ScreenError::StepListLength, "no completion");

                      static constexpr std::array<std::optional<bool>, 1> one{true};
                      static constexpr std::array<std::optional<bool>, 3> more{true, true, true};
                      static constexpr std::array<std::optional<bool>, 2> items{true, std::nullopt};
                      const auto                                          choices = [&](ms::ChoiceSlot slot) {
                          const std::array<ms::ChoiceSlot, 1> slots{slot};
                          return ms::ChoiceBinding::create(flowScreen, slots).has_value();
                      };
                      checks.expect(choices({.nodeId = "items", .checked = items}), "one entry per item binds");
                      checks.expect(!choices({.nodeId = "items", .checked = one}), "a short list");
                      checks.expect(!choices({.nodeId = "items", .checked = more}), "a long list");
                      checks.expect(!choices({.nodeId = "items"}), "no list");
                      checks.expect(!choices({.nodeId = "items", .value = 1, .checked = items}), "a value beside the list");

                      const auto& spec = std::get<ms::PagedSpec>(flowScreen.nodes[0].payload);
                      checks.expect(!ms::pagerPage(spec, 0, true).has_value(), "the pager's step refuses a wizard");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register marks{
    "A step and an item show their state by shape, and no mark where nothing is bound",
    "evidence-unit",
    [] {
        return speclab::Test("medui-wizard-marks")
            .Given("a wizard holding a checklist", [] {})
            .When("they are drawn unbound and bound", [] {})
            .Then("each state records its own shape",
                  [] {
                      mdux::spec::Checks                   checks;
                      std::vector<mdux::draw::UiVertex>    vertices(budget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(budget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(budget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      const auto drawn = [&](const ms::PageBinding& pages, std::span<const std::optional<bool>> checked) {
                          list->reset();
                          const std::array<ms::ChoiceSlot, 1> slots{ms::ChoiceSlot{.nodeId = "items", .checked = checked}};
                          const auto choices = ms::ChoiceBinding::create(flowScreen, std::span{slots}.first(checked.empty() ? 0U : 1U));
                          checks.expect(choices.has_value(), "the checklist binds");
                          const auto frame = ms::render(flowScreen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, choices.value_or(ms::ChoiceBinding{}),
                                                        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, pages);
                          checks.expect(frame.has_value(), std::format("the frame records: {}", frame.has_value() ? "" : ms::describe(frame.error())));
                          return std::vector<mdux::draw::UiVertex>{list->vertices().begin(), list->vertices().end()}.size();
                      };
                      static constexpr std::array<std::optional<bool>, 2> absent{};
                      static constexpr std::array<std::optional<bool>, 2> unticked{false, false};
                      static constexpr std::array<std::optional<bool>, 2> ticked{true, true};
                      // The checklist is on the first step, so it is drawn only while the host binds that step.
                      const Bound       start{0, 0};
                      const Bound       done{0, 1};
                      const std::size_t none = drawn(start.pages, {});
                      checks.expect(drawn(start.pages, absent) == none, "an item with no boolean has no mark");
                      checks.expect(drawn(start.pages, unticked) > none, "unchecked is a mark");
                      checks.expect(drawn(start.pages, ticked) > drawn(start.pages, unticked), "a tick is drawn in the box");
                      checks.expect(none > drawn({}, {}), "a bound wizard shows its step's content, boxes, the current one and its buttons");
                      checks.expect(drawn(done.pages, {}) > none, "a done step and an offered button are drawn");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
