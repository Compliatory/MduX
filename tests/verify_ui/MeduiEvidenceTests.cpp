// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-08
//
// MduX — tests/verify_ui
// Role: End-to-end: a real verify run's derived MEDUI-PROFILE-RENDERED evidence envelope.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-014 What rendered-truth verification checks - decision 4
// Compliance: ADR-016 Locally versioned observation profiles
// LLM: Read tools/verify/MeduiEvidence.cppm and the pinned evidence.schema.json. Runs on a real device: a vanished
//      device is a failure, not a skip, and the envelope must still aggregate to pass.
//
// `deriveRenderedEvidence()` turns a `RunResult` into MedUI's shared E01 envelope. The pure
// derivation is covered by a host-only scenario over a hand-built `RunResult`; this one runs the
// production driver against `generated/screen/endoscope-monitor` on a real Vulkan device and checks
// the emitted envelope end to end: valid against the pinned `evidence.schema.json`, and aggregating
// to `pass` through the same E01-E03 list logic `conformance_spec` runs. Labelled `verify`, so it
// runs on the GPU-capable legs alongside the committed `verify.screen.<id>` gate. A device that has
// vanished since the bake (which #254 made render) is a failure, not a skip.

import std;
import speclab;
import mdux.core.units;
import mdux.evidence.json;
import mdux.tools.schema;
import mdux.tools.toml;
import mdux.tools.verify.driver;
import mdux.tools.verify.medui_evidence;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"
#include "../conformance/CorpusFixture.hpp"

namespace {

namespace json = mdux::evidence::json;
namespace vu   = mdux::tools::verify;
using namespace mdux::conformance;

/// A hand-built passing `RunResult` over one node, with realistic digests so the derived envelope
/// validates against `evidence.schema.json`. `finding` chooses the golden check's outcome.
[[nodiscard]] vu::RunResult syntheticRun(mdux::verify::Finding boundsFinding) {
    const std::string sha64(64, 'a');
    const std::string sha64b(64, 'b');
    vu::RunResult      run;
    run.state         = vu::RunState::Passed;
    run.renderCount   = 1;
    run.backend       = "synthetic-test-device";
    run.surfaceWidth  = 32;
    run.surfaceHeight = 24;
    run.inputs        = {
        {.role = "screenPackage", .id = "demo", .locale = {}, .sha256 = std::string(64, 'c')},
        {.role = "goldens", .id = "demo", .locale = {}, .sha256 = sha64},
        {.role = "shaderPackage", .id = "mdux-ui", .locale = {}, .sha256 = sha64b},
        {.role = "fontPackage", .id = "roboto", .locale = "en-US", .sha256 = sha64},
        {.role = "textPackage", .id = "demo-en", .locale = "en-US", .sha256 = sha64b},
    };
    run.obligations = {
        {.kind = vu::ObligationKind::Golden, .nodeId = "title", .scope = "en-US", .check = "Bounds"},
        {.kind = vu::ObligationKind::Golden, .nodeId = "title", .scope = "en-US", .check = "ColorHash"},
    };
    run.outcomes = {
        {.finding = boundsFinding, .nodeId = "title", .scope = "en-US", .check = "Bounds", .profile = mdux::verify::extentEqualityProfile},
        {.finding = mdux::verify::Finding::Held, .nodeId = "title", .scope = "en-US", .check = "ColorHash", .profile = mdux::verify::tintCompositionProfile},
    };
    return run;
}

const std::filesystem::path manifestPath{std::filesystem::path{MDUX_REPO_ROOT} / "medui-conformance.toml"};

const mdux::spec::Register endoscopeMonitorEmitsAValidPassingEnvelope{
    "mdux-verify-ui derives a schema-valid, self-consistent RENDERED evidence envelope",
    "verify",
    [] {
        return speclab::Test("medui-evidence-endoscope-monitor")
            .Given("a real verify run of generated/screen/endoscope-monitor on this device", [] {})
            .When("its RunResult is passed to deriveRenderedEvidence()", [] {})
            .Then("the envelope validates against evidence.schema.json and aggregates to pass",
                  [] {
                      mdux::spec::Checks                 checks;
                      const std::filesystem::path       repo{MDUX_REPO_ROOT};
                      const vu::RunResult               result =
                          vu::run(repo / "generated" / "screen" / "endoscope-monitor", repo / "generated");

                      if (result.state == vu::RunState::NoRenderDevice) {
                          // The bake rendered this screen (#254), so a device provably existed at
                          // build time. One that is gone now is infrastructure, not an absent GPU.
                          checks.expect(false, "a device rendered this screen at bake time but is unavailable now");
                          checks.raise();
                          return;
                      }
                      checks.expect(result.state == vu::RunState::Passed,
                                    std::format("the committed screen still verifies (state {})", static_cast<int>(result.state)));

                      const auto derived = vu::deriveRenderedEvidence(result, "endoscope-monitor", repo / "medui-conformance.toml");
                      if (!derived.has_value()) {
                          checks.expect(false, std::format("deriveRenderedEvidence failed: {}", vu::describe(derived.error())));
                          checks.raise();
                          return;
                      }

                      // Per approved locale (en-US, fr-FR, vi-VN and ru-RU since #318 and #401): 3 Bounds
                      // + 2 ColorHash map, while 3 InkContainment (mdux.local/ink-containment, stronger
                      // than shared R02, #422) and 3 LocalizedTextPresence outcomes
                      // (mdux.local/ink-coverage) are implementation-local and excluded. Each locale adds
                      // one scope - so 20 mapped obligations and 24 excluded across the four scopes.
                      // The state matrix (#455) has no shared equivalent either: all of it is excluded.
                      const auto stateOutcomes = static_cast<std::size_t>(std::ranges::count_if(result.outcomes, [](const vu::Outcome& outcome) {
                          return outcome.check.starts_with("State");
                      }));
                      checks.expect(stateOutcomes > 0, "the committed screen owes state checks");
                      checks.expect(derived->excludedOutcomes == 24 + stateOutcomes,
                                    std::format("{} implementation-local outcomes excluded, saw {}", 24 + stateOutcomes, derived->excludedOutcomes));

                      const json::Value& envelope     = derived->envelope;
                      const json::Value* obligations  = envelope.find("obligations");
                      const json::Value* rows         = envelope.find("rows");
                      checks.expect(obligations != nullptr && rows != nullptr && obligations->elements().size() == 20 && rows->elements().size() == 20,
                                    std::format("20 obligations and 20 rows, saw {} / {}",
                                                obligations != nullptr ? obligations->elements().size() : 0,
                                                rows != nullptr ? rows->elements().size() : 0));

                      // Valid against the shared schema.
                      const std::optional<std::filesystem::path> corpus = corpusRootOrSkip(checks);
                      if (!corpus) {
                          checks.raise();
                          return;
                      }
                      const json::Value evidenceSchema = pinnedSchema(*corpus, "evidence");
                      const std::vector<std::string> problems = mdux::tools::schema::validate(envelope, evidenceSchema);
                      checks.expect(problems.empty(),
                                    std::format("the envelope is valid against evidence.schema.json{}",
                                                problems.empty() ? "" : std::format(" (first: {})", problems.front())));

                      // Aggregates to pass through the same E01-E03 logic conformance_spec runs.
                      if (obligations != nullptr && rows != nullptr) {
                          const Aggregate aggregate = aggregateEvidence(
                              obligations->elements(), rows->elements(), identitySchemaFromEvidence(evidenceSchema), "<derived envelope>");
                          checks.expect(aggregate.outcome == "pass",
                                        std::format("aggregate-evidence over the derived envelope is pass, got {}", aggregate.outcome));
                          checks.expect(std::ranges::all_of(aggregate.rowOutcomes, [](const std::string& o) { return o == "pass"; }),
                                        "every row outcome is pass");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register derivationIsPureAndSchemaValid{
    "deriveRenderedEvidence maps checks and outcomes without a device",
    "evidence-unit",
    [] {
        return speclab::Test("medui-evidence-derivation")
            .Given("hand-built RunResults over one node", [] {})
            .When("deriveRenderedEvidence runs on each", [] {})
            .Then("the envelope is schema-valid and Finding maps to the row outcome",
                  [] {
                      mdux::spec::Checks checks;

                      // A held Bounds and a held ColorHash -> two rows, both pass, schema-valid.
                      const auto held = vu::deriveRenderedEvidence(syntheticRun(mdux::verify::Finding::Held), "demo", manifestPath);
                      if (!held.has_value()) {
                          checks.expect(false, std::format("derive failed: {}", vu::describe(held.error())));
                          checks.raise();
                          return;
                      }
                      checks.expect(held->excludedOutcomes == 0, "nothing excluded");
                      const json::Value& env = held->envelope;
                      checks.expect(env.find("obligations")->elements().size() == 2 && env.find("rows")->elements().size() == 2, "two obligations, two rows");

                      const std::optional<std::filesystem::path> corpus = corpusRootOrSkip(checks);
                      if (!corpus) {
                          checks.raise();
                          return;
                      }
                      const json::Value evidenceSchema = pinnedSchema(*corpus, "evidence");
                      checks.expect(mdux::tools::schema::validate(env, evidenceSchema).empty(), "held envelope is schema-valid");
                      const Aggregate heldAgg = aggregateEvidence(env.find("obligations")->elements(), env.find("rows")->elements(),
                                                                  identitySchemaFromEvidence(evidenceSchema), "<synthetic held>");
                      checks.expect(heldAgg.outcome == "pass", "held run aggregates to pass");

                      // NoBaseline -> missing-baseline; the aggregate then fails (not every row passed).
                      const auto noBaseline = vu::deriveRenderedEvidence(syntheticRun(mdux::verify::Finding::NoBaseline), "demo", manifestPath);
                      checks.expect(noBaseline.has_value(), "derive succeeds for a NoBaseline outcome");
                      if (noBaseline.has_value()) {
                          const auto& rows = noBaseline->envelope.find("rows")->elements();
                          checks.expect(rows.size() == 2 && rows[0].find("outcome")->asString().value_or("") == "missing-baseline",
                                        "the NoBaseline Bounds outcome becomes missing-baseline");
                          const Aggregate agg = aggregateEvidence(noBaseline->envelope.find("obligations")->elements(), rows,
                                                                  identitySchemaFromEvidence(evidenceSchema), "<synthetic no-baseline>");
                          checks.expect(agg.outcome == "fail", "a missing-baseline row makes the aggregate fail");
                      }

                      // A ForeignColour finding -> fail.
                      const auto foreign = vu::deriveRenderedEvidence(syntheticRun(mdux::verify::Finding::ForeignColour), "demo", manifestPath);
                      checks.expect(foreign.has_value(), "derive succeeds for a ForeignColour outcome");
                      if (foreign.has_value()) {
                          checks.expect(foreign->envelope.find("rows")->elements()[0].find("outcome")->asString().value_or("") == "fail",
                                        "a ForeignColour Bounds outcome becomes fail");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register envelopeAndArtifactShareOneMapping{
    "the derived envelope maps exactly the checks canonicalRenderedCheckFor maps",
    "evidence-unit",
    [] {
        return speclab::Test("medui-evidence-one-mapping")
            .Given("one outcome of every check MduX can run, each under its own local profile", [] {})
            .When("deriveRenderedEvidence runs on them", [] {})
            .Then("a check becomes a row exactly when canonicalRenderedCheckFor maps its profile, under that check id",
                  [] {
                      mdux::spec::Checks checks;

                      vu::RunResult run = syntheticRun(mdux::verify::Finding::Held);
                      run.obligations.clear();
                      run.outcomes.clear();
                      std::vector<std::string_view> names{"Bounds", "ColorHash", "InkContainment", "LocalizedTextPresence"};
                      for (const std::string_view name : names) {
                          const auto profile = mdux::verify::profileForCheckName(name);
                          if (!profile.has_value()) {
                              checks.expect(false, std::format("{} has a local profile", name));
                              continue;
                          }
                          run.obligations.push_back({.kind = vu::ObligationKind::Golden, .nodeId = "n", .scope = "en-US", .check = std::string{name}});
                          run.outcomes.push_back({.finding = mdux::verify::Finding::Held, .nodeId = "n", .scope = "en-US", .check = std::string{name}, .profile = *profile});
                      }

                      const auto derived = vu::deriveRenderedEvidence(run, "demo", manifestPath);
                      if (!derived.has_value()) {
                          checks.expect(false, std::format("derive failed: {}", vu::describe(derived.error())));
                          checks.raise();
                          return;
                      }

                      std::vector<std::string> expected;
                      for (const std::string_view name : names) {
                          if (const auto canonical = mdux::verify::canonicalRenderedCheckFor(*mdux::verify::profileForCheckName(name))) {
                              expected.emplace_back(canonical->checkId);
                          }
                      }
                      std::vector<std::string> seen;
                      for (const json::Value& identity : derived->envelope.find("obligations")->elements()) {
                          seen.emplace_back(identity.find("check")->find("id")->asString().value_or(""));
                      }
                      checks.expect(seen == expected, "the envelope carries the committed mapping's checks, in order");
                      checks.expect(derived->excludedOutcomes == names.size() - expected.size(), "everything else is counted as implementation-local");
                      checks.expect(std::ranges::find(seen, "ink-containment") == seen.end(),
                                    "InkContainment is not reported under the shared ink-containment id (#422)");
                      checks.raise();
                  })
            .Execute();
    }};

/// The `configuration` token of every derived obligation, in order.
[[nodiscard]] std::vector<std::string> tokensOf(const vu::RunResult& run) {
    std::vector<std::string> tokens;
    const auto               derived = vu::deriveRenderedEvidence(run, "demo", manifestPath);
    if (!derived.has_value()) {
        return tokens;
    }
    for (const json::Value& identity : derived->envelope.find("obligations")->elements()) {
        tokens.emplace_back(identity.find("configuration")->asString().value_or(""));
    }
    return tokens;
}

/// `syntheticRun()` with the measurement each golden check records: its ground, ink threshold and blend tolerance.
[[nodiscard]] vu::RunResult measuredRun() {
    vu::RunResult run = syntheticRun(mdux::verify::Finding::Held);
    const mdux::core::ColorRgba8 ground{.r = 0, .g = 0, .b = 0, .a = 255};
    const auto                   checks = std::array{mdux::verify::CvCheck::Bounds, mdux::verify::CvCheck::ColorHash};
    for (std::size_t index = 0; index < run.outcomes.size(); ++index) {
        run.outcomes[index].ground                = ground;
        run.outcomes[index].groundThreshold       = mdux::verify::groundThresholdOf(checks[index], 2);
        run.outcomes[index].blendTolerance        = mdux::verify::blendToleranceOf(checks[index], 2);
        run.outcomes[index].measuredAgainstGround = true;
    }
    return run;
}

const mdux::spec::Register configurationTokenBindsMeasurementAndCheckParameters{
    "the configuration token binds the ink ground, its threshold, the blend tolerance, the theme and the minimum contrast",
    "evidence-unit",
    [] {
        return speclab::Test("medui-evidence-configuration-token")
            .Given("a measured run, and copies of it differing in exactly one setting each", [] {})
            .When("the tokens of their obligations are derived", [] {})
            .Then("one differing setting changes the tokens it governs, and equal settings give equal tokens",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         base = tokensOf(measuredRun());
                      checks.expect(base.size() == 2 && base[0].size() == 64 && base[1].size() == 64, "two 64-hex tokens");
                      if (base.size() != 2) {
                          checks.raise();
                          return;
                      }
                      checks.expect(tokensOf(measuredRun()) == base, "equal settings give equal tokens");

                      // Same ground, different check: Bounds compares exactly, ColorHash allows composites.
                      checks.expect(base[0] != base[1], "the Bounds and ColorHash obligations carry different tokens");

                      vu::RunResult ground = measuredRun();
                      ground.outcomes[0].ground.g = 1;
                      const auto g = tokensOf(ground);
                      checks.expect(g.size() == 2 && g[0] != base[0] && g[1] == base[1], "a different ground changes only that obligation's token");

                      vu::RunResult threshold = measuredRun();
                      threshold.outcomes[1].groundThreshold += 1;
                      const auto t = tokensOf(threshold);
                      checks.expect(t.size() == 2 && t[1] != base[1] && t[0] == base[0], "a different ground threshold changes only that obligation's token");

                      vu::RunResult tolerance = measuredRun();
                      tolerance.outcomes[1].blendTolerance += 1;
                      const auto tol = tokensOf(tolerance);
                      checks.expect(tol.size() == 2 && tol[1] != base[1] && tol[0] == base[0], "a different blend tolerance changes only that obligation's token");
                      checks.expect(tol[1] != t[1], "the threshold and the tolerance are bound separately");

                      vu::RunResult theme = measuredRun();
                      theme.themeId       = "dark";
                      const auto th       = tokensOf(theme);
                      checks.expect(th.size() == 2 && th[0] != base[0] && th[1] != base[1], "a different approved theme changes every token");

                      vu::RunResult contrast = measuredRun();
                      contrast.minContrast   = 4.5;
                      const auto c           = tokensOf(contrast);
                      checks.expect(c.size() == 2 && c[0] != base[0] && c[1] != base[1], "a minimum contrast changes every token");
                      contrast.minContrast = 3.0;
                      checks.expect(tokensOf(contrast) != c, "a different minimum contrast changes them again");

                      vu::RunResult declared  = measuredRun();
                      declared.textCentiRatio = 450;
                      declared.safetyCriticalCentiRatio = 455;
                      const auto dc = tokensOf(declared);
                      checks.expect(dc.size() == 2 && dc[0] != base[0] && dc[1] != base[1], "a declared minimum is bound");
                      declared.safetyCriticalNodes = {declared.outcomes[0].nodeId};
                      const auto sc                = tokensOf(declared);
                      checks.expect(sc.size() == 2 && sc[0] != dc[0], "the stricter minimum in force for a node is the one bound");

                      vu::RunResult inked = measuredRun();
                      inked.outcomes[1].hasInk = true;
                      inked.outcomes[1].ink    = mdux::core::ColorRgba8{.r = 255, .g = 255, .b = 255, .a = 255};
                      const auto i             = tokensOf(inked);
                      checks.expect(i.size() == 2 && i[1] != base[1] && i[0] == base[0], "accepting a paired ink changes only that obligation's token");
                      vu::RunResult otherInk = inked;
                      otherInk.outcomes[1].ink.r = 254;
                      const auto oi              = tokensOf(otherInk);
                      checks.expect(oi.size() == 2 && oi[1] != i[1] && oi[0] == base[0], "a different paired ink changes the token again");
                      vu::RunResult staleInk = measuredRun();
                      staleInk.outcomes[1].ink = inked.outcomes[1].ink;
                      checks.expect(tokensOf(staleInk) == base, "an ink colour the check did not accept is not bound");

                      vu::RunResult unmeasured = measuredRun();
                      unmeasured.outcomes[0].measuredAgainstGround = false;
                      checks.expect(tokensOf(unmeasured)[0] != base[0], "an obligation with no recorded ground is not the same as one measured against black");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register thresholdAndToleranceAreTheCheckOwnRules{
    "groundThresholdOf and blendToleranceOf are the slacks the golden checks decide with",
    "evidence-unit",
    [] {
        return speclab::Test("medui-evidence-threshold-and-tolerance")
            .Given("composites of zero, one and two", [] {})
            .When("each golden check is asked for its ink threshold and blend tolerance", [] {})
            .Then("both tell ink from the ground exactly, and only ColorHash tolerates one blend step per composite",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::size_t composites : {0U, 1U, 2U}) {
                          checks.expect(mdux::verify::groundThresholdOf(mdux::verify::CvCheck::Bounds, composites) == 0, "Bounds tells ink from ground exactly");
                          checks.expect(mdux::verify::groundThresholdOf(mdux::verify::CvCheck::ColorHash, composites) == 0, "ColorHash tells ink from ground exactly");
                          checks.expect(mdux::verify::blendToleranceOf(mdux::verify::CvCheck::Bounds, composites) == 0, "Bounds makes no blend judgement");
                          checks.expect(mdux::verify::blendToleranceOf(mdux::verify::CvCheck::ColorHash, composites) == composites, "ColorHash allows one step per composite");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register derivationRefusesUnusableRuns{
    "deriveRenderedEvidence refuses a run with nothing shared to publish",
    "evidence-unit",
    [] {
        return speclab::Test("medui-evidence-derivation-refusals")
            .Given("a run that could not be made, and one with only implementation-local outcomes", [] {})
            .When("deriveRenderedEvidence runs on each", [] {})
            .Then("each is refused with the right error", [] {
                mdux::spec::Checks checks;

                vu::RunResult couldNotRun;
                couldNotRun.state = vu::RunState::CouldNotRun;
                const auto notRun = vu::deriveRenderedEvidence(couldNotRun, "demo", manifestPath);
                checks.expect(!notRun.has_value() && notRun.error() == vu::EvidenceError::NotRun, "a run that never evaluated is NotRun");

                vu::RunResult localOnly = syntheticRun(mdux::verify::Finding::Held);
                localOnly.obligations = {{.kind = vu::ObligationKind::Text, .nodeId = "title", .scope = "en-US", .check = "LocalizedTextPresence"}};
                localOnly.outcomes    = {{.finding = mdux::verify::Finding::Held, .nodeId = "title", .scope = "en-US", .check = "LocalizedTextPresence",
                                          .profile = mdux::verify::inkCoverageProfile}};
                const auto mapless = vu::deriveRenderedEvidence(localOnly, "demo", manifestPath);
                checks.expect(!mapless.has_value() && mapless.error() == vu::EvidenceError::NoMappableObligation,
                              "a run of only LocalizedTextPresence has no shared obligation");

                // A missing outcome (fewer than the enumerated obligations) is refused, not
                // published as a smaller-but-self-consistent envelope.
                vu::RunResult dropped = syntheticRun(mdux::verify::Finding::Held);
                dropped.outcomes.pop_back();
                const auto mismatch = vu::deriveRenderedEvidence(dropped, "demo", manifestPath);
                checks.expect(!mismatch.has_value() && mismatch.error() == vu::EvidenceError::OutcomeMismatch,
                              "an incomplete outcome set is OutcomeMismatch");

                // A substituted outcome for the wrong node is refused.
                vu::RunResult substituted   = syntheticRun(mdux::verify::Finding::Held);
                substituted.outcomes[0].nodeId = "someone-else";
                const auto substituteResult = vu::deriveRenderedEvidence(substituted, "demo", manifestPath);
                checks.expect(!substituteResult.has_value() && substituteResult.error() == vu::EvidenceError::OutcomeMismatch,
                              "an outcome paired to the wrong obligation is OutcomeMismatch");

                // An unrecognised check name is refused, not silently excluded.
                vu::RunResult unknown       = syntheticRun(mdux::verify::Finding::Held);
                unknown.obligations[0].check = "SomethingElse";
                unknown.outcomes[0].check    = "SomethingElse";
                const auto unknownResult    = vu::deriveRenderedEvidence(unknown, "demo", manifestPath);
                checks.expect(!unknownResult.has_value() && unknownResult.error() == vu::EvidenceError::UnknownCheck,
                              "an unrecognised check name is UnknownCheck");
                checks.raise();
            })
            .Execute();
    }};

}  // namespace

const mdux::spec::Register minContrastReportsTheCommittedLowContrastButtons{
    "--min-contrast holds the committed endoscope-monitor at 4.5:1 and names the buttons below a higher minimum",
    "verify",
    [] {
        return speclab::Test("verify-ui-min-contrast-endoscope")
            .Given("the committed endoscope-monitor, which verifies, a declared minimum of 4.5:1 and a stricter 6.9:1", [] {})
            .When("the production driver runs with and without the minimum", [] {})
            .Then("the run passes without the claim and at 4.5:1 (#432), and at 6.9:1 names freeze at 6.84:1 and emergency-halt at 5.37:1 (#428)",
                  [] {
                      mdux::spec::Checks          checks;
                      const std::filesystem::path repo{MDUX_REPO_ROOT};
                      const auto                  screen = repo / "generated" / "screen" / "endoscope-monitor";
                      const vu::RunResult         without = vu::run(screen, vu::RunOptions{.artifactRoot = repo / "generated"});
                      if (without.state == vu::RunState::NoRenderDevice) {
                          checks.expect(false, "a device rendered this screen at bake time but is unavailable now");
                          checks.raise();
                          return;
                      }
                      checks.expect(without.state == vu::RunState::Passed, "the committed screen verifies without the claim");
                      // The claim #432 exists to make true: every text the committed screen draws reaches
                      // the provisional 4.5:1 against the ground under it. Not a clinical finding and not
                      // a conformance claim - the palette and the figure are an unreviewed proposal.
                      const vu::RunResult held = vu::run(screen, vu::RunOptions{.artifactRoot = repo / "generated", .minContrast = 4.5});
                      checks.expect(held.state == vu::RunState::Passed, "every text of the committed screen reaches 4.5:1");
                      // A stricter figure keeps the diagnostic itself covered, with the ratios the
                      // opaque-face presentation measures: Title on Neutral, white on Fault.
                      const vu::RunResult with = vu::run(screen, vu::RunOptions{.artifactRoot = repo / "generated", .minContrast = 6.9});
                      checks.expect(with.state == vu::RunState::ChecksFailed, "above what the buttons reach the run fails");
                      std::size_t freeze = 0, halt = 0;
                      for (const auto& d : with.diagnostics) {
                          if (d.code == "VUI013" && d.message.find("'freeze'") != std::string::npos && d.message.find("6.84:1") != std::string::npos) ++freeze;
                          if (d.code == "VUI013" && d.message.find("'emergency-halt'") != std::string::npos && d.message.find("5.37:1") != std::string::npos) ++halt;
                      }
                      checks.expect(freeze == 1 && halt == 1, std::format("each button is named once with its ratio (freeze {}, emergency-halt {})", freeze, halt));
                      const vu::RunResult lenient = vu::run(screen, vu::RunOptions{.artifactRoot = repo / "generated", .minContrast = 1.2});
                      checks.expect(lenient.state == vu::RunState::Passed, "a minimum every text meets does not fail the run");
                      checks.raise();
                  })
            .Execute();
    }};
