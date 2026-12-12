// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `PatientBanner` and `@patient_data` (#547): what is accepted, each
//       refusal on a screen and on a product's frame, and that the annotation survives an edit.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-082 Patient identity banner
// LLM: each rule of #547 has a refusal here; add one when a rule is added.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.document;
import mdux.tools.medui.parser;
import mdux.tools.medui.product;
import mdux.tools.medui.serialize;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/PatientProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/patient-probe.toml";

[[nodiscard]] std::string banner(std::string_view id = "who", std::string_view fields = "Name, DateOfBirth, Identifier", std::string_view width = "1264px") {
    return std::format("PatientBanner {{ id: {}; width: {}; height: 64px; fields: [{}]; requirement: \"R\"; source: \"S\"; }}\n", id, width, fields);
}

[[nodiscard]] std::string screen(std::string_view body, std::string_view annotation = "@patient_data\n") {
    return std::format("{}Screen PatientProbe {{\n    layout: Vertical {{ spacing: 8px; padding: 8px; }}\n    surface: 1280px, 400px;\n{}}}\n", annotation, body);
}

const std::string title = "Label { id: title; width: 600px; height: 24px; text: t(\"STR-PP-TITLE\"); color: Theme.Colors.Title; }\n";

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

/// Compiles `source` under the patient screen's resources; `enText` replaces the en-US text package when given.
[[nodiscard]] Compiled compile(const std::string& source,
                               bool               sized     = true,
                               std::int32_t       nameCells = 24,
                               const std::map<std::string, std::vector<std::byte>>& replaced = {}) {
    std::string recipe = std::format("[package]\nid = \"patient-probe\"\nsource = \"{}\"\nsurfaceWidth = 1280\nsurfaceHeight = 400\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n"
              "[budget]\nmaxVertices = 8192\nmaxIndices = 12288\nmaxCommands = 256\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
              "[text]\nfontPackage = \"generated/font/dejavu-patient/package.json\"\npackages = [\"generated/text/patient-panel-en-us/package.json\", "
              "\"generated/text/patient-panel-fr-fr/package.json\", \"generated/text/patient-panel-ru-ru/package.json\", "
              "\"generated/text/patient-panel-vi-vn/package.json\"]\n\n[themes]\npackages = [\"generated/theme/light/package.json\", "
              "\"generated/theme/dark/package.json\", \"generated/theme/high-contrast/package.json\"]\n\n"
              "[dynamicText]\nnames = [\"N\", \"N\", \"ID\", \"WIDE\"]\nfirstCodePoints = [32, 65, 48, 19968]\nlastCodePoints = [32, 90, 57, 19970]\n";
    if (sized) {
        recipe += std::format("\n[patientBanner]\nnameCharset = \"N\"\nnameCells = {}\nidentifierCharset = \"ID\"\nidentifierCells = 12\n", nameCells);
    }
    Compiled   result;
    const auto parsed = md::parseRecipe(recipe, probeRecipe, result.diagnostics);
    if (!parsed.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto bytesOf = [](std::string_view text) {
            const auto view = std::as_bytes(std::span{text});
            return std::vector<std::byte>{view.begin(), view.end()};
        };
        if (path.generic_string().ends_with(probeSource)) {
            return bytesOf(source);
        }
        for (const auto& [name, bytes] : replaced) {
            if (path.generic_string().ends_with(name)) {
                return bytes;
            }
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

void refused(mdux::spec::Checks& checks, const Compiled& result, std::string_view code, std::string_view what) {
    checks.expect(!result.outputs.has_value() && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
}

const mdux::spec::Register patientValid{
    "patient-banner-valid",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-valid")
            .Given("a patient-data screen with a banner, with two or three fields", [] {})
            .When("it is compiled", [] {})
            .Then("the package carries the fields in the contract's order and says it shows patient data",
                  [] {
                      mdux::spec::Checks checks;
                      const Compiled     all = compile(screen(banner("who", "Identifier, DateOfBirth, Name") + title));
                      Assertions::require(all.outputs.has_value(), "it compiles: {}", all.first());
                      const std::string& package = all.outputs->packageJson;
                      checks.expect(package.contains("\"showsPatientData\": true"), "patient data is stated");
                      checks.expect(package.find("\"field\": \"Name\"") < package.find("\"field\": \"DateOfBirth\"")
                                        && package.find("\"field\": \"DateOfBirth\"") < package.find("\"field\": \"Identifier\""),
                                    "authored order does not move a field");
                      const Compiled two = compile(screen(banner("who", "Name, Identifier") + title));
                      checks.expect(two.outputs.has_value() && !two.outputs->packageJson.contains("\"DateOfBirth\""), "two fields: " + two.first());
                      const Compiled plain = compile(screen(title, ""));
                      checks.expect(plain.outputs.has_value() && !plain.outputs->packageJson.contains("showsPatientData"),
                                    "a screen that says nothing of patient data needs none: " + plain.first());
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientFieldMembers{
    "patient-field-members",
    "evidence-unit",
    [] {
        return speclab::Test("patient-field-members")
            .Given("the closed set patient_field", [] {})
            .When("members in and out of it are written", [] {})
            .Then("only Name with at least one other identifier is accepted",
                  [] {
                      namespace ms = mdux::medui;
                      mdux::spec::Checks checks;
                      for (const auto field : ms::patientFields) {
                          checks.expect(ms::patientFieldFromWire(ms::toWire(field)) == field, "a member reads back");
                      }
                      checks.expect(!ms::patientFieldFromWire("Unspecified").has_value(), "Unspecified is not written");
                      refused(checks, compile(screen(banner("who", "Name, Ward"))), "MEDUI-E034", "a member outside the set");
                      refused(checks, compile(screen(banner("who", "Name"))), "MDUX-X059", "a name alone");
                      refused(checks, compile(screen(banner("who", "DateOfBirth, Identifier"))), "MDUX-X059", "no name");
                      const Compiled twice = compile(screen(banner("who", "Name, Name")));
                      checks.expect(!twice.outputs.has_value(), "a member twice: " + twice.first());
                      refused(checks, compile(screen(banner("who", "\"Name\""))), "MEDUI-E033", "a written string");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientRequired{
    "patient-data-without-banner",
    "evidence-unit",
    [] {
        return speclab::Test("patient-data-without-banner")
            .Given("patient-data screens that do not show whose data it is once, whole and always", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      refused(checks, compile(screen(title)), "MDUX-X058", "no banner");
                      refused(checks, compile(screen(banner("one") + banner("two") + title)), "MDUX-X062", "two banners");
                      const std::string tabbed = "Tabs { id: pages; width: 1264px; height: 200px; titles: [t(\"STR-PP-TITLE\")]; "
                                                 "source: \"s\"; background: Theme.Colors.TopbarBackground; "
                                                 "Column { id: page; width: 1264px; height: 120px; "
                                                 + banner("who", "Name, Identifier", "1200px") + "} }\n";
                      const Compiled paged = compile(screen(tabbed));
                      checks.expect(!paged.outputs.has_value(), "a banner on a page: " + paged.first());
                      for (const std::string_view annotation : {"@patient_data @patient_data\n", "@patient_data(on: true)\n", "@patient\n"}) {
                          refused(checks, compile(screen(banner() + title, annotation)), "MEDUI-E016", "no such screen annotation");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientRoom{
    "patient-banner-room-and-sizes",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-room-and-sizes")
            .Given("banners that cannot hold what their recipe admits", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused rather than cut",
                  [] {
                      mdux::spec::Checks checks;
                      refused(checks, compile(screen(banner("who", "Name, Identifier", "400px"))), "MEDUI-E050", "a narrow banner");
                      refused(checks, compile(screen(banner()), true, 64), "MEDUI-E050", "a name too long for the node");
                      checks.expect(!compile(screen(banner()), false).outputs.has_value(), "no [patientBanner] in the recipe");
                      for (const std::int32_t cells : {0, 65, -1}) {
                          checks.expect(!compile(screen(banner()), true, cells).outputs.has_value(), std::format("{} cells", cells));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientCovered{
    "patient-banner-overlay-refused",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-overlay-refused")
            .Given("screens that would draw over or under the banner", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  over  = "Label { id: over; width: 600px; height: 24px; text: t(\"STR-PP-TITLE\"); color: Theme.Colors.Title; }\n";
                      const auto         stack = [](const std::string& children) {
                          return "Overlay { id: area; width: 1264px; height: 200px;\n" + children + "}\n";
                      };
                      refused(checks, compile(screen(stack(banner() + over))), "MDUX-X061", "a later sibling");
                      refused(checks, compile(screen(stack(over + banner()))), "MDUX-X061", "an earlier sibling");
                      const Compiled grounded = compile(screen("Column { id: strip; width: 1264px; height: 96px; background: Theme.Colors.TopbarBackground;\n"
                                                               + banner("who", "Name, Identifier", "1200px") + "}\n"));
                      checks.expect(grounded.outputs.has_value(), "a container's own ground beneath it is allowed: " + grounded.first());
                      checks.raise();
                  })
            .Execute();
    }};

/// The committed en-US package with the "not confirmed" run rewritten as the "unavailable" one: another key,
/// the same picture.
[[nodiscard]] std::map<std::string, std::vector<std::byte>> statusWordsReadingAlike() {
    const std::string json    = "generated/text/patient-panel-en-us/package.json";
    const std::string sidecar = "generated/text/patient-panel-en-us/runs.bin";
    const auto        bytes   = md::readFile(std::filesystem::path{MDUX_REPO_ROOT} / json);
    const auto        runs    = md::readFile(std::filesystem::path{MDUX_REPO_ROOT} / sidecar);
    Assertions::require(bytes.has_value() && runs.has_value(), "the committed package is readable");
    auto package = mdux::text::TextPackage::parse(std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    Assertions::require(package.has_value(), "it parses");
    const mdux::text::TextRun* source = package->find("STR-PATIENT-UNAVAILABLE");
    Assertions::require(source != nullptr, "the word is committed");
    const mdux::text::TextRun copied = *source;
    std::vector<std::byte>    rebuilt;
    for (mdux::text::TextRun& run : package->runs) {
        const bool          swapped = run.id == "STR-PATIENT-UNCONFIRMED";
        const std::uint64_t from    = swapped ? copied.byteOffset : run.byteOffset;
        const std::uint64_t length  = swapped ? copied.byteLength : run.byteLength;
        run.byteOffset              = rebuilt.size();
        run.byteLength              = length;
        const auto held             = std::span{*runs}.subspan(static_cast<std::size_t>(from), static_cast<std::size_t>(length));
        rebuilt.insert(rebuilt.end(), held.begin(), held.end());
        run.sha256 = mdux::evidence::sha256(held);
    }
    package->sidecarByteLength = rebuilt.size();
    package->sidecarSha256     = mdux::evidence::sha256(rebuilt);
    const auto written         = package->write();
    Assertions::require(written.has_value(), "the altered package serialises");
    const auto view = std::as_bytes(std::span{*written});
    return {{json, std::vector<std::byte>{view.begin(), view.end()}}, {sidecar, rebuilt}};
}

const mdux::spec::Register patientWords{
    "patient-banner-words-told-apart",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-words-told-apart")
            .Given("a locale whose two status words draw the same text", [] {})
            .When("the screen is compiled", [] {})
            .Then("it is refused",
                  [] {
                      mdux::spec::Checks checks;
                      refused(checks, compile(screen(banner() + title), true, 24, statusWordsReadingAlike()), "MDUX-X060", "one word for two statuses");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientAnnotationKept{
    "patient-data-annotation-kept",
    "evidence-unit",
    [] {
        return speclab::Test("patient-data-annotation-kept")
            .Given("a source marked @patient_data", [] {})
            .When("it is edited as a document", [] {})
            .Then("the mark survives the round trip, and removing it is a safety change",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         marked = md::parse(screen(banner() + title), "a.medui");
                      const auto         bare   = md::parse(screen(banner() + title, ""), "b.medui");
                      Assertions::require(marked.ok() && bare.ok(), "both parse");
                      checks.expect(md::serializeScreen(*marked.screen).starts_with("@patient_data"), "the source keeps it");
                      const auto written = md::sourceFromDocument(md::screenDocument(*marked.screen));
                      checks.expect(written.has_value() && written->starts_with("@patient_data"), "and so does the document");
                      checks.expect(!md::sameScreen(*marked.screen, *bare.screen), "two screens that differ");
                      const auto changes = md::safetyChanges(*marked.screen, *bare.screen);
                      checks.expect(changes.size() == 1 && changes.front().nodeId == "@screen" && changes.front().change == "removed",
                                    "its removal is reported");
                      checks.raise();
                  })
            .Execute();
    }};

/// A product of the committed patient screen as `as`, beside a second package; the codes it earns.
[[nodiscard]] std::vector<std::string> productCodes(std::string second, std::string_view as) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/patient-panel/package.json", std::ios::binary};
    const std::string first{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    const std::map<std::string, std::string> files{{"first.json", first}, {"second.json", std::move(second)}};
    std::string recipe = "[package]\nid = \"p\"\n[product]\nterminal = [\"second\"]\n";
    if (as == "frame") {
        recipe += "start = \"second\"\nscreens = [\"second.json\"]\nframe = \"first.json\"\n";
    } else if (as == "layer") {
        recipe += "start = \"patient-panel\"\nscreens = [\"first.json\"]\nlayers = [\"second.json\"]\n";
    } else {
        recipe += "start = \"patient-panel\"\nscreens = [\"first.json\", \"second.json\"]\n";
    }
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    static_cast<void>(md::compileProduct(recipe, "product.toml", ".", diagnostics, reader));
    std::vector<std::string> codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    return codes;
}

/// The committed screen again under another id, with one piece of its text replaced.
[[nodiscard]] std::string altered(std::string_view from, std::string_view to) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/patient-panel/package.json", std::ios::binary};
    std::string   package{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    const auto    swap = [&package](std::string_view old, std::string_view replacement) {
        const std::size_t at = package.find(old);
        Assertions::require(at != std::string::npos, "the committed package holds {}", old);
        package.replace(at, old.size(), replacement);
    };
    swap("\"id\": \"patient-panel\"", "\"id\": \"second\"");
    if (!from.empty()) {
        swap(from, to);
    }
    return package;
}

const mdux::spec::Register patientProduct{
    "patient-banner-on-a-product",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-on-a-product")
            .Given("products that would show identity two ways, twice or covered", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         has = [](const std::vector<std::string>& codes, std::string_view code) {
                          return std::ranges::contains(codes, std::string{code});
                      };
                      checks.expect(has(productCodes(altered("\"cells\": 24", "\"cells\": 23"), "screen"), "MDUX-X062"), "two field sizes");
                      checks.expect(!has(productCodes(altered("", ""), "screen"), "MDUX-X062"), "one shape on two screens");
                      checks.expect(has(productCodes(altered("", ""), "layer"), "MDUX-X062"), "a banner on a modal layer");
                      const auto framed = productCodes(altered("", ""), "frame");
                      checks.expect(has(framed, "MDUX-X062") && has(framed, "MDUX-X061"), "a banner on the frame and on the screen");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
