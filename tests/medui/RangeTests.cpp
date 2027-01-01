// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the range controls (#450): refusals, wrap, press, drag, keyboard and drawing, and the corner
//       radius their thumbs and buttons share with a `LimitEditor`'s (#649).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-038 Range controls over a baked unit table
// LLM: RangeSpec in Schema.cppm and RangeBinding in Screen.cppm. A value is refused, never snapped or
//      clamped; a number never appears without its unit; a drag takes the value under the release.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

using namespace std::string_view_literals;

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64};

constexpr ms::RangeSpec pressure{.kind        = ms::RangeKind::Slider,
                                 .requirement = "REQ-RG",
                                 .source      = "pressure",
                                 .colorToken  = "Theme.Colors.Title",
                                 .orientation = ms::Orientation::Horizontal,
                                 .minimum     = 0,
                                 .maximum     = 30,
                                 .step        = 1,
                                 .unitId      = "mmHg",
                                 .pattern     = "## mmHg"};

constexpr ms::RangeSpec offset{.kind           = ms::RangeKind::Stepper,
                               .requirement    = "REQ-RG",
                               .source         = "offset",
                               .colorToken     = "Theme.Colors.Title",
                               .wrap           = ms::WrapPolicy::Stop,
                               .minimum        = -50,
                               .maximum        = 125,
                               .step           = 5,
                               .fractionDigits = 1,
                               .unitId         = "mmHg",
                               .pattern        = " ##.# mmHg"};

constexpr ms::RangeSpec band{.kind        = ms::RangeKind::RangeSlider,
                             .requirement = "REQ-RG",
                             .source      = "band-low",
                             .highSource  = "band-high",
                             .colorToken  = "Theme.Colors.Title",
                             .orientation = ms::Orientation::Horizontal,
                             .minimum     = 0,
                             .maximum     = 100,
                             .step        = 5,
                             .unitId      = "percent",
                             .pattern     = "### %"};

constexpr std::array nodes{
    ms::CompiledNode{.id = "pressure",   .bounds = {0, 0, 200, 48}, .payload = pressure},
    ms::CompiledNode{  .id = "offset",  .bounds = {0, 50, 200, 40},   .payload = offset},
    ms::CompiledNode{    .id = "band", .bounds = {0, 100, 200, 96},     .payload = band},
};

constexpr std::array approvals{
    ms::TextPackageApproval{.locale = "en-US", .packageId = "range-text", .packageSha256 = {1}}
};

constexpr ms::ScreenPackage screen{.id                   = "ranges",
                                   .schemaVersion        = mdux::evidence::kSchemaVersion,
                                   .surfaceWidth         = 200,
                                   .surfaceHeight        = 200,
                                   .approvedTextPackages = approvals,
                                   .nodes                = nodes,
                                   .budget               = budget};
static_assert(screen.validate().has_value(), "the reference screen must be one a device could hold");

[[nodiscard]] const ms::RangeSpec& specOf(std::string_view id) {
    return std::get<ms::RangeSpec>(screen.find(id)->payload);
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen carrying the three range controls", [] {})
        .When("they are bound, stepped, pressed or drawn", [] {})
        .Then("the range rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

[[nodiscard]] std::optional<ms::ScreenError> refusal(std::vector<ms::RangeSlot> slots) {
    const auto bound = ms::RangeBinding::create(screen, slots);
    return bound.has_value() ? std::optional<ms::ScreenError>{} : std::optional{bound.error()};
}

[[nodiscard]] ms::RangeSlot slot(std::string_view id, std::int64_t value, std::optional<std::int64_t> upper = std::nullopt) {
    return {.nodeId = id, .value = value, .upper = upper};
}

const mdux::spec::Register refusals{
    "A range value outside its bounds or off its grid is refused, never snapped or clamped",
    "evidence-unit",
    [] {
        return scenario("medui-range-refusals", [](mdux::spec::Checks& checks) {
            checks.expect(refusal({slot("pressure", 31)}) == ms::ScreenError::RangeValueOutOfBounds, "above the maximum");
            checks.expect(refusal({slot("pressure", -1)}) == ms::ScreenError::RangeValueOutOfBounds, "below the minimum");
            checks.expect(refusal({slot("offset", 3)}) == ms::ScreenError::RangeValueOffGrid, "between two steps");
            checks.expect(!refusal({slot("offset", -50)}).has_value(), "a negative minimum is on the grid");
            checks.expect(refusal({slot("band", 50, 45)}) == ms::ScreenError::RangeCrossed, "low above high");
            checks.expect(!refusal({slot("band", 50, 50)}).has_value(), "low equal to high");
            checks.expect(refusal({slot("band", 50, 101)}) == ms::ScreenError::RangeValueOutOfBounds, "an upper limit above the maximum");
            checks.expect(refusal({slot("band", 50, 52)}) == ms::ScreenError::RangeValueOffGrid, "an upper limit off the grid");
            checks.expect(refusal({slot("band", 50)}) == ms::ScreenError::RangeUpperMismatch, "a pair with one limit");
            checks.expect(refusal({slot("pressure", 5, 6)}) == ms::ScreenError::RangeUpperMismatch, "a single value with two");
            checks.expect(refusal({slot("absent", 0)}) == ms::ScreenError::UnknownRangeNode, "an unknown node");
            checks.expect(refusal({slot("pressure", 1), slot("pressure", 2)}) == ms::ScreenError::DuplicateRange, "one node twice");

            // A slot changed after create() is refused by render(), which draws nothing.
            std::array<ms::RangeSlot, 1>   slots{slot("pressure", 5)};
            const auto                     binding = ms::RangeBinding::create(screen, slots);
            std::vector<draw::UiVertex>    vertices(budget.maxVertices);
            std::vector<draw::Index>       indices(budget.maxIndices);
            std::vector<draw::DrawCommand> commands(budget.maxCommands);
            auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
            checks.expect(binding.has_value() && list.has_value(), "the fixture binds");
            if (!binding || !list) {
                return;
            }
            slots[0].value   = 77;
            const auto frame = ms::render(screen, *list, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding);
            checks.expect(!frame.has_value() && frame.error() == ms::ScreenError::RangeValueOutOfBounds && list->vertices().empty(),
                          "an out-of-range value reaches no pixel");
        });
    }};

const mdux::spec::Register payloads{"A compiled range control with an impossible grid, no room or no requirement is refused", "evidence-unit", [] {
                                        return scenario("medui-range-payloads", [](mdux::spec::Checks& checks) {
                                            const auto rejected = [](ms::RangeSpec spec, ms::NodeRect bounds = {0, 0, 200, 48}) {
                                                const std::array<ms::CompiledNode, 1> one{
                                                    ms::CompiledNode{.id = "r", .bounds = bounds, .payload = spec}
                                                };
                                                ms::ScreenPackage candidate = screen;
                                                candidate.nodes             = one;
                                                candidate.surfaceWidth      = 1000;
                                                const auto valid            = candidate.validate();
                                                return valid.has_value() ? std::optional<ms::SchemaError>{} : std::optional{valid.error()};
                                            };
                                            const auto altered = [](auto change) {
                                                ms::RangeSpec spec = pressure;
                                                change(spec);
                                                return spec;
                                            };
                                            checks.expect(!rejected(pressure).has_value(), "the reference control is accepted");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.maximum = 0;
                                                          })) == ms::SchemaError::RangeInconsistent,
                                                          "an empty range");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.step = 0;
                                                          })) == ms::SchemaError::RangeInconsistent,
                                                          "a zero step");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.step = -1;
                                                          })) == ms::SchemaError::RangeInconsistent,
                                                          "a negative step");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.step = 7;
                                                          })) == ms::SchemaError::RangeInconsistent,
                                                          "a step that does not divide");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.pattern = "mmHg";
                                                          })) == ms::SchemaError::RangePatternMalformed,
                                                          "no digit slots");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.requirement = {};
                                                          })).has_value(),
                                                          "no requirement");
                                            checks.expect(rejected(altered([](ms::RangeSpec& s) {
                                                              s.unitId = {};
                                                          })).has_value(),
                                                          "no unit");
                                            checks.expect(rejected(pressure, {0, 0, 40, 48}) == ms::SchemaError::RangeTooSmall,
                                                          "a track with fewer pixels than steps");
                                            ms::RangeSpec unwrapped = offset;
                                            unwrapped.wrap          = ms::WrapPolicy::Unspecified;
                                            checks.expect(rejected(unwrapped).has_value(), "a stepper states no policy");
                                        });
                                    }};

const mdux::spec::Register wrapping{"Stepping past an end is refused under Stop and goes round under Wrap", "evidence-unit", [] {
                                        return scenario("medui-range-wrap", [](mdux::spec::Checks& checks) {
                                            const auto up = ms::steppedValue(offset, 125, true);
                                            checks.expect(!up && up.error() == ms::ScreenError::RangeAtEnd, "Stop at the maximum");
                                            const auto down = ms::steppedValue(offset, -50, false);
                                            checks.expect(!down && down.error() == ms::ScreenError::RangeAtEnd, "Stop at the minimum");
                                            const auto inward = ms::steppedValue(offset, 125, false);
                                            checks.expect(inward && *inward == 120, "one step back from the maximum");

                                            ms::RangeSpec round = offset;
                                            round.wrap          = ms::WrapPolicy::Wrap;
                                            const auto over     = ms::steppedValue(round, 125, true);
                                            checks.expect(over && *over == -50, "Wrap from the maximum to the minimum");
                                            const auto under = ms::steppedValue(round, -50, false);
                                            checks.expect(under && *under == 125, "Wrap from the minimum to the maximum");

                                            const auto offGrid = ms::steppedValue(offset, 3, true);
                                            checks.expect(!offGrid && offGrid.error() == ms::ScreenError::RangeValueOffGrid,
                                                          "a current value off the grid is not stepped from");

                                            // A press says which button; the host steps its own current value.
                                            const auto lower  = ms::resolvePress(screen, 5, 70, ms::LockBinding::unbound(screen));
                                            const auto higher = ms::resolvePress(screen, 195, 70, ms::LockBinding::unbound(screen));
                                            const auto middle = ms::resolvePress(screen, 100, 70, ms::LockBinding::unbound(screen));
                                            checks.expect(lower && *lower && (**lower).nodeId == "offset" && (**lower).option == 0 && !(**lower).value,
                                                          "the decrease button");
                                            checks.expect(higher && *higher && (**higher).option == 1 && (**higher).source == "offset", "the increase button");
                                            checks.expect(middle && !*middle, "the readout is not a button");
                                        });
                                    }};

const mdux::spec::Register values{
    "Every grid value is reachable by pointing at its thumb, and nothing off the grid",
    "evidence-unit",
    [] {
        return scenario("medui-range-values", [](mdux::spec::Checks& checks) {
            for (const ms::Orientation orientation : {ms::Orientation::Horizontal, ms::Orientation::Vertical}) {
                ms::RangeSpec spec        = pressure;
                spec.orientation          = orientation;
                const ms::NodeRect bounds = orientation == ms::Orientation::Vertical ? ms::NodeRect{0, 0, 80, 120} : ms::NodeRect{0, 0, 200, 48};
                checks.expect(ms::rangeFits(spec, bounds), "the control fits");
                for (std::int64_t value = spec.minimum; value <= spec.maximum; value += spec.step) {
                    const ms::NodeRect thumb = ms::rangeThumb(spec, bounds, 0, (value - spec.minimum) / spec.step);
                    const std::int64_t read  = ms::rangeValueAt(spec, bounds, 0, thumb.x + thumb.width / 2, thumb.y + thumb.height / 2);
                    checks.expect(read == value, std::format("{} reads back as {}", value, read));
                }
                for (std::int32_t at = -20; at < 220; ++at) {
                    const std::int64_t read = ms::rangeValueAt(spec, bounds, 0, at, at);
                    checks.expect(ms::checkRangeValues(spec, read, std::nullopt).has_value(), std::format("pixel {} gives a grid value", at));
                }
            }
        });
    }};

/// What a press at (`x`, `y`) resolves to.
[[nodiscard]] std::optional<ms::PressAction> at(std::int32_t x, std::int32_t y) {
    const auto press = ms::resolvePress(screen, x, y, ms::LockBinding::unbound(screen));
    return press.has_value() ? *press : std::optional<ms::PressAction>{};
}

const mdux::spec::Register drag{
    "A drag takes the value under the release, and a release off the track sets nothing",
    "evidence-unit",
    [] {
        return scenario("medui-range-drag", [](mdux::spec::Checks& checks) {
            const ms::NodeRect track = ms::rangeTrack(specOf("pressure"), screen.find("pressure")->bounds, 0);
            const std::int32_t row   = track.y + track.height / 2;
            const auto         down  = at(track.x, row);
            const auto         up    = at(track.x + track.width - 1, row);
            checks.expect(down && down->value == 0 && up && up->value == 30 && up->source == "pressure" && up->requirement == "REQ-RG",
                          "each end of the track reads as that end");
            ms::PressLatch latch;
            if (down) {
                latch.arm(down->nodeId, down->option);
            }
            checks.expect(up && latch.release(up->nodeId, up->option), "the release over the same track activates, with its own value");

            checks.expect(!at(100, 2).has_value(), "a touch on the number changes nothing");

            // The two limits are two tracks, so the geometry of the press decides which one is meant.
            const ms::NodeRect low    = ms::rangeTrack(specOf("band"), screen.find("band")->bounds, 0);
            const ms::NodeRect high   = ms::rangeTrack(specOf("band"), screen.find("band")->bounds, 1);
            const auto         first  = at(low.x + low.width / 2, low.y + low.height / 2);
            const auto         second = at(high.x + high.width / 2, high.y + high.height / 2);
            checks.expect(first && first->option == 0 && first->source == "band-low" && first->value == 50, "the low limit");
            checks.expect(second && second->option == 1 && second->source == "band-high" && second->value == 50, "the high limit");
            ms::PressLatch crossing;
            if (first) {
                crossing.arm(first->nodeId, first->option);
            }
            checks.expect(second && !crossing.release(second->nodeId, second->option), "a drag from one limit to the other sets neither");
        });
    }};

const mdux::spec::Register keyboard{"Caret keys step and jump, a held key does nothing more, and Enter works the buttons only", "evidence-unit", [] {
                                        return scenario("medui-range-keyboard", [](mdux::spec::Checks& checks) {
                                            const auto key = [](ms::KeyCode code, bool repeat = false) {
                                                return ms::KeyEvent{.kind = ms::KeyKind::Down, .key = code, .repeat = repeat};
                                            };
                                            const auto valueOf = [&](const ms::RangeSpec& spec, std::int64_t current, ms::KeyEvent event) {
                                                const auto result = ms::rangeKey(spec, current, event);
                                                return result.has_value() ? *result : std::optional<std::int64_t>{};
                                            };
                                            checks.expect(valueOf(pressure, 5, key(ms::KeyCode::CaretRight)) == 6, "right steps up");
                                            checks.expect(valueOf(pressure, 5, key(ms::KeyCode::CaretLeft)) == 4, "left steps down");
                                            checks.expect(valueOf(pressure, 5, key(ms::KeyCode::CaretHome)) == 0, "Home is the minimum");
                                            checks.expect(valueOf(pressure, 5, key(ms::KeyCode::CaretEnd)) == 30, "End is the maximum");
                                            checks.expect(!valueOf(pressure, 5, key(ms::KeyCode::CaretRight, true)).has_value(),
                                                          "a repeat does nothing (hold-to-repeat is not decided)");
                                            checks.expect(!valueOf(pressure, 5, key(ms::KeyCode::Commit)).has_value(), "Enter is not a step");
                                            const auto past = ms::rangeKey(pressure, 30, key(ms::KeyCode::CaretRight));
                                            checks.expect(!past && past.error() == ms::ScreenError::RangeAtEnd, "a key past the end is a refusal");

                                            constexpr ms::KeyEvent down{.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit};
                                            constexpr ms::KeyEvent up{.kind = ms::KeyKind::Up, .key = ms::KeyCode::Commit};
                                            ms::KeyboardOperator   keys;
                                            for (const auto& [id, option] : std::initializer_list<std::pair<std::string_view, std::uint32_t>>{
                                                     {"pressure", 0},
                                                     {  "offset", 0},
                                                     {  "offset", 1},
                                                     {    "band", 0},
                                                     {    "band", 1}
                                            }) {
                                                keys.focusNext(screen, ms::LockBinding::unbound(screen));
                                                checks.expect(keys.focused() == id && keys.focusedOption() == option,
                                                              std::format("forward to {} option {}", id, option));
                                                (void)keys.enterDown(screen, down, ms::LockBinding::unbound(screen));
                                                const auto action = keys.enterUp(screen, up, ms::LockBinding::unbound(screen));
                                                const bool button = id == "offset";
                                                checks.expect(action && action->has_value() == button, std::format("Enter on {} {}", id, option));
                                            }
                                        });
                                    }};

// ---------------------------------------------------------------------------
// Drawing, with a font whose every glyph the three patterns use
// ---------------------------------------------------------------------------

[[nodiscard]] mdux::font::FontPackage digitFont() {
    mdux::font::FontPackage font;
    font.id                     = "range-ui";
    font.unitsPerEm             = 1000;
    font.pixelSize              = 10;
    font.locales                = {"en-US"};
    font.atlas.path             = "atlas.bin";
    font.atlas.width            = 8;
    font.atlas.height           = 8;
    font.atlas.byteLength       = 64;
    font.atlas.sha256           = std::string(64, 'a');
    font.atlas.occupancyPercent = 25;
    std::u32string characters   = U" %-./0123456789Hgm";
    std::uint16_t  index        = 3;
    for (const char32_t code : characters) {
        const bool blank = code == U' ';
        font.glyphs.push_back({.codePoint       = code,
                               .glyphIndex      = index++,
                               .advanceWidth    = 600,
                               .leftSideBearing = 0,
                               .x               = 0,
                               .y               = 0,
                               .width           = static_cast<std::uint16_t>(blank ? 0 : 4),
                               .height          = static_cast<std::uint16_t>(blank ? 0 : 6),
                               .bitmapOriginX   = 0,
                               .bitmapOriginY   = static_cast<std::int16_t>(blank ? 0 : 6)});
        font.restrictedCharset.push_back({.first = code, .last = code});
    }
    return font;
}

using Shape = std::vector<std::pair<float, float>>;

/// The vertex positions of what `list` holds, in the order they were recorded.
[[nodiscard]] Shape positionsOf(const draw::DrawList& list) {
    Shape result;
    for (const draw::UiVertex& vertex : list.vertices()) {
        result.emplace_back(vertex.x, vertex.y);
    }
    return result;
}

/// The screen with a real approval, so `TextBinding::create()` accepts the fixture.
struct Bound {
    mdux::font::FontPackage                font = digitFont();
    std::array<std::byte, 8 * mdux::text::recordSize>              records{std::byte{1}};  ///< one inked glyph, then a space per limit word
    mdux::text::TextPackage                text;
    std::string                            json;
    std::array<ms::TextPackageApproval, 1> approval{};
    ms::ScreenPackage                      package = screen;

    Bound() {
        text.header.id         = "range-text";
        text.header.kind       = std::string{mdux::text::packageKind};
        text.atlasId           = "range-ui";
        text.locale            = "en-US";
        text.sidecarPath       = "runs.bin";
        text.sidecarByteLength = records.size();
        text.sidecarSha256     = mdux::evidence::sha256(std::span<const std::byte>{records});
        constexpr std::array words{"STR-X"sv,
                                   ms::limitWordKey(ms::LimitWord::Low),
                                   ms::limitWordKey(ms::LimitWord::High),
                                   ms::limitWordKey(ms::LimitWord::NewLow),
                                   ms::limitWordKey(ms::LimitWord::NewHigh),
                                   ms::limitWordKey(ms::LimitWord::Crossed),
                                   ms::limitWordKey(ms::LimitWord::Cancel),
                                   ms::limitWordKey(ms::LimitWord::Confirm)};
        for (std::size_t index = 0; index < words.size(); ++index) {
            const std::size_t offset = index * mdux::text::recordSize;
            text.runs.push_back({.id         = std::string{words[index]},
                                 .byteOffset = offset,
                                 .byteLength = mdux::text::recordSize,
                                 .sha256     = mdux::evidence::sha256(std::span<const std::byte>{records}.subspan(offset, mdux::text::recordSize))});
        }
        const auto canonical = text.write();
        if (!canonical.has_value()) {
            throw std::runtime_error("the fixture text package does not serialise");
        }
        json     = *canonical;
        approval = {
            ms::TextPackageApproval{.locale        = "en-US",
                                    .packageId     = "range-text",
                                    .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{json.data(), json.size()}))}
        };
        package.approvedTextPackages = approval;
    }

    /// The vertex positions of one frame with `slots`, or the refusal.
    [[nodiscard]] Shape shape(std::span<const ms::RangeSlot> slots, bool withText = true, std::span<const ms::LimitSlot> pairs = {}, const ms::LimitView& edit = {}) {
        std::vector<draw::UiVertex>    vertices(budget.maxVertices);
        std::vector<draw::Index>       indices(budget.maxIndices);
        std::vector<draw::DrawCommand> commands(budget.maxCommands);
        auto                           list    = draw::DrawList::create(vertices, indices, commands, budget);
        auto                           binding = ms::RangeBinding::create(package, slots);
        auto                           limits  = ms::LimitBinding::create(package, pairs);
        auto                           words   = ms::TextBinding::create(package, font, text, std::as_bytes(std::span{json.data(), json.size()}), records);
        if (!list || !binding || !limits || !words) {
            throw std::runtime_error("the fixture frame cannot be set up");
        }
        const auto frame = ms::render(package, *list, mdux::spec::localeOf(package, withText ? *words : ms::TextBinding{}), {}, {}, {}, {}, {}, {}, {}, {}, {}, *binding,
                                      {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, *limits, edit);
        if (!frame) {
            throw std::runtime_error(std::string{ms::describe(frame.error())});
        }
        return positionsOf(*list);
    }
};

const mdux::spec::Register drawing{"A value is drawn only with its unit, and a spent button loses its outline", "evidence-unit", [] {
                                       return scenario("medui-range-drawing", [](mdux::spec::Checks& checks) {
                                           Bound      fixture;
                                           const auto unbound = fixture.shape({});
                                           checks.expect(!unbound.empty(), "unbound controls still draw their faces, tracks and buttons");
                                           const std::array one{slot("pressure", 0)};
                                           const std::array other{slot("pressure", 30)};
                                           checks.expect(fixture.shape(one).size() > unbound.size(), "a bound slider adds a number and a thumb");
                                           checks.expect(fixture.shape(one) != fixture.shape(other), "the two ends are two shapes");
                                           checks.expect(fixture.shape(one, false) == unbound, "with no font bound there is neither number nor thumb");

                                           const std::array atMinimum{slot("offset", -50)};
                                           const std::array above{slot("offset", -45)};
                                           checks.expect(fixture.shape(atMinimum).size() < fixture.shape(above).size(), "a spent button loses its outline");
                                           const std::array positive{slot("offset", 45)};
                                           checks.expect(fixture.shape(above).size() > fixture.shape(positive).size(), "a negative value writes its sign");
                                       });
                                   }};

/// Whether `frame` holds `box` with corners of `radius`, filled where `stroke` is 0 and outlined otherwise.
[[nodiscard]] bool holds(const Shape& frame, const ms::NodeRect& box, std::int32_t radius, std::int32_t stroke) {
    std::vector<draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<draw::Index>       indices(budget.maxIndices);
    std::vector<draw::DrawCommand> commands(budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
    const mdux::core::Rect         area{box.x, box.y, box.width, box.height};
    const mdux::core::ColorRgba8   ink{};
    if (!list || !(stroke == 0 ? list->addRoundedRect(area, radius, ink) : list->addBorder(area, radius, stroke, ink))) {
        throw std::runtime_error("the expected shape cannot be drawn");
    }
    return !std::ranges::search(frame, positionsOf(*list)).empty();
}

/// A `Stepper`'s button: its part less the inset.
[[nodiscard]] ms::NodeRect buttonOf(const ms::RangeSpec& spec, const ms::NodeRect& bounds, std::size_t part) {
    const ms::NodeRect area = ms::rangePart(spec, bounds, part);
    return {.x = area.x + ms::rangeInset, .y = area.y + ms::rangeInset, .width = area.width - 2 * ms::rangeInset, .height = area.height - 2 * ms::rangeInset};
}

const mdux::spec::Register corners{
    "Thumbs and stepper buttons have the corner radius of the theme table, down to the smallest stepper",
    "evidence-unit",
    [] {
        return scenario("medui-range-corners", [](mdux::spec::Checks& checks) {
            const std::int32_t radius = *ms::resolveRadiusToken("Theme.Radius.Medium");
            const std::int32_t stroke = *ms::resolveStrokeToken("Theme.Stroke.Medium");

            Bound            fixture;
            const std::array slots{slot("pressure", 15), slot("offset", 0), slot("band", 20, 60)};
            const Shape      frame   = fixture.shape(slots);
            const auto       thumbAt = [&](std::string_view id, std::size_t part, std::int64_t index) {
                return ms::rangeThumb(specOf(id), screen.find(id)->bounds, part, index);
            };
            checks.expect(holds(frame, thumbAt("pressure", 0, 15), radius, 0), "a slider's thumb");
            checks.expect(holds(frame, thumbAt("band", 0, 4), radius, 0) && holds(frame, thumbAt("band", 1, 12), radius, 0), "both thumbs of a pair");
            checks.expect(!holds(frame, thumbAt("pressure", 0, 15), radius - 1, 0), "another radius is another shape");
            for (const std::size_t part : {0U, 1U}) {
                checks.expect(holds(frame, buttonOf(offset, screen.find("offset")->bounds, part), radius, stroke), std::format("stepper button {}", part));
            }

            // The least height and width `rangeFits()` admits, which is what the compiler refuses a smaller one by.
            constexpr ms::NodeRect least{0, 0, 2 * (ms::rangeStepWidth + ms::rangeGap) + 60, ms::rangeStepWidth};
            static_assert(ms::rangeFits(offset, least) && !ms::rangeFits(offset, {0, 0, least.width, least.height - 1}));
            const std::array smallest{ms::CompiledNode{.id = "offset", .bounds = least, .payload = offset}};
            fixture.package.nodes = smallest;
            const std::array held{slot("offset", 0)};
            checks.expect(holds(fixture.shape(held), buttonOf(offset, least, 1), radius, stroke), "the smallest stepper");

            constexpr ms::LimitSpec limits{.requirement = "REQ-RG",
                                           .lowSource   = "low",
                                           .highSource  = "high",
                                           .colorToken  = "Theme.Colors.Title",
                                           .minimum     = 40,
                                           .maximum     = 240,
                                           .step        = 5,
                                           .unitId      = "mmHg",
                                           .pattern     = "### mmHg"};
            constexpr ms::NodeRect area{0, 0, 200, 200};
            const std::array       editor{ms::CompiledNode{.id = "limits", .bounds = area, .payload = limits}};
            fixture.package.nodes = editor;
            const std::array    inForce{ms::LimitSlot{.nodeId = "limits", .low = 80, .high = 160}};
            const ms::LimitView edit{.screenId = "ranges", .nodeId = "limits", .side = ms::LimitSide::Low, .editing = true, .proposed = 120};
            const Shape         edited = fixture.shape({}, true, inForce, edit);
            checks.expect(holds(edited, ms::limitThumb(limits, area, ms::LimitSide::Low, 80), radius, 0)
                              && holds(edited, ms::limitThumb(limits, area, ms::LimitSide::High, 160), radius, 0),
                          "both limits in force");
            checks.expect(holds(edited, ms::limitThumb(limits, area, ms::LimitSide::Low, 120), radius, stroke), "the limit proposed");
        });
    }};

}  // namespace
