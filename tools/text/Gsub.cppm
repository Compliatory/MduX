// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.gsub
// Role: Host-only reader and applier of the closed `GSUB` feature lists of Tiers 1, 2 (Arabic, Hebrew) and 4 (Devanagari, Thai) of a TrueType font.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-028 Script support, shaping in the baker (D2: a closed feature list per tier)
// Compliance: ADR-065 Glyph substitution and glyph-keyed font packages
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: Read ADR-065 and ADR-088 first. The feature lists are closed and a lookup type outside them is refused when a
//      string reaches it, never skipped: skipping would draw a different word. Widening either list is a change to
//      ADR-028 D2 first. A positional feature (`init`, `medi`, `fina`, `isol`) applies only to a glyph of its form.

module;

export module mdux.tools.gsub;

import std;
import mdux.tools.joining;
import mdux.tools.otlayout;

export namespace mdux::tools::gsub {

/// The features Tier 1 applies. `liga`, `dlig` and `hlig` stay off in every tier (ADR-028 D2).
inline constexpr std::array<std::string_view, 2> tier1Features{"ccmp", "locl"};

/// The features of Arabic (ADR-088), in the stages they apply in: `ccmp` and `locl`; the positional forms; `rlig`, `calt`,
/// `rclt` and, because the font this repository registers files its lam-alef ligatures there, `liga`.
inline constexpr std::array<std::string_view, 10> arabicFeatures{"ccmp", "locl", "isol", "fina", "medi", "init", "rlig", "calt", "rclt", "liga"};

/// The features of Devanagari (ADR-090), in the order the stages apply them: `ccmp` and `locl`; then `nukt`, `akhn`, `rphf`,
/// `blwf`, `half`, `pstf`, `vatu`, `cjct` before the reordering; then `pres`, `abvs`, `blws`, `psts`, `haln`.
inline constexpr std::array<std::string_view, 15> devanagariFeatures{"ccmp", "locl", "nukt", "akhn", "rphf", "blwf", "half", "pstf",
                                                                      "vatu", "cjct", "pres", "abvs", "blws", "psts", "haln"};

/// The features Thai applies (ADR-090): the Tier 1 pair. Its marks are placed by `GPOS`, not substituted.
inline constexpr std::array<std::string_view, 2> thaiFeatures{"ccmp", "locl"};

/// Features a shaper of the Tier 4 scripts enables by default and this baker does not apply. A lookup one of them names is
/// refused when a string reaches it, never skipped (ADR-090 decision 4); a feature that is on by no default (`dnom`, `numr`,
/// `aalt`, `salt` and the like) is not in this list because no shaper applies it unasked.
inline constexpr std::array<std::string_view, 9> unappliedDefaultFeatures{"pref", "rkrf", "abvf", "init", "rlig", "calt", "clig", "rclt", "liga"};

/// The scripts the baker substitutes, as `GSUB` tags them. The first three are Tier 1; `Arabic` and `Hebrew` are read
/// only when the table is parsed for Tier 2, `Devanagari` (the `dev2` script) and `Thai` only for Tier 4.
enum class Script : std::uint8_t { Latin, Greek, Cyrillic, Arabic, Hebrew, Devanagari, Thai };

/// One glyph of a sequence being substituted.
struct Glyph {
    std::uint16_t id{0};
    std::size_t   source{0};          ///< the position of the code point it came from
    bool          substituted{false};  ///< whether any lookup replaced or produced it
    std::uint32_t order{0};            ///< a contextual lookup's own mark, to follow its input; zero until one needs it
    bool          interleaved{false};  ///< a ligature that skipped a glyph (a mark) between its components, which stays behind it
    joining::Form form{joining::Form::None};  ///< the positional form of the letter it came from; what a produced glyph inherits
    std::uint8_t  role{0};                    ///< a caller's flag bits on the glyph (the Indic shaper's reph and pre-base sign); every substitution path passes them on, a ligature taking those of every glyph it consumes
};

/// Why a sequence could not be substituted.
struct Refusal {
    std::string what;
};

/**
 * @brief The `GSUB` data of a font, read once.
 *
 * Owns its numbers, so it outlives the font bytes. A font with no `GSUB` parses to one that substitutes nothing.
 */
class Substitution {
public:
    /// Reads `font` (a whole sfnt file). On a malformed table returns nullopt and says why in `error`. `tier2` reads the
    /// `arab` and `hebr` scripts as well; without it `apply()` for either is refused, never taken to mean "no lookups".
    /// `tier4` reads the `dev2` and `thai` scripts as well, with every default-on feature outside their lists as an unapplied one.
    [[nodiscard]] static std::optional<Substitution> parse(std::span<const std::byte> font, std::string& error, bool tier2 = false, bool tier4 = false);

    /**
     * @brief Applies the lookups of `tier1Features` (`arabicFeatures` for Arabic) for `script` and `language` to `glyphs`.
     *
     * Arabic is applied in three stages, each over the whole sequence in lookup order: `ccmp` and `locl`; the
     * positional features, each only at a glyph of its form (`Glyph::form`); then the rest.
     *
     * @param language an OpenType language system tag of four characters, or empty for the script's default one. A tag
     *                 the font does not declare selects the default, as OpenType does.
     * @return nullopt on success; otherwise why, and `glyphs` is then unspecified.
     */
    [[nodiscard]] std::optional<Refusal> apply(Script script, std::string_view language, std::vector<Glyph>& glyphs) const;

    /// Whether a lookup may start at glyph `index` of the sequence: the Indic shaper's way to give a feature the glyphs it is for.
    using Permit = std::function<bool(const std::vector<Glyph>&, std::size_t)>;

    /**
     * @brief Applies the lookups of one listed `feature` of a Tier 4 script, each over the whole sequence in lookup order.
     *
     * A lookup may start only at a glyph `permit` accepts; what it matches around that glyph is the whole sequence.
     * A script the font does not declare is refused, never read as "nothing to do". Nothing is applied for a feature the
     * language system does not name.
     */
    [[nodiscard]] std::optional<Refusal> applyFeature(Script script, std::string_view language, std::string_view feature, std::vector<Glyph>& glyphs,
                                                      const Permit& permit) const;

    /// Refuses when a lookup of a feature a shaper enables by default and this baker does not apply (`unappliedDefaultFeatures`),
    /// or of a required feature outside the list, would apply anywhere in `glyphs`. Works on a copy.
    [[nodiscard]] std::optional<Refusal> refuseUnapplied(Script script, std::string_view language, const std::vector<Glyph>& glyphs) const;

    /// Whether any lookup of `feature` would substitute `glyphs` taken alone, as a font's own rules see them with no
    /// context beyond them: the test an Indic shaper makes to decide that a consonant is below or after the base.
    [[nodiscard]] bool wouldSubstitute(Script script, std::string_view language, std::string_view feature, std::span<const std::uint16_t> glyphs) const;

    /// The `GDEF` the lookups filter by.
    [[nodiscard]] const otlayout::Gdef& definitions() const noexcept {
        return gdef_;
    }

private:
    /// A set of glyphs, or its complement for the class 0 of a class definition.
    struct Matcher {
        std::set<std::uint16_t> glyphs;
        bool                    complement{false};

        [[nodiscard]] bool matches(std::uint16_t glyph) const {
            return glyphs.contains(glyph) != complement;
        }
    };
    /// One rule of a contextual or chaining contextual subtable, whatever its format.
    struct Rule {
        std::vector<Matcher>                                backtrack;  ///< nearest first
        std::vector<Matcher>                                input;      ///< the glyph at the position first
        std::vector<Matcher>                                lookahead;
        std::vector<std::pair<std::uint16_t, std::uint16_t>> records;   ///< (input position, lookup index)
    };
    struct Ligature {
        std::uint16_t              glyph{0};
        std::vector<std::uint16_t> components;  ///< after the first
    };
    struct Subtable {
        std::map<std::uint16_t, std::vector<std::uint16_t>> replacements;  ///< single (one glyph) and multiple
        std::map<std::uint16_t, std::vector<Ligature>>      ligatures;
        std::vector<Rule>                                   rules;
    };
    struct Lookup {
        std::uint16_t           type{0};
        std::uint16_t           flags{0};
        std::uint16_t           markSet{0};
        std::vector<Subtable>   subtables;
        std::set<std::uint16_t> refused;  ///< the glyphs of an alternate lookup (type 3), which is not applied
    };
    struct Selection {
        std::map<std::string, std::set<std::uint16_t>, std::less<>> byFeature;  ///< listed feature -> its lookups
        std::set<std::uint16_t> lookups;
        std::set<std::uint16_t> unlisted;  ///< lookups of a required feature that is not in `tier1Features`
    };

    [[nodiscard]] std::optional<Refusal> applyAt(std::uint16_t index, std::vector<Glyph>& glyphs, std::size_t at, std::size_t& next,
                                                 bool& applied, std::size_t depth, std::size_t& budget) const;

    std::vector<Lookup>                                                lookups_;
    std::array<std::map<std::string, Selection, std::less<>>, 7>       selections_;  ///< [script][language]; "" the default
    otlayout::Gdef                                                     gdef_;
    bool                                                               tier2_{false};
    bool                                                               tier4_{false};
};

}  // namespace mdux::tools::gsub
