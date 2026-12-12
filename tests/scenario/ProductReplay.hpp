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
    std::array<ms::ScreenPackage, 23> screens{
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
        gen::screen_gallery_menus::package(),
        gen::screen_gallery_drawers::package(),
        gen::screen_gallery_flows::package(),
        gen::screen_gallery_toasts::package(),
        gen::screen_gallery_confirms::package(),
        gen::screen_gallery_notice::package(),
        gen::screen_gallery_dialog::package(),
        gen::screen_gallery_message::package(),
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
        // A dialog's answer is named `<screen>/<node>` and its number; it is where the screen compiled it.
        static_cast<void>(runner.loadNextBatch(queue, [&](std::string_view named, std::string_view part) -> std::optional<ms::SurfacePoint> {
            const std::size_t              slash  = named.find('/');
            const ms::ScreenPackage* const screen = slash == std::string_view::npos ? nullptr : screens.find(named.substr(0, slash));
            const ms::CompiledNode* const  node   = screen == nullptr ? nullptr : screen->find(named.substr(slash + 1));
            std::size_t                    number = 0;
            const auto parsed = std::from_chars(part.data(), part.data() + part.size(), number);
            if (node == nullptr || parsed.ec != std::errc{} || number >= ms::controlParts(node->payload)) {
                return std::nullopt;
            }
            const ms::NodeRect area = ms::controlPressArea(*node, number);
            return ms::SurfacePoint{.x = static_cast<decltype(ms::SurfacePoint::x)>(area.x + area.width / 2),
                                    .y = static_cast<decltype(ms::SurfacePoint::x)>(area.y + area.height / 2)};
        }));
        const std::uint64_t now = runner.nowMs();
        std::string_view    refusal{};
        std::string_view    buttonNode{};
        std::string_view    buttonSource{};
        std::optional<ms::ActionTrace> action{};
        std::string_view               answerNode{};
        std::string_view               answer{};

        for (const ms::ScenarioTurn& turn : runner.turns()) {
            if (const auto shown = navigator.showPage(turn.pager, turn.index, now, runner.reducedMotion()); !shown) {
                refusal = ms::toWire(shown.error());
            }
        }
        while (const auto event = queue.pop()) {
            const auto* const pointer = std::get_if<ms::PointerEvent>(&*event);
            if (pointer == nullptr) {
                if (const auto* focus = std::get_if<ms::FocusEvent>(&*event); focus != nullptr && focus->kind == ms::FocusKind::Leave) {
                    latch.cancel();  // focus lost: whatever was held answers nothing
                }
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
            const auto routed = ms::resolveProductPress(navigator,
                                                        frame,
                                                        *screen,
                                                        screens.find(navigator.layer()),
                                                        pointer->x,
                                                        pointer->y,
                                                        false,
                                                        now,
                                                        ms::LockBinding::unbound(*screen),
                                                        runner.reducedMotion());
            if (!routed) {
                refusal = ms::toWire(routed.error());
                latch.cancel();
                continue;
            }
            const std::string_view node = routed->has_value() ? (*routed)->press.nodeId : std::string_view{};
            if (pointer->kind == ms::PointerKind::Down) {
                latch.arm(node, routed->has_value() ? (*routed)->press.option : 0);
                continue;
            }
            if (pointer->kind != ms::PointerKind::Up || !latch.release(node, routed->has_value() ? (*routed)->press.option : 0) || !routed->has_value()) {
                continue;
            }
            const ms::PressAction& press = (*routed)->press;
            if (press.event.has_value()) {
                action = ms::ActionTrace{.nodeId = press.nodeId, .requirement = press.requirement, .event = *press.event};
            } else {
                buttonNode   = press.nodeId;
                buttonSource = press.source;
            }
            if (!press.answer.empty()) {
                answerNode = press.nodeId;
                answer     = press.answer;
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
                        .answerNode = answerNode,
                        .answer = answer,
                        .screen = navigator.screen(),
                        .layer = navigator.layer(),
                        .navigation = refusal});
    }
    runner.finish();
    return runner.report();
}

}  // namespace mdux::spec::product
