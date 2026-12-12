// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `ConfirmAction` (#540): each gesture, and every way an attempt ends untraced.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-075 Confirmed actions
// LLM: the negative cases are the safety ones; each must end with no trace and an unarmed view.

import std;
import speclab;
import mdux.evidence.report;
import mdux.medui.confirm;
import mdux.medui.input;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::NodeRect armArea{.x = 0, .y = 0, .width = 300, .height = 64};
constexpr ms::NodeRect holdArea{.x = 0, .y = 80, .width = 300, .height = 64};
constexpr ms::NodeRect slideArea{.x = 0, .y = 160, .width = 300, .height = 64};

[[nodiscard]] constexpr ms::ConfirmSpec spec(ms::ConfirmMode mode) {
    return {.requirement     = "SRS-1",
            .labelKey        = "STR-A",
            .confirmLabelKey = mode == ms::ConfirmMode::TwoStep ? std::string_view{"STR-B"} : std::string_view{},
            .colorToken      = "Theme.Colors.PrimaryAction",
            .onPress         = ms::SystemEvent::TriggerHalt,
            .mode            = mode,
            .holdMs          = mode == ms::ConfirmMode::HoldToConfirm ? 2000U : 0U,
            .timeoutMs       = mode == ms::ConfirmMode::TwoStep ? 4000U : 0U};
}

constexpr std::array<ms::CompiledNode, 3> nodes{
    ms::CompiledNode{.id = "arm", .bounds = armArea, .payload = spec(ms::ConfirmMode::TwoStep)},
    ms::CompiledNode{.id = "hold", .bounds = holdArea, .payload = spec(ms::ConfirmMode::HoldToConfirm)},
    ms::CompiledNode{.id = "slide", .bounds = slideArea, .payload = spec(ms::ConfirmMode::SlideToConfirm)}};

const ms::ScreenPackage screen{
    .id = "confirm", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 320, .surfaceHeight = 240, .nodes = nodes};

struct Point {
    std::int32_t x{};
    std::int32_t y{};
};
constexpr Point onArm{150, 32};
constexpr Point onHold{150, 112};
constexpr ms::NodeRect thumb = ms::confirmThumb(slideArea, 0);
constexpr Point onThumb{thumb.x + thumb.width / 2, thumb.y + thumb.height / 2};
constexpr std::int32_t travel = ms::confirmTravel(slideArea);

const ms::ConfirmContext here{.lockout = ms::Lockout::NoLock, .screen = "confirm"};

[[nodiscard]] std::optional<ms::PressAction> under(Point at) {
    const auto resolved = ms::resolvePress(screen, at.x, at.y, ms::LockBinding::unbound(screen));
    return resolved.has_value() ? *resolved : std::nullopt;
}

void down(ms::ConfirmGate& gate, Point at, std::uint64_t nowMs) {
    gate.pointerDown(screen, under(at), at.x, at.y, here, nowMs);
}

[[nodiscard]] std::optional<ms::ActionTrace> up(ms::ConfirmGate& gate, Point at, std::uint64_t nowMs) {
    return gate.pointerUp(screen, under(at), here, nowMs);
}

[[nodiscard]] bool tracedAs(const std::optional<ms::ActionTrace>& trace, std::string_view node, ms::ConfirmMode mode) {
    return trace.has_value() && trace->nodeId == node && trace->requirement == "SRS-1" && trace->event == ms::SystemEvent::TriggerHalt
           && trace->mode == mode;
}

const mdux::spec::Register confirmPress{
    "A press on a ConfirmAction carries no event",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-press")
            .Given("a screen of the three modes", [] {})
            .When("a press is resolved on each", [] {})
            .Then("it names the mode and no event, and a slide answers on its thumb only",
                  [] {
                      mdux::spec::Checks checks;
                      for (const Point at : {onArm, onHold, onThumb}) {
                          const auto press = under(at);
                          checks.expect(press.has_value() && press->confirm.has_value() && !press->event.has_value(), "a mode and no event");
                      }
                      checks.expect(!under({slideArea.width - 20, onThumb.y}).has_value(), "the track away from the thumb takes no press");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmTwoStep{
    "Two presses activate once, and anything else disarms",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-two-step")
            .Given("a TwoStep control", [] {})
            .When("it is pressed, armed and pressed again, or disarmed", [] {})
            .Then("only the second press of an armed control is traced",
                  [] {
                      mdux::spec::Checks checks;
                      ms::ConfirmGate    gate;
                      down(gate, onArm, 0);
                      checks.expect(!up(gate, onArm, 20).has_value(), "the first press activates nothing");
                      checks.expect(gate.view().phase == ms::ConfirmPhase::Armed && gate.view().nodeId == "arm", "it arms");
                      down(gate, onArm, 400);
                      checks.expect(tracedAs(up(gate, onArm, 420), "arm", ms::ConfirmMode::TwoStep), "the second press activates");
                      checks.expect(gate.view().phase == ms::ConfirmPhase::Idle, "and disarms");
                      down(gate, onArm, 800);
                      checks.expect(!up(gate, onArm, 820).has_value(), "a third press arms again");

                      const auto disarmed = [&](std::string_view what, const std::function<void(ms::ConfirmGate&)>& end) {
                          ms::ConfirmGate armed;
                          down(armed, onArm, 0);
                          checks.expect(!up(armed, onArm, 20).has_value(), "armed");
                          end(armed);
                          checks.expect(armed.view().phase == ms::ConfirmPhase::Idle, std::format("{} disarms", what));
                          down(armed, onArm, 5000);
                          checks.expect(!up(armed, onArm, 5020).has_value(), std::format("so the next press after {} activates nothing", what));
                      };
                      disarmed("the timeout", [&](ms::ConfirmGate& g) { checks.expect(!g.advance(screen, here, 4020).has_value(), "no trace"); });
                      disarmed("a press elsewhere", [](ms::ConfirmGate& g) { g.pointerDown(screen, std::nullopt, 310, 230, here, 100); });
                      disarmed("focus moving", [](ms::ConfirmGate& g) { g.focusChanged("hold"); });
                      disarmed("cancel", [](ms::ConfirmGate& g) { g.cancel(); });
                      disarmed("another screen", [&](ms::ConfirmGate& g) {
                          checks.expect(!g.advance(screen, {.lockout = ms::Lockout::NoLock, .screen = "other"}, 100).has_value(), "no trace");
                      });
                      disarmed("a layer", [&](ms::ConfirmGate& g) {
                          checks.expect(!g.advance(screen, {.lockout = ms::Lockout::NoLock, .screen = "confirm", .layer = "dialog"}, 100).has_value(),
                                        "no trace");
                      });
                      disarmed("a transition", [&](ms::ConfirmGate& g) {
                          checks.expect(!g.advance(screen, {.lockout = ms::Lockout::NoLock, .screen = "confirm", .moving = true}, 100).has_value(), "no trace");
                      });
                      disarmed("time going back", [&](ms::ConfirmGate& g) { checks.expect(!g.advance(screen, here, 0).has_value(), "no trace"); });
                      disarmed("a disabled control", [&](ms::ConfirmGate& g) {
                          constexpr std::array<std::string_view, 1> off{"arm"};
                          checks.expect(!g.advance(screen, here, 100, off).has_value(), "no trace");
                      });

                      ms::ConfirmGate mixed;
                      down(mixed, onArm, 0);
                      checks.expect(!up(mixed, onArm, 20).has_value(), "armed by the pointer");
                      mixed.keyDown(screen, "arm", here, 400);
                      checks.expect(!mixed.keyUp(screen, "arm", here, 420).has_value(), "a key press from another input re-arms and does not confirm");
                      mixed.keyDown(screen, "arm", here, 800);
                      checks.expect(tracedAs(mixed.keyUp(screen, "arm", here, 820), "arm", ms::ConfirmMode::TwoStep), "two key presses confirm");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmShownOnly{
    "An attempt starts only on a control of the screen, the layer or the frame on display",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-shown-only")
            .Given("a hold, and contexts that do and do not show its package", [] {})
            .When("it is pressed and held by pointer and by key", [] {})
            .Then("only a package on display yields a trace",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         holds = [&](const ms::ConfirmContext& context, bool shown, std::string_view what) {
                          ms::ConfirmGate pointer;
                          pointer.pointerDown(screen, under(onHold), onHold.x, onHold.y, context, 0);
                          checks.expect(pointer.advance(screen, context, 2000).has_value() == shown, std::format("pointer, {}", what));
                          ms::ConfirmGate keyed;
                          keyed.keyDown(screen, "hold", context, 0);
                          checks.expect(keyed.advance(screen, context, 2000).has_value() == shown, std::format("key, {}", what));
                      };
                      holds({.lockout = ms::Lockout::NoLock, .screen = "confirm"}, true, "the screen shown");
                      holds({.lockout = ms::Lockout::NoLock, .screen = "confirm", .layer = "dialog"}, true, "the screen beneath a layer");
                      holds({.lockout = ms::Lockout::NoLock, .screen = "other", .layer = "confirm"}, true, "the open layer");
                      holds({.lockout = ms::Lockout::NoLock, .screen = "other", .frame = "confirm"}, true, "the frame");
                      holds({.lockout = ms::Lockout::NoLock, .screen = "other"}, false, "another screen");
                      holds({.lockout = ms::Lockout::NoLock, .screen = "other", .layer = "dialog", .frame = "bar"}, false, "none of the three");
                      holds({.lockout = ms::Lockout::NoLock}, false, "nothing shown");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmLeaveAndBounce{
    "An armed control disarms when the pointer leaves it, and a bouncing contact does not confirm",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-leave-bounce")
            .Given("a TwoStep control", [] {})
            .When("the pointer leaves it between the presses, or a second press comes too soon", [] {})
            .Then("nothing is traced",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         armed = [&] {
                          ms::ConfirmGate gate;
                          down(gate, onArm, 0);
                          checks.expect(!up(gate, onArm, 20).has_value() && gate.view().phase == ms::ConfirmPhase::Armed, "armed");
                          return gate;
                      };
                      ms::ConfirmGate left = armed();
                      checks.expect(!left.pointerMove(screen, onArm.x + 10, onArm.y, here, 100).has_value() && left.view().phase == ms::ConfirmPhase::Armed,
                                    "moving over the control keeps it armed");
                      checks.expect(!left.pointerMove(screen, onHold.x, onHold.y, here, 200).has_value() && left.view().phase == ms::ConfirmPhase::Idle,
                                    "leaving it disarms");
                      checks.expect(!left.pointerMove(screen, onArm.x, onArm.y, here, 300).has_value(), "coming back");
                      down(left, onArm, 600);
                      checks.expect(!up(left, onArm, 620).has_value(), "only arms again");

                      ms::ConfirmGate keyed;
                      keyed.keyDown(screen, "arm", here, 0);
                      checks.expect(!keyed.keyUp(screen, "arm", here, 20).has_value(), "armed by key");
                      checks.expect(!keyed.pointerMove(screen, onHold.x, onHold.y, here, 100).has_value() && keyed.view().phase == ms::ConfirmPhase::Armed,
                                    "a pointer resting elsewhere does not disarm a keyboard attempt");
                      keyed.focusChanged("hold");
                      checks.expect(keyed.view().phase == ms::ConfirmPhase::Idle, "its focus leaving does");

                      constexpr std::uint64_t gap     = ms::minConfirmPressGapMs;
                      ms::ConfirmGate         bounced = armed();
                      down(bounced, onArm, 20 + gap - 1);
                      checks.expect(bounced.view().phase == ms::ConfirmPhase::Idle, "a press too soon disarms");
                      checks.expect(!up(bounced, onArm, 20 + gap + 10).has_value(), "and its release traces nothing");

                      ms::ConfirmGate prompt = armed();
                      down(prompt, onArm, 20 + gap);
                      checks.expect(tracedAs(up(prompt, onArm, 40 + gap), "arm", ms::ConfirmMode::TwoStep), "at the gap, it confirms");
                      down(prompt, onArm, 50 + gap);
                      checks.expect(!up(prompt, onArm, 60 + gap).has_value() && prompt.view().phase == ms::ConfirmPhase::Idle,
                                    "a bounce after a confirmation arms nothing");

                      ms::ConfirmGate chatter = armed();
                      for (std::uint64_t at = 30; at < 2000; at += 40) {
                          down(chatter, onArm, at);
                          checks.expect(!up(chatter, onArm, at + 10).has_value() && chatter.view().phase == ms::ConfirmPhase::Idle,
                                        std::format("chatter at {} ms neither arms nor confirms", at));
                      }

                      ms::ConfirmGate keys;
                      keys.keyDown(screen, "arm", here, 0);
                      checks.expect(!keys.keyUp(screen, "arm", here, 20).has_value(), "armed by key");
                      keys.keyDown(screen, "arm", here, 30);
                      checks.expect(!keys.keyUp(screen, "arm", here, 40).has_value() && keys.view().phase == ms::ConfirmPhase::Idle, "a key bounces too");

                      // The host cancels, rebuilds the storage the ids live in, and the contact is still bouncing.
                      std::array<char, 3>             storage{'a', 'r', 'm'};
                      std::array<ms::CompiledNode, 3> rebuiltNodes = nodes;
                      rebuiltNodes[0].id                          = std::string_view{storage.data(), storage.size()};
                      ms::ScreenPackage rebuilt                   = screen;
                      rebuilt.nodes                               = rebuiltNodes;
                      const auto at                                = [&](std::uint64_t nowMs, ms::ConfirmGate& gate) {
                          gate.pointerDown(rebuilt,
                                           ms::resolvePress(rebuilt, onArm.x, onArm.y, ms::LockBinding::unbound(rebuilt)).value(),
                                           onArm.x,
                                           onArm.y,
                                           here,
                                           nowMs);
                      };
                      ms::ConfirmGate rebuilding;
                      at(0, rebuilding);
                      checks.expect(
                          !rebuilding.pointerUp(rebuilt, ms::resolvePress(rebuilt, onArm.x, onArm.y, ms::LockBinding::unbound(rebuilt)).value(), here, 20)
                               .has_value(),
                          "armed");
                      rebuilding.cancel();
                      storage = {'x', 'x', 'x'};
                      down(rebuilding, onArm, 30);
                      checks.expect(rebuilding.view().phase == ms::ConfirmPhase::Idle, "the gap holds across a rebuild");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmRedeclared{
    "An attempt begun on one declaration is never completed against another",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-redeclared")
            .Given("each mode, held or armed", [] {})
            .When("the control is declared otherwise, or another package is handed over, before it completes", [] {})
            .Then("nothing is traced",
                  [] {
                      mdux::spec::Checks checks;
                      std::array<ms::CompiledNode, 3> otherNodes = nodes;
                      for (ms::CompiledNode& node : otherNodes) {
                          ms::ConfirmSpec other = std::get<ms::ConfirmSpec>(node.payload);
                          other.requirement     = "SRS-2";
                          node.payload          = other;
                      }
                      ms::ScreenPackage redeclared = screen;
                      redeclared.nodes             = otherNodes;
                      ms::ScreenPackage elsewhere  = screen;
                      elsewhere.id                 = "elsewhere";
                      for (const ms::ScreenPackage* const later : {&std::as_const(redeclared), &std::as_const(elsewhere)}) {
                          ms::ConfirmGate armed;
                          down(armed, onArm, 0);
                          checks.expect(!up(armed, onArm, 20).has_value() && armed.screen() == "confirm", "armed");
                          armed.pointerDown(screen, under(onArm), onArm.x, onArm.y, here, 600);
                          checks.expect(!armed.pointerUp(*later, under(onArm), here, 620).has_value() && armed.screen().empty(), "pointer release");

                          ms::ConfirmGate keyed;
                          keyed.keyDown(screen, "arm", here, 0);
                          checks.expect(!keyed.keyUp(screen, "arm", here, 20).has_value(), "armed by key");
                          keyed.keyDown(screen, "arm", here, 600);
                          checks.expect(!keyed.keyUp(*later, "arm", here, 620).has_value(), "key release");

                          ms::ConfirmGate held;
                          down(held, onHold, 0);
                          checks.expect(!held.advance(*later, here, 2000).has_value() && held.view().phase == ms::ConfirmPhase::Idle, "hold");

                          ms::ConfirmGate slid;
                          down(slid, onThumb, 0);
                          checks.expect(!slid.pointerMove(*later, onThumb.x + travel, onThumb.y, here, 100).has_value(), "slide");
                      }
                      // The second press, made on the new declaration, is the first of a new attempt.
                      ms::ConfirmGate again;
                      down(again, onArm, 0);
                      checks.expect(!up(again, onArm, 20).has_value(), "armed");
                      again.pointerDown(redeclared, under(onArm), onArm.x, onArm.y, here, 600);
                      checks.expect(!again.pointerUp(redeclared, under(onArm), here, 620).has_value() && again.view().phase == ms::ConfirmPhase::Armed,
                                    "it only arms");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmHold{
    "A hold activates after its time and cancels on anything short of it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-hold")
            .Given("a HoldToConfirm control of 2 s", [] {})
            .When("it is held, released early or interrupted", [] {})
            .Then("only a full hold is traced, once",
                  [] {
                      mdux::spec::Checks checks;
                      ms::ConfirmGate    gate;
                      down(gate, onHold, 1000);
                      checks.expect(!gate.advance(screen, here, 2000).has_value() && gate.view().progress == 500, "half way");
                      checks.expect(!gate.advance(screen, here, 2999).has_value(), "not before its time");
                      checks.expect(tracedAs(gate.advance(screen, here, 3000), "hold", ms::ConfirmMode::HoldToConfirm), "at its time");
                      checks.expect(!gate.advance(screen, here, 9000).has_value() && gate.view().progress == 1000, "once, and shown full while held");
                      checks.expect(!up(gate, onHold, 9020).has_value() && gate.view().phase == ms::ConfirmPhase::Idle, "the release traces nothing");

                      const auto cancelled = [&](std::string_view what, const std::function<void(ms::ConfirmGate&)>& end) {
                          ms::ConfirmGate held;
                          down(held, onHold, 0);
                          end(held);
                          checks.expect(!held.advance(screen, here, 5000).has_value() && held.view().phase == ms::ConfirmPhase::Idle,
                                        std::format("{} cancels the hold", what));
                      };
                      cancelled("an early release", [&](ms::ConfirmGate& g) { checks.expect(!up(g, onHold, 1999).has_value(), "no trace"); });
                      cancelled("the pointer leaving", [&](ms::ConfirmGate& g) {
                          checks.expect(!g.pointerMove(screen, onArm.x, onArm.y, here, 100).has_value(), "no trace");
                      });
                      cancelled("cancel", [](ms::ConfirmGate& g) { g.cancel(); });
                      cancelled("focus moving", [](ms::ConfirmGate& g) { g.focusChanged("arm"); });
                      cancelled("a layer", [&](ms::ConfirmGate& g) {
                          checks.expect(!g.advance(screen, {.lockout = ms::Lockout::NoLock, .screen = "confirm", .layer = "dialog"}, 100).has_value(),
                                        "no trace");
                      });

                      ms::ConfirmGate key;
                      key.keyDown(screen, "hold", here, 0);
                      checks.expect(tracedAs(key.advance(screen, here, 2000), "hold", ms::ConfirmMode::HoldToConfirm), "a held key");
                      key.cancel();
                      key.keyDown(screen, "hold", here, 3000);
                      key.focusChanged("");
                      checks.expect(!key.advance(screen, here, 9000).has_value(), "losing the focus cancels a key hold");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmSlide{
    "A slide activates at the end of its track and returns short of it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-slide")
            .Given("a SlideToConfirm control", [] {})
            .When("it is dragged", [] {})
            .Then("only a drag from the thumb to the end is traced",
                  [] {
                      mdux::spec::Checks checks;
                      ms::ConfirmGate    gate;
                      down(gate, onThumb, 0);
                      checks.expect(!gate.pointerMove(screen, onThumb.x + travel - 1, onThumb.y, here, 20).has_value(), "one pixel short");
                      checks.expect(!up(gate, onThumb, 40).has_value() && gate.view().phase == ms::ConfirmPhase::Idle, "it returns");
                      down(gate, onThumb, 100);
                      checks.expect(tracedAs(gate.pointerMove(screen, onThumb.x + travel, onThumb.y, here, 120), "slide", ms::ConfirmMode::SlideToConfirm),
                                    "the end");
                      checks.expect(!gate.pointerMove(screen, onThumb.x + travel, onThumb.y, here, 140).has_value(), "once");
                      checks.expect(!up(gate, onThumb, 160).has_value(), "the release traces nothing");

                      down(gate, {slideArea.width / 2, onThumb.y}, 200);
                      checks.expect(!gate.pointerMove(screen, slideArea.width - 1, onThumb.y, here, 220).has_value(), "a drag from the track is none");
                      down(gate, onThumb, 300);
                      checks.expect(!gate.pointerMove(screen, onThumb.x + 20, 0, here, 320).has_value(), "leaving the control");
                      checks.expect(!gate.pointerMove(screen, onThumb.x + travel, onThumb.y, here, 340).has_value(), "does not resume on return");
                      gate.keyDown(screen, "slide", here, 400);
                      checks.expect(!gate.keyUp(screen, "slide", here, 420).has_value() && gate.view().phase == ms::ConfirmPhase::Idle,
                                    "no keyboard path");
                      checks.raise();
                  })
            .Execute();
    }};

/// Two members of one locale set, as a host states them with every input call (#557, ADR-091).
const ms::LocaleKey keyA{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 0};
const ms::LocaleKey keyB{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 1};

const mdux::spec::Register confirmEndsAtALocaleSwitch{
    "An armed confirmation does not survive a locale switch",
    "evidence-unit",
    [] {
        return speclab::Test("medui-confirm-locale-switch")
            .Given("a TwoStep control armed in the locale the host stated", [] {})
            .When("the host states another member and the control is pressed again", [] {})
            .Then("it is disarmed and the second press arms afresh, tracing nothing",
                  [] {
                      mdux::spec::Checks checks;
                      const ms::ConfirmContext inA{.lockout = ms::Lockout{ms::Lockout::NoLock, keyA}, .screen = "confirm"};
                      const ms::ConfirmContext inB{.lockout = ms::Lockout{ms::Lockout::NoLock, keyB}, .screen = "confirm"};
                      ms::ConfirmGate          gate;
                      gate.pointerDown(screen, under(onArm), onArm.x, onArm.y, inA, 0);
                      static_cast<void>(gate.pointerUp(screen, under(onArm), inA, 20));
                      checks.expect(gate.view().phase == ms::ConfirmPhase::Armed, "armed in the first locale");
                      gate.pointerDown(screen, under(onArm), onArm.x, onArm.y, inB, 400);
                      checks.expect(!gate.pointerUp(screen, under(onArm), inB, 420).has_value(), "the second press traces nothing");
                      checks.expect(gate.view().phase == ms::ConfirmPhase::Armed, "it arms afresh, in the new locale");
                      gate.pointerDown(screen, under(onArm), onArm.x, onArm.y, inB, 800);
                      checks.expect(tracedAs(gate.pointerUp(screen, under(onArm), inB, 820), "arm", ms::ConfirmMode::TwoStep), "and the next one is the second of a pair");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
