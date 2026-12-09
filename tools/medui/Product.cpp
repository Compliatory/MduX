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

/// The screens reachable from `from` over `edges`, `Next` and `Previous` following `ring`.
[[nodiscard]] std::set<std::string> reach(const std::string& from, const std::vector<std::string>& ring, const std::string& frame, const std::vector<Edge>& edges) {
    std::set<std::string>    seen{from};
    std::vector<std::string> pending{from};
    while (!pending.empty()) {
        const std::string screen = std::move(pending.back());
        pending.pop_back();
        const auto here = static_cast<std::size_t>(std::ranges::find(ring, screen) - ring.begin());
        for (const Edge& edge : edges) {
            if (edge.from != screen && edge.from != frame) {
                continue;
            }
            std::string next;
            switch (edge.navigation.action) {
                case ms::NavigationAction::Show:     next = edge.target; break;
                case ms::NavigationAction::Next:     next = ring[(here + 1) % ring.size()]; break;
                case ms::NavigationAction::Previous: next = ring[(here + ring.size() - 1) % ring.size()]; break;
                default:                             continue;
            }
            if (std::ranges::find(ring, next) != ring.end() && seen.insert(next).second) {
                pending.push_back(next);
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
    std::vector<std::string> paths;
    std::vector<std::string> terminal;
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
    const auto load = [&](const std::string& path, bool isFrame) {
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
        const auto              digest = evidence::sha256(std::span<const std::byte>{*bytes});
        report.inputs.push_back({.path = path, .sha256 = digest});
        if (isFrame) {
            frame = screen;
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
        screenRows.push_back(std::move(row));
        for (const ms::CompiledNode& node : package.nodes) {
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
        load(path, false);
    }
    if (!framePath.empty()) {
        load(framePath, true);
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
    for (const Edge& edge : edges) {
        if (edge.navigation.action == ms::NavigationAction::Show && !known(edge.target)) {
            fail(diagnostics,
                 Code::NavigationTargetUnknown,
                 file,
                 std::format("'{}' of screen '{}' navigates to '{}', which the product does not hold", edge.nodeId, edge.from, edge.target));
        }
    }
    if (!diagnostics.empty()) {
        return std::nullopt;
    }

    const std::set<std::string> reached = reach(start, ring, frame, edges);
    for (const std::string& screen : ring) {
        if (!reached.contains(screen)) {
            fail(diagnostics, Code::UnreachableScreen, file, std::format("no way leads from '{}' to '{}'", start, screen));
            continue;
        }
        const bool back = std::ranges::any_of(edges, [&](const Edge& edge) {
            return (edge.from == screen || edge.from == frame) && edge.navigation.action == ms::NavigationAction::Back;
        });
        if (screen != start && !back && std::ranges::find(terminal, screen) == terminal.end()
            && !reach(screen, ring, frame, edges).contains(start)) {
            fail(diagnostics, Code::NoWayBack, file, std::format("'{}' has no way back to '{}' and is not listed as terminal", screen, start));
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
        edgeRows.push_back(std::move(row));
    }

    json::Value product = json::Value::emptyObject();
    put(product, "edges", json::Value::array(std::move(edgeRows)));
    put(product, "frame", text(frame));
    put(product, "id", text(id));
    put(product, "kind", text("product"));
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
    return {.id = id, .start = start, .frame = frame, .screens = screenViews_, .edges = edges_};
}

void ProductDocument::seal() {
    screenViews_.assign(screens.begin(), screens.end());
    edges_.clear();
    for (std::size_t index = 0; index < edgeNames.size(); ++index) {
        const auto& edge = edgeNames[index];
        edges_.push_back({.from        = edge[0],
                          .nodeId      = edge[1],
                          .action      = ms::navigationActionFromWire(edge[2]).value_or(ms::NavigationAction::Unspecified),
                          .target      = edge[3],
                          .requirement = edge[4],
                          .transition  = transitions[index]});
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
    for (const json::Value& row : screens->elements()) {
        if (const std::string screen = member(row, "id"); screen != product.frame) {
            product.screens.push_back(screen);
        }
    }
    for (const json::Value& row : edges->elements()) {
        product.edgeNames.push_back({member(row, "from"), member(row, "nodeId"), member(row, "action"), member(row, "target"), member(row, "requirement")});
        ms::TransitionSpec transition{};
        if (const json::Value* duration = row.find("transitionDurationMs"); duration != nullptr) {
            const auto length = duration->asUInt();
            transition        = {.kind       = ms::transitionKindFromWire(member(row, "transitionKind")).value_or(ms::TransitionKind::Unspecified),
                                 .durationMs = static_cast<std::uint16_t>(length.has_value() ? *length : 0),
                                 .easing     = ms::easingFromWire(member(row, "transitionEasing")).value_or(ms::Easing::Unspecified)};
        }
        product.transitions.push_back(transition);
    }
    product.seal();
    if (!product.package().consistent()) {
        return refuse("the product package is not consistent");
    }
    return product;
}

}  // namespace mdux::tools::medui
