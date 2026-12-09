// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/verify_ui
// Role: Device-free tests of the state matrix plan and its per-state draw-list goldens (#455).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline for baked assets
// Compliance: ADR-031 Interaction and data-quality states
// LLM: Read tools/verify/Driver.cppm (stateCases, enumerateStates, stateGoldens). The rendered half of the matrix is
//      in PixelTestMain.cpp; a case dropped from the plan here silently becomes an unchecked state.

import std;
import speclab;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.verify.driver;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"

namespace {
namespace ms = mdux::medui;
namespace vu = mdux::tools::verify;

constexpr ms::SignalTraceSpec trace{.streamSource = "ECG", .colorToken = "Theme.Colors.Nominal"};
constexpr ms::ButtonSpec      button{.labelKey = "STR-GO", .colorToken = "Theme.Colors.PrimaryAction"};
constexpr ms::PanelSpec       panel{.colorToken = "Theme.Colors.TopbarBackground"};
constexpr std::array          nodes{ms::CompiledNode{.id = "panel", .bounds = {0, 0, 128, 128}, .payload = panel},
                           ms::CompiledNode{.id = "go", .bounds = {8, 8, 48, 24}, .payload = button},
                           ms::CompiledNode{.id = "ecg", .bounds = {8, 48, 96, 48}, .payload = trace}};
constexpr ms::ScreenPackage   stateful{.id                    = "stateful",
                                     .schemaVersion         = mdux::evidence::kSchemaVersion,
                                     .surfaceWidth          = 128,
                                     .surfaceHeight         = 128,
                                     .approvedTextPackages  = {},
                                     .nodes                 = nodes,
                                     .budget                = {.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 16}};

const mdux::spec::Register theMatrixIsEveryNodeTimesEveryState{
    "The state matrix plans every non-default state of every stateful node, per scope, and one budget",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-state-plan")
            .Given("a screen of a panel, a button and a trace", [] {})
            .When("the matrix is planned for two scopes", [] {})
            .Then("it holds five interaction cases and three quality cases, three checks each, plus a budget per scope",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         cases = vu::stateCases(stateful);
                      checks.expect(cases.size() == 8, std::format("5 + 3 cases, got {}", cases.size()));
                      checks.expect(std::ranges::none_of(cases, [](const vu::StateCase& c) { return c.nodeId == "panel"; }), "a panel carries no state");
                      const std::array<std::string_view, 2> scopes{"en-US", "fr-FR"};
                      const auto                            obligations = vu::enumerateStates(stateful, scopes);
                      checks.expect(obligations.size() == 2 * (8 * 3 + 1), std::format("50 obligations, got {}", obligations.size()));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register everyStateHasItsOwnGolden{
    "Each state's golden is taken from the draw list, is repeatable and differs from its siblings",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-state-goldens")
            .Given("the same screen in the governed palette", [] {})
            .When("the goldens are taken twice", [] {})
            .Then("both runs agree, none is refused and no two digests of one node match",
                  [] {
                      mdux::spec::Checks checks;
                      const std::array   themes{vu::StateTheme{.id = "", .binding = {}}};
                      const auto         first  = vu::stateGoldens(stateful, themes);
                      const auto         second = vu::stateGoldens(stateful, themes);
                      checks.expect(first == second, "taking them again gives the same goldens");
                      checks.expect(first.size() == 8, std::format("one per case, got {}", first.size()));
                      std::set<std::pair<std::string, std::string>> digests;
                      for (const vu::StateGolden& golden : first) {
                          checks.expect(golden.refused.empty(), std::format("{} {} draws", golden.nodeId, golden.state));
                          checks.expect(golden.vertices > 0, std::format("{} {} adds a mark", golden.nodeId, golden.state));
                          checks.expect(digests.emplace(golden.nodeId, golden.sha256).second,
                                        std::format("{} {} is not another state's golden", golden.nodeId, golden.state));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aBudgetTooSmallForAMarkIsRecorded{
    "A state whose mark does not fit the screen's budget is recorded as refused, not dropped",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-state-golden-refused")
            .Given("the screen with room for its static content only", [] {})
            .When("the goldens are taken", [] {})
            .Then("every case is still listed, each saying why it was refused",
                  [] {
                      mdux::spec::Checks checks;
                      ms::ScreenPackage  tight = stateful;
                      tight.budget             = {.maxVertices = 16, .maxIndices = 24, .maxCommands = 4};
                      const std::array themes{vu::StateTheme{.id = "", .binding = {}}};
                      const auto       goldens = vu::stateGoldens(tight, themes);
                      checks.expect(goldens.size() == 8, std::format("one per case, got {}", goldens.size()));
                      checks.expect(std::ranges::all_of(goldens, [](const vu::StateGolden& golden) { return !golden.refused.empty(); }),
                                    "each is refused with a reason");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
