// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.medui.keyboard
// Role: Resolves each `Keyboard` and `NumericKeypad` to its keys in every approved locale, and refuses one that
//       could type what its field does not accept (#488).
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-053 Governed text entry across scripts
// Compliance: ADR-054 Text entry components over baked keyboard layouts
// LLM: Read ADR-054 first. The device never checks a layout against a charset: it refuses the keystroke, one at a
//      time, in front of an operator. This stage is the only place the whole keyboard is judged.

export module mdux.tools.medui.keyboard;

import std;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.kbdbake;
import mdux.tools.medui.layout;
import mdux.tools.medui.textbudget;

export namespace mdux::tools::medui {

/// One locale's keys, as the compiled screen carries them.
struct ResolvedKeys {
    std::string                           locale;
    std::vector<std::uint8_t>             rowLengths;
    std::vector<mdux::medui::KeyboardKey> keys;
};

struct ResolvedKeyboard {
    std::string               nodeId;
    std::string               target;
    std::string               layout;  ///< empty for a keypad
    mdux::medui::KeypadKeys   kind{mdux::medui::KeypadKeys::Layout};
    std::vector<ResolvedKeys> locales;  ///< one per approved locale, in the order the recipe approves them
};

/// A `[keyboards]` entry: the id `kbd("ID")` names, and one baked layout under it.
struct KeyboardLayoutInput {
    std::string                  id;
    mdux::tools::kbdbake::Layout layout;
};

/// What an approved locale gives a keypad: its name, and how it writes a number.
struct KeyboardLocaleInput {
    std::string_view                         locale;
    std::optional<mdux::text::NumberFormat> numberFormat;
};

struct KeyboardInputs {
    const mdux::font::FontPackage*       font{nullptr};
    std::span<const KeyboardLocaleInput> locales{};
    std::span<const KeyboardLayoutInput> layouts{};
    std::span<const DynamicTextRule>     charsets{};
};

struct KeyboardResult {
    std::vector<ResolvedKeyboard>             keyboards;
    std::vector<DrawnText>                    drawn;  ///< the legends, for the legibility check
    std::vector<mdux::tools::cli::Diagnostic> diagnostics;
};

/**
 * @brief Resolves and checks every keyboard of a laid-out screen.
 *
 * A screen with none is answered with nothing. A keyboard of a `TextInput` is given its layout without the
 * line-break keys, which a single line cannot take. Reports `MDUX-X018` for a target that is no text field,
 * `MEDUI-E035` for a locale with no layout, `MDUX-X019` for a key the field would refuse or the font
 * cannot show, and `MDUX-X017` for a keypad whose locale does not say how it writes a number.
 */
[[nodiscard]] KeyboardResult resolveKeyboards(const LayoutResult& layout, std::string_view file, const KeyboardInputs& inputs);

}  // namespace mdux::tools::medui
