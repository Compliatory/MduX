// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-16
//
// MduX — mdux.tools.medui.layout
// Role: Integer-only build-time layout resolution for `.medui` screens.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read ADR-011 on the Vertical/Row solver first. Output is one absolute rectangle per node in source order;
//      reordering entries shifts every downstream golden and package node index. An Image is held to
//      LayoutInputs::imageSizes (MEDUI-E055); an empty list silently checks nothing, so a caller must supply them.
//      A container refusal (MEDUI-E051) is reported at the container's component name, never at the child; a
//      ResolvedNode keeps its Overlay branches, which checkCoveredNodes() reads to order overlapping nodes.
//
// This host-only stage turns the parser's unresolved Vertical/Row tree into a flat sequence of
// absolute rectangles. It owns no device behavior: later compiler stages consume this result,
// while the governed runtime receives only emitted, already-resolved layout.

module;

export module mdux.tools.medui.layout;

import std;
import mdux.tools.cli;
import mdux.tools.medui.ast;

export namespace mdux::tools::medui {

/// The intrinsic pixel size of one baked image (MEDUI-DEC-015), keyed by the id `img("ID")` names.
struct ImageIntrinsicSize {
    std::string_view id;
    std::int64_t     width{0};
    std::int64_t     height{0};
};

/// Build-selected surface dimensions. A source-level `surface:` declaration, when present, must
/// agree with these values.
///
/// `imageSizes` is what the product knows about its baked images. An `Image` that names a listed id
/// must resolve to exactly that width and height, `Fill` included, or the result carries
/// `MEDUI-E055` at the `img` value. An image the list does not name is not checked here - an
/// unresolved id is `MEDUI-E035`, the analyzer's - and an empty list checks nothing, which is the
/// caller that has no baked sizes (a standalone file check) saying so.
struct LayoutInputs {
    std::int64_t                          surfaceWidth{0};
    std::int64_t                          surfaceHeight{0};
    std::span<const ImageIntrinsicSize>   imageSizes{};
};

/// An absolute rectangle in integer surface pixels.
struct LayoutRect {
    std::int64_t x{0};
    std::int64_t y{0};
    std::int64_t width{0};
    std::int64_t height{0};

    auto operator<=>(const LayoutRect&) const = default;
};

/**
 * @brief One flat compiled-layout entry.
 *
 * `source` is an owned copy, not a pointer into the input screen, so a result remains valid after
 * its AST is released. For an authored leaf, `id` and `component` match `source`. A Row background
 * is represented as a synthetic `Panel`: `source` is the originating Row and `id` is
 * `<row-id>-background`.
 */
struct ResolvedNode {
    std::string id;
    std::string component;
    LayoutRect  bounds{};
    ast::Node   source;
    bool        positioned{false};
    bool        synthetic{false};
    /// The `Overlay` children this node sits under, outermost first: each entry is an overlay's
    /// sequence number and the index of the child of it that contains the node. Two nodes under
    /// different children of one overlay may overlap, the later child painting over the earlier
    /// (MEDUI-DEC-011); an empty list means no overlay encloses the node.
    std::vector<std::pair<std::size_t, std::size_t>> overlays;
    /// For a synthetic background only: the index one past the last node inside its container, so
    /// the nodes after it and before this index are the container's descendants. Zero otherwise.
    std::size_t descendantsEnd{0};
    /// The ids of the `Dialog`, `Card`, `Tabs` and `Pager` nodes this node is inside, outermost first. Each
    /// draws a node of its own that lies under what it holds.
    std::vector<std::string> holders{};
    /// The `Tabs` or `Pager` this node is on a page of, and that child's index; empty outside one (#532).
    std::string pageOf{};
    std::size_t page{0};
};

/// Flat nodes and any diagnostic that prevented a complete layout. `nodes` is empty whenever a
/// diagnostic is present, so a caller cannot accidentally consume a partial screen.
struct LayoutResult {
    std::int64_t                              surfaceWidth{0};
    std::int64_t                              surfaceHeight{0};
    std::vector<ResolvedNode>                 nodes;
    std::vector<mdux::tools::cli::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept {
        return diagnostics.empty();
    }
};

/**
 * @brief Resolves a semantically-valid screen to flat absolute rectangles.
 *
 * The algorithm uses integer arithmetic only. Multiple `Fill` items receive equal integer shares;
 * an indivisible trailing remainder stays unused, matching the TrustSC reference behavior. Flow
 * overflow, a `Fill` that resolves to no space, containment failures, and positioned overlaps are
 * diagnostics; dimensions are never clamped.
 * Positioned nodes are removed from flow. Their coordinates are absolute surface coordinates;
 * top-level nodes must remain inside the padded content box, and Row children inside the Row's
 * already-resolved absolute band. A Row contributes one vertical flow item and its children are
 * resolved horizontally in the same single pass.
 *
 * `Column`, `Grid` and `Overlay` (A2-DRAFT-A6) nest and are solved the same way; `align`,
 * `distribute` and `valign` name logical edges, never left/right. Nodes inside one `Overlay` may
 * overlap; overlap elsewhere is a diagnostic.
 * The parser already rejects a Row under a Row and containers nested past four. Because the AST is
 * public and can be built directly, this function checks those invariants and throws
 * `std::logic_error` if a caller bypassed the parser. Other malformed-AST conditions are treated the same way: semantic analysis is a
 * required gate before layout.
 */
[[nodiscard]] LayoutResult resolveLayout(const ast::Screen& screen, std::string file, LayoutInputs inputs);

}  // namespace mdux::tools::medui
