// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.notice
// Role: The bounded queue behind a `Toast`: closed notices, caller-owned storage, expiry from injected time (#536).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-058 Deterministic animation
// Compliance: ADR-074 Transient notices carry no safety information
// LLM: Read ADR-074 first. What is shown is a pure function of the posts and the instant asked about, so a frame
//      never depends on how often the host looked. A full queue drops the newest notice and counts it.

export module mdux.medui.notice;

import std;
import mdux.core.result;
import mdux.medui.schema;

export namespace mdux::medui {

/// Why a queue was not made, or a notice not taken. A full queue is no error: see `NoticePost`.
enum class NoticeError : std::uint8_t {
    UnknownNoticeNode,    ///< the screen has no `Toast` of that id
    MalformedNotice,      ///< the node's compiled bounds are not ones `validate()` admits
    StorageSizeMismatch,  ///< the storage does not hold exactly `queue` entries
    MessageOutOfRange,    ///< an index outside `messages`, refused and never substituted
};

[[nodiscard]] constexpr std::string_view describe(NoticeError error) noexcept {
    switch (error) {
        case NoticeError::UnknownNoticeNode:   return "the screen has no Toast of that id";
        case NoticeError::MalformedNotice:     return "the Toast's queue or duration is outside its bounds";
        case NoticeError::StorageSizeMismatch: return "the queue's storage does not hold exactly the Toast's queue entries";
        case NoticeError::MessageOutOfRange:   return "the notice index is outside the Toast's messages";
    }
    return {};
}

enum class NoticePost : std::uint8_t {
    Queued,         ///< it will be shown, or is being shown
    DroppedNewest,  ///< the queue was full; this notice was discarded and `droppedCount()` advanced
};

/// The notice on screen at one instant.
struct ShownNotice {
    std::uint32_t message{0};    ///< its index in the `Toast`'s `messages`
    std::uint64_t sinceMs{0};    ///< when it began to be shown
    std::uint8_t  opacity{255};  ///< below 255 only during a declared fade
};

/**
 * @brief The notices of one `Toast`, held in storage the host owns (ADR-074).
 *
 * The queue holds at most `queue` notices, the one shown included. Each is shown for `duration`, one after
 * another, the first from the instant it was posted into an empty queue. Nothing reads a clock: `post()` and
 * `shownAt()` are given the time, and the same posts give the same notice at the same instant.
 *
 * A default queue is unbound and shows nothing. A bound one belongs to any screen whose `Toast` of the same id
 * has the same compiled spec, and `render()` refuses it on every other. One queue per storage: a copy shares it.
 */
class NoticeQueue {
public:
    constexpr NoticeQueue() noexcept = default;

    [[nodiscard]] static constexpr mdux::core::Result<NoticeQueue, NoticeError>
    create(const ScreenPackage& screen, std::string_view nodeId, std::span<std::uint32_t> storage) noexcept {
        const CompiledNode* const node = screen.find(nodeId);
        const auto* const         spec = node == nullptr ? nullptr : std::get_if<ToastSpec>(&node->payload);
        if (spec == nullptr) {
            return mdux::core::err(NoticeError::UnknownNoticeNode);
        }
        if (spec->queue == 0 || spec->queue > maxNoticeQueue || !isNoticeDuration(spec->durationMs)) {
            return mdux::core::err(NoticeError::MalformedNotice);
        }
        if (storage.size() != spec->queue) {
            return mdux::core::err(NoticeError::StorageSizeMismatch);
        }
        NoticeQueue queue;
        queue.nodeId_  = node->id;
        queue.spec_    = *spec;
        queue.storage_ = storage;
        return queue;
    }

    /// Offers notice `message` at `nowMs`. Notices that have expired by then free their places first.
    [[nodiscard]] constexpr mdux::core::Result<NoticePost, NoticeError> post(std::uint32_t message, std::uint64_t nowMs) noexcept {
        if (!bound()) {
            return mdux::core::err(NoticeError::UnknownNoticeNode);
        }
        if (message >= spec_.messageKeys.size()) {
            return mdux::core::err(NoticeError::MessageOutOfRange);
        }
        const std::size_t gone = expiredAt(nowMs);
        head_  = (head_ + gone) % storage_.size();
        count_ -= gone;
        sinceMs_ += static_cast<std::uint64_t>(gone) * spec_.durationMs;
        if (count_ >= storage_.size()) {
            if (dropped_ != std::numeric_limits<std::uint32_t>::max()) {
                ++dropped_;
            }
            return NoticePost::DroppedNewest;
        }
        if (count_ == 0) {
            sinceMs_ = nowMs;
        }
        storage_[(head_ + count_) % storage_.size()] = message;
        ++count_;
        return NoticePost::Queued;
    }

    /**
     * @brief The notice shown at `nowMs`, or nothing once the last has expired.
     *
     * A declared fade runs inside the duration, in over its start and out over its end, in steps of
     * `animationStepMs`; reduced motion shows the notice opaque for the whole of it. Time running backwards is
     * the notice's first instant.
     */
    [[nodiscard]] constexpr std::optional<ShownNotice> shownAt(std::uint64_t nowMs, bool reducedMotion = false) const noexcept {
        const std::size_t gone = expiredAt(nowMs);
        if (gone >= count_) {
            return std::nullopt;
        }
        ShownNotice shown{.message = storage_[(head_ + gone) % storage_.size()],
                          .sinceMs = sinceMs_ + static_cast<std::uint64_t>(gone) * spec_.durationMs};
        if (spec_.fade.declared() && !reducedMotion) {
            const std::uint64_t elapsed = nowMs > shown.sinceMs ? (nowMs - shown.sinceMs) / animationStepMs * animationStepMs : 0;
            const std::uint64_t edge    = std::min<std::uint64_t>(elapsed, spec_.durationMs - elapsed);
            if (edge < spec_.fade.durationMs) {
                const auto progress = static_cast<std::uint32_t>(edge * motionUnit / spec_.fade.durationMs);
                shown.opacity       = static_cast<std::uint8_t>(std::uint64_t{eased(spec_.fade.easing, progress)} * 255U / motionUnit);
            }
        }
        return shown;
    }

    /// How many notices are held at `nowMs`, the one shown included.
    [[nodiscard]] constexpr std::size_t sizeAt(std::uint64_t nowMs) const noexcept {
        return count_ - expiredAt(nowMs);
    }

    /// How many notices a full queue has discarded; it saturates.
    [[nodiscard]] constexpr std::uint32_t droppedCount() const noexcept {
        return dropped_;
    }

    /// Discards every notice held. `droppedCount()` keeps its value.
    constexpr void clear() noexcept {
        head_  = 0;
        count_ = 0;
    }

    [[nodiscard]] constexpr bool bound() const noexcept {
        return !storage_.empty();
    }
    [[nodiscard]] constexpr std::string_view nodeId() const noexcept {
        return nodeId_;
    }
    [[nodiscard]] constexpr const ToastSpec& spec() const noexcept {
        return spec_;
    }

    /// Whether `screen` has this queue's `Toast`, with the same compiled spec.
    [[nodiscard]] constexpr bool approvedBy(const ScreenPackage& screen) const noexcept {
        if (!bound()) {
            return true;
        }
        const CompiledNode* const node = screen.find(nodeId_);
        const auto* const         spec = node == nullptr ? nullptr : std::get_if<ToastSpec>(&node->payload);
        return spec != nullptr && *spec == spec_;
    }

private:
    [[nodiscard]] constexpr std::size_t expiredAt(std::uint64_t nowMs) const noexcept {
        if (count_ == 0 || nowMs <= sinceMs_) {
            return 0;
        }
        return static_cast<std::size_t>(std::min<std::uint64_t>((nowMs - sinceMs_) / spec_.durationMs, count_));
    }

    std::span<std::uint32_t> storage_{};
    std::string_view         nodeId_{};
    ToastSpec                spec_{};
    std::uint64_t            sinceMs_{0};
    std::size_t              head_{0};
    std::size_t              count_{0};
    std::uint32_t            dropped_{0};
};

}  // namespace mdux::medui
