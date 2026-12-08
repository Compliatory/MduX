// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.medui.legibility
// Role: Implementation of the minimum text size check.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: The measure is the baked ink of a reference capital, never `pixelSize`. A script gains a figure only with a
//      record of how it is measured; until then `legibilityMinima()` answers nothing and the text is refused.

module;

module mdux.tools.medui.legibility;

import std;
import mdux.font.schema;
import mdux.tools.cli;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.textbudget;

namespace mdux::tools::medui {

namespace {

[[nodiscard]] bool within(char32_t point, char32_t first, char32_t last) noexcept {
    return point >= first && point <= last;
}

[[nodiscard]] std::string millimetres(std::uint64_t micrometres) {
    // To the micrometre: rounded further, a refused height can print as the minimum it misses.
    return std::format("{}.{:03} mm", micrometres / 1000, micrometres % 1000);
}

}  // namespace

LegibilityScript scriptOf(char32_t point) noexcept {
    if (within(point, U'A', U'Z') || within(point, U'a', U'z') || point == 0x00AA || point == 0x00BA || within(point, 0x00C0, 0x00D6)
        || within(point, 0x00D8, 0x00F6) || within(point, 0x00F8, 0x02AF) || within(point, 0x1E00, 0x1EFF) || within(point, 0x2C60, 0x2C7F)
        || within(point, 0xA720, 0xA7FF)) {
        return LegibilityScript::Latin;
    }
    if (point < 0x0080 || within(point, 0x0080, 0x00BF) || point == 0x00D7 || point == 0x00F7 || within(point, 0x02B0, 0x036F)
        || within(point, 0x2000, 0x2BFF)) {
        return LegibilityScript::Common;
    }
    if (within(point, 0x0370, 0x03FF) || within(point, 0x1F00, 0x1FFF)) {
        return LegibilityScript::Greek;
    }
    if (within(point, 0x0400, 0x052F) || within(point, 0x2DE0, 0x2DFF) || within(point, 0xA640, 0xA69F)) {
        return LegibilityScript::Cyrillic;
    }
    if (within(point, 0x3400, 0x4DBF) || within(point, 0x4E00, 0x9FFF) || within(point, 0xF900, 0xFAFF) || within(point, 0x20000, 0x3FFFF)) {
        return LegibilityScript::Han;
    }
    return LegibilityScript::Other;
}

std::string_view legibilityScriptName(LegibilityScript script) noexcept {
    switch (script) {
        case LegibilityScript::Common: return "digits and punctuation";
        case LegibilityScript::Latin: return "Latin";
        case LegibilityScript::Greek: return "Greek";
        case LegibilityScript::Cyrillic: return "Cyrillic";
        case LegibilityScript::Han: return "Han";
        case LegibilityScript::Other: return "an unrecorded script";
    }
    return "an unrecorded script";
}

std::optional<LegibilityMinima> legibilityMinima(LegibilityScript script) noexcept {
    switch (script) {
        case LegibilityScript::Common:
        case LegibilityScript::Latin:
        case LegibilityScript::Greek:
        case LegibilityScript::Cyrillic: return LegibilityMinima{.arcMinutes = 16, .criticalArcMinutes = 20};
        case LegibilityScript::Han:
        case LegibilityScript::Other: return std::nullopt;
    }
    return std::nullopt;
}

std::uint64_t heightForAngle(std::uint32_t distanceMillimetres, std::uint32_t arcMinutes) noexcept {
    // One arc minute is 0.000290888 rad, so at d mm it spans d * 0.290888 um. Small-angle, rounded up.
    const std::uint64_t scaled = std::uint64_t{distanceMillimetres} * arcMinutes * 290888U;
    return (scaled + 999999U) / 1000000U;
}

std::optional<std::uint32_t> capHeightRows(const mdux::font::FontPackage& font, LegibilityScript script) noexcept {
    // Flat-topped capitals, then flat-topped digits: a round letter overshoots the cap height.
    const std::u32string_view own = script == LegibilityScript::Cyrillic ? std::u32string_view{U"НПТЕ"}
                                    : script == LegibilityScript::Greek  ? std::u32string_view{U"ΗΙΕΤ"}
                                                                         : std::u32string_view{};
    constexpr std::u32string_view shared{U"HIEFKLTXZ147"};
    for (const std::u32string_view references : {own, shared}) {
        for (const char32_t reference : references) {
            const auto found = std::ranges::find(font.glyphs, reference, &mdux::font::GlyphRecord::codePoint);
            if (found != font.glyphs.end() && !found->isBlank() && found->bitmapOriginY > 0) {
                return static_cast<std::uint32_t>(found->bitmapOriginY);
            }
        }
    }
    return std::nullopt;
}

std::vector<mdux::tools::cli::Diagnostic> checkLegibility(std::span<const DrawnText>   drawn,
                                                          std::span<const std::string> critical,
                                                          std::uint32_t                pixelPitchMicrometres,
                                                          std::uint32_t                viewingDistanceMillimetres,
                                                          std::string_view             file) {
    std::vector<mdux::tools::cli::Diagnostic>                                found;
    std::set<std::tuple<std::string, std::string, std::string, std::uint8_t>> reported;

    for (const DrawnText& text : drawn) {
        const bool strict = std::ranges::find(critical, text.nodeId) != critical.end();
        for (const char32_t point : text.codePoints) {
            const LegibilityScript script = scriptOf(point);
            const std::string      font{text.font->id};
            const auto             key    = std::tuple{text.nodeId, font, text.locale, static_cast<std::uint8_t>(script)};
            if (reported.contains(key)) {
                continue;
            }
            const std::string where = std::format("'{}' ({} in {}{})",
                                                  text.nodeId,
                                                  text.what,
                                                  text.role,
                                                  text.locale.empty() ? std::string{} : std::format(", locale {}", text.locale));
            const auto refuse = [&](std::string message) {
                reported.insert(key);
                found.push_back(diagnose(Code::TextBelowLegibleSize, std::string{file}, text.line, text.column, std::move(message)));
            };
            const auto minima = legibilityMinima(script);
            if (!minima.has_value()) {
                refuse(std::format("{} draws U+{:04X} of {}, for which no minimum size is recorded, so its legibility cannot be shown",
                                   where,
                                   static_cast<std::uint32_t>(point),
                                   legibilityScriptName(script)));
                continue;
            }
            const auto rows = capHeightRows(*text.font, script);
            if (!rows.has_value()) {
                refuse(std::format("{} is drawn in font '{}', which bakes no reference capital or digit, so its size cannot be measured",
                                   where,
                                   font));
                continue;
            }
            const std::uint32_t angle    = strict ? minima->criticalArcMinutes : minima->arcMinutes;
            const std::uint64_t measured = std::uint64_t{*rows} * pixelPitchMicrometres;
            const std::uint64_t needed   = heightForAngle(viewingDistanceMillimetres, angle);
            if (measured < needed) {
                refuse(std::format("{} has a {} cap height of {} ({} px of font '{}' at {} um), below the {} minimum of {} "
                                   "({} arc minutes at {} mm)",
                                   where,
                                   legibilityScriptName(script),
                                   millimetres(measured),
                                   *rows,
                                   font,
                                   pixelPitchMicrometres,
                                   strict ? "safety-critical" : "text",
                                   millimetres(needed),
                                   angle,
                                   viewingDistanceMillimetres));
            }
        }
    }
    return found;
}

}  // namespace mdux::tools::medui
