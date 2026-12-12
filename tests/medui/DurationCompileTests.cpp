// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `Timer`, `Countdown` and `Stopwatch` (#545): what is accepted, each
//       refusal, and what a package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-080 Time-critical displays over fixed duration formats
// LLM: each rule of #545 has a refusal here; add one when a rule is added.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/DurationProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/duration-probe.toml";

[[nodiscard]] std::string probe(std::string_view component, std::string_view members) {
    return std::format("Screen DurationProbe {{\n    layout: Vertical {{ spacing: 8px; padding: 8px; }}\n    surface: 800px, 600px;\n"
                       "    {} {{ id: d; source: \"S\"; color: Theme.Colors.Title; {} }}\n}}\n",
                       component,
                       members);
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) {
            return each.code == code;
        });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

using Replacements = std::map<std::string, std::vector<std::byte>>;

[[nodiscard]] Compiled compile(const std::string& source, const Replacements& replacements = {}, std::string_view extra = {}) {
    std::string recipe = std::format("[package]\nid = \"duration-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n"
              "[budget]\nmaxVertices = 32768\nmaxIndices = 49152\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
              "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
              "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
              "\"generated/text/gallery-vi-vn/package.json\"]\n";
    recipe += extra;
    Compiled   result;
    const auto parsed = md::parseRecipe(recipe, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        for (const auto& [suffix, bytes] : replacements) {
            if (path.generic_string().ends_with(suffix)) {
                return bytes;
            }
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

[[nodiscard]] std::string sized(std::string_view format, std::string_view width = "320px", std::string_view height = "48px") {
    return std::format("width: {}; height: {}; format: {};", width, height, format);
}

/// A probe with a sample, which a screen with a duration display must declare.
[[nodiscard]] Compiled compileDuration(const std::string& source, std::string_view sample = "61000") {
    return compile(source, {}, std::format("\n[samples]\nnodes = [\"d\"]\nvalues = [\"{}\"]\n", sample));
}

void valid(std::string_view component) {
    mdux::spec::Checks checks;
    for (const std::string_view format : {"MinutesSeconds", "HoursMinutesSeconds"}) {
        const Compiled built = compileDuration(probe(component, sized(format)));
        Assertions::require(built.outputs.has_value(), "{} {} compiles: {}", component, format, built.first());
        const std::string& package = built.outputs->packageJson;
        checks.expect(package.contains(std::format("\"kind\": \"{}\"", component)), "the package names the component");
        checks.expect(package.contains(std::format("\"format\": \"{}\"", format)), "and the format");
    }
    checks.raise();
}

const mdux::spec::Register timerValid{"timer-valid", "evidence-unit", [] {
                                          return speclab::Test("timer-valid")
                                              .Given("a Timer in each format", [] {})
                                              .When("it is compiled", [] {})
                                              .Then("it is accepted", [] { valid("Timer"); })
                                              .Execute();
                                      }};

const mdux::spec::Register countdownValid{"countdown-valid", "evidence-unit", [] {
                                              return speclab::Test("countdown-valid")
                                                  .Given("a Countdown in each format", [] {})
                                                  .When("it is compiled", [] {})
                                                  .Then("it is accepted", [] { valid("Countdown"); })
                                                  .Execute();
                                          }};

const mdux::spec::Register stopwatchValid{"stopwatch-valid", "evidence-unit", [] {
                                              return speclab::Test("stopwatch-valid")
                                                  .Given("a Stopwatch in each format", [] {})
                                                  .When("it is compiled", [] {})
                                                  .Then("it is accepted", [] { valid("Stopwatch"); })
                                                  .Execute();
                                          }};

const mdux::spec::Register durationFormatMembers{
    "duration-format-members",
    "evidence-unit",
    [] {
        return speclab::Test("duration-format-members")
            .Given("the closed set of duration formats", [] {})
            .When("it is spelled", [] {})
            .Then("it has two members that read back",
                  [] {
                      mdux::spec::Checks checks;
                      namespace ms = mdux::medui;
                      for (const auto format : {ms::DurationFormat::MinutesSeconds, ms::DurationFormat::HoursMinutesSeconds}) {
                          checks.expect(ms::durationFormatFromWire(ms::toWire(format)) == format, "a member reads back");
                      }
                      checks.expect(ms::rendering(ms::DurationFormat::MinutesSeconds) == "MM:SS", "MM:SS");
                      checks.expect(ms::rendering(ms::DurationFormat::HoursMinutesSeconds) == "HH:MM:SS", "HH:MM:SS");
                      checks.expect(!ms::durationFormatFromWire("TimeSeconds").has_value(), "a clock format is not one");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register unknownDurationFormat{
    "unknown-duration-format",
    "evidence-unit",
    [] {
        return speclab::Test("unknown-duration-format")
            .Given("displays written wrongly", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused with its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&](const Compiled& result, std::string_view code, std::string_view what) {
                          checks.expect(!result.outputs.has_value() && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };
                      for (const std::string_view component : {"Timer", "Countdown", "Stopwatch"}) {
                          refused(compileDuration(probe(component, sized("Seconds"))), "MEDUI-E034", "a format outside the set");
                          refused(compileDuration(probe(component, sized("\"MM:SS\""))), "MEDUI-E033", "a written pattern");
                          checks.expect(!compileDuration(probe(component, "width: 320px; height: 48px;")).outputs.has_value(), "no format by default");
                          refused(compileDuration(probe(component, sized("HoursMinutesSeconds", "100px"))), "MEDUI-E050", "a box too narrow");
                          refused(compileDuration(probe(component, sized("MinutesSeconds", "320px", "16px"))), "MEDUI-E050", "a box too short");
                          refused(compileDuration(probe(component, sized("MinutesSeconds", "40px"))), "MEDUI-E050", "no room beside the marks");
                      }
                      checks.expect(!compileDuration(probe("Timer", sized("MinutesSeconds")), "6000000").outputs.has_value(),
                                    "a sample past the format is refused");
                      checks.expect(!compileDuration(probe("Countdown", sized("MinutesSeconds")), "0").outputs.has_value(),
                                    "a running countdown sample of zero is refused");
                      checks.expect(!compile(probe("Timer", sized("MinutesSeconds"))).outputs.has_value(), "the screen must declare its samples");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
