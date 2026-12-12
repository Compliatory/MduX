// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.gsub
// Role: Parsing and applying `GSUB` lookup types 1, 2, 4, 5, 6 and 7 for the closed feature lists of Tiers 1, 2 and 4.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-028 Script support, shaping in the baker (D3: LookupList order, integers only)
// Compliance: ADR-065 Glyph substitution and glyph-keyed font packages
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: Lookups apply in LookupList order over the whole sequence. Parsing and application are both bounded (entries,
//      nesting depth, steps, sequence length) because the font is untrusted. The Arabic stages are in apply(): a
//      positional lookup is tried only at a glyph of its form, and a nested lookup is not gated.

module;

module mdux.tools.gsub;

import std;
import mdux.tools.joining;
import mdux.tools.otlayout;

namespace mdux::tools::gsub {

namespace {

using otlayout::Reader;

constexpr std::size_t maxEntries  = std::size_t{1} << 20;  ///< glyphs held across all parsed subtables
constexpr std::size_t maxSequence = 4096;
constexpr std::size_t maxDepth    = 6;
constexpr std::size_t maxSteps    = std::size_t{1} << 16;

}  // namespace

std::optional<Substitution> Substitution::parse(std::span<const std::byte> font, std::string& error, bool tier2, bool tier4) {
    const auto fail = [&error](std::string message) -> std::optional<Substitution> {
        error = std::move(message);
        return std::nullopt;
    };
    Substitution result;
    auto         definitions = otlayout::Gdef::parse(font, error);
    if (!definitions.has_value()) {
        return std::nullopt;
    }
    result.gdef_    = std::move(*definitions);
    result.tier2_   = tier2;
    result.tier4_   = tier4;
    const auto bytes = otlayout::table(font, "GSUB");
    if (!bytes.has_value()) {
        return fail("the GSUB table runs past the end of the font");
    }
    if (bytes->empty()) {
        return result;
    }
    const Reader r{*bytes};
    if (r.u16(0) != 1) {
        return fail("the GSUB table has a version this baker does not read");
    }
    const std::size_t scripts  = r.u16(4);
    const std::size_t features = r.u16(6);
    const std::size_t lookups  = r.u16(8);

    std::size_t entries = 0;
    const auto  spend   = [&](std::size_t count) {
        entries += count + 1;
        if (entries > maxEntries) {
            r.overrun = true;
        }
        return !r.overrun;
    };

    // Which lookups each script and language system names, by feature.
    const std::size_t lookupCount  = r.u16(lookups);
    const std::size_t featureCount = r.u16(features);
    const auto        select       = [&](std::size_t language, std::span<const std::string_view> list, bool strict) {
        Selection  selection;
        const auto collect = [&](std::uint16_t index, bool required) {
            if (index >= featureCount) {
                r.overrun = true;
                return;
            }
            const std::string tag    = r.tag(features + 2 + 6 * index);
            const bool        listed = std::ranges::find(list, std::string_view{tag}) != list.end();
            // A Tier 4 script also keeps the lookups of a default-on feature the baker does not apply, so that a string reaching one is refused.
            const bool unapplied = strict && std::ranges::find(unappliedDefaultFeatures, std::string_view{tag}) != unappliedDefaultFeatures.end();
            if (!listed && !required && !unapplied) {
                return;
            }
            const std::size_t   feature = features + r.u16(features + 6 + 6 * index);
            const std::uint16_t count   = r.u16(feature + 2);
            for (std::size_t l = 0; l < count && spend(0); ++l) {
                const std::uint16_t lookup = r.u16(feature + 4 + 2 * l);
                if (lookup >= lookupCount) {
                    r.overrun = true;
                    break;
                }
                (listed ? selection.lookups : selection.unlisted).insert(lookup);
                if (listed) {
                    selection.byFeature[tag].insert(lookup);
                }
            }
        };
        if (const std::uint16_t required = r.u16(language + 2); required != 0xFFFF) {
            collect(required, true);
        }
        const std::uint16_t count = r.u16(language + 4);
        for (std::size_t f = 0; f < count && spend(0); ++f) {
            collect(r.u16(language + 6 + 2 * f), false);
        }
        return selection;
    };
    constexpr std::array<std::string_view, 7> tags{"latn", "grek", "cyrl", "arab", "hebr", "dev2", "thai"};
    const std::uint16_t                       scriptCount = r.u16(scripts);
    for (std::size_t script = 0; script < tags.size(); ++script) {
        const bool tierFour = script >= static_cast<std::size_t>(Script::Devanagari);
        if ((script >= 3 && script < 5 && !tier2) || (tierFour && !tier4)) {
            continue;
        }
        const std::span<const std::string_view> list = script == static_cast<std::size_t>(Script::Arabic)       ? std::span<const std::string_view>{arabicFeatures}
                                                       : script == static_cast<std::size_t>(Script::Devanagari) ? std::span<const std::string_view>{devanagariFeatures}
                                                       : script == static_cast<std::size_t>(Script::Thai)       ? std::span<const std::string_view>{thaiFeatures}
                                                                                                                : std::span<const std::string_view>{tier1Features};
        std::optional<std::size_t> found;
        std::optional<std::size_t> fallback;
        for (std::size_t i = 0; i < scriptCount && !r.overrun; ++i) {
            const std::string tag = r.tag(scripts + 2 + 6 * i);
            const std::size_t at  = scripts + r.u16(scripts + 6 + 6 * i);
            if (tag == tags[script]) {
                found = at;
            } else if (tag == "DFLT" && !tierFour) {  // a Tier 4 script the font does not declare is refused, not read as the default's
                fallback = at;
            }
        }
        const std::optional<std::size_t> table = found.has_value() ? found : fallback;
        if (!table.has_value()) {
            continue;
        }
        auto& selections = result.selections_[script];
        if (const std::uint16_t at = r.u16(*table); at != 0) {
            selections[""] = select(*table + at, list, tierFour);
        }
        const std::uint16_t languages = r.u16(*table + 2);
        for (std::size_t i = 0; i < languages && spend(0); ++i) {
            selections[r.tag(*table + 4 + 6 * i)] = select(*table + r.u16(*table + 8 + 6 * i), list, tierFour);
        }
    }

    const auto readGlyphs = [&](std::size_t at, std::size_t count) {
        std::vector<std::uint16_t> glyphs;
        for (std::size_t i = 0; i < count && !r.overrun; ++i) {
            glyphs.push_back(r.u16(at + 2 * i));
        }
        spend(glyphs.size());
        return glyphs;
    };
    const auto covered = [&](std::size_t at) {
        std::vector<std::uint16_t> glyphs = otlayout::coverage(r, at);
        spend(glyphs.size());
        return glyphs;
    };
    const auto one = [](std::uint16_t glyph) { return Matcher{.glyphs = {glyph}, .complement = false}; };
    const auto set = [&](std::size_t at) {
        const std::vector<std::uint16_t> glyphs = covered(at);
        return Matcher{.glyphs = {glyphs.begin(), glyphs.end()}, .complement = false};
    };
    const auto ofClass = [&](const std::map<std::uint16_t, std::uint16_t>& classes, std::uint16_t value) {
        Matcher matcher{.glyphs = {}, .complement = value == 0};
        for (const auto& [glyph, cls] : classes) {
            if (value == 0 || cls == value) {
                matcher.glyphs.insert(glyph);
            }
        }
        spend(matcher.glyphs.size());
        return matcher;
    };
    const auto records = [&](std::size_t at, std::size_t count, std::size_t inputs, Rule& rule) {
        for (std::size_t i = 0; i < count && spend(1); ++i) {
            const std::uint16_t position = r.u16(at + 4 * i);
            const std::uint16_t lookup   = r.u16(at + 2 + 4 * i);
            if (position >= inputs || lookup >= lookupCount) {
                r.overrun = true;
                break;
            }
            rule.records.emplace_back(position, lookup);
        }
    };

    /// A contextual (`chained` false) or chaining contextual subtable of any of the three formats.
    const auto context = [&](std::size_t at, bool chained, Subtable& result_) {
        const std::uint16_t format = r.u16(at);
        if (format == 3) {
            Rule        rule;
            std::size_t cursor = at + 2;
            const auto  sets   = [&](std::size_t count, std::vector<Matcher>& into) {
                for (std::size_t i = 0; i < count && spend(0); ++i) {
                    into.push_back(set(at + r.u16(cursor + 2 * i)));
                }
                cursor += 2 * count;
            };
            std::size_t recordCount = 0;
            if (chained) {
                const std::uint16_t back = r.u16(cursor);
                cursor += 2;
                sets(back, rule.backtrack);
                const std::uint16_t input = r.u16(cursor);
                cursor += 2;
                sets(input, rule.input);
                const std::uint16_t ahead = r.u16(cursor);
                cursor += 2;
                sets(ahead, rule.lookahead);
                recordCount = r.u16(cursor);
                cursor += 2;
            } else {
                const std::uint16_t input = r.u16(cursor);
                recordCount               = r.u16(cursor + 2);
                cursor += 4;
                sets(input, rule.input);
            }
            if (rule.input.empty()) {
                r.overrun = true;
                return;
            }
            records(cursor, recordCount, rule.input.size(), rule);
            result_.rules.push_back(std::move(rule));
            return;
        }
        if (format != 1 && format != 2) {
            r.overrun = true;
            return;
        }
        const std::vector<std::uint16_t>       first = covered(at + r.u16(at + 2));
        std::map<std::uint16_t, std::uint16_t> backClasses;
        std::map<std::uint16_t, std::uint16_t> inputClasses;
        std::map<std::uint16_t, std::uint16_t> aheadClasses;
        std::size_t                            sets = at + 4;
        if (format == 2) {
            const auto classes = [&](std::size_t field) {
                const std::uint16_t offset = r.u16(field);
                auto                found  = offset == 0 ? std::map<std::uint16_t, std::uint16_t>{} : otlayout::classDef(r, at + offset);
                spend(found.size());
                return found;
            };
            if (chained) {
                backClasses  = classes(at + 4);
                inputClasses = classes(at + 6);
                aheadClasses = classes(at + 8);
                sets         = at + 10;
            } else {
                inputClasses = classes(at + 4);
                sets         = at + 6;
            }
        }
        const std::uint16_t setCount = r.u16(sets);
        if (format == 1 && setCount > first.size()) {
            r.overrun = true;
            return;
        }
        for (std::size_t s = 0; s < setCount && spend(0); ++s) {
            const std::uint16_t setOffset = r.u16(sets + 2 + 2 * s);
            if (setOffset == 0) {
                continue;
            }
            // The glyph at the position: the covered glyph (format 1), or the covered glyphs of this class (format 2).
            Matcher head;
            if (format == 1) {
                head = one(first[s]);
            } else {
                for (const std::uint16_t glyph : first) {
                    const auto cls = inputClasses.find(glyph);
                    if ((cls == inputClasses.end() ? 0u : cls->second) == s) {
                        head.glyphs.insert(glyph);
                    }
                }
                spend(head.glyphs.size());
            }
            const std::size_t   ruleSet   = at + setOffset;
            const std::uint16_t ruleCount = r.u16(ruleSet);
            for (std::size_t k = 0; k < ruleCount && spend(0); ++k) {
                std::size_t cursor = ruleSet + r.u16(ruleSet + 2 + 2 * k);
                Rule        rule;
                rule.input.push_back(head);
                const auto values = [&](std::size_t count, std::vector<Matcher>& into, const std::map<std::uint16_t, std::uint16_t>& classes) {
                    for (const std::uint16_t value : readGlyphs(cursor, count)) {
                        into.push_back(format == 1 ? one(value) : ofClass(classes, value));
                    }
                    cursor += 2 * count;
                };
                std::size_t recordCount = 0;
                if (chained) {
                    const std::uint16_t back = r.u16(cursor);
                    cursor += 2;
                    values(back, rule.backtrack, backClasses);
                    const std::uint16_t input = r.u16(cursor);
                    cursor += 2;
                    if (input == 0) {
                        r.overrun = true;
                        break;
                    }
                    values(input - 1u, rule.input, inputClasses);
                    const std::uint16_t ahead = r.u16(cursor);
                    cursor += 2;
                    values(ahead, rule.lookahead, aheadClasses);
                    recordCount = r.u16(cursor);
                    cursor += 2;
                } else {
                    const std::uint16_t input = r.u16(cursor);
                    recordCount               = r.u16(cursor + 2);
                    cursor += 4;
                    if (input == 0) {
                        r.overrun = true;
                        break;
                    }
                    values(input - 1u, rule.input, inputClasses);
                }
                records(cursor, recordCount, rule.input.size(), rule);
                result_.rules.push_back(std::move(rule));
            }
        }
    };

    const auto subtable = [&](std::uint16_t type, std::size_t at, Lookup& lookup) {
        Subtable            parsed;
        const std::uint16_t format = r.u16(at);
        switch (type) {
            case 1: {
                const std::vector<std::uint16_t> from = covered(at + r.u16(at + 2));
                if (format == 1) {
                    const std::uint16_t delta = r.u16(at + 4);
                    for (const std::uint16_t glyph : from) {
                        parsed.replacements[glyph] = {static_cast<std::uint16_t>(glyph + delta)};
                    }
                } else if (format == 2 && r.u16(at + 4) == from.size()) {
                    const std::vector<std::uint16_t> to = readGlyphs(at + 6, from.size());
                    for (std::size_t i = 0; i < from.size() && i < to.size(); ++i) {
                        parsed.replacements[from[i]] = {to[i]};
                    }
                } else {
                    r.overrun = true;
                }
                break;
            }
            case 2: {
                const std::vector<std::uint16_t> from = covered(at + r.u16(at + 2));
                if (format != 1 || r.u16(at + 4) != from.size()) {
                    r.overrun = true;
                    break;
                }
                for (std::size_t i = 0; i < from.size() && spend(0); ++i) {
                    const std::size_t   sequence = at + r.u16(at + 6 + 2 * i);
                    const std::uint16_t count    = r.u16(sequence);
                    if (count == 0) {  // a deletion, which the specification does not permit
                        r.overrun = true;
                        break;
                    }
                    parsed.replacements[from[i]] = readGlyphs(sequence + 2, count);
                }
                break;
            }
            case 4: {
                const std::vector<std::uint16_t> from = covered(at + r.u16(at + 2));
                if (format != 1 || r.u16(at + 4) != from.size()) {
                    r.overrun = true;
                    break;
                }
                for (std::size_t i = 0; i < from.size() && spend(0); ++i) {
                    const std::size_t   ligatureSet = at + r.u16(at + 6 + 2 * i);
                    const std::uint16_t count       = r.u16(ligatureSet);
                    for (std::size_t l = 0; l < count && spend(0); ++l) {
                        const std::size_t   ligature   = ligatureSet + r.u16(ligatureSet + 2 + 2 * l);
                        const std::uint16_t components = r.u16(ligature + 2);
                        if (components == 0) {
                            r.overrun = true;
                            break;
                        }
                        parsed.ligatures[from[i]].push_back({r.u16(ligature), readGlyphs(ligature + 4, components - 1u)});
                    }
                }
                break;
            }
            case 5: context(at, false, parsed); break;
            case 6: context(at, true, parsed); break;
            case 3: {  // alternate: no feature of the list selects one, so reaching it is refused
                for (const std::uint16_t glyph : covered(at + r.u16(at + 2))) {
                    lookup.refused.insert(glyph);
                }
                break;
            }
            case 8: {  // reverse chaining: no tier needs it yet, so only its context is read, to refuse exactly what it reaches
                if (format != 1) {
                    r.overrun = true;
                    break;
                }
                const auto matcher = [&](std::size_t coverageAt) {
                    Matcher matched;
                    for (const std::uint16_t glyph : covered(coverageAt)) {
                        matched.glyphs.insert(glyph);
                    }
                    return matched;
                };
                Rule rule;
                rule.input.push_back(matcher(at + r.u16(at + 2)));
                std::size_t cursor  = at + 4;
                const auto  coverages = [&](std::vector<Matcher>& into) {
                    const std::uint16_t count = r.u16(cursor);
                    cursor += 2;
                    for (std::size_t i = 0; i < count && spend(0); ++i, cursor += 2) {
                        into.push_back(matcher(at + r.u16(cursor)));
                    }
                };
                coverages(rule.backtrack);
                coverages(rule.lookahead);
                parsed.rules.push_back(std::move(rule));
                break;
            }
            default: r.overrun = true; break;
        }
        lookup.subtables.push_back(std::move(parsed));
    };

    // Only the lookups a feature of the list can reach, directly or through a context, are parsed.
    std::set<std::uint16_t> wanted;
    for (const auto& selections : result.selections_) {
        for (const auto& [language, selection] : selections) {
            wanted.insert(selection.lookups.begin(), selection.lookups.end());
            wanted.insert(selection.unlisted.begin(), selection.unlisted.end());
        }
    }
    result.lookups_.resize(lookupCount);
    std::set<std::uint16_t> done;
    while (!wanted.empty() && !r.overrun) {
        const std::uint16_t index = *wanted.begin();
        wanted.erase(wanted.begin());
        if (!done.insert(index).second) {
            continue;
        }
        const std::size_t at     = lookups + r.u16(lookups + 2 + 2 * index);
        Lookup&           lookup = result.lookups_[index];
        lookup.type              = r.u16(at);
        lookup.flags             = r.u16(at + 2);
        const std::uint16_t count = r.u16(at + 4);
        if ((lookup.flags & 0x0010u) != 0) {
            lookup.markSet = r.u16(at + 6 + 2 * std::size_t{count});
        }
        if ((lookup.flags & 0xFF1Eu) != 0 && !result.gdef_.present) {
            return fail("a GSUB lookup filters glyphs by class, and the font has no GDEF table to class them");
        }
        if ((lookup.flags & 0x0010u) != 0 && lookup.markSet >= result.gdef_.markSets.size()) {
            return fail("a GSUB lookup names a mark filtering set the GDEF table does not hold");
        }
        std::optional<std::uint16_t> extended;
        for (std::size_t s = 0; s < count && spend(0); ++s) {
            std::size_t   subAt  = at + r.u16(at + 6 + 2 * s);
            std::uint16_t actual = lookup.type;
            if (lookup.type == 7) {
                if (r.u16(subAt) != 1) {
                    r.overrun = true;
                    break;
                }
                actual = r.u16(subAt + 2);
                subAt += r.u32(subAt + 4);
                if (actual == 7 || (extended.has_value() && *extended != actual)) {
                    return fail("a GSUB extension lookup mixes lookup types or extends an extension");
                }
                extended = actual;
            }
            subtable(actual, subAt, lookup);
        }
        if (extended.has_value()) {
            lookup.type = *extended;
        }
        for (const Subtable& table : lookup.subtables) {
            for (const Rule& rule : table.rules) {
                for (const auto& [position, nested] : rule.records) {
                    wanted.insert(nested);
                }
            }
        }
    }
    if (r.overrun) {
        return fail("the GSUB table is truncated, over its bound, or uses a format this baker does not read");
    }
    return result;
}

std::optional<Refusal> Substitution::applyAt(std::uint16_t index, std::vector<Glyph>& glyphs, std::size_t at, std::size_t& next, bool& applied,
                                             std::size_t depth, std::size_t& budget) const {
    const Lookup& lookup = lookups_[index];
    applied              = false;
    next                 = at + 1;
    if (budget == 0 || depth > maxDepth) {
        return Refusal{std::format("GSUB lookup {} nests or repeats past the baker's bound", index)};
    }
    --budget;
    const auto skipped = [&](std::size_t position) { return gdef_.skips(lookup.flags, lookup.markSet, glyphs[position].id); };
    if (at >= glyphs.size() || skipped(at)) {
        return std::nullopt;
    }
    if (lookup.refused.contains(glyphs[at].id)) {
        return Refusal{std::format("reaches GSUB lookup {} of type 3 (alternate substitution), which Tier 1 does not apply", index)};
    }
    // The next position after `from` the lookup does not skip, or the size when there is none.
    const auto after = [&](std::size_t from) {
        std::size_t position = from + 1;
        while (position < glyphs.size() && skipped(position)) {
            ++position;
        }
        return position;
    };
    const std::uint16_t head = glyphs[at].id;
    for (const Subtable& table : lookup.subtables) {
        if (const auto found = table.replacements.find(head); found != table.replacements.end()) {
            const std::size_t source = glyphs[at].source;
            if (glyphs.size() + found->second.size() > maxSequence) {
                return Refusal{std::format("GSUB lookup {} grows the string past {} glyphs", index, maxSequence)};
            }
            std::vector<Glyph> produced;
            for (const std::uint16_t id : found->second) {
                // A glyph that skipped one between its components keeps that fact through a replacement: any of what
                // replaces it may be the base a following mark would attach to.
                produced.push_back({.id = id, .source = source, .substituted = true, .interleaved = glyphs[at].interleaved, .form = glyphs[at].form,
                                    .role = glyphs[at].role});
            }
            produced.front().order = glyphs[at].order;  // the first stands where the replaced glyph stood
            const auto where = glyphs.erase(glyphs.begin() + static_cast<std::ptrdiff_t>(at));
            glyphs.insert(where, produced.begin(), produced.end());
            applied = true;
            next    = at + produced.size();
            return std::nullopt;
        }
        if (const auto found = table.ligatures.find(head); found != table.ligatures.end()) {
            for (const Ligature& ligature : found->second) {
                std::vector<std::size_t> matched;
                std::size_t              position = at;
                for (const std::uint16_t component : ligature.components) {
                    position = after(position);
                    if (position >= glyphs.size() || glyphs[position].id != component) {
                        break;
                    }
                    matched.push_back(position);
                }
                if (matched.size() != ligature.components.size()) {
                    continue;
                }
                glyphs[at].id          = ligature.glyph;
                glyphs[at].substituted = true;
                // A glyph a lookup skipped between two components stays in the line, after the ligature, and a mark
                // there belongs to a component that no longer has a glyph of its own.
                // The flag of every glyph a ligature consumes passes to it, not only the first's: a component formed
                // across a skipped glyph is erased below with the mark it left behind still unattributed.
                std::size_t previous = at;
                for (const std::size_t component : matched) {
                    glyphs[at].interleaved = glyphs[at].interleaved || glyphs[component].interleaved || component - previous > 1;
                    glyphs[at].role        = static_cast<std::uint8_t>(glyphs[at].role | glyphs[component].role);  // flags: a consumed glyph's mark is not lost
                    previous               = component;
                }
                for (auto it = matched.rbegin(); it != matched.rend(); ++it) {
                    glyphs.erase(glyphs.begin() + static_cast<std::ptrdiff_t>(*it));
                }
                applied = true;
                return std::nullopt;
            }
        }
        for (const Rule& rule : table.rules) {
            if (!rule.input.front().matches(head)) {
                continue;
            }
            std::vector<std::size_t> matched{at};
            bool                     match    = true;
            std::size_t              position = at;
            for (std::size_t i = 1; match && i < rule.input.size(); ++i) {
                position = after(position);
                match    = position < glyphs.size() && rule.input[i].matches(glyphs[position].id);
                matched.push_back(position);
            }
            for (std::size_t i = 0; match && i < rule.lookahead.size(); ++i) {
                position = after(position);
                match    = position < glyphs.size() && rule.lookahead[i].matches(glyphs[position].id);
            }
            std::size_t back = at;
            for (std::size_t i = 0; match && i < rule.backtrack.size(); ++i) {
                do {
                    match = back != 0;
                    back -= match ? 1 : 0;
                } while (match && skipped(back));
                match = match && rule.backtrack[i].matches(glyphs[back].id);
            }
            if (!match) {
                continue;
            }
            if (lookup.type == 8) {
                return Refusal{std::format("reaches GSUB lookup {} of type 8 (reverse chaining), which Tier 1 does not apply", index)};
            }
            // The records index the matched input, which they change: it is followed by the glyphs' own marks, since a
            // nested lookup filtering differently consumes glyphs that are not next to each other.
            std::uint32_t last = 0;
            for (const Glyph& glyph : glyphs) {
                last = std::max(last, glyph.order);
            }
            for (Glyph& glyph : glyphs) {
                glyph.order = glyph.order == 0 ? ++last : glyph.order;
            }
            // One past the last matched input glyph: the lookup resumes there, never inside what a record produced.
            std::size_t end = matched.back() + 1;
            for (const auto& [input, nested] : rule.records) {
                if (input >= matched.size() || matched[input] >= glyphs.size()) {
                    continue;
                }
                std::vector<std::uint32_t> orders;
                for (const std::size_t input_ : matched) {
                    orders.push_back(glyphs[input_].order);
                }
                std::uint32_t limit = 0;
                for (const Glyph& glyph : glyphs) {
                    limit = std::max(limit, glyph.order);
                }
                const std::size_t before        = glyphs.size();
                std::size_t       ignoredNext   = 0;
                bool              nestedApplied = false;
                if (auto refusal = applyAt(nested, glyphs, matched[input], ignoredNext, nestedApplied, depth + 1, budget); refusal.has_value()) {
                    return refusal;
                }
                // What a ligature consumed has left the input, so no later record reaches it; what a multiple
                // substitution produced joins the input behind the glyph it replaced.
                matched.clear();
                std::size_t cursor = 0;
                for (const std::uint32_t order : orders) {
                    while (cursor < glyphs.size() && glyphs[cursor].order != order) {
                        ++cursor;
                    }
                    if (cursor == glyphs.size()) {
                        cursor = matched.empty() ? 0 : matched.back() + 1;
                        continue;
                    }
                    matched.push_back(cursor);
                    while (cursor + 1 < glyphs.size() && (glyphs[cursor + 1].order == 0 || glyphs[cursor + 1].order > limit)) {
                        matched.push_back(++cursor);
                    }
                }
                for (Glyph& glyph : glyphs) {
                    glyph.order = glyph.order == 0 ? ++limit : glyph.order;
                }
                if (matched.empty()) {
                    break;
                }
                const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(glyphs.size()) - static_cast<std::ptrdiff_t>(before);
                end = static_cast<std::size_t>(std::max<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(end) + delta,
                                                                        static_cast<std::ptrdiff_t>(matched.back()) + 1));
                end = std::min(end, glyphs.size());
            }
            applied = true;
            next    = std::max(end, at);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<Refusal> Substitution::apply(Script script, std::string_view language, std::vector<Glyph>& glyphs) const {
    const bool tier2Script = script == Script::Arabic || script == Script::Hebrew;
    if (tier2Script && !tier2_) {
        // A table read without them has no lookups for these scripts, which would read as "nothing to substitute".
        return Refusal{"the GSUB table was read for Tier 1 only, so its Arabic and Hebrew lookups are unknown"};
    }
    if (script == Script::Devanagari) {
        return Refusal{"Devanagari is substituted feature by feature with applyFeature(), never as one sequence"};
    }
    if (script == Script::Thai && !tier4_) {
        return Refusal{"the GSUB table was read without the Tier 4 scripts, so its Thai lookups are unknown"};
    }
    const auto& selections = selections_[static_cast<std::size_t>(script)];
    auto        found      = selections.find(language);
    if (found == selections.end()) {
        found = selections.find(std::string_view{});
    }
    if (found == selections.end()) {
        if (script == Script::Thai) {
            return Refusal{"the font declares no Thai script (thai) in its GSUB table"};
        }
        return std::nullopt;
    }
    const Selection& selection = found->second;
    std::size_t      budget    = maxSteps;

    // One lookup over the whole sequence. `permitted` says, for the glyph a step starts at, whether the lookup may apply
    // there: always, except for a positional feature, which is only for a glyph of its own form.
    const auto run = [&](std::uint16_t index, const std::map<std::uint16_t, std::uint8_t>* forms) -> std::optional<Refusal> {
        for (std::size_t at = 0; at < glyphs.size();) {
            std::size_t next    = at + 1;
            bool        applied = false;
            const bool  permitted = forms == nullptr || ((static_cast<unsigned>(forms->at(index)) >> static_cast<unsigned>(glyphs[at].form)) & 1U) != 0;
            if (permitted) {
                if (auto refusal = applyAt(index, glyphs, at, next, applied, 0, budget); refusal.has_value()) {
                    return refusal;
                }
            }
            at = next;
        }
        return std::nullopt;
    };
    // A lookup of a required feature outside the list is tried as it would be applied, on a copy: its whole context and
    // its flags decide whether it is reached, and reaching it is refused.
    const auto probe = [&](std::uint16_t index) -> std::optional<Refusal> {
        std::vector<Glyph> copy = glyphs;
        for (std::size_t at = 0; at < copy.size(); ++at) {
            std::size_t next    = at + 1;
            bool        applied = false;
            if (applyAt(index, copy, at, next, applied, 0, budget).has_value() || applied) {
                return Refusal{std::format("reaches GSUB lookup {}, which only a required feature outside the list names", index)};
            }
        }
        return std::nullopt;
    };

    if (script != Script::Arabic) {
        // Both lists in lookup-list order, so a required lookup this baker does not apply is checked against what the
        // lookups before it made of the string, which is what it would have seen.
        std::set<std::uint16_t> order = selection.lookups;
        order.insert(selection.unlisted.begin(), selection.unlisted.end());
        for (const std::uint16_t index : order) {
            if (!selection.lookups.contains(index)) {
                if (auto refusal = probe(index); refusal.has_value()) {
                    return refusal;
                }
                continue;
            }
            if (auto refusal = run(index, nullptr); refusal.has_value()) {
                return refusal;
            }
        }
        return std::nullopt;
    }

    // Arabic: the three stages of the specification. A lookup that a positional feature names applies only at a glyph of
    // that form; one that a feature of its stage names without a form applies anywhere.
    struct Stage {
        std::array<std::string_view, 4> features;
        std::size_t                     count;
    };
    constexpr std::array<Stage, 3> stages{{{{"ccmp", "locl", "", ""}, 2}, {{"isol", "init", "medi", "fina"}, 4}, {{"rlig", "calt", "rclt", "liga"}, 4}}};
    const auto formOf = [](std::string_view feature) -> std::optional<joining::Form> {
        if (feature == "isol") {
            return joining::Form::Isolated;
        }
        if (feature == "init") {
            return joining::Form::Initial;
        }
        if (feature == "medi") {
            return joining::Form::Medial;
        }
        if (feature == "fina") {
            return joining::Form::Final;
        }
        return std::nullopt;
    };
    for (const Stage& stage : stages) {
        std::map<std::uint16_t, std::uint8_t> forms;  // lookup -> the forms it may apply at, as a bit set
        for (std::size_t f = 0; f < stage.count; ++f) {
            const auto named = selection.byFeature.find(stage.features[f]);
            if (named == selection.byFeature.end()) {
                continue;
            }
            const auto form = formOf(stage.features[f]);
            for (const std::uint16_t lookup : named->second) {
                forms[lookup] |= form.has_value() ? static_cast<std::uint8_t>(1U << static_cast<unsigned>(*form)) : std::uint8_t{0xFF};
            }
        }
        std::set<std::uint16_t> order;
        for (const auto& [lookup, mask] : forms) {
            order.insert(lookup);
        }
        order.insert(selection.unlisted.begin(), selection.unlisted.end());
        for (const std::uint16_t index : order) {
            if (!forms.contains(index)) {
                if (auto refusal = probe(index); refusal.has_value()) {
                    return refusal;
                }
                continue;
            }
            if (auto refusal = run(index, &forms); refusal.has_value()) {
                return refusal;
            }
        }
    }
    return std::nullopt;
}

std::optional<Refusal> Substitution::applyFeature(Script script, std::string_view language, std::string_view feature, std::vector<Glyph>& glyphs,
                                                  const Permit& permit) const {
    if (script != Script::Devanagari && script != Script::Thai) {
        return Refusal{"applyFeature() is for the Tier 4 scripts"};
    }
    if (!tier4_) {
        return Refusal{"the GSUB table was read without the Tier 4 scripts, so its Devanagari and Thai lookups are unknown"};
    }
    const auto& selections = selections_[static_cast<std::size_t>(script)];
    auto        found      = selections.find(language);
    if (found == selections.end()) {
        found = selections.find(std::string_view{});
    }
    if (found == selections.end()) {
        return Refusal{script == Script::Devanagari ? "the font declares no Devanagari script (dev2) in its GSUB table, only the old deva model or none"
                                                    : "the font declares no Thai script (thai) in its GSUB table"};
    }
    const auto named = found->second.byFeature.find(feature);
    if (named == found->second.byFeature.end()) {
        return std::nullopt;
    }
    std::size_t budget = maxSteps;
    for (const std::uint16_t index : named->second) {
        for (std::size_t at = 0; at < glyphs.size();) {
            std::size_t next    = at + 1;
            bool        applied = false;
            if (permit(glyphs, at)) {
                if (auto refusal = applyAt(index, glyphs, at, next, applied, 0, budget); refusal.has_value()) {
                    return refusal;
                }
            }
            at = std::max(next, at + 1);
        }
    }
    return std::nullopt;
}

std::optional<Refusal> Substitution::refuseUnapplied(Script script, std::string_view language, const std::vector<Glyph>& glyphs) const {
    if ((script != Script::Devanagari && script != Script::Thai) || !tier4_) {
        return Refusal{"refuseUnapplied() is for the Tier 4 scripts, read for Tier 4"};
    }
    const auto& selections = selections_[static_cast<std::size_t>(script)];
    auto        found      = selections.find(language);
    if (found == selections.end()) {
        found = selections.find(std::string_view{});
    }
    if (found == selections.end()) {
        return Refusal{"the font declares no such script in its GSUB table"};
    }
    std::size_t budget = maxSteps;
    for (const std::uint16_t index : found->second.unlisted) {
        std::vector<Glyph> copy = glyphs;
        for (std::size_t at = 0; at < copy.size(); ++at) {
            std::size_t next    = at + 1;
            bool        applied = false;
            if (applyAt(index, copy, at, next, applied, 0, budget).has_value() || applied) {
                return Refusal{std::format("reaches GSUB lookup {}, which only a feature this baker does not apply (or a required one outside the list) names", index)};
            }
        }
    }
    return std::nullopt;
}

bool Substitution::wouldSubstitute(Script script, std::string_view language, std::string_view feature, std::span<const std::uint16_t> glyphs) const {
    if ((script != Script::Devanagari && script != Script::Thai) || !tier4_ || glyphs.size() > 8) {
        return false;
    }
    std::vector<Glyph> probe;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        probe.push_back({.id = glyphs[i], .source = i});
    }
    const auto before = probe.size();
    const auto refusal = applyFeature(script, language, feature, probe, [](const std::vector<Glyph>&, std::size_t) { return true; });
    // A refusal is a substitution the baker cannot judge, which the shaper meets again, with a refusal, when it applies the feature.
    return refusal.has_value() || probe.size() != before || std::ranges::any_of(probe, [](const Glyph& glyph) { return glyph.substituted; });
}

}  // namespace mdux::tools::gsub
