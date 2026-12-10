// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-09
//
// MduX — examples/support
// Role: Native GLFW input → the bounded `mdux.medui.input` vocabulary (#317, ADR-019 clause 3).
// Zone: example | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-010 No on-device text shaping (a character crosses as the scalar the platform gave)
// Compliance: ADR-019 The windowed presentation and input adapter
// LLM: Pure GLFW-to-mdux.medui.input mapping, covered by glfw_translation_spec; read ADR-018/019. The KeyCode table
//      must stay exactly ADR-018's members, and include it after import mdux.medui.input.
//
// The pure half of the adapter: three free functions and the fixed `KeyCode` table, with no Vulkan
// and no window state, so a unit test (`glfw_translation_spec`) covers them without a display.
// `GlfwPresentationAdapter.hpp` includes this and adds the window and swapchain around it.
//
// Include **after** `import mdux.medui.input;` — it names those types without importing them.

#pragma once

#include <GLFW/glfw3.h>

namespace mdux::examples {

/// The GLFW physical key → `mdux::medui::KeyCode` table. Exactly ADR-018's members and no more; a
/// character never arrives here (the GLFW char callback carries it as a `TextEvent`). `mods` picks
/// `FocusPrev` for Shift+Tab. Returns `std::nullopt` for every key this contract does not name —
/// which is additive: a later adapter extends `KeyCode` and this table rather than reinterpreting a
/// member.
[[nodiscard]] inline std::optional<mdux::medui::KeyCode> glfwKeyToKeyCode(int key, int mods) noexcept {
    switch (key) {
        case GLFW_KEY_UP:        return mdux::medui::KeyCode::DirectionUp;
        case GLFW_KEY_DOWN:      return mdux::medui::KeyCode::DirectionDown;
        case GLFW_KEY_LEFT:      return mdux::medui::KeyCode::CaretLeft;
        case GLFW_KEY_RIGHT:     return mdux::medui::KeyCode::CaretRight;
        case GLFW_KEY_HOME:      return mdux::medui::KeyCode::CaretHome;
        case GLFW_KEY_END:       return mdux::medui::KeyCode::CaretEnd;
        case GLFW_KEY_BACKSPACE: return mdux::medui::KeyCode::DeleteBack;
        case GLFW_KEY_DELETE:    return mdux::medui::KeyCode::DeleteForward;
        case GLFW_KEY_TAB:
            return (mods & GLFW_MOD_SHIFT) ? mdux::medui::KeyCode::FocusPrev
                                           : mdux::medui::KeyCode::FocusNext;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:  return mdux::medui::KeyCode::Commit;
        case GLFW_KEY_ESCAPE:    return mdux::medui::KeyCode::Cancel;
        default:                 return std::nullopt;
    }
}

/// A GLFW mouse-button action (`GLFW_PRESS` / `GLFW_RELEASE`) → the pointer transition it is.
/// One GLFW key callback as a `KeyEvent`, or nothing. A repeat is forwarded for navigation and
/// deletion, where holding the key means doing it again, and for `Enter`, marked so that it
/// activates nothing; a repeated traversal or Escape is dropped.
[[nodiscard]] inline std::optional<mdux::medui::KeyEvent> glfwKeyEvent(int key, int action, int mods) noexcept {
    const auto code = glfwKeyToKeyCode(key, mods);
    if (!code) {
        return std::nullopt;
    }
    if (action == GLFW_REPEAT
        && (*code == mdux::medui::KeyCode::FocusNext || *code == mdux::medui::KeyCode::FocusPrev || *code == mdux::medui::KeyCode::Cancel)) {
        return std::nullopt;
    }
    constexpr int modifiers = GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER;
    return mdux::medui::KeyEvent{.kind     = action == GLFW_RELEASE ? mdux::medui::KeyKind::Up : mdux::medui::KeyKind::Down,
                                 .key      = *code,
                                 .repeat   = action == GLFW_REPEAT,
                                 .modified = (mods & modifiers) != 0};
}

/// A keyboard may have two `Enter` keys, which are one `KeyCode`. The first one pressed owns `Commit`
/// until it is released; the other one's transitions are dropped, so a release always belongs to
/// the press that armed.
class EnterKeyOwner {
public:
    [[nodiscard]] constexpr bool admits(int key, int action) noexcept {
        if (key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER) {
            return true;
        }
        if (held_ == 0 && action == GLFW_PRESS) {
            held_ = key;
        }
        const bool owner = held_ == key;
        if (owner && action == GLFW_RELEASE) {
            held_ = 0;
        }
        return owner;
    }

    /// The window lost focus: its releases may never arrive.
    constexpr void reset() noexcept {
        held_ = 0;
    }

private:
    int held_{0};
};

[[nodiscard]] inline mdux::medui::PointerKind glfwButtonAction(int action) noexcept {
    return action == GLFW_PRESS ? mdux::medui::PointerKind::Down : mdux::medui::PointerKind::Up;
}

/// One committed Unicode scalar from the GLFW char callback, unchanged (ADR-010: no mapping, no
/// composition, no shaping — the platform's keymap/IME already resolved it). The char callback says nothing of
/// repetition, so `repeat` is what the caller learnt from the key callback before it (ADR-060).
[[nodiscard]] inline mdux::medui::TextEvent charToTextEvent(unsigned int codepoint, bool repeat = false) noexcept {
    return mdux::medui::TextEvent{.scalar = static_cast<char32_t>(codepoint), .repeat = repeat};
}

}  // namespace mdux::examples
