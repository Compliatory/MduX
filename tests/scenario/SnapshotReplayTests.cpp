// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// MduX — tests/scenario
// Role: A replayed frame is drawn from one snapshot, over two committed screens that require one (#643).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: Read examples/support/SettledFrames.hpp first. Both screens, `quantity-panel` and `endoscope-monitor`, must keep
//      `[snapshot] required = true`: on one without it every refusal here would draw, so each has a case checking the list.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.field;
import mdux.medui.input;
import mdux.medui.reading;
import mdux.medui.scenario;
import mdux.medui.schema;
import mdux.medui.confirm;
import mdux.medui.limits;
import mdux.medui.lock;
import mdux.medui.quantity;
import mdux.medui.screen;
import mdux.medui.trace;
import mdux.text.schema;
import mdux.medui.viewport;
import mdux.medui.generated.screen_endoscope_monitor;
import mdux.medui.generated.screen_quantity_panel;

#include "../framework/SpecLabBridge.hpp"
#include "../../examples/support/MonitorApp.hpp"
#include "../../examples/support/MonitorFrame.hpp"
#include "../../examples/support/PanelReplay.hpp"
#include "../../examples/support/ScenarioReplay.hpp"

namespace {

namespace ms = mdux::medui;
namespace mx = mdux::examples;

[[nodiscard]] const ms::ScreenPackage& panel() {
    static const ms::ScreenPackage screen = ms::generated::screen_quantity_panel::package();
    return screen;
}

[[nodiscard]] const ms::ScreenPackage& monitor() {
    static const ms::ScreenPackage screen = ms::generated::screen_endoscope_monitor::package();
    return screen;
}

[[nodiscard]] mdux::font::FontPackage committedFont(std::string_view id) {
    std::ifstream     in{std::filesystem::path{MDUX_REPO_ROOT} / "generated" / "font" / id / "package.json", std::ios::binary};
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto              parsed = mdux::font::FontPackage::parse(text);
    speclab::core::Assertions::require(parsed.has_value(), "the committed font did not parse");
    return std::move(*parsed);
}

[[nodiscard]] const mdux::font::FontPackage& panelFont() {
    static const mdux::font::FontPackage font = committedFont("dejavu-entry");
    return font;
}

[[nodiscard]] const mdux::font::FontPackage& monitorFont() {
    static const mdux::font::FontPackage font = committedFont("dejavu-ui");
    return font;
}

[[nodiscard]] ms::ScenarioStep bind(std::string_view node, std::int64_t value) {
    return {.kind = ms::StepKind::Bind, .stateNode = node, .hasBound = true, .bound = value};
}
[[nodiscard]] ms::ScenarioStep unbind(std::string_view node) {
    return {.kind = ms::StepKind::Bind, .stateNode = node, .hasBound = false};
}
[[nodiscard]] ms::ScenarioStep advance(std::uint32_t frames = 1) {
    return {.kind = ms::StepKind::Advance, .frames = frames};
}
[[nodiscard]] ms::ScenarioStep capture(std::string_view name) {
    return {.kind = ms::StepKind::Capture, .capture = name};
}

/// What one recording of a replayed frame was given and gave back.
struct Recorded {
    std::optional<ms::SnapshotStamp> stamp;
    std::optional<std::uint64_t>     lastFrame;
    std::optional<ms::ScreenError>   refusal;
    bool                             captured{false};

    [[nodiscard]] bool operator==(const Recorded&) const = default;
};

/// What a caller does to the values of a frame before it records them.
using Tamper = std::function<void(mx::PanelExtras&)>;

/// Replays `steps` as `mdux-verify-scenario` does: every `advance` is recorded, and every capture again.
[[nodiscard]] std::vector<Recorded> replay(const std::vector<ms::ScenarioStep>& steps, const std::vector<std::string_view>& captures = {},
                                           const Tamper& tamper = {}) {
    ms::CompiledScenario scenario{};
    scenario.id            = "hand";
    scenario.screenId      = panel().id;
    scenario.schemaVersion = ms::currentScenarioSchemaVersion;
    scenario.pinnedClock   = {.year = 2026, .month = 12, .day = 25, .hour = 8, .minute = 0, .second = 0};
    scenario.steps         = steps;
    scenario.captureNames  = captures;

    std::vector<Recorded> out;
    mx::FrameStorage      storage{panel().budget};
    const auto            record = [&](const mx::PanelHost& host, std::span<const ms::StateSlot> states, const mx::FrameIdentity& frame, bool captured) {
        mx::PanelExtras extras;
        extras.snapshot  = frame.snapshot;
        extras.lastFrame = frame.lastFrame;
        if (tamper) {
            tamper(extras);
        }
        const auto list = host.record({}, storage, states, nullptr, extras);
        out.push_back({.stamp     = frame.snapshot != nullptr ? std::optional{*frame.snapshot} : std::nullopt,
                       .lastFrame = frame.lastFrame,
                       .refusal   = list.has_value() ? std::nullopt : std::optional{list.error()},
                       .captured  = captured});
    };
    std::array<ms::StepOutcome, ms::maxScenarioExpectations> outcomes{};
    const ms::ReplayReport                                   report = mx::replayPanelScenario(
        scenario,
        panel(),
        panelFont(),
        {},
        outcomes,
        [&](const mx::PanelCaptureContext& ctx) { record(ctx.host, ctx.stateSlots, ctx.frame, true); },
        [&](const mx::PanelHost& host, std::span<const ms::StateSlot> states, const mx::FrameIdentity& frame) {
            record(host, states, frame, false);
            return ms::FrameCounts{};
        });
    speclab::core::Assertions::require(report.passed(), "the replay ran to its end: {}", ms::describe(report.fault));
    return out;
}

const mdux::spec::Register everyAdvanceIsOneSnapshot{
    "Every advance of a panel replay is recorded from one snapshot of its own", "evidence-unit", [] {
        return speclab::Test("panel-replay-one-snapshot-an-advance")
            .Given("the committed quantity panel, which requires a snapshot, with both of its values bound", [] {})
            .When("three advances are replayed, one of them of several updates and one captured", [] {})
            .Then("each draws from its own numbered snapshot, a capture from the one of its advance, and a second run is the same",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(panel().requiredSlots.size() == 2, "the screen requires both quantities");
                      const std::vector<ms::ScenarioStep> steps{bind("rate", 250), bind("pressure", 120), advance(), advance(3), capture("held"), advance()};
                      const auto                          seen = replay(steps, {"held"});
                      checks.expect(seen.size() == 4, std::format("three frames and one capture are recorded, got {}", seen.size()));
                      if (seen.size() == 4) {
                          const std::array<std::uint64_t, 4> frames{1, 2, 2, 3};
                          for (std::size_t index = 0; index < seen.size(); ++index) {
                              const Recorded& one = seen[index];
                              checks.expect(!one.refusal.has_value(), std::format("recording {} is drawn", index));
                              checks.expect(one.stamp.has_value() && one.stamp->id.view() == "scenario-replay" && one.stamp->frame == frames[index],
                                            std::format("recording {} is of frame {}", index, frames[index]));
                              checks.expect(one.lastFrame == (frames[index] == 1 ? std::nullopt : std::optional{frames[index] - 1}),
                                            std::format("recording {} follows the frame before", index));
                          }
                          checks.expect(seen[2].captured && !seen[1].captured, "the capture is the second recording of its advance");
                      }
                      checks.expect(replay(steps, {"held"}) == seen, "a second replay states the same snapshots");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aMissingValueRefusesTheFrame{
    "A replayed frame that leaves out a required value is refused until it is bound", "evidence-unit", [] {
        return speclab::Test("panel-replay-missing-value")
            .Given("a scenario that binds the rate alone, then the pressure, then takes the pressure away", [] {})
            .When("each advance is recorded", [] {})
            .Then("only the frame that holds both values is drawn",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         seen =
                          replay({bind("rate", 250), advance(), bind("pressure", 120), advance(), unbind("pressure"), advance()});
                      checks.expect(seen.size() == 3, std::format("three frames are recorded, got {}", seen.size()));
                      if (seen.size() == 3) {
                          checks.expect(seen[0].refusal == ms::ScreenError::SnapshotRequired, "the rate alone is refused");
                          checks.expect(!seen[1].refusal.has_value(), "both are drawn");
                          checks.expect(seen[2].refusal == ms::ScreenError::SnapshotRequired, "a value taken away is refused");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aMixedSnapshotRefusesTheFrame{
    "A replayed frame offered a binding of the frame before, or no snapshot, is refused", "evidence-unit", [] {
        return speclab::Test("panel-replay-mixed-snapshot")
            .Given("a scenario that binds both values and advances twice", [] {})
            .When("the second frame is recorded with a binding stamped for the first, and again with no snapshot", [] {})
            .Then("both are refused, though every required value is bound",
                  [] {
                      mdux::spec::Checks                  checks;
                      const std::vector<ms::ScenarioStep> steps{bind("rate", 250), bind("pressure", 120), advance(), advance()};

                      // The stamp is copied: the one a frame is given is the replay's, and names the next frame later.
                      std::optional<ms::SnapshotStamp> first;
                      const auto                       mixed = replay(steps, {}, [&](mx::PanelExtras& extras) {
                          if (!first.has_value()) {
                              first = *extras.snapshot;
                          }
                          const auto status = ms::StatusBinding::create(panel(), {});
                          speclab::core::Assertions::require(status.has_value(), "an empty binding is made");
                          extras.status = status->stampedWith(*first);
                      });
                      checks.expect(mixed.size() == 2 && !mixed[0].refusal.has_value(), "the first frame's own binding is drawn");
                      checks.expect(mixed.size() == 2 && mixed[1].refusal == ms::ScreenError::SnapshotRequired, "left over, it is refused");

                      const auto unnamed = replay(steps, {}, [](mx::PanelExtras& extras) { extras.snapshot = nullptr; });
                      checks.expect(unnamed.size() == 2
                                        && std::ranges::all_of(unnamed, [](const Recorded& one) { return one.refusal == ms::ScreenError::SnapshotRequired; }),
                                    "no snapshot draws nothing");
                      checks.raise();
                  })
            .Execute();
    }};

/// What a caller does to the identity a frame is recorded under.
using Rename = std::function<mx::FrameIdentity(const mx::FrameIdentity&)>;

/// Replays a hand-written monitor scenario, recording every `advance` and every capture as `mdux-verify-scenario` does.
[[nodiscard]] std::vector<Recorded> replayMonitor(const std::vector<ms::ScenarioStep>& steps, const std::vector<std::string_view>& captures = {},
                                                  const Rename& rename = {}) {
    ms::CompiledScenario scenario{};
    scenario.id            = "hand";
    scenario.screenId      = monitor().id;
    scenario.schemaVersion = ms::currentScenarioSchemaVersion;
    scenario.pinnedClock   = {.year = 2026, .month = 12, .day = 25, .hour = 8, .minute = 0, .second = 0};
    scenario.steps         = steps;
    scenario.captureNames  = captures;

    std::vector<Recorded> out;
    mx::FrameStorage      storage{monitor().budget};
    const auto            record = [&](const mx::DemoState& state, const mx::MonitorClock& clock, const ms::LocaleBinding& shown,
                                       std::span<const ms::StateSlot> states, const mx::FrameIdentity& given, bool captured) {
        const mx::FrameIdentity frame = rename ? rename(given) : given;
        const auto              list  = mx::recordMonitorFrame(monitor(), shown, {}, storage, state, clock, frame, states);
        out.push_back({.stamp     = frame.snapshot != nullptr ? std::optional{*frame.snapshot} : std::nullopt,
                       .lastFrame = frame.lastFrame,
                       .refusal   = list.has_value() ? std::nullopt : std::optional{list.error()},
                       .captured  = captured});
    };
    std::array<ms::StepOutcome, ms::maxScenarioExpectations> outcomes{};
    const ms::ReplayReport                                   report = mx::replayMonitorScenario(
        scenario,
        monitor(),
        monitorFont(),
        outcomes,
        [&](const mx::ScenarioCaptureContext& ctx) { record(ctx.state, ctx.clock, ctx.locales, ctx.stateSlots, ctx.frame, true); },
        [&](const mx::DemoState& state, const mx::MonitorClock& clock, std::span<const ms::StateSlot> states, const ms::LocaleBinding& shown,
            const mx::FrameIdentity& frame) {
            record(state, clock, shown, states, frame, false);
            return ms::FrameCounts{};
        });
    speclab::core::Assertions::require(report.passed(), "the replay ran to its end: {}", ms::describe(report.fault));
    return out;
}

const mdux::spec::Register everyMonitorAdvanceIsOneSnapshot{
    "Every advance of the monitor replay is recorded from one snapshot of its own", "evidence-unit", [] {
        return speclab::Test("monitor-replay-one-snapshot-an-advance")
            .Given("the committed endoscope monitor, which requires its five values from one snapshot", [] {})
            .When("three advances are replayed, one of them of several updates and one captured", [] {})
            .Then("each draws from its own numbered snapshot, a capture from the one of its advance, and a second run is the same",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(monitor().requiredSlots.size() == 5, "the screen requires the clock, the class, the video, the pressure and the trace");
                      const std::vector<ms::ScenarioStep> steps{advance(), advance(3), capture("held"), advance()};
                      const auto                          seen = replayMonitor(steps, {"held"});
                      checks.expect(seen.size() == 4, std::format("three frames and one capture are recorded, got {}", seen.size()));
                      if (seen.size() == 4) {
                          const std::array<std::uint64_t, 4> frames{1, 2, 2, 3};
                          for (std::size_t index = 0; index < seen.size(); ++index) {
                              const Recorded& one = seen[index];
                              checks.expect(!one.refusal.has_value(), std::format("recording {} is drawn", index));
                              checks.expect(one.stamp.has_value() && one.stamp->id.view() == "scenario-replay" && one.stamp->frame == frames[index],
                                            std::format("recording {} is of frame {}", index, frames[index]));
                              checks.expect(one.lastFrame == (frames[index] == 1 ? std::nullopt : std::optional{frames[index] - 1}),
                                            std::format("recording {} follows the frame before", index));
                          }
                      }
                      checks.expect(replayMonitor(steps, {"held"}) == seen, "a second replay states the same snapshots");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aMonitorFrameWithoutItsSnapshotIsRefused{
    "A monitor frame offered no snapshot, or one already captured, is refused", "evidence-unit", [] {
        return speclab::Test("monitor-replay-refused-snapshot")
            .Given("a monitor scenario that advances twice, every value of the screen bound", [] {})
            .When("its frames are recorded with no snapshot, and again as though each had already been captured", [] {})
            .Then("no frame is drawn",
                  [] {
                      mdux::spec::Checks                  checks;
                      const std::vector<ms::ScenarioStep> steps{advance(), advance()};
                      const auto                          allRefused = [](const std::vector<Recorded>& seen) {
                          return seen.size() == 2
                                 && std::ranges::all_of(seen, [](const Recorded& one) { return one.refusal == ms::ScreenError::SnapshotRequired; });
                      };
                      checks.expect(allRefused(replayMonitor(steps, {}, [](const mx::FrameIdentity&) { return mx::FrameIdentity{}; })), "no snapshot draws nothing");
                      checks.expect(allRefused(replayMonitor(steps,
                                                             {},
                                                             [](const mx::FrameIdentity& given) {
                                                                 return mx::FrameIdentity{.snapshot = given.snapshot, .lastFrame = given.snapshot->frame};
                                                             })),
                                    "a frame captured before is not drawn again");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
