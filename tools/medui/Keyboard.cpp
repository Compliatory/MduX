// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.medui.keyboard
// Role: Implementation of keyboard and keypad resolution (#488).
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/TextEntryCompileTests.cpp first. A mark is admitted for what it composes with, not for
//      itself: no field holds a lone mark.

module;

module mdux.tools.medui.keyboard;

import std;
import mdux.core.result;
import mdux.font.schema;
import mdux.medui.compose;
import mdux.medui.field;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.kbdbake;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.layout;
import mdux.tools.medui.textbudget;

namespace mdux::tools::medui {

namespace ms = mdux::medui;

namespace {

[[nodiscard]] const ast::Value* valueOf(const ResolvedNode& node, std::string_view name) {
    const auto found = std::ranges::find(node.source.fields, name, &ast::Field::name);
    return found == node.source.fields.end() ? nullptr : found->value.get();
}

[[nodiscard]] bool isField(std::string_view component) noexcept {
    return component == "TextInput" || component == "TextArea";
}

/// `layout` without its line-break keys, for a keyboard whose target is one line. A row left empty goes too.
[[nodiscard]] ResolvedKeys singleLine(const ResolvedKeys& layout) {
    ResolvedKeys kept{.locale = layout.locale, .rowLengths = {}, .keys = {}};
    std::size_t  first = 0;
    for (const std::uint8_t length : layout.rowLengths) {
        std::uint8_t held = 0;
        for (std::size_t index = first; index < first + length; ++index) {
            if (layout.keys[index].command != ms::KeyCommand::NewLine) {
                kept.keys.push_back(layout.keys[index]);
                ++held;
            }
        }
        first += length;
        if (held > 0) {
            kept.rowLengths.push_back(held);
        }
    }
    return kept;
}

/// A keypad's keys in one locale: the digits as a telephone sets them, then the row of the others.
[[nodiscard]] ResolvedKeys keypadKeys(ms::KeypadKeys kind, const KeyboardLocaleInput& locale) {
    const mdux::text::NumberFormat format = locale.numberFormat.value_or(mdux::text::NumberFormat{});
    const auto                     scalar = [](char32_t point) { return ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = point}; };
    const auto                     command = [](ms::KeyCommand what) { return ms::KeyboardKey{.command = what}; };
    const auto                     digit   = [&](std::uint32_t value) { return scalar(format.zeroDigit + value); };

    ResolvedKeys resolved{.locale = std::string{locale.locale}, .rowLengths = {3, 3, 3}, .keys = {}};
    for (std::uint32_t value = 1; value <= 9; ++value) {
        resolved.keys.push_back(digit(value));
    }
    if (kind == ms::KeypadKeys::Digits) {
        resolved.keys.insert(resolved.keys.end(), {command(ms::KeyCommand::DeleteBack), digit(0), command(ms::KeyCommand::Commit)});
        resolved.rowLengths.push_back(3);
        return resolved;
    }
    const char32_t extra = kind == ms::KeypadKeys::DigitsDecimal ? format.decimal : format.minus;
    resolved.keys.insert(resolved.keys.end(), {scalar(extra), digit(0), command(ms::KeyCommand::DeleteBack), command(ms::KeyCommand::Commit)});
    resolved.rowLengths.insert(resolved.rowLengths.end(), {std::uint8_t{3}, std::uint8_t{1}});
    return resolved;
}

}  // namespace

KeyboardResult resolveKeyboards(const LayoutResult& layout, std::string_view file, const KeyboardInputs& inputs) {
    KeyboardResult result;
    for (const ResolvedNode& node : layout.nodes) {
        const bool keypad = node.component == "NumericKeypad";
        if (!keypad && node.component != "Keyboard") {
            continue;
        }
        const ast::Value* target = valueOf(node, "target");
        const ast::Value* chosen = valueOf(node, keypad ? "keys" : "layout");
        if (target == nullptr || chosen == nullptr || inputs.font == nullptr) {
            continue;  // already refused by analyze() or by the stage that loads the font
        }
        const auto report = [&](Code code, const ast::Value& at, std::string message) {
            result.diagnostics.push_back(diagnose(code, std::string{file}, at.position.line, at.position.column, std::move(message)));
        };

        const auto field = std::ranges::find(layout.nodes, std::string_view{target->text}, &ResolvedNode::id);
        // A keypad also types into a QuantityInput (#541); a keyboard of letters does not.
        if (field == layout.nodes.end() || (!isField(field->component) && !(keypad && field->component == "QuantityInput"))) {
            report(Code::ReferenceKindMismatch, *target, std::format("'{}' types into '{}', which is no TextInput or TextArea of this screen", node.id, target->text));
            continue;
        }
        // What the field's cells admit: the font's charset, narrowed by the field's own when it names one.
        std::span<const mdux::font::CharsetRange> narrowed;
        if (const ast::Value* name = valueOf(*field, "charset"); name != nullptr) {
            const auto rule = std::ranges::find(inputs.charsets, std::string_view{name->text}, &DynamicTextRule::name);
            if (rule == inputs.charsets.end()) {
                continue;  // MEDUI-E035, already reported
            }
            narrowed = rule->produces;
        }
        const bool areaTarget = field->component == "TextArea";
        const auto accepted   = [&](char32_t scalar) {
            return inputs.font->permits(scalar) && ms::admits(narrowed, scalar);
        };

        ResolvedKeyboard keyboard{.nodeId  = node.id,
                                  .target  = target->text,
                                  .layout  = keypad ? std::string{} : chosen->text,
                                  .kind    = keypad ? ms::keypadKeysFromWire(chosen->text).value_or(ms::KeypadKeys::Digits) : ms::KeypadKeys::Layout,
                                  .locales = {}};
        const std::size_t before = result.diagnostics.size();
        for (const KeyboardLocaleInput& locale : inputs.locales) {
            if (keypad) {
                if (keyboard.kind != ms::KeypadKeys::Digits && !locale.numberFormat.has_value()) {
                    report(Code::LocaleRenderingMissing,
                           *chosen,
                           std::format("'{}' offers {}, and locale {} declares no [numberFormat]", node.id, chosen->text, locale.locale));
                    continue;
                }
                keyboard.locales.push_back(keypadKeys(keyboard.kind, locale));
            } else {
                const auto matches = [&](const KeyboardLayoutInput& entry) {
                    return entry.id == chosen->text && entry.layout.locale == locale.locale;
                };
                const auto found = std::ranges::find_if(inputs.layouts, matches);
                if (found == inputs.layouts.end()) {
                    report(Code::UnknownResourceId,
                           *chosen,
                           std::format("keyboard layout '{}' has no keys for the approved locale {}", chosen->text, locale.locale));
                    continue;
                }
                const ResolvedKeys whole{.locale = std::string{locale.locale}, .rowLengths = found->layout.rowLengths, .keys = found->layout.keys};
                keyboard.locales.push_back(areaTarget ? whole : singleLine(whole));
            }
        }
        if (result.diagnostics.size() != before) {
            continue;
        }

        for (const ResolvedKeys& keys : keyboard.locales) {
            std::vector<char32_t> legends;
            for (const ms::KeyboardKey& key : keys.keys) {
                for (const char32_t scalar : {key.scalar, key.shifted}) {
                    if (scalar == 0) {
                        continue;
                    }
                    // A mark is admitted for what it makes with a letter of this keyboard.
                    bool admitted = accepted(scalar);
                    if (ms::isCombiningMark(scalar)) {
                        admitted = std::ranges::any_of(keys.keys, [&](const ms::KeyboardKey& other) {
                            return std::ranges::any_of(std::array{other.scalar, other.shifted}, [&](char32_t letter) {
                                const auto composed = letter == 0 ? std::nullopt : ms::composeWithMark(letter, scalar);
                                return composed.has_value() && accepted(*composed);
                            });
                        });
                    }
                    if (!admitted) {
                        report(Code::KeyboardEscapesCharset,
                               *chosen,
                               std::format("'{}' types U+{:04X} in {}, which its target '{}' does not accept",
                                           node.id,
                                           static_cast<std::uint32_t>(scalar),
                                           keys.locale,
                                           field->id));
                    }
                }
                for (const bool shifted : {false, true}) {
                    if (const char32_t legend = ms::keyLegend(key, shifted); legend != 0) {
                        legends.push_back(legend);
                    }
                }
            }
            std::ranges::sort(legends);
            legends.erase(std::ranges::unique(legends).begin(), legends.end());

            // Every legend of every key must be drawable inside its face, shifted or not.
            const ms::KeyboardLocale shape{.locale = keys.locale, .rowLengths = keys.rowLengths, .keys = keys.keys};
            const ms::NodeRect       bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                            .y      = static_cast<std::int32_t>(node.bounds.y),
                                            .width  = static_cast<std::int32_t>(node.bounds.width),
                                            .height = static_cast<std::int32_t>(node.bounds.height)};
            const auto               envelope = ms::keyEnvelope(*inputs.font);
            for (std::size_t index = 0; ms::keyboardShaped(shape) && index < keys.keys.size(); ++index) {
                const ms::NodeRect face = ms::keyboardFace(ms::keyboardCell(shape, bounds, index));
                for (const bool shifted : {false, true}) {
                    const char32_t legend = ms::keyLegend(keys.keys[index], shifted);
                    if (legend == 0) {
                        continue;
                    }
                    const mdux::font::GlyphRecord* glyph = inputs.font->permits(legend) ? inputs.font->find(legend) : nullptr;
                    if (glyph == nullptr || glyph->isBlank()) {
                        report(Code::KeyboardEscapesCharset,
                               *chosen,
                               std::format("'{}' shows U+{:04X} on a key in {}, which font package '{}' cannot draw",
                                           node.id,
                                           static_cast<std::uint32_t>(legend),
                                           keys.locale,
                                           inputs.font->id));
                    } else if (!envelope.has_value() || static_cast<std::int64_t>(glyph->width) > face.width || envelope->height > face.height) {
                        report(Code::TextBudgetExceeded,
                               *chosen,
                               std::format("'{}' has a key of {}x{} in {}, smaller than the legends it shows", node.id, face.width, face.height, keys.locale));
                    }
                }
            }
            result.drawn.push_back(DrawnText{.nodeId     = node.id,
                                             .what       = keypad ? chosen->text : std::format("kbd:{}", chosen->text),
                                             .role       = "Body",
                                             .locale     = keys.locale,
                                             .font       = inputs.font,
                                             .codePoints = std::move(legends),
                                             .line       = chosen->position.line,
                                             .column     = chosen->position.column});
        }
        result.keyboards.push_back(std::move(keyboard));
    }
    return result;
}

}  // namespace mdux::tools::medui
