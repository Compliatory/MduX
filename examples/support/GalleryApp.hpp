// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — examples/support
// Role: The component gallery's host: what each page holds, how input changes it and how a frame is recorded (#516).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-018 Bounded input, application update order and action policy
// Compliance: ADR-019 The windowed presentation and input adapter
// Compliance: ADR-059 Screens, layers and navigation (page changes follow the gallery product graph, #529)
// LLM: Read PanelReplay.hpp first: its `PanelHost` operates a page's controls. This adds the data a page reads
//      and the shell's own controls. The window, the checks and the headless renderer all drive this one host.
//
// A frame is two compiled screens recorded one after the other: `gallery-shell` in the top band and one
// page under it, which leaves that band empty. Screens and navigation (A7) are not delivered, so page
// switching is this file's, and nothing here claims to be a navigation mechanism.
//
// **Every value is demonstration data.** Nothing a press resolves to is executed: it is logged.
//
// ## Include order
//
// After `import std;`, `import mdux.core.result;`, `import mdux.core.units;`, `import mdux.draw;`,
// `import mdux.font.schema;`, `import mdux.image.schema;`, `import mdux.text.schema;`,
// `import mdux.theme.schema;`, `import mdux.medui.field;`, `import mdux.medui.input;`,
// `import mdux.medui.reading;`, `import mdux.medui.schema;`, `import mdux.medui.screen;`,
// `import mdux.medui.scenario;`, `import mdux.medui.trace;`, `import mdux.medui.viewport;`,
// `#include "MonitorFrame.hpp"` (for `FrameStorage`), `#include "PanelReplay.hpp"` and
// `#include "GalleryAssets.hpp"`.

#pragma once

namespace mdux::examples {

/// The position of each word of the shell's `verdict` indicator, as `gallery-shell` lists them.
enum class GalleryVerdict : std::uint8_t {
    Ready,
    Accepted,
    OutOfRange,
    OffGrid,
    NotInSet,
    TooMany,
    NotFinite,
    Character,
    FieldFull,
    AtEnd,
    State,
    Other,
    NothingToChange,
};

class GalleryApp {
public:
    explicit GalleryApp(const GalleryAssets& assets, mdux::medui::ScreenPackage shell) : assets_{&assets}, shellBase_{shell}, shell_{shell} {
        for (std::size_t sample = 0; sample < trace_.size(); ++sample) {
            // A synthetic periodic shape: no physiological signal is modelled.
            const float phase = static_cast<float>(sample % 50) / 50.0F;
            trace_[sample]    = phase < 0.1F ? 1.2F - 6.0F * phase : 0.25F * (1.0F - phase);
        }
        const auto screens = galleryPages();
        for (std::size_t index = 0; index < screens.size(); ++index) {
            pages_[index] = std::make_unique<Page>(screens[index]);
            populate(*pages_[index]);
        }
        initialTrace_ = trace_;
        bound_        = rebind();
    }

    GalleryApp(const GalleryApp&)            = delete;
    GalleryApp& operator=(const GalleryApp&) = delete;

    /// False once a committed package was refused by a screen; the reason was printed.
    [[nodiscard]] bool bound() const noexcept {
        return bound_;
    }

    [[nodiscard]] std::size_t page() const noexcept {
        return page_;
    }
    [[nodiscard]] std::size_t locale() const noexcept {
        return locale_;
    }
    [[nodiscard]] std::size_t theme() const noexcept {
        return theme_;
    }
    [[nodiscard]] bool rightToLeft() const noexcept {
        return direction_ == mdux::medui::LayoutDirection::RightToLeft;
    }
    [[nodiscard]] GalleryFace face() const noexcept {
        return pages_[page_]->info.face;
    }
    [[nodiscard]] std::string_view pageName() const noexcept {
        return pages_[page_]->info.name;
    }
    /// The current arrangement of the page shown, and of the shell.
    [[nodiscard]] const mdux::medui::ScreenPackage& pageScreen() const noexcept {
        return pages_[page_]->screen;
    }
    [[nodiscard]] const mdux::medui::ScreenPackage& shellScreen() const noexcept {
        return shell_;
    }
    /// The component the parameter row acts on, and what the last request was answered with.
    [[nodiscard]] std::string_view selected() const noexcept {
        const Page& page = *pages_[page_];
        return page.components.empty() ? std::string_view{} : page.components[page.selected];
    }
    [[nodiscard]] GalleryVerdict verdict() const noexcept {
        return verdict_;
    }
    /// Selects `nodeId` of the page shown. False for a node the parameter row does not offer.
    [[nodiscard]] bool select(std::string_view nodeId) {
        Page&      page  = *pages_[page_];
        const auto found = std::ranges::find(page.components, nodeId);
        if (found == page.components.end()) {
            return false;
        }
        page.selected   = static_cast<std::size_t>(found - page.components.begin());
        selectionShown_ = true;
        verdict_        = GalleryVerdict::Ready;
        note(std::format("selected {}", nodeId));
        return true;
    }
    /// Whether the component holds a value the parameter row can change, and so one it can offer wrongly.
    [[nodiscard]] bool holdsValue(std::string_view nodeId) const noexcept {
        namespace ms                       = mdux::medui;
        const ms::CompiledNode* const node = pages_[page_]->screen.find(nodeId);
        if (node == nullptr) {
            return false;
        }
        return std::holds_alternative<ms::ChoiceSpec>(node->payload) || std::holds_alternative<ms::RangeSpec>(node->payload)
               || std::holds_alternative<ms::SelectionSpec>(node->payload) || std::holds_alternative<ms::TableSpec>(node->payload)
               || std::holds_alternative<ms::DateTimeSpec>(node->payload) || std::holds_alternative<ms::TextInputSpec>(node->payload)
               || std::holds_alternative<ms::NumericDisplaySpec>(node->payload) || std::holds_alternative<ms::MessageSpec>(node->payload)
               || std::holds_alternative<ms::StatusIndicatorSpec>(node->payload) || std::holds_alternative<ms::ScalarSpec>(node->payload)
               || std::holds_alternative<ms::DeviceStatusSpec>(node->payload)
               || std::holds_alternative<ms::ChartSpec>(node->payload) || std::holds_alternative<ms::SignalTraceSpec>(node->payload)
               || std::holds_alternative<ms::VulkanViewportSpec>(node->payload) || std::holds_alternative<ms::SweepSpec>(node->payload);
    }

    [[nodiscard]] std::span<const std::string_view> components() const noexcept {
        return pages_[page_]->components;
    }

    /// One of the shell's controls, by the `source` its press resolves to.
    void request(std::string_view source) {
        // A control that navigates goes through the compiled graph, whether pressed or asked for by name.
        for (const mdux::medui::CompiledNode& node : shell_.nodes) {
            const mdux::medui::NodePayload payload = node.payload;
            if (const auto* button = std::get_if<mdux::medui::ButtonSpec>(&payload);
                button != nullptr && button->source == source && button->navigation.declared()) {
                navigate({.nodeId = node.id, .requirement = button->requirement, .source = button->source, .navigation = button->navigation}, true, true);
                return;
            }
        }
        command(source);
    }

    /// The log's newest line first.
    [[nodiscard]] const std::array<std::string, 2>& log() const noexcept {
        return log_;
    }
    [[nodiscard]] std::span<const mdux::medui::NamedControl> observe() {
        return pages_[page_]->host->observe();
    }

    /// The colour a surface is cleared to before the two screens are recorded onto it.
    [[nodiscard]] mdux::core::ColorRgba8 ground() const noexcept {
        return pageTheme_.ground();
    }

    /// Places the gallery on a page chosen by the host (its command line, its checks): the product graph is
    /// walked from there, with no way back and no layer open.
    [[nodiscard]] bool show(std::size_t page, std::size_t locale, std::size_t theme, bool rightToLeft) {
        if (page < pages_.size() && (navigator_.screen() != product_.screens[page] || !navigator_.layer().empty())) {
            if (!navigator_.open(product_.screens[page])) {
                return false;
            }
            layerLatch_.cancel();
        }
        return present(page, locale, theme, rightToLeft);
    }

    /// The modal layer to draw over the page now, or empty (#529).
    [[nodiscard]] std::string_view openLayer() const noexcept {
        return navigator_.view(lastNow_, false).layer;
    }
    [[nodiscard]] const mdux::medui::ScreenPackage& layerScreen() const noexcept {
        return panel(openLayer()).screen;
    }

    [[nodiscard]] bool present(std::size_t page, std::size_t locale, std::size_t theme, bool rightToLeft) {
        if (page >= pages_.size() || locale >= galleryLocales.size() || theme >= galleryThemes.size()) {
            return false;
        }
        release();
        if (page != page_) {
            selectionShown_ = false;
            verdict_        = GalleryVerdict::Ready;
        }
        page_      = page;
        locale_    = locale;
        theme_     = theme;
        direction_ = rightToLeft ? mdux::medui::LayoutDirection::RightToLeft : mdux::medui::LayoutDirection::LeftToRight;
        bound_     = rebind();
        return bound_;
    }

    /// One frame's input, in order. A shell command applies before the events that follow it.
    void update(mdux::medui::EventQueue& queue, bool overflowed, std::uint64_t nowMs) {
        namespace ms = mdux::medui;
        lastNow_     = nowMs;
        follow(nowMs);
        if (overflowed) {
            shellLatch_.cancel();
            layerLatch_.cancel();
            layerKeys_.cancel();
            report(pages_[page_]->host->update(queue, true, nowMs));
            return;
        }
        // The batch is handed to the page one event at a time; its detent budget stays the batch's.
        for (const auto& page : pages_) {
            page->host->beginBatch();
        }
        layerKeys_.beginBatch();
        std::array<ms::InputEvent, 1> one{};
        ms::EventQueue                single{one};
        while (const auto event = queue.pop()) {
            static_cast<void>(single.push(*event));
            // Nothing is activatable while a screen or layer change runs (ADR-058), by pointer or by keyboard; a
            // pointer cancel and a focus change still arrive, since they void what was held.
            if (navigator_.view(nowMs, false).running) {
                const auto* pointer = std::get_if<ms::PointerEvent>(&*event);
                const bool  voiding = (pointer != nullptr && pointer->kind == ms::PointerKind::Cancel) || std::holds_alternative<ms::FocusEvent>(*event);
                if (!voiding) {
                    static_cast<void>(single.pop());
                    continue;
                }
            }
            if (!navigator_.layer().empty()) {
                underLayer(single, *event, nowMs);
                continue;
            }
            forward(single, nowMs);
            if (const auto* pointer = std::get_if<ms::PointerEvent>(&*event)) {
                shellPointer(*pointer);
            } else if (const auto* focus = std::get_if<ms::FocusEvent>(&*event); focus != nullptr && focus->kind == ms::FocusKind::Leave) {
                shellLatch_.cancel();
            }
        }
        // Time passes for a held control even when nothing arrived.
        forward(single, nowMs);
        for (const auto& page : pages_) {
            page->host->endBatch();
        }
        follow(nowMs);
        tick(nowMs);
        for (const auto& page : pages_) {
            page->host->tick(nowMs);  // a duration runs whether or not there is input (#545)
        }
    }

    /// What a frame of any page may need: one storage and one renderer serve every page, so each figure is the
    /// largest of the shell's and any page's.
    [[nodiscard]] mdux::draw::DrawBudget pageBudget() const noexcept {
        mdux::draw::DrawBudget largest = shell_.budget;
        for (const auto& page : pages_) {
            largest.maxVertices = std::max(largest.maxVertices, page->screen.budget.maxVertices);
            largest.maxIndices  = std::max(largest.maxIndices, page->screen.budget.maxIndices);
            largest.maxCommands = std::max(largest.maxCommands, page->screen.budget.maxCommands);
        }
        return largest;
    }

    /// What a frame of the modal layer may need: its screen's budget and its ground.
    [[nodiscard]] mdux::draw::DrawBudget layerBudget() const noexcept {
        // One storage and one renderer serve every layer, so each figure is the largest of any.
        mdux::draw::DrawBudget largest{};
        for (const ModalPanel& modal : layers_) {
            largest.maxVertices = std::max(largest.maxVertices, modal.screen.budget.maxVertices);
            largest.maxIndices  = std::max(largest.maxIndices, modal.screen.budget.maxIndices);
            largest.maxCommands = std::max(largest.maxCommands, modal.screen.budget.maxCommands);
        }
        return mdux::medui::layerBudget(largest);
    }

    /// The modal layer's draw list: its opaque ground, then its screen. Empty with no layer open.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordLayer(FrameStorage& storage) const {
        namespace ms = mdux::medui;
        const ms::NavigationView view  = navigator_.view(lastNow_, false);
        const ModalPanel&        shown = panel(view.layer);
        auto list = mdux::draw::DrawList::create(storage.vertices, storage.indices, storage.commands, layerBudget());
        if (!list) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        const ms::ModalLayer* const modal = view.layer == shown.screen.id ? product_.layer(view.layer) : nullptr;
        if (modal == nullptr) {
            return std::move(*list);
        }
        list->setOpacity(view.layerOpacity);
        const mdux::core::ColorRgba8 under = ground();
        const mdux::core::ColorRgba8 edge{.r = static_cast<std::uint8_t>(255 - under.r),
                                          .g = static_cast<std::uint8_t>(255 - under.g),
                                          .b = static_cast<std::uint8_t>(255 - under.b),
                                          .a = 255};
        if (!ms::recordLayerGround(*list, rightToLeft() ? modal->mirroredExtent : modal->extent, under, edge)) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        std::vector<ms::StateSlot> pressed;
        if (const std::string_view armed = layerLatch_.armedNode(); !armed.empty()) {
            if (const ms::CompiledNode* const node = shown.screen.find(armed)) {
                pressed.push_back({.nodeId = node->id, .interaction = static_cast<std::uint8_t>(ms::InteractionState::Pressed)});
            }
        }
        if (const ms::CompiledNode* const node = shown.screen.find(layerKeys_.focused());
            node != nullptr && std::ranges::find(pressed, node->id, &ms::StateSlot::nodeId) == pressed.end()) {
            ms::StateSlot focus{.nodeId      = node->id,
                                .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused),
                                .option      = static_cast<std::uint8_t>(layerKeys_.focusedOption())};
            if (ms::StateBinding::create(shown.screen, std::span{&focus, 1})) {
                pressed.push_back(focus);
            }
        }
        const auto states = ms::StateBinding::create(shown.screen, pressed);
        if (!states) {
            return mdux::core::err(states.error());
        }
        const auto recorded = ms::render(shown.screen, *list, shown.text, {}, {}, {}, {}, {}, {}, shown.theme, *states);
        if (!recorded) {
            return mdux::core::err(recorded.error());
        }
        return std::move(*list);
    }

    /// The shell's draw list, into storage sized from its budget.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordShell(FrameStorage& storage) const {
        namespace ms = mdux::medui;
        auto list    = mdux::draw::DrawList::create(storage.vertices, storage.indices, storage.commands, shell_.budget);
        if (!list) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        const std::array<ms::StatusSlot, 2> statuses{
            {{.nodeId = "page-name", .state = static_cast<std::uint32_t>(page_)}, {.nodeId = "verdict", .state = static_cast<std::uint32_t>(verdict_)}}
        };
        const auto status = ms::StatusBinding::create(shell_, statuses);
        if (!status) {
            return mdux::core::err(status.error());
        }
        const std::u32string                   context = wide(contextLine());
        const std::u32string                   first   = wide(log_[0]);
        const std::u32string                   second  = wide(log_[1]);
        const std::array<ms::TextInputSlot, 3> fields{
            {{.nodeId = "context", .text = context, .caret = std::nullopt},
             {.nodeId = "log-1", .text = first, .caret = std::nullopt},
             {.nodeId = "log-2", .text = second, .caret = std::nullopt}}
        };
        const auto inputs = ms::TextInputBinding::create(shell_, fields);
        if (!inputs) {
            return mdux::core::err(inputs.error());
        }
        std::vector<ms::StateSlot> pressed;
        if (const std::string_view armed = shellLatch_.armedNode(); !armed.empty()) {
            if (const ms::CompiledNode* const node = shell_.find(armed); node != nullptr && std::holds_alternative<ms::ButtonSpec>(node->payload)) {
                pressed.push_back({.nodeId = node->id, .interaction = static_cast<std::uint8_t>(ms::InteractionState::Pressed)});
            }
        }
        const auto states = ms::StateBinding::create(shell_, pressed);
        if (!states) {
            return mdux::core::err(states.error());
        }
        const auto recorded = ms::render(shell_, *list, shellText_, {}, {}, {}, *status, *inputs, {}, shellTheme_, *states);
        if (!recorded) {
            return mdux::core::err(recorded.error());
        }
        return std::move(*list);
    }

    /// The page's draw list, into storage sized from its budget.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordPage(FrameStorage& storage) const {
        namespace ms     = mdux::medui;
        const Page& page = *pages_[page_];
        // A screen change fades the page through the cleared ground; the shell stays.
        const std::uint8_t opacity = navigator_.view(lastNow_, false).opacity;

        std::vector<ms::SignalSlot>   signals;
        std::vector<ms::ViewportSlot> viewports;
        const ms::SampleRing          ring{.storage = trace_, .oldest = traceOldest_, .count = trace_.size()};
        // Synthetic rows, laid out at the width asked for: a cell is the same sample whatever the bin count.
        std::vector<float> cells(waterfallRows * shownBins_);
        for (std::size_t index = 0; index < cells.size(); ++index) {
            cells[index] = static_cast<float>((index / shownBins_ * 3 + index % shownBins_) % 17) / 16.0F;
        }
        const ms::WaterfallGrid grid{.storage = cells, .bins = shownBins_, .oldestRow = 0, .rowCount = waterfallRows};
        for (const ms::CompiledNode& node : page.screen.nodes) {
            if (const auto* trace = std::get_if<ms::SignalTraceSpec>(&node.payload)) {
                signals.push_back({
                    .streamSource = trace->streamSource,
                    .ring         = &ring,
                    .style        = {.minimum = -0.5F, .maximum = 1.5F, .strokeWidth = 2}
                });
            }
            if (const auto* viewport = std::get_if<ms::VulkanViewportSpec>(&node.payload)) {
                viewports.push_back({
                    .streamSource = viewport->streamSource,
                    .grid         = &grid,
                    .style        = {.minimum   = 0.0F,
                                     .maximum   = 1.0F,
                                     .lowColor  = {.r = 10, .g = 8, .b = 14, .a = 255},
                                     .highColor = {.r = 214, .g = 96, .b = 64, .a = 255}}
                });
            }
        }

        // Swept waveforms (#543): the last twenty seconds of a synthetic shape, timestamped from the injected time.
        // No physiological signal is modelled. The storage lives as long as the recording.
        constexpr std::uint64_t              samplePeriodUs = 20'000;
        constexpr std::size_t                sweepSamples   = 1000;
        std::vector<ms::TimedSample>         swept(2 * sweepSamples);
        std::array<ms::TimedRing, 2>         sweepRings{};
        std::vector<ms::SweepSlot>           sweeps;
        for (const ms::CompiledNode& node : page.screen.nodes) {
            const auto* sweep = std::get_if<ms::SweepSpec>(&node.payload);
            if (sweep == nullptr) {
                continue;
            }
            const std::uint64_t last = page.host->motion().nowMs * 1000U / samplePeriodUs;
            const std::size_t   held = static_cast<std::size_t>(std::min<std::uint64_t>(last + 1, sweepSamples));
            for (std::size_t channel = 0; channel < sweepRings.size() && channel < sweep->streamSources.size(); ++channel) {
                const std::span<ms::TimedSample> storage = std::span{swept}.subspan(channel * sweepSamples, sweepSamples);
                for (std::size_t index = 0; index < held; ++index) {
                    const std::uint64_t tick  = last + 1 - held + index;
                    const float         phase = static_cast<float>((tick + channel * 11) % 40) / 40.0F;
                    const float         shape = phase < 0.1F ? 1.2F - 14.0F * phase : -0.4F * (1.0F - phase);
                    storage[index]            = {.atUs = tick * samplePeriodUs, .value = sweepGain_ * shape};
                }
                if (sweepFault_ && held != 0) {
                    storage[0].value = std::numeric_limits<float>::quiet_NaN();  // the refused value
                }
                sweepRings[channel] = {storage, 0, held};
                sweeps.push_back({.streamSource = sweep->streamSources[channel],
                                  .ring         = &sweepRings[channel],
                                  .periodUs     = static_cast<std::uint32_t>(samplePeriodUs),
                                  .unit         = sweep->unitId});
            }
        }

        // Trends (#544): a synthetic history with a stretch nothing was written for, one stated missing and, where
        // the chart declares markers, two events. The right edge is a fixed instant; the storage lives as long as
        // the recording.
        std::deque<std::vector<ms::TrendSample>> trendSamples;
        std::deque<std::vector<ms::TrendEvent>>  trendEvents;
        std::vector<ms::TrendSlot>               trends;
        for (const ms::CompiledNode& node : page.screen.nodes) {
            const auto*      chart = std::get_if<ms::ChartSpec>(&node.payload);
            const TrendMode* mode  = nullptr;
            if (const auto found = page.trends.find(node.id); found != page.trends.end()) {
                mode = &found->second;
            }
            if (chart == nullptr || chart->kind != ms::ChartKind::TrendChart || (mode != nullptr && mode->unbound)) {
                continue;
            }
            const std::int64_t span = chart->xMaximum - chart->xMinimum;
            const std::int64_t endS = ms::maxTrendSpanS;
            float              scale = 1.0F;
            for (std::uint8_t digit = 0; digit < chart->yFractionDigits; ++digit) {
                scale *= 10.0F;
            }
            const float       low   = static_cast<float>(chart->yMinimum) / scale;
            const float       range = static_cast<float>(chart->yMaximum) / scale - low;
            const std::size_t count = std::min<std::size_t>(chart->maxPoints, 25);
            ms::TrendSlot     slot{.nodeId = node.id, .window = {.endS = endS, .end = clock_}};
            for (std::size_t series = 0; series < chart->series; ++series) {
                std::vector<ms::TrendSample>& samples = trendSamples.emplace_back();
                for (std::size_t index = 0; index < count; ++index) {
                    if (index >= 5 && index < 8) {
                        continue;
                    }
                    const float step = static_cast<float>((index * 5 + series * 3 + (mode != nullptr ? mode->shift : 0)) % 7) / 20.0F;
                    samples.push_back({.atS   = endS - span + span * static_cast<std::int64_t>(index) / static_cast<std::int64_t>(count > 1 ? count - 1 : 1),
                                       .value = low + range * (0.25F * static_cast<float>(series + 1) + step),
                                       .state = index >= 15 && index < 18 ? ms::TrendState::Missing : ms::TrendState::Measured});
                }
                if (mode != nullptr && mode->fault && !samples.empty()) {
                    samples.front().value = std::numeric_limits<float>::quiet_NaN();  // the refused value
                    samples.front().state = ms::TrendState::Measured;
                }
                slot.series[series] = samples;
            }
            if (!chart->markerKeys.empty()) {
                std::vector<ms::TrendEvent>& events = trendEvents.emplace_back();
                events.push_back({.atS = endS - span + span / 6, .marker = 0});
                events.push_back({.atS = endS - span / 4, .marker = static_cast<std::uint8_t>(chart->markerKeys.size() > 1 ? 1 : 0)});
                slot.events = events;
            }
            trends.push_back(slot);
        }

        PanelExtras extras{};
        extras.theme    = pageTheme_;
        extras.opacity  = opacity;
        const auto made = [](auto result, auto& into) -> std::optional<ms::ScreenError> {
            if (!result) {
                return result.error();
            }
            into = *result;
            return std::nullopt;
        };
        std::vector<ms::ChartSlot> charts;
        for (const Series& series : page.charts) {
            charts.push_back({.nodeId = series.nodeId, .series = series.series, .points = series.points});
        }
        // The binding views these slots, so they live as long as the recording.
        const std::vector<ms::AlarmSlot>     alarms     = alarmSlots(page);
        const std::vector<ms::ParameterSlot> parameters = parameterSlots(page);
        // A fictitious identity, said to be confirmed, for whichever banner the page has (#547). The slots view
        // static storage.
        static constexpr std::u32string_view patientName = U"DOE TEST, Jane";
        static constexpr std::u32string_view patientId   = U"TEST-000000";
        std::vector<ms::PatientSlot>         identities;
        for (const ms::CompiledNode& node : page.screen.nodes) {
            if (std::holds_alternative<ms::PatientBannerSpec>(node.payload)) {
                identities.push_back({.nodeId      = node.id,
                                      .name        = patientName,
                                      .identifier  = patientId,
                                      .dateOfBirth = ms::CivilDate{.year = 2000, .month = 1, .day = 1},
                                      .confirmed   = true});
            }
        }
        for (const auto error : {made(ms::PatientBinding::create(page.screen, identities), extras.patients),
                                 made(ms::SignalBinding::create(page.screen, signals), extras.signals),
                                 made(ms::SweepBinding::create(page.screen, sweeps), extras.sweeps),
                                 made(ms::ViewportBinding::create(page.screen, viewports), extras.viewports),
                                 made(ms::ReadingBinding::create(page.screen, page.readings, &clock_, "Theme.Colors.Title"), extras.readings),
                                 made(ms::StatusBinding::create(page.screen, page.statuses), extras.status),
                                 made(ms::ScalarBinding::create(page.screen, page.scalars), extras.scalars),
                                 made(ms::ChartBinding::create(page.screen, charts), extras.charts),
                                 made(ms::TrendBinding::create(page.screen, trends), extras.trends),
                                 made(ms::AlarmBinding::create(page.screen, alarms), extras.alarms),
                                 made(ms::ParameterBinding::create(page.screen, parameters), extras.parameters)}) {
            if (error) {
                return mdux::core::err(*error);
            }
        }
        const std::vector<ms::StateSlot> states = pageStates(page);
        auto                             list   = page.host->record(image_, storage, states, nullptr, extras);
        if (list && selectionShown_) {
            // The host's own mark around the component the parameter row acts on; no screen draws it.
            if (const ms::CompiledNode* const node = page.screen.find(selected())) {
                const mdux::core::Rect around{.x      = node->bounds.x - 4,
                                              .y      = node->bounds.y - 4,
                                              .width  = node->bounds.width + 8,
                                              .height = node->bounds.height + 8};
                if (!list->addBorder(around, 0, 2, {.r = 214, .g = 0, .b = 160, .a = 255})) {
                    return mdux::core::err(ms::ScreenError::BudgetExhausted);
                }
            }
        }
        return list;
    }

private:
    static constexpr std::size_t waterfallRows = mdux::medui::maxWaterfallRows;
    static constexpr std::size_t waterfallBins = mdux::medui::maxWaterfallBins;

    struct Series {
        std::string_view                     nodeId;
        std::uint8_t                         series{0};
        std::vector<mdux::medui::ChartPoint> points;
    };

    /// What the parameter row has asked of one node. `tried` counts on past a refusal, so the next press
    /// offers the next member of the set.
    struct Chosen {
        std::uint8_t interaction{0};
        std::uint8_t quality{0};
        std::uint8_t triedInteraction{0};
        std::uint8_t triedQuality{0};
    };

    /// What the parameter row did to one trend: its data is synthesised for each recording.
    struct TrendMode {
        bool          unbound{false};
        bool          fault{false};  ///< a sample that is not a number is offered
        std::uint32_t shift{0};
    };

    /// One page: its screen in the arrangement shown, its controls and the values it reads.
    struct Page {
        explicit Page(const GalleryScreen& screenInfo) : info{screenInfo}, screen{screenInfo.screen} {}
        GalleryScreen                         info;
        mdux::medui::ScreenPackage            screen;
        std::unique_ptr<PanelHost>            host;
        std::vector<mdux::medui::ReadingSlot> readings;
        std::vector<mdux::medui::ReadingSlot> unboundReadings;  ///< taken away by the parameter row
        std::deque<std::vector<std::int64_t>> messageValues;    ///< a deque: a slot views its element
        std::vector<mdux::medui::StatusSlot>  statuses;
        std::vector<mdux::medui::ScalarSlot>  scalars;
        std::vector<Series>                   charts;
        std::map<std::string_view, TrendMode> trends;
        std::vector<std::string_view>         alarms;  ///< the alarm regions
        std::vector<std::string_view>         tiles;   ///< the parameter tiles
        std::map<std::string_view, Chosen>    chosen;
        std::vector<std::string_view>         components;  ///< the nodes the parameter row offers
        std::size_t                           selected{0};
    };

    /// The value a control or a reading starts with. A control not listed starts with none.
    [[nodiscard]] static std::optional<std::int64_t> initialValue(std::string_view nodeId) {
        static constexpr std::array<std::pair<std::string_view, std::int64_t>, 30> values{
            {
             {"timer", 754000},
             {"countdown", 90000},
             {"stopwatch", 3599000},
             {"lock", 1},          {"lamp", 0},         {"mode", 1},    {"mode-wide", 0}, {"view", 2},          {"category", 0b10},
             {"profile", 0b100},   {"items", 0b1001},   {"level", 40},  {"count", 20},    {"turn", 50},         {"appointment", 20261208},
             {"start-time", 1430}, {"month", 20261208}, {"records", 7}, {"channels", 5},  {"temperature", 375}, {"condition", 1},
             {"progress", 40},     {"fill", 85},       {"tabs-demo", 0}, {"pager-demo", 0},
             {"device-battery", 2}, {"device-mains", 0}, {"device-link", 0}, {"device-signal", 1}, {"device-storage", 0},
             }
        };
        for (const auto& [id, value] : values) {
            if (id == nodeId) {
                return value;
            }
        }
        if (nodeId == "gauge") {
            return -25;
        }
        if (nodeId == "gallery-quantity-rate") {
            return 250;  // 25.0 mL/h
        }
        if (nodeId == "gallery-quantity-pressure") {
            return 120;
        }
        if (nodeId == "gallery-limit-temperature") {
            return 360;  // the low limit, 36.0 degC; the high one is `initialUpper()`
        }
        if (nodeId == "gallery-limit-pressure") {
            return 80;
        }
        if (nodeId == "rate") {
            return 16;
        }
        return std::nullopt;
    }

    /// The states a node's status is one of: a `StatusIndicator`'s or a `DeviceStatus`'s; 0 for any other node.
    [[nodiscard]] static std::size_t stateCount(const mdux::medui::CompiledNode& node) noexcept {
        if (const auto* indicator = std::get_if<mdux::medui::StatusIndicatorSpec>(&node.payload)) {
            return indicator->stateKeys.size();
        }
        const auto* device = std::get_if<mdux::medui::DeviceStatusSpec>(&node.payload);
        return device == nullptr ? 0 : device->stateKeys.size();
    }

    void populate(Page& page) {
        namespace ms                  = mdux::medui;
        const GalleryFont* const body = assets_->font(GalleryAssets::bodyFont(page.info.face));
        page.host                     = std::make_unique<PanelHost>(page.screen, body->package);
        for (const ms::CompiledNode& node : page.screen.nodes) {
            if (!std::holds_alternative<ms::LabelSpec>(node.payload) && !std::holds_alternative<ms::PanelSpec>(node.payload)) {
                page.components.push_back(node.id);
            }
            const std::optional<std::int64_t> value = initialValue(node.id);
            if (std::holds_alternative<ms::LimitSpec>(node.payload) && value) {
                const std::int64_t high = node.id == "gallery-limit-temperature" ? 385 : 160;  // 38.5 degC, 160 mmHg
                static_cast<void>(page.host->bind({.nodeId = node.id, .hasValue = true, .value = *value, .upper = high}));
            }
            // A duration is the host's to hold, and runs from the gallery's time (#545).
            if (std::holds_alternative<ms::DurationSpec>(node.payload) && value) {
                static_cast<void>(page.host->bind({.nodeId = node.id, .hasValue = true, .value = *value}));
            }
            if (std::holds_alternative<ms::QuantitySpec>(node.payload) && value) {
                static_cast<void>(page.host->bind({.nodeId = node.id, .hasValue = true, .value = *value}));
            }
            if (const auto* number = std::get_if<ms::NumericDisplaySpec>(&node.payload)) {
                page.readings.push_back(
                    {.nodeId = node.id, .rendering = number->templateId == "TPL-GA-TEMPERATURE" ? "##.# °C" : "###", .value = value.value_or(0)});
            } else if (std::holds_alternative<ms::MessageSpec>(node.payload)) {
                auto& values = page.messageValues.emplace_back(node.id == "pending" ? std::vector<std::int64_t>{5} : std::vector<std::int64_t>{125, 0});
                page.readings.push_back({.nodeId = node.id, .rendering = {}, .value = 0, .values = values});
            } else if (std::holds_alternative<ms::StatusIndicatorSpec>(node.payload)) {
                page.statuses.push_back({.nodeId = node.id, .state = static_cast<std::uint32_t>(value.value_or(0))});
            } else if (std::holds_alternative<ms::DeviceStatusSpec>(node.payload)) {
                // A status nobody reported shows no state, not the first one (ADR-081).
                if (value) {
                    page.statuses.push_back({.nodeId = node.id, .state = static_cast<std::uint32_t>(*value)});
                }
            } else if (std::holds_alternative<ms::ScalarSpec>(node.payload)) {
                if (value) {
                    page.scalars.push_back({.nodeId = node.id, .value = *value});
                }
            } else if (std::holds_alternative<ms::AlarmSpec>(node.payload)) {
                page.alarms.push_back(node.id);
            } else if (std::holds_alternative<ms::ParameterTileSpec>(node.payload)) {
                page.tiles.push_back(node.id);
            } else if (const auto* chart = std::get_if<ms::ChartSpec>(&node.payload)) {
                plot(page, node.id, *chart);
            } else if (const auto* range = std::get_if<ms::RangeSpec>(&node.payload); range != nullptr && !range->highSource.empty()) {
                static_cast<void>(page.host->setRange(node.id, 20, 60));
            } else if (value) {
                static_cast<void>(page.host->bind({.nodeId = node.id, .hasValue = true, .value = *value}));
            }
        }
        enter(page, "name", U"Marie");
        enter(page, "code", U"1234");
        // A page rebuilt mid-run draws at the time of the frame, as the one it replaces did, and its durations
        // run from now (#545).
        page.host->tick(lastNow_);
    }

    /// Types `text` into a field through the host's own input path, then leaves it.
    static void enter(Page& page, std::string_view nodeId, std::u32string_view text) {
        namespace ms = mdux::medui;
        if (page.screen.find(nodeId) == nullptr) {
            return;
        }
        std::array<ms::InputEvent, ms::maxInputEvents> storage{};
        ms::EventQueue                                 queue{storage};
        static_cast<void>(queue.push(ms::FocusEvent{.kind = ms::FocusKind::Enter, .nodeId = nodeId}));
        for (const char32_t scalar : text) {
            static_cast<void>(queue.push(ms::TextEvent{.scalar = scalar}));
        }
        static_cast<void>(queue.push(ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = nodeId}));
        static_cast<void>(page.host->update(queue, false, 0));
    }

    /// A synthetic temperature with its limits, above the high one and so in a medium alarm.
    [[nodiscard]] static std::vector<mdux::medui::ParameterSlot> parameterSlots(const Page& page) {
        std::vector<mdux::medui::ParameterSlot> slots;
        for (const std::string_view nodeId : page.tiles) {
            slots.push_back({.nodeId    = nodeId,
                             .rendering = "##.# °C",
                             .value     = 389,
                             .low       = 360,
                             .high      = 385,
                             .alarm     = mdux::medui::AlarmPriority::Medium});
        }
        return slots;
    }

    /// Synthetic alarms, highest first; the banner is given the first. No condition behind them is modelled.
    [[nodiscard]] static std::vector<mdux::medui::AlarmSlot> alarmSlots(const Page& page) {
        namespace ms = mdux::medui;
        static constexpr std::array<ms::AlarmEntry, 3> entries{
            {{.priority = ms::AlarmPriority::High, .message = 0, .acknowledged = false},
             {.priority = ms::AlarmPriority::Medium, .message = 1, .acknowledged = false},
             {.priority = ms::AlarmPriority::Low, .message = 2, .acknowledged = true}}
        };
        std::vector<ms::AlarmSlot> slots;
        for (const std::string_view nodeId : page.alarms) {
            const ms::CompiledNode* const node   = page.screen.find(nodeId);
            const auto*                   region = node == nullptr ? nullptr : std::get_if<ms::AlarmSpec>(&node->payload);
            if (region != nullptr) {
                const std::size_t count = region->kind == ms::AlarmKind::Banner ? 1 : entries.size();
                slots.push_back({.nodeId = nodeId, .entries = std::span<const ms::AlarmEntry>{entries}.first(count)});
            }
        }
        return slots;
    }

    /// Synthetic series: two lines (one with a gap, which no line crosses), two bar groups and a cloud.
    static void plot(Page& page, std::string_view nodeId, const mdux::medui::ChartSpec& spec) {
        const auto unit = [](std::int64_t value, std::uint8_t digits) {
            float scaled = static_cast<float>(value);
            for (std::uint8_t digit = 0; digit < digits; ++digit) {
                scaled /= 10.0F;
            }
            return scaled;
        };
        const float xLow  = unit(spec.xMinimum, spec.xFractionDigits);
        const float xSpan = unit(spec.xMaximum, spec.xFractionDigits) - xLow;
        const float yLow  = unit(spec.yMinimum, spec.yFractionDigits);
        const float ySpan = unit(spec.yMaximum, spec.yFractionDigits) - yLow;
        if (spec.kind == mdux::medui::ChartKind::TrendChart) {
            return;  // its history is synthesised for each recording
        }
        const bool  bars  = !spec.categoryKeys.empty();
        for (std::uint8_t series = 0; series < spec.series; ++series) {
            Series            data{.nodeId = nodeId, .series = series, .points = {}};
            const std::size_t count = bars ? spec.categoryKeys.size() : std::min<std::size_t>(spec.maxPoints, 12);
            for (std::size_t index = 0; index < count; ++index) {
                const float at     = static_cast<float>(index) / static_cast<float>(std::max<std::size_t>(count - 1, 1));
                const float height = static_cast<float>((index * 5 + series * 3 + 2) % 11) / 12.0F;
                data.points.push_back(
                    {.x = xLow + xSpan * at, .y = yLow + ySpan * height, .present = !(series == 0 && !bars && spec.maxPoints > 8 && index == 5)});
            }
            page.charts.push_back(std::move(data));
        }
    }

    /// Cancels whatever is held, so that nothing armed on one page, arrangement or locale acts on another.
    void release() {
        namespace ms = mdux::medui;
        shellLatch_.cancel();
        std::array<ms::InputEvent, 2> storage{};
        ms::EventQueue                queue{storage};
        static_cast<void>(queue.push(ms::PointerEvent{.kind = ms::PointerKind::Cancel}));
        static_cast<void>(queue.push(ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = {}}));
        static_cast<void>(pages_[page_]->host->update(queue, false, lastNow_));
    }

    [[nodiscard]] bool rebind() {
        namespace ms             = mdux::medui;
        const auto shellArranged = shellBase_.variant(direction_);
        if (!shellArranged) {
            std::cerr << "gallery: the shell has no such arrangement\n";
            return false;
        }
        shell_ = *shellArranged;
        const std::array<ms::ScreenPackage, 3> modals{mdux::medui::generated::screen_gallery_notice::package(),
                                                             mdux::medui::generated::screen_gallery_dialog::package(),
                                                             mdux::medui::generated::screen_gallery_message::package()};
        for (std::size_t index = 0; index < layers_.size(); ++index) {
            const auto arranged = modals[index].variant(direction_);
            if (!arranged) {
                std::cerr << "gallery: a layer has no such arrangement\n";
                return false;
            }
            layers_[index].screen = *arranged;
        }
        for (const std::unique_ptr<Page>& page : pages_) {
            const auto arranged = page->info.screen.variant(direction_);
            if (!arranged) {
                std::cerr << "gallery: a page has no such arrangement\n";
                return false;
            }
            page->screen = *arranged;  // in place: the host keeps pointing at it
            // Each page is shown in the one selection its own screen approved: no other page's words are borrowed.
            mdux::medui::LocaleBinding pageLocales;
            if (!bindText(page->screen, page->info.face, pageLocales)) {
                return false;
            }
            page->host->replaceLocales(pageLocales);
        }
        Page& page = *pages_[page_];

        if (!bindText(shell_, GalleryFace::Gallery, shellText_) || !bindText(page.screen, page.info.face, pageText_)) {
            return false;
        }
        const auto shellTheme = ms::ThemeBinding::create(shell_, assets_->themes, static_cast<std::uint32_t>(theme_));
        const auto pageTheme  = ms::ThemeBinding::create(page.screen, assets_->themes, static_cast<std::uint32_t>(theme_));
        if (!shellTheme || !pageTheme) {
            std::cerr << "gallery: a theme was refused\n";
            return false;
        }
        shellTheme_ = *shellTheme;
        pageTheme_  = *pageTheme;
        for (ModalPanel& modal : layers_) {
            const auto theme = ms::ThemeBinding::create(modal.screen, assets_->themes, static_cast<std::uint32_t>(theme_));
            if (!theme || !bindText(modal.screen, GalleryFace::Gallery, modal.text)) {
                std::cerr << "gallery: a layer's theme or text was refused\n";
                return false;
            }
            modal.theme = *theme;
        }
        image_      = {};
        if (!page.screen.approvedImagePackages.empty()) {
            const auto image = ms::ImageBinding::create(page.screen, assets_->image, gallery_image_json(), gallery_image_pixels());
            if (!image) {
                std::cerr << "gallery: the image was refused: " << ms::describe(image.error()) << '\n';
                return false;
            }
            image_ = *image;
        }
        page.host->showImage(image_);
        return true;
    }

    /// The face's text package for the current locale, checked against the screen it was baked for. There is
    /// no fallback to another locale.
    [[nodiscard]] bool bindText(const mdux::medui::ScreenPackage& screen, GalleryFace face, mdux::medui::LocaleBinding& into) const {
        const GalleryFont* const                    body = assets_->font(GalleryAssets::bodyFont(face));
        std::vector<const mdux::font::FontPackage*> roles;
        for (std::size_t index = 1; index < screen.fontSheet.fonts.size(); ++index) {
            const GalleryFont* const role = assets_->font(screen.fontSheet.fonts[index].packageId);
            if (role == nullptr) {
                std::cerr << "gallery: a role face is missing\n";
                return false;
            }
            roles.push_back(&role->package);
        }
        // Every locale the screen approves, proved together, and the one shown selected from them (ADR-091).
        std::array<mdux::medui::LocalePackages, galleryLocales.size()> members{};
        for (std::size_t index = 0; index < members.size(); ++index) {
            const GalleryText& text = assets_->texts[static_cast<std::size_t>(face)][index];
            members[index]          = {.font = &body->package, .text = &text.package, .packageJson = text.json, .runs = text.runs, .roleFonts = roles};
        }
        const auto made = mdux::medui::LocaleBinding::create(screen, members, static_cast<std::uint32_t>(locale_));
        if (!made) {
            std::cerr << std::format("gallery: the {} text of '{}' was refused: {}\n", galleryLocales[locale_], screen.id, mdux::medui::describe(made.error()));
            return false;
        }
        into = *made;
        return true;
    }

    void shellPointer(const mdux::medui::PointerEvent& pointer) {
        namespace ms = mdux::medui;
        if (pointer.kind == ms::PointerKind::Cancel) {
            shellLatch_.cancel();
            return;
        }
        const auto             press = ms::resolvePress(shell_, pointer.x, pointer.y, mdux::medui::LockBinding::unbound(shell_));
        const bool             hit   = press.has_value() && press->has_value();
        const std::string_view node = hit ? (*press)->nodeId : std::string_view{};
        if (pointer.kind == ms::PointerKind::Down) {
            shellLatch_.arm(node, 0);
        } else if (pointer.kind == ms::PointerKind::Up && shellLatch_.release(node, 0) && hit) {
            if ((*press)->navigation.declared()) {
                navigate(**press);
            } else {
                command((*press)->source);
            }
        }
    }

    /// A page change or a layer is a move of the gallery product: the compiled graph says where a control leads
    /// (#529), and the host only shows it. `reducedMotion` is the host asking by name, which waits for nothing.
    void navigate(const mdux::medui::PressAction& press, bool frame = true, bool reducedMotion = false) {
        const auto next = navigator_.follow(press, frame, lastNow_, reducedMotion);
        if (!next) {
            std::cerr << "gallery: navigation refused: " << mdux::medui::describe(next.error()) << '\n';
            return;
        }
        layerLatch_.cancel();
        pages_[page_]->host->releaseHeld();
        follow(lastNow_);
        syncLayerKeys();
    }

    /// Shows the screen the navigator draws now: the one left while it fades out, then the one arrived at.
    void follow(std::uint64_t nowMs) {
        const std::string_view drawn = navigator_.view(nowMs, false).screen;
        const std::size_t      index = product_.indexOf(drawn);
        if (index < pages_.size() && index != page_) {
            static_cast<void>(present(index, locale_, theme_, rightToLeft()));
        }
    }

    /// One event while a modal layer is open: inside its extent it is the layer's; outside, only a press on a
    /// `CriticalButton` reaches the page, and keys and text reach nothing (keyboard confinement is A8's).
    void underLayer(mdux::medui::EventQueue& single, const mdux::medui::InputEvent& event, std::uint64_t nowMs) {
        namespace ms        = mdux::medui;
        const auto* pointer = std::get_if<ms::PointerEvent>(&event);
        if (pointer == nullptr) {
            if (const auto* focus = std::get_if<ms::FocusEvent>(&event)) {
                if (focus->kind == ms::FocusKind::Leave) {
                    layerLatch_.cancel();
                    layerKeys_.blur();  // nothing stays armed or engaged under a window that lost focus
                }
                forward(single, nowMs);
                return;
            }
            static_cast<void>(single.pop());
            if (const auto* key = std::get_if<ms::KeyEvent>(&event)) {
                layerKey(*key);
            } else if (const auto* turn = std::get_if<ms::RotaryEvent>(&event)) {
                layerKeys_.rotate(panel(keyedLayer_).screen, *turn, mdux::medui::LockBinding::unbound(panel(keyedLayer_).screen));
            }
            return;
        }
        layerKeys_.pointerReleased();
        if (pointer->kind == ms::PointerKind::Cancel) {
            layerLatch_.cancel();
            forward(single, nowMs);
            return;
        }
        const auto routed = ms::resolveProductPress(navigator_,
                                                    &shell_,
                                                    pages_[page_]->screen,
                                                    &panel(navigator_.layer()).screen,
                                                    pointer->x,
                                                    pointer->y,
                                                    rightToLeft(),
                                                    nowMs,
                                                    mdux::medui::LockBinding::unbound(pages_[page_]->screen),
                                                    false,
                                                    {},
                                                    image_);
        if (navigator_.region(pointer->x, pointer->y, rightToLeft()) == ms::PressRegion::BeneathLayer) {
            layerLatch_.cancel();
            // The page's own control handles a reachable CriticalButton; every other press beneath is dropped.
            if (pointer->kind != ms::PointerKind::Down || (routed.has_value() && routed->has_value())) {
                forward(single, nowMs);
            } else {
                static_cast<void>(single.pop());
            }
            return;
        }
        static_cast<void>(single.pop());
        const bool hit = routed.has_value() && routed->has_value();
        const std::string_view node = hit ? (*routed)->press.nodeId : std::string_view{};
        const std::uint32_t option = hit ? (*routed)->press.option : 0U;
        if (pointer->kind == ms::PointerKind::Down) {
            layerLatch_.arm(node, option);
        } else if (pointer->kind == ms::PointerKind::Up && layerLatch_.release(node, option) && hit) {
            answer((*routed)->press);
        }
    }

    /// A compiled modal layer in the arrangement shown, with what it is recorded with.
    struct ModalPanel {
        mdux::medui::ScreenPackage screen{};
        mdux::medui::LocaleBinding text{};
        mdux::medui::ThemeBinding  theme{};
    };

    /// The layer named `id`, or the first where none is.
    [[nodiscard]] const ModalPanel& panel(std::string_view id) const noexcept {
        const auto found = std::ranges::find_if(layers_, [id](const ModalPanel& each) { return each.screen.id == id; });
        return found == layers_.end() ? layers_.front() : *found;
    }

    /// What a control of the layer asked for: a dialog's answer is logged by name, and the move is followed.
    void answer(const mdux::medui::PressAction& press) {
        if (!press.answer.empty()) {
            note(std::format("press: {} source={} answer={}", press.nodeId, press.source, press.answer));
        }
        if (press.navigation.declared()) {
            navigate(press, false);
        }
    }

    /// One key while the layer is open (ADR-060): the focus is confined to the layer and to the page's
    /// `CriticalButton`s beneath it.
    void layerKey(const mdux::medui::KeyEvent& key) {
        namespace ms    = mdux::medui;
        const bool                       down  = key.kind == ms::KeyKind::Down;
        const mdux::medui::ScreenPackage& layer = panel(keyedLayer_).screen;
        if (key.repeat && !ms::mayRepeat(key.key)) {
            return;
        }
        switch (key.key) {
            case ms::KeyCode::Commit:
                if (down) {
                    static_cast<void>(layerKeys_.enterDown(layer, key, mdux::medui::LockBinding::unbound(layer)));
                } else if (const auto action = layerKeys_.enterUp(layer, key, mdux::medui::LockBinding::unbound(layer)); action && action->has_value()) {
                    if ((*action)->event) {
                        report({.pressed = **action});  // a `CriticalButton` beneath
                    } else {
                        answer(**action);  // a dialog's answer, or the layer's own control
                    }
                }
                break;
            case ms::KeyCode::FocusNext:
                if (down) {
                    layerKeys_.focusNext(layer, mdux::medui::LockBinding::unbound(layer));
                }
                break;
            case ms::KeyCode::FocusPrev:
                if (down) {
                    layerKeys_.focusPrevious(layer, mdux::medui::LockBinding::unbound(layer));
                }
                break;
            case ms::KeyCode::FocusGroupNext:
                if (down) {
                    layerKeys_.focusNextGroup(layer, mdux::medui::LockBinding::unbound(layer));
                }
                break;
            case ms::KeyCode::FocusGroupPrev:
                if (down) {
                    layerKeys_.focusPreviousGroup(layer, mdux::medui::LockBinding::unbound(layer));
                }
                break;
            case ms::KeyCode::Cancel:
            case ms::KeyCode::Back:
                // What is engaged is left first; then the layer, through its own `Back` control.
                // A dialog answers `Cancel` only where its set holds one (#533).
                if (down && !layerKeys_.leave()) {
                    if (std::ranges::any_of(layer.nodes, [](const ms::CompiledNode& node) { return std::holds_alternative<ms::DialogSpec>(node.payload); })) {
                        if (const auto cancelled = layerKeys_.escape(layer, key, {}, mdux::medui::LockBinding::unbound(layer));
                            cancelled && cancelled->has_value()) {
                            answer(**cancelled);
                        }
                    } else {
                        closeLayerByKey();
                    }
                }
                break;
            default:
                layerKeys_.move(layer, key, mdux::medui::LockBinding::unbound(layer));
                break;  // directions; anything else it ignores
        }
    }

    /// Presses the layer's `Back` control, so leaving by keyboard is the compiled edge a pointer takes. A layer
    /// without one is not left this way.
    void closeLayerByKey() {
        namespace ms = mdux::medui;
        const ms::ScreenPackage& layer = panel(keyedLayer_).screen;
        for (const ms::CompiledNode& node : layer.nodes) {
            const auto press = ms::resolvePress(layer,
                                                mdux::core::Px{node.bounds.x + node.bounds.width / 2},
                                                mdux::core::Px{node.bounds.y + node.bounds.height / 2},
                                                mdux::medui::LockBinding::unbound(layer));
            if (press && *press && (*press)->navigation.action == ms::NavigationAction::Back) {
                navigate(**press, false);
                return;
            }
        }
    }

    /// Confines the keyboard when the layer opens and drops that focus when it closes. The page's own focus is
    /// untouched meanwhile, since no key reaches it, so it is where it was.
    void syncLayerKeys() {
        if (navigator_.layer() != keyedLayer_) {
            keyedLayer_ = navigator_.layer();
            layerKeys_  = {};
            if (!keyedLayer_.empty()) {
                layerKeys_.openLayer(panel(keyedLayer_).screen, pages_[page_]->screen, mdux::medui::LockBinding::unbound(panel(keyedLayer_).screen));
            }
        }
    }

    void command(std::string_view source) {
        if (source == "gallery.language") {
            static_cast<void>(show(page_, (locale_ + 1) % galleryLocales.size(), theme_, rightToLeft()));
        } else if (source == "gallery.theme") {
            static_cast<void>(show(page_, locale_, (theme_ + 1) % galleryThemes.size(), rightToLeft()));
        } else if (source == "gallery.direction") {
            static_cast<void>(show(page_, locale_, theme_, !rightToLeft()));
        } else if (source == "gallery.component.next" || source == "gallery.component.previous") {
            step(source == "gallery.component.next");
        } else if (source == "gallery.value.up" || source == "gallery.value.down") {
            change(source == "gallery.value.up" ? Change::Up : Change::Down);
        } else if (source == "gallery.value.refused") {
            change(Change::Refused);
        } else if (source == "gallery.value.unbind") {
            change(Change::Unbind);
        } else if (source == "gallery.state.next") {
            cycle(true);
        } else if (source == "gallery.quality.next") {
            cycle(false);
        } else if (source == "gallery.reset") {
            reset();
        }
    }

    // -- The parameter row ------------------------------------------------------------------------

    enum class Change : std::uint8_t { Up, Down, Refused, Unbind };

    void step(bool forwards) {
        const Page& page = *pages_[page_];
        if (page.components.empty()) {
            return;
        }
        const std::size_t count = page.components.size();
        const std::size_t next  = !selectionShown_ ? page.selected : (page.selected + (forwards ? 1 : count - 1)) % count;
        static_cast<void>(select(page.components[next]));
    }

    /// Everything the parameter row can change, so that a refused proposal can be taken back whole.
    struct Kept {
        PanelHost::Values                     held;
        std::vector<mdux::medui::ReadingSlot> readings;
        std::deque<std::vector<std::int64_t>> messageValues;
        std::vector<mdux::medui::StatusSlot>  statuses;
        std::vector<mdux::medui::ScalarSlot>  scalars;
        std::vector<Series>                   charts;
        std::map<std::string_view, TrendMode> trends;
        std::map<std::string_view, Chosen>    chosen;
        std::array<float, 200>                trace;
        float                                 gain;
        bool                                  fault;
        std::size_t                           bins;
        std::vector<mdux::medui::ReadingSlot> unboundReadings;
    };

    [[nodiscard]] Kept keep() const {
        const Page& page = *pages_[page_];
        return {page.host->values(),
                page.readings,
                page.messageValues,
                page.statuses,
                page.scalars,
                page.charts,
                page.trends,
                page.chosen,
                trace_,
                sweepGain_,
                sweepFault_,
                shownBins_,
                page.unboundReadings};
    }

    void takeBack(const Kept& kept) {
        Page& page = *pages_[page_];
        page.host->restore(kept.held);
        page.readings        = kept.readings;
        page.unboundReadings = kept.unboundReadings;
        // Element by element: a message's slot views its vector, which must stay where it is.
        for (std::size_t index = 0; index < page.messageValues.size(); ++index) {
            std::ranges::copy(kept.messageValues[index], page.messageValues[index].begin());
        }
        page.statuses = kept.statuses;
        page.scalars  = kept.scalars;
        page.charts   = kept.charts;
        page.trends   = kept.trends;
        page.chosen   = kept.chosen;
        trace_        = kept.trace;
        sweepGain_    = kept.gain;
        sweepFault_   = kept.fault;
        shownBins_    = kept.bins;
    }

    /// Records the page with what was just proposed. The library is the only judge: a frame it refuses is
    /// taken back, and the reason is shown. Nothing is clamped.
    void judge(const Kept& before, std::string_view what) {
        FrameStorage scratch{pages_[page_]->screen.budget};
        const auto   list = recordPage(scratch);
        if (list) {
            verdict_ = GalleryVerdict::Accepted;
            note(std::format("accepted {}", what));
            return;
        }
        takeBack(before);
        verdict_ = verdictFor(list.error());
        note(std::format("refused {}: {}", what, mdux::medui::describe(list.error())));
    }

    [[nodiscard]] static GalleryVerdict verdictFor(mdux::medui::ScreenError error) noexcept {
        using enum mdux::medui::ScreenError;
        switch (error) {
            case RangeValueOutOfBounds:
            case ScalarOutOfRange:
            case TableCellOutOfRange:
            case DateValueRefused:
            case ReadingRefused:
            case ReadingOverflowsNode:
                return GalleryVerdict::OutOfRange;
            case RangeValueOffGrid:
                return GalleryVerdict::OffGrid;
            case ChoiceOutOfRange:
            case StateOutOfRange:
            case SelectionOutOfRange:
                return GalleryVerdict::NotInSet;
            case SelectionTooMany:
            case TableTooManyRows:
            case TableCellCountMismatch:
            case ChartTooManyPoints:
            case ChartCategoryCountMismatch:
            case WaterfallTooManyBins:
                return GalleryVerdict::TooMany;
            case NonFiniteSample:
            case ChartNonFiniteSample:
                return GalleryVerdict::NotFinite;
            case RangeAtEnd:
            case RangeCrossed:
                return GalleryVerdict::AtEnd;
            case StateNotApplicable:
            case StateNodeTooSmall:
            case StateNotLegible:
            case UnknownStateNode:
                return GalleryVerdict::State;
            default:
                return GalleryVerdict::Other;
        }
    }

    void nothing(std::string_view what) {
        verdict_ = GalleryVerdict::NothingToChange;
        note(std::format("{}: nothing to change here", what));
    }

    /// Posts the next of the page's notices, in turn (#536). A queue already full drops it and counts it.
    void postNotice() {
        namespace ms = mdux::medui;
        Page& page   = *pages_[page_];
        for (const ms::CompiledNode& node : page.screen.nodes) {
            if (const auto* toast = std::get_if<ms::ToastSpec>(&node.payload)) {
                const auto message = static_cast<std::int64_t>(notice_++ % toast->messageKeys.size());
                static_cast<void>(page.host->bind({.nodeId = node.id, .hasValue = true, .value = message}));
                note(std::format("posted notice {} to {}", message, node.id));
            }
        }
    }

    void change(Change how) {
        namespace ms                       = mdux::medui;
        Page&                         page = *pages_[page_];
        const ms::CompiledNode* const node = selectionShown_ ? page.screen.find(selected()) : nullptr;
        if (node == nullptr) {
            verdict_ = GalleryVerdict::NothingToChange;
            note("select a component first");
            return;
        }
        if (std::holds_alternative<ms::TextInputSpec>(node->payload)) {
            edit(node->id, how);
            return;
        }
        if (const auto* toast = std::get_if<ms::ToastSpec>(&node->payload)) {
            // Up posts a notice; a posted one is not taken back, and one outside the list is refused.
            if (how == Change::Up) {
                verdict_ = GalleryVerdict::Accepted;
                postNotice();
            } else if (how == Change::Refused
                       && !page.host->bind({.nodeId = node->id, .hasValue = true, .value = static_cast<std::int64_t>(toast->messageKeys.size())})) {
                verdict_ = GalleryVerdict::NotInSet;
                note(std::format("refused {}: no such message", node->id));
            } else {
                nothing(node->id);
            }
            return;
        }
        const Kept         before = keep();
        PanelHost::Values  held   = before.held;
        const std::int64_t delta  = how == Change::Down ? -1 : 1;
        std::string        what{node->id};

        if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node->payload); choice != nullptr && choice->kind == ms::ChoiceKind::Checklist) {
            // Up ticks the next item, down unticks the last, unbind leaves every item with no value.
            std::size_t which = 0;
            for (const ms::CompiledNode& earlier : page.screen.nodes) {
                const auto* other = std::get_if<ms::ChoiceSpec>(&earlier.payload);
                if (earlier.id == node->id) {
                    break;
                }
                which += other != nullptr && other->kind == ms::ChoiceKind::Checklist ? 1U : 0U;
            }
            const auto slot = std::ranges::find(held.choices, node->id, &ms::ChoiceSlot::nodeId);
            if (how == Change::Refused) {
                if (slot != held.choices.end()) {
                    slot->value = 1;
                }
            } else if (which < held.checklists.size()) {
                const std::span items = std::span{held.checklists[which]}.first(std::min(choice->keys.size(), ms::maxChoiceOptions));
                if (how == Change::Unbind) {
                    std::ranges::fill(items, std::nullopt);
                } else if (how == Change::Up) {
                    if (const auto next = std::ranges::find_if(items, [](std::optional<bool> item) { return !item.value_or(false); }); next != items.end()) {
                        *next = true;
                    }
                } else {
                    for (std::size_t item = items.size(); item > 0; --item) {
                        if (items[item - 1].value_or(false)) {
                            items[item - 1] = false;
                            break;
                        }
                    }
                }
            }
            what += how == Change::Unbind ? " unbound" : " items";
        } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node->payload)) {
            const auto slot = std::ranges::find(held.choices, node->id, &ms::ChoiceSlot::nodeId);
            if (how == Change::Unbind) {
                std::erase_if(held.choices, [&](const ms::ChoiceSlot& one) {
                    return one.nodeId == node->id;
                });
                what += " unbound";
            } else {
                // -1 is offered as the largest value an unsigned slot holds: not in the set either way.
                const std::int64_t now = slot == held.choices.end() ? -delta : std::int64_t{slot->value};
                const auto value       = how == Change::Refused ? static_cast<std::uint32_t>(ms::valueCount(*choice)) : static_cast<std::uint32_t>(now + delta);
                if (slot == held.choices.end()) {
                    held.choices.push_back({.nodeId = node->id, .value = value});
                } else {
                    slot->value = value;
                }
                what += std::format("={}", value);
            }
        } else if (const auto* range = std::get_if<ms::RangeSpec>(&node->payload)) {
            const auto slot = std::ranges::find(held.ranges, node->id, &ms::RangeSlot::nodeId);
            if (how == Change::Unbind) {
                std::erase_if(held.ranges, [&](const ms::RangeSlot& one) {
                    return one.nodeId == node->id;
                });
                what += " unbound";
            } else {
                ms::RangeSlot next = slot != held.ranges.end() ? *slot : ms::RangeSlot{.nodeId = node->id, .value = range->minimum};
                if (!range->highSource.empty() && !next.upper) {
                    next.upper = range->maximum;
                }
                if (how == Change::Refused) {
                    next.value = range->step > 1 ? range->minimum + 1 : range->maximum + range->step;
                } else if (const auto stepped = ms::steppedValue(*range, next.value, how == Change::Up)) {
                    next.value = *stepped;
                } else {
                    verdict_ = verdictFor(stepped.error());
                    note(std::format("refused {}: {}", what, ms::describe(stepped.error())));
                    return;
                }
                what += std::format("={}", next.value);
                if (slot == held.ranges.end()) {
                    held.ranges.push_back(next);
                } else {
                    *slot = next;
                }
            }
        } else if (const auto* selection = std::get_if<ms::SelectionSpec>(&node->payload)) {
            const auto slot = std::ranges::find(held.selections, node->id, &ms::SelectionSlot::nodeId);
            if (slot == held.selections.end()) {
                nothing(what);
                return;
            }
            const std::uint32_t options = static_cast<std::uint32_t>(selection->keys.size());
            std::uint32_t       mask    = slot->selected.value_or(0);
            if (how == Change::Unbind) {
                slot->selected = std::nullopt;
                what          += " unbound";
            } else {
                if (how == Change::Refused) {
                    mask = 1U << options;
                } else if (selection->mode == ms::SelectionMode::Multiple) {
                    mask = how == Change::Up ? mask | (mask + 1) : mask & (mask - 1);
                } else if (mask == 0) {
                    mask = 1;
                } else {
                    mask = how == Change::Up ? mask << 1 : mask >> 1;
                }
                slot->selected = mask;
                what          += std::format(" mask={:#b}", mask);
            }
        } else if (const auto* table = std::get_if<ms::TableSpec>(&node->payload)) {
            const auto slot = std::ranges::find(held.tables, node->id, &ms::TableSlot::nodeId);
            if (slot == held.tables.end()) {
                nothing(what);
                return;
            }
            const auto index = static_cast<std::size_t>(slot - held.tables.begin());
            if (how == Change::Unbind) {
                held.tableBound[index] = false;
                what                  += " unbound";
            } else if (how == Change::Refused) {
                held.tableBound[index]     = true;
                held.cells[index][0].value = 1000;
                slot->rows                 = std::max<std::uint32_t>(slot->rows, 1);
                slot->first                = 0;
                what                      += " cell 1=1000";
            } else if (how == Change::Down && slot->rows == 0) {
                nothing(what);
                return;
            } else {
                held.tableBound[index] = true;
                slot->rows             = static_cast<std::uint32_t>(std::int64_t{slot->rows} + delta);
                if (slot->first >= slot->rows) {
                    slot->first = 0;  // the host's choice of page, not a bound on the value
                }
                what += std::format(" rows={}", slot->rows);
            }
            static_cast<void>(table);
        } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node->payload)) {
            if (how == Change::Unbind) {
                std::erase_if(held.dates, [&](const ms::DateTimeSlot& one) {
                    return one.nodeId == node->id;
                });
                what += " unbound";
            } else {
                auto       slot    = std::ranges::find(held.dates, node->id, &ms::DateTimeSlot::nodeId);
                const bool unbound = slot == held.dates.end();
                if (unbound) {
                    const std::int64_t start = date->kind == ms::DateTimeKind::TimePicker ? 1430 : 20261208;
                    const auto         bound = ms::dateTimeSlot(*date, node->id, start);
                    if (!bound) {
                        nothing(what);
                        return;
                    }
                    slot = held.dates.insert(held.dates.end(), *bound);
                }
                // A wrong value is offered whether or not one was bound; a refusal leaves things as they were.
                if (unbound && how != Change::Refused) {
                    what += " bound";
                } else if (date->kind == ms::DateTimeKind::TimePicker) {
                    if (how == Change::Refused) {
                        slot->hour = 24;
                    } else {
                        slot->minute = static_cast<std::uint8_t>(std::int64_t{slot->minute} + delta * date->stepMinutes);
                    }
                    what += std::format("={:02}:{:02}", slot->hour, slot->minute);
                } else {
                    if (how == Change::Refused) {
                        slot->date.month = 2;
                        slot->date.day   = 31;
                    } else {
                        slot->date.day = static_cast<std::uint8_t>(std::int64_t{slot->date.day} + delta);
                    }
                    what += std::format("={}-{:02}-{:02}", int{slot->date.year}, int{slot->date.month}, int{slot->date.day});
                }
            }
        } else if (std::holds_alternative<ms::NumericDisplaySpec>(node->payload) || std::holds_alternative<ms::MessageSpec>(node->payload)) {
            auto       slot    = std::ranges::find(page.readings, node->id, &ms::ReadingSlot::nodeId);
            const bool message = std::holds_alternative<ms::MessageSpec>(node->payload);
            const bool unbound = slot == page.readings.end();
            if (how == Change::Unbind) {
                if (unbound) {
                    nothing(what);
                    return;
                }
                page.unboundReadings.push_back(*slot);
                page.readings.erase(slot);
                what += " unbound";
            } else {
                if (unbound) {
                    // Bound again, as it was before it was taken away.
                    const auto away = std::ranges::find(page.unboundReadings, node->id, &ms::ReadingSlot::nodeId);
                    if (away == page.unboundReadings.end()) {
                        nothing(what);
                        return;
                    }
                    slot = page.readings.insert(page.readings.end(), *away);
                    page.unboundReadings.erase(away);
                }
                if (unbound && how != Change::Refused) {
                    what += " bound";
                } else if (message) {
                    const auto at = std::ranges::find_if(page.messageValues, [&](const auto& values) {
                        return values.data() == slot->values.data();
                    });
                    (*at)[0]      = how == Change::Refused ? -1 : (*at)[0] + delta;
                    what         += std::format("={}", (*at)[0]);
                } else {
                    slot->value = how == Change::Refused ? 1'000'000 : slot->value + delta;
                    what       += std::format("={}", slot->value);
                }
            }
        } else if (const std::size_t states = stateCount(*node); states != 0) {
            const auto slot = std::ranges::find(page.statuses, node->id, &ms::StatusSlot::nodeId);
            if (how == Change::Unbind) {
                std::erase_if(page.statuses, [&](const ms::StatusSlot& one) {
                    return one.nodeId == node->id;
                });
                what += " unbound";
            } else {
                const auto count = static_cast<std::uint32_t>(states);
                const auto value = how == Change::Refused        ? count
                                   : slot == page.statuses.end() ? 0U
                                                                 : static_cast<std::uint32_t>(std::int64_t{slot->state} + delta);
                if (slot == page.statuses.end()) {
                    page.statuses.push_back({.nodeId = node->id, .state = value});
                } else {
                    slot->state = value;
                }
                what += std::format(" state={}", value);
            }
        } else if (const auto* scalar = std::get_if<ms::ScalarSpec>(&node->payload)) {
            const auto slot = std::ranges::find(page.scalars, node->id, &ms::ScalarSlot::nodeId);
            if (how == Change::Unbind) {
                std::erase_if(page.scalars, [&](const ms::ScalarSlot& one) {
                    return one.nodeId == node->id;
                });
                what += " unbound";
            } else {
                const std::int64_t tenth = std::max<std::int64_t>((scalar->maximum - scalar->minimum) / 10, 1);
                const std::int64_t value = how == Change::Refused       ? scalar->maximum + 1
                                           : slot == page.scalars.end() ? scalar->minimum
                                                                        : slot->value + delta * tenth;
                if (slot == page.scalars.end()) {
                    page.scalars.push_back({.nodeId = node->id, .value = value});
                } else {
                    slot->value = value;
                }
                what += std::format("={}", value);
            }
        } else if (const auto* trend = std::get_if<ms::ChartSpec>(&node->payload); trend != nullptr && trend->kind == ms::ChartKind::TrendChart) {
            TrendMode& mode = page.trends[node->id];
            if (how == Change::Unbind) {
                mode.unbound = true;
                what        += " unbound";
            } else if (how == Change::Refused) {
                mode.unbound = false;
                mode.fault   = true;
                what        += " y=NaN";
            } else {
                mode.unbound = false;
                mode.shift  += how == Change::Up ? 1U : 6U;
                what        += " history";
            }
        } else if (const auto* chart = std::get_if<ms::ChartSpec>(&node->payload)) {
            if (how == Change::Unbind) {
                std::erase_if(page.charts, [&](const Series& one) {
                    return one.nodeId == node->id;
                });
                what += " unbound";
            } else {
                auto       series  = std::ranges::find(page.charts, node->id, &Series::nodeId);
                const bool unbound = series == page.charts.end();
                if (unbound) {
                    plot(page, node->id, *chart);
                    series = std::ranges::find(page.charts, node->id, &Series::nodeId);
                }
                if (unbound && how != Change::Refused) {
                    what += " bound";
                } else if (how == Change::Refused) {
                    if (series->points.empty()) {
                        series->points.push_back({});  // every point was stepped away
                    }
                    series->points.front().y       = std::numeric_limits<float>::quiet_NaN();
                    series->points.front().present = true;
                    what                          += " y=NaN";
                } else if (how == Change::Up) {
                    ms::ChartPoint next = series->points.empty() ? ms::ChartPoint{} : series->points.back();
                    next.x             += 1.0F;
                    next.present        = true;
                    series->points.push_back(next);
                    what += std::format(" points={}", series->points.size());
                } else if (!series->points.empty()) {
                    series->points.pop_back();
                    what += std::format(" points={}", series->points.size());
                }
            }
        } else if (std::holds_alternative<ms::SignalTraceSpec>(node->payload)) {
            if (how == Change::Unbind) {
                nothing(what);
                return;
            }
            if (how == Change::Refused) {
                trace_[0] = std::numeric_limits<float>::quiet_NaN();
                what     += " sample=NaN";
            } else {
                for (float& sample : trace_) {
                    sample *= how == Change::Up ? 1.25F : 0.8F;
                }
                what += " amplitude";
            }
        } else if (std::holds_alternative<ms::SweepSpec>(node->payload)) {
            if (how == Change::Unbind) {
                nothing(what);
                return;
            }
            if (how == Change::Refused) {
                sweepFault_ = true;
                what       += " sample=NaN";
            } else {
                sweepGain_ *= how == Change::Up ? 1.25F : 0.8F;
                what       += " amplitude";
            }
        } else if (std::holds_alternative<ms::VulkanViewportSpec>(node->payload) && how != Change::Unbind) {
            shownBins_ = how == Change::Refused ? waterfallBins + 1 : how == Change::Up ? shownBins_ * 2 : shownBins_ / 2;
            what      += std::format(" bins={}", shownBins_);
        } else {
            nothing(what);
            return;
        }
        page.host->restore(held);
        judge(before, what);
    }

    /// A field's value is edited through the host's input path, as a keyboard would.
    void edit(std::string_view nodeId, Change how) {
        if (how == Change::Unbind) {
            nothing(nodeId);  // a field is always bound: its value is what the host's editor holds
            return;
        }
        namespace ms                       = mdux::medui;
        const auto* const             spec = std::get_if<ms::TextInputSpec>(&pages_[page_]->screen.find(nodeId)->payload);
        std::array<ms::InputEvent, 4> storage{};
        ms::EventQueue                queue{storage};
        static_cast<void>(queue.push(ms::FocusEvent{.kind = ms::FocusKind::Enter, .nodeId = nodeId}));
        if (how == Change::Up) {
            static_cast<void>(queue.push(ms::TextEvent{.scalar = U'1'}));
        } else if (how == Change::Refused) {
            // A digit field is offered a letter; a name or a note, a symbol its charset or font leaves out.
            static_cast<void>(queue.push(ms::TextEvent{.scalar = spec->masked ? U'A' : U'\u2603'}));
        } else {
            static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::DeleteBack}));
        }
        static_cast<void>(queue.push(ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = nodeId}));
        pages_[page_]->host->setDisabled({});  // the parameter row is the host's own change, not an operator's
        const PanelHost::Outcome outcome = pages_[page_]->host->update(queue, false, lastNow_);
        if (!outcome.editRefusal) {
            verdict_ = GalleryVerdict::Accepted;
            note(std::format("accepted {} edit", nodeId));
            return;
        }
        refuseEdit(nodeId, *outcome.editRefusal);
    }

    /// Offers the selected node the next interaction state, or the next data quality, of the closed set.
    void cycle(bool interaction) {
        namespace ms                       = mdux::medui;
        Page&                         page = *pages_[page_];
        const ms::CompiledNode* const node = selectionShown_ ? page.screen.find(selected()) : nullptr;
        if (node == nullptr) {
            verdict_ = GalleryVerdict::NothingToChange;
            note("select a component first");
            return;
        }
        constexpr std::array<std::string_view, 6> interactions{"Enabled", "Disabled", "Focused", "Pressed", "Selected", "Invalid"};
        constexpr std::array<std::string_view, 4> qualities{"Valid", "Stale", "Invalid", "OutOfRange"};
        Chosen&                                   chosen = page.chosen[node->id];
        std::uint8_t&                             tried  = interaction ? chosen.triedInteraction : chosen.triedQuality;
        tried                                            = static_cast<std::uint8_t>((tried + 1U) % (interaction ? interactions.size() : qualities.size()));
        const std::uint8_t next                          = tried;
        const Kept         before                        = keep();
        (interaction ? page.chosen[node->id].interaction : page.chosen[node->id].quality) = next;
        judge(before, std::format("{} {}", node->id, interaction ? interactions[next] : qualities[next]));
    }

    /// The page as it started.
    void reset() {
        release();
        const GalleryScreen info = pages_[page_]->info;
        // The stream data is held here and not in a page: restore it only on the page that shows it.
        for (const mdux::medui::CompiledNode& node : info.screen.nodes) {
            if (std::holds_alternative<mdux::medui::SignalTraceSpec>(node.payload)) {
                trace_ = initialTrace_;
            } else if (std::holds_alternative<mdux::medui::SweepSpec>(node.payload)) {
                sweepGain_  = 1.0F;
                sweepFault_ = false;
            } else if (std::holds_alternative<mdux::medui::VulkanViewportSpec>(node.payload)) {
                shownBins_ = waterfallBins;
            }
        }
        pages_[page_] = std::make_unique<Page>(info);
        populate(*pages_[page_]);
        selectionShown_ = false;
        verdict_        = GalleryVerdict::Ready;
        bound_          = rebind();
        note("reset");
    }

    /// A line of the log. The two fields hold 64 cells each; standard output has the whole line.
    void note(const std::string& line) {
        std::println("{}", line);
        if (line.size() <= 64) {
            log_[1] = std::move(log_[0]);
            log_[0] = line;
        } else {
            log_[0] = line.substr(0, 64);
            log_[1] = line.substr(64, 64);
        }
    }

    /// A refused edit is shown as refused, with the field's own reason.
    void refuseEdit(std::string_view nodeId, mdux::medui::InputError error) {
        using enum mdux::medui::InputError;
        verdict_ = error == ScalarNotInFont || error == ScalarNotPermitted ? GalleryVerdict::Character
                   : error == FieldAtCapacity                              ? GalleryVerdict::FieldFull
                   : error == EmptyEdit                                    ? GalleryVerdict::AtEnd
                                                                           : GalleryVerdict::Other;
        note(std::format("refused {}: {}", nodeId.empty() ? "edit" : nodeId, mdux::medui::describe(error)));
    }

    /// One event to the page, which withholds what a component shown `Disabled` would have done.
    void forward(mdux::medui::EventQueue& single, std::uint64_t nowMs) {
        Page&                         page = *pages_[page_];
        std::vector<std::string_view> disabled;
        for (const auto& [nodeId, chosen] : page.chosen) {
            if (chosen.interaction == static_cast<std::uint8_t>(mdux::medui::InteractionState::Disabled)) {
                disabled.push_back(nodeId);
            }
        }
        page.host->setDisabled(std::move(disabled));
        const PanelHost::Outcome outcome = page.host->update(single, false, nowMs);
        if (!outcome.withheld.empty()) {
            note(std::format("ignored: {} is disabled", outcome.withheld));
        }
        report(outcome);
    }

    /// Logs what a press resolved to. Nothing is executed.
    void report(const PanelHost::Outcome& outcome) {
        namespace ms = mdux::medui;
        // A completed confirmation is the only way a `ConfirmAction` reaches the host (#540).
        if (outcome.criticalAction && outcome.criticalAction->mode) {
            note(std::format("confirmed: {} {} event={} req={}",
                             outcome.criticalAction->nodeId,
                             ms::toWire(*outcome.criticalAction->mode),
                             ms::toWire(outcome.criticalAction->event),
                             outcome.criticalAction->requirement));
        }
        // A quantity reaches the host only once its read-back is confirmed (#541). The value is in fixed point.
        if (outcome.committed) {
            note(std::format("quantity: {} value={} decimals={} unit={} limit={} req={}",
                             outcome.committed->nodeId,
                             outcome.committed->value,
                             unsigned{outcome.committed->fractionDigits},
                             outcome.committed->unitId,
                             ms::toWire(outcome.committed->breach),
                             outcome.committed->requirement));
        }
        // An alarm limit reaches the host only once confirmed (#542). One limit changes; its partner stays.
        if (outcome.limit) {
            note(std::format("limit: {} {} value={} was={} partner={} decimals={} unit={} req={}",
                             outcome.limit->nodeId,
                             ms::toWire(outcome.limit->side),
                             outcome.limit->value,
                             outcome.limit->previous,
                             outcome.limit->partner,
                             unsigned{outcome.limit->fractionDigits},
                             outcome.limit->unitId,
                             outcome.limit->requirement));
        }
        if (outcome.buttonSource == "gallery.notice") {
            postNotice();
        }
        if (outcome.editRefusal) {
            // The field being typed into: the focused one, or the target of the on-screen key pressed.
            refuseEdit(pages_[page_]->host->focused(), *outcome.editRefusal);
        }
        if (!outcome.pressed) {
            return;
        }
        const ms::PressAction& action = *outcome.pressed;
        if (action.navigation.declared()) {
            navigate(action, false);
        }
        std::string            line{action.nodeId};
        if (action.event) {
            line += std::format(" event={}", ms::toWire(*action.event));
        } else if (action.command) {
            constexpr std::array<std::string_view, 7> names{"open", "cancel", "choose", "previous-page", "next-page", "step-back", "step-forward"};
            line += std::format(" {} option={}", names[static_cast<std::size_t>(*action.command)], action.option);
        } else if (action.value) {
            line += std::format(" value={}", *action.value);
        } else if (!action.source.empty()) {
            line += std::format(" source={} option={}", action.source, action.option);
        }
        if (!action.requirement.empty()) {
            line += std::format(" req={}", action.requirement);
        }
        note("press: " + line);
    }

    [[nodiscard]] std::vector<mdux::medui::StateSlot> pageStates(const Page& page) const {
        namespace ms = mdux::medui;
        std::vector<ms::StateSlot> states;
        for (const auto& [nodeId, chosen] : page.chosen) {
            if (chosen.interaction != 0 || chosen.quality != 0) {
                states.push_back({.nodeId = nodeId, .interaction = chosen.interaction, .quality = chosen.quality});
            }
        }
        // Where the keyboard is. A node that cannot show an interaction state is left as it is, and one whose
        // interaction state was chosen shows that one; a chosen data quality is kept beside the focus.
        // Under a layer the page's own focus is not shown; a `CriticalButton` the layer's keyboard reaches is.
        const bool             layered = !keyedLayer_.empty();
        const std::string_view focused = layered ? layerKeys_.focused() : page.host->focused();
        if (!focused.empty() && (!layered || panel(keyedLayer_).screen.find(focused) == nullptr)) {
            if (const ms::CompiledNode* const node = page.screen.find(focused)) {
                const auto    held = std::ranges::find(states, node->id, &ms::StateSlot::nodeId);
                ms::StateSlot slot = held != states.end() ? *held : ms::StateSlot{.nodeId = node->id};
                if (slot.interaction == 0) {
                    slot.interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused);
                    slot.option      = static_cast<std::uint8_t>(layered ? layerKeys_.focusedOption() : page.host->focusedOption());
                    if (ms::StateBinding::create(page.screen, std::span{&slot, 1})) {
                        if (held != states.end()) {
                            *held = slot;
                        } else {
                            states.push_back(slot);
                        }
                    }
                }
            }
        }
        return states;
    }

    void tick(std::uint64_t nowMs) {
        const std::uint64_t seconds = nowMs / 1000;
        const std::uint64_t day     = 15U * 3600U + 4U * 60U + 9U + seconds;
        clock_.hour                 = static_cast<std::uint8_t>(day / 3600 % 24);
        clock_.minute               = static_cast<std::uint8_t>(day / 60 % 60);
        clock_.second               = static_cast<std::uint8_t>(day % 60);
        traceOldest_                = static_cast<std::size_t>(nowMs / 20 % trace_.size());
    }

    [[nodiscard]] std::string contextLine() const {
        return std::format("{} {} {} {}/{}",
                           galleryLocales[locale_],
                           galleryThemes[theme_],
                           rightToLeft() ? "RTL layout preview" : "LTR",
                           page_ + 1,
                           pages_.size());
    }

    /// ASCII to scalars: everything the shell writes is ids, tags and numbers.
    [[nodiscard]] static std::u32string wide(std::string_view text) {
        return std::u32string{text.begin(), text.end()};
    }

    const GalleryAssets*                                assets_;
    mdux::medui::ScreenPackage                          shellBase_;
    mdux::medui::ScreenPackage                          shell_;
    std::array<std::unique_ptr<Page>, galleryPageCount> pages_{};
    std::size_t                                         page_{0};
    mdux::medui::ProductPackage                         product_{mdux::medui::generated::product_gallery::package()};
    mdux::medui::Navigator                              navigator_{product_};
    std::array<ModalPanel, 3>                           layers_{};  ///< the notice, the dialog and the message box
    mdux::medui::PressLatch                             layerLatch_{};
    mdux::medui::KeyboardOperator                       layerKeys_{};
    std::string_view                                    keyedLayer_{};
    std::uint64_t                                       lastNow_{0};
    std::size_t                                         notice_{0};  ///< which of a page's notices is posted next
    std::size_t                                         locale_{0};
    std::size_t                                         theme_{0};
    mdux::medui::LayoutDirection                        direction_{mdux::medui::LayoutDirection::LeftToRight};
    bool                                                bound_{false};
    mdux::medui::LocaleBinding                          shellText_{};
    mdux::medui::LocaleBinding                          pageText_{};
    mdux::medui::ThemeBinding                           shellTheme_{};
    mdux::medui::ThemeBinding                           pageTheme_{};
    mdux::medui::ImageBinding                           image_{};
    mdux::medui::PressLatch                             shellLatch_{};
    GalleryVerdict                                      verdict_{GalleryVerdict::Ready};
    std::array<std::string, 2>                          log_{};
    std::array<float, 200>                              trace_{};
    std::size_t                                         traceOldest_{0};
    std::size_t                                         shownBins_{waterfallBins};
    std::array<float, 200>                              initialTrace_{};
    float                                               sweepGain_{1.0F};   ///< the synthetic sweeps' amplitude
    bool                                                sweepFault_{false};  ///< a sample that is not a number is offered
    bool                                                selectionShown_{false};
    mdux::medui::CivilTime                              clock_{.year = 2026, .month = 12, .day = 8, .hour = 15, .minute = 4, .second = 9};
};

}  // namespace mdux::examples
