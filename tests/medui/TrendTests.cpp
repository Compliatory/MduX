// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for a `TrendChart` (#544) over the committed `trend-panel` screen: a gap is not drawn,
//       every binding that is not a history of the span is refused, and the compiled axis is re-derived.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-079 Trend charts over a host-supplied time axis
// LLM: the recorded quads are compared with those of the unbound frame. Columns with no data must gain none:
//      that is the safety property, so never relax the window the gap case inspects.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.generated.screen_trend_panel;
import mdux.medui.reading;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms   = mdux::medui;
namespace draw = mdux::draw;
using speclab::core::Assertions;

constexpr std::int64_t endS = 1'000'000;
constexpr ms::CivilTime end{.year = 2026, .month = 3, .day = 5, .hour = 1, .minute = 30, .second = 0};

[[nodiscard]] std::string read(std::string_view relative) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

[[nodiscard]] const ms::ScreenPackage& panel() {
    return mdux::medui::generated::screen_trend_panel::screen;
}

[[nodiscard]] const ms::ChartSpec& chartOf(const ms::ScreenPackage& screen, std::string_view id) {
    const ms::CompiledNode* node = screen.find(id);
    Assertions::require(node != nullptr, "{} is on the screen", id);
    const auto* spec = std::get_if<ms::ChartSpec>(&node->payload);
    Assertions::require(spec != nullptr, "{} is a chart", id);
    return *spec;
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

[[nodiscard]] Frame render(const ms::ScreenPackage& screen, const ms::TextBinding& text, const ms::TrendBinding& trends) {
    std::vector<draw::UiVertex>    vertices(screen.budget.maxVertices);
    std::vector<draw::Index>       indices(screen.budget.maxIndices);
    std::vector<draw::DrawCommand> commands(screen.budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, screen.budget);
    Assertions::require(list.has_value(), "the draw list is made");
    const auto drawn = ms::render(screen, *list, mdux::spec::localeOf(screen, text), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, trends);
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

/// What a bound frame records that the unbound one does not, inside the plot's rows.
[[nodiscard]] std::vector<std::pair<double, double>> addedAcross(const Frame& bound, const Frame& bare, ms::NodeRect plot) {
    std::vector<std::pair<double, double>> spans;
    for (const Quad& quad : bound.quads) {
        if (std::ranges::contains(bare.quads, quad)) {
            continue;
        }
        const auto [left, right] = std::ranges::minmax(quad | std::views::keys);
        const auto [top, bottom] = std::ranges::minmax(quad | std::views::values);
        if (bottom > plot.y && top < plot.y + plot.height) {
            spans.emplace_back(left, right);
        }
    }
    return spans;
}

/// Samples every ten minutes of the four hours of `vitals`, at 100.
[[nodiscard]] std::vector<ms::TrendSample> history() {
    std::vector<ms::TrendSample> samples;
    for (std::int64_t step = 0; step <= 24; ++step) {
        samples.push_back({.atS = endS - 14400 + step * 600, .value = 100.0F, .state = ms::TrendState::Measured});
    }
    return samples;
}

[[nodiscard]] ms::TrendSlot slotOf(std::span<const ms::TrendSample> samples, std::span<const ms::TrendEvent> events = {}) {
    ms::TrendSlot slot{.nodeId = "vitals", .window = {.endS = endS, .end = end}, .events = events};
    slot.series[0] = samples;
    return slot;
}

const mdux::spec::Register trendGapDrawnAsGap{
    "trend-gap-drawn-as-gap",
    "evidence-unit",
    [] {
        return speclab::Test("trend-gap-drawn-as-gap")
            .Given("a history with two samples stated missing, and one with nothing written for half an hour", [] {})
            .When("it is drawn", [] {})
            .Then("no quad of the data lies in either stretch, which the whole history crosses",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text = words.bind(panel());
                      const ms::ChartSpec& spec = chartOf(panel(), "vitals");
                      const Frame        bare = render(panel(), text, {});
                      Assertions::require(!bare.error.has_value(), "the unbound screen draws");

                      std::vector<ms::TrendSample> holed = history();
                      holed[6].state                     = ms::TrendState::Missing;
                      holed[7].state                     = ms::TrendState::Missing;
                      holed.erase(holed.begin() + 15, holed.begin() + 18);  // 30 minutes and more apart, over max_interval
                      const auto column = [&](std::int64_t step) {
                          return static_cast<double>(ms::trendColumn(spec, step * 600));
                      };
                      const double reach = ms::chartMarkerSize / 2 + 2;

                      const auto drawn = [&](const std::vector<ms::TrendSample>& samples) {
                          const std::array slots{slotOf(samples)};
                          const auto       bound = ms::TrendBinding::create(panel(), slots);
                          Assertions::require(bound.has_value(), "the history binds");
                          const Frame frame = render(panel(), text, *bound);
                          Assertions::require(!frame.error.has_value(), "the history draws");
                          return addedAcross(frame, bare, spec.plot);
                      };
                      const auto whole = drawn(history());
                      const auto split = drawn(holed);
                      for (const auto& [from, to] : std::array{std::pair{5, 8}, std::pair{14, 18}}) {
                          const double low  = column(from) + reach;
                          const double high = column(to) - reach;
                          Assertions::require(low < high, "the stretch is wide enough to be seen");
                          const auto crosses = [&](const std::pair<double, double>& span) {
                              return span.second > low && span.first < high;
                          };
                          checks.expect(std::ranges::any_of(whole, crosses), std::format("the whole history crosses {}-{}", from, to));
                          checks.expect(std::ranges::none_of(split, crosses), std::format("nothing is drawn between samples {} and {}", from, to));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register trendMarkerOutsideSpan{
    "trend-marker-outside-span",
    "evidence-unit",
    [] {
        return speclab::Test("trend-marker-outside-span")
            .Given("an event a second before the left edge, and one a second after the right edge", [] {})
            .When("it is bound, and when a host rewrites an accepted event that way", [] {})
            .Then("both are refused; nothing is moved to the edge",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         samples = history();
                      for (const std::int64_t at : {endS - 14401, endS + 1}) {
                          const std::array events{ms::TrendEvent{.atS = at, .marker = 0}};
                          const std::array slots{slotOf(samples, events)};
                          const auto       bound = ms::TrendBinding::create(panel(), slots);
                          checks.expect(!bound.has_value() && bound.error() == ms::ScreenError::TrendEventOutsideSpan,
                                        std::format("an event at {} is refused", at));
                      }
                      const std::array edges{ms::TrendEvent{.atS = endS - 14400, .marker = 0}, ms::TrendEvent{.atS = endS, .marker = 1}};
                      std::array       events{edges};
                      const std::array slots{slotOf(samples, events)};
                      const auto       bound = ms::TrendBinding::create(panel(), slots);
                      Assertions::require(bound.has_value(), "an event on either edge is inside the span");
                      const Words words{"en-us"};
                      const auto  text = words.bind(panel());
                      checks.expect(!render(panel(), text, *bound).error.has_value(), "and draws");
                      events[1].atS = endS + 1;
                      checks.expect(render(panel(), text, *bound).error.has_value(), "the frame rereads the host's storage and refuses");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register trendRefusals{
    "A history that is not one of the span is refused by name",
    "evidence-unit",
    [] {
        return speclab::Test("medui-trend-refusals")
            .Given("slots with one fault each", [] {})
            .When("they are bound", [] {})
            .Then("each is refused whole",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&](std::span<const ms::TrendSlot> slots, ms::ScreenError expected, std::string_view what) {
                          const auto bound = ms::TrendBinding::create(panel(), slots);
                          checks.expect(!bound.has_value() && bound.error() == expected,
                                        std::format("{}: {}", what, bound.has_value() ? std::string_view{"bound"} : ms::describe(bound.error())));
                      };
                      const auto one = [&](const ms::TrendSlot& slot, ms::ScreenError expected, std::string_view what) {
                          const std::array slots{slot};
                          refused(slots, expected, what);
                      };
                      const auto good    = history();
                      const auto faulted = [&](auto&& change) {
                          auto samples = history();
                          change(samples);
                          return samples;
                      };
                      using S = std::vector<ms::TrendSample>;
                      const auto sample = [&](auto&& change, ms::ScreenError expected, std::string_view what) {
                          const auto samples = faulted(change);
                          one(slotOf(samples), expected, what);
                      };
                      sample([](S& s) { s[3].value = std::numeric_limits<float>::quiet_NaN(); }, ms::ScreenError::NonFiniteTrendSample, "not a number");
                      sample([](S& s) { s[3].value = std::numeric_limits<float>::infinity(); }, ms::ScreenError::NonFiniteTrendSample, "infinite");
                      sample([](S& s) { s[3].atS = s[2].atS - 1; }, ms::ScreenError::UnorderedTrendSamples, "decreasing time");
                      sample([](S& s) { s[3].atS = s[2].atS; }, ms::ScreenError::UnorderedTrendSamples, "one instant twice");
                      sample([](S& s) { s[3].state = ms::TrendState::Unstated; }, ms::ScreenError::UnstatedTrendSample, "an unstated sample");
                      sample([](S& s) { s[0].atS -= 1; }, ms::ScreenError::TrendSampleOutsideSpan, "before the left edge");
                      sample([](S& s) { s.back().atS += 1; }, ms::ScreenError::TrendSampleOutsideSpan, "after the right edge");
                      sample(
                          [](S& s) {
                              while (s.size() <= 64) {
                                  s.push_back(s.back());
                              }
                          },
                          ms::ScreenError::TrendTooManyPoints,
                          "more than max_points");

                      const auto event = [&](std::vector<ms::TrendEvent> events, ms::ScreenError expected, std::string_view what) {
                          one(slotOf(good, events), expected, what);
                      };
                      event({{.atS = endS, .marker = 3}}, ms::ScreenError::UnknownTrendMarker, "a marker the chart does not declare");
                      event({{.atS = endS, .marker = 0}, {.atS = endS - 1, .marker = 1}}, ms::ScreenError::UnorderedTrendEvents, "events out of order");
                      event({{.atS = endS, .marker = 0}, {.atS = endS, .marker = 0}}, ms::ScreenError::DuplicateTrendEvent, "one event twice");
                      event(std::vector<ms::TrendEvent>(5, ms::TrendEvent{.atS = endS}), ms::ScreenError::TrendTooManyEvents, "five events");

                      ms::TrendSlot slot = slotOf(good);
                      slot.window.endS   = -1;
                      one(slot, ms::ScreenError::InvalidTrendWindow, "no right edge");
                      slot            = slotOf(good);
                      slot.window.end = {};
                      one(slot, ms::ScreenError::InvalidTrendWindow, "no civil time");
                      slot           = slotOf(good);
                      slot.series[2] = good;
                      one(slot, ms::ScreenError::TrendSeriesOutOfRange, "a third series of two");
                      slot        = slotOf(good);
                      slot.nodeId = "caption";
                      one(slot, ms::ScreenError::UnknownTrendNode, "a node that is no trend");
                      const std::array twice{slotOf(good), slotOf(good)};
                      refused(twice, ms::ScreenError::DuplicateTrendSlot, "one node twice");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register trendStale{
    "A binding is read again each frame, and a slot retargeted after it is refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-trend-stale")
            .Given("an accepted binding over host storage", [] {})
            .When("the host rewrites a sample, or the slot's node", [] {})
            .Then("the frame is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text    = words.bind(panel());
                      auto               samples = history();
                      std::array         slots{slotOf(samples)};
                      const auto         bound = ms::TrendBinding::create(panel(), slots);
                      Assertions::require(bound.has_value(), "the history binds");
                      checks.expect(!render(panel(), text, *bound).error.has_value(), "it draws");
                      samples[3].value = std::numeric_limits<float>::quiet_NaN();
                      checks.expect(render(panel(), text, *bound).error == ms::ScreenError::NonFiniteTrendSample, "a rewritten sample is read");
                      samples[3].value   = 100.0F;
                      slots[0].nodeId    = "temperature";
                      checks.expect(render(panel(), text, *bound).error.has_value(), "another node is not what was approved");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register trendAxis{
    "The compiled axis is re-derived by validate(), and every locale's times and dates fit it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-trend-axis")
            .Given("the committed screen and its four locales", [] {})
            .When("a tick, a label box or the plot is moved, and the locales' messages are measured", [] {})
            .Then("validate() refuses each move, and no message is wider than its box",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(panel().validate().has_value(), "the committed screen validates");
                      const ms::CompiledNode& node = *panel().find("vitals");
                      const ms::ChartSpec&    spec = chartOf(panel(), "vitals");
                      const auto              fails = [&](const ms::ChartSpec& changed, std::string_view what) {
                          ms::CompiledNode moved = node;
                          moved.payload          = changed;
                          const std::array  nodes{moved};
                          ms::ScreenPackage screen = panel();
                          screen.nodes             = nodes;
                          checks.expect(!screen.validate().has_value(), std::string{what});
                      };
                      const auto tick = [&](auto&& change, std::string_view what) {
                          std::vector<ms::ChartTick> ticks{spec.xTicks.begin(), spec.xTicks.end()};
                          change(ticks);
                          ms::ChartSpec changed = spec;
                          changed.xTicks        = ticks;
                          fails(changed, what);
                      };
                      using T = std::vector<ms::ChartTick>;
                      tick([](T& t) { t[1].position += 1; }, "a tick moved");
                      tick([](T& t) { t[1].value += 60; }, "a tick at another time");
                      tick([](T& t) { t[1].label.x += 1; }, "a label box off centre");
                      tick([](T& t) { t.pop_back(); }, "a tick left out");
                      ms::ChartSpec changed = spec;
                      changed.plot.x += 1;
                      fails(changed, "a plot that is not the node's");
                      changed            = spec;
                      changed.labelWidth = 0;
                      fails(changed, "no label width");
                      changed              = spec;
                      changed.maxIntervalS = 0;
                      fails(changed, "no join limit");
                      changed          = spec;
                      changed.xMinimum = std::numeric_limits<std::int64_t>::min();
                      fails(changed, "a span too large to negate");

                      for (const std::string_view locale : {"en-us", "fr-fr", "ru-ru", "vi-vn"}) {
                          const Words words{locale};
                          for (const std::string_view id : {"vitals", "temperature"}) {
                              const ms::ChartSpec& chart = chartOf(panel(), id);
                              const auto*          date  = words.text.findMessage(ms::clockMessageId(ms::ClockFormat::DateAbbreviated));
                              checks.expect(date != nullptr && std::cmp_less_equal(date->width, chart.dateWidth),
                                            std::format("{} date fits {}", locale, id));
                              if (ms::localeResolved(chart.timeFormat)) {
                                  const auto* time = words.text.findMessage(ms::clockMessageId(chart.timeFormat));
                                  checks.expect(time != nullptr && std::cmp_less_equal(time->width, chart.labelWidth),
                                                std::format("{} time fits {}", locale, id));
                              }
                          }
                          const auto text = words.bind(panel());
                          const auto samples = history();
                          const std::array events{ms::TrendEvent{.atS = endS - 7200, .marker = 2}};
                          const std::array slots{slotOf(samples, events)};
                          const auto       bound = ms::TrendBinding::create(panel(), slots);
                          Assertions::require(bound.has_value(), "the history binds");
                          checks.expect(!render(panel(), text, *bound).error.has_value(), std::format("{} draws it", locale));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register trendDirection{
    "A time axis does not mirror: later is to the right in the right-to-left arrangement too",
    "evidence-unit",
    [] {
        return speclab::Test("medui-trend-direction")
            .Given("the right-to-left arrangement of the screen", [] {})
            .When("its columns are asked", [] {})
            .Then("time still runs from left to right, and the plot only moved",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         rtl = panel().variant(ms::LayoutDirection::RightToLeft);
                      Assertions::require(rtl.has_value(), "the screen has a right-to-left arrangement");
                      for (const std::string_view id : {"vitals", "temperature"}) {
                          const ms::ChartSpec& left  = chartOf(panel(), id);
                          const ms::ChartSpec& right = chartOf(*rtl, id);
                          checks.expect(left.plot.width == right.plot.width && left.xMinimum == right.xMinimum && left.xMaximum == right.xMaximum,
                                        std::format("{} keeps its span", id));
                          checks.expect(ms::trendColumn(right, 0) < ms::trendColumn(right, 3600), std::format("{} is not mirrored", id));
                          checks.expect(ms::trendColumn(right, 3600) - ms::trendColumn(right, 0) == ms::trendColumn(left, 3600) - ms::trendColumn(left, 0),
                                        std::format("{} keeps its scale", id));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
