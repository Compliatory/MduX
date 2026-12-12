// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/verify_ui
// Role: BDD scenarios for locale-aware dynamic values (#496) over the committed `locale-panel`: the decimal
//       separator per locale, messages and locale clocks drawn by selection, and the refusals.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-051 Locale-aware dynamic values
// LLM: Read recipes/screen/locale-panel/ first. Glyphs are told apart by the size of their quad, and two
//      locales are compared by their difference, so tracks and thumbs drawn alike in both cancel out.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.text.schema;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;
import mdux.tools.verify.artifacts;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms = mdux::medui;
namespace md = mdux::tools::medui;
namespace va = mdux::tools::verify;
using speclab::core::Assertions;

[[nodiscard]] std::string contentsOf(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(in.good(), "cannot read {}", path.generic_string());
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] const std::filesystem::path& root() {
    static const std::filesystem::path value{MDUX_REPO_ROOT};
    return value;
}

/// The committed screen and one locale's assets, bound.
struct Bound {
    md::PackageReadResult           read;
    ms::ScreenPackage               screen{};
    std::optional<va::LocaleAssets> assets;
    ms::TextBinding                 text;

    explicit Bound(std::string_view locale) : read{md::readPackage(contentsOf(root() / "generated/screen/locale-panel/package.json"), "package.json")} {
        Assertions::require(read.ok(), "the committed screen reads");
        screen              = read.document.package();
        const auto approval = std::ranges::find(screen.approvedTextPackages, locale, &ms::TextPackageApproval::locale);
        Assertions::require(approval != screen.approvedTextPackages.end(), "the screen approves {}", locale);
        std::vector<mdux::tools::cli::Diagnostic> diagnostics;
        assets = va::loadLocale(*approval, screen.fontSheet, root() / "generated", diagnostics);
        Assertions::require(assets.has_value(), "the locale assets load");
        auto made = ms::TextBinding::create(
            screen, assets->font, assets->text, std::as_bytes(std::span{assets->textJson}), assets->runs, assets->rolePointers());
        Assertions::require(made.has_value(), "the text binds");
        text = *made;
    }
};

struct Slots {
    std::vector<ms::ReadingSlot>  readings{};
    std::vector<ms::RangeSlot>    ranges{};
    std::optional<ms::CivilTime>  now{};
};

/// The width and height of every quad node `id` records, or nothing when the runtime refuses the frame.
[[nodiscard]] std::optional<std::vector<std::pair<int, int>>> quadsOf(const Bound& bound, std::string_view id, const Slots& slots) {
    const auto node = std::ranges::find(bound.screen.nodes, id, &ms::CompiledNode::id);
    Assertions::require(node != bound.screen.nodes.end(), "the screen has a node '{}'", id);
    ms::ScreenPackage only = bound.screen;
    only.nodes             = {&*node, 1};
    std::vector<mdux::draw::UiVertex>    vertices(only.budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(only.budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(only.budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, only.budget);
    Assertions::require(list.has_value(), "the draw storage is usable");
    const auto readings = ms::ReadingBinding::create(only, slots.readings, slots.now ? &*slots.now : nullptr, "Theme.Colors.Title");
    const auto ranges   = ms::RangeBinding::create(only, slots.ranges);
    // A reading in the wrong unit or shape is refused as it is bound, a value outside its set as it is drawn.
    if (!readings.has_value() || !ranges.has_value()) {
        return std::nullopt;
    }
    if (!ms::render(only, *list, mdux::spec::localeOf(only, bound.text), {}, {}, *readings, {}, {}, {}, {}, {}, {}, *ranges).has_value()) {
        return std::nullopt;
    }
    std::vector<std::pair<int, int>> quads;
    // Glyph vertices only: other shapes are meshes of any size, and would shift the grouping by four.
    std::vector<mdux::draw::UiVertex> recorded;
    std::ranges::copy_if(list->vertices(), std::back_inserter(recorded), [](const mdux::draw::UiVertex& vertex) {
        return vertex.mode == static_cast<std::uint32_t>(mdux::draw::DrawMode::CoverageR8);
    });
    const std::span<const mdux::draw::UiVertex> glyphs{recorded};
    for (std::size_t first = 0; first + 4 <= recorded.size(); first += 4) {
        const auto [left, right] = std::ranges::minmax(glyphs.subspan(first, 4) | std::views::transform(&mdux::draw::UiVertex::x));
        const auto [top, bottom] = std::ranges::minmax(glyphs.subspan(first, 4) | std::views::transform(&mdux::draw::UiVertex::y));
        quads.emplace_back(static_cast<int>(right - left), static_cast<int>(bottom - top));
    }
    return quads;
}

[[nodiscard]] std::ptrdiff_t countOf(const std::vector<std::pair<int, int>>& quads, const Bound& bound, char32_t point) {
    const auto* glyph = bound.assets->font.find(point);
    Assertions::require(glyph != nullptr, "the font holds the separator");
    return std::ranges::count(quads, std::pair<int, int>{glyph->width, glyph->height});
}

const mdux::spec::Register localeSeparators{
    "A NumericDisplay, a Slider and a Stepper write a comma in fr-FR and a point in en-US",
    "evidence-unit",
    [] {
        return speclab::Test("locale-separators")
            .Given("the committed locale panel", [] {})
            .When("the same values are drawn with each locale's package", [] {})
            .Then("only the separator differs", [] {
                mdux::spec::Checks checks;
                const Bound        english{"en-US"};
                const Bound        french{"fr-FR"};
                const std::array<std::pair<std::string_view, Slots>, 3> cases{
                    {{"temperature", Slots{.readings = {{.nodeId = "temperature", .rendering = "##.# °C", .value = 375}}}},
                     {"temperature-limit", Slots{.ranges = {{.nodeId = "temperature-limit", .value = 385}}}},
                     {"flow-rate", Slots{.ranges = {{.nodeId = "flow-rate", .value = 125}}}}}};
                for (const auto& [id, slots] : cases) {
                    const auto en = quadsOf(english, id, slots);
                    const auto fr = quadsOf(french, id, slots);
                    Assertions::require(en.has_value() && fr.has_value(), "{} is drawn", id);
                    const auto commas = countOf(*fr, french, U',') - countOf(*en, english, U',');
                    const auto points = countOf(*en, english, U'.') - countOf(*fr, french, U'.');
                    checks.expect(commas > 0 && commas == points, std::format("{}: {} commas replace {} points", id, commas, points));
                }
                // The unit is the compiled node's, not the host table's: a rendering without it, or with
                // another one, draws no frame.
                for (const std::string_view rendering : {"##.#", "##.# \xC2\xB5g", "##.#\xC2\xB0" "C"}) {
                    checks.expect(!quadsOf(english, "temperature", Slots{.readings = {{.nodeId = "temperature", .rendering = rendering, .value = 375}}}).has_value(),
                                  std::format("'{}' is refused on a node that declares a unit", rendering));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register localeMessages{
    "A message and a locale clock are drawn by selection, and a value outside their sets is refused",
    "evidence-unit",
    [] {
        return speclab::Test("locale-messages")
            .Given("the committed locale panel in every approved locale", [] {})
            .When("values inside and outside the baked sets are bound", [] {})
            .Then("the first are drawn and the second refuse the frame", [] {
                mdux::spec::Checks checks;
                for (const std::string_view locale : {"en-US", "fr-FR", "ru-RU", "vi-VN"}) {
                    const Bound bound{locale};
                    const auto  pending = [&](std::vector<std::int64_t> values) {
                        return quadsOf(bound, "pending", Slots{.readings = {{.nodeId = "pending", .values = values}}});
                    };
                    const auto infusion = [&](std::vector<std::int64_t> values) {
                        return quadsOf(bound, "infusion", Slots{.readings = {{.nodeId = "infusion", .values = values}}});
                    };
                    for (const std::int64_t count : {0, 1, 2, 5, 21, 99}) {
                        const auto drawn = pending({count});
                        checks.expect(drawn.has_value() && !drawn->empty(), std::format("{}: a count of {} is drawn", locale, count));
                    }
                    checks.expect(!pending({100}).has_value(), std::format("{}: a count past the slot is refused", locale));
                    checks.expect(!pending({-1}).has_value(), std::format("{}: a negative count is refused", locale));
                    checks.expect(!pending({1, 2}).has_value(), std::format("{}: a value too many is refused", locale));
                    checks.expect(infusion({125, 1}).has_value(), std::format("{}: a number and a variant are drawn", locale));
                    checks.expect(!infusion({125, 2}).has_value(), std::format("{}: a variant outside the list is refused", locale));
                    checks.expect(!infusion({1000, 0}).has_value(), std::format("{}: a number past its pattern is refused", locale));

                    const auto clock = [&](std::string_view id, ms::CivilTime now) {
                        return quadsOf(bound, id, Slots{.now = now});
                    };
                    const auto morning = clock("time", {.year = 2026, .month = 12, .day = 8, .hour = 1, .minute = 5, .second = 9});
                    const auto evening = clock("time", {.year = 2026, .month = 12, .day = 8, .hour = 13, .minute = 5, .second = 9});
                    checks.expect(morning.has_value() && evening.has_value() && !morning->empty(), std::format("{}: a 12-hour time is drawn", locale));
                    const auto date = clock("date", {.year = 2026, .month = 9, .day = 30, .hour = 1, .minute = 0, .second = 0});
                    checks.expect(date.has_value() && !date->empty(), std::format("{}: a date with names is drawn", locale));
                    checks.expect(!clock("date", {.year = 2026, .month = 2, .day = 29}).has_value(), std::format("{}: a day that does not exist is refused", locale));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register localeSlotOrder{
    "Two locales place the slots of one message in different orders, and the host binds them alike",
    "evidence-unit",
    [] {
        return speclab::Test("locale-slot-order")
            .Given("the committed locale panel text packages", [] {})
            .When("their messages are read", [] {})
            .Then("the slot lists agree, the placements differ, and each package hashes as it is written", [] {
                mdux::spec::Checks checks;
                const auto         orderOf = [](const mdux::text::TextMessage& message) {
                    std::vector<std::int32_t> order;
                    for (const mdux::text::MessageSegment& segment : message.forms.front()) {
                        if (segment.slot >= 0) {
                            order.push_back(segment.slot);
                        }
                    }
                    return order;
                };
                const Bound english{"en-US"};
                const Bound french{"fr-FR"};
                const auto* en = english.assets->text.findMessage("MSG-LP-INFUSION");
                const auto* fr = french.assets->text.findMessage("MSG-LP-INFUSION");
                Assertions::require(en != nullptr && fr != nullptr, "both hold the message");
                checks.expect(en->slots == fr->slots, "the slots the host binds are the same");
                checks.expect(orderOf(*en) == std::vector<std::int32_t>{1, 0} && orderOf(*fr) == std::vector<std::int32_t>{0, 1},
                              "en-US writes the fluid first and fr-FR the rate");
                for (const Bound* bound : {&english, &french}) {
                    const auto digest = bound->assets->text.canonicalSha256();
                    checks.expect(digest.has_value() && *digest == mdux::evidence::sha256(std::as_bytes(std::span{bound->assets->textJson})),
                                  "the allocation-free digest is the digest of the written bytes");
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register slotWidthWithKerning{
    "A message's numeric slot is as wide as its kerned digits can be drawn",
    "evidence-unit",
    [] {
        return speclab::Test("locale-slot-kerning")
            .Given("a font whose pair '1' '1' pushes apart", [] {})
            .When("the box of a two-digit slot is asked for", [] {})
            .Then("it holds the widest drawing, and a pair that pulls together does not shrink it", [] {
                mdux::font::FontPackage font;
                font.unitsPerEm = 1000;
                font.pixelSize  = 10;
                for (char32_t point = U'0'; point <= U'9'; ++point) {
                    font.glyphs.push_back({.codePoint = point, .advanceWidth = 600});
                }
                const auto plain = ms::slotAdvance(font, "##", {});
                font.kerning     = {{.left = U'1', .right = U'1', .adjustment = 400}};
                const auto apart = ms::slotAdvance(font, "##", {});
                font.kerning     = {{.left = U'1', .right = U'1', .adjustment = -400}};
                const auto close = ms::slotAdvance(font, "##", {});
                Assertions::require(plain && apart && close, "the slot measures");
                Assertions::require(*plain == 12 && *apart == 16 && *close == 12, "12, 16 and 12 px, got {} {} {}", *plain, *apart, *close);
                // A digit whose ink starts left of its pen and ends past its advance widens the ink envelope
                // the message box is built from.
                font.kerning = {};
                for (mdux::font::GlyphRecord& glyph : font.glyphs) {
                    glyph.width         = 9;
                    glyph.height        = 7;
                    glyph.bitmapOriginX = -1;
                    glyph.bitmapOriginY = 7;
                }
                const auto ink = ms::measurePattern(font, "##", ms::PatternKind::Numeric);
                Assertions::require(ink && ink->left == -1 && ink->width == 15 && ink->top == -7, "ink from -1 to 14 px");
            })
            .Execute();
    }};

const mdux::spec::Register samplesRequired{
    "A screen with a message or a locale clock compiles only with samples for every value it shows",
    "evidence-unit",
    [] {
        return speclab::Test("locale-samples-required")
            .Given("the committed locale panel recipe", [] {})
            .When("its samples are removed or one is left out", [] {})
            .Then("neither compiles", [] {
                namespace mc = mdux::tools::medui;
                mdux::spec::Checks checks;
                const std::string  committed = contentsOf(root() / "recipes/screen/locale-panel.toml");
                const auto         compiles  = [](const std::string& text) {
                    std::vector<mdux::tools::cli::Diagnostic> diagnostics;
                    const auto                                recipe = mc::parseRecipe(text, "recipes/screen/locale-panel.toml", diagnostics);
                    Assertions::require(recipe.has_value(), "the recipe parses");
                    return mc::run(*recipe, "recipes/screen/locale-panel.toml", std::as_bytes(std::span{text}), root(), diagnostics).has_value();
                };
                const auto edited = [&committed](std::string_view from, std::string_view to) {
                    std::string text = committed;
                    const auto  at   = text.find(from);
                    Assertions::require(at != std::string::npos, "the recipe holds '{}'", from);
                    return text.replace(at, from.size(), to);
                };
                checks.expect(compiles(committed), "the committed recipe compiles");
                checks.expect(!compiles(edited("[samples]", "[unread]")), "no samples");
                checks.expect(!compiles(edited(R"("pending", "infusion"])", R"("pending", "pending"])")), "a node left out");
                checks.expect(!compiles(edited("clock      = ", "unread     = ")), "no clock");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register weekdays{
    "The weekday is computed from the proleptic Gregorian date",
    "evidence-unit",
    [] {
        return speclab::Test("locale-weekday")
            .Given("dates whose weekday is known", [] {})
            .When("each is asked for", [] {})
            .Then("Monday is zero", [] {
                mdux::spec::Checks checks;
                for (std::chrono::sys_days day{std::chrono::year{1999} / 1 / 1}; day < std::chrono::sys_days{std::chrono::year{2101} / 3 / 2};
                     day += std::chrono::days{13}) {
                    const std::chrono::year_month_day date{day};
                    const auto                        expected = std::chrono::weekday{day}.iso_encoding() - 1;
                    checks.expect(ms::weekdayOf(static_cast<std::int32_t>(static_cast<int>(date.year())),
                                                static_cast<std::uint8_t>(static_cast<unsigned>(date.month())),
                                                static_cast<std::uint8_t>(static_cast<unsigned>(date.day())))
                                      == expected,
                                  std::format("{}", date));
                }
                checks.raise();
            })
            .Execute();
    }};

}  // namespace
