// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/text
// Role: The bidirectional algorithm against the Unicode conformance files, and the clinical right-to-left corpus (#498).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker
// Compliance: ADR-052 Bidirectional text resolved at bake time
// LLM: Both files under tests/text/unicode-16.0.0/ are run whole, no case excluded. The expected visual orders of the
//      clinical corpus are written by hand; tests/vectors/bidi-review.md records that no native reader has read them.

import std;
import speclab;
import mdux.font.schema;
import mdux.text.schema;
import mdux.tools.bidi;
import mdux.tools.cli;
import mdux.tools.textbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace bidi = mdux::tools::bidi;
namespace bake = mdux::tools::textbake;
namespace cli  = mdux::tools::cli;

[[nodiscard]] std::vector<std::string> linesOf(std::string_view file) {
    const std::filesystem::path path = std::filesystem::path{MDUX_REPO_ROOT} / "tests/text/unicode-16.0.0" / file;
    std::ifstream               in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.front() != '#') {
            lines.push_back(std::move(line));
        }
    }
    return lines;
}

[[nodiscard]] std::vector<std::string> fields(std::string_view line, char separator) {
    std::vector<std::string> result;
    std::string              current;
    for (const char c : line) {
        const bool end = separator == ' ' ? c == ' ' || c == '\t' : c == separator;
        if (!end) {
            current.push_back(c);
        } else if (separator != ' ' || !current.empty()) {
            result.push_back(std::exchange(current, {}));
        }
    }
    if (separator != ' ' || !current.empty()) {
        result.push_back(current);
    }
    return result;
}

[[nodiscard]] unsigned number(std::string_view text, int base = 10) {
    unsigned value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value, base);
    return value;
}

[[nodiscard]] bidi::Class classNamed(std::string_view name) {
    constexpr std::array<std::string_view, 23> names{"L",   "R",   "AL",  "EN",  "ES",  "ET",  "AN",  "CS",  "NSM", "BN",  "B",  "S",
                                                     "WS",  "ON",  "LRE", "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI"};
    const auto found = std::ranges::find(names, name);
    Assertions::require(found != names.end(), "unknown bidi class '{}'", name);
    return static_cast<bidi::Class>(found - names.begin());
}

/// Whether the line's levels and visual order are what the file states: `x` marks a character rule X9 removed.
[[nodiscard]] bool agrees(const bidi::Paragraph& paragraph, const std::vector<std::string>& levels, const std::vector<std::string>& order) {
    const bidi::Line line = bidi::reorder(paragraph, 0, paragraph.levels.size());
    if (levels.size() != line.levels.size() || order.size() != line.order.size()) {
        return false;
    }
    for (std::size_t i = 0; i < levels.size(); ++i) {
        if (levels[i] == "x" ? !paragraph.removed[i] : paragraph.removed[i] || number(levels[i]) != line.levels[i]) {
            return false;
        }
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (number(order[i]) != line.order[i]) {
            return false;
        }
    }
    return true;
}

const mdux::spec::Register bidiTest{
    "Every case of BidiTest.txt resolves to its levels and visual order", "evidence-unit", [] {
        return speclab::Test("bidi-conformance-classes")
            .Given("tests/text/unicode-16.0.0/BidiTest.txt", [] {})
            .When("each class sequence is resolved in each direction it names", [] {})
            .Then("no case differs",
                  [] {
                      std::vector<std::string> levels;
                      std::vector<std::string> order;
                      std::size_t              cases  = 0;
                      std::size_t              wrong  = 0;
                      std::string              first;
                      for (const std::string& line : linesOf("BidiTest.txt")) {
                          if (line.starts_with("@Levels:")) {
                              levels = fields(std::string_view{line}.substr(8), ' ');
                              continue;
                          }
                          if (line.starts_with("@Reorder:")) {
                              order = fields(std::string_view{line}.substr(9), ' ');
                              continue;
                          }
                          if (line.front() == '@') {
                              continue;
                          }
                          const auto               parts = fields(line, ';');
                          std::vector<bidi::Class> classes;
                          for (const std::string& name : fields(parts.at(0), ' ')) {
                              classes.push_back(classNamed(name));
                          }
                          const unsigned directions = number(fields(parts.at(1), ' ').at(0), 16);
                          for (const auto& [bit, level] : {std::pair{1U, std::optional<std::uint8_t>{}},
                                                           std::pair{2U, std::optional<std::uint8_t>{0}},
                                                           std::pair{4U, std::optional<std::uint8_t>{1}}}) {
                              if ((directions & bit) == 0) {
                                  continue;
                              }
                              ++cases;
                              if (!agrees(bidi::resolve(classes, {}, level), levels, order)) {
                                  if (wrong++ == 0) {
                                      first = std::format("{} (direction bit {})", line, bit);
                                  }
                              }
                          }
                      }
                      Assertions::require(cases > 700'000, "only {} cases were read", cases);
                      Assertions::require(wrong == 0, "{} of {} cases differ, the first: {}", wrong, cases, first);
                  })
            .Execute();
    }};

const mdux::spec::Register bidiCharacterTest{
    "Every case of BidiCharacterTest.txt resolves to its levels and visual order", "evidence-unit", [] {
        return speclab::Test("bidi-conformance-characters")
            .Given("tests/text/unicode-16.0.0/BidiCharacterTest.txt", [] {})
            .When("each character sequence is resolved in its direction", [] {})
            .Then("no case differs",
                  [] {
                      std::size_t cases = 0;
                      std::size_t wrong = 0;
                      std::string first;
                      for (const std::string& line : linesOf("BidiCharacterTest.txt")) {
                          const auto               parts = fields(line, ';');
                          std::vector<char32_t>    points;
                          std::vector<bidi::Class> classes;
                          for (const std::string& code : fields(parts.at(0), ' ')) {
                              points.push_back(static_cast<char32_t>(number(code, 16)));
                              classes.push_back(bidi::classOf(points.back()));
                          }
                          const unsigned                    direction = number(parts.at(1));
                          const std::optional<std::uint8_t> level =
                              direction == 2 ? std::optional<std::uint8_t>{} : std::optional<std::uint8_t>{static_cast<std::uint8_t>(direction)};
                          const auto paragraph = bidi::resolve(classes, points, level);
                          ++cases;
                          if (paragraph.level != number(parts.at(2)) || !agrees(paragraph, fields(parts.at(3), ' '), fields(parts.at(4), ' '))) {
                              if (wrong++ == 0) {
                                  first = line;
                              }
                          }
                      }
                      Assertions::require(cases > 90'000, "only {} cases were read", cases);
                      Assertions::require(wrong == 0, "{} of {} cases differ, the first: {}", wrong, cases, first);
                  })
            .Execute();
    }};

/// A string of a right-to-left locale and what it must look like, read left to right.
struct Reading {
    std::u32string_view logical;
    std::u32string_view visual;
};

// Hebrew, then Arabic. The Arabic cases check order only; the joined forms are tested in JoiningTests.cpp and the bake tests (ADR-088).
constexpr std::array<Reading, 12> corpus{{
    {U"לחץ דם 120/80 mmHg", U"120/80 mmHg םד ץחל"},
    {U"מנה: 5 mg", U"5 mg :הנמ"},
    {U"מיטה 4B בחדר ICU-2.", U".ICU-2 רדחב 4B הטימ"},
    {U"חום 37.5 °C", U"37.5 °C םוח"},
    {U"ריווי (SpO2 98 %)", U"(SpO2 98 %) יוויר"},
    {U"הפרש -3 mmol/L", U"-3 mmol/L שרפה"},
    {U"טווח 60 - 100 bpm תקין", U"ןיקת 60 - 100 bpm חווט"},
    {U"(ידני) 12", U"12 (ינדי)"},
    {U"קצב 2.5 mL/h, מנה 10 µg", U"10 µg הנמ ,2.5 mL/h בצק"},
    {U"ضغط 120/80 mmHg", U"120/80 mmHg طغض"},
    {U"جرعة 5 mg", U"5 mg ةعرج"},
    {U"سرير 12.", U".12 ريرس"},
}};

[[nodiscard]] std::u32string visualOf(std::u32string_view logical) {
    const auto text = bidi::RightToLeft::of(logical);
    Assertions::require(text.has_value(), "a corpus string cannot be laid out");
    std::u32string visual;
    for (const bidi::Visual& glyph : text->line(0, logical.size())) {
        Assertions::require(!glyph.mirrorless, "a corpus string needs a mirrored glyph that does not exist");
        visual.push_back(glyph.point);
    }
    return visual;
}

const mdux::spec::Register clinicalCorpus{
    "Values and units inside Hebrew and Arabic text keep their order and stay in one piece", "evidence-unit", [] {
        return speclab::Test("bidi-clinical-corpus")
            .Given("clinical strings of right-to-left text", [] {})
            .When("each is laid out right to left", [] {})
            .Then("the visual order is the written one",
                  [] {
                      mdux::spec::Checks checks;
                      for (std::size_t i = 0; i < corpus.size(); ++i) {
                          checks.expect(visualOf(corpus[i].logical) == corpus[i].visual, std::format("corpus case {}", i));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register islandRules{
    "A value, its unit and its signs are one island, and a bracket pair is never split", "evidence-unit", [] {
        return speclab::Test("bidi-islands")
            .Given("strings mixing directions", [] {})
            .When("their islands are taken", [] {})
            .Then("each is the whole value, or the string is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         one = [](std::u32string_view text) {
                          const auto islands = bidi::islandsOf(text);
                          return islands.has_value() && islands->size() == 1
                                     ? std::u32string{text.substr(islands->front().begin, islands->front().end - islands->front().begin)}
                                     : std::u32string{};
                      };
                      checks.expect(one(U"א 120/80 mmHg ב") == U"120/80 mmHg", "value and unit");
                      checks.expect(one(U"א +5 % ב") == U"+5 %", "sign and spaced percent");
                      checks.expect(one(U"א $12.50 ב") == U"$12.50", "currency");
                      checks.expect(one(U"א 120 (80) ב") == U"120 (80)", "bracket closed inside");
                      checks.expect(one(U"א (5) mg ב") == U"(5) mg", "bracket opened before");
                      checks.expect(one(U"(א 5)") == U"5", "brackets around right-to-left text stay outside");
                      checks.expect(one(U"א (5 א)") == U"5", "a pair around mixed text stays outside the island");
                      checks.expect(!bidi::islandsOf(U"5 (mg א)").has_value(), "a pair that straddles an island is refused");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// The baker over a right-to-left locale. No locale is approved by this: the font package is a fixture baked here.
// ---------------------------------------------------------------------------

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// A repository holding DejaVu Sans baked with ASCII and Hebrew for he-IL.
[[nodiscard]] const std::filesystem::path& hebrewRoot() {
    static const std::filesystem::path root = [] {
        std::random_device          seed;
        const std::filesystem::path made = std::filesystem::temp_directory_path() / std::format("mdux-bidi-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(made / "recipes/font/dejavu-ui");
        std::filesystem::copy_file(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/dejavu-ui/DejaVuSans.ttf",
                                   made / "recipes/font/dejavu-ui/DejaVuSans.ttf");
        const std::string text =
            "[package]\nid = \"hebrew\"\nsource = \"recipes/font/dejavu-ui/DejaVuSans.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n\n"
            "[atlas]\npageWidth = 256\npageHeight = 256\nmaxPages = 4\n\n[locales]\nids = [\"he-IL\", \"en-US\"]\n\n"
            "[charset]\nnames = [\"ascii\", \"hebrew\"]\nfirstCodePoints = [32, 1488]\nlastCodePoints = [126, 1514]\n";
        std::vector<cli::Diagnostic> diagnostics;
        const auto                   recipe = bake::parseRecipe(text, "hebrew.toml", diagnostics);
        Assertions::require(recipe.has_value(), "the fixture font recipe parses");
        const auto outputs = bake::run(*recipe, "hebrew.toml", std::as_bytes(std::span{text.data(), text.size()}), made, diagnostics);
        Assertions::require(outputs.has_value() && bake::write(*outputs, made / "generated/font/hebrew", diagnostics),
                            "the fixture font bakes: {}", diagnostics.empty() ? "" : diagnostics.front().message);
        return made;
    }();
    return root;
}

[[nodiscard]] std::string escaped(std::u32string_view value) {
    std::string out;
    for (const char32_t point : value) {
        out += std::format("\\u{:04X}", static_cast<std::uint32_t>(point));
    }
    return out;
}

constexpr std::string_view digits = "\n[numberFormat]\ndecimal = \".\"\ngroup = \",\"\nminus = \"-\"\nzeroDigit = \"0\"\n";

struct Baked {
    std::optional<bake::BakeOutputs> outputs;
    std::string                      code;
};

[[nodiscard]] Baked bakeText(std::string_view locale, std::u32string_view value, std::string_view extra = digits) {
    const std::string text = std::format(
        "[package]\nid = \"rtl\"\natlas = \"hebrew\"\nlocale = \"{}\"\nfont = \"generated/font/hebrew/package.json\"\n"
        "sidecar = \"runs.bin\"\n\n[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n{}",
        locale, escaped(value), extra);
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   recipe = bake::parseRecipe(text, "rtl.toml", diagnostics);
    Assertions::require(recipe.has_value(), "the fixture recipe parses: {}", diagnostics.empty() ? "" : diagnostics.front().message);
    Baked result;
    result.outputs = bake::run(*recipe, "rtl.toml", std::as_bytes(std::span{text.data(), text.size()}), hebrewRoot(), diagnostics);
    result.code    = diagnostics.empty() ? "" : diagnostics.front().code;
    return result;
}

struct Placed {
    char32_t     point;
    std::int32_t x;
    std::int32_t y;
};

/// The glyphs of one run of a bake, in the order they stand on the line.
[[nodiscard]] std::vector<Placed> glyphsOf(const bake::BakeOutputs& outputs, std::string_view id) {
    const auto font    = mdux::font::FontPackage::parse(slurp(hebrewRoot() / "generated/font/hebrew/package.json"));
    const auto package = mdux::text::TextPackage::parse(outputs.packageJson);
    Assertions::require(font.has_value() && package.has_value(), "the packages parse");
    const mdux::text::TextRun* run = package->find(id);
    Assertions::require(run != nullptr, "no run '{}'", id);
    const auto word = [&outputs](std::size_t at) {
        return static_cast<std::uint16_t>(std::to_integer<unsigned>(outputs.sidecar[at])
                                          | (std::to_integer<unsigned>(outputs.sidecar[at + 1]) << 8));
    };
    std::vector<Placed> result;
    for (std::size_t at = run->byteOffset; at < run->byteEnd(); at += 6) {
        result.push_back({font->glyphs.at(word(at)).codePoint, std::bit_cast<std::int16_t>(word(at + 2)),
                          std::bit_cast<std::int16_t>(word(at + 4))});
    }
    std::ranges::stable_sort(result, {}, [](const Placed& glyph) { return std::pair{glyph.y, glyph.x}; });
    return result;
}

[[nodiscard]] std::u32string read(const std::vector<Placed>& glyphs) {
    std::u32string out;
    for (const Placed& glyph : glyphs) {
        out.push_back(glyph.point);
    }
    return out;
}

const mdux::spec::Register hebrewBake{
    "A Hebrew string bakes with its value and unit as one left-to-right piece, and the package records its direction", "evidence-unit", [] {
        return speclab::Test("bidi-hebrew-bake")
            .Given("a Hebrew string holding 120/80 mmHg", [] {})
            .When("it is baked for he-IL", [] {})
            .Then("the glyphs stand in the corpus order, brackets mirrored, and the direction is refused if it disagrees with the locale",
                  [] {
                      mdux::spec::Checks checks;
                      const Baked        baked = bakeText("he-IL", corpus[0].logical);
                      Assertions::require(baked.outputs.has_value(), "the string bakes, not {}", baked.code);
                      const std::vector<Placed> glyphs = glyphsOf(*baked.outputs, "K");
                      checks.expect(read(glyphs) == corpus[0].visual, "visual order");

                      const Baked bracketed = bakeText("he-IL", corpus[7].logical);
                      Assertions::require(bracketed.outputs.has_value(), "the bracketed string bakes, not {}", bracketed.code);
                      checks.expect(read(glyphsOf(*bracketed.outputs, "K")) == corpus[7].visual, "mirrored brackets");

                      auto package = mdux::text::TextPackage::parse(baked.outputs->packageJson);
                      Assertions::require(package.has_value(), "the package parses");
                      checks.expect(package->direction == "rtl", "direction recorded");
                      checks.expect(package->canonicalSha256().has_value()
                                        && baked.outputs->packageJson.find("\"direction\": \"rtl\"") != std::string::npos,
                                    "direction written");
                      auto wrong = *package;
                      wrong.direction.clear();
                      checks.expect(!wrong.validate().has_value() && wrong.validate().error() == mdux::text::SchemaError::DirectionMismatch,
                                    "a right-to-left locale without a direction");
                      wrong        = *package;
                      wrong.locale = "en-US";
                      checks.expect(!wrong.validate().has_value() && wrong.validate().error() == mdux::text::SchemaError::DirectionMismatch,
                                    "a left-to-right locale with one");
                      checks.expect(mdux::text::isRightToLeftLocale("az-Arab-IR") && !mdux::text::isRightToLeftLocale("ar-Latn")
                                        && !mdux::text::isRightToLeftLocale("fr-FR") && mdux::text::isRightToLeftLocale("HE-il")
                                        && mdux::text::isRightToLeftLocale("he-hebr-IL") && mdux::text::isRightToLeftLocale("AZ-ARAB") && mdux::text::isRightToLeftLocale("he-1901"),
                                    "the script subtag decides before the language");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register bidiRefusals{
    "Right-to-left text the baker cannot draw faithfully is refused with its code", "evidence-unit", [] {
        return speclab::Test("bidi-refusals")
            .Given("strings that would be reordered, split or silently changed", [] {})
            .When("each is baked", [] {})
            .Then("none bakes",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&checks](const Baked& baked, std::string_view code, std::string_view what) {
                          checks.expect(!baked.outputs.has_value() && baked.code == code, std::format("{}: {}", what, baked.code));
                      };
                      refused(bakeText("en-US", U"א"), "TXT026", "Hebrew in a left-to-right locale");
                      refused(bakeText("he-IL", U"א \u202E120"), "TXT026", "a directional override");
                      refused(bakeText("he-IL", U"אָ"), "TXT024", "a Hebrew point the face does not draw (ADR-088 draws it when it does)");
                      refused(bakeText("he-IL", U"א", ""), "TXT050", "no digit decision");
                      refused(bakeText("he-IL", U"5 (mg א)"), "TXT049", "a split bracket pair");
                      const std::string wrap = std::format("\n[wrap]\nkeys = [\"K\"]\nmaxWidths = [70]\nlineAdvance = 20\n{}", digits);
                      refused(bakeText("he-IL", U"מנה 120/80 mmHg", wrap), "TXT048", "a break between a value and its unit");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register wrappedHebrew{
    "The lines of a wrapped Hebrew string share their right edge", "evidence-unit", [] {
        return speclab::Test("bidi-wrapped")
            .Given("a Hebrew paragraph wider than its box", [] {})
            .When("it is baked for he-IL", [] {})
            .Then("each line is reordered on its own and ends at the same x",
                  [] {
                      const std::string wrap = std::format("\n[wrap]\nkeys = [\"K\"]\nmaxWidths = [90]\nlineAdvance = 20\n{}", digits);
                      const Baked       baked = bakeText("he-IL", U"אבגדה והזחטי 120 כלמנס עפצקר", wrap);
                      Assertions::require(baked.outputs.has_value(), "the paragraph bakes, not {}", baked.code);
                      std::map<std::int32_t, std::int32_t> rightmost;
                      for (const Placed& glyph : glyphsOf(*baked.outputs, "K")) {
                          rightmost[glyph.y] = std::max(rightmost[glyph.y], glyph.x);
                      }
                      Assertions::require(rightmost.size() >= 2, "the paragraph wraps");
                      for (const auto& [y, x] : rightmost) {
                          // The rightmost glyph of each line starts within one wide advance of the others.
                          Assertions::require(std::abs(x - rightmost.begin()->second) <= 8, "line {} ends at {}", y, x);
                      }
                  })
            .Execute();
    }};

const mdux::spec::Register hebrewMessage{
    "A message slot in Hebrew is placed where the reading order puts it, with its unit beside it", "evidence-unit", [] {
        return speclab::Test("bidi-message")
            .Given("a parameterised message with a number slot, a unit written after it and a word slot", [] {})
            .When("it is baked for he-IL", [] {})
            .Then("the number stands left of its unit and of the Hebrew, and the word at the far left",
                  [] {
                      const std::string extra = std::format(
                          "\n[messages]\nkeys = [\"M\"]\nforms = [\"other\"]\nvalues = [\"{}\"]\n"
                          "\n[slots]\nmessages = [\"M\", \"M\"]\nnames = [\"rate\", \"fluid\"]\nkinds = [\"number\", \"variant\"]\n"
                          "patterns = [\"##.#\", \"\"]\nunits = [\"\", \"\"]\nwords = [\"\", \"{}|{}\"]\n{}",
                          escaped(U"קצב {rate} mg של {fluid}"), "\\u05DE\\u05DC\\u05D7", "\\u05D2\\u05DC\\u05D5\\u05E7\\u05D5\\u05D6", digits);
                      const Baked baked = bakeText("he-IL", U"א", extra);
                      Assertions::require(baked.outputs.has_value(), "the message bakes, not {}", baked.code);
                      const auto package = mdux::text::TextPackage::parse(baked.outputs->packageJson);
                      Assertions::require(package.has_value() && package->messages.size() == 1, "one message");
                      const auto& form = package->messages.front().forms.front();
                      // Reading order: Hebrew, the number, " mg ..." and the word.
                      Assertions::require(form.size() == 4 && form[1].slot == 0 && form[3].slot == 1, "four segments, in reading order");
                      const std::vector<Placed> head = glyphsOf(*baked.outputs, form[0].run);
                      const std::vector<Placed> tail = glyphsOf(*baked.outputs, form[2].run);
                      const auto                unit = std::ranges::find(tail, U'm', &Placed::point);
                      const std::vector<Placed> word = glyphsOf(*baked.outputs, form[3].variantRuns.front());
                      mdux::spec::Checks        checks;
                      checks.expect(unit != tail.end() && static_cast<std::int32_t>(form[1].x) < unit->x, "number left of its unit");
                      checks.expect(unit != tail.end() && unit->x < head.front().x, "value and unit left of the Hebrew that introduces them");
                      checks.expect(word.back().x < static_cast<std::int32_t>(form[1].x), "the word slot at the far left");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register mirroredSubset{
    "A subset font asks for a mirrored glyph only where the string draws one", "evidence-unit", [] {
        return speclab::Test("bidi-subset")
            .Given("a subset font and a right-to-left string holding '<' inside a value", [] {})
            .When("the font is baked without '>'", [] {})
            .Then("it bakes",
                  [] {
                      const std::filesystem::path& root = hebrewRoot();
                      const std::string            strings = std::format(
                          "[package]\nid = \"less\"\natlas = \"narrow\"\nlocale = \"he-IL\"\nfont = \"generated/font/narrow/package.json\"\n"
                          "sidecar = \"runs.bin\"\n\n[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n{}",
                          escaped(U"א 50 < 100"), digits);
                      std::ofstream{root / "less.toml", std::ios::binary} << strings;
                      const std::string font =
                          "[package]\nid = \"narrow\"\nsource = \"recipes/font/dejavu-ui/DejaVuSans.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n\n"
                          "[atlas]\npageWidth = 256\npageHeight = 256\nmaxPages = 4\n\n[locales]\nids = [\"he-IL\"]\n\n"
                          "[charset]\nnames = [\"to-equals\", \"hebrew\"]\nfirstCodePoints = [32, 1488]\nlastCodePoints = [61, 1514]\n\n"
                          "[subset]\ntexts = [\"less.toml\"]\nnames = [\"space\"]\nfirstCodePoints = [32]\nlastCodePoints = [32]\n";
                      std::vector<cli::Diagnostic> diagnostics;
                      const auto                   recipe = bake::parseRecipe(font, "narrow.toml", diagnostics);
                      Assertions::require(recipe.has_value(), "the narrow recipe parses");
                      const auto outputs = bake::run(*recipe, "narrow.toml", std::as_bytes(std::span{font.data(), font.size()}), root, diagnostics);
                      Assertions::require(outputs.has_value(), "the narrow font bakes: {}", diagnostics.empty() ? "" : diagnostics.front().message);
                  })
            .Execute();
    }};

}  // namespace
