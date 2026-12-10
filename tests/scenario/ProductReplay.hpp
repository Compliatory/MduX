// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/scenario
// Role: The host loop of a product scenario (#529): a `Navigator`, `resolveProductPress()` and a `PressLatch` driven by
//       the committed gallery scenario over the committed gallery product.
// Zone: test | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-020 Bounded interaction scenarios and their replay
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Included after the imports of the two suites that use it. It must stay allocation-free: the noheap suite runs it.

#pragma once

namespace mdux::spec::product {

namespace ms = mdux::medui;
namespace gen = mdux::medui::generated;

/// The gallery's compiled screens by id, built once from `constexpr` packages.
struct GalleryScreens {
    std::array<ms::ScreenPackage, 16> screens{
        gen::screen_gallery_shell::package(),
        gen::screen_gallery_layout::package(),
        gen::screen_gallery_actions::package(),
        gen::screen_gallery_choice::package(),
        gen::screen_gallery_selection::package(),
        gen::screen_gallery_range::package(),
        gen::screen_gallery_entry::package(),
        gen::screen_gallery_date::package(),
        gen::screen_gallery_readings::package(),
        gen::screen_gallery_indicators::package(),
        gen::screen_gallery_charts::package(),
        gen::screen_gallery_tables::package(),
        gen::screen_gallery_content::package(),
        gen::screen_gallery_marks::package(),
        gen::screen_gallery_streaming::package(),
        gen::screen_gallery_notice::package(),
    };

    [[nodiscard]] const ms::ScreenPackage* find(std::string_view id) const noexcept {
        for (const ms::ScreenPackage& screen : screens) {
            if (screen.id == id) {
                return &screen;
            }
        }
        return nullptr;
    }
};

/// Replays `scenario` over `product`. Every move goes through the navigator; a press goes through
/// `resolveProductPress()` and acts on release inside the control it armed.
[[nodiscard]] inline ms::ReplayReport replayProduct(const ms::CompiledScenario& scenario, const ms::ProductPackage& product,
                                                    const GalleryScreens& screens, std::span<ms::StepOutcome> outcomes) noexcept {
    ms::ScenarioRunner               runner{scenario, outcomes};
    ms::Navigator                    navigator{product};
    ms::PressLatch                   latch{};
    std::array<ms::InputEvent, 8>    storage{};
    ms::EventQueue                   queue{storage};
    const ms::ScreenPackage* const   frame = screens.find(product.frame);

    while (!runner.finished()) {
        static_cast<void>(runner.loadNextBatch(queue));
        const std::uint64_t now = runner.nowMs();
        std::string_view    refusal{};
        std::string_view    buttonNode{};
        std::string_view    buttonSource{};
        std::optional<ms::ActionTrace> action{};

        for (const ms::ScenarioTurn& turn : runner.turns()) {
            if (const auto shown = navigator.showPage(turn.pager, turn.index, now, runner.reducedMotion()); !shown) {
                refusal = ms::toWire(shown.error());
            }
        }
        while (const auto event = queue.pop()) {
            const auto* const pointer = std::get_if<ms::PointerEvent>(&*event);
            if (pointer == nullptr) {
                continue;
            }
            if (pointer->kind == ms::PointerKind::Cancel) {
                latch.cancel();  // whatever was held is void, wherever the pointer now is
                continue;
            }
            const ms::ScreenPackage* const screen = screens.find(navigator.screen());
            if (screen == nullptr) {
                continue;
            }
            const auto routed = ms::resolveProductPress(navigator, frame, *screen, screens.find(navigator.layer()), pointer->x, pointer->y, false, now, runner.reducedMotion());
            if (!routed) {
                refusal = ms::toWire(routed.error());
                latch.cancel();
                continue;
            }
            const std::string_view node = routed->has_value() ? (*routed)->press.nodeId : std::string_view{};
            if (pointer->kind == ms::PointerKind::Down) {
                latch.arm(node, 0);
                continue;
            }
            if (pointer->kind != ms::PointerKind::Up || !latch.release(node, 0) || !routed->has_value()) {
                continue;
            }
            const ms::PressAction& press = (*routed)->press;
            if (press.event.has_value()) {
                action = ms::ActionTrace{.nodeId = press.nodeId, .requirement = press.requirement, .event = *press.event};
            } else {
                buttonNode   = press.nodeId;
                buttonSource = press.source;
            }
            if (press.navigation.declared()) {
                if (const auto moved = navigator.follow(press, (*routed)->frame, now, runner.reducedMotion()); !moved) {
                    refusal = ms::toWire(moved.error());
                }
            }
        }
        runner.observe({.clock = scenario.pinnedClock,
                        .action = action,
                        .buttonNode = buttonNode,
                        .buttonSource = buttonSource,
                        .latchArmed = latch.armedNode(),
                        .screen = navigator.screen(),
                        .layer = navigator.layer(),
                        .navigation = refusal});
    }
    runner.finish();
    return runner.report();
}

}  // namespace mdux::spec::product
