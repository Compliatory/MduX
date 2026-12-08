// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/verify_ui
// Role: BDD scenarios for the scan check of mdux-verify-ui (#493, VUI016): the frame of the committed marks scans
//       to their payloads, and an altered frame or another payload does not.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-048 Machine-readable marks from build-time encoding
// LLM: The frame is painted from the draw list's own quads, so it needs no device; the `verify.screen.mark-panel`
//      tests are the ones that scan a GPU frame. The negative cases are the point.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.medui.package;
import mdux.tools.verify.driver;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md = mdux::tools::medui;
namespace mv = mdux::verify;
namespace ms = mdux::medui;
namespace vu = mdux::tools::verify;
using mdux::core::ColorRgba8;
using speclab::core::Assertions;

[[nodiscard]] std::string committedPackage() {
    std::ifstream file{std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/mark-panel/package.json", std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

/// The whole screen's frame: every quad the runtime records, painted over the ground.
[[nodiscard]] std::vector<ColorRgba8> painted(const ms::ScreenPackage& screen) {
    std::vector<mdux::draw::UiVertex>    vertices(screen.budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(screen.budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(screen.budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, screen.budget);
    Assertions::require(list.has_value() && ms::render(screen, *list).has_value(), "the marks are drawn");
    const auto              width = static_cast<std::size_t>(screen.surfaceWidth);
    std::vector<ColorRgba8> frame(width * static_cast<std::size_t>(screen.surfaceHeight), ms::ThemeBinding{}.ground());
    const auto              all = list->vertices();
    for (std::size_t quad = 0; quad + 3 < all.size(); quad += 4) {
        float left = all[quad].x, right = all[quad].x, top = all[quad].y, bottom = all[quad].y;
        for (const mdux::draw::UiVertex& vertex : all.subspan(quad, 4)) {
            left   = std::min(left, vertex.x);
            right  = std::max(right, vertex.x);
            top    = std::min(top, vertex.y);
            bottom = std::max(bottom, vertex.y);
        }
        const std::uint32_t packed = all[quad].color;
        const ColorRgba8    colour{static_cast<std::uint8_t>(packed & 0xFFU),
                                static_cast<std::uint8_t>((packed >> 8U) & 0xFFU),
                                static_cast<std::uint8_t>((packed >> 16U) & 0xFFU),
                                static_cast<std::uint8_t>((packed >> 24U) & 0xFFU)};
        for (int y = static_cast<int>(top); y < static_cast<int>(bottom); ++y) {
            for (int x = static_cast<int>(left); x < static_cast<int>(right); ++x) {
                frame[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)] = colour;
            }
        }
    }
    return frame;
}

[[nodiscard]] std::optional<std::string> scan(const std::vector<ColorRgba8>& frame,
                                              const ms::ScreenPackage&       screen,
                                              const ms::NodeRect&            bounds,
                                              const ms::MarkSpec&            mark) {
    const auto view = mv::FramebufferView::createPacked(frame, screen.surfaceWidth, screen.surfaceHeight);
    Assertions::require(view.has_value(), "the frame is a framebuffer");
    return vu::scanMark(*view, bounds, mark);
}

const mdux::spec::Register markFrames{
    "The frame of each committed mark scans to its payload, and an altered frame or payload does not (#493)",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-mark-scan")
            .Given("the committed mark-panel screen painted from its own draw list", [] {})
            .When("each mark is scanned, as drawn and altered", [] {})
            .Then("only the faithful frame reads as the payload", [] {
                mdux::spec::Checks checks;
                const auto         read = md::readPackage(committedPackage(), "package.json");
                Assertions::require(read.ok(), "the committed package reads");
                const ms::ScreenPackage       screen = read.document.package();
                const std::vector<ColorRgba8> frame  = painted(screen);
                const auto                    width  = static_cast<std::size_t>(screen.surfaceWidth);
                std::size_t                   marks  = 0;
                for (const ms::CompiledNode& node : screen.nodes) {
                    const auto* mark = std::get_if<ms::MarkSpec>(&node.payload);
                    if (mark == nullptr) {
                        continue;
                    }
                    ++marks;
                    const auto found = scan(frame, screen, node.bounds, *mark);
                    checks.expect(!found.has_value(), std::format("{} scans: {}", node.id, found.value_or("")));

                    ms::MarkSpec other = *mark;
                    other.payload      = mark->symbology == ms::Symbology::GS1_128 ? "(01)09506000134352" : "ANOTHER-DEVICE";
                    checks.expect(scan(frame, screen, node.bounds, other).has_value(), std::format("{} does not read as another payload", node.id));

                    const ms::NodeRect run = ms::markRun(*mark, node.bounds, mark->modules[mark->modules.size() / 2]);
                    const auto         at  = static_cast<std::size_t>(run.y) * width + static_cast<std::size_t>(run.x);
                    auto               tinted = frame;
                    tinted[at]               = ColorRgba8{128, 128, 128, 255};
                    checks.expect(scan(tinted, screen, node.bounds, *mark).has_value(), std::format("{} refuses a tinted pixel", node.id));
                    auto erased = frame;
                    erased[at]  = ColorRgba8{255, 255, 255, 255};
                    checks.expect(scan(erased, screen, node.bounds, *mark).has_value(), std::format("{} refuses a missing pixel", node.id));

                    // A strip of paper painted across the top or the bottom of the node.
                    for (const mdux::core::Px from : {mdux::core::Px{0}, node.bounds.height - node.bounds.height / 3}) {
                        auto clipped = frame;
                        for (mdux::core::Px y = from; y < from + node.bounds.height / 3; ++y) {
                            const auto row = static_cast<std::size_t>(node.bounds.y + y) * width + static_cast<std::size_t>(node.bounds.x);
                            std::fill_n(clipped.begin() + static_cast<std::ptrdiff_t>(row), node.bounds.width, ColorRgba8{255, 255, 255, 255});
                        }
                        checks.expect(scan(clipped, screen, node.bounds, *mark).has_value(), std::format("{} refuses a clipped mark", node.id));
                    }
                }
                checks.expect(marks == 3, "one QR symbol and two barcodes are committed");

                const ms::CompiledNode* serial = screen.find("serial");
                Assertions::require(serial != nullptr, "the serial barcode");
                ms::MarkSpec asGs1 = std::get<ms::MarkSpec>(serial->payload);
                asGs1.symbology    = ms::Symbology::GS1_128;
                checks.expect(scan(frame, screen, serial->bounds, asGs1).has_value(), "a plain Code 128 does not pass for GS1-128");
                checks.raise();
            })
            .Execute();
    }};

}  // namespace
