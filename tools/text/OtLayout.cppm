// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.otlayout
// Role: Host-only primitives of the OpenType layout tables: a bounds-checked reader, coverage, class definitions and `GDEF`.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-028 Script support, shaping in the baker (no shaping library in any target)
// Compliance: ADR-065 Glyph substitution and glyph-keyed font packages
// LLM: Every offset here comes from an untrusted font. A read past the table sets `Reader::overrun` and yields zero; the
//      caller must check it, since a silently zero glyph or offset would be a wrong substitution.

module;

export module mdux.tools.otlayout;

import std;

export namespace mdux::tools::otlayout {

/// Big-endian reads over one table. A read past the end sets `overrun` and returns zero.
struct Reader {
    std::span<const std::byte> bytes;
    mutable bool               overrun{false};

    [[nodiscard]] std::uint16_t u16(std::size_t at) const;
    [[nodiscard]] std::int16_t  i16(std::size_t at) const;
    [[nodiscard]] std::uint32_t u32(std::size_t at) const;
    [[nodiscard]] std::string   tag(std::size_t at) const;
};

/// The glyphs of a coverage table, in coverage-index order. Sets `r.overrun` for a format or a range it cannot read.
[[nodiscard]] std::vector<std::uint16_t> coverage(const Reader& r, std::size_t at);

/// A class definition table: glyph to class, class 0 omitted. Sets `r.overrun` for a format it cannot read.
[[nodiscard]] std::map<std::uint16_t, std::uint16_t> classDef(const Reader& r, std::size_t at);

/// The table `tag` of an sfnt file: an empty span when the font has none, nullopt when its record leaves the file.
[[nodiscard]] std::optional<std::span<const std::byte>> table(std::span<const std::byte> font, std::string_view tag);

/**
 * @brief What `GDEF` says about glyphs, which lookup flags filter by.
 *
 * Owns its numbers, so it outlives the font bytes.
 */
struct Gdef {
    bool                                   present{false};
    std::map<std::uint16_t, std::uint16_t> classes;            ///< 1 base, 2 ligature, 3 mark, 4 component
    std::map<std::uint16_t, std::uint16_t> attachmentClasses;  ///< mark attachment classes
    std::vector<std::set<std::uint16_t>>   markSets;           ///< version 1.2 and later

    /// An absent table parses to a `Gdef` that is not `present`. A malformed one fails and says why in `error`.
    [[nodiscard]] static std::optional<Gdef> parse(std::span<const std::byte> font, std::string& error);

    [[nodiscard]] std::uint16_t classOf(std::uint16_t glyph) const;

    /// Whether a lookup with `flags` (and, for 0x0010, the mark filtering set `markSet`) passes over `glyph`.
    [[nodiscard]] bool skips(std::uint16_t flags, std::uint16_t markSet, std::uint16_t glyph) const;
};

}  // namespace mdux::tools::otlayout
