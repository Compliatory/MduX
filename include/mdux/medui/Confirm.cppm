// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.confirm
// Role: The gesture of a `ConfirmAction`: two presses, a hold or a slide, and the one trace a completed one yields (#540).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-058 Deterministic animation
// Compliance: ADR-075 Confirmed actions
// LLM: Read ADR-075 first. Only `ConfirmGate` turns a `ConfirmAction` into an `ActionTrace`, and every doubt cancels:
//      a changed screen or layer, time going backwards, a lost focus, a control that left reach. A hold is confirmed
//      by `advance()` alone, so a host drains its input before advancing.

export module mdux.medui.confirm;

import std;
import mdux.core.units;
import mdux.medui.input;
import mdux.medui.schema;
export import mdux.medui.screen;

export namespace mdux::medui {

/**
 * @brief What an attempt was started under. Any difference at a later call cancels it.
 *
 * `screen` is the screen shown and `layer` the modal layer over it, empty for none: a change of either is a page
 * change or a layer opened. `moving` is `motionRunning()` or a navigator's running fade. `frame` is the product's
 * frame screen, empty for none. An attempt starts only on a control of one of the three (ADR-059): a package that
 * is none of them is not on the display.
 */
struct ConfirmContext {
    Lockout          lockout;  ///< no default: omitting it does not compile (#548); first, so that it is stated first
    std::string_view screen{};
    std::string_view layer{};
    bool             moving{false};
    std::string_view frame{};
    /// The lock (#548), `lockout(owner, locks)`. A locked screen starts nothing and ends what was started, and a screen
    /// with a `ScreenLock` is locked until this says otherwise.
};

/**
 * @brief Works one `ConfirmAction` at a time and says when it was confirmed (ADR-075).
 *
 * A press on a `ConfirmAction` carries no event (`resolvePress()`), so a host that only forwards presses can never
 * perform one. The host hands this object what happens to its input instead, with injected time, and performs the
 * action only on the `ActionTrace` it returns: at most one per attempt, and none for an attempt that was cancelled
 * or expired. The trace's `sequence` is the host's to set, as for a `CriticalButton`.
 *
 * `view()` is what `render()` draws. `ineligible` is the host's list of disabled node ids.
 *
 * Every call takes the package of the attempt's control (`screen()` names it), and the control's declaration is
 * compared on each: an attempt begun on one declaration is never completed against another, and a call that brings
 * another package cancels it.
 */
class ConfirmGate {
public:
    using Ineligible = std::span<const std::string_view>;

    /// A primary pointer press that resolved to `under` on the screen `owner`, at (`x`, `y`).
    void pointerDown(const ScreenPackage&              owner,
                     const std::optional<PressAction>& under,
                     std::int32_t                      x,
                     std::int32_t                      y,
                     const ConfirmContext&             context,
                     std::uint64_t                     nowMs,
                     Ineligible                        ineligible = {}) noexcept {
        guard(context, nowMs, ineligible);
        dropIfRedeclared(owner);
        if (!under.has_value() || !under->confirm.has_value()) {
            cancel();  // a press elsewhere disarms
            return;
        }
        begin(owner, under->nodeId, Source::Pointer, context, nowMs, ineligible);
        if (stage_ == Stage::Sliding) {
            if (!covers(facing(bounds_, mirrored_, confirmThumb(bounds_, 0)), x, y)) {
                cancel();  // only a drag started on the thumb counts
                return;
            }
            grabX_ = x;
        }
    }

    /// The pointer moved. A slide is confirmed here, when it reaches the end of its track.
    [[nodiscard]] std::optional<ActionTrace> pointerMove(const ScreenPackage&  owner,
                                                         std::int32_t          x,
                                                         std::int32_t          y,
                                                         const ConfirmContext& context,
                                                         std::uint64_t         nowMs,
                                                         Ineligible            ineligible = {}) noexcept {
        guard(context, nowMs, ineligible);
        dropIfNotItsOwn(owner);
        // An armed control is pointer-operated between its two presses too, so leaving it then disarms it.
        if (source_ != Source::Pointer || stage_ == Stage::Spent || (!down_ && stage_ != Stage::Armed)) {
            return std::nullopt;
        }
        if (!covers(bounds_, x, y)) {
            cancel();  // leaving the control abandons the attempt, whatever its mode
            return std::nullopt;
        }
        if (stage_ != Stage::Sliding) {
            return std::nullopt;
        }
        const std::int64_t moved  = mirrored_ ? std::int64_t{grabX_} - x : std::int64_t{x} - grabX_;
        const std::int64_t travel = confirmTravel(bounds_);
        progress_ = static_cast<std::uint32_t>(std::clamp<std::int64_t>(moved, 0, travel) * confirmProgressFull / travel);
        return progress_ == confirmProgressFull ? std::optional{confirmed()} : std::nullopt;
    }

    /// The primary pointer was released over what `under` resolves to. A `TwoStep` press completes here.
    [[nodiscard]] std::optional<ActionTrace> pointerUp(const ScreenPackage&              owner,
                                                       const std::optional<PressAction>& under,
                                                       const ConfirmContext&             context,
                                                       std::uint64_t                     nowMs,
                                                       Ineligible                        ineligible = {}) noexcept {
        return released(owner, Source::Pointer, under.has_value() ? under->nodeId : std::string_view{}, context, nowMs, ineligible);
    }

    /// The commit key went down on the keyboard-focused node `focused` of `owner` (empty for none). Auto-repeat is
    /// the host's to drop, as for any press. A `SlideToConfirm` has no keyboard path.
    void keyDown(const ScreenPackage& owner,
                 std::string_view     focused,
                 const ConfirmContext& context,
                 std::uint64_t        nowMs,
                 Ineligible           ineligible = {}) noexcept {
        guard(context, nowMs, ineligible);
        dropIfRedeclared(owner);
        const ConfirmSpec* const spec = specOf(owner, focused);
        if (spec == nullptr || spec->mode == ConfirmMode::SlideToConfirm) {
            cancel();
            return;
        }
        begin(owner, focused, Source::Key, context, nowMs, ineligible);
    }

    /// The commit key came up and the keyboard confirms `confirmedNode`: empty where it confirms nothing.
    [[nodiscard]] std::optional<ActionTrace> keyUp(const ScreenPackage&  owner,
                                                   std::string_view      confirmedNode,
                                                   const ConfirmContext& context,
                                                   std::uint64_t         nowMs,
                                                   Ineligible            ineligible = {}) noexcept {
        return released(owner, Source::Key, confirmedNode, context, nowMs, ineligible);
    }

    /// Injected time reached `nowMs`: a hold that lasted long enough is confirmed, and an armed control expires.
    /// Call it after the frame's input has been handed over, so that a release seen in the same frame cancels.
    [[nodiscard]] std::optional<ActionTrace>
    advance(const ScreenPackage& owner, const ConfirmContext& context, std::uint64_t nowMs, Ineligible ineligible = {}) noexcept {
        guard(context, nowMs, ineligible);
        dropIfNotItsOwn(owner);
        if (stage_ != Stage::Holding) {
            return std::nullopt;
        }
        const std::uint64_t held = nowMs - sinceMs_;
        progress_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(held, spec_.holdMs) * confirmProgressFull / spec_.holdMs);
        return held >= spec_.holdMs ? std::optional{confirmed()} : std::nullopt;
    }

    /// Keyboard focus is now on `focused`, empty for none. Focus moving to another control ends the attempt, and so
    /// does losing the focus a key attempt started with.
    void focusChanged(std::string_view focused) noexcept {
        if (stage_ != Stage::Idle && focused != nodeId_ && (!focused.empty() || source_ == Source::Key)) {
            cancel();
        }
    }

    /// Ends the attempt and disarms: pointer cancellation, the host's focus loss, `Cancel`, `Back`, a dropped batch,
    /// a storage rebuild. Always safe to call; nothing is traced.
    void cancel() noexcept {
        stage_    = Stage::Idle;
        down_     = false;
        progress_ = 0;
        nodeId_   = {};
        screenId_ = {};
    }

    /// The package of the control an attempt is on, empty for none: the one to hand to the next call.
    [[nodiscard]] std::string_view screen() const noexcept {
        return stage_ == Stage::Idle ? std::string_view{} : screenId_;
    }

    /// What the next frame draws.
    [[nodiscard]] ConfirmView view() const noexcept {
        ConfirmPhase phase = ConfirmPhase::Idle;
        if (stage_ == Stage::Armed) {
            phase = ConfirmPhase::Armed;
        } else if (stage_ == Stage::Holding || (stage_ == Stage::Spent && spec_.mode == ConfirmMode::HoldToConfirm)) {
            phase = ConfirmPhase::Holding;
        } else if (stage_ == Stage::Sliding || (stage_ == Stage::Spent && spec_.mode == ConfirmMode::SlideToConfirm)) {
            phase = ConfirmPhase::Sliding;
        }
        if (phase == ConfirmPhase::Idle) {
            return {};
        }
        return {.screenId = screenId_, .nodeId = nodeId_, .phase = phase, .progress = phase == ConfirmPhase::Armed ? 0U : progress_};
    }

private:
    enum class Stage : std::uint8_t {
        Idle,
        Pressing,  ///< `TwoStep`: the first press is down and nothing is armed yet
        Armed,     ///< `TwoStep`: armed, with or without the second press down
        Holding,
        Sliding,
        Spent,  ///< confirmed; nothing more until the release
    };
    enum class Source : std::uint8_t { Pointer, Key };

    [[nodiscard]] static bool covers(const NodeRect& rect, std::int32_t x, std::int32_t y) noexcept {
        return x >= rect.x && y >= rect.y && x - rect.x < rect.width && y - rect.y < rect.height;
    }

    [[nodiscard]] static NodeRect facing(const NodeRect& node, bool mirrored, const NodeRect& part) noexcept {
        return mirrored ? NodeRect{.x = node.x + node.x + node.width - part.x - part.width, .y = part.y, .width = part.width, .height = part.height} : part;
    }

    /// What the press gap remembers of an id. `cancel()` precedes a storage rebuild, so the gap, which outlives it,
    /// keeps a hash and never a view. A collision only refuses a press.
    [[nodiscard]] static std::size_t key(std::string_view id) noexcept {
        return std::hash<std::string_view>{}(id);
    }

    [[nodiscard]] static const ConfirmSpec* specOf(const ScreenPackage& owner, std::string_view nodeId) noexcept {
        const CompiledNode* const node = nodeId.empty() ? nullptr : owner.find(nodeId);
        return node == nullptr ? nullptr : std::get_if<ConfirmSpec>(&node->payload);
    }

    /// Cancels what no longer stands: another screen or layer, a transition, a clock gone back, a disabled control,
    /// an armed control past its time.
    void guard(const ConfirmContext& context, std::uint64_t nowMs, Ineligible ineligible) noexcept {
        const bool stale = stage_ != Stage::Idle
                           && (context.screen != context_.screen || context.layer != context_.layer || context.frame != context_.frame || !context.lockout.sameLocaleAs(context_.lockout) || context.moving || context.lockout == Lockout::Locked || nowMs < lastMs_
                               || std::ranges::contains(ineligible, nodeId_) || (stage_ == Stage::Armed && nowMs - sinceMs_ >= spec_.timeoutMs));
        if (stale) {
            cancel();
        }
        lastMs_  = nowMs;
        lockout_ = context.lockout;
    }

    /// Cancels an attempt whose own package no longer declares the control as it was when the attempt began: its
    /// mode, action, times, place or direction.
    void dropIfRedeclared(const ScreenPackage& owner) noexcept {
        if (stage_ == Stage::Idle || owner.id != screenId_) {
            return;
        }
        const CompiledNode* const node = owner.find(nodeId_);
        const ConfirmSpec* const  spec = specOf(owner, nodeId_);
        if (spec == nullptr || lockedOut(owner, lockout_) || !(*spec == spec_) || !(node->bounds == bounds_) || node->mirrored != mirrored_) {
            cancel();
        }
    }

    /// As `dropIfRedeclared()`, for a call that continues the attempt: another package than the control's cannot be
    /// compared, so it cancels.
    void dropIfNotItsOwn(const ScreenPackage& owner) noexcept {
        if (stage_ != Stage::Idle && owner.id != screenId_) {
            cancel();
        }
        dropIfRedeclared(owner);
    }

    void begin(const ScreenPackage&  owner,
               std::string_view      nodeId,
               Source                source,
               const ConfirmContext& context,
               std::uint64_t         nowMs,
               Ineligible            ineligible) noexcept {
        // A control of a package that is not on the display starts nothing. Under a modal layer the screen and the
        // frame stay eligible: a critical control is never covered and stays operable beneath it (ADR-059).
        if ((owner.id != context.screen && owner.id != context.layer && owner.id != context.frame) || lockedOut(owner, context.lockout)) {
            cancel();
            return;
        }
        // A press too soon after a release on the same `TwoStep` control is a bouncing contact: it disarms, starts
        // nothing, and restarts the gap, so that chatter never arms. A clock gone back counts as too soon.
        if (releasedNode_ == key(nodeId) && releasedScreen_ == key(owner.id) && nowMs < releasedMs_ + minConfirmPressGapMs) {
            cancel();
            releasedMs_ = nowMs;
            return;
        }
        // The second press of an armed control, from the same input.
        if (stage_ == Stage::Armed && !down_ && source_ == source && screenId_ == owner.id && nodeId_ == nodeId) {
            down_ = true;
            return;
        }
        cancel();  // anything else starts again, a second press while one is held included
        const CompiledNode* const node = owner.find(nodeId);
        const ConfirmSpec* const  spec = specOf(owner, nodeId);
        if (spec == nullptr || context.moving || std::ranges::contains(ineligible, nodeId)) {
            return;
        }
        switch (spec->mode) {
            case ConfirmMode::TwoStep:        stage_ = Stage::Pressing; break;
            case ConfirmMode::HoldToConfirm:  stage_ = Stage::Holding; break;
            case ConfirmMode::SlideToConfirm: stage_ = Stage::Sliding; break;
            case ConfirmMode::Unspecified:    return;
        }
        spec_     = *spec;
        screenId_ = owner.id;
        nodeId_   = node->id;
        bounds_   = node->bounds;
        mirrored_ = node->mirrored;
        source_   = source;
        context_  = context;
        sinceMs_  = nowMs;
        down_     = true;
    }

    [[nodiscard]] std::optional<ActionTrace>
    released(const ScreenPackage&  owner,
             Source                source,
             std::string_view      over,
             const ConfirmContext& context,
             std::uint64_t         nowMs,
             Ineligible            ineligible) noexcept {
        guard(context, nowMs, ineligible);
        dropIfNotItsOwn(owner);
        if (stage_ == Stage::Idle) {
            return std::nullopt;
        }
        if (source != source_ || !down_) {
            // A release this attempt did not start: it keeps an armed control only where it lands on it.
            if (over != nodeId_) {
                cancel();
            }
            return std::nullopt;
        }
        down_ = false;
        if (over == nodeId_ && (stage_ == Stage::Pressing || stage_ == Stage::Armed)) {
            releasedNode_   = key(nodeId_);  // kept through `cancel()`: what follows a release is judged against it
            releasedScreen_ = key(screenId_);
            releasedMs_     = nowMs;
        }
        if (over == nodeId_ && stage_ == Stage::Pressing) {
            stage_   = Stage::Armed;
            sinceMs_ = nowMs;  // the declared timeout runs from the moment it is armed
            return std::nullopt;
        }
        std::optional<ActionTrace> trace;
        if (over == nodeId_ && stage_ == Stage::Armed) {
            trace = confirmed();
        }
        cancel();  // a hold or a slide released short, a press that slid off, or what has just been confirmed
        return trace;
    }

    /// The one trace of an attempt. The control is spent: nothing more comes of this gesture.
    [[nodiscard]] ActionTrace confirmed() noexcept {
        stage_ = Stage::Spent;
        return {.nodeId = nodeId_, .requirement = spec_.requirement, .event = spec_.onPress, .sequence = 0, .mode = spec_.mode};
    }

    Stage            stage_{Stage::Idle};
    Source           source_{Source::Pointer};
    bool             down_{false};
    bool             mirrored_{false};
    ConfirmSpec      spec_{};
    ConfirmContext   context_{.lockout = Lockout::Locked};
    std::string_view screenId_{};
    std::string_view nodeId_{};
    NodeRect         bounds_{};
    std::int32_t     grabX_{0};
    std::uint32_t    progress_{0};
    std::uint64_t    sinceMs_{0};  ///< when a hold started, or a `TwoStep` control was armed
    std::uint64_t    lastMs_{0};
    Lockout          lockout_{Lockout::Locked};
    // The last release on a `TwoStep` control, for the press gap.
    std::optional<std::size_t> releasedScreen_{};
    std::optional<std::size_t> releasedNode_{};
    std::uint64_t              releasedMs_{0};
};

}  // namespace mdux::medui
