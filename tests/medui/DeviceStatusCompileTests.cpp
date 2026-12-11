// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of `DeviceStatus` (#546): what is accepted, each refusal, and what a
//       package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-081 Device status as a closed family
// LLM: each rule of #546 has a refusal here; add one when a rule is added.

import std;
import speclab;
import mdux.icon.schema;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/DeviceProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/device-probe.toml";

/// The members of a probe's one `DeviceStatus`; each test changes what it refuses.
struct Probe {
    std::string kind{"Mains"};
    std::string states{R"(t("STR-GA-MAINS-ON"), t("STR-GA-MAINS-OFF"))"};
    std::string icons{R"(icon("mains-on"), icon("mains-off"))"};
    std::string colors{"Theme.Colors.Nominal, Theme.Colors.Alert"};
    std::string size{"width: 320px; height: 48px;"};

    [[nodiscard]] std::string source() const {
        std::string out = "Screen DeviceProbe {\n    layout: Vertical { spacing: 8px; padding: 8px; }\n    surface: 800px, 600px;\n";
        out += std::format("    DeviceStatus {{ id: d; requirement: \"R\"; source: \"S\"; kind: {}; {} states: [{}]; icons: [{}];", kind, size, states, icons);
        if (!colors.empty()) {
            out += std::format(" colors: [{}];", colors);
        }
        return out + " }\n}\n";
    }
};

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

[[nodiscard]] Compiled compile(const std::string& source, bool icons = true, const std::string& symbolPackage = {}) {
    std::string recipe = std::format("[package]\nid = \"device-probe\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n"
              "[budget]\nmaxVertices = 32768\nmaxIndices = 49152\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
              "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
              "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
              "\"generated/text/gallery-vi-vn/package.json\"]\n\n[themes]\npackages = [\"generated/theme/light/package.json\", "
              "\"generated/theme/dark/package.json\", \"generated/theme/high-contrast/package.json\"]\n";
    if (icons) {
        recipe += "\n[icons]\npackages = [\"generated/icon/ui-symbols/package.json\"]\n";
    }
    Compiled   result;
    const auto parsed = md::parseRecipe(recipe, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        if (!symbolPackage.empty() && path.generic_string().ends_with("generated/icon/ui-symbols/package.json")) {
            const auto view = std::as_bytes(std::span{symbolPackage});
            return std::vector<std::byte>{view.begin(), view.end()};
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

const mdux::spec::Register deviceStatusValid{
    "device-status-valid",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-valid")
            .Given("a DeviceStatus of each kind, with and without colours", [] {})
            .When("it is compiled", [] {})
            .Then("the package carries its kind and its copied symbols",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::string_view kind : {"Battery", "Mains", "Connectivity", "SignalQuality", "Storage"}) {
                          for (const bool tinted : {true, false}) {
                              Probe probe;
                              probe.kind = kind;
                              if (!tinted) {
                                  probe.colors.clear();
                              }
                              const Compiled built = compile(probe.source());
                              Assertions::require(built.outputs.has_value(), "{} compiles: {}", kind, built.first());
                              const std::string& package = built.outputs->packageJson;
                              checks.expect(package.contains("\"kind\": \"DeviceStatus\""), "the package names the component");
                              checks.expect(package.contains(std::format("\"statusKind\": \"{}\"", kind)), "and the status kind");
                              checks.expect(package.contains("\"iconId\": \"mains-off\""), "and each symbol");
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register unknownDeviceStatus{
    "unknown-device-status",
    "evidence-unit",
    [] {
        return speclab::Test("unknown-device-status")
            .Given("kinds outside the closed set", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      Probe              probe;
                      probe.kind = "Temperature";
                      refused(checks, compile(probe.source()), "MEDUI-E034", "a kind outside the set");
                      probe.kind = "\"Battery\"";
                      refused(checks, compile(probe.source()), "MEDUI-E033", "a written string");
                      namespace ms = mdux::medui;
                      for (const auto kind : ms::deviceStatusKinds) {
                          checks.expect(ms::deviceStatusKindFromWire(ms::toWire(kind)) == kind, "a member reads back");
                      }
                      checks.expect(!ms::deviceStatusKindFromWire("Unspecified").has_value(), "Unspecified is not written");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register deviceStatusListLengths{
    "device-status-list-length-mismatch",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-list-length-mismatch")
            .Given("lists that do not run in step", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      Probe              probe;
                      probe.icons = R"(icon("mains-on"))";
                      refused(checks, compile(probe.source()), "MDUX-X005", "one symbol for two states");
                      probe       = {};
                      probe.icons = R"(icon("mains-on"), icon("mains-off"), icon("link-up"))";
                      refused(checks, compile(probe.source()), "MDUX-X005", "three symbols for two states");
                      probe        = {};
                      probe.colors = "Theme.Colors.Nominal";
                      refused(checks, compile(probe.source()), "MEDUI-E036", "one colour for two states");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register deviceStatusIndistinct{
    "device-status-states-told-apart",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-states-told-apart")
            .Given("states that share a word or a symbol", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused, so no state is told apart by colour alone",
                  [] {
                      mdux::spec::Checks checks;
                      Probe              probe;
                      probe.icons = R"(icon("mains-on"), icon("mains-on"))";
                      refused(checks, compile(probe.source()), "MDUX-X057", "one symbol for two states");
                      probe        = {};
                      probe.states = R"(t("STR-GA-MAINS-ON"), t("STR-GA-MAINS-ON"))";
                      const Compiled sameKey = compile(probe.source());
                      checks.expect(!sameKey.outputs.has_value(), std::format("one word for two states is refused: {}", sameKey.first()));
                      checks.raise();
                  })
            .Execute();
    }};

/// The committed symbol package with `mains-off` redrawn as `mains-on`, each of its rectangles cut into rows.
[[nodiscard]] std::string redrawnSymbols() {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / "generated/icon/ui-symbols/package.json", std::ios::binary};
    std::ostringstream buffer;
    buffer << in.rdbuf();
    auto package = mdux::icon::IconPackage::parse(buffer.str());
    Assertions::require(package.has_value(), "the committed symbol package parses");
    const auto on  = std::ranges::find(package->symbols, std::string{"mains-on"}, &mdux::icon::Symbol::id);
    const auto off = std::ranges::find(package->symbols, std::string{"mains-off"}, &mdux::icon::Symbol::id);
    Assertions::require(on != package->symbols.end() && off != package->symbols.end(), "both symbols are in it");
    off->rects.clear();
    for (const auto& rect : on->rects) {
        for (std::uint16_t row = 0; row < rect.height; ++row) {
            off->rects.push_back({.x = rect.x, .y = static_cast<std::uint16_t>(rect.y + row), .width = rect.width, .height = 1});
        }
    }
    const auto written = package->write();
    Assertions::require(written.has_value(), "the redrawn package is written");
    return *written;
}

const mdux::spec::Register deviceStatusOneDrawing{
    "device-status-two-ids-one-drawing",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-two-ids-one-drawing")
            .Given("two symbol ids whose rectangles differ and whose pixels do not", [] {})
            .When("a DeviceStatus names both", [] {})
            .Then("the compiler refuses it with the code for the tints it declares",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string  symbols = redrawnSymbols();
                      Probe              probe;
                      refused(checks, compile(probe.source(), true, symbols), "MDUX-X002", "one drawing in two tints");
                      probe.colors.clear();
                      refused(checks, compile(probe.source(), true, symbols), "MDUX-X057", "one drawing on one face");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register deviceStatusResources{
    "device-status-symbols-and-room",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-symbols-and-room")
            .Given("symbols that are missing or have no room", [] {})
            .When("they are compiled", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      Probe              probe;
                      probe.icons = R"(icon("mains-on"), icon("absent"))";
                      refused(checks, compile(probe.source()), "MEDUI-E035", "an unknown symbol");
                      probe      = {};
                      probe.size = "width: 320px; height: 24px;";
                      refused(checks, compile(probe.source()), "MDUX-X004", "no baked size fits");
                      probe      = {};
                      probe.size = "width: 64px; height: 48px;";
                      refused(checks, compile(probe.source()), "MEDUI-E050", "no room for a word");
                      checks.expect(!compile(Probe{}.source(), false).outputs.has_value(), "a screen with no symbol package is refused");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
