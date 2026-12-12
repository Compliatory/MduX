// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.gpos
// Role: Host-only reader of a TrueType font's `GPOS` mark anchors, pair kerning (with the legacy `kern` table) and cursive attachment.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-028 Script support, shaping in the baker (no shaping library in any target)
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// Compliance: ADR-086 Kerning, mark filtering and cursive attachment in the baker
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: Reads only the `mark`, `mkmk`, `kern` and `curs` features of a script's default language system. A lookup shape
//      it does not understand fails the parse rather than being skipped: a silently missing anchor or pair would
//      misplace a diacritic or a letter. Every count read from the font is bounded before it sizes anything.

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
    Base,  ///< mark-to-base or mark-to-ligature, the `mark` feature
    Mark,  ///< mark-to-mark, the `mkmk` feature
};

/// The scripts the baker positions marks of, as `GPOS` tags them. The enumerators are those of `gsub::Script`, which a
/// caller converts by value. Kerning is read for the first three only (ADR-088): `Arabic` and `Hebrew` are kerned by
/// nobody.
enum class Script : std::uint8_t { Latin, Greek, Cyrillic, Arabic, Hebrew, Devanagari, Thai };

/// What the `dist` feature does to one glyph (ADR-090): a horizontal placement and an advance, in font units.
struct Spacing {
    std::int32_t xPlacement{0};
    std::int32_t xAdvance{0};
};

/**
 * @brief Every mark anchor pair a font declares for the three scripts the baker positions.
 *
 * Owns copies of the numbers it read, so it outlives the font bytes.
 */
class MarkPositioning {
public:
    /// As below, reading the font's own `GDEF`.
    [[nodiscard]] static std::optional<MarkPositioning> parse(std::span<const std::byte> font, std::string& error, bool tier2 = false, bool tier4 = false);

    /// Reads `font` (a whole sfnt file), classing glyphs by `definitions`, the `GDEF` read once for `GSUB` and `GPOS`.
    /// On failure returns nullopt and says why in `error`. `tier2` reads the `arab` and `hebr` scripts too; a lookup shape
    /// of theirs the baker does not read then fails the parse, which it does not for a Tier 1 bake. Without it, `offset()`
    /// for either script anchors nothing.
    /// `tier4` reads the `dev2` and `thai` scripts too: `mark` and `mkmk`, and for `dev2` the mark features `abvm` and `blwm` and the
    /// `dist` feature, of which only single positioning (lookup type 1) with an x placement and an x advance is read; any other
    /// shape under `dist` fails the parse, because skipping it would draw a different spacing.
    [[nodiscard]] static std::optional<MarkPositioning> parse(std::span<const std::byte> font, const otlayout::Gdef& definitions, std::string& error,
                                                              bool tier2 = false, bool tier4 = false);

    /// The offset of `mark` from `attachee`, or nullopt when the font anchors no such pair. A later lookup of the
    /// same feature overrides an earlier one, as OpenType applies them. A lookup honours its flags and, with
    /// `UseMarkFilteringSet`, its set: a mark the lookup filters out is not anchored by it.
    ///
    /// When `attachee` is a ligature the font anchors per component, `component` says which (zero based). Absent, it
    /// is the last, where a mark that follows a ligature in the text goes. A component the ligature does not have
    /// anchors nothing.
    [[nodiscard]] std::optional<Offset> offset(Script script, Target target, std::uint16_t attachee, std::uint16_t mark,
                                               std::optional<std::size_t> component = std::nullopt) const;

    /// What `dist` says about `glyph` under `script`, nullopt when no `dist` lookup names it.
    [[nodiscard]] std::optional<Spacing> spacing(Script script, std::uint16_t glyph) const;

    /// Code points of the font package that this face does not draw (#454): a fallback face drew them, so their glyph
    /// numbers must not be looked up here.
    std::set<char32_t> foreign;

private:
    struct Anchor {
        std::int32_t x{0};
        std::int32_t y{0};
    };
    using Anchors = std::vector<std::optional<Anchor>>;  ///< one per mark class
    struct Subtable {
        std::map<std::uint16_t, std::pair<std::uint16_t, Anchor>> marks;      ///< glyph -> (class, anchor)
        std::map<std::uint16_t, std::vector<Anchors>>             attachees;  ///< glyph -> anchors per component, one for a base
    };
    struct Lookup {
        std::uint16_t         flags{0};
        std::uint16_t         markSet{0};  ///< the `GDEF` mark filtering set, when `flags` has UseMarkFilteringSet
        std::vector<Subtable> subtables;
    };

    std::array<std::array<std::vector<Lookup>, 2>, 7> lookups_;      ///< [script][target], in lookup-index order
    std::map<std::uint16_t, Spacing>                  distances_;    ///< `dist` of `dev2`, glyph to spacing, later lookups adding to earlier ones
    otlayout::Gdef                                    definitions_;  ///< classes, attachment classes and mark sets
};

/// What one `kern` lookup says about a pair.
struct KernValue {
    std::int64_t value{0};              ///< font units added to the first glyph's advance
    bool         matched{false};        ///< some subtable of some lookup holds the pair
    bool         unrepresentable{false};  ///< a matching record moves more than the first glyph's advance
};

/// Where a font's kerning comes from.
enum class KernSource : std::uint8_t {
    None,    ///< the font kerns nothing
    Gpos,    ///< the `kern` feature of `GPOS`: it wins whenever the font has one
    Legacy,  ///< the `kern` table, for a font with no `GPOS` `kern` feature
};

/**
 * @brief The pair kerning of a font: `GPOS` `PairPos` formats 1 and 2 under `kern`, and the legacy `kern` table.
 *
 * One source wins per font (ADR-086 decision 1): `GPOS` when any of Latin, Greek or Cyrillic (or the default script)
 * names a `kern` feature, otherwise the legacy table. The other is kept so that a caller can compare them.
 *
 * Only a first glyph's advance is representable as one number between two code points. A matching record that
 * places a glyph, moves it vertically, changes the second glyph or carries a second value record is reported
 * `unrepresentable` and never reduced to a number.
 */
class Kerning {
public:
    /// Reads `font` (a whole sfnt file). A font with neither source parses to `KernSource::None`. With `only`, the other
    /// source is not read or validated at all (a recipe that chose one is not blocked by the other's malformation); its
    /// presence is still recorded by `hasLegacy()`.
    [[nodiscard]] static std::optional<Kerning> parse(std::span<const std::byte> font, std::string& error,
                                                      std::optional<KernSource> only = std::nullopt);

    [[nodiscard]] KernSource source() const noexcept {
        return source_;
    }

    /// Whether the font has the kerning `source` names.
    [[nodiscard]] bool has(KernSource source) const noexcept {
        return source == KernSource::Gpos ? hasGpos_ : source == KernSource::Legacy ? !legacy_.empty() : false;
    }

    /// Takes the pairs from `source` instead, as a recipe that chose one did. A source the font lacks leaves it be.
    void use(KernSource source) noexcept {
        if (has(source)) {
            source_ = source;
        }
    }

    /// Whether a legacy `kern` table was read, whichever source won.
    [[nodiscard]] bool hasLegacy() const noexcept {
        return legacyPresent_;
    }

    /// What `GPOS` says about the pair under `script`'s `kern` lookups, each lookup adding the first subtable that
    /// holds the pair. Empty when the font has no `GPOS` `kern` feature.
    [[nodiscard]] KernValue gpos(Script script, std::uint16_t first, std::uint16_t second) const;

    /// What the legacy table says: the sum of the horizontal subtables' values, an overriding subtable replacing it.
    [[nodiscard]] KernValue legacy(std::uint16_t first, std::uint16_t second) const;

    /// The value that applies under the winning source.
    [[nodiscard]] KernValue adjustment(Script script, std::uint16_t first, std::uint16_t second) const;

    /// What kerning does to a pair that `marks` separate in the text.
    enum class Crossing : std::uint8_t {
        Passes,   ///< every `kern` lookup of the script skips them all, so the pair kerns as if adjacent
        Blocked,  ///< no lookup skips them all, so the font kerns nothing across them
        Mixed,    ///< some do and some do not: no single number is the font's answer
    };

    /// What `marks` between `first` and `second` do to this pair, judged lookup by lookup over the lookups that hold the
    /// pair (so two lookups that cancel in the sum are still two answers). No lookup holding it: `Passes`. The legacy
    /// table, which has no skip flags, blocks at any glyph between.
    [[nodiscard]] Crossing crossing(Script script, std::uint16_t first, std::uint16_t second, std::span<const std::uint16_t> marks) const;

private:
    struct Value {
        std::int32_t xAdvance{0};
        bool         plain{true};
    };
    struct PairSubtable {
        std::uint16_t                                          format{0};
        std::set<std::uint16_t>                                covered;
        std::map<std::pair<std::uint16_t, std::uint16_t>, Value> pairs;     ///< format 1
        std::map<std::uint16_t, std::uint16_t>                 firstClass;  ///< format 2
        std::map<std::uint16_t, std::uint16_t>                 secondClass;
        std::uint16_t                                          firstClasses{0};
        std::uint16_t                                          secondClasses{0};
        std::vector<Value>                                     matrix;  ///< firstClasses x secondClasses
    };
    struct Lookup {
        std::uint16_t             flags{0};
        std::uint16_t             markSet{0};
        std::vector<PairSubtable> subtables;
    };
    struct LegacyTable {
        bool                                                            overriding{false};
        std::map<std::pair<std::uint16_t, std::uint16_t>, std::int16_t> pairs;
    };

    /// The value of `lookup` for the pair, null when it skips an endpoint or no subtable holds it.
    [[nodiscard]] const Value* find(const Lookup& lookup, std::uint16_t first, std::uint16_t second) const;

    /// What the lookups at `indices` say about the pair.
    [[nodiscard]] KernValue evaluate(const std::vector<std::size_t>& indices, std::uint16_t first, std::uint16_t second) const;

    KernSource                          source_{KernSource::None};
    bool                                legacyPresent_{false};
    bool                                hasGpos_{false};
    std::vector<Lookup>                 lookupTable_;     ///< every lookup a script names, once
    std::array<std::vector<std::size_t>, 3> scriptLookups_;  ///< [script]: indices into `lookupTable_`, in lookup order
    std::vector<LegacyTable>            legacy_;
    otlayout::Gdef                              definitions_;
};

/// One glyph handed to cursive attachment: its identity and its advance in font units.
struct CursiveGlyph {
    std::uint16_t id{0};
    std::int32_t  advance{0};
};

/// Where one glyph ends up after cursive attachment, in font units, y up.
struct CursivePlacement {
    std::int64_t advance{0};  ///< the advance the glyph now has
    std::int64_t xOffset{0};
    std::int64_t yOffset{0};  ///< cumulative along its chain
};

/**
 * @brief The `curs` feature of one script: `CursivePos` (lookup type 3) over a glyph run.
 *
 * Integer font units throughout. The run is bounded before anything is computed, and a chain that loops is refused.
 */
class Cursive {
public:
    /// The most glyphs one run may hold.
    static constexpr std::size_t maxGlyphs = 4096;

    /// Reads the `curs` lookups of the default language system of `scriptTag` (for example "arab"), falling back to
    /// the default script. A font that names none parses to a `Cursive` that attaches nothing.
    [[nodiscard]] static std::optional<Cursive> parse(std::span<const std::byte> font, const otlayout::Gdef& definitions,
                                                      std::string_view scriptTag, std::string& error);

    /**
     * @brief Chains `glyphs`, given in logical order.
     *
     * @param rightToLeft whether the run is laid out right to left, which decides which glyph's advance the join moves.
     * @return one placement per glyph, or nullopt with the reason in `error`.
     */
    [[nodiscard]] std::optional<std::vector<CursivePlacement>> attach(std::span<const CursiveGlyph> glyphs, bool rightToLeft,
                                                                      std::string& error) const;

private:
    struct Anchor {
        std::int32_t x{0};
        std::int32_t y{0};
    };
    struct Record {
        std::optional<Anchor> entry;
        std::optional<Anchor> exit;
    };
    struct Subtable {
        std::map<std::uint16_t, Record> records;
    };
    struct Lookup {
        std::uint16_t         flags{0};
        std::uint16_t         markSet{0};
        std::vector<Subtable> subtables;
    };

    std::vector<Lookup> lookups_;
    otlayout::Gdef      definitions_;
};

}  // namespace mdux::tools::gpos
