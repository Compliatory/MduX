// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/medui
// Role: BDD scenarios for the interaction and data-quality states of the screen runtime (#399).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-005 Error handling and exceptions policy
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: States (#399): every closed-set member is drawn on every node kind that admits it, a value outside either set
//      is refused at create() and again at render(), and nothing is drawn when a frame is refused. A new
//      state member needs a row in `everyInteractionState`/`everyQuality` and its own distinct mark here.
//
// What these scenarios hold is the part of the acceptance a unit can: each state is reachable from a
// binding the caller supplies, each draws something no other state draws (so one cannot be mistaken
// for another by the marks alone), and an index outside the closed sets is refused rather than
// clamped. The rendered-golden pipeline (`mdux-verify-ui`) does not yet vary a state, and these
// frame-level expectations are what stands in for a golden per state until it does.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.draw;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.trace;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64};

constexpr ms::PanelSpec           panel{.colorToken = "Theme.Colors.TopbarBackground"};
constexpr ms::ButtonSpec          button{.labelKey = "STR-GO", .colorToken = "Theme.Colors.PrimaryAction", .source = "go"};
constexpr ms::CriticalButtonSpec  critical{.labelKey = "STR-STOP", .colorToken = "Theme.Colors.Fault", .onPress = ms::SystemEvent::Unspecified};
constexpr ms::TextInputSpec       field{.source = "patient", .colorToken = "Theme.Colors.Title", .maxLength = 8};
// `Nominal` rather than `ScoreDigits`: the darker `ScoreDigits` of #432 sits close to `Fault` in luma, so an
// `Invalid` mark over it on a light panel is refused as `StateNotLegible` (ADR-032) and this fixture
// is about drawing every state.
constexpr ms::NumericDisplaySpec  number{.requirement = "REQ-1", .templateId = "T", .source = "spo2", .colorToken = "Theme.Colors.Nominal"};
constexpr ms::ClockSpec           clockSpec{.format = ms::ClockFormat::TimeSeconds};
constexpr ms::StatusIndicatorSpec indicator{};
constexpr ms::SignalTraceSpec     trace{.streamSource = "ecg", .colorToken = "Theme.Colors.Nominal"};
constexpr ms::VulkanViewportSpec  viewport{.streamSource = "wf"};

constexpr std::array nodes{
    ms::CompiledNode{  .id = "back",  .bounds = {0, 0, 200, 100},     .payload = panel},
    ms::CompiledNode{   .id = "btn",    .bounds = {4, 4, 40, 20},    .payload = button},
    ms::CompiledNode{  .id = "crit",   .bounds = {48, 4, 40, 20},  .payload = critical},
    ms::CompiledNode{ .id = "field",   .bounds = {92, 4, 60, 20},     .payload = field},
    ms::CompiledNode{   .id = "num",   .bounds = {4, 30, 40, 20},    .payload = number},
    ms::CompiledNode{ .id = "clock",  .bounds = {48, 30, 40, 20}, .payload = clockSpec},
    ms::CompiledNode{.id = "status",  .bounds = {92, 30, 40, 20}, .payload = indicator},
    ms::CompiledNode{ .id = "trace",   .bounds = {4, 56, 60, 30},     .payload = trace},
    ms::CompiledNode{  .id = "view",  .bounds = {70, 56, 60, 30},  .payload = viewport},
    ms::CompiledNode{  .id = "tiny",    .bounds = {140, 4, 1, 1},    .payload = button},
    ms::CompiledNode{.id = "narrow",  .bounds = {150, 4, 11, 20},    .payload = button},
    ms::CompiledNode{   .id = "low", .bounds = {150, 60, 30, 20},    .payload = button},
    ms::CompiledNode{  .id = "high", .bounds = {160, 64, 30, 20},    .payload = button},
};

constexpr ms::ScreenPackage screen{.id                    = "states",
                                   .schemaVersion         = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth          = 200,
                                   .surfaceHeight         = 100,
                                   .approvedTextPackages  = {},
                                   .approvedImagePackages = {},
                                   .nodes                 = nodes,
                                   .budget                = budget};

constexpr std::array everyInteractionState{ms::InteractionState::Enabled,
                                           ms::InteractionState::Disabled,
                                           ms::InteractionState::Focused,
                                           ms::InteractionState::Pressed,
                                           ms::InteractionState::Selected,
                                           ms::InteractionState::Invalid};
constexpr std::array everyQuality{ms::DataQuality::Valid, ms::DataQuality::Stale, ms::DataQuality::Invalid, ms::DataQuality::OutOfRange};

constexpr std::array interactiveIds{std::string_view{"btn"}, std::string_view{"crit"}, std::string_view{"field"}};
constexpr std::array boundIds{std::string_view{"num"},
                              std::string_view{"clock"},
                              std::string_view{"status"},
                              std::string_view{"trace"},
                              std::string_view{"view"}};

struct Frame {
    std::array<draw::UiVertex, 4096>  vertices{};
    std::array<draw::Index, 6144>     indices{};
    std::array<draw::DrawCommand, 64> commands{};
};

/// The bytes a frame recorded, so two frames can be said to differ without reading a colour.
struct Recorded {
    ms::FrameStats         stats;
    std::vector<std::byte> bytes;
    std::size_t            vertexCount{0};
};

[[nodiscard]] std::optional<Recorded> record(const ms::StateBinding& states) {
    static Frame frame;
    auto         created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
    Assertions::require(created.has_value(), "scratch");
    draw::DrawList list     = std::move(*created);
    const auto     rendered = ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, states);
    if (!rendered.has_value()) {
        return std::nullopt;
    }
    Recorded out;
    out.stats        = *rendered;
    out.vertexCount  = list.vertices().size();
    const auto bytes = std::as_bytes(list.vertices());
    out.bytes.assign(bytes.begin(), bytes.end());
    return out;
}

[[nodiscard]] std::optional<ms::ScreenError> refusalOf(std::span<const ms::StateSlot> slots) {
    const auto made = ms::StateBinding::create(screen, slots);
    return made.has_value() ? std::optional<ms::ScreenError>{} : std::optional{made.error()};
}

[[nodiscard]] ms::StateSlot interactionSlot(std::string_view id, ms::InteractionState state) {
    return ms::StateSlot{.nodeId = id, .interaction = static_cast<std::uint8_t>(state)};
}
[[nodiscard]] ms::StateSlot qualitySlot(std::string_view id, ms::DataQuality quality) {
    return ms::StateSlot{.nodeId = id, .quality = static_cast<std::uint8_t>(quality)};
}

/// One slot in a binding, drawn; fails the scenario if the frame is refused.
[[nodiscard]] Recorded drawn(const ms::StateSlot& slot) {
    const std::array slots{slot};
    const auto       made = ms::StateBinding::create(screen, slots);
    Assertions::require(made.has_value(), "the slot binds");
    const auto frame = record(*made);
    Assertions::require(frame.has_value(), "the frame draws");
    return *frame;
}

const mdux::spec::Register statedQuality{
    "A screen that requires a stated data quality takes no silent Valid",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-stated-quality-required")
            .Given("a screen whose recipe asked that every bound value state its data quality", [] {})
            .When("it is rendered with a member for none, for all but one, and for each of its five bound values", [] {})
            .Then("only the last is drawn, as the same bytes the default draws, and a refusal records nothing",
                  [] {
                      mdux::spec::Checks checks;
                      ms::ScreenPackage  strict = screen;
                      strict.requiresStatedQuality = true;
                      static Frame frame;
                      const auto   attempt = [&](const ms::ScreenPackage& shown, std::span<const ms::StateSlot> slots) {
                          auto created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                          Assertions::require(created.has_value(), "scratch");
                          draw::DrawList list    = std::move(*created);
                          const auto     binding = ms::StateBinding::create(shown, slots);
                          Assertions::require(binding.has_value(), "binds");
                          const auto rendered = ms::render(shown, list, {}, {}, {}, {}, {}, {}, {}, {}, *binding);
                          const auto bytes    = std::as_bytes(list.vertices());
                          return std::pair{rendered.has_value() ? std::optional<ms::ScreenError>{} : std::optional{rendered.error()},
                                           std::vector<std::byte>{bytes.begin(), bytes.end()}};
                      };
                      std::vector<ms::StateSlot> all;
                      for (const std::string_view id : boundIds) {
                          all.push_back(qualitySlot(id, ms::DataQuality::Valid));
                      }
                      const auto none = attempt(strict, {});
                      checks.expect(none.first == ms::ScreenError::UnstatedDataQuality && none.second.empty(), "no member: refused, nothing recorded");
                      for (std::size_t left = 0; left < all.size(); ++left) {
                          auto fewer = all;
                          fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(left));
                          checks.expect(attempt(strict, fewer).first == ms::ScreenError::UnstatedDataQuality,
                                        std::format("{} unstated is refused", boundIds[left]));
                      }
                      const auto stated   = attempt(strict, all);
                      const auto standard = attempt(screen, {});
                      checks.expect(!stated.first.has_value(), "every value stated: drawn");
                      checks.expect(!standard.first.has_value(), "the default still takes an unstated value");
                      checks.expect(stated.second == standard.second, "a stated Valid draws what the default draws");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace

const mdux::spec::Register aReadingsMarkOnTheClearGroundStandsClearOfIt{
    "An Invalid mark on a ScoreDigits live trace on the clear ground is not drawn in a colour lost on that ground",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-reading-mark-clears-ground")
            .Given("a ScoreDigits live trace with no panel beneath it, in the default palette", [] {})
            .When("it is drawn as Invalid", [] {})
            .Then("the mark is Neutral, not the TopbarBackground that vanishes into the light ground",
                  [] {
                      mdux::spec::Checks              checks;
                      static constexpr ms::SignalTraceSpec score{.streamSource = "SPO2", .colorToken = "Theme.Colors.ScoreDigits"};
                      static constexpr std::array             alone{ms::CompiledNode{.id = "num", .bounds = {4, 30, 40, 20}, .payload = score}};
                      ms::ScreenPackage                       bare = screen;
                      bare.nodes                                   = alone;
                      const std::array slots{qualitySlot("num", ms::DataQuality::Invalid)};
                      const auto       states = ms::StateBinding::create(bare, slots);
                      Assertions::require(states.has_value(), "the slot binds");

                      // A live trace: only live content is judged against what shows through its field.
                      static constexpr std::array<float, 4> samples{0.1F, 0.6F, 0.3F, 0.8F};
                      static const ms::SampleRing           ring{.storage = samples, .oldest = 0, .count = samples.size()};
                      static const std::array               signalSlots{ms::SignalSlot{.streamSource = "SPO2", .ring = &ring, .style = {}}};
                      const auto                            signals = ms::SignalBinding::create(bare, signalSlots);
                      Assertions::require(signals.has_value(), "the trace binds");

                      static Frame frame;
                      auto         created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      draw::DrawList list     = std::move(*created);
                      const auto     rendered = ms::render(bare, list, {}, {}, *signals, {}, {}, {}, {}, {}, *states);
                      Assertions::require(rendered.has_value(), "the frame draws");

                      const auto has = [&list](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
                          const std::uint32_t colour = draw::packColor(mdux::core::ColorRgba8{.r = r, .g = g, .b = b, .a = 255});
                          return std::ranges::any_of(list.vertices(), [colour](const draw::UiVertex& vertex) { return vertex.color == colour; });
                      };
                      checks.expect(has(0x9E, 0xA8, 0xB3), "the mark is Neutral");
                      checks.expect(!has(0xD1, 0xD6, 0xDB), "and not TopbarBackground");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register anUnboundFieldIsAFace{
    "A state mark on a readout with nothing bound is judged against the opaque field it draws",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-unbound-field-is-a-face")
            .Given("a ScoreDigits readout with no reading offered, which draws an opaque field in that token", [] {})
            .When("it is drawn as Invalid", [] {})
            .Then("the mark is TopbarBackground, which clears the field, not Neutral, which clears only the ground",
                  [] {
                      mdux::spec::Checks              checks;
                      static constexpr ms::NumericDisplaySpec score{.requirement = "REQ-1", .templateId = "T", .source = "spo2", .colorToken = "Theme.Colors.ScoreDigits"};
                      static constexpr std::array             alone{ms::CompiledNode{.id = "num", .bounds = {4, 30, 40, 20}, .payload = score}};
                      ms::ScreenPackage                       bare = screen;
                      bare.nodes                                   = alone;
                      const std::array slots{qualitySlot("num", ms::DataQuality::Invalid)};
                      const auto       states = ms::StateBinding::create(bare, slots);
                      Assertions::require(states.has_value(), "the slot binds");

                      static Frame frame;
                      auto         created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      draw::DrawList list     = std::move(*created);
                      const auto     rendered = ms::render(bare, list, {}, {}, {}, {}, {}, {}, {}, {}, *states);
                      Assertions::require(rendered.has_value(), "the frame draws");

                      const auto has = [&list](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
                          const std::uint32_t colour = draw::packColor(mdux::core::ColorRgba8{.r = r, .g = g, .b = b, .a = 255});
                          return std::ranges::any_of(list.vertices(), [colour](const draw::UiVertex& vertex) { return vertex.color == colour; });
                      };
                      checks.expect(has(0xD1, 0xD6, 0xDB), "the mark is TopbarBackground");
                      checks.expect(!has(0x9E, 0xA8, 0xB3), "and not Neutral");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register everyInteractionStateIsDrawnAndDistinct{
    "Every interaction state is drawn on every control, and no two look alike",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-interaction-every-member-distinct")
            .Given("a screen of a Button, a CriticalButton and a TextInput", [] {})
            .When("each is offered each member of the closed interaction set in turn", [] {})
            .Then("Enabled adds nothing, every other member adds marks, and the six frames differ pairwise",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         baseline = record(ms::StateBinding{});
                      Assertions::require(baseline.has_value(), "the unbound frame draws");

                      for (const std::string_view id : interactiveIds) {
                          std::vector<Recorded> frames;
                          for (const ms::InteractionState state : everyInteractionState) {
                              frames.push_back(drawn(interactionSlot(id, state)));
                          }
                          checks.expect(frames[0].bytes == baseline->bytes, std::format("{}: Enabled draws exactly what an unbound frame draws", id));
                          checks.expect(frames[0].stats.decorated == 0, std::format("{}: Enabled decorates nothing", id));
                          for (std::size_t index = 1; index < frames.size(); ++index) {
                              checks.expect(frames[index].stats.rects > baseline->stats.rects,
                                            std::format("{}: the marks are counted in FrameStats::rects", id));
                              checks.expect(frames[index].stats.rects - baseline->stats.rects == (index == 2 ? 1U : 2U),
                                            std::format("{}: {} records one primitive per mark it is made of", id, ms::name(everyInteractionState[index])));
                          }
                          for (std::size_t first = 0; first < frames.size(); ++first) {
                              if (first > 0) {
                                  checks.expect(frames[first].stats.decorated == 1 && frames[first].vertexCount > baseline->vertexCount,
                                                std::format("{}: {} adds marks", id, ms::name(everyInteractionState[first])));
                              }
                              for (std::size_t second = first + 1; second < frames.size(); ++second) {
                                  checks.expect(frames[first].bytes != frames[second].bytes,
                                                std::format("{}: {} and {} must not look alike",
                                                            id,
                                                            ms::name(everyInteractionState[first]),
                                                            ms::name(everyInteractionState[second])));
                              }
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register everyQualityIsDrawnAndDistinct{
    "Every data quality is drawn on every bound value, and none can pass for a live reading",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-quality-every-member-distinct")
            .Given("a screen of a NumericDisplay, a Clock, a StatusIndicator, a SignalTrace and a VulkanViewport", [] {})
            .When("each is offered each member of the closed data-quality set in turn", [] {})
            .Then("Valid adds nothing, every other member adds marks, and the four frames differ pairwise",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         baseline = record(ms::StateBinding{});
                      Assertions::require(baseline.has_value(), "the unbound frame draws");

                      for (const std::string_view id : boundIds) {
                          std::vector<Recorded> frames;
                          for (const ms::DataQuality quality : everyQuality) {
                              frames.push_back(drawn(qualitySlot(id, quality)));
                          }
                          checks.expect(frames[0].bytes == baseline->bytes, std::format("{}: Valid draws exactly what an unbound frame draws", id));
                          for (std::size_t first = 1; first < frames.size(); ++first) {
                              checks.expect(frames[first].stats.decorated == 1 && frames[first].vertexCount > baseline->vertexCount,
                                            std::format("{}: {} adds marks, so it cannot be read as live", id, ms::name(everyQuality[first])));
                          }
                          for (std::size_t first = 0; first < frames.size(); ++first) {
                              for (std::size_t second = first + 1; second < frames.size(); ++second) {
                                  checks.expect(
                                      frames[first].bytes != frames[second].bytes,
                                      std::format("{}: {} and {} must not look alike", id, ms::name(everyQuality[first]), ms::name(everyQuality[second])));
                              }
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aStateOutsideTheClosedSetIsRefused{
    "A state outside a closed set is refused at create() and again at render(), never clamped or wrapped",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-outside-the-closed-set-is-refused")
            .Given("slots whose raw values are one past each closed set, and far past it", [] {})
            .When("they are offered to create(), and then written into a binding's storage after it was made", [] {})
            .Then("each is UnknownInteractionState or UnknownDataQuality, and the frame records nothing",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::uint8_t raw : {static_cast<std::uint8_t>(ms::interactionStateCount), std::uint8_t{7}, std::uint8_t{255}}) {
                          const std::array slots{
                              ms::StateSlot{.nodeId = "btn", .interaction = raw}
                          };
                          checks.expect(refusalOf(slots) == ms::ScreenError::UnknownInteractionState, std::format("interaction {} is refused", raw));
                      }
                      for (const std::uint8_t raw : {static_cast<std::uint8_t>(ms::dataQualityCount), std::uint8_t{9}, std::uint8_t{255}}) {
                          const std::array slots{
                              ms::StateSlot{.nodeId = "num", .quality = raw}
                          };
                          checks.expect(refusalOf(slots) == ms::ScreenError::UnknownDataQuality, std::format("quality {} is refused", raw));
                      }
                      checks.expect(!refusalOf(std::array{interactionSlot("btn", ms::InteractionState::Invalid)}).has_value(),
                                    "the last member of each set is accepted");
                      checks.expect(!refusalOf(std::array{qualitySlot("num", ms::DataQuality::OutOfRange)}).has_value(), "the last quality is accepted");

                      // A slot the producer rewrites between frames is proved again before anything is drawn.
                      std::array slots{interactionSlot("btn", ms::InteractionState::Pressed)};
                      const auto made = ms::StateBinding::create(screen, slots);
                      Assertions::require(made.has_value(), "a valid binding");
                      slots[0].interaction = 200;
                      static Frame frame;
                      auto         created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      draw::DrawList list     = std::move(*created);
                      const auto     rendered = ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, *made);
                      checks.expect(!rendered.has_value() && rendered.error() == ms::ScreenError::UnknownInteractionState,
                                    "render() refuses the rewritten state");
                      checks.expect(list.vertices().empty(), "a refused frame leaves the list as it found it");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aStateIsOfferedOnlyToNodesThatShowIt{
    "A state is offered only to a node that can show it, once, and a slot cannot be retargeted",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-applicability-and-targets")
            .Given("slots naming the wrong kind of node, no node, a repeated node, and a node renamed after binding", [] {})
            .When("they are offered", [] {})
            .Then("each is refused by its own error",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(refusalOf(std::array{qualitySlot("btn", ms::DataQuality::Stale)}) == ms::ScreenError::StateNotApplicable,
                                    "a data quality on a control is not applicable");
                      checks.expect(refusalOf(std::array{interactionSlot("num", ms::InteractionState::Disabled)}) == ms::ScreenError::StateNotApplicable,
                                    "an interaction state on a reading is not applicable");
                      checks.expect(refusalOf(std::array{interactionSlot("nowhere", ms::InteractionState::Disabled)}) == ms::ScreenError::UnknownStateNode,
                                    "an unknown node is refused");
                      checks.expect(refusalOf(std::array{interactionSlot("back", ms::InteractionState::Disabled)}) == ms::ScreenError::StateNotApplicable,
                                    "a panel shows no state");
                      checks.expect(refusalOf(std::array{ms::StateSlot{.nodeId = "back"}}) == ms::ScreenError::UnknownStateNode,
                                    "a node of a kind that has no state is refused even with the default state");
                      checks.expect(
                          refusalOf(std::array{interactionSlot("btn", ms::InteractionState::Focused), interactionSlot("btn", ms::InteractionState::Pressed)})
                              == ms::ScreenError::DuplicateState,
                          "two slots for one node are refused");

                      std::array slots{interactionSlot("btn", ms::InteractionState::Pressed)};
                      const auto made = ms::StateBinding::create(screen, slots);
                      Assertions::require(made.has_value(), "a valid binding");
                      slots[0].nodeId = "crit";
                      static Frame frame;
                      auto         created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      draw::DrawList list     = std::move(*created);
                      const auto     rendered = ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, *made);
                      checks.expect(!rendered.has_value() && rendered.error() == ms::ScreenError::SlotRetargeted,
                                    "a slot moved to another control is SlotRetargeted");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aStateThatCannotBeDrawnRefusesTheFrame{
    "A state that does not fit its node, or its budget, refuses the whole frame",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-refuses-rather-than-truncates")
            .Given("a node one pixel square, and a list too small for the marks", [] {})
            .When("a state is drawn on each", [] {})
            .Then("the frame is StateNodeTooSmall or BudgetExhausted and nothing is left recorded",
                  [] {
                      mdux::spec::Checks checks;
                      static Frame       frame;

                      const std::array tinySlots{interactionSlot("tiny", ms::InteractionState::Disabled)};
                      const auto       tiny = ms::StateBinding::create(screen, tinySlots);
                      Assertions::require(tiny.has_value(), "binds");
                      auto created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      draw::DrawList list     = std::move(*created);
                      const auto     rendered = ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, *tiny);
                      checks.expect(!rendered.has_value() && rendered.error() == ms::ScreenError::StateNodeTooSmall, "a one-pixel node cannot show a state");
                      checks.expect(list.vertices().empty(), "nothing is left recorded");

                      // Eleven pixels leave no room for the heavy band on both sides and content between.
                      const std::array narrowSlots{interactionSlot("narrow", ms::InteractionState::Focused)};
                      const auto       narrow = ms::StateBinding::create(screen, narrowSlots);
                      Assertions::require(narrow.has_value(), "binds");
                      auto third = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(third.has_value(), "scratch");
                      draw::DrawList thin       = std::move(*third);
                      const auto     thinResult = ms::render(screen, thin, {}, {}, {}, {}, {}, {}, {}, {}, *narrow);
                      checks.expect(!thinResult.has_value() && thinResult.error() == ms::ScreenError::StateNodeTooSmall,
                                    "a node too narrow to keep its content visible under the marks is refused");

                      // The screen's own declared budget bounds the frame even in a roomier list.
                      ms::ScreenPackage snug = screen;
                      const auto        base = record(ms::StateBinding{});
                      Assertions::require(base.has_value(), "baseline");
                      snug.budget = draw::DrawBudget{.maxVertices = static_cast<std::uint32_t>(base->vertexCount),
                                                     .maxIndices  = static_cast<std::uint32_t>(base->vertexCount / 4 * 6),
                                                     .maxCommands = 64};
                      const std::array slots{interactionSlot("btn", ms::InteractionState::Disabled)};
                      const auto       binding = ms::StateBinding::create(snug, slots);
                      Assertions::require(binding.has_value(), "binds");
                      auto second = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(second.has_value(), "scratch");
                      draw::DrawList other   = std::move(*second);
                      const auto     refused = ms::render(snug, other, {}, {}, {}, {}, {}, {}, {}, {}, *binding);
                      checks.expect(!refused.has_value() && refused.error() == ms::ScreenError::BudgetExhausted,
                                    "marks past the declared budget refuse the frame");
                      checks.expect(other.vertices().empty(), "and leave nothing recorded");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aStateKeepsItsNodesPlaceInTheStack{
    "A node's marks are drawn at its place in the stacking order, and stay inside the node",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-keeps-stacking-and-bounds")
            .Given("two overlapping buttons, the lower one disabled", [] {})
            .When("the frame is drawn", [] {})
            .Then("the higher button's face is still the last thing recorded, and every mark lies inside its node",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         baseline = record(ms::StateBinding{});
                      const auto         lowered  = drawn(interactionSlot("low", ms::InteractionState::Disabled));
                      Assertions::require(baseline.has_value(), "baseline");
                      constexpr std::size_t faceBytes = 4 * sizeof(draw::UiVertex);
                      checks.expect(lowered.bytes.size() > baseline->bytes.size(), "the marks were drawn");
                      checks.expect(std::ranges::equal(std::span{lowered.bytes}.last(faceBytes), std::span{baseline->bytes}.last(faceBytes)),
                                    "the higher node's face comes after the lower node's marks, as the stacking order says");

                      // The vertices a state adds are the ones between the node's own face and what follows; each
                      // must lie inside the node it qualifies, strokes included.
                      static Frame frame;
                      const auto   vertices = [&](const ms::StateBinding& binding) {
                          auto created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                          Assertions::require(created.has_value(), "scratch");
                          draw::DrawList list = std::move(*created);
                          Assertions::require(ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, binding).has_value(), "frame");
                          return std::vector<draw::UiVertex>(list.vertices().begin(), list.vertices().end());
                      };
                      const auto plain = vertices(ms::StateBinding{});
                      for (const auto& slot : {interactionSlot("btn", ms::InteractionState::Disabled), qualitySlot("num", ms::DataQuality::Invalid)}) {
                          const std::array slots{slot};
                          const auto       binding = ms::StateBinding::create(screen, slots);
                          Assertions::require(binding.has_value(), "binds");
                          const auto  marked = vertices(*binding);
                          std::size_t first  = 0;
                          while (first < plain.size() && plain[first] == marked[first]) {
                              ++first;
                          }
                          const std::size_t       added = marked.size() - plain.size();
                          const ms::CompiledNode* node  = screen.find(slot.nodeId);
                          const float             left = static_cast<float>(node->bounds.x), top = static_cast<float>(node->bounds.y);
                          const float             right = left + static_cast<float>(node->bounds.width), bottom = top + static_cast<float>(node->bounds.height);
                          std::size_t             outside = 0;
                          for (std::size_t index = first; index < first + added; ++index) {
                              const draw::UiVertex& vertex = marked[index];
                              outside += (vertex.x < left - 0.001F || vertex.x > right + 0.001F || vertex.y < top - 0.001F || vertex.y > bottom + 0.001F) ? 1U
                                                                                                                                                          : 0U;
                          }
                          checks.expect(added > 0 && outside == 0, std::format("{}: {} added vertices, {} outside the node", slot.nodeId, added, outside));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aMarkNeverVanishesIntoItsOwnFace{
    "A state's marks stand clear of the face they qualify, even when the face is the state's own colour",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-marks-contrast-with-the-face")
            .Given("a button whose face is the primary-action colour and a critical button whose face is the fault colour", [] {})
            .When("each is offered every non-default interaction state", [] {})
            .Then("some opaque mark differs from the face in luminance by a clearly visible amount",
                  [] {
                      mdux::spec::Checks checks;
                      static Frame       frame;
                      const auto         vertices = [&](const ms::StateBinding& binding) {
                          auto created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                          Assertions::require(created.has_value(), "scratch");
                          draw::DrawList list = std::move(*created);
                          Assertions::require(ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, binding).has_value(), "frame");
                          return std::vector<draw::UiVertex>(list.vertices().begin(), list.vertices().end());
                      };
                      const auto luma = [](std::uint32_t packed) {
                          const auto channel = [&](int shift) {
                              return static_cast<float>((packed >> shift) & 0xFFU) / 255.0F;
                          };
                          return 0.2126F * channel(0) + 0.7152F * channel(8) + 0.0722F * channel(16);
                      };
                      const auto plain = vertices(ms::StateBinding{});
                      for (const std::string_view id : {std::string_view{"btn"}, std::string_view{"crit"}}) {
                          // The face is the node's first recorded rectangle, so its colour is the first vertex whose
                          // position is the node's corner.
                          const ms::CompiledNode* node = screen.find(id);
                          float                   face = 0.0F;
                          for (const draw::UiVertex& vertex : plain) {
                              if (vertex.x == static_cast<float>(node->bounds.x) && vertex.y == static_cast<float>(node->bounds.y)) {
                                  face = luma(vertex.color);
                                  break;
                              }
                          }
                          for (const ms::InteractionState state : everyInteractionState) {
                              if (state == ms::InteractionState::Enabled) {
                                  continue;
                              }
                              const std::array slots{interactionSlot(id, state)};
                              const auto       binding = ms::StateBinding::create(screen, slots);
                              Assertions::require(binding.has_value(), "binds");
                              const auto marked = vertices(*binding);
                              float      widest = 0.0F;
                              for (std::size_t index = plain.size() > 0 ? 0 : 0; index < marked.size(); ++index) {
                                  const draw::UiVertex& vertex = marked[index];
                                  if ((vertex.color >> 24) == 0xFFU && vertex.x >= static_cast<float>(node->bounds.x)
                                      && vertex.x <= static_cast<float>(node->bounds.x + node->bounds.width) && vertex.y >= static_cast<float>(node->bounds.y)
                                      && vertex.y <= static_cast<float>(node->bounds.y + node->bounds.height)) {
                                      widest = std::max(widest, std::abs(luma(vertex.color) - face));
                                  }
                              }
                              checks.expect(widest >= 0.2F,
                                            std::format("{} {}: strongest opaque mark differs from the face by {:.2f}", id, ms::name(state), widest));
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aMarkOnAFacelessNodeContrastsWithThePanelBehindIt{
    "A mark on a node with no face of its own contrasts with the panel it sits on",
    "evidence-unit",
    [] {
        return speclab::Test("medui-state-marks-contrast-with-the-backing-panel")
            .Given("a clock over a panel in the fault colour", [] {})
            .When("the clock's data is Invalid, which prefers a fault-coloured cross", [] {})
            .Then("the cross is drawn in another token, so it does not vanish into the panel",
                  [] {
                      mdux::spec::Checks                        checks;
                      constexpr ms::PanelSpec                   faultPanel{.colorToken = "Theme.Colors.Fault"};
                      constexpr std::array<ms::CompiledNode, 2> faceless{
                          ms::CompiledNode{ .id = "back",  .bounds = {0, 0, 100, 60}, .payload = faultPanel},
                          ms::CompiledNode{.id = "clock", .bounds = {10, 10, 40, 20},  .payload = clockSpec}
                      };
                      const ms::ScreenPackage over{.id                    = "faceless",
                                                   .schemaVersion         = mdux::evidence::kSchemaVersion,
                                                   .surfaceWidth          = 100,
                                                   .surfaceHeight         = 60,
                                                   .approvedTextPackages  = {},
                                                   .approvedImagePackages = {},
                                                   .nodes                 = faceless,
                                                   .budget                = budget};
                      const std::array        slots{qualitySlot("clock", ms::DataQuality::Invalid)};
                      const auto              binding = ms::StateBinding::create(over, slots);
                      Assertions::require(binding.has_value(), "binds");
                      static Frame frame;
                      auto         created = draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      draw::DrawList list = std::move(*created);
                      Assertions::require(ms::render(over, list, {}, {}, {}, {}, {}, {}, {}, {}, *binding).has_value(), "frame");
                      const std::uint32_t panelColour = list.vertices().front().color;
                      std::size_t         invisible   = 0;
                      for (const draw::UiVertex& vertex : list.vertices().subspan(4)) {
                          invisible += vertex.color == panelColour ? 1U : 0U;
                      }
                      checks.expect(invisible == 0, std::format("{} mark vertices are the panel's own colour", invisible));
                      checks.raise();
                  })
            .Execute();
    }};
