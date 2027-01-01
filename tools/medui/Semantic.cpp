// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-16
//
// MduX — mdux.tools.medui.semantic
// Role: Component-dictionary, value-domain, theme-token, and locale-key semantic checks.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read tests/medui/SemanticTests.cpp and docs/medui/component-inventory.json first. A dictionary edit changes
//      grammar.json and the ADR-027 extension labels, which check_component_inventory.py cross-checks. The numeric
//      ranges (65535, minimum 1) are MEDUI-DEC-015's; a range check must run only after the kind check passed. An
//      annotated Column/Grid/Overlay with no background is MEDUI-E012 here, not in the safety pass.

module;

module mdux.tools.medui.semantic;

import std;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.medui.schema;
import mdux.tools.medui.diagnostics;

namespace mdux::tools::medui {

namespace {

using enum FieldDomain;

constexpr FieldRule field(std::string_view name, bool required, FieldDomain domain) {
    return FieldRule{.name = name, .required = required, .domain = domain};
}

constexpr std::array rowFields{field("id", true, Identifier),
                               field("height", true, Size),
                               field("spacing", false, Size),
                               field("background", false, ColorToken)};
// Local extensions (A2-DRAFT-A6): containers that nest. A container has no `position`, so it is
// always in flow; its children may be positioned, as a Row's may.
constexpr std::array columnFields{field("id", true, Identifier),
                                  field("width", true, Size),
                                  field("height", true, Size),
                                  field("spacing", false, Size),
                                  field("background", false, ColorToken),
                                  field("align", false, AlignName),
                                  field("distribute", false, DistributeName),
                                  field("requirement", false, String)};
constexpr std::array gridFields{field("id", true, Identifier),
                                field("width", true, Size),
                                field("height", true, Size),
                                field("columns", true, Number),
                                field("spacing", false, Size),
                                field("background", false, ColorToken),
                                field("align", false, AlignName),
                                field("requirement", false, String)};
constexpr std::array overlayFields{field("id", true, Identifier),
                                   field("width", true, Size),
                                   field("height", true, Size),
                                   field("background", false, ColorToken),
                                   field("align", false, AlignName),
                                   field("valign", false, VerticalAlignName),
                                   field("requirement", false, String)};
constexpr std::array criticalButtonFields{field("id", true, Identifier),
                                          field("requirement", true, String),
                                          field("width", true, Size),
                                          field("height", true, Size),
                                          field("label", true, TextKey),
                                          field("color", true, ColorToken),
                                          field("on_press", true, SystemEventName),
                                          field("position", false, Point)};
// Bounded quantity entry (#541, A2-DRAFT-E5). The limits are written as a range control's bounds are.
constexpr std::array quantityInputFields{field("id", true, Identifier),
                                         field("width", true, Size),
                                         field("height", true, Size),
                                         field("source", true, String),
                                         field("requirement", true, String),
                                         field("template", true, String),
                                         field("unit", true, UnitRef),
                                         field("hard_min", true, Quantity),
                                         field("hard_max", true, Quantity),
                                         field("confirm", true, QuantityConfirmName),
                                         field("soft_min", false, Quantity),
                                         field("soft_max", false, Quantity),
                                         field("position", false, Point)};
// A confirmed action (#540, A2-DRAFT-E4). `hold`, `confirm_label` and `timeout` each belong to one mode.
constexpr std::array confirmFields{field("id", true, Identifier),
                                   field("requirement", true, String),
                                   field("width", true, Size),
                                   field("height", true, Size),
                                   field("label", true, TextKey),
                                   field("mode", true, ConfirmModeName),
                                   field("color", true, ColorToken),
                                   field("on_press", true, SystemEventName),
                                   field("hold", false, FieldDomain::Duration),
                                   field("confirm_label", false, TextKey),
                                   field("timeout", false, FieldDomain::Duration),
                                   field("position", false, Point)};
constexpr std::array buttonFields{field("id", true, Identifier),
                                  field("width", true, Size),
                                  field("height", true, Size),
                                  field("label", true, TextKey),
                                  field("color", true, ColorToken),
                                  field("source", true, String),
                                  field("position", false, Point),
                                  field("requirement", false, String),
                                  field("repeat", false, RepeatName),
                                  field("repeat_delay", false, FieldDomain::Duration),
                                  field("repeat_interval", false, FieldDomain::Duration),
                                  field("navigate", false, NavigationName),
                                  field("transition", false, TransitionName),
                                  field("duration", false, FieldDomain::Duration),
                                  field("easing", false, EasingName)};
constexpr std::array viewportFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("stream_source", true, String),
                                    field("position", false, Point)};
constexpr std::array signalTraceFields{field("id", true, Identifier),
                                       field("width", true, Size),
                                       field("height", true, Size),
                                       field("stream_source", true, String),
                                       field("color", true, ColorToken),
                                       field("position", false, Point)};
constexpr std::array numericDisplayFields{field("id", true, Identifier),
                                          field("width", true, Size),
                                          field("height", true, Size),
                                          field("requirement", true, String),
                                          field("template", true, String),
                                          field("source", true, String),
                                          field("color", true, ColorToken),
                                          field("position", false, Point),
                                          field("typography", false, TypographyToken)};
constexpr std::array statusIndicatorFields{field("id", true, Identifier),
                                           field("width", true, Size),
                                           field("height", true, Size),
                                           field("requirement", true, String),
                                           field("source", true, String),
                                           field("states", true, TextKeyList),
                                           field("position", false, Point),
                                           field("colors", false, ColorTokenList)};
// Device status (#546, A2-DRAFT-E10). `states` and `icons` pair one to one; `colors` may be omitted.
constexpr std::array deviceStatusFields{field("id", true, Identifier),
                                        field("width", true, Size),
                                        field("height", true, Size),
                                        field("kind", true, DeviceStatusName),
                                        field("requirement", true, String),
                                        field("source", true, String),
                                        field("states", true, TextKeyList),
                                        field("icons", true, IconRefList),
                                        field("position", false, Point),
                                        field("colors", false, ColorTokenList)};
// Patient identity (#547, A2-DRAFT-E11).
constexpr std::array patientBannerFields{field("id", true, Identifier),
                                         field("width", true, Size),
                                         field("height", true, Size),
                                         field("fields", true, PatientFieldList),
                                         field("requirement", true, String),
                                         field("source", true, String),
                                         field("position", false, Point)};
// Screen lock (#548, A2-DRAFT-E12). `hold` belongs to `HoldToUnlock` alone.
constexpr std::array screenLockFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("mode", true, LockModeName),
                                      field("unlock", true, UnlockGestureName),
                                      field("label", true, TextKey),
                                      field("source", true, String),
                                      field("requirement", true, String),
                                      field("position", false, Point),
                                      field("hold", false, FieldDomain::Duration)};
constexpr std::array labelFields{field("id", true, Identifier),
                                 field("width", true, Size),
                                 field("height", true, Size),
                                 field("text", true, TextKey),
                                 field("color", true, ColorToken),
                                 field("position", false, Point),
                                 field("typography", false, TypographyToken)};
constexpr std::array clockFields{field("id", true, Identifier),
                                 field("width", true, Size),
                                 field("height", true, Size),
                                 field("format", true, ClockFormatName),
                                 field("position", false, Point),
                                 field("typography", false, TypographyToken)};
// Time-critical displays (#545, A2-DRAFT-E9, ADR-080): `Timer`, `Countdown` and `Stopwatch` share these. What the
// digits mean is the component's name; the value is the host's.
constexpr std::array durationFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("source", true, String),
                                    field("format", true, DurationFormatName),
                                    field("color", true, ColorToken),
                                    field("requirement", false, String),
                                    field("position", false, Point)};
// A parameterised, host-bound line laid out per locale (#496). Local extension (ADR-051).
constexpr std::array messageFields{field("id", true, Identifier),
                                   field("width", true, Size),
                                   field("height", true, Size),
                                   field("source", true, String),
                                   field("text", true, TextKey),
                                   field("color", true, ColorToken),
                                   field("position", false, Point),
                                   field("requirement", false, String)};
constexpr std::array imageFields{field("id", true, Identifier),
                                 field("width", true, Size),
                                 field("height", true, Size),
                                 field("source", true, ImageRef),
                                 field("position", false, Point)};
constexpr std::array textInputFields{field("id", true, Identifier),
                                     field("width", true, Size),
                                     field("height", true, Size),
                                     field("source", true, String),
                                     field("max_length", true, Number),
                                     field("color", true, ColorToken),
                                     field("position", false, Point),
                                     field("charset", false, Identifier),
                                     field("mask", false, MaskName),
                                     field("requirement", false, String)};

// Text entry (#488, A2-DRAFT-B5). A `TextArea` writes device state; the keyboards only type into a field.
constexpr std::array textAreaFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("source", true, String),
                                    field("max_length", true, Number),
                                    field("max_lines", true, Number),
                                    field("color", true, ColorToken),
                                    field("requirement", true, String),
                                    field("position", false, Point),
                                    field("charset", false, Identifier)};
constexpr std::array keyboardFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("layout", true, KeyboardRef),
                                    field("target", true, Identifier),
                                    field("position", false, Point)};
constexpr std::array keypadFields{field("id", true, Identifier),
                                  field("width", true, Size),
                                  field("height", true, Size),
                                  field("keys", true, KeypadKeysName),
                                  field("target", true, Identifier),
                                  field("position", false, Point)};
// Date and time entry (#489, A2-DRAFT-B6, ADR-055). `requirement` is required: a date entered wrongly is a hazard.
constexpr std::array datePickerFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("source", true, String),
                                      field("requirement", true, String),
                                      field("min_date", true, DateLiteral),
                                      field("max_date", true, DateLiteral),
                                      field("format", true, ClockFormatName),
                                      field("color", true, ColorToken),
                                      field("position", false, Point)};
constexpr std::array timePickerFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("source", true, String),
                                      field("requirement", true, String),
                                      field("format", true, ClockFormatName),
                                      field("color", true, ColorToken),
                                      field("position", false, Point),
                                      field("step", false, FieldDomain::Duration)};
constexpr std::array calendarFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("source", true, String),
                                    field("requirement", true, String),
                                    field("min_date", true, DateLiteral),
                                    field("max_date", true, DateLiteral),
                                    field("color", true, ColorToken),
                                    field("position", false, Point)};
constexpr std::array paragraphFields{field("id", true, Identifier),
                                     field("width", true, Size),
                                     field("height", true, Size),
                                     field("text", true, TextKey),
                                     field("color", true, ColorToken),
                                     field("max_lines", true, Number),
                                     field("overflow", true, OverflowName),
                                     field("position", false, Point),
                                     field("requirement", false, String)};
constexpr std::array dividerFields{field("id", true, Identifier),
                                   field("width", true, Size),
                                   field("height", true, Size),
                                   field("color", true, ColorToken),
                                   field("position", false, Point),
                                   field("orientation", false, OrientationName),
                                   field("requirement", false, String)};

constexpr std::array iconFields{field("id", true, Identifier),
                                field("width", true, Size),
                                field("height", true, Size),
                                field("icon", true, IconRef),
                                field("color", true, ColorToken),
                                field("position", false, Point),
                                field("requirement", false, String)};

// Machine-readable marks (#493, A2-DRAFT-C6). Their payload is fixed at build time, so they bind nothing.
constexpr std::array qrCodeFields{field("id", true, Identifier),
                                  field("width", true, Size),
                                  field("height", true, Size),
                                  field("payload", true, String),
                                  field("error_correction", true, QrCorrectionName),
                                  field("position", false, Point),
                                  field("requirement", false, String)};
constexpr std::array barcodeFields{field("id", true, Identifier),
                                   field("width", true, Size),
                                   field("height", true, Size),
                                   field("payload", true, String),
                                   field("symbology", true, SymbologyName),
                                   field("position", false, Point),
                                   field("requirement", false, String)};

// The choice controls (#449, A2-DRAFT-B1). Each writes device state, so `requirement` is required.
constexpr std::array checkboxFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("label", true, TextKey),
                                    field("source", true, String),
                                    field("requirement", true, String),
                                    field("color", true, ColorToken),
                                    field("position", false, Point)};
constexpr std::array switchFields{field("id", true, Identifier),
                                  field("width", true, Size),
                                  field("height", true, Size),
                                  field("states", true, TextKeyList),
                                  field("source", true, String),
                                  field("requirement", true, String),
                                  field("color", true, ColorToken),
                                  field("position", false, Point)};
// A region selector (#549, A2-DRAFT-E13): a baked image under a closed list of named, traced hit regions.
constexpr std::array regionSelectorFields{field("id", true, Identifier),     field("width", true, Size),
                                          field("height", true, Size),       field("image", true, ImageRef),
                                          field("source", true, String),     field("requirement", true, String),
                                          field("regions", true, RegionList), field("position", false, Point)};

constexpr std::array radioGroupFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("options", true, TextKeyList),
                                      field("source", true, String),
                                      field("requirement", true, String),
                                      field("color", true, ColorToken),
                                      field("position", false, Point),
                                      field("orientation", false, OrientationName)};
constexpr std::array segmentedFields{field("id", true, Identifier),
                                     field("width", true, Size),
                                     field("height", true, Size),
                                     field("options", true, TextKeyList),
                                     field("source", true, String),
                                     field("requirement", true, String),
                                     field("color", true, ColorToken),
                                     field("position", false, Point)};

// The range controls (#450, A2-DRAFT-B2). Each writes device state, so `requirement` is required.
constexpr std::array sliderFields{field("id", true, Identifier),
                                  field("width", true, Size),
                                  field("height", true, Size),
                                  field("source", true, String),
                                  field("requirement", true, String),
                                  field("min", true, Quantity),
                                  field("max", true, Quantity),
                                  field("step", true, Quantity),
                                  field("unit", true, UnitRef),
                                  field("color", true, ColorToken),
                                  field("position", false, Point),
                                  field("orientation", false, OrientationName)};
constexpr std::array stepperFields{field("id", true, Identifier),
                                   field("width", true, Size),
                                   field("height", true, Size),
                                   field("source", true, String),
                                   field("requirement", true, String),
                                   field("min", true, Quantity),
                                   field("max", true, Quantity),
                                   field("step", true, Quantity),
                                   field("unit", true, UnitRef),
                                   field("wrap", true, WrapName),
                                   field("color", true, ColorToken),
                                   field("position", false, Point),
                                   field("repeat", false, RepeatName),
                                   field("repeat_delay", false, FieldDomain::Duration),
                                   field("repeat_interval", false, FieldDomain::Duration)};
constexpr std::array rangeSliderFields{field("id", true, Identifier),
                                       field("width", true, Size),
                                       field("height", true, Size),
                                       field("low_source", true, String),
                                       field("high_source", true, String),
                                       field("requirement", true, String),
                                       field("min", true, Quantity),
                                       field("max", true, Quantity),
                                       field("step", true, Quantity),
                                       field("unit", true, UnitRef),
                                       field("color", true, ColorToken),
                                       field("position", false, Point),
                                       field("orientation", false, OrientationName)};

// Paired alarm limits (#542, A2-DRAFT-E6). It writes two limits, so `requirement` is required.
constexpr std::array limitEditorFields{field("id", true, Identifier),
                                       field("width", true, Size),
                                       field("height", true, Size),
                                       field("low_source", true, String),
                                       field("high_source", true, String),
                                       field("requirement", true, String),
                                       field("min", true, Quantity),
                                       field("max", true, Quantity),
                                       field("step", true, Quantity),
                                       field("unit", true, UnitRef),
                                       field("color", true, ColorToken),
                                       field("position", false, Point)};

// The selection controls (#486, A2-DRAFT-B3). Each writes device state, so `requirement` is required.
constexpr std::array dropdownFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("options", true, TextKeyList),
                                    field("source", true, String),
                                    field("requirement", true, String),
                                    field("visible_rows", true, Number),
                                    field("color", true, ColorToken),
                                    field("position", false, Point)};
constexpr std::array optionListFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("options", true, TextKeyList),
                                      field("source", true, String),
                                      field("requirement", true, String),
                                      field("visible_rows", true, Number),
                                      field("selection", true, SelectionName),
                                      field("color", true, ColorToken),
                                      field("position", false, Point),
                                      field("max_selected", false, Number),
                                      field("transition", false, TransitionName),
                                 field("duration", false, FieldDomain::Duration),
                                 field("easing", false, EasingName),
                                 field("animation_requirement", false, String)};

// The button families (#487, A2-DRAFT-B4). `requirement` stays optional, as on a `Button`.
constexpr std::array iconButtonFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("icon", true, IconRef),
                                      field("label", true, TextKey),
                                      field("label_placement", true, LabelPlacementName),
                                      field("source", true, String),
                                      field("color", true, ColorToken),
                                      field("position", false, Point),
                                      field("requirement", false, String),
                                      field("repeat", false, RepeatName),
                                      field("repeat_delay", false, FieldDomain::Duration),
                                      field("repeat_interval", false, FieldDomain::Duration),
                                  field("navigate", false, NavigationName),
                                  field("transition", false, TransitionName),
                                  field("duration", false, FieldDomain::Duration),
                                  field("easing", false, EasingName)};
// The menu (#534, A2-DRAFT-D3). It changes the screen and no device state, so `requirement` is optional.
constexpr std::array menuFields{field("id", true, Identifier),         field("width", true, Size),
                                field("height", true, Size),           field("items", true, TextKeyList),
                                field("targets", true, ScreenRefList), field("requirement", false, String),
                                field("position", false, Point)};
constexpr std::array buttonGroupFields{field("id", true, Identifier),
                                       field("width", true, Size),
                                       field("height", true, Size),
                                       field("labels", true, TextKeyList),
                                       field("columns", true, Number),
                                       field("source", true, String),
                                       field("color", true, ColorToken),
                                       field("position", false, Point),
                                       field("requirement", false, String)};


// The dialogs (#533, A2-DRAFT-D2). A `Dialog` holds child content; its requirement is not optional.
constexpr std::array dialogFields{field("id", true, Identifier),     field("width", true, Size),
                                  field("height", true, Size),       field("title", true, TextKey),
                                  field("buttons", true, DialogButtonsName), field("source", true, String),
                                  field("requirement", true, String), field("spacing", false, Size),
                                  field("position", false, Point)};
constexpr std::array messageBoxFields{field("id", true, Identifier),     field("width", true, Size),
                                      field("height", true, Size),       field("title", true, TextKey),
                                      field("text", true, TextKey),      field("buttons", true, DialogButtonsName),
                                      field("source", true, String),     field("requirement", false, String),
                                      field("position", false, Point)};

// Grouping (#532, A2-DRAFT-D1). Each holds child content; `Tabs` and `Pager` take one container per page.
constexpr std::array cardFields{field("id", true, Identifier),        field("width", true, Size),
                                field("height", true, Size),          field("background", true, ColorToken),
                                field("title", false, TextKey),       field("border", false, StrokeToken),
                                field("spacing", false, Size),        field("requirement", false, String)};
constexpr std::array tabsFields{field("id", true, Identifier),        field("width", true, Size),
                                field("height", true, Size),          field("tabs", true, TextKeyList),
                                field("source", true, String),        field("requirement", false, String)};
constexpr std::array pagerFields{field("id", true, Identifier),       field("width", true, Size),
                                 field("height", true, Size),         field("pages", true, Number),
                                 field("source", true, String),       field("requirement", false, String)};

// Guided flows (#535, A2-DRAFT-D4, ADR-073). `requirement` is required on both: a skipped step is the hazard.
constexpr std::array wizardFields{field("id", true, Identifier),       field("width", true, Size),
                                  field("height", true, Size),         field("steps", true, TextKeyList),
                                  field("source", true, String),       field("requirement", true, String),
                                  field("transition", false, TransitionName),
                                  field("duration", false, FieldDomain::Duration),
                                  field("easing", false, EasingName)};
constexpr std::array checklistFields{field("id", true, Identifier),    field("width", true, Size),
                                     field("height", true, Size),      field("items", true, TextKeyList),
                                     field("source", true, String),    field("requirement", true, String),
                                     field("color", true, ColorToken), field("position", false, Point)};

// A drawer at a logical edge of an Overlay (#534, A2-DRAFT-D3). Whether it is open is the host's.
constexpr std::array drawerFields{field("id", true, Identifier),       field("width", true, Size),
                                  field("height", true, Size),         field("edge", true, DrawerEdgeName),
                                  field("source", true, String),       field("spacing", false, Size),
                                  field("requirement", false, String), field("transition", false, TransitionName),
                                  field("duration", false, FieldDomain::Duration),
                                  field("easing", false, EasingName)};

// A transient notice (#536, A2-DRAFT-D5). `duration` is how long a notice is shown; `fade_duration` the length of
// the fade at each end of it. No `requirement`: a notice carries no safety information (MDUX-X044).
constexpr std::array toastFields{field("id", true, Identifier),         field("width", true, Size),
                                 field("height", true, Size),           field("messages", true, TextKeyList),
                                 field("source", true, String),         field("queue", true, Number),
                                 field("duration", true, FieldDomain::Duration),
                                 field("transition", false, TransitionName),
                                 field("fade_duration", false, FieldDomain::Duration),
                                 field("easing", false, EasingName)};

// Alarm presentation (#537, A2-DRAFT-E1). The priority is bound by the host, never authored.
constexpr std::array alarmBannerFields{field("id", true, Identifier),     field("width", true, Size),
                                       field("height", true, Size),       field("source", true, String),
                                       field("requirement", true, String), field("messages", true, TextKeyList),
                                       field("position", false, Point)};
constexpr std::array alarmListFields{field("id", true, Identifier),     field("width", true, Size),
                                     field("height", true, Size),       field("source", true, String),
                                     field("requirement", true, String), field("messages", true, TextKeyList),
                                     field("max_rows", true, Number),   field("position", false, Point)};

// The parameter tile (#538, A2-DRAFT-E2). The value, limits and alarm state are bound by the host.
constexpr std::array parameterTileFields{field("id", true, Identifier),     field("width", true, Size),
                                         field("height", true, Size),       field("label", true, TextKey),
                                         field("template", true, String),   field("unit", true, UnitRef),
                                         field("source", true, String),     field("limits_source", true, String),
                                         field("requirement", true, String), field("color", true, ColorToken),
                                         field("position", false, Point),   field("typography", false, TypographyToken)};

// The scalar indicators (#490, A2-DRAFT-C3). They are read, not operated, so `requirement` is optional.
constexpr std::array progressBarFields{field("id", true, Identifier),
                                       field("width", true, Size),
                                       field("height", true, Size),
                                       field("source", true, String),
                                       field("min", true, Quantity),
                                       field("max", true, Quantity),
                                       field("color", true, ColorToken),
                                       field("position", false, Point),
                                       field("orientation", false, OrientationName),
                                       field("requirement", false, String)};
constexpr std::array barFields{field("id", true, Identifier),
                               field("width", true, Size),
                               field("height", true, Size),
                               field("source", true, String),
                               field("min", true, Quantity),
                               field("max", true, Quantity),
                               field("color", true, ColorToken),
                               field("position", false, Point),
                               field("orientation", false, OrientationName),
                               field("zones", false, ZoneList),
                               field("requirement", false, String)};
constexpr std::array arcGaugeFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("source", true, String),
                                    field("min", true, Quantity),
                                    field("max", true, Quantity),
                                    field("start_angle", true, Degrees),
                                    field("sweep_angle", true, Degrees),
                                    field("color", true, ColorToken),
                                    field("position", false, Point),
                                    field("zones", false, ZoneList),
                                    field("requirement", false, String)};
constexpr std::array scaleFields{field("id", true, Identifier),
                                 field("width", true, Size),
                                 field("height", true, Size),
                                 field("min", true, Quantity),
                                 field("max", true, Quantity),
                                 field("major_step", true, Quantity),
                                 field("minor_step", true, Quantity),
                                 field("shape", true, ScaleShapeName),
                                 field("labels", true, ScaleLabelsName),
                                 field("color", true, ColorToken),
                                 field("position", false, Point),
                                 field("orientation", false, OrientationName),
                                 field("start_angle", false, Degrees),
                                 field("sweep_angle", false, Degrees),
                                 field("zones", false, ZoneList),
                                 field("requirement", false, String)};
constexpr std::array activityFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("color", true, ColorToken),
                                    field("position", false, Point),
                                    field("requirement", false, String),
                                    field("period", false, FieldDomain::Duration),
                                    field("animation_requirement", false, String)};

// The charts (#491, A2-DRAFT-C4). Read, not operated, so `requirement` is optional. `axis_color` is the
// local addition to the draft: the frame, axes, gridlines and numbers need an ink the series do not own.
constexpr std::array lineChartFields{field("id", true, Identifier),
                                     field("width", true, Size),
                                     field("height", true, Size),
                                     field("source", true, String),
                                     field("series", true, Number),
                                     field("max_points", true, Number),
                                     field("x_min", true, Quantity),
                                     field("x_max", true, Quantity),
                                     field("y_min", true, Quantity),
                                     field("y_max", true, Quantity),
                                     field("colors", true, ColorTokenList),
                                     field("axis_color", true, ColorToken),
                                     field("position", false, Point),
                                     field("grid", false, ChartGridName),
                                     field("requirement", false, String)};
constexpr std::array barChartFields{field("id", true, Identifier),
                                    field("width", true, Size),
                                    field("height", true, Size),
                                    field("source", true, String),
                                    field("categories", true, TextKeyList),
                                    field("series", true, Number),
                                    field("y_min", true, Quantity),
                                    field("y_max", true, Quantity),
                                    field("colors", true, ColorTokenList),
                                    field("axis_color", true, ColorToken),
                                    field("position", false, Point),
                                    field("grid", false, ChartGridName),
                                    field("requirement", false, String)};
constexpr std::array scatterChartFields{field("id", true, Identifier),
                                        field("width", true, Size),
                                        field("height", true, Size),
                                        field("source", true, String),
                                        field("max_points", true, Number),
                                        field("x_min", true, Quantity),
                                        field("x_max", true, Quantity),
                                        field("y_min", true, Quantity),
                                        field("y_max", true, Quantity),
                                        field("color", true, ColorToken),
                                        field("axis_color", true, ColorToken),
                                        field("position", false, Point),
                                        field("grid", false, ChartGridName),
                                        field("requirement", false, String)};

// A trend (#544, A2-DRAFT-E8). `time_format` and `max_interval` are local additions to the draft: the label
// shape is the screen's, not guessed from a locale, and how far apart two samples may be joined is reviewed.
constexpr std::array trendChartFields{field("id", true, Identifier),
                                      field("width", true, Size),
                                      field("height", true, Size),
                                      field("source", true, String),
                                      field("series", true, Number),
                                      field("max_points", true, Number),
                                      field("time_span", true, FieldDomain::Duration),
                                      field("time_format", true, ClockFormatName),
                                      field("max_interval", true, FieldDomain::Duration),
                                      field("y_min", true, Quantity),
                                      field("y_max", true, Quantity),
                                      field("colors", true, ColorTokenList),
                                      field("axis_color", true, ColorToken),
                                      field("position", false, Point),
                                      field("markers", false, TextKeyList),
                                      field("grid", false, ChartGridName),
                                      field("requirement", false, String)};

// The paged data views (#492, A2-DRAFT-C5). Read and paged, never written through, so `requirement` is
// optional. `texts`, `states` and `templates` are the closed lists their cells index into.
constexpr std::array tableFields{field("id", true, Identifier),
                                 field("width", true, Size),
                                 field("height", true, Size),
                                 field("source", true, String),
                                 field("columns", true, TextKeyList),
                                 field("column_kinds", true, CellKindList),
                                 field("max_rows", true, Number),
                                 field("rows_per_page", true, Number),
                                 field("color", true, ColorToken),
                                 field("position", false, Point),
                                 field("requirement", false, String),
                                 field("texts", false, TextKeyList),
                                 field("states", false, TextKeyList),
                                 field("templates", false, StringList),
                                 field("transition", false, TransitionName),
                                 field("duration", false, FieldDomain::Duration),
                                 field("easing", false, EasingName),
                                 field("animation_requirement", false, String)};
constexpr std::array listFields{field("id", true, Identifier),
                                field("width", true, Size),
                                field("height", true, Size),
                                field("source", true, String),
                                field("item_kind", true, CellKindName),
                                field("max_rows", true, Number),
                                field("rows_per_page", true, Number),
                                field("color", true, ColorToken),
                                field("position", false, Point),
                                field("requirement", false, String),
                                field("texts", false, TextKeyList),
                                field("states", false, TextKeyList),
                                field("templates", false, StringList),
                                 field("transition", false, TransitionName),
                                 field("duration", false, FieldDomain::Duration),
                                 field("easing", false, EasingName),
                                 field("animation_requirement", false, String)};

// Swept waveforms (#543, A2-DRAFT-E7). The calibration members are required by `grid: Calibrated` and refused
// without it (ADR-078); `requirement` is optional, since a waveform writes no device state.
constexpr std::array sweepWaveformFields{field("id", true, Identifier),
                                         field("width", true, Size),
                                         field("height", true, Size),
                                         field("stream_sources", true, StringList),
                                         field("labels", true, TextKeyList),
                                         field("colors", true, ColorTokenList),
                                         field("sweep", true, FieldDomain::Duration),
                                         field("erase_bar", true, Size),
                                         field("grid", true, WaveformGridName),
                                         field("position", false, Point),
                                         field("requirement", false, String),
                                         field("grid_time", false, FieldDomain::Duration),
                                         field("grid_amplitude", false, Quantity),
                                         field("grid_square_mm", false, Number),
                                         field("unit", false, UnitRef),
                                         field("amplitude_min", false, Quantity)};

constexpr std::array<ComponentRule, 74> componentRules{
    {
     {"Row", rowFields},
     {"Column", columnFields},
     {"Grid", gridFields},
     {"Overlay", overlayFields},
     {"CriticalButton", criticalButtonFields},
     {"ConfirmAction", confirmFields},
     {"QuantityInput", quantityInputFields},
     {"LimitEditor", limitEditorFields},
     {"SweepWaveform", sweepWaveformFields},
     {"Button", buttonFields},
     {"VulkanViewport", viewportFields},
     {"SignalTrace", signalTraceFields},
     {"NumericDisplay", numericDisplayFields},
     {"StatusIndicator", statusIndicatorFields},
     {"DeviceStatus", deviceStatusFields},
     {"PatientBanner", patientBannerFields},
     {"ScreenLock", screenLockFields},
     {"Label", labelFields},
     {"Clock", clockFields},
     {"Timer", durationFields},
     {"Countdown", durationFields},
     {"Stopwatch", durationFields},
     {"Message", messageFields},
     {"Image", imageFields},
     {"Dropdown", dropdownFields},
     {"WheelPicker", dropdownFields},
     {"OptionList", optionListFields},
     {"TextInput", textInputFields},
     {"TextArea", textAreaFields},
     {"Keyboard", keyboardFields},
     {"NumericKeypad", keypadFields},
     {"DatePicker", datePickerFields},
     {"TimePicker", timePickerFields},
     {"Calendar", calendarFields},
     {"Paragraph", paragraphFields},
     {"Divider", dividerFields},
     {"Icon", iconFields},
     {"Checkbox", checkboxFields},
     {"Checklist", checklistFields},
     {"Switch", switchFields},
     {"RadioGroup", radioGroupFields},
     {"RegionSelector", regionSelectorFields},
     {"SegmentedControl", segmentedFields},
     {"ToggleButton", checkboxFields},
     {"Slider", sliderFields},
     {"Stepper", stepperFields},
     {"RangeSlider", rangeSliderFields},
     {"IconButton", iconButtonFields},
     {"ButtonGroup", buttonGroupFields},
     {"ProgressBar", progressBarFields},
     {"Bar", barFields},
     {"ArcGauge", arcGaugeFields},
     {"Scale", scaleFields},
     {"ActivityIndicator", activityFields},
     {"LineChart", lineChartFields},
     {"BarChart", barChartFields},
     {"ScatterChart", scatterChartFields},
     {"TrendChart", trendChartFields},
     {"Table", tableFields},
     {"List", listFields},
     {"QrCode", qrCodeFields},
     {"Barcode", barcodeFields},
     {"AlarmBanner", alarmBannerFields},
     {"AlarmList", alarmListFields},
     {"ParameterTile", parameterTileFields},
     {"Dialog", dialogFields},
     {"MessageBox", messageBoxFields},
     {"Card", cardFields},
     {"Tabs", tabsFields},
     {"Pager", pagerFields},
     {"Menu", menuFields},
     {"Drawer", drawerFields},
     {"Wizard", wizardFields},
     {"Toast", toastFields},
     }
};

[[nodiscard]] const ComponentRule* ruleFor(std::string_view component) noexcept {
    const auto found = std::ranges::find(componentRules, component, &ComponentRule::name);
    return found == componentRules.end() ? nullptr : &*found;
}

[[nodiscard]] const FieldRule* ruleFor(const ComponentRule& component, std::string_view name) noexcept {
    const auto found = std::ranges::find(component.fields, name, &FieldRule::name);
    return found == component.fields.end() ? nullptr : &*found;
}

[[nodiscard]] const ast::Field* fieldFor(const ast::Node& node, std::string_view name) noexcept {
    const auto found = std::ranges::find(node.fields, name, &ast::Field::name);
    return found == node.fields.end() ? nullptr : &*found;
}

[[nodiscard]] bool listContains(const ast::Value& value, ast::ValueKind kind) noexcept {
    return value.kind == ast::ValueKind::List && !value.list.empty() && std::ranges::all_of(value.list, [kind](const std::shared_ptr<ast::Value>& element) {
               return element != nullptr && element->kind == kind;
           });
}

/// The largest integer a source may write (MEDUI-DEC-015): pixel sizes, spacing, padding, coordinates,
/// surface dimensions, `columns`, `max_length` and `max_lines`.
constexpr std::int64_t maxWritten = 65535;

/// Whether a string holds nothing but U+0009 to U+000D and U+0020 (MEDUI-DEC-014).
[[nodiscard]] bool isBlankString(std::string_view text) noexcept {
    return std::ranges::all_of(text, [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); });
}

[[nodiscard]] bool matches(const ast::Value& value, FieldDomain domain) noexcept {
    switch (domain) {
        case Identifier:
            return value.kind == ast::ValueKind::Identifier;
        case Size:
            return value.kind == ast::ValueKind::Size;
        case Point:
            return value.kind == ast::ValueKind::Point;
        case String:
            return value.kind == ast::ValueKind::String;
        case TextKey:
            return value.kind == ast::ValueKind::TextKey;
        case TextKeyList:
            return listContains(value, ast::ValueKind::TextKey);
        case ScreenRefList:
            return listContains(value, ast::ValueKind::ScreenRef);
        case IconRefList:
            return listContains(value, ast::ValueKind::IconRef);
        case PatientFieldList:
            return listContains(value, ast::ValueKind::Identifier);
        case ColorToken:
            return value.kind == ast::ValueKind::ColorToken;
        case ColorTokenList:
            return listContains(value, ast::ValueKind::ColorToken);
        case ImageRef:
            return value.kind == ast::ValueKind::ImageRef;
        case IconRef:
            return value.kind == ast::ValueKind::IconRef;
        case UnitRef:
            return value.kind == ast::ValueKind::UnitRef;
        case KeyboardRef:
            return value.kind == ast::ValueKind::KeyboardRef;
        case Quantity:
            return ast::quantityOf(value).has_value();
        case Number:
            return value.kind == ast::ValueKind::Number && value.number > 0;
        case FieldDomain::Duration:
            return ast::durationMs(value).has_value();
        case DateLiteral:
            return value.kind == ast::ValueKind::Identifier && mdux::medui::dateFromWire(value.text).has_value();
        case Degrees:
            return value.kind == ast::ValueKind::Number && value.number >= 0;
        case ZoneList:
            return listContains(value, ast::ValueKind::Zone) && std::ranges::all_of(value.list, [](const std::shared_ptr<ast::Value>& zone) {
                       return zone->list.size() == 3 && ast::quantityOf(*zone->list[0]).has_value() && ast::quantityOf(*zone->list[1]).has_value()
                              && zone->list[2]->kind == ast::ValueKind::ColorToken;
                   });
        case RegionList:
            return listContains(value, ast::ValueKind::Region) && std::ranges::all_of(value.list, [](const std::shared_ptr<ast::Value>& region) {
                       return region->list.size() == 6;
                   });
        case CellKindList:
            return listContains(value, ast::ValueKind::Identifier);
        case StringList:
            return listContains(value, ast::ValueKind::String);
        case CellKindName:
        case ScaleShapeName:
        case ScaleLabelsName:
        case ChartGridName:
        case WaveformGridName:
        case LabelPlacementName:
        case RepeatName:
        case ClockFormatName:
        case DurationFormatName:
        case SystemEventName:
        case DeviceStatusName:
        case AlignName:
        case DistributeName:
        case VerticalAlignName:
        case OverflowName:
        case OrientationName:
        case WrapName:
        case TypographyToken:
        case SelectionName:
        case QrCorrectionName:
        case SymbologyName:
        case KeypadKeysName:
        case MaskName:
        case DialogButtonsName:
        case DrawerEdgeName:
        case ConfirmModeName:
        case LockModeName:
        case UnlockGestureName:
        case QuantityConfirmName:
        case StrokeToken:
            return value.kind == ast::ValueKind::Identifier;
        case NavigationName:
            // The one domain that may name a screen.
            return value.kind == ast::ValueKind::Identifier || value.kind == ast::ValueKind::ScreenRef;
        case TransitionName:
        case EasingName:
            // Kind only. Membership is a separate check, so that a non-member is reported as one
            // rather than as a value of the wrong kind.
            return value.kind == ast::ValueKind::Identifier;
    }
    return false;
}

/// Whether an identifier names a member of the closed set the field admits.
[[nodiscard]] bool isMember(std::string_view text, FieldDomain domain) noexcept {
    switch (domain) {
        case ClockFormatName:
            return mdux::medui::clockFormatFromWire(text).has_value();
        case DurationFormatName:
            return mdux::medui::durationFormatFromWire(text).has_value();
        case SystemEventName:
            return mdux::medui::systemEventFromWire(text).has_value();
        case DeviceStatusName:
            return mdux::medui::deviceStatusKindFromWire(text).has_value();
        case AlignName:
            return text == "Start" || text == "Center" || text == "End";
        case DistributeName:
            return text == "Start" || text == "Center" || text == "End" || text == "SpaceBetween";
        case VerticalAlignName:
            return text == "Top" || text == "Center" || text == "Bottom";
        case OverflowName:
            return mdux::medui::textOverflowFromWire(text).has_value();
        case OrientationName:
            return mdux::medui::orientationFromWire(text).has_value();
        case WrapName:
            return mdux::medui::wrapPolicyFromWire(text).has_value();
        case SelectionName:
            return mdux::medui::selectionModeFromWire(text).has_value();
        case QrCorrectionName:
            return mdux::medui::qrCorrectionFromWire(text).has_value();
        case SymbologyName:
            return mdux::medui::symbologyFromWire(text).has_value();
        case KeypadKeysName:
            return text != "Layout" && mdux::medui::keypadKeysFromWire(text).has_value();
        case MaskName:
            return text == "Plain" || text == "Masked";
        case LabelPlacementName:
            return mdux::medui::labelPlacementFromWire(text).has_value();
        case DialogButtonsName:
            return mdux::medui::dialogButtonsFromWire(text).has_value();
        case DrawerEdgeName:
            return mdux::medui::drawerEdgeFromWire(text).has_value();
        case ConfirmModeName:
            return mdux::medui::confirmModeFromWire(text).has_value();
        case LockModeName:
            return mdux::medui::lockModeFromWire(text).has_value();
        case UnlockGestureName:
            return mdux::medui::unlockGestureFromWire(text).has_value();
        case QuantityConfirmName:
            return mdux::medui::quantityConfirmFromWire(text).has_value();
        case RepeatName:
            return text == "None" || text == "Repeat";
        case ScaleShapeName:
            return mdux::medui::scaleShapeFromWire(text).has_value();
        case ScaleLabelsName:
            return mdux::medui::scaleLabelsFromWire(text).has_value();
        case ChartGridName:
            return mdux::medui::chartGridFromWire(text).has_value();
        case WaveformGridName:
            return mdux::medui::waveformGridFromWire(text).has_value();
        case CellKindName:
            return mdux::medui::cellKindFromWire(text).has_value();
        case TransitionName:
            return mdux::medui::transitionKindFromWire(text).has_value();
        case EasingName:
            return mdux::medui::easingFromWire(text).has_value();
        case NavigationName:
            // `Show` is written `screen("ID")`, whose text is the screen; only the other actions are identifiers.
            return mdux::medui::navigationActionFromWire(text).has_value() && text != "Show";
        case StrokeToken:
            return mdux::medui::resolveStrokeToken(text).has_value();
        case TypographyToken:
            return std::ranges::any_of(mdux::medui::themeTypography, [text](const mdux::medui::ThemeTypography& role) {
                return role.token == text;
            });
        default:
            return true;
    }
}

/// The members a closed-set field admits, listed in a diagnostic so the fix needs no other document.
[[nodiscard]] std::string_view members(FieldDomain domain) noexcept {
    switch (domain) {
        case ClockFormatName:
            return "TimeSeconds, DateTimeSeconds, Time12, DateNumeric, DateAbbreviated, DateFull";
        case DurationFormatName:
            return "MinutesSeconds, HoursMinutesSeconds";
        case SystemEventName:
            return "NoOp, TriggerHalt, AcknowledgeAlarm, PauseAudio";
        case DeviceStatusName:
            return "Battery, Mains, Connectivity, SignalQuality, Storage";
        case AlignName:
            return "Start, Center, End";
        case DistributeName:
            return "Start, Center, End, SpaceBetween";
        case VerticalAlignName:
            return "Top, Center, Bottom";
        case OverflowName:
            return "Refuse, Ellipsis";
        case OrientationName:
            return "Vertical, Horizontal";
        case WrapName:
            return "Stop, Wrap";
        case SelectionName:
            return "Single, Multiple";
        case QrCorrectionName:
            return "L, M, Q, H";
        case SymbologyName:
            return "Code128, GS1_128";
        case KeypadKeysName:
            return "Digits, DigitsDecimal, DigitsSign";
        case MaskName:
            return "Plain, Masked";
        case TransitionName:
            return "Fade";
        case EasingName:
            return "Linear, EaseIn, EaseOut, EaseInOut";
        case NavigationName:
            return "screen(\"ID\"), Next, Previous, Back";
        case LabelPlacementName:
            return "Below, End";
        case DialogButtonsName:
            return "Ok, OkCancel, YesNo, ConfirmCancel";
        case DrawerEdgeName:
            return "Start, End";
        case ConfirmModeName:
            return "TwoStep, HoldToConfirm, SlideToConfirm";
        case LockModeName:
            return "Lock, Cleaning";
        case UnlockGestureName:
            return "HoldToUnlock, SlideToUnlock";
        case QuantityConfirmName:
            return "ReadBack";
        case RepeatName:
            return "None, Repeat";
        case ScaleShapeName:
            return "Linear, Radial";
        case ScaleLabelsName:
            return "None, Major";
        case ChartGridName:
            return "None, Major, MajorMinor";
        case WaveformGridName:
            return "None, Calibrated";
        case CellKindName:
        case CellKindList:
            return "Text, Numeric, State";
        case StrokeToken:
            return "Theme.Stroke.None, Theme.Stroke.Thin, Theme.Stroke.Medium, Theme.Stroke.Thick";
        case TypographyToken:
            return "Theme.Typography.Body, Theme.Typography.Caption, Theme.Typography.Heading, Theme.Typography.Value";
        default:
            return {};
    }
}

[[nodiscard]] std::string_view describe(FieldDomain domain) noexcept {
    switch (domain) {
        case Identifier:
            return "a named value";
        case Size:
            return "a pixel size or Fill";
        case Point:
            return "a pixel coordinate pair";
        case String:
            return "a quoted string";
        case TextKey:
            return "t(\"KEY\")";
        case TextKeyList:
            return "a non-empty list of t(\"KEY\") values";
        case ScreenRefList:
            return "a non-empty list of screen(\"ID\") values";
        case IconRefList:
            return "a non-empty list of icon(\"ID\") values";
        case PatientFieldList:
            return "a non-empty list of patient_field members: Name, DateOfBirth, Identifier";
        case ColorToken:
            return "Theme.Colors.<Token>";
        case ColorTokenList:
            return "a non-empty list of Theme.Colors.<Token> values";
        case ImageRef:
            return "img(\"ID\")";
        case IconRef:
            return "icon(\"ID\")";
        case UnitRef:
            return "unit(\"ID\")";
        case KeyboardRef:
            return "kbd(\"ID\")";
        case Quantity:
            return "an integer or decimal number of at most ten digits";
        case Number:
            return "a positive integer";
        case FieldDomain::Duration:
            return "N ms, N s, N min or N h";
        case NavigationName:
            return "screen(\"ID\"), Next, Previous or Back";
        case Degrees:
            return "a whole number of degrees";
        case DateLiteral:
            return "a date YYYY-MM-DD that exists";
        case ZoneList:
            return "a non-empty list of zone(LOW, HIGH, Theme.Colors.<Token>)";
        case RegionList:
            return "a non-empty list of region(\"ID\", Xpx, Ypx, Wpx, Hpx, \"REQUIREMENT\")";
        case CellKindList:
            return "a non-empty list of cell kinds";
        case StringList:
            return "a non-empty list of quoted strings";
        case CellKindName:
        case ScaleShapeName:
        case ScaleLabelsName:
        case ChartGridName:
        case WaveformGridName:
        case LabelPlacementName:
        case RepeatName:
        case ClockFormatName:
        case DurationFormatName:
        case SystemEventName:
        case DeviceStatusName:
        case AlignName:
        case DistributeName:
        case VerticalAlignName:
        case OverflowName:
        case OrientationName:
        case WrapName:
        case SelectionName:
        case QrCorrectionName:
        case SymbologyName:
        case KeypadKeysName:
        case MaskName:
        case DialogButtonsName:
        case DrawerEdgeName:
        case ConfirmModeName:
        case LockModeName:
        case UnlockGestureName:
        case QuantityConfirmName:
        case TransitionName:
        case EasingName:
            return "a named value";
        case TypographyToken:
            return "Theme.Typography.<Role>";
        case StrokeToken:
            return "Theme.Stroke.<Token>";
    }
    return "the field's declared value domain";
}

class Analyzer {
public:
    Analyzer(std::string file, SemanticInputs inputs) : file_{std::move(file)}, inputs_{inputs} {}

    /// The screen header (MEDUI-DEC-014, -015): the layout kind is a closed named value, and the
    /// `layout:` block has exactly `spacing` and `padding`.
    void analyzeHeader(const ast::Screen& screen) {
        if (screen.layoutKind.empty()) {
            return;  // a document-loaded screen with no layout; there is no header to hold to a rule
        }
        if (screen.layoutKind != "Vertical" && screen.layoutKind != "Horizontal") {
            report(Code::NamedValueOutsideSet, screen.layoutKindPosition,
                   std::format("layout kind '{}' is not one of Vertical, Horizontal", screen.layoutKind));
        }
        for (const ast::Field& field : screen.layout) {
            if (field.name != "spacing" && field.name != "padding") {
                report(Code::UnknownField, field.namePosition, std::format("'{}' is not a layout entry; the entries are spacing and padding", field.name));
            } else if (field.value != nullptr && field.value->kind == ast::ValueKind::Size) {
                analyzeRange(field, *field.value);
                if (field.name == "padding" && field.value->size.fill) {
                    report(Code::FieldValueKind, field.value->position, "field 'padding' is a pixel size; Fill is not one (MEDUI-DEC-015)");
                }
            }
        }
        if (screen.surface) {
            const ast::Point& surface = *screen.surface;
            if (surface.x < 1 || surface.x > maxWritten) {
                reportRange(surface.xPosition, "the surface width", surface.x, 1);
            }
            if (surface.y < 1 || surface.y > maxWritten) {
                reportRange(surface.yPosition, "the surface height", surface.y, 1);
            }
        }
        for (const std::string_view required : {"spacing", "padding"}) {
            if (!std::ranges::any_of(screen.layout, [required](const ast::Field& f) { return f.name == required; })) {
                report(Code::MissingRequiredField, screen.layoutPosition, std::format("the layout block needs '{}'", required));
            }
        }
    }

    /// A `PatientBanner`'s `fields` (#547, ADR-082): members of `patient_field`, each once, `Name` and another.
    void analyzePatientFields(const ast::Node& node) {
        if (node.component != "PatientBanner") {
            return;
        }
        const ast::Field* fields = fieldFor(node, "fields");
        if (fields == nullptr || fields->value == nullptr || !listContains(*fields->value, ast::ValueKind::Identifier)) {
            return;  // a missing or wrong-kind list is its own diagnostic
        }
        const auto& members = fields->value->list;
        bool        known   = true;
        for (std::size_t later = 0; later < members.size(); ++later) {
            if (!mdux::medui::patientFieldFromWire(members[later]->text).has_value()) {
                known = false;
                report(Code::NamedValueOutsideSet,
                       members[later]->position,
                       std::format("'{}' is not a patient_field: Name, DateOfBirth, Identifier", members[later]->text));
                continue;
            }
            for (std::size_t earlier = 0; earlier < later; ++earlier) {
                if (members[later]->text == members[earlier]->text) {
                    known = false;
                    report(Code::DuplicateListMember, members[later]->position, std::format("'fields' names '{}' twice", members[later]->text));
                    break;
                }
            }
        }
        const bool named = std::ranges::any_of(members, [](const std::shared_ptr<ast::Value>& member) {
            return member->text == mdux::medui::toWire(mdux::medui::PatientField::Name);
        });
        if (known && (!named || members.size() < 2)) {
            report(Code::PatientFieldsInsufficient, fields->value->position, "'fields' needs Name and at least one other identifier");
        }
        // The words the banner writes, keys no field names: each shown field's caption and both status words.
        const auto required = [&](std::string_view key) {
            ast::Value word = *fields->value;
            word.kind       = ast::ValueKind::TextKey;
            word.list.clear();
            word.text = std::string{key};
            analyzeTextKey(word, false);
        };
        for (const std::shared_ptr<ast::Value>& member : members) {
            if (const auto shown = mdux::medui::patientFieldFromWire(member->text); shown.has_value()) {
                required(mdux::medui::patientCaptionKey(*shown));
            }
        }
        required(mdux::medui::patientUnconfirmedKey);
        required(mdux::medui::patientUnavailableKey);
    }

    [[nodiscard]] static bool holdsPatientBanner(const ast::Node& node) {
        return node.component == "PatientBanner" || std::ranges::any_of(node.children, holdsPatientBanner);
    }

    /// One banner a screen (ADR-082): two are bound apart and could name two patients side by side.
    void analyzeOnePatientBanner(const ast::Node& node, std::size_t& banners) {
        if (node.component == "PatientBanner" && ++banners == 2) {
            report(Code::PatientBannersDiffer, node.position, "'PatientBanner' is the screen's second; a screen shows one patient's identity once");
        }
        for (const ast::Node& child : node.children) {
            analyzeOnePatientBanner(child, banners);
        }
    }

    /// `@patient_data` is written before `Screen` and nowhere else, takes no argument, and requires a banner
    /// (ADR-082). Any other annotation there, or this one on a node, would be read as nothing.
    void analyzePatientData(const ast::Screen& screen) {
        bool declared = false;
        for (const ast::Annotation& annotation : screen.annotations) {
            if (annotation.name != "patient_data" || !annotation.arguments.empty() || declared) {
                report(Code::ForbiddenConstruct,
                       annotation.position,
                       std::format("'@{}' here: a Screen takes @patient_data once, with no argument, and no other annotation", annotation.name));
                continue;
            }
            declared = true;
            if (std::ranges::none_of(screen.nodes, holdsPatientBanner)) {
                report(Code::PatientBannerMissing,
                       annotation.position,
                       std::format("screen '{}' is marked @patient_data and has no PatientBanner", screen.name));
            }
        }
        std::size_t banners = 0;
        for (const ast::Node& node : screen.nodes) {
            analyzePatientAnnotation(node);
            analyzeOnePatientBanner(node, banners);
        }
    }

    void analyzePatientAnnotation(const ast::Node& node) {
        for (const ast::Annotation& annotation : node.annotations) {
            if (annotation.name == "patient_data") {
                report(Code::ForbiddenConstruct, annotation.position, "@patient_data marks the whole screen: write it before 'Screen'");
            }
        }
        for (const ast::Node& child : node.children) {
            analyzePatientAnnotation(child);
        }
    }

    /// The components a role may be gated off from (#550, ADR-085): leaves a role can do without. It is the list
    /// `mdux::medui::mayBeRoleGated()` states over compiled payloads, which `validate()` holds the package to.
    [[nodiscard]] static bool mayBeGated(std::string_view component) noexcept {
        static constexpr std::array<std::string_view, 10> admitted{
            "Button", "IconButton", "Label", "Paragraph", "Divider", "Checkbox", "Switch", "ToggleButton", "Slider", "Stepper"};
        return std::ranges::contains(admitted, component);
    }

    /// `@roles(NAME, ...)` (#550, ADR-085): at least one name, each once, each in the recipe's closed set, on a node that
    /// may be gated, directly in the screen or in a layout container, which is neither `@safety_critical` nor where the
    /// screen starts its focus. Every other rule that would make a node required is a node kind the list leaves out.
    void analyzeRoles(const ast::Screen& screen) {
        std::string_view initial;
        for (const ast::Field& field : screen.focus) {
            if (field.name == "initial_focus" && field.value != nullptr) {
                initial = field.value->text;
            }
        }
        for (const ast::Node& node : screen.nodes) {
            analyzeRolesOf(node, true, initial);
        }
    }

    void analyzeRolesOf(const ast::Node& node, bool containersOnly, std::string_view initial) {
        for (const ast::Annotation& annotation : node.annotations) {
            if (annotation.name != "roles") {
                continue;
            }
            if (annotation.arguments.empty()) {
                report(Code::RoleListEmpty, annotation.position, "'@roles' names no role");
            }
            std::vector<std::string_view> seen;
            for (const ast::Field& argument : annotation.arguments) {
                if (argument.name != "role" || argument.value == nullptr || argument.value->kind != ast::ValueKind::Identifier) {
                    report(Code::ForbiddenConstruct, argument.namePosition, "'@roles' takes role names, written bare: @roles(service)");
                    continue;
                }
                const std::string_view name = argument.value->text;
                if (std::ranges::contains(seen, name)) {
                    report(Code::DuplicateRole, argument.value->position, std::format("role '{}' is named twice in '@roles'", name));
                    continue;
                }
                seen.push_back(name);
                if (inputs_.resources != ResourcePolicy::Skipped && !std::ranges::contains(inputs_.roleNames, name)) {
                    report(Code::UnknownResourceId, argument.value->position, std::format("role '{}' is not in the recipe's closed [roles] set", name));
                }
            }
            const ast::Field* id = fieldFor(node, "id");
            const bool        critical = std::ranges::any_of(node.annotations, [](const ast::Annotation& other) { return other.name == "safety_critical"; });
            if (!mayBeGated(node.component) || !containersOnly || critical || !node.children.empty()
                || (id != nullptr && id->value != nullptr && !initial.empty() && id->value->text == initial)) {
                report(Code::RoleGateNotAdmitted,
                       annotation.position,
                       std::format("a {} cannot be gated to roles{}",
                                   node.component,
                                   critical ? ": it is @safety_critical, which no role may be without" : ""));
            }
        }
        const bool layout = node.component == "Row" || node.component == "Column" || node.component == "Grid" || node.component == "Overlay";
        for (const ast::Node& child : node.children) {
            analyzeRolesOf(child, containersOnly && layout, initial);
        }
    }

    [[nodiscard]] SemanticResult run(const ast::Screen& screen) {
        analyzeHeader(screen);
        analyzePatientData(screen);
        analyzeRoles(screen);
        for (const ast::Node& node : screen.nodes) {
            analyzeNode(node);
        }
        std::size_t dialogs = 0;
        for (const ast::Node& node : screen.nodes) {
            analyzeDialogCount(node, dialogs);
        }
        std::size_t switchers = 0;
        for (const ast::Node& node : screen.nodes) {
            analyzePaged(node, switchers, {});
        }
        std::size_t notices = 0;
        for (const ast::Node& node : screen.nodes) {
            analyzeNoticePlace(node, {}, notices);
        }
        analyzeQuantityKeypads(screen.nodes);
        analyzeLimitPlacement(screen.nodes);
        if (std::ranges::any_of(screen.nodes, [](const ast::Node& node) { return holdsCriticalButton(node); })) {
            for (const ast::Node& node : screen.nodes) {
                analyzeCriticalMotion(node);
            }
        }
        return SemanticResult{.diagnostics = std::move(diagnostics_)};
    }

private:
    void report(Code code, ast::Position position, std::string message) {
        diagnostics_.push_back(diagnose(code, file_, position.line, position.column, std::move(message)));
    }

    [[nodiscard]] static bool holdsCriticalButton(const ast::Node& node) {
        return node.component == "CriticalButton" || node.component == "ConfirmAction"
               || std::ranges::any_of(node.children, [](const ast::Node& child) { return holdsCriticalButton(child); });
    }

    /// The members a `ConfirmAction`'s mode requires and refuses (#540, ADR-075). Each member belongs to one mode,
    /// so none is ever read and ignored.
    void analyzeConfirm(const ast::Node& node) {
        if (node.component != "ConfirmAction") {
            return;
        }
        const ast::Field* mode  = fieldFor(node, "mode");
        const auto        known = mode != nullptr && mode->value != nullptr ? mdux::medui::confirmModeFromWire(mode->value->text) : std::nullopt;
        if (!known.has_value()) {
            return;  // said of the field itself
        }
        const auto member = [&](std::string_view name, mdux::medui::ConfirmMode of) {
            const ast::Field* found = fieldFor(node, name);
            if (*known == of && found == nullptr) {
                report(Code::ConditionalFieldMissing,
                       mode->value->position,
                       std::format("'{}' is required when 'mode' is {}", name, mdux::medui::toWire(of)));
            } else if (*known != of && found != nullptr && found->value != nullptr) {
                report(Code::RangeInconsistent,
                       found->value->position,
                       std::format("'{}' applies only to 'mode: {}'", name, mdux::medui::toWire(of)));
            }
        };
        member("hold", mdux::medui::ConfirmMode::HoldToConfirm);
        member("confirm_label", mdux::medui::ConfirmMode::TwoStep);
        member("timeout", mdux::medui::ConfirmMode::TwoStep);
        const auto timed = [this, &node](std::string_view name, std::uint32_t least, std::uint32_t most, const auto& admitted) {
            const ast::Field* found = fieldFor(node, name);
            if (found == nullptr || found->value == nullptr) {
                return;
            }
            const auto length = ast::durationMs(*found->value);
            if (length.has_value() && (*length < 0 || *length > most || !admitted(static_cast<std::uint32_t>(*length)))) {
                report(Code::MotionTimingOutOfRange,
                       found->value->position,
                       std::format("'{}' is {} ms; it is {} to {} ms, a multiple of {} ms", name, *length, least, most, mdux::medui::animationStepMs));
            }
        };
        timed("hold", mdux::medui::minConfirmHoldMs, mdux::medui::maxConfirmHoldMs, mdux::medui::isConfirmHold);
        timed("timeout", mdux::medui::minConfirmTimeoutMs, mdux::medui::maxConfirmTimeoutMs, mdux::medui::isConfirmTimeout);
        const ast::Field* label = fieldFor(node, "label");
        const ast::Field* armed = fieldFor(node, "confirm_label");
        if (*known == mdux::medui::ConfirmMode::TwoStep && label != nullptr && label->value != nullptr && armed != nullptr && armed->value != nullptr
            && armed->value->kind == ast::ValueKind::TextKey && label->value->text == armed->value->text) {
            report(Code::ConfirmWordsNotDistinct,
                   armed->value->position,
                   std::format("'confirm_label' is the key of 'label', '{}': an armed control would look unarmed", armed->value->text));
        }
    }

    /// A `ScreenLock`'s `hold` (#548, ADR-083) belongs to `HoldToUnlock`, and the words it writes without a field
    /// naming them are in every approved locale.
    void analyzeLock(const ast::Node& node) {
        if (node.component != "ScreenLock") {
            return;
        }
        for (const ast::Annotation& annotation : node.annotations) {
            if (annotation.name == "safety_critical") {
                report(Code::AnnotationNotAllowed,
                       annotation.position,
                       "a ScreenLock draws nothing while open, so no golden can pin it; its 'requirement' traces it");
            }
        }
        const ast::Field* unlock = fieldFor(node, "unlock");
        const auto known = unlock != nullptr && unlock->value != nullptr ? mdux::medui::unlockGestureFromWire(unlock->value->text) : std::nullopt;
        const ast::Field* hold = fieldFor(node, "hold");
        if (known == mdux::medui::UnlockGesture::HoldToUnlock && hold == nullptr) {
            report(Code::ConditionalFieldMissing, unlock->value->position, "'hold' is required when 'unlock' is HoldToUnlock");
        }
        if (known == mdux::medui::UnlockGesture::SlideToUnlock && hold != nullptr && hold->value != nullptr) {
            report(Code::RangeInconsistent, hold->value->position, "'hold' applies only to 'unlock: HoldToUnlock'");
        }
        if (hold != nullptr && hold->value != nullptr) {
            const auto length = ast::durationMs(*hold->value);
            if (length.has_value()
                && (*length < 0 || *length > mdux::medui::maxUnlockHoldMs || !mdux::medui::isUnlockHold(static_cast<std::uint32_t>(*length)))) {
                report(Code::MotionTimingOutOfRange,
                       hold->value->position,
                       std::format("'hold' is {} ms; it is {} to {} ms, a multiple of {} ms",
                                   *length,
                                   mdux::medui::minUnlockHoldMs,
                                   mdux::medui::maxUnlockHoldMs,
                                   mdux::medui::animationStepMs));
            }
        }
        const ast::Field* mode = fieldFor(node, "mode");
        const auto        locking = mode != nullptr && mode->value != nullptr ? mdux::medui::lockModeFromWire(mode->value->text) : std::nullopt;
        if (!locking.has_value()) {
            return;  // said of the field itself
        }
        const auto required = [&](std::string_view key) {
            ast::Value word = *mode->value;
            word.kind       = ast::ValueKind::TextKey;
            word.text       = std::string{key};
            analyzeTextKey(word, false);
        };
        required(mdux::medui::lockStateKey(*locking));
        if (known == mdux::medui::UnlockGesture::HoldToUnlock) {
            required(mdux::medui::lockReleaseKey);
        }
    }

    /// Nothing is activatable while a transition runs, so a screen with a CriticalButton declares none (MDUX-X037).
    void analyzeCriticalMotion(const ast::Node& node) {
        if (const ast::Field* transition = fieldFor(node, "transition"); transition != nullptr && transition->value != nullptr) {
            report(Code::CriticalActionMoves,
                   transition->value->position,
                   std::format("'transition' on '{}' of a screen with a CriticalButton or ConfirmAction: it would take no press while the transition runs",
                               node.component));
        }
        for (const ast::Node& child : node.children) {
            analyzeCriticalMotion(child);
        }
    }

    /// A `Toast` is the screen's only one and an unpositioned child of an `Overlay` (#536, ADR-074): `MDUX-X045`.
    void analyzeNoticePlace(const ast::Node& node, std::string_view parent, std::size_t& notices) {
        if (node.component == "Toast") {
            if (++notices > 1) {
                report(Code::NoticeMisplaced, node.position, "'Toast' is the screen's second; a screen has one notice region");
            }
            if (parent != "Overlay" || fieldFor(node, "position") != nullptr) {
                report(Code::NoticeMisplaced, node.position, "a Toast is a child of an Overlay, placed by the Overlay's align and valign, with no position");
            }
        }
        for (const ast::Node& child : node.children) {
            analyzeNoticePlace(child, node.component, notices);
        }
    }

    /// The rules of a `Toast` (#536, ADR-074): it carries nothing safety related, its queue and messages are bounded,
    /// its messages distinct, and its times come from their closed ranges.
    void analyzeNotice(const ast::Node& node) {
        if (node.component != "Toast") {
            return;
        }
        const auto carries = [this](ast::Position position, std::string_view what) {
            report(Code::NoticeCarriesSafetyInformation, position, std::format("a Toast {}; a notice expires and can be missed", what));
        };
        for (const ast::Annotation& annotation : node.annotations) {
            if (annotation.name == "safety_critical") {
                carries(annotation.position, "is annotated @safety_critical");
            }
        }
        if (const ast::Field* requirement = fieldFor(node, "requirement"); requirement != nullptr) {
            carries(requirement->namePosition, "declares a requirement");
        }
        if (const ast::Field* messages = fieldFor(node, "messages");
            messages != nullptr && messages->value != nullptr && listContains(*messages->value, ast::ValueKind::TextKey)) {
            const auto& keys = messages->value->list;
            if (keys.size() > mdux::medui::maxNoticeMessages) {
                report(Code::DeclaredBoundExceedsLimit,
                       messages->value->position,
                       std::format("'messages' holds {} keys; at most {} are carried", keys.size(), mdux::medui::maxNoticeMessages));
            }
            for (std::size_t later = 1; later < keys.size(); ++later) {
                for (std::size_t earlier = 0; earlier < later; ++earlier) {
                    if (keys[later]->text == keys[earlier]->text) {
                        report(Code::DuplicateListMember, keys[later]->position, std::format("'messages' names the key '{}' twice", keys[later]->text));
                        return;
                    }
                }
            }
        }
        if (const ast::Field* queue = fieldFor(node, "queue");
            queue != nullptr && queue->value != nullptr && queue->value->kind == ast::ValueKind::Number
            && (queue->value->number < 1 || queue->value->number > static_cast<std::int64_t>(mdux::medui::maxNoticeQueue))) {
            report(Code::DeclaredBoundExceedsLimit,
                   queue->value->position,
                   std::format("'queue' is {}; it holds 1 to {} notices", queue->value->number, mdux::medui::maxNoticeQueue));
        }
        const auto timed = [this, &node](std::string_view name, std::uint32_t least, std::uint32_t most, const auto& admitted) {
            const ast::Field* found = fieldFor(node, name);
            if (found == nullptr || found->value == nullptr) {
                return;
            }
            const auto length = ast::durationMs(*found->value);
            if (length.has_value() && (*length < 0 || *length > most || !admitted(static_cast<std::uint32_t>(*length)))) {
                report(Code::MotionTimingOutOfRange,
                       found->value->position,
                       std::format("'{}' is {} ms; it is {} to {} ms, a multiple of {} ms", name, *length, least, most, mdux::medui::animationStepMs));
            }
        };
        timed("duration", mdux::medui::minNoticeDurationMs, mdux::medui::maxNoticeDurationMs, mdux::medui::isNoticeDuration);
        timed("fade_duration", mdux::medui::minTransitionMs, mdux::medui::maxTransitionMs, mdux::medui::isTransitionDuration);
        const ast::Field* transition = fieldFor(node, "transition");
        const ast::Field* fade       = fieldFor(node, "fade_duration");
        const ast::Field* easing     = fieldFor(node, "easing");
        if (transition != nullptr && (fade == nullptr || easing == nullptr) && transition->value != nullptr) {
            report(Code::ConditionalFieldMissing, transition->value->position, "'fade_duration' and 'easing' are required with 'transition'");
        }
        for (const ast::Field* part : {fade, easing}) {
            if (transition == nullptr && part != nullptr && part->value != nullptr) {
                report(Code::RangeInconsistent, part->value->position, std::format("'{}' applies only with 'transition'", part->name));
            }
        }
    }

    /// One dialog a screen: with two, which one a cancel answers would be undefined (MDUX-X032).
    void analyzeDialogCount(const ast::Node& node, std::size_t& dialogs) {
        if (mdux::medui::dialogKindFromWire(node.component).has_value() && ++dialogs > 1) {
            report(Code::MultipleDialogs, node.position, std::format("'{}' is the screen's second dialog", node.component));
        }
        for (const ast::Node& child : node.children) {
            analyzeDialogCount(child, dialogs);
        }
    }

    /// The rules of `Tabs`, `Pager` (#532, ADR-070) and `Wizard` (#535, ADR-073): one a screen, one container per page, and nothing in a
    /// page that must stay on screen. `holder` is the switcher around `node`, or empty.
    void analyzePaged(const ast::Node& node, std::size_t& switchers, std::string_view holder) {
        const bool paged  = mdux::medui::pagedKindFromWire(node.component).has_value();
        const bool drawer = node.component == "Drawer";  // hides its content while closed (ADR-072)
        if (!holder.empty()) {
            analyzeHidden(node, holder);
        }
        if (paged || drawer) {
            if (!holder.empty() || ++switchers > 1) {
                report(Code::MultiplePagedContainers,
                       node.position,
                       std::format("'{}' is the screen's second Tabs, Pager, Wizard or Drawer, or is inside one", node.component));
            }
        }
        if (paged) {
            analyzePageCount(node);
        }
        for (const ast::Node& child : node.children) {
            if (paged && child.component != "Column" && child.component != "Grid" && child.component != "Overlay" && child.component != "Card") {
                report(Code::ForbiddenConstruct,
                       child.position,
                       std::format("a page of '{}' is a Column, Grid, Overlay or Card, not '{}'", node.component, child.component));
            }
            analyzePaged(child, switchers, paged || drawer ? std::string_view{node.component} : holder);
        }
    }

    void analyzeHidden(const ast::Node& node, std::string_view holder) {
        // The closed set `mayBeHidden()` refuses, by name, since no payload exists yet.
        static constexpr std::array<std::string_view, 39> visibleAlways{
            "CriticalButton", "SignalTrace", "VulkanViewport", "NumericDisplay", "Clock",       "StatusIndicator", "ProgressBar",
            "Bar",            "ArcGauge",    "Scale",          "ActivityIndicator", "LineChart", "BarChart",       "ScatterChart", "TrendChart",
            "Table",          "List",        "QrCode",         "Barcode",        "AlarmBanner", "AlarmList",       "ParameterTile",
            "Dialog",         "MessageBox",  "Message",        "Tabs",           "Pager",     "Wizard",          "Toast",
            "ConfirmAction",  "QuantityInput", "LimitEditor", "SweepWaveform",   "Timer",           "Countdown", "Stopwatch",  "DeviceStatus",
            "PatientBanner",  "ScreenLock"};
        const bool critical = std::ranges::any_of(node.annotations, [](const ast::Annotation& annotation) { return annotation.name == "safety_critical"; });
        // A drawer is itself a popup, so it holds no list that would open over it.
        const bool dropdown = holder == "Drawer" && node.component == "Dropdown";
        if (!critical && !dropdown && std::ranges::find(visibleAlways, std::string_view{node.component}) == visibleAlways.end()) {
            return;
        }
        if (mdux::medui::pagedKindFromWire(node.component).has_value() || node.component == "Drawer") {
            return;  // reported as a second switcher
        }
        report(Code::NodeMayNotBeHidden,
               node.position,
               std::format("'{}'{} is inside '{}', which can hide it", node.component, critical ? ", marked @safety_critical," : "", holder));
    }

    void analyzePageCount(const ast::Node& node) {
        // `Tabs` and `Wizard` name one key per child; a `Pager` declares the number.
        const bool        tabs   = node.component != "Pager";
        const char* const listed = node.component == "Wizard" ? "steps" : "tabs";
        const std::size_t most   = tabs ? mdux::medui::maxTabs : mdux::medui::maxPages;
        const ast::Field* field  = fieldFor(node, tabs ? listed : "pages");
        if (field == nullptr || field->value == nullptr) {
            return;
        }
        std::size_t declared = 0;
        if (tabs) {
            if (!listContains(*field->value, ast::ValueKind::TextKey)) {
                return;
            }
            const auto& keys = field->value->list;
            declared         = keys.size();
            for (std::size_t later = 1; later < keys.size(); ++later) {
                for (std::size_t earlier = 0; earlier < later; ++earlier) {
                    if (keys[later]->text == keys[earlier]->text) {
                        report(Code::DuplicateListMember, keys[later]->position, std::format("'{}' names the key '{}' twice", listed, keys[later]->text));
                        return;
                    }
                }
            }
        } else if (field->value->kind != ast::ValueKind::Number || field->value->number <= 0) {
            return;
        } else {
            declared = static_cast<std::size_t>(field->value->number);
        }
        if (declared != node.children.size()) {
            report(Code::ListLengthMismatch,
                   field->value->position,
                   std::format("'{}' declares {} page(s) and the component holds {} child(ren)", tabs ? listed : "pages", declared, node.children.size()));
        }
        if (declared < mdux::medui::leastPages || declared > most) {
            report(Code::DeclaredBoundExceedsLimit,
                   field->value->position,
                   std::format("a {} takes {} to {} pages, not {}", node.component, mdux::medui::leastPages, most, declared));
        }
    }

    /// A dialog's answers draw fixed keys no field names (#533), so their presence in every approved locale is
    /// checked here, at the `buttons` value that asks for them.
    void analyzeDialogAnswers(const ast::Node& node) {
        const ast::Field* buttons = mdux::medui::dialogKindFromWire(node.component).has_value() ? fieldFor(node, "buttons") : nullptr;
        if (buttons == nullptr || buttons->value == nullptr) {
            return;
        }
        const auto set = mdux::medui::dialogButtonsFromWire(buttons->value->text);
        if (!set.has_value()) {
            return;  // reported as a value outside the set
        }
        for (std::size_t answer = 0; answer < mdux::medui::dialogAnswers(*set); ++answer) {
            ast::Value word = *buttons->value;
            word.kind       = ast::ValueKind::TextKey;
            word.text       = std::string{mdux::medui::dialogAnswerKey(*set, answer)};
            analyzeTextKey(word, false);
        }
    }

    /// An alarm component's priority words draw fixed keys no field names (#537), and its rows and messages are
    /// bounded. The words are checked at the `messages` field's position.
    void analyzeAlarm(const ast::Node& node) {
        if (node.component == "ParameterTile") {
            if (const ast::Field* label = fieldFor(node, "label"); label != nullptr && label->value != nullptr) {
                analyzeAlarmWords(*label->value);
            }
            return;
        }
        if (!mdux::medui::alarmKindFromWire(node.component).has_value()) {
            return;
        }
        if (const ast::Field* rows = fieldFor(node, "max_rows");
            rows != nullptr && rows->value != nullptr && rows->value->kind == ast::ValueKind::Number
            && rows->value->number > static_cast<std::int64_t>(mdux::medui::maxAlarmRows)) {
            report(Code::DeclaredBoundExceedsLimit,
                   rows->value->position,
                   std::format("'max_rows' is {}; at most {} alarms are drawn", rows->value->number, mdux::medui::maxAlarmRows));
        }
        const ast::Field* messages = fieldFor(node, "messages");
        if (messages == nullptr || messages->value == nullptr) {
            return;  // MEDUI-E012, already reported
        }
        if (messages->value->list.size() > mdux::medui::maxAlarmMessages) {
            report(Code::DeclaredBoundExceedsLimit,
                   messages->value->position,
                   std::format("'messages' holds {} keys; at most {} are carried", messages->value->list.size(), mdux::medui::maxAlarmMessages));
        }
        analyzeAlarmWords(*messages->value);
    }

    /// The three priority words, keys no field names, checked in every approved locale at `at`'s position.
    void analyzeAlarmWords(const ast::Value& at) {
        for (const mdux::medui::AlarmPriority priority : mdux::medui::alarmPriorities) {
            ast::Value word = at;
            word.kind       = ast::ValueKind::TextKey;
            word.list.clear();
            word.text = std::string{mdux::medui::alarmWordKey(priority)};
            analyzeTextKey(word, false);
        }
    }

    /// A `Message` names a message of the text packages; every other component names a string.
    void analyzeTextKey(const ast::Value& value, bool message) {
        // Asked for, never inferred. An empty package span still means "an approved set with no
        // locale in it" - so every key is absent from all of them - and only a caller that says so
        // explicitly gets the check skipped. Reading permission out of the span would have handed
        // every other caller a weaker check with nothing in the result to say so.
        if (inputs_.locales == LocalePolicy::Skipped) {
            return;
        }

        std::vector<std::string_view> missingLocales;
        bool                          foundAnywhere = false;
        for (const mdux::text::TextPackage& package : inputs_.textPackages) {
            if (message ? package.findMessage(value.text) != nullptr : package.find(value.text) != nullptr) {
                foundAnywhere = true;
            } else {
                missingLocales.push_back(package.locale);
            }
        }
        if (!foundAnywhere) {
            report(Code::UnknownTextKey, value.position, std::format("text key '{}' is absent from every approved locale", value.text));
            return;
        }
        for (std::string_view locale : missingLocales) {
            report(Code::TextKeyMissingForLocale, value.position, std::format("text key '{}' is missing for approved locale '{}'", value.text, locale));
        }
    }

    void analyzeText(const ast::Value& value, FieldDomain domain, bool message) {
        if (domain == TextKeyList && value.kind == ast::ValueKind::List) {
            if (value.list.empty()) {
                report(Code::FieldValueKind, value.position, std::format("text field requires {}", describe(domain)));
                return;
            }
            for (const std::shared_ptr<ast::Value>& element : value.list) {
                if (element == nullptr) {
                    report(Code::FieldValueKind, value.position, std::format("text field requires {}", describe(domain)));
                } else if (element->kind == ast::ValueKind::String) {
                    report(Code::HardcodedString, element->position, "literal text cannot be checked against every approved locale");
                } else if (element->kind != ast::ValueKind::TextKey) {
                    report(Code::FieldValueKind, element->position, std::format("text field requires {}", describe(domain)));
                } else {
                    analyzeTextKey(*element, message);
                }
            }
            return;
        }
        if (value.kind == ast::ValueKind::String) {
            report(Code::HardcodedString, value.position, "literal text cannot be checked against every approved locale");
            return;
        }
        if (!matches(value, domain)) {
            report(Code::FieldValueKind, value.position, std::format("text field requires {}", describe(domain)));
            return;
        }
        analyzeTextKey(value, message);
    }

    void analyzeColor(const ast::Value& value, FieldDomain domain) {
        if (!matches(value, domain)) {
            report(Code::FieldValueKind, value.position, std::format("colour field requires {}", describe(domain)));
            return;
        }
        const auto check = [&](const ast::Value& token) {
            if (std::ranges::find(inputs_.themeTokens, token.text) == inputs_.themeTokens.end()) {
                report(Code::UnknownColorToken, token.position, std::format("theme token '{}' is not in the governed table", token.text));
            }
        };
        if (domain == ColorToken) {
            check(value);
        } else {
            for (const std::shared_ptr<ast::Value>& element : value.list) {
                check(*element);
            }
        }
    }

    /// A `zones:` list (#490): its shape (MEDUI-E033) and each zone's colour (MEDUI-E030).
    void analyzeZoneList(const ast::Field& field, const ast::Value& value) {
        if (!matches(value, ZoneList)) {
            report(Code::FieldValueKind, value.position, std::format("field '{}' requires {}", field.name, describe(ZoneList)));
            return;
        }
        for (const std::shared_ptr<ast::Value>& zone : value.list) {
            analyzeColor(*zone->list[2], ColorToken);
        }
    }

    /// A `regions:` list (#549, ADR-084), as far as the source alone decides it: every region has an ID and a
    /// requirement of its own, one ID names one region, and no two regions share a pixel. Whether each lies inside
    /// its image takes the image's extent, which the compile has and this does not.
    void analyzeRegionList(const ast::Field& field, const ast::Value& value) {
        if (!matches(value, RegionList)) {
            report(Code::FieldValueKind, value.position, std::format("field '{}' requires {}", field.name, describe(RegionList)));
            return;
        }
        if (value.list.size() > mdux::medui::maxRegions) {
            report(Code::DeclaredBoundExceedsLimit,
                   value.position,
                   std::format("'{}' lists {} regions; the limit is {}", field.name, value.list.size(), mdux::medui::maxRegions));
            return;
        }
        std::vector<std::pair<std::string_view, mdux::medui::RegionHit>> accepted;
        for (const std::shared_ptr<ast::Value>& element : value.list) {
            const ast::Value& id          = *element->list[0];
            const ast::Value& requirement = *element->list[5];
            bool              usable      = true;
            for (const ast::Value* name : {&id, &requirement}) {
                if (isBlankString(name->text)) {
                    report(Code::FieldValueKind, name->position, "a region needs an ID and a requirement that are not blank");
                    usable = false;
                }
            }
            // The ID is also the key of the region's name (ADR-084).
            if (!isBlankString(id.text)) {
                ast::Value key = id;
                key.kind       = ast::ValueKind::TextKey;
                analyzeTextKey(key, false);
            }
            std::array<std::int64_t, 4> extent{};
            for (std::size_t member = 0; member < extent.size(); ++member) {
                const ast::Value& written = *element->list[member + 1];
                extent[member]            = written.size.pixels;
                if (extent[member] > mdux::medui::maxRegionCoordinate) {
                    report(Code::DeclaredBoundExceedsLimit,
                           written.position,
                           std::format("{}px is above the {}px a region's coordinate may reach", extent[member], mdux::medui::maxRegionCoordinate));
                    usable = false;
                }
            }
            if (!usable) {
                continue;
            }
            if (extent[2] < mdux::medui::regionMinimumExtent || extent[3] < mdux::medui::regionMinimumExtent) {
                report(Code::RegionTooSmall,
                       element->position,
                       std::format("region '{}' is {}x{}; the least a region's outlines fit in is {}x{}",
                                   id.text,
                                   extent[2],
                                   extent[3],
                                   mdux::medui::regionMinimumExtent,
                                   mdux::medui::regionMinimumExtent));
                continue;
            }
            const mdux::medui::RegionHit region{.textKey = id.text,
                                                .x       = static_cast<std::int32_t>(extent[0]),
                                                .y       = static_cast<std::int32_t>(extent[1]),
                                                .width   = static_cast<std::int32_t>(extent[2]),
                                                .height  = static_cast<std::int32_t>(extent[3])};
            if (std::ranges::any_of(accepted, [&](const auto& earlier) { return earlier.first == id.text; })) {
                report(Code::DuplicateListMember, id.position, std::format("'{}' names the region '{}' twice", field.name, id.text));
                continue;
            }
            for (const auto& [earlierId, earlier] : accepted) {
                if (mdux::medui::regionsOverlap(earlier, region)) {
                    report(Code::OverlappingRegions, element->position, std::format("regions '{}' and '{}' share pixels", earlierId, id.text));
                    break;
                }
            }
            accepted.emplace_back(id.text, region);
        }
    }

    /// `spec/component-model.md`, "Resource identifiers": an `Image` `source:` and a
    /// `NumericDisplay` `template:` name a baked resource. One that does not resolve against the
    /// declared set is `MEDUI-E035`, with the kind named. A `TextInput` `charset:` name resolves
    /// against `charsets` the same way (MEDUI-DEC-018); an omitted `charset` leaves the accepted set
    /// to the implementation and is not checked.
    void analyzeResourceId(std::string_view component, const ast::Field& field, FieldDomain domain) {
        if (inputs_.resources == ResourcePolicy::Skipped) {
            return;
        }
        const auto unresolved = [](std::span<const std::string_view> declared, std::string_view id) {
            return std::ranges::find(declared, id) == declared.end();
        };
        if (domain == ImageRef && field.value->kind == ast::ValueKind::ImageRef && unresolved(inputs_.imageIds, field.value->text)) {
            report(Code::UnknownResourceId, field.value->position, std::format("image identifier '{}' does not resolve to a baked image", field.value->text));
            return;
        }
        if (domain == IconRef && field.value->kind == ast::ValueKind::IconRef && unresolved(inputs_.iconIds, field.value->text)) {
            report(Code::UnknownResourceId, field.value->position, std::format("symbol identifier '{}' does not resolve to a baked symbol", field.value->text));
            return;
        }
        if (domain == IconRefList && field.value->kind == ast::ValueKind::List) {
            for (const std::shared_ptr<ast::Value>& element : field.value->list) {
                if (element != nullptr && element->kind == ast::ValueKind::IconRef && unresolved(inputs_.iconIds, element->text)) {
                    report(Code::UnknownResourceId, element->position, std::format("symbol identifier '{}' does not resolve to a baked symbol", element->text));
                }
            }
            return;
        }
        if (domain == UnitRef && field.value->kind == ast::ValueKind::UnitRef && unresolved(inputs_.unitIds, field.value->text)) {
            report(Code::UnknownResourceId, field.value->position, std::format("unit identifier '{}' does not resolve to the baked unit table", field.value->text));
            return;
        }
        if ((component == "TextInput" || component == "TextArea") && field.name == "charset" && field.value->kind == ast::ValueKind::Identifier
            && unresolved(inputs_.charsets, field.value->text)) {
            report(Code::UnknownResourceId, field.value->position, std::format("charset '{}' does not resolve to a declared character set", field.value->text));
            return;
        }
        if (domain == KeyboardRef && field.value->kind == ast::ValueKind::KeyboardRef && unresolved(inputs_.keyboardIds, field.value->text)) {
            report(Code::UnknownResourceId,
                   field.value->position,
                   std::format("keyboard layout '{}' is not one the recipe lists", field.value->text));
            return;
        }
        if (domain == StringList && field.name == "templates" && field.value->kind == ast::ValueKind::List) {
            for (const std::shared_ptr<ast::Value>& element : field.value->list) {
                if (element != nullptr && element->kind == ast::ValueKind::String && unresolved(inputs_.numericTemplateNames, element->text)) {
                    report(Code::UnknownResourceId,
                           element->position,
                           std::format("template identifier '{}' does not resolve to a baked numeric template", element->text));
                }
            }
            return;
        }
        if ((component == "NumericDisplay" || component == "ParameterTile" || component == "QuantityInput") && field.name == "template" && field.value->kind == ast::ValueKind::String
            && unresolved(inputs_.numericTemplateNames, field.value->text)) {
            report(Code::UnknownResourceId,
                   field.value->position,
                   std::format("template identifier '{}' does not resolve to a baked numeric template", field.value->text));
        }
    }

    void reportRange(const ast::Position& at, std::string_view what, std::int64_t value, std::int64_t minimum) {
        report(Code::FieldValueKind,
               at,
               std::format("{} is {}; written integers are {} to {} (MEDUI-DEC-015)", what, value, minimum, maxWritten));
    }

    /// The numeric ranges of MEDUI-DEC-015, for a value whose kind already matched its field.
    void analyzeRange(const ast::Field& field, const ast::Value& value) {
        const std::string what = std::format("field '{}'", field.name);
        switch (value.kind) {
            case ast::ValueKind::Size: {
                const bool dimension = field.name == "width" || field.name == "height";
                if (value.size.fill) {
                    if (field.name == "spacing") {
                        report(Code::FieldValueKind, value.position, "field 'spacing' is a pixel size; Fill is not one (MEDUI-DEC-015)");
                    }
                } else if (value.size.pixels > maxWritten || value.size.pixels < (dimension ? 1 : 0)) {
                    reportRange(value.position, what, value.size.pixels, dimension ? 1 : 0);
                }
                return;
            }
            case ast::ValueKind::Point:
                if (value.point.x < 0 || value.point.x > maxWritten) {
                    reportRange(value.point.xPosition, what + " x coordinate", value.point.x, 0);
                }
                if (value.point.y < 0 || value.point.y > maxWritten) {
                    reportRange(value.point.yPosition, what + " y coordinate", value.point.y, 0);
                }
                return;
            case ast::ValueKind::Number:
                if (value.number > maxWritten) {
                    reportRange(value.position, what, value.number, 1);
                }
                return;
            default:
                return;
        }
    }

    /// A `DeviceStatus` (#546, ADR-081): one symbol per state, a bounded list, and no two states with the same
    /// key or symbol. One key in two colours is MDUX-X002, which `analyzeStateColors()` reports.
    void analyzeDeviceStatus(const ast::Node& node) {
        if (node.component != "DeviceStatus") {
            return;
        }
        const ast::Field* states = fieldFor(node, "states");
        if (states == nullptr || states->value == nullptr || !listContains(*states->value, ast::ValueKind::TextKey)) {
            return;  // a missing or wrong-kind list is its own diagnostic
        }
        const auto& keys = states->value->list;
        if (keys.size() > mdux::medui::maxDeviceStates) {
            report(Code::DeclaredBoundExceedsLimit,
                   states->value->position,
                   std::format("'states' holds {} states; at most {} are carried", keys.size(), mdux::medui::maxDeviceStates));
        }
        const ast::Field* colors = fieldFor(node, "colors");
        const bool        tinted = colors != nullptr && colors->value != nullptr && colors->value->kind == ast::ValueKind::List
                            && colors->value->list.size() == keys.size();
        for (std::size_t later = 1; later < keys.size(); ++later) {
            for (std::size_t earlier = 0; earlier < later; ++earlier) {
                if (keys[later]->text == keys[earlier]->text && (!tinted || colors->value->list[later]->text == colors->value->list[earlier]->text)) {
                    report(Code::DuplicateListMember, keys[later]->position, std::format("'states' names the key '{}' twice", keys[later]->text));
                    break;
                }
            }
        }
        const ast::Field* icons = fieldFor(node, "icons");
        if (icons == nullptr || icons->value == nullptr || !listContains(*icons->value, ast::ValueKind::IconRef)) {
            return;
        }
        const auto& symbols = icons->value->list;
        if (symbols.size() != keys.size()) {
            report(Code::ListLengthMismatch,
                   icons->value->position,
                   std::format("'icons' holds {} symbol(s) for {} state(s)", symbols.size(), keys.size()));
            return;
        }
        for (std::size_t later = 1; later < symbols.size(); ++later) {
            for (std::size_t earlier = 0; earlier < later; ++earlier) {
                if (symbols[later]->text == symbols[earlier]->text) {
                    report(Code::DeviceStatesNotDistinct,
                           symbols[later]->position,
                           std::format("states {} and {} both draw the symbol '{}'", earlier, later, symbols[later]->text));
                    break;
                }
            }
        }
    }

    /// `colors` lists one colour per entry of `states` (MEDUI-DEC-015), reported at the `colors` value.
    void analyzeStateColors(const ast::Node& node) {
        const ast::Field* states = fieldFor(node, "states");
        const ast::Field* colors = fieldFor(node, "colors");
        if (states == nullptr || colors == nullptr || states->value == nullptr || colors->value == nullptr
            || states->value->kind != ast::ValueKind::List || colors->value->kind != ast::ValueKind::List) {
            return;  // a missing or wrong-kind list is its own diagnostic
        }
        if (states->value->list.size() != colors->value->list.size()) {
            report(Code::StateColorCountMismatch, colors->value->position,
                   std::format("'colors' holds {} colour(s) for {} state(s)", colors->value->list.size(), states->value->list.size()));
            return;
        }
        analyzeStateCarriers(states->value->list, colors->value->list);
    }

    /// Two states naming one key in two colours say the same word and differ in tint alone (MDUX-X002,
    /// ADR-034). Decidable from the file; two *keys* that read alike in a locale are the compiler's check.
    void analyzeStateCarriers(const std::vector<std::shared_ptr<ast::Value>>& states, const std::vector<std::shared_ptr<ast::Value>>& colors) {
        for (std::size_t later = 1; later < states.size(); ++later) {
            for (std::size_t earlier = 0; earlier < later; ++earlier) {
                if (states[later]->kind != ast::ValueKind::TextKey || states[earlier]->kind != ast::ValueKind::TextKey
                    || states[later]->text != states[earlier]->text || colors[later]->text == colors[earlier]->text) {
                    continue;
                }
                report(Code::ColorOnlyState, states[later]->position,
                       std::format("states {} and {} both read '{}' and differ only in colour ({} and {})",
                                   earlier,
                                   later,
                                   states[later]->text,
                                   colors[earlier]->text,
                                   colors[later]->text));
                break;
            }
        }
    }

    /// The two list rules of the choice controls (#449): a length the component fixes (MDUX-X005) and a
    /// key named twice (MDUX-X006). A list of the wrong kind is its own diagnostic.
    void analyzeChoiceList(const ast::Node& node) {
        const bool isSwitch  = node.component == "Switch";
        const bool checklist = node.component == "Checklist";
        if (!isSwitch && !checklist && node.component != "RadioGroup" && node.component != "SegmentedControl") {
            return;
        }
        const ast::Field* list = fieldFor(node, isSwitch ? "states" : checklist ? "items" : "options");
        if (list == nullptr || list->value == nullptr || !listContains(*list->value, ast::ValueKind::TextKey)) {
            return;
        }
        const auto& keys = list->value->list;
        if (isSwitch && keys.size() != 2) {
            report(Code::ListLengthMismatch, list->value->position, std::format("'states' of a Switch is exactly two keys, off then on, not {}", keys.size()));
        } else if (!isSwitch && keys.size() > mdux::medui::maxChoiceOptions) {
            report(Code::ListLengthMismatch,
                   list->value->position,
                   std::format("'{}' holds {} keys; {} takes at most {}", list->name, keys.size(), node.component, mdux::medui::maxChoiceOptions));
        }
        for (std::size_t later = 1; later < keys.size(); ++later) {
            for (std::size_t earlier = 0; earlier < later; ++earlier) {
                if (keys[later]->text == keys[earlier]->text) {
                    report(Code::DuplicateListMember, keys[later]->position, std::format("'{}' names the key '{}' twice", list->name, keys[later]->text));
                    return;
                }
            }
        }
    }

    /// A range's bounds and step make a grid, all written with one number of fraction digits (#450,
    /// MDUX-X007). A missing or wrong-kind field is its own diagnostic.
    void analyzeRangeGrid(const ast::Node& node) {
        const bool limits = node.component == "LimitEditor";
        if (!limits && !mdux::medui::rangeKindFromWire(node.component).has_value()) {
            return;
        }
        // A limit editor (#542) writes two limits, each to its own place.
        if (const ast::Field* low = fieldFor(node, "low_source"), *high = fieldFor(node, "high_source");
            limits && low != nullptr && high != nullptr && low->value != nullptr && high->value != nullptr && low->value->text == high->value->text) {
            report(Code::RangeInconsistent, high->value->position, "'low_source' and 'high_source' name the same value; each limit has its own");
        }
        std::array<const ast::Value*, 3>        written{};
        std::array<std::optional<ast::Quantity>, 3> read{};
        constexpr std::array<std::string_view, 3>   names{"min", "max", "step"};
        for (std::size_t index = 0; index < names.size(); ++index) {
            const ast::Field* found = fieldFor(node, names[index]);
            if (found == nullptr || found->value == nullptr) {
                return;
            }
            written[index] = found->value.get();
            read[index]    = ast::quantityOf(*found->value);
            if (!read[index].has_value()) {
                return;
            }
        }
        const auto refuse = [&](std::size_t at, std::string message) {
            report(Code::RangeInconsistent, written[at]->position, std::move(message));
        };
        for (const std::size_t index : {std::size_t{1}, std::size_t{2}}) {
            if (read[index]->fractionDigits != read[0]->fractionDigits) {
                refuse(index,
                       std::format("'{}' has {} fraction digit(s) and 'min' has {}; the three share one number of them",
                                   names[index],
                                   read[index]->fractionDigits,
                                   read[0]->fractionDigits));
                return;
            }
        }
        const std::int64_t minimum = read[0]->value;
        const std::int64_t maximum = read[1]->value;
        const std::int64_t step    = read[2]->value;
        if (minimum >= maximum) {
            refuse(0, "'min' is not below 'max'");
        } else if (step <= 0) {
            refuse(2, "'step' is not positive");
        } else if ((maximum - minimum) % step != 0) {
            refuse(2, "'step' does not divide the distance from 'min' to 'max'");
        } else if (ast::rangePattern(minimum, maximum, read[0]->fractionDigits, "u").empty()) {
            refuse(1, "the bounds need more than ten digits to write");
        }
    }

    /// A `QuantityInput`'s limits (#541, MDUX-X007): one kind and one fraction-digit count, none negative, the hard
    /// range in order, each soft limit inside it and, with both, `soft_min` not above `soft_max`.
    void analyzeQuantityLimits(const ast::Node& node) {
        if (node.component != "QuantityInput") {
            return;
        }
        struct Limit {
            std::string_view         name;
            std::optional<ast::Quantity> value{};
            ast::Position            at{};
        };
        std::array<Limit, 4> limits{{{.name = "hard_min"}, {.name = "hard_max"}, {.name = "soft_min"}, {.name = "soft_max"}}};
        for (Limit& limit : limits) {
            const ast::Field* found = fieldFor(node, limit.name);
            if (found != nullptr && found->value != nullptr) {
                limit.value = ast::quantityOf(*found->value);
                limit.at    = found->value->position;
                if (!limit.value.has_value()) {
                    return;  // said of the field itself
                }
            }
        }
        const auto& [hardMin, hardMax, softMin, softMax] = limits;
        if (!hardMin.value.has_value() || !hardMax.value.has_value()) {
            return;  // MEDUI-E012
        }
        for (const Limit& limit : limits) {
            if (limit.value.has_value() && limit.value->fractionDigits != hardMin.value->fractionDigits) {
                report(Code::RangeInconsistent, limit.at, std::format("'{}' and 'hard_min' share one number of fraction digits", limit.name));
                return;
            }
        }
        if (hardMin.value->value < 0) {
            report(Code::RangeInconsistent, hardMin.at, "'hard_min' is negative; a dose, rate or volume is not (ADR-076)");
        } else if (hardMin.value->value >= hardMax.value->value) {
            report(Code::RangeInconsistent, hardMin.at, "'hard_min' is not below 'hard_max'");
        } else {
            for (const Limit* soft : {&softMin, &softMax}) {
                if (soft->value.has_value() && (soft->value->value < hardMin.value->value || soft->value->value > hardMax.value->value)) {
                    report(Code::RangeInconsistent, soft->at, std::format("'{}' is outside the hard range", soft->name));
                    return;
                }
            }
            if (softMin.value.has_value() && softMax.value.has_value() && softMin.value->value > softMax.value->value) {
                report(Code::RangeInconsistent, softMin.at, "'soft_min' is above 'soft_max'");
            }
        }
    }

    /// A `LimitEditor` is on no dialog (MDUX-X053).
    template <typename Nodes>
    void analyzeLimitPlacement(const Nodes& roots) {
        const auto visit = [&](const auto& self, const ast::Node& node, bool dialog) -> void {
            if (node.component == "LimitEditor" && dialog) {
                report(Code::LimitMisplaced, node.position, "'LimitEditor' is inside a Dialog, whose answer would close over an edit");
            }
            for (const ast::Node& child : node.children) {
                self(self, child, dialog || node.component == "Dialog");
            }
        };
        for (const auto& root : roots) {
            visit(visit, root, false);
        }
    }

    /// Each `QuantityInput` is on no dialog (MDUX-X051) and has exactly one keypad, offering the separator exactly
    /// when its limits have a fraction (MDUX-X049).
    template <typename Nodes>
    void analyzeQuantityKeypads(const Nodes& roots) {
        std::vector<const ast::Node*> inputs;
        std::vector<const ast::Node*> keypads;
        std::vector<const ast::Node*> hideable;  // keypads a page, a drawer or a dialog can take off the display
        const auto collect = [&](const auto& self, const ast::Node& node, bool dialog, bool hidden) -> void {
            if (node.component == "QuantityInput") {
                inputs.push_back(&node);
                if (dialog) {
                    report(Code::QuantityMisplaced, node.position, "'QuantityInput' is inside a Dialog, whose answer would close over an entry");
                }
            } else if (node.component == "NumericKeypad") {
                keypads.push_back(&node);
                if (hidden) {
                    hideable.push_back(&node);
                }
            }
            const bool hides = node.component == "Dialog" || node.component == "Drawer" || mdux::medui::pagedKindFromWire(node.component).has_value();
            for (const ast::Node& child : node.children) {
                self(self, child, dialog || node.component == "Dialog", hidden || hides);
            }
        };
        for (const auto& root : roots) {
            collect(collect, root, false, false);
        }
        const auto word = [](const ast::Node& node, std::string_view name) -> std::string_view {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr || found->value == nullptr ? std::string_view{} : std::string_view{found->value->text};
        };
        for (const ast::Node* input : inputs) {
            const std::string_view id    = word(*input, "id");
            const ast::Field*      least = fieldFor(*input, "hard_min");
            const auto             limit = least != nullptr && least->value != nullptr ? ast::quantityOf(*least->value) : std::nullopt;
            std::size_t            aimed = 0;
            std::string_view       keys;
            bool                   hidden = false;
            for (const ast::Node* keypad : keypads) {
                if (word(*keypad, "target") == id) {
                    ++aimed;
                    keys = word(*keypad, "keys");
                    hidden = hidden || std::ranges::contains(hideable, keypad);
                }
            }
            if (aimed != 1) {
                report(Code::QuantityKeypadMismatch, input->position, std::format("'{}' needs exactly one NumericKeypad of this screen, and has {}", id, aimed));
            } else if (hidden) {
                // The input stays on the display, so its keys must too.
                report(Code::QuantityKeypadMismatch,
                       input->position,
                       std::format("'{}' is typed on a keypad inside a page, drawer or dialog, which can hide it while the input stays", id));
            } else if (limit.has_value() && keys != (limit->fractionDigits == 0 ? "Digits" : "DigitsDecimal")) {
                report(Code::QuantityKeypadMismatch,
                       input->position,
                       std::format("'{}' is typed on a keypad of '{}', and its limits need '{}'", id, keys, limit->fractionDigits == 0 ? "Digits" : "DigitsDecimal"));
            }
        }
    }

    /// The rules of the scalar indicators (#490): the range and steps (MDUX-X007), the angles and the
    /// shape's conditional fields (MDUX-X007, X009), the zones (MDUX-X007, X012) and the declared
    /// limits (MDUX-X013). A missing or wrong-kind field is its own diagnostic.
    void analyzeScalar(const ast::Node& node) {
        const bool scale = node.component == "Scale";
        if (!scale && !mdux::medui::scalarKindFromWire(node.component).has_value()) {
            return;
        }
        const auto valueOf = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr ? nullptr : found->value.get();
        };
        const auto quantityAt = [&valueOf](std::string_view name) -> std::optional<ast::Quantity> {
            const ast::Value* value = valueOf(name);
            return value == nullptr ? std::nullopt : ast::quantityOf(*value);
        };
        analyzeAngles(node, scale);
        const auto low  = quantityAt("min");
        const auto high = quantityAt("max");
        if (!low.has_value() || !high.has_value()) {
            return;
        }
        if (high->fractionDigits != low->fractionDigits) {
            report(Code::RangeInconsistent, valueOf("max")->position, "'min' and 'max' share one number of fraction digits");
            return;
        }
        if (low->value >= high->value) {
            report(Code::RangeInconsistent, valueOf("min")->position, "'min' is not below 'max'");
            return;
        }
        if (scale) {
            analyzeScaleSteps(node, *low, *high);
        }
        analyzeZones(node, *low, *high);
    }

    void analyzeAngles(const ast::Node& node, bool scale) {
        const ast::Field* shape  = fieldFor(node, "shape");
        const bool        radial = scale && shape != nullptr && shape->value != nullptr && shape->value->text == "Radial";
        const bool        linear = scale && shape != nullptr && shape->value != nullptr && shape->value->text == "Linear";
        const ast::Field* start  = fieldFor(node, "start_angle");
        const ast::Field* sweep  = fieldFor(node, "sweep_angle");
        if (radial && (start == nullptr || sweep == nullptr)) {
            report(Code::ConditionalFieldMissing, shape->value->position, "'start_angle' and 'sweep_angle' are required when 'shape' is Radial");
        }
        if (radial) {
            if (const ast::Field* orientation = fieldFor(node, "orientation"); orientation != nullptr && orientation->value != nullptr) {
                report(Code::RangeInconsistent, orientation->value->position, "'orientation' applies only to 'shape: Linear'");
            }
        }
        for (const ast::Field* angle : {start, sweep}) {
            if (angle == nullptr || angle->value == nullptr || angle->value->kind != ast::ValueKind::Number) {
                continue;
            }
            if (linear) {
                report(Code::RangeInconsistent, angle->value->position, std::format("'{}' applies only to 'shape: Radial'", angle->name));
            } else if (angle == start ? angle->value->number >= 360 : angle->value->number < 1 || angle->value->number > 360) {
                report(Code::RangeInconsistent,
                       angle->value->position,
                       std::format("'{}' is {} degrees; it is {}", angle->name, angle->value->number, angle == start ? "0 to 359" : "1 to 360"));
            }
        }
    }

    void analyzeScaleSteps(const ast::Node& node, ast::Quantity low, ast::Quantity high) {
        std::array<const ast::Value*, 2>            written{};
        std::array<std::optional<ast::Quantity>, 2> read{};
        constexpr std::array<std::string_view, 2>   names{"major_step", "minor_step"};
        for (std::size_t index = 0; index < names.size(); ++index) {
            const ast::Field* found = fieldFor(node, names[index]);
            if (found == nullptr || found->value == nullptr) {
                return;
            }
            written[index] = found->value.get();
            read[index]    = ast::quantityOf(*found->value);
            if (!read[index].has_value()) {
                return;
            }
            if (read[index]->fractionDigits != low.fractionDigits) {
                report(Code::RangeInconsistent, written[index]->position, std::format("'{}' shares the fraction digits of 'min'", names[index]));
                return;
            }
            if (read[index]->value <= 0) {
                report(Code::RangeInconsistent, written[index]->position, std::format("'{}' is not positive", names[index]));
                return;
            }
        }
        const std::int64_t major = read[0]->value;
        const std::int64_t minor = read[1]->value;
        if ((high.value - low.value) % major != 0) {
            report(Code::RangeInconsistent, written[0]->position, "'major_step' does not divide the distance from 'min' to 'max'");
        } else if (major % minor != 0) {
            report(Code::RangeInconsistent, written[1]->position, "'minor_step' does not divide 'major_step'");
        } else if ((high.value - low.value) / minor + 1 > static_cast<std::int64_t>(mdux::medui::maxScaleTicks)) {
            report(Code::DeclaredBoundExceedsLimit,
                   written[1]->position,
                   std::format("the scale has {} ticks; at most {} are drawn", (high.value - low.value) / minor + 1, mdux::medui::maxScaleTicks));
        }
    }

    void analyzeZones(const ast::Node& node, ast::Quantity low, ast::Quantity high) {
        const ast::Field* zones = fieldFor(node, "zones");
        if (zones == nullptr || zones->value == nullptr || !matches(*zones->value, ZoneList)) {
            return;
        }
        if (zones->value->list.size() > mdux::medui::maxScaleZones) {
            report(Code::DeclaredBoundExceedsLimit,
                   zones->value->position,
                   std::format("'zones' holds {} zones; at most {} are drawn", zones->value->list.size(), mdux::medui::maxScaleZones));
        }
        std::vector<std::pair<std::int64_t, std::int64_t>> seen;
        for (const std::shared_ptr<ast::Value>& zone : zones->value->list) {
            const ast::Quantity from = *ast::quantityOf(*zone->list[0]);
            const ast::Quantity to   = *ast::quantityOf(*zone->list[1]);
            if (from.fractionDigits != low.fractionDigits || to.fractionDigits != low.fractionDigits) {
                report(Code::RangeInconsistent, zone->position, "a zone's limits share the fraction digits of 'min'");
            } else if (from.value >= to.value) {
                report(Code::RangeInconsistent, zone->position, "a zone's low limit is not below its high one");
            } else if (from.value < low.value || to.value > high.value) {
                report(Code::RangeInconsistent, zone->position, "a zone leaves the range from 'min' to 'max'");
            } else if (std::ranges::any_of(seen, [&](const auto& other) { return from.value < other.second && other.first < to.value; })) {
                report(Code::OverlappingZones, zone->position, "this zone shares part of its interval with an earlier one");
            } else {
                seen.emplace_back(from.value, to.value);
            }
        }
    }

    /// The rules of the charts (#491): the series, point and category limits (MDUX-X013), the colours
    /// against the series (MDUX-X005), the categories (MDUX-X006) and the axis ranges (MDUX-X007). A
    /// missing or wrong-kind field is its own diagnostic.
    void analyzeSweep(const ast::Node& node) {
        if (node.component != "SweepWaveform") {
            return;
        }
        const auto valueOf = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr ? nullptr : found->value.get();
        };
        const ast::Value* streams = valueOf("stream_sources");
        const std::size_t channels = streams != nullptr && listContains(*streams, ast::ValueKind::String) ? streams->list.size() : 0;
        if (channels > mdux::medui::maxSweepChannels) {
            report(Code::DeclaredBoundExceedsLimit,
                   streams->position,
                   std::format("'stream_sources' holds {} channels; at most {} are drawn", channels, mdux::medui::maxSweepChannels));
        }
        for (const auto& [name, kind] : {std::pair{std::string_view{"labels"}, ast::ValueKind::TextKey},
                                         std::pair{std::string_view{"colors"}, ast::ValueKind::ColorToken}}) {
            if (const ast::Value* list = valueOf(name); channels != 0 && list != nullptr && listContains(*list, kind) && list->list.size() != channels) {
                report(Code::ListLengthMismatch,
                       list->position,
                       std::format("'{}' holds {} entries for {} channels; one each", name, list->list.size(), channels));
            }
        }
        // A stream is one channel's signal and a label one channel's name: either repeated, and one channel is
        // read as another. Streams are also unique across the screen, which is what a host's slot names.
        if (channels != 0) {
            for (const auto& stream : streams->list) {
                if (stream->text.empty()) {
                    report(Code::RangeInconsistent, stream->position, "a stream source is empty");
                } else if (!sweepStreams_.insert(stream->text).second) {
                    report(Code::DuplicateListMember, stream->position, std::format("the stream '{}' is on this screen twice", stream->text));
                }
            }
        }
        if (const ast::Value* labels = valueOf("labels"); labels != nullptr && listContains(*labels, ast::ValueKind::TextKey)) {
            for (std::size_t later = 1; later < labels->list.size(); ++later) {
                const bool repeated = std::any_of(labels->list.begin(), labels->list.begin() + static_cast<std::ptrdiff_t>(later), [&](const auto& earlier) {
                    return earlier->text == labels->list[later]->text;
                });
                if (repeated) {
                    report(Code::DuplicateListMember, labels->list[later]->position, std::format("'labels' names the key '{}' twice", labels->list[later]->text));
                    break;
                }
            }
        }
        // The word a frozen channel says, which no field names: it is checked here, in every approved locale.
        if (const ast::Value* labels = valueOf("labels"); labels != nullptr) {
            ast::Value word = *labels;
            word.kind       = ast::ValueKind::TextKey;
            word.list.clear();
            word.text = std::string{mdux::medui::sweepFrozenKey};
            analyzeTextKey(word, false);
        }
        if (const ast::Value* sweep = valueOf("sweep"); sweep != nullptr) {
            const auto length = ast::durationMs(*sweep);
            if (length.has_value() && (*length < mdux::medui::minSweepMs || *length > mdux::medui::maxSweepMs)) {
                report(Code::RangeInconsistent,
                       sweep->position,
                       std::format("'sweep' is {} ms; it is {} to {} ms", *length, mdux::medui::minSweepMs, mdux::medui::maxSweepMs));
            }
        }
        if (const ast::Value* bar = valueOf("erase_bar"); bar != nullptr && bar->kind == ast::ValueKind::Size
            && (bar->size.fill || bar->size.pixels < mdux::medui::minEraseBar)) {
            report(Code::RangeInconsistent, bar->position, std::format("'erase_bar' is a width of at least {} px", mdux::medui::minEraseBar));
        }
        const ast::Value* grid = valueOf("grid");
        if (grid == nullptr || !mdux::medui::waveformGridFromWire(grid->text).has_value()) {
            return;  // said of the field itself
        }
        const bool calibrated = grid->text == "Calibrated";
        for (const std::string_view name : {"grid_time", "grid_amplitude", "grid_square_mm", "unit", "amplitude_min"}) {
            const ast::Value* value = valueOf(name);
            if (calibrated && value == nullptr) {
                report(Code::ConditionalFieldMissing, grid->position, std::format("'{}' is required when 'grid' is Calibrated", name));
            } else if (!calibrated && value != nullptr) {
                report(Code::RangeInconsistent, value->position, std::format("'{}' applies only to 'grid: Calibrated'", name));
            }
        }
        if (!calibrated) {
            return;
        }
        if (const ast::Value* time = valueOf("grid_time"); time != nullptr) {
            const auto length = ast::durationMs(*time);
            const ast::Value* sweep = valueOf("sweep");
            const auto        span  = sweep == nullptr ? std::nullopt : ast::durationMs(*sweep);
            if (length.has_value()
                && (*length < mdux::medui::minGridTimeMs || *length > mdux::medui::maxGridTimeMs || (span.has_value() && *length > *span))) {
                report(Code::RangeInconsistent,
                       time->position,
                       std::format("'grid_time' is {} to {} ms and no longer than the sweep", mdux::medui::minGridTimeMs, mdux::medui::maxGridTimeMs));
            }
        }
        if (const ast::Value* side = valueOf("grid_square_mm"); side != nullptr && side->kind == ast::ValueKind::Number
            && (side->number < mdux::medui::minSquareMm || side->number > mdux::medui::maxSquareMm)) {
            report(Code::RangeInconsistent,
                   side->position,
                   std::format("'grid_square_mm' is {} to {} millimetres", mdux::medui::minSquareMm, mdux::medui::maxSquareMm));
        }
        const ast::Value* step  = valueOf("grid_amplitude");
        const ast::Value* least = valueOf("amplitude_min");
        const auto        per   = step == nullptr ? std::nullopt : ast::quantityOf(*step);
        const auto        low   = least == nullptr ? std::nullopt : ast::quantityOf(*least);
        if (per.has_value() && (per->value <= 0 || per->value > mdux::medui::sweepAmplitudeLimit || per->fractionDigits > mdux::medui::maxSweepFraction)) {
            report(Code::RangeInconsistent, step->position, "'grid_amplitude' is above zero, with at most three decimals and five digits");
        }
        if (low.has_value() && per.has_value()
            && (low->fractionDigits != per->fractionDigits || low->value < -mdux::medui::sweepAmplitudeLimit || low->value > mdux::medui::sweepAmplitudeLimit)) {
            report(Code::RangeInconsistent, least->position, "'amplitude_min' has the decimals of 'grid_amplitude' and at most five digits");
        }
    }

    /// The rules of a `TrendChart`'s time axis and markers (#544): the span, the label format and the join
    /// interval (MDUX-X007), and the marker list (MDUX-X005, MDUX-X006).
    void analyzeTimeAxis(const ast::Node& node) {
        const auto valueOf = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr ? nullptr : found->value.get();
        };
        std::optional<std::int64_t> span;
        if (const ast::Value* value = valueOf("time_span"); value != nullptr) {
            span = ast::durationMs(*value);
            if (span.has_value()
                && (*span % 60'000 != 0 || *span < mdux::medui::minTrendSpanS * 1000 || *span > mdux::medui::maxTrendSpanS * 1000)) {
                report(Code::RangeInconsistent, value->position, "'time_span' is a whole number of minutes, from 5 min to 24 h");
            }
        }
        if (const ast::Value* value = valueOf("max_interval"); value != nullptr) {
            const auto interval = ast::durationMs(*value);
            if (interval.has_value() && (*interval % 1000 != 0 || (span.has_value() && *interval > *span))) {
                report(Code::RangeInconsistent, value->position, "'max_interval' is a whole number of seconds, no longer than 'time_span'");
            }
        }
        if (const ast::Value* value = valueOf("time_format");
            value != nullptr && mdux::medui::clockFormatFromWire(value->text).has_value() && value->text != "TimeSeconds" && value->text != "Time12") {
            report(Code::RangeInconsistent, value->position, "'time_format' is TimeSeconds or Time12: a time axis labels times of day");
        }
        const ast::Value* markers = valueOf("markers");
        if (markers == nullptr || !listContains(*markers, ast::ValueKind::TextKey)) {
            return;
        }
        const auto& keys = markers->list;
        if (keys.empty()) {
            report(Code::RangeInconsistent, markers->position, "'markers' names no event label; omit it for a chart without events");
        }
        if (keys.size() > mdux::medui::maxTrendMarkers) {
            report(Code::DeclaredBoundExceedsLimit,
                   markers->position,
                   std::format("'markers' holds {} keys; at most {} are declared", keys.size(), mdux::medui::maxTrendMarkers));
        }
        for (std::size_t later = 1; later < keys.size(); ++later) {
            const bool repeated = std::any_of(keys.begin(), keys.begin() + static_cast<std::ptrdiff_t>(later),
                                              [&](const std::shared_ptr<ast::Value>& earlier) { return earlier->text == keys[later]->text; });
            if (repeated) {
                report(Code::DuplicateListMember, keys[later]->position, std::format("'markers' names the key '{}' twice", keys[later]->text));
                break;
            }
        }
    }

    void analyzeChart(const ast::Node& node) {
        const auto kind = mdux::medui::chartKindFromWire(node.component);
        if (!kind.has_value()) {
            return;
        }
        const auto valueOf = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr ? nullptr : found->value.get();
        };
        const auto limit = [this, &valueOf](std::string_view name, std::size_t most) -> std::optional<std::int64_t> {
            const ast::Value* value = valueOf(name);
            if (value == nullptr || value->kind != ast::ValueKind::Number || value->number <= 0) {
                return std::nullopt;
            }
            if (value->number > static_cast<std::int64_t>(most)) {
                report(Code::DeclaredBoundExceedsLimit, value->position, std::format("'{}' is {}; at most {} are drawn", name, value->number, most));
                return std::nullopt;
            }
            return value->number;
        };
        const auto series = limit("series", mdux::medui::maxChartSeries);
        static_cast<void>(limit("max_points", mdux::medui::maxChartPoints));
        if (*kind == mdux::medui::ChartKind::TrendChart) {
            analyzeTimeAxis(node);
        }
        if (const ast::Value* colors = valueOf("colors");
            series.has_value() && colors != nullptr && listContains(*colors, ast::ValueKind::ColorToken) && static_cast<std::int64_t>(colors->list.size()) != *series) {
            report(Code::ListLengthMismatch, colors->position, std::format("'colors' holds {} tokens for {} series; one each", colors->list.size(), *series));
        }
        if (const ast::Value* categories = valueOf("categories"); categories != nullptr && listContains(*categories, ast::ValueKind::TextKey)) {
            const auto& keys = categories->list;
            if (keys.size() > mdux::medui::maxChartCategories) {
                report(Code::DeclaredBoundExceedsLimit,
                       categories->position,
                       std::format("'categories' holds {} keys; at most {} are drawn", keys.size(), mdux::medui::maxChartCategories));
            }
            for (std::size_t later = 1; later < keys.size(); ++later) {
                const bool repeated = std::any_of(keys.begin(), keys.begin() + static_cast<std::ptrdiff_t>(later),
                                                  [&](const std::shared_ptr<ast::Value>& earlier) { return earlier->text == keys[later]->text; });
                if (repeated) {
                    report(Code::DuplicateListMember, keys[later]->position, std::format("'categories' names the key '{}' twice", keys[later]->text));
                    break;
                }
            }
        }
        for (const std::string_view axis : {std::string_view{"x"}, std::string_view{"y"}}) {
            const ast::Value* lowValue  = valueOf(axis == "x" ? "x_min" : "y_min");
            const ast::Value* highValue = valueOf(axis == "x" ? "x_max" : "y_max");
            const auto        low       = lowValue == nullptr ? std::nullopt : ast::quantityOf(*lowValue);
            const auto        high      = highValue == nullptr ? std::nullopt : ast::quantityOf(*highValue);
            if (!low.has_value() || !high.has_value()) {
                continue;
            }
            if (low->fractionDigits != high->fractionDigits) {
                report(Code::RangeInconsistent, highValue->position, std::format("'{0}_min' and '{0}_max' share one number of fraction digits", axis));
            } else if (low->value >= high->value) {
                report(Code::RangeInconsistent, lowValue->position, std::format("'{0}_min' is not below '{0}_max'", axis));
            } else if (low->value < -mdux::medui::chartAxisLimit || high->value > mdux::medui::chartAxisLimit) {
                report(Code::DeclaredBoundExceedsLimit,
                       highValue->position,
                       std::format("'{}_min' and '{}_max' without their decimal point lie within {}: beyond it a sample cannot tell two steps apart",
                                   axis,
                                   axis,
                                   mdux::medui::chartAxisLimit));
            } else if (axis == "y" && *kind == mdux::medui::ChartKind::BarChart && (low->value > 0 || high->value < 0)) {
                // A bar's length is its value only from zero.
                report(Code::RangeInconsistent, lowValue->position, "a BarChart's y range holds zero, where its bars start");
            }
        }
    }

    /// The rules of the selection controls (#486): the list's length (MDUX-X005) and its members
    /// (MDUX-X006), a `Multiple` list without its limit (MDUX-X009), and a limit or a row count the
    /// control cannot take (MDUX-X007).
    void analyzeSelection(const ast::Node& node) {
        const auto kind = mdux::medui::selectionKindFromWire(node.component);
        if (!kind.has_value()) {
            return;
        }
        const ast::Field* options = fieldFor(node, "options");
        std::size_t       count   = 0;
        if (options != nullptr && options->value != nullptr && listContains(*options->value, ast::ValueKind::TextKey)) {
            const auto& keys = options->value->list;
            count            = keys.size();
            if (count > mdux::medui::maxSelectionOptions) {
                report(Code::ListLengthMismatch,
                       options->value->position,
                       std::format("'options' holds {} keys; {} takes at most {}", count, node.component, mdux::medui::maxSelectionOptions));
            }
            for (std::size_t later = 1; later < keys.size(); ++later) {
                bool repeated = false;
                for (std::size_t earlier = 0; earlier < later && !repeated; ++earlier) {
                    repeated = keys[later]->text == keys[earlier]->text;
                }
                if (repeated) {
                    report(Code::DuplicateListMember, keys[later]->position, std::format("'options' names the key '{}' twice", keys[later]->text));
                    break;
                }
            }
        }
        const auto numberAt = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found  = fieldFor(node, name);
            const bool        usable = found != nullptr && found->value != nullptr && found->value->kind == ast::ValueKind::Number && found->value->number > 0;
            return usable ? found->value.get() : nullptr;
        };
        if (const ast::Value* rows = numberAt("visible_rows"); rows != nullptr) {
            if (!mdux::medui::selectionRowsConsistent(*kind, static_cast<std::size_t>(rows->number))) {
                report(Code::RangeInconsistent,
                       rows->position,
                       std::format("'visible_rows' of a {} is {}1 to {}, not {}",
                                   node.component,
                                   *kind == mdux::medui::SelectionKind::WheelPicker ? "an odd number from " : "",
                                   mdux::medui::maxVisibleRows,
                                   rows->number));
            }
        }
        if (*kind != mdux::medui::SelectionKind::OptionList) {
            return;
        }
        const ast::Field* mode     = fieldFor(node, "selection");
        const ast::Field* limit    = fieldFor(node, "max_selected");
        const bool        multiple = mode != nullptr && mode->value != nullptr && mode->value->text == "Multiple";
        const bool        single   = mode != nullptr && mode->value != nullptr && mode->value->text == "Single";
        if (multiple && limit == nullptr) {
            report(Code::ConditionalFieldMissing, mode->value->position, "'max_selected' is required when 'selection' is Multiple");
        }
        if (single && limit != nullptr && limit->value != nullptr) {
            report(Code::RangeInconsistent, limit->value->position, "'max_selected' applies only to 'selection: Multiple'");
        }
        if (const ast::Value* most = numberAt("max_selected"); multiple && most != nullptr && count > 0 && static_cast<std::size_t>(most->number) > count) {
            report(Code::RangeInconsistent, most->position, std::format("'max_selected' is {}, above the {} options", most->number, count));
        }
    }

    /// The rules of the paged data views (#492): the row bounds (MDUX-X007, X013), one kind per column
    /// (MDUX-X005, X013), and exactly the cell lists the kinds use (MDUX-X009, X005, X006).
    void analyzeTable(const ast::Node& node) {
        const auto kind = mdux::medui::tableKindFromWire(node.component);
        if (!kind.has_value()) {
            return;
        }
        const auto numberAt = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found  = fieldFor(node, name);
            const bool        usable = found != nullptr && found->value != nullptr && found->value->kind == ast::ValueKind::Number && found->value->number > 0;
            return usable ? found->value.get() : nullptr;
        };
        const auto listAt = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found  = fieldFor(node, name);
            const bool        usable = found != nullptr && found->value != nullptr && found->value->kind == ast::ValueKind::List;
            return usable ? found->value.get() : nullptr;
        };
        const auto bounded = [&](std::string_view name, std::size_t most) {
            if (const ast::Value* value = numberAt(name); value != nullptr && value->number > static_cast<std::int64_t>(most)) {
                report(Code::DeclaredBoundExceedsLimit, value->position, std::format("'{}' is {}; at most {} are drawn", name, value->number, most));
            }
        };
        bounded("max_rows", mdux::medui::maxTableRows);
        bounded("rows_per_page", mdux::medui::maxTableRowsPerPage);
        const ast::Value* most = numberAt("max_rows");
        if (const ast::Value* page = numberAt("rows_per_page"); page != nullptr && most != nullptr && page->number > most->number) {
            report(Code::RangeInconsistent, page->position, std::format("'rows_per_page' is {}, above 'max_rows' {}", page->number, most->number));
        }

        std::size_t texts = 0, states = 0, numbers = 0;
        bool        kindsKnown = false;
        const auto  count      = [&](std::string_view name) {
            const auto member = mdux::medui::cellKindFromWire(name);
            texts += member == mdux::medui::CellKind::Text ? 1U : 0U;
            states += member == mdux::medui::CellKind::State ? 1U : 0U;
            numbers += member == mdux::medui::CellKind::Numeric ? 1U : 0U;
            return member.has_value();
        };
        if (*kind == mdux::medui::TableKind::List) {
            if (const ast::Field* item = fieldFor(node, "item_kind"); item != nullptr && item->value != nullptr) {
                kindsKnown = count(item->value->text);
            }
        } else if (const ast::Value* kinds = listAt("column_kinds"); kinds != nullptr && listContains(*kinds, ast::ValueKind::Identifier)) {
            kindsKnown = true;
            for (const std::shared_ptr<ast::Value>& element : kinds->list) {
                kindsKnown = count(element->text) && kindsKnown;
            }
            const ast::Value* columns = listAt("columns");
            if (columns != nullptr && columns->list.size() > mdux::medui::maxTableColumns) {
                report(Code::DeclaredBoundExceedsLimit,
                       columns->position,
                       std::format("'columns' holds {} keys; at most {} are drawn", columns->list.size(), mdux::medui::maxTableColumns));
            }
            if (columns != nullptr && columns->list.size() != kinds->list.size()) {
                report(Code::ListLengthMismatch,
                       kinds->position,
                       std::format("'column_kinds' holds {} kinds for {} columns", kinds->list.size(), columns->list.size()));
            }
        }

        // A list its kinds do not use would be words nothing draws; one they use must be there.
        const auto needs = [&](std::string_view name, std::size_t used, std::string_view of) {
            const ast::Field* found = fieldFor(node, name);
            if (used > 0 && found == nullptr) {
                report(Code::ConditionalFieldMissing, node.position, std::format("'{}' is required by a {} cell", name, of));
            } else if (used == 0 && found != nullptr && found->value != nullptr) {
                report(Code::ListLengthMismatch, found->value->position, std::format("'{}' is given but no cell is {}", name, of));
            }
        };
        if (kindsKnown) {
            needs("texts", texts, "Text");
            needs("states", states, "State");
            needs("templates", numbers, "Numeric");
            if (const ast::Value* templates = listAt("templates"); templates != nullptr && numbers > 0 && templates->list.size() != numbers) {
                report(Code::ListLengthMismatch,
                       templates->position,
                       std::format("'templates' holds {} names for {} Numeric columns", templates->list.size(), numbers));
            }
        }
        for (const std::string_view name : {std::string_view{"columns"}, std::string_view{"texts"}, std::string_view{"states"}}) {
            const ast::Value* list = listAt(name);
            if (list == nullptr || !listContains(*list, ast::ValueKind::TextKey)) {
                continue;
            }
            if (name != "columns" && list->list.size() > mdux::medui::maxCellWords) {
                report(Code::ListLengthMismatch,
                       list->position,
                       std::format("'{}' holds {} keys; at most {} are indexed", name, list->list.size(), mdux::medui::maxCellWords));
            }
            for (std::size_t later = 1; later < list->list.size(); ++later) {
                bool repeated = false;
                for (std::size_t earlier = 0; earlier < later && !repeated; ++earlier) {
                    repeated = list->list[later]->text == list->list[earlier]->text;
                }
                if (repeated) {
                    report(Code::DuplicateListMember, list->list[later]->position, std::format("'{}' names the key '{}' twice", name, list->list[later]->text));
                    break;
                }
            }
        }
    }

    /// The rules of the button families (#487): a `ButtonGroup`'s matrix (MDUX-X005, X006, X007), and
    /// hold-to-repeat - its durations (MDUX-X009, X007) and the controls that may never carry it
    /// (MDUX-X011).
    /// A `Menu` (#534): one target for every item (MDUX-X005), and no more items than a menu carries
    /// (MDUX-X013). Whether each target is a screen of the product is the product compile's to say (MDUX-X042).
    void analyzeMenu(const ast::Node& node) {
        if (node.component != "Menu") {
            return;
        }
        const ast::Field* items   = fieldFor(node, "items");
        const ast::Field* targets = fieldFor(node, "targets");
        if (items == nullptr || items->value == nullptr || items->value->kind != ast::ValueKind::List) {
            return;  // MEDUI-E012 or MEDUI-E033, already reported
        }
        if (items->value->list.size() > mdux::medui::maxMenuItems) {
            report(Code::DeclaredBoundExceedsLimit,
                   items->value->position,
                   std::format("'items' holds {} keys; a Menu takes at most {}", items->value->list.size(), mdux::medui::maxMenuItems));
        }
        if (targets != nullptr && targets->value != nullptr && targets->value->kind == ast::ValueKind::List
            && targets->value->list.size() != items->value->list.size()) {
            report(Code::ListLengthMismatch,
                   targets->value->position,
                   std::format("'targets' names {} screens for {} items", targets->value->list.size(), items->value->list.size()));
        }
    }

    void analyzeButtonFamilies(const ast::Node& node) {
        analyzeNavigation(node);
        if (node.component == "ButtonGroup") {
            analyzeKeyMatrix(node);
        }
        if (node.component != "Button" && node.component != "IconButton" && node.component != "Stepper") {
            return;
        }
        const ast::Field* repeat   = fieldFor(node, "repeat");
        const ast::Field* delay    = fieldFor(node, "repeat_delay");
        const ast::Field* interval = fieldFor(node, "repeat_interval");
        const bool        repeats  = repeat != nullptr && repeat->value != nullptr && repeat->value->text == "Repeat";
        if (!repeats) {
            for (const ast::Field* duration : {delay, interval}) {
                if (duration != nullptr && duration->value != nullptr) {
                    report(Code::RangeInconsistent, duration->value->position, std::format("'{}' applies only to 'repeat: Repeat'", duration->name));
                }
            }
            return;
        }
        if (std::ranges::any_of(node.annotations, [](const ast::Annotation& annotation) {
                return annotation.name == "safety_critical";
            })) {
            report(Code::RepeatOnCriticalControl,
                   repeat->value->position,
                   std::format("a @safety_critical {} declares repeat: Repeat; a critical action is one press, one activation", node.component));
        }
        const auto bounded = [this](const ast::Field* duration, std::string_view name, std::uint32_t least) {
            if (duration == nullptr || duration->value == nullptr) {
                return;
            }
            const auto length = ast::durationMs(*duration->value);
            if (length.has_value() && (*length < least || *length > mdux::medui::maxRepeatMs)) {
                report(Code::RangeInconsistent,
                       duration->value->position,
                       std::format("'{}' is {} ms; it is {} to {} ms", name, *length, least, mdux::medui::maxRepeatMs));
            }
        };
        if (delay == nullptr || interval == nullptr) {
            report(Code::ConditionalFieldMissing, repeat->value->position, "'repeat_delay' and 'repeat_interval' are required when 'repeat' is Repeat");
        }
        bounded(delay, "repeat_delay", mdux::medui::minRepeatDelayMs);
        bounded(interval, "repeat_interval", mdux::medui::minRepeatIntervalMs);
    }

    /// A navigating control (#529, ADR-059) is traced like a critical one, and a screen change's transition belongs
    /// to a control that navigates. Whether the target exists is the product compile's to say.
    void analyzeNavigation(const ast::Node& node) {
        const ast::Field* navigate = fieldFor(node, "navigate");
        if (navigate == nullptr || navigate->value == nullptr) {
            const ast::Field* transition = fieldFor(node, "transition");
            if ((node.component == "Button" || node.component == "IconButton") && transition != nullptr && transition->value != nullptr) {
                report(Code::RangeInconsistent, transition->value->position, "'transition' on a button applies only with 'navigate'");
            }
            return;
        }
        if (fieldFor(node, "requirement") == nullptr) {
            report(Code::ConditionalFieldMissing, navigate->value->position, "'requirement' is required when a control navigates");
        }
    }

    /// The rules of authored motion (#531, ADR-058): a transition is whole (kind, duration and easing), timings come
    /// from their closed ranges (MDUX-X021), and a critical node moves only where a requirement asks for it (MDUX-X020).
    void analyzeMotion(const ast::Node& node) {
        const auto valueOf = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr ? nullptr : found->value.get();
        };
        const ast::Value* transition = valueOf("transition");
        const ast::Value* duration   = valueOf("duration");
        const ast::Value* easing     = valueOf("easing");
        const ast::Value* period     = valueOf("period");
        const ast::Value* asked      = valueOf("animation_requirement");
        if (transition != nullptr && (duration == nullptr || easing == nullptr)) {
            report(Code::ConditionalFieldMissing, transition->position, "'duration' and 'easing' are required with 'transition'");
        }
        for (const auto& [value, name] : {std::pair{duration, "duration"}, std::pair{easing, "easing"}}) {
            if (transition == nullptr && value != nullptr) {
                report(Code::RangeInconsistent, value->position, std::format("'{}' applies only with 'transition'", name));
            }
        }
        if (duration != nullptr) {
            const auto length = ast::durationMs(*duration);
            if (length.has_value()
                && (*length < 0 || *length > mdux::medui::maxTransitionMs || !mdux::medui::isTransitionDuration(static_cast<std::uint32_t>(*length)))) {
                report(Code::MotionTimingOutOfRange,
                       duration->position,
                       std::format("'duration' is {} ms; it is {} to {} ms, a multiple of {} ms",
                                   *length,
                                   mdux::medui::minTransitionMs,
                                   mdux::medui::maxTransitionMs,
                                   mdux::medui::animationStepMs));
            }
        }
        if (period != nullptr) {
            const auto length = ast::durationMs(*period);
            if (length.has_value() && (*length < 0 || *length > mdux::medui::motionPeriodsMs.back() || !mdux::medui::isMotionPeriod(static_cast<std::uint32_t>(*length)))) {
                report(Code::MotionTimingOutOfRange, period->position, std::format("'period' is {} ms; the set is 500, 1000, 2000 ms", *length));
            }
        }
        const ast::Value* moves = transition != nullptr ? transition : period;
        if (moves == nullptr) {
            if (asked != nullptr) {
                report(Code::RangeInconsistent, asked->position, "'animation_requirement' applies only to a node that moves");
            }
            return;
        }
        if ((asked == nullptr || (asked->kind == ast::ValueKind::String && asked->text.empty()))
            && std::ranges::any_of(node.annotations, [](const ast::Annotation& annotation) { return annotation.name == "safety_critical"; })) {
            report(Code::UnrequestedMotion,
                   moves->position,
                   std::format("a @safety_critical {} moves, and no 'animation_requirement' asks for it", node.component));
        }
    }

    /// The rules of the date and time controls (#489): a format of the control's own set (MEDUI-E034), a
    /// range that is not backwards and a step that lands on every hour (MDUX-X007).
    void analyzeDateTime(const ast::Node& node) {
        const auto kind = mdux::medui::dateTimeKindFromWire(node.component);
        if (!kind.has_value()) {
            return;
        }
        const auto valueOf = [&node](std::string_view name) -> const ast::Value* {
            const ast::Field* found = fieldFor(node, name);
            return found == nullptr ? nullptr : found->value.get();
        };
        if (const ast::Value* format = valueOf("format"); format != nullptr && format->kind == ast::ValueKind::Identifier) {
            const auto named = mdux::medui::clockFormatFromWire(format->text);
            if (named.has_value() && !mdux::medui::dateTimeFormat(*kind, *named)) {
                report(Code::NamedValueOutsideSet,
                       format->position,
                       std::format("'{}' is not a format of a {}; the set is {}",
                                   format->text,
                                   node.component,
                                   *kind == mdux::medui::DateTimeKind::DatePicker ? "DateNumeric, DateAbbreviated, DateFull" : "TimeSeconds, Time12"));
            }
        }
        const ast::Value* low  = valueOf("min_date");
        const ast::Value* high = valueOf("max_date");
        if (low != nullptr && high != nullptr) {
            const auto first = mdux::medui::dateFromWire(low->text);
            const auto last  = mdux::medui::dateFromWire(high->text);
            if (first.has_value() && last.has_value() && *last < *first) {
                report(Code::RangeInconsistent, low->position, "'min_date' is after 'max_date'");
            }
        }
        if (const ast::Value* step = valueOf("step"); step != nullptr && *kind == mdux::medui::DateTimeKind::TimePicker) {
            constexpr std::int64_t minuteMs = 60'000;
            if (const auto length = ast::durationMs(*step); length.has_value()) {
                const std::int64_t milliseconds = static_cast<std::int64_t>(*length);
                if (milliseconds % minuteMs != 0 || !mdux::medui::timeStepConsistent(static_cast<std::uint32_t>(milliseconds / minuteMs))) {
                    report(Code::RangeInconsistent, step->position, "'step' is a whole number of minutes that divides an hour");
                }
            }
        }
    }

    void analyzeKeyMatrix(const ast::Node& node) {
        const ast::Field* labels = fieldFor(node, "labels");
        if (labels == nullptr || labels->value == nullptr || !listContains(*labels->value, ast::ValueKind::TextKey)) {
            return;  // MEDUI-E012 or MEDUI-E033
        }
        const auto& keys = labels->value->list;
        if (keys.size() > mdux::medui::maxButtonGroupKeys) {
            report(Code::ListLengthMismatch,
                   labels->value->position,
                   std::format("'labels' holds {} keys; a ButtonGroup takes at most {}", keys.size(), mdux::medui::maxButtonGroupKeys));
        }
        for (std::size_t later = 1; later < keys.size(); ++later) {
            bool repeated = false;
            for (std::size_t earlier = 0; earlier < later && !repeated; ++earlier) {
                repeated = keys[later]->text == keys[earlier]->text;
            }
            if (repeated) {
                report(Code::DuplicateListMember, keys[later]->position, std::format("'labels' names the key '{}' twice", keys[later]->text));
                break;
            }
        }
        const ast::Field* columns = fieldFor(node, "columns");
        if (columns != nullptr && columns->value != nullptr && columns->value->kind == ast::ValueKind::Number && columns->value->number > 0
            && keys.size() % static_cast<std::size_t>(columns->value->number) != 0) {
            report(Code::RangeInconsistent,
                   columns->value->position,
                   std::format("{} columns do not divide the {} keys of 'labels' into whole rows", columns->value->number, keys.size()));
        }
    }

    void analyzeNode(const ast::Node& node) {
        const ComponentRule* component = ruleFor(node.component);
        if (component == nullptr) {
            report(Code::UnknownComponent, node.position, std::format("component '{}' is not in the component dictionary", node.component));
        } else {
            for (const FieldRule& fieldRule : component->fields) {
                if (fieldRule.required && fieldFor(node, fieldRule.name) == nullptr) {
                    report(Code::MissingRequiredField, node.position, std::format("component '{}' requires field '{}'", node.component, fieldRule.name));
                }
            }

            analyzeStateColors(node);
            analyzeDeviceStatus(node);
            analyzePatientFields(node);
            analyzeChoiceList(node);
            analyzeConfirm(node);
            analyzeLock(node);
            analyzeQuantityLimits(node);
            analyzeDialogAnswers(node);
            analyzeAlarm(node);
            analyzeSelection(node);
            analyzeRangeGrid(node);
            analyzeButtonFamilies(node);
            analyzeMenu(node);
            analyzeScalar(node);
            analyzeChart(node);
            analyzeTable(node);
            analyzeSweep(node);
            analyzeDateTime(node);
            if (node.component == "Toast") {
                analyzeNotice(node);  // its `duration` is how long a notice is shown, not a transition's
            } else {
                analyzeMotion(node);
            }
            // Local extension (ADR-035): a property of the source alone, so reported here where
            // `mdux-medui-check` sees it, whether or not any locale would have needed the cut.
            if (const ast::Field* overflow = fieldFor(node, "overflow");
                node.component == "Paragraph" && overflow != nullptr && overflow->value != nullptr && overflow->value->text == "Ellipsis"
                && std::ranges::any_of(node.annotations, [](const ast::Annotation& annotation) { return annotation.name == "safety_critical"; })) {
                report(Code::TextTruncationRefused,
                       overflow->value->position,
                       "a @safety_critical Paragraph declares overflow: Ellipsis; a safety-critical text is never truncated");
            }
            // `spec/component-model.md`, "Safety on containers": an annotated container selects its
            // `<id>-background` for a golden reference, so without a `background` it selects nothing.
            // That is an ordinary missing field, reported at the component name (MEDUI-DEC-011).
            if ((node.component == "Column" || node.component == "Grid" || node.component == "Overlay") && fieldFor(node, "background") == nullptr
                && std::ranges::any_of(node.annotations, [](const ast::Annotation& annotation) { return annotation.name == "safety_critical"; })) {
                report(Code::MissingRequiredField,
                       node.position,
                       std::format("{} is annotated @safety_critical and requires field 'background': a golden names the container's background", node.component));
            }
            if (node.component == "Row") {
                for (const ast::Annotation& annotation : node.annotations) {
                    if (annotation.name == "safety_critical") {
                        report(Code::AnnotationNotAllowed, annotation.position, "a Row cannot be annotated; annotate the components it holds");
                    }
                }
            }
            for (const ast::Field& fieldValue : node.fields) {
                const FieldRule* fieldRule = ruleFor(*component, fieldValue.name);
                // Hold-to-repeat on a CriticalButton is refused for what it is, not as an unknown field.
                if (fieldRule == nullptr && (node.component == "CriticalButton" || node.component == "ConfirmAction")
                    && (fieldValue.name == "repeat" || fieldValue.name == "repeat_delay" || fieldValue.name == "repeat_interval")) {
                    report(Code::RepeatOnCriticalControl,
                           fieldValue.namePosition,
                           std::format("'{}' on a {}: a critical action is one activation for one deliberate gesture", fieldValue.name, node.component));
                    continue;
                }
                if (fieldRule == nullptr && node.component == "Toast" && fieldValue.name == "requirement") {
                    continue;  // MDUX-X044, said by `analyzeNotice()`
                }
                if (fieldRule == nullptr) {
                    report(Code::UnknownField,
                           fieldValue.namePosition,
                           std::format("field '{}' is not defined for component '{}'", fieldValue.name, node.component));
                    continue;
                }
                if (fieldValue.value == nullptr) {
                    continue;
                }
                if (fieldRule->domain == TextKey || fieldRule->domain == TextKeyList) {
                    analyzeText(*fieldValue.value, fieldRule->domain, node.component == "Message");
                } else if (fieldRule->domain == ColorToken || fieldRule->domain == ColorTokenList) {
                    analyzeColor(*fieldValue.value, fieldRule->domain);
                } else if (fieldRule->domain == ZoneList) {
                    analyzeZoneList(fieldValue, *fieldValue.value);
                } else if (fieldRule->domain == RegionList) {
                    analyzeRegionList(fieldValue, *fieldValue.value);
                } else if (fieldRule->domain == String && fieldValue.value->kind == ast::ValueKind::String && isBlankString(fieldValue.value->text)) {
                    // MEDUI-DEC-014: an empty or blank quoted string is a value of the wrong kind,
                    // reported once at the value. It counts as present, so nothing else is said of it.
                    report(Code::FieldValueKind, fieldValue.value->position,
                           std::format("field '{}' needs a string with at least one character other than U+0009 to U+000D and U+0020", fieldValue.name));
                } else if (!matches(*fieldValue.value, fieldRule->domain)
                           || (fieldValue.name == "id" && fieldValue.value->text.contains('.'))) {
                    // `.` is not in the identifier alphabet (#426), so `id: a.b;` is a value of the
                    // wrong kind. Other Identifier fields (`charset: Charset.DigitsToA`) are paths.
                    report(Code::FieldValueKind,
                           fieldValue.value->position,
                           std::format("field '{}' requires {}", fieldValue.name, describe(fieldRule->domain)));
                } else if (fieldRule->domain == CellKindList) {
                    for (const std::shared_ptr<ast::Value>& element : fieldValue.value->list) {
                        if (!isMember(element->text, CellKindName)) {
                            report(Code::NamedValueOutsideSet,
                                   element->position,
                                   std::format("'{}' is not a member of the set '{}' admits; the members are {}",
                                               element->text,
                                               fieldValue.name,
                                               members(CellKindName)));
                        }
                    }
                } else if (fieldValue.value->kind != ast::ValueKind::ScreenRef && !isMember(fieldValue.value->text, fieldRule->domain)) {
                    // A `screen("ID")` names a screen, not a member; the product compiler resolves it.
                    report(Code::NamedValueOutsideSet,
                           fieldValue.value->position,
                           std::format("'{}' is not a member of the set '{}' admits; the members are {}",
                                       fieldValue.value->text,
                                       fieldValue.name,
                                       members(fieldRule->domain)));
                } else {
                    // A range's quantities have their own ten-digit limit (ADR-038), which matches() held
                    // them to; the written-integer range of MEDUI-DEC-015 is for pixels and counts.
                    if (fieldRule->domain != Quantity && fieldRule->domain != Degrees) {
                        analyzeRange(fieldValue, *fieldValue.value);
                    }
                    analyzeResourceId(node.component, fieldValue, fieldRule->domain);
                }
            }
        }

        for (const ast::Node& child : node.children) {
            analyzeNode(child);
        }
    }

    std::string                  file_;
    SemanticInputs               inputs_;
    std::vector<cli::Diagnostic> diagnostics_;
    std::set<std::string>        sweepStreams_;  ///< the streams the screen's waveforms name, each once (#543)
};

}  // namespace

std::span<const ComponentRule> componentDictionary() noexcept {
    return componentRules;
}

SemanticResult analyze(const ast::Screen& screen, std::string file, SemanticInputs inputs) {
    return Analyzer{std::move(file), inputs}.run(screen);
}

}  // namespace mdux::tools::medui
