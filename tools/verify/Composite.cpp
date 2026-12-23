// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.verify.driver
// Role: The composed-frame checks of a product (#529): every modal layer over every screen it opens from, and every
//       screen with the frame.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-059 Screens, layers and navigation
// LLM: Read the declarations at the end of Driver.cppm and ADR-059 first. A screen that cannot be drawn is a run that failed, never a composition skipped.

module;

#include <vulkan/vulkan.h>

#include <algorithm>

#include <cstdint>
#include <string>
#include <vector>

#include "HeadlessDevice.hpp"

module mdux.tools.verify.driver;

import std;
import mdux.core.units;
import mdux.draw;
import mdux.medui.navigation;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.render.offscreen;
import mdux.render.vulkan;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.medui.package;
import mdux.tools.medui.product;
import mdux.tools.verify.artifacts;

namespace mdux::tools::verify {
namespace {

namespace cli = mdux::tools::cli;
namespace ms  = mdux::medui;

void report(std::vector<cli::Diagnostic>& diagnostics, const std::filesystem::path& file, std::string code, std::string message) {
    diagnostics.push_back(cli::Diagnostic{.file     = file.generic_string(),
                                          .line     = 0,
                                          .code     = std::move(code),
                                          .severity = cli::Severity::Error,
                                          .message  = std::move(message),
                                          .fixHint  = {}});
}

[[nodiscard]] bool inside(const ms::NodeRect& rect, std::int32_t x, std::int32_t y) noexcept {
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}

/// The first pixel where `a` and `b` differ among those `where` admits.
template <typename Where>
[[nodiscard]] std::optional<std::string> difference(const Raster& a, const Raster& b, Where&& where) {
    if (a.width != b.width || a.height != b.height || a.pixels.size() != b.pixels.size()
        || a.pixels.size() != static_cast<std::size_t>(a.width) * static_cast<std::size_t>(a.height)) {
        return "the two frames do not have one size";
    }
    for (std::int32_t y = 0; y < a.height; ++y) {
        for (std::int32_t x = 0; x < a.width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * static_cast<std::size_t>(a.width) + static_cast<std::size_t>(x);
            if (where(x, y) && !(a.pixels[at] == b.pixels[at])) {
                return std::format("first at ({}, {})", x, y);
            }
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool meets(const ms::NodeRect& a, const ms::NodeRect& b) noexcept {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

}  // namespace

std::vector<std::string> checkLayerComposite(Raster base, Raster composite, Raster alone, ms::NodeRect extent, std::span<const ReservedRegion> reserved) {
    std::vector<std::string> problems;
    if (const auto at = difference(base, composite, [&](std::int32_t x, std::int32_t y) { return !inside(extent, x, y); })) {
        problems.push_back("the screen beneath is not drawn unchanged outside the layer, " + *at);
    }
    if (const auto at = difference(alone, composite, [&](std::int32_t x, std::int32_t y) { return inside(extent, x, y); })) {
        problems.push_back("the layer does not hide what is beneath it inside its extent, " + *at);
    }
    for (const ReservedRegion& region : reserved) {
        if (meets(extent, region.bounds)) {
            problems.push_back(std::format("the layer covers the reserved node '{}'", region.nodeId));
        }
    }
    return problems;
}

std::vector<std::string> checkFrameComposite(Raster composed, Raster frame, Raster screen, std::span<const ms::NodeRect> frameNodes,
                                             std::span<const ms::NodeRect> screenNodes) {
    std::vector<std::string> problems;
    const auto               within = [](std::span<const ms::NodeRect> rects) {
        return [rects](std::int32_t x, std::int32_t y) {
            return std::ranges::any_of(rects, [x, y](const ms::NodeRect& rect) { return inside(rect, x, y); });
        };
    };
    if (const auto at = difference(frame, composed, within(frameNodes))) {
        problems.push_back("the screen draws over the frame, " + *at);
    }
    if (const auto at = difference(screen, composed, within(screenNodes))) {
        problems.push_back("the frame draws over the screen, " + *at);
    }
    return problems;
}

namespace {

/// One screen of the product, arranged for the direction run, with what it is drawn with.
struct Loaded {
    std::string                                       text{};
    mdux::tools::medui::PackageReadResult             read{};
    ms::ScreenPackage                                 screen{};
    std::vector<LocaleAssets> locales{};  ///< every approved locale, in the screen's order (#557)
    std::optional<ImageAssets>                        image{};
    ms::ThemeBinding                                  theme{};
};

struct Layer {
    mdux::render::UiRenderer*   renderer{nullptr};
    const mdux::draw::DrawList* list{nullptr};
};

struct Recording {
    std::span<const Layer> layers{};
    bool                   failed{false};
};

void record(VkCommandBuffer commandBuffer, void* context) {
    auto& recording = *static_cast<Recording*>(context);
    for (const Layer& layer : recording.layers) {
        if (!layer.list->commands().empty() && !layer.renderer->record(commandBuffer, *layer.list).has_value()) {
            recording.failed = true;
        }
    }
}

/// A screen's draw list and renderer for one locale.
struct Drawn {
    std::vector<mdux::draw::UiVertex>      vertices{};
    std::vector<mdux::draw::Index>         indices{};
    std::vector<mdux::draw::DrawCommand>   commands{};
    std::optional<mdux::draw::DrawList>    list{};
    std::optional<mdux::render::UiRenderer> renderer{};
};

}  // namespace

CompositeResult runProduct(const std::filesystem::path& productDirectory, const RunOptions& options) {
    namespace mt = mdux::tools::medui;
    CompositeResult                  result;
    const std::filesystem::path&     root = options.artifactRoot;
    const std::filesystem::path      path = productDirectory / "product.json";
    const auto                       text = readText(path);
    if (!text) {
        report(result.diagnostics, path, "VUI019", "cannot read product.json");
        return result;
    }
    const auto document = mt::readProduct(*text, path.generic_string(), result.diagnostics);
    if (!document) {
        return result;
    }
    const ms::ProductPackage product  = document->package();
    const bool               mirrored = options.direction == ms::LayoutDirection::RightToLeft;

    auto shader = loadShader(root, result.diagnostics);
    if (!shader) {
        return result;
    }

    // Every screen the product records, held to its digest.
    std::map<std::string, std::unique_ptr<Loaded>, std::less<>> screens;
    for (const auto& [id, digest] : document->digests) {
        const auto packagePath = root / "screen" / id / "package.json";
        auto       loaded      = std::make_unique<Loaded>();
        const auto bytes       = readText(packagePath);
        if (!bytes || hexDigest(*bytes) != digest) {
            report(result.diagnostics, packagePath, "VUI019", "the screen package is not the one the product records");
            return result;
        }
        loaded->text = *bytes;
        loaded->read = mt::readPackage(loaded->text, packagePath.generic_string());
        if (!loaded->read.ok()) {
            result.diagnostics.insert(result.diagnostics.end(), loaded->read.diagnostics.begin(), loaded->read.diagnostics.end());
            return result;
        }
        const auto arranged = loaded->read.document.package().variant(options.direction);
        if (!arranged.has_value()) {
            report(result.diagnostics, packagePath, "VUI019", "the screen carries no arrangement for the requested direction");
            return result;
        }
        loaded->screen = *arranged;
        // ADR-063: pixels are what is checked here, and no state is bound.
        loaded->screen.requiresStatedQuality = false;
        // ADR-094, for the same reason: no host's snapshot is bound here.
        loaded->screen.requiredSlots = {};
        {
            auto assets = loadLocales(loaded->screen, root, result.diagnostics);
            if (!assets) {
                return result;
            }
            loaded->locales = std::move(*assets);
        }
        if (!loaded->screen.approvedImagePackages.empty()) {
            loaded->image = loadImage(loaded->screen.approvedImagePackages.front(), root, result.diagnostics);
            if (!loaded->image) {
                return result;
            }
        }
        if (!options.themeId.empty()) {
            std::vector<mdux::theme::ThemePackage> packages;
            std::optional<std::uint32_t>           selected;
            for (const auto& approval : loaded->screen.approvedThemes) {
                const auto themePath = root / "theme" / std::string{approval.id} / "package.json";
                const auto themeText = readText(themePath);
                auto       package   = themeText ? mdux::theme::ThemePackage::parse(*themeText) : decltype(mdux::theme::ThemePackage::parse(""))::value_type{};
                if (!themeText || !package.has_value()) {
                    report(result.diagnostics, themePath, "VUI012", "cannot read an approved theme package");
                    return result;
                }
                if (approval.id == options.themeId) {
                    selected = static_cast<std::uint32_t>(packages.size());
                }
                packages.push_back(std::move(*package));
            }
            auto made = selected.has_value() ? std::optional{ms::ThemeBinding::create(loaded->screen, packages, *selected)} : std::nullopt;
            if (!made.has_value() || !made->has_value()) {
                report(result.diagnostics, packagePath, "VUI012", "the screen does not approve a theme named '" + options.themeId + "'");
                return result;
            }
            loaded->theme = std::move(**made);
        }
        screens.emplace(id, std::move(loaded));
    }

    const auto find = [&screens](std::string_view id) -> Loaded* {
        const auto found = screens.find(id);
        return found == screens.end() ? nullptr : found->second.get();
    };
    Loaded* const frame = product.frame.empty() ? nullptr : find(product.frame);
    if (!product.frame.empty() && frame == nullptr) {
        report(result.diagnostics, path, "VUI019", "the product records no digest for its frame");
        return result;
    }
    Loaded* const first = find(product.start);
    if (first == nullptr) {
        report(result.diagnostics, path, "VUI019", "the product records no digest for its start screen");
        return result;
    }

    HeadlessDevice device;
    if (!device.available()) {
        report(result.diagnostics, path, "VUI008", "verification run could not be made: " + std::string{device.reason()});
        result.state = RunState::NoRenderDevice;
        return result;
    }
    const mdux::core::Extent2D extent{.width = first->screen.surfaceWidth, .height = first->screen.surfaceHeight};
    auto                       target = mdux::render::OffscreenTarget::create(device.device(), device.physicalDevice(), extent, device.family());
    if (!target.has_value()) {
        report(result.diagnostics, path, "VUI008", "verification run could not create its offscreen target");
        return result;
    }
    const mdux::render::VulkanRenderContext context{.device           = device.device(),
                                                    .physicalDevice   = device.physicalDevice(),
                                                    .renderPass       = target->renderPass(),
                                                    .subpass          = 0,
                                                    .queue            = device.queue(),
                                                    .queueFamilyIndex = device.family(),
                                                    .viewport         = extent};

    // `layer` draws the opaque ground first, as a modal layer does (ADR-059).
    const auto draw = [&](Loaded& loaded, std::string_view locale, Drawn& out, const ms::ModalLayer* layer) -> bool {
        const auto& screen = loaded.screen;
        if (screen.surfaceWidth != extent.width || screen.surfaceHeight != extent.height) {
            report(result.diagnostics, path, "VUI019", "the product's screens do not share one surface");
            return false;
        }
        // A layer's list also holds the ground recorded before its screen.
        const mdux::draw::DrawBudget budget = layer != nullptr ? ms::layerBudget(screen.budget) : screen.budget;
        out.vertices.resize(budget.maxVertices);
        out.indices.resize(budget.maxIndices);
        out.commands.resize(budget.maxCommands);
        auto list = mdux::draw::DrawList::create(out.vertices, out.indices, out.commands, budget);
        if (!list.has_value()) {
            report(result.diagnostics, path, "VUI008", "cannot allocate a declared draw budget");
            return false;
        }
        out.list.emplace(std::move(*list));
        std::size_t selected = loaded.locales.size();
        if (!screen.approvedTextPackages.empty()) {
            const auto found = std::ranges::find(loaded.locales, locale, &LocaleAssets::locale);
            if (found == loaded.locales.end()) {
                report(result.diagnostics, path, "VUI019", std::format("screen '{}' approves no text for locale '{}'", screen.id, locale));
                return false;
            }
            selected = static_cast<std::size_t>(found - loaded.locales.begin());
        }
        ms::LocaleBinding words{};
        ms::ImageBinding  picture{};
        if (selected < loaded.locales.size()) {
            // The whole approved set, proved together, with the product's locale selected (ADR-091).
            auto made = bindLocales(screen, loaded.locales, selected);
            if (!made.has_value()) {
                report(result.diagnostics, path, "VUI008", std::format("authenticated locale binding became unavailable before render: {}", ms::describe(made.error())));
                return false;
            }
            words = std::move(*made);
        }
        if (loaded.image.has_value()) {
            auto made = ms::ImageBinding::create(screen, loaded.image->image, std::as_bytes(std::span{loaded.image->imageJson}), loaded.image->pixels);
            if (!made.has_value()) {
                report(result.diagnostics, path, "VUI008", "authenticated image binding became unavailable before render");
                return false;
            }
            picture = std::move(*made);
        }
        if (layer != nullptr) {
            const mdux::core::ColorRgba8 under = first->theme.ground();
            const mdux::core::ColorRgba8 edge{.r = static_cast<std::uint8_t>(255 - under.r),
                                              .g = static_cast<std::uint8_t>(255 - under.g),
                                              .b = static_cast<std::uint8_t>(255 - under.b),
                                              .a = 255};
            if (!ms::recordLayerGround(*out.list, mirrored ? layer->mirroredExtent : layer->extent, under, edge)) {
                report(result.diagnostics, path, "VUI008", "the layer's ground exceeds its screen's draw budget");
                return false;
            }
        }
        if (const auto drawn = ms::render(screen, *out.list, words, picture, {}, {}, {}, {}, {}, loaded.theme); !drawn.has_value()) {
            report(result.diagnostics, path, "VUI008",
                   std::format("screen runtime refused '{}': {}", screen.id, ms::describe(drawn.error())));
            return false;
        }
        const auto view   = shader->view();
        const LocaleAssets* const assets = selected < loaded.locales.size() ? &loaded.locales[selected] : nullptr;
        auto       renderer =
            assets != nullptr && loaded.image.has_value()
                ? mdux::render::UiRenderer::createWithAtlases(context, view, budget, assets->atlas, assets->font.atlas.width, assets->atlasRows,
                                                              loaded.image->pixels, loaded.image->image.width, loaded.image->image.height)
            : assets != nullptr ? mdux::render::UiRenderer::createWithCoverageAtlas(context, view, budget, assets->atlas, assets->font.atlas.width,
                                                                                    assets->atlasRows)
            : loaded.image.has_value()
                ? mdux::render::UiRenderer::createWithImageAtlas(context, view, budget, loaded.image->pixels, loaded.image->image.width,
                                                                 loaded.image->image.height)
                : mdux::render::UiRenderer::create(context, view, budget);
        if (!renderer.has_value()) {
            report(result.diagnostics, path, "VUI008", "verification renderer creation failed: " + std::string{mdux::render::describe(renderer.error())});
            return false;
        }
        out.renderer.emplace(std::move(*renderer));
        return true;
    };

    using Frame      = std::vector<mdux::core::ColorRgba8>;
    const auto shoot = [&](std::initializer_list<Drawn*> drawn) -> std::optional<Frame> {
        std::vector<Layer> layers;
        for (Drawn* const part : drawn) {
            if (part != nullptr) {
                layers.push_back({.renderer = &*part->renderer, .list = &*part->list});
            }
        }
        Recording recording{.layers = layers, .failed = false};
        auto      read = target->renderAndRead(device.queue(), first->theme.ground(), record, &recording);
        if (recording.failed || !read.has_value()) {
            report(result.diagnostics, path, "VUI008", "a composed frame could not be rendered and read back");
            return std::nullopt;
        }
        return Frame{read->begin(), read->end()};
    };
    const auto raster = [&](const Frame& frameImage) { return Raster{.pixels = frameImage, .width = extent.width, .height = extent.height}; };
    const auto rects  = [](const ms::ScreenPackage& screen) {
        std::vector<ms::NodeRect> out;
        for (const ms::CompiledNode& node : screen.nodes) {
            out.push_back(node.bounds);
        }
        return out;
    };

    // Every locale any composed screen approves: a screen without text takes part in all of them, and one that
    // lacks a locale another approves is refused when it is drawn, never skipped.
    std::vector<std::string> localeNames;
    const auto               approve = [&](const ms::ScreenPackage& screen) {
        for (const auto& approval : screen.approvedTextPackages) {
            if (std::ranges::find(localeNames, approval.locale) == localeNames.end()) {
                localeNames.emplace_back(approval.locale);
            }
        }
    };
    if (frame != nullptr) {
        approve(frame->screen);
    }
    for (const std::string_view screenId : product.screens) {
        if (const Loaded* const loaded = find(screenId); loaded != nullptr) {
            approve(loaded->screen);
        }
    }
    for (const ms::ModalLayer& modal : product.layers) {
        if (const Loaded* const loaded = find(modal.screen); loaded != nullptr) {
            approve(loaded->screen);
        }
    }
    if (localeNames.empty()) {
        localeNames.emplace_back();
    }

    for (const std::string& locale : localeNames) {
        std::optional<Drawn> chrome;
        if (frame != nullptr) {
            chrome.emplace();
            if (!draw(*frame, locale, *chrome, nullptr)) {
                return result;
            }
        }
        for (const std::string_view screenId : product.screens) {
            Loaded* const loaded = find(screenId);
            Drawn         page;
            if (loaded == nullptr || !draw(*loaded, locale, page, nullptr)) {
                return result;
            }
            const auto base = shoot({&page, chrome.has_value() ? &*chrome : nullptr});
            if (!base) {
                return result;
            }
            if (chrome.has_value()) {
                const auto under = shoot({&page});
                const auto over  = shoot({&*chrome});
                if (!under || !over) {
                    return result;
                }
                ++result.compositions;
                for (const std::string& problem :
                     checkFrameComposite(raster(*base), raster(*over), raster(*under), rects(frame->screen), rects(loaded->screen))) {
                    report(result.diagnostics, path, "VUI020", std::format("'{}' with the frame, locale '{}': {}", screenId, locale, problem));
                }
            }
            for (const ms::ModalLayer& modal : product.layers) {
                const bool opens = std::ranges::any_of(product.edges, [&](const ms::NavigationEdge& edge) {
                    return edge.target == modal.screen && (edge.from == screenId || edge.from == product.frame);
                });
                if (!opens) {
                    continue;
                }
                Loaded* const over = find(modal.screen);
                Drawn         layer;
                if (over == nullptr || !draw(*over, locale, layer, &modal)) {
                    return result;
                }
                const auto composite = shoot({&page, chrome.has_value() ? &*chrome : nullptr, &layer});
                const auto alone     = shoot({&layer});
                if (!composite || !alone) {
                    return result;
                }
                std::vector<ReservedRegion> reserved;
                for (const ms::ScreenPackage* beneath : {&loaded->screen, frame != nullptr ? &frame->screen : nullptr}) {
                    if (beneath == nullptr) {
                        continue;
                    }
                    for (const ms::CompiledNode& node : beneath->nodes) {
                        if (!ms::layerMayCover(node.payload)) {
                            reserved.push_back({.nodeId = std::string{node.id}, .bounds = node.bounds});
                        }
                    }
                }
                ++result.compositions;
                for (const std::string& problem : checkLayerComposite(raster(*base), raster(*composite), raster(*alone),
                                                                      mirrored ? modal.mirroredExtent : modal.extent, reserved)) {
                    report(result.diagnostics, path, "VUI020", std::format("'{}' over '{}', locale '{}': {}", modal.screen, screenId, locale, problem));
                }
            }
        }
    }
    result.state = result.diagnostics.empty() ? RunState::Passed : RunState::ChecksFailed;
    return result;
}

}  // namespace mdux::tools::verify
