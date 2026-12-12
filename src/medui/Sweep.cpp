// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — mdux.medui.sweep
// Role: Implementation of the governed sweep expansion.
// Zone: governed | Alloc: none | Throws: never
// LLM: Read Sweep.cppm then tests/medui/SweepTests.cpp. A column is flushed once, when the walk leaves it; the
//      times are strictly increasing and span under one sweep, so no column is written twice.

module;

module mdux.medui.sweep;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.medui.schema;

namespace mdux::medui {

namespace {

/// One column being gathered: its extent in rows above the bottom row, and the rails it was clipped at.
struct Column {
    std::int32_t at{-1};
    std::int32_t low{0};
    std::int32_t high{0};
    bool         clippedLow{false};
    bool         clippedHigh{false};

    void take(std::int32_t row, bool below, bool above) noexcept {
        low          = std::min(low, row);
        high         = std::max(high, row);
        clippedLow  |= below;
        clippedHigh |= above;
    }
};

struct Level {
    std::int32_t row{0};
    bool         below{false};
    bool         above{false};
};

[[nodiscard]] Level levelOf(float value, const SweepScale& scale, std::int32_t rows) noexcept {
    // Clipping is the value's, not the row's: one less than half a row past a rail rounds onto it, and would read
    // as in range. Compared as floats, which is what a sample is, so one on a rail's own figure is not clipped.
    const bool below = value < static_cast<float>(scale.valueMin);
    const bool over  = value > static_cast<float>(scale.valueMax);
    // In double, and the rails decided before the conversion: a value far past the plot must not reach an
    // integer cast.
    const double above = (static_cast<double>(value) - scale.valueMin) * scale.rowsPerUnit;
    std::int32_t row   = 0;
    if (above >= static_cast<double>(rows) - 1.0) {
        row = rows - 1;
    } else if (above > 0.0) {
        row = static_cast<std::int32_t>(above + 0.5);
    }
    return {.row = row, .below = below, .above = over};
}

}  // namespace

std::string_view describe(SweepError error) noexcept {
    switch (error) {
        case SweepError::MalformedRing:
            return "a ring's oldest index or live count does not describe a position in its storage";
        case SweepError::TooManySamples:
            return "a ring holds more samples than this runtime will expand in one channel";
        case SweepError::NonFiniteSample:
            return "a live sample is not a finite number";
        case SweepError::UnorderedSamples:
            return "a sample is not later than the one before it";
        case SweepError::MalformedScale:
            return "the period, the amplitude scale or the plot places nothing";
        case SweepError::ListRejected:
            return "the draw list refused a rectangle";
    }
    return "unknown sweep error";
}

mdux::core::ResultVoid<SweepError> recordSweep(mdux::draw::DrawList&   list,
                                               const SweepSpec&        spec,
                                               const mdux::core::Rect& plot,
                                               const TimedRing&        ring,
                                               const SweepScale&       scale,
                                               mdux::core::ColorRgba8  color) noexcept {
    const std::int32_t columns = plot.width;
    const std::int32_t rows    = plot.height;
    if (columns < 1 || rows < 1 || scale.periodUs == 0 || spec.sweepMs == 0 || !std::isfinite(scale.valueMin) || !std::isfinite(scale.valueMax)
        || !(scale.valueMax > scale.valueMin) || !std::isfinite(scale.rowsPerUnit) || !(scale.rowsPerUnit > 0.0)) {
        return mdux::core::err(SweepError::MalformedScale);
    }
    if (ring.count > ring.storage.size() || (ring.count > 0 && ring.oldest >= ring.storage.size())) {
        return mdux::core::err(SweepError::MalformedRing);
    }
    if (ring.count > maxSweepSamples) {
        return mdux::core::err(SweepError::TooManySamples);
    }

    // Which sweep a sample was written in decides whether the bar has reached it: one from the sweep before is
    // still on screen only ahead of the write position, and one older than that has been written over.
    const std::uint64_t sweepUs  = std::uint64_t{spec.sweepMs} * 1000U;
    const std::uint64_t nowSweep = scale.nowUs / sweepUs;
    const std::int32_t  head     = sweepColumn(spec, columns, scale.nowUs);
    const auto          erased   = [&](std::int32_t column) noexcept {
        const std::int32_t ahead = (column - head + columns) % columns;
        return ahead >= 1 && ahead <= spec.eraseBar;
    };

    const mdux::draw::DrawList::Marker start  = list.mark();
    const auto                         refuse = [&list, &start](SweepError error) noexcept {
        static_cast<void>(list.rollback(start));
        return mdux::core::err(error);
    };
    const auto flush = [&](const Column& column) noexcept {
        if (column.at < 0 || erased(column.at)) {
            return true;
        }
        std::int32_t low  = column.low;
        std::int32_t high = column.high;
        if (column.clippedLow) {
            high = std::max(high, std::min(rows, sweepSaturationRows) - 1);
        }
        if (column.clippedHigh) {
            low = std::min(low, rows - std::min(rows, sweepSaturationRows));
        }
        const mdux::core::Rect box{.x = plot.x + column.at, .y = plot.y + rows - 1 - high, .width = 1, .height = high - low + 1};
        return list.addSolidRect(box, color).has_value();
    };

    Column        column;
    Level         previous{};
    std::uint64_t previousUs = 0;
    std::uint64_t lastUs     = 0;
    bool          joined     = false;  // whether `previous` was drawn and may be joined to
    for (std::size_t index = 0; index < ring.count; ++index) {
        const TimedSample sample = ring.storage[(ring.oldest + index) % ring.storage.size()];
        if (!std::isfinite(sample.value)) {
            return refuse(SweepError::NonFiniteSample);
        }
        if (index > 0 && sample.atUs <= lastUs) {
            return refuse(SweepError::UnorderedSamples);
        }
        lastUs                      = sample.atUs;
        const std::uint64_t written = sample.atUs / sweepUs;
        if (sample.atUs > scale.nowUs || nowSweep - written > 1U) {
            joined = false;
            continue;
        }
        const std::int32_t at = sweepColumn(spec, columns, sample.atUs);
        if (erased(at) || (written != nowSweep && at <= head)) {
            joined = false;
            continue;
        }
        const Level level = levelOf(sample.value, scale, rows);
        // Joined only within one sweep and without a hole between: 2 * gap <= 3 * period.
        const bool continues = joined && at >= column.at && sample.atUs / sweepUs == previousUs / sweepUs
                               && sample.atUs - previousUs <= scale.periodUs + scale.periodUs / 2U;
        if (at == column.at) {
            // One rectangle a column, whatever the samples in it do: a hole narrower than a column is below what
            // the panel can show, and drawing it would cost a rectangle a sample rather than a rectangle a column.
            column.take(level.row, level.below, level.above);
        } else {
            if (!flush(column)) {
                return refuse(SweepError::ListRejected);
            }
            const std::int32_t from = column.at;
            column                  = {.at = at, .low = level.row, .high = level.row, .clippedLow = level.below, .clippedHigh = level.above};
            if (continues) {
                // Walk the columns between, each spanning from its neighbour's row to its own.
                const std::int32_t span = at - from;
                std::int32_t       last = previous.row;
                for (std::int32_t step = 1; step < span; ++step) {
                    const auto between = static_cast<std::int32_t>(previous.row + static_cast<std::int64_t>(level.row - previous.row) * step / span);
                    Column     fill{.at          = from + step,
                                    .low         = std::min(last, between),
                                    .high        = std::max(last, between),
                                    .clippedLow  = previous.below && level.below,
                                    .clippedHigh = previous.above && level.above};
                    if (!flush(fill)) {
                        return refuse(SweepError::ListRejected);
                    }
                    last = between;
                }
                column.take(last, false, false);
            }
        }
        previous   = level;
        previousUs = sample.atUs;
        joined     = true;
    }
    if (!flush(column)) {
        return refuse(SweepError::ListRejected);
    }
    return {};
}

}  // namespace mdux::medui
