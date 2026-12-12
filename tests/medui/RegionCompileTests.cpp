// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for compiling a `RegionSelector` (#549): every refusal names its code.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-084 RegionSelector, named hit regions over a baked image
// LLM: a case here compiles a whole screen against the committed picture, font and text packages. The refusals are
//      what keep a press from naming the wrong site.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.parser;
import mdux.tools.medui.serialize;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/RegionProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/region-probe.toml";

constexpr std::string_view right = "region(\"STR-REGION-ARM-RIGHT\", 64px, 64px, 40px, 152px, \"SRS-R\")";
constexpr std::string_view left  = "region(\"STR-REGION-ARM-LEFT\", 216px, 64px, 40px, 152px, \"SRS-L\")";

[[nodiscard]] std::string screen(std::string_view regions, std::string_view size = "width: 320px; height: 288px;", std::string_view image = "body-map") {
    return std::format("Screen RegionProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n"
                       "    RegionSelector {{ id: site; {} image: img(\"{}\"); source: \"ui.site\"; requirement: \"SRS-1\"; regions: [{}]; }}\n}}\n",
                       size,
                       image,
                       regions);
}

struct Compiled {
    std::vector<cli::Diagnostic> diagnostics;
    bool                         built{false};

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) { return each.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source) {
    std::string recipe = std::format("[package]\nid = \"region-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n";
    recipe += "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += "[images]\npackages = [\"generated/image/body-map/package.json\"]\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
              "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
              "\"generated/text/gallery-vi-vn/package.json\"]\n";
    Compiled   result;
    const auto parsed = md::parseRecipe(recipe, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.built = md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader)
                       .has_value();
    return result;
}

const mdux::spec::Register regionCompile{
    "A RegionSelector whose regions could not name one site is refused with its own code",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-compile")
            .Given("screens holding a RegionSelector over the committed body map", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         both    = std::format("{}, {}", right, left);
                      const auto         refused = [&](const std::string& source, std::string_view code, std::string_view what) {
                          const auto result = compile(source);
                          checks.expect(!result.built && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };
                      const auto with = [&](std::string_view second) {
                          return screen(std::format("{}, {}", right, second));
                      };
                      const auto accepted = compile(screen(both));
                      checks.expect(accepted.built, std::format("two sites compile: {}", accepted.first()));
                      const auto touching = compile(with("region(\"STR-REGION-CHEST\", 104px, 64px, 96px, 80px, \"SRS-C\")"));
                      checks.expect(touching.built, std::format("neighbours may share an edge: {}", touching.first()));

                      refused(with("region(\"STR-REGION-CHEST\", 103px, 64px, 96px, 80px, \"SRS-C\")"), "MDUX-X067", "one shared column");
                      refused(with("region(\"STR-REGION-ARM-LEFT\", 281px, 64px, 40px, 152px, \"SRS-L\")"), "MDUX-X068", "a region past the right edge");
                      refused(with("region(\"STR-REGION-ARM-LEFT\", 216px, 105px, 40px, 152px, \"SRS-L\")"), "MDUX-X068", "a region past the bottom");
                      refused(with("region(\"STR-REGION-ARM-RIGHT\", 216px, 64px, 40px, 152px, \"SRS-L\")"), "MDUX-X006", "a repeated ID");
                      refused(with("region(\"STR-REGION-ARM-LEFT\", 216px, 64px, 31px, 152px, \"SRS-L\")"), "MDUX-X070", "a region too narrow");
                      refused(with("region(\"STR-REGION-ARM-LEFT\", 216px, 64px, 40px, 152px, \"\")"), "MEDUI-E033", "no requirement");
                      refused(with("region(\"STR-NOT-A-KEY\", 216px, 64px, 40px, 152px, \"SRS-L\")"), "MEDUI-E031", "a region with no name");
                      refused(screen(""), "MEDUI-E033", "no region");
                      refused(screen(both, "width: 321px; height: 288px;"), "MEDUI-E055", "a node wider than the picture");
                      refused(screen(both, "width: 320px; height: 256px;"), "MEDUI-E055", "no room for the name");
                      refused(screen(both, "width: 320px; height: 288px;", "absent"), "MEDUI-E035", "an unknown picture");
                      std::string many{right};
                      for (int index = 0; index < 16; ++index) {
                          many += std::format(", {}", left);
                      }
                      refused(screen(many), "MDUX-X013", "seventeen regions");
                      refused(screen("region(\"STR-DIALOG-CANCEL\", 64px, 64px, 40px, 152px, \"SRS-R\"), "
                                     "region(\"STR-LIMIT-CANCEL\", 216px, 64px, 40px, 152px, \"SRS-L\")"),
                              "MDUX-X069",
                              "two sites whose names read alike");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionSerialises{
    "A region list is written back as it was read",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-serialise")
            .Given("a parsed RegionSelector", [] {})
            .When("it is serialised and parsed again", [] {})
            .Then("the two spellings are the same",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         first = md::parse(screen(std::format("{}, {}", right, left)), std::string{probeSource});
                      Assertions::require(first.screen.has_value(), "the probe parses");
                      const std::string written = md::serializeScreen(*first.screen);
                      const auto        again   = md::parse(written, std::string{probeSource});
                      Assertions::require(again.screen.has_value(), "what was written parses");
                      checks.expect(md::serializeScreen(*again.screen) == written, "unchanged");
                      checks.expect(written.contains(right) && written.contains(left), "each region as written");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
