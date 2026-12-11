// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.tools.medui.contrast
// Role: Implementation of the compile-time text contrast check.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: The pairs mirror `mdux.medui.screen`'s composition (opaque face and paired ink, input fill, a reading's field
//      at `boundFieldCoverage`). Change the runtime composition and this walk must change with it.

module;

module mdux.tools.medui.contrast;

import std;
import mdux.core.units;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.layout;
import mdux.verify;

namespace mdux::tools::medui {

namespace {

namespace ms = mdux::medui;
using mdux::core::ColorRgba8;

constexpr std::string_view backgroundToken = "Theme.Colors.Background";

/// A colour and the words a diagnostic names it with.
struct Painted {
    ColorRgba8  colour{};
    std::string name;
};

struct Grounds {
    std::vector<Painted> colours;
    std::string          unknownBecause;  ///< the id of a node beneath whose pixels are not known
};

[[nodiscard]] ColorRgba8 resolved(const ms::ThemeBinding& theme, std::string_view token) {
    const auto colour = theme.resolve(token);
    if (!colour.has_value()) {
        throw std::logic_error(std::format("the compiled screen names '{}', which the theme does not resolve", token));
    }
    return ms::quantise(*colour);
}

[[nodiscard]] bool overlaps(const ms::NodeRect& a, const ms::NodeRect& b) noexcept {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

[[nodiscard]] bool covers(const ms::NodeRect& outer, const ms::NodeRect& inner) noexcept {
    return outer.x <= inner.x && outer.y <= inner.y && outer.x + outer.width >= inner.x + inner.width && outer.y + outer.height >= inner.y + inner.height;
}

/// Every colour that can show beneath `screen.nodes[index]`, from the clear ground up in paint order.
[[nodiscard]] Grounds groundsBeneath(const ms::ScreenPackage& screen, std::size_t index, const ms::ThemeBinding& theme) {
    Grounds grounds;
    grounds.colours.push_back({.colour = theme.ground(), .name = std::string{backgroundToken}});
    const ms::NodeRect target = screen.nodes[index].bounds;
    for (std::size_t earlier = 0; earlier < index; ++earlier) {
        const ms::CompiledNode& node = screen.nodes[earlier];
        // Another page of the same Tabs or Pager is never on screen with this node (#532).
        if (!overlaps(node.bounds, target) || !ms::shownTogether(node, screen.nodes[index])) {
            continue;
        }
        // A `Dialog` paints nothing in the body its children are laid out in (#533).
        if (std::holds_alternative<ms::DialogSpec>(node.payload) && covers(ms::dialogBody(node.bounds), target)) {
            continue;
        }
        // Nor do `Tabs` and `Pager` where their pages are laid out (#532).
        if (const auto* paged = std::get_if<ms::PagedSpec>(&node.payload); paged != nullptr && covers(ms::pagedBody(paged->kind, node.bounds), target)) {
            continue;
        }
        std::string_view token = ms::backingTokenOf(node);
        if (const auto face = ms::buttonFace(node.payload); face.has_value()) {
            token = face->colorToken;
        }
        if (token.empty()) {
            grounds.unknownBecause = std::string{node.id};
            continue;
        }
        if (covers(node.bounds, target)) {
            grounds.colours.clear();
            grounds.unknownBecause.clear();
        }
        grounds.colours.push_back({.colour = resolved(theme, token), .name = std::string{token}});
    }
    return grounds;
}

/// A ratio as `N.NN`, truncated so a pair just under the minimum never prints as the minimum.
[[nodiscard]] std::string hundredths(std::uint64_t centi) {
    return std::format("{}.{:02}", centi / 100, centi % 100);
}

/// The name of the ink a face is paired with: one of the two tokens `inkOn()` chooses among, or white.
[[nodiscard]] std::string inkName(const ms::ThemeBinding& theme, ColorRgba8 ink) {
    for (const std::string_view token : {std::string_view{"Theme.Colors.Title"}, backgroundToken}) {
        if (resolved(theme, token) == ink) {
            return std::string{token};
        }
    }
    return "white";
}

}  // namespace

bool drawsText(std::string_view component) noexcept {
    constexpr std::array<std::string_view, 57> components{
        "ConfirmAction", "QuantityInput", "LimitEditor", "SweepWaveform", "Toast", "Card", "Tabs", "Menu", "Wizard", "Checklist",
        "AlarmBanner", "AlarmList", "ParameterTile",
        "BarChart",   "LineChart",   "ScatterChart", "TrendChart", "Table",  "List",
        "Button",     "ButtonGroup", "Checkbox",  "Clock",        "CriticalButton", "Dropdown",       "Icon",             "IconButton", "Message",
        "Label",      "NumericDisplay",           "OptionList",   "Paragraph",      "RadioGroup",     "RangeSlider",      "SegmentedControl",
        "Slider",     "StatusIndicator",          "Stepper",      "Switch",         "TextInput",      "ToggleButton",     "WheelPicker",
        "TextArea",   "Keyboard",    "NumericKeypad", "DatePicker", "TimePicker",   "Calendar",         "Dialog",           "MessageBox",
        "Timer",      "Countdown",   "Stopwatch",  "DeviceStatus", "PatientBanner", "ScreenLock",
        "RegionSelector"};
    return std::ranges::find(components, component) != components.end();
}

std::vector<std::string> safetyCriticalNodes(const LayoutResult& layout) {
    std::vector<std::string> ids;
    for (const ResolvedNode& node : layout.nodes) {
        if (std::ranges::any_of(node.source.annotations, [](const ast::Annotation& annotation) {
                return annotation.name == "safety_critical";
            })) {
            ids.push_back(node.id);
        }
    }
    return ids;
}

std::vector<cli::Diagnostic> checkContrast(const ms::ScreenPackage&                    screen,
                                           const LayoutResult&                         layout,
                                           ContrastMinimum                             minimum,
                                           std::span<const mdux::theme::ThemePackage> packages,
                                           std::string_view                            file) {
    struct Appearance {
        std::string      themeId;  ///< empty for the governed palette
        ms::ThemeBinding binding;
    };
    std::vector<Appearance> themes;
    themes.reserve(packages.size() + 1);
    themes.push_back({.themeId = {}, .binding = {}});
    for (std::uint32_t position = 0; position < packages.size(); ++position) {
        auto binding = ms::ThemeBinding::create(screen, packages, position);
        if (!binding.has_value()) {
            throw std::logic_error(std::format("the theme '{}' cannot be bound to the compiled screen: {}",
                                               std::string_view{packages[position].header.id},
                                               ms::describe(binding.error())));
        }
        themes.push_back({.themeId = std::string{packages[position].header.id}, .binding = std::move(*binding)});
    }

    std::vector<cli::Diagnostic>   diagnostics;
    const std::vector<std::string> critical = safetyCriticalNodes(layout);

    for (std::size_t index = 0; index < screen.nodes.size(); ++index) {
        const ms::CompiledNode& node = screen.nodes[index];
        const bool              isCritical = std::ranges::find(critical, node.id) != critical.end();
        const std::uint32_t     required   = isCritical ? minimum.safetyCriticalCentiRatio : minimum.textCentiRatio;
        const auto              source     = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
            return candidate.id == node.id;
        });
        const std::size_t line   = source != layout.nodes.end() ? source->source.position.line : 0;
        const std::size_t column = source != layout.nodes.end() ? source->source.position.column : 0;

        for (const Appearance& theme : themes) {
            const std::string where = theme.themeId.empty() ? std::string{"the governed palette"} : std::format("theme '{}'", theme.themeId);
            const auto        refuse = [&](std::string message) {
                diagnostics.push_back(diagnose(Code::ContrastBelowMinimum, std::string{file}, line, column, std::move(message)));
            };
            const auto pair = [&](const Painted& ink, const Painted& ground) {
                const auto centi = static_cast<std::uint64_t>(ms::inkContrast(ink.colour, ground.colour) * 100.0);
                if (centi < required) {
                    refuse(std::format("node '{}' draws {} on {} at {}:1 in {}, below the declared minimum {}:1{}",
                                       node.id,
                                       ink.name,
                                       ground.name,
                                       hundredths(centi),
                                       where,
                                       hundredths(required),
                                       isCritical ? " for @safety_critical nodes" : ""));
                }
            };
            const auto face = [&](std::string_view token) {
                const ColorRgba8 colour = resolved(theme.binding, token);
                const auto       ink    = theme.binding.inkOnFace(colour);
                if (!ink.has_value()) {
                    throw std::logic_error("the theme cannot pair an ink with a face");
                }
                pair({.colour = *ink, .name = inkName(theme.binding, *ink)}, {.colour = colour, .name = std::string{token}});
            };
            const auto overGround = [&](std::string_view token, bool onOwnField) {
                const Grounds grounds = groundsBeneath(screen, index, theme.binding);
                if (!grounds.unknownBecause.empty()) {
                    refuse(std::format("node '{}' draws {} over node '{}' in {}, whose pixels are not known at build time, so no contrast can be shown",
                                       node.id,
                                       token,
                                       grounds.unknownBecause,
                                       where));
                    return;
                }
                const Painted ink{.colour = resolved(theme.binding, token), .name = std::string{token}};
                for (const Painted& beneath : grounds.colours) {
                    if (!onOwnField) {
                        pair(ink, beneath);
                        continue;
                    }
                    ColorRgba8 field = ink.colour;
                    field.a          = ms::quantise((static_cast<float>(ink.colour.a) / 255.0F) * ms::boundFieldCoverage);
                    pair(ink,
                         {.colour = mdux::verify::blend(beneath.colour, field, 255), .name = std::format("its own field over {}", beneath.name)});
                }
            };

            if (const auto* label = std::get_if<ms::LabelSpec>(&node.payload)) {
                overGround(label->colorToken, false);
            } else if (const auto* paragraph = std::get_if<ms::ParagraphSpec>(&node.payload)) {
                overGround(paragraph->colorToken, false);
            } else if (const auto* message = std::get_if<ms::MessageSpec>(&node.payload)) {
                overGround(message->colorToken, false);
            } else if (const auto* scale = std::get_if<ms::ScaleSpec>(&node.payload); scale != nullptr && scale->labels == ms::ScaleLabels::Major) {
                // Its numbers are drawn on whatever is beneath the scale.
                overGround(scale->colorToken, false);
            } else if (const auto* sweep = std::get_if<ms::SweepSpec>(&node.payload)) {
                // Each channel's name is in its colour; the scale captions and the frozen word are in the ink (#543).
                for (const std::string_view token : sweep->colorTokens) {
                    overGround(token, false);
                }
                overGround(ms::sweepInkToken, false);
            } else if (const auto* chart = std::get_if<ms::ChartSpec>(&node.payload)) {
                // The axis numbers, and each series' marks - read as symbols are - over what is beneath;
                // a category word is in the ink paired with the axis colour its face is filled with.
                overGround(chart->axisColorToken, false);
                for (const std::string_view token : chart->colorTokens) {
                    overGround(token, false);
                }
                if (!chart->categoryKeys.empty()) {
                    face(chart->axisColorToken);
                }
            } else if (const auto* icon = std::get_if<ms::IconSpec>(&node.payload)) {
                // A symbol is read as a glyph is, so it is held to the same declared minima (ADR-036).
                overGround(icon->colorToken, false);
            } else if (const auto button = ms::buttonFace(node.payload); button.has_value()) {
                face(button->colorToken);
            } else if (std::holds_alternative<ms::QuantitySpec>(node.payload)) {
                // Every word, the value and its unit are in the ink paired with the one face (#541).
                face(ms::keyFaceToken);
            } else if (const auto* limit = std::get_if<ms::LimitSpec>(&node.payload)) {
                // Words, values, tracks, thumbs and the refusal mark are all in the ink paired with the face (#542).
                face(limit->colorToken);
            } else if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node.payload)) {
                // Its words, symbol and gesture area are all in the ink paired with the face of its mode (#548).
                face(ms::lockFaceToken(lock->mode));
            } else if (const auto* confirm = std::get_if<ms::ConfirmSpec>(&node.payload)) {
                // Its word, bar, track and thumb are all in the ink paired with the face (#540).
                face(confirm->colorToken);
            } else if (const auto* iconButton = std::get_if<ms::IconButtonSpec>(&node.payload)) {
                // Its word and its symbol are both in the ink paired with the face.
                face(iconButton->colorToken);
            } else if (const auto* group = std::get_if<ms::ButtonGroupSpec>(&node.payload)) {
                face(group->colorToken);
            } else if (const auto* tile = std::get_if<ms::ParameterTileSpec>(&node.payload)) {
                // The label, value and limits are in the tile's colour and the alarm word in the ground's ink (#538).
                overGround(tile->colorToken, false);
                overGround(ms::faceBorderToken, false);
            } else if (std::holds_alternative<ms::AlarmSpec>(node.payload)) {
                // An alarm's priority word and message are in the ground's ink; its mark is told apart by its bars,
                // which are drawn in an ink paired with whatever they lie on (#537).
                overGround(ms::faceBorderToken, false);
            } else if (const auto* card = std::get_if<ms::CardSpec>(&node.payload); card != nullptr && !card->titleKey.empty()) {
                // The title is in the ink paired with the card's ground (#532).
                face(card->colorToken);
            } else if (const auto* paged = std::get_if<ms::PagedSpec>(&node.payload); paged != nullptr && ms::pagedTitled(paged->kind)) {
                // Each word is on a face: the ground's own colour, or the ink's for the shown tab. A `Wizard`'s
                // words and marks are all on the ground's (#535).
                face(ms::unshownTabToken);
                if (paged->kind == ms::PagedKind::Tabs) {
                    face(ms::faceBorderToken);
                }
            } else if (std::holds_alternative<ms::MenuSpec>(node.payload)) {
                // An item's word is on a face of the ground's own colour, as a tab not shown is (#534).
                face(ms::unshownTabToken);
            } else if (std::holds_alternative<ms::ToastSpec>(node.payload)) {
                // A notice's word is on a face of the ground's own colour (#536).
                face(ms::unshownTabToken);
            } else if (std::holds_alternative<ms::DialogSpec>(node.payload)) {
                // The title and a `MessageBox`'s text are on the ground; the answers are faces of the same ink.
                overGround(ms::faceBorderToken, false);
                face(ms::faceBorderToken);
            } else if (const auto* range = std::get_if<ms::RangeSpec>(&node.payload)) {
                // Digits, track and thumb are all in the ink paired with the face.
                face(range->colorToken);
            } else if (const auto* choice = std::get_if<ms::ChoiceSpec>(&node.payload)) {
                // Its words and its value marks are both in the ink paired with the face.
                face(choice->colorToken);
            } else if (const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload)) {
                // Words, marks and buttons are in the ink paired with the face, closed or open.
                face(selection->colorToken);
            } else if (const auto* table = std::get_if<ms::TableSpec>(&node.payload)) {
                // Headers, cell words, numbers, rules and the pager are all in the ink paired with the face.
                face(table->colorToken);
            } else if (const auto* date = std::get_if<ms::DateTimeSpec>(&node.payload)) {
                // Words, numbers, chevrons and the frame of the day held are in the ink paired with the face (#489).
                face(date->colorToken);
            } else if (const auto* status = std::get_if<ms::StatusIndicatorSpec>(&node.payload)) {
                for (const std::string_view token : status->colorTokens) {
                    face(token);
                }
            } else if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&node.payload)) {
                // Each state's word and symbol are in the ink paired with its face (#546).
                for (std::size_t state = 0; state < device->stateKeys.size(); ++state) {
                    face(ms::deviceStatusToken(*device, state));
                }
            } else if (std::holds_alternative<ms::RegionSelectorSpec>(node.payload)) {
                // The selected region's name, on the ground-coloured band under the picture (#549).
                face(ms::unshownTabToken);
            } else if (std::holds_alternative<ms::PatientBannerSpec>(node.payload)) {
                // Both faces: the identity confirmed, and the one that says it is not (#547).
                face(ms::patientConfirmedToken);
                face(ms::patientDoubtToken);
            } else if (const auto* input = std::get_if<ms::TextInputSpec>(&node.payload)) {
                const auto fill = ms::inputFillTokenFor(theme.binding, input->colorToken);
                if (!fill.has_value()) {
                    refuse(std::format("node '{}' draws {} in {}, where no field the runtime would fill it with can be read against it",
                                       node.id,
                                       input->colorToken,
                                       where));
                    continue;
                }
                pair({.colour = resolved(theme.binding, input->colorToken), .name = std::string{input->colorToken}},
                     {.colour = resolved(theme.binding, *fill), .name = std::string{*fill}});
            } else if (std::holds_alternative<ms::KeyboardSpec>(node.payload)) {
                // Every legend is in the ink paired with the one key face (#488).
                face(ms::keyFaceToken);
            } else if (const auto* number = std::get_if<ms::NumericDisplaySpec>(&node.payload)) {
                overGround(number->colorToken, true);
            } else if (const auto* duration = std::get_if<ms::DurationSpec>(&node.payload)) {
                // Digits and marks over the display's own dimmed field, as a reading's.
                overGround(duration->colorToken, true);
            }
        }
    }
    return diagnostics;
}

}  // namespace mdux::tools::medui
