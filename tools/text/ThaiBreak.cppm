// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — mdux.tools.thaibreak
// Role: The committed, per-string break opportunities of Thai text: their text form, the digest that ties a list to its string, and the checks that refuse an opportunity that would split a cluster or a value from its unit.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-028 Script support, shaping in the baker (D2 Tier 4: baked break opportunities for Thai, D6 HAZ-SCRIPT-008)
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: Read ADR-090 decision 6 first. Thai has no spaces between words, so the baker computes no word segmentation: a reviewer commits
//      the code point offsets where a line may end, per string, and a string that holds Thai and has no list is refused. This module
//      never decides where a break is good; it refuses an offset that is unsafe whoever wrote it. A list is tied to its string by a
//      digest, so editing the string without the list is refused rather than breaking at stale offsets.

module;

export module mdux.tools.thaibreak;

import std;
import mdux.evidence.digest;
import mdux.tools.linebreak;
import mdux.tools.normalize;

export namespace mdux::tools::thaibreak {

/// Why a list, or an opportunity in it, was refused.
enum class Reason : std::uint8_t {
    Missing,       ///< a string that holds Thai and no committed list for it
    Stale,         ///< the list's digest is not the digest of the string it is committed for
    Malformed,     ///< the text form of the list is not comma-separated decimal offsets
    Unsorted,      ///< offsets not strictly increasing
    OutOfRange,    ///< an offset at the start or the end of the string, or past it, or more offsets than the bound
    InsideCluster, ///< before a mark or a vowel written after its consonant, after a vowel written before its consonant, or before U+0E46 or U+0E2F
    AtSpace,       ///< before a space, which would begin a line with it
    InsideValue,   ///< inside a value and the unit it is written with (HAZ-SCRIPT-008)
    NotThai,       ///< a list for a string that holds no Thai
};

/// The diagnostic code of `reason`: TXT067 (Missing, Stale, NotThai), TXT068 (every other).
[[nodiscard]] std::string_view codeOf(Reason reason) noexcept;

/// A refusal: why, which offset (zero for the list as a whole) and in words.
struct Refusal {
    Reason      reason{Reason::Missing};
    std::size_t offset{0};
    std::string message;
};

/// The most opportunities one string may commit; a longer text is split into several strings.
inline constexpr std::size_t maxOffsets = 256;

/// The longest string a list may be committed for.
inline constexpr std::size_t maxTextLength = 65536;

/// Whether any character of `text` is in the Thai block (U+0E00..U+0E7F).
[[nodiscard]] bool containsThai(std::u32string_view text) noexcept;

/// The SHA-256, lower-case hexadecimal, of `text` encoded as UTF-8. The digest a list records for the string it is committed for.
[[nodiscard]] std::string digestOf(std::u32string_view text);

/// Reads `"3,9,14"` (decimal code point offsets, no spaces) and `""` (none). Nullopt, with `Malformed` in `refusal`, for anything else.
[[nodiscard]] std::optional<std::vector<std::size_t>> parseOffsets(std::string_view text, Refusal& refusal);

/// The half-open code point ranges of `text` holding a value and its unit: a run of digits, with `.`, `,`, `:` and `/` among them and an
/// immediately preceding sign, then, after at most one space, the rest of the space-delimited token (`120 mmHg`, `36.6°C`, `5 %`).
/// Deliberately wide: in Thai the token after a value runs to the next space, and no opportunity is accepted inside any of it.
[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> valueRunsOf(std::u32string_view text);

/// Whether `offsets` are acceptable opportunities for `text`: strictly increasing, strictly inside it, each at a boundary no cluster spans
/// and no space follows, and none inside a value and its unit. False, with the first fault in `refusal`.
[[nodiscard]] bool validate(std::u32string_view text, std::span<const std::size_t> offsets, Refusal& refusal);

}  // namespace mdux::tools::thaibreak
