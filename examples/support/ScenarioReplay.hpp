// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-09
//
// MduX — examples/support
// Role: Drives a compiled `CompiledScenario` through the monitor's real `updateMonitor()` loop (#320, ADR-020 §3).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-018 Bounded input, application update order and action policy (clause 6)
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// LLM: Glue from mdux::medui::ScenarioRunner to updateMonitor(); read ADR-020 section 3 and ReplayTests.cpp.
//      Observation must be taken after the batch settles, or expectations check unresolved input.
//
// The glue between the governed `mdux::medui::ScenarioRunner` (which walks a scenario and checks
// typed expectations but touches no application) and `examples/support/MonitorApp.hpp`'s
// `updateMonitor()`. One replay turn: the runner fills the caller-owned `EventQueue` with the next
// batch, the loop runs that batch's `updateMonitor()` calls, and the settled `DemoState` /
// `PressLatch` / `MonitorUpdateOutcome` become a `ScenarioObservation` the runner checks. A
// declared `capture` marker is handed to the caller's `CaptureFn` (an offscreen render in the
// example, a counter in the GPU-free test).
//
// A replayed frame is one `advance`, as in `PanelReplay.hpp` (#643, ADR-094): what is recorded after it, observed or
// captured, is drawn from the one snapshot settled when its updates were done.
//
// **No GPU is required.** `updateMonitor()` and the demonstration state are `std` and
// `mdux.medui.*`; `frameObserver` is the caller's, and is the only thing that would need a device.
//
// ## Include order
//
// Include this header **after** `import std;`, `import mdux.core.units;`, `import mdux.font.schema;`,
// `import mdux.medui.input;`, `import mdux.medui.reading;`, `import mdux.medui.schema;`,
// `import mdux.medui.screen;`, `import mdux.medui.scenario;` and `#include "MonitorApp.hpp"`.

#pragma once

#include "SettledFrames.hpp"

namespace mdux::examples {

/// What the caller's capture callback is handed for a `capture <name>` marker.
struct ScenarioCaptureContext {
    std::string_view    name;
    const DemoState&    state;
    const MonitorClock& clock;
    std::uint64_t       frameIndex;  ///< 1-based, the frame the marker fell on
    /// The states the scenario has set (#455), for `recordMonitorFrame()`.
    std::span<const mdux::medui::StateSlot> stateSlots{};
    /// The locale selection in force at the marker (#557): what a locale step selected, else the one the replay began in.
    const mdux::medui::LocaleBinding& locales;
    FrameIdentity frame{};  ///< the snapshot of this `advance`, for `recordMonitorFrame()` (ADR-094)
};

using ScenarioCaptureFn = std::function<void(const ScenarioCaptureContext&)>;

/// Optional: the `FrameCounts` for the settled frame - only needed if a scenario carries an
/// `expect frame <stat> <N>` step. The example wires `render()` into a `DrawList`; the GPU-free
/// test passes an empty function and the counts stay zero.
using ScenarioFrameObserver =
    std::function<mdux::medui::FrameCounts(const DemoState&, const MonitorClock&, std::span<const mdux::medui::StateSlot>, const mdux::medui::LocaleBinding&,
                                           const FrameIdentity&)>;

/**
 * @brief Replays `scenario` over `updateMonitor()`.
 *
 * @param scenario       the compiled scenario
 * @param screen         the committed screen it names
 * @param font           the committed font the `patient-id` `FieldEditor` binds against
 * @param outcomeStorage caller-owned; the returned `ReplayReport::outcomes` is a view into this
 * @param captureFn      invoked once per `capture` marker as the replay reaches it
 * @param frameObserver  optional; see `ScenarioFrameObserver`
 * @param locales        the screen's approved set, selected at the locale the run begins in (#557, ADR-091). A `locale`
 *                       step selects another member; every gesture ends at the switch and the latch, the keyboard focus
 *                       and the field's editing are left, the field's text kept. Unbound, a `locale` step is refused.
 *
 * The report's whole-run verdict (`report.passed()`) is `false` on a failed expectation, a batch
 * that overflowed the queue, or a declared capture the replay never reached.
 */
[[nodiscard]] inline mdux::medui::ReplayReport replayMonitorScenario(
    const mdux::medui::CompiledScenario&    scenario,
    const mdux::medui::ScreenPackage&       screen,
    const mdux::font::FontPackage&          font,
    std::span<mdux::medui::StepOutcome>     outcomeStorage,
    const ScenarioCaptureFn&               captureFn,
    const ScenarioFrameObserver&           frameObserver = {},
    const mdux::medui::LocaleBinding&      locales       = {}) {
    namespace ms = mdux::medui;

    DemoState state;
    state.ecg = MonitorSampleRing<180>{};
    for (std::uint32_t i = 0; i < scenario.sampleSeed.warmupFrames; ++i) {
        state.ecg.push(syntheticSample(static_cast<std::size_t>(i), scenario.sampleSeed.beatPeriod));
    }
    state.bindField(screen, font);

    MonitorClock clock{.now = scenario.pinnedClock};

    std::array<ms::InputEvent, ms::maxInputEvents> queueStorage{};
    ms::EventQueue                                 queue{queueStorage};
    ms::PressLatch                                 latch;
    std::uint64_t                                  sequence   = 0;
    std::uint64_t                                  frameIndex = 0;
    SettledFrames                                  frames{"scenario-replay"};  // one per `advance`, from 1

    ms::ScenarioRunner runner{scenario, outcomeStorage};
    ms::LocaleBinding  selected = locales.approvedBy(screen) ? locales : ms::LocaleBinding{};

    while (!runner.finished()) {
        const ms::ScenarioRunner::BatchLoad load   = runner.loadNextBatch(queue);
        const std::uint32_t                 updates = runner.framesThisAdvance();
        // A `locale` step is the first of its batch: the switch is made, and every gesture ends, before any of its events.
        if (const auto wanted = runner.localeIndex(); wanted.has_value()) {
            const auto next = selected.select(screen, *wanted);
            if (!next.has_value() || next->locale() != runner.localeTag()) {
                runner.refuseLocale();
            } else if (next->key() != selected.key()) {
                selected = *next;
                latch.cancel();
                state.keyboard.blur();
                if (state.field && state.field->caret().has_value()) {
                    state.field->focus(ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = kPatientNode});
                }
            }
        }

        MonitorUpdateOutcome batchOutcome{};
        for (std::uint32_t f = 0; f < updates; ++f) {
            const bool overflowedThisFrame = f == 0 && load.queueTooSmall;
            const auto outcome = updateMonitor(queue, overflowedThisFrame, screen, state, latch, clock, sequence);
            if (f == 0) {
                batchOutcome = outcome;
            }
            ++frameIndex;
        }

        // Settled once the batch is applied, so nothing recorded below holds a value from before it. Were it refused,
        // no snapshot would be offered and the screen would refuse the frame.
        static_cast<void>(frames.settle());

        const std::array<ms::NamedReading, 1> readings{
            ms::NamedReading{.nodeId = kPressureNode, .value = state.pressureTenths}
        };
        const std::array<ms::NamedState, 1> states{
            ms::NamedState{.nodeId = kStatusNode, .index = state.classifierState}
        };

        ms::ScenarioObservation obs{};
        obs.clock  = clock.now;
        obs.locale = selected.locale();
        if (state.field) {
            obs.fieldValue = state.field->value();
            obs.caret      = state.field->caret();
        }
        obs.refusedEdits = batchOutcome.refusedEdits;
        obs.action       = batchOutcome.criticalAction;
        obs.buttonNode   = batchOutcome.buttonNode;
        obs.buttonSource =
            batchOutcome.buttonSource.has_value() ? std::string_view{*batchOutcome.buttonSource} : std::string_view{};
        obs.latchArmed = latch.armedNode();
        obs.frame      = frameObserver ? frameObserver(state, clock, runner.states(), selected, frames.identity()) : ms::FrameCounts{};
        obs.overflowed = batchOutcome.droppedBatch;
        obs.readings   = readings;
        obs.states     = states;

        runner.observe(obs);
        for (const std::string_view name : runner.capturesThisFrame()) {
            if (!captureFn) {
                continue;  // no callback to honour the marker with - leave it outstanding so
                           // runner.finish() fails the run with CaptureNotInvoked
            }
            captureFn(ScenarioCaptureContext{.name = name, .state = state, .clock = clock, .frameIndex = frameIndex, .stateSlots = runner.states(), .locales = selected, .frame = frames.identity()});
            runner.markCaptured(name);
        }
        static_cast<void>(frames.captured());
    }
    runner.finish();
    return runner.report();
}

}  // namespace mdux::examples
