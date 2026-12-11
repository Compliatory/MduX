// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.medui.touch
// Role: Implementation of the touch target check.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: The rectangles come from the geometry functions `resolvePress()` itself uses, never from a drawn face.
//      A new actionable payload belongs in `targetsOfNode()`.

module;

module mdux.tools.medui.touch;

import std;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;
import mdux.tools.medui.diagnostics;

namespace mdux::tools::medui {

namespace {

namespace ms = mdux::medui;

void targetsOfNode(const ms::NodePayload& payload, ms::NodeRect bounds, std::size_t node, std::vector<TouchTarget>& out) {
    const auto add = [&out, node](std::size_t part, ms::NodeRect area, bool popup = false, std::uint32_t keys = 0) {
        const auto same = [&](const TouchTarget& held) {
            return held.node == node && held.area == area && held.popup == popup && held.keys == keys;
        };
        if (std::ranges::none_of(out, same)) {
            out.push_back(TouchTarget{.node = node, .part = static_cast<std::uint32_t>(part), .area = area, .popup = popup, .keys = keys});
        }
    };

    if (std::holds_alternative<ms::ButtonSpec>(payload) || std::holds_alternative<ms::CriticalButtonSpec>(payload)
        || std::holds_alternative<ms::IconButtonSpec>(payload) || std::holds_alternative<ms::TextInputSpec>(payload)) {
        add(0, bounds);
        return;
    }
    // A quantity input (#541): the value, which takes the focus, and the two answers of its read-back.
    if (std::holds_alternative<ms::QuantitySpec>(payload)) {
        for (std::uint32_t part = 0; part < 3; ++part) {
            add(part, ms::controlPart(payload, bounds, part));
        }
        return;
    }
    // A limit editor (#542): the two tracks, which a pointer drags along, and the two answers of an edit.
    if (std::holds_alternative<ms::LimitSpec>(payload)) {
        for (std::uint32_t part = 0; part < ms::limitParts; ++part) {
            add(part, ms::controlPressArea(payload, bounds, part));
        }
        return;
    }
    // A screen lock (#548): where its gesture starts, the thumb alone for a slide.
    if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&payload)) {
        add(0, lock->unlock == ms::UnlockGesture::SlideToUnlock ? ms::lockThumb(bounds, 0) : ms::lockControlArea(bounds));
        return;
    }
    // A confirmed action (#540): the whole face, or the thumb alone for a slide, which is what a drag must start on.
    if (std::holds_alternative<ms::ConfirmSpec>(payload)) {
        add(0, ms::controlPressArea(payload, bounds, 0));
        return;
    }
    if (const auto* selection = std::get_if<ms::SelectionSpec>(&payload)) {
        const bool        dropdown = selection->kind == ms::SelectionKind::Dropdown;
        const std::size_t rows     = std::max<std::size_t>(selection->visibleRows, 1);
        if (dropdown) {
            add(ms::selectionFacePart(*selection), bounds);
        }
        // Every page, so that a short last page and both paging buttons are seen.
        for (std::size_t first = 0; first < std::max<std::size_t>(selection->keys.size(), 1); first += rows) {
            const ms::SelectionSlot view{.first = static_cast<std::uint32_t>(first), .open = dropdown};
            for (std::uint32_t part = 0; part < ms::selectionFacePart(*selection); ++part) {
                if (const auto area = ms::selectionPartArea(*selection, bounds, view, part)) {
                    add(part, *area, dropdown);
                }
            }
        }
        return;
    }
    // Every key of every approved locale (#488): each locale's rows divide the node differently.
    if (const auto* keyboard = std::get_if<ms::KeyboardSpec>(&payload)) {
        for (std::uint32_t set = 0; set < keyboard->locales.size(); ++set) {
            const ms::KeyboardLocale& locale = keyboard->locales[set];
            for (std::size_t key = 0; key < locale.keys.size(); ++key) {
                add(key, ms::keyboardCell(locale, bounds, key), false, set);
            }
        }
        return;
    }
    const bool choice = std::holds_alternative<ms::ChoiceSpec>(payload);
    const bool range  = std::holds_alternative<ms::RangeSpec>(payload);
    const bool group  = std::holds_alternative<ms::ButtonGroupSpec>(payload) || std::holds_alternative<ms::DialogSpec>(payload);
    const auto* table = std::get_if<ms::TableSpec>(&payload);
    // A date control's buttons and day cells (#489). A picker's columns have the same rectangles in every locale.
    const bool date = std::holds_alternative<ms::DateTimeSpec>(payload);
    // The tabs of a `Tabs` and the two buttons of a `Pager` (#532).
    const bool paged = std::holds_alternative<ms::PagedSpec>(payload);
    // A menu's rows and its two paging buttons (#534).
    const bool menu = std::holds_alternative<ms::MenuSpec>(payload);
    // A selector's regions are its targets, at the size they are drawn (#549).
    const bool selector = std::holds_alternative<ms::RegionSelectorSpec>(payload);
    if (choice || range || group || date || paged || menu || selector || (table != nullptr && ms::tablePaged(*table))) {
        for (std::size_t part = 0; part < ms::controlParts(payload); ++part) {
            add(part, ms::controlPressArea(payload, bounds, part));
        }
    }
}

/// Pixels between two rectangles along one axis; negative where their extents on it overlap.
[[nodiscard]] std::int64_t gapAlong(std::int64_t aFrom, std::int64_t aSize, std::int64_t bFrom, std::int64_t bSize) noexcept {
    return std::max(bFrom - (aFrom + aSize), aFrom - (bFrom + bSize));
}

[[nodiscard]] std::string millimetres(std::int64_t micrometres) {
    return std::format("{}.{:02} mm", micrometres / 1000, (micrometres % 1000) / 10);
}

}  // namespace

std::optional<TouchProfile> touchProfileFromName(std::string_view name) noexcept {
    if (name == "standard") {
        return TouchProfile::Standard;
    }
    if (name == "gloved") {
        return TouchProfile::Gloved;
    }
    return std::nullopt;
}

std::string_view touchProfileName(TouchProfile profile) noexcept {
    return profile == TouchProfile::Gloved ? "gloved" : "standard";
}

TouchMinima touchMinima(TouchProfile profile) noexcept {
    if (profile == TouchProfile::Gloved) {
        return TouchMinima{.sizeMicrometres = 15000, .spacingMicrometres = 3000, .criticalSizeMicrometres = 18000, .criticalSpacingMicrometres = 5000};
    }
    return TouchMinima{.sizeMicrometres = 9000, .spacingMicrometres = 1000, .criticalSizeMicrometres = 10000, .criticalSpacingMicrometres = 2000};
}

std::vector<TouchTarget> touchTargets(const ms::ScreenPackage& screen) {
    std::vector<TouchTarget> targets;
    for (std::size_t node = 0; node < screen.nodes.size(); ++node) {
        const ms::NodePayload payload = screen.nodes[node].payload;
        targetsOfNode(payload, screen.nodes[node].bounds, node, targets);
    }
    return targets;
}

std::vector<mdux::tools::cli::Diagnostic> checkTouchTargets(const ms::ScreenPackage&     screen,
                                                            std::span<const std::string> critical,
                                                            std::uint32_t                pixelPitchMicrometres,
                                                            TouchProfile                 profile,
                                                            std::string_view             file) {
    const TouchMinima              minima  = touchMinima(profile);
    const std::vector<TouchTarget> targets = touchTargets(screen);
    const std::int64_t             pitch   = pixelPitchMicrometres;

    const auto isCritical = [&](std::size_t node) {
        return ms::isCriticalControl(screen.nodes[node].payload)
               || std::ranges::find(critical, screen.nodes[node].id) != critical.end();
    };
    const auto named = [&](const TouchTarget& target) {
        const ms::NodePayload payload = screen.nodes[target.node].payload;
        std::string           name    = std::format("'{}'", screen.nodes[target.node].id);
        if (ms::controlParts(payload) > 1 || std::holds_alternative<ms::KeyboardSpec>(payload)) {
            name += std::format(" part {}", target.part);
        }
        return target.popup ? name + " (open list)" : name;
    };

    std::vector<mdux::tools::cli::Diagnostic> found;
    // One report per node pair and cause: a list of twelve rows has one fault, not eleven.
    std::set<std::tuple<std::size_t, std::size_t, int>> reported;
    const auto refuse = [&](std::size_t a, std::size_t b, int cause, std::string message) {
        if (reported.emplace(a, b, cause).second) {
            found.push_back(diagnose(Code::TouchTargetBelowMinimum, std::string{file}, 0, 0, std::move(message)));
        }
    };

    // A drawer takes the input of what lies beneath it, except a critical control's, which keeps its spacing.
    const auto together = [&screen](std::size_t one, std::size_t other) {
        const auto isStop = [&screen](std::size_t node) { return ms::isCriticalControl(screen.nodes[node].payload); };
        return ms::shownTogether(screen.nodes[one], screen.nodes[other]) || isStop(one) || isStop(other);
    };
    for (const TouchTarget& target : targets) {
        const std::int64_t least  = isCritical(target.node) ? minima.criticalSizeMicrometres : minima.sizeMicrometres;
        const std::int64_t width  = target.area.width * pitch;
        const std::int64_t height = target.area.height * pitch;
        if (width < least || height < least) {
            refuse(target.node,
                   target.node,
                   0,
                   std::format("{} is {} by {} at a pixel pitch of {} um, below the {} {} minimum of {}",
                               named(target),
                               millimetres(width),
                               millimetres(height),
                               pitch,
                               touchProfileName(profile),
                               isCritical(target.node) ? "safety-critical size" : "size",
                               millimetres(least)));
        }
        // An open list lies over other nodes by design; MDUX-X010 keeps it off every verified one.
        if (target.popup) {
            continue;
        }
        for (std::size_t later = target.node + 1; later < screen.nodes.size(); ++later) {
            if (together(target.node, later) && ms::sharesPixel(target.area, screen.nodes[later].bounds)) {
                refuse(target.node,
                       later,
                       1,
                       std::format("{} is partly under '{}', so what can be pressed is smaller than its target", named(target), screen.nodes[later].id));
            }
        }
    }

    for (std::size_t i = 0; i < targets.size(); ++i) {
        for (std::size_t j = i + 1; j < targets.size(); ++j) {
            const TouchTarget& a    = targets[i];
            const TouchTarget& b    = targets[j];
            const bool         same = a.node == b.node;
            // Two locales' keys of one keyboard are never shown together.
            if (same && a.keys != b.keys) {
                continue;
            }
            // Nor are two pages of one Tabs or Pager (#532), or a drawer and what lies beneath it (#534).
            if (!together(a.node, b.node)) {
                continue;
            }
            // While a list is open only it and a CriticalButton are pressed: not another list, which
            // cannot be open at the same time, and not any other control, a press on which cancels.
            const auto pressedBesideAList = [&](const TouchTarget& other) {
                return !other.popup && ms::isCriticalControl(screen.nodes[other.node].payload);
            };
            if (!same && ((a.popup && !pressedBesideAList(b)) || (b.popup && !pressedBesideAList(a)))) {
                continue;
            }
            const std::int64_t across = gapAlong(a.area.x, a.area.width, b.area.x, b.area.width);
            const std::int64_t down   = gapAlong(a.area.y, a.area.height, b.area.y, b.area.height);
            if (across < 0 && down < 0) {
                // Overlapping: two views of one control, or the occlusion reported above.
                continue;
            }
            const bool         strict  = isCritical(a.node) || isCritical(b.node);
            const std::int64_t spacing = strict ? minima.criticalSpacingMicrometres : minima.spacingMicrometres;
            const std::int64_t gap     = std::max(across, down) * pitch;
            if (gap >= spacing) {
                continue;
            }
            if (same) {
                // Twice the distance between centres, so that an odd pixel is not rounded away.
                const std::int64_t centresAcross = std::abs((2 * a.area.x + a.area.width) - (2 * b.area.x + b.area.width)) * pitch;
                const std::int64_t centresDown   = std::abs((2 * a.area.y + a.area.height) - (2 * b.area.y + b.area.height)) * pitch;
                const std::int64_t size          = strict ? minima.criticalSizeMicrometres : minima.sizeMicrometres;
                const std::int64_t needed        = size + spacing;
                const std::int64_t centres       = across >= 0 ? centresAcross : centresDown;
                if (centres < 2 * needed) {
                    refuse(a.node,
                           b.node,
                           2,
                           std::format("{} and part {} have centres {} apart at a pixel pitch of {} um, below the {} minimum pitch of {}",
                                       named(a),
                                       b.part,
                                       millimetres(centres / 2),
                                       pitch,
                                       touchProfileName(profile),
                                       millimetres(needed)));
                }
                continue;
            }
            refuse(a.node,
                   b.node,
                   2,
                   std::format("{} and {} are {} apart at a pixel pitch of {} um, below the {} {} minimum of {}",
                               named(a),
                               named(b),
                               millimetres(gap),
                               pitch,
                               touchProfileName(profile),
                               strict ? "safety-critical spacing" : "spacing",
                               millimetres(spacing)));
        }
    }
    return found;
}

}  // namespace mdux::tools::medui
