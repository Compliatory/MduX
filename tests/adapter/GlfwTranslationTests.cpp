// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-09
//
// MduX — tests/adapter
// Role: BDD scenarios for the GLFW → `mdux.medui.input` translation table (#317, ADR-019 clause 3).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone shell, tested with MduX::Core only)
// Compliance: ADR-010 No on-device text shaping
// Compliance: ADR-019 The windowed presentation and input adapter
// LLM: Read ADR-019 clause 3 and ADR-018 KeyCode list first. Every KeyCode must keep exactly one GLFW key, Shift+Tab
//      stays FocusPrev, and unmapped keys yield nothing rather than a guessed code.
//
// Covers `glfwKeyToKeyCode`, `glfwButtonAction` and `charToTextEvent` exhaustively. No `glfwInit`,
// no window, no display — the functions are pure and take plain `int` GLFW constants.
//
// The scenario this issue is judged on:
//
// - `medui-adapter-key-table-is-exactly-the-contract` — every `KeyCode` ADR-018 defines has one
//   GLFW key that maps to it, Shift+Tab is `FocusPrev` while Tab is `FocusNext`, and an unmapped
//   physical key yields nothing (the character comes through the char callback instead).

import std;
import speclab;
import mdux.medui.input;

#include "../framework/SpecLabBridge.hpp"
#include "GlfwEventTranslation.hpp"

namespace {

namespace ms = mdux::medui;
namespace mx = mdux::examples;

const mdux::spec::Register keyTableIsExactlyTheContract{
    "The GLFW key table maps exactly ADR-018's KeyCode members, and nothing else",
    "evidence-unit",
    [] {
        return speclab::Test("medui-adapter-key-table-is-exactly-the-contract")
            .Given("the GLFW physical key constants", [] {})
            .When("each is passed through glfwKeyToKeyCode", [] {})
            .Then("every KeyCode member has one key, Shift+Tab differs from Tab, and an unmapped key is nothing",
                  [] {
                      mdux::spec::Checks checks;

                      const auto maps = [&](int key, int mods, ms::KeyCode expected, std::string_view what) {
                          const auto got = mx::glfwKeyToKeyCode(key, mods);
                          checks.expect(got == expected, std::string{what});
                      };

                      maps(GLFW_KEY_LEFT, 0, ms::KeyCode::CaretLeft, "Left -> CaretLeft");
                      maps(GLFW_KEY_RIGHT, 0, ms::KeyCode::CaretRight, "Right -> CaretRight");
                      maps(GLFW_KEY_HOME, 0, ms::KeyCode::CaretHome, "Home -> CaretHome");
                      maps(GLFW_KEY_END, 0, ms::KeyCode::CaretEnd, "End -> CaretEnd");
                      maps(GLFW_KEY_BACKSPACE, 0, ms::KeyCode::DeleteBack, "Backspace -> DeleteBack");
                      maps(GLFW_KEY_DELETE, 0, ms::KeyCode::DeleteForward, "Delete -> DeleteForward");
                      maps(GLFW_KEY_TAB, 0, ms::KeyCode::FocusNext, "Tab -> FocusNext");
                      maps(GLFW_KEY_TAB, GLFW_MOD_SHIFT, ms::KeyCode::FocusPrev, "Shift+Tab -> FocusPrev");
                      maps(GLFW_KEY_ENTER, 0, ms::KeyCode::Commit, "Enter -> Commit");
                      maps(GLFW_KEY_KP_ENTER, 0, ms::KeyCode::Commit, "keypad Enter -> Commit");
                      maps(GLFW_KEY_ESCAPE, 0, ms::KeyCode::Cancel, "Escape -> Cancel");

                      // Every non-Unspecified KeyCode is reachable through the table above.
                      static constexpr std::array everyKeyCode{
                          ms::KeyCode::CaretLeft,  ms::KeyCode::CaretRight, ms::KeyCode::CaretHome,
                          ms::KeyCode::CaretEnd,   ms::KeyCode::DeleteBack, ms::KeyCode::DeleteForward,
                          ms::KeyCode::FocusNext,  ms::KeyCode::FocusPrev,  ms::KeyCode::Commit,
                          ms::KeyCode::Cancel};
                      static constexpr std::array probeKeys{
                          std::pair{GLFW_KEY_LEFT, 0},       std::pair{GLFW_KEY_RIGHT, 0},
                          std::pair{GLFW_KEY_HOME, 0},       std::pair{GLFW_KEY_END, 0},
                          std::pair{GLFW_KEY_BACKSPACE, 0},  std::pair{GLFW_KEY_DELETE, 0},
                          std::pair{GLFW_KEY_TAB, 0},        std::pair{GLFW_KEY_TAB, GLFW_MOD_SHIFT},
                          std::pair{GLFW_KEY_ENTER, 0},      std::pair{GLFW_KEY_ESCAPE, 0}};
                      for (const ms::KeyCode wanted : everyKeyCode) {
                          const bool reachable = std::ranges::any_of(probeKeys, [&](const auto& probe) {
                              return mx::glfwKeyToKeyCode(probe.first, probe.second) == wanted;
                          });
                          checks.expect(reachable, std::format("KeyCode {} has a GLFW key", ms::toWire(wanted)));
                      }

                      // A letter, a digit, F1, space and an unknown code all yield nothing — the
                      // character (where there is one) arrives through the char callback.
                      for (const int unmapped : {GLFW_KEY_A, GLFW_KEY_5, GLFW_KEY_F1, GLFW_KEY_SPACE,
                                                 GLFW_KEY_LEFT_SHIFT, GLFW_KEY_UNKNOWN, 999999}) {
                          checks.expect(!mx::glfwKeyToKeyCode(unmapped, 0).has_value(),
                                        std::format("key {} maps to nothing", unmapped));
                      }

                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register buttonAndCharTranslation{
    "A mouse-button action becomes a pointer transition, and a char callback becomes a raw scalar",
    "evidence-unit",
    [] {
        return speclab::Test("medui-adapter-button-and-char-translation")
            .Given("GLFW_PRESS / GLFW_RELEASE and a Unicode code point from the char callback", [] {})
            .When("each is translated", [] {})
            .Then("press is Down, release is Up, and the scalar crosses unchanged (ADR-010)",
                  [] {
                      mdux::spec::Checks checks;

                      checks.expect(mx::glfwButtonAction(GLFW_PRESS) == ms::PointerKind::Down, "PRESS -> Down");
                      checks.expect(mx::glfwButtonAction(GLFW_RELEASE) == ms::PointerKind::Up, "RELEASE -> Up");

                      checks.expect(mx::charToTextEvent(U'7').scalar == U'7', "an ASCII digit crosses unchanged");
                      checks.expect(!mx::charToTextEvent(U'7').repeat && mx::charToTextEvent(U'7', true).repeat, "a held key's character says so");
                      checks.expect(mx::charToTextEvent(0x1F642).scalar == U'\U0001F642',
                                    "a non-BMP scalar crosses unchanged — no mapping, no composition");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register repeatsAndModifiersAreCarried{
    "A key callback keeps repeats for navigation, deletion and Enter, and records modifiers",
    "evidence-unit",
    [] {
        return speclab::Test("glfw-translation-repeat-and-modifiers")
            .Given("press, repeat and release callbacks", [] {})
            .When("they are translated", [] {})
            .Then("traversal and Escape repeats are dropped and the others are marked",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         left = mx::glfwKeyEvent(GLFW_KEY_LEFT, GLFW_REPEAT, 0);
                      checks.expect(left.has_value() && left->repeat && left->kind == ms::KeyKind::Down, "a held Left repeats");
                      const auto enter = mx::glfwKeyEvent(GLFW_KEY_ENTER, GLFW_REPEAT, 0);
                      checks.expect(enter.has_value() && enter->repeat, "a held Enter is marked as a repeat");
                      checks.expect(!mx::glfwKeyEvent(GLFW_KEY_TAB, GLFW_REPEAT, 0).has_value(), "a held Tab is dropped");
                      checks.expect(!mx::glfwKeyEvent(GLFW_KEY_ESCAPE, GLFW_REPEAT, 0).has_value(), "a held Escape is dropped");
                      const auto chord = mx::glfwKeyEvent(GLFW_KEY_ENTER, GLFW_RELEASE, GLFW_MOD_CONTROL);
                      checks.expect(chord.has_value() && chord->modified && chord->kind == ms::KeyKind::Up, "Control+Enter release");
                      const auto lock = mx::glfwKeyEvent(GLFW_KEY_ENTER, GLFW_PRESS, GLFW_MOD_NUM_LOCK);
                      checks.expect(lock.has_value() && !lock->modified, "a lock key is not a modifier");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register oneEnterKeyOwnsCommit{"While one Enter key is held, the other one is ignored", "evidence-unit", [] {
                                                     return speclab::Test("glfw-translation-two-enter-keys")
                                                         .Given("the main Enter held", [] {})
                                                         .When("the keypad Enter is pressed and released", [] {})
                                                         .Then("only the owner's transitions pass, until it is released or focus is lost",
                                                               [] {
                                                                   mdux::spec::Checks checks;
                                                                   mx::EnterKeyOwner  owner;
                                                                   checks.expect(owner.admits(GLFW_KEY_ENTER, GLFW_PRESS), "the first press owns Commit");
                                                                   checks.expect(!owner.admits(GLFW_KEY_KP_ENTER, GLFW_PRESS), "the other press is dropped");
                                                                   checks.expect(!owner.admits(GLFW_KEY_KP_ENTER, GLFW_RELEASE), "and so is its release");
                                                                   checks.expect(owner.admits(GLFW_KEY_ENTER, GLFW_RELEASE), "the owner's release passes");
                                                                   checks.expect(owner.admits(GLFW_KEY_KP_ENTER, GLFW_PRESS), "then the other may own it");
                                                                   owner.reset();
                                                                   checks.expect(owner.admits(GLFW_KEY_ENTER, GLFW_PRESS), "a focus loss frees it");
                                                                   checks.expect(owner.admits(GLFW_KEY_TAB, GLFW_PRESS), "other keys are untouched");
                                                                   checks.raise();
                                                               })
                                                         .Execute();
                                                 }};

}  // namespace
