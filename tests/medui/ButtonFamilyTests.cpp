// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the button families (#487): the key matrix, the labelled symbol, and hold-to-repeat
//       over injected time.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-044 Button families and hold-to-repeat
// LLM: HeldRepeat is the safety rule here: one activation per advance, none after release, cancel, leaving the
//      control or time running backwards, and nothing for a control that does not declare repeat.

import std;
import speclab;
import mdux.core.result;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.input;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 6> keys{"STR-1", "STR-2", "STR-3", "STR-4", "STR-5", "STR-6"};
constexpr std::array<ms::IconRect, 1>     square{
    ms::IconRect{.x = 0, .y = 0, .width = 24, .height = 24}
};

constexpr ms::ButtonGroupSpec matrix{.colorToken = "Theme.Colors.Title", .source = "panel.mode", .requirement = "REQ-MODE", .columns = 3, .keys = keys};
constexpr ms::IconButtonSpec  next{
     .labelKey   = "STR-NEXT",
     .colorToken = "Theme.Colors.Title",
     .source     = "panel.next",
     .placement  = ms::LabelPlacement::End,
     .iconId     = "arrow-forward",
     .iconWidth  = 24,
     .iconHeight = 24,
     .rects      = square,
     .repeat     = {.delayMs = 500, .intervalMs = 200}
};
constexpr ms::ButtonSpec once{.labelKey = "STR-ONCE", .colorToken = "Theme.Colors.Title", .source = "panel.once"};

constexpr std::array nodes{
    ms::CompiledNode{.id = "modes",   .bounds = {0, 0, 180, 60}, .payload = matrix},
    ms::CompiledNode{ .id = "next",  .bounds = {0, 70, 180, 40},   .payload = next},
    ms::CompiledNode{ .id = "once", .bounds = {0, 120, 180, 30},   .payload = once},
};

constexpr std::array approvals{
    ms::TextPackageApproval{.locale = "en-US", .packageId = "button-text", .packageSha256 = {1}}
};
constexpr std::array icons{
    ms::IconPackageApproval{.packageId = "ui-symbols", .packageSha256 = {1}}
};

constexpr ms::ScreenPackage screen{
    .id                    = "buttons",
    .schemaVersion         = mdux::evidence::kSchemaVersion,
    .surfaceWidth          = 180,
    .surfaceHeight         = 150,
    .approvedTextPackages  = approvals,
    .approvedImagePackages = {},
    .nodes                 = nodes,
    .budget                = {.maxVertices = 512, .maxIndices = 768, .maxCommands = 16},
    .approvedIconPackages  = icons
};
static_assert(screen.validate().has_value(), "the reference screen must be one a device could hold");

[[nodiscard]] std::optional<ms::PressAction> pressAt(std::int32_t x, std::int32_t y) {
    const auto pressed = ms::resolvePress(screen, x, y, ms::LockBinding::unbound(screen));
    if (!pressed.has_value()) {
        throw std::runtime_error("the press was refused");
    }
    return *pressed;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen with a key matrix, a repeating symbol button and a plain button", [] {})
        .When("it is pressed, held and operated", [] {})
        .Then("the button rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register matrixResolvesKeys{"A press on a key matrix resolves to the node and the key index", "evidence-unit", [] {
                                                  return scenario("medui-button-group-press", [](mdux::spec::Checks& checks) {
                                                      const std::array<std::pair<std::int32_t, std::int32_t>, 6> centres{
                                                          {{30, 15}, {90, 15}, {150, 15}, {30, 45}, {90, 45}, {150, 45}}
                                                      };
                                                      for (std::uint32_t key = 0; key < centres.size(); ++key) {
                                                          const auto action = pressAt(centres[key].first, centres[key].second);
                                                          checks.expect(action.has_value() && action->nodeId == "modes" && action->option == key
                                                                            && action->requirement == "REQ-MODE" && !action->repeat.active(),
                                                                        std::format("key {} resolves to its index and does not repeat", key));
                                                      }
                                                      ms::KeyboardOperator operator_;
                                                      operator_.focusNext(screen, ms::LockBinding::unbound(screen));
                                                      operator_.focusNext(screen, ms::LockBinding::unbound(screen));
                                                      checks.expect(operator_.focused() == "modes" && operator_.focusedOption() == 1,
                                                                    "each key is a focus stop");
                                                      const ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                                                      const ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                                                      (void)operator_.enterDown(screen, down, ms::LockBinding::unbound(screen));
                                                      const auto activated = operator_.enterUp(screen, up, ms::LockBinding::unbound(screen));
                                                      checks.expect(activated.has_value() && activated->has_value() && (*activated)->option == 1,
                                                                    "Enter activates the focused key");
                                                  });
                                              }};

const mdux::spec::Register shapesAreRefused{"A key matrix that is not full, and repeat durations out of bounds, are refused by the schema",
                                            "evidence-unit",
                                            [] {
                                                return scenario("medui-button-schema", [](mdux::spec::Checks& checks) {
                                                    const auto refused = [](const ms::NodePayload& payload, ms::SchemaError expected) {
                                                        const auto validated = ms::validatePayload(payload);
                                                        return !validated.has_value() && validated.error() == expected;
                                                    };
                                                    ms::ButtonGroupSpec ragged = matrix;
                                                    ragged.columns             = 4;
                                                    checks.expect(refused(ragged, ms::SchemaError::ButtonGroupShape), "six keys in four columns");
                                                    ms::ButtonSpec fast = once;
                                                    fast.repeat         = {.delayMs = 500, .intervalMs = 10};
                                                    checks.expect(refused(fast, ms::SchemaError::RepeatInvalid), "an interval under the least");
                                                    ms::ButtonSpec half = once;
                                                    half.repeat         = {.delayMs = 500};
                                                    checks.expect(refused(half, ms::SchemaError::RepeatInvalid), "a delay without an interval");
                                                    ms::IconButtonSpec unplaced = next;
                                                    unplaced.placement          = ms::LabelPlacement::Unspecified;
                                                    checks.expect(refused(unplaced, ms::SchemaError::LabelPlacementUnspecified), "no label placement");
            ms::IconButtonSpec blank = next;
            blank.rects              = {};
            checks.expect(refused(blank, ms::SchemaError::EmptyIcon), "a symbol with no geometry");
                                                });
                                            }};

const mdux::spec::Register heldRepeats{
    "A held repeating control activates at the press, after its delay, then every interval",
    "evidence-unit",
    [] {
        return scenario("medui-held-repeat", [](mdux::spec::Checks& checks) {
            ms::HeldRepeat held;
            const auto     pressed = pressAt(90, 90);
            checks.expect(pressed.has_value() && pressed->nodeId == "next" && pressed->repeat.active(), "the press carries the repeat");
            checks.expect(held.press(pressed, 1000, ms::Lockout::NoLock).has_value(), "it activates at the press");
            std::vector<std::uint64_t> activations;
            for (std::uint64_t now = 1000; now <= 2100; now += 50) {
                if (held.advance(now, ms::Lockout::NoLock).has_value()) {
                    activations.push_back(now);
                }
            }
            checks.expect(activations == std::vector<std::uint64_t>{1500, 1700, 1900, 2100}, "then after 500 ms and every 200 ms");
            checks.expect(held.advance(9000, ms::Lockout::NoLock).has_value() && !held.advance(9000, ms::Lockout::NoLock).has_value(),
                          "a stalled host gets one activation, not a burst");
            checks.expect(!held.advance(9100, ms::Lockout::NoLock).has_value() && held.advance(9200, ms::Lockout::NoLock).has_value(),
                          "and the cadence restarts from then");
            checks.expect(held.advance(9449, ms::Lockout::NoLock).has_value() && !held.advance(9450, ms::Lockout::NoLock).has_value()
                              && !held.advance(9648, ms::Lockout::NoLock).has_value() && held.advance(9649, ms::Lockout::NoLock).has_value(),
                          "a call late by less than an interval does not bring the next one closer");
            held.release();
            checks.expect(!held.holding() && !held.advance(20000, ms::Lockout::NoLock).has_value(), "release stops it");
            const std::uint64_t late = std::numeric_limits<std::uint64_t>::max() - 100;
            (void)held.press(pressed, late, ms::Lockout::NoLock);
            checks.expect(!held.advance(late, ms::Lockout::NoLock).has_value() && !held.advance(late + 100, ms::Lockout::NoLock).has_value(),
                          "no deadline wraps at the end of the time range");
        });
    }};

const mdux::spec::Register heldStops{
    "Cancel, leaving the control, ineligibility and time running backwards stop a repeat, and a plain control never starts one",
    "evidence-unit",
    [] {
        return scenario("medui-held-repeat-stops", [](mdux::spec::Checks& checks) {
            const auto     repeating = pressAt(90, 90);
            ms::HeldRepeat held;
            (void)held.press(repeating, 0, ms::Lockout::NoLock);
            held.cancel();
            checks.expect(!held.advance(5000, ms::Lockout::NoLock).has_value(), "cancel");
            (void)held.press(repeating, 0, ms::Lockout::NoLock);
            held.moved(repeating);
            checks.expect(held.holding(), "a move that stays on the control keeps it");
            held.moved(pressAt(90, 135));
            checks.expect(!held.holding(), "sliding onto another control stops it");
            held.moved(repeating);
            checks.expect(!held.holding(), "and coming back does not resume it");
            (void)held.press(repeating, 0, ms::Lockout::NoLock);
            held.moved(std::nullopt);
            checks.expect(!held.holding(), "sliding off every control stops it");
            (void)held.press(repeating, 0, ms::Lockout::NoLock);
            const std::array<std::string_view, 1> ineligible{"next"};
            checks.expect(!held.advance(600, ms::Lockout::NoLock, ineligible).has_value() && !held.holding(), "a control that became ineligible stops");
            (void)held.press(repeating, 1000, ms::Lockout::NoLock);
            checks.expect(!held.advance(999, ms::Lockout::NoLock).has_value() && !held.holding(), "time running backwards stops it");
            checks.expect(!held.press(pressAt(90, 135), 0, ms::Lockout::NoLock).has_value() && !held.holding(), "a plain button is not held here");
            checks.expect(!held.press(pressAt(30, 15), 0, ms::Lockout::NoLock).has_value(), "nor is a key of a matrix");
            checks.expect(!held.press(std::nullopt, 0, ms::Lockout::NoLock).has_value(), "nor is nothing");
        });
    }};

/// Two members of one locale set, as a host states them with every input call (#557, ADR-091).
const ms::LocaleKey keyA{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 0};
const ms::LocaleKey keyB{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 1};

const mdux::spec::Register heldRepeatEndsAtALocaleSwitch{
    "A held repeating control stops repeating when the locale is switched",
    "evidence-unit",
    [] {
        return scenario("medui-held-repeat-locale-switch", [](mdux::spec::Checks& checks) {
            ms::HeldRepeat held;
            const auto     pressed = pressAt(90, 90);
            checks.expect(held.press(pressed, 1000, ms::Lockout{ms::Lockout::NoLock, keyA}).has_value(), "it activates at the press");
            checks.expect(held.advance(1600, ms::Lockout{ms::Lockout::NoLock, keyA}).has_value(), "and repeats in the locale it began in");
            checks.expect(!held.advance(1800, ms::Lockout{ms::Lockout::NoLock, keyB}).has_value(), "it does not in another");
            checks.expect(!held.holding(), "and holds nothing");
            checks.expect(!held.advance(5000, ms::Lockout{ms::Lockout::NoLock, keyB}).has_value(), "nor resumes once the switch is past");
        });
    }};

}  // namespace
