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
        for (std::size_t row = 0; row < waterfallRows; ++row) {
            for (std::size_t bin = 0; bin < waterfallBins; ++bin) {
                waterfall_[row * waterfallBins + bin] = static_cast<float>((row * 3 + bin) % 17) / 16.0F;
            }
        }
        const auto screens = galleryPages();
        for (std::size_t index = 0; index < screens.size(); ++index) {
            pages_[index] = std::make_unique<Page>(screens[index]);
            populate(*pages_[index]);
        }
        bound_ = rebind();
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
    /// What the last request was answered with.
    [[nodiscard]] GalleryVerdict verdict() const noexcept {
        return verdict_;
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

    [[nodiscard]] bool show(std::size_t page, std::size_t locale, std::size_t theme, bool rightToLeft) {
        if (page >= pages_.size() || locale >= galleryLocales.size() || theme >= galleryThemes.size()) {
            return false;
        }
        release();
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
        if (overflowed) {
            shellLatch_.cancel();
            report(pages_[page_]->host->update(queue, true, nowMs));
            return;
        }
        std::array<ms::InputEvent, 1> one{};
        ms::EventQueue                single{one};
        while (const auto event = queue.pop()) {
            static_cast<void>(single.push(*event));
            report(pages_[page_]->host->update(single, false, nowMs));
            if (const auto* pointer = std::get_if<ms::PointerEvent>(&*event)) {
                shellPointer(*pointer);
            } else if (const auto* focus = std::get_if<ms::FocusEvent>(&*event); focus != nullptr && focus->kind == ms::FocusKind::Leave) {
                shellLatch_.cancel();
            }
        }
        // Time passes for a held control even when nothing arrived.
        report(pages_[page_]->host->update(single, false, nowMs));
        tick(nowMs);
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

        std::vector<ms::SignalSlot>   signals;
        std::vector<ms::ViewportSlot> viewports;
        const ms::SampleRing          ring{.storage = trace_, .oldest = traceOldest_, .count = trace_.size()};
        const ms::WaterfallGrid       grid{.storage = waterfall_, .bins = waterfallBins, .oldestRow = 0, .rowCount = waterfallRows};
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

        PanelExtras extras{};
        extras.theme    = pageTheme_;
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
        for (const auto error : {made(ms::SignalBinding::create(page.screen, signals), extras.signals),
                                 made(ms::ViewportBinding::create(page.screen, viewports), extras.viewports),
                                 made(ms::ReadingBinding::create(page.screen, page.readings, &clock_, "Theme.Colors.Title"), extras.readings),
                                 made(ms::StatusBinding::create(page.screen, page.statuses), extras.status),
                                 made(ms::ScalarBinding::create(page.screen, page.scalars), extras.scalars),
                                 made(ms::ChartBinding::create(page.screen, charts), extras.charts)}) {
            if (error) {
                return mdux::core::err(*error);
            }
        }
        const std::vector<ms::StateSlot> states = pageStates(page);
        return page.host->record(pageText_, image_, storage, states, nullptr, extras);
    }

private:
    static constexpr std::size_t waterfallRows = mdux::medui::maxWaterfallRows;
    static constexpr std::size_t waterfallBins = mdux::medui::maxWaterfallBins;

    struct Series {
        std::string_view                     nodeId;
        std::uint8_t                         series{0};
        std::vector<mdux::medui::ChartPoint> points;
    };

    /// One page: its screen in the arrangement shown, its controls and the values it reads.
    struct Page {
        explicit Page(const GalleryScreen& screenInfo) : info{screenInfo}, screen{screenInfo.screen} {}
        GalleryScreen                         info;
        mdux::medui::ScreenPackage            screen;
        std::unique_ptr<PanelHost>            host;
        std::vector<mdux::medui::ReadingSlot> readings;
        std::deque<std::vector<std::int64_t>> messageValues;  ///< a deque: a slot views its element
        std::vector<mdux::medui::StatusSlot>  statuses;
        std::vector<mdux::medui::ScalarSlot>  scalars;
        std::vector<Series>                   charts;
    };

    /// The value a control or a reading starts with. A control not listed starts with none.
    [[nodiscard]] static std::optional<std::int64_t> initialValue(std::string_view nodeId) {
        static constexpr std::array<std::pair<std::string_view, std::int64_t>, 20> values{
            {
             {"lock", 1},          {"lamp", 0},         {"mode", 1},    {"mode-wide", 0}, {"view", 2},          {"category", 0b10},
             {"profile", 0b100},   {"items", 0b1001},   {"level", 40},  {"count", 20},    {"turn", 50},         {"appointment", 20261208},
             {"start-time", 1430}, {"month", 20261208}, {"records", 7}, {"channels", 5},  {"temperature", 375}, {"condition", 1},
             {"progress", 40},     {"fill", 85},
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
        if (nodeId == "rate") {
            return 16;
        }
        return std::nullopt;
    }

    void populate(Page& page) {
        namespace ms                  = mdux::medui;
        const GalleryFont* const body = assets_->font(GalleryAssets::bodyFont(page.info.face));
        page.host                     = std::make_unique<PanelHost>(page.screen, body->package, galleryLocales[locale_]);
        for (const ms::CompiledNode& node : page.screen.nodes) {
            const std::optional<std::int64_t> value = initialValue(node.id);
            if (const auto* number = std::get_if<ms::NumericDisplaySpec>(&node.payload)) {
                page.readings.push_back(
                    {.nodeId = node.id, .rendering = number->templateId == "TPL-GA-TEMPERATURE" ? "##.# °C" : "###", .value = value.value_or(0)});
            } else if (std::holds_alternative<ms::MessageSpec>(node.payload)) {
                auto& values = page.messageValues.emplace_back(node.id == "pending" ? std::vector<std::int64_t>{5} : std::vector<std::int64_t>{125, 0});
                page.readings.push_back({.nodeId = node.id, .rendering = {}, .value = 0, .values = values});
            } else if (std::holds_alternative<ms::StatusIndicatorSpec>(node.payload)) {
                page.statuses.push_back({.nodeId = node.id, .state = static_cast<std::uint32_t>(value.value_or(0))});
            } else if (std::holds_alternative<ms::ScalarSpec>(node.payload)) {
                if (value) {
                    page.scalars.push_back({.nodeId = node.id, .value = *value});
                }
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
        static_cast<void>(pages_[page_]->host->update(queue, false, 0));
    }

    [[nodiscard]] bool rebind() {
        namespace ms             = mdux::medui;
        const auto shellArranged = shellBase_.variant(direction_);
        if (!shellArranged) {
            std::cerr << "gallery: the shell has no such arrangement\n";
            return false;
        }
        shell_ = *shellArranged;
        for (const std::unique_ptr<Page>& page : pages_) {
            const auto arranged = page->info.screen.variant(direction_);
            if (!arranged) {
                std::cerr << "gallery: a page has no such arrangement\n";
                return false;
            }
            page->screen = *arranged;  // in place: the host keeps pointing at it
            page->host->setLocale(galleryLocales[locale_]);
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
        image_      = {};
        if (!page.screen.approvedImagePackages.empty()) {
            const auto image = ms::ImageBinding::create(page.screen, assets_->image, gallery_image_json(), gallery_image_pixels());
            if (!image) {
                std::cerr << "gallery: the image was refused: " << ms::describe(image.error()) << '\n';
                return false;
            }
            image_ = *image;
        }
        return true;
    }

    /// The face's text package for the current locale, checked against the screen it was baked for. There is
    /// no fallback to another locale.
    [[nodiscard]] bool bindText(const mdux::medui::ScreenPackage& screen, GalleryFace face, mdux::medui::TextBinding& into) const {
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
        const GalleryText& text = assets_->texts[static_cast<std::size_t>(face)][locale_];
        const auto         made = mdux::medui::TextBinding::create(screen, body->package, text.package, text.json, text.runs, roles);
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
        const auto             press = ms::resolvePress(shell_, pointer.x, pointer.y);
        const bool             hit   = press.has_value() && press->has_value();
        const std::string_view node  = hit ? (*press)->nodeId : std::string_view{};
        if (pointer.kind == ms::PointerKind::Down) {
            shellLatch_.arm(node, 0);
        } else if (pointer.kind == ms::PointerKind::Up && shellLatch_.release(node, 0) && hit) {
            command((*press)->source);
        }
    }

    void command(std::string_view source) {
        const std::size_t pages = pages_.size();
        if (source == "gallery.page.next") {
            static_cast<void>(show((page_ + 1) % pages, locale_, theme_, rightToLeft()));
        } else if (source == "gallery.page.previous") {
            static_cast<void>(show((page_ + pages - 1) % pages, locale_, theme_, rightToLeft()));
        } else if (source == "gallery.language") {
            static_cast<void>(show(page_, (locale_ + 1) % galleryLocales.size(), theme_, rightToLeft()));
        } else if (source == "gallery.theme") {
            static_cast<void>(show(page_, locale_, (theme_ + 1) % galleryThemes.size(), rightToLeft()));
        } else if (source == "gallery.direction") {
            static_cast<void>(show(page_, locale_, theme_, !rightToLeft()));
        } else {
            verdict_ = GalleryVerdict::NothingToChange;
        }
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

    /// Logs what a press resolved to. Nothing is executed.
    void report(const PanelHost::Outcome& outcome) {
        namespace ms = mdux::medui;
        if (outcome.editRefusal) {
            // The field being typed into: the focused one, or the target of the on-screen key pressed.
            refuseEdit(pages_[page_]->host->focused(), *outcome.editRefusal);
        }
        if (!outcome.pressed) {
            return;
        }
        const ms::PressAction& action = *outcome.pressed;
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
        // Where the keyboard is. A node that cannot show an interaction state is left as it is.
        if (const std::string_view focused = page.host->focused(); !focused.empty()) {
            if (const ms::CompiledNode* const node = page.screen.find(focused)) {
                const ms::StateSlot slot{.nodeId      = node->id,
                                         .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused),
                                         .option      = static_cast<std::uint8_t>(page.host->focusedOption())};
                if (ms::StateBinding::create(page.screen, std::span{&slot, 1})) {
                    states.push_back(slot);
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
    std::size_t                                         locale_{0};
    std::size_t                                         theme_{0};
    mdux::medui::LayoutDirection                        direction_{mdux::medui::LayoutDirection::LeftToRight};
    bool                                                bound_{false};
    mdux::medui::TextBinding                            shellText_{};
    mdux::medui::TextBinding                            pageText_{};
    mdux::medui::ThemeBinding                           shellTheme_{};
    mdux::medui::ThemeBinding                           pageTheme_{};
    mdux::medui::ImageBinding                           image_{};
    mdux::medui::PressLatch                             shellLatch_{};
    GalleryVerdict                                      verdict_{GalleryVerdict::Ready};
    std::array<std::string, 2>                          log_{};
    std::array<float, 200>                              trace_{};
    std::size_t                                         traceOldest_{0};
    std::array<float, waterfallRows * waterfallBins>    waterfall_{};
    mdux::medui::CivilTime                              clock_{.year = 2026, .month = 12, .day = 8, .hour = 15, .minute = 4, .second = 9};
};

}  // namespace mdux::examples
