// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — examples
// Role: The illustrative infusion controller run as a host: every pixel comes from compiled screens (#562, ADR-093).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// Compliance: ADR-059 Screens, layers and navigation
// Compliance: ADR-093 The illustrative infusion controller
// LLM: Read support/InfusionApp.hpp first; this file only owns the devices and the checks. It draws nothing:
//      `tests/examples/check_host_draws_nothing.py` refuses a draw primitive here, and `--check` proves the product's
//      frame, page and layer are the only lists a frame is made of.
//
// **Illustrative only.** The product is fictional: no drug, quantity, limit or workflow here is clinical, and nothing
// establishes a certification, usability-validation or production-readiness claim.
//
// Modes:
//   --check          drive the product by pointer with no window and no device, in every locale, theme and arrangement
//   --render=<dir>   render every page in every locale and theme to PNG files in <dir> (a headless Vulkan device)
//
// There is no interactive window mode: a host that wants one reuses `InfusionApp` with `GlfwPresentationAdapter.hpp`
// as `ComponentGalleryExample` does (recorded as a limitation in the sufficiency report).

import std;
import mdux;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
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
import mdux.medui.generated.screen_infusion_frame;
import mdux.medui.generated.screen_infusion_home;
import mdux.medui.generated.screen_infusion_drug;
import mdux.medui.generated.screen_infusion_drug_dialog;
import mdux.medui.generated.screen_infusion_rate;
import mdux.medui.generated.screen_infusion_bolus;
import mdux.medui.generated.screen_infusion_limits;
import mdux.medui.generated.screen_infusion_alarms;
import mdux.medui.generated.screen_infusion_device;
import mdux.medui.generated.product_infusion_controller;
import mdux.render.vulkan;
import mdux.render.offscreen;
import mdux.shader.generated.mdux_ui;

#include "infusion_font_atlas.hpp"
#include "infusion_font_json.hpp"
#include "infusion_text_en_json.hpp"
#include "infusion_text_en_runs.hpp"
#include "infusion_text_fr_json.hpp"
#include "infusion_text_fr_runs.hpp"
#include "infusion_text_ru_json.hpp"
#include "infusion_text_ru_runs.hpp"
#include "infusion_text_vi_json.hpp"
#include "infusion_text_vi_runs.hpp"
#include "infusion_theme_contrast_json.hpp"
#include "infusion_theme_dark_json.hpp"
#include "infusion_theme_light_json.hpp"
// clang-format off
#include "support/GlfwPresentationAdapter.hpp"
#include "support/MonitorApp.hpp"
#include "support/MonitorFrame.hpp"
#include "support/PanelReplay.hpp"
#include "support/InfusionApp.hpp"
#include "support/PngWriter.hpp"
// clang-format on

namespace {

namespace core = mdux::core;
namespace draw = mdux::draw;
namespace ms   = mdux::medui;
namespace mx   = mdux::examples;
namespace rnd  = mdux::render;

bool passed = true;

void expect(bool condition, std::string_view what) {
    if (!condition) {
        std::cerr << "infusion check failed: " << what << '\n';
        passed = false;
    }
}

/// The three lists of one frame, and the storage they view.
struct Frame {
    mx::FrameStorage              frameStorage;
    mx::FrameStorage              pageStorage;
    mx::FrameStorage              layerStorage;
    std::optional<draw::DrawList> frame;
    std::optional<draw::DrawList> page;
    std::optional<draw::DrawList> layer;

    explicit Frame(const mx::InfusionApp& app) : frameStorage{app.budget()}, pageStorage{app.budget()}, layerStorage{app.layerBudget()} {}

    /// One frame from one snapshot (ADR-094): the host settles what it holds, the three screens are recorded from that
    /// snapshot, and the frame is captured only if all three were.
    [[nodiscard]] bool record(mx::InfusionApp& app) {
        frame.reset();
        page.reset();
        layer.reset();
        if (!app.settle()) {
            std::cerr << std::format("infusion: '{}' could not settle a snapshot for its frame\n", app.screen());
            return false;
        }
        auto layerList = app.recordLayer(layerStorage);
        auto frameList = app.recordFrame(frameStorage);
        auto pageList  = app.recordPage(pageStorage);
        if (!layerList || !frameList || !pageList) {
            app.abandon();
            std::cerr << std::format("infusion: '{}' refused its frame: {}\n",
                                     app.screen(),
                                     ms::describe(!layerList ? layerList.error() : !frameList ? frameList.error() : pageList.error()));
            return false;
        }
        if (!app.captured().has_value()) {
            std::cerr << std::format("infusion: '{}' recorded a frame its snapshot could not be captured for\n", app.screen());
            return false;
        }
        layer.emplace(std::move(*layerList));
        frame.emplace(std::move(*frameList));
        page.emplace(std::move(*pageList));
        return true;
    }
};

constexpr std::array<std::string_view, 7> pageIds{"infusion-home", "infusion-drug", "infusion-rate", "infusion-bolus", "infusion-limits", "infusion-alarms", "infusion-device"};

[[nodiscard]] std::unique_ptr<mx::InfusionApp> makeApp(const mx::InfusionAssets& assets) {
    return std::make_unique<mx::InfusionApp>(assets);
}

/// Every page, locale, theme and arrangement records a frame whose lists all come from compiled screens.
int runCheck(const mx::InfusionAssets& assets) {
    auto app = makeApp(assets);
    std::size_t frames = 0;
    for (std::size_t locale = 0; locale < mx::infusionLocales.size(); ++locale) {
        for (std::size_t theme = 0; theme < mx::infusionThemes.size(); ++theme) {
            for (const bool rtl : {false, true}) {
                if (rtl && theme != 0) {
                    continue;
                }
                if (!app->show(locale, theme, rtl)) {
                    return 1;
                }
                Frame frame{*app};
                for (const std::string_view id : pageIds) {
                    expect(app->open(id), "the product opens each of its pages");
                    if (!frame.record(*app)) {
                        return 1;
                    }
                    ++frames;
                    // A list the host did not record from a compiled screen could not be here: the frame is the two
                    // lists the screens drew, and each paints.
                    expect(!frame.frame->commands().empty(), "the frame paints");
                    expect(!frame.page->commands().empty() || id == "infusion-alarms", "a page paints");
                    expect(frame.frame->vertices().size() <= app->frameScreen().budget.maxVertices, "the frame stays within its compiled budget");
                    expect(frame.page->vertices().size() <= app->pageScreen().budget.maxVertices, "a page stays within its compiled budget");
                    expect(frame.layer->commands().empty(), "no layer is open on a page");
                }
            }
        }
    }

    // The operator's path: locked at the start, unlocked by a hold, then by pointer through the compiled graph.
    if (!app->show(0, 0, false)) {
        return 1;
    }
    static_cast<void>(app->open("infusion-home"));
    expect(app->locked(), "the screen starts locked");
    std::uint64_t now = 0;
    const auto    nav = [&](std::string_view node) {
        const auto point = mx::InfusionApp::centre(app->frameScreen(), node);
        expect(point.has_value(), "the frame has the navigation control");
        if (point) {
            now += 100;
            app->tap(point->x, point->y, now);
        }
    };
    nav("nav-drug");
    expect(app->screen() == "infusion-home", "nothing resolves while the screen is locked");
    if (const auto guard = app->framePart("guard", "handle")) {
        now += 1000;  // a press soon after a release is taken for bounce
        app->pointer(ms::PointerKind::Down, guard->x, guard->y, now);
        now += 500;
        app->advance(now);
        expect(app->locked(), "a short hold does not unlock");
        now += 1600;  // the hold is 2000 ms, and one held far past it is abandoned
        app->advance(now);
        app->pointer(ms::PointerKind::Up, guard->x, guard->y, now);
        app->advance(now + 10);
    }
    expect(!app->locked(), "the full hold unlocks");
    for (const std::string_view node : {"nav-drug", "nav-rate", "nav-bolus", "nav-limits", "nav-alarms", "nav-device", "nav-home"}) {
        nav(node);
    }
    expect(app->screen() == "infusion-home", "the frame's buttons walk the compiled graph back home");
    nav("nav-drug");
    expect(app->screen() == "infusion-drug", "the drug button leads to the drug page");
    if (const auto apply = mx::InfusionApp::centre(app->pageScreen(), "apply")) {
        now += 100;
        app->tap(apply->x, apply->y, now);
    }
    expect(app->layer() == "infusion-drug-dialog", "apply opens the dialog over the drug page");
    Frame layered{*app};
    expect(layered.record(*app) && !layered.layer->commands().empty(), "the open layer is drawn by its compiled screen");
    nav("nav-home");
    expect(app->screen() == "infusion-drug", "nothing beneath a layer resolves");
    // Cancel closes the layer and changes nothing: the drug chosen on the page is not yet in force.
    if (const auto cancel = app->dialogPart("1")) {
        now += 1000;
        app->advance(now);
        app->tap(cancel->x, cancel->y, now);
        now += 1000;
        app->advance(now);
    }
    expect(app->layer().empty(), "an answer closes the dialog");
    expect(app->drugInForce() == 0 && app->concentrationInForce() == 0, "Cancel changes nothing");
    expect(!app->events().empty() && app->events().back() == "infusion-drug-dialog: answer=Cancel", "the answer is handed to the host before the layer closes");
    // Choose the third drug on the page, ask again and confirm: only Confirm puts it in force.
    if (const auto row = app->pagePart("drug-list", "2")) {
        now += 1000;
        app->tap(row->x, row->y, now);
    }
    expect(app->drugInForce() == 0, "choosing on the page does not put a drug in force");
    if (const auto apply = mx::InfusionApp::centre(app->pageScreen(), "apply")) {
        now += 1000;
        app->tap(apply->x, apply->y, now);
    }
    expect(app->layer() == "infusion-drug-dialog", "apply opens the dialog again");
    if (const auto confirm = app->dialogPart("0")) {
        now += 1000;
        app->advance(now);
        app->tap(confirm->x, confirm->y, now);
        now += 1000;
        app->advance(now);
    }
    expect(app->layer().empty(), "Confirm closes the dialog");
    expect(app->drugInForce() == 2, "Confirm puts the chosen drug in force");
    expect(std::ranges::any_of(app->events(), [](const std::string& line) { return line == "infusion-drug-dialog: answer=Confirm"; }), "the Confirm answer reached the host");

    // A confirmed start reaches the host with its trace: two steps, and the stop is one press.
    nav("nav-home");
    expect(app->screen() == "infusion-home", "home again");
    {
        const auto idle = app->boundValue(0, "remaining");
        now += 20'000;
        app->advance(now);
        expect(idle && app->boundValue(0, "remaining") == idle, "the countdown holds still until a start is confirmed");
    }
    if (const auto start = mx::InfusionApp::centre(app->pageScreen(), "start")) {
        now += 1000;
        app->tap(start->x, start->y, now);
        expect(!std::ranges::any_of(app->events(), [](const std::string& line) { return line.contains("node=start"); }), "one press of a start is not a start");
        now += 400;
        app->advance(now);
        app->tap(start->x, start->y, now);
        app->advance(now + 10);
    }
    expect(std::ranges::any_of(app->events(), [](const std::string& line) { return line.contains("node=start requirement=SRS-IC-START"); }),
           "the confirmed start reaches the host with its trace");
    expect(app->runStateInForce() == 1, "a confirmed start puts the infusion in the running state the home page shows");
    {
        const auto running = app->boundValue(0, "remaining");
        now += 10'000;
        app->advance(now);
        const auto later = app->boundValue(0, "remaining");
        expect(running && later && *running - *later >= 9'000, "the countdown decreases while running");
    }
    if (const auto stop = mx::InfusionApp::centre(app->pageScreen(), "stop")) {
        now += 1000;
        app->tap(stop->x, stop->y, now);
        app->advance(now + 10);
    }
    expect(std::ranges::any_of(app->events(), [](const std::string& line) { return line.contains("node=stop"); }), "the stop reaches the host");
    expect(app->runStateInForce() == 0, "a stop puts it back to stopped");
    {
        const auto held = app->boundValue(0, "remaining");
        now += 15'000;
        app->advance(now);
        expect(held && app->boundValue(0, "remaining") == held, "the remaining time is constant after a confirmed stop");
        if (!app->show(1, 0, false)) {
            return 1;
        }
        static_cast<void>(app->open("infusion-home"));
        now += 5'000;
        app->advance(now);
        expect(held && app->boundValue(0, "remaining") == held, "a stopped countdown stays stopped through a presentation change");
        const auto start = mx::InfusionApp::centre(app->pageScreen(), "start");
        if (start) {
            now += 1000;
            app->tap(start->x, start->y, now);
            now += 400;
            app->advance(now);
            app->tap(start->x, start->y, now);
            app->advance(now + 10);
        }
        expect(app->runStateInForce() == 1, "the infusion is started again");
        const auto again = app->boundValue(0, "remaining");
        now += 5'000;
        app->advance(now);
        const auto after = app->boundValue(0, "remaining");
        expect(again && after && *again - *after >= 4'000, "a started countdown runs again from the value it held");
        if (!app->show(0, 0, false)) {
            return 1;
        }
        static_cast<void>(app->open("infusion-home"));
        const auto kept = app->boundValue(0, "remaining");
        now += 5'000;
        app->advance(now);
        const auto ran = app->boundValue(0, "remaining");
        expect(kept && ran && *kept - *ran >= 4'000, "a running countdown keeps running through a presentation change");
    }
    // A host-initiated page change cancels what was armed on the page left: the first press of a start does not survive it.
    {
        const bool wasRunning = app->runStateInForce() == 1;
        static_cast<void>(app->open("infusion-home"));
        if (wasRunning) {
            const auto stop = mx::InfusionApp::centre(app->pageScreen(), "stop");
            if (stop) {
                now += 1000;
                app->tap(stop->x, stop->y, now);
                app->advance(now + 10);
            }
            expect(app->runStateInForce() == 0 || !stop, "the infusion is stopped for the armed-start check");
        }
        static_cast<void>(app->open("infusion-home"));
        if (const auto start = mx::InfusionApp::centre(app->pageScreen(), "start")) {
            now += 1000;
            app->tap(start->x, start->y, now);  // armed: the first of two presses
            static_cast<void>(app->open("infusion-device"));
            static_cast<void>(app->open("infusion-home"));
            now += 400;
            app->advance(now);
            app->tap(start->x, start->y, now);
            app->advance(now + 10);
            expect(app->runStateInForce() == 0, "a press after a host-initiated page change and return does not confirm the old start");
            // A fresh pair of presses starts it again, so what follows still sees a running countdown.
            now += 1000;
            app->tap(start->x, start->y, now);
            now += 400;
            app->advance(now);
            app->tap(start->x, start->y, now);
            app->advance(now + 10);
            expect(app->runStateInForce() == 1, "two presses on the page after the change start the infusion");
        }
    }

    // The frame's banner and the alarms page read one list: an acknowledgement the host receives changes both.
    const auto frameBytes = [&]() {
        Frame shown{*app};
        std::vector<std::byte> bytes;
        if (shown.record(*app)) {
            const auto raw = std::as_bytes(shown.frame->vertices());
            bytes.assign(raw.begin(), raw.end());
        }
        return bytes;
    };
    const auto bannerBefore = frameBytes();
    expect(app->unacknowledgedAlarms() == 2 && !app->audioPaused(), "two alarms are unacknowledged at the start");
    // Alarm requests are the host's to act on: they arrive as events too.
    nav("nav-alarms");
    for (const std::string_view node : {"acknowledge", "pause-audio"}) {
        if (const auto point = mx::InfusionApp::centre(app->pageScreen(), node)) {
            now += 1000;
            app->tap(point->x, point->y, now);
            app->advance(now + 10);
        }
        expect(std::ranges::any_of(app->events(), [&](const std::string& line) { return line.contains(std::format("node={}", node)); }),
               "an alarm request reaches the host");
    }
    expect(app->unacknowledgedAlarms() == 1 && app->audioPaused(), "the host acknowledged the most urgent alarm and paused the audio");
    expect(frameBytes() != bannerBefore, "the frame's banner follows the acknowledgement: it now shows the next unacknowledged alarm");

    // Nothing armed survives a move: arm the start, leave and return within its time, and one press only arms again.
    const auto count = [&](std::string_view needle) {
        return std::ranges::count_if(app->events(), [&](const std::string& line) { return line.contains(needle); });
    };
    nav("nav-home");
    const auto startsBefore = count("node=start");
    if (const auto start = mx::InfusionApp::centre(app->pageScreen(), "start")) {
        now += 1000;
        app->tap(start->x, start->y, now);  // armed
        nav("nav-rate");
        nav("nav-home");
        now += 400;
        app->advance(now);
        app->tap(start->x, start->y, now);  // would have completed the old confirmation
        app->advance(now + 10);
        expect(count("node=start") == startsBefore, "a start armed before a move is not completed after it");
        // Focus lost while armed ends it too.
        now += 1000;
        app->advance(now);
        app->loseFocus(now);
        now += 400;
        app->advance(now);
        app->tap(start->x, start->y, now);
        app->advance(now + 10);
        expect(count("node=start") == startsBefore, "a start armed before focus was lost is not completed after it");
    }

    // What the home page shows is what the host validated: its draw list is taken before and after a confirmed rate.
    const auto homeBytes = [&]() {
        nav("nav-home");
        Frame shown{*app};
        std::vector<std::byte> bytes;
        if (shown.record(*app)) {
            const auto raw = std::as_bytes(shown.page->vertices());
            bytes.assign(raw.begin(), raw.end());
        }
        return bytes;
    };
    const auto homeBefore = homeBytes();
    expect(!homeBefore.empty(), "the home page records");

    // A quantity is read back and confirmed once, and its payload reaches the host whole.
    nav("nav-rate");
    const auto press = [&](std::string_view node, std::string_view part) {
        if (const auto point = app->pagePart(node, part)) {
            now += 1000;
            app->tap(point->x, point->y, now);
            app->advance(now + 10);
        } else {
            expect(false, "the part to press exists");
        }
    };
    for (const std::string_view key : {"0", "2", "9", "4", "commit"}) {
        press("rate-keys", key);  // 13.5, read back
    }
    nav("nav-home");  // a read-back left open is cancelled by the move
    nav("nav-rate");
    now += 1000;
    press("rate", "confirm");
    expect(count("quantity committed") == 0, "a read-back abandoned by a move confirms nothing");
    for (const std::string_view key : {"0", "2", "9", "4", "commit"}) {
        press("rate-keys", key);
    }
    now += 1000;
    app->advance(now);
    press("rate", "confirm");
    expect(count("quantity committed node=rate source=infusion.rate.entry requirement=SRS-IC-ENTRY-RATE unit=mL-per-h value=135 digits=1") == 1,
           "the confirmed quantity reaches the host with its node, value, unit and requirement");

    expect(app->rateInForce() == 135, "the confirmed rate is the one in force");
    expect(homeBytes() != homeBefore, "the home page shows the confirmed rate, not the demonstration one");

    // An alarm limit: one track pressed proposes a value, the second answer confirms it, and the payload arrives whole.
    nav("nav-limits");
    if (const auto from = app->pagePart("pressure-limits", "high")) {
        if (const auto to = app->pagePart("pressure-limits", "high-end")) {
            now += 1000;
            app->pointer(ms::PointerKind::Down, from->x, from->y, now);
            app->pointer(ms::PointerKind::Move, to->x, to->y, now);
            app->pointer(ms::PointerKind::Up, to->x, to->y, now);
            app->advance(now + 10);
        }
    }
    now += 1000;
    app->advance(now);
    press("pressure-limits", "confirm");
    expect(count("limit committed node=pressure-limits") == 1 && count("requirement=SRS-IC-LIMIT-PRESSURE") >= 1 && count("unit=mmHg") >= 1,
           "the confirmed limit reaches the host with its node, side, value, unit and requirement");

    // The time left runs on through a change of presentation instead of restarting.
    now += 60'000;
    app->advance(now);
    nav("nav-home");
    const auto leftBefore = app->boundValue(0, "remaining");
    expect(leftBefore.has_value() && *leftBefore < 5'400'000, "the countdown has run down");
    // A change of presentation keeps what the host validated and ends only what was pending.
    const auto limitsBefore = app->pressureLimitsInForce();
    const std::string shownBefore{app->screen()};
    const auto journal      = app->events().size();
    expect(limitsBefore.second != 300, "the confirmed limit differs from the demonstration one");
    if (!app->show(1, 1, false)) {
        return 1;
    }
    {
        const auto leftAfter = app->boundValue(0, "remaining");
        expect(leftAfter.has_value() && leftBefore.has_value() && *leftAfter <= *leftBefore && *leftBefore - *leftAfter <= 1000,
               "the countdown keeps the time left through a presentation change");
        expect(app->unacknowledgedAlarms() == 1 && app->audioPaused(), "the alarm state is kept through a presentation change");
    }
    expect(app->rateInForce() == 135 && app->drugInForce() == 2, "a new locale and theme keep the rate and the drug in force");
    expect(app->pressureLimitsInForce() == limitsBefore, "a new locale and theme keep the limits in force");
    expect(app->events().size() == journal, "a new locale and theme keep the journal");
    expect(app->boundValue(2, "rate") == 135, "the rate page is bound to the confirmed rate in the new locale");
    expect(app->boundValue(4, "pressure-limits") == limitsBefore.first, "the limits page is bound to the confirmed limits");
    expect(app->screen() == shownBefore, "a presentation change reopens the page that was shown");
    expect(!app->locked(), "the lock state is kept through the change");

    // An index outside the set is refused and nothing changes.
    const auto rateBefore = app->rateInForce();
    expect(!app->show(mx::infusionLocales.size(), 0, false), "a locale outside the approved set is refused");
    expect(!app->show(0, mx::infusionThemes.size(), false), "a theme outside the set is refused");
    expect(app->rateInForce() == rateBefore && app->screen() == shownBefore && !app->locked(), "a refused presentation changes nothing");

    // A press begun on a navigation button does not cross a locale: its release afterwards activates nothing.
    if (!app->show(0, 0, false)) {
        return 1;
    }
    static_cast<void>(app->open("infusion-home"));
    if (const auto button = mx::InfusionApp::centre(app->frameScreen(), "nav-drug")) {
        now += 1000;
        app->pointer(ms::PointerKind::Down, button->x, button->y, now);
        if (!app->show(1, 0, false)) {
            return 1;
        }
        app->pointer(ms::PointerKind::Up, button->x, button->y, now);
        expect(app->screen() == "infusion-home", "a press begun before a locale change is not completed after it");
    }

    // One rule routes a gesture: it belongs to where it began until its release.
    // A press begun on a navigation button and released elsewhere navigates nowhere, and a later release on the button does not either.
    nav("nav-home");
    if (const auto button = mx::InfusionApp::centre(app->frameScreen(), "nav-drug")) {
        now += 1000;
        app->pointer(ms::PointerKind::Down, button->x, button->y, now);
        app->pointer(ms::PointerKind::Up, 640, 700, now);
        app->pointer(ms::PointerKind::Up, button->x, button->y, now);
        expect(app->screen() == "infusion-home", "a press released elsewhere leaves nothing armed on the button");
    }
    // A hold begun on a page control belongs to the page: leaving the control (over a frame button) and returning does not confirm.
    nav("nav-bolus");
    const auto bolusBefore = count("node=give-bolus");
    const auto hold        = app->pagePart("give-bolus", "");
    const auto over        = mx::InfusionApp::centre(app->frameScreen(), "nav-limits");
    expect(hold.has_value() && over.has_value(), "the hold control and a frame button exist");
    if (hold && over) {
        now += 1000;
        app->pointer(ms::PointerKind::Down, hold->x, hold->y, now);
        app->pointer(ms::PointerKind::Move, over->x, over->y, now);
        now += 2100;
        app->advance(now);
        app->pointer(ms::PointerKind::Move, hold->x, hold->y, now);
        app->pointer(ms::PointerKind::Up, hold->x, hold->y, now);
        app->advance(now + 10);
        expect(count("node=give-bolus") == bolusBefore, "a hold that left its control does not confirm after it returns");
        expect(app->screen() == "infusion-bolus", "moving over a frame button navigates nowhere");
        // The control: the same hold kept on the control confirms.
        now += 1000;
        app->pointer(ms::PointerKind::Down, hold->x, hold->y, now);
        now += 2100;
        app->advance(now);
        app->pointer(ms::PointerKind::Up, hold->x, hold->y, now);
        app->advance(now + 10);
        expect(count("node=give-bolus") == bolusBefore + 1, "a hold kept on its control confirms");
    }

    // The countdown runs while its page is hidden: leave home, let time pass, come back (and again with a locale change away from home).
    if (!app->show(0, 0, false)) {
        return 1;
    }
    static_cast<void>(app->open("infusion-home"));
    now += 1000;  // the host clock never goes back
    app->advance(now);
    const auto startLeft = app->boundValue(0, "remaining");
    nav("nav-device");
    now += 30'000;
    app->advance(now);
    nav("nav-home");
    const auto backLeft = app->boundValue(0, "remaining");
    expect(startLeft && backLeft && *startLeft - *backLeft >= 29'000, "the countdown ran while its page was hidden");
    nav("nav-device");
    now += 30'000;
    app->advance(now);
    if (!app->show(2, 2, false)) {
        return 1;
    }
    const auto rebuiltLeft = app->boundValue(0, "remaining");
    expect(backLeft && rebuiltLeft && *backLeft - *rebuiltLeft >= 29'000, "a presentation change away from home keeps the time that passed");

    // The device page requires a snapshot (#437, ADR-094): it draws only from the one the host settled for this frame.
    {
        expect(app->screen() == "infusion-device", "the device page is shown");
        mx::FrameStorage storage{app->budget()};
        app->abandon();
        const auto unsettled = app->recordPage(storage);
        expect(!unsettled && unsettled.error() == ms::ScreenError::SnapshotRequired, "the device page draws nothing with no snapshot");
        expect(app->settle(), "the host settles a snapshot");
        expect(app->recordPage(storage).has_value(), "the device page draws from the settled snapshot");
        const auto first = app->captured();
        expect(first.has_value(), "the frame is captured");
        const auto spent = app->recordPage(storage);
        expect(!spent && spent.error() == ms::ScreenError::SnapshotRequired, "a captured snapshot draws no second frame");
        expect(app->settle() && app->recordPage(storage).has_value(), "the next frame takes a snapshot of its own");
        const auto second = app->captured();
        expect(first && second && *second == *first + 1, "each captured frame follows the last");
        // An update after the snapshot was settled ends it: values read after a change never carry its identity.
        expect(app->settle(), "the host settles a snapshot");
        now += 10;
        app->advance(now);
        const auto changed = app->recordPage(storage);
        expect(!changed && changed.error() == ms::ScreenError::SnapshotRequired, "a snapshot settled before an update draws nothing after it");
    }

    // A presentation change away from home keeps the page and closes an open layer.
    nav("nav-drug");
    if (const auto apply = mx::InfusionApp::centre(app->pageScreen(), "apply")) {
        now += 1000;
        app->tap(apply->x, apply->y, now);
    }
    expect(app->layer() == "infusion-drug-dialog", "the dialog is open before the change");
    if (!app->show(3, 1, false)) {
        return 1;
    }
    expect(app->screen() == "infusion-drug" && app->layer().empty(), "the drug page is reopened and the layer closed");
    nav("nav-limits");
    if (!app->show(0, 0, true)) {
        return 1;
    }
    expect(app->screen() == "infusion-limits", "a change of arrangement keeps the page");

    // The rebuilt countdown runs from the moment of the change, not from the next update.
    now += 1000;
    app->advance(now);
    if (!app->show(1, 1, false)) {
        return 1;
    }
    static_cast<void>(app->open("infusion-home"));
    const auto atShow = app->boundValue(0, "remaining");
    now += 5000;
    app->advance(now);
    const auto later = app->boundValue(0, "remaining");
    expect(atShow && later && *atShow - *later >= 5000, "the interval after a presentation change is not lost");

    if (passed) {
        std::println("infusion check: {} frames recorded from compiled screens in every locale, theme and arrangement; the lock, the "
                     "graph and the layer behaved",
                     frames);
    }
    return passed ? 0 : 1;
}

/// Headless images of every page, for a person to review.
int runRender(const mx::InfusionAssets& assets, const std::filesystem::path& directory) {
    auto app = makeApp(assets);
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        std::cerr << "infusion: cannot create " << directory.string() << ": " << error.message() << '\n';
        return 1;
    }
    if (!app->show(0, 0, false)) {
        return 1;
    }
    const core::Extent2D surface{app->frameScreen().surfaceWidth, app->frameScreen().surfaceHeight};
    auto                 boot = mx::VulkanBoot::headless();
    if (!boot) {
        std::cerr << "infusion: headless Vulkan boot failed: " << boot.error().what << '\n';
        return 1;
    }
    auto target = rnd::OffscreenTarget::create(boot->device(), boot->physicalDevice(), surface, boot->graphicsFamily());
    if (!target) {
        std::cerr << "infusion: offscreen target failed: " << rnd::describe(target.error()) << '\n';
        return 1;
    }
    rnd::VulkanRenderContext context{};
    context.device           = boot->device();
    context.physicalDevice   = boot->physicalDevice();
    context.renderPass       = target->renderPass();
    context.queue            = boot->graphicsQueue();
    context.queueFamilyIndex = boot->graphicsFamily();
    context.viewport         = surface;
    const auto shader        = mdux::shader::generated::mdux_ui::package();
    const auto make          = [&](const draw::DrawBudget& room) {
        return rnd::UiRenderer::createWithCoverageAtlas(
            context, shader, room, assets.atlas, assets.font.atlas.width, assets.font.atlas.height * assets.font.atlas.pageCount);
    };
    auto frameRenderer = make(app->budget());
    auto pageRenderer  = make(app->budget());
    auto layerRenderer = make(app->layerBudget());
    if (!frameRenderer || !pageRenderer || !layerRenderer) {
        std::cerr << "infusion: could not create a renderer\n";
        return 1;
    }
    Frame       frame{*app};
    std::size_t written = 0;
    for (std::size_t locale = 0; locale < mx::infusionLocales.size(); ++locale) {
        for (std::size_t theme = 0; theme < mx::infusionThemes.size(); ++theme) {
            if (!app->show(locale, theme, false)) {
                return 1;
            }
            for (const std::string_view id : pageIds) {
                if (!app->open(id) || !frame.record(*app)) {
                    return 1;
                }
                struct Recording {
                    const Frame* frame;
                    rnd::UiRenderer* frameRenderer;
                    rnd::UiRenderer* pageRenderer;
                    rnd::UiRenderer* layerRenderer;
                    bool recorded;
                } recording{&frame, &*frameRenderer, &*pageRenderer, &*layerRenderer, false};
                const auto pixels = target->renderAndRead(
                    boot->graphicsQueue(),
                    app->ground(),
                    [](VkCommandBuffer commands, void* state) {
                        auto* held     = static_cast<Recording*>(state);
                        const auto first  = held->frameRenderer->record(commands, *held->frame->frame);
                        const auto second = held->pageRenderer->record(commands, *held->frame->page);
                        const bool third  = held->frame->layer->commands().empty() || held->layerRenderer->record(commands, *held->frame->layer).has_value();
                        held->recorded    = first.has_value() && second.has_value() && third;
                    },
                    &recording);
                if (!pixels || !recording.recorded) {
                    std::cerr << std::format("infusion: '{}' did not render\n", id);
                    return 1;
                }
                if (std::ranges::all_of(*pixels, [&](core::ColorRgba8 pixel) { return pixel == app->ground(); })) {
                    std::cerr << std::format("infusion: '{}' painted nothing\n", id);
                    return 1;
                }
                const std::string name = std::format("{}-{}-{}.png", id, mx::infusionLocales[locale], mx::infusionThemes[theme]);
                if (!mx::writePng(directory / name, *pixels, static_cast<std::uint32_t>(surface.width), static_cast<std::uint32_t>(surface.height))) {
                    std::cerr << "infusion: cannot write " << name << '\n';
                    return 1;
                }
                ++written;
            }
        }
    }
    std::println("infusion: wrote {} images to {}", written, directory.string());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    auto assets = mx::InfusionAssets::load();
    if (!assets) {
        return 1;
    }
    std::optional<std::filesystem::path> render;
    bool                                 check = false;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--check") {
            check = true;
        } else if (argument.starts_with("--render=")) {
            render = std::filesystem::path{std::string{argument.substr(9)}};
        } else {
            std::cerr << "usage: InfusionControllerExample --check | --render=<dir>\n";
            return 2;
        }
    }
    if (check) {
        return runCheck(*assets);
    }
    if (render) {
        return runRender(*assets, *render);
    }
    std::cerr << "usage: InfusionControllerExample --check | --render=<dir>\n";
    return 2;
}
