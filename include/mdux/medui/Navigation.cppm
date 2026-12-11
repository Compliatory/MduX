// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — mdux.medui.navigation
// Role: A product's compiled navigation graph and the state that walks it: which screen is shown, the way back, and the
//       screen change in progress (#529).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-058 Deterministic animation
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read ADR-059 first, then ADR-071 for a `Menu`'s edges. A press only moves where a compiled edge allows it: `follow()` matches the press against
//      `ProductPackage::edges`, never against the screen's name alone, and refuses while a screen change runs.

export module mdux.medui.navigation;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
export import mdux.medui.schema;
import mdux.medui.screen;

export namespace mdux::medui {

/// The most screens the way back remembers. The oldest is forgotten past it.
inline constexpr std::size_t maxNavigationHistory = 16;

/// One compiled edge: the control `nodeId` of screen `from` (the frame, for a control every screen shows) leads where.
struct NavigationEdge {
    std::string_view from{};
    std::string_view nodeId{};
    NavigationAction action{NavigationAction::Unspecified};
    std::string_view target{};  ///< `Show` only
    std::string_view requirement{};
    TransitionSpec   transition{};
    /// A `Menu`'s item (#534), or the `Back` of a layer one opened: navigation that need not be traced.
    bool             traceOptional{false};

    [[nodiscard]] constexpr bool operator==(const NavigationEdge&) const noexcept = default;
};

/// A modal layer: a compiled screen drawn over another, opaque over its extent (ADR-059). The extent is the
/// box of the layer's nodes plus `layerMargin`, per arrangement.
struct ModalLayer {
    std::string_view screen{};
    NodeRect         extent{};
    NodeRect         mirroredExtent{};  ///< in the right-to-left arrangement

    [[nodiscard]] constexpr bool operator==(const ModalLayer&) const noexcept = default;
};

/// The ground a layer keeps around its nodes, in surface pixels.
inline constexpr std::int32_t layerMargin = 8;

/// Screens that are the pages of one pager: the host asks for a page by index (ADR-059). Each page is a screen,
/// measured, budgeted and verified as one.
struct Pager {
    std::string_view                  id{};
    std::span<const std::string_view> pages{};
    TransitionSpec                    transition{};
};

/// Which part of what is shown a coordinate belongs to.
enum class PressRegion : std::uint8_t {
    Screens,       ///< no layer is open: the screen and the frame
    Layer,         ///< inside the open layer's extent: the layer, and nothing beneath
    BeneathLayer,  ///< outside it: only what `reachesBeneathLayer()` admits
};

/// Under a modal layer a press resolves only inside it, with the one exception carried over from ADR-043: a
/// critical control (a `CriticalButton` or a `ConfirmAction`), which no layer may cover (`layerMayCover()`).
[[nodiscard]] constexpr bool reachesBeneathLayer(const PressAction& press) noexcept {
    return press.event.has_value() || press.confirm.has_value();
}

/// The draw budget of a layer's list: its screen's budget and the two rectangles of the ground recorded before it
/// (`recordLayerGround()`), which the screen compiler does not count.
[[nodiscard]] constexpr mdux::draw::DrawBudget layerBudget(const mdux::draw::DrawBudget& screen) noexcept {
    return {.maxVertices = screen.maxVertices + 8U, .maxIndices = screen.maxIndices + 12U, .maxCommands = screen.maxCommands + 2U};
}

/// Draws the opaque ground of a layer and its one-pixel edge, before the layer's own screen is recorded.
[[nodiscard]] bool recordLayerGround(mdux::draw::DrawList& list, const NodeRect& extent, mdux::core::ColorRgba8 ground, mdux::core::ColorRgba8 edge) noexcept;

/// A compiled product: a closed set of screens, in the order `Next` and `Previous` follow, and every way between them.
struct ProductPackage {
    std::string_view                  id{};
    std::string_view                  start{};
    std::string_view                  frame{};  ///< a screen shown with every other, or empty
    std::span<const std::string_view> screens{};
    std::span<const NavigationEdge>   edges{};
    std::span<const ModalLayer>       layers{};  ///< screens only ever drawn over another
    std::span<const Pager>            pagers{};
    /// The role every screen of this product that is a role variant was compiled for (#550, ADR-085); empty for a
    /// product no role gates. The product's id ends in `-<role>`: one product per role, so the graph of one role never
    /// holds a way only another role's control declares.
    std::string_view role{};

    /// The layer compiled from `screen`, or null.
    [[nodiscard]] constexpr const ModalLayer* layer(std::string_view screen) const noexcept {
        for (const ModalLayer& candidate : layers) {
            if (candidate.screen == screen) {
                return &candidate;
            }
        }
        return nullptr;
    }

    /// Whether `screen` is one of the layers. By value, not `layer(screen) != nullptr`: under `-fsanitize=undefined`
    /// GCC does not treat that comparison as a constant expression, and `consistent()` is evaluated at compile time.
    [[nodiscard]] constexpr bool isLayer(std::string_view screen) const noexcept {
        for (const ModalLayer& candidate : layers) {
            if (candidate.screen == screen) {
                return true;
            }
        }
        return false;
    }

    /// The position of `screen` in the declared order, or the number of screens.
    [[nodiscard]] constexpr std::size_t indexOf(std::string_view screen) const noexcept {
        std::size_t index = 0;
        while (index < screens.size() && screens[index] != screen) {
            ++index;
        }
        return index;
    }

    /// Every screen is named once, the start is one of them, and every edge leaves and reaches a known screen.
    [[nodiscard]] constexpr bool consistent() const noexcept {
        if (screens.empty() || indexOf(start) == screens.size()) {
            return false;
        }
        if (!role.empty() && (!isRoleName(role) || id.size() <= role.size() + 1 || !id.ends_with(role) || id[id.size() - role.size() - 1] != '-')) {
            return false;
        }
        for (std::size_t index = 0; index < screens.size(); ++index) {
            if (screens[index].empty() || indexOf(screens[index]) != index || screens[index] == frame) {
                return false;
            }
        }
        for (const ModalLayer& modal : layers) {
            if (modal.screen.empty() || indexOf(modal.screen) < screens.size() || modal.screen == frame || modal.extent.width <= 0 || modal.extent.height <= 0) {
                return false;
            }
        }
        for (std::size_t index = 0; index < pagers.size(); ++index) {
            const Pager& pager = pagers[index];
            if (pager.id.empty() || pager.pages.size() < 2 || !transitionConsistent(pager.transition)) {
                return false;
            }
            // A screen is a page of one pager at most, once.
            for (std::size_t page = 0; page < pager.pages.size(); ++page) {
                std::size_t uses = 0;
                for (const Pager& other : pagers) {
                    uses += static_cast<std::size_t>(std::ranges::count(other.pages, pager.pages[page]));
                }
                if (indexOf(pager.pages[page]) == screens.size() || uses != 1) {
                    return false;
                }
            }
        }
        return std::ranges::all_of(edges, [this](const NavigationEdge& edge) {
            const bool fromLayer = isLayer(edge.from);
            // A layer is closed or left; it opens no other layer and does not step through the screen order.
            const bool actionFits = !fromLayer || edge.action == NavigationAction::Back
                                    || (edge.action == NavigationAction::Show && !isLayer(edge.target));
            return (fromLayer || indexOf(edge.from) < screens.size() || (!frame.empty() && edge.from == frame)) && !edge.nodeId.empty()
                   && (!edge.requirement.empty() || edge.traceOptional) && edge.action != NavigationAction::Unspecified && actionFits
                   && (edge.action == NavigationAction::Show ? (indexOf(edge.target) < screens.size() || isLayer(edge.target))
                                                             : edge.target.empty())
                   && transitionConsistent(edge.transition);
        });
    }
};

enum class NavigationError : std::uint8_t {
    NotNavigation,    ///< the press declares no navigation
    UnknownEdge,      ///< no compiled edge from this screen answers this press
    NothingBehind,    ///< `Back` with no screen to return to
    Running,          ///< a screen change is still being drawn
    BadProduct,       ///< the product is not consistent
    BeneathLayer,     ///< a modal layer is open: nothing beneath it navigates
    UnknownPager,     ///< no such pager, or the screen shown is not one of its pages
    PageOutOfRange,   ///< a page index outside the pager's count; never clamped
};

[[nodiscard]] std::string_view describe(NavigationError error) noexcept;

/// The member's spelling in a scenario (`expect navigation <member>`).
[[nodiscard]] constexpr std::string_view toWire(NavigationError error) noexcept {
    switch (error) {
        case NavigationError::NotNavigation:  return "not-navigation";
        case NavigationError::UnknownEdge:    return "unknown-edge";
        case NavigationError::NothingBehind:  return "nothing-behind";
        case NavigationError::Running:        return "running";
        case NavigationError::BadProduct:     return "bad-product";
        case NavigationError::BeneathLayer:   return "beneath-layer";
        case NavigationError::UnknownPager:   return "unknown-pager";
        case NavigationError::PageOutOfRange: return "page-out-of-range";
    }
    return {};
}

/// What to draw while a screen changes: the screen, and the opacity of its content over the cleared ground.
struct NavigationView {
    std::string_view screen{};
    std::uint8_t     opacity{255};
    bool             running{false};
    std::string_view layer{};            ///< the modal layer to draw over `screen`, or empty
    std::uint8_t     layerOpacity{255};

    [[nodiscard]] constexpr bool operator==(const NavigationView&) const noexcept = default;
};

class Navigator {
public:
    /// An inconsistent product shows nothing and follows nothing.
    explicit Navigator(const ProductPackage& product) noexcept;

    /// The screen the operator is on, or empty for an inconsistent product.
    [[nodiscard]] std::string_view screen() const noexcept {
        return current_;
    }

    /// The host's own choice of the screen to start on, not an operator's transition: history and any fade are
    /// dropped. A screen the product does not hold is refused.
    [[nodiscard]] mdux::core::ResultVoid<NavigationError> open(std::string_view screen) noexcept;

    /// The modal layer open over the screen, or empty.
    [[nodiscard]] std::string_view layer() const noexcept {
        return layer_;
    }

    /// Which part a coordinate belongs to; `mirrored` is the arrangement drawn.
    [[nodiscard]] PressRegion region(mdux::core::Px x, mdux::core::Px y, bool mirrored = false) const noexcept;

    /// Shows page `index` of the pager `pager`, one of whose pages is the screen shown. A page is not a step on
    /// the way back. Refused under a modal layer, while a change runs, and for an index outside the count.
    [[nodiscard]] mdux::core::Result<std::string_view, NavigationError>
    showPage(std::string_view pager, std::size_t index, std::uint64_t nowMs, bool reducedMotion = false) noexcept;

    /// Follows `press`, made on the current screen (`frame` false; on the open layer when one is) or on the frame.
    /// Returns the screen now current; `layer()` says whether one is open over it.
    [[nodiscard]] mdux::core::Result<std::string_view, NavigationError>
    follow(const PressAction& press, bool frame, std::uint64_t nowMs, bool reducedMotion = false) noexcept;

    /// What to draw at `nowMs`: the screen left while it fades out, then the screen arrived at.
    [[nodiscard]] NavigationView view(std::uint64_t nowMs, bool reducedMotion) const noexcept;

    /// The change in progress, for `MotionView::screenFade`, so nothing is activatable while it runs.
    [[nodiscard]] std::optional<ScreenFade> fade() const noexcept {
        return fade_;
    }

private:
    const ProductPackage* product_;
    std::string_view      current_{};
    std::string_view      left_{};
    std::string_view      layer_{};
    std::string_view      leftLayer_{};
    std::string_view                                   history_[maxNavigationHistory]{};
    std::size_t                                        depth_{0};
    std::optional<ScreenFade>                          fade_{};
};

/// A press resolved over a product: the control, and whether it belongs to the frame.
struct RoutedPress {
    PressAction press{};
    bool        frame{false};
};

/**
 * @brief What a press at a coordinate reaches over `screen`, the frame and an open layer (#529).
 *
 * Inside an open layer's extent only the layer is resolved. Outside it, a control beneath is reached only when it is a
 * `CriticalButton` (`BeneathLayer` otherwise), and nothing is reached while a change is drawn (`Running`). Nothing
 * under the coordinate is not an error. While `locks` suppresses the screen, the frame or the open layer (#548),
 * nothing is reached at all. A `RegionSelector` is reached only
 * where `image` is the picture the package that holds it approved (#549). `frame` and `layer` may be null; the packages are the arrangement drawn. `reducedMotion` is the host's setting, as given to `view()`.
 */
[[nodiscard]] mdux::core::Result<std::optional<RoutedPress>, NavigationError> resolveProductPress(const Navigator&     navigator,
                                                                                                  const ScreenPackage* frame,
                                                                                                  const ScreenPackage& screen,
                                                                                                  const ScreenPackage* layer,
                                                                                                  mdux::core::Px       x,
                                                                                                  mdux::core::Px       y,
                                                                                                  bool                 mirrored,
                                                                                                  std::uint64_t        nowMs,
                                                                                                  const LockBinding&   locks,
                                                                                                  bool                 reducedMotion = false,
                                                                                                  const PageBinding&   pages         = {},
                                                                                                  const ImageBinding&  image         = {}) noexcept;

}  // namespace mdux::medui
