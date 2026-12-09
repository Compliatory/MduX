// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — mdux.medui.navigation
// Role: Walking the compiled graph: following a press, remembering the way back and fading between two screens.
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read Navigation.cppm first. The history is bounded: past it the oldest screen is dropped, never overwritten
//      out of order.

module mdux.medui.navigation;

import std;
import mdux.core.result;
import mdux.medui.screen;

namespace mdux::medui {

std::string_view describe(NavigationError error) noexcept {
    switch (error) {
        case NavigationError::NotNavigation: return "the press navigates nowhere";
        case NavigationError::UnknownEdge:   return "no compiled edge from this screen answers the press";
        case NavigationError::NothingBehind: return "there is no screen to go back to";
        case NavigationError::Running:       return "a screen change is still running";
        case NavigationError::BadProduct:    return "the product is not consistent";
    }
    return "unknown navigation error";
}

Navigator::Navigator(const ProductPackage& product) noexcept : product_{&product} {
    if (product.consistent()) {
        current_ = product.start;
    }
}

mdux::core::ResultVoid<NavigationError> Navigator::open(std::string_view screen) noexcept {
    const std::size_t index = product_->indexOf(screen);
    if (current_.empty() || index >= product_->screens.size()) {
        return mdux::core::err(current_.empty() ? NavigationError::BadProduct : NavigationError::UnknownEdge);
    }
    current_ = product_->screens[index];
    depth_   = 0;
    fade_.reset();
    return {};
}

mdux::core::Result<std::string_view, NavigationError>
Navigator::follow(const PressAction& press, bool frame, std::uint64_t nowMs, bool reducedMotion) noexcept {
    if (current_.empty()) {
        return mdux::core::err(NavigationError::BadProduct);
    }
    if (!press.navigation.declared()) {
        return mdux::core::err(NavigationError::NotNavigation);
    }
    if (view(nowMs, reducedMotion).running) {
        return mdux::core::err(NavigationError::Running);
    }
    const std::string_view from = frame ? product_->frame : current_;
    const auto             edge = std::ranges::find_if(product_->edges, [&](const NavigationEdge& candidate) {
        return candidate.from == from && candidate.nodeId == press.nodeId && candidate.action == press.navigation.action
               && candidate.target == press.navigation.target;
    });
    if (from.empty() || edge == product_->edges.end()) {
        return mdux::core::err(NavigationError::UnknownEdge);
    }

    const std::size_t count = product_->screens.size();
    const std::size_t here  = product_->indexOf(current_);
    std::string_view  next{};
    switch (edge->action) {
        case NavigationAction::Show:     next = edge->target; break;
        case NavigationAction::Next:     next = product_->screens[(here + 1) % count]; break;
        case NavigationAction::Previous: next = product_->screens[(here + count - 1) % count]; break;
        case NavigationAction::Back:
            if (depth_ == 0) {
                return mdux::core::err(NavigationError::NothingBehind);
            }
            next = history_[--depth_];
            break;
        case NavigationAction::Unspecified: return mdux::core::err(NavigationError::UnknownEdge);
    }
    if (next == current_) {
        return current_;
    }
    if (edge->action != NavigationAction::Back) {
        if (depth_ == maxNavigationHistory) {
            std::ranges::shift_left(std::span{history_}, 1);
            --depth_;
        }
        history_[depth_++] = current_;
    }
    left_    = current_;
    current_ = next;
    fade_    = ScreenFade{.transition = edge->transition, .startMs = nowMs};
    return current_;
}

NavigationView Navigator::view(std::uint64_t nowMs, bool reducedMotion) const noexcept {
    if (fade_.has_value()) {
        const TransitionFrame frame = transitionFrame(fade_->transition, fade_->startMs, nowMs, reducedMotion);
        if (frame.running) {
            return {.screen = frame.outgoing ? left_ : current_, .opacity = frame.opacity, .running = true};
        }
    }
    return {.screen = current_};
}

}  // namespace mdux::medui
