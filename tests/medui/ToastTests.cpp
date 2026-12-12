// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `Toast` (#536): its bounded queue over injected time, and its placement rule.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-074 Transient notices restricted to non-safety information
// LLM: a full queue drops the newest and counts it; an index outside the list is refused and is not a drop.

import std;
import speclab;
import mdux.evidence.report;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 3> words{"STR-A", "STR-B", "STR-C"};
constexpr ms::TransitionSpec              fade{.kind = ms::TransitionKind::Fade, .durationMs = 200, .easing = ms::Easing::Linear};
constexpr ms::NodeRect                    area{.x = 0, .y = 0, .width = 200, .height = 48};

constexpr std::array<ms::CompiledNode, 1> plainNodes{ms::CompiledNode{
    .id = "notices", .bounds = area, .payload = ms::ToastSpec{.messageKeys = words, .source = "view.notice", .durationMs = 2000, .queue = 2}}};
constexpr std::array<ms::CompiledNode, 1> fadingNodes{ms::CompiledNode{
    .id = "notices", .bounds = area, .payload = ms::ToastSpec{.messageKeys = words, .source = "view.notice", .durationMs = 2000, .queue = 2, .fade = fade}}};

const ms::ScreenPackage plain{
    .id = "plain", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 320, .surfaceHeight = 200, .nodes = plainNodes};
const ms::ScreenPackage fading{
    .id = "fading", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 320, .surfaceHeight = 200, .nodes = fadingNodes};

const mdux::spec::Register noticeQueue{
    "A notice queue holds what it declares and shows its notices one after another",
    "evidence-unit",
    [] {
        return speclab::Test("medui-notice-queue")
            .Given("a Toast with a queue of two", [] {})
            .When("it is posted into and time passes", [] {})
            .Then("the newest is dropped and counted, and each accepted notice has its time",
                  [] {
                      mdux::spec::Checks           checks;
                      std::array<std::uint32_t, 2> storage{};
                      std::array<std::uint32_t, 3> larger{};
                      checks.expect(!ms::NoticeQueue::create(plain, "notices", larger).has_value(), "storage is exactly the declared queue");
                      checks.expect(!ms::NoticeQueue::create(plain, "other", storage).has_value(), "the node is a Toast of this screen");
                      ms::NoticeQueue queue = ms::NoticeQueue::create(plain, "notices", storage).value_or(ms::NoticeQueue{});

                      checks.expect(!queue.shownAt(0).has_value(), "nothing is shown before a post");
                      checks.expect(!queue.post(3, 0).has_value(), "an index outside the list is refused");
                      checks.expect(queue.droppedCount() == 0 && queue.sizeAt(0) == 0, "and is neither held nor a drop");
                      checks.expect(queue.post(0, 1000) == ms::NoticePost::Queued && queue.post(1, 1000) == ms::NoticePost::Queued, "two fit");
                      checks.expect(queue.post(2, 1500) == ms::NoticePost::DroppedNewest, "the third is dropped");
                      checks.expect(queue.droppedCount() == 1 && queue.sizeAt(1500) == 2, "and counted");

                      const auto message = [&](std::uint64_t nowMs) {
                          const auto shown = queue.shownAt(nowMs);
                          return shown.has_value() ? std::optional{shown->message} : std::nullopt;
                      };
                      checks.expect(message(1000) == 0U && message(2999) == 0U, "the first for its duration");
                      checks.expect(message(3000) == 1U && message(4999) == 1U, "then the second for its own");
                      checks.expect(!message(5000).has_value(), "then nothing");
                      checks.expect(queue.post(2, 3000) == ms::NoticePost::Queued && message(5000) == 2U, "an expired notice makes room");
                      queue.clear();
                      checks.expect(!message(5000).has_value() && queue.droppedCount() == 1, "clearing keeps the count");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register noticeFade{
    "A notice fades inside its duration, and not under reduced motion",
    "evidence-unit",
    [] {
        return speclab::Test("medui-notice-fade")
            .Given("a Toast with a 200 ms fade", [] {})
            .When("its opacity is read through its life", [] {})
            .Then("it follows injected time",
                  [] {
                      mdux::spec::Checks           checks;
                      std::array<std::uint32_t, 2> storage{};
                      ms::NoticeQueue              queue = ms::NoticeQueue::create(fading, "notices", storage).value_or(ms::NoticeQueue{});
                      checks.expect(queue.post(0, 1000).has_value(), "posted");
                      const auto opacity = [&](std::uint64_t nowMs, bool reduced) {
                          const auto shown = queue.shownAt(nowMs, reduced);
                          return shown.has_value() ? int{shown->opacity} : -1;
                      };
                      checks.expect(opacity(1000, false) == 0, "it starts clear");
                      checks.expect(opacity(1100, false) > 0 && opacity(1100, false) < 255, "fading in");
                      checks.expect(opacity(1200, false) == 255 && opacity(2800, false) == 255, "then opaque");
                      checks.expect(opacity(2900, false) > 0 && opacity(2900, false) < 255, "fading out");
                      checks.expect(opacity(3000, false) == -1, "gone at its duration");
                      checks.expect(opacity(1000, true) == 255 && opacity(2999, true) == 255 && opacity(3000, true) == -1,
                                    "reduced motion removes the fade and not the notice");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register noticePlace{
    "A compiled Toast takes no press and lies only over static content",
    "evidence-unit",
    [] {
        return speclab::Test("medui-notice-place")
            .Given("compiled screens holding a Toast", [] {})
            .When("they are validated and pressed", [] {})
            .Then("a control under or over it is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         press = ms::resolvePress(plain, 100, 24, ms::LockBinding::unbound(plain));
                      checks.expect(press.has_value() && !press->has_value(), "a press on a notice resolves to nothing");

                      const ms::CompiledNode button{.id = "go", .bounds = area, .payload = ms::ButtonSpec{.labelKey = "STR-A", .colorToken = "Theme.Colors.Title", .source = "go"}};
                      const ms::CompiledNode label{.id = "caption", .bounds = area, .payload = ms::LabelSpec{.textKey = "STR-A", .colorToken = "Theme.Colors.Title"}};
                      static constexpr std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = {1}}};
                      const auto verdict = [&](std::array<ms::CompiledNode, 2> pair) {
                          ms::ScreenPackage screen    = plain;
                          screen.nodes                = pair;
                          screen.approvedTextPackages = approvals;
                          screen.budget               = {.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                          const auto result           = screen.validate();
                          return result.has_value() ? std::string{"accepted"} : std::string{ms::describe(result.error())};
                      };
                      const std::string placed{ms::describe(ms::SchemaError::ToastPlacement)};
                      checks.expect(verdict({label, plainNodes[0]}) == "accepted", std::format("over static text: {}", verdict({label, plainNodes[0]})));
                      checks.expect(verdict({button, plainNodes[0]}) == placed, std::format("over a control: {}", verdict({button, plainNodes[0]})));
                      checks.expect(verdict({plainNodes[0], label}) == placed, std::format("under anything: {}", verdict({plainNodes[0], label})));
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
