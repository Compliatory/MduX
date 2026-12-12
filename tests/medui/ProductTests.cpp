// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — tests/medui
// Role: BDD scenarios for the product compile (#529): the graph read from committed screen packages and each
//       refusal it can earn.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-059 Screens, layers and navigation
// LLM: The screens are built with writePackage() and served by an in-memory reader; no file is touched.

import std;
import speclab;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.emit;
import mdux.tools.medui.package;
import mdux.tools.medui.product;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms    = mdux::medui;
namespace tools = mdux::tools::medui;
namespace cli   = mdux::tools::cli;

struct Link {
    ms::NavigationAction action;
    std::string_view     target{};
};

/// A screen of one button per link, as committed bytes, its buttons in a row `top` pixels down.
[[nodiscard]] std::string screenBytes(std::string_view id, std::span<const Link> links, std::int32_t top = 0) {
    static constexpr std::array<std::string_view, 4> ids{"go-0", "go-1", "go-2", "go-3"};
    std::vector<ms::CompiledNode>                    nodes;
    for (std::size_t index = 0; index < links.size(); ++index) {
        nodes.push_back({.id      = ids[index],
                         .bounds  = {.x = static_cast<std::int32_t>(index) * 100, .y = top, .width = 96, .height = 48},
                         .payload = ms::ButtonSpec{.labelKey    = "STR-GO",
                                                   .colorToken  = "Theme.Colors.Title",
                                                   .source      = "go",
                                                   .requirement = "REQ-1",
                                                   .navigation  = {.action = links[index].action, .target = links[index].target}}});
    }
    if (nodes.empty()) {
        nodes.push_back({.id = "panel", .bounds = {.x = 0, .y = 0, .width = 8, .height = 8}, .payload = ms::PanelSpec{.colorToken = "Theme.Colors.Title"}});
    }
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const ms::ScreenPackage     package{.id                   = id,
                                        .schemaVersion        = mdux::evidence::kSchemaVersion,
                                        .surfaceWidth         = 640,
                                        .surfaceHeight        = 480,
                                        .approvedTextPackages = approvals,
                                        .nodes                = nodes,
                                        .budget               = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}};
    return tools::writePackage(package);
}

/// The product recipe over `screens` (name, links), compiled from memory; the diagnostics it earned.
[[nodiscard]] std::vector<std::string> codesFor(std::vector<std::pair<std::string, std::vector<Link>>> screens,
                                                std::string                                           terminal = "") {
    std::map<std::string, std::string> files;
    std::string                        list;
    for (const auto& [name, links] : screens) {
        files[name + ".json"] = screenBytes(name, links);
        list += std::format("\"{}.json\", ", name);
    }
    const std::string recipe = std::format("[package]\nid = \"p\"\n[product]\nstart = \"{}\"\nscreens = [{}]\nterminal = [{}]\n",
                                           screens.front().first,
                                           list,
                                           terminal);
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        std::vector<cli::Diagnostic> read;
        const auto                   product = tools::readProduct(outputs->productJson, "product.json", read);
        codes.push_back(product.has_value() && product->package().consistent() ? "compiled" : "unreadable");
    }
    return codes;
}

/// A product of one screen holding a drawer at its right edge, under a frame whose critical button is at `x`.
[[nodiscard]] std::vector<std::string> drawerCodes(std::int32_t x) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const auto bytes = [](std::string_view id, std::span<const ms::CompiledNode> nodes) {
        return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    };
    const std::array<ms::CompiledNode, 1> home{ms::CompiledNode{.id      = "side",
                                                                .bounds  = {.x = 440, .y = 0, .width = 200, .height = 480},
                                                                .payload = ms::DrawerSpec{.edge = ms::DrawerEdge::End, .source = "view.drawer"},
                                                                .page    = {.owner = 1, .child = ms::drawerChild}}};
    const std::array<ms::CompiledNode, 1> shell{ms::CompiledNode{
        .id      = "halt",
        .bounds  = {.x = x, .y = 0, .width = 96, .height = 48},
        .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .labelKey = "STR-GO", .colorToken = "Theme.Colors.Fault", .onPress = ms::SystemEvent::TriggerHalt}}};
    const std::map<std::string, std::string> files{{"home.json", bytes("home", home)}, {"shell.json", bytes("shell", shell)}};
    const std::string recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nframe = \"shell.json\"\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto content = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{content.begin(), content.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.emplace_back("compiled");
    }
    return codes;
}

/// A product whose home opens a modal layer holding a drawer from x = 440, with a frame holding `control` at `x`.
[[nodiscard]] std::vector<std::string> layerDrawerCodes(ms::NodePayload control, std::int32_t x) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const auto bytes = [](std::string_view id, std::span<const ms::CompiledNode> nodes) {
        return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    };
    const auto button = [](std::string_view id, ms::NodeRect bounds, ms::NavigationSpec navigation) {
        return ms::CompiledNode{.id      = id,
                                .bounds  = bounds,
                                .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = navigation}};
    };
    const std::array home{button("open", {.x = 0, .y = 200, .width = 96, .height = 48}, {.action = ms::NavigationAction::Show, .target = "sheet"})};
    ms::CompiledNode close = button("close", {.x = 448, .y = 8, .width = 96, .height = 48}, {.action = ms::NavigationAction::Back});
    close.page             = {.owner = 1, .child = ms::drawerChild};
    const std::array sheet{ms::CompiledNode{.id      = "side",
                                            .bounds  = {.x = 440, .y = 0, .width = 200, .height = 300},
                                            .payload = ms::DrawerSpec{.edge = ms::DrawerEdge::End, .source = "view.drawer"},
                                            .page    = {.owner = 1, .child = ms::drawerChild}},
                           close};
    const std::array shell{ms::CompiledNode{.id = "framed", .bounds = {.x = x, .y = 0, .width = 96, .height = 48}, .payload = control}};
    const std::map<std::string, std::string> files{{"home.json", bytes("home", home)}, {"sheet.json", bytes("sheet", sheet)}, {"shell.json", bytes("shell", shell)}};
    const std::string recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"sheet.json\"]\nframe = \"shell.json\"\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto content = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{content.begin(), content.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.emplace_back("compiled");
    }
    return codes;
}

/// A product of one screen with a critical button at the top, and a layer of `links` placed `layerTop` down.
[[nodiscard]] std::vector<std::string> layerCodes(std::int32_t layerTop, std::vector<Link> links, std::string_view extra = "") {
    std::map<std::string, std::string> files;
    const std::array                   open{Link{ms::NavigationAction::Show, "notice"}};
    // The button that opens it, beside the critical one.
    std::string home = screenBytes("home", open, 200);
    {
        std::vector<ms::CompiledNode> nodes{
            {.id = "go-0", .bounds = {.x = 0, .y = 200, .width = 96, .height = 48}, .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = {.action = ms::NavigationAction::Show, .target = "notice"}}},
            {.id = "halt", .bounds = {.x = 0, .y = 0, .width = 96, .height = 48}, .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .labelKey = "STR-GO", .colorToken = "Theme.Colors.Fault", .onPress = ms::SystemEvent::TriggerHalt}}};
        static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
        home = tools::writePackage(ms::ScreenPackage{.id = "home", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    }
    files["home.json"]   = home;
    files["notice.json"] = screenBytes("notice", links, layerTop);
    const std::string recipe = std::format("[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"notice.json\"]\nterminal = []\n{}", extra);
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        std::vector<cli::Diagnostic> read;
        const auto                   product = tools::readProduct(outputs->productJson, "product.json", read);
        codes.push_back(product.has_value() && product->package().consistent() && product->package().layers.size() == 1 ? "compiled" : "unreadable");
    }
    return codes;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("committed screen packages", [] {})
        .When("the product is compiled", [] {})
        .Then("the graph is accepted only when every screen is reachable and can be left",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

/// A product of one role's variant, compiled from memory; its product.json, or nothing.
[[nodiscard]] std::optional<std::string> roleProductJson(std::string_view role, std::string_view id) {
    static constexpr std::array<std::string_view, 2> names{"clinician", "service"};
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const std::string                                screenId = std::format("home-{}", role);
    const std::array<ms::CompiledNode, 1>            nodes{ms::CompiledNode{.id      = "go",
                                                                           .bounds  = {.x = 0, .y = 0, .width = 96, .height = 48},
                                                                           .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1"}}};
    const std::string bytes = tools::writePackage(ms::ScreenPackage{.id                   = screenId,
                                                                    .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                    .surfaceWidth         = 640,
                                                                    .surfaceHeight        = 480,
                                                                    .approvedTextPackages = approvals,
                                                                    .nodes                = nodes,
                                                                    .budget               = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64},
                                                                    .roles                = names,
                                                                    .role                 = role});
    const std::string recipe = std::format("[package]\nid = \"{}\"\n[product]\nstart = \"{}\"\nscreens = [\"home.json\"]\nterminal = []\n{}", id, screenId,
                                           role.empty() ? "" : std::format("role = \"{}\"\n", role));
    const mdux::tools::InputReader reader = [&bytes](const std::filesystem::path&) -> std::optional<std::vector<std::byte>> {
        const auto view = std::as_bytes(std::span{bytes});
        return std::vector<std::byte>{view.begin(), view.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    if (!outputs.has_value()) {
        return std::nullopt;
    }
    return outputs->productJson;
}

const mdux::spec::Register emittedRole{
    "A product's role is in the C++ emitted for it as it is in its product.json",
    "unit",
    [] {
        return scenario("medui-product-emitted-role", [](mdux::spec::Checks& checks) {
            const auto json = roleProductJson("service", "shell-service");
            checks.expect(json.has_value(), "a product of one role's variant compiles");
            if (!json.has_value()) {
                return;
            }
            std::vector<cli::Diagnostic> read;
            const auto                   product = tools::readProduct(*json, "product.json", read);
            checks.expect(product.has_value() && product->package().role == "service" && product->package().consistent(), "product.json carries the role");
            const std::filesystem::path dir = std::filesystem::temp_directory_path() / "mdux-role-product-emit";
            std::filesystem::create_directories(dir);
            const auto path = dir / "product.json";
            {
                std::ofstream out{path, std::ios::binary};
                out << *json;
            }
            std::vector<cli::Diagnostic> emitted;
            const auto                   sources = tools::renderScreen(path, emitted);
            checks.expect(sources.has_value(), "it is emitted");
            if (sources.has_value()) {
                checks.expect(sources->headerSource.contains(".role = \"service\""), "the emitted package states the role");
                checks.expect(sources->moduleSource.contains(".role = \"service\""), "and so does the module");
            }
            std::filesystem::remove_all(dir);
        });
    }};

const mdux::spec::Register roleGraph{
    "A role product follows the variants of one role, and a destination it does not hold is refused naming the stem",
    "unit",
    [] {
        return scenario("medui-product-role-graph", [](mdux::spec::Checks& checks) {
            static constexpr std::array<std::string_view, 2> names{"clinician", "service"};
            static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
            const auto compiled = [&](std::string_view target) {
                std::map<std::string, std::string> files;
                const auto                         make = [&](std::string_view id, ms::NavigationSpec navigation) {
                    const std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id      = "go",
                                                                               .bounds  = {.x = 0, .y = 0, .width = 96, .height = 48},
                                                                               .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = navigation}}};
                    return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480,
                                                                 .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64},
                                                                 .roles = names, .role = "service"});
                };
                files["home.json"]   = make("home-service", {.action = ms::NavigationAction::Show, .target = target});
                files["detail.json"] = make("detail-service", {.action = ms::NavigationAction::Back});
                const std::string recipe = "[package]\nid = \"shell-service\"\n[product]\nstart = \"home-service\"\nscreens = [\"home.json\", \"detail.json\"]\nterminal = []\nrole = \"service\"\n";
                const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                    const auto found = files.find(path.filename().string());
                    if (found == files.end()) {
                        return std::nullopt;
                    }
                    const auto bytes = std::as_bytes(std::span{found->second});
                    return std::vector<std::byte>{bytes.begin(), bytes.end()};
                };
                std::vector<cli::Diagnostic> diagnostics;
                const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
                return std::pair{outputs.has_value(), diagnostics};
            };
            checks.expect(compiled("detail-service").first, "a target that is the role's variant compiles");
            const auto stem = compiled("detail");
            checks.expect(!stem.first && !stem.second.empty() && stem.second.front().code == "MDUX-X022"
                              && stem.second.front().message.contains("names a destination by its stem"),
                          "a stem left unresolved is refused, and the message says how a role variant names a destination");
        });
    }};

const mdux::spec::Register graphs{
    "A product's graph is refused for an unknown target, an unreachable screen or no way back",
    "unit",
    [] {
        return scenario("medui-product-graph", [](mdux::spec::Checks& checks) {
            using enum ms::NavigationAction;
            const auto is = [](const std::vector<std::string>& codes, std::string_view code) { return codes == std::vector<std::string>{std::string{code}}; };
            checks.expect(is(codesFor({{"home", {{Show, "detail"}}}, {"detail", {{Back}}}}), "compiled"), "a closed graph compiles");
            checks.expect(is(codesFor({{"home", {{Next}}}, {"detail", {{Next}}}}), "compiled"), "a ring leads back");
            checks.expect(is(codesFor({{"home", {{Show, "elsewhere"}}}}), "MDUX-X022"), "an undeclared target");
            checks.expect(is(codesFor({{"home", {}}, {"detail", {{Back}}}}), "MDUX-X023"), "an unreachable screen");
            checks.expect(is(codesFor({{"home", {{Show, "detail"}}}, {"detail", {}}}), "MDUX-X024"), "no way back");
            // `Back` returns to the screen just left, so a `Back` further on is not a way home for the one before it.
            checks.expect(is(codesFor({{"home", {{Show, "hub"}}}, {"hub", {{Show, "leaf"}, {Back}}}, {"leaf", {{Show, "hub"}}}}), "MDUX-X024"),
                          "a Back elsewhere is no way home");
            checks.expect(is(codesFor({{"home", {{Show, "detail"}}}, {"detail", {}}}, "\"detail\""), "compiled"), "unless terminal");
        });
    }};

/// A product whose home holds a menu of two items, with `second` as its second target; and its product.json.
[[nodiscard]] std::pair<std::vector<std::string>, std::string> menuCodes(std::string_view second) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    static constexpr std::array<std::string_view, 2> words{"STR-A", "STR-B"};
    const std::array<std::string_view, 2>            targets{"setup", second};
    const std::array<ms::CompiledNode, 1>            home{
        ms::CompiledNode{.id = "menu", .bounds = {.x = 0, .y = 0, .width = 320, .height = 112}, .payload = ms::MenuSpec{.itemKeys = words, .targets = targets, .rows = 2}}};
    std::map<std::string, std::string> files;
    files["home.json"] = tools::writePackage(ms::ScreenPackage{.id = "home", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = home, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    const std::array back{Link{ms::NavigationAction::Back}};
    files["setup.json"] = screenBytes("setup", back);
    files["trend.json"] = screenBytes("trend", back);
    const std::string recipe =
        "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\", \"setup.json\", \"trend.json\"]\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (!outputs.has_value()) {
        return {codes, {}};
    }
    std::vector<cli::Diagnostic> read;
    const auto                   product = tools::readProduct(outputs->productJson, "product.json", read);
    codes.push_back(product.has_value() && product->package().consistent() ? "compiled" : "unreadable");
    return {codes, outputs->productJson};
}

const mdux::spec::Register drawersAndFrames{
    "A drawer over its product's frame, or on a modal layer, is refused",
    "unit",
    [] {
        return scenario("medui-product-drawer-frame", [](mdux::spec::Checks& checks) {
            checks.expect(drawerCodes(0) == std::vector<std::string>{"compiled"}, "a frame clear of the drawer compiles");
            checks.expect(drawerCodes(400) == std::vector<std::string>{"MDUX-X043"}, "a frame control under the drawer");

            // A modal layer holds no drawer, wherever the frame's controls are.
            const ms::NodePayload plain = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1"};
            const auto            list  = [](const std::vector<std::string>& codes) {
                std::string all;
                for (const std::string& code : codes) {
                    all += code + " ";
                }
                return all;
            };
            const auto clear = layerDrawerCodes(plain, 0);
            checks.expect(clear == std::vector<std::string>{"MDUX-X043"}, "a drawer on a layer: " + list(clear));
        });
    }};

/// A product of one screen with a notice region along its foot, opening a layer, with a frame control at `y`. The
/// region is on the screen, or on the layer where `onLayer`.
[[nodiscard]] std::vector<std::string> noticeCodes(std::int32_t y, bool onLayer) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    static constexpr std::array<std::string_view, 1> words{"STR-GO"};
    const auto bytes = [](std::string_view id, std::span<const ms::CompiledNode> nodes) {
        return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    };
    const auto button = [](std::string_view id, ms::NodeRect bounds, ms::NavigationSpec navigation) {
        return ms::CompiledNode{.id      = id,
                                .bounds  = bounds,
                                .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = navigation}};
    };
    const ms::CompiledNode toast{.id      = "notices",
                                 .bounds  = {.x = 200, .y = 400, .width = 240, .height = 64},
                                 .payload = ms::ToastSpec{.messageKeys = words, .source = "view.notice", .durationMs = 4000, .queue = 1}};
    std::vector<ms::CompiledNode> home{button("open", {.x = 0, .y = 200, .width = 96, .height = 48}, {.action = ms::NavigationAction::Show, .target = "sheet"})};
    std::vector<ms::CompiledNode> sheet{button("close", {.x = 0, .y = 8, .width = 96, .height = 48}, {.action = ms::NavigationAction::Back})};
    (onLayer ? sheet : home).push_back(toast);
    const std::array shell{button("framed", {.x = 200, .y = y, .width = 96, .height = 48}, {})};
    const std::map<std::string, std::string> files{{"home.json", bytes("home", home)}, {"sheet.json", bytes("sheet", sheet)}, {"shell.json", bytes("shell", shell)}};
    const std::string recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"sheet.json\"]\nframe = \"shell.json\"\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto content = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{content.begin(), content.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.emplace_back("compiled");
    }
    return codes;
}

const mdux::spec::Register noticesAndFrames{
    "A Toast over its product's frame, or on a modal layer, is refused",
    "unit",
    [] {
        return scenario("medui-product-notice-frame", [](mdux::spec::Checks& checks) {
            checks.expect(noticeCodes(0, false) == std::vector<std::string>{"compiled"}, "a frame clear of the notice region compiles");
            checks.expect(noticeCodes(400, false) == std::vector<std::string>{"MDUX-X045"}, "a frame control in the notice region");
            checks.expect(noticeCodes(0, true) == std::vector<std::string>{"MDUX-X045"}, "a notice region on a layer");
        });
    }};

const mdux::spec::Register menuEdges{
    "Every menu target is an edge of the graph, and the graph lists what each menu reaches",
    "unit",
    [] {
        return scenario("medui-product-menus", [](mdux::spec::Checks& checks) {
            const auto [codes, json] = menuCodes("trend");
            checks.expect(codes == std::vector<std::string>{"compiled"}, "a menu whose targets are screens compiles, without a requirement");
            checks.expect(json.contains("\"menus\"") && json.contains("\"reachable\"") && json.contains("\"traceOptional\""),
                          "the artifact lists the screens reachable from the menu");
            const auto refused = menuCodes("nowhere").first;
            checks.expect(std::ranges::find(refused, "MDUX-X042") != refused.end(), "a target the graph does not contain");
        });
    }};

/// A layer holding one dialog, `top` pixels down, with the same home screen as `layerCodes()`.
[[nodiscard]] std::string dialogBytes(std::string_view id, std::int32_t top) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id      = "ask",
                                                                 .bounds  = {.x = 0, .y = top, .width = 360, .height = 160},
                                                                 .payload = ms::DialogSpec{.kind        = ms::DialogKind::Dialog,
                                                                                           .buttons     = ms::DialogButtons::OkCancel,
                                                                                           .titleKey    = "STR-GO",
                                                                                           .source      = "ask",
                                                                                           .requirement = "REQ-1"}}};
    return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
}

/// A product whose home opens `layer`, or whose second screen is it.
[[nodiscard]] std::vector<std::string> dialogCodes(std::int32_t top, bool asLayer) {
    std::map<std::string, std::string> files;
    const std::array                   open{Link{ms::NavigationAction::Show, "ask"}};
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const std::array<ms::CompiledNode, 2> home{
        ms::CompiledNode{.id = "go-0", .bounds = {.x = 0, .y = 400, .width = 96, .height = 48}, .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = {.action = open[0].action, .target = open[0].target}}},
        ms::CompiledNode{.id = "halt", .bounds = {.x = 0, .y = 0, .width = 96, .height = 48}, .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .labelKey = "STR-GO", .colorToken = "Theme.Colors.Fault", .onPress = ms::SystemEvent::TriggerHalt}}};
    files["home.json"] = tools::writePackage(ms::ScreenPackage{.id = "home", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = home, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    files["ask.json"]  = dialogBytes("ask", top);
    const std::string recipe = asLayer ? "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"ask.json\"]\nterminal = []\n"
                                       : "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\", \"ask.json\"]\nterminal = [\"ask\"]\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        std::vector<cli::Diagnostic> read;
        const auto                   product = tools::readProduct(outputs->productJson, "product.json", read);
        codes.push_back(product.has_value() && product->package().consistent() && outputs->productJson.contains("Back") ? "compiled" : "unreadable");
    }
    return codes;
}

/// The critical button of `layerCodes()` is replaced here by a `ConfirmAction` on the frame, over which a layer opens.
[[nodiscard]] std::vector<std::string> confirmFrameCodes(std::int32_t layerTop) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const std::array        close{Link{ms::NavigationAction::Back, ""}};
    const std::array        open{Link{ms::NavigationAction::Show, "sheet"}};
    const std::array<ms::CompiledNode, 1> shell{ms::CompiledNode{
        .id      = "halt",
        .bounds  = {.x = 0, .y = 0, .width = 300, .height = 80},
        .payload = ms::ConfirmSpec{.requirement = "REQ-1", .labelKey = "STR-GO", .colorToken = "Theme.Colors.Fault", .onPress = ms::SystemEvent::TriggerHalt, .mode = ms::ConfirmMode::HoldToConfirm, .holdMs = 2000}}};
    const std::map<std::string, std::string> files{
        {"home.json", screenBytes("home", open, 200)},
        {"sheet.json", screenBytes("sheet", close, layerTop)},
        {"shell.json", tools::writePackage(ms::ScreenPackage{.id = "shell", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = shell, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}})}};
    const std::string recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"sheet.json\"]\nframe = \"shell.json\"\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto content = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{content.begin(), content.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.emplace_back("compiled");
    }
    return codes;
}

const mdux::spec::Register confirmsAndLayers{
    "A frame's ConfirmAction is never covered by a modal layer",
    "unit",
    [] {
        return scenario("medui-product-confirm-frame", [](mdux::spec::Checks& checks) {
            checks.expect(confirmFrameCodes(200) == std::vector<std::string>{"compiled"}, "a layer clear of it compiles");
            const auto covered = confirmFrameCodes(40);
            checks.expect(std::ranges::find(covered, std::string{"MDUX-X025"}) != covered.end() && std::ranges::find(covered, std::string{"compiled"}) == covered.end(),
                          "a layer over it is refused");
        });
    }};

const mdux::spec::Register dialogLayers{
    "A dialog is a layer that closes on an answer, and is refused as a screen or over a reserved region",
    "unit",
    [] {
        return scenario("medui-product-dialogs", [](mdux::spec::Checks& checks) {
            const auto is = [](const std::vector<std::string>& codes, std::string_view code) {
                return std::ranges::find(codes, code) != codes.end();
            };
            checks.expect(is(dialogCodes(200, true), "compiled"), "a dialog layer compiles, its answers a way back");
            checks.expect(is(dialogCodes(200, false), "MDUX-X033"), "a dialog outside a layer is refused");
            checks.expect(is(dialogCodes(40, true), "MDUX-X025"), "one over the critical button is refused");
        });
    }};

/// A product whose home holds an alarm banner `top` pixels down and opens a layer at the top of the surface.
[[nodiscard]] std::vector<std::string> alarmCodes(std::int32_t top) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    static constexpr std::array<std::string_view, 1> messages{"STR-A"};
    const std::array<ms::CompiledNode, 2> home{
        ms::CompiledNode{.id = "go-0", .bounds = {.x = 0, .y = 400, .width = 96, .height = 48}, .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = {.action = ms::NavigationAction::Show, .target = "notice"}}},
        ms::CompiledNode{.id = "alarm", .bounds = {.x = 0, .y = top, .width = 400, .height = 40}, .payload = ms::AlarmSpec{.kind = ms::AlarmKind::Banner, .requirement = "REQ-1", .source = "a", .messageKeys = messages, .maxRows = 1}}};
    std::map<std::string, std::string> files;
    files["home.json"]   = tools::writePackage(ms::ScreenPackage{.id = "home", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = home, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    const std::array back{Link{ms::NavigationAction::Back}};
    files["notice.json"] = screenBytes("notice", back, 40);
    const std::string              recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"notice.json\"]\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    (void)tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string> codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    return codes;
}

const mdux::spec::Register alarmLayers{
    "A modal layer may not cover an alarm region",
    "unit",
    [] {
        return scenario("medui-product-alarms", [](mdux::spec::Checks& checks) {
            checks.expect(alarmCodes(200).empty(), "a layer clear of the alarm region compiles");
            const auto covered = alarmCodes(40);
            checks.expect(std::ranges::find(covered, "MDUX-X034") != covered.end(), "one over it is refused as an occluded alarm");
        });
    }};

const mdux::spec::Register layering{
    "A layer is refused over a reserved region, without a way to close and a pager outside the screens",
    "unit",
    [] {
        return scenario("medui-product-layers", [](mdux::spec::Checks& checks) {
            using enum ms::NavigationAction;
            const auto is = [](const std::vector<std::string>& codes, std::string_view code) { return codes == std::vector<std::string>{std::string{code}}; };
            checks.expect(is(layerCodes(300, {{Back}}), "compiled"), "a layer clear of the critical button compiles");
            checks.expect(is(layerCodes(40, {{Back}}), "MDUX-X025"), "one over it is refused, its margin included");
            checks.expect(is(layerCodes(300, {{Unspecified}}), "MDUX-X024"), "a layer with no way to close");
            checks.expect(is(layerCodes(300, {{Next}}), "MDUX-X022"), "a layer does not step through the screens");
            checks.expect(is(layerCodes(300, {{Back}}, "pagers = [\"data\"]\n[data]\nscreens = [\"home\", \"nowhere\"]\n"), "MDUX-X022"),
                          "a pager over a screen the product does not hold");
        });
    }};

/// A product over `home` (screens by name) with `extra` recipe lines; `table-panel` is served from the tree.
[[nodiscard]] std::vector<std::string> motionCodes(std::map<std::string, std::string> files, std::string_view screens, std::string_view extra = "", std::string_view terminal = "") {
    std::ifstream stream{std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/table-panel/package.json", std::ios::binary};
    files["table.json"] = std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    const std::string recipe = std::format("[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [{}]\nterminal = [{}]\n{}", screens, terminal, extra);
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto bytes = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.push_back("compiled");
    }
    return codes;
}

/// A screen with one button to `target`, which fades if `fades`, beside a CriticalButton if `halt`.
[[nodiscard]] std::string movingScreen(std::string_view id, ms::NavigationAction action, std::string_view target, bool fades, bool halt) {
    ms::NavigationSpec navigation{.action = action, .target = target};
    if (fades) {
        navigation.transition = {.kind = ms::TransitionKind::Fade, .durationMs = 200, .easing = ms::Easing::EaseInOut};
    }
    std::vector<ms::CompiledNode> nodes{
        {.id = "go-0", .bounds = {.x = 0, .y = 200, .width = 96, .height = 48}, .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1", .navigation = navigation}}};
    if (halt) {
        nodes.push_back({.id = "halt", .bounds = {.x = 0, .y = 0, .width = 96, .height = 48}, .payload = ms::CriticalButtonSpec{.requirement = "REQ-1", .labelKey = "STR-GO", .colorToken = "Theme.Colors.Fault", .onPress = ms::SystemEvent::TriggerHalt}});
    }
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
}

const mdux::spec::Register transitionsAndCriticalButtons{
    "No transition is declared where a CriticalButton can be on screen",
    "unit",
    [] {
        return scenario("medui-product-critical-motion", [](mdux::spec::Checks& checks) {
            using enum ms::NavigationAction;
            const std::vector<std::string> refused{"MDUX-X037"};
            const std::vector<std::string> accepted{"compiled"};
            constexpr std::string_view     pair  = "\"home.json\", \"away.json\"";
            const auto                     two   = [&](bool outFades, bool backFades, bool haltHome, bool haltAway) {
                return motionCodes({{"home.json", movingScreen("home", Show, "away", outFades, haltHome)},
                                    {"away.json", movingScreen("away", Show, "home", backFades, haltAway)}},
                                   pair);
            };
            checks.expect(two(true, true, false, false) == accepted, "screens without a critical button fade");
            checks.expect(two(false, false, true, true) == accepted, "critical screens without a fade compile");
            checks.expect(two(true, false, false, true) == refused, "a change into a critical screen");
            checks.expect(two(true, false, true, false) == refused, "a change out of one");
            checks.expect(motionCodes({{"home.json", movingScreen("home", Next, "", true, false)},
                                       {"away.json", movingScreen("away", Previous, "", false, true)}},
                                      pair)
                              == refused,
                          "Next names no screen, so every critical screen counts");
            // The table panel's own nodes fade, and a frame with a critical button is on screen with them.
            const std::string frame = movingScreen("shell", Show, "table-panel", false, true);
            checks.expect(motionCodes({{"home.json", movingScreen("home", Show, "table-panel", false, false)}, {"shell.json", frame}},
                                      "\"home.json\", \"table.json\"",
                                      "frame = \"shell.json\"\n",
                                      "\"table-panel\"")
                              == refused,
                          "a node that moves under a critical frame");
            const std::string plain = movingScreen("home", Show, "away", false, false);
            const std::string other = movingScreen("away", Show, "home", false, true);
            checks.expect(motionCodes({{"home.json", plain}, {"away.json", other}},
                                      pair,
                                      "pagers = [\"data\"]\n[data]\nscreens = [\"home\", \"away\"]\ntransition = \"Fade\"\ndurationMs = 200\neasing = \"EaseInOut\"\n")
                              == refused,
                          "a pager that fades over a critical page");
            const std::string layer = movingScreen("notice", Back, "", false, true);
            checks.expect(motionCodes({{"home.json", movingScreen("home", Show, "notice", true, false)}, {"notice.json", layer}},
                                      "\"home.json\"",
                                      "layers = [\"notice.json\"]\n")
                              == refused,
                          "a layer with a critical button that opens with a fade");
            checks.expect(motionCodes({{"home.json", movingScreen("home", Show, "notice", false, true)},
                                       {"away.json", movingScreen("away", Show, "home", false, false)},
                                       {"notice.json", movingScreen("notice", Show, "away", true, false)}},
                                      pair,
                                      "layers = [\"notice.json\"]\n")
                              == refused,
                          "a fade out of a layer, over a screen that holds a critical button");
            checks.expect(motionCodes({{"home.json", movingScreen("home", Next, "", true, false)},
                                       {"away.json", movingScreen("away", Show, "notice", false, false)},
                                       {"notice.json", movingScreen("notice", Show, "home", false, true)}},
                                      pair,
                                      "layers = [\"notice.json\"]\n")
                              == accepted,
                          "a critical button in a layer that Next cannot reach");
        });
    }};

/// A one-screen product, with a `ScreenLock` on the screen, on its frame, on both or on neither.
[[nodiscard]] std::vector<std::string> lockCodes(bool onScreen, bool onFrame) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const auto bytes = [](std::string_view id, std::int32_t top, bool locked) {
        std::vector<ms::CompiledNode> nodes{{.id = "ground", .bounds = {.x = 400, .y = top, .width = 96, .height = 48}, .payload = ms::PanelSpec{.colorToken = "Theme.Colors.Title"}}};
        if (locked) {
            nodes.push_back({.id      = "guard",
                             .bounds  = {.x = 0, .y = top, .width = 320, .height = 160},
                             .payload = ms::ScreenLockSpec{.requirement = "REQ-1",
                                                           .source      = "ui.lock",
                                                           .labelKey    = "STR-GO",
                                                           .mode        = ms::LockMode::Lock,
                                                           .unlock      = ms::UnlockGesture::HoldToUnlock,
                                                           .holdMs      = 2000}});
        }
        return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    };
    const std::map<std::string, std::string> files{{"home.json", bytes("home", 0, onScreen)}, {"shell.json", bytes("shell", 240, onFrame)}};
    const std::string recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nframe = \"shell.json\"\nterminal = [\"home\"]\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto content = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{content.begin(), content.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.emplace_back("compiled");
    }
    return codes;
}

/// A one-screen product whose screen holds a `ScreenLock` over (0, 0, 320, 160), and which opens a modal layer holding
/// a panel at `layerX`.
[[nodiscard]] std::vector<std::string> lockLayerCodes(std::int32_t layerX) {
    static const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};
    const auto bytes = [](std::string_view id, std::span<const ms::CompiledNode> nodes) {
        return tools::writePackage(ms::ScreenPackage{.id = id, .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 640, .surfaceHeight = 480, .approvedTextPackages = approvals, .nodes = nodes, .budget = {.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64}});
    };
    const std::array home{
        ms::CompiledNode{.id      = "open",
                         .bounds  = {.x = 0, .y = 300, .width = 96, .height = 48},
                         .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1",
                                                   .navigation = {.action = ms::NavigationAction::Show, .target = "sheet"}}},
        ms::CompiledNode{.id      = "guard",
                         .bounds  = {.x = 0, .y = 0, .width = 320, .height = 160},
                         .payload = ms::ScreenLockSpec{.requirement = "REQ-1", .source = "ui.lock", .labelKey = "STR-GO", .mode = ms::LockMode::Lock,
                                                       .unlock = ms::UnlockGesture::HoldToUnlock, .holdMs = 2000}}};
    const std::array sheet{
        ms::CompiledNode{.id = "ground", .bounds = {.x = layerX, .y = 0, .width = 96, .height = 48}, .payload = ms::PanelSpec{.colorToken = "Theme.Colors.Title"}},
        ms::CompiledNode{.id      = "close",
                         .bounds  = {.x = 400, .y = 300, .width = 96, .height = 48},
                         .payload = ms::ButtonSpec{.labelKey = "STR-GO", .colorToken = "Theme.Colors.Title", .source = "go", .requirement = "REQ-1",
                                                   .navigation = {.action = ms::NavigationAction::Back}}}};
    const std::map<std::string, std::string> files{{"home.json", bytes("home", home)}, {"sheet.json", bytes("sheet", sheet)}};
    const std::string recipe = "[package]\nid = \"p\"\n[product]\nstart = \"home\"\nscreens = [\"home.json\"]\nlayers = [\"sheet.json\"]\nterminal = []\n";
    const mdux::tools::InputReader reader = [&files](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        const auto found = files.find(path.filename().string());
        if (found == files.end()) {
            return std::nullopt;
        }
        const auto content = std::as_bytes(std::span{found->second});
        return std::vector<std::byte>{content.begin(), content.end()};
    };
    std::vector<cli::Diagnostic> diagnostics;
    const auto                   outputs = tools::compileProduct(recipe, "product.toml", ".", diagnostics, reader);
    std::vector<std::string>     codes;
    for (const cli::Diagnostic& diagnostic : diagnostics) {
        codes.push_back(diagnostic.code);
    }
    if (outputs.has_value()) {
        codes.emplace_back("compiled");
    }
    return codes;
}

const mdux::spec::Register aLayerLeavesALockShowing{
    "A modal layer may not cover the ScreenLock of the screen under it",
    "unit",
    [] {
        return scenario("medui-product-lock-layer", [](mdux::spec::Checks& checks) {
            checks.expect(lockLayerCodes(400) == std::vector<std::string>{"compiled"}, "a layer clear of the lock");
            checks.expect(lockLayerCodes(100) == std::vector<std::string>{"MDUX-X025"}, "a layer over it is a layer over a reserved region");
        });
    }};

const mdux::spec::Register oneLockAProduct{
    "A product holds one ScreenLock, on its frame or on its only screen",
    "unit",
    [] {
        return scenario("medui-product-one-lock", [](mdux::spec::Checks& checks) {
            const std::vector<std::string> accepted{"compiled"};
            const std::vector<std::string> refused{"MDUX-X064"};
            checks.expect(lockCodes(true, false) == accepted, "on the only screen");
            checks.expect(lockCodes(false, true) == accepted, "on the frame");
            checks.expect(lockCodes(true, true) == refused, "on both, which no binding can open together");
        });
    }};

}  // namespace
