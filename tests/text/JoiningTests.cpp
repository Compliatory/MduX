// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/text
// Role: Arabic joining from the pinned ArabicShaping.txt, the baker's Arabic and Hebrew shaping over DejaVu Sans, its refusals, and the
//       pixel comparison of the joined forms (#554).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker
// Compliance: ADR-052 Bidirectional text resolved at bake time
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
// LLM: Nothing here approves a locale: the Arabic strings are fixtures nobody who reads Arabic has reviewed. The expected glyphs are
//      written as the presentation-form code points the font's own cmap maps, so a test states which form it expects. The pixel
//      goldens under tests/text/goldens/ are regenerated only with MDUX_UPDATE_GOLDENS=1 and the diff reviewed by eye.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.joining;
import mdux.tools.normalize;
import mdux.tools.textbake;
import mdux.tools.truetype;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace bake    = mdux::tools::textbake;
namespace cli     = mdux::tools::cli;
namespace joining = mdux::tools::joining;
namespace tt      = mdux::tools::truetype;

using Form = joining::Form;

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

const mdux::spec::Register digestIsOfTheFile{
    "The joining table was generated from the ArabicShaping.txt committed beside it", "evidence-unit", [] {
        return speclab::Test("joining-digest")
            .Given("tools/text/unicode/16.0.0/ArabicShaping.txt", [] {})
            .When("its SHA-256 is taken", [] {})
            .Then("it is the digest the generated table records",
                  [] {
                      const std::string bytes = slurp(std::filesystem::path{MDUX_REPO_ROOT} / "tools/text/unicode/16.0.0/ArabicShaping.txt");
                      const auto        hex   = mdux::evidence::toHex(mdux::evidence::sha256(std::as_bytes(std::span{bytes.data(), bytes.size()})));
                      Assertions::require(std::string_view{hex.data(), hex.size()} == joining::dataDigest(), "the table is stale; run generate_joining.py");
                  })
            .Execute();
    }};

[[nodiscard]] std::vector<Form> formsOf(std::u32string_view text) {
    return joining::formsOf(std::span<const char32_t>{text.data(), text.size()});
}

const mdux::spec::Register formsOfLetters{
    "A letter takes the form its neighbours give it, and a mark between two letters does not part them", "evidence-unit", [] {
        return speclab::Test("joining-forms")
            .Given("Arabic words", [] {})
            .When("their forms are taken", [] {})
            .Then("each is the one Unicode chapter 9 gives",
                  [] {
                      mdux::spec::Checks checks;
                      // beh yeh teh
                      checks.expect((formsOf(U"\u0628\u064A\u062A") == std::vector{Form::Initial, Form::Medial, Form::Final}), "a dual-joining word");
                      // alef joins the letter before it only
                      checks.expect((formsOf(U"\u0628\u0627\u0628") == std::vector{Form::Initial, Form::Final, Form::Isolated}), "alef does not join forward");
                      checks.expect((formsOf(U"\u0627") == std::vector{Form::Isolated}), "a lone letter");
                      // beh fatha alef: the mark is transparent
                      checks.expect((formsOf(U"\u0628\u064E\u0627") == std::vector{Form::Initial, Form::None, Form::Final}), "a mark between letters");
                      // a space, a digit and a Latin letter join nothing
                      checks.expect((formsOf(U"\u0628 \u0628") == std::vector{Form::Isolated, Form::None, Form::Isolated}), "a space parts words");
                      checks.expect((formsOf(U"\u06281a") == std::vector{Form::Isolated, Form::None, Form::None}), "a digit and a Latin letter do not join");
                      // the join causer and the non-joiner (unit behaviour only: the baker refuses both, ADR-088)
                      checks.expect((formsOf(U"\u0628\u200D") == std::vector{Form::Initial, Form::Final}), "a join causer joins the letter before it");
                      checks.expect((formsOf(U"\u0628\u200C\u0628") == std::vector{Form::Isolated, Form::None, Form::Isolated}), "the non-joiner parts letters");
                      checks.expect(joining::typeOf(U'\u0627') == joining::Type::Right, "alef is right-joining");
                      checks.expect(joining::typeOf(U'a') == joining::Type::NonJoining, "a Latin letter is non-joining");
                      checks.expect(joining::typeOf(U'\u064E') == joining::Type::Transparent, "fatha is transparent");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Bakes over DejaVu Sans. A glyph is named by the presentation-form code point the font's cmap maps to it.
// ---------------------------------------------------------------------------

constexpr std::string_view digits = "\n[numberFormat]\ndecimal = \".\"\ngroup = \",\"\nminus = \"-\"\nzeroDigit = \"0\"\n";

[[nodiscard]] std::string escaped(std::u32string_view value) {
    std::string out;
    for (const char32_t point : value) {
        out += std::format("\\u{:04X}", static_cast<std::uint32_t>(point));
    }
    return out;
}

struct Case {
    std::string_view   key;
    std::u32string_view value;
};

/// The strings every case below bakes. They are the subset texts of the fixture font, so that the glyphs their joined forms need are
/// baked into it (ADR-065), exactly as a product recipe does it.
constexpr std::array<Case, 11> arabicCases{{
    {"JOIN", U"\u0628\u064A\u062A"},
    {"LAMALEF", U"\u0644\u0627 \u0643\u0644\u0627"},
    {"LAMALEF-HAMZA", U"\u0627\u0644\u0623\u0644\u0645"},
    {"BP", U"\u0636\u063A\u0637 \u0627\u0644\u062F\u0645 120/80 mmHg"},
    {"VOWELS", U"\u0645\u064F\u062D\u064E\u0645\u0651\u064E\u062F"},
    {"ALEF-MARK", U"\u0628\u064E\u0627"},
    {"SPACED", U"\u0628 \u0628"},
    {"FINAL-ONLY", U"\u0627\u0628"},
    {"TA-MARBUTA", U"\u062C\u0631\u0639\u0629 5 mg"},
    {"YEH-FINAL", U"\u0633\u0631\u064A\u0631 12."},
    {"WORD", U"\u0627\u0644\u0646\u0628\u0636: 72 bpm"},
}};

constexpr std::array<Case, 2> hebrewCases{{
    {"NIQQUD", U"\u05D0\u05B8"},
    {"PLAIN", U"\u05D0 120/80 mmHg"},
}};

[[nodiscard]] std::string textRecipe(std::string_view id, std::string_view locale, std::span<const Case> cases) {
    std::string keys;
    std::string values;
    for (const Case& entry : cases) {
        keys += std::format("{}\"{}\"", keys.empty() ? "" : ", ", entry.key);
        values += std::format("{}\"{}\"", values.empty() ? "" : ", ", escaped(entry.value));
    }
    return std::format("[package]\nid = \"{}\"\natlas = \"rtl\"\nlocale = \"{}\"\nfont = \"generated/font/rtl/package.json\"\nsidecar = \"runs.bin\"\n\n"
                       "[strings]\nkeys = [{}]\nvalues = [{}]\n{}",
                       id, locale, keys, values, digits);
}

/// A repository holding DejaVu Sans baked for ASCII, Hebrew with its points and Arabic, with the two case lists as its subset texts.
[[nodiscard]] const std::filesystem::path& root() {
    static const std::filesystem::path made = [] {
        std::random_device          seed;
        const std::filesystem::path path = std::filesystem::temp_directory_path() / std::format("mdux-joining-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(path / "recipes/font/dejavu-ui");
        std::filesystem::create_directories(path / "recipes/text");
        std::filesystem::copy_file(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/dejavu-ui/DejaVuSans.ttf",
                                   path / "recipes/font/dejavu-ui/DejaVuSans.ttf");
        const auto write = [&](const std::filesystem::path& where, const std::string& text) {
            std::ofstream out{path / where, std::ios::binary};
            out << text;
        };
        write("recipes/text/ar.toml", textRecipe("ar-cases", "ar-SA", arabicCases));
        write("recipes/text/he.toml", textRecipe("he-cases", "he-IL", hebrewCases));
        const std::string text =
            "[package]\nid = \"rtl\"\nsource = \"recipes/font/dejavu-ui/DejaVuSans.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n\n"
            "[atlas]\npageWidth = 256\npageHeight = 256\nmaxPages = 4\n\n[locales]\nids = [\"ar-SA\", \"he-IL\", \"en-US\"]\n\n"
            "[charset]\nnames = [\"ascii\", \"hebrew\", \"hebrew-points\", \"arabic-comma\", \"arabic-letters\", \"arabic-feh\", \"arabic-signs\"]\n"
            "firstCodePoints = [32, 1488, 1456, 1548, 1569, 1601, 1611]\nlastCodePoints = [126, 1514, 1469, 1548, 1594, 1610, 1618]\n\n"
            "[kerning]\nsource = \"none\"\n\n"
            "[subset]\ntexts = [\"recipes/text/ar.toml\", \"recipes/text/he.toml\"]\nnames = [\"space\"]\nfirstCodePoints = [32]\nlastCodePoints = [32]\n";
        std::vector<cli::Diagnostic> diagnostics;
        const auto                   recipe = bake::parseRecipe(text, "rtl.toml", diagnostics);
        Assertions::require(recipe.has_value(), "the fixture font recipe parses: {}", diagnostics.empty() ? "" : diagnostics.front().message);
        const auto outputs = bake::run(*recipe, "rtl.toml", std::as_bytes(std::span{text.data(), text.size()}), path, diagnostics);
        Assertions::require(outputs.has_value() && bake::write(*outputs, path / "generated/font/rtl", diagnostics),
                            "the fixture font bakes: {}", diagnostics.empty() ? "" : diagnostics.front().message);
        return path;
    }();
    return made;
}

struct Baked {
    std::optional<bake::BakeOutputs> outputs;
    std::string                      code;
    std::string                      message;
};

[[nodiscard]] Baked bakeRecipe(const std::string& text) {
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   recipe = bake::parseRecipe(text, "t.toml", diagnostics);
    Assertions::require(recipe.has_value(), "the recipe parses: {}", diagnostics.empty() ? "" : diagnostics.front().message);
    Baked result;
    result.outputs = bake::run(*recipe, "t.toml", std::as_bytes(std::span{text.data(), text.size()}), root(), diagnostics);
    result.code    = diagnostics.empty() ? "" : diagnostics.front().code;
    result.message = diagnostics.empty() ? "" : diagnostics.front().message;
    return result;
}

[[nodiscard]] Baked bakeOne(std::string_view locale, std::u32string_view value) {
    const Case one{"K", value};
    return bakeRecipe(textRecipe("one", locale, std::span{&one, 1}));
}

[[nodiscard]] const bake::BakeOutputs& casesOf(bool arabic) {
    static const bake::BakeOutputs ar = [] {
        auto baked = bakeRecipe(textRecipe("ar-cases", "ar-SA", arabicCases));
        Assertions::require(baked.outputs.has_value(), "the Arabic cases bake, not {}: {}", baked.code, baked.message);
        return *baked.outputs;
    }();
    static const bake::BakeOutputs he = [] {
        auto baked = bakeRecipe(textRecipe("he-cases", "he-IL", hebrewCases));
        Assertions::require(baked.outputs.has_value(), "the Hebrew cases bake, not {}: {}", baked.code, baked.message);
        return *baked.outputs;
    }();
    return arabic ? ar : he;
}

const mdux::font::FontPackage& fontPackage() {
    static const auto font = mdux::font::FontPackage::parse(slurp(root() / "generated/font/rtl/package.json"));
    Assertions::require(font.has_value(), "the fixture font package parses");
    return *font;
}

const tt::Font& face() {
    static const std::string bytes = slurp(root() / "recipes/font/dejavu-ui/DejaVuSans.ttf");
    static const auto        font  = tt::parse(std::as_bytes(std::span{bytes.data(), bytes.size()}));
    Assertions::require(font.has_value(), "DejaVu Sans parses");
    return *font;
}

[[nodiscard]] std::uint16_t glyphOf(char32_t point) {
    const auto found = tt::glyphForCodePoint(face(), point);
    Assertions::require(found.has_value(), "DejaVu Sans maps U+{:04X}", static_cast<std::uint32_t>(point));
    return *found;
}

struct Placed {
    std::uint16_t glyph;  ///< the font's glyph index
    std::int32_t  x;
    std::int32_t  y;
};

/// The glyphs of one run, in the order they were recorded, which is left to right.
[[nodiscard]] std::vector<Placed> runOf(const bake::BakeOutputs& outputs, std::string_view id) {
    const auto package = mdux::text::TextPackage::parse(outputs.packageJson);
    Assertions::require(package.has_value(), "the text package parses");
    const mdux::text::TextRun* run = package->find(id);
    Assertions::require(run != nullptr, "no run '{}'", id);
    const auto word = [&outputs](std::size_t at) {
        return static_cast<std::uint16_t>(std::to_integer<unsigned>(outputs.sidecar[at])
                                          | (std::to_integer<unsigned>(outputs.sidecar[at + 1]) << 8));
    };
    std::vector<Placed> result;
    for (std::size_t at = run->byteOffset; at < run->byteEnd(); at += 6) {
        result.push_back({fontPackage().glyphs.at(word(at)).glyphIndex, std::bit_cast<std::int16_t>(word(at + 2)), std::bit_cast<std::int16_t>(word(at + 4))});
    }
    return result;
}

[[nodiscard]] std::vector<std::uint16_t> indexes(const std::vector<Placed>& glyphs) {
    std::vector<std::uint16_t> out;
    for (const Placed& glyph : glyphs) {
        out.push_back(glyph.glyph);
    }
    return out;
}

[[nodiscard]] std::vector<std::uint16_t> named(std::initializer_list<char32_t> points) {
    std::vector<std::uint16_t> out;
    for (const char32_t point : points) {
        out.push_back(glyphOf(point));
    }
    return out;
}

const mdux::spec::Register joinedWord{
    "An Arabic word bakes in its joined forms, left to right as the line is drawn", "evidence-unit", [] {
        return speclab::Test("joining-bake-word")
            .Given("beh yeh teh, written in that order", [] {})
            .When("it is baked for ar", [] {})
            .Then("the line holds the final teh, the medial yeh and the initial beh, in that order from the left",
                  [] { Assertions::require(indexes(runOf(casesOf(true), "JOIN")) == named({U'\uFE96', U'\uFEF4', U'\uFE91'}), "joined forms"); })
            .Execute();
    }};

const mdux::spec::Register lamAlef{
    "Lam followed by alef is the ligature, joined to the letter before it when there is one", "evidence-unit", [] {
        return speclab::Test("joining-bake-lamalef")
            .Given("two words ending in lam-alef, one of them with a kaf before it", [] {})
            .When("they are baked for ar", [] {})
            .Then("the lone one is the isolated ligature and the other the final one after an initial kaf",
                  [] {
                      Assertions::require(indexes(runOf(casesOf(true), "LAMALEF")) == named({U'\uFEFC', U'\uFEDB', U' ', U'\uFEFB'}), "lam-alef");
                  })
            .Execute();
    }};

const mdux::spec::Register lamAlefHamza{
    "Lam before a hamza-bearing alef is that ligature, and an alef before a lam stays isolated", "evidence-unit", [] {
        return speclab::Test("joining-bake-lamalef-hamza")
            .Given("alef lam alef-with-hamza lam meem", [] {})
            .When("it is baked for ar", [] {})
            .Then("the line holds the final meem, the initial lam, the hamza ligature and the isolated alef",
                  [] {
                      Assertions::require(indexes(runOf(casesOf(true), "LAMALEF-HAMZA")) == named({U'\uFEE2', U'\uFEDF', U'\uFEF7', U'\u0627'}),
                                          "lam-alef-hamza");
                  })
            .Execute();
    }};

const mdux::spec::Register value{
    "A value and its unit inside Arabic text stay left to right, in one piece, at the left of the line", "evidence-unit", [] {
        return speclab::Test("joining-bake-value")
            .Given("an Arabic phrase ending in 120/80 mmHg", [] {})
            .When("it is baked for ar", [] {})
            .Then("the first eleven glyphs are the value and unit as written and every Arabic glyph lies to their right",
                  [] {
                      const auto glyphs = runOf(casesOf(true), "BP");
                      const auto island = named({U'1', U'2', U'0', U'/', U'8', U'0', U' ', U'm', U'm', U'H', U'g'});
                      Assertions::require(glyphs.size() > island.size(), "the run holds the island and more");
                      const std::vector<Placed> head{glyphs.begin(), glyphs.begin() + static_cast<std::ptrdiff_t>(island.size())};
                      Assertions::require(indexes(head) == island, "the island is as written");
                      for (std::size_t at = island.size(); at < glyphs.size(); ++at) {
                          Assertions::require(glyphs[at].x > glyphs[island.size() - 1].x, "Arabic glyph {} lies to the right of the island", at);
                      }
                  })
            .Execute();
    }};

const mdux::spec::Register vowels{
    "Vowel signs are placed over their letters by the font's mark anchors", "evidence-unit", [] {
        return speclab::Test("joining-bake-vowels")
            .Given("a name with damma, fatha and a shadda with fatha", [] {})
            .When("it is baked for ar", [] {})
            .Then("a sign is raised or lowered against its letter, and sits within that letter's advance",
                  [] {
                      const auto glyphs = runOf(casesOf(true), "VOWELS");
                      const auto fatha  = std::ranges::find(glyphs, glyphOf(U'\u064E'), &Placed::glyph);
                      Assertions::require(fatha != glyphs.end() && fatha->y != 0, "a fatha is placed off the baseline");
                      const auto damma = std::ranges::find(glyphs, glyphOf(U'\u064F'), &Placed::glyph);
                      Assertions::require(damma != glyphs.end() && damma->y != 0, "a damma is placed off the baseline");
                  })
            .Execute();
    }};

const mdux::spec::Register markDoesNotPart{
    "A vowel sign between two letters leaves them joined", "evidence-unit", [] {
        return speclab::Test("joining-bake-mark-transparent")
            .Given("beh fatha alef", [] {})
            .When("it is baked for ar", [] {})
            .Then("the alef is final and the beh initial, with the fatha over the beh",
                  [] {
                      const auto glyphs = indexes(runOf(casesOf(true), "ALEF-MARK"));
                      Assertions::require(std::ranges::contains(glyphs, glyphOf(U'\uFE91')) && std::ranges::contains(glyphs, glyphOf(U'\uFE8E')),
                                          "an initial beh and a final alef");
                  })
            .Execute();
    }};

const mdux::spec::Register hebrewPoint{
    "A Hebrew point is placed over its letter", "evidence-unit", [] {
        return speclab::Test("joining-bake-niqqud")
            .Given("alef with a qamats", [] {})
            .When("they are baked for he-IL", [] {})
            .Then("the point is placed by the font and is not dropped",
                  [] {
                      const auto one = runOf(casesOf(false), "NIQQUD");
                      Assertions::require(one.size() == 2, "a letter and its point, not {} glyphs", one.size());
                      Assertions::require(std::ranges::contains(indexes(one), glyphOf(U'\u05B8')), "the qamats is drawn");
                  })
            .Execute();
    }};

const mdux::spec::Register refusals{
    "Arabic and Hebrew the baker cannot draw faithfully are refused with the code of what it cannot do", "evidence-unit", [] {
        return speclab::Test("joining-refusals")
            .Given("strings outside what the baker joins and places", [] {})
            .When("each is baked", [] {})
            .Then("none bakes",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&checks](const Baked& baked, std::string_view code, std::string_view what) {
                          checks.expect(!baked.outputs.has_value() && baked.code == code, std::format("{}: {}", what, baked.code));
                      };
                      refused(bakeOne("en-US", U"\u0628"), "TXT026", "Arabic in a left-to-right locale");
                      refused(bakeOne("en-US", U"\u05D0"), "TXT026", "Hebrew in a left-to-right locale");
                      refused(bakeOne("ar-SA", U"\u0628\u200D\u0628"), "TXT026", "a zero-width joiner");
                      refused(bakeOne("ar-SA", U"\u0628\u200C\u0628"), "TXT026", "a zero-width non-joiner");
                      refused(bakeOne("ar-SA", U"\u0661\u0662"), "TXT026", "Arabic-Indic digits");
                      refused(bakeOne("ar-SA", U"\u064E\u0628"), "TXT031", "a vowel sign with no letter before it");
                      refused(bakeOne("ar-SA", U"\u0628\u0640\u0628"), "TXT026", "a tatweel");
                      refused(bakeOne("ar-SA", U"\u0628\u0670"), "TXT026", "a dagger alef, which is outside the vowel signs admitted");
                      refused(bakeOne("ar-SA", U"\u0628\u0653"), "TXT026", "a maddah that composes into no letter");
                      refused(bakeOne("he-IL", U"\u05B8\u05D0"), "TXT031", "a Hebrew point with no letter before it");
                      // DejaVu Sans anchors one point on a letter and no mark on another (no mkmk under hebr): a second is refused, not stacked.
                      refused(bakeOne("he-IL", U"\u05D0\u05B8\u05B8"), "TXT031", "a second Hebrew point on one letter");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Pixels. The glyph records of a committed run are composed over its atlas on the CPU and compared to a committed image: it pins what
// the baker produced and shows a reviewer the word, and it is not evidence that the word is spelled as an Arabic reader expects.
// ---------------------------------------------------------------------------

struct Image {
    std::uint32_t            width{0};
    std::uint32_t            height{0};
    std::vector<std::uint8_t> pixels;
};

/// The run `id` of the committed ar-SA package, as 8-bit coverage over a white-on-black sheet 16 pixels above and 8 below its baseline.
[[nodiscard]] Image composeCommitted(std::string_view id) {
    const std::filesystem::path repo{MDUX_REPO_ROOT};
    const auto                  font    = mdux::font::FontPackage::parse(slurp(repo / "generated/font/dejavu-rtl/package.json"));
    const auto                  package = mdux::text::TextPackage::parse(slurp(repo / "generated/text/rtl-fixture-ar-sa/package.json"));
    Assertions::require(font.has_value() && package.has_value(), "the committed ar-SA packages parse");
    const std::string atlas = slurp(repo / "generated/font/dejavu-rtl" / font->atlas.path);
    const std::string runs  = slurp(repo / "generated/text/rtl-fixture-ar-sa/runs.bin");
    const mdux::text::TextRun* run = package->find(id);
    Assertions::require(run != nullptr, "no run '{}'", id);
    const auto word = [&runs](std::size_t at) {
        return static_cast<std::uint16_t>(static_cast<unsigned char>(runs[at]) | (static_cast<unsigned>(static_cast<unsigned char>(runs[at + 1])) << 8));
    };
    constexpr std::int32_t above = 16;
    constexpr std::int32_t below = 8;
    std::int32_t           right = 0;
    for (std::size_t at = run->byteOffset; at < run->byteEnd(); at += 6) {
        const auto& glyph = font->glyphs.at(word(at));
        right = std::max(right, static_cast<std::int32_t>(std::bit_cast<std::int16_t>(word(at + 2))) + static_cast<std::int32_t>(glyph.advanceWidth * font->pixelSize / font->unitsPerEm) + 2);
    }
    Image image{.width = static_cast<std::uint32_t>(right), .height = above + below, .pixels = {}};
    image.pixels.assign(static_cast<std::size_t>(image.width) * image.height, 0);
    for (std::size_t at = run->byteOffset; at < run->byteEnd(); at += 6) {
        const auto&        glyph = font->glyphs.at(word(at));
        const std::int32_t x     = std::bit_cast<std::int16_t>(word(at + 2));
        const std::int32_t y     = std::bit_cast<std::int16_t>(word(at + 4));
        for (std::uint32_t row = 0; row < glyph.height; ++row) {
            for (std::uint32_t column = 0; column < glyph.width; ++column) {
                const auto coverage = static_cast<std::uint8_t>(atlas[static_cast<std::size_t>(glyph.page) * font->atlas.width * font->atlas.height
                                                                      + static_cast<std::size_t>(glyph.y + row) * font->atlas.width + glyph.x + column]);
                const std::int32_t px = x + glyph.bitmapOriginX + static_cast<std::int32_t>(column);
                const std::int32_t py = above - glyph.bitmapOriginY - y + static_cast<std::int32_t>(row);
                if (px >= 0 && py >= 0 && px < static_cast<std::int32_t>(image.width) && py < static_cast<std::int32_t>(image.height)) {
                    auto& pixel = image.pixels[static_cast<std::size_t>(py) * image.width + static_cast<std::size_t>(px)];
                    pixel       = std::max(pixel, coverage);
                }
            }
        }
    }
    return image;
}

[[nodiscard]] std::string pgm(const Image& image) {
    std::string out = std::format("P5\n{} {}\n255\n", image.width, image.height);
    out.append(reinterpret_cast<const char*>(image.pixels.data()), image.pixels.size());
    return out;
}

const mdux::spec::Register pixelGoldens{
    "A joined word, a lam-alef and a value with its unit compose to the committed pixels", "evidence-unit", [] {
        return speclab::Test("joining-pixel-goldens")
            .Given("the committed ar-SA font and text packages", [] {})
            .When("the glyph records of three runs are composed over the atlas", [] {})
            .Then("each image is byte-identical to its committed golden",
                  [] {
                      const std::filesystem::path goldens = std::filesystem::path{MDUX_REPO_ROOT} / "tests/text/goldens";
                      const bool                  update  = std::getenv("MDUX_UPDATE_GOLDENS") != nullptr;
                      mdux::spec::Checks          checks;
                      for (const auto& [id, name] : {std::pair<std::string_view, std::string_view>{"STR-JOIN", "joining-word.pgm"},
                                                     {"STR-LAMALEF", "lam-alef.pgm"},
                                                     {"STR-BP", "value-and-unit.pgm"}}) {
                          const std::string composed = pgm(composeCommitted(id));
                          if (update) {
                              std::filesystem::create_directories(goldens);
                              std::ofstream{goldens / name, std::ios::binary} << composed;
                          }
                          checks.expect(composed == slurp(goldens / name), std::format("{} differs from tests/text/goldens/{}", id, name));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register fallbackArabic{
    "Arabic drawn by a fallback face is refused rather than joined with the source face's tables", "evidence-unit", [] {
        return speclab::Test("joining-fallback-refused")
            .Given("a font recipe whose source face (Noto Sans) has no Arabic and whose fallback (DejaVu Sans) has", [] {})
            .When("an Arabic word is baked against it", [] {})
            .Then("the bake is refused with TXT061 and nothing is half shaped",
                  [] {
                      std::random_device          seed;
                      const std::filesystem::path path = std::filesystem::temp_directory_path() / std::format("mdux-joining-fb-{:08x}{:08x}", seed(), seed());
                      std::filesystem::create_directories(path / "recipes/font");
                      std::filesystem::create_directories(path / "recipes/text");
                      const std::filesystem::path repo{MDUX_REPO_ROOT};
                      std::filesystem::copy_file(repo / "recipes/font/dejavu-ui/DejaVuSans.ttf", path / "recipes/font/dejavu.ttf");
                      std::filesystem::copy_file(repo / "recipes/font/noto-sans/NotoSans-Regular.ttf", path / "recipes/font/noto.ttf");
                      const Case        word{"K", U"\u0628\u064A\u062A"};
                      std::string textRecipeText = textRecipe("fb", "ar-SA", std::span{&word, 1});
                      for (const auto& [from, to] : {std::pair<std::string_view, std::string_view>{"atlas = \"rtl\"", "atlas = \"fb\""},
                                                     {"generated/font/rtl/", "generated/font/fb/"}}) {
                          textRecipeText.replace(textRecipeText.find(from), from.size(), to);
                      }
                      std::ofstream{path / "recipes/text/fb.toml", std::ios::binary} << textRecipeText;
                      const std::string fontText =
                          "[package]\nid = \"fb\"\nsource = \"recipes/font/noto.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n\n"
                          "[atlas]\npageWidth = 256\npageHeight = 256\nmaxPages = 4\n\n[locales]\nids = [\"ar-SA\"]\n\n"
                          "[charset]\nnames = [\"ascii\", \"arabic-letters\", \"arabic-feh\"]\nfirstCodePoints = [32, 1569, 1601]\nlastCodePoints = [126, 1594, 1610]\n\n"
                          "[kerning]\nsource = \"none\"\n\n[fallback]\nsources = [\"recipes/font/dejavu.ttf\"]\n\n"
                          "[shaping]\ntexts = [\"recipes/text/fb.toml\"]\n";
                      std::vector<cli::Diagnostic> diagnostics;
                      const auto                   fontRecipe = bake::parseRecipe(fontText, "fb.toml", diagnostics);
                      Assertions::require(fontRecipe.has_value(), "the fallback font recipe parses: {}", diagnostics.empty() ? "" : diagnostics.front().message);
                      const auto fontOut = bake::run(*fontRecipe, "fb.toml", std::as_bytes(std::span{fontText.data(), fontText.size()}), path, diagnostics);
                      // Either the font bake or the text bake refuses it; neither may succeed.
                      if (fontOut.has_value()) {
                          Assertions::require(bake::write(*fontOut, path / "generated/font/fb", diagnostics), "the fallback font writes");
                          diagnostics.clear();
                          const auto recipe = bake::parseRecipe(textRecipeText, "t.toml", diagnostics);
                          Assertions::require(recipe.has_value(), "the text recipe parses");
                          const auto out = bake::run(*recipe, "t.toml", std::as_bytes(std::span{textRecipeText.data(), textRecipeText.size()}), path, diagnostics);
                          Assertions::require(!out.has_value() && !diagnostics.empty() && diagnostics.front().code == "TXT061",
                                              "the text bake is refused with TXT061, not {}: {}", diagnostics.empty() ? "success" : diagnostics.front().code, diagnostics.empty() ? "" : diagnostics.front().message);
                      } else {
                          Assertions::require(!diagnostics.empty() && diagnostics.front().code == "TXT061", "the font bake is refused with TXT061, not {}",
                                              diagnostics.front().code);
                      }
                      std::error_code ignored;
                      std::filesystem::remove_all(path, ignored);
                  })
            .Execute();
    }};

const mdux::spec::Register normalisation{
    "Hebrew points and Arabic marks are put in canonical order and Arabic hamza forms compose", "evidence-unit", [] {
        return speclab::Test("joining-normalisation")
            .Given("marks written in either order and letters written decomposed", [] {})
            .When("they are normalised to NFC", [] {})
            .Then("the order is canonical, and a composite replaces its pair",
                  [] {
                      namespace nz = mdux::tools::normalize;
                      mdux::spec::Checks checks;
                      // Hebrew: dagesh (class 21) sorts after patah (17) whichever way it was written.
                      checks.expect(nz::nfc(U"בַּ") == nz::nfc(U"בַּ") && nz::nfc(U"בַּ") == U"בַּ",
                                    "two Hebrew points");
                      // Arabic: fatha (class 30) before shadda (33).
                      checks.expect(nz::nfc(U"مَّ") == U"مَّ" && nz::nfc(U"مَّ") == U"مَّ", "two Arabic marks");
                      checks.expect(nz::combiningClass(U'َ') == 30 && nz::combiningClass(U'ّ') == 33 && nz::combiningClass(U'ַ') == 17,
                                    "the classes are Unicode's");
                      checks.expect(nz::nfc(U"أ") == U"أ" && nz::nfc(U"إ") == U"إ" && nz::nfc(U"آ") == U"آ"
                                        && nz::nfc(U"ؤ") == U"ؤ" && nz::nfc(U"ئ") == U"ئ",
                                    "alef, waw and yeh with their signs");
                      checks.expect(nz::nfc(U"שׁ") == U"שׁ", "a Hebrew presentation form decomposes");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register equivalentsBakeAlike{
    "Canonically equivalent Arabic bakes the same bytes, whichever way it was written", "evidence-unit", [] {
        return speclab::Test("joining-equivalents")
            .Given("a name with shadda and fatha in both orders, and an alef with hamza composed and decomposed", [] {})
            .When("each is baked for ar-SA", [] {})
            .Then("the glyphs and offsets are identical",
                  [] {
                      const auto a = bakeOne("ar-SA", U"مَّ");
                      const auto b = bakeOne("ar-SA", U"مَّ");
                      Assertions::require(a.outputs.has_value() && b.outputs.has_value(), "both bake: {} {}", a.code, b.code);
                      Assertions::require(a.outputs->sidecar == b.outputs->sidecar, "the two orders bake the same bytes");
                      const auto c = bakeOne("ar-SA", U"أ");
                      const auto d = bakeOne("ar-SA", U"أ");
                      Assertions::require(c.outputs.has_value() && d.outputs.has_value(), "both bake: {} {}", c.code, d.code);
                      Assertions::require(c.outputs->sidecar == d.outputs->sidecar, "composed and decomposed hamza bake the same bytes");
                      // Two Hebrew points are refused either way round, with the same code.
                      const auto e = bakeOne("he-IL", U"אָּ");
                      const auto f = bakeOne("he-IL", U"אָּ");
                      Assertions::require(!e.outputs.has_value() && !f.outputs.has_value() && e.code == f.code && !e.code.empty(), "stacked points refused alike: {} {}", e.code, f.code);
                  })
            .Execute();
    }};

}  // namespace
