// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// MduX — tests/medui
// Role: BDD scenarios for the frame snapshot: its identity, its join with the typed bindings, render()'s refusal and
//       the frame boundary's order (issue #437).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: Every refusal of FrameSnapshot::join() and both of render()'s need a case here. A refused frame must record
//      nothing: check the list, not only the error.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.evidence.report;
import mdux.draw;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.trace;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64};

constexpr ms::PanelSpec       panel{.colorToken = "Theme.Colors.TopbarBackground"};
constexpr ms::ButtonSpec      button{.labelKey = "STR-GO", .colorToken = "Theme.Colors.PrimaryAction", .source = "go"};
constexpr ms::SignalTraceSpec ecg{.streamSource = "ecg", .colorToken = "Theme.Colors.Nominal"};
constexpr ms::SignalTraceSpec pleth{.streamSource = "pleth", .colorToken = "Theme.Colors.Nominal"};
constexpr ms::ClockSpec       clockSpec{.format = ms::ClockFormat::TimeSeconds};

constexpr std::array nodes{
    ms::CompiledNode{.id = "back", .bounds = {0, 0, 200, 100}, .payload = panel},
    ms::CompiledNode{.id = "btn", .bounds = {4, 4, 40, 20}, .payload = button},
    ms::CompiledNode{.id = "ecg", .bounds = {4, 30, 90, 30}, .payload = ecg},
    ms::CompiledNode{.id = "pleth", .bounds = {100, 30, 90, 30}, .payload = pleth},
    ms::CompiledNode{.id = "clock", .bounds = {4, 70, 60, 20}, .payload = clockSpec},
};

constexpr std::array slots{ms::RequiredSlot{.nodeId = "ecg", .kind = ms::SlotKind::Signal},
                           ms::RequiredSlot{.nodeId = "pleth", .kind = ms::SlotKind::Signal},
                           ms::RequiredSlot{.nodeId = "clock", .kind = ms::SlotKind::Time}};

/// A screen that requires a snapshot of two traces and a clock.
constexpr ms::ScreenPackage strict{.id                    = "snapshots",
                                   .schemaVersion         = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth          = 200,
                                   .surfaceHeight         = 100,
                                   .approvedTextPackages  = {},
                                   .approvedImagePackages = {},
                                   .nodes                 = nodes,
                                   .budget                = budget,
                                   .requiredSlots         = slots};

/// The same nodes with nothing required, and the same under another id.
constexpr ms::ScreenPackage lenient = [] {
    ms::ScreenPackage copy = strict;
    copy.requiredSlots     = {};
    return copy;
}();
constexpr ms::ScreenPackage other = [] {
    ms::ScreenPackage copy = strict;
    copy.id                = "elsewhere";
    return copy;
}();

struct Frame {
    std::array<draw::UiVertex, 4096>  vertices{};
    std::array<draw::Index, 6144>     indices{};
    std::array<draw::DrawCommand, 64> commands{};
};

[[nodiscard]] ms::SnapshotStamp stampOf(std::string_view id, std::uint64_t frame) {
    const auto made = ms::SnapshotId::create(id);
    Assertions::require(made.has_value(), "'{}' is a snapshot id", id);
    return ms::SnapshotStamp{.id = *made, .frame = frame};
}

constexpr std::array<float, 4> samples{0.1F, 0.6F, 0.3F, 0.9F};
constexpr ms::SampleRing        ring{.storage = samples, .oldest = 0, .count = samples.size()};
constexpr std::array            bothTraces{ms::SignalSlot{.streamSource = "ecg", .ring = &ring, .style = {}},
                                           ms::SignalSlot{.streamSource = "pleth", .ring = &ring, .style = {}}};
constexpr std::array            oneTrace{ms::SignalSlot{.streamSource = "ecg", .ring = &ring, .style = {}}};
constexpr ms::CivilTime         noon{.year = 2026, .month = 9, .day = 7, .hour = 12, .minute = 34, .second = 56};

[[nodiscard]] ms::SignalBinding signalsOf(const ms::ScreenPackage& screen, std::span<const ms::SignalSlot> offered) {
    const auto made = ms::SignalBinding::create(screen, offered);
    Assertions::require(made.has_value(), "the signals bind");
    return *made;
}
[[nodiscard]] ms::ReadingBinding timeOf(const ms::ScreenPackage& screen) {
    const auto made = ms::ReadingBinding::create(screen, {}, &noon, "Theme.Colors.Title");
    Assertions::require(made.has_value(), "the time binds");
    return *made;
}

[[nodiscard]] std::optional<ms::SnapshotError> refusal(const mdux::core::Result<ms::FrameSnapshot, ms::SnapshotError>& joined) {
    return joined.has_value() ? std::nullopt : std::optional{joined.error()};
}

const mdux::spec::Register ids{
    "A snapshot id is a bounded token and a stamp is its id with its frame",
    "evidence-unit",
    [] {
        return speclab::Test("medui-snapshot-id")
            .Given("texts that are and are not tokens", [] {})
            .When("each is made a snapshot id", [] {})
            .Then("only a token of 1 to 32 letters, digits, dots, underscores and hyphens is one, and stamps compare whole",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         errorOf = [](std::string_view text) {
                          const auto made = ms::SnapshotId::create(text);
                          return made.has_value() ? std::optional<ms::SnapshotError>{} : std::optional{made.error()};
                      };
                      checks.expect(!errorOf("s1").has_value() && !errorOf("frame_0.A-z").has_value(), "tokens are ids");
                      checks.expect(!errorOf(std::string(ms::maxSnapshotIdLength, 'a')).has_value(), "the longest id is one");
                      checks.expect(errorOf("") == ms::SnapshotError::EmptyId, "an empty text is refused");
                      checks.expect(errorOf(std::string(ms::maxSnapshotIdLength + 1, 'a')) == ms::SnapshotError::IdTooLong, "one character more is refused");
                      for (const std::string_view text : {"s 1", "s/1", "s\n", "é", "s:1"}) {
                          checks.expect(errorOf(text) == ms::SnapshotError::IdMalformed, std::format("'{}' is refused", text));
                      }
                      checks.expect(ms::SnapshotId::create("s1")->view() == "s1", "an id spells what it was given");
                      checks.expect(stampOf("s1", 1) == stampOf("s1", 1), "the same id and frame are one stamp");
                      checks.expect(stampOf("s1", 1) != stampOf("s2", 1), "another id is another stamp");
                      checks.expect(stampOf("s1", 1) != stampOf("s1", 2), "another frame of the same id is another stamp");
                      checks.expect(stampOf("s1", 1) != stampOf("s10", 1), "a longer id that begins the same is another stamp");
                      for (const ms::SnapshotError error :
                           {ms::SnapshotError::EmptyId, ms::SnapshotError::IdTooLong, ms::SnapshotError::IdMalformed, ms::SnapshotError::Absent,
                            ms::SnapshotError::ForeignBinding, ms::SnapshotError::Unstamped, ms::SnapshotError::Mixed, ms::SnapshotError::FrameOutOfOrder,
                            ms::SnapshotError::MissingSlot, ms::SnapshotError::StepOutOfOrder}) {
                          checks.expect(ms::describe(error) != "unknown snapshot error", "every refusal is described");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register joins{
    "A snapshot joins only bindings that all state it and hold every required value",
    "evidence-unit",
    [] {
        return speclab::Test("medui-snapshot-join")
            .Given("a screen that requires two traces and a clock, and bindings stamped in every wrong way", [] {})
            .When("each set is joined", [] {})
            .Then("only the complete set of one stamp joins, and each other is refused for its own reason",
                  [] {
                      mdux::spec::Checks checks;
                      // The fixture approves no text package, which validate() refuses for its own reason; its list is its own.
                      const auto valid = strict.validate();
                      Assertions::require(valid.has_value() || valid.error() != ms::SchemaError::RequiredSlotsInconsistent, "the fixture's required slots are its own");
                      const ms::SnapshotStamp s1 = stampOf("s1", 1);
                      const ms::SnapshotStamp s2 = stampOf("s2", 1);
                      const ms::SnapshotStamp s1next = stampOf("s1", 2);

                      const ms::SignalBinding  signals = signalsOf(strict, bothTraces).stampedWith(s1);
                      const ms::ReadingBinding time    = timeOf(strict).stampedWith(s1);
                      const ms::FrameValues    whole{.readings = &time, .signals = &signals};

                      const auto joined = ms::FrameSnapshot::join(strict, &s1, whole);
                      Assertions::require(joined.has_value(), "the complete snapshot joins");
                      checks.expect(joined->joined() && joined->approvedBy(strict) && !joined->approvedBy(other), "it is joined for its screen only");
                      checks.expect(joined->stamp().has_value() && *joined->stamp() == s1, "it carries the stamp");
                      checks.expect(!ms::FrameSnapshot{}.joined() && !ms::FrameSnapshot{}.approvedBy(strict), "a default snapshot is not joined");

                      checks.expect(refusal(ms::FrameSnapshot::join(strict, nullptr, whole)) == ms::SnapshotError::Absent, "no identity is refused");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s2, whole)) == ms::SnapshotError::Mixed, "bindings of another id are refused");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1next, whole)) == ms::SnapshotError::Mixed,
                                    "bindings of the frame before are refused though the id is reused");

                      const ms::ReadingBinding staleTime = timeOf(strict).stampedWith(s2);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.readings = &staleTime, .signals = &signals})) == ms::SnapshotError::Mixed,
                                    "one binding of another snapshot is refused");

                      const ms::SignalBinding bare = signalsOf(strict, bothTraces);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.readings = &time, .signals = &bare})) == ms::SnapshotError::Unstamped,
                                    "a required value in an unstamped binding is refused");

                      const ms::SignalBinding partial = signalsOf(strict, oneTrace).stampedWith(s1);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.readings = &time, .signals = &partial})) == ms::SnapshotError::MissingSlot,
                                    "a required trace with no slot is refused");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.signals = &signals})) == ms::SnapshotError::MissingSlot,
                                    "a required clock with no binding is refused");
                      const auto               timeless = ms::ReadingBinding::create(strict, {});
                      const ms::ReadingBinding noTime   = timeless->stampedWith(s1);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.readings = &noTime, .signals = &signals})) == ms::SnapshotError::MissingSlot,
                                    "a required clock with no time is refused");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {})) == ms::SnapshotError::MissingSlot, "nothing offered is refused");

                      const ms::SignalBinding foreign = signalsOf(other, bothTraces).stampedWith(s1);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.readings = &time, .signals = &foreign})) == ms::SnapshotError::ForeignBinding,
                                    "a binding made for another screen is refused");

                      // A stamped binding that holds nothing still states a snapshot: of another one, it is a mix.
                      const ms::StatusBinding emptyOther = ms::StatusBinding{}.stampedWith(s2);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, {.readings = &time, .status = &emptyOther, .signals = &signals})) == ms::SnapshotError::Mixed,
                                    "an empty binding of another snapshot is refused");

                      checks.expect(!refusal(ms::FrameSnapshot::join(strict, &s1, whole, std::uint64_t{0})).has_value(), "the frame after the last joins");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, whole, std::uint64_t{1})) == ms::SnapshotError::FrameOutOfOrder, "the same frame again is refused");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, whole, std::uint64_t{5})) == ms::SnapshotError::FrameOutOfOrder, "an earlier frame is refused");
                      const ms::SnapshotStamp  skipped     = stampOf("s1", 3);
                      const ms::SignalBinding  signalsSkip = signalsOf(strict, bothTraces).stampedWith(skipped);
                      const ms::ReadingBinding timeSkip    = timeOf(strict).stampedWith(skipped);
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &skipped, {.readings = &timeSkip, .signals = &signalsSkip}, std::uint64_t{1}))
                                        == ms::SnapshotError::FrameOutOfOrder,
                                    "a skipped frame is refused");
                      checks.expect(refusal(ms::FrameSnapshot::join(strict, &s1, whole, std::numeric_limits<std::uint64_t>::max())) == ms::SnapshotError::FrameOutOfOrder,
                                    "no frame follows the last number");

                      // Nothing required: nothing offered joins, an unstamped binding is no part of it, and a mix is still one.
                      checks.expect(!refusal(ms::FrameSnapshot::join(lenient, &s1, {})).has_value(), "a screen that requires nothing joins with nothing");
                      const ms::SignalBinding lenientBare = signalsOf(lenient, oneTrace);
                      checks.expect(!refusal(ms::FrameSnapshot::join(lenient, &s1, {.signals = &lenientBare})).has_value(), "an unstamped binding it does not require joins");
                      const ms::SignalBinding lenientOther = lenientBare.stampedWith(s2);
                      checks.expect(refusal(ms::FrameSnapshot::join(lenient, &s1, {.signals = &lenientOther})) == ms::SnapshotError::Mixed, "a mix is refused there too");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register renders{
    "A screen that requires a snapshot draws only from one joined over the bindings it is given",
    "evidence-unit",
    [] {
        return speclab::Test("medui-snapshot-render")
            .Given("a screen that requires two traces and a clock", [] {})
            .When("it is rendered with no snapshot, with one joined elsewhere, with bindings changed since the join, and with its own", [] {})
            .Then("only the last draws, as the same bytes the screen draws when it requires nothing, and a refusal records nothing",
                  [] {
                      mdux::spec::Checks checks;
                      static Frame       frame;
                      const auto         attempt = [&](const ms::ScreenPackage& screen, const ms::SignalBinding& signals, const ms::ReadingBinding& readings,
                                               const ms::FrameSnapshot& snapshot) {
                          auto created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                          Assertions::require(created.has_value(), "scratch");
                          draw::DrawList list     = std::move(*created);
                          const auto     rendered = ms::render(screen, list, {}, {}, signals, readings, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                               {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, snapshot);
                          const auto     bytes    = std::as_bytes(list.vertices());
                          return std::pair{rendered.has_value() ? std::optional<ms::ScreenError>{} : std::optional{rendered.error()},
                                           std::vector<std::byte>{bytes.begin(), bytes.end()}};
                      };
                      const ms::SnapshotStamp  s1      = stampOf("s1", 1);
                      const ms::SnapshotStamp  s2      = stampOf("s1", 2);
                      const ms::SignalBinding  signals = signalsOf(strict, bothTraces).stampedWith(s1);
                      const ms::ReadingBinding time    = timeOf(strict).stampedWith(s1);
                      const auto               joined  = ms::FrameSnapshot::join(strict, &s1, {.readings = &time, .signals = &signals});
                      Assertions::require(joined.has_value(), "the snapshot joins");

                      const auto none = attempt(strict, signals, time, {});
                      checks.expect(none.first == ms::ScreenError::SnapshotRequired && none.second.empty(), "no snapshot: refused, nothing recorded");

                      const ms::SignalBinding  elsewhereSignals = signalsOf(other, bothTraces).stampedWith(s1);
                      const ms::ReadingBinding elsewhereTime    = timeOf(other).stampedWith(s1);
                      const auto               elsewhere        = ms::FrameSnapshot::join(other, &s1, {.readings = &elsewhereTime, .signals = &elsewhereSignals});
                      Assertions::require(elsewhere.has_value(), "the other screen's snapshot joins");
                      const auto foreign = attempt(strict, signals, time, *elsewhere);
                      checks.expect(foreign.first == ms::ScreenError::SnapshotRequired && foreign.second.empty(), "a snapshot joined for another screen: refused");

                      const auto restamped = attempt(strict, signals.stampedWith(s2), time, *joined);
                      checks.expect(restamped.first == ms::ScreenError::SnapshotChanged && restamped.second.empty(), "a binding of the next frame under this snapshot: refused");
                      const auto unstamped = attempt(strict, signalsOf(strict, bothTraces), time, *joined);
                      checks.expect(unstamped.first == ms::ScreenError::SnapshotChanged && unstamped.second.empty(), "a binding made again without its stamp: refused");
                      const auto dropped = attempt(strict, signals, {}, *joined);
                      checks.expect(dropped.first == ms::ScreenError::SnapshotChanged && dropped.second.empty(), "a binding left out of the call: refused");

                      const auto drawn    = attempt(strict, signals, time, *joined);
                      const auto standard = attempt(lenient, signalsOf(lenient, bothTraces), timeOf(lenient), {});
                      checks.expect(!drawn.first.has_value() && !drawn.second.empty(), "its own snapshot: drawn");
                      checks.expect(!standard.first.has_value(), "a screen that requires nothing draws with no snapshot");
                      checks.expect(drawn.second == standard.second, "a snapshot changes what is refused, not what is drawn");
                      const auto partial = attempt(lenient, signalsOf(lenient, oneTrace), {}, {});
                      checks.expect(!partial.first.has_value(), "a screen that requires nothing still draws an unbound value");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register boundary{
    "The frame boundary takes its steps in one order and captures the snapshot it rendered",
    "evidence-unit",
    [] {
        return speclab::Test("medui-snapshot-boundary")
            .Given("a frame boundary", [] {})
            .When("its steps are taken in order, out of order, and after a refused snapshot", [] {})
            .Then("only the order consume, update, bind, render, capture is taken, and nothing is captured from an abandoned frame",
                  [] {
                      mdux::spec::Checks      checks;
                      const ms::SnapshotStamp s1 = stampOf("s1", 7);
                      ms::FrameBoundary       frame;
                      checks.expect(frame.next() == ms::FrameStep::Consume && !frame.lastFrame().has_value(), "a boundary starts at consume, with no frame behind it");

                      const auto out = [](const auto& result) { return !result.has_value() && result.error() == ms::SnapshotError::StepOutOfOrder; };
                      checks.expect(out(frame.update()) && out(frame.bind(s1)) && out(frame.render()) && out(frame.capture()), "nothing comes before consume");
                      checks.expect(frame.next() == ms::FrameStep::Consume, "a refused step changes nothing");

                      checks.expect(frame.consume().has_value() && out(frame.consume()) && out(frame.bind(s1)), "update follows consume, and nothing else");
                      checks.expect(frame.update().has_value() && out(frame.render()) && out(frame.capture()), "nothing renders before a snapshot is bound");
                      checks.expect(frame.bind(s1).has_value() && out(frame.capture()), "nothing is captured before it is rendered");
                      const auto rendered = frame.render();
                      checks.expect(rendered.has_value() && *rendered == s1, "the frame renders from the bound snapshot");
                      const auto captured = frame.capture();
                      checks.expect(captured.has_value() && *captured == s1, "what is captured is what was rendered");
                      checks.expect(frame.next() == ms::FrameStep::Consume && frame.lastFrame() == std::uint64_t{7}, "the frame ends and is remembered");

                      // A frame whose snapshot was refused ends with nothing captured, and the last frame stays the last.
                      checks.expect(frame.consume().has_value() && frame.update().has_value(), "the next frame begins");
                      frame.abandon();
                      checks.expect(frame.next() == ms::FrameStep::Consume && out(frame.render()) && out(frame.capture()), "an abandoned frame renders and captures nothing");
                      checks.expect(frame.lastFrame() == std::uint64_t{7}, "an abandoned frame is not the last frame");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
