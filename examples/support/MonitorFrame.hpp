// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-10
//
// MduX — examples/support
// Role: Records one monitor frame from a settled `DemoState` (ADR-018 clause 6, steps 3-4).
// Zone: example | Alloc: init-only | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples-support zone)
// Compliance: ADR-018 Bounded input, application update order and action policy (clause 6)
// LLM: One frame-recording function shared by the monitor, replay and mdux-verify-scenario (ADR-021). Keep it blob-free
//      and allocation-free past FrameStorage, which is sized once from screen.budget.
//
// The frame path `updateMonitor()` feeds: every live binding - the ECG trace, the insufflation
// pressure, the deterministic clock, the classifier state, the `patient-id` field and, since #324,
// the `endoscope-view` waterfall - is assembled here from one snapshot of caller-owned state,
// *after* the batch was resolved, so a capture never shows input the operator has not seen resolved.
// The caller names that snapshot (`SettledFrames`, ADR-094): the screen requires one, and draws
// nothing without it.
//
// Split out of `MedicalScreenMonitorExample.cpp` (#321, ADR-021) so the interactive window, the
// headless smoke, the scenario replay and the `mdux-verify-scenario` capture verifier all record a
// frame through **one** function. It is parameterised on the already assembled `ScreenPackage` /
// `TextBinding` / `ImageBinding`, so a caller that loaded those from the committed artifacts on disk
// (the verifier, #321) uses the same path as one holding the generated `constexpr` screen (the
// example). Nothing here names an embedded blob or a generated module - `BoundScreen` and
// `makeRenderer`, which do, are in `MonitorScreen.hpp`, which only the example includes.
//
// ## Include order
//
// Include this header **after** `import std;`, `import mdux.core.result;`, `import mdux.core.units;`,
// `import mdux.draw;`, `import mdux.medui.input;`, `import mdux.medui.reading;`,
// `import mdux.medui.schema;`, `import mdux.medui.screen;`, `import mdux.medui.trace;`,
// `import mdux.medui.viewport;` and `#include "MonitorApp.hpp"` - it names those without importing
// them.

#pragma once

#include "SettledFrames.hpp"

namespace mdux::examples {

/// The approved locales of the `endoscope-monitor` screen. The `--locale` flag and the
/// scenario verifier both walk this set.
enum class Locale : std::uint8_t { EnUs, FrFr, RuRu, ViVn };

[[nodiscard]] inline std::string_view localeTag(Locale locale) noexcept {
    switch (locale) {
        case Locale::FrFr: return "fr-FR";
        case Locale::RuRu: return "ru-RU";
        case Locale::ViVn: return "vi-VN";
        case Locale::EnUs: break;
    }
    return "en-US";
}

/// The ground the monitor's frame is composited over: the `Background` of the theme the frame is
/// drawn with (ADR-032, #432), which is the ground `mdux-verify-ui` measures the screen against. The
/// window clear, the offscreen captures and the scenario verifier all take it from here.
/// `recordMonitorFrame()` binds no theme, so this is the unbound binding's; a change that gives the
/// monitor a theme has to hand the same binding to both.
[[nodiscard]] inline mdux::core::ColorRgba8 monitorGround() noexcept {
    return mdux::medui::ThemeBinding{}.ground();
}

/// Per-frame draw storage, sized once from the screen's own budget as a device would.
struct FrameStorage {
    std::vector<mdux::draw::UiVertex>    vertices;
    std::vector<mdux::draw::Index>       indices;
    std::vector<mdux::draw::DrawCommand> commands;

    explicit FrameStorage(const mdux::draw::DrawBudget& budget) : vertices(budget.maxVertices), indices(budget.maxIndices), commands(budget.maxCommands) {}
};

/**
 * @brief Builds this frame's `DrawList` from the screen and one snapshot of the demonstration state.
 *
 * @param screen       the compiled screen (generated `constexpr`, or one read from `generated/`)
 * @param locales      the screen's approved set, proved once, with the member being rendered selected
 * @param imageBinding the authenticated brand-mark image binding
 * @param storage      caller-owned draw storage sized from `screen.budget`
 * @param state        the settled demonstration state - the ECG ring, the pressure reading, the
 *                     classifier position and the `patient-id` field value
 * @param clock        the deterministic clock, whose `now` the `Clock` node shows
 * @param frame        the snapshot `state` and `clock` were settled as, and the frame before it (ADR-094);
 *                     without one a screen that requires a snapshot is refused by `render()`
 * @param stateSlots   the interaction states and data qualities to draw (#455), as a scenario or a
 *                     host decided them; empty draws every node `Enabled` and `Valid`
 * @param stats        optional; receives what the frame did
 *
 * Allocation-free past `storage`. Returns the screen runtime's own `ScreenError` on a refused
 * binding or a budget overrun; the caller reports it.
 */
[[nodiscard]] inline mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordMonitorFrame(const mdux::medui::ScreenPackage& screen,
                                                                                                           const mdux::medui::LocaleBinding& locales,
                                                                                                           const mdux::medui::ImageBinding&  imageBinding,
                                                                                                           FrameStorage&                     storage,
                                                                                                           const DemoState&                  state,
                                                                                                           const MonitorClock&               clock,
                                                                                                           const FrameIdentity&              frame,
                                                                                                           std::span<const mdux::medui::StateSlot> stateSlots = {},
                                                                                                           mdux::medui::FrameStats*          stats = nullptr) {
    namespace ms = mdux::medui;

    auto list = mdux::draw::DrawList::create(storage.vertices, storage.indices, storage.commands, screen.budget);
    if (!list) {
        return mdux::core::err(ms::ScreenError::BudgetExhausted);
    }

    const ms::SampleRing                traceView = state.ecg.view();
    const std::array<ms::SignalSlot, 1> signalSlots{
        ms::SignalSlot{.streamSource = kTraceStream, .ring = &traceView, .style = monitorTraceStyle}
    };
    ms::SignalBinding signals{};
    if (auto made = ms::SignalBinding::create(screen, signalSlots); made) {
        signals = *made;
    } else {
        return mdux::core::err(made.error());
    }

    const std::array<ms::ReadingSlot, 1> readingSlots{
        ms::ReadingSlot{.nodeId = kPressureNode, .rendering = kPressureRendering, .value = state.pressureTenths}
    };
    ms::ReadingBinding readings{};
    if (auto made = ms::ReadingBinding::create(screen, readingSlots, &clock.now, kClockColorToken); made) {
        readings = *made;
    } else {
        return mdux::core::err(made.error());
    }

    const std::array<ms::StatusSlot, 1> statusSlots{
        ms::StatusSlot{.nodeId = kStatusNode, .state = state.classifierState}
    };
    ms::StatusBinding status{};
    if (auto made = ms::StatusBinding::create(screen, statusSlots); made) {
        status = *made;
    } else {
        return mdux::core::err(made.error());
    }

    std::array<ms::TextInputSlot, 1> inputSlots{};
    ms::TextInputBinding             inputs{};
    if (state.field) {
        inputSlots[0] = ms::TextInputSlot{.nodeId = state.field->nodeId(), .text = state.field->value(), .caret = state.field->caret()};
        auto made     = ms::TextInputBinding::create(screen, inputSlots);
        if (!made) {
            // Fail closed rather than render a deferred field: a monitor that silently drops the
            // patient id it was asked to show is the wrong failure.
            return mdux::core::err(made.error());
        }
        inputs = *made;
    }

    // The waterfall (#324): bound every frame, exactly as the ECG trace is - there is no "the
    // stream has not started yet" state a demonstrator with its own generator can be in.
    const ms::WaterfallGrid               viewportView = state.waterfall.view();
    const std::array<ms::ViewportSlot, 1> viewportSlots{
        ms::ViewportSlot{.streamSource = kViewportStream, .grid = &viewportView, .style = monitorWaterfallStyle}
    };
    ms::ViewportBinding viewports{};
    if (auto made = ms::ViewportBinding::create(screen, viewportSlots); made) {
        viewports = *made;
    } else {
        return mdux::core::err(made.error());
    }

    const auto states = ms::StateBinding::create(screen, stateSlots);
    if (!states) {
        return mdux::core::err(states.error());
    }

    // Everything measured is stamped here, in the one place that reads it, so no caller can offer a value of another
    // frame. The patient id is the operator's text rather than a value the device reports, and carries no stamp.
    ms::FrameSnapshot snapshot{};
    if (frame.snapshot != nullptr) {
        signals   = signals.stampedWith(*frame.snapshot);
        readings  = readings.stampedWith(*frame.snapshot);
        status    = status.stampedWith(*frame.snapshot);
        viewports = viewports.stampedWith(*frame.snapshot);
        const ms::FrameValues offered{.readings = &readings, .status = &status, .signals = &signals, .viewports = &viewports};
        const auto            joined = ms::FrameSnapshot::join(screen, frame.snapshot, offered, frame.lastFrame);
        if (!joined) {
            return mdux::core::err(ms::ScreenError::SnapshotRequired);
        }
        snapshot = *joined;
    }

    const auto recorded = ms::render(screen, *list, locales, imageBinding, signals, readings, status, inputs, viewports, {}, *states, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, snapshot);
    if (!recorded) {
        return mdux::core::err(recorded.error());
    }
    if (stats != nullptr) {
        *stats = *recorded;
    }
    return std::move(*list);
}

}  // namespace mdux::examples
