// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.bidi
// Role: The Unicode Bidirectional Algorithm and the left-to-right isolation of values, for the text baker only.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-052 Bidirectional text resolved at bake time
// LLM: Read ADR-052 first. resolve()/reorder() are UAX #9 and are checked against the Unicode conformance files;
//      islandsOf() is this repository's own rule and is what keeps a value and its unit in one piece. The device
//      gets positioned glyphs and must never import this module.

module;

export module mdux.tools.bidi;

import std;

export namespace mdux::tools::bidi {

/// The Bidi_Class values of UAX #9.
enum class Class : std::uint8_t { L, R, AL, EN, ES, ET, AN, CS, NSM, BN, B, S, WS, ON, LRE, LRO, RLE, RLO, PDF, LRI, RLI, FSI, PDI };

/// The Bidi_Class of a code point, the default of an unassigned one included.
[[nodiscard]] Class classOf(char32_t point) noexcept;

/// The other half of a bracket pair (BidiBrackets.txt), and whether `point` is the opening one.
struct Bracket {
    char32_t pair;
    bool     opening;
};
[[nodiscard]] std::optional<Bracket> bracketOf(char32_t point) noexcept;

/// Bidi_Mirrored: whether a code point must be drawn mirrored at a right-to-left level.
[[nodiscard]] bool isMirrored(char32_t point) noexcept;
/// Bidi_Mirroring_Glyph, or zero for a mirrored character no other character depicts.
[[nodiscard]] char32_t mirrorOf(char32_t point) noexcept;

/// The levels of one paragraph after rules P1 to I2.
struct Paragraph {
    std::uint8_t              level{0};
    std::vector<Class>        classes;  ///< the original classes, which L1 reads
    std::vector<std::uint8_t> levels;
    std::vector<bool>         removed;  ///< removed by rule X9: no level, no position
};

/**
 * @brief Resolves one paragraph.
 * @param classes the original class of every character
 * @param points the characters, for bracket pairs (rule N0); empty to resolve classes alone
 * @param level the paragraph level, or none to take it from the first strong character (P2, P3), which only the
 *        conformance files ask for: a locale declares the direction of its text.
 */
[[nodiscard]] Paragraph resolve(std::span<const Class> classes, std::span<const char32_t> points, std::optional<std::uint8_t> level);

/// One line of a paragraph after rules L1 and L2.
struct Line {
    std::vector<std::uint8_t> levels;  ///< per character of `[begin, end)`
    std::vector<std::size_t>  order;   ///< paragraph indices in visual order, left to right; removed ones absent
};
[[nodiscard]] Line reorder(const Paragraph& paragraph, std::size_t begin, std::size_t end);

/// A half-open range of a string that is drawn left to right as one piece inside right-to-left text.
struct Island {
    std::size_t begin;
    std::size_t end;

    [[nodiscard]] bool operator==(const Island&) const noexcept = default;
};

/**
 * @brief The values, units and identifiers of a right-to-left string (ADR-052).
 *
 * A span from one left-to-right letter or digit to the last one with no right-to-left letter (and no U+FFFC, which
 * stands for a word drawn apart) between, together with
 * the signs and symbols written against it and the brackets it opens or closes. None when a bracket pair straddles a
 * span, which the baker refuses rather than draw half a pair on each side.
 */
[[nodiscard]] std::optional<std::vector<Island>> islandsOf(std::u32string_view text);

/// One character of a line in the order it is drawn.
struct Visual {
    std::size_t index;      ///< into the logical string
    char32_t    point;      ///< what is drawn: the mirrored character at a right-to-left level
    bool        mirrorless;  ///< mirrored, at a right-to-left level, and no character depicts it
};

/// A whole string of a right-to-left paragraph, its islands isolated, ready to be reordered line by line.
class RightToLeft {
public:
    /// None where islandsOf() gives none. `opaque` lists the indices of characters that stand for something the
    /// baker draws apart (a message's word slot): each is isolated and takes no side.
    [[nodiscard]] static std::optional<RightToLeft> of(std::u32string_view text, std::span<const std::size_t> opaque = {});

    [[nodiscard]] std::span<const Island> islands() const noexcept { return islands_; }
    /// The characters of the logical range `[begin, end)` in visual order.
    [[nodiscard]] std::vector<Visual> line(std::size_t begin, std::size_t end) const;

private:
    std::u32string           augmented_;  ///< the string with the isolating characters inserted
    std::vector<std::size_t> position_;   ///< logical index -> index in `augmented_`
    std::vector<std::size_t> logical_;    ///< the reverse, npos for an inserted character
    std::vector<Island>      islands_;
    Paragraph                paragraph_;
};

}  // namespace mdux::tools::bidi
