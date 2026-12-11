// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — examples
// Role: The component gallery: every component of the dictionary, in a window, with the locale, theme and layout
//       direction switched while looking at it (#516).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-019 The windowed presentation and input adapter
// LLM: Read support/GalleryApp.hpp first; this file only owns the devices. Each screen needs its own renderer:
//      a UiRenderer keeps one vertex buffer, so recording two lists through one would draw the second twice.
//
// A review aid, not a product. **Every value shown is demonstration data**, nothing a press resolves to is
// executed, and nothing here establishes a certification, usability-validation or production-readiness claim.
//
// Modes:
//   (no args)           interactive
//   --smoke-test        present every page once in a window, then exit; non-zero on a failure
//   --check             drive the shell and a few controls by pointer and keyboard, with no window and no device
//   --render=<dir>      render every page in every locale and theme, and right to left, to PNG files in <dir>
//   --page=<n> --locale=<tag> --theme=<id> --rtl   where the interactive mode starts

import std;
import mdux;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.image.schema;
import mdux.text.schema;
import mdux.theme.schema;
import mdux.medui.field;
import mdux.medui.input;
import mdux.medui.navigation;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.confirm;
import mdux.medui.limits;
import mdux.medui.lock;
import mdux.medui.quantity;
import mdux.medui.screen;
import mdux.medui.scenario;
import mdux.medui.trace;
import mdux.medui.viewport;
import mdux.medui.generated.screen_gallery_shell;
import mdux.medui.generated.screen_gallery_layout;
import mdux.medui.generated.screen_gallery_actions;
import mdux.medui.generated.screen_gallery_choice;
import mdux.medui.generated.screen_gallery_selection;
import mdux.medui.generated.screen_gallery_range;
import mdux.medui.generated.screen_gallery_entry;
import mdux.medui.generated.screen_gallery_date;
import mdux.medui.generated.screen_gallery_readings;
import mdux.medui.generated.screen_gallery_indicators;
import mdux.medui.generated.screen_gallery_charts;
import mdux.medui.generated.screen_gallery_tables;
import mdux.medui.generated.screen_gallery_content;
import mdux.medui.generated.screen_gallery_marks;
import mdux.medui.generated.screen_gallery_menus;
import mdux.medui.generated.screen_gallery_drawers;
import mdux.medui.generated.screen_gallery_toasts;
import mdux.medui.generated.screen_gallery_confirms;
import mdux.medui.generated.screen_gallery_quantities;
import mdux.medui.generated.screen_gallery_limits;
import mdux.medui.generated.screen_gallery_flows;
import mdux.medui.generated.screen_gallery_streaming;
import mdux.medui.generated.product_gallery;
import mdux.medui.generated.screen_gallery_notice;
import mdux.medui.generated.screen_gallery_dialog;
import mdux.medui.generated.screen_gallery_message;
import mdux.render.vulkan;
import mdux.render.offscreen;
import mdux.shader.generated.mdux_ui;
import mdux.shader.schema;

#include "gallery_content_en_json.hpp"
#include "gallery_content_en_runs.hpp"
#include "gallery_content_fr_json.hpp"
#include "gallery_content_fr_runs.hpp"
#include "gallery_content_ru_json.hpp"
#include "gallery_content_ru_runs.hpp"
#include "gallery_content_vi_json.hpp"
#include "gallery_content_vi_runs.hpp"
#include "gallery_entry_en_json.hpp"
#include "gallery_entry_en_runs.hpp"
#include "gallery_entry_fr_json.hpp"
#include "gallery_entry_fr_runs.hpp"
#include "gallery_entry_ru_json.hpp"
#include "gallery_entry_ru_runs.hpp"
#include "gallery_entry_vi_json.hpp"
#include "gallery_entry_vi_runs.hpp"
#include "gallery_font_bold24_atlas.hpp"
#include "gallery_font_bold24_json.hpp"
#include "gallery_font_digits40_atlas.hpp"
#include "gallery_font_digits40_json.hpp"
#include "gallery_font_entry_atlas.hpp"
#include "gallery_font_entry_json.hpp"
#include "gallery_font_gallery_atlas.hpp"
#include "gallery_font_gallery_json.hpp"
#include "gallery_font_ui12_atlas.hpp"
#include "gallery_font_ui12_json.hpp"
#include "gallery_font_ui_atlas.hpp"
#include "gallery_font_ui_json.hpp"
#include "gallery_image_json.hpp"
#include "gallery_image_pixels.hpp"
#include "gallery_text_en_json.hpp"
#include "gallery_text_en_runs.hpp"
#include "gallery_text_fr_json.hpp"
#include "gallery_text_fr_runs.hpp"
#include "gallery_text_ru_json.hpp"
#include "gallery_text_ru_runs.hpp"
#include "gallery_text_vi_json.hpp"
#include "gallery_text_vi_runs.hpp"
#include "gallery_theme_contrast_json.hpp"
#include "gallery_theme_dark_json.hpp"
#include "gallery_theme_light_json.hpp"
// Each header below needs the ones above it, and `GalleryAssets.hpp` needs the embedded-blob headers, so the
// order is not a formatter's to choose. `MonitorFrame.hpp` is here for `FrameStorage`, and it needs the
// monitor's state type.
// clang-format off
#include "support/GlfwPresentationAdapter.hpp"
#include "support/MonitorApp.hpp"
#include "support/MonitorFrame.hpp"
#include "support/PanelReplay.hpp"
#include "support/GalleryAssets.hpp"
#include "support/GalleryApp.hpp"
#include "support/PngWriter.hpp"
// clang-format on

namespace {

namespace core = mdux::core;
namespace draw = mdux::draw;
namespace ms   = mdux::medui;
namespace mx   = mdux::examples;
namespace rnd  = mdux::render;

/// One renderer for the shell and one per page face, over the atlases each needs.
struct Renderers {
    std::vector<std::byte>                                           sheet;  ///< the content faces, stacked
    std::optional<rnd::UiRenderer>                                   shell;
    std::optional<rnd::UiRenderer>                                   layer;  ///< the modal layer, over the page (#529)
    std::array<std::optional<rnd::UiRenderer>, mx::galleryFaceCount> pages;

    [[nodiscard]] bool create(const rnd::VulkanRenderContext& context, const mx::GalleryAssets& assets, const mx::GalleryApp& app) {
        const auto screens = mx::galleryPages();
        const auto budget  = app.pageBudget();
        const auto shader  = mdux::shader::generated::mdux_ui::package();
        const auto face    = [&](std::string_view id, const draw::DrawBudget& room) {
            const mx::GalleryFont* const font = assets.font(id);
            return rnd::UiRenderer::createWithCoverageAtlas(context,
                                                            shader,
                                                            room,
                                                            font->atlas,
                                                            font->package.atlas.width,
                                                            font->package.atlas.height * font->package.atlas.pageCount);
        };
        const auto take = [](auto made, std::optional<rnd::UiRenderer>& into) {
            if (!made) {
                std::cerr << "gallery: could not create a renderer: " << rnd::describe(made.error()) << '\n';
                return false;
            }
            into.emplace(std::move(*made));
            return true;
        };
        // The content page draws with four faces, stacked in the order its screen lists them.
        const auto           content = std::ranges::find(screens, mx::GalleryFace::Content, &mx::GalleryScreen::face);
        const ms::FontSheet& stacked = content->screen.fontSheet;
        for (const ms::FontApproval& approved : stacked.fonts) {
            const mx::GalleryFont* const font = assets.font(approved.packageId);
            if (font == nullptr) {
                return false;
            }
            sheet.insert(sheet.end(), font->atlas.begin(), font->atlas.end());
        }
        const auto gallery = static_cast<std::size_t>(mx::GalleryFace::Gallery);
        const auto entry   = static_cast<std::size_t>(mx::GalleryFace::Entry);
        const auto mixed   = static_cast<std::size_t>(mx::GalleryFace::Content);
        // The gallery face draws the marks page, whose `RegionSelector` is over the picture (#549).
        const mx::GalleryFont* const body = assets.font("dejavu-gallery");
        if (body == nullptr) {
            return false;
        }
        return take(face("dejavu-gallery", budget), shell) && take(face("dejavu-gallery", app.layerBudget()), layer)
               && take(rnd::UiRenderer::createWithAtlases(context,
                                                          shader,
                                                          budget,
                                                          body->atlas,
                                                          body->package.atlas.width,
                                                          body->package.atlas.height * body->package.atlas.pageCount,
                                                          gallery_image_pixels(),
                                                          assets.image.width,
                                                          assets.image.height),
                       pages[gallery])
               && take(face("dejavu-entry", budget), pages[entry])
               && take(rnd::UiRenderer::createWithAtlases(context,
                                                          shader,
                                                          budget,
                                                          sheet,
                                                          stacked.pageWidth,
                                                          stacked.pages() * stacked.pageHeight,
                                                          gallery_image_pixels(),
                                                          assets.image.width,
                                                          assets.image.height),
                       pages[mixed]);
    }
};

/// The two draw lists of one frame and the storage they view.
struct Frame {
    mx::FrameStorage              shellStorage;
    mx::FrameStorage              pageStorage;
    std::optional<draw::DrawList> shell;
    std::optional<draw::DrawList> page;
    mx::FrameStorage              layerStorage;
    std::optional<draw::DrawList> layer;

    explicit Frame(const mx::GalleryApp& app)
        : shellStorage{app.shellScreen().budget}, pageStorage{app.pageBudget()}, layerStorage{app.layerBudget()} {}

    [[nodiscard]] bool record(const mx::GalleryApp& app) {
        shell.reset();
        page.reset();
        layer.reset();
        auto layerList = app.recordLayer(layerStorage);
        if (!layerList) {
            std::cerr << std::format("gallery: the layer refused its frame: {}\n", ms::describe(layerList.error()));
            return false;
        }
        layer.emplace(std::move(*layerList));
        auto shellList = app.recordShell(shellStorage);
        auto pageList  = app.recordPage(pageStorage);
        if (!shellList || !pageList) {
            std::cerr << std::format("gallery: page '{}' refused its frame: {}\n",
                                     app.pageName(),
                                     ms::describe(!shellList ? shellList.error() : pageList.error()));
            return false;
        }
        shell.emplace(std::move(*shellList));
        page.emplace(std::move(*pageList));
        return true;
    }

    [[nodiscard]] bool replay(VkCommandBuffer commands, Renderers& renderers, mx::GalleryFace face) const {
        const auto first  = renderers.shell->record(commands, *shell);
        const auto second = renderers.pages[static_cast<std::size_t>(face)]->record(commands, *page);
        // An empty list records nothing, and the renderer refuses nothing about it.
        const bool third = layer->commands().empty() || renderers.layer->record(commands, *layer).has_value();
        return first.has_value() && second.has_value() && third;
    }
};

struct Start {
    std::size_t page{0};
    std::size_t locale{0};
    std::size_t theme{0};
    bool        rightToLeft{false};
};

[[nodiscard]] std::unique_ptr<mx::GalleryApp> makeApp(const mx::GalleryAssets& assets) {
    auto app = std::make_unique<mx::GalleryApp>(assets, ms::generated::screen_gallery_shell::package());
    if (!app->bound()) {
        return nullptr;
    }
    return app;
}

int runWindowed(const mx::GalleryAssets& assets, bool smokeTest, const Start& start) {
    auto app = makeApp(assets);
    if (!app || !app->show(start.page, start.locale, start.theme, start.rightToLeft)) {
        return 1;
    }
    const core::Extent2D surface{app->shellScreen().surfaceWidth, app->shellScreen().surfaceHeight};
    auto                 window = mx::GlfwWindow::create(surface.width, surface.height, "MduX - Component Gallery");
    if (!window) {
        return 1;
    }
    rnd::VulkanRenderContext context = window->renderContext();
    context.viewport                 = surface;
    Renderers renderers;
    if (!renderers.create(context, assets, *app)) {
        return 1;
    }
    struct IdleBeforeRendererTeardown {
        const mx::GlfwWindow* window;
        ~IdleBeforeRendererTeardown() {
            window->waitIdle();
        }
    } const idleGuard{&*window};

    std::array<ms::InputEvent, ms::maxInputEvents> queueStorage{};
    ms::EventQueue                                 queue{queueStorage};
    auto                                           mapping = ms::SurfaceMapping::create(window->framebufferExtent(), window->windowExtent());
    if (!mapping) {
        std::cerr << "gallery: the framebuffer-to-window ratio is not one this adapter supports\n";
        return 1;
    }
    mx::WindowEventPump pump{window->handle(), queue, *mapping};
    Frame               frame{*app};

    // A resize voids anything held: rebuild the swapchain and the mapping, then cancel (ADR-019 clause 4).
    const auto resync = [&]() -> bool {
        if (!window->recreateSwapchain()) {
            return false;
        }
        const core::Extent2D framebuffer = window->framebufferExtent();
        const core::Extent2D extent      = window->windowExtent();
        static_cast<void>(queue.push(ms::PointerEvent{.kind = ms::PointerKind::Cancel}));
        if (framebuffer.width == 0 || framebuffer.height == 0 || extent.width == 0 || extent.height == 0) {
            return true;
        }
        const auto rebuilt = ms::SurfaceMapping::create(framebuffer, extent);
        if (!rebuilt) {
            std::cerr << "gallery: after the resize the framebuffer-to-window ratio is no longer supported\n";
            return false;
        }
        pump.setMapping(*rebuilt);
        return true;
    };

    std::println("Component gallery. The top band changes the page, language, theme and layout direction; the page");
    std::println("below is operated by pointer and keyboard. A press is logged and executes nothing.");

    constexpr std::chrono::seconds smokeDeadline{60};
    const auto                     startedAt = std::chrono::steady_clock::now();
    std::size_t                    presented = 0;
    while (!window->shouldClose()) {
        glfwPollEvents();
        if (pump.takeSurfaceDirty() && !resync()) {
            return 1;
        }
        static_cast<void>(pump.takeFocusLost());  // the pump queued the matching events
        const auto elapsed = std::chrono::steady_clock::now() - startedAt;
        app->update(queue, pump.takeOverflow(), static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
        if (!app->bound() || !frame.record(*app)) {
            return 1;
        }
        mx::FrameContext         target{};
        const mx::PresentOutcome begun = window->beginFrame(app->ground(), smokeTest ? std::uint64_t{2'000'000'000} : UINT64_MAX, target);
        if (begun == mx::PresentOutcome::DeviceLost) {
            std::cerr << "gallery: the Vulkan device was lost\n";
            return 1;
        }
        if (begun == mx::PresentOutcome::OutOfDate && !resync()) {
            return 1;
        }
        if (smokeTest && elapsed > smokeDeadline) {
            break;
        }
        if (begun == mx::PresentOutcome::OutOfDate || begun == mx::PresentOutcome::Skipped) {
            continue;
        }
        // Only now are the renderers' mapped buffers written: the adapter keeps one frame in flight, and
        // `beginFrame()` returned after the previous one's fence, so the device no longer reads them.
        if (!frame.replay(target.commandBuffer, renderers, app->face())) {
            std::cerr << "gallery: a renderer refused its list\n";
            return 1;
        }
        const mx::PresentOutcome ended = window->endFrame();
        if (ended == mx::PresentOutcome::DeviceLost) {
            std::cerr << "gallery: presentation failed\n";
            return 1;
        }
        if (ended == mx::PresentOutcome::OutOfDate) {
            if (!resync()) {
                return 1;
            }
            continue;
        }
        ++presented;
        if (smokeTest) {
            if (presented == mx::galleryPageCount) {
                break;
            }
            if (!app->show(presented, presented % mx::galleryLocales.size(), presented % mx::galleryThemes.size(), presented % 2 == 1)) {
                return 1;
            }
        }
    }
    if (smokeTest && presented < mx::galleryPageCount) {
        std::cerr << std::format("gallery: smoke test presented {} of {} pages\n", presented, mx::galleryPageCount);
        return 1;
    }
    if (smokeTest) {
        std::println("smoke test: presented every page");
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Headless checks: no window, no device
// ---------------------------------------------------------------------------

[[nodiscard]] core::Px middle(core::Px start, core::Px extent) {
    return static_cast<core::Px>(start + extent / 2);
}

void click(ms::EventQueue& queue, core::Px x, core::Px y) {
    static_cast<void>(queue.push(ms::PointerEvent{.kind = ms::PointerKind::Down, .x = x, .y = y}));
    static_cast<void>(queue.push(ms::PointerEvent{.kind = ms::PointerKind::Up, .x = x, .y = y}));
}

int runCheck(const mx::GalleryAssets& assets) {
    auto app = makeApp(assets);
    if (!app) {
        return 1;
    }
    std::array<ms::InputEvent, ms::maxInputEvents> storage{};
    ms::EventQueue                                 queue{storage};
    Frame                                          frame{*app};
    std::uint64_t                                  now    = 0;
    bool                                           passed = true;

    const auto expect = [&](bool held, std::string_view what) {
        if (!held) {
            std::cerr << "gallery check failed: " << what << '\n';
            passed = false;
        }
    };
    const auto step = [&] {
        app->update(queue, false, now += 16);
        expect(app->bound() && frame.record(*app), "the frame records");
    };
    const auto press = [&](const ms::ScreenPackage& screen, std::string_view nodeId) {
        const ms::CompiledNode* const node = screen.find(nodeId);
        expect(node != nullptr, "the node exists");
        if (node != nullptr) {
            click(queue, middle(node->bounds.x, node->bounds.width), middle(node->bounds.y, node->bounds.height));
        }
        step();
    };
    const auto valueOf = [&](std::string_view nodeId) -> std::optional<std::int64_t> {
        for (const ms::NamedControl& control : app->observe()) {
            if (control.nodeId == nodeId && control.hasValue) {
                return control.value;
            }
        }
        return std::nullopt;
    };

    // A shell page button, then the time its screen change takes (#529).
    const auto turn = [&](std::string_view nodeId) {
        press(app->shellScreen(), nodeId);
        now += 1000;
        step();
    };

    // Every page, in every locale, theme and arrangement, records a frame within its budget.
    for (std::size_t page = 0; page < mx::galleryPageCount; ++page) {
        for (std::size_t locale = 0; locale < mx::galleryLocales.size(); ++locale) {
            for (std::size_t theme = 0; theme < mx::galleryThemes.size(); ++theme) {
                for (const bool mirrored : {false, true}) {
                    expect(app->show(page, locale, theme, mirrored) && frame.record(*app), "every combination records");
                }
            }
        }
    }
    // The parameter row, on every component of every page: whatever is asked, the page still records (a refused
    // proposal was taken back), and a component that holds a value refuses a wrong one.
    constexpr std::array<std::pair<std::string_view, int>, 9> requests{
        {{"gallery.value.up", 12},
         {"gallery.value.down", 24},
         {"gallery.value.refused", 1},
         {"gallery.value.unbind", 1},
         {"gallery.value.down", 1},
         {"gallery.value.up", 2},
         {"gallery.state.next", 6},
         {"gallery.quality.next", 4},
         {"gallery.reset", 1}}
    };
    for (std::size_t page = 0; page < mx::galleryPageCount; ++page) {
        expect(app->show(page, 0, 0, false), "the page is shown");
        const std::vector<std::string_view> components(app->components().begin(), app->components().end());
        for (const std::string_view component : components) {
            expect(app->select(component), "the component can be selected");
            if (app->holdsValue(component)) {
                app->request("gallery.value.refused");
                const mx::GalleryVerdict answer = app->verdict();
                expect(answer != mx::GalleryVerdict::Accepted && answer != mx::GalleryVerdict::NothingToChange && answer != mx::GalleryVerdict::Ready,
                       std::format("'{}' refuses a wrong value", component));
            }
            // And it still does once unbound, where it holds nothing to start from.
            if (app->holdsValue(component) && app->select(component)) {
                app->request("gallery.value.unbind");
                if (app->verdict() == mx::GalleryVerdict::Accepted) {
                    app->request("gallery.value.refused");
                    expect(app->verdict() != mx::GalleryVerdict::Accepted, std::format("'{}' refuses a wrong value when unbound", component));
                }
                app->request("gallery.reset");
            }
            for (const auto& [request, times] : requests) {
                for (int time = 0; time < times; ++time) {
                    if (request != "gallery.reset") {
                        static_cast<void>(app->select(component));
                    }
                    app->request(request);
                    expect(app->bound() && frame.record(*app), std::format("'{}' records after {}", component, request));
                }
            }
        }
    }
    expect(app->show(0, 0, 0, false), "back to the first page");

    press(app->shellScreen(), "language");
    press(app->shellScreen(), "theme");
    press(app->shellScreen(), "direction");
    expect(app->locale() == 1 && app->theme() == 1 && app->rightToLeft(), "the shell switches language, theme and direction");
    press(app->shellScreen(), "direction");
    turn("page-previous");
    expect(app->page() == mx::galleryPageCount - 1, "page-previous wraps");
    turn("page-next");
    turn("page-next");
    turn("page-next");
    expect(app->pageName() == "choice", "page-next reaches the choice page");

    press(app->pageScreen(), "lock");
    expect(valueOf("lock") == 0, "a press toggles the checkbox");
    expect(app->log()[0] == "press: lock source=gallery.lock option=0 req=SRS-GA-LOCK", "the press is logged with its requirement");
    press(app->shellScreen(), "language");
    expect(valueOf("lock") == 0, "a value outlives a language change");

    // By keyboard: focus the first control and press it with Enter.
    static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::FocusNext}));
    static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}));
    static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit}));
    step();
    expect(valueOf("lock") == 1, "Enter operates the focused control");

    // A field's refusal is shown: the masked code holds eight digits and takes no letter.
    expect(app->show(5, 0, 0, false), "the entry page");
    press(app->pageScreen(), "code");
    static_cast<void>(queue.push(ms::TextEvent{.scalar = U'A'}));
    step();
    expect(app->verdict() == mx::GalleryVerdict::Character && app->log()[0].starts_with("refused code:"), "a refused character is shown as refused");

    // A value past a range is refused with its reason, and the value held does not move.
    expect(app->show(4, 0, 0, false), "the range page");
    press(app->shellScreen(), "component-next");
    expect(app->selected() == "level" && valueOf("level") == 40, "the slider is selected first");
    press(app->shellScreen(), "value-up");
    expect(app->verdict() == mx::GalleryVerdict::Accepted && valueOf("level") == 45, "a step is accepted");
    press(app->shellScreen(), "value-refused");
    expect(app->verdict() == mx::GalleryVerdict::OffGrid && valueOf("level") == 45, "a value off the grid is refused, not clamped");
    for (int step = 0; step < 12; ++step) {
        press(app->shellScreen(), "value-up");
    }
    expect(valueOf("level") == 100 && app->verdict() == mx::GalleryVerdict::AtEnd, "a step past the end is refused");
    press(app->shellScreen(), "state-next");
    expect(app->verdict() == mx::GalleryVerdict::Accepted, "the slider shows Disabled");
    const auto activations = [&](std::string_view nodeId) {
        std::uint32_t count = 0;
        for (const ms::NamedControl& control : app->observe()) {
            count += control.nodeId == nodeId ? control.activations : 0U;
        }
        return count;
    };
    const std::uint32_t before = activations("level");
    press(app->pageScreen(), "level");
    expect(valueOf("level") == 100 && app->log()[0] == "ignored: level is disabled", "a disabled control is not operated");
    expect(activations("level") == before, "nor counted as activated");
    press(app->shellScreen(), "reset");
    expect(valueOf("level") == 40, "reset restores the page");

    // A disabled field takes no keystroke, from the keyboard that has its focus.
    expect(app->show(5, 0, 0, false) && app->select("name"), "the name field");
    app->request("gallery.state.next");
    press(app->pageScreen(), "name");
    static_cast<void>(queue.push(ms::TextEvent{.scalar = U'x'}));
    step();
    expect(app->log()[0] == "ignored: name is disabled", "a disabled field is not edited");
    static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::DeleteBack}));
    step();
    expect(app->log()[0] == "ignored: name is disabled" && app->log()[1] == "ignored: name is disabled", "nor deleted from");
    app->request("gallery.reset");

    // Reset restores the page shown and no other: the streams keep their setting through another page's reset.
    expect(app->show(13, 0, 0, false) && app->select("waterfall"), "the streaming page");
    app->request("gallery.value.down");
    const auto drawn = [&] {
        expect(frame.record(*app), "the streaming page records");
        return std::vector<draw::UiVertex>(frame.page->vertices().begin(), frame.page->vertices().end()).size();
    };
    const std::size_t halved = drawn();
    expect(app->show(4, 0, 0, false), "the range page");
    app->request("gallery.reset");
    expect(app->show(13, 0, 0, false) && app->select("waterfall") && drawn() == halved, "another page's reset leaves the streams");
    app->request("gallery.reset");
    expect(app->select("waterfall") && drawn() > halved, "the streaming page's reset restores them");

    // A chart stepped down to no point still refuses a wrong value.
    expect(app->show(9, 0, 0, false) && app->select("trend"), "the line chart");
    for (int count = 0; count < 20; ++count) {
        app->request("gallery.value.down");
    }
    app->request("gallery.value.refused");
    expect(app->verdict() == mx::GalleryVerdict::NotFinite && frame.record(*app), "an empty series refuses NaN");

    expect(app->show(1, 0, 0, false), "the actions page");
    press(app->pageScreen(), "halt");
    expect(app->log()[0] == "press: halt event=TriggerHalt req=SRS-GA-HALT", "a critical press is traced and logged");

    // The modal layer (#529): opened from the actions page by pointer, it takes every press but the halt.
    app->request("gallery.reset");
    now += 1000;
    press(app->pageScreen(), "open-notice");
    now += 1000;
    step();
    expect(app->openLayer() == "gallery-notice" && !frame.layer->commands().empty(), "the notice opens over the page");
    const std::string newest = app->log()[0];
    press(app->pageScreen(), "plain");
    expect(app->log()[0] == newest, "a press beneath the layer reaches nothing");
    press(app->shellScreen(), "page-next");
    expect(app->page() == 1 && app->openLayer() == "gallery-notice", "nor the shell");
    press(app->pageScreen(), "halt");
    expect(app->log()[0] == "press: halt event=TriggerHalt req=SRS-GA-HALT", "a critical button beneath the layer resolves");
    press(app->layerScreen(), "notice-close");
    now += 1000;
    step();
    expect(app->openLayer().empty(), "the notice closes");

    // By keyboard alone (ADR-060): the focus is confined to the layer, whose close button dismisses it.
    press(app->pageScreen(), "open-notice");
    now += 1000;
    step();
    const auto tap = [&](ms::KeyCode key) {
        static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = key}));
        static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Up, .key = key}));
        step();
    };
    // Tab until the layer closes: its stops are the close button and the halt beneath, in either order.
    for (int tried = 0; tried < 3 && !app->openLayer().empty(); ++tried) {
        tap(ms::KeyCode::FocusNext);
        expect(frame.record(*app), "the focused control is drawn");
        tap(ms::KeyCode::Commit);
        now += 1000;
        step();
    }
    expect(app->openLayer().empty(), "the keyboard alone dismisses the notice");
    press(app->pageScreen(), "open-notice");
    now += 1000;
    step();
    tap(ms::KeyCode::Cancel);
    now += 1000;
    step();
    expect(app->openLayer().empty(), "Cancel leaves the layer by its Back control");
    // A dialog (#533): Cancel from the keyboard gives its Cancel answer where the set has one.
    press(app->pageScreen(), "open-dialog");
    now += 1000;
    step();
    static_cast<void>(queue.push(ms::KeyEvent{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel}));
    step();
    expect(app->log()[0] == "press: dialog source=gallery.dialog.answer answer=Cancel", "the keyboard cancels a dialog");
    now += 1000;
    step();
    expect(app->openLayer().empty(), "the dialog closes");
    press(app->shellScreen(), "page-next");
    expect(app->page() == 2, "a page change is immediate: the actions page holds a CriticalButton");

    if (passed) {
        std::println("gallery check: every page recorded in every locale, theme and arrangement; the shell, the "
                     "pointer and the keyboard behaved");
    }
    return passed ? 0 : 1;
}

// ---------------------------------------------------------------------------
// Headless rendering to images
// ---------------------------------------------------------------------------

int runRender(const mx::GalleryAssets& assets, const std::filesystem::path& directory) {
    auto app = makeApp(assets);
    if (!app) {
        return 1;
    }
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        std::cerr << "gallery: cannot create " << directory.string() << ": " << error.message() << '\n';
        return 1;
    }
    const core::Extent2D surface{app->shellScreen().surfaceWidth, app->shellScreen().surfaceHeight};
    auto                 boot = mx::VulkanBoot::headless();
    if (!boot) {
        std::cerr << "gallery: headless Vulkan boot failed: " << boot.error().what << '\n';
        return 1;
    }
    auto target = rnd::OffscreenTarget::create(boot->device(), boot->physicalDevice(), surface, boot->graphicsFamily());
    if (!target) {
        std::cerr << "gallery: offscreen target failed: " << rnd::describe(target.error()) << '\n';
        return 1;
    }
    rnd::VulkanRenderContext context{};
    context.device           = boot->device();
    context.physicalDevice   = boot->physicalDevice();
    context.renderPass       = target->renderPass();
    context.queue            = boot->graphicsQueue();
    context.queueFamilyIndex = boot->graphicsFamily();
    context.viewport         = surface;
    Renderers renderers;
    if (!renderers.create(context, assets, *app)) {
        return 1;
    }
    Frame       frame{*app};
    std::size_t written = 0;

    // One image, and the pixels it holds so that two can be compared.
    const auto render = [&](std::string_view suffix) -> std::optional<std::vector<core::ColorRgba8>> {
        if (!frame.record(*app)) {
            return std::nullopt;
        }
        struct Recording {
            const Frame*    frame;
            Renderers*      renderers;
            mx::GalleryFace face;
            bool            recorded;
        } recording{&frame, &renderers, app->face(), false};
        const auto pixels = target->renderAndRead(
            boot->graphicsQueue(),
            app->ground(),
            [](VkCommandBuffer commands, void* state) {
                auto* held     = static_cast<Recording*>(state);
                held->recorded = held->frame->replay(commands, *held->renderers, held->face);
            },
            &recording);
        if (!pixels || !recording.recorded) {
            std::cerr << std::format("gallery: page '{}' did not render\n", app->pageName());
            return std::nullopt;
        }
        const std::string name = std::format("{:02}-{}-{}.png", app->page() + 1, app->pageName(), suffix);
        if (!mx::writePng(directory / name, *pixels, static_cast<std::uint32_t>(surface.width), static_cast<std::uint32_t>(surface.height))) {
            std::cerr << "gallery: cannot write " << name << '\n';
            return std::nullopt;
        }
        ++written;
        return std::vector<core::ColorRgba8>(pixels->begin(), pixels->end());
    };

    for (std::size_t page = 0; page < mx::galleryPageCount; ++page) {
        std::vector<core::ColorRgba8> english;
        for (std::size_t locale = 0; locale < mx::galleryLocales.size(); ++locale) {
            for (std::size_t theme = 0; theme < mx::galleryThemes.size(); ++theme) {
                if (!app->show(page, locale, theme, false)) {
                    return 1;
                }
                const auto pixels = render(std::format("{}-{}", mx::galleryLocales[locale], mx::galleryThemes[theme]));
                if (!pixels) {
                    return 1;
                }
                if (std::ranges::all_of(*pixels, [&](core::ColorRgba8 pixel) {
                        return pixel == app->ground();
                    })) {
                    std::cerr << std::format("gallery: page '{}' painted nothing\n", app->pageName());
                    return 1;
                }
                // The shell's words are translated, so another language is another picture.
                if (theme == 0 && locale == 0) {
                    english = *pixels;
                } else if (theme == 0 && *pixels == english) {
                    std::cerr << std::format("gallery: page '{}' looks the same in {}\n", app->pageName(), mx::galleryLocales[locale]);
                    return 1;
                }
            }
        }
        // The right-to-left arrangement is a layout preview: no right-to-left locale is approved.
        if (!app->show(page, 0, 0, true) || !render("en-US-light-rtl-preview")) {
            return 1;
        }
    }
    // What a refused value looks like: the slider keeps its value and the band says why.
    if (!app->show(4, 0, 0, false) || !app->select("level")) {
        return 1;
    }
    app->request("gallery.value.refused");
    if (!render("en-US-light-refused")) {
        return 1;
    }
    std::println("gallery: wrote {} images to {}", written, directory.string());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> args{argv + 1, static_cast<std::size_t>(argc > 0 ? argc - 1 : 0)};

    bool             smokeTest = false;
    bool             check     = false;
    std::string_view render{};
    Start            start{};
    bool             usage = false;
    for (const char* arg : args) {
        const std::string_view a{arg};
        const auto             value = [&](std::string_view option) -> std::optional<std::string_view> {
            return a.starts_with(option) ? std::optional{a.substr(option.size())} : std::nullopt;
        };
        if (a == "--smoke-test") {
            smokeTest = true;
        } else if (a == "--check") {
            check = true;
        } else if (a == "--rtl") {
            start.rightToLeft = true;
        } else if (const auto directory = value("--render=")) {
            render = *directory;
        } else if (const auto page = value("--page=")) {
            std::size_t number = 0;
            const auto  parsed = std::from_chars(page->data(), page->data() + page->size(), number);
            usage              = usage || parsed.ec != std::errc{} || parsed.ptr != page->data() + page->size() || number == 0 || number > mx::galleryPageCount;
            start.page         = number == 0 ? 0 : number - 1;
        } else if (const auto tag = value("--locale=")) {
            const auto found = std::ranges::find(mx::galleryLocales, *tag);
            usage            = usage || found == mx::galleryLocales.end();
            start.locale     = static_cast<std::size_t>(found - mx::galleryLocales.begin());
        } else if (const auto id = value("--theme=")) {
            const auto found = std::ranges::find(mx::galleryThemes, *id);
            usage            = usage || found == mx::galleryThemes.end();
            start.theme      = static_cast<std::size_t>(found - mx::galleryThemes.begin());
        } else {
            usage = true;
        }
    }
    if (usage) {
        std::cerr << std::format("Usage: ComponentGalleryExample [--smoke-test | --check | --render=<dir>] [--page=1..{}] "
                                 "[--locale=en-US|fr-FR|ru-RU|vi-VN] [--theme=light|dark|high-contrast] [--rtl]\n",
                                 mx::galleryPageCount);
        return 2;
    }

    std::println("MduX {} - component gallery, a review aid with demonstration data", mdux::Version::getString());
    if (!mdux::initialize()) {
        std::cerr << "gallery: mdux::initialize() failed\n";
        return 1;
    }
    const auto assets = mx::GalleryAssets::load();
    const int  result = !assets           ? 1
                        : !render.empty() ? runRender(*assets, std::filesystem::path{render})
                        : check           ? runCheck(*assets)
                                          : runWindowed(*assets, smokeTest, start);
    mdux::shutdown();
    return result;
}
