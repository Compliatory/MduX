// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the governed half of `QrCode` and `Barcode`: validation and drawing (#493).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-048 Machine-readable marks from build-time encoding
// LLM: The runtime holds no encoder, so these use hand-written runs; what a grid encodes is the host tools' test.
//      A mark must be dark on light whatever the theme, with the paper over the whole node.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<ms::IconRect, 2> runs{ms::IconRect{.x = 0, .y = 0, .width = 7, .height = 1}, ms::IconRect{.x = 20, .y = 20, .width = 1, .height = 1}};

[[nodiscard]] constexpr ms::MarkSpec qr() {
    return {.kind = ms::MarkKind::QrCode, .correction = ms::QrCorrection::M, .payload = "A", .columns = 21, .rows = 21, .modulePixels = 2, .modules = runs};
}

[[nodiscard]] mdux::core::ResultVoid<ms::SchemaError> validated(const ms::MarkSpec& mark, ms::NodeRect bounds = {0, 0, 60, 58}) {
    const std::array        nodes{ms::CompiledNode{.id = "mark", .bounds = bounds, .payload = mark}};
    const ms::ScreenPackage screen{.id = "probe", .surfaceWidth = 100, .surfaceHeight = 100, .nodes = nodes, .budget = {64, 96, 4}};
    return screen.validate();
}

}  // namespace

const mdux::spec::Register markSchema{"A mark whose kind, grid, runs or module size disagree is refused (#493)", "evidence-unit", [] {
    return speclab::Test("medui-mark-schema")
        .Given("marks each wrong in one way", [] {})
        .When("the screen is validated", [] {})
        .Then("each is refused with its reason", [] {
            mdux::spec::Checks checks;
            checks.expect(validated(qr()).has_value(), "the sound mark validates");
            const auto refused = [&](ms::MarkSpec mark, ms::SchemaError error, std::string_view why, ms::NodeRect bounds = {0, 0, 60, 58}) {
                const auto result = validated(mark, bounds);
                checks.expect(!result.has_value() && result.error() == error, why);
            };
            ms::MarkSpec wrong = qr();
            wrong.columns = wrong.rows = 22;
            refused(wrong, ms::SchemaError::MarkInconsistent, "a side that is no QR version");
            wrong           = qr();
            wrong.symbology = ms::Symbology::Code128;
            refused(wrong, ms::SchemaError::MarkInconsistent, "a QR symbol naming a symbology");
            wrong            = qr();
            wrong.correction = ms::QrCorrection::Unspecified;
            refused(wrong, ms::SchemaError::UnspecifiedNamedValue, "a QR symbol with no correction level");
            wrong            = qr();
            wrong.correction = static_cast<ms::QrCorrection>(9);
            refused(wrong, ms::SchemaError::NamedValueOutOfRange, "a correction level outside the set");
            wrong           = qr();
            wrong.kind      = ms::MarkKind::Barcode;
            wrong.symbology = static_cast<ms::Symbology>(9);
            refused(wrong, ms::SchemaError::NamedValueOutOfRange, "a symbology outside the set");
            wrong         = qr();
            wrong.modules = {};
            refused(wrong, ms::SchemaError::MarkGeometryOutsideGrid, "no dark module");
            static constexpr std::array<ms::IconRect, 1> outside{ms::IconRect{.x = 15, .y = 0, .width = 7, .height = 1}};
            wrong         = qr();
            wrong.modules = outside;
            refused(wrong, ms::SchemaError::MarkGeometryOutsideGrid, "a run past the grid");
            wrong              = qr();
            wrong.modulePixels = 0;
            refused(wrong, ms::SchemaError::MarkTooSmall, "no pixel per module");
            refused(qr(), ms::SchemaError::MarkTooSmall, "a node one pixel short of the quiet zone", {0, 0, 57, 58});
            checks.expect(!ms::layerMayCover(ms::NodePayload{qr()}), "and an open list may not cover a mark");
            checks.raise();
        })
        .Execute();
}};

const mdux::spec::Register markDraws{"A mark draws its paper over the node and one quad per run, dark on light (#493)", "evidence-unit", [] {
    return speclab::Test("medui-mark-draws")
        .Given("a QR mark at two pixels a module in a 60 by 58 node", [] {})
        .When("the screen is rendered", [] {})
        .Then("the quads are the paper and the runs, where the schema places them", [] {
            mdux::spec::Checks               checks;
            static constexpr std::array      nodes{ms::CompiledNode{.id = "mark", .bounds = {4, 2, 60, 58}, .payload = qr()}};
            static constexpr ms::ScreenPackage screen{.id = "probe", .surfaceWidth = 100, .surfaceHeight = 100, .nodes = nodes, .budget = {64, 96, 4}};
            std::array<mdux::draw::UiVertex, 64>   vertices{};
            std::array<mdux::draw::Index, 96>      indices{};
            std::array<mdux::draw::DrawCommand, 4> commands{};
            auto list = mdux::draw::DrawList::create(vertices, indices, commands, screen.budget);
            speclab::core::Assertions::require(list.has_value() && ms::render(screen, *list).has_value(), "it renders");
            const auto drawn = list->vertices();
            checks.expect(drawn.size() == ms::markCost(qr()).vertices, "the declared cost is the recorded one");
            const auto box = [&](std::size_t quad) {
                const auto four = drawn.subspan(quad * 4, 4);
                const auto [left, right] = std::ranges::minmax(four, {}, &mdux::draw::UiVertex::x);
                const auto [top, bottom] = std::ranges::minmax(four, {}, &mdux::draw::UiVertex::y);
                return std::array{static_cast<int>(left.x), static_cast<int>(top.y), static_cast<int>(right.x), static_cast<int>(bottom.y), static_cast<int>(four[0].color == 0xFFFFFFFFU)};
            };
            speclab::core::Assertions::require(drawn.size() == 12, "three quads");
            checks.expect(box(0) == std::array{4, 2, 64, 60, 1}, "white paper over the node");
            // The grid is 42 pixels, centred: 13, 10.
            checks.expect(box(1) == std::array{13, 10, 27, 12, 0}, "a seven-module run at the corner of the grid");
            checks.expect(box(2) == std::array{53, 50, 55, 52, 0}, "and the last module");
            checks.expect(drawn[4].color == 0xFF000000U, "in opaque black");
            checks.raise();
        })
        .Execute();
}};
