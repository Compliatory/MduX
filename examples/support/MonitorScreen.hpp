// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-10
//
// MduX — examples/support
// Role: The `endoscope-monitor` screen and its committed packages, from the embedded blobs.
// Zone: example | Alloc: init-only | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples-support zone)
// LLM: Parses the endoscope-monitor packages from mdux_embed_blob arrays (see cmake/MduXEmbedBlob.cmake). Only the
//      monitor example includes it; mdux-verify-scenario must load generated/ from disk instead.
//
// `BoundScreen` holds the generated `constexpr` screen and the font / text / image packages a device
// joins it to at start-up, parsed from the `mdux_embed_blob` byte arrays so the demonstrator opens
// no files. `makeRenderer` builds a `UiRenderer` from the same blobs plus the generated `mdux-ui`
// shader module.
//
// Only `MedicalScreenMonitorExample` includes this. `mdux-verify-scenario` (#321) loads the same
// packages from `generated/` on disk instead - it must attest what it actually rendered - so it uses
// only `MonitorFrame.hpp`, which names no blob and no generated module.
//
// ## Include order
//
// After `import std;`, `import mdux.core.result;`, `import mdux.core.units;`,
// `import mdux.font.schema;`, `import mdux.image.schema;`, `import mdux.text.schema;`,
// `import mdux.medui.schema;`, `import mdux.medui.screen;`, `import mdux.render.vulkan;`,
// `import mdux.shader.generated.mdux_ui;`, `import mdux.medui.generated.screen_endoscope_monitor;`,
// `#include "MonitorApp.hpp"`, `#include "MonitorFrame.hpp"` and the embedded-blob headers.

#pragma once

namespace mdux::examples {

/// An embedded blob's bytes as UTF-8 text, for the `*Package::parse()` calls.
[[nodiscard]] inline std::string_view asText(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/**
 * @brief The compiled `endoscope-monitor` screen and the committed packages a device joins it to.
 *
 * Held on the heap for the life of the program and never moved: `LocaleBinding` / `ImageBinding` keep
 * pointers into `font` / `texts` / `image`, so a move would dangle them.
 */
struct BoundScreen {
    mdux::medui::ScreenPackage screen{mdux::medui::generated::screen_endoscope_monitor::package()};
    mdux::font::FontPackage    font{};
    std::array<mdux::text::TextPackage, 4> texts{};
    mdux::image::ImagePackage  image{};
    mdux::medui::LocaleBinding locales{};
    mdux::medui::ImageBinding  imageBinding{};

    BoundScreen()                              = default;
    BoundScreen(const BoundScreen&)            = delete;
    BoundScreen& operator=(const BoundScreen&) = delete;

    /// The authored surface extent the screen was compiled for - the `UiRenderer` viewport.
    [[nodiscard]] mdux::core::Extent2D surface() const noexcept {
        return {screen.surfaceWidth, screen.surfaceHeight};
    }

    /// Parses the embedded font / text / image packages and builds the locale set and the image binding, or
    /// prints why and returns `nullptr`. Every approved locale is proved, in the screen's order, and `locale`
    /// is the member selected (#557, ADR-091).
    [[nodiscard]] static std::unique_ptr<BoundScreen> load(Locale locale) {
        namespace ms = mdux::medui;
        auto        bound = std::make_unique<BoundScreen>();

        const std::array<std::span<const std::byte>, 4> textJson{endoscopeTextEnUsPackageJson(), endoscopeTextFrFrPackageJson(),
                                                                 endoscopeTextRuRuPackageJson(), endoscopeTextViVnPackageJson()};
        const std::array<std::span<const std::byte>, 4> textRuns{endoscopeTextEnUsRuns(), endoscopeTextFrFrRuns(), endoscopeTextRuRuRuns(),
                                                                 endoscopeTextViVnRuns()};

        auto font  = mdux::font::FontPackage::parse(asText(dejavuUiPackageJson()));
        auto image = mdux::image::ImagePackage::parse(asText(brandMarkPackageJson()));
        if (!font || !image) {
            std::cerr << "monitor: a committed package did not parse\n";
            return nullptr;
        }
        bound->font  = std::move(*font);
        bound->image = std::move(*image);
        for (std::size_t index = 0; index < bound->texts.size(); ++index) {
            auto text = mdux::text::TextPackage::parse(asText(textJson[index]));
            if (!text) {
                std::cerr << "monitor: a committed text package did not parse\n";
                return nullptr;
            }
            bound->texts[index] = std::move(*text);
        }

        std::array<ms::LocalePackages, 4> members{};
        for (std::size_t index = 0; index < members.size(); ++index) {
            members[index] = {.font = &bound->font, .text = &bound->texts[index], .packageJson = textJson[index], .runs = textRuns[index], .roleFonts = {}};
        }
        auto locales = ms::LocaleBinding::create(bound->screen, members, static_cast<std::uint32_t>(locale));
        if (!locales) {
            std::cerr << "monitor: the committed text artifacts were refused: " << ms::describe(locales.error()) << '\n';
            return nullptr;
        }
        bound->locales = *locales;

        auto imageBinding = ms::ImageBinding::create(bound->screen, bound->image, brandMarkPackageJson(), brandMarkPixels());
        if (!imageBinding) {
            std::cerr << "monitor: the committed image artifacts were refused: " << ms::describe(imageBinding.error()) << '\n';
            return nullptr;
        }
        bound->imageBinding = *imageBinding;
        return bound;
    }
};

/// A `UiRenderer` for `context` with the committed font coverage atlas and the brand-mark image
/// atlas, so text and the logo draw as themselves rather than white blocks.
[[nodiscard]] inline mdux::core::Result<mdux::render::UiRenderer, mdux::render::RenderError>
makeRenderer(const mdux::render::VulkanRenderContext& context, const BoundScreen& bound) {
    return mdux::render::UiRenderer::createWithAtlases(context,
                                                      mdux::shader::generated::mdux_ui::package(),
                                                      bound.screen.budget,
                                                      dejavuUiAtlas(),
                                                      bound.font.atlas.width,
                                                      bound.font.atlas.height,
                                                      brandMarkPixels(),
                                                      bound.image.width,
                                                      bound.image.height);
}

}  // namespace mdux::examples
