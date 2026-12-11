// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — tests/medui
// Role: BDD scenarios for fixed-step animation (#531): the integer curves, the phases of a transition and
//       of a period, reduced motion, and that nothing is activated while a transition runs.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-058 Fixed-step animation over injected time
// LLM: Time is a number each case chooses. A case that reads a clock would stop saying anything about replay.

import std;
import speclab;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::TransitionSpec fade{.kind = ms::TransitionKind::Fade, .durationMs = 200, .easing = ms::Easing::EaseInOut};

constexpr std::array<std::string_view, 1> headers{"STR-A"};
constexpr std::array<ms::CellKind, 1>     kinds{ms::CellKind::Numeric};
constexpr std::array<std::string_view, 1> templates{"COUNT"};
constexpr std::array<std::string_view, 1> patterns{"##"};

constexpr std::array nodes{
    ms::CompiledNode{.id      = "records",
                     .bounds  = {.x = 0, .y = 0, .width = 360, .height = 152},
                     .payload = ms::TableSpec{.kind             = ms::TableKind::Table,
                                              .source           = "rows",
                                              .colorToken       = "Theme.Colors.TopbarBackground",
                                              .maxRows          = 10,
                                              .rowsPerPage      = 4,
                                              .columnKeys       = headers,
                                              .columnKinds      = kinds,
                                              .templateIds      = templates,
                                              .templatePatterns = patterns,
                                              .transition       = fade}},
    ms::CompiledNode{.id      = "halt",
                     .bounds  = {.x = 0, .y = 160, .width = 160, .height = 40},
                     .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .labelKey = "STR-A", .colorToken = "Theme.Colors.Title", .onPress = ms::SystemEvent::TriggerHalt}},
};

constexpr ms::ScreenPackage screen{.id            = "motion",
                                   .schemaVersion = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth  = 400,
                                   .surfaceHeight = 300,
                                   .nodes         = nodes,
                                   .budget        = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}};

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("injected time", [] {})
        .When("motion is evaluated", [] {})
        .Then("it is a function of that time alone",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register curves{
    "Each easing starts at nothing, ends at the whole and never goes back",
    "unit",
    [] {
        return scenario("medui-motion-easing", [](mdux::spec::Checks& checks) {
            for (const ms::Easing easing : {ms::Easing::Linear, ms::Easing::EaseIn, ms::Easing::EaseOut, ms::Easing::EaseInOut}) {
                std::uint32_t previous = 0;
                bool          monotone = true;
                for (std::uint32_t t = 0; t <= ms::motionUnit; t += 64) {
                    const std::uint32_t value = ms::eased(easing, t);
                    monotone                  = monotone && value >= previous && value <= ms::motionUnit;
                    previous                  = value;
                }
                checks.expect(ms::eased(easing, 0) == 0 && ms::eased(easing, ms::motionUnit) == ms::motionUnit && monotone,
                              std::string{ms::toWire(easing)});
            }
        });
    }};

const mdux::spec::Register phases{
    "A transition shows one end at a time, advances by whole steps and is skipped by reduced motion",
    "unit",
    [] {
        return scenario("medui-motion-phases", [](mdux::spec::Checks& checks) {
            const auto at = [](std::uint64_t now, bool reduced = false) { return ms::transitionFrame(fade, 1000, now, reduced); };
            checks.expect(at(1000).running && at(1000).outgoing && at(1000).opacity == 255, "the first phase is the page left");
            checks.expect(at(1060).outgoing && at(1060).opacity < 255, "it fades out");
            checks.expect(at(1140).running && !at(1140).outgoing && at(1140).opacity < 255, "the page arrived at fades in");
            for (const ms::Easing easing : {ms::Easing::Linear, ms::Easing::EaseIn, ms::Easing::EaseOut, ms::Easing::EaseInOut}) {
                const ms::TransitionSpec shaped{.kind = ms::TransitionKind::Fade, .durationMs = 200, .easing = easing};
                checks.expect(ms::transitionFrame(shaped, 0, 80, false).outgoing && !ms::transitionFrame(shaped, 0, 100, false).outgoing,
                              "every easing changes the page at half the duration");
            }
            checks.expect(!at(1200).running && !at(1200).outgoing && at(1200).opacity == 255, "it ends settled");
            checks.expect(at(1019).opacity == at(1000).opacity, "nothing changes inside one step");
            checks.expect(!at(1000, true).running && !at(1000, true).outgoing, "reduced motion changes the page at once");
            checks.expect(!ms::transitionFrame({}, 1000, 1000, false).running, "no declared transition, no motion");
        });
    }};

const mdux::spec::Register periods{
    "A period is a phase of injected time, so two elements of one period are in step",
    "unit",
    [] {
        return scenario("medui-motion-periods", [](mdux::spec::Checks& checks) {
            checks.expect(ms::periodicStep(1000, 0) == 0 && ms::periodicStep(1000, 500) == 25 && ms::periodicStep(1000, 1000) == 0, "steps wrap");
            checks.expect(ms::periodicStep(1000, 3500) == ms::periodicStep(1000, 500), "phase does not depend on when drawing began");
            checks.expect(ms::flashShown(1000, 25, 0) && !ms::flashShown(1000, 25, 260) && ms::flashShown(1000, 25, 1000), "duty cycle");
            checks.expect(!ms::isMotionPeriod(700) && !ms::isTransitionDuration(80) && !ms::isTransitionDuration(510), "closed sets");
        });
    }};

const mdux::spec::Register inert{
    "Nothing is activated while a transition runs, and everything is again once it ends",
    "unit",
    [] {
        return scenario("medui-motion-inert", [](mdux::spec::Checks& checks) {
            constexpr std::array active{ms::ActiveTransition{.nodeId = "records", .startMs = 1000, .fromFirst = 0}};
            const auto           press = [&](std::uint64_t now, bool reduced) {
                const auto resolved = ms::resolvePress(screen,
                                                       8,
                                                       170,
                                                       ms::LockBinding::unbound(screen),
                                                                 {},
                                                                 {},
                                                                 {},
                                                                 {},
                                                                 {.nowMs = now, .reducedMotion = reduced, .transitions = active});
                return resolved.has_value() && resolved->has_value();
            };
            checks.expect(ms::motionRunning(screen, {.nowMs = 1100, .transitions = active}), "it runs");
            checks.expect(!press(1000, false) && !press(1199, false), "not even a CriticalButton, as ADR-058 records");
            checks.expect(press(1200, false), "it is pressed again once the transition ends");
            checks.expect(press(1000, true), "reduced motion never holds a press back");
        });
    }};

}  // namespace
