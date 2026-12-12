// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/verify_ui
// Role: BDD scenarios that run the production verifier over committed screens recompiled to require a stated data
//       quality (#539), for every component of #540 to #547 and the grouping, flow, notice and drawer containers.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-063 Stated data quality
// LLM: `mdux-verify-ui` renders most frames with no state slot, so it must hold the rule off in its own copy of the
//      screen. A new component that shows a bound value takes a screen here.

import std;
import speclab;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.verify.driver;

#include "../framework/SpecLabBridge.hpp"
#include "../framework/TemporaryDirectory.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
namespace vu  = mdux::tools::verify;
using speclab::core::Assertions;

/// Compiles the committed screen `id` with `[dataQuality]` added to its recipe, and verifies the bundle.
void verifiesWithStatedQuality(std::string_view id) {
    mdux::spec::Checks          checks;
    const std::filesystem::path repo{MDUX_REPO_ROOT};
    std::ifstream               in{repo / "recipes/screen" / std::format("{}.toml", id), std::ios::binary};
    Assertions::require(static_cast<bool>(in), "the recipe of '{}' opens", id);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string recipeText = buffer.str() + "\n[dataQuality]\nstated = true\n";
    const std::string recipePath = std::format("virtual/{}.toml", id);

    std::vector<cli::Diagnostic> diagnostics;
    const auto                   recipe = md::parseRecipe(recipeText, recipePath, diagnostics);
    Assertions::require(recipe.has_value(), "the recipe of '{}' parses", id);
    const mdux::tools::InputReader reader = [](const std::filesystem::path& path) {
        return md::readFile(path);
    };
    const auto outputs = md::run(*recipe, recipePath, std::as_bytes(std::span{recipeText}), repo, diagnostics, nullptr, reader);
    Assertions::require(outputs.has_value(), "'{}' compiles: {}", id, diagnostics.empty() ? std::string{} : diagnostics.front().message);
    checks.expect(outputs->packageJson.contains("\"requiresStatedQuality\": true"), "the package asks for a stated quality");

    mdux::test::TemporaryDirectory root{std::format("mdux-verify-ui-quality-{}", id)};
    const std::filesystem::path    bundle = root.path() / "screen" / std::string{id};
    Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle of '{}' is written", id);
    const vu::RunResult result = vu::run(bundle, vu::RunOptions{.artifactRoot = repo / "generated"});
    checks.expect(result.state == vu::RunState::Passed,
                  std::format("'{}' verifies ({})", id, result.diagnostics.empty() ? std::string{} : result.diagnostics.front().message));
    checks.raise();
}

const mdux::spec::Register statedQuality0{
    "mdux-verify-ui verifies confirmed actions on a screen that requires a stated data quality (confirm-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-confirm-panel")
            .Given("the committed confirm-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("confirm-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality1{
    "mdux-verify-ui verifies quantity inputs on a screen that requires a stated data quality (quantity-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-quantity-panel")
            .Given("the committed quantity-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("quantity-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality2{
    "mdux-verify-ui verifies limit editors on a screen that requires a stated data quality (limit-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-limit-panel")
            .Given("the committed limit-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("limit-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality3{
    "mdux-verify-ui verifies sweep waveforms on a screen that requires a stated data quality (waveform-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-waveform-panel")
            .Given("the committed waveform-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("waveform-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality4{
    "mdux-verify-ui verifies trend charts on a screen that requires a stated data quality (trend-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-trend-panel")
            .Given("the committed trend-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("trend-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality5{
    "mdux-verify-ui verifies duration displays on a screen that requires a stated data quality (timer-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-timer-panel")
            .Given("the committed timer-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("timer-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality6{
    "mdux-verify-ui verifies device statuses on a screen that requires a stated data quality (gallery-readings)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-gallery-readings")
            .Given("the committed gallery-readings screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("gallery-readings"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality7{
    "mdux-verify-ui verifies wizards and checklists on a screen that requires a stated data quality (flow-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-flow-panel")
            .Given("the committed flow-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("flow-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality8{
    "mdux-verify-ui verifies toasts on a screen that requires a stated data quality (toast-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-toast-panel")
            .Given("the committed toast-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("toast-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality9{
    "mdux-verify-ui verifies menus on a screen that requires a stated data quality (gallery-menus)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-gallery-menus")
            .Given("the committed gallery-menus screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("gallery-menus"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality10{
    "mdux-verify-ui verifies drawers on a screen that requires a stated data quality (drawer-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-drawer-panel")
            .Given("the committed drawer-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("drawer-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality11{
    "mdux-verify-ui verifies cards and tabs on a screen that requires a stated data quality (grouping-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-grouping-panel")
            .Given("the committed grouping-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("grouping-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality12{
    "mdux-verify-ui verifies pagers on a screen that requires a stated data quality (pager-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-pager-panel")
            .Given("the committed pager-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("pager-panel"); })
            .Execute();
    }};

const mdux::spec::Register statedQuality13{
    "mdux-verify-ui verifies patient banners on a screen that requires a stated data quality (patient-panel)",
    "verify",
    [] {
        return speclab::Test("verify-ui-stated-quality-patient-panel")
            .Given("the committed patient-panel screen, asking for a stated data quality", [] {})
            .When("the production driver verifies it", [] {})
            .Then("it passes", [] { verifiesWithStatedQuality("patient-panel"); })
            .Execute();
    }};

}  // namespace
