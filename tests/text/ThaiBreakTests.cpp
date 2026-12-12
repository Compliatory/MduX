// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/text
// Role: Committed Thai break opportunities: their text form, digest and safety checks, and the baker's rule that Thai breaks there and nowhere else (#556).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker (D6 HAZ-SCRIPT-008)
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: The Thai strings are fixtures: nobody who reads Thai has reviewed where they may break, and the offsets say nothing about where a
//      reader would. What the cases pin is the mechanism: a break only at a committed offset, an offset that would split a cluster or a
//      value from its unit refused, a list tied to its string, and a string with no list refused. Offsets are written beside the text so that
//      each reads as the character it comes before.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.textbake;
import mdux.tools.thaibreak;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace bake = mdux::tools::textbake;
namespace cli  = mdux::tools::cli;
namespace thai = mdux::tools::thaibreak;

using Offsets = std::vector<std::size_t>;

// "\u0E1C\u0E39\u0E49\u0E1B\u0E48\u0E27\u0E22\u0E19\u0E2D\u0E19": 0 \u0E1C  1 \u0E39  2 \u0E49  3 \u0E1B  4 \u0E48  5 \u0E27  6 \u0E22  7 \u0E19  8 \u0E2D  9 \u0E19. Two words, patient and lie-down, begin at 3 and 7.
constexpr std::u32string_view patient = U"\u0E1C\u0E39\u0E49\u0E1B\u0E48\u0E27\u0E22\u0E19\u0E2D\u0E19";
// "\u0E43\u0E0A\u0E49 120 mmHg \u0E17\u0E38\u0E01\u0E27\u0E31\u0E19": 0 \u0E43 1 \u0E0A 2 \u0E49 3 space 4-6 120 7 space 8-11 mmHg 12 space 13 \u0E17 14 \u0E38 15 \u0E01 16 \u0E27 17 \u0E31 18 \u0E19
constexpr std::u32string_view usage = U"\u0E43\u0E0A\u0E49 120 mmHg \u0E17\u0E38\u0E01\u0E27\u0E31\u0E19";

[[nodiscard]] bool accepted(std::u32string_view text, const Offsets& offsets) {
    thai::Refusal refusal;
    return thai::validate(text, offsets, refusal);
}

const mdux::spec::Register offsetsAreChecked{
    "A committed Thai opportunity is refused where it would split a cluster, begin a line with a space, or part a value from its unit", "evidence-unit", [] {
        return speclab::Test("thaibreak-validate")
            .Given("Thai strings and lists of opportunities", [] {})
            .When("each list is validated for its string", [] {})
            .Then("a list at word starts passes and every unsafe offset is refused with its reason",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         reason = [&](std::u32string_view text, const Offsets& offsets) {
                          thai::Refusal refusal;
                          return thai::validate(text, offsets, refusal) ? std::optional<thai::Reason>{} : std::optional<thai::Reason>{refusal.reason};
                      };
                      checks.expect(accepted(patient, {3, 7}), "offsets at the starts of words");
                      checks.expect(accepted(patient, {}), "no opportunity at all: the string is never broken");
                      checks.expect(reason(patient, {1}) == thai::Reason::InsideCluster, "before a vowel written below the consonant");
                      checks.expect(reason(patient, {2}) == thai::Reason::InsideCluster, "before a tone mark");
                      checks.expect(reason(patient, {4}) == thai::Reason::InsideCluster, "before a second tone mark");
                      checks.expect(reason(U"\u0E40\u0E14\u0E47\u0E01", {1}) == thai::Reason::InsideCluster, "after a vowel written before its consonant");
                      checks.expect(reason(U"\u0E40\u0E14\u0E47\u0E01", {2}) == thai::Reason::InsideCluster, "before maitaikhu");
                      checks.expect(reason(U"\u0E01\u0E46\u0E02", {1}) == thai::Reason::InsideCluster, "before the repetition sign");
                      checks.expect(reason(U"\u0E01\u0E32\u0E02", {1}) == thai::Reason::InsideCluster, "before a vowel written after its consonant");
                      checks.expect(reason(U"\u0E01 \u0E02", {1}) == thai::Reason::AtSpace, "before a space");
                      checks.expect(accepted(U"\u0E01 \u0E02", {2}), "after the space");
                      checks.expect(accepted(usage, {4, 13}), "before a value, and at the next word");
                      for (const std::size_t at : {5u, 6u, 8u, 10u, 11u}) {
                          checks.expect(reason(usage, {at}) == thai::Reason::InsideValue, std::format("offset {} is inside 120 mmHg", at));
                      }
                      checks.expect(reason(usage, {7}) == thai::Reason::AtSpace && reason(usage, {12}) == thai::Reason::AtSpace, "the spaces in and after the run");
                      checks.expect(reason(patient, {7, 3}) == thai::Reason::Unsorted && reason(patient, {3, 3}) == thai::Reason::Unsorted, "not increasing");
                      checks.expect(reason(patient, {0}) == thai::Reason::OutOfRange && reason(patient, {10}) == thai::Reason::OutOfRange &&
                                        reason(patient, {99}) == thai::Reason::OutOfRange,
                                    "at the ends and past them");
                      checks.expect(reason(U"abc def", {4}) == thai::Reason::NotThai, "a list for a string with no Thai");
                      checks.expect(thai::codeOf(thai::Reason::Missing) == "TXT067" && thai::codeOf(thai::Reason::Stale) == "TXT067" &&
                                        thai::codeOf(thai::Reason::InsideValue) == "TXT068",
                                    "the stable codes");
                      Offsets many;
                      for (std::size_t i = 1; i <= thai::maxOffsets + 1; ++i) {
                          many.push_back(i);
                      }
                      checks.expect(reason(std::u32string(400, U'\u0E01'), many) == thai::Reason::OutOfRange, "more opportunities than the bound");
                      checks.raise();
                  })
            .Execute();
    }};


/// The independent oracle of the property tests: whitespace-separated tokens, a number being a token with a digit. For each number it names
/// the half-open range of boundaries (first, last] that must be refused: from the first digit up to the end of the first non-number token
/// that follows the chain of numbers, when there is one that `isUnit` accepts. It shares no code with either module.
struct Protected {
    std::size_t first;
    std::size_t last;
};

[[nodiscard]] std::vector<Protected> protectedRanges(std::u32string_view text, const std::function<bool(std::u32string_view)>& isUnit) {
    struct Tok {
        std::size_t begin, end;
        bool        number;
    };
    std::vector<Tok> tokens;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == U' ' || text[i] == U'\t') {
            ++i;
            continue;
        }
        std::size_t j = i;
        bool        number = false;
        while (j < text.size() && text[j] != U' ' && text[j] != U'\t') {
            number = number || (text[j] >= U'0' && text[j] <= U'9');
            ++j;
        }
        tokens.push_back({i, j, number});
        i = j;
    }
    std::vector<Protected> out;
    for (std::size_t t = 0; t < tokens.size(); ++t) {
        if (!tokens[t].number) {
            continue;
        }
        std::size_t first = tokens[t].begin;
        while (text[first] < U'0' || text[first] > U'9') {
            ++first;
        }
        std::size_t u = t + 1;
        while (u < tokens.size() && tokens[u].number) {
            ++u;
        }
        if (u < tokens.size() && isUnit(text.substr(tokens[u].begin, tokens[u].end - tokens[u].begin))) {
            out.push_back({first, tokens[u].end});
        }
    }
    return out;
}

/// A reproducible text from a fixed seed: tokens drawn from numbers, ranges, decimals and units, joined by spaces, tabs or runs of both.
[[nodiscard]] std::u32string randomText(std::uint32_t& state, const std::u32string& lead, const std::vector<std::u32string>& words) {
    const auto next = [&state] {
        state = state * 1664525u + 1013904223u;
        return state >> 8;
    };
    std::u32string text = lead;
    const std::size_t count = 2 + next() % 6;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t gap = 1 + next() % 3;
        for (std::size_t g = 0; g < gap; ++g) {
            text += next() % 5 == 0 ? U'\t' : U' ';
        }
        text += words[next() % words.size()];
    }
    return text;
}

const mdux::spec::Register numbersAreKeptWithTheirUnit{
    "No offset is accepted between a number and the unit after the last number of its chain, over adjacent numbers, ranges and decimals", "evidence-unit", [] {
        return speclab::Test("thaibreak-number-chains")
            .Given("fixed cases and 4000 texts from a fixed seed", [] {})
            .When("every single offset is validated", [] {})
            .Then("each offset inside a number-to-unit range is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refusedAt = [](std::u32string_view text, std::size_t at) {
                          thai::Refusal refusal;
                          const Offsets one{at};
                          return !thai::validate(text, one, refusal);
                      };
                      // "ยา" (medicine) first, so the text holds Thai.
                      const std::u32string lead = U"\u0E22\u0E32";
                      for (const std::u32string_view tail : {std::u32string_view{U" 5 10 mg"}, std::u32string_view{U" 5-10 mg"}, std::u32string_view{U" 5 \u2013 10 mg"},
                                                             std::u32string_view{U" 120/80 mmHg"}, std::u32string_view{U" 1,5 2.5 mg"}, std::u32string_view{U" -5 +10 mg"},
                                                             std::u32string_view{U" 36 37 \u2103"}}) {
                          const std::u32string text = lead + std::u32string{tail};
                          const auto           ranges = protectedRanges(text, [](std::u32string_view) { return true; });
                          checks.expect(!ranges.empty(), "the oracle found a number and a unit");
                          for (const Protected& range : ranges) {
                              for (std::size_t at = range.first + 1; at < range.last; ++at) {
                                  checks.expect(refusedAt(text, at), std::format("fixed case: offset {} separates a number from its unit", at));
                              }
                          }
                      }
                      const std::vector<std::u32string> words{U"5", U"10", U"36.6", U"120/80", U"1,5", U"-3", U"5-10", U"mg", U"mmHg", U"%", U"\u2013", U"-",
                                                              U"\u2103", U"\u0E17\u0E38\u0E01", U"\u0E22\u0E32"};
                      std::uint32_t state = 20260612;
                      for (int n = 0; n < 4000; ++n) {
                          const std::u32string text = randomText(state, lead, words);
                          for (const Protected& range : protectedRanges(text, [](std::u32string_view) { return true; })) {
                              for (std::size_t at = range.first + 1; at < range.last && at < text.size(); ++at) {
                                  if (!refusedAt(text, at)) {
                                      checks.expect(false, std::format("random text {}: offset {} separates a number from its unit", n, at));
                                      checks.raise();
                                  }
                              }
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register valueUnitAcrossWhitespace{
    "A Thai value stays with its unit across several spaces, a tab and the Unicode space separators", "evidence-unit", [] {
        return speclab::Test("thaibreak-value-whitespace")
            .Given("Thai text with 5 and mg separated in different ways", [] {})
            .When("an opportunity is committed after the separator", [] {})
            .Then("it is refused as inside the value, and a boundary before the value or after the unit is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::u32string_view between : {std::u32string_view{U"  "}, std::u32string_view{U"\t"}, std::u32string_view{U"\u00A0"},
                                                                std::u32string_view{U"\u2009"}, std::u32string_view{U"\u202F"}, std::u32string_view{U" \t "}}) {
                          // "ยา" (medicine), a space, 5, the separators, mg, a space, "ทุก" (every)
                          const std::u32string text  = std::u32string{U"\u0E22\u0E32 5"} + std::u32string{between} + U"mg \u0E17\u0E38\u0E01";
                          const std::size_t    unit  = 4 + between.size();
                          thai::Refusal        refusal;
                          const Offsets        after{unit};
                          checks.expect(!thai::validate(text, after, refusal) && refusal.reason == thai::Reason::InsideValue,
                                        std::format("after {} separators: the unit would begin a line", between.size()));
                          const Offsets outside{4 + between.size() + 3};
                          checks.expect(thai::validate(text, outside, refusal), "the word after the unit may begin a line");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register otherScriptsInThaiText{
    "An opportunity is refused before a combining mark, joiner or closing character of any script, and after an opening one, in a Thai string", "evidence-unit", [] {
        return speclab::Test("thaibreak-other-scripts")
            .Given("a Thai string holding other scripts' marks, joiners and brackets", [] {})
            .When("an opportunity is committed beside each", [] {})
            .Then("it is refused, and an opportunity at a plain letter of another script is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      const std::u32string thaiWord = U"\u0E22\u0E32";  // medicine
                      const auto           refusedBefore = [&](char32_t point, std::string_view what) {
                          const std::u32string text = thaiWord + U"e" + std::u32string(1, point) + U"x";
                          thai::Refusal        refusal;
                          const Offsets        at{3};  // before `point`
                          checks.expect(!thai::validate(text, at, refusal) && (refusal.reason == thai::Reason::InsideCluster || refusal.reason == thai::Reason::AtSpace),
                                        std::string{what} + ": refused before it");
                      };
                      refusedBefore(0x0301, "Latin combining acute");
                      refusedBefore(0x05B0, "Hebrew point sheva");
                      refusedBefore(0x064E, "Arabic fatha");
                      refusedBefore(0x093E, "Devanagari vowel sign aa");
                      refusedBefore(0x094D, "Devanagari virama");
                      refusedBefore(0x200D, "zero width joiner");
                      refusedBefore(0xFE0F, "variation selector 16");
                      refusedBefore(0x2060, "word joiner");
                      refusedBefore(0x00A0, "no-break space");
                      refusedBefore(U')', "closing bracket");
                      refusedBefore(U'!', "exclamation mark");
                      refusedBefore(0x3041, "small kana (a non-starter)");
                      refusedBefore(0xD800, "a value that is not a scalar value");
                      const auto refusedAfter = [&](char32_t point, std::string_view what) {
                          const std::u32string text = thaiWord + std::u32string(1, point) + U"x";
                          thai::Refusal        refusal;
                          const Offsets        at{3};
                          checks.expect(!thai::validate(text, at, refusal), std::string{what} + ": refused after it");
                      };
                      refusedAfter(U'(', "opening bracket");
                      refusedAfter(0x200D, "zero width joiner");
                      refusedAfter(0x094D, "Devanagari virama");
                      refusedAfter(0x2060, "word joiner");
                      thai::Refusal refusal;
                      const Offsets plain{3};
                      checks.expect(thai::validate(thaiWord + U"e" + U"x", plain, refusal), "before a plain Latin letter, after a Latin letter");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register textFormAndDigest{
    "A list is read from its text form, and tied to its string by the SHA-256 of the string's UTF-8", "evidence-unit", [] {
        return speclab::Test("thaibreak-text-form")
            .Given("lists as the recipe writes them", [] {})
            .When("they are parsed", [] {})
            .Then("decimal comma-separated offsets are read and anything else is refused",
                  [] {
                      mdux::spec::Checks checks;
                      thai::Refusal      refusal;
                      checks.expect(thai::parseOffsets("3,7", refusal) == Offsets{3, 7}, "3,7");
                      checks.expect(thai::parseOffsets("", refusal) == Offsets{}, "an empty list");
                      for (const std::string_view bad : {"3,,7", "03", "a", " 3", "3,", ",3", "-1", "3 7", "99999999999999999999", "70000"}) {
                          checks.expect(!thai::parseOffsets(bad, refusal).has_value() && refusal.reason == thai::Reason::Malformed, std::format("'{}' is malformed", bad));
                      }
                      std::string long_;
                      for (std::size_t i = 1; i <= thai::maxOffsets + 1; ++i) {
                          long_ += (i == 1 ? "" : ",") + std::to_string(i);
                      }
                      checks.expect(!thai::parseOffsets(long_, refusal).has_value() && refusal.reason == thai::Reason::OutOfRange, "more than the bound");
                      checks.expect(thai::digestOf(U"abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "the digest is SHA-256 of the UTF-8");
                      checks.expect(thai::digestOf(U"\u0E01") == thai::digestOf(U"\u0E01") && thai::digestOf(U"\u0E01") != thai::digestOf(U"\u0E02"), "it follows the text");
                      checks.raise();
                  })
            .Execute();
    }};

[[nodiscard]] bake::BrokenText broken(std::u32string_view text, std::int32_t width, const Offsets* committed) {
    const std::vector<std::int32_t> advances(text.size(), 10);
    return bake::breakByAdvance(text, advances, width, 12, committed);
}

[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> rangesOf(const bake::BrokenText& text) {
    std::vector<std::pair<std::size_t, std::size_t>> out;
    for (const bake::BrokenLine& line : text.lines) {
        out.emplace_back(line.start, line.end);
    }
    return out;
}

const mdux::spec::Register thaiBreaksOnlyWhereCommitted{
    "A Thai string breaks at its committed opportunities and nowhere else, and never inside a value and its unit", "evidence-unit", [] {
        return speclab::Test("thaibreak-lines")
            .Given("Thai strings, a width of ten pixels a character, and their committed lists", [] {})
            .When("they are broken", [] {})
            .Then("a line ends only at an opportunity, a chunk wider than the line is refused unsplit, and unsafe lists are refused",
                  [] {
                      mdux::spec::Checks checks;
                      using Ranges = std::vector<std::pair<std::size_t, std::size_t>>;
                      const Offsets words{3, 7};
                      const auto    narrow = broken(patient, 50, &words);
                      checks.expect(narrow.stop == bake::BreakStop::None && rangesOf(narrow) == Ranges{{0, 3}, {3, 7}, {7, 10}}, "three lines, one per word");
                      const auto wide = broken(patient, 75, &words);
                      checks.expect(wide.stop == bake::BreakStop::None && rangesOf(wide) == Ranges{{0, 7}, {7, 10}}, "two words on a line, the third on the next");
                      const auto tooNarrow = broken(patient, 35, &words);
                      checks.expect(tooNarrow.stop == bake::BreakStop::WordTooWide && tooNarrow.wordStart == 3,
                                    "a four-character word wider than the line is not split at an uncommitted place");
                      const auto fits = broken(patient, 200, &words);
                      checks.expect(fits.stop == bake::BreakStop::None && rangesOf(fits) == Ranges{{0, 10}}, "everything fits on one line");
                      const Offsets none;
                      const auto    never = broken(patient, 50, &none);
                      checks.expect(never.stop == bake::BreakStop::WordTooWide, "an empty list is one chunk, which is never split");
                      checks.expect(broken(patient, 50, nullptr).stop == bake::BreakStop::NoCommittedBreaks, "a Thai string with no list is refused");
                      const Offsets unsafe{1};
                      checks.expect(broken(patient, 50, &unsafe).stop == bake::BreakStop::CommittedBreaksRefused, "a list that splits a cluster is refused");
                      const Offsets forLatin{1};
                      checks.expect(broken(U"abc", 50, &forLatin).stop == bake::BreakStop::CommittedBreaksRefused, "a list for text with no Thai is refused");
                      checks.expect(broken(U"ab cd", 25, nullptr).stop == bake::BreakStop::None, "Latin text keeps its space rule");
                      const Offsets value{4, 13};
                      const auto    lines = broken(usage, 100, &value);
                      checks.expect(lines.stop == bake::BreakStop::None && rangesOf(lines) == Ranges{{0, 3}, {4, 12}, {13, 19}},
                                    "the value 120 mmHg stays whole: it ends a line and begins none inside");
                      checks.expect(broken(usage, 70, &value).stop == bake::BreakStop::WordTooWide, "a value wider than the line is refused, not split");
                      const Offsets inside{4, 9, 13};
                      checks.expect(broken(usage, 100, &inside).stop == bake::BreakStop::CommittedBreaksRefused, "an opportunity inside the value is refused");
                      checks.raise();
                  })
            .Execute();
    }};

[[nodiscard]] std::string thaiRecipe(std::string_view breaks) {
    return std::format(R"([package]
id = "thai-fixture"
atlas = "fixture"
locale = "en-US"
font = "generated/font/fixture/package.json"
sidecar = "runs.bin"

[strings]
keys = ["NOTE", "PLAIN"]
values = ["\u0E1C\u0E39\u0E49\u0E1B\u0E48\u0E27\u0E22\u0E19\u0E2D\u0E19", "abc"]

[wrap]
lineAdvance = 12
keys = ["NOTE", "PLAIN"]
maxWidths = [100, 100]
{}
)",
                       breaks);
}

[[nodiscard]] std::string parseCode(const std::string& text, std::optional<bake::Recipe>* parsed = nullptr) {
    std::vector<cli::Diagnostic> diagnostics;
    auto                         recipe = bake::parseRecipe(text, "thai.toml", diagnostics);
    if (parsed != nullptr) {
        *parsed = recipe;
    }
    return recipe.has_value() ? "ok" : (diagnostics.empty() ? "(none)" : diagnostics.front().code);
}

const mdux::spec::Register breaksTableIsParsed{
    "A [breaks] table is parsed, recorded in the report's options, and refused when it is not for a wrapped string with a digest", "evidence-unit", [] {
        return speclab::Test("thaibreak-recipe")
            .Given("a recipe with a Thai string and a [breaks] table", [] {})
            .When("it is parsed", [] {})
            .Then("a well-formed table is kept and recorded, and every malformed one is refused with a stable code",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  digest = thai::digestOf(patient);
                      std::optional<bake::Recipe> recipe;
                      const std::string good = std::format("\n[breaks]\nkeys = [\"NOTE\"]\ndigests = [\"{}\"]\noffsets = [\"3,7\"]", digest);
                      checks.expect(parseCode(thaiRecipe(good), &recipe) == "ok" && recipe.has_value() && recipe->breaks.has_value() &&
                                        recipe->breaks->offsets == std::vector<Offsets>{{3, 7}},
                                    "a well-formed table");
                      checks.expect(parseCode(thaiRecipe("")) == "ok", "no table, no change");
                      const auto refused = [&](std::string body, std::string_view code, std::string_view what) {
                          checks.expect(parseCode(thaiRecipe(body)) == code, std::format("{}: expected {}", what, code));
                      };
                      refused(std::format("\n[breaks]\nkeys = [\"NOTE\"]\ndigests = [\"{}\"]\noffsets = [\"3,,7\"]", digest), "TXT068", "malformed offsets");
                      refused(std::format("\n[breaks]\nkeys = [\"NOTE\"]\ndigests = [\"{}\", \"{}\"]\noffsets = [\"3\"]", digest, digest), "TXT029", "parallel arrays differ");
                      refused("\n[breaks]\nkeys = [\"NOTE\"]\ndigests = [\"abc\"]\noffsets = [\"3\"]", "TXT029", "a digest that is not a SHA-256");
                      refused(std::format("\n[breaks]\nkeys = [\"MISSING\"]\ndigests = [\"{}\"]\noffsets = [\"3\"]", digest), "TXT029", "a key that is no string");
                      refused(std::format("\n[breaks]\nkeys = [\"NOTE\", \"NOTE\"]\ndigests = [\"{}\", \"{}\"]\noffsets = [\"3\", \"7\"]", digest, digest), "TXT029", "a key twice");
                      refused(std::format("\n[breaks]\nkeys = [\"NOTE\"]\ndigests = [\"{}\"]", digest), "TXT029", "no offsets");
                      refused(std::format("\n[breaks]\nkeys = [\"NOTE\"]\ndigests = [\"{}\"]\noffsets = [\"3\"]", std::string(64, 'A')), "TXT029", "an upper-case digest");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
