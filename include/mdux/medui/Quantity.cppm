// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.quantity
// Role: Bounded entry of a dose, rate or volume: typed characters to a fixed-point value, a read-back, and the one
//       commit a confirmed read-back yields (#541).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-058 Deterministic animation
// Compliance: ADR-076 Bounded quantity entry
// LLM: Read ADR-076 first. Only `QuantityEntry` turns typing into a `QuantityCommit`, only from a read-back, and
//      every doubt cancels. Nothing here rounds, clamps or converts through floating point: a character that cannot
//      be part of the number marks the entry refused, and only deleting or cancelling leaves it.

export module mdux.medui.quantity;

import std;
import mdux.core.units;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.text.schema;
export import mdux.medui.screen;

export namespace mdux::medui {

/// The least injected time from a read-back appearing to the press that confirms it: a press sooner is taken for a
/// bouncing contact or a double press (ADR-076). Provisional, and not validated with operators or on a device.
inline constexpr std::uint64_t minQuantityConfirmGapMs = 300;
/// An entry nobody touches for this long is abandoned, so that a later operator does not confirm it. Provisional.
inline constexpr std::uint64_t quantityIdleTimeoutMs = 60000;

/**
 * @brief What an entry was started under. Any difference at a later call cancels it.
 *
 * `screen` is the screen shown and `layer` the modal layer over it, empty for none. `moving` is `motionRunning()`.
 * `values` are the quantities `source` holds now, as bound for the frame: a value that changes under an entry
 * cancels it. `locale` and `format` are the bound text package's, which decide the characters typed.
 */
struct QuantityContext {
    Lockout                        lockout;  ///< no default: omitting it does not compile (#548); first, so that it is stated first
    std::string_view               screen{};
    std::string_view               layer{};
    bool                           moving{false};
    std::uint64_t                  nowMs{0};
    std::string_view               locale{};
    mdux::text::NumberFormat       format{};
    std::span<const QuantitySlot>  values{};
    /// The lock (#548), `lockout(owner, locks)`. A locked screen starts nothing and ends what was started, and a screen
    /// with a `ScreenLock` is locked until this says otherwise.
};

/// A confirmed quantity, and the only way one leaves the library. `sequence` is the host's to set.
struct QuantityCommit {
    std::string_view nodeId{};
    std::string_view source{};
    std::string_view requirement{};
    std::string_view unitId{};
    std::int64_t     value{0};  ///< fixed point, with `fractionDigits` decimals
    std::uint8_t     fractionDigits{0};
    SoftBreach       breach{SoftBreach::None};  ///< outside a soft limit, which the read-back said
    std::uint64_t    sequence{0};

    [[nodiscard]] constexpr bool operator==(const QuantityCommit&) const noexcept = default;
};

/**
 * @brief Works one entry at a time (ADR-076).
 *
 * A press on a `QuantityInput` and a key of its keypad carry no value (`resolvePress()`, `keyStroke()`). The host
 * hands them here with injected time and applies a value only from the `QuantityCommit` returned: at most one per
 * entry, only after its read-back was confirmed by a second, separate action. `view()` is what `render()` draws.
 * `ineligible` is the host's list of disabled node ids.
 */
class QuantityEntry {
public:
    using Ineligible = std::span<const std::string_view>;

    /// A key of an on-screen keypad, as `keyStroke()` resolved it. A stroke for another kind of target is ignored.
    void stroke(const ScreenPackage& owner, const KeyStroke& stroke, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        switch (stroke.command) {
            case KeyCommand::Scalar:     type(owner, stroke.target, stroke.scalar, context, ineligible); break;
            case KeyCommand::DeleteBack: erase(owner, stroke.target, context, ineligible); break;
            case KeyCommand::Commit:     requestReadBack(owner, stroke.target, context, ineligible); break;
            case KeyCommand::Shift:
            case KeyCommand::NewLine:    break;  // a keypad has neither
        }
    }

    /// One typed character for the node `nodeId`, from a keypad or from the host's keyboard. It starts an entry.
    void type(const ScreenPackage& owner, std::string_view nodeId, char32_t scalar, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        const QuantitySpec* const spec = specOf(owner, nodeId);
        // An input that is not on display starts nothing: its screen is the one shown, with no modal layer over it
        // (it is never on a layer or a frame, MDUX-X051, and only critical controls answer beneath a layer).
        if (spec == nullptr || context.screen != owner.id || !context.layer.empty() || context.moving || lockedOut(owner, context.lockout) || std::ranges::contains(ineligible, nodeId)) {
            return;
        }
        if (stage_ != Stage::Idle && (nodeId != nodeId_ || owner.id != screenId_)) {
            cancel();
        }
        if (stage_ == Stage::ReadBack) {
            return;  // nothing typed changes the value being read back
        }
        if (stage_ == Stage::Idle) {
            start(owner, nodeId, *spec, context);
        }
        lastInputMs_ = context.nowMs;
        if (refusal_ != QuantityRefusal::None) {
            return;  // a refused entry takes nothing more
        }
        const bool digit     = scalar >= context.format.zeroDigit && scalar - context.format.zeroDigit < 10;
        const bool separator = scalar == context.format.decimal && spec_.fractionDigits > 0;
        // Anything else is not stored, as `FieldEditor` stores no refused scalar: the font need not hold it.
        if ((!digit && !separator) || length_ >= quantityCapacity(spec_)) {
            refusal_ = QuantityRefusal::Invalid;
            return;
        }
        const Parsed before = parse();
        typed_[length_++]   = scalar;
        // A digit or separator is shown as typed, then judged: no part of a number is dropped or rounded away unseen.
        if (separator) {
            if (length_ == 1 || before.separator) {
                refusal_ = QuantityRefusal::Invalid;  // no naked point, and one point only
            }
            return;
        }
        if (!before.separator && length_ == 2 && typed_[0] == context.format.zeroDigit) {
            refusal_ = QuantityRefusal::Invalid;  // a digit after a leading zero: a point may have been missed
        } else if (before.separator && before.fraction >= spec_.fractionDigits) {
            refusal_ = QuantityRefusal::Invalid;  // more fraction digits than the template: refused, never rounded
        } else if (!before.separator && before.whole >= wholeDigits(spec_)) {
            refusal_ = QuantityRefusal::OutOfRange;  // more whole digits than the greatest value has
        }
    }

    /// Removes the last character. A refused entry is emptied, so that no part of what was refused remains; a
    /// read-back returns to the entry.
    void erase(const ScreenPackage& owner, std::string_view nodeId, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        if (!worked(owner, nodeId)) {
            return;
        }
        lastInputMs_ = context.nowMs;
        pressed_     = Press::None;
        if (stage_ == Stage::ReadBack) {
            stage_ = Stage::Entering;
        } else if (refusal_ != QuantityRefusal::None) {
            typed_.fill(0);
            length_  = 0;
            refusal_ = QuantityRefusal::None;
        } else if (length_ > 0) {
            typed_[--length_] = 0;
        }
    }

    /// Asks for the read-back of what was typed. Refused entries stay refused; an incomplete number is refused.
    void requestReadBack(const ScreenPackage& owner, std::string_view nodeId, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        if (!worked(owner, nodeId) || stage_ != Stage::Entering || refusal_ != QuantityRefusal::None || length_ == 0) {
            return;
        }
        lastInputMs_        = context.nowMs;
        const Parsed parsed = parse();
        if (typed_[length_ - 1] == format_.decimal && spec_.fractionDigits > 0) {
            refusal_ = QuantityRefusal::Invalid;  // a point with nothing after it
            return;
        }
        if (!withinHardRange(spec_, parsed.value)) {
            refusal_ = QuantityRefusal::OutOfRange;
            return;
        }
        value_       = parsed.value;
        stage_       = Stage::ReadBack;
        readBackMs_  = context.nowMs;
        pressed_     = Press::None;
    }

    /// A primary pointer press that resolved to `under` on `owner`. A press on neither this entry's node nor its
    /// keypad abandons it.
    void pointerDown(const ScreenPackage&              owner,
                     const std::optional<PressAction>& under,
                     const QuantityContext&            context,
                     Ineligible                        ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        pressed_ = Press::None;
        keyed_   = false;  // the pointer has it now, and takes the keyboard focus to no control
        if (stage_ == Stage::Idle) {
            return;
        }
        if (owner.id != screenId_ || !under.has_value() || (under->nodeId != nodeId_ && !isKeypad(owner, under->nodeId))) {
            cancel();
            return;
        }
        if (under->nodeId == nodeId_ && under->quantity.has_value() && stage_ == Stage::ReadBack) {
            arm(*under->quantity == QuantityPart::Cancel    ? Press::PointerCancel
                : *under->quantity == QuantityPart::Confirm ? Press::PointerConfirm
                                                            : Press::None,
                context.nowMs);
        }
    }

    /// The pointer moved over what `under` resolves to. Leaving an answer abandons that press, not the entry.
    void pointerMove(const ScreenPackage&              owner,
                     const std::optional<PressAction>& under,
                     const QuantityContext&            context,
                     Ineligible                        ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfNotItsOwn(owner);
        if ((pressed_ == Press::PointerCancel || pressed_ == Press::PointerConfirm) && !over(under, pressed_)) {
            pressed_ = Press::None;
        }
    }

    /// The primary pointer was released over what `under` resolves to.
    [[nodiscard]] std::optional<QuantityCommit> pointerUp(const ScreenPackage&              owner,
                                                          const std::optional<PressAction>& under,
                                                          const QuantityContext&            context,
                                                          Ineligible                        ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfNotItsOwn(owner);
        if (pressed_ != Press::PointerCancel && pressed_ != Press::PointerConfirm) {
            return std::nullopt;
        }
        const Press pressed = std::exchange(pressed_, Press::None);
        if (!over(under, pressed)) {
            return std::nullopt;
        }
        if (pressed == Press::PointerCancel) {
            cancel();
            return std::nullopt;
        }
        return commit();
    }

    /// The commit key went down with the keyboard focus on `focused` (empty for none). In an entry it asks for the
    /// read-back; in a read-back it starts the confirming press. Auto-repeat is the host's to drop.
    void keyDown(const ScreenPackage& owner, std::string_view focused, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
        pressed_ = Press::None;
        if (!worked(owner, focused)) {
            return;
        }
        keyed_ = true;
        if (stage_ == Stage::ReadBack) {
            arm(Press::KeyConfirm, context.nowMs);
        } else {
            requestReadBack(owner, focused, context, ineligible);
        }
    }

    /// The commit key came up and the keyboard confirms `confirmedNode`: empty where it confirms nothing.
    [[nodiscard]] std::optional<QuantityCommit>
    keyUp(const ScreenPackage& owner, std::string_view confirmedNode, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfNotItsOwn(owner);
        if (std::exchange(pressed_, Press::None) != Press::KeyConfirm || confirmedNode != nodeId_) {
            return std::nullopt;
        }
        return commit();
    }

    /// Call once a frame with the current context, so that a stale entry is not shown.
    void observe(const ScreenPackage& owner, const QuantityContext& context, Ineligible ineligible = {}) noexcept {
        guard(context, ineligible);
        dropIfRedeclared(owner);
    }

    /// Keyboard focus is now on `focused`, empty for none. Focus moving to another control abandons the entry, and so
    /// does the keyboard losing the focus it had on it. An entry the keyboard never held, or that the pointer has
    /// since taken over, is not the focus's to end: the host calls `cancel()` when it loses the input altogether.
    void focusChanged(std::string_view focused) noexcept {
        if (stage_ == Stage::Idle) {
            return;
        }
        if (focused == nodeId_) {
            keyed_ = true;
        } else if (!focused.empty() || keyed_) {
            cancel();
        }
    }

    /// Abandons the entry: `Cancel`, `Back`, a cancelled pointer, a dropped batch, focus lost by the host, a storage
    /// rebuild. Always safe to call; nothing is committed and `source` is untouched.
    void cancel() noexcept {
        stage_    = Stage::Idle;
        refusal_  = QuantityRefusal::None;
        pressed_  = Press::None;
        keyed_    = false;
        typed_.fill(0);
        length_   = 0;
        value_    = 0;
        nodeId_   = {};
        screenId_ = {};
    }

    /// The node being entered, empty for none.
    [[nodiscard]] std::string_view node() const noexcept {
        return nodeId_;
    }

    /// What the next frame draws.
    [[nodiscard]] QuantityView view() const noexcept {
        if (stage_ == Stage::Idle) {
            return {};
        }
        QuantityView view{.screenId = screenId_,
                          .nodeId   = nodeId_,
                          .stage    = stage_ == Stage::ReadBack ? QuantityStage::ReadBack : QuantityStage::Entering,
                          .refusal  = refusal_,
                          .length   = static_cast<std::uint8_t>(length_),
                          .value    = stage_ == Stage::ReadBack ? value_ : 0};
        std::ranges::copy(typed_, view.typed.begin());
        return view;
    }

private:
    enum class Stage : std::uint8_t { Idle, Entering, ReadBack };
    enum class Press : std::uint8_t { None, PointerCancel, PointerConfirm, KeyConfirm };

    struct Parsed {
        std::int64_t value{0};  ///< fixed point, the fraction padded to the template's digits
        std::size_t  whole{0};
        std::size_t  fraction{0};
        bool         separator{false};
    };

    [[nodiscard]] static const QuantitySpec* specOf(const ScreenPackage& owner, std::string_view nodeId) noexcept {
        const CompiledNode* const node = nodeId.empty() ? nullptr : owner.find(nodeId);
        return node == nullptr ? nullptr : std::get_if<QuantitySpec>(&node->payload);
    }

    /// The digits of `hardMax`'s whole part, at least one: a template wider than the range needs admits no more.
    [[nodiscard]] static std::size_t wholeDigits(const QuantitySpec& spec) noexcept {
        std::int64_t whole = spec.hardMax;
        for (std::size_t digit = 0; digit < spec.fractionDigits; ++digit) {
            whole /= 10;
        }
        std::size_t digits = 1;
        for (; whole >= 10; whole /= 10) {
            ++digits;
        }
        return digits;
    }

    /// Integer arithmetic only. At most `maxQuantityEntry` characters, of which the digits that count are bounded by
    /// the template's, so nothing overflows.
    [[nodiscard]] Parsed parse() const noexcept {
        Parsed parsed;
        for (std::size_t index = 0; index < length_; ++index) {
            if (typed_[index] == format_.decimal && spec_.fractionDigits > 0) {
                parsed.separator = true;
                continue;
            }
            parsed.value = parsed.value * 10 + static_cast<std::int64_t>(typed_[index] - format_.zeroDigit);
            ++(parsed.separator ? parsed.fraction : parsed.whole);
        }
        for (std::size_t digit = parsed.fraction; digit < spec_.fractionDigits; ++digit) {
            parsed.value *= 10;
        }
        return parsed;
    }

    [[nodiscard]] bool worked(const ScreenPackage& owner, std::string_view nodeId) const noexcept {
        return stage_ != Stage::Idle && !nodeId.empty() && nodeId == nodeId_ && owner.id == screenId_;
    }

    [[nodiscard]] bool isKeypad(const ScreenPackage& owner, std::string_view nodeId) const noexcept {
        const CompiledNode* const node   = owner.find(nodeId);
        const KeyboardSpec* const keypad = node == nullptr ? nullptr : std::get_if<KeyboardSpec>(&node->payload);
        return keypad != nullptr && keypad->target == nodeId_;
    }

    [[nodiscard]] bool over(const std::optional<PressAction>& under, Press pressed) const noexcept {
        const QuantityPart part = pressed == Press::PointerCancel ? QuantityPart::Cancel : QuantityPart::Confirm;
        return under.has_value() && under->nodeId == nodeId_ && under->quantity == part;
    }

    void start(const ScreenPackage& owner, std::string_view nodeId, const QuantitySpec& spec, const QuantityContext& context) noexcept {
        const CompiledNode* const node = owner.find(nodeId);
        stage_                         = Stage::Entering;
        spec_                          = spec;
        screenId_                      = owner.id;
        nodeId_                        = node->id;
        screen_                        = context.screen;
        layer_                         = context.layer;
        locale_                        = context.locale;
        localeKey_                     = context.lockout.locale();
        format_                        = context.format;
        baseline_                      = valueOf(context, nodeId);
        lastInputMs_                   = context.nowMs;
    }

    [[nodiscard]] static std::optional<std::int64_t> valueOf(const QuantityContext& context, std::string_view nodeId) noexcept {
        for (const QuantitySlot& slot : context.values) {
            if (slot.nodeId == nodeId) {
                return slot.value;
            }
        }
        return std::nullopt;
    }

    /// Cancels an entry whose own screen no longer declares the input as it was when the entry started: a value
    /// typed against other limits, another unit or another source is not that input's.
    void dropIfRedeclared(const ScreenPackage& owner) noexcept {
        if (stage_ == Stage::Idle || owner.id != screenId_) {
            return;
        }
        const QuantitySpec* const spec = specOf(owner, nodeId_);
        if (spec == nullptr || lockedOut(owner, lockout_) || !(*spec == spec_)) {
            cancel();
        }
    }

    /// As `dropIfRedeclared()`, for a call that continues the entry: another package than the input's cannot be
    /// compared, so it cancels.
    void dropIfNotItsOwn(const ScreenPackage& owner) noexcept {
        if (stage_ != Stage::Idle && owner.id != screenId_) {
            cancel();
        }
        dropIfRedeclared(owner);
    }

    /// Cancels what no longer stands: another screen, layer or locale, a transition, a clock gone back, a disabled
    /// control, an entry left alone too long, or a value that moved under it.
    void guard(const QuantityContext& context, Ineligible ineligible) noexcept {
        const bool stale = stage_ != Stage::Idle
                           && (context.screen != screen_ || context.layer != layer_ || context.moving || context.lockout == Lockout::Locked || context.nowMs < lastMs_
                               || context.locale != locale_ || context.lockout.locale() != localeKey_ || context.format.decimal != format_.decimal
                               || context.format.zeroDigit != format_.zeroDigit || std::ranges::contains(ineligible, nodeId_)
                               || context.nowMs - lastInputMs_ >= quantityIdleTimeoutMs || valueOf(context, nodeId_) != baseline_);
        if (stale) {
            cancel();
        }
        lastMs_  = context.nowMs;
        lockout_ = context.lockout;
    }

    /// Starts the press of an answer. A confirming press too soon after the read-back appeared is a bounce or a
    /// double press: it starts nothing and restarts the gap, so that chatter never confirms.
    void arm(Press press, std::uint64_t nowMs) noexcept {
        lastInputMs_ = nowMs;
        if (press != Press::PointerCancel && press != Press::None && nowMs < readBackMs_ + minQuantityConfirmGapMs) {
            readBackMs_ = nowMs;
            return;
        }
        pressed_ = press;
    }

    [[nodiscard]] std::optional<QuantityCommit> commit() noexcept {
        if (stage_ != Stage::ReadBack) {
            return std::nullopt;
        }
        const QuantityCommit result{.nodeId         = nodeId_,
                                    .source         = spec_.source,
                                    .requirement    = spec_.requirement,
                                    .unitId         = spec_.unitId,
                                    .value          = value_,
                                    .fractionDigits = spec_.fractionDigits,
                                    .breach         = quantitySoftBreach(spec_, value_)};
        cancel();
        return result;
    }

    Stage                                  stage_{Stage::Idle};
    QuantityRefusal                        refusal_{QuantityRefusal::None};
    Press                                  pressed_{Press::None};
    bool                                   keyed_{false};  ///< the keyboard focus has been on the entry since the pointer last was
    std::array<char32_t, maxQuantityEntry> typed_{};
    std::size_t                            length_{0};
    std::int64_t                           value_{0};
    QuantitySpec                           spec_{};
    std::string_view                       screenId_{};
    std::string_view                       nodeId_{};
    std::string_view                       screen_{};
    std::string_view                       layer_{};
    std::string_view                       locale_{};
    LocaleKey                              localeKey_{};  ///< the selection the entry began in (#557)
    mdux::text::NumberFormat               format_{};
    std::optional<std::int64_t>            baseline_{};
    std::uint64_t                          lastMs_{0};
    Lockout                                lockout_{Lockout::Locked};
    std::uint64_t                          lastInputMs_{0};
    std::uint64_t                          readBackMs_{0};
};

}  // namespace mdux::medui
