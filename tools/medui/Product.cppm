// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — mdux.tools.medui.product
// Role: Compiles a product recipe: the closed set of screens, the navigation graph their controls declare, and the
//       refusals a graph can earn (#529).
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read ADR-059 and tests/medui/ProductTests.cpp. The input is the committed screen packages, not the sources: the
//      graph is checked over exactly the bytes a device is built from, and each is recorded by digest.

export module mdux.tools.medui.product;

import std;
import mdux.medui.navigation;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;

export namespace mdux::tools::medui {

/// What compiling a product produces.
struct ProductOutputs {
    std::string productJson;
    std::string reportJson;
    std::string productId;
    std::size_t screenCount{0};
    std::size_t edgeCount{0};
};

/// Whether a recipe is a product recipe (it has a `[product]` table) rather than a screen recipe.
[[nodiscard]] bool isProductRecipe(std::string_view text);

/// Compiles a product recipe. Diagnostics are appended; nothing is returned when any was.
[[nodiscard]] std::optional<ProductOutputs> compileProduct(std::string_view              recipeText,
                                                           std::string_view              recipePath,
                                                           const std::filesystem::path&  root,
                                                           std::vector<cli::Diagnostic>& diagnostics,
                                                           const mdux::tools::InputReader& reader = {});

[[nodiscard]] bool writeProduct(const ProductOutputs& outputs, const std::filesystem::path& outputDir, std::vector<cli::Diagnostic>& diagnostics);

[[nodiscard]] bool verifyProduct(const ProductOutputs&         outputs,
                                 const std::filesystem::path&  productPath,
                                 const std::filesystem::path&  reportPath,
                                 std::vector<cli::Diagnostic>& diagnostics);

/// A product read back from `product.json`, owning the strings a `ProductPackage` views.
class ProductDocument {
public:
    [[nodiscard]] mdux::medui::ProductPackage package() const noexcept;

    std::string                        id;
    std::string                        start;
    std::string                        frame;
    std::string                        role;  ///< the role every role variant of the product was compiled for, or empty (#550)
    std::vector<std::string>           screens;
    std::vector<std::pair<std::string, std::string>> digests;  ///< every screen, frame and layer: id, package sha256
    std::vector<std::array<std::string, 5>> edgeNames;  ///< from, nodeId, action, target, requirement
    std::vector<mdux::medui::TransitionSpec> transitions;
    std::vector<bool>                        traceOptional;

    struct PagerRow {
        std::string                   id;
        std::vector<std::string>      screens;
        mdux::medui::TransitionSpec   transition{};
        std::vector<std::string_view> views;
    };
    std::vector<std::pair<std::string, std::array<mdux::medui::NodeRect, 2>>> layerRows;  ///< screen, extent, mirrored
    std::vector<PagerRow>                                                     pagerRows;

    /// Rebuilds the views; call once after the members are set.
    void seal();

private:
    std::vector<std::string_view>             screenViews_;
    std::vector<mdux::medui::NavigationEdge> edges_;
    std::vector<mdux::medui::ModalLayer>     layers_;
    std::vector<mdux::medui::Pager>          pagers_;
};

/// Parses `product.json`; nothing, with a diagnostic, when it is not one.
[[nodiscard]] std::optional<ProductDocument> readProduct(std::string_view text, const std::string& file, std::vector<cli::Diagnostic>& diagnostics);

}  // namespace mdux::tools::medui
