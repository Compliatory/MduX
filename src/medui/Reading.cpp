// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-05
//
// MduX — mdux.medui.reading
// Role: Implementation of the governed reading expansion.
// Zone: governed | Alloc: none | Throws: never
// LLM: Read Reading.cppm and tests/medui/ReadingTests.cpp. Clock slot letters and the numeric '#' slot are separate
//      alphabets; merging them lets a literal unit letter turn into a digit.

module;

module mdux.medui.reading;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.text.draw;
import mdux.text.schema;

namespace mdux::medui {

namespace {

/// The code points one concrete reading draws, one per pattern position.
///
/// Fixed capacity, so the whole expansion is a walk over caller-free storage. `maxPatternLength`
/// is the bound ADR-010 decision 4's amendment names, and this array is where it is spent.
struct RenderedPattern {
    std::array<char32_t, maxPatternLength> points{};
    std::size_t                            count{0};
};

/// The digits of `value`, most significant first, zero-padded to `slots`.
///
/// `ValueTooLarge` rather than a truncation, for the reason Reading.cppm gives at length: a reading
/// that dropped its most significant digit would be a smaller, entirely plausible number in a box
/// whose unit says what it means.
[[nodiscard]] mdux::core::Result<std::array<std::uint8_t, maxDigitsPerField>, ReadingError> digitsOf(std::int64_t value, std::size_t slots) noexcept {
    std::array<std::uint8_t, maxDigitsPerField> digits{};
    if (value < 0) {
        return mdux::core::err(ReadingError::ValueNegative);
    }
    if (slots == 0) {
        return mdux::core::err(ReadingError::NoDigitSlots);
    }
    if (slots > digits.size()) {
        return mdux::core::err(ReadingError::ValueTooLarge);
    }

    std::int64_t remaining = value;
    for (std::size_t position = slots; position > 0; --position) {
        digits[position - 1] = static_cast<std::uint8_t>(remaining % 10);
        remaining           /= 10;
    }
    if (remaining != 0) {
        // What is left after filling every slot is the part that would have been dropped.
        return mdux::core::err(ReadingError::ValueTooLarge);
    }
    return digits;
}

/// A pattern's own structural limits, checked once before either caller walks it.
[[nodiscard]] mdux::core::ResultVoid<ReadingError> checkPattern(std::string_view pattern) noexcept {
    if (pattern.empty()) {
        return mdux::core::err(ReadingError::PatternEmpty);
    }
    if (pattern.size() > maxPatternLength) {
        return mdux::core::err(ReadingError::PatternTooLong);
    }
    return {};
}

/// The next code point of a UTF-8 pattern, advancing `at`. A unit symbol may be outside ASCII (`µ`, `°`);
/// anything past the basic plane, or malformed, is no character the font package holds and returns U+0000.
[[nodiscard]] char32_t nextCodePoint(std::string_view text, std::size_t& at) noexcept {
    const auto byte = [&text](std::size_t index) noexcept {
        return static_cast<char32_t>(static_cast<unsigned char>(text[index]));
    };
    const char32_t    lead   = byte(at);
    const std::size_t length = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : 0;
    if (length == 0 || at + length > text.size()) {
        at = text.size();
        return 0;
    }
    char32_t point = length == 1 ? lead : lead & (length == 2 ? 0x1FU : 0x0FU);
    for (std::size_t index = 1; index < length; ++index) {
        if ((byte(at + index) & 0xC0) != 0x80) {
            at = text.size();
            return 0;
        }
        point = (point << 6) | (byte(at + index) & 0x3F);
    }
    at += length;
    return point;
}

/**
 * @brief The concrete code points a pattern draws, with `digits` filling its slots in order.
 *
 * Literals pass through as themselves. The caller has already proved `digits` holds one entry per
 * slot, so this cannot run off the end of it.
 */
[[nodiscard]] RenderedPattern
render(std::string_view pattern, PatternKind kind, std::span<const std::uint8_t> digits, const mdux::text::NumberFormat& format) noexcept {
    const PatternPositions positions = patternPositions(pattern, kind, format);
    RenderedPattern rendered;
    std::size_t     nextDigit = 0;
    for (std::size_t index = 0; index < positions.count; ++index) {
        if (positions.slot[index] && nextDigit < digits.size()) {
            rendered.points[rendered.count] = format.zeroDigit + static_cast<char32_t>(digits[nextDigit]);
            ++nextDigit;
        } else {
            rendered.points[rendered.count] = positions.points[index];
        }
        ++rendered.count;
    }
    return rendered;
}

/// The ink box one rendered pattern occupies, in the reading's own coordinates.
///
/// The same quantity `measureInk()` takes for a baked run in `Screen.cpp`, computed for glyphs this
/// module places rather than for records a baker positioned - so the placement rule and the
/// measurement that justifies it stay one walk apart rather than one module apart.
struct InkBox {
    bool         inked{false};
    std::int64_t left{0};
    std::int64_t top{0};
    std::int64_t right{0};
    std::int64_t bottom{0};
};

/**
 * @brief Walks a rendered pattern, calling `visit` with each glyph and its pen position in pixels.
 *
 * The one pen in this module. `measurePattern()` does not use it - an envelope needs two pens at
 * once - but both concrete walks below do, so a placement and the overflow re-check that follows it
 * cannot disagree about where a glyph went.
 */
template <typename Visit>
[[nodiscard]] mdux::core::ResultVoid<ReadingError> walk(const mdux::font::FontPackage& font, const RenderedPattern& rendered, Visit&& visit) noexcept {
    std::int64_t pen = 0;
    for (std::size_t index = 0; index < rendered.count; ++index) {
        const mdux::font::GlyphRecord* glyph = font.find(rendered.points[index]);
        if (glyph == nullptr) {
            // No fallback: ADR-010 leaves the runtime none, and a substitute character in a reading
            // is a reading nobody wrote.
            return mdux::core::err(ReadingError::GlyphNotInPackage);
        }

        visit(*glyph, toPixels(pen, font));

        if (index + 1 < rendered.count) {
            pen += static_cast<std::int64_t>(glyph->advanceWidth) + font.kerningFor(rendered.points[index], rendered.points[index + 1]);
            if (pen < 0) {
                // Kerning is signed, so a package could in principle walk the pen behind the
                // reading's origin. Refused rather than clamped: a glyph left of where the node
                // begins is a glyph in the neighbour's box.
                return mdux::core::err(ReadingError::PenMovedBackwards);
            }
        }
    }
    return {};
}

/// The ink box of a rendered pattern, without recording anything.
[[nodiscard]] mdux::core::Result<InkBox, ReadingError> inkOf(const mdux::font::FontPackage& font, const RenderedPattern& rendered) noexcept {
    InkBox box;
    if (const auto walked = walk(font,
                                 rendered,
                                 [&box](const mdux::font::GlyphRecord& glyph, std::int64_t penX) {
                                     if (glyph.isBlank()) {
                                         return;
                                     }
                                     const std::int64_t left   = penX + glyph.bitmapOriginX;
                                     const std::int64_t right  = left + glyph.width;
                                     const std::int64_t top    = -static_cast<std::int64_t>(glyph.bitmapOriginY);
                                     const std::int64_t bottom = top + glyph.height;
                                     if (!box.inked) {
                                         box = InkBox{.inked = true, .left = left, .top = top, .right = right, .bottom = bottom};
                                         return;
                                     }
                                     box.left   = std::min(box.left, left);
                                     box.top    = std::min(box.top, top);
                                     box.right  = std::max(box.right, right);
                                     box.bottom = std::max(box.bottom, bottom);
                                 });
        !walked.has_value()) {
        return mdux::core::err(walked.error());
    }
    return box;
}

/**
 * @brief Records one rendered pattern into `list`, with its ink box at `node`'s top-left corner.
 *
 * Two walks rather than one, and the cost is deliberate. The first measures where the ink starts so
 * the placement can put that corner on the node's corner - the rule `mdux.medui.screen` fixes for a
 * `Label`, applied here for the same reason: it is the box the build-time measurement proved fits.
 * The second records. Both are bounded by `maxPatternLength`, so the doubling is a constant factor
 * on a constant.
 */
[[nodiscard]] mdux::core::ResultVoid<ReadingError> recordRendered(mdux::draw::DrawList&          list,
                                                                  const mdux::font::FontPackage& font,
                                                                  const mdux::core::Rect&        node,
                                                                  const RenderedPattern&         rendered,
                                                                  mdux::core::ColorRgba8         color,
                                                                  mdux::text::draw::SheetWindow  window) noexcept {
    const auto ink = inkOf(font, rendered);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error());
    }
    if (!ink->inked) {
        // A pattern that paints nothing - all spaces. Measured, found to have no ink, and recorded
        // as nothing, which is a different outcome from a refusal and is not one.
        return {};
    }

    const mdux::draw::DrawList::Marker start  = list.mark();
    const auto                         refuse = [&list, &start](ReadingError error) {
        // Cannot fail for a marker taken from this list moments ago; discarded rather than checked
        // because there is no second recovery to attempt.
        static_cast<void>(list.rollback(start));
        return mdux::core::err(error);
    };

    const auto originX   = static_cast<mdux::core::Px>(node.x - ink->left);
    const auto baselineY = static_cast<mdux::core::Px>(node.y - ink->top);

    bool       listRefused = false;
    const auto walked      = walk(font, rendered, [&](const mdux::font::GlyphRecord& glyph, std::int64_t penX) {
        if (listRefused) {
            return;
        }
        if (const auto added = mdux::text::draw::addGlyphRect(list, font, glyph, originX + static_cast<mdux::core::Px>(penX), baselineY, color, window);
            !added.has_value()) {
            listRefused = true;
        }
    });
    if (!walked.has_value()) {
        return refuse(walked.error());
    }
    if (listRefused) {
        return refuse(ReadingError::ListRejected);
    }
    return {};
}

}  // namespace

std::string_view describe(ReadingError error) noexcept {
    switch (error) {
        case ReadingError::PatternEmpty:
            return "the reading's pattern has no characters";
        case ReadingError::PatternTooLong:
            return "the reading's pattern is longer than this runtime will draw";
        case ReadingError::GlyphNotInPackage:
            return "the pattern needs a character the font package cannot draw";
        case ReadingError::PenMovedBackwards:
            return "kerning would move the pen left of the reading's origin";
        case ReadingError::ValueTooLarge:
            return "the value has more digits than the pattern's slots can hold";
        case ReadingError::ValueNegative:
            return "the value is negative, and no pattern here renders a sign";
        case ReadingError::NoDigitSlots:
            return "a value was offered to a pattern with no digit slot to put it in";
        case ReadingError::FieldOutOfRange:
            return "a clock field is outside its range, or the date does not exist";
        case ReadingError::ListRejected:
            return "the draw list refused a rectangle - budget, or a degenerate extent";
    }
    // Named rather than defaulted so that adding an enumerator without a case here is a warning at
    // this switch instead of a blank string later.
    return "unknown reading error";
}

std::size_t countSlots(std::string_view pattern, PatternKind kind) noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(pattern, [kind](char character) {
        return isDigitSlot(character, kind);
    }));
}

PatternPositions patternPositions(std::string_view pattern, PatternKind kind, const mdux::text::NumberFormat& format) noexcept {
    PatternPositions positions;
    for (std::size_t at = 0; at < pattern.size() && positions.count < maxPatternLength;) {
        const char32_t point            = nextCodePoint(pattern, at);
        positions.points[positions.count] = point;
        positions.slot[positions.count]   = point < 0x80 && isDigitSlot(static_cast<char>(point), kind);
        ++positions.count;
    }
    if (kind != PatternKind::Numeric) {
        return positions;
    }
    for (std::size_t index = 0; index < positions.count; ++index) {
        const bool before = index > 0 && positions.slot[index - 1];
        const bool after  = index + 1 < positions.count && positions.slot[index + 1];
        char32_t&  point  = positions.points[index];
        if (point == U'.' && before && after) {
            point = format.decimal;
        } else if (point == U',' && before && after) {
            point = format.group;
        } else if (point == U'-' && after) {
            point = format.minus;
        }
    }
    return positions;
}

mdux::core::Result<PatternExtent, ReadingError>
measurePattern(const mdux::font::FontPackage& font, std::string_view pattern, PatternKind kind, const mdux::text::NumberFormat& format) noexcept {
    if (const auto checked = checkPattern(pattern); !checked.has_value()) {
        return mdux::core::err(checked.error());
    }

    // Two pens, not one. The envelope has to hold every reading the pattern can produce, and digit
    // advances need not be equal - so the leftmost a glyph can start and the rightmost it can end
    // are reached by different readings, and a single pen would describe neither.
    std::int64_t  penMin{0};
    std::int64_t  penMax{0};
    PatternExtent extent;
    std::int64_t  left{0};
    std::int64_t  top{0};
    std::int64_t  right{0};
    std::int64_t  bottom{0};

    const PatternPositions positions = patternPositions(pattern, kind, format);
    const auto      at        = [&positions, &format](std::size_t index) noexcept {
        PatternSlot slot;
        if (positions.slot[index]) {
            return slotAt('#', PatternKind::Numeric, format.zeroDigit);
        }
        slot.points[0] = positions.points[index];
        slot.count     = 1;
        return slot;
    };

    for (std::size_t index = 0; index < positions.count; ++index) {
        const PatternSlot slot = at(index);
        std::int64_t      minAdvance{std::numeric_limits<std::int64_t>::max()};
        std::int64_t      maxAdvance{0};

        for (std::size_t candidate = 0; candidate < slot.count; ++candidate) {
            const mdux::font::GlyphRecord* glyph = font.find(slot.points[candidate]);
            if (glyph == nullptr) {
                return mdux::core::err(ReadingError::GlyphNotInPackage);
            }
            minAdvance = std::min(minAdvance, static_cast<std::int64_t>(glyph->advanceWidth));
            maxAdvance = std::max(maxAdvance, static_cast<std::int64_t>(glyph->advanceWidth));
            if (glyph->isBlank()) {
                continue;
            }

            const std::int64_t glyphLeft   = toPixels(penMin, font) + glyph->bitmapOriginX;
            const std::int64_t glyphRight  = toPixels(penMax, font) + glyph->bitmapOriginX + glyph->width;
            const std::int64_t glyphTop    = -static_cast<std::int64_t>(glyph->bitmapOriginY);
            const std::int64_t glyphBottom = glyphTop + glyph->height;
            if (!extent.inked) {
                extent.inked = true;
                left         = glyphLeft;
                right        = glyphRight;
                top          = glyphTop;
                bottom       = glyphBottom;
                continue;
            }
            left   = std::min(left, glyphLeft);
            right  = std::max(right, glyphRight);
            top    = std::min(top, glyphTop);
            bottom = std::max(bottom, glyphBottom);
        }

        if (index + 1 < positions.count) {
            const PatternSlot next = at(index + 1);
            std::int64_t      minKerning{std::numeric_limits<std::int64_t>::max()};
            std::int64_t      maxKerning{std::numeric_limits<std::int64_t>::min()};
            for (std::size_t current = 0; current < slot.count; ++current) {
                for (std::size_t following = 0; following < next.count; ++following) {
                    const std::int64_t adjustment = font.kerningFor(slot.points[current], next.points[following]);
                    minKerning                    = std::min(minKerning, adjustment);
                    maxKerning                    = std::max(maxKerning, adjustment);
                }
            }
            penMin += minAdvance + minKerning;
            penMax += maxAdvance + maxKerning;
            if (penMin < 0) {
                return mdux::core::err(ReadingError::PenMovedBackwards);
            }
        }
    }

    if (extent.inked) {
        extent.width  = right - left;
        extent.height = bottom - top;
        extent.left   = left;
        extent.top    = top;
    }
    return extent;
}

mdux::core::ResultVoid<ReadingError> recordNumeric(mdux::draw::DrawList&          list,
                                                   const mdux::font::FontPackage& font,
                                                   const mdux::core::Rect&        node,
                                                   std::string_view               pattern,
                                                   std::int64_t                   value,
                                                   mdux::core::ColorRgba8          color,
                                                   mdux::text::draw::SheetWindow   window,
                                                   const mdux::text::NumberFormat& format) noexcept {
    if (const auto checked = checkPattern(pattern); !checked.has_value()) {
        return mdux::core::err(checked.error());
    }

    const std::size_t slots  = countSlots(pattern, PatternKind::Numeric);
    const auto        digits = digitsOf(value, slots);
    if (!digits.has_value()) {
        return mdux::core::err(digits.error());
    }

    const RenderedPattern rendered = render(pattern, PatternKind::Numeric, std::span{*digits}.first(slots), format);
    return recordRendered(list, font, node, rendered, color, window);
}

namespace {

/// The scalars `format` shows for `now`, one per pattern position: the one walk a clock is drawn and read back from.
[[nodiscard]] mdux::core::Result<RenderedPattern, ReadingError> clockPattern(ClockFormat format, const CivilTime& now, const mdux::text::NumberFormat& numbers) noexcept {
    const std::string_view pattern = rendering(format);
    if (const auto checked = checkPattern(pattern); !checked.has_value()) {
        return mdux::core::err(checked.error());
    }

    // Written out per format rather than derived from the slot letters. `YYYY-MM-DD HH:MM:SS` uses
    // `M` for both the month and the minute, so a letter-driven rule would have to break that tie
    // by position - a fragile inference from a string, when the set of strings is closed and has
    // two members and the contract fixes both. See Reading.cppm.
    std::array<std::uint8_t, maxPatternLength> digits{};
    std::size_t                                count = 0;

    // Whether `value` is drawable in exactly `width` slots. Checked before anything is pushed,
    // because `push()` below takes the low `width` digits and cannot tell a value that fits from one
    // that was truncated to fit. The field types do not do this for us: month, day, hour, minute and
    // second are `std::uint8_t`, which holds 0-255, so an hour of 123 has always been representable
    // and used to draw as `23` - a plausible different time, which is the one output this module
    // exists to refuse.
    const auto fits = [](std::int64_t value, std::size_t width) noexcept {
        if (value < 0) {
            return false;
        }
        std::int64_t limit = 1;
        for (std::size_t decade = 0; decade < width; ++decade) {
            limit *= 10;
        }
        return value < limit;
    };

    // Only the fields this format actually renders. A `TimeSeconds` clock draws no year, so a host
    // that leaves `year` at some out-of-range value must still get its clock - which is why this is
    // per-format rather than one check over the whole struct.
    const bool drawable = format == ClockFormat::TimeSeconds
                              ? fits(now.hour, 2) && fits(now.minute, 2) && fits(now.second, 2)
                              : fits(now.year, 4) && fits(now.month, 2) && fits(now.day, 2) && fits(now.hour, 2) && fits(now.minute, 2) && fits(now.second, 2);
    if (format != ClockFormat::Unspecified && !drawable) {
        return mdux::core::err(ReadingError::ValueTooLarge);
    }

    // Fitting the slots is not being a time: 99 fits two slots and `99:00:00` reads as one. So the
    // fields the format draws are held to the ranges `CivilTime` documents, and a drawn date to one
    // that exists. Checked after the digit count so that an overflowing field keeps the error it
    // has always had.
    const auto timeInRange = [&now]() noexcept {
        return now.hour <= 23 && now.minute <= 59 && now.second <= 59;
    };
    const auto dateExists = [&now]() noexcept {
        constexpr std::array<std::uint8_t, 12> monthLengths{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if (now.month < 1 || now.month > 12 || now.day < 1) {
            return false;
        }
        const bool         leap   = (now.year % 4 == 0 && now.year % 100 != 0) || now.year % 400 == 0;
        const std::uint8_t length = (now.month == 2 && leap) ? std::uint8_t{29} : monthLengths[now.month - 1U];
        return now.day <= length;
    };
    const bool valid = format == ClockFormat::TimeSeconds ? timeInRange() : (timeInRange() && dateExists());
    if (format != ClockFormat::Unspecified && !valid) {
        return mdux::core::err(ReadingError::FieldOutOfRange);
    }

    const auto push = [&digits, &count](std::int64_t value, std::size_t width) noexcept {
        for (std::size_t position = width; position > 0; --position) {
            std::int64_t scaled = value;
            for (std::size_t drop = 1; drop < position; ++drop) {
                scaled /= 10;
            }
            digits[count] = static_cast<std::uint8_t>(scaled % 10);
            ++count;
        }
    };

    switch (format) {
        case ClockFormat::TimeSeconds:
            push(now.hour, 2);
            push(now.minute, 2);
            push(now.second, 2);
            break;
        case ClockFormat::DateTimeSeconds:
            push(now.year, 4);
            push(now.month, 2);
            push(now.day, 2);
            push(now.hour, 2);
            push(now.minute, 2);
            push(now.second, 2);
            break;
        case ClockFormat::Time12:
        case ClockFormat::DateNumeric:
        case ClockFormat::DateAbbreviated:
        case ClockFormat::DateFull:
            // Laid out per locale: the screen runtime draws these from the text package (#496).
        case ClockFormat::Unspecified:
            // `validatePayload()` refuses this at compile time and a screen built by hand at run
            // time never met that `static_assert`. `rendering()` returns nothing for it, so the
            // pattern check above has already refused; this case exists so that adding an
            // enumerator is a warning here rather than a clock that draws a previous format's shape.
            return mdux::core::err(ReadingError::PatternEmpty);
    }

    return render(pattern, PatternKind::Clock, std::span{digits}.first(count), numbers);
}

}  // namespace

mdux::core::ResultVoid<ReadingError> recordClock(mdux::draw::DrawList&          list,
                                                 const mdux::font::FontPackage& font,
                                                 const mdux::core::Rect&        node,
                                                 ClockFormat                    format,
                                                 const CivilTime&               now,
                                                 mdux::core::ColorRgba8          color,
                                                 mdux::text::draw::SheetWindow   window,
                                                 const mdux::text::NumberFormat& numbers) noexcept {
    const auto rendered = clockPattern(format, now, numbers);
    if (!rendered.has_value()) {
        return mdux::core::err(rendered.error());
    }
    return recordRendered(list, font, node, *rendered, color, window);
}

mdux::core::Result<std::size_t, ReadingError>
clockScalars(ClockFormat format, const CivilTime& now, std::span<char32_t> out, const mdux::text::NumberFormat& numbers) noexcept {
    const auto rendered = clockPattern(format, now, numbers);
    if (!rendered.has_value()) {
        return mdux::core::err(rendered.error());
    }
    if (out.size() < rendered->count) {
        return mdux::core::err(ReadingError::PatternTooLong);
    }
    for (std::size_t index = 0; index < rendered->count; ++index) {
        out[index] = rendered->points[index];
    }
    return rendered->count;
}

mdux::core::ResultVoid<ReadingError> recordDuration(mdux::draw::DrawList&           list,
                                                    const mdux::font::FontPackage&  font,
                                                    const mdux::core::Rect&         node,
                                                    DurationFormat                  format,
                                                    std::int64_t                    seconds,
                                                    mdux::core::ColorRgba8          color,
                                                    mdux::text::draw::SheetWindow   window,
                                                    const mdux::text::NumberFormat& numbers) noexcept {
    const std::string_view pattern = rendering(format);
    if (const auto checked = checkPattern(pattern); !checked.has_value()) {
        return mdux::core::err(checked.error());
    }
    if (seconds < 0) {
        return mdux::core::err(ReadingError::ValueNegative);
    }
    if (seconds > maxDurationSeconds(format)) {
        return mdux::core::err(ReadingError::ValueTooLarge);
    }

    const bool                      hours = format == DurationFormat::HoursMinutesSeconds;
    const std::array<std::int64_t, 3> fields{seconds / 3600, hours ? (seconds / 60) % 60 : seconds / 60, seconds % 60};
    std::array<std::uint8_t, maxPatternLength> digits{};
    std::size_t                                count = 0;
    for (std::size_t field = hours ? 0U : 1U; field < fields.size(); ++field) {
        digits[count++] = static_cast<std::uint8_t>(fields[field] / 10);
        digits[count++] = static_cast<std::uint8_t>(fields[field] % 10);
    }

    const RenderedPattern rendered = render(pattern, PatternKind::Clock, std::span{digits}.first(count), numbers);
    return recordRendered(list, font, node, rendered, color, window);
}

mdux::core::Result<std::int64_t, ReadingError>
slotAdvance(const mdux::font::FontPackage& font, std::string_view pattern, const mdux::text::NumberFormat& format) noexcept {
    if (const auto checked = checkPattern(pattern); !checked.has_value()) {
        return mdux::core::err(checked.error());
    }
    const PatternPositions positions = patternPositions(pattern, PatternKind::Numeric, format);
    const auto             choices   = [&positions](std::size_t index) noexcept {
        return positions.slot[index] ? std::size_t{10} : std::size_t{1};
    };
    const auto pointAt = [&positions, &format](std::size_t index, std::size_t candidate) noexcept {
        return positions.slot[index] ? format.zeroDigit + static_cast<char32_t>(candidate) : positions.points[index];
    };
    std::int64_t pen{0};
    for (std::size_t index = 0; index < positions.count; ++index) {
        std::int64_t widest{0};
        for (std::size_t candidate = 0; candidate < choices(index); ++candidate) {
            const mdux::font::GlyphRecord* glyph = font.find(pointAt(index, candidate));
            if (glyph == nullptr) {
                return mdux::core::err(ReadingError::GlyphNotInPackage);
            }
            widest = std::max(widest, static_cast<std::int64_t>(glyph->advanceWidth));
        }
        pen += widest;
        // The drawing walk applies kerning, so a pair that pushes apart widens the box. One that pulls
        // together is not subtracted: the box is a bound for every value.
        if (index + 1 < positions.count) {
            std::int64_t apart{0};
            for (std::size_t left = 0; left < choices(index); ++left) {
                for (std::size_t right = 0; right < choices(index + 1); ++right) {
                    apart = std::max(apart, static_cast<std::int64_t>(font.kerningFor(pointAt(index, left), pointAt(index + 1, right))));
                }
            }
            pen += apart;
        }
    }
    return toPixels(pen, font);
}

mdux::core::ResultVoid<ReadingError> recordSlot(mdux::draw::DrawList&           list,
                                                const mdux::font::FontPackage&  font,
                                                mdux::core::Px                  penX,
                                                mdux::core::Px                  baselineY,
                                                std::string_view                pattern,
                                                std::int64_t                    value,
                                                bool                            blankLeading,
                                                mdux::core::ColorRgba8          color,
                                                mdux::text::draw::SheetWindow   window,
                                                const mdux::text::NumberFormat& format) noexcept {
    if (const auto checked = checkPattern(pattern); !checked.has_value()) {
        return mdux::core::err(checked.error());
    }
    const std::size_t slots  = countSlots(pattern, PatternKind::Numeric);
    const auto        digits = digitsOf(value, slots);
    if (!digits.has_value()) {
        return mdux::core::err(digits.error());
    }
    // How many leading slots hold a zero that a count does not write. The last slot is always written.
    std::size_t blank = 0;
    while (blankLeading && blank + 1 < slots && (*digits)[blank] == 0) {
        ++blank;
    }
    const RenderedPattern rendered  = render(pattern, PatternKind::Numeric, std::span{*digits}.first(slots), format);
    const PatternPositions       positions = patternPositions(pattern, PatternKind::Numeric, format);

    const mdux::draw::DrawList::Marker start    = list.mark();
    std::size_t                        position = 0;
    std::size_t                        slot     = 0;
    bool                               refused  = false;
    const auto walked = walk(font, rendered, [&](const mdux::font::GlyphRecord& glyph, std::int64_t offset) {
        const bool skipped = positions.slot[position] && slot < blank;
        slot += positions.slot[position] ? std::size_t{1} : std::size_t{0};
        ++position;
        if (refused || skipped) {
            return;
        }
        refused = !mdux::text::draw::addGlyphRect(list, font, glyph, penX + static_cast<mdux::core::Px>(offset), baselineY, color, window).has_value();
    });
    if (!walked.has_value() || refused) {
        static_cast<void>(list.rollback(start));
        return mdux::core::err(walked.has_value() ? ReadingError::ListRejected : walked.error());
    }
    return {};
}

bool civilTimeValid(const CivilTime& now, bool date, bool time) noexcept {
    if (time && (now.hour > 23 || now.minute > 59 || now.second > 59)) {
        return false;
    }
    if (!date) {
        return true;
    }
    constexpr std::array<std::uint8_t, 12> monthLengths{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (now.year < 1 || now.year > 9999 || now.month < 1 || now.month > 12 || now.day < 1) {
        return false;
    }
    const bool         leap   = (now.year % 4 == 0 && now.year % 100 != 0) || now.year % 400 == 0;
    const std::uint8_t length = (now.month == 2 && leap) ? std::uint8_t{29} : monthLengths[now.month - 1U];
    return now.day <= length;
}

}  // namespace mdux::medui
