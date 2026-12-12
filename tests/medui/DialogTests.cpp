// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `Dialog` and `MessageBox` (#533): what a press and the keyboard resolve.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-061 Modal dialogs, ADR-043 Selection from a closed list
// LLM: Hand-built nodes; the layer's modality over a page is the product's and is covered by the replayed scenario.

import std;
import speclab;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<ms::CompiledNode, 1> nodesFor(ms::DialogButtons buttons) {
    return {ms::CompiledNode{.id      = "ask",
                             .bounds  = {.x = 20, .y = 20, .width = 400, .height = 184},
                             .payload = ms::DialogSpec{.kind        = ms::DialogKind::Dialog,
                                                       .buttons     = buttons,
                                                       .titleKey    = "STR-A",
                                                       .source      = "ask.answer",
                                                       .requirement = "REQ-1"}}};
}

const mdux::spec::Register answers{
    "Each button of a dialog resolves to its member, and nothing else of it activates",
    "evidence-unit",
    [] {
        return speclab::Test("medui-dialog-press")
            .Given("a dialog of each closed set", [] {})
            .When("every pixel of it is pressed, and Cancel is typed", [] {})
            .Then("only the answers resolve, and only a set with Cancel answers the keyboard",
                  [] {
                      mdux::spec::Checks checks;
                      for (const ms::DialogButtons buttons :
                           {ms::DialogButtons::Ok, ms::DialogButtons::OkCancel, ms::DialogButtons::YesNo, ms::DialogButtons::ConfirmCancel}) {
                          const auto              nodes = nodesFor(buttons);
                          const ms::ScreenPackage screen{.id = "d", .surfaceWidth = 440, .surfaceHeight = 224, .nodes = nodes};
                          std::set<std::string_view> seen;
                          for (std::int32_t y = 0; y < screen.surfaceHeight; ++y) {
                              for (std::int32_t x = 0; x < screen.surfaceWidth; ++x) {
                                  const auto press = ms::resolvePress(screen, x, y, ms::LockBinding::unbound(screen));
                                  if (press.has_value() && press->has_value()) {
                                      seen.insert((*press)->answer);
                                  }
                              }
                          }
                          checks.expect(seen.size() == ms::dialogAnswers(buttons), std::string{"one target per answer: "} + std::string{ms::toWire(buttons)});
                          for (std::size_t index = 0; index < ms::dialogAnswers(buttons); ++index) {
                              checks.expect(seen.contains(ms::dialogAnswerName(buttons, index)), "each member resolves");
                          }

                          const bool           cancels = buttons == ms::DialogButtons::OkCancel || buttons == ms::DialogButtons::ConfirmCancel;
                          ms::KeyboardOperator keyboard{};
                          const auto           typed =
                              keyboard.escape(screen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel}, {}, ms::LockBinding::unbound(screen));
                          checks.expect(typed.has_value() && typed->has_value() == cancels, "Cancel answers only a set that has it");
                          checks.expect(!cancels || (*typed)->answer == "Cancel", "with the Cancel member");
                          const auto repeated = keyboard.escape(screen,
                                                                {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel, .repeat = true},
                                                                {},
                                                                ms::LockBinding::unbound(screen));
                          checks.expect(repeated.has_value() && !repeated->has_value(), "a held key answers nothing");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
