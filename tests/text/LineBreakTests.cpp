// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/text
// Role: UAX #14 against LineBreakTest.txt in full, the East Asian line-start and line-end prohibitions, and the refusals of the line-break table (#555).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker
// Compliance: ADR-089 Line breaking with UAX #14 and the East Asian prohibitions
// LLM: LineBreakTest.txt under tests/text/unicode-16.0.0/ is run whole, no case excluded. The kinsoku fixtures are written by hand
//      from the class of each character; no one who reads Japanese or Chinese has reviewed them, and no locale is approved by them.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.tools.linebreak;
import mdux.tools.textbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace bake = mdux::tools::textbake;
namespace lb   = mdux::tools::linebreak;

using Opportunity = lb::Opportunity;

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] std::string digestOf(const std::filesystem::path& path) {
    const std::string bytes = slurp(path);
    const auto hex = mdux::evidence::toHex(mdux::evidence::sha256(std::as_bytes(std::span{bytes})));
    return std::string{hex.data(), hex.size()};
}

/// `text` broken by UAX #14, as the indices at which a line may end (mandatory ones included), the end excluded.
[[nodiscard]] std::vector<std::size_t> breaksOf(std::u32string_view text) {
    const auto found = lb::opportunitiesOf(text);
    Assertions::require(found.has_value(), "the text was refused");
    std::vector<std::size_t> at;
    for (std::size_t i = 1; i < text.size(); ++i) {
        if ((*found)[i] != Opportunity::Prohibited) {
            at.push_back(i);
        }
    }
    return at;
}

const mdux::spec::Register lineBreakTest{
    "Every case of LineBreakTest.txt breaks where the standard says", "evidence-unit", [] {
        return speclab::Test("linebreak-conformance")
            .Given("tests/text/unicode-16.0.0/LineBreakTest.txt", [] {})
            .When("each case is broken by the rules", [] {})
            .Then("no case differs",
                  [] {
                      const std::filesystem::path path = std::filesystem::path{MDUX_REPO_ROOT} / "tests/text/unicode-16.0.0/LineBreakTest.txt";
                      std::ifstream               in{path, std::ios::binary};
                      Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
                      std::size_t cases = 0;
                      std::size_t wrong = 0;
                      std::string first;
                      for (std::string line; std::getline(in, line);) {
                          const auto hash = line.find('#');
                          const std::string data = hash == std::string::npos ? line : line.substr(0, hash);
                          if (data.find_first_not_of(" \t\r") == std::string::npos) {
                              continue;
                          }
                          std::u32string           text;
                          std::vector<bool>        allowed;  // before each character, then at the end
                          std::istringstream       tokens{data};
                          for (std::string token; tokens >> token;) {
                              if (token == "×") {
                                  allowed.push_back(false);
                              } else if (token == "÷") {
                                  allowed.push_back(true);
                              } else {
                                  text.push_back(static_cast<char32_t>(std::stoul(token, nullptr, 16)));
                              }
                          }
                          Assertions::require(allowed.size() == text.size() + 1, "malformed case: {}", line);
                          ++cases;
                          const auto found = lb::opportunitiesOf(text, lb::Mode::Standard);
                          bool       same  = found.has_value() && found->size() == allowed.size();
                          for (std::size_t i = 1; same && i < allowed.size(); ++i) {
                              same = ((*found)[i] != Opportunity::Prohibited) == allowed[i];
                          }
                          if (!same && wrong++ == 0) {
                              first = line;
                          }
                      }
                      Assertions::require(cases > 16'000, "only {} cases were read", cases);
                      Assertions::require(wrong == 0, "{} of {} cases differ, the first: {}", wrong, cases, first);
                  })
            .Execute();
    }};


/// The text of the code points, written as hex so that a fixture reads as its classes and not as glyphs.
[[nodiscard]] std::u32string codes(std::initializer_list<char32_t> points) { return std::u32string{points}; }

const mdux::spec::Register tableIsPinned{
    "The line-break table is generated from the committed Unicode 16.0.0 files, whose digests it records", "evidence-unit", [] {
        return speclab::Test("linebreak-digests")
            .Given("the four data files and the conformance file", [] {})
            .When("each is hashed", [] {})
            .Then("the table records the digest of the file it was generated from",
                  [] {
                      const std::filesystem::path data = std::filesystem::path{MDUX_REPO_ROOT} / "tools/text/unicode/16.0.0";
                      const auto                  recorded = lb::dataDigests();
                      const std::array<std::string, 4> files{"LineBreak.txt", "EastAsianWidth.txt", "emoji-data.txt", "UnicodeData.txt"};
                      for (std::size_t i = 0; i < files.size(); ++i) {
                          Assertions::require(recorded[i] == digestOf(data / files[i]), "{} is not the file the table was generated from", files[i]);
                      }
                      Assertions::require(digestOf(std::filesystem::path{MDUX_REPO_ROOT} / "tests/text/unicode-16.0.0/LineBreakTest.txt") ==
                                              "910759a611a479f37df4f535d2e64d7589be3c5ac5f7491cf1fb4fa4cdb211e9",
                                          "LineBreakTest.txt is not the pinned file");
                  })
            .Execute();
    }};

const mdux::spec::Register canonicalEquivalence{
    "Canonically equivalent texts break alike: every canonical decomposition, in the context of one character of each class", "evidence-unit", [] {
        return speclab::Test("linebreak-canonical-equivalence")
            .Given("UnicodeData.txt", [] {})
            .When("a character and its full canonical decomposition are each put between every pair of class representatives", [] {})
            .Then("both boundaries of the character fall alike",
                  [] {
                      std::ifstream                      in{std::filesystem::path{MDUX_REPO_ROOT} / "tools/text/unicode/16.0.0/UnicodeData.txt"};
                      std::map<char32_t, std::u32string> canonical;
                      for (std::string line; std::getline(in, line);) {
                          std::vector<std::string> fields;
                          std::size_t              from = 0;
                          for (std::size_t at = line.find(';'); at != std::string::npos; from = at + 1, at = line.find(';', from)) {
                              fields.push_back(line.substr(from, at - from));
                          }
                          if (fields.size() < 6 || fields[5].empty() || fields[5].front() == '<') {
                              continue;
                          }
                          std::u32string     parts;
                          std::istringstream tokens{fields[5]};
                          for (std::string token; tokens >> token;) {
                              parts.push_back(static_cast<char32_t>(std::stoul(token, nullptr, 16)));
                          }
                          canonical[static_cast<char32_t>(std::stoul(fields[0], nullptr, 16))] = parts;
                      }
                      std::function<std::u32string(char32_t)> full = [&](char32_t point) -> std::u32string {
                          const auto found = canonical.find(point);
                          if (found == canonical.end()) {
                              return std::u32string{point};
                          }
                          std::u32string out;
                          for (const char32_t part : found->second) {
                              out += full(part);
                          }
                          return out;
                      };
                      // One representative per class, the first code point found, and the quotation marks, brackets and
                      // digits whose rules read a character's general category or width as well as its class.
                      std::vector<char32_t> contexts;
                      std::set<lb::Class>   seen;
                      for (char32_t point = 0; point < 0x40000; ++point) {
                          if (!lb::isReorderable(point) && seen.insert(lb::classOf(point)).second) {
                              contexts.push_back(point);
                          }
                      }
                      for (const char32_t extra : {U'(', U')', U'0', U'«', U'»', U'“', U'”', U'あ', U'ー', U'　', U'（'}) {
                          contexts.push_back(extra);
                      }
                      std::size_t checked = 0;
                      for (const auto& [point, _] : canonical) {
                          const std::u32string decomposed = full(point);
                          if (std::ranges::any_of(decomposed, lb::isReorderable) || lb::isReorderable(point)) {
                              continue;
                          }
                          for (const char32_t left : contexts) {
                              for (const char32_t right : contexts) {
                                  const auto whole = lb::opportunitiesOf(std::u32string{left} + point + right, lb::Mode::Standard);
                                  const auto split = lb::opportunitiesOf(std::u32string{left} + decomposed + right, lb::Mode::Standard);
                                  Assertions::require(whole.has_value() && split.has_value(), "U+{:04X} was refused", static_cast<std::uint32_t>(point));
                                  const bool beforeAlike = ((*whole)[1] != Opportunity::Prohibited) == ((*split)[1] != Opportunity::Prohibited);
                                  const bool afterAlike  = ((*whole)[2] != Opportunity::Prohibited) == ((*split)[1 + decomposed.size()] != Opportunity::Prohibited);
                                  Assertions::require(beforeAlike && afterAlike, "U+{:04X} breaks differently from its decomposition between U+{:04X} and U+{:04X}",
                                                      static_cast<std::uint32_t>(point), static_cast<std::uint32_t>(left), static_cast<std::uint32_t>(right));
                              }
                          }
                          ++checked;
                      }
                      Assertions::require(checked > 1'000, "only {} decompositions were checked", checked);
                  })
            .Execute();
    }};

const mdux::spec::Register refusals{
    "A text the line breaker cannot answer for is refused, never broken on a guess", "evidence-unit", [] {
        return speclab::Test("linebreak-refusals")
            .Given("texts that are too long, not scalar values, reorderable, or hold a number in full-width digits", [] {})
            .When("each is asked for its opportunities", [] {})
            .Then("none is answered",
                  [] {
                      Assertions::require(!lb::opportunitiesOf(std::u32string(lb::maxTextLength + 1, U'a')).has_value(), "an over-long text was answered");
                      Assertions::require(lb::opportunitiesOf(std::u32string(lb::maxTextLength, U'a')).has_value(), "a text at the bound was refused");
                      Assertions::require(!lb::opportunitiesOf(codes({U'a', static_cast<char32_t>(0xD800)})).has_value(), "a surrogate was answered");
                      Assertions::require(!lb::opportunitiesOf(codes({U'a', static_cast<char32_t>(0x110000)})).has_value(), "a code point past U+10FFFF was answered");
                      // U+035C is a double diacritic with class GL and combining class 233: NFC may move it past another mark.
                      Assertions::require(lb::isReorderable(0x035C) && !lb::opportunitiesOf(codes({U'a', U'͜', U'b'})).has_value(),
                                          "a reorderable mark was answered");
                      Assertions::require(!lb::isReorderable(0x0301) && lb::opportunitiesOf(codes({U'a', U'́', U'b'})).has_value(), "an ordinary mark was refused");
                      // FF11 FULLWIDTH DIGIT ONE is a number the value rule would not recognise.
                      Assertions::require(!lb::opportunitiesOf(codes({U'１', U'２'})).has_value(), "a full-width number was answered");
                      Assertions::require(lb::opportunitiesOf(codes({U'１', U'２'}), lb::Mode::Standard).has_value(), "the standard's answer was refused");
                      const auto empty = lb::opportunitiesOf({});
                      Assertions::require(empty.has_value() && empty->size() == 1, "the empty text has one boundary");
                  })
            .Execute();
    }};

const mdux::spec::Register eastAsianProhibitions{
    "A line never starts with a closing mark, a small kana or a prolonged sound mark, and never ends with an opening one", "evidence-unit", [] {
        return speclab::Test("linebreak-kinsoku")
            .Given("Japanese, Chinese and Korean fixtures written from the class of each character, read by no native reader", [] {})
            .When("they are broken by UAX #14 with CJ resolved to NS", [] {})
            .Then("the line-start and line-end prohibitions hold",
                  [] {
                      using Points = std::vector<std::size_t>;
                      // U+3042 A, U+3044 I, U+3046 U are ID.
                      Assertions::require(breaksOf(codes({U'あ', U'い', U'う'})) == Points{1, 2}, "ideographic characters break between each");
                      // U+3083 SMALL YA is CJ, resolved to NS: it cannot start a line.
                      Assertions::require(breaksOf(codes({U'き', U'ゃ', U'く'})) == Points{2}, "a small kana started a line");
                      // U+30FC KATAKANA-HIRAGANA PROLONGED SOUND MARK is CJ too.
                      Assertions::require(breaksOf(codes({U'カ', U'ー', U'ド'})) == Points{2}, "a prolonged sound mark started a line");
                      // U+3001 IDEOGRAPHIC COMMA and U+3002 IDEOGRAPHIC FULL STOP are CL.
                      Assertions::require(breaksOf(codes({U'あ', U'、', U'い', U'。', U'う'})) == Points{2, 4}, "a comma or full stop started a line");
                      // U+300C LEFT CORNER BRACKET is OP, U+300D RIGHT CORNER BRACKET is CL.
                      Assertions::require(breaksOf(codes({U'あ', U'「', U'い', U'」', U'う'})) == Points{1, 4},
                                          "an opening bracket ended a line or a closing one started one");
                      // U+3005 IDEOGRAPHIC ITERATION MARK is NS.
                      Assertions::require(breaksOf(codes({U'人', U'々', U'人'})) == Points{2}, "an iteration mark started a line");
                      // Chinese: U+FF0C FULLWIDTH COMMA (CL) and U+FF08 FULLWIDTH LEFT PARENTHESIS (OP).
                      Assertions::require(breaksOf(codes({U'血', U'，', U'压', U'（', U'低'})) == Points{2, 3}, "a Chinese comma or bracket was misplaced");
                      // Korean: precomposed syllables (H2, H3) break between each; jamo L V T do not break inside a syllable.
                      Assertions::require(breaksOf(codes({U'한', U'국', U'어'})) == Points{1, 2}, "Hangul syllables break between each");
                      Assertions::require(breaksOf(codes({U'ᄒ', U'ᅡ', U'ᆫ', U'ᄀ', U'ᅮ', U'ᆨ'})) == Points{3}, "a conjoining jamo syllable was split");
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

const mdux::spec::Register numbersAreKeptWithTheirUnitInEastAsianText{
    "No boundary is offered between a number and the unit after the last number of its chain, over adjacent numbers, ranges and decimals", "evidence-unit", [] {
        return speclab::Test("linebreak-number-chains")
            .Given("fixed cases and 4000 texts from a fixed seed", [] {})
            .When("boundaries are computed for the baker", [] {})
            .Then("every boundary inside a number-to-unit range is prohibited",
                  [] {
                      const auto prohibitedAt = [](const std::u32string& text, std::size_t at) {
                          const auto result = lb::opportunitiesOf(text);
                          Assertions::require(result.has_value(), "the text was refused");
                          return (*result)[at] == Opportunity::Prohibited;
                      };
                      for (const std::u32string_view tail : {std::u32string_view{U" 5 10 mg"}, std::u32string_view{U" 5-10 mg"}, std::u32string_view{U" 5 \u2013 10 mg"},
                                                             std::u32string_view{U" 120/80 mmHg"}, std::u32string_view{U" 1,5 2.5 mg"}, std::u32string_view{U" -5 +10 mg"},
                                                             std::u32string_view{U" 36 37 \u2103"}}) {
                          const std::u32string text = U"\u8840" + std::u32string{tail};
                          const auto           ranges = protectedRanges(text, [](std::u32string_view) { return true; });
                          Assertions::require(!ranges.empty(), "the oracle found a number and a unit");
                          for (const Protected& range : ranges) {
                              for (std::size_t at = range.first + 1; at < range.last; ++at) {
                                  Assertions::require(prohibitedAt(text, at), "fixed case: boundary {} separates a number from its unit", at);
                              }
                          }
                      }
                      // The one wide token is a word of its own, never a unit, so the oracle only counts a unit the module also reads as one.
                      const std::vector<std::u32string> words{U"5", U"10", U"36.6", U"120/80", U"1,5", U"-3", U"5-10", U"mg", U"mmHg", U"%", U"\u2013", U"-", U"\u2103"};
                      std::uint32_t state = 20260612;
                      for (int n = 0; n < 4000; ++n) {
                          const std::u32string text = randomText(state, U"\u8840", words);
                          for (const Protected& range : protectedRanges(text, [](std::u32string_view) { return true; })) {
                              for (std::size_t at = range.first + 1; at < range.last && at < text.size(); ++at) {
                                  Assertions::require(prohibitedAt(text, at), "random text {}: boundary {} separates a number from its unit", n, at);
                              }
                          }
                      }
                  })
            .Execute();
    }};

const mdux::spec::Register valueRunsAcrossSeparators{
    "A value is kept with its unit across several spaces, a tab and the Unicode space separators", "evidence-unit", [] {
        return speclab::Test("linebreak-value-separators")
            .Given("East Asian text holding 5 and mg with different separators between them", [] {})
            .When("boundaries are computed for the baker", [] {})
            .Then("none is offered between the value and its unit",
                  [] {
                      for (const std::u32string_view between : {std::u32string_view{U"   "}, std::u32string_view{U"\t"}, std::u32string_view{U"\u00A0"},
                                                                std::u32string_view{U"\u202F"}, std::u32string_view{U"\u2009"}, std::u32string_view{U" \u2009 "}}) {
                          const std::u32string text   = U"\u8840 5" + std::u32string{between} + U"mg \u9AD8";
                          const auto           result = lb::opportunitiesOf(text);
                          Assertions::require(result.has_value(), "the text was refused");
                          const std::size_t valueEnd = 3 + between.size() + 2;  // index after "g"
                          for (std::size_t boundary = 3; boundary < valueEnd; ++boundary) {
                              Assertions::require((*result)[boundary] == Opportunity::Prohibited,
                                                  "a boundary between a value and its unit was offered at {} of {} separators", boundary, between.size());
                          }
                      }
                  })
            .Execute();
    }};

const mdux::spec::Register valueRuns{
    "No boundary is offered inside a value and its unit, and a break next to one is", "evidence-unit", [] {
        return speclab::Test("linebreak-value-runs")
            .Given("East Asian text with a reading beside it", [] {})
            .When("it is broken with and without the protection of value-unit runs", [] {})
            .Then("the protection removes the boundaries inside the run and none outside it",
                  [] {
                      using Points = std::vector<std::size_t>;
                      // "Blood pressure 120 mmHg is high": the space before mmHg is a break the standard allows.
                      const std::u32string reading = U"血圧 120 mmHg 高";
                      const auto           bare    = lb::opportunitiesOf(reading, lb::Mode::Standard);
                      Assertions::require(bare.has_value() && (*bare)[7] != Opportunity::Prohibited, "the standard offers no break between the value and its unit");
                      const auto protectedAt = [&](std::size_t at) { return (*lb::opportunitiesOf(reading))[at] != Opportunity::Prohibited; };
                      Assertions::require(protectedAt(3), "a break before the value was withheld");
                      Assertions::require(!protectedAt(4) && !protectedAt(5) && !protectedAt(6) && !protectedAt(7) && !protectedAt(8) && !protectedAt(9) && !protectedAt(10),
                                          "a break inside the value or between it and its unit was offered");
                      Assertions::require(protectedAt(12), "a break after the unit was withheld");
                      Assertions::require(!protectedAt(11), "a break before the space after the unit was offered");
                      // 36.6 degrees C, 98 %, and 120/80 mmHg.
                      Assertions::require(breaksOf(U"体温 36.6 °C") == Points{1, 3}, "a temperature was split");
                      Assertions::require(breaksOf(U"酸素 98 %") == Points{1, 3}, "a percentage was split");
                      Assertions::require(breaksOf(U"120/80 mmHg と血圧") == Points{12, 13, 14}, "a pressure was split or the text after it glued");
                      // A unit symbol of East Asian width is kept with its value, across a space or beside it.
                      Assertions::require(breaksOf(U"体温 36 ℃ 高") == Points{1, 3, 8}, "a value was parted from its degree sign");
                      Assertions::require(breaksOf(U"長さ 5 ㎜ 以下") == Points{1, 3, 7, 8}, "a value was parted from a squared unit");
                      Assertions::require(breaksOf(U"酸素 98 ％ 以下") == Points{1, 3, 8, 9}, "a value was parted from a full-width percent sign");
                      Assertions::require(breaksOf(U"長さ 5㎜ 以下") == Points{1, 3, 6, 7}, "a value was parted from a squared unit written against it");
                      // Not recognised, and said so in ADR-089: a counter written in ideographs after a space may be parted from its value.
                      Assertions::require(breaksOf(U"体温 36 度") == Points{1, 3, 6}, "an ideographic counter was protected without being designed");
                      // A word with no digit, and a unit with no value beside it, are not protected.
                      Assertions::require(breaksOf(U"あ mL/min") == Points{2, 5}, "a unit with no value was protected or a slash broke differently");
                  })
            .Execute();
    }};

const mdux::spec::Register scriptsKeepTheirRule{
    "No character of the Latin, Greek, Cyrillic, Hebrew or Arabic repertoire is East Asian, so those strings keep their rule", "evidence-unit", [] {
        return speclab::Test("linebreak-scripts-unchanged")
            .Given("the blocks the baker draws, a superset of its repertoires", [] {})
            .When("each code point is asked whether it selects the East Asian rule", [] {})
            .Then("none does",
                  [] {
                      for (const auto& [first, last] : {std::pair<char32_t, char32_t>{0x20, 0x2FF}, {0x370, 0x52F}, {0x590, 0x6FF}, {0x1E00, 0x1EFF}, {0x2000, 0x206F}}) {
                          for (char32_t point = first; point <= last; ++point) {
                              Assertions::require(!lb::isEastAsian(point), "U+{:04X} selects the East Asian rule", static_cast<std::uint32_t>(point));
                          }
                      }
                      Assertions::require(lb::isEastAsian(U'人') && lb::isEastAsian(U'あ') && lb::isEastAsian(U'한') && lb::isEastAsian(U'（'),
                                          "Han, kana, Hangul and full-width forms do not select it");
                      // The rule the baker published for Latin text is unchanged: a space or a hyphen before a letter.
                      const std::u32string      latin = U"ab cd-ef";
                      const std::vector<std::int32_t> advances(latin.size(), 10);
                      const auto broken = bake::breakByAdvance(latin, advances, 30, 12);
                      Assertions::require(broken.stop == bake::BreakStop::None && broken.lines.size() == 3, "Latin text no longer breaks at spaces and hyphens");
                  })
            .Execute();
    }};

const mdux::spec::Register bakerBreaksEastAsianText{
    "The baker breaks East Asian text at UAX #14 opportunities and refuses what it cannot answer for", "evidence-unit", [] {
        return speclab::Test("linebreak-baker")
            .Given("ten pixels a character and a line of thirty", [] {})
            .When("East Asian text is broken by breakByAdvance", [] {})
            .Then("the lines respect the prohibitions, and a run wider than the line, a hard break or a full-width number stops the bake",
                  [] {
                      const auto lineOf = [](std::u32string_view text, std::int32_t width) {
                          const std::vector<std::int32_t> advances(text.size(), 10);
                          return bake::breakByAdvance(text, advances, width, 12);
                      };
                      // Five ideographs and a full stop: the stop cannot start the second line, so the fifth character goes with it.
                      const auto lines = lineOf(U"血圧が高い。", 40);
                      Assertions::require(lines.stop == bake::BreakStop::None && lines.lines.size() == 2, "the lines were not two");
                      Assertions::require(lines.lines[0].end == 4 && lines.lines[1].start == 4 && lines.lines[1].end == 6, "the full stop started a line or was dropped");
                      // A character, a space, then a value and its unit of eight characters, which never part.
                      const auto together = lineOf(U"血 120 mmHg", 80);
                      Assertions::require(together.stop == bake::BreakStop::None && together.lines.size() == 2 && together.lines[1].start == 2 && together.lines[1].end == 10,
                                          "the value was split or the text was not broken before it");
                      const auto oneLine = lineOf(U"血 120 mmHg", 100);
                      Assertions::require(oneLine.stop == bake::BreakStop::None && oneLine.lines.size() == 1, "the text did not fit on one line");
                      Assertions::require(lineOf(U"血 120 mmHg", 79).stop == bake::BreakStop::WordTooWide, "a value wider than the line was split");
                      for (const std::u32string_view text : std::initializer_list<std::u32string_view>{U"血圧\n", U"\n血圧", U"\n血", U"血\r\n圧", U"血圧\u2028", U"血圧\u0085", U"血圧\u000B", U"血圧\u000C", U"血圧\u2029"}) {
                          Assertions::require(lineOf(text, 40).stop == bake::BreakStop::Refused, "a hard break in a wrapped string was accepted: {} characters", text.size());
                      }
                      Assertions::require(lineOf(U"", 40).stop == bake::BreakStop::None, "the empty string was refused");
                      Assertions::require(lineOf(U"血\n圧", 40).stop == bake::BreakStop::Refused, "a hard break in a wrapped string was accepted");
                      Assertions::require(lineOf(U"血 １２", 40).stop == bake::BreakStop::Refused, "a full-width number was accepted");
                      Assertions::require(lineOf(U" 血", 40).stop == bake::BreakStop::LeadingSpace, "a leading space was accepted");
                  })
            .Execute();
    }};

}  // namespace
