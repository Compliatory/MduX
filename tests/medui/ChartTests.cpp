// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the charts (#491): what a series may carry, saturation at the rail, gaps, the
//       carriers that tell series apart, declared costs and the schema's refusals.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-046 Charts with build-measured axes
// LLM: Three rules must not weaken: a gap is never bridged, a non-finite or misplaced sample refuses the
//      frame, and only a finite y beyond its range is saturated.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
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

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr ms::NodeRect lineBounds{.x = 0, .y = 0, .width = 300, .height = 150};
constexpr ms::NodeRect barBounds{.x = 300, .y = 0, .width = 200, .height = 150};
constexpr ms::NodeRect scatterBounds{.x = 0, .y = 150, .width = 300, .height = 150};

constexpr std::array<std::string_view, 2> twoColours{"Theme.Colors.Title", "Theme.Colors.ScoreDigits"};
constexpr std::array<std::string_view, 1> oneColour{"Theme.Colors.Title"};
constexpr std::array<std::string_view, 2> categories{"STR-A", "STR-B"};

[[nodiscard]] constexpr ms::ChartSpec shape(ms::ChartKind kind, ms::NodeRect bounds) {
    const bool    bars = kind == ms::ChartKind::BarChart;
    ms::ChartSpec spec{.kind           = kind,
                       .source         = "chart",
                       .axisColorToken = "Theme.Colors.Title",
                       .grid           = ms::ChartGrid::MajorMinor,
                       .series         = static_cast<std::uint8_t>(kind == ms::ChartKind::ScatterChart ? 1 : 2),
                       .maxPoints      = static_cast<std::uint16_t>(bars ? 2 : 8),
                       .xMaximum       = bars ? 0 : 60,
                       .yMinimum       = bars ? -50 : 0,
                       .yMaximum       = bars ? 50 : 100,
                       .plot           = ms::chartPlot(kind, bounds),
                       .colorTokens    = kind == ms::ChartKind::ScatterChart ? std::span<const std::string_view>{oneColour}
                                                                             : std::span<const std::string_view>{twoColours}};
    if (bars) {
        spec.categoryKeys = categories;
    }
    return spec;
}

template <std::size_t N>
[[nodiscard]] constexpr std::array<ms::ChartTick, N> axis(const ms::ChartSpec& spec, bool xAxis, const std::array<std::string_view, N>& patterns) {
    std::array<ms::ChartTick, N> ticks{};
    for (std::size_t index = 0; index < N; ++index) {
        const auto step  = static_cast<std::int64_t>(index);
        const auto place = xAxis ? ms::chartXTickPlace(spec, step) : ms::chartYTickPlace(spec, step);
        const auto width = static_cast<std::int32_t>(8 * patterns[index].size());
        ticks[index]     = {.value    = place.value,
                            .position = place.position,
                            .label    = {.x = place.labelCentreX - width / 2, .y = place.labelCentreY - ms::chartLabelHeight / 2, .width = width, .height = ms::chartLabelHeight},
                            .pattern  = patterns[index]};
    }
    return ticks;
}

constexpr auto lineY    = axis<5>(shape(ms::ChartKind::LineChart, lineBounds), false, {"#", "##", "##", "##", "###"});
constexpr auto lineX    = axis<5>(shape(ms::ChartKind::LineChart, lineBounds), true, {"#", "##", "##", "##", "##"});
constexpr auto barY     = axis<5>(shape(ms::ChartKind::BarChart, barBounds), false, {"-##", "-##", "#", "##", "##"});
constexpr auto scatterY = axis<5>(shape(ms::ChartKind::ScatterChart, scatterBounds), false, {"#", "##", "##", "##", "###"});
constexpr auto scatterX = axis<5>(shape(ms::ChartKind::ScatterChart, scatterBounds), true, {"#", "##", "##", "##", "##"});

[[nodiscard]] constexpr ms::ChartSpec numbered(ms::ChartKind kind, ms::NodeRect bounds, std::span<const ms::ChartTick> x, std::span<const ms::ChartTick> y) {
    ms::ChartSpec spec = shape(kind, bounds);
    spec.xTicks        = x;
    spec.yTicks        = y;
    return spec;
}

constexpr ms::ChartSpec line    = numbered(ms::ChartKind::LineChart, lineBounds, lineX, lineY);
constexpr ms::ChartSpec bars    = numbered(ms::ChartKind::BarChart, barBounds, {}, barY);
constexpr ms::ChartSpec scatter = numbered(ms::ChartKind::ScatterChart, scatterBounds, scatterX, scatterY);

constexpr std::array nodes{
    ms::CompiledNode{   .id = "line",    .bounds = lineBounds,    .payload = line},
    ms::CompiledNode{   .id = "bars",     .bounds = barBounds,    .payload = bars},
    ms::CompiledNode{.id = "scatter", .bounds = scatterBounds, .payload = scatter},
};

constexpr draw::DrawBudget budget{.maxVertices = 32000, .maxIndices = 48000, .maxCommands = 8000};

/// The three charts with a real text approval, so that data is plotted: nothing is without a font.
struct Fixture {
    mdux::font::FontPackage                font;
    std::array<std::byte, 12>              records{std::byte{1}, {}, {}, {}, {}, {}, std::byte{1}};
    mdux::text::TextPackage                text;
    std::string                            json;
    std::array<ms::TextPackageApproval, 1> approval{};
    ms::ScreenPackage                      screen{.id            = "charts",
                                                  .schemaVersion = mdux::evidence::kSchemaVersion,
                                                  .surfaceWidth  = 500,
                                                  .surfaceHeight = 300,
                                                  .nodes         = nodes,
                                                  .budget        = budget};

    Fixture() {
        font.id                     = "chart-ui";
        font.unitsPerEm             = 1000;
        font.pixelSize              = 10;
        font.locales                = {"en-US"};
        font.atlas.path             = "atlas.bin";
        font.atlas.width            = 8;
        font.atlas.height           = 8;
        font.atlas.byteLength       = 64;
        font.atlas.sha256           = std::string(64, 'a');
        font.atlas.occupancyPercent = 25;
        std::uint16_t index         = 3;
        for (const char32_t code : std::u32string{U" -.0123456789"}) {
            const bool blank = code == U' ';
            font.glyphs.push_back({.codePoint       = code,
                                   .glyphIndex      = index++,
                                   .advanceWidth    = 600,
                                   .leftSideBearing = 0,
                                   .x               = 0,
                                   .y               = 0,
                                   .width           = static_cast<std::uint16_t>(blank ? 0 : 4),
                                   .height          = static_cast<std::uint16_t>(blank ? 0 : 6),
                                   .bitmapOriginX   = 0,
                                   .bitmapOriginY   = static_cast<std::int16_t>(blank ? 0 : 6)});
            font.restrictedCharset.push_back({.first = code, .last = code});
        }
        text.header.id         = "chart-text";
        text.header.kind       = std::string{mdux::text::packageKind};
        text.atlasId           = "chart-ui";
        text.locale            = "en-US";
        text.sidecarPath       = "runs.bin";
        text.sidecarByteLength = records.size();
        text.sidecarSha256     = mdux::evidence::sha256(std::span<const std::byte>{records});
        for (std::size_t run = 0; run < categories.size(); ++run) {
            text.runs.push_back({.id         = std::string{categories[run]},
                                 .byteOffset = run * 6,
                                 .byteLength = 6,
                                 .sha256     = mdux::evidence::sha256(std::span<const std::byte>{records}.subspan(run * 6, 6))});
        }
        const auto canonical = text.write();
        if (!canonical.has_value()) {
            throw std::runtime_error("the fixture text package does not serialise");
        }
        json     = *canonical;
        approval = {
            ms::TextPackageApproval{.locale        = "en-US",
                                    .packageId     = "chart-text",
                                    .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{json.data(), json.size()}))}
        };
        screen.approvedTextPackages = approval;
    }

    [[nodiscard]] ms::TextBinding words() const {
        auto bound = ms::TextBinding::create(screen, font, text, std::as_bytes(std::span{json.data(), json.size()}), records);
        if (!bound) {
            throw std::runtime_error(std::string{ms::describe(bound.error())});
        }
        return *bound;
    }
};

struct Frame {
    std::vector<std::pair<float, float>> vertices;
    std::size_t                          indices{0};
    std::size_t                          commands{0};
    std::uint32_t                        plotted{0};
    std::optional<ms::ScreenError>       refused;
};

[[nodiscard]] Frame render(const Fixture& fixture, const ms::ChartBinding& charts, bool withText = true) {
    std::vector<draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<draw::Index>       indices(budget.maxIndices);
    std::vector<draw::DrawCommand> commands(budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
    if (!list) {
        throw std::runtime_error("the draw list cannot be set up");
    }
    const auto stats = ms::render(fixture.screen, *list, mdux::spec::localeOf(fixture.screen, withText ? fixture.words() : ms::TextBinding{}), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, charts);
    Frame      frame;
    if (!stats) {
        frame.refused = stats.error();
        return frame;
    }
    for (const draw::UiVertex& vertex : list->vertices()) {
        frame.vertices.emplace_back(vertex.x, vertex.y);
    }
    frame.indices  = list->indices().size();
    frame.commands = list->commands().size();
    frame.plotted  = stats->charts;
    return frame;
}

[[nodiscard]] Frame plotted(const Fixture& fixture, std::span<const ms::ChartSlot> slots, bool withText = true) {
    const auto bound = ms::ChartBinding::create(fixture.screen, slots);
    if (!bound) {
        throw std::runtime_error(std::string{ms::describe(bound.error())});
    }
    return render(fixture, *bound, withText);
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen with the three charts", [] {})
        .When("series are bound and drawn", [] {})
        .Then("the chart rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{
    "A series a chart cannot plot is refused",
    "evidence-unit",
    [] {
        return scenario("medui-chart-binding", [](mdux::spec::Checks& checks) {
            static_assert(line.maxPoints == 8);
            const Fixture   fixture;
            constexpr float nan = std::numeric_limits<float>::quiet_NaN();
            constexpr float inf = std::numeric_limits<float>::infinity();
            const std::array<ms::ChartPoint, 1> one{ms::ChartPoint{.x = 1, .y = 1}};
            const std::array<ms::ChartPoint, 9> nine{};
            const std::array<ms::ChartPoint, 1> notNumber{ms::ChartPoint{.x = 1, .y = nan}};
            const std::array<ms::ChartPoint, 1> infinite{ms::ChartPoint{.x = inf, .y = 1}};
            const std::array<ms::ChartPoint, 1> pastX{ms::ChartPoint{.x = 60.5F, .y = 1}};
            const std::array<ms::ChartPoint, 1> beforeX{ms::ChartPoint{.x = -1, .y = 1}};
            const std::array<ms::ChartPoint, 3> backwards{ms::ChartPoint{.x = 10, .y = 1}, ms::ChartPoint{.present = false}, ms::ChartPoint{.x = 10, .y = 2}};
            const std::array<ms::ChartPoint, 3> three{};

            const auto expect = [&](std::string_view what, std::span<const ms::ChartSlot> slots, ms::ScreenError error) {
                const auto bound = ms::ChartBinding::create(fixture.screen, slots);
                checks.expect(!bound.has_value() && bound.error() == error, std::string{what});
            };
            const auto single = [&](std::string_view what, std::string_view node, std::uint8_t series, std::span<const ms::ChartPoint> points, ms::ScreenError error) {
                const std::array slots{ms::ChartSlot{node, series, points}};
                expect(what, slots, error);
            };
            single("an unknown node", "nope", 0, one, ms::ScreenError::UnknownChartNode);
            single("a series past the declared ones", "line", 2, one, ms::ScreenError::ChartSeriesOutOfRange);
            single("a second series of a scatter chart", "scatter", 1, one, ms::ScreenError::ChartSeriesOutOfRange);
            single("more points than max_points", "line", 0, nine, ms::ScreenError::ChartTooManyPoints);
            single("a bar series of three entries for two categories", "bars", 0, three, ms::ScreenError::ChartCategoryCountMismatch);
            single("a bar series of one entry", "bars", 0, one, ms::ScreenError::ChartCategoryCountMismatch);
            single("a NaN sample", "line", 0, notNumber, ms::ScreenError::ChartNonFiniteSample);
            single("an infinite x", "scatter", 0, infinite, ms::ScreenError::ChartNonFiniteSample);
            single("an x past the axis", "line", 0, pastX, ms::ScreenError::ChartAbscissaOutOfRange);
            single("an x before the axis", "scatter", 0, beforeX, ms::ScreenError::ChartAbscissaOutOfRange);
            single("a line standing still across a gap", "line", 0, backwards, ms::ScreenError::ChartAbscissaNotIncreasing);
            const std::array twice{ms::ChartSlot{"line", 0, one}, ms::ChartSlot{"line", 0, one}};
            expect("one series bound twice", twice, ms::ScreenError::DuplicateChartSeries);

            const std::array unordered{ms::ChartSlot{"scatter", 0, backwards}};
            checks.expect(ms::ChartBinding::create(fixture.screen, unordered).has_value(), "a scatter chart's points have no order");
        });
    }};

const mdux::spec::Register decimalEnds{
    "A sample on a decimal end of its axis is inside it, although the float and the decimal differ",
    "evidence-unit",
    [] {
        return scenario("medui-chart-decimal-end", [](mdux::spec::Checks& checks) {
            ms::ChartSpec tenths   = scatter;
            tenths.xMaximum        = 2;
            tenths.xFractionDigits = 1;
            checks.expect(ms::chartHoldsX(tenths, static_cast<double>(0.2F)), "0.2F is the end of an axis to 0.2");
            checks.expect(!ms::chartHoldsX(tenths, static_cast<double>(0.21F)) && !ms::chartHoldsX(tenths, static_cast<double>(-0.001F)), "what is beyond stays refused");
            checks.expect(ms::chartColumn(tenths, static_cast<double>(0.2F)) == tenths.plot.x + tenths.plot.width - 1, "and it stands on the last column");
        });
    }};

const mdux::spec::Register rechecked{
    "The caller's points are checked again on every frame, and a slot cannot be retargeted",
    "evidence-unit",
    [] {
        return scenario("medui-chart-recheck", [](mdux::spec::Checks& checks) {
            const Fixture                 fixture;
            std::array<ms::ChartPoint, 2> points{ms::ChartPoint{.x = 1, .y = 1}, ms::ChartPoint{.x = 2, .y = 2}};
            std::array                    slots{ms::ChartSlot{"line", 0, points}};
            const auto                    bound = ms::ChartBinding::create(fixture.screen, slots);
            checks.expect(bound.has_value() && !render(fixture, *bound).refused.has_value(), "the series draws as bound");
            points[1].y = std::numeric_limits<float>::quiet_NaN();
            checks.expect(render(fixture, *bound).refused == ms::ScreenError::ChartNonFiniteSample, "a sample that became NaN refuses the frame");
            points[1].y     = 2;
            slots[0].series = 1;
            checks.expect(render(fixture, *bound).refused == ms::ScreenError::SlotRetargeted, "a slot moved to another series is refused");
        });
    }};

const mdux::spec::Register saturation{
    "A finite y beyond its range stands on the rail it overshot",
    "evidence-unit",
    [] {
        return scenario("medui-chart-saturation", [](mdux::spec::Checks& checks) {
            const Fixture fixture;
            const auto    frame = [&](float y) {
                const std::array<ms::ChartPoint, 1> points{ms::ChartPoint{.x = 30, .y = y}};
                const std::array                    slots{ms::ChartSlot{"scatter", 0, points}};
                return plotted(fixture, slots).vertices;
            };
            checks.expect(frame(100) == frame(101) && frame(100) == frame(1e30F), "at and beyond the top");
            checks.expect(frame(0) == frame(-1) && frame(0) == frame(-1e30F), "at and beyond the bottom");
            checks.expect(frame(100) != frame(99), "just inside is not the rail");
            checks.expect(ms::chartRow(scatter, 1e30) == scatter.plot.y, "the top row of the plot");
            checks.expect(ms::chartRow(scatter, -1e30) == scatter.plot.y + scatter.plot.height - 1, "and the bottom one");
        });
    }};

const mdux::spec::Register gaps{
    "A gap is drawn as a gap: no marker there and no line across it",
    "evidence-unit",
    [] {
        return scenario("medui-chart-gap", [](mdux::spec::Checks& checks) {
            const Fixture                 fixture;
            std::array<ms::ChartPoint, 3> points{ms::ChartPoint{.x = 10, .y = 20}, ms::ChartPoint{.x = 30, .y = 60}, ms::ChartPoint{.x = 50, .y = 40}};
            const std::array              slots{ms::ChartSlot{"line", 0, points}};
            const std::size_t             empty = plotted(fixture, {}).vertices.size();
            const std::size_t             whole = plotted(fixture, slots).vertices.size();
            points[1].present                   = false;
            const std::size_t broken            = plotted(fixture, slots).vertices.size();
            checks.expect(whole == empty + 4 * 5, "three markers and two segments");
            checks.expect(broken == empty + 4 * 2, "two markers and no segment");
        });
    }};

const mdux::spec::Register fontless{
    "No data is plotted against axes that carry no numbers",
    "evidence-unit",
    [] {
        return scenario("medui-chart-fontless", [](mdux::spec::Checks& checks) {
            const Fixture                       fixture;
            const std::array<ms::ChartPoint, 1> points{ms::ChartPoint{.x = 30, .y = 50}};
            const std::array                    slots{ms::ChartSlot{"scatter", 0, points}};
            checks.expect(plotted(fixture, slots, false).vertices == plotted(fixture, {}, false).vertices, "without a font a binding draws nothing");
            checks.expect(plotted(fixture, slots, false).plotted == 0 && plotted(fixture, slots).plotted == 1, "and the frame says so");
        });
    }};

const mdux::spec::Register carriers{
    "Series differ in marker and in bar pattern, whatever their colours",
    "evidence-unit",
    [] {
        return scenario("medui-chart-carriers", [](mdux::spec::Checks& checks) {
            const auto cells = [](const ms::ChartShape& shape) {
                std::set<std::pair<std::int32_t, std::int32_t>> inked;
                for (std::size_t part = 0; part < shape.count; ++part) {
                    const ms::NodeRect& rect = shape.parts[part];
                    for (std::int32_t y = rect.y; y < rect.y + rect.height; ++y) {
                        for (std::int32_t x = rect.x; x < rect.x + rect.width; ++x) {
                            inked.emplace(x, y);
                        }
                    }
                }
                return inked;
            };
            const ms::NodeRect bar{.x = 0, .y = 0, .width = ms::chartBarMinimum, .height = ms::chartBarMinimum};
            for (std::size_t first = 0; first < ms::maxChartSeries; ++first) {
                for (std::size_t second = first + 1; second < ms::maxChartSeries; ++second) {
                    checks.expect(cells(ms::chartMarker(first, 10, 10)) != cells(ms::chartMarker(second, 10, 10)),
                                  std::format("markers {} and {}", first, second));
                    checks.expect(cells(ms::chartBarShape(first, bar)) != cells(ms::chartBarShape(second, bar)),
                                  std::format("bar patterns {} and {}", first, second));
                }
            }
            checks.expect(ms::chartBar(bars, 0, 0, 0.0).height == 1, "a zero is one row on the baseline");
            checks.expect(ms::chartBar(bars, 0, 0, 25.0).y < ms::chartRow(bars, 0.0), "a positive bar rises from zero");
            checks.expect(ms::chartBar(bars, 0, 0, -25.0).y == ms::chartRow(bars, 0.0), "a negative one hangs from it");
        });
    }};

const mdux::spec::Register costs{
    "A chart's declared worst case bounds the frame with every series full",
    "evidence-unit",
    [] {
        return scenario("medui-chart-cost", [](mdux::spec::Checks& checks) {
            const Fixture                 fixture;
            std::array<ms::ChartPoint, 8> full{};
            for (std::size_t index = 0; index < full.size(); ++index) {
                full[index] = {.x = static_cast<float>(index) * 8, .y = index % 2 == 0 ? 10.0F : 90.0F};
            }
            const std::array<ms::ChartPoint, 2> tall{ms::ChartPoint{.y = 50}, ms::ChartPoint{.y = -50}};
            const std::array                    slots{ms::ChartSlot{"line", 0, full},
                                   ms::ChartSlot{"line", 1, full},
                                   ms::ChartSlot{"bars", 0, tall},
                                   ms::ChartSlot{"bars", 1, tall},
                                   ms::ChartSlot{"scatter", 0, full}};
            const Frame frame = plotted(fixture, slots);
            std::size_t vertices = 0;
            std::size_t indices  = 0;
            for (const ms::ChartSpec& spec : {line, bars, scatter}) {
                const auto cost = ms::chartCost(spec);
                vertices += cost.vertices;
                indices += cost.indices;
            }
            checks.expect(!frame.refused.has_value() && frame.plotted == 5, "five series are plotted");
            // A category's word adds one quad a glyph on top of the declared cost: one glyph each here.
            checks.expect(frame.vertices.size() <= vertices + 8 && frame.indices <= indices + 12,
                          std::format("{} of {} vertices", frame.vertices.size(), vertices));
        });
    }};

const mdux::spec::Register schemaRefusals{
    "The schema refuses a moved tick, a foreign plot, a second scatter series and bars not from zero",
    "evidence-unit",
    [] {
        return scenario("medui-chart-schema", [](mdux::spec::Checks& checks) {
            const Fixture fixture;
            checks.expect(fixture.screen.validate().has_value(), "the reference screen is one a device could hold");
            const auto refused = [&](const ms::ChartSpec& spec, ms::NodeRect bounds, ms::SchemaError expected) {
                const std::array<ms::CompiledNode, 1> one{
                    ms::CompiledNode{.id = "chart", .bounds = bounds, .payload = spec}
                };
                ms::ScreenPackage package = fixture.screen;
                package.nodes             = one;
                const auto validated      = package.validate();
                return !validated.has_value() && validated.error() == expected;
            };
            auto moved = lineY;
            moved[2].position += 1;
            ms::ChartSpec wrong = line;
            wrong.yTicks        = moved;
            checks.expect(refused(wrong, lineBounds, ms::SchemaError::ChartTicksInvalid), "a tick off its value");
            wrong      = line;
            wrong.plot = ms::NodeRect{.x = line.plot.x + 1, .y = line.plot.y, .width = line.plot.width, .height = line.plot.height};
            checks.expect(refused(wrong, lineBounds, ms::SchemaError::ChartTooSmall), "a plot that is not the node's");
            wrong        = scatter;
            wrong.series = 2;
            wrong.colorTokens = twoColours;
            checks.expect(refused(wrong, scatterBounds, ms::SchemaError::ChartInconsistent), "two series on a scatter chart");
            wrong          = bars;
            wrong.yMinimum = 10;
            checks.expect(refused(wrong, barBounds, ms::SchemaError::ChartInconsistent), "bars that do not start at zero");
            wrong           = line;
            wrong.maxPoints = ms::maxChartPoints + 1;
            checks.expect(refused(wrong, lineBounds, ms::SchemaError::ChartInconsistent), "more points than the limit");
        });
    }};

}  // namespace
