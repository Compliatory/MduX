// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — examples/support
// Role: A generic host of a screen's controls, driven by a `CompiledScenario` (#486, ADR-020).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-018 Bounded input, application update order and action policy
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// LLM: The host half the library leaves out: it owns each control's value and view and applies what a
//      press asks. Nothing here may clamp or default a value the governed checks refuse.
//
// `ScenarioReplay.hpp` replays the endoscope monitor, which is one application with its own state.
// A screen of controls needs no application of its own: its values are bound by the scenario, and a
// press changes them only as the governed `selection*()` and `steppedValue()` functions say. A request
// they refuse (a step past an end, one choice too many) changes nothing. A control that declares
// `repeat` is held by `HeldRepeat` over the runner's injected time (#487). A `TextInput` is edited
// through a `FieldEditor` over the host's own storage (#497): `focus` starts the edit, `text` and the
// editing keys reach that field alone, and a refused edit is counted. A press on an on-screen key
// (#488) is applied to the keyboard's own target and nothing else. A `Checklist` starts with every item unchecked
// and a press toggles one; a `Wizard`'s step is complete when every `Checklist` on it is ticked, which is this
// host's rule and not the library's (#535). **No GPU is required.**
//
// A replayed frame is one `advance` (#643, ADR-094): whatever is recorded after it, observed or captured, is drawn from
// the one snapshot settled when its updates were done. A value the scenario left out is not made up here: on a screen
// that requires it the frame is refused, by the same join as any other host's.
//
// ## Include order
//
// Include this header **after** `import std;`, `import mdux.core.result;`, `import mdux.core.units;`,
// `import mdux.draw;`, `import mdux.font.schema;`, `import mdux.medui.field;`, `import mdux.medui.input;`,
// `import mdux.medui.schema;`, `import mdux.medui.confirm;`, `import mdux.medui.lock;`, `import mdux.medui.quantity;`, `import mdux.medui.limits;`, `import mdux.medui.screen;`,
// `import mdux.text.schema;`,
// `import mdux.medui.scenario;` and `#include "MonitorFrame.hpp"` (for
// `FrameStorage`).

#pragma once

#include "SettledFrames.hpp"

namespace mdux::examples {

/// The bindings a `PanelHost` does not hold the data of: what a host reads from elsewhere, and the theme.
/// Each is unbound by default, which draws what an unbound component draws.
struct PanelExtras {
    mdux::medui::SignalBinding   signals{};
    mdux::medui::ReadingBinding  readings{};
    mdux::medui::StatusBinding   status{};
    mdux::medui::ViewportBinding viewports{};
    mdux::medui::ThemeBinding    theme{};
    mdux::medui::ScalarBinding   scalars{};
    mdux::medui::ChartBinding    charts{};
    mdux::medui::AlarmBinding    alarms{};
    mdux::medui::ParameterBinding parameters{};
    mdux::medui::SweepBinding     sweeps{};
    mdux::medui::TrendBinding     trends{};
    mdux::medui::PatientBinding   patients{};
    std::uint8_t                 opacity{255};  ///< below 255 while the screen fades in or out (#529)
    /// The snapshot the host says every value of this frame belongs to (#437, ADR-094), or null when it states none.
    /// The bindings above are offered as the host stamped them; `record()` stamps the values it holds itself with
    /// this one, joins them all and draws from the join. A screen that requires a snapshot refuses a frame without.
    const mdux::medui::SnapshotStamp* snapshot{nullptr};
    /// The frame captured before this one (`FrameBoundary::lastFrame()`), for the join to refuse a stale snapshot.
    std::optional<std::uint64_t> lastFrame{};
};

/// The controls of one screen, as a host holds them between frames.
class PanelHost {
public:
    /// `font` is the face the screen's fields are drawn with: its restricted charset bounds what may be typed.
    /// `locales` is the one selection (#557, ADR-091): the words, the keys of a keyboard, the number a quantity entry
    /// types, the order of a date and the arrangement all follow it, and `selectLocale()` is the only way to change it.
    /// Unbound, the host draws no words and shows no keyboard.
    PanelHost(const mdux::medui::ScreenPackage& screen,
              const mdux::font::FontPackage&    font,
              const mdux::medui::LocaleBinding& locales = {},
              const mdux::medui::ImageBinding&  images  = {})
        : screen_{&screen}, locales_{locales.approvedBy(screen) ? locales : mdux::medui::LocaleBinding{}}, images_{images} {
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            controls_.push_back(mdux::medui::NamedControl{.nodeId = node.id});
            if (std::holds_alternative<mdux::medui::SelectionSpec>(node.payload)) {
                selections_.push_back(mdux::medui::SelectionSlot{.nodeId = node.id});
            }
            if (std::holds_alternative<mdux::medui::PagedSpec>(node.payload) || std::holds_alternative<mdux::medui::MenuSpec>(node.payload)
                || std::holds_alternative<mdux::medui::DrawerSpec>(node.payload)) {
                pagedNodes_.push_back(node.id);
            }
            if (const auto* choice = std::get_if<mdux::medui::ChoiceSpec>(&node.payload);
                choice != nullptr && choice->kind == mdux::medui::ChoiceKind::Checklist) {
                Items& items = checklists_.emplace_back();
                std::ranges::fill(std::span{items}.first(std::min(choice->keys.size(), items.size())), false);
                choices_.push_back(mdux::medui::ChoiceSlot{.nodeId = node.id, .checked = std::span{items}.first(choice->keys.size())});
            }
            if (const auto* table = std::get_if<mdux::medui::TableSpec>(&node.payload)) {
                hold(node.id, *table);
            }
            if (const auto* input = std::get_if<mdux::medui::TextInputSpec>(&node.payload)) {
                Field& field = fields_.emplace_back();
                auto   made  = mdux::medui::FieldEditor::create(
                    node.id,
                    field.storage,
                    {},
                    font.restrictedCharset,
                    input->charsetRanges,
                    static_cast<std::size_t>(input->maxLength),
                    static_cast<std::size_t>(input->lines));
                if (made) {
                    field.editor = *made;
                } else {
                    fields_.pop_back();
                }
            }
        }
        // A screen with a `ScreenLock` starts locked (#548): this host is the one that holds the state.
        if (const mdux::medui::CompiledNode* const lock = mdux::medui::lockNode(screen); lock != nullptr) {
            lockSlots_.push_back({.nodeId = lock->id, .locked = true});
        }
        // One notice queue, over storage this host owns, for the screen's one `Toast` (#536).
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            if (const auto* toast = std::get_if<mdux::medui::ToastSpec>(&node.payload)) {
                if (auto made = mdux::medui::NoticeQueue::create(screen, node.id, std::span{noticeStorage_}.first(toast->queue)); made) {
                    notices_ = *made;
                }
            }
        }
        // The picture is shown before the initial focus is taken: a `RegionSelector` is a stop only over it (#549).
        keyboard_.showImage(images_);
        keyboard_.enter(screen, lockBinding(), disabled_, selectionBinding(), tableBinding(), pageBinding());  // the screen's initial focus, or none
    }

    /// The baked picture the screen is drawn with (#549). A `RegionSelector` takes no press and no focus until the
    /// picture it approved is given here.
    /// A host that has the picture only after this one was made gives it here; the initial focus the screen names,
    /// which could not be taken without it, is taken as the picture arrives and nothing is focused yet.
    void showImage(const mdux::medui::ImageBinding& image) {
        const bool arrived = !images_.bound() && image.bound();
        images_            = image;
        keyboard_.showImage(image);
        if (arrived && keyboard_.focused().empty()) {
            keyboard_.enter(*screen_, lockBinding(), disabled_, selectionBinding(), tableBinding(), pageBinding());
        }
    }

    /// The value a `bind` step gives, or takes away. False where the control cannot hold it.
    [[nodiscard]] bool bind(const mdux::medui::ScenarioBind& bound) {
        namespace ms                       = mdux::medui;
        const ms::CompiledNode* const node = screen_->find(bound.nodeId);
        if (node == nullptr) {
            return false;
        }
        if (std::holds_alternative<ms::ScreenLockSpec>(node->payload)) {
            // 1 is locked, 0 is open; `none` leaves nothing saying it is open, so it is locked.
            if (bound.hasValue && bound.value != 0 && bound.value != 1) {
                return false;
            }
            setLocked(!bound.hasValue || bound.value != 0);
        } else if (const auto* held = std::get_if<ms::TableSpec>(&node->payload)) {
            // The value is the row count; the host's own storage already holds `max_rows` rows of it.
            // `none` takes the binding away, which is not the same as a table with no rows.
            ms::TableSlot& slot = *table(node->id);
            TableRows&     rows = *tableRows(node->id);
            if (!bound.hasValue) {
                std::erase_if(transitions_, [&](const ms::ActiveTransition& active) { return active.nodeId == node->id; });
                rows.bound = false;
                slot.first = 0;
                return true;
            }
            if (bound.value < 0 || bound.value > held->maxRows) {
                return false;
            }
            ms::TableSlot next = slot;
            next.rows          = static_cast<std::uint32_t>(bound.value);
            next.cells         = std::span{rows.cells}.first(static_cast<std::size_t>(next.rows) * ms::tableColumns(*held));
            // A page the new rows no longer reach goes back to the first: the host's choice, not a clamp.
            if (next.first >= next.rows) {
                next.first = 0;
            }
            if (!ms::checkTable(*held, next).has_value()) {
                return false;
            }
            // New rows are not a page change: a transition from a page that may be gone ends.
            std::erase_if(transitions_, [&](const ms::ActiveTransition& active) { return active.nodeId == node->id; });
            slot       = next;
            rows.bound = true;
        } else if (const auto* spec = std::get_if<ms::SelectionSpec>(&node->payload)) {
            ms::SelectionSlot& slot = *selection(node->id);
            ms::SelectionSlot  next = slot;
            next.selected           = bound.hasValue ? std::optional{static_cast<std::uint32_t>(bound.value)} : std::nullopt;
            if (!ms::checkSelection(*spec, next).has_value()) {
                return false;
            }
            slot = next;
        } else if (const auto* range = std::get_if<ms::RangeSpec>(&node->payload)) {
            // A RangeSlider is refused here as by the compiler: one value cannot name its two limits.
            std::erase_if(ranges_, [&](const ms::RangeSlot& slot) { return slot.nodeId == node->id; });
            if (bound.hasValue) {
                if (!ms::checkRangeValues(*range, bound.value, std::nullopt).has_value()) {
                    return false;
                }
                ranges_.push_back(ms::RangeSlot{.nodeId = node->id, .value = bound.value});
            }
        } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node->payload)) {
            // One value cannot spell a list, so a `Checklist` is ticked by pressing, never bound here.
            if (choice->kind == ms::ChoiceKind::Checklist) {
                return false;
            }
            std::erase_if(choices_, [&](const ms::ChoiceSlot& slot) { return slot.nodeId == node->id; });
            if (bound.hasValue) {
                if (bound.value < 0 || static_cast<std::size_t>(bound.value) >= ms::valueCount(*choice)) {
                    return false;
                }
                choices_.push_back(ms::ChoiceSlot{.nodeId = node->id, .value = static_cast<std::uint32_t>(bound.value)});
            }
        } else if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&node->payload)) {
            // The index of the selected region (#549); `none` takes the binding away, and no region is selected.
            std::erase_if(choices_, [&](const ms::ChoiceSlot& slot) { return slot.nodeId == node->id; });
            if (bound.hasValue) {
                if (bound.value < 0 || static_cast<std::size_t>(bound.value) >= selector->regions.size()) {
                    return false;
                }
                choices_.push_back(ms::ChoiceSlot{.nodeId = node->id, .value = static_cast<std::uint32_t>(bound.value)});
            }
        } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node->payload)) {
            // A date as YYYYMMDD, a time as HHMM (#489). `none` takes the binding away: nothing is shown.
            std::optional<ms::DateTimeSlot> next;
            if (bound.hasValue) {
                next = ms::dateTimeSlot(*date, node->id, bound.value);
                if (!next.has_value()) {
                    return false;
                }
            }
            std::erase_if(dates_, [&](const ms::DateTimeSlot& slot) { return slot.nodeId == node->id; });
            if (next.has_value()) {
                dates_.push_back(*next);
            }
        } else if (const auto* paged = std::get_if<ms::PagedSpec>(&node->payload)) {
            // A tab or page index from zero; `none` takes the binding away, so no page is shown.
            if (bound.hasValue && (bound.value < 0 || static_cast<std::size_t>(bound.value) >= ms::pageCount(*paged))) {
                return false;
            }
            showPage(node->id, bound.hasValue ? std::optional{static_cast<std::uint32_t>(bound.value)} : std::nullopt);
        } else if (const auto* toast = std::get_if<ms::ToastSpec>(&node->payload)) {
            // A bind posts a notice. It is applied by the next `update()`, which is what carries the batch's time.
            if (!bound.hasValue || bound.value < 0 || static_cast<std::size_t>(bound.value) >= toast->messageKeys.size()
                || postedCount_ == posted_.size()) {
                return false;
            }
            posted_[postedCount_++] = static_cast<std::uint32_t>(bound.value);
        } else if (const auto* limit = std::get_if<ms::LimitSpec>(&node->payload)) {
            // Both limits or neither: a pair the control cannot show is refused and what was bound stays.
            if (bound.hasValue && (!bound.upper.has_value() || !ms::checkLimitPair(*limit, bound.value, *bound.upper).has_value())) {
                return false;
            }
            std::erase_if(limits_, [&](const ms::LimitSlot& slot) { return slot.nodeId == node->id; });
            if (bound.hasValue) {
                limits_.push_back({.nodeId = node->id, .low = bound.value, .high = *bound.upper});
            }
        } else if (const auto* quantity = std::get_if<ms::QuantitySpec>(&node->payload)) {
            if (bound.hasValue && !ms::withinHardRange(*quantity, bound.value)) {
                return false;
            }
            std::erase_if(quantities_, [&](const ms::QuantitySlot& slot) { return slot.nodeId == node->id; });
            if (bound.hasValue) {
                quantities_.push_back({.nodeId = node->id, .value = bound.value});
            }
        } else if (const auto* duration = std::get_if<ms::DurationSpec>(&node->payload)) {
            // Milliseconds, running from the injected time of the batch that carries the bind (#545, ADR-080).
            if (bound.hasValue && !ms::durationShown(duration->kind, duration->format, ms::meaningOf(duration->kind),
                                                     bound.value == 0 && duration->kind == ms::DurationKind::Countdown ? ms::DurationRun::Expired
                                                                                                                       : ms::DurationRun::Running,
                                                     bound.value)) {
                return false;
            }
            std::erase_if(durations_, [&](const Duration& running) { return running.nodeId == node->id; });
            if (bound.hasValue) {
                durations_.push_back({.nodeId = node->id, .meaning = ms::meaningOf(duration->kind), .milliseconds = bound.value});
            }
        } else if (std::holds_alternative<ms::DrawerSpec>(node->payload)) {
            if (bound.hasValue && bound.value != 0) {
                return false;
            }
            showDrawer(node->id, bound.hasValue);
        } else if (const auto* menu = std::get_if<ms::MenuSpec>(&node->payload)) {
            if (bound.hasValue && (bound.value < 0 || static_cast<std::size_t>(bound.value) >= ms::menuPages(*menu))) {
                return false;
            }
            showPage(node->id, bound.hasValue ? std::optional{static_cast<std::uint32_t>(bound.value)} : std::nullopt);
        } else {
            return false;
        }
        return true;
    }

    /// Another member of the approved set, for the same controls and values: only the words, the keys and the number
    /// format change (#557, ADR-091). Refused, and nothing changes, for an index outside the set or one the arrangement
    /// cannot show. At a switch every gesture ends and everything opened closes, as the ADR states: a press, a hold, an
    /// unlock, a confirmation, a quantity or a limit being typed, the keyboard's focus, an arm and a staged value, a
    /// shifted keyboard, a field being edited (its text is kept, and `TextInputBinding` refuses a scalar the font does
    /// not hold), an open list and an open drawer. Nothing is reinterpreted in the other locale's number format.
    [[nodiscard]] bool selectLocale(std::uint32_t index) {
        namespace ms = mdux::medui;
        const auto next = locales_.select(*screen_, index);
        if (!next.has_value()) {
            return false;
        }
        if (next->key() == locales_.key()) {
            return true;  // the member already selected: nothing was begun in another locale
        }
        replaceLocales(*next);
        return true;
    }
    /// The host moves to another arrangement or set (a gallery page changing direction): the new selection is the one
    /// in force, and every gesture ends exactly as at a switch.
    void replaceLocales(const mdux::medui::LocaleBinding& locales) {
        namespace ms = mdux::medui;
        locales_ = locales.approvedBy(*screen_) ? locales : ms::LocaleBinding{};  // another screen's set shows no words
        shifted_ = {};
        lockGate_.cancel();
        quantity_.cancel();
        limit_.cancel();
        confirm_.cancel();
        held_.cancel();
        latch_.cancel();
        keyboard_.blur();
        partOfBatch_ = false;
        for (Field& field : fields_) {
            static_cast<void>(field.editor->focus(ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = field.editor->nodeId()}));
        }
        current_.reset();
        for (ms::SelectionSlot& slot : selections_) {
            slot.open = false;
        }
        for (const ms::CompiledNode& node : screen_->nodes) {
            if (std::holds_alternative<ms::DrawerSpec>(node.payload)) {
                showDrawer(node.id, false);
            }
        }
    }
    [[nodiscard]] const mdux::medui::LocaleBinding& locales() const noexcept {
        return locales_;
    }
    /// The tag of the selected locale; empty when unbound.
    [[nodiscard]] std::string_view locale() const noexcept {
        return locales_.locale();
    }

    /// The quantity entry in progress: its node, empty for none, and where it stands.
    [[nodiscard]] std::string_view entryNode() const noexcept {
        return quantity_.node().empty() ? limit_.node() : quantity_.node();
    }
    [[nodiscard]] std::string_view entryStage() const noexcept {
        if (const mdux::medui::LimitView limit = limit_.view(); limit.editing) {
            const bool low = limit.side == mdux::medui::LimitSide::Low;
            return limit.crossed ? (low ? "crossed-low" : "crossed-high") : (low ? "editing-low" : "editing-high");
        }
        const mdux::medui::QuantityView view = quantity_.view();
        switch (view.stage) {
            case mdux::medui::QuantityStage::Idle:     return "idle";
            case mdux::medui::QuantityStage::ReadBack: return "read-back";
            case mdux::medui::QuantityStage::Entering: break;
        }
        switch (view.refusal) {
            case mdux::medui::QuantityRefusal::Invalid:    return "invalid";
            case mdux::medui::QuantityRefusal::OutOfRange: return "out-of-range";
            case mdux::medui::QuantityRefusal::None:       break;
        }
        return "entering";
    }

    /// A `RangeSlider`'s two limits, which one scenario value cannot name. False where the control refuses them.
    [[nodiscard]] bool setRange(std::string_view nodeId, std::int64_t value, std::int64_t upper) {
        namespace ms                       = mdux::medui;
        const ms::CompiledNode* const node = screen_->find(nodeId);
        const auto* const             spec = node == nullptr ? nullptr : std::get_if<ms::RangeSpec>(&node->payload);
        if (spec == nullptr || !ms::checkRangeValues(*spec, value, upper).has_value()) {
            return false;
        }
        std::erase_if(ranges_, [&](const ms::RangeSlot& slot) { return slot.nodeId == node->id; });
        ranges_.push_back(ms::RangeSlot{.nodeId = node->id, .value = value, .upper = upper});
        return true;
    }

    /// A duration display's value as the host holds it: what was bound, and the injected time it was bound at.
    /// Nothing here counts: `durationSlots()` derives what is shown from the time of the last update.
    struct Duration {
        std::string_view              nodeId{};
        mdux::medui::DurationMeaning  meaning{mdux::medui::DurationMeaning::Elapsed};
        std::int64_t                  milliseconds{0};
        std::optional<std::uint64_t>  since{};  ///< empty until the batch that carries the bind has a time
        mdux::medui::DurationRun      run{mdux::medui::DurationRun::Running};  ///< `Stopped` holds the value still
    };

    /// The values the host holds, as they would be bound, for a host that proposes a change and takes it back.
    struct Values {
        std::vector<mdux::medui::ChoiceSlot>             choices{};
        std::vector<mdux::medui::RangeSlot>              ranges{};
        std::vector<mdux::medui::SelectionSlot>          selections{};
        std::vector<mdux::medui::TableSlot>              tables{};  ///< `cells` is set from `cells` below on restore
        std::vector<bool>                                tableBound{};
        std::vector<std::vector<mdux::medui::TableCell>> cells{};
        std::vector<mdux::medui::DateTimeSlot>           dates{};
        std::vector<mdux::medui::PageSlot>               pages{};
        std::vector<mdux::medui::QuantitySlot>           quantities{};
        std::vector<mdux::medui::LimitSlot>              limits{};
        std::vector<std::array<std::optional<bool>, mdux::medui::maxChoiceOptions>> checklists{};
        std::vector<Duration>                            durations{};
    };

    [[nodiscard]] Values values() const {
        Values held{.choices = choices_, .ranges = ranges_, .selections = selections_, .tables = tables_, .dates = dates_, .pages = pages_, .quantities = quantities_, .limits = limits_, .durations = durations_};
        for (const TableRows& rows : tableRows_) {
            held.tableBound.push_back(rows.bound);
            held.cells.push_back(rows.cells);
        }
        held.checklists.assign(checklists_.begin(), checklists_.end());
        return held;
    }

    /// Takes `held` as it is: **nothing is checked here**, so that `record()` is what refuses it. A row count
    /// past the rows this host has storage for binds the rows there are, which the library then refuses.
    void restore(const Values& held) {
        choices_    = held.choices;
        ranges_     = held.ranges;
        selections_ = held.selections;
        tables_     = held.tables;
        dates_      = held.dates;
        quantities_ = held.quantities;
        limits_     = held.limits;
        durations_  = held.durations;
        pages_      = held.pages;
        // In place: the choice slots view this storage.
        std::ranges::copy(std::span{held.checklists}.first(std::min(held.checklists.size(), checklists_.size())), checklists_.begin());
        for (std::size_t index = 0; index < tableRows_.size(); ++index) {
            tableRows_[index].bound = held.tableBound[index];
            std::ranges::copy(held.cells[index], tableRows_[index].cells.begin());
            const auto* const node    = screen_->find(tables_[index].nodeId);
            const auto&       spec    = std::get<mdux::medui::TableSpec>(node->payload);
            const std::size_t wanted  = std::size_t{tables_[index].rows} * mdux::medui::tableColumns(spec);
            tables_[index].cells      = std::span{tableRows_[index].cells}.first(std::min(wanted, tableRows_[index].cells.size()));
        }
    }

    /// The nodes the host shows as disabled. A press on one, and a keystroke into one, is withheld: honouring
    /// that state is the host's part, since a press is resolved from the geometry alone (ADR-031).
    void setDisabled(std::vector<std::string_view> nodeIds) noexcept {
        disabled_ = std::move(nodeIds);
        if (disabled(keyboard_.engaged())) {
            static_cast<void>(keyboard_.leave());  // nothing stays staged on a control now disabled
        }
    }

    /// The node the keyboard focus is on, and which of its options.
    [[nodiscard]] std::string_view focused() const noexcept {
        return keyboard_.focused();
    }
    [[nodiscard]] std::uint32_t focusedOption() const noexcept {
        return keyboard_.focusedOption();
    }
    /// The slider being adjusted by keyboard or encoder, and its staged value (ADR-060).
    [[nodiscard]] std::string_view engaged() const noexcept {
        return keyboard_.engaged();
    }
    [[nodiscard]] std::int64_t staged() const noexcept {
        return keyboard_.staged();
    }

    /// The surface point at the centre of part `part` of `nodeId` as it is shown now, or nothing.
    [[nodiscard]] std::optional<mdux::medui::SurfacePoint> locate(std::string_view nodeId, std::string_view part) {
        namespace ms                       = mdux::medui;
        const ms::CompiledNode* const node = screen_->find(nodeId);
        if (node == nullptr) {
            return std::nullopt;
        }
        std::uint32_t number = 0;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), number);
        const bool numbered     = error == std::errc{} && end == part.data() + part.size();

        std::optional<ms::NodeRect> area;
        if (const auto* keyboard = std::get_if<ms::KeyboardSpec>(&node->payload)) {
            // A key is named by its position, or by what it does: layouts differ between locales.
            const ms::KeyboardLocale* const shown = keyboard->find(locales_.locale());
            if (shown == nullptr) {
                return std::nullopt;
            }
            if (!numbered) {
                const auto named = [part](const ms::KeyboardKey& key) {
                    return (part == "shift" && key.command == ms::KeyCommand::Shift) || (part == "delete" && key.command == ms::KeyCommand::DeleteBack)
                           || (part == "newline" && key.command == ms::KeyCommand::NewLine) || (part == "commit" && key.command == ms::KeyCommand::Commit)
                           || (part == "space" && key.command == ms::KeyCommand::Scalar && key.scalar == U' ');
                };
                number = static_cast<std::uint32_t>(std::ranges::find_if(shown->keys, named) - shown->keys.begin());
            }
            if (number < shown->keys.size()) {
                area = ms::keyboardCell(*shown, node->bounds, number);
            }
        } else if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&node->payload)) {
            // A region is named by its place in the list: where it is depends on the arrangement shown.
            if (numbered && number < selector->regions.size()) {
                area = ms::regionArea(*selector, node->bounds, number);
            } else if (part == "caption") {
                area = ms::regionCaptionArea(node->bounds);
            } else if (part.ends_with("-off")) {
                // The pixel just past a region's right edge, at its middle height; refused where a region holds it.
                const std::string_view index = part.substr(0, part.size() - 4);
                std::uint32_t          of    = 0;
                const auto [stop, bad]       = std::from_chars(index.data(), index.data() + index.size(), of);
                if (bad == std::errc{} && stop == index.data() + index.size() && of < selector->regions.size()) {
                    const ms::NodeRect from = ms::regionArea(*selector, node->bounds, of);
                    const std::int32_t x    = from.x + from.width;
                    const std::int32_t y    = from.y + from.height / 2;
                    bool               held = false;
                    for (std::size_t other = 0; other < selector->regions.size(); ++other) {
                        const ms::NodeRect each = ms::regionArea(*selector, node->bounds, other);
                        held = held || (x >= each.x && x < each.x + each.width && y >= each.y && y < each.y + each.height);
                    }
                    if (!held) {
                        area = ms::NodeRect{.x = x, .y = y, .width = 1, .height = 1};
                    }
                }
            }
        } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node->payload)) {
            area = datePart(*node, *date, part);
        } else if (const auto* confirm = std::get_if<ms::ConfirmSpec>(&node->payload); confirm != nullptr) {
            // The control itself, which for a slide is its thumb; along a slide's track, `middle` and `end`.
            if (part.empty()) {
                area = ms::controlPressArea(*node, 0);
            } else if (confirm->mode == ms::ConfirmMode::SlideToConfirm && (part == "middle" || part == "end")) {
                const std::uint32_t progress = part == "end" ? ms::confirmProgressFull : ms::confirmProgressFull / 2;
                area                         = ms::facing(*node, ms::confirmThumb(node->bounds, progress));
            }
        } else if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node->payload)) {
            // `handle` is where the gesture starts; along a slide's track, `middle` and `end`.
            if (part == "handle") {
                area = ms::facing(*node, lock->unlock == ms::UnlockGesture::SlideToUnlock ? ms::lockThumb(node->bounds, 0) : ms::lockControlArea(node->bounds));
            } else if (lock->unlock == ms::UnlockGesture::SlideToUnlock && (part == "middle" || part == "end")) {
                area = ms::facing(*node, ms::lockThumb(node->bounds, part == "end" ? ms::unlockProgressFull : ms::unlockProgressFull / 2));
            }
        } else if (std::holds_alternative<ms::QuantitySpec>(node->payload)) {
            // The value, or one of the two answers of its read-back.
            if (part.empty() || part == "confirm" || part == "cancel") {
                area = ms::controlPressArea(*node, part == "cancel" ? 1U : part == "confirm" ? 2U : 0U);
            }
        } else if (std::holds_alternative<ms::LimitSpec>(node->payload)) {
            // A track at its middle or one of its ends, or one of the two answers of an edit.
            const std::size_t     track = part.starts_with("high") ? 1U : 0U;
            const std::string_view edge = part.ends_with("-start") ? "start" : part.ends_with("-end") ? "end" : "";
            if (part == "cancel" || part == "confirm") {
                area = ms::controlPressArea(*node, part == "cancel" ? 2U : 3U);
            } else if (part.starts_with("low") || part.starts_with("high")) {
                ms::NodeRect whole = ms::controlPressArea(*node, track);
                if (!edge.empty()) {
                    whole.x     = edge == "start" ? whole.x : whole.x + whole.width - 1;
                    whole.width = 1;
                }
                area = whole;
            }
        } else if (std::holds_alternative<ms::TableSpec>(node->payload)) {
            if (part != "back" && part != "forward") {
                return std::nullopt;
            }
            area = ms::controlPressArea(*node, part == "forward" ? 1U : 0U);
        } else if (const auto* paged = std::get_if<ms::PagedSpec>(&node->payload)) {
            // A tab by its index; a pager's or a wizard's buttons as `back` and `forward`.
            if (paged->kind != ms::PagedKind::Tabs) {
                if (part != "back" && part != "forward") {
                    return std::nullopt;
                }
                number = part == "forward" ? 1U : 0U;
            } else if (!numbered) {
                return std::nullopt;
            }
            area = ms::controlPressArea(*node, number);
        } else if (const auto* menu = std::get_if<ms::MenuSpec>(&node->payload)) {
            // An item by its index, which is nowhere while another page is shown; the buttons as `back` and `forward`.
            const auto          shown = std::ranges::find(pages_, node->id, &ms::PageSlot::nodeId);
            const std::uint32_t page  = shown == pages_.end() ? 0U : shown->page;
            if (menu->rows == 0) {
                return std::nullopt;
            }
            if (part == "back" || part == "forward") {
                if (!ms::menuPaged(*menu)) {
                    return std::nullopt;
                }
                number = menu->rows + (part == "forward" ? 1U : 0U);
            } else if (!numbered || number >= menu->itemKeys.size() || number / menu->rows != page) {
                return std::nullopt;
            } else {
                number %= menu->rows;
            }
            area = ms::controlPressArea(*node, number);
        } else if (const auto* spec = std::get_if<ms::SelectionSpec>(&node->payload)) {
            if (part == "back") {
                number = ms::selectionBackPart(*spec);
            } else if (part == "forward") {
                number = ms::selectionForwardPart(*spec);
            } else if (part == "face") {
                number = ms::selectionFacePart(*spec);
            } else if (!numbered || number >= spec->keys.size()) {
                return std::nullopt;
            }
            area = ms::selectionPartArea(*spec, node->bounds, *selection(node->id), number, node->mirrored);
        } else {
            if (part == "increase" || part == "high") {
                number = 1;
            } else if (part == "decrease" || part == "low") {
                number = 0;
            } else if (!numbered) {
                return std::nullopt;
            }
            area = ms::controlPressArea(*node, number);
        }
        if (!area.has_value()) {
            return std::nullopt;
        }
        return ms::SurfacePoint{.x = static_cast<mdux::core::Px>(area->x + area->width / 2),
                                .y = static_cast<mdux::core::Px>(area->y + area->height / 2)};
    }

    /// What one update resolved, beside the values it changed.
    struct Outcome {
        std::optional<mdux::medui::PressAction> pressed{};  ///< the last action activated, as it was resolved
        std::optional<mdux::medui::InputError>  editRefusal{};  ///< why the last refused edit was
        std::string_view                        withheld{};     ///< the disabled node whose input was not applied
        std::optional<mdux::medui::ActionTrace> criticalAction{};
        std::string_view                        buttonNode{};
        std::string_view                        buttonSource{};
        bool                                    droppedBatch{false};
        std::uint32_t                           refusedEdits{0};
        std::optional<mdux::medui::QuantityCommit> committed{};  ///< a quantity confirmed after its read-back
        std::optional<mdux::medui::LimitCommit>    limit{};      ///< an alarm limit confirmed
    };

    /// Drains one accepted batch and applies it, in ADR-018's order.
    /// One accepted batch handed over in several `update()` calls: the encoder's detent budget is then the batch's,
    /// not each call's. `partOfBatch` stays set until `endBatch()`.
    void beginBatch() noexcept {
        keyboard_.beginBatch();
        partOfBatch_ = true;
    }
    void endBatch() noexcept {
        partOfBatch_ = false;
    }

    /// The time of a frame that brings no input. A duration runs from the first time the host is given after
    /// its bind, so a host that draws without calling `update()` calls this once a frame (#545).
    void tick(std::uint64_t nowMs) noexcept {
        nowMs_ = nowMs;
        for (Duration& held : durations_) {
            if (!held.since.has_value()) {
                held.since = nowMs;
            }
        }
    }

    /// States whether a bound duration is running or stopped (ADR-080). The time that has passed is folded in first, so a
    /// stopped duration holds the value it had at the instant it stopped and a restarted one runs on from there.
    /// An expired countdown stays expired.
    void setDurationRun(std::string_view nodeId, mdux::medui::DurationRun run) noexcept {
        for (Duration& held : durations_) {
            if (held.nodeId != nodeId || held.run == run) {
                continue;
            }
            if (held.since.has_value() && nowMs_ >= *held.since && held.run == mdux::medui::DurationRun::Running) {
                const auto passed = static_cast<std::int64_t>(nowMs_ - *held.since);
                held.milliseconds = held.meaning == mdux::medui::DurationMeaning::Remaining ? std::max<std::int64_t>(held.milliseconds - passed, 0)
                                                                                           : held.milliseconds + passed;
            }
            held.since = nowMs_;
            held.run   = run;
        }
    }

    [[nodiscard]] Outcome update(mdux::medui::EventQueue& queue, bool overflowed, std::uint64_t nowMs) {
        namespace ms = mdux::medui;
        Outcome outcome;
        tick(nowMs);
        for (const std::uint32_t message : std::span{posted_}.first(postedCount_)) {
            static_cast<void>(notices_.post(message, nowMs_));  // checked at the bind; a full queue counts the drop
        }
        postedCount_ = 0;
        // An elapsed transition is dropped: its node's slot already shows where it arrived.
        std::erase_if(transitions_, [&](const ms::ActiveTransition& active) {
            const auto spec = ms::transitionOf(*screen_, active.nodeId);
            return !spec || !ms::transitionFrame(*spec, active.startMs, nowMs_, reducedMotion_).running;
        });
        if (overflowed) {
            queue.clear();
            latch_.cancel();
            held_.cancel();
            keyboard_.cancel();
            confirm_.cancel();  // the release that was lost must not be assumed
            lockGate_.focusLost();
            quantity_.cancel();
            limit_.cancel();
            // Events were lost, perhaps between a letter and its mark.
            for (Field& field : fields_) {
                field.editor->interrupt();
            }
            outcome.droppedBatch = true;
            return outcome;
        }
        const auto held = ms::RangeBinding::create(*screen_, ranges_);
        keyboard_.revalidateEngagement(held ? *held : ms::RangeBinding{});
        if (!partOfBatch_) {
            keyboard_.beginBatch();
        }
        const bool quiet = queue.empty();   // a call that brings no input is where a batch's time passes
        while (const auto event = queue.pop()) {
            followKeyboardFocus();  // as the event before this one left it
            // The lock sees every event first (#548): while it is engaged, nothing below receives any of them.
            if (const ms::LockOutcome lock = lockGate_.take(*event, *screen_, lockBinding(), lockContext(), nowMs); lock.taken || lock.unlock) {
                if (lock.unlock.has_value()) {
                    // The request is this host's to honour; it does.
                    for (ms::NamedControl& control : controls_) {
                        if (control.nodeId == lock.unlock->nodeId) {
                            ++control.activations;
                        }
                    }
                    setLocked(false);
                }
                if (lock.taken) {
                    continue;
                }
            }
            if (const auto* pointer = std::get_if<ms::PointerEvent>(&*event)) {
                if (pointer->kind == ms::PointerKind::Cancel) {
                    latch_.cancel();
                    held_.cancel();
                    keyboard_.cancel();
                    confirm_.cancel();
                    quantity_.cancel();
                    limit_.cancel();
                    continue;
                }
                at_                           = ms::SurfacePoint{.x = pointer->x, .y = pointer->y};
                const auto             views  = selectionBinding();
                const auto             tables = tableBinding();
                const auto             press =
                    ms::resolvePress(*screen_, pointer->x, pointer->y, lockBinding(), views, tables, keyboardView(), dateBinding(), motion(), pageBinding(), images_);
                const bool             hit    = press.has_value() && press->has_value();
                const std::string_view node   = hit ? (*press)->nodeId : std::string_view{};
                const std::uint32_t    option = hit ? (*press)->option : 0U;
                if (pointer->kind == ms::PointerKind::Down) {
                    confirm_.pointerDown(*screen_, hit ? *press : std::nullopt, pointer->x, pointer->y, confirmContext(), nowMs, disabled_);
                    quantity_.pointerDown(*screen_, hit ? *press : std::nullopt, quantityContext(), disabled_);
                    limit_.pointerDown(*screen_, hit ? *press : std::nullopt, limitContext(), disabled_);
                    if (hit && ((*press)->confirm.has_value() || (*press)->quantity.has_value() || (*press)->limit.has_value()) && disabled(node)) {
                        outcome.withheld = node;
                    }
                    keyboard_.pointerPressed(*screen_, pointer->x, pointer->y, lockBinding(), {}, views, keyboardView(), pageBinding());
                    // A repeating control activates at the press and is never also activated on release.
                    if (const auto now = held_.press(hit ? *press : std::nullopt, nowMs, ms::lockout(*screen_, lockBinding())); now.has_value()) {
                        latch_.cancel();
                        activate(*now, outcome);
                    } else {
                        latch_.arm(node, option);
                    }
                } else if (pointer->kind == ms::PointerKind::Move) {
                    perform(confirm_.pointerMove(*screen_, pointer->x, pointer->y, confirmContext(), nowMs, disabled_), outcome);
                    held_.moved(hit ? *press : std::nullopt);
                    quantity_.pointerMove(*screen_, hit ? *press : std::nullopt, quantityContext(), disabled_);
                    limit_.pointerMove(*screen_, hit ? *press : std::nullopt, limitContext(), disabled_);
                } else if (pointer->kind == ms::PointerKind::Up) {
                    perform(confirm_.pointerUp(*screen_, hit ? *press : std::nullopt, confirmContext(), nowMs, disabled_), outcome);
                    perform(quantity_.pointerUp(*screen_, hit ? *press : std::nullopt, quantityContext(), disabled_), outcome);
                    perform(limit_.pointerUp(*screen_, hit ? *press : std::nullopt, limitContext(), disabled_), outcome);
                    keyboard_.pointerReleased();
                    held_.release();
                    if (latch_.release(node, option) && hit) {
                        activate(**press, outcome);
                    }
                }
            } else if (const auto* text = std::get_if<ms::TextEvent>(&*event)) {
                if (!transitions_.empty()) {
                    continue;  // nothing is changed while a transition runs (ADR-058), a focused field included
                }
                if (const std::string_view entered = focusedQuantity(); !entered.empty()) {
                    // The host's keyboard types into the focused quantity as its keypad does.
                    if (disabled(entered)) {
                        outcome.withheld = entered;
                    } else {
                        quantity_.type(*screen_, entered, text->scalar, quantityContext(), disabled_);
                    }
                } else if (ms::FieldEditor* const field = editing(); field != nullptr && disabled(field->nodeId())) {
                    outcome.withheld = field->nodeId();
                } else if (field != nullptr) {
                    if (const auto typed = field->handleText(*text); !typed) {
                        ++outcome.refusedEdits;
                        outcome.editRefusal = typed.error();
                    }
                }
            } else if (const auto* key = std::get_if<ms::KeyEvent>(&*event)) {
                ms::FieldEditor* field = editing();
                if (field != nullptr && disabled(field->nodeId())) {
                    if (key->key == ms::KeyCode::DeleteBack || key->key == ms::KeyCode::DeleteForward) {
                        outcome.withheld = field->nodeId();
                        continue;
                    }
                    field = nullptr;  // traversal and Escape still leave the field
                }
                if (!transitions_.empty()) {
                    field = nullptr;  // no edit while a transition runs; traversal and Escape still leave the field
                }
                if (field != nullptr) {
                    const auto edited = field->handleKey(*key);
                    if (!edited) {
                        ++outcome.refusedEdits;
                        outcome.editRefusal = edited.error();
                        continue;
                    }
                    if (*edited) {
                        continue;
                    }
                }
                const auto views = selectionBinding();
                const bool down  = key->kind == ms::KeyKind::Down;
                // A held key repeats only caret motion, deletion and directions (ADR-060 decision 6).
                if (key->repeat && !ms::mayRepeat(key->key)) {
                    continue;
                }
                // A limit being edited takes the caret and direction keys, and `Back` or `Cancel` drops it (#542).
                if (limit_.step(*screen_, keyboard_.focused(), keyboard_.focusedOption(), *key, limitContext(), disabled_)) {
                    continue;
                }
                // Leaving, by either key, abandons a confirmation before it can do anything else.
                if (key->key == ms::KeyCode::Back || key->key == ms::KeyCode::Cancel) {
                    confirm_.cancel();
                    if (!quantity_.node().empty()) {
                        quantity_.cancel();
                        continue;  // the entry is dropped, the bound value stands and the focus stays
                    }
                }
                if (down && key->key == ms::KeyCode::DeleteBack && !focusedQuantity().empty()) {
                    quantity_.erase(*screen_, focusedQuantity(), quantityContext(), disabled_);
                    continue;
                }
                if (key->key == ms::KeyCode::Commit) {
                    if (down) {
                        static_cast<void>(keyboard_.enterDown(*screen_, *key, lockBinding(), disabled_, views, tableBinding(), motion(), pageBinding()));
                        // The system's repeat of a held key neither restarts a hold nor presses again.
                        if (!key->repeat) {
                            confirm_.keyDown(*screen_, key->modified ? std::string_view{} : keyboard_.armed(), confirmContext(), nowMs, disabled_);
                            quantity_.keyDown(*screen_, key->modified ? std::string_view{} : keyboard_.armed(), quantityContext(), disabled_);
                            limit_.keyDown(*screen_,
                                           key->modified ? std::string_view{} : keyboard_.armed(),
                                           keyboard_.focusedOption(),
                                           limitContext(),
                                           disabled_);
                        }
                    } else {
                        const auto ranges = ms::RangeBinding::create(*screen_, ranges_);
                        const auto action    = keyboard_.enterUp(*screen_,
                                                              *key,
                                                              lockBinding(),
                                                              disabled_,
                                                              views,
                                                              tableBinding(),
                                                              motion(),
                                                              ranges ? *ranges : ms::RangeBinding{},
                                                              pageBinding());
                        const bool committed = action && action->has_value() && !key->modified;
                        perform(confirm_.keyUp(*screen_, committed ? (*action)->nodeId : std::string_view{}, confirmContext(), nowMs, disabled_), outcome);
                        perform(quantity_.keyUp(*screen_, committed ? (*action)->nodeId : std::string_view{}, quantityContext(), disabled_), outcome);
                        perform(limit_.keyUp(*screen_,
                                             committed ? (*action)->nodeId : std::string_view{},
                                             committed ? (*action)->option : 0U,
                                             limitContext(),
                                             disabled_),
                                outcome);
                        if (action && action->has_value()) {
                            activate(**action, outcome);
                        }
                    }
                } else if (down && (key->key == ms::KeyCode::FocusGroupNext || key->key == ms::KeyCode::FocusGroupPrev)) {
                    if (key->key == ms::KeyCode::FocusGroupNext) {
                        keyboard_.focusNextGroup(*screen_, lockBinding(), disabled_, views, tableBinding(), pageBinding());
                    } else {
                        keyboard_.focusPreviousGroup(*screen_, lockBinding(), disabled_, views, tableBinding(), pageBinding());
                    }
                    latch_.cancel();
                } else if (down && key->key == ms::KeyCode::Back) {
                    // Back leaves what is engaged or open; going back a screen is the product host's.
                    if (!keyboard_.leave()) {
                        if (const auto action = keyboard_.escape(*screen_, *key, views, lockBinding(), motion(), pageBinding());
                            action && action->has_value()) {
                            activate(**action, outcome);
                        }
                    }
                } else if (key->key == ms::KeyCode::DirectionUp || key->key == ms::KeyCode::DirectionDown || key->key == ms::KeyCode::DirectionLeft
                           || key->key == ms::KeyCode::DirectionRight || key->key == ms::KeyCode::CaretLeft || key->key == ms::KeyCode::CaretRight) {
                    keyboard_.move(*screen_, *key, lockBinding(), disabled_, views, tableBinding(), motion(), pageBinding());
                    latch_.cancel();
                } else if (down && (key->key == ms::KeyCode::FocusNext || key->key == ms::KeyCode::FocusPrev)) {
                    if (key->key == ms::KeyCode::FocusNext) {
                        keyboard_.focusNext(*screen_, lockBinding(), disabled_, views, tableBinding(), pageBinding());
                    } else {
                        keyboard_.focusPrevious(*screen_, lockBinding(), disabled_, views, tableBinding(), pageBinding());
                    }
                    latch_.cancel();
                } else if (down && key->key == ms::KeyCode::Cancel) {
                    if (keyboard_.leave()) {
                        continue;  // the staged value is dropped and the focus stays
                    }
                    if (const auto action = keyboard_.escape(*screen_, *key, views, lockBinding(), motion(), pageBinding()); action && action->has_value()) {
                        activate(**action, outcome);
                    } else {
                        keyboard_.blur();
                    }
                }
            } else if (const auto* turn = std::get_if<ms::RotaryEvent>(&*event)) {
                // An encoder steps the limit being edited, and otherwise moves the focus.
                if (!limit_.rotate(*screen_, keyboard_.focused(), keyboard_.focusedOption(), *turn, limitContext(), disabled_)) {
                    keyboard_.rotate(*screen_, *turn, lockBinding(), disabled_, selectionBinding(), tableBinding(), motion(), pageBinding());
                }
                latch_.cancel();
            } else if (const auto* focus = std::get_if<ms::FocusEvent>(&*event)) {
                // A field entered again puts its caret after the last scalar.
                for (Field& field : fields_) {
                    field.editor->focus(*focus);
                }
                if (focus->kind == ms::FocusKind::Enter) {
                    keyboard_.focus(*screen_, focus->nodeId, lockBinding(), disabled_, selectionBinding(), tableBinding(), pageBinding());
                } else {
                    latch_.cancel();
                    held_.cancel();
                    confirm_.cancel();
                    quantity_.cancel();
                    limit_.cancel();
                    keyboard_.blur();
                }
            }
            // A pointer press takes the keyboard focus to no control, which ends nothing; a move to another does.
            confirm_.focusChanged(keyboard_.focused());
            quantity_.focusChanged(keyboard_.focused());
            limit_.focusChanged(keyboard_.focused(), keyboard_.focusedOption());
        }
        followKeyboardFocus();
        // The pointer may not have moved while a list opened over it, by a key or by the host.
        if (held_.holding()) {
            const auto under = ms::resolvePress(*screen_,
                                                at_.x,
                                                at_.y,
                                                lockBinding(),
                                                selectionBinding(),
                                                tableBinding(),
                                                keyboardView(),
                                                dateBinding(),
                                                motion(),
                                                pageBinding(),
                                                images_);
            held_.moved(under.has_value() ? *under : std::nullopt);
        }
        if (const auto due = held_.advance(nowMs, ms::lockout(*screen_, lockBinding())); due.has_value()) {
            activate(*due, outcome);
        }
        quantity_.observe(*screen_, quantityContext(), disabled_);
        limit_.observe(*screen_, limitContext(), disabled_);
        lockGate_.advance(*screen_, lockBinding(), lockContext(), nowMs);
        // After the input, so that a release seen in this frame cancels a hold rather than losing the race.
        if (!partOfBatch_ || quiet) {
            perform(confirm_.advance(*screen_, confirmContext(), nowMs, disabled_), outcome);
        }
        return outcome;
    }

    /// Every control's value, view and activation count, for `ScenarioObservation::controls`.
    [[nodiscard]] std::span<const mdux::medui::NamedControl> observe() {
        for (mdux::medui::NamedControl& control : controls_) {
            control.hasValue = false;
            control.value    = 0;
            control.upper.reset();
            for (const mdux::medui::LimitSlot& slot : limits_) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.low;
                    control.upper    = slot.high;
                }
            }
            for (const mdux::medui::DurationSlot& slot : durationSlots()) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.milliseconds;
                }
            }
            for (const mdux::medui::QuantitySlot& slot : quantities_) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.value;
                }
            }
            if (const mdux::medui::SelectionSlot* slot = selection(control.nodeId); slot != nullptr) {
                control.hasValue = slot->selected.has_value();
                control.value    = slot->selected.value_or(0);
                control.first    = slot->first;
                control.open     = slot->open;
            }
            if (const mdux::medui::TableSlot* slot = table(control.nodeId); slot != nullptr) {
                control.hasValue = tableRows(control.nodeId)->bound;
                control.value    = control.hasValue ? slot->rows : 0;
                control.first    = slot->first;
                control.open     = false;
            }
            for (const mdux::medui::DateTimeSlot& slot : dates_) {
                if (slot.nodeId != control.nodeId) {
                    continue;
                }
                const mdux::medui::CompiledNode* const node = screen_->find(slot.nodeId);
                const auto* const spec = node == nullptr ? nullptr : std::get_if<mdux::medui::DateTimeSpec>(&node->payload);
                if (spec == nullptr) {
                    continue;
                }
                // The value as `bind` writes it; a calendar's `first` is the month it shows, as YYYYMM.
                const bool timed = spec->kind == mdux::medui::DateTimeKind::TimePicker;
                control.hasValue = slot.hasValue;
                control.value    = !slot.hasValue ? 0 : timed ? slot.hour * 100 + slot.minute : mdux::medui::encodeDate(slot.date);
                control.first    = spec->kind == mdux::medui::DateTimeKind::Calendar
                                       ? static_cast<std::uint32_t>(slot.shown.year * 100 + slot.shown.month)
                                       : 0U;
                control.open     = false;
            }
            for (const mdux::medui::PageSlot& slot : pages_) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.page;
                }
            }
            for (const mdux::medui::RangeSlot& slot : ranges_) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.value;
                }
            }
            for (const mdux::medui::ChoiceSlot& slot : choices_) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.value;
                }
            }
            if (!notices_.nodeId().empty() && control.nodeId == notices_.nodeId()) {
                const auto shown = notices_.shownAt(nowMs_, reducedMotion_);
                control.hasValue = shown.has_value();
                control.value    = shown.has_value() ? shown->message : 0;
                control.dropped  = notices_.droppedCount();
            }
            for (const mdux::medui::LockSlot& slot : lockSlots_) {
                if (slot.nodeId == control.nodeId) {
                    control.hasValue = true;
                    control.value    = slot.locked ? 1 : 0;
                }
            }
            control.phase = 0;
            for (const mdux::medui::ActiveTransition& active : transitions_) {
                const auto spec = mdux::medui::transitionOf(*screen_, active.nodeId);
                if (active.nodeId != control.nodeId || !spec) {
                    continue;
                }
                const mdux::medui::TransitionFrame frame = mdux::medui::transitionFrame(*spec, active.startMs, nowMs_, reducedMotion_);
                control.phase = !frame.running ? 0 : frame.outgoing ? 1 : 2;
            }
        }
        return controls_;
    }

    /// The host's reduced-motion setting (#531), as it holds its theme.
    void setReducedMotion(bool reduced) noexcept {
        reducedMotion_ = reduced;
    }

    /// The injected time of the last update, the setting and the page changes in progress.
    [[nodiscard]] mdux::medui::MotionView motion() const noexcept {
        return {.nowMs = nowMs_, .reducedMotion = reducedMotion_, .transitions = transitions_};
    }

    /// The value of the field last focused, which `expect field` reads. Empty before any field was.
    [[nodiscard]] std::span<const char32_t> fieldValue() const noexcept {
        return current_ ? fields_[*current_].editor->value() : std::span<const char32_t>{};
    }

    [[nodiscard]] std::optional<std::size_t> fieldCaret() const noexcept {
        return current_ ? fields_[*current_].editor->caret() : std::nullopt;
    }

    /// Voids whatever is held: the armed press, the repeating control and a pending Enter. For a host that
    /// navigates away from this panel or covers it, so that nothing held beneath keeps firing (#529).
    void releaseHeld() noexcept {
        latch_.cancel();
        held_.cancel();
        keyboard_.cancel();
        confirm_.cancel();
        quantity_.cancel();
        limit_.cancel();
        lockGate_.cancel();
    }

    /// The host's decision to lock or open the screen's `ScreenLock` (#548). Locking voids everything held: no press,
    /// repeat, confirmation or entry begun while it was open may finish afterwards.
    void setLocked(bool locked) noexcept {
        for (mdux::medui::LockSlot& slot : lockSlots_) {
            if (locked && !slot.locked) {
                releaseHeld();
                keyboard_.blur();
                for (Field& field : fields_) {
                    field.editor->interrupt();
                }
            }
            slot.locked = locked;
        }
    }

    /// Whether the screen's `ScreenLock` is engaged: the state this host holds for it, true for a screen with none to hold.
    [[nodiscard]] bool isLocked() const noexcept {
        return std::ranges::any_of(lockSlots_, [](const mdux::medui::LockSlot& slot) { return slot.locked; });
    }

    [[nodiscard]] mdux::medui::LockBinding lockBinding() const noexcept {
        const auto made = mdux::medui::LockBinding::create(*screen_, lockSlots_);
        return (made ? *made : mdux::medui::LockBinding{}).speaking(locales_.key());
    }

    [[nodiscard]] mdux::medui::LockContext lockContext() const noexcept {
        return {.screen = screen_->id, .locale = locales_.locale(), .moving = mdux::medui::motionRunning(*screen_, motion())};
    }

    [[nodiscard]] std::string_view latchArmed() const noexcept {
        return latch_.armedNode();
    }

    /// This frame's `DrawList`, from the values the host holds now.
    [[nodiscard]] mdux::core::Result<mdux::draw::DrawList, mdux::medui::ScreenError> record(const mdux::medui::ImageBinding& imageBinding,
                                                                                            FrameStorage&                    storage,
                                                                                            std::span<const mdux::medui::StateSlot> stateSlots,
                                                                                            mdux::medui::FrameStats*         stats  = nullptr,
                                                                                            const PanelExtras&               extras = {}) const {
        namespace ms = mdux::medui;
        auto list = mdux::draw::DrawList::create(storage.vertices, storage.indices, storage.commands, screen_->budget);
        if (!list) {
            return mdux::core::err(ms::ScreenError::BudgetExhausted);
        }
        list->setOpacity(extras.opacity);
        const auto states = ms::StateBinding::create(*screen_, stateSlots);
        if (!states) {
            return mdux::core::err(states.error());
        }
        const auto choices = ms::ChoiceBinding::create(*screen_, choices_);
        if (!choices) {
            return mdux::core::err(choices.error());
        }
        // An engaged slider shows what is staged; the host's own value is untouched until it is asked for.
        std::vector<ms::RangeSlot> shownRanges{ranges_.begin(), ranges_.end()};
        for (ms::RangeSlot& slot : shownRanges) {
            if (keyboard_.engagementHolds(slot)) {
                (slot.upper.has_value() && keyboard_.focusedOption() == 1 ? *slot.upper : slot.value) = keyboard_.staged();
            }
        }
        const auto ranges = ms::RangeBinding::create(*screen_, shownRanges);
        if (!ranges) {
            return mdux::core::err(ranges.error());
        }
        const auto selections = ms::SelectionBinding::create(*screen_, selections_);
        if (!selections) {
            return mdux::core::err(selections.error());
        }
        auto tables = ms::TableBinding::create(*screen_, boundTables());
        if (!tables) {
            return mdux::core::err(tables.error());
        }
        const auto dates = ms::DateTimeBinding::create(*screen_, dates_, locales_);
        if (!dates) {
            return mdux::core::err(dates.error());
        }
        std::vector<ms::TextInputSlot> typed;
        for (const Field& field : fields_) {
            typed.push_back({.nodeId = field.editor->nodeId(), .text = field.editor->value(), .caret = field.editor->caret()});
        }
        const auto inputs = ms::TextInputBinding::create(*screen_, typed);
        if (!inputs) {
            return mdux::core::err(inputs.error());
        }
        const std::vector<ms::DurationSlot> timed     = durationSlots();
        auto                                durations = ms::DurationBinding::create(*screen_, timed);
        if (!durations) {
            return mdux::core::err(durations.error());
        }
        auto quantities = ms::QuantityBinding::create(*screen_, quantities_);
        if (!quantities) {
            return mdux::core::err(quantities.error());
        }
        // One snapshot for the frame (ADR-094): the values this host holds are stamped with the identity the caller
        // states, and the join proves every offered binding carries it before anything is drawn. Nothing is stamped
        // for a caller that states none, so a screen that requires a snapshot is refused by `render()`.
        ms::FrameSnapshot snapshot{};
        if (extras.snapshot != nullptr) {
            *tables     = tables->stampedWith(*extras.snapshot);
            *durations  = durations->stampedWith(*extras.snapshot);
            *quantities = quantities->stampedWith(*extras.snapshot);
            const ms::FrameValues offered{.readings   = &extras.readings,
                                          .status     = &extras.status,
                                          .signals    = &extras.signals,
                                          .viewports  = &extras.viewports,
                                          .scalars    = &extras.scalars,
                                          .charts     = &extras.charts,
                                          .trends     = &extras.trends,
                                          .tables     = &*tables,
                                          .alarms     = &extras.alarms,
                                          .parameters = &extras.parameters,
                                          .quantities = &*quantities,
                                          .sweeps     = &extras.sweeps,
                                          .durations  = &*durations,
                                          .patients   = &extras.patients};
            const auto joined = ms::FrameSnapshot::join(*screen_, extras.snapshot, offered, extras.lastFrame);
            if (!joined) {
                return mdux::core::err(ms::ScreenError::SnapshotRequired);
            }
            snapshot = *joined;
        }
        const auto limits = ms::LimitBinding::create(*screen_, limits_);
        if (!limits) {
            return mdux::core::err(limits.error());
        }
        const auto recorded =
            ms::render(*screen_,
                       *list,
                       locales_,
                       imageBinding,
                       extras.signals,
                       extras.readings,
                       extras.status,
                       *inputs,
                       extras.viewports,
                       extras.theme,
                       *states,
                       *choices,
                       *ranges,
                       *selections,
                       extras.scalars,
                       extras.charts,
                       *tables,
                       keyboardView(),
                       *dates,
                       motion(),
                       extras.alarms,
                       extras.parameters,
                       pageBinding(),
                       notices_,
                       confirm_.view(),
                       *quantities,
                       quantity_.view(),
                       *limits,
                       limit_.view(),
                       extras.sweeps,
                       extras.trends,
                       *durations,
                       extras.patients,
                       lockBinding(),
                       lockGate_.view(),
                       snapshot);
        if (!recorded) {
            return mdux::core::err(recorded.error());
        }
        if (stats != nullptr) {
            *stats = *recorded;
        }
        return std::move(*list);
    }

    /**
     * @brief What each bound duration display shows at the time of the last update (#545).
     *
     * A duration only runs forward from the batch that bound it: an update dated before that batch has no value
     * to give, so the display is left unbound rather than shown with a duration nobody measured. A countdown
     * that reaches zero is expired there; an elapsed duration past its format is handed on as it is, for
     * `render()` to refuse.
     */
    [[nodiscard]] std::vector<mdux::medui::DurationSlot> durationSlots() const {
        namespace ms = mdux::medui;
        std::vector<ms::DurationSlot> out;
        for (const Duration& held : durations_) {
            if (held.since.has_value() && nowMs_ < *held.since) {
                continue;
            }
            const std::int64_t passed = held.since.has_value() ? static_cast<std::int64_t>(nowMs_ - *held.since) : 0;
            const bool         stopped = held.run == ms::DurationRun::Stopped;
            ms::DurationSlot   slot{.nodeId = held.nodeId, .meaning = held.meaning, .run = held.run, .milliseconds = held.milliseconds + (stopped ? 0 : passed)};
            if (held.meaning == ms::DurationMeaning::Remaining) {
                slot.milliseconds = std::max<std::int64_t>(held.milliseconds - (stopped ? 0 : passed), 0);
                slot.run          = slot.milliseconds == 0 ? ms::DurationRun::Expired : held.run;
            }
            out.push_back(slot);
        }
        return out;
    }

private:
    [[nodiscard]] bool disabled(std::string_view nodeId) const noexcept {
        return std::ranges::find(disabled_, nodeId) != disabled_.end();
    }

    std::vector<std::string_view> disabled_{};

    /// Shows `page` of `nodeId`, or none. The pages are the host's: what was held on the page left is voided,
    /// so that a hidden control neither repeats nor stays armed (ADR-070).
    void showPage(std::string_view nodeId, std::optional<std::uint32_t> page) {
        std::erase_if(pages_, [&](const mdux::medui::PageSlot& slot) { return slot.nodeId == nodeId; });
        if (page.has_value()) {
            // The slot views the screen's own id, which outlives a scenario's text.
            if (const auto found = std::ranges::find(pagedNodes_, nodeId); found != pagedNodes_.end()) {
                pages_.push_back({.nodeId = *found, .page = *page});
            }
        }
        held_.cancel();
        confirm_.cancel();  // a page change ends whatever was being confirmed
        quantity_.cancel();
        limit_.cancel();
        keyboard_.revalidate(*screen_, lockBinding(), disabled_, selectionBinding(), tableBinding(), pageBinding());
    }

    [[nodiscard]] mdux::medui::PageBinding pageBinding() const noexcept {
        namespace ms = mdux::medui;
        shownPages_  = pages_;
        for (ms::PageSlot& slot : shownPages_) {
            const ms::CompiledNode* const node  = screen_->find(slot.nodeId);
            const auto* const             paged = node == nullptr ? nullptr : std::get_if<ms::PagedSpec>(&node->payload);
            if (paged != nullptr && paged->kind == ms::PagedKind::Wizard) {
                slot.completed = completedSteps(*node, *paged);
            }
        }
        const auto made = ms::PageBinding::create(*screen_, shownPages_);
        return made ? *made : ms::PageBinding{};
    }

    /// This host's rule for a `Wizard` (#535): a step is complete when every `Checklist` on it is ticked, and a step
    /// with none has nothing to confirm.
    [[nodiscard]] std::span<const bool> completedSteps(const mdux::medui::CompiledNode& wizard, const mdux::medui::PagedSpec& spec) const noexcept {
        namespace ms            = mdux::medui;
        const std::size_t steps = std::min(ms::pageCount(spec), stepsDone_.size());
        std::ranges::fill(stepsDone_, true);
        for (const ms::CompiledNode& node : screen_->nodes) {
            if (node.page.owner == 0 || node.page.owner > screen_->nodes.size() || node.page.child >= steps
                || screen_->nodes[node.page.owner - 1U].id != wizard.id) {
                continue;
            }
            const auto held = std::ranges::find(choices_, node.id, &ms::ChoiceSlot::nodeId);
            if (held != choices_.end() && !std::ranges::all_of(held->checked, [](std::optional<bool> item) { return item.value_or(false); })) {
                stepsDone_[node.page.child] = false;
            }
        }
        return std::span{stepsDone_}.first(steps);
    }

    /// Opens or closes a drawer, starting its transition from what it showed. Nothing changes where it already is so.
    void showDrawer(std::string_view nodeId, bool open) {
        const bool was = std::ranges::find(pages_, nodeId, &mdux::medui::PageSlot::nodeId) != pages_.end();
        if (was == open) {
            return;
        }
        showPage(nodeId, open ? std::optional{std::uint32_t{0}} : std::nullopt);
        // The id viewed by the transition is the screen's own, which outlives a scenario's text.
        const mdux::medui::CompiledNode* const node = screen_->find(nodeId);
        const auto                             spec = mdux::medui::transitionOf(*screen_, nodeId);
        if (node != nullptr && spec.has_value()) {
            startTransition(node->id, *spec, 0);
        }
    }

    /// Starts the transition a node declares, from the page it showed. A node that declares none changes at once.
    void startTransition(std::string_view nodeId, const mdux::medui::TransitionSpec& spec, std::uint32_t fromFirst) {
        std::erase_if(transitions_, [&](const mdux::medui::ActiveTransition& active) { return active.nodeId == nodeId; });
        if (spec.declared() && !reducedMotion_) {
            transitions_.push_back({.nodeId = nodeId, .startMs = nowMs_, .fromFirst = fromFirst});
        }
    }

    /// One field's scalars, which the host owns, and the editor over them.
    struct Field {
        std::array<char32_t, std::max(mdux::medui::maxFieldCells, static_cast<std::size_t>(mdux::medui::maxTextAreaLength))> storage{};
        std::optional<mdux::medui::FieldEditor>          editor{};
    };

    /// The field the keyboard focus names is the one being edited, and no other: a press, a traversal
    /// key, Escape and the host's own focus events all move that focus.
    void followKeyboardFocus() noexcept {
        namespace ms = mdux::medui;
        for (std::size_t index = 0; index < fields_.size(); ++index) {
            ms::FieldEditor& field  = *fields_[index].editor;
            const bool       wanted = field.nodeId() == keyboard_.focused();
            if (wanted != field.editing()) {
                field.focus({.kind = wanted ? ms::FocusKind::Enter : ms::FocusKind::Leave, .nodeId = field.nodeId()});
            }
            if (wanted) {
                current_ = index;
            }
        }
    }

    [[nodiscard]] mdux::medui::FieldEditor* editing() noexcept {
        for (Field& field : fields_) {
            if (field.editor->editing()) {
                return &*field.editor;
            }
        }
        return nullptr;
    }

    /// One table's rows, which the host owns and the library only reads.
    struct TableRows {
        bool                                bound{false};
        std::vector<mdux::medui::TableCell> cells{};
    };

    /// Synthetic rows: word cells walk their list, numbers count up, and the last cell of every third
    /// row is stale, so a replayed frame shows a mark on one cell and not on its neighbours.
    void hold(std::string_view nodeId, const mdux::medui::TableSpec& spec) {
        namespace ms              = mdux::medui;
        const std::size_t columns = ms::tableColumns(spec);
        TableRows         rows;
        for (std::size_t row = 0; row < spec.maxRows; ++row) {
            for (std::size_t column = 0; column < columns; ++column) {
                const ms::CellKind kind  = spec.columnKinds[column];
                const std::size_t  words = kind == ms::CellKind::Text ? spec.textKeys.size() : kind == ms::CellKind::State ? spec.stateKeys.size() : 10U;
                const bool         stale = row % 3 == 2 && column + 1 == columns;
                rows.cells.push_back({.value   = static_cast<std::int64_t>((row + column) % words),
                                      .quality = static_cast<std::uint8_t>(stale ? ms::DataQuality::Stale : ms::DataQuality::Valid)});
            }
        }
        tableRows_.push_back(std::move(rows));
        tables_.push_back(ms::TableSlot{.nodeId = nodeId, .cells = {}, .rows = 0, .first = 0});
    }

    [[nodiscard]] mdux::medui::TableSlot* table(std::string_view nodeId) noexcept {
        for (mdux::medui::TableSlot& slot : tables_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    [[nodiscard]] TableRows* tableRows(std::string_view nodeId) noexcept {
        for (std::size_t index = 0; index < tables_.size(); ++index) {
            if (tables_[index].nodeId == nodeId) {
                return &tableRows_[index];
            }
        }
        return nullptr;
    }

    [[nodiscard]] mdux::medui::SelectionSlot* selection(std::string_view nodeId) noexcept {
        for (mdux::medui::SelectionSlot& slot : selections_) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    /// The slots of the tables that hold rows, in the host's own storage, which a binding views.
    [[nodiscard]] std::span<const mdux::medui::TableSlot> boundTables() const {
        shownTables_.clear();
        for (std::size_t index = 0; index < tables_.size(); ++index) {
            if (tableRows_[index].bound) {
                shownTables_.push_back(tables_[index]);
            }
        }
        return shownTables_;
    }

    [[nodiscard]] mdux::medui::TableBinding tableBinding() const {
        const auto made = mdux::medui::TableBinding::create(*screen_, boundTables());
        return made ? *made : mdux::medui::TableBinding{};
    }

    [[nodiscard]] mdux::medui::SelectionBinding selectionBinding() const noexcept {
        const auto made = mdux::medui::SelectionBinding::create(*screen_, selections_);
        return made ? *made : mdux::medui::SelectionBinding{};
    }

    [[nodiscard]] mdux::medui::DateTimeBinding dateBinding() const noexcept {
        const auto made = mdux::medui::DateTimeBinding::create(*screen_, dates_, locales_);
        return made ? *made : mdux::medui::DateTimeBinding{};
    }

    /// The target a part name means (#489): `day-up`, `month-down`, `year-up`, `hour-down`, `minute-up`, a
    /// calendar's `back`, `forward` or `d15`. A picker's columns are found by field, as the locale orders them.
    [[nodiscard]] std::optional<mdux::medui::NodeRect>
    datePart(const mdux::medui::CompiledNode& node, const mdux::medui::DateTimeSpec& spec, std::string_view part) const {
        namespace ms                            = mdux::medui;
        const ms::DateLocale* const locale      = spec.find(locales_.locale());
        if (locale == nullptr) {
            return std::nullopt;
        }
        if (spec.kind != ms::DateTimeKind::Calendar) {
            constexpr std::array<std::string_view, ms::dateFieldCount> names{"day", "month", "year", "hour", "minute"};
            for (std::size_t column = 0; column < ms::pickerColumns(spec.kind); ++column) {
                const std::string name{names[static_cast<std::size_t>(ms::pickerFieldAt(spec.kind, *locale, column))]};
                if (part == name + "-up" || part == name + "-down") {
                    return ms::pickerButton(spec.kind, node.bounds, column, part.ends_with("-up"));
                }
            }
            return std::nullopt;
        }
        if (part == "back" || part == "forward") {
            return ms::calendarPart(node.bounds, part == "back" ? ms::calendarBack : ms::calendarForward);
        }
        const auto slot = std::ranges::find(dates_, node.id, &ms::DateTimeSlot::nodeId);
        unsigned   day  = 0;
        if (slot == dates_.end() || !part.starts_with('d') || std::from_chars(part.data() + 1, part.data() + part.size(), day).ec != std::errc{}) {
            return std::nullopt;
        }
        for (std::size_t cell = 0; cell < ms::calendarCells; ++cell) {
            if (day != 0 && ms::calendarDay(slot->shown, locale->firstWeekday, cell) == day) {
                return ms::calendarPart(node.bounds, ms::calendarFirstDayPart + cell);
            }
        }
        return std::nullopt;
    }

    /// How the selected locale writes a number: what a quantity entry's separator and digits are.
    [[nodiscard]] mdux::text::NumberFormat format() const noexcept {
        const mdux::text::TextPackage* const text = locales_.text().text();
        return text != nullptr && text->numberFormat.has_value() ? *text->numberFormat : mdux::text::NumberFormat{};
    }

    [[nodiscard]] mdux::medui::KeyboardView keyboardView() const noexcept {
        return locales_.keyboards(shifted_);
    }

    /// Applies one on-screen key to its keyboard's target, and to no other field.
    void type(const mdux::medui::CompiledNode& keyboard, std::uint32_t key, Outcome& outcome) {
        namespace ms      = mdux::medui;
        const auto stroke = ms::keyStroke(*screen_, keyboard.id, keyboardView(), key);
        if (!stroke.has_value()) {
            return;
        }
        // Shift is a lock the host holds, on one keyboard at a time.
        if (stroke->command == ms::KeyCommand::Shift) {
            shifted_ = shifted_ == keyboard.id ? std::string_view{} : keyboard.id;
            return;
        }
        // A keypad whose target is a `QuantityInput` types into its entry.
        if (const ms::CompiledNode* const target = screen_->find(stroke->target);
            target != nullptr && std::holds_alternative<ms::QuantitySpec>(target->payload)) {
            if (disabled(stroke->target)) {
                outcome.withheld = target->id;
            } else {
                quantity_.stroke(*screen_, *stroke, quantityContext(), disabled_);
            }
            return;
        }
        const auto field = std::ranges::find_if(fields_, [&](const Field& held) { return held.editor->nodeId() == stroke->target; });
        if (field == fields_.end() || !field->editor->editing()) {
            return;
        }
        if (disabled(stroke->target)) {
            outcome.withheld = field->editor->nodeId();
            return;
        }
        mdux::core::Result<bool, ms::InputError> edited{true};
        if (stroke->command == ms::KeyCommand::Scalar) {
            edited = field->editor->handleText({.scalar = stroke->scalar});
        } else if (stroke->command == ms::KeyCommand::NewLine) {
            edited = field->editor->handleText({.scalar = U'\n'});
        } else if (stroke->command == ms::KeyCommand::DeleteBack) {
            edited = field->editor->handleKey({.kind = ms::KeyKind::Down, .key = ms::KeyCode::DeleteBack});
        } else {
            keyboard_.blur();
        }
        if (!edited) {
            ++outcome.refusedEdits;
            outcome.editRefusal = edited.error();
        }
    }

    [[nodiscard]] mdux::medui::QuantityContext quantityContext() const noexcept {
        return {.lockout = mdux::medui::lockout(*screen_, lockBinding()),
                .screen  = screen_->id,
                .layer   = {},
                .moving  = mdux::medui::motionRunning(*screen_, motion()),
                .nowMs   = nowMs_,
                .locale  = locales_.locale(),
                .format  = format(),
                .values  = quantities_};
    }

    /// The quantity the keyboard focus is on, empty for none.
    [[nodiscard]] std::string_view focusedQuantity() const noexcept {
        const mdux::medui::CompiledNode* const node = screen_->find(keyboard_.focused());
        return node != nullptr && std::holds_alternative<mdux::medui::QuantitySpec>(node->payload) ? node->id : std::string_view{};
    }

    [[nodiscard]] mdux::medui::LimitContext limitContext() const noexcept {
        return {.lockout = mdux::medui::lockout(*screen_, lockBinding()),
                .screen  = screen_->id,
                .layer   = {},
                .moving  = mdux::medui::motionRunning(*screen_, motion()),
                .nowMs   = nowMs_,
                .locale  = locales_.locale(),
                .values  = limits_};
    }

    /// Applies a confirmed alarm limit: the one place an edit changes a limit in force (#542). Only the limit the
    /// commit names changes; its partner is left as it is.
    void perform(std::optional<mdux::medui::LimitCommit> commit, Outcome& outcome) {
        if (!commit.has_value()) {
            return;
        }
        for (mdux::medui::LimitSlot& slot : limits_) {
            if (slot.nodeId == commit->nodeId) {
                (commit->side == mdux::medui::LimitSide::Low ? slot.low : slot.high) = commit->value;
            }
        }
        for (mdux::medui::NamedControl& control : controls_) {
            if (control.nodeId == commit->nodeId) {
                ++control.activations;
            }
        }
        commit->sequence = ++sequence_;
        outcome.limit    = *commit;
    }

    /// Applies a confirmed quantity: the one place an entry changes the value in force (#541).
    void perform(std::optional<mdux::medui::QuantityCommit> commit, Outcome& outcome) {
        if (!commit.has_value()) {
            return;
        }
        std::erase_if(quantities_, [&](const mdux::medui::QuantitySlot& slot) { return slot.nodeId == commit->nodeId; });
        quantities_.push_back({.nodeId = commit->nodeId, .value = commit->value});
        for (mdux::medui::NamedControl& control : controls_) {
            if (control.nodeId == commit->nodeId) {
                ++control.activations;
            }
        }
        commit->sequence  = ++sequence_;
        outcome.committed = *commit;
    }

    [[nodiscard]] mdux::medui::ConfirmContext confirmContext() const noexcept {
        return {.lockout = mdux::medui::lockout(*screen_, lockBinding()),
                .screen  = screen_->id,
                .layer   = {},
                .moving  = mdux::medui::motionRunning(*screen_, motion())};
    }

    /// Performs a completed confirmation (#540): the one place a `ConfirmAction` does anything.
    void perform(std::optional<mdux::medui::ActionTrace> trace, Outcome& outcome) {
        if (!trace.has_value()) {
            return;
        }
        for (mdux::medui::NamedControl& control : controls_) {
            if (control.nodeId == trace->nodeId) {
                ++control.activations;
            }
        }
        trace->sequence        = ++sequence_;
        outcome.criticalAction = *trace;
    }

    /// Applies what a press asks. A request the governed functions refuse changes nothing.
    void activate(const mdux::medui::PressAction& action, Outcome& outcome) {
        namespace ms = mdux::medui;
        // A press on a `ConfirmAction` is the start of its gesture, which `confirm_` follows, and no activation.
        // A press on a `QuantityInput` carries no value either; `quantity_` follows it.
        if (action.confirm.has_value() || action.quantity.has_value()) {
            return;
        }
        // A `LimitEditor` is worked by `limit_` alone, by pointer and by keys: activating it applies nothing.
        if (const ms::CompiledNode* const pressed = screen_->find(action.nodeId);
            pressed != nullptr && std::holds_alternative<ms::LimitSpec>(pressed->payload)) {
            return;
        }
        if (disabled(action.nodeId)) {
            outcome.withheld = action.nodeId;
            return;  // not an activation, so not counted as one
        }
        for (ms::NamedControl& control : controls_) {
            if (control.nodeId == action.nodeId) {
                ++control.activations;
            }
        }
        outcome.pressed                    = action;
        const ms::CompiledNode* const node = screen_->find(action.nodeId);
        if (node == nullptr) {
            return;
        }
        if (const auto* paged = std::get_if<ms::PagedSpec>(&node->payload)) {
            if (paged->kind == ms::PagedKind::Wizard) {
                // One step, from the completion as it stands now; `wizardStep()` refuses the rest.
                if (const auto slot = std::ranges::find(pages_, node->id, &ms::PageSlot::nodeId); slot != pages_.end()) {
                    const std::uint32_t from  = slot->page;
                    const ms::PageSlot  shown{.nodeId = node->id, .page = from, .completed = completedSteps(*node, *paged)};
                    if (const auto next = ms::wizardStep(*paged, shown, action.command == ms::SelectionCommand::NextPage)) {
                        showPage(node->id, *next);
                        startTransition(node->id, paged->transition, from);
                    }
                }
            } else if (paged->kind == ms::PagedKind::Tabs) {
                showPage(node->id, action.option);
            } else if (const auto slot = std::ranges::find(pages_, node->id, &ms::PageSlot::nodeId); slot != pages_.end()) {
                // A step past either end is refused by `pagerPage()` and moves nothing.
                if (const auto next = ms::pagerPage(*paged, slot->page, action.command == ms::SelectionCommand::NextPage)) {
                    showPage(node->id, *next);
                }
            }
            return;
        }
        // A press outside an open drawer, or `Cancel`, asks to close it.
        if (std::holds_alternative<ms::DrawerSpec>(node->payload)) {
            showDrawer(node->id, false);
            return;
        }
        // A button whose `source` a drawer names opens it: what a source means is the host's to decide.
        if (const auto* button = std::get_if<ms::ButtonSpec>(&node->payload)) {
            for (const ms::CompiledNode& candidate : screen_->nodes) {
                if (const auto* drawer = std::get_if<ms::DrawerSpec>(&candidate.payload); drawer != nullptr && drawer->source == button->source) {
                    showDrawer(candidate.id, true);
                    return;
                }
            }
        }
        if (const auto* menu = std::get_if<ms::MenuSpec>(&node->payload)) {
            // A row leads to a screen, which is the product's to follow; the two buttons turn the menu's page, and a
            // step past either end is refused by `menuPage()` and moves nothing. An unbound menu shows its first.
            if (!action.navigation.declared()) {
                const auto          slot = std::ranges::find(pages_, node->id, &ms::PageSlot::nodeId);
                const std::uint32_t page = slot == pages_.end() ? 0U : slot->page;
                if (const auto next = ms::menuPage(*menu, page, action.command == ms::SelectionCommand::NextPage)) {
                    showPage(node->id, *next);
                }
            }
            return;
        }
        if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node->payload)) {
            if (choice->kind == ms::ChoiceKind::Checklist) {
                const auto held = std::ranges::find(choices_, node->id, &ms::ChoiceSlot::nodeId);
                if (held != choices_.end() && action.option < held->checked.size()) {
                    // The slot views this host's own storage, so the item is changed there.
                    for (Items& items : checklists_) {
                        if (items.data() == held->checked.data()) {
                            items[action.option] = !items[action.option].value_or(false);
                        }
                    }
                }
                return;
            }
            // A press on an option selects it; a press on a boolean control asks for the other value, and
            // from no value for "on", which is this host's decision: the library's press carries none.
            const auto          held  = std::ranges::find(choices_, node->id, &ms::ChoiceSlot::nodeId);
            const std::uint32_t value = ms::isExclusive(choice->kind) ? action.option : held != choices_.end() && held->value == 1U ? 0U : 1U;
            if (held != choices_.end()) {
                held->value = value;
            } else {
                choices_.push_back(ms::ChoiceSlot{.nodeId = node->id, .value = value});
            }
            return;
        }
        // A press on a region asks for that region (#549); this host selects it.
        if (std::holds_alternative<ms::RegionSelectorSpec>(node->payload)) {
            std::erase_if(choices_, [&](const ms::ChoiceSlot& slot) { return slot.nodeId == node->id; });
            choices_.push_back(ms::ChoiceSlot{.nodeId = node->id, .value = action.option});
            return;
        }
        if (std::holds_alternative<ms::KeyboardSpec>(node->payload)) {
            type(*node, action.option, outcome);
            return;
        }
        if (const auto* spec = std::get_if<ms::DateTimeSpec>(&node->payload); spec != nullptr && action.command.has_value()) {
            const auto slot = std::ranges::find(dates_, node->id, &ms::DateTimeSlot::nodeId);
            if (slot == dates_.end()) {
                return;
            }
            if (*action.command == ms::SelectionCommand::Choose) {
                if (const auto date = action.value.has_value() ? ms::decodeDate(*action.value) : std::nullopt) {
                    ms::DateTimeSlot next = *slot;
                    next.date             = *date;
                    next.hasValue         = true;
                    if (ms::checkDateTime(*spec, next).has_value()) {
                        *slot = next;
                    }
                }
            } else if (const auto stepped = ms::dateTimeStepped(
                           *spec,
                           *slot,
                           // A picker's step is by field, which the press resolved from the locale drawn.
                           spec->kind == ms::DateTimeKind::Calendar ? action.option : static_cast<std::size_t>(action.value.value_or(0)))) {
                // A step past either end of the range is refused and changes nothing.
                *slot = *stepped;
            }
            return;
        }
        if (const auto* spec = std::get_if<ms::TableSpec>(&node->payload); spec != nullptr && action.command.has_value()) {
            // A press past either end is refused by `tablePage()` and moves nothing.
            ms::TableSlot& slot = *table(node->id);
            if (tableRows(node->id)->bound) {
                if (const auto first = ms::tablePage(*spec, slot.rows, slot.first, *action.command == ms::SelectionCommand::NextPage)) {
                    startTransition(node->id, spec->transition, slot.first);
                    slot.first = *first;
                }
            }
            return;
        }
        if (const auto* spec = std::get_if<ms::SelectionSpec>(&node->payload); spec != nullptr && action.command.has_value()) {
            ms::SelectionSlot& slot = *selection(node->id);
            using Command           = ms::SelectionCommand;
            switch (*action.command) {
                case Command::Open:
                    slot.open = true;
                    break;
                case Command::Cancel:
                    slot.open = false;
                    break;
                case Command::Choose:
                    if (const auto chosen = ms::selectionChosen(*spec, slot.selected, action.option)) {
                        slot.selected = *chosen == 0 ? std::nullopt : std::optional{*chosen};
                        slot.open     = false;
                    }
                    break;
                case Command::PreviousPage:
                case Command::NextPage:
                    if (const auto first = ms::selectionPage(*spec, slot.first, *action.command == Command::NextPage)) {
                        startTransition(node->id, spec->transition, slot.first);
                        slot.first = *first;
                    }
                    break;
                case Command::StepBack:
                case Command::StepForward:
                    if (const auto stepped = ms::selectionStepped(*spec, slot.selected, *action.command == Command::StepForward)) {
                        slot.selected = *stepped;
                    }
                    break;
            }
            return;
        }
        if (action.event.has_value()) {
            outcome.criticalAction =
                ms::ActionTrace{.nodeId = action.nodeId, .requirement = action.requirement, .event = *action.event, .sequence = ++sequence_};
            return;
        }
        if (const auto* range = std::get_if<ms::RangeSpec>(&node->payload)) {
            for (ms::RangeSlot& slot : ranges_) {
                if (slot.nodeId != node->id) {
                    continue;
                }
                if (action.value.has_value() && slot.upper.has_value()) {
                    // One limit of a `RangeSlider`; a value that would cross the other is refused.
                    const std::int64_t low  = action.option == 0 ? *action.value : slot.value;
                    const std::int64_t high = action.option == 1 ? *action.value : *slot.upper;
                    if (ms::checkRangeValues(*range, low, high).has_value()) {
                        slot.value = low;
                        slot.upper = high;
                    }
                } else if (action.value.has_value()) {
                    slot.value = *action.value;
                } else if (const auto stepped = ms::steppedValue(*range, slot.value, action.option == 1)) {
                    slot.value = *stepped;
                }
            }
            return;
        }
        outcome.buttonNode   = action.nodeId;
        outcome.buttonSource = action.source;
    }

    const mdux::medui::ScreenPackage*       screen_;
    mdux::medui::LocaleBinding locales_{};  ///< the one selection of words, keys, number format, date order and arrangement (#557)
    std::string_view shifted_{};  ///< the keyboard showing its shifted keys, or none
    std::vector<mdux::medui::SelectionSlot> selections_{};
    std::vector<mdux::medui::TableSlot>     tables_{};
    std::deque<TableRows>                   tableRows_{};
    mutable std::vector<mdux::medui::TableSlot> shownTables_{};
    std::vector<mdux::medui::DateTimeSlot>  dates_{};
    std::vector<Duration>                   durations_{};
    std::vector<mdux::medui::PageSlot>      pages_{};
    std::vector<std::string_view>           pagedNodes_{};  ///< the screen's `Tabs`, `Pager` or `Wizard`, whose ids `pages_` views
    std::vector<mdux::medui::ChoiceSlot>    choices_{};
    using Items = std::array<std::optional<bool>, mdux::medui::maxChoiceOptions>;
    std::deque<Items>                               checklists_{};  ///< a deque: `choices_` views its elements
    mutable std::vector<mdux::medui::PageSlot>      shownPages_{};  ///< `pages_` with each wizard's completion
    mutable std::array<bool, mdux::medui::maxTabs>  stepsDone_{};
    std::vector<mdux::medui::RangeSlot>     ranges_{};
    std::vector<mdux::medui::NamedControl>  controls_{};
    std::deque<Field>                       fields_{};  ///< a deque: an editor views its own element's storage
    std::optional<std::size_t>              current_{};
    mdux::medui::PressLatch                 latch_{};
    bool                                    partOfBatch_{false};
    mdux::medui::HeldRepeat                 held_{};
    mdux::medui::LockGate                   lockGate_{};
    std::vector<mdux::medui::LockSlot>      lockSlots_{};
    mdux::medui::ConfirmGate                confirm_{};
    mdux::medui::QuantityEntry              quantity_{};
    mdux::medui::LimitEntry                 limit_{};
    std::vector<mdux::medui::LimitSlot>     limits_{};
    std::vector<mdux::medui::QuantitySlot>  quantities_{};
    mdux::medui::SurfacePoint               at_{};  ///< where the pointer last was
    std::vector<mdux::medui::ActiveTransition> transitions_{};
    std::uint64_t                              nowMs_{0};
    std::array<std::uint32_t, mdux::medui::maxNoticeQueue>      noticeStorage_{};
    mdux::medui::NoticeQueue                   notices_{};
    std::array<std::uint32_t, mdux::medui::maxScenarioBatchBinds> posted_{};  ///< binds not yet posted
    std::size_t                                postedCount_{0};
    bool                                       reducedMotion_{false};
    mdux::medui::KeyboardOperator           keyboard_{};
    mdux::medui::ImageBinding               images_{};
    std::uint64_t                           sequence_{0};
};

/// What a `capture <name>` marker of a panel replay hands the caller.
struct PanelCaptureContext {
    std::string_view                        name;
    const PanelHost&                        host;  ///< `host.locales()` is the selection this frame is drawn in
    std::span<const mdux::medui::StateSlot> stateSlots{};
    FrameIdentity                           frame{};  ///< the snapshot of this `advance`, for `PanelExtras` (ADR-094)
};

using PanelCaptureFn  = std::function<void(const PanelCaptureContext&)>;
using PanelObserverFn = std::function<mdux::medui::FrameCounts(const PanelHost&, std::span<const mdux::medui::StateSlot>, const FrameIdentity&)>;

/// Replays `scenario` over a `PanelHost` of `screen`; `replayMonitorScenario()`'s counterpart. Its frames are numbered
/// from 1, one per `advance`, whether or not the caller records them, so a replay repeats exactly.
[[nodiscard]] inline mdux::medui::ReplayReport replayPanelScenario(const mdux::medui::CompiledScenario& scenario,
                                                                   const mdux::medui::ScreenPackage&    screen,
                                                                   const mdux::font::FontPackage&       font,
                                                                   const mdux::medui::LocaleBinding&    locales,
                                                                   std::span<mdux::medui::StepOutcome>  outcomeStorage,
                                                                   const PanelCaptureFn&                captureFn,
                                                                   const PanelObserverFn&               frameObserver = {},
                                                                   const mdux::medui::ImageBinding&     images        = {}) {
    namespace ms = mdux::medui;

    PanelHost                                      host{screen, font, locales, images};
    std::array<ms::InputEvent, ms::maxInputEvents> queueStorage{};
    ms::EventQueue                                 queue{queueStorage};
    ms::ScenarioRunner                             runner{scenario, outcomeStorage};
    bool                                           refusedBind = false;
    SettledFrames                                  frames{"scenario-replay"};

    while (!runner.finished()) {
        // A `locale` step is the first of its batch, and the switch is made, ending every gesture, before any of its
        // events. It is made before a named key or date part is *located* as well: the layout and the field order are
        // the new locale's, so a coordinate resolved first would be the previous one's (found in review of #609).
        bool localeApplied = false;
        const auto applyLocale = [&] {
            if (localeApplied) {
                return;
            }
            const auto wanted = runner.localeIndex();
            if (!wanted.has_value()) {
                return;
            }
            localeApplied = true;
            if (!host.selectLocale(*wanted) || host.locale() != runner.localeTag()) {
                runner.refuseLocale();
            }
        };
        const ms::ScenarioRunner::BatchLoad load = runner.loadNextBatch(queue, [&](std::string_view node, std::string_view part) {
            applyLocale();
            return host.locate(node, part);
        });
        applyLocale();
        for (const ms::ScenarioBind& bound : runner.binds()) {
            refusedBind = !host.bind(bound) || refusedBind;
        }

        host.setReducedMotion(runner.reducedMotion());
        PanelHost::Outcome batch{};
        for (std::uint32_t frame = 0; frame < runner.framesThisAdvance(); ++frame) {
            const auto outcome = host.update(queue, frame == 0 && load.queueTooSmall, runner.nowMs());
            if (frame == 0) {
                batch = outcome;
            }
        }
        // Settled once the batch is applied, so nothing recorded below holds a value from before it. Were it refused,
        // no snapshot would be offered and a screen that requires one would refuse the frame.
        static_cast<void>(frames.settle());

        ms::ScenarioObservation observation{};
        observation.clock        = scenario.pinnedClock;
        observation.fieldValue   = host.fieldValue();
        observation.caret        = host.fieldCaret();
        observation.refusedEdits = batch.refusedEdits;
        observation.action       = batch.criticalAction;
        observation.buttonNode   = batch.buttonNode;
        observation.buttonSource = batch.buttonSource;
        observation.latchArmed   = host.latchArmed();
        observation.frame        = frameObserver ? frameObserver(host, runner.states(), frames.identity()) : ms::FrameCounts{};
        observation.overflowed   = batch.droppedBatch;
        observation.controls     = host.observe();
        observation.focused      = host.focused();
        observation.focusedPart  = host.focusedOption();
        observation.engaged      = host.engaged();
        observation.staged       = host.staged();
        observation.commit       = batch.committed;
        observation.limitCommit  = batch.limit;
        observation.entryNode    = host.entryNode();
        observation.entryStage   = host.entryStage();
        observation.locale       = host.locale();

        runner.observe(observation);
        for (const std::string_view name : runner.capturesThisFrame()) {
            if (!captureFn) {
                continue;
            }
            captureFn(PanelCaptureContext{.name = name, .host = host, .stateSlots = runner.states(), .frame = frames.identity()});
            runner.markCaptured(name);
        }
        static_cast<void>(frames.captured());
    }
    runner.finish();
    ms::ReplayReport report = runner.report();
    // The compiler refuses a value a control cannot hold, so this is a screen that changed under it.
    if (refusedBind && report.fault == ms::ReplayFault::None) {
        report.fault = ms::ReplayFault::MalformedScenario;
    }
    return report;
}

}  // namespace mdux::examples
