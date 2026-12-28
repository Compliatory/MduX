// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-10
//
// MduX — tools/verify-scenario
// Role: Replay, capture rendering, obligation enumeration and reconciliation for mdux-verify-scenario.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read ScenarioDriver.hpp and ADR-021 first. Replay must use bytes read from generated/ on disk, whose digests are
//      recorded; swapping in a compiled-in constexpr copy makes the evidence name files it never rendered.
//
// **Not a module.** It links the examples-zone replay glue, which is global-module; a module
// implementation unit would attach a declaration of it to the module and Clang would reject the
// linkage mismatch. So this is an ordinary translation unit that `import`s the modules it needs and
// `#include`s the rest in ordinary code. See `ScenarioDriver.hpp`.
//
// ## Everything is read from `generated/` on disk
//
// The verifier records the digest of each artifact it read as evidence, so it must render and replay
// against **those** bytes, not a `constexpr` copy compiled into the tool: it reconstructs the
// `CompiledScenario` from `scenario.json` with the shared `mdux.tools.scenario` reader, and loads
// the screen, goldens and the shader / font / text / image packages with `mdux-verify-ui`'s own
// loaders (`mdux.tools.verify.artifacts`). The executable embeds nothing screen- or
// scenario-specific.

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.image.schema;
import mdux.medui.field;
import mdux.medui.input;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.confirm;
import mdux.medui.limits;
import mdux.medui.lock;
import mdux.medui.quantity;
import mdux.medui.screen;
import mdux.medui.trace;
import mdux.medui.viewport;
import mdux.medui.scenario;
import mdux.render.offscreen;
import mdux.render.vulkan;
import mdux.shader.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.package;
import mdux.tools.scenario;
import mdux.tools.scenario.script;
import mdux.tools.verify.artifacts;
import mdux.tools.verify.diff;
import mdux.tools.verify.driver;
import mdux.verify;

// After `import std;`, in ordinary code: `<vulkan/vulkan.h>`, the shared headless device, and the
// examples-support replay glue (every entity in these headers is `inline` or a type - no link
// symbol, and no embedded blob or generated module is named).
#include "ScenarioDriver.hpp"

#include <vulkan/vulkan.h>

#include "HeadlessDevice.hpp"
#include "support/MonitorApp.hpp"
#include "support/MonitorFrame.hpp"
#include "support/ScenarioReplay.hpp"
#include "support/PanelReplay.hpp"

namespace mdux::tools::verify::scenario {
namespace {

namespace cli = mdux::tools::cli;
namespace ms  = mdux::medui;
namespace mv  = mdux::verify;
namespace mx  = mdux::examples;
namespace rnd = mdux::render;
namespace sc  = mdux::tools::scenario;

void report(std::vector<cli::Diagnostic>& diagnostics, const std::filesystem::path& file, std::string code, std::string message, std::string fix = {}) {
    diagnostics.push_back(cli::Diagnostic{.file     = file.generic_string(),
                                          .code     = std::move(code),
                                          .severity = cli::Severity::Error,
                                          .message  = std::move(message),
                                          .fixHint  = std::move(fix)});
}

void warn(std::vector<cli::Diagnostic>& diagnostics, const std::filesystem::path& file, std::string code, std::string message) {
    diagnostics.push_back(cli::Diagnostic{.file     = file.generic_string(),
                                          .code     = std::move(code),
                                          .severity = cli::Severity::Warning,
                                          .message  = std::move(message),
                                          .fixHint  = {}});
}

[[nodiscard]] std::string sha256Hex(std::span<const std::byte> bytes) {
    const auto digest = mdux::evidence::toHex(mdux::evidence::sha256(bytes));
    return std::string{digest.data(), digest.size()};
}

[[nodiscard]] std::filesystem::path normalize(std::filesystem::path path) {
    path = path.lexically_normal();
    while (!path.has_filename()) {
        const std::filesystem::path parent = path.parent_path();
        if (parent == path) {
            break;
        }
        path = parent;
    }
    return path;
}

// ---------------------------------------------------------------------------
// Rebuilding a `CompiledScenario` from the committed `scenario.json` on disk.
// ---------------------------------------------------------------------------

/// The `CompiledScenario` the verifier replays, rebuilt from a parsed `Script` rather than from a
/// `constexpr` module - so every value, event coordinate and expectation it checks is the one the
/// committed JSON carries. Spans view `script`, which the caller keeps alive; `steps` and the two
/// name-view vectors are owned here.
struct OwnedScenario {
    sc::Script                    script;
    std::vector<ms::ScenarioStep> steps;
    std::vector<std::string_view> requirementViews;
    std::vector<std::string_view> captureViews;

    explicit OwnedScenario(sc::Script parsed) : script{std::move(parsed)} {
        requirementViews.assign(script.requirements.begin(), script.requirements.end());
        captureViews.assign(script.captureNames.begin(), script.captureNames.end());
        steps.reserve(script.steps.size());
        for (const sc::ScriptStep& s : script.steps) {
            ms::ScenarioStep step{.kind = s.kind, .frames = s.frames};
            switch (s.kind) {
                case ms::StepKind::Pointer:
                    step.pointer   = s.pointer;
                    step.stateNode = s.stateNode;
                    step.part      = s.part;
                    break;
                case ms::StepKind::Bind:
                    step.stateNode = s.stateNode;
                    step.hasBound  = s.hasBound;
                    step.bound     = s.bound;
                    step.boundUpper = s.boundUpper;
                    break;
                case ms::StepKind::Wait:
                    step.waitMs = s.waitMs;
                    break;
                case ms::StepKind::Motion:
                    step.stateValue = s.stateValue;
                    break;
                case ms::StepKind::Locale:
                    step.locale     = s.stateNode;
                    step.stateValue = s.stateValue;
                    break;
                case ms::StepKind::Turn:
                    step.stateNode = s.stateNode;
                    step.bound     = s.bound;
                    break;
                case ms::StepKind::Key:
                    step.key = s.key;
                    break;
                case ms::StepKind::Rotary:
                    step.rotary = s.rotary;
                    break;
                case ms::StepKind::Text:
                    step.text = s.text;
                    break;
                case ms::StepKind::Focus:
                    step.focus = ms::FocusEvent{.kind = s.focusKind, .nodeId = s.focusNode};
                    break;
                case ms::StepKind::Capture:
                    step.capture = s.capture;
                    break;
                case ms::StepKind::Expect:
                    step.expect = ms::Expectation{
                        .kind          = s.expect.kind,
                        .clock         = s.expect.clock,
                        .fieldValue    = std::span<const char32_t>{s.expect.fieldValue.data(), s.expect.fieldValue.size()},
                        .fieldHasCaret = s.expect.fieldHasCaret,
                        .caret         = s.expect.caret,
                        .count         = s.expect.count,
                        .nodeId        = s.expect.nodeId,
                        .event         = s.expect.event,
                        .requirement   = s.expect.requirement,
                        .mode          = s.expect.mode,
                        .source        = s.expect.source,
                        .value         = s.expect.value,
                        .upper         = s.expect.upper,
                        .statField     = s.expect.statField,
                        .flag          = s.expect.flag
                    };
                    break;
                case ms::StepKind::Interaction:
                case ms::StepKind::Quality:
                    step.stateNode  = s.stateNode;
                    step.stateValue = s.stateValue;
                    break;
                case ms::StepKind::Advance:
                    break;
            }
            steps.push_back(step);
        }
    }
    OwnedScenario(const OwnedScenario&)            = delete;
    OwnedScenario& operator=(const OwnedScenario&) = delete;

    [[nodiscard]] ms::CompiledScenario view() const noexcept {
        return ms::CompiledScenario{.id            = script.id,
                                    .screenId      = script.screenId,
                                    .schemaVersion = script.version,
                                    .pinnedClock   = script.clock,
                                    .sampleSeed    = script.sampleSeed,
                                    .requirements  = requirementViews,
                                    .captureNames  = captureViews,
                                    .steps         = steps,
                                    .productId     = script.productId};
    }
};

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

/// The command-buffer recorder `OffscreenTarget::renderAndRead()` calls, once, inside the pass.
struct Recording {
    rnd::UiRenderer*                renderer{nullptr};
    const mdux::draw::DrawList*     list{nullptr};
    std::optional<rnd::RenderError> error;
};

void recordFrame(VkCommandBuffer commandBuffer, void* context) {
    auto& recording = *static_cast<Recording*>(context);
    if (auto result = recording.renderer->record(commandBuffer, *recording.list); !result.has_value()) {
        recording.error = result.error();
    }
}

/// The monitor is the one screen replayed through its own application loop; every other screen is a
/// set of controls `PanelHost` operates (#486).
[[nodiscard]] bool isMonitor(const ms::ScreenPackage& screen) {
    return screen.id == "endoscope-monitor";
}

/**
 * @brief Whether the monitor draws `nodeId` with live data.
 *
 * A capture frame binds the pressure reading, the classifier state, the `patient-id` field, the
 * `wall-clock`, the ECG trace and, since #324, the `endoscope-view` waterfall (all in
 * `recordMonitorFrame()`).
 */
[[nodiscard]] bool monitorDrives(const ms::ScreenPackage& screen, std::string_view nodeId) {
    if (nodeId == mx::kPressureNode || nodeId == mx::kStatusNode || nodeId == mx::kPatientNode) {
        return true;
    }
    const ms::CompiledNode* node = screen.find(nodeId);
    return node != nullptr
           && (std::holds_alternative<ms::SignalTraceSpec>(node->payload) || std::holds_alternative<ms::ClockSpec>(node->payload)
               || std::holds_alternative<ms::VulkanViewportSpec>(node->payload));
}

/// Whether a scenario that binds or presses a part of `node` changes what it shows.
[[nodiscard]] bool showsItsValue(const ms::CompiledNode& node) {
    return std::holds_alternative<ms::SelectionSpec>(node.payload) || std::holds_alternative<ms::RangeSpec>(node.payload)
           || std::holds_alternative<ms::ChoiceSpec>(node.payload) || std::holds_alternative<ms::TableSpec>(node.payload);
}

/**
 * @brief The nodes whose *content* this scenario drives, in screen order.
 *
 * Those nodes render content the static screen gate never bound, so on a capture frame: golden
 * `Bounds` still applies where a golden exists (the node fills its box), golden `ColorHash` does
 * **not** (a value's glyphs or mark are a legitimate colour a ground-and-tint blend cannot be), and
 * the gate adds a `RegionPainted` check instead (ADR-021 decision 2) - computed straight from the
 * node's own compiled bounds, so it needs no golden at all.
 *
 * For a screen of controls that is every control whose value or view the scenario binds or presses,
 * and, for a `Dropdown` it presses, every node its list covers; on a screen with a `Drawer`, every node under it.
 */
[[nodiscard]] std::vector<std::string_view> sceneDrivenNodes(const ms::CompiledScenario& scenario, const ms::ScreenPackage& screen) {
    const auto driven = [&](const ms::CompiledNode& node) {
        if (isMonitor(screen)) {
            return monitorDrives(screen, node.id);
        }
        // `PanelHost` binds every field in every frame, and a press, a traversal key or a focus step
        // may reach any of them, so none shows what the static gate saw.
        if (std::holds_alternative<ms::TextInputSpec>(node.payload)) {
            return true;
        }
        // A `ConfirmAction` is armed, held or dragged by input that names no part of it (#540): its word and bar on a
        // capture are the gesture's. The static gate checks every one of those states.
        if (std::holds_alternative<ms::ConfirmSpec>(node.payload)) {
            return true;
        }
        // A quantity's entry is typed by input that names no part of it (#541): what it shows on a capture is the
        // entry's. The static gate checks every state of it.
        if (std::holds_alternative<ms::QuantitySpec>(node.payload)) {
            return true;
        }
        // A limit's edit is worked from the keys too (#542), and shows a proposal rather than a bound value.
        if (std::holds_alternative<ms::LimitSpec>(node.payload)) {
            return true;
        }
        // A date control (#489) shows only what the scenario bound: its words and digits are the scene's.
        if (std::holds_alternative<ms::DateTimeSpec>(node.payload)) {
            return true;
        }
        // A capture may show a `Drawer` open over this node (#534), or a `Toast` showing a notice over it (#536):
        // which capture does is the host's state.
        if (std::ranges::any_of(screen.nodes, [&](const ms::CompiledNode& holder) {
                return (std::holds_alternative<ms::DrawerSpec>(holder.payload) || std::holds_alternative<ms::ToastSpec>(holder.payload))
                       && ms::sharesPixel(holder.bounds, node.bounds);
            })) {
            return true;
        }
        return std::ranges::any_of(scenario.steps, [&](const ms::ScenarioStep& step) {
            const bool targets = step.kind == ms::StepKind::Bind || (step.kind == ms::StepKind::Pointer && !step.part.empty());
            if (!targets) {
                return false;
            }
            if (step.stateNode == node.id) {
                return showsItsValue(node);
            }
            const ms::CompiledNode* other = screen.find(step.stateNode);
            const auto*             list  = other != nullptr ? std::get_if<ms::SelectionSpec>(&other->payload) : nullptr;
            return list != nullptr && step.kind == ms::StepKind::Pointer && list->kind == ms::SelectionKind::Dropdown
                   && list->popup.x < node.bounds.x + node.bounds.width && node.bounds.x < list->popup.x + list->popup.width
                   && list->popup.y < node.bounds.y + node.bounds.height && node.bounds.y < list->popup.y + list->popup.height;
        });
    };
    std::vector<std::string_view> ids;
    for (const ms::CompiledNode& node : screen.nodes) {
        // A node on a tab or pager page may be hidden at a capture (#532): the static gate checks each page.
        if (node.page.owner == 0 && driven(node)) {
            ids.push_back(node.id);
        }
    }
    return ids;
}

/// True for a golden `ColorHash` obligation the scenario gate must not raise on a scene-driven node.
[[nodiscard]] bool skipRenderedObligation(std::span<const std::string_view> sceneNodes, std::string_view nodeId, std::string_view check) {
    return check == mv::spell(mv::CvCheck::ColorHash) && std::ranges::contains(sceneNodes, nodeId);
}

/**
 * @brief The text targets a capture of this scenario cannot check, by target id.
 *
 * A control's words are checked by the static gate on the view that shows each. A capture is one view:
 * the words of a control the scenario drives or covers may be on another page, and a word that needs
 * another frame of any control is not in this one. Their targets are listed as not meaningful.
 */
[[nodiscard]] std::vector<std::string> unseenWords(const ms::ScreenPackage& screen, std::span<const std::string_view> sceneNodes) {
    std::vector<std::string> unseen;
    if (isMonitor(screen)) {
        return unseen;
    }
    for (const auto& word : mdux::tools::verify::textTargets(screen).targets) {
        // A table's cell words are `<node>/text/<n>` or `<node>/state/<n>` (#492): which row shows which
        // is the host's data, so only the static gate, which binds its own rows, can check them.
        // So may the words on a tab or pager page, and which tab word is shown is the capture's own.
        const ms::CompiledNode* const owner = screen.find(word.owner);
        const bool                    paged = owner != nullptr && (owner->page.owner != 0 || std::holds_alternative<ms::PagedSpec>(owner->payload));
        // A `ScreenLock` writes its words only while locked, and the release word in their place once a hold has
        // lasted (#548): which a capture shows is the gesture's. The static gate checks every state.
        const bool locking = owner != nullptr && std::holds_alternative<ms::ScreenLockSpec>(owner->payload);
        if (paged || locking || word.frame != 0 || word.value != 0 || std::ranges::contains(sceneNodes, std::string_view{word.owner})
            || std::ranges::count(word.id, '/') > 1) {
            unseen.emplace_back(word.id);
        }
    }
    return unseen;
}

/// Whether a static obligation is not one a capture frame can be asked.
[[nodiscard]] bool skipCaptureObligation(std::span<const std::string_view> sceneNodes,
                                         std::span<const std::string>      unseen,
                                         std::string_view                  nodeId,
                                         std::string_view                  check) {
    const bool text = check != mv::spell(mv::CvCheck::ColorHash) && check != mv::spell(mv::CvCheck::Bounds);
    return skipRenderedObligation(sceneNodes, nodeId, check) || (text && std::ranges::any_of(unseen, [&](const std::string& id) { return id == nodeId; }));
}

/// The obligation an outcome discharges, as `reconcile()` keys them.
[[nodiscard]] Obligation obligationOf(const Outcome& outcome) {
    return Obligation{.kind       = outcome.kind,
                      .scope      = outcome.scope,
                      .capture    = outcome.capture,
                      .stepIndex  = outcome.stepIndex,
                      .expectKind = outcome.expectKind,
                      .nodeId     = outcome.nodeId,
                      .check      = outcome.check};
}

/// One rendered `Outcome` from a governed `CheckOutcome`, tagged for a capture and locale.
[[nodiscard]] Outcome rendered(std::string capture, std::string scope, const mv::CheckOutcome& checked) {
    return Outcome{.kind       = ObligationKind::Rendered,
                   .scope      = std::move(scope),
                   .capture    = std::move(capture),
                   .stepIndex  = 0,
                   .expectKind = {},
                   .nodeId     = std::string{checked.nodeId},
                   .check      = std::string{checked.check},
                   .held       = checked.held(),
                   .finding    = checked.finding,
                   .profile    = checked.profile};
}

}  // namespace

std::vector<std::string_view> statedAt(const ms::CompiledScenario& scenario, std::string_view capture) {
    struct Held {
        std::string_view nodeId;
        std::uint8_t     interaction{0};
        std::uint8_t     quality{0};
    };
    std::vector<Held> held;
    for (const ms::ScenarioStep& step : scenario.steps) {
        if (step.kind == ms::StepKind::Interaction || step.kind == ms::StepKind::Quality) {
            auto found = std::ranges::find(held, step.stateNode, &Held::nodeId);
            if (found == held.end()) {
                held.push_back({.nodeId = step.stateNode});
                found = std::prev(held.end());
            }
            (step.kind == ms::StepKind::Interaction ? found->interaction : found->quality) = step.stateValue;
        } else if (step.kind == ms::StepKind::Capture && step.capture == capture) {
            break;
        }
    }
    std::vector<std::string_view> stated;
    for (const Held& node : held) {
        if (node.interaction != 0 || node.quality != 0) {
            stated.push_back(node.nodeId);
        }
    }
    return stated;
}

std::vector<RunResult::NotMeaningful>
notMeaningfulChecks(const ms::CompiledScenario& scenario, const ms::ScreenPackage& screen, std::span<const mv::GoldenEntry> goldens) {
    std::vector<RunResult::NotMeaningful> entries;
    const auto                            plan       = mdux::tools::verify::enumerate(screen, goldens);
    const auto                            sceneNodes = sceneDrivenNodes(scenario, screen);
    const auto                            unseen     = unseenWords(screen, sceneNodes);
    for (const std::string_view capture : scenario.captureNames) {
        for (const mdux::tools::verify::Obligation& item : plan.obligations) {
            if (!std::ranges::any_of(unseen, [&](const std::string& id) { return id == item.nodeId; })) {
                continue;
            }
            const RunResult::NotMeaningful entry{.capture = std::string{capture},
                                                 .nodeId  = item.nodeId,
                                                 .check   = item.check,
                                                 .reason  = "the capture shows one view of the control, and this word may not be on it"};
            if (!std::ranges::contains(entries, entry)) {
                entries.push_back(entry);
            }
        }
        for (const std::string_view node : statedAt(scenario, capture)) {
            const auto add = [&](std::string_view check) {
                const RunResult::NotMeaningful entry{.capture = std::string{capture},
                                                     .nodeId  = std::string{node},
                                                     .check   = std::string{check},
                                                     .reason  = std::string{mv::notMeaningfulUnderState(check)}};
                if (!std::ranges::contains(entries, entry)) {
                    entries.push_back(entry);
                }
            };
            for (const mdux::tools::verify::Obligation& item : plan.obligations) {
                if (item.nodeId == node && !skipCaptureObligation(sceneNodes, unseen, item.nodeId, item.check)) {
                    add(item.check);
                }
            }
            if (std::ranges::contains(sceneNodes, node)) {
                add("RegionPainted");
            }
        }
    }
    return entries;
}

/// Whether the scenario selects a locale itself (#557). Such a scenario is one run through every locale it names,
/// starting in the first the screen approves; any other is run once per approved locale.
[[nodiscard]] bool switchesLocale(const ms::CompiledScenario& scenario) {
    return std::ranges::any_of(scenario.steps, [](const ms::ScenarioStep& step) { return step.kind == ms::StepKind::Locale; });
}

/// The member of the approved set in force at each step: `start` until a `locale` step selects another.
[[nodiscard]] std::vector<std::size_t> localeInForce(const ms::CompiledScenario& scenario, std::size_t start) {
    std::vector<std::size_t> inForce;
    inForce.reserve(scenario.steps.size());
    std::size_t now = start;
    for (const ms::ScenarioStep& step : scenario.steps) {
        if (step.kind == ms::StepKind::Locale) {
            now = step.stateValue;
        }
        inForce.push_back(now);
    }
    return inForce;
}

/// The step a capture marker is written at.
[[nodiscard]] std::size_t captureStep(const ms::CompiledScenario& scenario, std::string_view capture) {
    for (std::size_t i = 0; i < scenario.steps.size(); ++i) {
        if (scenario.steps[i].kind == ms::StepKind::Capture && scenario.steps[i].capture == capture) {
            return i;
        }
    }
    return scenario.steps.size();
}

std::vector<Obligation> enumerateObligations(const ms::CompiledScenario&       scenario,
                                             std::span<const std::string_view> locales,
                                             const ms::ScreenPackage&          screen,
                                             std::span<const mv::GoldenEntry>  goldens) {
    std::vector<Obligation> obligations;
    const auto              plan       = mdux::tools::verify::enumerate(screen, goldens);
    const auto              sceneNodes = sceneDrivenNodes(scenario, screen);
    const auto              unseen     = unseenWords(screen, sceneNodes);

    const bool                     switching = switchesLocale(scenario);
    const std::vector<std::size_t> inForce   = localeInForce(scenario, 0);
    for (std::size_t localeIndex = 0; localeIndex < locales.size(); ++localeIndex) {
        const std::string_view locale = locales[localeIndex];
        // A scenario that switches owes each step only what its own locale holds; any other owes every locale all of it.
        const auto here = [&](std::size_t step) { return !switching || (step < inForce.size() && inForce[step] == localeIndex); };
        // binding: one per Expect step.
        for (std::size_t i = 0; i < scenario.steps.size(); ++i) {
            if (scenario.steps[i].kind != ms::StepKind::Expect || !here(i)) {
                continue;
            }
            obligations.push_back(Obligation{.kind       = ObligationKind::Binding,
                                             .scope      = std::string{locale},
                                             .capture    = {},
                                             .stepIndex  = i,
                                             .expectKind = std::string{ms::toWire(scenario.steps[i].expect.kind)},
                                             .nodeId     = {},
                                             .check      = {}});
        }

        for (const std::string_view capture : scenario.captureNames) {
            if (!here(captureStep(scenario, capture))) {
                continue;
            }
            const std::vector<std::string_view> stated = statedAt(scenario, capture);
            // rendered: every golden/text check the screen gate enumerates, minus the tint check on
            // a scene-driven node. A golden check the plan scopes locale-free - which `enumerate()`
            // does for a screen with no text-bearing node - still renders once per approved locale
            // here (`captureFrame()` evaluates it under `forLocale(...)` and tags the outcome with
            // the locale), so map it onto every locale rather than dropping it as a surplus.
            for (const mdux::tools::verify::Obligation& item : plan.obligations) {
                const bool appliesHere = item.scope == locale || item.scope == mv::localeFreeScopeName;
                if (!appliesHere || skipCaptureObligation(sceneNodes, unseen, item.nodeId, item.check) || std::ranges::contains(stated, std::string_view{item.nodeId})) {
                    continue;
                }
                obligations.push_back(Obligation{.kind       = ObligationKind::Rendered,
                                                 .scope      = std::string{locale},
                                                 .capture    = std::string{capture},
                                                 .stepIndex  = 0,
                                                 .expectKind = {},
                                                 .nodeId     = item.nodeId,
                                                 .check      = item.check});
            }
            // rendered: a `RegionPainted` check per scene-driven node - it drew *something* (the
            // settled *value* is the binding obligation's, not a rendered check's).
            for (const std::string_view node : sceneNodes) {
                if (std::ranges::contains(stated, node)) {
                    continue;
                }
                obligations.push_back(Obligation{.kind       = ObligationKind::Rendered,
                                                 .scope      = std::string{locale},
                                                 .capture    = std::string{capture},
                                                 .stepIndex  = 0,
                                                 .expectKind = {},
                                                 .nodeId     = std::string{node},
                                                 .check      = "RegionPainted"});
            }
            // rendered: the mark itself, for each node carrying a state here (#455).
            for (const std::string_view node : stated) {
                for (const mv::StateCheck check : {mv::StateCheck::MarkPresent, mv::StateCheck::MarkContained}) {
                    obligations.push_back(Obligation{.kind       = ObligationKind::Rendered,
                                                     .scope      = std::string{locale},
                                                     .capture    = std::string{capture},
                                                     .stepIndex  = 0,
                                                     .expectKind = {},
                                                     .nodeId     = std::string{node},
                                                     .check      = std::string{mv::spell(check)}});
                }
            }
            // capture: one per declared marker.
            obligations.push_back(Obligation{.kind       = ObligationKind::Capture,
                                             .scope      = std::string{locale},
                                             .capture    = std::string{capture},
                                             .stepIndex  = 0,
                                             .expectKind = {},
                                             .nodeId     = {},
                                             .check      = {}});
        }
    }
    return obligations;
}

RunState reconcile(std::span<const Obligation> obligations, std::vector<Outcome>& outcomes, std::vector<cli::Diagnostic>& diagnostics) {
    RunState state = RunState::Passed;

    // The surplus check below asks whether a *recorded* outcome discharges no obligation, so it is
    // taken against the outcomes the run produced - not against the failed placeholders the missing
    // branch appends, each of which carries its own obligation's key by construction.
    const std::size_t recordedOutcomes = outcomes.size();
    std::size_t       discharged       = 0;

    for (const Obligation& obligation : obligations) {
        std::size_t matches = 0;
        bool        held    = false;
        std::string finding;
        for (const Outcome& outcome : outcomes) {
            if (obligationOf(outcome) == obligation) {
                ++matches;
                held    = outcome.held;
                finding = obligation.kind == ObligationKind::Rendered ? std::string{mv::spell(outcome.finding)} : "did not hold";
            }
        }
        discharged += matches;

        const std::string where = std::format("scope '{}', capture '{}', step {}, node '{}', check '{}'",
                                              obligation.scope,
                                              obligation.capture,
                                              obligation.stepIndex,
                                              obligation.nodeId,
                                              obligation.check);
        if (matches == 0) {
            // A missing outcome is a failure, not an absence: ADR-021 decision 2, PAR-REQ-003.
            outcomes.push_back(Outcome{.kind       = obligation.kind,
                                       .scope      = obligation.scope,
                                       .capture    = obligation.capture,
                                       .stepIndex  = obligation.stepIndex,
                                       .expectKind = obligation.expectKind,
                                       .nodeId     = obligation.nodeId,
                                       .check      = obligation.check,
                                       .held       = false,
                                       .finding    = mv::Finding::Held,
                                       .profile    = {}});
            report(diagnostics, {}, "VSC010", std::format("{} obligation ({}) produced no outcome", toWire(obligation.kind), where));
            state = RunState::ChecksFailed;
            continue;
        }
        if (matches > 1) {
            report(diagnostics, {}, "VSC011", std::format("{} obligation ({}) has {} outcomes", toWire(obligation.kind), where, matches));
            state = RunState::ChecksFailed;
        }
        if (!held) {
            report(diagnostics, {}, "VSC101", std::format("{} obligation did not hold: {}: {}", toWire(obligation.kind), where, finding));
            state = RunState::ChecksFailed;
        }
    }

    // Every recorded outcome must discharge an enumerated obligation - a surplus means the outcome
    // set does not correspond to the obligation set, and the verdict must not stay `Passed`.
    if (discharged < recordedOutcomes) {
        report(diagnostics, {}, "VSC014", std::format("{} outcome(s) discharge no enumerated obligation", recordedOutcomes - discharged));
        state = RunState::ChecksFailed;
    }
    return state;
}

namespace {

/// The packages one approved locale's frame is rendered from, with the screen and shader shared
/// across locales.
struct LocaleRender {
    ms::LocaleBinding locales;  ///< every approved locale proved together, one selected (#557)
    ms::ImageBinding  imageBinding;
    rnd::UiRenderer   renderer;
};

/// Everything the per-capture callback and the post-replay pass share for one locale leg.
struct LegContext {
    RunResult*                        result{nullptr};
    const RunOptions*                 options{nullptr};
    const ms::ScreenPackage*          screen{nullptr};
    LocaleRender*                     render{nullptr};
    rnd::OffscreenTarget*             target{nullptr};
    VkQueue                           queue{VK_NULL_HANDLE};
    mv::RenderScope                   scope{mv::RenderScope::localeFree()};
    std::string                       scopeTag;
    std::span<const mv::GoldenEntry>  goldens;
    std::span<const std::byte>        atlas;
    std::span<const std::string_view> sceneNodes;
    std::string_view                  scenarioId;
    mx::FrameStorage*                 storage{nullptr};
    std::set<std::string>             invoked;
    std::set<std::string>             renderFailed;
    bool                              structuralFailure{false};
    std::string                       structuralMessage;
};

/// Records the frame of one replay moment, with the states given: the monitor's or a panel's.
using RecordFn = std::function<mdux::core::Result<mdux::draw::DrawList, ms::ScreenError>(
    mx::FrameStorage&, std::span<const ms::StateSlot>, ms::FrameStats*)>;

struct CaptureView {
    std::string_view               name;
    std::span<const ms::StateSlot> stateSlots;
    RecordFn                       record;
    /// The selection this frame is drawn in: its locale tags the outcomes and fixes the words expected.
    const ms::LocaleBinding*       active{nullptr};
    /// The duration displays holding a value in this frame, drawn over their own field (#545): two composites
    /// to `colorHash()`, as a reading bound to a sample is (#521).
    std::vector<std::string>       layered{};
};

/// Renders one capture frame and discharges its rendered obligations. A render or evaluation
/// failure is recorded on the leg and never silently swallowed.
void captureFrame(LegContext& leg, const CaptureView& ctx) {
    const ms::LocaleBinding& active = ctx.active != nullptr ? *ctx.active : leg.render->locales;
    const std::string        scopeTag{active.locale()};
    const mv::RenderScope    scope = mv::RenderScope::forLocale(scopeTag);
    const std::string marker{ctx.name};
    leg.invoked.insert(marker);

    auto list = ctx.record(*leg.storage, ctx.stateSlots, nullptr);
    if (!list) {
        leg.renderFailed.insert(marker);
        report(leg.result->diagnostics,
               {},
               "VSC008",
               std::format("capture '{}' ({}): the frame could not be recorded: {}", marker, scopeTag, ms::describe(list.error())));
        return;
    }

    Recording recording{.renderer = &leg.render->renderer, .list = &*list, .error = std::nullopt};
    auto      pixels = leg.target->renderAndRead(leg.queue, mx::monitorGround(), recordFrame, &recording);
    if (recording.error.has_value() || !pixels.has_value()) {
        const std::string reason = recording.error.has_value() ? std::string{rnd::describe(*recording.error)} : std::string{rnd::describe(pixels.error())};
        leg.renderFailed.insert(marker);
        report(leg.result->diagnostics, {}, "VSC008", std::format("capture '{}' ({}): render/readback failed: {}", marker, scopeTag, reason));
        return;
    }
    ++leg.result->renderCount;

    const auto width  = static_cast<mdux::core::Px>(leg.screen->surfaceWidth);
    const auto height = static_cast<mdux::core::Px>(leg.screen->surfaceHeight);
    const auto frame  = mv::FramebufferView::createPacked(*pixels, width, height);
    if (!frame.has_value()) {
        leg.renderFailed.insert(marker);
        report(leg.result->diagnostics,
               {},
               "VSC008",
               std::format("capture '{}' ({}): readback cannot form a framebuffer: {}", marker, scopeTag, mv::describe(frame.error())));
        return;
    }

    // The screen's own golden and mandatory-text obligations, against this frame.
    const auto unseen    = unseenWords(*leg.screen, leg.sceneNodes);
    auto       evaluated =
        mdux::tools::verify::evaluateFrame(*leg.screen, leg.goldens, scope, &active.text(), leg.atlas, *frame, {}, nullptr, {}, unseen, ctx.layered);
    if (evaluated.failure.has_value()) {
        leg.structuralFailure = true;
        leg.structuralMessage = std::format("capture '{}' ({}): {}", marker, scopeTag, *evaluated.failure);
        return;
    }
    const auto stated = [&](std::string_view nodeId) {
        return std::ranges::any_of(ctx.stateSlots, [&](const ms::StateSlot& slot) {
            return slot.nodeId == nodeId && (slot.interaction != 0 || slot.quality != 0);
        });
    };
    for (const mdux::tools::verify::Outcome& o : evaluated.outcomes) {
        if (skipCaptureObligation(leg.sceneNodes, unseen, o.nodeId, o.check) || stated(o.nodeId)) {
            continue;
        }
        leg.result->outcomes.push_back(Outcome{.kind       = ObligationKind::Rendered,
                                               .scope      = scopeTag,
                                               .capture    = marker,
                                               .stepIndex  = 0,
                                               .expectKind = {},
                                               .nodeId     = o.nodeId,
                                               .check      = o.check,
                                               .held       = o.held(),
                                               .finding    = o.finding,
                                               .profile    = o.profile});
    }

    // `RegionPainted` per scene-driven node: it drew something. The endoscope screen packs those
    // nodes edge to edge with no panel beneath, so what each is composited over is the clear colour.
    for (const std::string_view node : leg.sceneNodes) {
        const ms::CompiledNode* compiled = leg.screen->find(node);
        if (compiled == nullptr || stated(node)) {
            continue;
        }
        leg.result->outcomes.push_back(rendered(marker, scopeTag, mv::regionPainted(*frame, compiled->bounds, mx::monitorGround(), node, scope)));
    }

    // Diagnostic attachments (ADR-021 decision 3): the PNG and the per-backend digest. Neither is
    // committed; a failure to write either is a warning, never a verdict.
    leg.result->captureDigests.push_back(
        RunResult::CaptureDigest{.capture = marker, .scope = scopeTag, .sha256 = sha256Hex(std::as_bytes(std::span{pixels->data(), pixels->size()}))});

    if (!leg.options->frameImageDirectory.empty()) {
        std::error_code created;
        std::filesystem::create_directories(leg.options->frameImageDirectory, created);
        if (created) {
            warn(leg.result->diagnostics, leg.options->frameImageDirectory, "VSC009", "cannot create the frame image directory: " + created.message());
        } else {
            const std::filesystem::path path = leg.options->frameImageDirectory / std::format("{}.{}.{}.frame.png", leg.scenarioId, marker, scopeTag);
            const auto    encoded            = mdux::tools::verify::encodePng(*pixels, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
            std::ofstream out{path, std::ios::binary | std::ios::trunc};
            out.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
            if (out && !encoded.empty()) {
                leg.result->frameImages.push_back(path);
            } else {
                warn(leg.result->diagnostics, path, "VSC009", "cannot write the frame image");
            }
        }
    }

    // The mark of each stated node, isolated by recording the same frame without that one state.
    // Last, because every render below overwrites the target's storage the checks above read.
    const std::vector<mdux::core::ColorRgba8> marked{pixels->begin(), pixels->end()};
    const auto                                markedFrame = mv::FramebufferView::createPacked(marked, width, height);
    for (const ms::StateSlot& slot : ctx.stateSlots) {
        const ms::CompiledNode* compiled = leg.screen->find(slot.nodeId);
        if (compiled == nullptr || !stated(slot.nodeId)) {
            continue;
        }
        std::vector<ms::StateSlot> without{ctx.stateSlots.begin(), ctx.stateSlots.end()};
        // Cleared rather than erased: a screen may refuse a node with no slot at all (ADR-063).
        for (ms::StateSlot& other : without) {
            if (other.nodeId == slot.nodeId) {
                other = ms::StateSlot{.nodeId = other.nodeId};
            }
        }
        auto plainList = ctx.record(*leg.storage, without, nullptr);
        if (!plainList) {
            leg.renderFailed.insert(marker);
            report(leg.result->diagnostics, {}, "VSC008", std::format("capture '{}' ({}): the unmarked frame could not be recorded", marker, scopeTag));
            return;
        }
        Recording again{.renderer = &leg.render->renderer, .list = &*plainList, .error = std::nullopt};
        auto      plain = leg.target->renderAndRead(leg.queue, mx::monitorGround(), recordFrame, &again);
        if (again.error.has_value() || !plain.has_value()) {
            leg.renderFailed.insert(marker);
            report(leg.result->diagnostics, {}, "VSC008", std::format("capture '{}' ({}): the unmarked frame did not render", marker, scopeTag));
            return;
        }
        const auto plainFrame = mv::FramebufferView::createPacked(*plain, width, height);
        leg.result->outcomes.push_back(
            rendered(marker, scopeTag, mv::stateMarkPresent(*plainFrame, *markedFrame, compiled->bounds, slot.nodeId, scope)));
        leg.result->outcomes.push_back(
            rendered(marker, scopeTag, mv::stateMarkContained(*plainFrame, *markedFrame, compiled->bounds, slot.nodeId, scope)));
    }
}

/// Builds the per-locale bindings and renderer from already-loaded, already-authenticated assets.
[[nodiscard]] std::optional<LocaleRender> makeLocaleRender(const ms::ScreenPackage&                 screen,
                                                           std::span<const mdux::tools::verify::LocaleAssets> all,
                                                           std::size_t                              start,
                                                           const mdux::tools::verify::ImageAssets*  image,
                                                           const mdux::tools::verify::ShaderAssets& shader,
                                                           const rnd::VulkanRenderContext&          context,
                                                           std::string&                             error) {
    // Every approved locale is proved in the screen's order, as a device would, and the leg's own is selected (ADR-091).
    std::vector<std::vector<const mdux::font::FontPackage*>> roles;
    std::vector<ms::LocalePackages>                          members;
    roles.reserve(all.size());
    for (const mdux::tools::verify::LocaleAssets& assets : all) {
        roles.push_back(assets.rolePointers());
        members.push_back({.font        = &assets.font,
                           .text        = &assets.text,
                           .packageJson = std::as_bytes(std::span{assets.textJson}),
                           .runs        = assets.runs,
                           .roleFonts   = roles.back()});
    }
    const mdux::tools::verify::LocaleAssets& locale = all[start];
    auto textBinding = ms::LocaleBinding::create(screen, members, static_cast<std::uint32_t>(start));
    if (!textBinding) {
        error = "locale binding refused: " + std::string{ms::describe(textBinding.error())};
        return std::nullopt;
    }
    ms::ImageBinding imageBinding{};
    if (image != nullptr) {
        auto made = ms::ImageBinding::create(screen, image->image, std::as_bytes(std::span{image->imageJson}), image->pixels);
        if (!made) {
            error = "image binding refused: " + std::string{ms::describe(made.error())};
            return std::nullopt;
        }
        imageBinding = *made;
    }

    const auto fontWidth  = locale.font.atlas.width;
    const auto fontHeight = locale.atlasRows;
    auto       renderer   = image != nullptr ? rnd::UiRenderer::createWithAtlases(context,
                                                                          shader.view(),
                                                                          screen.budget,
                                                                          locale.atlas,
                                                                          fontWidth,
                                                                          fontHeight,
                                                                          image->pixels,
                                                                          image->image.width,
                                                                          image->image.height)
                                             : rnd::UiRenderer::createWithCoverageAtlas(context, shader.view(), screen.budget, locale.atlas, fontWidth, fontHeight);
    if (!renderer) {
        error = "renderer creation failed: " + std::string{rnd::describe(renderer.error())};
        return std::nullopt;
    }
    return LocaleRender{.locales = *textBinding, .imageBinding = std::move(imageBinding), .renderer = std::move(*renderer)};
}

/// Runs one approved locale: builds its render state, replays, records every outcome. Returns false
/// only on a structural impossibility (it has set `result.state` and reported).
[[nodiscard]] bool runLeg(RunResult&                               result,
                          const RunOptions&                        options,
                          const ms::CompiledScenario&              scenario,
                          const ms::ScreenPackage&                 screen,
                          std::span<const mv::GoldenEntry>         goldens,
                          std::span<const std::string_view>        sceneNodes,
                          std::string_view                         scenarioId,
                          std::span<const mdux::tools::verify::LocaleAssets> allLocales,
                          std::size_t                              start,
                          const mdux::tools::verify::ImageAssets*  image,
                          const mdux::tools::verify::ShaderAssets& shader,
                          HeadlessDevice&                          device,
                          rnd::OffscreenTarget&                    target) {
    const mdux::tools::verify::LocaleAssets& locale = allLocales[start];
    const std::string scopeTag = locale.locale;
    // The locale in force at each step: the leg's own until the scenario selects another (#557).
    const std::vector<std::size_t> inForce = localeInForce(scenario, start);
    const auto tagAt = [&](std::size_t step) { return std::string{allLocales[step < inForce.size() ? inForce[step] : start].locale}; };

    const rnd::VulkanRenderContext context{
        .device           = device.device(),
        .physicalDevice   = device.physicalDevice(),
        .renderPass       = target.renderPass(),
        .subpass          = 0,
        .queue            = device.queue(),
        .queueFamilyIndex = device.family(),
        .viewport         = {screen.surfaceWidth, screen.surfaceHeight}
    };
    std::string localeError;
    auto        render = makeLocaleRender(screen, allLocales, start, image, shader, context, localeError);
    if (!render.has_value()) {
        report(result.diagnostics, {}, "VSC007", std::format("locale '{}': {}", scopeTag, localeError));
        result.state = RunState::CouldNotRun;
        return false;
    }

    mx::FrameStorage storage{screen.budget};
    LegContext       leg{.result            = &result,
                         .options           = &options,
                         .screen            = &screen,
                         .render            = &*render,
                         .target            = &target,
                         .queue             = device.queue(),
                         .scope             = mv::RenderScope::forLocale(scopeTag),
                         .scopeTag          = scopeTag,
                         .goldens           = goldens,
                         .atlas             = locale.atlas,
                         .sceneNodes        = sceneNodes,
                         .scenarioId        = scenarioId,
                         .storage           = &storage,
                         .invoked           = {},
                         .renderFailed      = {},
                         .structuralFailure = false,
                         .structuralMessage = {}};

    std::array<ms::StepOutcome, ms::maxScenarioExpectations> outcomeStorage{};
    // What `expect frame <stat>` is checked against: the same frame path a capture records.
    mx::FrameStorage observed{screen.budget};
    const auto       counts = [&](const RecordFn& record, std::span<const ms::StateSlot> states) {
        ms::FrameStats stats{};
        const auto     list = record(observed, states, &stats);
        if (!list) {
            // Zeroed counters would satisfy an `expect frame <stat> 0`: a frame that cannot be
            // recorded fails the run instead, whether or not a capture would also have met it.
            leg.structuralFailure = true;
            leg.structuralMessage =
                std::format("replay of locale '{}': a frame the scenario observes could not be recorded: {}", leg.scopeTag, ms::describe(list.error()));
            return ms::FrameCounts{};
        }
        return ms::FrameCounts{.nodes     = stats.nodes,
                               .rects     = stats.rects,
                               .deferred  = stats.deferred,
                               .traces    = stats.traces,
                               .readings  = stats.readings,
                               .states    = stats.states,
                               .fields    = stats.fields,
                               .decorated = stats.decorated};
    };
    const auto monitorRecord = [&](const mx::DemoState& state, const mx::MonitorClock& clock, const ms::LocaleBinding& shown, const mx::FrameIdentity& frame) -> RecordFn {
        return [&, clock, frame](mx::FrameStorage& into, std::span<const ms::StateSlot> states, ms::FrameStats* stats) {
            return mx::recordMonitorFrame(screen, shown, render->imageBinding, into, state, clock, frame, states, stats);
        };
    };
    // Every recording of one `advance` states that advance's snapshot (ADR-094): the frame observed, the frame captured
    // and the frames that isolate a state's mark are the same frame.
    const auto panelRecord = [&](const mx::PanelHost& host, const mx::FrameIdentity& frame) -> RecordFn {
        return [&host, frame, &render](mx::FrameStorage& into, std::span<const ms::StateSlot> states, ms::FrameStats* stats) {
            mx::PanelExtras extras;
            extras.snapshot  = frame.snapshot;
            extras.lastFrame = frame.lastFrame;
            return host.record(render->imageBinding, into, states, stats, extras);
        };
    };
    const ms::ReplayReport replay =
        isMonitor(screen)
            ? mx::replayMonitorScenario(
                  scenario,
                  screen,
                  locale.font,
                  outcomeStorage,
                  [&](const mx::ScenarioCaptureContext& ctx) {
                      captureFrame(leg, CaptureView{.name = ctx.name, .stateSlots = ctx.stateSlots, .record = monitorRecord(ctx.state, ctx.clock, ctx.locales, ctx.frame), .active = &ctx.locales});
                  },
                  [&](const mx::DemoState& state, const mx::MonitorClock& clock, std::span<const ms::StateSlot> states, const ms::LocaleBinding& shown,
                      const mx::FrameIdentity& frame) {
                      return counts(monitorRecord(state, clock, shown, frame), states);
                  },
                  render->locales)
            : mx::replayPanelScenario(
                  scenario,
                  screen,
                  locale.font,
                  render->locales,
                  outcomeStorage,
                  [&](const mx::PanelCaptureContext& ctx) {
                      CaptureView view{.name = ctx.name, .stateSlots = ctx.stateSlots, .record = panelRecord(ctx.host, ctx.frame), .active = &ctx.host.locales()};
                      for (const ms::DurationSlot& slot : ctx.host.durationSlots()) {
                          view.layered.emplace_back(slot.nodeId);
                      }
                      captureFrame(leg, view);
                  },
                  [&](const mx::PanelHost& host, std::span<const ms::StateSlot> states, const mx::FrameIdentity& frame) {
                      return counts(panelRecord(host, frame), states);
                  },
                  render->imageBinding);

    if (leg.structuralFailure) {
        report(result.diagnostics, {}, "VSC008", leg.structuralMessage);
        result.state = RunState::CouldNotRun;
        return false;
    }
    if (replay.fault == ms::ReplayFault::QueueTooSmall || replay.fault == ms::ReplayFault::OutcomeStorageFull
        || replay.fault == ms::ReplayFault::MalformedScenario || replay.fault == ms::ReplayFault::UnresolvedTarget
        || replay.fault == ms::ReplayFault::LocaleRefused) {
        report(result.diagnostics,
               {},
               "VSC005",
               std::format("replay of locale '{}' could not complete: {} (step {})", scopeTag, ms::describe(replay.fault), replay.faultStep));
        result.state = RunState::CouldNotRun;
        return false;
    }

    // binding outcomes: one per Expect step, from the runner's own per-step record.
    for (std::size_t i = 0; i < scenario.steps.size(); ++i) {
        if (scenario.steps[i].kind != ms::StepKind::Expect) {
            continue;
        }
        const ms::StepOutcome* found = nullptr;
        for (const ms::StepOutcome& so : replay.outcomes) {
            if (so.stepIndex == i) {
                found = &so;
                break;
            }
        }
        result.outcomes.push_back(Outcome{.kind       = ObligationKind::Binding,
                                          .scope      = tagAt(i),
                                          .capture    = {},
                                          .stepIndex  = i,
                                          .expectKind = std::string{ms::toWire(scenario.steps[i].expect.kind)},
                                          .nodeId     = {},
                                          .check      = {},
                                          .held       = found != nullptr && found->held,
                                          .finding    = mv::Finding::Held,
                                          .profile    = {}});
        if (found == nullptr) {
            report(result.diagnostics, {}, "VSC012", std::format("locale '{}': the replay produced no outcome for expect step {}", scopeTag, i));
        }
    }

    // capture outcomes: one per declared marker.
    for (const std::string_view capture : scenario.captureNames) {
        const std::string marker{capture};
        result.outcomes.push_back(Outcome{.kind       = ObligationKind::Capture,
                                          .scope      = tagAt(captureStep(scenario, capture)),
                                          .capture    = marker,
                                          .stepIndex  = 0,
                                          .expectKind = {},
                                          .nodeId     = {},
                                          .check      = {},
                                          .held       = leg.invoked.contains(marker) && !leg.renderFailed.contains(marker),
                                          .finding    = mv::Finding::Held,
                                          .profile    = {}});
        if (!leg.invoked.contains(marker)) {
            report(result.diagnostics, {}, "VSC013", std::format("locale '{}': declared capture '{}' was never reached by the replay", scopeTag, marker));
        }
    }
    return true;
}

}  // namespace

RunResult run(const std::filesystem::path& scenarioDirectory, const RunOptions& options) {
    RunResult                   result;
    const std::filesystem::path dir          = normalize(scenarioDirectory);
    const auto                  scenarioPath = dir / "scenario.json";
    const auto                  scenarioText = mdux::tools::verify::readText(scenarioPath);
    if (!scenarioText.has_value()) {
        report(result.diagnostics, scenarioPath, "VSC001", "cannot read scenario.json");
        return result;
    }

    // Rebuild the scenario from the committed bytes with the same reader `mdux-scenarioemit` uses -
    // so the replay checks the values, events and expectations *this file* carries, and the digest
    // recorded below is of what was actually replayed.
    std::vector<cli::Diagnostic> scenarioDiagnostics;
    auto parsed = sc::readScenarioDoc(std::as_bytes(std::span{scenarioText->data(), scenarioText->size()}), scenarioPath.generic_string(), scenarioDiagnostics);
    if (!parsed.has_value()) {
        for (auto& diagnostic : scenarioDiagnostics) {
            result.diagnostics.push_back(std::move(diagnostic));
        }
        return result;
    }
    const OwnedScenario        owned{std::move(*parsed)};
    const ms::CompiledScenario scenario = owned.view();
    if (dir.filename() != std::string_view{scenario.id}) {
        report(result.diagnostics,
               scenarioPath,
               "VSC002",
               std::format("scenario.json id '{}' does not match its directory '{}'", scenario.id, dir.filename().generic_string()));
        return result;
    }
    // A product's scenario (#529) moves between screens; this verifier renders one, so it refuses by name
    // rather than replaying part of it. The spec suite replays those.
    if (!scenario.productId.empty()) {
        report(result.diagnostics,
               scenarioPath,
               "VSC003",
               std::format("'{}' is a scenario over product '{}', which this verifier does not replay", scenario.id, scenario.productId));
        return result;
    }
    if (const auto valid = scenario.validate(); !valid.has_value()) {
        report(result.diagnostics, scenarioPath, "VSC003", std::string{ms::describe(valid.error())});
        return result;
    }
    result.inputs.push_back(
        {.role = "scenarioPackage", .id = std::string{scenario.id}, .locale = {}, .sha256 = sha256Hex(std::as_bytes(std::span{*scenarioText}))});

    // The screen the scenario is scripted against.
    const std::filesystem::path screenDir  = options.artifactRoot / "screen" / std::string{scenario.screenId};
    const auto                  screenText = mdux::tools::verify::readText(screenDir / "package.json");
    if (!screenText.has_value()) {
        report(result.diagnostics, screenDir / "package.json", "VSC004", "cannot read the screen package the scenario names");
        return result;
    }
    auto screenRead = mdux::tools::medui::readPackage(*screenText, (screenDir / "package.json").generic_string());
    if (!screenRead.ok()) {
        for (auto& d : screenRead.diagnostics) {
            result.diagnostics.push_back(std::move(d));
        }
        return result;
    }
    const ms::ScreenPackage screen = screenRead.document.package();
    if (mdux::tools::medui::writePackage(screen) != *screenText || screen.id != scenario.screenId) {
        report(result.diagnostics, screenDir / "package.json", "VSC004", "the screen package is non-canonical or its id does not match the scenario");
        return result;
    }
    result.inputs.push_back(
        {.role = "screenPackage", .id = std::string{scenario.screenId}, .locale = {}, .sha256 = mdux::tools::verify::hexDigest(*screenText)});

    std::string goldensDigest;
    auto        ownedGoldens = mdux::tools::verify::readGoldens(screenDir / "goldens.json", goldensDigest, result.diagnostics);
    if (!ownedGoldens.has_value()) {
        return result;
    }
    result.inputs.push_back({.role = "goldens", .id = std::string{scenario.screenId}, .locale = {}, .sha256 = std::move(goldensDigest)});
    std::vector<mv::GoldenEntry> goldenViews;
    goldenViews.reserve(ownedGoldens->size());
    for (const auto& g : *ownedGoldens) {
        goldenViews.push_back(g.view());
    }

    // The committed shader, and every approved locale's committed text / font packages and the
    // committed image - loaded and authenticated exactly as `mdux-verify-ui` loads them.
    auto shader = mdux::tools::verify::loadShader(options.artifactRoot, result.diagnostics);
    if (!shader.has_value()) {
        return result;
    }
    result.inputs.push_back({.role = "shaderPackage", .id = std::string{shader->package.header.id}, .locale = {}, .sha256 = shader->sha256});

    std::vector<mdux::tools::verify::LocaleAssets> locales;
    locales.reserve(screen.approvedTextPackages.size());
    for (const auto& approval : screen.approvedTextPackages) {
        auto assets = mdux::tools::verify::loadLocale(approval, screen.fontSheet, options.artifactRoot, result.diagnostics);
        if (!assets.has_value()) {
            return result;
        }
        result.inputs.push_back({.role   = "textPackage",
                                 .id     = std::string{assets->text.header.id},
                                 .locale = assets->locale,
                                 .sha256 = mdux::tools::verify::hexDigest(assets->textJson)});
        result.inputs.push_back(
            {.role = "fontPackage", .id = std::string{assets->font.id}, .locale = assets->locale, .sha256 = mdux::tools::verify::hexDigest(assets->fontJson)});
        for (std::size_t role = 0; role < assets->roleFonts.size(); ++role) {
            result.inputs.push_back({.role   = "fontPackage",
                                     .id     = std::string{assets->roleFonts[role].id},
                                     .locale = assets->locale,
                                     .sha256 = mdux::tools::verify::hexDigest(assets->roleFontJson[role])});
        }
        locales.push_back(std::move(*assets));
    }
    if (locales.empty()) {
        report(result.diagnostics, screenDir / "package.json", "VSC004", "the screen the scenario names approves no locale");
        return result;
    }

    // Built only now that `locales` has stopped growing: a view taken during the loop above would
    // dangle when the vector reallocated (and `LocaleAssets::locale`'s SSO buffer moved with it).
    std::vector<std::string_view> localeTags;
    localeTags.reserve(locales.size());
    for (const auto& asset : locales) {
        localeTags.push_back(asset.locale);
    }

    std::optional<mdux::tools::verify::ImageAssets> image;
    if (!screen.approvedImagePackages.empty()) {
        if (screen.approvedImagePackages.size() != 1) {
            report(result.diagnostics, screenDir / "package.json", "VSC004", "the scenario verifier supports exactly one approved image package");
            return result;
        }
        image = mdux::tools::verify::loadImage(screen.approvedImagePackages.front(), options.artifactRoot, result.diagnostics);
        if (!image.has_value()) {
            return result;
        }
        result.inputs.push_back(
            {.role = "imagePackage", .id = std::string{image->image.header.id}, .locale = {}, .sha256 = mdux::tools::verify::hexDigest(image->imageJson)});
    }

    const auto sceneNodes = sceneDrivenNodes(scenario, screen);
    result.obligations    = enumerateObligations(scenario, localeTags, screen, goldenViews);
    result.notMeaningful  = notMeaningfulChecks(scenario, screen, goldenViews);

    HeadlessDevice device;
    if (!device.available()) {
        report(result.diagnostics,
               scenarioPath,
               "VSC005",
               "verification run could not be made: " + std::string{device.reason()},
               "Install a Vulkan 1.3 implementation; automatic Linux legs use lavapipe and macOS uses MoltenVK.");
        result.state = RunState::NoRenderDevice;
        return result;
    }
    result.backend = device.backendName();

    const mdux::core::Extent2D extent{.width = screen.surfaceWidth, .height = screen.surfaceHeight};
    auto                       target = rnd::OffscreenTarget::create(device.device(), device.physicalDevice(), extent, device.family());
    if (!target.has_value()) {
        report(result.diagnostics,
               scenarioPath,
               "VSC007",
               "verification run could not create its offscreen target: " + std::string{rnd::describe(target.error())});
        return result;
    }

    // A scenario that selects locales runs once, from the first the screen approves; any other runs once per locale.
    const bool                  switching = switchesLocale(scenario);
    for (std::size_t start = 0; start < (switching ? 1U : locales.size()); ++start) {
        if (!runLeg(result,
                    options,
                    scenario,
                    screen,
                    goldenViews,
                    sceneNodes,
                    scenario.id,
                    locales,
                    start,
                    image.has_value() ? &*image : nullptr,
                    *shader,
                    device,
                    *target)) {
            return result;
        }
    }

    result.state = reconcile(result.obligations, result.outcomes, result.diagnostics);

    if (!options.captureDigestPath.empty() && !result.captureDigests.empty()) {
        std::error_code created;
        std::filesystem::create_directories(options.captureDigestPath.parent_path(), created);
        std::ofstream out{options.captureDigestPath, std::ios::binary | std::ios::trunc};
        out << "# mdux-verify-scenario capture digests - diagnostic, backend-specific, NOT committed evidence (ADR-021 D3)\n";
        out << "# backend: " << result.backend << "\n";
        for (const auto& d : result.captureDigests) {
            out << d.capture << '\t' << d.scope << '\t' << d.sha256 << '\n';
        }
        if (!out) {
            warn(result.diagnostics, options.captureDigestPath, "VSC009", "cannot write the capture digest manifest");
        }
    }
    return result;
}

RunResult run(const std::filesystem::path& scenarioDirectory) {
    const std::filesystem::path normalized = normalize(scenarioDirectory);
    return run(normalized, RunOptions{.artifactRoot = normalized.parent_path().parent_path(), .frameImageDirectory = {}, .captureDigestPath = {}});
}

std::string usage() {
    return std::format("usage:\n  {} --scenario=<generated/scenario/id> --locales=all [--format=json|text]\n"
                       "  {:{}}  [--frame-image-dir=<dir>] [--capture-digest-out=<file>]\n\n"
                       "Replays the committed scenario through the application's real update path and verifies\n"
                       "every capture frame's golden and text obligations in every approved locale, plus the\n"
                       "settled binding values against the scenario's pinned expectations. The locale manifest\n"
                       "cannot be narrowed.\n\n"
                       "--frame-image-dir writes <scenario>.<capture>.<locale>.frame.png per capture: a\n"
                       "diagnostic attachment, never committed evidence.\n\n"
                       "--capture-digest-out writes a per-backend rgba8-sha256 manifest: the backend-specific\n"
                       "baseline PAR-REQ-009 keeps out of the byte-compared bundle.\n",
                       toolName,
                       "",
                       toolName.size());
}

Invocation parseArguments(std::span<const std::string_view> arguments) {
    Invocation result;
    bool       scenarioSeen = false;
    bool       localesSeen  = false;
    bool       frameSeen    = false;
    bool       digestSeen   = false;
    for (std::string_view argument : arguments) {
        if (argument == "--help" || argument == "-h") {
            throw cli::UsageError{usage()};
        }
        if (argument == "--format=json") {
            result.format = cli::Format::Json;
            continue;
        }
        if (argument == "--format=text") {
            result.format = cli::Format::Text;
            continue;
        }
        if (argument.starts_with("--scenario=")) {
            constexpr std::string_view flag = "--scenario=";
            if (scenarioSeen || argument.size() == flag.size()) {
                throw cli::UsageError{"--scenario must occur once with a non-empty bundle path\n\n" + usage()};
            }
            result.scenarioDirectory = normalize(std::filesystem::path{argument.substr(flag.size())});
            scenarioSeen             = true;
            continue;
        }
        if (argument == "--locales=all") {
            if (localesSeen) {
                throw cli::UsageError{"--locales=all must occur exactly once\n\n" + usage()};
            }
            localesSeen = true;
            continue;
        }
        if (argument.starts_with("--locales=")) {
            throw cli::UsageError{"locale selection cannot narrow the approved manifest; use --locales=all\n\n" + usage()};
        }
        if (argument.starts_with("--frame-image-dir=")) {
            constexpr std::string_view flag = "--frame-image-dir=";
            if (frameSeen || argument.size() == flag.size()) {
                throw cli::UsageError{"--frame-image-dir must occur at most once with a non-empty directory\n\n" + usage()};
            }
            result.frameImageDirectory = std::filesystem::path{argument.substr(flag.size())};
            frameSeen                  = true;
            continue;
        }
        if (argument.starts_with("--capture-digest-out=")) {
            constexpr std::string_view flag = "--capture-digest-out=";
            if (digestSeen || argument.size() == flag.size()) {
                throw cli::UsageError{"--capture-digest-out must occur at most once with a non-empty path\n\n" + usage()};
            }
            result.captureDigestPath = std::filesystem::path{argument.substr(flag.size())};
            digestSeen               = true;
            continue;
        }
        throw cli::UsageError{"unrecognized argument '" + std::string{argument} + "'\n\n" + usage()};
    }
    if (!scenarioSeen || !localesSeen) {
        throw cli::UsageError{"both --scenario=<bundle> and --locales=all are required\n\n" + usage()};
    }
    return result;
}

Invocation parseArguments(int argc, const char* const* argv) {
    std::vector<std::string_view> arguments;
    arguments.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0U);
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    return parseArguments(arguments);
}

}  // namespace mdux::tools::verify::scenario
