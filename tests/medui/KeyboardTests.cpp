// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// MduX — tests/medui
// Role: BDD scenarios for keyboard and encoder operation of a compiled screen and for edge deletion in a field.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-018 Bounded input, application update order and action policy
// Compliance: ADR-060 Focus order and non-pointer activation
// LLM: KeyboardOperator in Screen.cppm. The fixture's paint order differs from its reading order on
//      purpose; traversal follows the former. A key release must never activate what it did not arm.

import std;
import speclab;
import mdux.core.result;
import mdux.font.schema;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

using Nodes = std::array<ms::CompiledNode, 5>;

/// A button wholly covered by a label, a button right of the field, a critical button partly covered,
/// and a field: compiled order critical, ok, name.
const Nodes nodes{{
    {.id = "hidden", .bounds = {0, 20, 10, 10}, .payload = ms::ButtonSpec{.source = "HIDDEN"}},
    {.id = "halt", .bounds = {40, 0, 10, 10}, .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .onPress = ms::SystemEvent::TriggerHalt}},
    {.id = "ok", .bounds = {20, 0, 10, 10}, .payload = ms::ButtonSpec{.source = "OK"}},
    {.id = "name", .bounds = {0, 0, 10, 10}, .payload = ms::TextInputSpec{.source = "NAME"}},
    {.id = "cover", .bounds = {0, 20, 45, 10}, .payload = ms::PanelSpec{}},
}};

const ms::ScreenPackage screen{.id = "keys", .surfaceWidth = 60, .surfaceHeight = 40, .approvedTextPackages = {}, .nodes = nodes};

constexpr ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
constexpr ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};

[[nodiscard]] bool activates(ms::KeyboardOperator& keys, const ms::KeyEvent& release = up, ms::KeyboardOperator::Ineligible out = {}) {
    const auto action = keys.enterUp(screen, release, ms::LockBinding::unbound(screen), out);
    return action.has_value() && action->has_value();
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen with a covered button, a field and two buttons", [] {})
        .When("keys are applied", [] {})
        .Then("the keyboard rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register traversal{
    "Traversal follows the compiled order, skips what a pointer cannot reach, and wraps", "evidence-unit", [] {
        return scenario("medui-keyboard-traversal", [](mdux::spec::Checks& checks) {
            ms::KeyboardOperator keys;
            checks.expect(keys.focused().empty() && !activates(keys), "nothing is focused or armed at start");
            for (const std::string_view expected : {"halt", "ok", "name", "halt"}) {
                keys.focusNext(screen, ms::LockBinding::unbound(screen));
                checks.expect(keys.focused() == expected, std::format("expected {}, got {}", expected, keys.focused()));
            }
            keys.focusPrevious(screen, ms::LockBinding::unbound(screen));
            checks.expect(keys.focused() == "name", "backwards wraps");
            const std::array<std::string_view, 3> all{"halt", "ok", "name"};
            keys.focusNext(screen, ms::LockBinding::unbound(screen), all);
            checks.expect(keys.focused().empty(), "with no reachable node nothing is focused");
        });
    }};

const mdux::spec::Register activation{
    "Only the release of the press that armed a still focused button activates it", "evidence-unit", [] {
        return scenario("medui-keyboard-activation", [](mdux::spec::Checks& checks) {
            ms::KeyboardOperator keys;
            keys.focusNext(screen, ms::LockBinding::unbound(screen));
            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
            const auto action = keys.enterUp(screen, up, ms::LockBinding::unbound(screen));
            checks.expect(action && *action && (**action).event == ms::SystemEvent::TriggerHalt && (**action).requirement == "REQ-1",
                          "the release yields the traced critical action");
            checks.expect(!activates(keys), "a second release does nothing");

            ms::KeyEvent held = down;
            held.repeat       = true;
            ms::KeyEvent chord = down;
            chord.modified     = true;
            (void)keys.enterDown(screen, held, ms::LockBinding::unbound(screen));
            (void)keys.enterDown(screen, chord, ms::LockBinding::unbound(screen));
            checks.expect(keys.armed().empty(), "a repeated or modified press arms nothing");

            ms::KeyEvent modifiedUp = up;
            modifiedUp.modified     = true;
            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
            checks.expect(!activates(keys, modifiedUp) && keys.armed().empty(), "a modified release withdraws the arm");

            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
            keys.pointerReleased();
            checks.expect(!activates(keys), "a pointer release withdraws it");

            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
            keys.focusNext(screen, ms::LockBinding::unbound(screen));
            checks.expect(!activates(keys), "a focus change withdraws it");

            (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
            const std::array<std::string_view, 1> gone{"ok"};
            checks.expect(!activates(keys, up, gone) && keys.focused().empty(), "losing eligibility clears focus and arm");
        });
    }};

const mdux::spec::Register commit{
    "Enter commits a focused field once, on the way down, and a press elsewhere clears focus", "evidence-unit", [] {
        return scenario("medui-keyboard-commit", [](mdux::spec::Checks& checks) {
            ms::KeyboardOperator keys;
            keys.pointerPressed(screen, 5, 5, ms::LockBinding::unbound(screen));
            checks.expect(keys.focused() == "name", "a press focuses the field");
            const auto request = keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
            checks.expect(request == ms::KeyboardCommit{.nodeId = "name", .source = "NAME"}, "the commit names node and source");
            checks.expect(!activates(keys) && keys.focused() == "name", "the release does nothing");
            keys.pointerPressed(screen, 25, 5, ms::LockBinding::unbound(screen));
            checks.expect(keys.focused().empty(), "a press on a button clears focus");
        });
    }};

const mdux::spec::Register edges{
    "Deletion and navigation at an edge of a field are not refusals", "evidence-unit", [] {
        return scenario("medui-keyboard-edit-edges", [](mdux::spec::Checks& checks) {
            std::array<char32_t, 4> buffer{};
            const std::array<mdux::font::CharsetRange, 1> font{{{.first = U'A', .last = U'Z'}}};
            auto editor = ms::FieldEditor::create("name", buffer, {}, font, {}, 4);
            checks.expect(editor.has_value(), "the editor binds");
            if (!editor) {
                return;
            }
            editor->focus(ms::FocusEvent{.kind = ms::FocusKind::Enter, .nodeId = "name"});
            for (const auto code : {ms::KeyCode::DeleteBack, ms::KeyCode::DeleteForward, ms::KeyCode::CaretLeft, ms::KeyCode::CaretRight}) {
                const auto handled = editor->handleKey(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = code});
                checks.expect(handled.has_value() && *handled, "consumed without a refusal");
            }
        });
    }};

// ADR-060: a screen with an authored order in two groups, an initial focus, a slider and a table.
const Nodes grouped{{
    {.id = "a", .bounds = {0, 0, 10, 10}, .payload = ms::ButtonSpec{.source = "A"}},
    {.id = "b", .bounds = {20, 0, 10, 10}, .payload = ms::ButtonSpec{.source = "B"}},
    {.id = "level", .bounds = {0, 20, 400, 56},
     .payload = ms::RangeSpec{.kind = ms::RangeKind::Slider, .requirement = "REQ-L", .source = "L", .minimum = 0, .maximum = 10, .step = 1}},
    {.id = "halt", .bounds = {40, 0, 10, 10}, .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .onPress = ms::SystemEvent::TriggerHalt}},
    {.id = "text", .bounds = {0, 80, 10, 10}, .payload = ms::PanelSpec{}},
}};

constexpr std::array<ms::FocusStop, 4> order{{{"b", 0}, {"a", 0}, {"level", 1}, {"halt", 1}}};

const ms::ScreenPackage groupedScreen{.id = "grouped", .surfaceWidth = 400, .surfaceHeight = 100, .approvedTextPackages = {}, .nodes = grouped,
                                      .focusOrder = order, .initialFocus = "a"};

constexpr ms::RotaryEvent turn(std::int32_t detents, ms::RotaryKind kind = ms::RotaryKind::Turn) {
    return {.kind = kind, .detents = detents};
}

const mdux::spec::Register authored{
    "The authored order is traversed inside its group, and the group calls cross it", "evidence-unit", [] {
        return scenario("medui-focus-groups", [](mdux::spec::Checks& checks) {
            ms::KeyboardOperator keys;
            keys.enter(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "a", "the initial focus");
            keys.focusNext(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "b", "wraps inside the group");
            keys.focusNextGroup(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "level", "the next group's first stop");
            keys.focusNextGroup(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "b", "groups wrap");
            keys.focusPreviousGroup(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "level", "backwards");
            keys.rotate(groupedScreen, turn(1), ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "halt", "a turn traverses");
            keys.rotate(groupedScreen, turn(1, ms::RotaryKind::PushTurn), ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "b", "a pushed turn crosses groups");
        });
    }};

const mdux::spec::Register detents{
    "A burst of detents is bounded per batch and never accumulated", "evidence-unit", [] {
        return scenario("medui-focus-detents", [](mdux::spec::Checks& checks) {
            std::array<ms::RangeSlot, 1> slots{{{.nodeId = "level", .value = 0}}};
            const auto                   ranges = ms::RangeBinding::create(groupedScreen, slots);
            ms::KeyboardOperator         keys;
            keys.focus(groupedScreen, "level", ms::LockBinding::unbound(groupedScreen));
            (void)keys.enterDown(groupedScreen, down, ms::LockBinding::unbound(groupedScreen));
            const auto engage = keys.enterUp(groupedScreen, up, ms::LockBinding::unbound(groupedScreen), {}, {}, {}, {}, *ranges);
            checks.expect(engage && !*engage && keys.engaged() == "level" && keys.staged() == 0, "a push engages and asks nothing");
            keys.rotate(groupedScreen, turn(5), ms::LockBinding::unbound(groupedScreen));
            keys.rotate(groupedScreen, turn(1000), ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.staged() == ms::maxDetentsPerBatch, "eight detents a batch");
            keys.rotate(groupedScreen, turn(-1), ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.staged() == ms::maxDetentsPerBatch, "the budget is spent");
            keys.beginBatch();
            keys.rotate(groupedScreen, turn(std::numeric_limits<std::int32_t>::min()), ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.staged() == 0, "and the extreme count is bounded too");
        });
    }};

const mdux::spec::Register engagement{
    "A staged value is asked for by a second Enter, and dropped by leaving, a lost batch or a changed value", "evidence-unit", [] {
        return scenario("medui-focus-engage", [](mdux::spec::Checks& checks) {
            std::array<ms::RangeSlot, 1> slots{{{.nodeId = "level", .value = 5}}};
            const auto                   ranges = ms::RangeBinding::create(groupedScreen, slots);
            ms::KeyboardOperator         keys;
            const auto                   enter = [&] {
                (void)keys.enterDown(groupedScreen, down, ms::LockBinding::unbound(groupedScreen));
                return keys.enterUp(groupedScreen, up, ms::LockBinding::unbound(groupedScreen), {}, {}, {}, {}, *ranges);
            };
            const auto adjust = [&] {
                keys.focus(groupedScreen, "level", ms::LockBinding::unbound(groupedScreen));
                (void)enter();
                keys.beginBatch();
                keys.rotate(groupedScreen, turn(2), ms::LockBinding::unbound(groupedScreen));
            };
            adjust();
            const auto asked = enter();
            checks.expect(asked && *asked && (**asked).value == 7 && (**asked).requirement == "REQ-L" && keys.engaged().empty(), "asked, traced");

            adjust();
            checks.expect(keys.leave() && keys.engaged().empty() && !keys.leave(), "leaving drops it once");

            adjust();
            keys.cancel();
            checks.expect(keys.engaged().empty(), "a dropped batch drops it");

            adjust();
            keys.focusNext(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.engaged().empty(), "so does a focus change");

            adjust();
            slots[0].value    = 9;
            const auto stale  = enter();
            checks.expect(stale && !*stale && keys.engaged().empty(), "a value the host changed meanwhile is not written over");

            adjust();
            slots[0].upper  = 50;
            const auto other = enter();
            checks.expect(other && !*other && keys.engaged().empty(), "nor is one staged before the host moved the upper bound");
            slots[0].upper.reset();

            adjust();
            keys.revalidateEngagement(*ranges);
            checks.expect(keys.engaged() == "level" && keys.engagementHolds(slots[0]), "an unmoved value stays engaged");
            slots[0].value = 11;
            checks.expect(!keys.engagementHolds(slots[0]), "a moved one is not shown as staged");
            keys.revalidateEngagement(*ranges);
            checks.expect(keys.engaged().empty(), "and is dropped at the host's next frame");
            slots[0].value = 9;

            keys.focus(groupedScreen, "level", ms::LockBinding::unbound(groupedScreen));
            (void)enter();
            ms::KeyEvent held{.kind = ms::KeyKind::Down, .key = ms::KeyCode::DirectionRight};
            held.repeat = true;
            keys.move(groupedScreen, held, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.staged() == 9, "a repeat never steps a value");
        });
    }};

const mdux::spec::Register layer{
    "A layer confines the focus to itself and the critical controls beneath, and closing it restores", "evidence-unit", [] {
        return scenario("medui-focus-layer", [](mdux::spec::Checks& checks) {
            static const std::array<ms::CompiledNode, 1> over{
                {{.id = "close", .bounds = {100, 40, 20, 10}, .payload = ms::ButtonSpec{.source = "CLOSE"}}}};
            const ms::ScreenPackage dialog{.id = "dialog", .surfaceWidth = 400, .surfaceHeight = 100, .approvedTextPackages = {}, .nodes = over};
            ms::KeyboardOperator    keys;
            keys.enter(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            keys.openLayer(dialog, groupedScreen, ms::LockBinding::unbound(dialog));
            checks.expect(keys.focused().empty(), "nothing is focused in a layer that declares no initial focus");
            std::vector<std::string_view> seen;
            for (int step = 0; step < 4; ++step) {
                keys.focusNext(dialog, ms::LockBinding::unbound(dialog));
                seen.push_back(keys.focused());
            }
            checks.expect(seen == std::vector<std::string_view>{"close", "halt", "close", "halt"}, "only the layer and what is critical beneath");
            (void)keys.enterDown(dialog, down, ms::LockBinding::unbound(dialog));
            const auto halt = keys.enterUp(dialog, up, ms::LockBinding::unbound(dialog));
            checks.expect(halt && *halt && (**halt).event == ms::SystemEvent::TriggerHalt, "which can still be operated");
            keys.closeLayer(groupedScreen, ms::LockBinding::unbound(groupedScreen));
            checks.expect(keys.focused() == "a", "the focus that opened it returns");
        });
    }};

const mdux::spec::Register repeats{
    "Only moving and deleting may repeat, and long press and the wheel are bounded", "evidence-unit", [] {
        return scenario("medui-focus-events", [](mdux::spec::Checks& checks) {
            for (const auto code : {ms::KeyCode::Commit, ms::KeyCode::Cancel, ms::KeyCode::Back, ms::KeyCode::FocusNext, ms::KeyCode::FocusGroupNext}) {
                checks.expect(!ms::mayRepeat(code), std::string{ms::toWire(code)});
            }
            checks.expect(ms::mayRepeat(ms::KeyCode::DirectionDown) && ms::mayRepeat(ms::KeyCode::DeleteBack), "moving and deleting");
            checks.expect(ms::keyCodeFromWire("Back") == ms::KeyCode::Back && ms::rotaryKindFromWire("PushTurn") == ms::RotaryKind::PushTurn
                              && ms::wheelAxisFromWire("Vertical") == ms::WheelAxis::Vertical && !ms::rotaryKindFromWire("") && !ms::wheelAxisFromWire(""),
                          "wire spellings, with Unspecified unspellable");

            ms::LongPress held;
            held.press("a", 100, 500);
            checks.expect(held.advance(599).empty() && held.advance(600) == "a" && held.advance(5000).empty(), "once, at its duration");
            held.press("a", 100, 500);
            held.release();
            checks.expect(held.advance(600).empty(), "a release ends it");

            checks.expect(ms::wheelPageStep({.axis = ms::WheelAxis::Vertical, .steps = 40}) == 1
                              && ms::wheelPageStep({.axis = ms::WheelAxis::Horizontal, .steps = -3}) == -1
                              && ms::wheelPageStep({.steps = 3}) == 0,
                          "one page an event");

            const auto at = [](ms::PointerKind kind, std::int32_t x, std::int32_t y) { return ms::PointerEvent{.kind = kind, .x = x, .y = y}; };
            const auto from = at(ms::PointerKind::Down, 100, 100);
            checks.expect(ms::swipePageStep(from, at(ms::PointerKind::Up, 40, 110), 48, false) == 1
                              && ms::swipePageStep(from, at(ms::PointerKind::Up, 40, 110), 48, true) == -1
                              && ms::swipePageStep(from, at(ms::PointerKind::Up, 160, 100), 48, false) == -1,
                          "towards the logical start is the following page");
            checks.expect(ms::swipePageStep(from, at(ms::PointerKind::Up, 60, 100), 48, false) == 0
                              && ms::swipePageStep(from, at(ms::PointerKind::Up, 40, 150), 48, false) == 0
                              && ms::swipePageStep(from, at(ms::PointerKind::Cancel, 0, 100), 48, false) == 0,
                          "too short, too steep or cancelled is no swipe");
        });
    }};

}  // namespace
