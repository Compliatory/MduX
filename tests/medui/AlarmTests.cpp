// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `AlarmBanner` and `AlarmList` (#537): the binding's refusals, what each
//       priority draws, flashing over injected time and what an empty and an unbound region show.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-062 Alarm presentation, ADR-058 Fixed-step animation over injected time
// LLM: A hand-built node over the committed alarm-panel text; only the solid quads (frame, marks, bars) are counted.

import std;
import speclab;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 2> messages{"STR-AP-MSG-SENSOR", "STR-AP-MSG-LIMIT"};

constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
    .id      = "active",
    .bounds  = {.x = 0, .y = 0, .width = 480, .height = 120},
    .payload = ms::AlarmSpec{.kind = ms::AlarmKind::List, .requirement = "REQ-1", .source = "alarms", .messageKeys = messages, .maxRows = 3}}};

constexpr mdux::draw::DrawBudget budget{.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 16};

[[nodiscard]] std::string read(std::string_view relative) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// The committed English text of the alarm panel, and the screen approval that matches it.
struct Words {
    std::string                            canonical{read("generated/text/alarm-panel-en-us/package.json")};
    std::string                            sidecar{read("generated/text/alarm-panel-en-us/runs.bin")};
    mdux::text::TextPackage                text{*mdux::text::TextPackage::parse(canonical)};
    mdux::font::FontPackage                font{*mdux::font::FontPackage::parse(read("generated/font/" + text.atlasId + "/package.json"))};
    std::array<ms::TextPackageApproval, 1> approvals{
        ms::TextPackageApproval{.locale        = text.locale,
                                .packageId     = text.header.id,
                                .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical.data(), canonical.size()}))}};
};

[[nodiscard]] const Words& words() {
    static const Words held;
    return held;
}

[[nodiscard]] ms::ScreenPackage screen() {
    return {.id                   = "alarms",
            .schemaVersion        = mdux::evidence::kSchemaVersion,
            .surfaceWidth         = 480,
            .surfaceHeight        = 200,
            .approvedTextPackages = words().approvals,
            .nodes                = nodes,
            .budget               = budget};
}

/// What one frame recorded.
struct Drawn {
    std::uint32_t rects{0};
    std::uint32_t deferred{0};
    std::size_t   vertices{0};
    bool          ok{false};
};

[[nodiscard]] Drawn draw(const ms::AlarmBinding& alarms, ms::MotionView motion = {}, bool unworded = false,
                         ms::ScreenError* refusal = nullptr) {
    std::vector<mdux::draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, budget);
    if (!list.has_value()) {
        return {};
    }
    const auto held  = screen();
    const auto bound = ms::TextBinding::create(held, words().font, words().text, std::as_bytes(std::span{words().canonical.data(), words().canonical.size()}),
                                               std::as_bytes(std::span{words().sidecar.data(), words().sidecar.size()}));
    speclab::core::Assertions::require(bound.has_value(), "the committed text binds");
    const auto stats = ms::render(held, *list, mdux::spec::localeOf(held, unworded ? ms::TextBinding{} : *bound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, motion, alarms);
    if (!stats.has_value()) {
        if (refusal != nullptr) {
            *refusal = stats.error();
        }
        return {};
    }
    // Solid quads only: the words are sampled ones.
    const auto solid = std::ranges::count(list->vertices(), static_cast<std::uint32_t>(mdux::draw::DrawMode::Solid), &mdux::draw::UiVertex::mode);
    return {.rects = static_cast<std::uint32_t>(solid / 4), .deferred = stats->deferred, .vertices = list->vertices().size(), .ok = true};
}

const mdux::spec::Register refusals{
    "An alarm outside the closed sets or past the rows is refused, never cut",
    "evidence-unit",
    [] {
        return speclab::Test("medui-alarm-binding")
            .Given("a list of three rows and two messages", [] {})
            .When("slots are bound", [] {})
            .Then("only members, listed messages and at most three alarms are taken",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         held = screen();
                      const auto         refused = [&held](std::span<const ms::AlarmEntry> entries, ms::ScreenError expected) {
                          const std::array<ms::AlarmSlot, 1> slot{ms::AlarmSlot{.nodeId = "active", .entries = entries}};
                          const auto                         made = ms::AlarmBinding::create(held, slot);
                          return !made.has_value() && made.error() == expected;
                      };
                      const std::array<ms::AlarmEntry, 1> unspecified{ms::AlarmEntry{}};
                      const std::array<ms::AlarmEntry, 1> beyond{ms::AlarmEntry{.priority = static_cast<ms::AlarmPriority>(9)}};
                      const std::array<ms::AlarmEntry, 1> unlisted{ms::AlarmEntry{.priority = ms::AlarmPriority::Low, .message = 2}};
                      std::array<ms::AlarmEntry, 4>       four{};
                      four.fill({.priority = ms::AlarmPriority::Low});
                      checks.expect(refused(unspecified, ms::ScreenError::AlarmPriorityOutOfRange), "an unset priority");
                      checks.expect(refused(beyond, ms::ScreenError::AlarmPriorityOutOfRange), "a priority past the set");
                      checks.expect(refused(unlisted, ms::ScreenError::AlarmMessageOutOfRange), "a message past the list");
                      checks.expect(refused(four, ms::ScreenError::AlarmRowsExceeded), "more alarms than rows");

                      const std::array<ms::AlarmSlot, 1> elsewhere{ms::AlarmSlot{.nodeId = "nowhere"}};
                      const auto                         unknown = ms::AlarmBinding::create(held, elsewhere);
                      checks.expect(!unknown.has_value() && unknown.error() == ms::ScreenError::UnknownAlarmNode, "an unknown node");
                      const std::array<ms::AlarmSlot, 2> twice{ms::AlarmSlot{.nodeId = "active"}, ms::AlarmSlot{.nodeId = "active"}};
                      const auto                         doubled = ms::AlarmBinding::create(held, twice);
                      checks.expect(!doubled.has_value() && doubled.error() == ms::ScreenError::DuplicateAlarmSlot, "one slot a node");

                      // The entries are the host's storage, so a frame proves them again.
                      std::array<ms::AlarmEntry, 1>      live{ms::AlarmEntry{.priority = ms::AlarmPriority::Low}};
                      const std::array<ms::AlarmSlot, 1> slot{ms::AlarmSlot{.nodeId = "active", .entries = live}};
                      const auto                         bound = ms::AlarmBinding::create(held, slot);
                      checks.expect(bound.has_value() && draw(*bound).ok, "a member draws");
                      ms::ScreenError refusal{};
                      checks.expect(bound.has_value() && !draw(*bound, {}, true, &refusal).ok && refusal == ms::ScreenError::AlarmTextUnbound,
                                    "an active alarm without bound text is refused, not drawn as a bare mark");
                      live[0].message = 7;
                      checks.expect(bound.has_value() && !draw(*bound).ok, "one changed to an unlisted message is refused at the frame");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawing{
    "Each priority draws its own shape, flashes over injected time and keeps doing so with reduced motion",
    "evidence-unit",
    [] {
        return speclab::Test("medui-alarm-draw")
            .Given("a list bound to one alarm of each priority in turn", [] {})
            .When("it is drawn at both halves of each period", [] {})
            .Then("shape follows the priority and phase follows the clock",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         held = screen();
                      const auto         with = [&held](ms::AlarmEntry entry, ms::MotionView motion) {
                          const std::array<ms::AlarmEntry, 1> entries{entry};
                          const std::array<ms::AlarmSlot, 1>  slot{ms::AlarmSlot{.nodeId = "active", .entries = entries}};
                          const auto                          bound = ms::AlarmBinding::create(held, slot);
                          return bound.has_value() ? draw(*bound, motion) : Drawn{};
                      };
                      const auto unbound = draw({});
                      checks.expect(unbound.ok && unbound.rects == 0 && unbound.deferred == 1, "an unbound region draws nothing and is deferred");
                      const std::array<ms::AlarmSlot, 1> none{ms::AlarmSlot{.nodeId = "active"}};
                      const auto                         empty = ms::AlarmBinding::create(held, none);
                      checks.expect(empty.has_value() && draw(*empty).rects == 4, "an empty region is its frame alone");

                      for (const ms::AlarmPriority priority : ms::alarmPriorities) {
                          const std::string   name{ms::toWire(priority)};
                          const std::uint32_t period = ms::alarmFlashPeriodMs(priority);
                          const std::uint64_t later  = period / 2U;
                          const auto          on     = with({.priority = priority}, {});
                          const auto          off    = with({.priority = priority}, {.nowMs = later});
                          const auto          still  = with({.priority = priority}, {.nowMs = later, .reducedMotion = true});
                          const auto          acked  = with({.priority = priority, .acknowledged = true}, {});
                          checks.expect(on.ok && on.rects == 4 + 1 + static_cast<std::uint32_t>(ms::alarmBars(priority)), name + ": its bars");
                          checks.expect(period == 0 ? off.vertices == on.vertices : off.vertices != on.vertices, name + ": its phase");
                          checks.expect(still.vertices == off.vertices, name + ": reduced motion keeps the phase");
                          checks.expect(acked.vertices == with({.priority = priority, .acknowledged = true}, {.nowMs = later}).vertices
                                            && acked.vertices != on.vertices,
                                        name + ": an acknowledged one is steady and unfilled");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

// The bounds are ranges that secondary sources report for visual alarm signals. They have not been checked against
// the official text of any standard, and this scenario establishes no conformity: it keeps the figures from drifting.
const mdux::spec::Register flashingFigures{
    "The flashing figures stay inside the ranges secondary sources report",
    "unit",
    [] {
        return speclab::Test("medui-alarm-figures")
            .Given("the figure of each priority", [] {})
            .When("it is compared with the reported ranges", [] {})
            .Then("period, frequency and duty are inside them, and Low is steady in the alert colour",
                  [] {
                      mdux::spec::Checks checks;
                      struct Range {
                          ms::AlarmPriority priority;
                          std::uint32_t     periodMs;
                          std::uint32_t     lowestMilliHz;
                          std::uint32_t     highestMilliHz;
                      };
                      for (const Range& range : {Range{ms::AlarmPriority::High, 500, 1400, 2800}, Range{ms::AlarmPriority::Medium, 2000, 400, 800}}) {
                          const std::string   name{ms::toWire(range.priority)};
                          const std::uint32_t period = ms::alarmFlashPeriodMs(range.priority);
                          checks.expect(period == range.periodMs, name + ": its period");
                          checks.expect(1'000'000U / period >= range.lowestMilliHz && 1'000'000U / period <= range.highestMilliHz, name + ": its frequency");
                          std::uint32_t filled = 0;
                          for (std::uint32_t at = 0; at < period; ++at) {
                              filled += ms::alarmFilled(range.priority, false, at) ? 1U : 0U;
                          }
                          const std::uint32_t percent = filled * 100U / period;
                          checks.expect(percent == 50 && percent >= 20 && percent <= 60, name + ": its duty");
                      }
                      checks.expect(ms::alarmFlashPeriodMs(ms::AlarmPriority::Low) == 0 && ms::alarmFilled(ms::AlarmPriority::Low, false, 1234), "Low is steady");
                      checks.expect(ms::alarmColorToken(ms::AlarmPriority::Low) == "Theme.Colors.Alert", "Low is drawn in the alert colour");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
