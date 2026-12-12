// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.gpos
// Role: Implementation of the `GPOS` mark anchor, pair kerning and cursive attachment readers.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// Compliance: ADR-086 Kerning, mark filtering and cursive attachment in the baker
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
// LLM: Every read goes through Reader, which latches an out-of-bounds flag instead of reading past the table; parse()
//      checks it once at the end, so no partial result escapes. Anchor formats 2 and 3 keep their design coordinates
//      only: the baker rasterises unhinted, so contour points and device tables have nothing to adjust. Every count a
//      table states is checked against `entryLimit` before a loop or a container is sized by it, because several
//      offsets may share one large array.

module;

module mdux.tools.gpos;

import std;
import mdux.tools.otlayout;

namespace mdux::tools::gpos {

namespace {

using otlayout::Reader;
using otlayout::coverage;

/// The most entries (pairs, anchors, records) one font may state across a parse, whatever its offsets share.
constexpr std::size_t entryLimit = std::size_t{1} << 20;

/// A budget of entries a parse may still read.
struct Budget {
    std::size_t left{entryLimit};
    bool        spent{false};

    /// Takes `count` entries, or latches `spent` when too few remain.
    [[nodiscard]] bool take(std::size_t count) {
        if (count > left) {
            spent = true;
            left  = 0;
            return false;
        }
        left -= count;
        return true;
    }
};

/// The bytes a `ValueRecord` of `format` occupies, or nullopt for a format with reserved bits.
[[nodiscard]] std::optional<std::size_t> valueSize(std::uint16_t format) {
    if ((format & 0xFF00u) != 0) {
        return std::nullopt;
    }
    return 2 * static_cast<std::size_t>(std::popcount(static_cast<unsigned>(format)));
}

/// A value record the kerning model can use: only a first glyph's advance may be nonzero.
struct PlainValue {
    std::int32_t xAdvance{0};
    bool         plain{true};
};

/// Reads a `ValueRecord` of `format` at `at`. Device offsets are ignored: the baker rasterises unhinted.
[[nodiscard]] PlainValue readValue(const Reader& r, std::size_t at, std::uint16_t format) {
    PlainValue    value;
    std::size_t   cursor = at;
    constexpr std::array<std::uint16_t, 4> adjusting{0x0001, 0x0002, 0x0004, 0x0008};
    for (const std::uint16_t bit : adjusting) {
        if ((format & bit) == 0) {
            continue;
        }
        const std::int16_t field = r.i16(cursor);
        cursor += 2;
        if (bit == 0x0004) {
            value.xAdvance = field;
        } else if (field != 0) {
            value.plain = false;
        }
    }
    return value;
}

/// The lookup indices the `featureTag` features of `scriptTag` name, and whether the script exists.
struct FeatureLookups {
    bool                    scriptPresent{false};
    std::set<std::uint16_t> indices;
};

/**
 * @brief The lookups of `featureTag` for `scriptTag`'s default language system.
 *
 * Every other language system of the script must name the same set. What is baked from them does not depend on the
 * text's language, so a font that kerns one language differently is refused rather than read as its default.
 */
[[nodiscard]] std::optional<FeatureLookups> featureLookups(const Reader& r, std::size_t scripts, std::size_t features, std::size_t featureCount,
                                                           std::string_view scriptTag, std::string_view featureTag, std::string& error) {
    FeatureLookups result;
    const auto     setOf = [&](std::size_t language) {
        std::set<std::uint16_t> indices;
        const auto              collect = [&](std::uint16_t index) {
            if (index >= featureCount) {
                r.overrun = true;
                return;
            }
            if (r.tag(features + 2 + 6 * index) != featureTag) {
                return;
            }
            const std::size_t feature = features + r.u16(features + 6 + 6 * index);
            for (std::size_t l = 0; l < r.u16(feature + 2) && !r.overrun; ++l) {
                indices.insert(r.u16(feature + 4 + 2 * l));
            }
        };
        // The required feature is not in the index array; 0xFFFF says there is none.
        if (const std::uint16_t required = r.u16(language + 2); required != 0xFFFF) {
            collect(required);
        }
        for (std::size_t f = 0; f < r.u16(language + 4) && !r.overrun; ++f) {
            collect(r.u16(language + 6 + 2 * f));
        }
        return indices;
    };
    for (std::size_t i = 0; i < r.u16(scripts) && !r.overrun; ++i) {
        if (r.tag(scripts + 2 + 6 * i) != scriptTag) {
            continue;
        }
        result.scriptPresent      = true;
        const std::size_t script  = scripts + r.u16(scripts + 6 + 6 * i);
        const std::size_t defined = r.u16(script);
        if (defined != 0) {
            result.indices = setOf(script + defined);
        }
        for (std::size_t l = 0; l < r.u16(script + 2) && !r.overrun; ++l) {
            if (setOf(script + r.u16(script + 8 + 6 * l)) != result.indices) {
                error = std::format("the script '{}' names a different '{}' lookup set for the language system '{}'", scriptTag, featureTag,
                                    r.tag(script + 4 + 6 * l));
                return std::nullopt;
            }
        }
        break;
    }
    if (r.overrun) {
        error = "the GPOS script or feature list is truncated";
        return std::nullopt;
    }
    return result;
}

}  // namespace

std::optional<MarkPositioning> MarkPositioning::parse(std::span<const std::byte> font, std::string& error, bool tier2, bool tier4) {
    const auto definitions = otlayout::Gdef::parse(font, error);
    return definitions.has_value() ? parse(font, *definitions, error, tier2, tier4) : std::nullopt;
}

std::optional<MarkPositioning> MarkPositioning::parse(std::span<const std::byte> font, const otlayout::Gdef& definitions, std::string& error,
                                                      bool tier2, bool tier4) {
    const auto fail = [&error](std::string message) -> std::optional<MarkPositioning> {
        error = std::move(message);
        return std::nullopt;
    };

    const auto gpos = otlayout::table(font, "GPOS");
    if (!gpos.has_value()) {
        return fail("the GPOS table runs past the end of the font");
    }
    const std::span<const std::byte> table = *gpos;
    if (table.empty()) {
        return fail("the font has no GPOS table to position marks with");
    }

    const Reader      r{table};
    const std::size_t scripts  = r.u16(4);
    const std::size_t features = r.u16(6);
    const std::size_t lookups  = r.u16(8);

    // The `mark` and `mkmk` lookup indices of one script's default language system, sorted.
    const auto lookupIndices = [&](std::string_view script) {
        std::array<std::set<std::uint16_t>, 3> indices;  // mark, mkmk, dist
        const bool indic = script == "dev2";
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
                const bool markFeature = tag == "mark" || (indic && (tag == "abvm" || tag == "blwm"));
                if (!markFeature && tag != "mkmk" && !(indic && tag == "dist")) {
                    return;
                }
                const std::size_t feature = features + r.u16(features + 6 + 6 * index);
                for (std::size_t l = 0; l < r.u16(feature + 2) && !r.overrun; ++l) {
                    indices[tag == "mkmk" ? 1 : tag == "dist" ? 2 : 0].insert(r.u16(feature + 4 + 2 * l));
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

    Budget budget;
    // The marks and the anchors of one attachee array, shared by mark-to-base, mark-to-ligature and mark-to-mark.
    const auto readMarks = [&](Subtable& result, std::size_t at, std::size_t markArray, std::uint16_t classes) {
        const auto marks = coverage(r, at + r.u16(at + 2));
        if (marks.size() != r.u16(markArray) || !budget.take(marks.size())) {
            r.overrun = true;
            return;
        }
        for (std::size_t i = 0; i < marks.size() && !r.overrun; ++i) {
            const std::uint16_t cls = r.u16(markArray + 2 + 4 * i);
            if (cls >= classes) {
                r.overrun = true;
                return;
            }
            result.marks[marks[i]] = {cls, anchor(markArray + r.u16(markArray + 4 + 4 * i))};
        }
    };
    const auto anchorsAt = [&](std::size_t first, std::size_t array, std::uint16_t classes) {
        Anchors anchors;
        for (std::size_t cls = 0; cls < classes && !r.overrun; ++cls) {
            const std::uint16_t offset = r.u16(first + 2 * cls);
            anchors.push_back(offset == 0 ? std::nullopt : std::optional{anchor(array + offset)});
        }
        return anchors;
    };

    // One subtable of type 4 or 6: they share their layout.
    const auto subtable = [&](std::size_t at) {
        Subtable result;
        if (r.u16(at) != 1) {
            r.overrun = true;
            return result;
        }
        const auto          attachees = coverage(r, at + r.u16(at + 4));
        const std::uint16_t classes   = r.u16(at + 6);
        const std::size_t   markArray = at + r.u16(at + 8);
        const std::size_t   baseArray = at + r.u16(at + 10);
        // No mark class means no mark to attach: a subtable that says so charges nothing for its attachees yet would
        // still be sized by their number, so it is refused rather than priced at zero.
        if (classes == 0) {
            r.overrun = true;
            return result;
        }
        readMarks(result, at, markArray, classes);
        if (attachees.size() != r.u16(baseArray) || !budget.take(attachees.size() * classes)) {
            r.overrun = true;
            return result;
        }
        for (std::size_t i = 0; i < attachees.size() && !r.overrun; ++i) {
            result.attachees[attachees[i]].push_back(anchorsAt(baseArray + 2 + 2 * i * classes, baseArray, classes));
        }
        return result;
    };

    // One subtable of type 5: a ligature holds the anchors of each of its components.
    const auto ligatureSubtable = [&](std::size_t at) {
        Subtable result;
        if (r.u16(at) != 1) {
            r.overrun = true;
            return result;
        }
        const auto          ligatures     = coverage(r, at + r.u16(at + 4));
        const std::uint16_t classes       = r.u16(at + 6);
        const std::size_t   markArray     = at + r.u16(at + 8);
        const std::size_t   ligatureArray = at + r.u16(at + 10);
        if (classes == 0 || !budget.take(ligatures.size())) {  // see `subtable`: a zero multiplier prices a row at nothing
            r.overrun = true;
            return result;
        }
        readMarks(result, at, markArray, classes);
        if (ligatures.size() != r.u16(ligatureArray)) {
            r.overrun = true;
            return result;
        }
        for (std::size_t i = 0; i < ligatures.size() && !r.overrun; ++i) {
            const std::size_t   attach     = ligatureArray + r.u16(ligatureArray + 2 + 2 * i);
            const std::uint16_t components = r.u16(attach);
            // A ligature has at least one component, and what it states must fit the table's budget.
            if (components == 0 || !budget.take(std::size_t{components} * classes)) {
                r.overrun = true;
                return result;
            }
            auto& rows = result.attachees[ligatures[i]];
            for (std::size_t c = 0; c < components && !r.overrun; ++c) {
                rows.push_back(anchorsAt(attach + 2 + 2 * c * classes, attach, classes));
            }
        }
        return result;
    };

    MarkPositioning result;
    result.definitions_ = definitions;
    constexpr std::array<std::string_view, 7> tags{"latn", "grek", "cyrl", "arab", "hebr", "dev2", "thai"};
    for (std::size_t script = 0; script < tags.size(); ++script) {
        const bool tierFour = script >= static_cast<std::size_t>(Script::Devanagari);
        if ((script >= 3 && script < 5 && !tier2) || (tierFour && !tier4)) {
            continue;
        }
        auto indices = lookupIndices(tags[script]);
        if (indices[0].empty() && indices[1].empty() && !tierFour) {
            indices = lookupIndices("DFLT");
        }
        for (const std::uint16_t index : indices[2]) {
            if (index >= r.u16(lookups)) {
                return fail("the dist feature names a lookup the font does not hold");
            }
            const std::size_t   lookup = lookups + r.u16(lookups + 2 + 2 * index);
            const std::uint16_t count  = r.u16(lookup + 4);
            if (r.u16(lookup + 2) != 0) {
                return fail("a dist lookup carries lookup flags, which this baker does not honour for spacing");
            }
            // OpenType applies the first subtable of a lookup that covers a glyph, and no other: later subtables of the same
            // lookup skip a glyph already matched, while separate lookups still add up.
            std::set<std::uint16_t> matched;
            for (std::size_t sub = 0; sub < count && !r.overrun; ++sub) {
                std::size_t   at     = lookup + r.u16(lookup + 6 + 2 * sub);
                std::uint16_t actual = r.u16(lookup);
                if (actual == 9) {
                    actual = r.u16(at + 2);
                    at += r.u32(at + 4);
                }
                const std::uint16_t format      = r.u16(at);
                const std::uint16_t valueFormat = r.u16(at + 4);
                if (actual != 1 || (format != 1 && format != 2) || (valueFormat & ~0x0005u) != 0 || valueFormat == 0) {
                    return fail("a dist lookup is not single positioning with an x placement and an x advance only, which is all this baker reads");
                }
                const std::vector<std::uint16_t> covered = otlayout::coverage(r, at + r.u16(at + 2));
                const std::size_t                values  = (valueFormat & 1u ? 1u : 0u) + (valueFormat & 4u ? 1u : 0u);
                if (format == 2 && r.u16(at + 6) != covered.size()) {
                    return fail("a dist lookup's value count is not its coverage's");
                }
                if (!budget.take(covered.size())) {
                    return fail("a dist lookup covers more glyphs than the baker's bound");
                }
                const auto record = [&](std::size_t from) {
                    Spacing spacing;
                    std::size_t cursor = from;
                    if ((valueFormat & 1u) != 0) {
                        spacing.xPlacement = r.i16(cursor);
                        cursor += 2;
                    }
                    if ((valueFormat & 4u) != 0) {
                        spacing.xAdvance = r.i16(cursor);
                    }
                    return spacing;
                };
                for (std::size_t g = 0; g < covered.size() && !r.overrun; ++g) {
                    if (!matched.insert(covered[g]).second) {
                        continue;
                    }
                    const Spacing spacing = format == 1 ? record(at + 6) : record(at + 8 + 2 * values * g);
                    Spacing&      total   = result.distances_[covered[g]];
                    total.xPlacement += spacing.xPlacement;
                    total.xAdvance += spacing.xAdvance;
                }
            }
        }
        for (std::size_t target = 0; target < 2; ++target) {
            for (const std::uint16_t index : indices[target]) {
                if (index >= r.u16(lookups)) {
                    return fail("a mark feature names a lookup the font does not hold");
                }
                const std::size_t   lookup = lookups + r.u16(lookups + 2 + 2 * index);
                const std::uint16_t type   = r.u16(lookup);
                const std::uint16_t flags  = r.u16(lookup + 2);
                if ((flags & 0xFF1Eu) != 0 && !definitions.present) {
                    return fail("a mark lookup skips or filters glyphs by class, and the font has no GDEF table to class them");
                }
                const std::size_t count   = r.u16(lookup + 4);
                std::uint16_t     markSet = 0;
                if ((flags & 0x0010u) != 0) {
                    markSet = r.u16(lookup + 6 + 2 * count);
                    if (markSet >= definitions.markSets.size()) {
                        return fail("a mark lookup names a mark filtering set the font's GDEF does not hold");
                    }
                }
                Lookup parsed{.flags = flags, .markSet = markSet, .subtables = {}};
                for (std::size_t s = 0; s < count && !r.overrun; ++s) {
                    std::size_t   at     = lookup + r.u16(lookup + 6 + 2 * s);
                    std::uint16_t actual = type;
                    if (type == 9) {
                        actual = r.u16(at + 2);
                        at += r.u32(at + 4);
                    }
                    // `mark` holds mark-to-base and mark-to-ligature; `mkmk` holds mark-to-mark.
                    const bool listed = target == 0 ? (actual == 4 || actual == 5) : actual == 6;
                    if (!listed) {
                        return fail(std::format("a mark feature uses GPOS lookup type {}, which this baker does not read", actual));
                    }
                    parsed.subtables.push_back(actual == 5 ? ligatureSubtable(at) : subtable(at));
                }
                result.lookups_[script][target].push_back(std::move(parsed));
            }
        }
    }
    if (r.overrun || budget.spent) {
        return fail("the GPOS table is truncated, over its bound, or uses a format this baker does not read");
    }
    return result;
}

std::optional<Spacing> MarkPositioning::spacing(Script script, std::uint16_t glyph) const {
    if (script != Script::Devanagari) {
        return std::nullopt;
    }
    const auto found = distances_.find(glyph);
    return found == distances_.end() ? std::nullopt : std::optional<Spacing>{found->second};
}

std::optional<Offset> MarkPositioning::offset(Script script, Target target, std::uint16_t attachee, std::uint16_t mark,
                                              std::optional<std::size_t> component) const {
    // A lookup's own skip flags apply to the attachee only as far as OpenType applies them: the ignore bits to a base,
    // the mark filters to a mark.
    constexpr std::uint16_t ignoreBits = 0x000E;
    std::optional<Offset>   result;
    for (const Lookup& lookup : lookups_[static_cast<std::size_t>(script)][static_cast<std::size_t>(target)]) {
        const std::uint16_t attacheeFlags = target == Target::Base ? static_cast<std::uint16_t>(lookup.flags & ignoreBits)
                                                                   : static_cast<std::uint16_t>(lookup.flags & ~ignoreBits);
        if (definitions_.skips(lookup.flags, lookup.markSet, mark) || definitions_.skips(attacheeFlags, lookup.markSet, attachee)) {
            continue;
        }
        for (const Subtable& table : lookup.subtables) {
            const auto m = table.marks.find(mark);
            const auto b = table.attachees.find(attachee);
            if (m == table.marks.end() || b == table.attachees.end()) {
                continue;
            }
            const std::size_t row = component.value_or(b->second.size() - 1);
            if (row >= b->second.size() || m->second.first >= b->second[row].size()) {
                continue;
            }
            const auto& at = b->second[row][m->second.first];
            if (!at.has_value()) {
                continue;
            }
            result = Offset{at->x - m->second.second.x, at->y - m->second.second.y};
            break;  // the first subtable of a lookup that applies ends the lookup
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Pair kerning
// ---------------------------------------------------------------------------

std::optional<Kerning> Kerning::parse(std::span<const std::byte> font, std::string& error, std::optional<KernSource> only) {
    const auto fail = [&error](std::string message) -> std::optional<Kerning> {
        error = std::move(message);
        return std::nullopt;
    };
    const auto definitions = otlayout::Gdef::parse(font, error);
    if (!definitions.has_value()) {
        return std::nullopt;
    }
    Kerning result;
    result.definitions_ = *definitions;
    Budget budget;

    // A source the recipe did not choose is not consulted: a malformed table of it does not block the bake.
    const auto gpos = otlayout::table(font, "GPOS");
    if (!gpos.has_value() && only != KernSource::Legacy) {
        return fail("the GPOS table runs past the end of the font");
    }
    if (only != KernSource::Legacy && !gpos->empty()) {
        const Reader r{*gpos};
        if (r.u16(0) != 1) {
            return fail("the GPOS table has a version this baker does not read");
        }
        const std::size_t scripts      = r.u16(4);
        const std::size_t features     = r.u16(6);
        const std::size_t lookups      = r.u16(8);
        const std::size_t featureCount = r.u16(features);
        const std::size_t lookupCount  = r.u16(lookups);
        if (r.overrun) {
            return fail("the GPOS table is truncated");
        }

        std::string reason;
        const auto  pairSubtable = [&](std::size_t at) {
            PairSubtable table;
            table.format                 = r.u16(at);
            const std::uint16_t first    = r.u16(at + 4);
            const std::uint16_t second   = r.u16(at + 6);
            const auto          firstSize  = valueSize(first);
            const auto          secondSize = valueSize(second);
            if ((table.format != 1 && table.format != 2) || !firstSize.has_value() || !secondSize.has_value()) {
                reason = "a kern lookup has a PairPos format or value format this baker does not read";
                r.overrun = true;
                return table;
            }
            const auto covered = coverage(r, at + r.u16(at + 2));
            if (!budget.take(covered.size())) {
                return table;
            }
            table.covered.insert(covered.begin(), covered.end());
            // A second value record also consumes the second glyph, which no one number can say.
            const bool secondUsed = second != 0;
            if (table.format == 1) {
                const std::size_t sets = r.u16(at + 8);
                if (sets != covered.size()) {
                    reason    = "a PairPos subtable's coverage and pair sets differ in number";
                    r.overrun = true;
                    return table;
                }
                const std::size_t record = 2 + *firstSize + *secondSize;
                for (std::size_t i = 0; i < sets && !r.overrun; ++i) {
                    const std::size_t set   = at + r.u16(at + 10 + 2 * i);
                    const std::size_t pairs = r.u16(set);
                    if (!budget.take(pairs)) {
                        return table;
                    }
                    // Every record in full, device offset fields and a second value record included, lies in the table:
                    // `readValue` reads only the fields a pair can use, so a truncated tail would otherwise go unseen.
                    if (r.overrun || set > r.bytes.size() || 2 + pairs * record > r.bytes.size() - set) {
                        reason    = "a PairPos pair set runs past its table";
                        r.overrun = true;
                        return table;
                    }
                    for (std::size_t k = 0; k < pairs && !r.overrun; ++k) {
                        const std::size_t   entry = set + 2 + k * record;
                        const std::uint16_t other = r.u16(entry);
                        const PlainValue    value = readValue(r, entry + 2, first);
                        const auto          key   = std::pair{covered[i], other};
                        if (table.pairs.contains(key)) {
                            reason    = "a PairPos pair set names the same second glyph twice";
                            r.overrun = true;
                            return table;
                        }
                        table.pairs[key] = Value{.xAdvance = value.xAdvance, .plain = value.plain && !secondUsed};
                    }
                }
            } else {
                table.firstClass     = otlayout::classDef(r, at + r.u16(at + 8));
                table.secondClass    = otlayout::classDef(r, at + r.u16(at + 10));
                if (!budget.take(table.firstClass.size() + table.secondClass.size())) {
                    return table;
                }
                table.firstClasses   = r.u16(at + 12);
                table.secondClasses  = r.u16(at + 14);
                const std::size_t cells  = std::size_t{table.firstClasses} * table.secondClasses;
                const std::size_t record = *firstSize + *secondSize;
                // The matrix must lie in the table: a count that cannot is refused before anything is sized by it.
                if (r.overrun || !budget.take(cells) || (record != 0 && cells > (r.bytes.size() - std::min(r.bytes.size(), at + 16)) / record)) {
                    reason    = "a PairPos class matrix runs past its table or over the baker's bound";
                    r.overrun = true;
                    return table;
                }
                table.matrix.reserve(cells);
                for (std::size_t cell = 0; cell < cells && !r.overrun; ++cell) {
                    const PlainValue value = readValue(r, at + 16 + cell * record, first);
                    table.matrix.push_back(Value{.xAdvance = value.xAdvance, .plain = value.plain && !secondUsed});
                }
            }
            return table;
        };

        std::map<std::uint16_t, std::size_t> parsed;  // lookup index -> position in lookupTable_
        constexpr std::array<std::string_view, 3> tags{"latn", "grek", "cyrl"};
        for (std::size_t script = 0; script < tags.size(); ++script) {
            auto found = featureLookups(r, scripts, features, featureCount, tags[script], "kern", error);
            if (!found.has_value()) {
                return std::nullopt;
            }
            if (!found->scriptPresent) {
                found = featureLookups(r, scripts, features, featureCount, "DFLT", "kern", error);
                if (!found.has_value()) {
                    return std::nullopt;
                }
            }
            // The set is ordered by lookup index, which is the order lookups apply in, whatever order features listed them.
            for (const std::uint16_t index : found->indices) {
                if (index >= lookupCount) {
                    return fail("a kern feature names a lookup the font does not hold");
                }
                auto place = parsed.find(index);
                if (place == parsed.end()) {
                    const std::size_t   lookup = lookups + r.u16(lookups + 2 + 2 * index);
                    const std::uint16_t type   = r.u16(lookup);
                    const std::uint16_t flags  = r.u16(lookup + 2);
                    if ((flags & 0xFF1Eu) != 0 && !definitions->present) {
                        return fail("a kern lookup skips or filters glyphs by class, and the font has no GDEF table to class them");
                    }
                    const std::size_t count   = r.u16(lookup + 4);
                    std::uint16_t     markSet = 0;
                    if ((flags & 0x0010u) != 0) {
                        markSet = r.u16(lookup + 6 + 2 * count);
                        if (markSet >= definitions->markSets.size()) {
                            return fail("a kern lookup names a mark filtering set the font's GDEF does not hold");
                        }
                    }
                    Lookup lookupParsed{.flags = flags, .markSet = markSet, .subtables = {}};
                    for (std::size_t s = 0; s < count && !r.overrun; ++s) {
                        std::size_t   at     = lookup + r.u16(lookup + 6 + 2 * s);
                        std::uint16_t actual = type;
                        if (type == 9) {
                            if (r.u16(at) != 1) {
                                r.overrun = true;
                                break;
                            }
                            actual = r.u16(at + 2);
                            at += r.u32(at + 4);
                        }
                        if (actual != 2) {
                            return fail(std::format("the kern feature uses GPOS lookup type {}, which this baker does not read", actual));
                        }
                        lookupParsed.subtables.push_back(pairSubtable(at));
                    }
                    // A lookup that could not be read is refused here, with its own reason, before another script's read can
                    // replace it with a less specific one.
                    if (r.overrun || budget.spent) {
                        return fail(reason.empty() ? "the GPOS table is truncated, over its bound, or uses a format this baker does not read" : reason);
                    }
                    result.lookupTable_.push_back(std::move(lookupParsed));
                    place = parsed.emplace(index, result.lookupTable_.size() - 1).first;
                }
                result.scriptLookups_[script].push_back(place->second);
            }
        }
        if (r.overrun || budget.spent) {
            return fail(reason.empty() ? "the GPOS table is truncated, over its bound, or uses a format this baker does not read" : reason);
        }
        if (std::ranges::any_of(result.scriptLookups_, [](const auto& indices) { return !indices.empty(); })) {
            result.source_  = KernSource::Gpos;
            result.hasGpos_ = true;
        }
    }

    // The legacy `kern` table: version 0, horizontal format 0 subtables.
    const auto kernTable = otlayout::table(font, "kern");
    if (only == KernSource::Gpos) {
        result.legacyPresent_ = kernTable.has_value() && !kernTable->empty();  // noted, not read
        return result;
    }
    if (!kernTable.has_value()) {
        return fail("the kern table runs past the end of the font");
    }
    if (!kernTable->empty()) {
        const Reader        k{*kernTable};
        const std::uint16_t tables = k.u16(2);
        if (k.u16(0) != 0) {
            return fail("the kern table has a version this baker does not read");
        }
        std::size_t at = 4;
        for (std::size_t t = 0; t < tables && !k.overrun; ++t) {
            const std::uint16_t subVersion = k.u16(at);
            const std::uint16_t length     = k.u16(at + 2);
            const std::uint16_t coverageBits = k.u16(at + 4);
            if (k.overrun || subVersion != 0 || length < 6) {
                return fail("a kern subtable is truncated or has a version this baker does not read");
            }
            // Every subtable, one this baker skips included, lies whole in the table: a declared length is what the
            // next subtable's position and the table's end are judged by.
            if (at > k.bytes.size() || length > k.bytes.size() - at) {
                return fail("a kern subtable's declared length runs past the end of the table");
            }
            const std::size_t next = at + length;
            if ((coverageBits & 0x0001u) != 0) {  // horizontal; a vertical subtable is not read
                if ((coverageBits & 0x0006u) != 0 || (coverageBits >> 8) != 0) {
                    return fail("a horizontal kern subtable is a minimum, cross-stream or non-zero format, which this baker does not read");
                }
                const std::size_t pairs = k.u16(at + 6);
                if (length != 14 + 6 * pairs || !budget.take(pairs)) {
                    return fail("a kern subtable's length does not match its pair count");
                }
                LegacyTable table;
                table.overriding = (coverageBits & 0x0008u) != 0;
                for (std::size_t i = 0; i < pairs && !k.overrun; ++i) {
                    const std::size_t entry = at + 14 + 6 * i;
                    const auto        key   = std::pair{k.u16(entry), k.u16(entry + 2)};
                    if (table.pairs.contains(key)) {
                        return fail("a kern subtable lists the same pair twice");
                    }
                    table.pairs[key] = k.i16(entry + 4);
                }
                result.legacy_.push_back(std::move(table));
            }
            at = next;
        }
        if (k.overrun || budget.spent) {
            return fail("the kern table is truncated or over the baker's bound");
        }
        result.legacyPresent_ = true;
        if (result.source_ == KernSource::None && !result.legacy_.empty()) {
            result.source_ = KernSource::Legacy;
        }
    }
    return result;
}

const Kerning::Value* Kerning::find(const Lookup& lookup, std::uint16_t first, std::uint16_t second) const {
    // A lookup that skips either glyph of the pair (by IgnoreBaseGlyphs, IgnoreLigatures, IgnoreMarks, a mark
    // filtering set or an attachment class) never pairs them: it starts on neither a skipped first glyph nor,
    // adjacent, a skipped second one. Parse refused a font that needs GDEF classes and has none (ADR-086 D5).
    if (definitions_.skips(lookup.flags, lookup.markSet, first) || definitions_.skips(lookup.flags, lookup.markSet, second)) {
        return nullptr;
    }
    for (const PairSubtable& table : lookup.subtables) {
        if (!table.covered.contains(first)) {
            continue;
        }
        if (table.format == 1) {
            if (const auto found = table.pairs.find({first, second}); found != table.pairs.end()) {
                return &found->second;
            }
        } else {
            const auto a = table.firstClass.find(first);
            const auto b = table.secondClass.find(second);
            const std::size_t one = a == table.firstClass.end() ? 0 : a->second;
            const std::size_t two = b == table.secondClass.end() ? 0 : b->second;
            if (one < table.firstClasses && two < table.secondClasses) {
                return &table.matrix[one * table.secondClasses + two];
            }
        }
        // this subtable does not hold the pair; the next may
    }
    return nullptr;  // the first subtable of a lookup that holds the pair ends the lookup
}

KernValue Kerning::evaluate(const std::vector<std::size_t>& indices, std::uint16_t first, std::uint16_t second) const {
    KernValue result;
    for (const std::size_t index : indices) {
        if (const Value* value = find(lookupTable_[index], first, second); value != nullptr) {
            result.matched = true;
            result.value += value->xAdvance;
            if (!value->plain) {
                result.unrepresentable = true;
            }
        }
    }
    return result;
}

KernValue Kerning::gpos(Script script, std::uint16_t first, std::uint16_t second) const {
    if (static_cast<std::size_t>(script) >= scriptLookups_.size()) {
        return {};  // Arabic and Hebrew are not kerned (ADR-088)
    }
    return evaluate(scriptLookups_[static_cast<std::size_t>(script)], first, second);
}

KernValue Kerning::legacy(std::uint16_t first, std::uint16_t second) const {
    KernValue result;
    for (const LegacyTable& table : legacy_) {
        const auto found = table.pairs.find({first, second});
        if (found == table.pairs.end()) {
            continue;
        }
        result.matched = true;
        result.value   = table.overriding ? found->second : result.value + found->second;
    }
    return result;
}

KernValue Kerning::adjustment(Script script, std::uint16_t first, std::uint16_t second) const {
    switch (source_) {
        case KernSource::Gpos:
            return gpos(script, first, second);
        case KernSource::Legacy:
            return legacy(first, second);
        case KernSource::None:
            break;
    }
    return {};
}

Kerning::Crossing Kerning::crossing(Script script, std::uint16_t first, std::uint16_t second, std::span<const std::uint16_t> marks) const {
    if (source_ == KernSource::None) {
        return Crossing::Passes;
    }
    if (source_ == KernSource::Legacy) {
        return Crossing::Blocked;
    }
    if (static_cast<std::size_t>(script) >= scriptLookups_.size()) {
        return Crossing::Passes;  // no lookup of a script that is not kerned holds the pair
    }
    // Lookup by lookup, never netted: two lookups that cancel in the adjacent sum are still two answers across a mark.
    std::size_t holding = 0;
    std::size_t passing = 0;
    for (const std::size_t index : scriptLookups_[static_cast<std::size_t>(script)]) {
        const Lookup& lookup = lookupTable_[index];
        if (find(lookup, first, second) == nullptr) {
            continue;
        }
        ++holding;
        if (std::ranges::all_of(marks, [&](std::uint16_t mark) { return definitions_.skips(lookup.flags, lookup.markSet, mark); })) {
            ++passing;
        }
    }
    if (passing == holding) {
        return Crossing::Passes;
    }
    return passing == 0 ? Crossing::Blocked : Crossing::Mixed;
}

// ---------------------------------------------------------------------------
// Cursive attachment
// ---------------------------------------------------------------------------

std::optional<Cursive> Cursive::parse(std::span<const std::byte> font, const otlayout::Gdef& definitions, std::string_view scriptTag,
                                      std::string& error) {
    const auto fail = [&error](std::string message) -> std::optional<Cursive> {
        error = std::move(message);
        return std::nullopt;
    };
    const auto gpos = otlayout::table(font, "GPOS");
    if (!gpos.has_value()) {
        return fail("the GPOS table runs past the end of the font");
    }
    Cursive result;
    result.definitions_ = definitions;
    if (gpos->empty()) {
        return result;
    }
    const Reader r{*gpos};
    if (r.u16(0) != 1) {
        return fail("the GPOS table has a version this baker does not read");
    }
    const std::size_t scripts      = r.u16(4);
    const std::size_t features     = r.u16(6);
    const std::size_t lookups      = r.u16(8);
    const std::size_t featureCount = r.u16(features);
    const std::size_t lookupCount  = r.u16(lookups);
    if (r.overrun) {
        return fail("the GPOS table is truncated");
    }
    auto found = featureLookups(r, scripts, features, featureCount, scriptTag, "curs", error);
    if (!found.has_value()) {
        return std::nullopt;
    }
    if (!found->scriptPresent) {
        found = featureLookups(r, scripts, features, featureCount, "DFLT", "curs", error);
        if (!found.has_value()) {
            return std::nullopt;
        }
    }
    Budget budget;
    const auto anchor = [&r](std::size_t at, std::size_t base) -> std::optional<Anchor> {
        const std::uint16_t offset = r.u16(at);
        if (offset == 0) {
            return std::nullopt;
        }
        const std::uint16_t format = r.u16(base + offset);
        if (format < 1 || format > 3) {
            r.overrun = true;
        }
        return Anchor{r.i16(base + offset + 2), r.i16(base + offset + 4)};
    };
    for (const std::uint16_t index : found->indices) {
        if (index >= lookupCount) {
            return fail("a curs feature names a lookup the font does not hold");
        }
        const std::size_t   lookup = lookups + r.u16(lookups + 2 + 2 * index);
        const std::uint16_t type   = r.u16(lookup);
        const std::uint16_t flags  = r.u16(lookup + 2);
        if ((flags & 0xFF1Eu) != 0 && !definitions.present) {
            return fail("a curs lookup skips or filters glyphs by class, and the font has no GDEF table to class them");
        }
        const std::size_t count   = r.u16(lookup + 4);
        std::uint16_t     markSet = 0;
        if ((flags & 0x0010u) != 0) {
            markSet = r.u16(lookup + 6 + 2 * count);
            if (markSet >= definitions.markSets.size()) {
                return fail("a curs lookup names a mark filtering set the font's GDEF does not hold");
            }
        }
        Lookup parsed{.flags = flags, .markSet = markSet, .subtables = {}};
        for (std::size_t s = 0; s < count && !r.overrun; ++s) {
            std::size_t   at     = lookup + r.u16(lookup + 6 + 2 * s);
            std::uint16_t actual = type;
            if (type == 9) {
                if (r.u16(at) != 1) {
                    r.overrun = true;
                    break;
                }
                actual = r.u16(at + 2);
                at += r.u32(at + 4);
            }
            if (actual != 3) {
                return fail(std::format("the curs feature uses GPOS lookup type {}, which this baker does not read", actual));
            }
            Subtable subtable;
            if (r.u16(at) != 1) {
                r.overrun = true;
                break;
            }
            const auto        covered = coverage(r, at + r.u16(at + 2));
            const std::size_t records = r.u16(at + 4);
            if (records != covered.size() || !budget.take(records)) {
                return fail("a CursivePos subtable's coverage and records differ in number, or exceed the baker's bound");
            }
            for (std::size_t i = 0; i < records && !r.overrun; ++i) {
                Record record;
                record.entry               = anchor(at + 6 + 4 * i, at);
                record.exit                = anchor(at + 8 + 4 * i, at);
                subtable.records[covered[i]] = record;
            }
            parsed.subtables.push_back(std::move(subtable));
        }
        result.lookups_.push_back(std::move(parsed));
    }
    if (r.overrun || budget.spent) {
        return fail("the GPOS table is truncated, over its bound, or uses a format this baker does not read");
    }
    // Lookups apply in lookup-list order. The set is ordered by index already, and that is the order kept.
    return result;
}

std::optional<std::vector<CursivePlacement>> Cursive::attach(std::span<const CursiveGlyph> glyphs, bool rightToLeft, std::string& error) const {
    const auto fail = [&error](std::string message) -> std::optional<std::vector<CursivePlacement>> {
        error = std::move(message);
        return std::nullopt;
    };
    const std::size_t count = glyphs.size();
    if (count > maxGlyphs) {
        return fail(std::format("a run of {} glyphs exceeds the {} the baker attaches", count, maxGlyphs));
    }
    constexpr std::size_t none = std::numeric_limits<std::size_t>::max();
    std::vector<CursivePlacement> placed(count);
    std::vector<std::size_t>      parent(count, none);
    std::vector<std::int64_t>     own(count, 0);  // the glyph's own vertical step from the one it hangs on
    for (std::size_t i = 0; i < count; ++i) {
        placed[i].advance = glyphs[i].advance;
    }

    for (const Lookup& lookup : lookups_) {
        const bool          chainsToNext = (lookup.flags & 0x0001u) != 0;  // RightToLeft: the earlier glyph hangs on the later one
        const auto          skipped      = [&](std::size_t position) {
            return definitions_.skips(lookup.flags, lookup.markSet, glyphs[position].id);
        };
        for (std::size_t j = 0; j < count; ++j) {
            if (skipped(j)) {
                continue;
            }
            // The glyph before it that the lookup does not skip.
            std::size_t before = j;
            do {
                if (before == 0) {
                    before = none;
                    break;
                }
                --before;
            } while (skipped(before));
            if (before == none) {
                continue;
            }
            for (const Subtable& table : lookup.subtables) {
                const auto entering = table.records.find(glyphs[j].id);
                const auto leaving  = table.records.find(glyphs[before].id);
                if (entering == table.records.end() || leaving == table.records.end() || !entering->second.entry.has_value()
                    || !leaving->second.exit.has_value()) {
                    continue;
                }
                const Anchor&       entry = *entering->second.entry;
                const Anchor&       exit  = *leaving->second.exit;
                CursivePlacement&   from  = placed[before];
                CursivePlacement&   to    = placed[j];
                if (!rightToLeft) {
                    from.advance = std::int64_t{exit.x} + from.xOffset;
                    const std::int64_t d = std::int64_t{entry.x} + to.xOffset;
                    to.advance -= d;
                    to.xOffset -= d;
                } else {
                    const std::int64_t d = std::int64_t{exit.x} + from.xOffset;
                    from.advance -= d;
                    from.xOffset -= d;
                    to.advance = std::int64_t{entry.x} + to.xOffset;
                }
                if (chainsToNext) {
                    parent[before] = j;
                    own[before]    = std::int64_t{entry.y} - exit.y;
                } else {
                    parent[j] = before;
                    own[j]    = std::int64_t{exit.y} - entry.y;
                }
                break;
            }
        }
    }

    // Each glyph's height is its own step plus its parent's, which is resolved first. A chain that returns to a glyph
    // it has already passed is a loop, which no baseline can satisfy.
    std::vector<std::uint8_t> state(count, 0);  // 0 unresolved, 1 resolving, 2 resolved
    for (std::size_t start = 0; start < count; ++start) {
        std::vector<std::size_t> path;
        std::size_t              at = start;
        while (at != none && state[at] == 0) {
            state[at] = 1;
            path.push_back(at);
            at = parent[at];
        }
        if (at != none && state[at] == 1) {
            return fail("a cursive chain loops back on itself");
        }
        // `at` is resolved or the end of the chain; walk back down, adding each step to what it hangs on.
        std::int64_t base = at == none ? 0 : placed[at].yOffset;
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            // At most `maxGlyphs` steps of at most two 16-bit anchors apart, far inside 32 bits.
            base += own[*it];
            placed[*it].yOffset = base;
            state[*it]          = 2;
        }
    }
    for (const CursivePlacement& one : placed) {
        constexpr std::int64_t limit = std::int64_t{1} << 30;
        if (one.yOffset > limit || one.yOffset < -limit || one.xOffset > limit || one.xOffset < -limit || one.advance > limit || one.advance < -limit) {
            return fail("a cursive offset leaves the range the baker bounds");
        }
    }
    return placed;
}

}  // namespace mdux::tools::gpos
