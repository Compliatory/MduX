// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/text
// Role: Glyph subsetting of static text (#453): dynamic ranges stay whole, static glyphs follow the strings, and a glyph
//       that cannot be drawn fails the bake.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-041 Static text is subset at bake time
// LLM: Every case bakes into its own temporary repository; only the last one reads the committed recipes.

import std;
import speclab;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.tools.cli;
import mdux.tools.textbake;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace bake = mdux::tools::textbake;
namespace cli  = mdux::tools::cli;
using speclab::core::Assertions;

[[nodiscard]] std::string slurp(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "cannot open {}", path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void put(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary | std::ios::trunc} << text;
}

/// A temporary repository holding the real face and nothing else, removed with the fixture.
struct Repository {
    std::filesystem::path root;

    Repository() {
        std::random_device seed;
        root = std::filesystem::temp_directory_path() / std::format("mdux-subset-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(root / "recipes/font");
        std::filesystem::copy_file(std::filesystem::path{MDUX_REPO_ROOT} / "recipes/font/dejavu-ui/DejaVuSans.ttf", root / "recipes/font/face.ttf");
    }
    ~Repository() {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
    Repository(const Repository&)            = delete;
    Repository& operator=(const Repository&) = delete;
};

/// Digits are dynamic; Latin-1 is approved for static strings only.
constexpr std::string_view fontRecipe = "[package]\nid = \"f\"\nsource = \"recipes/font/face.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n"
                                        "[locales]\nids = [\"en-US\"]\n"
                                        "[charset]\nnames = [\"ascii\", \"latin1\"]\nfirstCodePoints = [32, 192]\nlastCodePoints = [126, 255]\n"
                                        "[subset]\ntexts = [\"recipes/text/t.toml\"]\nnames = [\"digits\"]\nfirstCodePoints = [48]\nlastCodePoints = [57]\n";

[[nodiscard]] std::string textRecipe(std::string_view id, std::string_view value) {
    return std::format("[package]\nid = \"{}\"\natlas = \"f\"\nlocale = \"en-US\"\nfont = \"generated/font/f/package.json\"\nsidecar = \"runs.bin\"\n"
                       "[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n",
                       id,
                       value);
}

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

[[nodiscard]] mdux::font::FontPackage packageOf(const Result& result) {
    Assertions::require(result.outputs.has_value(), "the font bakes: {}", result.code);
    auto package = mdux::font::FontPackage::parse(result.outputs->packageJson);
    Assertions::require(package.has_value(), "the font package parses");
    return std::move(*package);
}

const mdux::spec::Register subsetKeepsDynamicWhole{
    "A subset font bakes its dynamic ranges whole and only the static glyphs its strings need, and says why", "evidence-unit", [] {
        return speclab::Test("textbake-subset-contents")
            .Given("a font whose digits are dynamic and one string using é and a", [] {})
            .When("the font is baked twice", [] {})
            .Then("it holds all ten digits and the string's glyphs, permits only the digits, and records provenance",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      put(repository.root / "recipes/text/t.toml", textRecipe("t", "é a 7"));
                      const Result first = run(repository, "recipes/font/f.toml", fontRecipe);
                      const auto   font  = packageOf(first);
                      checks.expect(font.glyphs.size() == 13, std::format("ten digits, space, a and é: got {}", font.glyphs.size()));
                      for (char32_t digit = U'0'; digit <= U'9'; ++digit) {
                          checks.expect(font.find(digit) != nullptr && font.permits(digit), "a dynamic digit no string uses is still baked");
                      }
                      checks.expect(font.find(U'é') != nullptr && !font.permits(U'é') && font.find(U'b') == nullptr,
                                    "static glyphs follow the strings and stay outside the restricted charset");

                      const auto report = mdux::evidence::BakeReport::parse(first.outputs->reportJson);
                      Assertions::require(report.has_value(), "the report parses");
                      checks.expect(report->inputs.size() == 2 && report->inputs[1].path == "recipes/text/t.toml", "the strings are an input");
                      checks.expect(first.outputs->reportJson.find("text:t/K") != std::string::npos
                                        && first.outputs->reportJson.find("dynamic:digits") != std::string::npos,
                                    "each glyph names what required it");

                      const Result again = run(repository, "recipes/font/f.toml", fontRecipe);
                      checks.expect(again.outputs.has_value() && again.outputs->packageJson == first.outputs->packageJson
                                        && again.outputs->reportJson == first.outputs->reportJson && again.outputs->sidecar == first.outputs->sidecar,
                                    "the bake is deterministic");

                      put(repository.root / "recipes/text/t.toml", textRecipe("t", "è a 7"));
                      const Result changed = run(repository, "recipes/font/f.toml", fontRecipe);
                      checks.expect(packageOf(changed).find(U'è') != nullptr && changed.outputs->sidecar != first.outputs->sidecar
                                        && changed.outputs->reportJson != first.outputs->reportJson,
                                    "a changed string re-bakes the atlas");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register subsetFailsClosed{"A string a subset font cannot draw fails the bake, and so does a list that is wrong", "evidence-unit", [] {
    return speclab::Test("textbake-subset-refusals")
        .Given("a subset font and its listed text recipe", [] {})
        .When("strings outside the repertoire, unlisted recipes and malformed tables are baked", [] {})
        .Then("each is refused with its code",
              [] {
                  mdux::spec::Checks checks;
                  const Repository   repository;
                  const auto         code = [&](std::string_view value, std::string_view recipe = fontRecipe) {
                      put(repository.root / "recipes/text/t.toml", textRecipe("t", value));
                      return run(repository, "recipes/font/f.toml", recipe).code;
                  };
                  checks.expect(code("α") == "TXT039", "a code point the recipe does not approve");

                  put(repository.root / "recipes/text/t.toml", textRecipe("t", "a"));
                  std::vector<cli::Diagnostic> diagnostics;
                  const Result                 font = run(repository, "recipes/font/f.toml", fontRecipe);
                  Assertions::require(font.outputs.has_value() && bake::write(*font.outputs, repository.root / "generated/font/f", diagnostics), "the font");
                  const std::string unlisted = textRecipe("other", "z");
                  checks.expect(run(repository, "recipes/text/other.toml", unlisted).code == "TXT024",
                                "a recipe the font does not list finds its glyph missing");

                  const auto with = [](std::string_view from, std::string_view to) {
                      std::string text{fontRecipe};
                      text.replace(text.find(from), from.size(), to);
                      return text;
                  };
                  checks.expect(code("a", with("recipes/text/t.toml", "recipes/text/none.toml")) == "TXT038", "a listed recipe that is not there");
                  checks.expect(code("a", with("texts = [\"recipes/text/t.toml\"]", "texts = []")) == "TXT037", "an empty list");
                  checks.expect(code("a", with("lastCodePoints = [57]", "lastCodePoints = [200]")) == "TXT037", "a dynamic range outside [charset]");
                  put(repository.root / "recipes/text/t.toml",
                      "[package]\nid = \"t\"\natlas = \"g\"\nlocale = \"en-US\"\nfont = \"generated/font/g/package.json\"\nsidecar = \"runs.bin\"\n"
                      "[strings]\nkeys = [\"K\"]\nvalues = [\"a\"]\n");
                  checks.expect(run(repository, "recipes/font/f.toml", fontRecipe).code == "TXT038", "a listed recipe that draws nothing in this font");
                  checks.raise();
              })
        .Execute();
}};

const mdux::spec::Register committedRecipesAreListed{
    "Every committed text recipe is listed by each subset font it draws in", "evidence-unit", [] {
        return speclab::Test("textbake-subset-committed-lists")
            .Given("the committed font and text recipes", [] {})
            .When("each string's font is compared with that font's [subset] list", [] {})
            .Then("none is missing, so report.json's provenance is complete",
                  [] {
                      mdux::spec::Checks          checks;
                      const std::filesystem::path repository{MDUX_REPO_ROOT};
                      std::size_t                 seen = 0;
                      for (const auto& entry : std::filesystem::directory_iterator{repository / "recipes/text"}) {
                          const std::string            path = "recipes/text/" + entry.path().filename().string();
                          std::vector<cli::Diagnostic> diagnostics;
                          const auto                   recipe = bake::parseRecipe(slurp(entry.path()), path, diagnostics);
                          Assertions::require(recipe.has_value(), "'{}' parses", path);
                          std::set<std::string> fonts;
                          for (const bake::TextString& string : recipe->strings) {
                              const auto other = std::ranges::find(recipe->fontOverrides, string.key, &bake::FontOverride::key);
                              fonts.insert(other == recipe->fontOverrides.end() ? recipe->fontPackage : other->fontPackage);
                          }
                          for (const std::string& font : fonts) {
                              const std::string id         = std::filesystem::path{font}.parent_path().filename().string();
                              const std::string fontPath   = std::format("recipes/font/{}.toml", id);
                              const auto        fontParsed = bake::parseRecipe(slurp(repository / fontPath), fontPath, diagnostics);
                              Assertions::require(fontParsed.has_value() && fontParsed->font.has_value(), "'{}' parses", fontPath);
                              const auto& listed = fontParsed->font->subsetTexts;
                              if (listed.empty()) {
                                  continue;
                              }
                              ++seen;
                              checks.expect(std::ranges::find(listed, path) != listed.end(), std::format("{} lists {}", fontPath, path));
                          }
                      }
                      checks.expect(seen > 0, "at least one committed font is subset");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace

namespace {

/// A committed message recipe with one passage replaced, baked in memory against the repository.
[[nodiscard]] std::vector<cli::Diagnostic> bakeAltered(std::string_view recipe, std::string_view from, std::string_view to) {
    const std::filesystem::path repo{MDUX_REPO_ROOT};
    std::ifstream               in{repo / recipe, std::ios::binary};
    std::string                 text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    const auto                  at = text.find(from);
    Assertions::require(at != std::string::npos, "the committed recipe holds '{}'", from);
    text.replace(at, from.size(), to);
    std::vector<cli::Diagnostic> diagnostics;
    if (const auto parsed = bake::parseRecipe(text, recipe, diagnostics); parsed.has_value()) {
        const auto outputs = bake::run(*parsed, recipe, std::as_bytes(std::span{text.data(), text.size()}), repo, diagnostics);
        Assertions::require(outputs.has_value() == diagnostics.empty(), "a bake either succeeds or says why not");
    }
    return diagnostics;
}

const mdux::spec::Register messagesAreCompleteOrRefused{
    "A message missing a plural form, a slot or a clock field is not baked",
    "evidence-unit",
    [] {
        return speclab::Test("textbake-message-refusals")
            .Given("the committed locale panel recipes", [] {})
            .When("a form, a slot or a field is taken away", [] {})
            .Then("each bake is refused with its code", [] {
                mdux::spec::Checks checks;
                const auto         expect = [&checks](std::string_view recipe, std::string_view from, std::string_view to, std::string_view code) {
                    const auto diagnostics = bakeAltered(recipe, from, to);
                    checks.expect(!diagnostics.empty() && diagnostics.front().code == code,
                                  std::format("'{}' -> '{}' is {}, got {}", from, to, code, diagnostics.empty() ? "nothing" : diagnostics.front().code));
                };
                constexpr std::string_view russian = "recipes/text/locale-panel-ru-ru.toml";
                constexpr std::string_view english = "recipes/text/locale-panel-en-us.toml";
                expect(russian, R"("one", "few", "many", "other")", R"("one", "one2", "many", "other")", "TXT046");
                expect(english, R"("one", "other", "other")", R"("one", "few", "other")", "TXT046");
                expect(english, "Infuse {fluid} at {rate}", "Infuse at {rate}", "TXT047");
                expect(english, "Infuse {fluid} at {rate}", "Infuse {fluid} at {rate} {dose}", "TXT047");
                expect(english, "{hour12}:{minute}:{second} {period}", "{hour12}:{minute}:{second}", "TXT045");
                expect(english, R"("mL-per-h", ""])", R"("litres", ""])", "TXT045");
                expect(english, "minus     = \"-\"", "minus     = \".\"", "TXT005");
                // Eleven digits is one more than a field draws.
                expect(english, R"("##", "##.#", ""])", R"("##", "##########.#", ""])", "TXT045");
                checks.raise();
            })
            .Execute();
    }};

}  // namespace
