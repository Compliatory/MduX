// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for `DeviceStatus` (#546) over the committed `gallery-readings` screen: what a state
//       shows, every binding and package that is refused, and that an unreported or stale status shows no state.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-081 Device status as a closed family
// LLM: a status that is unbound or not Valid must record the same state content as no status at all; never relax
//      that to "carries a mark".

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.generated.screen_gallery_readings;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms   = mdux::medui;
namespace draw = mdux::draw;
using speclab::core::Assertions;

[[nodiscard]] std::string read(std::string_view relative) {
    std::ifstream in{std::filesystem::path{MDUX_REPO_ROOT} / relative, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "{} could not be opened", relative);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// The committed font and one locale's text, authenticated against the compiled screen.
struct Words {
    mdux::font::FontPackage font;
    mdux::text::TextPackage text;
    std::string             json;
    std::string             sidecar;

    explicit Words(std::string_view locale) {
        const std::string directory = "generated/text/gallery-" + std::string{locale};
        json                        = read(directory + "/package.json");
        sidecar                     = read(directory + "/runs.bin");
        auto parsedFont             = mdux::font::FontPackage::parse(read("generated/font/dejavu-gallery/package.json"));
        auto parsedText             = mdux::text::TextPackage::parse(json);
        Assertions::require(parsedFont.has_value() && parsedText.has_value(), "the committed packages parse");
        font = std::move(*parsedFont);
        text = std::move(*parsedText);
    }

    [[nodiscard]] ms::TextBinding bind(const ms::ScreenPackage& screen) const {
        const auto bound = ms::TextBinding::create(
            screen, font, text, std::as_bytes(std::span{json.data(), json.size()}), std::as_bytes(std::span{sidecar.data(), sidecar.size()}));
        Assertions::require(bound.has_value(), "the committed text binds");
        return *bound;
    }
};

[[nodiscard]] const ms::ScreenPackage& panel() {
    return mdux::medui::generated::screen_gallery_readings::screen;
}

/// Everything recorded, vertex by vertex, so that a change of colour counts as much as a change of shape.
using Recorded = std::vector<std::tuple<float, float, std::uint32_t>>;

struct Frame {
    std::optional<ms::ScreenError> error;
    Recorded                       vertices;
};

[[nodiscard]] Frame render(const ms::TextBinding& text, const ms::StatusBinding& status, const ms::StateBinding& states = {}) {
    const ms::ScreenPackage&       screen = panel();
    std::vector<draw::UiVertex>    vertices(screen.budget.maxVertices);
    std::vector<draw::Index>       indices(screen.budget.maxIndices);
    std::vector<draw::DrawCommand> commands(screen.budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, screen.budget);
    Assertions::require(list.has_value(), "the draw list is made");
    const auto drawn = ms::render(screen, *list, mdux::spec::localeOf(screen, text), {}, {}, {}, status, {}, {}, {}, states);
    Frame      frame{.error = drawn.has_value() ? std::nullopt : std::optional{drawn.error()}, .vertices = {}};
    for (const draw::UiVertex& vertex : list->vertices()) {
        frame.vertices.emplace_back(vertex.x, vertex.y, std::bit_cast<std::uint32_t>(vertex.color));
    }
    return frame;
}

[[nodiscard]] Recorded drawn(const ms::TextBinding& text, std::span<const ms::StatusSlot> slots, std::string_view node = {},
                             ms::DataQuality quality = ms::DataQuality::Valid) {
    const auto status = ms::StatusBinding::create(panel(), slots);
    Assertions::require(status.has_value(), "the statuses bind");
    std::vector<ms::StateSlot> stated;
    if (!node.empty()) {
        stated.push_back({.nodeId = node, .quality = static_cast<std::uint8_t>(quality)});
    }
    const auto states = ms::StateBinding::create(panel(), stated);
    Assertions::require(states.has_value(), "the quality binds");
    Frame frame = render(text, *status, *states);
    Assertions::require(!frame.error.has_value(), "the statuses draw");
    return std::move(frame.vertices);
}

constexpr std::array<std::string_view, 5> nodes{"device-battery", "device-mains", "device-link", "device-signal", "device-storage"};

[[nodiscard]] const ms::DeviceStatusSpec& specOf(std::string_view id) {
    const ms::CompiledNode* node = panel().find(id);
    Assertions::require(node != nullptr, "{} is on the screen", id);
    const auto* spec = std::get_if<ms::DeviceStatusSpec>(&node->payload);
    Assertions::require(spec != nullptr, "{} is a DeviceStatus", id);
    return *spec;
}

const mdux::spec::Register deviceStatusStates{
    "device-status-every-state-differs",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-every-state-differs")
            .Given("the committed device statuses", [] {})
            .When("each is drawn in each of its states and with none", [] {})
            .Then("no two of those frames are the same, in any locale",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::string_view locale : {"en-us", "fr-fr", "ru-ru", "vi-vn"}) {
                          const Words words{locale};
                          const auto  text = words.bind(panel());
                          const auto  idle = drawn(text, {});
                          for (const std::string_view id : nodes) {
                              std::vector<Recorded> seen{idle};
                              for (std::uint32_t state = 0; state < specOf(id).stateKeys.size(); ++state) {
                                  const std::array slots{ms::StatusSlot{.nodeId = id, .state = state}};
                                  const Recorded   frame = drawn(text, slots);
                                  checks.expect(!std::ranges::contains(seen, frame), std::format("{} state {} in {} is its own", id, state, locale));
                                  seen.push_back(frame);
                              }
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register deviceStatusStale{
    "device-status-stale-shows-no-state",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-stale-shows-no-state")
            .Given("a status the host stopped reporting, or does not vouch for", [] {})
            .When("it is drawn with the last state still bound", [] {})
            .Then("the frame is that of no state at all, with the quality mark",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text = words.bind(panel());
                      for (const std::string_view id : nodes) {
                          for (const auto quality : {ms::DataQuality::Stale, ms::DataQuality::Invalid, ms::DataQuality::OutOfRange}) {
                              const Recorded unbound = drawn(text, {}, id, quality);
                              checks.expect(unbound != drawn(text, {}), std::format("{} is marked", id));
                              for (std::uint32_t state = 0; state < specOf(id).stateKeys.size(); ++state) {
                                  const std::array slots{ms::StatusSlot{.nodeId = id, .state = state}};
                                  checks.expect(drawn(text, slots, id, quality) == unbound, std::format("{} state {} is withheld", id, state));
                              }
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register deviceStatusRefused{
    "device-status-binding-refused",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-binding-refused")
            .Given("hosts binding what the screen's statuses cannot show", [] {})
            .When("each is bound, or rewritten after binding", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refusal = [](std::span<const ms::StatusSlot> slots) {
                          const auto bound = ms::StatusBinding::create(panel(), slots);
                          return bound.has_value() ? std::nullopt : std::optional{bound.error()};
                      };
                      for (const std::string_view id : nodes) {
                          const std::array beyond{ms::StatusSlot{.nodeId = id, .state = static_cast<std::uint32_t>(specOf(id).stateKeys.size())}};
                          const std::array far{ms::StatusSlot{.nodeId = id, .state = std::numeric_limits<std::uint32_t>::max()}};
                          checks.expect(refusal(beyond) == ms::ScreenError::StateOutOfRange, std::format("{} past its list", id));
                          checks.expect(refusal(far) == ms::ScreenError::StateOutOfRange, std::format("{} far past its list", id));
                      }
                      const std::array absent{ms::StatusSlot{.nodeId = "absent", .state = 0}};
                      checks.expect(refusal(absent) == ms::ScreenError::UnknownStatusNode, "an unknown node");

                      const Words      words{"en-us"};
                      const auto       text = words.bind(panel());
                      std::array       slots{ms::StatusSlot{.nodeId = "device-mains", .state = 0}};
                      const auto       bound = ms::StatusBinding::create(panel(), slots);
                      Assertions::require(bound.has_value(), "the status binds");
                      slots[0].state = 2;
                      checks.expect(render(text, *bound).error == ms::ScreenError::StateOutOfRange, "an index written later");
                      slots[0] = {.nodeId = "device-link", .state = 0};
                      checks.expect(render(text, *bound).error.has_value(), "a slot moved to another node");
                      checks.raise();
                  })
            .Execute();
    }};

/// `panel()` with one change to the battery's node, validated.
[[nodiscard]] std::optional<ms::SchemaError> validated(const std::function<void(ms::CompiledNode&, ms::DeviceStatusSpec&)>& change) {
    std::vector<ms::CompiledNode> held{panel().nodes.begin(), panel().nodes.end()};
    for (ms::CompiledNode& node : held) {
        if (node.id == "device-battery") {
            change(node, std::get<ms::DeviceStatusSpec>(node.payload));
        }
    }
    ms::ScreenPackage screen = panel();
    screen.nodes             = held;
    // The right-to-left copy of the nodes would no longer be their reflection, which is refused for its own sake.
    screen.mirroredNodes     = {};
    const auto result        = screen.validate();
    return result.has_value() ? std::nullopt : std::optional{result.error()};
}

const mdux::spec::Register deviceStatusSameDrawing{
    "device-status-one-drawing-cut-two-ways",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-one-drawing-cut-two-ways")
            .Given("symbols whose rectangle lists differ while their pixels do not", [] {})
            .When("a package using two of them is validated", [] {})
            .Then("it is refused, and a drawing that differs by one pixel is not",
                  [] {
                      mdux::spec::Checks checks;
                      const auto&        spec = specOf("device-battery");
                      // An L of two bars; the same L cut the other way, reordered with an overlap, and moved inside a
                      // larger box.
                      static constexpr std::array<ms::IconRect, 2> ell{{{0, 0, 2, 8}, {2, 6, 6, 2}}};
                      static constexpr std::array<ms::IconRect, 2> recut{{{0, 0, 2, 6}, {0, 6, 8, 2}}};
                      static constexpr std::array<ms::IconRect, 3> overlapped{{{2, 6, 6, 2}, {0, 6, 4, 2}, {0, 0, 2, 8}}};
                      static constexpr std::array<ms::IconRect, 2> moved{{{4, 3, 2, 8}, {6, 9, 6, 2}}};
                      static constexpr std::array<ms::IconRect, 3> dotted{{{0, 0, 2, 8}, {2, 6, 6, 2}, {7, 0, 1, 1}}};
                      static constexpr std::array<ms::IconRect, 2> mirrored{{{6, 0, 2, 8}, {0, 6, 6, 2}}};
                      const auto                                   with = [&](std::span<const ms::IconRect> other, std::uint16_t side, bool turned) {
                          std::array<ms::DeviceStatusSymbol, 3> symbols{spec.symbols[0], spec.symbols[1], spec.symbols[2]};
                          symbols[0].rects  = ell;
                          symbols[0].width  = 8;
                          symbols[0].height = 8;
                          symbols[0].directional = false;
                          symbols[2].rects  = other;
                          symbols[2].width  = side;
                          symbols[2].height = side;
                          symbols[2].directional = turned;
                          return validated([&](ms::CompiledNode&, ms::DeviceStatusSpec& s) { s.symbols = symbols; });
                      };
                      constexpr auto alike = ms::SchemaError::IndistinctDeviceStates;
                      checks.expect(with(recut, 8, false) == alike, "cut the other way");
                      checks.expect(with(overlapped, 8, false) == alike, "reordered and overlapped");
                      checks.expect(with(moved, 12, false) == alike, "moved inside a larger box");
                      checks.expect(!with(dotted, 8, false).has_value(), "one more pixel");
                      checks.expect(!with(mirrored, 8, false).has_value(), "a mirror image that is never reflected");
                      checks.expect(with(mirrored, 8, true) == alike, "a mirror image that the right-to-left layout reflects onto it");
                      static constexpr std::array<ms::IconRect, 1> outside{{{0, 0, 65535, 65535}}};
                      checks.expect(with(outside, 8, false) == ms::SchemaError::IconGeometryOutsideNode, "a rectangle outside its box");
                      checks.expect(with(ell, 65, false) == ms::SchemaError::IconTooLarge, "a box past the largest symbol");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register deviceStatusMalformed{
    "device-status-malformed-package",
    "evidence-unit",
    [] {
        return speclab::Test("device-status-malformed-package")
            .Given("packages no compiler would write", [] {})
            .When("they are validated", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto&        spec = specOf("device-battery");
                      checks.expect(!validated([](ms::CompiledNode&, ms::DeviceStatusSpec&) {}).has_value(), "the unchanged screen is valid");
                      checks.expect(validated([&](ms::CompiledNode&, ms::DeviceStatusSpec& s) { s.symbols = spec.symbols.first(2); })
                                        == ms::SchemaError::StateIconCountMismatch,
                                    "a symbol short");
                      static constexpr std::array<std::string_view, 9> many{"a", "b", "c", "d", "e", "f", "g", "h", "i"};
                      checks.expect(validated([](ms::CompiledNode&, ms::DeviceStatusSpec& s) { s.stateKeys = many; }).has_value(), "nine states");
                      static constexpr std::array<std::string_view, 3> twice{"STR-GA-BATTERY-FULL", "STR-GA-BATTERY-LOW", "STR-GA-BATTERY-FULL"};
                      checks.expect(validated([](ms::CompiledNode&, ms::DeviceStatusSpec& s) { s.stateKeys = twice; })
                                        == ms::SchemaError::IndistinctDeviceStates,
                                    "one word for two states");
                      std::array<ms::DeviceStatusSymbol, 3> symbols{spec.symbols[0], spec.symbols[1], spec.symbols[2]};
                      symbols[2].rects  = symbols[0].rects;
                      symbols[2].width  = symbols[0].width;
                      symbols[2].height = symbols[0].height;
                      checks.expect(validated([&](ms::CompiledNode&, ms::DeviceStatusSpec& s) { s.symbols = symbols; })
                                        == ms::SchemaError::IndistinctDeviceStates,
                                    "one drawing for two states");
                      checks.expect(validated([](ms::CompiledNode&, ms::DeviceStatusSpec& s) { s.kind = ms::DeviceStatusKind::Unspecified; }).has_value(),
                                    "no kind");
                      for (const std::int32_t height : {0, 1, 8, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()}) {
                          checks.expect(validated([&](ms::CompiledNode& node, ms::DeviceStatusSpec&) { node.bounds.height = height; }).has_value(),
                                        std::format("a height of {}", height));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
