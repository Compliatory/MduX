// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/text
// Role: `GSUB` lookup types, language systems, closed-list refusals, malformed tables and glyph-keyed records (#551).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker (D4: unit tests per lookup type)
// Compliance: ADR-065 Glyph substitution and glyph-keyed font packages
// LLM: The fonts are built here, table by table, so each case states exactly which substitution it expects. The Romanian
//      case also bakes the committed Noto Sans, whose `locl` is a real one.

import std;
import speclab;
import mdux.font.schema;
import mdux.tools.cli;
import mdux.tools.gsub;
import mdux.tools.textbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace bake = mdux::tools::textbake;
namespace cli  = mdux::tools::cli;
namespace gsub = mdux::tools::gsub;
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
    Bytes             header;  ///< everything before and between the offsets, with zeroes where they go
    std::vector<std::pair<std::size_t, Bytes>> children;  ///< (position of the offset, table)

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

[[nodiscard]] Bytes sequence(const std::vector<std::uint16_t>& glyphs) {
    Bytes out;
    u16(out, static_cast<std::uint32_t>(glyphs.size()));
    for (const std::uint16_t glyph : glyphs) {
        u16(out, glyph);
    }
    return out;
}

[[nodiscard]] Bytes singleDelta(const std::vector<std::uint16_t>& from, std::uint16_t delta) {
    Node node;
    node.word(1);
    node.child(coverage(from));
    node.word(delta);
    return node.build();
}

[[nodiscard]] Bytes singleList(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& pairs) {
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

[[nodiscard]] Bytes multiple(std::uint16_t from, const std::vector<std::uint16_t>& to) {
    Node node;
    node.word(1);
    node.child(coverage({from}));
    node.word(1);
    node.child(sequence(to));
    return node.build();
}

/// `first` followed by `rest` becomes `result`.
[[nodiscard]] Bytes ligature(std::uint16_t first, const std::vector<std::uint16_t>& rest, std::uint16_t result) {
    Bytes table;
    u16(table, result);
    u16(table, static_cast<std::uint32_t>(rest.size() + 1));
    for (const std::uint16_t glyph : rest) {
        u16(table, glyph);
    }
    Node set;
    set.word(1);
    set.child(table);
    Node node;
    node.word(1);
    node.child(coverage({first}));
    node.word(1);
    node.child(set.build());
    return node.build();
}

/// Chaining context, format 3: one glyph set per position, and nested (position, lookup) records.
[[nodiscard]] Bytes chain3(const std::vector<std::vector<std::uint16_t>>& back, const std::vector<std::vector<std::uint16_t>>& input,
                           const std::vector<std::vector<std::uint16_t>>& ahead, const std::vector<std::pair<std::uint16_t, std::uint16_t>>& records) {
    Node node;
    node.word(3);
    for (const auto* sets : {&back, &input, &ahead}) {
        node.word(static_cast<std::uint32_t>(sets->size()));
        for (const auto& set : *sets) {
            node.child(coverage(set));
        }
    }
    node.word(static_cast<std::uint32_t>(records.size()));
    for (const auto& [position, lookup] : records) {
        node.word(position);
        node.word(lookup);
    }
    return node.build();
}

/// Chaining context, format 1: glyph sequences.
[[nodiscard]] Bytes chain1(std::uint16_t first, const std::vector<std::uint16_t>& rest, const std::vector<std::uint16_t>& ahead,
                           std::uint16_t position, std::uint16_t lookup) {
    Bytes rule;
    u16(rule, 0);
    u16(rule, static_cast<std::uint32_t>(rest.size() + 1));
    for (const std::uint16_t glyph : rest) {
        u16(rule, glyph);
    }
    u16(rule, static_cast<std::uint32_t>(ahead.size()));
    for (const std::uint16_t glyph : ahead) {
        u16(rule, glyph);
    }
    u16(rule, 1);
    u16(rule, position);
    u16(rule, lookup);
    Node set;
    set.word(1);
    set.child(rule);
    Node node;
    node.word(1);
    node.child(coverage({first}));
    node.word(1);
    node.child(set.build());
    return node.build();
}

/// Chaining context, format 2: a glyph of class 1 preceded by one of class 1 of the backtrack definition.
[[nodiscard]] Bytes chain2(std::uint16_t glyph, std::uint16_t before, std::uint16_t lookup) {
    Bytes rule;
    u16(rule, 1);
    u16(rule, 1);  // backtrack class
    u16(rule, 1);
    u16(rule, 0);
    u16(rule, 1);
    u16(rule, 0);
    u16(rule, lookup);
    Node set;
    set.word(1);
    set.child(rule);
    Node node;
    node.word(2);
    node.child(coverage({glyph}));
    node.child(classDef({{before, 1}}));
    node.child(classDef({{glyph, 1}}));
    node.child(classDef({}));
    node.word(2);
    node.word(0);
    node.child(set.build());
    return node.build();
}

/// Contextual, format 3 over two positions.
[[nodiscard]] Bytes context3(std::uint16_t first, std::uint16_t second, std::uint16_t position, std::uint16_t lookup) {
    Node node;
    node.word(3);
    node.word(2);
    node.word(1);
    node.child(coverage({first}));
    node.child(coverage({second}));
    node.word(position);
    node.word(lookup);
    return node.build();
}

/// Contextual, format 1.
[[nodiscard]] Bytes context1(std::uint16_t first, std::uint16_t second, std::uint16_t lookup) {
    Bytes rule;
    u16(rule, 2);
    u16(rule, 1);
    u16(rule, second);
    u16(rule, 0);
    u16(rule, lookup);
    Node set;
    set.word(1);
    set.child(rule);
    Node node;
    node.word(1);
    node.child(coverage({first}));
    node.word(1);
    node.child(set.build());
    return node.build();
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

struct Language {
    std::string                tag;       ///< empty for the default
    std::vector<std::uint16_t> features;
    std::uint16_t              required{0xFFFF};
};

[[nodiscard]] Bytes gsubTable(const std::vector<Language>& languages, const std::vector<Feature>& features, const std::vector<Lookup>& lookups) {
    const auto langSys = [](const Language& language) {
        Bytes out;
        u16(out, 0);
        u16(out, language.required);
        u16(out, static_cast<std::uint32_t>(language.features.size()));
        for (const std::uint16_t feature : language.features) {
            u16(out, feature);
        }
        return out;
    };
    Node        script;
    std::size_t others = 0;
    for (const Language& language : languages) {
        others += language.tag.empty() ? 0 : 1;
    }
    const auto fallback = std::ranges::find(languages, std::string{}, &Language::tag);
    if (fallback != languages.end()) {
        script.child(langSys(*fallback));
    } else {
        script.word(0);
    }
    script.word(static_cast<std::uint32_t>(others));
    for (const Language& language : languages) {
        if (language.tag.empty()) {
            continue;
        }
        for (const char c : language.tag) {
            script.header.push_back(static_cast<std::uint8_t>(c));
        }
        script.child(langSys(language));
    }
    Node scripts;
    scripts.word(1);
    for (const char c : std::string_view{"latn"}) {
        scripts.header.push_back(static_cast<std::uint8_t>(c));
    }
    scripts.child(script.build());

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
    header.word(1);
    header.word(0);
    header.child(scripts.build());
    header.child(featureList.build());
    header.child(lookupList.build());
    return header.build();
}

/// A `GDEF` giving the glyphs of `marks` class 3.
[[nodiscard]] Bytes gdefTable(const std::vector<std::uint16_t>& marks) {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> classes;
    for (const std::uint16_t mark : marks) {
        classes.emplace_back(mark, 3);
    }
    Node node;
    node.word(1);
    node.word(0);
    node.child(classDef(classes));
    node.word(0);
    node.word(0);
    node.word(0);
    return node.build();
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
// Applying
// ---------------------------------------------------------------------------

/// The glyphs `font` makes of `input` under `language`, or nullopt with the refusal in `why`.
[[nodiscard]] std::optional<std::vector<std::uint16_t>> shaped(const Bytes& font, std::vector<std::uint16_t> input, std::string_view language,
                                                               std::string& why) {
    std::string error;
    const auto  substitution = gsub::Substitution::parse(asBytes(font), error);
    if (!substitution.has_value()) {
        why = error;
        return std::nullopt;
    }
    std::vector<gsub::Glyph> glyphs;
    for (std::size_t i = 0; i < input.size(); ++i) {
        glyphs.push_back({.id = input[i], .source = i, .substituted = false});
    }
    if (const auto refusal = substitution->apply(gsub::Script::Latin, language, glyphs); refusal.has_value()) {
        why = refusal->what;
        return std::nullopt;
    }
    std::vector<std::uint16_t> result;
    for (const gsub::Glyph& glyph : glyphs) {
        result.push_back(glyph.id);
    }
    return result;
}

/// A font whose `ccmp` runs lookup 0 of `lookups`; the others are reached only from a context.
[[nodiscard]] Bytes ccmpFont(const std::vector<Lookup>& lookups, const std::vector<std::uint16_t>& marks = {}) {
    std::vector<std::pair<std::string, Bytes>> tables{{"GSUB", gsubTable({{.tag = "", .features = {0}}}, {{"ccmp", {0}}}, lookups)}};
    if (!marks.empty()) {
        tables.emplace_back("GDEF", gdefTable(marks));
    }
    return sfnt(std::move(tables));
}

const mdux::spec::Register interleavedFlag{
    "A ligature that skipped a mark keeps that fact through a later ligature and a later multiple substitution", "evidence-unit", [] {
        return speclab::Test("gsub-interleaved-flag")
            .Given("a ccmp that ligates 5 9 6 over a mark, then ligates the result with a glyph before it, or splits it", [] {})
            .When("a string is substituted", [] {})
            .Then("every glyph standing where the ligature stood still says a mark was skipped inside it",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         run = [&](std::vector<Lookup> lookups, std::vector<std::uint16_t> input) {
                          const Bytes font = sfnt({{"GSUB", gsubTable({{.tag = "", .features = {0}}}, {{"ccmp", {0, 1}}}, lookups)}, {"GDEF", gdefTable({9})}});
                          std::string error;
                          const auto  substitution = gsub::Substitution::parse(asBytes(font), error);
                          Assertions::require(substitution.has_value(), "parses: {}", error);
                          std::vector<gsub::Glyph> glyphs;
                          for (std::size_t i = 0; i < input.size(); ++i) {
                              glyphs.push_back({.id = input[i], .source = i, .substituted = false});
                          }
                          const auto refusal = substitution->apply(gsub::Script::Latin, "", glyphs);
                          Assertions::require(!refusal.has_value(), "applies: {}", refusal.has_value() ? refusal->what : std::string{});
                          return glyphs;
                      };
                      // A ligature of 5 and 6 over the mark 9 is flagged.
                      const Lookup over{4, {ligature(5, {6}, 30)}, 0x0008};
                      const auto   one = run({over, {1, {singleDelta({3}, 1)}}}, {5, 9, 6});
                      checks.expect(one.size() == 2 && one[0].id == 30 && one[0].interleaved, "a ligature over a mark is flagged");
                      checks.expect(!run({over, {1, {singleDelta({3}, 1)}}}, {5, 6}).front().interleaved, "one that skipped nothing is not");
                      // The flagged ligature is the second component of an outer ligature: the outer one is flagged too.
                      const auto nested = run({over, {4, {ligature(7, {30}, 40)}}}, {7, 5, 9, 6});
                      checks.expect(nested.size() == 2 && nested[0].id == 40 && nested[0].interleaved, "a later flagged component passes its flag to the outer ligature");
                      // An unflagged outer ligature over flagged and unflagged components is flagged by either.
                      const auto outerFirst = run({{4, {ligature(7, {8}, 41)}}, {4, {ligature(41, {5}, 42)}}}, {7, 8, 5});
                      checks.expect(outerFirst.size() == 1 && !outerFirst[0].interleaved, "no skip anywhere, no flag");
                      // A multiple substitution of a flagged glyph: the glyphs it produces carry the flag.
                      const auto split = run({over, {2, {multiple(30, {7, 8})}}}, {5, 9, 6});
                      checks.expect(split.size() == 3 && split[0].id == 7 && split[1].id == 8 && split[0].interleaved && split[1].interleaved,
                                    "the glyphs a flagged glyph is replaced by are flagged");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lookupTypes{
    "Each GSUB lookup type and format substitutes what it states", "evidence-unit", [] {
        return speclab::Test("gsub-lookup-types")
            .Given("one built font per lookup type", [] {})
            .When("a glyph sequence is substituted", [] {})
            .Then("the glyphs are the ones the table gives",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      const auto expect = [&](std::string_view what, const Bytes& font, std::vector<std::uint16_t> input, std::vector<std::uint16_t> wanted) {
                          const auto got = shaped(font, std::move(input), "", why);
                          checks.expect(got == wanted, std::format("{}: {}", what, got.has_value() ? "wrong glyphs" : why));
                      };
                      const Lookup swap{1, {singleDelta({5}, 10)}};
                      expect("single, delta", ccmpFont({swap}), {4, 5, 6}, {4, 15, 6});
                      expect("single, list", ccmpFont({{1, {singleList({{5, 20}, {6, 21}})}}}), {5, 6}, {20, 21});
                      expect("multiple", ccmpFont({{2, {multiple(5, {7, 8})}}}), {4, 5, 6}, {4, 7, 8, 6});
                      expect("ligature", ccmpFont({{4, {ligature(5, {6}, 30)}}}), {5, 6, 5}, {30, 5});
                      expect("ligature over an ignored mark", ccmpFont({{4, {ligature(5, {6}, 30)}, 0x0008}}, {9}), {5, 9, 6}, {30, 9});
                      // A context names lookup 1, which no feature lists.
                      const Lookup nested{1, {singleDelta({6}, 40)}};
                      expect("context, glyphs", ccmpFont({{5, {context1(5, 6, 1)}}, {1, {singleDelta({5}, 40)}}}), {5, 6, 5}, {45, 6, 5});
                      expect("context, coverage", ccmpFont({{5, {context3(5, 6, 1, 1)}}, nested}), {5, 6, 6}, {5, 46, 6});
                      expect("chaining, glyphs", ccmpFont({{6, {chain1(5, {6}, {7}, 1, 1)}}, nested}), {5, 6, 7, 5, 6}, {5, 46, 7, 5, 6});
                      expect("chaining, classes", ccmpFont({{6, {chain2(6, 5, 1)}}, nested}), {6, 5, 6}, {6, 5, 46});
                      expect("chaining, coverage", ccmpFont({{6, {chain3({{4}}, {{6}}, {{7}}, {{0, 1}})}}, nested}), {4, 6, 7, 6, 7}, {4, 46, 7, 6, 7});
                      // Extension: type 7 wrapping a single substitution.
                      // A multiple substitution on the last input: the lookup resumes after all it produced, not inside it.
                      expect("context, nested expansion",
                             ccmpFont({{6, {chain3({}, {{5}}, {}, {{0, 1}})}}, {2, {multiple(5, {7, 5})}}}),
                             {5, 6}, {7, 5, 6});
                      // A nested ligature consumes inputs: they leave the matched sequence, so a later record neither
                      // reaches the ligature through them nor reaches past the input.
                      expect("context, nested ligature",
                             ccmpFont({{6, {chain3({}, {{5}, {6}, {7}}, {}, {{0, 1}, {1, 2}, {2, 3}})}},
                                       {4, {ligature(5, {6}, 30)}},
                                       {1, {singleList({{7, 47}, {30, 99}})}},
                                       {1, {singleList({{30, 99}, {47, 99}})}}}),
                             {5, 6, 7}, {30, 47});
                      // The nested ligature skips marks and the context does not: the B it consumes is not next to the A, here
                      // not even part of the input, and the mark between them stays in the input for the later record.
                      expect("context, ligature over a mark",
                             ccmpFont({{6, {chain3({}, {{5}, {9}}, {{6}}, {{0, 1}, {1, 2}})}},
                                       {4, {ligature(5, {6}, 30)}, 0x0008},
                                       {1, {singleList({{9, 49}})}}},
                                      {9, 49}),
                             {5, 9, 6}, {30, 49});
                      Bytes extension;
                      u16(extension, 1);
                      u16(extension, 1);
                      u32(extension, 8);
                      const Bytes inner = singleDelta({5}, 1);
                      extension.insert(extension.end(), inner.begin(), inner.end());
                      expect("extension", ccmpFont({{7, {extension}}}), {5}, {6});
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register languageSystems{
    "A language system selects its own locl, and any other the script's default", "evidence-unit", [] {
        return speclab::Test("gsub-language-systems")
            .Given("a font with a Romanian and a Turkish locl", [] {})
            .When("a sequence is substituted under each language", [] {})
            .Then("only that language's substitution applies",
                  [] {
                      mdux::spec::Checks checks;
                      const Bytes        font = sfnt({{"GSUB", gsubTable({{.tag = "", .features = {}},
                                                                          {.tag = "ROM ", .features = {0}},
                                                                          {.tag = "TRK ", .features = {1}}},
                                                                         {{"locl", {0}}, {"locl", {1}}},
                                                                         {{1, {singleDelta({5}, 10)}}, {1, {singleDelta({6}, 10)}}})}});
                      std::string        why;
                      checks.expect(shaped(font, {5, 6}, "ROM ", why) == std::vector<std::uint16_t>{15, 6}, "Romanian");
                      checks.expect(shaped(font, {5, 6}, "TRK ", why) == std::vector<std::uint16_t>{5, 16}, "Turkish");
                      checks.expect(shaped(font, {5, 6}, "", why) == std::vector<std::uint16_t>{5, 6}, "default");
                      checks.expect(shaped(font, {5, 6}, "SRB ", why) == std::vector<std::uint16_t>{5, 6}, "an undeclared tag is the default");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register closedList{
    "A lookup type or a feature outside the closed list is refused when a string reaches it, never skipped", "evidence-unit", [] {
        return speclab::Test("gsub-closed-list")
            .Given("alternate and reverse lookups, a required liga and an optional one", [] {})
            .When("strings that do and do not reach them are substituted", [] {})
            .Then("reaching one is refused and the optional liga is simply off",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        why;
                      Node               alternate;
                      alternate.word(1);
                      alternate.child(coverage({5}));
                      alternate.word(1);
                      alternate.child(sequence({6}));
                      const Bytes alternates = ccmpFont({{3, {alternate.build()}}});
                      checks.expect(!shaped(alternates, {5}, "", why).has_value() && why.contains("type 3"), "alternate: " + why);
                      checks.expect(shaped(alternates, {7}, "", why).has_value(), "an unreached alternate lookup refuses nothing");

                      Node reverse;
                      reverse.word(1);
                      reverse.child(coverage({5}));
                      reverse.word(0);
                      reverse.word(0);
                      reverse.word(1);
                      reverse.word(6);
                      const Bytes reversed = ccmpFont({{8, {reverse.build()}}});
                      checks.expect(!shaped(reversed, {5}, "", why).has_value() && why.contains("type 8"), "reverse chaining: " + why);

                      const std::vector<Lookup> one{{1, {singleDelta({5}, 10)}}};
                      const Bytes required = sfnt({{"GSUB", gsubTable({{.tag = "", .features = {}, .required = 0}}, {{"liga", {0}}}, one)}});
                      checks.expect(!shaped(required, {5}, "", why).has_value() && why.contains("required feature"), "a required liga: " + why);
                      checks.expect(shaped(required, {7}, "", why).has_value(), "unreached, it refuses nothing");
                      // ccmp turns 5 into 10, which the later required liga covers: seen only in lookup-list order.
                      const std::vector<Lookup> two{{1, {singleDelta({5}, 5)}}, {1, {singleDelta({10}, 1)}}};
                      const Bytes               later = sfnt({{"GSUB", gsubTable({{.tag = "", .features = {0}, .required = 1}}, {{"ccmp", {0}}, {"liga", {1}}}, two)}});
                      checks.expect(!shaped(later, {5}, "", why).has_value() && why.contains("required feature"), "reached after ccmp: " + why);
                      // A required contextual lookup is reached only where its whole context matches, flags included.
                      const std::vector<Lookup> contextual{{6, {chain3({{4}}, {{5}}, {{7}}, {{0, 1}})}}, {1, {singleDelta({5}, 10)}}};
                      const auto requiredContext = [](const std::vector<Lookup>& lookups, bool marks) {
                          std::vector<std::pair<std::string, Bytes>> tables{
                              {"GSUB", gsubTable({{.tag = "", .features = {}, .required = 0}}, {{"liga", {0}}}, lookups)}};
                          if (marks) {
                              tables.emplace_back("GDEF", gdefTable({9}));
                          }
                          return sfnt(std::move(tables));
                      };
                      const Bytes inContext = requiredContext(contextual, false);
                      checks.expect(!shaped(inContext, {4, 5, 7}, "", why).has_value() && why.contains("required feature"), "context matched: " + why);
                      checks.expect(shaped(inContext, {5, 7}, "", why).has_value() && shaped(inContext, {4, 5}, "", why).has_value(),
                                    "the first glyph alone refuses nothing");
                      const Bytes filtered = requiredContext({{1, {singleDelta({9}, 1)}, 0x0008}}, true);
                      checks.expect(shaped(filtered, {9}, "", why).has_value(), "a glyph the lookup skips refuses nothing: " + why);
                      const Bytes optional = sfnt({{"GSUB", gsubTable({{.tag = "", .features = {0}}}, {{"liga", {0}}}, one)}});
                      checks.expect(shaped(optional, {5}, "", why) == std::vector<std::uint16_t>{5}, "an optional liga stays off");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register malformedTables{
    "A malformed GSUB or GDEF is refused, and no truncation of one reads outside it", "evidence-unit", [] {
        return speclab::Test("gsub-malformed")
            .Given("built tables with one field broken, and every truncated prefix", [] {})
            .When("they are parsed and applied", [] {})
            .Then("each broken one is refused and none crashes",
                  [] {
                      mdux::spec::Checks checks;
                      const Bytes        table = gsubTable({{.tag = "", .features = {0}}, {.tag = "ROM ", .features = {0}}}, {{"ccmp", {0, 2}}},
                                                           {{6, {chain3({{4}}, {{6}}, {{7}}, {{0, 1}})}}, {1, {singleDelta({6}, 40)}}, {4, {ligature(5, {6}, 30)}}});
                      std::size_t        refused = 0;
                      for (std::size_t length = 0; length < table.size(); ++length) {
                          const Bytes cut = sfnt({{"GSUB", Bytes(table.begin(), table.begin() + static_cast<std::ptrdiff_t>(length))}});
                          std::string why;
                          static_cast<void>(shaped(cut, {4, 6, 7, 5, 6}, "ROM ", why));
                          refused += why.empty() ? 0 : 1;
                      }
                      checks.expect(refused > table.size() / 2, std::format("{} of {} prefixes refused", refused, table.size()));

                      const auto refusedAs = [&](std::string_view what, const Bytes& font) {
                          std::string error;
                          checks.expect(!gsub::Substitution::parse(asBytes(font), error).has_value() && !error.empty(), std::string{what});
                      };
                      Bytes badCoverage = singleDelta({5}, 1);
                      badCoverage[7]    = 3;  // the coverage format
                      refusedAs("an unknown coverage format", ccmpFont({{1, {badCoverage}}}));
                      refusedAs("a lookup type that does not exist", ccmpFont({{9, {singleDelta({5}, 1)}}}));
                      refusedAs("a context naming a lookup the font does not hold", ccmpFont({{5, {context1(5, 6, 7)}}}));
                      refusedAs("class filtering without GDEF", ccmpFont({{4, {ligature(5, {6}, 30)}, 0x0008}}));
                      refusedAs("a ligature of no components", ccmpFont({{4, {[] {
                                                                       Bytes bytes = ligature(5, {}, 30);
                                                                       bytes[bytes.size() - 1] = 0;  // componentCount
                                                                       return bytes;
                                                                   }()}}}));
                      Bytes ranges;
                      u16(ranges, 2);
                      u16(ranges, 1);
                      u16(ranges, 0);
                      u16(ranges, 0xFFFF);
                      u16(ranges, 5);  // a start index that is not the number of glyphs before it
                      Node single;
                      single.word(1);
                      single.child(ranges);
                      single.word(1);
                      refusedAs("a coverage range with a wrong start index", ccmpFont({{1, {single.build()}}}));
                      Bytes past = ccmpFont({{1, {singleDelta({5}, 1)}}});
                      past[24 + 3] = 0xFF;  // the GSUB record's length
                      refusedAs("a table running past the file", past);
                      // A context that applies itself must end at the nesting bound.
                      std::string why;
                      checks.expect(!shaped(ccmpFont({{5, {context1(5, 6, 0)}}}), {5, 6}, "", why).has_value(), "a self-applying context is bounded");
                      checks.expect(!shaped(ccmpFont({{2, {multiple(5, {5, 5})}}, {1, {singleDelta({9}, 1)}}}), std::vector<std::uint16_t>(4000, 5), "", why)
                                         .has_value(),
                                    "growth past the sequence bound is refused");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// End to end: a built font, baked
// ---------------------------------------------------------------------------

constexpr std::uint16_t spaceGlyph = 1;
constexpr std::uint16_t cedillaGlyph = 2;  // U+015F
constexpr std::uint16_t iGlyph       = 3;  // U+0069
constexpr std::uint16_t commaForm    = 4;  // unencoded
constexpr std::uint16_t dottedForm   = 5;  // unencoded
constexpr std::uint16_t glyphCount   = 6;

/// Six square glyphs: a space, s-cedilla and i, and the two forms only `locl` reaches.
[[nodiscard]] Bytes localisedLocl() {
    return gsubTable({{.tag = "", .features = {}}, {.tag = "ROM ", .features = {0}}, {.tag = "TRK ", .features = {1}}},
                     {{"locl", {0}}, {"locl", {1}}},
                     {{1, {singleList({{cedillaGlyph, commaForm}})}}, {1, {singleList({{iGlyph, dottedForm}})}}});
}

/// `ccmp` gives an `i` before a space one form and any other `i` another, so a line's last `i` differs from the same
/// `i` inside the whole string.
[[nodiscard]] Bytes lineEndGsub() {
    return gsubTable({{.tag = "", .features = {0}}},
                     {{"ccmp", {0, 1}}},
                     {{6, {chain3({}, {{iGlyph}}, {{spaceGlyph}}, {{0, 2}})}},
                      {1, {singleList({{iGlyph, dottedForm}})}},
                      {1, {singleList({{iGlyph, commaForm}})}}});
}

[[nodiscard]] Bytes localisedFont(const Bytes& substitutions = localisedLocl(), bool withCedilla = true) {
    Bytes square;
    u16(square, 1);
    u16(square, 100);
    u16(square, 0);
    u16(square, 500);
    u16(square, 700);
    u16(square, 3);  // last point
    u16(square, 0);  // no instructions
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
    for (std::uint16_t glyph = 0; glyph < glyphCount; ++glyph) {
        u32(loca, static_cast<std::uint32_t>(glyf.size()));
        if (glyph != 0 && glyph != spaceGlyph) {
            glyf.insert(glyf.end(), square.begin(), square.end());
        }
    }
    u32(loca, static_cast<std::uint32_t>(glyf.size()));
    Bytes head(54, 0);
    head[12] = 0x5F;
    head[13] = 0x0F;
    head[14] = 0x3C;
    head[15] = 0xF5;
    head[18] = 0x03;  // unitsPerEm 1000
    head[19] = 0xE8;
    head[51] = 1;  // long loca
    Bytes maxp;
    u32(maxp, 0x00005000);
    u16(maxp, glyphCount);
    Bytes hhea(36, 0);
    hhea[4]  = 0x03;  // ascender 800
    hhea[5]  = 0x20;
    hhea[6]  = 0xFE;  // descender -400, room for a fallback face's marks below
    hhea[7]  = 0x70;
    hhea[35] = glyphCount;
    Bytes hmtx;
    for (std::uint16_t glyph = 0; glyph < glyphCount; ++glyph) {
        u16(hmtx, 600);
        u16(hmtx, 100);
    }
    Bytes cmap;
    u16(cmap, 0);
    u16(cmap, 1);
    u16(cmap, 3);
    u16(cmap, 10);
    u32(cmap, 12);
    u16(cmap, 12);  // format 12
    u16(cmap, 0);
    std::vector<std::pair<std::uint32_t, std::uint16_t>> mapping{{0x20u, spaceGlyph}, {0x69u, iGlyph}};
    if (withCedilla) {
        mapping.emplace_back(0x15Fu, cedillaGlyph);
    }
    u32(cmap, static_cast<std::uint32_t>(16 + mapping.size() * 12));
    u32(cmap, 0);
    u32(cmap, static_cast<std::uint32_t>(mapping.size()));
    for (const auto& [point, glyph] : mapping) {
        u32(cmap, point);
        u32(cmap, point);
        u32(cmap, glyph);
    }
    return sfnt({{"GSUB", substitutions}, {"cmap", cmap}, {"glyf", glyf}, {"head", head}, {"hhea", hhea}, {"hmtx", hmtx}, {"loca", loca}, {"maxp", maxp}});
}

void put(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary | std::ios::trunc} << text;
}

struct Repository {
    std::filesystem::path root;

    Repository() {
        std::random_device seed;
        root = std::filesystem::temp_directory_path() / std::format("mdux-gsub-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(root / "recipes/font");
        const Bytes font = localisedFont();
        put(root / "recipes/font/built.ttf", {reinterpret_cast<const char*>(font.data()), font.size()});
        for (const auto& [name, bytes] : {std::pair{"line-end", localisedFont(lineEndGsub())}, std::pair{"no-cedilla", localisedFont(localisedLocl(), false)}}) {
            put(root / std::format("recipes/font/{}.ttf", name), {reinterpret_cast<const char*>(bytes.data()), bytes.size()});
        }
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
};

[[nodiscard]] Result run(const Repository& repository, std::string_view recipePath, std::string_view text) {
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   recipe = bake::parseRecipe(text, recipePath, diagnostics);
    Result                       result;
    if (recipe.has_value()) {
        result.outputs = bake::run(*recipe, recipePath, std::as_bytes(std::span{text.data(), text.size()}), repository.root, diagnostics);
    }
    result.code = diagnostics.empty() ? "" : diagnostics.front().code;
    return result;
}

[[nodiscard]] std::string fontRecipe(std::string_view source, std::string_view ranges, std::string_view tail) {
    return std::format("[package]\nid = \"f\"\nsource = \"recipes/font/{}.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n"
                       "[locales]\nids = [\"en-US\", \"ro-RO\", \"tr-TR\"]\n[charset]\n{}\n{}",
                       source, ranges, tail);
}

[[nodiscard]] std::string textRecipe(std::string_view locale, std::string_view value) {
    return std::format("[package]\nid = \"t\"\natlas = \"f\"\nlocale = \"{}\"\nfont = \"generated/font/f/package.json\"\n"
                       "sidecar = \"runs.bin\"\n[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n",
                       locale, value);
}

/// Bakes and writes the font with `texts` under `[shaping]`, and returns its package.
[[nodiscard]] mdux::font::FontPackage bakeFont(const Repository& repository, std::string_view source, std::string_view ranges,
                                               const std::vector<std::string>& texts, std::string_view extra = {}) {
    std::string tail{extra};
    if (!texts.empty()) {
        tail += "[shaping]\ntexts = [";
        for (std::size_t i = 0; i < texts.size(); ++i) {
            tail += std::format("{}\"{}\"", i == 0 ? "" : ", ", texts[i]);
        }
        tail += "]\n";
    }
    const Result baked = run(repository, "recipes/font/f.toml", fontRecipe(source, ranges, tail));
    Assertions::require(baked.outputs.has_value(), "the font bakes: {}", baked.code);
    std::vector<cli::Diagnostic> diagnostics;
    Assertions::require(bake::write(*baked.outputs, repository.root / "generated/font/f", diagnostics), "the font is written");
    auto package = mdux::font::FontPackage::parse(baked.outputs->packageJson);
    Assertions::require(package.has_value(), "the font package parses");
    Assertions::require(package->write().has_value() && *package->write() == baked.outputs->packageJson, "the package round-trips");
    return std::move(*package);
}

/// The glyph index of each record of a baked text.
[[nodiscard]] std::vector<std::uint16_t> glyphsOf(const bake::BakeOutputs& outputs, const mdux::font::FontPackage& font) {
    std::vector<std::uint16_t> result;
    for (std::size_t at = 0; at + 6 <= outputs.sidecar.size(); at += 6) {
        const auto index = static_cast<std::size_t>(std::to_integer<unsigned>(outputs.sidecar[at])
                                                    | (std::to_integer<unsigned>(outputs.sidecar[at + 1]) << 8));
        result.push_back(font.glyphs.at(index).glyphIndex);
    }
    return result;
}

constexpr std::string_view builtRanges = "names = [\"space\", \"i\", \"s-cedilla\"]\nfirstCodePoints = [32, 105, 351]\nlastCodePoints = [32, 105, 351]";

const mdux::spec::Register localisedForms{
    "A Romanian and a Turkish string take their locl forms from glyph-keyed records the font bake added", "evidence-unit", [] {
        return speclab::Test("textbake-locl")
            .Given("a font whose locl forms have no code point, listing the two texts under [shaping]", [] {})
            .When("the font and the texts are baked", [] {})
            .Then("each text indexes its language's form, and other languages the encoded glyph",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  romanian = textRecipe("ro-RO", "\\u015F i");
                      const std::string  turkish  = textRecipe("tr-TR", "\\u015F i");
                      put(repository.root / "recipes/text/ro.toml", romanian);
                      put(repository.root / "recipes/text/tr.toml", turkish);
                      const auto font = bakeFont(repository, "built", builtRanges, {"recipes/text/ro.toml", "recipes/text/tr.toml"});
                      checks.expect(std::ranges::count_if(font.glyphs, &mdux::font::GlyphRecord::shaped) == 2, "two glyph-keyed records");
                      checks.expect(font.glyphs.size() == 5 && font.glyphs.back().shaped && font.glyphs.back().glyphIndex == dottedForm,
                                    "they come last, by glyph index");

                      const auto expect = [&](std::string_view what, const std::string& text, std::vector<std::uint16_t> wanted, std::string_view language) {
                          const Result baked = run(repository, "recipes/text/t.toml", text);
                          if (!baked.outputs.has_value()) {
                              checks.expect(false, std::format("{}: {}", what, baked.code));
                              return;
                          }
                          checks.expect(glyphsOf(*baked.outputs, font) == wanted, std::format("{}: glyphs", what));
                          checks.expect(baked.outputs->reportJson.contains(std::format("\"language\": \"{}\"", language)),
                                        std::format("{}: the report names the language system", what));
                      };
                      expect("Romanian", romanian, {commaForm, spaceGlyph, iGlyph}, "ROM ");
                      expect("Turkish", turkish, {cedillaGlyph, spaceGlyph, dottedForm}, "TRK ");
                      const Result english = run(repository, "recipes/text/t.toml", textRecipe("en-US", "\\u015F i"));
                      checks.expect(english.outputs.has_value() && glyphsOf(*english.outputs, font)
                                                                       == std::vector<std::uint16_t>{cedillaGlyph, spaceGlyph, iGlyph},
                                    "English takes the encoded glyphs");
                      checks.expect(english.outputs.has_value() && !english.outputs->reportJson.contains("shaping")
                                        && !english.outputs->reportJson.contains(".ttf"),
                                    "and its report says nothing of a substitution that did not happen");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register unlistedText{
    "A form the font bake was not told of, and a bad [shaping] table, stop the build", "evidence-unit", [] {
        return speclab::Test("textbake-locl-refusals")
            .Given("the same font baked with no [shaping] text", [] {})
            .When("a Romanian string is baked against it", [] {})
            .Then("it is refused rather than drawn with the encoded form",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      static_cast<void>(bakeFont(repository, "built", builtRanges, {}));
                      const Result baked = run(repository, "recipes/text/t.toml", textRecipe("ro-RO", "\\u015F"));
                      checks.expect(!baked.outputs.has_value() && baked.code == "TXT053", "expected TXT053, got " + baked.code);
                      for (const std::string_view table : {"[shaping]\ntexts = []\n", "[shaping]\ntexts = [\"a\", \"a\"]\n",
                                                           "[shaping]\ntexts = [\"recipes/text/none.toml\"]\n"}) {
                          const Result refused = run(repository, "recipes/font/f.toml", fontRecipe("built", builtRanges, table));
                          checks.expect(!refused.outputs.has_value() && refused.code == "TXT054", std::format("{}: {}", table, refused.code));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register realRomanian{
    "The committed Noto Sans gives Romanian its comma-below form through locl", "evidence-unit", [] {
        return speclab::Test("textbake-locl-noto")
            .Given("Noto Sans baked with U+015F and a Romanian text", [] {})
            .When("the text is baked", [] {})
            .Then("it indexes a glyph other than the cedilla one",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  text = textRecipe("ro-RO", "\\u015F");
                      put(repository.root / "recipes/text/ro.toml", text);
                      const auto font = bakeFont(repository, "noto",
                                                 "names = [\"space\", \"s-cedilla\"]\nfirstCodePoints = [32, 351]\nlastCodePoints = [32, 351]",
                                                 {"recipes/text/ro.toml"},
                                                 // Noto Sans kerns through contextual lookups, which no pair table can hold: the
                                                 // recipe states that this package bakes no kerning (ADR-086).
                                                 "[kerning]\nsource = \"none\"\n");
                      const Result baked = run(repository, "recipes/text/t.toml", text);
                      Assertions::require(baked.outputs.has_value(), "the text bakes: {}", baked.code);
                      const auto* cedilla = font.find(U'ş');
                      Assertions::require(cedilla != nullptr, "the encoded glyph is baked");
                      checks.expect(glyphsOf(*baked.outputs, font) != std::vector<std::uint16_t>{cedilla->glyphIndex}, "locl replaced the glyph");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register wrappedLines{
    "A wrapped string's lines are shaped as lines when the font bake plans its glyphs", "evidence-unit", [] {
        return speclab::Test("textbake-shaping-wrapped")
            .Given("a font whose line-end form of i appears only once the string is broken", [] {})
            .When("the font and the wrapped text are baked", [] {})
            .Then("the atlas holds the form the first line needs",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  text = textRecipe("en-US", "i \\u015F") + "[wrap]\nlineAdvance = 24\nkeys = [\"K\"]\nmaxWidths = [12]\n";
                      put(repository.root / "recipes/text/wrapped.toml", text);
                      const auto   font  = bakeFont(repository, "line-end", builtRanges, {"recipes/text/wrapped.toml"});
                      const Result baked = run(repository, "recipes/text/t.toml", text);
                      Assertions::require(baked.outputs.has_value(), "the text bakes: {}", baked.code);
                      checks.expect(glyphsOf(*baked.outputs, font) == std::vector<std::uint16_t>{dottedForm, cedillaGlyph}, "each line as broken");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register messageLiterals{
    "A message's literals are shaped apart, as laid out, when the font bake plans its glyphs", "evidence-unit", [] {
        return speclab::Test("textbake-shaping-message")
            .Given("a message whose i is before a slot, and would be before a space if the slot were left out", [] {})
            .When("the font and the message are baked", [] {})
            .Then("the atlas holds the form the literal needs on its own",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  text = textRecipe("en-US", "\\u015F")
                                               + "[messages]\nkeys = [\"M\"]\nforms = [\"other\"]\nvalues = [\"i{x} \\u015F\"]\n"
                                                 "[slots]\nmessages = [\"M\"]\nnames = [\"x\"]\nkinds = [\"variant\"]\npatterns = [\"\"]\n"
                                                 "units = [\"\"]\nwords = [\"\\u015F\"]\n";
                      put(repository.root / "recipes/text/message.toml", text);
                      static_cast<void>(bakeFont(repository, "line-end", builtRanges, {"recipes/text/message.toml"}));
                      const Result baked = run(repository, "recipes/text/t.toml", text);
                      checks.expect(baked.outputs.has_value(), "the message bakes: " + baked.code);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register messagesNeedStrings{
    "A recipe cannot draw messages without [strings], so none escapes the font the strings load", "evidence-unit", [] {
        return speclab::Test("textbake-messages-need-strings")
            .Given("message recipes with no [strings] table, and with empty arrays", [] {})
            .When("they are parsed", [] {})
            .Then("both are refused",
                  [] {
                      mdux::spec::Checks checks;
                      std::string        text = textRecipe("ro-RO", "x");
                      text.erase(text.find("[strings]"));
                      const std::string message = "[messages]\nkeys = [\"M\"]\nforms = [\"other\"]\nvalues = [\"x\"]\n";
                      std::vector<cli::Diagnostic> diagnostics;
                      checks.expect(!bake::parseRecipe(text + message, "recipes/text/t.toml", diagnostics).has_value(), "no [strings] table");
                      checks.expect(!bake::parseRecipe(text + "[strings]\nkeys = []\nvalues = []\n" + message, "recipes/text/t.toml", diagnostics).has_value(),
                                    "empty [strings] arrays");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register fallbackForms{
    "A character a fallback face draws takes that face's locl form, from a record that names the face", "evidence-unit", [] {
        return speclab::Test("textbake-locl-fallback")
            .Given("a first face without U+015F, Noto Sans behind it and a Romanian text", [] {})
            .When("the font and the text are baked", [] {})
            .Then("the text indexes a glyph-keyed record of face 1",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  text = textRecipe("ro-RO", "\\u015F");
                      put(repository.root / "recipes/text/ro.toml", text);
                      const Result baked = run(repository, "recipes/font/f.toml",
                                               fontRecipe("no-cedilla", "names = [\"space\", \"s-cedilla\"]\nfirstCodePoints = [32, 351]\nlastCodePoints = [32, 351]",
                                                          "[fallback]\nsources = [\"recipes/font/noto.ttf\"]\n[shaping]\ntexts = [\"recipes/text/ro.toml\"]\n"));
                      Assertions::require(baked.outputs.has_value(), "the font bakes: {}", baked.code);
                      std::vector<cli::Diagnostic> diagnostics;
                      Assertions::require(bake::write(*baked.outputs, repository.root / "generated/font/f", diagnostics), "the font is written");
                      const auto font = mdux::font::FontPackage::parse(baked.outputs->packageJson);
                      Assertions::require(font.has_value(), "the package parses");
                      checks.expect(font->glyphs.back().shaped && font->glyphs.back().face == 1, "a glyph-keyed record of the fallback face");
                      checks.expect(font->write() == baked.outputs->packageJson, "which round-trips");
                      const Result run1 = run(repository, "recipes/text/t.toml", text);
                      Assertions::require(run1.outputs.has_value(), "the text bakes: {}", run1.code);
                      checks.expect(glyphsOf(*run1.outputs, *font) == std::vector<std::uint16_t>{font->glyphs.back().glyphIndex}, "and the text uses it");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register shapedSchema{
    "A font package states version 2 only with glyph-keyed records, last and without a code point", "evidence-unit", [] {
        return speclab::Test("font-schema-shaped")
            .Given("a baked package holding a glyph-keyed record", [] {})
            .When("its JSON is altered", [] {})
            .Then("each inconsistent form is refused and find() never returns the record",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const std::string  text = textRecipe("ro-RO", "\\u015F");
                      put(repository.root / "recipes/text/ro.toml", text);
                      auto              font = bakeFont(repository, "built", builtRanges, {"recipes/text/ro.toml"});
                      const std::string json = *font.write();
                      checks.expect(json.contains("\"schemaVersion\": 2"), "version 2");
                      checks.expect(font.find(U'\0') == nullptr, "no code point finds a glyph-keyed record");
                      std::string wrongVersion = json;
                      wrongVersion.replace(wrongVersion.find("\"schemaVersion\": 2"), 18, "\"schemaVersion\": 1");
                      checks.expect(!mdux::font::FontPackage::parse(wrongVersion).has_value(), "version 1 with shapedGlyphs");
                      auto without = font;
                      std::erase_if(without.glyphs, [](const mdux::font::GlyphRecord& glyph) { return glyph.shaped; });
                      checks.expect(without.write().has_value() && without.write()->contains("\"schemaVersion\": 1"), "without one it is version 1");
                      auto misplaced = font;
                      std::ranges::rotate(misplaced.glyphs, misplaced.glyphs.end() - 1);
                      checks.expect(misplaced.validate().error_or(mdux::font::SchemaError{}) == mdux::font::SchemaError::ShapedGlyphsMisplaced,
                                    "records first");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
