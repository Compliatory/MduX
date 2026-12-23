// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-02
//
// MduX — mdux.tools.verify.driver
// Role: Artifact loading, obligation planning and offscreen execution for mdux-verify-ui.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read Driver.cppm, HeadlessDevice.hpp and tests/verify_ui/DriverTests.cpp first. Obligation enumeration must stay
//      complete; a skipped obligation is not reported as failed, it simply vanishes from verification.json.

module;

#include <vulkan/vulkan.h>

// Included in the global module fragment so the class lands in the global module (its one inline
// definition then ODR-merges with the copy `ScenarioRun.cpp` sees, rather than clashing). It names
// `<vulkan/vulkan.h>` types and these standard-library ones; `import std;` in the purview is too
// late for a global-module-fragment header, so they are spelled here.
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "HeadlessDevice.hpp"

module mdux.tools.verify.driver;

import std;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.image.schema;
import mdux.medui.schema;
import mdux.medui.compose;
import mdux.medui.reading;
import mdux.medui.screen;
import mdux.render.offscreen;
import mdux.render.vulkan;
import mdux.shader.schema;
import mdux.text.schema;
import mdux.theme.schema;
import mdux.tools.mark;
import mdux.tools.cli;
import mdux.tools.medui.package;
import mdux.tools.verify.artifacts;
import mdux.tools.verify.diff;
import mdux.verify;

namespace mdux::tools::verify {
namespace {

namespace cli  = mdux::tools::cli;
namespace json = mdux::evidence::json;
namespace mv   = mdux::verify;

/// The page each `Tabs` or `Pager` of the screen being verified shows (#532). A paged screen is verified one page
/// at a time, on a copy that holds only that page's nodes, so every frame of the run is bound the same way.
// A pointer and a count rather than a `std::span`: GCC 16 fails to load `std::array` while reading a
// namespace-scope span in this module unit.
thread_local const mdux::medui::PageSlot* boundPages     = nullptr;
thread_local std::size_t                  boundPageCount = 0;

/// The page bound for `nodeId` in this run, or null.
[[nodiscard]] const mdux::medui::PageSlot* shownPage(std::string_view nodeId) noexcept {
    for (std::size_t index = 0; index < boundPageCount; ++index) {
        if (boundPages[index].nodeId == nodeId) {
            return boundPages + index;
        }
    }
    return nullptr;
}

[[nodiscard]] std::filesystem::path normalizeScreenDirectory(std::filesystem::path path) {
    path = path.lexically_normal();
    while (!path.has_filename()) {
        const std::filesystem::path parent = path.parent_path();
        if (parent == path)
            break;
        path = parent;
    }
    return path;
}

void report(std::vector<cli::Diagnostic>& diagnostics, const std::filesystem::path& file, std::string code, std::string message, std::string fix = {}) {
    diagnostics.push_back(cli::Diagnostic{.file     = file.generic_string(),
                                          .code     = std::move(code),
                                          .severity = cli::Severity::Error,
                                          .message  = std::move(message),
                                          .fixHint  = std::move(fix)});
}

/// A finding that does not change the verdict, so it must not be spelled like one.
///
/// The only user today is the diff image (VUI009). Whether that file was written says nothing about
/// whether the screen verified, and an `error:` line for it would put a second, unrelated failure in
/// front of a reader who is already looking at a real one.
void warn(std::vector<cli::Diagnostic>& diagnostics, const std::filesystem::path& file, std::string code, std::string message) {
    diagnostics.push_back(cli::Diagnostic{.file     = file.generic_string(),
                                          .code     = std::move(code),
                                          .severity = cli::Severity::Warning,
                                          .message  = std::move(message),
                                          .fixHint  = {}});
}

[[nodiscard]] bool exactMembers(const json::Value& value, std::initializer_list<std::string_view> expected) {
    if (value.kind() != json::Value::Kind::Object || value.members().size() != expected.size()) {
        return false;
    }
    for (std::string_view name : expected) {
        if (value.find(name) == nullptr)
            return false;
    }
    return true;
}

[[nodiscard]] std::optional<std::string_view> stringMember(const json::Value& value, std::string_view name) {
    const json::Value* member = value.find(name);
    if (member == nullptr) {
        return std::nullopt;
    }
    auto text = member->asString();
    return text.has_value() ? std::optional<std::string_view>{*text} : std::nullopt;
}

[[nodiscard]] std::optional<std::int32_t> integerMember(const json::Value& value, std::string_view name) {
    const json::Value* member = value.find(name);
    if (member == nullptr) {
        return std::nullopt;
    }
    std::int64_t signedValue = 0;
    if (auto value64 = member->asInt(); value64.has_value()) {
        signedValue = *value64;
    } else if (auto unsignedValue = member->asUInt();
               unsignedValue.has_value() && *unsignedValue <= static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
        signedValue = static_cast<std::int64_t>(*unsignedValue);
    } else {
        return std::nullopt;
    }
    if (signedValue < std::numeric_limits<std::int32_t>::min() || signedValue > std::numeric_limits<std::int32_t>::max()) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(signedValue);
}

/**
 * @brief Writes one render scope's diff image, and says where it went or why it did not.
 *
 * A failure to write is a diagnostic and never a verdict. The image is an attachment for a person,
 * so a full disk must not turn a verification failure into a different failure - nor, worse, let a
 * real one be missed because the process died reporting that it could not draw a picture of it.
 */
void writeDiffImage(RunResult&                              result,
                    const std::filesystem::path&            directory,
                    std::string_view                        screenId,
                    std::string_view                        scope,
                    std::span<const mdux::core::ColorRgba8> frame,
                    std::uint32_t                           width,
                    std::uint32_t                           height,
                    std::span<const Outcome>                scopeOutcomes) {
    std::vector<DiffMark> marks;
    for (const Outcome& outcome : scopeOutcomes) {
        if (outcome.held()) {
            continue;
        }
        marks.push_back(
            DiffMark{.nodeId = outcome.nodeId, .check = outcome.check, .expected = outcome.expected, .found = outcome.found, .foundValid = outcome.foundValid});
    }
    if (marks.empty()) {
        return;
    }

    // The filename, and the encoding that keeps two scopes of one screen from overwriting each
    // other's image, both belong to `mdux.tools.verify.diff` - see `diffImageName()` for why a
    // filter would not be enough.
    const std::filesystem::path path = directory / diffImageName(screenId, scope);

    std::error_code created;
    std::filesystem::create_directories(directory, created);
    if (created) {
        // Attributed to the directory rather than to the file inside it: nothing is wrong with the
        // filename, and naming it would send a reader looking in the wrong place.
        warn(result.diagnostics, directory, "VUI009", "cannot create the diff image directory: " + created.message());
        return;
    }

    const std::vector<mdux::core::ColorRgba8> composed = composeDiff(frame, width, height, marks);
    const std::vector<std::byte>              encoded  = encodePng(composed, width, height);
    if (encoded.empty()) {
        warn(result.diagnostics, path, "VUI009", "the readback could not be encoded as a diff image");
        return;
    }

    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    if (!file) {
        warn(result.diagnostics, path, "VUI009", "cannot write the diff image");
        return;
    }
    result.diffImages.push_back(path);
}

/**
 * @brief Writes one render scope's frame image, and says where it went or why it did not.
 *
 * `writeDiffImage()`'s sibling, and deliberately not a mode of it. That one dims the frame and
 * outlines what failed, which is right for a failure attachment and wrong for the only other
 * question a person asks of a rendered screen: what does it look like. So this writes the readback
 * exactly as it came back - no dimming, no outlines, nothing this tool drew on top - and it writes
 * on a passing run, which is the run whose frame is worth looking at.
 *
 * A failure to write is a diagnostic and never a verdict, for `writeDiffImage()`'s reason: the image
 * is an attachment for a person, and a full disk must not turn a passing verification into a failing
 * one.
 */
void writeFrameImage(RunResult&                              result,
                     const std::filesystem::path&            directory,
                     std::string_view                        screenId,
                     std::string_view                        scope,
                     std::span<const mdux::core::ColorRgba8> frame,
                     std::uint32_t                           width,
                     std::uint32_t                           height) {
    const std::filesystem::path path = directory / frameImageName(screenId, scope);

    std::error_code created;
    std::filesystem::create_directories(directory, created);
    if (created) {
        warn(result.diagnostics, directory, "VUI009", "cannot create the frame image directory: " + created.message());
        return;
    }

    const std::vector<std::byte> encoded = encodePng(frame, width, height);
    if (encoded.empty()) {
        warn(result.diagnostics, path, "VUI009", "the readback could not be encoded as a frame image");
        return;
    }

    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    if (!file) {
        warn(result.diagnostics, path, "VUI009", "cannot write the frame image");
        return;
    }
    result.frameImages.push_back(path);
}

[[nodiscard]] mdux::core::ColorRgba8
groundFor(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node, const mdux::medui::ThemeBinding& theme = {}) {
    mdux::core::ColorRgba8 ground = theme.ground();
    for (const mdux::medui::CompiledNode& candidate : screen.nodes) {
        if (&candidate == &node) {
            break;
        }
        const std::string_view backing = mdux::medui::backingTokenOf(candidate);
        if (backing.empty()) {
            continue;
        }
        const auto right      = static_cast<std::int64_t>(candidate.bounds.x) + candidate.bounds.width;
        const auto bottom     = static_cast<std::int64_t>(candidate.bounds.y) + candidate.bounds.height;
        const auto nodeRight  = static_cast<std::int64_t>(node.bounds.x) + node.bounds.width;
        const auto nodeBottom = static_cast<std::int64_t>(node.bounds.y) + node.bounds.height;
        if (candidate.bounds.x <= node.bounds.x && candidate.bounds.y <= node.bounds.y && right >= nodeRight && bottom >= nodeBottom) {
            const auto color = theme.resolve(backing);
            if (color.has_value()) {
                ground = mdux::medui::quantise(*color);
            }
        }
    }
    return ground;
}

/**
 * @brief How many device composites produced what `colorHash()` compares for a golden node.
 *
 * One, for every node but a reading bound to a sample (`goldenCompositesFor()`, #521). It was two for a bound button until #432, because the face was dimmed and the
 * word was a second composite of the same tint over it. The face is now opaque - `SRC_ALPHA` with an
 * alpha of one writes the source byte exactly - so the face is one write and a glyph edge is one
 * composite of the ink over it, which is the single step of slack `colorHash()` allows. Granting
 * more would admit a face that is wrong by a step.
 */
[[nodiscard]] constexpr std::size_t goldenComposites() noexcept {
    return 1U;
}

/**
 * @brief `goldenComposites()` for a node, given whether a live reading is drawn in it (#521).
 *
 * A `NumericDisplay` bound to a sample paints its field at `boundFieldCoverage` and then its digits in the same tint
 * over it, so a pixel under a glyph edge is two device composites of one tint, not one.
 * `couldBeBlend()` allows one step per composite and a driver rounds each blend its own way: lavapipe's two blends
 * left a blue channel two steps from the ideal where radv's left it within one, which one step of slack refused as
 * `ForeignColour`. Granting the second step is the honest count, not a looser one - and it is bound into the
 * evidence configuration token through `blendToleranceOf()`, so a reader sees which number decided.
 */
[[nodiscard]] constexpr std::size_t goldenCompositesFor(bool liveReading) noexcept {
    return liveReading ? 2U : goldenComposites();
}

/// Whether `node` is a reading whose field a live value is drawn over, given the ids `layered` names.
[[nodiscard]] bool isLayered(const mdux::medui::CompiledNode& node, std::span<const std::string> layered) {
    // A bound duration display (#545) is painted the same way: its field, then its digits and marks over it.
    return (std::holds_alternative<mdux::medui::NumericDisplaySpec>(node.payload) || std::holds_alternative<mdux::medui::DurationSpec>(node.payload))
           && std::ranges::any_of(layered, [&](const std::string& id) { return id == node.id; });
}

/// What a node's *run* is composited onto, and how many device composites produced it.
struct TextGround {
    mdux::core::ColorRgba8 color{};
    std::size_t            composites{0};
};

/**
 * @brief The ground a text check needs, which is not always the ground a golden check needs.
 *
 * `groundFor()` answers what is under the **node**: the surface the driver cleared to, or the panel
 * a `Row` synthesised beneath it. That is the ground `Bounds` and `ColorHash` want, because they ask
 * about the node's content as a whole, and a node that painted its own field has painted something.
 *
 * The two text checks ask a narrower question - "outside every placed glyph, is every pixel of the
 * node still the ground" - and for a component that paints a field *before* its word goes over it,
 * the answer means nothing unless the ground they are given is that field. A `Button` and a
 * `CriticalButton` are the first components that are both: `textKeyOf()` selects them, because each
 * carries a single label key, and each paints its whole rectangle (#261). Handing them the panel's
 * tint reports a correct frame as `InkExtentDiffers`, since every pixel of the field then reads as
 * ink.
 *
 * The face mirrors `recordCaptionedField()` rather than approximating it: the node's tint, opaque
 * since #432, blended over what is under the node. With an alpha of one the blend writes the source
 * byte exactly, so the ground the glyphs are composited onto is the face itself and needs no
 * allowance - `composites = 0` keeps the exact comparison a clear colour or a panel deserves. (Until
 * #432 the face was dimmed, a second device composite, and this returned one.)
 *
 * The word the glyphs are drawn in is not this function's business: `TextExpectation` derives it
 * from the same face through `ThemeBinding::inkOnFace()`, as the runtime does.
 */
[[nodiscard]] TextGround
textGroundFor(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node, const mdux::medui::ThemeBinding& theme = {}) {
    const mdux::core::ColorRgba8 under = groundFor(screen, node, theme);

    const std::optional<mdux::medui::ButtonFace> face = mdux::medui::buttonFace(node.payload);
    if (!face.has_value()) {
        return TextGround{.color = under, .composites = 0};
    }
    const auto tint = theme.resolve(face->colorToken);
    if (!tint.has_value()) {
        // A token the governed table does not define. The runtime refuses that frame outright, so
        // there is no field to be the ground of; leaving it under the node keeps this total and lets
        // the runtime's refusal be the one a reader is shown.
        return TextGround{.color = under, .composites = 0};
    }
    return TextGround{.color = mv::blend(under, mdux::medui::quantise(*tint), 255), .composites = 0};
}

[[nodiscard]] Outcome own(const mv::CheckOutcome& outcome) {
    return {.finding         = outcome.finding,
            .nodeId          = std::string{outcome.nodeId},
            .scope           = std::string{outcome.scope},
            .check           = std::string{outcome.check},
            .expected        = outcome.expected,
            .found           = outcome.found,
            .foundValid      = outcome.foundValid,
            .expectedColor   = outcome.expectedColor,
            .foundColor      = outcome.foundColor,
            .foundColorValid = outcome.foundColorValid,
            .glyphIndex      = outcome.glyphIndex,
            .profile         = outcome.profile};
}

[[nodiscard]] std::string rectangle(mdux::medui::NodeRect value) {
    return std::format("({}, {}, {}x{})", value.x, value.y, value.width, value.height);
}

void reportFailure(RunResult& result, const std::filesystem::path& path, const Outcome& outcome) {
    std::string found   = outcome.foundValid ? rectangle(outcome.found) : "unavailable";
    std::string message = std::format("node '{}', scope '{}', check '{}': {}; expected {}, found {}",
                                      outcome.nodeId,
                                      outcome.scope,
                                      outcome.check,
                                      mv::describe(outcome.finding),
                                      rectangle(outcome.expected),
                                      found);
    if (!outcome.state.empty()) {
        message += std::format("; state '{}'", outcome.state);
    }
    if (outcome.check == mv::spell(mv::CvCheck::ColorHash)) {
        message += std::format("; expected rgba({},{},{},{}), found ",
                               outcome.expectedColor.r,
                               outcome.expectedColor.g,
                               outcome.expectedColor.b,
                               outcome.expectedColor.a);
        message += outcome.foundColorValid
                       ? std::format("rgba({},{},{},{})", outcome.foundColor.r, outcome.foundColor.g, outcome.foundColor.b, outcome.foundColor.a)
                       : "unavailable";
    }
    report(result.diagnostics, path, "VUI101", std::move(message));
}

struct Recording {
    mdux::render::UiRenderer*                renderer{nullptr};
    const mdux::draw::DrawList*              list{nullptr};
    std::optional<mdux::render::RenderError> error;
};

void recordFrame(VkCommandBuffer commandBuffer, void* context) {
    auto& recording = *static_cast<Recording*>(context);
    auto  result    = recording.renderer->record(commandBuffer, *recording.list);
    if (!result.has_value())
        recording.error = result.error();
}

/// What a mirrored frame must show where the left-to-right one is known (ADR-056): a never-mirrored
/// node's pixels unchanged in its moved slot, and a directional `Icon`'s reflected. A node something
/// else is drawn over is left to its own obligations, since the two arrangements cover it differently.
/// Whether `colour` is somewhere within one pixel of (`x`, `y`) in the rectangle `node` of `frame`.
[[nodiscard]] bool foundBeside(std::span<const mdux::core::ColorRgba8> frame,
                               std::size_t                             width,
                               const mdux::medui::NodeRect&            node,
                               std::int32_t                            x,
                               std::int32_t                            y,
                               mdux::core::ColorRgba8                  colour) {
    for (std::int32_t dy = std::max(y - 1, 0); dy <= std::min(y + 1, node.height - 1); ++dy) {
        for (std::int32_t dx = std::max(x - 1, 0); dx <= std::min(x + 1, node.width - 1); ++dx) {
            if (frame[static_cast<std::size_t>(node.y + dy) * width + static_cast<std::size_t>(node.x + dx)] == colour) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] std::optional<std::string> orientationMismatch(const mdux::medui::ScreenPackage&       forward,
                                                             const mdux::medui::ScreenPackage&       backward,
                                                             std::span<const mdux::core::ColorRgba8> left,
                                                             std::span<const mdux::core::ColorRgba8> right) {
    const auto width = static_cast<std::size_t>(forward.surfaceWidth);
    for (std::size_t index = 0; index < forward.nodes.size(); ++index) {
        const mdux::medui::CompiledNode& before = forward.nodes[index];
        const mdux::medui::CompiledNode& after  = backward.nodes[index];
        const auto* icon        = std::get_if<mdux::medui::IconSpec>(&before.payload);
        const bool  reflected   = icon != nullptr && icon->directional;
        const bool  fixed       = !mdux::medui::mirrorsContent(before.payload);
        if (!fixed && !reflected) {
            continue;
        }
        bool covered = false;
        for (std::size_t other = 0; other < forward.nodes.size() && !covered; ++other) {
            const mdux::medui::CompiledNode& over = forward.nodes[other];
            // A face that covers the node whole looks the same under either arrangement.
            const bool ground = std::holds_alternative<mdux::medui::PanelSpec>(over.payload) && other < index;
            covered           = other != index && !ground && mdux::medui::sharesPixel(over.bounds, before.bounds);
        }
        if (covered) {
            continue;
        }
        // A face drawn from arcs is the one content whose edges a rasteriser may settle differently at another
        // position: MoltenVK does, by a pixel (#531). Such a pixel matches if its colour is beside it in the
        // other frame; a reflected arc differs across its whole thickness and is still refused.
        const auto* scalar = std::get_if<mdux::medui::ScalarSpec>(&before.payload);
        const auto* scale  = std::get_if<mdux::medui::ScaleSpec>(&before.payload);
        const bool  curved = std::holds_alternative<mdux::medui::ActivityIndicatorSpec>(before.payload)
                             || (scalar != nullptr && scalar->kind == mdux::medui::ScalarKind::ArcGauge)
                             || (scale != nullptr && scale->shape == mdux::medui::ScaleShape::Radial);
        for (std::int32_t y = 0; y < before.bounds.height; ++y) {
            for (std::int32_t x = 0; x < before.bounds.width; ++x) {
                const std::int32_t from = reflected ? before.bounds.width - 1 - x : x;
                const auto         a    = left[static_cast<std::size_t>(before.bounds.y + y) * width + static_cast<std::size_t>(before.bounds.x + from)];
                const auto         b    = right[static_cast<std::size_t>(after.bounds.y + y) * width + static_cast<std::size_t>(after.bounds.x + x)];
                if (a != b
                    && !(curved && foundBeside(left, width, before.bounds, from, y, b) && foundBeside(right, width, after.bounds, x, y, a))) {
                    return std::format("'{}' is {} but its pixel ({}, {}) {}",
                                       before.id,
                                       reflected ? "a directional icon" : "never mirrored",
                                       x,
                                       y,
                                       reflected ? "is not the reflection of the left-to-right one" : "differs from the left-to-right one");
                }
            }
        }
    }
    return std::nullopt;
}

}  // namespace

// `OwnedGolden` is defined in the module interface (it is exported for the scenario-capture driver,
// #321). This is its reader's implementation; the anonymous-namespace helpers it calls
// (`readText`, `report`, `hexDigest`, `json`, `stringMember`, …) remain visible here.
std::optional<std::vector<OwnedGolden>>
readGoldens(const std::filesystem::path& path, std::string& digestOut, std::vector<cli::Diagnostic>& diagnostics) {
    const auto text = readText(path);
    if (!text.has_value()) {
        report(diagnostics, path, "VUI002", "cannot read goldens.json");
        return std::nullopt;
    }
    digestOut = hexDigest(*text);
    auto root = json::parse(*text);
    if (!root.has_value() || root->kind() != json::Value::Kind::Array) {
        report(diagnostics, path, "VUI003", "goldens.json is not a canonical JSON array");
        return std::nullopt;
    }
    auto canonical = json::write(*root);
    if (!canonical.has_value() || *canonical != *text) {
        report(diagnostics,
               path,
               "VUI003",
               "goldens.json is not in canonical committed form",
               "Re-bake with mdux-bake-update; do not hand-edit generated artifacts.");
        return std::nullopt;
    }

    std::vector<OwnedGolden> result;
    result.reserve(root->elements().size());
    std::unordered_set<std::string> ids;
    for (const json::Value& item : root->elements()) {
        const bool        hasText      = item.find("textKey") != nullptr;
        const bool        hasColor     = item.find("colorToken") != nullptr;
        const std::size_t expectedSize = 3U + (hasText ? 1U : 0U) + (hasColor ? 1U : 0U);
        const bool        knownMembers = item.kind() == json::Value::Kind::Object && item.members().size() == expectedSize && item.find("bounds") != nullptr
                                  && item.find("cvChecks") != nullptr && item.find("nodeId") != nullptr
                                  && std::ranges::all_of(item.members(), [](const json::Member& member) {
                                         return member.key == "bounds" || member.key == "colorToken" || member.key == "cvChecks" || member.key == "nodeId"
                                                || member.key == "textKey";
                                     });
        if (!knownMembers) {
            report(diagnostics, path, "VUI003", "a golden entry has unknown, missing, or wrongly ordered members");
            return std::nullopt;
        }
        const auto         nodeId = stringMember(item, "nodeId");
        const json::Value* bounds = item.find("bounds");
        const json::Value* checks = item.find("cvChecks");
        if (!nodeId.has_value() || nodeId->empty() || bounds == nullptr || checks == nullptr || !exactMembers(*bounds, {"height", "width", "x", "y"})
            || checks->kind() != json::Value::Kind::Array) {
            report(diagnostics, path, "VUI003", "a golden entry has an invalid nodeId, bounds, or cvChecks");
            return std::nullopt;
        }
        const auto x      = integerMember(*bounds, "x");
        const auto y      = integerMember(*bounds, "y");
        const auto width  = integerMember(*bounds, "width");
        const auto height = integerMember(*bounds, "height");
        if (!x || !y || !width || !height) {
            report(diagnostics, path, "VUI003", "a golden bound is not a 32-bit integer");
            return std::nullopt;
        }

        OwnedGolden golden{
            .nodeId     = std::string{*nodeId},
            .bounds     = {.x = *x, .y = *y, .width = *width, .height = *height},
            .textKey    = {},
            .colorToken = {},
            .checks     = {}
        };
        if (!ids.insert(golden.nodeId).second) {
            report(diagnostics, path, "VUI003", "goldens.json contains duplicate nodeId '" + golden.nodeId + "'");
            return std::nullopt;
        }
        if (hasText) {
            const auto value = stringMember(item, "textKey");
            if (!value.has_value()) {
                report(diagnostics, path, "VUI003", "a golden textKey is not a string");
                return std::nullopt;
            }
            golden.textKey = *value;
        }
        if (hasColor) {
            const auto value = stringMember(item, "colorToken");
            if (!value.has_value()) {
                report(diagnostics, path, "VUI003", "a golden colorToken is not a string");
                return std::nullopt;
            }
            golden.colorToken = *value;
        }
        for (const json::Value& checkValue : checks->elements()) {
            auto name = checkValue.asString();
            if (!name.has_value()) {
                report(diagnostics, path, "VUI003", "a cvChecks entry is not a string");
                return std::nullopt;
            }
            auto parsed = mv::parseCvCheck(*name);
            if (!parsed.has_value()) {
                report(diagnostics, path, "VUI003", "goldens.json names unknown check '" + std::string{*name} + "'");
                return std::nullopt;
            }
            golden.checks.push_back(*parsed);
        }
        result.push_back(std::move(golden));
    }
    return result;
}


namespace {

/// The node an expectation is built from: the screen's own for a node with one word, since the
/// expectation proves it is that one, and the derived word for a choice control.
[[nodiscard]] const mdux::medui::CompiledNode& nodeOf(const mdux::medui::ScreenPackage& screen, const TextTarget& word) noexcept {
    const mdux::medui::CompiledNode* own = screen.find(word.owner);
    return own != nullptr && !mv::textKeyOf(*own).empty() ? *own : word.node;
}

}  // namespace

FrameEvaluation evaluateFrame(const mdux::medui::ScreenPackage&    screen,
                              std::span<const mv::GoldenEntry>     goldens,
                              mv::RenderScope                      scope,
                              const mdux::medui::TextBinding*      binding,
                              std::span<const std::byte>           atlas,
                              const mv::FramebufferView&           frame,
                              const mdux::medui::ThemeBinding&     theme,
                              const mv::FramebufferView*           switchedOn,
                              std::span<const mv::FramebufferView> viewFrames,
                              std::span<const std::string>         skippedWords,
                              std::span<const std::string>         layeredNodes) {
    FrameEvaluation result;
    const bool      hasText = binding != nullptr;

    for (const mv::GoldenEntry& golden : goldens) {
        // The caller's pre-render pass rejects both of these, so reaching either here means that
        // validation and rendering have drifted apart. Say so rather than dereferencing null.
        const auto* node = screen.find(golden.nodeId);
        if (node == nullptr) {
            result.failure = "validated golden node '" + std::string{golden.nodeId} + "' vanished before render";
            return result;
        }
        const auto expectation =
            mv::GoldenExpectation::create(golden, screen, scope, groundFor(screen, *node, theme), goldenCompositesFor(isLayered(*node, layeredNodes)), theme);
        if (!expectation.has_value()) {
            result.failure = "validated golden expectation for node '" + std::string{golden.nodeId}
                             + "' became unconstructible before render: " + std::string{mv::describe(expectation.error())};
            return result;
        }
        for (mv::CvCheck check : golden.cvChecks) {
            const auto checked = check == mv::CvCheck::Bounds ? mv::goldenBounds(frame, *expectation) : mv::colorHash(frame, *expectation);
            Outcome    owned   = own(checked);
            owned.ground                = expectation->ground();
            owned.groundThreshold       = mv::groundThresholdOf(check, expectation->composites());
            owned.blendTolerance        = mv::blendToleranceOf(check, expectation->composites());
            owned.measuredAgainstGround = true;
            // Only colorHash() consults the paired ink, so only its outcome records it.
            owned.hasInk = check == mv::CvCheck::ColorHash && expectation->hasInk();
            if (owned.hasInk) {
                owned.ink = expectation->ink();
            }
            owned.hasBorder = check == mv::CvCheck::ColorHash && expectation->hasBorder();
            if (owned.hasBorder) {
                owned.border = expectation->border();
            }
            result.outcomes.push_back(std::move(owned));
        }
    }

    if (hasText) {
        const TextTargets words = textTargets(screen);
        for (const TextTarget& word : words.targets) {
            if (std::ranges::any_of(skippedWords, [&](const std::string& skipped) { return skipped == word.id; })) {
                continue;
            }
            const mdux::medui::CompiledNode& node = nodeOf(screen, word);
            if (word.value != 0 && switchedOn == nullptr) {
                result.failure = "node '" + std::string{node.id} + "' needs a frame with its switch on, and none was rendered";
                return result;
            }
            if (word.frame > viewFrames.size()) {
                result.failure = "node '" + std::string{node.id} + "' needs a frame with another view of its list, and none was rendered";
                return result;
            }
            const mv::FramebufferView& drawn       = word.value != 0 ? *switchedOn : word.frame != 0 ? viewFrames[word.frame - 1] : frame;
            const TextGround           textGround  = textGroundFor(screen, node, theme);
            const auto       expectation = mv::TextExpectation::create(screen, node, *binding, atlas, scope, textGround.color, textGround.composites, theme);
            if (!expectation.has_value()) {
                result.failure = "validated text expectation for node '" + std::string{node.id}
                                 + "' became unconstructible before render: " + std::string{mv::describe(expectation.error())};
                return result;
            }
            for (const mv::CheckOutcome& checked : {mv::inkContainment(drawn, *expectation), mv::localizedTextPresence(drawn, *expectation)}) {
                result.outcomes.push_back(own(checked));
                result.outcomes.back().nodeId = word.id;
            }
        }
    }
    return result;
}

std::vector<mdux::medui::SelectionSlot> selectionSlots(const mdux::medui::ScreenPackage& screen) {
    std::vector<mdux::medui::SelectionSlot> slots;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (std::holds_alternative<mdux::medui::SelectionSpec>(node.payload)) {
            slots.push_back({.nodeId = node.id, .selected = 1U});
        }
    }
    return slots;
}

std::vector<mdux::medui::ConfirmView> confirmStateViews(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node) {
    std::vector<mdux::medui::ConfirmView> views;
    const auto*                           spec = std::get_if<mdux::medui::ConfirmSpec>(&node.payload);
    if (spec == nullptr) {
        return views;
    }
    using Phase = mdux::medui::ConfirmPhase;
    if (spec->mode == mdux::medui::ConfirmMode::TwoStep) {
        views.push_back({.screenId = screen.id, .nodeId = node.id, .phase = Phase::Armed});
        return views;
    }
    const Phase phase = spec->mode == mdux::medui::ConfirmMode::HoldToConfirm ? Phase::Holding : Phase::Sliding;
    for (const std::uint32_t progress : {0U, mdux::medui::confirmProgressFull / 2, mdux::medui::confirmProgressFull}) {
        views.push_back({.screenId = screen.id, .nodeId = node.id, .phase = phase, .progress = progress});
    }
    return views;
}

std::vector<mdux::medui::LockView> lockStateViews(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node) {
    std::vector<mdux::medui::LockView> views;
    const auto*                        spec = std::get_if<mdux::medui::ScreenLockSpec>(&node.payload);
    if (spec == nullptr) {
        return views;
    }
    using Phase             = mdux::medui::LockPhase;
    const std::size_t shown = mdux::medui::lockScreenKey(screen.id);
    const bool        hold  = spec->unlock == mdux::medui::UnlockGesture::HoldToUnlock;
    views.push_back({.screen = shown, .phase = hold ? Phase::Holding : Phase::Sliding, .progress = mdux::medui::unlockProgressFull / 2});
    views.push_back({.screen = shown, .phase = hold ? Phase::Ready : Phase::Sliding, .progress = mdux::medui::unlockProgressFull});
    return views;
}

/// Every state a quantity input's entry can show (#541): empty, as long as it can be, refused for each reason, and
/// read back within its soft limits, below and above them.
std::vector<mdux::medui::QuantityView> quantityStateViews(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node) {
    std::vector<mdux::medui::QuantityView> views;
    const auto*                            spec = std::get_if<mdux::medui::QuantitySpec>(&node.payload);
    if (spec == nullptr) {
        return views;
    }
    const auto shape = mdux::medui::quantityShape(spec->pattern, spec->unit);
    if (!shape.has_value()) {
        return views;
    }
    using Stage   = mdux::medui::QuantityStage;
    using Refusal = mdux::medui::QuantityRefusal;
    mdux::medui::QuantityView entering{.screenId = screen.id, .nodeId = node.id, .stage = Stage::Entering};
    views.push_back(entering);
    const std::size_t whole = shape->whole;
    for (std::size_t digit = 0; digit < whole + shape->fraction && entering.length < entering.typed.size(); ++digit) {
        if (digit == whole) {
            entering.typed[entering.length++] = U'.';
        }
        entering.typed[entering.length++] = U'8';
    }
    views.push_back(entering);
    for (const Refusal refusal : {Refusal::Invalid, Refusal::OutOfRange}) {
        mdux::medui::QuantityView refused = entering;
        refused.refusal                   = refusal;
        views.push_back(refused);
    }
    const auto readBack = [&](std::int64_t value) {
        views.push_back({.screenId = screen.id, .nodeId = node.id, .stage = Stage::ReadBack, .value = value});
    };
    readBack(spec->hasSoftMax ? spec->softMax : spec->hardMax);
    if (spec->hasSoftMin && spec->softMin > spec->hardMin) {
        readBack(spec->hardMin);
    }
    if (spec->hasSoftMax && spec->softMax < spec->hardMax) {
        readBack(spec->hardMax);
    }
    return views;
}

/// The pair a limit editor is drawn with at rest: a quarter and three quarters along its grid.
[[nodiscard]] mdux::medui::LimitSlot restLimits(const mdux::medui::CompiledNode& node, const mdux::medui::LimitSpec& spec) {
    const std::int64_t steps = (spec.maximum - spec.minimum) / spec.step;
    return {.nodeId = node.id, .low = spec.minimum + (steps / 4) * spec.step, .high = spec.minimum + ((3 * steps + 3) / 4) * spec.step};
}

/// Every state a limit editor can show (#542): at rest, at both ends of its range and with each limit at one end;
/// then each limit edited unchanged and moved to the end of its side, and each refused as crossing.
std::vector<TextTargets::LimitCase> limitStateViews(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node) {
    std::vector<TextTargets::LimitCase> cases;
    const auto*                         spec = std::get_if<mdux::medui::LimitSpec>(&node.payload);
    if (spec == nullptr || spec->step <= 0 || spec->maximum - spec->minimum < spec->step) {
        return cases;
    }
    const std::int64_t           steps  = (spec->maximum - spec->minimum) / spec->step;
    const std::int64_t           middle = spec->minimum + std::max<std::int64_t>(steps / 2, 1) * spec->step;
    const mdux::medui::LimitSlot rest   = restLimits(node, *spec);
    cases.push_back({.slot = rest});
    for (const auto& [low, high] : {std::pair{spec->minimum, middle}, std::pair{middle, spec->maximum}, std::pair{spec->minimum, spec->maximum}}) {
        if (low < high && (low != rest.low || high != rest.high)) {
            cases.push_back({.slot = {.nodeId = node.id, .low = low, .high = high}});
        }
    }
    using mdux::medui::LimitSide;
    for (const LimitSide side : {LimitSide::Low, LimitSide::High}) {
        const std::int64_t     held = side == LimitSide::Low ? rest.low : rest.high;
        const std::int64_t     end  = side == LimitSide::Low ? spec->minimum : spec->maximum;
        mdux::medui::LimitView view{.screenId = screen.id, .nodeId = node.id, .side = side, .editing = true, .proposed = held};
        cases.push_back({.slot = rest, .view = view});
        if (end != held) {
            view.proposed = end;
            cases.push_back({.slot = rest, .view = view});
        }
        view.proposed = held;
        view.crossed  = true;
        cases.push_back({.slot = rest, .view = view});
    }
    return cases;
}

/// The pairs a frame of `screen` binds: every limit editor at rest, except `shown`'s node, which shows its pair.
[[nodiscard]] std::vector<mdux::medui::LimitSlot> limitSlots(const mdux::medui::ScreenPackage& screen, const mdux::medui::LimitSlot& shown = {}) {
    std::vector<mdux::medui::LimitSlot> slots;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (const auto* spec = std::get_if<mdux::medui::LimitSpec>(&node.payload); spec != nullptr && spec->step > 0) {
            slots.push_back(shown.nodeId == node.id ? shown : restLimits(node, *spec));
        }
    }
    return slots;
}

/// `view` with its typed digits and point written as `words`' locale writes them.
[[nodiscard]] mdux::medui::QuantityView localised(mdux::medui::QuantityView view, const mdux::medui::LocaleBinding& languages) {
    const mdux::text::NumberFormat format =
        languages.text().text() != nullptr && languages.text().text()->numberFormat.has_value() ? *languages.text().text()->numberFormat
                                                                                                : mdux::text::NumberFormat{};
    for (std::size_t index = 0; index < view.length && index < view.typed.size(); ++index) {
        view.typed[index] = view.typed[index] == U'.' ? format.decimal : format.zeroDigit + (view.typed[index] - U'0');
    }
    return view;
}

std::vector<mdux::medui::SelectionSlot> selectionStateViews(const mdux::medui::CompiledNode& node) {
    std::vector<mdux::medui::SelectionSlot> views;
    const auto*                             spec = std::get_if<mdux::medui::SelectionSpec>(&node.payload);
    if (spec == nullptr || spec->keys.empty() || spec->visibleRows == 0) {
        return views;
    }
    const auto count = static_cast<std::uint32_t>(spec->keys.size());
    const auto add   = [&](const mdux::medui::SelectionSlot& view) {
        const bool held = std::ranges::any_of(views, [&](const mdux::medui::SelectionSlot& other) {
            return other.selected == view.selected && other.first == view.first && other.open == view.open;
        });
        if (!held) {
            views.push_back(view);
        }
    };
    if (spec->kind == mdux::medui::SelectionKind::WheelPicker) {
        for (const std::uint32_t option : {0U, (count - 1U) / 2U, count - 1U}) {
            add({.nodeId = node.id, .selected = 1U << option});
        }
        return views;
    }
    const std::uint32_t pages    = (count + spec->visibleRows - 1U) / spec->visibleRows;
    const bool          dropdown = spec->kind == mdux::medui::SelectionKind::Dropdown;
    if (dropdown) {
        add({.nodeId = node.id, .selected = 1U});
    }
    for (const std::uint32_t page : {0U, (pages - 1U) / 2U, pages - 1U}) {
        add({.nodeId = node.id, .selected = 1U, .first = page * spec->visibleRows, .open = dropdown});
    }
    return views;
}

namespace {

/// One target per word a selection control can show: every option in its row on its page, at the
/// centre of a wheel, and for a `Dropdown` on its face as well as in its open list (#486).
void addSelectionTargets(TextTargets& result, const mdux::medui::CompiledNode& node, const mdux::medui::SelectionSpec& spec) {
    const auto add = [&](std::size_t row, std::uint32_t option, const mdux::medui::SelectionSlot& view, std::string id) {
        const auto word = mv::selectionWord(node, row, option);
        if (!word.has_value()) {
            return;
        }
        std::size_t frame = 0;
        if (view.selected != 1U || view.first != 0 || view.open) {
            const auto found = std::ranges::find_if(result.views, [&](const mdux::medui::SelectionSlot& held) {
                return held.nodeId == view.nodeId && held.selected == view.selected && held.first == view.first && held.open == view.open;
            });
            frame            = static_cast<std::size_t>(found - result.views.begin()) + 1;
            if (found == result.views.end()) {
                result.views.push_back(view);
            }
        }
        result.targets.push_back({.node = *word, .owner = node.id, .id = std::move(id), .value = 0, .frame = frame});
    };
    for (std::uint32_t option = 0; option < spec.keys.size() && option < mdux::medui::maxSelectionOptions; ++option) {
        if (spec.kind == mdux::medui::SelectionKind::WheelPicker) {
            add(spec.visibleRows / 2U, option, {.nodeId = node.id, .selected = 1U << option}, std::format("{}/{}", node.id, option));
            continue;
        }
        const std::uint32_t row      = option % spec.visibleRows;
        const bool          dropdown = spec.kind == mdux::medui::SelectionKind::Dropdown;
        add(row, option, {.nodeId = node.id, .selected = 1U, .first = option - row, .open = dropdown}, std::format("{}/{}", node.id, option));
        if (dropdown) {
            add(spec.visibleRows, option, {.nodeId = node.id, .selected = 1U << option}, std::format("{}/face/{}", node.id, option));
        }
    }
}

}  // namespace

TableData tableData(const mdux::medui::ScreenPackage& screen, const TablePage& page) {
    TableData data;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        const auto* table = std::get_if<mdux::medui::TableSpec>(&node.payload);
        if (table == nullptr) {
            continue;
        }
        const std::size_t   columns = mdux::medui::tableColumns(*table);
        const std::uint32_t shift   = node.id == page.shiftedNode ? page.shift : 0U;
        auto&               cells   = data.cells.emplace_back();
        for (std::size_t row = 0; row < table->maxRows; ++row) {
            for (std::size_t column = 0; column < columns; ++column) {
                const mdux::medui::CellKind kind  = table->columnKinds[column];
                std::size_t words = kind == mdux::medui::CellKind::Text ? table->textKeys.size() : table->stateKeys.size();
                if (kind == mdux::medui::CellKind::Numeric) {
                    // At most two digits, and no more than the column's own rendering holds.
                    const auto digits = std::ranges::count(table->templatePatterns[mdux::medui::tableNumericIndex(*table, column)], '#');
                    words             = digits > 1 ? 100U : 10U;
                }
                const std::size_t           value = (row + column + shift) % std::max<std::size_t>(words, 1U);
                cells.push_back({.value   = static_cast<std::int64_t>(value),
                                 .quality = page.qualities ? static_cast<std::uint8_t>((row * columns + column) % mdux::medui::dataQualityCount)
                                                           : std::uint8_t{0}});
            }
        }
        const std::uint32_t perPage    = std::max<std::uint32_t>(table->rowsPerPage, 1U);
        const std::uint32_t rows       = table->maxRows;
        data.slots.push_back(
            {.nodeId = node.id, .cells = cells, .rows = rows, .first = page.last && rows > 0 ? (rows - 1U) / perPage * perPage : 0U});
    }
    return data;
}

namespace {

/// `render()` with the page being verified bound, for a screen that still holds its switcher.
[[nodiscard]] auto
renderShown(const mdux::medui::ScreenPackage&    screen,
            mdux::draw::DrawList&                list,
            const mdux::medui::LocaleBinding&    text       = {},
            const mdux::medui::ImageBinding&     image      = {},
            const mdux::medui::SignalBinding&    signals    = {},
            const mdux::medui::ReadingBinding&   readings   = {},
            const mdux::medui::StatusBinding&    status     = {},
            const mdux::medui::TextInputBinding& inputs     = {},
            const mdux::medui::ViewportBinding&  viewports  = {},
            const mdux::medui::ThemeBinding&     theme      = {},
            const mdux::medui::StateBinding&     states     = {},
            const mdux::medui::ChoiceBinding&    choices    = {},
            const mdux::medui::RangeBinding&     ranges     = {},
            const mdux::medui::SelectionBinding& selections = {},
            const mdux::medui::ScalarBinding&    scalars    = {},
            const mdux::medui::ChartBinding&     charts     = {},
            const mdux::medui::TableBinding&     tables     = {},
            const mdux::medui::KeyboardView&     keyboards  = {},
            const mdux::medui::DateTimeBinding&  dates      = {},
            const mdux::medui::MotionView&       motion     = {},
            const mdux::medui::AlarmBinding&     alarms     = {},
            const mdux::medui::ParameterBinding& parameters = {},
            const mdux::medui::NoticeQueue&      notices    = {},
            const mdux::medui::ConfirmView&      confirm    = {},
            const mdux::medui::QuantityBinding&  quantities = {},
            const mdux::medui::QuantityView&     entry      = {},
            const mdux::medui::LimitBinding&     limits     = {},
            const mdux::medui::LimitView&        limitEdit  = {},
            const mdux::medui::SweepBinding&     sweeps     = {},
            const mdux::medui::TrendBinding&     trends     = {},
            const mdux::medui::DurationBinding&  durations  = {},
            const mdux::medui::PatientBinding&   patients   = {},
            const mdux::medui::LockBinding&      locks      = {},
            const mdux::medui::LockView&         unlocking  = {}) noexcept {
    // A copy that holds only some of the screen (a table drawn alone, or a view without another page's menu) binds
    // only the nodes it holds.
    std::vector<mdux::medui::PageSlot> shown;
    for (const mdux::medui::PageSlot& slot : std::span<const mdux::medui::PageSlot>{boundPages, boundPageCount}) {
        if (screen.find(slot.nodeId) != nullptr) {
            shown.push_back(slot);
        }
    }
    const auto pages = mdux::medui::PageBinding::create(screen, shown);
    std::vector<mdux::medui::TrendSlot> held;
    for (const mdux::medui::TrendSlot& slot : trends.slots()) {
        if (screen.find(slot.nodeId) != nullptr) {
            held.push_back(slot);
        }
    }
    const auto trendsHeld = mdux::medui::TrendBinding::create(screen, held).value_or(mdux::medui::TrendBinding{});
    std::vector<mdux::medui::DurationSlot> timed;
    for (const mdux::medui::DurationSlot& slot : durations.slots()) {
        if (screen.find(slot.nodeId) != nullptr) {
            timed.push_back(slot);
        }
    }
    const auto timedHeld = mdux::medui::DurationBinding::create(screen, timed).value_or(mdux::medui::DurationBinding{});
    return mdux::medui::render(screen, list, text, image, signals, readings, status, inputs, viewports, theme, states, choices, ranges, selections, scalars,
                               charts, tables, keyboards, dates, motion, alarms, parameters,
                               pages.value_or(mdux::medui::PageBinding{}), notices,
                               screen.find(confirm.nodeId) != nullptr ? confirm : mdux::medui::ConfirmView{}, quantities,
                               screen.find(entry.nodeId) != nullptr ? entry : mdux::medui::QuantityView{}, limits,
                               screen.find(limitEdit.nodeId) != nullptr ? limitEdit : mdux::medui::LimitView{}, sweeps,
                               trends.slots().empty() ? mdux::medui::TrendBinding{} : trendsHeld,
                               durations.slots().empty() ? mdux::medui::DurationBinding{} : timedHeld,
                               patients,
                               // A role variant is verified as the role it was compiled for, and for no other (#550, ADR-085): every
                               // frame of it is drawn with that role stated, so a variant that does not state its own is refused.
                               locks.operatingAs(screen.role), unlocking);
}

}  // namespace

TextTargets textTargets(const mdux::medui::ScreenPackage& screen) {
    TextTargets result;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (!mv::textKeyOf(node).empty()) {
            result.targets.push_back({.node = node, .owner = node.id, .id = std::string{node.id}, .value = 0});
            continue;
        }
        if (const auto* selection = std::get_if<mdux::medui::SelectionSpec>(&node.payload); selection != nullptr) {
            addSelectionTargets(result, node, *selection);
            continue;
        }
        // One word per tab, as the page being verified draws it (#532), or one per wizard step (#535).
        if (const auto* paged = std::get_if<mdux::medui::PagedSpec>(&node.payload); paged != nullptr) {
            const std::size_t tabs   = std::min(paged->tabKeys.size(), mdux::medui::maxTabs);
            const bool        wizard = paged->kind == mdux::medui::PagedKind::Wizard;
            for (std::size_t tab = 0; tab < tabs; ++tab) {
                const mdux::medui::PageSlot* slot  = shownPage(node.id);
                const bool                   shown = !wizard && slot != nullptr && slot->page == tab;
                if (const auto word = mv::choiceWord(node, shown ? tabs + tab : tab); word.has_value()) {
                    result.targets.push_back({.node = *word, .owner = node.id, .id = std::format("{}/{}", node.id, tab), .value = 0});
                }
            }
            continue;
        }
        if (std::holds_alternative<mdux::medui::ToastSpec>(node.payload)) {
            continue;  // below: each notice needs its own frame, numbered after the tables'
        }
        if (std::holds_alternative<mdux::medui::ConfirmSpec>(node.payload)) {
            continue;  // below: each state needs its own frame, numbered after the notices'
        }
        if (std::holds_alternative<mdux::medui::QuantitySpec>(node.payload)) {
            continue;  // below: each state of an entry needs its own frame, numbered after the confirmed actions'
        }
        // A `ScreenLock`'s state word and label are on the rest frame, which is locked; the release word is below.
        if (std::holds_alternative<mdux::medui::ScreenLockSpec>(node.payload)) {
            for (std::size_t index = 0; index < 2; ++index) {
                if (const auto word = mv::choiceWord(node, index); word.has_value()) {
                    result.targets.push_back({.node = *word, .owner = node.id, .id = std::format("{}/{}", node.id, index), .value = 0});
                }
            }
            continue;
        }
        // A limit editor's two names are on the rest frame; the words of an edit are below.
        if (std::holds_alternative<mdux::medui::LimitSpec>(node.payload)) {
            for (const mdux::medui::LimitWord which : {mdux::medui::LimitWord::Low, mdux::medui::LimitWord::High}) {
                if (const auto word = mv::choiceWord(node, static_cast<std::size_t>(which)); word.has_value()) {
                    result.targets.push_back({.node  = *word,
                                              .owner = node.id,
                                              .id    = std::format("{}/{}", node.id, static_cast<unsigned>(which)),
                                              .value = 0});
                }
            }
            continue;
        }
        // A menu's words (#534): every item, or those of the page this run shows.
        if (const auto* menu = std::get_if<mdux::medui::MenuSpec>(&node.payload); menu != nullptr) {
            const mdux::medui::PageSlot* slot = shownPage(node.id);
            for (std::size_t item = 0; item < menu->itemKeys.size(); ++item) {
                if (slot != nullptr && (menu->rows == 0 || item / menu->rows != slot->page)) {
                    continue;
                }
                if (const auto word = mv::choiceWord(node, item); word.has_value()) {
                    result.targets.push_back({.node = *word, .owner = node.id, .id = std::format("{}/{}", node.id, item), .value = 0});
                }
            }
            continue;
        }
        // A `RegionSelector` writes the name of the selected region only: a frame per region, below.
        if (std::holds_alternative<mdux::medui::RegionSelectorSpec>(node.payload)) {
            continue;
        }
        const auto* choice = std::get_if<mdux::medui::ChoiceSpec>(&node.payload);
        for (std::size_t index = 0;; ++index) {
            // Every word `choiceWord()` knows: a choice's, an `IconButton`'s, a `ButtonGroup`'s keys.
            const auto word = mv::choiceWord(node, index);
            if (!word.has_value()) {
                break;
            }
            result.targets.push_back({.node  = *word,
                                      .owner = node.id,
                                      .id    = std::format("{}/{}", node.id, index),
                                      .value = choice != nullptr && choice->kind == mdux::medui::ChoiceKind::Switch ? static_cast<std::uint32_t>(index) : 0U});
        }
    }
    // The words of the tables' cells last, so their views are numbered after every selection view.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        const auto* table = std::get_if<mdux::medui::TableSpec>(&node.payload);
        if (table == nullptr) {
            continue;
        }
        for (const mdux::medui::CellKind kind : {mdux::medui::CellKind::Text, mdux::medui::CellKind::State}) {
            const auto found = std::ranges::find(table->columnKinds, kind);
            if (found == table->columnKinds.end()) {
                continue;
            }
            const auto        column = static_cast<std::size_t>(found - table->columnKinds.begin());
            const auto        keys   = kind == mdux::medui::CellKind::Text ? table->textKeys : table->stateKeys;
            const std::size_t count  = keys.size();
            for (std::size_t index = 0; index < count; ++index) {
                const auto word = mv::tableWord(node, 0, column, keys[index]);
                if (!word.has_value()) {
                    continue;
                }
                const auto  shift = static_cast<std::uint32_t>((index + count - column % count) % count);
                std::size_t frame = 0;
                if (shift != 0) {
                    auto held = std::ranges::find_if(result.tableViews, [&](const TextTargets::TableView& view) {
                        return view.nodeId == node.id && view.shift == shift;
                    });
                    frame     = result.views.size() + static_cast<std::size_t>(held - result.tableViews.begin()) + 1;
                    if (held == result.tableViews.end()) {
                        result.tableViews.push_back({.nodeId = node.id, .shift = shift});
                    }
                }
                result.targets.push_back({.node  = *word,
                                          .owner = node.id,
                                          .id    = std::format("{}/{}/{}", node.id, kind == mdux::medui::CellKind::Text ? "text" : "state", index),
                                          .value = 0,
                                          .frame = frame});
            }
        }
    }
    // A `Toast` shows one notice at a time, and none until the host posts one (#536): a frame per notice.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        const auto* toast = std::get_if<mdux::medui::ToastSpec>(&node.payload);
        if (toast == nullptr) {
            continue;
        }
        for (std::size_t message = 0; message < toast->messageKeys.size(); ++message) {
            if (const auto word = mv::choiceWord(node, message); word.has_value()) {
                result.noticeViews.push_back({.nodeId = node.id, .message = static_cast<std::uint32_t>(message)});
                result.targets.push_back({.node  = *word,
                                          .owner = node.id,
                                          .id    = std::format("{}/{}", node.id, message),
                                          .value = 0,
                                          .frame = result.views.size() + result.tableViews.size() + result.noticeViews.size()});
            }
        }
    }
    // A `ConfirmAction` (#540): its idle word in the static frame, then the word of every other state it can show.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (!std::holds_alternative<mdux::medui::ConfirmSpec>(node.payload)) {
            continue;
        }
        if (const auto word = mv::choiceWord(node, 0); word.has_value()) {
            result.targets.push_back({.node = *word, .owner = node.id, .id = std::format("{}/0", node.id), .value = 0});
        }
        std::size_t state = 1;
        for (const mdux::medui::ConfirmView& view : confirmStateViews(screen, node)) {
            if (const auto word = mv::choiceWord(node, view.phase == mdux::medui::ConfirmPhase::Armed ? 1 : 0); word.has_value()) {
                result.confirmViews.push_back(view);
                result.targets.push_back(
                    {.node  = *word,
                     .owner = node.id,
                     .id    = std::format("{}/{}", node.id, state++),
                     .value = 0,
                     .frame = result.views.size() + result.tableViews.size() + result.noticeViews.size() + result.confirmViews.size()});
            }
        }
    }
    // A `QuantityInput` (#541): the words of every state of its entry.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        std::size_t state = 0;
        for (const mdux::medui::QuantityView& view : quantityStateViews(screen, node)) {
            result.quantityViews.push_back(view);
            const std::size_t frame = result.views.size() + result.tableViews.size() + result.noticeViews.size() + result.confirmViews.size()
                                      + result.quantityViews.size();
            const auto shows = [&](mdux::medui::QuantityWord which) {
                if (const auto word = mv::choiceWord(node, static_cast<std::size_t>(which)); word.has_value()) {
                    result.targets.push_back({.node  = *word,
                                              .owner = node.id,
                                              .id    = std::format("{}/{}/{}", node.id, state, static_cast<unsigned>(which)),
                                              .value = 0,
                                              .frame = frame});
                }
            };
            using mdux::medui::QuantityWord;
            const auto* spec = std::get_if<mdux::medui::QuantitySpec>(&node.payload);
            if (view.stage == mdux::medui::QuantityStage::ReadBack) {
                const mdux::medui::SoftBreach breach = mdux::medui::quantitySoftBreach(*spec, view.value);
                shows(breach == mdux::medui::SoftBreach::Below   ? QuantityWord::BelowSoft
                      : breach == mdux::medui::SoftBreach::Above ? QuantityWord::AboveSoft
                                                                 : QuantityWord::ReadBack);
                shows(QuantityWord::Cancel);
                shows(QuantityWord::Confirm);
            } else if (view.refusal != mdux::medui::QuantityRefusal::None) {
                shows(view.refusal == mdux::medui::QuantityRefusal::Invalid ? QuantityWord::Invalid : QuantityWord::OutOfRange);
            }
            ++state;
        }
    }
    // A `LimitEditor` (#542): the rest pairs need a frame each, and each edit the words it shows.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        std::size_t state = 0;
        for (const TextTargets::LimitCase& shown : limitStateViews(screen, node)) {
            result.limitViews.push_back(shown);
            const std::size_t frame = result.views.size() + result.tableViews.size() + result.noticeViews.size() + result.confirmViews.size()
                                      + result.quantityViews.size() + result.limitViews.size();
            const auto shows = [&](mdux::medui::LimitWord which) {
                if (const auto word = mv::choiceWord(node, static_cast<std::size_t>(which)); word.has_value()) {
                    result.targets.push_back({.node  = *word,
                                              .owner = node.id,
                                              .id    = std::format("{}/{}/{}", node.id, state, static_cast<unsigned>(which)),
                                              .value = 0,
                                              .frame = frame});
                }
            };
            using mdux::medui::LimitWord;
            if (shown.view.editing) {
                if (shown.view.crossed) {
                    shows(LimitWord::Crossed);
                } else {
                    shows(shown.view.side == mdux::medui::LimitSide::Low ? LimitWord::NewLow : LimitWord::NewHigh);
                    const std::int64_t held = shown.view.side == mdux::medui::LimitSide::Low ? shown.slot.low : shown.slot.high;
                    if (shown.view.proposed != held) {
                        shows(LimitWord::Confirm);
                    }
                }
                shows(LimitWord::Cancel);
            }
            ++state;
        }
    }
    // A `ScreenLock` (#548): the release word of a hold that has lasted.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        for (const mdux::medui::LockView& view : lockStateViews(screen, node)) {
            if (view.phase != mdux::medui::LockPhase::Ready) {
                continue;
            }
            if (const auto word = mv::choiceWord(node, 2); word.has_value()) {
                result.lockViews.push_back(view);
                result.targets.push_back({.node  = *word,
                                          .owner = node.id,
                                          .id    = std::format("{}/2", node.id),
                                          .value = 0,
                                          .frame = result.views.size() + result.tableViews.size() + result.noticeViews.size() + result.confirmViews.size()
                                                   + result.quantityViews.size() + result.limitViews.size() + result.lockViews.size()});
            }
        }
    }
    // A `RegionSelector` (#549): each region selected in turn, and its name read under the picture.
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        const auto* selector = std::get_if<mdux::medui::RegionSelectorSpec>(&node.payload);
        if (selector == nullptr) {
            continue;
        }
        for (std::size_t region = 0; region < selector->regions.size(); ++region) {
            if (const auto word = mv::choiceWord(node, region); word.has_value()) {
                result.regionViews.push_back({.nodeId = node.id, .value = static_cast<std::uint32_t>(region)});
                result.targets.push_back({.node  = *word,
                                          .owner = node.id,
                                          .id    = std::format("{}/{}", node.id, region),
                                          .value = 0,
                                          .frame = result.views.size() + result.tableViews.size() + result.noticeViews.size() + result.confirmViews.size()
                                                   + result.quantityViews.size() + result.limitViews.size() + result.lockViews.size()
                                                   + result.regionViews.size()});
            }
        }
    }
    return result;
}

/// A `Checklist`'s items all unticked, or all ticked (#535).
[[nodiscard]] std::span<const std::optional<bool>> checklistItems(const mdux::medui::ChoiceSpec& spec, bool ticked) {
    static constexpr std::array<std::optional<bool>, mdux::medui::maxChoiceOptions> none{false, false, false, false, false, false, false, false};
    static constexpr std::array<std::optional<bool>, mdux::medui::maxChoiceOptions> all{true, true, true, true, true, true, true, true};
    return std::span{ticked ? all : none}.first(std::min(spec.keys.size(), mdux::medui::maxChoiceOptions));
}

std::vector<mdux::medui::ChoiceSlot> choiceSlots(const mdux::medui::ScreenPackage& screen, std::uint32_t value) {
    std::vector<mdux::medui::ChoiceSlot> slots;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (const auto* choice = std::get_if<mdux::medui::ChoiceSpec>(&node.payload); choice != nullptr) {
            if (choice->kind == mdux::medui::ChoiceKind::Checklist) {
                slots.push_back({.nodeId = node.id, .checked = checklistItems(*choice, value != 0)});
                continue;
            }
            slots.push_back({.nodeId = node.id, .value = choice->kind == mdux::medui::ChoiceKind::Switch ? value : 0U});
        }
        // The first region of a `RegionSelector` selected (#549); the others have frames of their own.
        if (std::holds_alternative<mdux::medui::RegionSelectorSpec>(node.payload)) {
            slots.push_back({.nodeId = node.id, .value = 0U});
        }
    }
    return slots;
}

namespace {

/// Whether a locale's font and text package must be bound to render the screen: it has words, or a
/// range control, whose value and unit are written with the font.
[[nodiscard]] bool needsFont(const mdux::medui::ScreenPackage& screen, const TextTargets& words) {
    return !words.targets.empty() || std::ranges::any_of(screen.nodes, [](const mdux::medui::CompiledNode& node) {
               const auto* scale = std::get_if<mdux::medui::ScaleSpec>(&node.payload);
               const auto* clock = std::get_if<mdux::medui::ClockSpec>(&node.payload);
               if (std::holds_alternative<mdux::medui::PatientBannerSpec>(node.payload) || std::holds_alternative<mdux::medui::DurationSpec>(node.payload) || std::holds_alternative<mdux::medui::SweepSpec>(node.payload) || std::holds_alternative<mdux::medui::ParameterTileSpec>(node.payload) || std::holds_alternative<mdux::medui::AlarmSpec>(node.payload) || std::holds_alternative<mdux::medui::MessageSpec>(node.payload) || std::holds_alternative<mdux::medui::DateTimeSpec>(node.payload)
                   || (clock != nullptr && mdux::medui::localeResolved(clock->format))) {
                   return true;
               }
               return std::holds_alternative<mdux::medui::ChartSpec>(node.payload) || std::holds_alternative<mdux::medui::RangeSpec>(node.payload)
                      || std::holds_alternative<mdux::medui::TableSpec>(node.payload) || (scale != nullptr && scale->labels == mdux::medui::ScaleLabels::Major);
           });
}

}  // namespace

PlanResult enumerate(const mdux::medui::ScreenPackage& screen, std::span<const mv::GoldenEntry> goldens) {
    PlanResult                    result;
    std::vector<std::string_view> scopes;
    const TextTargets             words   = textTargets(screen);
    const bool                    hasText = needsFont(screen, words);
    if (hasText) {
        for (const auto& approval : screen.approvedTextPackages)
            scopes.push_back(approval.locale);
        if (scopes.empty()) {
            report(result.diagnostics, {}, "VUI004", "the screen has text obligations but approves no locale");
            return result;
        }
    } else {
        scopes.push_back(mv::localeFreeScopeName);
    }
    for (std::string_view scope : scopes) {
        for (const mv::GoldenEntry& golden : goldens) {
            for (mv::CvCheck check : golden.cvChecks) {
                result.obligations.push_back({.kind   = ObligationKind::Golden,
                                              .nodeId = std::string{golden.nodeId},
                                              .scope  = std::string{scope},
                                              .check  = std::string{mv::spell(check)}});
            }
        }
        for (const TextTarget& word : words.targets) {
            for (mv::TextCheck check : {mv::TextCheck::InkContainment, mv::TextCheck::LocalizedTextPresence}) {
                result.obligations.push_back(
                    {.kind = ObligationKind::Text, .nodeId = word.id, .scope = std::string{scope}, .check = std::string{mv::spell(check)}});
            }
        }
    }
    if (result.obligations.empty()) {
        report(result.diagnostics, {}, "VUI004", "the screen produces zero verification obligations");
    }
    return result;
}

/// A ratio as `N.NN`, truncated rather than rounded so a text just under the minimum never prints
/// as the minimum. Integer text on purpose: a float presentation type is not byte-stable across
/// standard libraries (ADR-007), and this string reaches a diagnostic a CI log is compared on.
std::string hundredths(double ratio) {
    const auto scaled = static_cast<std::int64_t>(ratio * 100.0);
    return std::format("{}.{:02}", scaled / 100, scaled % 100);
}

std::uint32_t contrastMinimumOf(const RunResult& result, std::string_view nodeId) noexcept {
    const bool critical = std::ranges::find(result.safetyCriticalNodes, nodeId) != result.safetyCriticalNodes.end();
    return critical ? result.safetyCriticalCentiRatio : result.textCentiRatio;
}

std::optional<MeasuredContrast> measureTextContrast(const mv::FramebufferView& frame, const mv::TextExpectation& expectation) {
    const mdux::medui::NodeRect node = expectation.node().bounds;
    if (!frame.contains(node)) {
        return std::nullopt;
    }
    const auto          width = static_cast<std::size_t>(node.width);
    std::vector<std::uint8_t> coverage(width * static_cast<std::size_t>(node.height), 0);
    std::vector<bool>         inGlyph(coverage.size(), false);
    std::uint8_t              highest = 0;
    for (std::size_t index = 0; index < expectation.glyphCount(); ++index) {
        const auto placed = expectation.glyph(index);
        if (!placed.has_value()) {
            continue;
        }
        for (mdux::core::Px dy = 0; dy < placed->rect.height; ++dy) {
            for (mdux::core::Px dx = 0; dx < placed->rect.width; ++dx) {
                const mdux::core::Px x = placed->rect.x + dx - node.x;
                const mdux::core::Px y = placed->rect.y + dy - node.y;
                if (x < 0 || y < 0 || x >= node.width || y >= node.height) {
                    continue;
                }
                const std::size_t  at    = static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x);
                const std::uint8_t value = expectation.coverage(*placed, dx, dy);
                inGlyph[at]              = true;
                coverage[at]             = std::max(coverage[at], value);
                highest                  = std::max(highest, value);
            }
        }
    }
    if (highest == 0) {
        return std::nullopt;
    }

    const auto pixel = [&](std::size_t at) {
        return frame.pixelAt(node.x + static_cast<mdux::core::Px>(at % width), node.y + static_cast<mdux::core::Px>(at / width));
    };
    const auto key = [](mdux::core::ColorRgba8 c) {
        return (static_cast<std::uint32_t>(c.r) << 24U) | (static_cast<std::uint32_t>(c.g) << 16U) | (static_cast<std::uint32_t>(c.b) << 8U) | c.a;
    };
    const auto commonest = [&](bool outsideOnly) -> std::optional<mdux::core::ColorRgba8> {
        std::map<std::uint32_t, std::pair<std::size_t, mdux::core::ColorRgba8>> counts;
        for (std::size_t at = 0; at < coverage.size(); ++at) {
            if (outsideOnly && inGlyph[at]) {
                continue;
            }
            if (const auto colour = pixel(at); colour.has_value()) {
                auto& entry  = counts[key(*colour)];
                entry.first += 1;
                entry.second = *colour;
            }
        }
        std::optional<mdux::core::ColorRgba8> best;
        std::size_t                           most = 0;
        for (const auto& [unused, entry] : counts) {
            if (entry.first > most) {
                most = entry.first;
                best = entry.second;
            }
        }
        return best;
    };
    std::optional<mdux::core::ColorRgba8> ground = commonest(true);
    if (!ground.has_value()) {
        ground = commonest(false);
    }
    if (!ground.has_value()) {
        return std::nullopt;
    }

    std::optional<MeasuredContrast> measured;
    for (std::size_t at = 0; at < coverage.size(); ++at) {
        if (coverage[at] == 0 || 2U * coverage[at] < static_cast<unsigned>(highest)) {
            continue;
        }
        const auto colour = pixel(at);
        if (!colour.has_value()) {
            continue;
        }
        const double ratio = mdux::medui::inkContrast(*colour, *ground);
        if (!measured.has_value() || ratio > measured->ratio) {
            measured = MeasuredContrast{.ratio = ratio, .ink = *colour, .ground = *ground};
        }
    }
    return measured;
}

std::optional<std::string> scanMark(const mv::FramebufferView& frame, const mdux::medui::NodeRect& node, const mdux::medui::MarkSpec& mark) {
    namespace mk = mdux::tools::mark;
    if (!frame.contains(node) || node.width <= 0 || node.height <= 0) {
        return "the node does not lie inside the frame";
    }
    mk::Picture picture{.width = node.width, .height = node.height, .dark = {}};
    picture.dark.reserve(static_cast<std::size_t>(node.width) * static_cast<std::size_t>(node.height));
    for (mdux::core::Px y = 0; y < node.height; ++y) {
        for (mdux::core::Px x = 0; x < node.width; ++x) {
            const auto colour = frame.pixelAt(node.x + x, node.y + y);
            // One step of UNORM rounding, and no more.
            const auto is = [&](int level) {
                return colour.has_value() && std::abs(colour->r - level) <= 1 && std::abs(colour->g - level) <= 1 && std::abs(colour->b - level) <= 1;
            };
            if (!is(0) && !is(255)) {
                return std::format("the pixel at {}, {} of the node is neither the mark's ink nor its paper", x, y);
            }
            picture.dark.push_back(is(0) ? 1 : 0);
        }
    }
    if (mark.kind == mdux::medui::MarkKind::QrCode) {
        const auto read = mk::decodeQr(picture);
        if (!read.has_value()) {
            return read.error();
        }
        if (read->text != mark.payload) {
            return std::format("it reads '{}', not the payload '{}'", read->text, mark.payload);
        }
        // The two enumerations list L, M, Q, H in that order; the schema's leads with Unspecified.
        if (static_cast<std::uint8_t>(read->correction) + 1U != static_cast<std::uint8_t>(mark.correction)) {
            return "its error correction level is not the authored one";
        }
        return std::nullopt;
    }
    // The bars take the node's whole height: a clipped barcode may still read here and not on a panel.
    for (const int row : {0, picture.height - 1}) {
        bool barred = false;
        for (int x = 0; x < picture.width && !barred; ++x) {
            barred = picture.at(x, row);
        }
        if (!barred) {
            return "the bars do not reach the top and bottom of the node";
        }
    }
    const auto read = mk::decodeBarcode(picture);
    if (!read.has_value()) {
        return read.error();
    }
    const bool gs1 = mark.symbology == mdux::medui::Symbology::GS1_128;
    if (read->gs1 != gs1) {
        return "its symbology is not the authored one";
    }
    std::string expected{mark.payload};
    if (gs1) {
        const auto data = mk::gs1Data(mark.payload);
        if (!data.has_value()) {
            return data.error();
        }
        expected = *data;
    }
    if (read->text != expected) {
        return std::format("it does not read as the payload '{}'", mark.payload);
    }
    return std::nullopt;
}

std::optional<MeasuredContrast> measureIconContrast(const mv::FramebufferView&   frame,
                                                    const mdux::medui::NodeRect& node,
                                                    const mdux::medui::IconSpec& icon,
                                                    mdux::core::ColorRgba8       beneath,
                                                    mdux::core::ColorRgba8       tint,
                                                    bool                         mirrored) {
    if (!frame.contains(node) || icon.rects.empty()) {
        return std::nullopt;
    }
    using Counts = std::map<std::uint32_t, std::pair<std::size_t, mdux::core::ColorRgba8>>;
    // A mirrored symbol (ADR-056) covers the reflection of its baked rectangles, so one drawn the
    // baked way round fails the same test as one painted over.
    const auto covered = [&](mdux::core::Px at, mdux::core::Px y) {
        const mdux::core::Px x = mirrored ? node.width - 1 - at : at;
        return std::ranges::any_of(icon.rects, [&](const mdux::medui::IconRect& rect) {
            return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
        });
    };
    const auto pixel = [&](mdux::core::Px x, mdux::core::Px y) { return frame.pixelAt(node.x + x, node.y + y); };

    Counts ground;
    for (mdux::core::Px y = 0; y < node.height; ++y) {
        for (mdux::core::Px x = 0; x < node.width; ++x) {
            if (const auto colour = pixel(x, y); colour.has_value() && !covered(x, y)) {
                const std::uint32_t key = (static_cast<std::uint32_t>(colour->r) << 24U) | (static_cast<std::uint32_t>(colour->g) << 16U)
                                          | (static_cast<std::uint32_t>(colour->b) << 8U) | colour->a;
                auto& entry  = ground[key];
                entry.first += 1;
                entry.second = *colour;
            }
        }
    }
    mdux::core::ColorRgba8 common = beneath;
    std::size_t            most   = 0;
    for (const auto& [unused, entry] : ground) {
        if (entry.first > most) {
            most   = entry.first;
            common = entry.second;
        }
    }

    // The least visible pixel decides. A symbol is solid rectangles with no anti-aliasing, so every
    // covered pixel is meant to be the tint: one that does not stand out - painted over, or the same
    // colour as the ground beside it - is a missing part of the symbol, however large the rest is.
    std::optional<MeasuredContrast> measured;
    bool                            repainted = false;
    // One step of UNORM rounding, and no more: an opaque rectangle writes its colour.
    const auto near = [](std::uint8_t a, std::uint8_t b) { return a > b ? a - b <= 1 : b - a <= 1; };
    const auto consider = [&](mdux::core::ColorRgba8 ink, mdux::core::ColorRgba8 under) {
        const double ratio = mdux::medui::inkContrast(ink, under);
        if (!measured.has_value() || ratio < measured->ratio) {
            measured = MeasuredContrast{.ratio = ratio, .ink = ink, .ground = under};
        }
    };
    constexpr std::array<std::pair<int, int>, 4> neighbours{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
    for (mdux::core::Px y = 0; y < node.height; ++y) {
        for (mdux::core::Px x = 0; x < node.width; ++x) {
            const auto ink = pixel(x, y);
            if (!ink.has_value() || !covered(x, y)) {
                continue;
            }
            repainted = repainted || !near(ink->r, tint.r) || !near(ink->g, tint.g) || !near(ink->b, tint.b);
            consider(*ink, common);
            for (const auto& [dx, dy] : neighbours) {
                const mdux::core::Px nx = x + dx;
                const mdux::core::Px ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= node.width || ny >= node.height || covered(nx, ny)) {
                    continue;
                }
                if (const auto beside = pixel(nx, ny); beside.has_value()) {
                    consider(*ink, *beside);
                }
            }
        }
    }
    if (measured.has_value()) {
        measured->repainted = repainted;
    }
    return measured;
}

std::optional<mdux::medui::RangeSlot> rangeSlot(const mdux::medui::CompiledNode& node, std::uint32_t position) {
    const auto* range = std::get_if<mdux::medui::RangeSpec>(&node.payload);
    if (range == nullptr || position >= rangePositions) {
        return std::nullopt;
    }
    const std::int64_t middle = range->minimum + range->step * (mdux::medui::rangeIntervals(*range) / 2);
    // Minimum, middle and maximum; a `RangeSlider` takes adjacent pairs of them, so each of its thumbs
    // is shown at each.
    const std::array<std::int64_t, rangePositions> points{range->minimum, middle, range->maximum};
    if (range->kind != mdux::medui::RangeKind::RangeSlider) {
        return mdux::medui::RangeSlot{.nodeId = node.id, .value = points[position]};
    }
    return mdux::medui::RangeSlot{.nodeId = node.id, .value = points[position], .upper = points[std::min<std::size_t>(position + 1, rangePositions - 1)]};
}

std::vector<mdux::medui::RangeSlot> rangeSlots(const mdux::medui::ScreenPackage& screen) {
    std::vector<mdux::medui::RangeSlot> slots;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (const auto slot = rangeSlot(node, 1); slot.has_value()) {
            slots.push_back(*slot);
        }
    }
    return slots;
}

std::optional<mdux::medui::ScalarSlot> scalarSlot(const mdux::medui::CompiledNode& node, std::uint32_t position) {
    const auto* scalar = std::get_if<mdux::medui::ScalarSpec>(&node.payload);
    if (scalar == nullptr || position >= rangePositions) {
        return std::nullopt;
    }
    const std::array<std::int64_t, rangePositions> points{scalar->minimum, scalar->minimum + (scalar->maximum - scalar->minimum) / 2, scalar->maximum};
    return mdux::medui::ScalarSlot{.nodeId = node.id, .value = points[position]};
}

std::vector<mdux::medui::ScalarSlot> scalarSlots(const mdux::medui::ScreenPackage& screen, std::uint32_t position) {
    std::vector<mdux::medui::ScalarSlot> slots;
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        if (const auto slot = scalarSlot(node, position); slot.has_value()) {
            slots.push_back(*slot);
        }
    }
    return slots;
}

std::optional<std::string> indicatorMismatch(const mv::FramebufferView&       frame,
                                             const mdux::medui::CompiledNode& node,
                                             std::optional<std::int64_t>      value,
                                             const mdux::medui::ThemeBinding& theme) {
    namespace mm = mdux::medui;
    const auto* scalar = std::get_if<mm::ScalarSpec>(&node.payload);
    const auto* scale  = std::get_if<mm::ScaleSpec>(&node.payload);
    if (scalar == nullptr && scale == nullptr) {
        return std::nullopt;
    }
    const auto tint = [&theme](std::string_view token) -> std::optional<mdux::core::ColorRgba8> {
        const auto resolved = theme.resolve(token);
        return resolved.has_value() ? std::optional{mm::quantise(*resolved)} : std::nullopt;
    };
    const auto colour = tint(scalar != nullptr ? scalar->colorToken : scale->colorToken);
    if (!colour.has_value()) {
        return "names a colour the theme does not resolve";
    }
    // Whether every pixel of `area` outside `except` is (or, with `wanted` false, is not) `expected`.
    const auto holds = [&frame](mm::NodeRect area, mdux::core::ColorRgba8 expected, bool wanted, mm::NodeRect except = {}) {
        for (std::int32_t y = area.y; y < area.y + area.height; ++y) {
            for (std::int32_t x = area.x; x < area.x + area.width; ++x) {
                if (x >= except.x && x < except.x + except.width && y >= except.y && y < except.y + except.height) {
                    continue;
                }
                if ((frame.pixelAt(x, y) == std::optional{expected}) != wanted) {
                    return false;
                }
            }
        }
        return true;
    };
    const auto at = [&frame](const mm::ScalarCircle& circle, std::int32_t radius, std::int64_t angle) {
        const auto [x, y] = mm::polarPoint(circle.x, circle.y, radius, angle);
        return frame.pixelAt(x, y);
    };
    const mm::ScalarCircle circle = mm::scalarCircle(node.bounds);
    const bool             arc    = scalar != nullptr ? scalar->kind == mm::ScalarKind::ArcGauge : scale->shape == mm::ScaleShape::Radial;
    const auto             angle  = [&](std::int64_t quantity) {
        return scalar != nullptr ? mm::sweepAngleAt(scalar->minimum, scalar->maximum, scalar->startAngle, scalar->sweepAngle, quantity)
                                 : mm::sweepAngleAt(scale->minimum, scale->maximum, scale->startAngle, scale->sweepAngle, quantity);
    };
    const auto zones = scalar != nullptr ? scalar->zones : scale->zones;
    for (std::size_t index = 0; index < zones.size(); ++index) {
        const mm::ScaleZone& zone  = zones[index];
        const auto           shade = tint(zone.colorToken);
        bool                 shown = shade.has_value();
        if (shown && arc) {
            const std::int32_t radius = circle.radius - (scalar != nullptr ? mm::scalarBand : mm::scalarBand / 2);
            shown                     = at(circle, radius, (angle(zone.low) + angle(zone.high)) / 2) == shade;
        } else if (shown) {
            const bool   upward = (scalar != nullptr ? scalar->orientation : scale->orientation) == mm::Orientation::Vertical;
            mm::NodeRect band{};
            if (scalar != nullptr) {
                band = mm::scalarZoneRect(*scalar, node.bounds, index);
            } else {
                const std::int32_t low  = mm::scalePosition(*scale, node.bounds, zone.low);
                const std::int32_t high = mm::scalePosition(*scale, node.bounds, zone.high);
                band = upward ? mm::NodeRect{.x = node.bounds.x + mm::scalarFrame, .y = high, .width = mm::scalarBand, .height = low - high + 1}
                              : mm::NodeRect{.x = low, .y = node.bounds.y + mm::scalarFrame, .width = high - low + 1, .height = mm::scalarBand};
            }
            // Between the strokes at the two limits.
            if (upward) {
                band.y      += 1;
                band.height -= 2;
            } else {
                band.x     += 1;
                band.width -= 2;
            }
            shown = holds(band, *shade, true);
        }
        if (!shown) {
            return std::format("zone band {} is not in the frame in its colour", index);
        }
    }
    if (scalar == nullptr || !value.has_value()) {
        return std::nullopt;
    }
    if (!arc) {
        const mm::NodeRect fill   = mm::scalarFill(*scalar, node.bounds, *value);
        const mm::NodeRect marker = mm::scalarMarkerRect(*scalar, node.bounds, *value);
        if (!holds(fill, *colour, true) || !holds(marker, *colour, true)) {
            return std::format("the fill or marker at {} is not in the frame", *value);
        }
        // Beyond the value the track is empty, apart from the marker standing on it.
        mm::NodeRect       beyond = mm::scalarTrack(*scalar, node.bounds);
        const std::int32_t length = mm::scalarLength(*scalar, node.bounds);
        beyond = mm::scalarSpan(*scalar, beyond, mm::scalarOffset(scalar->minimum, scalar->maximum, length, *value), length);
        if (!holds(beyond, *colour, false, marker)) {
            return std::format("the track is filled beyond {}", *value);
        }
        return std::nullopt;
    }
    const std::int32_t outer  = circle.radius - 3 - mm::scalarBand;
    const std::int32_t middle = outer - circle.radius / 8;
    if (at(circle, middle, angle(*value)) != colour) {
        return std::format("the marker at {} is not in the frame", *value);
    }
    if (*value > scalar->minimum && at(circle, middle, (angle(scalar->minimum) + angle(*value)) / 2) != colour) {
        return std::format("the fill up to {} is not in the frame", *value);
    }
    // A full turn ends where it started, so only a sample well clear of the marker says anything.
    if (angle(scalar->maximum) - angle(*value) >= 20'000 && at(circle, middle, (angle(*value) + angle(scalar->maximum)) / 2) == colour) {
        return std::format("the arc is filled beyond {}", *value);
    }
    return std::nullopt;
}

ChartData chartData(const mdux::medui::ScreenPackage& screen) {
    namespace mm = mdux::medui;
    ChartData data;
    for (const mm::CompiledNode& node : screen.nodes) {
        const auto* chart = std::get_if<mm::ChartSpec>(&node.payload);
        // A `TrendChart` is bound by `trendData()`.
        if (chart == nullptr || chart->kind == mm::ChartKind::TrendChart) {
            continue;
        }
        const auto scaled = [](std::int64_t value, std::uint8_t digits) {
            double result = static_cast<double>(value);
            for (std::uint8_t digit = 0; digit < digits; ++digit) {
                result /= 10.0;
            }
            return result;
        };
        const double low  = scaled(chart->yMinimum, chart->yFractionDigits);
        const double high = scaled(chart->yMaximum, chart->yFractionDigits);
        for (std::size_t series = 0; series < chart->series; ++series) {
            std::vector<mm::ChartPoint> points;
            if (chart->kind == mm::ChartKind::BarChart) {
                for (std::size_t category = 0; category < chart->categoryKeys.size(); ++category) {
                    const double share = static_cast<double>((category + series) % 3 + 1) / 4.0;
                    double       value = category == 1 && low < 0 ? low * share : (high > 0 ? high : low) * share;
                    if (category == 0 && series == 0 && high > 0) {
                        value = high * 2;  // beyond the range: drawn at the rail
                    } else if (category == 0 && series == 1) {
                        value = 0;
                    }
                    points.push_back({.y = static_cast<float>(value), .present = !(category == 2 && series == 0)});
                }
            } else {
                const double      from  = scaled(chart->xMinimum, chart->xFractionDigits);
                const double      to    = scaled(chart->xMaximum, chart->xFractionDigits);
                const std::size_t count = std::min<std::size_t>(chart->maxPoints, 6);
                const double      level = low + (high - low) * static_cast<double>(series + 1) / static_cast<double>(chart->series + 1);
                for (std::size_t index = 0; index < count; ++index) {
                    const double x = count == 1 ? (from + to) / 2 : from + (to - from) * static_cast<double>(index) / static_cast<double>(count - 1);
                    double       y = level + (high - low) * (index % 2 == 0 ? -0.06 : 0.06);
                    if (series + 1 == chart->series && count >= 3 && index + 1 == count) {
                        y = high + (high - low);  // beyond the range: drawn at the rail
                    }
                    // A narrow axis far from zero holds fewer than six floats, and a line's x strictly increases.
                    if (!points.empty() && static_cast<float>(x) <= points.back().x) {
                        continue;
                    }
                    points.push_back({.x = static_cast<float>(x), .y = static_cast<float>(y), .present = !(series == 0 && count >= 5 && index == 2)});
                }
            }
            data.points.push_back(std::move(points));
            data.slots.push_back({.nodeId = node.id, .series = static_cast<std::uint8_t>(series), .points = data.points.back()});
        }
    }
    return data;
}

TrendData trendData(const mdux::medui::ScreenPackage& screen) {
    namespace mm = mdux::medui;
    TrendData data;
    for (const mm::CompiledNode& node : screen.nodes) {
        const auto* chart = std::get_if<mm::ChartSpec>(&node.payload);
        if (chart == nullptr || chart->kind != mm::ChartKind::TrendChart) {
            continue;
        }
        const std::int64_t span   = chart->xMaximum - chart->xMinimum;
        const std::int64_t endS   = 10 * mm::maxTrendSpanS;
        const std::int64_t startS = endS - span;
        double             scale  = 1.0;
        for (std::uint8_t digit = 0; digit < chart->yFractionDigits; ++digit) {
            scale *= 10.0;
        }
        const double      low   = static_cast<double>(chart->yMinimum) / scale;
        const double      high  = static_cast<double>(chart->yMaximum) / scale;
        const std::size_t count = std::min<std::size_t>(chart->maxPoints, 25);
        mm::TrendSlot     slot{.nodeId = node.id,
                               .window = {.endS = endS, .end = {.year = 2026, .month = 3, .day = 5, .hour = 1, .minute = 30, .second = 0}}};
        for (std::size_t series = 0; series < chart->series; ++series) {
            const double                 level = low + (high - low) * static_cast<double>(series + 1) / static_cast<double>(chart->series + 1);
            std::vector<mm::TrendSample> samples;
            for (std::size_t index = 0; index < count; ++index) {
                const std::int64_t at = count == 1 ? endS : startS + span * static_cast<std::int64_t>(index) / static_cast<std::int64_t>(count - 1);
                // Two stretches with no data, each bounded by measured samples so that each rule alone keeps one
                // open: one where nothing was written at all, and one where the samples say they are missing. A budget
                // too small to hold them keeps every sample measured, so that a marker is always compared.
                const std::size_t fifth = count / 5;
                if (fifth != 0 && index >= fifth && index < fifth + 3) {
                    continue;
                }
                const bool missing = fifth != 0 && index >= 3 * fifth && index < 3 * fifth + 3;
                double     value   = level + (high - low) * (index % 2 == 0 ? -0.05 : 0.05);
                if (series + 1 == chart->series && index + 1 == count) {
                    value = high + (high - low);  // beyond the range: drawn at the rail
                }
                samples.push_back({.atS = at, .value = static_cast<float>(value), .state = missing ? mm::TrendState::Missing : mm::TrendState::Measured});
            }
            data.samples.push_back(std::move(samples));
            slot.series[series] = data.samples.back();
        }
        if (!chart->markerKeys.empty()) {
            data.events.push_back({{.atS = startS + span / 6, .marker = 0},
                                   {.atS = startS + span * 3 / 4, .marker = static_cast<std::uint8_t>(chart->markerKeys.size() > 1 ? 1 : 0)}});
            slot.events = data.events.back();
        }
        data.slots.push_back(slot);
    }
    return data;
}

std::optional<std::string> trendMismatch(const mv::FramebufferView&       empty,
                                         const mv::FramebufferView&       frame,
                                         const mdux::medui::CompiledNode& node,
                                         const TrendData&                 data,
                                         const mdux::medui::ThemeBinding& theme) {
    namespace mm      = mdux::medui;
    const auto* chart = std::get_if<mm::ChartSpec>(&node.payload);
    if (chart == nullptr || chart->kind != mm::ChartKind::TrendChart) {
        return std::nullopt;
    }
    const auto slot = std::ranges::find(data.slots, node.id, &mm::TrendSlot::nodeId);
    if (slot == data.slots.end()) {
        return "has no data to be verified with";
    }
    const auto tint = [&theme](std::string_view token) -> std::optional<mdux::core::ColorRgba8> {
        const auto resolved = theme.resolve(token);
        return resolved.has_value() ? std::optional{mm::quantise(*resolved)} : std::nullopt;
    };
    const auto axis = tint(chart->axisColorToken);
    if (!axis.has_value()) {
        return "names a colour the theme does not resolve";
    }
    const mm::NodeRect plot   = chart->plot;
    const std::int64_t startS = slot->window.endS - (chart->xMaximum - chart->xMinimum);
    const auto         column = [&](std::int64_t atS) {
        return mm::trendColumn(*chart, atS - startS);
    };
    const auto shapeIn = [&frame](const mm::ChartShape& shape, mdux::core::ColorRgba8 colour) {
        return std::ranges::all_of(shape.parts | std::views::take(shape.count), [&](const mm::NodeRect& part) {
            for (std::int32_t y = part.y; y < part.y + part.height; ++y) {
                for (std::int32_t x = part.x; x < part.x + part.width; ++x) {
                    if (frame.pixelAt(x, y) != colour) {
                        return false;
                    }
                }
            }
            return true;
        });
    };
    // Columns holding an event line, and each stretch between two markers that nothing joins.
    std::vector<std::int32_t> eventColumns;
    for (std::size_t index = 0; index < slot->events.size(); ++index) {
        const std::int32_t at = column(slot->events[index].atS);
        eventColumns.push_back(at);
        const std::int32_t top = mm::trendSymbolTop(*chart, index);
        if (!shapeIn(mm::trendSymbol(index, at, top), *axis)) {
            return std::format("the symbol of event {} is not above the plot at its time", index);
        }
        if (frame.pixelAt(at, top + mm::trendSymbolSize) != *axis) {
            return std::format("the line of event {} is not at its time", index);
        }
        const mm::NodeRect row = mm::trendEventLabel(*chart, node.bounds, index);
        if (!shapeIn(mm::trendSymbol(index, node.bounds.x + mm::trendEventText / 2, row.y + (row.height - mm::trendSymbolSize) / 2), *axis)) {
            return std::format("the symbol of event {} is not in its row", index);
        }
        for (const mm::NodeRect& words : {row, mm::trendEventTime(*chart, node.bounds, index)}) {
            bool inked = false;
            for (std::int32_t y = words.y; y < words.y + words.height; ++y) {
                for (std::int32_t x = words.x; x < words.x + words.width; ++x) {
                    inked = inked || frame.pixelAt(x, y) != empty.pixelAt(x, y);
                }
            }
            if (!inked) {
                return std::format("the label or the time of event {} is not written", index);
            }
        }
    }
    for (std::size_t series = 0; series < chart->series; ++series) {
        const auto colour = tint(chart->colorTokens[series]);
        if (!colour.has_value()) {
            return "names a colour the theme does not resolve";
        }
        const std::span<const mm::TrendSample> samples = slot->series[series];
        for (std::size_t index = 0; index < samples.size(); ++index) {
            const mm::TrendSample& sample = samples[index];
            if (sample.state != mm::TrendState::Measured) {
                continue;
            }
            const std::int32_t x = column(sample.atS);
            const std::int32_t y = mm::chartRow(*chart, static_cast<double>(sample.value));
            if (!shapeIn(mm::chartMarker(series, x, y), *colour)) {
                return std::format("the marker of sample {}, series {}, is not at its time and value", index, series);
            }
            if (index == 0 || samples[index - 1].state != mm::TrendState::Measured
                || std::cmp_greater(sample.atS - samples[index - 1].atS, chart->maxIntervalS)) {
                continue;
            }
            const std::int32_t fromX = column(samples[index - 1].atS);
            const std::int32_t fromY = mm::chartRow(*chart, static_cast<double>(samples[index - 1].value));
            if (std::max(std::abs(x - fromX), std::abs(y - fromY)) > mm::chartMarkerSize + 2) {
                bool joined = false;
                for (std::int32_t dy = -1; dy <= 1; ++dy) {
                    for (std::int32_t dx = -1; dx <= 1; ++dx) {
                        joined = joined || frame.pixelAt((fromX + x) / 2 + dx, (fromY + y) / 2 + dy) == *colour;
                    }
                }
                if (!joined) {
                    return std::format("the segment to sample {} of series {} is not in the frame", index, series);
                }
            }
        }
    }
    // Where no series has data the plot is as it is with none: the gap holds no line, marker or filled value.
    const std::int32_t reach = mm::chartMarkerSize / 2 + 1;
    for (std::int32_t x = plot.x; x < plot.x + plot.width; ++x) {
        if (std::ranges::any_of(eventColumns, [x](std::int32_t at) { return at == x; })) {
            continue;
        }
        const bool covered = std::ranges::any_of(slot->series, [&](std::span<const mm::TrendSample> samples) {
            for (std::size_t index = 0; index < samples.size(); ++index) {
                if (samples[index].state != mm::TrendState::Measured) {
                    continue;
                }
                const std::int32_t at = column(samples[index].atS);
                if (std::abs(x - at) <= reach) {
                    return true;
                }
                if (index > 0 && samples[index - 1].state == mm::TrendState::Measured
                    && std::cmp_less_equal(samples[index].atS - samples[index - 1].atS, chart->maxIntervalS)
                    && x >= column(samples[index - 1].atS) && x <= at) {
                    return true;
                }
            }
            return false;
        });
        for (std::int32_t y = plot.y; !covered && y < plot.y + plot.height; ++y) {
            if (frame.pixelAt(x, y) != empty.pixelAt(x, y)) {
                return std::format("something is drawn where there is no data, at {},{}", x, y);
            }
        }
    }
    for (const mm::ChartTick& tick : chart->xTicks) {
        std::int32_t first = tick.label.x + tick.label.width;
        std::int32_t last  = tick.label.x - 1;
        for (std::int32_t y = tick.label.y; y < tick.label.y + tick.label.height; ++y) {
            for (std::int32_t x = tick.label.x; x < tick.label.x + tick.label.width; ++x) {
                if (frame.pixelAt(x, y) != empty.pixelAt(x, y)) {
                    first = std::min(first, x);
                    last  = std::max(last, x);
                }
            }
        }
        if (last < first) {
            return std::format("the time at the tick of column {} is not written", tick.position);
        }
        if (std::abs((first + last + 1) / 2 - tick.position) > 4) {
            return std::format("the time at the tick of column {} is not centred on it", tick.position);
        }
    }
    const mm::NodeRect date  = mm::trendDateBox(*chart, node.bounds, true);
    bool               dated = false;
    for (std::int32_t y = date.y; y < date.y + date.height; ++y) {
        for (std::int32_t x = date.x; x < date.x + date.width; ++x) {
            dated = dated || frame.pixelAt(x, y) != empty.pixelAt(x, y);
        }
    }
    if (!dated) {
        return "the date at the right edge of the time axis is not written";
    }
    return std::nullopt;
}

std::optional<std::string> chartMismatch(const mv::FramebufferView&       under,
                                         const mv::FramebufferView&       empty,
                                         const mv::FramebufferView&       frame,
                                         const mdux::medui::CompiledNode& node,
                                         const ChartData&                 data,
                                         const mdux::medui::ThemeBinding& theme) {
    namespace mm      = mdux::medui;
    const auto* chart = std::get_if<mm::ChartSpec>(&node.payload);
    if (chart == nullptr) {
        return std::nullopt;
    }
    const auto tint = [&theme](std::string_view token) -> std::optional<mdux::core::ColorRgba8> {
        const auto resolved = theme.resolve(token);
        return resolved.has_value() ? std::optional{mm::quantise(*resolved)} : std::nullopt;
    };
    const auto axis = tint(chart->axisColorToken);
    if (!axis.has_value()) {
        return "names a colour the theme does not resolve";
    }
    const mm::NodeRect plot = chart->plot;

    // The empty plot: a pixel differs from what lies beneath exactly where a declared gridline is.
    const auto onGrid = [chart, &plot](std::int32_t x, std::int32_t y) {
        if (chart->grid == mm::ChartGrid::None) {
            return false;
        }
        const bool minor = chart->grid == mm::ChartGrid::MajorMinor;
        const auto dash  = [](std::int32_t along) {
            return along % (2 * mm::chartDash) < mm::chartDash;
        };
        for (std::size_t index = 0; index < chart->yTicks.size(); ++index) {
            const std::int32_t at = chart->yTicks[index].position;
            if (y == at || (minor && index + 1 < chart->yTicks.size() && y == (at + chart->yTicks[index + 1].position) / 2 && dash(x - plot.x))) {
                return true;
            }
        }
        for (std::size_t index = 0; index < chart->xTicks.size(); ++index) {
            const std::int32_t at = chart->xTicks[index].position;
            if (x == at || (minor && index + 1 < chart->xTicks.size() && x == (at + chart->xTicks[index + 1].position) / 2 && dash(y - plot.y))) {
                return true;
            }
        }
        return false;
    };
    for (std::int32_t y = plot.y; y < plot.y + plot.height; ++y) {
        for (std::int32_t x = plot.x; x < plot.x + plot.width; ++x) {
            if ((empty.pixelAt(x, y) != under.pixelAt(x, y)) != onGrid(x, y)) {
                return std::format("the gridlines are not where the screen puts them, at {},{}", x, y);
            }
        }
    }
    for (std::int32_t y = plot.y; y <= plot.y + plot.height; ++y) {
        if (empty.pixelAt(plot.x - 1, y) != axis) {
            return "the y axis is not at the left of the plot";
        }
    }
    for (std::int32_t x = plot.x; x < plot.x + plot.width; ++x) {
        if (empty.pixelAt(x, plot.y + plot.height) != axis) {
            return "the x axis is not under the plot";
        }
    }

    for (const mm::ChartSlot& slot : data.slots) {
        if (slot.nodeId != node.id || slot.series >= chart->colorTokens.size()) {
            continue;
        }
        const auto colour = tint(chart->colorTokens[slot.series]);
        if (!colour.has_value()) {
            return "names a colour the theme does not resolve";
        }
        for (std::size_t index = 0; index < slot.points.size(); ++index) {
            const mm::ChartPoint& point = slot.points[index];
            if (chart->kind == mm::ChartKind::BarChart) {
                const mm::NodeRect bar = mm::chartBar(*chart, index, slot.series, point.present ? static_cast<double>(point.y) : 0.0);
                if (!point.present) {
                    // A gap is not a zero: the column is as the empty chart has it.
                    for (std::int32_t x = bar.x; x < bar.x + bar.width; ++x) {
                        if (frame.pixelAt(x, bar.y) != empty.pixelAt(x, bar.y)) {
                            return std::format("something is drawn where category {} of series {} has no value", index, slot.series);
                        }
                    }
                    continue;
                }
                const mm::ChartShape shape = mm::chartBarShape(slot.series, bar);
                for (std::int32_t y = bar.y; y < bar.y + bar.height; ++y) {
                    for (std::int32_t x = bar.x; x < bar.x + bar.width; ++x) {
                        const bool inked = std::ranges::any_of(shape.parts | std::views::take(shape.count), [x, y](const mm::NodeRect& part) {
                            return x >= part.x && x < part.x + part.width && y >= part.y && y < part.y + part.height;
                        });
                        if (inked ? frame.pixelAt(x, y) != colour : frame.pixelAt(x, y) != empty.pixelAt(x, y)) {
                            return std::format("the bar of category {}, series {}, is not as declared at {},{}", index, slot.series, x, y);
                        }
                    }
                }
                continue;
            }
            if (!point.present) {
                // No line crosses a gap: halfway between its neighbours the frame is as the empty chart.
                if (chart->kind == mm::ChartKind::LineChart && index > 0 && index + 1 < slot.points.size() && slot.points[index - 1].present
                    && slot.points[index + 1].present) {
                    const std::int32_t x = (mm::chartColumn(*chart, static_cast<double>(slot.points[index - 1].x)) + mm::chartColumn(*chart, static_cast<double>(slot.points[index + 1].x))) / 2;
                    const std::int32_t y = (mm::chartRow(*chart, static_cast<double>(slot.points[index - 1].y)) + mm::chartRow(*chart, static_cast<double>(slot.points[index + 1].y))) / 2;
                    if (frame.pixelAt(x, y) != empty.pixelAt(x, y)) {
                        return std::format("the gap at point {} of series {} is drawn across", index, slot.series);
                    }
                }
                continue;
            }
            // A `LineChart` joins two present neighbours: halfway between them the series' colour is there,
            // within the pixel a thin slanted segment may round to. Neighbours closer than their markers
            // leave nothing between them to look at.
            if (chart->kind == mm::ChartKind::LineChart && index > 0 && slot.points[index - 1].present) {
                const std::int32_t fromX = mm::chartColumn(*chart, static_cast<double>(slot.points[index - 1].x));
                const std::int32_t fromY = mm::chartRow(*chart, static_cast<double>(slot.points[index - 1].y));
                const std::int32_t toX   = mm::chartColumn(*chart, static_cast<double>(point.x));
                const std::int32_t toY   = mm::chartRow(*chart, static_cast<double>(point.y));
                if (std::max(std::abs(toX - fromX), std::abs(toY - fromY)) > mm::chartMarkerSize + 2) {
                    bool joined = false;
                    for (std::int32_t dy = -1; dy <= 1; ++dy) {
                        for (std::int32_t dx = -1; dx <= 1; ++dx) {
                            joined = joined || frame.pixelAt((fromX + toX) / 2 + dx, (fromY + toY) / 2 + dy) == colour;
                        }
                    }
                    if (!joined) {
                        return std::format("the segment to point {} of series {} is not in the frame", index, slot.series);
                    }
                }
            }
            const mm::ChartShape shape = mm::chartMarker(slot.series, mm::chartColumn(*chart, static_cast<double>(point.x)), mm::chartRow(*chart, static_cast<double>(point.y)));
            for (const mm::NodeRect& part : shape.parts | std::views::take(shape.count)) {
                for (std::int32_t y = part.y; y < part.y + part.height; ++y) {
                    for (std::int32_t x = part.x; x < part.x + part.width; ++x) {
                        if (frame.pixelAt(x, y) != colour) {
                            return std::format("the marker of point {}, series {}, is not in the frame at {},{}", index, slot.series, x, y);
                        }
                    }
                }
            }
        }
    }
    return std::nullopt;
}

namespace {

/// The values a state case shows beneath its mark: a choice control's value or a range control's position.
struct Shown {
    std::vector<mdux::medui::ChoiceSlot>    choices;
    std::vector<mdux::medui::RangeSlot>     ranges;
    std::vector<mdux::medui::SelectionSlot> selections;
    std::vector<mdux::medui::ScalarSlot>    scalars;
    /// The tables are drawn only when bound, so every one is: this is the first page or the last.
    bool lastPage{false};
    /// One confirmed action is worked at a time (#540).
    mdux::medui::ConfirmView confirm{};
    /// One quantity is entered at a time (#541), over its sample as the value in force.
    mdux::medui::QuantityView quantity{};
    /// One limit editor is shown in a state of its own (#542), the others at rest.
    TextTargets::LimitCase limit{};
    /// The duration displays bound, each in a run state of its own (#545).
    std::vector<mdux::medui::DurationSlot> durations{};
    /// A `ScreenLock` (#548) held or dragged to a point, or open.
    mdux::medui::LockView lockView{};
    bool                  lockOpen{false};
};

/// The duration a run-state case shows: one that every format writes, in a state other than running only where the
/// component has it. A `Countdown` is expired at zero and nowhere else.
constexpr std::int64_t durationCaseMs = 65'000;

/// Every run state a duration display can be in (#545, ADR-080), as the slot that puts it there.
[[nodiscard]] std::vector<mdux::medui::DurationSlot> durationStateViews(const mdux::medui::CompiledNode& node) {
    std::vector<mdux::medui::DurationSlot> views;
    const auto*                            spec = std::get_if<mdux::medui::DurationSpec>(&node.payload);
    if (spec == nullptr) {
        return views;
    }
    const mdux::medui::DurationMeaning meaning = mdux::medui::meaningOf(spec->kind);
    for (const auto run : {mdux::medui::DurationRun::Running, mdux::medui::DurationRun::Stopped}) {
        views.push_back({.nodeId = node.id, .meaning = meaning, .run = run, .milliseconds = durationCaseMs});
    }
    if (meaning == mdux::medui::DurationMeaning::Remaining) {
        views.push_back({.nodeId = node.id, .meaning = meaning, .run = mdux::medui::DurationRun::Expired, .milliseconds = 0});
    }
    return views;
}

[[nodiscard]] Shown valuesOf(const mdux::medui::ScreenPackage& screen, std::string_view nodeId, std::optional<std::uint32_t> value) {
    Shown values;
    const mdux::medui::CompiledNode* node = screen.find(nodeId);
    if (node == nullptr || !value.has_value()) {
        return values;
    }
    if (const auto* choice = std::get_if<mdux::medui::ChoiceSpec>(&node->payload)) {
        if (choice->kind == mdux::medui::ChoiceKind::Checklist) {
            values.choices.push_back({.nodeId = node->id, .checked = checklistItems(*choice, *value != 0)});
        } else {
            values.choices.push_back({.nodeId = node->id, .value = *value});
        }
    } else if (std::holds_alternative<mdux::medui::RegionSelectorSpec>(node->payload)) {
        values.choices.push_back({.nodeId = node->id, .value = *value});
    } else if (const auto slot = rangeSlot(*node, *value); slot.has_value()) {
        values.ranges.push_back(*slot);
    } else if (const auto scalar = scalarSlot(*node, *value); scalar.has_value()) {
        values.scalars.push_back(*scalar);
    } else if (std::holds_alternative<mdux::medui::TableSpec>(node->payload)) {
        values.lastPage = *value != 0;
    } else if (const auto held = confirmStateViews(screen, *node); *value < held.size()) {
        values.confirm = held[*value];
    } else if (const auto entries = quantityStateViews(screen, *node); *value < entries.size()) {
        values.quantity = entries[*value];
    } else if (const auto limits = limitStateViews(screen, *node); *value < limits.size()) {
        values.limit = limits[*value];
    } else if (const auto runs = durationStateViews(*node); *value < runs.size()) {
        values.durations.push_back(runs[*value]);
    } else if (const auto views = selectionStateViews(*node); *value < views.size()) {
        values.selections.push_back(views[*value]);
    }
    return values;
}

}  // namespace

std::vector<StateCase> stateCases(const mdux::medui::ScreenPackage& screen) {
    std::vector<StateCase> cases;
    const auto             offer = [&](const mdux::medui::CompiledNode& node,
                           std::uint8_t                     interaction,
                           std::uint8_t                     quality,
                           std::string                      label,
                           std::optional<std::uint32_t>     status,
                           std::optional<std::uint32_t>     value,
                           std::uint8_t                     option) {
        if (option != 0) {
            label += std::format("@option:{}", option);
        }
        if (status.has_value()) {
            label += std::format("@status:{}", *status);
        }
        if (value.has_value()) {
            label += std::format("@value:{}", *value);
        }
        const std::array<mdux::medui::StateSlot, 1> slot{
            mdux::medui::StateSlot{.nodeId = node.id, .interaction = interaction, .quality = quality, .option = option}
        };
        const bool onePart = interaction == static_cast<std::uint8_t>(mdux::medui::InteractionState::Focused)
                             || interaction == static_cast<std::uint8_t>(mdux::medui::InteractionState::Pressed);
        // A selection control shows only some of its parts in a given view (#486).
        std::optional<mdux::medui::NodeRect> shownPart;
        if (const auto* selection = std::get_if<mdux::medui::SelectionSpec>(&node.payload); selection != nullptr && onePart) {
            mdux::medui::SelectionSlot view{.nodeId = node.id};
            if (const auto views = selectionStateViews(node); value.has_value() && *value < views.size()) {
                view = views[*value];
            }
            shownPart = mdux::medui::selectionPartArea(*selection, node.bounds, view, option, node.mirrored);
            if (!shownPart.has_value()) {
                return;
            }
        }
        // A quantity's two answers exist only while a value is read back (#541).
        if (std::holds_alternative<mdux::medui::QuantitySpec>(node.payload) && onePart && option != 0) {
            const auto views = quantityStateViews(screen, node);
            if (!value.has_value() || *value >= views.size() || views[*value].stage != mdux::medui::QuantityStage::ReadBack) {
                return;
            }
        }
        // A limit editor's answers exist only while a limit is edited, and its confirm only for a change (#542).
        if (std::holds_alternative<mdux::medui::LimitSpec>(node.payload) && onePart && option >= 2) {
            const auto views = limitStateViews(screen, node);
            if (!value.has_value() || *value >= views.size() || !views[*value].view.editing) {
                return;
            }
            const auto&        shownCase = views[*value];
            const std::int64_t held      = shownCase.view.side == mdux::medui::LimitSide::Low ? shownCase.slot.low : shownCase.slot.high;
            if (option == 3 && (shownCase.view.crossed || shownCase.view.proposed == held)) {
                return;
            }
        }
        // The runtime's own rule for which kind of node shows which kind of state, asked rather
        // than copied.
        if (mdux::medui::StateBinding::create(screen, slot).has_value()) {
            // A focus or press on a control with several parts is of one of them, so its mark is held to it.
            mdux::medui::NodeRect area = node.bounds;
            if (shownPart.has_value()) {
                area = *shownPart;
            } else if (mdux::medui::marksParts(node.payload) && onePart) {
                area = mdux::medui::controlPart(node, option);
            }
            cases.push_back(StateCase{.nodeId      = std::string{node.id},
                                                  .bounds      = area,
                                                  .interaction = interaction,
                                                  .quality     = quality,
                                                  .label       = std::move(label),
                                                  .status      = status,
                                                  .value       = value,
                                                  .option      = option});
        }
    };
    for (const mdux::medui::CompiledNode& node : screen.nodes) {
        // One face for every node, except a StatusIndicator, whose face is the state it shows, and a
        // choice control, which shows a different mark for every value it can be bound to, and a range
        // control, which is shown at its minimum, middle and maximum.
        std::vector<std::optional<std::uint32_t>> faces{std::nullopt};
        std::vector<std::optional<std::uint32_t>> values{std::nullopt};
        const std::size_t                         options = mdux::medui::controlParts(node.payload);
        if (std::holds_alternative<mdux::medui::RangeSpec>(node.payload) || std::holds_alternative<mdux::medui::ScalarSpec>(node.payload)) {
            for (std::uint32_t position = 0; position < rangePositions; ++position) {
                values.emplace_back(position);
            }
        }
        if (const auto* choice = std::get_if<mdux::medui::ChoiceSpec>(&node.payload); choice != nullptr) {
            for (std::uint32_t value = 0; value < mdux::medui::valueCount(*choice); ++value) {
                values.emplace_back(value);
            }
        }
        for (std::uint32_t view = 0; view < selectionStateViews(node).size(); ++view) {
            values.emplace_back(view);
        }
        // Every region of a `RegionSelector` selected (#549), and each of them focused and pressed.
        if (const auto* selector = std::get_if<mdux::medui::RegionSelectorSpec>(&node.payload); selector != nullptr) {
            for (std::uint32_t region = 0; region < selector->regions.size(); ++region) {
                values.emplace_back(region);
            }
        }
        // Every state a confirmed action can be marked over (#540).
        for (std::uint32_t view = 0; view < confirmStateViews(screen, node).size(); ++view) {
            values.emplace_back(view);
        }
        // Every state of a quantity's entry (#541).
        for (std::uint32_t view = 0; view < quantityStateViews(screen, node).size(); ++view) {
            values.emplace_back(view);
        }
        // Every run state of a duration display (#545): its marks over every data quality.
        for (std::uint32_t view = 0; view < durationStateViews(node).size(); ++view) {
            values.emplace_back(view);
        }
        // Every state of a limit editor (#542): each end of its range and each edit.
        for (std::uint32_t view = 0; view < limitStateViews(screen, node).size(); ++view) {
            values.emplace_back(view);
        }
        // A table's pager marks, on its first page and on its last.
        if (const auto* table = std::get_if<mdux::medui::TableSpec>(&node.payload); table != nullptr && mdux::medui::tablePaged(*table)) {
            values = {0U, 1U};
        }
        if (const auto* indicator = std::get_if<mdux::medui::StatusIndicatorSpec>(&node.payload); indicator != nullptr) {
            for (std::uint32_t shown = 0; shown < indicator->colorTokens.size(); ++shown) {
                faces.emplace_back(shown);
            }
        }
        // A DeviceStatus (#546) is marked over its empty face and over every state it can show.
        if (const auto* device = std::get_if<mdux::medui::DeviceStatusSpec>(&node.payload); device != nullptr) {
            for (std::uint32_t shown = 0; shown < device->stateKeys.size(); ++shown) {
                faces.emplace_back(shown);
            }
        }
        for (const std::optional<std::uint32_t> face : faces) {
            for (const std::optional<std::uint32_t> value : values) {
                for (std::size_t member = 1; member < mdux::medui::interactionStateCount; ++member) {
                    // Every option a focus or press can be on; the runtime refuses a non-zero one otherwise.
                    for (std::size_t option = 0; option < options; ++option) {
                        offer(node,
                              static_cast<std::uint8_t>(member),
                              0,
                              "interaction:" + std::string{mdux::medui::name(static_cast<mdux::medui::InteractionState>(member))},
                              face,
                              value,
                              static_cast<std::uint8_t>(option));
                    }
                }
                for (std::size_t member = 1; member < mdux::medui::dataQualityCount; ++member) {
                    offer(node,
                          0,
                          static_cast<std::uint8_t>(member),
                          "quality:" + std::string{mdux::medui::name(static_cast<mdux::medui::DataQuality>(member))},
                          face,
                          value,
                          0);
                }
            }
        }
    }
    return cases;
}

std::vector<Obligation> enumerateStates(const mdux::medui::ScreenPackage& screen, std::span<const std::string_view> scopes) {
    const std::vector<StateCase> cases = stateCases(screen);
    std::vector<Obligation>      obligations;
    if (cases.empty()) {
        return obligations;
    }
    for (const std::string_view scope : scopes) {
        for (const StateCase& item : cases) {
            for (const mv::StateCheck check : {mv::StateCheck::MarkPresent, mv::StateCheck::MarkContained, mv::StateCheck::MarkDistinct}) {
                obligations.push_back({.kind   = ObligationKind::State,
                                       .nodeId = item.nodeId,
                                       .scope  = std::string{scope},
                                       .check  = std::string{mv::spell(check)},
                                       .state  = item.label});
            }
        }
        obligations.push_back({.kind   = ObligationKind::State,
                               .nodeId = std::string{screen.id},
                               .scope  = std::string{scope},
                               .check  = std::string{mv::spell(mv::StateCheck::WorstCaseBudget)},
                               .state  = {}});
    }
    return obligations;
}

namespace {

/// Draw storage sized from a screen's budget, for the device-free state goldens.
struct BudgetStorage {
    std::vector<mdux::draw::UiVertex>    vertices;
    std::vector<mdux::draw::Index>       indices;
    std::vector<mdux::draw::DrawCommand> commands;

    explicit BudgetStorage(const mdux::draw::DrawBudget& budget)
        : vertices(budget.maxVertices), indices(budget.maxIndices), commands(budget.maxCommands) {}
};

[[nodiscard]] std::string colorHex(std::uint32_t packed) {
    // Packed R8G8B8A8 in memory order, so red is the low byte.
    return std::format("#{:02x}{:02x}{:02x}{:02x}", packed & 0xFFU, (packed >> 8U) & 0xFFU, (packed >> 16U) & 0xFFU, (packed >> 24U) & 0xFFU);
}

}  // namespace

std::vector<StateGolden>
stateGoldens(const mdux::medui::ScreenPackage& screen,
             std::span<const StateTheme>       themes,
             const mdux::medui::LocaleBinding& words,
             const mdux::medui::ImageBinding&  picture) {
    std::vector<StateGolden>     goldens;
    const std::vector<StateCase> cases = stateCases(screen);
    if (cases.empty()) {
        return goldens;
    }
    BudgetStorage baseStorage{screen.budget};
    BudgetStorage markedStorage{screen.budget};
    for (const StateTheme& theme : themes) {
        auto base   = mdux::draw::DrawList::create(baseStorage.vertices, baseStorage.indices, baseStorage.commands, screen.budget);
        auto marked = mdux::draw::DrawList::create(markedStorage.vertices, markedStorage.indices, markedStorage.commands, screen.budget);
        if (!base.has_value() || !marked.has_value()) {
            return goldens;
        }
        // No text or live binding, since a mark depends on none of them - except a range
        // control's, and a `RegionSelector`'s, which is drawn over its picture and over nothing without it (#549), whose value is drawn only with a font. Without them the golden is the same for
        // every locale.
        for (const StateCase& item : cases) {
            const std::array<mdux::medui::StatusSlot, 1> shownSlot{
                mdux::medui::StatusSlot{.nodeId = item.nodeId, .state = item.status.value_or(0)}
            };
            // A DeviceStatus under a data quality withholds its state (ADR-081), so its mark is what is added to
            // the empty face: the unmarked frame it is compared with binds no state either.
            const mdux::medui::CompiledNode* const held     = screen.find(item.nodeId);
            const bool                             withheld = item.quality != 0 && held != nullptr && std::holds_alternative<mdux::medui::DeviceStatusSpec>(held->payload);
            const auto shown = item.status.has_value() && !withheld
                                   ? mdux::medui::StatusBinding::create(screen, shownSlot).value_or(mdux::medui::StatusBinding{})
                                   : mdux::medui::StatusBinding{};
            const Shown values = valuesOf(screen, item.nodeId, item.value);
            const auto  chosen = mdux::medui::ChoiceBinding::create(screen, values.choices).value_or(mdux::medui::ChoiceBinding{});
            const auto  ranged = mdux::medui::RangeBinding::create(screen, values.ranges).value_or(mdux::medui::RangeBinding{});
            const auto  listed = mdux::medui::SelectionBinding::create(screen, values.selections).value_or(mdux::medui::SelectionBinding{});
            const auto  gauged = mdux::medui::ScalarBinding::create(screen, values.scalars).value_or(mdux::medui::ScalarBinding{});
            const TableData rows  = tableData(screen, {.last = values.lastPage});
            const auto      paged = mdux::medui::TableBinding::create(screen, rows.slots).value_or(mdux::medui::TableBinding{});
            const auto      timed = mdux::medui::DurationBinding::create(screen, values.durations).value_or(mdux::medui::DurationBinding{});
            // A selected region is drawn with its name, so its frame needs the words (#549).
            const auto      font  = values.ranges.empty() && rows.slots.empty() && values.confirm.nodeId.empty() && values.quantity.nodeId.empty()
                                && limitSlots(screen).empty() && values.durations.empty()
                                && !(held != nullptr && std::holds_alternative<mdux::medui::RegionSelectorSpec>(held->payload) && !values.choices.empty())
                                       ? mdux::medui::LocaleBinding{}
                                       : words;
            // A mark is a node's, and a locked lock without text is refused (ADR-083): these frames hold it open, where
            // it draws nothing.
            const mdux::medui::CompiledNode* const guard = mdux::medui::lockNode(screen);
            const mdux::medui::LockSlot            openSlot[]{{.nodeId = guard == nullptr ? std::string_view{} : guard->id, .locked = false}};
            const auto                             opened = mdux::medui::LockBinding::create(screen, std::span{openSlot}.first(guard == nullptr ? 0U : 1U))
                                                                .value_or(mdux::medui::LockBinding{});
            const mdux::medui::QuantityView entry   = localised(values.quantity, words);
            const auto                      pairs   = limitSlots(screen, values.limit.slot);
            const auto                      limited = mdux::medui::LimitBinding::create(screen, pairs).value_or(mdux::medui::LimitBinding{});
            base->reset();
            const bool unmarkedDrawn =
                renderShown(screen, *base, font, picture, {}, {}, shown, {}, {}, theme.binding, {}, chosen, ranged, listed, gauged, {}, paged, {}, {}, {}, {}, {},
                            {}, values.confirm, {}, entry, limited, values.limit.view, {}, {}, timed,
                            {}, opened)
                    .has_value();
            StateGolden golden{.theme = theme.id, .nodeId = item.nodeId, .state = item.label};
            const std::array<mdux::medui::StateSlot, 1> slot{
                mdux::medui::StateSlot{.nodeId = item.nodeId, .interaction = item.interaction, .quality = item.quality, .option = item.option}
            };
            const auto states = mdux::medui::StateBinding::create(screen, slot);
            marked->reset();
            const auto drawn = renderShown(screen, *marked, font, picture, {}, {}, shown, {}, {}, theme.binding, states.value_or(mdux::medui::StateBinding{}), chosen,
                                           ranged, listed, gauged, {}, {}, {}, {}, {}, {}, {}, {}, values.confirm, {}, entry, limited,
                                           values.limit.view, {}, {}, timed, {}, opened);
            if (!unmarkedDrawn || !drawn.has_value()) {
                golden.refused = drawn.has_value() ? std::string{"the unmarked frame was refused"} : std::string{mdux::medui::describe(drawn.error())};
                goldens.push_back(std::move(golden));
                continue;
            }
            const auto plain = base->vertices();
            const auto all   = marked->vertices();
            // The mark is one run of vertices inserted after its node: strip the common head and tail.
            const std::size_t added = all.size() - std::min(all.size(), plain.size());
            std::size_t       head  = 0;
            while (head < plain.size() && plain[head] == all[head]) {
                ++head;
            }
            while (head > 0 && !std::ranges::equal(plain.subspan(head), all.subspan(head + added))) {
                --head;
            }
            golden.vertices = added;
            golden.indices  = marked->indices().size() - std::min(marked->indices().size(), base->indices().size());
            std::string bytes;
            bool        first = true;
            for (const mdux::draw::UiVertex& vertex : all.subspan(head, added)) {
                const auto x = static_cast<std::int32_t>(std::lround(vertex.x * 4.0F));
                const auto y = static_cast<std::int32_t>(std::lround(vertex.y * 4.0F));
                bytes       += std::format("{},{},{},{};", x, y, vertex.color, vertex.mode);
                golden.extent = first ? std::array<std::int32_t, 4>{x, y, x, y}
                                      : std::array<std::int32_t, 4>{std::min(golden.extent[0], x),
                                                                    std::min(golden.extent[1], y),
                                                                    std::max(golden.extent[2], x),
                                                                    std::max(golden.extent[3], y)};
                first             = false;
                std::string color = colorHex(vertex.color);
                if (!std::ranges::contains(golden.colors, color)) {
                    golden.colors.push_back(std::move(color));
                }
            }
            golden.sha256 = hexDigest(bytes);
            goldens.push_back(std::move(golden));
        }
    }
    return goldens;
}

namespace {

/// Reads the contrast minima the compiler recorded in the bundle's report.json. False after a
/// diagnostic; a report that declares none leaves `result` as it was.
[[nodiscard]] bool readDeclaredContrast(const std::filesystem::path& screenDirectory, std::string_view packageText, RunResult& result) {
    const std::filesystem::path reportPath = screenDirectory / "report.json";
    const auto                  text       = readText(reportPath);
    if (!text) {
        return true;  // run() refuses a screen that draws text and declares nothing
    }
    const auto parsed = mdux::evidence::BakeReport::parse(*text);
    if (!parsed.has_value()) {
        report(result.diagnostics, reportPath, "VUI014", "the screen bundle's report.json is not a bake report");
        return false;
    }
    const std::string packageSha = hexDigest(packageText);
    const bool        describes  = std::ranges::any_of(parsed->outputs, [&](const auto& output) {
        const auto hex = mdux::evidence::toHex(output.sha256);
        return output.path == "package.json" && std::string_view{hex.data(), hex.size()} == packageSha;
    });
    const json::Value* minima = parsed->options.find("contrast");
    if (minima == nullptr) {
        return true;
    }
    if (!describes) {
        report(result.diagnostics, reportPath, "VUI014", "report.json does not record this package.json, so its contrast minima are not this screen's");
        return false;
    }
    const auto  textMinimum = integerMember(*minima, "textCentiRatio");
    const auto  strict      = integerMember(*minima, "safetyCriticalCentiRatio");
    const auto* nodes       = minima->find("safetyCriticalNodes");
    if (!textMinimum || !strict || *textMinimum < 100 || *strict < *textMinimum || *strict > 2100 || nodes == nullptr
        || nodes->kind() != json::Value::Kind::Array) {
        report(result.diagnostics, reportPath, "VUI014", "report.json's contrast options are malformed");
        return false;
    }
    for (const json::Value& node : nodes->elements()) {
        const auto id = node.asString();
        if (!id.has_value()) {
            report(result.diagnostics, reportPath, "VUI014", "report.json's safety-critical node list holds a non-string");
            return false;
        }
        result.safetyCriticalNodes.emplace_back(*id);
    }
    result.textCentiRatio           = static_cast<std::uint32_t>(*textMinimum);
    result.safetyCriticalCentiRatio = static_cast<std::uint32_t>(*strict);
    return true;
}

/// The values the recipe declared for the frames (#496), as report.json records them. The strings back the
/// slots' views, so the object outlives every binding made from it.
struct FrameSamples {
    struct Reading {
        std::string               nodeId;
        std::string               rendering;
        std::vector<std::int64_t> values;
    };
    std::vector<Reading>                  readings;
    std::optional<mdux::medui::CivilTime> now;
    std::string                           clockColor;

    [[nodiscard]] std::vector<mdux::medui::ReadingSlot> slots(const mdux::medui::ScreenPackage& screen) const {
        std::vector<mdux::medui::ReadingSlot> out;
        for (const Reading& reading : readings) {
            const mdux::medui::CompiledNode* node = screen.find(reading.nodeId);
            if (node == nullptr || std::holds_alternative<mdux::medui::DateTimeSpec>(node->payload)
                || std::holds_alternative<mdux::medui::ParameterTileSpec>(node->payload)
                || std::holds_alternative<mdux::medui::QuantitySpec>(node->payload)
                || std::holds_alternative<mdux::medui::DurationSpec>(node->payload)) {
                continue;
            }
            if (std::holds_alternative<mdux::medui::MessageSpec>(node->payload)) {
                out.push_back({.nodeId = reading.nodeId, .values = reading.values});
            } else {
                out.push_back({.nodeId = reading.nodeId, .rendering = reading.rendering, .value = reading.values.empty() ? 0 : reading.values.front()});
            }
        }
        return out;
    }

    /// The duration displays' values (#545), each running.
    [[nodiscard]] std::vector<mdux::medui::DurationSlot> durations(const mdux::medui::ScreenPackage& screen) const {
        std::vector<mdux::medui::DurationSlot> out;
        for (const Reading& reading : readings) {
            const mdux::medui::CompiledNode* node = screen.find(reading.nodeId);
            const auto*                      spec = node == nullptr ? nullptr : std::get_if<mdux::medui::DurationSpec>(&node->payload);
            if (spec != nullptr && reading.values.size() == 1) {
                out.push_back({.nodeId       = node->id,
                               .meaning      = mdux::medui::meaningOf(spec->kind),
                               .run          = mdux::medui::DurationRun::Running,
                               .milliseconds = reading.values.front()});
            }
        }
        return out;
    }

    /// The quantity inputs' values in force (#541).
    [[nodiscard]] std::vector<mdux::medui::QuantitySlot> quantities(const mdux::medui::ScreenPackage& screen) const {
        std::vector<mdux::medui::QuantitySlot> out;
        for (const Reading& reading : readings) {
            const mdux::medui::CompiledNode* node = screen.find(reading.nodeId);
            if (node != nullptr && std::holds_alternative<mdux::medui::QuantitySpec>(node->payload) && reading.values.size() == 1) {
                out.push_back({.nodeId = node->id, .value = reading.values.front()});
            }
        }
        return out;
    }

    /// The parameter tiles' slots (#538): the sample's value, low and high, in an alarm so its word is drawn.
    [[nodiscard]] std::vector<mdux::medui::ParameterSlot> parameters(const mdux::medui::ScreenPackage& screen) const {
        std::vector<mdux::medui::ParameterSlot> out;
        for (const Reading& reading : readings) {
            const mdux::medui::CompiledNode* node = screen.find(reading.nodeId);
            if (node == nullptr || !std::holds_alternative<mdux::medui::ParameterTileSpec>(node->payload) || reading.values.size() != 3) {
                continue;
            }
            out.push_back({.nodeId    = node->id,
                           .rendering = reading.rendering,
                           .value     = reading.values[0],
                           .low       = reading.values[1],
                           .high      = reading.values[2],
                           .alarm     = mdux::medui::AlarmPriority::High});
        }
        return out;
    }

    /// The date and time controls' slots (#489). Nothing where a sample is no value its node can hold.
    [[nodiscard]] std::optional<std::vector<mdux::medui::DateTimeSlot>> dates(const mdux::medui::ScreenPackage& screen) const {
        std::vector<mdux::medui::DateTimeSlot> out;
        for (const Reading& reading : readings) {
            const mdux::medui::CompiledNode* node = screen.find(reading.nodeId);
            const auto* spec = node == nullptr ? nullptr : std::get_if<mdux::medui::DateTimeSpec>(&node->payload);
            if (spec == nullptr) {
                continue;
            }
            const auto slot = reading.values.size() == 1 ? mdux::medui::dateTimeSlot(*spec, node->id, reading.values.front()) : std::nullopt;
            if (!slot.has_value()) {
                return std::nullopt;
            }
            out.push_back(*slot);
        }
        return out;
    }

    [[nodiscard]] bool covers(const mdux::medui::CompiledNode& node) const {
        if (std::holds_alternative<mdux::medui::ClockSpec>(node.payload)) {
            return now.has_value();
        }
        return std::ranges::any_of(readings, [&](const Reading& reading) { return reading.nodeId == node.id; });
    }
};

/// Reads `[samples]` from the bundle's report.json, which readDeclaredContrast() has already held to the
/// package. False after a diagnostic.
[[nodiscard]] bool readSamples(const std::filesystem::path& screenDirectory, const mdux::medui::ScreenPackage& screen, FrameSamples& out, RunResult& result) {
    const std::filesystem::path reportPath = screenDirectory / "report.json";
    const auto                  text       = readText(reportPath);
    if (!text) {
        return true;
    }
    const auto         parsed   = mdux::evidence::BakeReport::parse(*text);
    const json::Value* declared = parsed.has_value() ? parsed->options.find("samples") : nullptr;
    if (declared == nullptr) {
        return true;
    }
    const auto refuse = [&](std::string message) {
        report(result.diagnostics, reportPath, "VUI014", std::move(message));
        return false;
    };
    const auto stringMember = [](const json::Value& value, std::string_view name) -> std::optional<std::string> {
        const json::Value* member = value.find(name);
        if (member == nullptr) {
            return std::nullopt;
        }
        const auto read = member->asString();
        return read.has_value() ? std::optional{std::string{*read}} : std::nullopt;
    };
    const json::Value* readings = declared->find("readings");
    if (readings == nullptr || readings->kind() != json::Value::Kind::Array) {
        return refuse("report.json's samples hold no list of readings");
    }
    for (const json::Value& entry : readings->elements()) {
        FrameSamples::Reading reading;
        const auto            id     = stringMember(entry, "nodeId");
        const json::Value*    values = entry.find("values");
        if (!id || screen.find(*id) == nullptr || values == nullptr || values->kind() != json::Value::Kind::Array) {
            return refuse("report.json holds a sample that names no node or has no values");
        }
        reading.nodeId    = *id;
        reading.rendering = stringMember(entry, "rendering").value_or(std::string{});
        for (const json::Value& value : values->elements()) {
            if (const auto whole = value.asInt(); whole.has_value()) {
                reading.values.push_back(*whole);
            } else if (const auto positive = value.asUInt(); positive.has_value() && *positive <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                reading.values.push_back(static_cast<std::int64_t>(*positive));
            } else {
                return refuse("report.json holds a sample value that is not a whole number");
            }
        }
        out.readings.push_back(std::move(reading));
    }
    if (const auto clock = stringMember(*declared, "clock"); clock) {
        const auto field = [&clock](std::size_t at, std::size_t length) {
            int number = -1;
            if (clock->size() == 19 && std::from_chars(clock->data() + at, clock->data() + at + length, number).ec != std::errc{}) {
                number = -1;
            }
            return number;
        };
        const std::array<int, 6> parts{field(0, 4), field(5, 2), field(8, 2), field(11, 2), field(14, 2), field(17, 2)};
        if (std::ranges::any_of(parts, [](int part) { return part < 0; })) {
            return refuse("report.json's sample clock is not YYYY-MM-DDTHH:MM:SS");
        }
        out.now        = mdux::medui::CivilTime{.year   = static_cast<std::int32_t>(parts[0]),
                                                .month  = static_cast<std::uint8_t>(parts[1]),
                                                .day    = static_cast<std::uint8_t>(parts[2]),
                                                .hour   = static_cast<std::uint8_t>(parts[3]),
                                                .minute = static_cast<std::uint8_t>(parts[4]),
                                                .second = static_cast<std::uint8_t>(parts[5])};
        out.clockColor = stringMember(*declared, "clockColor").value_or(std::string{});
    }
    return true;
}

/// One heading a date control must show: a message of the locale, in a cell of the control's grid.
struct DateHeading {
    mdux::medui::NodeRect box;
    std::string_view      message;
    std::int64_t          value;
};

/**
 * @brief The headings a date control must show in one locale (#489): a month view's weekdays from the
 * locale's own first day, or a picker's field captions in the order the locale writes a date.
 *
 * Both are read from the locale's text package, not from the compiled screen, so a screen whose copy of
 * them disagrees with the package fails.
 */
[[nodiscard]] std::optional<std::vector<DateHeading>> dateHeadings(const mdux::medui::CompiledNode& node,
                                                                   const mdux::medui::DateTimeSpec& spec,
                                                                   const mdux::text::TextPackage&   text) {
    namespace mm = mdux::medui;
    std::vector<DateHeading> headings;
    const auto               box = [](mm::NodeRect cell) {
        return mm::NodeRect{.x = cell.x + 4, .y = cell.y, .width = cell.width - 8, .height = cell.height};
    };
    if (spec.kind == mm::DateTimeKind::Calendar) {
        if (!text.firstWeekday.has_value()) {
            return std::nullopt;
        }
        for (std::size_t column = 0; column < mm::calendarColumns; ++column) {
            headings.push_back({.box     = box(mm::gridCell(node.bounds, 1, mm::calendarRows, column, mm::calendarColumns)),
                                .message = "calendar.weekday",
                                .value   = static_cast<std::int64_t>((*text.firstWeekday + column) % mm::calendarColumns)});
        }
        return headings;
    }
    std::vector<mm::DateField> placed;
    if (spec.kind == mm::DateTimeKind::TimePicker) {
        placed = {mm::DateField::Hour, mm::DateField::Minute};
    } else if (const mdux::text::TextMessage* message = text.findMessage(mm::clockMessageId(spec.format)); message != nullptr && !message->forms.empty()) {
        for (const mdux::text::MessageSegment& segment : message->forms.front()) {
            if (segment.slot < 0 || static_cast<std::size_t>(segment.slot) >= message->slots.size()) {
                continue;
            }
            const std::string_view name = message->slots[static_cast<std::size_t>(segment.slot)].name;
            if (name == "day") {
                placed.push_back(mm::DateField::Day);
            } else if (name == "month" || name == "monthName" || name == "monthShort") {
                placed.push_back(mm::DateField::Month);
            } else if (name == "year") {
                placed.push_back(mm::DateField::Year);
            }
        }
        if (text.direction == "rtl") {
            std::ranges::reverse(placed);
        }
    }
    if (placed.size() != mm::pickerColumns(spec.kind)) {
        return std::nullopt;
    }
    for (std::size_t column = 0; column < placed.size(); ++column) {
        headings.push_back({.box     = box(mm::gridCell(node.bounds, 1, mm::pickerRows, column, placed.size())),
                            .message = "calendar.field",
                            .value   = static_cast<std::int64_t>(placed[column])});
    }
    return headings;
}

/// One date control's headings, drawn from the locale's package alone, and the colours they are told by.
struct DateReference {
    const mdux::medui::CompiledNode*    node;
    std::vector<DateHeading>            headings;
    std::vector<mdux::core::ColorRgba8> pixels;
    mdux::core::ColorRgba8              underReference;  ///< what the reference words were drawn on
    mdux::core::ColorRgba8              reference;       ///< what they were drawn in
    mdux::core::ColorRgba8              face;
    mdux::core::ColorRgba8              ink;
};

/// Whether each heading's cell of `frame` holds the glyph shapes of the reference. The two are drawn in
/// different colours, so only what is unambiguous is compared: where the reference is solid ink the frame
/// must have left its face, and where the reference is untouched the frame must be close to it.
[[nodiscard]] std::optional<std::string>
dateMismatch(const DateReference& expected, const mv::FramebufferView& reference, const mv::FramebufferView& frame) {
    const auto away = [](mdux::core::ColorRgba8 a, mdux::core::ColorRgba8 b) {
        const int r = int{a.r} - int{b.r};
        const int g = int{a.g} - int{b.g};
        const int c = int{a.b} - int{b.b};
        return r * r + g * g + c * c;
    };
    const int contrast = away(expected.ink, expected.face);
    for (const DateHeading& heading : expected.headings) {
        std::size_t solid = 0;
        for (std::int32_t y = heading.box.y; y < heading.box.y + heading.box.height; ++y) {
            for (std::int32_t x = heading.box.x; x < heading.box.x + heading.box.width; ++x) {
                const auto wanted = reference.pixelAt(x, y);
                const auto found  = frame.pixelAt(x, y);
                if (!wanted.has_value() || !found.has_value()) {
                    return std::string{"a heading lies outside the frame"};
                }
                const bool full  = away(*wanted, expected.reference) * 9 <= away(*wanted, expected.underReference);
                const bool empty = *wanted == expected.underReference;
                if ((full && away(*found, expected.face) * 16 <= contrast) || (empty && away(*found, expected.face) * 8 > contrast)) {
                    return std::format("the heading at {},{} is not '{}' value {} as the locale's package has it",
                                       heading.box.x,
                                       heading.box.y,
                                       heading.message,
                                       heading.value);
                }
                solid += full ? 1 : 0;
            }
        }
        if (solid == 0) {
            return std::format("the heading at {},{} shows no glyph", heading.box.x, heading.box.y);
        }
    }
    return std::nullopt;
}

/// The tables' frames of one scope: first and last page, without and with data quality, and each
/// table drawn by itself on its first page.
struct TableFrames {
    std::array<std::vector<mdux::core::ColorRgba8>, 2>                            plain;
    std::array<std::vector<mdux::core::ColorRgba8>, 2>                            marked;
    std::vector<std::pair<std::string_view, std::vector<mdux::core::ColorRgba8>>> alone;
};

/// What is wrong with one table's frames (#492), or nothing.
[[nodiscard]] std::optional<std::string> tableMismatch(const TableFrames&               frames,
                                                       const mdux::medui::ScreenPackage& screen,
                                                       const mdux::medui::CompiledNode&  node,
                                                       const mdux::medui::ThemeBinding&  theme,
                                                       double                            required) {
    namespace mm        = mdux::medui;
    const auto* table   = std::get_if<mm::TableSpec>(&node.payload);
    const auto  face    = table != nullptr ? theme.resolve(table->colorToken) : theme.resolve({});
    const auto  ink     = face.has_value() ? theme.inkOnFace(mm::quantise(*face)) : theme.inkOnFace({});
    const auto  view    = [&screen](const std::vector<mdux::core::ColorRgba8>& pixels) {
        return mv::FramebufferView::createPacked(pixels, screen.surfaceWidth, screen.surfaceHeight);
    };
    const auto alone = std::ranges::find(frames.alone, node.id, [](const auto& entry) { return entry.first; });
    if (table == nullptr || !face.has_value() || !ink.has_value() || alone == frames.alone.end()) {
        return "it cannot be measured";
    }
    const std::size_t columns = mm::tableColumns(*table);
    for (const std::size_t page : {0U, 1U}) {
        const auto plain  = view(frames.plain[page]);
        const auto marked = view(frames.marked[page]);
        const auto own    = view(alone->second);
        if (!plain.has_value() || !marked.has_value() || !own.has_value()) {
            return "it cannot be measured";
        }
        const std::string_view which = page == 0 ? "first" : "last";
        const std::uint32_t    first = page == 0 ? 0U : (table->maxRows - 1U) / table->rowsPerPage * table->rowsPerPage;
        const auto             differs = [&](const mm::NodeRect& box) {
            for (std::int32_t y = box.y; y < box.y + box.height; ++y) {
                for (std::int32_t x = box.x; x < box.x + box.width; ++x) {
                    if (plain->pixelAt(x, y) != marked->pixelAt(x, y)) {
                        return true;
                    }
                }
            }
            return false;
        };
        std::vector<mm::NodeRect> cells;
        for (std::uint32_t row = 0; row < table->rowsPerPage && first + row < table->maxRows; ++row) {
            for (std::size_t column = 0; column < columns; ++column) {
                const mm::NodeRect area    = mm::facing(node, mm::tableCell(*table, node.bounds, row, column));
                const std::size_t  quality = (static_cast<std::size_t>(first + row) * columns + column) % mm::dataQualityCount;
                cells.push_back(area);
                // A mark is held to a difference in luminance (ADR-063), so it survives grey scale; a cell
                // whose data is good is held to no difference at all.
                if (quality != 0 ? !mv::stateMarkPresent(*plain, *marked, area, node.id, mv::RenderScope::localeFree()).held() : differs(area)) {
                    return std::format("on its {} page, row {} column {} {}",
                                       which,
                                       first + row,
                                       column,
                                       quality != 0 ? "shows no data-quality mark" : "is marked although its data is good");
                }
                if (table->columnKinds[column] != mm::CellKind::Numeric) {
                    continue;
                }
                const mm::NodeRect box   = mm::facing(node, mm::tableLabel(mm::tableCell(*table, node.bounds, row, column)));
                std::size_t        solid = 0;
                for (std::int32_t y = box.y; y < box.y + box.height; ++y) {
                    for (std::int32_t x = box.x; x < box.x + box.width; ++x) {
                        solid += plain->pixelAt(x, y) == std::optional{*ink} ? 1U : 0U;
                    }
                }
                if (solid == 0 || mm::inkContrast(*ink, mm::quantise(*face)) < required) {
                    return std::format("on its {} page, the number of row {} column {} is missing or below the contrast minimum", which, first + row, column);
                }
            }
        }
        for (std::int32_t y = node.bounds.y; y < node.bounds.y + node.bounds.height; ++y) {
            for (std::int32_t x = node.bounds.x; x < node.bounds.x + node.bounds.width; ++x) {
                const bool inCell = std::ranges::any_of(cells, [x, y](const mm::NodeRect& box) {
                    return x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height;
                });
                if (!inCell && plain->pixelAt(x, y) != marked->pixelAt(x, y)) {
                    return std::format("on its {} page, a data-quality mark leaves its cell at ({}, {})", which, x, y);
                }
                // Painted over, on the page the static frame shows.
                if (page == 0 && plain->pixelAt(x, y) != own->pixelAt(x, y)) {
                    return std::format("it is not as the component draws it at ({}, {}), so it was painted over", x, y);
                }
            }
        }
    }
    return std::nullopt;
}

}  // namespace

namespace {

/// What one view of a paged screen verified, for `run()` to merge. `pages` is 0 for a screen with no `Tabs`,
/// `Pager` or paged `Menu`, which has one view.
struct PageView {
    std::size_t              pages{0};
    std::vector<std::string> switchers;  ///< the ids of the nodes that have a page of their own at this index
    std::vector<std::string> own;        ///< the ids of the nodes on this page
};

/// One verification of the screen, with page `page` of its `Tabs` or `Pager` shown.
RunResult runView(const std::filesystem::path& requestedScreenDirectory, const RunOptions& options, std::size_t pageIndex, PageView& pageView) {
    const std::filesystem::path& artifactRoot = options.artifactRoot;
    RunResult                    result;
    const std::filesystem::path  screenDirectory = normalizeScreenDirectory(requestedScreenDirectory);
    const auto                   packagePath     = screenDirectory / "package.json";
    const auto                   packageText     = readText(packagePath);
    if (!packageText) {
        report(result.diagnostics, packagePath, "VUI001", "cannot read screen package.json");
        return result;
    }
    auto packageRead = mdux::tools::medui::readPackage(*packageText, packagePath.generic_string());
    if (!packageRead.ok()) {
        result.diagnostics.insert(result.diagnostics.end(),
                                  std::make_move_iterator(packageRead.diagnostics.begin()),
                                  std::make_move_iterator(packageRead.diagnostics.end()));
        return result;
    }
    auto       compiled = packageRead.document.package();
    const bool canonical = mdux::tools::medui::writePackage(compiled) == *packageText;
    // The verifier checks pixels, which ADR-063's rule does not change, and renders most frames with no state
    // bound. So it holds the rule off here, in its own copy, rather than stating `Valid` at every render.
    compiled.requiresStatedQuality = false;
    // Likewise a required snapshot (ADR-094): it changes what is refused, never what is drawn, and the frames
    // rendered here bind what each check needs, under no host's snapshot.
    compiled.requiredSlots = {};
    // A paged screen is verified one page at a time: the nodes of the other pages are left out and the page's own
    // are ordinary nodes, drawn with the switcher showing that page (ADR-070).
    std::vector<mdux::medui::CompiledNode> pageNodes;
    std::vector<mdux::medui::CompiledNode> pageMirrored;
    std::vector<std::string>               hidden;
    // What a full frame draws: the nodes checked, and those an open drawer lies over (#534). The runtime draws these
    // too and paints the drawer over them, so what it leaves uncovered shows; no check of theirs is made, since each
    // measures a node's whole rectangle.
    std::vector<mdux::medui::CompiledNode> drawnNodes;
    std::vector<mdux::medui::CompiledNode> drawnMirrored;
    std::optional<mdux::medui::ScreenPackage> underDrawer;
    // A paged `Menu` (#534) has its own pages: each page of the `Tabs` or `Pager` is a run of views, as long as the
    // longest menu it shows needs, a menu with fewer staying on its last. A menu outside the switcher is walked once,
    // in the first run. A `Drawer` is a switcher of two states, closed then open: open, it is drawn over the screen
    // and what lies under it is left out.
    std::vector<mdux::medui::PageSlot> pageSlots;
    std::size_t                        switcherPages = 0;  ///< the pages of the `Tabs`, `Pager` or `Wizard`, 0 without one
    std::string_view                   switcherId;
    // A `Wizard` (#535) is drawn twice at every step: with the steps before it done, so that its forward button is
    // refused, and with the current one done too, so that it is offered.
    bool wizard = false;
    static constexpr std::array<std::array<bool, mdux::medui::maxTabs>, mdux::medui::maxTabs + 1> doneUpTo = [] {
        std::array<std::array<bool, mdux::medui::maxTabs>, mdux::medui::maxTabs + 1> done{};
        for (std::size_t count = 0; count < done.size(); ++count) {
            for (std::size_t step = 0; step < count; ++step) {
                done[count][step] = true;
            }
        }
        return done;
    }();
    std::optional<mdux::medui::NodeRect> drawerArea;
    for (const mdux::medui::CompiledNode& node : compiled.nodes) {
        if (const auto* paged = std::get_if<mdux::medui::PagedSpec>(&node.payload); paged != nullptr) {
            switcherPages = mdux::medui::pageCount(*paged);
            switcherId    = node.id;
            wizard        = paged->kind == mdux::medui::PagedKind::Wizard;
        } else if (std::holds_alternative<mdux::medui::DrawerSpec>(node.payload)) {
            drawerArea = node.bounds;
        }
    }
    const std::size_t walked = drawerArea.has_value() ? 2U : std::max<std::size_t>(switcherPages, 1U);
    // The state in which a menu is on screen and walked.
    const auto stateOf = [](const mdux::medui::CompiledNode& node) -> std::size_t {
        if (node.page.inDrawer()) {
            return 1;
        }
        return node.page.owner == 0 ? 0U : node.page.child;
    };
    std::size_t switchedPage = 0;
    std::size_t menuView     = 0;  ///< this view's place in its run
    std::size_t runStart     = 0;
    for (std::size_t page = 0; page < walked; ++page) {
        std::size_t length = wizard ? 2U : 1U;
        for (const mdux::medui::CompiledNode& node : compiled.nodes) {
            const auto* menu = std::get_if<mdux::medui::MenuSpec>(&node.payload);
            if (menu != nullptr && mdux::medui::menuPaged(*menu) && stateOf(node) == page) {
                length = std::max<std::size_t>(length, mdux::medui::menuPages(*menu));
            }
        }
        // A view past the last run stays on it; `run()` asks for none.
        if (pageIndex >= runStart) {
            switchedPage = page;
            menuView     = pageIndex - runStart;
        }
        runStart += length;
    }
    pageView.pages          = runStart > 1 ? runStart : 0;
    const bool firstOfAPage = pageIndex < runStart && menuView == 0;
    if (switcherPages != 0) {
        pageSlots.push_back({.nodeId = switcherId, .page = static_cast<std::uint32_t>(switchedPage)});
        if (wizard) {
            pageSlots.back().completed = std::span{doneUpTo[switchedPage + (menuView != 0 ? 1U : 0U)]}.first(switcherPages);
        }
        // The wizard's second view draws other marks and an offered button, so it is checked as its own.
        if (firstOfAPage || (wizard && menuView == 1)) {
            pageView.switchers.emplace_back(switcherId);
        }
    }
    for (const mdux::medui::CompiledNode& node : compiled.nodes) {
        const auto* menu = std::get_if<mdux::medui::MenuSpec>(&node.payload);
        if (menu == nullptr || !mdux::medui::menuPaged(*menu)) {
            continue;
        }
        const std::size_t count = mdux::medui::menuPages(*menu);
        // A menu outside the switcher was walked in the first run; on the later ones it is on its first page.
        const bool        walkedBefore = node.page.owner == 0 && switchedPage != 0;
        const std::size_t shownMenu    = walkedBefore ? 0U : std::min(menuView, count - 1U);
        pageSlots.push_back({.nodeId = node.id, .page = static_cast<std::uint32_t>(shownMenu)});
        if (stateOf(node) == switchedPage && menuView != 0 && menuView < count) {
            pageView.switchers.emplace_back(node.id);
        }
    }
    const bool drawerOpen = drawerArea.has_value() && switchedPage != 0;
    if (switcherPages != 0 || drawerArea.has_value()) {
        // Whether this view draws `node`: its page, or the drawer while open and nothing the drawer lies over.
        const auto drawn = [&](const mdux::medui::CompiledNode& node) {
            if (node.page.inDrawer()) {
                return drawerOpen;
            }
            if (node.page.owner != 0) {
                return node.page.child == switchedPage;
            }
            return true;
        };
        // Ids rather than rectangles, so the mirrored arrangement leaves out the same nodes.
        std::vector<std::string_view> covered;
        for (const mdux::medui::CompiledNode& node : compiled.nodes) {
            if (drawerOpen && !node.page.inDrawer() && mdux::medui::sharesPixel(*drawerArea, node.bounds)) {
                covered.push_back(node.id);
                hidden.emplace_back(node.id);
            }
        }
        const auto project = [&](std::span<const mdux::medui::CompiledNode> nodes, std::vector<mdux::medui::CompiledNode>& kept, bool checked) {
            for (const mdux::medui::CompiledNode& node : nodes) {
                if (drawn(node) && (!checked || std::ranges::find(covered, node.id) == covered.end())) {
                    kept.push_back(node);
                    kept.back().page = {};
                }
            }
        };
        for (const mdux::medui::CompiledNode& node : compiled.nodes) {
            if (node.page.inDrawer()) {
                if (!drawerOpen) {
                    hidden.emplace_back(node.id);
                } else if (firstOfAPage) {
                    pageView.own.emplace_back(node.id);
                }
            } else if (node.page.owner != 0) {
                if (node.page.child != switchedPage) {
                    hidden.emplace_back(node.id);
                } else if (firstOfAPage) {
                    pageView.own.emplace_back(node.id);
                }
            }
        }
        project(compiled.nodes, pageNodes, true);
        project(compiled.mirroredNodes, pageMirrored, true);
        if (!covered.empty()) {
            project(compiled.nodes, drawnNodes, false);
            project(compiled.mirroredNodes, drawnMirrored, false);
            underDrawer                = compiled;
            underDrawer->nodes         = drawnNodes;
            underDrawer->mirroredNodes = drawnMirrored;
        }
        compiled.nodes         = pageNodes;
        compiled.mirroredNodes = pageMirrored;
    }
    boundPages     = pageSlots.data();
    boundPageCount = pageSlots.size();
    // Cleared on every way out, since `pageSlots` lives here.
    const struct Unbind {
        ~Unbind() {
            boundPages     = nullptr;
            boundPageCount = 0;
        }
    } unbind;
    const auto arranged = compiled.variant(options.direction);
    const bool mirrored = options.direction == mdux::medui::LayoutDirection::RightToLeft;
    if (!arranged.has_value()) {
        report(result.diagnostics, packagePath, "VUI001", "screen package carries no arrangement for the requested direction");
        return result;
    }
    const auto screen = *arranged;
    // The screen every full frame is rendered from; the same one unless an open drawer lies over something.
    const mdux::medui::ScreenPackage& drawnCompiled = underDrawer.has_value() ? *underDrawer : compiled;
    const auto                        drawnArranged = drawnCompiled.variant(options.direction);
    const mdux::medui::ScreenPackage  frameScreen   = drawnArranged.has_value() ? *drawnArranged : screen;
    if (!canonical || screenDirectory.filename() != screen.id) {
        report(result.diagnostics, packagePath, "VUI001", "screen package is non-canonical or its id does not match its directory");
        return result;
    }
    std::string goldensDigest;
    auto        ownedGoldens = readGoldens(screenDirectory / "goldens.json", goldensDigest, result.diagnostics);
    if (!ownedGoldens)
        return result;

    // Recorded as the run binds them, in one fixed order, because #254 commits this list and a
    // byte-compared file cannot depend on the order a container happened to yield.
    result.inputs.push_back({.role = "screenPackage", .id = std::string{screen.id}, .locale = {}, .sha256 = hexDigest(*packageText)});
    result.inputs.push_back({.role = "goldens", .id = std::string{screen.id}, .locale = {}, .sha256 = std::move(goldensDigest)});
    std::vector<mv::GoldenEntry> goldens;
    goldens.reserve(ownedGoldens->size());
    for (auto& golden : *ownedGoldens) {
        if (std::ranges::find(hidden, golden.nodeId) != hidden.end()) {
            continue;
        }
        // The committed goldens are the left-to-right ones; the mirrored rectangles must be their
        // reflection, which `GoldenExpectation::create()` then holds the package to.
        if (mirrored) {
            golden.bounds = mdux::medui::reflectedAcross(golden.bounds, screen.surfaceWidth);
        }
        goldens.push_back(golden.view());
    }

    const TextTargets words   = textTargets(screen);
    const bool        hasText = needsFont(screen, words);
    FrameSamples samples;
    if (!readDeclaredContrast(screenDirectory, *packageText, result) || !readSamples(screenDirectory, screen, samples, result)) {
        return result;
    }
    // The readings a sample is bound to, whose field a live value is drawn over (#521).
    std::vector<std::string> layeredNodes;
    for (const mdux::medui::CompiledNode& candidate : screen.nodes) {
        if ((std::holds_alternative<mdux::medui::NumericDisplaySpec>(candidate.payload)
             || std::holds_alternative<mdux::medui::QuantitySpec>(candidate.payload)
             || std::holds_alternative<mdux::medui::DurationSpec>(candidate.payload))
            && samples.covers(candidate)) {
            layeredNodes.emplace_back(candidate.id);
        }
    }
    if ((!samples.readings.empty() || samples.now.has_value()) && !hasText) {
        report(result.diagnostics, screenDirectory / "report.json", "VUI014", "the screen declares samples and approves no locale-keyed text to draw them with");
        return result;
    }
    // Wider than `hasText`, which asks whether locale assets are needed: a reading, a state word, a typed
    // value and a clock are text too, and the compiler requires minima for them (ADR-033).
    const bool drawsAnyText = hasText || std::ranges::any_of(screen.nodes, [](const auto& node) {
                                  return std::holds_alternative<mdux::medui::ClockSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::NumericDisplaySpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::DurationSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::StatusIndicatorSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::DeviceStatusSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::PatientBannerSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::TextInputSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::IconSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::ChoiceSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::RegionSelectorSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::RangeSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::SelectionSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::TableSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::MessageSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::KeyboardSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::AlarmSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::ParameterTileSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::QuantitySpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::LimitSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::SweepSpec>(node.payload)
                                         || std::holds_alternative<mdux::medui::ToastSpec>(node.payload);
                              });
    if (drawsAnyText && result.textCentiRatio == 0) {
        report(result.diagnostics,
               screenDirectory / "report.json",
               "VUI014",
               "this screen draws text and its report.json declares no contrast minimum",
               "Re-bake with mdux-bake-update; the screen's recipe needs a [contrast] table.");
        return result;
    }
    PlanResult plan    = enumerate(screen, goldens);
    result.obligations = std::move(plan.obligations);
    if (!plan.ok()) {
        if (result.obligations.empty())
            result.state = RunState::ChecksFailed;
        for (auto& diagnostic : plan.diagnostics) {
            diagnostic.file = packagePath.generic_string();
            result.diagnostics.push_back(std::move(diagnostic));
        }
        return result;
    }

    auto shader = loadShader(artifactRoot, result.diagnostics);
    if (!shader)
        return result;
    result.inputs.push_back({.role = "shaderPackage", .id = std::string{shader->package.header.id}, .locale = {}, .sha256 = shader->sha256});

    std::vector<LocaleAssets> locales;
    if (hasText) {
        locales.reserve(screen.approvedTextPackages.size());
        for (const auto& approval : screen.approvedTextPackages) {
            auto assets = loadLocale(approval, screen.fontSheet, artifactRoot, result.diagnostics);
            if (!assets)
                return result;
            // In manifest order, which `ScreenPackage::validate()` already fixes, so the same screen
            // yields the same list on every leg.
            result.inputs.push_back(
                {.role = "textPackage", .id = std::string{assets->text.header.id}, .locale = assets->locale, .sha256 = hexDigest(assets->textJson)});
            result.inputs.push_back(
                {.role = "fontPackage", .id = std::string{assets->font.id}, .locale = assets->locale, .sha256 = hexDigest(assets->fontJson)});
            for (std::size_t role = 0; role < assets->roleFonts.size(); ++role) {
                result.inputs.push_back({.role   = "fontPackage",
                                         .id     = std::string{assets->roleFonts[role].id},
                                         .locale = assets->locale,
                                         .sha256 = hexDigest(assets->roleFontJson[role])});
            }
            locales.push_back(std::move(*assets));
        }
    }

    std::optional<ImageAssets> imageAssets;
    if (!screen.approvedImagePackages.empty()) {
        if (screen.approvedImagePackages.size() != 1) {
            report(result.diagnostics, packagePath, "VUI006", "S1 supports exactly one approved image package per screen");
            return result;
        }
        imageAssets = loadImage(screen.approvedImagePackages.front(), artifactRoot, result.diagnostics);
        if (!imageAssets.has_value())
            return result;
        result.inputs.push_back({.role = "imagePackage", .id = imageAssets->image.header.id, .locale = {}, .sha256 = hexDigest(imageAssets->imageJson)});
    }

    // The theme, when one was asked for (#398). Every theme the screen approved is loaded and proved
    // against its manifest - id and canonical digest, in order - because `ThemeBinding::create()` takes
    // the whole closed set; only then is the requested member selected by position. A theme id the
    // screen did not approve has no position, and is refused rather than looked up on disk anyway.
    mdux::medui::ThemeBinding theme;
    result.themeId     = options.themeId;
    result.minContrast = options.minContrast;
    const std::vector<StateCase>           cases = stateCases(screen);
    std::vector<mdux::theme::ThemePackage> packages;
    std::vector<StateTheme>                stateThemes;
    if (!cases.empty()) {
        stateThemes.push_back(StateTheme{});
    }
    // The state goldens (#455) are taken in every approved theme, so a stateful screen reads the
    // set whether or not this run renders in one of them.
    if (!options.themeId.empty() || (!cases.empty() && !screen.approvedThemes.empty())) {
        packages.reserve(screen.approvedThemes.size());
        std::optional<std::uint32_t> selected;
        for (std::size_t index = 0; index < screen.approvedThemes.size(); ++index) {
            const auto& approval = screen.approvedThemes[index];
            const auto  path     = artifactRoot / "theme" / std::string{approval.id} / "package.json";
            const auto  text     = readText(path);
            if (!text) {
                report(result.diagnostics, path, "VUI012", "cannot read an approved theme package");
                return result;
            }
            auto package = mdux::theme::ThemePackage::parse(*text);
            if (!package.has_value()) {
                report(result.diagnostics, path, "VUI012", "an approved theme package is not valid: " + std::string{mdux::theme::describe(package.error())});
                return result;
            }
            if (!options.themeId.empty()) {
                result.inputs.push_back({.role = "themePackage", .id = std::string{approval.id}, .locale = {}, .sha256 = hexDigest(*text)});
            }
            if (approval.id == options.themeId) {
                selected = static_cast<std::uint32_t>(index);
            }
            packages.push_back(std::move(*package));
        }
        if (!options.themeId.empty()) {
            if (!selected.has_value()) {
                report(result.diagnostics, packagePath, "VUI012", "the screen does not approve a theme named '" + options.themeId + "'");
                return result;
            }
            auto made = mdux::medui::ThemeBinding::create(screen, packages, *selected);
            if (!made.has_value()) {
                report(result.diagnostics, packagePath, "VUI012", "cannot authenticate the theme set: " + std::string{mdux::medui::describe(made.error())});
                return result;
            }
            theme = std::move(*made);
        }
        for (std::size_t index = 0; !cases.empty() && index < packages.size(); ++index) {
            auto made = mdux::medui::ThemeBinding::create(screen, packages, static_cast<std::uint32_t>(index));
            if (!made.has_value()) {
                report(result.diagnostics, packagePath, "VUI012", "cannot authenticate the theme set: " + std::string{mdux::medui::describe(made.error())});
                return result;
            }
            stateThemes.push_back(StateTheme{.id = std::string{screen.approvedThemes[index].id}, .binding = std::move(*made)});
        }
    }
    // A range's value and a confirmed action's face (#540) are drawn only with a font bound.
    const bool hasRange = std::ranges::any_of(screen.nodes, [](const mdux::medui::CompiledNode& node) {
        return std::holds_alternative<mdux::medui::RangeSpec>(node.payload) || std::holds_alternative<mdux::medui::ConfirmSpec>(node.payload)
               || std::holds_alternative<mdux::medui::QuantitySpec>(node.payload) || std::holds_alternative<mdux::medui::LimitSpec>(node.payload)
               || std::holds_alternative<mdux::medui::RegionSelectorSpec>(node.payload);
    });
    mdux::medui::LocaleBinding rangeFont;
    if (hasRange && !locales.empty()) {
        auto made = bindLocales(screen, locales, 0);
        if (!made.has_value()) {
            report(result.diagnostics, packagePath, "VUI007", "cannot authenticate the locale binding the range controls draw with: " + std::string{mdux::medui::describe(made.error())});
            return result;
        }
        rangeFont = *made;
    }
    mdux::medui::ImageBinding stateImage;
    if (imageAssets.has_value()) {
        auto made = mdux::medui::ImageBinding::create(screen, imageAssets->image, std::as_bytes(std::span{imageAssets->imageJson}), imageAssets->pixels);
        if (!made.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "cannot authenticate the image binding the state marks are drawn over");
            return result;
        }
        stateImage = *made;
    }
    result.stateGoldens = stateGoldens(screen, stateThemes, rangeFont, stateImage);

    // Validate every artifact-derived expectation before creating a device or rendering a frame.
    for (std::size_t scopeIndex = 0; scopeIndex < (hasText ? locales.size() : 1U); ++scopeIndex) {
        const mv::RenderScope scope = hasText ? mv::RenderScope::forLocale(locales[scopeIndex].locale) : mv::RenderScope::localeFree();
        for (const mv::GoldenEntry& golden : goldens) {
            const auto* node        = screen.find(golden.nodeId);
            const auto  expectation = mv::GoldenExpectation::create(golden,
                                                                   screen,
                                                                   scope,
                                                                   node == nullptr ? theme.ground() : groundFor(screen, *node, theme),
                                                                   node == nullptr ? 1U : goldenCompositesFor(node != nullptr && isLayered(*node, layeredNodes)),
                                                                   theme);
            if (!expectation.has_value()) {
                report(result.diagnostics,
                       screenDirectory / "goldens.json",
                       "VUI007",
                       "cannot construct golden expectation for node '" + std::string{golden.nodeId} + "' in scope '" + std::string{scope.name()}
                           + "': " + std::string{mv::describe(expectation.error())});
                return result;
            }
        }
        if (hasText) {
            auto&      assets       = locales[scopeIndex];
            const auto packageBytes = std::as_bytes(std::span{assets.textJson});
            const auto binding      = mdux::medui::TextBinding::create(screen, assets.font, assets.text, packageBytes, assets.runs, assets.rolePointers());
            if (!binding.has_value()) {
                report(result.diagnostics,
                       artifactRoot / "text" / assets.text.header.id / "package.json",
                       "VUI007",
                       "cannot authenticate text binding for locale '" + assets.locale + "': " + std::string{mdux::medui::describe(binding.error())});
                return result;
            }
            for (const TextTarget& word : words.targets) {
                const mdux::medui::CompiledNode& node       = nodeOf(screen, word);
                const TextGround                 textGround = textGroundFor(screen, node, theme);
                const auto                       expectation =
                    mv::TextExpectation::create(screen, node, *binding, assets.atlas, scope, textGround.color, textGround.composites, theme);
                if (!expectation.has_value()) {
                    report(result.diagnostics,
                           packagePath,
                           "VUI007",
                           "cannot construct text expectation for node '" + std::string{node.id} + "' in scope '" + assets.locale
                               + "': " + std::string{mv::describe(expectation.error())});
                    return result;
                }
            }
        }
    }

    HeadlessDevice device;
    if (!device.available()) {
        report(result.diagnostics,
               packagePath,
               "VUI008",
               "verification run could not be made: " + std::string{device.reason()},
               "Install a Vulkan 1.3 implementation; automatic Linux legs use lavapipe and macOS uses MoltenVK.");
        // The sole impossibility a caller may treat as "this host cannot host the run" rather than
        // as a defect; every other early return below leaves the default `CouldNotRun`.
        result.state = RunState::NoRenderDevice;
        return result;
    }
    result.backend       = device.backendName();
    result.surfaceWidth  = screen.surfaceWidth;
    result.surfaceHeight = screen.surfaceHeight;
    const mdux::core::Extent2D extent{.width = screen.surfaceWidth, .height = screen.surfaceHeight};
    auto                       target = mdux::render::OffscreenTarget::create(device.device(), device.physicalDevice(), extent, device.family());
    if (!target.has_value()) {
        report(result.diagnostics,
               packagePath,
               "VUI008",
               "verification run could not create its offscreen target: " + std::string{mdux::render::describe(target.error())});
        return result;
    }

    std::vector<mdux::draw::UiVertex>    vertices(screen.budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(screen.budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(screen.budget.maxCommands);
    auto                                 drawList = mdux::draw::DrawList::create(vertices, indices, commands, screen.budget);
    if (!drawList.has_value()) {
        report(result.diagnostics,
               packagePath,
               "VUI008",
               "verification run cannot allocate the declared draw budget: " + std::string{mdux::draw::describe(drawList.error())});
        return result;
    }

    std::vector<std::string_view> illegible;  // nodes already reported as VUI013 or VUI015, so a locale does not repeat one
    std::vector<Outcome>          stateOutcomes;
    std::vector<std::string_view> scopeNames;
    for (std::size_t scopeIndex = 0; scopeIndex < (hasText ? locales.size() : 1U); ++scopeIndex) {
        const mv::RenderScope                    scope = hasText ? mv::RenderScope::forLocale(locales[scopeIndex].locale) : mv::RenderScope::localeFree();
        std::optional<mdux::medui::LocaleBinding> binding;
        std::optional<mdux::medui::ImageBinding> imageBinding;
        LocaleAssets*                            locale = hasText ? &locales[scopeIndex] : nullptr;
        if (hasText) {
            // Every approved locale proved together, as a device holds them, and this scope's selected (ADR-091).
            auto made = bindLocales(screen, locales, scopeIndex);
            if (!made.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "authenticated locale binding became unavailable before render: " + std::string{mdux::medui::describe(made.error())});
                return result;
            }
            binding.emplace(std::move(*made));
        }
        if (imageAssets.has_value()) {
            auto made = mdux::medui::ImageBinding::create(screen, imageAssets->image, std::as_bytes(std::span{imageAssets->imageJson}), imageAssets->pixels);
            if (!made.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "authenticated image binding became unavailable before render");
                return result;
            }
            imageBinding.emplace(std::move(*made));
        }
        // Every choice control bound, so each is drawn with its mark; the first values here, and below a
        // second frame with the switches on when the screen has one to say its other word.
        const std::vector<mdux::medui::ChoiceSlot> offSlots = choiceSlots(screen, 0);
        const std::vector<mdux::medui::ChoiceSlot> onSlots  = choiceSlots(screen, 1);
        const auto                                 off      = mdux::medui::ChoiceBinding::create(screen, offSlots);
        const auto                                 on       = mdux::medui::ChoiceBinding::create(screen, onSlots);
        const std::vector<mdux::medui::RangeSlot>  setSlots = rangeSlots(screen);
        const auto                                 set      = mdux::medui::RangeBinding::create(screen, setSlots);
        const std::vector<mdux::medui::SelectionSlot> listSlots = selectionSlots(screen);
        const auto                                    listed    = mdux::medui::SelectionBinding::create(screen, listSlots);
        const std::vector<mdux::medui::ScalarSlot>    midSlots  = scalarSlots(screen);
        const auto                                    gauged    = mdux::medui::ScalarBinding::create(screen, midSlots);
        const ChartData                               series    = chartData(screen);
        const auto                                    plotted   = mdux::medui::ChartBinding::create(screen, series.slots);
        const TrendData                               history   = trendData(screen);
        const auto                                    trended   = mdux::medui::TrendBinding::create(screen, history.slots);
        if (!trended.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's trends cannot be bound: " + std::string{mdux::medui::describe(trended.error())});
            return result;
        }
        const TableData                               rows      = tableData(screen);
        const auto                                    paged     = mdux::medui::TableBinding::create(screen, rows.slots);
        if (!off.has_value() || !on.has_value() || !set.has_value() || !listed.has_value() || !gauged.has_value() || !plotted.has_value()
            || !paged.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's choice, range, selection, indicator, chart and table values cannot be bound");
            return result;
        }
        // The declared sample values (#496): unbound, a reading, a clock or a message shows no glyph, and no
        // frame check would see it. A refusal here is a value this locale cannot draw.
        const std::vector<mdux::medui::ReadingSlot> sampleSlots = samples.slots(screen);
        const auto                                  sampled     = mdux::medui::ReadingBinding::create(
            screen, sampleSlots, samples.now.has_value() && hasText ? &*samples.now : nullptr, samples.clockColor);
        if (!sampled.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's sample values cannot be bound: " + std::string{mdux::medui::describe(sampled.error())});
            return result;
        }
        // The date and time controls' sample values (#489), drawn in this scope's locale.
        const auto dateSlots = samples.dates(screen);
        if (!dateSlots.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "a sample date is no value its control can hold");
            return result;
        }
        const auto dated = mdux::medui::DateTimeBinding::create(screen, *dateSlots, hasText ? std::string_view{locale->text.locale} : std::string_view{});
        if (!dated.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's sample dates cannot be bound: " + std::string{mdux::medui::describe(dated.error())});
            return result;
        }
        // One alarm per alarm node, so a golden over it has the row it describes to look at (#537).
        const std::array<mdux::medui::AlarmEntry, 1> sampleAlarm{mdux::medui::AlarmEntry{.priority = mdux::medui::AlarmPriority::High}};
        std::vector<mdux::medui::AlarmSlot>          alarmSlots;
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            if (std::holds_alternative<mdux::medui::AlarmSpec>(node.payload)) {
                alarmSlots.push_back({.nodeId = node.id, .entries = sampleAlarm});
            }
        }
        const auto alarmed = mdux::medui::AlarmBinding::create(screen, alarmSlots);
        if (!alarmed.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's alarms cannot be bound: " + std::string{mdux::medui::describe(alarmed.error())});
            return result;
        }
        const std::vector<mdux::medui::ParameterSlot> parameterSlots = hasText ? samples.parameters(screen) : std::vector<mdux::medui::ParameterSlot>{};
        const auto                                    parametered    = mdux::medui::ParameterBinding::create(screen, parameterSlots);
        if (!parametered.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's sample parameters cannot be bound: " + std::string{mdux::medui::describe(parametered.error())});
            return result;
        }
        const std::vector<mdux::medui::QuantitySlot> quantitySlots = hasText ? samples.quantities(screen) : std::vector<mdux::medui::QuantitySlot>{};
        const auto                                   quantified    = mdux::medui::QuantityBinding::create(screen, quantitySlots);
        if (!quantified.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's sample quantities cannot be bound: " + std::string{mdux::medui::describe(quantified.error())});
            return result;
        }
        const std::vector<mdux::medui::LimitSlot> restSlots = limitSlots(screen);
        const std::vector<mdux::medui::DurationSlot> durationSlots = hasText ? samples.durations(screen) : std::vector<mdux::medui::DurationSlot>{};
        const auto                                   timed         = mdux::medui::DurationBinding::create(screen, durationSlots);
        if (!timed.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's sample durations cannot be bound: " + std::string{mdux::medui::describe(timed.error())});
            return result;
        }
        const auto                                limited   = mdux::medui::LimitBinding::create(screen, restSlots);
        if (!limited.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "the screen's limit pairs cannot be bound: " + std::string{mdux::medui::describe(limited.error())});
            return result;
        }
        const auto drawArrangement = [&](const mdux::medui::ScreenPackage&    arrangement,
                                         const mdux::medui::ChoiceBinding&    chosen,
                                         const mdux::medui::SelectionBinding* view,
                                         const mdux::medui::ScalarBinding*    gauge,
                                         const mdux::medui::ChartBinding*     plot,
                                         const mdux::medui::TableBinding*     table,
                                         const mdux::medui::NoticeQueue*      notices = nullptr,
                                         const mdux::medui::ConfirmView&      confirm = {},
                                         const mdux::medui::QuantityView&     entry   = {},
                                         const TextTargets::LimitCase&        limit   = {},
                                         const mdux::medui::TrendBinding*     trend   = nullptr,
                                         const mdux::medui::LockView&         unlock  = {}) {
            const std::vector<mdux::medui::LimitSlot> pairs = limitSlots(screen, limit.slot);
            const auto                                shown = mdux::medui::LimitBinding::create(screen, pairs);
            drawList->reset();
            return renderShown(arrangement,
                                       *drawList,
                                       hasText ? *binding : mdux::medui::LocaleBinding{},
                                       imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{},
                                       {},
                                       *sampled,
                                       {},
                                       {},
                                       {},
                                       theme,
                                       {},
                                       chosen,
                                       *set,
                                       view != nullptr ? *view : *listed,
                                       gauge != nullptr ? *gauge : *gauged,
                                       plot != nullptr ? *plot : *plotted,
                                       table != nullptr ? *table : *paged,
                                       {},
                                       *dated,
                                       notices != nullptr ? mdux::medui::MotionView{.reducedMotion = true} : mdux::medui::MotionView{},
                                       *alarmed,
                                       *parametered,
                                       notices != nullptr ? *notices : mdux::medui::NoticeQueue{},
                                       confirm,
                                       *quantified,
                                       entry,
                                       shown.value_or(mdux::medui::LimitBinding{}),
                                       limit.view,
                                       {},
                                       trend != nullptr ? *trend : *trended,
                                       *timed,
                                       {},
                                       {},
                                       unlock);
        };
        const auto renderArrangement = [&](const mdux::medui::ScreenPackage& arrangement, const mdux::medui::ChoiceBinding& chosen) {
            return drawArrangement(arrangement, chosen, nullptr, nullptr, nullptr, nullptr);
        };
        const auto renderStatic = [&](const mdux::medui::ChoiceBinding&    chosen,
                                      const mdux::medui::SelectionBinding* view  = nullptr,
                                      const mdux::medui::ScalarBinding*    gauge = nullptr,
                                      const mdux::medui::ChartBinding*     plot  = nullptr,
                                      const mdux::medui::TableBinding*     table = nullptr) {
            return drawArrangement(frameScreen, chosen, view, gauge, plot, table);
        };
        const bool needsOn = std::ranges::any_of(words.targets, [](const TextTarget& word) {
            return word.value != 0;
        });
        const auto frame   = renderStatic(needsOn ? *on : *off);
        if (!frame.has_value()) {
            report(result.diagnostics,
                   packagePath,
                   "VUI008",
                   "screen runtime refused scope '" + std::string{scope.name()} + "': " + std::string{mdux::medui::describe(frame.error())});
            return result;
        }
        const mdux::render::VulkanRenderContext context{.device           = device.device(),
                                                        .physicalDevice   = device.physicalDevice(),
                                                        .renderPass       = target->renderPass(),
                                                        .subpass          = 0,
                                                        .queue            = device.queue(),
                                                        .queueFamilyIndex = device.family(),
                                                        .viewport         = extent};
        auto                                    renderer = hasText && imageAssets.has_value() ? mdux::render::UiRenderer::createWithAtlases(context,
                                                                                                         shader->view(),
                                                                                                         screen.budget,
                                                                                                         locale->atlas,
                                                                                                         locale->font.atlas.width,
                                                                                                         locale->atlasRows,
                                                                                                         imageAssets->pixels,
                                                                                                         imageAssets->image.width,
                                                                                                         imageAssets->image.height)
                                                           : hasText                          ? mdux::render::UiRenderer::createWithCoverageAtlas(context,
                                                                                      shader->view(),
                                                                                      screen.budget,
                                                                                      locale->atlas,
                                                                                      locale->font.atlas.width,
                                                                                      locale->atlasRows)
                                                           : imageAssets.has_value()          ? mdux::render::UiRenderer::createWithImageAtlas(context,
                                                                                                   shader->view(),
                                                                                                   screen.budget,
                                                                                                   imageAssets->pixels,
                                                                                                   imageAssets->image.width,
                                                                                                   imageAssets->image.height)
                                                                                     : mdux::render::UiRenderer::create(context, shader->view(), screen.budget);
        if (!renderer.has_value()) {
            report(result.diagnostics,
                   packagePath,
                   "VUI008",
                   "verification renderer creation failed: " + std::string{mdux::render::describe(renderer.error())});
            return result;
        }
        // The switched-on frame first, copied, so that `pixels` below stays the frame every other check
        // and image is about.
        std::vector<mdux::core::ColorRgba8> switchedPixels;
        if (needsOn) {
            Recording switched{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &switched);
            if (switched.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of the switched-on frame failed");
                return result;
            }
            switchedPixels.assign(read->begin(), read->end());
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        const auto switchedOn = mv::FramebufferView::createPacked(switchedPixels, screen.surfaceWidth, screen.surfaceHeight);
        // One more frame per view a selection control's words need: its static view replaced by that one.
        std::vector<std::vector<mdux::core::ColorRgba8>> viewPixels;
        viewPixels.reserve(hasText ? words.views.size() : 0U);
        for (std::size_t index = 0; hasText && index < words.views.size(); ++index) {
            std::vector<mdux::medui::SelectionSlot> slots = listSlots;
            std::ranges::replace_if(
                slots,
                [&](const mdux::medui::SelectionSlot& slot) {
                    return slot.nodeId == words.views[index].nodeId;
                },
                words.views[index]);
            const auto view = mdux::medui::SelectionBinding::create(screen, slots);
            if (!view.has_value() || !renderStatic(*off, &*view).has_value()) {
                report(result.diagnostics,
                       packagePath,
                       "VUI008",
                       "screen runtime refused a view of selection control '" + std::string{words.views[index].nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a selection view failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        // Then one per set of words a table's cells need beyond the static rows (#492).
        for (std::size_t index = 0; hasText && index < words.tableViews.size(); ++index) {
            const TableData moved = tableData(screen, {.shiftedNode = words.tableViews[index].nodeId, .shift = words.tableViews[index].shift});
            const auto      view  = mdux::medui::TableBinding::create(screen, moved.slots);
            if (!view.has_value() || !renderStatic(*off, nullptr, nullptr, nullptr, &*view).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused a view of table '" + std::string{words.tableViews[index].nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a table view failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        // Then one per notice of the screen's `Toast`, posted and shown at full opacity (#536).
        for (std::size_t index = 0; hasText && index < words.noticeViews.size(); ++index) {
            std::array<std::uint32_t, mdux::medui::maxNoticeQueue> storage{};
            const auto&               view  = words.noticeViews[index];
            const mdux::medui::CompiledNode* const node  = screen.find(view.nodeId);
            const auto* const                      toast = node == nullptr ? nullptr : std::get_if<mdux::medui::ToastSpec>(&node->payload);
            auto queue = toast == nullptr ? std::nullopt
                                          : std::optional{mdux::medui::NoticeQueue::create(frameScreen, view.nodeId, std::span{storage}.first(toast->queue))};
            if (!queue.has_value() || !queue->has_value() || !(*queue)->post(view.message, 0).has_value()
                || !drawArrangement(frameScreen, *off, nullptr, nullptr, nullptr, nullptr, &**queue).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused a notice of '" + std::string{view.nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a notice failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        // Then one per `ScreenLock` whose hold has lasted, for its release word (#548). The frames before it are
        // locked and at rest.
        const auto drawLockViews = [&]() -> bool {
            for (std::size_t index = 0; hasText && index < words.lockViews.size(); ++index) {
                if (!drawArrangement(frameScreen, *off, nullptr, nullptr, nullptr, nullptr, nullptr, {}, {}, {}, nullptr, words.lockViews[index]).has_value()) {
                    return false;
                }
                Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
                if (another.error.has_value() || !read.has_value()) {
                    return false;
                }
                viewPixels.emplace_back(read->begin(), read->end());
            }
            return true;
        };
        // Then one per gesture state of each `ConfirmAction`: armed, and held or dragged to each point (#540).
        for (std::size_t index = 0; hasText && index < words.confirmViews.size(); ++index) {
            const mdux::medui::ConfirmView& view = words.confirmViews[index];
            if (!drawArrangement(frameScreen, *off, nullptr, nullptr, nullptr, nullptr, nullptr, view).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused a confirmation state of '" + std::string{view.nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a confirmation state failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        // Then one per state of each quantity input's entry, its typed characters as this locale writes them (#541).
        for (std::size_t index = 0; hasText && index < words.quantityViews.size(); ++index) {
            const mdux::medui::QuantityView entry = localised(words.quantityViews[index], *binding);
            if (!drawArrangement(frameScreen, *off, nullptr, nullptr, nullptr, nullptr, nullptr, {}, entry).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused an entry state of '" + std::string{entry.nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of an entry state failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        // Then one per state of each limit editor (#542).
        for (std::size_t index = 0; hasText && index < words.limitViews.size(); ++index) {
            const TextTargets::LimitCase& shown = words.limitViews[index];
            if (!drawArrangement(frameScreen, *off, nullptr, nullptr, nullptr, nullptr, nullptr, {}, {}, shown).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused a limit state of '" + std::string{shown.slot.nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a limit state failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        if (!drawLockViews()) {
            report(result.diagnostics, packagePath, "VUI008", "screen runtime refused an unlock state");
            return result;
        }
        // Then one per region of each `RegionSelector`, selected (#549).
        for (std::size_t index = 0; hasText && index < words.regionViews.size(); ++index) {
            std::vector<mdux::medui::ChoiceSlot> selected = offSlots;
            std::ranges::replace_if(selected, [&](const mdux::medui::ChoiceSlot& slot) { return slot.nodeId == words.regionViews[index].nodeId; },
                                    words.regionViews[index]);
            const auto bound = mdux::medui::ChoiceBinding::create(screen, selected);
            if (!bound.has_value() || !drawArrangement(frameScreen, *bound, nullptr, nullptr, nullptr, nullptr).has_value()) {
                report(result.diagnostics, packagePath, "VUI008",
                       "screen runtime refused a selected region of '" + std::string{words.regionViews[index].nodeId} + "'");
                return result;
            }
            Recording another{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &another);
            if (another.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a selected region failed");
                return result;
            }
            viewPixels.emplace_back(read->begin(), read->end());
        }
        std::vector<mv::FramebufferView> viewFrames;
        viewFrames.reserve(viewPixels.size());
        for (const auto& held : viewPixels) {
            const auto view = mv::FramebufferView::createPacked(held, screen.surfaceWidth, screen.surfaceHeight);
            if (!view.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "a selection view cannot form a framebuffer");
                return result;
            }
            viewFrames.push_back(*view);
        }
        if (!viewPixels.empty()) {
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        // Each range control drawn alone, which is what its readout must still look like in the frame
        // of the whole screen. Taken before that frame, for the same reason as the one above.
        std::vector<std::pair<const mdux::medui::CompiledNode*, std::vector<mdux::core::ColorRgba8>>> alone;
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            const auto slot = rangeSlot(node, 1);
            if (!hasText || !slot.has_value()) {
                continue;
            }
            mdux::medui::ScreenPackage only = screen;
            only.nodes                      = std::span{&node, 1};
            const std::array<mdux::medui::RangeSlot, 1> slots{*slot};
            const auto                                  ranged = mdux::medui::RangeBinding::create(only, slots);
            drawList->reset();
            if (!ranged.has_value()
                || !renderShown(only, *drawList, *binding, {}, {}, {}, {}, {}, {}, theme, {}, {}, *ranged).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused range control '" + std::string{node.id} + "' alone");
                return result;
            }
            Recording single{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &single);
            if (single.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a range control failed");
                return result;
            }
            alone.emplace_back(&node, std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()});
        }
        // And each limit editor's two values (#542), which must read the same in the frame of the whole screen.
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            if (!hasText || !std::holds_alternative<mdux::medui::LimitSpec>(node.payload)) {
                continue;
            }
            mdux::medui::ScreenPackage only = screen;
            only.nodes                      = std::span{&node, 1};
            const std::vector<mdux::medui::LimitSlot> pairs = limitSlots(only);
            const auto                                bound = mdux::medui::LimitBinding::create(only, pairs);
            drawList->reset();
            if (!bound.has_value()
                || !renderShown(only, *drawList, *binding, {}, {}, {}, {}, {}, {}, theme, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                *bound)
                        .has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused limit editor '" + std::string{node.id} + "' alone");
                return result;
            }
            Recording single{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &single);
            if (single.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a limit editor failed");
                return result;
            }
            alone.emplace_back(&node, std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()});
        }
        if (!alone.empty()) {
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        // Each numbered `Scale` (#490), chart (#491) and sampled reading, clock and message (#496) with only what
        // is painted before it, which is what its text must still look like in the frame of the whole screen.
        std::vector<std::pair<const mdux::medui::CompiledNode*, std::vector<mdux::core::ColorRgba8>>> numbered;
        for (std::size_t index = 0; hasText && index < screen.nodes.size(); ++index) {
            const auto* scale = std::get_if<mdux::medui::ScaleSpec>(&screen.nodes[index].payload);
            // A date control's headings are compared below, against the locale's package.
            if (std::holds_alternative<mdux::medui::DateTimeSpec>(screen.nodes[index].payload)) {
                continue;
            }
            if ((scale == nullptr || scale->labels != mdux::medui::ScaleLabels::Major) && !std::holds_alternative<mdux::medui::ChartSpec>(screen.nodes[index].payload)
                && !std::holds_alternative<mdux::medui::MessageSpec>(screen.nodes[index].payload) && !samples.covers(screen.nodes[index])) {
                continue;
            }
            // A tile's text is held by its own obligations below (VUI022), a quantity's by its state views (#541).
            if (std::holds_alternative<mdux::medui::ParameterTileSpec>(screen.nodes[index].payload)
                || std::holds_alternative<mdux::medui::QuantitySpec>(screen.nodes[index].payload)) {
                continue;
            }
            mdux::medui::ScreenPackage beneath = screen;
            beneath.nodes                      = screen.nodes.first(index + 1);
            const std::vector<mdux::medui::ReadingSlot> shown = samples.slots(beneath);
            const auto readings = mdux::medui::ReadingBinding::create(beneath, shown, samples.now.has_value() ? &*samples.now : nullptr, samples.clockColor);
            drawList->reset();
            if (!readings.has_value()
                || !renderShown(beneath, *drawList, *binding, imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{}, {}, *readings, {}, {}, {}, theme,
                                {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *timed)
                     .has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused scale '" + std::string{screen.nodes[index].id} + "' on its ground");
                return result;
            }
            Recording single{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &single);
            if (single.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a scale failed");
                return result;
            }
            numbered.emplace_back(&screen.nodes[index], std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()});
        }
        if (!numbered.empty()) {
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        // Each date control's headings drawn from the locale's package as plain messages (#489): its weekdays
        // from the locale's first day, or its field captions in the order the locale writes a date.
        std::vector<DateReference> headed;
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            const auto* spec = std::get_if<mdux::medui::DateTimeSpec>(&node.payload);
            if (spec == nullptr) {
                continue;
            }
            const auto headings = dateHeadings(node, *spec, locale->text);
            const auto face     = theme.resolve(spec->colorToken);
            const auto ink      = face.has_value() ? theme.inkOnFace(mdux::medui::quantise(*face)) : theme.inkOnFace({});
            // The reference is drawn in the colour titles take on this ground, whatever the control's face is.
            constexpr std::string_view referenceToken = "Theme.Colors.Title";
            const auto                 title          = theme.resolve(referenceToken);
            if (!headings.has_value() || !face.has_value() || !ink.has_value() || !title.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "date control '" + std::string{node.id} + "' has no headings in this locale");
                return result;
            }
            std::vector<std::string>                       ids;
            std::vector<std::array<std::int64_t, 1>>       values;
            std::vector<mdux::medui::CompiledNode>         expectedWords;
            std::vector<mdux::medui::ReadingSlot>          slots;
            ids.reserve(headings->size());
            values.reserve(headings->size());
            for (const DateHeading& heading : *headings) {
                ids.push_back(std::format("{}.heading{}", node.id, ids.size()));
                values.push_back({heading.value});
                expectedWords.push_back(mdux::medui::CompiledNode{
                    .id      = ids.back(),
                    .bounds  = heading.box,
                    .payload = mdux::medui::MessageSpec{.textKey = heading.message, .source = ids.back(), .colorToken = referenceToken}});
                slots.push_back({.nodeId = ids.back(), .values = values.back()});
            }
            mdux::medui::ScreenPackage only  = screen;
            only.nodes                       = expectedWords;
            const auto                 bound = mdux::medui::ReadingBinding::create(only, slots, nullptr, {});
            drawList->reset();
            if (!bound.has_value() || !renderShown(only, *drawList, *binding, {}, {}, *bound, {}, {}, {}, theme).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the headings of '" + std::string{node.id} + "'");
                return result;
            }
            Recording single{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &single);
            if (single.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a date control's headings failed");
                return result;
            }
            headed.push_back(DateReference{.node           = &node,
                                           .headings       = *headings,
                                           .pixels         = {read->begin(), read->end()},
                                           .underReference = theme.ground(),
                                           .reference      = mdux::medui::quantise(*title),
                                           .face           = mdux::medui::quantise(*face),
                                           .ink            = *ink});
        }
        if (!headed.empty()) {
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        // What lies beneath each chart: only the nodes painted before it (#491).
        std::vector<std::pair<std::string_view, std::vector<mdux::core::ColorRgba8>>> underCharts;
        for (std::size_t index = 0; index < screen.nodes.size(); ++index) {
            if (!std::holds_alternative<mdux::medui::ChartSpec>(screen.nodes[index].payload)) {
                continue;
            }
            mdux::medui::ScreenPackage beneath = screen;
            beneath.nodes                      = screen.nodes.first(index);
            drawList->reset();
            if (!renderShown(beneath, *drawList, hasText ? *binding : mdux::medui::LocaleBinding{}, imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{}, {}, {}, {}, {}, {}, theme)
                     .has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused what lies beneath '" + std::string{screen.nodes[index].id} + "'");
                return result;
            }
            Recording ground{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &ground);
            if (ground.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a chart's ground failed");
                return result;
            }
            underCharts.emplace_back(screen.nodes[index].id, std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()});
        }
        // The screen with no chart data: what its gridlines and gaps are compared against (#491).
        std::vector<mdux::core::ColorRgba8> noData;
        if (!series.slots.empty() || !history.slots.empty()) {
            const mdux::medui::ChartBinding unbound;
            const mdux::medui::TrendBinding noTrend;
            if (!drawArrangement(frameScreen, *off, nullptr, nullptr, &unbound, nullptr, nullptr, {}, {}, {}, &noTrend).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused its charts without data");
                return result;
            }
            Recording bare{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &bare);
            if (bare.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of the empty charts failed");
                return result;
            }
            noData.assign(read->begin(), read->end());
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        // The tables on their last page, and with every data-quality member on both pages, plus each
        // table alone: what `tableMismatch()` compares (#492).
        TableFrames tableFrames;
        if (!rows.slots.empty()) {
            const auto shoot = [&](const TablePage& page) -> std::optional<std::vector<mdux::core::ColorRgba8>> {
                const TableData moved = tableData(screen, page);
                const auto      bound = mdux::medui::TableBinding::create(screen, moved.slots);
                if (!bound.has_value() || !renderStatic(*off, nullptr, nullptr, nullptr, &*bound).has_value()) {
                    return std::nullopt;
                }
                Recording shot{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &shot);
                if (shot.error.has_value() || !read.has_value()) {
                    return std::nullopt;
                }
                return std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()};
            };
            for (const bool last : {false, true}) {
                auto plain  = shoot({.last = last});
                auto marked = shoot({.last = last, .qualities = true});
                if (!plain.has_value() || !marked.has_value()) {
                    report(result.diagnostics, packagePath, "VUI008", "screen runtime refused a page of its tables");
                    return result;
                }
                tableFrames.plain[last ? 1 : 0]  = std::move(*plain);
                tableFrames.marked[last ? 1 : 0] = std::move(*marked);
            }
            for (const mdux::medui::CompiledNode& node : screen.nodes) {
                if (!std::holds_alternative<mdux::medui::TableSpec>(node.payload)) {
                    continue;
                }
                mdux::medui::ScreenPackage only  = screen;
                only.nodes                       = std::span{&node, 1};
                const TableData            held  = tableData(only);
                const auto                 bound = mdux::medui::TableBinding::create(only, held.slots);
                drawList->reset();
                if (!bound.has_value()
                    || !renderShown(only, *drawList, *binding, {}, {}, {}, {}, {}, {}, theme, {}, {}, {}, {}, {}, {}, *bound).has_value()) {
                    report(result.diagnostics, packagePath, "VUI008", "screen runtime refused table '" + std::string{node.id} + "' alone");
                    return result;
                }
                Recording single{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &single);
                if (single.error.has_value() || !read.has_value()) {
                    report(result.diagnostics, packagePath, "VUI008", "verification render/readback of a table failed");
                    return result;
                }
                tableFrames.alone.emplace_back(node.id, std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()});
            }
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        // Every scalar indicator at its minimum and at its maximum; the static frame has the middle (#490).
        std::vector<std::pair<std::uint32_t, std::vector<mdux::core::ColorRgba8>>> extremes;
        for (const std::uint32_t position : {0U, rangePositions - 1}) {
            if (midSlots.empty()) {
                break;
            }
            const std::vector<mdux::medui::ScalarSlot> slots = scalarSlots(screen, position);
            const auto                                 bound = mdux::medui::ScalarBinding::create(screen, slots);
            if (!bound.has_value() || !renderStatic(*off, nullptr, &*bound).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the indicators at a limit of their range");
                return result;
            }
            Recording limit{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &limit);
            if (limit.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of the indicators failed");
                return result;
            }
            extremes.emplace_back(position, std::vector<mdux::core::ColorRgba8>{read->begin(), read->end()});
        }
        if (!extremes.empty()) {
            if (const auto again = renderStatic(*off); !again.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the frame: " + std::string{mdux::medui::describe(again.error())});
                return result;
            }
        }
        Recording  recording{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
        auto       pixels = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &recording);
        if (recording.error.has_value() || !pixels.has_value()) {
            const std::string reason = recording.error.has_value() ? std::string{mdux::render::describe(*recording.error)}
                                                                   : std::string{mdux::render::describe(pixels.error())};
            report(result.diagnostics, packagePath, "VUI008", "verification render/readback failed: " + reason);
            return result;
        }
        ++result.renderCount;
        const auto framebuffer = mv::FramebufferView::createPacked(*pixels, screen.surfaceWidth, screen.surfaceHeight);
        if (!framebuffer.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", "readback cannot form a framebuffer: " + std::string{mv::describe(framebuffer.error())});
            return result;
        }
        // A right-to-left run holds the never-mirror rule to pixels (ADR-056): the same bindings drawn on
        // the left-to-right arrangement, compared node by node.
        if (mirrored) {
            const std::vector<mdux::core::ColorRgba8> across{pixels->begin(), pixels->end()};
            drawList->reset();
            // The reference is the compiled order declared right-to-left, so that a right-to-left locale's
            // words can be drawn on it too: it is a picture to compare with, not a screen a device holds.
            mdux::medui::ScreenPackage reference = drawnCompiled;
            reference.direction                  = mdux::medui::LayoutDirection::RightToLeft;
            reference.mirroredNodes              = {};
            if (!renderArrangement(reference, *off).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the left-to-right frame the mirrored one is compared with");
                return result;
            }
            Recording base{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &base);
            if (base.error.has_value() || !read.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of the left-to-right frame failed");
                return result;
            }
            if (const auto problem = orientationMismatch(compiled, screen, *read, across); problem.has_value()) {
                result.state = RunState::ChecksFailed;
                report(result.diagnostics, packagePath, "VUI017", "in scope '" + std::string{scope.name()} + "', " + *problem);
                return result;
            }
            // Every later check reads `pixels` and may redraw, so the mirrored frame is drawn again.
            if (!renderStatic(*off).has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "screen runtime refused the mirrored frame");
                return result;
            }
            Recording again{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            pixels = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &again);
            if (again.error.has_value() || !pixels.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "verification render/readback of the mirrored frame failed");
                return result;
            }
        }
        // Where this scope's outcomes begin, so the diff image below marks the failures of the frame
        // it is drawn on rather than every failure the run has accumulated.
        const std::size_t scopeOutcomeBase = result.outcomes.size();

        // The golden and mandatory-text obligations for this scope, against this frame. Shared
        // verbatim with the scenario-capture driver (#321) as `evaluateFrame()`.
        auto evaluated = evaluateFrame(screen,
                                       goldens,
                                       scope,
                                       hasText ? &binding->text() : nullptr,
                                       hasText ? std::span<const std::byte>{locale->atlas} : std::span<const std::byte>{},
                                       *framebuffer,
                                       theme,
                                       needsOn && switchedOn.has_value() ? &*switchedOn : nullptr,
                                       viewFrames,
                                       {},
                                       layeredNodes);
        if (evaluated.failure.has_value()) {
            report(result.diagnostics, packagePath, "VUI008", std::move(*evaluated.failure));
            return result;
        }
        for (Outcome& outcome : evaluated.outcomes) {
            result.outcomes.push_back(std::move(outcome));
        }
        // The rendered cross-check (ADR-033): each text as drawn, against the minimum in force for its
        // node - what the screen declares, raised by --min-contrast where that is higher.
        if (hasText) {
            for (const TextTarget& word : words.targets) {
                const mdux::medui::CompiledNode& node = nodeOf(screen, word);
                if (std::ranges::contains(illegible, word.id) || (word.value != 0 && !switchedOn.has_value())) {
                    continue;
                }
                const TextGround textGround  = textGroundFor(screen, node, theme);
                const auto       expectation = mv::TextExpectation::create(screen, node, binding->text(), locale->atlas, scope, textGround.color, textGround.composites, theme);
                if (!expectation.has_value()) {
                    continue;  // evaluateFrame() above would already have failed the run
                }
                const double required = std::max(contrastMinimumOf(result, word.owner) / 100.0, options.minContrast);
                if (word.frame > viewFrames.size()) {
                    continue;
                }
                const auto measured = measureTextContrast(word.value != 0   ? *switchedOn
                                                          : word.frame != 0 ? viewFrames[word.frame - 1]
                                                                            : *framebuffer,
                                                          *expectation);
                if (!measured.has_value() || measured->ratio < required) {
                    illegible.push_back(word.id);
                    report(result.diagnostics,
                           packagePath,
                           "VUI013",
                           std::format("node '{}', scope '{}': text measures {}:1 against the ground under it in the rendered frame, below the declared minimum {}:1",
                                       node.id,
                                       scope.name(),
                                       measured.has_value() ? hundredths(measured->ratio) : std::string{"1.00"},
                                       hundredths(required)));
                }
            }
        }

        // The same cross-check for a symbol, which needs no locale and so runs in every scope.
        for (const auto& node : screen.nodes) {
            const auto* icon = std::get_if<mdux::medui::IconSpec>(&node.payload);
            if (icon == nullptr || std::ranges::contains(illegible, node.id)) {
                continue;
            }
            const double required = std::max(contrastMinimumOf(result, node.id) / 100.0, options.minContrast);
            const auto colour = theme.resolve(icon->colorToken);
            if (!colour.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "icon '" + std::string{node.id} + "' names a colour the theme does not resolve");
                return result;
            }
            const auto measured =
                measureIconContrast(*framebuffer, node.bounds, *icon, groundFor(screen, node, theme), mdux::medui::quantise(*colour), node.mirrored);
            if (measured.has_value() && measured->repainted) {
                illegible.push_back(node.id);
                report(result.diagnostics,
                       packagePath,
                       "VUI013",
                       std::format("node '{}', scope '{}': part of the symbol is not in its own colour in the rendered frame, so it was painted over",
                                   node.id,
                                   scope.name()));
            } else if (!measured.has_value() || measured->ratio < required) {
                illegible.push_back(node.id);
                report(result.diagnostics,
                       packagePath,
                       "VUI013",
                       std::format("node '{}', scope '{}': the symbol measures {}:1 against the ground under it in the rendered frame, below the declared minimum {}:1",
                                   node.id,
                                   scope.name(),
                                   measured.has_value() ? hundredths(measured->ratio) : std::string{"1.00"},
                                   hundredths(required)));
            }
        }

        // A mark must scan to its payload in the frame as rendered (#493). It needs no locale.
        for (const auto& node : screen.nodes) {
            const auto* mark = std::get_if<mdux::medui::MarkSpec>(&node.payload);
            if (mark == nullptr || std::ranges::contains(illegible, node.id)) {
                continue;
            }
            if (const auto refusal = scanMark(*framebuffer, node.bounds, *mark); refusal.has_value()) {
                illegible.push_back(node.id);
                report(result.diagnostics,
                       packagePath,
                       "VUI016",
                       std::format("node '{}', scope '{}': the rendered mark does not scan to its payload: {}", node.id, scope.name(), *refusal));
            }
        }

        // An `IconButton`'s symbol (#487) is in the ink paired with its face, and only with a locale bound.
        for (const auto& node : screen.nodes) {
            const auto* button = std::get_if<mdux::medui::IconButtonSpec>(&node.payload);
            if (button == nullptr || scope.isLocaleFree() || std::ranges::contains(illegible, node.id)) {
                continue;
            }
            const double required = std::max(contrastMinimumOf(result, node.id) / 100.0, options.minContrast);
            const auto   colour   = theme.resolve(button->colorToken);
            if (!colour.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "icon button '" + std::string{node.id} + "' names a colour the theme does not resolve");
                return result;
            }
            const mdux::core::ColorRgba8 face = mdux::medui::quantise(*colour);
            const auto                   ink  = theme.inkOnFace(face);
            if (!ink.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "icon button '" + std::string{node.id} + "' has no ink the theme resolves");
                return result;
            }
            const mdux::medui::IconSpec symbol{.iconId = button->iconId, .colorToken = button->colorToken, .rects = button->rects};
            const auto                  measured = measureIconContrast(*framebuffer,
                                                                       mdux::medui::facing(node, mdux::medui::iconButtonIcon(*button, node.bounds)),
                                                                       symbol,
                                                                       face,
                                                                       *ink,
                                                                       node.mirrored && button->directional);
            if (!measured.has_value() || measured->repainted || measured->ratio < required) {
                illegible.push_back(node.id);
                report(result.diagnostics,
                       packagePath,
                       "VUI013",
                       std::format("node '{}', scope '{}': the button's symbol is not in the frame in its ink at the declared minimum {}:1",
                                   node.id,
                                   scope.name(),
                                   hundredths(required)));
            }
        }

        // An indicator's fill, marker and zone bands must be where the compiled screen puts them, at the
        // minimum, the middle and the maximum of its range (#490). A `Scale` has no value to vary.
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            if (std::ranges::contains(illegible, node.id)) {
                continue;
            }
            const auto middle = scalarSlot(node, 1);
            auto       wrong  = indicatorMismatch(*framebuffer, node, middle.has_value() ? std::optional{middle->value} : std::nullopt, theme);
            for (const auto& [position, held] : extremes) {
                const auto slot = scalarSlot(node, position);
                const auto view = mv::FramebufferView::createPacked(held, screen.surfaceWidth, screen.surfaceHeight);
                if (!wrong.has_value() && slot.has_value() && view.has_value()) {
                    wrong = indicatorMismatch(*view, node, slot->value, theme);
                }
            }
            if (wrong.has_value()) {
                illegible.push_back(node.id);
                report(result.diagnostics, packagePath, "VUI015", std::format("node '{}', scope '{}': {}", node.id, scope.name(), *wrong));
            }
        }

        // A chart's gridlines, markers, bars and gaps must be where the compiled screen puts them (#491).
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            if (!std::holds_alternative<mdux::medui::ChartSpec>(node.payload) || std::ranges::contains(illegible, node.id)) {
                continue;
            }
            const auto bare = mv::FramebufferView::createPacked(noData, screen.surfaceWidth, screen.surfaceHeight);
            const auto beneath = std::ranges::find(underCharts, node.id, [](const auto& entry) { return entry.first; });
            const auto under   = beneath != underCharts.end() ? std::optional{mv::FramebufferView::createPacked(beneath->second, screen.surfaceWidth, screen.surfaceHeight)}
                                                              : std::nullopt;
            auto       wrong   = bare.has_value() && under.has_value() && under->has_value() ? chartMismatch(**under, *bare, *framebuffer, node, series, theme)
                                                                                             : std::optional<std::string>{"it cannot be measured"};
            if (!wrong.has_value() && bare.has_value()) {
                if (const auto trend = trendMismatch(*bare, *framebuffer, node, history, theme); trend.has_value()) {
                    illegible.push_back(node.id);
                    report(result.diagnostics, packagePath, "VUI025", std::format("node '{}', scope '{}': {}", node.id, scope.name(), *trend));
                    continue;
                }
            }
            if (wrong.has_value()) {
                illegible.push_back(node.id);
                report(result.diagnostics, packagePath, "VUI015", std::format("node '{}', scope '{}': {}", node.id, scope.name(), *wrong));
            }
        }

        // A date control's headings must be in the frame as the locale's package has them (#489).
        for (const DateReference& expected : headed) {
            if (std::ranges::contains(illegible, expected.node->id)) {
                continue;
            }
            const auto reference = mv::FramebufferView::createPacked(expected.pixels, screen.surfaceWidth, screen.surfaceHeight);
            const auto wrong     = reference.has_value() ? dateMismatch(expected, *reference, *framebuffer)
                                                         : std::optional<std::string>{"it cannot be measured"};
            if (wrong.has_value()) {
                illegible.push_back(expected.node->id);
                report(result.diagnostics, packagePath, "VUI015", std::format("node '{}', scope '{}': {}", expected.node->id, scope.name(), *wrong));
            }
        }

        // A table's cells must be where the compiled screen puts them on its first and last page, and
        // each data-quality mark must show inside its own cell (#492).
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            const auto* table = std::get_if<mdux::medui::TableSpec>(&node.payload);
            if (table == nullptr || std::ranges::contains(illegible, node.id)) {
                continue;
            }
            const double required = std::max(contrastMinimumOf(result, node.id) / 100.0, options.minContrast);
            if (const auto wrong = tableMismatch(tableFrames, screen, node, theme, required); wrong.has_value()) {
                illegible.push_back(node.id);
                report(result.diagnostics, packagePath, "VUI015", std::format("node '{}', scope '{}': {}", node.id, scope.name(), *wrong));
            }
        }

        // A scale's numbers are text with no key either: each must be in the frame as the scale draws it,
        // in a colour that meets the minimum against what is beneath.
        for (const auto& [node, reference] : numbered) {
            if (std::ranges::contains(illegible, node->id)) {
                continue;
            }
            std::vector<std::pair<mdux::medui::NodeRect, std::string_view>> numbers;
            std::string_view                                               token;
            bool                                                          onOwnField = false;
            if (const auto* scale = std::get_if<mdux::medui::ScaleSpec>(&node->payload); scale != nullptr) {
                token = scale->colorToken;
                for (const mdux::medui::ScaleTick& tick : scale->ticks) {
                    numbers.emplace_back(tick.label, tick.pattern);
                }
            } else if (const auto* message = std::get_if<mdux::medui::MessageSpec>(&node->payload); message != nullptr) {
                token = message->colorToken;
                numbers.emplace_back(node->bounds, message->textKey);
            } else if (const auto* reading = std::get_if<mdux::medui::NumericDisplaySpec>(&node->payload); reading != nullptr) {
                token      = reading->colorToken;
                onOwnField = true;
                numbers.emplace_back(node->bounds, reading->templateId);
            } else if (std::holds_alternative<mdux::medui::ClockSpec>(node->payload)) {
                token = samples.clockColor;
                numbers.emplace_back(node->bounds, node->id);
            } else if (const auto* duration = std::get_if<mdux::medui::DurationSpec>(&node->payload); duration != nullptr) {
                token      = duration->colorToken;
                onOwnField = true;
                // The digits' own cell: the marks beside them are ink too, and must not stand in for a digit.
                numbers.emplace_back(mdux::medui::durationLayout(node->bounds, static_cast<std::int32_t>(binding->text().fontAt(0)->pixelSize)).digits,
                                     mdux::medui::rendering(duration->format));
            } else if (const auto* chart = std::get_if<mdux::medui::ChartSpec>(&node->payload); chart != nullptr) {
                token = chart->axisColorToken;
                for (const auto ticks : {chart->xTicks, chart->yTicks}) {
                    for (const mdux::medui::ChartTick& tick : ticks) {
                        numbers.emplace_back(tick.label, tick.pattern);
                    }
                }
            }
            const auto  colour = theme.resolve(token);
            const auto  drawn  = mv::FramebufferView::createPacked(reference, screen.surfaceWidth, screen.surfaceHeight);
            if (!colour.has_value() || !drawn.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "scale '" + std::string{node->id} + "' cannot be measured");
                return result;
            }
            const mdux::core::ColorRgba8 ink       = mdux::medui::quantise(*colour);
            bool                         repainted = false;
            bool                         inked     = true;
            for (const auto& [label, pattern] : numbers) {
                if (pattern.empty()) {
                    continue;
                }
                std::size_t solid = 0;
                for (mdux::core::Px y = label.y; y < label.y + label.height; ++y) {
                    for (mdux::core::Px x = label.x; x < label.x + label.width; ++x) {
                        const auto expected = drawn->pixelAt(x, y);
                        repainted           = repainted || framebuffer->pixelAt(x, y) != expected;
                        solid               += expected == std::optional{ink} ? 1U : 0U;
                    }
                }
                inked = inked && solid > 0;
            }
            const double required = std::max(contrastMinimumOf(result, node->id) / 100.0, options.minContrast);
            mdux::core::ColorRgba8 ground = groundFor(screen, *node, theme);
            if (onOwnField) {
                // A reading's digits lie on its own dimmed field, as the compiler's contrast walk has it.
                mdux::core::ColorRgba8 field = ink;
                field.a                      = mdux::medui::quantise((static_cast<float>(ink.a) / 255.0F) * mdux::medui::boundFieldCoverage);
                ground                       = mv::blend(ground, field, 255);
            }
            const double ratio = inked ? mdux::medui::inkContrast(ink, ground) : 1.0;
            if (repainted || ratio < required) {
                illegible.push_back(node->id);
                report(result.diagnostics,
                       packagePath,
                       "VUI013",
                       repainted ? std::format("node '{}', scope '{}': its text is not as the component draws it in the rendered frame, so it was painted over",
                                               node->id,
                                               scope.name())
                                 : std::format("node '{}', scope '{}': its text measures {}:1 against the ground, below the declared minimum {}:1",
                                               node->id,
                                               scope.name(),
                                               hundredths(ratio),
                                               hundredths(required)));
            }
        }

        // A range control's number and unit are text with no key, so no text target covers them: each
        // readout must be in the frame exactly as the control draws it, in an ink that meets the minimum.
        for (const auto& [node, reference] : alone) {
            if (std::ranges::contains(illegible, node->id)) {
                continue;
            }
            const auto* const limit = std::get_if<mdux::medui::LimitSpec>(&node->payload);
            std::vector<mdux::medui::NodeRect> boxes;
            std::string_view                   token;
            if (limit != nullptr) {
                token = limit->colorToken;
                boxes = {mdux::medui::limitValue(*limit, node->bounds, mdux::medui::LimitSide::Low),
                         mdux::medui::limitValue(*limit, node->bounds, mdux::medui::LimitSide::High)};
            } else {
                const auto& range = std::get<mdux::medui::RangeSpec>(node->payload);
                token             = range.colorToken;
                const std::size_t readouts = range.kind == mdux::medui::RangeKind::Stepper ? 1U : mdux::medui::rangeParts(range.kind);
                for (std::size_t part = 0; part < readouts; ++part) {
                    boxes.push_back(mdux::medui::rangeReadout(range, node->bounds, part));
                }
            }
            const auto  face  = theme.resolve(token);
            const auto  ink   = face.has_value() ? theme.inkOnFace(mdux::medui::quantise(*face)) : theme.inkOnFace({});
            const auto  drawn = mv::FramebufferView::createPacked(reference, screen.surfaceWidth, screen.surfaceHeight);
            if (!face.has_value() || !ink.has_value() || !drawn.has_value()) {
                report(result.diagnostics, packagePath, "VUI008", "range control '" + std::string{node->id} + "' cannot be measured");
                return result;
            }
            bool repainted = false;
            bool inked     = true;
            for (const mdux::medui::NodeRect& box : boxes) {
                std::size_t solid = 0;
                for (mdux::core::Px y = box.y; y < box.y + box.height; ++y) {
                    for (mdux::core::Px x = box.x; x < box.x + box.width; ++x) {
                        const auto expected = drawn->pixelAt(x, y);
                        repainted           = repainted || framebuffer->pixelAt(x, y) != expected;
                        solid               += expected == std::optional{*ink} ? 1U : 0U;
                    }
                }
                inked = inked && solid > 0;
            }
            const double required = std::max(contrastMinimumOf(result, node->id) / 100.0, options.minContrast);
            const double ratio    = inked ? mdux::medui::inkContrast(*ink, mdux::medui::quantise(*face)) : 1.0;
            if (repainted || ratio < required) {
                illegible.push_back(node->id);
                report(result.diagnostics,
                       packagePath,
                       "VUI013",
                       repainted ? std::format("node '{}', scope '{}': its value is not as the control draws it in the rendered frame, so it was painted over",
                                               node->id,
                                               scope.name())
                                 : std::format("node '{}', scope '{}': the value measures {}:1 against its face, below the declared minimum {}:1",
                                               node->id,
                                               scope.name(),
                                               hundredths(ratio),
                                               hundredths(required)));
            }
        }

        // Written here rather than after the loop, because `pixels` is the target's own storage and
        // the next scope's render overwrites it. A run that failed in three locales needs the frame
        // that failed in each, not three copies of the last one.
        // Before the diff image and under the same "pixels is the target's own storage" rule: the
        // next scope's render overwrites it, so a run over three locales needs each frame written
        // while it is still the frame.
        if (!options.frameImageDirectory.empty()) {
            writeFrameImage(result,
                            options.frameImageDirectory,
                            screen.id,
                            scope.name(),
                            *pixels,
                            static_cast<std::uint32_t>(screen.surfaceWidth),
                            static_cast<std::uint32_t>(screen.surfaceHeight));
        }
        if (!options.diffImageDirectory.empty()) {
            writeDiffImage(result,
                           options.diffImageDirectory,
                           screen.id,
                           scope.name(),
                           *pixels,
                           // Non-negative by `ScreenPackage::validate()`, which refuses a surface
                           // that is not, and by `FramebufferView::createPacked()` above.
                           static_cast<std::uint32_t>(screen.surfaceWidth),
                           static_cast<std::uint32_t>(screen.surfaceHeight),
                           std::span{result.outcomes}.subspan(scopeOutcomeBase));
        }

        scopeNames.push_back(hasText ? std::string_view{locale->locale} : mv::localeFreeScopeName);
        if (cases.empty()) {
            continue;
        }
        // The state matrix (#455), against this scope's unmarked frame. Copied first: the target's
        // storage is overwritten by the next render.
        const std::vector<mdux::core::ColorRgba8> unmarked{pixels->begin(), pixels->end()};
        const auto unmarkedFrame = mv::FramebufferView::createPacked(unmarked, screen.surfaceWidth, screen.surfaceHeight);
        // The motion obligations (#531, ADR-058), against this scope's unmarked frame.
        {
            using Frame = std::vector<mdux::core::ColorRgba8>;
            // `nullopt` is a run that could not be made; an empty frame is the runtime refusing the screen.
            const auto motionFrame = [&](const mdux::medui::TableBinding&     tables,
                                         const mdux::medui::SelectionBinding& selections,
                                         const mdux::medui::MotionView&       motion) -> std::optional<Frame> {
                drawList->reset();
                const auto drawn = renderShown(frameScreen,
                                                       *drawList,
                                                       hasText ? *binding : mdux::medui::LocaleBinding{},
                                                       imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{},
                                                       {}, {}, {}, {}, {}, theme, {}, {}, {}, selections, {}, {}, tables, {}, {}, motion);
                if (!drawn.has_value()) {
                    return Frame{};
                }
                Recording again{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &again);
                if (again.error.has_value() || !read.has_value()) {
                    report(result.diagnostics,
                           packagePath,
                           "VUI008",
                           "motion render/readback failed: "
                               + std::string{again.error.has_value() ? mdux::render::describe(*again.error) : mdux::render::describe(read.error())});
                    return std::nullopt;
                }
                ++result.motionRenderCount;
                return Frame{read->begin(), read->end()};
            };
            const auto failed = [&](std::string_view node, std::string_view what) {
                report(result.diagnostics,
                       packagePath,
                       "VUI018",
                       std::format("node '{}', scope '{}': {}", node, scope.name(), what));
            };
            for (const mdux::medui::CompiledNode& node : screen.nodes) {
                // Whether two frames agree on every pixel inside the node, or outside every rectangle `excluded` names.
                const auto within = [&](const mdux::medui::NodeRect& rect, std::size_t index) {
                    const auto x = static_cast<std::int64_t>(index % static_cast<std::size_t>(screen.surfaceWidth));
                    const auto y = static_cast<std::int64_t>(index / static_cast<std::size_t>(screen.surfaceWidth));
                    return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
                };
                const auto sameInside = [&](const Frame& left, const Frame& right) {
                    for (std::size_t index = 0; index < left.size() && index < right.size(); ++index) {
                        if (within(node.bounds, index) && left[index] != right[index]) {
                            return false;
                        }
                    }
                    return left.size() == right.size();
                };
                const auto sameOutside = [&](const Frame& left, const Frame& right) {
                    for (std::size_t index = 0; index < left.size() && index < right.size(); ++index) {
                        if (!within(node.bounds, index) && left[index] != right[index]) {
                            return false;
                        }
                    }
                    return left.size() == right.size();
                };
                // The same, with the other periodic faces left out: time advances for every one of them at once.
                const auto sameAwayFromFaces = [&](const Frame& left, const Frame& right) {
                    for (std::size_t index = 0; index < left.size() && index < right.size(); ++index) {
                        const bool onFace = std::ranges::any_of(screen.nodes, [&](const mdux::medui::CompiledNode& other) {
                            const auto* face = std::get_if<mdux::medui::ActivityIndicatorSpec>(&other.payload);
                            return face != nullptr && face->periodMs != 0 && within(other.bounds, index);
                        });
                        if (!onFace && left[index] != right[index]) {
                            return false;
                        }
                    }
                    return left.size() == right.size();
                };
                if (const auto* activity = std::get_if<mdux::medui::ActivityIndicatorSpec>(&node.payload); activity != nullptr && activity->periodMs != 0) {
                    const auto base   = motionFrame({}, {}, {});
                    const auto turned = motionFrame({}, {}, {.nowMs = activity->periodMs / 2U});
                    const auto still  = motionFrame({}, {}, {.nowMs = activity->periodMs / 2U, .reducedMotion = true});
                    const auto whole  = motionFrame({}, {}, {.nowMs = activity->periodMs});
                    if (!base || !turned || !still || !whole) {
                        return result;
                    }
                    if (turned->empty() || sameInside(*turned, *base) || !sameAwayFromFaces(*turned, *base)) {
                        failed(node.id, "half a period does not turn the face inside its rectangle and nothing else");
                    }
                    if (*still != *base) {
                        failed(node.id, "reduced motion does not draw the still face");
                    }
                    if (whole->empty() || !sameInside(*whole, *base) || !sameAwayFromFaces(*whole, *base)) {
                        failed(node.id, "a whole period does not return to the first phase");
                    }
                    continue;
                }
                const auto spec = mdux::medui::transitionOf(screen, node.id);
                if (!spec.has_value() || !hasText) {
                    continue;
                }
                // The page arrived at is the last one, and the page left the first. Only this node changes page.
                const TableData left    = tableData(screen, {.last = false});
                TableData       arrived = tableData(screen, {.last = false});
                const TableData lastPages = tableData(screen, {.last = true});
                for (std::size_t index = 0; index < arrived.slots.size() && index < lastPages.slots.size(); ++index) {
                    if (arrived.slots[index].nodeId == node.id) {
                        arrived.slots[index].first = lastPages.slots[index].first;
                    }
                }
                std::vector<mdux::medui::SelectionSlot> leftEntries;
                std::vector<mdux::medui::SelectionSlot> arrivedEntries;
                if (const auto* selection = std::get_if<mdux::medui::SelectionSpec>(&node.payload); selection != nullptr) {
                    const std::size_t page  = std::max<std::size_t>(selection->visibleRows, 1U);
                    const std::size_t count = selection->keys.size();
                    leftEntries.push_back({.nodeId = node.id});  // nothing chosen: valid in either mode
                    arrivedEntries.push_back(
                        {.nodeId = node.id, .first = static_cast<std::uint32_t>(count > 0 ? (count - 1U) / page * page : 0U)});
                }
                const auto tablesLeft      = mdux::medui::TableBinding::create(screen, left.slots);
                const auto tablesArrived   = mdux::medui::TableBinding::create(screen, arrived.slots);
                const auto entriesLeft     = mdux::medui::SelectionBinding::create(screen, leftEntries);
                const auto entriesArrived  = mdux::medui::SelectionBinding::create(screen, arrivedEntries);
                if (!tablesLeft || !tablesArrived || !entriesLeft || !entriesArrived) {
                    failed(node.id, "its pages cannot be bound");
                    continue;
                }
                const std::array<mdux::medui::ActiveTransition, 1> active{mdux::medui::ActiveTransition{.nodeId = node.id}};
                const auto at = [&](std::uint64_t now, bool reduced) {
                    return motionFrame(*tablesArrived, *entriesArrived, {.nowMs = now, .reducedMotion = reduced, .transitions = active});
                };
                // The settled screen at the same instant, so a periodic node elsewhere is in the same phase.
                const auto settled = [&](const auto& tables, const auto& entries, std::uint64_t now) {
                    return motionFrame(tables, entries, {.nowMs = now});
                };
                const std::uint64_t half    = spec->durationMs / 2U;
                const auto          before  = settled(*tablesLeft, *entriesLeft, 0);
                const auto          after   = settled(*tablesArrived, *entriesArrived, 0);
                const auto          midway  = settled(*tablesArrived, *entriesArrived, half);
                const auto          done    = settled(*tablesArrived, *entriesArrived, spec->durationMs);
                const auto          still   = motionFrame(*tablesArrived, *entriesArrived, {.reducedMotion = true});
                const auto          start   = at(0, false);
                const auto          middle  = at(half, false);
                const auto          end     = at(spec->durationMs, false);
                const auto          reduced = at(0, true);
                if (!before || !after || !midway || !done || !still || !start || !middle || !end || !reduced) {
                    return result;
                }
                if (after->empty()) {
                    failed(node.id, "the runtime refuses the page arrived at");
                    continue;
                }
                // A pager with one page, or two that draw alike, has nothing a fade could be told apart by.
                const bool distinct = *before != *after;
                if (*start != *before) {
                    failed(node.id, "the first phase of its transition is not the page left");
                }
                if (middle->empty() || (distinct && *middle == *midway) || !sameOutside(*middle, *midway)) {
                    failed(node.id, "the middle of its transition is not a fade of its own rectangle alone");
                }
                if (*end != *done) {
                    failed(node.id, "the end of its transition is not the page arrived at");
                }
                if (*reduced != *still) {
                    failed(node.id, "reduced motion does not change the page at once");
                }
            }
        }
        // The alarm presentation obligations (#537, ADR-062): every priority, flash phase and message of every
        // AlarmBanner and AlarmList, over injected time, against the same instant's frame without alarms.
        {
            using Frame = std::vector<mdux::core::ColorRgba8>;
            const auto alarmFrame = [&](const mdux::medui::AlarmBinding& alarms, const mdux::medui::MotionView& motion) -> std::optional<Frame> {
                drawList->reset();
                const auto drawn = renderShown(frameScreen,
                                                       *drawList,
                                                       hasText ? *binding : mdux::medui::LocaleBinding{},
                                                       imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{},
                                                       {}, {}, {}, {}, {}, theme, {}, {}, {}, {}, {}, {}, {}, {}, {}, motion, alarms);
                if (!drawn.has_value()) {
                    return Frame{};
                }
                Recording again{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &again);
                if (again.error.has_value() || !read.has_value()) {
                    report(result.diagnostics,
                           packagePath,
                           "VUI008",
                           "alarm render/readback failed: "
                               + std::string{again.error.has_value() ? mdux::render::describe(*again.error) : mdux::render::describe(read.error())});
                    return std::nullopt;
                }
                ++result.motionRenderCount;
                return Frame{read->begin(), read->end()};
            };
            for (const mdux::medui::CompiledNode& node : screen.nodes) {
                const auto* spec = std::get_if<mdux::medui::AlarmSpec>(&node.payload);
                if (spec == nullptr) {
                    continue;
                }
                const auto failed = [&](std::string_view what) {
                    report(result.diagnostics, packagePath, "VUI021", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
                };
                const auto pixelAt = [&](const Frame& shot, std::int32_t x, std::int32_t y) {
                    return shot[static_cast<std::size_t>(y) * static_cast<std::size_t>(screen.surfaceWidth) + static_cast<std::size_t>(x)];
                };
                const auto near = [](mdux::core::ColorRgba8 a, mdux::core::ColorRgba8 b) {
                    const auto close = [](std::uint8_t x, std::uint8_t y) { return x > y ? x - y <= 2 : y - x <= 2; };
                    return close(a.r, b.r) && close(a.g, b.g) && close(a.b, b.b);
                };
                // Whether any pixel of `rect` differs between the frames, and whether any outside it does.
                const auto differs = [&](const Frame& left, const Frame& right, const mdux::medui::NodeRect& rect, bool inside) {
                    for (std::size_t index = 0; index < left.size() && index < right.size(); ++index) {
                        const auto x  = static_cast<std::int64_t>(index % static_cast<std::size_t>(screen.surfaceWidth));
                        const auto y  = static_cast<std::int64_t>(index / static_cast<std::size_t>(screen.surfaceWidth));
                        const bool in = x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
                        if (in == inside && left[index] != right[index]) {
                            return true;
                        }
                    }
                    return left.size() != right.size();
                };
                struct Seen {
                    Frame with;
                    Frame without;
                };
                const auto present = [&](std::span<const mdux::medui::AlarmEntry> entries, std::uint64_t now, bool reduced) -> std::optional<Seen> {
                    const std::array<mdux::medui::AlarmSlot, 1> slot{mdux::medui::AlarmSlot{.nodeId = node.id, .entries = entries}};
                    const auto                                  held = mdux::medui::AlarmBinding::create(screen, slot);
                    if (!held.has_value()) {
                        failed(std::format("the alarms cannot be bound: {}", mdux::medui::describe(held.error())));
                        return std::nullopt;
                    }
                    const mdux::medui::MotionView motion{.nowMs = now, .reducedMotion = reduced};
                    auto                          with    = alarmFrame(*held, motion);
                    auto                          without = alarmFrame({}, motion);
                    if (!with || !without) {
                        return std::nullopt;
                    }
                    if (with->empty() || without->empty()) {
                        failed("the runtime refuses the frame");
                        return std::nullopt;
                    }
                    if (differs(*with, *without, node.bounds, false)) {
                        failed("it changes pixels outside its rectangle");
                    }
                    return Seen{.with = std::move(*with), .without = std::move(*without)};
                };

                const auto none = present({}, 0, false);
                if (!none) {
                    return result;
                }
                if (!differs(none->with, none->without, node.bounds, true)) {
                    failed("an empty region draws nothing, so it cannot be told from a region that is not bound");
                }
                const mdux::medui::NodeRect row     = mdux::medui::alarmRow(*spec, node.bounds, 0);
                const mdux::medui::NodeRect mark    = mdux::medui::alarmMark(row);
                const mdux::medui::NodeRect word    = mdux::medui::facing(node, mdux::medui::alarmWord(row));
                const mdux::medui::NodeRect message = mdux::medui::facing(node, mdux::medui::alarmMessage(row));
                const auto                  ink     = theme.resolve(mdux::medui::faceBorderToken);
                if (!ink.has_value()) {
                    failed("the theme has no ink");
                    continue;
                }
                std::vector<Frame> shownByPriority;
                for (const mdux::medui::AlarmPriority priority : mdux::medui::alarmPriorities) {
                    const std::array<mdux::medui::AlarmEntry, 1> fresh{mdux::medui::AlarmEntry{.priority = priority, .message = 0, .acknowledged = false}};
                    const std::array<mdux::medui::AlarmEntry, 1> acked{mdux::medui::AlarmEntry{.priority = priority, .message = 0, .acknowledged = true}};
                    const std::uint32_t period = mdux::medui::alarmFlashPeriodMs(priority);
                    const std::uint64_t later  = period / 2U;
                    const auto          lit     = present(fresh, 0, false);
                    const auto          dim    = present(fresh, later, false);
                    const auto          still  = present(fresh, later, true);
                    const auto          whole  = present(fresh, period, false);
                    const auto          held   = present(acked, 0, false);
                    const auto          heldOn = present(acked, later, false);
                    if (!lit || !dim || !still || !whole || !held || !heldOn) {
                        return result;
                    }
                    const std::string name{mdux::medui::toWire(priority)};
                    if (period != 0 && !differs(lit->with, dim->with, node.bounds, true)) {
                        failed(name + ": half a period does not change the flashing mark");
                    }
                    if (period == 0 && differs(lit->with, dim->with, node.bounds, true)) {
                        failed(name + ": a steady mark changes with time");
                    }
                    if (differs(still->with, dim->with, node.bounds, true)) {
                        failed(name + ": reduced motion changes the alarm presentation");
                    }
                    if (differs(whole->with, lit->with, node.bounds, true)) {
                        failed(name + ": a whole period does not return to the first phase");
                    }
                    if (differs(held->with, heldOn->with, node.bounds, true) || !differs(held->with, lit->with, node.bounds, true)) {
                        failed(name + ": an acknowledged alarm flashes or looks as an unacknowledged one");
                    }
                    for (const mdux::medui::NodeRect& area : {word, message}) {
                        if (!differs(lit->with, lit->without, area, true)) {
                            failed(name + ": its word or message is not drawn");
                        }
                    }
                    // The shape, pixel by pixel: each bar and the gap beside it, filled and outlined.
                    const auto colour = theme.resolve(mdux::medui::alarmColorToken(priority));
                    const auto onFace = colour.has_value() ? theme.inkOnFace(mdux::medui::quantise(*colour)) : theme.inkOnFace(theme.ground());
                    if (!colour.has_value() || !onFace.has_value()) {
                        failed(name + ": the theme has no colour for it");
                        continue;
                    }
                    for (std::size_t bar = 0; bar < static_cast<std::size_t>(mdux::medui::alarmBars(priority)); ++bar) {
                        const mdux::medui::NodeRect at = mdux::medui::facing(node, mdux::medui::alarmBar(mark, priority, bar));
                        const std::int32_t          x  = at.x + at.width / 2;
                        const std::int32_t          y  = at.y + at.height / 2;
                        if (!near(pixelAt(lit->with, x, y), *onFace) || !near(pixelAt(held->with, x, y), mdux::medui::quantise(*ink))) {
                            failed(std::format("{}: bar {} is not drawn where its shape puts it", name, bar + 1));
                        }
                        const std::int32_t gap = at.x + at.width + at.width / 2;
                        if (!near(pixelAt(lit->with, gap, y), mdux::medui::quantise(*colour))) {
                            failed(std::format("{}: no gap follows bar {}", name, bar + 1));
                        }
                    }
                    shownByPriority.push_back(lit->with);
                }
                for (std::size_t later = 1; later < shownByPriority.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (!differs(shownByPriority[earlier], shownByPriority[later], node.bounds, true)) {
                            failed("two priorities draw the same frame");
                        }
                    }
                }
                // Every message of the closed list, and every row filled.
                for (std::size_t index = 0; index < spec->messageKeys.size(); ++index) {
                    const std::array<mdux::medui::AlarmEntry, 1> one{mdux::medui::AlarmEntry{
                        .priority = mdux::medui::AlarmPriority::High, .message = static_cast<std::uint16_t>(index), .acknowledged = false}};
                    const auto shown = present(one, 0, false);
                    if (!shown) {
                        return result;
                    }
                    if (!differs(shown->with, shown->without, message, true)) {
                        failed(std::format("message {} is not drawn", spec->messageKeys[index]));
                    }
                }
                std::vector<mdux::medui::AlarmEntry> full(spec->maxRows, mdux::medui::AlarmEntry{.priority = mdux::medui::AlarmPriority::High});
                const auto                           filled = present(full, 0, false);
                if (!filled) {
                    return result;
                }
                for (std::size_t index = 0; index < full.size(); ++index) {
                    const mdux::medui::NodeRect each = mdux::medui::alarmRow(*spec, node.bounds, index);
                    if (!differs(filled->with, filled->without, mdux::medui::facing(node, mdux::medui::alarmMark(each)), true)
                        || !differs(filled->with, filled->without, mdux::medui::facing(node, mdux::medui::alarmMessage(each)), true)) {
                        failed(std::format("row {} is not drawn when every row is filled", index + 1));
                    }
                }
            }
        }
        // The swept waveform obligations (#543, ADR-078): the calibrated grid where the declared calibration and
        // panel pitch put it, the erase bar at several injected times, a hole left a hole, and a frozen channel
        // held and said to be frozen. A waveform draws with its words, so a locale-free scope has none.
        if (hasText) {
            using Frame = std::vector<mdux::core::ColorRgba8>;
            const auto sweepFrame = [&](const mdux::medui::LocaleBinding& text, const mdux::medui::SweepBinding& sweeps, std::uint64_t nowMs)
                -> std::optional<Frame> {
                drawList->reset();
                const auto drawn = renderShown(frameScreen,
                                               *drawList,
                                               text,
                                               imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{},
                                               {}, {}, {}, {}, {}, theme, {}, {}, {}, {}, {}, {}, {}, {}, {}, {.nowMs = nowMs}, {}, {}, {}, {}, {}, {}, {}, {},
                                               sweeps);
                if (!drawn.has_value()) {
                    return Frame{};
                }
                Recording again{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &again);
                if (again.error.has_value() || !read.has_value()) {
                    report(result.diagnostics,
                           packagePath,
                           "VUI008",
                           "waveform render/readback failed: "
                               + std::string{again.error.has_value() ? mdux::render::describe(*again.error) : mdux::render::describe(read.error())});
                    return std::nullopt;
                }
                ++result.motionRenderCount;
                return Frame{read->begin(), read->end()};
            };
            for (const mdux::medui::CompiledNode& node : screen.nodes) {
                const auto* spec = std::get_if<mdux::medui::SweepSpec>(&node.payload);
                if (spec == nullptr) {
                    continue;
                }
                const auto failed = [&](std::string_view what) {
                    report(result.diagnostics, packagePath, "VUI024", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
                };
                const auto width = static_cast<std::size_t>(screen.surfaceWidth);
                const auto at    = [width](const Frame& shot, std::int32_t x, std::int32_t y) {
                    return shot[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)];
                };
                const auto differs = [&](const Frame& left, const Frame& right, const mdux::medui::NodeRect& rect) {
                    for (std::int32_t y = rect.y; y < rect.y + rect.height; ++y) {
                        for (std::int32_t x = rect.x; x < rect.x + rect.width; ++x) {
                            if (at(left, x, y) != at(right, x, y)) {
                                return true;
                            }
                        }
                    }
                    return false;
                };
                const bool          calibrated = spec->grid == mdux::medui::WaveformGrid::Calibrated;
                const std::uint64_t sweepUs    = std::uint64_t{spec->sweepMs} * 1000U;

                const auto bare = sweepFrame({}, {}, 0);
                const auto idle = sweepFrame(*binding, {}, 0);
                if (!bare || !idle) {
                    return result;
                }
                if (bare->empty() || idle->empty()) {
                    failed("the runtime refuses the frame");
                    continue;
                }
                for (std::size_t channel = 0; channel < spec->streamSources.size(); ++channel) {
                    const mdux::medui::SweepBand band    = mdux::medui::sweepBand(*spec, node.bounds, channel);
                    const mdux::medui::NodeRect  plot    = band.plot;
                    const std::int32_t           baseRow = plot.y + plot.height - 1;
                    // The grid lines, computed here from the calibration rather than asked of the runtime: line k is
                    // k squares of squareMm millimetres at the panel's pitch from the left edge and the bottom row.
                    std::vector<bool> column(static_cast<std::size_t>(plot.width), false);
                    std::vector<bool> row(static_cast<std::size_t>(plot.height), false);
                    if (calibrated) {
                        const double square = static_cast<double>(spec->squareMm) * 1000.0 / static_cast<double>(spec->pixelPitchUm);
                        for (std::vector<bool>* axis : {&column, &row}) {
                            for (std::size_t k = 0;; ++k) {
                                const auto line = static_cast<std::size_t>(std::floor(static_cast<double>(k) * square + 0.5));
                                if (line >= axis->size()) {
                                    break;
                                }
                                (*axis)[line] = true;
                            }
                        }
                    }
                    const auto probeRow = static_cast<std::int32_t>(std::ranges::find(row, false) - row.begin());
                    const auto probeX   = static_cast<std::int32_t>(std::ranges::find(column, false) - column.begin());
                    for (std::int32_t x = 0; x < plot.width; ++x) {
                        const bool inked = at(*idle, plot.x + x, baseRow - probeRow) != at(*bare, plot.x + x, baseRow - probeRow);
                        if (inked != column[static_cast<std::size_t>(x)]) {
                            failed(std::format("channel {}: column {} {} a grid line the declared calibration {}",
                                               channel,
                                               x,
                                               inked ? "holds" : "lacks",
                                               inked ? "does not put there" : "puts there"));
                            break;
                        }
                    }
                    for (std::int32_t y = 0; y < plot.height; ++y) {
                        const bool inked = at(*idle, plot.x + probeX, baseRow - y) != at(*bare, plot.x + probeX, baseRow - y);
                        if (inked != row[static_cast<std::size_t>(y)]) {
                            failed(std::format("channel {}: row {} above the base {} a grid line the declared calibration {}",
                                               channel,
                                               y,
                                               inked ? "holds" : "lacks",
                                               inked ? "does not put there" : "puts there"));
                            break;
                        }
                    }

                    // A level trace through the middle of the plot, sampled twice a column.
                    const std::int64_t  columns = plot.width;
                    const std::uint64_t period  = std::max<std::uint64_t>(sweepUs / (2U * static_cast<std::uint64_t>(columns)), sweepUs / 8000U);
                    float               low     = 0.0F;
                    float               high    = 1.0F;
                    float               middle  = 0.5F;
                    if (calibrated) {
                        double unit = 1.0;
                        for (std::uint8_t digit = 0; digit < spec->fractionDigits; ++digit) {
                            unit *= 10.0;
                        }
                        const double squares = static_cast<double>(plot.height) / 2.0 * static_cast<double>(spec->pixelPitchUm)
                                               / (static_cast<double>(spec->squareMm) * 1000.0);
                        middle = static_cast<float>((static_cast<double>(spec->amplitudeMin) + squares * static_cast<double>(spec->gridAmplitude)) / unit);
                    }
                    struct Swept {
                        std::vector<mdux::medui::TimedSample> samples;
                        Frame                                 picture;
                    };
                    // The samples of one sweep up to `nowUs`, without those of [holeFrom, holeTo).
                    const auto present = [&](std::uint64_t nowUs,
                                             std::uint64_t frameMs,
                                             std::optional<std::uint64_t> frozen,
                                             std::uint64_t holeFrom = 0,
                                             std::uint64_t holeTo   = 0) -> std::optional<Swept> {
                        Swept shown;
                        for (std::uint64_t age = sweepUs - sweepUs % period;; age -= period) {
                            const std::uint64_t t = nowUs - age;
                            if (t < holeFrom || t >= holeTo) {
                                shown.samples.push_back({.atUs = t, .value = middle});
                            }
                            if (age == 0) {
                                break;
                            }
                        }
                        const mdux::medui::TimedRing  ring{shown.samples, 0, shown.samples.size()};
                        mdux::medui::SweepSlot        slot{.streamSource = spec->streamSources[channel],
                                                           .ring         = &ring,
                                                           .periodUs     = static_cast<std::uint32_t>(period),
                                                           .frozenAtUs   = frozen};
                        if (calibrated) {
                            slot.unit = spec->unitId;
                        } else {
                            slot.range = mdux::medui::SweepRange{low, high};
                        }
                        const std::array<mdux::medui::SweepSlot, 1> slots{slot};
                        const auto                                  held = mdux::medui::SweepBinding::create(screen, slots);
                        if (!held.has_value()) {
                            failed(std::format("the channel cannot be bound: {}", mdux::medui::describe(held.error())));
                            return std::nullopt;
                        }
                        auto drawn = sweepFrame(*binding, *held, frameMs);
                        if (!drawn) {
                            return std::nullopt;
                        }
                        if (drawn->empty()) {
                            failed("the runtime refuses the frame");
                            return std::nullopt;
                        }
                        shown.picture = std::move(*drawn);
                        return shown;
                    };
                    // Where the write position is at an instant, computed from the calibration (or the node's width).
                    const auto headAt = [&](std::uint64_t timeUs) {
                        const std::uint64_t within = timeUs % sweepUs;
                        const std::uint64_t written =
                            calibrated ? static_cast<std::uint64_t>(std::floor(static_cast<double>(within) / (static_cast<double>(spec->gridTimeMs) * 1000.0)
                                                                                   * static_cast<double>(spec->squareMm) * 1000.0
                                                                                   / static_cast<double>(spec->pixelPitchUm)
                                                                               + 0.5))
                                       : within * static_cast<std::uint64_t>(columns) / sweepUs;
                        return static_cast<std::int64_t>(std::min<std::uint64_t>(written, static_cast<std::uint64_t>(columns) - 1U));
                    };
                    const auto tracedColumn = [&](const Frame& traced, std::int64_t x) {
                        return differs(traced, *idle, {.x = plot.x + static_cast<std::int32_t>(x), .y = plot.y, .width = 1, .height = plot.height});
                    };
                    // The bar is blank, and every column past it is traced, the previous sweep's included.
                    const auto barred = [&](const Frame& traced, std::int64_t head, std::string_view when) {
                        for (std::int64_t ahead = 0; ahead < columns; ++ahead) {
                            const bool inBar = ahead >= 1 && ahead <= spec->eraseBar;
                            if (tracedColumn(traced, (head + ahead) % columns) == inBar) {
                                failed(std::format("channel {}, {}: column {} {} ahead of the write position {} the trace",
                                                   channel,
                                                   when,
                                                   (head + ahead) % columns,
                                                   ahead,
                                                   inBar ? "inside the erase bar holds" : "outside the erase bar lacks"));
                                return;
                            }
                        }
                    };
                    for (const std::uint64_t percent : {25U, 60U, 99U}) {
                        const std::uint64_t nowMs = 2U * spec->sweepMs + spec->sweepMs * percent / 100U;
                        const auto          shown = present(nowMs * 1000U, nowMs, std::nullopt);
                        if (!shown) {
                            return result;
                        }
                        barred(shown->picture, headAt(nowMs * 1000U), std::format("at {} ms", nowMs));
                        for (const mdux::medui::NodeRect& other :
                             {band.label, band.caption}) {
                            if (differs(shown->picture, *idle, other)) {
                                failed(std::format("channel {}: samples change its label row", channel));
                                break;
                            }
                        }
                    }

                    // A hole of an eighth of a sweep, a quarter of a sweep behind the write position, stays a hole.
                    const std::uint64_t nowMs    = 3U * std::uint64_t{spec->sweepMs} - spec->sweepMs / 4U;
                    const std::uint64_t holeTo   = nowMs * 1000U - sweepUs / 4U;
                    const std::uint64_t holeFrom = holeTo - sweepUs / 8U;
                    const auto          holed    = present(nowMs * 1000U, nowMs, std::nullopt, holeFrom, holeTo);
                    if (!holed) {
                        return result;
                    }
                    for (std::int64_t x = headAt(holeFrom) + 2; x < headAt(holeTo) - 1; ++x) {
                        if (tracedColumn(holed->picture, x)) {
                            failed(std::format("channel {}: column {} is drawn across a hole in the samples", channel, x));
                            break;
                        }
                    }

                    // Frozen: the picture holds while time passes, and says in a word and an outline that it does.
                    const std::uint64_t frozenMs = 2U * std::uint64_t{spec->sweepMs} + spec->sweepMs / 2U;
                    const auto          live     = present(frozenMs * 1000U, frozenMs, std::nullopt);
                    const auto          held     = present(frozenMs * 1000U, frozenMs, frozenMs * 1000U);
                    const auto          later    = present(frozenMs * 1000U, frozenMs + spec->sweepMs * 2U / 5U, frozenMs * 1000U);
                    if (!live || !held || !later) {
                        return result;
                    }
                    if (held->picture != later->picture) {
                        failed(std::format("channel {}: a frozen channel changes with time", channel));
                    }
                    if (!differs(held->picture, live->picture, band.frozen)) {
                        failed(std::format("channel {}: a frozen channel does not say it is frozen", channel));
                    }
                    for (const mdux::medui::NodeRect edge : {mdux::medui::NodeRect{plot.x, plot.y, plot.width, 2},
                                                             mdux::medui::NodeRect{plot.x, baseRow - 1, plot.width, 2}}) {
                        if (!differs(held->picture, live->picture, edge)) {
                            failed(std::format("channel {}: a frozen channel has no outline", channel));
                            break;
                        }
                    }
                    // Whatever the host supplies, nothing outside the node's rectangle moves.
                    for (std::size_t index = 0; index < held->picture.size() && index < idle->size(); ++index) {
                        const auto x = static_cast<std::int64_t>(index % width);
                        const auto y = static_cast<std::int64_t>(index / width);
                        if ((x < node.bounds.x || x >= node.bounds.x + node.bounds.width || y < node.bounds.y || y >= node.bounds.y + node.bounds.height)
                            && held->picture[index] != (*idle)[index]) {
                            failed(std::format("channel {}: it changes pixels outside its rectangle", channel));
                            break;
                        }
                    }
                }
            }
        }
        // The parameter tile obligations (#538, ADR-064): each part is drawn when bound and only then, every alarm
        // priority draws its own mark and word and flashes as an alarm region does, and nothing leaves the tile.
        {
            using Frame = std::vector<mdux::core::ColorRgba8>;
            const auto tileFrame = [&](const mdux::medui::ParameterBinding& parameters, const mdux::medui::MotionView& motion) -> std::optional<Frame> {
                drawList->reset();
                const auto drawn = renderShown(frameScreen,
                                                       *drawList,
                                                       hasText ? *binding : mdux::medui::LocaleBinding{},
                                                       imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{},
                                                       {}, {}, {}, {}, {}, theme, {}, {}, {}, {}, {}, {}, {}, {}, {}, motion, {}, parameters);
                if (!drawn.has_value()) {
                    return Frame{};
                }
                Recording again{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
                auto      read = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &again);
                if (again.error.has_value() || !read.has_value()) {
                    report(result.diagnostics,
                           packagePath,
                           "VUI008",
                           "parameter render/readback failed: "
                               + std::string{again.error.has_value() ? mdux::render::describe(*again.error) : mdux::render::describe(read.error())});
                    return std::nullopt;
                }
                ++result.motionRenderCount;
                return Frame{read->begin(), read->end()};
            };
            for (const mdux::medui::ParameterSlot& sample : parameterSlots) {
                const mdux::medui::CompiledNode& node = *screen.find(sample.nodeId);
                const auto failed = [&](std::string_view what) {
                    report(result.diagnostics, packagePath, "VUI022", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
                };
                const auto differs = [&](const Frame& left, const Frame& right, const mdux::medui::NodeRect& rect, bool inside) {
                    for (std::size_t index = 0; index < left.size() && index < right.size(); ++index) {
                        const auto x  = static_cast<std::int64_t>(index % static_cast<std::size_t>(screen.surfaceWidth));
                        const auto y  = static_cast<std::int64_t>(index / static_cast<std::size_t>(screen.surfaceWidth));
                        const bool in = x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
                        if (in == inside && left[index] != right[index]) {
                            return true;
                        }
                    }
                    return left.size() != right.size();
                };
                const auto present = [&](const mdux::medui::ParameterSlot& slot, std::uint64_t now, bool reduced = false) -> std::optional<Frame> {
                    const std::array<mdux::medui::ParameterSlot, 1> one{slot};
                    const auto                                      held = mdux::medui::ParameterBinding::create(screen, one);
                    if (!held.has_value()) {
                        failed(std::format("the parameter cannot be bound: {}", mdux::medui::describe(held.error())));
                        return std::nullopt;
                    }
                    auto shown = tileFrame(*held, {.nowMs = now, .reducedMotion = reduced});
                    if (shown && shown->empty()) {
                        failed("the runtime refuses the frame");
                        return std::nullopt;
                    }
                    return shown;
                };
                mdux::medui::ParameterSlot bare{.nodeId = sample.nodeId, .rendering = sample.rendering};
                const auto                 unbound = tileFrame({}, {});
                const auto                 empty   = present(bare, 0);
                mdux::medui::ParameterSlot full    = sample;
                full.alarm.reset();
                const auto all = present(full, 0);
                if (!unbound || unbound->empty() || !empty || !all) {
                    return result;
                }
                const mdux::medui::TileLayout layout = mdux::medui::parameterTileLayout(node.bounds);
                const auto at = [&node](const mdux::medui::NodeRect& rect) { return mdux::medui::facing(node, rect); };
                if (!differs(*empty, *unbound, at(layout.label), true)) {
                    failed("its label is not drawn");
                }
                if (differs(*empty, *unbound, at(layout.value), true) || differs(*empty, *unbound, at(layout.high), true)
                    || differs(*empty, *unbound, at(layout.low), true) || differs(*empty, *unbound, at(layout.word), true)) {
                    failed("an absent value, limit or alarm draws something");
                }
                for (const mdux::medui::NodeRect& area : {layout.value, layout.high, layout.low, layout.highMarker, layout.lowMarker}) {
                    if (!differs(*all, *empty, at(area), true)) {
                        failed("its value, a limit or a limit marker is not drawn");
                    }
                }
                if (differs(*all, *unbound, node.bounds, false)) {
                    failed("it changes pixels outside its rectangle");
                }
                std::vector<Frame> shownByPriority;
                for (const mdux::medui::AlarmPriority priority : mdux::medui::alarmPriorities) {
                    mdux::medui::ParameterSlot inAlarm = full;
                    inAlarm.alarm                      = priority;
                    mdux::medui::ParameterSlot seen    = inAlarm;
                    seen.acknowledged                  = true;
                    const std::uint32_t period         = mdux::medui::alarmFlashPeriodMs(priority);
                    const std::uint64_t later          = period / 2U;
                    const auto          lit            = present(inAlarm, 0);
                    const auto          dim            = present(inAlarm, later);
                    const auto          still          = present(inAlarm, later, true);
                    const auto          held           = present(seen, 0);
                    const auto          heldOn         = present(seen, later);
                    if (!lit || !dim || !still || !held || !heldOn) {
                        return result;
                    }
                    const std::string name{mdux::medui::toWire(priority)};
                    if (!differs(*lit, *all, at(layout.word), true) || !differs(*lit, *all, at(layout.mark), true)) {
                        failed(name + ": its mark or word is not drawn");
                    }
                    if ((period != 0) != differs(*lit, *dim, node.bounds, true)) {
                        failed(name + ": its flashing does not follow its period");
                    }
                    if (differs(*still, *dim, node.bounds, true)) {
                        failed(name + ": reduced motion changes the alarm presentation");
                    }
                    if (differs(*held, *heldOn, node.bounds, true) || !differs(*held, *lit, node.bounds, true)) {
                        failed(name + ": an acknowledged alarm flashes or looks as an unacknowledged one");
                    }
                    if (differs(*lit, *unbound, node.bounds, false)) {
                        failed(name + ": it changes pixels outside its rectangle");
                    }
                    shownByPriority.push_back(*lit);
                }
                for (std::size_t later = 1; later < shownByPriority.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (!differs(shownByPriority[earlier], shownByPriority[later], node.bounds, true)) {
                            failed("two priorities draw the same frame");
                        }
                    }
                }
            }
        }
        struct Marked {
            std::vector<mdux::core::ColorRgba8> pixels;  // empty when the runtime refused the state
            std::array<std::size_t, 3>          cost{};  // vertices, indices, commands
        };
        // Renders the screen with `slots` set; an empty result is the runtime refusing them, and
        // `nullopt` is a run that could not be made.
        const auto renderStates = [&](std::span<const mdux::medui::StateSlot>  slots,
                                      std::span<const mdux::medui::StatusSlot> shownSlots,
                                      const Shown&                             values,
                                      std::span<const mdux::medui::PatientSlot> identities = {}) -> std::optional<Marked> {
            const auto states = mdux::medui::StateBinding::create(screen, slots);
            const auto shown  = mdux::medui::StatusBinding::create(screen, shownSlots);
            const auto chosen = mdux::medui::ChoiceBinding::create(screen, values.choices);
            const auto ranged = mdux::medui::RangeBinding::create(screen, values.ranges);
            const auto listing = mdux::medui::SelectionBinding::create(screen, values.selections);
            const TableData heldRows  = tableData(screen, {.last = values.lastPage});
            const auto      heldPages = mdux::medui::TableBinding::create(screen, heldRows.slots);
            const auto      pairs     = limitSlots(screen, values.limit.slot);
            const auto      limits    = mdux::medui::LimitBinding::create(screen, pairs);
            const auto      timers    = mdux::medui::DurationBinding::create(screen, values.durations);
            const auto      named     = mdux::medui::PatientBinding::create(screen, identities);
            // The lock is shown locked, as the rest frame draws it, except in its own open state (#548).
            const mdux::medui::CompiledNode* const held = mdux::medui::lockNode(screen);
            const mdux::medui::LockSlot            lockSlots[]{{.nodeId = held == nullptr ? std::string_view{} : held->id, .locked = !values.lockOpen}};
            const auto locking = mdux::medui::LockBinding::create(screen, std::span{lockSlots}.first(held == nullptr ? 0U : 1U));
            if (!limits.has_value() || !timers.has_value() || !named.has_value() || !locking.has_value()) {
                return Marked{};
            }
            if (!states.has_value() || !shown.has_value() || !chosen.has_value() || !ranged.has_value() || !listing.has_value()
                || !heldPages.has_value()) {
                return Marked{};
            }
            drawList->reset();
            const auto drawn = renderShown(frameScreen,
                                                   *drawList,
                                                   hasText ? *binding : mdux::medui::LocaleBinding{},
                                                   imageBinding.has_value() ? *imageBinding : mdux::medui::ImageBinding{},
                                                   {},
                                                   {},
                                                   *shown,
                                                   {},
                                                   {},
                                                   theme,
                                                   *states,
                                                   *chosen,
                                                   *ranged,
                                                   *listing,
                                                   {},
                                                   {},
                                                   *heldPages,
                                                   {},
                                                   {},
                                                   {},
                                                   {},
                                                   *parametered,
                                                   {},
                                                   values.confirm,
                                                   *quantified,
                                                   localised(values.quantity, hasText ? *binding : mdux::medui::LocaleBinding{}),
                                                   *limits,
                                                   values.limit.view,
                                                   {},
                                                   {},
                                                   *timers,
                                                   *named,
                                                   *locking,
                                                   values.lockView);
            if (!drawn.has_value()) {
                return Marked{};
            }
            Recording again{.renderer = &*renderer, .list = &*drawList, .error = std::nullopt};
            auto      marked = target->renderAndRead(device.queue(), theme.ground(), recordFrame, &again);
            if (again.error.has_value() || !marked.has_value()) {
                report(result.diagnostics,
                       packagePath,
                       "VUI008",
                       "state render/readback failed: "
                           + std::string{again.error.has_value() ? mdux::render::describe(*again.error) : mdux::render::describe(marked.error())});
                return std::nullopt;
            }
            ++result.stateRenderCount;
            return Marked{.pixels = {marked->begin(), marked->end()},
                          .cost   = {drawList->vertices().size(), drawList->indices().size(), drawList->commands().size()}};
        };

        // Every state of every DeviceStatus (#546, ADR-081), in this theme and locale: the frame holds that state's
        // symbol, pixel for pixel, in the ink paired with its face, with a word beside it, and no two states look
        // alike. Under any quality other than Valid the frame is that of a node with no state, so a status that is
        // unknown or stale is never shown as one of them.
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            const auto* status = std::get_if<mdux::medui::DeviceStatusSpec>(&node.payload);
            if (status == nullptr) {
                continue;
            }
            const auto failed = [&](std::string_view what) {
                report(result.diagnostics, packagePath, "VUI023", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
            };
            const auto idle = renderStates({}, {}, Shown{});
            if (!idle.has_value()) {
                return result;
            }
            std::vector<std::vector<mdux::core::ColorRgba8>> withheld;
            for (std::size_t quality = 1; quality < mdux::medui::dataQualityCount; ++quality) {
                const std::array<mdux::medui::StateSlot, 1> slot{
                    mdux::medui::StateSlot{.nodeId = node.id, .quality = static_cast<std::uint8_t>(quality)}
                };
                auto frameOf = renderStates(slot, {}, Shown{});
                if (!frameOf.has_value()) {
                    return result;
                }
                withheld.push_back(std::move(frameOf->pixels));
            }
            if (idle->pixels.size() != unmarked.size()) {
                failed("the screen runtime refused the node with no state");
                continue;
            }
            const bool                     worded = hasText && !scope.isLocaleFree();
            const mdux::medui::NodeRect    label  = mdux::medui::facing(node, mdux::medui::deviceStatusLabel(node.bounds));
            std::vector<std::vector<mdux::core::ColorRgba8>> states;
            std::vector<std::vector<mdux::core::ColorRgba8>> shownWords;
            for (std::uint32_t state = 0; state < status->stateKeys.size(); ++state) {
                const std::array<mdux::medui::StatusSlot, 1> shown{
                    mdux::medui::StatusSlot{.nodeId = node.id, .state = state}
                };
                const auto frameOf = renderStates({}, shown, Shown{});
                if (!frameOf.has_value()) {
                    return result;
                }
                const auto colour = theme.resolve(mdux::medui::deviceStatusToken(*status, state));
                if (frameOf->pixels.size() != unmarked.size() || !colour.has_value()) {
                    failed("the screen runtime refused a state of the device status");
                    continue;
                }
                const auto ink = theme.inkOnFace(mdux::medui::quantise(*colour));
                if (!ink.has_value()) {
                    failed("the screen runtime refused a state of the device status");
                    continue;
                }
                const mdux::core::ColorRgba8 face = mdux::medui::quantise(*colour);
                const auto view = mv::FramebufferView::createPacked(frameOf->pixels, screen.surfaceWidth, screen.surfaceHeight);
                if (!view.has_value()) {
                    failed("a state of the device status has no readable frame");
                    continue;
                }
                for (std::size_t index = 0; index < frameOf->pixels.size(); ++index) {
                    const auto x = static_cast<std::int64_t>(index % static_cast<std::size_t>(screen.surfaceWidth));
                    const auto y = static_cast<std::int64_t>(index / static_cast<std::size_t>(screen.surfaceWidth));
                    const bool within = x >= node.bounds.x && x < node.bounds.x + node.bounds.width && y >= node.bounds.y && y < node.bounds.y + node.bounds.height;
                    if (!within && frameOf->pixels[index] != idle->pixels[index]) {
                        failed("a state of the device status changed the frame outside its node");
                        break;
                    }
                }
                const mdux::medui::DeviceStatusSymbol& symbol = status->symbols[state];
                const mdux::medui::NodeRect            placed = mdux::medui::facing(node, mdux::medui::deviceStatusSymbol(symbol, node.bounds));
                const bool                             turned = node.mirrored && symbol.directional;
                const auto near = [](mdux::core::ColorRgba8 a, mdux::core::ColorRgba8 b) {
                    const auto close = [](std::uint8_t p, std::uint8_t q) { return p > q ? p - q <= 1 : q - p <= 1; };
                    return close(a.r, b.r) && close(a.g, b.g) && close(a.b, b.b);
                };
                bool drawn = true;
                for (std::int32_t y = 0; y < placed.height && drawn; ++y) {
                    for (std::int32_t at = 0; at < placed.width && drawn; ++at) {
                        const std::int32_t x       = turned ? placed.width - 1 - at : at;
                        const bool         covered = std::ranges::any_of(symbol.rects, [&](const mdux::medui::IconRect& rect) {
                            return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
                        });
                        const auto pixel = view->pixelAt(placed.x + at, placed.y + y);
                        drawn            = pixel.has_value() && near(*pixel, covered ? *ink : face);
                    }
                }
                if (!drawn) {
                    failed(std::format("state {} does not show its symbol '{}' in the ink of its face", state, symbol.iconId));
                }
                std::vector<mdux::core::ColorRgba8> word;
                bool                                written = false;
                for (std::int32_t y = label.y; y < label.y + label.height; ++y) {
                    for (std::int32_t x = label.x; x < label.x + label.width; ++x) {
                        const auto pixel = view->pixelAt(x, y);
                        word.push_back(pixel.value_or(mdux::core::ColorRgba8{}));
                        written = written || (pixel.has_value() && !near(*pixel, face));
                    }
                }
                if (worded && !written) {
                    failed(std::format("state {} shows no word", state));
                }
                if (worded && std::ranges::contains(shownWords, word)) {
                    failed(std::format("state {} writes the same word as an earlier state", state));
                }
                shownWords.push_back(std::move(word));
                if (frameOf->pixels == idle->pixels || std::ranges::contains(states, frameOf->pixels)) {
                    failed(std::format("state {} is not told apart from the empty face or an earlier state", state));
                }
                states.push_back(frameOf->pixels);
                for (std::size_t quality = 1; quality < mdux::medui::dataQualityCount; ++quality) {
                    const std::array<mdux::medui::StateSlot, 1> slot{
                        mdux::medui::StateSlot{.nodeId = node.id, .quality = static_cast<std::uint8_t>(quality)}
                    };
                    const auto stale = renderStates(slot, shown, Shown{});
                    if (!stale.has_value()) {
                        return result;
                    }
                    if (stale->pixels.empty() || stale->pixels != withheld[quality - 1]) {
                        failed(std::format("state {} shows through a data quality that is not Valid", state));
                    }
                }
            }
        }

        // Every region of every RegionSelector (#549, ADR-084), in this theme and locale. The picture is drawn as
        // baked, never mirrored: outside the regions the frame holds the image's own pixels where the node stands.
        // Selecting a region changes pixels inside that region and in the name under the picture, and nowhere else,
        // so the mark cannot sit on another site; no two selections look alike.
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            const auto* selector = std::get_if<mdux::medui::RegionSelectorSpec>(&node.payload);
            if (selector == nullptr) {
                continue;
            }
            const auto failed = [&](std::string_view what) {
                report(result.diagnostics, packagePath, "VUI027", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
            };
            const mdux::medui::CompiledNode* const placed = frameScreen.find(node.id);
            const auto                             idle   = renderStates({}, {}, Shown{});
            if (!idle.has_value()) {
                return result;
            }
            if (placed == nullptr || !imageAssets.has_value() || idle->pixels.size() != unmarked.size()) {
                failed("the screen runtime refused the picture with no selection");
                continue;
            }
            const auto within = [](const mdux::medui::NodeRect& area, std::int64_t x, std::int64_t y) {
                return x >= area.x && x < area.x + area.width && y >= area.y && y < area.y + area.height;
            };
            const mdux::medui::NodeRect picture = mdux::medui::regionImageArea(placed->bounds);
            const mdux::medui::NodeRect caption = mdux::medui::regionCaptionArea(placed->bounds);
            const std::size_t           width   = static_cast<std::size_t>(screen.surfaceWidth);
            bool                        faithful = true;
            for (std::int32_t y = 0; faithful && y < picture.height; ++y) {
                for (std::int32_t x = 0; faithful && x < picture.width; ++x) {
                    const std::int64_t atX = picture.x + x;
                    const std::int64_t atY = picture.y + y;
                    bool               outlined = false;
                    for (std::size_t region = 0; region < selector->regions.size(); ++region) {
                        outlined = outlined || within(mdux::medui::regionArea(*selector, placed->bounds, region), atX, atY);
                    }
                    const std::size_t source = (static_cast<std::size_t>(y) * static_cast<std::size_t>(picture.width) + static_cast<std::size_t>(x)) * 4U;
                    const auto&       drawn  = idle->pixels[static_cast<std::size_t>(atY) * width + static_cast<std::size_t>(atX)];
                    const auto        near   = [&](std::size_t channel, std::uint8_t value) {
                        const int wanted = std::to_integer<int>(std::as_bytes(std::span{imageAssets->pixels})[source + channel]);
                        return std::abs(wanted - static_cast<int>(value)) <= 1;
                    };
                    // The picture is opaque where this is compared; a transparent pixel shows the ground.
                    const bool opaque = std::to_integer<int>(std::as_bytes(std::span{imageAssets->pixels})[source + 3U]) == 255;
                    faithful          = outlined || !opaque || (near(0, drawn.r) && near(1, drawn.g) && near(2, drawn.b));
                }
            }
            if (!faithful) {
                failed("the picture is not drawn as baked where no region lies: it may be mirrored, moved or covered");
            }
            std::vector<std::vector<mdux::core::ColorRgba8>> selections;
            for (std::uint32_t region = 0; region < selector->regions.size(); ++region) {
                Shown values;
                values.choices.push_back({.nodeId = node.id, .value = region});
                const auto chosen = renderStates({}, {}, values);
                if (!chosen.has_value()) {
                    return result;
                }
                if (chosen->pixels.size() != unmarked.size()) {
                    failed(std::format("the screen runtime refused region {} selected", region));
                    continue;
                }
                const mdux::medui::NodeRect area = mdux::medui::regionArea(*selector, placed->bounds, region);
                bool                        marked = false;
                bool                        stray  = false;
                for (std::size_t index = 0; index < chosen->pixels.size(); ++index) {
                    if (chosen->pixels[index] == idle->pixels[index]) {
                        continue;
                    }
                    const auto x = static_cast<std::int64_t>(index % width);
                    const auto y = static_cast<std::int64_t>(index / width);
                    marked       = marked || within(area, x, y);
                    stray        = stray || (!within(area, x, y) && !within(caption, x, y));
                }
                if (!marked) {
                    failed(std::format("region {} selected shows no mark in its own rectangle", region));
                }
                if (stray) {
                    failed(std::format("region {} selected changed pixels outside its rectangle and its name", region));
                }
                if (std::ranges::contains(selections, chosen->pixels)) {
                    failed(std::format("region {} selected looks like another region selected", region));
                }
                selections.push_back(chosen->pixels);
            }
        }

        // Every state of every PatientBanner (#547, ADR-082), in this theme and locale, at the longest values its
        // columns admit. Confirmed, unconfirmed and unavailable are three different frames; only a confirmed one
        // has no status word; every value is drawn under its caption, a different identity draws differently in
        // each column, and nothing changes outside the node. Under any quality other than Valid the frame is the
        // one with no identity at all.
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            const auto* banner = std::get_if<mdux::medui::PatientBannerSpec>(&node.payload);
            if (banner == nullptr) {
                continue;
            }
            const auto failed = [&](std::string_view what) {
                report(result.diagnostics, packagePath, "VUI026", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
            };
            // Two identities that differ in every field, each as long as its field: made of the first and the last
            // character its charset admits that is neither a space nor a mark.
            std::array<std::vector<char32_t>, 2> names;
            std::array<std::vector<char32_t>, 2> identifiers;
            std::array<bool, 3>                  distinct{};
            for (std::size_t index = 0; index < banner->columns.size(); ++index) {
                const mdux::medui::PatientColumn& column = banner->columns[index];
                if (column.field == mdux::medui::PatientField::DateOfBirth) {
                    distinct[index] = true;
                    continue;
                }
                const auto usable = [](char32_t point) {
                    return point > U' ' && point != U'\u00A0' && mdux::medui::isNormalisedScalar(point);
                };
                std::optional<char32_t> first;
                std::optional<char32_t> last;
                for (const mdux::font::CharsetRange& range : column.charsetRanges) {
                    for (std::uint32_t point = range.first; point <= static_cast<std::uint32_t>(range.last); ++point) {
                        if (usable(static_cast<char32_t>(point))) {
                            first = first.value_or(static_cast<char32_t>(point));
                            last  = static_cast<char32_t>(point);
                        }
                    }
                }
                if (!first.has_value()) {
                    failed("a field's charset admits no visible character");
                    break;
                }
                distinct[index] = *first != *last;
                auto& pair      = column.field == mdux::medui::PatientField::Name ? names : identifiers;
                pair[0].assign(column.cells, *first);
                pair[1].assign(column.cells, *last);
            }
            const auto identity = [&](std::size_t which, bool confirmed) {
                mdux::medui::PatientSlot slot{.nodeId = node.id, .name = names[which], .identifier = identifiers[which], .confirmed = confirmed};
                if (std::ranges::contains(banner->columns, mdux::medui::PatientField::DateOfBirth, &mdux::medui::PatientColumn::field)) {
                    slot.dateOfBirth = which == 0 ? mdux::medui::CivilDate{.year = 1999, .month = 12, .day = 28}
                                                  : mdux::medui::CivilDate{.year = 2000, .month = 1, .day = 1};
                }
                return std::array<mdux::medui::PatientSlot, 1>{slot};
            };
            const auto idle        = renderStates({}, {}, Shown{});
            const auto confirmed   = renderStates({}, {}, Shown{}, identity(0, true));
            const auto unconfirmed = renderStates({}, {}, Shown{}, identity(0, false));
            const auto other       = renderStates({}, {}, Shown{}, identity(1, true));
            if (!idle.has_value() || !confirmed.has_value() || !unconfirmed.has_value() || !other.has_value()) {
                return result;
            }
            if (idle->pixels.size() != unmarked.size() || confirmed->pixels.size() != unmarked.size() || unconfirmed->pixels.size() != unmarked.size()
                || other->pixels.size() != unmarked.size()) {
                failed("the screen runtime refused the longest identity its columns admit");
                continue;
            }
            if (idle->pixels == unconfirmed->pixels || idle->pixels == confirmed->pixels || confirmed->pixels == unconfirmed->pixels) {
                failed("confirmed, unconfirmed and unavailable are not three different frames");
            }
            for (const Marked* drawnFrame : {&*confirmed, &*unconfirmed, &*other}) {
                for (std::size_t index = 0; index < drawnFrame->pixels.size(); ++index) {
                    const auto x = static_cast<std::int64_t>(index % static_cast<std::size_t>(screen.surfaceWidth));
                    const auto y = static_cast<std::int64_t>(index / static_cast<std::size_t>(screen.surfaceWidth));
                    const bool within = x >= node.bounds.x && x < node.bounds.x + node.bounds.width && y >= node.bounds.y && y < node.bounds.y + node.bounds.height;
                    if (!within && drawnFrame->pixels[index] != idle->pixels[index]) {
                        failed("an identity changed the frame outside the banner");
                        break;
                    }
                }
            }
            const auto confirmedFace = theme.resolve(mdux::medui::patientConfirmedToken);
            const auto doubtFace     = theme.resolve(mdux::medui::patientDoubtToken);
            if (!confirmedFace.has_value() || !doubtFace.has_value()) {
                failed("the theme does not resolve the banner's faces");
                continue;
            }
            const auto cropped = [&](const std::vector<mdux::core::ColorRgba8>& painted, mdux::medui::NodeRect area) {
                std::vector<mdux::core::ColorRgba8> out;
                for (std::int32_t y = area.y; y < area.y + area.height; ++y) {
                    for (std::int32_t x = area.x; x < area.x + area.width; ++x) {
                        out.push_back(painted[static_cast<std::size_t>(y) * static_cast<std::size_t>(screen.surfaceWidth) + static_cast<std::size_t>(x)]);
                    }
                }
                return out;
            };
            // Whether anything but the face is painted in `area`.
            const auto inked = [&](const std::vector<mdux::core::ColorRgba8>& painted, mdux::medui::NodeRect area, const auto& colour) {
                const mdux::core::ColorRgba8 face = mdux::medui::quantise(colour);
                return std::ranges::any_of(cropped(painted, area), [face](mdux::core::ColorRgba8 pixel) {
                    const auto far = [](std::uint8_t a, std::uint8_t b) { return (a > b ? a - b : b - a) > 1; };
                    return far(pixel.r, face.r) || far(pixel.g, face.g) || far(pixel.b, face.b);
                });
            };
            const mdux::medui::NodeRect status = mdux::medui::facing(node, mdux::medui::patientStatusArea(*banner, node.bounds));
            if (inked(confirmed->pixels, status, *confirmedFace)) {
                failed("a confirmed identity carries a status word");
            }
            if (!inked(unconfirmed->pixels, status, *doubtFace) || !inked(idle->pixels, status, *doubtFace)) {
                failed("an identity that is not confirmed carries no status word");
            }
            if (cropped(unconfirmed->pixels, status) == cropped(idle->pixels, status)) {
                failed("unconfirmed and unavailable write the same word");
            }
            for (std::size_t index = 0; index < banner->columns.size(); ++index) {
                const mdux::medui::PatientColumn& column  = banner->columns[index];
                const mdux::medui::NodeRect       caption = mdux::medui::facing(node, mdux::medui::patientCaptionArea(column, node.bounds));
                const mdux::medui::NodeRect       value   = mdux::medui::facing(node, mdux::medui::patientValueArea(column, node.bounds));
                const auto wire = mdux::medui::toWire(column.field);
                if (!inked(idle->pixels, caption, *doubtFace) || !inked(confirmed->pixels, caption, *confirmedFace)) {
                    failed(std::format("field {} has no caption", wire));
                }
                if (inked(idle->pixels, value, *doubtFace)) {
                    failed(std::format("field {} shows a value with no identity bound", wire));
                }
                if (!inked(confirmed->pixels, value, *confirmedFace) || !inked(unconfirmed->pixels, value, *doubtFace)) {
                    failed(std::format("field {} does not show its value", wire));
                }
                if (distinct[index] && cropped(confirmed->pixels, value) == cropped(other->pixels, value)) {
                    failed(std::format("field {} draws two different values alike", wire));
                }
            }
            for (std::size_t quality = 1; quality < mdux::medui::dataQualityCount; ++quality) {
                const std::array<mdux::medui::StateSlot, 1> slot{
                    mdux::medui::StateSlot{.nodeId = node.id, .quality = static_cast<std::uint8_t>(quality)}
                };
                const auto withheld = renderStates(slot, {}, Shown{});
                const auto bound    = renderStates(slot, {}, Shown{}, identity(0, true));
                if (!withheld.has_value() || !bound.has_value()) {
                    return result;
                }
                if (bound->pixels.empty() || bound->pixels != withheld->pixels) {
                    failed("an identity shows through a data quality that is not Valid");
                }
            }
        }

        // Every state of every confirmed action (#540, ADR-075), against this scope's unmarked frame: each is drawn,
        // is told apart from the unarmed face and from every other, changes nothing outside its node and keeps the
        // node's golden. Its words are checked as mandatory text in the same states, above.
        for (const mdux::medui::CompiledNode& node : screen.nodes) {
            std::vector<Shown> states;
            for (const mdux::medui::ConfirmView& view : confirmStateViews(screen, node)) {
                states.emplace_back().confirm = view;
            }
            // And of every limit editor's pair and edit (#542, ADR-077).
            // The first case is the pair at rest, which is the idle frame itself.
            for (const TextTargets::LimitCase& shown : limitStateViews(screen, node) | std::views::drop(1)) {
                states.emplace_back().limit = shown;
            }
            // And of every quantity's entry (#541, ADR-076).
            for (const mdux::medui::QuantityView& view : quantityStateViews(screen, node)) {
                states.emplace_back().quantity = view;
            }
            // And every state of a `ScreenLock` (#548, ADR-083): part way, complete, and open, where it draws nothing.
            if (std::holds_alternative<mdux::medui::ScreenLockSpec>(node.payload)) {
                for (const mdux::medui::LockView& view : lockStateViews(screen, node)) {
                    states.emplace_back().lockView = view;
                }
                states.emplace_back().lockOpen = true;
            }
            // And every run state of a duration display (#545, ADR-080) at its sample value, so that a stopped one
            // differs from the running frame by its mark and an expired one by its mark and frame. The frame above
            // is the running one.
            for (const mdux::medui::DurationSlot& view : durationStateViews(node)) {
                if (view.run == mdux::medui::DurationRun::Running) {
                    continue;
                }
                std::vector<mdux::medui::DurationSlot>& bound = states.emplace_back().durations;
                bound                                         = durationSlots;
                for (mdux::medui::DurationSlot& slot : bound) {
                    if (slot.nodeId == view.nodeId) {
                        slot.run          = view.run;
                        slot.milliseconds = view.run == mdux::medui::DurationRun::Expired ? 0 : slot.milliseconds;
                    }
                }
            }
            if (states.empty() || !hasText) {
                continue;
            }
            const auto failed = [&](std::string_view what) {
                report(result.diagnostics, packagePath, "VUI023", std::format("node '{}', scope '{}': {}", node.id, scope.name(), what));
            };
            std::vector<std::vector<mdux::core::ColorRgba8>> drawn;
            // What a state is compared with. A duration's states are drawn without the screen's readings and
            // clock, so their idle frame is drawn the same way, with every duration running, rather than taken
            // from the static frame, which holds them.
            std::vector<mdux::core::ColorRgba8> idle{unmarked};
            if (std::holds_alternative<mdux::medui::DurationSpec>(node.payload) || std::holds_alternative<mdux::medui::ScreenLockSpec>(node.payload)) {
                Shown resting{};
                resting.durations  = durationSlots;
                const auto atRest = renderStates({}, {}, resting);
                if (!atRest.has_value()) {
                    return result;
                }
                if (atRest->pixels.size() != unmarked.size()) {
                    failed("the screen runtime refused a state of the control");
                    continue;
                }
                idle = atRest->pixels;
                drawn.push_back(idle);  // no state may draw as the one at rest
            }
            for (Shown& values : states) {
                // The other durations stay as the static frame holds them.
                if (values.durations.empty()) {
                    values.durations = durationSlots;
                }
                const auto frameOf = renderStates({}, {}, values);
                if (!frameOf.has_value()) {
                    return result;
                }
                if (frameOf->pixels.size() != unmarked.size()) {
                    failed("the screen runtime refused a state of the control");
                    continue;
                }
                std::size_t inside = 0;
                std::size_t outside = 0;
                for (std::size_t index = 0; index < unmarked.size(); ++index) {
                    if (frameOf->pixels[index] == idle[index]) {
                        continue;
                    }
                    const auto x = static_cast<std::int64_t>(index % static_cast<std::size_t>(screen.surfaceWidth));
                    const auto y = static_cast<std::int64_t>(index / static_cast<std::size_t>(screen.surfaceWidth));
                    const bool within = x >= node.bounds.x && x < node.bounds.x + node.bounds.width && y >= node.bounds.y && y < node.bounds.y + node.bounds.height;
                    ++(within ? inside : outside);
                }
                if (inside == 0) {
                    failed("a state of the control is drawn as the idle one");
                }
                if (outside != 0) {
                    failed("a state of the control changed the frame outside its node");
                }
                if (std::ranges::contains(drawn, frameOf->pixels)) {
                    failed("two states of the control are drawn the same");
                }
                const auto view = mv::FramebufferView::createPacked(frameOf->pixels, screen.surfaceWidth, screen.surfaceHeight);
                for (const mv::GoldenEntry& golden : goldens) {
                    if (golden.nodeId != node.id) {
                        continue;
                    }
                    const auto expectation =
                        mv::GoldenExpectation::create(golden, screen, scope, groundFor(screen, node, theme), goldenCompositesFor(isLayered(node, layeredNodes)), theme);
                    if (!view.has_value() || !expectation.has_value()) {
                        failed("a state of the control cannot be checked against its golden");
                        continue;
                    }
                    for (const mv::CvCheck check : golden.cvChecks) {
                        const auto checked = check == mv::CvCheck::Bounds ? mv::goldenBounds(*view, *expectation) : mv::colorHash(*view, *expectation);
                        if (!checked.held()) {
                            failed(std::format("a state of the control fails its golden {} check", checked.check));
                        }
                    }
                }
                drawn.push_back(frameOf->pixels);
            }
        }
        const std::string scopeName{scope.name()};
        // The worst selection per budgeted resource, since the mark with the most vertices need not
        // have the most indices or commands. A node's cost is face and mark together: the other nodes
        // are the same in every frame it is measured in, so the largest total is its largest share.
        struct Worst {
            std::vector<mdux::medui::StateSlot>  slots;
            std::vector<mdux::medui::StatusSlot> shown;
            Shown                                chosen;
            std::size_t                          costliest{0};  // of the node being walked
        };
        std::array<Worst, 3> worst;
        for (std::size_t first = 0; first < cases.size();) {
            std::size_t last = first;
            while (last < cases.size() && cases[last].nodeId == cases[first].nodeId && cases[last].status == cases[first].status
                   && cases[last].value == cases[first].value) {
                ++last;
            }
            // One node's states over one face at a time, so each can be compared with every other.
            std::vector<mdux::medui::StatusSlot> shown;
            if (cases[first].status.has_value()) {
                shown.push_back({.nodeId = cases[first].nodeId, .state = *cases[first].status});
            }
            const Shown chosen = valuesOf(screen, cases[first].nodeId, cases[first].value);
            const auto plain = renderStates({}, shown, chosen);
            if (!plain.has_value()) {
                return result;
            }
            const auto plainFrame = plain->pixels.empty()
                                        ? unmarkedFrame
                                        : mv::FramebufferView::createPacked(plain->pixels, screen.surfaceWidth, screen.surfaceHeight);
            if (first == 0 || cases[first - 1].nodeId != cases[first].nodeId) {
                for (Worst& selection : worst) {
                    selection.costliest = 0;
                }
            }
            std::vector<Marked> frames;
            for (std::size_t index = first; index < last; ++index) {
                const std::array<mdux::medui::StateSlot, 1> slot{
                    mdux::medui::StateSlot{.nodeId      = cases[index].nodeId,
                                           .interaction = cases[index].interaction,
                                           .quality     = cases[index].quality,
                                           .option      = cases[index].option}
                };
                auto rendered = renderStates(slot, shown, chosen);
                if (!rendered.has_value()) {
                    return result;
                }
                for (std::size_t resource = 0; resource < worst.size() && !rendered->pixels.empty(); ++resource) {
                    Worst& selection = worst[resource];
                    if (rendered->cost[resource] <= selection.costliest) {
                        continue;
                    }
                    selection.costliest = rendered->cost[resource];
                    std::erase_if(selection.slots, [&](const mdux::medui::StateSlot& held) { return held.nodeId == cases[index].nodeId; });
                    std::erase_if(selection.shown, [&](const mdux::medui::StatusSlot& held) { return held.nodeId == cases[index].nodeId; });
                    selection.slots.push_back({.nodeId      = cases[index].nodeId,
                                               .interaction = cases[index].interaction,
                                               .quality     = cases[index].quality,
                                               .option      = cases[index].option});
                    std::ranges::copy(shown, std::back_inserter(selection.shown));
                    selection.chosen.lastPage = selection.chosen.lastPage || chosen.lastPage;
                    std::erase_if(selection.chosen.choices, [&](const mdux::medui::ChoiceSlot& held) {
                        return held.nodeId == cases[index].nodeId;
                    });
                    std::erase_if(selection.chosen.ranges, [&](const mdux::medui::RangeSlot& held) {
                        return held.nodeId == cases[index].nodeId;
                    });
                    std::ranges::copy(chosen.choices, std::back_inserter(selection.chosen.choices));
                    std::ranges::copy(chosen.ranges, std::back_inserter(selection.chosen.ranges));
                    std::erase_if(selection.chosen.selections, [&](const mdux::medui::SelectionSlot& held) {
                        return held.nodeId == cases[index].nodeId;
                    });
                    std::erase_if(selection.chosen.durations, [&](const mdux::medui::DurationSlot& held) {
                        return held.nodeId == cases[index].nodeId;
                    });
                    std::ranges::copy(chosen.durations, std::back_inserter(selection.chosen.durations));
                    // Only one list can be open, so a costlier open one displaces an earlier one and its mark.
                    if (std::ranges::any_of(chosen.selections, &mdux::medui::SelectionSlot::open)) {
                        for (const mdux::medui::SelectionSlot& held : selection.chosen.selections) {
                            if (held.open) {
                                std::erase_if(selection.slots, [&](const mdux::medui::StateSlot& marked) {
                                    return marked.nodeId == held.nodeId;
                                });
                            }
                        }
                        std::erase_if(selection.chosen.selections, [](const mdux::medui::SelectionSlot& held) {
                            return held.open;
                        });
                    }
                    std::ranges::copy(chosen.selections, std::back_inserter(selection.chosen.selections));
                    if (!chosen.confirm.nodeId.empty()) {
                        selection.chosen.confirm = chosen.confirm;
                    }
                    if (!chosen.quantity.nodeId.empty()) {
                        selection.chosen.quantity = chosen.quantity;
                    }
                    if (!chosen.limit.slot.nodeId.empty()) {
                        selection.chosen.limit = chosen.limit;
                    }
                }
                frames.push_back(std::move(*rendered));
            }
            for (std::size_t index = first; index < last; ++index) {
                const StateCase& item  = cases[index];
                const Marked&    taken = frames[index - first];
                const auto       refused = [&](mv::StateCheck check) {
                    return mv::CheckOutcome{.finding  = mv::Finding::StateRefused,
                                            .nodeId   = item.nodeId,
                                            .scope    = scopeName,
                                            .check    = mv::spell(check),
                                            .expected = item.bounds,
                                            .profile  = mv::profileOf(check)};
                };
                const auto record = [&](const mv::CheckOutcome& checked) {
                    Outcome owned = own(checked);
                    owned.state   = item.label;
                    stateOutcomes.push_back(std::move(owned));
                };
                if (taken.pixels.empty()) {
                    record(refused(mv::StateCheck::MarkPresent));
                    record(refused(mv::StateCheck::MarkContained));
                    record(refused(mv::StateCheck::MarkDistinct));
                    continue;
                }
                const auto view = mv::FramebufferView::createPacked(taken.pixels, screen.surfaceWidth, screen.surfaceHeight);
                record(mv::stateMarkPresent(*plainFrame, *view, item.bounds, item.nodeId, scope));
                record(mv::stateMarkContained(*plainFrame, *view, item.bounds, item.nodeId, scope));
                mv::CheckOutcome distinct{.nodeId   = item.nodeId,
                                          .scope    = scope.name(),
                                          .check    = mv::spell(mv::StateCheck::MarkDistinct),
                                          .expected = item.bounds,
                                          .profile  = mv::profileOf(mv::StateCheck::MarkDistinct)};
                for (std::size_t other = first; other < last && distinct.held(); ++other) {
                    if (other == index || frames[other - first].pixels.empty()) {
                        continue;
                    }
                    const auto otherView =
                        mv::FramebufferView::createPacked(frames[other - first].pixels, screen.surfaceWidth, screen.surfaceHeight);
                    distinct = mv::stateMarkDistinct(*view, *otherView, item.bounds, item.nodeId, scope);
                }
                record(distinct);
            }
            first = last;
        }
        // Every node's costliest mark at once, on this scope's content, once per distinct selection.
        bool fits = true;
        for (std::size_t resource = 0; resource < worst.size() && fits; ++resource) {
            const bool taken = std::ranges::any_of(worst.begin(), worst.begin() + static_cast<std::ptrdiff_t>(resource), [&](const Worst& earlier) {
                return std::ranges::equal(earlier.slots,
                                          worst[resource].slots,
                                          [](const mdux::medui::StateSlot& a, const mdux::medui::StateSlot& b) {
                                              return a.nodeId == b.nodeId && a.interaction == b.interaction && a.quality == b.quality && a.option == b.option;
                                          })
                       && std::ranges::equal(earlier.shown,
                                             worst[resource].shown,
                                             [](const mdux::medui::StatusSlot& a, const mdux::medui::StatusSlot& b) {
                                                 return a.nodeId == b.nodeId && a.state == b.state;
                                             })
                       && std::ranges::equal(earlier.chosen.durations,
                                             worst[resource].chosen.durations,
                                             [](const mdux::medui::DurationSlot& a, const mdux::medui::DurationSlot& b) {
                                                 return a.nodeId == b.nodeId && a.run == b.run && a.milliseconds == b.milliseconds;
                                             })
                       && earlier.chosen.confirm == worst[resource].chosen.confirm
                       && earlier.chosen.quantity == worst[resource].chosen.quantity
                       && earlier.chosen.limit.view == worst[resource].chosen.limit.view
                       && earlier.chosen.limit.slot.nodeId == worst[resource].chosen.limit.slot.nodeId
                       && earlier.chosen.limit.slot.low == worst[resource].chosen.limit.slot.low
                       && earlier.chosen.limit.slot.high == worst[resource].chosen.limit.slot.high
                       && std::ranges::equal(earlier.chosen.choices,
                                             worst[resource].chosen.choices,
                                             [](const mdux::medui::ChoiceSlot& a, const mdux::medui::ChoiceSlot& b) {
                                                 return a.nodeId == b.nodeId && a.value == b.value && std::ranges::equal(a.checked, b.checked);
                                             })
                       && std::ranges::equal(earlier.chosen.ranges,
                                             worst[resource].chosen.ranges,
                                             [](const mdux::medui::RangeSlot& a, const mdux::medui::RangeSlot& b) {
                                                 return a.nodeId == b.nodeId && a.value == b.value && a.upper == b.upper;
                                             })
                       && std::ranges::equal(earlier.chosen.selections,
                                             worst[resource].chosen.selections,
                                             [](const mdux::medui::SelectionSlot& a, const mdux::medui::SelectionSlot& b) {
                                                 return a.nodeId == b.nodeId && a.selected == b.selected && a.first == b.first && a.open == b.open;
                                             });
            });
            if (taken) {
                continue;
            }
            const auto all = renderStates(worst[resource].slots, worst[resource].shown, worst[resource].chosen);
            if (!all.has_value()) {
                return result;
            }
            fits = !all->pixels.empty();
        }
        Outcome budget = own(mv::CheckOutcome{.finding  = fits ? mv::Finding::Held : mv::Finding::StateRefused,
                                              .nodeId   = screen.id,
                                              .scope    = scopeName,
                                              .check    = mv::spell(mv::StateCheck::WorstCaseBudget),
                                              .expected = {0, 0, screen.surfaceWidth, screen.surfaceHeight},
                                              .profile  = mv::profileOf(mv::StateCheck::WorstCaseBudget)});
        stateOutcomes.push_back(std::move(budget));
    }

    // Appended after every static outcome, in the order `enumerateStates()` lists them.
    for (Obligation& obligation : enumerateStates(screen, scopeNames)) {
        result.obligations.push_back(std::move(obligation));
    }
    std::ranges::move(stateOutcomes, std::back_inserter(result.outcomes));
    for (const Obligation& obligation : result.obligations) {
        if (obligation.kind == ObligationKind::State) {
            continue;
        }
        const std::string_view reason     = mv::notMeaningfulUnderState(obligation.check);
        // A choice control's words are obligations of `<node>/<n>`, and the node is what carries a state.
        const std::string_view owner    = std::string_view{obligation.nodeId}.substr(0, obligation.nodeId.find('/'));
        const bool             stateful = std::ranges::contains(cases, owner, &StateCase::nodeId);
        const NotMeaningful    entry{.nodeId = obligation.nodeId, .check = obligation.check, .reason = std::string{reason}};
        if (stateful && !reason.empty() && !std::ranges::contains(result.notMeaningful, entry)) {
            result.notMeaningful.push_back(entry);
        }
    }

    if (result.outcomes.size() != result.obligations.size()) {
        report(result.diagnostics,
               packagePath,
               "VUI008",
               std::format("verification produced {} outcomes for {} enumerated obligations", result.outcomes.size(), result.obligations.size()));
        return result;
    }
    // A check reported as an error fails the run even when it adds no outcome: contrast (VUI013),
    // indicator (VUI015) and motion (VUI018) obligations are reported this way, and a verdict that
    // said OK beside one would be the pass-while-wrong these checks exist to remove.
    const bool failed = !illegible.empty()
                        || std::ranges::any_of(result.diagnostics,
                                               [](const cli::Diagnostic& diagnostic) { return diagnostic.severity == cli::Severity::Error; })
                        || std::ranges::any_of(result.outcomes, [](const Outcome& outcome) { return !outcome.held(); });
    result.state      = failed ? RunState::ChecksFailed : RunState::Passed;
    if (failed) {
        for (const Outcome& outcome : result.outcomes) {
            if (!outcome.held())
                reportFailure(result, packagePath, outcome);
        }
    }
    return result;
}

}  // namespace

RunResult run(const std::filesystem::path& requestedScreenDirectory, const RunOptions& options) {
    // A page's attachments go in a directory of their own, so the pages do not overwrite each other.
    const auto optionsFor = [&options](std::size_t page) {
        RunOptions each = options;
        if (page != 0) {
            const std::string folder = std::format("page-{}", page);
            if (!each.diffImageDirectory.empty()) {
                each.diffImageDirectory /= folder;
            }
            if (!each.frameImageDirectory.empty()) {
                each.frameImageDirectory /= folder;
            }
        }
        return each;
    };
    PageView  first;
    RunResult result = runView(requestedScreenDirectory, optionsFor(0), 0, first);
    for (std::size_t page = 1; page < first.pages && result.state != RunState::CouldNotRun; ++page) {
        PageView  view;
        RunResult next = runView(requestedScreenDirectory, optionsFor(page), page, view);
        // The first view keeps every obligation. A later one adds what is true of its page alone: its own nodes,
        // and the switcher as it draws that page, named `<node>@<page>`.
        const auto renamed = [&view, page](std::string& nodeId) {
            const std::string_view owner = std::string_view{nodeId}.substr(0, nodeId.find('/'));
            if (std::ranges::find(view.switchers, owner) != view.switchers.end()) {
                nodeId.insert(owner.size(), std::format("@{}", page));
                return true;
            }
            return std::ranges::find(view.own, owner) != view.own.end();
        };
        for (Obligation& obligation : next.obligations) {
            if (renamed(obligation.nodeId)) {
                result.obligations.push_back(std::move(obligation));
            }
        }
        for (Outcome& outcome : next.outcomes) {
            // A failure elsewhere on this page's frame is still a failure, whatever node it names.
            if (renamed(outcome.nodeId) || !outcome.held()) {
                result.outcomes.push_back(std::move(outcome));
            }
        }
        for (auto& golden : next.stateGoldens) {
            if (std::ranges::find(view.own, golden.nodeId) != view.own.end()) {
                result.stateGoldens.push_back(std::move(golden));
            }
        }
        for (NotMeaningful& entry : next.notMeaningful) {
            if (renamed(entry.nodeId) && !std::ranges::contains(result.notMeaningful, entry)) {
                result.notMeaningful.push_back(std::move(entry));
            }
        }
        for (cli::Diagnostic& diagnostic : next.diagnostics) {
            if (!std::ranges::any_of(result.diagnostics, [&](const cli::Diagnostic& held) {
                    return held.code == diagnostic.code && held.message == diagnostic.message;
                })) {
                result.diagnostics.push_back(std::move(diagnostic));
            }
        }
        std::ranges::move(next.diffImages, std::back_inserter(result.diffImages));
        std::ranges::move(next.frameImages, std::back_inserter(result.frameImages));
        result.renderCount += next.renderCount;
        if (next.state != RunState::Passed) {
            result.state = next.state == RunState::CouldNotRun || result.state == RunState::CouldNotRun ? RunState::CouldNotRun : RunState::ChecksFailed;
        }
    }
    return result;
}

RunResult run(const std::filesystem::path& screenDirectory, const std::filesystem::path& artifactRoot) {
    return run(screenDirectory, RunOptions{.artifactRoot = artifactRoot, .diffImageDirectory = {}, .frameImageDirectory = {}, .themeId = {}});
}

RunResult run(const std::filesystem::path& screenDirectory) {
    const std::filesystem::path normalized = normalizeScreenDirectory(screenDirectory);
    return run(normalized, normalized.parent_path().parent_path());
}

std::string usage() {
    return std::format("usage:\n  {} --screen=<generated/screen/id> --locales=all [--format=json|text]\n"
                       "  {:{}}  [--diff-image-dir=<dir>] [--frame-image-dir=<dir>] [--medui-evidence-out=<dir>]\n"
                       "  or, for a product's composed frames: --product=<generated/product/id> --locales=all\n"
                       "  [--theme=<id>] [--direction=ltr|rtl] [--format=json|text]\n\n"
                       "--product renders every modal layer over every screen it opens from, and every screen with\n"
                       "the frame: a screen changed outside the layer, a layer that lets it through or meets a node\n"
                       "it may not cover, or a frame and screen drawn over each other, is a VUI020 error (VUI019: the\n"
                       "product or a screen it records cannot be read).\n\n"
                       "Verifies every golden check in every render scope and both mandatory text checks\n"
                       "for every approved locale. The locale manifest cannot be narrowed.\n\n"
                       "--diff-image-dir names where to write <screen>.<scope>.png for each render scope\n"
                       "that fails: the frame dimmed, with each failed obligation outlined.\n\n"
                       "--frame-image-dir names where to write <screen>.<scope>.frame.png for every render\n"
                       "scope, pass or fail: the readback as it came back, undimmed and unannotated. This\n"
                       "is how to look at a screen that verifies.\n\n"
                       "--medui-evidence-out names where to write <screen>.medui-evidence.json, the derived\n"
                       "MEDUI-PROFILE-RENDERED E01 envelope for this run. It is an attachment, never a\n"
                       "committed artifact, and never byte-compared.\n\n"
                       "--direction=rtl renders and checks the screen's right-to-left arrangement (ADR-056):\n"
                       "the goldens reflected, the same obligations, and every never-mirrored node and\n"
                       "directional icon held to the left-to-right frame's pixels (VUI017).\n\n"
                       "--theme=<id> renders and checks the screen in one theme its manifest approves,\n"
                       "resolving every token through that committed package. A screen with themes is\n"
                       "verified by one run per theme; a pass names the theme it passed in.\n\n"
                       "Each text is measured in the rendered frame against the contrast minimum the screen's\n"
                       "report.json declares (ADR-033); below it is a VUI013 error. --min-contrast=<ratio> can\n"
                       "only raise that minimum for this run.\n\n"
                       "A scalar indicator is rendered at the minimum, middle and maximum of its range; a fill,\n"
                       "marker or zone band not where the screen puts it is a VUI015 error. A chart is rendered\n"
                       "without data and with a fixed data set: a gridline, marker, bar or gap not as the screen\n"
                       "puts it is the same error.\n\n"
                       "The three above choose a location, never an expectation: the same checks run and the same\n"
                       "status is returned whether or not any is given.\n",
                       toolName,
                       "",
                       toolName.size());
}

Invocation parseArguments(std::span<const std::string_view> arguments) {
    Invocation result;
    bool       screenSeen  = false;
    bool       localesSeen = false;
    bool       diffSeen    = false;
    bool       frameSeen   = false;
    bool       evidenceSeen = false;
    bool       themeSeen    = false;
    bool       directionSeen = false;
    for (std::string_view argument : arguments) {
        if (argument == "--help" || argument == "-h")
            throw cli::UsageError{usage()};
        if (argument == "--format=json") {
            result.format = cli::Format::Json;
            continue;
        }
        if (argument == "--format=text") {
            result.format = cli::Format::Text;
            continue;
        }
        if (argument.starts_with("--screen=")) {
            if (screenSeen || argument.size() == std::string_view{"--screen="}.size())
                throw cli::UsageError{"--screen must occur once with a non-empty bundle path\n\n" + usage()};
            result.screenDirectory = normalizeScreenDirectory(std::filesystem::path{argument.substr(std::string_view{"--screen="}.size())});
            screenSeen             = true;
            continue;
        }
        if (argument.starts_with("--product=")) {
            constexpr std::string_view flag = "--product=";
            if (!result.productDirectory.empty() || argument.size() == flag.size())
                throw cli::UsageError{"--product must occur once with a non-empty bundle path\n\n" + usage()};
            result.productDirectory = normalizeScreenDirectory(std::filesystem::path{argument.substr(flag.size())});
            continue;
        }
        if (argument == "--locales=all") {
            if (localesSeen)
                throw cli::UsageError{"--locales=all must occur exactly once\n\n" + usage()};
            localesSeen = true;
            continue;
        }
        if (argument.starts_with("--locales="))
            throw cli::UsageError{"locale selection cannot narrow the approved manifest; use --locales=all\n\n" + usage()};
        if (argument.starts_with("--diff-image-dir=")) {
            constexpr std::string_view flag = "--diff-image-dir=";
            if (diffSeen || argument.size() == flag.size())
                throw cli::UsageError{"--diff-image-dir must occur at most once with a non-empty directory\n\n" + usage()};
            result.diffImageDirectory = std::filesystem::path{argument.substr(flag.size())};
            diffSeen                  = true;
            continue;
        }
        if (argument.starts_with("--frame-image-dir=")) {
            constexpr std::string_view flag = "--frame-image-dir=";
            if (frameSeen || argument.size() == flag.size())
                throw cli::UsageError{"--frame-image-dir must occur at most once with a non-empty directory\n\n" + usage()};
            result.frameImageDirectory = std::filesystem::path{argument.substr(flag.size())};
            frameSeen                  = true;
            continue;
        }
        if (argument.starts_with("--medui-evidence-out=")) {
            constexpr std::string_view flag = "--medui-evidence-out=";
            if (evidenceSeen || argument.size() == flag.size())
                throw cli::UsageError{"--medui-evidence-out must occur at most once with a non-empty directory\n\n" + usage()};
            result.meduiEvidenceDirectory = std::filesystem::path{argument.substr(flag.size())};
            evidenceSeen                  = true;
            continue;
        }
        if (argument.starts_with("--min-contrast=")) {
            constexpr std::string_view flag = "--min-contrast=";
            const std::string_view     text = argument.substr(flag.size());
            double                     value = 0.0;
            const auto                 parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (result.minContrast != 0.0 || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !(value >= 1.0) || value > 21.0)
                throw cli::UsageError{"--min-contrast must occur at most once, as a ratio from 1 to 21, e.g. 4.5\n\n" + usage()};
            result.minContrast = value;
            continue;
        }
        if (argument.starts_with("--direction=")) {
            if (directionSeen || (argument != "--direction=ltr" && argument != "--direction=rtl"))
                throw cli::UsageError{"--direction must occur at most once as ltr or rtl\n\n" + usage()};
            result.direction = argument.ends_with("rtl") ? mdux::medui::LayoutDirection::RightToLeft : mdux::medui::LayoutDirection::LeftToRight;
            directionSeen    = true;
            continue;
        }
        if (argument.starts_with("--theme=")) {
            constexpr std::string_view flag = "--theme=";
            if (themeSeen || argument.size() == flag.size())
                throw cli::UsageError{"--theme must occur at most once with a non-empty theme id\n\n" + usage()};
            result.themeId = std::string{argument.substr(flag.size())};
            themeSeen      = true;
            continue;
        }
        throw cli::UsageError{"unrecognized argument '" + std::string{argument} + "'\n\n" + usage()};
    }
    if (themeSeen && evidenceSeen)
        throw cli::UsageError{"--theme cannot be combined with --medui-evidence-out: the derived envelope states the governed palette\n\n" + usage()};
    const bool product = !result.productDirectory.empty();
    if (screenSeen == product || !localesSeen)
        throw cli::UsageError{"both --screen=<bundle> (or --product=<bundle>) and --locales=all are required\n\n" + usage()};
    if (product && (diffSeen || frameSeen || evidenceSeen || result.minContrast != 0.0))
        throw cli::UsageError{"--product takes only --locales, --theme, --direction and --format\n\n" + usage()};
    return result;
}

Invocation parseArguments(int argc, const char* const* argv) {
    std::vector<std::string_view> arguments;
    arguments.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0U);
    for (int index = 1; index < argc; ++index)
        arguments.emplace_back(argv[index]);
    return parseArguments(arguments);
}

}  // namespace mdux::tools::verify
