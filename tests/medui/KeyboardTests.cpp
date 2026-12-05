// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// MduX — tests/medui
// Role: BDD scenarios for keyboard operation of a compiled screen and for edge deletion in a field.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-018 Bounded input, application update order and action policy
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
    const auto action = keys.enterUp(screen, release, out);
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
                keys.focusNext(screen);
                checks.expect(keys.focused() == expected, std::format("expected {}, got {}", expected, keys.focused()));
            }
            keys.focusPrevious(screen);
            checks.expect(keys.focused() == "name", "backwards wraps");
            const std::array<std::string_view, 3> all{"halt", "ok", "name"};
            keys.focusNext(screen, all);
            checks.expect(keys.focused().empty(), "with no reachable node nothing is focused");
        });
    }};

const mdux::spec::Register activation{
    "Only the release of the press that armed a still focused button activates it", "evidence-unit", [] {
        return scenario("medui-keyboard-activation", [](mdux::spec::Checks& checks) {
            ms::KeyboardOperator keys;
            keys.focusNext(screen);
            (void)keys.enterDown(screen, down);
            const auto action = keys.enterUp(screen, up);
            checks.expect(action && *action && (**action).event == ms::SystemEvent::TriggerHalt && (**action).requirement == "REQ-1",
                          "the release yields the traced critical action");
            checks.expect(!activates(keys), "a second release does nothing");

            ms::KeyEvent held = down;
            held.repeat       = true;
            ms::KeyEvent chord = down;
            chord.modified     = true;
            (void)keys.enterDown(screen, held);
            (void)keys.enterDown(screen, chord);
            checks.expect(keys.armed().empty(), "a repeated or modified press arms nothing");

            ms::KeyEvent modifiedUp = up;
            modifiedUp.modified     = true;
            (void)keys.enterDown(screen, down);
            checks.expect(!activates(keys, modifiedUp) && keys.armed().empty(), "a modified release withdraws the arm");

            (void)keys.enterDown(screen, down);
            keys.pointerReleased();
            checks.expect(!activates(keys), "a pointer release withdraws it");

            (void)keys.enterDown(screen, down);
            keys.focusNext(screen);
            checks.expect(!activates(keys), "a focus change withdraws it");

            (void)keys.enterDown(screen, down);
            const std::array<std::string_view, 1> gone{"ok"};
            checks.expect(!activates(keys, up, gone) && keys.focused().empty(), "losing eligibility clears focus and arm");
        });
    }};

const mdux::spec::Register commit{
    "Enter commits a focused field once, on the way down, and a press elsewhere clears focus", "evidence-unit", [] {
        return scenario("medui-keyboard-commit", [](mdux::spec::Checks& checks) {
            ms::KeyboardOperator keys;
            keys.pointerPressed(screen, 5, 5);
            checks.expect(keys.focused() == "name", "a press focuses the field");
            const auto request = keys.enterDown(screen, down);
            checks.expect(request == ms::KeyboardCommit{.nodeId = "name", .source = "NAME"}, "the commit names node and source");
            checks.expect(!activates(keys) && keys.focused() == "name", "the release does nothing");
            keys.pointerPressed(screen, 25, 5);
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

}  // namespace
