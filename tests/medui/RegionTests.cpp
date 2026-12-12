// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the runtime of `RegionSelector` (#549): which region a press or a key names, what refuses
//       a package or a binding, and what is drawn.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-084 RegionSelector, named hit regions over a baked image
// LLM: the negative cases are the safety ones. A press must never resolve to a region other than the one that holds
//      its point, in either layout direction, nor to any region while the approved picture is not bound.

import std;
import speclab;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.image.schema;
import mdux.medui.input;
import mdux.medui.lock;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

using speclab::core::Assertions;
namespace ms = mdux::medui;

constexpr std::int32_t imageWidth  = 200;
constexpr std::int32_t imageHeight = 100;
constexpr ms::NodeRect nodeArea{.x = 20, .y = 10, .width = imageWidth, .height = imageHeight + ms::regionCaptionHeight};

// Two regions that share an edge, and a third with a gap before it.
constexpr std::array<ms::RegionHit, 3> regions{
    ms::RegionHit{.textKey = "STR-RIGHT", .x = 0, .y = 0, .width = 60, .height = 100, .requirement = "SRS-RIGHT"},
    ms::RegionHit{.textKey = "STR-MIDDLE", .x = 60, .y = 20, .width = 60, .height = 40, .requirement = "SRS-MIDDLE"},
    ms::RegionHit{.textKey = "STR-LEFT", .x = 140, .y = 0, .width = 60, .height = 100, .requirement = "SRS-LEFT"}};

constexpr ms::RegionSelectorSpec selector{.image = "body", .source = "ui.site", .requirement = "SRS-SITE", .regions = regions};

constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id = "site", .bounds = nodeArea, .payload = selector}};

constexpr mdux::draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 8192, .maxCommands = 64};

/// A 4 x 6 face of printable ASCII, so any symbol a fixture draws is in it. Glyph index 1 is the blank space.
[[nodiscard]] mdux::font::FontPackage printableFont() {
    mdux::font::FontPackage built;
    built.id                     = "region-face";
    built.unitsPerEm             = 1000;
    built.pixelSize              = 10;
    built.locales                = {"en-US"};
    built.atlas.path             = "atlas.bin";
    built.atlas.width            = 64;
    built.atlas.height           = 64;
    built.atlas.byteLength       = 64 * 64;
    built.atlas.sha256           = std::string(64, 'a');
    built.atlas.occupancyPercent = 25;
    for (char32_t point = U' '; point <= U'z'; ++point) {
        const auto slot  = static_cast<std::uint32_t>(built.glyphs.size());
        const bool blank = point == U' ';
        built.glyphs.push_back(mdux::font::GlyphRecord{.codePoint       = point,
                                                       .glyphIndex      = static_cast<std::uint16_t>(slot + 1),
                                                       .advanceWidth    = 600,
                                                       .leftSideBearing = 0,
                                                       .x               = blank ? 0 : (slot % 16) * 4,
                                                       .y               = blank ? 0 : (slot / 16) * 6,
                                                       .width           = static_cast<std::uint16_t>(blank ? 0 : 4),
                                                       .height          = static_cast<std::uint16_t>(blank ? 0 : 6),
                                                       .bitmapOriginX   = 0,
                                                       .bitmapOriginY   = static_cast<std::int16_t>(blank ? 0 : 6)});
    }
    built.restrictedCharset = {{.first = U' ', .last = U'z'}};
    return built;
}

/// A baked picture, the screen that approves it and the binding of the two.
struct Fixture {
    std::vector<std::byte>                      pixels = std::vector<std::byte>(static_cast<std::size_t>(imageWidth * imageHeight) * 4U, std::byte{200});
    mdux::image::ImagePackage                   image{};
    std::string                                 json;
    std::array<ms::ImagePackageApproval, 1>     approvals{};
    ms::ScreenPackage                           screen{};
    ms::ImageBinding                            binding{};
    mdux::font::FontPackage                     font = printableFont();
    mdux::text::TextPackage                     words{};
    std::string                                 wordsJson;
    std::vector<std::byte>                      records;
    std::array<ms::TextPackageApproval, 1>      textApprovals{};
    ms::TextBinding                             text{};  ///< the three names, bound

    /// `variant` changes how the middle region's name is written: "blank" draws nothing, "missing" is not in the
    /// package, "long" is wider than the band under the picture.
    std::string                                 screenId = "regions";
    static constexpr std::array<std::string_view, 2> roleNames{"clinician", "service"};

    /// A non-empty `role` makes the screen that role's variant (#550): its id ends in `-role`.
    explicit Fixture(std::string_view id = "body", std::string_view variant = {}, std::string_view role = {}) {
        if (!role.empty()) {
            screenId = "regions-" + std::string{role};
        }
        words.header.id         = "region-text";
        words.header.kind       = std::string{mdux::text::packageKind};
        words.atlasId           = font.id;
        words.locale            = "en-US";
        words.sidecarPath       = "runs.bin";
        for (const ms::RegionHit& hit : regions) {
            const bool middle = hit.textKey == "STR-MIDDLE";
            if (middle && variant == "missing") {
                continue;
            }
            const auto first = static_cast<std::uint32_t>(records.size());
            const std::size_t glyphs = middle && variant == "long" ? 40U : 1U;
            for (std::size_t glyph = 0; glyph < glyphs; ++glyph) {
                const std::uint16_t index = middle && variant == "blank" ? 0U : 2U;
                const auto          penX  = static_cast<std::uint16_t>(glyph * 10U);
                for (const std::uint16_t field : {index, penX, std::uint16_t{8}}) {
                    records.push_back(static_cast<std::byte>(field & 0xFFU));
                    records.push_back(static_cast<std::byte>(field >> 8U));
                }
            }
            const auto length = static_cast<std::uint32_t>(records.size()) - first;
            words.runs.push_back(mdux::text::TextRun{.id         = std::string{hit.textKey},
                                                     .byteOffset = first,
                                                     .byteLength = length,
                                                     .sha256     = mdux::evidence::sha256(std::span{records}.subspan(first, length))});
        }
        words.sidecarByteLength = records.size();
        words.sidecarSha256     = mdux::evidence::sha256(records);
        const auto packaged     = words.write();
        Assertions::require(packaged.has_value(), "the fixture text package did not serialize");
        wordsJson       = *packaged;
        textApprovals[0] = {.locale = "en-US", .packageId = words.header.id, .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{wordsJson}))};

        image.header.id         = std::string{id};
        image.width             = imageWidth;
        image.height            = imageHeight;
        image.sidecarByteLength = pixels.size();
        image.sidecarSha256     = mdux::evidence::sha256(pixels);
        const auto written      = image.write();
        Assertions::require(written.has_value(), "the fixture image package did not serialize");
        json         = *written;
        approvals[0] = {.packageId     = id,
                        .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{json})),
                        .width         = imageWidth,
                        .height        = imageHeight};
        screen       = {.id                    = screenId,
                        .schemaVersion         = mdux::evidence::kSchemaVersion,
                        .surfaceWidth          = 400,
                        .surfaceHeight         = 200,
                        .approvedTextPackages  = textApprovals,
                        .approvedImagePackages = approvals,
                        .nodes                 = nodes,
                        .budget                = budget};
        if (!role.empty()) {
            screen.roles = roleNames;
            screen.role  = role == "service" ? roleNames[1] : roleNames[0];
        }
        const auto made = ms::ImageBinding::create(screen, image, std::as_bytes(std::span{json}), pixels);
        Assertions::require(made.has_value(), "the fixture image did not bind");
        binding         = *made;
        const auto said = ms::TextBinding::create(screen, font, words, std::as_bytes(std::span{wordsJson}), records);
        Assertions::require(said.has_value(), "the fixture text did not bind: {}", said.has_value() ? "" : ms::describe(said.error()));
        text = *said;
    }
    Fixture(const Fixture&) = delete;

    [[nodiscard]] std::optional<ms::PressAction>
    press(const ms::ScreenPackage& shown, std::int32_t x, std::int32_t y, const ms::ImageBinding& bound) const {
        const auto resolved = ms::resolvePress(shown, x, y, ms::LockBinding::unbound(shown), {}, {}, {}, {}, {}, {}, bound);
        Assertions::require(resolved.has_value(), "the press was refused outright");
        return *resolved;
    }
    [[nodiscard]] std::string_view region(std::int32_t x, std::int32_t y) const {
        const auto action = press(screen, x, y, binding);
        return action.has_value() ? action->region : std::string_view{};
    }
};

struct Recorded {
    std::vector<mdux::draw::UiVertex>   vertices = std::vector<mdux::draw::UiVertex>(budget.maxVertices);
    std::vector<mdux::draw::Index>      indices  = std::vector<mdux::draw::Index>(budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands = std::vector<mdux::draw::DrawCommand>(budget.maxCommands);

    [[nodiscard]] mdux::draw::DrawList list() {
        auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
        Assertions::require(created.has_value(), "the scratch does not satisfy the budget");
        return std::move(*created);
    }
};

const mdux::spec::Register regionPresses{
    "A press on a RegionSelector names the region that holds it, with its requirement, or nothing",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-press")
            .Given("three regions over a bound picture, two sharing an edge", [] {})
            .When("every pixel of the node is pressed", [] {})
            .Then("each resolves to the one region holding it, and the rest to nothing",
                  [] {
                      const Fixture      fixture;
                      mdux::spec::Checks checks;
                      std::size_t        wrong = 0;
                      for (std::int32_t y = 0; y < 200; ++y) {
                          for (std::int32_t x = 0; x < 400; ++x) {
                              const std::int32_t inX = x - nodeArea.x;
                              const std::int32_t inY = y - nodeArea.y;
                              std::size_t        expected = regions.size();
                              for (std::size_t index = 0; index < regions.size(); ++index) {
                                  const ms::RegionHit& hit = regions[index];
                                  if (inX >= hit.x && inX < hit.x + hit.width && inY >= hit.y && inY < hit.y + hit.height) {
                                      expected = index;
                                  }
                              }
                              const auto action = fixture.press(fixture.screen, x, y, fixture.binding);
                              if (expected == regions.size()) {
                                  wrong += action.has_value() ? 1U : 0U;
                                  continue;
                              }
                              const ms::RegionHit& hit = regions[expected];
                              wrong += action.has_value() && action->region == hit.textKey && action->requirement == hit.requirement
                                               && action->option == expected && action->source == "ui.site" && action->nodeId == "site"
                                           ? 0U
                                           : 1U;
                          }
                      }
                      checks.expect(wrong == 0, std::format("{} pixels resolve wrongly", wrong));
                      checks.expect(fixture.region(nodeArea.x + 59, nodeArea.y + 30) == "STR-RIGHT"
                                        && fixture.region(nodeArea.x + 60, nodeArea.y + 30) == "STR-MIDDLE",
                                    "a shared edge belongs to one side");
                      checks.expect(fixture.region(nodeArea.x + 130, nodeArea.y + 30).empty(), "a gap is no region");
                      checks.expect(fixture.region(nodeArea.x + 10, nodeArea.y + imageHeight + 4).empty(), "the name band is no region");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionDirections{
    "A right-to-left arrangement moves a RegionSelector and never its regions within it",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-direction")
            .Given("a screen that carries its mirrored slots", [] {})
            .When("the same place of the picture is pressed in both directions", [] {})
            .Then("the same region answers, and the other side stays on the other side",
                  [] {
                      const Fixture fixture;
                      // The compiled form of the other arrangement: the slot reflected, the node otherwise unchanged.
                      const std::array<ms::CompiledNode, 1> reflected{ms::CompiledNode{
                          .id      = "site",
                          .bounds  = {400 - nodeArea.x - nodeArea.width, nodeArea.y, nodeArea.width, nodeArea.height},
                          .payload = selector}};
                      ms::ScreenPackage declared = fixture.screen;
                      declared.mirroredNodes     = reflected;
                      const auto mirrored        = declared.variant(ms::LayoutDirection::RightToLeft);
                      Assertions::require(mirrored.has_value(), "the fixture has no right-to-left arrangement");
                      mdux::spec::Checks checks;
                      const ms::NodeRect slot = mirrored->nodes[0].bounds;
                      checks.expect(!ms::mirrorsContent(mirrored->nodes[0].payload), "nothing inside it mirrors");
                      for (std::size_t index = 0; index < regions.size(); ++index) {
                          const ms::NodeRect there = ms::regionArea(selector, slot, index);
                          const auto         action = fixture.press(*mirrored, there.x + 5, there.y + 5, fixture.binding);
                          checks.expect(action.has_value() && action->region == regions[index].textKey,
                                        std::format("region {} answers where it is in the moved slot", index));
                          checks.expect(there.x - slot.x == regions[index].x, "its place within the picture is unchanged");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionNeedsItsPicture{
    "Nothing of a RegionSelector is drawn or pressed while its approved picture is not bound",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-picture")
            .Given("a selector, with no picture bound or another screen's", [] {})
            .When("it is pressed, focused and rendered", [] {})
            .Then("no region answers and nothing is drawn",
                  [] {
                      const Fixture      fixture;
                      const Fixture      other{"other"};
                      mdux::spec::Checks checks;
                      const std::int32_t x = nodeArea.x + 5;
                      const std::int32_t y = nodeArea.y + 5;
                      checks.expect(!fixture.press(fixture.screen, x, y, {}).has_value(), "unbound");
                      checks.expect(!fixture.press(fixture.screen, x, y, other.binding).has_value(), "another picture");

                      ms::KeyboardOperator keys;
                      keys.focusNext(fixture.screen, ms::LockBinding::unbound(fixture.screen));
                      checks.expect(keys.focused().empty(), "no stop without the picture");
                      keys.showImage(fixture.binding);
                      keys.focusNext(fixture.screen, ms::LockBinding::unbound(fixture.screen));
                      checks.expect(keys.focused() == "site", "a stop with it");

                      Recorded   scratch;
                      auto       list  = scratch.list();
                      const auto frame = ms::render(fixture.screen, list);
                      checks.expect(frame.has_value() && frame->deferred == 1 && list.vertices().empty(), "unbound is deferred, not drawn");
                      auto       again = scratch.list();
                      const auto wrong = ms::render(fixture.screen, again, {}, other.binding);
                      checks.expect(!wrong.has_value() && wrong.error() == ms::ScreenError::ImageNotApproved, "another picture refuses the frame");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionKeys{
    "Each region is one focus stop in declaration order and activates as a press on it does",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-keys")
            .Given("a keyboard operator shown the picture", [] {})
            .When("the focus walks the regions and commits each", [] {})
            .Then("each commit names its region, and a change of picture drops what was armed",
                  [] {
                      const Fixture        fixture;
                      mdux::spec::Checks   checks;
                      ms::KeyboardOperator keys;
                      keys.showImage(fixture.binding);
                      const ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                      const ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                      for (std::size_t index = 0; index < regions.size(); ++index) {
                          keys.focusNext(fixture.screen, ms::LockBinding::unbound(fixture.screen));
                          checks.expect(keys.focused() == "site" && keys.focusedOption() == index, std::format("stop {}", index));
                          static_cast<void>(keys.enterDown(fixture.screen, down, ms::LockBinding::unbound(fixture.screen)));
                          const auto asked = keys.enterUp(fixture.screen, up, ms::LockBinding::unbound(fixture.screen));
                          checks.expect(asked.has_value() && asked->has_value() && (*asked)->region == regions[index].textKey
                                            && (*asked)->requirement == regions[index].requirement,
                                        std::format("stop {} activates its region", index));
                      }
                      static_cast<void>(keys.enterDown(fixture.screen, down, ms::LockBinding::unbound(fixture.screen)));
                      keys.showImage({});
                      const auto asked = keys.enterUp(fixture.screen, up, ms::LockBinding::unbound(fixture.screen));
                      checks.expect(asked.has_value() && !asked->has_value(), "the picture gone, nothing activates");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionPackageRefusals{
    "A package with unusable regions is refused by validate()",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-validate")
            .Given("region lists that overlap, leave the picture or cannot be named", [] {})
            .When("each is validated", [] {})
            .Then("each is refused for what is wrong with it",
                  [] {
                      const Fixture      fixture;
                      mdux::spec::Checks checks;
                      const auto         refused = [&](std::string_view what, std::span<const ms::RegionHit> list, ms::SchemaError expected,
                                              ms::NodeRect bounds = nodeArea) {
                          ms::RegionSelectorSpec spec = selector;
                          spec.regions                = list;
                          const std::array<ms::CompiledNode, 1> held{ms::CompiledNode{.id = "site", .bounds = bounds, .payload = spec}};
                          ms::ScreenPackage                     screen = fixture.screen;
                          screen.nodes                                 = held;
                          const auto result                            = screen.validate();
                          checks.expect(!result.has_value() && result.error() == expected, std::format("{} is refused", what));
                      };
                      const auto changed = [](std::size_t index, auto&& edit) {
                          auto copy = regions;
                          edit(copy[index]);
                          return copy;
                      };
                      constexpr std::int32_t huge = std::numeric_limits<std::int32_t>::max();
                      checks.expect(fixture.screen.validate().has_value(), std::format("the fixture is a valid package: {}", fixture.screen.validate().has_value() ? "" : ms::describe(fixture.screen.validate().error())));
                      refused("no region", {}, ms::SchemaError::RegionListMalformed);
                      std::array<ms::RegionHit, ms::maxRegions + 1> many{};
                      many.fill(regions[0]);
                      refused("too many regions", many, ms::SchemaError::RegionListMalformed);
                      const auto repeated = changed(2, [](ms::RegionHit& hit) { hit.textKey = "STR-RIGHT"; });
                      refused("a repeated ID", repeated, ms::SchemaError::RegionListMalformed);
                      const auto overlapping = changed(1, [](ms::RegionHit& hit) { hit.x = 59; });
                      refused("one shared column", overlapping, ms::SchemaError::RegionsOverlap);
                      const auto same = changed(1, [](ms::RegionHit& hit) { hit = {"STR-MIDDLE", 0, 0, 60, 100, "SRS-MIDDLE"}; });
                      refused("the same rectangle twice", same, ms::SchemaError::RegionsOverlap);
                      const auto outside = changed(2, [](ms::RegionHit& hit) { hit.x = 141; });
                      refused("a region over the right edge", outside, ms::SchemaError::RegionOutsideImage);
                      const auto below = changed(1, [](ms::RegionHit& hit) { hit.y = 61; });
                      refused("a region into the name band", below, ms::SchemaError::RegionOutsideImage);
                      const auto thin = changed(1, [](ms::RegionHit& hit) { hit.width = 31; });
                      refused("a region too thin", thin, ms::SchemaError::RegionTooSmall);
                      const auto negative = changed(0, [](ms::RegionHit& hit) { hit.x = -1; });
                      refused("a negative position", negative, ms::SchemaError::RegionTooSmall);
                      const auto overflowing = changed(2, [](ms::RegionHit& hit) { hit = {"STR-LEFT", huge, huge, huge, huge, "SRS-LEFT"}; });
                      refused("coordinates that would overflow", overflowing, ms::SchemaError::RegionTooSmall);
                      refused("a node narrower than its picture", regions, ms::SchemaError::ImageExtentMismatch,
                              {nodeArea.x, nodeArea.y, nodeArea.width - 1, nodeArea.height});
                      const auto unnamed = changed(0, [](ms::RegionHit& hit) { hit.requirement = ""; });
                      ms::RegionSelectorSpec spec = selector;
                      spec.regions                = unnamed;
                      const std::array<ms::CompiledNode, 1> held{ms::CompiledNode{.id = "site", .bounds = nodeArea, .payload = spec}};
                      ms::ScreenPackage                     screen = fixture.screen;
                      screen.nodes                                 = held;
                      checks.expect(!screen.validate().has_value(), "a region with no requirement is refused");
                      ms::ScreenPackage unapproved     = fixture.screen;
                      unapproved.approvedImagePackages = {};
                      checks.expect(!unapproved.validate().has_value(), "a selector over an unapproved picture is refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionSelection{
    "A selection is a region of the list, shown by shape inside that region only",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-selection")
            .Given("a bound picture and choice slots", [] {})
            .When("each region is selected and drawn", [] {})
            .Then("an index outside the list is refused and the marks lie in the selected region",
                  [] {
                      const Fixture      fixture;
                      mdux::spec::Checks checks;
                      const auto         bound = [&](std::span<const ms::ChoiceSlot> slots) {
                          return ms::ChoiceBinding::create(fixture.screen, slots);
                      };
                      const std::array<ms::ChoiceSlot, 1> past{{{.nodeId = "site", .value = 3}}};
                      const auto                          refused = bound(past);
                      checks.expect(!refused.has_value() && refused.error() == ms::ScreenError::ChoiceOutOfRange, "no fourth region");
                      static constexpr std::array<std::optional<bool>, 1> items{true};
                      const std::array<ms::ChoiceSlot, 1>                 listed{{{.nodeId = "site", .checked = items}}};
                      checks.expect(!bound(listed).has_value(), "it is not a checklist");

                      Recorded   scratch;
                      auto       idle  = scratch.list();
                      const auto first = ms::render(fixture.screen, idle, {}, fixture.binding);
                      Assertions::require(first.has_value(), "the idle frame was refused");
                      const std::size_t resting = idle.vertices().size();
                      for (std::uint32_t index = 0; index < regions.size(); ++index) {
                          const std::array<ms::ChoiceSlot, 1> slots{{{.nodeId = "site", .value = index}}};
                          const auto                          choice = bound(slots);
                          Assertions::require(choice.has_value(), "a region of the list did not bind");
                          Recorded   own;
                          auto       list  = own.list();
                          const auto frame = ms::render(fixture.screen, list, mdux::spec::localeOf(fixture.screen, fixture.text), fixture.binding, {}, {}, {}, {}, {}, {}, {}, *choice);
                          Assertions::require(frame.has_value(), "the selected frame was refused: {}", frame.has_value() ? "" : ms::describe(frame.error()));
                          const ms::NodeRect area = ms::regionArea(selector, nodeArea, index);
                          checks.expect(list.vertices().size() > resting, "a selection draws more than none");
                          for (std::size_t vertex = resting; vertex < list.vertices().size(); ++vertex) {
                              const auto& point = list.vertices()[vertex];
                              if (point.y >= static_cast<float>(nodeArea.y + imageHeight)) {
                                  continue;  // the name, written in the band under the picture
                              }
                              checks.expect(point.x >= static_cast<float>(area.x) && point.x <= static_cast<float>(area.x + area.width)
                                                && point.y >= static_cast<float>(area.y) && point.y <= static_cast<float>(area.y + area.height),
                                            std::format("a mark of region {} lies outside it", index));
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionSingleMark{
    "A mark over the only region of a selector lies over that region and not the node",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-single-mark")
            .Given("a selector with exactly one region, focused and pressed", [] {})
            .When("the state marks are drawn", [] {})
            .Then("they lie around the region, and no other part is named",
                  [] {
                      const Fixture                         fixture;
                      mdux::spec::Checks                    checks;
                      ms::RegionSelectorSpec                one = selector;
                      one.regions                             = std::span{regions}.subspan(1, 1);
                      const std::array<ms::CompiledNode, 1> held{ms::CompiledNode{.id = "site", .bounds = nodeArea, .payload = one}};
                      ms::ScreenPackage                     screen = fixture.screen;
                      screen.nodes                                 = held;
                      Assertions::require(screen.validate().has_value(), "the one-region screen is valid");
                      const ms::NodeRect area = ms::regionArea(one, nodeArea, 0);

                      Recorded   scratch;
                      auto       idle  = scratch.list();
                      const auto first = ms::render(screen, idle, {}, fixture.binding);
                      Assertions::require(first.has_value(), "the idle frame was refused");
                      const std::size_t resting = idle.vertices().size();
                      for (const auto state : {ms::InteractionState::Focused, ms::InteractionState::Pressed}) {
                          const std::array<ms::StateSlot, 1> slots{{{.nodeId = "site", .interaction = static_cast<std::uint8_t>(state)}}};
                          const auto                         marks = ms::StateBinding::create(screen, slots);
                          Assertions::require(marks.has_value(), "the state binds");
                          Recorded   own;
                          auto       list  = own.list();
                          const auto frame = ms::render(screen, list, {}, fixture.binding, {}, {}, {}, {}, {}, {}, marks.value());
                          Assertions::require(frame.has_value(), "the marked frame was refused");
                          checks.expect(list.vertices().size() > resting, "a mark is drawn");
                          const auto reach = static_cast<float>(ms::regionHaloWidth);
                          for (std::size_t vertex = resting; vertex < list.vertices().size(); ++vertex) {
                              const auto& point = list.vertices()[vertex];
                              if (point.y >= static_cast<float>(nodeArea.y + imageHeight)) {
                                  continue;  // the name, written in the band under the picture
                              }
                              checks.expect(point.x >= static_cast<float>(area.x) - reach && point.x <= static_cast<float>(area.x + area.width) + reach
                                                && point.y >= static_cast<float>(area.y) - reach
                                                && point.y <= static_cast<float>(area.y + area.height) + reach,
                                            "a mark of the only region lies outside it");
                          }
                      }
                      const std::array<ms::StateSlot, 1> second{{{.nodeId = "site", .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused), .option = 1}}};
                      const auto                         refused = ms::StateBinding::create(screen, second);
                      checks.expect(!refused.has_value() && refused.error() == ms::ScreenError::ChoiceOutOfRange, "there is no second region to mark");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionUnseenMarks{
    "A selector whose picture is not drawn carries no state mark",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-unseen-marks")
            .Given("a selector marked focused, pressed and selected", [] {})
            .When("it is rendered with no picture, and with another screen's", [] {})
            .Then("nothing is drawn over the empty place, and the picture brings the marks back",
                  [] {
                      const Fixture      fixture;
                      const Fixture      other{"other"};
                      mdux::spec::Checks checks;
                      const std::array<ms::ChoiceSlot, 1> chosen{{{.nodeId = "site", .value = 1}}};
                      const auto                          choice = ms::ChoiceBinding::create(fixture.screen, chosen);
                      Assertions::require(choice.has_value(), "the selection binds");
                      for (const auto state : {ms::InteractionState::Focused, ms::InteractionState::Pressed}) {
                          const std::array<ms::StateSlot, 1> slots{{{.nodeId = "site", .interaction = static_cast<std::uint8_t>(state), .option = 1}}};
                          const auto                         marks = ms::StateBinding::create(fixture.screen, slots);
                          Assertions::require(marks.has_value(), "the state binds");
                          Recorded   bare;
                          auto       list  = bare.list();
                          const auto frame = ms::render(fixture.screen, list, {}, {}, {}, {}, {}, {}, {}, {}, *marks, *choice);
                          checks.expect(frame.has_value() && frame->deferred == 1 && frame->decorated == 0 && list.vertices().empty(),
                                        "no picture: deferred, undecorated and empty");
                          Recorded   shown;
                          auto       drawn  = shown.list();
                          const auto seen   = ms::render(fixture.screen, drawn, mdux::spec::localeOf(fixture.screen, fixture.text), fixture.binding, {}, {}, {}, {}, {}, {}, *marks, *choice);
                          checks.expect(seen.has_value() && seen->decorated == 1 && !drawn.vertices().empty(), "with the picture the mark is drawn");
                          Recorded   wrong;
                          auto       refused = wrong.list();
                          const auto other_  = ms::render(fixture.screen, refused, mdux::spec::localeOf(fixture.screen, fixture.text), other.binding, {}, {}, {}, {}, {}, {}, *marks, *choice);
                          checks.expect(!other_.has_value() && other_.error() == ms::ScreenError::ImageNotApproved, "another picture refuses the frame");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

/// A frame of `fixture`'s selector with region `selected` chosen (or none) and `state` on region `marked` (or none).
struct Drawn {
    std::vector<mdux::draw::UiVertex> vertices;
    ms::ScreenError                   error{};
    bool                              ok{false};
    ms::FrameStats                    stats{};
};
[[nodiscard]] Drawn frameOf(const Fixture&         fixture,
                            const ms::TextBinding& text,
                            const ms::ImageBinding& image,
                            std::optional<std::uint32_t> selected,
                            std::optional<std::pair<ms::InteractionState, std::uint8_t>> state = std::nullopt) {
    Recorded                            own;
    auto                                list = own.list();
    const std::array<ms::ChoiceSlot, 1> chosen{{{.nodeId = "site", .value = selected.value_or(0)}}};
    const auto                          choice = ms::ChoiceBinding::create(fixture.screen, std::span{chosen}.first(selected.has_value() ? 1U : 0U));
    Assertions::require(choice.has_value(), "the selection did not bind");
    const std::array<ms::StateSlot, 1> marked{
        {{.nodeId = "site", .interaction = static_cast<std::uint8_t>(state.has_value() ? state->first : ms::InteractionState::Enabled), .option = state.has_value() ? state->second : std::uint8_t{0}}}};
    const auto marks = ms::StateBinding::create(fixture.screen, std::span{marked}.first(state.has_value() ? 1U : 0U));
    Assertions::require(marks.has_value(), "the state did not bind");
    Drawn result;
    // The words are joined without a throw: a package this screen did not approve is the refusal this helper reports.
    ms::LocaleBinding languages;
    if (text.bound()) {
        const std::array<ms::TextBinding, 1> members{text};
        const auto                           joined = ms::LocaleBinding::from(fixture.screen, members, 0);
        if (!joined.has_value()) {
            result.error = joined.error();
            return result;
        }
        languages = *joined;
    }
    const auto frame = ms::render(fixture.screen, list, languages, image, {}, {}, {}, {}, {}, {}, *marks, *choice);
    result.ok        = frame.has_value();
    if (frame.has_value()) {
        result.stats = *frame;
    } else {
        result.error = frame.error();
    }
    result.vertices.assign(list.vertices().begin(), list.vertices().end());
    return result;
}

[[nodiscard]] std::size_t inBand(const Drawn& frame) {
    const float top = static_cast<float>(nodeArea.y + imageHeight);
    return static_cast<std::size_t>(std::ranges::count_if(frame.vertices, [&](const mdux::draw::UiVertex& vertex) { return vertex.y >= top; }));
}

/// `fixture`'s screen drawn with a selection while the host states `stated` as its role ("" for none).
[[nodiscard]] Drawn frameAs(const Fixture& fixture, const ms::TextBinding& text, std::string_view stated) {
    Recorded                            own;
    auto                                list = own.list();
    const std::array<ms::ChoiceSlot, 1> chosen{{{.nodeId = "site", .value = 1U}}};
    const auto                          choice = ms::ChoiceBinding::create(fixture.screen, chosen);
    Assertions::require(choice.has_value(), "the selection did not bind");
    const ms::LockBinding locks = stated.empty() ? ms::LockBinding::unbound(fixture.screen) : ms::LockBinding::unbound(fixture.screen).operatingAs(stated);
    Drawn                 result;
    const auto            frame = ms::render(fixture.screen, list, mdux::spec::localeOf(fixture.screen, text), fixture.binding, {}, {}, {}, {}, {}, {}, {}, *choice, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                  {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, locks);
    result.ok = frame.has_value();
    if (frame.has_value()) {
        result.stats = *frame;
    } else {
        result.error = frame.error();
    }
    result.vertices.assign(list.vertices().begin(), list.vertices().end());
    return result;
}

const mdux::spec::Register regionRoles{
    "A role variant holding a RegionSelector is refused first for a role not stated, and keeps its region refusals under its own",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-roles")
            .Given("the region screen compiled for the service role", [] {})
            .When("it is drawn and pressed as no role, another role and its own", [] {})
            .Then("only its own role draws or resolves, and the region refusals still apply there",
                  [] {
                      const Fixture      fixture{"body", {}, "service"};
                      mdux::spec::Checks checks;
                      const auto         own = frameAs(fixture, fixture.text, "service");
                      checks.expect(own.ok && !own.vertices.empty(), "its own role draws the named selection");
                      for (const std::string_view stated : {"", "clinician", "Service"}) {
                          const auto refused = frameAs(fixture, fixture.text, stated);
                          checks.expect(!refused.ok && refused.error == ms::ScreenError::RoleNotStated && refused.vertices.empty(),
                                        std::format("'{}' is refused with nothing left drawn", stated));
                          const auto none = frameAs(fixture, {}, stated);
                          checks.expect(!none.ok && none.error == ms::ScreenError::RoleNotStated,
                                        std::format("'{}' with no text is the role's refusal, not the region's", stated));
                      }
                      const auto unnamed = frameAs(fixture, {}, "service");
                      checks.expect(!unnamed.ok && unnamed.error == ms::ScreenError::RegionTextUnbound && unnamed.vertices.empty(),
                                    "under its own role a selection with no text is still refused");
                      const auto point = [&](std::string_view stated) {
                          const ms::LockBinding locks = stated.empty() ? ms::LockBinding::unbound(fixture.screen) : ms::LockBinding::unbound(fixture.screen).operatingAs(stated);
                          const auto            resolved = ms::resolvePress(fixture.screen, nodeArea.x + 59, nodeArea.y + 30, locks, {}, {}, {}, {}, {}, {}, fixture.binding);
                          return resolved.has_value() && resolved->has_value();
                      };
                      checks.expect(point("service") && !point("") && !point("clinician"), "a press resolves only for the role the screen was compiled for");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionStates{
    "A RegionSelector is drawn, or refused, for each state of what it needs, and a selection is never drawn unnamed",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-states")
            .Given("a selector, its picture and its names, each present or missing in turn", [] {})
            .When("it is rendered, marked focused and selected", [] {})
            .Then("it is deferred, drawn without a selection, drawn with a named one, or refused whole",
                  [] {
                      const Fixture      fixture;
                      mdux::spec::Checks checks;
                      const auto         none = frameOf(fixture, {}, {}, std::nullopt);
                      checks.expect(none.ok && none.stats.deferred == 1 && none.vertices.empty(), "nothing bound: deferred and empty");
                      const auto idle = frameOf(fixture, fixture.text, fixture.binding, std::nullopt);
                      checks.expect(idle.ok && idle.stats.deferred == 0 && !idle.vertices.empty(), "the picture alone: drawn with no selection");
                      const auto idleBare = frameOf(fixture, {}, fixture.binding, std::nullopt);
                      checks.expect(idleBare.ok && idleBare.vertices.size() == idle.vertices.size(), "no selection needs no words");

                      const auto named = frameOf(fixture, fixture.text, fixture.binding, 1U);
                      checks.expect(named.ok && named.vertices.size() > idle.vertices.size() && inBand(named) > inBand(idle),
                                    "a selection is a ring and a name in the band");
                      const auto unnamed = frameOf(fixture, {}, fixture.binding, 1U);
                      checks.expect(!unnamed.ok && unnamed.error == ms::ScreenError::RegionTextUnbound && unnamed.vertices.empty(),
                                    "a selection with no text is refused, and nothing is left drawn");
                      const Fixture other{"other"};
                      const auto    elsewhere = frameOf(fixture, fixture.text, other.binding, 1U);
                      checks.expect(!elsewhere.ok && elsewhere.error == ms::ScreenError::ImageNotApproved, "another picture is refused");

                      const Fixture missing{"body", "missing"};
                      const auto    lacking = frameOf(missing, missing.text, missing.binding, 1U);
                      checks.expect(!lacking.ok && lacking.vertices.empty(), "a name missing from the package is refused");
                      checks.expect(frameOf(missing, missing.text, missing.binding, 0U).ok, "while another region's name still draws");
                      const Fixture blank{"body", "blank"};
                      const auto    empty = frameOf(blank, blank.text, blank.binding, 1U);
                      checks.expect(!empty.ok && empty.error == ms::ScreenError::RegionNameBlank && empty.vertices.empty(), "a name that draws nothing is refused");
                      const Fixture wide{"body", "long"};
                      const auto    over = frameOf(wide, wide.text, wide.binding, 1U);
                      checks.expect(!over.ok && over.error == ms::ScreenError::TextOverflowsNode && over.vertices.empty(), "a name wider than its band is refused");
                      // Another locale's package is not this screen's.
                      const auto changed = frameOf(fixture, blank.text, fixture.binding, 1U);
                      checks.expect(!changed.ok && changed.error == ms::ScreenError::PackageNotApproved, "a package the screen did not approve is refused");

                      // Focus and a press mark a region and do not select it: no ring of the selection, no name.
                      for (const auto state : {ms::InteractionState::Focused, ms::InteractionState::Pressed}) {
                          const auto marked = frameOf(fixture, fixture.text, fixture.binding, std::nullopt, std::pair{state, std::uint8_t{1}});
                          checks.expect(marked.ok && marked.vertices.size() > idle.vertices.size() && inBand(marked) == inBand(idle),
                                        "a mark is drawn and writes no name");
                          checks.expect(marked.vertices.size() != named.vertices.size() || marked.vertices != named.vertices, "and is not the selection");
                          const auto both = frameOf(fixture, fixture.text, fixture.binding, 1U, std::pair{state, std::uint8_t{1}});
                          checks.expect(both.ok && both.vertices.size() > named.vertices.size(), "a selected region can also be marked");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionLocked{
    "A locked screen takes no press on a RegionSelector",
    "evidence-unit",
    [] {
        return speclab::Test("medui-region-locked")
            .Given("a selector beside a screen lock", [] {})
            .When("a region is pressed with the lock engaged and open", [] {})
            .Then("only the open lock lets a press or a key reach it",
                  [] {
                      const Fixture                         fixture;
                      const std::array<ms::CompiledNode, 2> held{
                          nodes[0],
                          ms::CompiledNode{.id      = "guard",
                                           .bounds  = {20, 150, 320, 48},
                                           .payload = ms::ScreenLockSpec{.requirement = "SRS-LK",
                                                                         .source      = "ui.lock",
                                                                         .labelKey    = "STR-A",
                                                                         .mode        = ms::LockMode::Lock,
                                                                         .unlock      = ms::UnlockGesture::HoldToUnlock,
                                                                         .holdMs      = 2000}}};
                      ms::ScreenPackage screen = fixture.screen;
                      screen.nodes             = held;
                      const std::array<ms::LockSlot, 1> open{{{.nodeId = "guard", .locked = false}}};
                      const auto                        unlocked = ms::LockBinding::create(screen, open);
                      Assertions::require(unlocked.has_value(), "the lock did not bind");
                      mdux::spec::Checks checks;
                      const ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                      const ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                      const std::int32_t x       = nodeArea.x + 5;
                      const std::int32_t y       = nodeArea.y + 5;
                      const auto         silent  = ms::LockBinding::unbound(screen);
                      const std::array<ms::LockSlot, 1> shut{{{.nodeId = "guard", .locked = true}}};
                      const auto                        closed = ms::LockBinding::create(screen, shut);
                      Assertions::require(closed.has_value(), "the lock did not bind");
                      const auto press = [&](const ms::LockBinding& locks) {
                          return ms::resolvePress(screen, x, y, locks, {}, {}, {}, {}, {}, {}, fixture.binding);
                      };
                      for (const ms::LockBinding& engaged : {ms::LockBinding{}, silent, *closed}) {
                          const auto locked = press(engaged);
                          checks.expect(locked.has_value() && !locked->has_value(), "locked, nothing resolves");

                          ms::KeyboardOperator keys;
                          keys.showImage(fixture.binding);
                          keys.enter(screen, engaged);
                          keys.focusNext(screen, engaged);
                          checks.expect(keys.focused().empty(), "locked, no region is a stop");
                          static_cast<void>(keys.enterDown(screen, down, engaged));
                          const auto asked = keys.enterUp(screen, up, engaged);
                          checks.expect(!asked.has_value() || !asked->has_value(), "locked, no key activates");
                      }
                      const auto taken = press(*unlocked);
                      checks.expect(taken.has_value() && taken->has_value() && (*taken)->region == "STR-RIGHT", "open");

                      ms::KeyboardOperator keys;
                      keys.showImage(fixture.binding);
                      keys.focusNext(screen, *unlocked);
                      checks.expect(keys.focused() == "site", "open, a region is a stop");
                      static_cast<void>(keys.enterDown(screen, down, *unlocked));
                      const auto after = keys.enterUp(screen, up, *closed);
                      checks.expect(!after.has_value() || !after->has_value(), "locked between down and up, nothing activates");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
