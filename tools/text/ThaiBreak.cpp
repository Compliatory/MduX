// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — mdux.tools.thaibreak
// Role: Implementation of the committed Thai break opportunities' parsing, digest and safety checks.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-028 Script support, shaping in the baker (D6 HAZ-SCRIPT-008)
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: An offset is the index of the first code point of the next line. Every check refuses; none repairs. Whatever is not recognised as
//      safe at an offset is refused, so a character this file does not list cannot be broken before.

module;

module mdux.tools.thaibreak;

import std;
import mdux.evidence.digest;

namespace mdux::tools::thaibreak {

namespace {

[[nodiscard]] bool isThaiPoint(char32_t point) noexcept {
    return point >= 0x0E00 && point <= 0x0E7F;
}

[[nodiscard]] bool isThaiDigit(char32_t point) noexcept {
    return point >= 0x0E50 && point <= 0x0E59;
}

[[nodiscard]] bool isDigit(char32_t point) noexcept {
    return (point >= U'0' && point <= U'9') || isThaiDigit(point);
}

/// A vowel written before its consonant: it may begin a line and may not end one.
[[nodiscard]] bool isLeadingVowel(char32_t point) noexcept {
    return point >= 0x0E40 && point <= 0x0E44;
}

/// A character that belongs to the cluster before it, or repeats the word before it, so no line may begin with it: a vowel written after or
/// above or below its consonant (U+0E30..U+0E3A, U+0E45, U+0E47), the signs over it (U+0E48..U+0E4E), the repetition sign (U+0E46) and the
/// abbreviation sign (U+0E2F), and a character of the block this list does not name. Anything in the block that is neither a consonant, a
/// leading vowel nor a digit nor a symbol that stands alone is refused as a start.
[[nodiscard]] bool mayBeginLine(char32_t point) noexcept {
    if (!isThaiPoint(point)) {
        return true;  // another script: the Thai-block rules say nothing about it
    }
    if ((point >= 0x0E01 && point <= 0x0E2E) || isLeadingVowel(point) || isThaiDigit(point) || point == 0x0E3F || point == 0x0E4F || point == 0x0E5A ||
        point == 0x0E5B) {
        return true;
    }
    return false;
}

/// Space, tab and every Unicode space separator: a value and its unit may be written with any number of them between.
[[nodiscard]] bool isWhitespace(char32_t point) noexcept {
    return point == U' ' || point == U'\t' || point == 0x00A0 || point == 0x1680 || (point >= 0x2000 && point <= 0x200A) || point == 0x202F ||
           point == 0x205F || point == 0x3000;
}

[[nodiscard]] bool isSign(char32_t point) noexcept {
    return point == U'+' || point == U'-' || point == 0x2212;
}

[[nodiscard]] bool isValueJoiner(char32_t point) noexcept {
    return point == U'.' || point == U',' || point == U':' || point == U'/';
}

}  // namespace

std::string_view codeOf(Reason reason) noexcept {
    switch (reason) {
        case Reason::Missing:
        case Reason::Stale:
        case Reason::NotThai: return "TXT067";
        default: return "TXT068";
    }
}

bool containsThai(std::u32string_view text) noexcept {
    return std::ranges::any_of(text, isThaiPoint);
}

std::string digestOf(std::u32string_view text) {
    std::string utf8;
    for (const char32_t point : text) {
        if (point < 0x80) {
            utf8 += static_cast<char>(point);
        } else if (point < 0x800) {
            utf8 += static_cast<char>(0xC0 | (point >> 6));
            utf8 += static_cast<char>(0x80 | (point & 0x3F));
        } else if (point < 0x10000) {
            utf8 += static_cast<char>(0xE0 | (point >> 12));
            utf8 += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (point & 0x3F));
        } else {
            utf8 += static_cast<char>(0xF0 | (point >> 18));
            utf8 += static_cast<char>(0x80 | ((point >> 12) & 0x3F));
            utf8 += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (point & 0x3F));
        }
    }
    const auto hex = evidence::toHex(evidence::sha256(std::as_bytes(std::span{utf8.data(), utf8.size()})));
    return std::string{hex.data(), hex.size()};
}

std::optional<std::vector<std::size_t>> parseOffsets(std::string_view text, Refusal& refusal) {
    std::vector<std::size_t> offsets;
    if (text.empty()) {
        return offsets;
    }
    std::size_t from = 0;
    while (true) {
        const std::size_t comma = text.find(',', from);
        const std::string_view field = text.substr(from, comma == std::string_view::npos ? std::string_view::npos : comma - from);
        std::size_t value = 0;
        const auto  parsed = std::from_chars(field.data(), field.data() + field.size(), value);
        if (field.empty() || parsed.ec != std::errc{} || parsed.ptr != field.data() + field.size() || value > maxTextLength ||
            (field.size() > 1 && field.front() == '0')) {
            refusal = Refusal{Reason::Malformed, 0, std::format("'{}' is not a decimal offset of at most {} without leading zeros", field, maxTextLength)};
            return std::nullopt;
        }
        if (offsets.size() >= maxOffsets) {
            refusal = Refusal{Reason::OutOfRange, 0, std::format("more than {} opportunities for one string: split the string", maxOffsets)};
            return std::nullopt;
        }
        offsets.push_back(value);
        if (comma == std::string_view::npos) {
            return offsets;
        }
        from = comma + 1;
    }
}

std::vector<std::pair<std::size_t, std::size_t>> valueRunsOf(std::u32string_view text) {
    std::vector<std::pair<std::size_t, std::size_t>> runs;
    const std::size_t                               size = text.size();
    std::size_t                                     i    = 0;
    while (i < size) {
        if (!isDigit(text[i])) {
            ++i;
            continue;
        }
        std::size_t start = i;
        if (start > 0 && isSign(text[start - 1])) {
            --start;
        }
        std::size_t end = i;
        while (end < size && (isDigit(text[end]) || isValueJoiner(text[end]))) {
            ++end;
        }
        // Any run of whitespace between the number and its unit belongs to the run, not only one space.
        std::size_t token = end;
        while (token < size && isWhitespace(text[token])) {
            ++token;
        }
        if (token < size) {
            while (token < size && !isWhitespace(text[token])) {
                ++token;
            }
        } else {
            token = end;  // only whitespace follows: nothing is written with the number
        }
        end = std::max(end, token);
        runs.emplace_back(start, end);
        i = end;
    }
    return runs;
}

bool validate(std::u32string_view text, std::span<const std::size_t> offsets, Refusal& refusal) {
    const auto fail = [&refusal](Reason reason, std::size_t offset, std::string message) {
        refusal = Refusal{reason, offset, std::move(message)};
        return false;
    };
    if (text.size() > maxTextLength) {
        return fail(Reason::OutOfRange, 0, std::format("the string has {} characters, more than the {} a list is committed for", text.size(), maxTextLength));
    }
    if (!containsThai(text)) {
        return fail(Reason::NotThai, 0, "a list of break opportunities is for a string that holds Thai, and this one holds none");
    }
    if (offsets.size() > maxOffsets) {
        return fail(Reason::OutOfRange, 0, std::format("{} opportunities, more than the {} one string may commit", offsets.size(), maxOffsets));
    }
    const auto runs = valueRunsOf(text);
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        const std::size_t at = offsets[i];
        if (i > 0 && at <= offsets[i - 1]) {
            return fail(Reason::Unsorted, at, std::format("offset {} does not follow offset {}: the list is strictly increasing", at, offsets[i - 1]));
        }
        if (at == 0 || at >= text.size()) {
            return fail(Reason::OutOfRange, at, std::format("offset {} is not strictly inside a string of {} characters: a line starts and ends there anyway", at, text.size()));
        }
        if (isWhitespace(text[at])) {
            return fail(Reason::AtSpace, at, std::format("a line would begin with the space at offset {}: commit the offset after the spaces", at));
        }
        if (!mayBeginLine(text[at])) {
            return fail(Reason::InsideCluster, at, std::format("U+{:04X} at offset {} belongs to the cluster before it, or repeats the word before it, so no line may begin with it", static_cast<std::uint32_t>(text[at]), at));
        }
        if (isLeadingVowel(text[at - 1])) {
            return fail(Reason::InsideCluster, at, std::format("U+{:04X} before offset {} is written before its consonant, which must stay on its line", static_cast<std::uint32_t>(text[at - 1]), at));
        }
        for (const auto& [begin, end] : runs) {
            if (at > begin && at < end) {
                return fail(Reason::InsideValue, at, std::format("offset {} is inside a value and its unit (characters {} to {})", at, begin, end));
            }
        }
    }
    return true;
}

}  // namespace mdux::tools::thaibreak
