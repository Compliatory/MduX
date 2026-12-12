// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-09
//
// MduX — tests/scenario
// Role: BDD scenarios for the `.scenario` line parser, the baker and the emitter (#319, ADR-020).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// LLM: Read tools/scenario/ScenarioScript.cppm and ADR-020. Every rejection asserts its SCN0NN code, since codes are
//      the contract and messages are rewordable; never assert on message text.
//
// The parser is driven as a call so a failing assertion names the `SCN0NN` code that failed rather
// than an exit status. Every rejection scenario asserts the specific code, because #191's rule -
// codes are the contract, messages are rewordable - applies to this tool too. The bake and the
// emit are exercised over both a fixture screen and the committed one.

import std;
import speclab;
import mdux.medui.scenario;
import mdux.evidence.digest;
import mdux.medui.input;
import mdux.tools.cli;
import mdux.tools.scenario;
import mdux.tools.scenario.script;
import mdux.tools.scenarioemit;
import mdux.tools.scenario.trace;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace cli = mdux::tools::cli;
namespace sc  = mdux::tools::scenario;
namespace ms  = mdux::medui;

[[nodiscard]] std::filesystem::path repoRoot() { return std::filesystem::path{MDUX_REPO_ROOT}; }

/// A hand-built node set so the parser tests do not depend on the committed screen's exact layout.
[[nodiscard]] std::vector<sc::ScreenNode> fixtureNodes() {
    return {
        sc::ScreenNode{.id = "patient-id", .kind = "TextInput", .centreX = 100, .centreY = 20},
        sc::ScreenNode{.id = "freeze", .kind = "Button", .centreX = 200, .centreY = 20},
        sc::ScreenNode{.id = "emergency-halt", .kind = "CriticalButton", .centreX = 300, .centreY = 20},
        sc::ScreenNode{.id = "classifier-state", .kind = "StatusIndicator", .centreX = 400, .centreY = 20},
        sc::ScreenNode{.id = "insufflation-pressure", .kind = "NumericDisplay", .centreX = 500, .centreY = 120},
    };
}

/// The minimal valid header every step fixture prepends.
constexpr std::string_view header =
    "scenario s\nscreen screen-x\nversion 1\nclock 2026-01-02 03:04:05\n";

[[nodiscard]] std::optional<sc::Script> parse(std::string_view body, std::vector<cli::Diagnostic>& diags,
                                              std::string_view screen = "screen-x") {
    const std::string text = std::string{header} + std::string{body};
    return sc::parseScript(text, "fixture.scenario", screen, fixtureNodes(), diags);
}

[[nodiscard]] std::string firstCode(std::span<const cli::Diagnostic> diags) {
    return diags.empty() ? std::string{"<none>"} : diags.front().code;
}

const mdux::spec::Register aValidScriptParses{
    "A well-formed .scenario parses into ordered steps with the header resolved",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-valid")
            .Given("a header, one event, an advance and two expectations", [] {})
            .When("parseScript() runs", [] {})
            .Then("the steps come out in order and the clock is pinned",
                  [] {
                      mdux::spec::Checks           checks;
                      std::vector<cli::Diagnostic> diags;
                      auto script = parse("pointer down freeze\nadvance\nexpect button freeze FREEZE\ncapture c\n", diags);
                      checks.expect(script.has_value(), std::format("it parsed, first code {}", firstCode(diags)));
                      if (script) {
                          checks.expect(script->id == "s" && script->screenId == "screen-x", "identity");
                          checks.expect(script->clock.year == 2026 && script->clock.minute == 4, "clock pinned");
                          checks.expect(script->steps.size() == 4, std::format("4 steps, got {}", script->steps.size()));
                          checks.expect(script->steps[0].kind == ms::StepKind::Pointer, "first is the pointer");
                          checks.expect(script->steps[1].kind == ms::StepKind::Advance, "then the advance");
                          checks.expect(script->captureNames.size() == 1 && script->captureNames[0] == "c", "capture recorded");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register stateDirectivesParse{
    "interaction and quality directives name a node and a member of their closed set",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-states")
            .Given("one directive of each kind", [] {})
            .When("parseScript() runs", [] {})
            .Then("each becomes a step carrying the node and the member's index",
                  [] {
                      mdux::spec::Checks           checks;
                      std::vector<cli::Diagnostic> diags;
                      auto script = parse("interaction freeze Pressed\nquality insufflation-pressure Stale\nadvance\n", diags);
                      checks.expect(script.has_value(), std::format("it parsed, first code {}", firstCode(diags)));
                      if (script) {
                          checks.expect(script->steps.size() == 3, std::format("3 steps, got {}", script->steps.size()));
                          checks.expect(script->steps[0].kind == ms::StepKind::Interaction && script->steps[0].stateNode == "freeze"
                                            && script->steps[0].stateValue == 3,
                                        "Pressed on freeze");
                          checks.expect(script->steps[1].kind == ms::StepKind::Quality && script->steps[1].stateNode == "insufflation-pressure"
                                            && script->steps[1].stateValue == 1,
                                        "Stale on the readout");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

[[nodiscard]] std::vector<sc::ScreenNode> controlNodes() {
    return {
        sc::ScreenNode{.id = "items", .kind = "OptionList", .entries = 7, .maxSelected = 2},
        sc::ScreenNode{.id = "wheel", .kind = "WheelPicker", .entries = 5},
        sc::ScreenNode{.id = "level", .kind = "Stepper", .minimum = 0, .maximum = 100, .step = 5},
        sc::ScreenNode{.id = "freeze", .kind = "Button"},
        sc::ScreenNode{.id = "limits", .kind = "RangeSlider", .minimum = 0, .maximum = 100, .step = 5},
        sc::ScreenNode{.id = "records", .kind = "Table", .entries = 10},
    };
}

const mdux::spec::Register controlDirectivesParse{
    "bind, wait, a part press and the control expectations compile, and refuse what a control cannot do",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-controls")
            .Given("a screen of controls", [] {})
            .When("parseScript() runs", [] {})
            .Then("each directive becomes its step, and each impossible one its code",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         compile = [](std::string_view body, std::vector<cli::Diagnostic>& diags) {
                          return sc::parseScript(std::string{header} + std::string{body}, "fixture.scenario", "screen-x", controlNodes(), diags);
                      };
                      std::vector<cli::Diagnostic> diags;
                      const auto                   script = compile(
                          "bind items 0,4\nbind level none\nwait 250\npointer down items forward\nadvance\n"
                          "expect value items 0,4\nexpect view items 3 closed\nexpect activations freeze 2\n",
                          diags);
                      checks.expect(script.has_value(), std::format("it parsed, first code {}", firstCode(diags)));
                      if (script) {
                          checks.expect(script->steps[0].kind == ms::StepKind::Bind && script->steps[0].hasBound && script->steps[0].bound == 0b10001,
                                        "a selection binds a set");
                          checks.expect(!script->steps[1].hasBound, "`none` unbinds");
                          checks.expect(script->steps[2].kind == ms::StepKind::Wait && script->steps[2].waitMs == 250, "the wait");
                          checks.expect(script->steps[3].stateNode == "items" && script->steps[3].part == "forward", "the part press");
                          checks.expect(script->steps[5].expect.value == 0b10001 && script->steps[6].expect.count == 3, "the expectations");
                      }
                      const std::array<std::pair<std::string_view, std::string_view>, 15> refused{{
                          // A range slider's tracks are `low` and `high`, never a thumb it has no name for (#561).
                          {"SCN005", "pointer down limits middle\nadvance\n"},
                          {"SCN005", "bind limits 10\nadvance\n"},
                          {"SCN006", "bind items 7\nadvance\n"},
                          {"SCN006", "bind items 0,1,2\nadvance\n"},
                          {"SCN006", "bind level 7\nadvance\n"},
                          {"SCN005", "bind freeze 0\nadvance\n"},
                          {"SCN005", "pointer down wheel 2\nadvance\n"},
                          {"SCN005", "pointer down items face\nadvance\n"},
                          {"SCN006", "wait 0\nadvance\n"},
                          {"SCN008", "advance\nwait 10\n"},
                          {"SCN005", "advance\nexpect view level 0 open\n"},
                          // A table: a row count above max_rows, and a press on a row or cell (#492).
                          {"SCN006", "bind records 11\nadvance\n"},
                          {"SCN006", "bind records -1\nadvance\n"},
                          {"SCN005", "pointer down records 0\nadvance\n"},
                          {"SCN005", "pointer down records face\nadvance\n"},
                      }};
                      std::vector<cli::Diagnostic> paged;
                      checks.expect(compile("bind records 10\npointer down records forward\nadvance\nexpect value records 10\nexpect view records 4 closed\n", paged)
                                        .has_value(),
                                    std::format("a table is bound, paged and expected: {}", firstCode(paged)));
                      std::vector<cli::Diagnostic> tracks;
                      checks.expect(compile("pointer down limits low\npointer up limits low\npointer down limits high\npointer up limits high\nadvance\n"
                                            "expect activations limits 2\n",
                                            tracks)
                                        .has_value(),
                                    std::format("a range slider's two tracks are pressed: {}", firstCode(tracks)));
                      for (const auto& [code, body] : refused) {
                          std::vector<cli::Diagnostic> found;
                          checks.expect(!compile(body, found).has_value() && firstCode(found) == code,
                                        std::format("{}: expected {}, got {}", body, code, firstCode(found)));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register runnerCarriesControlSteps{
    "The runner hands over binds and injected time, locates part presses and checks control expectations",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-runner-controls")
            .Given("a scenario with a bind, a wait and a part press", [] {})
            .When("it is replayed", [] {})
            .Then("each reaches the host, and an unlocatable part faults",
                  [] {
                      static constexpr ms::ScenarioStep steps[] = {
                          {.kind = ms::StepKind::Bind, .stateNode = "items", .hasBound = true, .bound = 3},
                          {.kind = ms::StepKind::Wait, .waitMs = 400},
                          {.kind = ms::StepKind::Pointer, .pointer = {.kind = ms::PointerKind::Down}, .stateNode = "items", .part = "1"},
                          {.kind = ms::StepKind::Advance},
                          {.kind = ms::StepKind::Expect, .expect = {.kind = ms::ExpectKind::Value, .nodeId = "items", .value = 3, .flag = true}},
                          {.kind = ms::StepKind::Expect, .expect = {.kind = ms::ExpectKind::Activations, .count = 1, .nodeId = "items"}},
                      };
                      static constexpr ms::CompiledScenario scenario{.id            = "s",
                                                                     .screenId      = "screen-x",
                                                                     .schemaVersion = ms::currentScenarioSchemaVersion,
                                                                     .pinnedClock   = {.year = 2026, .month = 1, .day = 1},
                                                                     .steps         = steps};
                      mdux::spec::Checks                  checks;
                      std::array<ms::InputEvent, 4>       storage{};
                      std::array<ms::StepOutcome, 4>      outcomes{};
                      ms::EventQueue                      queue{storage};
                      ms::ScenarioRunner                  runner{scenario, outcomes};
                      const auto load = runner.loadNextBatch(queue, [](std::string_view node, std::string_view part) {
                          return node == "items" && part == "1" ? std::optional{ms::SurfacePoint{.x = 7, .y = 9}} : std::nullopt;
                      });
                      checks.expect(load.queued == 1 && runner.nowMs() == 400, "one event, 400 ms in");
                      checks.expect(runner.binds().size() == 1 && runner.binds()[0].value == 3, "the bind");
                      const auto event = queue.pop();
                      const auto* press = event ? std::get_if<ms::PointerEvent>(&*event) : nullptr;
                      checks.expect(press != nullptr && press->x == 7 && press->y == 9, "the located point");
                      const std::array<ms::NamedControl, 1> controls{
                          ms::NamedControl{.nodeId = "items", .hasValue = true, .value = 3, .activations = 1}};
                      runner.observe(ms::ScenarioObservation{.controls = controls});
                      checks.expect(runner.report().passed() && runner.report().expectationsHeld == 2, "both held");

                      ms::ScenarioRunner unlocated{scenario, outcomes};
                      ms::EventQueue     again{storage};
                      static_cast<void>(unlocated.loadNextBatch(again));
                      checks.expect(unlocated.report().fault == ms::ReplayFault::UnresolvedTarget, "a part nobody shows");
                      checks.raise();
                  })
            .Execute();
    }};

struct RejectionCase {
    std::string_view what;
    std::string_view code;
    std::string_view body;
    std::string_view screen{"screen-x"};
};

const mdux::spec::Register everyRejectionPathHasItsCode{
    "The .scenario parser emits the right stable SCN0NN code per failure mode",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-rejections")
            .Given("one malformed script per code", [] {})
            .When("parseScript() runs on each", [] {})
            .Then("each is refused with its documented code",
                  [] {
                      const std::vector<RejectionCase> cases{
                          {"an unknown directive", "SCN001", "wobble\n"},
                          {"an interaction state outside the set", "SCN001", "interaction freeze Hovered\nadvance\n"},
                          {"a data quality outside the set", "SCN001", "quality insufflation-pressure Old\nadvance\n"},
                          {"a state on a missing node", "SCN005", "interaction nope Disabled\nadvance\n"},
                          {"an interaction state on a readout", "SCN005", "interaction insufflation-pressure Disabled\nadvance\n"},
                          {"a data quality on a button", "SCN005", "quality freeze Stale\nadvance\n"},
                          {"a state step with no member", "SCN007", "quality insufflation-pressure\nadvance\n"},
                          {"a state set after the last advance", "SCN008", "advance\nquality insufflation-pressure Stale\n"},
                          {"an unknown expect kind", "SCN001", "advance\nexpect nonsense 1\n"},
                          {"an unknown KeyCode", "SCN001", "key Frobnicate\nadvance\n"},
                          {"a repeated header line", "SCN002", "advance\nscenario again\n"},
                          {"more requirements than the bound", "SCN003",
                           "requirement A-1 A-2 A-3 A-4 A-5 A-6 A-7 A-8 A-9 A-10 A-11 A-12 A-13 A-14 A-15 A-16 A-17\nadvance\n"},
                          {"a mismatched screen line", "SCN005", "advance\n", "another-screen"},
                          {"a pointer at a missing node", "SCN005", "pointer down nope\nadvance\n"},
                          {"a malformed clock in the header", "SCN006", ""},  // replaced below
                          {"a bad expect arity", "SCN007", "advance\nexpect refused\n"},
                          {"a reused capture name", "SCN007", "advance\ncapture c\ncapture c\n"},
                          {"events after the last advance", "SCN008", "advance\ntext A\n"},
                          {"no advance at all", "SCN008", "pointer down freeze\n"},
                          {"an expect before the first advance", "SCN008", "expect clock 03:04:05\n"},
                          {"a capture before the first advance", "SCN008", "capture c\n"},
                          {"an expect after events not yet advanced", "SCN008", "advance\ntext A\nexpect refused 1\nadvance\n"},
                          {"a capture after events not yet advanced", "SCN008", "advance\npointer down freeze\ncapture c\nadvance\n"},
                      };

                      mdux::spec::Checks checks;

                      // A scenario id that is not a lowercase slug: the offending token is in the
                      // header, so this needs a hand-built script rather than the `header` + body
                      // fixture. `a_b` would collide with `a-b` after the emitter's identifier
                      // mapping, which is why the parser refuses it.
                      for (const std::string_view badId : {"a_b", "a.b", "-lead", "trail-"}) {
                          std::vector<cli::Diagnostic> diags;
                          auto script = sc::parseScript(
                              std::format("scenario {}\nscreen screen-x\nversion 1\nclock 2026-01-02 03:04:05\nadvance\n", badId),
                              "fixture.scenario", "screen-x", fixtureNodes(), diags);
                          checks.expect(!script.has_value() && firstCode(diags) == "SCN002",
                                        std::format("scenario id '{}' -> SCN002, got {}", badId, firstCode(diags)));
                      }

                      for (const RejectionCase& c : cases) {
                          if (c.code == "SCN006") {
                              std::vector<cli::Diagnostic> diags;
                              auto script = sc::parseScript("scenario s\nscreen screen-x\nversion 1\nclock 2026-13-40 99:99:99\nadvance\n",
                                                            "fixture.scenario", "screen-x", fixtureNodes(), diags);
                              checks.expect(!script.has_value() && firstCode(diags) == "SCN006",
                                            std::format("{} -> SCN006, got {}", c.what, firstCode(diags)));
                              continue;
                          }
                          std::vector<cli::Diagnostic> diags;
                          auto script = parse(c.body, diags, c.screen);
                          checks.expect(!script.has_value() && firstCode(diags) == c.code,
                                        std::format("{} -> {}, got {}", c.what, c.code, firstCode(diags)));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theCommittedScenarioBakesAndVerifies{
    "The committed endoscope-monitor-basics scenario compiles, and re-baking it is byte-identical",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-committed-bake")
            .Given("the committed recipe and .scenario source", [] {})
            .When("run() produces scenario.json twice and verify() compares the committed bundle", [] {})
            .Then("both bakes are byte-identical and the committed bundle verifies",
                  [] {
                      mdux::spec::Checks checks;
                      const std::filesystem::path recipePath = repoRoot() / "recipes/scenario/endoscope-monitor-basics.toml";
                      std::ifstream               in{recipePath, std::ios::binary};
                      const std::string recipeText{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                      const auto        recipeBytes = std::as_bytes(std::span{recipeText.data(), recipeText.size()});

                      std::vector<cli::Diagnostic> d1;
                      auto recipe = sc::parseRecipe(recipeText, "recipes/scenario/endoscope-monitor-basics.toml", d1);
                      checks.expect(recipe.has_value(), std::format("the recipe parses, first {}", firstCode(d1)));
                      if (!recipe) {
                          checks.raise();
                          return;
                      }

                      std::vector<cli::Diagnostic> d2;
                      auto first  = sc::run(*recipe, "recipes/scenario/endoscope-monitor-basics.toml", recipeBytes, repoRoot(), d2);
                      std::vector<cli::Diagnostic> d3;
                      auto second = sc::run(*recipe, "recipes/scenario/endoscope-monitor-basics.toml", recipeBytes, repoRoot(), d3);
                      checks.expect(first.has_value() && second.has_value(),
                                    std::format("both bakes succeed, first {}", firstCode(d2)));
                      if (first && second) {
                          checks.expect(first->scenarioJson == second->scenarioJson, "two bakes produce one scenario.json");
                          checks.expect(first->reportJson == second->reportJson, "two bakes produce one report.json");
                          checks.expect(first->stepCount == 29, std::format("29 steps, got {}", first->stepCount));

                          // Since #321 the committed bundle is a two-stage artifact: mdux-scenariobake
                          // writes scenario.json and a report, then mdux-verify-scenario-bake adds
                          // scenario-verification.json and extends the report with its stage. So the
                          // committed scenario.json must match this bake byte for byte, while the
                          // committed report.json is a superset of it - `evidence.scenario.<id>` and
                          // `scenario_tools_spec`'s emit round-trip cover the rest.
                          std::ifstream committed{repoRoot() / "generated/scenario/endoscope-monitor-basics/scenario.json", std::ios::binary};
                          const std::string committedScenario{std::istreambuf_iterator<char>(committed), std::istreambuf_iterator<char>()};
                          checks.expect(first->scenarioJson == committedScenario, "the committed scenario.json matches the fresh bake");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theEmitterRendersAValidModule{
    "mdux-scenarioemit renders a module whose scenario re-reads and re-emits identically",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-emit-roundtrip")
            .Given("the committed scenario.json", [] {})
            .When("renderScenario() runs twice", [] {})
            .Then("both renderings are byte-identical and the module names the scenario",
                  [] {
                      mdux::spec::Checks           checks;
                      std::vector<cli::Diagnostic> d1;
                      auto a = sc::renderScenario(repoRoot() / "generated/scenario/endoscope-monitor-basics/scenario.json", d1);
                      std::vector<cli::Diagnostic> d2;
                      auto b = sc::renderScenario(repoRoot() / "generated/scenario/endoscope-monitor-basics/scenario.json", d2);
                      checks.expect(a.has_value() && b.has_value(), std::format("both render, first {}", firstCode(d1)));
                      if (a && b) {
                          checks.expect(a->moduleSource == b->moduleSource, "two renderings produce one module");
                          checks.expect(a->moduleName == "mdux.medui.generated.scenario_endoscope_monitor_basics", "module name");
                          checks.expect(a->moduleSource.find("static_assert(scenario.validate()") != std::string::npos,
                                        "the module carries the validation gate");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theEmitterRejectsAMalformedDocument{
    "mdux-scenarioemit refuses a scenario.json that is not a compiled scenario",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-emit-malformed")
            .Given("a JSON file missing the scenario members", [] {})
            .When("renderScenario() runs on it", [] {})
            .Then("it fails and the emitter's own SCE002 is among the diagnostics",
                  [] {
                      mdux::spec::Checks checks;
                      const std::filesystem::path bad =
                          std::filesystem::temp_directory_path() / "mdux-scenario-emit-malformed.json";
                      {
                          std::ofstream out{bad, std::ios::binary | std::ios::trunc};
                          out << "{}";
                      }
                      std::vector<cli::Diagnostic> diags;
                      auto outputs = sc::renderScenario(bad, diags);
                      std::filesystem::remove(bad);
                      const bool sawSce002 =
                          std::ranges::any_of(diags, [](const cli::Diagnostic& d) { return d.code == "SCE002"; });
                      checks.expect(!outputs.has_value() && sawSce002,
                                    std::format("refused with SCE002, first {}", firstCode(diags)));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theEmitterRejectsAWrongTypedOperand{
    "mdux-scenarioemit refuses a scenario.json whose expectation operand is the wrong type",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-emit-wrong-typed-operand")
            .Given("the committed scenario.json, one operand at a time replaced with the wrong JSON type", [] {})
            .When("renderScenario() runs on each", [] {})
            .Then("each fails rather than silently defaulting the obligation",
                  [] {
                      mdux::spec::Checks checks;
                      std::ifstream     in{repoRoot() / "generated/scenario/endoscope-monitor-basics/scenario.json",
                                       std::ios::binary};
                      const std::string original{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};

                      struct Mutation {
                          std::string_view what;
                          std::string_view from;
                          std::string_view to;
                      };
                      const std::array<Mutation, 2> mutations{{
                          {"overflow value as a string", "\"value\": false", "\"value\": \"false\""},
                          {"field value as a scalar not an array",
                           "\"value\": [\n          65,\n          55\n        ]", "\"value\": 65"},
                      }};

                      for (const Mutation& m : mutations) {
                          std::string doc = original;
                          const auto  at  = doc.find(m.from);
                          checks.expect(at != std::string::npos, std::format("{}: the operand is where the test expects it", m.what));
                          if (at == std::string::npos) {
                              continue;
                          }
                          doc.replace(at, m.from.size(), std::string{m.to});
                          const std::filesystem::path bad =
                              std::filesystem::temp_directory_path() / "mdux-scenario-wrong-typed.json";
                          {
                              std::ofstream out{bad, std::ios::binary | std::ios::trunc};
                              out << doc;
                          }
                          std::vector<cli::Diagnostic> diags;
                          auto                         outputs = sc::renderScenario(bad, diags);
                          std::filesystem::remove(bad);
                          checks.expect(!outputs.has_value() && !diags.empty(),
                                        std::format("{}: refused, first {}", m.what, firstCode(diags)));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theTraceRendersExpectedAndObserved{
    "renderTraceText renders each step and marks every expectation HELD or FAILED",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-trace-text")
            .Given("a hand-built scenario and a ReplayReport with one held and one failed expectation", [] {})
            .When("renderTraceText runs", [] {})
            .Then("the trace names both expectations and the verdict is FAIL",
                  [] {
                      mdux::spec::Checks checks;
                      static constexpr ms::ScenarioStep steps[] = {
                          {.kind = ms::StepKind::Advance, .frames = 1},
                          {.kind = ms::StepKind::Expect, .expect = {.kind = ms::ExpectKind::Overflow, .flag = false}},
                          {.kind = ms::StepKind::Expect, .expect = {.kind = ms::ExpectKind::RefusedEdits, .count = 2}},
                      };
                      ms::CompiledScenario scenario{.id = "t", .screenId = "x", .schemaVersion = ms::currentScenarioSchemaVersion,
                                                    .pinnedClock = {.year = 2026, .month = 1, .day = 1}, .steps = steps};
                      static constexpr ms::StepOutcome outcomes[] = {
                          {.stepIndex = 1, .kind = ms::ExpectKind::Overflow, .held = true},
                          {.stepIndex = 2, .kind = ms::ExpectKind::RefusedEdits, .held = false},
                      };
                      const ms::ReplayReport report{.outcomes = outcomes, .framesRun = 1, .expectationsHeld = 1,
                                                    .fault = ms::ReplayFault::ExpectationFailed, .faultStep = 2};

                      const std::string trace = sc::renderTraceText(scenario, report);
                      checks.expect(trace.find("expect overflow false") != std::string::npos && trace.find("HELD") != std::string::npos,
                                    "the held expectation is rendered");
                      checks.expect(trace.find("expect refused 2") != std::string::npos && trace.find("FAILED") != std::string::npos,
                                    "the failed expectation is rendered");
                      checks.expect(trace.find("verdict: FAIL") != std::string::npos, "the verdict is FAIL");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register identifierParity{
    "identifierForScenario maps an id the same way the CMake helper does",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-identifier")
            .Given("a set of ids", [] {})
            .When("identifierForScenario() maps each", [] {})
            .Then("the mapping is prefixed and injective over the slug ids the parser admits",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(sc::identifierForScenario("endoscope-monitor-basics") == "scenario_endoscope_monitor_basics", "hyphens");
                      // Within `[a-z0-9-]` (the only ids `isScenarioId` lets through) the `-`->`_`
                      // map cannot collide: nothing else in the domain produces a `_`.
                      checks.expect(sc::identifierForScenario("a-b") == "scenario_a_b", "hyphen maps to underscore");
                      checks.expect(sc::identifierForScenario("class") == "scenario_class", "a keyword id is still an identifier");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register productScripts{
    "A script over a product takes its own steps and a screen script refuses them",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-product")
            .Given("a product with one screen, one layer and one pager", [] {})
            .When("parseScript() runs", [] {})
            .Then("moves are accepted over the product and refused where they do not apply",
                  [] {
                      mdux::spec::Checks     checks;
                      const sc::ProductNames product{.id = "p", .screens = {"home"}, .layers = {"notice"}, .pagers = {"data"}};
                      const auto             over = [&](std::string_view body) {
                          std::vector<cli::Diagnostic> diags;
                          const std::string            text = std::string{"scenario s\nproduct p\nversion 1\nclock 2026-01-02 03:04:05\n"} + std::string{body};
                          std::vector<sc::ScreenNode>  nodes = fixtureNodes();
                          nodes.push_back(sc::ScreenNode{.id = "home/freeze", .kind = "Button", .centreX = 200, .centreY = 20});
                          return sc::parseScript(text, "fixture.scenario", "home", nodes, diags, product).has_value();
                      };
                      checks.expect(over("pointer down home/freeze\nturn data 1\nadvance\nexpect screen home\nexpect layer -\nexpect navigation beneath-layer\n"),
                                    "its own steps");
                      checks.expect(!over("pointer down freeze\nadvance\n"), "a press names its screen");
                      checks.expect(!over("turn other 0\nadvance\n"), "an unknown pager");
                      checks.expect(!over("advance\nexpect layer other\n"), "an unknown layer");
                      checks.expect(!over("advance\nexpect navigation sideways\n"), "an unknown refusal");
                      checks.expect(!over("advance\ncapture c\n"), "no frame is captured");
                      std::vector<cli::Diagnostic> diags;
                      checks.expect(!parse("turn data 0\nadvance\n", diags).has_value(), "a screen script turns no page");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aLocaleStepNamesAnApprovedLocaleFirstInItsBatch{
    "A locale step names a locale the screen approves, first in its batch, and is replayed in order",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-locale")
            .Given("a screen approving two locales", [] {})
            .When("scripts that select, and expect, a locale are parsed and run", [] {})
            .Then("an unapproved locale, a late step and a bad arity are refused, and the runner asks the host for the index",
                  [] {
                      mdux::spec::Checks                 checks;
                      const std::array<std::string, 2>   approved{"en-US", "fr-FR"};
                      const auto                         parseWith = [&](std::string_view body, std::vector<cli::Diagnostic>& diags) {
                          const std::string text = std::string{header} + std::string{body};
                          return sc::parseScript(text, "fixture.scenario", "screen-x", fixtureNodes(), diags, {}, approved);
                      };
                      std::vector<cli::Diagnostic> diags;
                      auto ok = parseWith("locale fr-FR\nadvance\nexpect locale fr-FR\ncapture c\n", diags);
                      checks.expect(ok.has_value(), std::format("it parsed, first code {}", firstCode(diags)));
                      if (ok) {
                          checks.expect(ok->steps[0].kind == ms::StepKind::Locale && ok->steps[0].stateNode == "fr-FR" && ok->steps[0].stateValue == 1,
                                        "the step carries the tag and its position in the approved list");
                          checks.expect(ok->steps[2].expect.kind == ms::ExpectKind::Locale && ok->steps[2].expect.nodeId == "fr-FR", "and the expectation the tag");
                      }
                      diags.clear();
                      checks.expect(!parseWith("locale de-DE\nadvance\n", diags).has_value() && firstCode(diags) == "SCN005", "a locale the screen does not approve is SCN005");
                      diags.clear();
                      checks.expect(!parseWith("expect locale de-DE\n", diags).has_value(), "nor may it be expected");
                      diags.clear();
                      checks.expect(!parseWith("pointer down freeze\nlocale fr-FR\nadvance\n", diags).has_value() && firstCode(diags) == "SCN008", "after an event of its batch it is SCN008");
                      diags.clear();
                      checks.expect(!parseWith("locale\nadvance\n", diags).has_value() && firstCode(diags) == "SCN007", "without a tag it is SCN007");
                      diags.clear();
                      checks.expect(!parse("locale fr-FR\nadvance\n", diags).has_value(), "a script given no approved set names no locale");

                      // The runner hands the index to the host once, in the batch it opens, and fails the replay when told to.
                      const std::array<ms::ScenarioStep, 2> steps{ms::ScenarioStep{.kind = ms::StepKind::Locale, .stateValue = 1, .locale = "fr-FR"},
                                                                    ms::ScenarioStep{.kind = ms::StepKind::Advance}};
                      const ms::CompiledScenario            scenario{.id = "s", .screenId = "screen-x", .schemaVersion = ms::currentScenarioSchemaVersion,
                                                                     .pinnedClock = {.year = 2026, .month = 1, .day = 2}, .steps = steps};
                      std::array<ms::StepOutcome, 4> outcomes{};
                      std::array<ms::InputEvent, 8>  storage{};
                      ms::EventQueue                 queue{storage};
                      ms::ScenarioRunner             runner{scenario, outcomes};
                      static_cast<void>(runner.loadNextBatch(queue));
                      checks.expect(runner.localeIndex() == std::optional<std::uint8_t>{1} && runner.localeTag() == "fr-FR", "the batch asks for member 1");
                      runner.refuseLocale();
                      runner.observe({});
                      runner.finish();
                      checks.expect(runner.report().fault == ms::ReplayFault::LocaleRefused, "a host that cannot select it fails the run");
                      checks.raise();
                  })
            .Execute();
    }};

/// Bakes a two-screen product's script over a scratch root. `differ` gives the second screen another approved locale.
[[nodiscard]] std::optional<std::string> bakeProductLocale(bool differ, std::string_view body, std::string* why = nullptr) {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / std::format("mdux-product-locale-{}", differ ? "differ" : "same");
    fs::remove_all(root);
    const auto readAll = [](const fs::path& path) {
        std::ifstream in{path, std::ios::binary};
        return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    };
    const auto put = [](const fs::path& path, const std::string& bytes) {
        fs::create_directories(path.parent_path());
        std::ofstream out{path, std::ios::binary};
        out << bytes;
    };
    std::string rows;
    for (const std::string_view id : {"gallery-layout", "gallery-shell"}) {
        std::string bytes = readAll(repoRoot() / "generated" / "screen" / id / "package.json");
        if (differ && id == "gallery-shell") {
            for (std::size_t at = bytes.find("fr-FR"); at != std::string::npos; at = bytes.find("fr-FR", at)) {
                bytes.replace(at, 5, "de-DE");
            }
        }
        put(root / "generated" / "screen" / id / "package.json", bytes);
        const auto digest = mdux::evidence::sha256(std::as_bytes(std::span{bytes.data(), bytes.size()}));
        const auto hex    = mdux::evidence::toHex(digest);
        rows += std::format("{}{{\"id\": \"{}\", \"sha256\": \"{}\"}}", rows.empty() ? "" : ",", id, std::string_view{hex.data(), hex.size()});
    }
    put(root / "generated" / "product" / "pt" / "product.json",
        std::format("{{\"edges\": [], \"layers\": [], \"pagers\": [], \"screens\": [{}], \"start\": \"gallery-layout\", \"terminal\": []}}", rows));
    put(root / "s.scenario", std::string{"scenario pt-locale\nproduct pt\nversion 1\nclock 2026-12-10 08:00:00\nrequirement SRS-GA-REVIEW\n\n"} + std::string{body});
    const sc::Recipe recipe{.id = "pt-locale", .source = "s.scenario", .screen = {}, .product = "pt"};
    std::vector<cli::Diagnostic> diags;
    const std::string            recipeText = "recipe";
    const auto baked = sc::run(recipe, "r.toml", std::as_bytes(std::span{recipeText.data(), recipeText.size()}), root, diags);
    if (why != nullptr && !diags.empty()) {
        *why = std::format("{}: {}", diags.front().code, diags.front().message);
    }
    fs::remove_all(root);
    return baked.has_value() ? std::optional<std::string>{baked->scenarioJson} : std::nullopt;
}

const mdux::spec::Register aProductScriptTakesNoLocaleStep{
    "A product script takes no locale step, whatever locales its screens approve",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-product-locale")
            .Given("a product of two screens, approving the same locales or different ones", [] {})
            .When("a script selects fr-FR over it", [] {})
            .Then("it is refused either way, with no index read from whichever package was read last, and one without is unaffected",
                  [] {
                      mdux::spec::Checks checks;
                      constexpr std::string_view body = "advance\nexpect screen gallery-layout\nlocale fr-FR\nadvance\n";
                      std::string                same;
                      std::string                differ;
                      checks.expect(!bakeProductLocale(false, body, &same).has_value() && same.starts_with("SCN005"), "the same set on every screen is refused: " + same);
                      checks.expect(!bakeProductLocale(true, body, &differ).has_value() && differ.starts_with("SCN005"), "and so are differing sets: " + differ);
                      checks.expect(bakeProductLocale(true, "advance\nexpect screen gallery-layout\n").has_value(), "a product script with no locale step is unaffected");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace

const mdux::spec::Register aScalarMayBeNamedByNumber{
    "A text run names a scalar by number, so the form a script types can be read",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-script-scalar-escape")
            .Given("runs written with scalar numbers, well formed and not", [] {})
            .When("parseScript() runs on each", [] {})
            .Then("each escape is one Text step, and a malformed one is refused",
                  [] {
                      mdux::spec::Checks           checks;
                      std::vector<cli::Diagnostic> diags;
                      const auto                   script = parse("text \"e\\u{0302}\"\nadvance\n", diags);
                      checks.expect(script.has_value() && script->steps.size() == 3, "two Text steps and the advance");
                      if (script && script->steps.size() == 3) {
                          checks.expect(script->steps[0].text.scalar == U'e' && script->steps[1].text.scalar == 0x0302, "the letter, then the mark");
                      }
                      for (const std::string_view bad : {"text \"\\u{}\"\n", "text \"\\u{D800}\"\n", "text \"\\u{110000}\"\n", "text \"\\u{12\"\n", "text \"\\u{12G}\"\n"}) {
                          std::vector<cli::Diagnostic> refused;
                          checks.expect(!parse(std::string{bad} + "advance\n", refused).has_value(), std::format("refused: {}", bad));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aDurationHoldsWhatItsFormatShows{
    "A duration display admits the milliseconds its format can still show",
    "evidence-unit",
    [] {
        return speclab::Test("scenario-duration-range")
            .Given("the committed timer panel", [] {})
            .When("its nodes are read", [] {})
            .Then("an elapsed display keeps the last second's milliseconds and a countdown does not",
                  [] {
                      mdux::spec::Checks           checks;
                      std::vector<cli::Diagnostic> diags;
                      const auto nodes = sc::readScreenNodes(repoRoot() / "generated/screen/timer-panel/package.json", diags);
                      checks.expect(nodes.has_value(), "the package reads");
                      for (const sc::ScreenNode& node : nodes.value_or(std::vector<sc::ScreenNode>{})) {
                          if (node.kind == "Timer" || node.kind == "Stopwatch") {
                              checks.expect(node.maximum % 1000 == 999, std::format("{} admits {}", node.id, node.maximum));
                          } else if (node.kind == "Countdown") {
                              checks.expect(node.maximum % 1000 == 0, std::format("{} admits {}", node.id, node.maximum));
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};
