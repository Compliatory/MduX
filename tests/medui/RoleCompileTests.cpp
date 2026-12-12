// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the compile of role-gated controls (#550): what a `[roles]` table and an `@roles` annotation
//       accept, each refusal, and that a gated node is absent from the other roles' packages with its slot left empty.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-085 Role-gated controls compiled as one screen per role
// LLM: a gate is refused rather than guessed; each refusal here keeps a safety control or an alarm reachable by every role.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.check;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;

constexpr std::string_view probeSource = "tests/medui/virtual/RoleProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/role-probe.toml";

[[nodiscard]] std::string screen(const std::string& children, std::string_view members = "") {
    return std::format("Screen RoleProbe {{\n    layout: Vertical {{ spacing: 16px; padding: 16px; }}\n    surface: 800px, 600px;\n{}{}}}\n", members, children);
}

[[nodiscard]] std::string button(std::string_view id, std::string_view annotation = "") {
    return std::format("    {}\n    Button {{ id: {}; width: 300px; height: 80px; label: t(\"STR-GA-APPLY\"); color: Theme.Colors.PrimaryAction; source: \"ui.{}\"; requirement: \"SRS-1\"; }}\n",
                       annotation, id, id);
}

constexpr std::string_view critical =
    "    @safety_critical(cv_check: [Bounds])\n    CriticalButton { id: halt; width: 300px; height: 80px; label: t(\"STR-GA-HALT\"); color: Theme.Colors.PrimaryAction; on_press: TriggerHalt; requirement: \"SRS-H\"; }\n";

struct Compiled {
    std::vector<cli::Diagnostic> diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool built() const {
        return outputs.has_value();
    }
    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& each) { return each.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, std::string_view roles = "names = [\"clinician\", \"service\"]\nactive = \"service\"\n", std::string_view id = "role-probe-service") {
    std::string recipe = std::format("[package]\nid = \"{}\"\nsource = \"{}\"\nsurfaceWidth = 800\nsurfaceHeight = 600\n\n", id, probeSource);
    recipe += "[viewing]\ndistanceMillimetres = 700\n\n[panel]\npixelPitchMicrometres = 420\n\n[touch]\nprofile = \"standard\"\n\n";
    recipe += "[budget]\nmaxVertices = 16384\nmaxIndices = 24576\nmaxCommands = 1024\n\n[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n";
    recipe += "[text]\nfontPackage = \"generated/font/dejavu-gallery/package.json\"\npackages = [\"generated/text/gallery-en-us/package.json\", "
              "\"generated/text/gallery-fr-fr/package.json\", \"generated/text/gallery-ru-ru/package.json\", "
              "\"generated/text/gallery-vi-vn/package.json\"]\n";
    if (!roles.empty()) {
        recipe += std::format("\n[roles]\n{}", roles);
    }
    Compiled   result;
    const auto parsed = md::parseRecipe(recipe, probeRecipe, result.diagnostics);
    if (!parsed.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    auto built = md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipe}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    if (built.has_value()) {
        result.outputs = std::move(*built);
    }
    return result;
}

const mdux::spec::Register gates{
    "A role gate is accepted on a leaf control and refused wherever it would hide something safety needs",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-compile")
            .Given("screens with @roles annotations and a [roles] table", [] {})
            .When("they are compiled", [] {})
            .Then("each refusal names its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto accepted = [&](const std::string& source, std::string_view what) {
                          const auto result = compile(source);
                          checks.expect(result.built(), std::format("{} compiles: {}", what, result.first()));
                      };
                      const auto refused = [&](const std::string& source, std::string_view code, std::string_view what, std::string_view roles = "names = [\"clinician\", \"service\"]\nactive = \"service\"\n") {
                          const auto result = compile(source, roles);
                          checks.expect(!result.built() && result.coded(code), std::format("{} is {}: {}", what, code, result.first()));
                      };
                      accepted(screen(button("apply") + button("calibrate", "@roles(service)") + std::string{critical}), "a gate for the compiled role");
                      accepted(screen(button("apply") + button("next-item", "@roles(clinician)") + std::string{critical}), "a gate for the other role");
                      accepted(screen(button("apply") + button("both", "@roles(clinician, service)") + std::string{critical}), "a gate for both roles");

                      refused(screen(button("a", "@roles(admin)") + std::string{critical}), "MEDUI-E035", "an unknown role");
                      refused(screen(button("a", "@roles()") + std::string{critical}), "MDUX-X072", "an empty list");
                      refused(screen(button("a", "@roles(service, service)") + std::string{critical}), "MDUX-X073", "a repeated role");
                      refused(screen(button("a", "@roles(\"service\")") + std::string{critical}), "MEDUI-E010", "a role that is not a bare name");
                      refused(screen(std::string{"    @roles(service)\n"} + std::string{critical}), "MDUX-X074", "a critical control");
                      refused(screen("    @roles(service)\n    @safety_critical(cv_check: [Bounds])\n    Button { id: a; width: 300px; height: 80px; label: t(\"STR-GA-APPLY\"); "
                                     "color: Theme.Colors.PrimaryAction; source: \"ui.a\"; requirement: \"SRS-1\"; }\n" + std::string{critical}),
                              "MDUX-X074",
                              "a node marked safety critical");
                      refused(screen("    @roles(service)\n    Overlay { id: group; width: 300px; height: 200px;\n" + button("inner") + "    }\n" + std::string{critical}),
                              "MDUX-X074",
                              "a container");
                      refused(screen(button("apply") + button("calibrate", "@roles(service)") + std::string{critical}, "    initial_focus: calibrate;\n"),
                              "MDUX-X074",
                              "the node the screen starts focus on");
                      refused(screen(button("apply")), "MDUX-X071", "a [roles] table nothing is gated by");
                      refused(screen(button("a", "@roles(service)") + std::string{critical}), "MDUX-X071", "a single role", "names = [\"service\"]\nactive = \"service\"\n");
                      refused(screen(button("a", "@roles(service)") + std::string{critical}), "MDUX-X071", "an active role outside the set", "names = [\"clinician\", \"service\"]\nactive = \"engineer\"\n");
                      refused(screen(button("a", "@roles(service)") + std::string{critical}), "MDUX-X071", "a name with a capital", "names = [\"Clinician\", \"service\"]\nactive = \"service\"\n");
                      refused(screen(button("a", "@roles(service)") + std::string{critical}), "MDUX-X071", "a repeated name", "names = [\"service\", \"service\"]\nactive = \"service\"\n");
                      checks.expect(compile(screen(button("a", "@roles(service)") + std::string{critical}), "names = [\"clinician\", \"service\"]\nactive = \"service\"\n", "role-probe-clinician").coded("MDUX-X071"),
                                    "a package id that does not end in its role is refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register absence{
    "A gated node is absent from the variant that may not use it, and every other control stays where it was",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-absence")
            .Given("one source compiled for each of two roles", [] {})
            .When("their packages are read", [] {})
            .Then("the gated node is in one only and the rest agree",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string source = screen(button("apply") + button("calibrate", "@roles(service)") + button("next-item", "@roles(clinician)") + std::string{critical});
                      const auto        service   = compile(source);
                      const auto        clinician = compile(source, "names = [\"clinician\", \"service\"]\nactive = \"clinician\"\n", "role-probe-clinician");
                      checks.expect(service.built() && clinician.built(), std::format("both compile: {} / {}", service.first(), clinician.first()));
                      if (service.built() && clinician.built()) {
                          const auto a = md::readPackage(service.outputs->packageJson, "service.json");
                          const auto b = md::readPackage(clinician.outputs->packageJson, "clinician.json");
                          checks.expect(a.ok() && b.ok(), "both read back");
                          if (a.ok() && b.ok()) {
                              const auto& s = a.document.package();
                              const auto& c = b.document.package();
                              checks.expect(s.find("calibrate") != nullptr && s.find("next-item") == nullptr, "service has only calibrate");
                              checks.expect(c.find("next-item") != nullptr && c.find("calibrate") == nullptr, "clinician has only next-item");
                              checks.expect(s.find("halt") != nullptr && c.find("halt") != nullptr && s.find("apply") != nullptr && c.find("apply") != nullptr, "the rest is in both");
                              checks.expect(s.role == "service" && c.role == "clinician" && s.roles.size() == 2 && c.roles.size() == 2, "each states its role and the set");
                              if (s.find("halt") != nullptr && c.find("halt") != nullptr && s.find("apply") != nullptr && c.find("apply") != nullptr) {
                                  const auto same = [&](std::string_view id) {
                                      const auto x = s.find(id)->bounds;
                                      const auto y = c.find(id)->bounds;
                                      return x.x == y.x && x.y == y.y && x.width == y.width && x.height == y.height;
                                  };
                                  checks.expect(same("apply") && same("halt"), "the slot stays empty: nothing else moves");
                              }
                              checks.expect(service.outputs->packageJson != clinician.outputs->packageJson, "the two artifacts differ");
                              // Written and read again: byte for byte.
                              checks.expect(md::writePackage(s) == service.outputs->packageJson, "the service package round-trips");
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register groupedFocus{
    "A focus order written as groups compiles for each role, with a gated name dropped from its group",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-grouped-focus")
            .Given("a screen whose focus order is groups naming a control of each role", [] {})
            .When("it is compiled for each role", [] {})
            .Then("a name is dropped from its group and a group left empty is dropped",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string source = screen(button("apply") + button("calibrate", "@roles(service)") + button("next-item", "@roles(clinician)") + std::string{critical},
                                                        "    focus_order: [[apply, calibrate], [next-item], [halt]];\n");
                      const auto service   = compile(source);
                      const auto clinician = compile(source, "names = [\"clinician\", \"service\"]\nactive = \"clinician\"\n", "role-probe-clinician");
                      checks.expect(service.built(), std::format("the service variant compiles: {}", service.first()));
                      checks.expect(clinician.built(), std::format("the clinician variant compiles: {}", clinician.first()));
                      if (service.built() && clinician.built()) {
                          const auto a = md::readPackage(service.outputs->packageJson, "service.json");
                          const auto b = md::readPackage(clinician.outputs->packageJson, "clinician.json");
                          checks.expect(a.ok() && b.ok(), "both read back");
                          if (a.ok() && b.ok()) {
                              const auto hasStop = [](const mdux::medui::ScreenPackage& package, std::string_view id) {
                                  return std::ranges::any_of(package.neighbours, [&](const mdux::medui::FocusNeighbours& each) { return each.nodeId == id; });
                              };
                              const auto& s = a.document.package();
                              const auto& c = b.document.package();
                              checks.expect(hasStop(s, "calibrate") && !hasStop(s, "next-item") && hasStop(s, "halt"), "the service focus table has only its own stops");
                              checks.expect(hasStop(c, "next-item") && !hasStop(c, "calibrate") && hasStop(c, "halt"), "the clinician focus table has only its own stops");
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register targets{
    "A role variant names its destinations by stem, and each is that stem's variant for the same role",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-targets")
            .Given("one source whose controls navigate, compiled for each of two roles", [] {})
            .When("their packages are read", [] {})
            .Then("every target ends in the role the package was compiled for",
                  [] {
                      mdux::spec::Checks checks;
                      const std::string source = screen("    Button { id: go; width: 300px; height: 80px; label: t(\"STR-GA-APPLY\"); color: Theme.Colors.PrimaryAction; source: \"ui.go\"; "
                                                        "requirement: \"SRS-1\"; navigate: screen(\"detail\"); }\n"
                                                        "    Menu { id: menu; width: 320px; height: 224px; items: [t(\"STR-GA-PAGE-LAYOUT\")]; targets: [screen(\"setup\")]; }\n"
                                                        + button("other", "@roles(service)") + std::string{critical});
                      for (const std::string_view role : {"clinician", "service"}) {
                          const auto built = compile(source, std::format("names = [\"clinician\", \"service\"]\nactive = \"{}\"\n", role), std::format("role-probe-{}", role));
                          checks.expect(built.built(), std::format("{} compiles: {}", role, built.first()));
                          if (!built.built()) {
                              continue;
                          }
                          const auto read = md::readPackage(built.outputs->packageJson, "package.json");
                          checks.expect(read.ok(), "it reads back");
                          if (!read.ok()) {
                              continue;
                          }
                          const auto& package = read.document.package();
                          const auto* go      = package.find("go");
                          const auto* listed  = package.find("menu");
                          const auto* button  = go == nullptr ? nullptr : std::get_if<mdux::medui::ButtonSpec>(&go->payload);
                          const auto* menu    = listed == nullptr ? nullptr : std::get_if<mdux::medui::MenuSpec>(&listed->payload);
                          checks.expect(button != nullptr && button->navigation.target == std::format("detail-{}", role), std::format("a button's target ends in -{}", role));
                          checks.expect(menu != nullptr && menu->targets.size() == 1 && menu->targets[0] == std::format("setup-{}", role), std::format("a menu's target ends in -{}", role));
                      }
                      // A screen no role gates anything on is as it was.
                      const auto plain = compile(screen("    Button { id: go; width: 300px; height: 80px; label: t(\"STR-GA-APPLY\"); color: Theme.Colors.PrimaryAction; source: \"ui.go\"; "
                                                        "requirement: \"SRS-1\"; navigate: screen(\"detail\"); }\n"),
                                                 "", "role-probe");
                      checks.expect(plain.built(), std::format("a screen with no roles compiles: {}", plain.first()));
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
