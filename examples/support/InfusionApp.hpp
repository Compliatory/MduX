// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — examples/support
// Role: The host of the illustrative infusion controller: it binds values, carries events and records what the compiled screens draw (#562).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-059 Screens, layers and navigation
// Compliance: ADR-083 Screen lock and cleaning mode
// Compliance: ADR-093 The illustrative infusion controller
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: This file must never draw. Every rectangle, glyph and mark of a frame is recorded by `ms::render()` or by
//      `PanelHost::record()` over a compiled screen; `tests/examples/check_host_draws_nothing.py` refuses a
//      `DrawList::add*` call or a `draw::` primitive in this file and in the example. A control the dictionary lacks is
//      a finding in `docs/medui/infusion-controller-sufficiency.md`, never a host drawing. Every binding
//      recorded with a frame passes through `stamp()` (ADR-094): a kind added to `recordFrame()` or `recordPage()` and
//      left out of it is refused as unstamped on a screen that requires its value.
//
// **Illustrative only.** The identity, the values, the drug names, the limits and the alarms are fictional
// demonstration data; none is clinical, and nothing here is validated, certified or production-ready.
//
// ## Include order
//
// After `import std;` and the imports `ComponentGalleryExample.cpp` makes, then `MonitorFrame.hpp` and
// `PanelReplay.hpp`.

#pragma once

namespace mdux::examples {

inline constexpr std::array<std::string_view, 4> infusionLocales{"en-US", "fr-FR", "ru-RU", "vi-VN"};
inline constexpr std::array<std::string_view, 3> infusionThemes{"light", "dark", "high-contrast"};

struct InfusionText {
    mdux::text::TextPackage    package{};
    std::span<const std::byte> json{};
    std::span<const std::byte> runs{};
};

/// Every committed package the product joins its screens to, parsed once and never moved.
struct InfusionAssets {
    mdux::font::FontPackage                           font{};
    std::span<const std::byte>                        atlas{};
    std::array<InfusionText, infusionLocales.size()>  texts{};
    std::vector<mdux::theme::ThemePackage>            themes{};

    InfusionAssets()                                 = default;
    InfusionAssets(const InfusionAssets&)            = delete;
    InfusionAssets& operator=(const InfusionAssets&) = delete;

    [[nodiscard]] static std::string_view asText(std::span<const std::byte> bytes) noexcept {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    [[nodiscard]] static std::unique_ptr<InfusionAssets> load() {
        auto assets = std::make_unique<InfusionAssets>();
        bool good   = true;
        auto font   = mdux::font::FontPackage::parse(asText(infusion_font_json()));
        good        = good && font.has_value();
        if (font) {
            assets->font  = std::move(*font);
            assets->atlas = infusion_font_atlas();
        }
        const auto text = [&](std::size_t at, std::span<const std::byte> json, std::span<const std::byte> runs) {
            auto parsed = mdux::text::TextPackage::parse(asText(json));
            good        = good && parsed.has_value();
            if (parsed) {
                assets->texts[at] = {std::move(*parsed), json, runs};
            }
        };
        text(0, infusion_text_en_json(), infusion_text_en_runs());
        text(1, infusion_text_fr_json(), infusion_text_fr_runs());
        text(2, infusion_text_ru_json(), infusion_text_ru_runs());
        text(3, infusion_text_vi_json(), infusion_text_vi_runs());
        for (const auto json : {infusion_theme_light_json(), infusion_theme_dark_json(), infusion_theme_contrast_json()}) {
            auto parsed = mdux::theme::ThemePackage::parse(asText(json));
            good        = good && parsed.has_value();
            if (parsed) {
                assets->themes.push_back(std::move(*parsed));
            }
        }
        if (!good) {
            std::cerr << "infusion: a committed package did not parse\n";
            return nullptr;
        }
        return assets;
    }
};

/// The product as a host runs it: the frame, seven pages, the drug dialog over the drug page, the navigator that
/// follows the compiled graph, and the frame's lock. The host holds state and records; the screens draw.
class InfusionApp {
public:
    static constexpr std::size_t pageCount = 7;

    explicit InfusionApp(const InfusionAssets& assets) : assets_{&assets}, navigator_{product_} {}

    /// Presents the product in a locale, theme and arrangement. Everything an operator had begun ends and an open layer closes;
    /// the page shown, the lock and what the host validated are kept.
    [[nodiscard]] bool show(std::size_t locale, std::size_t theme, bool rightToLeft) {
        namespace ms = mdux::medui;
        // An index outside the approved set is refused before anything changes (ADR-091): no fallback to another locale.
        if (locale >= infusionLocales.size() || theme >= infusionThemes.size()) {
            return false;
        }
        abandon();  // what the host holds is about to change: a snapshot settled before this is no longer one (ADR-094)
        owner_ = Owner::None;
        if (started_) {
            tickAll();
            if (const auto left = boundValue(0, "remaining")) {
                remainingMs_ = *left;  // the time left runs on through a change of presentation
            }
        }
        latch_.cancel();  // a press does not cross a locale: its release after the change activates nothing
        locale_      = locale;
        theme_       = theme;
        direction_   = rightToLeft ? ms::LayoutDirection::RightToLeft : ms::LayoutDirection::LeftToRight;
        if (!build(frame_, frameBase()) || !build(dialog_, dialogBase())) {
            return false;
        }
        const auto bases = pageBases();
        for (std::size_t index = 0; index < pageCount; ++index) {
            if (!build(pages_[index], bases[index])) {
                return false;
            }
        }
        frame_.host->setLocked(locked_);
        // The page the operator was on is reopened, with the frame; an open modal layer is closed, as is every pending gesture.
        const std::string_view shown = started_ && product_.indexOf(navigator_.screen()) < pageCount ? navigator_.screen() : product_.start;
        if (!goTo(shown)) {
            return false;
        }
        // Only a real start takes the demonstration values. A change of presentation rebuilds the panels and puts what the host
        // validated back: the drug in force, the quantities and limits confirmed, and the journal.
        if (!started_) {
            started_ = true;
            events_.clear();
            appliedDrug_          = 0;
            appliedConcentration_ = 0;
        }
        seed();
        tickAll();  // the rebuilt countdown runs from now, not from the next update
        return true;
    }

    [[nodiscard]] std::string_view screen() const noexcept {
        return navigator_.screen();
    }
    [[nodiscard]] std::string_view layer() const noexcept {
        return navigator_.layer();
    }
    [[nodiscard]] bool locked() const noexcept {
        return locked_;
    }
    [[nodiscard]] std::size_t pageIndex() const noexcept {
        return product_.indexOf(navigator_.screen());
    }
    [[nodiscard]] mdux::core::ColorRgba8 ground() const noexcept {
        return frame_.theme.ground();
    }
    [[nodiscard]] const mdux::medui::ScreenPackage& frameScreen() const noexcept {
        return frame_.screen;
    }
    [[nodiscard]] const mdux::medui::ScreenPackage& pageScreen() const noexcept {
        return pages_[std::min(pageIndex(), pageCount - 1)].screen;
    }
    [[nodiscard]] const mdux::medui::ScreenPackage& dialogScreen() const noexcept {
        return dialog_.screen;
    }
    [[nodiscard]] mdux::medui::ProductPackage product() const noexcept {
        return product_;
    }
    [[nodiscard]] std::string_view lastAction() const noexcept {
        return lastAction_;
    }
    /// What the host was asked to do, in order: a confirmed command with its trace, an alarm request, an answer to the drug
    /// dialog, a committed quantity or limit. The host acts on these; this reference host only records them.
    [[nodiscard]] const std::vector<std::string>& events() const noexcept {
        return events_;
    }
    /// The drug and concentration in force (positions in their lists): changed only by a confirmed dialog.
    /// The values the host holds as confirmed, in the fixed point of their controls.
    [[nodiscard]] std::int64_t rateInForce() const noexcept {
        return rate_;
    }
    [[nodiscard]] std::pair<std::int64_t, std::int64_t> pressureLimitsInForce() const noexcept {
        return {pressureLow_, pressureHigh_};
    }
    /// The value a page's control is bound to now, or nothing.
    [[nodiscard]] std::optional<std::int64_t> boundValue(std::size_t page, std::string_view node) {
        for (const mdux::medui::NamedControl& control : pages_[page].host->observe()) {
            if (control.nodeId == node && control.hasValue) {
                return control.value;
            }
        }
        return std::nullopt;
    }
    [[nodiscard]] std::uint32_t runStateInForce() const noexcept {
        return runState_;
    }
    [[nodiscard]] bool audioPaused() const noexcept {
        return audioPaused_;
    }
    /// The number of alarms the host holds unacknowledged.
    [[nodiscard]] std::size_t unacknowledgedAlarms() const noexcept {
        return static_cast<std::size_t>(std::count_if(alarms_.begin(), alarms_.begin() + static_cast<std::ptrdiff_t>(alarmCount_), [](const mdux::medui::AlarmEntry& e) { return !e.acknowledged; }));
    }
    [[nodiscard]] std::uint32_t drugInForce() const noexcept {
        return appliedDrug_;
    }
    [[nodiscard]] std::uint32_t concentrationInForce() const noexcept {
        return appliedConcentration_;
    }

    /// Shows the page the product names, as a host's own choice and not an operator's move.
    [[nodiscard]] bool open(std::string_view screenId) {
        abandon();  // what the host holds is about to change: a snapshot settled before this is no longer one (ADR-094)
        return goTo(screenId);
    }

    /// The operator's gesture, as down, move and up events. **One rule routes it: a gesture belongs to the target where it began
    /// until its release.** A press that begins on a control the compiled graph resolves (the frame, an open layer, a control
    /// that declares a way) is the graph's: it completes only if released on the same control, and every release clears it.
    /// One that begins on a page is the page's host's, whatever is under the pointer later, so the host sees the movement that
    /// cancels a hold. While the screen is locked nothing but the lock sees any event.
    void pointer(mdux::medui::PointerKind kind, mdux::core::Px x, mdux::core::Px y, std::uint64_t nowMs) {
        namespace ms = mdux::medui;
        abandon();  // what the host holds is about to change: a snapshot settled before this is no longer one (ADR-094)
        now_         = nowMs;
        tickAll();
        const ms::PointerEvent event{.kind = kind, .x = x, .y = y};
        if (locked_) {
            owner_ = Owner::None;
            latch_.cancel();
            toFrame(event);
            return;
        }
        Panel& page = pages_[std::min(pageIndex(), pageCount - 1)];
        if (kind == ms::PointerKind::Cancel) {
            owner_ = Owner::None;
            latch_.cancel();
            toPage(page, event);
            return;
        }
        if (kind == ms::PointerKind::Down) {
            latch_.cancel();
            owner_ = Owner::None;
            const ms::ScreenPackage* const layerScreen = navigator_.layer().empty() ? nullptr : &dialog_.screen;
            const auto routed = ms::resolveProductPress(navigator_, &frame_.screen, page.screen, layerScreen, x, y, rightToLeft(), nowMs, frame_.host->lockBinding());
            const bool hit    = routed.has_value() && routed->has_value();
            if (hit && ((*routed)->frame || layerScreen != nullptr || (*routed)->press.navigation.declared())) {
                latch_.arm((*routed)->press.nodeId, 0);
                owner_ = Owner::Graph;
            } else if (layerScreen == nullptr) {
                owner_ = Owner::Page;
                toPage(page, event);
            }  // beneath an open layer nothing resolves: the gesture belongs to no one
            return;
        }
        if (owner_ == Owner::Page) {
            toPage(page, event);
            if (kind == ms::PointerKind::Up) {
                owner_ = Owner::None;
            }
            return;
        }
        if (owner_ != Owner::Graph || kind != ms::PointerKind::Up) {
            return;  // a move over the graph's control changes nothing; a gesture with no owner is no gesture
        }
        // The graph's release, resolved or not: the latch is cleared either way.
        owner_ = Owner::None;
        const ms::ScreenPackage* const layerScreen = navigator_.layer().empty() ? nullptr : &dialog_.screen;
        const auto routed = ms::resolveProductPress(navigator_, &frame_.screen, page.screen, layerScreen, x, y, rightToLeft(), nowMs, frame_.host->lockBinding());
        const bool hit    = routed.has_value() && routed->has_value();
        const bool completes = hit && latch_.release((*routed)->press.nodeId, 0) && ((*routed)->press.navigation.declared() || !(*routed)->press.answer.empty());
        latch_.cancel();
        if (!completes) {
            return;
        }
        // An answer is resolved before the layer closes: only Confirm applies what the drug page holds.
        if (!(*routed)->press.answer.empty()) {
            answerDialog((*routed)->press.answer);
        }
        const auto next = navigator_.follow((*routed)->press, (*routed)->frame, nowMs);
        lastAction_     = next.has_value() ? "navigate" : ms::describe(next.error());
        if (next.has_value()) {
            releaseGestures();  // every doubt cancels: nothing armed on a page survives a move or a layer
        }
    }

    void tap(mdux::core::Px x, mdux::core::Px y, std::uint64_t nowMs) {
        pointer(mdux::medui::PointerKind::Down, x, y, nowMs);
        pointer(mdux::medui::PointerKind::Up, x, y, nowMs);
    }

    /// The host lost input focus: nothing begun survives it (the library's rule is that every doubt cancels).
    void loseFocus(std::uint64_t nowMs) {
        abandon();  // what the host holds is about to change: a snapshot settled before this is no longer one (ADR-094)
        now_ = nowMs;
        releaseGestures();
        std::array<mdux::medui::InputEvent, mdux::medui::maxInputEvents> storage{};
        mdux::medui::EventQueue                                          queue{storage};
        consume("frame", frame_.host->update(queue, true, now_));
        for (Panel& page : pages_) {
            consume(page.screen.id, page.host->update(queue, true, now_));
        }
    }

    /// Time passes for the frame's lock and the page's durations, with no input.
    void advance(std::uint64_t nowMs) {
        abandon();  // what the host holds is about to change: a snapshot settled before this is no longer one (ADR-094)
        now_ = nowMs;
        toFrame(std::nullopt);
        toPage(pages_[std::min(pageIndex(), pageCount - 1)], std::nullopt);
        tickAll();
    }

    /// The centre of a node of a screen, for a press on it.
    [[nodiscard]] static std::optional<mdux::medui::SurfacePoint> centre(const mdux::medui::ScreenPackage& screen, std::string_view nodeId) {
        const mdux::medui::CompiledNode* const node = screen.find(nodeId);
        if (node == nullptr) {
            return std::nullopt;
        }
        return mdux::medui::SurfacePoint{.x = node->bounds.x + node->bounds.width / 2, .y = node->bounds.y + node->bounds.height / 2};
    }

    /// The centre of a part of one of the frame's controls, such as the lock's handle.
    [[nodiscard]] std::optional<mdux::medui::SurfacePoint> framePart(std::string_view node, std::string_view part) {
        return frame_.host->locate(node, part);
    }

    /// The centre of a part of a control of the page shown, such as a row of the drug list.
    [[nodiscard]] std::optional<mdux::medui::SurfacePoint> pagePart(std::string_view node, std::string_view part) {
        return pages_[std::min(pageIndex(), pageCount - 1)].host->locate(node, part);
    }

    /// The centre of a part of the drug dialog (its answers are parts 0 and 1), for a press on it.
    [[nodiscard]] std::optional<mdux::medui::SurfacePoint> dialogPart(std::string_view part) {
        return dialog_.host->locate("dialog", part);
    }

    [[nodiscard]] mdux::draw::DrawBudget budget() const noexcept {
        mdux::draw::DrawBudget largest = frame_.screen.budget;
        for (const Panel& page : pages_) {
            largest.maxVertices = std::max(largest.maxVertices, page.screen.budget.maxVertices);
            largest.maxIndices  = std::max(largest.maxIndices, page.screen.budget.maxIndices);
            largest.maxCommands = std::max(largest.maxCommands, page.screen.budget.maxCommands);
        }
        return largest;
    }

    [[nodiscard]] mdux::draw::DrawBudget layerBudget() const noexcept {
        return mdux::medui::layerBudget(dialog_.screen.budget);
    }

    /// Ends a frame's input and update and names what the host now holds as one snapshot (#437, ADR-094): the one for
    /// the frame after the last captured. `pointer()`, `advance()`, `loseFocus()`, `open()` and `show()` are this host's
    /// consume and update steps. Each of them gives up a snapshot settled before it, so that values read after a change
    /// are never recorded under the identity of the ones read before: a host settles again before it records again.
    /// A frame settled earlier and never captured is given up. Every value recorded until `captured()` is stamped with
    /// this identity, and `infusion-device`, which requires a snapshot, draws from nothing else.
    [[nodiscard]] bool settle() noexcept {
        namespace ms = mdux::medui;
        boundary_.abandon();
        stamp_.reset();
        const auto id = ms::SnapshotId::create("infusion-controller");
        if (!id || !boundary_.consume() || !boundary_.update()) {
            return false;
        }
        const auto last = boundary_.lastFrame();
        stamp_          = ms::SnapshotStamp{.id = *id, .frame = last.has_value() ? *last + 1 : 1};
        return true;
    }

    /// The frame's lists were recorded from the settled snapshot and are handed on: it is the last frame now, and the
    /// snapshot is spent. Returns the frame number, or nothing when no settled snapshot was there to capture.
    [[nodiscard]] std::optional<std::uint64_t> captured() noexcept {
        if (!stamp_.has_value() || !boundary_.bind(*stamp_) || !boundary_.render()) {
            abandon();
            return std::nullopt;
        }
        const auto done = boundary_.capture();
        stamp_.reset();
        return done ? std::optional{done->frame} : std::nullopt;
    }

    /// Gives up the settled frame: nothing was captured from it and the last captured frame stays the last.
    void abandon() noexcept {
        boundary_.abandon();
        stamp_.reset();
    }

    /// The frame: identity, alarm region, device status, lock and the navigation controls.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordFrame(FrameStorage& storage) const {
        namespace ms = mdux::medui;
        static constexpr std::u32string_view name = U"DOE TEST, Jane";
        static constexpr std::u32string_view id   = U"TEST-00000";
        const std::array<ms::PatientSlot, 1> identities{
            {{.nodeId = "identity", .name = name, .identifier = id, .dateOfBirth = ms::CivilDate{.year = 2000, .month = 1, .day = 1}, .confirmed = true}}
        };
        // The banner shows the one alarm that matters most (the first unacknowledged of the host's list, else the first), from the
        // same list the alarms page shows.
        const std::array<ms::AlarmSlot, 1>  alarms{{{.nodeId = "banner", .entries = bannerEntries()}}};
        const std::array<ms::StatusSlot, 2> statuses{{{.nodeId = "battery", .state = battery_}, {.nodeId = "mains", .state = mains_}}};
        PanelExtras                         extras;
        extras.theme = frame_.theme;
        if (!take(ms::PatientBinding::create(frame_.screen, identities), extras.patients) || !take(ms::AlarmBinding::create(frame_.screen, alarms), extras.alarms)
            || !take(ms::StatusBinding::create(frame_.screen, statuses), extras.status)) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        stamp(extras);
        return frame_.host->record({}, storage, armed(frame_), nullptr, extras);
    }

    /// The page shown, over the frame's band.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordPage(FrameStorage& storage) const {
        namespace ms      = mdux::medui;
        const Panel& page = pages_[std::min(pageIndex(), pageCount - 1)];
        PanelExtras  extras;
        extras.theme = page.theme;

        std::vector<ms::AlarmSlot>     alarms;
        std::vector<ms::ParameterSlot> parameters;
        std::vector<ms::StatusSlot>    statuses;
        const std::string_view         id = page.screen.id;
        if (id == "infusion-alarms") {
            alarms.push_back({.nodeId = "active", .entries = std::span<const ms::AlarmEntry>{alarms_}.first(alarmCount_)});
        } else if (id == "infusion-home") {
            parameters.push_back({.nodeId = "tile-rate", .rendering = "###.# mL/h", .value = rate_, .low = rateLow_, .high = rateHigh_});
            parameters.push_back({.nodeId = "tile-infused", .rendering = "###.# mL", .value = infused_, .low = 0, .high = 5000});
            parameters.push_back({.nodeId = "tile-pressure", .rendering = "### mmHg", .value = pressure_, .low = pressureLow_, .high = pressureHigh_});
            statuses.push_back({.nodeId = "run-state", .state = runState_});
            statuses.push_back({.nodeId = "drug-in-force", .state = appliedDrug_});
        } else if (id == "infusion-device") {
            statuses.push_back({.nodeId = "device-battery", .state = battery_});
            statuses.push_back({.nodeId = "device-mains", .state = mains_});
            statuses.push_back({.nodeId = "device-link", .state = link_});
            statuses.push_back({.nodeId = "device-line", .state = line_});
            statuses.push_back({.nodeId = "device-storage", .state = storage_});
        }
        if (!take(ms::AlarmBinding::create(page.screen, alarms), extras.alarms) || !take(ms::ParameterBinding::create(page.screen, parameters), extras.parameters)
            || !take(ms::StatusBinding::create(page.screen, statuses), extras.status)) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        stamp(extras);
        return page.host->record({}, storage, armed(page), nullptr, extras);
    }

    /// The modal layer's opaque ground and then its screen; empty with no layer open.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> recordLayer(FrameStorage& storage) const {
        namespace ms = mdux::medui;
        auto list    = mdux::draw::DrawList::create(storage.vertices, storage.indices, storage.commands, layerBudget());
        if (!list) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        const ms::ModalLayer* const modal = navigator_.layer().empty() ? nullptr : product_.layer(navigator_.layer());
        if (modal == nullptr) {
            return std::move(*list);
        }
        const mdux::core::ColorRgba8 under = ground();
        const mdux::core::ColorRgba8 edge{.r = static_cast<std::uint8_t>(255 - under.r),
                                          .g = static_cast<std::uint8_t>(255 - under.g),
                                          .b = static_cast<std::uint8_t>(255 - under.b),
                                          .a = 255};
        if (!ms::recordLayerGround(*list, rightToLeft() ? modal->mirroredExtent : modal->extent, under, edge)) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        const auto states = ms::StateBinding::create(dialog_.screen, {});
        if (!states) {
            return mdux::core::err(states.error());
        }
        const auto recorded = ms::render(dialog_.screen, *list, dialog_.text, {}, {}, {}, {}, {}, {}, dialog_.theme, *states);
        if (!recorded) {
            return mdux::core::err(recorded.error());
        }
        return std::move(*list);
    }

private:
    enum class Owner : std::uint8_t { None, Graph, Page };

    struct Panel {
        mdux::medui::ScreenPackage          screen{};
        std::unique_ptr<PanelHost>          host{};
        mdux::medui::LocaleBinding          text{};
        mdux::medui::ThemeBinding           theme{};
    };

    /// Says the values `extras` holds belong to the settled snapshot, when there is one. With none, nothing is stamped
    /// and no snapshot is offered: a screen that requires one then refuses its frame, which is the point.
    void stamp(PanelExtras& extras) const noexcept {
        if (!stamp_.has_value()) {
            return;
        }
        extras.status     = extras.status.stampedWith(*stamp_);
        extras.alarms     = extras.alarms.stampedWith(*stamp_);
        extras.parameters = extras.parameters.stampedWith(*stamp_);
        extras.patients   = extras.patients.stampedWith(*stamp_);
        extras.snapshot   = &*stamp_;
        extras.lastFrame  = boundary_.lastFrame();
    }

    template <class T>
    [[nodiscard]] static bool take(mdux::core::Result<T, mdux::medui::ScreenError> made, T& into) {
        if (!made) {
            std::cerr << "infusion: a binding was refused: " << mdux::medui::describe(made.error()) << '\n';
            return false;
        }
        into = *made;
        return true;
    }

    [[nodiscard]] bool rightToLeft() const noexcept {
        return direction_ == mdux::medui::LayoutDirection::RightToLeft;
    }

    [[nodiscard]] static mdux::medui::ScreenPackage frameBase() {
        return mdux::medui::generated::screen_infusion_frame::package();
    }
    [[nodiscard]] static mdux::medui::ScreenPackage dialogBase() {
        return mdux::medui::generated::screen_infusion_drug_dialog::package();
    }
    [[nodiscard]] static std::array<mdux::medui::ScreenPackage, pageCount> pageBases() {
        namespace gen = mdux::medui::generated;
        return {gen::screen_infusion_home::package(),
                gen::screen_infusion_drug::package(),
                gen::screen_infusion_rate::package(),
                gen::screen_infusion_bolus::package(),
                gen::screen_infusion_limits::package(),
                gen::screen_infusion_alarms::package(),
                gen::screen_infusion_device::package()};
    }

    /// One screen, arranged, joined to its words and its theme, and given a host for its controls.
    [[nodiscard]] bool build(Panel& panel, const mdux::medui::ScreenPackage& base) {
        namespace ms = mdux::medui;
        const auto arranged = base.variant(direction_);
        if (!arranged) {
            std::cerr << "infusion: " << base.id << " has no such arrangement\n";
            return false;
        }
        panel.screen = *arranged;
        std::array<ms::LocalePackages, infusionLocales.size()> members{};
        for (std::size_t index = 0; index < members.size(); ++index) {
            const InfusionText& text = assets_->texts[index];
            members[index]           = {.font = &assets_->font, .text = &text.package, .packageJson = text.json, .runs = text.runs, .roleFonts = {}};
        }
        const auto locales = ms::LocaleBinding::create(panel.screen, members, static_cast<std::uint32_t>(locale_));
        if (!locales) {
            std::cerr << std::format("infusion: the {} text of '{}' was refused: {}\n", infusionLocales[locale_], base.id, ms::describe(locales.error()));
            return false;
        }
        panel.text        = *locales;
        const auto theme  = ms::ThemeBinding::create(panel.screen, assets_->themes, static_cast<std::uint32_t>(theme_));
        if (!theme) {
            std::cerr << "infusion: a theme was refused\n";
            return false;
        }
        panel.theme = *theme;
        // The host keeps pointing at `panel.screen`, which is held in place for as long as the host lives.
        panel.host = std::make_unique<PanelHost>(panel.screen, assets_->font, panel.text);
        return true;
    }

    /// The demonstration values every page opens with: fictional, and bound only through the host's own `bind()`.
    void seed() {
        const auto bind = [&](Panel& panel, std::string_view node, std::int64_t value, std::optional<std::int64_t> upper = std::nullopt) {
            if (!panel.host->bind({.nodeId = node, .hasValue = true, .value = value, .upper = upper})) {
                std::cerr << "infusion: " << node << " refused its demonstration value\n";
            }
        };
        bind(pages_[0], "remaining", remainingMs_);
        applyRun();
        bind(pages_[1], "drug-list", std::int64_t{1} << appliedDrug_);
        bind(pages_[1], "concentration", std::int64_t{1} << appliedConcentration_);
        bind(pages_[2], "rate", rate_);
        bind(pages_[2], "volume", volume_);
        bind(pages_[3], "dose", dose_);
        bind(pages_[4], "pressure-limits", pressureLow_, pressureHigh_);
        bind(pages_[4], "rate-limits", rateLow_, rateHigh_);
    }

    [[nodiscard]] static std::vector<mdux::medui::StateSlot> armed(const Panel& panel) {
        std::vector<mdux::medui::StateSlot> none;
        static_cast<void>(panel);
        return none;
    }

    /// Takes what an update asked of the host: nothing a confirmed command, an alarm request or a commit asked is dropped.
    void consume(std::string_view screenId, const PanelHost::Outcome& outcome) {
        if (outcome.criticalAction) {
            const mdux::medui::ActionTrace& trace = *outcome.criticalAction;
            // What the host does about it, in its one state: both the frame's banner and the alarms page read it.
            if (trace.nodeId == "acknowledge") {
                for (std::size_t index = 0; index < alarmCount_; ++index) {
                    if (!alarms_[index].acknowledged) {
                        alarms_[index].acknowledged = true;  // the most urgent unacknowledged alarm
                        break;
                    }
                }
            } else if (trace.nodeId == "pause-audio") {
                audioPaused_ = true;
            } else if (trace.nodeId == "start") {
                tickAll();
                runState_ = 1;
                applyRun();
            } else if (trace.nodeId == "stop") {
                tickAll();
                runState_ = 0;
                applyRun();
            }
            events_.push_back(std::format("{}: action node={} requirement={} event={} sequence={} mode={}",
                                          screenId,
                                          trace.nodeId,
                                          trace.requirement,
                                          static_cast<unsigned>(trace.event),
                                          trace.sequence,
                                          trace.mode ? static_cast<int>(*trace.mode) : -1));
        }
        if (outcome.committed) {
            const mdux::medui::QuantityCommit& c = *outcome.committed;
            // What was confirmed is what is in force: it is shown wherever it is shown, and kept through a change of presentation.
            if (c.nodeId == "rate") {
                rate_ = c.value;
            } else if (c.nodeId == "volume") {
                volume_ = c.value;
            } else if (c.nodeId == "dose") {
                dose_ = c.value;
            }
            events_.push_back(std::format("{}: quantity committed node={} source={} requirement={} unit={} value={} digits={} breach={} sequence={}",
                                          screenId, c.nodeId, c.source, c.requirement, c.unitId, c.value, static_cast<unsigned>(c.fractionDigits),
                                          static_cast<unsigned>(c.breach), c.sequence));
        }
        if (outcome.limit) {
            const mdux::medui::LimitCommit& c = *outcome.limit;
            const bool                      low = c.side == mdux::medui::LimitSide::Low;
            if (c.nodeId == "pressure-limits") {
                (low ? pressureLow_ : pressureHigh_) = c.value;
                (low ? pressureHigh_ : pressureLow_) = c.partner;
            } else if (c.nodeId == "rate-limits") {
                (low ? rateLow_ : rateHigh_) = c.value;
                (low ? rateHigh_ : rateLow_) = c.partner;
            }
            events_.push_back(std::format("{}: limit committed node={} source={} requirement={} unit={} side={} value={} previous={} partner={} digits={} sequence={}",
                                          screenId, c.nodeId, c.source, c.requirement, c.unitId, static_cast<unsigned>(c.side), c.value, c.previous,
                                          c.partner, static_cast<unsigned>(c.fractionDigits), c.sequence));
        }
    }

    /// A gesture begun on a page ends when the operator moves, a layer opens or focus is lost: a confirmation, a quantity or
    /// a limit being entered, a hold, and the lock's attempt.
    /// The one alarm the frame's banner shows: the first unacknowledged of the list (kept highest priority first), else the first.
    [[nodiscard]] std::span<const mdux::medui::AlarmEntry> bannerEntries() const noexcept {
        const std::span<const mdux::medui::AlarmEntry> all{alarms_.data(), alarmCount_};
        for (std::size_t index = 0; index < all.size(); ++index) {
            if (!all[index].acknowledged) {
                return all.subspan(index, 1);
            }
        }
        return all.first(std::min<std::size_t>(all.size(), 1));
    }

    /// Time runs for every page's durations whether or not the page is shown: the countdown on the home page keeps its
    /// reference to the host's clock, so returning to it, or rebuilding it, never reads a stale instant.
    /// The countdown is bound to the real run state: stopped until a confirmed start and after a confirmed stop, running
    /// after a start. The state is the host's one `runState_`, so it survives a change of presentation.
    void applyRun() noexcept {
        pages_[0].host->setDurationRun("remaining", runState_ == 1 ? mdux::medui::DurationRun::Running : mdux::medui::DurationRun::Stopped);
    }

    void tickAll() noexcept {
        for (Panel& page : pages_) {
            page.host->tick(now_);
        }
    }

    /// The one path of a host-initiated page change: every doubt cancels, so nothing armed on the page left (a start's first
    /// press, a hold, a slide, a pointer owner) survives to be completed on the way back, as with a move by the graph.
    [[nodiscard]] bool goTo(std::string_view screenId) {
        if (!navigator_.open(screenId).has_value()) {
            return false;
        }
        releaseGestures();
        return true;
    }

    void releaseGestures() {
        owner_ = Owner::None;
        latch_.cancel();
        for (Panel& page : pages_) {
            page.host->releaseHeld();
        }
        dialog_.host->releaseHeld();
    }

    void answerDialog(std::string_view answer) {
        events_.push_back(std::format("infusion-drug-dialog: answer={}", answer));
        if (answer != "Confirm") {
            return;  // Cancel, or anything else, changes nothing
        }
        for (const mdux::medui::NamedControl& control : pages_[1].host->observe()) {
            if (control.hasValue && control.value > 0) {
                const auto index = static_cast<std::uint32_t>(std::countr_zero(static_cast<std::uint64_t>(control.value)));
                if (control.nodeId == "drug-list") {
                    appliedDrug_ = index;
                } else if (control.nodeId == "concentration") {
                    appliedConcentration_ = index;
                }
            }
        }
        events_.push_back(std::format("infusion-drug: applied drug={} concentration={}", appliedDrug_, appliedConcentration_));
    }

    void toFrame(std::optional<mdux::medui::PointerEvent> event) {
        std::array<mdux::medui::InputEvent, mdux::medui::maxInputEvents> storage{};
        mdux::medui::EventQueue                                          queue{storage};
        if (event) {
            static_cast<void>(queue.push(*event));
        }
        consume("frame", frame_.host->update(queue, false, now_));
        locked_ = frame_.host->isLocked();
    }

    void toPage(Panel& page, std::optional<mdux::medui::PointerEvent> event) {
        std::array<mdux::medui::InputEvent, mdux::medui::maxInputEvents> storage{};
        mdux::medui::EventQueue                                          queue{storage};
        if (event) {
            static_cast<void>(queue.push(*event));
        }
        consume(page.screen.id, page.host->update(queue, false, now_));
    }

    const InfusionAssets*          assets_;
    mdux::medui::ProductPackage    product_{mdux::medui::generated::product_infusion_controller::package()};
    mdux::medui::Navigator         navigator_;
    mdux::medui::LayoutDirection   direction_{mdux::medui::LayoutDirection::LeftToRight};
    std::size_t                    locale_{0};
    std::size_t                    theme_{0};
    bool                           locked_{true};
    std::uint64_t                  now_{0};
    std::string_view               lastAction_{};
    std::vector<std::string>       events_{};
    bool                           started_{false};
    std::int64_t                   remainingMs_{5'400'000};
    std::int64_t                   infused_{453};
    std::int64_t                   pressure_{120};
    std::uint32_t                  runState_{0};  ///< 0 stopped, 1 running: set by a confirmed start or stop
    std::uint32_t                  battery_{0};
    std::uint32_t                  mains_{0};
    std::uint32_t                  link_{0};
    std::uint32_t                  line_{0};
    std::uint32_t                  storage_{0};
    bool                           audioPaused_{false};
    std::size_t                    alarmCount_{3};
    std::array<mdux::medui::AlarmEntry, 4> alarms_{{{.priority = mdux::medui::AlarmPriority::High, .message = 0, .acknowledged = false},
                                                    {.priority = mdux::medui::AlarmPriority::Medium, .message = 2, .acknowledged = false},
                                                    {.priority = mdux::medui::AlarmPriority::Low, .message = 3, .acknowledged = true},
                                                    {}}};
    std::int64_t                   rate_{125};
    std::int64_t                   volume_{250};
    std::int64_t                   dose_{100};
    std::int64_t                   pressureLow_{80};
    std::int64_t                   pressureHigh_{300};
    std::int64_t                   rateLow_{10};
    std::int64_t                   rateHigh_{250};
    std::uint32_t                  appliedDrug_{0};
    std::uint32_t                  appliedConcentration_{0};
    mdux::medui::PressLatch        latch_{};
    Owner                          owner_{Owner::None};
    mdux::medui::FrameBoundary     boundary_{};  ///< the order of this host's frame steps (ADR-094)
    std::optional<mdux::medui::SnapshotStamp> stamp_{};  ///< the settled snapshot the bindings of a frame view, or none
    Panel                          frame_{};
    Panel                          dialog_{};
    std::array<Panel, pageCount>   pages_{};
};

}  // namespace mdux::examples
