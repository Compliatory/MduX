// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `ParameterTile` (#538): the binding's refusals and what each bound part
//       draws.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-064 Parameter tile, ADR-062 Alarm presentation
// LLM: A hand-built node over the committed tile-panel text.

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

constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id      = "pressure",
                                                                 .bounds  = {.x = 0, .y = 0, .width = 480, .height = 96},
                                                                 .payload = ms::ParameterTileSpec{.requirement  = "REQ-1",
                                                                                                  .labelKey     = "STR-TP-PRESSURE",
                                                                                                  .templateId   = "P",
                                                                                                  .source       = "a",
                                                                                                  .limitsSource = "a.limits",
                                                                                                  .colorToken   = "Theme.Colors.Title",
                                                                                                  .unit         = "mmHg",
                                                                                                  .pattern      = "### mmHg"}}};

constexpr mdux::draw::DrawBudget budget{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 32};

[[nodiscard]] std::string read(std::string_view relative) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

struct Words {
    std::string                            canonical{read("generated/text/tile-panel-en-us/package.json")};
    std::string                            sidecar{read("generated/text/tile-panel-en-us/runs.bin")};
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
    return {.id                   = "tiles",
            .schemaVersion        = mdux::evidence::kSchemaVersion,
            .surfaceWidth         = 480,
            .surfaceHeight        = 100,
            .approvedTextPackages = words().approvals,
            .nodes                = nodes,
            .budget               = budget};
}

struct Drawn {
    std::size_t                   vertices{0};
    bool                          ok{false};
    std::optional<ms::ScreenError> error{};
};

/// One frame of `slot` (none when null), with the committed words or without any text.
[[nodiscard]] Drawn draw(const ms::ParameterSlot* slot, bool worded = true) {
    std::vector<mdux::draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, budget);
    const auto                           held = screen();
    const auto text = ms::TextBinding::create(held, words().font, words().text, std::as_bytes(std::span{words().canonical.data(), words().canonical.size()}),
                                              std::as_bytes(std::span{words().sidecar.data(), words().sidecar.size()}));
    const auto bound = ms::ParameterBinding::create(held, slot != nullptr ? std::span<const ms::ParameterSlot>{slot, 1} : std::span<const ms::ParameterSlot>{});
    if (!list.has_value() || !text.has_value()) {
        return {};
    }
    if (!bound.has_value()) {
        return {.error = bound.error()};
    }
    const auto stats = ms::render(held, *list, mdux::spec::localeOf(held, worded ? *text : ms::TextBinding{}), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound);
    if (!stats.has_value()) {
        return {.error = stats.error()};
    }
    return {.vertices = list->vertices().size(), .ok = true};
}

constexpr ms::ParameterSlot full{.nodeId = "pressure", .rendering = "### mmHg", .value = 128, .low = 90, .high = 140};

const mdux::spec::Register refusals{
    "A parameter off its template, with inverted limits, another unit or an unknown alarm state is refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-parameter-tile-binding")
            .Given("one tile and its template", [] {})
            .When("values are bound", [] {})
            .Then("each is refused rather than saturated, reordered or drawn without words",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [](ms::ParameterSlot slot, ms::ScreenError expected) { return draw(&slot).error == expected; };
                      auto               wide    = full;
                      wide.value                 = 1000;
                      checks.expect(refused(wide, ms::ScreenError::ParameterValueOffTemplate), "a value past the template");
                      auto below = full;
                      below.low  = -1;
                      checks.expect(refused(below, ms::ScreenError::ParameterValueOffTemplate), "a negative limit");
                      auto crossed = full;
                      crossed.low  = 141;
                      checks.expect(refused(crossed, ms::ScreenError::ParameterLimitsInverted), "low above high");
                      auto other      = full;
                      other.rendering = "### %";
                      checks.expect(refused(other, ms::ScreenError::ReadingUnitMismatch), "another unit");
                      auto scaled      = full;
                      scaled.rendering = "##.# mmHg";
                      checks.expect(refused(scaled, ms::ScreenError::ParameterRenderingMismatch), "the same unit at another scale");
                      auto unset  = full;
                      unset.alarm = ms::AlarmPriority::Unspecified;
                      checks.expect(refused(unset, ms::ScreenError::ParameterAlarmOutOfRange), "an unset alarm priority");
                      auto stray   = full;
                      stray.nodeId = "nowhere";
                      checks.expect(refused(stray, ms::ScreenError::UnknownParameterNode), "an unknown node");
                      auto alarmed  = full;
                      alarmed.alarm = ms::AlarmPriority::High;
                      checks.expect(draw(&alarmed, false).error == ms::ScreenError::ParameterTextUnbound, "an alarm without words");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawing{
    "A tile draws what is bound and only that",
    "evidence-unit",
    [] {
        return speclab::Test("medui-parameter-tile-draw")
            .Given("one tile", [] {})
            .When("it is drawn with more and less of its parameter", [] {})
            .Then("each part adds to the frame and an absent one draws nothing",
                  [] {
                      mdux::spec::Checks checks;
                      const ms::ParameterSlot bare{.nodeId = "pressure", .rendering = "### mmHg"};
                      auto                    valued = bare;
                      valued.value                   = 128;
                      auto alarmed                   = full;
                      alarmed.alarm                  = ms::AlarmPriority::Medium;
                      const auto none                = draw(nullptr);
                      const auto empty               = draw(&bare);
                      const auto one                 = draw(&valued);
                      const auto all                 = draw(&full);
                      const auto inAlarm             = draw(&alarmed);
                      checks.expect(none.ok && none.vertices == 0, "an unbound tile draws nothing");
                      checks.expect(empty.ok && empty.vertices > 0, "a bound tile without values still names its parameter");
                      checks.expect(one.vertices > empty.vertices, "the value adds to it");
                      checks.expect(all.vertices > one.vertices, "the limits add to it");
                      checks.expect(inAlarm.vertices > all.vertices, "the alarm adds to it");
                      checks.expect(draw(&full, false).ok && draw(&full, false).vertices == 0, "without words nothing of a quiet tile is drawn");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
