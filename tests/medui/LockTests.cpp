// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `ScreenLock` (#548): what a locked screen refuses, and every way an unlock
//       attempt succeeds or ends.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-083 Screen lock and cleaning mode
// LLM: the negative cases are the safety ones. Each must end with no request and an idle view.

import std;
import speclab;
import mdux.core.units;
import mdux.evidence.report;
import mdux.medui.confirm;
import mdux.medui.input;
import mdux.medui.limits;
import mdux.medui.lock;
import mdux.medui.navigation;
import mdux.medui.quantity;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::NodeRect haltArea{.x = 0, .y = 0, .width = 200, .height = 64};
constexpr ms::NodeRect applyArea{.x = 200, .y = 0, .width = 200, .height = 64};
constexpr ms::NodeRect lockArea{.x = 0, .y = 80, .width = 320, .height = 160};

[[nodiscard]] constexpr ms::ScreenLockSpec lockSpec(ms::UnlockGesture gesture, std::uint32_t holdMs = 2000) {
    return {.requirement = "SRS-LK",
            .source      = "ui.lock",
            .labelKey    = "STR-A",
            .mode        = ms::LockMode::Lock,
            .unlock      = gesture,
            .holdMs      = gesture == ms::UnlockGesture::HoldToUnlock ? holdMs : 0U};
}

constexpr std::array<ms::CompiledNode, 3> holdNodes{
    ms::CompiledNode{.id = "halt",
                     .bounds = haltArea,
                     .payload = ms::CriticalButtonSpec{.requirement = "SRS-H", .labelKey = "STR-H", .colorToken = "Theme.Colors.PrimaryAction",
                                                       .onPress = ms::SystemEvent::TriggerHalt}},
    ms::CompiledNode{.id = "apply",
                     .bounds = applyArea,
                     .payload = ms::ButtonSpec{.labelKey = "STR-B", .colorToken = "Theme.Colors.PrimaryAction", .source = "ui.apply",
                                               .requirement = "SRS-B"}},
    ms::CompiledNode{.id = "guard", .bounds = lockArea, .payload = lockSpec(ms::UnlockGesture::HoldToUnlock)}};

constexpr std::array<ms::CompiledNode, 3> slideNodes{
    holdNodes[0], holdNodes[1], ms::CompiledNode{.id = "guard", .bounds = lockArea, .payload = lockSpec(ms::UnlockGesture::SlideToUnlock)}};

const ms::ScreenPackage holding{
    .id = "locked", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 240, .nodes = holdNodes};
const ms::ScreenPackage sliding{
    .id = "locked", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 240, .nodes = slideNodes};

const ms::LockContext here{.screen = "locked", .locale = "en-US"};

// The lock is part of every input call: leaving it out does not compile (#548). Each concept below is the call without
// it, and must not be satisfiable.
template <class Screen>
concept lockless_enter = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.enter(screen); };
static_assert(!lockless_enter<ms::ScreenPackage>);
template <class Screen>
concept lockless_openLayer = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.openLayer(screen, screen); };
static_assert(!lockless_openLayer<ms::ScreenPackage>);
template <class Screen>
concept lockless_closeLayer = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.closeLayer(screen); };
static_assert(!lockless_closeLayer<ms::ScreenPackage>);
template <class Screen>
concept lockless_focusNext = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.focusNext(screen); };
static_assert(!lockless_focusNext<ms::ScreenPackage>);
template <class Screen>
concept lockless_focusPrevious = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.focusPrevious(screen); };
static_assert(!lockless_focusPrevious<ms::ScreenPackage>);
template <class Screen>
concept lockless_focusNextGroup = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.focusNextGroup(screen); };
static_assert(!lockless_focusNextGroup<ms::ScreenPackage>);
template <class Screen>
concept lockless_focusPreviousGroup = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.focusPreviousGroup(screen); };
static_assert(!lockless_focusPreviousGroup<ms::ScreenPackage>);
template <class Screen>
concept lockless_focus = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.focus(screen, std::string_view{}); };
static_assert(!lockless_focus<ms::ScreenPackage>);
template <class Screen>
concept lockless_move = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.move(screen, ms::KeyEvent{}); };
static_assert(!lockless_move<ms::ScreenPackage>);
template <class Screen>
concept lockless_rotate = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.rotate(screen, ms::RotaryEvent{}); };
static_assert(!lockless_rotate<ms::ScreenPackage>);
template <class Screen>
concept lockless_pointerPressed = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.pointerPressed(screen, 0, 0); };
static_assert(!lockless_pointerPressed<ms::ScreenPackage>);
template <class Screen>
concept lockless_revalidate = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.revalidate(screen); };
static_assert(!lockless_revalidate<ms::ScreenPackage>);
template <class Screen>
concept lockless_enterDown = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.enterDown(screen, ms::KeyEvent{}); };
static_assert(!lockless_enterDown<ms::ScreenPackage>);
template <class Screen>
concept lockless_enterUp = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.enterUp(screen, ms::KeyEvent{}); };
static_assert(!lockless_enterUp<ms::ScreenPackage>);
template <class Screen>
concept lockless_escape = requires(ms::KeyboardOperator keys, const Screen& screen) { keys.escape(screen, ms::KeyEvent{}, ms::SelectionBinding{}); };
static_assert(!lockless_escape<ms::ScreenPackage>);
template <class Screen>
concept lockless_resolvePress = requires(const Screen& screen) { ms::resolvePress(screen, 0, 0); };
static_assert(!lockless_resolvePress<ms::ScreenPackage>);
template <class Screen>
concept lockless_resolveProductPress = requires(const ms::Navigator& navigator, const Screen& screen) {
    ms::resolveProductPress(navigator, &screen, screen, &screen, 0, 0, false, std::uint64_t{0});
};
static_assert(!lockless_resolveProductPress<ms::ScreenPackage>);
template <class Held>
concept lockless_advance = requires(Held held) { held.advance(std::uint64_t{0}); };
static_assert(!lockless_advance<ms::HeldRepeat>);
// A gesture context cannot be made without a lock state, `{}` included.
static_assert(!std::is_default_constructible_v<ms::Lockout>);
static_assert(!std::is_default_constructible_v<ms::ConfirmContext>);
static_assert(!std::is_default_constructible_v<ms::QuantityContext>);
static_assert(!std::is_default_constructible_v<ms::LimitContext>);

struct Point {
    std::int32_t x{};
    std::int32_t y{};
};
[[nodiscard]] constexpr Point middle(ms::NodeRect rect) {
    return {rect.x + rect.width / 2, rect.y + rect.height / 2};
}
constexpr Point        onHandle = middle(ms::lockControlArea(lockArea));
constexpr Point        onThumb  = middle(ms::lockThumb(lockArea, 0));
constexpr Point        onHalt   = middle(haltArea);
constexpr std::int32_t travel   = ms::lockTravel(lockArea);

/// The host: the lock's state, the gate and the injected events.
struct Host {
    const ms::ScreenPackage* screen{&holding};
    std::array<ms::LockSlot, 1> slots{{{.nodeId = "guard", .locked = true}}};
    ms::LockContext context{here};
    ms::LockGate    gate{};

    [[nodiscard]] ms::LockBinding binding() const {
        return ms::LockBinding::create(*screen, slots).value_or(ms::LockBinding{});
    }
    ms::LockOutcome send(const ms::InputEvent& event, std::uint64_t at) {
        return gate.take(event, *screen, binding(), context, at);
    }
    ms::LockOutcome pointer(ms::PointerKind kind, Point where, std::uint64_t at) {
        return send(ms::PointerEvent{.kind = kind, .x = static_cast<mdux::core::Px>(where.x), .y = static_cast<mdux::core::Px>(where.y)}, at);
    }
    ms::LockOutcome down(Point where, std::uint64_t at) {
        return pointer(ms::PointerKind::Down, where, at);
    }
    ms::LockOutcome move(Point where, std::uint64_t at) {
        return pointer(ms::PointerKind::Move, where, at);
    }
    ms::LockOutcome up(Point where, std::uint64_t at) {
        return pointer(ms::PointerKind::Up, where, at);
    }
    ms::LockOutcome key(ms::KeyKind kind, std::uint64_t at, ms::KeyCode code = ms::KeyCode::Commit) {
        return send(ms::KeyEvent{.kind = kind, .key = code}, at);
    }
    void advance(std::uint64_t at) {
        gate.advance(*screen, binding(), context, at);
    }
    /// A complete hold begun at `from`: whether its release asks to unlock.
    [[nodiscard]] bool holds(std::uint64_t from) {
        down(onHandle, from);
        advance(from + 2000);
        return up(onHandle, from + 2000).unlock.has_value();
    }
};

const mdux::spec::Register lockSuppresses{
    "A locked screen resolves no press and takes no key, a CriticalButton included",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-suppresses")
            .Given("a screen with a lock, a critical button and a button", [] {})
            .When("its controls are pressed with the lock engaged, unbound and open", [] {})
            .Then("only the open lock lets a press resolve",
                  [] {
                      mdux::spec::Checks checks;
                      const std::array<ms::LockSlot, 1> closed{{{.nodeId = "guard", .locked = true}}};
                      const std::array<ms::LockSlot, 1> open{{{.nodeId = "guard", .locked = false}}};
                      const auto                        locked   = ms::LockBinding::create(holding, closed).value();
                      const auto                        unlocked = ms::LockBinding::create(holding, open).value();
                      const auto resolves = [&](ms::NodeRect area, const ms::LockBinding& locks) {
                          const Point at       = middle(area);
                          const auto  resolved = ms::resolvePress(holding, at.x, at.y, locks, {}, {}, {}, {}, {}, {});
                          return resolved.has_value() && resolved->has_value();
                      };
                      for (const ms::NodeRect area : {haltArea, applyArea, lockArea}) {
                          checks.expect(!resolves(area, locked), "engaged takes the press");
                          checks.expect(!resolves(area, {}), "unbound is locked");
                      }
                      checks.expect(resolves(haltArea, unlocked) && resolves(applyArea, unlocked), "open, the controls answer");
                      checks.expect(!resolves(lockArea, unlocked), "an open lock is no control");
                      checks.expect(ms::lockout(holding, locked) == ms::Lockout::Locked && ms::lockout(holding, unlocked) == ms::Lockout::Open
                                        && ms::lockout(holding, {}) == ms::Lockout::Locked,
                                    "the lockout follows the binding");
                      checks.expect(ms::lockedOut(holding, ms::Lockout::NoLock), "a binding that knows of no lock is not enough for a screen with one");

                      ms::KeyboardOperator keys;
                      keys.focusNext(holding, unlocked, {}, {}, {}, {});
                      checks.expect(!keys.focused().empty(), "open, focus moves");
                      keys.focusNext(holding, locked, {}, {}, {}, {});
                      checks.expect(keys.focused().empty(), "locked, the focus is dropped and does not move");
                      keys.focus(holding, "halt", locked, {}, {}, {}, {});
                      const auto pressed = keys.enterDown(holding, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}, locked, {}, {}, {}, {}, {});
                      checks.expect(keys.focused().empty() && !pressed.has_value(), "and Enter asks nothing");

                      const std::array<ms::LockSlot, 1> stranger{{{.nodeId = "halt", .locked = false}}};
                      const std::array<ms::LockSlot, 2> twice{{{.nodeId = "guard"}, {.nodeId = "guard"}}};
                      checks.expect(!ms::LockBinding::create(holding, stranger).has_value(), "a slot names a lock");
                      checks.expect(!ms::LockBinding::create(holding, twice).has_value(), "and names it once");

                      ms::ConfirmGate confirm;
                      confirm.keyDown(holding, "halt", {.lockout = ms::Lockout::Locked, .screen = "locked"}, 0);
                      checks.expect(confirm.view().phase == ms::ConfirmPhase::Idle, "no confirmation starts while locked");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockHolds{
    "A hold unlocks only when it lasts, is released in its window and nothing interrupts it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-hold")
            .Given("a HoldToUnlock lock of 2000 ms", [] {})
            .When("it is held and released, or disturbed", [] {})
            .Then("only the undisturbed hold asks to unlock",
                  [] {
                      mdux::spec::Checks checks;
                      {
                          Host host;
                          host.down(onHandle, 1000);
                          host.advance(2999);
                          checks.expect(host.gate.view().phase == ms::LockPhase::Holding, "holding");
                          host.advance(3000);
                          checks.expect(host.gate.view().phase == ms::LockPhase::Ready, "ready at the hold");
                          const auto asked = host.up(onHandle, 3100);
                          checks.expect(asked.taken && asked.unlock.has_value() && asked.unlock->nodeId == "guard" && asked.unlock->requirement == "SRS-LK"
                                            && asked.unlock->source == "ui.lock" && asked.unlock->gesture == ms::UnlockGesture::HoldToUnlock,
                                        "the release asks, once");
                          checks.expect(host.gate.view().phase == ms::LockPhase::Idle, "and the gate is idle");
                      }
                      const auto none = [&](std::string_view what, const std::function<bool(Host&)>& attempt) {
                          Host host;
                          checks.expect(!attempt(host), std::format("{} asks nothing", what));
                          checks.expect(host.gate.view().phase == ms::LockPhase::Idle, std::format("{} leaves the gate idle", what));
                      };
                      none("a short hold", [](Host& h) {
                          h.down(onHandle, 0);
                          h.advance(1980);
                          const bool asked = h.up(onHandle, 1980).unlock.has_value();
                          h.advance(9000);
                          return asked;
                      });
                      none("a release no advance() made ready", [](Host& h) {
                          h.down(onHandle, 0);
                          return h.up(onHandle, 2500).unlock.has_value();
                      });
                      none("a contact resting past the window", [](Host& h) {
                          h.down(onHandle, 0);
                          h.advance(2000);
                          h.advance(2000 + ms::unlockReleaseWindowMs + 1);
                          return h.up(onHandle, 5000).unlock.has_value();
                      });
                      none("a late release with no advance() since", [](Host& h) {
                          h.down(onHandle, 0);
                          h.advance(2000);
                          return h.up(onHandle, 2001 + ms::unlockReleaseWindowMs).unlock.has_value();
                      });
                      none("a cancelled pointer", [](Host& h) {
                          h.down(onHandle, 0);
                          h.advance(2000);
                          h.pointer(ms::PointerKind::Cancel, onHandle, 2001);
                          return h.up(onHandle, 2002).unlock.has_value();
                      });
                      none("a contact leaving its area and coming back", [](Host& h) {
                          h.down(onHandle, 0);
                          h.move(onHalt, 100);
                          h.move(onHandle, 200);
                          h.advance(2000);
                          return h.up(onHandle, 2100).unlock.has_value();
                      });
                      none("a release off the area", [](Host& h) {
                          h.down(onHandle, 0);
                          h.advance(2000);
                          return h.up(onHalt, 2100).unlock.has_value();
                      });
                      none("a press off the area", [](Host& h) {
                          h.down(onHalt, 0);
                          h.advance(2000);
                          return h.up(onHandle, 2100).unlock.has_value();
                      });
                      none("a second contact, released first", [](Host& h) {
                          h.down(onHandle, 0);
                          h.down(onHalt, 100);
                          h.up(onHalt, 200);
                          h.advance(2000);
                          return h.up(onHandle, 2100).unlock.has_value();
                      });
                      none("a second contact, released last", [](Host& h) {
                          h.down(onHandle, 0);
                          h.advance(2000);
                          h.down(onHandle, 2050);
                          const bool first = h.up(onHandle, 2100).unlock.has_value();
                          return h.up(onHandle, 2150).unlock.has_value() || first;
                      });
                      none("a contact already down elsewhere", [](Host& h) {
                          h.down(onHalt, 0);
                          h.down(onHandle, 500);
                          h.advance(2500);
                          const bool asked = h.up(onHandle, 2600).unlock.has_value();
                          h.up(onHalt, 2700);
                          return asked;
                      });
                      none("a press within the quiet time", [](Host& h) {
                          h.down(onHandle, 0);
                          h.up(onHandle, 10);
                          h.down(onHandle, 10 + ms::minUnlockContactGapMs - 1);
                          h.advance(2500);
                          return h.up(onHandle, 2500).unlock.has_value();
                      });
                      const auto during = [&](std::string_view what, const std::function<void(Host&)>& disturb) {
                          none(what, [&](Host& h) {
                              h.down(onHandle, 100);
                              disturb(h);
                              h.advance(2100);
                              return h.up(onHandle, 2200).unlock.has_value();
                          });
                      };
                      during("another screen", [](Host& h) { h.context.screen = "other"; h.advance(200); h.context.screen = "locked"; });
                      during("a layer opening", [](Host& h) { h.context.layer = "dialog"; h.advance(200); });
                      during("a frame changing", [](Host& h) { h.context.frame = "bar"; h.advance(200); });
                      during("a locale change", [](Host& h) { h.context.locale = "fr-FR"; h.advance(200); });
                      during("a transition", [](Host& h) { h.context.moving = true; h.advance(200); h.context.moving = false; });
                      during("the clock going back", [](Host& h) { h.advance(50); });
                      during("a redeclaration", [](Host& h) { h.screen = &sliding; h.advance(200); h.screen = &holding; });
                      during("the host opening the lock", [](Host& h) { h.slots[0].locked = false; h.advance(200); h.slots[0].locked = true; });
                      during("another key", [](Host& h) { h.key(ms::KeyKind::Down, 200, ms::KeyCode::Back); });
                      during("a commit key repeating unseen", [](Host& h) {
                          h.send(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit, .repeat = true}, 200);
                      });
                      during("text", [](Host& h) { h.send(ms::TextEvent{.scalar = U'a'}, 200); });
                      during("a paste", [](Host& h) {
                          static constexpr std::array<std::uint8_t, 1> bytes{'a'};
                          h.send(ms::PasteEvent{.utf8 = bytes}, 200);
                      });
                      during("the commit key", [](Host& h) { h.key(ms::KeyKind::Down, 200); h.key(ms::KeyKind::Up, 300); });
                      during("focus lost", [](Host& h) { h.gate.focusLost(); });
                      during("a storage rebuild", [](Host& h) { h.gate.cancel(); });

                      const auto besideAKey = [](Host& h) {
                          h.key(ms::KeyKind::Down, 0, ms::KeyCode::DirectionUp);
                          const bool held = h.holds(1000);
                          h.gate.focusLost();
                          return !held && h.holds(10000);
                      };
                      Host beside;
                      checks.expect(besideAKey(beside), "a key held long before starts no hold, until it is forgotten");

                      Host elsewhere;
                      elsewhere.context.screen = "other";
                      checks.expect(!elsewhere.holds(0), "a lock not on display starts nothing");
                      Host framed;
                      framed.context = {.screen = "other", .frame = "locked"};
                      checks.expect(framed.holds(0), "a lock on the frame is on display");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockKeys{
    "The commit key holds a HoldToUnlock lock and nothing slides by key",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-keys")
            .Given("a locked screen", [] {})
            .When("the commit key is held", [] {})
            .Then("only an undisturbed hold of a HoldToUnlock asks",
                  [] {
                      mdux::spec::Checks checks;
                      Host               host;
                      checks.expect(host.key(ms::KeyKind::Down, 0).taken, "taken");
                      host.send(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit, .repeat = true}, 500);
                      host.advance(2000);
                      checks.expect(host.key(ms::KeyKind::Up, 2100).unlock.has_value(), "a held key unlocks, a repeat changing nothing");

                      Host modified;
                      modified.send(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit, .modified = true}, 0);
                      modified.advance(2000);
                      checks.expect(!modified.key(ms::KeyKind::Up, 2100).unlock.has_value(), "a modified press does not");

                      Host mixed;
                      mixed.key(ms::KeyKind::Down, 0);
                      mixed.down(onHandle, 100);
                      mixed.advance(2000);
                      checks.expect(!mixed.up(onHandle, 2050).unlock.has_value() && !mixed.key(ms::KeyKind::Up, 2100).unlock.has_value(),
                                    "a pointer joining it cancels both");

                      Host slide;
                      slide.screen = &sliding;
                      slide.key(ms::KeyKind::Down, 0);
                      slide.advance(5000);
                      checks.expect(!slide.key(ms::KeyKind::Up, 5000).unlock.has_value(), "no key slides");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockSlides{
    "A slide unlocks only when it is made along the whole track, slowly enough, and released there",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-slide")
            .Given("a SlideToUnlock lock", [] {})
            .When("its thumb is dragged", [] {})
            .Then("only a deliberate slide asks",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         at  = [](std::int32_t moved) { return Point{onThumb.x + moved, onThumb.y}; };
                      const auto         run = [&](const std::function<bool(Host&)>& gesture) {
                          Host host;
                          host.screen = &sliding;
                          return gesture(host);
                      };
                      const auto full = [&](Host& h, std::uint64_t over) {
                          h.down(at(0), 0);
                          h.move(at(travel / 2), over / 2);
                          h.move(at(travel), over);
                          return h.up(at(travel), over).unlock.has_value();
                      };
                      checks.expect(run([&](Host& h) { return full(h, ms::minUnlockSlideMs); }), "a whole slide unlocks");
                      checks.expect(!run([&](Host& h) { return full(h, ms::minUnlockSlideMs - 2); }), "a swipe faster than that does not");
                      checks.expect(!run([&](Host& h) {
                                        h.down(at(0), 0);
                                        h.move(at(travel / 2), 400);
                                        return h.up(at(travel / 2), 800).unlock.has_value();
                                    }),
                                    "released short");
                      checks.expect(!run([&](Host& h) {
                                        h.down(at(0), 0);
                                        return h.up(at(travel), 800).unlock.has_value();
                                    }),
                                    "a leap with no path");
                      checks.expect(!run([&](Host& h) {
                                        h.down(at(0), 0);
                                        h.move(at(travel / 2), 300);
                                        h.move({onThumb.x + travel / 2, onHalt.y}, 350);
                                        h.move(at(travel / 2), 400);
                                        h.move(at(travel), 800);
                                        return h.up(at(travel), 900).unlock.has_value();
                                    }),
                                    "leaving the track");
                      checks.expect(!run([&](Host& h) {
                                        h.down(at(travel / 2), 0);
                                        h.move(at(travel), 600);
                                        return h.up(at(travel), 900).unlock.has_value();
                                    }),
                                    "a drag that did not start on the thumb");
                      checks.expect(run([&](Host& h) {
                                        h.screen = &sliding;
                                        h.down(at(0), 0);
                                        h.move(at(travel / 2), 300);
                                        h.advance(60000);
                                        h.move(at(travel), 60100);
                                        return h.up(at(travel), 60200).unlock.has_value();
                                    }),
                                    "a slow slide is still a slide");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockStray{
    "A release of a press made under other conditions completes nothing",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-stray")
            .Given("a press begun while the screen was open, and one begun while locked", [] {})
            .When("the lock engages or opens before the release", [] {})
            .Then("the release is taken from the controls",
                  [] {
                      mdux::spec::Checks checks;
                      Host               host;
                      host.slots[0].locked = false;
                      checks.expect(!host.down(onHalt, 0).taken, "an open screen's press is the host's");
                      host.slots[0].locked = true;
                      host.advance(10);
                      checks.expect(host.up(onHalt, 20).taken, "its release after the lock engaged is the lock's");
                      checks.expect(host.holds(1000), "and a new hold then works");

                      Host other;
                      other.down(onHalt, 0);
                      other.slots[0].locked = false;
                      checks.expect(other.up(onHalt, 100).taken, "a press made while locked is the lock's, opened or not");
                      checks.expect(!other.down(onHalt, 500).taken && !other.up(onHalt, 520).taken, "the next one is the host's");

                      Host lost;
                      lost.down(onHalt, 0);
                      lost.gate.focusLost();
                      lost.slots[0].locked = false;
                      checks.expect(!lost.down(onHalt, 500).taken && !lost.up(onHalt, 520).taken, "a lost release does not leave the screen dead");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockHeldAcross{
    "A contact or key down under the lock stays the lock's until released, whatever is pressed after it opens",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-held-across")
            .Given("contacts and keys held while the screen is locked", [] {})
            .When("the lock opens and more is pressed, repeated, cancelled or lost", [] {})
            .Then("no release or repeat reaches the host until what was held is gone",
                  [] {
                      mdux::spec::Checks checks;
                      Host               host;
                      checks.expect(host.down(onHalt, 0).taken, "pressed under the lock");
                      host.slots[0].locked = false;
                      checks.expect(host.down(onHandle, 500).taken, "a second press while it is held");
                      checks.expect(host.up(onHalt, 600).taken, "either release is taken");
                      checks.expect(host.down(onHalt, 700).taken, "one contact may still be the old one");
                      checks.expect(host.up(onHalt, 710).taken && host.up(onHandle, 720).taken, "until every one is released");
                      checks.expect(!host.down(onHalt, 800).taken && !host.up(onHalt, 820).taken, "then the host's");

                      Host cancelled;
                      cancelled.down(onHalt, 0);
                      cancelled.slots[0].locked = false;
                      checks.expect(!cancelled.pointer(ms::PointerKind::Cancel, onHalt, 100).taken, "a cancel reaches the open host");
                      checks.expect(!cancelled.down(onHalt, 500).taken && !cancelled.up(onHalt, 520).taken, "and clears");

                      Host forgotten;
                      forgotten.down(onHalt, 0);
                      forgotten.gate.focusLost();
                      forgotten.slots[0].locked = false;
                      checks.expect(forgotten.up(onHalt, 100).taken, "a release of a forgotten press is taken");
                      checks.expect(forgotten.key(ms::KeyKind::Up, 120).taken, "a forgotten key's too");

                      const auto repeat = [](Host& h, ms::KeyCode code, std::uint64_t at) {
                          return h.send(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = code, .repeat = true}, at).taken;
                      };
                      Host keys;
                      keys.key(ms::KeyKind::Down, 0, ms::KeyCode::DirectionUp);
                      keys.slots[0].locked = false;
                      checks.expect(repeat(keys, ms::KeyCode::DirectionUp, 100), "its repeats are taken after the open");
                      checks.expect(keys.key(ms::KeyKind::Down, 200, ms::KeyCode::DirectionUp).taken, "and a second key of its code");
                      checks.expect(keys.key(ms::KeyKind::Up, 300, ms::KeyCode::DirectionUp).taken
                                        && keys.key(ms::KeyKind::Up, 310, ms::KeyCode::DirectionUp).taken,
                                    "both releases");
                      checks.expect(!keys.key(ms::KeyKind::Down, 400, ms::KeyCode::DirectionUp).taken
                                        && !repeat(keys, ms::KeyCode::DirectionUp, 450)
                                        && !keys.key(ms::KeyKind::Up, 500, ms::KeyCode::DirectionUp).taken,
                                    "then the host's");

                      Host relocked;
                      relocked.slots[0].locked = false;
                      relocked.key(ms::KeyKind::Down, 0);
                      relocked.slots[0].locked = true;
                      relocked.advance(10);
                      relocked.slots[0].locked = false;
                      relocked.advance(20);
                      checks.expect(relocked.key(ms::KeyKind::Up, 30).taken, "a key held across a relock is the lock's");
                      checks.raise();
                  })
            .Execute();
    }};

// Every sequence of presses, releases, lock changes and cancels up to a depth, against a model that knows which
// contact each release belongs to. The gate does not: it must never hand on a release while a stale contact is down.
const mdux::spec::Register lockExhaustive{
    "No release reaches the host while a contact or key that saw the lock is still down",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-exhaustive")
            .Given("every order of presses, releases, lock changes and cancels", [] {})
            .When("each is given to a fresh gate", [] {})
            .Then("what is handed on never touched the lock",
                  [] {
                      mdux::spec::Checks checks;
                      constexpr int      depth = 7;
                      constexpr int      moves = 6;  // press, release oldest, release newest, toggle, cancel, frame
                      int                total = 1;
                      for (int step = 0; step < depth; ++step) {
                          total *= moves;
                      }
                      std::size_t leaked = 0;
                      std::size_t stuck  = 0;
                      for (const bool keyboard : {false, true}) {
                          for (int sequence = 0; sequence < total; ++sequence) {
                              Host host;
                              host.slots[0].locked = false;
                              std::array<bool, depth> stale{};  // the contacts that are down, oldest first
                              std::size_t             down = 0;
                              bool                    held = false;  // something stale was down since the last time nothing was
                              std::uint64_t           at   = 0;
                              int                     rest = sequence;
                              const auto              see  = [&] {
                                  if (host.slots[0].locked) {
                                      std::ranges::fill(std::span{stale}.first(down), true);
                                  }
                                  held = down > 0 && (held || std::ranges::contains(std::span{stale}.first(down), true));
                              };
                              for (int step = 0; step < depth; ++step, rest /= moves) {
                                  const int move = rest % moves;
                                  at += 100;
                                  if (move == 0) {
                                      stale[down++] = host.slots[0].locked;
                                      static_cast<void>(keyboard ? host.key(ms::KeyKind::Down, at) : host.down(onHalt, at));
                                      see();
                                  } else if ((move == 1 || move == 2) && down > 0) {
                                      const std::size_t which   = move == 1 ? 0 : down - 1;
                                      const bool        tainted = std::ranges::contains(std::span{stale}.first(down), true);
                                      const bool        taken = (keyboard ? host.key(ms::KeyKind::Up, at) : host.up(onHalt, at)).taken;
                                      leaked += !taken && (tainted || host.slots[0].locked) ? 1U : 0U;
                                      // Releases carry no id, so what was stale stays so until nothing is down.
                                      stuck += taken && !held && !host.slots[0].locked ? 1U : 0U;
                                      std::ranges::copy(stale.begin() + which + 1, stale.begin() + down, stale.begin() + which);
                                      --down;
                                      see();
                                  } else if (move == 3) {
                                      host.slots[0].locked = !host.slots[0].locked;
                                      host.advance(at);
                                      see();
                                  } else if (move == 4) {
                                      keyboard ? host.gate.focusLost() : static_cast<void>(host.pointer(ms::PointerKind::Cancel, onHalt, at));
                                      down = 0;
                                      see();
                                  } else if (move == 5) {
                                      host.advance(at);
                                  }
                              }
                          }
                      }
                      // And with a key that is not the gesture's, which can unlock nothing while it is down.
                      constexpr int others = 7;  // gesture down, up; other key down, up; a second passes; focus lost; toggle
                      int           paths  = 1;
                      for (int step = 0; step < depth; ++step) {
                          paths *= others;
                      }
                      std::size_t asked  = 0;
                      std::size_t beside = 0;
                      for (const bool keyboard : {false, true}) {
                          for (int sequence = 0; sequence < paths; ++sequence) {
                              Host          host;
                              std::size_t   held = 0;  // other keys down
                              std::uint64_t at   = 0;
                              int           rest = sequence;
                              for (int step = 0; step < depth; ++step, rest /= others) {
                                  const int move = rest % others;
                                  at += 10;
                                  if (move == 0) {
                                      static_cast<void>(keyboard ? host.key(ms::KeyKind::Down, at) : host.down(onHandle, at));
                                  } else if (move == 1) {
                                      const auto outcome = keyboard ? host.key(ms::KeyKind::Up, at) : host.up(onHandle, at);
                                      if (outcome.unlock.has_value()) {
                                          ++asked;
                                          beside += held > 0 ? 1U : 0U;
                                      }
                                  } else if (move == 2) {
                                      ++held;
                                      static_cast<void>(host.key(ms::KeyKind::Down, at, ms::KeyCode::DirectionUp));
                                  } else if (move == 3 && held > 0) {
                                      --held;
                                      static_cast<void>(host.key(ms::KeyKind::Up, at, ms::KeyCode::DirectionUp));
                                  } else if (move == 4) {
                                      at += 1000;
                                      host.advance(at);
                                  } else if (move == 5) {
                                      host.gate.focusLost();
                                      held = 0;
                                  } else if (move == 6) {
                                      host.slots[0].locked = !host.slots[0].locked;
                                      host.advance(at);
                                  }
                              }
                          }
                      }
                      checks.expect(asked > 0, "the sequences reach an unlock");
                      checks.expect(beside == 0, std::format("{} unlock(s) asked with another key held", beside));
                      checks.expect(leaked == 0, std::format("{} release(s) leaked to the host", leaked));
                      checks.expect(stuck == 0, std::format("{} release(s) were taken with nothing stale", stuck));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockRebuilt{
    "A gesture begun on one lock does not unlock a rebuilt one that differs in anything",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-rebuilt")
            .Given("a hold begun on a lock", [] {})
            .When("the package is rebuilt before the release, the same or changed in one property", [] {})
            .Then("only the identical rebuild unlocks",
                  [] {
                      mdux::spec::Checks checks;
                      struct Rebuild {
                          std::array<ms::CompiledNode, 3> nodes{holdNodes};
                          ms::ScreenPackage               package{holding};
                          ms::ScreenLockSpec              spec{lockSpec(ms::UnlockGesture::HoldToUnlock)};
                      };
                      const auto unlocks = [](const std::function<void(Rebuild&)>& change) {
                          Rebuild rebuild;
                          change(rebuild);
                          rebuild.nodes[2].payload = rebuild.spec;
                          rebuild.package.nodes    = rebuild.nodes;
                          Host host;
                          host.down(onHandle, 100);
                          host.screen          = &rebuild.package;
                          host.slots[0].nodeId = rebuild.nodes[2].id;
                          host.context.screen  = "locked";
                          host.advance(2100);
                          return host.up(onHandle, 2200).unlock.has_value();
                      };
                      checks.expect(unlocks([](Rebuild&) {}), "the same lock in other storage");
                      const auto not_ = [&](std::string_view what, const std::function<void(Rebuild&)>& change) {
                          checks.expect(!unlocks(change), std::format("another {} does not unlock", what));
                      };
                      not_("node id", [](Rebuild& r) { r.nodes[2].id = "other"; });
                      not_("package id", [](Rebuild& r) { r.package.id = "rebuilt"; });
                      not_("schema version", [](Rebuild& r) { ++r.package.schemaVersion; });
                      not_("surface", [](Rebuild& r) { ++r.package.surfaceHeight; });
                      not_("direction", [](Rebuild& r) { r.package.direction = ms::LayoutDirection::RightToLeft; });
                      not_("x", [](Rebuild& r) { ++r.nodes[2].bounds.x; });
                      not_("y", [](Rebuild& r) { ++r.nodes[2].bounds.y; });
                      not_("width", [](Rebuild& r) { ++r.nodes[2].bounds.width; });
                      not_("height", [](Rebuild& r) { ++r.nodes[2].bounds.height; });
                      not_("mirroring", [](Rebuild& r) { r.nodes[2].mirrored = true; });
                      not_("glyph bound", [](Rebuild& r) { ++r.nodes[2].glyphBound; });
                      not_("page", [](Rebuild& r) { r.nodes[2].page = {.owner = 1}; });
                      not_("requirement", [](Rebuild& r) { r.spec.requirement = "SRS-OTHER"; });
                      not_("source", [](Rebuild& r) { r.spec.source = "ui.other"; });
                      not_("label", [](Rebuild& r) { r.spec.labelKey = "STR-OTHER"; });
                      not_("mode", [](Rebuild& r) { r.spec.mode = ms::LockMode::Cleaning; });
                      not_("gesture", [](Rebuild& r) { r.spec.unlock = ms::UnlockGesture::SlideToUnlock; });
                      not_("hold time", [](Rebuild& r) { r.spec.holdMs += 20; });
                      checks.raise();
                  })
            .Execute();
    }};

/// A screen with no lock of its own, shown with the frame that has it.
const ms::ScreenPackage child{.id            = "child",
                              .schemaVersion = mdux::evidence::kSchemaVersion,
                              .surfaceWidth  = 400,
                              .surfaceHeight = 240,
                              .nodes         = std::span{holdNodes}.first(2)};

const mdux::spec::Register lockSilence{
    "A binding that does not state the frame's lock open lets no entry point act on a child screen",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-silence")
            .Given("a frame with a lock, bound with no slot, and a child screen without one", [] {})
            .When("each input entry point is given that binding for the child", [] {})
            .Then("none of them acts",
                  [] {
                      mdux::spec::Checks                checks;
                      const std::array<ms::LockSlot, 1> opened{{{.nodeId = "guard", .locked = false}}};
                      const auto                        open   = ms::LockBinding::create(holding, opened).value();
                      const auto                        unsaid = ms::LockBinding::create(holding, {}).value();
                      const auto                        none   = ms::LockBinding::unbound(child);

                      checks.expect(unsaid.engaged() && ms::LockBinding{}.engaged() && ms::LockBinding::unbound(holding).engaged(), "silence is engaged");
                      checks.expect(!none.engaged() && !open.engaged() && !ms::LockBinding::create(child, {}).value().engaged(),
                                    "no lock, or a lock stated open, is not");

                      const Point at       = middle(haltArea);
                      const auto  resolves = [&](const ms::LockBinding& locks) {
                          const auto resolved = ms::resolvePress(child, at.x, at.y, locks);
                          return resolved.has_value() && resolved->has_value();
                      };
                      checks.expect(resolves(none) && resolves(open), "the child answers when nothing locks it");
                      checks.expect(!resolves(unsaid) && !resolves({}), "resolvePress");

                      const ms::KeyEvent commit{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                      const ms::KeyEvent release{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                      const ms::KeyEvent forward{.kind = ms::KeyKind::Down, .key = ms::KeyCode::DirectionRight};
                      const ms::KeyEvent back{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Back};
                      const auto         dropsFocus = [&](std::string_view name, const std::function<void(ms::KeyboardOperator&)>& call) {
                          ms::KeyboardOperator keys;
                          keys.focus(child, "halt", open);
                          checks.expect(keys.focused() == "halt", std::format("{}: focused while open", name));
                          call(keys);
                          checks.expect(keys.focused().empty(), name);
                      };
                      dropsFocus("enter", [&](auto& keys) {
                          keys.enter(child, unsaid);
                      });
                      dropsFocus("openLayer", [&](auto& keys) {
                          keys.openLayer(child, holding, unsaid);
                      });
                      dropsFocus("closeLayer", [&](auto& keys) {
                          keys.closeLayer(child, unsaid);
                      });
                      dropsFocus("focusNext", [&](auto& keys) {
                          keys.focusNext(child, unsaid);
                      });
                      dropsFocus("focusPrevious", [&](auto& keys) {
                          keys.focusPrevious(child, unsaid);
                      });
                      dropsFocus("focusNextGroup", [&](auto& keys) {
                          keys.focusNextGroup(child, unsaid);
                      });
                      dropsFocus("focusPreviousGroup", [&](auto& keys) {
                          keys.focusPreviousGroup(child, unsaid);
                      });
                      dropsFocus("focus", [&](auto& keys) {
                          keys.focus(child, "apply", unsaid);
                      });
                      dropsFocus("move", [&](auto& keys) {
                          keys.move(child, forward, unsaid);
                      });
                      dropsFocus("rotate", [&](auto& keys) {
                          keys.rotate(child, ms::RotaryEvent{.detents = 1}, unsaid);
                      });
                      dropsFocus("pointerPressed", [&](auto& keys) {
                          keys.pointerPressed(child, at.x, at.y, unsaid);
                      });
                      dropsFocus("revalidate", [&](auto& keys) {
                          keys.revalidate(child, unsaid);
                      });
                      dropsFocus("enterDown", [&](auto& keys) {
                          checks.expect(!keys.enterDown(child, commit, unsaid).has_value(), "no commit");
                      });
                      dropsFocus("enterUp", [&](auto& keys) {
                          const auto action = keys.enterUp(child, release, unsaid);
                          checks.expect(action.has_value() && !action->has_value(), "no activation");
                      });
                      dropsFocus("escape", [&](auto& keys) {
                          const auto action = keys.escape(child, back, {}, unsaid);
                          checks.expect(action.has_value() && !action->has_value(), "no cancel");
                      });

                      ms::PressAction repeating{.nodeId = "apply", .requirement = "SRS-B"};
                      repeating.repeat = {.delayMs = 500, .intervalMs = 100};
                      ms::HeldRepeat held;
                      checks.expect(held.press(repeating, 0, ms::Lockout::NoLock).has_value() && held.advance(500, ms::lockout(child, open)).has_value(), "it repeats while open");
                      checks.expect(!held.advance(600, ms::lockout(child, unsaid)).has_value() && !held.holding(), "HeldRepeat::advance");

                      checks.expect(ms::lockout(child, unsaid) == ms::Lockout::Locked && ms::lockout(child, open) == ms::Lockout::NoLock,
                                    "a gesture context is given the frame's lock");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lockProduct{
    "A product press resolves nothing while the frame's lock is not stated open",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-product")
            .Given("a frame with a lock over a child screen", [] {})
            .When("the child's control is pressed through the product", [] {})
            .Then("only a binding that states the lock open resolves it",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<std::string_view, 1> screens{"child"};
                      static constexpr ms::ProductPackage              product{.id = "p", .start = "child", .frame = "locked", .screens = screens};
                      const ms::Navigator                              navigator{product};
                      static constexpr std::array<ms::CompiledNode, 1> guarded{holdNodes[2]};
                      const ms::ScreenPackage                          frame{.id            = "locked",
                                                                             .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                             .surfaceWidth  = 400,
                                                                             .surfaceHeight = 240,
                                                                             .nodes         = guarded};
                      const std::array<ms::LockSlot, 1>                opened{{{.nodeId = "guard", .locked = false}}};
                      const Point                                      at       = middle(haltArea);
                      const auto                                       resolves = [&](const ms::LockBinding& locks) {
                          const auto pressed =
                              ms::resolveProductPress(navigator, &frame, child, nullptr, mdux::core::Px{at.x}, mdux::core::Px{at.y}, false, 0, locks);
                          return pressed.has_value() && pressed->has_value();
                      };
                      checks.expect(resolves(ms::LockBinding::create(frame, opened).value()), "stated open");
                      checks.expect(!resolves(ms::LockBinding::create(frame, {}).value()), "no slot");
                      checks.expect(!resolves({}), "a default binding");
                      checks.expect(!resolves(ms::LockBinding::unbound(child)), "the child's binding says nothing of the frame's lock");
                      checks.raise();
                  })
            .Execute();
    }};

/// Two members of one locale set, as a host states them with every input call (#557, ADR-091).
const ms::LocaleKey keyA{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 0};
const ms::LocaleKey keyB{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 1};

const mdux::spec::Register lockHoldEndsAtALocaleSwitch{
    "A hold to unlock does not complete across a locale switch",
    "evidence-unit",
    [] {
        return speclab::Test("medui-lock-locale-switch")
            .Given("a hold begun in the locale the host stated", [] {})
            .When("the host states another member before it is released", [] {})
            .Then("the release asks for no unlock",
                  [] {
                      mdux::spec::Checks checks;
                      Host               host;
                      const auto         under = [&](const ms::LocaleKey& key) { return host.binding().speaking(key); };
                      const auto         at    = [&](ms::PointerKind kind) {
                          return ms::PointerEvent{.kind = kind, .x = static_cast<mdux::core::Px>(onHandle.x), .y = static_cast<mdux::core::Px>(onHandle.y)};
                      };
                      static_cast<void>(host.gate.take(at(ms::PointerKind::Down), *host.screen, under(keyA), host.context, 0));
                      host.gate.advance(*host.screen, under(keyB), host.context, 2000);
                      checks.expect(!host.gate.take(at(ms::PointerKind::Up), *host.screen, under(keyB), host.context, 2000).unlock.has_value(),
                                    "a full hold across the switch unlocks nothing");
                      static_cast<void>(host.gate.take(at(ms::PointerKind::Down), *host.screen, under(keyA), host.context, 10000));
                      host.gate.advance(*host.screen, under(keyA), host.context, 12000);
                      checks.expect(host.gate.take(at(ms::PointerKind::Up), *host.screen, under(keyA), host.context, 12000).unlock.has_value(),
                                    "the same hold in one locale does");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
