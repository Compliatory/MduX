// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.sweep
// Role: Governed-zone sweep expansion: a caller-owned ring of timed samples into one quad per column.
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only, no Vulkan, no windowing)
// Compliance: ADR-005 Error handling and exceptions policy (Result-returning, noexcept)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-078 Sweep waveforms
// LLM: Read ADR-078 and tests/medui/SweepTests.cpp first. A sample is placed by the time it states, never by its
//      position in the ring: bridging a hole, or showing a sample older than the sweep, draws old data as new.
//
// `mdux.medui.trace` stretches a ring across a band. This writes one in place: each sample stands in the column
// of its own instant within the sweep, the columns just ahead of the write position are left blank, and what has
// not been sampled since stays blank until the write position passes it again.

module;

export module mdux.medui.sweep;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.medui.schema;

export namespace mdux::medui {

/// One sample and the injected instant it was taken, in microseconds.
struct TimedSample {
    std::uint64_t atUs{0};
    float         value{0.0F};
};

/// A caller-owned ring of timed samples, `SampleRing`'s shape: read oldest first, never copied.
struct TimedRing {
    std::span<const TimedSample> storage{};
    std::size_t                  oldest{0};
    std::size_t                  count{0};
};

/// Where one channel's samples go. `rowsPerUnit` rows are one unit of amplitude above `valueMin`, which stands
/// on the bottom row; the columns and the time they span are the compiled waveform's. `valueMin` and `valueMax`
/// are the rails: a sample beyond either, by however little, is saturated and marked.
struct SweepScale {
    double        valueMin{0.0};
    double        valueMax{0.0};  ///< the value on the top row
    double        rowsPerUnit{0.0};
    std::uint64_t nowUs{0};       ///< the instant being drawn: injected time, or the instant of a freeze
    std::uint64_t periodUs{0};    ///< the stated sample period; samples further apart than 1.5 of it are not joined
};

/// Why a ring was refused. Every one leaves the draw list exactly as it was found.
enum class SweepError : std::uint8_t {
    MalformedRing,     ///< `oldest` or `count` does not describe a position in `storage`
    TooManySamples,    ///< the ring holds more than `maxSweepSamples`
    NonFiniteSample,   ///< a live sample is a NaN or an infinity
    UnorderedSamples,  ///< a live sample is not later than the one before it
    MalformedScale,    ///< a period, range or plot that places nothing
    ListRejected,      ///< `DrawList` refused a rectangle
};

[[nodiscard]] std::string_view describe(SweepError error) noexcept;

/**
 * @brief Records `ring` into `plot`, one rectangle a column at most.
 *
 * @param spec  the compiled waveform: sweep, erase bar and calibration
 * @param plot  the channel's plot, `sweepBand().plot`
 * @param ring  the caller's samples, strictly increasing in time
 * @param scale the instant drawn and the amplitude scale
 * @param color the trace's tint
 *
 * A sample is drawn when it was taken no later than `scale.nowUs`, less than one sweep minus the erase bar ago,
 * and its column is not one of the `eraseBar` columns after the write position. A column holds the whole extent
 * of its samples, so a spike narrower than a column is kept. Samples in different columns are joined only when
 * they are no more than 1.5 periods apart: a hole at least a column wide stays a hole, and one narrower than a
 * column is not resolved. A value past the plot stands on the rail it
 * overshot (ADR-026 AC-05) and the column is thickened there to `sweepSaturationRows`, so that a clipped span
 * does not read as a level one.
 *
 * Allocation-free, `noexcept` and all or nothing.
 */
[[nodiscard]] mdux::core::ResultVoid<SweepError> recordSweep(mdux::draw::DrawList&   list,
                                                             const SweepSpec&        spec,
                                                             const mdux::core::Rect& plot,
                                                             const TimedRing&        ring,
                                                             const SweepScale&       scale,
                                                             mdux::core::ColorRgba8  color) noexcept;

}  // namespace mdux::medui
