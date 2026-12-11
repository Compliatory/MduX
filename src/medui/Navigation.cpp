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
import mdux.core.units;
import mdux.draw;
import mdux.medui.screen;

namespace mdux::medui {

std::string_view describe(NavigationError error) noexcept {
    switch (error) {
        case NavigationError::NotNavigation: return "the press navigates nowhere";
        case NavigationError::UnknownEdge:   return "no compiled edge from this screen answers the press";
        case NavigationError::NothingBehind: return "there is no screen to go back to";
        case NavigationError::Running:       return "a screen change is still running";
        case NavigationError::BadProduct:    return "the product is not consistent";
        case NavigationError::BeneathLayer:  return "a modal layer is open and the press is beneath it";
        case NavigationError::UnknownPager:  return "no pager of that name holds the screen shown";
        case NavigationError::PageOutOfRange: return "the page index is outside the pager's pages";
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
    current_   = product_->screens[index];
    depth_     = 0;
    layer_     = {};
    leftLayer_ = {};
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
    if (frame && !layer_.empty()) {
        return mdux::core::err(NavigationError::BeneathLayer);
    }
    const std::string_view from = frame ? product_->frame : !layer_.empty() ? layer_ : current_;
    const auto             edge = std::ranges::find_if(product_->edges, [&](const NavigationEdge& candidate) {
        return candidate.from == from && candidate.nodeId == press.nodeId && candidate.action == press.navigation.action
               && candidate.target == press.navigation.target;
    });
    if (from.empty() || edge == product_->edges.end()) {
        return mdux::core::err(NavigationError::UnknownEdge);
    }

    const std::size_t count = product_->screens.size();
    const std::size_t here  = product_->indexOf(current_);
    const std::string_view openLayer = layer_;
    std::string_view       next{current_};
    std::string_view       nextLayer{};
    bool                   remember = true;
    switch (edge->action) {
        case NavigationAction::Show:
            // A target compiled as a layer opens over the screen; any other replaces it, closing the layer.
            if (product_->layer(edge->target) != nullptr) {
                nextLayer = edge->target;
            } else {
                next = edge->target;
            }
            break;
        case NavigationAction::Next:     next = product_->screens[(here + 1) % count]; break;
        case NavigationAction::Previous: next = product_->screens[(here + count - 1) % count]; break;
        case NavigationAction::Back:
            if (openLayer.empty()) {
                if (depth_ == 0) {
                    return mdux::core::err(NavigationError::NothingBehind);
                }
                next     = history_[--depth_];
                remember = false;
            }
            break;
        case NavigationAction::Unspecified: return mdux::core::err(NavigationError::UnknownEdge);
    }
    if (next == current_ && nextLayer == openLayer) {
        return current_;
    }
    if (next != current_ && remember) {
        if (depth_ == maxNavigationHistory) {
            std::ranges::shift_left(std::span{history_}, 1);
            --depth_;
        }
        history_[depth_++] = current_;
    }
    left_      = current_;
    leftLayer_ = openLayer;
    current_   = next;
    layer_     = nextLayer;
    fade_      = reducedMotion ? std::nullopt : std::optional{ScreenFade{.transition = edge->transition, .startMs = nowMs}};
    return current_;
}

mdux::core::Result<std::string_view, NavigationError>
Navigator::showPage(std::string_view pager, std::size_t index, std::uint64_t nowMs, bool reducedMotion) noexcept {
    if (current_.empty()) {
        return mdux::core::err(NavigationError::BadProduct);
    }
    if (!layer_.empty()) {
        return mdux::core::err(NavigationError::BeneathLayer);
    }
    if (view(nowMs, reducedMotion).running) {
        return mdux::core::err(NavigationError::Running);
    }
    const auto found = std::ranges::find(product_->pagers, pager, &Pager::id);
    if (found == product_->pagers.end() || !std::ranges::contains(found->pages, current_)) {
        return mdux::core::err(NavigationError::UnknownPager);
    }
    if (index >= found->pages.size()) {
        return mdux::core::err(NavigationError::PageOutOfRange);
    }
    if (found->pages[index] != current_) {
        left_      = current_;
        leftLayer_ = {};
        current_   = found->pages[index];
        fade_      = reducedMotion ? std::nullopt : std::optional{ScreenFade{.transition = found->transition, .startMs = nowMs}};
    }
    return current_;
}

NavigationView Navigator::view(std::uint64_t nowMs, bool reducedMotion) const noexcept {
    if (fade_.has_value()) {
        const TransitionFrame frame = transitionFrame(fade_->transition, fade_->startMs, nowMs, reducedMotion);
        if (frame.running) {
            // A screen change fades the screen through the ground. A layer opening or closing leaves the screen
            // as it is and fades only the layer, so what is beneath stays shown (ADR-059).
            if (left_ == current_) {
                const std::string_view moving = layer_.empty() ? leftLayer_ : layer_;
                const bool             shown  = layer_.empty() == frame.outgoing;
                return {.screen = current_, .running = true, .layer = shown ? moving : std::string_view{}, .layerOpacity = frame.opacity};
            }
            if (frame.outgoing) {
                return {.screen = left_, .opacity = frame.opacity, .running = true, .layer = leftLayer_, .layerOpacity = frame.opacity};
            }
            return {.screen = current_, .opacity = frame.opacity, .running = true, .layer = layer_, .layerOpacity = frame.opacity};
        }
    }
    return {.screen = current_, .layer = layer_};
}

PressRegion Navigator::region(mdux::core::Px x, mdux::core::Px y, bool mirrored) const noexcept {
    const ModalLayer* const modal = layer_.empty() ? nullptr : product_->layer(layer_);
    if (modal == nullptr) {
        return PressRegion::Screens;
    }
    const NodeRect& box    = mirrored ? modal->mirroredExtent : modal->extent;
    const bool      inside = x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height;
    return inside ? PressRegion::Layer : PressRegion::BeneathLayer;
}

bool recordLayerGround(mdux::draw::DrawList& list, const NodeRect& extent, mdux::core::ColorRgba8 ground, mdux::core::ColorRgba8 edge) noexcept {
    const auto rect = [](std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) {
        return mdux::core::Rect{.x = mdux::core::Px{x}, .y = mdux::core::Px{y}, .width = mdux::core::Px{width}, .height = mdux::core::Px{height}};
    };
    return list.addSolidRect(rect(extent.x, extent.y, extent.width, extent.height), edge).has_value()
           && list.addSolidRect(rect(extent.x + 1, extent.y + 1, extent.width - 2, extent.height - 2), ground).has_value();
}

mdux::core::Result<std::optional<RoutedPress>, NavigationError> resolveProductPress(const Navigator&     navigator,
                                                                                    const ScreenPackage* frame,
                                                                                    const ScreenPackage& screen,
                                                                                    const ScreenPackage* layer,
                                                                                    mdux::core::Px       x,
                                                                                    mdux::core::Px       y,
                                                                                    bool                 mirrored,
                                                                                    std::uint64_t        nowMs,
                                                                                    const LockBinding&   locks,
                                                                                    bool                 reducedMotion,
                                                                                    const PageBinding&   pages,
                                                                                    const ImageBinding&  image) noexcept {
    const bool layered = !navigator.layer().empty();
    // A lock on the screen, the frame or the layer takes the whole display (#548, ADR-083).
    if (suppressedByLock(screen, locks) || (frame != nullptr && suppressedByLock(*frame, locks))
        || (layered && layer != nullptr && suppressedByLock(*layer, locks))) {
        return std::optional<RoutedPress>{};
    }
    const auto at = [x, y, &pages, &locks, &image](const ScreenPackage& package, bool onFrame) -> std::optional<RoutedPress> {
        // The binding names one screen; the frame and a layer are resolved with no page shown.
        const auto resolved = resolvePress(package, x, y, locks, {}, {}, {}, {}, {}, pages.approvedBy(package) ? pages : PageBinding{}, image);
        if (!resolved.has_value() || !resolved->has_value()) {
            return std::nullopt;
        }
        return RoutedPress{.press = **resolved, .frame = onFrame};
    };
    const bool beneath = layered && navigator.region(x, y, mirrored) == PressRegion::BeneathLayer;
    std::optional<RoutedPress> hit;
    if (layered && !beneath) {
        if (layer != nullptr) {
            hit = at(*layer, false);
        }
    } else {
        hit = at(screen, false);
        // A press that would only close the screen's drawer does not swallow one on the frame's critical control.
        const bool closing = hit.has_value() && hit->press.command == SelectionCommand::Cancel && screen.find(hit->press.nodeId) != nullptr
                             && std::holds_alternative<DrawerSpec>(screen.find(hit->press.nodeId)->payload);
        if ((!hit.has_value() || closing) && frame != nullptr) {
            const std::optional<RoutedPress> framed = at(*frame, true);
            if (!closing || (framed.has_value() && reachesBeneathLayer(framed->press))) {
                hit = framed;
            }
        }
    }
    if (hit.has_value() && navigator.view(nowMs, reducedMotion).running) {
        return mdux::core::err(NavigationError::Running);
    }
    if (hit.has_value() && beneath && !reachesBeneathLayer(hit->press)) {
        return mdux::core::err(NavigationError::BeneathLayer);
    }
    return hit;
}

}  // namespace mdux::medui
