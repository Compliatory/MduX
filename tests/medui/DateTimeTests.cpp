// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for date and time entry at run time (#489): what a binding refuses, what a step does,
//       where a month's days stand and which field a press asks to change.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-055 Date and time entry resolved per locale
// LLM: The two locales of the fixture order the same fields differently on purpose: a press at one point
//      must name the field that locale drew there, never a fixed column.

import std;
import speclab;
import mdux.core.result;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<ms::DateLocale, 2> locales{
    ms::DateLocale{.locale = "en-US", .firstWeekday = 6, .order = {ms::DateField::Month, ms::DateField::Day, ms::DateField::Year}},
    ms::DateLocale{.locale = "fr-FR", .firstWeekday = 0, .order = {ms::DateField::Day, ms::DateField::Month, ms::DateField::Year}}};

constexpr ms::DateTimeSpec spec(ms::DateTimeKind kind) {
    return ms::DateTimeSpec{.kind        = kind,
                            .requirement = "REQ-DT",
                            .source      = "DATE",
                            .colorToken  = "Theme.Colors.Title",
                            .format      = kind == ms::DateTimeKind::DatePicker   ? ms::ClockFormat::DateFull
                                           : kind == ms::DateTimeKind::TimePicker ? ms::ClockFormat::TimeSeconds
                                                                                  : ms::ClockFormat::Unspecified,
                            .minDate     = kind == ms::DateTimeKind::TimePicker ? ms::CivilDate{} : ms::CivilDate{.year = 2026, .month = 11, .day = 15},
                            .maxDate     = kind == ms::DateTimeKind::TimePicker ? ms::CivilDate{} : ms::CivilDate{.year = 2028, .month = 3, .day = 1},
                            .stepMinutes = static_cast<std::uint8_t>(kind == ms::DateTimeKind::TimePicker ? 15 : 0),
                            .locales     = locales};
}

const std::array<ms::CompiledNode, 3> nodes{{
    {.id = "date", .bounds = {0, 0, 300, 200}, .payload = spec(ms::DateTimeKind::DatePicker)},
    {.id = "time", .bounds = {300, 0, 100, 200}, .payload = spec(ms::DateTimeKind::TimePicker)},
    {.id = "month", .bounds = {0, 200, 280, 192}, .payload = spec(ms::DateTimeKind::Calendar)},
}};

const ms::ScreenPackage screen{.id = "dates", .surfaceWidth = 400, .surfaceHeight = 400, .approvedTextPackages = {}, .nodes = nodes};

[[nodiscard]] ms::DateTimeSlot dateSlot(std::string_view node, std::int64_t value) {
    const auto* held = std::get_if<ms::DateTimeSpec>(&screen.find(node)->payload);
    const auto  slot = ms::dateTimeSlot(*held, node, value);
    speclab::core::Assertions::require(slot.has_value(), "the fixture value is one the control holds");
    return *slot;
}

[[nodiscard]] std::optional<std::int64_t> stepped(std::string_view node, std::int64_t value, std::size_t part) {
    const auto* held = std::get_if<ms::DateTimeSpec>(&screen.find(node)->payload);
    const auto  next = ms::dateTimeStepped(*held, dateSlot(node, value), part);
    if (!next.has_value()) {
        return std::nullopt;
    }
    return held->kind == ms::DateTimeKind::TimePicker ? next->hour * 100 + next->minute : ms::encodeDate(next->date);
}

const mdux::spec::Register refusedValues{
    "A date that does not exist or lies outside the range, and a time off the minute grid, are refused (#489)", "evidence-unit", [] {
        return speclab::Test("medui-date-refusals")
            .Given("a date picker, a time picker stepping by quarter hours and a calendar", [] {})
            .When("values are bound", [] {})
            .Then("only values the control can hold are accepted, and none is clamped", [] {
                mdux::spec::Checks checks;
                const auto         accepts = [](std::string_view node, ms::DateTimeSlot slot) {
                    slot.nodeId = node;
                    const std::array<ms::DateTimeSlot, 1> slots{slot};
                    return ms::DateTimeBinding::create(screen, slots, "en-US").has_value();
                };
                ms::DateTimeSlot good = dateSlot("date", 20270228);
                checks.expect(accepts("date", good), "a date inside the range");
                ms::DateTimeSlot never = good;
                never.date             = {.year = 2027, .month = 2, .day = 30};
                checks.expect(!accepts("date", never), "30 February");
                ms::DateTimeSlot late = good;
                late.date             = {.year = 2028, .month = 3, .day = 2};
                checks.expect(!accepts("date", late), "a day after max_date");
                ms::DateTimeSlot early = good;
                early.date             = {.year = 2026, .month = 11, .day = 14};
                checks.expect(!accepts("date", early), "a day before min_date");
                ms::DateTimeSlot minutes = dateSlot("time", 1430);
                minutes.minute           = 31;
                checks.expect(!accepts("time", minutes), "a minute off the grid");
                ms::DateTimeSlot month = dateSlot("month", 20261120);
                month.shown            = {.year = 2028, .month = 4, .day = 1};
                checks.expect(!accepts("month", month), "a month with no day in the range");
                checks.expect(!accepts("absent", good), "a node the screen lacks");
                const std::array<ms::DateTimeSlot, 2> twice{good, good};
                checks.expect(!ms::DateTimeBinding::create(screen, twice, "en-US").has_value(), "two slots for one node");
                const std::array<ms::DateTimeSlot, 1> one{good};
                checks.expect(!ms::DateTimeBinding::create(screen, one, "de-DE").has_value(), "a locale the control holds no conventions for");
                const auto* picker = std::get_if<ms::DateTimeSpec>(&nodes[0].payload);
                checks.expect(!ms::dateTimeSlot(*picker, "date", 20270230).has_value(), "and the host's number for 30 February names no slot");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register steppingRefusals{
    "One step changes one field: nothing carries, wraps or is clamped at either end of the range (#489)", "evidence-unit", [] {
        return speclab::Test("medui-date-stepping")
            .Given("values at the ends of a field and of the range", [] {})
            .When("each is stepped", [] {})
            .Then("a step that would leave the range or name no day is refused", [] {
                mdux::spec::Checks checks;
                using ms::DateField;
                const auto up   = [](DateField field) { return ms::pickerPart(field, true); };
                const auto down = [](DateField field) { return ms::pickerPart(field, false); };
                checks.expect(stepped("date", 20261231, up(DateField::Day)) == std::nullopt, "no thirty-second of December");
                checks.expect(stepped("date", 20261231, up(DateField::Month)) == std::nullopt, "December does not carry into January");
                checks.expect(stepped("date", 20261231, up(DateField::Year)) == 20271231, "the year keeps the month and the day");
                checks.expect(stepped("date", 20270131, up(DateField::Month)) == std::nullopt, "31 February is not made 28");
                checks.expect(stepped("date", 20280229, down(DateField::Year)) == std::nullopt, "29 February has no counterpart the year before");
                checks.expect(stepped("date", 20261115, down(DateField::Day)) == std::nullopt, "refused at min_date");
                checks.expect(stepped("date", 20280301, up(DateField::Day)) == std::nullopt, "refused at max_date");
                checks.expect(stepped("time", 2345, up(DateField::Hour)) == std::nullopt, "no wrap past 23 hours");
                checks.expect(stepped("time", 2345, up(DateField::Minute)) == std::nullopt, "minutes carry nothing into the hour");
                checks.expect(stepped("time", 2345, down(DateField::Minute)) == 2330, "a step is the declared quarter hour");
                const auto* held = std::get_if<ms::DateTimeSpec>(&nodes[2].payload);
                checks.expect(!ms::dateTimeStepped(*held, dateSlot("month", 20261120), ms::calendarBack).has_value(), "no month before the range's first");
                const auto next = ms::dateTimeStepped(*held, dateSlot("month", 20261120), ms::calendarForward);
                checks.expect(next.has_value() && next->shown == ms::CivilDate{.year = 2026, .month = 12, .day = 1} && ms::encodeDate(next->date) == 20261120,
                              "turning the month changes the month shown and not the date held");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register monthViewAndPress{
    "A month starts on the locale's first day of week and a press names the field that locale drew there (#489)", "evidence-unit", [] {
        return speclab::Test("medui-date-locale-order")
            .Given("an en-US locale (Sunday, month first) and a fr-FR one (Monday, day first)", [] {})
            .When("days are placed and one point is pressed in each", [] {})
            .Then("the days stand in the locale's columns and the press asks for the locale's field", [] {
                mdux::spec::Checks   checks;
                const ms::CivilDate  december{.year = 2026, .month = 12, .day = 1};  // a Tuesday
                checks.expect(ms::calendarDay(december, 0, 1) == 1 && ms::calendarDay(december, 0, 0) == 0, "second column of a week starting Monday");
                checks.expect(ms::calendarDay(december, 6, 2) == 1 && ms::calendarDay(december, 6, 1) == 0, "third column of a week starting Sunday");
                checks.expect(ms::calendarDay(december, 0, 31) == 31 && ms::calendarDay(december, 0, 32) == 0, "and no day past the month's end");

                const std::array<ms::DateTimeSlot, 2> slots{dateSlot("date", 20270105), dateSlot("month", 20261201)};
                const ms::NodeRect                    first = ms::pickerButton(ms::DateTimeKind::DatePicker, nodes[0].bounds, 0, true);
                for (const auto& [locale, field] : {std::pair{std::string_view{"en-US"}, ms::DateField::Month},
                                                    std::pair{std::string_view{"fr-FR"}, ms::DateField::Day}}) {
                    const auto bound = ms::DateTimeBinding::create(screen, slots, locale);
                    speclab::core::Assertions::require(bound.has_value(), "the slots bind");
                    const auto press = ms::resolvePress(screen, first.x + 4, first.y + 4, ms::LockBinding::unbound(screen), {}, {}, {}, *bound);
                    checks.expect(press.has_value() && press->has_value() && (*press)->option == 1
                                      && (*press)->value == static_cast<std::int64_t>(ms::pickerPart(field, true)) && (*press)->requirement == "REQ-DT",
                                  std::format("the first column's button steps the locale's field in {}", locale));
                    const ms::NodeRect day = ms::calendarPart(nodes[2].bounds, ms::calendarFirstDayPart + 8);
                    const auto         chosen = ms::resolvePress(screen, day.x + 4, day.y + 4, ms::LockBinding::unbound(screen), {}, {}, {}, *bound);
                    const std::int64_t wanted = locale == "en-US" ? 20261207 : 20261208;
                    checks.expect(chosen.has_value() && chosen->has_value() && (*chosen)->value == wanted,
                                  std::format("the same cell is another day in {}", locale));
                }
                std::array<ms::DateTimeSlot, 1> moving{dateSlot("date", 20270105)};
                const auto                      held = ms::DateTimeBinding::create(screen, moving, "en-US");
                speclab::core::Assertions::require(held.has_value(), "the slot binds");
                moving[0].nodeId       = "month";
                const auto retargeted  = ms::resolvePress(screen, first.x + 4, first.y + 4, ms::LockBinding::unbound(screen), {}, {}, {}, *held);
                checks.expect(!retargeted.has_value() && retargeted.error() == ms::ScreenError::SlotRetargeted,
                              "a slot moved to another control after binding resolves no press");
                const auto unbound = ms::resolvePress(screen, first.x + 4, first.y + 4, ms::LockBinding::unbound(screen));
                checks.expect(unbound.has_value() && !unbound->has_value(), "a control nobody bound is not pressed: no value is taken from a clock");
                checks.raise();
            })
            .Execute();
    }};

}  // namespace
