// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `TrendChart` (#544): what is accepted, each refusal, and the axis a
//       package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-079 Trend charts over a host-supplied time axis
// LLM: each rule of #544 has a refusal here; add one when a rule is added.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/TrendProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/trend-probe.toml";

/// A valid trend, with the members a case changes replaced by name.
[[nodiscard]] std::string trend(std::initializer_list<std::pair<std::string_view, std::string_view>> changes = {}) {
    std::vector<std::pair<std::string_view, std::string_view>> members{
        {"width", "784px"},           {"height", "320px"},
        {"series", "2"},              {"max_points", "64"},
        {"time_span", "4 h"},         {"time_format", "TimeSeconds"},
        {"max_interval", "15 min"},   {"y_min", "40"},
        {"y_max", "160"},             {"colors", "[Theme.Colors.Title, Theme.Colors.Title]"},
        {"markers", "[t(\"STR-GA-TREND-ALARM\"), t(\"STR-GA-TREND-DRUG\")]"},
    };
    for (const auto& change : changes) {
        std::ranges::find(members, change.first, &std::pair<std::string_view, std::string_view>::first)->second = change.second;
    }
    std::string node = "id: t; source: \"S\"; axis_color: Theme.Colors.Title;";
    for (const auto& [name, value] : members) {
        if (!value.empty()) {
            node += std::format(" {}: {};", name, value);
        }
    }
    return std::format("Screen TrendProbe {{\n    layout: Vertical {{ spacing: 8px; padding: 8px; }}\n    surface: 800px, 600px;\n"
                       "    TrendChart {{ {} }}\n}}\n",
                       node);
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

[[nodiscard]] Compiled compile(const std::string& source, const Replacements& replacements = {}) {
    std::string recipe = std::format("[package]\nid = \"trend-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n"
              "[budget]\nmaxVertices = 32768\nmaxIndices = 49152\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
              "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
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

/// The committed fr-FR gallery text with the run of ITEM-2 rewritten as that of ITEM-1: another key, the same
/// picture. As `CarrierTests.cpp` does for states.
[[nodiscard]] Replacements frenchReadingAlike() {
    constexpr std::string_view packagePath = "generated/text/gallery-fr-fr/package.json";
    constexpr std::string_view runsPath    = "generated/text/gallery-fr-fr/runs.bin";
    const auto                 root        = std::filesystem::path{MDUX_REPO_ROOT};
    const auto                 bytes       = md::readFile(root / packagePath);
    auto                       runs        = md::readFile(root / runsPath);
    Assertions::require(bytes.has_value() && runs.has_value(), "the committed fr-FR package is readable");
    auto package = mdux::text::TextPackage::parse(std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    Assertions::require(package.has_value(), "the committed fr-FR package parses");
    const mdux::text::TextRun* source = package->find("STR-GA-ITEM-1");
    Assertions::require(source != nullptr, "ITEM-1 is committed");
    bool rewritten = false;
    for (mdux::text::TextRun& run : package->runs) {
        if (run.id != "STR-GA-ITEM-2") {
            continue;
        }
        Assertions::require(run.byteLength == source->byteLength, "the two words have as many glyphs");
        for (std::uint64_t at = 0; at < run.byteLength; ++at) {
            (*runs)[static_cast<std::size_t>(run.byteOffset + at)] = (*runs)[static_cast<std::size_t>(source->byteOffset + at)];
        }
        run.sha256 = mdux::evidence::sha256(std::span{*runs}.subspan(static_cast<std::size_t>(run.byteOffset), static_cast<std::size_t>(run.byteLength)));
        rewritten  = true;
    }
    Assertions::require(rewritten, "ITEM-2 is committed");
    package->sidecarSha256 = mdux::evidence::sha256(*runs);
    const auto text        = package->write();
    Assertions::require(text.has_value(), "the altered package serialises");
    const auto view = std::as_bytes(std::span{*text});
    return {{std::string{packagePath}, std::vector<std::byte>{view.begin(), view.end()}}, {std::string{runsPath}, *runs}};
}

const mdux::spec::Register trendMarkersAlike{
    "Two trend markers that draw the same text in one approved locale fail the build and name it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-trend-markers-alike")
            .Given("a trend with two markers, and an fr-FR package in which their words draw alike", [] {})
            .When("it is compiled", [] {})
            .Then("only the altered package is MDUX-X056",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  source = trend({{"markers", "[t(\"STR-GA-ITEM-1\"), t(\"STR-GA-ITEM-2\")]"}});
                      const Compiled     clean  = compile(source);
                      checks.expect(clean.outputs.has_value(), std::format("the committed words differ: {}", clean.first()));
                      const Compiled alike = compile(source, frenchReadingAlike());
                      checks.expect(!alike.outputs.has_value() && alike.coded("MDUX-X056") && alike.first().contains("fr-FR"),
                                    std::format("alike words are refused: {}", alike.first()));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register trendCompile{
    "A TrendChart's axis, interval, markers, ranges and size are checked at build time",
    "evidence-unit",
    [] {
        return speclab::Test("medui-trend-compile")
            .Given("screens holding a TrendChart", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         accepted = [&](const Compiled& result, std::string_view what) {
                          checks.expect(result.outputs.has_value(), std::format("{} compiles: {}", what, result.first()));
                      };
                      const auto refused = [&](const Compiled& result, std::string_view code, std::string_view what) {
                          checks.expect(!result.outputs.has_value() && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };

                      accepted(compile(trend()), "a trend with markers");
                      accepted(compile(trend({{"markers", ""}, {"time_format", "Time12"}})), "one without markers, in 12-hour times");
                      accepted(compile(trend({{"time_span", "24 h"}})), "a day");
                      refused(compile(trend({{"time_span", "4 min"}})), "MDUX-X007", "a span under five minutes");
                      refused(compile(trend({{"time_span", "25 h"}})), "MEDUI-E033", "a span over a day");
                      refused(compile(trend({{"time_span", "330 s"}})), "MDUX-X007", "a span that is not whole minutes");
                      refused(compile(trend({{"max_interval", "1500 ms"}})), "MDUX-X007", "a join limit that is not whole seconds");
                      refused(compile(trend({{"max_interval", "5 h"}})), "MDUX-X007", "a join limit over the span");
                      refused(compile(trend({{"time_format", "Time24"}})), "MEDUI-E034", "a time format the field does not name");
                      refused(compile(trend({{"time_format", "DateFull"}})), "MDUX-X007", "a date where a time is written");
                      refused(compile(trend({{"max_points", "257"}})), "MDUX-X013", "too many points");
                      refused(compile(trend({{"y_min", "160"}})), "MDUX-X007", "an empty y range");
                      refused(compile(trend({{"colors", "[Theme.Colors.Title]"}})), "MDUX-X005", "one colour for two series");
                      refused(compile(trend({{"markers", "[]"}})), "MEDUI-E033", "an empty marker list");
                      refused(compile(trend({{"markers", "[t(\"STR-GA-TREND-ALARM\"), t(\"STR-GA-TREND-ALARM\")]"}})), "MDUX-X006", "one marker twice");
                      std::string nine = "[";
                      for (int marker = 0; marker < 9; ++marker) {
                          nine += std::format("{}t(\"STR-GA-TREND-ALARM\")", marker == 0 ? "" : ", ");
                      }
                      nine += "]";
                      refused(compile(trend({{"markers", nine}})), "MDUX-X013", "nine markers");
                      checks.expect(!compile(trend({{"max_interval", ""}})).outputs.has_value(), "the join limit has no default");
                      checks.expect(!compile(trend({{"time_format", ""}})).outputs.has_value(), "the time format has no default");
                      checks.expect(!compile(trend({{"width", "160px"}})).outputs.has_value(), "a node too narrow for its times and dates");
                      checks.expect(!compile(trend({{"height", "150px"}})).outputs.has_value(), "a node too short for its event rows");

                      const Compiled built = compile(trend());
                      Assertions::require(built.outputs.has_value(), "the reference compiles");
                      const std::string& package = built.outputs->packageJson;
                      for (const std::string_view member : {"\"maxIntervalS\": 900", "\"timeFormat\": \"TimeSeconds\"", "\"markerKeys\"", "\"dateWidth\""}) {
                          checks.expect(package.contains(member), std::format("the package carries {}", member));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
