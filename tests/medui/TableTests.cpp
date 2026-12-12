// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for the paged table and list (#492): what rows may be bound, paging and its refusal
//       at either end, what is drawn bound and unbound, per-cell data quality, declared cost and schema.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-047 Paged tables and lists with per-cell data quality
// LLM: Three rules must not weaken: more rows than max_rows are refused rather than truncated, a page
//      past either end is refused rather than clamped, and an unbound table draws nothing.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"
#include "../support/LocaleOf.hpp"

namespace {

namespace ms   = mdux::medui;
namespace draw = mdux::draw;

constexpr std::array<std::string_view, 3> headers{"STR-A", "STR-B", "STR-C"};
constexpr std::array<ms::CellKind, 3>     kinds{ms::CellKind::Text, ms::CellKind::Numeric, ms::CellKind::State};
constexpr std::array<std::string_view, 2> words{"STR-A", "STR-B"};
constexpr std::array<std::string_view, 2> states{"STR-C", "STR-D"};
constexpr std::array<std::string_view, 1> templates{"COUNT"};
constexpr std::array<std::string_view, 5> keys{"STR-A", "STR-B", "STR-C", "STR-D", "STR-E"};
constexpr std::array<std::string_view, 1> patterns{"##"};

constexpr ms::TableSpec table{.kind        = ms::TableKind::Table,
                              .source      = "rows",
                              .colorToken  = "Theme.Colors.TopbarBackground",
                              .maxRows     = 10,
                              .rowsPerPage = 4,
                              .columnKeys  = headers,
                              .columnKinds = kinds,
                              .textKeys    = words,
                              .stateKeys   = states,
                              .templateIds      = templates,
                              .templatePatterns = patterns};

constexpr ms::NodeRect bounds{.x = 0, .y = 0, .width = 360, .height = 152};

constexpr std::array nodes{
    ms::CompiledNode{.id = "records", .bounds = bounds, .payload = table},
};

constexpr draw::DrawBudget budget{.maxVertices = 8000, .maxIndices = 12000, .maxCommands = 2000};

/// The table with a real text approval, so that it is drawn: nothing is without a font.
struct Fixture {
    mdux::font::FontPackage                font;
    std::array<std::byte, 30>              records{};
    mdux::text::TextPackage                text;
    std::string                            json;
    std::array<ms::TextPackageApproval, 1> approval{};
    ms::ScreenPackage                      screen{.id            = "tables",
                                                  .schemaVersion = mdux::evidence::kSchemaVersion,
                                                  .surfaceWidth  = 400,
                                                  .surfaceHeight = 300,
                                                  .nodes         = nodes,
                                                  .budget        = budget};

    Fixture() {
        font.id                     = "table-ui";
        font.unitsPerEm             = 1000;
        font.pixelSize              = 10;
        font.locales                = {"en-US"};
        font.atlas.path             = "atlas.bin";
        font.atlas.width            = 8;
        font.atlas.height           = 8;
        font.atlas.byteLength       = 64;
        font.atlas.sha256           = std::string(64, 'a');
        font.atlas.occupancyPercent = 25;
        std::uint16_t index         = 3;
        for (const char32_t code : std::u32string{U" -.0123456789"}) {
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
        // One glyph per run: run k draws glyph 1 + k, so which word a cell shows is readable.
        for (std::size_t run = 0; run < keys.size(); ++run) {
            records[run * 6] = static_cast<std::byte>(run + 1);
        }
        text.header.id         = "table-text";
        text.header.kind       = std::string{mdux::text::packageKind};
        text.atlasId           = "table-ui";
        text.locale            = "en-US";
        text.sidecarPath       = "runs.bin";
        text.sidecarByteLength = records.size();
        text.sidecarSha256     = mdux::evidence::sha256(std::span<const std::byte>{records});
        for (std::size_t run = 0; run < keys.size(); ++run) {
            text.runs.push_back({.id         = std::string{keys[run]},
                                 .byteOffset = run * 6,
                                 .byteLength = 6,
                                 .sha256     = mdux::evidence::sha256(std::span<const std::byte>{records}.subspan(run * 6, 6))});
        }
        const auto canonical = text.write();
        if (!canonical.has_value()) {
            throw std::runtime_error("the fixture text package does not serialise");
        }
        json     = *canonical;
        approval = {
            ms::TextPackageApproval{.locale        = "en-US",
                                    .packageId     = "table-text",
                                    .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{json.data(), json.size()}))}
        };
        screen.approvedTextPackages = approval;
    }

    [[nodiscard]] ms::TextBinding binding() const {
        auto bound = ms::TextBinding::create(screen, font, text, std::as_bytes(std::span{json.data(), json.size()}), records);
        if (!bound) {
            throw std::runtime_error(std::string{ms::describe(bound.error())});
        }
        return *bound;
    }
};

[[nodiscard]] std::vector<ms::TableCell> rowsOf(std::size_t count, std::uint8_t quality = 0) {
    std::vector<ms::TableCell> cells;
    for (std::size_t row = 0; row < count; ++row) {
        for (std::size_t column = 0; column < kinds.size(); ++column) {
            cells.push_back({.value = static_cast<std::int64_t>(column == 1 ? row : (row % 2)), .quality = quality});
        }
    }
    return cells;
}

[[nodiscard]] ms::TableSlot slotOf(std::span<const ms::TableCell> cells, std::uint32_t first = 0) {
    return {.nodeId = "records", .cells = cells, .rows = static_cast<std::uint32_t>(cells.size() / kinds.size()), .first = first};
}

struct Frame {
    std::vector<std::tuple<float, float, std::uint32_t>> vertices;
    std::size_t                                          indices{0};
    std::size_t                                          commands{0};
    std::uint32_t                                        tables{0};
    std::uint32_t                                        deferred{0};
};

[[nodiscard]] Frame draws(const Fixture& fixture, std::optional<ms::TableSlot> slot, std::span<const ms::StateSlot> marks = {}) {
    std::vector<draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<draw::Index>       indices(budget.maxIndices);
    std::vector<draw::DrawCommand> commands(budget.maxCommands);
    auto                           list = draw::DrawList::create(vertices, indices, commands, budget);
    const std::array<ms::TableSlot, 1> held{slot.value_or(ms::TableSlot{})};
    const auto bound  = ms::TableBinding::create(fixture.screen, std::span{held}.first(slot.has_value() ? 1U : 0U));
    const auto states_ = ms::StateBinding::create(fixture.screen, marks);
    if (!list || !bound || !states_) {
        throw std::runtime_error("the frame's bindings were refused");
    }
    const auto stats = ms::render(
        fixture.screen, *list, mdux::spec::localeOf(fixture.screen, fixture.binding()), {}, {}, {}, {}, {}, {}, {}, *states_, {}, {}, {}, {}, {}, *bound);
    if (!stats) {
        throw std::runtime_error(std::string{ms::describe(stats.error())});
    }
    Frame frame;
    for (const draw::UiVertex& vertex : list->vertices()) {
        frame.vertices.emplace_back(vertex.x, vertex.y, std::bit_cast<std::uint32_t>(vertex.color));
    }
    frame.indices  = list->indices().size();
    frame.commands = list->commands().size();
    frame.tables   = stats->tables;
    frame.deferred = stats->deferred;
    return frame;
}

[[nodiscard]] ms::ScreenError refusal(ms::TableSlot slot) {
    const auto checked = ms::checkTable(table, slot);
    return checked.has_value() ? ms::ScreenError{} : checked.error();
}

template <class Body>
[[nodiscard]] bool throws(Body body) {
    try {
        body();
    } catch (const std::runtime_error& error) {
        return std::string_view{error.what()} == ms::describe(ms::ScreenError::UnstatedDataQuality);
    }
    return false;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a paged table of ten rows at most, four a page", [] {})
        .When("it is bound, paged and drawn", [] {})
        .Then("the table rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register bounds_{
    "Rows beyond the bound, a wrong cell count and an impossible cell are refused",
    "evidence-unit",
    [] {
        return scenario("medui-table-binding", [](mdux::spec::Checks& checks) {
            const auto full = rowsOf(10);
            checks.expect(ms::checkTable(table, slotOf(full)).has_value(), "ten rows are accepted");
            const auto eleven = rowsOf(11);
            checks.expect(refusal(slotOf(eleven)) == ms::ScreenError::TableTooManyRows, "an eleventh row is refused, not dropped");
            ms::TableSlot short_ = slotOf(full);
            short_.cells         = std::span{full}.first(full.size() - 1);
            checks.expect(refusal(short_) == ms::ScreenError::TableCellCountMismatch, "a row missing a cell is refused");
            checks.expect(refusal(slotOf(full, 2)) == ms::ScreenError::TablePageInvalid, "a page starts on a multiple of the page size");
            checks.expect(refusal(slotOf(full, 12)) == ms::ScreenError::TablePageInvalid, "and not past the rows");
            // A number is held to the compiled rendering, which the host cannot replace.
            static constexpr std::array<std::string_view, 1> bare{"x"};
            ms::TableSpec                                    digitless = table;
            digitless.templatePatterns                                 = bare;
            const auto unwritable                                      = ms::checkTable(digitless, slotOf(full));
            checks.expect(!unwritable && unwritable.error() == ms::ScreenError::TableRenderingMismatch, "a rendering with no digit is refused");

            // A bad cell on a page that is not shown is refused all the same.
            for (const auto& [column, value] : std::array<std::pair<std::size_t, std::int64_t>, 4>{{{0, 2}, {2, 2}, {1, 100}, {1, -1}}}) {
                auto cells                                = rowsOf(10);
                cells[9 * kinds.size() + column].value = value;
                checks.expect(refusal(slotOf(cells)) == ms::ScreenError::TableCellOutOfRange, std::format("column {} refuses {}", column, value));
            }
            auto quality       = rowsOf(10);
            quality[29].quality = static_cast<std::uint8_t>(ms::dataQualityCount);
            checks.expect(refusal(slotOf(quality)) == ms::ScreenError::UnknownDataQuality, "an unknown data quality is refused");

            const std::array<ms::TableSlot, 2> twice{slotOf(full), slotOf(full)};
            const auto                         duplicated = ms::TableBinding::create(Fixture{}.screen, twice);
            checks.expect(!duplicated && duplicated.error() == ms::ScreenError::DuplicateTable, "a node is bound once");
            ms::TableSlot stranger = slotOf(full);
            stranger.nodeId        = "elsewhere";
            const std::array<ms::TableSlot, 1> unknown{stranger};
            const auto                         refused = ms::TableBinding::create(Fixture{}.screen, unknown);
            checks.expect(!refused && refused.error() == ms::ScreenError::UnknownTableNode, "an unknown node is refused");
        });
    }};

const mdux::spec::Register paging{
    "A table pages by whole pages and refuses past either end",
    "evidence-unit",
    [] {
        return scenario("medui-table-paging", [](mdux::spec::Checks& checks) {
            checks.expect(ms::tablePage(table, 10, 0, true) == 4U && ms::tablePage(table, 10, 4, true) == 8U, "forward by four");
            checks.expect(ms::tablePage(table, 10, 8, false) == 4U, "backward by four");
            const auto before = ms::tablePage(table, 10, 0, false);
            const auto after  = ms::tablePage(table, 10, 8, true);
            checks.expect(!before && before.error() == ms::ScreenError::TableAtEnd, "no page before the first");
            checks.expect(!after && after.error() == ms::ScreenError::TableAtEnd, "no page after the last, though it is not full");
            checks.expect(!ms::tablePage(table, 0, 0, true).has_value() && !ms::tablePage(table, 4, 0, true).has_value(), "one page does not move");
            checks.expect(!ms::tablePage(table, 11, 0, true).has_value(), "an over-full table does not page");

            // The pager is what a press lands on; a row is not, and an unbound table has neither.
            const Fixture                      fixture;
            const auto                         cells = rowsOf(10);
            const std::array<ms::TableSlot, 1> held{slotOf(cells)};
            const auto                         bound = ms::TableBinding::create(fixture.screen, held);
            checks.expect(bound.has_value(), "the rows bind");
            for (const bool forward : {false, true}) {
                const ms::NodeRect button = ms::tableButton(bounds, forward);
                const auto         x      = button.x + button.width / 2;
                const auto         y      = button.y + button.height / 2;
                const auto         press  = ms::resolvePress(fixture.screen, x, y, ms::LockBinding::unbound(fixture.screen), {}, *bound);
                checks.expect(press && press->has_value() && (*press)->command == (forward ? ms::SelectionCommand::NextPage : ms::SelectionCommand::PreviousPage),
                              std::format("the {} button asks for its page", forward ? "forward" : "back"));
                const auto unseen = ms::resolvePress(fixture.screen, x, y, ms::LockBinding::unbound(fixture.screen));
                checks.expect(unseen && !unseen->has_value(), "an unbound table's pager is not pressed");
            }
            // The slots are the caller's storage: rows that can no longer be drawn are not operated.
            std::array<ms::TableSlot, 1> moved{slotOf(cells)};
            const auto                   stale = ms::TableBinding::create(fixture.screen, moved);
            checks.expect(stale.has_value(), "they bind before they change");
            moved[0].first                = 1;
            const ms::NodeRect forwards   = ms::tableButton(bounds, true);
            const auto         refused = ms::resolvePress(fixture.screen, forwards.x + 1, forwards.y + 1, ms::LockBinding::unbound(fixture.screen), {}, *stale);
            checks.expect(!refused.has_value(), "a page that is not one is refused, not pressed");
            const ms::NodeRect row  = ms::tableRow(table, bounds, 0);
            const auto         miss = ms::resolvePress(fixture.screen, row.x + 8, row.y + 8, ms::LockBinding::unbound(fixture.screen), {}, *bound);
            checks.expect(miss && !miss->has_value(), "a row is not pressed");

            ms::KeyboardOperator keyboard;
            keyboard.focusNext(fixture.screen, ms::LockBinding::unbound(fixture.screen));
            checks.expect(keyboard.focused().empty(), "nor is it a focus stop");
            keyboard.focusNext(fixture.screen, ms::LockBinding::unbound(fixture.screen), {}, {}, *bound);
            checks.expect(keyboard.focused() == "records", "bound, it is");
        });
    }};

const mdux::spec::Register drawing{
    "Unbound draws nothing, no rows draws the grid, and a page shows its own rows",
    "evidence-unit",
    [] {
        return scenario("medui-table-drawing", [](mdux::spec::Checks& checks) {
            const Fixture fixture;
            const Frame   unbound = draws(fixture, std::nullopt);
            checks.expect(unbound.vertices.empty() && unbound.tables == 0 && unbound.deferred == 1, "an unbound table is deferred, not drawn empty");
            const std::vector<ms::TableCell> none;
            const Frame                      empty = draws(fixture, slotOf(none));
            checks.expect(!empty.vertices.empty() && empty.tables == 1, "no rows is a grid with headers");
            const auto  full  = rowsOf(10);
            const Frame first = draws(fixture, slotOf(full));
            const Frame last  = draws(fixture, slotOf(full, 8));
            checks.expect(first.vertices.size() > empty.vertices.size() && last.vertices.size() < first.vertices.size(), "two rows on the last page");
            checks.expect(first.vertices != last.vertices, "pages differ");

            auto absent = rowsOf(10);
            for (ms::TableCell& cell : absent) {
                cell.value.reset();
            }
            const Frame blank = draws(fixture, slotOf(absent));
            checks.expect(blank.vertices.size() < first.vertices.size() && blank.tables == 1, "an absent value is left blank");
        });
    }};

const mdux::spec::Register statedCells{
    "A screen that requires a stated data quality refuses a table cell that states none",
    "evidence-unit",
    [] {
        return scenario("medui-table-stated-quality", [](mdux::spec::Checks& checks) {
            Fixture fixture;
            fixture.screen.requiresStatedQuality = true;
            auto cells = rowsOf(4);
            checks.expect(draws(fixture, slotOf(cells)).tables == 1, "stated cells are drawn");
            cells[4].quality.reset();
            checks.expect(throws([&] { static_cast<void>(draws(fixture, slotOf(cells))); }), "an unstated cell is refused");
            cells[4].value.reset();
            checks.expect(draws(fixture, slotOf(cells)).tables == 1, "a cell with no value has nothing to state");
            fixture.screen.requiresStatedQuality = false;
            auto open = rowsOf(4);
            open[4].quality.reset();
            checks.expect(draws(fixture, slotOf(open)).vertices == draws(fixture, slotOf(rowsOf(4))).vertices, "the default reads absent as Valid");
        });
    }};

const mdux::spec::Register qualities{
    "Data quality is marked cell by cell, inside the cell",
    "evidence-unit",
    [] {
        return scenario("medui-table-quality", [](mdux::spec::Checks& checks) {
            const Fixture fixture;
            const auto    good  = rowsOf(4);
            const Frame   plain = draws(fixture, slotOf(good));
            std::vector<Frame> marked;
            for (std::uint8_t quality = 1; quality < ms::dataQualityCount; ++quality) {
                auto cells        = rowsOf(4);
                cells[4].quality  = quality;  // row 1, column 1
                const Frame frame = draws(fixture, slotOf(cells));
                checks.expect(frame.vertices.size() > plain.vertices.size(), std::format("member {} is marked", quality));
                const ms::NodeRect area = ms::tableCell(table, bounds, 1, 1);
                auto               extra = frame.vertices;
                for (const auto& vertex : plain.vertices) {
                    if (const auto found = std::ranges::find(extra, vertex); found != extra.end()) {
                        extra.erase(found);
                    }
                }
                const bool inside = std::ranges::all_of(extra, [&](const auto& vertex) {
                    const auto [x, y, colour] = vertex;
                    return x >= static_cast<float>(area.x) && x <= static_cast<float>(area.x + area.width) && y >= static_cast<float>(area.y)
                           && y <= static_cast<float>(area.y + area.height);
                });
                checks.expect(inside, std::format("member {} stays in its cell", quality));
                for (const Frame& other : marked) {
                    checks.expect(other.vertices != frame.vertices, "no two members draw the same");
                }
                marked.push_back(frame);
            }
            // The data quality of a node is not the table's: only its cells have one.
            const std::array<ms::StateSlot, 1> whole{ms::StateSlot{.nodeId = "records", .quality = 1}};
            const auto                         refused = ms::StateBinding::create(fixture.screen, whole);
            checks.expect(!refused && refused.error() == ms::ScreenError::StateNotApplicable, "no node-level data quality");
        });
    }};

const mdux::spec::Register costed{
    "A full page with every cell marked stays within the declared cost",
    "evidence-unit",
    [] {
        return scenario("medui-table-cost", [](mdux::spec::Checks& checks) {
            const Fixture fixture;
            const auto    cost = ms::tableCost(table);
            for (std::uint8_t quality = 0; quality < ms::dataQualityCount; ++quality) {
                const auto  cells = rowsOf(10, quality);
                const Frame frame = draws(fixture, slotOf(cells, 4));
                // Glyphs besides: one per word cell and header, two per number.
                const std::size_t glyphs = headers.size() + table.rowsPerPage * (2 + 2);
                checks.expect(frame.vertices.size() <= cost.vertices + glyphs * draw::quadCost.vertices,
                              std::format("quality {}: {} vertices, declared {} and {} glyphs", quality, frame.vertices.size(), cost.vertices, glyphs));
                checks.expect(frame.indices <= cost.indices + glyphs * draw::quadCost.indices, "indices are within cost");
                checks.expect(frame.commands <= cost.commands + glyphs * draw::quadCost.commands, "commands are within cost");
            }
        });
    }};

const mdux::spec::Register schema{
    "The schema refuses a table no screen could have compiled",
    "evidence-unit",
    [] {
        return scenario("medui-table-schema", [](mdux::spec::Checks& checks) {
            checks.expect(ms::tableShaped(table) && ms::tableFits(table, bounds), "the fixture is well formed");
            ms::TableSpec wide = table;
            wide.rowsPerPage   = 11;
            ms::TableSpec uneven = table;
            uneven.columnKeys    = std::span{headers}.first(2);
            ms::TableSpec silent = table;
            silent.stateKeys     = {};
            ms::TableSpec tall   = table;
            tall.maxRows         = ms::maxTableRows + 1;
            ms::TableSpec unshaped    = table;
            unshaped.templatePatterns = {};
            checks.expect(!ms::tableShaped(unshaped), "a numeric column needs its compiled rendering");
            ms::TableSpec listed = table;
            listed.kind          = ms::TableKind::List;
            for (const ms::TableSpec& spec : {wide, uneven, silent, tall, listed}) {
                checks.expect(!ms::tableShaped(spec), "a malformed table is refused");
            }
            checks.expect(!ms::tableFits(table, {.x = 0, .y = 0, .width = 3 * ms::tableCellMinWidth - 1, .height = 152}), "too narrow");
            checks.expect(!ms::tableFits(table, {.x = 0, .y = 0, .width = 360, .height = 5 * ms::tableRowHeight}), "too short for four rows");
            for (const ms::CellKind kind : {ms::CellKind::Text, ms::CellKind::Numeric, ms::CellKind::State}) {
                checks.expect(ms::cellKindFromWire(ms::toWire(kind)) == kind, "a cell kind reads back");
            }
            checks.expect(!ms::cellKindFromWire("Image").has_value(), "the cell kinds are closed");
        });
    }};

}  // namespace
