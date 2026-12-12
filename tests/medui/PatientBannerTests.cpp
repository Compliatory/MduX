// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for `PatientBanner` (#547) over the committed `patient-panel` screen: what each state of an
//       identity shows, every value and package that is refused, and that an identity in doubt shows no value.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-082 Patient identity banner
// LLM: an identity that is refused, unbound or not Valid must put no value on screen and no longer a frame than the
//      one with none; never relax that to "carries a mark".

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.medui.generated.screen_patient_panel;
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
        const std::string directory = "generated/text/patient-panel-" + std::string{locale};
        json                        = read(directory + "/package.json");
        sidecar                     = read(directory + "/runs.bin");
        auto parsedFont             = mdux::font::FontPackage::parse(read("generated/font/dejavu-patient/package.json"));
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
    return mdux::medui::generated::screen_patient_panel::screen;
}

[[nodiscard]] const ms::PatientBannerSpec& banner() {
    const ms::CompiledNode* node = panel().find("identity");
    Assertions::require(node != nullptr, "identity is on the screen");
    const auto* spec = std::get_if<ms::PatientBannerSpec>(&node->payload);
    Assertions::require(spec != nullptr, "identity is a PatientBanner");
    return *spec;
}

// Obviously fictitious identities.
constexpr std::u32string_view janeName   = U"DOE TEST, Jane";
constexpr std::u32string_view johnName   = U"DOE TEST, John";
constexpr std::u32string_view testNumber = U"TEST-000000";
constexpr std::u32string_view otherCode  = U"TEST-000001";
constexpr ms::CivilDate       born{.year = 2000, .month = 1, .day = 1};

[[nodiscard]] ms::PatientSlot jane(bool confirmed = true) {
    return {.nodeId = "identity", .name = janeName, .identifier = testNumber, .dateOfBirth = born, .confirmed = confirmed};
}

/// Everything recorded, vertex by vertex, so that a change of colour or of glyph counts as much as a change of shape.
using Recorded = std::vector<draw::UiVertex>;

struct Frame {
    std::optional<ms::ScreenError> error;
    Recorded                       vertices;
    ms::FrameStats                 stats{};
};

[[nodiscard]] Frame render(const ms::ScreenPackage&  screen,
                           const ms::TextBinding&    text,
                           const ms::PatientBinding& patients,
                           const ms::StateBinding&   states = {}) {
    std::vector<draw::UiVertex>    vertices(screen.budget.maxVertices);
    std::vector<draw::Index>       indices(screen.budget.maxIndices);
    std::vector<draw::DrawCommand> commands(screen.budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, screen.budget);
    Assertions::require(list.has_value(), "the draw list is made");
    const auto drawn = ms::render(screen, *list, mdux::spec::localeOf(screen, text), {}, {}, {}, {}, {}, {}, {}, states, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {},
                                  {}, {}, {}, {}, {}, {}, patients);
    Frame frame{.error = drawn.has_value() ? std::nullopt : std::optional{drawn.error()}, .vertices = {}};
    if (drawn.has_value()) {
        frame.stats = *drawn;
    }
    for (const draw::UiVertex& vertex : list->vertices()) {
        frame.vertices.push_back(vertex);
    }
    return frame;
}

[[nodiscard]] Recorded drawn(const ms::ScreenPackage&         screen,
                             const ms::TextBinding&           text,
                             std::span<const ms::PatientSlot> slots,
                             ms::DataQuality                  quality = ms::DataQuality::Valid) {
    const auto patients = ms::PatientBinding::create(screen, slots);
    Assertions::require(patients.has_value(), "the identity binds");
    std::vector<ms::StateSlot> stated;
    if (quality != ms::DataQuality::Valid) {
        stated.push_back({.nodeId = "identity", .quality = static_cast<std::uint8_t>(quality)});
    }
    const auto states = ms::StateBinding::create(screen, stated);
    Assertions::require(states.has_value(), "the quality binds");
    Frame frame = render(screen, text, *patients, *states);
    Assertions::require(!frame.error.has_value(), "the identity draws");
    return std::move(frame.vertices);
}

[[nodiscard]] std::optional<ms::ScreenError> refusal(std::span<const ms::PatientSlot> slots) {
    const auto bound = ms::PatientBinding::create(panel(), slots);
    return bound.has_value() ? std::nullopt : std::optional{bound.error()};
}

const mdux::spec::Register patientStates{
    "patient-banner-states-differ",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-states-differ")
            .Given("the committed banner, in each locale and both directions", [] {})
            .When("it is drawn confirmed, unconfirmed, with no identity and with another's", [] {})
            .Then("no two of those frames are the same, and only a bound identity counts as one",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::string_view locale : {"en-us", "fr-fr", "ru-ru", "vi-vn"}) {
                          const Words words{locale};
                          for (const auto direction : {ms::LayoutDirection::LeftToRight, ms::LayoutDirection::RightToLeft}) {
                              const auto arranged = panel().variant(direction);
                              Assertions::require(arranged.has_value(), "the arrangement exists");
                              const auto      text    = words.bind(*arranged);
                              const std::array first{jane()};
                              const std::array doubted{jane(false)};
                              const std::array renamed{ms::PatientSlot{
                                  .nodeId = "identity", .name = johnName, .identifier = testNumber, .dateOfBirth = born, .confirmed = true}};
                              const std::array renumbered{ms::PatientSlot{
                                  .nodeId = "identity", .name = janeName, .identifier = otherCode, .dateOfBirth = born, .confirmed = true}};
                              const std::array redated{ms::PatientSlot{.nodeId      = "identity",
                                                                       .name        = janeName,
                                                                       .identifier  = testNumber,
                                                                       .dateOfBirth = ms::CivilDate{.year = 2000, .month = 1, .day = 2},
                                                                       .confirmed   = true}};
                              const std::array<Recorded, 6> frames{drawn(*arranged, text, {}),
                                                                   drawn(*arranged, text, first),
                                                                   drawn(*arranged, text, doubted),
                                                                   drawn(*arranged, text, renamed),
                                                                   drawn(*arranged, text, renumbered),
                                                                   drawn(*arranged, text, redated)};
                              for (std::size_t later = 1; later < frames.size(); ++later) {
                                  for (std::size_t earlier = 0; earlier < later; ++earlier) {
                                      checks.expect(frames[later] != frames[earlier], std::format("frames {} and {} in {} differ", earlier, later, locale));
                                  }
                              }
                              const auto bound = ms::PatientBinding::create(*arranged, first);
                              checks.expect(render(*arranged, text, *bound).stats.identities == 1, "an identity is counted");
                              checks.expect(render(*arranged, text, {}).stats.identities == 0, "and none where none is bound");
                          }
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientRightToLeft{
    "patient-banner-value-at-the-reading-edge",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-value-at-the-reading-edge")
            .Given("the right-to-left arrangement and a name shorter than its field", [] {})
            .When("it is drawn", [] {})
            .Then("the name ends against the right of its column, under its caption",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         arranged = panel().variant(ms::LayoutDirection::RightToLeft);
                      Assertions::require(arranged.has_value(), "the arrangement exists");
                      const auto              text   = words.bind(*arranged);
                      const std::array        slots{jane()};
                      const ms::CompiledNode* node   = arranged->find("identity");
                      const auto&             column = banner().columns.front();
                      const float             right  = static_cast<float>(node->bounds.x + node->bounds.width - column.x);
                      const float             half   = static_cast<float>(node->bounds.y + node->bounds.height / 2);
                      float                   ends   = 0.0F;
                      for (const draw::UiVertex& vertex : drawn(*arranged, text, slots)) {
                          if (vertex.y >= half && vertex.x <= right && vertex.x > right - static_cast<float>(column.width)
                              && vertex.y < static_cast<float>(node->bounds.y + node->bounds.height) && vertex.x > ends) {
                              ends = vertex.x;
                          }
                      }
                      // The face's own vertices lie on the node's corners, outside the column.
                      checks.expect(ends > right - 24.0F, std::format("the name ends at {} in a column ending at {}", ends, right));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientWithheld{
    "patient-banner-doubt-shows-no-value",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-doubt-shows-no-value")
            .Given("an identity the host does not vouch for, or a screen with no words", [] {})
            .When("it is drawn with the values still bound", [] {})
            .Then("the frame is that of no identity at all",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text = words.bind(panel());
                      const std::array   slots{jane()};
                      for (const auto quality : {ms::DataQuality::Stale, ms::DataQuality::Invalid, ms::DataQuality::OutOfRange}) {
                          const Recorded unbound = drawn(panel(), text, {}, quality);
                          checks.expect(unbound != drawn(panel(), text, {}), "the quality is marked");
                          checks.expect(drawn(panel(), text, slots, quality) == unbound, "the values are withheld");
                      }
                      // Without text the banner cannot say what it shows or doubts, so it shows nothing but its face.
                      checks.expect(drawn(panel(), {}, slots) == drawn(panel(), {}, {}), "no value without its caption");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientRefused{
    "patient-banner-value-refused",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-value-refused")
            .Given("identities the banner cannot show whole and as written", [] {})
            .When("each is bound", [] {})
            .Then("each is refused, never cut, trimmed or substituted",
                  [] {
                      mdux::spec::Checks checks;
                      const std::u32string longest(banner().columns.front().cells, U'W');
                      const std::u32string tooLong = longest + U"W";
                      const std::u32string longId(banner().columns.back().cells + 1U, U'0');
                      const auto           with = [](auto change) {
                          std::array slots{jane()};
                          change(slots[0]);
                          return refusal(slots);
                      };
                      checks.expect(!with([&](ms::PatientSlot& s) { s.name = longest; }).has_value(), "a name that fills its field");
                      checks.expect(with([&](ms::PatientSlot& s) { s.name = tooLong; }) == ms::ScreenError::PatientValueTooLong, "one more character");
                      checks.expect(with([&](ms::PatientSlot& s) { s.identifier = longId; }) == ms::ScreenError::PatientValueTooLong, "a long identifier");
                      for (const std::u32string_view blank : {U"   ", U" DOE", U"DOE ", U" DOE"}) {
                          checks.expect(with([&](ms::PatientSlot& s) { s.name = blank; }) == ms::ScreenError::PatientValueBlank, "a space at an end");
                      }
                      for (const std::u32string_view foreign : {U"DOE\n", U"D̶OE", U"DOE 中", U"José", U"DOE <1>"}) {
                          checks.expect(with([&](ms::PatientSlot& s) { s.name = foreign; }) == ms::ScreenError::PatientValueRefused,
                                        "a character the field cannot show");
                      }
                      checks.expect(with([&](ms::PatientSlot& s) { s.identifier = U"test"; }) == ms::ScreenError::PatientValueRefused,
                                    "outside the identifier's charset");
                      checks.expect(with([](ms::PatientSlot& s) { s.name = {}; }) == ms::ScreenError::PatientFieldsDisagree, "no name");
                      checks.expect(with([](ms::PatientSlot& s) { s.identifier = {}; }) == ms::ScreenError::PatientFieldsDisagree, "no identifier");
                      checks.expect(with([](ms::PatientSlot& s) { s.dateOfBirth.reset(); }) == ms::ScreenError::PatientFieldsDisagree, "no date of birth");
                      for (const ms::CivilDate none : {ms::CivilDate{.year = 2001, .month = 2, .day = 29},
                                                       ms::CivilDate{.year = 2000, .month = 13, .day = 1},
                                                       ms::CivilDate{.year = 2000, .month = 1, .day = 0},
                                                       ms::CivilDate{.year = 0, .month = 1, .day = 1},
                                                       ms::CivilDate{.year = 10000, .month = 1, .day = 1}}) {
                          checks.expect(with([&](ms::PatientSlot& s) { s.dateOfBirth = none; }) == ms::ScreenError::PatientDateInvalid, "no such date");
                      }
                      const std::array twice{jane(), jane()};
                      checks.expect(refusal(twice) == ms::ScreenError::DuplicatePatientSlot, "two slots for one banner");
                      checks.expect(with([](ms::PatientSlot& s) { s.nodeId = "title"; }) == ms::ScreenError::UnknownPatientNode, "not a banner");
                      checks.expect(with([](ms::PatientSlot& s) { s.nodeId = "absent"; }) == ms::ScreenError::UnknownPatientNode, "no node");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register patientRewritten{
    "patient-banner-rewritten-after-binding",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-rewritten-after-binding")
            .Given("a host that rewrites what it bound", [] {})
            .When("the frame is rendered", [] {})
            .Then("it is refused whole, with nothing recorded",
                  [] {
                      mdux::spec::Checks checks;
                      const Words        words{"en-us"};
                      const auto         text = words.bind(panel());
                      std::u32string     held{janeName};
                      std::array         slots{jane()};
                      slots[0].name    = held;
                      const auto bound = ms::PatientBinding::create(panel(), slots);
                      Assertions::require(bound.has_value(), "the identity binds");
                      held[0]            = U'\n';
                      const Frame edited = render(panel(), text, *bound);
                      checks.expect(edited.error == ms::ScreenError::PatientValueRefused && edited.vertices.empty(), "a name edited in place");
                      held[0]              = U'D';
                      slots[0].dateOfBirth = ms::CivilDate{.year = 2000, .month = 2, .day = 30};
                      const Frame redated  = render(panel(), text, *bound);
                      checks.expect(redated.error == ms::ScreenError::PatientDateInvalid && redated.vertices.empty(), "a date rewritten");
                      slots[0]           = jane();
                      slots[0].nodeId    = "title";
                      const Frame moved  = render(panel(), text, *bound);
                      checks.expect(moved.error.has_value() && moved.vertices.empty(), "a slot moved to another node");
                      checks.raise();
                  })
            .Execute();
    }};

/// `panel()` with `change` applied to its nodes, validated.
[[nodiscard]] std::optional<ms::SchemaError> validated(const std::function<void(std::vector<ms::CompiledNode>&)>& change) {
    std::vector<ms::CompiledNode> held{panel().nodes.begin(), panel().nodes.end()};
    change(held);
    ms::ScreenPackage screen = panel();
    screen.nodes             = held;
    screen.mirroredNodes     = {};
    screen.neighbours        = {};
    screen.mirroredNeighbours = {};
    const auto result        = screen.validate();
    return result.has_value() ? std::nullopt : std::optional{result.error()};
}

const mdux::spec::Register patientMalformed{
    "patient-banner-malformed-package",
    "evidence-unit",
    [] {
        return speclab::Test("patient-banner-malformed-package")
            .Given("packages no compiler would write", [] {})
            .When("they are validated", [] {})
            .Then("each is refused",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         columns = [](std::vector<ms::PatientColumn> made) {
                          static std::deque<std::vector<ms::PatientColumn>> held;
                          const auto&                                       kept = held.emplace_back(std::move(made));
                          return validated([&](std::vector<ms::CompiledNode>& nodes) {
                              for (ms::CompiledNode& node : nodes) {
                                  if (auto* spec = std::get_if<ms::PatientBannerSpec>(&node.payload)) {
                                      spec->columns = kept;
                                  }
                              }
                          });
                      };
                      const std::vector<ms::PatientColumn> good{banner().columns.begin(), banner().columns.end()};
                      checks.expect(!columns(good).has_value(), "the unchanged screen is valid");
                      const auto altered = [&](auto change) {
                          auto made = good;
                          change(made);
                          return columns(std::move(made));
                      };
                      const auto inconsistent = std::optional{ms::SchemaError::PatientBannerInconsistent};
                      checks.expect(altered([](auto& c) { c.erase(c.begin()); }) == inconsistent, "no name");
                      checks.expect(altered([](auto& c) { c.resize(1); }) == inconsistent, "a name alone");
                      checks.expect(altered([](auto& c) { std::swap(c[1], c[2]); }) == inconsistent, "out of order");
                      checks.expect(altered([](auto& c) { c[2].field = c[1].field; }) == inconsistent, "a field twice");
                      checks.expect(altered([](auto& c) { c[0].field = ms::PatientField::Unspecified; }) == inconsistent, "an unspecified field");
                      checks.expect(altered([](auto& c) { c[0].cells = 0; }) == inconsistent, "no cells");
                      checks.expect(altered([](auto& c) { c[0].cells = 65; }) == inconsistent, "too many cells");
                      checks.expect(altered([](auto& c) { c[1].cells = 9; }) == inconsistent, "a short date");
                      checks.expect(altered([](auto& c) { c[0].charsetRanges = {}; }) == inconsistent, "no charset");
                      const auto small = std::optional{ms::SchemaError::PatientBannerTooSmall};
                      for (const std::int32_t number : {-1, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()}) {
                          checks.expect(altered([&](auto& c) { c[0].x = number; }) == small, std::format("a column at {}", number));
                          checks.expect(altered([&](auto& c) { c[2].width = number; }) == small, std::format("a column {} wide", number));
                          checks.expect(altered([&](auto& c) { c[0].gridWidth = number; }) == small, std::format("a grid {} wide", number));
                      }
                      checks.expect(altered([](auto& c) { c[1].x = c[0].x; }) == small, "overlapping columns");
                      for (const std::int32_t height : {0, 15, std::numeric_limits<std::int32_t>::min()}) {
                          checks.expect(validated([&](std::vector<ms::CompiledNode>& nodes) { nodes.front().bounds.height = height; }).has_value(),
                                        std::format("a banner {} high", height));
                      }
                      checks.expect(validated([](std::vector<ms::CompiledNode>& nodes) { nodes.back().bounds = nodes.front().bounds; })
                                        == ms::SchemaError::PatientBannerCovered,
                                    "a node over the banner");
                      checks.expect(validated([](std::vector<ms::CompiledNode>& nodes) {
                                        std::swap(nodes.front(), nodes.back());
                                        nodes.front().bounds = nodes.back().bounds;
                                    }) == ms::SchemaError::PatientBannerCovered,
                                    "a node under the banner");
                      checks.expect(validated([](std::vector<ms::CompiledNode>& nodes) {
                                        ms::CompiledNode second = nodes.front();
                                        second.id               = "second";
                                        second.bounds.y         = 64 + 40;
                                        nodes.push_back(second);
                                    }).has_value(),
                                    "a second banner");
                      checks.expect(validated([](std::vector<ms::CompiledNode>& nodes) { nodes.erase(nodes.begin()); }) == ms::SchemaError::PatientBannerMissing,
                                    "a patient-data screen with none");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
