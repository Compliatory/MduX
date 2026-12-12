// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.limits
// Role: Editing one of a pair of alarm limits: a proposed grid value, refused where it would meet or cross the other,
//       and the one commit a confirmed proposal yields (#542).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-058 Deterministic animation
// Compliance: ADR-077 Paired alarm limits
// LLM: Read ADR-077 first. Only `LimitEntry` turns a gesture into a `LimitCommit`, only for a proposal that was
//      confirmed by a separate action, and every doubt cancels. The partner limit is never moved and nothing is
//      clamped: a request that would meet or cross it is refused. No view into host storage is kept between calls.

export module mdux.medui.limits;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.medui.input;
import mdux.medui.quantity;
import mdux.medui.schema;
export import mdux.medui.screen;

export namespace mdux::medui {

/// The least injected time between the proposal last changing and the press that confirms it: a press sooner is
/// taken for a bouncing contact or a double press. The figure of `QuantityInput`, and provisional.
inline constexpr std::uint64_t minLimitConfirmGapMs = minQuantityConfirmGapMs;
/// An edit nobody touches for this long is abandoned. Provisional.
inline constexpr std::uint64_t limitIdleTimeoutMs = quantityIdleTimeoutMs;

/**
 * @brief What an edit was started under. Any difference at a later call cancels it.
 *
 * `screen` is the screen shown and `layer` the modal layer over it, empty for none. `moving` is `motionRunning()`.
 * `values` are the pairs in force, as bound for the frame: a limit that changes under an edit, either one, cancels
 * it. `locale` is the bound text package's.
 */
struct LimitContext {
    Lockout                    lockout;  ///< no default: omitting it does not compile (#548); first, so that it is stated first
    std::string_view           screen{};
    std::string_view           layer{};
    bool                       moving{false};
    std::uint64_t              nowMs{0};
    std::string_view           locale{};
    std::span<const LimitSlot> values{};
    /// The lock (#548), `lockout(owner, locks)`. A locked screen starts nothing and ends what was started, and a screen
    /// with a `ScreenLock` is locked until this says otherwise.
};

/// A confirmed limit, and the only way one leaves the library. It changes one limit; `partner` is the other, which
/// stays as it is. `sequence` is the host's to set.
struct LimitCommit {
    std::string_view nodeId{};
    std::string_view source{};       ///< the changed limit's own source
    std::string_view requirement{};
    std::string_view unitId{};
    LimitSide        side{LimitSide::Low};
    std::int64_t     value{0};       ///< fixed point, with `fractionDigits` decimals
    std::int64_t     previous{0};    ///< the value this replaces
    std::int64_t     partner{0};
    std::uint8_t     fractionDigits{0};
    std::uint64_t    sequence{0};

    [[nodiscard]] constexpr bool operator==(const LimitCommit&) const noexcept = default;
};

/**
 * @brief Works one edit of one limit at a time (ADR-077).
 *
 * A press on a `LimitEditor` carries no value to apply (`resolvePress()`). The host hands presses, keys and encoder
 * turns here with injected time, and applies a limit only from the `LimitCommit` returned. `view()` is what
 * `render()` draws. `ineligible` is the host's list of disabled node ids; `part` is the focused limit, 0 low and
 * 1 high, as `KeyboardOperator::focusedOption()` gives it.
 */
class LimitEntry {
public:
    using Ineligible = std::span<const std::string_view>;

    /// A primary pointer press that resolved to `under` on `owner`. On a track it starts, or moves, the edit of that
    /// limit; an edit of the other limit is abandoned. A press on anything else abandons the edit.
    void pointerDown(const ScreenPackage&              owner,
                     const std::optional<PressAction>& under,
                     const LimitContext&               context,
                     Ineligible                        ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        press_ = Press::None;
        keyed_ = false;  // the pointer has it now, and takes the keyboard focus to no control
        if (under.has_value() && under->limit.has_value() && (under->limit->part == LimitPart::Low || under->limit->part == LimitPart::High)) {
            const LimitSide side = under->limit->part == LimitPart::High ? LimitSide::High : LimitSide::Low;
            if (!open(owner, under->nodeId, side, context, ineligible)) {
                cancel();
                return;
            }
            press_ = Press::Drag;
            propose(under->limit->at, context.nowMs, true);
            return;
        }
        if (!editing_) {
            return;
        }
        if (owner.id != screenId_ || !under.has_value() || under->nodeId != nodeId_ || !under->limit.has_value()) {
            cancel();
            return;
        }
        arm(under->limit->part == LimitPart::Cancel    ? Press::PointerCancel
            : under->limit->part == LimitPart::Confirm ? Press::PointerConfirm
                                                       : Press::None,
            context.nowMs);
    }

    /// The pointer moved over what `under` resolves to. A drag follows its own track only; leaving an answer
    /// abandons that press, not the edit.
    void pointerMove(const ScreenPackage&              owner,
                     const std::optional<PressAction>& under,
                     const LimitContext&               context,
                     Ineligible                        ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfForeign(owner);
        if (press_ == Press::Drag && onTrack(under)) {
            propose(under->limit->at, context.nowMs, true);
        } else if ((press_ == Press::PointerCancel || press_ == Press::PointerConfirm) && !over(under, press_)) {
            press_ = Press::None;
        }
    }

    /// The primary pointer was released over what `under` resolves to. A drag released off its track is abandoned.
    [[nodiscard]] std::optional<LimitCommit> pointerUp(const ScreenPackage&              owner,
                                                       const std::optional<PressAction>& under,
                                                       const LimitContext&               context,
                                                       Ineligible                        ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfForeign(owner);
        if (!pointerPress(press_)) {
            return std::nullopt;  // a release without its press leaves a key press as it is
        }
        const Press pressed = std::exchange(press_, Press::None);
        if (pressed == Press::Drag) {
            if (onTrack(under)) {
                propose(under->limit->at, context.nowMs, true);
            } else {
                cancel();
            }
            return std::nullopt;
        }
        if (!over(under, pressed)) {
            return std::nullopt;
        }
        if (pressed == Press::PointerCancel) {
            cancel();
            return std::nullopt;
        }
        return commit();
    }

    /// The commit key went down with the keyboard focus on part `part` of `focused` (empty for none). It starts the
    /// press that opens an edit of that limit, or, in an edit, the confirming press. Auto-repeat is the host's to drop.
    void keyDown(const ScreenPackage& owner,
                 std::string_view     focused,
                 std::uint32_t        part,
                 const LimitContext&  context,
                 Ineligible           ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        press_ = Press::None;
        if (specOf(owner, focused) == nullptr || part > 1) {
            return;
        }
        const LimitSide side = part == 1 ? LimitSide::High : LimitSide::Low;
        if (editing_ && focused == nodeId_ && owner.id == screenId_ && side == side_) {
            keyed_ = true;
            arm(Press::KeyConfirm, context.nowMs);
            return;
        }
        cancel();
        // The press itself must be made on an editor on display: one begun under a layer opens nothing after it.
        if (!onDisplay(owner, focused, context, ineligible)) {
            return;
        }
        capture(owner, focused, side, context);
        press_ = Press::KeyOpen;
    }

    /// The commit key came up and the keyboard confirms part `part` of `confirmedNode`: empty where it confirms
    /// nothing. Confirming an unchanged proposal closes the edit and commits nothing.
    [[nodiscard]] std::optional<LimitCommit> keyUp(const ScreenPackage& owner,
                                                   std::string_view     confirmedNode,
                                                   std::uint32_t        part,
                                                   const LimitContext&  context,
                                                   Ineligible           ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfForeign(owner);
        if (press_ != Press::KeyOpen && press_ != Press::KeyConfirm) {
            return std::nullopt;  // a key coming up does not end a pointer's gesture
        }
        const Press     pressed = std::exchange(press_, Press::None);
        const LimitSide side    = part == 1 ? LimitSide::High : LimitSide::Low;
        if (part > 1 || side != side_) {
            return std::nullopt;
        }
        if (pressed == Press::KeyOpen) {
            // The guard above has held the snapshot taken at the press: this opens what was pressed, or nothing.
            if (confirmedNode == nodeId_) {
                begin(context.nowMs);
                keyed_ = true;
            } else {
                cancel();
            }
            return std::nullopt;
        }
        if (pressed != Press::KeyConfirm || confirmedNode != nodeId_) {
            return std::nullopt;
        }
        if (!crossed_ && proposed_ == held()) {
            cancel();
            return std::nullopt;
        }
        return commit();
    }

    /// A caret or direction key while the focus is on part `part` of `focused`, or `Back` or `Cancel` wherever it
    /// is: an edit a pointer made holds no focus and is dropped by them all the same. True when the edit consumed it, so that the host does not also move the focus. Left and down step down, right and up step up,
    /// `CaretHome` and `CaretEnd` go to an end of the range; each is refused where it would meet or cross the partner.
    [[nodiscard]] bool step(const ScreenPackage&   owner,
                            std::string_view       focused,
                            std::uint32_t          part,
                            const KeyEvent&        event,
                            const LimitContext&    context,
                            Ineligible             ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        if (editing_ && (event.key == KeyCode::Back || event.key == KeyCode::Cancel)) {
            if (event.kind == KeyKind::Down) {
                cancel();
            }
            return true;
        }
        if (!worked(owner, focused, part)) {
            return false;
        }
        KeyEvent mapped = event;
        switch (event.key) {
            case KeyCode::DirectionUp:
            case KeyCode::DirectionRight: mapped.key = KeyCode::CaretRight; break;
            case KeyCode::DirectionDown:
            case KeyCode::DirectionLeft:  mapped.key = KeyCode::CaretLeft; break;
            case KeyCode::CaretLeft:
            case KeyCode::CaretRight:
            case KeyCode::CaretHome:
            case KeyCode::CaretEnd:       break;
            default:                      return false;
        }
        press_ = Press::None;
        keyed_ = true;
        // From the proposal. A step past an end of the range changes nothing, as on a slider.
        if (const auto asked = rangeKey(limitRange(spec_), proposed_, mapped); asked.has_value() && asked->has_value()) {
            propose(**asked, context.nowMs, false);
        }
        return true;
    }

    /// An encoder turn while the focus is on part `part` of `focused`. True when the edit consumed it.
    [[nodiscard]] bool rotate(const ScreenPackage& owner,
                              std::string_view     focused,
                              std::uint32_t        part,
                              const RotaryEvent&   event,
                              const LimitContext&  context,
                              Ineligible           ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        if (!worked(owner, focused, part)) {
            return false;
        }
        press_ = Press::None;
        keyed_ = true;
        if (event.kind == RotaryKind::Turn) {
            const std::int64_t asked = event.detents;
            const std::int64_t count = std::min<std::int64_t>(asked < 0 ? -asked : asked, maxDetentsPerBatch);
            const KeyEvent     key{.kind = KeyKind::Down, .key = asked < 0 ? KeyCode::CaretLeft : KeyCode::CaretRight};
            for (std::int64_t detent = 0; detent < count; ++detent) {
                const auto next = rangeKey(limitRange(spec_), proposed_, key);
                if (!next.has_value() || !next->has_value()) {
                    break;
                }
                propose(**next, context.nowMs, false);
                if (crossed_) {
                    break;
                }
            }
        }
        return true;
    }

    /// Call once a frame with the current context, so that a stale edit is not shown.
    void observe(const ScreenPackage& owner, const LimitContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
    }

    /// Keyboard focus is now on part `part` of `focused`, empty for none. Focus moving to another control or to the
    /// other limit abandons the edit, and so does the keyboard losing the focus it had on it. An edit the keyboard
    /// never held, or that the pointer has since taken over, is not the focus's to end: the host calls `cancel()` when
    /// it loses the input altogether.
    void focusChanged(std::string_view focused, std::uint32_t part) noexcept {
        const bool same = part == static_cast<std::uint32_t>(side_);
        if (press_ == Press::KeyOpen && (focused != nodeId_ || !same)) {
            press_ = Press::None;
        }
        if (!editing_) {
            return;
        }
        if (focused == nodeId_ && same) {
            keyed_ = true;
        } else if (!focused.empty() || keyed_) {
            cancel();
        }
    }

    /// Abandons the edit: `Cancel`, `Back`, a cancelled pointer, a dropped batch, focus lost by the host, a storage
    /// rebuild. Always safe to call; nothing is committed and neither limit changes.
    void cancel() noexcept {
        editing_  = false;
        crossed_  = false;
        press_    = Press::None;
        keyed_    = false;
        side_     = LimitSide::Low;
        proposed_ = 0;
        low_      = 0;
        high_     = 0;
        spec_     = {};
        nodeId_   = {};
        screenId_ = {};
        locale_.fill('\0');
        localeLength_ = 0;
    }

    /// The node being edited, empty for none.
    [[nodiscard]] std::string_view node() const noexcept {
        return editing_ ? nodeId_ : std::string_view{};
    }

    /// What the next frame draws.
    [[nodiscard]] LimitView view() const noexcept {
        if (!editing_) {
            return {};
        }
        return {.screenId = screenId_, .nodeId = nodeId_, .side = side_, .editing = true, .crossed = crossed_, .proposed = proposed_};
    }

private:
    enum class Press : std::uint8_t { None, Drag, PointerCancel, PointerConfirm, KeyOpen, KeyConfirm };

    [[nodiscard]] static const LimitSpec* specOf(const ScreenPackage& owner, std::string_view nodeId) noexcept {
        const CompiledNode* const node = nodeId.empty() ? nullptr : owner.find(nodeId);
        return node == nullptr ? nullptr : std::get_if<LimitSpec>(&node->payload);
    }

    [[nodiscard]] static const LimitSlot* pairOf(const LimitContext& context, std::string_view nodeId) noexcept {
        for (const LimitSlot& slot : context.values) {
            if (slot.nodeId == nodeId) {
                return &slot;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::string_view locale() const noexcept {
        return {locale_.data(), localeLength_};
    }

    [[nodiscard]] std::int64_t held() const noexcept {
        return side_ == LimitSide::Low ? low_ : high_;
    }

    [[nodiscard]] bool worked(const ScreenPackage& owner, std::string_view nodeId, std::uint32_t part) const noexcept {
        return editing_ && !nodeId.empty() && nodeId == nodeId_ && owner.id == screenId_ && part == static_cast<std::uint32_t>(side_);
    }

    [[nodiscard]] bool onTrack(const std::optional<PressAction>& under) const noexcept {
        return editing_ && under.has_value() && under->nodeId == nodeId_ && under->limit.has_value()
               && under->limit->part == (side_ == LimitSide::High ? LimitPart::High : LimitPart::Low);
    }

    [[nodiscard]] bool over(const std::optional<PressAction>& under, Press pressed) const noexcept {
        const LimitPart part = pressed == Press::PointerCancel ? LimitPart::Cancel : LimitPart::Confirm;
        return under.has_value() && under->nodeId == nodeId_ && under->limit.has_value() && under->limit->part == part;
    }

    /// An edit of `side` of `nodeId`: the one under way, or a new one. An edit starts only on an editor on display,
    /// holding a pair it can show: its screen is the one shown, with no modal layer over it (it is never on a layer
    /// or a frame, `MDUX-X053`, and only critical controls answer beneath a layer).
    [[nodiscard]] bool open(const ScreenPackage& owner,
                            std::string_view     nodeId,
                            LimitSide            side,
                            const LimitContext&  context,
                            Ineligible           ineligible) noexcept {
        if (editing_ && nodeId == nodeId_ && owner.id == screenId_ && side == side_) {
            lastInputMs_ = context.nowMs;
            return true;
        }
        if (!onDisplay(owner, nodeId, context, ineligible)) {
            return false;
        }
        capture(owner, nodeId, side, context);
        begin(context.nowMs);
        return true;
    }

    /// What an edit of `side` of `nodeId`, which `onDisplay()` has accepted, stands on: the declaration, the screen,
    /// the locale and the pair in force. A pending press holds it as a live edit does, and both are compared alike.
    void capture(const ScreenPackage& owner, std::string_view nodeId, LimitSide side, const LimitContext& context) noexcept {
        const LimitSlot* const slot = pairOf(context, nodeId);
        cancel();
        spec_     = *specOf(owner, nodeId);
        screenId_ = owner.id;
        nodeId_   = owner.find(nodeId)->id;
        side_     = side;
        low_      = slot->low;
        high_     = slot->high;
        std::ranges::copy(context.locale, locale_.begin());
        localeLength_ = context.locale.size();
        localeKey_    = context.lockout.locale();
        lastInputMs_  = context.nowMs;
    }

    /// Opens the edit of what was captured, proposing the value in force.
    void begin(std::uint64_t nowMs) noexcept {
        editing_     = true;
        proposed_    = held();
        stagedMs_    = nowMs;
        lastInputMs_ = nowMs;
    }

    /// Whether anything stands on a snapshot: an edit, or a press that will open one.
    [[nodiscard]] bool standing() const noexcept {
        return editing_ || press_ == Press::KeyOpen;
    }

    /// Whether `nodeId` is an editor shown, answering and holding a pair it can show.
    [[nodiscard]] bool onDisplay(const ScreenPackage& owner, std::string_view nodeId, const LimitContext& context, Ineligible ineligible) const noexcept {
        const LimitSpec* const spec = specOf(owner, nodeId);
        const LimitSlot* const slot = pairOf(context, nodeId);
        return spec != nullptr && slot != nullptr && context.screen == owner.id && context.layer.empty() && !context.moving && !lockedOut(owner, context.lockout)
               && !std::ranges::contains(ineligible, nodeId) && context.locale.size() <= locale_.size()
               && checkLimitPair(*spec, slot->low, slot->high).has_value();
    }

    [[nodiscard]] static bool pointerPress(Press press) noexcept {
        return press == Press::Drag || press == Press::PointerCancel || press == Press::PointerConfirm;
    }

    /// Cancels an edit met by a call for another screen than the one it was made on.
    void dropIfForeign(const ScreenPackage& owner) noexcept {
        if (standing() && owner.id != screenId_) {
            cancel();
        }
        dropIfRedeclared(owner);
    }

    /// Cancels an edit whose own screen no longer declares the editor as it was when the edit started: a value
    /// proposed against another range, unit or source is not that editor's.
    void dropIfRedeclared(const ScreenPackage& owner) noexcept {
        if (!standing() || owner.id != screenId_) {
            return;
        }
        const LimitSpec* const spec = specOf(owner, nodeId_);
        if (spec == nullptr || lockedOut(owner, lockout_) || !(*spec == spec_)) {
            cancel();
        }
    }

    /// Takes `value` as the proposal, or refuses it where it would meet or cross the partner. A refused drag proposes
    /// nothing; a refused step leaves the proposal where it was. Nothing can be confirmed while refused.
    void propose(std::int64_t value, std::uint64_t nowMs, bool dragged) noexcept {
        const std::int64_t partner  = side_ == LimitSide::Low ? high_ : low_;
        const auto         accepted = proposeLimit(spec_, side_, partner, value);
        lastInputMs_ = nowMs;
        if (accepted.has_value()) {
            if (crossed_ || *accepted != proposed_) {
                stagedMs_ = nowMs;
            }
            proposed_ = *accepted;
            crossed_  = false;
            return;
        }
        if (accepted.error() != ScreenError::LimitsNotOrdered) {
            cancel();  // a value no track or key gives: refuse the edit rather than guess
            return;
        }
        crossed_  = true;
        stagedMs_ = nowMs;
        if (dragged) {
            proposed_ = held();
        }
    }

    /// Cancels what no longer stands, an edit or a press that would open one: another screen or locale, a layer, a
    /// transition, a clock gone back, a disabled control, one left alone too long, or either limit moved under it.
    void guard(const LimitContext& context, Ineligible ineligible) noexcept {
        bool stale = false;
        if (standing()) {
            const LimitSlot* const slot = pairOf(context, nodeId_);
            stale = context.screen != screenId_ || !context.layer.empty() || context.moving || context.lockout == Lockout::Locked || context.nowMs < lastMs_
                    || context.locale != locale() || context.lockout.locale() != localeKey_ || std::ranges::contains(ineligible, nodeId_)
                    || context.nowMs - lastInputMs_ >= limitIdleTimeoutMs || slot == nullptr || slot->low != low_ || slot->high != high_;
        }
        if (stale) {
            cancel();
        }
        lastMs_  = context.nowMs;
        lockout_ = context.lockout;
    }

    /// Starts the press of an answer. A confirming press too soon after the proposal changed is a bounce or a double
    /// press: it starts nothing and restarts the gap, so that chatter never confirms.
    void arm(Press press, std::uint64_t nowMs) noexcept {
        lastInputMs_ = nowMs;
        if (press != Press::PointerCancel && press != Press::None && nowMs < stagedMs_ + minLimitConfirmGapMs) {
            stagedMs_ = nowMs;
            return;
        }
        press_ = press;
    }

    [[nodiscard]] std::optional<LimitCommit> commit() noexcept {
        if (!editing_ || crossed_ || proposed_ == held()) {
            return std::nullopt;
        }
        const std::int64_t partner = side_ == LimitSide::Low ? high_ : low_;
        if (!proposeLimit(spec_, side_, partner, proposed_).has_value()) {
            return std::nullopt;
        }
        const LimitCommit result{.nodeId         = nodeId_,
                                 .source         = side_ == LimitSide::Low ? spec_.lowSource : spec_.highSource,
                                 .requirement    = spec_.requirement,
                                 .unitId         = spec_.unitId,
                                 .side           = side_,
                                 .value          = proposed_,
                                 .previous       = held(),
                                 .partner        = partner,
                                 .fractionDigits = spec_.fractionDigits};
        cancel();
        return result;
    }

    bool                      editing_{false};
    bool                      crossed_{false};
    Press                     press_{Press::None};
    LimitSide                 side_{LimitSide::Low};
    LimitSpec                 spec_{};
    std::string_view          screenId_{};
    std::string_view          nodeId_{};
    bool                      keyed_{false};  ///< the keyboard focus has been on the edit since the pointer last was
    std::int64_t              proposed_{0};
    std::int64_t              low_{0};     ///< the pair in force when the edit began
    std::int64_t              high_{0};
    std::array<char, 35>      locale_{};
    std::size_t               localeLength_{0};
    LocaleKey                 localeKey_{};  ///< the selection the edit began in (#557)
    std::uint64_t             lastMs_{0};
    Lockout                   lockout_{Lockout::Locked};
    std::uint64_t             lastInputMs_{0};
    std::uint64_t             stagedMs_{0};
};

}  // namespace mdux::medui
