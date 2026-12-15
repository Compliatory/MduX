// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/text
// Role: Type 2 charstring operators, CFF and CFF2 table structure, the refusals and bounds of the CFF reader, and OTTO fonts through the parser and the baker (#553).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-028 Script support, shaping in the baker (D3: integer arithmetic; D7 as ADR-087 amends it)
// Compliance: ADR-087 CFF and CFF2 outlines in the baker
// LLM: Every table here is built byte by byte, so a case states which byte is wrong. The curve oracle uses double: it is a
//      test of the integer flattening, not part of it, and nothing it computes reaches a baked value. Every CffError is
//      asserted by value, and the last case fails if an enumerator has no case.

import std;
import speclab;
import mdux.core.result;
import mdux.tools.cff;
import mdux.tools.cli;
import mdux.tools.textbake;
import mdux.tools.truetype;
import mdux.text.raster;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace cff    = mdux::tools::cff;
namespace tt     = mdux::tools::truetype;
namespace bake   = mdux::tools::textbake;
namespace cli    = mdux::tools::cli;
namespace raster = mdux::text::raster;
using cff::CffError;
using speclab::core::Assertions;

using Bytes = std::vector<std::uint8_t>;

// ---------------------------------------------------------------------------
// Bytes
// ---------------------------------------------------------------------------

void u16(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}

void u32(Bytes& out, std::uint32_t value) {
    u16(out, value >> 16);
    u16(out, value);
}

void append(Bytes& out, const Bytes& more) {
    out.insert(out.end(), more.begin(), more.end());
}

[[nodiscard]] std::span<const std::byte> asBytes(const Bytes& bytes) {
    return std::as_bytes(std::span{bytes.data(), bytes.size()});
}

// ---------------------------------------------------------------------------
// Charstrings
// ---------------------------------------------------------------------------

// Operators of Type 2.
constexpr std::uint8_t hstem = 1, vstem = 3, vmoveto = 4, rlineto = 5, hlineto = 6, vlineto = 7, rrcurveto = 8, callsubr = 10, ret = 11, esc = 12,
                       endchar = 14, vsindex = 15, blend = 16, hstemhm = 18, hintmask = 19, cntrmask = 20, rmoveto = 21, hmoveto = 22, vstemhm = 23,
                       rcurveline = 24, rlinecurve = 25, vvcurveto = 26, hhcurveto = 27, callgsubr = 29, vhcurveto = 30, hvcurveto = 31;
constexpr std::uint8_t hflex = 34, flex = 35, hflex1 = 36, flex1 = 37;  // second bytes of 12 x

/// A charstring under construction: numbers and operators in the order the font stores them.
struct Cs {
    Bytes bytes;

    Cs& n(int value) {
        if (value >= -107 && value <= 107) {
            bytes.push_back(static_cast<std::uint8_t>(value + 139));
        } else if (value >= 108 && value <= 1131) {
            const int v = value - 108;
            bytes.push_back(static_cast<std::uint8_t>(247 + (v >> 8)));
            bytes.push_back(static_cast<std::uint8_t>(v & 0xFF));
        } else if (value >= -1131 && value <= -108) {
            const int v = -value - 108;
            bytes.push_back(static_cast<std::uint8_t>(251 + (v >> 8)));
            bytes.push_back(static_cast<std::uint8_t>(v & 0xFF));
        } else {
            bytes.push_back(28);
            u16(bytes, static_cast<std::uint16_t>(static_cast<std::int16_t>(value)));
        }
        return *this;
    }
    template <typename... T>
    Cs& ns(T... values) {
        (n(values), ...);
        return *this;
    }
    Cs& op(std::uint8_t code) {
        bytes.push_back(code);
        return *this;
    }
    Cs& op2(std::uint8_t second) {
        bytes.push_back(esc);
        bytes.push_back(second);
        return *this;
    }
    Cs& raw(std::initializer_list<std::uint8_t> more) {
        bytes.insert(bytes.end(), more);
        return *this;
    }
    [[nodiscard]] Cs copy() const {
        return *this;
    }
};

/// The 500 unit square at the origin every success case starts from: (0,0) (500,0) (500,500) (0,500).
[[nodiscard]] Cs square() {
    Cs cs;
    cs.ns(0, 0).op(rmoveto).ns(500, 500, -500).op(hlineto).op(endchar);
    return cs;
}

[[nodiscard]] Bytes dictOperandInt(std::int32_t value) {
    Bytes out{29};
    u32(out, static_cast<std::uint32_t>(value));
    return out;
}

/// A DICT entry: every integer operand in the five-byte form, so a DICT's length does not depend on its values.
[[nodiscard]] Bytes entry(std::initializer_list<std::int32_t> operands, std::uint16_t op) {
    Bytes out;
    for (const std::int32_t operand : operands) {
        append(out, dictOperandInt(operand));
    }
    if (op >= 0x0C00) {
        out.push_back(12);
        out.push_back(static_cast<std::uint8_t>(op & 0xFF));
    } else {
        out.push_back(static_cast<std::uint8_t>(op));
    }
    return out;
}

constexpr std::uint16_t esc2(std::uint8_t second) {
    return static_cast<std::uint16_t>(0x0C00u | second);
}

/// A DICT real number, from its decimal text.
[[nodiscard]] Bytes real(std::string_view text) {
    std::vector<std::uint8_t> nibbles;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c >= '0' && c <= '9') {
            nibbles.push_back(static_cast<std::uint8_t>(c - '0'));
        } else if (c == '.') {
            nibbles.push_back(0xA);
        } else if (c == '-') {
            nibbles.push_back(0xE);
        } else if (c == 'E') {
            if (i + 1 < text.size() && text[i + 1] == '-') {
                nibbles.push_back(0xC);
                ++i;
            } else {
                nibbles.push_back(0xB);
            }
        }
    }
    nibbles.push_back(0xF);
    if (nibbles.size() % 2 != 0) {
        nibbles.push_back(0xF);
    }
    Bytes out{30};
    for (std::size_t i = 0; i < nibbles.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>((nibbles[i] << 4) | nibbles[i + 1]));
    }
    return out;
}

[[nodiscard]] Bytes matrixEntry(std::initializer_list<std::string_view> values) {
    Bytes out;
    for (const std::string_view value : values) {
        append(out, real(value));
    }
    out.push_back(12);
    out.push_back(7);
    return out;
}

/// An INDEX. `offSize` and `countWidth` are the knobs a malformed one turns.
[[nodiscard]] Bytes index(const std::vector<Bytes>& items, bool cff2 = false, unsigned offSize = 2) {
    Bytes out;
    if (cff2) {
        u32(out, static_cast<std::uint32_t>(items.size()));
    } else {
        u16(out, static_cast<std::uint32_t>(items.size()));
    }
    if (items.empty()) {
        return out;
    }
    out.push_back(static_cast<std::uint8_t>(offSize));
    std::uint32_t offset = 1;
    const auto    write  = [&](std::uint32_t value) {
        for (unsigned i = offSize; i > 0; --i) {
            out.push_back(static_cast<std::uint8_t>(value >> (8 * (i - 1))));
        }
    };
    write(offset);
    for (const Bytes& item : items) {
        offset += static_cast<std::uint32_t>(item.size());
        write(offset);
    }
    for (const Bytes& item : items) {
        append(out, item);
    }
    return out;
}

[[nodiscard]] std::vector<Bytes> asItems(const std::vector<Cs>& charstrings) {
    std::vector<Bytes> out;
    for (const Cs& cs : charstrings) {
        out.push_back(cs.bytes);
    }
    return out;
}

// ---------------------------------------------------------------------------
// CFF and CFF2 tables
// ---------------------------------------------------------------------------

/// A DICT whose integer operands are all five bytes wide, so the offsets a later part fixes do not move what came before.
struct Dict {
    Bytes bytes;

    /// Adds an entry and returns the position of its first operand's four data bytes.
    std::size_t add(std::initializer_list<std::int32_t> operands, std::uint16_t op) {
        const std::size_t first = bytes.size() + 1;
        for (const std::int32_t operand : operands) {
            append(bytes, dictOperandInt(operand));
        }
        if (op >= 0x0C00) {
            bytes.push_back(12);
        }
        bytes.push_back(static_cast<std::uint8_t>(op & 0xFF));
        return first;
    }
};

void patch(Bytes& bytes, std::size_t at, std::int64_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        bytes.at(at + i) = static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> (8 * (3 - i)));
    }
}

struct Fd {
    std::vector<Cs> subrs;
    Bytes           privateExtra;  ///< Private DICT entries after Subrs
    Bytes           fontDictExtra; ///< Font DICT entries after Private
};

/// One table, plus where each of its parts sits so a case can break exactly one.
struct Built {
    Bytes       bytes;
    std::size_t nameIndex{0}, topIndex{0}, topDict{0}, stringIndex{0}, globalSubrs{0}, charStrings{0}, charset{0};
    std::size_t fdArray{0}, fdSelect{0}, variationStore{0};
    std::size_t charStringsOperand{0}, charsetOperand{0}, fdArrayOperand{0}, fdSelectOperand{0}, storeOperand{0}, privateOperand{0};
    std::vector<std::size_t> privates, fontDicts, localSubrs;
};

struct Spec {
    bool                      cff2{false};
    bool                      cid{false};
    std::vector<Cs>           glyphs;
    std::vector<Cs>           globalSubrs;
    std::vector<Fd>           fds{Fd{}};
    Bytes                     topExtra;
    Bytes                     charsetBytes;
    bool                      customCharset{false};
    Bytes                     fdSelectBytes;
    std::vector<std::uint8_t> fdOfGlyph;
    Bytes                     variationStore;
    bool                      omitCharStrings{false};
    bool                      omitPrivate{false};
    bool                      omitFdSelect{false};
    std::size_t               names{1};
    unsigned                  offSize{2};
};

[[nodiscard]] Built build(const Spec& spec) {
    Built       built;
    Bytes       out;
    Dict        top;
    std::size_t charStringsAt = 0, charsetAt = 0, arrayAt = 0, selectAt = 0, storeAt = 0, privateAt = 0, topLengthAt = 0;
    if (spec.cff2) {
        out = {2, 0, 5, 0, 0};
        topLengthAt = 3;
    } else {
        out = {1, 0, 4, 2};
        built.nameIndex = out.size();
        append(out, index(std::vector<Bytes>(spec.names, Bytes{'T'})));
    }
    if (spec.cid) {
        top.add({1, 1, 0}, esc2(30));
    }
    if (!spec.cff2 && (spec.cid || spec.customCharset)) {
        charsetAt = top.add({0}, 15);
    }
    if (!spec.omitCharStrings) {
        charStringsAt = top.add({0}, 17);
    }
    if (spec.cid || spec.cff2) {
        arrayAt = top.add({0}, esc2(36));
    }
    if ((spec.cid && !spec.omitFdSelect) || (spec.cff2 && !spec.fdSelectBytes.empty())) {
        selectAt = top.add({0}, esc2(37));
    }
    if (spec.cff2 && !spec.variationStore.empty()) {
        storeAt = top.add({0}, 24);
    }
    if (!spec.cid && !spec.cff2 && !spec.omitPrivate) {
        privateAt = top.add({0, 0}, 18);
    }
    append(top.bytes, spec.topExtra);
    std::size_t topStart = 0;
    if (spec.cff2) {
        topStart = out.size();
        append(out, top.bytes);
        out[topLengthAt]     = static_cast<std::uint8_t>(top.bytes.size() >> 8);
        out[topLengthAt + 1] = static_cast<std::uint8_t>(top.bytes.size());
    } else {
        built.topIndex = out.size();
        append(out, index({top.bytes}));
        topStart = built.topIndex + 2 + 1 + 4;  // count, offSize, two 2-byte offsets
        built.stringIndex = out.size();
        append(out, index({}));
    }
    built.topDict = topStart;
    built.charStringsOperand = charStringsAt != 0 ? topStart + charStringsAt : 0;
    built.charsetOperand     = charsetAt != 0 ? topStart + charsetAt : 0;
    built.fdArrayOperand     = arrayAt != 0 ? topStart + arrayAt : 0;
    built.fdSelectOperand    = selectAt != 0 ? topStart + selectAt : 0;
    built.storeOperand       = storeAt != 0 ? topStart + storeAt : 0;
    built.privateOperand     = privateAt != 0 ? topStart + privateAt : 0;
    built.globalSubrs = out.size();
    append(out, index(asItems(spec.globalSubrs), spec.cff2, spec.offSize));
    built.charStrings = out.size();
    append(out, index(asItems(spec.glyphs), spec.cff2, spec.offSize));
    if (charStringsAt != 0) {
        patch(out, topStart + charStringsAt, static_cast<std::int64_t>(built.charStrings));
    }
    if (charsetAt != 0) {
        built.charset = out.size();
        patch(out, topStart + charsetAt, static_cast<std::int64_t>(built.charset));
        if (!spec.charsetBytes.empty()) {
            append(out, spec.charsetBytes);
        } else if (spec.glyphs.size() > 1) {
            out.push_back(2);  // one range, glyphs 1 .. n-1
            u16(out, 1);
            u16(out, static_cast<std::uint32_t>(spec.glyphs.size() - 2));
        } else {
            out.push_back(0);
        }
    }

    // Private DICTs with their local subroutines, then the Font DICTs that point at them.
    std::vector<Bytes> fontDicts;
    for (const Fd& fd : spec.fds) {
        if (!spec.cid && !spec.cff2 && &fd != &spec.fds.front()) {
            break;
        }
        const std::size_t size = (fd.subrs.empty() ? 0u : 6u) + fd.privateExtra.size();
        Bytes             priv;
        if (!fd.subrs.empty()) {
            append(priv, entry({static_cast<std::int32_t>(size)}, 19));
        }
        append(priv, fd.privateExtra);
        const std::size_t at = out.size();
        built.privates.push_back(at);
        append(out, priv);
        if (!fd.subrs.empty()) {
            built.localSubrs.push_back(out.size());
            append(out, index(asItems(fd.subrs), spec.cff2, spec.offSize));
        } else {
            built.localSubrs.push_back(0);
        }
        Bytes dict = entry({static_cast<std::int32_t>(priv.size()), static_cast<std::int32_t>(at)}, 18);
        append(dict, fd.fontDictExtra);
        fontDicts.push_back(dict);
        if (!spec.cid && !spec.cff2) {
            if (privateAt != 0) {
                patch(out, topStart + privateAt, static_cast<std::int64_t>(priv.size()));
                patch(out, topStart + privateAt + 5, static_cast<std::int64_t>(at));
            }
            break;
        }
    }
    if (arrayAt != 0) {
        built.fdArray = out.size();
        patch(out, topStart + arrayAt, static_cast<std::int64_t>(built.fdArray));
        for (std::size_t i = 0; i < fontDicts.size(); ++i) {
            built.fontDicts.push_back(0);
        }
        append(out, index(fontDicts, spec.cff2, spec.offSize));
    }
    if (selectAt != 0) {
        built.fdSelect = out.size();
        patch(out, topStart + selectAt, static_cast<std::int64_t>(built.fdSelect));
        if (!spec.fdSelectBytes.empty()) {
            append(out, spec.fdSelectBytes);
        } else {
            out.push_back(0);
            for (std::size_t g = 0; g < spec.glyphs.size(); ++g) {
                out.push_back(g < spec.fdOfGlyph.size() ? spec.fdOfGlyph[g] : 0);
            }
        }
    }
    if (storeAt != 0) {
        built.variationStore = out.size();
        patch(out, topStart + storeAt, static_cast<std::int64_t>(built.variationStore));
        append(out, spec.variationStore);
    }
    built.bytes = std::move(out);
    return built;
}

/// A one-glyph CFF whose glyph 0 is `glyph`, with optional subroutines.
[[nodiscard]] Built oneGlyph(const Cs& glyph, bool cff2 = false, std::vector<Cs> locals = {}, std::vector<Cs> globals = {}) {
    Spec spec;
    spec.cff2        = cff2;
    spec.glyphs      = {glyph};
    spec.globalSubrs = std::move(globals);
    spec.fds[0].subrs = std::move(locals);
    return build(spec);
}

[[nodiscard]] mdux::core::Result<cff::Glyph, CffError> runGlyph(const Cs& glyph, bool cff2 = false, std::vector<Cs> locals = {}, std::vector<Cs> globals = {},
                                                                 const Bytes& variationStore = {}, Bytes privateExtra = {}) {
    Spec spec;
    spec.cff2         = cff2;
    spec.glyphs       = {glyph};
    spec.globalSubrs  = std::move(globals);
    spec.fds[0].subrs = std::move(locals);
    spec.fds[0].privateExtra = std::move(privateExtra);
    spec.variationStore = variationStore;
    const Built built = build(spec);
    const auto  font  = cff::parse(asBytes(built.bytes), cff2 ? cff::Flavour::Cff2 : cff::Flavour::Cff, 1, 1000);
    if (!font.has_value()) {
        return std::unexpected(font.error());
    }
    return cff::glyph(*font, 0);
}

[[nodiscard]] mdux::core::Result<cff::Font, CffError> parseBuilt(const Built& built, bool cff2 = false, std::uint16_t glyphs = 1, std::uint16_t upem = 1000) {
    return cff::parse(asBytes(built.bytes), cff2 ? cff::Flavour::Cff2 : cff::Flavour::Cff, glyphs, upem);
}
/// A font holds views into the bytes it was parsed from, so the bytes must outlive it: no temporary.
[[nodiscard]] mdux::core::Result<cff::Font, CffError> parseBuilt(Built&& built, bool cff2 = false, std::uint16_t glyphs = 1, std::uint16_t upem = 1000) = delete;

using Points = std::vector<std::pair<int, int>>;

[[nodiscard]] Points pointsOf(const cff::Glyph& glyph) {
    Points out;
    for (const cff::Point& point : glyph.points) {
        out.emplace_back(point.x, point.y);
    }
    return out;
}

/// An item variation store with `dataCount` item data, each naming `regionsPerData` of `regionCount` one-axis regions.
[[nodiscard]] Bytes variationStore(std::size_t dataCount, std::size_t regionsPerData, std::size_t regionCount = 4, std::size_t sharedData = 0) {
    Bytes body;
    u16(body, 1);                                                                    // format
    u32(body, static_cast<std::uint32_t>(8 + 4 * dataCount));                        // region list offset
    u16(body, static_cast<std::uint32_t>(dataCount));
    Bytes regionList;
    u16(regionList, 1);  // axes
    u16(regionList, static_cast<std::uint32_t>(regionCount));
    for (std::size_t i = 0; i < regionCount; ++i) {
        u16(regionList, 0);       // start
        u16(regionList, 0x4000);  // peak
        u16(regionList, 0x4000);  // end
    }
    Bytes data;
    u16(data, 0);  // item count
    u16(data, 0);  // short delta count
    u16(data, static_cast<std::uint32_t>(regionsPerData));
    for (std::size_t i = 0; i < regionsPerData; ++i) {
        u16(data, static_cast<std::uint32_t>(i % regionCount));
    }
    const std::size_t dataStart = 8 + 4 * dataCount + regionList.size();
    for (std::size_t i = 0; i < dataCount; ++i) {
        u32(body, static_cast<std::uint32_t>(sharedData != 0 ? dataStart : dataStart + i * data.size()));
    }
    append(body, regionList);
    for (std::size_t i = 0; i < (sharedData != 0 ? 1 : dataCount); ++i) {
        append(body, data);
    }
    Bytes out;
    u16(out, static_cast<std::uint32_t>(body.size()));
    append(out, body);
    return out;
}

// ---------------------------------------------------------------------------
// An OpenType wrapper
// ---------------------------------------------------------------------------

[[nodiscard]] Bytes sfnt(std::uint32_t version, std::vector<std::pair<std::string, Bytes>> tables) {
    std::ranges::sort(tables, {}, &std::pair<std::string, Bytes>::first);
    Bytes out;
    u32(out, version);
    u16(out, static_cast<std::uint32_t>(tables.size()));
    u16(out, 0);
    u16(out, 0);
    u16(out, 0);
    std::size_t offset = 12 + 16 * tables.size();
    for (const auto& [tag, table] : tables) {
        for (const char c : tag) {
            out.push_back(static_cast<std::uint8_t>(c));
        }
        u32(out, 0);
        u32(out, static_cast<std::uint32_t>(offset));
        u32(out, static_cast<std::uint32_t>(table.size()));
        offset += table.size();
    }
    for (const auto& [tag, table] : tables) {
        append(out, table);
    }
    return out;
}

[[nodiscard]] Bytes headTable(std::uint16_t upem) {
    Bytes out(54, 0);
    out[12] = 0x5F;
    out[13] = 0x0F;
    out[14] = 0x3C;
    out[15] = 0xF5;
    out[18] = static_cast<std::uint8_t>(upem >> 8);
    out[19] = static_cast<std::uint8_t>(upem);
    return out;
}

/// maxp 0.5 (the version CFF fonts use): the glyph count and nothing else.
[[nodiscard]] Bytes maxpTable(std::uint16_t glyphs) {
    Bytes out;
    u32(out, 0x00005000);
    u16(out, glyphs);
    return out;
}

[[nodiscard]] Bytes hheaTable(std::uint16_t metrics) {
    Bytes out(36, 0);
    out[4] = 0x03;  // ascender 800
    out[5] = 0x20;
    out[6] = 0xFF;  // descender -200
    out[7] = 0x38;
    out[34] = static_cast<std::uint8_t>(metrics >> 8);
    out[35] = static_cast<std::uint8_t>(metrics);
    return out;
}

[[nodiscard]] Bytes hmtxTable(std::uint16_t glyphs) {
    Bytes out;
    for (std::uint16_t i = 0; i < glyphs; ++i) {
        u16(out, 600);
        u16(out, 0);
    }
    return out;
}

/// A format 4 cmap mapping 'A', 'B', ... to glyphs 1, 2, ...
[[nodiscard]] Bytes cmapTable(std::uint16_t glyphs) {
    Bytes sub;
    const std::uint32_t last = 0x41 + glyphs - 2;
    u16(sub, 4);
    u16(sub, 16 + 8 * 2);
    u16(sub, 0);
    u16(sub, 4);  // segCountX2
    u16(sub, 4);
    u16(sub, 1);
    u16(sub, 0);
    u16(sub, last);
    u16(sub, 0xFFFF);
    u16(sub, 0);
    u16(sub, 0x41);
    u16(sub, 0xFFFF);
    u16(sub, static_cast<std::uint16_t>(1 - 0x41));
    u16(sub, 1);
    u16(sub, 0);
    u16(sub, 0);
    Bytes out;
    u16(out, 0);
    u16(out, 1);
    u16(out, 3);
    u16(out, 1);
    u32(out, 12);
    append(out, sub);
    return out;
}

[[nodiscard]] Bytes fvarTable(const std::vector<std::pair<std::string, std::int32_t>>& axes) {
    Bytes out;
    u16(out, 1);
    u16(out, 0);
    u16(out, 16);  // axesArrayOffset
    u16(out, 2);
    u16(out, static_cast<std::uint32_t>(axes.size()));
    u16(out, 20);
    u16(out, 0);
    u16(out, 0);
    for (const auto& [tag, value] : axes) {
        for (const char c : tag) {
            out.push_back(static_cast<std::uint8_t>(c));
        }
        u32(out, static_cast<std::uint32_t>(value - 0x10000));
        u32(out, static_cast<std::uint32_t>(value));
        u32(out, static_cast<std::uint32_t>(value + 0x10000));
        u16(out, 0);
        u16(out, 0);
    }
    return out;
}

/// An 'OTTO' font around `table`, tagged `tag`, with the supporting tables a bake needs.
[[nodiscard]] Bytes otto(const Bytes& table, std::uint16_t glyphs, std::string_view tag = "CFF ", std::uint16_t upem = 1000,
                         std::vector<std::pair<std::string, Bytes>> extra = {}) {
    std::vector<std::pair<std::string, Bytes>> tables{{std::string{tag}, table}, {"cmap", cmapTable(glyphs)}, {"head", headTable(upem)},
                                                      {"hhea", hheaTable(glyphs)}, {"hmtx", hmtxTable(glyphs)}, {"maxp", maxpTable(glyphs)}};
    for (auto& more : extra) {
        tables.push_back(std::move(more));
    }
    return sfnt(0x4F54544F, std::move(tables));
}

// ---------------------------------------------------------------------------
// The curve oracle: a double-precision walk of the cubics the operator definitions give, used only to judge the integer
// flattening. It computes nothing that reaches a baked value.
// ---------------------------------------------------------------------------

using Piece = std::vector<std::pair<int, int>>;  ///< two points are a line, four a cubic

[[nodiscard]] double distanceToPieces(double x, double y, const std::vector<Piece>& pieces) {
    double best = std::numeric_limits<double>::max();
    for (const Piece& piece : pieces) {
        for (int i = 0; i <= 4000; ++i) {
            const double t  = i / 4000.0;
            const double u  = 1.0 - t;
            double       px = 0;
            double       py = 0;
            if (piece.size() == 2) {
                px = u * piece[0].first + t * piece[1].first;
                py = u * piece[0].second + t * piece[1].second;
            } else {
                px = u * u * u * piece[0].first + 3 * u * u * t * piece[1].first + 3 * u * t * t * piece[2].first + t * t * t * piece[3].first;
                py = u * u * u * piece[0].second + 3 * u * u * t * piece[1].second + 3 * u * t * t * piece[2].second + t * t * t * piece[3].second;
            }
            best = std::min(best, std::hypot(px - x, py - y));
        }
    }
    return best;
}

/// What the operator definition says the outline is: the points `got` must pass through every piece's end in order, start
/// at the first piece's start, and stay within one font unit of the pieces, at its vertices and at the middle of each edge.
void expectOutline(mdux::spec::Checks& checks, std::string_view what, const Points& got, const std::vector<Piece>& pieces) {
    checks.expect(!got.empty() && got.front() == pieces.front().front(), std::format("{}: starts at the first point", what));
    std::size_t at = 0;
    bool        ordered = true;
    for (const Piece& piece : pieces) {
        const auto end   = piece.back();
        const auto found = std::find(got.begin() + static_cast<std::ptrdiff_t>(at), got.end(), end);
        if (found == got.end()) {
            ordered = false;
            break;
        }
        at = static_cast<std::size_t>(found - got.begin());
    }
    checks.expect(ordered, std::format("{}: every piece's end is a vertex, in order", what));
    double worst = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
        worst = std::max(worst, distanceToPieces(got[i].first, got[i].second, pieces));
        if (i + 1 < got.size()) {
            worst = std::max(worst, distanceToPieces((got[i].first + got[i + 1].first) / 2.0, (got[i].second + got[i + 1].second) / 2.0, pieces));
        }
    }
    checks.expect(worst <= 1.0 + 0.3, std::format("{}: no vertex or edge middle is more than a unit off the curve (worst {:.3f})", what, worst));
}

struct OperatorCase {
    std::string        name;
    Cs                 glyph;
    std::vector<Piece> pieces;
};

/// `100 100 rmoveto`, the operands, the operator, `endchar`.
[[nodiscard]] Cs from100(const std::function<void(Cs&)>& body) {
    Cs cs;
    cs.ns(100, 100).op(rmoveto);
    body(cs);
    cs.op(endchar);
    return cs;
}

[[nodiscard]] std::vector<OperatorCase> operatorCases() {
    std::vector<OperatorCase> cases;
    const auto add = [&](std::string name, std::function<void(Cs&)> body, std::vector<Piece> pieces) {
        cases.push_back({std::move(name), from100(body), std::move(pieces)});
    };
    add("rlineto", [](Cs& c) { c.ns(10, 20, 30, 40).op(rlineto); }, {{{100, 100}, {110, 120}}, {{110, 120}, {140, 160}}});
    add("hlineto", [](Cs& c) { c.ns(10, 20, 30).op(hlineto); }, {{{100, 100}, {110, 100}}, {{110, 100}, {110, 120}}, {{110, 120}, {140, 120}}});
    add("vlineto", [](Cs& c) { c.ns(10, 20, 30).op(vlineto); }, {{{100, 100}, {100, 110}}, {{100, 110}, {120, 110}}, {{120, 110}, {120, 140}}});
    add("rrcurveto, two curves", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 5, 5, 5, 5, 5, 5).op(rrcurveto); },
        {{{100, 100}, {110, 120}, {140, 160}, {190, 220}}, {{190, 220}, {195, 225}, {200, 230}, {205, 235}}});
    add("hhcurveto", [](Cs& c) { c.ns(20, 30, 40, 50).op(hhcurveto); }, {{{100, 100}, {120, 100}, {150, 140}, {200, 140}}});
    add("hhcurveto with a first dy", [](Cs& c) { c.ns(7, 20, 30, 40, 50).op(hhcurveto); }, {{{100, 100}, {120, 107}, {150, 147}, {200, 147}}});
    add("hhcurveto, two curves", [](Cs& c) { c.ns(20, 30, 40, 50, 60, 70, 80, 90).op(hhcurveto); },
        {{{100, 100}, {120, 100}, {150, 140}, {200, 140}}, {{200, 140}, {260, 140}, {330, 220}, {420, 220}}});
    add("vvcurveto", [](Cs& c) { c.ns(20, 30, 40, 50).op(vvcurveto); }, {{{100, 100}, {100, 120}, {130, 160}, {130, 210}}});
    add("vvcurveto with a first dx", [](Cs& c) { c.ns(7, 20, 30, 40, 50).op(vvcurveto); }, {{{100, 100}, {107, 120}, {137, 160}, {137, 210}}});
    add("hvcurveto", [](Cs& c) { c.ns(10, 20, 30, 40).op(hvcurveto); }, {{{100, 100}, {110, 100}, {130, 130}, {130, 170}}});
    add("hvcurveto with a last dx", [](Cs& c) { c.ns(10, 20, 30, 40, 5).op(hvcurveto); }, {{{100, 100}, {110, 100}, {130, 130}, {135, 170}}});
    add("hvcurveto, two curves", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80).op(hvcurveto); },
        {{{100, 100}, {110, 100}, {130, 130}, {130, 170}}, {{130, 170}, {130, 220}, {190, 290}, {270, 290}}});
    add("hvcurveto, two curves and a last dy", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80, 9).op(hvcurveto); },
        {{{100, 100}, {110, 100}, {130, 130}, {130, 170}}, {{130, 170}, {130, 220}, {190, 290}, {270, 299}}});
    add("vhcurveto", [](Cs& c) { c.ns(10, 20, 30, 40).op(vhcurveto); }, {{{100, 100}, {100, 110}, {120, 140}, {160, 140}}});
    add("vhcurveto with a last dy", [](Cs& c) { c.ns(10, 20, 30, 40, 5).op(vhcurveto); }, {{{100, 100}, {100, 110}, {120, 140}, {160, 145}}});
    add("vhcurveto, two curves", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80).op(vhcurveto); },
        {{{100, 100}, {100, 110}, {120, 140}, {160, 140}}, {{160, 140}, {210, 140}, {270, 210}, {270, 290}}});
    add("rcurveline", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80).op(rcurveline); },
        {{{100, 100}, {110, 120}, {140, 160}, {190, 220}}, {{190, 220}, {260, 300}}});
    add("rlinecurve", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80).op(rlinecurve); },
        {{{100, 100}, {110, 120}}, {{110, 120}, {140, 160}, {190, 220}, {260, 300}}});
    add("hflex", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70).op2(hflex); },
        {{{100, 100}, {110, 100}, {130, 130}, {170, 130}}, {{170, 130}, {220, 130}, {280, 100}, {350, 100}}});
    add("flex", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 50).op2(flex); },
        {{{100, 100}, {110, 120}, {140, 160}, {190, 220}}, {{190, 220}, {260, 300}, {350, 400}, {460, 520}}});
    add("hflex1", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80, 90).op2(hflex1); },
        {{{100, 100}, {110, 120}, {140, 160}, {190, 160}}, {{190, 160}, {250, 160}, {320, 240}, {410, 100}}});
    add("flex1, last point set on the vertical", [](Cs& c) { c.ns(10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 5).op2(flex1); },
        {{{100, 100}, {110, 120}, {140, 160}, {190, 220}}, {{190, 220}, {260, 300}, {350, 400}, {100, 405}}});
    add("flex1, last point set on the horizontal", [](Cs& c) { c.ns(100, 10, 100, 10, 100, 10, 100, 10, 100, 10, 7).op2(flex1); },
        {{{100, 100}, {200, 110}, {300, 120}, {400, 130}}, {{400, 130}, {500, 140}, {600, 150}, {607, 100}}});
    return cases;
}

const mdux::spec::Register operatorForms{
    "Each path operator draws the outline its definition gives, curves flattened to within a font unit of the cubic", "evidence-unit", [] {
        return speclab::Test("cff-path-operators")
            .Given("a charstring per path operator, from (100,100), and the cubics its definition gives by hand", [] {})
            .When("each is interpreted", [] {})
            .Then("the outline passes through every piece's end and stays within a unit of it",
                  [] {
                      mdux::spec::Checks checks;
                      for (const OperatorCase& c : operatorCases()) {
                          const auto glyph = runGlyph(c.glyph);
                          Assertions::require(glyph.has_value(), "{} interprets: {}", c.name, glyph.has_value() ? "" : std::string{cff::describe(glyph.error())});
                          expectOutline(checks, c.name, pointsOf(*glyph), c.pieces);
                          checks.expect(glyph->contourEnds.size() == 1 && glyph->contourEnds[0] == glyph->points.size() - 1, c.name + ": one contour");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register straightCubics{
    "A cubic whose control points lie on its chord is one segment, and the same outline written two ways is the same points", "evidence-unit", [] {
        return speclab::Test("cff-straight-and-equivalent")
            .Given("a square by hlineto and by rlineto, and a triangle whose sides are cubics on their chords", [] {})
            .When("each is interpreted", [] {})
            .Then("the squares are identical and the cubics add one vertex each",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         byH = runGlyph(square());
                      Cs                 byR;
                      byR.ns(0, 0).op(rmoveto).ns(500, 0, 0, 500, -500, 0).op(rlineto).op(endchar);
                      const auto byRResult = runGlyph(byR);
                      Assertions::require(byH.has_value() && byRResult.has_value(), "both squares interpret");
                      checks.expect(pointsOf(*byH) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), "the square is its four corners");
                      checks.expect(pointsOf(*byH) == pointsOf(*byRResult), "the same square, two operators, the same points");
                      checks.expect(byH->contourEnds == std::vector<std::uint16_t>{3}, "the contour ends at its last corner");

                      Cs triangle;
                      triangle.ns(0, 0).op(rmoveto).ns(100, 0, 100, 0, 100, 0).op(rrcurveto).ns(0, 100, 0, 100, 0, 100).op(rrcurveto).ns(-300, -300).op(rlineto).op(endchar);
                      const auto tri = runGlyph(triangle);
                      Assertions::require(tri.has_value(), "the triangle interprets");
                      checks.expect(pointsOf(*tri) == (Points{{0, 0}, {300, 0}, {300, 300}}), "straight cubics emit their ends only, and the closing point is not repeated");

                      // The same outline from the same bytes, twice.
                      checks.expect(pointsOf(*runGlyph(square())) == pointsOf(*byH), "interpretation is repeatable");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Widths, hints and masks
// ---------------------------------------------------------------------------

const mdux::spec::Register widthsAndHints{
    "A CFF glyph's width is read only where the first stack-clearing operator allows it, and hint masks are sized by the stems declared", "evidence-unit", [] {
        return speclab::Test("cff-widths-and-hints")
            .Given("squares whose first operator is each of the stack-clearing ones, with and without a width, and masks over 1, 8 and 9 stems", [] {})
            .When("each is interpreted", [] {})
            .Then("all draw the same square, and a width where none is allowed is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const Points       wanted{{0, 0}, {500, 0}, {500, 500}, {0, 500}};
                      const auto         draws = [&](std::string_view what, const Cs& cs) {
                          const auto glyph = runGlyph(cs);
                          checks.expect(glyph.has_value() && pointsOf(*glyph) == wanted,
                                        std::format("{}: {}", what, glyph.has_value() ? "the square" : std::string{cff::describe(glyph.error())}));
                      };
                      const auto tail = [](Cs& cs) { cs.ns(500, 500, -500).op(hlineto).op(endchar); };
                      {
                          Cs cs;
                          cs.ns(50, 0, 0).op(rmoveto);
                          tail(cs);
                          draws("width before rmoveto", cs);
                      }
                      {
                          Cs cs;
                          cs.ns(50, 0).op(hmoveto);
                          tail(cs);
                          draws("width before hmoveto", cs);
                      }
                      {
                          Cs cs;
                          cs.ns(50, 0).op(vmoveto);
                          tail(cs);
                          draws("width before vmoveto", cs);
                      }
                      for (const auto& [what, stem] : std::vector<std::pair<std::string_view, std::uint8_t>>{{"hstem", hstem}, {"vstem", vstem}, {"hstemhm", hstemhm}, {"vstemhm", vstemhm}}) {
                          Cs cs;
                          cs.ns(50, 10, 20).op(stem).ns(0, 0).op(rmoveto);
                          tail(cs);
                          draws(std::format("width before {}", what), cs);
                          Cs bare;
                          bare.ns(10, 20).op(stem).ns(0, 0).op(rmoveto);
                          tail(bare);
                          draws(std::format("no width before {}", what), bare);
                      }
                      {
                          Cs cs;
                          cs.ns(50, 10, 20).op(hstemhm).op(hintmask).raw({0x80}).ns(0, 0).op(rmoveto);
                          tail(cs);
                          draws("width, one stem, a one byte mask", cs);
                      }
                      {
                          Cs cs;
                          cs.ns(50, 10, 20, 30, 40).op(hintmask).raw({0xC0}).ns(0, 0).op(rmoveto);
                          tail(cs);
                          draws("width and two implicit vstems before a mask", cs);
                      }
                      {
                          Cs cs;
                          cs.ns(10, 20, 30, 40).op(cntrmask).raw({0xC0}).ns(0, 0).op(rmoveto);
                          tail(cs);
                          draws("no width, two implicit stems before a counter mask", cs);
                      }
                      for (const auto& [stems, maskBytes] : std::vector<std::pair<int, int>>{{8, 1}, {9, 2}, {16, 2}, {17, 3}}) {
                          Cs cs;
                          for (int i = 0; i < stems; ++i) {
                              cs.ns(i * 10, 5);
                          }
                          cs.op(hstemhm);
                          cs.op(hintmask);
                          for (int i = 0; i < maskBytes; ++i) {
                              cs.raw({0xFF});
                          }
                          cs.ns(0, 0).op(rmoveto);
                          tail(cs);
                          if (stems * 2 <= static_cast<int>(cff::maxStackCff)) {
                              draws(std::format("{} stems take a {} byte mask", stems, maskBytes), cs);
                          }
                      }
                      {
                          Cs cs;
                          cs.ns(50).op(endchar);
                          const auto empty = runGlyph(cs);
                          checks.expect(empty.has_value() && empty->points.empty() && empty->contourEnds.empty(), "an empty glyph with a width has no points");
                          const auto bare = runGlyph(Cs{}.op(endchar));
                          checks.expect(bare.has_value() && bare->points.empty(), "an empty glyph without one has none either");
                      }
                      // A moveto alone draws nothing; a line back and forth encloses nothing.
                      {
                          Cs cs;
                          cs.ns(10, 10).op(rmoveto).ns(20, 20).op(rmoveto).op(endchar);
                          const auto moves = runGlyph(cs);
                          checks.expect(moves.has_value() && moves->points.empty(), "movetos alone leave no contour");
                          Cs line;
                          line.ns(10, 10).op(rmoveto).ns(50, 0, -50, 0).op(rlineto).op(endchar);
                          const auto flat = runGlyph(line);
                          checks.expect(flat.has_value() && flat->points.empty(), "a contour that encloses no area is dropped");
                      }
                      // Two contours, the second after a moveto.
                      {
                          Cs cs;
                          cs.ns(0, 0).op(rmoveto).ns(100, 100, -100).op(hlineto).ns(200, 0).op(rmoveto).ns(100, 100, -100).op(hlineto).op(endchar);
                          const auto two = runGlyph(cs);
                          checks.expect(two.has_value() && two->contourEnds == std::vector<std::uint16_t>{3, 7}, "a moveto closes one contour and starts the next");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Subroutines
// ---------------------------------------------------------------------------

/// A subroutine that draws the square's three sides.
[[nodiscard]] Cs squareSides() {
    Cs cs;
    cs.ns(500, 500, -500).op(hlineto).op(ret);
    return cs;
}

const mdux::spec::Register subroutineForms{
    "Local and global subroutines are numbered from their bias, nest to the declared depth, and may end a glyph", "evidence-unit", [] {
        return speclab::Test("cff-subroutines")
            .Given("glyphs calling local and global subroutines, an INDEX of 1240 whose bias changes, and chains of subroutines", [] {})
            .When("each is interpreted", [] {})
            .Then("the square is drawn at the declared depth and refused one past it",
                  [] {
                      mdux::spec::Checks checks;
                      const Points       wanted{{0, 0}, {500, 0}, {500, 500}, {0, 500}};
                      Cs                 viaLocal;
                      viaLocal.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar);
                      const auto local = runGlyph(viaLocal, false, {squareSides()});
                      checks.expect(local.has_value() && pointsOf(*local) == wanted, "a local subroutine, number -107 with a bias of 107");
                      Cs viaGlobal;
                      viaGlobal.ns(0, 0).op(rmoveto).n(-107).op(callgsubr).op(endchar);
                      const auto global = runGlyph(viaGlobal, false, {}, {squareSides()});
                      checks.expect(global.has_value() && pointsOf(*global) == wanted, "a global subroutine, the same");

                      // 1240 subroutines: the bias is 1131, so subroutine 5 is operand 5 - 1131.
                      std::vector<Cs> many(1240, Cs{}.op(ret));
                      many[5] = squareSides();
                      Cs viaBias;
                      viaBias.ns(0, 0).op(rmoveto).n(5 - 1131).op(callsubr).op(endchar);
                      const auto biased = runGlyph(viaBias, false, many);
                      checks.expect(biased.has_value() && pointsOf(*biased) == wanted, "1240 subroutines are numbered from bias 1131");
                      Cs lastOne;
                      lastOne.ns(0, 0).op(rmoveto).n(1239 - 1131).op(callsubr).op(endchar);
                      many[1239] = squareSides();
                      checks.expect(runGlyph(lastOne, false, many).has_value(), "the last subroutine of 1240 is reachable");
                      Cs pastEnd;
                      pastEnd.ns(0, 0).op(rmoveto).n(1240 - 1131).op(callsubr).op(endchar);
                      const auto past = runGlyph(pastEnd, false, many);
                      checks.expect(!past.has_value() && past.error() == CffError::SubrIndexOutOfRange, "one past the INDEX is refused");
                      std::vector<Cs> few(108, Cs{}.op(ret));
                      few[107] = squareSides();
                      Cs atBias;
                      atBias.ns(0, 0).op(rmoveto).n(0).op(callsubr).op(endchar);
                      checks.expect(runGlyph(atBias, false, few).has_value(), "108 subroutines are numbered from bias 107, operand 0 being the 108th");

                      // A subroutine may end the glyph.
                      Cs endsGlyph;
                      endsGlyph.ns(500, 500, -500).op(hlineto).op(endchar);
                      Cs byEnd;
                      byEnd.ns(0, 0).op(rmoveto).n(-107).op(callsubr);
                      const auto ended = runGlyph(byEnd, false, {endsGlyph});
                      checks.expect(ended.has_value() && pointsOf(*ended) == wanted, "endchar inside a subroutine ends the glyph");

                      // Chains: s_i calls s_{i+1}, the last returns. Ten nested calls are the bound.
                      const auto chain = [&](std::size_t length) {
                          std::vector<Cs> subrs;
                          for (std::size_t i = 0; i < length; ++i) {
                              Cs cs;
                              if (i + 1 < length) {
                                  cs.n(static_cast<int>(i + 1) - 107).op(callsubr);
                              } else {
                                  cs.ns(500, 500, -500).op(hlineto);
                              }
                              cs.op(ret);
                              subrs.push_back(cs);
                          }
                          Cs glyph;
                          glyph.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar);
                          return runGlyph(glyph, false, subrs);
                      };
                      const auto ten = chain(cff::maxSubrDepth);
                      checks.expect(ten.has_value() && pointsOf(*ten) == wanted, "ten nested subroutines draw the square");
                      const auto eleven = chain(cff::maxSubrDepth + 1);
                      checks.expect(!eleven.has_value() && eleven.error() == CffError::SubrDepthExceeded, "eleven are refused");

                      Cs recursive;
                      recursive.n(-107).op(callsubr).op(ret);
                      Cs entry;
                      entry.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar);
                      const auto loop = runGlyph(entry, false, {recursive});
                      checks.expect(!loop.has_value() && loop.error() == CffError::SubrDepthExceeded, "a subroutine calling itself ends at the depth bound, not in a loop");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register subroutineBudgets{
    "A subroutine tree that fans out, or a subroutine with an empty body called without end, is charged per call and refused", "evidence-unit", [] {
        return speclab::Test("cff-subroutine-budgets")
            .Given("ten levels of subroutines each calling the next twenty times, and a glyph that calls an empty subroutine a million times", [] {})
            .When("each is interpreted", [] {})
            .Then("both end in StepBudgetExceeded rather than a hang",
                  [] {
                      mdux::spec::Checks checks;
                      std::vector<Cs>    levels;
                      for (int i = 0; i < 10; ++i) {
                          Cs cs;
                          if (i < 9) {
                              for (int k = 0; k < 20; ++k) {
                                  cs.n(i + 1 - 107).op(callsubr);
                              }
                          }
                          cs.op(ret);
                          levels.push_back(cs);
                      }
                      Cs fan;
                      fan.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar);
                      const auto exploded = runGlyph(fan, false, levels);
                      checks.expect(!exploded.has_value() && exploded.error() == CffError::StepBudgetExceeded, "20^9 calls are refused at the step budget");

                      // An empty body is charged by its calls: 'return' is one byte, the call two, and none of it draws.
                      Spec spec;
                      spec.offSize = 4;
                      Cs many;
                      many.ns(0, 0).op(rmoveto);
                      for (int i = 0; i < 400000; ++i) {
                          many.n(-107).op(callsubr);
                      }
                      many.op(endchar);
                      spec.glyphs      = {many};
                      spec.fds[0].subrs = {Cs{}.op(ret)};
                      const Built built = build(spec);
                      const auto  font  = parseBuilt(built);
                      Assertions::require(font.has_value(), "the glyph parses");
                      const auto glyph = cff::glyph(*font, 0);
                      checks.expect(!glyph.has_value() && glyph.error() == CffError::StepBudgetExceeded, "a million empty calls are refused");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// The refusals. One corpus, so the last case can say every CffError has a case.
// ---------------------------------------------------------------------------

using Axis = std::array<int, 3>;  ///< start, peak, end of one axis of a region, as F2Dot14 integers

/// A store of one item data whose row names `refs` of the listed regions; each region is its axes' triples.
[[nodiscard]] Bytes regionStore(const std::vector<std::vector<Axis>>& regions, const std::vector<int>& refs) {
    const std::size_t axes = regions.empty() ? 0 : regions.front().size();
    Bytes             list;
    u16(list, static_cast<std::uint32_t>(axes));
    u16(list, static_cast<std::uint32_t>(regions.size()));
    for (const auto& region : regions) {
        for (const Axis& axis : region) {
            for (const int v : axis) {
                u16(list, static_cast<std::uint32_t>(v) & 0xFFFFU);
            }
        }
    }
    Bytes data;
    u16(data, 0);
    u16(data, 0);
    u16(data, static_cast<std::uint32_t>(refs.size()));
    for (const int r : refs) {
        u16(data, static_cast<std::uint32_t>(r));
    }
    Bytes body;
    u16(body, 1);
    u32(body, 12);  // the region list follows the one item data offset
    u16(body, 1);
    u32(body, static_cast<std::uint32_t>(12 + list.size()));
    append(body, list);
    append(body, data);
    Bytes out;
    u16(out, static_cast<std::uint32_t>(body.size()));
    append(out, body);
    return out;
}

struct Refusal {
    std::string                           what;
    CffError                              expected;
    std::function<std::optional<CffError>()> run;  ///< the error the case produces, or nullopt when it succeeds
};

[[nodiscard]] std::optional<CffError> glyphError(const Cs& cs, bool cff2 = false, std::vector<Cs> locals = {}, std::vector<Cs> globals = {},
                                                 const Bytes& store = {}, Bytes privateExtra = {}) {
    const auto result = runGlyph(cs, cff2, std::move(locals), std::move(globals), store, std::move(privateExtra));
    return result.has_value() ? std::nullopt : std::optional{result.error()};
}

[[nodiscard]] std::optional<CffError> tableError(const Built& built, bool cff2 = false, std::uint16_t glyphs = 1, std::uint16_t upem = 1000) {
    const auto result = parseBuilt(built, cff2, glyphs, upem);
    return result.has_value() ? std::nullopt : std::optional{result.error()};
}

[[nodiscard]] std::optional<CffError> tableError(const Bytes& bytes, bool cff2 = false, std::uint16_t glyphs = 1, std::uint16_t upem = 1000) {
    const auto result = cff::parse(asBytes(bytes), cff2 ? cff::Flavour::Cff2 : cff::Flavour::Cff, glyphs, upem);
    return result.has_value() ? std::nullopt : std::optional{result.error()};
}

[[nodiscard]] Spec basic(bool cff2 = false) {
    Spec spec;
    spec.cff2   = cff2;
    spec.glyphs = {square()};
    return spec;
}

[[nodiscard]] Bytes patched(Built built, const std::function<void(Bytes&, const Built&)>& edit) {
    Bytes copy = built.bytes;
    edit(copy, built);
    return copy;
}

/// A CID-keyed font of three glyphs over two Font DICTs; glyph 1 is in the first, glyph 2 in the second.
[[nodiscard]] Spec cidSpec() {
    Spec spec;
    spec.cid    = true;
    spec.glyphs = {Cs{}.op(endchar), Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar), Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar)};
    Cs a;
    a.ns(500, 500, -500).op(hlineto).op(ret);
    Cs b;
    b.ns(300, 300, -300).op(hlineto).op(ret);
    spec.fds = {Fd{.subrs = {a}}, Fd{.subrs = {b}}};
    spec.fdOfGlyph = {0, 0, 1};
    return spec;
}

[[nodiscard]] std::vector<Refusal> refusals() {
    std::vector<Refusal> out;
    const auto           add = [&](std::string what, CffError expected, std::function<std::optional<CffError>()> run) {
        out.push_back({std::move(what), expected, std::move(run)});
    };
    const auto glyph = [&](std::string what, CffError expected, Cs cs) { add(std::move(what), expected, [cs] { return glyphError(cs); }); };
    const auto in2   = [&](std::string what, CffError expected, Cs cs) { add(std::move(what), expected, [cs] { return glyphError(cs, true); }); };
    const auto many  = [](int count, int value = 1) {
        Cs cs;
        for (int i = 0; i < count; ++i) {
            cs.n(value);
        }
        return cs;
    };

    // ---- operators ----
    glyph("add (an arithmetic operator)", CffError::CharstringOperatorUnsupported, Cs{}.ns(1, 2).op2(10).op(endchar));
    glyph("dotsection", CffError::CharstringOperatorUnsupported, Cs{}.op2(0).op(endchar));
    glyph("an unknown escape", CffError::CharstringOperatorUnsupported, Cs{}.op2(99).op(endchar));
    glyph("closepath of Type 1", CffError::CharstringOperatorUnsupported, Cs{}.op(9));
    glyph("hsbw of Type 1", CffError::CharstringOperatorUnsupported, Cs{}.op(13));
    glyph("a reserved operator", CffError::CharstringOperatorUnsupported, Cs{}.op(17));
    glyph("operator 0", CffError::CharstringOperatorUnsupported, Cs{}.op(0));
    glyph("vsindex in CFF", CffError::CharstringOperatorUnsupported, Cs{}.n(0).op(vsindex).op(endchar));
    glyph("blend in CFF", CffError::CharstringOperatorUnsupported, Cs{}.n(1).op(blend).op(endchar));
    in2("endchar in CFF2", CffError::CharstringOperatorUnsupported, Cs{}.op(endchar));
    glyph("seac with four arguments", CffError::SeacUnsupported, Cs{}.ns(10, 20, 65, 66).op(endchar));
    glyph("seac with a width and four arguments", CffError::SeacUnsupported, Cs{}.ns(50, 10, 20, 65, 66).op(endchar));
    glyph("a fractional operand", CffError::FractionalOperand, Cs{}.ns(0, 0).op(rmoveto).raw({255, 0, 1, 0x80, 0}).op(endchar));
    glyph("a fraction of one sixty-fifth thousandth", CffError::FractionalOperand, Cs{}.raw({255, 0, 0, 0, 1}).op(endchar));
    add("a type 1 charstring font", CffError::CharstringTypeUnsupported, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({1}, esc2(6)));
        return tableError(build(spec));
    });
    add("a stroked font", CffError::PaintTypeUnsupported, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({1}, esc2(5)));
        return tableError(build(spec));
    });
    add("a synthetic font", CffError::SyntheticFontUnsupported, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({0}, esc2(20)));
        return tableError(build(spec));
    });
    add("a Top DICT operator outside the set", CffError::DictOperatorUnknown, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({1}, esc2(99)));
        return tableError(build(spec));
    });
    add("a Private DICT operator outside the set", CffError::DictOperatorUnknown, [] {
        Spec spec = basic();
        append(spec.fds[0].privateExtra, entry({1}, esc2(99)));
        return tableError(build(spec));
    });
    add("a CFF2 Top DICT with a CFF operator", CffError::DictOperatorUnknown, [] {
        Spec spec = basic(true);
        append(spec.topExtra, entry({1}, 15));
        return tableError(build(spec), true);
    });
    add("a CIDFontType other than 0", CffError::CharstringTypeUnsupported, [] {
        Spec spec = cidSpec();
        append(spec.topExtra, entry({2}, esc2(33)));
        return tableError(build(spec), false, 3);
    });

    // ---- bounds ----
    glyph("49 operands on the CFF stack", CffError::StackOverflow, many(49));
    in2("514 operands on the CFF2 stack", CffError::StackOverflow, many(514));
    {
        Cs stems;
        for (int block = 0; block < 5; ++block) {
            for (int i = 0; i < 24; ++i) {
                stems.ns(i * 10, 5);
            }
            stems.op(hstemhm);
        }
        stems.op(endchar);
        glyph("120 stems", CffError::StemLimitExceeded, stems);
    }
    add("eleven nested subroutines", CffError::SubrDepthExceeded, [] {
        std::vector<Cs> subrs;
        for (int i = 0; i < 11; ++i) {
            subrs.push_back(i < 10 ? Cs{}.n(i + 1 - 107).op(callsubr).op(ret) : Cs{}.op(ret));
        }
        return glyphError(Cs{}.n(-107).op(callsubr).op(endchar), false, subrs);
    });
    add("20^9 subroutine calls", CffError::StepBudgetExceeded, [] {
        std::vector<Cs> levels;
        for (int i = 0; i < 10; ++i) {
            Cs cs;
            for (int k = 0; i < 9 && k < 20; ++k) {
                cs.n(i + 1 - 107).op(callsubr);
            }
            levels.push_back(cs.op(ret));
        }
        return glyphError(Cs{}.n(-107).op(callsubr).op(endchar), false, levels);
    });
    add("more flattened points than a glyph may hold", CffError::PointBudgetExceeded, [] {
        Spec spec;
        spec.offSize = 3;
        Cs cs;
        cs.ns(0, 0).op(rmoveto);
        for (int i = 0; i < 1400; ++i) {
            for (int k = 0; k < 12; ++k) {
                cs.ns(1, 0, -1, 0);  // 48 operands: 24 edges that go out and come back
            }
            cs.op(rlineto);
        }
        cs.op(endchar);
        spec.glyphs = {cs};
        const Built built = build(spec);
        const auto  font  = parseBuilt(built);
        if (!font.has_value()) {
            return std::optional{font.error()};
        }
        const auto drawn = cff::glyph(*font, 0);
        return drawn.has_value() ? std::nullopt : std::optional{drawn.error()};
    });
    glyph("a point past the int16 range", CffError::CoordinateOverflow, Cs{}.n(30000).op(hmoveto).n(30000).op(hlineto).op(endchar));
    glyph("a point below the int16 range", CffError::CoordinateOverflow, Cs{}.n(-30000).op(hmoveto).n(-30000).op(hlineto).op(endchar));
    glyph("a control point past the range", CffError::CoordinateOverflow, Cs{}.n(30000).op(hmoveto).ns(0, 0, 0, 0, 9000, 0).op(rrcurveto).op(endchar));
    glyph("a cubic that needs a tenth halving", CffError::CurveNotFlat,
          Cs{}.ns(-32768, -32768).op(rmoveto).ns(32767, 32767, -32767, -32767, 32767, 0).op(rrcurveto).op(endchar));
    add("a DICT with 49 operands", CffError::DictTooLarge, [] {
        Spec spec = basic();
        for (int i = 0; i < 49; ++i) {
            spec.topExtra.push_back(0x8B);
        }
        spec.topExtra.push_back(0);
        return tableError(build(spec));
    });
    add("a CFF2 Private DICT of 1025 blends", CffError::DictTooLarge, [] {
        Spec spec = basic(true);
        for (int i = 0; i < 1025; ++i) {
            spec.fds[0].privateExtra.push_back(0x8B);
            spec.fds[0].privateExtra.push_back(23);
        }
        return tableError(build(spec), true);
    });
    add("an INDEX of 65537 entries", CffError::IndexTooLarge, [] {
        const auto built = build(basic(true));
        Bytes      bytes = built.bytes;
        bytes[built.globalSubrs]     = 0;
        bytes[built.globalSubrs + 1] = 1;
        bytes[built.globalSubrs + 2] = 0;
        bytes[built.globalSubrs + 3] = 1;  // 65537
        return tableError(bytes, true);
    });
    add("257 Font DICTs", CffError::IndexTooLarge, [] {
        Spec spec = cidSpec();
        spec.fds.assign(257, Fd{});
        return tableError(build(spec), false, 3);
    });
    add("a variation store whose item data name 96000 regions", CffError::VariationBudgetExceeded, [] {
        Spec spec = basic(true);
        spec.variationStore = variationStore(3000, 32, 32, 1);
        return tableError(build(spec), true);
    });

    // ---- structure: the header and INDEX ----
    add("a table of two bytes", CffError::TruncatedHeader, [] { return tableError(Bytes{1, 0}); });
    add("a CFF2 Top DICT length past the table", CffError::TruncatedHeader, [] {
        const auto built = build(basic(true));
        return tableError(patched(built, [](Bytes& b, const Built&) { b[3] = 0xFF; b[4] = 0xFF; }), true);
    });
    add("major version 2 in a 'CFF ' table", CffError::UnsupportedVersion, [] { return tableError(patched(build(basic()), [](Bytes& b, const Built&) { b[0] = 2; })); });
    add("major version 1 in a 'CFF2' table", CffError::UnsupportedVersion, [] { return tableError(patched(build(basic(true)), [](Bytes& b, const Built&) { b[0] = 1; }), true); });
    add("a minor version of 1", CffError::UnsupportedVersion, [] { return tableError(patched(build(basic()), [](Bytes& b, const Built&) { b[1] = 1; })); });
    add("a header size of 3", CffError::BadHeaderSize, [] { return tableError(patched(build(basic()), [](Bytes& b, const Built&) { b[2] = 3; })); });
    add("a header size past the table", CffError::BadHeaderSize, [] {
        const auto built = build(basic());
        Assertions::require(built.bytes.size() < 250, "the table is short enough for the test");
        return tableError(patched(built, [](Bytes& b, const Built&) { b[2] = 0xFF; }));
    });
    add("a header offSize of 0", CffError::BadOffsetSize, [] { return tableError(patched(build(basic()), [](Bytes& b, const Built&) { b[3] = 0; })); });
    add("an INDEX offSize of 5", CffError::BadOffsetSize, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { b[built.nameIndex + 2] = 5; }));
    });
    add("an INDEX offSize of 0", CffError::BadOffsetSize, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { b[built.charStrings + 2] = 0; }));
    });
    add("an INDEX of 65535 entries in a table of a hundred bytes", CffError::IndexTruncated, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { b[built.nameIndex] = 0xFF; b[built.nameIndex + 1] = 0xFF; }));
    });
    add("an INDEX whose data is cut off", CffError::IndexTruncated, [] {
        Bytes bytes = build(basic()).bytes;
        bytes.resize(bytes.size() - 4);
        return tableError(bytes);
    });
    add("an INDEX whose first offset is 2", CffError::IndexOffsetsInvalid, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { b[built.charStrings + 4] = 2; }));
    });
    add("an INDEX whose offsets decrease", CffError::IndexOffsetsInvalid, [] {
        Spec spec = basic();
        spec.glyphs = {square(), square()};
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { b[built.charStrings + 5] = 0; b[built.charStrings + 6] = 0; }), false, 2);
    });
    add("an INDEX whose last offset is past the table", CffError::IndexTruncated, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { b[built.charStrings + 5] = 0xFF; b[built.charStrings + 6] = 0xFF; }));
    });
    add("two names in the Name INDEX", CffError::TopDictCount, [] {
        Spec spec = basic();
        spec.names = 2;
        return tableError(build(spec));
    });

    // ---- structure: DICTs ----
    add("a DICT operand cut short", CffError::DictTruncated, [] {
        Spec spec = basic();
        spec.topExtra = {29, 0, 0};
        return tableError(build(spec));
    });
    add("a DICT ending in operands", CffError::DictTruncated, [] {
        Spec spec = basic();
        spec.topExtra = {0x8B};
        return tableError(build(spec));
    });
    add("a DICT operator cut short", CffError::DictTruncated, [] {
        Spec spec = basic();
        spec.topExtra = {12};
        return tableError(build(spec));
    });
    add("a reserved DICT byte", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = {31};
        return tableError(build(spec));
    });
    add("a reserved real nibble", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = {30, 0x1D, 0xFF, 0};
        return tableError(build(spec));
    });
    add("a real with no digits", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = {30, 0xFF, 0};
        return tableError(build(spec));
    });
    add("a real of ten significant digits", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = {30, 0x12, 0x34, 0x56, 0x78, 0x90, 0xFF, 0};
        return tableError(build(spec));
    });
    add("a real that never ends", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = Bytes(30, 0x11);
        spec.topExtra.insert(spec.topExtra.begin(), 30);
        return tableError(build(spec));
    });
    add("a real with two points", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = {30, 0x1A, 0x1A, 0x1F, 0};
        return tableError(build(spec));
    });
    add("a real where an offset is wanted", CffError::DictBadOperand, [] {
        Spec spec = basic();
        spec.topExtra = real("1.5");
        spec.topExtra.push_back(15);
        return tableError(build(spec));
    });
    add("an operator stated twice", CffError::DictDuplicateOperator, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({1}, 17));
        return tableError(build(spec));
    });
    add("an operator with no operand", CffError::DictOperandCount, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({}, 15));
        return tableError(build(spec));
    });
    add("a font matrix of five numbers", CffError::DictOperandCount, [] {
        Spec spec = basic();
        for (const std::string_view v : {"0.001", "0", "0", "0.001", "0"}) {
            append(spec.topExtra, real(v));
        }
        spec.topExtra.push_back(12);
        spec.topExtra.push_back(7);
        return tableError(build(spec));
    });

    // ---- structure: the table's parts ----
    add("no CharStrings", CffError::MissingCharStrings, [] {
        Spec spec = basic();
        spec.omitCharStrings = true;
        return tableError(build(spec));
    });
    add("a CharStrings INDEX of one glyph for two", CffError::GlyphCountMismatch, [] { return tableError(build(basic()), false, 2); });
    add("a CharStrings offset past the table", CffError::OffsetOutOfTable, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { patch(b, built.charStringsOperand, 1000000); }));
    });
    add("a CharStrings offset of 0", CffError::OffsetOutOfTable, [] {
        return tableError(patched(build(basic()), [](Bytes& b, const Built& built) { patch(b, built.charStringsOperand, 0); }));
    });
    add("a charset offset past the table", CffError::OffsetOutOfTable, [] {
        Spec spec = basic();
        spec.customCharset = true;
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { patch(b, built.charsetOperand, 1000000); }));
    });
    add("a Private DICT past the table", CffError::OffsetOutOfTable, [] {
        Spec spec = basic();
        append(spec.fds[0].privateExtra, entry({0}, 6));
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { patch(b, built.privateOperand + 5, 1000000); }));
    });
    add("a Private size past the table", CffError::OffsetOutOfTable, [] {
        Spec spec = basic();
        append(spec.fds[0].privateExtra, entry({0}, 6));
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { patch(b, built.privateOperand, 1000000); }));
    });
    add("a Subrs offset of 0", CffError::OffsetOutOfTable, [] {
        Spec spec = basic();
        spec.fds[0].subrs = {Cs{}.op(ret)};
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { patch(b, built.privates[0] + 1, 0); }));
    });
    add("a Subrs offset past the table", CffError::OffsetOutOfTable, [] {
        Spec spec = basic();
        spec.fds[0].subrs = {Cs{}.op(ret)};
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { patch(b, built.privates[0] + 1, 1000000); }));
    });
    add("an FDArray offset past the table", CffError::OffsetOutOfTable, [] {
        return tableError(patched(build(cidSpec()), [](Bytes& b, const Built& built) { patch(b, built.fdArrayOperand, 1000000); }), false, 3);
    });
    add("an FDSelect offset past the table", CffError::OffsetOutOfTable, [] {
        return tableError(patched(build(cidSpec()), [](Bytes& b, const Built& built) { patch(b, built.fdSelectOperand, 1000000); }), false, 3);
    });
    add("a variation store offset past the table", CffError::OffsetOutOfTable, [] {
        Spec spec = basic(true);
        spec.variationStore = variationStore(1, 1);
        return tableError(patched(build(spec), [](Bytes& b, const Built& built) { patch(b, built.storeOperand, 1000000); }), true);
    });

    // ---- structure: the charset ----
    add("230 glyphs under the predefined charset", CffError::MalformedCharset, [] {
        Spec spec;
        spec.glyphs.assign(230, Cs{}.op(endchar));
        return tableError(build(spec), false, 230);
    });
    add("a format 0 charset with too few entries", CffError::MalformedCharset, [] {
        Spec spec = basic();
        spec.glyphs = {Cs{}.op(endchar), Cs{}.op(endchar), Cs{}.op(endchar), Cs{}.op(endchar)};
        spec.customCharset = true;
        spec.charsetBytes  = {0, 0, 1};
        return tableError(build(spec), false, 4);
    });
    add("a format 1 range past the glyphs", CffError::MalformedCharset, [] {
        Spec spec = basic();
        spec.glyphs = {Cs{}.op(endchar), Cs{}.op(endchar), Cs{}.op(endchar)};
        spec.customCharset = true;
        spec.charsetBytes  = {1, 0, 1, 5};
        return tableError(build(spec), false, 3);
    });
    add("a charset format of 7", CffError::MalformedCharset, [] {
        Spec spec = basic();
        spec.customCharset = true;
        spec.charsetBytes  = {7, 0, 0};
        return tableError(build(spec));
    });
    add("a charset naming a string that does not exist", CffError::MalformedCharset, [] {
        Spec spec = basic();
        spec.glyphs = {Cs{}.op(endchar), Cs{}.op(endchar)};
        spec.customCharset = true;
        spec.charsetBytes  = {0, 0xFF, 0xFF};
        return tableError(build(spec), false, 2);
    });
    add("a CID font under a predefined charset", CffError::MalformedCharset, [] {
        return tableError(patched(build(cidSpec()), [](Bytes& b, const Built& built) { patch(b, built.charsetOperand, 0); }), false, 3);
    });

    // ---- structure: Font DICTs and FDSelect ----
    add("a CID font with no Font DICT", CffError::MalformedFontDict, [] {
        Spec spec = cidSpec();
        spec.fds.clear();
        return tableError(build(spec), false, 3);
    });
    add("a CID font with no FDSelect", CffError::MalformedFontDict, [] {
        Spec spec = cidSpec();
        spec.omitFdSelect = true;
        return tableError(build(spec), false, 3);
    });
    add("an FDArray in a font that is not CID-keyed", CffError::MalformedFontDict, [] {
        Spec spec = basic();
        append(spec.topExtra, entry({0}, esc2(36)));
        return tableError(build(spec));
    });
    add("an FDSelect naming a Font DICT that does not exist", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdOfGlyph = {0, 0, 5};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 3 whose sentinel is not the glyph count", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {3, 0, 1, 0, 0, 0, 0, 2};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 3 not starting at glyph 0", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {3, 0, 1, 0, 1, 0, 0, 3};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 3 with ranges out of order", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {3, 0, 3, 0, 0, 0, 0, 2, 1, 0, 1, 0, 0, 3};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 3 naming a missing Font DICT", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {3, 0, 1, 0, 0, 9, 0, 3};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 3 with no ranges", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {3, 0, 0, 0, 3};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 7", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {7, 0, 0};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 4 in a CFF table", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {4, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3};
        return tableError(build(spec), false, 3);
    });
    add("an FDSelect of format 3 cut off by the table's end", CffError::MalformedFdSelect, [] {
        Spec spec = cidSpec();
        spec.fdSelectBytes = {3, 0, 200, 0, 0};
        return tableError(build(spec), false, 3);
    });
    add("several CFF2 Font DICTs and no FDSelect", CffError::MalformedFdSelect, [] {
        Spec spec = basic(true);
        spec.fds = {Fd{}, Fd{}};
        return tableError(build(spec), true);
    });

    // ---- structure: the font matrix ----
    const auto matrix = [&](std::string what, std::initializer_list<std::string_view> values, std::uint16_t upem) {
        const std::vector<std::string_view> held{values};
        add(std::move(what), CffError::FontMatrixMismatch, [held, upem] {
            Spec spec = basic();
            for (const std::string_view v : held) {
                append(spec.topExtra, real(v));
            }
            spec.topExtra.push_back(12);
            spec.topExtra.push_back(7);
            return tableError(build(spec), false, 1, upem);
        });
    };
    matrix("a matrix of 0.0005 under 1000 units", {"0.0005", "0", "0", "0.0005", "0", "0"}, 1000);
    matrix("a matrix with a skew", {"0.001", "0.001", "0", "0.001", "0", "0"}, 1000);
    matrix("a matrix with two scales", {"0.001", "0", "0", "0.002", "0", "0"}, 1000);
    matrix("a matrix that flips", {"-0.001", "0", "0", "-0.001", "0", "0"}, 1000);
    matrix("a matrix with a translation", {"0.001", "0", "0", "0.001", "5", "0"}, 1000);
    matrix("a matrix of zero", {"0", "0", "0", "0", "0", "0"}, 1000);
    add("the default matrix under 2048 units", CffError::FontMatrixMismatch, [] { return tableError(build(basic()), false, 1, 2048); });
    add("a Font DICT matrix on top of the font's", CffError::FontMatrixMismatch, [] {
        Spec spec = cidSpec();
        append(spec.topExtra, matrixEntry({"0.001", "0", "0", "0.001", "0", "0"}));
        spec.fds[0].fontDictExtra = matrixEntry({"0.001", "0", "0", "0.001", "0", "0"});
        return tableError(build(spec), false, 3);
    });

    // ---- structure: the glyph and its charstring ----
    add("a glyph index past the glyphs", CffError::GlyphIndexOutOfRange, [] {
        const Built built = build(basic());
        const auto font = parseBuilt(built);
        const auto got  = cff::glyph(*font, 7);
        return got.has_value() ? std::nullopt : std::optional{got.error()};
    });
    glyph("a number cut short", CffError::CharstringTruncated, Cs{}.raw({28, 1}));
    glyph("a two byte number cut short", CffError::CharstringTruncated, Cs{}.raw({247}));
    glyph("a fixed number cut short", CffError::CharstringTruncated, Cs{}.raw({255, 0, 0}));
    glyph("an escape with nothing after it", CffError::CharstringTruncated, Cs{}.raw({12}));
    {
        Cs cs;
        for (int i = 0; i < 9; ++i) {
            cs.ns(i * 10, 5);
        }
        cs.op(hstemhm).op(hintmask).raw({0xFF});
        glyph("nine stems and a mask of one byte", CffError::CharstringTruncated, cs);
    }
    glyph("a hint mask before any stem", CffError::HintMaskWithoutStems, Cs{}.op(hintmask).raw({0}).op(endchar));
    glyph("rlineto with one operand", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).n(5).op(rlineto).op(endchar));
    glyph("rlineto with three operands", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3).op(rlineto).op(endchar));
    glyph("hlineto with none", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).op(hlineto).op(endchar));
    glyph("rrcurveto with five", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5).op(rrcurveto).op(endchar));
    glyph("hhcurveto with three", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3).op(hhcurveto).op(endchar));
    glyph("hhcurveto with six", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6).op(hhcurveto).op(endchar));
    glyph("vvcurveto with two", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2).op(vvcurveto).op(endchar));
    glyph("hvcurveto with six", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6).op(hvcurveto).op(endchar));
    glyph("vhcurveto with seven", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6, 7).op(vhcurveto).op(endchar));
    glyph("rcurveline with seven", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6, 7).op(rcurveline).op(endchar));
    glyph("rlinecurve with seven", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6, 7).op(rlinecurve).op(endchar));
    glyph("rmoveto with one", CffError::CharstringOperandCount, Cs{}.n(1).op(rmoveto).op(endchar));
    glyph("rmoveto with four", CffError::CharstringOperandCount, Cs{}.ns(1, 2, 3, 4).op(rmoveto).op(endchar));
    glyph("hmoveto with three", CffError::CharstringOperandCount, Cs{}.ns(1, 2, 3).op(hmoveto).op(endchar));
    glyph("vmoveto with none", CffError::CharstringOperandCount, Cs{}.op(vmoveto).op(endchar));
    glyph("hflex with six", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6).op2(hflex).op(endchar));
    glyph("flex with twelve", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12).op2(flex).op(endchar));
    glyph("hflex1 with eight", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6, 7, 8).op2(hflex1).op(endchar));
    glyph("flex1 with ten", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2, 3, 4, 5, 6, 7, 8, 9, 10).op2(flex1).op(endchar));
    glyph("hstem with none", CffError::CharstringOperandCount, Cs{}.op(hstem).op(endchar));
    glyph("an odd hstem after the width was taken", CffError::CharstringOperandCount, Cs{}.ns(10, 20).op(hstem).n(30).op(hstem).op(endchar));
    glyph("operands left at endchar", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).ns(1, 2).op(endchar));
    glyph("callsubr with an empty stack", CffError::CharstringOperandCount, Cs{}.op(callsubr).op(endchar));
    in2("operands left at the end of a CFF2 glyph", CffError::CharstringOperandCount, Cs{}.ns(0, 0).op(rmoveto).n(5));
    glyph("a local subroutine that does not exist", CffError::SubrIndexOutOfRange, Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar));
    glyph("a global subroutine that does not exist", CffError::SubrIndexOutOfRange, Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callgsubr).op(endchar));
    glyph("a subroutine number below zero", CffError::SubrIndexOutOfRange, Cs{}.ns(0, 0).op(rmoveto).n(-108).op(callsubr).op(endchar));
    add("a subroutine that runs off its end", CffError::SubrMissingReturn, [] {
        return glyphError(Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar), false, {Cs{}.ns(10, 10).op(rlineto)});
    });
    glyph("return in the glyph itself", CffError::ReturnOutsideSubroutine, Cs{}.ns(0, 0).op(rmoveto).op(ret));
    glyph("a glyph with no endchar", CffError::MissingEndchar, Cs{}.ns(0, 0).op(rmoveto).n(500).op(hlineto));
    glyph("bytes after endchar", CffError::TrailingBytes, Cs{}.op(endchar).raw({0x8B}));
    glyph("a line before any moveto", CffError::PathBeforeMoveto, Cs{}.ns(10, 20).op(rlineto).op(endchar));
    glyph("a curve before any moveto", CffError::PathBeforeMoveto, Cs{}.ns(1, 2, 3, 4, 5, 6).op(rrcurveto).op(endchar));

    // ---- structure: CFF2 variations ----
    add("blend with no variation store", CffError::BlendWithoutVariationStore, [] {
        return glyphError(Cs{}.ns(0, 0).op(rmoveto).ns(500, 1).op(blend).op(hlineto), true);
    });
    add("vsindex with no variation store", CffError::BlendWithoutVariationStore, [] { return glyphError(Cs{}.n(0).op(vsindex), true); });
    add("a vsindex past the store's item data", CffError::BlendWithoutVariationStore, [] {
        return glyphError(Cs{}.n(3).op(vsindex), true, {}, {}, variationStore(2, 1));
    });
    add("a Private vsindex past the store", CffError::BlendWithoutVariationStore, [] {
        return glyphError(Cs{}.ns(0, 0).op(rmoveto).ns(500, 1, 2, 1).op(blend).op(hlineto), true, {}, {}, variationStore(1, 2), entry({4}, 22));
    });
    add("a blend short of its deltas", CffError::CharstringOperandCount, [] {
        return glyphError(Cs{}.ns(0, 0).op(rmoveto).ns(500, 1).op(blend).op(hlineto), true, {}, {}, variationStore(1, 2));
    });
    add("a blend of no values", CffError::CharstringOperandCount, [] { return glyphError(Cs{}.n(0).op(blend), true, {}, {}, variationStore(1, 2)); });
    add("a variation store of another format", CffError::MalformedVariationStore, [] {
        Spec spec = basic(true);
        spec.variationStore = variationStore(1, 1);
        spec.variationStore[3] = 2;
        return tableError(build(spec), true);
    });
    add("a variation store longer than the table", CffError::MalformedVariationStore, [] {
        Spec spec = basic(true);
        spec.variationStore = variationStore(1, 1);
        spec.variationStore[0] = 0xFF;
        spec.variationStore[1] = 0xFF;
        return tableError(build(spec), true);
    });
    add("a region the default instance weighs by a fraction", CffError::VariationRegionUnsupported, [] {
        Spec spec = basic(true);
        spec.variationStore = regionStore({{{{-8192, 8192, 16384}}}}, {0});
        return tableError(build(spec), true);
    });
    add("a region index past the region list", CffError::MalformedVariationStore, [] {
        Spec spec = basic(true);
        spec.variationStore = variationStore(1, 2, 4);
        spec.variationStore.back() = 9;  // the last region index, of a list of four
        return tableError(build(spec), true);
    });
    return out;
}

const mdux::spec::Register refusalCorpus{
    "Every refusal of the CFF reader is produced by a case that names it, for glyphs, tables and CFF2 variations", "evidence-unit", [] {
        return speclab::Test("cff-refusals")
            .Given("a corpus of malformed tables and charstrings, each built byte by byte", [] {})
            .When("each is read", [] {})
            .Then("each is refused with exactly the code it names, and none is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      for (const Refusal& refusal : refusals()) {
                          const auto got = refusal.run();
                          checks.expect(got.has_value() && *got == refusal.expected,
                                        std::format("{}: wanted {} ({}), got {}", refusal.what, static_cast<int>(refusal.expected), cff::describe(refusal.expected),
                                                    got.has_value() ? std::format("{} ({})", static_cast<int>(*got), cff::describe(*got)) : std::string{"success"}));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register refusalCoverage{
    "Every CffError has a case in the corpus, a description and a class a diagnostic code is chosen by", "evidence-unit", [] {
        return speclab::Test("cff-refusal-coverage")
            .Given("the corpus and the enumerators from the first to the last", [] {})
            .When("the codes the corpus expects are collected", [] {})
            .Then("none is missing, and every one has a description",
                  [] {
                      mdux::spec::Checks checks;
                      std::set<int>      covered;
                      for (const Refusal& refusal : refusals()) {
                          covered.insert(static_cast<int>(refusal.expected));
                      }
                      for (int code = 0; code <= static_cast<int>(CffError::VariationBudgetExceeded); ++code) {
                          const auto error = static_cast<CffError>(code);
                          checks.expect(covered.contains(code), std::format("{} has a case: {}", code, cff::describe(error)));
                          checks.expect(!cff::describe(error).empty() && cff::describe(error) != "unknown CFF error", std::format("{} is described", code));
                      }
                      checks.expect(cff::refusalOf(CffError::SeacUnsupported) == cff::Refusal::Operator && cff::refusalOf(CffError::StackOverflow) == cff::Refusal::Bound
                                        && cff::refusalOf(CffError::IndexOffsetsInvalid) == cff::Refusal::Structure,
                                    "the three classes of diagnostic code");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// CID-keyed fonts, INDEX forms, font matrices
// ---------------------------------------------------------------------------

const mdux::spec::Register cidKeyed{
    "A CID-keyed font selects each glyph's Font DICT through FDSelect formats 0 and 3, and each Font DICT has its own local subroutines", "evidence-unit", [] {
        return speclab::Test("cff-cid-keyed")
            .Given("three glyphs over two Font DICTs, glyph 1 in the first and glyph 2 in the second, each calling its own subroutine 0", [] {})
            .When("they are drawn through an FDSelect of format 0 and one of format 3", [] {})
            .Then("glyph 1 is the 500 unit square and glyph 2 the 300 unit one under both",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         drawn = [&](std::string_view what, const Spec& spec) {
                          const Built built = build(spec);
                          const auto  font  = parseBuilt(built, false, 3);
                          Assertions::require(font.has_value(), "{} parses: {}", what, font.has_value() ? "" : std::string{cff::describe(font.error())});
                          checks.expect(font->cid && font->fontDicts.size() == 2, std::format("{}: CID-keyed, two Font DICTs", what));
                          const auto one = cff::glyph(*font, 1);
                          const auto two = cff::glyph(*font, 2);
                          Assertions::require(one.has_value() && two.has_value(), "{} draws", what);
                          checks.expect(pointsOf(*one) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), std::format("{}: glyph 1 is the first Font DICT's square", what));
                          checks.expect(pointsOf(*two) == (Points{{0, 0}, {300, 0}, {300, 300}, {0, 300}}), std::format("{}: glyph 2 is the second Font DICT's", what));
                      };
                      drawn("format 0", cidSpec());
                      Spec ranges = cidSpec();
                      ranges.fdSelectBytes = {3, 0, 2, 0, 0, 0, 0, 2, 1, 0, 3};  // glyphs 0-1 in Font DICT 0, glyph 2 in Font DICT 1
                      drawn("format 3", ranges);
                      Spec single = cidSpec();
                      single.fdSelectBytes = {3, 0, 1, 0, 0, 0, 0, 3};  // every glyph in the first
                      const Built built = build(single);
                      const auto  font  = parseBuilt(built, false, 3);
                      const auto  two   = cff::glyph(*font, 2);
                      checks.expect(two.has_value() && pointsOf(*two) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), "format 3 with one range takes glyph 2 to the first Font DICT");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register indexForms{
    "The same outline stored with every offset width and every font matrix spelling that means 1/unitsPerEm reads the same", "evidence-unit", [] {
        return speclab::Test("cff-forms-that-agree")
            .Given("a square stored with INDEX offsets of 1, 2, 3 and 4 bytes, and fonts whose matrix states 0.001 or 1/2048 in several spellings", [] {})
            .When("each is read", [] {})
            .Then("they draw one square, and the matrices that are not 1/unitsPerEm are the ones refused",
                  [] {
                      mdux::spec::Checks checks;
                      const Points       wanted{{0, 0}, {500, 0}, {500, 500}, {0, 500}};
                      for (const unsigned width : {1u, 2u, 3u, 4u}) {
                          Spec spec = basic();
                          spec.offSize = width;
                          const Built built = build(spec);
                          const auto font = parseBuilt(built);
                          Assertions::require(font.has_value(), "offSize {} parses", width);
                          const auto drawn = cff::glyph(*font, 0);
                          checks.expect(drawn.has_value() && pointsOf(*drawn) == wanted, std::format("offSize {} draws the square", width));
                      }
                      const auto reads = [&](std::initializer_list<std::string_view> values, std::uint16_t upem, bool atTop = true) {
                          Spec spec = basic();
                          if (atTop) {
                              for (const std::string_view v : values) {
                                  append(spec.topExtra, real(v));
                              }
                              spec.topExtra.push_back(12);
                              spec.topExtra.push_back(7);
                          }
                          return !tableError(build(spec), false, 1, upem).has_value();
                      };
                      checks.expect(reads({"0.001", "0", "0", "0.001", "0", "0"}, 1000), "0.001 under 1000");
                      checks.expect(reads({"1E-3", "0", "0", "1E-3", "0", "0"}, 1000), "1E-3 under 1000");
                      checks.expect(reads({"0.0010", "0", "0", "0.001", "0", "0"}, 1000), "0.0010 and 0.001 are one scale");
                      checks.expect(reads({"1", "0", "0", "1", "0", "0"}, 1000) == false, "a unit matrix is not 1/1000");
                      checks.expect(reads({"0.000488281", "0", "0", "0.000488281", "0", "0"}, 2048), "0.000488281 under 2048");
                      checks.expect(reads({"0.0004882812", "0", "0", "0.0004882812", "0", "0"}, 2048), "0.0004882812 under 2048");
                      checks.expect(reads({"0.0005", "0", "0", "0.0005", "0", "0"}, 2000), "0.0005 under 2000");
                      checks.expect(reads({"0.0005", "0", "0", "0.0005", "0", "0"}, 2048) == false, "0.0005 is not 1/2048 to a thousandth");
                      checks.expect(reads({}, 1000, false), "no matrix under 1000, the specification's default");
                      // A CID font's matrices multiply: 0.001 on top and 1 in the Font DICT, or 1 on top and 0.001 beneath.
                      Spec both = cidSpec();
                      append(both.topExtra, matrixEntry({"0.001", "0", "0", "0.001", "0", "0"}));
                      both.fds[0].fontDictExtra = matrixEntry({"1", "0", "0", "1", "0", "0"});
                      both.fds[1].fontDictExtra = matrixEntry({"1", "0", "0", "1", "0", "0"});
                      checks.expect(!tableError(build(both), false, 3).has_value(), "0.001 over unit Font DICT matrices");
                      Spec beneath = cidSpec();
                      beneath.fds[0].fontDictExtra = matrixEntry({"0.001", "0", "0", "0.001", "0", "0"});
                      beneath.fds[1].fontDictExtra = matrixEntry({"0.001", "0", "0", "0.001", "0", "0"});
                      checks.expect(!tableError(build(beneath), false, 3).has_value(), "0.001 in each Font DICT and none on top");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// CFF2 at its default instance
// ---------------------------------------------------------------------------

const mdux::spec::Register cff2Default{
    "A CFF2 glyph is drawn at its default instance: blend keeps the first operand of each value and drops its deltas", "evidence-unit", [] {
        return speclab::Test("cff-cff2-default-instance")
            .Given("CFF2 glyphs with blended operands over a variation store whose item data have 2 and 3 regions, and one without the end operator", [] {})
            .When("each is interpreted", [] {})
            .Then("the default values are drawn and no delta is read",
                  [] {
                      mdux::spec::Checks checks;
                      const Bytes        store = variationStore(2, 2);  // item data 0 has two regions
                      // Two blended values (500, 400) with two deltas each: 500 400 | 1 2 | 3 4 | n = 2.
                      Cs two;
                      two.ns(0, 0).op(rmoveto).ns(500, 400, 1, 2, 3, 4, 2).op(blend).op(hlineto).n(-500).op(hlineto);
                      const auto drawn = runGlyph(two, true, {}, {}, store);
                      checks.expect(drawn.has_value() && pointsOf(*drawn) == (Points{{0, 0}, {500, 0}, {500, 400}, {0, 400}}), "two blended values: the defaults, 500 and 400");

                      // The same outline with no blend: identical, since the default instance is what the charstring states first.
                      Cs plain;
                      plain.ns(0, 0).op(rmoveto).ns(500, 400).op(hlineto).n(-500).op(hlineto);
                      const auto bare = runGlyph(plain, true);
                      checks.expect(bare.has_value() && drawn.has_value() && pointsOf(*bare) == pointsOf(*drawn), "the blended glyph and the plain one draw the same points");

                      // vsindex selects item data 1, whose rows are one region wide (a store of one region per data would be 1: build it so).
                      Bytes mixed = variationStore(2, 3);  // both item data 3 regions wide
                      Cs    byIndex;
                      byIndex.n(1).op(vsindex).ns(0, 0).op(rmoveto).ns(500, 7, 8, 9, 1).op(blend).ns(500, 4, 5, 6, 1).op(blend).op(hlineto).n(-500).op(hlineto);
                      const auto indexed = runGlyph(byIndex, true, {}, {}, mixed);
                      checks.expect(indexed.has_value() && pointsOf(*indexed) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), "vsindex 1, three regions per row");

                      // The Font DICT's own vsindex.
                      Cs byPrivate;
                      byPrivate.ns(0, 0).op(rmoveto).ns(500, 7, 8, 9, 1).op(blend).n(500).op(hlineto).n(-500).op(hlineto);
                      const auto privateOne = runGlyph(byPrivate, true, {}, {}, mixed, entry({1}, 22));
                      checks.expect(privateOne.has_value() && pointsOf(*privateOne) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), "the Private DICT's vsindex");

                      // No end operator is the end of a CFF2 glyph, and hint masks have no width to take.
                      Cs hinted;
                      hinted.ns(10, 20).op(hstemhm).op(hintmask).raw({0x80}).ns(0, 0).op(rmoveto).ns(500, 500, -500).op(hlineto);
                      const auto masked = runGlyph(hinted, true);
                      checks.expect(masked.has_value() && pointsOf(*masked) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), "a CFF2 glyph ends without endchar");
                      Cs odd;
                      odd.ns(50, 10, 20).op(hstemhm);
                      const auto widthOnCff2 = runGlyph(odd, true);
                      checks.expect(!widthOnCff2.has_value() && widthOnCff2.error() == CffError::CharstringOperandCount, "CFF2 has no width: an odd stem list is a count error");

                      // The stack: 512 operands for rlineto in CFF2, which CFF does not hold.
                      Cs deep;
                      deep.ns(0, 0).op(rmoveto);
                      for (int i = 0; i < 256; ++i) {
                          deep.ns(1, 0, -1, 0).op(rlineto);
                      }
                      checks.expect(runGlyph(deep, true).has_value(), "short rlinetos are fine");
                      Cs wide;
                      wide.ns(0, 0).op(rmoveto);
                      for (int i = 0; i < 128; ++i) {
                          wide.ns(1, 0, -1, 0);
                      }
                      wide.op(rlineto);
                      const auto accepted = runGlyph(wide, true);
                      checks.expect(accepted.has_value() && accepted->points.size() == 256, "512 operands fit the CFF2 stack: 256 edges, the contour's last point being its first again and not repeated");
                      Cs wideCff;
                      wideCff.ns(0, 0).op(rmoveto);
                      for (int i = 0; i < 128; ++i) {
                          wideCff.ns(1, 0, -1, 0);
                      }
                      wideCff.op(rlineto).op(endchar);
                      const auto refused = runGlyph(wideCff);
                      checks.expect(!refused.has_value() && refused.error() == CffError::StackOverflow, "512 operands do not fit the CFF stack");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register cff2Structure{
    "A CFF2 table with several Font DICTs selects among them through FDSelect format 3 and 4, and holds its variation store to its length", "evidence-unit", [] {
        return speclab::Test("cff-cff2-structure")
            .Given("a CFF2 table of two Font DICTs with a format 3 and a format 4 FDSelect, and one whose variation store is cut", [] {})
            .When("each is read", [] {})
            .Then("glyphs go to the Font DICT the FDSelect names",
                  [] {
                      mdux::spec::Checks checks;
                      Cs                 a;
                      a.ns(500, 500, -500).op(hlineto).op(ret);
                      Cs b;
                      b.ns(300, 300, -300).op(hlineto).op(ret);
                      const auto spec = [&](Bytes select) {
                          Spec s;
                          s.cff2   = true;
                          s.glyphs = {Cs{}, Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callsubr), Cs{}.ns(0, 0).op(rmoveto).n(-107).op(callsubr)};
                          s.fds    = {Fd{.subrs = {a}}, Fd{.subrs = {b}}};
                          s.fdSelectBytes = std::move(select);
                          return s;
                      };
                      for (const auto& [what, select] : std::vector<std::pair<std::string_view, Bytes>>{
                               {"format 3", {3, 0, 2, 0, 0, 0, 0, 2, 1, 0, 3}},
                               {"format 4", {4, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 0, 0, 3}}}) {
                          const Built built = build(spec(select));
                          const auto  font  = parseBuilt(built, true, 3);
                          Assertions::require(font.has_value(), "{} parses: {}", what, font.has_value() ? "" : std::string{cff::describe(font.error())});
                          const auto one = cff::glyph(*font, 1);
                          const auto two = cff::glyph(*font, 2);
                          Assertions::require(one.has_value() && two.has_value(), "{} draws", what);
                          checks.expect(pointsOf(*one) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}), std::format("{}: glyph 1 in the first Font DICT", what));
                          checks.expect(pointsOf(*two) == (Points{{0, 0}, {300, 0}, {300, 300}, {0, 300}}), std::format("{}: glyph 2 in the second", what));
                      }
                      // A format 4 FDSelect whose sentinel is not the glyph count.
                      const Built bad = build(spec({4, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7}));
                      const auto  result = parseBuilt(bad, true, 3);
                      checks.expect(!result.has_value() && result.error() == CffError::MalformedFdSelect, "a format 4 sentinel that is not the glyph count is refused");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// OTTO fonts through the parser
// ---------------------------------------------------------------------------

/// A font of `A` (the square) and .notdef (empty), as an 'OTTO' container.
[[nodiscard]] Bytes squareFont(std::string_view tag = "CFF ", std::vector<std::pair<std::string, Bytes>> extra = {}, std::uint16_t upem = 1000) {
    const bool cff2 = tag == "CFF2";
    Spec       spec;
    spec.cff2   = cff2;
    spec.glyphs = {Cs{}, square()};
    if (cff2) {
        spec.glyphs[1] = Cs{}.ns(0, 0).op(rmoveto).ns(500, 500, -500).op(hlineto);
    } else {
        spec.glyphs[0] = Cs{}.op(endchar);
    }
    return otto(build(spec).bytes, 2, tag, upem, std::move(extra));
}

[[nodiscard]] std::optional<tt::ParseError> parseError(const Bytes& font, const tt::ParseOptions& options = {}) {
    const auto parsed = tt::parse(asBytes(font), options);
    return parsed.has_value() ? std::nullopt : std::optional{parsed.error()};
}

const mdux::spec::Register ottoParse{
    "An OTTO font with a CFF or CFF2 table parses, maps characters, measures glyphs and returns their outlines like a glyf font does", "evidence-unit", [] {
        return speclab::Test("cff-otto-parse")
            .Given("OTTO fonts of one square glyph over CFF and CFF2, and the TrueType parser's view of them", [] {})
            .When("they are parsed and glyph 1 is read", [] {})
            .Then("the outline, the box, the advance and the character map are the font's",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::string_view tag : {"CFF ", "CFF2"}) {
                          const Bytes font   = squareFont(tag);
                          const auto  parsed = tt::parse(asBytes(font));
                          Assertions::require(parsed.has_value(), "{} font parses: {}", tag, parsed.has_value() ? "" : std::string{tt::describe(parsed.error())});
                          checks.expect(parsed->sfntVersion == 0x4F54544F && parsed->numGlyphs == 2 && parsed->cffOutlines.has_value(), std::format("{}: an OTTO font with CFF outlines", tag));
                          checks.expect(parsed->glyf.empty() && parsed->loca.empty(), std::format("{}: no glyf and no loca", tag));
                          checks.expect(parsed->cffOutlines->flavour == (tag == "CFF2" ? cff::Flavour::Cff2 : cff::Flavour::Cff), std::format("{}: the flavour follows the table", tag));
                          const auto glyph = tt::parseGlyph(*parsed, 1);
                          Assertions::require(glyph.has_value(), "{} glyph 1 reads", tag);
                          checks.expect(glyph->points.size() == 4 && glyph->endPtsOfContours == std::vector<std::uint16_t>{3}, std::format("{}: four points, one contour", tag));
                          checks.expect(std::ranges::all_of(glyph->points, [](const tt::GlyphPoint& p) { return p.onCurve; }), std::format("{}: every point is on the outline", tag));
                          checks.expect(glyph->xMin == 0 && glyph->yMin == 0 && glyph->xMax == 500 && glyph->yMax == 500, std::format("{}: the box is the points'", tag));
                          const auto notdef = tt::parseGlyph(*parsed, 0);
                          checks.expect(notdef.has_value() && notdef->points.empty(), std::format("{}: an empty glyph has no points", tag));
                          const auto missing = tt::parseGlyph(*parsed, 2);
                          checks.expect(!missing.has_value() && missing.error() == tt::ParseError::GlyphIndexOutOfRange, std::format("{}: a glyph past the count", tag));
                          checks.expect(tt::glyphForCodePoint(*parsed, U'A') == std::optional<std::uint16_t>{1}, std::format("{}: 'A' is glyph 1", tag));
                          const auto metrics = tt::metricsFor(*parsed, 1);
                          checks.expect(metrics.has_value() && metrics->advanceWidth == 600, std::format("{}: the advance is hmtx's", tag));
                      }
                      // A copy of the font keeps working: its spans point into the bytes, not into the first copy.
                      const Bytes font   = squareFont();
                      std::optional<tt::Font> copy;
                      {
                          const auto parsed = tt::parse(asBytes(font));
                          copy              = *parsed;
                      }
                      const auto again = tt::parseGlyph(*copy, 1);
                      checks.expect(again.has_value() && again->points.size() == 4, "a copy of a parsed font reads the same glyph");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register ottoRefusals{
    "A font whose container word and outline tables disagree, or whose CFF is refused, is refused with a code that says which", "evidence-unit", [] {
        return speclab::Test("cff-otto-refusals")
            .Given("OTTO fonts with glyf, TrueType containers with CFF, both CFF tables, none, and CFF tables cut short", [] {})
            .When("each is parsed", [] {})
            .Then("each is refused with the code the conflict deserves, and CffOutlinesRejected is never produced",
                  [] {
                      mdux::spec::Checks checks;
                      using E = tt::ParseError;
                      const Bytes cffTable = build(basic()).bytes;
                      const Bytes dummy{1, 2, 3, 4};
                      const auto  expect = [&](std::string_view what, const std::optional<E>& got, E wanted) {
                          checks.expect(got == wanted && got != E::CffOutlinesRejected, std::format("{}: {}", what, got.has_value() ? std::string{tt::describe(*got)} : "accepted"));
                      };
                      expect("OTTO with CFF and glyf", parseError(squareFont("CFF ", {{"glyf", dummy}})), E::OutlineTablesConflict);
                      expect("OTTO with CFF and CFF2", parseError(squareFont("CFF ", {{"CFF2", dummy}})), E::OutlineTablesConflict);
                      expect("OTTO with only glyf", parseError(sfnt(0x4F54544F, {{"glyf", dummy}, {"head", headTable(1000)}, {"maxp", maxpTable(1)}, {"loca", dummy}})),
                             E::OutlineTablesConflict);
                      expect("OTTO with no outline table", parseError(sfnt(0x4F54544F, {{"head", headTable(1000)}, {"maxp", maxpTable(1)}})), E::MissingRequiredTable);
                      Bytes inTrueType = squareFont();
                      inTrueType[0]    = 0;
                      inTrueType[1]    = 1;
                      inTrueType[2]    = 0;
                      inTrueType[3]    = 0;
                      expect("a TrueType container with CFF", parseError(inTrueType), E::OutlineTablesConflict);
                      expect("a 'true' container with CFF2", parseError(sfnt(0x74727565, {{"CFF2", cffTable}, {"head", headTable(1000)}, {"maxp", maxpTable(1)}})), E::OutlineTablesConflict);

                      // The CFF reader's refusals arrive as themselves, described by it.
                      const auto cut = parseError(otto(Bytes{1, 0}, 1));
                      checks.expect(cut.has_value() && tt::cffError(*cut) == CffError::TruncatedHeader && tt::describe(*cut) == cff::describe(CffError::TruncatedHeader),
                                    "a CFF table of two bytes is TruncatedHeader, with its own description");
                      const auto count = parseError(otto(cffTable, 5));
                      checks.expect(count.has_value() && tt::cffError(*count) == CffError::GlyphCountMismatch, "maxp's glyph count disagreeing with CharStrings");
                      const auto matrix = parseError(squareFont("CFF ", {}, 2048));
                      checks.expect(matrix.has_value() && tt::cffError(*matrix) == CffError::FontMatrixMismatch, "head's unitsPerEm disagreeing with the font matrix");
                      checks.expect(!tt::cffError(E::TruncatedHead).has_value() && tt::cffError(tt::fromCff(CffError::SeacUnsupported)) == CffError::SeacUnsupported,
                                    "only the CFF range carries a CFF error, and it round-trips");
                      // Past the head's own table: the CFF table is held to the file like any other.
                      Bytes outside = squareFont();
                      for (std::size_t i = 12; i + 16 <= 12 + 16 * 6; i += 16) {
                          if (outside[i] == 'C') {
                              outside[i + 12] = 0xFF;  // the table's length
                          }
                      }
                      expect("a CFF table longer than the file", parseError(outside), E::TableOutOfBounds);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register variationInstances{
    "A CFF2 font bakes at its default instance, and another instance, an unknown axis or a repeated one is refused", "evidence-unit", [] {
        return speclab::Test("cff-variation-instances")
            .Given("a CFF2 font with an fvar of weight 400 and width 100, and fonts with no fvar or a cut one", [] {})
            .When("it is parsed for no instance, the default and others", [] {})
            .Then("only the default is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      using E = tt::ParseError;
                      constexpr std::int32_t w400 = 400 << 16;
                      constexpr std::int32_t w100 = 100 << 16;
                      const Bytes variable = squareFont("CFF2", {{"fvar", fvarTable({{"wght", w400}, {"wdth", w100}})}});
                      const auto  with     = [&](std::vector<tt::AxisSetting> settings) { return parseError(variable, tt::ParseOptions{.instance = settings}); };
                      checks.expect(!parseError(variable).has_value(), "a variable font parses at no instance: the default");
                      checks.expect(!with({{"wght", w400}}).has_value(), "weight at its default");
                      checks.expect(!with({{"wght", w400}, {"wdth", w100}}).has_value(), "both axes at their defaults");
                      checks.expect(with({{"wght", 700 << 16}}) == E::VariationInstanceNotDefault, "weight 700 is another instance");
                      checks.expect(with({{"wght", w400 + 1}}) == E::VariationInstanceNotDefault, "weight 400 and a sixty-five-thousandth is another instance");
                      checks.expect(with({{"wght", w400}, {"wdth", 75 << 16}}) == E::VariationInstanceNotDefault, "one axis off its default is enough");
                      checks.expect(with({{"slnt", 0}}) == E::VariationAxisUnknown, "an axis the font does not have");
                      checks.expect(with({{"wght", w400}, {"wght", w400}}) == E::VariationAxisUnknown, "an axis named twice");
                      checks.expect(parseError(squareFont("CFF2"), tt::ParseOptions{.instance = std::vector<tt::AxisSetting>{{"wght", w400}}}) == E::VariationAxisUnknown,
                                    "an instance of a font with no fvar");
                      Bytes cut = fvarTable({{"wght", w400}});
                      cut.resize(20);
                      checks.expect(parseError(squareFont("CFF2", {{"fvar", cut}}), tt::ParseOptions{.instance = std::vector<tt::AxisSetting>{{"wght", w400}}}) == E::TruncatedFvar,
                                    "an fvar cut short is read only when an instance is asked for, and refused then");
                      checks.expect(!parseError(squareFont("CFF2", {{"fvar", cut}})).has_value(), "and ignored when none is");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// The baker
// ---------------------------------------------------------------------------

void put(const std::filesystem::path& path, const Bytes& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

struct Repository {
    std::filesystem::path root;

    Repository() {
        std::random_device seed;
        root = std::filesystem::temp_directory_path() / std::format("mdux-cff-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(root / "recipes/font");
    }
    ~Repository() {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
    Repository(const Repository&)            = delete;
    Repository& operator=(const Repository&) = delete;
};

struct Baked {
    std::optional<bake::BakeOutputs> outputs;
    std::string                      code;
    std::string                      message;
};

[[nodiscard]] Baked bakeFont(const Repository& repository, const Bytes& font) {
    put(repository.root / "recipes/font/cff.otf", font);
    const std::string text = "[package]\nid = \"cff\"\nsource = \"recipes/font/cff.otf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n"
                             "[locales]\nids = [\"en-US\"]\n[charset]\nnames = [\"a-upper\"]\nfirstCodePoints = [65]\nlastCodePoints = [65]\n";
    std::vector<cli::Diagnostic> diagnostics;
    Baked                        result;
    const auto                   recipe = bake::parseRecipe(text, "recipes/font/cff.toml", diagnostics);
    if (recipe.has_value()) {
        result.outputs = bake::run(*recipe, "recipes/font/cff.toml", std::as_bytes(std::span{text.data(), text.size()}), repository.root, diagnostics);
    }
    result.code    = diagnostics.empty() ? "" : diagnostics.front().code;
    result.message = diagnostics.empty() ? "" : diagnostics.front().message;
    return result;
}

const mdux::spec::Register bakedCff{
    "A CFF font bakes through the rasteriser to the coverage the same square gives as a TrueType outline, twice to the same bytes", "evidence-unit", [] {
        return speclab::Test("cff-bake")
            .Given("an OTTO font whose 'A' is a 500 unit square, and the same square as the rasteriser's own input", [] {})
            .When("the font is baked twice and the glyph is rasterised both ways", [] {})
            .Then("the bytes agree, and the coverage is the square's",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const Bytes        font  = squareFont();
                      const Baked        first = bakeFont(repository, font);
                      Assertions::require(first.outputs.has_value(), "the CFF font bakes: {} {}", first.code, first.message);
                      const Baked second = bakeFont(repository, font);
                      Assertions::require(second.outputs.has_value(), "and again");
                      checks.expect(first.outputs->packageJson == second.outputs->packageJson && first.outputs->reportJson == second.outputs->reportJson
                                        && first.outputs->sidecar == second.outputs->sidecar,
                                    "two bakes of one font are byte-identical");

                      // The glyph through the parser, and the square as a TrueType-shaped outline, rasterised the same way.
                      const auto parsed = tt::parse(asBytes(font));
                      const auto glyph  = tt::parseGlyph(*parsed, 1);
                      Assertions::require(glyph.has_value(), "the glyph reads");
                      std::vector<raster::OutlinePoint> fromCff;
                      for (const tt::GlyphPoint& p : glyph->points) {
                          fromCff.push_back({.x = p.x, .y = p.y, .onCurve = p.onCurve});
                      }
                      const std::vector<raster::OutlinePoint> trueType{{0, 0, true}, {500, 0, true}, {500, 500, true}, {0, 500, true}};
                      const std::vector<std::uint16_t>        ends{3};
                      const auto a = raster::rasterise({.outline = {.points = fromCff, .contourEnds = ends}, .unitsPerEm = 1000, .pixelSize = 16});
                      const auto b = raster::rasterise({.outline = {.points = trueType, .contourEnds = ends}, .unitsPerEm = 1000, .pixelSize = 16});
                      Assertions::require(a.has_value() && b.has_value(), "both rasterise");
                      checks.expect(a->coverage == b->coverage && a->width == b->width && a->height == b->height && a->originX == b->originX && a->originY == b->originY,
                                    "the CFF glyph and the TrueType-shaped one give the same bitmap");
                      checks.expect(a->width == 8 && a->height == 8 && std::ranges::all_of(a->coverage, [](std::uint8_t v) { return v == 255; }),
                                    "a 500 unit square at 16 pixels over 1000 units is eight full pixels each way");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register bakedRefusals{
    "A CFF font the reader refuses stops the bake with the code of its class: table, operator or bound", "evidence-unit", [] {
        return speclab::Test("cff-bake-refusals")
            .Given("OTTO fonts with a cut table, a glyph using an arithmetic operator, a glyph overflowing the stack, and a seac glyph", [] {})
            .When("each is baked", [] {})
            .Then("TXT058, TXT059, TXT060 and TXT059 say which kind of refusal it was",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const auto         withGlyph = [](const Cs& glyph) {
                          Spec spec;
                          spec.glyphs = {Cs{}.op(endchar), glyph};
                          return otto(build(spec).bytes, 2);
                      };
                      const Baked cut = bakeFont(repository, otto(Bytes{1, 0}, 2));
                      checks.expect(!cut.outputs.has_value() && cut.code == "TXT058", "a table cut short: " + cut.code + " " + cut.message);
                      const Baked operatorRefused = bakeFont(repository, withGlyph(Cs{}.ns(1, 2).op2(10).op(endchar)));
                      checks.expect(!operatorRefused.outputs.has_value() && operatorRefused.code == "TXT059", "an arithmetic operator: " + operatorRefused.code + " " + operatorRefused.message);
                      checks.expect(operatorRefused.message.find("U+0041") != std::string::npos, "the message names the character");
                      Cs deep;
                      for (int i = 0; i < 60; ++i) {
                          deep.n(1);
                      }
                      deep.op(endchar);
                      const Baked bound = bakeFont(repository, withGlyph(deep));
                      checks.expect(!bound.outputs.has_value() && bound.code == "TXT060", "a stack past its bound: " + bound.code + " " + bound.message);
                      const Baked seac = bakeFont(repository, withGlyph(Cs{}.ns(0, 0, 65, 66).op(endchar)));
                      checks.expect(!seac.outputs.has_value() && seac.code == "TXT059", "a seac glyph: " + seac.code + " " + seac.message);
                      const Baked good = bakeFont(repository, withGlyph(square()));
                      checks.expect(good.outputs.has_value(), "the same font with a square bakes: " + good.code + " " + good.message);
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// CFF2: maxstack, vsindex beneath other operands, regions at the default instance (review of #605)
// ---------------------------------------------------------------------------

/// A glyph drawing a square of side `500` whose first side is a blend of 500 with `delta`, over a one-region row.
[[nodiscard]] Cs blendedSide(int delta) {
    return Cs{}.ns(0, 0).op(rmoveto).ns(500, delta, 1).op(blend).op(hlineto).n(500).op(vlineto).n(-500).op(hlineto);
}

const mdux::spec::Register cff2Review{
    "CFF2 reads maxstack, takes vsindex from the top operand only, and applies a delta whose region weighs 1 at the default instance", "evidence-unit", [] {
        return speclab::Test("cff-cff2-review")
            .Given("CFF2 fonts with maxstack, vsindex under other operands, and regions of every kind of span", [] {})
            .When("each is read and drawn", [] {})
            .Then("maxstack is honoured and bounded, vsindex leaves the rest, and only exactly-weighted regions are read",
                  [] {
                      mdux::spec::Checks checks;
                      // ---- maxstack (Top DICT operator 25) ----
                      const auto withMaxstack = [](std::int32_t declared) {
                          Spec spec = basic(true);
                          append(spec.topExtra, entry({declared}, 25));
                          return spec;
                      };
                      checks.expect(!tableError(build(withMaxstack(513)), true).has_value(), "maxstack 513 is read");
                      checks.expect(!tableError(build(withMaxstack(100)), true).has_value(), "maxstack 100 is read");
                      checks.expect(tableError(build(withMaxstack(514)), true) == CffError::StackOverflow, "maxstack past the reader's 513 is refused");
                      checks.expect(tableError(build(withMaxstack(0)), true) == CffError::DictBadOperand, "maxstack 0 is refused");
                      {
                          Spec twice = withMaxstack(100);
                          append(twice.topExtra, entry({100}, 25));
                          checks.expect(tableError(build(twice), true) == CffError::DictDuplicateOperator, "maxstack stated twice is refused");
                          Spec cff1 = basic();
                          append(cff1.topExtra, entry({100}, 25));
                          checks.expect(tableError(build(cff1)) == CffError::DictBadOperand || tableError(build(cff1)) == CffError::DictOperatorUnknown,
                                        "operator 25 is not a CFF Top DICT operator");
                      }
                      {
                          Spec spec = withMaxstack(100);
                          Cs   deep;
                          deep.ns(0, 0).op(rmoveto);
                          for (int i = 0; i < 51; ++i) {
                              deep.ns(1, 0);
                          }
                          deep.op(rlineto);  // 102 operands
                          spec.glyphs = {deep};
                          const Built built = build(spec);
                          const auto font = parseBuilt(built, true);
                          Assertions::require(font.has_value(), "the font with maxstack 100 parses");
                          const auto drawn = cff::glyph(*font, 0);
                          checks.expect(!drawn.has_value() && drawn.error() == CffError::StackOverflow, "a glyph deeper than the declared maxstack is refused");
                      }
                      // ---- operators a CFF2 Private DICT does not define are refused, not skipped ----
                      for (const std::uint16_t op : {std::uint16_t{20}, std::uint16_t{21}, esc2(14), esc2(19)}) {
                          Spec spec = basic(true);
                          append(spec.fds[0].privateExtra, entry({0}, op));
                          checks.expect(tableError(build(spec), true) == CffError::DictOperatorUnknown, std::format("operator {:#x} in a CFF2 Private DICT is refused", op));
                      }

                      // ---- vsindex takes the top operand and leaves the rest ----
                      {
                          const Bytes store = variationStore(2, 2);
                          Cs          cs;
                          cs.ns(0, 0).op(rmoveto).ns(500, 1).op(vsindex).op(hlineto).n(500).op(vlineto).n(-500).op(hlineto);
                          const auto drawn = runGlyph(cs, true, {}, {}, store);
                          checks.expect(drawn.has_value() && pointsOf(*drawn) == (Points{{0, 0}, {500, 0}, {500, 500}, {0, 500}}),
                                        "'500 1 vsindex hlineto' selects item data 1 and still draws the 500 line");
                          Cs bad;
                          bad.ns(0, 0).op(rmoveto).ns(500, 5).op(vsindex).op(hlineto);
                          const auto refused = runGlyph(bad, true, {}, {}, store);
                          checks.expect(!refused.has_value() && refused.error() == CffError::BlendWithoutVariationStore, "an index past the store is still refused");
                          const auto none = runGlyph(Cs{}.op(vsindex), true, {}, {}, store);
                          checks.expect(!none.has_value() && none.error() == CffError::CharstringOperandCount, "vsindex with no operand is a count error");
                      }

                      // ---- regions at the default instance ----
                      const std::vector<Axis> peakZero{{{-8192, 0, 8192}}};
                      const Points            square500{{0, 0}, {507, 0}, {507, 500}, {7, 500}};
                      const auto              drawn = [&](const std::vector<std::vector<Axis>>& regions, int delta) {
                          return runGlyph(blendedSide(delta), true, {}, {}, regionStore(regions, {0}));
                      };
                      const auto active = drawn({peakZero}, 7);
                      checks.expect(active.has_value() && pointsOf(*active) == square500, "a region whose peak is 0 weighs 1: 500 + 7 is drawn");
                      const Points plain{{0, 0}, {500, 0}, {500, 500}, {0, 500}};
                      const auto   startsAtZero = drawn({{{{0, 16384, 16384}}}}, 7);
                      checks.expect(startsAtZero.has_value() && pointsOf(*startsAtZero) == plain, "a region that starts at 0 weighs 0 there");
                      const auto endsAtZero = drawn({{{{-16384, -16384, 0}}}}, 7);
                      checks.expect(endsAtZero.has_value() && pointsOf(*endsAtZero) == plain, "a region that ends at 0 weighs 0 there");
                      const auto aside = drawn({{{{4096, 8192, 16384}}}}, 7);
                      checks.expect(aside.has_value() && pointsOf(*aside) == plain, "a region wholly on one side of 0 weighs 0");
                      const auto oneZero = drawn({{{{0, 0, 0}}, {{0, 16384, 16384}}}}, 7);
                      checks.expect(oneZero.has_value() && pointsOf(*oneZero) == plain, "one axis weighing 0 zeroes a region whose other axis weighs 1");
                      const auto bothOne = drawn({{{{0, 0, 0}}, {{-8192, 0, 8192}}}}, 7);
                      checks.expect(bothOne.has_value() && pointsOf(*bothOne) == square500, "every axis with peak 0 weighs 1");
                      const auto straddle = drawn({{{{-8192, 8192, 16384}}}}, 7);
                      checks.expect(!straddle.has_value() && straddle.error() == CffError::VariationRegionUnsupported, "a region that straddles 0 around a non-zero peak is refused");
                      const auto unordered = drawn({{{{8192, 4096, 16384}}}}, 7);
                      checks.expect(!unordered.has_value() && unordered.error() == CffError::VariationRegionUnsupported, "start, peak and end out of order is refused");
                      const auto zeroBeatsUnsafe = drawn({{{{-8192, 8192, 16384}}, {{4096, 8192, 16384}}}}, 7);
                      checks.expect(zeroBeatsUnsafe.has_value() && pointsOf(*zeroBeatsUnsafe) == plain, "a region another axis zeroes is not refused, whatever order its axes come in");
                      const auto reverseOrder = drawn({{{{4096, 8192, 16384}}, {{-8192, 8192, 16384}}}}, 7);
                      checks.expect(reverseOrder.has_value() && pointsOf(*reverseOrder) == plain, "and the same with the axes swapped");
                      // Two regions in a row: deltas are summed per value, in the order the row names them.
                      {
                          Cs cs;
                          cs.ns(0, 0).op(rmoveto).ns(500, 3, 4, 1).op(blend).op(hlineto).n(500).op(vlineto).n(-500).op(hlineto);
                          const Bytes store = regionStore({peakZero, {{{0, 16384, 16384}}}}, {0, 1});
                          const auto  two   = runGlyph(cs, true, {}, {}, store);
                          checks.expect(two.has_value() && pointsOf(*two) == (Points{{0, 0}, {503, 0}, {503, 500}, {3, 500}}),
                                        "of two regions only the one weighing 1 contributes its delta (3, not 4)");
                          Cs wide;
                          wide.ns(0, 0).op(rmoveto).ns(500, 400, 3, 4, 10, 20, 2).op(blend).op(hlineto).n(-500).op(hlineto);
                          const Bytes both  = regionStore({peakZero, peakZero}, {0, 1});
                          const auto  sums  = runGlyph(wide, true, {}, {}, both);
                          checks.expect(sums.has_value() && pointsOf(*sums) == (Points{{0, 0}, {507, 0}, {507, 430}, {7, 430}}),
                                        "two values and two active regions: 500 + 3 + 4 and 400 + 10 + 20 over the row's order");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register cff2SubroutineEnds{
    "A CFF2 subroutine ends where its INDEX entry does, with or without return, and a CFF subroutine must return", "evidence-unit", [] {
        return speclab::Test("cff-cff2-subroutine-end")
            .Given("CFF2 glyphs calling local and global subroutines, nested, that end without return, and the same shape in CFF", [] {})
            .When("each is interpreted", [] {})
            .Then("CFF2 resumes the caller after the subroutine and CFF refuses",
                  [] {
                      mdux::spec::Checks checks;
                      const Points       wanted{{0, 0}, {500, 0}, {500, 500}, {0, 500}};
                      // local: "500 hlineto", global: "500 vlineto", neither with a return; the caller finishes the square.
                      const Cs local  = Cs{}.n(500).op(hlineto);
                      const Cs global = Cs{}.n(500).op(vlineto);
                      Cs       caller;
                      caller.ns(0, 0).op(rmoveto).n(-107).op(callsubr).n(-107).op(callgsubr).n(-500).op(hlineto);
                      const auto drawn = runGlyph(caller, true, {local}, {global});
                      checks.expect(drawn.has_value() && pointsOf(*drawn) == wanted, "a CFF2 glyph resumes after local and global subroutines that end without return");
                      // A subroutine ending in return still works, and so does one calling another that ends without it.
                      Cs inner  = Cs{}.n(500).op(hlineto);
                      Cs outer  = Cs{}.n(-106).op(callsubr).n(500).op(vlineto).op(ret);  // calls local 1, then draws, then returns
                      Cs viaTwo;
                      viaTwo.ns(0, 0).op(rmoveto).n(-107).op(callsubr).n(-500).op(hlineto);
                      const auto nested = runGlyph(viaTwo, true, {outer, inner});
                      checks.expect(nested.has_value() && pointsOf(*nested) == wanted, "nested subroutines, the inner one ending without return");
                      // The same in CFF: a subroutine that runs off its end is still refused.
                      Cs cffCaller;
                      cffCaller.ns(0, 0).op(rmoveto).n(-107).op(callsubr).op(endchar);
                      const auto cff1 = runGlyph(cffCaller, false, {local});
                      checks.expect(!cff1.has_value() && cff1.error() == CffError::SubrMissingReturn, "CFF still requires return");
                      // The subroutine nesting limit holds in CFF2 as well, and a chain ending without return is not a way round it.
                      std::vector<Cs> chain;
                      for (int i = 0; i < 12; ++i) {
                          chain.push_back(i < 11 ? Cs{}.n(i + 1 - 107).op(callsubr) : Cs{}.op(ret));
                      }
                      const auto deep = runGlyph(Cs{}.n(-107).op(callsubr), true, chain);
                      checks.expect(!deep.has_value() && deep.error() == CffError::SubrDepthExceeded, "eleven nested CFF2 subroutines are refused");
                      std::vector<Cs> ten(chain.begin(), chain.begin() + 10);
                      ten.back() = Cs{};
                      const auto limit = runGlyph(Cs{}.n(-107).op(callsubr), true, ten);
                      checks.expect(limit.has_value(), "ten nested CFF2 subroutines, the last empty, are read");
                      // A hint mask inside a subroutine counts the stems declared before the call, in CFF2 too.
                      Cs stemsThenMask;
                      stemsThenMask.ns(0, 10, 20, 10).op(hstemhm).n(-107).op(callsubr).ns(0, 0).op(rmoveto).ns(500, 500, -500).op(hlineto);
                      const auto masked = runGlyph(stemsThenMask, true, {Cs{}.op(hintmask).raw({0xC0})});
                      checks.expect(masked.has_value() && pointsOf(*masked) == wanted, "a mask in a subroutine is sized by the stems of the glyph, two stems one byte");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
