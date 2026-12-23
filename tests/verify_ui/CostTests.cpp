// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/verify_ui
// Role: Draws every node of every committed screen at its fullest and holds what it recorded to `nodeCost()`
//       (#561): the property that makes the budget check safe is that the estimate is never below the drawing.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-068 Declared worst-case draw cost
// LLM: Read include/mdux/medui/Cost.cppm first. A new component needs its fullest slot in `Fullest`; without one
//      it draws nothing, and the scenario fails on a kind that never drew rather than passing vacuously.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.image.schema;
import mdux.text.schema;
import mdux.medui.cost;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.trace;
import mdux.medui.viewport;
import mdux.tools.cli;
import mdux.tools.medui.package;
import mdux.tools.verify.artifacts;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms = mdux::medui;
namespace md = mdux::tools::medui;
namespace va = mdux::tools::verify;
using speclab::core::Assertions;

[[nodiscard]] std::string contentsOf(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(in.good(), "cannot read {}", path.generic_string());
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// The largest value of `digits` decimal digits, and no more than the fixed-point types hold.
[[nodiscard]] std::int64_t nines(std::size_t digits) {
    std::int64_t value = 0;
    for (std::size_t index = 0; index < std::min<std::size_t>(digits, 15); ++index) {
        value = value * 10 + 9;
    }
    return value;
}

/// The fullest slot of one node: every optional part present, every list at its bound.
struct Fullest {
    std::vector<ms::ReadingSlot>   readings{};
    std::vector<ms::ParameterSlot> parameters{};
    std::vector<ms::AlarmSlot>     alarms{};
    std::vector<ms::AlarmEntry>    entries{};
    std::vector<ms::StatusSlot>    statuses{};
    std::vector<ms::TextInputSlot> fields{};
    std::vector<ms::SignalSlot>    signals{};
    std::vector<ms::ViewportSlot>  viewports{};
    std::vector<ms::ChoiceSlot>    choices{};
    std::vector<ms::DateTimeSlot>  dates{};
    std::vector<ms::RangeSlot>     ranges{};
    std::vector<ms::SelectionSlot> selections{};
    std::vector<ms::ScalarSlot>    scalars{};
    std::vector<ms::ChartSlot>     charts{};
    std::deque<std::vector<ms::ChartPoint>> points{};
    std::vector<ms::TrendSlot>     trends{};
    std::vector<ms::DurationSlot>  durations{};
    std::deque<std::vector<ms::TrendSample>> history{};
    std::vector<ms::TrendEvent>    events{};
    std::vector<ms::TableSlot>     tables{};
    std::vector<ms::TableCell>     cells{};
    std::vector<std::int64_t>      values{};
    std::u32string                 text{};
    std::vector<ms::PatientSlot>   patients{};
    std::u32string                 patientName{};
    std::u32string                 patientIdentifier{};
    std::vector<float>             samples{};
    ms::SampleRing                 ring{};
    ms::WaterfallGrid              grid{};
    std::optional<ms::CivilTime>   now{};

    Fullest(const ms::CompiledNode& node, const mdux::text::TextPackage* words, std::uint32_t state) {
        if (const auto* numeric = std::get_if<ms::NumericDisplaySpec>(&node.payload)) {
            readings.push_back({node.id, numeric->pattern, nines(static_cast<std::size_t>(std::ranges::count(numeric->pattern, '#')))});
        } else if (std::holds_alternative<ms::ClockSpec>(node.payload)) {
            now = ms::CivilTime{2030, 12, 28, 23, 58, 58};
        } else if (const auto* message = std::get_if<ms::MessageSpec>(&node.payload)) {
            const mdux::text::TextMessage* laid = words == nullptr ? nullptr : words->findMessage(message->textKey);
            if (laid != nullptr) {
                for (const mdux::text::MessageSlot& slot : laid->slots) {
                    values.push_back(slot.kind == mdux::text::SlotKind::Variant ? static_cast<std::int64_t>(state % slot.variants)
                                                                                : nines(static_cast<std::size_t>(std::ranges::count(slot.pattern, '#'))));
                }
                readings.push_back({.nodeId = node.id, .rendering = {}, .value = 0, .values = values});
            }
        } else if (const auto* tile = std::get_if<ms::ParameterTileSpec>(&node.payload)) {
            const std::int64_t most = nines(static_cast<std::size_t>(std::ranges::count(tile->pattern, '#')));
            parameters.push_back({.nodeId = node.id, .rendering = tile->pattern, .value = most, .low = most, .high = most, .alarm = ms::AlarmPriority::High});
        } else if (const auto* alarm = std::get_if<ms::AlarmSpec>(&node.payload)) {
            for (std::size_t row = 0; row < alarm->maxRows; ++row) {
                entries.push_back({.priority = ms::AlarmPriority::High, .message = static_cast<std::uint16_t>((state + row) % alarm->messageKeys.size())});
            }
            alarms.push_back({.nodeId = node.id, .entries = entries});
        } else if (const auto* status = std::get_if<ms::StatusIndicatorSpec>(&node.payload)) {
            statuses.push_back({node.id, static_cast<std::uint32_t>(state % status->stateKeys.size())});
        } else if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&node.payload)) {
            statuses.push_back({node.id, static_cast<std::uint32_t>(state % device->stateKeys.size())});
        } else if (const auto* input = std::get_if<ms::TextInputSpec>(&node.payload)) {
            const char32_t glyph = input->charsetRanges.empty() ? U'0' : static_cast<char32_t>(input->charsetRanges.front().first);
            text.assign(static_cast<std::size_t>(input->maxLength), glyph);
            if (input->lines > 0) {
                // A line ends only at a line feed; nothing wraps.
                const auto cells_ = static_cast<std::size_t>(ms::textLineCells(input->maxLength, input->lines));
                for (std::size_t at = cells_; at < text.size(); at += cells_ + 1) {
                    text[at] = U'\n';
                }
            }
            fields.push_back({node.id, text, text.size()});
        } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node.payload); choice != nullptr && choice->kind == ms::ChoiceKind::Checklist) {
            // A tick records more than an empty box, so every item is ticked (#535).
            static constexpr std::array<std::optional<bool>, ms::maxChoiceOptions> ticked{true, true, true, true, true, true, true, true};
            choices.push_back({.nodeId = node.id, .checked = std::span{ticked}.first(choice->keys.size())});
        } else if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&node.payload)) {
            choices.push_back({node.id, static_cast<std::uint32_t>(state % selector->regions.size())});
        } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node.payload)) {
            choices.push_back({node.id, static_cast<std::uint32_t>(state % ms::valueCount(*choice))});
        } else if (const auto* range = std::get_if<ms::RangeSpec>(&node.payload)) {
            ms::RangeSlot slot{node.id, range->maximum, std::nullopt};
            if (range->kind == ms::RangeKind::RangeSlider) {
                slot.upper = range->maximum;
            }
            ranges.push_back(slot);
        } else if (const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload)) {
            const std::uint32_t all = (1U << selection->maxSelected) - 1U;
            selections.push_back({.nodeId   = node.id,
                                  .selected = selection->mode == ms::SelectionMode::Multiple ? all : 1U << (state % selection->keys.size()),
                                  .open     = selection->kind == ms::SelectionKind::Dropdown});
        } else if (const auto* scalar = std::get_if<ms::ScalarSpec>(&node.payload)) {
            scalars.push_back({node.id, scalar->maximum});
        } else if (const auto* trend = std::get_if<ms::ChartSpec>(&node.payload); trend != nullptr && trend->kind == ms::ChartKind::TrendChart) {
            // Every sample measured and joined, every event row used, and a span that crosses a midnight, so
            // that both dates are written.
            const std::int64_t span = trend->xMaximum - trend->xMinimum;
            const std::int64_t endS = ms::maxTrendSpanS;
            ms::TrendSlot      slot{.nodeId = node.id, .window = {.endS = endS, .end = {.year = 2028, .month = 9, .day = 28, .hour = 0, .minute = 58, .second = 58}}};
            for (std::uint8_t series = 0; series < trend->series; ++series) {
                auto& held = history.emplace_back();
                for (std::size_t index = 0; index < trend->maxPoints; ++index) {
                    const float value = static_cast<float>(index % 2 == 0 ? trend->yMaximum : trend->yMinimum)
                                        / static_cast<float>(std::pow(10.0, trend->yFractionDigits));
                    held.push_back({.atS   = endS - span + span * static_cast<std::int64_t>(index) / static_cast<std::int64_t>(std::max<std::size_t>(trend->maxPoints, 2) - 1),
                                    .value = value,
                                    .state = ms::TrendState::Measured});
                }
                slot.series[series] = held;
            }
            for (std::size_t event = 0; !trend->markerKeys.empty() && event < ms::maxTrendEvents; ++event) {
                events.push_back({.atS = endS - span + static_cast<std::int64_t>(event), .marker = static_cast<std::uint8_t>((state + event) % trend->markerKeys.size())});
            }
            slot.events = events;
            trends.push_back(slot);
        } else if (const auto* duration = std::get_if<ms::DurationSpec>(&node.payload)) {
            // Stopped adds a mark, expired a mark and a frame: both are reached, beside the running display.
            const bool counting = duration->kind == ms::DurationKind::Countdown;
            const auto run      = state % 3 == 0              ? ms::DurationRun::Running
                                  : state % 3 == 1            ? ms::DurationRun::Stopped
                                  : counting                  ? ms::DurationRun::Expired
                                                              : ms::DurationRun::Stopped;
            durations.push_back({.nodeId       = node.id,
                                 .meaning      = ms::meaningOf(duration->kind),
                                 .run          = run,
                                 .milliseconds = run == ms::DurationRun::Expired ? 0 : ms::maxDurationSeconds(duration->format) * 1000});
        } else if (const auto* chart = std::get_if<ms::ChartSpec>(&node.payload)) {
            const bool        bars  = chart->kind == ms::ChartKind::BarChart;
            const std::size_t count = bars ? chart->categoryKeys.size() : chart->maxPoints;
            const auto scaled = [](std::int64_t value, std::uint8_t digits) { return static_cast<float>(static_cast<double>(value) / std::pow(10.0, digits)); };
            const float left  = scaled(chart->xMinimum, chart->xFractionDigits);
            const float right = scaled(chart->xMaximum, chart->xFractionDigits);
            for (std::uint8_t series = 0; series < chart->series; ++series) {
                auto& held = points.emplace_back();
                for (std::size_t index = 0; index < count; ++index) {
                    // Two ends of the y axis in turn, so that every segment of a line has a length.
                    const float x = bars ? 0.0F : left + (right - left) * static_cast<float>(index) / static_cast<float>(count);
                    held.push_back({x, scaled(index % 2 == 0 ? chart->yMaximum : chart->yMinimum, chart->yFractionDigits), true});
                }
                charts.push_back({node.id, series, held});
            }
        } else if (const auto* table = std::get_if<ms::TableSpec>(&node.payload)) {
            for (std::size_t row = 0; row < table->maxRows; ++row) {
                for (std::size_t column = 0; column < ms::tableColumns(*table); ++column) {
                    std::int64_t value = 0;
                    if (table->columnKinds[column] == ms::CellKind::Numeric) {
                        value = nines(static_cast<std::size_t>(std::ranges::count(table->templatePatterns[ms::tableNumericIndex(*table, column)], '#')));
                    } else {
                        const auto keys = table->columnKinds[column] == ms::CellKind::Text ? table->textKeys : table->stateKeys;
                        value           = static_cast<std::int64_t>((state + row) % keys.size());
                    }
                    cells.push_back({value, static_cast<std::uint8_t>(1)});
                }
            }
            tables.push_back({.nodeId = node.id, .cells = cells, .rows = table->maxRows});
        } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node.payload)) {
            const std::int64_t value = date->kind == ms::DateTimeKind::TimePicker
                                           ? 2300
                                           : date->minDate.year * 10'000LL + date->minDate.month * 100LL + date->minDate.day;
            if (const auto slot = ms::dateTimeSlot(*date, node.id, value)) {
                dates.push_back(*slot);
            }
        } else if (const auto* trace = std::get_if<ms::SignalTraceSpec>(&node.payload)) {
            for (std::size_t index = 0; index < ms::maxSamplesPerTrace; ++index) {
                samples.push_back(index % 2 == 0 ? 1.0F : -1.0F);
            }
            ring = {samples, 0, samples.size()};
            signals.push_back({trace->streamSource, &ring, {-1.0F, 1.0F, 1}});
        } else if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&node.payload)) {
            // Every cell of every value filled, unconfirmed so that the status word is drawn with them (#547).
            ms::PatientSlot slot{.nodeId = node.id, .name = {}, .identifier = {}, .dateOfBirth = std::nullopt, .confirmed = state % 2 == 1};
            for (const ms::PatientColumn& column : banner->columns) {
                if (column.field == ms::PatientField::DateOfBirth) {
                    slot.dateOfBirth = ms::CivilDate{.year = 2000, .month = 12, .day = 28};
                    continue;
                }
                auto& held = column.field == ms::PatientField::Name ? patientName : patientIdentifier;
                held.assign(column.cells, static_cast<char32_t>(column.charsetRanges.back().first));
                (column.field == ms::PatientField::Name ? slot.name : slot.identifier) = held;
            }
            patients.push_back(slot);
        } else if (const auto* viewport = std::get_if<ms::VulkanViewportSpec>(&node.payload)) {
            samples.assign(ms::maxWaterfallRows * ms::maxWaterfallBins, 0.5F);
            grid = {samples, ms::maxWaterfallBins, 0, ms::maxWaterfallRows};
            viewports.push_back({viewport->streamSource, &grid, {0.0F, 1.0F, {0, 0, 0, 255}, {255, 255, 255, 255}}});
        }
    }
    Fullest(const Fullest&) = delete;
};

/// What one node of `screen` records on its own in `locale`, at its fullest, with the states `interaction` and
/// `quality` over it; nothing when the runtime refuses that combination.
struct Drawn {
    std::uint32_t vertices{0};
    std::uint32_t indices{0};
    std::uint32_t commands{0};
};

[[nodiscard]] std::expected<Drawn, ms::ScreenError> drawAlone(const ms::ScreenPackage& screen,
                                                             const ms::CompiledNode&  node,
                                                             const va::LocaleAssets*  locale,
                                                             std::uint32_t            state,
                                                             std::uint8_t             interaction,
                                                             std::uint8_t             quality) {
    ms::ScreenPackage only = screen;
    // One node is drawn, at its fullest: the list of values a whole frame must bind (ADR-094) does not describe that
    // frame, so it is held off in this copy, as the verifier holds it off in its own.
    only.requiredSlots = {};
    // A drawer and what it holds draw only while it is open (#534): the drawer is bound so, its content freed.
    // What a page or a step holds draws only while that one is shown (#532, #535), so it is freed too.
    ms::CompiledNode alone  = node;
    const bool       drawer = std::holds_alternative<ms::DrawerSpec>(node.payload);
    alone.page              = drawer && node.page.inDrawer() ? ms::PageRef{.owner = 1, .child = ms::drawerChild} : ms::PageRef{};
    only.nodes = {&alone, 1};
    only.budget            = {.maxVertices = 60'000, .maxIndices = 120'000, .maxCommands = 8};
    // The focus tables name nodes this one-node screen does not have; drawing reads none of them.
    // The one-node screen approves the one locale it is drawn in, so that a set of one proves it.
    std::array<ms::TextPackageApproval, 1> approved{};
    ms::LocaleBinding                      text;
    if (locale != nullptr) {
        const auto approval = std::ranges::find(only.approvedTextPackages, locale->locale, &ms::TextPackageApproval::locale);
        Assertions::require(approval != only.approvedTextPackages.end(), "the locale is approved for '{}'", node.id);
        approved[0]                = *approval;
        only.approvedTextPackages = approved;
        auto made = ms::TextBinding::create(
            only, locale->font, locale->text, std::as_bytes(std::span{locale->textJson}), locale->runs, locale->rolePointers());
        Assertions::require(made.has_value(), "the text binds for '{}'", node.id);
        text = mdux::spec::localeOf(only, *made);
    }
    const Fullest full{node, locale == nullptr ? nullptr : &locale->text, state};


    std::vector<ms::StateSlot> states;
    if ((interaction != 0 && ms::hasInteraction(node.payload)) || (quality != 0 && ms::hasQuality(node.payload))) {
        states.push_back({.nodeId      = node.id,
                          .interaction = ms::hasInteraction(node.payload) ? interaction : std::uint8_t{0},
                          .quality     = ms::hasQuality(node.payload) ? quality : std::uint8_t{0}});
    } else if (screen.requiresStatedQuality && ms::hasQuality(node.payload)) {
        states.push_back({.nodeId = node.id});
    }

    const auto bound = [&node](auto made) {
        Assertions::require(made.has_value(), "the fullest slot of '{}' binds: {}", node.id, made.has_value() ? "" : ms::describe(made.error()));
        return std::move(*made);
    };
    const auto signals    = bound(ms::SignalBinding::create(only, full.signals));
    const auto viewports  = bound(ms::ViewportBinding::create(only, full.viewports));
    const auto readings   = bound(ms::ReadingBinding::create(only, full.readings, full.now ? &*full.now : nullptr, "Theme.Colors.Title"));
    const auto statuses   = bound(ms::StatusBinding::create(only, full.statuses));
    const auto fields     = bound(ms::TextInputBinding::create(only, full.fields));
    const auto marked     = bound(ms::StateBinding::create(only, states));
    // A `RegionSelector` is drawn only over its picture (#549), so that is bound.
    std::optional<va::ImageAssets> picture;
    ms::ImageBinding               image;
    if (std::holds_alternative<ms::RegionSelectorSpec>(node.payload)) {
        std::vector<mdux::tools::cli::Diagnostic> diagnostics;
        picture = va::loadImage(screen.approvedImagePackages.front(), std::filesystem::path{MDUX_REPO_ROOT} / "generated", diagnostics);
        Assertions::require(picture.has_value(), "the picture of '{}' loads", node.id);
        image = bound(ms::ImageBinding::create(only, picture->image, std::as_bytes(std::span{picture->imageJson}), picture->pixels));
    }
    const auto choices    = bound(ms::ChoiceBinding::create(only, full.choices));
    const auto ranges     = bound(ms::RangeBinding::create(only, full.ranges));
    const auto selections = bound(ms::SelectionBinding::create(only, full.selections));
    const auto scalars    = bound(ms::ScalarBinding::create(only, full.scalars));
    const auto charts     = bound(ms::ChartBinding::create(only, full.charts));
    const auto trends     = bound(ms::TrendBinding::create(only, full.trends));
    const auto durations  = bound(ms::DurationBinding::create(only, full.durations));
    const auto tables     = bound(ms::TableBinding::create(only, full.tables));
    const auto dates      = bound(ms::DateTimeBinding::create(only, full.dates, locale == nullptr ? std::string_view{} : std::string_view{locale->text.locale}));
    const auto parameters = bound(ms::ParameterBinding::create(only, full.parameters));
    const auto alarms     = bound(ms::AlarmBinding::create(only, full.alarms));
    const auto patients   = bound(ms::PatientBinding::create(only, full.patients));

    const std::array<ms::PageSlot, 1> open{ms::PageSlot{.nodeId = node.id, .page = 0}};
    const auto pages = bound(ms::PageBinding::create(only, drawer ? std::span<const ms::PageSlot>{open} : std::span<const ms::PageSlot>{}));

    // A notice is drawn only while one is posted (#536): one is, and shown at full opacity.
    std::array<std::uint32_t, ms::maxNoticeQueue> noticeStorage{};
    ms::NoticeQueue                               notices;
    if (const auto* toast = std::get_if<ms::ToastSpec>(&node.payload)) {
        notices = bound(ms::NoticeQueue::create(only, node.id, std::span{noticeStorage}.first(toast->queue)));
        Assertions::require(notices.post(state % static_cast<std::uint32_t>(toast->messageKeys.size()), 0).has_value(), "'{}' takes a notice", node.id);
    }

    // A confirmation is drawn most fully mid-gesture (#540): idle, armed, held or dragged, in turn.
    ms::ConfirmView confirm;
    if (const auto* action = std::get_if<ms::ConfirmSpec>(&node.payload); action != nullptr && state % 4 != 0) {
        const ms::ConfirmPhase phase = action->mode == ms::ConfirmMode::TwoStep ? ms::ConfirmPhase::Armed
                                       : action->mode == ms::ConfirmMode::HoldToConfirm ? ms::ConfirmPhase::Holding
                                                                                        : ms::ConfirmPhase::Sliding;
        confirm = {.screenId = only.id, .nodeId = node.id, .phase = phase,
                   .progress = phase == ms::ConfirmPhase::Armed ? 0U : (state % 4 - 1) * 500};
    }

    // A lock is drawn most fully mid-gesture (#548): locked, then held, ready or dragged, in turn.
    ms::LockView unlocking;
    if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node.payload); lock != nullptr && state % 4 != 0) {
        const ms::LockPhase phase = lock->unlock == ms::UnlockGesture::SlideToUnlock ? ms::LockPhase::Sliding
                                    : state % 4 == 1                                 ? ms::LockPhase::Holding
                                                                                     : ms::LockPhase::Ready;
        unlocking = {.screen = ms::lockScreenKey(only.id), .phase = phase, .progress = ms::unlockProgressFull};
    }

    std::vector<mdux::draw::UiVertex>    vertices(only.budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(only.budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(only.budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, only.budget);
    Assertions::require(list.has_value(), "the draw storage is usable");
    const auto frame = ms::render(only, *list, text, image, signals, readings, statuses, fields, viewports, {}, marked, choices, ranges, selections, scalars,
                                  charts, tables, {}, dates, {.reducedMotion = true}, alarms, parameters, pages, notices, confirm, {}, {}, {}, {}, {}, trends, durations, patients, ms::LockBinding{}.operatingAs(only.role), unlocking);
    if (!frame.has_value()) {
        return std::unexpected{frame.error()};
    }
    return Drawn{static_cast<std::uint32_t>(list->vertices().size()),
                 static_cast<std::uint32_t>(list->indices().size()),
                 static_cast<std::uint32_t>(list->commands().size())};
}

const mdux::spec::Register theEstimateIsNeverBelowTheDrawing{
    "No node of a committed screen draws more than its declared worst case, in any locale or state (#561)",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-draw-cost")
            .Given("every committed screen, node by node, with the fullest value its kind takes", [] {})
            .When("each is drawn in every approved locale under every state mark", [] {})
            .Then("what is recorded never exceeds nodeCost(), and every kind has drawn something", [] {
                mdux::spec::Checks              checks;
                const std::filesystem::path     root{MDUX_REPO_ROOT};
                std::map<std::string_view, std::uint32_t> drawnKinds;
                std::set<std::string>           kinds;
                std::size_t                     screens = 0;
                for (const auto& entry : std::filesystem::directory_iterator{root / "generated/screen"}) {
                    const auto read = md::readPackage(contentsOf(entry.path() / "package.json"), "package.json");
                    Assertions::require(read.ok(), "{} reads", entry.path().filename().string());
                    const ms::ScreenPackage screen = read.document.package();
                    ++screens;
                    checks.expect(ms::budgetHolds(screen), std::format("{}: the declared budget holds the worst case", screen.id));

                    std::vector<std::unique_ptr<va::LocaleAssets>> locales;
                    for (const ms::TextPackageApproval& approval : screen.approvedTextPackages) {
                        std::vector<mdux::tools::cli::Diagnostic> diagnostics;
                        auto loaded = va::loadLocale(approval, screen.fontSheet, root / "generated", diagnostics);
                        Assertions::require(loaded.has_value(), "{}: the locale assets load", screen.id);
                        locales.push_back(std::make_unique<va::LocaleAssets>(std::move(*loaded)));
                    }
                    if (locales.empty()) {
                        locales.push_back(nullptr);
                    }
                    for (const ms::CompiledNode& node : screen.nodes) {
                        const std::string kind{ms::kindName(node)};
                        kinds.insert(kind);
                        const mdux::draw::PrimitiveCost estimate = ms::nodeCost(node);
                        // Enough variants to show each word, state and message of a closed list.
                        for (const auto& locale : locales) {
                            for (std::uint32_t state = 0; state < 8; ++state) {
                                for (const auto& [interaction, quality] : {std::pair{0, 0}, std::pair{1, 1}, std::pair{2, 2}, std::pair{3, 3}, std::pair{4, 1}, std::pair{5, 3}}) {
                                    const auto drawn = drawAlone(screen,
                                                                 node,
                                                                 locale.get(),
                                                                 state,
                                                                 static_cast<std::uint8_t>(interaction),
                                                                 static_cast<std::uint8_t>(quality));
                                    if (!drawn.has_value()) {
                                        // A mark the node is too small or too close in colour to show is refused whole.
                                        checks.expect(drawn.error() == ms::ScreenError::StateNotLegible || drawn.error() == ms::ScreenError::StateNodeTooSmall,
                                                      std::format("{}/{}: refused with '{}'", screen.id, node.id, ms::describe(drawn.error())));
                                        continue;
                                    }
                                    if (drawn->vertices > 0) {
                                        drawnKinds[ms::kindName(node)] = std::max(drawnKinds[ms::kindName(node)], drawn->vertices);
                                    }
                                    checks.expect(drawn->vertices <= estimate.vertices && drawn->indices <= estimate.indices
                                                      && drawn->commands <= estimate.commands,
                                                  std::format("{}/{} ({}) draws {}/{}/{} above its estimate {}/{}/{}",
                                                              screen.id,
                                                              node.id,
                                                              kind,
                                                              drawn->vertices,
                                                              drawn->indices,
                                                              drawn->commands,
                                                              estimate.vertices,
                                                              estimate.indices,
                                                              estimate.commands));
                                }
                            }
                        }
                    }
                }
                for (const std::string& kind : kinds) {
                    // An image is drawn only with its image package bound, which this scenario does not do.
                    checks.expect(kind == "Image" || drawnKinds.contains(kind), std::format("a {} drew something", kind));
                }
                checks.expect(screens > 30, std::format("the committed screens were found, got {}", screens));
                checks.raise();
            })
            .Execute();
    }};

}  // namespace
