// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/text
// Role: Devanagari clustering, reordering classes and the D2 feature sequence, and Thai mark stacking, over fonts built in this file (#556).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: No real Devanagari or Thai font is registered, so every case shapes with a font assembled here table by table: each glyph number
//      is an arbitrary name stated in the comments, and a case states the glyph sequence it expects. Nothing here is native-reader
//      reviewed and no locale is approved by it; the cases pin the mechanism, one reordering class per case (HAZ-SCRIPT-003).

import std;
import speclab;
import mdux.evidence.digest;
import mdux.tools.gpos;
import mdux.tools.gsub;
import mdux.tools.indic;
import mdux.tools.normalize;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace gpos      = mdux::tools::gpos;
namespace gsub      = mdux::tools::gsub;
namespace indic     = mdux::tools::indic;
namespace normalize = mdux::tools::normalize;

// ---------------------------------------------------------------------------
// A big-endian table builder
// ---------------------------------------------------------------------------

using Bytes = std::vector<std::uint8_t>;

void u16(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}

void u32(Bytes& out, std::uint32_t value) {
    u16(out, value >> 16);
    u16(out, value);
}

struct Node {
    Bytes                                      header;
    std::vector<std::pair<std::size_t, Bytes>> children;

    void word(std::uint32_t value) {
        u16(header, value);
    }
    void child(Bytes table) {
        children.emplace_back(header.size(), std::move(table));
        u16(header, 0);
    }
    [[nodiscard]] Bytes build() const {
        Bytes out = header;
        for (const auto& [at, table] : children) {
            const std::size_t offset = out.size();
            out[at]                  = static_cast<std::uint8_t>(offset >> 8);
            out[at + 1]              = static_cast<std::uint8_t>(offset);
            out.insert(out.end(), table.begin(), table.end());
        }
        return out;
    }
};

[[nodiscard]] Bytes coverage(const std::vector<std::uint16_t>& glyphs) {
    Bytes out;
    u16(out, 1);
    u16(out, static_cast<std::uint32_t>(glyphs.size()));
    for (const std::uint16_t glyph : glyphs) {
        u16(out, glyph);
    }
    return out;
}

[[nodiscard]] Bytes classDef(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& glyphClasses) {
    Bytes out;
    u16(out, 2);
    u16(out, static_cast<std::uint32_t>(glyphClasses.size()));
    for (const auto& [glyph, cls] : glyphClasses) {
        u16(out, glyph);
        u16(out, glyph);
        u16(out, cls);
    }
    return out;
}

[[nodiscard]] Bytes sfnt(std::vector<std::pair<std::string, Bytes>> tables) {
    std::ranges::sort(tables, {}, &std::pair<std::string, Bytes>::first);
    Bytes out;
    u32(out, 0x00010000);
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
        out.insert(out.end(), table.begin(), table.end());
    }
    return out;
}

[[nodiscard]] std::span<const std::byte> asBytes(const Bytes& bytes) {
    return std::as_bytes(std::span{bytes.data(), bytes.size()});
}

struct Lookup {
    std::uint16_t      type;
    std::vector<Bytes> subtables;
    std::uint16_t      flags{0};
};

struct Feature {
    std::string                tag;
    std::vector<std::uint16_t> lookups;
};

/// A GSUB or GPOS table of one script whose default language system names every feature in order.
[[nodiscard]] Bytes layoutTable(std::string_view scriptTag, const std::vector<Feature>& features, const std::vector<Lookup>& lookups) {
    Bytes language;
    u16(language, 0);
    u16(language, 0xFFFF);
    u16(language, static_cast<std::uint32_t>(features.size()));
    for (std::size_t i = 0; i < features.size(); ++i) {
        u16(language, static_cast<std::uint32_t>(i));
    }
    Node script;
    script.child(language);
    script.word(0);
    Node scriptList;
    scriptList.word(1);
    for (const char c : scriptTag) {
        scriptList.header.push_back(static_cast<std::uint8_t>(c));
    }
    scriptList.child(script.build());

    Node featureList;
    featureList.word(static_cast<std::uint32_t>(features.size()));
    for (const Feature& feature : features) {
        for (const char c : feature.tag) {
            featureList.header.push_back(static_cast<std::uint8_t>(c));
        }
        Bytes table;
        u16(table, 0);
        u16(table, static_cast<std::uint32_t>(feature.lookups.size()));
        for (const std::uint16_t lookup : feature.lookups) {
            u16(table, lookup);
        }
        featureList.child(table);
    }
    Node lookupList;
    lookupList.word(static_cast<std::uint32_t>(lookups.size()));
    for (const Lookup& lookup : lookups) {
        Node table;
        table.word(lookup.type);
        table.word(lookup.flags);
        table.word(static_cast<std::uint32_t>(lookup.subtables.size()));
        for (const Bytes& subtable : lookup.subtables) {
            table.child(subtable);
        }
        lookupList.child(table.build());
    }
    Node header;
    u32(header.header, 0x00010000);
    header.child(scriptList.build());
    header.child(featureList.build());
    header.child(lookupList.build());
    return header.build();
}

/// GSUB type 4: each (first, rest, result) is one ligature.
[[nodiscard]] Bytes ligatures(const std::vector<std::tuple<std::uint16_t, std::vector<std::uint16_t>, std::uint16_t>>& entries) {
    std::map<std::uint16_t, std::vector<std::pair<std::vector<std::uint16_t>, std::uint16_t>>> byFirst;
    for (const auto& [first, rest, result] : entries) {
        byFirst[first].emplace_back(rest, result);
    }
    std::vector<std::uint16_t> firsts;
    Node                       node;
    node.word(1);
    Node sets;
    for (const auto& [first, list] : byFirst) {
        firsts.push_back(first);
    }
    node.child(coverage(firsts));
    node.word(static_cast<std::uint32_t>(firsts.size()));
    for (const auto& [first, list] : byFirst) {
        Node set;
        set.word(static_cast<std::uint32_t>(list.size()));
        for (const auto& [rest, result] : list) {
            Bytes ligature;
            u16(ligature, result);
            u16(ligature, static_cast<std::uint32_t>(rest.size() + 1));
            for (const std::uint16_t glyph : rest) {
                u16(ligature, glyph);
            }
            set.child(ligature);
        }
        node.child(set.build());
    }
    return node.build();
}

/// GSUB type 1 format 2: glyph to glyph.
[[nodiscard]] Bytes singles(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& pairs) {
    std::vector<std::uint16_t> from;
    for (const auto& [glyph, to] : pairs) {
        from.push_back(glyph);
    }
    Node node;
    node.word(2);
    node.child(coverage(from));
    node.word(static_cast<std::uint32_t>(pairs.size()));
    for (const auto& [glyph, to] : pairs) {
        node.word(to);
    }
    return node.build();
}

/// GSUB type 2: one glyph becomes several.
[[nodiscard]] Bytes multiple(std::uint16_t from, const std::vector<std::uint16_t>& to) {
    Bytes sequence;
    u16(sequence, static_cast<std::uint32_t>(to.size()));
    for (const std::uint16_t glyph : to) {
        u16(sequence, glyph);
    }
    Node node;
    node.word(1);
    node.child(coverage({from}));
    node.word(1);
    node.child(sequence);
    return node.build();
}

/// GSUB type 6 format 3: one glyph set per position, with one nested lookup at the input glyph.
[[nodiscard]] Bytes chain(const std::vector<std::uint16_t>& back, std::uint16_t input, std::uint16_t lookup) {
    Node node;
    node.word(3);
    node.word(static_cast<std::uint32_t>(back.size()));
    for (const std::uint16_t glyph : back) {
        node.child(coverage({glyph}));
    }
    node.word(1);
    node.child(coverage({input}));
    node.word(0);
    node.word(1);
    node.word(0);
    node.word(lookup);
    return node.build();
}

[[nodiscard]] Bytes anchor(int x, int y) {
    Bytes out;
    u16(out, 1);
    u16(out, static_cast<std::uint32_t>(x));
    u16(out, static_cast<std::uint32_t>(y));
    return out;
}

using Anchors = std::vector<std::optional<std::pair<int, int>>>;

/// GPOS type 4 or 6: marks as (glyph, class, anchor) and attachees as (glyph, anchor per class).
[[nodiscard]] Bytes markAttach(const std::vector<std::tuple<std::uint16_t, std::uint16_t, std::pair<int, int>>>& marks,
                               const std::vector<std::pair<std::uint16_t, Anchors>>& attachees, std::uint16_t classes) {
    std::vector<std::uint16_t> markGlyphs;
    Node                       markArray;
    markArray.word(static_cast<std::uint32_t>(marks.size()));
    for (const auto& [glyph, cls, at] : marks) {
        markGlyphs.push_back(glyph);
        markArray.word(cls);
        markArray.child(anchor(at.first, at.second));
    }
    std::vector<std::uint16_t> baseGlyphs;
    Node                       baseArray;
    baseArray.word(static_cast<std::uint32_t>(attachees.size()));
    for (const auto& [glyph, anchors] : attachees) {
        baseGlyphs.push_back(glyph);
        for (const auto& at : anchors) {
            if (at.has_value()) {
                baseArray.child(anchor(at->first, at->second));
            } else {
                baseArray.word(0);
            }
        }
    }
    Node node;
    node.word(1);
    node.child(coverage(markGlyphs));
    node.child(coverage(baseGlyphs));
    node.word(classes);
    node.child(markArray.build());
    node.child(baseArray.build());
    return node.build();
}

/// GPOS type 1 format 1: every covered glyph gets the same placement and advance.
[[nodiscard]] Bytes singlePosition(const std::vector<std::uint16_t>& glyphs, int xPlacement, int xAdvance) {
    Node node;
    node.word(1);
    node.child(coverage(glyphs));
    node.word(0x0005);
    node.word(static_cast<std::uint32_t>(xPlacement));
    node.word(static_cast<std::uint32_t>(xAdvance));
    return node.build();
}

[[nodiscard]] Bytes gdefTable(const std::vector<std::uint16_t>& marks, const std::vector<std::uint16_t>& bases) {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> classes;
    for (const std::uint16_t base : bases) {
        classes.emplace_back(base, 1);
    }
    for (const std::uint16_t mark : marks) {
        classes.emplace_back(mark, 3);
    }
    std::ranges::sort(classes);
    Node node;
    node.word(1);
    node.word(0);
    node.child(classDef(classes));
    node.word(0);
    node.word(0);
    node.word(0);
    return node.build();
}

// ---------------------------------------------------------------------------
// The Devanagari font. Glyph numbers: 1 space, 2 '1', 3 'a'; consonants ka 10, ssa 11, ta 12, ra 13, ha 14, nya 15 (16 nya after
// ccmp), vowel A 17; halant 20 (a mark), nukta 21 (a mark), aa 22, i 23 (written before the consonant), u 24 (mark), anusvara 25 (mark),
// ee 26 (mark), 27 a mark the font anchors nowhere; ka-half 30, ta-half 31, reph 40 (41 after a single substitution), kssa 50,
// tta 51, ka-ra 60, ha-below 61, ka-nukta 62, i-ka 70, ee-above 71, u-below 72, aa-after 73, ta-halant 74, ra-below-by-pref 90.
// ---------------------------------------------------------------------------

constexpr std::uint16_t gSpace = 1, gDigit = 2, gLatin = 3, gKa = 10, gSsa = 11, gTa = 12, gRa = 13, gHa = 14, gNya = 15, gNyaCcmp = 16,
                        gVowelA = 17, gHalant = 20, gNukta = 21, gAa = 22, gI = 23, gU = 24, gAnusvara = 25, gEe = 26, gUnanchored = 27,
                        gKaHalf = 30, gTaHalf = 31, gReph = 40, gKssa = 50, gTta = 51, gKaRa = 60, gHaBelow = 61, gKaNukta = 62,
                        gIKa = 70, gEeAbove = 71, gUBelow = 72, gAaAfter = 73, gTaHalant = 74, gRaPref = 90;

[[nodiscard]] std::optional<std::uint16_t> devanagariGlyph(char32_t point) {
    static const std::map<char32_t, std::uint16_t> cmap{
        {U' ', gSpace}, {U'1', gDigit}, {U'a', gLatin}, {0x0915, gKa}, {0x0937, gSsa}, {0x0924, gTa}, {0x0930, gRa}, {0x0939, gHa},
        {0x091E, gNya}, {0x0905, gVowelA}, {0x094D, gHalant}, {0x093C, gNukta}, {0x093E, gAa}, {0x093F, gI}, {0x0941, gU},
        {0x0902, gAnusvara}, {0x0947, gEe}, {0x093A, gUnanchored}, {0x0966, gDigit},
    };
    const auto found = cmap.find(point);
    return found == cmap.end() ? std::nullopt : std::optional<std::uint16_t>{found->second};
}

struct DevanagariOptions {
    bool                                          reph{true};     ///< whether the font has an rphf lookup that joins Ra and the halant
    std::string                                   script{"dev2"};
    std::vector<std::pair<std::string, Lookup>>   extraGsub;      ///< (feature, lookup) appended after the standard ones
    std::vector<std::pair<std::string, Lookup>>   extraGpos;
    std::vector<std::uint16_t>                    extraMarks;  ///< glyphs GDEF additionally classes as marks
    std::optional<std::uint16_t>                  forgetMark;  ///< a mark glyph GDEF leaves out
    bool                                          gdef{true};  ///< whether the font has a GDEF table
};

/// The base glyphs a mark can stand on, each with an above and a below anchor.
[[nodiscard]] std::vector<std::pair<std::uint16_t, Anchors>> anchorables(std::initializer_list<std::uint16_t> glyphs) {
    std::vector<std::pair<std::uint16_t, Anchors>> out;
    for (const std::uint16_t glyph : glyphs) {
        out.push_back({glyph, {std::pair{100, 700}, std::pair{100, -100}}});
    }
    return out;
}

[[nodiscard]] Bytes devanagariFont(const DevanagariOptions& options = {}) {
    std::vector<Lookup>  lookups;
    std::vector<Feature> features;
    const auto           add = [&](std::string tag, Lookup lookup) {
        lookups.push_back(std::move(lookup));
        features.push_back({std::move(tag), {static_cast<std::uint16_t>(lookups.size() - 1)}});
    };
    add("ccmp", {1, {singles({{gNya, gNyaCcmp}})}});
    add("nukt", {4, {ligatures({{gKa, {gNukta}, gKaNukta}})}});
    add("akhn", {4, {ligatures({{gKa, {gHalant, gSsa}, gKssa}})}});
    if (options.reph) {
        add("rphf", {4, {ligatures({{gRa, {gHalant}, gReph}})}});
    }
    add("blwf", {4, {ligatures({{gHalant, {gHa}, gHaBelow}})}});
    add("half", {4, {ligatures({{gKa, {gHalant}, gKaHalf}, {gTa, {gHalant}, gTaHalf}})}});
    add("vatu", {4, {ligatures({{gKa, {gHalant, gRa}, gKaRa}})}});
    add("cjct", {4, {ligatures({{gTaHalf, {gTa}, gTta}})}});
    add("pres", {4, {ligatures({{gI, {gNyaCcmp}, gIKa}})}});
    add("abvs", {1, {singles({{gEe, gEeAbove}})}});
    add("blws", {1, {singles({{gU, gUBelow}})}});
    add("psts", {1, {singles({{gAa, gAaAfter}})}});
    add("haln", {4, {ligatures({{gTa, {gHalant}, gTaHalant}})}});
    for (const auto& [tag, lookup] : options.extraGsub) {
        add(tag, lookup);
    }

    std::vector<Lookup>  positions;
    std::vector<Feature> positionFeatures;
    const auto           addPosition = [&](std::string tag, Lookup lookup) {
        positions.push_back(std::move(lookup));
        positionFeatures.push_back({std::move(tag), {static_cast<std::uint16_t>(positions.size() - 1)}});
    };
    const auto bases = anchorables({gKa, gSsa, gTa, gRa, gHa, gNya, gNyaCcmp, gVowelA, gKaHalf, gTaHalf, gReph, gKssa, gTta, gKaRa, gHaBelow,
                                    gKaNukta, gIKa, gTaHalant, gAa, gI, gAaAfter, gRaPref});
    addPosition("mark", {4, {markAttach({{gHalant, 1, {0, 0}}, {gNukta, 1, {10, 0}}}, bases, 2)}});
    addPosition("abvm", {4, {markAttach({{gAnusvara, 0, {50, 0}}, {gEeAbove, 0, {50, 0}}}, bases, 2)}});
    addPosition("blwm", {4, {markAttach({{gUBelow, 1, {50, 0}}}, bases, 2)}});
    addPosition("dist", {1, {singlePosition({gKa}, 3, 5)}});
    for (const auto& [tag, lookup] : options.extraGpos) {
        addPosition(tag, lookup);
    }
    const std::vector<std::uint16_t> marks{gHalant, gNukta, gU, gAnusvara, gEe, gUnanchored, gEeAbove, gUBelow};
    std::vector<std::uint16_t>       baseGlyphs{gSpace, gDigit, gLatin};
    for (const auto& [glyph, anchors] : bases) {
        baseGlyphs.push_back(glyph);
    }
    std::vector<std::uint16_t> classed(options.extraMarks.begin(), options.extraMarks.end());
    for (const std::uint16_t mark : marks) {
        if (mark != options.forgetMark) {
            classed.push_back(mark);
        }
    }
    std::ranges::sort(classed);
    std::erase_if(baseGlyphs, [&](std::uint16_t glyph) { return std::ranges::find(classed, glyph) != classed.end(); });
    std::vector<std::pair<std::string, Bytes>> tables{{"GSUB", layoutTable(options.script, features, lookups)},
                                                      {"GPOS", layoutTable(options.script, positionFeatures, positions)}};
    if (options.gdef) {
        tables.push_back({"GDEF", gdefTable(classed, baseGlyphs)});
    }
    return sfnt(tables);
}

struct Outcome {
    std::optional<indic::Shaped>  shaped;
    indic::Refusal                refusal;
    std::vector<std::uint16_t>    ids;
};

using GlyphOf = std::function<std::optional<std::uint16_t>(char32_t)>;

[[nodiscard]] Outcome run(const Bytes& font, std::u32string_view text, bool thai, const GlyphOf& glyphOf, std::string language = {}) {
    Outcome     out;
    std::string error;
    const auto  substitution = gsub::Substitution::parse(asBytes(font), error, false, true);
    Assertions::require(substitution.has_value(), "the synthetic GSUB does not parse: {}", error);
    const auto positioning = gpos::MarkPositioning::parse(asBytes(font), error, false, true);
    Assertions::require(positioning.has_value(), "the synthetic GPOS does not parse: {}", error);
    const indic::Font view{.substitution = &*substitution, .positioning = &*positioning, .glyphOf = glyphOf, .language = std::move(language)};
    out.shaped = thai ? indic::shapeThai(text, view, out.refusal) : indic::shapeDevanagari(text, view, out.refusal);
    if (out.shaped.has_value()) {
        for (const indic::PlacedGlyph& glyph : out.shaped->glyphs) {
            out.ids.push_back(glyph.id);
        }
    }
    return out;
}

[[nodiscard]] Outcome shape(std::u32string_view text, const DevanagariOptions& options = {}) {
    return run(devanagariFont(options), text, false, devanagariGlyph);
}

using Ids = std::vector<std::uint16_t>;

/// One reordering class per case: the text, what it exercises, and the glyphs the font's lookups and the reordering must leave.
struct Class {
    std::string_view   name;
    std::u32string_view text;
    Ids                expected;
};

const mdux::spec::Register rephDecidesTheBase{
    "Ra is left out of the base choice only where rphf formed a reph from it, and an unclassified mark is refused", "evidence-unit", [] {
        return speclab::Test("indic-reph-and-base")
            .Given("a synthetic dev2 font with and without an rphf lookup, and one whose GDEF forgets a mark", [] {})
            .When("syllables starting with Ra and a halant are shaped", [] {})
            .Then("the base, and so the matra, follows what the font really formed",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         with = shape(U"\u0930\u094D\u0939\u093F");
                      checks.expect(with.shaped.has_value() && with.ids == Ids{gI, gHa, gReph}, "a reph forms: Ha is the base and the sign precedes it");
                      const auto without = shape(U"\u0930\u094D\u0939\u093F", {.reph = false});
                      checks.expect(without.shaped.has_value() && without.ids == Ids{gI, gRa, gHaBelow},
                                    "no reph, and Ha takes its below-base form: Ra is the base and the sign precedes it");
                      const auto doubled = shape(U"\u0930\u094D\u0930\u093F");
                      checks.expect(doubled.shaped.has_value() && doubled.ids == Ids{gI, gRa, gReph}, "Ra halant Ra: the first Ra is the reph, the second the base");
                      const auto lone = shape(U"\u0930\u094D");
                      checks.expect(lone.shaped.has_value() && lone.ids == Ids{gRa, gHalant}, "Ra and a halant alone draw no reph");
                      const auto nukta = shape(U"\u0930\u093C\u094D\u0915\u093F");
                      checks.expect(!nukta.shaped.has_value() && nukta.refusal.reason == indic::Reason::NotDrawable,
                                    "Ra and a nukta compose to U+0931 in NFC, a letter of its own that this font does not draw, and not a reph candidate");
                      // The documented limitation: a pre-base sign that GDEF classes as a mark is refused, with its own message.
                      const auto markedSign = shape(U"\u0924\u093F", {.extraMarks = {gI}});
                      checks.expect(!markedSign.shaped.has_value() && markedSign.refusal.reason == indic::Reason::MarkUnanchored &&
                                        markedSign.refusal.message.find("pre-base vowel sign") != std::string::npos,
                                    "a pre-base sign classed as a mark by GDEF is refused with the documented message");
                      const auto afterHalf = shape(U"\u0924\u094D\u0915\u093F", {.extraMarks = {gI}});
                      checks.expect(!afterHalf.shaped.has_value() && afterHalf.refusal.reason == indic::Reason::MarkUnanchored &&
                                        afterHalf.refusal.message.find("pre-base vowel sign") != std::string::npos,
                                    "the same refusal with a half form before the sign: it is not anchored on the half form");
                      // A mark the font does not class as one is never taken for a base.
                      const auto forgotten = shape(U"\u0915\u0902", {.forgetMark = gAnusvara});
                      checks.expect(!forgotten.shaped.has_value() && forgotten.refusal.reason == indic::Reason::MarkUnanchored, "anusvara left out of GDEF");
                      const auto noGdef = shape(U"\u0915\u0902", {.gdef = false});
                      checks.expect(!noGdef.shaped.has_value() && noGdef.refusal.reason == indic::Reason::MarkUnanchored, "no GDEF at all");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register reorderingClasses{
    "Every Devanagari reordering class shapes to the glyph order its rules give", "evidence-unit", [] {
        return speclab::Test("indic-reordering-classes")
            .Given("a synthetic dev2 font whose lookups name each glyph it produces", [] {})
            .When("each class is shaped", [] {})
            .Then("the glyphs are the expected ones",
                  [] {
                      const std::array<Class, 17> classes{{
                          {"pre-base vowel sign", U"\u0924\u093F", {gI, gTa}},
                          {"reph", U"\u0930\u094D\u0915", {gKa, gReph}},
                          {"reph with a pre-base vowel sign", U"\u0930\u094D\u0924\u093F", {gI, gTa, gReph}},
                          {"conjunct then pre-base vowel sign", U"\u0915\u094D\u0937\u093F", {gI, gKssa}},
                          {"half form, the sign between it and the base", U"\u0924\u094D\u0915\u093F", {gTaHalf, gI, gKa}},
                          {"below-base form: the earlier consonant is the base", U"\u0915\u094D\u0939\u093F", {gI, gKa, gHaBelow}},
                          {"vattu form: the earlier consonant is the base", U"\u0915\u094D\u0930\u093F", {gI, gKaRa}},
                          {"vattu form alone", U"\u0915\u094D\u0930", {gKaRa}},
                          {"nukta joined to its consonant", U"\u0915\u093C", {gKaNukta}},
                          {"cjct after half", U"\u0924\u094D\u0924", {gTta}},
                          {"final halant", U"\u0924\u094D", {gTaHalant}},
                          {"ccmp, reordering, then pres", U"\u091E\u093F", {gIKa}},
                          {"below vowel sign", U"\u0915\u0941", {gKa, gUBelow}},
                          {"above modifier", U"\u0915\u0902", {gKa, gAnusvara}},
                          {"above vowel sign", U"\u0915\u0947", {gKa, gEeAbove}},
                          {"independent vowel and modifier", U"\u0905\u0902", {gVowelA, gAnusvara}},
                          {"a vowel sign after the base stays after it, then psts", U"\u0924\u093E", {gTa, gAaAfter}},
                      }};
                      mdux::spec::Checks checks;
                      for (const Class& entry : classes) {
                          const Outcome outcome = shape(entry.text);
                          checks.expect(outcome.shaped.has_value() && outcome.ids == entry.expected,
                                        std::format("{}: {}", entry.name, outcome.shaped.has_value() ? "the glyphs differ" : outcome.refusal.message));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register syllablesAndPassThrough{
    "Syllables are clustered by the pinned categories, and ASCII passes through whole", "evidence-unit", [] {
        return speclab::Test("indic-syllables")
            .Given("text of several syllables", [] {})
            .When("it is clustered and shaped", [] {})
            .Then("each syllable has its kind and range, and a space and a digit are glyphs of their own",
                  [] {
                      mdux::spec::Checks checks;
                      indic::Refusal     refusal;
                      const auto         syllables = indic::syllablesOf(U"\u0930\u094D\u0915\u093F \u0905\u0902\u0966\u25CC\u093E", refusal);
                      checks.expect(syllables.has_value() && syllables->size() == 5, "five syllables");
                      if (syllables.has_value() && syllables->size() == 5) {
                          checks.expect((*syllables)[0].kind == indic::Kind::Consonant && (*syllables)[0].rephCandidate && (*syllables)[0].end == 4, "reph syllable");
                          checks.expect((*syllables)[1].kind == indic::Kind::Simple, "a space");
                          checks.expect((*syllables)[2].kind == indic::Kind::Vowel && (*syllables)[2].end - (*syllables)[2].begin == 2, "a vowel with a modifier");
                          checks.expect((*syllables)[3].kind == indic::Kind::Simple, "a Devanagari digit");
                          checks.expect((*syllables)[4].kind == indic::Kind::Placeholder, "the placeholder circle with a vowel sign");
                      }
                      const auto plain = shape(U"\u0915 1");
                      checks.expect(plain.ids == Ids{gKa, gSpace, gDigit}, "the digit and the space keep their glyphs");
                      // a syllable ends at the next: no lookup matches across them
                      const auto two = shape(U"\u0924\u093F\u0915");
                      checks.expect(two.ids == Ids{gI, gTa, gKa}, "the syllables are shaped alone");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register marksAreAnchored{
    "Marks are anchored by mark, abvm and blwm, spaced by dist, and offsets follow the font", "evidence-unit", [] {
        return speclab::Test("indic-anchors")
            .Given("marks with anchors in three features and one spacing", [] {})
            .When("syllables carrying them are shaped", [] {})
            .Then("each mark is placed on its base by the font's anchors",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         below = shape(U"\u0915\u0941");
                      checks.expect(below.shaped.has_value() && below.shaped->glyphs.size() == 2, "ka and a below vowel sign");
                      if (below.shaped.has_value() && below.shaped->glyphs.size() == 2) {
                          const indic::PlacedGlyph& mark = below.shaped->glyphs[1];
                          checks.expect(mark.mark && mark.attachedTo == 0 && mark.x == 50 && mark.y == -100, "blwm: the base's below anchor less the mark's");
                          checks.expect(below.shaped->glyphs[0].xPlacement == 3 && below.shaped->glyphs[0].xAdvance == 5, "dist spaces ka");
                      }
                      // One lookup with two subtables covering ka adds the first only; a separate lookup adds up with the font's own dist.
                      const auto twice = shape(U"\u0915", {.extraGpos = {{"dist", {1, {singlePosition({gKa}, 100, 200), singlePosition({gKa}, 1000, 2000)}}}}});
                      checks.expect(twice.shaped.has_value() && twice.shaped->glyphs[0].xPlacement == 103 && twice.shaped->glyphs[0].xAdvance == 205,
                                    "dist: the first matching subtable of a lookup applies, separate lookups accumulate");
                      const auto above = shape(U"\u0915\u0902");
                      checks.expect(above.shaped.has_value() && above.shaped->glyphs[1].x == 50 && above.shaped->glyphs[1].y == 700, "abvm");
                      const auto halant = shape(U"\u0930\u094D", {.reph = false});
                      checks.expect(halant.shaped.has_value() && halant.ids == Ids{gRa, gHalant} && halant.shaped->glyphs[1].x == 100 &&
                                        halant.shaped->glyphs[1].y == -100,
                                    "a halant that forms nothing is a mark anchored by mark");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register canonicalEquivalence{
    "Canonically equivalent Devanagari and Thai text shapes alike", "evidence-unit", [] {
        return speclab::Test("indic-equivalence")
            .Given("a consonant with a nukta written precomposed and decomposed, and Thai marks written in either order", [] {})
            .When("each is shaped", [] {})
            .Then("the normalised text and the glyphs are equal, and normalisation covers the marks",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         decomposed = shape(U"\u0915\u093C");
                      const auto         composed   = shape(U"\u0958");
                      checks.expect(decomposed.shaped.has_value() && composed.shaped.has_value() && decomposed.ids == composed.ids &&
                                        decomposed.shaped->text == composed.shaped->text,
                                    "U+0958 is U+0915 U+093C");
                      checks.expect(normalize::nfc(U"\u0929") == U"\u0929" && normalize::nfc(U"\u0928\u093C") == U"\u0929", "the nukta composes");
                      checks.expect(normalize::combiningClass(0x093C) == 7 && normalize::combiningClass(0x094D) == 9, "nukta and halant have their combining classes");
                      checks.expect(normalize::nfc(U"\u0E01\u0E48\u0E38") == U"\u0E01\u0E38\u0E48", "Thai marks are put in canonical order");
                      checks.expect(normalize::combiningClass(0x0E38) == 103 && normalize::combiningClass(0x0E48) == 107, "Thai combining classes");
                      checks.raise();
                  })
            .Execute();
    }};

[[nodiscard]] Lookup ligatureLookup(std::uint16_t first, std::vector<std::uint16_t> rest, std::uint16_t result) {
    return {4, {ligatures({{first, std::move(rest), result}})}};
}

const mdux::spec::Register flagsSurviveSubstitution{
    "A reph survives a substitution that replaces it, and a lookup that makes two of it or eats the sign is refused", "evidence-unit", [] {
        return speclab::Test("indic-role-propagation")
            .Given("fonts whose cjct lookups replace the reph glyph, split it, or join the left vowel sign to its consonant", [] {})
            .When("syllables are shaped", [] {})
            .Then("the first still puts the reph after the base, and the others are refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         single = shape(U"\u0930\u094D\u0915", {.extraGsub = {{"cjct", {1, {singles({{gReph, 41}})}}}}});
                      checks.expect(single.shaped.has_value() && single.ids == Ids{gKa, 41}, "a single substitution passes the reph mark on");
                      const auto split = shape(U"\u0930\u094D\u0915", {.extraGsub = {{"cjct", {2, {multiple(gReph, {41, 42})}}}}});
                      checks.expect(!split.shaped.has_value() && split.refusal.reason == indic::Reason::Feature, "a reph split in two is refused");
                      // A late ligature that takes the reph or the sign as a later component is the font's answer, and keeps their flags.
                      const auto splitSign = shape(U"\u0924\u093F", {.extraGsub = {{"pres", {2, {multiple(gI, {80, 81})}}}}});
                      checks.expect(!splitSign.shaped.has_value() && splitSign.refusal.reason == indic::Reason::Feature, "a late multiple substitution of the sign is refused, not emitted twice");
                      const auto splitReph = shape(U"\u0930\u094D\u0915", {.extraGsub = {{"pres", {2, {multiple(gReph, {81, 82})}}}}});
                      checks.expect(!splitReph.shaped.has_value() && splitReph.refusal.reason == indic::Reason::Feature, "a late multiple substitution of the reph is refused");
                      const auto fusedReph = shape(U"\u0930\u094D\u0915", {.extraGsub = {{"pres", ligatureLookup(gKa, {gReph}, 53)}}});
                      checks.expect(fusedReph.shaped.has_value() && fusedReph.ids == Ids{53}, "a ligature fusing the reph into the base keeps the reph's flag");
                      const auto fusedSign = shape(U"\u0924\u094D\u0915\u093F", {.extraGsub = {{"pres", ligatureLookup(gTaHalf, {gI}, 54)}}});
                      checks.expect(fusedSign.shaped.has_value() && fusedSign.ids == Ids{54, gKa}, "a ligature fusing the sign into the half form keeps the sign's flag");
                      const auto eaten = shape(U"\u0924\u093F", {.extraGsub = {{"cjct", ligatureLookup(gTa, {gI}, 52)}}});
                      checks.expect(!eaten.shaped.has_value() && eaten.refusal.reason == indic::Reason::Feature, "a consumed vowel sign is refused");
                      checks.expect(indic::codeOf(eaten.refusal.reason) == "TXT064", "with the code TXT064");
                      const auto odd = shape(U"\u0930\u094D\u0915", {.reph = false, .extraGsub = {{"rphf", {1, {singles({{gRa, 41}})}}}}});
                      checks.expect(!odd.shaped.has_value() && odd.refusal.reason == indic::Reason::Feature, "an rphf that is not a join of Ra and the halant is refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register unlistedFeatures{
    "A default-on feature outside the list is refused when a syllable reaches it, and one that is on by no default is not", "evidence-unit", [] {
        return speclab::Test("indic-unlisted-features")
            .Given("fonts with a pref, a calt and a dnom lookup", [] {})
            .When("syllables are shaped", [] {})
            .Then("the syllables the first two reach are refused and the others shape",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         pref = shape(U"\u0915\u094D\u0930", {.extraGsub = {{"pref", ligatureLookup(gHalant, {gRa}, gRaPref)}}});
                      checks.expect(!pref.shaped.has_value() && pref.refusal.reason == indic::Reason::Feature, "pref reached");
                      const auto calt = shape(U"\u0915", {.extraGsub = {{"calt", {1, {singles({{gKa, gKaNukta}})}}}}});
                      checks.expect(!calt.shaped.has_value() && calt.refusal.reason == indic::Reason::Feature, "calt reached");
                      const auto unreached = shape(U"\u0924", {.extraGsub = {{"pref", ligatureLookup(gHalant, {gRa}, gRaPref)}}});
                      checks.expect(unreached.shaped.has_value() && unreached.ids == Ids{gTa}, "a lookup no syllable reaches does not refuse");
                      const auto dnom = shape(U"\u0915", {.extraGsub = {{"dnom", {1, {singles({{gKa, gKaNukta}})}}}}});
                      checks.expect(dnom.shaped.has_value() && dnom.ids == Ids{gKa}, "dnom is on by no default");
                      const auto absent = shape(U"\u0915", {.script = "deva"});
                      checks.expect(!absent.shaped.has_value() && absent.refusal.reason == indic::Reason::Feature, "a font with only the old deva script is refused, not read as plain");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register devanagariRefusals{
    "A syllable the shaper cannot place is refused with a stable code", "evidence-unit", [] {
        return speclab::Test("indic-refusals")
            .Given("texts outside the grammar", [] {})
            .When("each is shaped", [] {})
            .Then("each is refused with its reason",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&](std::u32string_view text, indic::Reason reason, std::string_view what) {
                          const Outcome outcome = shape(text);
                          checks.expect(!outcome.shaped.has_value() && outcome.refusal.reason == reason, std::string{what});
                      };
                      refused(U"\u093F", indic::Reason::Syllable, "a vowel sign with no base");
                      refused(U"\u0915\u094D\u093E", indic::Reason::Syllable, "a vowel sign after a halant");
                      refused(U"\u0915\u094D\u200D\u0937", indic::Reason::Joiner, "a joiner after a halant");
                      refused(U"\u0924\u093F\u093F", indic::Reason::Syllable, "two vowel signs left of the base");
                      refused(U"\u0915\u093C\u093C", indic::Reason::Syllable, "a second nukta");
                      refused(U"\u00E9", indic::Reason::Syllable, "a character outside Devanagari and ASCII");
                      refused(U"\u0916", indic::Reason::NotDrawable, "a consonant the font draws by no glyph");
                      refused(U"\u0915\u093A", indic::Reason::MarkUnanchored, "a mark the font anchors nowhere");
                      refused(std::u32string(indic::maxTextLength + 1, U'a'), indic::Reason::TooLong, "a text past the bound");
                      checks.expect(indic::codeOf(indic::Reason::Joiner) == "TXT062" && indic::codeOf(indic::Reason::NotDrawable) == "TXT024" &&
                                        indic::codeOf(indic::Reason::MarkUnanchored) == "TXT031" && indic::codeOf(indic::Reason::Stacking) == "TXT065",
                                    "the codes are the documented ones");
                      checks.raise();
                  })
            .Execute();
    }};

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

[[nodiscard]] std::string digestOf(const std::filesystem::path& path) {
    const std::string bytes = slurp(path);
    const auto        hex   = mdux::evidence::toHex(mdux::evidence::sha256(std::as_bytes(std::span{bytes.data(), bytes.size()})));
    return std::string{hex.data(), hex.size()};
}

const mdux::spec::Register tableIsTheFiles{
    "The Indic table gives every code point of both blocks the category the pinned files do, and records their digests", "evidence-unit", [] {
        return speclab::Test("indic-table")
            .Given("IndicSyllabicCategory.txt and IndicPositionalCategory.txt", [] {})
            .When("they are parsed here, independently of the generator", [] {})
            .Then("the table agrees code point by code point",
                  [] {
                      const std::filesystem::path data = std::filesystem::path{MDUX_REPO_ROOT} / "tools/text/unicode/16.0.0";
                      const auto                  digests = indic::dataDigests();
                      Assertions::require(digests[0] == digestOf(data / "IndicSyllabicCategory.txt") && digests[1] == digestOf(data / "IndicPositionalCategory.txt"),
                                          "the table is not generated from the committed files; run generate_indic.py");
                      const auto parse = [&](const char* file) {
                          std::map<char32_t, std::string> values;
                          std::istringstream              lines{slurp(data / file)};
                          for (std::string line; std::getline(lines, line);) {
                              line = line.substr(0, line.find('#'));
                              const auto semicolon = line.find(';');
                              if (semicolon == std::string::npos) {
                                  continue;
                              }
                              std::string field = line.substr(0, semicolon);
                              std::string value = line.substr(semicolon + 1);
                              const auto  trim  = [](std::string& text) {
                                  while (!text.empty() && text.back() == ' ') {
                                      text.pop_back();
                                  }
                                  while (!text.empty() && text.front() == ' ') {
                                      text.erase(text.begin());
                                  }
                              };
                              trim(field);
                              trim(value);
                              const auto dots  = field.find("..");
                              const auto first = std::stoul(field.substr(0, dots), nullptr, 16);
                              const auto last  = dots == std::string::npos ? first : std::stoul(field.substr(dots + 2), nullptr, 16);
                              for (auto point = first; point <= last; ++point) {
                                  values[static_cast<char32_t>(point)] = value;
                              }
                          }
                          return values;
                      };
                      const auto syllabic   = parse("IndicSyllabicCategory.txt");
                      const auto positional = parse("IndicPositionalCategory.txt");
                      const auto camel      = [](std::string name) {
                          std::erase(name, '_');
                          return name;
                      };
                      const auto syllabicName = [&](indic::Syllabic value) {
                          static const std::map<indic::Syllabic, std::string> names{
                              {indic::Syllabic::Other, "Other"}, {indic::Syllabic::Avagraha, "Avagraha"}, {indic::Syllabic::Bindu, "Bindu"},
                              {indic::Syllabic::Consonant, "Consonant"}, {indic::Syllabic::ConsonantKiller, "ConsonantKiller"},
                              {indic::Syllabic::CantillationMark, "CantillationMark"}, {indic::Syllabic::ModifyingLetter, "ModifyingLetter"},
                              {indic::Syllabic::Nukta, "Nukta"}, {indic::Syllabic::Number, "Number"}, {indic::Syllabic::PureKiller, "PureKiller"},
                              {indic::Syllabic::ToneMark, "ToneMark"}, {indic::Syllabic::Virama, "Virama"}, {indic::Syllabic::Visarga, "Visarga"},
                              {indic::Syllabic::VowelDependent, "VowelDependent"}, {indic::Syllabic::VowelIndependent, "VowelIndependent"},
                          };
                          const auto found = names.find(value);
                          return found == names.end() ? std::string{"?"} : found->second;
                      };
                      const auto positionalName = [&](indic::Positional value) {
                          static const std::map<indic::Positional, std::string> names{
                              {indic::Positional::NA, "NA"}, {indic::Positional::Bottom, "Bottom"}, {indic::Positional::Left, "Left"},
                              {indic::Positional::Right, "Right"}, {indic::Positional::Top, "Top"}, {indic::Positional::VisualOrderLeft, "VisualOrderLeft"},
                          };
                          const auto found = names.find(value);
                          return found == names.end() ? std::string{"?"} : found->second;
                      };
                      std::size_t checked = 0;
                      for (const auto& [low, high] : std::array<std::pair<char32_t, char32_t>, 2>{{{0x0900, 0x097F}, {0x0E00, 0x0E7F}}}) {
                          for (char32_t point = low; point <= high; ++point) {
                              const auto s = syllabic.find(point);
                              const auto p = positional.find(point);
                              Assertions::require(syllabicName(indic::syllabicOf(point)) == (s == syllabic.end() ? "Other" : camel(s->second)),
                                                  "U+{:04X} has the wrong syllabic category", static_cast<std::uint32_t>(point));
                              Assertions::require(positionalName(indic::positionalOf(point)) == (p == positional.end() ? "NA" : camel(p->second)),
                                                  "U+{:04X} has the wrong positional category", static_cast<std::uint32_t>(point));
                              ++checked;
                          }
                      }
                      Assertions::require(checked == 2 * 128, "both blocks are covered");
                      Assertions::require(indic::syllabicOf(0x0041) == indic::Syllabic::Other && indic::positionalOf(0x0041) == indic::Positional::NA, "outside the blocks is Other and NA");
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Thai. Glyphs: 1 space, 3 'a'; ko 100, no 101, mai-ek 102 (mark), sara-i 103 (mark), sara-u 104 (mark), sara-aa 105, sara-am 106, sara-e 107,
// mai-tho 108 (mark), mai-ek over a vowel 109 (mark, reached by ccmp), nikhahit 110 (mark).
// ---------------------------------------------------------------------------

constexpr std::uint16_t tKo = 100, tNo = 101, tEk = 102, tI = 103, tU = 104, tAa = 105, tAm = 106, tE = 107, tTho = 108, tEkHigh = 109, tNikhahit = 110;

[[nodiscard]] std::optional<std::uint16_t> thaiGlyph(char32_t point) {
    static const std::map<char32_t, std::uint16_t> cmap{
        {U' ', 1}, {U'a', 3}, {0x0E01, tKo}, {0x0E19, tNo}, {0x0E48, tEk}, {0x0E34, tI}, {0x0E38, tU}, {0x0E32, tAa}, {0x0E33, tAm},
        {0x0E40, tE}, {0x0E49, tTho}, {0x0E4D, tNikhahit},
    };
    const auto found = cmap.find(point);
    return found == cmap.end() ? std::nullopt : std::optional<std::uint16_t>{found->second};
}

struct ThaiOptions {
    std::string                                 script{"thai"};
    bool                                        stacking{true};  ///< the ccmp that shifts a tone mark over a vowel, and its mkmk
    bool                                        gdef{true};      ///< whether the font has a GDEF table
    std::vector<std::pair<std::string, Lookup>> extraGsub;
};

[[nodiscard]] Bytes thaiFont(const ThaiOptions& options = {}) {
    std::vector<Lookup>  lookups;
    std::vector<Feature> features;
    if (options.stacking) {
        lookups.push_back({6, {chain({tI}, tEk, 1)}});
        lookups.push_back({1, {singles({{tEk, tEkHigh}})}});
        features.push_back({"ccmp", {0}});
    }
    for (const auto& [tag, lookup] : options.extraGsub) {
        lookups.push_back(lookup);
        features.push_back({tag, {static_cast<std::uint16_t>(lookups.size() - 1)}});
    }
    const auto bases = anchorables({tKo, tNo});
    std::vector<Lookup>  positions;
    std::vector<Feature> positionFeatures;
    positions.push_back({4, {markAttach({{tEk, 0, {50, 0}}, {tI, 0, {50, 0}}, {tTho, 0, {50, 0}}, {tNikhahit, 0, {50, 0}}, {tU, 1, {50, 0}}}, bases, 2)}});
    positionFeatures.push_back({"mark", {0}});
    if (options.stacking) {
        positions.push_back({6, {markAttach({{tEkHigh, 0, {50, 0}}}, {{tI, {std::pair{60, 900}}}}, 1)}});
        positionFeatures.push_back({"mkmk", {1}});
    }
    const std::vector<std::uint16_t> marks{tEk, tI, tU, tTho, tEkHigh, tNikhahit};
    std::vector<std::pair<std::string, Bytes>> tables{{"GSUB", layoutTable(options.script, features, lookups)},
                                                      {"GPOS", layoutTable(options.script, positionFeatures, positions)}};
    if (options.gdef) {
        tables.push_back({"GDEF", gdefTable(marks, {1, 3, tKo, tNo, tAa, tAm, tE})});
    }
    return sfnt(tables);
}

[[nodiscard]] Outcome thai(std::u32string_view text, const ThaiOptions& options = {}) {
    return run(thaiFont(options), text, true, thaiGlyph);
}

const mdux::spec::Register thaiStacking{
    "Thai marks stack through mark and mkmk, in the order base, above vowel, below vowel, tone mark", "evidence-unit", [] {
        return speclab::Test("thai-stacking")
            .Given("a synthetic Thai font with a ccmp that raises a tone mark over a vowel, and an mkmk for it", [] {})
            .When("clusters are shaped", [] {})
            .Then("each mark stands where the font's anchors put it",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         vowel = thai(U"\u0E01\u0E34");
                      checks.expect(vowel.shaped.has_value() && vowel.ids == Ids{tKo, tI} && vowel.shaped->glyphs[1].x == 50 && vowel.shaped->glyphs[1].y == 700,
                                    "an above vowel stands on the base");
                      const auto stacked = thai(U"\u0E01\u0E34\u0E48");
                      checks.expect(stacked.shaped.has_value() && stacked.ids == Ids{tKo, tI, tEkHigh} && stacked.shaped->glyphs[2].x == 60 &&
                                        stacked.shaped->glyphs[2].y == 1600 && stacked.shaped->glyphs[2].attachedTo == 0,
                                    "a tone mark over a vowel is raised by ccmp and stands on the vowel by mkmk");
                      const auto tone = thai(U"\u0E01\u0E48");
                      checks.expect(tone.shaped.has_value() && tone.ids == Ids{tKo, tEk} && tone.shaped->glyphs[1].y == 700, "a tone mark alone stands on the base");
                      const auto below = thai(U"\u0E01\u0E38\u0E48");
                      checks.expect(below.shaped.has_value() && below.ids == Ids{tKo, tU, tEk} && below.shaped->glyphs[2].y == 700 && below.shaped->glyphs[1].y == -100,
                                    "a below vowel and a tone mark are on opposite sides, each on the base");
                      checks.expect(thai(U"\u0E01\u0E34\u0E38").shaped.has_value(), "an above and a below vowel are on opposite sides");
                      const auto typedOtherWay = thai(U"\u0E01\u0E48\u0E38");
                      checks.expect(typedOtherWay.shaped.has_value() && typedOtherWay.ids == below.ids && typedOtherWay.shaped->text == below.shaped->text,
                                    "canonical order: the tone mark typed first shapes as the one typed last");
                      const auto am = thai(U"\u0E19\u0E49\u0E33");
                      checks.expect(am.shaped.has_value() && am.ids == Ids{tNo, tTho, tAm}, "a tone mark before sara am");
                      const auto leading = thai(U"\u0E40\u0E01 a");
                      checks.expect(leading.shaped.has_value() && leading.ids == Ids{tE, tKo, 1, 3}, "a vowel written before its consonant keeps its place");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register thaiRefusals{
    "An unsupported Thai stacking, or a mark the font cannot stack, is refused", "evidence-unit", [] {
        return speclab::Test("thai-refusals")
            .Given("Thai clusters outside the stacking order and fonts without the anchors", [] {})
            .When("each is shaped", [] {})
            .Then("each is refused with its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&](std::u32string_view text, indic::Reason reason, std::string_view what, const ThaiOptions& options = {}) {
                          const Outcome outcome = thai(text, options);
                          checks.expect(!outcome.shaped.has_value() && outcome.refusal.reason == reason, std::string{what});
                      };
                      refused(U"\u0E34", indic::Reason::Stacking, "a mark with no consonant");
                      refused(U"\u0E40", indic::Reason::Stacking, "a leading vowel with nothing after it");
                      refused(U"\u0E01\u0E48\u0E34", indic::Reason::Stacking, "a tone mark before the vowel it should be over");
                      refused(U"\u0E01\u0E48\u0E49", indic::Reason::Stacking, "two tone marks");
                      refused(U"\u0E01\u0E34\u0E33", indic::Reason::Stacking, "sara am after a vowel above");
                      refused(U"\u0E01\u0E34\u0E49", indic::Reason::MarkUnanchored, "a second mark above with no mkmk anchor between the two");
                      refused(U"\u0E01\u0E34\u0E48", indic::Reason::MarkUnanchored, "no mkmk at all in the font", {.stacking = false});
                      refused(U"\u0E01\u0E34\u0E38\u0E48", indic::Reason::MarkUnanchored,
                              "a tone mark over an above vowel with a below vowel between them has no mkmk anchor, so it is not attached to the base");
                      refused(U"\u0E01\u0E48", indic::Reason::MarkUnanchored, "a tone mark in a font with no GDEF is never taken for a base", {.gdef = false});
                      refused(U"\u0E02", indic::Reason::NotDrawable, "a consonant the font draws by no glyph");
                      refused(U"\u0E01", indic::Reason::Feature, "a font that declares no thai script", {.script = "latn"});
                      refused(U"\u0E01", indic::Reason::Feature, "a default-on feature reached", {.extraGsub = {{"calt", {1, {singles({{tKo, tNo}})}}}}});
                      refused(U"\u0E01\u200D", indic::Reason::Joiner, "a joiner");
                      refused(U"\u0E01\u00E9", indic::Reason::Syllable, "a character outside Thai and ASCII");
                      checks.expect(indic::codeOf(indic::Reason::Stacking) == "TXT065", "the stacking code");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
