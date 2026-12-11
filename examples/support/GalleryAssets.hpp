// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — examples/support
// Role: The component gallery's compiled screens and committed packages, from the embedded blobs (#516).
// Zone: example | Alloc: init-only | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// LLM: Read the gallery's block in the root CMakeLists.txt and examples/CMakeLists.txt, which name every blob
//      and screen included here. Assets are held for the program's life: bindings keep pointers into them.
//
// ## Include order
//
// After `import std;`, `import mdux.font.schema;`, `import mdux.image.schema;`, `import mdux.text.schema;`,
// `import mdux.theme.schema;`, `import mdux.medui.schema;`, the fifteen
// `import mdux.medui.generated.screen_gallery_*;` and the embedded-blob headers.

#pragma once

namespace mdux::examples {

inline constexpr std::array<std::string_view, 4> galleryLocales{"en-US", "fr-FR", "ru-RU", "vi-VN"};
inline constexpr std::array<std::string_view, 3> galleryThemes{"light", "dark", "high-contrast"};

/// Which faces a page is drawn with, and so which text packages and which renderer serve it.
enum class GalleryFace : std::uint8_t {
    Gallery,  ///< `dejavu-gallery`: the shell and most pages
    Entry,    ///< `dejavu-entry`: the text-entry page
    Content,  ///< `dejavu-ui` and the three role faces, with the brand mark
};
inline constexpr std::size_t galleryFaceCount = 3;

struct GalleryScreen {
    std::string_view           name;  ///< the page's short name, used in image file names and the log
    mdux::medui::ScreenPackage screen;
    GalleryFace                face;
};

inline constexpr std::size_t galleryPageCount = 21;

/// The pages, in the order of the shell's `page-name` states.
[[nodiscard]] inline std::array<GalleryScreen, galleryPageCount> galleryPages() {
    namespace gen = mdux::medui::generated;
    using enum GalleryFace;
    return {
        {{"layout", gen::screen_gallery_layout::package(), Gallery},
         {"actions", gen::screen_gallery_actions::package(), Gallery},
         {"choice", gen::screen_gallery_choice::package(), Gallery},
         {"selection", gen::screen_gallery_selection::package(), Gallery},
         {"range", gen::screen_gallery_range::package(), Gallery},
         {"entry", gen::screen_gallery_entry::package(), Entry},
         {"date", gen::screen_gallery_date::package(), Gallery},
         {"readings", gen::screen_gallery_readings::package(), Gallery},
         {"indicators", gen::screen_gallery_indicators::package(), Gallery},
         {"charts", gen::screen_gallery_charts::package(), Gallery},
         {"tables", gen::screen_gallery_tables::package(), Gallery},
         {"content", gen::screen_gallery_content::package(), Content},
         {"marks", gen::screen_gallery_marks::package(), Gallery},
         {"streaming", gen::screen_gallery_streaming::package(), Gallery},
         {"menus", gen::screen_gallery_menus::package(), Gallery},
         {"drawers", gen::screen_gallery_drawers::package(), Gallery},
         {"flows", gen::screen_gallery_flows::package(), Gallery},
         {"toasts", gen::screen_gallery_toasts::package(), Gallery},
         {"confirms", gen::screen_gallery_confirms::package(), Gallery},
         {"quantities", gen::screen_gallery_quantities::package(), Entry},
         {"limits", gen::screen_gallery_limits::package(), Gallery}}
    };
}

struct GalleryText {
    mdux::text::TextPackage    package{};
    std::span<const std::byte> json{};
    std::span<const std::byte> runs{};
};

struct GalleryFont {
    mdux::font::FontPackage    package{};
    std::span<const std::byte> atlas{};
};

/// Every package the gallery joins its screens to. Held on the heap and never moved.
struct GalleryAssets {
    std::array<GalleryFont, 6>                                                   fonts{};
    std::array<std::array<GalleryText, galleryLocales.size()>, galleryFaceCount> texts{};  ///< by face, then locale
    std::vector<mdux::theme::ThemePackage>                                       themes{};
    mdux::image::ImagePackage                                                    image{};

    GalleryAssets()                                = default;
    GalleryAssets(const GalleryAssets&)            = delete;
    GalleryAssets& operator=(const GalleryAssets&) = delete;

    [[nodiscard]] const GalleryFont* font(std::string_view id) const noexcept {
        for (const GalleryFont& candidate : fonts) {
            if (candidate.package.id == id) {
                return &candidate;
            }
        }
        return nullptr;
    }

    /// The Body face's package id.
    [[nodiscard]] static constexpr std::string_view bodyFont(GalleryFace face) noexcept {
        return face == GalleryFace::Gallery ? "dejavu-gallery" : face == GalleryFace::Entry ? "dejavu-entry" : "dejavu-ui";
    }

    [[nodiscard]] static std::string_view asText(std::span<const std::byte> bytes) noexcept {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    /// Parses every embedded package, or prints which one did not and returns `nullptr`.
    [[nodiscard]] static std::unique_ptr<GalleryAssets> load() {
        auto assets = std::make_unique<GalleryAssets>();
        bool good   = true;

        const auto font = [&](std::size_t at, std::span<const std::byte> json, std::span<const std::byte> atlas) {
            auto parsed = mdux::font::FontPackage::parse(asText(json));
            good        = good && parsed.has_value();
            if (parsed) {
                assets->fonts[at] = {std::move(*parsed), atlas};
            }
        };
        font(0, gallery_font_gallery_json(), gallery_font_gallery_atlas());
        font(1, gallery_font_entry_json(), gallery_font_entry_atlas());
        font(2, gallery_font_ui_json(), gallery_font_ui_atlas());
        font(3, gallery_font_ui12_json(), gallery_font_ui12_atlas());
        font(4, gallery_font_bold24_json(), gallery_font_bold24_atlas());
        font(5, gallery_font_digits40_json(), gallery_font_digits40_atlas());

        const auto text = [&](GalleryFace face, std::size_t locale, std::span<const std::byte> json, std::span<const std::byte> runs) {
            auto parsed = mdux::text::TextPackage::parse(asText(json));
            good        = good && parsed.has_value();
            if (parsed) {
                assets->texts[static_cast<std::size_t>(face)][locale] = {std::move(*parsed), json, runs};
            }
        };
        using enum GalleryFace;
        text(Gallery, 0, gallery_text_en_json(), gallery_text_en_runs());
        text(Gallery, 1, gallery_text_fr_json(), gallery_text_fr_runs());
        text(Gallery, 2, gallery_text_ru_json(), gallery_text_ru_runs());
        text(Gallery, 3, gallery_text_vi_json(), gallery_text_vi_runs());
        text(Entry, 0, gallery_entry_en_json(), gallery_entry_en_runs());
        text(Entry, 1, gallery_entry_fr_json(), gallery_entry_fr_runs());
        text(Entry, 2, gallery_entry_ru_json(), gallery_entry_ru_runs());
        text(Entry, 3, gallery_entry_vi_json(), gallery_entry_vi_runs());
        text(Content, 0, gallery_content_en_json(), gallery_content_en_runs());
        text(Content, 1, gallery_content_fr_json(), gallery_content_fr_runs());
        text(Content, 2, gallery_content_ru_json(), gallery_content_ru_runs());
        text(Content, 3, gallery_content_vi_json(), gallery_content_vi_runs());

        for (const auto json : {gallery_theme_light_json(), gallery_theme_dark_json(), gallery_theme_contrast_json()}) {
            auto parsed = mdux::theme::ThemePackage::parse(asText(json));
            good        = good && parsed.has_value();
            if (parsed) {
                assets->themes.push_back(std::move(*parsed));
            }
        }
        auto image = mdux::image::ImagePackage::parse(asText(gallery_image_json()));
        good       = good && image.has_value();
        if (image) {
            assets->image = std::move(*image);
        }
        if (!good) {
            std::cerr << "gallery: a committed package did not parse\n";
            return nullptr;
        }
        return assets;
    }
};

}  // namespace mdux::examples
