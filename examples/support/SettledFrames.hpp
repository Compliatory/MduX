// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// MduX — examples/support
// Role: Names the snapshot each frame of an example host is drawn from, one frame after the other (#643, ADR-094).
// Zone: example | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: Settle after the last change to a value, never before it: the join compares identities and cannot tell when a
//      value was read, so a snapshot settled too early passes with values it does not name.
//
// Shared by `InfusionApp` and by the scenario replays, so that the order of a frame's steps and the numbering of its
// frames are written once. It holds no value and draws nothing: a host stamps its own bindings with `identity()`.
//
// ## Include order
//
// After `import std;` and `import mdux.medui.screen;`, which exports `mdux.medui.snapshot`.

#pragma once

namespace mdux::examples {

/// What a frame's values are stamped with and joined against. Views the `SettledFrames` it came from, until that is
/// settled again, captured or abandoned.
struct FrameIdentity {
    const mdux::medui::SnapshotStamp* snapshot{nullptr};  ///< null when no snapshot is settled
    std::optional<std::uint64_t>      lastFrame{};        ///< the frame captured before this one
};

/// The frames of one host, each settled, recorded from any number of times and then captured.
class SettledFrames {
public:
    /// `host` names every snapshot of this host; only the frame number changes. A name `SnapshotId` refuses settles
    /// nothing, so a screen that requires a snapshot refuses every frame of such a host.
    explicit SettledFrames(std::string_view host) noexcept {
        if (const auto id = mdux::medui::SnapshotId::create(host); id.has_value()) {
            id_ = *id;
        }
    }

    /// Ends the frame's input and update and names what the host now holds as one snapshot: the one for the frame after
    /// the last captured. A frame settled earlier and never captured is given up.
    [[nodiscard]] bool settle() noexcept {
        abandon();
        if (!id_.has_value() || !boundary_.consume() || !boundary_.update()) {
            return false;
        }
        const auto last = boundary_.lastFrame();
        stamp_          = mdux::medui::SnapshotStamp{.id = *id_, .frame = last.has_value() ? *last + 1 : 1};
        return true;
    }

    /// The frame was recorded from the settled snapshot and handed on: it is the last frame now, and the snapshot is
    /// spent. Returns the frame number, or nothing when no settled snapshot was there to capture.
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

    /// The settled snapshot, or no snapshot at all.
    [[nodiscard]] FrameIdentity identity() const noexcept {
        return {.snapshot = stamp_.has_value() ? &*stamp_ : nullptr, .lastFrame = boundary_.lastFrame()};
    }

private:
    std::optional<mdux::medui::SnapshotId>    id_{};
    mdux::medui::FrameBoundary                boundary_{};  ///< the order of the frame's steps
    std::optional<mdux::medui::SnapshotStamp> stamp_{};
};

}  // namespace mdux::examples
