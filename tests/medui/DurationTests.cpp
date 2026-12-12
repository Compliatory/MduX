// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for `Timer`, `Countdown` and `Stopwatch` (#545) over the committed `timer-panel` screen:
//       what a duration shows, every binding that is refused, and what a stopped, expired or stale one draws.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-080 Time-critical displays over fixed duration formats
// LLM: a stopped, expired or stale display must differ from a running one on the recorded frame; never relax
//      those comparisons to "draws something".

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.generated.screen_timer_panel;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms   = mdux::medui;
namespace draw = mdux::draw;
using speclab::core::Assertions;

[[nodiscard]] std::string read(std::string_view relative) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// The committed font and one locale's text, authenticated against the compiled screen.
struct Words {
    mdux::font::FontPackage font;
    mdux::text::TextPackage text;
    std::string             json;
    std::string             sidecar;

    explicit Words(std::string_view locale) {
        const std::string directory = "generated/text/gallery-" + std::string{locale};
        json                        = read(directory + "/package.json");
        sidecar                     = read(directory + "/runs.bin");
        auto parsedFont             = mdux::font::FontPackage::parse(read("generated/font/dejavu-gallery/package.json"));
        auto parsedText             = mdux::text::TextPackage::parse(json);
        Assertions::require(parsedFont.has_value() && parsedText.has_value(), "the committed packages parse");
        font = std::move(*parsedFont);
        text = std::move(*parsedText);
    }

    [[nodiscard]] ms::TextBinding bind(const ms::ScreenPackage& screen) const {
        const auto bound = ms::TextBinding::create(
            screen, font, text, std::as_bytes(std::span{json.data(), json.size()}), std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
        Assertions::require(bound.has_value(), "the committed text binds");
        return *bound;
    }
};

using Quad = std::array<std::pair<double, double>, 4>;

struct Frame {
    std::optional<ms::ScreenError> error;
    std::vector<Quad>              quads;
};

[[nodiscard]] Frame render(const ms::ScreenPackage& screen, const ms::TextBinding& text, const ms::DurationBinding& durations, const ms::StateBinding& states = {}) {
    std::vector<draw::UiVertex>    vertices(screen.budget.maxVertices);
    std::vector<draw::Index>       indices(screen.budget.maxIndices);
    std::vector<draw::DrawCommand> commands(screen.budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, screen.budget);
    Assertions::require(list.has_value(), "the draw list is made");
    const auto drawn = ms::render(screen, *list, mdux::spec::localeOf(screen, text), {}, {}, {}, {}, {}, {}, {}, states, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, durations);
    Frame      frame{.error = drawn.has_value() ? std::nullopt : std::optional{drawn.error()}};
    for (std::size_t first = 0; first + 4 <= list->vertices().size(); first += 4) {
        Quad quad{};
        for (std::size_t corner = 0; corner < 4; ++corner) {
            const draw::UiVertex& vertex = list->vertices()[first + corner];
            quad[corner]                 = {static_cast<double>(vertex.x), static_cast<double>(vertex.y)};
        }
        frame.quads.push_back(quad);
    }
    return frame;
}

[[nodiscard]] const ms::ScreenPackage& panel() {
    return mdux::medui::generated::screen_timer_panel::screen;
}

[[nodiscard]] ms::DurationSlot elapsed(std::string_view node, std::int64_t milliseconds, ms::DurationRun run = ms::DurationRun::Running) {
    return {.nodeId = node, .meaning = ms::DurationMeaning::Elapsed, .run = run, .milliseconds = milliseconds};
}

[[nodiscard]] ms::DurationSlot remaining(std::string_view node, std::int64_t milliseconds, ms::DurationRun run = ms::DurationRun::Running) {
    return {.nodeId = node, .meaning = ms::DurationMeaning::Remaining, .run = run, .milliseconds = milliseconds};
}

[[nodiscard]] Frame drawn(const Words& words, const ms::TextBinding& text, std::span<const ms::DurationSlot> slots, const ms::StateBinding& states = {}) {
    static_cast<void>(words);
    const auto bound = ms::DurationBinding::create(panel(), slots);
    Assertions::require(bound.has_value(), "the durations bind");
    Frame frame = render(panel(), text, *bound, states);
    Assertions::require(!frame.error.has_value(), "the durations draw");
    return frame;
}

[[nodiscard]] std::optional<ms::ScreenError> refusal(const ms::DurationSlot& slot) {
    const std::array slots{slot};
    const auto       bound = ms::DurationBinding::create(panel(), slots);
    return bound.has_value() ? std::nullopt : std::optional{bound.error()};
}

const mdux::spec::Register durationRounding{
    "duration-rounding-and-limits",
    "evidence-unit",
    [] {
        return speclab::Test("duration-rounding-and-limits")
            .Given("the two duration formats", [] {})
            .When("a duration is asked what it shows", [] {})
            .Then("elapsed time is truncated, remaining time rounded up, and nothing past the format is shown",
                  [] {
                      mdux::spec::Checks checks;
                      constexpr auto Elapsed   = ms::DurationMeaning::Elapsed;
                      constexpr auto Remaining = ms::DurationMeaning::Remaining;
                      constexpr auto Running   = ms::DurationRun::Running;
                      constexpr auto Stopped   = ms::DurationRun::Stopped;
                      constexpr auto Expired   = ms::DurationRun::Expired;
                      const auto shown = [](ms::DurationKind kind, ms::DurationFormat format, ms::DurationMeaning meaning, ms::DurationRun run,
                                            std::int64_t amount) -> std::int64_t {
                          const auto result = ms::durationShown(kind, format, meaning, run, amount);
                          return result.has_value() ? *result : -1 - static_cast<std::int64_t>(result.error());
                      };
                      const auto failed = [](ms::DurationFault fault) {
                          return -1 - static_cast<std::int64_t>(fault);
                      };
                      constexpr auto timer     = ms::DurationKind::Timer;
                      constexpr auto countdown = ms::DurationKind::Countdown;
                      constexpr auto minutes   = ms::DurationFormat::MinutesSeconds;
                      constexpr auto hours     = ms::DurationFormat::HoursMinutesSeconds;
                      checks.expect(shown(timer, minutes, Elapsed, Running, 59'999) == 59, "59.999 s elapsed reads 59");
                      checks.expect(shown(timer, minutes, Elapsed, Running, 60'000) == 60, "a minute reads 60");
                      checks.expect(shown(countdown, minutes, Remaining, Running, 59'001) == 60, "59.001 s left reads 60");
                      checks.expect(shown(countdown, minutes, Remaining, Running, 1) == 1, "a countdown with time left is never zero");
                      checks.expect(shown(countdown, minutes, Remaining, Expired, 0) == 0, "an expired countdown reads zero");
                      checks.expect(shown(countdown, minutes, Remaining, Running, 0) == failed(ms::DurationFault::ExpiryMismatch), "zero and running");
                      checks.expect(shown(countdown, minutes, Remaining, Stopped, 0) == failed(ms::DurationFault::ExpiryMismatch), "zero and stopped");
                      checks.expect(shown(countdown, minutes, Remaining, Expired, 1) == failed(ms::DurationFault::ExpiryMismatch), "expired with time left");
                      checks.expect(shown(timer, minutes, Elapsed, Expired, 0) == failed(ms::DurationFault::StateNotApplicable), "a timer does not expire");
                      checks.expect(shown(timer, minutes, Remaining, Running, 1) == failed(ms::DurationFault::MeaningMismatch), "a timer counts up");
                      checks.expect(shown(countdown, minutes, Elapsed, Running, 1) == failed(ms::DurationFault::MeaningMismatch), "a countdown counts down");
                      checks.expect(shown(timer, minutes, Elapsed, Running, -1) == failed(ms::DurationFault::Negative), "no negative time");
                      checks.expect(shown(timer, minutes, Elapsed, Running, 5'999'999) == 5999, "99:59 is the last of MM:SS");
                      checks.expect(shown(timer, minutes, Elapsed, Running, 6'000'000) == failed(ms::DurationFault::Overflow), "100:00 is refused");
                      checks.expect(shown(countdown, minutes, Remaining, Running, 5'999'001) == failed(ms::DurationFault::Overflow), "rounding up overflows");
                      checks.expect(shown(timer, hours, Elapsed, Running, 359'999'999) == 359'999, "99:59:59 is the last of HH:MM:SS");
                      checks.expect(shown(timer, hours, Elapsed, Running, 360'000'000) == failed(ms::DurationFault::Overflow), "100 h is refused");
                      checks.expect(shown(timer, hours, Elapsed, Running, std::numeric_limits<std::int64_t>::max())
                                        == failed(ms::DurationFault::Overflow),
                                    "the largest integer does not wrap");
                      checks.expect(shown(countdown, hours, Remaining, Running, std::numeric_limits<std::int64_t>::max())
                                        == failed(ms::DurationFault::Overflow),
                                    "nor does rounding it up");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register durationOverflowsFormat{
    "duration-overflows-format",
    "evidence-unit",
    [] {
        return speclab::Test("duration-overflows-format")
            .Given("hosts binding what the screen's displays cannot show", [] {})
            .When("each is bound", [] {})
            .Then("each is refused with its own error",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(refusal(elapsed("timer-minutes", 6'000'000)) == ms::ScreenError::DurationOverflow, "overflow");
                      checks.expect(refusal(remaining("countdown-minutes", 6'000'000)) == ms::ScreenError::DurationOverflow, "countdown overflow");
                      checks.expect(refusal(elapsed("stopwatch-minutes", -1)) == ms::ScreenError::DurationNegative, "negative");
                      checks.expect(refusal(remaining("countdown-minutes", -1)) == ms::ScreenError::DurationNegative, "a countdown below zero");
                      checks.expect(refusal(remaining("countdown-minutes", 0)) == ms::ScreenError::DurationExpiryMismatch, "zero but running");
                      checks.expect(refusal(elapsed("countdown-minutes", 1000)) == ms::ScreenError::DurationMeaningMismatch, "a countdown read as elapsed");
                      checks.expect(refusal(remaining("timer-minutes", 1000)) == ms::ScreenError::DurationMeaningMismatch, "a timer read as remaining");
                      checks.expect(refusal(elapsed("timer-minutes", 1, ms::DurationRun::Expired)) == ms::ScreenError::DurationStateNotApplicable, "expired timer");
                      checks.expect(refusal(elapsed("timer-minutes", 1, static_cast<ms::DurationRun>(9))) == ms::ScreenError::UnknownDurationState,
                                    "a run state outside the set");
                      checks.expect(refusal(elapsed("absent", 1)) == ms::ScreenError::UnknownDurationNode, "an unknown node");
                      const std::array twice{elapsed("timer-minutes", 1), elapsed("timer-minutes", 2)};
                      const auto       bound = ms::DurationBinding::create(panel(), twice);
                      checks.expect(!bound.has_value() && bound.error() == ms::ScreenError::DuplicateDurationSlot, "one slot a node");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register durationRunStates{
    "duration-run-states-are-drawn",
    "evidence-unit",
    [] {
        return speclab::Test("duration-run-states-are-drawn")
            .Given("the committed timer panel", [] {})
            .When("a display is unbound, running, stopped, expired or stale", [] {})
            .Then("no two of those frames are the same",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text = words.bind(panel());
                      const auto         of   = [&](const ms::DurationSlot& slot) {
                          const std::array slots{slot};
                          return drawn(words, text, slots).quads;
                      };
                      const auto unbound = drawn(words, text, {}).quads;
                      const auto running = of(elapsed("timer-minutes", 754'000));
                      const auto stopped = of(elapsed("timer-minutes", 754'000, ms::DurationRun::Stopped));
                      checks.expect(running != unbound, "a bound value is drawn");
                      checks.expect(stopped != running && stopped.size() > running.size(), "a stopped display adds a mark");
                      checks.expect(of(elapsed("timer-minutes", 754'999)) == running, "within a second nothing moves");
                      checks.expect(of(elapsed("timer-minutes", 755'000)) != running, "the next second does");
                      const auto down    = of(remaining("countdown-minutes", 1000));
                      const auto expired = of(remaining("countdown-minutes", 0, ms::DurationRun::Expired));
                      checks.expect(expired != down && expired.size() > down.size(), "an expired countdown adds a mark and a frame");
                      const auto halted = of(remaining("countdown-minutes", 1000, ms::DurationRun::Stopped));
                      checks.expect(halted != expired && halted != down, "stopped is neither running nor expired");

                      const std::array states{ms::StateSlot{.nodeId  = "timer-minutes",
                                                            .quality = static_cast<std::uint8_t>(ms::DataQuality::Stale)}};
                      const auto       stale = ms::StateBinding::create(panel(), states);
                      Assertions::require(stale.has_value(), "the state binds");
                      const std::array slots{elapsed("timer-minutes", 754'000)};
                      checks.expect(drawn(words, text, slots, *stale).quads.size() > running.size(), "a stale value carries the stale mark");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register durationRewritten{
    "duration-rewritten-after-binding",
    "evidence-unit",
    [] {
        return speclab::Test("duration-rewritten-after-binding")
            .Given("an accepted binding whose host storage is then rewritten", [] {})
            .When("the frame is drawn", [] {})
            .Then("the rewritten value is checked again and the frame refused",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text = words.bind(panel());
                      std::array         slots{elapsed("timer-minutes", 1000)};
                      const auto         bound = ms::DurationBinding::create(panel(), slots);
                      Assertions::require(bound.has_value(), "the duration binds");
                      slots[0].milliseconds = 6'000'000;
                      checks.expect(render(panel(), text, *bound).error == ms::ScreenError::DurationOverflow, "an overflow written later");
                      slots[0] = elapsed("timer-hours", 1000);
                      checks.expect(render(panel(), text, *bound).error == ms::ScreenError::SlotRetargeted, "a slot moved to another node");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
