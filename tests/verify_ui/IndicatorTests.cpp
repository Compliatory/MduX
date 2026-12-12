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
import mdux.text.schema;
import mdux.font.schema;
import mdux.evidence.digest;
import mdux.core.units;
import mdux.draw;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.verify.driver;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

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

// ---------------------------------------------------------------------------
// Charts (#491): a line chart of flat segments, so that painting each quad's box is exact
// ---------------------------------------------------------------------------

constexpr ms::NodeRect                    chartBounds{.x = 0, .y = 0, .width = 200, .height = 120};
constexpr std::array<std::string_view, 1> chartColours{"Theme.Colors.ScoreDigits"};

[[nodiscard]] constexpr ms::ChartSpec chartShape() {
    return {.kind           = ms::ChartKind::LineChart,
            .source         = "trend",
            .axisColorToken = "Theme.Colors.Title",
            .grid           = ms::ChartGrid::Major,
            .series         = 1,
            .maxPoints      = 8,
            .xMaximum       = 40,
            .yMaximum       = 100,
            .plot           = ms::chartPlot(ms::ChartKind::LineChart, chartBounds),
            .colorTokens    = chartColours};
}

template <std::size_t N>
[[nodiscard]] constexpr std::array<ms::ChartTick, N> chartAxis(bool xAxis) {
    std::array<ms::ChartTick, N> ticks{};
    for (std::size_t index = 0; index < N; ++index) {
        const auto place = xAxis ? ms::chartXTickPlace(chartShape(), static_cast<std::int64_t>(index))
                                 : ms::chartYTickPlace(chartShape(), static_cast<std::int64_t>(index));
        ticks[index]     = {.value    = place.value,
                            .position = place.position,
                            .label    = {.x = place.labelCentreX - 12, .y = place.labelCentreY - ms::chartLabelHeight / 2, .width = 24, .height = ms::chartLabelHeight},
                            .pattern  = "###"};
    }
    return ticks;
}

[[nodiscard]] constexpr std::size_t chartTickCount(bool xAxis) {
    return static_cast<std::size_t>(xAxis ? ms::chartXDivisions(chartShape()) : ms::chartYDivisions(chartShape())) + 1;
}
constexpr auto chartXTicks = chartAxis<chartTickCount(true)>(true);
constexpr auto chartYTicks = chartAxis<chartTickCount(false)>(false);

[[nodiscard]] constexpr ms::ChartSpec chartSpec() {
    ms::ChartSpec spec = chartShape();
    spec.xTicks        = chartXTicks;
    spec.yTicks        = chartYTicks;
    return spec;
}

constexpr std::array<ms::CompiledNode, 1> chartNodes{
    ms::CompiledNode{.id = "trend", .bounds = chartBounds, .payload = chartSpec()}
};

/// The chart's frame with `points` bound, painted over the ground. A font is bound: nothing is plotted without one.
[[nodiscard]] std::vector<ColorRgba8> charted(std::span<const ms::ChartPoint> points) {
    mdux::font::FontPackage font;
    font.id = "chart-ui";
    font.unitsPerEm = 1000;
    font.pixelSize = 10;
    font.locales = {"en-US"};
    font.atlas.path = "atlas.bin";
    font.atlas.width = 8;
    font.atlas.height = 8;
    font.atlas.byteLength = 64;
    font.atlas.sha256 = std::string(64, 'a');
    font.atlas.occupancyPercent = 25;
    std::uint16_t index = 3;
    for (const char32_t code : std::u32string{U" -.0123456789"}) {
        const bool blank = code == U' ';
        font.glyphs.push_back({.codePoint = code,
                               .glyphIndex = index++,
                               .advanceWidth = 600,
                               .leftSideBearing = 0,
                               .x = 0,
                               .y = 0,
                               .width = static_cast<std::uint16_t>(blank ? 0 : 4),
                               .height = static_cast<std::uint16_t>(blank ? 0 : 6),
                               .bitmapOriginX = 0,
                               .bitmapOriginY = static_cast<std::int16_t>(blank ? 0 : 6)});
        font.restrictedCharset.push_back({.first = code, .last = code});
    }
    const std::array<std::byte, 6> records{std::byte{1}};
    mdux::text::TextPackage        text;
    text.header.id         = "chart-text";
    text.header.kind       = std::string{mdux::text::packageKind};
    text.atlasId           = "chart-ui";
    text.locale            = "en-US";
    text.sidecarPath       = "runs.bin";
    text.sidecarByteLength = records.size();
    text.sidecarSha256     = mdux::evidence::sha256(std::span<const std::byte>{records});
    text.runs.push_back({.id = "STR-X", .byteOffset = 0, .byteLength = records.size(), .sha256 = text.sidecarSha256});
    const auto json = text.write();
    Assertions::require(json.has_value(), "the fixture text package serialises");
    const std::array<ms::TextPackageApproval, 1> approval{
        ms::TextPackageApproval{.locale = "en-US", .packageId = "chart-text", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{*json}))}
    };
    constexpr mdux::draw::DrawBudget chartBudget{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 512};
    const ms::ScreenPackage          screen{.id                   = "trend",
                                            .surfaceWidth         = 200,
                                            .surfaceHeight        = 120,
                                            .approvedTextPackages = approval,
                                            .nodes                = chartNodes,
                                            .budget               = chartBudget};
    std::vector<mdux::draw::UiVertex>    vertices(chartBudget.maxVertices);
    std::vector<mdux::draw::Index>       indices(chartBudget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(chartBudget.maxCommands);
    auto                                 list  = mdux::draw::DrawList::create(vertices, indices, commands, chartBudget);
    const auto                           words = ms::TextBinding::create(screen, font, text, std::as_bytes(std::span{*json}), records);
    const std::array                     slots{ms::ChartSlot{"trend", 0, points}};
    const auto                           bound = ms::ChartBinding::create(screen, std::span{slots}.first(points.empty() ? 0 : 1));
    Assertions::require(list.has_value() && words.has_value() && bound.has_value(), "the chart's bindings are made");
    const auto stats = ms::render(screen, *list, mdux::spec::localeOf(screen, *words), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound);
    Assertions::require(stats.has_value(), "the chart is drawn: {}", stats.has_value() ? std::string_view{} : ms::describe(stats.error()));
    std::vector<ColorRgba8> frame(std::size_t{200} * 120, ms::ThemeBinding{}.ground());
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
        const std::uint32_t alpha  = (packed >> 24U) & 0xFFU;
        for (int y = static_cast<int>(std::lround(top)); y < static_cast<int>(std::lround(bottom)); ++y) {
            for (int x = static_cast<int>(std::lround(left)); x < static_cast<int>(std::lround(right)); ++x) {
                ColorRgba8& under = frame[static_cast<std::size_t>(y) * 200 + static_cast<std::size_t>(x)];
                const auto  mix   = [alpha](std::uint32_t over, std::uint8_t below) {
                    return static_cast<std::uint8_t>((over * alpha + below * (255U - alpha) + 127U) / 255U);
                };
                under = {mix(packed & 0xFFU, under.r), mix((packed >> 8U) & 0xFFU, under.g), mix((packed >> 16U) & 0xFFU, under.b), 255};
            }
        }
    }
    return frame;
}

const mdux::spec::Register chartSamples{
    "The chart data the verifier binds stays increasing on a narrow axis far from zero",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-chart-samples")
            .Given("a line chart whose x axis holds fewer floats than the data has points", [] {})
            .When("the verifier's data is made and bound", [] {})
            .Then("it is accepted",
                  [] {
                      ms::ChartSpec narrow = chartShape();
                      narrow.xMinimum      = 8388607;
                      narrow.xMaximum      = 8388608;
                      const std::array<ms::CompiledNode, 1> one{
                          ms::CompiledNode{.id = "trend", .bounds = chartBounds, .payload = narrow}
                      };
                      const ms::ScreenPackage screen{.id = "trend", .surfaceWidth = 200, .surfaceHeight = 120, .nodes = one};
                      const vu::ChartData     data  = vu::chartData(screen);
                      const auto              bound = ms::ChartBinding::create(screen, data.slots);
                      Assertions::require(bound.has_value(), "the generated series binds");
                  })
            .Execute();
    }};

const mdux::spec::Register chartFrames{
    "The chart check accepts the frame of the data and refuses a lost marker or segment, a bridged gap or a lost gridline",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-chart-mismatch")
            .Given("a line chart painted from its own draw list", [] {})
            .When("the frame is checked against its data and with pixels altered", [] {})
            .Then("only the faithful frame agrees",
                  [] {
                      mdux::spec::Checks                  checks;
                      const std::array<ms::ChartPoint, 3> gapped{ms::ChartPoint{.x = 5, .y = 60}, ms::ChartPoint{.present = false}, ms::ChartPoint{.x = 35, .y = 60}};
                      const std::array<ms::ChartPoint, 3> joined{ms::ChartPoint{.x = 5, .y = 60}, ms::ChartPoint{.x = 20, .y = 60}, ms::ChartPoint{.x = 35, .y = 60}};
                      vu::ChartData                       data;
                      data.points.push_back({gapped.begin(), gapped.end()});
                      data.slots.push_back({.nodeId = "trend", .series = 0, .points = data.points.back()});

                      const auto empty = charted({});
                      const auto check = [&](const std::vector<ColorRgba8>& bare, const std::vector<ColorRgba8>& frame) {
                          const auto before = mv::FramebufferView::createPacked(bare, 200, 120);
                          const auto after  = mv::FramebufferView::createPacked(frame, 200, 120);
                          Assertions::require(before.has_value() && after.has_value(), "the frames are framebuffers");
                          const std::vector<ColorRgba8> ground(std::size_t{200} * 120, ms::ThemeBinding{}.ground());
                          const auto                    under = mv::FramebufferView::createPacked(ground, 200, 120);
                          Assertions::require(under.has_value(), "the ground is a framebuffer");
                          return vu::chartMismatch(*under, *before, *after, chartNodes[0], data, ms::ThemeBinding{});
                      };
                      const auto faithful = check(empty, charted(gapped));
                      checks.expect(!faithful.has_value(), "the data's frame agrees: " + faithful.value_or(""));
                      checks.expect(check(empty, empty).has_value(), "a frame with no markers is refused");
                      checks.expect(check(empty, charted(joined)).has_value(), "a line across the gap is refused");

                      const ms::ChartSpec spec = chartSpec();
                      data.points.front().assign(joined.begin(), joined.end());
                      data.slots.front().points = data.points.front();
                      const auto whole          = check(empty, charted(joined));
                      checks.expect(!whole.has_value(), "the joined data's frame agrees: " + whole.value_or(""));
                      auto       unjoined = charted(joined);
                      const auto middleX  = (ms::chartColumn(spec, 5) + ms::chartColumn(spec, 20)) / 2;
                      const auto middleY  = ms::chartRow(spec, 60);
                      for (int y = middleY - 1; y <= middleY + 1; ++y) {
                          for (int x = middleX - 1; x <= middleX + 1; ++x) {
                              unjoined[static_cast<std::size_t>(y) * 200 + static_cast<std::size_t>(x)] = empty[static_cast<std::size_t>(y) * 200 + static_cast<std::size_t>(x)];
                          }
                      }
                      checks.expect(check(empty, unjoined).has_value(), "a missing segment is refused");
                      data.points.front().assign(gapped.begin(), gapped.end());
                      data.slots.front().points = data.points.front();

                      auto missing = empty;
                      const auto          row     = static_cast<std::size_t>(spec.yTicks[1].position);
                      missing[row * 200 + static_cast<std::size_t>(spec.plot.x + 3)] = ms::ThemeBinding{}.ground();
                      checks.expect(check(missing, charted(gapped)).has_value(), "a gridline with a hole is refused");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
