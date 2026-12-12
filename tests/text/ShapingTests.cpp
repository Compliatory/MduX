// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/text
// Role: Normalisation and mark positioning against the committed shaping corpus (#451).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// LLM: tests/vectors/text-shaping.json and locales/*.json are the expectations, baked against dejavu-ui. Changing an
//      expected position needs a new reading of the glyphs; tests/vectors/text-shaping-review.md records who read them.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.font.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.gpos;
import mdux.tools.normalize;
import mdux.tools.textbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace bake = mdux::tools::textbake;
namespace cli  = mdux::tools::cli;
namespace json = mdux::evidence::json;

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

[[nodiscard]] const json::Value& member(const json::Value& object, std::string_view key) {
    const auto value = object.require(key);
    Assertions::require(value.has_value(), "the corpus lacks '{}'", key);
    return **value;
}

[[nodiscard]] std::u32string points(const json::Value& array) {
    std::u32string result;
    for (const json::Value& value : array.elements()) {
        result.push_back(static_cast<char32_t>(value.asUInt().value_or(0)));
    }
    return result;
}

[[nodiscard]] std::u32string decodeUtf8(std::string_view text);

/// The digit decision a right-to-left locale's recipe states (ADR-052 decision 9); the corpus of such a locale holds no number to format.
constexpr std::string_view rightToLeftDigits = "\n[numberFormat]\ndecimal = \".\"\ngroup = \",\"\nminus = \"-\"\nzeroDigit = \"0\"\n";

/// The text recipe naming every input of the corpus, which the fixture fonts list under `[shaping]` so that the glyphs
/// `ccmp` reaches for them are baked (ADR-065).
[[nodiscard]] std::string corpusRecipe(std::string_view id) {
    // A font of a right-to-left locale is shaped for that locale's own corpus: its letters are refused in any other (ADR-088).
    std::filesystem::path source = std::filesystem::path{MDUX_REPO_ROOT} / "tests/vectors/text-shaping.json";
    std::string           locale = "en-US";
    for (const auto& file : std::filesystem::directory_iterator{std::filesystem::path{MDUX_REPO_ROOT} / "tests/vectors/locales"}) {
        if (file.path().extension() != ".json") {
            continue;
        }
        const auto own = json::parse(slurp(file.path()));
        if (own.has_value() && member(*own, "font").asString().value_or("") == id && mdux::text::isRightToLeftLocale(file.path().stem().string())) {
            source = file.path();
            locale = file.path().stem().string();
        }
    }
    const auto corpus = json::parse(slurp(source));
    Assertions::require(corpus.has_value(), "the corpus is not JSON");
    std::string keys;
    std::string values;
    std::size_t index = 0;
    for (const json::Value& entry : member(*corpus, "cases").elements()) {
        keys += std::format("{}\"K{}\"", index == 0 ? "" : ", ", index);
        values += index++ == 0 ? "\"" : ", \"";
        const json::Value& input = member(entry, "input");
        for (const char32_t point : input.asString().has_value() ? decodeUtf8(*input.asString()) : points(input)) {
            values += std::format("\\u{:04X}", static_cast<std::uint32_t>(point));
        }
        values += "\"";
    }
    return std::format("[package]\nid = \"corpus\"\natlas = \"{0}\"\nlocale = \"{3}\"\nfont = \"generated/font/{0}/package.json\"\n"
                       "sidecar = \"runs.bin\"\n\n[strings]\nkeys = [{1}]\nvalues = [{2}]\n{4}",
                       id, keys, values, locale, mdux::text::isRightToLeftLocale(locale) ? rightToLeftDigits : "");
}

/// A repository holding the DejaVu fonts baked without their `[subset]` table (#453): the corpus positions sequences
/// no product string uses, so it needs the whole approved repertoire rather than what the product ships.
[[nodiscard]] const std::filesystem::path& fullFontRoot() {
    static const std::filesystem::path root = [] {
        const std::filesystem::path repo{MDUX_REPO_ROOT};
        std::random_device          seed;
        const std::filesystem::path made = std::filesystem::temp_directory_path() / std::format("mdux-shaping-{:08x}{:08x}", seed(), seed());
        std::set<std::string> ids{"dejavu-ui", "dejavu-ui-12"};
        for (const auto& file : std::filesystem::directory_iterator{repo / "tests/vectors/locales"}) {
            if (file.path().extension() == ".json") {
                const auto corpus = json::parse(slurp(file.path()));
                Assertions::require(corpus.has_value(), "a locale corpus is not JSON");
                ids.insert(std::string{member(*corpus, "font").asString().value_or("")});
            }
        }
        for (const std::string& id : ids) {
            const std::string recipePath = std::format("recipes/font/{}.toml", id);
            std::string       text       = slurp(repo / recipePath);
            text.erase(std::min(text.find("\n[subset]"), text.size()));
            // The faces the recipe names, the source first.
            std::vector<cli::Diagnostic> faces;
            const auto                   named = bake::parseRecipe(text, recipePath, faces);
            Assertions::require(named.has_value() && named->font.has_value(), "'{}' is a font recipe", id);
            std::vector<std::string> sources{named->font->source};
            sources.insert(sources.end(), named->font->fallback.begin(), named->font->fallback.end());
            for (const std::string& source : sources) {
                std::filesystem::create_directories((made / source).parent_path());
                std::filesystem::copy_file(repo / source, made / source, std::filesystem::copy_options::skip_existing);
            }
            std::filesystem::create_directories(made / "recipes/text");
            const std::string corpusPath = std::format("recipes/text/corpus-{}.toml", id);
            std::ofstream{made / corpusPath, std::ios::binary} << corpusRecipe(id);
            text += std::format("\n[shaping]\ntexts = [\"{}\"]\n", corpusPath);
            std::vector<cli::Diagnostic> diagnostics;
            const auto                   recipe = bake::parseRecipe(text, recipePath, diagnostics);
            Assertions::require(recipe.has_value(), "the full '{}' recipe parses", id);
            const auto outputs = bake::run(*recipe, recipePath, std::as_bytes(std::span{text.data(), text.size()}), made, diagnostics);
            Assertions::require(outputs.has_value() && bake::write(*outputs, made / "generated/font" / id, diagnostics), "the full '{}' font bakes: {}", id, diagnostics.empty() ? "" : diagnostics.front().message);
        }
        return made;
    }();
    return root;
}

struct Baked {
    std::optional<bake::BakeOutputs> outputs;
    std::string                      code;
};

/// Bakes one string against the whole of the committed font recipe, written with `\u` escapes so no editor rewrites it.
[[nodiscard]] Baked bakeString(std::u32string_view value, std::string_view extra = {}, std::string_view locale = "en-US",
                               std::string_view atlas = "dejavu-ui") {
    std::string escaped;
    for (const char32_t point : value) {
        escaped += std::format("\\u{:04X}", static_cast<std::uint32_t>(point));
    }
    const std::string text = std::format(
        "[package]\nid = \"shaping\"\natlas = \"{3}\"\nlocale = \"{0}\"\n"
        "font = \"generated/font/{3}/package.json\"\nsidecar = \"runs.bin\"\n\n[strings]\nkeys = [\"K\"]\nvalues = [\"{1}\"]\n{2}",
        locale, escaped, extra.empty() && mdux::text::isRightToLeftLocale(locale) ? rightToLeftDigits : extra, atlas);
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   recipe = bake::parseRecipe(text, "shaping.toml", diagnostics);
    Assertions::require(recipe.has_value(), "the fixture recipe does not parse");
    Baked result;
    result.outputs = bake::run(*recipe, "shaping.toml", std::as_bytes(std::span{text.data(), text.size()}), fullFontRoot(), diagnostics);
    result.code = diagnostics.empty() ? "" : diagnostics.front().code;
    return result;
}

struct Placement {
    char32_t     point;
    std::int32_t x;
    std::int32_t y;
    std::uint32_t shapedGlyph{0};  ///< the glyph index of a glyph-keyed record, whose code point is zero
    bool          operator==(const Placement&) const = default;
};

[[nodiscard]] std::vector<Placement> placements(const bake::BakeOutputs& outputs, std::string_view atlas = "dejavu-ui") {
    const auto font = mdux::font::FontPackage::parse(slurp(fullFontRoot() / "generated/font" / atlas / "package.json"));
    Assertions::require(font.has_value(), "the committed font package does not parse");
    const auto word = [&outputs](std::size_t at) {
        return static_cast<std::uint16_t>(std::to_integer<unsigned>(outputs.sidecar[at])
                                          | (std::to_integer<unsigned>(outputs.sidecar[at + 1]) << 8));
    };
    std::vector<Placement> result;
    for (std::size_t at = 0; at + 6 <= outputs.sidecar.size(); at += 6) {
        const mdux::font::GlyphRecord& glyph = font->glyphs.at(word(at));
        result.push_back({glyph.codePoint, std::bit_cast<std::int16_t>(word(at + 2)), std::bit_cast<std::int16_t>(word(at + 4)),
                          glyph.shaped ? std::uint32_t{glyph.glyphIndex} : 0U});
    }
    return result;
}

const mdux::spec::Register shapingCorpus{
    "Every case of the shaping corpus bakes to its committed glyphs and offsets, or is refused with its code", "evidence-unit", [] {
        return speclab::Test("text-shaping-corpus")
            .Given("tests/vectors/text-shaping.json", [] {})
            .When("each input is baked", [] {})
            .Then("glyphs, offsets and refusals match, and decomposed and composed input bake identically",
                  [] {
                      const auto corpus = json::parse(slurp(std::filesystem::path{MDUX_REPO_ROOT} / "tests/vectors/text-shaping.json"));
                      Assertions::require(corpus.has_value(), "the corpus is not JSON");
                      mdux::spec::Checks checks;
                      std::size_t        cases = 0;
                      for (const json::Value& entry : member(*corpus, "cases").elements()) {
                          ++cases;
                          const std::string    id{member(entry, "id").asString().value_or("?")};
                          const std::u32string input = points(member(entry, "input"));
                          const std::u32string form  = points(member(entry, "nfc"));
                          checks.expect(mdux::tools::normalize::nfc(input) == form, id + ": NFC");

                          const Baked baked = bakeString(input);
                          if (const auto refused = entry.require("refused"); refused.has_value()) {
                              checks.expect(!baked.outputs.has_value() && baked.code == (*refused)->asString().value_or(""),
                                            std::format("{}: refused as {}", id, baked.code));
                              continue;
                          }
                          if (!baked.outputs.has_value()) {
                              checks.expect(false, std::format("{}: did not bake ({})", id, baked.code));
                              continue;
                          }
                          std::vector<Placement> expected;
                          for (const json::Value& record : member(entry, "records").elements()) {
                              const auto shaped = record.require("shapedGlyph");
                              expected.push_back({static_cast<char32_t>(member(record, "codePoint").asUInt().value_or(0)),
                                                  static_cast<std::int32_t>(member(record, "x").asInt().value_or(0)),
                                                  static_cast<std::int32_t>(member(record, "y").asInt().value_or(0)),
                                                  shaped.has_value() ? static_cast<std::uint32_t>((*shaped)->asUInt().value_or(0)) : 0U});
                          }
                          checks.expect(placements(*baked.outputs) == expected, id + ": glyphs and offsets");
                          const Baked composed = bakeString(form);
                          checks.expect(composed.outputs.has_value() && composed.outputs->sidecar == baked.outputs->sidecar,
                                        id + ": composed input bakes the same bytes");
                      }
                      checks.expect(cases >= 20, std::format("the corpus holds {} cases", cases));
                      checks.raise();
                  })
            .Execute();
    }};

/// The UTF-8 of a corpus input as code points. The corpus is committed and well formed.
[[nodiscard]] std::u32string decodeUtf8(std::string_view text) {
    std::u32string result;
    for (const char byte : text) {
        const auto value = static_cast<std::uint8_t>(byte);
        if ((value & 0xC0U) == 0x80U) {
            result.back() = (result.back() << 6) | (value & 0x3FU);
        } else {
            result.push_back(value < 0x80U ? value : value < 0xE0U ? value & 0x1FU : value < 0xF0U ? value & 0x0FU : value & 0x07U);
        }
    }
    return result;
}

const mdux::spec::Register localeCorpora{
    "Every case of each locale's fixture corpus bakes to its recorded glyphs and offsets in that locale", "evidence-unit", [] {
        return speclab::Test("text-shaping-locale-corpora")
            .Given("every corpus under tests/vectors/locales, one a locale", [] {})
            .When("each input is baked as that locale", [] {})
            .Then("glyphs and offsets match, and the composed form bakes the same bytes",
                  [] {
                      mdux::spec::Checks checks;
                      // Discovered, not listed: a corpus the registry counts as evidence is one this runs.
                      std::set<std::filesystem::path> corpora;
                      for (const auto& file : std::filesystem::directory_iterator{std::filesystem::path{MDUX_REPO_ROOT} / "tests/vectors/locales"}) {
                          if (file.path().extension() == ".json") {
                              corpora.insert(file.path());
                          }
                      }
                      checks.expect(corpora.size() >= 4, std::format("{} corpora found", corpora.size()));
                      for (const std::filesystem::path& path : corpora) {
                          const std::string locale = path.stem().string();
                          const auto        corpus = json::parse(slurp(path));
                          Assertions::require(corpus.has_value(), "the {} corpus is not JSON", locale);
                          checks.expect(member(*corpus, "locale").asString().value_or("") == locale, std::format("{}: names itself", locale));
                          const std::string font{member(*corpus, "font").asString().value_or("")};
                          std::size_t       cases = 0;
                          for (const json::Value& entry : member(*corpus, "cases").elements()) {
                              ++cases;
                              const std::string    id{member(entry, "id").asString().value_or("?")};
                              const std::u32string input = decodeUtf8(member(entry, "input").asString().value_or(""));
                              const Baked          baked = bakeString(input, {}, locale, font);
                              if (!baked.outputs.has_value()) {
                                  checks.expect(false, std::format("{}: did not bake ({})", id, baked.code));
                                  continue;
                              }
                              const std::vector<Placement> got = placements(*baked.outputs, font);
                              std::vector<Placement>       expected;
                              if (const auto records = entry.require("records"); records.has_value()) {
                                  for (const json::Value& record : (*records)->elements()) {
                                      const auto shaped = record.require("shapedGlyph");
                                      expected.push_back({static_cast<char32_t>(member(record, "codePoint").asUInt().value_or(0)),
                                                          static_cast<std::int32_t>(member(record, "x").asInt().value_or(0)),
                                                          static_cast<std::int32_t>(member(record, "y").asInt().value_or(0)),
                                                          shaped.has_value() ? static_cast<std::uint32_t>((*shaped)->asUInt().value_or(0)) : 0U});
                                  }
                              }
                              std::string seen;
                              for (const Placement& at : got) {
                                  seen += std::format("{}[{},{},{},{}]", seen.empty() ? "" : ",", static_cast<std::uint32_t>(at.point), at.x, at.y, at.shapedGlyph);
                              }
                              checks.expect(got == expected, std::format("{}: glyphs and offsets, baked {{{}}}", id, seen));
                              const Baked composed = bakeString(mdux::tools::normalize::nfc(input), {}, locale, font);
                              checks.expect(composed.outputs.has_value() && composed.outputs->sidecar == baked.outputs->sidecar,
                                            id + ": composed input bakes the same bytes");
                          }
                          checks.expect(cases >= 4, std::format("the {} corpus holds {} cases", locale, cases));
                      }
                      // The font is the corpus's own: another one places the same word differently.
                      const Baked large = bakeString(U"Ab");
                      const Baked small = bakeString(U"Ab", {}, "en-US", "dejavu-ui-12");
                      checks.expect(large.outputs.has_value() && small.outputs.has_value()
                                        && placements(*large.outputs) != placements(*small.outputs, "dejavu-ui-12"),
                                    "the named font is the one baked against");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register marksAndLines{
    "A wrapped line keeps its marks with their letters, and the report names the font file the anchors came from", "evidence-unit", [] {
        return speclab::Test("text-shaping-wrap")
            .Given("two words with a stress mark each", [] {})
            .When("they are wrapped to one word a line", [] {})
            .Then("each mark is on its letter's line", [] {
                mdux::spec::Checks checks;
                const Baked        baked = bakeString(U"до́м до́м",
                                               "\n[wrap]\nlineAdvance = 20\nkeys = [\"K\"]\nmaxWidths = [40]\n");
                Assertions::require(baked.outputs.has_value(), "did not bake: {}", baked.code);
                const auto records = placements(*baked.outputs);
                checks.expect(records.size() == 8, std::format("eight records, got {}", records.size()));
                for (std::size_t i = 0; i < records.size(); ++i) {
                    checks.expect(records[i].y == (i < 4 ? 0 : 20), std::format("record {} is on line {}", i, i / 4));
                }
                checks.expect(baked.outputs->reportJson.contains("recipes/font/dejavu-ui/DejaVuSans.ttf"), "the TTF is an input");
                const Baked plain = bakeString(U"dom");
                checks.expect(plain.outputs.has_value() && !plain.outputs->reportJson.contains(".ttf"),
                              "a string without a mark reads no font file");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register tablesMatchTheCommittedUcd{
    "The normalisation tables are those of the committed Unicode data", "evidence-unit", [] {
        return speclab::Test("text-shaping-ucd")
            .Given("tools/text/unicode/16.0.0/UnicodeData.txt, pinned by digest", [] {})
            .When("every letter of the repertoire and every generic mark is checked", [] {})
            .Then("combining classes match and each canonical composition round-trips", [] {
                mdux::spec::Checks checks;
                const std::string  data   = slurp(std::filesystem::path{MDUX_REPO_ROOT} / "tools/text/unicode/16.0.0/UnicodeData.txt");
                const auto         digest = mdux::evidence::toHex(mdux::evidence::sha256(std::as_bytes(std::span{data.data(), data.size()})));
                checks.expect(std::string_view{digest.data(), digest.size()}
                                  == "ff58e5823bd095166564a006e47d111130813dcf8bf234ef79fa51a870edb48f",
                              "the data file is the one the tables were generated from");
                const auto inScope = [](char32_t p) {
                    return (p >= 0x00A0 && p <= 0x052F && !(p >= 0x0250 && p <= 0x02FF)) || (p >= 0x1E00 && p <= 0x1EFF);
                };
                std::size_t composed = 0;
                for (const auto lineRange : std::views::split(std::string_view{data}, '\n')) {
                    std::vector<std::string_view> fields;
                    for (const auto field : std::views::split(std::string_view{lineRange}, ';')) {
                        fields.emplace_back(field);
                    }
                    if (fields.size() < 6) {
                        continue;
                    }
                    const auto hex = [](std::string_view text) {
                        std::uint32_t value = 0;
                        std::from_chars(text.data(), text.data() + text.size(), value, 16);
                        return static_cast<char32_t>(value);
                    };
                    const char32_t point = hex(fields[0]);
                    if (!inScope(point)) {
                        continue;
                    }
                    int combining = 0;
                    std::from_chars(fields[3].data(), fields[3].data() + fields[3].size(), combining);
                    checks.expect(mdux::tools::normalize::combiningClass(point) == combining,
                                  std::format("class of U+{:04X}", static_cast<std::uint32_t>(point)));
                    const std::string_view mapping = fields[5];
                    const auto             space   = mapping.find(' ');
                    if (mapping.empty() || mapping.starts_with('<') || space == std::string_view::npos) {
                        continue;
                    }
                    const std::u32string pair{hex(mapping.substr(0, space)), hex(mapping.substr(space + 1))};
                    const std::u32string whole{point};
                    // A composite and its two parts normalise to one form, whichever that form is.
                    checks.expect(mdux::tools::normalize::nfc(pair) == mdux::tools::normalize::nfc(whole),
                                  std::format("composition of U+{:04X}", static_cast<std::uint32_t>(point)));
                    ++composed;
                }
                checks.expect(composed > 400, std::format("{} compositions checked", composed));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register lookupFlagsApply{
    "A lookup that skips marks does not anchor one, and a composite outside the repertoire is composed then refused", "evidence-unit", [] {
        return speclab::Test("text-shaping-lookup-flags")
            .Given("the committed font file with IgnoreMarks set on its Latin mkmk lookup", [] {})
            .When("a mark is placed on a mark", [] {})
            .Then("the lookup is not applied", [] {
                namespace gpos = mdux::tools::gpos;
                mdux::spec::Checks checks;
                std::string        font = slurp(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/dejavu-ui/DejaVuSans.ttf");
                const auto         u16  = [&font](std::size_t at) {
                    return (std::size_t{static_cast<std::uint8_t>(font[at])} << 8) | static_cast<std::uint8_t>(font[at + 1]);
                };
                const auto        record  = font.find("GPOS");
                const std::size_t table   = (u16(record + 8) << 16) | u16(record + 10);
                const std::size_t lookups = table + u16(table + 8);
                const std::size_t mkmk    = lookups + u16(lookups + 2 + 2 * 4);
                const auto package = mdux::font::FontPackage::parse(slurp(fullFontRoot() / "generated/font/dejavu-ui/package.json"));
                Assertions::require(package.has_value(), "the committed font package does not parse");
                const std::uint16_t circumflex = package->find(0x0302)->glyphIndex;
                const std::uint16_t acute      = package->find(0x0301)->glyphIndex;
                const auto offset = [&](std::string_view bytes) {
                    std::string error;
                    const auto  anchors = gpos::MarkPositioning::parse(std::as_bytes(std::span{bytes.data(), bytes.size()}), error);
                    Assertions::require(anchors.has_value(), "does not parse: {}", error);
                    return anchors->offset(gpos::Script::Latin, gpos::Target::Mark, circumflex, acute);
                };
                checks.expect(offset(font).has_value(), "the shipped font stacks an acute on a circumflex");

                // The same lookups reached through the required feature: each default language system's `mkmk` entry is
                // moved out of its index array into `requiredFeatureIndex`.
                std::string       moved       = font;
                const std::size_t scriptList  = table + u16(table + 4);
                const std::size_t featureList = table + u16(table + 6);
                const auto        put         = [&moved](std::size_t at, std::size_t value) {
                    moved[at]     = static_cast<char>(value >> 8);
                    moved[at + 1] = static_cast<char>(value & 0xFF);
                };
                std::size_t rewritten = 0;
                for (std::size_t i = 0; i < u16(scriptList); ++i) {
                    const std::size_t script = scriptList + u16(scriptList + 6 + 6 * i);
                    if (u16(script) == 0) {
                        continue;
                    }
                    const std::size_t language = script + u16(script);
                    const std::size_t count    = u16(language + 4);
                    for (std::size_t f = 0; f < count; ++f) {
                        const std::size_t index = u16(language + 6 + 2 * f);
                        if (u16(language + 2) == 0xFFFF && moved.compare(featureList + 2 + 6 * index, 4, "mkmk") == 0) {
                            put(language + 2, index);
                            put(language + 6 + 2 * f, u16(language + 6 + 2 * (count - 1)));
                            put(language + 4, count - 1);
                            ++rewritten;
                            break;
                        }
                    }
                }
                checks.expect(rewritten > 0, "a language system names mkmk");
                checks.expect(offset(moved).has_value(), "a required feature is read");
                font[mkmk + 3] = static_cast<char>(font[mkmk + 3] | 0x08);
                checks.expect(!offset(font).has_value(), "with IgnoreMarks the lookup skips both marks");

                // alpha + U+0313 composes to U+1F00, which the v1 repertoire does not admit.
                checks.expect(mdux::tools::normalize::nfc(U"\u03B1\u0313") == U"\u1F00", "composed to Greek Extended");
                const Baked greek = bakeString(U"\u03B1\u0313");
                checks.expect(!greek.outputs.has_value() && greek.code == "TXT026", "refused as " + greek.code);
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register kerningAcrossMark{
    "A kerned pair a mark separates is kerned only where the font's kern lookups skip the mark", "evidence-unit", [] {
        return speclab::Test("text-shaping-kerning-across-mark")
            .Given("dejavu-ui, whose kern lookups carry no IgnoreMarks flag, and the pair T o it kerns by a third of an em", [] {})
            .When("a macron stands between T and o, and when it does not", [] {})
            .Then("the pair is kerned only without the mark, as the font's own engine would",
                  [] {
                      mdux::spec::Checks checks;
                      const auto font = mdux::font::FontPackage::parse(slurp(fullFontRoot() / "generated/font/dejavu-ui/package.json"));
                      Assertions::require(font.has_value(), "the font package parses");
                      const std::int32_t kern = font->kerningFor(U'T', U'o');
                      Assertions::require(kern < -100, "dejavu-ui kerns T o strongly, by {}", kern);
                      const auto pixels = [&font](std::int64_t units) { return static_cast<std::int32_t>((units * font->pixelSize + font->unitsPerEm / 2) / font->unitsPerEm); };
                      const std::int64_t advance = font->find(U'T')->advanceWidth;
                      const auto xOfO = [](const Baked& baked) {
                          Assertions::require(baked.outputs.has_value(), "bakes: {}", baked.code);
                          const auto at = placements(*baked.outputs);
                          return at.back().x;
                      };
                      checks.expect(xOfO(bakeString(U"To")) == pixels(advance + kern), "T o is kerned");
                      checks.expect(xOfO(bakeString(U"T\u0304o")) == pixels(advance), "T, a macron, o is not: the lookups stop at the mark");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register truncatedGpos{
    "A truncated or absent GPOS table is refused rather than read in part", "evidence-unit", [] {
        return speclab::Test("text-shaping-gpos-refusals")
            .Given("the committed font file", [] {})
            .When("it is cut short", [] {})
            .Then("no anchor is returned", [] {
                mdux::spec::Checks checks;
                const std::string  font  = slurp(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/dejavu-ui/DejaVuSans.ttf");
                const auto         bytes = std::as_bytes(std::span{font.data(), font.size()});
                std::string        error;
                checks.expect(mdux::tools::gpos::MarkPositioning::parse(bytes, error).has_value(), "the whole file reads: " + error);
                // The GPOS record of the table directory, to cut inside the table itself.
                const auto at = font.find("GPOS");
                Assertions::require(at != std::string::npos && at < 1024, "no GPOS record");
                std::size_t offset = 0;
                for (std::size_t i = 0; i < 4; ++i) {
                    offset = (offset << 8) | std::to_integer<std::size_t>(bytes[at + 8 + i]);
                }
                for (const std::size_t length : {std::size_t{0}, std::size_t{12}, std::size_t{4096}, offset + 100}) {
                    checks.expect(!mdux::tools::gpos::MarkPositioning::parse(bytes.first(length), error).has_value(),
                                  std::format("{} bytes are refused", length));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register otherFonts{
    "A [fonts] table positions a key with another font, and a wrong table is refused",
    "evidence-unit",
    [] {
        return speclab::Test("text-bake-other-fonts")
            .Given("a text recipe naming a second font for a key", [] {})
            .When("it is parsed and baked", [] {})
            .Then("the run records its font, and each malformed table or page bound has its own code",
                  [] {
                      mdux::spec::Checks checks;
                      const Baked        other = bakeString(U"Ab", "[fonts]\nkeys = [\"K\"]\npackages = [\"generated/font/dejavu-ui-12/package.json\"]\n");
                      Assertions::require(other.outputs.has_value(), "it bakes: {}", other.code);
                      const auto package = mdux::text::TextPackage::parse(other.outputs->packageJson);
                      checks.expect(package.has_value() && package->runs.front().atlas == "dejavu-ui-12" && package->atlasId == "dejavu-ui",
                                    "the run names the font that positioned it");

                      const auto refused = [&checks](std::string_view table, std::string_view what) {
                          const std::string            text = std::format("[package]\nid = \"f\"\natlas = \"dejavu-ui\"\nlocale = \"en-US\"\n"
                                                                          "font = \"generated/font/dejavu-ui/package.json\"\nsidecar = \"runs.bin\"\n\n"
                                                                          "[strings]\nkeys = [\"K\"]\nvalues = [\"a\"]\n{}",
                                                               table);
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = bake::parseRecipe(text, "f.toml", diagnostics);
                          checks.expect(!recipe.has_value() && !diagnostics.empty() && diagnostics.front().code == "TXT036", std::string{what});
                      };
                      refused("[fonts]\nkeys = [\"K\"]\npackages = []\n", "arrays of different lengths");
                      refused("[fonts]\nkeys = [\"Z\"]\npackages = [\"x.json\"]\n", "a key that is no string");
                      refused("[fonts]\nkeys = [\"K\"]\npackages = [\"generated/font/dejavu-ui/package.json\"]\n", "the recipe's own font");

                      const std::string font = slurp(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/dejavu-ui-12.toml");
                      for (const std::string_view bound : {"maxPages   = 17", "maxPages   = 0"}) {
                          std::string text = font;
                          text.replace(text.find("maxPages   = 2"), 14, bound);
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = bake::parseRecipe(text, "p.toml", diagnostics);
                          checks.expect(!recipe.has_value() && !diagnostics.empty() && diagnostics.front().code == "TXT035", std::string{bound});
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
