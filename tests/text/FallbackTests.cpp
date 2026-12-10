// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/text
// Role: Font fallback chains resolved at bake time (#454): which face draws each glyph, on which baseline and in which
//       units, and every case that fails the bake instead of substituting.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-042 Font fallback chains are resolved at bake time
// LLM: Cases bake the two committed faces from a temporary repository; the code points chosen depend on what each
//      face maps (Noto draws U+0526 and DejaVu does not, DejaVu draws U+06B8 and Noto does not).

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

void put(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary | std::ios::trunc} << text;
}

/// A temporary repository holding the two real faces, removed with the fixture.
struct Repository {
    std::filesystem::path root;

    Repository() {
        std::random_device seed;
        root = std::filesystem::temp_directory_path() / std::format("mdux-fallback-{:08x}{:08x}", seed(), seed());
        std::filesystem::create_directories(root / "recipes/font");
        const std::filesystem::path repo{MDUX_REPO_ROOT};
        std::filesystem::copy_file(repo / "recipes/font/dejavu-ui/DejaVuSans.ttf", root / "recipes/font/dejavu.ttf");
        std::filesystem::copy_file(repo / "recipes/font/noto-sans/NotoSans-Regular.ttf", root / "recipes/font/noto.ttf");
    }
    ~Repository() {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }
    Repository(const Repository&)            = delete;
    Repository& operator=(const Repository&) = delete;
};

/// `ranges` are the `[charset]` arrays; `tail` is whatever follows, `[fallback]` included.
[[nodiscard]] std::string fontRecipe(std::string_view source, std::string_view ranges, std::string_view tail) {
    return std::format("[package]\nid = \"f\"\nsource = \"recipes/font/{}.ttf\"\nsidecar = \"atlas.bin\"\npixelSize = 16\n"
                       "[locales]\nids = [\"en-US\"]\n[charset]\n{}\n{}",
                       source,
                       ranges,
                       tail);
}

/// Space, capital letters, and U+0526..U+0527, which only the second face draws.
constexpr std::string_view mixedRanges = "names = [\"space\", \"capitals\", \"shha\"]\nfirstCodePoints = [32, 65, 1318]\nlastCodePoints = [32, 90, 1319]";
constexpr std::string_view notoFallback = "[fallback]\nsources = [\"recipes/font/noto.ttf\"]\n";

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

const mdux::spec::Register chainResolvesInOrder{
    "A fallback chain draws each glyph with the first face that has it, on one baseline, and records the face", "evidence-unit", [] {
        return speclab::Test("textbake-fallback-resolution")
            .Given("DejaVu Sans with Noto Sans behind it, and a charset only the two together cover", [] {})
            .When("the font is baked", [] {})
            .Then("the report names each glyph's face, and the borrowed glyphs sit on the baseline in the first face's units",
                  [] {
                      mdux::spec::Checks checks;
                      const Repository   repository;
                      const Result       baked = run(repository, "recipes/font/f.toml", fontRecipe("dejavu", mixedRanges, notoFallback));
                      const auto         font  = packageOf(baked);
                      checks.expect(font.unitsPerEm == 2048, "the package keeps the first face's units");
                      const auto* borrowed = font.find(U'Ԧ');
                      const auto* own      = font.find(U'H');
                      Assertions::require(borrowed != nullptr && own != nullptr, "both glyphs are baked");
                      // Noto's advance for U+0527 is 642 of 1000 units, so 1315 of DejaVu's 2048.
                      const auto* small = font.find(U'ԧ');
                      checks.expect(small != nullptr && small->advanceWidth == 1315, "a borrowed advance is rescaled");
                      checks.expect(borrowed->bitmapOriginY == own->bitmapOriginY, "capitals of both faces reach the same height above one baseline");
                      const std::string& report = baked.outputs->reportJson;
                      checks.expect(report.contains(R"("codePoint": 72,)") && report.contains(R"("face": "recipes/font/noto.ttf")")
                                        && report.contains(R"("face": "recipes/font/dejavu.ttf")"),
                                    "the report names a face per glyph");
                      checks.expect(report.contains(R"("lineBox")"), "the line box every borrowed glyph was held to is recorded");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register chainFailsClosed{"A chain that cannot draw a glyph as asked fails the bake instead of substituting", "evidence-unit", [] {
    return speclab::Test("textbake-fallback-refusals")
        .Given("chains that miss a glyph, overflow the line, borrow a mark, or are written wrongly", [] {})
        .When("each is baked", [] {})
        .Then("each is refused with its own code",
              [] {
                  mdux::spec::Checks checks;
                  const Repository   repository;
                  const auto expect = [&](std::string_view code, std::string_view text, std::string_view what) {
                      const Result result = run(repository, "recipes/font/f.toml", text);
                      checks.expect(!result.outputs.has_value() && result.code == code, std::format("{}: expected {}, got {}", what, code, result.code));
                  };
                  // Without the second face the same charset is not drawable; with it, Ethiopic is drawn by neither.
                  const std::string alone = fontRecipe("dejavu", mixedRanges, "");
                  const Result      without = run(repository, "recipes/font/f.toml", alone);
                  checks.expect(!without.outputs.has_value(), "no face outside the chain is consulted");
                  checks.expect(without.code == "TXT014", std::format("the missing glyph is TXT014, got {}", without.code));
                  expect("TXT014", fontRecipe("dejavu", "names = [\"ethiopic\"]\nfirstCodePoints = [4608]\nlastCodePoints = [4608]", notoFallback),
                         "a code point no face of the chain draws");
                  expect("TXT041",
                         fontRecipe("noto", "names = [\"capitals\", \"arabic\"]\nfirstCodePoints = [65, 1720]\nlastCodePoints = [90, 1720]",
                                    "[fallback]\nsources = [\"recipes/font/dejavu.ttf\"]\n"),
                         "a borrowed glyph that leaves the first face's line box");
                  expect("TXT042",
                         fontRecipe("dejavu", mixedRanges, std::format("{}[marks]\nnames = [\"m\"]\nfirstCodePoints = [848]\nlastCodePoints = [848]\n", notoFallback)),
                         "a combining mark only a fallback face draws");
                  for (const std::string_view sources : {"[]", "[\"recipes/font/dejavu.ttf\"]", "[\"recipes/font/noto.ttf\", \"recipes/font/noto.ttf\"]",
                                                         "[\"recipes/font/absent.ttf\"]"}) {
                      expect("TXT040", fontRecipe("dejavu", mixedRanges, std::format("[fallback]\nsources = {}\n", sources)), sources);
                  }
                  checks.raise();
              })
        .Execute();
}};

const mdux::spec::Register markOnBorrowedLetter{"No mark is placed on a letter a fallback face drew", "evidence-unit", [] {
    return speclab::Test("textbake-fallback-mark")
        .Given("a chain with an acute in the first face", [] {})
        .When("a string puts it on a first-face letter and then on a borrowed one", [] {})
        .Then("the first bakes and the second is refused as unanchored",
              [] {
                  mdux::spec::Checks checks;
                  const Repository   repository;
                  const auto text = [](std::string_view value) {
                      return std::format("[package]\nid = \"t\"\natlas = \"f\"\nlocale = \"en-US\"\nfont = \"generated/font/f/package.json\"\n"
                                         "sidecar = \"runs.bin\"\n[strings]\nkeys = [\"K\"]\nvalues = [\"{}\"]\n",
                                         value);
                  };
                  // DejaVu's `ccmp` gives the acute after a capital another glyph, which `[shaping]` bakes.
                  std::filesystem::create_directories(repository.root / "recipes/text");
                  std::ofstream{repository.root / "recipes/text/shaped.toml", std::ios::binary} << text("Q\\u0301\\u0527");
                  const std::string font = fontRecipe(
                      "dejavu", mixedRanges,
                      std::format("{}[marks]\nnames = [\"acute\"]\nfirstCodePoints = [769]\nlastCodePoints = [769]\n[shaping]\ntexts = [\"recipes/text/shaped.toml\"]\n",
                                  notoFallback));
                  const Result baked = run(repository, "recipes/font/f.toml", font);
                  Assertions::require(baked.outputs.has_value(), "the font bakes: {}", baked.code);
                  std::vector<cli::Diagnostic> diagnostics;
                  Assertions::require(bake::write(*baked.outputs, repository.root / "generated/font/f", diagnostics), "the font is written");
                  // Q has no precomposed acute, so both strings reach mark positioning.
                  const Result own      = run(repository, "recipes/text/t.toml", text("Q\\u0301\\u0527"));
                  const Result borrowed = run(repository, "recipes/text/t.toml", text("\\u0527\\u0301"));
                  checks.expect(own.outputs.has_value(), std::format("a mark on a first-face letter beside a borrowed one bakes: {}", own.code));
                  checks.expect(!borrowed.outputs.has_value() && borrowed.code == "TXT031", std::format("expected TXT031, got {}", borrowed.code));
                  checks.raise();
              })
        .Execute();
}};

const mdux::spec::Register wrappedLinesMustNotCollide{"A line advance that puts a borrowed glyph on the line above fails the bake", "evidence-unit", [] {
    return speclab::Test("textbake-fallback-line-advance")
        .Given("a chained font and a wrapped string of borrowed letters", [] {})
        .When("it is baked with a generous line advance and with a cramped one", [] {})
        .Then("only the generous one bakes",
              [] {
                  mdux::spec::Checks checks;
                  const Repository   repository;
                  const Result       font = run(repository, "recipes/font/f.toml", fontRecipe("dejavu", mixedRanges, notoFallback));
                  Assertions::require(font.outputs.has_value(), "the font bakes: {}", font.code);
                  std::vector<cli::Diagnostic> diagnostics;
                  Assertions::require(bake::write(*font.outputs, repository.root / "generated/font/f", diagnostics), "the font is written");
                  const auto text = [](int lineAdvance) {
                      return std::format("[package]\nid = \"t\"\natlas = \"f\"\nlocale = \"en-US\"\nfont = \"generated/font/f/package.json\"\n"
                                         "sidecar = \"runs.bin\"\n[strings]\nkeys = [\"K\"]\nvalues = [\"\\u0526 \\u0526\"]\n"
                                         "[wrap]\nlineAdvance = {}\nkeys = [\"K\"]\nmaxWidths = [14]\n",
                                         lineAdvance);
                  };
                  const Result roomy   = run(repository, "recipes/text/t.toml", text(20));
                  const Result cramped = run(repository, "recipes/text/t.toml", text(10));
                  checks.expect(roomy.outputs.has_value(), std::format("a 20px advance keeps the lines apart: {}", roomy.code));
                  checks.expect(!cramped.outputs.has_value() && cramped.code == "TXT043", std::format("expected TXT043, got {}", cramped.code));
                  checks.raise();
              })
        .Execute();
}};

}  // namespace
