// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// MduX — mdux.tools.gsub
// Role: Host-only reader and applier of the closed `GSUB` feature lists of Tier 1 and Tier 2 (Arabic, Hebrew) of a TrueType font.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-028 Script support, shaping in the baker (D2: a closed feature list per tier)
// Compliance: ADR-065 Glyph substitution and glyph-keyed font packages
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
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

/// The scripts the baker substitutes, as `GSUB` tags them. The first three are Tier 1; `Arabic` and `Hebrew` are read
/// only when the table is parsed for Tier 2.
enum class Script : std::uint8_t { Latin, Greek, Cyrillic, Arabic, Hebrew };

/// One glyph of a sequence being substituted.
struct Glyph {
    std::uint16_t id{0};
    std::size_t   source{0};          ///< the position of the code point it came from
    bool          substituted{false};  ///< whether any lookup replaced or produced it
    std::uint32_t order{0};            ///< a contextual lookup's own mark, to follow its input; zero until one needs it
    bool          interleaved{false};  ///< a ligature that skipped a glyph (a mark) between its components, which stays behind it
    joining::Form form{joining::Form::None};  ///< the positional form of the letter it came from; what a produced glyph inherits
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
    [[nodiscard]] static std::optional<Substitution> parse(std::span<const std::byte> font, std::string& error, bool tier2 = false);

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
    std::array<std::map<std::string, Selection, std::less<>>, 5>       selections_;  ///< [script][language]; "" the default
    otlayout::Gdef                                                     gdef_;
    bool                                                               tier2_{false};
};

}  // namespace mdux::tools::gsub
