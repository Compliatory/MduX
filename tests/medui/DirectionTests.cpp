// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the right-to-left arrangement of a compiled screen and the never-mirror rule (#499).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-056 Right-to-left layout as a second compiled arrangement
// LLM: A mirrored slot is the surface reflection of the left-to-right one; what is inside it mirrors only where
//      mirrorsContent() says so. A waveform drawn the other way round is the failure these scenarios exist for.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.generated.screen_every_component;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.trace;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr std::int32_t           surface = 400;
constexpr mdux::draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 32};

constexpr std::array<std::string_view, 3> segments{"STR-A", "STR-B", "STR-C"};

constexpr ms::CriticalButtonSpec halt{.requirement = "REQ-DIR-001",
                                      .labelKey    = "STR-A",
                                      .colorToken  = "Theme.Colors.Fault",
                                      .onPress     = ms::SystemEvent::TriggerHalt};
constexpr ms::ChoiceSpec         view{.kind        = ms::ChoiceKind::SegmentedControl,
                                      .requirement = "REQ-DIR-002",
                                      .source      = "VIEW",
                                      .colorToken  = "Theme.Colors.Title",
                                      .keys        = segments};
constexpr ms::SignalTraceSpec    wave{.streamSource = "ECG", .colorToken = "Theme.Colors.Title"};

constexpr std::array<ms::CompiledNode, 3> forward{
    ms::CompiledNode{.id = "halt", .bounds = {10, 10, 100, 40},    .payload = halt},
    ms::CompiledNode{.id = "view", .bounds = {10, 60, 300, 40},    .payload = view},
    ms::CompiledNode{.id = "wave", .bounds = {10, 110, 200, 60},   .payload = wave}
};
constexpr std::array<ms::CompiledNode, 3> backward{
    ms::CompiledNode{.id = "halt", .bounds = {290, 10, 100, 40},   .payload = halt,  .mirrored = true},
    ms::CompiledNode{.id = "view", .bounds = {90, 60, 300, 40},    .payload = view,  .mirrored = true},
    ms::CompiledNode{.id = "wave", .bounds = {190, 110, 200, 60},  .payload = wave}
};

constexpr std::array approvals{
    ms::TextPackageApproval{.locale = "en-US", .packageId = "direction-text", .packageSha256 = {1}}
};

constexpr ms::ScreenPackage screen{.id                   = "direction",
                                   .schemaVersion        = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth         = surface,
                                   .surfaceHeight        = 200,
                                   .approvedTextPackages = approvals,
                                   .nodes                = forward,
                                   .budget               = budget,
                                   .mirroredNodes        = backward};

static_assert(screen.validate().has_value());
static_assert(screen.variant(ms::LayoutDirection::RightToLeft)->validate().has_value());

/// One frame with the waveform bound, and what it recorded.
struct Frame {
    std::vector<draw::UiVertex>    vertices = std::vector<draw::UiVertex>(budget.maxVertices);
    std::vector<draw::Index>       indices  = std::vector<draw::Index>(budget.maxIndices);
    std::vector<draw::DrawCommand> commands = std::vector<draw::DrawCommand>(budget.maxCommands);
    std::size_t                    used{0};
    std::optional<ms::FrameStats>  stats;

    explicit Frame(const ms::ScreenPackage& drawn) {
        static constexpr std::array<float, 8>   samples{0.0F, 0.1F, 0.9F, 0.2F, 0.4F, 0.3F, 0.8F, 1.0F};
        static const ms::SampleRing             ring{.storage = samples, .oldest = 0, .count = samples.size()};
        static const std::array                 slots{ms::SignalSlot{.streamSource = "ECG", .ring = &ring, .style = {}}};
        auto       list   = draw::DrawList::create(vertices, indices, commands, budget);
        const auto bound  = ms::SignalBinding::create(drawn, slots);
        if (!list.has_value() || !bound.has_value()) {
            return;
        }
        if (const auto recorded = ms::render(drawn, *list, {}, {}, *bound); recorded.has_value()) {
            stats = *recorded;
            used  = list->vertices().size();
        }
    }
};

const mdux::spec::Register theVariantIsTheReflection{
    "The right-to-left variant of a compiled screen is its surface reflection and mirrors only the closed set",
    "evidence-unit",
    [] {
        return speclab::Test("medui-direction-variant")
            .Given("the generated screen carrying every component", [] {})
            .When("its right-to-left variant is taken", [] {})
            .Then("each slot is reflected, each mirrored flag follows the rule, and the way back is the original",
                  [] {
                      namespace generated = mdux::medui::generated::screen_every_component;
                      mdux::spec::Checks checks;
                      const ms::ScreenPackage& compiled = generated::screen;
                      const auto               rtl      = compiled.variant(ms::LayoutDirection::RightToLeft);
                      checks.expect(rtl.has_value() && rtl->validate().has_value(), "the variant exists and validates");
                      if (!rtl.has_value()) {
                          checks.raise();
                          return;
                      }
                      checks.expect(rtl->nodes.size() == compiled.nodes.size(), "one slot per node");
                      for (std::size_t index = 0; index < compiled.nodes.size(); ++index) {
                          const ms::CompiledNode& before = compiled.nodes[index];
                          const ms::CompiledNode& after  = rtl->nodes[index];
                          checks.expect(after.id == before.id && after.bounds == ms::reflectedAcross(before.bounds, compiled.surfaceWidth),
                                        std::format("{} is reflected", before.id));
                          checks.expect(after.mirrored == ms::mirrorsContent(after.payload) && !before.mirrored,
                                        std::format("{} mirrors by the rule", before.id));
                      }
                      const auto again = rtl->variant(ms::LayoutDirection::LeftToRight);
                      checks.expect(again.has_value() && again->nodes.data() == compiled.nodes.data(), "the way back is the compiled order");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theNeverMirrorListIsClosed{
    "Waveforms, readings, images and ranges never mirror, and an icon only when its symbol is directional",
    "evidence-unit",
    [] {
        return speclab::Test("medui-direction-never-mirror")
            .Given("payloads on each side of the rule", [] {})
            .When("the rule is asked", [] {})
            .Then("it answers from the closed list",
                  [] {
                      mdux::spec::Checks checks;
                      for (const ms::NodePayload& kept : std::initializer_list<ms::NodePayload>{ms::SignalTraceSpec{},
                                                                                                ms::NumericDisplaySpec{},
                                                                                                ms::ClockSpec{},
                                                                                                ms::ImageSpec{},
                                                                                                ms::VulkanViewportSpec{},
                                                                                                ms::RangeSpec{},
                                                                                                ms::ChartSpec{},
                                                                                                ms::TextInputSpec{},
                                                                                                ms::IconSpec{}}) {
                          checks.expect(!ms::mirrorsContent(kept), std::format("alternative {} keeps its orientation", kept.index()));
                      }
                      for (const ms::NodePayload& turned : std::initializer_list<ms::NodePayload>{ms::PanelSpec{},
                                                                                                  ms::LabelSpec{},
                                                                                                  ms::ButtonSpec{},
                                                                                                  ms::ChoiceSpec{},
                                                                                                  ms::TableSpec{},
                                                                                                  ms::IconSpec{.directional = true}}) {
                          checks.expect(ms::mirrorsContent(turned), std::format("alternative {} mirrors", turned.index()));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register anInconsistentPairIsRefused{
    "A screen whose two arrangements disagree is refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-direction-refusals")
            .Given("a moved slot, a wrong mirrored flag, a missing slot and a wrong declared direction", [] {})
            .When("each screen is validated", [] {})
            .Then("each is refused as inconsistent",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&checks](ms::ScreenPackage changed, std::string_view what) {
                          const auto verdict = changed.validate();
                          checks.expect(!verdict.has_value() && verdict.error() == ms::SchemaError::MirroredLayoutInconsistent,
                                        std::format("{} is refused", what));
                      };
                      auto moved          = backward;
                      moved[0].bounds.x  -= 1;
                      auto flagged        = backward;
                      flagged[2].mirrored = true;
                      ms::ScreenPackage changed = screen;
                      changed.mirroredNodes     = moved;
                      refused(changed, "a slot one pixel off its reflection");
                      changed.mirroredNodes = flagged;
                      refused(changed, "a mirrored waveform");
                      changed.mirroredNodes = std::span{backward}.first(2);
                      refused(changed, "a missing slot");
                      changed           = screen;
                      changed.direction = ms::LayoutDirection::RightToLeft;
                      refused(changed, "the compiled order declared right-to-left");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aPressResolvesToTheSameControl{
    "A press resolves to the same control and part in both directions",
    "evidence-unit",
    [] {
        return speclab::Test("medui-direction-press")
            .Given("the same parts of the same controls in both arrangements", [] {})
            .When("each is pressed at its centre", [] {})
            .Then("the node and the option agree",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         rtl = *screen.variant(ms::LayoutDirection::RightToLeft);
                      for (std::size_t node = 0; node < 2; ++node) {
                          for (std::size_t part = 0; part < std::max<std::size_t>(ms::controlParts(forward[node].payload), 1U); ++part) {
                              for (const ms::ScreenPackage* arranged : std::initializer_list<const ms::ScreenPackage*>{&screen, &rtl}) {
                                  const ms::NodeRect area    = ms::controlPressArea(arranged->nodes[node], part);
                                  const auto         pressed =
                                      ms::resolvePress(*arranged, area.x + area.width / 2, area.y + area.height / 2, ms::LockBinding::unbound(*arranged));
                                  checks.expect(pressed.has_value() && pressed->has_value() && (*pressed)->nodeId == forward[node].id
                                                    && (*pressed)->option == part,
                                                std::format("{} part {} resolves to itself", forward[node].id, part));
                              }
                          }
                      }
                      // Segment 0 is the left one left-to-right and the right one mirrored.
                      checks.expect(ms::controlPart(rtl.nodes[1], 0).x > ms::controlPart(rtl.nodes[1], 2).x, "the order mirrored");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theFrameCostsTheSameAndTheWaveformKeepsItsOrientation{
    "Both arrangements record the same primitives, and the waveform is only translated",
    "evidence-unit",
    [] {
        return speclab::Test("medui-direction-frame")
            .Given("one bound waveform on both arrangements", [] {})
            .When("a frame of each is recorded", [] {})
            .Then("the counts are equal and the waveform's vertices differ by its slot's shift alone",
                  [] {
                      mdux::spec::Checks checks;
                      const Frame        ltr{screen};
                      const Frame        rtl{*screen.variant(ms::LayoutDirection::RightToLeft)};
                      checks.expect(ltr.stats.has_value() && rtl.stats.has_value(), "both frames are recorded");
                      checks.expect(ltr.used == rtl.used && ltr.used != 0, "one budget bounds both");
                      if (ltr.stats.has_value() && rtl.stats.has_value()) {
                          checks.expect(ltr.stats->rects == rtl.stats->rects && ltr.stats->traces == 1 && rtl.stats->traces == 1,
                                        "the same primitives");
                      }
                      // The waveform is the last node drawn: its vertices are those at or below its top edge.
                      std::size_t compared = 0;
                      for (std::size_t index = 0; index < std::min(ltr.used, rtl.used); ++index) {
                          if (static_cast<std::int32_t>(ltr.vertices[index].y) < forward[2].bounds.y) {
                              continue;
                          }
                          ++compared;
                          checks.expect(static_cast<std::int32_t>(rtl.vertices[index].x) - static_cast<std::int32_t>(ltr.vertices[index].x) == 180
                                            && rtl.vertices[index].y == ltr.vertices[index].y,
                                        std::format("waveform vertex {} is translated", index));
                      }
                      checks.expect(compared > 8, "the waveform was compared");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
