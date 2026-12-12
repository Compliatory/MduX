// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.medui.focus
// Role: The focus-order rules and the compile-time spatial neighbour table, per direction variant.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-060 Focus order and non-pointer activation
// LLM: The device does no geometry: whatever a directional key does is decided here, so a change to the cost
//      function re-bakes every screen with a `focus_order` and changes which control an operator reaches.

module;

module mdux.tools.medui.focus;

import std;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;

namespace mdux::tools::medui {

namespace {

namespace ms = mdux::medui;

[[nodiscard]] std::size_t nodeIndex(const ms::ScreenPackage& package, std::string_view id) noexcept {
    std::size_t index = 0;
    while (index < package.nodes.size() && package.nodes[index].id != id) {
        ++index;
    }
    return index;
}

[[nodiscard]] bool anyStopReachable(const ms::ScreenPackage& package, std::size_t index) noexcept {
    for (std::size_t part = 0; part < ms::focusStopCount(package.nodes[index]); ++part) {
        if (ms::focusStopReachable(package, index, part)) {
            return true;
        }
    }
    return false;
}

/// The stops of one arrangement, each with where a direction goes. Left and right stay on the row: only a
/// stop whose rows overlap this one's. Up and down take the nearest stop that way, a sideways gap weighed
/// twice. Ties go to the nearer centre, then to the earlier stop in the order.
/// One set of entries per page a `Tabs` or `Pager` can show, plus view 0 for none shown (#532); a screen
/// without either has view 0 alone. A direction never leaves its view, and `towards` indexes the whole table.
void measureView(const ms::ScreenPackage&           package,
                 std::span<const ms::FocusStop>     order,
                 std::uint8_t                       view,
                 std::vector<ms::FocusNeighbours>&  table) {
    const std::size_t         first = table.size();
    std::vector<ms::NodeRect> places;
    for (const ms::FocusStop& stop : order) {
        const std::size_t index = nodeIndex(package, stop.nodeId);
        if (index == package.nodes.size()) {
            continue;
        }
        const ms::PageRef page = package.nodes[index].page;
        // View 1 of a drawer's screen is it open: its own stops and the critical ones.
        const bool underDrawer = view != 0 && !page.inDrawer() && !ms::isCriticalControl(package.nodes[index].payload)
                                 && std::ranges::any_of(package.nodes, [](const ms::CompiledNode& node) { return node.page.inDrawer(); });
        if (underDrawer || (page.owner != 0 && (page.inDrawer() ? view != 1U : page.child + 1U != view))) {
            continue;
        }
        for (std::size_t part = 0; part < ms::focusStopCount(package.nodes[index]); ++part) {
            if (const auto area = ms::focusStopArea(package.nodes[index], part); area.has_value()) {
                table.push_back({.nodeId = stop.nodeId, .part = static_cast<std::uint8_t>(part), .view = view});
                places.push_back(*area);
            }
        }
    }
    // Twice the centre, so halves need no fraction.
    const auto centreX = [](const ms::NodeRect& r) { return 2 * static_cast<std::int64_t>(r.x) + r.width; };
    const auto centreY = [](const ms::NodeRect& r) { return 2 * static_cast<std::int64_t>(r.y) + r.height; };
    for (std::size_t from = 0; from < places.size(); ++from) {
        const ms::NodeRect& a = places[from];
        for (const std::size_t towards : {ms::towardsUp, ms::towardsDown, ms::towardsLeft, ms::towardsRight}) {
            const bool vertical = towards == ms::towardsUp || towards == ms::towardsDown;
            auto       best     = std::pair{std::numeric_limits<std::int64_t>::max(), std::numeric_limits<std::int64_t>::max()};
            for (std::size_t to = 0; to < places.size(); ++to) {
                const ms::NodeRect& b     = places[to];
                const std::int64_t  dx    = centreX(b) - centreX(a);
                const std::int64_t  dy    = centreY(b) - centreY(a);
                const std::int64_t  along = towards == ms::towardsUp ? -dy : towards == ms::towardsDown ? dy : towards == ms::towardsLeft ? -dx : dx;
                const std::int64_t  gap   = vertical ? std::max<std::int64_t>({0, std::int64_t{b.x} - a.x - a.width, std::int64_t{a.x} - b.x - b.width})
                                                     : std::max<std::int64_t>({0, std::int64_t{b.y} - a.y - a.height, std::int64_t{a.y} - b.y - b.height});
                if (to == from || along <= 0 || (!vertical && (b.y >= a.y + a.height || a.y >= b.y + b.height))) {
                    continue;
                }
                const auto cost = std::pair{along + 4 * gap, vertical ? std::abs(dx) : std::abs(dy)};
                if (cost < best) {
                    best                         = cost;
                    table[first + from].towards[towards] = static_cast<std::uint16_t>(first + to);
                }
            }
        }
    }
}

[[nodiscard]] std::vector<ms::FocusNeighbours> measure(const ms::ScreenPackage& package, std::span<const ms::FocusStop> order) {
    std::size_t pages = 0;
    for (const ms::CompiledNode& node : package.nodes) {
        if (const auto* paged = std::get_if<ms::PagedSpec>(&node.payload)) {
            pages = ms::pageCount(*paged);
        } else if (std::holds_alternative<ms::DrawerSpec>(node.payload)) {
            pages = 1;
        }
    }
    std::vector<ms::FocusNeighbours> table;
    for (std::size_t view = 0; view <= pages; ++view) {
        measureView(package, order, static_cast<std::uint8_t>(view), table);
    }
    return table;
}

}  // namespace

FocusPlan planFocus(const ast::Screen& screen, const ms::ScreenPackage& package, std::string_view source,
                    std::vector<cli::Diagnostic>& diagnostics) {
    FocusPlan         plan;
    const std::size_t before = diagnostics.size();
    const auto        refuse = [&](Code code, const ast::Position& at, std::string message, std::string hint = {}) {
        diagnostics.push_back(diagnose(code, std::string{source}, at.line, at.column, std::move(message), std::move(hint)));
    };
    const auto member = [&screen](std::string_view name) -> const ast::Field* {
        const auto found = std::ranges::find(screen.focus, name, &ast::Field::name);
        return found == screen.focus.end() ? nullptr : &*found;
    };

    // A screen that declares keyboard operation may hold no control only a pointer can work (#540, ADR-075): a
    // `SlideToConfirm` there is an action an operator without a pointer cannot take.
    if (member("focus_order") != nullptr || member("initial_focus") != nullptr) {
        for (const ms::CompiledNode& node : package.nodes) {
            const auto* confirm = std::get_if<ms::ConfirmSpec>(&node.payload);
            const auto  written = std::ranges::find(screen.focus, "focus_order", &ast::Field::name);
            const auto* at      = written != screen.focus.end() ? &*written : member("initial_focus");
            if (confirm != nullptr && confirm->mode == ms::ConfirmMode::SlideToConfirm) {
                refuse(Code::SlideWithoutKeyboardPath,
                       at->namePosition,
                       std::format("'{}' is a SlideToConfirm and this screen declares keyboard operation", node.id));
            }
            if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node.payload); lock != nullptr && lock->unlock == ms::UnlockGesture::SlideToUnlock) {
                refuse(Code::UnlockWithoutKeyboardPath,
                       at->namePosition,
                       std::format("'{}' unlocks by a slide and this screen declares keyboard operation", node.id));
            }
        }
    }

    // The listed names, each with the group it was written in.
    struct Listed {
        const ast::Value* value{nullptr};
        std::uint8_t      group{0};
    };
    std::vector<Listed> listed;
    if (const ast::Field* field = member("focus_order"); field != nullptr && field->value != nullptr) {
        const ast::Value& value  = *field->value;
        const bool        groups = value.kind == ast::ValueKind::List && !value.list.empty() && value.list.front()->kind == ast::ValueKind::List;
        bool              shaped = value.kind == ast::ValueKind::List && !value.list.empty() && (!groups || value.list.size() <= 255);
        for (std::size_t outer = 0; shaped && outer < value.list.size(); ++outer) {
            const ast::Value& entry = *value.list[outer];
            if (!groups) {
                shaped = entry.kind == ast::ValueKind::Identifier;
                listed.push_back({.value = &entry});
                continue;
            }
            shaped = entry.kind == ast::ValueKind::List && !entry.list.empty()
                     && std::ranges::all_of(entry.list, [](const auto& name) { return name->kind == ast::ValueKind::Identifier; });
            for (std::size_t inner = 0; shaped && inner < entry.list.size(); ++inner) {
                listed.push_back({.value = entry.list[inner].get(), .group = static_cast<std::uint8_t>(outer)});
            }
        }
        if (!shaped) {
            refuse(Code::FocusOrderMalformed, value.position, "'focus_order' is a list of node ids, or a list of non-empty groups of node ids");
            return {};
        }

        std::vector<std::string_view> seen;
        for (const Listed& name : listed) {
            const std::string&  id    = name.value->text;
            const std::size_t   index = nodeIndex(package, id);
            if (index == package.nodes.size() || ms::focusStopCount(package.nodes[index]) == 0) {
                refuse(Code::FocusOrderNotFocusable, name.value->position, std::format("'focus_order' names '{}', which is no control the keyboard operates", id));
                continue;
            }
            if (std::ranges::find(seen, id) != seen.end()) {
                refuse(Code::FocusOrderDuplicate, name.value->position, std::format("'focus_order' names '{}' twice", id));
                continue;
            }
            seen.push_back(id);
            plan.order.push_back({.nodeId = package.nodes[index].id, .group = name.group});
        }

        const auto         other    = package.variant(ms::LayoutDirection::RightToLeft);
        for (std::size_t index = 0; index < package.nodes.size(); ++index) {
            const ms::CompiledNode& node = package.nodes[index];
            if (ms::focusStopCount(node) == 0) {
                continue;
            }
            // Reachable in either arrangement the host may select: that one must be able to traverse to it.
            const bool reachable = anyStopReachable(package, index) || (other.has_value() && anyStopReachable(*other, index));
            const auto named     = std::ranges::find_if(listed, [&](const Listed& name) { return name.value->text == node.id; });
            if (named == listed.end()) {
                if (reachable) {
                    refuse(Code::FocusOrderIncomplete, field->namePosition, std::format("'focus_order' misses '{}', which the keyboard can reach", node.id));
                }
            } else if (!reachable) {
                refuse(Code::FocusOrderUnreachable, named->value->position,
                       std::format("'{}' is listed and no pointer reaches it: it is covered or off the surface", node.id));
            }
        }
    }

    if (const ast::Field* field = member("initial_focus"); field != nullptr && field->value != nullptr) {
        const ast::Value& value = *field->value;
        const std::size_t index = value.kind == ast::ValueKind::Identifier ? nodeIndex(package, value.text) : package.nodes.size();
        if (index == package.nodes.size() || !anyStopReachable(package, index)) {
            refuse(Code::InitialFocusInvalid, value.position, "'initial_focus' names a control of this screen that the keyboard can reach");
        } else {
            plan.initial = package.nodes[index].id;
        }
    }

    if (diagnostics.size() != before) {
        return {};
    }
    // A screen declaring no order is traversed in compiled node order (ADR-060 decision 2), and its directions
    // are measured over that order.
    std::vector<ms::FocusStop> stops = plan.order;
    if (stops.empty()) {
        const auto mirrored = package.variant(ms::LayoutDirection::RightToLeft);
        for (std::size_t index = 0; index < package.nodes.size(); ++index) {
            if (ms::focusStopCount(package.nodes[index]) != 0
                && (anyStopReachable(package, index) || (mirrored.has_value() && anyStopReachable(*mirrored, index)))) {
                stops.push_back({.nodeId = package.nodes[index].id, .group = 0});
            }
        }
    }
    if (!stops.empty()) {
        plan.neighbours = measure(package, stops);
        if (const auto other = package.variant(ms::LayoutDirection::RightToLeft); other.has_value()) {
            plan.mirroredNeighbours = measure(*other, stops);
        }
    }
    return plan;
}

}  // namespace mdux::tools::medui
