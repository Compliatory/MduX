// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-06
//
// MduX — mdux.tools.medui.grammar
// Role: Implementation of the machine-readable `.medui` contract and `--explain`.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/GrammarTests.cpp and docs/medui/grammar.json first. Every section must be read off a compiler
//      table; a hand-written list drifts and docs-lint then fails the build.

module;

module mdux.tools.medui.grammar;

import std;
import mdux.evidence.json;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.lexer;
import mdux.tools.medui.semantic;

namespace mdux::tools::medui {

namespace {

namespace json = mdux::evidence::json;

/// Sets one member or fails loudly.
///
/// A refusal means a duplicate key or a key this module built wrong, both of which are defects here
/// rather than anything a caller did - and a document silently missing a section is the one outcome
/// a contract must not have.
void put(json::Value& object, std::string key, json::Value value) {
    if (auto set = object.set(key, std::move(value)); !set.has_value()) {
        throw std::logic_error(std::format("the grammar document could not take member '{}'", key));
    }
}

[[nodiscard]] json::Value text(std::string_view value) {
    return json::Value::string(std::string{value});
}

/**
 * @brief Every member of a `std::uint8_t`-backed enumeration that `name` gives a spelling to.
 *
 * The enumerators are found by scanning the underlying value range rather than by listing them, and
 * that is the whole mechanism by which this document cannot omit one. A hand-written list is a
 * second place to remember, and an emitter that forgot an entry would publish a lexicon missing a
 * token while every test that counted the list went on passing.
 *
 * What makes the scan safe is that each `name` below is a switch with **no default**, so `-Wswitch`
 * under `-Werror` makes adding an enumerator a build failure until that switch handles it - and once
 * it does, this picks the new member up with no further edit. Casting an out-of-range value to a
 * scoped enumeration with a fixed underlying type is well defined, which is what lets the scan ask
 * the question at all.
 *
 * A member the spelling function deliberately leaves empty is skipped, which is how `Unspecified`
 * stays out of the closed named-value sets: it is the aggregate default a compiled screen may never
 * carry, not a spelling an author can write.
 */
template <typename Enum, typename Name>
[[nodiscard]] std::vector<Enum> members(Name name) {
    static_assert(std::is_same_v<std::underlying_type_t<Enum>, std::uint8_t>, "the scan is over a uint8_t range");
    std::vector<Enum> found;
    for (std::uint32_t value = 0; value <= std::numeric_limits<std::uint8_t>::max(); ++value) {
        const auto candidate = static_cast<Enum>(value);
        if (!name(candidate).empty()) {
            found.push_back(candidate);
        }
    }
    return found;
}

[[nodiscard]] std::string_view tokenName(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Identifier:
            return "Identifier";
        case TokenKind::Number:
            return "Number";
        case TokenKind::String:
            return "String";
        case TokenKind::At:
            return "At";
        case TokenKind::LBrace:
            return "LBrace";
        case TokenKind::RBrace:
            return "RBrace";
        case TokenKind::LParen:
            return "LParen";
        case TokenKind::RParen:
            return "RParen";
        case TokenKind::LBracket:
            return "LBracket";
        case TokenKind::RBracket:
            return "RBracket";
        case TokenKind::Colon:
            return "Colon";
        case TokenKind::Semicolon:
            return "Semicolon";
        case TokenKind::Comma:
            return "Comma";
        case TokenKind::Dot:
            return "Dot";
        case TokenKind::EndOfFile:
            return "EndOfFile";
    }
    // Named rather than defaulted, so a token added to the lexer is a warning at this switch rather
    // than an unnamed entry in a document an agent is entitled to trust.
    return {};
}

[[nodiscard]] std::string_view domainName(FieldDomain domain) noexcept {
    switch (domain) {
        case FieldDomain::Identifier:
            return "Identifier";
        case FieldDomain::Size:
            return "Size";
        case FieldDomain::Point:
            return "Point";
        case FieldDomain::String:
            return "String";
        case FieldDomain::TextKey:
            return "TextKey";
        case FieldDomain::TextKeyList:
            return "TextKeyList";
        case FieldDomain::ScreenRefList:
            return "ScreenRefList";
        case FieldDomain::ColorToken:
            return "ColorToken";
        case FieldDomain::ColorTokenList:
            return "ColorTokenList";
        case FieldDomain::ImageRef:
            return "ImageRef";
        case FieldDomain::Number:
            return "Number";
        case FieldDomain::ClockFormatName:
            return "ClockFormatName";
        case FieldDomain::DurationFormatName:
            return "DurationFormatName";
        case FieldDomain::DeviceStatusName:
            return "DeviceStatusName";
        case FieldDomain::IconRefList:
            return "IconRefList";
        case FieldDomain::PatientFieldList:
            return "PatientFieldList";
        case FieldDomain::SystemEventName:
            return "SystemEventName";
        case FieldDomain::AlignName:
            return "AlignName";
        case FieldDomain::DistributeName:
            return "DistributeName";
        case FieldDomain::VerticalAlignName:
            return "VerticalAlignName";
        case FieldDomain::OverflowName:
            return "OverflowName";
        case FieldDomain::OrientationName:
            return "OrientationName";
        case FieldDomain::IconRef:
            return "IconRef";
        case FieldDomain::UnitRef:
            return "UnitRef";
        case FieldDomain::Quantity:
            return "Quantity";
        case FieldDomain::WrapName:
            return "WrapName";
        case FieldDomain::TypographyToken:
            return "TypographyToken";
        case FieldDomain::SelectionName:
            return "SelectionName";
        case FieldDomain::LabelPlacementName:
            return "LabelPlacementName";
        case FieldDomain::RepeatName:
            return "RepeatName";
        case FieldDomain::Duration:
            return "Duration";
        case FieldDomain::NavigationName:
            return "NavigationName";
        case FieldDomain::DialogButtonsName:
            return "DialogButtonsName";
        case FieldDomain::DrawerEdgeName:
            return "DrawerEdgeName";
        case FieldDomain::ConfirmModeName:
            return "ConfirmModeName";
        case FieldDomain::LockModeName:
            return "LockModeName";
        case FieldDomain::UnlockGestureName:
            return "UnlockGestureName";
        case FieldDomain::QuantityConfirmName:
            return "QuantityConfirmName";
        case FieldDomain::TransitionName:
            return "TransitionName";
        case FieldDomain::EasingName:
            return "EasingName";
        case FieldDomain::ZoneList:
            return "ZoneList";
        case FieldDomain::RegionList:
            return "RegionList";
        case FieldDomain::Degrees:
            return "Degrees";
        case FieldDomain::ScaleShapeName:
            return "ScaleShapeName";
        case FieldDomain::ScaleLabelsName:
            return "ScaleLabelsName";
        case FieldDomain::ChartGridName:
            return "ChartGridName";
        case FieldDomain::WaveformGridName:
            return "WaveformGridName";
        case FieldDomain::CellKindName:
            return "CellKindName";
        case FieldDomain::CellKindList:
            return "CellKindList";
        case FieldDomain::StringList:
            return "StringList";
        case FieldDomain::QrCorrectionName:
            return "QrCorrectionName";
        case FieldDomain::SymbologyName:
            return "SymbologyName";
        case FieldDomain::KeyboardRef:
            return "KeyboardRef";
        case FieldDomain::KeypadKeysName:
            return "KeypadKeysName";
        case FieldDomain::MaskName:
            return "MaskName";
        case FieldDomain::DateLiteral:
            return "DateLiteral";
        case FieldDomain::StrokeToken:
            return "StrokeToken";
    }
    return {};
}

/// The written form of a domain, which is what an author has to produce.
///
/// Deliberately *not* `Semantic.cpp`'s `describe()`, which collapses both closed-set domains to "a
/// named value" - right in a diagnostic, where the following sentence names the members, and wrong
/// here, where a consumer is reading the domain on its own.
[[nodiscard]] std::string_view domainForm(FieldDomain domain) noexcept {
    switch (domain) {
        case FieldDomain::Identifier:
            return "an unquoted name";
        case FieldDomain::Size:
            return "Npx or Fill";
        case FieldDomain::Point:
            return "Xpx, Ypx";
        case FieldDomain::String:
            return "a quoted string";
        case FieldDomain::TextKey:
            return "t(\"STR-KEY\")";
        case FieldDomain::TextKeyList:
            return "a non-empty list of t(\"STR-KEY\") values";
        case FieldDomain::ScreenRefList:
            return "a non-empty list of screen(\"SCREEN-ID\") values, one per item";
        case FieldDomain::ColorToken:
            return "Theme.Colors.<Token>";
        case FieldDomain::ColorTokenList:
            return "a non-empty list of Theme.Colors.<Token> values";
        case FieldDomain::ImageRef:
            return "img(\"ID\")";
        case FieldDomain::Number:
            return "a positive integer";
        case FieldDomain::ClockFormatName:
            return "a member of namedValues.format";
        case FieldDomain::DurationFormatName:
            return "a member of namedValues.duration_format";
        case FieldDomain::DeviceStatusName:
            return "a member of namedValues.device_status";
        case FieldDomain::IconRefList:
            return "a non-empty list of icon(\"ID\") values, one per state";
        case FieldDomain::PatientFieldList:
            return "a non-empty list of members of namedValues.patient_field: Name and at least one other";
        case FieldDomain::SystemEventName:
            return "a member of namedValues.on_press";
        case FieldDomain::AlignName:
            return "a member of namedValues.align";
        case FieldDomain::DistributeName:
            return "a member of namedValues.distribute";
        case FieldDomain::VerticalAlignName:
            return "a member of namedValues.valign";
        case FieldDomain::OverflowName:
            return "a member of namedValues.overflow";
        case FieldDomain::OrientationName:
            return "a member of namedValues.orientation";
        case FieldDomain::IconRef:
            return "icon(\"ID\"), a symbol of an approved symbol package";
        case FieldDomain::UnitRef:
            return "unit(\"ID\"), a unit of the recipe's baked unit table";
        case FieldDomain::Quantity:
            return "an integer or decimal literal, optionally signed, at most ten digits";
        case FieldDomain::WrapName:
            return "a member of namedValues.wrap";
        case FieldDomain::TypographyToken:
            return "Theme.Typography.<Role>, a token of themeFamilies.typography";
        case FieldDomain::SelectionName:
            return "a member of namedValues.selection";
        case FieldDomain::QrCorrectionName:
            return "a member of namedValues.error_correction";
        case FieldDomain::SymbologyName:
            return "a member of namedValues.symbology";
        case FieldDomain::KeyboardRef:
            return "kbd(\"ID\"), a layout the recipe lists for every approved locale";
        case FieldDomain::KeypadKeysName:
            return "a member of namedValues.keys";
        case FieldDomain::MaskName:
            return "a member of namedValues.mask";
        case FieldDomain::DateLiteral:
            return "YYYY-MM-DD, a day of the proleptic Gregorian calendar";
        case FieldDomain::StrokeToken:
            return "Theme.Stroke.<Token>, a token of themeFamilies.stroke";
        case FieldDomain::LabelPlacementName:
            return "a member of namedValues.label_placement";
        case FieldDomain::RepeatName:
            return "a member of namedValues.repeat";
        case FieldDomain::NavigationName:
            return "screen(\"ID\"), or a member of namedValues.navigate";
        case FieldDomain::DialogButtonsName:
            return "a member of namedValues.buttons";
        case FieldDomain::DrawerEdgeName:
            return "a member of namedValues.edge";
        case FieldDomain::ConfirmModeName:
            return "a member of namedValues.mode";
        case FieldDomain::LockModeName:
            return "a member of namedValues.lock_mode";
        case FieldDomain::UnlockGestureName:
            return "a member of namedValues.unlock_gesture";
        case FieldDomain::QuantityConfirmName:
            return "a member of namedValues.confirm";
        case FieldDomain::TransitionName:
            return "a member of namedValues.transition";
        case FieldDomain::EasingName:
            return "a member of namedValues.easing";
        case FieldDomain::Duration:
            return "N ms, N s, N min or N h, with N a positive integer";
        case FieldDomain::ZoneList:
            return "a non-empty list of zone(LOW, HIGH, Theme.Colors.<Token>), disjoint half-open intervals";
        case FieldDomain::RegionList:
            return "a non-empty list of at most 16 region(\"ID\", Xpx, Ypx, Wpx, Hpx, \"REQUIREMENT\"): distinct IDs, rectangles in pixels of the image, "
                   "at least 32px each way, inside it and sharing no pixel";
        case FieldDomain::Degrees:
            return "a whole number of degrees, clockwise from the positive x axis";
        case FieldDomain::ScaleShapeName:
            return "a member of namedValues.shape";
        case FieldDomain::ScaleLabelsName:
            return "a member of namedValues.labels";
        case FieldDomain::ChartGridName:
            return "a member of namedValues.grid";
        case FieldDomain::WaveformGridName:
            return "a member of namedValues.waveform_grid";
        case FieldDomain::CellKindName:
            return "a member of namedValues.cell_kind";
        case FieldDomain::CellKindList:
            return "a non-empty list of members of namedValues.cell_kind, one per column";
        case FieldDomain::StringList:
            return "a non-empty list of quoted strings";
    }
    return {};
}

/// One written production, with the sources that hold it to the parser.
struct Production {
    std::string_view                                   name;
    std::string_view                                   rule;
    std::string_view                                   note;
    std::span<const std::string_view>                  accepts;
    std::span<const std::pair<std::string_view, Code>> rejects;
};

// The sources below are whole screens rather than fragments, because the parser's entry point is a
// screen and an example an agent cannot paste into a file is an example that has been simplified
// into something else. They are minimal: nothing in one is there that the production does not need.

constexpr std::string_view screenAccept = "Screen Minimal {\n"
                                          "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                          "}\n";

constexpr std::string_view screenNoBrace = "Screen Minimal\n";

constexpr std::array                                       screenAccepts{screenAccept};
constexpr std::array<std::pair<std::string_view, Code>, 1> screenRejects{{{screenNoBrace, Code::UnexpectedToken}}};

constexpr std::string_view surfaceAccept = "Screen Sized {\n"
                                           "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                           "    surface: 1280px, 720px;\n"
                                           "}\n";

constexpr std::string_view surfaceBadUnit = "Screen Sized {\n"
                                            "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                            "    surface: 1280pt, 720px;\n"
                                            "}\n";

constexpr std::array                                       surfaceAccepts{surfaceAccept};
constexpr std::array<std::pair<std::string_view, Code>, 1> surfaceRejects{{{surfaceBadUnit, Code::UnexpectedToken}}};

constexpr std::string_view focusAccept = "Screen Ordered {\n"
                                         "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                         "    focus_order: [[first, second], [third]];\n"
                                         "    initial_focus: first;\n"
                                         "}\n";

constexpr std::string_view focusNoColon = "Screen Ordered {\n"
                                          "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                          "    focus_order [first];\n"
                                          "}\n";

constexpr std::array                                       focusAccepts{focusAccept};
constexpr std::array<std::pair<std::string_view, Code>, 1> focusRejects{{{focusNoColon, Code::UnexpectedToken}}};

constexpr std::string_view componentAccept = "Screen WithLabel {\n"
                                             "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                             "    Label {\n"
                                             "        id: title;\n"
                                             "        width: 120px;\n"
                                             "        height: 20px;\n"
                                             "        text: t(\"STR-TITLE\");\n"
                                             "        color: Theme.Colors.Title;\n"
                                             "    }\n"
                                             "}\n";

constexpr std::string_view componentUnknown = "Screen WithLabel {\n"
                                              "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                              "    Gauge {\n"
                                              "        id: dial;\n"
                                              "    }\n"
                                              "}\n";

constexpr std::string_view componentMissingField = "Screen WithLabel {\n"
                                                   "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                                   "    Label {\n"
                                                   "        id: title;\n"
                                                   "        width: 120px;\n"
                                                   "        height: 20px;\n"
                                                   "        color: Theme.Colors.Title;\n"
                                                   "    }\n"
                                                   "}\n";

constexpr std::array                                       componentAccepts{componentAccept};
constexpr std::array<std::pair<std::string_view, Code>, 2> componentRejects{
    {{componentUnknown, Code::UnknownComponent}, {componentMissingField, Code::MissingRequiredField}}
};

constexpr std::string_view rowAccept = "Screen Banded {\n"
                                       "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                       "    Row {\n"
                                       "        id: topbar;\n"
                                       "        height: 72px;\n"
                                       "        Label {\n"
                                       "            id: title;\n"
                                       "            width: 120px;\n"
                                       "            height: 20px;\n"
                                       "            text: t(\"STR-TITLE\");\n"
                                       "            color: Theme.Colors.Title;\n"
                                       "        }\n"
                                       "    }\n"
                                       "}\n";

constexpr std::string_view rowNested = "Screen Banded {\n"
                                       "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                       "    Row {\n"
                                       "        id: topbar;\n"
                                       "        height: 72px;\n"
                                       "        Row {\n"
                                       "            id: inner;\n"
                                       "            height: 20px;\n"
                                       "        }\n"
                                       "    }\n"
                                       "}\n";

constexpr std::array                                       rowAccepts{rowAccept};
constexpr std::array<std::pair<std::string_view, Code>, 1> rowRejects{{{rowNested, Code::NestedRow}}};

constexpr std::string_view containerAccept = "Screen Nested {\n"
                                             "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                             "    Column {\n"
                                             "        id: panel;\n"
                                             "        width: Fill;\n"
                                             "        height: 200px;\n"
                                             "        spacing: 4px;\n"
                                             "        align: Center;\n"
                                             "        Grid {\n"
                                             "            id: tiles;\n"
                                             "            width: Fill;\n"
                                             "            height: 100px;\n"
                                             "            columns: 2;\n"
                                             "            Label {\n"
                                             "                id: first;\n"
                                             "                width: Fill;\n"
                                             "                height: Fill;\n"
                                             "                text: t(\"STR-LABEL\");\n"
                                             "                color: Theme.Colors.Title;\n"
                                             "            }\n"
                                             "        }\n"
                                             "    }\n"
                                             "}\n";

// Row inside a Column inside a Row: the pinned rule is about any Row under a Row, not only a child.
constexpr std::string_view containerRowUnderRow = "Screen Nested {\n"
                                                  "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                                  "    Row {\n"
                                                  "        id: outer;\n"
                                                  "        height: 72px;\n"
                                                  "        Column {\n"
                                                  "            id: middle;\n"
                                                  "            width: 100px;\n"
                                                  "            height: 40px;\n"
                                                  "            Row {\n"
                                                  "                id: inner;\n"
                                                  "                height: 20px;\n"
                                                  "            }\n"
                                                  "        }\n"
                                                  "    }\n"
                                                  "}\n";

constexpr std::string_view containerTooDeep = "Screen Nested {\n"
                                              "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                              "    Column { id: a; width: Fill; height: 90px;\n"
                                              "     Column { id: b; width: Fill; height: 80px;\n"
                                              "      Column { id: c; width: Fill; height: 70px;\n"
                                              "       Column { id: d; width: Fill; height: 60px;\n"
                                              "        Column { id: e; width: Fill; height: 50px; }\n"
                                              "       }\n"
                                              "      }\n"
                                              "     }\n"
                                              "    }\n"
                                              "}\n";

constexpr std::array                                       containerAccepts{containerAccept};
constexpr std::array<std::pair<std::string_view, Code>, 2> containerRejects{
    {{containerRowUnderRow, Code::NestedRow}, {containerTooDeep, Code::UnexpectedToken}}};

constexpr std::string_view annotationAccept = "Screen Traced {\n"
                                              "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                              "    @safety_critical(cv_check: [Bounds, ColorHash])\n"
                                              "    NumericDisplay {\n"
                                              "        id: pressure;\n"
                                              "        width: 200px;\n"
                                              "        height: 60px;\n"
                                              "        requirement: \"REQ-1\";\n"
                                              "        template: \"TPL-1\";\n"
                                              "        source: \"PRESSURE\";\n"
                                              "        color: Theme.Colors.ScoreDigits;\n"
                                              "    }\n"
                                              "}\n";

constexpr std::string_view annotationUntraced = "Screen Traced {\n"
                                                "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                                "    @safety_critical(cv_check: [Bounds])\n"
                                                "    Label {\n"
                                                "        id: title;\n"
                                                "        width: 120px;\n"
                                                "        height: 20px;\n"
                                                "        text: t(\"STR-TITLE\");\n"
                                                "        color: Theme.Colors.Title;\n"
                                                "    }\n"
                                                "}\n";

constexpr std::string_view rolesAccept = "Screen Gated {\n"
                                         "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                         "    @roles(service, calibration)\n"
                                         "    Button {\n"
                                         "        id: calibrate;\n"
                                         "        width: 200px;\n"
                                         "        height: 60px;\n"
                                         "        label: t(\"STR-CAL\");\n"
                                         "        source: \"ui.calibrate\";\n"
                                         "        requirement: \"REQ-1\";\n"
                                         "        color: Theme.Colors.PrimaryAction;\n"
                                         "    }\n"
                                         "}\n";

constexpr std::string_view rolesEmpty = "Screen Gated {\n"
                                        "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                        "    @roles()\n"
                                        "    Button {\n"
                                        "        id: calibrate;\n"
                                        "        width: 200px;\n"
                                        "        height: 60px;\n"
                                        "        label: t(\"STR-CAL\");\n"
                                        "        requirement: \"REQ-1\";\n"
                                        "        color: Theme.Colors.PrimaryAction;\n"
                                        "    }\n"
                                        "}\n";

constexpr std::string_view rolesTwice = "Screen Gated {\n"
                                        "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                        "    @roles(service, service)\n"
                                        "    Button {\n"
                                        "        id: calibrate;\n"
                                        "        width: 200px;\n"
                                        "        height: 60px;\n"
                                        "        label: t(\"STR-CAL\");\n"
                                        "        requirement: \"REQ-1\";\n"
                                        "        color: Theme.Colors.PrimaryAction;\n"
                                        "    }\n"
                                        "}\n";

constexpr std::string_view rolesOnCritical = "Screen Gated {\n"
                                             "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                             "    @roles(service)\n"
                                             "    CriticalButton {\n"
                                             "        id: halt;\n"
                                             "        width: 200px;\n"
                                             "        height: 60px;\n"
                                             "        label: t(\"STR-HALT\");\n"
                                             "        color: Theme.Colors.PrimaryAction;\n"
                                             "        on_press: TriggerHalt;\n"
                                             "        requirement: \"REQ-HALT\";\n"
                                             "    }\n"
                                             "}\n";

constexpr std::array                                       annotationAccepts{annotationAccept, rolesAccept};
constexpr std::array<std::pair<std::string_view, Code>, 4> annotationRejects{{{annotationUntraced, Code::SafetyCriticalWithoutRequirement},
                                                                              {rolesEmpty, Code::RoleListEmpty},
                                                                              {rolesTwice, Code::DuplicateRole},
                                                                              {rolesOnCritical, Code::RoleGateNotAdmitted}}};

constexpr std::string_view valueAccept = "Screen Values {\n"
                                         "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                         "    surface: 400px, 200px;\n"
                                         "    Clock {\n"
                                         "        id: wall;\n"
                                         "        width: 120px;\n"
                                         "        height: 20px;\n"
                                         "        position: 0px, 0px;\n"
                                         "        format: TimeSeconds;\n"
                                         "    }\n"
                                         "}\n";

constexpr std::string_view valueHardcoded = "Screen Values {\n"
                                            "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                            "    Label {\n"
                                            "        id: title;\n"
                                            "        width: 120px;\n"
                                            "        height: 20px;\n"
                                            "        text: \"Endoscope Monitor\";\n"
                                            "        color: Theme.Colors.Title;\n"
                                            "    }\n"
                                            "}\n";

constexpr std::string_view valueOutsideSet = "Screen Values {\n"
                                             "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                             "    Clock {\n"
                                             "        id: wall;\n"
                                             "        width: 120px;\n"
                                             "        height: 20px;\n"
                                             "        format: HH_MM;\n"
                                             "    }\n"
                                             "}\n";

constexpr std::array                                       valueAccepts{valueAccept};
constexpr std::array<std::pair<std::string_view, Code>, 2> valueRejects{
    {{valueHardcoded, Code::HardcodedString}, {valueOutsideSet, Code::NamedValueOutsideSet}}
};

constexpr std::string_view forbiddenSource = "Screen Scripted {\n"
                                             "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                             "    if (true) {\n"
                                             "    }\n"
                                             "}\n";

constexpr std::array<std::string_view, 0>                  forbiddenAccepts{};
constexpr std::array<std::pair<std::string_view, Code>, 1> forbiddenRejects{{{forbiddenSource, Code::ForbiddenConstruct}}};

// The forms the productions above and below refer to. One accepted screen each, minimal and
// self-contained: an agent reading `pixels` should not have to follow a cross-reference to see one.

constexpr std::string_view memberAccept = "Screen Members {\n"
                                          "    layout: Vertical { spacing: 8px; padding: 0px; }\n"
                                          "    surface: 400px, 200px;\n"
                                          "    Label {\n"
                                          "        id: title;\n"
                                          "        width: 120px;\n"
                                          "        height: 20px;\n"
                                          "        text: t(\"STR-TITLE\");\n"
                                          "        color: Theme.Colors.Title;\n"
                                          "    }\n"
                                          "}\n";

constexpr std::string_view layoutBadKind = "Screen Members {\n"
                                           "    layout: if { spacing: 0px; }\n"
                                           "}\n";

constexpr std::string_view fieldNoColon = "Screen Members {\n"
                                          "    layout: Vertical { spacing 0px; padding: 0px; }\n"
                                          "}\n";

constexpr std::string_view listAccept = "Screen Listed {\n"
                                        "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                        "    StatusIndicator {\n"
                                        "        id: state;\n"
                                        "        width: 100px;\n"
                                        "        height: 20px;\n"
                                        "        requirement: \"REQ-1\";\n"
                                        "        source: \"STATE\";\n"
                                        "        states: [t(\"STR-OK\"), t(\"STR-ALARM\")];\n"
                                        "        colors: [Theme.Colors.Nominal, Theme.Colors.Fault];\n"
                                        "    }\n"
                                        "}\n";

constexpr std::string_view imageAccept = "Screen Branded {\n"
                                         "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                         "    Image {\n"
                                         "        id: brand;\n"
                                         "        width: 240px;\n"
                                         "        height: 72px;\n"
                                         "        source: img(\"brand-mark\");\n"
                                         "    }\n"
                                         "}\n";

constexpr std::string_view rangeAccept = "Screen Ranged {\n"
                                         "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                         "    Stepper {\n"
                                         "        id: offset;\n"
                                         "        width: 240px;\n"
                                         "        height: 40px;\n"
                                         "        source: \"offset\";\n"
                                         "        requirement: \"SRS-1\";\n"
                                         "        min: -5.0;\n"
                                         "        max: 12.5;\n"
                                         "        step: 0.5;\n"
                                         "        unit: unit(\"mmHg\");\n"
                                         "        wrap: Stop;\n"
                                         "        color: Theme.Colors.Title;\n"
                                         "    }\n"
                                         "}\n";

constexpr std::string_view colorUnknown = "Screen Tinted {\n"
                                          "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                          "    Label {\n"
                                          "        id: title;\n"
                                          "        width: 120px;\n"
                                          "        height: 20px;\n"
                                          "        text: t(\"STR-TITLE\");\n"
                                          "        color: Theme.Colors.NotInTheTable;\n"
                                          "    }\n"
                                          "}\n";

// A child inside a component that is not a `Row`. The parser reads the component name as a field
// name and meets `{` where a `:` belongs, which is what makes nesting a Row-only shape rather than a
// general one.
constexpr std::string_view leafNested = "Screen Nested {\n"
                                        "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                        "    Label {\n"
                                        "        id: outer;\n"
                                        "        width: 120px;\n"
                                        "        height: 20px;\n"
                                        "        text: t(\"STR-TITLE\");\n"
                                        "        color: Theme.Colors.Title;\n"
                                        "        Label {\n"
                                        "            id: inner;\n"
                                        "            width: 10px;\n"
                                        "            height: 10px;\n"
                                        "            text: t(\"STR-TITLE\");\n"
                                        "            color: Theme.Colors.Title;\n"
                                        "        }\n"
                                        "    }\n"
                                        "}\n";

// An annotation argument terminated as though it were a field. It is not one: the parser reads an
// annotation's arguments unterminated, and the comma or the closing parenthesis is what ends them.
constexpr std::string_view annotationSemicolon = "Screen Traced {\n"
                                                 "    layout: Vertical { spacing: 0px; padding: 0px; }\n"
                                                 "    @safety_critical(cv_check: [Bounds, ColorHash];)\n"
                                                 "    NumericDisplay {\n"
                                                 "        id: pressure;\n"
                                                 "        width: 200px;\n"
                                                 "        height: 60px;\n"
                                                 "        requirement: \"REQ-1\";\n"
                                                 "        template: \"TPL-1\";\n"
                                                 "        source: \"PRESSURE\";\n"
                                                 "        color: Theme.Colors.ScoreDigits;\n"
                                                 "    }\n"
                                                 "}\n";

constexpr std::array<std::pair<std::string_view, Code>, 1> leafRejects{{{leafNested, Code::UnexpectedToken}}};
constexpr std::array<std::pair<std::string_view, Code>, 1> annotationArgumentRejects{{{annotationSemicolon, Code::UnexpectedToken}}};

constexpr std::array memberAccepts{memberAccept};
constexpr std::array listAccepts{listAccept};
constexpr std::array imageAccepts{imageAccept};
constexpr std::array rangeAccepts{rangeAccept};

constexpr std::array<std::pair<std::string_view, Code>, 1> layoutRejects{{{layoutBadKind, Code::ForbiddenConstruct}}};
constexpr std::array<std::pair<std::string_view, Code>, 1> fieldRejects{{{fieldNoColon, Code::UnexpectedToken}}};
constexpr std::array<std::pair<std::string_view, Code>, 1> colorRejects{{{colorUnknown, Code::UnknownColorToken}}};
constexpr std::array<std::pair<std::string_view, Code>, 0> noRejects{};

constexpr std::array<Production, 24> productions{
    {{.name    = "screen",
      .rule    = "screen = { annotation } \"Screen\" identifier \"{\" { screen-member } \"}\" ;",
      .note    = "The whole file is one screen. Its name is CamelCase; the recipe records the pairing "
                 "with the lowercase artifact id rather than either being derived from the other. The one annotation "
                 "a screen takes is @patient_data, a local extension (ADR-082): such a screen has a PatientBanner.",
      .accepts = screenAccepts,
      .rejects = screenRejects},
     {.name    = "surface",
      .rule    = "surface = \"surface\" \":\" pixels \",\" pixels \";\" ;",
      .note    = "Optional. A file without one still parses and is still checked, but layout, overflow "
                 "and golden bounds are not - mdux-medui-check reports that as MDC002 rather than "
                 "passing quietly.",
      .accepts = surfaceAccepts,
      .rejects = surfaceRejects},
     {.name    = "focus",
      .rule    = "focus = ( \"focus_order\" | \"initial_focus\" ) \":\" value \";\" ;",
      .note    = "A local extension (ADR-060): `focus_order` lists every control the keyboard operates, "
                 "or non-empty groups of them, and `initial_focus` names one. The compiler checks both "
                 "against the compiled screen. Not part of the pinned contract.",
      .accepts = focusAccepts,
      .rejects = focusRejects},
     {.name    = "component",
      .rule    = "component = leaf-component | row | container ;",
      .note    = "Only a container takes children: Row, and the local extensions Column, Grid, "
                 "Overlay, Card, Tabs, Pager, Wizard and Dialog. Every other component is a leaf, which is why this is an alternation "
                 "rather than one recursive rule - a rule that let any component nest would "
                 "describe a language this parser rejects.",
      .accepts = componentAccepts,
      .rejects = componentRejects},
     {.name    = "row",
      .rule    = "row = \"Row\" \"{\" { field | row-child } \"}\" ;",
      .note    = "A horizontal group, flattened at compile time. Its children may be annotated; a Row "
                 "anywhere under a Row is refused rather than flattened, because the pinned "
                 "contract has no nested Row. A Row may hold a Column, Grid or Overlay.",
      .accepts = rowAccepts,
      .rejects = rowRejects},
     {.name    = "container",
      .rule    = "container = ( \"Column\" | \"Grid\" | \"Overlay\" ) \"{\" { field | row-child } \"}\" ;",
      .note    = "Local extensions (A2-DRAFT-A6), solved at compile time to absolute rectangles with "
                 "integer arithmetic: a Column stacks its children, a Grid places them in `columns` "
                 "equal cells, an Overlay places them over one box. A Card is a Column inside a drawn ground "
                 "with an optional title and border; Tabs, Pager and Wizard give each child, a Column, Grid, Overlay "
                 "or Card, one whole page. A Dialog also holds children, as a "
                 "Column between its title and its answers. They nest to four containers "
                 "deep, and `align`/`distribute`/`valign` take logical `Start`/`End`, never "
                 "left/right. Not part of the pinned contract, so never a conformance claim.",
      .accepts = containerAccepts,
      .rejects = containerRejects},
     {.name    = "annotation",
      .rule    = "annotation = \"@\" identifier [ \"(\" annotation-argument { \",\" annotation-argument } \")\" ] ;",
      .note    = "Precedes the node it annotates. @safety_critical(cv_check: [...]) is the one "
                 "annotation with a rule attached: the node it marks must carry a requirement. @roles(NAME, ...) is a "
                 "local extension (ADR-085): the roles of the recipe's closed set that may use a leaf control; it is "
                 "absent from every other role's screen.",
      .accepts = annotationAccepts,
      .rejects = annotationRejects},
     {.name    = "value",
      .rule    = "value = pixels | \"Fill\" | number | string | text-key | image-ref | color-token | "
                 "identifier | point | list | unit-ref | decimal ;",
      .note    = "Which forms a field admits is the field's domain rather than the grammar's - see "
                 "fieldDomains. Localizable text is always t(\"STR-KEY\"): a literal in such a field "
                 "is refused, because a screen carrying one locale's words is not locale-free.",
      .accepts = valueAccepts,
      .rejects = valueRejects},
     {.name    = "screen-member",
      .rule    = "screen-member = layout | surface | focus | node ;",
      .note    = "A screen's body is these four in any order. `layout`, `surface`, `focus_order` and "
                 "`initial_focus` may each appear once; everything else is a node.",
      .accepts = memberAccepts,
      .rejects = noRejects},
     {.name    = "layout",
      .rule    = "layout = \"layout\" \":\" identifier [ \"{\" { field } \"}\" ] [ \";\" ] ;",
      .note    = "The identifier is the layout kind - `Vertical` is the one the solver implements. "
                 "The block carries `spacing` and `padding`, both sizes.",
      .accepts = memberAccepts,
      .rejects = layoutRejects},
     {.name    = "node",
      .rule    = "node = { annotation } component ;",
      .note    = "Annotations precede the component they mark, and there may be more than one.",
      .accepts = memberAccepts,
      .rejects = noRejects},
     {.name    = "leaf-component",
      .rule    = "leaf-component = identifier \"{\" { field } \"}\" ;",
      .note    = "Every component but Row. The name must be one the dictionary carries and its fields "
                 "exactly the set that entry admits: every required one present, no unknown one. See "
                 "components. A child here is read as a field name, which is why nesting fails at the "
                 "brace rather than at the dictionary.",
      .accepts = componentAccepts,
      .rejects = leafRejects},
     {.name    = "row-child",
      .rule    = "row-child = { annotation } leaf-component ;",
      .note    = "What a Row may contain besides its own fields. Annotated, because a golden "
                 "reference on a child of a Row is a thing an author writes.",
      .accepts = rowAccepts,
      .rejects = noRejects},
     {.name    = "annotation-argument",
      .rule    = "annotation-argument = identifier \":\" value ;",
      .note    = "A field's shape **without** the terminating semicolon - the comma or the closing "
                 "parenthesis ends it. Writing one as a field is the mistake this form exists to "
                 "rule out.",
      .accepts = annotationAccepts,
      .rejects = annotationArgumentRejects},
     {.name    = "field",
      .rule    = "field = identifier \":\" value \";\" ;",
      .note    = "One property per line by convention, and the sibling implementation requires it - "
                 "it splits a component body on the first colon of each line. This parser is "
                 "token-based and would accept several on one line, so writing one per line is what "
                 "keeps a screen portable in both directions.",
      .accepts = memberAccepts,
      .rejects = fieldRejects},
     {.name    = "pixels",
      .rule    = "pixels = number \"px\" ;",
      .note    = "The only unit. `Fill` is the other size form and takes no number; there is no "
                 "percentage, em or point.",
      .accepts = memberAccepts,
      .rejects = surfaceRejects},
     {.name    = "point",
      .rule    = "point = pixels \",\" pixels ;",
      .note    = "What `position:` and `surface:` take. A lone `Npx` is a size; the comma is what "
                 "makes it a point.",
      .accepts = memberAccepts,
      .rejects = noRejects},
     {.name    = "list",
      .rule    = "list = \"[\" [ value { \",\" value } ] \"]\" ;",
      .note    = "Used by `states:` and `colors:` on a StatusIndicator, which must pair one to one, by `states:`, `icons:` and `colors:` on a DeviceStatus, by `states:` on a "
                 "Switch (off, on), by `messages:` on an AlarmBanner or AlarmList, by `fields:` on a PatientBanner and by `options:` on a RadioGroup, SegmentedControl, Dropdown, WheelPicker or OptionList.",
      .accepts = listAccepts,
      .rejects = noRejects},
     {.name    = "text-key",
      .rule    = "text-key = \"t\" \"(\" string \")\" ;",
      .note    = "The only way to write localizable text. A literal in such a field is refused, "
                 "because a compiled screen is locale-free and carries the key rather than the words.",
      .accepts = memberAccepts,
      .rejects = valueRejects},
     {.name    = "image-ref",
      .rule    = "image-ref = \"img\" \"(\" string \")\" ;",
      .note    = "Names a baked image package by id. The screen approves that package's identity and "
                 "intrinsic extent; no compressed bytes and no decoder reach a device.",
      .accepts = imageAccepts,
      .rejects = noRejects},
     {.name    = "unit-ref",
      .rule    = "unit-ref = \"unit\" \"(\" string \")\" ;",
      .note    = "Names a unit of the recipe's baked unit table (a local extension, ADR-038). The unit's symbol is written "
                 "into the control's rendering, so a value is never drawn without it.",
      .accepts = rangeAccepts,
      .rejects = noRejects},
     {.name    = "decimal",
      .rule    = "decimal = [ \"-\" ] number [ \".\" number ] ;",
      .note    = "A range bound or step (a local extension, ADR-038). Nothing separates the sign, the digits and the point, "
                 "and the number of fraction digits is part of the value.",
      .accepts = rangeAccepts,
      .rejects = noRejects},
     {.name    = "color-token",
      .rule    = "color-token = identifier { \".\" identifier } ;",
      .note    = "Written `Theme.Colors.<Token>`, and validated against the governed table rather "
                 "than against the shape - see themeTokens for the set. The parser keeps the dotted "
                 "path whole and unresolved; semantic analysis is what refuses an unknown one.",
      .accepts = memberAccepts,
      .rejects = colorRejects},
     {.name    = "forbidden",
      .rule    = "(* no production: loops, conditionals, recursion and scripting are absent *)",
      .note    = "Absent by design rather than unimplemented. A screen whose shape depends on data "
                 "is a screen whose worst case no compiler can measure, which is what every bound in "
                 "this language rests on.",
      .accepts = forbiddenAccepts,
      .rejects = forbiddenRejects}}
};

[[nodiscard]] json::Value tokenSection() {
    const std::vector<TokenKind> kinds = members<TokenKind>(tokenName);
    std::vector<json::Value>     rows;
    rows.reserve(kinds.size());
    for (const TokenKind kind : kinds) {
        json::Value row = json::Value::emptyObject();
        put(row, "name", text(tokenName(kind)));
        put(row, "description", text(describe(kind)));
        rows.push_back(std::move(row));
    }
    return json::Value::array(std::move(rows));
}

[[nodiscard]] json::Value domainSection() {
    const std::vector<FieldDomain> domains = members<FieldDomain>(domainName);
    std::vector<json::Value>       rows;
    rows.reserve(domains.size());
    for (const FieldDomain domain : domains) {
        json::Value row = json::Value::emptyObject();
        put(row, "name", text(domainName(domain)));
        put(row, "form", text(domainForm(domain)));
        rows.push_back(std::move(row));
    }
    return json::Value::array(std::move(rows));
}

/// One closed set of states a component can show, and what other than colour tells its members apart.
struct StateCarrier {
    std::string_view component;
    std::string_view states;
    std::string_view carrier;  ///< `keyed-text` or `shape`
    std::string_view check;    ///< what holds the carrier to its word
};

constexpr std::string_view ownStates       = "its states: list";
constexpr std::string_view ownValue        = "its bound value";
constexpr std::string_view choiceTextCheck = "MDUX-X006: the two words differ in every approved locale (ADR-037)";
constexpr std::string_view interaction     = "InteractionState";
constexpr std::string_view dataQuality     = "DataQuality";
constexpr std::string_view textCheck       = "MDUX-X002: no two states of different colours draw the same text, in any approved locale (ADR-034)";
constexpr std::string_view markCheck       = "the governed runtime draws a distinct mark shape for every non-default member (ADR-031); not a source check";

/// Stated per dictionary entry (ADR-034). A component absent here shows no state.
constexpr std::string_view selectionMark = "the governed runtime draws chosen and unchosen rows with different shapes (ADR-043); not a source check";
constexpr std::string_view valueMark = "the governed runtime draws on and off, selected and unselected, as different shapes (ADR-037); not a source check";

constexpr std::string_view durationMark =
    "its direction, a stopped and an expired display differ by shape beside the digits, never by colour alone (ADR-080); not a source check";

constexpr std::string_view pagedMark = "the governed runtime fills the shown tab's face, and places a pager's thumb at the page (ADR-070); not a source check";

constexpr std::string_view stepMark =
    "the governed runtime ticks a box for each completed step and draws a bar under the current one (ADR-073); not a source check";

constexpr std::string_view rangeMark = "the governed runtime writes the value with its unit, and a slider also places a thumb (ADR-038); not a source check";

constexpr std::string_view scalarMarkText = "the governed runtime draws a fill and a marker at the value, in the node's one colour (ADR-045); not a source check";

constexpr std::string_view alarmPriorityMark = "the governed runtime writes each priority as its own word beside a distinct number of bars (ADR-062); two "
                                              "priority words or messages that draw the same text are MDUX-X006";

constexpr std::string_view limitMarkText = "each limit has its own word, place and thumb; a proposal is an outlined thumb beside the filled one "
                                          "and a refusal a word beside an outlined mark; two of those words that draw the same text are MDUX-X052 "
                                          "(ADR-077)";

constexpr std::array<StateCarrier, 100> stateCarriers{
    {
     {"AlarmBanner", "its bound alarm priority", "shape", alarmPriorityMark},
     {"ParameterTile", "its bound alarm priority", "shape", alarmPriorityMark},
     {"ParameterTile", dataQuality, "shape", markCheck},
     {"AlarmBanner", ownValue, "keyed-text", "MDUX-X006: no two messages draw the same text in any approved locale (ADR-062)"},
     {"AlarmList", "its bound alarm priority", "shape", alarmPriorityMark},
     {"AlarmList", ownValue, "keyed-text", "MDUX-X006: no two messages draw the same text in any approved locale (ADR-062)"},
     {"Table", ownStates, "keyed-text", "MDUX-X006: no two states draw the same text in any approved locale (ADR-047)"},
     {"Table", dataQuality, "shape", markCheck},
     {"Table", interaction, "shape", markCheck},
     {"List", ownStates, "keyed-text", "MDUX-X006: no two states draw the same text in any approved locale (ADR-047)"},
     {"List", dataQuality, "shape", markCheck},
     {"List", interaction, "shape", markCheck},
     {"LineChart", dataQuality, "shape", markCheck},
     {"BarChart", dataQuality, "shape", markCheck},
     {"ScatterChart", dataQuality, "shape", markCheck},
     {"TrendChart", dataQuality, "shape", markCheck},
     {"ProgressBar", ownValue, "shape", scalarMarkText},
     {"ProgressBar", dataQuality, "shape", markCheck},
     {"Bar", ownValue, "shape", scalarMarkText},
     {"Bar", dataQuality, "shape", markCheck},
     {"ArcGauge", ownValue, "shape", scalarMarkText},
     {"ArcGauge", dataQuality, "shape", markCheck},
     {"IconButton", interaction, "shape", markCheck},
     {"ButtonGroup", interaction, "shape", markCheck},
     {"Tabs", ownValue, "shape", pagedMark},
     {"Tabs", interaction, "shape", markCheck},
     {"Pager", ownValue, "shape", pagedMark},
     {"Pager", interaction, "shape", markCheck},
     {"Wizard", ownValue, "shape", stepMark},
     {"Wizard", interaction, "shape", markCheck},
     {"Menu", ownValue, "shape", pagedMark},
     {"Menu", interaction, "shape", markCheck},
     {"Drawer", ownValue, "shape", "an open drawer is a ground over the screen and a closed one is nothing (ADR-072); not a source check"},
     {"Toast", ownValue, "keyed-text", "a notice is its own words, and none is a face with none (ADR-074); not a source check"},
     {"Dialog", interaction, "shape", markCheck},
     {"MessageBox", interaction, "shape", markCheck},
     {"Dropdown", ownValue, "keyed-text", "MDUX-X006: no two options draw the same text in any approved locale (ADR-043)"},
     {"Dropdown", interaction, "shape", markCheck},
     {"WheelPicker", ownValue, "shape", selectionMark},
     {"WheelPicker", interaction, "shape", markCheck},
     {"OptionList", ownValue, "shape", selectionMark},
     {"OptionList", interaction, "shape", markCheck},
     {"Checkbox", ownValue, "shape", valueMark},
     {"Checkbox", interaction, "shape", markCheck},
     {"Checklist", ownValue, "shape", valueMark},
     {"Checklist", interaction, "shape", markCheck},
     {"Switch", ownStates, "keyed-text", choiceTextCheck},
     {"Switch", ownValue, "shape", valueMark},
     {"Switch", interaction, "shape", markCheck},
     {"RegionSelector", ownValue, "shape", "the selected region gains a ring and corner blocks, not a tint alone (ADR-084); not a source check"},
     {"RegionSelector", ownValue, "keyed-text", "MDUX-X069: no two region names draw the same text in any approved locale (ADR-084)"},
     {"RegionSelector", interaction, "shape", markCheck},
     {"RadioGroup", ownValue, "shape", valueMark},
     {"RadioGroup", interaction, "shape", markCheck},
     {"SegmentedControl", ownValue, "shape", valueMark},
     {"SegmentedControl", interaction, "shape", markCheck},
     {"ToggleButton", ownValue, "shape", valueMark},
     {"ToggleButton", interaction, "shape", markCheck},
     {"Slider", ownValue, "shape", rangeMark},
     {"Slider", interaction, "shape", markCheck},
     {"Stepper", ownValue, "shape", rangeMark},
     {"Stepper", interaction, "shape", markCheck},
     {"RangeSlider", ownValue, "shape", rangeMark},
     {"RangeSlider", interaction, "shape", markCheck},
     {"LimitEditor", ownValue, "shape", limitMarkText},
     {"LimitEditor", interaction, "shape", markCheck},
     {"CriticalButton", interaction, "shape", markCheck},
     {"ConfirmAction", interaction, "shape", markCheck},
     {"QuantityInput", ownValue, "keyed-text", "MDUX-X050: no two of its fixed words draw the same text in any approved locale (ADR-076)"},
     {"QuantityInput", interaction, "shape", markCheck},
     {"QuantityInput", dataQuality, "shape", markCheck},
     {"Button", interaction, "shape", markCheck},
     {"TextInput", interaction, "shape", markCheck},
     {"TextArea", interaction, "shape", markCheck},
     {"Keyboard", interaction, "shape", markCheck},
     {"NumericKeypad", interaction, "shape", markCheck},
     {"DatePicker", interaction, "shape", markCheck},
     {"TimePicker", interaction, "shape", markCheck},
     {"Calendar", interaction, "shape", markCheck},
     {"Calendar", ownValue, "shape", "ADR-055: the day held is framed, so it differs by shape from every other day"},
     {"VulkanViewport", dataQuality, "shape", markCheck},
     {"SignalTrace", dataQuality, "shape", markCheck},
     {"SweepWaveform", ownValue, "shape", "ADR-078: a frozen channel carries a dashed outline and the word STR-SWEEP-FROZEN"},
     {"SweepWaveform", dataQuality, "shape", markCheck},
     {"NumericDisplay", dataQuality, "shape", markCheck},
     {"StatusIndicator", ownStates, "keyed-text", textCheck},
     {"StatusIndicator", dataQuality, "shape", markCheck},
     {"DeviceStatus", ownStates, "keyed-text", "MDUX-X057 and MDUX-X002: no two states draw the same word or the same symbol (ADR-081)"},
     {"DeviceStatus", dataQuality, "shape", "ADR-081: a status that is not Valid shows no state, under the ADR-031 mark"},
     {"PatientBanner", ownValue, "keyed-text", "an identity not confirmed carries the word STR-PATIENT-UNCONFIRMED and none STR-PATIENT-UNAVAILABLE; two words that draw the same text are MDUX-X060 (ADR-082)"},
     {"PatientBanner", dataQuality, "shape", "ADR-082: an identity that is not Valid shows no value, the word STR-PATIENT-UNAVAILABLE, under the ADR-031 mark"},
     {"ScreenLock", ownValue, "keyed-text", "each mode writes its own word and symbol, and a hold that has lasted writes STR-LOCK-RELEASE; two words that draw the same text are MDUX-X066 (ADR-083)"},
     {"Clock", dataQuality, "shape", markCheck},
     {"Timer", ownValue, "shape", durationMark},
     {"Timer", dataQuality, "shape", markCheck},
     {"Countdown", ownValue, "shape", durationMark},
     {"Countdown", dataQuality, "shape", markCheck},
     {"Stopwatch", ownValue, "shape", durationMark},
     {"Stopwatch", dataQuality, "shape", markCheck},
     {"Message", dataQuality, "shape", markCheck},
     }
};

/// Whether a component shows a bound value that a data quality can qualify (ADR-063): `node`, `cell`, or
/// `excluded` with the reason. Stated for every entry; one missing here is refused by the inventory check.
struct QualityApplicability {
    std::string_view component;
    std::string_view applicability;
    std::string_view reason;  ///< given exactly when `excluded`
};

constexpr std::string_view staticContent = "shows no bound value: its content is fixed when the screen is compiled";
constexpr std::string_view actionOnly    = "shows no bound value: it is operated, and its states are InteractionState";
constexpr std::string_view choiceControl = "a selection the host holds: one in doubt is left unbound, which shows no mark (ADR-037)";
constexpr std::string_view rangeControl  = "a value in doubt is left unbound (ADR-038 decision 9)";
constexpr std::string_view pageControl   = "which page is shown is the host's selection: one in doubt is left unbound, which shows no page (ADR-070)";
constexpr std::string_view stepControl   = "the step and its completion are the host's decision: one in doubt is left unbound, which shows no step (ADR-073)";
constexpr std::string_view entryControl  = "the operator's own entry, which has no acquisition to be stale or invalid (ADR-063)";

constexpr std::array<QualityApplicability, 74> qualityApplicability{
    {
    {"NumericDisplay", "node", {}},
    {"Clock", "node", {}},
    {"Timer", "node", {}},
    {"Countdown", "node", {}},
    {"Stopwatch", "node", {}},
    {"StatusIndicator", "node", {}},
    {"DeviceStatus", "node", {}},
    {"PatientBanner", "node", {}},
    {"SignalTrace", "node", {}},
    {"SweepWaveform", "node", {}},
    {"VulkanViewport", "node", {}},
    {"Message", "node", {}},
    {"ProgressBar", "node", {}},
    {"Bar", "node", {}},
    {"ArcGauge", "node", {}},
    {"LineChart", "node", {}},
    {"BarChart", "node", {}},
    {"ScatterChart", "node", {}},
    {"TrendChart", "node", {}},
    {"AlarmBanner", "node", {}},
    {"AlarmList", "node", {}},
    {"ParameterTile", "node", {}},
    {"QuantityInput", "node", {}},
    {"Table", "cell", {}},
    {"List", "cell", {}},
    {"Row", "excluded", staticContent},
    {"Column", "excluded", staticContent},
    {"Grid", "excluded", staticContent},
    {"Overlay", "excluded", staticContent},
    {"Label", "excluded", staticContent},
    {"Image", "excluded", staticContent},
    {"RegionSelector", "excluded", choiceControl},
    {"Paragraph", "excluded", staticContent},
    {"Divider", "excluded", staticContent},
    {"Icon", "excluded", staticContent},
    {"Scale", "excluded", staticContent},
    {"QrCode", "excluded", staticContent},
    {"Barcode", "excluded", staticContent},
    {"ActivityIndicator", "excluded", staticContent},
    {"Button", "excluded", actionOnly},
    {"CriticalButton", "excluded", actionOnly},
    {"ConfirmAction", "excluded", actionOnly},
    {"ScreenLock", "excluded", "the locked state is the host's own decision, with no acquisition to be stale or invalid (ADR-083)"},
    {"IconButton", "excluded", actionOnly},
    {"ButtonGroup", "excluded", actionOnly},
    {"Card", "excluded", staticContent},
    {"Tabs", "excluded", pageControl},
    {"Pager", "excluded", pageControl},
    {"Wizard", "excluded", stepControl},
    {"Menu", "excluded", actionOnly},
    {"Drawer", "excluded", "a container: it shows no bound value of its own"},
    {"Toast", "excluded", "a notice selects a fixed word and carries no safety information, so there is no acquisition to be stale or invalid (ADR-074)"},
    {"Dialog", "excluded", actionOnly},
    {"MessageBox", "excluded", actionOnly},
    {"Keyboard", "excluded", actionOnly},
    {"NumericKeypad", "excluded", actionOnly},
    {"Checkbox", "excluded", choiceControl},
    {"Checklist", "excluded", choiceControl},
    {"Switch", "excluded", choiceControl},
    {"RadioGroup", "excluded", choiceControl},
    {"SegmentedControl", "excluded", choiceControl},
    {"ToggleButton", "excluded", choiceControl},
    {"Dropdown", "excluded", choiceControl},
    {"WheelPicker", "excluded", choiceControl},
    {"OptionList", "excluded", choiceControl},
    {"Slider", "excluded", rangeControl},
    {"Stepper", "excluded", rangeControl},
    {"RangeSlider", "excluded", rangeControl},
    {"LimitEditor", "excluded", rangeControl},
    {"TextInput", "excluded", entryControl},
    {"TextArea", "excluded", entryControl},
    {"DatePicker", "excluded", entryControl},
    {"TimePicker", "excluded", entryControl},
    {"Calendar", "excluded", entryControl},
    }
};

[[nodiscard]] json::Value componentSection() {
    std::vector<json::Value> rows;
    for (const ComponentRule& component : componentDictionary()) {
        std::vector<json::Value> fields;
        fields.reserve(component.fields.size());
        for (const FieldRule& field : component.fields) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "name", text(field.name));
            put(entry, "required", json::Value::boolean(field.required));
            put(entry, "domain", text(domainName(field.domain)));
            fields.push_back(std::move(entry));
        }
        json::Value row = json::Value::emptyObject();
        put(row, "name", text(component.name));
        put(row, "fields", json::Value::array(std::move(fields)));
        std::vector<json::Value> carriers;
        for (const StateCarrier& carried : stateCarriers) {
            if (carried.component != component.name) {
                continue;
            }
            json::Value entry = json::Value::emptyObject();
            put(entry, "states", text(carried.states));
            put(entry, "carrier", text(carried.carrier));
            put(entry, "check", text(carried.check));
            carriers.push_back(std::move(entry));
        }
        put(row, "stateCarriers", json::Value::array(std::move(carriers)));
        for (const QualityApplicability& declared : qualityApplicability) {
            if (declared.component != component.name) {
                continue;
            }
            json::Value entry = json::Value::emptyObject();
            put(entry, "applicability", text(declared.applicability));
            if (!declared.reason.empty()) {
                put(entry, "reason", text(declared.reason));
            }
            put(row, "dataQuality", std::move(entry));
        }
        // ADR-027: marked for the same reason a local diagnostic is. The containers are described by
        // the `container` production, so only the content components are listed here.
        if (component.name == "Paragraph" || component.name == "Divider" || component.name == "Icon" || mdux::medui::choiceKindFromWire(component.name)
            || mdux::medui::selectionKindFromWire(component.name) || mdux::medui::rangeKindFromWire(component.name) || component.name == "IconButton"
            || component.name == "ButtonGroup" || mdux::medui::scalarKindFromWire(component.name) || component.name == "Scale"
            || component.name == "ActivityIndicator" || mdux::medui::chartKindFromWire(component.name) || mdux::medui::tableKindFromWire(component.name)
            || mdux::medui::markKindFromWire(component.name) || mdux::medui::dialogKindFromWire(component.name) || mdux::medui::alarmKindFromWire(component.name) || component.name == "ParameterTile" || component.name == "Message" || component.name == "TextArea"
            || component.name == "Keyboard" || component.name == "NumericKeypad" || mdux::medui::dateTimeKindFromWire(component.name)
            || component.name == "Card" || mdux::medui::pagedKindFromWire(component.name) || component.name == "Menu" || component.name == "Drawer"
            || component.name == "Toast" || component.name == "SweepWaveform"
            || component.name == "PatientBanner" || component.name == "ScreenLock" || component.name == "RegionSelector") {
            put(row, "contract", text("local-extension"));
        }
        rows.push_back(std::move(row));
    }
    return json::Value::array(std::move(rows));
}

/// The two closed sets, keyed by the field that admits each.
///
/// Read through `toWire()` rather than listed, so a member added upstream and taken into
/// `mdux.medui.schema` appears here without this file being touched. `Unspecified` is skipped: it is
/// the aggregate default a compiled screen may never carry, not a spelling an author can write.
[[nodiscard]] json::Value namedValueSection() {
    // `toWire()` is the spelling function, and it answers empty for `Unspecified` and for any value
    // the enumeration has no name for - so the scan yields exactly the members an author may write,
    // with the sentinel excluded by that same rule rather than by a special case here.
    const auto wire = [](auto value) {
        return mdux::medui::toWire(value);
    };

    const auto spellings = [&wire](auto&& found) {
        std::vector<json::Value> rows;
        rows.reserve(found.size());
        for (const auto value : found) {
            rows.push_back(text(wire(value)));
        }
        return json::Value::array(std::move(rows));
    };

    json::Value section = json::Value::emptyObject();
    put(section, "format", spellings(members<mdux::medui::ClockFormat>(wire)));
    // Local extension (A2-DRAFT-E9), required on a Timer, a Countdown and a Stopwatch.
    put(section, "duration_format", spellings(members<mdux::medui::DurationFormat>(wire)));
    // Local extension (A2-DRAFT-E10), required on a DeviceStatus as `kind`.
    put(section, "device_status", spellings(members<mdux::medui::DeviceStatusKind>(wire)));
    // Local extension (A2-DRAFT-E11), the members of a PatientBanner's `fields`, in the order drawn.
    put(section, "patient_field", spellings(members<mdux::medui::PatientField>(wire)));
    put(section, "on_press", spellings(members<mdux::medui::SystemEvent>(wire)));
    // Local extensions (A2-DRAFT-A6): sets only this compiler defines, listed because an author
    // needs them in the same place as the contract's.
    const auto literals = [](std::initializer_list<std::string_view> names) {
        std::vector<json::Value> rows;
        for (const std::string_view name : names) {
            rows.push_back(text(name));
        }
        return json::Value::array(std::move(rows));
    };
    put(section, "align", literals({"Start", "Center", "End"}));
    put(section, "distribute", literals({"Start", "Center", "End", "SpaceBetween"}));
    put(section, "valign", literals({"Top", "Center", "Bottom"}));
    // Local extensions (A2-DRAFT-C1). `orientation` is `Horizontal` when omitted.
    put(section, "overflow", spellings(members<mdux::medui::TextOverflow>(wire)));
    put(section, "orientation", spellings(members<mdux::medui::Orientation>(wire)));
    // Local extension (A2-DRAFT-B2), required on a Stepper.
    put(section, "wrap", spellings(members<mdux::medui::WrapPolicy>(wire)));
    // Local extension (A2-DRAFT-B3), required on an OptionList.
    put(section, "selection", spellings(members<mdux::medui::SelectionMode>(wire)));
    // Local extensions (A2-DRAFT-B4). `repeat` is `None` when omitted.
    put(section, "label_placement", spellings(members<mdux::medui::LabelPlacement>(wire)));
    put(section, "buttons", spellings(members<mdux::medui::DialogButtons>(wire)));
    // Local extension (A2-DRAFT-D3), required on a Drawer.
    put(section, "edge", spellings(members<mdux::medui::DrawerEdge>(wire)));
    put(section, "repeat", literals({"None", "Repeat"}));
    // Local extension (A2-DRAFT-E4), required on a ConfirmAction.
    put(section, "mode", spellings(members<mdux::medui::ConfirmMode>(wire)));
    // Local extensions (A2-DRAFT-E12), `mode` and `unlock` of a ScreenLock.
    put(section, "lock_mode", spellings(members<mdux::medui::LockMode>(wire)));
    put(section, "unlock_gesture", spellings(members<mdux::medui::UnlockGesture>(wire)));
    // Local extension (A2-DRAFT-E5), required on a QuantityInput.
    put(section, "confirm", spellings(members<mdux::medui::QuantityConfirm>(wire)));
    // Local extensions (A2-DRAFT-C3), both required on a Scale.
    put(section, "shape", spellings(members<mdux::medui::ScaleShape>(wire)));
    put(section, "labels", spellings(members<mdux::medui::ScaleLabels>(wire)));
    // Local extension (A2-DRAFT-C4). `grid` is `None` when omitted.
    put(section, "grid", spellings(members<mdux::medui::ChartGrid>(wire)));
    // Local extension (A2-DRAFT-E7), required on a SweepWaveform.
    put(section, "waveform_grid", spellings(members<mdux::medui::WaveformGrid>(wire)));
    // Local extensions (A2-DRAFT-C6), required on a QrCode and a Barcode.
    put(section, "error_correction", spellings(members<mdux::medui::QrCorrection>(wire)));
    put(section, "symbology", spellings(members<mdux::medui::Symbology>(wire)));
    // Local extension (A2-DRAFT-C5): `column_kinds` and `item_kind`.
    put(section, "cell_kind", spellings(members<mdux::medui::CellKind>(wire)));
    // Local extensions (A2-DRAFT-B5): `keys` on a NumericKeypad; `mask` is `Plain` when omitted.
    put(section, "keys", literals({"Digits", "DigitsDecimal", "DigitsSign"}));
    put(section, "mask", literals({"Plain", "Masked"}));
    // Local extensions (#531): how a pager shows a page change.
    put(section, "transition", literals({"Fade"}));
    put(section, "easing", literals({"Linear", "EaseIn", "EaseOut", "EaseInOut"}));
    // Local extension (#529): where a control leads, other than a named screen.
    put(section, "navigate", literals({"Next", "Previous", "Back"}));
    return section;
}

[[nodiscard]] json::Value themeSection() {
    std::vector<json::Value> rows;
    rows.reserve(mdux::medui::themeColors.size());
    for (const mdux::medui::ThemeColor& colour : mdux::medui::themeColors) {
        rows.push_back(text(colour.token));
    }
    return json::Value::array(std::move(rows));
}

/// The token families a theme names (#398). `themeTokens` above stays the colour list the shared
/// conformance corpus reads; this section adds the families that list never had, and says for each
/// one whether it is selected at run time or fixed by the compiler, which is the fact that decides
/// where a token may be used.
[[nodiscard]] json::Value themeFamiliesSection() {
    const auto lengths = [](std::string_view prefix, std::span<const mdux::medui::ThemeLength> entries) {
        json::Value family = json::Value::emptyObject();
        put(family, "prefix", text(prefix));
        put(family, "resolution", text("compile-time"));
        std::vector<json::Value> rows;
        rows.reserve(entries.size());
        for (const mdux::medui::ThemeLength& entry : entries) {
            json::Value row = json::Value::emptyObject();
            put(row, "token", text(entry.token));
            put(row, "pixels", json::Value::unsignedInteger(static_cast<std::uint64_t>(entry.pixels)));
            rows.push_back(std::move(row));
        }
        put(family, "tokens", json::Value::array(std::move(rows)));
        return family;
    };

    json::Value colors = json::Value::emptyObject();
    put(colors, "prefix", text(mdux::medui::colorTokenPrefix));
    put(colors, "resolution", text("run-time, by theme index"));
    put(colors, "tokens", themeSection());

    json::Value typography = json::Value::emptyObject();
    put(typography, "prefix", text(mdux::medui::typographyTokenPrefix));
    put(typography, "resolution", text("compile-time"));
    std::vector<json::Value> roles;
    for (const mdux::medui::ThemeTypography& role : mdux::medui::themeTypography) {
        json::Value row = json::Value::emptyObject();
        put(row, "token", text(role.token));
        put(row, "fontPackage", text(role.fontPackage));
        put(row, "pixelSize", json::Value::unsignedInteger(static_cast<std::uint64_t>(role.pixelSize)));
        put(row, "weight", text(mdux::medui::name(role.weight)));
        roles.push_back(std::move(row));
    }
    put(typography, "tokens", json::Value::array(std::move(roles)));

    json::Value families = json::Value::emptyObject();
    put(families, "colors", std::move(colors));
    put(families, "spacing", lengths(mdux::medui::spacingTokenPrefix, mdux::medui::themeSpacing));
    put(families, "radius", lengths(mdux::medui::radiusTokenPrefix, mdux::medui::themeRadius));
    put(families, "stroke", lengths(mdux::medui::strokeTokenPrefix, mdux::medui::themeStroke));
    put(families, "typography", std::move(typography));
    return families;
}

[[nodiscard]] json::Value diagnosticSection() {
    std::vector<json::Value> rows;
    for (const CodeInfo& entry : registry()) {
        json::Value row = json::Value::emptyObject();
        put(row, "code", text(entry.id));
        put(row, "severity", text(cli::describe(entry.severity)));
        put(row, "summary", text(entry.summary));
        put(row, "fixHint", text(entry.fixHint));
        // ADR-027: the published contract marks what the pinned MedUI release does not define.
        if (entry.id.starts_with("MDUX-X")) {
            put(row, "contract", text("local-extension"));
        }
        rows.push_back(std::move(row));
    }
    return json::Value::array(std::move(rows));
}

[[nodiscard]] json::Value productionSection() {
    std::vector<json::Value> rows;
    rows.reserve(productions.size());
    for (const Production& production : productions) {
        std::vector<json::Value> accepts;
        accepts.reserve(production.accepts.size());
        for (const std::string_view source : production.accepts) {
            accepts.push_back(text(source));
        }

        std::vector<json::Value> rejects;
        rejects.reserve(production.rejects.size());
        for (const auto& [source, code] : production.rejects) {
            json::Value entry = json::Value::emptyObject();
            put(entry, "source", text(source));
            put(entry, "code", text(id(code)));
            rejects.push_back(std::move(entry));
        }

        json::Value row = json::Value::emptyObject();
        put(row, "name", text(production.name));
        put(row, "rule", text(production.rule));
        put(row, "note", text(production.note));
        put(row, "accepts", json::Value::array(std::move(accepts)));
        put(row, "rejects", json::Value::array(std::move(rejects)));
        rows.push_back(std::move(row));
    }
    return json::Value::array(std::move(rows));
}

}  // namespace

json::Value grammar() {
    json::Value document = json::Value::emptyObject();
    put(document, "schemaVersion", json::Value::unsignedInteger(grammarSchemaVersion));
    put(document, "language", text("medui"));
    put(document, "tokens", tokenSection());
    put(document, "productions", productionSection());
    put(document, "components", componentSection());
    put(document, "fieldDomains", domainSection());
    put(document, "namedValues", namedValueSection());
    put(document, "themeTokens", themeSection());
    put(document, "themeFamilies", themeFamiliesSection());
    put(document, "diagnostics", diagnosticSection());

    std::vector<json::Value> retiredCodes;
    for (const std::string_view code : retired()) {
        retiredCodes.push_back(text(code));
    }
    put(document, "retiredDiagnostics", json::Value::array(std::move(retiredCodes)));
    return document;
}

std::string grammarJson() {
    const auto written = json::write(grammar());
    if (!written.has_value()) {
        throw std::logic_error("the grammar document could not be serialised as canonical JSON");
    }
    // `json::write()` already ends the document with a newline - the canonical form includes it - so
    // adding one here would leave a blank line at the end of every emission and of the committed
    // file, which is a byte a diff would show and nobody meant.
    return *written;
}

std::optional<std::string> explain(std::string_view code) {
    for (const std::string_view number : retired()) {
        if (code == number) {
            return std::format("{}: retired. This number was published and then withdrawn, and is never reused - a rule "
                               "that replaced it carries a new number. Nothing emits it.",
                               number);
        }
    }

    for (const CodeInfo& entry : registry()) {
        // The alias is accepted alongside the published identifier while the one-release transition
        // documented in `Diagnostics.cppm` stands. An agent that pinned the old spelling gets the
        // explanation rather than a shrug, and the answer names the current spelling so the pin can
        // be moved.
        const std::string alias = legacyId(entry.code);
        if (code != entry.id && code != alias) {
            continue;
        }

        std::string answer = std::format("{} [{}] {}", entry.id, cli::describe(entry.severity), entry.summary);
        if (!entry.fixHint.empty()) {
            answer += std::format("\n  fix: {}", entry.fixHint);
        }
        if (code == alias && alias != entry.id) {
            answer += std::format("\n  note: {} is the one-release compatibility alias for {}; canonical output uses {}.", alias, entry.id, entry.id);
        }
        return answer;
    }
    return std::nullopt;
}

}  // namespace mdux::tools::medui
