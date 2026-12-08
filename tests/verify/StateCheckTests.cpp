// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/verify
// Role: BDD scenarios for the state-mark checks of the verifier (#455).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-031 Interaction and data-quality states
// LLM: Read include/mdux/verify/Verify.cppm (stateMarkPresent and siblings). An uncontained mark cannot be produced by
//      the screen runtime, so these hand-painted frames are the only place containment can be seen to fail.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.medui.schema;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"
#include "SyntheticFrame.hpp"

namespace {

namespace ms = mdux::medui;
namespace mv = mdux::verify;
using mdux::test::verify::Canvas;

constexpr mdux::core::ColorRgba8 ground{.r = 10, .g = 10, .b = 10, .a = 255};
constexpr mdux::core::ColorRgba8 bright{.r = 200, .g = 200, .b = 200, .a = 255};
// A different hue at almost the ground's luminance: (54*40 + 183*0 + 19*60) >> 8 = 12.
constexpr mdux::core::ColorRgba8 hueOnly{.r = 40, .g = 0, .b = 60, .a = 255};
constexpr ms::NodeRect           node{.x = 8, .y = 8, .width = 32, .height = 16};

[[nodiscard]] Canvas painted(ms::NodeRect where, mdux::core::ColorRgba8 colour) {
    Canvas canvas{64, 64, ground};
    canvas.fill(where, colour);
    return canvas;
}

const mdux::spec::Register aStateMarkMustBeSeenInLuminance{
    "StateMarkPresent holds on a mark of another luminance and refuses none, a tiny one and a hue-only one",
    "evidence-unit",
    [] {
        return speclab::Test("verify-state-mark-present")
            .Given("an unmarked frame and four candidate marked frames", [] {})
            .When("stateMarkPresent() compares each to it", [] {})
            .Then("only the visible mark holds",
                  [] {
                      mdux::spec::Checks checks;
                      const Canvas       unmarked{64, 64, ground};
                      const auto         judge = [&](const Canvas& marked) {
                          return mv::stateMarkPresent(unmarked.view(), marked.view(), node, "n", mv::RenderScope::localeFree()).finding;
                      };
                      checks.expect(judge(painted({8, 8, 4, 16}, bright)) == mv::Finding::Held, "a bar in the node is seen");
                      checks.expect(judge(unmarked) == mv::Finding::MarkNotVisible, "no change is no mark");
                      checks.expect(judge(painted({8, 8, 7, 1}, bright)) == mv::Finding::MarkNotVisible, "seven pixels are not enough");
                      checks.expect(judge(painted(node, hueOnly)) == mv::Finding::MarkNotVisible, "a change of hue alone is not seen");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aStateMarkStaysInItsNode{
    "StateMarkContained refuses a mark that changes one pixel outside its node",
    "evidence-unit",
    [] {
        return speclab::Test("verify-state-mark-contained")
            .Given("a mark inside the node, and the same mark one pixel wider", [] {})
            .When("stateMarkContained() compares each to the unmarked frame", [] {})
            .Then("the first holds and the second is MarkLeftItsNode",
                  [] {
                      mdux::spec::Checks checks;
                      const Canvas       unmarked{64, 64, ground};
                      const auto         judge = [&](const Canvas& marked) {
                          return mv::stateMarkContained(unmarked.view(), marked.view(), node, "n", mv::RenderScope::localeFree()).finding;
                      };
                      checks.expect(judge(painted(node, bright)) == mv::Finding::Held, "the whole node may change");
                      checks.expect(judge(painted({8, 8, 33, 16}, bright)) == mv::Finding::MarkLeftItsNode, "one column further is out");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register twoStatesDifferInLuminance{
    "StateMarkDistinct refuses two states that differ only in hue",
    "evidence-unit",
    [] {
        return speclab::Test("verify-state-mark-distinct")
            .Given("two marked frames of one node", [] {})
            .When("stateMarkDistinct() compares them", [] {})
            .Then("a luminance difference holds and a hue difference is StatesIndistinct",
                  [] {
                      mdux::spec::Checks checks;
                      const Canvas       first  = painted({8, 8, 4, 16}, bright);
                      const Canvas       second = painted({36, 8, 4, 16}, bright);
                      checks.expect(mv::stateMarkDistinct(first.view(), second.view(), node, "n", mv::RenderScope::localeFree()).finding == mv::Finding::Held,
                                    "bars on opposite sides are told apart");
                      const Canvas plain{64, 64, ground};
                      const Canvas tinted = painted(node, hueOnly);
                      checks.expect(mv::stateMarkDistinct(plain.view(), tinted.view(), node, "n", mv::RenderScope::localeFree()).finding
                                        == mv::Finding::StatesIndistinct,
                                    "hue alone does not tell them apart");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register everyStateCheckHasAProfileAndEverySkippedCheckAReason{
    "Every state check names a local profile, and every check a state makes meaningless says why",
    "evidence-unit",
    [] {
        return speclab::Test("verify-state-profiles")
            .Given("the state checks and the static check names", [] {})
            .When("their profiles and reasons are asked for", [] {})
            .Then("each is present, and a state check is never listed as meaningless",
                  [] {
                      mdux::spec::Checks checks;
                      for (const mv::StateCheck check :
                           {mv::StateCheck::MarkPresent, mv::StateCheck::MarkContained, mv::StateCheck::MarkDistinct, mv::StateCheck::WorstCaseBudget}) {
                          checks.expect(mv::profileForCheckName(mv::spell(check)).has_value(), std::format("{} has a profile", mv::spell(check)));
                          checks.expect(mv::notMeaningfulUnderState(mv::spell(check)).empty(), std::format("{} is meaningful", mv::spell(check)));
                      }
                      for (const std::string_view check : {"Bounds", "ColorHash", "InkContainment", "LocalizedTextPresence", "RegionPainted"}) {
                          checks.expect(!mv::notMeaningfulUnderState(check).empty(), std::format("{} says why", check));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
