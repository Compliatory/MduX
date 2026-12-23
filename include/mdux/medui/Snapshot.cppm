// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// MduX — mdux.medui.snapshot
// Role: The identity of the values bound for one frame, and the order of a frame's steps (#437).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: Read ADR-094 first. A `SnapshotStamp` is host-supplied and never inferred: nothing here makes one up, defaults one
//      or advances one. `FrameBoundary` only orders steps; what a snapshot must hold is `FrameSnapshot::join()`'s, in
//      `mdux.medui.screen`, because that is where the typed bindings are.

export module mdux.medui.snapshot;

import std;
import mdux.core.result;

export namespace mdux::medui {

/// Why a snapshot, or a step of the frame boundary, was refused.
enum class SnapshotError : std::uint8_t {
    EmptyId,          ///< a snapshot id with no character
    IdTooLong,        ///< a snapshot id longer than `maxSnapshotIdLength`
    IdMalformed,      ///< a snapshot id with a character outside `[A-Za-z0-9._-]`
    Absent,           ///< no snapshot was supplied for the frame
    ForeignBinding,   ///< a binding was made for another screen
    Unstamped,        ///< a binding that holds a required value carries no snapshot identity
    Mixed,            ///< a binding carries the identity of another snapshot, or of another frame of this one
    FrameOutOfOrder,  ///< the frame number does not follow the last one
    MissingSlot,      ///< the screen requires a value that no binding offers
    StepOutOfOrder,   ///< a step of the frame boundary was taken out of its order
};

[[nodiscard]] constexpr std::string_view describe(SnapshotError error) noexcept {
    switch (error) {
        case SnapshotError::EmptyId:
            return "a snapshot id is empty";
        case SnapshotError::IdTooLong:
            return "a snapshot id is longer than a snapshot id may be";
        case SnapshotError::IdMalformed:
            return "a snapshot id holds a character other than a letter, a digit, '.', '_' or '-'";
        case SnapshotError::Absent:
            return "no snapshot was supplied for the frame";
        case SnapshotError::ForeignBinding:
            return "a binding offered with the snapshot was made for another screen";
        case SnapshotError::Unstamped:
            return "a binding that holds a required value carries no snapshot identity";
        case SnapshotError::Mixed:
            return "a binding carries the identity of another snapshot or of another frame";
        case SnapshotError::FrameOutOfOrder:
            return "the snapshot's frame number does not follow the last frame's";
        case SnapshotError::MissingSlot:
            return "the screen requires a value that no binding of the snapshot offers";
        case SnapshotError::StepOutOfOrder:
            return "a step of the frame boundary was taken out of its order";
    }
    return "unknown snapshot error";
}

/// The longest snapshot id, in characters. A token, not a description: a host names a snapshot, it does not label it.
inline constexpr std::size_t maxSnapshotIdLength = 32;

/**
 * @brief The name a host gives one snapshot: a bounded token of letters, digits, `.`, `_` and `-`.
 *
 * Held by value, so a stamp outlives the buffer the host spelled it in. Compared character for character.
 */
class SnapshotId {
public:
    [[nodiscard]] static constexpr mdux::core::Result<SnapshotId, SnapshotError> create(std::string_view text) noexcept {
        if (text.empty()) {
            return mdux::core::err(SnapshotError::EmptyId);
        }
        if (text.size() > maxSnapshotIdLength) {
            return mdux::core::err(SnapshotError::IdTooLong);
        }
        SnapshotId id;
        for (std::size_t index = 0; index < text.size(); ++index) {
            const char c     = text[index];
            const bool token = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
            if (!token) {
                return mdux::core::err(SnapshotError::IdMalformed);
            }
            id.text_[index] = c;
        }
        id.length_ = static_cast<std::uint8_t>(text.size());
        return id;
    }

    [[nodiscard]] constexpr std::string_view view() const noexcept {
        return std::string_view{text_.data(), length_};
    }

    [[nodiscard]] constexpr bool operator==(const SnapshotId& other) const noexcept {
        return view() == other.view();
    }

private:
    constexpr SnapshotId() noexcept = default;

    std::array<char, maxSnapshotIdLength> text_{};
    std::uint8_t                          length_{0};
};

/// The complete identity of a snapshot: its id and the frame it is for. A host that reuses an id for the next frame
/// still makes a different stamp, so a binding left over from the frame before is told apart (ADR-094 decision 2).
struct SnapshotStamp {
    SnapshotId    id;
    std::uint64_t frame{0};

    [[nodiscard]] constexpr bool operator==(const SnapshotStamp&) const noexcept = default;
};

/// The steps of one frame, in the only order they may be taken (ADR-094 decision 5, ADR-018 clause 6).
enum class FrameStep : std::uint8_t { Consume, Update, Bind, Render, Capture };

/**
 * @brief One frame's steps, takeable only in order: consume, update, bind, render, capture.
 *
 * A host calls each as it does the thing, and a step taken out of turn is refused and changes nothing. `bind()` takes
 * the stamp of a snapshot that was joined; a host whose join was refused calls `abandon()` instead, and the frame then
 * ends with nothing rendered and nothing captured. `capture()` gives back the stamp that was bound, so a verifier
 * compares what was captured with what was rendered from. Nothing here reads a clock, and nothing is owned.
 */
class FrameBoundary {
public:
    /// The step that may be taken next.
    [[nodiscard]] constexpr FrameStep next() const noexcept {
        return next_;
    }
    /// The frame number of the last frame that was captured, or nullopt before the first. `join()` takes it.
    [[nodiscard]] constexpr std::optional<std::uint64_t> lastFrame() const noexcept {
        return lastFrame_;
    }

    [[nodiscard]] constexpr mdux::core::ResultVoid<SnapshotError> consume() noexcept {
        return take(FrameStep::Consume, FrameStep::Update);
    }
    [[nodiscard]] constexpr mdux::core::ResultVoid<SnapshotError> update() noexcept {
        return take(FrameStep::Update, FrameStep::Bind);
    }
    [[nodiscard]] constexpr mdux::core::ResultVoid<SnapshotError> bind(const SnapshotStamp& joined) noexcept {
        if (auto taken = take(FrameStep::Bind, FrameStep::Render); !taken) {
            return taken;
        }
        bound_ = joined;
        return {};
    }
    /// The stamp the frame is rendered from.
    [[nodiscard]] constexpr mdux::core::Result<SnapshotStamp, SnapshotError> render() noexcept {
        if (auto taken = take(FrameStep::Render, FrameStep::Capture); !taken) {
            return mdux::core::err(taken.error());
        }
        return *bound_;
    }
    /// The stamp of the frame that was rendered, which is the one captured. Ends the frame.
    [[nodiscard]] constexpr mdux::core::Result<SnapshotStamp, SnapshotError> capture() noexcept {
        if (auto taken = take(FrameStep::Capture, FrameStep::Consume); !taken) {
            return mdux::core::err(taken.error());
        }
        const SnapshotStamp captured = *bound_;
        lastFrame_                   = captured.frame;
        bound_.reset();
        return captured;
    }
    /// Ends a frame whose snapshot was refused, or that the host gives up: nothing is rendered or captured from it, and
    /// the last captured frame stays the last.
    constexpr void abandon() noexcept {
        next_ = FrameStep::Consume;
        bound_.reset();
    }

private:
    [[nodiscard]] constexpr mdux::core::ResultVoid<SnapshotError> take(FrameStep step, FrameStep then) noexcept {
        if (next_ != step) {
            return mdux::core::err(SnapshotError::StepOutOfOrder);
        }
        next_ = then;
        return {};
    }

    FrameStep                     next_{FrameStep::Consume};
    std::optional<SnapshotStamp>  bound_{};
    std::optional<std::uint64_t>  lastFrame_{};
};

}  // namespace mdux::medui
