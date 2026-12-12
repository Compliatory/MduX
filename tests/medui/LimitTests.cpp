// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for a `LimitEditor` (#542): the pairs a binding refuses, what is committed, and every way an
//       edit ends without changing either limit.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-077 Paired alarm limits
// LLM: the negative cases are the safety ones; each must end with no commit, the partner unmoved, nothing clamped.

import std;
import speclab;
import mdux.core.units;
import mdux.evidence.report;
import mdux.medui.input;
import mdux.medui.limits;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::NodeRect area{.x = 0, .y = 0, .width = 392, .height = 232};

/// 40 to 240 on a step of five.
constexpr ms::LimitSpec pressure{.requirement = "SRS-1",
                                 .lowSource   = "alarm.low",
                                 .highSource  = "alarm.high",
                                 .colorToken  = "Theme.Colors.Title",
                                 .minimum     = 40,
                                 .maximum     = 240,
                                 .step        = 5,
                                 .unitId      = "mmHg",
                                 .pattern     = "### mmHg"};

constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id = "pressure", .bounds = area, .payload = pressure}};

const ms::ScreenPackage screen{
    .id = "limits", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = nodes};

constexpr std::array<ms::LimitSlot, 1> inForce{ms::LimitSlot{.nodeId = "pressure", .low = 80, .high = 160}};

[[nodiscard]] ms::LimitContext at(std::uint64_t nowMs, std::span<const ms::LimitSlot> values = inForce) {
    return {.lockout = ms::Lockout::NoLock, .screen = "limits", .nowMs = nowMs, .locale = "en-US", .values = values};
}

/// A press on a track, resolved to `value`, or on an answer.
[[nodiscard]] ms::PressAction on(ms::LimitPart part, std::int64_t value = 0) {
    return {.nodeId = "pressure", .requirement = "SRS-1", .option = static_cast<std::uint32_t>(part), .limit = ms::LimitPress{.part = part, .at = value}};
}

/// A pointer edit of `part` put at `value` at `nowMs`.
[[nodiscard]] ms::LimitEntry staged(ms::LimitPart part, std::int64_t value, std::uint64_t nowMs = 1000) {
    ms::LimitEntry entry;
    entry.pointerDown(screen, on(part, value), at(nowMs));
    static_cast<void>(entry.pointerUp(screen, on(part, value), at(nowMs)));
    return entry;
}

[[nodiscard]] std::optional<ms::LimitCommit> confirm(ms::LimitEntry& entry, std::uint64_t nowMs = 2000) {
    entry.pointerDown(screen, on(ms::LimitPart::Confirm), at(nowMs));
    return entry.pointerUp(screen, on(ms::LimitPart::Confirm), at(nowMs + 20));
}

[[nodiscard]] ms::KeyEvent keyDown(ms::KeyCode code) {
    return {.kind = ms::KeyKind::Down, .key = code};
}

/// A keyboard edit of limit `part` (0 low, 1 high) opened at `nowMs`.
[[nodiscard]] ms::LimitEntry opened(std::uint32_t part, std::uint64_t nowMs = 1000, std::span<const ms::LimitSlot> values = inForce) {
    ms::LimitEntry entry;
    entry.keyDown(screen, "pressure", part, at(nowMs, values));
    static_cast<void>(entry.keyUp(screen, "pressure", part, at(nowMs, values)));
    return entry;
}

const mdux::spec::Register limitLocked{"A locked context starts no limit edit", "evidence-unit", [] {
                                           return speclab::Test("medui-limit-locked")
                                               .Given("a locked screen", [] {})
                                               .When("a limit is edited by pointer and by key", [] {})
                                               .Then("nothing starts",
                                                     [] {
                                                         mdux::spec::Checks checks;
                                                         ms::LimitContext   locked = at(1000);
                                                         locked.lockout            = ms::Lockout::Locked;
                                                         ms::LimitEntry pointer;
                                                         pointer.pointerDown(screen, on(ms::LimitPart::Low, 90), locked);
                                                         static_cast<void>(pointer.pointerUp(screen, on(ms::LimitPart::Low, 90), locked));
                                                         ms::LimitEntry keys;
                                                         keys.keyDown(screen, "pressure", 0, locked);
                                                         static_cast<void>(keys.keyUp(screen, "pressure", 0, locked));
                                                         checks.expect(!pointer.view().editing && !keys.view().editing, "idle");
                                                         checks.raise();
                                                     })
                                               .Execute();
                                       }};

const mdux::spec::Register limitBindings{
    "Inverted, equal, off-grid and out-of-range pairs are refused and never clamped",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-bindings")
            .Given("a pressure from 40 to 240 on a step of five", [] {})
            .When("pairs are bound", [] {})
            .Then("only a pair on the grid, in range and strictly ordered is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         bound = [&](std::int64_t low, std::int64_t high) {
                          const std::array<ms::LimitSlot, 1> slots{ms::LimitSlot{.nodeId = "pressure", .low = low, .high = high}};
                          const auto                         made = ms::LimitBinding::create(screen, slots);
                          return made.has_value() ? std::optional<ms::ScreenError>{} : std::optional{made.error()};
                      };
                      checks.expect(!bound(80, 160), "an ordered pair");
                      checks.expect(!bound(40, 240), "the ends of the range");
                      checks.expect(!bound(80, 85), "one step apart");
                      checks.expect(bound(160, 80) == ms::ScreenError::LimitsNotOrdered, "inverted");
                      checks.expect(bound(80, 80) == ms::ScreenError::LimitsNotOrdered, "equal");
                      checks.expect(bound(82, 160) == ms::ScreenError::LimitOffGrid, "low off the grid");
                      checks.expect(bound(80, 161) == ms::ScreenError::LimitOffGrid, "high off the grid");
                      checks.expect(bound(35, 160) == ms::ScreenError::LimitOutOfRange, "low below the range");
                      checks.expect(bound(80, 245) == ms::ScreenError::LimitOutOfRange, "high above the range");
                      const std::array<ms::LimitSlot, 1> unknown{ms::LimitSlot{.nodeId = "other", .low = 80, .high = 160}};
                      checks.expect(!ms::LimitBinding::create(screen, unknown).has_value(), "an unknown node");
                      const std::array<ms::LimitSlot, 2> twice{inForce[0], inForce[0]};
                      checks.expect(!ms::LimitBinding::create(screen, twice).has_value(), "a node bound twice");
                      checks.expect(ms::proposeLimit(pressure, ms::LimitSide::Low, 160, 160).error() == ms::ScreenError::LimitsNotOrdered, "meeting");
                      checks.expect(ms::proposeLimit(pressure, ms::LimitSide::High, 80, 75).error() == ms::ScreenError::LimitsNotOrdered, "crossing");
                      checks.expect(ms::proposeLimit(pressure, ms::LimitSide::High, 80, 85).value_or(0) == 85, "one step above is taken");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitCommits{
    "A confirmed proposal changes one limit, once",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-commit")
            .Given("limits of 80 and 160", [] {})
            .When("each is edited by pointer and by keys, and confirmed", [] {})
            .Then("one commit names the limit, its value and the partner that stays",
                  [] {
                      mdux::spec::Checks checks;
                      ms::LimitEntry     low = staged(ms::LimitPart::Low, 90);
                      checks.expect(low.view().editing && low.view().proposed == 90 && low.view().side == ms::LimitSide::Low, "proposed");
                      const auto first = confirm(low);
                      checks.expect(first && first->value == 90 && first->previous == 80 && first->partner == 160 && first->side == ms::LimitSide::Low
                                        && first->source == "alarm.low" && first->unitId == "mmHg" && first->requirement == "SRS-1",
                                    "the low limit is committed");
                      checks.expect(!confirm(low, 3000).has_value() && !low.view().editing, "once");

                      ms::LimitEntry high = opened(1);
                      checks.expect(high.view().editing && high.view().proposed == 160, "Enter opens on the value in force");
                      checks.expect(high.step(screen, "pressure", 1, keyDown(ms::KeyCode::DirectionUp), at(1100)), "up is consumed");
                      checks.expect(high.step(screen, "pressure", 1, keyDown(ms::KeyCode::CaretRight), at(1100)), "and right");
                      checks.expect(high.step(screen, "pressure", 1, keyDown(ms::KeyCode::DirectionLeft), at(1100)), "and left");
                      checks.expect(high.view().proposed == 165, "two steps up and one down");
                      checks.expect(high.rotate(screen, "pressure", 1, {.kind = ms::RotaryKind::Turn, .detents = 2}, at(1100)), "the encoder");
                      checks.expect(high.view().proposed == 175, "two detents");
                      high.keyDown(screen, "pressure", 1, at(2000));
                      const auto second = high.keyUp(screen, "pressure", 1, at(2020));
                      checks.expect(second && second->value == 175 && second->side == ms::LimitSide::High && second->partner == 80
                                        && second->source == "alarm.high",
                                    "the high limit is committed");

                      ms::LimitEntry unchanged = opened(0);
                      unchanged.keyDown(screen, "pressure", 0, at(2000));
                      checks.expect(!unchanged.keyUp(screen, "pressure", 0, at(2020)).has_value() && !unchanged.view().editing,
                                    "confirming what is in force closes and commits nothing");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitCrossing{
    "An edit that would cross or meet the partner is refused with the partner unchanged",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-crossing")
            .Given("limits of 80 and 160", [] {})
            .When("one is put at or past the other", [] {})
            .Then("the refusal is shown and nothing can be confirmed",
                  [] {
                      mdux::spec::Checks checks;
                      for (const auto& [part, value] : {std::pair{ms::LimitPart::Low, std::int64_t{160}},
                                                       std::pair{ms::LimitPart::Low, std::int64_t{200}},
                                                       std::pair{ms::LimitPart::High, std::int64_t{80}},
                                                       std::pair{ms::LimitPart::High, std::int64_t{40}}}) {
                          ms::LimitEntry entry = staged(part, value);
                          const auto     held  = part == ms::LimitPart::Low ? 80 : 160;
                          checks.expect(entry.view().crossed && entry.view().proposed == held, std::format("{} is refused, not clamped", value));
                          checks.expect(!confirm(entry).has_value(), "and cannot be confirmed");
                          entry.keyDown(screen, "pressure", static_cast<std::uint32_t>(part), at(5000));
                          checks.expect(!entry.keyUp(screen, "pressure", static_cast<std::uint32_t>(part), at(5020)).has_value(), "nor by a key");
                      }
                      static constexpr std::array<ms::LimitSlot, 1> close{ms::LimitSlot{.nodeId = "pressure", .low = 80, .high = 90}};
                      ms::LimitEntry stepped = opened(0, 1000, close);
                      static_cast<void>(stepped.step(screen, "pressure", 0, keyDown(ms::KeyCode::DirectionUp), at(1100, close)));
                      static_cast<void>(stepped.step(screen, "pressure", 0, keyDown(ms::KeyCode::DirectionUp), at(1200, close)));
                      checks.expect(stepped.view().crossed && stepped.view().proposed == 85, "a step onto the partner is refused");
                      stepped.keyDown(screen, "pressure", 0, at(2000, close));
                      checks.expect(!stepped.keyUp(screen, "pressure", 0, at(2020, close)).has_value(), "and 85 is not confirmed from the refusal");
                      static_cast<void>(stepped.step(screen, "pressure", 0, keyDown(ms::KeyCode::CaretEnd), at(2100, close)));
                      checks.expect(stepped.view().crossed && stepped.view().proposed == 85, "the end of the range crosses too");
                      static_cast<void>(stepped.step(screen, "pressure", 0, keyDown(ms::KeyCode::DirectionDown), at(2200, close)));
                      checks.expect(!stepped.view().crossed && stepped.view().proposed == 80, "a valid step clears it");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitAbandoned{
    "An edit interrupted, or whose ground moved, changes neither limit",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-abandoned")
            .Given("a proposed high limit", [] {})
            .When("something interrupts it before it is confirmed", [] {})
            .Then("the edit is gone and nothing was committed",
                  [] {
                      mdux::spec::Checks checks;
                      const auto abandoned = [&](std::string_view what, const std::function<void(ms::LimitEntry&)>& end) {
                          ms::LimitEntry entry = staged(ms::LimitPart::High, 200);
                          end(entry);
                          checks.expect(!entry.view().editing, std::format("{} abandons it", what));
                          checks.expect(!confirm(entry, 90000).has_value(), "and a confirm commits nothing");
                      };
                      const auto observed = [](ms::LimitContext context, std::span<const std::string_view> off = {}) {
                          return [context, off](ms::LimitEntry& e) { e.observe(screen, context, off); };
                      };
                      abandoned("cancel", [](ms::LimitEntry& e) { e.cancel(); });
                      abandoned("focus moving", [](ms::LimitEntry& e) { e.focusChanged("other", 0); });
                      abandoned("focus on the other limit", [](ms::LimitEntry& e) { e.focusChanged("pressure", 0); });
                      abandoned("a press elsewhere", [](ms::LimitEntry& e) { e.pointerDown(screen, std::nullopt, at(1100)); });
                      abandoned("Back", [](ms::LimitEntry& e) {
                          static_cast<void>(e.step(screen, "pressure", 1, keyDown(ms::KeyCode::Back), at(1100)));
                      });
                      abandoned("the cancel answer", [](ms::LimitEntry& e) {
                          e.pointerDown(screen, on(ms::LimitPart::Cancel), at(1100));
                          static_cast<void>(e.pointerUp(screen, on(ms::LimitPart::Cancel), at(1120)));
                      });
                      abandoned("a drag released off its track", [](ms::LimitEntry& e) {
                          e.pointerDown(screen, on(ms::LimitPart::High, 200), at(1100));
                          static_cast<void>(e.pointerUp(screen, on(ms::LimitPart::Low, 100), at(1120)));
                      });
                      ms::LimitContext changed = at(1100);
                      changed.screen           = "other";
                      abandoned("another screen", observed(changed));
                      changed       = at(1100);
                      changed.layer = "dialog";
                      abandoned("a layer", observed(changed));
                      changed        = at(1100);
                      changed.moving = true;
                      abandoned("a transition", observed(changed));
                      changed        = at(1100);
                      changed.locale = "fr-FR";
                      abandoned("another locale", observed(changed));
                      abandoned("time going back", observed(at(999)));
                      abandoned("idle time", observed(at(1000 + ms::limitIdleTimeoutMs)));
                      static constexpr std::array<ms::LimitSlot, 1> partner{ms::LimitSlot{.nodeId = "pressure", .low = 85, .high = 160}};
                      abandoned("the partner changing", observed(at(1100, partner)));
                      static constexpr std::array<ms::LimitSlot, 1> own{ms::LimitSlot{.nodeId = "pressure", .low = 80, .high = 165}};
                      abandoned("the edited limit changing", observed(at(1100, own)));
                      abandoned("the pair unbound", observed(at(1100, {})));
                      static constexpr std::array<std::string_view, 1> off{"pressure"};
                      abandoned("a disabled control", observed(at(1100), off));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitKeyboardAndPointer{
    "Losing the keyboard, a redeclared editor and stray releases end an edit or leave it alone as they should",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-lost-keyboard")
            .Given("edits made by keys and by pointer", [] {})
            .When("the focus is lost, the editor is declared otherwise or an unrelated release arrives", [] {})
            .Then("a keyboard edit ends with the focus, a pointer edit survives it, and nothing is confirmed against another declaration",
                  [] {
                      mdux::spec::Checks checks;

                      ms::LimitEntry keyed = opened(1);
                      static_cast<void>(keyed.step(screen, "pressure", 1, keyDown(ms::KeyCode::DirectionUp), at(1100)));
                      keyed.focusChanged("", 0);
                      checks.expect(!keyed.view().editing, "focus lost ends a keyboard edit");
                      checks.expect(!confirm(keyed).has_value(), "and nothing confirms it");

                      ms::LimitEntry touched = staged(ms::LimitPart::High, 200);
                      touched.focusChanged("", 0);
                      checks.expect(touched.view().editing, "a pointer edit holds no focus to lose");
                      touched.keyDown(screen, "pressure", 1, at(2000));
                      touched.focusChanged("", 0);
                      checks.expect(!touched.view().editing, "once the keyboard has it, losing the focus ends it");

                      ms::LimitEntry taken = opened(1);
                      taken.pointerDown(screen, on(ms::LimitPart::High, 200), at(1500));
                      static_cast<void>(taken.pointerUp(screen, on(ms::LimitPart::High, 200), at(1500)));
                      taken.focusChanged("", 0);
                      checks.expect(taken.view().editing, "the pointer taking it over keeps it");
                      checks.expect(taken.step(screen, "", 0, keyDown(ms::KeyCode::Back), at(1600)) && !taken.view().editing,
                                    "Back drops a pointer edit though nothing is focused");

                      ms::LimitContext covered = at(1000);
                      covered.layer            = "dialog";
                      ms::LimitEntry late;
                      late.keyDown(screen, "pressure", 1, covered);
                      static_cast<void>(late.keyUp(screen, "pressure", 1, at(1100)));
                      checks.expect(!late.view().editing, "a key pressed under a layer opens nothing after it");

                      ms::LimitEntry moved;
                      moved.keyDown(screen, "pressure", 1, at(1000));
                      moved.focusChanged("pressure", 0);
                      static_cast<void>(moved.keyUp(screen, "pressure", 1, at(1100)));
                      checks.expect(!moved.view().editing, "nor one the focus has left");

                      // A press still down is held to what it was made on, as a live edit is.
                      static constexpr std::array<ms::LimitSlot, 1> moveable{ms::LimitSlot{.nodeId = "pressure", .low = 80, .high = 165}};
                      ms::LimitSpec                                 rescaled = pressure;
                      rescaled.maximum                                       = 300;
                      const std::array<ms::CompiledNode, 1> rescaledNodes{ms::CompiledNode{.id = "pressure", .bounds = area, .payload = rescaled}};
                      const ms::ScreenPackage               rescaledScreen{.id            = "limits",
                                                                           .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth  = 400,
                                                                           .surfaceHeight = 480,
                                                                           .nodes         = rescaledNodes};
                      const auto                            pending = [&](std::string_view what, const std::function<void(ms::LimitEntry&)>& between) {
                          ms::LimitEntry entry;
                          entry.keyDown(screen, "pressure", 1, at(1000));
                          checks.expect(entry.node().empty() && !entry.view().editing, "nothing is edited yet");
                          between(entry);
                          static_cast<void>(entry.keyUp(screen, "pressure", 1, at(1200)));
                          checks.expect(!entry.view().editing, std::format("{} drops the pending press", what));
                      };
                      ms::LimitContext french = at(1100);
                      french.locale           = "fr-FR";
                      pending("another locale", [&](ms::LimitEntry& e) { e.observe(screen, french); });
                      pending("a limit moving", [&](ms::LimitEntry& e) { e.observe(screen, at(1100, moveable)); });
                      pending("the pair unbound", [&](ms::LimitEntry& e) { e.observe(screen, at(1100, {})); });
                      pending("a redeclaration", [&](ms::LimitEntry& e) { e.observe(rescaledScreen, at(1100)); });
                      // The same, where nothing sees the change before the key comes up.
                      ms::LimitContext released = french;
                      released.nowMs            = 1200;
                      for (const auto& [what, owner, context] :
                           {std::tuple{"locale", &screen, released},
                            std::tuple{"limit", &screen, at(1200, moveable)},
                            std::tuple{"declaration", &rescaledScreen, at(1200)}}) {
                          ms::LimitEntry entry;
                          entry.keyDown(screen, "pressure", 1, at(1000));
                          static_cast<void>(entry.keyUp(*owner, "pressure", 1, context));
                          checks.expect(!entry.view().editing, std::format("a {} changed by the release opens nothing", what));
                      }

                      ms::LimitEntry dragged;
                      dragged.pointerDown(screen, on(ms::LimitPart::High, 200), at(1000));
                      static_cast<void>(dragged.keyUp(screen, "", 0, at(1010)));
                      static_cast<void>(dragged.pointerUp(screen, on(ms::LimitPart::Low, 100), at(1020)));
                      checks.expect(!dragged.view().editing, "a key coming up does not swallow the end of a drag");

                      for (const std::string_view what : {"range", "unit", "source"}) {
                          ms::LimitSpec other = pressure;
                          if (what == "range") {
                              other.maximum = 300;
                          } else if (what == "unit") {
                              other.unitId = "kPa";
                          } else {
                              other.highSource = "alarm.other";
                          }
                          const std::array<ms::CompiledNode, 1> redeclared{ms::CompiledNode{.id = "pressure", .bounds = area, .payload = other}};
                          const ms::ScreenPackage               again{.id            = "limits",
                                                                      .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                      .surfaceWidth  = 400,
                                                                      .surfaceHeight = 480,
                                                                      .nodes         = redeclared};
                          ms::LimitEntry released = staged(ms::LimitPart::High, 200);
                          released.pointerDown(screen, on(ms::LimitPart::Confirm), at(2000));
                          checks.expect(!released.pointerUp(again, on(ms::LimitPart::Confirm), at(2020)).has_value() && !released.view().editing,
                                        std::format("a release after the {} changed confirms nothing", what));
                          ms::LimitEntry entered = staged(ms::LimitPart::High, 200);
                          entered.keyDown(screen, "pressure", 1, at(2000));
                          checks.expect(!entered.keyUp(again, "pressure", 1, at(2020)).has_value() && !entered.view().editing,
                                        std::format("nor a key after the {} changed", what));
                          ms::LimitEntry watched = staged(ms::LimitPart::High, 200);
                          watched.observe(again, at(1100));
                          checks.expect(!watched.view().editing, "and the next frame no longer shows it");
                      }

                      const ms::ScreenPackage elsewhere{
                          .id = "elsewhere", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = nodes};
                      ms::LimitEntry foreign = staged(ms::LimitPart::High, 200);
                      foreign.keyDown(screen, "pressure", 1, at(2000));
                      checks.expect(!foreign.keyUp(elsewhere, "pressure", 1, at(2020)).has_value() && !foreign.view().editing,
                                    "a key released on another package confirms nothing");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitShownOnly{
    "An edit starts only on an editor that is on display",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-shown-only")
            .Given("contexts that do not show the editor, or do not bind it", [] {})
            .When("it is pressed, dragged and keyed", [] {})
            .Then("no edit starts and nothing is committed",
                  [] {
                      mdux::spec::Checks checks;
                      ms::LimitContext   covered = at(1000);
                      covered.layer              = "dialog";
                      ms::LimitContext away      = at(1000);
                      away.screen                = "other";
                      ms::LimitContext moving    = at(1000);
                      moving.moving              = true;
                      for (ms::LimitContext context : {covered, away, moving, at(1000, {})}) {
                          ms::LimitEntry entry;
                          entry.pointerDown(screen, on(ms::LimitPart::High, 200), context);
                          entry.pointerMove(screen, on(ms::LimitPart::High, 205), context);
                          static_cast<void>(entry.pointerUp(screen, on(ms::LimitPart::High, 205), context));
                          checks.expect(!entry.view().editing, "a press starts nothing");
                          entry.keyDown(screen, "pressure", 1, context);
                          static_cast<void>(entry.keyUp(screen, "pressure", 1, context));
                          checks.expect(!entry.view().editing, "nor a key");
                          checks.expect(!entry.step(screen, "pressure", 1, keyDown(ms::KeyCode::DirectionUp), context), "nor a direction");
                          context.nowMs = 3000;
                          entry.pointerDown(screen, on(ms::LimitPart::Confirm), context);
                          checks.expect(!entry.pointerUp(screen, on(ms::LimitPart::Confirm), context).has_value(), "nothing is committed");
                      }
                      // The same ids resolved on a package that is not the one the edit was started on.
                      const ms::ScreenPackage elsewhere{
                          .id = "elsewhere", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = nodes};
                      ms::LimitEntry entry = staged(ms::LimitPart::High, 200);
                      entry.pointerDown(elsewhere, on(ms::LimitPart::Confirm), at(2000));
                      checks.expect(!entry.pointerUp(elsewhere, on(ms::LimitPart::Confirm), at(2020)).has_value() && !entry.view().editing,
                                    "a press on another package abandons the edit");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitGestures{
    "A limit is confirmed only by a second, separate and complete action",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-gestures")
            .Given("a proposed high limit", [] {})
            .When("the confirmation is too soon, incomplete or from the wrong input", [] {})
            .Then("nothing is committed until a whole press at the gap",
                  [] {
                      mdux::spec::Checks      checks;
                      constexpr std::uint64_t gap = ms::minLimitConfirmGapMs;

                      ms::LimitEntry early = staged(ms::LimitPart::High, 200);
                      checks.expect(!confirm(early, 1000 + gap - 1).has_value(), "too soon");
                      checks.expect(!confirm(early, 1000 + gap - 1 + gap - 1).has_value(), "chatter restarts the gap");
                      checks.expect(confirm(early, 1000 + 4 * gap).has_value(), "a later press confirms");

                      ms::LimitEntry slid = staged(ms::LimitPart::High, 200);
                      slid.pointerDown(screen, on(ms::LimitPart::Confirm), at(2000));
                      slid.pointerMove(screen, std::nullopt, at(2010));
                      slid.pointerMove(screen, on(ms::LimitPart::Confirm), at(2020));
                      checks.expect(!slid.pointerUp(screen, on(ms::LimitPart::Confirm), at(2030)).has_value(), "a press that left the answer is gone");
                      checks.expect(!slid.pointerUp(screen, on(ms::LimitPart::Confirm), at(2200)).has_value() && slid.view().editing,
                                    "a release alone confirms nothing");

                      ms::LimitEntry keyed = opened(1);
                      static_cast<void>(keyed.step(screen, "pressure", 1, keyDown(ms::KeyCode::DirectionUp), at(1000)));
                      keyed.keyDown(screen, "pressure", 1, at(1000 + gap));
                      keyed.focusChanged("", 0);
                      checks.expect(!keyed.keyUp(screen, "pressure", 1, at(1000 + gap + 20)).has_value(), "focus lost abandons the press");
                      checks.expect(!keyed.view().editing, "and the edit the keyboard held");

                      keyed = opened(1);
                      static_cast<void>(keyed.step(screen, "pressure", 1, keyDown(ms::KeyCode::DirectionUp), at(1000)));
                      keyed.keyDown(screen, "pressure", 1, at(1000 + 2 * gap));
                      checks.expect(!keyed.keyUp(screen, "", 0, at(1000 + 2 * gap + 20)).has_value(), "a modified release confirms nothing");
                      keyed.keyDown(screen, "pressure", 1, at(1000 + 3 * gap));
                      checks.expect(keyed.keyUp(screen, "pressure", 1, at(1000 + 3 * gap + 20)).has_value(), "a second Enter confirms");

                      ms::LimitEntry other = staged(ms::LimitPart::High, 200);
                      other.pointerDown(screen, on(ms::LimitPart::Low, 100), at(2000));
                      checks.expect(other.view().side == ms::LimitSide::Low && other.view().proposed == 100, "the other track starts its own edit");
                      const auto low = confirm(other, 3000);
                      checks.expect(low && low->side == ms::LimitSide::Low && low->partner == 160, "and the high proposal was dropped");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitPresses{
    "A press on a LimitEditor carries no value a host could apply",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-press")
            .Given("the editor's tracks and answers", [] {})
            .When("they are pressed", [] {})
            .Then("the press names the part and neither a source nor a value",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::size_t part : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{3}}) {
                          const ms::NodeRect box   = ms::controlPressArea(nodes[0], part);
                          const auto         press = ms::resolvePress(screen, box.x + box.width / 2, box.y + box.height / 2, ms::LockBinding::unbound(screen));
                          checks.expect(press && *press && (*press)->limit && (*press)->limit->part == static_cast<ms::LimitPart>(part)
                                            && (*press)->source.empty() && !(*press)->value && !(*press)->event,
                                        std::format("part {}", part));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

/// Two members of one locale set, as a host states them with every input call (#557, ADR-091).
const ms::LocaleKey keyA{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 0};
const ms::LocaleKey keyB{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 1};

const mdux::spec::Register limitEndsAtALocaleSwitch{
    "A limit edit begun in one locale commits nothing in another",
    "evidence-unit",
    [] {
        return speclab::Test("medui-limit-locale-switch")
            .Given("a limit being edited in the locale the host stated", [] {})
            .When("the host states another member of the set and confirms", [] {})
            .Then("the edit is gone and nothing is committed",
                  [] {
                      mdux::spec::Checks checks;
                      ms::LimitContext   first = at(1000);
                      first.lockout            = ms::Lockout{ms::Lockout::NoLock, keyA};
                      ms::LimitEntry entry;
                      entry.keyDown(screen, "pressure", 0, first);
                      static_cast<void>(entry.keyUp(screen, "pressure", 0, first));
                      checks.expect(entry.view().editing, "an edit is open");
                      ms::LimitContext second = at(1100);
                      second.lockout          = ms::Lockout{ms::Lockout::NoLock, keyB};
                      entry.pointerDown(screen, on(ms::LimitPart::Confirm), second);
                      checks.expect(!entry.pointerUp(screen, on(ms::LimitPart::Confirm), second).has_value(), "the confirm commits nothing");
                      checks.expect(!entry.view().editing, "and the edit has ended");
                      ms::LimitEntry again;
                      again.keyDown(screen, "pressure", 0, first);
                      static_cast<void>(again.keyUp(screen, "pressure", 0, first));
                      ms::LimitContext same = at(1100);
                      same.lockout          = ms::Lockout{ms::Lockout::NoLock, keyA};
                      again.pointerDown(screen, on(ms::LimitPart::Confirm), same);
                      checks.expect(again.view().editing, "the same member is never refused for it");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
