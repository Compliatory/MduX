// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/verify_ui
// Role: BDD scenarios for the indicator check of mdux-verify-ui (#490, VUI015): a faithful frame agrees, and
//       a wrong fill or a missing zone band does not.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-045 Scalar indicators and zone bands
// LLM: The frame here is painted from the draw list's own axis-aligned quads, so it needs no device. The
//      negative cases are the point: a check that accepts every frame passes the positive one too.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.verify.driver;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace mv = mdux::verify;
namespace ms = mdux::medui;
namespace vu = mdux::tools::verify;
using mdux::core::ColorRgba8;
using speclab::core::Assertions;

constexpr std::array<ms::ScaleZone, 1> band{ms::ScaleZone{.low = 80, .high = 100, .colorToken = "Theme.Colors.Fault"}};

constexpr std::array<ms::CompiledNode, 1> nodes{
    ms::CompiledNode{.id      = "level",
                     .bounds  = {0, 0, 108, 28},
                     .payload = ms::ScalarSpec{.kind        = ms::ScalarKind::Bar,
                                               .source      = "s",
                                               .colorToken  = "Theme.Colors.Title",
                                               .orientation = ms::Orientation::Horizontal,
                                               .maximum     = 100,
                                               .zones       = band}}
};

constexpr mdux::draw::DrawBudget budget{.maxVertices = 256, .maxIndices = 384, .maxCommands = 8};

/// The frame of the bar showing `value`: every quad the runtime records, painted over the ground.
[[nodiscard]] std::vector<ColorRgba8> painted(std::int64_t value) {
    const ms::ScreenPackage screen{.id = "bar", .surfaceWidth = 108, .surfaceHeight = 28, .nodes = nodes, .budget = budget};
    std::vector<mdux::draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, budget);
    const std::array                     slots{ms::ScalarSlot{"level", value}};
    const auto                           bound = ms::ScalarBinding::create(screen, slots);
    Assertions::require(list.has_value() && bound.has_value()
                            && ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound).has_value(),
                        "the bar is drawn");
    std::vector<ColorRgba8> frame(std::size_t{108} * 28, ms::ThemeBinding{}.ground());
    const auto              all = list->vertices();
    for (std::size_t quad = 0; quad + 3 < all.size(); quad += 4) {
        float left = all[quad].x, right = all[quad].x, top = all[quad].y, bottom = all[quad].y;
        for (const mdux::draw::UiVertex& vertex : all.subspan(quad, 4)) {
            left   = std::min(left, vertex.x);
            right  = std::max(right, vertex.x);
            top    = std::min(top, vertex.y);
            bottom = std::max(bottom, vertex.y);
        }
        const std::uint32_t packed = all[quad].color;
        const ColorRgba8    colour{static_cast<std::uint8_t>(packed & 0xFFU),
                                static_cast<std::uint8_t>((packed >> 8U) & 0xFFU),
                                static_cast<std::uint8_t>((packed >> 16U) & 0xFFU),
                                static_cast<std::uint8_t>((packed >> 24U) & 0xFFU)};
        for (int y = static_cast<int>(top); y < static_cast<int>(bottom); ++y) {
            for (int x = static_cast<int>(left); x < static_cast<int>(right); ++x) {
                frame[static_cast<std::size_t>(y) * 108 + static_cast<std::size_t>(x)] = colour;
            }
        }
    }
    return frame;
}

[[nodiscard]] std::optional<std::string> mismatch(const std::vector<ColorRgba8>& frame, std::int64_t claimed) {
    const auto view = mv::FramebufferView::createPacked(frame, 108, 28);
    Assertions::require(view.has_value(), "the frame is a framebuffer");
    return vu::indicatorMismatch(*view, nodes[0], claimed, ms::ThemeBinding{});
}

const mdux::spec::Register indicatorFrames{
    "The indicator check accepts the frame of the value and refuses another value's, or a lost zone band",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-indicator-mismatch")
            .Given("a zoned bar painted from its own draw list", [] {})
            .When("the frame is checked against values and with pixels altered", [] {})
            .Then("only the faithful frame agrees",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::int64_t value : {0, 50, 100}) {
                          const auto frame = painted(value);
                          const auto found = mismatch(frame, value);
                          checks.expect(!found.has_value(), std::format("{} agrees: {}", value, found.value_or("")));
                      }
                      checks.expect(mismatch(painted(50), 100).has_value(), "a short fill is refused");
                      checks.expect(mismatch(painted(100), 50).has_value(), "a long fill is refused");
                      checks.expect(mismatch(painted(50), 0).has_value(), "a fill where the value is the minimum is refused");

                      auto               covered = painted(50);
                      const ms::NodeRect zone    = ms::scalarZoneRect(std::get<ms::ScalarSpec>(nodes[0].payload), nodes[0].bounds, 0);
                      covered[static_cast<std::size_t>(zone.y) * 108 + static_cast<std::size_t>(zone.x + zone.width / 2)] = ms::ThemeBinding{}.ground();
                      checks.expect(mismatch(covered, 50).has_value(), "a zone band with a hole is refused");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
