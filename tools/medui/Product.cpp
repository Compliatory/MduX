// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — mdux.tools.medui.product
// Role: Product compilation: the screen set, the graph the screens' controls declare and its refusals (#529).
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read Product.cppm first. `Back` is not an edge to a particular screen: it counts as a way back, never as a
//      way to reach anything.

module mdux.tools.medui.product;

import std;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.navigation;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.package;
import mdux.tools.toml;

namespace mdux::tools::medui {

namespace {

namespace toml     = mdux::tools::toml;
namespace ms       = mdux::medui;
namespace json     = mdux::evidence::json;
namespace evidence = mdux::evidence;

void fail(std::vector<cli::Diagnostic>& diagnostics, Code code, std::string file, std::string message, std::string fixHint = {}) {
    diagnostics.push_back(diagnose(code, std::move(file), 0, 0, std::move(message), std::move(fixHint)));
}

[[nodiscard]] std::optional<std::vector<std::byte>> readBytes(const std::filesystem::path& path, const mdux::tools::InputReader& reader) {
    if (reader) {
        return reader(path);
    }
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    const std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    const auto        bytes = std::as_bytes(std::span{text});
    return std::vector<std::byte>{bytes.begin(), bytes.end()};
}

[[nodiscard]] std::string_view textOf(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

struct Edge {
    std::string        from;
    std::string        nodeId;
    ms::NavigationSpec navigation;
    std::string        target;
    std::string        requirement;
    bool               menu{false};  ///< a `Menu`'s item (#534), or the `Back` answering a layer one opened: need not be traced
};

[[nodiscard]] json::Value text(std::string_view value) {
    return json::Value::string(std::string{value});
}

void put(json::Value& object, std::string key, json::Value value) {
    if (!object.set(std::move(key), std::move(value)).has_value()) {
        throw std::logic_error("canonical JSON refused a product member");
    }
}

[[nodiscard]] json::Value names(const std::vector<std::string>& values) {
    std::vector<json::Value> elements;
    for (const std::string& value : values) {
        elements.push_back(text(value));
    }
    return json::Value::array(std::move(elements));
}

/// A `Menu` of a screen and where its items lead, in item order (#534).
struct Menu {
    std::string              from;
    std::string              nodeId;
    std::vector<std::string> targets{};
};

struct PagerDecl {
    std::string              id;
    std::vector<std::string> screens;
    ms::TransitionSpec       transition{};
};

/// One screen's node as the never-cover rule sees it, in both arrangements.
struct Placed {
    std::string  screen;
    std::string  nodeId;
    ms::NodeRect bounds;
    ms::NodeRect mirrored;
    bool         coverable{false};
    bool         alarm{false};
    bool         drawer{false};
    bool         notice{false};
    bool         banner{false};  ///< a `PatientBanner`, or, among the popups, an open list (#547)
    bool         lock{false};    ///< a `ScreenLock` (#548)
};

/// The screens reachable from `from` over `edges`, `Next` and `Previous` following `ring`. A modal layer is not a
/// screen: opening one and leaving by one of its controls is one step; the pages of a pager reach each other.
[[nodiscard]] std::set<std::string> reach(const std::string&              from,
                                          const std::vector<std::string>& ring,
                                          const std::string&              frame,
                                          const std::vector<Edge>&        edges,
                                          const std::vector<PagerDecl>&   pagers) {
    std::set<std::string>    seen{from};
    std::vector<std::string> pending{from};
    const auto               visit = [&](const std::string& next) {
        if (std::ranges::find(ring, next) != ring.end() && seen.insert(next).second) {
            pending.push_back(next);
        }
    };
    while (!pending.empty()) {
        const std::string screen = std::move(pending.back());
        pending.pop_back();
        const auto here = static_cast<std::size_t>(std::ranges::find(ring, screen) - ring.begin());
        for (const PagerDecl& pager : pagers) {
            if (std::ranges::find(pager.screens, screen) != pager.screens.end()) {
                std::ranges::for_each(pager.screens, visit);
            }
        }
        for (const Edge& edge : edges) {
            if (edge.from != screen && edge.from != frame) {
                continue;
            }
            switch (edge.navigation.action) {
                case ms::NavigationAction::Show:
                    visit(edge.target);
                    for (const Edge& inside : edges) {
                        if (inside.from == edge.target && std::ranges::find(ring, edge.target) == ring.end()
                            && inside.navigation.action == ms::NavigationAction::Show) {
                            visit(inside.target);
                        }
                    }
                    break;
                case ms::NavigationAction::Next:     visit(ring[(here + 1) % ring.size()]); break;
                case ms::NavigationAction::Previous: visit(ring[(here + ring.size() - 1) % ring.size()]); break;
                default:                             break;
            }
        }
    }
    return seen;
}

}  // namespace

bool isProductRecipe(std::string_view text_) {
    try {
        return toml::parse(text_).table("product") != nullptr;
    } catch (const toml::TomlError&) {
        return false;
    }
}

std::optional<ProductOutputs> compileProduct(std::string_view              recipeText,
                                             std::string_view              recipePath,
                                             const std::filesystem::path&  root,
                                             std::vector<cli::Diagnostic>& diagnostics,
                                             const mdux::tools::InputReader& reader) {
    const std::string file{recipePath};
    std::string       id;
    std::string       start;
    std::string       framePath;
    std::string       role;  ///< `[product] role` (#550): the one role this product's variants were compiled for
    std::vector<std::string> paths;
    std::vector<std::string> terminal;
    std::vector<std::string> layerPaths;
    std::vector<std::string> pagerTables;
    std::vector<PagerDecl>   pagers;
    try {
        const toml::Document document = toml::parse(recipeText);
        const toml::Table*   package  = document.table("package");
        const toml::Table*   product  = document.table("product");
        if (package == nullptr || product == nullptr) {
            fail(diagnostics, Code::RecipeMissingMember, file, "a product recipe has a [package] and a [product] table");
            return std::nullopt;
        }
        id    = package->require("id").asString();
        start = product->require("start").asString();
        for (const toml::Value& path : product->require("screens").asArray()) {
            paths.push_back(path.asString());
        }
        for (const toml::Value& name : product->require("terminal").asArray()) {
            terminal.push_back(name.asString());
        }
        if (const toml::Value* frame = product->find("frame"); frame != nullptr) {
            framePath = frame->asString();
        }
        if (const toml::Value* named = product->find("role"); named != nullptr) {
            role = named->asString();
        }
        if (const toml::Value* layers = product->find("layers"); layers != nullptr) {
            for (const toml::Value& path : layers->asArray()) {
                layerPaths.push_back(path.asString());
            }
        }
        if (const toml::Value* named = product->find("pagers"); named != nullptr) {
            for (const toml::Value& name : named->asArray()) {
                pagerTables.push_back(name.asString());
                const toml::Table& table = document.requireTable(name.asString());
                PagerDecl          pager{.id = name.asString(), .screens = {}};
                for (const toml::Value& screen : table.require("screens").asArray()) {
                    pager.screens.push_back(screen.asString());
                }
                if (const toml::Value* kind = table.find("transition"); kind != nullptr) {
                    const std::int64_t length = table.require("durationMs").asInteger();
                    pager.transition          = {.kind       = ms::transitionKindFromWire(kind->asString()).value_or(ms::TransitionKind::Unspecified),
                                                 .durationMs = static_cast<std::uint16_t>(length < 0 || length > ms::maxTransitionMs ? 0 : length),
                                                 .easing     = ms::easingFromWire(table.require("easing").asString()).value_or(ms::Easing::Unspecified)};
                    if (!ms::transitionConsistent(pager.transition) || !pager.transition.declared()) {
                        fail(diagnostics,
                             Code::MotionTimingOutOfRange,
                             file,
                             std::format("the transition of [{}] is not a closed kind, easing and duration", pager.id));
                        return std::nullopt;
                    }
                }
                pagers.push_back(std::move(pager));
            }
        }
    } catch (const toml::TomlError& error) {
        fail(diagnostics, Code::RecipeMissingMember, file, error.what(), "[product] needs 'start', 'screens' and 'terminal'; 'frame' is optional");
        return std::nullopt;
    }

    evidence::BakeReport report;
    report.tool        = std::string{compilerToolName};
    report.toolVersion = MDUX_TOOL_VERSION;
    report.recipe      = {.path = file, .sha256 = evidence::sha256(std::as_bytes(std::span{recipeText}))};

    std::vector<std::string> ring;
    std::vector<Edge>        edges;
    std::string              frame;
    std::vector<json::Value> screenRows;
    std::vector<std::string> layerIds;
    std::vector<Edge>        answers;  ///< one `Back` per dialog (#533): any answer closes the layer
    std::vector<Menu>        menus;
    std::vector<Placed>      placed;
    std::vector<Placed>      popups;  ///< where each `Dropdown` of a screen or the frame opens, in both arrangements
    std::vector<std::pair<std::string, std::string>> bannerShapes;  ///< screen, and its banner's fields and sizes
    std::set<std::string>    critical;  ///< screens, frame and layers holding a CriticalButton or ConfirmAction
    std::set<std::string>    moving;    ///< those with a node that declares a transition
    std::vector<std::array<ms::NodeRect, 2>>    extents;
    std::vector<std::pair<std::int32_t, std::int32_t>> surfaces;
    std::vector<json::Value> layerDigests;
    std::vector<std::pair<std::string, std::string>> variantRoles;  ///< every screen, frame and layer that is a role variant: id, role
    std::set<std::string>                            roleSets;      ///< the closed sets those variants declare
    enum class As : std::uint8_t { Screen, Frame, Layer };
    const auto load = [&](const std::string& path, As as) {
        const auto bytes = readBytes(root / path, reader);
        if (!bytes.has_value()) {
            fail(diagnostics, Code::SourceUnreadable, path, "the screen package could not be read");
            return;
        }
        PackageReadResult read = readPackage(textOf(*bytes), path);
        if (!read.ok()) {
            diagnostics.insert(diagnostics.end(), read.diagnostics.begin(), read.diagnostics.end());
            return;
        }
        const ms::ScreenPackage package = read.document.package();
        const std::string       screen{package.id};
        // A role variant belongs to the product of its role and no other (#550, ADR-085).
        if (!package.role.empty()) {
            variantRoles.emplace_back(screen, std::string{package.role});
            std::string set;
            for (const std::string_view name : package.roles) {
                set += std::string{name} + ",";
            }
            roleSets.insert(set);
        }
        const auto              digest = evidence::sha256(std::span<const std::byte>{*bytes});
        report.inputs.push_back({.path = path, .sha256 = digest});
        surfaces.emplace_back(package.surfaceWidth, package.surfaceHeight);
        if (as == As::Frame) {
            frame = screen;
        } else if (as == As::Layer) {
            if (std::ranges::find(ring, screen) != ring.end() || std::ranges::find(layerIds, screen) != layerIds.end() || screen == frame) {
                fail(diagnostics, Code::NavigationTargetUnknown, file, std::format("the layer '{}' is also a screen, the frame or another layer", screen));
                return;
            }
            layerIds.push_back(screen);
        } else if (std::ranges::find(ring, screen) != ring.end()) {
            fail(diagnostics, Code::NavigationTargetUnknown, file, std::format("the product lists the screen '{}' twice", screen));
            return;
        } else {
            ring.push_back(screen);
        }
        json::Value row = json::Value::emptyObject();
        put(row, "id", text(screen));
        const auto hex = evidence::toHex(digest);
        put(row, "sha256", text(std::string_view{hex.data(), hex.size()}));
        // A layer's extent is the box of its nodes and a margin, per arrangement, kept on its surface.
        const auto box = [&package](std::span<const ms::CompiledNode> nodes) {
            std::int32_t left = package.surfaceWidth, top = package.surfaceHeight, right = 0, bottom = 0;
            for (const ms::CompiledNode& node : nodes) {
                left   = std::min(left, node.bounds.x);
                top    = std::min(top, node.bounds.y);
                right  = std::max(right, node.bounds.x + node.bounds.width);
                bottom = std::max(bottom, node.bounds.y + node.bounds.height);
            }
            left   = std::max(left - ms::layerMargin, 0);
            top    = std::max(top - ms::layerMargin, 0);
            right  = std::min(right + ms::layerMargin, package.surfaceWidth);
            bottom = std::min(bottom + ms::layerMargin, package.surfaceHeight);
            return ms::NodeRect{.x = left, .y = top, .width = right - left, .height = bottom - top};
        };
        const std::span<const ms::CompiledNode> mirroredNodes = package.mirroredNodes.size() == package.nodes.size() ? package.mirroredNodes : package.nodes;
        if (as == As::Layer) {
            extents.push_back({box(package.nodes), box(mirroredNodes)});
            layerDigests.push_back(std::move(row));
        } else {
            screenRows.push_back(std::move(row));
            for (std::size_t index = 0; index < package.nodes.size(); ++index) {
                placed.push_back({.screen    = screen,
                                  .nodeId    = std::string{package.nodes[index].id},
                                  .bounds    = package.nodes[index].bounds,
                                  .mirrored  = mirroredNodes[index].bounds,
                                  .coverable = ms::layerMayCover(package.nodes[index].payload),
                                  .alarm     = std::holds_alternative<ms::AlarmSpec>(package.nodes[index].payload)
                                               || std::holds_alternative<ms::ParameterTileSpec>(package.nodes[index].payload),
                                  .drawer    = std::holds_alternative<ms::DrawerSpec>(package.nodes[index].payload),
                                  .notice    = std::holds_alternative<ms::ToastSpec>(package.nodes[index].payload),
                                  .banner    = std::holds_alternative<ms::PatientBannerSpec>(package.nodes[index].payload),
                                  .lock      = std::holds_alternative<ms::ScreenLockSpec>(package.nodes[index].payload)});
                const auto* dropdown = std::get_if<ms::SelectionSpec>(&package.nodes[index].payload);
                if (dropdown != nullptr && dropdown->kind == ms::SelectionKind::Dropdown) {
                    const auto open = [&](ms::NodeRect bounds) {
                        return ms::dropdownPopup(bounds, dropdown->keys.size(), dropdown->visibleRows, package.surfaceHeight).value_or(ms::NodeRect{});
                    };
                    popups.push_back({.screen   = screen,
                                      .nodeId   = std::string{package.nodes[index].id},
                                      .bounds   = open(package.nodes[index].bounds),
                                      .mirrored = open(mirroredNodes[index].bounds)});
                }
            }
        }
        for (const ms::CompiledNode& node : package.nodes) {
            // A lock is on display for as long as it is locked (ADR-083): on the frame, or on a screen nothing leaves.
            if (std::holds_alternative<ms::ScreenLockSpec>(node.payload) && (as == As::Layer || (as == As::Screen && paths.size() > 1))) {
                fail(diagnostics,
                     Code::ScreenLockMisplaced,
                     file,
                     std::format("the {} '{}' holds the ScreenLock '{}'", as == As::Layer ? "modal layer" : "screen", screen, node.id));
            }
            // Identity is shown one way, by the screen itself or the frame, never by a layer over another (ADR-082).
            if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&node.payload); banner != nullptr) {
                if (as == As::Layer) {
                    fail(diagnostics,
                         Code::PatientBannersDiffer,
                         file,
                         std::format("the modal layer '{}' holds the PatientBanner '{}': a layer would show a second identity over a screen", screen, node.id));
                }
                std::string shape;
                for (const ms::PatientColumn& column : banner->columns) {
                    shape += std::format("{}:{}", ms::toWire(column.field), column.cells);
                    for (const mdux::font::CharsetRange& range : column.charsetRanges) {
                        shape += std::format(",{}-{}", static_cast<std::uint32_t>(range.first), static_cast<std::uint32_t>(range.last));
                    }
                    shape += ';';
                }
                bannerShapes.emplace_back(screen, std::move(shape));
            }
            if (ms::isCriticalControl(node.payload)) {
                critical.insert(screen);
            }
            const auto* table     = std::get_if<ms::TableSpec>(&node.payload);
            const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload);
            const auto* drawer = std::get_if<ms::DrawerSpec>(&node.payload);
            const auto* paged  = std::get_if<ms::PagedSpec>(&node.payload);
            if ((table != nullptr && table->transition.declared()) || (selection != nullptr && selection->transition.declared())
                || (drawer != nullptr && drawer->transition.declared()) || (paged != nullptr && paged->transition.declared())) {
                moving.insert(screen);
            }
            // A frame is shown with every screen and a layer over any of several, and a notice queue belongs to one
            // screen's `Toast` (ADR-074).
            if (std::holds_alternative<ms::ToastSpec>(node.payload) && as != As::Screen) {
                fail(diagnostics,
                     Code::NoticeMisplaced,
                     file,
                     std::format("the {} '{}' holds the Toast '{}'", as == As::Frame ? "frame" : "modal layer", screen, node.id));
            }
            // An entry must not survive a navigation, nor be taken beneath a layer (ADR-076).
            if (std::holds_alternative<ms::QuantitySpec>(node.payload) && as != As::Screen) {
                fail(diagnostics,
                     Code::QuantityMisplaced,
                     file,
                     std::format("the {} '{}' holds the QuantityInput '{}'", as == As::Frame ? "frame" : "modal layer", screen, node.id));
            }
            // An edit of an alarm limit must not survive a navigation either (ADR-077).
            if (std::holds_alternative<ms::LimitSpec>(node.payload) && as != As::Screen) {
                fail(diagnostics,
                     Code::LimitMisplaced,
                     file,
                     std::format("the {} '{}' holds the LimitEditor '{}'", as == As::Frame ? "frame" : "modal layer", screen, node.id));
            }
            // A frame is shown with every screen, so nothing binds a drawer on it; a modal layer already takes every
            // press, and a drawer's own rule for a press outside it would contradict that (ADR-072).
            if (drawer != nullptr && as != As::Screen) {
                fail(diagnostics,
                     Code::DrawerMisplaced,
                     file,
                     std::format("the {} '{}' holds the Drawer '{}'", as == As::Frame ? "frame" : "modal layer", screen, node.id));
            }
            const ms::NodePayload payload = node.payload;
            ms::NavigationSpec    navigation{};
            std::string_view      requirement;
            if (const auto* button = std::get_if<ms::ButtonSpec>(&payload)) {
                navigation  = button->navigation;
                requirement = button->requirement;
            } else if (const auto* icon = std::get_if<ms::IconButtonSpec>(&payload)) {
                navigation  = icon->navigation;
                requirement = icon->requirement;
            }
            if (const auto* dialog = std::get_if<ms::DialogSpec>(&payload)) {
                if (as != As::Layer) {
                    fail(diagnostics,
                         Code::DialogOutsideLayer,
                         file,
                         std::format("'{}' of screen '{}' is a dialog, and the screen is not listed in 'layers'", node.id, screen));
                } else {
                    answers.push_back({.from        = screen,
                                       .nodeId      = std::string{node.id},
                                       .navigation  = {.action = ms::NavigationAction::Back},
                                       .target      = {},
                                       .requirement = std::string{dialog->requirement}});
                }
            }
            // One edge per menu item (#534): the item is a way from this screen exactly as a `navigate:` button is.
            if (const auto* menu = std::get_if<ms::MenuSpec>(&payload)) {
                Menu& listed = menus.emplace_back(Menu{.from = screen, .nodeId = std::string{node.id}});
                for (const std::string_view target : menu->targets) {
                    listed.targets.emplace_back(target);
                    const bool known = std::ranges::any_of(edges, [&](const Edge& edge) {
                        return edge.from == screen && edge.nodeId == node.id && edge.target == target;
                    });
                    if (!known) {
                        edges.push_back({.from        = screen,
                                         .nodeId      = std::string{node.id},
                                         .navigation  = {.action = ms::NavigationAction::Show},
                                         .target      = std::string{target},
                                         .requirement = std::string{menu->requirement},
                                         .menu        = true});
                    }
                }
            }
            if (navigation.declared()) {
                edges.push_back({.from        = screen,
                                 .nodeId      = std::string{node.id},
                                 .navigation  = navigation,
                                 .target      = std::string{navigation.target},
                                 .requirement = std::string{requirement}});
            }
        }
    };
    for (const std::string& path : paths) {
        load(path, As::Screen);
    }
    if (!framePath.empty()) {
        load(framePath, As::Frame);
    }
    for (const std::string& path : layerPaths) {
        load(path, As::Layer);
    }
    // One role a product (#550, ADR-085): every variant is compiled for the product's role and for the one set of roles, a
    // product that states a role holds at least one variant, and its id ends in the role. Each product of a role is
    // its own graph, so a screen only a gated control opens is unreachable here, and refused below, where its role is
    // not allowed to open it.
    {
        const std::string suffix = "-" + role;
        const bool        named  = !role.empty();
        if (named && (!ms::isRoleName(role) || id.size() <= suffix.size() || !id.ends_with(suffix))) {
            fail(diagnostics, Code::ProductRolesDiffer, file, std::format("the product '{}' states the role '{}' and its id does not end in '{}'", id, role, suffix));
        }
        if (named && variantRoles.empty()) {
            fail(diagnostics, Code::ProductRolesDiffer, file, std::format("the product states the role '{}' and holds no screen compiled for a role", role));
        }
        for (const auto& [screen, held] : variantRoles) {
            if (!named || held != role) {
                fail(diagnostics,
                     Code::ProductRolesDiffer,
                     file,
                     std::format("the screen '{}' was compiled for the role '{}', and the product {}", screen, held, named ? std::format("is the product of '{}'", role) : std::string{"states no role"}));
            }
        }
        if (roleSets.size() > 1) {
            fail(diagnostics, Code::ProductRolesDiffer, file, "the role variants of this product declare different role sets");
        }
    }
    // A dialog's answers leave by the way it was entered: the opening control's transition, and its requirement
    // where the dialog (a `MessageBox`) declares none of its own.
    // One edge answers for every way in, so the openers must agree on what it takes from them.
    for (Edge& answer : answers) {
        const bool  inherits = answer.requirement.empty();
        const Edge* first    = nullptr;
        for (const Edge& edge : edges) {
            if (edge.navigation.action != ms::NavigationAction::Show || edge.target != answer.from) {
                continue;
            }
            if (first == nullptr) {
                first                        = &edge;
                answer.navigation.transition = edge.navigation.transition;
                if (inherits) {
                    answer.requirement = edge.requirement;
                    // A menu need not be traced, so neither need the answer to what it opened.
                    answer.menu = edge.menu && edge.requirement.empty();
                }
            } else if (edge.navigation.transition != first->navigation.transition || (inherits && edge.requirement != first->requirement)) {
                fail(diagnostics,
                     Code::NavigationTargetUnknown,
                     file,
                     std::format("'{}' of '{}' and '{}' of '{}' open the dialog '{}' with different {}, and its answer can carry only one",
                                 first->nodeId, first->from, edge.nodeId, edge.from, answer.from,
                                 edge.navigation.transition != first->navigation.transition ? "transitions" : "requirements"));
                break;
            }
        }
        edges.push_back(std::move(answer));
    }
    if (!diagnostics.empty()) {
        return std::nullopt;
    }

    const auto known = [&ring](const std::string& screen) {
        return std::ranges::find(ring, screen) != ring.end();
    };
    if (!known(start) || (!frame.empty() && known(frame))) {
        fail(diagnostics, Code::NavigationTargetUnknown, file, std::format("the start screen '{}' is not one of the product's screens, or the frame is also listed", start));
        return std::nullopt;
    }
    for (const std::string& screen : terminal) {
        if (!known(screen)) {
            fail(diagnostics, Code::NavigationTargetUnknown, file, std::format("'terminal' names '{}', which is not one of the product's screens", screen));
        }
    }
    const auto isLayer = [&layerIds](const std::string& screen) {
        return std::ranges::find(layerIds, screen) != layerIds.end();
    };
    if (!layerIds.empty() && std::ranges::adjacent_find(surfaces, std::ranges::not_equal_to{}) != surfaces.end()) {
        fail(diagnostics, Code::NavigationTargetUnknown, file, "a product with a layer compiles every screen to one surface size");
    }
    for (const PagerDecl& pager : pagers) {
        const bool distinct = std::set<std::string>(pager.screens.begin(), pager.screens.end()).size() == pager.screens.size();
        const bool shared   = std::ranges::any_of(pager.screens, [&](const std::string& screen) {
            return std::ranges::any_of(pagers, [&](const PagerDecl& other) { return &other != &pager && std::ranges::find(other.screens, screen) != other.screens.end(); });
        });
        if (pager.screens.size() < 2 || !distinct || shared || !std::ranges::all_of(pager.screens, known)) {
            fail(diagnostics,
                 Code::NavigationTargetUnknown,
                 file,
                 std::format("the pager '{}' needs two or more of the product's screens, each in no other pager", pager.id));
        }
    }
    for (const Edge& edge : edges) {
        // A menu's item that names no node of the graph is its own diagnostic (#534).
        const bool item = edge.menu && edge.navigation.action == ms::NavigationAction::Show;
        if (isLayer(edge.from)) {
            const bool fits = edge.navigation.action == ms::NavigationAction::Back
                              || (edge.navigation.action == ms::NavigationAction::Show && known(edge.target));
            if (!fits) {
                fail(diagnostics,
                     item ? Code::NavigationTargetNotInGraph : Code::NavigationTargetUnknown,
                     file,
                     std::format("'{}' of layer '{}' may only go Back or to a screen of the product", edge.nodeId, edge.from));
            }
            continue;
        }
        if (edge.navigation.action == ms::NavigationAction::Show && !known(edge.target) && !isLayer(edge.target)) {
            fail(diagnostics,
                 item ? Code::NavigationTargetNotInGraph : Code::NavigationTargetUnknown,
                 file,
                 std::format("'{}' of screen '{}' navigates to '{}', which the product does not hold{}",
                             edge.nodeId,
                             edge.from,
                             edge.target,
                             role.empty() ? std::string{}
                                          : std::format(" (a role variant names a destination by its stem, and '{}' is that stem's variant for the role '{}')", edge.target, role)));
        }
    }
    if (!diagnostics.empty()) {
        return std::nullopt;
    }

    // A drawer shares no pixel with the frame (ADR-072): the packages fix no order between the two, and a frame
    // control under an open drawer would be out of sight or out of reach.
    for (const Placed& drawer : placed) {
        for (const Placed& node : placed) {
            if (drawer.drawer && node.screen == frame && drawer.screen != frame
                && (ms::sharesPixel(drawer.bounds, node.bounds) || ms::sharesPixel(drawer.mirrored, node.mirrored))) {
                fail(diagnostics,
                     Code::DrawerMisplaced,
                     file,
                     std::format("the Drawer '{}' of screen '{}' lies over '{}' of the frame '{}'", drawer.nodeId, drawer.screen, node.nodeId, frame));
            }
        }
    }
    // A notice shares no pixel with the frame either (ADR-074): the frame holds controls and live values, and no
    // order between its draw commands and the screen's is fixed.
    for (const Placed& notice : placed) {
        for (const Placed& node : placed) {
            if (notice.notice && node.screen == frame && notice.screen != frame
                && (ms::sharesPixel(notice.bounds, node.bounds) || ms::sharesPixel(notice.mirrored, node.mirrored))) {
                fail(diagnostics,
                     node.alarm ? Code::AlarmRegionOccluded : Code::NoticeMisplaced,
                     file,
                     std::format("the Toast '{}' of screen '{}' lies over '{}' of the frame '{}'", notice.nodeId, notice.screen, node.nodeId, frame));
            }
        }
    }
    // One lock a product (ADR-083): a `LockBinding` names one package, so with a lock on the frame and another on the
    // screen one of the two is always taken for locked and nothing can ever be pressed.
    for (const Placed& lock : placed) {
        if (lock.lock && lock.screen != frame
            && std::ranges::any_of(placed, [&](const Placed& other) { return other.lock && other.screen == frame; })) {
            fail(diagnostics,
                 Code::ScreenLockMisplaced,
                 file,
                 std::format("the screen '{}' and the frame '{}' both hold a ScreenLock, which no binding can open together", lock.screen, frame));
        }
    }
    // A lock (ADR-083): the frame, a screen and a modal layer are composed in no fixed order, so nothing of another
    // package draws, nor opens a list, where a lock is: a locked screen must always show how it is opened again.
    for (const Placed& lock : placed) {
        for (const std::vector<Placed>* others : {&placed, &popups}) {
            for (const Placed& other : *others) {
                if (lock.lock && other.screen != lock.screen
                    && (ms::sharesPixel(lock.bounds, other.bounds) || ms::sharesPixel(lock.mirrored, other.mirrored))) {
                    fail(diagnostics,
                         Code::ScreenLockCovers,
                         file,
                         std::format("'{}' of screen '{}' shares pixels with the ScreenLock '{}' of screen '{}'",
                                     other.nodeId,
                                     other.screen,
                                     lock.nodeId,
                                     lock.screen));
                }
            }
        }
    }
    // The patient's identity (ADR-082): the frame and a screen are composed in no fixed order, so neither draws,
    // nor opens a list, where the other has its banner; and every banner of the product has one shape.
    const auto overlap = [](const Placed& a, const Placed& b) {
        return ms::sharesPixel(a.bounds, b.bounds) || ms::sharesPixel(a.mirrored, b.mirrored);
    };
    for (const Placed& banner : placed) {
        if (!banner.banner) {
            continue;
        }
        for (const std::vector<Placed>* others : {&placed, &popups}) {
            for (const Placed& other : *others) {
                const bool composed = other.screen != banner.screen && (other.screen == frame || banner.screen == frame);
                if (composed && overlap(banner, other)) {
                    fail(diagnostics,
                         Code::PatientBannerCovered,
                         file,
                         std::format("'{}' of screen '{}' shares pixels with the patient banner '{}' of screen '{}'",
                                     other.nodeId,
                                     other.screen,
                                     banner.nodeId,
                                     banner.screen));
                }
            }
        }
    }
    for (const auto& [screen, shape] : bannerShapes) {
        const auto& [first, expected] = bannerShapes.front();
        if (shape != expected) {
            fail(diagnostics,
                 Code::PatientBannersDiffer,
                 file,
                 std::format("the PatientBanner of screen '{}' differs in its fields, sizes or charsets from that of '{}'", screen, first));
        }
        const bool framed = std::ranges::any_of(bannerShapes, [&](const auto& entry) {
            return entry.first == frame;
        });
        if (framed && screen != frame) {
            fail(diagnostics,
                 Code::PatientBannersDiffer,
                 file,
                 std::format("screen '{}' has a PatientBanner and so has the frame '{}': two identities would be shown at once", screen, frame));
        }
    }
    // No layer may cover what the never-cover table reserves on the frame or on a screen it opens over.
    for (std::size_t index = 0; index < layerIds.size(); ++index) {
        const std::string& layer  = layerIds[index];
        bool               opened = false;
        bool               closes = false;
        for (const Edge& edge : edges) {
            closes = closes || edge.from == layer;
            if (edge.navigation.action != ms::NavigationAction::Show || edge.target != layer) {
                continue;
            }
            opened = true;
        }
        for (const Placed& node : placed) {
            const bool under = node.screen == frame || std::ranges::any_of(edges, [&](const Edge& edge) {
                return edge.navigation.action == ms::NavigationAction::Show && edge.target == layer && (edge.from == node.screen || edge.from == frame);
            });
            if (under && !node.coverable
                && (ms::sharesPixel(extents[index][0], node.bounds) || ms::sharesPixel(extents[index][1], node.mirrored))) {
                fail(diagnostics,
                     node.alarm ? Code::AlarmRegionOccluded : Code::LayerCoversReserved,
                     file,
                     std::format("the layer '{}' would cover '{}' of screen '{}'", layer, node.nodeId, node.screen));
            }
        }
        if (!opened) {
            fail(diagnostics, Code::UnreachableScreen, file, std::format("no control opens the layer '{}'", layer));
        } else if (!closes) {
            fail(diagnostics, Code::NoWayBack, file, std::format("the layer '{}' has no control that closes or leaves it", layer));
        }
    }

    const std::set<std::string> reached = reach(start, ring, frame, edges, pagers);
    for (const std::string& screen : ring) {
        if (!reached.contains(screen)) {
            fail(diagnostics, Code::UnreachableScreen, file, std::format("no way leads from '{}' to '{}'", start, screen));
            continue;
        }
        const bool back = std::ranges::any_of(edges, [&](const Edge& edge) {
            return (edge.from == screen || edge.from == frame) && edge.navigation.action == ms::NavigationAction::Back;
        });
        if (screen != start && !back && std::ranges::find(terminal, screen) == terminal.end()
            && !reach(screen, ring, frame, edges, pagers).contains(start)) {
            fail(diagnostics, Code::NoWayBack, file, std::format("'{}' has no way back to '{}' and is not listed as terminal", screen, start));
        }
    }
    if (!diagnostics.empty()) {
        return std::nullopt;
    }

    // Nothing is activatable while a transition runs (ADR-058), so none may be declared where a CriticalButton is on
    // screen with it. A way whose other end is not named (`Back`, `Next`, `Previous`, the frame) counts every screen that
    // is not a layer.
    const auto holds = [&critical](const std::string& screen) {
        return critical.contains(screen);
    };
    const auto refuse = [&](std::string what) {
        fail(diagnostics, Code::CriticalActionMoves, file, std::format("{} where a CriticalButton or ConfirmAction can be on screen with it", what));
    };
    for (const std::string& screen : moving) {
        if (holds(screen) || (!critical.empty() && screen == frame) || (!frame.empty() && holds(frame))) {
            refuse(std::format("'{}' holds a node with a transition", screen));
        }
    }
    for (const Edge& edge : edges) {
        if (!edge.navigation.transition.declared() || critical.empty()) {
            continue;
        }
        bool unbounded = edge.from == frame || (!frame.empty() && holds(frame));
        std::vector<std::string> shown{edge.from};
        if (edge.navigation.action == ms::NavigationAction::Show) {
            shown.push_back(edge.target);
        } else if (edge.navigation.action != ms::NavigationAction::Back || !isLayer(edge.from)) {
            unbounded = true;
        }
        // What a layer was opened over stays in view while it navigates away or closes.
        if (isLayer(edge.from)) {
            for (const Edge& opener : edges) {
                if (opener.navigation.action == ms::NavigationAction::Show && opener.target == edge.from) {
                    unbounded = unbounded || opener.from == frame;
                    shown.push_back(opener.from);
                }
            }
        }
        // A way whose end is unnamed reaches screens and the frame only: a layer is opened by `Show`, which names it.
        if (std::ranges::any_of(shown, holds) || (unbounded && (std::ranges::any_of(ring, holds) || (!frame.empty() && holds(frame))))) {
            refuse(std::format("'{}' of '{}' declares a transition", edge.nodeId, edge.from));
        }
    }
    for (const PagerDecl& pager : pagers) {
        if (pager.transition.declared() && (std::ranges::any_of(pager.screens, holds) || (!frame.empty() && holds(frame)))) {
            refuse(std::format("the pager '{}' declares a transition", pager.id));
        }
    }
    // A layer and what it opens over are on screen together.
    for (const Edge& edge : edges) {
        if (edge.navigation.action != ms::NavigationAction::Show || !isLayer(edge.target)) {
            continue;
        }
        for (const std::string& under : edge.from == frame ? ring : std::vector<std::string>{edge.from}) {
            if ((holds(edge.target) && moving.contains(under)) || (holds(under) && moving.contains(edge.target))) {
                refuse(std::format("the layer '{}' opens over '{}', and one of them holds a node with a transition", edge.target, under));
            }
        }
    }
    if (!diagnostics.empty()) {
        return std::nullopt;
    }

    std::vector<json::Value> edgeRows;
    for (const Edge& edge : edges) {
        json::Value row = json::Value::emptyObject();
        put(row, "action", text(ms::toWire(edge.navigation.action)));
        put(row, "from", text(edge.from));
        put(row, "nodeId", text(edge.nodeId));
        put(row, "requirement", text(edge.requirement));
        put(row, "target", text(edge.target));
        if (edge.navigation.transition.declared()) {
            put(row, "transitionDurationMs", json::Value::unsignedInteger(edge.navigation.transition.durationMs));
            put(row, "transitionEasing", text(ms::toWire(edge.navigation.transition.easing)));
            put(row, "transitionKind", text(ms::toWire(edge.navigation.transition.kind)));
        }
        if (edge.menu) {
            put(row, "traceOptional", json::Value::boolean(true));
        }
        edgeRows.push_back(std::move(row));
    }

    const auto rectValue = [](const ms::NodeRect& rect) {
        json::Value value = json::Value::emptyObject();
        put(value, "height", json::Value::unsignedInteger(static_cast<std::uint64_t>(rect.height)));
        put(value, "width", json::Value::unsignedInteger(static_cast<std::uint64_t>(rect.width)));
        put(value, "x", json::Value::unsignedInteger(static_cast<std::uint64_t>(rect.x)));
        put(value, "y", json::Value::unsignedInteger(static_cast<std::uint64_t>(rect.y)));
        return value;
    };
    for (std::size_t index = 0; index < layerDigests.size(); ++index) {
        put(layerDigests[index], "extent", rectValue(extents[index][0]));
        put(layerDigests[index], "mirroredExtent", rectValue(extents[index][1]));
    }
    std::vector<json::Value> pagerValues;
    for (const PagerDecl& pager : pagers) {
        json::Value row = json::Value::emptyObject();
        put(row, "id", text(pager.id));
        put(row, "screens", names(pager.screens));
        if (pager.transition.declared()) {
            put(row, "transitionDurationMs", json::Value::unsignedInteger(pager.transition.durationMs));
            put(row, "transitionEasing", text(ms::toWire(pager.transition.easing)));
            put(row, "transitionKind", text(ms::toWire(pager.transition.kind)));
        }
        pagerValues.push_back(std::move(row));
    }

    json::Value product = json::Value::emptyObject();
    put(product, "edges", json::Value::array(std::move(edgeRows)));
    put(product, "frame", text(frame));
    put(product, "id", text(id));
    put(product, "kind", text("product"));
    put(product, "layers", json::Value::array(std::move(layerDigests)));
    // Every screen reachable from each menu (#534): where its items lead, and what following on from there reaches
    // over any compiled way but `Back`. Present only in a product with a menu.
    if (!menus.empty()) {
        std::vector<json::Value> menuRows;
        for (const Menu& menu : menus) {
            std::set<std::string> reachable;
            for (const std::string& target : menu.targets) {
                reachable.merge(reach(target, ring, frame, edges, pagers));
            }
            json::Value row = json::Value::emptyObject();
            put(row, "from", text(menu.from));
            put(row, "nodeId", text(menu.nodeId));
            put(row, "reachable", names(std::vector<std::string>(reachable.begin(), reachable.end())));
            put(row, "targets", names(menu.targets));
            menuRows.push_back(std::move(row));
        }
        put(product, "menus", json::Value::array(std::move(menuRows)));
    }
    put(product, "pagers", json::Value::array(std::move(pagerValues)));
    if (!role.empty()) {
        put(product, "role", text(role));
    }
    put(product, "schemaVersion", json::Value::unsignedInteger(evidence::kSchemaVersion));
    put(product, "screens", json::Value::array(std::move(screenRows)));
    put(product, "start", text(start));
    put(product, "terminal", names(terminal));
    auto written = json::write(product);
    if (!written.has_value()) {
        fail(diagnostics, Code::RecipeMissingMember, file, "the product is not valid canonical JSON");
        return std::nullopt;
    }

    ProductOutputs outputs{.productJson = std::move(*written), .reportJson = {}, .productId = id, .screenCount = ring.size(), .edgeCount = edges.size()};
    json::Value    options = json::Value::emptyObject();
    put(options, "frame", text(framePath));
    put(options, "layers", names(layerPaths));
    put(options, "pagers", names(pagerTables));
    if (!role.empty()) {
        put(options, "role", text(role));
    }
    put(options, "screens", names(paths));
    put(options, "start", text(start));
    put(options, "terminal", names(terminal));
    report.options = std::move(options);
    report.outputs = {{.path = "product.json", .sha256 = evidence::sha256(std::as_bytes(std::span{outputs.productJson}))}};
    auto reportText = report.write();
    if (!reportText.has_value()) {
        fail(diagnostics, Code::RecipeMissingMember, file, std::format("the bake report is not valid: {}", evidence::describe(reportText.error())));
        return std::nullopt;
    }
    outputs.reportJson = std::move(*reportText);
    return outputs;
}

bool writeProduct(const ProductOutputs& outputs, const std::filesystem::path& outputDir, std::vector<cli::Diagnostic>& diagnostics) {
    std::error_code code;
    std::filesystem::create_directories(outputDir, code);
    bool ok = !code;
    for (const auto& [name, content] : {std::pair{"product.json", &outputs.productJson}, std::pair{"report.json", &outputs.reportJson}}) {
        std::ofstream out{outputDir / name, std::ios::binary | std::ios::trunc};
        out.write(content->data(), static_cast<std::streamsize>(content->size()));
        ok = ok && static_cast<bool>(out);
    }
    if (!ok) {
        fail(diagnostics, Code::SourceUnreadable, outputDir.generic_string(), "the product could not be written");
    }
    return ok;
}

bool verifyProduct(const ProductOutputs&         outputs,
                   const std::filesystem::path&  productPath,
                   const std::filesystem::path&  reportPath,
                   std::vector<cli::Diagnostic>& diagnostics) {
    bool ok = true;
    for (const auto& [path, expected] : {std::pair{&productPath, &outputs.productJson}, std::pair{&reportPath, &outputs.reportJson}}) {
        const auto committed = readBytes(*path, {});
        if (!committed.has_value() || textOf(*committed) != *expected) {
            fail(diagnostics,
                 Code::RecipeMissingMember,
                 path->generic_string(),
                 "the committed artifact differs from what this compiler produces",
                 "run `cmake --build <dir> --target mdux-bake-update` and review the diff; do not hand-edit generated/");
            ok = false;
        }
    }
    return ok;
}

ms::ProductPackage ProductDocument::package() const noexcept {
    return {.id = id, .start = start, .frame = frame, .screens = screenViews_, .edges = edges_, .layers = layers_, .pagers = pagers_, .role = role};
}

void ProductDocument::seal() {
    layers_.clear();
    for (const auto& [screen, rects] : layerRows) {
        layers_.push_back({.screen = screen, .extent = rects[0], .mirroredExtent = rects[1]});
    }
    pagers_.clear();
    for (PagerRow& row : pagerRows) {
        row.views.assign(row.screens.begin(), row.screens.end());
        pagers_.push_back({.id = row.id, .pages = row.views, .transition = row.transition});
    }
    screenViews_.assign(screens.begin(), screens.end());
    edges_.clear();
    for (std::size_t index = 0; index < edgeNames.size(); ++index) {
        const auto& edge = edgeNames[index];
        edges_.push_back({.from        = edge[0],
                          .nodeId      = edge[1],
                          .action      = ms::navigationActionFromWire(edge[2]).value_or(ms::NavigationAction::Unspecified),
                          .target      = edge[3],
                          .requirement = edge[4],
                          .transition  = transitions[index],
                          .traceOptional = traceOptional[index]});
    }
}

std::optional<ProductDocument> readProduct(std::string_view text_, const std::string& file, std::vector<cli::Diagnostic>& diagnostics) {
    const auto refuse = [&](std::string message) {
        fail(diagnostics, Code::RecipeUnparsed, file, std::move(message));
        return std::nullopt;
    };
    const auto parsed = json::parse(text_);
    if (!parsed.has_value()) {
        return refuse("product.json is not valid JSON");
    }
    const auto member = [](const json::Value& object, std::string_view key) -> std::string {
        const json::Value* found = object.find(key);
        if (found == nullptr) {
            return {};
        }
        const auto value = found->asString();
        return value.has_value() ? std::string{*value} : std::string{};
    };
    const json::Value* screens = parsed->find("screens");
    const json::Value* edges   = parsed->find("edges");
    if (member(*parsed, "kind") != "product" || screens == nullptr || edges == nullptr) {
        return refuse("not a product package");
    }
    ProductDocument product;
    product.id    = member(*parsed, "id");
    product.start = member(*parsed, "start");
    product.frame = member(*parsed, "frame");
    product.role  = member(*parsed, "role");
    for (const json::Value& row : screens->elements()) {
        product.digests.emplace_back(member(row, "id"), member(row, "sha256"));
        if (const std::string screen = member(row, "id"); screen != product.frame) {
            product.screens.push_back(screen);
        }
    }
    const auto readTransition = [&member](const json::Value& row) {
        ms::TransitionSpec transition{};
        if (const json::Value* duration = row.find("transitionDurationMs"); duration != nullptr) {
            const auto length = duration->asUInt();
            transition        = {.kind       = ms::transitionKindFromWire(member(row, "transitionKind")).value_or(ms::TransitionKind::Unspecified),
                                 // Saturated, not wrapped: an out-of-range figure stays out of range for `consistent()` to refuse.
                                 .durationMs = static_cast<std::uint16_t>(length.has_value() ? std::min<std::uint64_t>(*length, 0xffffU) : 0U),
                                 .easing     = ms::easingFromWire(member(row, "transitionEasing")).value_or(ms::Easing::Unspecified)};
        }
        return transition;
    };
    const auto readRect = [](const json::Value& row, std::string_view key) {
        ms::NodeRect rect{};
        if (const json::Value* value = row.find(key); value != nullptr) {
            const auto number = [value](std::string_view name) -> std::int32_t {
                const json::Value* found = value->find(name);
                const auto         read  = found != nullptr ? found->asUInt() : decltype(found->asUInt()){};
                return found != nullptr && read.has_value() && *read <= 0x7fffffffU ? static_cast<std::int32_t>(*read) : 0;
            };
            rect = {.x = number("x"), .y = number("y"), .width = number("width"), .height = number("height")};
        }
        return rect;
    };
    if (const json::Value* layers = parsed->find("layers"); layers != nullptr) {
        for (const json::Value& row : layers->elements()) {
            product.digests.emplace_back(member(row, "id"), member(row, "sha256"));
            product.layerRows.emplace_back(member(row, "id"), std::array{readRect(row, "extent"), readRect(row, "mirroredExtent")});
        }
    }
    if (const json::Value* pagers = parsed->find("pagers"); pagers != nullptr) {
        for (const json::Value& row : pagers->elements()) {
            ProductDocument::PagerRow pager{.id = member(row, "id"), .screens = {}, .transition = readTransition(row), .views = {}};
            if (const json::Value* named = row.find("screens"); named != nullptr) {
                for (const json::Value& screen : named->elements()) {
                    const auto value = screen.asString();
                    pager.screens.emplace_back(value.has_value() ? std::string_view{*value} : std::string_view{});
                }
            }
            product.pagerRows.push_back(std::move(pager));
        }
    }
    for (const json::Value& row : edges->elements()) {
        product.edgeNames.push_back({member(row, "from"), member(row, "nodeId"), member(row, "action"), member(row, "target"), member(row, "requirement")});
        product.transitions.push_back(readTransition(row));
        const json::Value* optional = row.find("traceOptional");
        product.traceOptional.push_back(optional != nullptr && optional->asBool().value_or(false));
    }
    product.seal();
    if (!product.package().consistent()) {
        return refuse("the product package is not consistent");
    }
    return product;
}

}  // namespace mdux::tools::medui
