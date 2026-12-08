// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.gpos
// Role: Implementation of the `GPOS` mark anchor reader.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// LLM: Every read goes through Reader, which latches an out-of-bounds flag instead of reading past the table; parse()
//      checks it once at the end, so no partial result escapes. Anchor formats 2 and 3 keep their design coordinates
//      only: the baker rasterises unhinted, so contour points and device tables have nothing to adjust.

module;

module mdux.tools.gpos;

import std;

namespace mdux::tools::gpos {

namespace {

/// Big-endian reads over one table. An out-of-range offset yields zero and is remembered.
struct Reader {
    std::span<const std::byte> bytes;
    mutable bool               overrun{false};

    [[nodiscard]] std::uint16_t u16(std::size_t at) const {
        if (at + 2 > bytes.size()) {
            overrun = true;
            return 0;
        }
        return static_cast<std::uint16_t>((std::to_integer<std::uint32_t>(bytes[at]) << 8) | std::to_integer<std::uint32_t>(bytes[at + 1]));
    }
    [[nodiscard]] std::int16_t i16(std::size_t at) const {
        return std::bit_cast<std::int16_t>(u16(at));
    }
    [[nodiscard]] std::uint32_t u32(std::size_t at) const {
        return (std::uint32_t{u16(at)} << 16) | u16(at + 2);
    }
    [[nodiscard]] std::string tag(std::size_t at) const {
        const std::uint32_t value = u32(at);
        return {static_cast<char>(value >> 24), static_cast<char>((value >> 16) & 0xFF), static_cast<char>((value >> 8) & 0xFF),
                static_cast<char>(value & 0xFF)};
    }
};

/// The glyphs of a coverage table, indexed by coverage index.
[[nodiscard]] std::vector<std::uint16_t> coverage(const Reader& r, std::size_t at) {
    std::vector<std::uint16_t> glyphs;
    const std::uint16_t        format = r.u16(at);
    const std::uint16_t        count  = r.u16(at + 2);
    if (format == 1) {
        for (std::size_t i = 0; i < count; ++i) {
            glyphs.push_back(r.u16(at + 4 + 2 * i));
        }
    } else if (format == 2) {
        for (std::size_t i = 0; i < count && !r.overrun; ++i) {
            const std::uint16_t first = r.u16(at + 4 + 6 * i);
            const std::uint16_t last  = r.u16(at + 6 + 6 * i);
            // Ranges are ordered and disjoint, so a coverage index never exceeds the glyph count.
            for (std::uint32_t glyph = first; glyph <= last && glyphs.size() <= 0xFFFF; ++glyph) {
                glyphs.push_back(static_cast<std::uint16_t>(glyph));
            }
        }
    } else {
        r.overrun = true;
    }
    return glyphs;
}

}  // namespace

std::optional<MarkPositioning> MarkPositioning::parse(std::span<const std::byte> font, std::string& error) {
    const auto fail = [&error](std::string message) -> std::optional<MarkPositioning> {
        error = std::move(message);
        return std::nullopt;
    };

    const Reader        file{font};
    const std::uint16_t tables = file.u16(4);
    std::span<const std::byte> table;
    std::span<const std::byte> definitions;
    for (std::size_t i = 0; i < tables && !file.overrun; ++i) {
        const std::size_t record = 12 + 16 * i;
        const std::string tag    = file.tag(record);
        if (tag != "GPOS" && tag != "GDEF") {
            continue;
        }
        const std::size_t offset = file.u32(record + 8);
        const std::size_t length = file.u32(record + 12);
        if (offset > font.size() || length > font.size() - offset) {
            return fail(std::format("the {} table runs past the end of the font", tag));
        }
        (tag == "GPOS" ? table : definitions) = font.subspan(offset, length);
    }
    if (file.overrun || table.empty()) {
        return fail("the font has no GPOS table to position marks with");
    }

    const Reader      r{table};
    const std::size_t scripts  = r.u16(4);
    const std::size_t features = r.u16(6);
    const std::size_t lookups  = r.u16(8);

    // The `mark` and `mkmk` lookup indices of one script's default language system, sorted.
    const auto lookupIndices = [&](std::string_view script) {
        std::array<std::set<std::uint16_t>, 2> indices;
        for (std::size_t i = 0; i < r.u16(scripts) && !r.overrun; ++i) {
            if (r.tag(scripts + 2 + 6 * i) != script) {
                continue;
            }
            const std::size_t scriptTable = scripts + r.u16(scripts + 6 + 6 * i);
            if (r.u16(scriptTable) == 0) {
                continue;
            }
            const std::size_t language = scriptTable + r.u16(scriptTable);
            const auto collect = [&](std::uint16_t index) {
                const std::string tag = r.tag(features + 2 + 6 * index);
                if (tag != "mark" && tag != "mkmk") {
                    return;
                }
                const std::size_t feature = features + r.u16(features + 6 + 6 * index);
                for (std::size_t l = 0; l < r.u16(feature + 2) && !r.overrun; ++l) {
                    indices[tag == "mkmk" ? 1 : 0].insert(r.u16(feature + 4 + 2 * l));
                }
            };
            // The required feature is not in the index array; 0xFFFF says there is none.
            if (const std::uint16_t required = r.u16(language + 2); required != 0xFFFF) {
                collect(required);
            }
            for (std::size_t f = 0; f < r.u16(language + 4) && !r.overrun; ++f) {
                collect(r.u16(language + 6 + 2 * f));
            }
        }
        return indices;
    };

    const auto anchor = [&r](std::size_t at) {
        const std::uint16_t format = r.u16(at);
        if (format < 1 || format > 3) {
            r.overrun = true;
        }
        return Anchor{r.i16(at + 2), r.i16(at + 4)};
    };

    // One PairPos-like subtable of type 4 or 6: they share their layout.
    const auto subtable = [&](std::size_t at) {
        Subtable result;
        if (r.u16(at) != 1) {
            r.overrun = true;
            return result;
        }
        const auto          marks      = coverage(r, at + r.u16(at + 2));
        const auto          attachees  = coverage(r, at + r.u16(at + 4));
        const std::uint16_t classes    = r.u16(at + 6);
        const std::size_t   markArray  = at + r.u16(at + 8);
        const std::size_t   baseArray  = at + r.u16(at + 10);
        for (std::size_t i = 0; i < marks.size() && i < r.u16(markArray) && !r.overrun; ++i) {
            const std::uint16_t cls = r.u16(markArray + 2 + 4 * i);
            result.marks[marks[i]]  = {cls, anchor(markArray + r.u16(markArray + 4 + 4 * i))};
        }
        for (std::size_t i = 0; i < attachees.size() && i < r.u16(baseArray) && !r.overrun; ++i) {
            auto& anchors = result.attachees[attachees[i]];
            for (std::size_t cls = 0; cls < classes && !r.overrun; ++cls) {
                const std::uint16_t offset = r.u16(baseArray + 2 + 2 * (i * classes + cls));
                anchors.push_back(offset == 0 ? std::nullopt : std::optional{anchor(baseArray + offset)});
            }
        }
        return result;
    };

    MarkPositioning result;
    if (!definitions.empty()) {
        const Reader      d{definitions};
        const std::size_t classes = d.u16(4);
        if (classes != 0 && d.u16(classes) == 1) {
            const std::uint16_t first = d.u16(classes + 2);
            for (std::size_t i = 0; i < d.u16(classes + 4) && !d.overrun; ++i) {
                result.glyphClasses_[static_cast<std::uint16_t>(first + i)] = d.u16(classes + 6 + 2 * i);
            }
        } else if (classes != 0 && d.u16(classes) == 2) {
            for (std::size_t i = 0; i < d.u16(classes + 2) && !d.overrun; ++i) {
                const std::uint16_t first = d.u16(classes + 4 + 6 * i);
                const std::uint16_t last  = d.u16(classes + 6 + 6 * i);
                for (std::uint32_t glyph = first; glyph <= last; ++glyph) {
                    result.glyphClasses_[static_cast<std::uint16_t>(glyph)] = d.u16(classes + 8 + 6 * i);
                }
            }
        } else if (classes != 0) {
            return fail("the GDEF glyph classes use a format this baker does not read");
        }
        if (d.overrun) {
            return fail("the GDEF table is truncated");
        }
    }
    constexpr std::array<std::string_view, 3> tags{"latn", "grek", "cyrl"};
    for (std::size_t script = 0; script < tags.size(); ++script) {
        auto indices = lookupIndices(tags[script]);
        if (indices[0].empty() && indices[1].empty()) {
            indices = lookupIndices("DFLT");
        }
        for (std::size_t target = 0; target < 2; ++target) {
            const std::uint16_t wanted = target == 0 ? 4 : 6;
            for (const std::uint16_t index : indices[target]) {
                if (index >= r.u16(lookups)) {
                    return fail("a mark feature names a lookup the font does not hold");
                }
                const std::size_t   lookup = lookups + r.u16(lookups + 2 + 2 * index);
                const std::uint16_t type   = r.u16(lookup);
                const std::uint16_t flags  = r.u16(lookup + 2);
                if ((flags & 0xFF10u) != 0) {
                    return fail("a mark lookup filters marks by class or set, which this baker does not apply");
                }
                if ((flags & 0x000Eu) != 0 && definitions.empty()) {
                    return fail("a mark lookup skips glyphs by class, and the font has no GDEF table to class them");
                }
                Lookup parsed{.flags = flags, .subtables = {}};
                for (std::size_t s = 0; s < r.u16(lookup + 4) && !r.overrun; ++s) {
                    std::size_t   at     = lookup + r.u16(lookup + 6 + 2 * s);
                    std::uint16_t actual = type;
                    if (type == 9) {
                        actual = r.u16(at + 2);
                        at += r.u32(at + 4);
                    }
                    if (actual == 5) {
                        continue;  // mark-to-ligature: the baker forms no ligature for a mark to attach to
                    }
                    if (actual != wanted) {
                        return fail(std::format("a mark feature uses GPOS lookup type {}, which this baker does not read", actual));
                    }
                    parsed.subtables.push_back(subtable(at));
                }
                result.lookups_[script][target].push_back(std::move(parsed));
            }
        }
    }
    if (r.overrun) {
        return fail("the GPOS table is truncated or uses a format this baker does not read");
    }
    return result;
}

bool MarkPositioning::ignored(std::uint16_t flags, std::uint16_t glyph) const {
    const auto          found = glyphClasses_.find(glyph);
    const std::uint16_t cls   = found == glyphClasses_.end() ? 0 : found->second;
    return (cls == 1 && (flags & 0x0002u) != 0) || (cls == 2 && (flags & 0x0004u) != 0) || (cls == 3 && (flags & 0x0008u) != 0);
}

std::optional<Offset> MarkPositioning::offset(Script script, Target target, std::uint16_t attachee, std::uint16_t mark) const {
    std::optional<Offset> result;
    for (const Lookup& lookup : lookups_[static_cast<std::size_t>(script)][static_cast<std::size_t>(target)]) {
        if (ignored(lookup.flags, mark) || ignored(lookup.flags, attachee)) {
            continue;
        }
        for (const Subtable& table : lookup.subtables) {
            const auto m = table.marks.find(mark);
            const auto b = table.attachees.find(attachee);
            if (m == table.marks.end() || b == table.attachees.end() || m->second.first >= b->second.size()) {
                continue;
            }
            const auto& at = b->second[m->second.first];
            if (!at.has_value()) {
                continue;
            }
            result = Offset{at->x - m->second.second.x, at->y - m->second.second.y};
            break;  // the first subtable of a lookup that applies ends the lookup
        }
    }
    return result;
}

}  // namespace mdux::tools::gpos
