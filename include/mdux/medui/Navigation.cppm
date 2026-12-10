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
// LLM: Read ADR-059 first. A press only moves where a compiled edge allows it: `follow()` matches the press against
//      `ProductPackage::edges`, never against the screen's name alone, and refuses while a screen change runs.

export module mdux.medui.navigation;

import std;
import mdux.core.result;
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

    [[nodiscard]] constexpr bool operator==(const NavigationEdge&) const noexcept = default;
};

/// A compiled product: a closed set of screens, in the order `Next` and `Previous` follow, and every way between them.
struct ProductPackage {
    std::string_view                  id{};
    std::string_view                  start{};
    std::string_view                  frame{};  ///< a screen shown with every other, or empty
    std::span<const std::string_view> screens{};
    std::span<const NavigationEdge>   edges{};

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
        for (std::size_t index = 0; index < screens.size(); ++index) {
            if (screens[index].empty() || indexOf(screens[index]) != index || screens[index] == frame) {
                return false;
            }
        }
        return std::ranges::all_of(edges, [this](const NavigationEdge& edge) {
            return (indexOf(edge.from) < screens.size() || (!frame.empty() && edge.from == frame)) && !edge.nodeId.empty()
                   && !edge.requirement.empty() && edge.action != NavigationAction::Unspecified
                   && (edge.action == NavigationAction::Show ? indexOf(edge.target) < screens.size() : edge.target.empty())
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
};

[[nodiscard]] std::string_view describe(NavigationError error) noexcept;

/// What to draw while a screen changes: the screen, and the opacity of its content over the cleared ground.
struct NavigationView {
    std::string_view screen{};
    std::uint8_t     opacity{255};
    bool             running{false};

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

    /// Follows `press`, made on the current screen (`frame` false) or on the frame. Returns the screen now current.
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
    std::string_view                                   history_[maxNavigationHistory]{};
    std::size_t                                        depth_{0};
    std::optional<ScreenFade>                          fade_{};
};

}  // namespace mdux::medui
