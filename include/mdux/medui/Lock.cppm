// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.lock
// Role: The unlock gesture of a `ScreenLock`, and the input a locked screen takes so that nothing else receives it (#548).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-058 Deterministic animation
// Compliance: ADR-083 Screen lock and cleaning mode
// LLM: Read ADR-083 first. Hand `take()` every input event, locked or not, before anything else sees it: it counts the
//      contacts that are down. Only a release after a gesture that nothing interrupted yields an `UnlockRequest`, a
//      hold is made ready by `advance()` alone, and every doubt cancels. Nothing here unlocks: the host does.

export module mdux.medui.lock;

import std;
import mdux.core.units;
import mdux.evidence.digest;
import mdux.medui.input;
import mdux.medui.schema;
export import mdux.medui.screen;

export namespace mdux::medui {

/**
 * @brief What an unlock attempt was started under. Any difference at a later call cancels it.
 *
 * `screen` is the screen shown, `layer` the modal layer over it, empty for none, `frame` the product's frame screen,
 * empty for none, and `locale` the locale the words are bound in. `moving` is `motionRunning()` or a navigator's
 * running fade. A `ScreenLock` is worked only on `screen` or `frame`.
 */
struct LockContext {
    std::string_view screen{};
    std::string_view layer{};
    std::string_view frame{};
    std::string_view locale{};
    bool             moving{false};
};

/// A completed unlock gesture: a request the host may honour by setting its slot's `locked` to false.
struct UnlockRequest {
    std::string_view nodeId{};
    std::string_view requirement{};
    std::string_view source{};
    LockMode         mode{LockMode::Unspecified};
    UnlockGesture    gesture{UnlockGesture::Unspecified};
    std::uint64_t    sequence{};  ///< the host's to set, as for an `ActionTrace`

    [[nodiscard]] constexpr bool operator==(const UnlockRequest&) const noexcept = default;
};

/// What `take()` did with one event.
struct LockOutcome {
    bool                         taken{false};  ///< true: nothing else may receive this event
    std::optional<UnlockRequest> unlock{};
};

/**
 * @brief The layer a locked screen is: it takes the input and works the one gesture that asks to unlock (ADR-083).
 *
 * The host passes **every** `InputEvent` here first, locked or not, and hands on only those not `taken`. While the lock
 * is locked everything is taken. After it opens, so that no release completes a press begun under other conditions:
 *
 * - pointer events carry no contact identifier, so while any contact that was down under the lock may still be down,
 *   every press, move and release is taken, those of newer contacts included, until as many releases as presses have
 *   arrived;
 * - a key that was down under the lock is taken, its repeats and releases included, until every key of its code is up;
 * - on a screen with a lock, a release or a repeat of a press the gate never saw is taken.
 *
 * A screen compiled for a role (#550) that the host does not state, or states another, is taken whole: every event is
 * consumed and any attempt ends, as under a lock, but no gesture begins or continues and no `UnlockRequest` is yielded,
 * even if the lock's own slot is open.
 *
 * A pointer `Cancel` forgets every contact (and is handed on once open, so the host can cancel too); `focusLost()`
 * forgets contacts and keys. A host whose platform can lose a release must report one of them. `advance()` is called
 * once a frame, after the input.
 *
 * - `HoldToUnlock`: one contact (or the commit key held) stays on the gesture area for `hold`; `advance()` then shows
 *   the prompt to let go, and the release within `unlockReleaseWindowMs` asks to unlock. A contact that stays longer
 *   asks nothing: something resting on the glass is not an operator.
 * - `SlideToUnlock`: a drag from the thumb to the end of the track, taking at least `minUnlockSlideMs`, and released
 *   there. There is no keyboard path.
 *
 * No gesture starts while a key other than its own is down, however long ago it was pressed; `focusLost()` forgets a
 * key whose release the platform lost.
 *
 * A second contact, a press elsewhere, the contact leaving its area, `Cancel`, any other key, text, wheel, encoder or
 * focus event, focus loss, another screen, layer, frame or locale, a running transition, a clock gone back and a
 * declaration changed under the attempt all cancel it. A press sooner than `minUnlockContactGapMs` after a release is
 * taken for bounce.
 */
class LockGate {
public:
    [[nodiscard]] LockOutcome take(const InputEvent&    event,
                                   const ScreenPackage& owner,
                                   const LockBinding&   locks,
                                   const LockContext&   context,
                                   std::uint64_t        nowMs) noexcept {
        sync(owner, locks, context, nowMs);
        LockOutcome outcome;
        if (const auto* pointer = std::get_if<PointerEvent>(&event)) {
            outcome = pointerEvent(*pointer, owner, context, nowMs);
        } else if (const auto* key = std::get_if<KeyEvent>(&event)) {
            outcome = keyEvent(*key, owner, context, nowMs);
        } else {
            // Text, focus, encoder and wheel events. While locked they reach nothing, and none is part of the gesture.
            if (locked_) {
                abandon(nowMs);
                outcome.taken = true;
            }
        }
        return outcome;
    }

    /// Injected time reached `nowMs`: a hold that lasted long enough becomes ready, and one that lasted too long is
    /// abandoned. Call it after the frame's input has been handed over.
    void advance(const ScreenPackage& owner, const LockBinding& locks, const LockContext& context, std::uint64_t nowMs) noexcept {
        sync(owner, locks, context, nowMs);
        if (phase_ != LockPhase::Holding && phase_ != LockPhase::Ready) {
            return;
        }
        const std::uint64_t held = nowMs - sinceMs_;
        if (held > std::uint64_t{holdMs_} + unlockReleaseWindowMs) {
            abandon(nowMs);
            return;
        }
        progress_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(held, holdMs_) * unlockProgressFull / holdMs_);
        if (held >= holdMs_) {
            phase_ = LockPhase::Ready;
        }
    }

    /// The host lost input focus, or dropped a batch of events: what was down is no longer known, so nothing is taken
    /// to be down and any attempt ends. The next press is judged on its own.
    void focusLost() noexcept {
        reset();
        contacts_     = 0;
        pointerStale_ = false;
        keysDown_     = {};
        staleKeys_    = 0;
    }

    /// Ends the attempt: a storage rebuild. Always safe to call; nothing is asked.
    void cancel() noexcept {
        reset();
    }

    /// What the next frame draws.
    [[nodiscard]] LockView view() const noexcept {
        if (phase_ == LockPhase::Idle) {
            return {};
        }
        return {.screen = screen_, .phase = phase_, .progress = progress_};
    }

private:
    enum class Source : std::uint8_t { Pointer, Key };

    /// What an attempt began under, as one digest: no view into the host's storage is kept, and two different
    /// identities are never taken for one another, as two equal `std::hash` values could be.
    class Identity {
    public:
        void add(std::uint64_t value) noexcept {
            const auto bytes = std::bit_cast<std::array<std::byte, sizeof value>>(value);
            hash_.update(bytes);
        }
        void add(std::string_view text) noexcept {
            add(std::uint64_t{text.size()});  // so that no two lists of texts run together alike
            hash_.update(std::as_bytes(std::span{text.data(), text.size()}));
        }
        [[nodiscard]] mdux::evidence::Digest digest() const noexcept {
            return hash_.finish();
        }

    private:
        mdux::evidence::Sha256 hash_{};
    };

    [[nodiscard]] static mdux::evidence::Digest conditionsOf(const LockContext& context, const LocaleKey& key) noexcept {
        Identity identity;
        identity.add(context.screen);
        identity.add(context.layer);
        identity.add(context.frame);
        identity.add(context.locale);
        // The selection the host states (#557, ADR-091): an attempt begun in one locale is not completed in another.
        identity.add(std::uint64_t{key.stated()});
        identity.add(std::uint64_t{key.selected()});
        for (std::size_t word = 0; word < 4; ++word) {
            identity.add(key.setWord(word));
        }
        return identity.digest();
    }

    /// The lock an attempt is made on: its package, its node and every member of its declaration.
    [[nodiscard]] static mdux::evidence::Digest lockOf(const ScreenPackage& owner, const CompiledNode& node, const ScreenLockSpec& spec) noexcept {
        Identity identity;
        identity.add(owner.id);
        identity.add(owner.schemaVersion);
        identity.add(static_cast<std::uint64_t>(owner.surfaceWidth));
        identity.add(static_cast<std::uint64_t>(owner.surfaceHeight));
        identity.add(static_cast<std::uint64_t>(owner.direction));
        identity.add(node.id);
        identity.add(static_cast<std::uint64_t>(node.bounds.x));
        identity.add(static_cast<std::uint64_t>(node.bounds.y));
        identity.add(static_cast<std::uint64_t>(node.bounds.width));
        identity.add(static_cast<std::uint64_t>(node.bounds.height));
        identity.add(std::uint64_t{node.mirrored});
        identity.add(std::uint64_t{node.glyphBound});
        identity.add(static_cast<std::uint64_t>(node.page.owner));
        identity.add(static_cast<std::uint64_t>(node.page.child));
        identity.add(spec.requirement);
        identity.add(spec.source);
        identity.add(spec.labelKey);
        identity.add(static_cast<std::uint64_t>(spec.mode));
        identity.add(static_cast<std::uint64_t>(spec.unlock));
        identity.add(std::uint64_t{spec.holdMs});
        return identity.digest();
    }

    [[nodiscard]] static bool covers(const NodeRect& rect, std::int32_t x, std::int32_t y) noexcept {
        return x >= rect.x && y >= rect.y && x - rect.x < rect.width && y - rect.y < rect.height;
    }

    [[nodiscard]] static NodeRect facing(const NodeRect& node, bool mirrored, const NodeRect& part) noexcept {
        return mirrored ? NodeRect{.x = node.x + node.x + node.width - part.x - part.width, .y = part.y, .width = part.width, .height = part.height} : part;
    }

    [[nodiscard]] static const ScreenLockSpec* specOf(const CompiledNode* node) noexcept {
        return node == nullptr ? nullptr : std::get_if<ScreenLockSpec>(&node->payload);
    }

    /// Reads whether the owner is locked, and ends an attempt that no longer stands.
    void sync(const ScreenPackage& owner, const LockBinding& locks, const LockContext& context, std::uint64_t nowMs) noexcept {
        // A role variant offered to a host that states no role, or another one, is refused whole (#550, ADR-085). That is not
        // an engaged lock: it takes every event, as a lock does, but no gesture may begin or go on under it, so it can
        // never yield an unlock request, whatever the lock's own slot says.
        refused_          = roleRefused(owner, locks);
        key_              = locks.localeKey();
        const bool locked = suppressedByLock(owner, locks);
        if (locked) {
            // What is down under the lock, pressed before it engaged or not, stays the lock's until it is released.
            pointerStale_ = pointerStale_ || contacts_ > 0;
            for (std::size_t code = 0; code < keysDown_.size(); ++code) {
                if (keysDown_[code] > 0) {
                    staleKeys_ |= std::uint32_t{1} << code;
                }
            }
        }
        locked_ = locked;
        if (phase_ != LockPhase::Idle) {
            const CompiledNode* const   node = lockNode(owner);
            const ScreenLockSpec* const spec = specOf(node);
            if (!locked || refused_ || context.moving || nowMs < lastMs_ || conditionsOf(context, key_) != conditions_ || spec == nullptr
                || lockOf(owner, *node, *spec) != lock_) {
                abandon(nowMs);
            }
        }
        lastMs_ = nowMs;
    }

    void reset() noexcept {
        phase_    = LockPhase::Idle;
        progress_ = 0;
    }

    /// Ends the attempt and starts the quiet time a following press must wait.
    void abandon(std::uint64_t nowMs) noexcept {
        reset();
        releasedMs_ = nowMs;
        released_   = true;
    }

    /// Whether a new attempt may start now. A press too soon restarts the wait, so that chatter never starts one.
    [[nodiscard]] bool quiet(std::uint64_t nowMs) noexcept {
        if (released_ && nowMs < releasedMs_ + minUnlockContactGapMs) {
            releasedMs_ = nowMs;
            return false;
        }
        return true;
    }

    void begin(const ScreenPackage& owner, const LockContext& context, Source source, std::int32_t x, std::uint64_t nowMs) noexcept {
        const CompiledNode* const   node = lockNode(owner);
        const ScreenLockSpec* const spec = specOf(node);
        if (refused_ || spec == nullptr || context.moving || (owner.id != context.screen && owner.id != context.frame)) {
            return;
        }
        if (spec->unlock == UnlockGesture::SlideToUnlock) {
            if (source != Source::Pointer) {
                return;  // a key has nothing that means a drag
            }
            phase_ = LockPhase::Sliding;
        } else if (spec->unlock == UnlockGesture::HoldToUnlock) {
            phase_ = LockPhase::Holding;
        } else {
            return;
        }
        lock_       = lockOf(owner, *node, *spec);
        holdMs_     = spec->holdMs;
        bounds_     = node->bounds;
        mirrored_   = node->mirrored;
        screen_     = lockScreenKey(owner.id);
        conditions_ = conditionsOf(context, key_);
        source_     = source;
        sinceMs_    = nowMs;
        progress_   = 0;
        grabX_      = x;
        lastX_      = x;
        dragged_    = false;
    }

    /// Follows a slide to `x`, or ends it where the drag left the track or jumped.
    void slide(std::int32_t x, std::int32_t y, std::uint64_t nowMs) noexcept {
        const std::int64_t travel = lockTravel(bounds_);
        const std::int64_t step   = std::int64_t{x} - lastX_;
        // A touch reports its path. A leap across the track is a second contact seen as one that moved.
        if (travel <= 0 || !covers(facing(bounds_, mirrored_, lockControlArea(bounds_)), x, y)
            || (step < 0 ? -step : step) > std::max<std::int64_t>(travel / 2, lockThumbWidth / 2)) {
            abandon(nowMs);
            return;
        }
        const std::int64_t moved = mirrored_ ? std::int64_t{grabX_} - x : std::int64_t{x} - grabX_;
        lastX_                   = x;
        progress_ = static_cast<std::uint32_t>(std::clamp<std::int64_t>(moved, 0, travel) * unlockProgressFull / travel);
    }

    [[nodiscard]] std::optional<UnlockRequest> completed(const ScreenPackage& owner) noexcept {
        const CompiledNode* const   node = lockNode(owner);
        const ScreenLockSpec* const spec = specOf(node);
        reset();
        if (spec == nullptr) {
            return std::nullopt;
        }
        // `sync()` found this declaration to be the one the attempt began under.
        return UnlockRequest{.nodeId      = node->id,
                             .requirement = spec->requirement,
                             .source      = spec->source,
                             .mode        = spec->mode,
                             .gesture     = spec->unlock,
                             .sequence    = 0};
    }

    /// A release by `source`. `onTarget` is whether it landed where the gesture ends.
    [[nodiscard]] std::optional<UnlockRequest> release(const ScreenPackage& owner, Source source, bool onTarget, std::uint64_t nowMs) noexcept {
        std::optional<UnlockRequest> request;
        if (phase_ != LockPhase::Idle && source == source_ && onTarget) {
            const std::uint64_t held = nowMs - sinceMs_;
            const bool          done = phase_ == LockPhase::Ready ? held <= std::uint64_t{holdMs_} + unlockReleaseWindowMs
                                       : phase_ == LockPhase::Sliding
                                           ? progress_ == unlockProgressFull && dragged_ && held >= minUnlockSlideMs
                                           : false;
            if (done) {
                request = completed(owner);
            }
        }
        abandon(nowMs);
        return request;
    }

    [[nodiscard]] LockOutcome pointerEvent(const PointerEvent& event, const ScreenPackage& owner, const LockContext& context, std::uint64_t nowMs) noexcept {
        const std::int32_t x = static_cast<std::int32_t>(event.x);
        const std::int32_t y = static_cast<std::int32_t>(event.y);
        LockOutcome        outcome{.taken = locked_ || pointerStale_};
        switch (event.kind) {
            case PointerKind::Down: {
                if (contacts_ < std::numeric_limits<std::uint32_t>::max()) {
                    ++contacts_;
                }
                // A new press says nothing about the older ones: it never ends what is stale.
                pointerStale_ = pointerStale_ || locked_;
                outcome.taken = pointerStale_;
                if (!locked_) {
                    break;
                }
                if (contacts_ > 1 || phase_ != LockPhase::Idle || keyHeld()) {
                    abandon(nowMs);  // a second contact: neither may unlock
                    break;
                }
                const CompiledNode* const node = lockNode(owner);
                const ScreenLockSpec* const spec = specOf(node);
                if (spec == nullptr || !quiet(nowMs)) {
                    break;
                }
                const NodeRect target = spec->unlock == UnlockGesture::SlideToUnlock ? lockThumb(node->bounds, 0) : lockControlArea(node->bounds);
                if (covers(facing(node->bounds, node->mirrored, target), x, y)) {
                    begin(owner, context, Source::Pointer, x, nowMs);
                }
                break;
            }
            case PointerKind::Move:
                if (phase_ != LockPhase::Idle && source_ == Source::Pointer) {
                    if (phase_ == LockPhase::Sliding) {
                        slide(x, y, nowMs);
                        dragged_ = true;
                    } else if (!covers(facing(bounds_, mirrored_, lockControlArea(bounds_)), x, y)) {
                        abandon(nowMs);
                    }
                }
                break;
            case PointerKind::Up: {
                if (contacts_ > 0) {
                    --contacts_;
                } else if (lockNode(owner) != nullptr) {
                    outcome.taken = true;  // the release of a press that was never seen, or was forgotten
                }
                if (phase_ == LockPhase::Sliding && source_ == Source::Pointer) {
                    slide(x, y, nowMs);
                }
                const bool onTarget = contacts_ == 0 && phase_ != LockPhase::Idle
                                      && covers(facing(bounds_, mirrored_, lockControlArea(bounds_)), x, y);
                if (phase_ != LockPhase::Idle && source_ == Source::Pointer) {
                    outcome.unlock = release(owner, Source::Pointer, onTarget, nowMs);
                } else {
                    abandon(nowMs);
                }
                if (contacts_ == 0) {
                    pointerStale_ = false;
                }
                break;
            }
            case PointerKind::Cancel:
                contacts_     = 0;
                pointerStale_ = false;
                outcome.taken = locked_;  // a cancel ends presses and starts none: an open screen's host must see it
                abandon(nowMs);
                break;
            case PointerKind::Unspecified:
                abandon(nowMs);
                break;
        }
        return outcome;
    }

    /// Whether a key of any code is down, but for one press of `own`: something is held that is not the gesture.
    [[nodiscard]] bool keyHeld(KeyCode own = KeyCode::Unspecified) const noexcept {
        for (std::size_t code = 0; code < keysDown_.size(); ++code) {
            const bool mine = own != KeyCode::Unspecified && code == static_cast<std::size_t>(own);
            if (keysDown_[code] > (mine ? 1U : 0U)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] LockOutcome keyEvent(const KeyEvent& event, const ScreenPackage& owner, const LockContext& context, std::uint64_t nowMs) noexcept {
        const std::size_t   given  = static_cast<std::size_t>(event.key);
        const std::size_t   code   = given < keysDown_.size() ? given : 0;
        const std::uint32_t bit    = std::uint32_t{1} << code;
        const bool          commit = event.key == KeyCode::Commit;
        std::uint32_t&      down   = keysDown_[code];
        const bool          unseen = down == 0 && lockNode(owner) != nullptr;  // for a repeat or a release
        LockOutcome         outcome{.taken = locked_ || (staleKeys_ & bit) != 0};

        if (event.kind == KeyKind::Down && event.repeat) {
            outcome.taken = outcome.taken || unseen;
            // Only the repeat of the key that is holding the lock leaves an attempt standing: a commit key repeating
            // under a pointer's gesture is another key, whether or not its press was seen.
            const bool holding = commit && phase_ != LockPhase::Idle && source_ == Source::Key;
            if (locked_ && !holding) {
                abandon(nowMs);
            }
        } else if (event.kind == KeyKind::Down) {
            if (down < std::numeric_limits<std::uint32_t>::max()) {
                ++down;
            }
            if (!locked_) {
                return outcome;  // still taken if another key of this code is stale
            }
            staleKeys_ |= bit;
            if (!commit || keyHeld(KeyCode::Commit) || contacts_ > 0 || phase_ != LockPhase::Idle || event.modified) {
                abandon(nowMs);
            } else if (quiet(nowMs)) {
                begin(owner, context, Source::Key, 0, nowMs);
            }
        } else if (event.kind == KeyKind::Up) {
            outcome.taken = outcome.taken || unseen;
            if (down > 0) {
                --down;
            }
            if (commit && phase_ != LockPhase::Idle && source_ == Source::Key) {
                outcome.unlock = release(owner, Source::Key, !event.modified, nowMs);
            } else if (locked_) {
                abandon(nowMs);
            }
            if (down == 0) {
                staleKeys_ &= ~bit;
            }
        } else if (locked_) {
            abandon(nowMs);
        }
        return outcome;
    }

    LockPhase     phase_{LockPhase::Idle};
    Source        source_{Source::Pointer};
    bool          locked_{false};
    bool          refused_{false};  ///< the role the host states is not the package's: taken, never a gesture (#550)
    bool          mirrored_{false};
    bool          dragged_{false};
    bool          pointerStale_{false};  ///< a contact that was down under the lock may still be down
    bool          released_{false};
    std::uint32_t contacts_{0};
    std::array<std::uint32_t, 32> keysDown_{};  ///< keys down, by `KeyCode`
    std::uint32_t staleKeys_{0};                ///< one bit per `KeyCode` that was down under the lock
    std::uint32_t holdMs_{0};
    mdux::evidence::Digest lock_{};
    mdux::evidence::Digest conditions_{};
    LocaleKey              key_{};  ///< the locale the last call stated (#557)
    NodeRect      bounds_{};
    std::size_t   screen_{0};
    std::int32_t  grabX_{0};
    std::int32_t  lastX_{0};
    std::uint32_t progress_{0};
    std::uint64_t sinceMs_{0};
    std::uint64_t lastMs_{0};
    std::uint64_t releasedMs_{0};
};

}  // namespace mdux::medui
