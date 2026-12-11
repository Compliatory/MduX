// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/text
// Role: `GPOS` mark filtering and mark-to-ligature, pair kerning with the legacy table, and cursive attachment (#552).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker (D4: unit tests per lookup type)
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// Compliance: ADR-086 Kerning, mark filtering and cursive attachment in the baker
// LLM: The fonts are built here, table by table, so each case states exactly which adjustment it expects; the numbers in
//      a case are its own arithmetic, not read back from the code under test. The Arabic string of the cursive case is
//      baked in this test only: the repertoire refuses Arabic until F6, and nothing here widens it.

import std;
import speclab;
import mdux.evidence.json;
import mdux.font.schema;
import mdux.tools.cli;
import mdux.tools.gpos;
import mdux.tools.otlayout;
import mdux.tools.textbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace bake   = mdux::tools::textbake;
namespace cli    = mdux::tools::cli;
namespace gpos   = mdux::tools::gpos;
namespace json   = mdux::evidence::json;
namespace layout = mdux::tools::otlayout;
using speclab::core::Assertions;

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

/// A header followed by subtables reached by 16-bit offsets from its start.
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
    void none() {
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

// ---------------------------------------------------------------------------
// GPOS and GDEF
// ---------------------------------------------------------------------------

struct Lookup {
    std::uint16_t      type;
    std::vector<Bytes> subtables;
    std::uint16_t      flags{0};
    std::uint16_t      markSet{0};
};

struct Feature {
    std::string                tag;
    std::vector<std::uint16_t> lookups;
};

struct Language {
    std::string                tag;  ///< empty for the default
    std::vector<std::uint16_t> features;
};

struct ScriptEntry {
    std::string           tag;
    std::vector<Language> languages;
};

[[nodiscard]] Bytes gposTable(const std::vector<ScriptEntry>& scripts, const std::vector<Feature>& features, const std::vector<Lookup>& lookups,
                              std::uint32_t version = 0x00010000) {
    const auto langSys = [](const Language& language) {
        Bytes out;
        u16(out, 0);
        u16(out, 0xFFFF);
        u16(out, static_cast<std::uint32_t>(language.features.size()));
        for (const std::uint16_t feature : language.features) {
            u16(out, feature);
        }
        return out;
    };
    Node scriptList;
    scriptList.word(static_cast<std::uint32_t>(scripts.size()));
    for (const ScriptEntry& entry : scripts) {
        Node        script;
        std::size_t others = 0;
        for (const Language& language : entry.languages) {
            others += language.tag.empty() ? 0 : 1;
        }
        const auto fallback = std::ranges::find(entry.languages, std::string{}, &Language::tag);
        if (fallback != entry.languages.end()) {
            script.child(langSys(*fallback));
        } else {
            script.none();
        }
        script.word(static_cast<std::uint32_t>(others));
        for (const Language& language : entry.languages) {
            if (language.tag.empty()) {
                continue;
            }
            for (const char c : language.tag) {
                script.header.push_back(static_cast<std::uint8_t>(c));
            }
            script.child(langSys(language));
        }
        for (const char c : entry.tag) {
            scriptList.header.push_back(static_cast<std::uint8_t>(c));
        }
        scriptList.child(script.build());
    }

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
        if ((lookup.flags & 0x0010u) != 0) {
            table.word(lookup.markSet);
        }
        lookupList.child(table.build());
    }

    Node header;
    u32(header.header, version);
    header.child(scriptList.build());
    header.child(featureList.build());
    header.child(lookupList.build());
    return header.build();
}

/// One script with one default language system naming `features`.
[[nodiscard]] std::vector<ScriptEntry> oneScript(std::string tag, std::vector<std::uint16_t> features) {
    return {{.tag = std::move(tag), .languages = {{.tag = "", .features = std::move(features)}}}};
}

[[nodiscard]] Bytes anchor(int x, int y) {
    Bytes out;
    u16(out, 1);
    u16(out, static_cast<std::uint32_t>(x));
    u16(out, static_cast<std::uint32_t>(y));
    return out;
}

using Anchors = std::vector<std::optional<std::pair<int, int>>>;  ///< per mark class

/// A MarkBasePos (type 4) or MarkMarkPos (type 6) subtable over one mark class set: the marks as (glyph, class, anchor)
/// and the attachees as (glyph, anchor per class).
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
                baseArray.none();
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

/// A MarkLigPos (type 5) subtable: each ligature has a row of anchors per component.
[[nodiscard]] Bytes markLigature(const std::vector<std::tuple<std::uint16_t, std::uint16_t, std::pair<int, int>>>& marks,
                                 const std::vector<std::pair<std::uint16_t, std::vector<Anchors>>>& ligatures, std::uint16_t classes) {
    std::vector<std::uint16_t> markGlyphs;
    Node                       markArray;
    markArray.word(static_cast<std::uint32_t>(marks.size()));
    for (const auto& [glyph, cls, at] : marks) {
        markGlyphs.push_back(glyph);
        markArray.word(cls);
        markArray.child(anchor(at.first, at.second));
    }
    std::vector<std::uint16_t> ligatureGlyphs;
    Node                       ligatureArray;
    ligatureArray.word(static_cast<std::uint32_t>(ligatures.size()));
    for (const auto& [glyph, components] : ligatures) {
        ligatureGlyphs.push_back(glyph);
        Node attach;
        attach.word(static_cast<std::uint32_t>(components.size()));
        for (const Anchors& row : components) {
            for (const auto& at : row) {
                if (at.has_value()) {
                    attach.child(anchor(at->first, at->second));
                } else {
                    attach.none();
                }
            }
        }
        ligatureArray.child(attach.build());
    }
    Node node;
    node.word(1);
    node.child(coverage(markGlyphs));
    node.child(coverage(ligatureGlyphs));
    node.word(classes);
    node.child(markArray.build());
    node.child(ligatureArray.build());
    return node.build();
}

/// A GDEF of version 1.2: glyph classes, mark attachment classes and mark filtering sets.
[[nodiscard]] Bytes gdefTable(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& classes,
                              const std::vector<std::pair<std::uint16_t, std::uint16_t>>& attachment = {},
                              const std::vector<std::vector<std::uint16_t>>&               sets       = {}) {
    Bytes header;
    u16(header, 1);
    u16(header, 2);
    const Bytes glyphClasses = classDef(classes);
    const Bytes attachClasses = classDef(attachment);
    Bytes       setsTable;
    u16(setsTable, 1);
    u16(setsTable, static_cast<std::uint32_t>(sets.size()));
    Bytes coverages;
    for (const auto& set : sets) {
        u32(setsTable, static_cast<std::uint32_t>(4 + 4 * sets.size() + coverages.size()));
        const Bytes table = coverage(set);
        coverages.insert(coverages.end(), table.begin(), table.end());
    }
    setsTable.insert(setsTable.end(), coverages.begin(), coverages.end());
    std::size_t at = 14;
    u16(header, classes.empty() ? 0 : static_cast<std::uint32_t>(at));
    at += classes.empty() ? 0 : glyphClasses.size();
    u16(header, 0);
    u16(header, 0);
    u16(header, attachment.empty() ? 0 : static_cast<std::uint32_t>(at));
    at += attachment.empty() ? 0 : attachClasses.size();
    u16(header, sets.empty() ? 0 : static_cast<std::uint32_t>(at));
    Bytes out = header;
    if (!classes.empty()) {
        out.insert(out.end(), glyphClasses.begin(), glyphClasses.end());
    }
    if (!attachment.empty()) {
        out.insert(out.end(), attachClasses.begin(), attachClasses.end());
    }
    if (!sets.empty()) {
        out.insert(out.end(), setsTable.begin(), setsTable.end());
    }
    return out;
}

// ---------------------------------------------------------------------------
// Mark filtering, lookup flags and mark-to-ligature
// ---------------------------------------------------------------------------

// Glyphs: 1 base, 2 ligature, 3 mark A (class 1 attachment), 4 mark B (class 2 attachment), 5 mark C, 6 another base.
constexpr std::uint16_t baseGlyph = 1;
constexpr std::uint16_t ligGlyph  = 2;
constexpr std::uint16_t markA     = 3;
constexpr std::uint16_t markB     = 4;
constexpr std::uint16_t markC     = 5;
constexpr std::uint16_t otherBase = 6;

[[nodiscard]] Bytes markFont(Lookup lookup, const Bytes& gdef = gdefTable({{baseGlyph, 1}, {ligGlyph, 2}, {markA, 3}, {markB, 3}, {markC, 3}, {otherBase, 1}},
                                                                           {{markA, 1}, {markB, 2}, {markC, 1}}, {{markA, markC}})) {
    std::vector<std::pair<std::string, Bytes>> tables{{"GPOS", gposTable(oneScript("latn", {0}), {{"mark", {0}}}, {std::move(lookup)})}};
    if (!gdef.empty()) {
        tables.emplace_back("GDEF", gdef);
    }
    return sfnt(std::move(tables));
}

[[nodiscard]] std::optional<gpos::Offset> markOffset(const Bytes& font, std::uint16_t attachee, std::uint16_t mark, std::string& why,
                                                     std::optional<std::size_t> component = std::nullopt) {
    const auto anchors = gpos::MarkPositioning::parse(asBytes(font), why);
    if (!anchors.has_value()) {
        return std::nullopt;
    }
    return anchors->offset(gpos::Script::Latin, gpos::Target::Base, attachee, mark, component);
}

/// A mark-to-base subtable giving three marks anchors on `baseGlyph`: mark at (10, 20) lands the base's anchor (110, 220) at (100, 200).
[[nodiscard]] Bytes threeMarks() {
    return markAttach({{markA, 0, {10, 20}}, {markB, 0, {10, 20}}, {markC, 0, {10, 20}}}, {{baseGlyph, {{{110, 220}}}}, {otherBase, {{{50, 60}}}}}, 1);
}

const mdux::spec::Register markFilteringSets{
    "A mark-to-base lookup honours its mark filtering set, mark attachment class and ignore flags, and refuses a set the font lacks", "evidence-unit", [] {
        return speclab::Test("gpos-mark-filtering")
            .Given("built fonts whose mark lookup carries each flag, over a GDEF with classes, attachment classes and one mark set", [] {})
            .When("marks are anchored on bases", [] {})
            .Then("a filtered mark has no anchor, a passing mark has the font's, and a flag with nothing to read it from is refused",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const auto         expectAt = [&](std::string_view what, const Bytes& font, std::uint16_t attachee, std::uint16_t mark,
                                                const std::optional<gpos::Offset>& wanted) {
                          const auto got = markOffset(font, attachee, mark, why);
                          const bool same = got.has_value() == wanted.has_value() && (!wanted.has_value() || (got->x == wanted->x && got->y == wanted->y));
                          checks.expect(same, std::format("{}: {}", what, got.has_value() ? std::format("offset {},{}", got->x, got->y) : "no offset (" + why + ")"));
                      };
                      const gpos::Offset anchored{100, 200};
                      // Without flags every mark is anchored.
                      const Lookup plain{4, {threeMarks()}};
                      expectAt("no flags, mark A", markFont(plain), baseGlyph, markA, anchored);
                      expectAt("no flags, mark B", markFont(plain), baseGlyph, markB, anchored);
                      // UseMarkFilteringSet (0x0010): set 0 holds marks A and C only.
                      const Lookup filtered{4, {threeMarks()}, 0x0010, 0};
                      expectAt("set 0 holds mark A", markFont(filtered), baseGlyph, markA, anchored);
                      expectAt("set 0 does not hold mark B", markFont(filtered), baseGlyph, markB, std::nullopt);
                      expectAt("set 0 holds mark C", markFont(filtered), baseGlyph, markC, anchored);
                      // A set the GDEF does not hold is a malformed font, not an empty set.
                      expectAt("a set index past the GDEF's", markFont({4, {threeMarks()}, 0x0010, 3}), baseGlyph, markA, std::nullopt);
                      checks.expect(why.find("mark filtering set") != std::string::npos, "that refusal names the set: " + why);
                      // A mark attachment class (flags high byte): class 1 holds marks A and C.
                      const Lookup attachmentClass{4, {threeMarks()}, 0x0100};
                      expectAt("attachment class 1, mark A", markFont(attachmentClass), baseGlyph, markA, anchored);
                      expectAt("attachment class 1, mark B", markFont(attachmentClass), baseGlyph, markB, std::nullopt);
                      // IgnoreMarks, IgnoreBaseGlyphs and IgnoreLigatures: the lookup does not apply to what it skips.
                      expectAt("IgnoreMarks skips the mark", markFont({4, {threeMarks()}, 0x0008}), baseGlyph, markA, std::nullopt);
                      expectAt("IgnoreBaseGlyphs skips a base", markFont({4, {threeMarks()}, 0x0002}), baseGlyph, markA, std::nullopt);
                      expectAt("IgnoreLigatures keeps a base", markFont({4, {threeMarks()}, 0x0004}), baseGlyph, markA, anchored);
                      // The same mark on another base takes that base's anchor: only the attachee changed.
                      expectAt("another base", markFont(plain), otherBase, markA, gpos::Offset{40, 40});
                      // A flag that needs GDEF classes, with no GDEF, cannot be applied and is refused.
                      for (const std::uint16_t flags : {0x0002, 0x0004, 0x0008, 0x0010, 0x0100}) {
                          const auto font = markFont({4, {threeMarks()}, static_cast<std::uint16_t>(flags)}, Bytes{});
                          why.clear();
                          const auto got = markOffset(font, baseGlyph, markA, why);
                          checks.expect(!got.has_value() && !why.empty(), std::format("flags {:#06x} without a GDEF are refused", flags));
                      }
                      // A lookup type the feature does not hold stays refused.
                      std::string refused;
                      const auto  pair = markFont({2, {Bytes(10, 0)}});
                      checks.expect(!gpos::MarkPositioning::parse(asBytes(pair), refused).has_value() && refused.find("lookup type 2") != std::string::npos,
                                    "a PairPos lookup under mark is refused: " + refused);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register markFilteringMarkToMark{
    "A mark-to-mark lookup filters the mark it attaches to by the same set, and skips it only by the filters", "evidence-unit", [] {
        return speclab::Test("gpos-mark-filtering-mkmk")
            .Given("a mkmk lookup with a mark filtering set holding mark A only", [] {})
            .When("mark B and mark C are placed on mark A, and mark A on mark C", [] {})
            .Then("both ends of the pair must pass the set",
                  [] {
                      mdux::spec::Checks checks;
                      const Bytes        table = markAttach({{markA, 0, {0, 0}}, {markB, 0, {0, 0}}, {markC, 0, {0, 0}}},
                                                            {{markA, {{{30, 40}}}}, {markC, {{{70, 80}}}}}, 1);
                      const auto         font  = sfnt({{"GPOS", gposTable(oneScript("latn", {0}), {{"mkmk", {0}}}, {{6, {table}, 0x0010, 1}})},
                                                       {"GDEF", gdefTable({{baseGlyph, 1}, {markA, 3}, {markB, 3}, {markC, 3}}, {}, {{markB}, {markA, markB}})}});
                      std::string        why;
                      const auto         anchors = gpos::MarkPositioning::parse(asBytes(font), why);
                      Assertions::require(anchors.has_value(), "parses: {}", why);
                      const auto stack = [&](std::uint16_t onto, std::uint16_t mark) { return anchors->offset(gpos::Script::Latin, gpos::Target::Mark, onto, mark); };
                      checks.expect(stack(markA, markB).has_value() && stack(markA, markB)->x == 30 && stack(markA, markB)->y == 40, "B on A, both in set 1");
                      checks.expect(!stack(markC, markB).has_value(), "B on C: C is not in the set, so the lookup does not reach it");
                      checks.expect(!stack(markA, markC).has_value(), "C on A: C is not in the set");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register markToLigature{
    "A mark on a ligature takes the anchor of one of its components, the last by default, and none from a component it lacks", "evidence-unit", [] {
        return speclab::Test("gpos-mark-ligature")
            .Given("a MarkLigPos lookup under mark, a ligature of three components and a mark with a class", [] {})
            .When("the mark is anchored on the ligature", [] {})
            .Then("the last component is the default, another can be asked for, and a missing one anchors nothing",
                  [] {
                      mdux::spec::Checks checks;
                      // Components anchor the mark at (100, 0), (200, 0) and (300, 0); the mark's own anchor is (10, 5).
                      const Bytes ligatureTable = markLigature({{markA, 0, {10, 5}}},
                                                               {{ligGlyph, {{{{100, 0}}}, {{{200, 0}}}, {{{300, 0}}}}}, {otherBase, {{std::nullopt}}}}, 1);
                      const auto  font          = markFont({5, {ligatureTable}});
                      std::string why;
                      const auto  last   = markOffset(font, ligGlyph, markA, why);
                      checks.expect(last.has_value() && last->x == 290 && last->y == -5, "last component: " + why);
                      for (std::size_t component = 0; component < 3; ++component) {
                          const auto at = markOffset(font, ligGlyph, markA, why, component);
                          checks.expect(at.has_value() && at->x == static_cast<int>(100 * (component + 1)) - 10 && at->y == -5,
                                        std::format("component {}", component));
                      }
                      checks.expect(!markOffset(font, ligGlyph, markA, why, 3).has_value(), "a fourth component does not exist");
                      checks.expect(!markOffset(font, otherBase, markA, why).has_value(), "a null anchor anchors nothing");
                      // Mark-to-base and mark-to-ligature lookups share the `mark` feature; the later lookup wins.
                      const Bytes both = [&] {
                          std::vector<std::pair<std::string, Bytes>> tables{
                              {"GPOS", gposTable(oneScript("latn", {0}), {{"mark", {0, 1}}},
                                                 {{4, {markAttach({{markA, 0, {0, 0}}}, {{baseGlyph, {{{{11, 22}}}}}}, 1)}}, {5, {ligatureTable}}})},
                              {"GDEF", gdefTable({{baseGlyph, 1}, {ligGlyph, 2}, {markA, 3}})}};
                          return sfnt(std::move(tables));
                      }();
                      const auto onBase = markOffset(both, baseGlyph, markA, why);
                      checks.expect(onBase.has_value() && onBase->x == 11 && onBase->y == 22, "the base lookup still anchors a base: " + why);
                      checks.expect(markOffset(both, ligGlyph, markA, why).has_value(), "and the ligature lookup a ligature");
                      // A ligature with no component is malformed.
                      checks.expect(!markOffset(markFont({5, {markLigature({{markA, 0, {0, 0}}}, {{ligGlyph, {}}}, 1)}}), ligGlyph, markA, why).has_value(),
                                    "a ligature with no components is refused");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Pair kerning
// ---------------------------------------------------------------------------

// A value record is built from its format and fields in OpenType's order.
struct Value {
    std::uint16_t              format{0x0004};  ///< xAdvance
    std::vector<std::int16_t>  fields{0};
};

void putValue(Bytes& out, const Value& value) {
    for (const std::int16_t field : value.fields) {
        u16(out, static_cast<std::uint16_t>(field));
    }
}

/// PairPos format 1: for each first glyph, its (second glyph, value) pairs.
[[nodiscard]] Bytes pairFormat1(const std::vector<std::pair<std::uint16_t, std::vector<std::pair<std::uint16_t, Value>>>>& sets,
                                std::uint16_t format1 = 0x0004, std::uint16_t format2 = 0) {
    std::vector<std::uint16_t> firsts;
    Node                       node;
    node.word(1);
    for (const auto& [first, pairs] : sets) {
        firsts.push_back(first);
    }
    node.child(coverage(firsts));
    node.word(format1);
    node.word(format2);
    node.word(static_cast<std::uint32_t>(sets.size()));
    for (const auto& [first, pairs] : sets) {
        Bytes set;
        u16(set, static_cast<std::uint32_t>(pairs.size()));
        for (const auto& [second, value] : pairs) {
            u16(set, second);
            putValue(set, value);
            if (format2 != 0) {
                u16(set, 0);
            }
        }
        node.child(set);
    }
    return node.build();
}

/// PairPos format 2: first glyphs covered, classes of each side, and a value for each pair of classes.
[[nodiscard]] Bytes pairFormat2(const std::vector<std::uint16_t>& covered, const std::vector<std::pair<std::uint16_t, std::uint16_t>>& firstClasses,
                                const std::vector<std::pair<std::uint16_t, std::uint16_t>>& secondClasses, std::uint16_t firstCount,
                                std::uint16_t secondCount, const std::vector<Value>& matrix, std::uint16_t format1 = 0x0004, std::uint16_t format2 = 0) {
    Node node;
    node.word(2);
    node.child(coverage(covered));
    node.word(format1);
    node.word(format2);
    node.child(classDef(firstClasses));
    node.child(classDef(secondClasses));
    node.word(firstCount);
    node.word(secondCount);
    for (const Value& value : matrix) {
        putValue(node.header, value);
        if (format2 != 0) {
            u16(node.header, 0);
        }
    }
    return node.build();
}

using KernPairs = std::vector<std::tuple<std::uint16_t, std::uint16_t, int>>;

/// A legacy `kern` table of format 0 subtables, each over (left, right, value) with its own coverage bits.
[[nodiscard]] Bytes legacyKernTables(const std::vector<std::pair<std::uint16_t, KernPairs>>& tables, std::uint16_t version = 0) {
    Bytes out;
    u16(out, version);
    u16(out, static_cast<std::uint32_t>(tables.size()));
    for (const auto& [coverageBits, pairs] : tables) {
        u16(out, 0);  // subtable version
        u16(out, static_cast<std::uint32_t>(14 + 6 * pairs.size()));
        u16(out, coverageBits);
        u16(out, static_cast<std::uint32_t>(pairs.size()));
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        for (const auto& [left, right, value] : pairs) {
            u16(out, left);
            u16(out, right);
            u16(out, static_cast<std::uint16_t>(value));
        }
    }
    return out;
}

[[nodiscard]] Bytes legacyKern(const KernPairs& pairs, std::uint16_t coverageBits = 0x0001, std::uint16_t version = 0) {
    return legacyKernTables({{coverageBits, pairs}}, version);
}

// Glyphs of the kerning fonts: 1 space, 2 'A', 3 'V', 4 'T', 5 'o', 6 'a'.
[[nodiscard]] Bytes kernFont(std::vector<Lookup> lookups, std::vector<ScriptEntry> scripts = oneScript("latn", {0}), std::optional<Bytes> legacy = std::nullopt,
                             const Bytes& gdef = gdefTable({{1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}, {7, 3}}),
                             std::vector<Feature> features = {}) {
    std::vector<std::pair<std::string, Bytes>> tables;
    if (features.empty()) {
        std::vector<std::uint16_t> all;
        for (std::size_t i = 0; i < lookups.size(); ++i) {
            all.push_back(static_cast<std::uint16_t>(i));
        }
        features = {{"kern", all}};
    }
    if (!lookups.empty()) {
        tables.emplace_back("GPOS", gposTable(scripts, features, lookups));
    }
    if (legacy.has_value()) {
        tables.emplace_back("kern", *legacy);
    }
    if (!gdef.empty()) {
        tables.emplace_back("GDEF", gdef);
    }
    return sfnt(std::move(tables));
}

using Value1Sets = std::vector<std::pair<std::uint16_t, std::vector<std::pair<std::uint16_t, Value>>>>;

[[nodiscard]] Value xAdvance(int value) {
    return {0x0004, {static_cast<std::int16_t>(value)}};
}

const mdux::spec::Register kernLookups{
    "PairPos formats 1 and 2 under kern give a pair's adjustment, lookups add, and the first subtable that holds a pair ends its lookup", "evidence-unit", [] {
        return speclab::Test("gpos-kern-pairpos")
            .Given("a font with a format 1 lookup, a format 2 lookup and an extension lookup under one kern feature", [] {})
            .When("pairs are asked for", [] {})
            .Then("each is the font's arithmetic",
                  [] {
                      mdux::spec::Checks checks;
                      // Lookup 0, format 1: (A, V) -100 and (A, a) -30. Lookup 1, format 2: A and T against classes of V and o.
                      const Bytes f1 = pairFormat1({{2, {{3, xAdvance(-100)}, {6, xAdvance(-30)}}}});
                      const Bytes f2 = pairFormat2({2, 4}, {{2, 1}, {4, 2}}, {{3, 1}, {5, 2}}, 3, 3,
                                                   {xAdvance(0), xAdvance(0), xAdvance(0),   // class 0
                                                    xAdvance(0), xAdvance(-20), xAdvance(5),  // A: V, o
                                                    xAdvance(0), xAdvance(-70), xAdvance(-45)});  // T: V, o
                      std::string why;
                      const auto  font    = kernFont({{2, {f1}}, {2, {f2}}});
                      const auto  kerning = gpos::Kerning::parse(asBytes(font), why);
                      Assertions::require(kerning.has_value(), "parses: {}", why);
                      checks.expect(kerning->source() == gpos::KernSource::Gpos && !kerning->hasLegacy(), "the source is GPOS alone");
                      const auto value = [&](std::uint16_t a, std::uint16_t b) { return kerning->gpos(gpos::Script::Latin, a, b); };
                      checks.expect(value(2, 3).value == -120 && value(2, 3).matched && !value(2, 3).unrepresentable, "A V: -100 from lookup 0 and -20 from lookup 1");
                      checks.expect(value(2, 6).value == -30, "A a: only the first lookup holds it");
                      checks.expect(value(2, 5).value == 5, "A o: only the format 2 class pair");
                      checks.expect(value(4, 3).value == -70 && value(4, 5).value == -45, "T V and T o from the matrix");
                      checks.expect(!value(3, 2).matched && value(3, 2).value == 0, "V A is held by nothing: zero, and not matched");
                      checks.expect(value(4, 6).matched && value(4, 6).value == 0, "T a: covered, class 0 of the second glyph: matched, zero");
                      // Format 1 does not stop the next subtable of its lookup when the pair is absent from its set.
                      const Bytes other = pairFormat1({{2, {{5, xAdvance(11)}}}});
                      const auto  two   = kernFont({{2, {f1, other}}}, oneScript("latn", {0}), std::nullopt, gdefTable({{1, 1}}), {{"kern", {0}}});
                      const auto  both  = gpos::Kerning::parse(asBytes(two), why);
                      Assertions::require(both.has_value(), "parses: {}", why);
                      checks.expect(both->gpos(gpos::Script::Latin, 2, 5).value == 11, "a pair the first subtable lacks is read from the next");
                      checks.expect(both->gpos(gpos::Script::Latin, 2, 3).value == -100, "and one the first holds is not added again by the second");
                      // An extension lookup (type 9) wrapping a PairPos subtable.
                      Bytes extension;
                      u16(extension, 1);
                      u16(extension, 2);
                      u32(extension, 8);
                      extension.insert(extension.end(), f1.begin(), f1.end());
                      const auto wrapped = kernFont({{9, {extension}}}, oneScript("latn", {0}), std::nullopt, gdefTable({{1, 1}}), {{"kern", {0}}});
                      const auto ext     = gpos::Kerning::parse(asBytes(wrapped), why);
                      checks.expect(ext.has_value() && ext->gpos(gpos::Script::Latin, 2, 3).value == -100, "an extension lookup is read through: " + why);
                      // A value record carrying device offsets still reads its design advance.
                      const Bytes device = pairFormat1({{2, {{3, {0x0044, {-60, 0}}}}}}, 0x0044);
                      const auto  withDevice = kernFont({{2, {device}}}, oneScript("latn", {0}), std::nullopt, gdefTable({{1, 1}}), {{"kern", {0}}});
                      const auto  dev        = gpos::Kerning::parse(asBytes(withDevice), why);
                      checks.expect(dev.has_value() && dev->gpos(gpos::Script::Latin, 2, 3).value == -60 && !dev->gpos(gpos::Script::Latin, 2, 3).unrepresentable,
                                    "a device offset is not read: " + why);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kernUnrepresentable{
    "A kern record that moves more than the first glyph's advance is reported, never reduced to a number", "evidence-unit", [] {
        return speclab::Test("gpos-kern-unrepresentable")
            .Given("records that place the first glyph, move it up, change the second glyph or carry a second value", [] {})
            .When("the pair is asked for", [] {})
            .Then("it is marked unrepresentable",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const auto         unrepresentable = [&](std::string_view what, const Bytes& subtable) {
                          const auto font    = kernFont({{2, {subtable}}}, oneScript("latn", {0}), std::nullopt, gdefTable({{1, 1}}), {{"kern", {0}}});
                          const auto kerning = gpos::Kerning::parse(asBytes(font), why);
                          checks.expect(kerning.has_value(), std::format("{} parses: {}", what, why));
                          if (kerning.has_value()) {
                              const gpos::KernValue got = kerning->gpos(gpos::Script::Latin, 2, 3);
                              checks.expect(got.matched && got.unrepresentable, std::format("{} is unrepresentable", what));
                          }
                      };
                      // xPlacement (0x1) and xAdvance (0x4) together: the first glyph is drawn shifted.
                      unrepresentable("an xPlacement", pairFormat1({{2, {{3, {0x0005, {7, -50}}}}}}, 0x0005));
                      unrepresentable("a yAdvance", pairFormat1({{2, {{3, {0x000C, {-50, 9}}}}}}, 0x000C));
                      unrepresentable("a yPlacement", pairFormat1({{2, {{3, {0x0006, {4, -50}}}}}}, 0x0006));
                      // A second value record, even of zeros, consumes the second glyph.
                      unrepresentable("a second value record", pairFormat1({{2, {{3, xAdvance(-50)}}}}, 0x0004, 0x0004));
                      unrepresentable("a second value record in a matrix", pairFormat2({2}, {{2, 0}}, {{3, 1}}, 1, 2, {xAdvance(0), xAdvance(-50)}, 0x0004, 0x0004));
                      // The same fields at zero are plain.
                      const Bytes zeros = pairFormat1({{2, {{3, {0x0005, {0, -50}}}}}}, 0x0005);
                      const auto  font  = kernFont({{2, {zeros}}}, oneScript("latn", {0}), std::nullopt, gdefTable({{1, 1}}), {{"kern", {0}}});
                      const auto  plain = gpos::Kerning::parse(asBytes(font), why);
                      checks.expect(plain.has_value() && plain->gpos(gpos::Script::Latin, 2, 3).value == -50 && !plain->gpos(gpos::Script::Latin, 2, 3).unrepresentable,
                                    "zero placements leave the advance plain");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kernSources{
    "The legacy kern table is read beside GPOS, which wins when both exist, and either alone is the source", "evidence-unit", [] {
        return speclab::Test("gpos-kern-sources")
            .Given("fonts with GPOS kerning only, a kern table only, and both", [] {})
            .When("their kerning is read", [] {})
            .Then("one source wins, the other stays comparable, and a legacy table of a shape this baker does not read is refused",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const Bytes        f1       = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      const auto         legacy   = legacyKern({{2, 3, -100}, {4, 5, -45}});
                      const auto         gposOnly = gpos::Kerning::parse(asBytes(kernFont({{2, {f1}}}, oneScript("latn", {0}), std::nullopt, gdefTable({{1, 1}}), {{"kern", {0}}})), why);
                      const auto         kernOnly = gpos::Kerning::parse(asBytes(kernFont({}, {}, legacy)), why);
                      const auto         both     = gpos::Kerning::parse(asBytes(kernFont({{2, {f1}}}, oneScript("latn", {0}), legacy, gdefTable({{1, 1}}), {{"kern", {0}}})), why);
                      Assertions::require(gposOnly.has_value() && kernOnly.has_value() && both.has_value(), "all three parse: {}", why);
                      checks.expect(gposOnly->source() == gpos::KernSource::Gpos && !gposOnly->hasLegacy(), "GPOS alone");
                      checks.expect(kernOnly->source() == gpos::KernSource::Legacy && kernOnly->hasLegacy(), "the kern table alone");
                      checks.expect(kernOnly->adjustment(gpos::Script::Latin, 4, 5).value == -45 && kernOnly->legacy(2, 3).value == -100, "its pairs");
                      checks.expect(both->source() == gpos::KernSource::Gpos && both->hasLegacy(), "GPOS wins when both exist");
                      checks.expect(both->adjustment(gpos::Script::Latin, 2, 3).value == -100, "and the pair is its");
                      checks.expect(both->legacy(2, 3).value == -100 && both->legacy(4, 5).value == -45 && both->gpos(gpos::Script::Latin, 4, 5).value == 0,
                                    "the legacy table stays readable, which is how a disagreement over (T, o) shows");
                      const auto none = gpos::Kerning::parse(asBytes(kernFont({}, {})), why);
                      checks.expect(none.has_value() && none->source() == gpos::KernSource::None, "a font with neither kerns nothing");
                      // A kern table whose subtable is vertical is not read; a minimum or cross-stream one, a format other than 0 and
                      // an Apple version are refused rather than read as format 0.
                      const auto vertical = gpos::Kerning::parse(asBytes(kernFont({}, {}, legacyKern({{2, 3, -9}}, 0x0000))), why);
                      checks.expect(vertical.has_value() && vertical->source() == gpos::KernSource::None, "a vertical subtable is not horizontal kerning");
                      for (const std::uint16_t bits : {0x0003, 0x0005, 0x0101}) {
                          checks.expect(!gpos::Kerning::parse(asBytes(kernFont({}, {}, legacyKern({{2, 3, -9}}, bits))), why).has_value(),
                                        std::format("coverage {:#06x} is refused", bits));
                      }
                      checks.expect(!gpos::Kerning::parse(asBytes(kernFont({}, {}, legacyKern({{2, 3, -9}}, 0x0001, 1))), why).has_value(), "version 1 is refused");
                      // An overriding subtable replaces what came before it instead of adding to it.
                      const Bytes twice    = legacyKernTables({{0x0001, {{2, 3, -10}}}, {0x0009, {{2, 3, -4}}}});
                      const Bytes together = legacyKernTables({{0x0001, {{2, 3, -10}}}, {0x0001, {{2, 3, -4}}}});
                      const auto  summed   = gpos::Kerning::parse(asBytes(kernFont({}, {}, together)), why);
                      checks.expect(summed.has_value() && summed->legacy(2, 3).value == -14, "two horizontal subtables add: " + why);
                      const auto replaced = gpos::Kerning::parse(asBytes(kernFont({}, {}, twice)), why);
                      checks.expect(replaced.has_value() && replaced->legacy(2, 3).value == -4, "an override replaces: " + why);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kernEndpoints{
    "A kern lookup that skips either glyph of the pair by class, flag or set never applies, and a font with no GDEF to class them is refused", "evidence-unit", [] {
        return speclab::Test("gpos-kern-endpoints")
            .Given("a pair A V kerned by -100 under lookups with each skipping flag, and GDEF classes for the endpoints", [] {})
            .When("an endpoint of the pair is of the class the flag skips", [] {})
            .Then("the lookup does not kern the pair, and one that skips neither does",
                  [] {
                      mdux::spec::Checks checks;
                      const Bytes        f1 = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      // Glyph 2 (A) and 3 (V) take the classes given; glyph 7 is a mark in attachment class 1 and set 0.
                      const auto kerned = [&](std::uint16_t flags, std::uint16_t classA, std::uint16_t classV, std::uint16_t markSet = 0) {
                          std::string why;
                          const auto  kerning = gpos::Kerning::parse(
                              asBytes(kernFont({{2, {f1}, flags, markSet}}, oneScript("latn", {0}), std::nullopt,
                                               gdefTable({{2, classA}, {3, classV}, {7, 3}, {8, 3}}, {{2, 1}, {3, 2}, {7, 1}, {8, 2}}, {{7}, {2, 3}}))),
                              why);
                          Assertions::require(kerning.has_value(), "parses: {}", why);
                          return kerning->gpos(gpos::Script::Latin, 2, 3).value == -100;
                      };
                      // 1 base, 2 ligature, 3 mark; each flag skips one class, at either endpoint.
                      for (const auto& [flag, skipped, name] : {std::tuple{0x0002, 1, "IgnoreBaseGlyphs"}, std::tuple{0x0004, 2, "IgnoreLigatures"},
                                                                std::tuple{0x0008, 3, "IgnoreMarks"}}) {
                          const std::uint16_t other = skipped == 1 ? 2 : 1;
                          checks.expect(kerned(static_cast<std::uint16_t>(flag), static_cast<std::uint16_t>(other), static_cast<std::uint16_t>(other)),
                                        std::string{name} + ": neither endpoint of the skipped class kerns");
                          checks.expect(!kerned(static_cast<std::uint16_t>(flag), static_cast<std::uint16_t>(skipped), static_cast<std::uint16_t>(other)),
                                        std::string{name} + ": a skipped first glyph is not kerned");
                          checks.expect(!kerned(static_cast<std::uint16_t>(flag), static_cast<std::uint16_t>(other), static_cast<std::uint16_t>(skipped)),
                                        std::string{name} + ": a skipped second glyph is not kerned");
                      }
                      checks.expect(kerned(0, 3, 3), "no flag: marks kern");
                      // A mark filtering set holds glyphs 2 and 3 in set 1 and glyph 7 in set 0; a glyph of class mark outside it is skipped.
                      checks.expect(kerned(0x0010, 3, 3, 1), "a set that holds both mark endpoints kerns");
                      checks.expect(!kerned(0x0010, 3, 3, 0), "a set that holds neither mark endpoint does not");
                      checks.expect(kerned(0x0010, 1, 1, 0), "a filtering set skips marks only: base endpoints kern");
                      // An attachment class: glyph 2 is in class 1 and glyph 3 in class 2.
                      checks.expect(!kerned(0x0100, 3, 3), "an attachment class holding only the first mark");
                      checks.expect(!kerned(0x0200, 3, 3), "an attachment class holding only the second mark");
                      checks.expect(kerned(0x0100, 1, 1), "an attachment class filters marks only: base endpoints kern");
                      // Without GDEF nothing can be classed, so a lookup that needs the classes refuses the font.
                      for (const std::uint16_t flags : {0x0002, 0x0004, 0x0008, 0x0010, 0x0100}) {
                          std::string why;
                          const auto  kerning = gpos::Kerning::parse(asBytes(kernFont({{2, {f1}, flags, 0}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}})), why);
                          checks.expect(!kerning.has_value() && why.find("no GDEF") != std::string::npos, std::format("flags {:#06x} without GDEF are refused ({})", flags, why));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kernCrossing{
    "A mark between two kerned letters is crossed only by lookups that skip it", "evidence-unit", [] {
        return speclab::Test("gpos-kern-crossing")
            .Given("kern lookups with and without IgnoreMarks, and a legacy table", [] {})
            .When("a mark separates a pair", [] {})
            .Then("it is crossed, blocked or undecided",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const Bytes        f1 = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      const std::array<std::uint16_t, 1> mark{7};
                      const auto         crossing = [&](std::vector<Lookup> lookups, std::optional<Bytes> kern = std::nullopt) {
                          // A GDEF with one mark set, which holds nothing: the mark is in no set.
                          const auto kerning = gpos::Kerning::parse(
                              asBytes(kernFont(std::move(lookups), oneScript("latn", {0}), std::move(kern), gdefTable({{1, 1}, {2, 1}, {3, 1}, {7, 3}}, {}, {{9}}))), why);
                          Assertions::require(kerning.has_value(), "parses: {}", why);
                          return kerning->crossing(gpos::Script::Latin, 2, 3, mark);
                      };
                      using Crossing = gpos::Kerning::Crossing;
                      checks.expect(crossing({{2, {f1}, 0x0008}, {2, {f1}, 0x0008}}) == Crossing::Passes, "every lookup ignores marks");
                      checks.expect(crossing({{2, {f1}, 0x0000}, {2, {f1}, 0x0000}}) == Crossing::Blocked, "no lookup does");
                      checks.expect(crossing({{2, {f1}, 0x0008}, {2, {f1}, 0x0000}}) == Crossing::Mixed, "one does and one does not");
                      // A filtering set names the marks the lookup considers; every other mark is skipped, which is passed over.
                      checks.expect(crossing({{2, {f1}, 0x0010, 0}, {2, {f1}, 0x0010, 0}}) == Crossing::Passes, "a filtering set that does not hold the mark passes over it");
                      checks.expect(crossing({{2, {f1}, 0x0010, 0}, {2, {f1}, 0x0000}}) == Crossing::Mixed, "a set that skips it and a lookup that does not");
                      checks.expect(crossing({}, legacyKern({{2, 3, -100}})) == Crossing::Blocked, "the legacy table has no flags: blocked");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kernRefusals{
    "A kern feature the baker cannot read whole is refused, and so are a table past its bound and languages that kern differently", "evidence-unit", [] {
        return speclab::Test("gpos-kern-refusals")
            .Given("kern features of every lookup shape the baker does not list, and malformed tables", [] {})
            .When("they are parsed", [] {})
            .Then("each is refused with a reason, and nothing is read in part",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const Bytes        f1 = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      const auto         refused = [&](std::string_view what, const Bytes& font, std::string_view needle = {}) {
                          why.clear();
                          const auto got = gpos::Kerning::parse(asBytes(font), why);
                          checks.expect(!got.has_value() && !why.empty() && why.find(needle) != std::string::npos,
                                        std::format("{} is refused ({})", what, got.has_value() ? "it parsed" : why));
                      };
                      // Lookup types: SinglePos (1), ContextPos (7), ChainContextPos (8) and MarkToBase (4) are not kerning this baker reads.
                      for (const std::uint16_t type : {1, 3, 4, 7, 8}) {
                          refused(std::format("lookup type {} under kern", type), kernFont({{type, {Bytes(12, 0)}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}}),
                                  std::format("lookup type {}", type));
                      }
                      // An extension that wraps a lookup type of the same kind.
                      Bytes extension;
                      u16(extension, 1);
                      u16(extension, 8);
                      u32(extension, 8);
                      extension.insert(extension.end(), 12, 0);
                      refused("an extension of type 8", kernFont({{9, {extension}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}}), "lookup type 8");
                      // A PairPos format that is neither 1 nor 2, and a value format with reserved bits.
                      Bytes format3 = f1;
                      format3[1]    = 3;
                      refused("PairPos format 3", kernFont({{2, {format3}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}}));
                      refused("a value format with reserved bits", kernFont({{2, {pairFormat1({{2, {{3, {0x0100, {1}}}}}}, 0x0100)}}}, oneScript("latn", {0}), std::nullopt, {},
                                                                              {{"kern", {0}}}));
                      // A second glyph twice in one pair set is a table whose answer depends on the order it is read in.
                      refused("a duplicate second glyph", kernFont({{2, {pairFormat1({{2, {{3, xAdvance(-1)}, {3, xAdvance(-2)}}}})}}}, oneScript("latn", {0}), std::nullopt, {},
                                                                    {{"kern", {0}}}),
                              "twice");
                      // A class matrix larger than the table that holds it, and one past the entry bound.
                      Bytes matrix = pairFormat2({2}, {{2, 1}}, {{3, 1}}, 2, 2, {xAdvance(0), xAdvance(0), xAdvance(0), xAdvance(-5)});
                      matrix[14] = 0xFF;  // class1Count 0xFF02: far more cells than bytes
                      refused("a matrix past its bytes", kernFont({{2, {matrix}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}}), "matrix");
                      Bytes huge = pairFormat2({2}, {{2, 1}}, {{3, 1}}, 2, 2, {Value{0, {}}, Value{0, {}}, Value{0, {}}, Value{0, {}}}, 0, 0);
                      for (const std::size_t at : {12, 13, 14, 15}) {
                          huge[at] = 0xFF;  // 65535 x 65535 cells of no bytes each: only the bound stops it
                      }
                      refused("a matrix past the entry bound", kernFont({{2, {huge}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}}), "");
                      // Forty pair sets that all point at one array of thirty thousand pairs: the bound counts entries read, not bytes.
                      {
                          Bytes table;
                          u16(table, 1);
                          u16(table, 10 + 2 * 40);  // coverage, after the offsets
                          u16(table, 0x0004);
                          u16(table, 0);
                          u16(table, 40);
                          const std::size_t coverageAt = 10 + 2 * 40;
                          const std::size_t setAt      = coverageAt + 4 + 2 * 40;
                          for (int i = 0; i < 40; ++i) {
                              u16(table, static_cast<std::uint32_t>(setAt));
                          }
                          std::vector<std::uint16_t> covered;
                          for (std::uint16_t g = 1; g <= 40; ++g) {
                              covered.push_back(g);
                          }
                          const Bytes cov = coverage(covered);
                          table.insert(table.end(), cov.begin(), cov.end());
                          u16(table, 30000);
                          for (std::uint16_t second = 0; second < 30000; ++second) {
                              u16(table, second);
                              u16(table, 1);
                          }
                          refused("pair sets sharing a large array", kernFont({{2, {table}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}}), "bound");
                      }
                      // A language system that kerns with other lookups than the script's default: the baked pair would depend on the text's language.
                      refused("languages naming other kern lookups",
                              kernFont({{2, {f1}}, {2, {f1}}}, {{.tag = "latn", .languages = {{.tag = "", .features = {0}}, {.tag = "ROM ", .features = {1}}}}}, std::nullopt, {},
                                       {{"kern", {0}}, {"kern", {1}}}),
                              "language system");
                      // A feature that names a lookup the font does not have.
                      refused("a lookup index past the list", kernFont({{2, {f1}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {5}}}), "lookup the font does not hold");
                      // A version other than 1.0 and a truncated table.
                      refused("a GPOS version 2", sfnt({{"GPOS", gposTable(oneScript("latn", {0}), {{"kern", {0}}}, {{2, {f1}}}, 0x00020000)}}), "version");
                      Bytes cut = kernFont({{2, {f1}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}});
                      const Bytes whole = cut;
                      checks.expect(gpos::Kerning::parse(asBytes(whole), why).has_value(), "the whole font reads: " + why);
                      std::size_t cutRefused = 0;
                      for (std::size_t length = 12 + 16; length + 1 < whole.size(); length += 3) {
                          Bytes truncated(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
                          cutRefused += gpos::Kerning::parse(asBytes(truncated), why).has_value() ? 0 : 1;
                      }
                      checks.expect(cutRefused > 10, std::format("{} truncations are refused, none read in part", cutRefused));
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Cursive attachment
// ---------------------------------------------------------------------------

/// CursivePos format 1: for each glyph an optional entry and exit anchor.
struct CursiveGlyphAnchors {
    std::uint16_t                         glyph;
    std::optional<std::pair<int, int>>    entry;
    std::optional<std::pair<int, int>>    exit;
};

[[nodiscard]] Bytes cursivePos(std::vector<CursiveGlyphAnchors> glyphs) {
    std::ranges::sort(glyphs, {}, &CursiveGlyphAnchors::glyph);
    std::vector<std::uint16_t> covered;
    for (const auto& glyph : glyphs) {
        covered.push_back(glyph.glyph);
    }
    Node node;
    node.word(1);
    node.child(coverage(covered));
    node.word(static_cast<std::uint32_t>(glyphs.size()));
    for (const auto& glyph : glyphs) {
        for (const auto& at : {glyph.entry, glyph.exit}) {
            if (at.has_value()) {
                node.child(anchor(at->first, at->second));
            } else {
                node.none();
            }
        }
    }
    return node.build();
}

// Glyphs of the Arabic fixture: 10 beh-initial, 11 beh-medial, 12 beh-final, 13 alef (no entry), 20 a mark.
[[nodiscard]] Bytes cursiveFont(std::vector<Lookup> lookups, const std::string& script = "arab", const Bytes& gdef = gdefTable({{10, 1}, {11, 1}, {12, 1}, {13, 1}, {20, 3}})) {
    std::vector<std::uint16_t> all;
    for (std::size_t i = 0; i < lookups.size(); ++i) {
        all.push_back(static_cast<std::uint16_t>(i));
    }
    std::vector<std::pair<std::string, Bytes>> tables{{"GPOS", gposTable(oneScript(script, {0}), {{"curs", all}}, std::move(lookups))}};
    if (!gdef.empty()) {
        tables.emplace_back("GDEF", gdef);
    }
    return sfnt(std::move(tables));
}

[[nodiscard]] std::optional<gpos::Cursive> cursive(const Bytes& font, std::string& why, std::string_view script = "arab") {
    const auto definitions = layout::Gdef::parse(asBytes(font), why);
    if (!definitions.has_value()) {
        return std::nullopt;
    }
    return gpos::Cursive::parse(asBytes(font), *definitions, script, why);
}

const mdux::spec::Register cursiveChains{
    "CursivePos chains joined glyphs on the baseline in integer font units, left to right and right to left", "evidence-unit", [] {
        return speclab::Test("gpos-cursive-chain")
            .Given("an Arabic fixture whose letters carry entry and exit anchors, baked here only (the repertoire still refuses Arabic)", [] {})
            .When("a word of four glyphs is attached in each direction and with each lookup flag", [] {})
            .Then("advances, offsets and heights are the arithmetic of the anchors",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      // beh-initial exits at (100, 30); beh-medial enters at (0, 10) and exits at (120, 50); beh-final enters at (0, 20).
                      const Bytes subtable = cursivePos({{10, std::nullopt, {{100, 30}}}, {11, {{0, 10}}, {{120, 50}}}, {12, {{0, 20}}, std::nullopt}, {13, std::nullopt, std::nullopt}});
                      const std::array<gpos::CursiveGlyph, 4> word{{{10, 300}, {11, 280}, {12, 260}, {13, 200}}};
                      const auto font = cursiveFont({{3, {subtable}}});
                      const auto attach = cursive(font, why);
                      Assertions::require(attach.has_value(), "parses: {}", why);
                      const auto ltr = attach->attach(word, false, why);
                      Assertions::require(ltr.has_value(), "attaches left to right: {}", why);
                      // Left to right: glyph 0's advance becomes its exit x; glyph 1 slides back by its entry x (0), so its offset is 0 and its
                      // advance 280; glyph 1's exit x then sets its advance to 120, and glyph 2 slides by 0.
                      checks.expect((*ltr)[0].advance == 100 && (*ltr)[1].advance == 120 && (*ltr)[2].advance == 260 && (*ltr)[3].advance == 200, "advances, left to right");
                      // Heights: each joined glyph sits (exit y - entry y) above the one before it, summed along the chain.
                      checks.expect((*ltr)[0].yOffset == 0 && (*ltr)[1].yOffset == 20 && (*ltr)[2].yOffset == 20 + (50 - 20), "heights accumulate: 0, 20, 50");
                      checks.expect((*ltr)[3].yOffset == 0 && (*ltr)[3].xOffset == 0, "a glyph with no entry anchor is not joined");
                      const auto rtl = attach->attach(word, true, why);
                      Assertions::require(rtl.has_value(), "attaches right to left: {}", why);
                      // Right to left, the earlier glyph is on the right: the join moves its advance and offset back by its exit x (100 and
                      // 120), and the later glyph's advance becomes its entry x (0). The middle glyph is both: set to 0 by the first join,
                      // then moved back by 120 by the second.
                      checks.expect((*rtl)[0].advance == 300 - 100 && (*rtl)[0].xOffset == -100, "the earlier glyph slides left by its exit x");
                      checks.expect((*rtl)[1].advance == -120 && (*rtl)[1].xOffset == -120, "the middle glyph is set by one join and moved by the next");
                      checks.expect((*rtl)[2].advance == 0 && (*rtl)[2].xOffset == 0, "the last joined glyph's advance is its entry x");
                      checks.expect((*rtl)[2].yOffset == 50 && (*rtl)[1].yOffset == 20, "the heights do not depend on the direction without the flag");
                      // The RightToLeft lookup flag makes the earlier glyph hang on the later one: the last glyph of the chain is the root.
                      const auto flagged = cursive(cursiveFont({{3, {subtable}, 0x0001}}), why);
                      Assertions::require(flagged.has_value(), "parses with the flag: {}", why);
                      const auto hung = flagged->attach(word, true, why);
                      Assertions::require(hung.has_value(), "attaches: {}", why);
                      // Glyph 0 sits (entry y 10 - exit y 30) = -20 below glyph 1, which sits (20 - 50) = -30 below glyph 2, the root.
                      checks.expect((*hung)[2].yOffset == 0 && (*hung)[1].yOffset == -30 && (*hung)[0].yOffset == -50, "with the flag the last glyph keeps the baseline: 0, -30, -50");
                      // A mark between two letters is skipped by IgnoreMarks, so the letters still join; without it the mark breaks the chain.
                      const std::array<gpos::CursiveGlyph, 3> marked{{{10, 300}, {20, 0}, {12, 260}}};
                      const auto skipping = cursive(cursiveFont({{3, {subtable}, 0x0008}}), why);
                      const auto stopping = cursive(cursiveFont({{3, {subtable}, 0x0000}}), why);
                      Assertions::require(skipping.has_value() && stopping.has_value(), "both parse: {}", why);
                      const auto joined = skipping->attach(marked, false, why);
                      const auto broken = stopping->attach(marked, false, why);
                      checks.expect(joined.has_value() && (*joined)[0].advance == 100 && (*joined)[2].yOffset == 30 - 20, "IgnoreMarks joins across the mark");
                      checks.expect(broken.has_value() && (*broken)[0].advance == 300 && (*broken)[2].yOffset == 0, "without it the mark stops the chain");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register cursiveBounds{
    "Cursive attachment refuses a run past its bound, a chain that loops, a lookup it does not read and malformed anchors", "evidence-unit", [] {
        return speclab::Test("gpos-cursive-bounds")
            .Given("runs and tables built to overflow, loop or lie", [] {})
            .When("they are parsed and attached", [] {})
            .Then("each is refused and no offset is returned in part",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      // Two lookups chain in opposite directions over the same two glyphs: each hangs on the other.
                      const Bytes up   = cursivePos({{10, std::nullopt, {{100, 30}}}, {11, {{0, 10}}, std::nullopt}});
                      const auto  loop = cursive(cursiveFont({{3, {up}, 0x0000}, {3, {up}, 0x0001}}), why);
                      Assertions::require(loop.has_value(), "parses: {}", why);
                      const std::array<gpos::CursiveGlyph, 2> pair{{{10, 300}, {11, 280}}};
                      checks.expect(!loop->attach(pair, false, why).has_value() && why.find("loop") != std::string::npos, "a chain that loops is refused: " + why);
                      // A run past the bound is refused before any arithmetic.
                      std::vector<gpos::CursiveGlyph> tooMany(gpos::Cursive::maxGlyphs + 1, {10, 1});
                      checks.expect(!loop->attach(tooMany, false, why).has_value(), "a run past maxGlyphs is refused");
                      // The longest run in bounds, with the largest anchors, stays inside the offsets the baker bounds.
                      const Bytes steep = cursivePos({{10, {{0, -32768}}, {{0, 32767}}}});
                      const auto  deep  = cursive(cursiveFont({{3, {steep}}}), why);
                      Assertions::require(deep.has_value(), "parses: {}", why);
                      std::vector<gpos::CursiveGlyph> longest(gpos::Cursive::maxGlyphs, {10, 1});
                      const auto                      placed = deep->attach(longest, false, why);
                      checks.expect(placed.has_value() && placed->back().yOffset == static_cast<std::int64_t>(65535) * (gpos::Cursive::maxGlyphs - 1),
                                    "the cumulative height is exact in 64 bits and inside the bound");
                      // A lookup type the curs feature does not list stays refused.
                      checks.expect(!cursive(cursiveFont({{2, {Bytes(12, 0)}}}), why).has_value() && why.find("lookup type 2") != std::string::npos, "PairPos under curs");
                      // A coverage and a record count that disagree, a bad anchor format and a script the font lacks.
                      Bytes mismatch = up;
                      mismatch[5]    = 3;
                      checks.expect(!cursive(cursiveFont({{3, {mismatch}}}), why).has_value(), "records and coverage differ in number");
                      Bytes badAnchor = up;
                      // The first anchor's own format word is the first u16 of the anchor table: break the one the exit of glyph 10 points at.
                      const std::size_t exitAt = static_cast<std::size_t>(badAnchor[6 + 4 * 0 + 2]) * 256 + badAnchor[6 + 4 * 0 + 3];
                      badAnchor[exitAt + 1]    = 9;
                      checks.expect(!cursive(cursiveFont({{3, {badAnchor}}}), why).has_value(), "an anchor of format 9");
                      const auto other = cursive(cursiveFont({{3, {up}}}, "arab"), why, "latn");
                      checks.expect(other.has_value() && other->attach(pair, false, why).has_value()
                                        && (*other->attach(pair, false, why))[0].advance == 300,
                                    "a script the font does not name attaches nothing");
                      // Truncations are refused, never read in part.
                      const Bytes whole = cursiveFont({{3, {up}}});
                      std::size_t refused = 0;
                      for (std::size_t length = 12 + 16; length + 1 < whole.size(); length += 3) {
                          Bytes truncated(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
                          refused += cursive(truncated, why).has_value() ? 0 : 1;
                      }
                      checks.expect(refused > 8, std::format("{} truncations are refused", refused));
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// End to end: kerning baked into a font package
// ---------------------------------------------------------------------------

constexpr std::uint16_t kernGlyphs = 8;  // 0 .notdef, 1 space, 2 A, 3 V, 4 T, 5 o, 6 a, 7 a mark

/// Eight square glyphs 600 units wide on a 1000-unit em, mapped from `space A V T o a`, with `extra` tables beside them.
[[nodiscard]] Bytes squareFont(std::vector<std::pair<std::string, Bytes>> extra) {
    Bytes square;
    u16(square, 1);
    u16(square, 100);
    u16(square, 0);
    u16(square, 500);
    u16(square, 700);
    u16(square, 3);
    u16(square, 0);
    for (int i = 0; i < 4; ++i) {
        square.push_back(0x01);
    }
    for (const int delta : {100, 400, 0, -400}) {
        u16(square, static_cast<std::uint32_t>(delta));
    }
    for (const int delta : {0, 0, 700, 0}) {
        u16(square, static_cast<std::uint32_t>(delta));
    }
    while (square.size() % 4 != 0) {
        square.push_back(0);
    }
    Bytes glyf;
    Bytes loca;
    for (std::uint16_t glyph = 0; glyph < kernGlyphs; ++glyph) {
        u32(loca, static_cast<std::uint32_t>(glyf.size()));
        if (glyph != 0 && glyph != 1) {
            glyf.insert(glyf.end(), square.begin(), square.end());
        }
    }
    u32(loca, static_cast<std::uint32_t>(glyf.size()));
    Bytes head(54, 0);
    head[12] = 0x5F;
    head[13] = 0x0F;
    head[14] = 0x3C;
    head[15] = 0xF5;
    head[18] = 0x03;
    head[19] = 0xE8;
    head[51] = 1;
    Bytes maxp;
    u32(maxp, 0x00005000);
    u16(maxp, kernGlyphs);
    Bytes hhea(36, 0);
    hhea[4]  = 0x03;
    hhea[5]  = 0x20;
    hhea[6]  = 0xFE;
    hhea[7]  = 0x70;
    hhea[35] = kernGlyphs;
    Bytes hmtx;
    for (std::uint16_t glyph = 0; glyph < kernGlyphs; ++glyph) {
        u16(hmtx, 600);
        u16(hmtx, 100);
    }
    Bytes cmap;
    u16(cmap, 0);
    u16(cmap, 1);
    u16(cmap, 3);
    u16(cmap, 10);
    u32(cmap, 12);
    u16(cmap, 12);
    u16(cmap, 0);
    const std::vector<std::pair<std::uint32_t, std::uint16_t>> mapping{{0x20u, 1}, {0x41u, 2}, {0x56u, 3}, {0x54u, 4}, {0x6Fu, 5}, {0x61u, 6}, {0x304u, 7}};
    u32(cmap, static_cast<std::uint32_t>(16 + mapping.size() * 12));
    u32(cmap, 0);
    u32(cmap, static_cast<std::uint32_t>(mapping.size()));
    for (const auto& [point, glyph] : mapping) {
        u32(cmap, point);
        u32(cmap, point);
        u32(cmap, glyph);
    }
    std::vector<std::pair<std::string, Bytes>> tables{{"cmap", cmap}, {"glyf", glyf}, {"head", head}, {"hhea", hhea}, {"hmtx", hmtx}, {"loca", loca}, {"maxp", maxp}};
    for (auto& table : extra) {
        tables.push_back(std::move(table));
    }
    return sfnt(std::move(tables));
}

[[nodiscard]] Bytes squareKern(const std::vector<Lookup>& lookups, const std::optional<Bytes>& legacy) {
    std::vector<std::pair<std::string, Bytes>> extra;
    if (!lookups.empty()) {
        std::vector<std::uint16_t> all;
        for (std::size_t i = 0; i < lookups.size(); ++i) {
            all.push_back(static_cast<std::uint16_t>(i));
        }
        extra.emplace_back("GPOS", gposTable(oneScript("latn", {0}), {{"kern", all}}, lookups));
        extra.emplace_back("GDEF", gdefTable({{1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}, {7, 3}}));
    }
    if (legacy.has_value()) {
        extra.emplace_back("kern", *legacy);
    }
    return squareFont(std::move(extra));
}

void put(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary | std::ios::trunc} << text;
}

struct Repository {
    std::filesystem::path root;

    Repository() {
        std::random_device seed;
        root = std::filesystem::temp_directory_path() / std::format("mdux-gpos-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(root / "recipes/font");
        const Bytes     avGpos = pairFormat1({{2, {{3, xAdvance(-100)}}}});
        const KernPairs av{{2, 3, -100}};
        const auto      write = [&](std::string_view name, const Bytes& font) {
            put(root / std::format("recipes/font/{}.ttf", name), {reinterpret_cast<const char*>(font.data()), font.size()});
        };
        write("gpos", squareKern({{2, {avGpos}}}, std::nullopt));
        write("legacy", squareKern({}, legacyKern(av)));
        write("agree", squareKern({{2, {avGpos}}}, legacyKern(av)));
        write("differ", squareKern({{2, {avGpos}}}, legacyKern({{2, 3, -90}})));
        write("legacyextra", squareKern({{2, {avGpos}}}, legacyKern({{2, 3, -100}, {4, 5, -45}})));
        write("yadvance", squareKern({{2, {pairFormat1({{2, {{3, {0x000C, {-100, 5}}}}}}, 0x000C)}}}, std::nullopt));
        // One source is sound and the other is not, so a recipe that chooses the sound one must not be blocked by the other.
        // Two kern lookups that cancel on T o, one skipping marks and one not: nothing is baked, and a mark between is undecidable.
        const Bytes toMinus = pairFormat1({{4, {{5, xAdvance(-100)}}}});
        const Bytes toPlus  = pairFormat1({{4, {{5, xAdvance(100)}}}});
        write("cancel", squareKern({{2, {toMinus}, 0x0008}, {2, {toPlus}, 0x0000}}, std::nullopt));
        write("cancelall", squareKern({{2, {toMinus}, 0x0008}, {2, {toPlus}, 0x0008}}, std::nullopt));
        write("badkern", squareKern({{2, {avGpos}}}, Bytes{0x00, 0x05, 0x00, 0x00}));
        write("badgpos", squareKern({{3, {cursivePos({{2, {{0, 0}}, {{600, 0}}}})}}}, legacyKern(av)));
        write("cursivelookup", squareKern({{3, {cursivePos({{2, {{0, 0}}, {{600, 0}}}})}}}, std::nullopt));
        std::filesystem::copy_file(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/noto-sans/NotoSans-Regular.ttf", root / "recipes/font/noto.ttf");
    }
    ~Repository() {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
    Repository(const Repository&)            = delete;
    Repository& operator=(const Repository&) = delete;
};

struct Result {
    std::optional<bake::BakeOutputs> outputs;
    std::string                      code;
    std::string                      message;
};

[[nodiscard]] Result run(const Repository& repository, std::string_view recipePath, std::string_view text) {
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   recipe = bake::parseRecipe(text, recipePath, diagnostics);
    Result                       result;
    if (recipe.has_value()) {
        result.outputs = bake::run(*recipe, recipePath, std::as_bytes(std::span{text.data(), text.size()}), repository.root, diagnostics);
    }
    result.code    = diagnostics.empty() ? "" : diagnostics.front().code;
    result.message = diagnostics.empty() ? "" : diagnostics.front().message;
    return result;
}

[[nodiscard]] std::string fontRecipe(std::string_view source, std::string_view tail = {}) {
    return std::format("[package]\nid = \"f\"\nsource = \"recipes/font/{}.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n"
                       "[locales]\nids = [\"en-US\"]\n[charset]\nnames = [\"space\", \"a\", \"o\", \"t\", \"v\", \"a-upper\"]\n"
                       "firstCodePoints = [32, 97, 111, 84, 86, 65]\nlastCodePoints = [32, 97, 111, 84, 86, 65]\n{}",
                       source, tail);
}

struct KernReport {
    std::string  source;
    std::int64_t pairs{-1};
    std::string  legacy;
    std::string  chosen;
    std::int64_t compared{-1};
};

[[nodiscard]] KernReport kernReport(const bake::BakeOutputs& outputs) {
    const auto report = json::parse(outputs.reportJson);
    Assertions::require(report.has_value(), "the report is JSON");
    const auto options = report->require("options");
    Assertions::require(options.has_value(), "the report has options");
    KernReport result;
    if (const auto chosen = (*options)->require("kerningSource"); chosen.has_value()) {
        result.chosen = std::string{(*chosen)->asString().value_or("")};
    }
    const auto kerning = (*options)->require("kerning");
    Assertions::require(kerning.has_value(), "the report states its kerning");
    result.source = std::string{(*(*kerning)->require("source"))->asString().value_or("")};
    result.pairs  = (*(*kerning)->require("pairs"))->asInt().value_or(-1);
    result.legacy = std::string{(*(*kerning)->require("legacyKern"))->asString().value_or("")};
    if (const auto compared = (*kerning)->require("legacyPairsCompared"); compared.has_value()) {
        result.compared = (*compared)->asInt().value_or(-1);
    }
    return result;
}

[[nodiscard]] std::vector<std::tuple<char32_t, char32_t, int>> bakedPairs(const bake::BakeOutputs& outputs) {
    const auto package = mdux::font::FontPackage::parse(outputs.packageJson);
    Assertions::require(package.has_value(), "the package parses");
    std::vector<std::tuple<char32_t, char32_t, int>> pairs;
    for (const auto& pair : package->kerning) {
        pairs.emplace_back(pair.left, pair.right, pair.adjustment);
    }
    return pairs;
}

using Pairs = std::vector<std::tuple<char32_t, char32_t, int>>;

const mdux::spec::Register kerningBake{
    "A font package bakes the kerning of the source its font gives, states it in the report, and refuses what it cannot reduce to a pair", "evidence-unit", [] {
        return speclab::Test("textbake-kerning")
            .Given("built fonts with GPOS kerning, a kern table, both agreeing, both disagreeing and a record no pair can hold", [] {})
            .When("each is baked as a font package", [] {})
            .Then("the pairs, the report and the refusals are the ones ADR-086 decides",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const Pairs        av{{U'A', U'V', -100}};
                      const auto         baked = [&](std::string_view font, std::string_view tail = {}) { return run(repository, "recipes/font/f.toml", fontRecipe(font, tail)); };

                      const Result gposOnly = baked("gpos");
                      Assertions::require(gposOnly.outputs.has_value(), "GPOS alone bakes: {} {}", gposOnly.code, gposOnly.message);
                      checks.expect(bakedPairs(*gposOnly.outputs) == av, "GPOS alone: the one pair, -100 font units");
                      const KernReport one = kernReport(*gposOnly.outputs);
                      checks.expect(one.source == "GPOS" && one.pairs == 1 && one.legacy == "absent", "the report names GPOS and no kern table");

                      const Result legacyOnly = baked("legacy");
                      Assertions::require(legacyOnly.outputs.has_value(), "a kern table alone bakes: {} {}", legacyOnly.code, legacyOnly.message);
                      checks.expect(bakedPairs(*legacyOnly.outputs) == av && kernReport(*legacyOnly.outputs).source == "kern"
                                        && kernReport(*legacyOnly.outputs).legacy == "source",
                                    "the legacy table is the source when GPOS has no kern feature");

                      const Result agree = baked("agree");
                      Assertions::require(agree.outputs.has_value(), "agreeing sources bake: {} {}", agree.code, agree.message);
                      const KernReport together = kernReport(*agree.outputs);
                      checks.expect(bakedPairs(*agree.outputs) == av && together.source == "GPOS" && together.legacy == "agrees" && together.compared == 36,
                                    std::format("both sources agree on all 36 pairs of the six glyphs ({} compared)", together.compared));

                      // Disagreement is a decision, not a read order.
                      for (const char* font : {"differ", "legacyextra"}) {
                          const Result refused = baked(font);
                          checks.expect(!refused.outputs.has_value() && refused.code == "TXT056", std::format("{}: the two sources disagree ({})", font, refused.code));
                      }
                      const Result differ = baked("differ");
                      checks.expect(differ.message.find("U+0041 U+0056") != std::string::npos && differ.message.find("-100") != std::string::npos
                                        && differ.message.find("-90") != std::string::npos,
                                    "the refusal names the pair and both numbers: " + differ.message);
                      // The author's choice resolves it, and the report records the choice and what was left out.
                      const Result chooseGpos = baked("differ", "[kerning]\nsource = \"gpos\"\n");
                      Assertions::require(chooseGpos.outputs.has_value(), "choosing GPOS bakes: {} {}", chooseGpos.code, chooseGpos.message);
                      checks.expect(bakedPairs(*chooseGpos.outputs) == av && kernReport(*chooseGpos.outputs).chosen == "gpos"
                                        && kernReport(*chooseGpos.outputs).legacy == "ignored",
                                    "choosing GPOS: -100, and the kern table is stated as ignored");
                      const Result chooseKern = baked("differ", "[kerning]\nsource = \"kern\"\n");
                      Assertions::require(chooseKern.outputs.has_value(), "choosing kern bakes: {} {}", chooseKern.code, chooseKern.message);
                      checks.expect(bakedPairs(*chooseKern.outputs) == Pairs{{U'A', U'V', -90}} && kernReport(*chooseKern.outputs).source == "kern",
                                    "choosing kern: -90");
                      const Result none = baked("differ", "[kerning]\nsource = \"none\"\n");
                      Assertions::require(none.outputs.has_value(), "choosing none bakes: {} {}", none.code, none.message);
                      checks.expect(bakedPairs(*none.outputs).empty() && kernReport(*none.outputs).source == "none" && kernReport(*none.outputs).legacy == "unread",
                                    "choosing none: no pairs, and the report says so");

                      // A recipe that chose a source never consults the other: its malformation is not this bake's concern.
                      checks.expect(baked("badkern").code == "TXT055", "an unchosen malformed kern table still stops an automatic choice: " + baked("badkern").code);
                      const Result goodGpos = baked("badkern", "[kerning]\nsource = \"gpos\"\n");
                      Assertions::require(goodGpos.outputs.has_value(), "choosing GPOS bakes beside a malformed kern table: {} {}", goodGpos.code, goodGpos.message);
                      checks.expect(bakedPairs(*goodGpos.outputs) == av && kernReport(*goodGpos.outputs).source == "GPOS" && kernReport(*goodGpos.outputs).legacy == "ignored",
                                    "GPOS chosen: its pair, and the unread table stated as ignored");
                      checks.expect(baked("badgpos").code == "TXT055", "an unchosen unreadable GPOS kern feature still stops an automatic choice: " + baked("badgpos").code);
                      const Result goodKern = baked("badgpos", "[kerning]\nsource = \"kern\"\n");
                      Assertions::require(goodKern.outputs.has_value(), "choosing kern bakes beside an unreadable GPOS feature: {} {}", goodKern.code, goodKern.message);
                      checks.expect(bakedPairs(*goodKern.outputs) == av && kernReport(*goodKern.outputs).source == "kern", "kern chosen: its pair");
                      // A record that moves more than the first glyph's advance is not a pair adjustment.
                      const Result moved = baked("yadvance");
                      checks.expect(!moved.outputs.has_value() && moved.code == "TXT055" && moved.message.find("U+0041 U+0056") != std::string::npos,
                                    "a vertical move is refused, naming the pair: " + moved.code + " " + moved.message);
                      checks.expect(baked("yadvance", "[kerning]\nsource = \"none\"\n").outputs.has_value(), "unless the recipe says no kerning");
                      // A lookup type the kern feature does not list: the font cannot be read as pairs.
                      const Result notListed = baked("cursivelookup");
                      checks.expect(!notListed.outputs.has_value() && notListed.code == "TXT055" && notListed.message.find("lookup type 3") != std::string::npos,
                                    "an unlisted lookup type under kern stays refused: " + notListed.code + " " + notListed.message);
                      const Result noto = baked("noto");
                      checks.expect(!noto.outputs.has_value() && noto.code == "TXT055", "Noto Sans kerns with contextual lookups and is refused as a source: " + noto.code);
                      checks.expect(baked("noto", "[kerning]\nsource = \"none\"\n").outputs.has_value(), "Noto Sans bakes when the recipe bakes no kerning");
                      // A source the font lacks, and a source the recipe does not know.
                      checks.expect(baked("legacy", "[kerning]\nsource = \"gpos\"\n").code == "TXT055", "GPOS asked of a font with none");
                      checks.expect(baked("gpos", "[kerning]\nsource = \"kern\"\n").code == "TXT055", "kern asked of a font with none");
                      checks.expect(baked("gpos", "[kerning]\nsource = \"both\"\n").code == "TXT055", "an unknown source");
                      checks.expect(baked("gpos", "[kerning]\n").code == "TXT055", "a [kerning] table without a source");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kerningCancelled{
    "A package whose kerning cancels to nothing still loads its source, so a mark between the pair is judged per lookup", "evidence-unit", [] {
        return speclab::Test("textbake-kerning-cancelled")
            .Given("a font whose two kern lookups cancel on T o, one of them skipping marks, so the baked pair array is empty", [] {})
            .When("a string puts a combining mark between T and o, and a string does not", [] {})
            .Then("the first is refused as undecidable (TXT057) and the second bakes",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  marks = "[marks]\nnames = [\"macron\"]\nfirstCodePoints = [772]\nlastCodePoints = [772]\n";
                      const auto         line  = [&](std::string_view font, std::string_view value) {
                          const Result baked = run(repository, "recipes/font/f.toml", fontRecipe(font, marks));
                          Assertions::require(baked.outputs.has_value(), "the font bakes: {} {}", baked.code, baked.message);
                          const KernReport report = kernReport(*baked.outputs);
                          Assertions::require(report.source == "GPOS" && report.pairs == 0, "nothing is baked from a source that exists ({} {})", report.source, report.pairs);
                          std::vector<cli::Diagnostic> diagnostics;
                          Assertions::require(bake::write(*baked.outputs, repository.root / "generated/font/f", diagnostics), "the font is written");
                          const std::string text = std::format("[package]\nid = \"t\"\natlas = \"f\"\nlocale = \"en-US\"\nfont = \"generated/font/f/package.json\"\n"
                                                               "sidecar = \"runs.bin\"\n[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n",
                                                               value);
                          return run(repository, "recipes/text/t.toml", text);
                      };
                      const Result across = line("cancel", "T\\u0304o");
                      checks.expect(!across.outputs.has_value() && across.code == "TXT057", "a mark only one of the cancelling lookups skips: " + across.code + " " + across.message);
                      checks.expect(line("cancel", "To").outputs.has_value(), "without the mark the pair bakes");
                      const Result agreed = line("cancelall", "T\\u0304o");
                      checks.expect(agreed.code != "TXT057", "when both lookups skip the mark the pair is decidable: " + agreed.code);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kerningText{
    "A text bake moves the pen by the font package's kerning, in the order the line is drawn", "evidence-unit", [] {
        return speclab::Test("textbake-kerning-text")
            .Given("a font package that kerns A V by -100 of 1000 units, and one that bakes no kerning", [] {})
            .When("the same text is baked against each", [] {})
            .Then("the second letter is where the arithmetic puts it",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const auto         place = [&](std::string_view font, std::string_view tail, std::string_view value) {
                          const Result baked = run(repository, "recipes/font/f.toml", fontRecipe(font, tail));
                          Assertions::require(baked.outputs.has_value(), "the font bakes: {} {}", baked.code, baked.message);
                          std::vector<cli::Diagnostic> diagnostics;
                          Assertions::require(bake::write(*baked.outputs, repository.root / "generated/font/f", diagnostics), "the font is written");
                          const std::string text = std::format("[package]\nid = \"t\"\natlas = \"f\"\nlocale = \"en-US\"\nfont = \"generated/font/f/package.json\"\n"
                                                               "sidecar = \"runs.bin\"\n[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n",
                                                               value);
                          const Result line = run(repository, "recipes/text/t.toml", text);
                          Assertions::require(line.outputs.has_value(), "the text bakes: {} {}", line.code, line.message);
                          std::vector<std::int16_t> xs;
                          for (std::size_t at = 0; at + 6 <= line.outputs->sidecar.size(); at += 6) {
                              xs.push_back(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(std::to_integer<unsigned>(line.outputs->sidecar[at + 2])
                                                                                                  | (std::to_integer<unsigned>(line.outputs->sidecar[at + 3]) << 8))));
                          }
                          return xs;
                      };
                      // 600 units advance at 16 px on 1000 per em is 9.6 px; with -100 it is 8.0, and the pen rounds to the nearest pixel.
                      checks.expect(place("gpos", "", "AV") == std::vector<std::int16_t>{0, 8}, "A V kerned: the V starts at 500 units, 8 px");
                      checks.expect(place("gpos", "[kerning]\nsource = \"none\"\n", "AV") == std::vector<std::int16_t>{0, 10}, "unkerned: 600 units, 10 px");
                      checks.expect(place("gpos", "", "VA") == std::vector<std::int16_t>{0, 10}, "V A is a different pair, which the font does not kern");
                      checks.expect(place("gpos", "", "AVA") == std::vector<std::int16_t>{0, 8, 18}, "the next pair starts from the kerned pen");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// The committed packages
// ---------------------------------------------------------------------------

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

const mdux::spec::Register committedKerning{
    "Every committed font package holds exactly the pairs its font's kern table gives among the letters it draws", "evidence-unit", [] {
        return speclab::Test("text-kerning-committed")
            .Given("each committed font package, its report and the font file the report names", [] {})
            .When("the package's pairs are held to the font's own kern table and GPOS", [] {})
            .Then("no pair is missing, none is invented and each value is the font's",
                  [] {
                      mdux::spec::Checks checks;
                      const std::filesystem::path repo{MDUX_REPO_ROOT};
                      std::size_t                 packages = 0;
                      std::size_t                 pairsSeen = 0;
                      for (const auto& entry : std::filesystem::directory_iterator{repo / "generated/font"}) {
                          const std::string id = entry.path().filename().string();
                          const auto        package = mdux::font::FontPackage::parse(slurp(entry.path() / "package.json"));
                          const auto        report  = json::parse(slurp(entry.path() / "report.json"));
                          Assertions::require(package.has_value() && report.has_value(), "{} reads", id);
                          // A package that declares `[kerning] source = "none"` holds no pair by decision (ADR-088), and says so.
                          if (const auto chosen = (*report->require("options"))->find("kerningSource");
                              chosen != nullptr && chosen->asString().value_or("") == "none") {
                              checks.expect(package->kerning.empty(), id + ": a package that kerns nothing holds no pair");
                              continue;
                          }
                          const auto inputs = (*report->require("inputs"))->elements();
                          const std::string  fontFile = slurp(repo / std::string{(*inputs.front().require("path"))->asString().value_or("")});
                          const auto         bytes    = std::as_bytes(std::span{fontFile.data(), fontFile.size()});
                          std::string        why;
                          const auto         kerning  = gpos::Kerning::parse(bytes, why);
                          Assertions::require(kerning.has_value(), "{}: the font's kerning reads: {}", id, why);
                          checks.expect(kerning->source() == gpos::KernSource::Gpos && kerning->hasLegacy(), id + ": the committed fonts carry both sources");
                          // The letters the package draws from its source face, in the scripts the baker kerns.
                          const auto script = [](char32_t point) -> int {
                              if (point >= 0x0370 && point <= 0x03FF) {
                                  return 1;
                              }
                              if (point >= 0x0400 && point <= 0x052F) {
                                  return 2;
                              }
                              const bool latin = (point >= U'A' && point <= U'Z') || (point >= U'a' && point <= U'z')
                                                 || (point >= 0x00C0 && point <= 0x024F && point != 0x00D7 && point != 0x00F7) || (point >= 0x1E00 && point <= 0x1EFF);
                              return latin ? 0 : -1;  // -1: common
                          };
                          const auto repertoire = [](char32_t point) {
                              return (point >= 0x20 && point <= 0x7E) || (point >= 0xA0 && point <= 0xFF && point != 0xAD) || (point >= 0x100 && point <= 0x24F)
                                     || (point >= 0x1E00 && point <= 0x1EFF) || (point >= 0x370 && point <= 0x3FF) || (point >= 0x400 && point <= 0x4FF && !(point >= 0x483 && point <= 0x489));
                          };
                          std::vector<const mdux::font::GlyphRecord*> drawn;
                          for (const auto& glyph : package->glyphs) {
                              if (!glyph.shaped && repertoire(glyph.codePoint)) {
                                  drawn.push_back(&glyph);  // U+0500 and above come from a fallback face, whose glyph numbers mean nothing here
                              }
                          }
                          std::map<std::pair<char32_t, char32_t>, int> baked;
                          for (const auto& pair : package->kerning) {
                              baked[{pair.left, pair.right}] = pair.adjustment;
                          }
                          std::size_t held = 0;
                          for (const auto* left : drawn) {
                              for (const auto* right : drawn) {
                                  const int a = script(left->codePoint);
                                  const int b = script(right->codePoint);
                                  if (a >= 0 && b >= 0 && a != b) {
                                      checks.expect(!baked.contains({left->codePoint, right->codePoint}), id + ": no pair across two scripts");
                                      continue;
                                  }
                                  // The legacy table and GPOS agree for the font, so either is the font's value; both are held to the package.
                                  const int legacy = static_cast<int>(kerning->legacy(left->glyphIndex, right->glyphIndex).value);
                                  const int viaGpos = static_cast<int>(kerning->gpos(a >= 0 ? static_cast<gpos::Script>(a) : (b >= 0 ? static_cast<gpos::Script>(b) : gpos::Script::Latin),
                                                                                       left->glyphIndex, right->glyphIndex).value);
                                  const auto found = baked.find({left->codePoint, right->codePoint});
                                  const int  have  = found == baked.end() ? 0 : found->second;
                                  if (have != legacy || have != viaGpos) {
                                      checks.expect(false, std::format("{}: U+{:04X} U+{:04X} baked {}, kern table {}, GPOS {}", id, static_cast<std::uint32_t>(left->codePoint),
                                                                       static_cast<std::uint32_t>(right->codePoint), have, legacy, viaGpos));
                                  }
                                  held += found == baked.end() ? 0 : 1;
                              }
                          }
                          // Every pair in the package is among the ones just held to the font.
                          std::size_t inRepertoire = 0;
                          for (const auto& [pair, value] : baked) {
                              inRepertoire += repertoire(pair.first) && repertoire(pair.second) ? 1 : 0;
                          }
                          checks.expect(held == baked.size() && inRepertoire == baked.size(), std::format("{}: {} pairs, {} checked against the font", id, baked.size(), held));
                          pairsSeen += baked.size();
                          ++packages;
                      }
                      checks.expect(packages == 7 && pairsSeen > 1000, std::format("{} packages hold {} pairs", packages, pairsSeen));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register kernPerLookup{
    "A pair two lookups cancel adjacent is still judged lookup by lookup across a mark, and a chosen source leaves the other unread", "evidence-unit", [] {
        return speclab::Test("gpos-kern-per-lookup")
            .Given("two lookups that kern A V by -100 and +100, one skipping marks and one not, and fonts with one unsound source", [] {})
            .When("the pair is evaluated adjacent and across a mark, and the fonts are read with a source chosen", [] {})
            .Then("the sum is zero but the mark is Mixed, and the unchosen table is never read",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const Bytes        minus = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      const Bytes        plus  = pairFormat1({{2, {{3, xAdvance(100)}}}});
                      const std::array<std::uint16_t, 1> mark{7};
                      using Crossing = gpos::Kerning::Crossing;
                      const auto parse = [&](std::vector<Lookup> lookups) {
                          const auto kerning = gpos::Kerning::parse(asBytes(kernFont(std::move(lookups))), why);
                          Assertions::require(kerning.has_value(), "parses: {}", why);
                          return *kerning;
                      };
                      const auto cancelling = parse({{2, {minus}, 0x0008}, {2, {plus}, 0x0000}});
                      checks.expect(cancelling.gpos(gpos::Script::Latin, 2, 3).value == 0 && cancelling.gpos(gpos::Script::Latin, 2, 3).matched, "adjacent, the two sum to nothing");
                      checks.expect(cancelling.crossing(gpos::Script::Latin, 2, 3, mark) == Crossing::Mixed, "across a mark that only one skips, there is no single answer");
                      checks.expect(parse({{2, {minus}, 0x0008}, {2, {plus}, 0x0008}}).crossing(gpos::Script::Latin, 2, 3, mark) == Crossing::Passes, "both skip it");
                      checks.expect(parse({{2, {minus}, 0x0000}, {2, {plus}, 0x0000}}).crossing(gpos::Script::Latin, 2, 3, mark) == Crossing::Blocked, "neither does");
                      checks.expect(cancelling.crossing(gpos::Script::Latin, 3, 2, mark) == Crossing::Passes, "a pair no lookup holds has nothing to cross");

                      // One source chosen: the other is not read, whatever its state, and is still noted when present.
                      const Bytes        av   = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      const Bytes        badKern{0x00, 0x05, 0x00, 0x00};
                      const Bytes        bothFont = squareKern({{2, {av}}}, badKern);
                      const auto         both     = asBytes(bothFont);
                      checks.expect(!gpos::Kerning::parse(both, why).has_value(), "unchosen, a malformed kern table is refused");
                      const auto gposOnly = gpos::Kerning::parse(both, why, gpos::KernSource::Gpos);
                      checks.expect(gposOnly.has_value() && gposOnly->source() == gpos::KernSource::Gpos && gposOnly->hasLegacy(), "chosen GPOS: read, the kern table noted");
                      const Bytes badFont = squareKern({{3, {cursivePos({{2, {{0, 0}}, {{600, 0}}}})}}}, legacyKern({{2, 3, -100}}));
                      const auto  badGpos = asBytes(badFont);
                      checks.expect(!gpos::Kerning::parse(badGpos, why).has_value(), "unchosen, an unlisted lookup type is refused");
                      const auto kernOnly = gpos::Kerning::parse(badGpos, why, gpos::KernSource::Legacy);
                      checks.expect(kernOnly.has_value() && kernOnly->source() == gpos::KernSource::Legacy && kernOnly->legacy(2, 3).value == -100,
                                    "chosen kern: read, the GPOS feature not");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register truncatedAndZeroClass{
    "A PairPos record cut short in a field the baker does not read, and a mark subtable with no class to price its rows, are refused", "evidence-unit", [] {
        return speclab::Test("gpos-truncated-records-and-zero-classes")
            .Given("PairPos tables whose value format promises device offset fields the table lacks, and mark subtables with zero classes", [] {})
            .When("they are parsed", [] {})
            .Then("each is refused rather than read in part or sized by a count nothing was charged for",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const auto         kernRefused = [&](std::string_view what, const Bytes& subtable) {
                          why.clear();
                          const Bytes font = kernFont({{2, {subtable}}}, oneScript("latn", {0}), std::nullopt, {}, {{"kern", {0}}});
                          const auto  got  = gpos::Kerning::parse(asBytes(font), why);
                          checks.expect(!got.has_value() && !why.empty(), std::format("{} is refused ({})", what, got.has_value() ? "it parsed" : why));
                      };
                      // The pair is (A, V) and nothing outside the repertoire would ever look it up: the record's tail is never read by a lookup.
                      // First value record promises an x advance and four device offsets (0x00F4); the table holds only the advance.
                      Bytes format1 = pairFormat1({{2, {{3, xAdvance(-100)}}}});
                      Bytes format2 = pairFormat2({2}, {{2, 1}}, {{3, 1}}, 2, 2, {xAdvance(0), xAdvance(0), xAdvance(0), xAdvance(-5)});
                      const auto promised = [](Bytes table, std::uint16_t format) {
                          table[4] = static_cast<std::uint8_t>(format >> 8);
                          table[5] = static_cast<std::uint8_t>(format & 0xFF);
                          return table;
                      };
                      kernRefused("a format 1 record whose device offset fields are cut off", promised(format1, 0x00F4));
                      kernRefused("a format 1 record with a second value record that is cut off", [&] {
                          Bytes table = format1;
                          table[6]    = 0x00;
                          table[7]    = 0xFF;
                          return table;
                      }());
                      kernRefused("a format 2 matrix whose device offset fields are cut off", promised(format2, 0x00FF));

                      // Mark subtables with no class: a row per component or attachee would cost nothing.
                      const auto markRefused = [&](std::string_view what, std::uint16_t type, const Bytes& subtable) {
                          why.clear();
                          const auto got = gpos::MarkPositioning::parse(asBytes(markFont({type, {subtable}})), why);
                          checks.expect(!got.has_value() && !why.empty(), std::format("{} is refused ({})", what, got.has_value() ? "it parsed" : why));
                      };
                      const Anchors none;
                      markRefused("a MarkToLigature of 60000 components over zero classes", 5, markLigature({}, {{baseGlyph, std::vector<Anchors>(60000, none)}}, 0));
                      markRefused("a MarkToLigature of one component over zero classes", 5, markLigature({}, {{baseGlyph, {none}}}, 0));
                      markRefused("a MarkToBase over zero classes", 4, markAttach({}, {{baseGlyph, none}}, 0));
                      // Sound neighbours still parse: the refusals above are about the zero, not about the shape.
                      why.clear();
                      checks.expect(gpos::MarkPositioning::parse(asBytes(markFont({5, {markLigature({{markA, 0, {1, 2}}}, {{ligGlyph, {Anchors{std::pair{3, 4}}}}}, 1)}})), why).has_value(),
                                    "a MarkToLigature with a class parses: " + why);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register tableLengths{
    "A legacy kern subtable the baker skips is held to the table's length like one it reads, and GDEF mark sets that share a huge coverage are bounded", "evidence-unit", [] {
        return speclab::Test("gpos-table-lengths")
            .Given("legacy kern tables with a vertical subtable, an inflated length, a cut-off tail, a missing subtable, and a GDEF of shared mark sets", [] {})
            .When("they are parsed", [] {})
            .Then("each over-long or short-counted table is refused, and sound ones still parse",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const auto         parses = [&](const Bytes& legacy) {
                          why.clear();
                          return gpos::Kerning::parse(asBytes(kernFont({}, {}, legacy)), why).has_value();
                      };
                      // A vertical subtable (coverage bit 0 clear) is skipped, never read, and is still a subtable of the table.
                      const Bytes vertical = legacyKernTables({{0x0000, {{2, 3, -10}}}, {0x0001, {{2, 3, -4}}}});
                      checks.expect(parses(vertical), "a vertical subtable then a horizontal one: " + why);
                      const Bytes lastVertical = legacyKernTables({{0x0001, {{2, 3, -4}}}, {0x0000, {{2, 3, -10}}}});
                      checks.expect(parses(lastVertical), "a vertical subtable that ends the table exactly: " + why);
                      Bytes cut = lastVertical;
                      cut.resize(cut.size() - 3);
                      checks.expect(!parses(cut) && !why.empty(), "a last vertical subtable cut short is refused: " + why);
                      Bytes inflated = legacyKernTables({{0x0000, {{2, 3, -10}}}});
                      inflated[6]    = 0x00;  // the subtable's declared length, past the end
                      inflated[7]    = 0xFF;
                      checks.expect(!parses(inflated) && why.find("length") != std::string::npos, "a skipped subtable declaring more than the table holds is refused: " + why);
                      Bytes counted = legacyKernTables({{0x0001, {{2, 3, -4}}}});
                      counted[3]    = 0x02;  // two subtables declared, one present
                      checks.expect(!parses(counted), "a subtable count past the table is refused: " + why);
                      checks.expect(!parses(Bytes{0x00, 0x00, 0x00}), "a header cut short is refused: " + why);
                      Bytes shortLength = legacyKernTables({{0x0000, {{2, 3, -10}}}});
                      shortLength[7]    = 0x04;  // a length too small to hold its own header
                      checks.expect(!parses(shortLength), "a length below the header is refused: " + why);

                      // 2000 mark sets, each at the one coverage of 65535 glyphs: 131 million glyphs from a few kilobytes.
                      Bytes gdef;
                      u16(gdef, 1);
                      u16(gdef, 2);
                      for (int i = 0; i < 4; ++i) {
                          u16(gdef, 0);
                      }
                      u16(gdef, 14);  // markGlyphSetsDef
                      u16(gdef, 1);
                      u16(gdef, 2000);
                      for (int i = 0; i < 2000; ++i) {
                          u32(gdef, 4 + 4 * 2000);
                      }
                      u16(gdef, 2);  // coverage format 2
                      u16(gdef, 1);
                      u16(gdef, 0);
                      u16(gdef, 65534);
                      u16(gdef, 0);
                      why.clear();
                      const Bytes plain = kernFont({{2, {pairFormat1({{2, {{3, xAdvance(-100)}}}})}}}, oneScript("latn", {0}), std::nullopt, gdef);
                      checks.expect(!gpos::Kerning::parse(asBytes(plain), why).has_value() && why.find("mark filtering sets") != std::string::npos,
                                    "mark sets sharing a huge coverage are refused by total: " + why);
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
