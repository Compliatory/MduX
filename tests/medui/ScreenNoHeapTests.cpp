// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-22
//
// MduX — tests/medui
// Role: Layer 1 of issue #199: render() makes no `operator new` call, proved by interposition.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only, no allocation)
// Compliance: ADR-012 What a compiled screen emits, and which parts are committed
// LLM: Layer 1 proof that ScreenRuntime render() never calls operator new (#199), incl. trace, reading, status and
//      field bindings. Any new binding needs a scenario here; screen.noheap.symbolScan is layer 2.
//
// "The draw path does not allocate" is easy to claim and easy to break silently - a `std::vector` in
// a helper, a `std::string` on an error path, a `std::function` somebody found convenient. This
// binary replaces the global `operator new` family with counting versions and measures instead.
//
// The interposition is shared with the ML suite; `tests/framework/CountingAllocations.hpp` says what
// it catches and what it does not, and why the symbol scan is not redundant with it.

import std;
import speclab;
import mdux.core.units;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.image.schema;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.generated.screen_schedule_panel;
import mdux.medui.generated.screen_timer_panel;
import mdux.medui.generated.screen_container_layout;
import mdux.medui.generated.screen_gallery_layout;
import mdux.medui.generated.screen_gallery_readings;
import mdux.medui.generated.screen_patient_panel;
import mdux.medui.generated.screen_infusion_frame;
import mdux.medui.generated.screen_infusion_home;
import mdux.medui.generated.screen_infusion_drug;
import mdux.medui.generated.screen_infusion_drug_dialog;
import mdux.medui.generated.screen_infusion_rate;
import mdux.medui.generated.screen_infusion_bolus;
import mdux.medui.generated.screen_infusion_limits;
import mdux.medui.generated.screen_infusion_alarms;
import mdux.medui.generated.screen_infusion_device;
import mdux.medui.generated.screen_trend_panel;
import mdux.medui.input;
import mdux.medui.limits;
import mdux.medui.schema;
import mdux.medui.reading;
import mdux.medui.confirm;
import mdux.medui.lock;
import mdux.medui.quantity;
import mdux.medui.screen;
import mdux.medui.trace;
import mdux.medui.viewport;
import mdux.text.schema;
import mdux.theme.schema;

#include "../framework/SpecLabBridge.hpp"

// The interposition itself. Included by exactly one translation unit in this binary.
#include "../framework/CountingAllocations.hpp"
#include "../support/LocaleOf.hpp"

namespace {

using speclab::core::Assertions;

namespace ms = mdux::medui;

constexpr mdux::draw::DrawBudget budget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};

constexpr ms::PanelSpec panel{.colorToken = "Theme.Colors.TopbarBackground"};
constexpr ms::LabelSpec label{.textKey = "STR-TITLE", .colorToken = "Theme.Colors.Title"};
constexpr ms::ClockSpec clock{.format = ms::ClockFormat::TimeSeconds};
constexpr ms::DividerSpec   divider{.colorToken = "Theme.Colors.Neutral", .orientation = ms::Orientation::Horizontal};
constexpr ms::ParagraphSpec paragraph{
    .textKey = "STR-TITLE", .colorToken = "Theme.Colors.Title", .maxLines = 1, .overflow = ms::TextOverflow::Refuse};

constexpr std::array<ms::IconRect, 2> iconRects{ms::IconRect{.x = 0, .y = 0, .width = 8, .height = 4},
                                                ms::IconRect{.x = 0, .y = 4, .width = 4, .height = 4}};
constexpr ms::IconSpec                icon{.iconId = "probe", .colorToken = "Theme.Colors.Title", .rects = iconRects};

// Every alternative the walk can take: those it draws, and those it defers. A screen of panels alone
// would leave the deferred branch - the one that touches a variant it does not draw - unmeasured.
constexpr std::array<ms::CompiledNode, 6> nodes{
    ms::CompiledNode{ .id = "back",  .bounds = {0, 0, 400, 40}, .payload = panel},
    ms::CompiledNode{.id = "title",  .bounds = {8, 8, 200, 24}, .payload = label},
    ms::CompiledNode{.id = "clock", .bounds = {8, 40, 120, 24}, .payload = clock},
    ms::CompiledNode{ .id = "rule",  .bounds = {0, 70, 400, 2}, .payload = divider},
    ms::CompiledNode{ .id = "body", .bounds = {8, 80, 200, 24}, .payload = paragraph},
    ms::CompiledNode{ .id = "mark",    .bounds = {8, 112, 8, 8}, .payload = icon}
};

constexpr std::array defaultApprovals{
    ms::TextPackageApproval{.locale = "en-US", .packageId = "noheap-text", .packageSha256 = {1}}
};

constexpr std::array iconApprovals{ms::IconPackageApproval{.packageId = "noheap-symbols", .packageSha256 = {2}}};

constexpr ms::ScreenPackage screen{.id                   = "noheap",
                                   .schemaVersion        = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth         = 400,
                                   .surfaceHeight        = 300,
                                   .approvedTextPackages = defaultApprovals,
                                   .nodes                = nodes,
                                   .budget               = budget,
                                   .approvedIconPackages = iconApprovals};

static_assert(screen.validate().has_value(), "the screen under measurement must be one a device could hold");

const mdux::spec::Register choicesAllocateNothing{
    "Binding, drawing, pressing and keyboard-operating choice controls allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-choice")
            .Given("a screen carrying a Switch and a RadioGroup", [] {})
            .When("every value is bound and drawn, every pixel is pressed and every option is traversed", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<std::string_view, 2> states{"STR-OFF", "STR-ON"};
                      static constexpr std::array<std::string_view, 3> options{"STR-1", "STR-2", "STR-3"};
                      static constexpr std::array<ms::CompiledNode, 2> choiceNodes{
                          ms::CompiledNode{.id      = "lamp",
                                           .bounds  = {0, 0, 100, 28},
                                           .payload = ms::ChoiceSpec{.kind        = ms::ChoiceKind::Switch,
                                           .requirement = "REQ-NH-CH",
                                           .source      = "LAMP",
                                           .colorToken  = "Theme.Colors.Title",
                                           .keys        = states} },
                          ms::CompiledNode{.id      = "mode",
                                           .bounds  = {0, 30, 100, 84},
                                           .payload = ms::ChoiceSpec{.kind        = ms::ChoiceKind::RadioGroup,
                                           .requirement = "REQ-NH-CH",
                                           .source      = "MODE",
                                           .colorToken  = "Theme.Colors.Title",
                                           .orientation = ms::Orientation::Vertical,
                                           .keys        = options}}
                      };
                      // Rings and knobs are tessellated, so these take more than the plain rectangles do.
                      static constexpr mdux::draw::DrawBudget roomy{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 16};
                      static constexpr ms::ScreenPackage      choiceScreen{.id                   = "noheap-choice",
                                                                           .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth         = 100,
                                                                           .surfaceHeight        = 120,
                                                                           .approvedTextPackages = defaultApprovals,
                                                                           .nodes                = choiceNodes,
                                                                           .budget               = roomy};
                      static_assert(choiceScreen.validate().has_value(), "the no-heap choice screen must be one a device could hold");

                      static std::array<mdux::draw::UiVertex, 2048>  vertices{};
                      static std::array<mdux::draw::Index, 3072>     indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};
                      auto                                           created = mdux::draw::DrawList::create(vertices, indices, commands, roomy);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      std::array<ms::ChoiceSlot, 2> slots{ms::ChoiceSlot{.nodeId = "lamp"}, ms::ChoiceSlot{.nodeId = "mode"}};
                      std::size_t                   drawn    = 0;
                      std::size_t                   refused  = 0;
                      std::size_t                   resolved = 0;
                      ms::KeyboardOperator          keys;
                      const std::size_t             before = allocations();
                      for (std::uint32_t value = 0; value < 4; ++value) {
                          slots[1].value     = value;
                          const auto binding = ms::ChoiceBinding::create(choiceScreen, slots);
                          if (!binding.has_value()) {
                              refused += binding.error() == ms::ScreenError::ChoiceOutOfRange ? 1U : 0U;
                              continue;
                          }
                          list.reset();
                          if (ms::render(choiceScreen, list, {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding).has_value()) {
                              ++drawn;
                          }
                      }
                      for (std::int32_t y = 0; y < choiceScreen.surfaceHeight; ++y) {
                          for (std::int32_t x = 0; x < choiceScreen.surfaceWidth; ++x) {
                              const auto press = ms::resolvePress(choiceScreen, x, y, ms::LockBinding::unbound(choiceScreen));
                              resolved        += press.has_value() && press->has_value() ? 1U : 0U;
                          }
                      }
                      for (int stop = 0; stop < 8; ++stop) {
                          keys.focusNext(choiceScreen, ms::LockBinding::unbound(choiceScreen));
                          (void)keys.enterDown(choiceScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(choiceScreen));
                          (void)keys.enterUp(choiceScreen, {.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(choiceScreen));
                      }
                      const std::size_t after = allocations();

                      checks.expect(drawn == 3, std::format("the group's three values are drawn, got {}", drawn));
                      checks.expect(refused == 1, std::format("the fourth option is refused, got {}", refused));
                      checks.expect(resolved == 100 * (28 + 84), std::format("every pixel of the controls resolves, got {}", resolved));
                      checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};


/// A 4 x 6 face of printable ASCII, so any symbol a fixture draws is in it.
[[nodiscard]] mdux::font::FontPackage printableFont() {
    mdux::font::FontPackage built;
    built.id                     = "noheap-range";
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

const mdux::spec::Register patientBannerAllocatesNothing{
    "Binding and drawing the committed patient banner allocates nothing (#547)", "noheap", [] {
        return speclab::Test("screen-patient-banner-no-allocation")
            .Given("the committed patient screen with its vi-VN package and a fictitious identity", [] {})
            .When("it is bound, refused, marked stale and drawn over and over", [] {})
            .Then("frames are drawn and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& panel     = mdux::medui::generated::screen_patient_panel::screen;
                const auto               font      = mdux::font::FontPackage::parse(read("generated/font/dejavu-patient/package.json"));
                const std::string        canonical = read("generated/text/patient-panel-vi-vn/package.json");
                const auto               text      = mdux::text::TextPackage::parse(canonical);
                const std::string        sidecar   = read("generated/text/patient-panel-vi-vn/runs.bin");
                speclab::core::Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
                const auto bound = ms::TextBinding::create(panel,
                                                           *font,
                                                           *text,
                                                           std::as_bytes(std::span{canonical.data(), canonical.size()}),
                                                           std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                static std::array<mdux::draw::UiVertex, 8192>   vertices{};
                static std::array<mdux::draw::Index, 12288>     indices{};
                static std::array<mdux::draw::DrawCommand, 256> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, panel.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                static constexpr std::u32string_view name = U"DOE TEST, Jane";
                static constexpr std::u32string_view padded = U" DOE";
                static constexpr std::u32string_view number = U"TEST-000000";
                std::array slots{ms::PatientSlot{.nodeId      = "identity",
                                                 .name        = name,
                                                 .identifier  = number,
                                                 .dateOfBirth = ms::CivilDate{.year = 2000, .month = 1, .day = 1},
                                                 .confirmed   = true}};
                const std::array refused{ms::PatientSlot{.nodeId      = "identity",
                                                         .name        = padded,
                                                         .identifier  = number,
                                                         .dateOfBirth = ms::CivilDate{.year = 2000, .month = 1, .day = 1},
                                                         .confirmed   = true}};
                std::array states{ms::StateSlot{.nodeId = "identity", .quality = static_cast<std::uint8_t>(ms::DataQuality::Stale)}};

                std::size_t       drawn  = 0;
                std::size_t       turned = 0;
                // Joined before the window: the set is proved once, as a host does, and drawing from it allocates nothing.
                const auto locales = mdux::spec::localeOf(panel, *bound);
                const std::size_t before = allocations();
                for (std::uint32_t round = 0; round < 3; ++round) {
                    slots[0].confirmed  = round == 0;
                    const auto patients = ms::PatientBinding::create(panel, slots);
                    const auto marked   = ms::StateBinding::create(panel, std::span{states}.first(round == 2 ? 1 : 0));
                    const auto rejected = ms::PatientBinding::create(panel, refused);
                    turned += !rejected.has_value() && rejected.error() == ms::ScreenError::PatientValueBlank ? 1 : 0;
                    list.reset();
                    if (patients.has_value() && marked.has_value()) {
                        const auto frame = ms::render(panel, list, locales, {}, {}, {}, {}, {}, {}, {}, *marked, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                      {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *patients);
                        drawn += frame.has_value() ? 1 : 0;
                    }
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 3 && turned == 3, std::format("every frame is drawn and every blank refused, got {} {}", drawn, turned));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};


const mdux::spec::Register switchingLocalesAllocatesNothing{
    "Selecting a locale, drawing in it and refusing a selection past the set allocates nothing (#557)", "noheap", [] {
        return speclab::Test("screen-locale-switch-no-allocation")
            .Given("a screen approving three locales, proved once", [] {})
            .When("each is selected and drawn, a stale key is refused and an index past the set is offered", [] {})
            .Then("frames are drawn and the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;
                      static const mdux::font::FontPackage font = [] {
                          mdux::font::FontPackage built;
                          built.id                     = "noheap-ui";
                          built.unitsPerEm             = 1000;
                          built.pixelSize              = 10;
                          built.locales                = {"en-US"};
                          built.atlas.path             = "atlas.bin";
                          built.atlas.width            = 8;
                          built.atlas.height           = 8;
                          built.atlas.byteLength       = 64;
                          built.atlas.sha256           = std::string(64, 'a');
                          built.atlas.occupancyPercent = 25;
                          built.glyphs                 = {{.codePoint       = U'A',
                                                           .glyphIndex      = 4,
                                                           .advanceWidth    = 700,
                                                           .leftSideBearing = 0,
                                                           .x               = 0,
                                                           .y               = 0,
                                                           .width           = 4,
                                                           .height          = 6,
                                                           .bitmapOriginX   = 0,
                                                           .bitmapOriginY   = 6}};
                          built.restrictedCharset      = {{.first = U'A', .last = U'A'}};
                          return built;
                      }();
                      static const std::array<std::byte, 6> records{};
                      static const std::array<std::string_view, 3> tags{"en-US", "fr-FR", "vi-VN"};
                      static const std::array<mdux::text::TextPackage, 3> texts = [] {
                          std::array<mdux::text::TextPackage, 3> built;
                          for (std::size_t index = 0; index < built.size(); ++index) {
                              built[index].header.id         = std::format("noheap-text-{}", tags[index]);
                              built[index].header.kind       = std::string{mdux::text::packageKind};
                              built[index].atlasId           = "noheap-ui";
                              built[index].locale            = std::string{tags[index]};
                              built[index].sidecarPath       = "runs.bin";
                              built[index].sidecarByteLength = records.size();
                              built[index].sidecarSha256     = mdux::evidence::sha256(records);
                              built[index].runs.push_back(
                                  mdux::text::TextRun{.id = "STR-TITLE", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                          }
                          return built;
                      }();
                      static const std::array<std::string, 3> json = [] {
                          std::array<std::string, 3> built;
                          for (std::size_t index = 0; index < built.size(); ++index) {
                              built[index] = texts[index].write().value_or(std::string{});
                          }
                          return built;
                      }();
                      std::array<ms::TextPackageApproval, 3> approvals{};
                      std::array<ms::LocalePackages, 3>      members{};
                      for (std::size_t index = 0; index < 3; ++index) {
                          approvals[index] = {.locale = texts[index].locale, .packageId = texts[index].header.id, .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{json[index]}))};
                          members[index]   = {.font = &font, .text = &texts[index], .packageJson = std::as_bytes(std::span{json[index]}), .runs = records, .roleFonts = {}};
                      }
                      ms::ScreenPackage owned    = screen;
                      owned.approvedTextPackages = approvals;
                      const auto joined          = ms::LocaleBinding::create(owned, members, 0);
                      if (!joined.has_value()) {
                          checks.expect(false, "the set joins");
                          checks.raise();
                          return;
                      }
                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};
                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      std::size_t       drawn   = 0;
                      std::size_t       refused = 0;
                      std::size_t       stale   = 0;
                      ms::HeldRepeat    held;
                      const std::size_t before = allocations();
                      for (std::uint32_t round = 0; round < 9; ++round) {
                          const auto chosen = joined->select(owned, round % 3);
                          list.reset();
                          if (chosen.has_value()) {
                              const ms::LockBinding says = ms::LockBinding::unbound(owned).speaking(chosen->key());
                              drawn += ms::render(owned, list, *chosen, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, says).has_value() ? 1U : 0U;
                              stale += ms::render(owned, list, *joined, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, says).has_value() || chosen->key() == joined->key() ? 0U : 1U;
                              static_cast<void>(held.advance(round, ms::lockout(owned, says)));
                          }
                          refused += joined->select(owned, 3 + round).has_value() ? 0U : 1U;
                      }
                      const std::size_t after = allocations();

                      checks.expect(drawn == 9, std::format("every selected member is drawn, got {}", drawn));
                      checks.expect(refused == 9, std::format("every index past the set is refused, got {}", refused));
                      checks.expect(stale == 6, std::format("a frame of the first with another stated is refused, got {}", stale));
                      checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace

const mdux::spec::Register rangesAllocateNothing{
    "Binding, drawing, stepping, pressing and keyboard-operating range controls allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-range")
            .Given("a screen carrying a Slider, a Stepper and a RangeSlider", [] {})
            .When("their values advance, every pixel is pressed and every stop is traversed", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;

                      static const mdux::font::FontPackage font = printableFont();
                      static const std::array<std::byte, 6> records{};
                      static const mdux::text::TextPackage  text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-range-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          built.runs.push_back(
                              mdux::text::TextRun{.id = "STR-UNUSED", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr std::array<ms::CompiledNode, 3> rangeNodes{
                          ms::CompiledNode{.id      = "slider",
                                           .bounds  = {0, 0, 200, 48},
                                           .payload = ms::RangeSpec{.kind        = ms::RangeKind::Slider,
                                                                    .requirement = "REQ-NH-RG",
                                                                    .source      = "A",
                                                                    .colorToken  = "Theme.Colors.Title",
                                                                    .orientation = ms::Orientation::Horizontal,
                                                                    .minimum     = 0,
                                                                    .maximum     = 30,
                                                                    .step        = 1,
                                                                    .unitId      = "mmHg",
                                                                    .pattern     = "## mmHg"}},
                          ms::CompiledNode{.id      = "stepper",
                                           .bounds  = {0, 50, 200, 40},
                                           .payload = ms::RangeSpec{.kind           = ms::RangeKind::Stepper,
                                                                    .requirement    = "REQ-NH-RG",
                                                                    .source         = "B",
                                                                    .colorToken     = "Theme.Colors.Title",
                                                                    .wrap           = ms::WrapPolicy::Wrap,
                                                                    .minimum        = -50,
                                                                    .maximum        = 125,
                                                                    .step           = 5,
                                                                    .fractionDigits = 1,
                                                                    .unitId         = "mmHg",
                                                                    .pattern        = " ##.# mmHg"}},
                          ms::CompiledNode{.id      = "band",
                                           .bounds  = {0, 92, 200, 96},
                                           .payload = ms::RangeSpec{.kind        = ms::RangeKind::RangeSlider,
                                                                    .requirement = "REQ-NH-RG",
                                                                    .source      = "C",
                                                                    .highSource  = "D",
                                                                    .colorToken  = "Theme.Colors.Title",
                                                                    .orientation = ms::Orientation::Horizontal,
                                                                    .minimum     = 0,
                                                                    .maximum     = 100,
                                                                    .step        = 5,
                                                                    .unitId      = "percent",
                                                                    .pattern     = "### %"}}
                      };
                      static constexpr mdux::draw::DrawBudget roomy{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 32};
                      const ms::ScreenPackage                 rangeScreen{.id                   = "noheap-range",
                                                                          .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                          .surfaceWidth         = 200,
                                                                          .surfaceHeight        = 190,
                                                                          .approvedTextPackages = approvals,
                                                                          .nodes                = rangeNodes,
                                                                          .budget               = roomy};
                      const auto textBound =
                          ms::TextBinding::create(rangeScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 2048>  vertices{};
                      static std::array<mdux::draw::Index, 3072>     indices{};
                      static std::array<mdux::draw::DrawCommand, 32> commands{};
                      auto                                           created = mdux::draw::DrawList::create(vertices, indices, commands, roomy);
                      if (!textBound.has_value() || !created.has_value()) {
                          checks.expect(false, "the fixture binds");
                          checks.raise();
                          return;
                      }
                      const ms::TextBinding textBinding = *textBound;
                      mdux::draw::DrawList  list        = std::move(*created);

                      std::array<ms::RangeSlot, 3> slots{ms::RangeSlot{.nodeId = "slider"},
                                                         ms::RangeSlot{.nodeId = "stepper", .value = -50},
                                                         ms::RangeSlot{.nodeId = "band", .value = 0, .upper = 50}};
                      const auto&                  slider   = std::get<ms::RangeSpec>(rangeNodes[0].payload);
                      const auto&                  stepper  = std::get<ms::RangeSpec>(rangeNodes[1].payload);
                      std::size_t                  drawn    = 0;
                      std::size_t                  refused  = 0;
                      std::size_t                  resolved = 0;
                      ms::KeyboardOperator         keys;
                      const std::size_t            before = allocations();
                      for (std::int64_t value = 0; value < 33; ++value) {
                          slots[0].value     = value;
                          const auto binding = ms::RangeBinding::create(rangeScreen, slots);
                          if (!binding.has_value()) {
                              refused += binding.error() == ms::ScreenError::RangeValueOutOfBounds ? 1U : 0U;
                              continue;
                          }
                          list.reset();
                          if (ms::render(rangeScreen, list, mdux::spec::localeOf(rangeScreen, textBinding), {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding).has_value()) {
                              ++drawn;
                          }
                          if (const auto next = ms::steppedValue(stepper, slots[1].value, true); next.has_value()) {
                              slots[1].value = *next;
                          }
                          (void)ms::rangeKey(slider, slots[0].value, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::CaretRight});
                      }
                      for (std::int32_t y = 0; y < rangeScreen.surfaceHeight; ++y) {
                          for (std::int32_t x = 0; x < rangeScreen.surfaceWidth; ++x) {
                              const auto press = ms::resolvePress(rangeScreen, x, y, ms::LockBinding::unbound(rangeScreen));
                              resolved        += press.has_value() && press->has_value() ? 1U : 0U;
                          }
                      }
                      // ADR-060: encoder, direction, engage and layer calls allocate nothing either.
                      keys.enter(rangeScreen, ms::LockBinding::unbound(rangeScreen));
                      keys.openLayer(rangeScreen, rangeScreen, ms::LockBinding::unbound(rangeScreen));
                      keys.closeLayer(rangeScreen, ms::LockBinding::unbound(rangeScreen));
                      keys.focus(rangeScreen, "slider", ms::LockBinding::unbound(rangeScreen));
                      (void)keys.enterDown(rangeScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(rangeScreen));
                      (void)keys.enterUp(rangeScreen, {.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(rangeScreen));
                      keys.beginBatch();
                      keys.rotate(rangeScreen, {.kind = ms::RotaryKind::Turn, .detents = 3}, ms::LockBinding::unbound(rangeScreen));
                      keys.move(rangeScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::DirectionDown}, ms::LockBinding::unbound(rangeScreen));
                      (void)keys.leave();
                      keys.focusNextGroup(rangeScreen, ms::LockBinding::unbound(rangeScreen));
                      for (int stop = 0; stop < 5; ++stop) {
                          keys.focusNext(rangeScreen, ms::LockBinding::unbound(rangeScreen));
                          (void)keys.enterDown(rangeScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(rangeScreen));
                          (void)keys.enterUp(rangeScreen, {.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(rangeScreen));
                      }
                      const std::size_t after = allocations();

                      checks.expect(drawn == 31, std::format("each value of the slider is drawn, got {}", drawn));
                      checks.expect(refused == 2, std::format("the two values past the end are refused, got {}", refused));
                      checks.expect(resolved > 0, "the controls resolve presses");
                      checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register buttonFamiliesAllocateNothing{
    "Drawing, pressing, holding and keyboard-operating the button families allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-buttons")
            .Given("a screen carrying a ButtonGroup and a repeating IconButton", [] {})
            .When("it is drawn, pressed, held over injected time and operated from the keyboard", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<std::string_view, 4> keys{"STR-1", "STR-2", "STR-3", "STR-4"};
                      static constexpr std::array<ms::IconRect, 1>     square{
                          ms::IconRect{.x = 0, .y = 0, .width = 24, .height = 24}
                      };
                      static constexpr std::array<ms::CompiledNode, 2> buttonNodes{
                          ms::CompiledNode{.id      = "modes",
                                           .bounds  = {0, 0, 200, 60},
                                           .payload = ms::ButtonGroupSpec{.colorToken = "Theme.Colors.Title", .source = "s", .columns = 2, .keys = keys}},
                          ms::CompiledNode{ .id      = "next",
                                           .bounds  = {0, 70, 200, 40},
                                           .payload = ms::IconButtonSpec{.labelKey   = "STR-1",
                                           .colorToken = "Theme.Colors.Title",
                                           .source     = "s",
                                           .placement  = ms::LabelPlacement::End,
                                           .iconId     = "i",
                                           .iconWidth  = 24,
                                           .iconHeight = 24,
                                           .rects      = square,
                                           .repeat     = {.delayMs = 500, .intervalMs = 200}}                                                           }
                      };
                      static constexpr std::array<ms::TextPackageApproval, 1> approval{
                          ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = {1}}
                      };
                      static constexpr std::array<ms::IconPackageApproval, 1> symbols{
                          ms::IconPackageApproval{.packageId = "ui-symbols", .packageSha256 = {1}}
                      };
                      static constexpr mdux::draw::DrawBudget buttonBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      const ms::ScreenPackage                 buttonScreen{.id                   = "noheap-buttons",
                                                                           .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth         = 200,
                                                                           .surfaceHeight        = 110,
                                                                           .approvedTextPackages = approval,
                                                                           .nodes                = buttonNodes,
                                                                           .budget               = buttonBudget,
                                                                           .approvedIconPackages = symbols};
                      checks.expect(buttonScreen.validate().has_value(), "the screen is valid");

                      std::vector<mdux::draw::UiVertex>    vertices(buttonBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(buttonBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(buttonBudget.maxCommands);
                      auto                                 created = mdux::draw::DrawList::create(vertices, indices, commands, buttonBudget);
                      checks.expect(created.has_value(), "the list is created");
                      if (!created.has_value()) {
                          checks.raise();
                          return;
                      }
                      auto&                list = *created;
                      ms::KeyboardOperator keyboard;
                      ms::HeldRepeat       held;
                      std::size_t          drawn = 0, activations = 0;
                      const std::size_t    before = allocations();
                      for (std::uint32_t pass = 0; pass < 8; ++pass) {
                          list.reset();
                          drawn             += ms::render(buttonScreen, list).has_value() ? 1U : 0U;
                          const auto pressed = ms::resolvePress(buttonScreen, 100, 90, ms::LockBinding::unbound(buttonScreen));
                          if (pressed.has_value()) {
                              activations += held.press(*pressed, 0, ms::Lockout::NoLock).has_value() ? 1U : 0U;
                              held.moved(*pressed);
                              activations += held.advance(500, ms::Lockout::NoLock).has_value() ? 1U : 0U;
                              held.release();
                          }
                          keyboard.focusNext(buttonScreen, ms::LockBinding::unbound(buttonScreen));
                          (void)keyboard.enterDown(buttonScreen,
                                                   {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit},
                                                   ms::LockBinding::unbound(buttonScreen));
                          (void)keyboard.enterUp(buttonScreen, {.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(buttonScreen));
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 8 && activations == 16, std::format("every frame drawn and every hold activated ({}, {})", drawn, activations));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register dialogAllocatesNothing{
    "Drawing and answering a dialog allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-dialog")
            .Given("a screen carrying a MessageBox", [] {})
            .When("it is drawn, pressed and cancelled", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<ms::CompiledNode, 1> boxNodes{ms::CompiledNode{
                          .id      = "box",
                          .bounds  = {0, 0, 400, 184},
                          .payload = ms::DialogSpec{.kind     = ms::DialogKind::MessageBox,
                                                    .buttons  = ms::DialogButtons::OkCancel,
                                                    .titleKey = "STR-A",
                                                    .textKey  = "STR-B",
                                                    .source   = "box"}}};
                      static constexpr mdux::draw::DrawBudget          boxBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      const ms::ScreenPackage                          boxScreen{.id            = "noheap-dialog",
                                                                                 .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                                 .surfaceWidth  = 400,
                                                                                 .surfaceHeight = 200,
                                                                                 .nodes         = boxNodes,
                                                                                 .budget        = boxBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(boxBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(boxBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(boxBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, boxBudget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::KeyboardOperator keyboard;
                      std::size_t          answered = 0;
                      const std::size_t    before   = allocations();
                      for (std::uint32_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          (void)ms::render(boxScreen, *list);
                          const auto pressed  = ms::resolvePress(boxScreen, 300, 150, ms::LockBinding::unbound(boxScreen));
                          answered           += pressed.has_value() && pressed->has_value() && !(*pressed)->answer.empty() ? 1U : 0U;
                          const auto typed =
                              keyboard.escape(boxScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel}, {}, ms::LockBinding::unbound(boxScreen));
                          answered           += typed.has_value() && typed->has_value() ? 1U : 0U;
                      }
                      const std::size_t after = allocations();
                      checks.expect(answered == 16, std::format("the press and the key both answered ({})", answered));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register pagesAllocateNothing{
    "Turning, drawing and pressing a paged screen allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-pages")
            .Given("a screen carrying a Pager over two buttons", [] {})
            .When("it is bound, drawn, pressed and traversed", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<ms::CompiledNode, 2> nodes{
                          ms::CompiledNode{.id      = "steps",
                                           .bounds  = {0, 0, 400, 200},
                                           .payload = ms::PagedSpec{.kind = ms::PagedKind::Pager, .pages = 2, .source = "step"}},
                          ms::CompiledNode{.id      = "card",
                                           .bounds  = {8, 8, 384, 120},
                                           .payload = ms::CardSpec{.colorToken = "Theme.Colors.TopbarBackground", .stroke = 2},
                                           .page    = {.owner = 1, .child = 1}}};
                      static constexpr mdux::draw::DrawBudget pageBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      const ms::ScreenPackage                 pageScreen{.id            = "noheap-pages",
                                                                         .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                         .surfaceWidth  = 400,
                                                                         .surfaceHeight = 200,
                                                                         .nodes         = nodes,
                                                                         .budget        = pageBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(pageBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(pageBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(pageBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, pageBudget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::KeyboardOperator keyboard;
                      std::size_t          drawn  = 0;
                      const std::size_t    before = allocations();
                      for (std::uint32_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          const std::array<ms::PageSlot, 1> slots{ms::PageSlot{.nodeId = "steps", .page = pass % 2}};
                          const auto                        pages = ms::PageBinding::create(pageScreen, slots);
                          if (pages.has_value()
                              && ms::render(pageScreen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *pages)
                                     .has_value()) {
                              ++drawn;
                          }
                          (void)ms::resolvePress(pageScreen, 350, 175, ms::LockBinding::unbound(pageScreen), {}, {}, {}, {}, {}, *pages);
                          keyboard.focusNext(pageScreen, ms::LockBinding::unbound(pageScreen), {}, {}, {}, *pages);
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 8, std::format("every frame was drawn ({})", drawn));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register confirmationsAllocateNothing{
    "Working and drawing a confirmed action in each mode allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-confirm")
            .Given("a screen carrying a ConfirmAction of each mode", [] {})
            .When("each is completed through the gate and drawn in every state", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                   checks;
                      static const mdux::font::FontPackage font = printableFont();
                      static const std::array<std::byte, 12> records{std::byte{2}, {}, {}, {}, {}, {}, std::byte{2}};
                      static const mdux::text::TextPackage  text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-confirm-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          for (const auto& [id, offset] : {std::pair{"STR-A", 0U}, std::pair{"STR-B", 6U}}) {
                              built.runs.push_back(mdux::text::TextRun{
                                  .id = id, .byteOffset = offset, .byteLength = 6, .sha256 = mdux::evidence::sha256(std::span{records}.subspan(offset, 6))});
                          }
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr auto spec = [](ms::ConfirmMode mode) {
                          return ms::ConfirmSpec{.requirement     = "SRS-1",
                                                 .labelKey        = "STR-A",
                                                 .confirmLabelKey = mode == ms::ConfirmMode::TwoStep ? std::string_view{"STR-B"} : std::string_view{},
                                                 .colorToken      = "Theme.Colors.PrimaryAction",
                                                 .onPress         = ms::SystemEvent::TriggerHalt,
                                                 .mode            = mode,
                                                 .holdMs          = mode == ms::ConfirmMode::HoldToConfirm ? 2000U : 0U,
                                                 .timeoutMs       = mode == ms::ConfirmMode::TwoStep ? 4000U : 0U};
                      };
                      static constexpr std::array<ms::CompiledNode, 3> nodes{
                          ms::CompiledNode{.id = "arm", .bounds = {0, 0, 300, 80}, .payload = spec(ms::ConfirmMode::TwoStep)},
                          ms::CompiledNode{.id = "hold", .bounds = {0, 80, 300, 80}, .payload = spec(ms::ConfirmMode::HoldToConfirm)},
                          ms::CompiledNode{.id = "slide", .bounds = {0, 160, 300, 80}, .payload = spec(ms::ConfirmMode::SlideToConfirm)}};
                      static constexpr mdux::draw::DrawBudget confirmBudget{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 32};
                      const ms::ScreenPackage confirmScreen{.id                   = "noheap-confirm",
                                                            .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                            .surfaceWidth         = 300,
                                                            .surfaceHeight        = 240,
                                                            .approvedTextPackages = approvals,
                                                            .nodes                = nodes,
                                                            .budget               = confirmBudget};
                      const auto textBound =
                          ms::TextBinding::create(confirmScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 2048>  vertices{};
                      static std::array<mdux::draw::Index, 3072>     indices{};
                      static std::array<mdux::draw::DrawCommand, 32> commands{};
                      auto list = mdux::draw::DrawList::create(vertices, indices, commands, confirmBudget);
                      checks.expect(textBound.has_value() && list.has_value(), "the fixture binds");
                      if (!textBound.has_value() || !list.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::ConfirmGate    gate;
                      ms::ConfirmContext here{.lockout = ms::Lockout::NoLock, .screen = confirmScreen.id};
                      std::size_t        traced  = 0;
                      std::size_t        refused = 0;
                      const auto         draw    = [&] {
                          list->reset();
                          const auto drawn = ms::render(confirmScreen, *list, mdux::spec::localeOf(confirmScreen, *textBound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                        {}, {}, {}, gate.view());
                          refused += drawn.has_value() ? 0U : 1U;
                      };
                      const auto at = [&](std::int32_t x, std::int32_t y) {
                          const auto resolved = ms::resolvePress(confirmScreen, x, y, ms::LockBinding::unbound(confirmScreen));
                          return resolved.has_value() ? *resolved : std::nullopt;
                      };
                      const std::size_t before = allocations();
                      for (std::uint64_t pass = 0; pass < 4; ++pass) {
                          std::uint64_t now = pass * 20'000;
                          for (int press = 0; press < 2; ++press) {
                              gate.pointerDown(confirmScreen, at(150, 40), 150, 40, here, now);
                              traced += gate.pointerUp(confirmScreen, at(150, 40), here, now + 20).has_value() ? 1U : 0U;
                              draw();
                              now += 500;
                          }
                          gate.pointerDown(confirmScreen, at(150, 120), 150, 120, here, now);
                          draw();
                          traced += gate.advance(confirmScreen, here, now + 2000).has_value() ? 1U : 0U;
                          draw();
                          gate.cancel();
                          const ms::NodeRect thumb = ms::confirmThumb(nodes[2].bounds, 0);
                          gate.pointerDown(confirmScreen, at(thumb.x + 1, thumb.y + 1), thumb.x + 1, thumb.y + 1, here, now + 3000);
                          traced +=
                              gate.pointerMove(confirmScreen, thumb.x + 1 + ms::confirmTravel(nodes[2].bounds), thumb.y + 1, here, now + 3020).has_value() ? 1U : 0U;
                          draw();
                          gate.cancel();
                      }
                      const std::size_t after = allocations();
                      checks.expect(traced == 12, std::format("each mode was confirmed each pass ({})", traced));
                      checks.expect(refused == 0, std::format("every state was drawn ({} refused)", refused));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register regionSelectorAllocatesNothing{
    "Pressing, walking and drawing a RegionSelector allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-region")
            .Given("a screen carrying a RegionSelector", [] {})
            .When("each region is selected, drawn, pressed and focused", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks checks;
                      static constexpr std::array<ms::RegionHit, 2> regions{
                          ms::RegionHit{.textKey = "STR-A", .x = 0, .y = 0, .width = 40, .height = 40, .requirement = "SRS-A"},
                          ms::RegionHit{.textKey = "STR-B", .x = 48, .y = 0, .width = 40, .height = 40, .requirement = "SRS-B"}};
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
                          .id      = "site",
                          .bounds  = {0, 0, 96, 48 + ms::regionCaptionHeight},
                          .payload = ms::RegionSelectorSpec{.image = "noheap-picture", .source = "ui.site", .requirement = "SRS-1", .regions = regions}}};
                      static constexpr std::array<std::byte, 96 * 48 * 4> pixels{};
                      mdux::image::ImagePackage                           image;
                      image.header.id         = "noheap-picture";
                      image.width             = 96;
                      image.height            = 48;
                      image.sidecarByteLength = pixels.size();
                      image.sidecarSha256     = mdux::evidence::sha256(pixels);
                      const auto json         = image.write();
                      checks.expect(json.has_value(), "the picture serializes");
                      if (!json.has_value()) {
                          checks.raise();
                          return;
                      }
                      const std::array<ms::ImagePackageApproval, 1> approvals{ms::ImagePackageApproval{
                          .packageId = "noheap-picture", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{*json})), .width = 96, .height = 48}};
                      static constexpr mdux::draw::DrawBudget regionBudget{.maxVertices = 4096, .maxIndices = 8192, .maxCommands = 64};
                      // The names the selected region is drawn with.
                      static const mdux::font::FontPackage   face = printableFont();
                      static const std::array<std::byte, 12> names{std::byte{2}, {}, {}, {}, {}, {}, std::byte{2}, {}, {}, {}, {}, {}};
                      static const mdux::text::TextPackage   words = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-region-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = names.size();
                          built.sidecarSha256     = mdux::evidence::sha256(names);
                          for (const auto& [id, offset] : {std::pair{"STR-A", 0U}, std::pair{"STR-B", 6U}}) {
                              built.runs.push_back(mdux::text::TextRun{
                                  .id = id, .byteOffset = offset, .byteLength = 6, .sha256 = mdux::evidence::sha256(std::span{names}.subspan(offset, 6))});
                          }
                          return built;
                      }();
                      const auto spoken = words.write();
                      checks.expect(spoken.has_value(), "the names serialize");
                      if (!spoken.has_value()) {
                          checks.raise();
                          return;
                      }
                      const std::array<ms::TextPackageApproval, 1> spokenApprovals{ms::TextPackageApproval{
                          .locale = words.locale, .packageId = words.header.id, .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{*spoken}))}};
                      const ms::ScreenPackage                 regionScreen{.id                    = "noheap-region",
                                                                           .schemaVersion         = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth          = 96,
                                                                           .surfaceHeight         = 80,
                                                                           .approvedTextPackages  = spokenApprovals,
                                                                           .approvedImagePackages = approvals,
                                                                           .nodes                 = nodes,
                                                                           .budget                = regionBudget};
                      static std::array<mdux::draw::UiVertex, 4096>  vertices{};
                      static std::array<mdux::draw::Index, 8192>     indices{};
                      static std::array<mdux::draw::DrawCommand, 64> commands{};
                      auto       list  = mdux::draw::DrawList::create(vertices, indices, commands, regionBudget);
                      const auto said  = ms::TextBinding::create(regionScreen, face, words, std::as_bytes(std::span{*spoken}), names);
                      const auto bound = ms::ImageBinding::create(regionScreen, image, std::as_bytes(std::span{*json}), pixels);
                      checks.expect(list.has_value() && bound.has_value() && said.has_value(), "the fixture binds");
                      if (!list.has_value() || !bound.has_value() || !said.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::KeyboardOperator keys;
                      std::size_t          wrong  = 0;
                      const std::size_t    before = allocations();
                      for (std::uint32_t pass = 0; pass < 4; ++pass) {
                          const std::array<ms::ChoiceSlot, 1> slots{{{.nodeId = "site", .value = pass % 2}}};
                          const auto                          chosen = ms::ChoiceBinding::create(regionScreen, slots);
                          list->reset();
                          wrong += chosen.has_value()
                                           && ms::render(regionScreen, *list, mdux::spec::localeOf(regionScreen, *said), *bound, {}, {}, {}, {}, {}, {}, {}, *chosen).has_value()
                                       ? 0U
                                       : 1U;
                          const auto pressed = ms::resolvePress(regionScreen, 50, 10, ms::LockBinding::unbound(regionScreen), {}, {}, {}, {}, {}, {}, *bound);
                          wrong += pressed.has_value() && pressed->has_value() && (*pressed)->region == "STR-B" ? 0U : 1U;
                          keys.showImage(*bound);
                          keys.focusNext(regionScreen, ms::LockBinding::unbound(regionScreen));
                          static_cast<void>(keys.enterDown(regionScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(regionScreen)));
                          const auto asked = keys.enterUp(regionScreen, {.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(regionScreen));
                          wrong += asked.has_value() && asked->has_value() ? 0U : 1U;
                      }
                      const std::size_t after = allocations();
                      checks.expect(wrong == 0, std::format("every step answered ({} did not)", wrong));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register screenLockAllocatesNothing{
    "Working and drawing a screen lock allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-lock")
            .Given("a screen carrying a ScreenLock", [] {})
            .When("it is drawn locked and open, and held to unlock through the gate", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                       checks;
                      static const mdux::font::FontPackage     font = printableFont();
                      static const std::array<std::byte, 18>   records{std::byte{2}, {}, {}, {}, {}, {}, std::byte{2}, {}, {}, {}, {}, {}, std::byte{2}};
                      static const mdux::text::TextPackage     text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-lock-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          for (const auto& [id, offset] : {std::pair{"STR-A", 0U}, std::pair{"STR-LOCK-LOCKED", 6U}, std::pair{"STR-LOCK-RELEASE", 12U}}) {
                              built.runs.push_back(mdux::text::TextRun{
                                  .id = id, .byteOffset = offset, .byteLength = 6, .sha256 = mdux::evidence::sha256(std::span{records}.subspan(offset, 6))});
                          }
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
                          .id      = "guard",
                          .bounds  = {0, 0, 320, 160},
                          .payload = ms::ScreenLockSpec{.requirement = "SRS-1",
                                                        .source      = "ui.lock",
                                                        .labelKey    = "STR-A",
                                                        .mode        = ms::LockMode::Lock,
                                                        .unlock      = ms::UnlockGesture::HoldToUnlock,
                                                        .holdMs      = 2000}}};
                      static constexpr mdux::draw::DrawBudget lockBudget{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 32};
                      const ms::ScreenPackage lockScreen{.id                   = "noheap-lock",
                                                         .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                         .surfaceWidth         = 320,
                                                         .surfaceHeight        = 160,
                                                         .approvedTextPackages = approvals,
                                                         .nodes                = nodes,
                                                         .budget               = lockBudget};
                      const auto textBound =
                          ms::TextBinding::create(lockScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 2048>  vertices{};
                      static std::array<mdux::draw::Index, 3072>     indices{};
                      static std::array<mdux::draw::DrawCommand, 32> commands{};
                      auto list = mdux::draw::DrawList::create(vertices, indices, commands, lockBudget);
                      checks.expect(textBound.has_value() && list.has_value(), "the fixture binds");
                      if (!textBound.has_value() || !list.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::LockGate          gate;
                      const ms::LockContext here{.screen = lockScreen.id, .locale = "en-US"};
                      std::array<ms::LockSlot, 1> slots{{{.nodeId = "guard", .locked = true}}};
                      std::size_t asked   = 0;
                      std::size_t refused = 0;
                      const auto  draw    = [&](const ms::LockBinding& locks) {
                          list->reset();
                          const auto drawn = ms::render(lockScreen, *list, mdux::spec::localeOf(lockScreen, *textBound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, locks, gate.view());
                          refused += drawn.has_value() ? 0U : 1U;
                      };
                      list->reset();
                      const auto wordless = ms::render(lockScreen, *list);
                      checks.expect(!wordless.has_value() && wordless.error() == ms::ScreenError::LockTextUnbound && list->vertices().empty(),
                                    "a locked screen without its words is refused whole");
                      slots[0].locked   = false;
                      const auto opened = ms::LockBinding::create(lockScreen, slots);
                      list->reset();
                      checks.expect(opened.has_value()
                                        && ms::render(lockScreen, *list, ms::LocaleBinding{}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                      {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *opened)
                                               .has_value(),
                                    "an open one draws nothing and needs none");
                      const std::size_t before = allocations();
                      for (std::uint64_t pass = 0; pass < 4; ++pass) {
                          const std::uint64_t now = pass * 20'000;
                          slots[0].locked         = true;
                          const auto locks        = ms::LockBinding::create(lockScreen, slots);
                          if (!locks.has_value()) {
                              ++refused;
                              break;
                          }
                          draw(*locks);
                          const ms::NodeRect handle = ms::lockControlArea(nodes[0].bounds);
                          const ms::PointerEvent down{.kind = ms::PointerKind::Down,
                                                      .x    = static_cast<mdux::core::Px>(handle.x + 1),
                                                      .y    = static_cast<mdux::core::Px>(handle.y + 1)};
                          ms::PointerEvent up = down;
                          up.kind             = ms::PointerKind::Up;
                          static_cast<void>(gate.take(down, lockScreen, *locks, here, now));
                          draw(*locks);
                          gate.advance(lockScreen, *locks, here, now + 2000);
                          draw(*locks);
                          asked += gate.take(up, lockScreen, *locks, here, now + 2020).unlock.has_value() ? 1U : 0U;
                          slots[0].locked = false;
                          draw(*locks);
                      }
                      const std::size_t after = allocations();
                      checks.expect(asked == 4, std::format("each pass asked to unlock ({})", asked));
                      checks.expect(refused == 0, std::format("every state was drawn ({} refused)", refused));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register roleVariantsAllocateNothing{
    "Selecting a role variant, and refusing a role not stated, allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-role")
            .Given("two variants of one screen", [] {})
            .When("a role is stated, changed, left out, and the screen is pressed and drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks checks;
                      static constexpr std::array<std::string_view, 2> names{"clinician", "service"};
                      static constexpr std::array<ms::CompiledNode, 2> serviceNodes{
                          ms::CompiledNode{.id = "apply", .bounds = {0, 0, 200, 64},
                                           .payload = ms::ButtonSpec{.labelKey = "STR-A", .colorToken = "Theme.Colors.PrimaryAction", .source = "ui.apply", .requirement = "SRS-A"}},
                          ms::CompiledNode{.id = "calibrate", .bounds = {0, 80, 200, 64},
                                           .payload = ms::ButtonSpec{.labelKey = "STR-C", .colorToken = "Theme.Colors.PrimaryAction", .source = "ui.calibrate", .requirement = "SRS-C"},
                                           .gate = 0b10}};
                      static constexpr mdux::draw::DrawBudget roleBudget{.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 32};
                      const std::array<ms::ScreenPackage, 2> variants{
                          ms::ScreenPackage{.id = "noheap-role-clinician", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 200, .surfaceHeight = 144,
                                            .nodes = std::span<const ms::CompiledNode>{serviceNodes}.first(1), .budget = roleBudget, .roles = names, .role = "clinician"},
                          ms::ScreenPackage{.id = "noheap-role-service", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 200, .surfaceHeight = 144,
                                            .nodes = serviceNodes, .budget = roleBudget, .roles = names, .role = "service"}};
                      static std::array<mdux::draw::UiVertex, 1024>  vertices{};
                      static std::array<mdux::draw::Index, 1536>     indices{};
                      static std::array<mdux::draw::DrawCommand, 32> commands{};
                      auto list = mdux::draw::DrawList::create(vertices, indices, commands, roleBudget);
                      checks.expect(list.has_value(), "the fixture binds");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      std::size_t selected = 0;
                      std::size_t refused  = 0;
                      std::size_t pressed  = 0;
                      ms::KeyboardOperator keys;
                      const std::size_t before = allocations();
                      for (const std::string_view stated : {"service", "clinician", "", "admin", "service"}) {
                          const ms::ScreenPackage* variant = ms::roleVariant(variants, stated);
                          selected += variant != nullptr ? 1U : 0U;
                          const ms::ScreenPackage& shown = variant != nullptr ? *variant : variants[1];
                          const ms::LockBinding    locks = ms::LockBinding::unbound(shown).operatingAs(stated);
                          list->reset();
                          const auto drawn = ms::render(shown, *list, ms::LocaleBinding{}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, locks);
                          refused += drawn.has_value() ? 0U : 1U;
                          const auto at = ms::resolvePress(shown, 1, 1, locks);
                          pressed += at.has_value() && at->has_value() ? 1U : 0U;
                          keys.focusNext(shown, locks, {}, {}, {}, {});
                      }
                      const std::size_t after = allocations();
                      checks.expect(selected == 3, std::format("three statements select ({})", selected));
                      checks.expect(pressed == 3, std::format("only the statements of the variant's role press ({})", pressed));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantitiesAllocateNothing{
    "Entering, reading back, committing and drawing a quantity allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-quantity")
            .Given("a screen carrying a QuantityInput and its keypad's target", [] {})
            .When("a value is typed, refused, read back and confirmed, and each state drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                     checks;
                      static const mdux::font::FontPackage   font = printableFont();
                      static const std::array<std::byte, 42> records = [] {
                          std::array<std::byte, 42> built{};
                          for (std::size_t run = 0; run < 7; ++run) {
                              built[run * 6] = std::byte{2};
                          }
                          return built;
                      }();
                      static const mdux::text::TextPackage text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-quantity-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          std::array<std::string_view, 7> keys{};
                          std::ranges::transform(ms::quantityWords, keys.begin(), [](ms::QuantityWord word) { return ms::quantityWordKey(word); });
                          std::ranges::sort(keys);
                          for (std::size_t run = 0; run < keys.size(); ++run) {
                              built.runs.push_back(mdux::text::TextRun{.id         = std::string{keys[run]},
                                                                       .byteOffset = static_cast<std::uint32_t>(run * 6),
                                                                       .byteLength = 6,
                                                                       .sha256     = mdux::evidence::sha256(std::span{records}.subspan(run * 6, 6))});
                          }
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr ms::QuantitySpec spec{.requirement    = "SRS-1",
                                                             .source         = "panel.rate",
                                                             .templateId     = "TPL-RATE",
                                                             .pattern        = "###.# mL/h",
                                                             .unitId         = "mL-per-h",
                                                             .unit           = "mL/h",
                                                             .confirm        = ms::QuantityConfirm::ReadBack,
                                                             .fractionDigits = 1,
                                                             .hasSoftMax     = true,
                                                             .hardMin        = 1,
                                                             .hardMax        = 5000,
                                                             .softMax        = 2500};
                      static constexpr std::array<std::uint8_t, 1> rows{1};
                      static constexpr std::array<ms::KeyboardKey, 1> keys{ms::KeyboardKey{.scalar = U'1', .shifted = U'1'}};
                      static constexpr std::array<ms::KeyboardLocale, 1> locales{ms::KeyboardLocale{.locale = "en-US", .rowLengths = rows, .keys = keys}};
                      static constexpr std::array<ms::CompiledNode, 2> nodes{
                          ms::CompiledNode{.id = "rate", .bounds = {0, 0, 360, 160}, .payload = spec},
                          ms::CompiledNode{.id      = "keys",
                                           .bounds  = {0, 170, 288, 208},
                                           .payload = ms::KeyboardSpec{.target = "rate", .kind = ms::KeypadKeys::DigitsDecimal, .locales = locales}}};
                      static constexpr mdux::draw::DrawBudget quantityBudget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 32};
                      const ms::ScreenPackage quantityScreen{.id                   = "noheap-quantity",
                                                             .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                             .surfaceWidth         = 360,
                                                             .surfaceHeight        = 400,
                                                             .approvedTextPackages = approvals,
                                                             .nodes                = nodes,
                                                             .budget               = quantityBudget};
                      const auto textBound =
                          ms::TextBinding::create(quantityScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 4096>  vertices{};
                      static std::array<mdux::draw::Index, 6144>     indices{};
                      static std::array<mdux::draw::DrawCommand, 32> commands{};
                      auto list = mdux::draw::DrawList::create(vertices, indices, commands, quantityBudget);
                      checks.expect(textBound.has_value() && list.has_value(), "the fixture binds");
                      if (!textBound.has_value() || !list.has_value()) {
                          checks.raise();
                          return;
                      }
                      static constexpr std::array<ms::QuantitySlot, 1> slots{ms::QuantitySlot{.nodeId = "rate", .value = 100}};
                      const auto bound = ms::QuantityBinding::create(quantityScreen, slots);
                      checks.expect(bound.has_value(), "the value binds");
                      if (!bound.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::QuantityEntry entry;
                      std::size_t       committed = 0;
                      std::size_t       refused   = 0;
                      const auto        draw      = [&] {
                          list->reset();
                          const auto drawn = ms::render(quantityScreen, *list, mdux::spec::localeOf(quantityScreen, *textBound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                        {}, {}, {}, {}, *bound, entry.view());
                          refused += drawn.has_value() ? 0U : 1U;
                      };
                      const std::size_t before = allocations();
                      for (std::uint64_t pass = 0; pass < 4; ++pass) {
                          const std::uint64_t now = pass * 10'000;
                          const auto          at  = [&](std::uint64_t later) {
                              return ms::QuantityContext{.lockout = ms::Lockout::NoLock,
                                                                   .screen  = quantityScreen.id,
                                                                   .nowMs   = now + later,
                                                                   .locale  = "en-US",
                                                                   .values  = slots};
                          };
                          draw();
                          entry.type(quantityScreen, "rate", U'9', at(0));
                          entry.type(quantityScreen, "rate", U'9', at(0));
                          entry.type(quantityScreen, "rate", U'9', at(0));
                          entry.requestReadBack(quantityScreen, "rate", at(0));
                          draw();  // refused: above the hard range
                          entry.erase(quantityScreen, "rate", at(0));
                          for (const char32_t scalar : {U'3', U'0', U'0', U'.', U'5'}) {
                              entry.type(quantityScreen, "rate", scalar, at(0));
                          }
                          draw();
                          entry.requestReadBack(quantityScreen, "rate", at(0));
                          draw();
                          entry.keyDown(quantityScreen, "rate", at(500));
                          committed += entry.keyUp(quantityScreen, "rate", at(520)).has_value() ? 1U : 0U;
                      }
                      const std::size_t after = allocations();
                      checks.expect(committed == 4, std::format("a value was committed each pass ({})", committed));
                      checks.expect(refused == 0, std::format("every state was drawn ({} refused)", refused));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register sweepsAllocateNothing{
    "Binding and drawing swept waveforms, live and frozen, allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-sweep")
            .Given("a screen carrying a calibrated SweepWaveform of two channels", [] {})
            .When("its rings are advanced, one channel frozen, and each frame drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                     checks;
                      static const mdux::font::FontPackage   font = printableFont();
                      static const std::array<std::byte, 18> records = [] {
                          std::array<std::byte, 18> built{};
                          for (std::size_t run = 0; run < 3; ++run) {
                              built[run * 6] = std::byte{2};
                          }
                          return built;
                      }();
                      static constexpr std::array<std::string_view, 3> keys{"STR-A", "STR-B", "STR-SWEEP-FROZEN"};
                      static const mdux::text::TextPackage             text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-sweep-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          for (std::size_t run = 0; run < keys.size(); ++run) {
                              built.runs.push_back(mdux::text::TextRun{.id         = std::string{keys[run]},
                                                                       .byteOffset = static_cast<std::uint32_t>(run * 6),
                                                                       .byteLength = 6,
                                                                       .sha256     = mdux::evidence::sha256(std::span{records}.subspan(run * 6, 6))});
                          }
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr std::array<std::string_view, 2> streams{"a", "b"};
                      static constexpr std::array<std::string_view, 2> labels{"STR-A", "STR-B"};
                      static constexpr std::array<std::string_view, 2> colours{"Theme.Colors.Title", "Theme.Colors.Title"};
                      static constexpr ms::SweepSpec                   spec{.streamSources  = streams,
                                                                            .labelKeys      = labels,
                                                                            .colorTokens    = colours,
                                                                            .sweepMs        = 10000,
                                                                            .eraseBar       = 16,
                                                                            .grid           = ms::WaveformGrid::Calibrated,
                                                                            .gridTimeMs     = 200,
                                                                            .squareMm       = 5,
                                                                            .pixelPitchUm   = 420,
                                                                            .gridAmplitude  = 5,
                                                                            .amplitudeMin   = -10,
                                                                            .fractionDigits = 1,
                                                                            .unitId         = "mV",
                                                                            .unit           = "mV"};
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id = "ecg", .bounds = {0, 0, 700, 300}, .payload = spec}};
                      static constexpr mdux::draw::DrawBudget          sweepBudget{.maxVertices = 16384, .maxIndices = 24576, .maxCommands = 64};
                      const ms::ScreenPackage                          sweepScreen{.id                   = "noheap-sweep",
                                                                                   .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                                   .surfaceWidth         = 700,
                                                                                   .surfaceHeight        = 300,
                                                                                   .approvedTextPackages = approvals,
                                                                                   .nodes                = nodes,
                                                                                   .budget               = sweepBudget};
                      const auto textBound =
                          ms::TextBinding::create(sweepScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 16384> vertices{};
                      static std::array<mdux::draw::Index, 24576>    indices{};
                      static std::array<mdux::draw::DrawCommand, 64> commands{};
                      auto list = mdux::draw::DrawList::create(vertices, indices, commands, sweepBudget);
                      static std::array<ms::TimedSample, 2048> samples{};
                      for (std::size_t index = 0; index < samples.size(); ++index) {
                          samples[index] = {.atUs = 10000U * index, .value = index % 7 == 0 ? 3.0F : 0.2F};
                      }
                      static const ms::TimedRing ring{samples, 0, samples.size()};
                      checks.expect(textBound.has_value() && list.has_value(), "the fixture binds");
                      if (!textBound.has_value() || !list.has_value()) {
                          checks.raise();
                          return;
                      }
                      std::size_t       refused = 0;
                      std::size_t       channels = 0;
                      const std::size_t before  = allocations();
                      for (std::uint64_t frame = 0; frame < 4; ++frame) {
                          const std::array<ms::SweepSlot, 2> slots{
                              ms::SweepSlot{.streamSource = "a", .ring = &ring, .periodUs = 10000, .unit = "mV"},
                              ms::SweepSlot{.streamSource = "b", .ring = &ring, .periodUs = 10000, .unit = "mV", .frozenAtUs = 9'000'000}};
                          const auto bound = ms::SweepBinding::create(sweepScreen, slots);
                          list->reset();
                          if (!bound.has_value()) {
                              ++refused;
                              continue;
                          }
                          const auto drawn = ms::render(sweepScreen, *list, mdux::spec::localeOf(sweepScreen, *textBound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                        {.nowMs = 12'000 + frame * 700}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound);
                          if (drawn.has_value()) {
                              channels += drawn->sweeps;
                          } else {
                              ++refused;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(refused == 0, std::format("every frame was drawn ({} refused)", refused));
                      checks.expect(channels == 8, std::format("both channels each frame ({})", channels));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register limitsAllocateNothing{
    "Editing, refusing, committing and drawing alarm limits allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-limits")
            .Given("a screen carrying a LimitEditor", [] {})
            .When("a limit is dragged, refused, stepped and confirmed, and each state drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                     checks;
                      static const mdux::font::FontPackage   font = printableFont();
                      static const std::array<std::byte, 42> records = [] {
                          std::array<std::byte, 42> built{};
                          for (std::size_t run = 0; run < 7; ++run) {
                              built[run * 6] = std::byte{2};
                          }
                          return built;
                      }();
                      static const mdux::text::TextPackage text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-limit-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          std::array<std::string_view, 7> keys{};
                          std::ranges::transform(ms::limitWords, keys.begin(), [](ms::LimitWord word) { return ms::limitWordKey(word); });
                          std::ranges::sort(keys);
                          for (std::size_t run = 0; run < keys.size(); ++run) {
                              built.runs.push_back(mdux::text::TextRun{.id         = std::string{keys[run]},
                                                                       .byteOffset = static_cast<std::uint32_t>(run * 6),
                                                                       .byteLength = 6,
                                                                       .sha256     = mdux::evidence::sha256(std::span{records}.subspan(run * 6, 6))});
                          }
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr ms::LimitSpec spec{.requirement = "SRS-1",
                                                          .lowSource   = "alarm.low",
                                                          .highSource  = "alarm.high",
                                                          .colorToken  = "Theme.Colors.Title",
                                                          .minimum     = 40,
                                                          .maximum     = 240,
                                                          .step        = 5,
                                                          .unitId      = "mmHg",
                                                          .pattern     = "### mmHg"};
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id = "limits", .bounds = {0, 0, 392, 232}, .payload = spec}};
                      static constexpr mdux::draw::DrawBudget limitBudget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 32};
                      const ms::ScreenPackage limitScreen{.id                   = "noheap-limits",
                                                          .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                          .surfaceWidth         = 400,
                                                          .surfaceHeight        = 240,
                                                          .approvedTextPackages = approvals,
                                                          .nodes                = nodes,
                                                          .budget               = limitBudget};
                      const auto textBound =
                          ms::TextBinding::create(limitScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 4096>  vertices{};
                      static std::array<mdux::draw::Index, 6144>     indices{};
                      static std::array<mdux::draw::DrawCommand, 32> commands{};
                      auto list = mdux::draw::DrawList::create(vertices, indices, commands, limitBudget);
                      static constexpr std::array<ms::LimitSlot, 1> slots{ms::LimitSlot{.nodeId = "limits", .low = 80, .high = 160}};
                      const auto bound = ms::LimitBinding::create(limitScreen, slots);
                      checks.expect(textBound.has_value() && list.has_value() && bound.has_value(), "the fixture binds");
                      if (!textBound.has_value() || !list.has_value() || !bound.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::LimitEntry entry;
                      std::size_t    committed = 0;
                      std::size_t    refused   = 0;
                      const auto     draw      = [&] {
                          list->reset();
                          const auto drawn = ms::render(limitScreen, *list, mdux::spec::localeOf(limitScreen, *textBound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                        {}, {}, {}, {}, {}, {}, *bound, entry.view());
                          refused += drawn.has_value() ? 0U : 1U;
                      };
                      const auto press = [](ms::LimitPart part, std::int64_t value) {
                          return ms::PressAction{.nodeId = "limits", .requirement = "SRS-1", .limit = ms::LimitPress{.part = part, .at = value}};
                      };
                      const std::size_t before = allocations();
                      for (std::uint64_t pass = 0; pass < 4; ++pass) {
                          const std::uint64_t now = pass * 10'000;
                          const auto          at  = [&](std::uint64_t later) {
                              return ms::LimitContext{.lockout = ms::Lockout::NoLock,
                                                                .screen  = limitScreen.id,
                                                                .nowMs   = now + later,
                                                                .locale  = "en-US",
                                                                .values  = slots};
                          };
                          draw();
                          entry.pointerDown(limitScreen, press(ms::LimitPart::High, 60), at(0));
                          static_cast<void>(entry.pointerUp(limitScreen, press(ms::LimitPart::High, 60), at(0)));
                          draw();  // refused: below the low limit
                          entry.pointerDown(limitScreen, press(ms::LimitPart::High, 200), at(10));
                          static_cast<void>(entry.pointerUp(limitScreen, press(ms::LimitPart::High, 200), at(10)));
                          draw();
                          static_cast<void>(entry.rotate(limitScreen, "limits", 1, {.kind = ms::RotaryKind::Turn, .detents = 2}, at(20)));
                          static_cast<void>(entry.step(limitScreen, "limits", 1, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::DirectionDown}, at(20)));
                          draw();
                          entry.keyDown(limitScreen, "limits", 1, at(500));
                          committed += entry.keyUp(limitScreen, "limits", 1, at(520)).has_value() ? 1U : 0U;
                      }
                      const std::size_t after = allocations();
                      checks.expect(committed == 4, std::format("a limit was committed each pass ({})", committed));
                      checks.expect(refused == 0, std::format("every state was drawn ({} refused)", refused));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register noticesAllocateNothing{
    "Posting, expiring and drawing notices allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-notices")
            .Given("a screen carrying a Toast with a fading, two-entry queue", [] {})
            .When("its queue is overfilled and drawn through expiry", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                   checks;
                      static const mdux::font::FontPackage font = printableFont();
                      // One glyph, `!`: its index in the face, then its pen position.
                      static const std::array<std::byte, 6> records{std::byte{2}};
                      static const mdux::text::TextPackage  text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-notice-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-range";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          built.runs.push_back(
                              mdux::text::TextRun{.id = "STR-NOTICE", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr std::array<std::string_view, 1> words{"STR-NOTICE"};
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
                          .id      = "notices",
                          .bounds  = {0, 0, 200, 48},
                          .payload = ms::ToastSpec{.messageKeys = words,
                                                   .source      = "view.notice",
                                                   .durationMs  = 2000,
                                                   .queue       = 2,
                                                   .fade        = {.kind = ms::TransitionKind::Fade, .durationMs = 200, .easing = ms::Easing::Linear}}}};
                      static constexpr mdux::draw::DrawBudget noticeBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      const ms::ScreenPackage                 noticeScreen{.id                   = "noheap-notice",
                                                                           .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth         = 200,
                                                                           .surfaceHeight        = 48,
                                                                           .approvedTextPackages = approvals,
                                                                           .nodes                = nodes,
                                                                           .budget               = noticeBudget};
                      const auto textBound =
                          ms::TextBinding::create(noticeScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};
                      auto                                           created = mdux::draw::DrawList::create(vertices, indices, commands, noticeBudget);
                      std::array<std::uint32_t, 2>                   storage{};
                      const auto                                     made = ms::NoticeQueue::create(noticeScreen, "notices", storage);
                      if (!textBound.has_value() || !created.has_value() || !made.has_value()) {
                          checks.expect(false, "the fixture binds");
                          checks.raise();
                          return;
                      }
                      const ms::TextBinding textBinding = *textBound;
                      mdux::draw::DrawList  list        = std::move(*created);
                      ms::NoticeQueue       queue       = *made;

                      std::size_t       drawn  = 0;
                      std::size_t       shown  = 0;
                      const std::size_t before = allocations();
                      for (int post = 0; post < 3; ++post) {
                          (void)queue.post(0, 0);
                      }
                      for (std::uint64_t nowMs = 0; nowMs <= 4000; nowMs += 100) {
                          list.reset();
                          if (ms::render(noticeScreen, list, mdux::spec::localeOf(noticeScreen, textBinding), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                         {.nowMs = nowMs}, {}, {}, {}, queue)
                                  .has_value()) {
                              ++drawn;
                              shown += list.vertices().empty() ? 0U : 1U;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(queue.droppedCount() == 1, "the third notice was dropped");
                      checks.expect(drawn == 41 && shown == 40, std::format("every frame was drawn, the last one empty ({}, {})", drawn, shown));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register menusAllocateNothing{
    "Paging, drawing and pressing a menu allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-menus")
            .Given("a screen carrying a paged Menu", [] {})
            .When("it is bound, drawn, pressed and traversed", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                                checks;
                      static constexpr std::array<std::string_view, 3> words{"STR-A", "STR-B", "STR-C"};
                      static constexpr std::array<std::string_view, 3> screens{"a", "b", "c"};
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
                          .id = "menu", .bounds = {0, 0, 320, 168}, .payload = ms::MenuSpec{.itemKeys = words, .targets = screens, .rows = 2}}};
                      static constexpr mdux::draw::DrawBudget menuBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      const ms::ScreenPackage                 menuScreen{.id            = "noheap-menu",
                                                                         .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                         .surfaceWidth  = 320,
                                                                         .surfaceHeight = 168,
                                                                         .nodes         = nodes,
                                                                         .budget        = menuBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(menuBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(menuBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(menuBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, menuBudget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      ms::KeyboardOperator keyboard;
                      std::size_t          resolved = 0;
                      const std::size_t    before   = allocations();
                      for (std::uint32_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          const std::array<ms::PageSlot, 1> slots{ms::PageSlot{.nodeId = "menu", .page = pass % 2}};
                          const auto                        pages = ms::PageBinding::create(menuScreen, slots);
                          if (pages.has_value()) {
                              (void)ms::render(menuScreen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *pages);
                              const auto pressed  = ms::resolvePress(menuScreen, 160, 28, ms::LockBinding::unbound(menuScreen), {}, {}, {}, {}, {}, *pages);
                              resolved           += pressed.has_value() && pressed->has_value() && (*pressed)->navigation.declared() ? 1U : 0U;
                              keyboard.focusNext(menuScreen, ms::LockBinding::unbound(menuScreen), {}, {}, {}, *pages);
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(resolved == 8, std::format("every press resolved ({})", resolved));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawersAllocateNothing{
    "Opening, drawing and pressing a drawer allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-drawers")
            .Given("a screen carrying a Drawer", [] {})
            .When("it is drawn and pressed, closed and open", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
                          .id      = "side",
                          .bounds  = {0, 0, 160, 168},
                          .payload = ms::DrawerSpec{.edge = ms::DrawerEdge::Start, .source = "view.drawer"},
                          .page    = {.owner = 1, .child = ms::drawerChild}}};
                      static constexpr mdux::draw::DrawBudget drawerBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      const ms::ScreenPackage                 drawerScreen{.id            = "noheap-drawer",
                                                                           .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth  = 320,
                                                                           .surfaceHeight = 168,
                                                                           .nodes         = nodes,
                                                                           .budget        = drawerBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(drawerBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(drawerBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(drawerBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, drawerBudget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      static constexpr std::array<ms::PageSlot, 1> open{ms::PageSlot{.nodeId = "side", .page = 0}};
                      std::size_t                                  resolved = 0;
                      const std::size_t                            before   = allocations();
                      for (std::uint32_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          const auto bound = ms::PageBinding::create(drawerScreen, pass % 2 == 0 ? std::span<const ms::PageSlot>{open}
                                                                                                   : std::span<const ms::PageSlot>{});
                          if (bound.has_value()) {
                              (void)ms::render(drawerScreen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound);
                              const auto pressed  = ms::resolvePress(drawerScreen, 300, 20, ms::LockBinding::unbound(drawerScreen), {}, {}, {}, {}, {}, *bound);
                              resolved           += pressed.has_value() && pressed->has_value() ? 1U : 0U;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(resolved == 4, std::format("every press beside the open drawer asks to close it ({})", resolved));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register guidedFlowsAllocateNothing{
    "Binding, drawing, pressing and stepping a wizard with a checklist allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-guided-flows")
            .Given("a screen carrying a Wizard over a Checklist", [] {})
            .When("it is bound, drawn, pressed, traversed and stepped", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<std::string_view, 2> steps{"STR-A", "STR-B"};
                      static constexpr std::array<std::string_view, 1> items{"STR-C"};
                      static constexpr std::array<ms::CompiledNode, 2> nodes{
                          ms::CompiledNode{.id      = "flow",
                                           .bounds  = {0, 0, 320, 240},
                                           .payload = ms::PagedSpec{.kind = ms::PagedKind::Wizard, .tabKeys = steps, .source = "step", .requirement = "SRS-1"}},
                          ms::CompiledNode{.id      = "items",
                                           .bounds  = {0, 56, 240, 56},
                                           .payload = ms::ChoiceSpec{.kind        = ms::ChoiceKind::Checklist,
                                                                     .requirement = "SRS-2",
                                                                     .source      = "items",
                                                                     .colorToken  = "Theme.Colors.Title",
                                                                     .keys        = items},
                                           .page    = {.owner = 1, .child = 0}}};
                      static constexpr mdux::draw::DrawBudget flowBudget{.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 16};
                      const ms::ScreenPackage                 flowScreen{.id            = "noheap-flow",
                                                                         .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                         .surfaceWidth  = 320,
                                                                         .surfaceHeight = 240,
                                                                         .nodes         = nodes,
                                                                         .budget        = flowBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(flowBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(flowBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(flowBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, flowBudget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      static constexpr std::array<bool, 2>                completed{true, false};
                      static constexpr std::array<std::optional<bool>, 1> ticked{true};
                      static constexpr std::array<ms::ChoiceSlot, 1>      choiceSlots{ms::ChoiceSlot{.nodeId = "items", .checked = ticked}};
                      ms::KeyboardOperator                                keyboard;
                      std::size_t                                         drawn  = 0;
                      const std::size_t                                   before = allocations();
                      for (std::uint32_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          const std::array<ms::PageSlot, 1> slots{ms::PageSlot{.nodeId = "flow", .page = pass % 2, .completed = completed}};
                          const auto                        pages   = ms::PageBinding::create(flowScreen, slots);
                          const auto                        choices = ms::ChoiceBinding::create(flowScreen, choiceSlots);
                          if (pages.has_value() && choices.has_value()
                              && ms::render(flowScreen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, *choices, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *pages)
                                     .has_value()) {
                              ++drawn;
                              (void)ms::resolvePress(flowScreen, 300, 210, ms::LockBinding::unbound(flowScreen), {}, {}, {}, {}, {}, *pages);
                              keyboard.focusNext(flowScreen, ms::LockBinding::unbound(flowScreen), {}, {}, {}, *pages);
                              (void)ms::wizardStep(std::get<ms::PagedSpec>(flowScreen.nodes[0].payload), slots[0], pass % 2 == 0);
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 8, std::format("every frame was drawn ({})", drawn));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register alarmsAllocateNothing{
    "Binding and drawing alarms allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-alarms")
            .Given("a screen carrying an AlarmList", [] {})
            .When("it is bound and drawn through its flash phases", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                                 checks;
                      static constexpr std::array<std::string_view, 1> messages{"STR-AP-MSG-SENSOR"};
                      // An active alarm needs its text, so the committed alarm-panel package is bound.
                      const auto read = [](std::string_view relative) {
                          std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                          speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                          std::ostringstream buffer;
                          buffer << in.rdbuf();
                          return buffer.str();
                      };
                      const std::string canonical = read("generated/text/alarm-panel-en-us/package.json");
                      const std::string sidecar   = read("generated/text/alarm-panel-en-us/runs.bin");
                      const auto        text      = mdux::text::TextPackage::parse(canonical);
                      speclab::core::Assertions::require(text.has_value(), "the committed text parses");
                      const auto font = mdux::font::FontPackage::parse(read("generated/font/" + text->atlasId + "/package.json"));
                      speclab::core::Assertions::require(font.has_value(), "the committed font parses");
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text->locale,
                                                  .packageId     = text->header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical.data(), canonical.size()}))}
                      };
                      static constexpr std::array<ms::CompiledNode, 1> alarmNodes{ms::CompiledNode{
                          .id      = "active",
                          .bounds  = {0, 0, 480, 120},
                          .payload = ms::AlarmSpec{.kind        = ms::AlarmKind::List,
                                                   .requirement = "REQ-1",
                                                   .source      = "alarms",
                                                   .messageKeys = messages,
                                                   .maxRows     = 3}}};
                      static constexpr mdux::draw::DrawBudget            alarmBudget{.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 16};
                      const ms::ScreenPackage                            alarmScreen{.id            = "noheap-alarms",
                                                                                     .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                                     .surfaceWidth  = 480,
                                                                                     .surfaceHeight = 200,
                                                                                     .approvedTextPackages = approvals,
                                                                                     .nodes         = alarmNodes,
                                                                                     .budget        = alarmBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(alarmBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(alarmBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(alarmBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, alarmBudget);
                      checks.expect(list.has_value(), "the list is created");
                      if (!list.has_value()) {
                          checks.raise();
                          return;
                      }
                      const std::array<ms::AlarmEntry, 3> entries{ms::AlarmEntry{.priority = ms::AlarmPriority::High},
                                                                  ms::AlarmEntry{.priority = ms::AlarmPriority::Medium},
                                                                  ms::AlarmEntry{.priority = ms::AlarmPriority::Low, .acknowledged = true}};
                      const std::array<ms::AlarmSlot, 1>  slots{ms::AlarmSlot{.nodeId = "active", .entries = entries}};
                      const auto                          words = ms::TextBinding::create(
                          alarmScreen, *font, *text, std::as_bytes(std::span{canonical.data(), canonical.size()}), std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                      speclab::core::Assertions::require(words.has_value(), "the text binds");
                      std::size_t                         drawn  = 0;
                      const std::size_t                   before = allocations();
                      for (std::uint64_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          const auto bound = ms::AlarmBinding::create(alarmScreen, slots);
                          if (bound.has_value()
                              && ms::render(alarmScreen, *list, mdux::spec::localeOf(alarmScreen, *words), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {.nowMs = pass * 250}, *bound)
                                     .has_value()) {
                              ++drawn;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 8, std::format("every frame was drawn ({})", drawn));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register tilesAllocateNothing{
    "Binding and drawing parameter tiles allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-parameter-tiles")
            .Given("a screen carrying a ParameterTile", [] {})
            .When("it is bound and drawn with limits and a flashing alarm", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         read = [](std::string_view relative) {
                          std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                          speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                          std::ostringstream buffer;
                          buffer << in.rdbuf();
                          return buffer.str();
                      };
                      const std::string canonical = read("generated/text/tile-panel-en-us/package.json");
                      const std::string sidecar   = read("generated/text/tile-panel-en-us/runs.bin");
                      const auto        text      = mdux::text::TextPackage::parse(canonical);
                      speclab::core::Assertions::require(text.has_value(), "the committed text parses");
                      const auto font = mdux::font::FontPackage::parse(read("generated/font/" + text->atlasId + "/package.json"));
                      speclab::core::Assertions::require(font.has_value(), "the committed font parses");
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text->locale,
                                                  .packageId     = text->header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical.data(), canonical.size()}))}
                      };
                      static constexpr std::array<ms::CompiledNode, 1> tileNodes{
                          ms::CompiledNode{.id      = "pressure",
                                           .bounds  = {0, 0, 480, 96},
                                           .payload = ms::ParameterTileSpec{.requirement  = "REQ-1",
                                                                            .labelKey     = "STR-TP-PRESSURE",
                                                                            .templateId   = "P",
                                                                            .source       = "a",
                                                                            .limitsSource = "a.limits",
                                                                            .colorToken   = "Theme.Colors.Title",
                                                                            .unit         = "mmHg",
                                                                            .pattern      = "### mmHg"}}};
                      static constexpr mdux::draw::DrawBudget tileBudget{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 32};
                      const ms::ScreenPackage                 tileScreen{.id                   = "noheap-tiles",
                                                                         .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                         .surfaceWidth         = 480,
                                                                         .surfaceHeight        = 100,
                                                                         .approvedTextPackages = approvals,
                                                                         .nodes                = tileNodes,
                                                                         .budget               = tileBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(tileBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(tileBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(tileBudget.maxCommands);
                      auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, tileBudget);
                      const auto                           words = ms::TextBinding::create(
                          tileScreen, *font, *text, std::as_bytes(std::span{canonical.data(), canonical.size()}), std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                      speclab::core::Assertions::require(list.has_value() && words.has_value(), "the list and text bind");
                      const std::array<ms::ParameterSlot, 1> slots{ms::ParameterSlot{.nodeId    = "pressure",
                                                                                     .rendering = "### mmHg",
                                                                                     .value     = 128,
                                                                                     .low       = 90,
                                                                                     .high      = 140,
                                                                                     .alarm     = ms::AlarmPriority::High}};
                      std::size_t       drawn  = 0;
                      const std::size_t before = allocations();
                      for (std::uint64_t pass = 0; pass < 8; ++pass) {
                          list->reset();
                          const auto bound = ms::ParameterBinding::create(tileScreen, slots);
                          if (bound.has_value()
                              && ms::render(tileScreen, *list, mdux::spec::localeOf(tileScreen, *words), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {.nowMs = pass * 250}, {}, *bound)
                                     .has_value()) {
                              ++drawn;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 8, std::format("every frame was drawn ({})", drawn));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register motionAllocatesNothing{
    "Advancing motion over injected time allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-motion")
            .Given("a screen carrying a turning ActivityIndicator", [] {})
            .When("it is drawn at every step of its period, with and without reduced motion", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                                checks;
                      static constexpr std::array<ms::CompiledNode, 1> motionNodes{ms::CompiledNode{
                          .id      = "busy",
                          .bounds  = {0, 0, 48, 48},
                          .payload = ms::ActivityIndicatorSpec{.colorToken = "Theme.Colors.Title", .periodMs = 1000}}};
                      static constexpr mdux::draw::DrawBudget motionBudget{.maxVertices = 1024, .maxIndices = 2048, .maxCommands = 16};
                      const ms::ScreenPackage                 motionScreen{.id            = "noheap-motion",
                                                                           .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth  = 64,
                                                                           .surfaceHeight = 64,
                                                                           .nodes         = motionNodes,
                                                                           .budget        = motionBudget};
                      std::vector<mdux::draw::UiVertex>    vertices(motionBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(motionBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(motionBudget.maxCommands);
                      auto                                 created = mdux::draw::DrawList::create(vertices, indices, commands, motionBudget);
                      checks.expect(created.has_value(), "the list is created");
                      if (!created.has_value()) {
                          checks.raise();
                          return;
                      }
                      std::size_t       drawn  = 0;
                      const std::size_t before = allocations();
                      for (std::uint64_t now = 0; now <= 1000; now += ms::animationStepMs) {
                          created->reset();
                          const ms::MotionView motion{.nowMs = now, .reducedMotion = now % 40 == 0};
                          if (ms::render(motionScreen, *created, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, motion).has_value()) {
                              ++drawn;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 51, std::format("every phase is drawn, got {}", drawn));
                      checks.expect(after == before, std::format("{} allocations", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register scalarsAllocateNothing{
    "Binding and drawing the scalar indicators allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-scalars")
            .Given("a screen carrying a zoned Bar and Scale, an ArcGauge and an ActivityIndicator", [] {})
            .When("values across their range are bound and drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                            checks;
                      static constexpr std::array<ms::ScaleZone, 1> bands{ms::ScaleZone{.low = 80, .high = 100, .colorToken = "Theme.Colors.Fault"}};
                      static constexpr ms::ScaleSpec                 shape{.colorToken  = "Theme.Colors.Title",
                                                                           .shape       = ms::ScaleShape::Linear,
                                                                           .labels      = ms::ScaleLabels::None,
                                                                           .orientation = ms::Orientation::Horizontal,
                                                                           .maximum     = 100,
                                                                           .majorStep   = 50,
                                                                           .minorStep   = 50,
                                                                           .zones       = bands};
                      static constexpr ms::NodeRect                  scaleBounds{.x = 0, .y = 130, .width = 200, .height = 24};
                      static constexpr std::array<ms::ScaleTick, 3>  ticks = [] {
                          std::array<ms::ScaleTick, 3> placed{};
                          for (std::size_t index = 0; index < placed.size(); ++index) {
                              const ms::ScaleTickPlace place = ms::scaleTickPlace(shape, scaleBounds, index);
                              placed[index] = {.value = place.value, .x0 = place.x0, .y0 = place.y0, .x1 = place.x1, .y1 = place.y1, .major = place.major};
                          }
                          return placed;
                      }();
                      static constexpr ms::ScaleSpec scale = [] {
                          ms::ScaleSpec spec = shape;
                          spec.ticks         = ticks;
                          return spec;
                      }();
                      static constexpr std::array<ms::CompiledNode, 4> scalarNodes{
                          ms::CompiledNode{.id      = "level",
                                           .bounds  = {0, 0, 200, 28},
                                           .payload = ms::ScalarSpec{.kind        = ms::ScalarKind::Bar,
                                                                     .source      = "s",
                                                                     .colorToken  = "Theme.Colors.Title",
                                                                     .orientation = ms::Orientation::Horizontal,
                                                                     .maximum     = 100,
                                                                     .zones       = bands}},
                          ms::CompiledNode{.id      = "dial",
                                           .bounds  = {0, 40, 80, 80},
                                           .payload = ms::ScalarSpec{.kind       = ms::ScalarKind::ArcGauge,
                                                                     .source     = "s",
                                                                     .colorToken = "Theme.Colors.Title",
                                                                     .maximum    = 100,
                                                                     .startAngle = 135,
                                                                     .sweepAngle = 270,
                                                                     .zones      = bands}},
                          ms::CompiledNode{.id = "busy", .bounds = {100, 40, 40, 40}, .payload = ms::ActivityIndicatorSpec{.colorToken = "Theme.Colors.Title"}},
                          ms::CompiledNode{.id = "scale", .bounds = scaleBounds, .payload = scale}
                      };
                      static constexpr mdux::draw::DrawBudget scalarBudget{.maxVertices = 1024, .maxIndices = 2048, .maxCommands = 16};
                      const ms::ScreenPackage                 scalarScreen{.id            = "noheap-scalars",
                                                                           .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                           .surfaceWidth  = 200,
                                                                           .surfaceHeight = 160,
                                                                           .nodes         = scalarNodes,
                                                                           .budget        = scalarBudget};
                      checks.expect(scalarScreen.validate().has_value(), "the screen is valid");

                      std::vector<mdux::draw::UiVertex>    vertices(scalarBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(scalarBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(scalarBudget.maxCommands);
                      auto                                 created = mdux::draw::DrawList::create(vertices, indices, commands, scalarBudget);
                      checks.expect(created.has_value(), "the list is created");
                      if (!created.has_value()) {
                          checks.raise();
                          return;
                      }
                      auto&             list   = *created;
                      std::size_t       drawn  = 0;
                      const std::size_t before = allocations();
                      for (std::int64_t value = 0; value <= 100; value += 20) {
                          const std::array slots{ms::ScalarSlot{"level", value}, ms::ScalarSlot{"dial", value}};
                          const auto       bound = ms::ScalarBinding::create(scalarScreen, slots);
                          list.reset();
                          if (bound.has_value() && ms::render(scalarScreen, list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound).has_value()) {
                              ++drawn;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == 6, std::format("every frame drawn ({})", drawn));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register chartsAllocateNothing{
    "Binding and drawing the charts allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-charts")
            .Given("a screen carrying a LineChart, a BarChart and a ScatterChart with a font bound", [] {})
            .When("full and gapped series are bound and drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks checks;
                      static const mdux::font::FontPackage font = [] {
                          mdux::font::FontPackage built;
                          built.id                     = "noheap-charts";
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
                      }();
                      static const std::array<std::byte, 6> records{};
                      static const mdux::text::TextPackage  text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-charts-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-charts";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          built.runs.push_back(
                              mdux::text::TextRun{.id = "STR-UNUSED", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                      static constexpr std::array<std::string_view, 2> colours{"Theme.Colors.Title", "Theme.Colors.ScoreDigits"};
                      static constexpr auto chartOf = [](ms::ChartKind kind, ms::NodeRect bounds) {
                          return ms::ChartSpec{.kind           = kind,
                                               .source         = "s",
                                               .axisColorToken = "Theme.Colors.Title",
                                               .grid           = ms::ChartGrid::None,
                                               .series         = 2,
                                               .maxPoints      = 8,
                                               .xMaximum       = 10,
                                               .yMinimum       = -10,
                                               .yMaximum       = 10,
                                               .plot           = ms::chartPlot(kind, bounds),
                                               .colorTokens    = colours};
                      };
                      static constexpr std::array<ms::CompiledNode, 2> chartNodes{
                          ms::CompiledNode{.id = "line", .bounds = {0, 0, 200, 120}, .payload = chartOf(ms::ChartKind::LineChart, {0, 0, 200, 120})},
                          ms::CompiledNode{.id = "scatter", .bounds = {0, 120, 200, 120}, .payload = chartOf(ms::ChartKind::ScatterChart, {0, 120, 200, 120})}
                      };
                      static constexpr mdux::draw::DrawBudget chartBudget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 512};
                      const ms::ScreenPackage                 chartScreen{.id                   = "noheap-charts",
                                                                          .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                          .surfaceWidth         = 200,
                                                                          .surfaceHeight        = 240,
                                                                          .approvedTextPackages = approvals,
                                                                          .nodes                = chartNodes,
                                                                          .budget               = chartBudget};
                      const auto words =
                          ms::TextBinding::create(chartScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      std::vector<mdux::draw::UiVertex>    vertices(chartBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(chartBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(chartBudget.maxCommands);
                      auto                                 created = mdux::draw::DrawList::create(vertices, indices, commands, chartBudget);
                      checks.expect(words.has_value() && created.has_value(), "the bindings and the list are created");
                      if (!words.has_value() || !created.has_value()) {
                          checks.raise();
                          return;
                      }
                      auto&                         list = *created;
                      std::array<ms::ChartPoint, 8> points{};
                      std::size_t                   drawn  = 0;
                      const std::size_t             before = allocations();
                      for (std::size_t gap = 0; gap < points.size(); ++gap) {
                          for (std::size_t index = 0; index < points.size(); ++index) {
                              points[index] = {.x = static_cast<float>(index), .y = index % 2 == 0 ? 20.0F : -5.0F, .present = index != gap};
                          }
                          const std::array slots{ms::ChartSlot{"line", 0, points}, ms::ChartSlot{"line", 1, points}, ms::ChartSlot{"scatter", 0, points}};
                          const auto       bound = ms::ChartBinding::create(chartScreen, slots);
                          list.reset();
                          if (bound.has_value() && ms::render(chartScreen, list, mdux::spec::localeOf(chartScreen, *words), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound).has_value()) {
                              ++drawn;
                          }
                      }
                      const std::size_t after = allocations();
                      checks.expect(drawn == points.size(), std::format("every frame drawn ({})", drawn));
                      checks.expect(after == before, std::format("{} allocation(s)", after - before));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register tablesAllocateNothing{
    "Binding, paging and drawing a table allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-tables")
            .Given("a screen carrying a paged table with a font bound", [] {})
            .When("every page is bound with every data quality and drawn", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks checks;
                      static const mdux::font::FontPackage font = [] {
                          mdux::font::FontPackage built;
                          built.id                     = "noheap-tables";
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
                      }();
                      static const std::array<std::byte, 6> records{};
                      static const mdux::text::TextPackage  text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-tables-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-tables";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          built.runs.push_back(
                              mdux::text::TextRun{.id = "STR-A", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                          return built;
                      }();
                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };
                                            static constexpr std::array<std::string_view, 2> headers{"STR-A", "STR-A"};
                      static constexpr std::array<ms::CellKind, 2>     kinds{ms::CellKind::State, ms::CellKind::Numeric};
                      static constexpr std::array<std::string_view, 1> vocabulary{"STR-A"};
                      static constexpr std::array<std::string_view, 1> templates{"COUNT"};
                      static constexpr std::array<std::string_view, 1> patterns{"##"};
                      static constexpr ms::TableSpec                   spec{.kind        = ms::TableKind::Table,
                                                                            .source      = "s",
                                                                            .colorToken  = "Theme.Colors.TopbarBackground",
                                                                            .maxRows     = 10,
                                                                            .rowsPerPage = 4,
                                                                            .columnKeys  = headers,
                                                                            .columnKinds = kinds,
                                                                            .stateKeys   = vocabulary,
                                                                            .templateIds      = templates,
                                                                            .templatePatterns = patterns};
                      static constexpr std::array<ms::CompiledNode, 1> tableNodes{ms::CompiledNode{.id = "records", .bounds = {0, 0, 200, 152}, .payload = spec}};
                      static constexpr mdux::draw::DrawBudget          tableBudget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 1024};
                      const ms::ScreenPackage                          tableScreen{.id                   = "noheap-tables",
                                                                                   .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                                   .surfaceWidth         = 200,
                                                                                   .surfaceHeight        = 160,
                                                                                   .approvedTextPackages = approvals,
                                                                                   .nodes                = tableNodes,
                                                                                   .budget               = tableBudget};
                      const auto words_ =
                          ms::TextBinding::create(tableScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      std::vector<mdux::draw::UiVertex>    vertices(tableBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(tableBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(tableBudget.maxCommands);
                      auto                                 created = mdux::draw::DrawList::create(vertices, indices, commands, tableBudget);
                      checks.expect(words_.has_value() && created.has_value(), "the bindings and the list are created");
                      if (!words_.has_value() || !created.has_value()) {
                          checks.raise();
                          return;
                      }
                      auto&                         list = *created;
                      std::array<ms::TableCell, 20> cells{};
                      std::size_t                   drawn  = 0;
                      std::uint32_t                 first  = 0;
                      const std::size_t             before = allocations();
                      for (std::uint8_t quality = 0; quality < ms::dataQualityCount; ++quality) {
                          for (std::size_t index = 0; index < cells.size(); ++index) {
                              cells[index] = {.value = static_cast<std::int64_t>(index % 2 == 0 ? 0 : index), .quality = quality};
                          }
                          first = 0;
                          for (;;) {
                              const std::array slots{ms::TableSlot{.nodeId = "records", .cells = cells, .rows = 10, .first = first}};
                              const auto       bound = ms::TableBinding::create(tableScreen, slots);
                              list.reset();
                              if (bound && ms::render(tableScreen, list, mdux::spec::localeOf(tableScreen, *words_), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *bound)) {
                                  ++drawn;
                              }
                              const auto next = ms::tablePage(spec, 10, first, true);
                              if (!next) {
                                  break;
                              }
                              first = *next;
                          }
                      }
                      checks.expect(allocations() == before, "binding, paging and drawing allocate nothing");
                      checks.expect(drawn == 3U * ms::dataQualityCount, std::format("every page was drawn, got {}", drawn));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register selectionsAllocateNothing{
    "Binding, drawing, paging, pressing and keyboard-operating list controls allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-selection")
            .Given("a screen carrying a Dropdown, an OptionList and a WheelPicker", [] {})
            .When("each is bound, drawn open and closed, stepped and pressed", [] {})
            .Then("no operator new is called",
                  [] {
                      mdux::spec::Checks                               checks;
                      static constexpr std::array<std::string_view, 5> keys{"STR-1", "STR-2", "STR-3", "STR-4", "STR-5"};
                      static constexpr std::array<ms::CompiledNode, 3> selectionNodes{
                          ms::CompiledNode{.id      = "category",
                                           .bounds  = {0, 0, 200, 28},
                                           .payload = ms::SelectionSpec{.kind        = ms::SelectionKind::Dropdown,
                                           .requirement = "REQ",
                                           .source      = "s",
                                           .colorToken  = "Theme.Colors.Title",
                                           .mode        = ms::SelectionMode::Single,
                                           .visibleRows = 3,
                                           .popup       = {0, 28, 200, 108},
                                           .keys        = keys}},
                          ms::CompiledNode{   .id      = "items",
                                           .bounds  = {0, 140, 200, 108},
                                           .payload = ms::SelectionSpec{.kind        = ms::SelectionKind::OptionList,
                                           .requirement = "REQ",
                                           .source      = "s",
                                           .colorToken  = "Theme.Colors.Title",
                                           .mode        = ms::SelectionMode::Multiple,
                                           .maxSelected = 2,
                                           .visibleRows = 3,
                                           .keys        = keys}},
                          ms::CompiledNode{ .id      = "profile",
                                           .bounds  = {0, 250, 200, 132},
                                           .payload = ms::SelectionSpec{.kind        = ms::SelectionKind::WheelPicker,
                                           .requirement = "REQ",
                                           .source      = "s",
                                           .colorToken  = "Theme.Colors.Title",
                                           .mode        = ms::SelectionMode::Single,
                                           .visibleRows = 3,
                                           .keys        = keys}}
                      };
                      static constexpr std::array<ms::TextPackageApproval, 1> approval{
                          ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = {1}}
                      };
                      static constexpr mdux::draw::DrawBudget listBudget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 32};
                      const ms::ScreenPackage                 listScreen{.id                   = "noheap-selection",
                                                                         .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                         .surfaceWidth         = 200,
                                                                         .surfaceHeight        = 382,
                                                                         .approvedTextPackages = approval,
                                                                         .nodes                = selectionNodes,
                                                                         .budget               = listBudget};
                      checks.expect(listScreen.validate().has_value(), "the screen is valid");

                      std::vector<mdux::draw::UiVertex>    vertices(listBudget.maxVertices);
                      std::vector<mdux::draw::Index>       indices(listBudget.maxIndices);
                      std::vector<mdux::draw::DrawCommand> commands(listBudget.maxCommands);
                      auto                                 created = mdux::draw::DrawList::create(vertices, indices, commands, listBudget);
                      checks.expect(created.has_value(), "the list is created");
                      if (!created.has_value()) {
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList& list = *created;

                      std::array<ms::SelectionSlot, 3> slots{
                          ms::SelectionSlot{.nodeId = "category", .selected = 1U},
                          ms::SelectionSlot{   .nodeId = "items", .selected = 1U},
                          ms::SelectionSlot{ .nodeId = "profile", .selected = 1U}
                      };
                      const auto&          spec = std::get<ms::SelectionSpec>(selectionNodes[1].payload);
                      ms::KeyboardOperator keys_;
                      std::size_t          drawn = 0, refused = 0, resolved = 0;
                      const std::size_t    before = allocations();
                      for (std::uint32_t option = 0; option < 7; ++option) {
                          slots[0].open      = option % 2 == 0;
                          slots[0].selected  = 1U << option;
                          const auto binding = ms::SelectionBinding::create(listScreen, slots);
                          if (!binding.has_value()) {
                              refused += binding.error() == ms::ScreenError::SelectionOutOfRange ? 1U : 0U;
                              continue;
                          }
                          list.reset();
                          if (ms::render(listScreen, list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding).has_value()) {
                              ++drawn;
                          }
                          (void)ms::selectionPage(spec, 0, true);
                          (void)ms::selectionStepped(spec, 1U, true);
                          (void)ms::selectionChosen(spec, 1U, 1);
                          for (std::int32_t y = 0; y < listScreen.surfaceHeight; y += 3) {
                              const auto press = ms::resolvePress(listScreen, 100, y, ms::LockBinding::unbound(listScreen), *binding);
                              resolved        += press.has_value() && press->has_value() ? 1U : 0U;
                          }
                          keys_.focusNext(listScreen, ms::LockBinding::unbound(listScreen), {}, *binding);
                          (void)keys_.enterDown(listScreen,
                                                {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit},
                                                ms::LockBinding::unbound(listScreen),
                                                {},
                                                *binding);
                          (void)keys_.enterUp(listScreen,
                                              {.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit},
                                              ms::LockBinding::unbound(listScreen),
                                              {},
                                              *binding);
                          (void)
                              keys_.escape(listScreen, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Cancel}, *binding, ms::LockBinding::unbound(listScreen));
                      }
                      const std::size_t after = allocations();

                      checks.expect(drawn == 5, std::format("each option is drawn, got {}", drawn));
                      checks.expect(refused == 2, std::format("the two past the end are refused, got {}", refused));
                      checks.expect(resolved > 0, "the controls resolve presses");
                      checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register marksAllocateNothing{
    "Drawing a QR symbol and a barcode allocates nothing (#493)", "noheap", [] {
        return speclab::Test("screen-marks-no-allocation")
            .Given("a screen of one mark of each kind", [] {})
            .When("it is drawn repeatedly into prepared storage", [] {})
            .Then("the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                static constexpr std::array<ms::IconRect, 2> runs{ms::IconRect{.x = 0, .y = 0, .width = 7, .height = 1},
                                                                  ms::IconRect{.x = 8, .y = 0, .width = 1, .height = 1}};
                static constexpr std::array<ms::CompiledNode, 2> markNodes{
                    ms::CompiledNode{.id      = "qr",
                                     .bounds  = {0, 0, 29, 29},
                                     .payload = ms::MarkSpec{.kind         = ms::MarkKind::QrCode,
                                                             .correction   = ms::QrCorrection::L,
                                                             .payload      = "A",
                                                             .columns      = 21,
                                                             .rows         = 21,
                                                             .modulePixels = 1,
                                                             .modules      = runs}},
                    ms::CompiledNode{.id      = "bars",
                                     .bounds  = {0, 32, 66, 16},
                                     .payload = ms::MarkSpec{.kind         = ms::MarkKind::Barcode,
                                                             .symbology    = ms::Symbology::Code128,
                                                             .payload      = "A",
                                                             .columns      = 46,
                                                             .rows         = 1,
                                                             .modulePixels = 1,
                                                             .modules      = runs}}};
                static constexpr ms::ScreenPackage screen{.id = "marks", .surfaceWidth = 66, .surfaceHeight = 48, .nodes = markNodes, .budget = budget};
                static_assert(screen.validate().has_value());
                static std::array<mdux::draw::UiVertex, 512>   vertices{};
                static std::array<mdux::draw::Index, 768>      indices{};
                static std::array<mdux::draw::DrawCommand, 16> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                speclab::core::Assertions::require(created.has_value(), "the storage satisfies the budget");
                mdux::draw::DrawList list   = std::move(*created);
                const std::size_t    before = allocations();
                std::size_t          drawn  = 0;
                for (int round = 0; round < 8; ++round) {
                    list.reset();
                    drawn += ms::render(screen, list).has_value() ? 1U : 0U;
                }
                const std::size_t after = allocations();
                checks.expect(drawn == 8, "every frame is drawn");
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register textEntryAllocatesNothing{
    "Drawing, editing and pressing text areas, masked fields and keyboards allocates nothing (#488)", "noheap", [] {
        return speclab::Test("screen-text-entry-no-allocation")
            .Given("a masked field, a two-line area and a keyboard typing into the area", [] {})
            .When("keys are pressed, their strokes applied and the frame drawn", [] {})
            .Then("each stroke names the area alone, the frame is drawn and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                // Printable ASCII and the four signs the command keys show.
                static const mdux::font::FontPackage font = [] {
                    mdux::font::FontPackage built;
                    built.id                     = "noheap-entry";
                    built.unitsPerEm             = 1000;
                    built.pixelSize              = 10;
                    built.locales                = {"en-US"};
                    built.atlas.path             = "atlas.bin";
                    built.atlas.width            = 64;
                    built.atlas.height           = 64;
                    built.atlas.byteLength       = 64 * 64;
                    built.atlas.sha256           = std::string(64, 'a');
                    built.atlas.occupancyPercent = 25;
                    const auto add = [&](char32_t point) {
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
                    };
                    for (char32_t point = U' '; point <= U'z'; ++point) {
                        add(point);
                    }
                    add(char32_t{0x00B6});
                    add(char32_t{0x2190});
                    add(char32_t{0x2191});
                    add(char32_t{0x21B5});
                    built.restrictedCharset = {{.first = U' ', .last = U'z'}, {.first = 0x00B6, .last = 0x00B6}, {.first = 0x2190, .last = 0x2191}, {.first = 0x21B5, .last = 0x21B5}};
                    return built;
                }();
                static const std::array<std::byte, 6> records{};
                static const mdux::text::TextPackage  text = [] {
                    mdux::text::TextPackage built;
                    built.header.id         = "noheap-entry-text";
                    built.header.kind       = std::string{mdux::text::packageKind};
                    built.atlasId           = "noheap-entry";
                    built.locale            = "en-US";
                    built.sidecarPath       = "runs.bin";
                    built.sidecarByteLength = records.size();
                    built.sidecarSha256     = mdux::evidence::sha256(records);
                    built.runs.push_back(
                        mdux::text::TextRun{.id = "STR-UNUSED", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                    return built;
                }();
                const auto canonical = text.write();
                speclab::core::Assertions::require(canonical.has_value(), "the fixture package serializes");
                const std::array approvals{ms::TextPackageApproval{
                    .locale        = text.locale,
                    .packageId     = text.header.id,
                    .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}};

                static constexpr std::array<std::uint8_t, 2>    rowLengths{3, 4};
                static constexpr std::array<ms::KeyboardKey, 7> held{
                    ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = U'a', .shifted = U'A'},
                    ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = U'1'},
                    ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = U' '},
                    ms::KeyboardKey{.command = ms::KeyCommand::Shift},
                    ms::KeyboardKey{.command = ms::KeyCommand::DeleteBack},
                    ms::KeyboardKey{.command = ms::KeyCommand::NewLine},
                    ms::KeyboardKey{.command = ms::KeyCommand::Commit}};
                static constexpr std::array<ms::KeyboardLocale, 1> locales{
                    ms::KeyboardLocale{.locale = "en-US", .rowLengths = rowLengths, .keys = held}};
                static constexpr std::array<ms::CompiledNode, 3> entryNodes{
                    ms::CompiledNode{.id      = "code",
                                     .bounds  = {0, 0, 100, 20},
                                     .payload = ms::TextInputSpec{.source = "CODE", .colorToken = "Theme.Colors.Title", .maxLength = 8, .masked = true}},
                    ms::CompiledNode{.id      = "note",
                                     .bounds  = {0, 22, 100, 30},
                                     .payload = ms::TextInputSpec{.source = "NOTE", .colorToken = "Theme.Colors.Title", .maxLength = 12, .requirement = "REQ-NH-TE", .lines = 2}},
                    ms::CompiledNode{.id      = "keys",
                                     .bounds  = {0, 60, 200, 100},
                                     .payload = ms::KeyboardSpec{.target = "note", .layout = "probe", .kind = ms::KeypadKeys::Layout, .locales = locales}}};
                static constexpr mdux::draw::DrawBudget roomy{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 64};
                const ms::ScreenPackage screen{.id                   = "noheap-entry",
                                               .schemaVersion        = mdux::evidence::kSchemaVersion,
                                               .surfaceWidth         = 200,
                                               .surfaceHeight        = 160,
                                               .approvedTextPackages = approvals,
                                               .nodes                = entryNodes,
                                               .budget               = roomy};
                const auto textBound = ms::TextBinding::create(screen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                static std::array<mdux::draw::UiVertex, 2048>  vertices{};
                static std::array<mdux::draw::Index, 3072>     indices{};
                static std::array<mdux::draw::DrawCommand, 64> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, roomy);
                speclab::core::Assertions::require(screen.validate().has_value() && textBound.has_value() && created.has_value(), "the fixture binds");
                mdux::draw::DrawList list = std::move(*created);

                std::array<char32_t, 12> storage{};
                auto editor = ms::FieldEditor::create("note", storage, {}, font.restrictedCharset, {}, 12, 2);
                speclab::core::Assertions::require(editor.has_value(), "the area's editor is made");
                (void)editor->focus({.kind = ms::FocusKind::Enter, .nodeId = "note"});
                const std::array<char32_t, 4> secret{U'1', U'2', U'3', U'4'};

                const ms::KeyboardView shown{.locale = "en-US", .shifted = "keys"};
                std::size_t            strokes = 0;
                std::size_t            astray  = 0;
                std::size_t            drawn   = 0;
                const std::size_t      before  = allocations();
                for (std::uint32_t key = 0; key < held.size(); ++key) {
                    const ms::NodeRect cell  = ms::keyboardCell(locales[0], entryNodes[2].bounds, key);
                    const auto         press =
                        ms::resolvePress(screen, cell.x + cell.width / 2, cell.y + cell.height / 2, ms::LockBinding::unbound(screen), {}, {}, shown);
                    if (!press.has_value() || !press->has_value() || (*press)->option != key) {
                        ++astray;
                        continue;
                    }
                    const auto stroke = ms::keyStroke(screen, (*press)->nodeId, shown, (*press)->option);
                    if (!stroke.has_value() || stroke->target != "note") {
                        ++astray;
                        continue;
                    }
                    ++strokes;
                    if (stroke->command == ms::KeyCommand::Scalar) {
                        (void)editor->handleText({.scalar = stroke->scalar});
                    } else if (stroke->command == ms::KeyCommand::NewLine) {
                        (void)editor->handleText({.scalar = U'\n'});
                    }
                    const std::array<ms::TextInputSlot, 2> slots{ms::TextInputSlot{.nodeId = "code", .text = secret, .caret = 4},
                                                                 ms::TextInputSlot{.nodeId = "note", .text = editor->value(), .caret = editor->caret()}};
                    const auto inputs = ms::TextInputBinding::create(screen, slots);
                    list.reset();
                    if (inputs.has_value()
                        && ms::render(screen, list, mdux::spec::localeOf(screen, *textBound), {}, {}, {}, {}, *inputs, {}, {}, {}, {}, {}, {}, {}, {}, {}, shown).has_value()) {
                        ++drawn;
                    }
                }
                const bool otherLocale = ms::render(screen, list, mdux::spec::localeOf(screen, *textBound), {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {.locale = "fr-FR"}).has_value();
                const bool           unbound     = ms::resolvePress(screen, 10, 70, ms::LockBinding::unbound(screen)).value_or(std::nullopt).has_value();
                ms::KeyboardOperator operated;
                operated.pointerPressed(screen, 10, 70, ms::LockBinding::unbound(screen));
                const bool focusedUnseen = !operated.focused().empty();
                operated.pointerPressed(screen, 10, 70, ms::LockBinding::unbound(screen), {}, {}, shown);
                const bool focusedShown = operated.focused() == "note";
                const std::size_t after = allocations();

                checks.expect(astray == 0 && strokes == held.size(), std::format("every key names the area alone, {} strokes", strokes));
                checks.expect(drawn == held.size(), std::format("every frame is drawn, got {}", drawn));
                // Shift shows capitals: "A", then "1", the space and the break.
                const std::u32string_view typed{editor->value().data(), editor->value().size()};
                checks.expect(typed == U"A1 \n", "the shifted letters and the break are what was typed");
                checks.expect(!otherLocale, "a keyboard view of another locale than the words is refused");
                checks.expect(!unbound, "a keyboard whose locale nobody named resolves no press");
                checks.expect(!focusedUnseen && focusedShown, "and focuses its field only through a key that is shown");
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register trendAllocatesNothing{
    "Binding and drawing the committed trend charts allocates nothing (#544)", "noheap", [] {
        return speclab::Test("screen-trend-no-allocation")
            .Given("the committed trend screen with its fr-FR package, a history and its events", [] {})
            .When("the history is bound and drawn over and over", [] {})
            .Then("frames are drawn and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& panel     = mdux::medui::generated::screen_trend_panel::screen;
                const auto               font      = mdux::font::FontPackage::parse(read("generated/font/dejavu-gallery/package.json"));
                const std::string        canonical = read("generated/text/gallery-fr-fr/package.json");
                const auto               text      = mdux::text::TextPackage::parse(canonical);
                const std::string        sidecar   = read("generated/text/gallery-fr-fr/runs.bin");
                speclab::core::Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
                const auto bound = ms::TextBinding::create(panel,
                                                           *font,
                                                           *text,
                                                           std::as_bytes(std::span{canonical.data(), canonical.size()}),
                                                           std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                static std::array<mdux::draw::UiVertex, 32768>   vertices{};
                static std::array<mdux::draw::Index, 49152>      indices{};
                static std::array<mdux::draw::DrawCommand, 1024> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, panel.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                std::array<ms::TrendSample, 25> samples{};
                for (std::size_t index = 0; index < samples.size(); ++index) {
                    samples[index] = {.atS = 100000 + static_cast<std::int64_t>(index) * 600, .value = 90.0F, .state = ms::TrendState::Measured};
                }
                samples[7].state = ms::TrendState::Missing;
                const std::array events{ms::TrendEvent{.atS = 101000, .marker = 0}, ms::TrendEvent{.atS = 110000, .marker = 1}};
                ms::TrendSlot    slot{.nodeId = "vitals",
                                      .window = {.endS = 100000 + 14400, .end = {.year = 2026, .month = 3, .day = 5, .hour = 1, .minute = 30, .second = 0}},
                                      .events = events};
                slot.series[0] = samples;
                const std::array slots{slot};

                std::size_t       drawn  = 0;
                // Joined before the window: the set is proved once, as a host does, and drawing from it allocates nothing.
                const auto locales = mdux::spec::localeOf(panel, *bound);
                const std::size_t before = allocations();
                for (std::size_t round = 0; round < 3; ++round) {
                    const auto trends = ms::TrendBinding::create(panel, slots);
                    list.reset();
                    if (trends.has_value()) {
                        const auto frame = ms::render(panel, list, locales, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *trends);
                        drawn += frame.has_value() ? 1 : 0;
                    }
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 3, std::format("every frame is drawn, got {}", drawn));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register durationAllocatesNothing{
    "Binding and drawing the committed duration displays allocates nothing (#545)", "noheap", [] {
        return speclab::Test("screen-duration-no-allocation")
            .Given("the committed timer screen with its fr-FR package and a duration for four displays", [] {})
            .When("the durations are bound, advanced and drawn over and over", [] {})
            .Then("frames are drawn and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& panel     = mdux::medui::generated::screen_timer_panel::screen;
                const auto               font      = mdux::font::FontPackage::parse(read("generated/font/dejavu-gallery/package.json"));
                const std::string        canonical = read("generated/text/gallery-fr-fr/package.json");
                const auto               text      = mdux::text::TextPackage::parse(canonical);
                const std::string        sidecar   = read("generated/text/gallery-fr-fr/runs.bin");
                speclab::core::Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
                const auto bound = ms::TextBinding::create(panel,
                                                           *font,
                                                           *text,
                                                           std::as_bytes(std::span{canonical.data(), canonical.size()}),
                                                           std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                static std::array<mdux::draw::UiVertex, 32768>   vertices{};
                static std::array<mdux::draw::Index, 49152>      indices{};
                static std::array<mdux::draw::DrawCommand, 1024> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, panel.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                std::array slots{
                    ms::DurationSlot{.nodeId = "timer-minutes", .meaning = ms::DurationMeaning::Elapsed, .run = ms::DurationRun::Running, .milliseconds = 754000},
                    ms::DurationSlot{.nodeId = "stopwatch-hours", .meaning = ms::DurationMeaning::Elapsed, .run = ms::DurationRun::Stopped, .milliseconds = 8047000},
                    ms::DurationSlot{.nodeId = "countdown-minutes", .meaning = ms::DurationMeaning::Remaining, .run = ms::DurationRun::Running, .milliseconds = 90000},
                    ms::DurationSlot{.nodeId = "countdown-hours", .meaning = ms::DurationMeaning::Remaining, .run = ms::DurationRun::Expired}};

                std::size_t       drawn  = 0;
                // Joined before the window: the set is proved once, as a host does, and drawing from it allocates nothing.
                const auto locales = mdux::spec::localeOf(panel, *bound);
                const std::size_t before = allocations();
                for (std::size_t round = 0; round < 3; ++round) {
                    slots[0].milliseconds += 1000;
                    const auto durations = ms::DurationBinding::create(panel, slots);
                    list.reset();
                    if (durations.has_value()) {
                        const auto frame = ms::render(panel, list, locales, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *durations);
                        drawn += frame.has_value() ? 1 : 0;
                    }
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 3, std::format("every frame is drawn, got {}", drawn));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register deviceStatusAllocatesNothing{
    "Binding and drawing the committed device statuses allocates nothing (#546)", "noheap", [] {
        return speclab::Test("screen-device-status-no-allocation")
            .Given("the committed readings screen with its fr-FR package and a state for five device statuses", [] {})
            .When("the states are bound, changed, marked stale and drawn over and over", [] {})
            .Then("frames are drawn and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& panel     = mdux::medui::generated::screen_gallery_readings::screen;
                const auto               font      = mdux::font::FontPackage::parse(read("generated/font/dejavu-gallery/package.json"));
                const std::string        canonical = read("generated/text/gallery-fr-fr/package.json");
                const auto               text      = mdux::text::TextPackage::parse(canonical);
                const std::string        sidecar   = read("generated/text/gallery-fr-fr/runs.bin");
                speclab::core::Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
                const auto bound = ms::TextBinding::create(panel,
                                                           *font,
                                                           *text,
                                                           std::as_bytes(std::span{canonical.data(), canonical.size()}),
                                                           std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                static std::array<mdux::draw::UiVertex, 32768>   vertices{};
                static std::array<mdux::draw::Index, 49152>      indices{};
                static std::array<mdux::draw::DrawCommand, 1024> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, panel.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                std::array slots{ms::StatusSlot{.nodeId = "device-battery", .state = 0},
                                 ms::StatusSlot{.nodeId = "device-mains", .state = 0},
                                 ms::StatusSlot{.nodeId = "device-link", .state = 1},
                                 ms::StatusSlot{.nodeId = "device-signal", .state = 2}};
                std::array states{ms::StateSlot{.nodeId = "device-mains", .quality = static_cast<std::uint8_t>(ms::DataQuality::Stale)}};

                std::size_t       drawn  = 0;
                // Joined before the window: the set is proved once, as a host does, and drawing from it allocates nothing.
                const auto locales = mdux::spec::localeOf(panel, *bound);
                const std::size_t before = allocations();
                for (std::uint32_t round = 0; round < 3; ++round) {
                    slots[0].state    = round;
                    const auto status = ms::StatusBinding::create(panel, slots);
                    const auto marked = ms::StateBinding::create(panel, states);
                    list.reset();
                    if (status.has_value() && marked.has_value()) {
                        const auto frame = ms::render(panel, list, locales, {}, {}, {}, *status, {}, {}, {}, *marked);
                        drawn += frame.has_value() ? 1 : 0;
                    }
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 3, std::format("every frame is drawn, got {}", drawn));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register containerBackgroundsAllocateNothing{
    "Drawing the committed container backgrounds of a Row, a Column, a Grid and an Overlay allocates nothing (#561)", "noheap", [] {
        return speclab::Test("screen-container-backgrounds-no-allocation")
            .Given("the committed gallery-layout screen, whose four container backgrounds each compile to a panel, with its fr-FR package", [] {})
            .When("the screen is drawn over and over", [] {})
            .Then("frames are drawn, a panel stands for each container and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& layout    = mdux::medui::generated::screen_gallery_layout::screen;
                const auto               font      = mdux::font::FontPackage::parse(read("generated/font/dejavu-gallery/package.json"));
                const std::string        canonical = read("generated/text/gallery-fr-fr/package.json");
                const auto               text      = mdux::text::TextPackage::parse(canonical);
                const std::string        sidecar   = read("generated/text/gallery-fr-fr/runs.bin");
                speclab::core::Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
                const auto bound = ms::TextBinding::create(layout,
                                                           *font,
                                                           *text,
                                                           std::as_bytes(std::span{canonical.data(), canonical.size()}),
                                                           std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                static std::array<mdux::draw::UiVertex, 32768>   vertices{};
                static std::array<mdux::draw::Index, 49152>      indices{};
                static std::array<mdux::draw::DrawCommand, 1024> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, layout.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                // The compiler resolves a container into a background panel and no node of its own, so the screen holds panels
                // where the four containers stood and the proof is that drawing them allocates nothing.
                const auto panels = static_cast<std::size_t>(
                    std::ranges::count_if(layout.nodes, [](const ms::CompiledNode& node) { return std::holds_alternative<ms::PanelSpec>(node.payload); }));

                std::size_t drawn = 0;
                // Joined before the window: the set is proved once, as a host does, and drawing from it allocates nothing.
                const auto        locales = mdux::spec::localeOf(layout, *bound);
                const std::size_t before  = allocations();
                for (std::uint32_t round = 0; round < 3; ++round) {
                    list.reset();
                    const auto frame = ms::render(layout, list, locales);
                    drawn += frame.has_value() ? 1 : 0;
                }
                const std::size_t after = allocations();

                checks.expect(panels >= 4, std::format("a panel stands for each of the four containers, got {}", panels));
                checks.expect(drawn == 3, std::format("every frame is drawn, got {}", drawn));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register nestedContainersAndImagesAllocateNothing{
    "Drawing the committed Column, Grid and Overlay around five bound images allocates nothing (#561)", "noheap", [] {
        return speclab::Test("screen-container-images-no-allocation")
            .Given("the committed container-layout screen and its approved brand-mark image package", [] {})
            .When("the screen is drawn over and over with the image bound", [] {})
            .Then("frames are drawn, no image is deferred and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& layout = mdux::medui::generated::screen_container_layout::screen;
                const std::string        json   = read("generated/image/brand-mark/package.json");
                const std::string        pixels = read("generated/image/brand-mark/pixels.rgba");
                const auto               image  = mdux::image::ImagePackage::parse(json);
                speclab::core::Assertions::require(image.has_value(), "the committed image package parses");
                const auto bound = ms::ImageBinding::create(
                    layout, *image, std::as_bytes(std::span{json.data(), json.size()}), std::as_bytes(std::span{pixels.data(), pixels.size()}));
                static std::array<mdux::draw::UiVertex, 4096>   vertices{};
                static std::array<mdux::draw::Index, 6144>      indices{};
                static std::array<mdux::draw::DrawCommand, 64> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, layout.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                std::size_t drawn  = 0;
                std::size_t deferred = 0;
                const std::size_t before = allocations();
                for (std::uint32_t round = 0; round < 3; ++round) {
                    list.reset();
                    const auto frame = ms::render(layout, list, {}, *bound);
                    drawn += frame.has_value() ? 1 : 0;
                    deferred += frame.has_value() ? frame->deferred : 1;
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 3, std::format("every frame is drawn, got {}", drawn));
                // An image with no package is deferred, so none deferred is five drawn a frame.
                checks.expect(deferred == 0, std::format("no image is deferred, got {}", deferred));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register viewportAllocatesNothing{
    "Binding and drawing a streaming viewport's waterfall allocates nothing (#561)", "noheap", [] {
        return speclab::Test("screen-viewport-no-allocation")
            .Given("a screen holding one streaming viewport and a caller-owned grid that wraps", [] {})
            .When("the grid is rebound after every row it takes and the screen is drawn each time", [] {})
            .Then("frames are drawn, a waterfall is expanded each time and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                static constexpr std::array<ms::CompiledNode, 1> nodes{
                    ms::CompiledNode{.id = "waterfall", .bounds = {0, 0, 32, 16}, .payload = ms::VulkanViewportSpec{.streamSource = "STREAM"}}};
                static constexpr mdux::draw::DrawBudget viewportBudget{.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 16};
                static constexpr ms::ScreenPackage      viewportScreen{.id            = "noheap-viewport",
                                                                       .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                       .surfaceWidth  = 32,
                                                                       .surfaceHeight = 16,
                                                                       .nodes         = nodes,
                                                                       .budget        = viewportBudget};
                static std::array<mdux::draw::UiVertex, 1024>   vertices{};
                static std::array<mdux::draw::Index, 1536>      indices{};
                static std::array<mdux::draw::DrawCommand, 16>  commands{};
                static std::array<float, 6 * 8>                 storage{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, viewportBudget);
                speclab::core::Assertions::require(created.has_value(), "the list is made");
                mdux::draw::DrawList list = std::move(*created);

                std::size_t       drawn     = 0;
                std::size_t       expanded  = 0;
                const std::size_t before    = allocations();
                for (std::size_t pass = 0; pass < 12; ++pass) {
                    // A ring that has wrapped: the oldest row moves with every pass, as a producer's would.
                    for (std::size_t cell = 0; cell < storage.size(); ++cell) {
                        storage[cell] = static_cast<float>((cell + pass) % 8) / 8.0F;
                    }
                    const ms::WaterfallGrid                 grid{.storage = storage, .bins = 8, .oldestRow = pass % 6, .rowCount = 4};
                    const std::array<ms::ViewportSlot, 1>   slots{ms::ViewportSlot{
                        .streamSource = "STREAM",
                        .grid         = &grid,
                        .style        = ms::WaterfallStyle{.minimum   = 0.0F,
                                                           .maximum   = 1.0F,
                                                           .lowColor  = {.r = 12, .g = 10, .b = 20, .a = 255},
                                                           .highColor = {.r = 220, .g = 140, .b = 40, .a = 255}}}};
                    const auto viewports = ms::ViewportBinding::create(viewportScreen, slots);
                    list.reset();
                    if (viewports.has_value()) {
                        const auto frame = ms::render(viewportScreen, list, {}, {}, {}, {}, {}, {}, *viewports);
                        drawn += frame.has_value() ? 1 : 0;
                        expanded += frame.has_value() ? frame->waterfalls : 0;
                    }
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 12, std::format("every frame is drawn, got {}", drawn));
                checks.expect(expanded == 12, std::format("a waterfall is expanded each frame, got {}", expanded));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register dateEntryAllocatesNothing{
    "Drawing, stepping and pressing the committed date and time controls allocates nothing (#489)", "noheap", [] {
        return speclab::Test("screen-date-entry-no-allocation")
            .Given("the committed schedule screen with its fr-FR package and a value for each control", [] {})
            .When("each point of a grid is pressed, each field stepped and each frame drawn", [] {})
            .Then("frames are drawn, presses resolve and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const ms::ScreenPackage& schedule  = mdux::medui::generated::screen_schedule_panel::screen;
                const auto               font      = mdux::font::FontPackage::parse(read("generated/font/dejavu-ui/package.json"));
                const std::string        canonical = read("generated/text/schedule-panel-fr-fr/package.json");
                const auto               text      = mdux::text::TextPackage::parse(canonical);
                const std::string        sidecar   = read("generated/text/schedule-panel-fr-fr/runs.bin");
                speclab::core::Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
                const auto bound = ms::TextBinding::create(schedule,
                                                           *font,
                                                           *text,
                                                           std::as_bytes(std::span{canonical.data(), canonical.size()}),
                                                           std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
                static std::array<mdux::draw::UiVertex, 4096>    vertices{};
                static std::array<mdux::draw::Index, 6144>       indices{};
                static std::array<mdux::draw::DrawCommand, 1024> commands{};
                auto created = mdux::draw::DrawList::create(vertices, indices, commands, schedule.budget);
                speclab::core::Assertions::require(bound.has_value() && created.has_value(), "the screen binds");
                mdux::draw::DrawList list = std::move(*created);

                constexpr std::array<std::string_view, 3> ids{"appointment", "start-time", "month-view"};
                constexpr std::array<std::int64_t, 3>     values{20261208, 1430, 20261208};
                std::array<const ms::DateTimeSpec*, 3>    specs{};
                std::array<ms::DateTimeSlot, 3>           slots{};
                for (std::size_t index = 0; index < ids.size(); ++index) {
                    specs[index] = std::get_if<ms::DateTimeSpec>(&schedule.find(ids[index])->payload);
                    speclab::core::Assertions::require(specs[index] != nullptr, "{} is a date or time control", ids[index]);
                    slots[index] = *ms::dateTimeSlot(*specs[index], ids[index], values[index]);
                }

                std::size_t       drawn   = 0;
                std::size_t       presses = 0;
                std::size_t       steps   = 0;
                // Joined before the window: the set is proved once, as a host does, and drawing from it allocates nothing.
                const auto locales = mdux::spec::localeOf(schedule, *bound);
                const std::size_t before  = allocations();
                for (std::size_t round = 0; round < 3; ++round) {
                    const auto dates = ms::DateTimeBinding::create(schedule, slots, "fr-FR");
                    list.reset();
                    if (dates.has_value()) {
                        const auto frame = ms::render(schedule, list, locales, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *dates);
                        drawn += frame.has_value() && frame->dates == slots.size() ? 1 : 0;
                        for (std::int32_t y = 8; y < schedule.surfaceHeight; y += 16) {
                            for (std::int32_t x = 8; x < schedule.surfaceWidth; x += 16) {
                                const auto press = ms::resolvePress(schedule, x, y, ms::LockBinding::unbound(schedule), {}, {}, {}, *dates);
                                presses += press.has_value() && press->has_value() ? 1 : 0;
                            }
                        }
                    }
                    for (std::size_t index = 0; index < slots.size(); ++index) {
                        for (std::size_t part = 0; part < 6; ++part) {
                            if (const auto next = ms::dateTimeStepped(*specs[index], slots[index], part); next.has_value()) {
                                ++steps;
                                if (part == 1) {
                                    slots[index] = *next;
                                }
                            }
                        }
                    }
                }
                const std::size_t after = allocations();

                checks.expect(drawn == 3, std::format("every frame draws the three controls, got {}", drawn));
                checks.expect(presses > 0 && steps > 0, "presses resolve and fields step");
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register theCounterMoves{"The allocation counter moves when something allocates", "noheap", [] {
                                               return speclab::Test("medui-screen-noheap-selftest")
                                                   .Given("the interposed operator new", [] {})
                                                   .When("a deliberate allocation is made", [] {})
                                                   .Then("the counter records it",
                                                         [] {
                                                             mdux::spec::Checks checks;

                                                             // Without this scenario the file would be a test that cannot fail: if the
                                                             // interposition ever stopped taking effect - a linker change, a static
                                                             // runtime, an inlined allocation - the counter would simply never move and
                                                             // every scenario below would pass.
                                                             const std::size_t before = allocations();
                                                             // volatile prevents Clang's release optimiser from proving the allocation
                                                             // and matching delete have no observable effect and removing both.
                                                             auto* volatile leaked   = new std::array<std::byte, 64>{};
                                                             const std::size_t after = allocations();
                                                             delete leaked;

                                                             checks.expect(after > before, std::format("the counter moved, {} then {}", before, after));
                                                             checks.raise();
                                                         })
                                                   .Execute();
                                           }};

const mdux::spec::Register renderingAllocatesNothing{
    "Rendering a frame allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render")
            .Given("a screen and storage sized once from its budget", [] {})
            .When("frames are recorded", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;

                      // Storage first, and outside the measurement: sizing it is the caller's job
                      // and may allocate on a real device. What must not allocate is the frame.
                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};

                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      const std::size_t before = allocations();
                      for (int frame = 0; frame < 8; ++frame) {
                          list.reset();
                          const auto recorded = ms::render(screen, list);
                          checks.expect(recorded.has_value(), "each frame is recorded");
                      }
                      const std::size_t after = allocations();

                      // Eight frames rather than one, because a first frame could allocate once and
                      // hide it as setup. A per-frame allocation would show up as eight.
                      checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register theMirroredArrangementAllocatesNothing{
    "Taking the right-to-left arrangement, drawing it and pressing it allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-direction")
            .Given("a screen carrying both arrangements", [] {})
            .When("the host selects the right-to-left one, draws it and presses it", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;

                      static constexpr std::array<ms::CompiledNode, 1> across{
                          ms::CompiledNode{.id = "mark", .bounds = {384, 112, 8, 8}, .payload = icon}
                      };
                      static constexpr ms::ScreenPackage both{.id                   = "noheap-direction",
                                                              .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                              .surfaceWidth         = 400,
                                                              .surfaceHeight        = 300,
                                                              .approvedTextPackages = defaultApprovals,
                                                              .nodes                = std::span{nodes}.last(1),
                                                              .budget               = budget,
                                                              .approvedIconPackages = iconApprovals,
                                                              .mirroredNodes        = across};
                      static_assert(both.validate().has_value(), "the screen under measurement must be one a device could hold");

                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};
                      auto                                           created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      const std::size_t before = allocations();
                      for (int frame = 0; frame < 8; ++frame) {
                          list.reset();
                          const auto arranged = both.variant(ms::LayoutDirection::RightToLeft);
                          checks.expect(arranged.has_value() && arranged->validate().has_value(), "the arrangement is taken");
                          checks.expect(arranged.has_value() && ms::render(*arranged, list).has_value(), "each frame is recorded");
                          checks.expect(arranged.has_value() && ms::resolvePress(*arranged, 388, 116, ms::LockBinding::unbound(*arranged)).has_value(),
                                        "each press resolves");
                      }
                      const std::size_t after = allocations();

                      checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register refusingAFrameAllocatesNothing{
    "Refusing a frame allocates nothing either",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-refusal")
            .Given("a screen naming a colour the governed table does not define", [] {})
            .When("the frame is refused and rolled back", [] {})
            .Then("the error path allocates nothing",
                  [] {
                      mdux::spec::Checks checks;

                      // The path review misses. An error type carrying a message, or a diagnostic
                      // assembled on the way out, allocates exactly where nobody is looking.
                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};

                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      constexpr ms::PanelSpec                   unknown{.colorToken = "Theme.Colors.NotInTheTable"};
                      constexpr std::array<ms::CompiledNode, 1> refusedNodes{
                          ms::CompiledNode{.id = "wrong", .bounds = {0, 0, 400, 40}, .payload = unknown}
                      };
                      const ms::ScreenPackage refused{.id                   = "refused",
                                                      .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                      .surfaceWidth         = 400,
                                                      .surfaceHeight        = 300,
                                                      .approvedTextPackages = {},
                                                      .nodes                = refusedNodes,
                                                      .budget               = budget};

                      const std::size_t before = allocations();
                      const auto        frame  = ms::render(refused, list);
                      const std::size_t after  = allocations();

                      checks.expect(!frame.has_value(), "the frame is refused");
                      if (!frame.has_value()) {
                          // describe() is on the path a caller takes after a refusal, so it is
                          // measured too: a string_view over a literal allocates nothing.
                          checks.expect(!ms::describe(frame.error()).empty(), "the error describes itself");
                      }
                      checks.expect(after == before, std::format("the error path allocates nothing, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawingTextAllocatesNothing{
    "Rendering a frame that draws text allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render-text")
            .Given("a screen whose label is joined to a font and text package", [] {})
            .When("frames are recorded", [] {})
            .Then(
                "the allocation counter does not move",
                [] {
                    mdux::spec::Checks checks;

                    // The packages are built before the measurement, and they *do* allocate - a
                    // FontPackage owns vectors. That is the caller's cost, paid once on a device
                    // at start-up or not at all if the packages are `constexpr`. What is measured
                    // is the join: `render()` reading them per frame.
                    static const mdux::font::FontPackage font = [] {
                        mdux::font::FontPackage built;
                        built.id                     = "noheap-ui";
                        built.unitsPerEm             = 1000;
                        built.pixelSize              = 10;
                        built.locales                = {"en-US"};
                        built.atlas.path             = "atlas.bin";
                        built.atlas.width            = 8;
                        built.atlas.height           = 8;
                        built.atlas.byteLength       = 64;
                        built.atlas.sha256           = std::string(64, 'a');
                        built.atlas.occupancyPercent = 25;
                        built.glyphs                 = {
                            {.codePoint       = U'A',
                             .glyphIndex      = 4,
                             .advanceWidth    = 700,
                             .leftSideBearing = 0,
                             .x               = 0,
                             .y               = 0,
                             .width           = 4,
                             .height          = 6,
                             .bitmapOriginX   = 0,
                             .bitmapOriginY   = 6}
                        };
                        built.restrictedCharset = {
                            {.first = U'A', .last = U'A'}
                        };
                        return built;
                    }();

                    // One record: glyph 0 at the run's own origin, little-endian, as
                    // `mdux::text::draw::decodeRecord()` reads it.
                    static const std::array<std::byte, 6> records{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};

                    static const mdux::text::TextPackage text = [] {
                        mdux::text::TextPackage built;
                        built.header.id         = "noheap-text";
                        built.header.kind       = std::string{mdux::text::packageKind};
                        built.atlasId           = "noheap-ui";
                        built.locale            = "en-US";
                        built.sidecarPath       = "runs.bin";
                        built.sidecarByteLength = records.size();
                        // The digests `create()` checks. Computed rather than written out, so the
                        // fixture cannot drift from the bytes above and start exercising the
                        // rejection path while claiming to measure the accepted one.
                        built.sidecarSha256 = mdux::evidence::sha256(records);
                        built.runs.push_back(
                            mdux::text::TextRun{.id = "STR-TITLE", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                        return built;
                    }();

                    // Through `create()`, which is the only way to obtain one - and which hashes
                    // the sidecar. That cost is the caller's, once, and sits outside the counter
                    // below on purpose: what this scenario measures is the frame, not the setup.
                    const auto canonical = text.write();
                    if (!canonical.has_value()) {
                        checks.expect(false, "the fixture package serializes");
                        checks.raise();
                        return;
                    }
                    const std::array approvals{
                        ms::TextPackageApproval{.locale        = text.locale,
                                                .packageId     = text.header.id,
                                                .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                    };
                    ms::ScreenPackage boundScreen    = screen;
                    boundScreen.approvedTextPackages = approvals;

                    const auto made = ms::TextBinding::create(boundScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                    if (!made.has_value()) {
                        checks.expect(false, "the fixture binding is valid");
                        checks.raise();
                        return;
                    }
                    const ms::TextBinding binding = *made;

                    static std::array<mdux::draw::UiVertex, 512>   vertices{};
                    static std::array<mdux::draw::Index, 768>      indices{};
                    static std::array<mdux::draw::DrawCommand, 16> commands{};

                    auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                    if (!created.has_value()) {
                        checks.expect(false, "the storage satisfies the budget");
                        checks.raise();
                        return;
                    }
                    mdux::draw::DrawList list = std::move(*created);

                    // Nothing inside the measured loop may format a message, which is a rule this
                    // scenario learned by breaking it: `std::format` allocates, so a per-frame
                    // assertion carrying one would report the test's own allocation as the
                    // runtime's. The outcome is captured and asserted after the counter is read.
                    std::uint32_t lastRects   = 0;
                    bool          allRecorded = true;

                    const std::size_t before = allocations();
                    for (int frame = 0; frame < 8; ++frame) {
                        list.reset();
                        const auto recorded = ms::render(boundScreen, list, mdux::spec::localeOf(boundScreen, binding));
                        if (!recorded.has_value()) {
                            allRecorded = false;
                            continue;
                        }
                        lastRects = recorded->rects;
                    }
                    const std::size_t after = allocations();

                    checks.expect(allRecorded, "each frame is recorded");
                    // The label is drawn rather than deferred, so this scenario measures the text
                    // path rather than the same deferred walk the case above measures.
                    checks.expect(lastRects == 6, std::format("the panel, the divider, two glyphs and two icon rectangles, got {}", lastRects));
                    checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                    checks.raise();
                })
            .Execute();
    }};

const mdux::spec::Register expandingATraceAllocatesNothing{
    "Expanding a bound waveform allocates nothing either",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render-trace")
            .Given("a screen whose SignalTrace is bound to a caller-owned ring", [] {})
            .When("frames are recorded while the producer writes into the ring", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;

                      // The path #257 adds, and the one with the most ways to allocate quietly: a
                      // per-frame scratch for the expanded polyline is the obvious implementation of a
                      // waveform, and it is the implementation this measurement exists to refuse. The
                      // ring, the slots and the storage are all the caller's, made once, outside the
                      // counter.
                      constexpr ms::SignalTraceSpec                    trace{.streamSource = "ECG_LEAD_II", .colorToken = "Theme.Colors.Nominal"};
                      static constexpr std::array<ms::CompiledNode, 1> traceNodes{
                          ms::CompiledNode{.id = "ecg", .bounds = {0, 0, 200, 60}, .payload = trace}
                      };
                      static constexpr mdux::draw::DrawBudget traceBudget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};
                      static constexpr ms::ScreenPackage      traceScreen{.id                   = "noheap-trace",
                                                                          .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                          .surfaceWidth         = 200,
                                                                          .surfaceHeight        = 60,
                                                                          .approvedTextPackages = {},
                                                                          .nodes                = traceNodes,
                                                                          .budget               = traceBudget};
                      static_assert(traceScreen.validate().has_value(), "the screen under measurement must be one a device could hold");

                      static std::array<float, 24>               samples{};
                      static ms::SampleRing                      ring{.storage = samples, .oldest = 0, .count = samples.size()};
                      static const std::array<ms::SignalSlot, 1> slots{
                          ms::SignalSlot{.streamSource = "ECG_LEAD_II",
                                         .ring         = &ring,
                                         .style        = ms::TraceStyle{.minimum = -1.0F, .maximum = 1.0F, .strokeWidth = 2}}
                      };

                      const auto made = ms::SignalBinding::create(traceScreen, slots);
                      if (!made.has_value()) {
                          checks.expect(false, "the fixture binding is valid");
                          checks.raise();
                          return;
                      }
                      const ms::SignalBinding binding = *made;

                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};

                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, traceBudget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      // Nothing inside the measured loop may format a message: `std::format`
                      // allocates, and a per-frame assertion carrying one would report the test's own
                      // allocation as the runtime's.
                      std::uint32_t lastTraces  = 0;
                      bool          allRecorded = true;

                      const std::size_t before = allocations();
                      for (int frame = 0; frame < 8; ++frame) {
                          // The producer, doing what a producer does between frames: writing one new
                          // sample and moving the ring's oldest index. A per-frame allocation hidden
                          // behind "the samples changed" would show up as eight.
                          samples[static_cast<std::size_t>(frame) % samples.size()] = 0.25F * static_cast<float>(frame % 5);
                          ring.oldest                                               = (ring.oldest + 1) % samples.size();

                          list.reset();
                          const auto recorded = ms::render(traceScreen, list, {}, {}, binding);
                          if (!recorded.has_value()) {
                              allRecorded = false;
                              continue;
                          }
                          lastTraces = recorded->traces;
                      }
                      const std::size_t after = allocations();

                      checks.expect(allRecorded, "each frame is recorded");
                      checks.expect(lastTraces == 1, std::format("the trace was expanded rather than left as a field, got {}", lastTraces));
                      checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawingAReadingAllocatesNothing{
    "Drawing a live reading and a clock allocates nothing either",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render-reading")
            .Given("a screen whose NumericDisplay and Clock are bound to live values", [] {})
            .When("frames are recorded while the value and the time advance", [] {})
            .Then(
                "the allocation counter does not move",
                [] {
                    mdux::spec::Checks checks;

                    // The path #258 adds. Its obvious wrong implementation is a `std::string` for
                    // the formatted number - `std::format` into a scratch, then draw the characters
                    // - and that is exactly what this measurement refuses. The pattern is a
                    // `string_view` over static storage, the digits go into a fixed array, and the
                    // glyphs are recorded straight into the caller's list.
                    static const mdux::font::FontPackage font = [] {
                        mdux::font::FontPackage built;
                        built.id                     = "noheap-reading";
                        built.unitsPerEm             = 1000;
                        built.pixelSize              = 10;
                        built.locales                = {"en-US"};
                        built.atlas.path             = "atlas.bin";
                        built.atlas.width            = 64;
                        built.atlas.height           = 64;
                        built.atlas.byteLength       = 64 * 64;
                        built.atlas.sha256           = std::string(64, 'a');
                        built.atlas.occupancyPercent = 25;
                        // U+002E to U+003A: the decimal point, the ten digits and the colon - every
                        // character `##.#` and `HH:MM:SS` need, and no more.
                        for (char32_t point = U'.'; point <= U':'; ++point) {
                            const auto slot = static_cast<std::uint32_t>(built.glyphs.size());
                            built.glyphs.push_back(mdux::font::GlyphRecord{.codePoint       = point,
                                                                           .glyphIndex      = static_cast<std::uint16_t>(slot + 1),
                                                                           .advanceWidth    = 1000,
                                                                           .leftSideBearing = 0,
                                                                           .x               = slot * 4,
                                                                           .y               = 0,
                                                                           .width           = 4,
                                                                           .height          = 6,
                                                                           .bitmapOriginX   = 0,
                                                                           .bitmapOriginY   = 6});
                        }
                        built.restrictedCharset = {
                            {.first = U'.', .last = U':'}
                        };
                        return built;
                    }();

                    static const std::array<std::byte, 6> records{};
                    static const mdux::text::TextPackage  text = [] {
                        mdux::text::TextPackage built;
                        built.header.id         = "noheap-reading-text";
                        built.header.kind       = std::string{mdux::text::packageKind};
                        built.atlasId           = "noheap-reading";
                        built.locale            = "en-US";
                        built.sidecarPath       = "runs.bin";
                        built.sidecarByteLength = records.size();
                        built.sidecarSha256     = mdux::evidence::sha256(records);
                        built.runs.push_back(
                            mdux::text::TextRun{.id = "STR-UNUSED", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                        return built;
                    }();

                    const auto canonical = text.write();
                    if (!canonical.has_value()) {
                        checks.expect(false, "the fixture package serializes");
                        checks.raise();
                        return;
                    }
                    const std::array approvals{
                        ms::TextPackageApproval{.locale        = text.locale,
                                                .packageId     = text.header.id,
                                                .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                    };

                    constexpr ms::NumericDisplaySpec                 pressure{.requirement = "REQ-1",
                                                                              .templateId  = "TPL-X",
                                                                              .source      = "SRC",
                                                                              .colorToken  = "Theme.Colors.ScoreDigits",
                                                                              .pattern     = "##.#"};
                    constexpr ms::ClockSpec                          wall{.format = ms::ClockFormat::TimeSeconds};
                    static constexpr std::array<ms::CompiledNode, 2> readingNodes{
                        ms::CompiledNode{.id = "pressure",  .bounds = {0, 0, 200, 20}, .payload = pressure},
                        ms::CompiledNode{   .id = "clock", .bounds = {0, 20, 200, 20},     .payload = wall}
                    };
                    ms::ScreenPackage readingScreen{.id                   = "noheap-reading",
                                                    .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                    .surfaceWidth         = 200,
                                                    .surfaceHeight        = 60,
                                                    .approvedTextPackages = approvals,
                                                    .nodes                = readingNodes,
                                                    .budget               = budget};

                    const auto textBound =
                        ms::TextBinding::create(readingScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                    if (!textBound.has_value()) {
                        checks.expect(false, "the fixture text binding is valid");
                        checks.raise();
                        return;
                    }
                    const ms::TextBinding textBinding = *textBound;

                    // The value and the time a producer moves between frames. Static so the binding
                    // can point at them, exactly as a device's would.
                    static ms::CivilTime                  now{.year = 2026, .month = 9, .day = 5, .hour = 8, .minute = 0, .second = 0};
                    static std::array<ms::ReadingSlot, 1> slots{
                        ms::ReadingSlot{.nodeId = "pressure", .rendering = "##.#", .value = 0}
                    };

                    const auto made = ms::ReadingBinding::create(readingScreen, slots, &now, "Theme.Colors.Neutral");
                    if (!made.has_value()) {
                        checks.expect(false, "the fixture reading binding is valid");
                        checks.raise();
                        return;
                    }
                    const ms::ReadingBinding readingBinding = *made;

                    static std::array<mdux::draw::UiVertex, 512>   vertices{};
                    static std::array<mdux::draw::Index, 768>      indices{};
                    static std::array<mdux::draw::DrawCommand, 16> commands{};

                    auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                    if (!created.has_value()) {
                        checks.expect(false, "the storage satisfies the budget");
                        checks.raise();
                        return;
                    }
                    mdux::draw::DrawList list = std::move(*created);

                    // Nothing inside the measured loop may format a message: `std::format`
                    // allocates, and a per-frame assertion carrying one would report the test's own
                    // allocation as the runtime's.
                    std::uint32_t lastReadings = 0;
                    bool          allRecorded  = true;

                    const std::size_t before = allocations();
                    for (int frame = 0; frame < 8; ++frame) {
                        // The producer, between frames. A reading that changes its digit count is
                        // the case a cached formatting buffer would allocate for.
                        slots[0].value = static_cast<std::int64_t>(frame) * 13;
                        now.second     = static_cast<std::uint8_t>(frame * 7);

                        list.reset();
                        const auto recorded = ms::render(readingScreen, list, mdux::spec::localeOf(readingScreen, textBinding), {}, {}, readingBinding);
                        if (!recorded.has_value()) {
                            allRecorded = false;
                            continue;
                        }
                        lastReadings = recorded->readings;
                    }
                    const std::size_t after = allocations();

                    checks.expect(allRecorded, "each frame is recorded");
                    checks.expect(lastReadings == 2, std::format("the reading and the clock were both drawn, got {}", lastReadings));
                    checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                    checks.raise();
                })
            .Execute();
    }};

const mdux::spec::Register drawingAMessageAllocatesNothing{
    "Drawing a message and a locale clock allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render-message")
            .Given("a Message and a Time12 clock laid out by a text package", [] {})
            .When("frames are recorded while the count, the variant and the time change", [] {})
            .Then("the allocation counter does not move", [] {
                mdux::spec::Checks checks;

                static const mdux::font::FontPackage font = [] {
                    mdux::font::FontPackage built;
                    built.id                     = "noheap-message";
                    built.unitsPerEm             = 1000;
                    built.pixelSize              = 10;
                    built.locales                = {"en-US"};
                    built.atlas.path             = "atlas.bin";
                    built.atlas.width            = 64;
                    built.atlas.height           = 64;
                    built.atlas.byteLength       = 64 * 64;
                    built.atlas.sha256           = std::string(64, 'a');
                    built.atlas.occupancyPercent = 25;
                    for (char32_t point = U'0'; point <= U'9'; ++point) {
                        const auto slot = static_cast<std::uint32_t>(built.glyphs.size());
                        built.glyphs.push_back(mdux::font::GlyphRecord{.codePoint       = point,
                                                                       .glyphIndex      = static_cast<std::uint16_t>(slot + 1),
                                                                       .advanceWidth    = 600,
                                                                       .leftSideBearing = 0,
                                                                       .x               = slot * 4,
                                                                       .y               = 0,
                                                                       .width           = 4,
                                                                       .height          = 6,
                                                                       .bitmapOriginX   = 0,
                                                                       .bitmapOriginY   = 6});
                    }
                    built.restrictedCharset = {
                        {.first = U'0', .last = U'9'}
                    };
                    return built;
                }();

                // Three runs of one record each: a static word and the two words of a variant slot.
                static const std::array<std::byte, 18> records{};
                static const mdux::text::TextPackage   text = [] {
                    mdux::text::TextPackage built;
                    built.header.id         = "noheap-message-text";
                    built.header.kind       = std::string{mdux::text::packageKind};
                    built.atlasId           = "noheap-message";
                    built.locale            = "en-US";
                    built.sidecarPath       = "runs.bin";
                    built.sidecarByteLength = records.size();
                    built.sidecarSha256     = mdux::evidence::sha256(records);
                    for (std::size_t run = 0; run < 3; ++run) {
                        const auto bytes = std::span{records}.subspan(run * 6, 6);
                        built.runs.push_back(mdux::text::TextRun{
                            .id = std::format("r{}", run), .byteOffset = run * 6, .byteLength = 6, .sha256 = mdux::evidence::sha256(bytes)});
                    }
                    built.numberFormat = mdux::text::NumberFormat{};
                    built.messages     = {
                        mdux::text::TextMessage{
                            .id       = "MSG",
                            .width    = 60,
                            .height   = 8,
                            .baseline = 7,
                            .slots    = {{.name = "count", .kind = mdux::text::SlotKind::Count, .pattern = "##"},
                                         {.name = "word", .kind = mdux::text::SlotKind::Variant, .variants = 2}},
                            .forms    = {{{.slot = 0, .x = 0}, {.run = "r0"}, {.slot = 1, .variantRuns = {"r1", "r2"}}}},
                            .selection = {{.first = 0, .form = 0}}},
                        mdux::text::TextMessage{.id       = "clock.Time12",
                                                .width    = 60,
                                                .height   = 8,
                                                .baseline = 7,
                                                .slots    = {{.name = "hour12", .pattern = "##"},
                                                             {.name = "minute", .pattern = "##"},
                                                             {.name = "second", .pattern = "##"},
                                                             {.name = "period", .kind = mdux::text::SlotKind::Variant, .variants = 2}},
                                                .forms    = {{{.slot = 0, .x = 0},
                                                              {.slot = 1, .x = 14},
                                                              {.slot = 2, .x = 28},
                                                              {.slot = 3, .variantRuns = {"r1", "r2"}}}}}};
                    return built;
                }();
                static const auto                                       canonical = text.write();
                static const std::array<ms::TextPackageApproval, 1>     approvals{
                    ms::TextPackageApproval{.locale = "en-US", .packageId = "noheap-message-text", .packageSha256 = text.canonicalSha256().value_or(mdux::evidence::Digest{})}};
                static const std::array<ms::CompiledNode, 2> nodes{
                    ms::CompiledNode{.id = "msg", .bounds = {0, 0, 100, 10}, .payload = ms::MessageSpec{.textKey = "MSG", .source = "s", .colorToken = "Theme.Colors.Neutral"}},
                    ms::CompiledNode{.id = "time", .bounds = {0, 10, 100, 10}, .payload = ms::ClockSpec{.format = ms::ClockFormat::Time12}}};
                static constexpr mdux::draw::DrawBudget budget{.maxVertices = 256, .maxIndices = 384, .maxCommands = 8};
                const ms::ScreenPackage                 screen{.id                   = "noheap-message",
                                                               .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                               .surfaceWidth         = 100,
                                                               .surfaceHeight        = 20,
                                                               .approvedTextPackages = approvals,
                                                               .nodes                = nodes,
                                                               .budget               = budget};

                Assertions::require(canonical.has_value(), "the fixture text package is valid");
                const auto textBound =
                    ms::TextBinding::create(screen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                static ms::CivilTime                      now{.year = 2026, .month = 12, .day = 8, .hour = 8, .minute = 0, .second = 0};
                static std::array<std::int64_t, 2>        values{};
                static const std::array<ms::ReadingSlot, 1> slots{ms::ReadingSlot{.nodeId = "msg", .values = values}};
                const auto                                bound = ms::ReadingBinding::create(screen, slots, &now, "Theme.Colors.Neutral");
                static std::array<mdux::draw::UiVertex, 256>  vertices{};
                static std::array<mdux::draw::Index, 384>     indices{};
                static std::array<mdux::draw::DrawCommand, 8> commands{};
                auto                                          list = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                Assertions::require(textBound.has_value() && bound.has_value() && list.has_value(), "the fixture binds");

                bool              allRecorded = true;
                const std::size_t before      = allocations();
                for (int frame = 0; frame < 8; ++frame) {
                    values[0]  = frame * 14;
                    values[1]  = frame % 2;
                    now.hour   = static_cast<std::uint8_t>(frame * 3);
                    list->reset();
                    allRecorded = ms::render(screen, *list, mdux::spec::localeOf(screen, *textBound), {}, {}, *bound).has_value() && allRecorded;
                }
                const std::size_t after = allocations();

                checks.expect(allRecorded, "each frame is recorded");
                checks.expect(!list->vertices().empty(), "something was drawn");
                checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register drawingInTwoFontsAllocatesNothing{
    "Drawing in two fonts of one sheet, one of them on its second page, allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-font-sheet")
            .Given("a screen whose NumericDisplay is drawn in a two-page role font and whose Clock in the Body font", [] {})
            .When("frames are recorded while the value and the time advance", [] {})
            .Then(
                "the allocation counter does not move",
                [] {
                    mdux::spec::Checks checks;

                    static const mdux::font::FontPackage font = [] {
                        mdux::font::FontPackage built;
                        built.id                     = "noheap-reading";
                        built.unitsPerEm             = 1000;
                        built.pixelSize              = 10;
                        built.locales                = {"en-US"};
                        built.atlas.path             = "atlas.bin";
                        built.atlas.width            = 64;
                        built.atlas.height           = 64;
                        built.atlas.byteLength       = 64 * 64;
                        built.atlas.sha256           = std::string(64, 'a');
                        built.atlas.occupancyPercent = 25;
                        // U+002E to U+003A: the decimal point, the ten digits and the colon - every
                        // character `##.#` and `HH:MM:SS` need, and no more.
                        for (char32_t point = U'.'; point <= U':'; ++point) {
                            const auto slot = static_cast<std::uint32_t>(built.glyphs.size());
                            built.glyphs.push_back(mdux::font::GlyphRecord{.codePoint       = point,
                                                                           .glyphIndex      = static_cast<std::uint16_t>(slot + 1),
                                                                           .advanceWidth    = 1000,
                                                                           .leftSideBearing = 0,
                                                                           .x               = slot * 4,
                                                                           .y               = 0,
                                                                           .width           = 4,
                                                                           .height          = 6,
                                                                           .bitmapOriginX   = 0,
                                                                           .bitmapOriginY   = 6});
                        }
                        built.restrictedCharset = {
                            {.first = U'.', .last = U':'}
                        };
                        return built;
                    }();

                    // The role font (#452): the same glyphs, all on the second of its two pages.
                    static const mdux::font::FontPackage large = [] {
                        mdux::font::FontPackage built = font;
                        built.id                      = "noheap-reading-large";
                        built.atlas.pageCount         = 2;
                        built.atlas.byteLength        = 64 * 64 * 2;
                        for (mdux::font::GlyphRecord& glyph : built.glyphs) {
                            glyph.page = 1;
                        }
                        return built;
                    }();
                    static const std::array<ms::FontApproval, 2> sheetFonts{
                        ms::FontApproval{      .packageId    = "noheap-reading",
                                         .pixelSize    = 10,
                                         .firstPage    = 0,
                                         .pageCount    = 1,
                                         .layoutSha256 = mdux::font::layoutDigest(font) },
                        ms::FontApproval{.packageId    = "noheap-reading-large",
                                         .pixelSize    = 10,
                                         .firstPage    = 1,
                                         .pageCount    = 2,
                                         .layoutSha256 = mdux::font::layoutDigest(large)}
                    };

                    static const std::array<std::byte, 6> records{};
                    static const mdux::text::TextPackage  text = [] {
                        mdux::text::TextPackage built;
                        built.header.id         = "noheap-reading-text";
                        built.header.kind       = std::string{mdux::text::packageKind};
                        built.atlasId           = "noheap-reading";
                        built.locale            = "en-US";
                        built.sidecarPath       = "runs.bin";
                        built.sidecarByteLength = records.size();
                        built.sidecarSha256     = mdux::evidence::sha256(records);
                        built.runs.push_back(
                            mdux::text::TextRun{.id = "STR-UNUSED", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                        return built;
                    }();

                    const auto canonical = text.write();
                    if (!canonical.has_value()) {
                        checks.expect(false, "the fixture package serializes");
                        checks.raise();
                        return;
                    }
                    const std::array approvals{
                        ms::TextPackageApproval{.locale        = text.locale,
                                                .packageId     = text.header.id,
                                                .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                    };

                    constexpr ms::NumericDisplaySpec                 pressure{.requirement = "REQ-1",
                                                                              .templateId  = "TPL-X",
                                                                              .source      = "SRC",
                                                                              .colorToken  = "Theme.Colors.ScoreDigits",
                                                                              .fontIndex   = 1,
                                                                              .pattern     = "##.#"};
                    constexpr ms::ClockSpec                          wall{.format = ms::ClockFormat::TimeSeconds};
                    static constexpr std::array<ms::CompiledNode, 2> readingNodes{
                        ms::CompiledNode{.id = "pressure",  .bounds = {0, 0, 200, 20}, .payload = pressure},
                        ms::CompiledNode{   .id = "clock", .bounds = {0, 20, 200, 20},     .payload = wall}
                    };
                    ms::ScreenPackage readingScreen{
                        .id                   = "noheap-reading",
                        .schemaVersion        = mdux::evidence::kSchemaVersion,
                        .surfaceWidth         = 200,
                        .surfaceHeight        = 60,
                        .approvedTextPackages = approvals,
                        .nodes                = readingNodes,
                        .budget               = budget,
                        .fontSheet            = {.pageWidth = 64, .pageHeight = 64, .fonts = sheetFonts}
                    };

                    static const std::array<const mdux::font::FontPackage*, 1> roleFonts{&large};
                    const auto                                                 textBound =
                        ms::TextBinding::create(readingScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records, roleFonts);
                    if (!textBound.has_value()) {
                        checks.expect(false, "the fixture text binding is valid");
                        checks.raise();
                        return;
                    }
                    const ms::TextBinding textBinding = *textBound;

                    // The value and the time a producer moves between frames. Static so the binding
                    // can point at them, exactly as a device's would.
                    static ms::CivilTime                  now{.year = 2026, .month = 9, .day = 5, .hour = 8, .minute = 0, .second = 0};
                    static std::array<ms::ReadingSlot, 1> slots{
                        ms::ReadingSlot{.nodeId = "pressure", .rendering = "##.#", .value = 0}
                    };

                    const auto made = ms::ReadingBinding::create(readingScreen, slots, &now, "Theme.Colors.Neutral");
                    if (!made.has_value()) {
                        checks.expect(false, "the fixture reading binding is valid");
                        checks.raise();
                        return;
                    }
                    const ms::ReadingBinding readingBinding = *made;

                    static std::array<mdux::draw::UiVertex, 512>   vertices{};
                    static std::array<mdux::draw::Index, 768>      indices{};
                    static std::array<mdux::draw::DrawCommand, 16> commands{};

                    auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                    if (!created.has_value()) {
                        checks.expect(false, "the storage satisfies the budget");
                        checks.raise();
                        return;
                    }
                    mdux::draw::DrawList list = std::move(*created);

                    // Nothing inside the measured loop may format a message: `std::format`
                    // allocates, and a per-frame assertion carrying one would report the test's own
                    // allocation as the runtime's.
                    std::uint32_t lastReadings = 0;
                    bool          allRecorded  = true;

                    const std::size_t before = allocations();
                    for (int frame = 0; frame < 8; ++frame) {
                        // The producer, between frames. A reading that changes its digit count is
                        // the case a cached formatting buffer would allocate for.
                        slots[0].value = static_cast<std::int64_t>(frame) * 13;
                        now.second     = static_cast<std::uint8_t>(frame * 7);

                        list.reset();
                        const auto recorded = ms::render(readingScreen, list, mdux::spec::localeOf(readingScreen, textBinding), {}, {}, readingBinding);
                        if (!recorded.has_value()) {
                            allRecorded = false;
                            continue;
                        }
                        lastReadings = recorded->readings;
                    }
                    const std::size_t after = allocations();

                    checks.expect(allRecorded, "each frame is recorded");
                    checks.expect(lastReadings == 2, std::format("the reading and the clock were both drawn, got {}", lastReadings));
                    checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                    checks.raise();
                })
            .Execute();
    }};

const mdux::spec::Register drawingAStateAllocatesNothing{
    "Drawing a bound status indicator allocates nothing, whichever state it is in",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render-status")
            .Given("a screen whose StatusIndicator is bound to a state that changes between frames", [] {})
            .When("frames are recorded as the state moves through the closed list", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;

                      // The path #259 adds. Its obvious wrong implementation caches the state's run
                      // somewhere that grows - a map from node to `std::vector<std::byte>`, a
                      // `std::string` for the key - and a state change is what would make it allocate.
                      // What actually happens is a lookup in the bound package and a walk over the
                      // sidecar the binding already holds.
                      static const mdux::font::FontPackage font = [] {
                          mdux::font::FontPackage built;
                          built.id                     = "noheap-status";
                          built.unitsPerEm             = 1000;
                          built.pixelSize              = 10;
                          built.locales                = {"en-US"};
                          built.atlas.path             = "atlas.bin";
                          built.atlas.width            = 16;
                          built.atlas.height           = 16;
                          built.atlas.byteLength       = 16 * 16;
                          built.atlas.sha256           = std::string(64, 'a');
                          built.atlas.occupancyPercent = 25;
                          built.glyphs.push_back(mdux::font::GlyphRecord{.codePoint       = U'A',
                                                                         .glyphIndex      = 1,
                                                                         .advanceWidth    = 1000,
                                                                         .leftSideBearing = 0,
                                                                         .x               = 0,
                                                                         .y               = 0,
                                                                         .width           = 4,
                                                                         .height          = 6,
                                                                         .bitmapOriginX   = 0,
                                                                         .bitmapOriginY   = 6});
                          built.restrictedCharset = {
                              {.first = U'A', .last = U'A'}
                          };
                          return built;
                      }();

                      // Two runs of one v1 record each, little-endian: glyph 0 - the font's only one -
                      // at the run's own origin, then the same glyph four pixels along, so the two
                      // states differ in what is drawn rather than only in which key was looked up.
                      static const std::array<std::byte, 12> records{std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{4},
                                                                     std::byte{0},
                                                                     std::byte{0},
                                                                     std::byte{0}};

                      static const mdux::text::TextPackage text = [] {
                          mdux::text::TextPackage built;
                          built.header.id         = "noheap-status-text";
                          built.header.kind       = std::string{mdux::text::packageKind};
                          built.atlasId           = "noheap-status";
                          built.locale            = "en-US";
                          built.sidecarPath       = "runs.bin";
                          built.sidecarByteLength = records.size();
                          built.sidecarSha256     = mdux::evidence::sha256(records);
                          const auto slice        = [](std::size_t offset, std::size_t length) {
                              return std::span<const std::byte>{records}.subspan(offset, length);
                          };
                          built.runs.push_back(
                              mdux::text::TextRun{.id = "STR-OK", .byteOffset = 0, .byteLength = 6, .sha256 = mdux::evidence::sha256(slice(0, 6))});
                          built.runs.push_back(
                              mdux::text::TextRun{.id = "STR-ALARM", .byteOffset = 6, .byteLength = 6, .sha256 = mdux::evidence::sha256(slice(6, 6))});
                          return built;
                      }();

                      const auto canonical = text.write();
                      if (!canonical.has_value()) {
                          checks.expect(false, "the fixture package serializes");
                          checks.raise();
                          return;
                      }
                      const std::array approvals{
                          ms::TextPackageApproval{.locale        = text.locale,
                                                  .packageId     = text.header.id,
                                                  .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                      };

                      static constexpr std::array              stateKeys{std::string_view{"STR-OK"}, std::string_view{"STR-ALARM"}};
                      static constexpr std::array              stateTints{std::string_view{"Theme.Colors.Nominal"}, std::string_view{"Theme.Colors.Fault"}};
                      static constexpr ms::StatusIndicatorSpec indicator{.requirement = "REQ-1",
                                                                         .source      = "STATE",
                                                                         .stateKeys   = stateKeys,
                                                                         .colorTokens = stateTints};
                      static constexpr std::array<ms::CompiledNode, 1> statusNodes{
                          ms::CompiledNode{.id = "state", .bounds = {0, 0, 200, 20}, .payload = indicator}
                      };
                      ms::ScreenPackage statusScreen{.id                   = "noheap-status",
                                                     .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                     .surfaceWidth         = 200,
                                                     .surfaceHeight        = 60,
                                                     .approvedTextPackages = approvals,
                                                     .nodes                = statusNodes,
                                                     .budget               = budget};

                      const auto textBound =
                          ms::TextBinding::create(statusScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                      if (!textBound.has_value()) {
                          checks.expect(false, "the fixture text binding is valid");
                          checks.raise();
                          return;
                      }
                      const ms::TextBinding textBinding = *textBound;

                      // The state a producer moves between frames. Static so the binding can point at
                      // it, exactly as a device's would.
                      static std::array<ms::StatusSlot, 1> slots{
                          ms::StatusSlot{.nodeId = "state", .state = 0}
                      };

                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};

                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      std::uint32_t lastStates  = 0;
                      bool          allRecorded = true;

                      const std::size_t before = allocations();
                      for (int frame = 0; frame < 8; ++frame) {
                          slots[0].state = static_cast<std::uint32_t>(frame % 2);

                          // Rebuilt every frame, as a caller carrying a state by value must: the join
                          // is what would allocate if it held anything but spans.
                          const auto bound = ms::StatusBinding::create(statusScreen, slots);
                          if (!bound.has_value()) {
                              allRecorded = false;
                              continue;
                          }

                          list.reset();
                          const auto recorded = ms::render(statusScreen, list, mdux::spec::localeOf(statusScreen, textBinding), {}, {}, {}, *bound);
                          if (!recorded.has_value()) {
                              allRecorded = false;
                              continue;
                          }
                          lastStates = recorded->states;
                      }
                      const std::size_t after = allocations();

                      checks.expect(allRecorded, "each frame is recorded");
                      checks.expect(lastStates == 1, std::format("the indicator's state was drawn, got {}", lastStates));
                      checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register drawingAFieldAllocatesNothing{
    "Drawing a bound text field allocates nothing, whatever is typed into it",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-render-field")
            .Given("a screen whose TextInput is bound to a value that changes between frames", [] {})
            .When("frames are recorded as characters are added and removed", [] {})
            .Then(
                "the allocation counter does not move",
                [] {
                    mdux::spec::Checks checks;

                    // The path #260 adds. Its obvious wrong implementation keeps a `std::u32string`
                    // per node, or decodes UTF-8 into a growing buffer - and a value that changes
                    // length between frames is exactly what would make either allocate. What
                    // actually happens is a walk over the caller's span into the caller's list.
                    static const mdux::font::FontPackage font = [] {
                        mdux::font::FontPackage built;
                        built.id                     = "noheap-field";
                        built.unitsPerEm             = 1000;
                        built.pixelSize              = 10;
                        built.locales                = {"en-US"};
                        built.atlas.path             = "atlas.bin";
                        built.atlas.width            = 64;
                        built.atlas.height           = 64;
                        built.atlas.byteLength       = 64 * 64;
                        built.atlas.sha256           = std::string(64, 'a');
                        built.atlas.occupancyPercent = 25;
                        for (char32_t point = U'0'; point <= U'9'; ++point) {
                            const auto slot = static_cast<std::uint32_t>(built.glyphs.size());
                            built.glyphs.push_back(mdux::font::GlyphRecord{.codePoint       = point,
                                                                           .glyphIndex      = static_cast<std::uint16_t>(slot + 1),
                                                                           .advanceWidth    = 1000,
                                                                           .leftSideBearing = 0,
                                                                           .x               = slot * 4,
                                                                           .y               = 0,
                                                                           .width           = 4,
                                                                           .height          = 6,
                                                                           .bitmapOriginX   = 0,
                                                                           .bitmapOriginY   = 6});
                        }
                        built.restrictedCharset = {
                            {.first = U'0', .last = U'9'}
                        };
                        return built;
                    }();

                    static const std::array<std::byte, 6> records{};
                    static const mdux::text::TextPackage  text = [] {
                        mdux::text::TextPackage built;
                        built.header.id         = "noheap-field-text";
                        built.header.kind       = std::string{mdux::text::packageKind};
                        built.atlasId           = "noheap-field";
                        built.locale            = "en-US";
                        built.sidecarPath       = "runs.bin";
                        built.sidecarByteLength = records.size();
                        built.sidecarSha256     = mdux::evidence::sha256(records);
                        built.runs.push_back(
                            mdux::text::TextRun{.id = "STR-UNUSED", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
                        return built;
                    }();

                    const auto canonical = text.write();
                    if (!canonical.has_value()) {
                        checks.expect(false, "the fixture package serializes");
                        checks.raise();
                        return;
                    }
                    const std::array approvals{
                        ms::TextPackageApproval{.locale        = text.locale,
                                                .packageId     = text.header.id,
                                                .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{canonical->data(), canonical->size()}))}
                    };

                    static constexpr ms::TextInputSpec               entry{.source      = "PATIENT_ID",
                                                                           .colorToken  = "Theme.Colors.Title",
                                                                           .maxLength   = 8,
                                                                           .charset     = {},
                                                                           .requirement = {}};
                    static constexpr std::array<ms::CompiledNode, 1> fieldNodes{
                        ms::CompiledNode{.id = "entry", .bounds = {0, 0, 200, 20}, .payload = entry}
                    };
                    ms::ScreenPackage fieldScreen{.id                   = "noheap-field",
                                                  .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                  .surfaceWidth         = 200,
                                                  .surfaceHeight        = 60,
                                                  .approvedTextPackages = approvals,
                                                  .nodes                = fieldNodes,
                                                  .budget               = budget};

                    const auto textBound =
                        ms::TextBinding::create(fieldScreen, font, text, std::as_bytes(std::span{canonical->data(), canonical->size()}), records);
                    if (!textBound.has_value()) {
                        checks.expect(false, "the fixture text binding is valid");
                        checks.raise();
                        return;
                    }
                    const ms::TextBinding textBinding = *textBound;

                    // The value a producer edits between frames. Static so the slot can point at it,
                    // exactly as a device's would.
                    static std::array<char32_t, 8> typed{U'0', U'1', U'2', U'3', U'4', U'5', U'6', U'7'};

                    static std::array<mdux::draw::UiVertex, 512>   vertices{};
                    static std::array<mdux::draw::Index, 768>      indices{};
                    static std::array<mdux::draw::DrawCommand, 16> commands{};

                    auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                    if (!created.has_value()) {
                        checks.expect(false, "the storage satisfies the budget");
                        checks.raise();
                        return;
                    }
                    mdux::draw::DrawList list = std::move(*created);

                    std::uint32_t lastFields  = 0;
                    bool          allRecorded = true;

                    const std::size_t before = allocations();
                    for (int frame = 0; frame < 8; ++frame) {
                        // A value whose *length* changes, which is what a cached buffer would grow
                        // for, with the caret following the end of it.
                        const auto                             length = static_cast<std::size_t>(frame % 8) + 1;
                        const std::array<ms::TextInputSlot, 1> slots{
                            ms::TextInputSlot{.nodeId = "entry", .text = std::span{typed}.first(length), .caret = length}
                        };

                        const auto bound = ms::TextInputBinding::create(fieldScreen, slots);
                        if (!bound.has_value()) {
                            allRecorded = false;
                            continue;
                        }

                        list.reset();
                        const auto recorded = ms::render(fieldScreen, list, mdux::spec::localeOf(fieldScreen, textBinding), {}, {}, {}, {}, *bound);
                        if (!recorded.has_value()) {
                            allRecorded = false;
                            continue;
                        }
                        lastFields = recorded->fields;
                    }
                    const std::size_t after = allocations();

                    checks.expect(allRecorded, "each frame is recorded");
                    checks.expect(lastFields == 1, std::format("the field was drawn, got {}", lastFields));
                    checks.expect(after == before, std::format("no allocation across eight frames, counter went {} to {}", before, after));
                    checks.raise();
                })
            .Execute();
    }};

const mdux::spec::Register drawingAndPressingAButtonAllocatesNothing{
    "Drawing a button and resolving a press over it allocate nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-button")
            .Given("a screen carrying a Button and a CriticalButton", [] {})
            .When("frames are recorded and every pixel of the surface is offered as a press", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;

                      // Two paths, one scenario, because they share a screen and neither needs a
                      // locale: the face #261 draws with nothing bound, and `resolvePress()`, whose
                      // obvious wrong implementation builds a `std::vector` of candidates or returns a
                      // `std::string` node id.
                      //
                      // The *bound* half - a button's word over its face - is `recordCaptionedField()`,
                      // which `medui-screen-noheap-render-status` already measures: #261 made the two
                      // components share that function rather than copy it, so one measurement covers
                      // both. A second copy of the text fixture here would prove the same thing twice.
                      static constexpr ms::CriticalButtonSpec halt{.requirement = "REQ-NH-001",
                                                                   .labelKey    = "STR-HALT",
                                                                   .colorToken  = "Theme.Colors.Fault",
                                                                   .onPress     = ms::SystemEvent::TriggerHalt};
                      static constexpr ms::ButtonSpec         freeze{.labelKey    = "STR-FREEZE",
                                                                     .colorToken  = "Theme.Colors.PrimaryAction",
                                                                     .source      = "FREEZE",
                                                                     .requirement = {}};

                      static constexpr std::array<ms::CompiledNode, 2> buttonNodes{
                          ms::CompiledNode{  .id = "halt",  .bounds = {0, 0, 200, 40},   .payload = halt},
                          ms::CompiledNode{.id = "freeze", .bounds = {0, 40, 200, 20}, .payload = freeze}
                      };
                      static constexpr ms::ScreenPackage buttonScreen{.id                   = "noheap-button",
                                                                      .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                                      .surfaceWidth         = 200,
                                                                      .surfaceHeight        = 60,
                                                                      .approvedTextPackages = defaultApprovals,
                                                                      .nodes                = buttonNodes,
                                                                      .budget               = budget};
                      static_assert(buttonScreen.validate().has_value(), "the no-heap button screen must be one a device could hold");

                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};

                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      std::uint32_t lastRects   = 0;
                      std::size_t   resolved    = 0;
                      bool          allRecorded = true;

                      const std::size_t before = allocations();
                      for (int frame = 0; frame < 8; ++frame) {
                          list.reset();
                          const auto recorded = ms::render(buttonScreen, list);
                          if (!recorded.has_value()) {
                              allRecorded = false;
                              continue;
                          }
                          lastRects = recorded->rects;
                      }
                      // Every pixel, so the walk is exercised on hits and misses alike rather than on
                      // one coordinate that might take a short path.
                      for (std::int32_t y = -1; y <= buttonScreen.surfaceHeight; ++y) {
                          for (std::int32_t x = -1; x <= buttonScreen.surfaceWidth; ++x) {
                              const auto press = ms::resolvePress(buttonScreen, x, y, ms::LockBinding::unbound(buttonScreen));
                              if (press.has_value() && press->has_value()) {
                                  ++resolved;
                              }
                          }
                      }
                      const std::size_t after = allocations();

                      checks.expect(allRecorded, "each frame is recorded");
                      checks.expect(lastRects == 4, std::format("both faces and their borders are drawn (#524), got {}", lastRects));
                      checks.expect(resolved == 200 * 60, std::format("every pixel of the two controls resolves to one, got {}", resolved));
                      checks.expect(after == before, std::format("no allocation across eight frames and every press, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register switchingThemesAllocatesNothing{
    "Selecting a theme and drawing in it allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-screen-noheap-theme")
            .Given("a screen approving three themes and the packages for them, built before the measurement", [] {})
            .When("every theme is selected in turn and a frame is drawn in each, repeatedly", [] {})
            .Then("the allocation counter does not move, and an index outside the set is refused without allocating either",
                  [] {
                      mdux::spec::Checks checks;

                      // Parsing and baking allocate and are start-up work. What a device does while it
                      // runs - choose a night mode, draw a frame - must not, including the refusal of an
                      // index it does not have.
                      std::array<mdux::theme::ThemePackage, 3> themes;
                      const std::array<std::string_view, 3>    ids{"day", "night", "contrast"};
                      std::array<ms::ThemeApproval, 3>         approvals{};
                      for (std::size_t index = 0; index < themes.size(); ++index) {
                          themes[index].header.id = std::string{ids[index]};
                          for (const ms::ThemeColor& entry : ms::themeColors) {
                              auto bytes = mdux::theme::toRgba8(entry.value);
                              bytes[0]   = static_cast<std::uint8_t>(bytes[0] + index * 40);
                              themes[index].colors.push_back(mdux::theme::ThemeColorEntry{.token = std::string{entry.token}, .rgba8 = bytes});
                          }
                          const auto digest = themes[index].canonicalSha256();
                          if (!digest.has_value()) {
                              checks.expect(false, "each theme package has a digest");
                              checks.raise();
                              return;
                          }
                          approvals[index] = ms::ThemeApproval{.id = ids[index], .packageSha256 = *digest};
                      }
                      const ms::ScreenPackage themed{.id                   = "noheap-themed",
                                                     .schemaVersion        = mdux::evidence::kSchemaVersion,
                                                     .surfaceWidth         = 400,
                                                     .surfaceHeight        = 300,
                                                     .approvedTextPackages = defaultApprovals,
                                                     .nodes                = nodes,
                                                     .budget               = budget,
                                                     .approvedThemes       = approvals,
                                                     .approvedIconPackages = iconApprovals};
                      if (!themed.validate().has_value()) {
                          checks.expect(false, "the themed screen validates");
                          checks.raise();
                          return;
                      }

                      static std::array<mdux::draw::UiVertex, 512>   vertices{};
                      static std::array<mdux::draw::Index, 768>      indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};
                      auto                                           created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                      if (!created.has_value()) {
                          checks.expect(false, "the storage satisfies the budget");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      const std::size_t before   = allocations();
                      std::size_t       selected = 0;
                      std::size_t       refused  = 0;
                      for (int round = 0; round < 4; ++round) {
                          for (std::uint32_t index = 0; index < 4; ++index) {
                              const auto binding = ms::ThemeBinding::create(themed, themes, index);
                              if (!binding.has_value()) {
                                  refused += binding.error() == ms::ScreenError::UnknownTheme ? 1U : 0U;
                                  continue;
                              }
                              list.reset();
                              if (ms::render(themed, list, {}, {}, {}, {}, {}, {}, {}, *binding).has_value()) {
                                  ++selected;
                              }
                          }
                      }
                      const std::size_t after = allocations();

                      checks.expect(selected == 12, std::format("three themes drawn four times each, got {}", selected));
                      checks.expect(refused == 4, std::format("the fourth index refused every round, got {}", refused));
                      checks.expect(after == before, std::format("no allocation across selection and drawing, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register statesAllocateNothing{"Drawing a node in each data quality allocates nothing, and a refused state allocates nothing", "noheap", [] {
                                                     return speclab::Test("medui-noheap-states")
                                                         .Given("a screen with a Clock and a binding that changes its data quality every frame", [] {})
                                                         .When("the frame is drawn repeatedly in every quality, and an out-of-set value is offered", [] {})
                                                         .Then("the allocation counter does not move",
                                                               [] {
                                                                   mdux::spec::Checks                             checks;
                                                                   const ms::ScreenPackage                        screen{.id = "noheap-states",
                                                                                                                         .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                                                                         .surfaceWidth  = 400,
                                                                                                                         .surfaceHeight = 300,
                                                                                                                         .approvedTextPackages = defaultApprovals,
                                                                                                                         .nodes  = nodes,
                                                                                                                         .budget = budget};
                                                                   static std::array<mdux::draw::UiVertex, 512>   vertices{};
                                                                   static std::array<mdux::draw::Index, 768>      indices{};
                                                                   static std::array<mdux::draw::DrawCommand, 16> commands{};
                                                                   auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
                                                                   if (!created.has_value()) {
                                                                       checks.expect(false, "the storage satisfies the budget");
                                                                       checks.raise();
                                                                       return;
                                                                   }
                                                                   mdux::draw::DrawList list = std::move(*created);

                                                                   std::array<ms::StateSlot, 1> slots{ms::StateSlot{.nodeId = "clock"}};
                                                                   const std::size_t            before  = allocations();
                                                                   std::size_t                  drawn   = 0;
                                                                   std::size_t                  refused = 0;
                                                                   std::size_t                  unstated = 0;
                                                                   ms::ScreenPackage            strict   = screen;
                                                                   strict.requiresStatedQuality          = true;
                                                                   for (int round = 0; round < 4; ++round) {
                                                                       for (std::uint8_t quality = 0; quality < 6; ++quality) {
                                                                           slots[0].quality   = quality;
                                                                           const auto binding = ms::StateBinding::create(screen, slots);
                                                                           if (!binding.has_value()) {
                                                                               refused += binding.error() == ms::ScreenError::UnknownDataQuality ? 1U : 0U;
                                                                               continue;
                                                                           }
                                                                           list.reset();
                                                                           if (ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, {}, *binding).has_value()) {
                                                                               ++drawn;
                                                                           }
                                                                       }
                                                                       // ADR-063: a screen that takes no unstated quality, offered none.
                                                                       list.reset();
                                                                       const auto bare = ms::render(strict, list, {});
                                                                       unstated += !bare.has_value() && bare.error() == ms::ScreenError::UnstatedDataQuality ? 1U : 0U;
                                                                   }
                                                                   const std::size_t after = allocations();

                                                                   checks.expect(drawn == 16,
                                                                                 std::format("four qualities drawn four times each, got {}", drawn));
                                                                   checks.expect(refused == 8,
                                                                                 std::format("two out-of-set values refused four times, got {}", refused));
                                                                   checks.expect(unstated == 4, std::format("an unstated quality refused each round, got {}", unstated));
                                                                   checks.expect(after == before,
                                                                                 std::format("no allocation, counter went {} to {}", before, after));
                                                                   checks.raise();
                                                               })
                                                         .Execute();
                                                 }};


const mdux::spec::Register snapshotAllocatesNothing{
    "Joining a frame snapshot and drawing from it allocates nothing, and a refused snapshot allocates nothing",
    "noheap",
    [] {
        return speclab::Test("medui-noheap-snapshot")
            .Given("a screen that requires a snapshot of a trace, and a new stamp every frame", [] {})
            .When("each frame is taken through the boundary, joined and drawn, and a frame of mixed stamps is offered", [] {})
            .Then("the allocation counter does not move",
                  [] {
                      mdux::spec::Checks checks;
                      static constexpr ms::SignalTraceSpec trace{.streamSource = "ECG_LEAD_II", .colorToken = "Theme.Colors.Nominal"};
                      static constexpr std::array          snapshotNodes{ms::CompiledNode{.id = "trace", .bounds = {0, 0, 200, 60}, .payload = trace}};
                      static constexpr std::array          required{ms::RequiredSlot{.nodeId = "trace", .kind = ms::SlotKind::Signal}};
                      static constexpr mdux::draw::DrawBudget traceBudget{.maxVertices = 2048, .maxIndices = 3072, .maxCommands = 16};
                      static constexpr ms::ScreenPackage   strict{.id            = "noheap-snapshot",
                                                                  .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                  .surfaceWidth  = 200,
                                                                  .surfaceHeight = 60,
                                                                  .nodes         = snapshotNodes,
                                                                  .budget        = traceBudget,
                                                                  .requiredSlots = required};
                      static std::array<mdux::draw::UiVertex, 2048>  vertices{};
                      static std::array<mdux::draw::Index, 3072>     indices{};
                      static std::array<mdux::draw::DrawCommand, 16> commands{};
                      auto created = mdux::draw::DrawList::create(vertices, indices, commands, traceBudget);
                      const auto id = ms::SnapshotId::create("s");
                      static constexpr std::array<float, 4> samples{0.1F, 0.6F, 0.3F, 0.9F};
                      static constexpr ms::SampleRing        ring{.storage = samples, .oldest = 0, .count = samples.size()};
                      static constexpr std::array            slots{ms::SignalSlot{.streamSource = "ECG_LEAD_II", .ring = &ring, .style = {}}};
                      const auto                             bound = ms::SignalBinding::create(strict, slots);
                      if (!created.has_value() || !id.has_value() || !bound.has_value()) {
                          checks.expect(false, "the storage, the id and the binding are made");
                          checks.raise();
                          return;
                      }
                      mdux::draw::DrawList list = std::move(*created);

                      const std::size_t before  = allocations();
                      std::size_t       drawn   = 0;
                      std::size_t       refused = 0;
                      ms::FrameBoundary boundary;
                      for (std::uint64_t frame = 1; frame <= 16; ++frame) {
                          const ms::SnapshotStamp stamp{.id = *id, .frame = frame};
                          const ms::SnapshotStamp stale{.id = *id, .frame = frame + 1};
                          const ms::SignalBinding signals = bound->stampedWith(stamp);
                          const ms::SignalBinding mixed   = bound->stampedWith(stale);
                          refused += ms::FrameSnapshot::join(strict, &stamp, {.signals = &mixed}, boundary.lastFrame()).has_value() ? 0U : 1U;
                          const auto joined = ms::FrameSnapshot::join(strict, &stamp, {.signals = &signals}, boundary.lastFrame());
                          if (!joined.has_value() || !boundary.consume().has_value() || !boundary.update().has_value() || !boundary.bind(stamp).has_value()) {
                              continue;
                          }
                          list.reset();
                          const bool none  = ms::render(strict, list, {}, {}, signals).has_value();
                          const bool whole = boundary.render().has_value()
                                             && ms::render(strict, list, {}, {}, signals, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                                           {}, {}, {}, {}, {}, {}, {}, *joined)
                                                    .has_value();
                          const auto captured = boundary.capture();
                          drawn += (!none && whole && captured.has_value() && *captured == stamp) ? 1U : 0U;
                      }
                      const std::size_t after = allocations();

                      checks.expect(drawn == 16, std::format("every frame is joined, drawn and captured, and none is drawn without its snapshot, got {}", drawn));
                      checks.expect(refused == 16, std::format("every mixed frame is refused, got {}", refused));
                      checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register infusionControllerAllocatesNothing{
    "Drawing every screen of the illustrative infusion controller in every locale, with its bindings, allocates nothing (#562)", "noheap", [] {
        return speclab::Test("screen-infusion-controller-no-allocation")
            .Given("the nine committed infusion screens, their committed packages and fictional bindings", [] {})
            .When("each is drawn in each approved locale and theme", [] {})
            .Then("frames are drawn and the allocation counter does not move", [] {
                mdux::spec::Checks checks;
                const auto         read = [](std::string_view relative) {
                    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
                    speclab::core::Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
                    std::ostringstream buffer;
                    buffer << in.rdbuf();
                    return buffer.str();
                };
                const auto font = mdux::font::FontPackage::parse(read("generated/font/dejavu-infusion/package.json"));
                speclab::core::Assertions::require(font.has_value(), "the committed face parses");
                std::vector<mdux::theme::ThemePackage> themes;
                for (const std::string_view id : {"light", "dark", "high-contrast"}) {
                    const std::string json   = read(std::format("generated/theme/{}/package.json", id));
                    auto              parsed = mdux::theme::ThemePackage::parse(json);
                    speclab::core::Assertions::require(parsed.has_value(), "a committed theme parses");
                    themes.push_back(std::move(*parsed));
                }
                const std::array<const ms::ScreenPackage*, 9> screens{&mdux::medui::generated::screen_infusion_frame::screen,
                                                                      &mdux::medui::generated::screen_infusion_home::screen,
                                                                      &mdux::medui::generated::screen_infusion_drug::screen,
                                                                      &mdux::medui::generated::screen_infusion_drug_dialog::screen,
                                                                      &mdux::medui::generated::screen_infusion_rate::screen,
                                                                      &mdux::medui::generated::screen_infusion_bolus::screen,
                                                                      &mdux::medui::generated::screen_infusion_limits::screen,
                                                                      &mdux::medui::generated::screen_infusion_alarms::screen,
                                                                      &mdux::medui::generated::screen_infusion_device::screen};
                constexpr std::array<std::string_view, 4> textIds{"infusion-en-us", "infusion-fr-fr", "infusion-ru-ru", "infusion-vi-vn"};

                // Everything that reads a file or builds a set happens here, before the window: one locale set per
                // screen and locale, joined through the committed siblings.
                std::vector<std::string> keep;
                std::vector<ms::LocaleBinding> sets;
                for (const ms::ScreenPackage* screen : screens) {
                    for (const std::string_view id : textIds) {
                        const std::string canonical = read(std::format("generated/text/{}/package.json", id));
                        const std::string sidecar   = read(std::format("generated/text/{}/runs.bin", id));
                        keep.push_back(canonical);
                        keep.push_back(sidecar);
                        static std::deque<mdux::text::TextPackage> parsedPackages;
                        auto                                       text = mdux::text::TextPackage::parse(keep[keep.size() - 2]);
                        speclab::core::Assertions::require(text.has_value(), "a committed text package parses");
                        parsedPackages.push_back(std::move(*text));
                        const auto bound = ms::TextBinding::create(*screen,
                                                                   *font,
                                                                   parsedPackages.back(),
                                                                   std::as_bytes(std::span{keep[keep.size() - 2].data(), keep[keep.size() - 2].size()}),
                                                                   std::as_bytes(std::span{keep.back().data(), keep.back().size()}));
                        speclab::core::Assertions::require(bound.has_value(), "the screen binds its text");
                        sets.push_back(mdux::spec::localeOf(*screen, *bound));
                    }
                }
                static std::array<mdux::draw::UiVertex, 24576>  vertices{};
                static std::array<mdux::draw::Index, 36864>     indices{};
                static std::array<mdux::draw::DrawCommand, 1024> commands{};

                static constexpr std::u32string_view name   = U"DOE TEST, Jane";
                static constexpr std::u32string_view number = U"TEST-00000";
                static constexpr std::array<ms::AlarmEntry, 2> entries{
                    {{.priority = ms::AlarmPriority::High, .message = 0, .acknowledged = false},
                     {.priority = ms::AlarmPriority::Low, .message = 3, .acknowledged = true}}
                };
                const std::array<ms::PatientSlot, 1> patientSlots{
                    {{.nodeId = "identity", .name = name, .identifier = number, .dateOfBirth = ms::CivilDate{.year = 2000, .month = 1, .day = 1}, .confirmed = true}}};
                const std::array<ms::AlarmSlot, 1>     bannerSlots{{{.nodeId = "banner", .entries = std::span{entries}.first(1)}}};
                const std::array<ms::AlarmSlot, 1>     listSlots{{{.nodeId = "active", .entries = entries}}};
                const std::array<ms::StatusSlot, 2>    frameStatus{{{.nodeId = "battery", .state = 0}, {.nodeId = "mains", .state = 1}}};
                const std::array<ms::StatusSlot, 2>    homeStatus{{{.nodeId = "run-state", .state = 1}, {.nodeId = "drug-in-force", .state = 2}}};
                const std::array<ms::StatusSlot, 5>    deviceStatus{{{.nodeId = "device-battery", .state = 2},
                                                                  {.nodeId = "device-mains", .state = 0},
                                                                  {.nodeId = "device-link", .state = 1},
                                                                  {.nodeId = "device-line", .state = 2},
                                                                  {.nodeId = "device-storage", .state = 0}}};
                const std::array<ms::ParameterSlot, 3> tiles{{{.nodeId = "tile-rate", .rendering = "###.# mL/h", .value = 125, .low = 10, .high = 250},
                                                              {.nodeId = "tile-infused", .rendering = "###.# mL", .value = 453, .low = 0, .high = 5000},
                                                              {.nodeId = "tile-pressure", .rendering = "### mmHg", .value = 120, .low = 40, .high = 300, .alarm = ms::AlarmPriority::Medium}}};
                const std::array<ms::DurationSlot, 1>  remaining{{{.nodeId = "remaining", .meaning = ms::DurationMeaning::Remaining, .run = ms::DurationRun::Running, .milliseconds = 5'400'000}}};
                const std::array<ms::SelectionSlot, 1> drugs{{{.nodeId = "drug-list", .selected = 1U}}};
                const std::array<ms::QuantitySlot, 2>  quantities{{{.nodeId = "rate", .value = 125}, {.nodeId = "volume", .value = 250}}};
                const std::array<ms::QuantitySlot, 1>  dose{{{.nodeId = "dose", .value = 100}}};
                const std::array<ms::LimitSlot, 2>     limits{{{.nodeId = "pressure-limits", .low = 80, .high = 300}, {.nodeId = "rate-limits", .low = 10, .high = 250}}};
                const std::array<ms::LockSlot, 1>      locked{{{.nodeId = "guard", .locked = true}}};

                // The device page requires a snapshot (#437, ADR-094): its states are stamped and joined inside the window,
                // so the join is counted with the frame it lets through.
                const auto snapshotId = ms::SnapshotId::create("no-heap");
                speclab::core::Assertions::require(snapshotId.has_value(), "the snapshot id is a token");
                const ms::SnapshotStamp stamp{.id = *snapshotId, .frame = 1};

                std::size_t              drawn    = 0;
                std::size_t              expected = 0;
                std::vector<std::string> refusals;
                const std::size_t        before   = allocations();
                for (std::size_t theme = 0; theme < themes.size(); ++theme) {
                    for (std::size_t locale = 0; locale < textIds.size(); ++locale) {
                        for (std::size_t index = 0; index < screens.size(); ++index) {
                            const ms::ScreenPackage& screen = *screens[index];
                            const auto               made   = ms::ThemeBinding::create(screen, themes, static_cast<std::uint32_t>(theme));
                            auto                     list   = mdux::draw::DrawList::create(vertices, indices, commands, screen.budget);
                            if (!made.has_value() || !list.has_value()) {
                                continue;
                            }
                            ms::StatusBinding    status;
                            ms::AlarmBinding     alarms;
                            ms::ParameterBinding parameters;
                            ms::PatientBinding   patients;
                            ms::DurationBinding  durations;
                            ms::SelectionBinding selections;
                            ms::QuantityBinding  quantity;
                            ms::LimitBinding     limit;
                            ms::LockBinding      locks;
                            bool                 joined = true;
                            const auto           take   = [&joined](auto result, auto& into) {
                                joined = joined && result.has_value();
                                if (result.has_value()) {
                                    into = *result;
                                }
                            };
                            if (index == 0) {
                                take(ms::StatusBinding::create(screen, frameStatus), status);
                                take(ms::AlarmBinding::create(screen, bannerSlots), alarms);
                                take(ms::PatientBinding::create(screen, patientSlots), patients);
                                take(ms::LockBinding::create(screen, locked), locks);
                            } else if (index == 1) {
                                take(ms::StatusBinding::create(screen, homeStatus), status);
                                take(ms::ParameterBinding::create(screen, tiles), parameters);
                                take(ms::DurationBinding::create(screen, remaining), durations);
                            } else if (index == 2) {
                                take(ms::SelectionBinding::create(screen, drugs), selections);
                            } else if (index == 4) {
                                take(ms::QuantityBinding::create(screen, quantities), quantity);
                            } else if (index == 5) {
                                take(ms::QuantityBinding::create(screen, dose), quantity);
                            } else if (index == 6) {
                                take(ms::LimitBinding::create(screen, limits), limit);
                            } else if (index == 7) {
                                take(ms::AlarmBinding::create(screen, listSlots), alarms);
                            } else if (index == 8) {
                                take(ms::StatusBinding::create(screen, deviceStatus), status);
                            }
                            ms::FrameSnapshot snapshot;
                            if (!screen.requiredSlots.empty()) {
                                status = status.stampedWith(stamp);
                                take(ms::FrameSnapshot::join(screen, &stamp, {.status = &status}), snapshot);
                            }
                            ++expected;
                            if (!joined) {
                                refusals.push_back(std::format("{} bindings", screen.id));
                                continue;
                            }
                            const auto frame = ms::render(screen, *list, sets[index * textIds.size() + locale], {}, {}, {}, status, {}, {}, *made, {}, {}, {}, selections, {}, {}, {}, {}, {}, {},
                                                          alarms, parameters, {}, {}, {}, quantity, {}, limit, {}, {}, {}, durations, patients, locks, {}, snapshot);
                            drawn += frame.has_value() ? 1 : 0;
                            if (!frame.has_value()) {
                                refusals.push_back(std::format("{} {}", screen.id, ms::describe(frame.error())));
                            }
                        }
                    }
                }
                const std::size_t after = allocations();

                checks.expect(expected == 108, std::format("nine screens in four locales and three themes, got {}", expected));
                checks.expect(drawn == expected, std::format("every frame is drawn, got {} of {} ({})", drawn, expected, refusals.empty() ? std::string{} : refusals.front()));
                checks.expect(after == before, std::format("no allocation, counter went {} to {}", before, after));
                checks.raise();
            })
            .Execute();
    }};
