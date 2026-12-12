// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.otlayout
// Role: Bounds-checked reading of coverage, class definition and `GDEF` tables.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-065 Glyph substitution and glyph-keyed font packages
// LLM: Ranges are bounded to the 65536 glyph ids a font can have; a coverage table claiming more is refused, so a
//      hostile range list cannot make the baker allocate without limit.

module;

module mdux.tools.otlayout;

import std;

namespace mdux::tools::otlayout {

namespace {

constexpr std::size_t glyphLimit = 0x10000;

/// The most glyphs all of a GDEF's mark filtering sets may hold between them.
constexpr std::size_t markSetGlyphLimit = std::size_t{1} << 20;

}  // namespace

std::uint16_t Reader::u16(std::size_t at) const {
    if (at > bytes.size() || bytes.size() - at < 2) {
        overrun = true;
        return 0;
    }
    return static_cast<std::uint16_t>((std::to_integer<std::uint32_t>(bytes[at]) << 8) | std::to_integer<std::uint32_t>(bytes[at + 1]));
}

std::int16_t Reader::i16(std::size_t at) const {
    return std::bit_cast<std::int16_t>(u16(at));
}

std::uint32_t Reader::u32(std::size_t at) const {
    return (std::uint32_t{u16(at)} << 16) | u16(at + 2);
}

std::string Reader::tag(std::size_t at) const {
    const std::uint32_t value = u32(at);
    return {static_cast<char>(value >> 24), static_cast<char>((value >> 16) & 0xFF), static_cast<char>((value >> 8) & 0xFF),
            static_cast<char>(value & 0xFF)};
}

std::vector<std::uint16_t> coverage(const Reader& r, std::size_t at) {
    std::vector<std::uint16_t> glyphs;
    const std::uint16_t        format = r.u16(at);
    const std::uint16_t        count  = r.u16(at + 2);
    if (format == 1) {
        for (std::size_t i = 0; i < count && !r.overrun; ++i) {
            glyphs.push_back(r.u16(at + 4 + 2 * i));
        }
    } else if (format == 2) {
        for (std::size_t i = 0; i < count && !r.overrun; ++i) {
            const std::uint16_t first = r.u16(at + 4 + 6 * i);
            const std::uint16_t last  = r.u16(at + 6 + 6 * i);
            // The start index of each range must be the number of glyphs before it, which every substitution indexes by.
            if (last < first || r.u16(at + 8 + 6 * i) != glyphs.size() || glyphs.size() + (last - first) >= glyphLimit) {
                r.overrun = true;
                break;
            }
            for (std::uint32_t glyph = first; glyph <= last; ++glyph) {
                glyphs.push_back(static_cast<std::uint16_t>(glyph));
            }
        }
    } else {
        r.overrun = true;
    }
    return glyphs;
}

std::map<std::uint16_t, std::uint16_t> classDef(const Reader& r, std::size_t at) {
    std::map<std::uint16_t, std::uint16_t> classes;
    const std::uint16_t                    format = r.u16(at);
    if (format == 1) {
        const std::uint16_t first = r.u16(at + 2);
        const std::uint16_t count = r.u16(at + 4);
        if (std::size_t{first} + count > glyphLimit) {
            r.overrun = true;
            return classes;
        }
        for (std::size_t i = 0; i < count && !r.overrun; ++i) {
            if (const std::uint16_t value = r.u16(at + 6 + 2 * i); value != 0) {
                classes[static_cast<std::uint16_t>(first + i)] = value;
            }
        }
    } else if (format == 2) {
        const std::uint16_t count = r.u16(at + 2);
        std::uint32_t       next  = 0;
        for (std::size_t i = 0; i < count && !r.overrun; ++i) {
            const std::uint16_t first = r.u16(at + 4 + 6 * i);
            const std::uint16_t last  = r.u16(at + 6 + 6 * i);
            const std::uint16_t value = r.u16(at + 8 + 6 * i);
            // Ranges are ordered and disjoint, which also bounds the total to the glyph id space.
            if (first < next || last < first) {
                r.overrun = true;
                break;
            }
            next = std::uint32_t{last} + 1;
            for (std::uint32_t glyph = first; glyph <= last && value != 0; ++glyph) {
                classes[static_cast<std::uint16_t>(glyph)] = value;
            }
        }
    } else {
        r.overrun = true;
    }
    return classes;
}

std::optional<std::span<const std::byte>> table(std::span<const std::byte> font, std::string_view tag) {
    const Reader        file{font};
    const std::uint16_t tables = file.u16(4);
    for (std::size_t i = 0; i < tables && !file.overrun; ++i) {
        const std::size_t record = 12 + 16 * i;
        if (file.tag(record) != tag) {
            continue;
        }
        const std::size_t offset = file.u32(record + 8);
        const std::size_t length = file.u32(record + 12);
        if (file.overrun || offset > font.size() || length > font.size() - offset) {
            return std::nullopt;
        }
        return font.subspan(offset, length);
    }
    if (file.overrun) {
        return std::nullopt;
    }
    return std::span<const std::byte>{};
}

std::optional<Gdef> Gdef::parse(std::span<const std::byte> font, std::string& error) {
    const auto bytes = table(font, "GDEF");
    if (!bytes.has_value()) {
        error = "the GDEF table runs past the end of the font";
        return std::nullopt;
    }
    Gdef result;
    if (bytes->empty()) {
        return result;
    }
    result.present = true;
    const Reader        r{*bytes};
    const std::uint16_t major = r.u16(0);
    const std::uint16_t minor = r.u16(2);
    if (major != 1) {
        error = "the GDEF table has a version this baker does not read";
        return std::nullopt;
    }
    if (const std::uint16_t at = r.u16(4); at != 0) {
        result.classes = classDef(r, at);
    }
    if (const std::uint16_t at = r.u16(10); at != 0) {
        result.attachmentClasses = classDef(r, at);
    }
    if (minor >= 2) {
        if (const std::uint16_t at = r.u16(12); at != 0) {
            if (r.u16(at) != 1) {
                r.overrun = true;
            }
            const std::uint16_t count = r.u16(at + 2);
            // Offsets may share one large coverage, so the glyphs the sets hold in all are bounded, not each set.
            std::size_t held = 0;
            for (std::size_t i = 0; i < count && !r.overrun; ++i) {
                const std::vector<std::uint16_t> glyphs = coverage(r, std::size_t{at} + r.u32(at + 4 + 4 * i));
                held += glyphs.size();
                if (held > markSetGlyphLimit) {
                    error = "the GDEF mark filtering sets hold more glyphs than the baker reads";
                    return std::nullopt;
                }
                result.markSets.emplace_back(glyphs.begin(), glyphs.end());
            }
        }
    }
    if (r.overrun) {
        error = "the GDEF table is truncated or uses a format this baker does not read";
        return std::nullopt;
    }
    return result;
}

std::uint16_t Gdef::classOf(std::uint16_t glyph) const {
    const auto found = classes.find(glyph);
    return found == classes.end() ? std::uint16_t{0} : found->second;
}

bool Gdef::skips(std::uint16_t flags, std::uint16_t markSet, std::uint16_t glyph) const {
    const std::uint16_t glyphClass = classOf(glyph);
    if ((glyphClass == 1 && (flags & 0x0002u) != 0) || (glyphClass == 2 && (flags & 0x0004u) != 0) || (glyphClass == 3 && (flags & 0x0008u) != 0)) {
        return true;
    }
    if (glyphClass != 3) {
        return false;
    }
    if ((flags & 0x0010u) != 0) {
        return markSet >= markSets.size() || !markSets[markSet].contains(glyph);
    }
    if (const std::uint16_t wanted = static_cast<std::uint16_t>(flags >> 8); wanted != 0) {
        const auto found = attachmentClasses.find(glyph);
        return found == attachmentClasses.end() || found->second != wanted;
    }
    return false;
}

}  // namespace mdux::tools::otlayout
