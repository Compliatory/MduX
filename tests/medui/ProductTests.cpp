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

/// A screen of one button per link, as committed bytes.
[[nodiscard]] std::string screenBytes(std::string_view id, std::span<const Link> links) {
    static constexpr std::array<std::string_view, 4> ids{"go-0", "go-1", "go-2", "go-3"};
    std::vector<ms::CompiledNode>                    nodes;
    for (std::size_t index = 0; index < links.size(); ++index) {
        nodes.push_back({.id      = ids[index],
                         .bounds  = {.x = static_cast<std::int32_t>(index) * 100, .y = 0, .width = 96, .height = 48},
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

}  // namespace
