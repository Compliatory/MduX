// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the scalar indicators (#490): bound values, what each frame draws, zone bands,
//       declared costs and the schema's refusals.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-045 Scalar indicators and zone bands
// LLM: Two rules must not weaken: a value outside [min, max] is refused rather than saturated, and the fill
//      keeps the node's colour whatever zone the value is in.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<ms::ScaleZone, 2> bands{
    ms::ScaleZone{ .low = 0,  .high = 20, .colorToken = "Theme.Colors.Alert"},
    ms::ScaleZone{.low = 80, .high = 100, .colorToken = "Theme.Colors.Fault"}
};

constexpr ms::ScalarSpec progress{.kind        = ms::ScalarKind::ProgressBar,
                                  .requirement = "REQ-P",
                                  .source      = "p",
                                  .colorToken  = "Theme.Colors.Title",
                                  .orientation = ms::Orientation::Horizontal,
                                  .minimum     = 0,
                                  .maximum     = 100};
constexpr ms::ScalarSpec bar{.kind        = ms::ScalarKind::Bar,
                             .source      = "b",
                             .colorToken  = "Theme.Colors.Title",
                             .orientation = ms::Orientation::Vertical,
                             .minimum     = 0,
                             .maximum     = 100,
                             .zones       = bands};
constexpr ms::ScalarSpec gauge{.kind       = ms::ScalarKind::ArcGauge,
                               .source     = "g",
                               .colorToken = "Theme.Colors.Title",
                               .minimum    = 0,
                               .maximum    = 100,
                               .startAngle = 135,
                               .sweepAngle = 270,
                               .zones      = bands};
constexpr ms::ActivityIndicatorSpec busy{.colorToken = "Theme.Colors.Title"};

constexpr ms::NodeRect scaleBounds{.x = 0, .y = 130, .width = 200, .height = 24};
constexpr ms::ScaleSpec scaleShape{.colorToken  = "Theme.Colors.Title",
                                   .shape       = ms::ScaleShape::Linear,
                                   .labels      = ms::ScaleLabels::None,
                                   .orientation = ms::Orientation::Horizontal,
                                   .minimum     = 0,
                                   .maximum     = 100,
                                   .majorStep   = 50,
                                   .minorStep   = 10,
                                   .zones       = bands};

[[nodiscard]] constexpr std::array<ms::ScaleTick, 11> placed() {
    std::array<ms::ScaleTick, 11> ticks{};
    for (std::size_t index = 0; index < ticks.size(); ++index) {
        const ms::ScaleTickPlace place = ms::scaleTickPlace(scaleShape, scaleBounds, index);
        ticks[index] = {.value = place.value, .x0 = place.x0, .y0 = place.y0, .x1 = place.x1, .y1 = place.y1, .major = place.major};
    }
    return ticks;
}
constexpr std::array<ms::ScaleTick, 11> ticks = placed();

[[nodiscard]] constexpr ms::ScaleSpec scaleWithTicks(std::span<const ms::ScaleTick> with) {
    ms::ScaleSpec spec = scaleShape;
    spec.ticks         = with;
    return spec;
}

constexpr std::array nodes{
    ms::CompiledNode{.id = "progress",           .bounds = {0, 0, 200, 20},                    .payload = progress},
    ms::CompiledNode{     .id = "bar",        .bounds = {210, 0, 24, 120},                         .payload = bar},
    ms::CompiledNode{   .id = "gauge",         .bounds = {0, 24, 100, 100},                       .payload = gauge},
    ms::CompiledNode{    .id = "busy",         .bounds = {110, 24, 40, 40},                        .payload = busy},
    ms::CompiledNode{   .id = "scale",                .bounds = scaleBounds, .payload = scaleWithTicks(ticks)},
};

constexpr ms::ScreenPackage screen{
    .id                    = "scalars",
    .schemaVersion         = mdux::evidence::kSchemaVersion,
    .surfaceWidth          = 240,
    .surfaceHeight         = 160,
    .approvedTextPackages  = {},
    .approvedImagePackages = {},
    .nodes                 = nodes,
    .budget                = {.maxVertices = 4096, .maxIndices = 8192, .maxCommands = 64}
};
static_assert(screen.validate().has_value(), "the reference screen must be one a device could hold");

struct Frame {
    std::vector<mdux::draw::UiVertex>    vertices = std::vector<mdux::draw::UiVertex>(4096);
    std::vector<mdux::draw::Index>       indices  = std::vector<mdux::draw::Index>(8192);
    std::vector<mdux::draw::DrawCommand> commands = std::vector<mdux::draw::DrawCommand>(64);
    std::size_t                          used{0};
    std::size_t                          indexed{0};
    ms::FrameStats                       stats{};
};

[[nodiscard]] Frame drawn(const ms::ScreenPackage& what, std::span<const ms::ScalarSlot> slots) {
    Frame      frame;
    auto       list  = mdux::draw::DrawList::create(frame.vertices, frame.indices, frame.commands, what.budget);
    const auto bound = ms::ScalarBinding::create(what, slots);
    if (!list.has_value() || !bound.has_value()) {
        throw std::runtime_error("the frame could not be prepared");
    }
    const auto stats = ms::render(what, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound);
    if (!stats.has_value()) {
        throw std::runtime_error(std::string{ms::describe(stats.error())});
    }
    frame.used    = list->vertices().size();
    frame.indexed = list->indices().size();
    frame.stats   = *stats;
    return frame;
}

/// A screen holding one node of the reference screen, so that a count is that component's alone.
[[nodiscard]] ms::ScreenPackage only(std::size_t index) {
    ms::ScreenPackage one = screen;
    one.nodes             = std::span{&nodes[index], 1};
    return one;
}

[[nodiscard]] std::size_t verticesOf(const Frame& frame, std::string_view token) {
    const auto colour = ms::quantise(*ms::ThemeBinding{}.resolve(token));
    const auto packed = std::uint32_t{colour.r} | std::uint32_t{colour.g} << 8U | std::uint32_t{colour.b} << 16U | std::uint32_t{colour.a} << 24U;
    return static_cast<std::size_t>(
        std::ranges::count(std::span{frame.vertices}.first(frame.used), packed, &mdux::draw::UiVertex::color));
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen with one of each scalar component", [] {})
        .When("values are bound and it is drawn", [] {})
        .Then("the indicator rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register boundValues{
    "An indicator takes a value inside its range and refuses any other, without saturating",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-binding", [](mdux::spec::Checks& checks) {
            const auto refused = [](std::span<const ms::ScalarSlot> slots, ms::ScreenError expected) {
                const auto bound = ms::ScalarBinding::create(screen, slots);
                return !bound.has_value() && bound.error() == expected;
            };
            for (const std::string_view node : {"progress", "bar", "gauge"}) {
                const std::array ends{ms::ScalarSlot{node, 0}};
                const std::array top{ms::ScalarSlot{node, 100}};
                checks.expect(ms::ScalarBinding::create(screen, ends).has_value() && ms::ScalarBinding::create(screen, top).has_value(),
                              std::format("{} takes both ends of its range", node));
                for (const std::int64_t value : {std::int64_t{-1}, std::int64_t{101}, std::numeric_limits<std::int64_t>::min()}) {
                    const std::array outside{ms::ScalarSlot{node, value}};
                    checks.expect(refused(outside, ms::ScreenError::ScalarOutOfRange), std::format("{} refuses {}", node, value));
                }
            }
            const std::array unknown{ms::ScalarSlot{"busy", 0}};
            checks.expect(refused(unknown, ms::ScreenError::UnknownScalarNode), "an ActivityIndicator takes no value");
            const std::array twice{ms::ScalarSlot{"bar", 1}, ms::ScalarSlot{"bar", 2}};
            checks.expect(refused(twice, ms::ScreenError::DuplicateScalar), "one value per node");
        });
    }};

const mdux::spec::Register unboundIsNotMinimum{
    "No value draws no fill and no marker, and a bound minimum draws the marker",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-unbound", [](mdux::spec::Checks& checks) {
            const ms::ScreenPackage one = only(0);
            const auto              at  = [&one](std::int64_t value) {
                const std::array slots{ms::ScalarSlot{"progress", value}};
                return drawn(one, slots);
            };
            const Frame none = drawn(one, {});
            checks.expect(none.stats.rects == 4, "unbound is the frame alone");
            checks.expect(at(0).stats.rects == 5, "the minimum adds the marker and no fill");
            checks.expect(at(50).stats.rects == 6 && at(100).stats.rects == 6, "any other value adds the fill and the marker");
            checks.expect(ms::scalarFill(progress, nodes[0].bounds, 0).width == 0, "empty at the minimum");
            checks.expect(ms::scalarFill(progress, nodes[0].bounds, 50).width == 98, "half of the 196 px track");
            checks.expect(ms::scalarFill(progress, nodes[0].bounds, 100).width == 196, "the whole of it at the maximum");
            checks.expect(ms::scalarFill(bar, nodes[1].bounds, 100).height == 116, "a vertical bar fills upwards");
        });
    }};

const mdux::spec::Register zonesAreAnnotations{
    "Each zone is one band in its own colour, and the fill keeps the node's colour in every zone",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-zones", [](mdux::spec::Checks& checks) {
            for (const std::size_t index : {std::size_t{1}, std::size_t{2}, std::size_t{4}}) {
                const ms::ScreenPackage one   = only(index);
                const std::string_view  node  = nodes[index].id;
                const Frame             empty = drawn(one, {});
                checks.expect(verticesOf(empty, "Theme.Colors.Alert") > 0 && verticesOf(empty, "Theme.Colors.Fault") > 0,
                              std::format("{} draws both bands with no value", node));
                if (index == 4) {
                    continue;  // a Scale takes no value
                }
                const std::array inLow{ms::ScalarSlot{node, 10}};
                const std::array inHigh{ms::ScalarSlot{node, 90}};
                for (const Frame& frame : {drawn(one, inLow), drawn(one, inHigh)}) {
                    checks.expect(verticesOf(frame, "Theme.Colors.Alert") == verticesOf(empty, "Theme.Colors.Alert")
                                      && verticesOf(frame, "Theme.Colors.Fault") == verticesOf(empty, "Theme.Colors.Fault"),
                                  std::format("{}: the value changes no zone colour and takes none", node));
                    checks.expect(verticesOf(frame, "Theme.Colors.Title") > verticesOf(empty, "Theme.Colors.Title"),
                                  std::format("{}: the fill is in the node's colour", node));
                }
            }
        });
    }};

const mdux::spec::Register costsBoundTheFrame{
    "Each component's declared worst case bounds what it records at every value",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-cost", [](mdux::spec::Checks& checks) {
            const std::array costs{ms::scalarCost(progress), ms::scalarCost(bar), ms::scalarCost(gauge), ms::activityCost,
                                   ms::scaleCost(scaleWithTicks(ticks))};
            for (std::size_t index = 0; index < nodes.size(); ++index) {
                const ms::ScreenPackage one = only(index);
                for (const std::int64_t value : {0, 50, 100}) {
                    const std::array slots{ms::ScalarSlot{nodes[index].id, value}};
                    const Frame      frame = drawn(one, index < 3 ? std::span<const ms::ScalarSlot>{slots} : std::span<const ms::ScalarSlot>{});
                    checks.expect(frame.used <= costs[index].vertices && frame.indexed <= costs[index].indices,
                                  std::format("{} at {}: {} of {} vertices", nodes[index].id, value, frame.used, costs[index].vertices));
                }
            }
        });
    }};

const mdux::spec::Register schemaRefusals{
    "The schema refuses overlapping or escaping zones, a moved tick and a node too small",
    "evidence-unit",
    [] {
        return scenario("medui-scalar-schema", [](mdux::spec::Checks& checks) {
            const auto refused = [](const ms::NodePayload& payload, ms::SchemaError expected) {
                const auto validated = ms::validatePayload(payload);
                return !validated.has_value() && validated.error() == expected;
            };
            static constexpr std::array<ms::ScaleZone, 2> shared{
                ms::ScaleZone{ .low = 0, .high = 50, .colorToken = "Theme.Colors.Alert"},
                ms::ScaleZone{.low = 40, .high = 60, .colorToken = "Theme.Colors.Fault"}
            };
            static constexpr std::array<ms::ScaleZone, 1> outside{ms::ScaleZone{.low = 90, .high = 101, .colorToken = "Theme.Colors.Alert"}};
            ms::ScalarSpec wrong = bar;
            wrong.zones          = shared;
            checks.expect(refused(wrong, ms::SchemaError::ScalarZonesInvalid), "overlapping zones");
            wrong.zones = outside;
            checks.expect(refused(wrong, ms::SchemaError::ScalarZonesInvalid), "a zone past the maximum");

            std::array<ms::ScaleTick, 11> moved = ticks;
            moved[3].x0 += 1;
            moved[3].x1 += 1;
            const std::array<ms::CompiledNode, 1> displaced{
                ms::CompiledNode{.id = "scale", .bounds = scaleBounds, .payload = scaleWithTicks(moved)}
            };
            ms::ScreenPackage package = screen;
            package.nodes             = displaced;
            const auto ticked         = package.validate();
            checks.expect(!ticked.has_value() && ticked.error() == ms::SchemaError::ScaleTicksInvalid, "a tick off its value");

            ms::ScaleSpec extreme = scaleWithTicks(ticks);
            extreme.minimum       = std::numeric_limits<std::int64_t>::min();
            extreme.maximum       = std::numeric_limits<std::int64_t>::max();
            const std::array<ms::CompiledNode, 1> unbounded{
                ms::CompiledNode{.id = "scale", .bounds = scaleBounds, .payload = extreme}
            };
            package.nodes     = unbounded;
            const auto beyond = package.validate();
            checks.expect(!beyond.has_value() && beyond.error() == ms::SchemaError::ScalarInconsistent, "extreme limits are refused, not measured");

            const std::array<ms::CompiledNode, 1> cramped{
                ms::CompiledNode{.id = "gauge", .bounds = {0, 0, 40, 40}, .payload = gauge}
            };
            package.nodes    = cramped;
            const auto small = package.validate();
            checks.expect(!small.has_value() && small.error() == ms::SchemaError::ScalarTooSmall, "an arc under its least radius");
        });
    }};

}  // namespace
