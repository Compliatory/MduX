// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tests/medui
// Role: BDD scenarios for the colour-only state check (#446) and the choice-list refusals (#449), from a file and through a recipe.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-034 Colour is never the only carrier of a state
// LLM: The coinciding translation is made by rewriting one committed run in memory, with both digests recomputed;
//      the committed text packages deliberately hold no two states that read alike.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.check;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

[[nodiscard]] std::filesystem::path repoRoot() {
    return std::filesystem::path{MDUX_REPO_ROOT};
}

constexpr std::string_view probeSource = "tests/medui/virtual/CarrierProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/carrier-probe.toml";
constexpr std::string_view frPackage   = "generated/text/endoscope-monitor-fr-fr/package.json";
constexpr std::string_view frRuns      = "generated/text/endoscope-monitor-fr-fr/runs.bin";

[[nodiscard]] std::string screenWith(std::string_view states, std::string_view colors) {
    return std::format("Screen CarrierProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 200px;\n"
                       "    StatusIndicator {{ id: state; width: 240px; height: 40px; requirement: \"REQ-1\"; source: \"S\";\n"
                       "        states: [{}];\n        colors: [{}];\n    }}\n}}\n",
                       states,
                       colors);
}

[[nodiscard]] std::string recipe() {
    std::string text = std::format("[package]\nid = \"carrier-probe\"\nsource = \"{}\"\nsurfaceWidth = 400\nsurfaceHeight = 200\n\n", probeSource);
    text += "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 16\n\n";
    text += "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    text += "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/endoscope-monitor-en-us/package.json\", "
            "\"generated/text/endoscope-monitor-fr-fr/package.json\", \"generated/text/endoscope-monitor-ru-ru/package.json\", "
            "\"generated/text/endoscope-monitor-vi-vn/package.json\"]\n";
    return text;
}

constexpr std::string_view twoKeys   = "t(\"STR-EM-CLASS-0\"), t(\"STR-EM-CLASS-1\")";
constexpr std::string_view oneKey    = "t(\"STR-EM-CLASS-0\"), t(\"STR-EM-CLASS-0\")";
constexpr std::string_view twoColors = "Theme.Colors.Neutral, Theme.Colors.Nominal";
constexpr std::string_view oneColor  = "Theme.Colors.Neutral, Theme.Colors.Neutral";

using Replacements = std::map<std::string, std::vector<std::byte>>;

struct Compiled {
    std::vector<cli::Diagnostic> diagnostics;
    bool                         produced{false};
};

[[nodiscard]] Compiled compile(const std::string& source, const Replacements& replacements = {}) {
    Compiled          result;
    const std::string recipeText = recipe();
    const auto        parsed     = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const std::string name = path.generic_string();
        if (name.ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        for (const auto& [suffix, bytes] : replacements) {
            if (name.ends_with(suffix)) {
                return bytes;
            }
        }
        return md::readFile(path);
    };
    result.produced = md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipeText}), repoRoot(), result.diagnostics, nullptr, reader).has_value();
    return result;
}

/// The committed fr-FR package with the run of CLASS-1 rewritten as that of CLASS-0 moved `shift` pixels right:
/// another key, another set of bytes, the same picture.
[[nodiscard]] Replacements frenchReadingAlike(std::int16_t shift) {
    const auto packageBytes = md::readFile(repoRoot() / frPackage);
    auto       runs         = md::readFile(repoRoot() / frRuns);
    Assertions::require(packageBytes.has_value() && runs.has_value(), "the committed fr-FR package is readable");
    auto package = mdux::text::TextPackage::parse(std::string_view{reinterpret_cast<const char*>(packageBytes->data()), packageBytes->size()});
    Assertions::require(package.has_value(), "the committed fr-FR package parses");
    const mdux::text::TextRun* source = package->find("STR-EM-CLASS-0");
    Assertions::require(source != nullptr, "CLASS-0 is committed");
    bool rewritten = false;
    for (mdux::text::TextRun& run : package->runs) {
        if (run.id != "STR-EM-CLASS-1") {
            continue;
        }
        Assertions::require(run.byteLength == source->byteLength, "the two words have as many glyphs");
        for (std::uint64_t at = 0; at < run.byteLength; ++at) {
            (*runs)[static_cast<std::size_t>(run.byteOffset + at)] = (*runs)[static_cast<std::size_t>(source->byteOffset + at)];
        }
        for (std::uint64_t record = run.byteOffset; record < run.byteOffset + run.byteLength; record += 6) {
            const auto low  = static_cast<std::size_t>(record) + 2;
            const auto x    = static_cast<std::uint16_t>(std::to_integer<std::uint16_t>((*runs)[low])
                                                      | static_cast<std::uint16_t>(std::to_integer<std::uint16_t>((*runs)[low + 1]) << 8U));
            const auto moved = static_cast<std::uint16_t>(x + static_cast<std::uint16_t>(shift));
            (*runs)[low]     = static_cast<std::byte>(moved & 0xFFU);
            (*runs)[low + 1] = static_cast<std::byte>(moved >> 8U);
        }
        run.sha256 = mdux::evidence::sha256(std::span{*runs}.subspan(static_cast<std::size_t>(run.byteOffset), static_cast<std::size_t>(run.byteLength)));
        rewritten  = true;
    }
    Assertions::require(rewritten, "CLASS-1 is committed");
    package->sidecarSha256 = mdux::evidence::sha256(*runs);
    const auto text        = package->write();
    Assertions::require(text.has_value(), "the altered package serialises");
    const auto view = std::as_bytes(std::span{*text});
    return {{std::string{frPackage}, std::vector<std::byte>{view.begin(), view.end()}}, {std::string{frRuns}, *runs}};
}

[[nodiscard]] std::size_t colourOnly(std::span<const cli::Diagnostic> diagnostics, std::string_view needle = {}) {
    return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == "MDUX-X002" && diagnostic.message.contains(needle);
    }));
}

[[nodiscard]] std::string firstMessage(std::span<const cli::Diagnostic> diagnostics) {
    return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
}

}  // namespace

const mdux::spec::Register oneKeyInTwoColoursIsRefused{
    "One state key in two colours is refused by the lint and by the compiler",
    "evidence-unit",
    [] {
        return speclab::Test("medui-carrier-same-key")
            .Given("a StatusIndicator listing one key twice", [] {})
            .When("the file is linted and compiled, with two colours and with one", [] {})
            .Then("only the two-colour form is MDUX-X002", [] {
                mdux::spec::Checks    checks;
                const md::CheckResult linted = md::checkScreen(screenWith(oneKey, twoColors), "carrier.medui");
                checks.expect(!linted.ok() && colourOnly(linted.diagnostics, "STR-EM-CLASS-0") == 1,
                              std::format("the lint refuses it, got {}", firstMessage(linted.diagnostics)));
                const Compiled built = compile(screenWith(oneKey, twoColors));
                checks.expect(!built.produced && colourOnly(built.diagnostics) == 1, std::format("so does the build, got {}", firstMessage(built.diagnostics)));
                checks.expect(colourOnly(md::checkScreen(screenWith(oneKey, oneColor), "carrier.medui").diagnostics) == 0,
                              "one colour carries nothing between them");
                checks.expect(md::checkScreen(screenWith(twoKeys, twoColors), "carrier.medui").ok(), "two keys pass the lint");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register keysThatReadAlikeInOneLocaleAreRefused{
    "Two keys that draw the same text in one approved locale fail the build and name that locale",
    "evidence-unit",
    [] {
        return speclab::Test("medui-carrier-same-translation")
            .Given("the committed packages, and an fr-FR one whose two state words draw alike", [] {})
            .When("the screen is compiled with two colours and with one", [] {})
            .Then("only the two-colour screen over the altered package is MDUX-X002", [] {
                mdux::spec::Checks checks;
                const Compiled     clean = compile(screenWith(twoKeys, twoColors));
                checks.expect(clean.produced, std::format("the committed words differ, got {}", firstMessage(clean.diagnostics)));
                for (const std::int16_t shift : {std::int16_t{0}, std::int16_t{5}}) {
                    const Compiled alike = compile(screenWith(twoKeys, twoColors), frenchReadingAlike(shift));
                    checks.expect(!alike.produced && alike.diagnostics.size() == 1 && colourOnly(alike.diagnostics, "locale 'fr-FR'") == 1,
                                  std::format("shifted by {}: one diagnostic names fr-FR, got {}", shift, firstMessage(alike.diagnostics)));
                }
                const Compiled unified = compile(screenWith(twoKeys, oneColor), frenchReadingAlike(0));
                checks.expect(unified.produced, std::format("one colour is not this rule, got {}", firstMessage(unified.diagnostics)));
                checks.raise();
            })
            .Execute();
    }};

namespace {

[[nodiscard]] std::string choiceScreen(std::string_view component, std::string_view body) {
    return std::format("Screen CarrierProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 200px;\n"
                       "    {} {{ id: choice; width: 400px; height: 96px; source: \"S\"; color: Theme.Colors.Title;\n        {}\n    }}\n}}\n",
                       component,
                       body);
}

[[nodiscard]] std::size_t coded(std::span<const cli::Diagnostic> diagnostics, std::string_view code, std::string_view needle = {}) {
    return static_cast<std::size_t>(std::ranges::count_if(diagnostics, [&](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == code && diagnostic.message.contains(needle);
    }));
}

}  // namespace

const mdux::spec::Register choiceListsAreHeld{
    "A choice list of the wrong length, a repeated key and a missing requirement are refused",
    "evidence-unit",
    [] {
        return speclab::Test("medui-choice-lists")
            .Given("choice controls written with each fault", [] {})
            .When("the file is linted", [] {})
            .Then("each fault has its own diagnostic",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         lint = [](std::string_view component, std::string_view body) {
                          return md::checkScreen(choiceScreen(component, body), "choice.medui").diagnostics;
                      };
                      const std::string traced = "requirement: \"REQ-1\"; ";
                      const auto        expect = [&](std::string_view component, const std::string& body, std::string_view code) {
                          const auto found = lint(component, body);
                          checks.expect(coded(found, code) == 1, std::format("{} {}: expected {}, got {}", component, body, code, firstMessage(found)));
                      };
                      expect("Switch", traced + "states: [t(\"A\")];", "MDUX-X005");
                      expect("Switch", traced + "states: [t(\"A\"), t(\"B\"), t(\"C\")];", "MDUX-X005");
                      expect("RadioGroup",
                             traced + "options: [t(\"A\"), t(\"B\"), t(\"C\"), t(\"D\"), t(\"E\"), t(\"F\"), t(\"G\"), t(\"H\"), t(\"I\")];",
                             "MDUX-X005");
                      expect("RadioGroup", traced + "options: [t(\"A\"), t(\"A\")];", "MDUX-X006");
                      expect("SegmentedControl", traced + "options: [t(\"A\"), t(\"B\"), t(\"A\")];", "MDUX-X006");
                      expect("Switch", traced + "states: [t(\"A\"), t(\"A\")];", "MDUX-X006");
                      expect("Checkbox", "label: t(\"A\");", "MEDUI-E012");
                      checks.expect(
                          !md::checkScreen(choiceScreen("SegmentedControl", traced + "options: [t(\"A\"), t(\"B\")]; orientation: Vertical;"), "choice.medui")
                               .ok(),
                          "only a RadioGroup takes an orientation");
                      checks.expect(
                          md::checkScreen(choiceScreen("RadioGroup", traced + "options: [t(\"A\"), t(\"B\")]; orientation: Horizontal;"), "choice.medui").ok(),
                          "and a RadioGroup does");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register optionsThatReadAlikeAreRefused{
    "Two options that draw the same text in one approved locale fail the build and name that locale",
    "evidence-unit",
    [] {
        return speclab::Test("medui-choice-same-translation")
            .Given("a SegmentedControl, and an fr-FR package whose two option words draw alike", [] {})
            .When("the screen is compiled over each package", [] {})
            .Then("only the altered package is MDUX-X006",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  source = choiceScreen("SegmentedControl", std::format("requirement: \"REQ-1\"; options: [{}];", twoKeys));
                      const Compiled     clean  = compile(source);
                      checks.expect(clean.produced, std::format("the committed words differ, got {}", firstMessage(clean.diagnostics)));
                      const Compiled alike = compile(source, frenchReadingAlike(0));
                      checks.expect(!alike.produced && coded(alike.diagnostics, "MDUX-X006", "locale 'fr-FR'") == 1,
                                    std::format("one diagnostic names fr-FR, got {}", firstMessage(alike.diagnostics)));
                      checks.raise();
                  })
            .Execute();
    }};
