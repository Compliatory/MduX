// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — tests/verify_ui
// Role: The composed-frame checks of a product (#529): each refusal over painted frames, and the committed gallery
//       passing while a product whose layer was widened over the screen is refused.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-014 What rendered-truth verification checks, and what it cannot
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read tools/verify/Composite.cpp first. The widened product keeps every screen digest, so only the frames can
//      refuse it; a host with no device reports that and nothing else.

import std;
import speclab;
import mdux.core.units;
import mdux.medui.schema;
import mdux.tools.verify.driver;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace vu = mdux::tools::verify;
namespace ms = mdux::medui;

using mdux::core::ColorRgba8;

constexpr ColorRgba8 ground{.r = 0, .g = 0, .b = 0, .a = 255};
constexpr ColorRgba8 ink{.r = 200, .g = 200, .b = 200, .a = 255};
constexpr ColorRgba8 over{.r = 90, .g = 20, .b = 20, .a = 255};

struct Picture {
    std::vector<ColorRgba8> pixels = std::vector<ColorRgba8>(64, ground);

    Picture& fill(ms::NodeRect rect, ColorRgba8 colour) {
        for (std::int32_t y = rect.y; y < rect.y + rect.height; ++y) {
            for (std::int32_t x = rect.x; x < rect.x + rect.width; ++x) {
                pixels[static_cast<std::size_t>(y * 8 + x)] = colour;
            }
        }
        return *this;
    }
    [[nodiscard]] vu::Raster raster() const {
        return {.pixels = pixels, .width = 8, .height = 8};
    }
};

constexpr ms::NodeRect control{.x = 0, .y = 0, .width = 2, .height = 2};
constexpr ms::NodeRect layer{.x = 3, .y = 3, .width = 4, .height = 4};

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("composed frames of a product", [] {})
        .When("they are compared with their parts", [] {})
        .Then("a part drawn over another is reported",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register layerRefusals{
    "A composed layer is refused when it changes the screen outside itself, lets it through or meets a reserved node",
    "unit",
    [] {
        return scenario("verify-composite-layer", [](mdux::spec::Checks& checks) {
            const Picture base  = Picture{}.fill(control, ink);
            const Picture alone = Picture{}.fill(layer, over);
            const Picture good  = Picture{}.fill(control, ink).fill(layer, over);
            const std::array<vu::ReservedRegion, 1> reserved{vu::ReservedRegion{.nodeId = "halt", .bounds = control}};
            const auto problems = [&](const Picture& composite, ms::NodeRect extent) {
                return vu::checkLayerComposite(base.raster(), composite.raster(), alone.raster(), extent, reserved).size();
            };
            checks.expect(problems(good, layer) == 0, "a layer clear of everything passes");
            checks.expect(problems(Picture{}.fill(layer, over), layer) == 1, "the screen beneath is missing outside it");
            checks.expect(problems(Picture{}.fill(control, ink), layer) == 1, "the layer is not drawn");
            checks.expect(problems(good, {.x = 0, .y = 0, .width = 7, .height = 7}) >= 1, "an extent over the reserved node");
        });
    }};

const mdux::spec::Register frameRefusals{
    "A screen composed with the frame is refused when either draws over the other",
    "unit",
    [] {
        return scenario("verify-composite-frame", [](mdux::spec::Checks& checks) {
            const std::array<ms::NodeRect, 1> frameNodes{control};
            const std::array<ms::NodeRect, 1> pageNodes{layer};
            const Picture                     frame = Picture{}.fill(control, ink);
            const Picture                     page  = Picture{}.fill(layer, over);
            const auto                        problems = [&](const Picture& composed) {
                return vu::checkFrameComposite(composed.raster(), frame.raster(), page.raster(), frameNodes, pageNodes).size();
            };
            checks.expect(problems(Picture{}.fill(control, ink).fill(layer, over)) == 0, "side by side");
            checks.expect(problems(Picture{}.fill(layer, over)) == 1, "the frame is not shown");
            checks.expect(problems(Picture{}.fill(control, ink)) == 1, "the page is not shown");
        });
    }};

const mdux::spec::Register galleryComposites{
    "The committed gallery composes cleanly and a layer widened over its screen is refused",
    "pixel",
    [] {
        return scenario("verify-composite-gallery", [](mdux::spec::Checks& checks) {
            const std::filesystem::path root = std::filesystem::path{MDUX_REPO_ROOT} / "generated";
            const vu::RunOptions        options{.artifactRoot = root, .diffImageDirectory = {}, .frameImageDirectory = {}, .themeId = {}};
            const vu::CompositeResult   committed = vu::runProduct(root / "product" / "gallery", options);
            if (committed.state == vu::RunState::NoRenderDevice) {
                return;  // this host cannot make the run; verify.product.gallery fails there
            }
            checks.expect(committed.state == vu::RunState::Passed && committed.compositions > 0, "the committed product holds");

            std::ifstream in{root / "product" / "gallery" / "product.json", std::ios::binary};
            std::string   text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
            const std::string_view member = "\"extent\"";
            const std::size_t      at     = text.find(member);
            const std::size_t      open   = text.find('{', at);
            const std::size_t      close  = text.find('}', open);
            checks.expect(at != std::string::npos && close != std::string::npos, "the product records a layer extent");
            text.replace(open, close - open + 1, R"({"height": 800, "width": 1280, "x": 0, "y": 0})");
            const std::filesystem::path widened = std::filesystem::current_path() / "composite-fixture" / "gallery";
            std::filesystem::create_directories(widened);
            std::ofstream{widened / "product.json", std::ios::binary} << text;
            const vu::CompositeResult refused = vu::runProduct(widened, options);
            checks.expect(refused.state == vu::RunState::ChecksFailed, "the widened layer is refused");
            checks.expect(std::ranges::any_of(refused.diagnostics,
                                              [](const auto& diagnostic) { return diagnostic.message.contains("reserved node 'halt'"); }),
                          "naming the covered CriticalButton");
        });
    }};

}  // namespace
