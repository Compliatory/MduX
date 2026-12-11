// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — mdux.tools.cff
// Role: Implementation of the host-only `CFF ` and `CFF2` reader: table structure, then the Type 2 charstring interpreter.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-028 Script support, shaping in the baker (D1, D2, D3)
// Compliance: ADR-087 CFF and CFF2 outlines in the baker
// LLM: Every count, size and offset is checked in 64 bits BEFORE it sizes a loop, a span or an allocation, and every step
//      of the interpreter is charged to `maxSteps`, so a hostile subroutine tree ends in a refusal rather than a hang.
//      The flattening is integer only; do not introduce a float, and do not loosen a bound without ADR-087.
//
// The file is in four parts: byte readers and INDEX; DICT and the Top, Font and Private DICTs; the table walk (`parse`);
// the charstring machine (`glyph`). The machine keeps its subroutine frames in a fixed array whose length is the declared
// nesting bound, so nothing here recurses.

module;

module mdux.tools.cff;

import std;
import mdux.core.result;

namespace mdux::tools::cff {

using mdux::core::err;
using mdux::core::Result;

namespace {

using Bytes = std::span<const std::byte>;

/// Reads `width` (1..4) bytes big-endian at `at`, checked in 64 bits against `bytes`.
[[nodiscard]] std::optional<std::uint32_t> readBe(Bytes bytes, std::uint64_t at, unsigned width) noexcept {
    if (at + width > bytes.size()) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i) {
        value = (value << 8) | std::to_integer<std::uint32_t>(bytes[static_cast<std::size_t>(at) + i]);
    }
    return value;
}

// ---------------------------------------------------------------------------------------------------------------------
// INDEX
// ---------------------------------------------------------------------------------------------------------------------

struct ParsedIndex {
    Index         index{};
    std::uint64_t end{0};
};

/// Parses the INDEX at `at`. The count is bounded before the offset array's size is computed, the array and the data are
/// held to the table's length before any offset is read, and every offset is checked once here, so `Index::entry()` has
/// nothing left to trust.
[[nodiscard]] Result<ParsedIndex, CffError> parseIndex(Bytes table, std::uint64_t at, Flavour flavour) noexcept {
    const unsigned countWidth = flavour == Flavour::Cff2 ? 4u : 2u;
    const auto     count      = readBe(table, at, countWidth);
    if (!count) {
        return err(CffError::IndexTruncated);
    }
    if (*count > maxIndexCount) {
        return err(CffError::IndexTooLarge);
    }
    if (*count == 0) {
        return ParsedIndex{.index = {}, .end = at + countWidth};
    }
    const auto offSize = readBe(table, at + countWidth, 1);
    if (!offSize) {
        return err(CffError::IndexTruncated);
    }
    if (*offSize < 1 || *offSize > 4) {
        return err(CffError::BadOffsetSize);
    }
    const std::uint64_t offsetsAt  = at + countWidth + 1;
    const std::uint64_t offsetsLen = (static_cast<std::uint64_t>(*count) + 1) * *offSize;
    if (offsetsAt + offsetsLen > table.size()) {
        return err(CffError::IndexTruncated);
    }
    const Bytes   offsets = table.subspan(static_cast<std::size_t>(offsetsAt), static_cast<std::size_t>(offsetsLen));
    std::uint32_t previous = 0;
    for (std::uint32_t i = 0; i <= *count; ++i) {
        const auto value = readBe(offsets, static_cast<std::uint64_t>(i) * *offSize, *offSize);
        if (!value) {
            return err(CffError::IndexTruncated);
        }
        if ((i == 0 && *value != 1) || *value < previous) {
            return err(CffError::IndexOffsetsInvalid);
        }
        previous = *value;
    }
    const std::uint64_t dataAt  = offsetsAt + offsetsLen;
    const std::uint64_t dataLen = previous - 1u;
    if (dataAt + dataLen > table.size()) {
        return err(CffError::IndexTruncated);
    }
    ParsedIndex parsed;
    parsed.index.offsets = offsets;
    parsed.index.data    = table.subspan(static_cast<std::size_t>(dataAt), static_cast<std::size_t>(dataLen));
    parsed.index.count   = *count;
    parsed.index.offSize = static_cast<std::uint8_t>(*offSize);
    parsed.end           = dataAt + dataLen;
    return parsed;
}

// ---------------------------------------------------------------------------------------------------------------------
// DICT
// ---------------------------------------------------------------------------------------------------------------------

/// A DICT operand as `mantissa * 10^exponent`. An integer has exponent 0; a real keeps its decimal shape, so a font matrix is
/// compared exactly and no floating point value exists.
struct Number {
    std::int64_t mantissa{0};
    std::int32_t exponent{0};
    bool         real{false};
};

struct Entry {
    std::uint16_t       op{0};
    std::vector<Number> operands{};
};

constexpr std::uint16_t escape(std::uint8_t second) noexcept {
    return static_cast<std::uint16_t>(0x0C00u | second);
}

/// The most significant digits of a real DICT operand: the product of two fits `int64` with room to spare.
constexpr int maxRealDigits = 9;
/// The longest real operand, in bytes. The specification's own examples are a dozen.
constexpr std::size_t maxRealBytes = 24;

[[nodiscard]] Result<Number, CffError> parseReal(Bytes dict, std::size_t& pos) noexcept {
    bool          negative    = false;
    bool          seenPoint   = false;
    bool          inExponent  = false;
    bool          expNegative = false;
    bool          anyDigit    = false;
    bool          anyExpDigit = false;
    int           sigDigits   = 0;
    std::int64_t  mantissa    = 0;
    std::int32_t  fraction    = 0;
    std::int32_t  exponent    = 0;
    int           expDigits   = 0;
    const std::size_t start   = pos;
    bool          done        = false;
    while (!done) {
        if (pos >= dict.size() || pos - start >= maxRealBytes) {
            return err(pos >= dict.size() ? CffError::DictTruncated : CffError::DictBadOperand);
        }
        const auto byte = std::to_integer<std::uint8_t>(dict[pos++]);
        for (const unsigned nibble : {static_cast<unsigned>(byte >> 4), static_cast<unsigned>(byte & 0x0Fu)}) {
            if (done) {
                break;
            }
            if (nibble <= 9) {
                if (inExponent) {
                    anyExpDigit = true;
                    if (++expDigits > 3) {
                        return err(CffError::DictBadOperand);
                    }
                    exponent = exponent * 10 + static_cast<std::int32_t>(nibble);
                } else {
                    anyDigit = true;
                    if (mantissa != 0 || nibble != 0) {
                        if (++sigDigits > maxRealDigits) {
                            return err(CffError::DictBadOperand);
                        }
                        mantissa = mantissa * 10 + nibble;
                    }
                    if (seenPoint) {
                        ++fraction;
                    }
                }
            } else if (nibble == 0xA) {
                if (seenPoint || inExponent) {
                    return err(CffError::DictBadOperand);
                }
                seenPoint = true;
            } else if (nibble == 0xB || nibble == 0xC) {
                if (inExponent || !anyDigit) {
                    return err(CffError::DictBadOperand);
                }
                inExponent  = true;
                expNegative = nibble == 0xC;
            } else if (nibble == 0xE) {
                if (negative || anyDigit || seenPoint || inExponent) {
                    return err(CffError::DictBadOperand);
                }
                negative = true;
            } else if (nibble == 0xF) {
                done = true;
            } else {
                return err(CffError::DictBadOperand);  // 0xD is reserved
            }
        }
    }
    if (!anyDigit || (inExponent && !anyExpDigit)) {
        return err(CffError::DictBadOperand);
    }
    Number number;
    number.mantissa = negative ? -mantissa : mantissa;
    number.exponent = (expNegative ? -exponent : exponent) - fraction;
    number.real     = true;
    return number;
}

/// Splits a DICT into entries. The entry count and every operand stack are bounded as they grow, a reserved byte is a
/// refusal, and an operator the same DICT already stated is a refusal (except `blend`, which a CFF2 Private DICT repeats
/// by design).
[[nodiscard]] Result<std::vector<Entry>, CffError> parseDict(Bytes dict, Flavour flavour) noexcept {
    const std::size_t   operandLimit = flavour == Flavour::Cff2 ? maxDictOperandsCff2 : maxDictOperandsCff;
    const std::uint8_t  lastOp       = flavour == Flavour::Cff2 ? 25 : 21;
    std::vector<Entry>  entries;
    std::set<std::uint16_t> seen;
    std::vector<Number> operands;
    std::size_t         pos = 0;
    while (pos < dict.size()) {
        const auto b0 = std::to_integer<std::uint8_t>(dict[pos++]);
        if (b0 <= lastOp) {
            std::uint16_t op = b0;
            if (b0 == 12) {
                if (pos >= dict.size()) {
                    return err(CffError::DictTruncated);
                }
                op = escape(std::to_integer<std::uint8_t>(dict[pos++]));
            }
            if (entries.size() >= maxDictEntries) {
                return err(CffError::DictTooLarge);
            }
            const bool repeatable = flavour == Flavour::Cff2 && op == 23;
            if (!seen.insert(op).second && !repeatable) {
                return err(CffError::DictDuplicateOperator);
            }
            entries.push_back(Entry{.op = op, .operands = std::move(operands)});
            operands.clear();
            continue;
        }
        Number number;
        if (b0 == 28) {
            const auto v = readBe(dict, pos, 2);
            if (!v) {
                return err(CffError::DictTruncated);
            }
            number.mantissa = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(*v));
            pos += 2;
        } else if (b0 == 29) {
            const auto v = readBe(dict, pos, 4);
            if (!v) {
                return err(CffError::DictTruncated);
            }
            number.mantissa = std::bit_cast<std::int32_t>(*v);
            pos += 4;
        } else if (b0 == 30) {
            auto real = parseReal(dict, pos);
            if (!real) {
                return err(real.error());
            }
            number = *real;
        } else if (b0 >= 32 && b0 <= 246) {
            number.mantissa = static_cast<std::int64_t>(b0) - 139;
        } else if (b0 >= 247 && b0 <= 254) {
            const auto b1 = readBe(dict, pos, 1);
            if (!b1) {
                return err(CffError::DictTruncated);
            }
            ++pos;
            number.mantissa = b0 <= 250 ? (static_cast<std::int64_t>(b0) - 247) * 256 + *b1 + 108
                                        : -(static_cast<std::int64_t>(b0) - 251) * 256 - static_cast<std::int64_t>(*b1) - 108;
        } else {
            return err(CffError::DictBadOperand);  // 22..27 of CFF, 26 and 27 of CFF2, 31 and 255
        }
        if (operands.size() >= operandLimit) {
            return err(CffError::DictTooLarge);
        }
        operands.push_back(number);
    }
    if (!operands.empty()) {
        return err(CffError::DictTruncated);  // operands with no operator to take them
    }
    return entries;
}

/// An integer operand, or nullopt for a real or one outside int32.
[[nodiscard]] std::optional<std::int32_t> asInt(const Number& n) noexcept {
    if (n.real || n.exponent != 0 || n.mantissa < std::numeric_limits<std::int32_t>::min() || n.mantissa > std::numeric_limits<std::int32_t>::max()) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(n.mantissa);
}

using Matrix = std::array<Number, 6>;

/// `value` with trailing zero digits moved into the exponent, so two spellings of one number compare equal.
[[nodiscard]] Number normalised(Number n) noexcept {
    if (n.mantissa == 0) {
        return Number{.mantissa = 0, .exponent = 0, .real = n.real};
    }
    while (n.mantissa % 10 == 0) {
        n.mantissa /= 10;
        ++n.exponent;
    }
    return n;
}

/// The uniform scale of a font matrix `[s 0 0 s 0 0]`, or nullopt for any other shape.
[[nodiscard]] std::optional<Number> uniformScale(const Matrix& m) noexcept {
    for (const std::size_t i : {std::size_t{1}, std::size_t{2}, std::size_t{4}, std::size_t{5}}) {
        if (m[i].mantissa != 0) {
            return std::nullopt;
        }
    }
    const Number a = normalised(m[0]);
    const Number d = normalised(m[3]);
    if (a.mantissa != d.mantissa || a.exponent != d.exponent || a.mantissa <= 0) {
        return std::nullopt;
    }
    return a;
}

[[nodiscard]] std::optional<std::int64_t> pow10(int n) noexcept {
    if (n < 0 || n > 18) {
        return std::nullopt;
    }
    std::int64_t value = 1;
    for (int i = 0; i < n; ++i) {
        value *= 10;
    }
    return value;
}

/// Whether `scale * unitsPerEm` is 1 to within a thousandth, exactly, in integers: `|M * upem * 10^(E+3) - 1000| <= 1`.
[[nodiscard]] bool scaleMatches(const Number& scale, std::uint16_t unitsPerEm) noexcept {
    if (scale.mantissa <= 0) {
        return false;
    }
    const std::int64_t product = scale.mantissa * static_cast<std::int64_t>(unitsPerEm);  // < 2.2e9 * 16384
    const int          k       = scale.exponent + 3;
    if (k >= 0) {
        if (product > 1001 || k > 3) {
            return false;
        }
        const std::int64_t value = product * *pow10(k);
        return value >= 999 && value <= 1001;
    }
    if (-k > 15) {
        return false;
    }
    const std::int64_t d = *pow10(-k);
    const std::int64_t target = 1000 * d;
    return product >= target - d && product <= target + d;
}

/// The product of two scales, as a `Number` (each mantissa is under 2.2e9, so the product fits int64).
[[nodiscard]] Number product(const Number& a, const Number& b) noexcept {
    return Number{.mantissa = a.mantissa * b.mantissa, .exponent = a.exponent + b.exponent, .real = true};
}

struct PrivateInfo {
    FontDict                  dict{};
    bool                      present{false};
};

/// Reads the Private DICT at `[offset, offset + size)`: its Subrs INDEX and, in `CFF2`, its default vsindex. Every other
/// operator is on the list of hinting values this baker steps over, or is refused.
[[nodiscard]] Result<FontDict, CffError> readPrivate(Bytes table, std::int32_t size, std::int32_t offset, Flavour flavour) noexcept {
    if (size < 0 || offset < 0 || static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(size) > table.size()) {
        return err(CffError::OffsetOutOfTable);
    }
    FontDict out;
    if (size == 0) {
        return out;
    }
    auto entries = parseDict(table.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size)), flavour);
    if (!entries) {
        return err(entries.error());
    }
    for (const Entry& entry : *entries) {
        // A CFF2 Private DICT has no widths (a CFF2 glyph carries none), no ForceBold and no initialRandomSeed: refused, not skipped.
        const bool cffOnly = entry.op == 20 || entry.op == 21 || entry.op == escape(14) || entry.op == escape(19);
        if (flavour == Flavour::Cff2 && cffOnly) {
            return err(CffError::DictOperatorUnknown);
        }
        switch (entry.op) {
            case 6: case 7: case 8: case 9: case 10: case 11:                                   // blues and standard stems
            case 20: case 21:                                                                   // default and nominal width
            case escape(9): case escape(10): case escape(11): case escape(12): case escape(13):  // BlueScale .. StemSnapV
            case escape(14): case escape(17): case escape(18): case escape(19):                 // ForceBold .. initialRandomSeed
                break;
            case 19: {  // Subrs, an offset from the start of this Private DICT
                if (entry.operands.size() != 1 || !asInt(entry.operands[0])) {
                    return err(entry.operands.size() != 1 ? CffError::DictOperandCount : CffError::DictBadOperand);
                }
                const std::int64_t at = static_cast<std::int64_t>(offset) + *asInt(entry.operands[0]);
                if (*asInt(entry.operands[0]) <= 0 || at >= static_cast<std::int64_t>(table.size())) {
                    return err(CffError::OffsetOutOfTable);
                }
                auto parsed = parseIndex(table, static_cast<std::uint64_t>(at), flavour);
                if (!parsed) {
                    return err(parsed.error());
                }
                out.localSubrs = parsed->index;
                break;
            }
            case 22:
                if (flavour != Flavour::Cff2) {
                    return err(CffError::DictOperatorUnknown);
                }
                if (entry.operands.size() != 1) {
                    return err(CffError::DictOperandCount);
                }
                if (!asInt(entry.operands[0]) || *asInt(entry.operands[0]) < 0 || *asInt(entry.operands[0]) > 0xFFFF) {
                    return err(CffError::DictBadOperand);
                }
                out.vsindex = static_cast<std::uint16_t>(*asInt(entry.operands[0]));
                break;
            case 23:
                if (flavour != Flavour::Cff2) {
                    return err(CffError::DictOperatorUnknown);
                }
                break;  // blend: the values it varies are hinting values, read at their default
            default:
                return err(CffError::DictOperatorUnknown);
        }
    }
    return out;
}

/// What a Font DICT (or a CFF Top DICT's Private entry) says: where its Private DICT is, and a font matrix if it has one.
struct FontDictInfo {
    std::optional<std::pair<std::int32_t, std::int32_t>> privateSizeOffset{};
    std::optional<Matrix>                                matrix{};
};

[[nodiscard]] Result<Matrix, CffError> readMatrix(const Entry& entry) noexcept {
    if (entry.operands.size() != 6) {
        return err(CffError::DictOperandCount);
    }
    Matrix m{};
    for (std::size_t i = 0; i < 6; ++i) {
        m[i] = entry.operands[i];
    }
    return m;
}

[[nodiscard]] std::optional<CffError> readFontDictEntry(const Entry& entry, FontDictInfo& info) noexcept {
    switch (entry.op) {
        case 18:
            if (entry.operands.size() != 2) {
                return CffError::DictOperandCount;
            }
            if (!asInt(entry.operands[0]) || !asInt(entry.operands[1])) {
                return CffError::DictBadOperand;
            }
            info.privateSizeOffset = std::pair{*asInt(entry.operands[0]), *asInt(entry.operands[1])};
            return std::nullopt;
        case escape(7): {
            auto matrix = readMatrix(entry);
            if (!matrix) {
                return matrix.error();
            }
            info.matrix = *matrix;
            return std::nullopt;
        }
        case escape(5):
            if (entry.operands.size() != 1 || !asInt(entry.operands[0])) {
                return CffError::DictOperandCount;
            }
            return *asInt(entry.operands[0]) == 0 ? std::nullopt : std::optional{CffError::PaintTypeUnsupported};
        case escape(6):
            if (entry.operands.size() != 1 || !asInt(entry.operands[0])) {
                return CffError::DictOperandCount;
            }
            return *asInt(entry.operands[0]) == 2 ? std::nullopt : std::optional{CffError::CharstringTypeUnsupported};
        case escape(8):   // StrokeWidth
        case escape(38):  // FontName
            return std::nullopt;
        default:
            return CffError::DictOperatorUnknown;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// FDSelect, charset, variation store
// ---------------------------------------------------------------------------------------------------------------------

[[nodiscard]] Result<FdSelect, CffError> parseFdSelect(Bytes table, std::int32_t offset, std::uint16_t numGlyphs, std::size_t fontDictCount,
                                                       Flavour flavour) noexcept {
    if (offset <= 0 || static_cast<std::uint64_t>(offset) >= table.size()) {
        return err(CffError::OffsetOutOfTable);
    }
    const std::uint64_t at     = static_cast<std::uint64_t>(offset);
    const auto          format = readBe(table, at, 1);
    if (!format) {
        return err(CffError::MalformedFdSelect);
    }
    FdSelect select;
    select.format = static_cast<std::uint8_t>(*format);
    if (*format == 0) {
        if (at + 1 + numGlyphs > table.size()) {
            return err(CffError::MalformedFdSelect);
        }
        select.bytes = table.subspan(static_cast<std::size_t>(at) + 1, numGlyphs);
        select.count = numGlyphs;
        for (const std::byte b : select.bytes) {
            if (std::to_integer<std::size_t>(b) >= fontDictCount) {
                return err(CffError::MalformedFdSelect);
            }
        }
        return select;
    }
    const bool wide = *format == 4;
    if (*format != 3 && !(wide && flavour == Flavour::Cff2)) {
        return err(CffError::MalformedFdSelect);
    }
    const unsigned countWidth = wide ? 4u : 2u;
    const unsigned rangeSize  = wide ? 6u : 3u;
    const auto     ranges     = readBe(table, at + 1, countWidth);
    if (!ranges || *ranges == 0 || *ranges > numGlyphs) {
        return err(CffError::MalformedFdSelect);
    }
    const std::uint64_t rangesAt = at + 1 + countWidth;
    const std::uint64_t length   = static_cast<std::uint64_t>(*ranges) * rangeSize + countWidth;  // ranges, then the sentinel
    if (rangesAt + length > table.size()) {
        return err(CffError::MalformedFdSelect);
    }
    select.bytes = table.subspan(static_cast<std::size_t>(rangesAt), static_cast<std::size_t>(length));
    select.count = *ranges;
    std::uint32_t previousFirst = 0;
    for (std::uint32_t i = 0; i < *ranges; ++i) {
        const std::uint64_t entry = static_cast<std::uint64_t>(i) * rangeSize;
        const auto          first = readBe(select.bytes, entry, wide ? 4 : 2);
        const auto          fd    = readBe(select.bytes, entry + (wide ? 4 : 2), wide ? 2 : 1);
        if (!first || !fd || (i == 0 && *first != 0) || (i > 0 && *first <= previousFirst) || *fd >= fontDictCount) {
            return err(CffError::MalformedFdSelect);
        }
        previousFirst = *first;
    }
    const auto sentinel = readBe(select.bytes, static_cast<std::uint64_t>(*ranges) * rangeSize, countWidth);
    if (!sentinel || *sentinel != numGlyphs || previousFirst >= numGlyphs) {
        return err(CffError::MalformedFdSelect);
    }
    return select;
}

[[nodiscard]] std::optional<std::size_t> fontDictFor(const FdSelect& select, std::size_t fontDictCount, std::uint16_t glyphIndex) noexcept {
    if (select.format == 0 && select.bytes.empty()) {
        return fontDictCount > 0 ? std::optional<std::size_t>{0} : std::nullopt;
    }
    std::optional<std::uint32_t> fd;
    if (select.format == 0) {
        fd = readBe(select.bytes, glyphIndex, 1);
    } else {
        const bool          wide  = select.format == 4;
        const unsigned      size  = wide ? 6u : 3u;
        std::uint32_t       low   = 0;
        std::uint32_t       high  = select.count;  // the first range whose start is past the glyph
        while (low < high) {
            const std::uint32_t mid   = low + (high - low) / 2;
            const auto          first = readBe(select.bytes, static_cast<std::uint64_t>(mid) * size, wide ? 4 : 2);
            if (!first) {
                return std::nullopt;
            }
            if (*first <= glyphIndex) {
                low = mid + 1;
            } else {
                high = mid;
            }
        }
        if (low == 0) {
            return std::nullopt;
        }
        fd = readBe(select.bytes, static_cast<std::uint64_t>(low - 1) * size + (wide ? 4 : 2), wide ? 2 : 1);
    }
    if (!fd || *fd >= fontDictCount) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(*fd);
}

/// Checks that the charset names exactly the font's glyphs. Nothing is stored: an OpenType font reaches a glyph through
/// `cmap`, and the names the charset carries are never read, but a charset that disagrees with the glyph count is a table
/// whose other offsets cannot be trusted either.
[[nodiscard]] std::optional<CffError> checkCharset(Bytes table, std::int32_t charset, bool cid, std::uint16_t numGlyphs, std::uint32_t stringCount) noexcept {
    if (charset < 0) {
        return CffError::OffsetOutOfTable;
    }
    if (charset <= 2) {
        if (cid) {
            return CffError::MalformedCharset;  // a CID font names its glyphs by CID: a predefined SID charset cannot
        }
        constexpr std::array<std::uint16_t, 3> predefined{229, 166, 87};  // ISOAdobe, Expert, ExpertSubset
        return numGlyphs <= predefined[static_cast<std::size_t>(charset)] ? std::nullopt : std::optional{CffError::MalformedCharset};
    }
    if (static_cast<std::uint64_t>(charset) >= table.size()) {
        return CffError::OffsetOutOfTable;
    }
    const auto sidOk = [&](std::uint32_t sid) { return cid || sid <= 390 || sid - 391u < stringCount; };
    const auto format = readBe(table, static_cast<std::uint64_t>(charset), 1);
    if (!format) {
        return CffError::MalformedCharset;
    }
    const std::uint32_t glyphs = numGlyphs > 0 ? numGlyphs - 1u : 0u;  // glyph 0 is .notdef and is not listed
    std::uint64_t       at     = static_cast<std::uint64_t>(charset) + 1;
    if (*format == 0) {
        if (at + static_cast<std::uint64_t>(glyphs) * 2 > table.size()) {
            return CffError::MalformedCharset;
        }
        for (std::uint32_t i = 0; i < glyphs; ++i) {
            if (!sidOk(*readBe(table, at + static_cast<std::uint64_t>(i) * 2, 2))) {
                return CffError::MalformedCharset;
            }
        }
        return std::nullopt;
    }
    if (*format != 1 && *format != 2) {
        return CffError::MalformedCharset;
    }
    const unsigned leftWidth = *format == 1 ? 1u : 2u;
    std::uint32_t  covered   = 0;
    while (covered < glyphs) {
        const auto first = readBe(table, at, 2);
        const auto left  = readBe(table, at + 2, leftWidth);
        if (!first || !left || static_cast<std::uint64_t>(*first) + *left > 0xFFFF || !sidOk(*first + *left) || !sidOk(*first)
            || static_cast<std::uint64_t>(covered) + *left + 1 > glyphs) {
            return CffError::MalformedCharset;
        }
        covered += *left + 1;
        at += 2 + leftWidth;
    }
    return std::nullopt;
}

/// What an item variation store says at the default instance: how many regions each item data's blend rows carry and,
/// for each of those, whether its scalar there is exactly 1 (its delta is added) or exactly 0 (it is dropped).
struct StoreShape {
    std::vector<std::uint16_t>              counts{};
    std::vector<std::vector<std::uint8_t>> active{};
};

/// A region's scalar at the default instance (every normalised coordinate 0), in integers: an axis whose peak is 0
/// weighs 1; an axis whose span does not contain 0, or that touches it only at its start or end, weighs 0; a region with
/// any axis weighing 0 is 0. Anything else (a span that straddles 0 around a non-zero peak, or one whose start, peak and
/// end are out of order) has a fractional scalar or none, and reports `nullopt`.
[[nodiscard]] std::optional<std::uint8_t> regionScalarAtDefault(Bytes list, std::uint64_t first, std::uint32_t axisCount) noexcept {
    bool zero   = false;
    bool unsafe = false;
    for (std::uint32_t axis = 0; axis < axisCount; ++axis) {
        const std::uint64_t at = first + static_cast<std::uint64_t>(axis) * 6;
        const auto start = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(*readBe(list, at, 2)));
        const auto peak  = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(*readBe(list, at + 2, 2)));
        const auto end   = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(*readBe(list, at + 4, 2)));
        if (peak == 0) {
            continue;  // this axis does not take part: weight 1
        }
        if (start > peak || peak > end) {
            unsafe = true;
        } else if (start > 0 || end < 0) {
            zero = true;
        } else if ((peak > 0 && start == 0) || (peak < 0 && end == 0)) {
            zero = true;
        } else {
            unsafe = true;
        }
    }
    if (zero) {
        return std::uint8_t{0};
    }
    if (unsafe) {
        return std::nullopt;
    }
    return std::uint8_t{1};
}

/// Reads a `CFF2` item variation store down to what a `blend` needs at the default instance: each item data's row width
/// and which of its regions weigh 1 there. The store is held together (offsets, region indexes) so the row width can be
/// trusted, and a region the default instance weighs by a fraction is refused rather than dropped.
[[nodiscard]] Result<StoreShape, CffError> readVariationStore(Bytes table, std::int32_t offset) noexcept {
    if (offset <= 0 || static_cast<std::uint64_t>(offset) + 2 > table.size()) {
        return err(CffError::OffsetOutOfTable);
    }
    const auto length = readBe(table, static_cast<std::uint64_t>(offset), 2);
    if (!length || static_cast<std::uint64_t>(offset) + 2 + *length > table.size()) {
        return err(CffError::MalformedVariationStore);
    }
    const Bytes store = table.subspan(static_cast<std::size_t>(offset) + 2, *length);
    const auto  format = readBe(store, 0, 2);
    const auto  regionListAt = readBe(store, 2, 4);
    const auto  dataCount    = readBe(store, 6, 2);
    if (!format || *format != 1 || !regionListAt || !dataCount) {
        return err(CffError::MalformedVariationStore);
    }
    const auto axisCount   = readBe(store, *regionListAt, 2);
    const auto regionCount = readBe(store, static_cast<std::uint64_t>(*regionListAt) + 2, 2);
    if (!axisCount || !regionCount
        || static_cast<std::uint64_t>(*regionListAt) + 4 + static_cast<std::uint64_t>(*regionCount) * *axisCount * 6 > store.size()) {
        return err(CffError::MalformedVariationStore);
    }
    if (8 + static_cast<std::uint64_t>(*dataCount) * 4 > store.size()) {
        return err(CffError::MalformedVariationStore);
    }
    std::vector<std::optional<std::uint8_t>> scalars;  // per region of the list, computed once: bounded by the store's own length
    scalars.reserve(*regionCount);
    for (std::uint32_t r = 0; r < *regionCount; ++r) {
        scalars.push_back(regionScalarAtDefault(store, static_cast<std::uint64_t>(*regionListAt) + 4 + static_cast<std::uint64_t>(r) * *axisCount * 6, *axisCount));
    }
    StoreShape shape;
    shape.counts.reserve(*dataCount);
    shape.active.reserve(*dataCount);
    std::uint64_t refs = 0;
    for (std::uint32_t i = 0; i < *dataCount; ++i) {
        const auto dataAt = readBe(store, 8 + static_cast<std::uint64_t>(i) * 4, 4);
        if (!dataAt) {
            return err(CffError::MalformedVariationStore);
        }
        const auto indexCount = readBe(store, static_cast<std::uint64_t>(*dataAt) + 4, 2);
        if (!indexCount || static_cast<std::uint64_t>(*dataAt) + 6 + static_cast<std::uint64_t>(*indexCount) * 2 > store.size()) {
            return err(CffError::MalformedVariationStore);
        }
        refs += *indexCount;
        if (refs > maxVariationRegionRefs) {
            return err(CffError::VariationBudgetExceeded);
        }
        std::vector<std::uint8_t> row;
        row.reserve(*indexCount);
        bool unsupported = false;
        for (std::uint32_t r = 0; r < *indexCount; ++r) {
            const auto region = *readBe(store, static_cast<std::uint64_t>(*dataAt) + 6 + static_cast<std::uint64_t>(r) * 2, 2);
            if (region >= *regionCount) {
                return err(CffError::MalformedVariationStore);
            }
            if (!scalars[region]) {
                unsupported = true;  // reported after every index was checked, so the code does not depend on read order
            } else {
                row.push_back(*scalars[region]);
            }
        }
        if (unsupported) {
            return err(CffError::VariationRegionUnsupported);
        }
        shape.counts.push_back(static_cast<std::uint16_t>(*indexCount));
        shape.active.push_back(std::move(row));
    }
    return shape;
}

struct TopInfo {
    std::optional<std::int32_t> charset{};
    std::optional<std::int32_t> charStrings{};
    std::optional<std::int32_t> fdArray{};
    std::optional<std::int32_t> fdSelect{};
    std::optional<std::int32_t> variationStore{};
    std::uint16_t               maxStack{maxStackCff2};
    FontDictInfo                fontDict{};
    bool                        cid{false};
};

[[nodiscard]] std::optional<CffError> readOffset(const Entry& entry, std::optional<std::int32_t>& into) noexcept {
    if (entry.operands.size() != 1) {
        return CffError::DictOperandCount;
    }
    if (!asInt(entry.operands[0])) {
        return CffError::DictBadOperand;
    }
    into = *asInt(entry.operands[0]);
    return std::nullopt;
}

[[nodiscard]] Result<TopInfo, CffError> readTop(const std::vector<Entry>& entries, Flavour flavour) noexcept {
    TopInfo top;
    for (const Entry& entry : entries) {
        std::optional<CffError> failure;
        switch (entry.op) {
            case 17:
                failure = readOffset(entry, top.charStrings);
                break;
            case escape(7):
                failure = readFontDictEntry(entry, top.fontDict);
                break;
            case escape(36):
                failure = readOffset(entry, top.fdArray);
                break;
            case escape(37):
                failure = readOffset(entry, top.fdSelect);
                break;
            case 24:
                if (flavour != Flavour::Cff2) {
                    return err(CffError::DictOperatorUnknown);
                }
                failure = readOffset(entry, top.variationStore);
                break;
            case 25: {  // maxstack (CFF2): the deepest operand stack a charstring may use; more than this reader's bound is refused
                if (flavour != Flavour::Cff2) {
                    return err(CffError::DictOperatorUnknown);
                }
                std::optional<std::int32_t> declared;
                failure = readOffset(entry, declared);
                if (!failure && *declared < 1) {
                    failure = CffError::DictBadOperand;
                } else if (!failure && static_cast<std::size_t>(*declared) > maxStackCff2) {
                    failure = CffError::StackOverflow;
                } else if (!failure) {
                    top.maxStack = static_cast<std::uint16_t>(*declared);
                }
                break;
            }
            default:
                if (flavour == Flavour::Cff2) {
                    return err(CffError::DictOperatorUnknown);  // the CFF2 Top DICT is these six operators and nothing else
                }
                switch (entry.op) {
                    case 15:
                        failure = readOffset(entry, top.charset);
                        break;
                    case 18:
                    case escape(5):
                    case escape(6):
                        failure = readFontDictEntry(entry, top.fontDict);
                        break;
                    case 0: case 1: case 2: case 3: case 4: case 5: case 13: case 14:  // names, FontBBox, UniqueID, XUID
                    case 16:                                                           // Encoding: OpenType maps through cmap
                    case escape(0): case escape(1): case escape(2): case escape(3): case escape(4):
                    case escape(8): case escape(21): case escape(22): case escape(23):
                    case escape(31): case escape(32): case escape(34): case escape(35): case escape(38):
                        break;
                    case escape(20):
                        failure = CffError::SyntheticFontUnsupported;
                        break;
                    case escape(30):
                        if (entry.operands.size() != 3) {
                            failure = CffError::DictOperandCount;
                        }
                        top.cid = true;
                        break;
                    case escape(33):
                        if (entry.operands.size() != 1 || !asInt(entry.operands[0])) {
                            failure = CffError::DictOperandCount;
                        } else if (*asInt(entry.operands[0]) != 0) {
                            failure = CffError::CharstringTypeUnsupported;
                        }
                        break;
                    default:
                        failure = CffError::DictOperatorUnknown;
                        break;
                }
                break;
        }
        if (failure) {
            return err(*failure);
        }
    }
    return top;
}

/// Whether the matrix `top` (if any) and `fd` (if any) together scale a glyph by 1/unitsPerEm.
[[nodiscard]] bool matricesAgree(const std::optional<Matrix>& top, const std::optional<Matrix>& fd, std::uint16_t unitsPerEm) noexcept {
    std::optional<Number> scale;
    for (const std::optional<Matrix>* matrix : {&top, &fd}) {
        if (!matrix->has_value()) {
            continue;
        }
        const auto s = uniformScale(**matrix);
        if (!s) {
            return false;
        }
        scale = scale ? product(*scale, *s) : *s;
    }
    if (!scale) {
        scale = Number{.mantissa = 1, .exponent = -3, .real = true};  // the specification's default, 0.001
    }
    return scaleMatches(*scale, unitsPerEm);
}

}  // namespace

std::optional<std::span<const std::byte>> Index::entry(std::uint32_t i) const noexcept {
    if (i >= count || offSize == 0) {
        return std::nullopt;
    }
    const auto first = readBe(offsets, static_cast<std::uint64_t>(i) * offSize, offSize);
    const auto last  = readBe(offsets, static_cast<std::uint64_t>(i + 1) * offSize, offSize);
    if (!first || !last || *first < 1 || *last < *first || static_cast<std::uint64_t>(*last) - 1 > data.size()) {
        return std::nullopt;
    }
    return data.subspan(*first - 1u, *last - *first);
}

// ---------------------------------------------------------------------------------------------------------------------
// The table walk
// ---------------------------------------------------------------------------------------------------------------------

Result<Font, CffError> parse(Bytes table, Flavour flavour, std::uint16_t numGlyphs, std::uint16_t unitsPerEm) noexcept {
    const bool cff2 = flavour == Flavour::Cff2;
    Font       font;
    font.flavour   = flavour;
    font.numGlyphs = numGlyphs;
    font.table     = table;

    // ---- header, then the INDEXes and the Top DICT ----
    const auto major = readBe(table, 0, 1);
    const auto minor = readBe(table, 1, 1);
    const auto hdr   = readBe(table, 2, 1);
    if (!major || !minor || !hdr || (!cff2 && !readBe(table, 3, 1)) || (cff2 && !readBe(table, 3, 2))) {
        return err(CffError::TruncatedHeader);
    }
    if (*major != (cff2 ? 2u : 1u) || *minor != 0) {
        return err(CffError::UnsupportedVersion);
    }
    if (*hdr < (cff2 ? 5u : 4u) || *hdr > table.size()) {
        return err(CffError::BadHeaderSize);
    }
    if (!cff2) {
        const unsigned offSize = *readBe(table, 3, 1);
        if (offSize < 1 || offSize > 4) {
            return err(CffError::BadOffsetSize);
        }
    }

    Bytes         topDict;
    std::uint32_t stringCount = 0;
    std::uint64_t at          = *hdr;
    if (cff2) {
        const std::uint64_t length = *readBe(table, 3, 2);
        if (at + length > table.size()) {
            return err(CffError::TruncatedHeader);
        }
        topDict = table.subspan(static_cast<std::size_t>(at), static_cast<std::size_t>(length));
        at += length;
    } else {
        auto names = parseIndex(table, at, flavour);
        if (!names) {
            return err(names.error());
        }
        auto tops = parseIndex(table, names->end, flavour);
        if (!tops) {
            return err(tops.error());
        }
        if (names->index.count != 1 || tops->index.count != 1) {
            return err(CffError::TopDictCount);
        }
        auto strings = parseIndex(table, tops->end, flavour);
        if (!strings) {
            return err(strings.error());
        }
        stringCount = strings->index.count;
        const auto top = tops->index.entry(0);
        if (!top) {
            return err(CffError::IndexOffsetsInvalid);
        }
        topDict = *top;
        at      = strings->end;
    }
    auto globals = parseIndex(table, at, flavour);
    if (!globals) {
        return err(globals.error());
    }
    font.globalSubrs = globals->index;

    auto topEntries = parseDict(topDict, flavour);
    if (!topEntries) {
        return err(topEntries.error());
    }
    auto top = readTop(*topEntries, flavour);
    if (!top) {
        return err(top.error());
    }
    if (!top->charStrings) {
        return err(CffError::MissingCharStrings);
    }

    // ---- CharStrings: one entry per glyph, no more and no fewer ----
    if (*top->charStrings <= 0 || static_cast<std::uint64_t>(*top->charStrings) >= table.size()) {
        return err(CffError::OffsetOutOfTable);
    }
    auto charStrings = parseIndex(table, static_cast<std::uint64_t>(*top->charStrings), flavour);
    if (!charStrings) {
        return err(charStrings.error());
    }
    if (charStrings->index.count != numGlyphs) {
        return err(CffError::GlyphCountMismatch);
    }
    font.charStrings = charStrings->index;

    // ---- the charset (CFF only) ----
    font.cid = top->cid;
    if (!cff2) {
        if (const auto bad = checkCharset(table, top->charset.value_or(0), top->cid, numGlyphs, stringCount)) {
            return err(*bad);
        }
    }

    // ---- Font DICTs: one Private DICT each ----
    const bool hasArray = top->fdArray.has_value();
    if (cff2 ? !hasArray : (top->cid != hasArray || top->cid != top->fdSelect.has_value())) {
        return err(CffError::MalformedFontDict);
    }
    if (hasArray) {
        if (*top->fdArray <= 0 || static_cast<std::uint64_t>(*top->fdArray) >= table.size()) {
            return err(CffError::OffsetOutOfTable);
        }
        auto array = parseIndex(table, static_cast<std::uint64_t>(*top->fdArray), flavour);
        if (!array) {
            return err(array.error());
        }
        if (array->index.count == 0) {
            return err(CffError::MalformedFontDict);
        }
        if (array->index.count > maxFontDicts) {
            return err(CffError::IndexTooLarge);
        }
        for (std::uint32_t i = 0; i < array->index.count; ++i) {
            const auto bytes = array->index.entry(i);
            if (!bytes) {
                return err(CffError::IndexOffsetsInvalid);
            }
            auto entries = parseDict(*bytes, flavour);
            if (!entries) {
                return err(entries.error());
            }
            FontDictInfo info;
            for (const Entry& entry : *entries) {
                if (const auto bad = readFontDictEntry(entry, info)) {
                    return err(*bad);
                }
            }
            if (!matricesAgree(top->fontDict.matrix, info.matrix, unitsPerEm)) {
                return err(CffError::FontMatrixMismatch);
            }
            FontDict dict;
            if (info.privateSizeOffset) {
                auto read = readPrivate(table, info.privateSizeOffset->first, info.privateSizeOffset->second, flavour);
                if (!read) {
                    return err(read.error());
                }
                dict = *read;
            }
            font.fontDicts.push_back(dict);
        }
        if (top->fdSelect) {
            auto select = parseFdSelect(table, *top->fdSelect, numGlyphs, font.fontDicts.size(), flavour);
            if (!select) {
                return err(select.error());
            }
            font.fdSelect = *select;
        } else if (font.fontDicts.size() != 1) {
            return err(CffError::MalformedFdSelect);  // CFF2 with several Font DICTs and no way to choose
        }
    } else {
        if (!matricesAgree(top->fontDict.matrix, std::nullopt, unitsPerEm)) {
            return err(CffError::FontMatrixMismatch);
        }
        FontDict dict;
        if (top->fontDict.privateSizeOffset) {
            auto read = readPrivate(table, top->fontDict.privateSizeOffset->first, top->fontDict.privateSizeOffset->second, flavour);
            if (!read) {
                return err(read.error());
            }
            dict = *read;
        }
        font.fontDicts.push_back(dict);
    }

    // ---- the variation store (CFF2 only) ----
    if (top->variationStore) {
        auto shape = readVariationStore(table, *top->variationStore);
        if (!shape) {
            return err(shape.error());
        }
        font.hasVariationStore = true;
        font.regionCounts      = std::move(shape->counts);
        font.regionActive      = std::move(shape->active);
    }
    font.maxStack = top->maxStack;
    return font;
}

// ---------------------------------------------------------------------------------------------------------------------
// The charstring machine
// ---------------------------------------------------------------------------------------------------------------------

namespace {

/// A 24.8 fixed-point control point of the curve being flattened.
struct Fixed {
    std::int64_t x{0};
    std::int64_t y{0};
};

constexpr int          fractionBits = 8;
constexpr std::int64_t unit         = std::int64_t{1} << fractionBits;
/// The flatness bound in 24.8 units: a quarter font unit.
constexpr std::int64_t flatness = flatnessQuarterUnits * unit / 4;

[[nodiscard]] Fixed mid(const Fixed& a, const Fixed& b) noexcept {
    return Fixed{.x = (a.x + b.x) >> 1, .y = (a.y + b.y) >> 1};
}

[[nodiscard]] std::int64_t roundToUnits(std::int64_t fixed) noexcept {
    return (fixed + unit / 2) >> fractionBits;
}

class Machine {
public:
    Machine(const Font& font, const FontDict& dict) noexcept
        : font_{font}, dict_{dict}, cff2_{font.flavour == Flavour::Cff2}, limit_{cff2_ ? font.maxStack : maxStackCff}, vsindex_{dict.vsindex} {}

    [[nodiscard]] Result<Glyph, CffError> run(Bytes charstring) noexcept;

private:
    struct Frame {
        Bytes       code{};
        std::size_t pc{0};
    };

    const Font&     font_;
    const FontDict& dict_;
    bool            cff2_;
    std::size_t     limit_;
    std::uint16_t   vsindex_;

    std::array<Frame, maxSubrDepth + 1>   frames_{};
    std::size_t                           depth_{0};
    std::array<std::int32_t, maxStackCff2> stack_{};
    std::size_t                           sp_{0};
    std::uint32_t                         steps_{0};
    std::size_t                           stems_{0};
    bool                                  widthParsed_{false};
    bool                                  finished_{false};

    std::int64_t px_{0};
    std::int64_t py_{0};
    bool         moved_{false};
    bool         open_{false};
    std::size_t  contourStart_{0};
    Glyph        out_{};

    [[nodiscard]] std::optional<CffError> charge() noexcept {
        return ++steps_ > maxSteps ? std::optional{CffError::StepBudgetExceeded} : std::nullopt;
    }
    [[nodiscard]] std::optional<CffError> push(std::int32_t value) noexcept {
        if (sp_ >= limit_) {
            return CffError::StackOverflow;
        }
        stack_[sp_++] = value;
        return std::nullopt;
    }
    void dropFirst() noexcept {
        for (std::size_t i = 1; i < sp_; ++i) {
            stack_[i - 1] = stack_[i];
        }
        --sp_;
    }
    /// The first stack-clearing operator of a `CFF` glyph may carry the width as an extra first operand.
    void takeWidth(bool odd) noexcept {
        if (!widthParsed_) {
            widthParsed_ = true;
            if (odd == ((sp_ % 2) == 1)) {
                dropFirst();
            }
        }
    }

    [[nodiscard]] std::optional<CffError> step(std::uint8_t op) noexcept;
    [[nodiscard]] std::optional<CffError> number(std::uint8_t b0) noexcept;
    [[nodiscard]] std::optional<CffError> stems() noexcept;
    [[nodiscard]] std::optional<CffError> hintMask() noexcept;
    [[nodiscard]] std::optional<CffError> call(bool global) noexcept;
    [[nodiscard]] std::optional<CffError> escapeOp() noexcept;
    [[nodiscard]] std::optional<CffError> endchar() noexcept;
    [[nodiscard]] std::optional<CffError> moveTo(std::int64_t dx, std::int64_t dy) noexcept;
    [[nodiscard]] std::optional<CffError> lineTo(std::int64_t dx, std::int64_t dy) noexcept;
    [[nodiscard]] std::optional<CffError> curveTo(std::int64_t dx1, std::int64_t dy1, std::int64_t dx2, std::int64_t dy2, std::int64_t dx3,
                                                  std::int64_t dy3) noexcept;
    [[nodiscard]] std::optional<CffError> emit(std::int64_t x, std::int64_t y) noexcept;
    [[nodiscard]] std::optional<CffError> flatten(Fixed p0, Fixed p1, Fixed p2, Fixed p3) noexcept;
    [[nodiscard]] std::optional<CffError> inRange(std::int64_t x, std::int64_t y) const noexcept;
    void                                  closeContour() noexcept;
    [[nodiscard]] std::optional<CffError> lines(bool horizontalFirst) noexcept;
    [[nodiscard]] std::optional<CffError> curves(std::size_t kind) noexcept;
};

std::optional<CffError> Machine::inRange(std::int64_t x, std::int64_t y) const noexcept {
    constexpr std::int64_t low  = std::numeric_limits<std::int16_t>::min();
    constexpr std::int64_t high = std::numeric_limits<std::int16_t>::max();
    return (x < low || x > high || y < low || y > high) ? std::optional{CffError::CoordinateOverflow} : std::nullopt;
}

std::optional<CffError> Machine::emit(std::int64_t x, std::int64_t y) noexcept {
    if (const auto bad = inRange(x, y)) {
        return bad;
    }
    const Point point{.x = static_cast<std::int16_t>(x), .y = static_cast<std::int16_t>(y)};
    if (open_ && out_.points.size() > contourStart_ && out_.points.back().x == point.x && out_.points.back().y == point.y) {
        return std::nullopt;  // a repeated vertex adds no edge
    }
    if (out_.points.size() >= maxGlyphPoints) {
        return CffError::PointBudgetExceeded;
    }
    out_.points.push_back(point);
    return std::nullopt;
}

void Machine::closeContour() noexcept {
    if (!open_) {
        return;
    }
    open_ = false;
    auto& points = out_.points;
    while (points.size() > contourStart_ + 1 && points.back().x == points[contourStart_].x && points.back().y == points[contourStart_].y) {
        points.pop_back();  // the contour closes itself: its last point is not its first again
    }
    if (points.size() - contourStart_ < 3) {
        points.resize(contourStart_);  // a point or a line encloses nothing
        return;
    }
    out_.contourEnds.push_back(static_cast<std::uint16_t>(points.size() - 1));
}

std::optional<CffError> Machine::moveTo(std::int64_t dx, std::int64_t dy) noexcept {
    closeContour();
    px_ += dx;
    py_ += dy;
    if (const auto bad = inRange(px_, py_)) {
        return bad;
    }
    moved_ = true;
    return std::nullopt;
}

std::optional<CffError> Machine::lineTo(std::int64_t dx, std::int64_t dy) noexcept {
    if (!moved_) {
        return CffError::PathBeforeMoveto;
    }
    if (!open_) {
        open_         = true;
        contourStart_ = out_.points.size();
        if (const auto bad = emit(px_, py_)) {
            return bad;
        }
    }
    px_ += dx;
    py_ += dy;
    return emit(px_, py_);
}

std::optional<CffError> Machine::curveTo(std::int64_t dx1, std::int64_t dy1, std::int64_t dx2, std::int64_t dy2, std::int64_t dx3, std::int64_t dy3) noexcept {
    if (!moved_) {
        return CffError::PathBeforeMoveto;
    }
    if (!open_) {
        open_         = true;
        contourStart_ = out_.points.size();
        if (const auto bad = emit(px_, py_)) {
            return bad;
        }
    }
    const std::int64_t x1 = px_ + dx1;
    const std::int64_t y1 = py_ + dy1;
    const std::int64_t x2 = x1 + dx2;
    const std::int64_t y2 = y1 + dy2;
    const std::int64_t x3 = x2 + dx3;
    const std::int64_t y3 = y2 + dy3;
    for (const auto& [x, y] : {std::pair{x1, y1}, std::pair{x2, y2}, std::pair{x3, y3}}) {
        if (const auto bad = inRange(x, y)) {
            return bad;
        }
    }
    const Fixed p0{.x = px_ * unit, .y = py_ * unit};
    px_ = x3;
    py_ = y3;
    return flatten(p0, Fixed{.x = x1 * unit, .y = y1 * unit}, Fixed{.x = x2 * unit, .y = y2 * unit}, Fixed{.x = x3 * unit, .y = y3 * unit});
}

/// Flattens one cubic. A piece is straight when `9 * max(|a|^2, |b|^2) <= 16 * flatness^2`, where a and b are the second
/// differences of its control polygon: the curve's deviation from its chord is at most 3/4 of the larger. Pieces are
/// visited left to right through an explicit stack, so the output order is fixed and nothing recurses.
std::optional<CffError> Machine::flatten(Fixed p0, Fixed p1, Fixed p2, Fixed p3) noexcept {
    struct Piece {
        Fixed a, b, c, d;
        int   depth;
    };
    std::array<Piece, maxFlattenDepth + 2> stack{};
    std::size_t                            top = 0;
    stack[top++] = Piece{p0, p1, p2, p3, 0};
    while (top > 0) {
        const Piece piece = stack[--top];
        const std::int64_t ax = piece.a.x - 2 * piece.b.x + piece.c.x;
        const std::int64_t ay = piece.a.y - 2 * piece.b.y + piece.c.y;
        const std::int64_t bx = piece.b.x - 2 * piece.c.x + piece.d.x;
        const std::int64_t by = piece.b.y - 2 * piece.c.y + piece.d.y;
        const std::int64_t worst = std::max(ax * ax + ay * ay, bx * bx + by * by);
        if (9 * worst <= 16 * flatness * flatness) {
            if (const auto bad = emit(roundToUnits(piece.d.x), roundToUnits(piece.d.y))) {
                return bad;
            }
            continue;
        }
        if (piece.depth >= maxFlattenDepth) {
            return CffError::CurveNotFlat;
        }
        const Fixed ab   = mid(piece.a, piece.b);
        const Fixed bc   = mid(piece.b, piece.c);
        const Fixed cd   = mid(piece.c, piece.d);
        const Fixed abc  = mid(ab, bc);
        const Fixed bcd  = mid(bc, cd);
        const Fixed abcd = mid(abc, bcd);
        stack[top++]     = Piece{abcd, bcd, cd, piece.d, piece.depth + 1};  // right, visited second
        stack[top++]     = Piece{piece.a, ab, abc, abcd, piece.depth + 1};  // left, visited first
    }
    return std::nullopt;
}

std::optional<CffError> Machine::number(std::uint8_t b0) noexcept {
    Frame& frame = frames_[depth_ - 1];
    const auto byteAt = [&](std::size_t i) { return readBe(frame.code, frame.pc + i, 1); };
    if (b0 == 28) {
        const auto v = readBe(frame.code, frame.pc, 2);
        if (!v) {
            return CffError::CharstringTruncated;
        }
        frame.pc += 2;
        return push(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(*v)));
    }
    if (b0 >= 32 && b0 <= 246) {
        return push(static_cast<std::int32_t>(b0) - 139);
    }
    if (b0 >= 247 && b0 <= 254) {
        const auto b1 = byteAt(0);
        if (!b1) {
            return CffError::CharstringTruncated;
        }
        ++frame.pc;
        return push(b0 <= 250 ? (static_cast<std::int32_t>(b0) - 247) * 256 + static_cast<std::int32_t>(*b1) + 108
                              : -(static_cast<std::int32_t>(b0) - 251) * 256 - static_cast<std::int32_t>(*b1) - 108);
    }
    // 255: a 16.16 fixed-point number. Only a whole number is read; no fraction enters a baked value.
    const auto v = readBe(frame.code, frame.pc, 4);
    if (!v) {
        return CffError::CharstringTruncated;
    }
    frame.pc += 4;
    const auto fixed = std::bit_cast<std::int32_t>(*v);
    if ((fixed & 0xFFFF) != 0) {
        return CffError::FractionalOperand;
    }
    return push(fixed >> 16);
}

std::optional<CffError> Machine::stems() noexcept {
    if (!cff2_) {
        takeWidth(true);
    }
    if (sp_ == 0 || sp_ % 2 != 0) {
        return CffError::CharstringOperandCount;
    }
    stems_ += sp_ / 2;
    if (stems_ > maxStemHints) {
        return CffError::StemLimitExceeded;
    }
    sp_ = 0;
    return std::nullopt;
}

std::optional<CffError> Machine::hintMask() noexcept {
    if (!cff2_) {
        takeWidth(true);
    }
    if (sp_ % 2 != 0) {
        return CffError::CharstringOperandCount;
    }
    stems_ += sp_ / 2;  // operands before a mask are an implicit vstem
    if (stems_ > maxStemHints) {
        return CffError::StemLimitExceeded;
    }
    if (stems_ == 0) {
        return CffError::HintMaskWithoutStems;
    }
    const std::size_t maskBytes = (stems_ + 7) / 8;
    Frame&            frame     = frames_[depth_ - 1];
    if (frame.pc + maskBytes > frame.code.size()) {
        return CffError::CharstringTruncated;
    }
    frame.pc += maskBytes;
    sp_ = 0;
    return std::nullopt;
}

std::optional<CffError> Machine::call(bool global) noexcept {
    if (sp_ < 1) {
        return CffError::CharstringOperandCount;
    }
    const std::int64_t operand = stack_[--sp_];
    const Index&       subrs   = global ? font_.globalSubrs : dict_.localSubrs;
    const std::int64_t bias    = subrs.count < 1240 ? 107 : (subrs.count < 33900 ? 1131 : 32768);
    const std::int64_t number  = operand + bias;
    if (number < 0 || number >= static_cast<std::int64_t>(subrs.count)) {
        return CffError::SubrIndexOutOfRange;
    }
    const auto code = subrs.entry(static_cast<std::uint32_t>(number));
    if (!code) {
        return CffError::SubrIndexOutOfRange;
    }
    if (depth_ > maxSubrDepth) {
        return CffError::SubrDepthExceeded;
    }
    frames_[depth_++] = Frame{.code = *code, .pc = 0};
    return std::nullopt;
}

std::optional<CffError> Machine::endchar() noexcept {
    if (cff2_) {
        return CffError::CharstringOperatorUnsupported;
    }
    if (!widthParsed_) {
        widthParsed_ = true;
        if (sp_ == 1 || sp_ == 5) {
            dropFirst();
        }
    }
    if (sp_ == 4) {
        return CffError::SeacUnsupported;
    }
    if (sp_ != 0) {
        return CffError::CharstringOperandCount;
    }
    closeContour();
    if (depth_ == 1 && frames_[0].pc != frames_[0].code.size()) {
        return CffError::TrailingBytes;
    }
    finished_ = true;
    return std::nullopt;
}

std::optional<CffError> Machine::lines(bool horizontalFirst) noexcept {
    if (sp_ < 1) {
        return CffError::CharstringOperandCount;
    }
    bool horizontal = horizontalFirst;
    for (std::size_t i = 0; i < sp_; ++i) {
        if (const auto bad = horizontal ? lineTo(stack_[i], 0) : lineTo(0, stack_[i])) {
            return bad;
        }
        horizontal = !horizontal;
    }
    sp_ = 0;
    return std::nullopt;
}

/// The curve operators, by kind: 0 rrcurveto, 1 hhcurveto, 2 vvcurveto, 3 hvcurveto, 4 vhcurveto.
std::optional<CffError> Machine::curves(std::size_t kind) noexcept {
    const std::size_t n = sp_;
    const auto        a = [&](std::size_t i) -> std::int64_t { return stack_[i]; };
    if (kind == 0) {
        if (n < 6 || n % 6 != 0) {
            return CffError::CharstringOperandCount;
        }
        for (std::size_t i = 0; i < n; i += 6) {
            if (const auto bad = curveTo(a(i), a(i + 1), a(i + 2), a(i + 3), a(i + 4), a(i + 5))) {
                return bad;
            }
        }
    } else {
        if (n < 4 || (n % 4 != 0 && n % 4 != 1)) {
            return CffError::CharstringOperandCount;
        }
        std::size_t i     = 0;
        std::int64_t extra = 0;
        if (kind <= 2 && n % 4 == 1) {
            extra = a(0);
            i     = 1;
        }
        bool horizontal = kind == 3;
        for (; i + 4 <= n; i += 4) {
            const bool        last  = n - i == 5;
            const std::int64_t tail = last ? a(i + 4) : 0;
            std::optional<CffError> bad;
            if (kind == 1) {  // hhcurveto: dxa dxb dyb dxc, the first curve starting dy1 off the line
                bad = curveTo(a(i), extra, a(i + 1), a(i + 2), a(i + 3), 0);
                extra = 0;
            } else if (kind == 2) {  // vvcurveto: dya dxb dyb dyc, the first curve starting dx1 off the line
                bad = curveTo(extra, a(i), a(i + 1), a(i + 2), 0, a(i + 3));
                extra = 0;
            } else if (horizontal) {  // dx1 dx2 dy2 dy3 [dxf]
                bad = curveTo(a(i), 0, a(i + 1), a(i + 2), tail, a(i + 3));
            } else {  // dy1 dx2 dy2 dx3 [dyf]
                bad = curveTo(0, a(i), a(i + 1), a(i + 2), a(i + 3), tail);
            }
            if (bad) {
                return bad;
            }
            horizontal = !horizontal;
            if (last) {
                i += 1;
            }
        }
    }
    sp_ = 0;
    return std::nullopt;
}

std::optional<CffError> Machine::escapeOp() noexcept {
    Frame& frame = frames_[depth_ - 1];
    const auto second = readBe(frame.code, frame.pc, 1);
    if (!second) {
        return CffError::CharstringTruncated;
    }
    ++frame.pc;
    const auto a = [&](std::size_t i) -> std::int64_t { return stack_[i]; };
    std::optional<CffError> bad;
    switch (*second) {
        case 34:  // hflex: dx1 dx2 dy2 dx3 dx4 dx5 dx6
            if (sp_ != 7) {
                return CffError::CharstringOperandCount;
            }
            bad = curveTo(a(0), 0, a(1), a(2), a(3), 0);
            if (!bad) {
                bad = curveTo(a(4), 0, a(5), -a(2), a(6), 0);
            }
            break;
        case 35:  // flex: six pairs and the flex depth
            if (sp_ != 13) {
                return CffError::CharstringOperandCount;
            }
            bad = curveTo(a(0), a(1), a(2), a(3), a(4), a(5));
            if (!bad) {
                bad = curveTo(a(6), a(7), a(8), a(9), a(10), a(11));
            }
            break;
        case 36:  // hflex1: dx1 dy1 dx2 dy2 dx3 dx4 dx5 dy5 dx6
            if (sp_ != 9) {
                return CffError::CharstringOperandCount;
            }
            bad = curveTo(a(0), a(1), a(2), a(3), a(4), 0);
            if (!bad) {
                bad = curveTo(a(5), 0, a(6), a(7), a(8), -(a(1) + a(3) + a(7)));
            }
            break;
        case 37: {  // flex1: five pairs and d6, which is the axis the last point is set on
            if (sp_ != 11) {
                return CffError::CharstringOperandCount;
            }
            const std::int64_t dx = a(0) + a(2) + a(4) + a(6) + a(8);
            const std::int64_t dy = a(1) + a(3) + a(5) + a(7) + a(9);
            const bool         horizontal = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
            bad = curveTo(a(0), a(1), a(2), a(3), a(4), a(5));
            if (!bad) {
                bad = curveTo(a(6), a(7), a(8), a(9), horizontal ? a(10) : -dx, horizontal ? -dy : a(10));
            }
            break;
        }
        default:
            return CffError::CharstringOperatorUnsupported;
    }
    if (bad) {
        return bad;
    }
    sp_ = 0;
    return std::nullopt;
}

std::optional<CffError> Machine::step(std::uint8_t op) noexcept {
    const auto a = [&](std::size_t i) -> std::int64_t { return stack_[i]; };
    switch (op) {
        case 1: case 3: case 18: case 23:
            return stems();
        case 19: case 20:
            return hintMask();
        case 21: {  // rmoveto
            if (!cff2_) {
                if (!widthParsed_) {
                    widthParsed_ = true;
                    if (sp_ == 3) {
                        dropFirst();
                    }
                }
            }
            if (sp_ != 2) {
                return CffError::CharstringOperandCount;
            }
            const auto bad = moveTo(a(0), a(1));
            sp_ = 0;
            return bad;
        }
        case 22: case 4: {  // hmoveto, vmoveto
            if (!cff2_ && !widthParsed_) {
                widthParsed_ = true;
                if (sp_ == 2) {
                    dropFirst();
                }
            }
            if (sp_ != 1) {
                return CffError::CharstringOperandCount;
            }
            const auto bad = op == 22 ? moveTo(a(0), 0) : moveTo(0, a(0));
            sp_ = 0;
            return bad;
        }
        case 5: {  // rlineto
            if (sp_ < 2 || sp_ % 2 != 0) {
                return CffError::CharstringOperandCount;
            }
            for (std::size_t i = 0; i < sp_; i += 2) {
                if (const auto bad = lineTo(a(i), a(i + 1))) {
                    return bad;
                }
            }
            sp_ = 0;
            return std::nullopt;
        }
        case 6:
            return lines(true);
        case 7:
            return lines(false);
        case 8:
            return curves(0);
        case 27:
            return curves(1);
        case 26:
            return curves(2);
        case 31:
            return curves(3);
        case 30:
            return curves(4);
        case 24: {  // rcurveline: curves, then one line
            if (sp_ < 8 || (sp_ - 2) % 6 != 0) {
                return CffError::CharstringOperandCount;
            }
            const std::size_t curvesEnd = sp_ - 2;
            for (std::size_t i = 0; i < curvesEnd; i += 6) {
                if (const auto bad = curveTo(a(i), a(i + 1), a(i + 2), a(i + 3), a(i + 4), a(i + 5))) {
                    return bad;
                }
            }
            const auto bad = lineTo(a(curvesEnd), a(curvesEnd + 1));
            sp_ = 0;
            return bad;
        }
        case 25: {  // rlinecurve: lines, then one curve
            if (sp_ < 8 || (sp_ - 6) % 2 != 0) {
                return CffError::CharstringOperandCount;
            }
            const std::size_t linesEnd = sp_ - 6;
            for (std::size_t i = 0; i < linesEnd; i += 2) {
                if (const auto bad = lineTo(a(i), a(i + 1))) {
                    return bad;
                }
            }
            const auto bad = curveTo(a(linesEnd), a(linesEnd + 1), a(linesEnd + 2), a(linesEnd + 3), a(linesEnd + 4), a(linesEnd + 5));
            sp_ = 0;
            return bad;
        }
        case 10:
            return call(false);
        case 29:
            return call(true);
        case 11:
            if (depth_ == 1) {
                return CffError::ReturnOutsideSubroutine;
            }
            --depth_;
            return std::nullopt;
        case 14:
            return endchar();
        case 12:
            return escapeOp();
        case 15: {  // vsindex (CFF2)
            if (!cff2_) {
                return CffError::CharstringOperatorUnsupported;
            }
            if (sp_ < 1) {
                return CffError::CharstringOperandCount;
            }
            // The index is the top operand only: whatever lies beneath it belongs to the operator that follows.
            const std::int32_t index = stack_[sp_ - 1];
            if (!font_.hasVariationStore || index < 0 || static_cast<std::size_t>(index) >= font_.regionCounts.size()) {
                return CffError::BlendWithoutVariationStore;
            }
            vsindex_ = static_cast<std::uint16_t>(index);
            --sp_;
            return std::nullopt;
        }
        case 16: {  // blend (CFF2), at the default instance: keep the n values, drop the n * k deltas
            if (!cff2_) {
                return CffError::CharstringOperatorUnsupported;
            }
            if (!font_.hasVariationStore || vsindex_ >= font_.regionCounts.size()) {
                return CffError::BlendWithoutVariationStore;
            }
            if (sp_ < 1 || stack_[sp_ - 1] < 1) {
                return CffError::CharstringOperandCount;
            }
            const std::uint64_t n     = static_cast<std::uint64_t>(stack_[sp_ - 1]);
            const std::uint64_t width = n * (static_cast<std::uint64_t>(font_.regionCounts[vsindex_]) + 1);
            if (width + 1 > sp_) {
                return CffError::CharstringOperandCount;
            }
            const std::size_t base = sp_ - 1 - static_cast<std::size_t>(width);
            // value + sum of the deltas of the regions that weigh 1 at the default instance (the others weigh 0)
            const std::size_t                k      = font_.regionCounts[vsindex_];
            const std::vector<std::uint8_t>& active = font_.regionActive[vsindex_];
            for (std::size_t j = 0; j < static_cast<std::size_t>(n); ++j) {
                std::int64_t value = stack_[base + j];
                for (std::size_t r = 0; r < k; ++r) {
                    if (active[r] != 0) {
                        value += stack_[base + static_cast<std::size_t>(n) + j * k + r];
                    }
                }
                if (value < std::numeric_limits<std::int32_t>::min() || value > std::numeric_limits<std::int32_t>::max()) {
                    return CffError::CoordinateOverflow;
                }
                stack_[base + j] = static_cast<std::int32_t>(value);
            }
            sp_ = base + static_cast<std::size_t>(n);
            return std::nullopt;
        }
        default:
            return CffError::CharstringOperatorUnsupported;  // arithmetic, storage, closepath, hsbw, reserved
    }
}

Result<Glyph, CffError> Machine::run(Bytes charstring) noexcept {
    frames_[0] = Frame{.code = charstring, .pc = 0};
    depth_     = 1;
    while (!finished_) {
        Frame& frame = frames_[depth_ - 1];
        if (frame.pc >= frame.code.size()) {
            if (depth_ > 1) {
                if (!cff2_) {
                    return err(CffError::SubrMissingReturn);  // a CFF subroutine ends with `return` or `endchar`
                }
                --depth_;  // a CFF2 subroutine ends where its INDEX entry does: that is a return
                continue;
            }
            if (!cff2_) {
                return err(CffError::MissingEndchar);
            }
            if (sp_ != 0) {
                return err(CffError::CharstringOperandCount);
            }
            closeContour();
            break;
        }
        if (const auto bad = charge()) {
            return err(*bad);
        }
        const auto b0 = std::to_integer<std::uint8_t>(frame.code[frame.pc++]);
        const bool isNumber = b0 == 28 || b0 >= 32;
        if (const auto bad = isNumber ? number(b0) : step(b0)) {
            return err(*bad);
        }
    }
    return std::move(out_);
}

}  // namespace

Result<Glyph, CffError> glyph(const Font& font, std::uint16_t glyphIndex) noexcept {
    if (glyphIndex >= font.numGlyphs || glyphIndex >= font.charStrings.count) {
        return err(CffError::GlyphIndexOutOfRange);
    }
    const auto fd = fontDictFor(font.fdSelect, font.fontDicts.size(), glyphIndex);
    if (!fd) {
        return err(CffError::MalformedFdSelect);
    }
    const auto code = font.charStrings.entry(glyphIndex);
    if (!code) {
        return err(CffError::IndexOffsetsInvalid);
    }
    Machine machine{font, font.fontDicts[*fd]};
    return machine.run(*code);
}

// ---------------------------------------------------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------------------------------------------------

std::string_view describe(CffError error) noexcept {
    switch (error) {
        case CffError::TruncatedHeader: return "the CFF header runs past the table";
        case CffError::UnsupportedVersion: return "the CFF table's version is not 1.0 ('CFF ') or 2.0 ('CFF2')";
        case CffError::BadHeaderSize: return "the CFF header size is smaller than the header or past the table";
        case CffError::BadOffsetSize: return "an offSize is outside 1..4";
        case CffError::IndexTruncated: return "a CFF INDEX's count, offsets or data run past the table";
        case CffError::IndexOffsetsInvalid: return "a CFF INDEX's offsets do not start at 1, decrease, or point past its data";
        case CffError::DictTruncated: return "a CFF DICT operand or operator runs past the DICT";
        case CffError::DictBadOperand: return "a CFF DICT holds a reserved byte, a real number outside the supported shape, or an operand of the wrong type";
        case CffError::DictDuplicateOperator: return "a CFF DICT states one operator twice";
        case CffError::DictOperandCount: return "a CFF DICT operator has the wrong number of operands";
        case CffError::TopDictCount: return "the CFF table does not hold exactly one font";
        case CffError::MissingCharStrings: return "the CFF Top DICT has no CharStrings offset";
        case CffError::GlyphCountMismatch: return "the CFF CharStrings INDEX does not hold the glyph count maxp states";
        case CffError::OffsetOutOfTable: return "a CFF offset (charset, CharStrings, Private, Subrs, FDArray, FDSelect or variation store) leaves the table";
        case CffError::MalformedCharset: return "the CFF charset does not name exactly the font's glyphs";
        case CffError::MalformedFdSelect: return "the CFF FDSelect is out of order, short, or names a Font DICT that does not exist";
        case CffError::MalformedFontDict: return "the CFF font's Font DICT structure is inconsistent (CID, FDArray and FDSelect disagree, or there is none)";
        case CffError::MalformedVariationStore: return "the CFF2 variation store's lengths, offsets or region indexes do not hold together";
        case CffError::FontMatrixMismatch: return "the CFF font matrix is not a uniform 1/unitsPerEm scale";
        case CffError::GlyphIndexOutOfRange: return "the glyph index is past the CFF glyph count";
        case CffError::CharstringTruncated: return "a charstring operand, hint mask or operator runs past the charstring that holds it";
        case CffError::CharstringOperandCount: return "a charstring operator has an operand count it does not accept, or operands were left over";
        case CffError::SubrIndexOutOfRange: return "a subroutine number is outside the subroutine INDEX it addresses";
        case CffError::SubrMissingReturn: return "a subroutine ended without 'return' or 'endchar'";
        case CffError::ReturnOutsideSubroutine: return "'return' in a glyph's own charstring";
        case CffError::MissingEndchar: return "a CFF glyph's charstring ended without 'endchar'";
        case CffError::TrailingBytes: return "bytes follow 'endchar' in a glyph's own charstring";
        case CffError::PathBeforeMoveto: return "a drawing operator came before the glyph's first moveto";
        case CffError::HintMaskWithoutStems: return "a hint or counter mask came before any stem was declared";
        case CffError::BlendWithoutVariationStore: return "'blend' or 'vsindex' without a CFF2 variation store that holds the index";
        case CffError::DictOperatorUnknown: return "a CFF DICT operator outside the set this baker reads";
        case CffError::CharstringTypeUnsupported: return "the font's charstrings are not Type 2";
        case CffError::PaintTypeUnsupported: return "the font is stroked (PaintType is not 0): it has no fill to rasterise";
        case CffError::SyntheticFontUnsupported: return "the font is a synthetic base font";
        case CffError::CharstringOperatorUnsupported: return "a charstring operator outside the set this baker reads (arithmetic, storage, Type 1 leftovers, or 'endchar' in CFF2)";
        case CffError::SeacUnsupported: return "an accented glyph named by two others ('endchar' with four arguments, seac) is not read; the font must carry the composed outline";
        case CffError::VariationRegionUnsupported: return "a CFF2 variation region the default instance weighs by a fraction: its deltas cannot be applied in integers";
        case CffError::FractionalOperand: return "a charstring operand has a fractional part: no fractional coordinate enters a baked value";
        case CffError::IndexTooLarge: return "a CFF INDEX or FDArray holds more entries than the baker's bound";
        case CffError::DictTooLarge: return "a CFF DICT holds more entries, or a deeper operand stack, than the baker's bound";
        case CffError::StackOverflow: return "a charstring's operand stack passed its bound";
        case CffError::SubrDepthExceeded: return "subroutines are nested deeper than the baker's bound";
        case CffError::StemLimitExceeded: return "a glyph declares more stem hints than the baker's bound";
        case CffError::StepBudgetExceeded: return "a glyph's charstring executes more operators than the baker's budget";
        case CffError::PointBudgetExceeded: return "a glyph flattens to more points than the baker's budget";
        case CffError::CoordinateOverflow: return "a charstring point left the int16 range";
        case CffError::CurveNotFlat: return "a cubic is still not flat after the baker's maximum number of subdivisions";
        case CffError::VariationBudgetExceeded: return "the CFF2 variation store names more regions in total than the baker's bound";
    }
    return "unknown CFF error";
}

Refusal refusalOf(CffError error) noexcept {
    switch (error) {
        case CffError::DictOperatorUnknown:
        case CffError::CharstringTypeUnsupported:
        case CffError::PaintTypeUnsupported:
        case CffError::SyntheticFontUnsupported:
        case CffError::CharstringOperatorUnsupported:
        case CffError::SeacUnsupported:
        case CffError::FractionalOperand:
        case CffError::VariationRegionUnsupported:
            return Refusal::Operator;
        case CffError::IndexTooLarge:
        case CffError::DictTooLarge:
        case CffError::StackOverflow:
        case CffError::SubrDepthExceeded:
        case CffError::StemLimitExceeded:
        case CffError::StepBudgetExceeded:
        case CffError::PointBudgetExceeded:
        case CffError::CoordinateOverflow:
        case CffError::CurveNotFlat:
        case CffError::VariationBudgetExceeded:
            return Refusal::Bound;
        default:
            return Refusal::Structure;
    }
}

}  // namespace mdux::tools::cff
