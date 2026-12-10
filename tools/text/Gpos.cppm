// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.gpos
// Role: Host-only reader of the mark-to-base and mark-to-mark anchors of a TrueType `GPOS` table.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-028 Script support, shaping in the baker (no shaping library in any target)
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// LLM: Reads only the `mark` and `mkmk` features of a script's default language system. A lookup shape it does not
//      understand fails the parse rather than being skipped: a silently missing anchor would misplace a diacritic.

module;

export module mdux.tools.gpos;

import std;
import mdux.tools.otlayout;

export namespace mdux::tools::gpos {

/// Where a mark's origin goes, in font units, y up, from the origin of the glyph it attaches to.
struct Offset {
    std::int32_t x{0};
    std::int32_t y{0};
};

/// What a mark attaches to.
enum class Target : std::uint8_t {
    Base,  ///< mark-to-base, the `mark` feature
    Mark,  ///< mark-to-mark, the `mkmk` feature
};

/// The scripts of the v1 repertoire, as `GPOS` tags them.
enum class Script : std::uint8_t { Latin, Greek, Cyrillic };

/**
 * @brief Every mark anchor pair a font declares for the three scripts the baker positions.
 *
 * Owns copies of the numbers it read, so it outlives the font bytes.
 */
class MarkPositioning {
public:
    /// As below, reading the font's own `GDEF`.
    [[nodiscard]] static std::optional<MarkPositioning> parse(std::span<const std::byte> font, std::string& error);

    /// Reads `font` (a whole sfnt file), classing glyphs by `definitions`, the `GDEF` read once for `GSUB` and `GPOS`.
    /// On failure returns nullopt and says why in `error`.
    [[nodiscard]] static std::optional<MarkPositioning> parse(std::span<const std::byte> font, const otlayout::Gdef& definitions, std::string& error);

    /// The offset of `mark` from `attachee`, or nullopt when the font anchors no such pair. A later lookup of the
    /// same feature overrides an earlier one, as OpenType applies them.
    [[nodiscard]] std::optional<Offset> offset(Script script, Target target, std::uint16_t attachee, std::uint16_t mark) const;

    /// Code points of the font package that this face does not draw (#454): a fallback face drew them, so their glyph
    /// numbers must not be looked up here.
    std::set<char32_t> foreign;

private:
    struct Anchor {
        std::int32_t x{0};
        std::int32_t y{0};
    };
    struct Subtable {
        std::map<std::uint16_t, std::pair<std::uint16_t, Anchor>>        marks;      ///< glyph -> (class, anchor)
        std::map<std::uint16_t, std::vector<std::optional<Anchor>>>      attachees;  ///< glyph -> anchor per class
    };
    struct Lookup {
        std::uint16_t         flags{0};
        std::vector<Subtable> subtables;
    };

    /// Whether `flags` make a lookup skip `glyph`, by the class `GDEF` gives it.
    [[nodiscard]] bool ignored(std::uint16_t flags, std::uint16_t glyph) const;

    std::array<std::array<std::vector<Lookup>, 2>, 3> lookups_;       ///< [script][target], in lookup-index order
    std::map<std::uint16_t, std::uint16_t>            glyphClasses_;  ///< `GDEF`: 1 base, 2 ligature, 3 mark
};

}  // namespace mdux::tools::gpos
