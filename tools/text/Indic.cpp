// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — mdux.tools.indic
// Role: Implementation of Devanagari clustering, reordering and the D2 feature sequence, and of Thai mark stacking, over the generated Unicode 16.0.0 Indic tables.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-028 Script support, shaping in the baker (D2 Tier 4)
// Compliance: ADR-090 Devanagari shaping, Thai mark stacking and baked Thai break opportunities
// LLM: Do not edit between the GENERATED markers: run generate_indic.py. The order of the stages in shapeSyllable() is the specification:
//      the base is found before any feature, the pre-base sign and the reph move after `cjct` and before `pres`, and a glyph is
//      moved by the code point it came from (`gsub::Glyph::source`), never by its identity. Every refusal names a stable code.

module;

module mdux.tools.indic;

import std;
import mdux.tools.gpos;
import mdux.tools.gsub;
import mdux.tools.normalize;

namespace mdux::tools::indic {

namespace {

struct Row {
    char32_t   last;  ///< the last code point of the run; a run starts after the previous one's last
    Syllabic   syllabic;
    Positional positional;
};

// BEGIN GENERATED
constexpr std::string_view syllabicDigest = "615f1b92ba7ec76e18c5b5c05d2e1836e4b98bc791eb9e27946c7621fc047ae7";
constexpr std::string_view positionalDigest = "cbb9e2193e26c9b3d595a8f0ff4fd2ad956482309143ceb4ce5469c19f14feba";
constexpr std::array<Row, 52> rows{{
    {0x0902, Syllabic::Bindu, Positional::Top},
    {0x0903, Syllabic::Visarga, Positional::Right},
    {0x0914, Syllabic::VowelIndependent, Positional::NA},
    {0x0939, Syllabic::Consonant, Positional::NA},
    {0x093A, Syllabic::VowelDependent, Positional::Top},
    {0x093B, Syllabic::VowelDependent, Positional::Right},
    {0x093C, Syllabic::Nukta, Positional::Bottom},
    {0x093D, Syllabic::Avagraha, Positional::NA},
    {0x093E, Syllabic::VowelDependent, Positional::Right},
    {0x093F, Syllabic::VowelDependent, Positional::Left},
    {0x0940, Syllabic::VowelDependent, Positional::Right},
    {0x0944, Syllabic::VowelDependent, Positional::Bottom},
    {0x0948, Syllabic::VowelDependent, Positional::Top},
    {0x094C, Syllabic::VowelDependent, Positional::Right},
    {0x094D, Syllabic::Virama, Positional::Bottom},
    {0x094E, Syllabic::VowelDependent, Positional::Left},
    {0x094F, Syllabic::VowelDependent, Positional::Right},
    {0x0950, Syllabic::Other, Positional::NA},
    {0x0951, Syllabic::CantillationMark, Positional::Top},
    {0x0952, Syllabic::CantillationMark, Positional::Bottom},
    {0x0954, Syllabic::Other, Positional::NA},
    {0x0955, Syllabic::VowelDependent, Positional::Top},
    {0x0957, Syllabic::VowelDependent, Positional::Bottom},
    {0x095F, Syllabic::Consonant, Positional::NA},
    {0x0961, Syllabic::VowelIndependent, Positional::NA},
    {0x0963, Syllabic::VowelDependent, Positional::Bottom},
    {0x0965, Syllabic::Other, Positional::NA},
    {0x096F, Syllabic::Number, Positional::NA},
    {0x0971, Syllabic::Other, Positional::NA},
    {0x0977, Syllabic::VowelIndependent, Positional::NA},
    {0x097F, Syllabic::Consonant, Positional::NA},
    {0x0E00, Syllabic::Other, Positional::NA},
    {0x0E2E, Syllabic::Consonant, Positional::NA},
    {0x0E2F, Syllabic::Other, Positional::NA},
    {0x0E30, Syllabic::VowelDependent, Positional::Right},
    {0x0E31, Syllabic::VowelDependent, Positional::Top},
    {0x0E33, Syllabic::VowelDependent, Positional::Right},
    {0x0E37, Syllabic::VowelDependent, Positional::Top},
    {0x0E39, Syllabic::VowelDependent, Positional::Bottom},
    {0x0E3A, Syllabic::PureKiller, Positional::Bottom},
    {0x0E3F, Syllabic::Other, Positional::NA},
    {0x0E44, Syllabic::VowelDependent, Positional::VisualOrderLeft},
    {0x0E45, Syllabic::VowelDependent, Positional::Right},
    {0x0E46, Syllabic::Other, Positional::NA},
    {0x0E47, Syllabic::VowelDependent, Positional::Top},
    {0x0E4B, Syllabic::ToneMark, Positional::Top},
    {0x0E4C, Syllabic::ConsonantKiller, Positional::Top},
    {0x0E4D, Syllabic::Bindu, Positional::Top},
    {0x0E4E, Syllabic::PureKiller, Positional::Top},
    {0x0E4F, Syllabic::Other, Positional::NA},
    {0x0E59, Syllabic::Number, Positional::NA},
    {0x0E7F, Syllabic::Other, Positional::NA},
}};
// END GENERATED

[[nodiscard]] bool inTable(char32_t point) noexcept {
    return isDevanagari(point) || isThai(point);
}

[[nodiscard]] const Row* rowOf(char32_t point) noexcept {
    if (!inTable(point)) {
        return nullptr;
    }
    const auto found = std::ranges::lower_bound(rows, point, {}, &Row::last);
    return found == rows.end() ? nullptr : &*found;
}

}  // namespace

Syllabic syllabicOf(char32_t point) noexcept {
    const Row* row = rowOf(point);
    return row == nullptr ? Syllabic::Other : row->syllabic;
}

Positional positionalOf(char32_t point) noexcept {
    const Row* row = rowOf(point);
    return row == nullptr ? Positional::NA : row->positional;
}

std::array<std::string_view, 2> dataDigests() noexcept {
    return {syllabicDigest, positionalDigest};
}

std::string_view codeOf(Reason reason) noexcept {
    switch (reason) {
        case Reason::TooLong:
        case Reason::Syllable:
        case Reason::Joiner: return "TXT062";
        case Reason::NotDrawable: return "TXT024";
        case Reason::Feature:
        case Reason::Font: return "TXT064";
        case Reason::MarkUnanchored: return "TXT031";
        case Reason::Stacking: return "TXT065";
    }
    return "TXT062";
}

namespace {

constexpr char32_t halant      = 0x094D;
constexpr char32_t nukta       = 0x093C;
constexpr char32_t ra          = 0x0930;
constexpr char32_t placeholder = 0x25CC;

constexpr std::uint8_t rephRole = 1;
constexpr std::uint8_t signRole = 2;  ///< the vowel sign written after its consonant and drawn before it

[[nodiscard]] bool hasRole(const gsub::Glyph& glyph, std::uint8_t role) noexcept {
    return (glyph.role & role) != 0;
}

std::nullopt_t refuse(Refusal& out, Reason reason, std::size_t at, std::string message) {
    out = Refusal{reason, at, std::move(message)};
    return std::nullopt;
}

bool no(Refusal& out, Reason reason, std::size_t at, std::string message) {
    refuse(out, reason, at, std::move(message));
    return false;
}

[[nodiscard]] std::string hex(char32_t point) {
    return std::format("U+{:04X}", static_cast<std::uint32_t>(point));
}

[[nodiscard]] bool isJoiner(char32_t point) noexcept {
    return point == 0x200C || point == 0x200D;
}

[[nodiscard]] bool isConsonantPoint(char32_t point) noexcept {
    return isDevanagari(point) && syllabicOf(point) == Syllabic::Consonant;
}

/// Characters of the block that take no mark and no halant: digits, the avagraha, the danda signs, the abbreviation sign, Om and the
/// modifying letter.
[[nodiscard]] bool isSimpleDevanagari(char32_t point) noexcept {
    switch (syllabicOf(point)) {
        case Syllabic::Number:
        case Syllabic::Avagraha:
        case Syllabic::ModifyingLetter: return true;
        default: return point == 0x0950 || point == 0x0964 || point == 0x0965 || point == 0x0970;
    }
}

[[nodiscard]] bool isAscii(char32_t point) noexcept {
    return point >= 0x20 && point <= 0x7E;
}

/// The signs a Devanagari syllable may carry after its base: up to two vowel signs, at most one of them left of the base, then
/// up to two modifiers. False, with `refusal` set, for any other.
[[nodiscard]] bool tailOf(std::u32string_view text, std::size_t& at, bool matras, Refusal& refusal) {
    std::size_t signs = 0;
    std::size_t left  = 0;
    while (matras && at < text.size() && isDevanagari(text[at]) && syllabicOf(text[at]) == Syllabic::VowelDependent) {
        const Positional position = positionalOf(text[at]);
        if (position != Positional::Left && position != Positional::Right && position != Positional::Top && position != Positional::Bottom) {
            refuse(refusal, Reason::Syllable, at, std::format("{} is a vowel sign whose position this shaper does not place", hex(text[at])));
            return false;
        }
        left += position == Positional::Left ? 1 : 0;
        if (++signs > 2 || left > 1) {
            refuse(refusal, Reason::Syllable, at, "a syllable with more than two vowel signs, or two that stand left of the base");
            return false;
        }
        ++at;
    }
    std::size_t modifiers = 0;
    while (at < text.size() && isDevanagari(text[at]) && (syllabicOf(text[at]) == Syllabic::Bindu || syllabicOf(text[at]) == Syllabic::Visarga)) {
        if (++modifiers > 2) {
            refuse(refusal, Reason::Syllable, at, "a syllable with more than two modifier signs");
            return false;
        }
        ++at;
    }
    return true;
}

}  // namespace

std::optional<std::vector<Syllable>> syllablesOf(std::u32string_view text, Refusal& refusal) {
    if (text.size() > maxTextLength) {
        return refuse(refusal, Reason::TooLong, 0, std::format("the text has {} characters, more than the {} this shaper answers for", text.size(), maxTextLength));
    }
    std::vector<Syllable> result;
    const std::size_t     size = text.size();
    std::size_t           i    = 0;
    while (i < size) {
        const char32_t    head  = text[i];
        const std::size_t begin = i;
        if (isJoiner(head)) {
            return refuse(refusal, Reason::Joiner, i, std::format("{} (a joiner) is outside the Devanagari repertoire: its effect on a conjunct is undecided", hex(head)));
        }
        if (!isDevanagari(head) && head != placeholder) {
            if (!isAscii(head)) {
                return refuse(refusal, Reason::Syllable, i, std::format("{} is neither Devanagari nor in the ASCII printable range this shaper passes through", hex(head)));
            }
            result.push_back({begin, begin + 1, Kind::Simple, false});
            ++i;
            continue;
        }
        if (head != placeholder && isSimpleDevanagari(head)) {
            result.push_back({begin, begin + 1, Kind::Simple, false});
            ++i;
            continue;
        }
        if (head == placeholder) {
            ++i;
            if (!tailOf(text, i, true, refusal)) {
                return std::nullopt;
            }
            result.push_back({begin, i, Kind::Placeholder, false});
            continue;
        }
        if (syllabicOf(head) == Syllabic::VowelIndependent) {
            ++i;
            if (!tailOf(text, i, false, refusal)) {
                return std::nullopt;
            }
            result.push_back({begin, i, Kind::Vowel, false});
            continue;
        }
        if (!isConsonantPoint(head)) {
            return refuse(refusal, Reason::Syllable, i,
                          std::format("{} cannot begin a syllable: it is a sign with no base, or a character this shaper does not list", hex(head)));
        }
        bool reph = false;
        if (head == ra && i + 2 < size && text[i + 1] == halant && isConsonantPoint(text[i + 2])) {
            reph = true;
            i += 2;
        }
        bool finalHalant = false;
        while (true) {
            ++i;  // past the consonant at i
            if (i < size && text[i] == nukta) {
                ++i;
            }
            if (i < size && text[i] == halant) {
                ++i;
                if (i < size && isConsonantPoint(text[i])) {
                    continue;
                }
                if (i < size && isJoiner(text[i])) {
                    return refuse(refusal, Reason::Joiner, i, std::format("{} after a halant is outside the Devanagari repertoire: its effect on a conjunct is undecided", hex(text[i])));
                }
                finalHalant = true;
            }
            break;
        }
        if (finalHalant) {
            if (i < size && isDevanagari(text[i]) && (syllabicOf(text[i]) == Syllabic::VowelDependent || syllabicOf(text[i]) == Syllabic::Bindu ||
                                                      syllabicOf(text[i]) == Syllabic::Visarga || syllabicOf(text[i]) == Syllabic::Nukta)) {
                return refuse(refusal, Reason::Syllable, i, std::format("{} follows a halant that ends the syllable, so it has nothing to attach to", hex(text[i])));
            }
        } else if (!tailOf(text, i, true, refusal)) {
            return std::nullopt;
        }
        result.push_back({begin, i, Kind::Consonant, reph});
    }
    return result;
}

namespace {

using Glyphs = std::vector<gsub::Glyph>;

/// Whether a Devanagari character is a mark that stands on its base, from the pinned categories.
[[nodiscard]] bool devanagariMark(char32_t point) noexcept {
    if (!isDevanagari(point)) {
        return false;
    }
    switch (syllabicOf(point)) {
        case Syllabic::Nukta:
        case Syllabic::Virama:
        case Syllabic::Bindu:
        case Syllabic::CantillationMark: return true;
        case Syllabic::VowelDependent: {
            const Positional position = positionalOf(point);
            return position == Positional::Top || position == Positional::Bottom || position == Positional::TopAndBottom;
        }
        default: return false;
    }
}

[[nodiscard]] bool markGlyph(const gsub::Substitution& substitution, std::uint16_t id) {
    return substitution.definitions().classOf(id) == 3;
}

/// A syllable's (or a Thai text's) glyphs placed: marks anchored by `mark`, `mkmk`, `abvm` and `blwm`, and `dist` spacing. `side` says for a
/// character whether it stands above (1) or below (2) its base, or 0 when that does not matter; two marks of one non-zero side need `mkmk`.
/// `first` is the index the first glyph will have in the final vector, which `attachedTo` is relative to.
/// `isMark` says from the Unicode data, whatever the font's GDEF says, whether a character of the text is a mark: a glyph drawn for such a
/// character that GDEF does not class as a mark is refused, never taken for a new base. A glyph a lookup substituted is the font's own
/// answer (a halant fused into a below-base form is a base-like glyph) and is not judged.
[[nodiscard]] bool place(const Font& font, gpos::Script script, const Glyphs& glyphs, std::u32string_view text, int (*side)(char32_t), bool (*isMark)(char32_t),
                         std::size_t first, std::vector<PlacedGlyph>& out, Refusal& refusal) {
    std::vector<PlacedGlyph> placed;
    placed.reserve(glyphs.size());
    std::optional<std::size_t> base;
    std::array<std::optional<std::size_t>, 3> sideLast;  // the last mark above (1) and below (2) the current base
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        PlacedGlyph glyph{.id = glyphs[i].id, .source = glyphs[i].source};
        if (const auto spacing = font.positioning->spacing(script, glyph.id); spacing.has_value()) {
            glyph.xPlacement = spacing->xPlacement;
            glyph.xAdvance   = spacing->xAdvance;
        }
        if (!markGlyph(*font.substitution, glyph.id)) {
            const std::size_t at = std::min(glyph.source, text.size() - 1);
            if (isMark != nullptr && !glyphs[i].substituted && isMark(text[at])) {
                refuse(refusal, Reason::MarkUnanchored, glyph.source,
                       std::format("{} is a mark and the font's GDEF does not class glyph {} as one, so it would be taken for a base", hex(text[at]), glyph.id));
                return false;
            }
            base = i;
            sideLast[1].reset();
            sideLast[2].reset();
            placed.push_back(glyph);
            continue;
        }
        glyph.mark = true;
        const std::size_t cp = std::min(glyph.source, text.size() - 1);
        if (hasRole(glyphs[i], signRole)) {
            // Documented limitation (ADR-090): a pre-base sign is drawn before its base, and a font that classes its glyph as a mark would
            // need it anchored on the base that follows. That anchor relation is not designed, so it is refused rather than guessed, whether or
            // not a glyph (a half form) stands before it: that one is not the base the sign belongs to.
            refuse(refusal, Reason::MarkUnanchored, glyph.source,
                   std::format("the pre-base vowel sign {} is classed as a mark by the font's GDEF, and a mark drawn before its base would need an anchor on the base that "
                               "follows it, which this shaper does not place",
                               hex(text[cp])));
            return false;
        }
        if (!base.has_value()) {
            refuse(refusal, Reason::MarkUnanchored, glyph.source, std::format("the mark glyph {} ({}) has no glyph before it to stand on", glyph.id, hex(text[cp])));
            return false;
        }
        std::optional<gpos::Offset> offset;
        // The mark this one stacks on: the last mark of its own side of the base, whatever stands between them, or else the one before it.
        const auto         own      = static_cast<std::size_t>(side != nullptr ? side(text[cp]) : 0);
        std::optional<std::size_t> under;
        if (own != 0 && sideLast[own].has_value()) {
            under = sideLast[own];
        } else if (i > 0 && placed[i - 1].mark) {
            under = i - 1;
        }
        if (under.has_value()) {
            const PlacedGlyph& previous = placed[*under];
            const std::size_t  pcp      = std::min(previous.source, text.size() - 1);
            const auto         stacked  = font.positioning->offset(script, gpos::Target::Mark, previous.id, glyph.id);
            if (stacked.has_value()) {
                offset = gpos::Offset{stacked->x + previous.x, stacked->y + previous.y};
            } else if (own != 0 && static_cast<std::size_t>(side(text[pcp])) == own) {
                refuse(refusal, Reason::MarkUnanchored, glyph.source,
                       std::format("{} and {} stand on the same side of their base and the font has no mkmk anchor between them", hex(text[pcp]), hex(text[cp])));
                return false;
            }
        }
        if (own != 0) {
            sideLast[own] = i;
        }
        if (!offset.has_value()) {
            offset = font.positioning->offset(script, gpos::Target::Base, glyphs[*base].id, glyph.id);
            if (!offset.has_value()) {
                refuse(refusal, Reason::MarkUnanchored, glyph.source, std::format("the font anchors {} on no glyph before it (mark, abvm, blwm)", hex(text[cp])));
                return false;
            }
        }
        glyph.attachedTo = first + *base;
        glyph.x          = offset->x;
        glyph.y          = offset->y;
        placed.push_back(glyph);
    }
    out.insert(out.end(), placed.begin(), placed.end());
    return true;
}

[[nodiscard]] bool mapGlyphs(const Font& font, std::u32string_view text, std::size_t begin, std::size_t end, Glyphs& glyphs, Refusal& refusal) {
    for (std::size_t at = begin; at < end; ++at) {
        const auto id = font.glyphOf(text[at]);
        if (!id.has_value()) {
            refuse(refusal, Reason::NotDrawable, at, std::format("the font draws {} by no glyph", hex(text[at])));
            return false;
        }
        glyphs.push_back({.id = *id, .source = at - begin});
    }
    return true;
}

/// One consonant, placeholder or vowel syllable through the D2 sequence. `glyphs` ends as the syllable's glyphs in drawing order, each
/// `source` relative to the syllable.
[[nodiscard]] bool shapeSyllable(const Syllable& syllable, std::u32string_view text, const Font& font, Glyphs& glyphs, Refusal& refusal) {
    const gsub::Substitution& substitution = *font.substitution;
    constexpr auto            script       = gsub::Script::Devanagari;
    const std::u32string_view cps          = text.substr(syllable.begin, syllable.end - syllable.begin);
    if (!mapGlyphs(font, text, syllable.begin, syllable.end, glyphs, refusal)) {
        return false;
    }
    const auto run = [&](std::string_view feature, const gsub::Substitution::Permit& permit) {
        if (const auto why = substitution.applyFeature(script, font.language, feature, glyphs, permit); why.has_value()) {
            refuse(refusal, Reason::Feature, syllable.begin, std::format("feature {}: {}", feature, why->what));
            return false;
        }
        if (std::ranges::count_if(glyphs, [](const gsub::Glyph& glyph) { return hasRole(glyph, rephRole); }) > 1) {
            refuse(refusal, Reason::Feature, syllable.begin, std::format("feature {} made two reph glyphs", feature));
            return false;
        }
        return true;
    };
    const auto unapplied = [&] {
        if (const auto why = substitution.refuseUnapplied(script, font.language, glyphs); why.has_value()) {
            refuse(refusal, Reason::Feature, syllable.begin, std::format("an unapplied feature is reached: {}", why->what));
            return false;
        }
        return true;
    };
    const auto everywhere = [](const Glyphs&, std::size_t) { return true; };
    if (!run("ccmp", everywhere) || !run("locl", everywhere) || !unapplied()) {
        return false;
    }

    if (!run("nukt", everywhere) || !run("akhn", everywhere)) {
        return false;
    }
    bool reph = false;
    if (syllable.rephCandidate) {
        std::vector<std::uint16_t> before;
        for (const gsub::Glyph& glyph : glyphs) {
            before.push_back(glyph.id);
        }
        if (!run("rphf", [](const Glyphs& all, std::size_t at) { return all[at].source <= 1; })) {
            return false;
        }
        std::vector<std::uint16_t> after;
        for (const gsub::Glyph& glyph : glyphs) {
            after.push_back(glyph.id);
        }
        if (before != after) {
            if (glyphs.size() + 1 != before.size() || !glyphs.front().substituted || glyphs.front().source != 0) {
                return no(refusal, Reason::Feature, syllable.begin,
                              "rphf changed the syllable other than by joining its Ra and halant into one glyph, which is the only reph formation this shaper recognises");
            }
            glyphs.front().role = static_cast<std::uint8_t>(glyphs.front().role | rephRole);
            reph                = true;
        }
    }
    // The base consonant: the last one, unless the font forms a below-base, post-base or vattu form of it after a halant.
    std::vector<std::size_t> consonants;
    for (std::size_t k = 0; k < cps.size(); ++k) {
        if (isConsonantPoint(cps[k]) || (syllable.kind == Kind::Placeholder && k == 0)) {
            consonants.push_back(k);
        }
    }
    std::optional<std::size_t> base;
    if (!consonants.empty()) {
        // Ra is left out of the choice only where rphf actually formed a reph from it.
        const std::size_t firstEligible = reph ? 1 : 0;
        std::size_t       b             = consonants.size() - 1;
        while (b > firstEligible && cps[consonants[b] - 1] == halant) {
            // The font's own rules decide it, written as halant and consonant or as the consonant before them too.
            const std::size_t                  k        = consonants[b];
            const std::size_t                  previous = cps[k - 2] == nukta && k >= 3 ? k - 3 : k - 2;
            const std::array<std::uint16_t, 2> pair{*font.glyphOf(halant), *font.glyphOf(cps[k])};
            const std::array<std::uint16_t, 3> triple{*font.glyphOf(cps[previous]), *font.glyphOf(halant), *font.glyphOf(cps[k])};
            bool                               below = false;
            for (const std::string_view feature : {"blwf", "pstf", "vatu"}) {
                below = below || substitution.wouldSubstitute(script, font.language, feature, pair) ||
                        substitution.wouldSubstitute(script, font.language, feature, triple);
            }
            if (!below) {
                break;
            }
            --b;
        }
        base = consonants[b];
    }

    if (base.has_value()) {
        const std::size_t at = *base;
        const auto        fromBase = [at](const Glyphs& all, std::size_t i) { return all[i].source >= at && !hasRole(all[i], rephRole); };
        const auto        beforeBase = [at](const Glyphs& all, std::size_t i) { return all[i].source < at && !hasRole(all[i], rephRole); };
        if (!run("blwf", fromBase) || !run("half", beforeBase) || !run("pstf", fromBase) || !run("vatu", fromBase)) {
            return false;
        }
    }
    if (!run("cjct", everywhere) || !unapplied()) {
        return false;
    }
    if (reph && std::ranges::count_if(glyphs, [](const gsub::Glyph& glyph) { return hasRole(glyph, rephRole); }) != 1) {
        return no(refusal, Reason::Feature, syllable.begin, "a lookup consumed the reph glyph into another, which this shaper cannot place");
    }

    // Reordering: the sign written after its consonant and drawn before it, and the reph drawn after the base.
    std::optional<std::size_t> leftSign;
    for (std::size_t k = 0; k < cps.size(); ++k) {
        if (isDevanagari(cps[k]) && syllabicOf(cps[k]) == Syllabic::VowelDependent && positionalOf(cps[k]) == Positional::Left) {
            leftSign = k;
        }
    }
    Glyphs rest;
    Glyphs sign;
    Glyphs rephGlyph;
    for (const gsub::Glyph& glyph : glyphs) {
        if (hasRole(glyph, rephRole)) {
            rephGlyph.push_back(glyph);
        } else if (leftSign.has_value() && glyph.source == *leftSign) {
            sign.push_back(glyph);
            sign.back().role = static_cast<std::uint8_t>(glyph.role | signRole);
        } else {
            rest.push_back(glyph);
        }
    }
    if (leftSign.has_value() && sign.empty()) {
        return no(refusal, Reason::Feature, syllable.begin + *leftSign, "a lookup consumed the vowel sign written after the consonant and drawn before it");
    }
    for (std::size_t i = 1; i < rest.size(); ++i) {
        if (rest[i].source < rest[i - 1].source) {
            return no(refusal, Reason::Feature, syllable.begin, "the lookups put the glyphs out of the order of their characters, which this shaper cannot reorder from");
        }
    }
    if (!sign.empty() || !rephGlyph.empty()) {
        if (!base.has_value()) {
            return no(refusal, Reason::Syllable, syllable.begin, "a vowel sign or reph with no base consonant");
        }
        const std::size_t afterBase = *base + (*base + 1 < cps.size() && cps[*base + 1] == nukta ? 1 : 0);
        std::optional<std::size_t> baseGlyph;  // the last glyph that draws the base or something before it
        std::optional<std::size_t> endOfBase;  // the last glyph that draws the base or its nukta or something before them
        for (std::size_t i = 0; i < rest.size(); ++i) {
            if (rest[i].source <= *base) {
                baseGlyph = i;
            }
            if (rest[i].source <= afterBase) {
                endOfBase = i;
            }
        }
        if (!baseGlyph.has_value() || !endOfBase.has_value()) {
            return no(refusal, Reason::Feature, syllable.begin, "no glyph draws the base consonant");
        }
        std::size_t start = *baseGlyph;
        while (start > 0 && rest[start - 1].source == rest[*baseGlyph].source) {
            --start;
        }
        Glyphs ordered(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(start));
        ordered.insert(ordered.end(), sign.begin(), sign.end());
        ordered.insert(ordered.end(), rest.begin() + static_cast<std::ptrdiff_t>(start), rest.begin() + static_cast<std::ptrdiff_t>(*endOfBase) + 1);
        ordered.insert(ordered.end(), rephGlyph.begin(), rephGlyph.end());
        ordered.insert(ordered.end(), rest.begin() + static_cast<std::ptrdiff_t>(*endOfBase) + 1, rest.end());
        glyphs = std::move(ordered);
    }
    for (const std::string_view feature : {"pres", "abvs", "blws", "psts", "haln"}) {
        if (!run(feature, everywhere)) {
            return false;
        }
    }
    // What was placed must still be there: a late lookup may fuse the reph or the sign into another glyph, which carries its flag, but
    // may not drop it or split it.
    if (reph && std::ranges::count_if(glyphs, [](const gsub::Glyph& glyph) { return hasRole(glyph, rephRole); }) != 1) {
        return no(refusal, Reason::Feature, syllable.begin, "a lookup after the reordering lost or split the reph glyph, which this shaper cannot place");
    }
    if (leftSign.has_value() && std::ranges::count_if(glyphs, [](const gsub::Glyph& glyph) { return hasRole(glyph, signRole); }) != 1) {
        return no(refusal, Reason::Feature, syllable.begin, "a lookup after the reordering dropped or split the vowel sign drawn before the consonant");
    }
    return unapplied();
}

}  // namespace

std::optional<Shaped> shapeDevanagari(std::u32string_view input, const Font& font, Refusal& refusal) {
    if (font.substitution == nullptr || font.positioning == nullptr || !font.glyphOf) {
        return refuse(refusal, Reason::Font, 0, "the font was not read for Devanagari");
    }
    if (input.size() > maxTextLength) {
        return refuse(refusal, Reason::TooLong, 0, std::format("the text has {} characters, more than the {} this shaper answers for", input.size(), maxTextLength));
    }
    Shaped result;
    result.text            = normalize::nfc(input);
    const auto syllables   = syllablesOf(result.text, refusal);
    if (!syllables.has_value()) {
        return std::nullopt;
    }
    for (const Syllable& syllable : *syllables) {
        Glyphs glyphs;
        if (syllable.kind == Kind::Simple) {
            if (!mapGlyphs(font, result.text, syllable.begin, syllable.end, glyphs, refusal)) {
                return std::nullopt;
            }
        } else if (!shapeSyllable(syllable, result.text, font, glyphs, refusal)) {
            return std::nullopt;
        }
        for (gsub::Glyph& glyph : glyphs) {
            glyph.source += syllable.begin;
        }
        if (!place(font, gpos::Script::Devanagari, glyphs, result.text, nullptr, devanagariMark, result.glyphs.size(), result.glyphs, refusal)) {
            return std::nullopt;
        }
    }
    return result;
}

namespace {

enum class ThaiClass : std::uint8_t { Consonant, LeadingVowel, AboveVowel, BelowVowel, Tone, SpacingVowel, Simple, Ascii, Refused };

[[nodiscard]] ThaiClass thaiClassOf(char32_t point) noexcept {
    if (isAscii(point)) {
        return ThaiClass::Ascii;
    }
    if (!isThai(point)) {
        return ThaiClass::Refused;
    }
    if (point >= 0x0E40 && point <= 0x0E44) {
        return ThaiClass::LeadingVowel;
    }
    switch (point) {
        case 0x0E31:
        case 0x0E34: case 0x0E35: case 0x0E36: case 0x0E37:
        case 0x0E47:
        case 0x0E4D: return ThaiClass::AboveVowel;
        case 0x0E38: case 0x0E39: case 0x0E3A: return ThaiClass::BelowVowel;
        case 0x0E48: case 0x0E49: case 0x0E4A: case 0x0E4B: case 0x0E4C: case 0x0E4E: return ThaiClass::Tone;
        case 0x0E30: case 0x0E32: case 0x0E33: case 0x0E45: return ThaiClass::SpacingVowel;
        case 0x0E2F: case 0x0E3F: case 0x0E46: case 0x0E4F: case 0x0E5A: case 0x0E5B: return ThaiClass::Simple;
        default: break;
    }
    if (syllabicOf(point) == Syllabic::Consonant) {
        return ThaiClass::Consonant;
    }
    if (syllabicOf(point) == Syllabic::Number) {
        return ThaiClass::Simple;
    }
    return ThaiClass::Refused;
}

[[nodiscard]] bool thaiMark(char32_t point) {
    const ThaiClass cls = thaiClassOf(point);
    return cls == ThaiClass::AboveVowel || cls == ThaiClass::BelowVowel || cls == ThaiClass::Tone;
}

[[nodiscard]] int thaiSide(char32_t point) {
    switch (thaiClassOf(point)) {
        case ThaiClass::AboveVowel:
        case ThaiClass::Tone: return 1;
        case ThaiClass::BelowVowel: return 2;
        default: return 0;
    }
}

}  // namespace

std::optional<Shaped> shapeThai(std::u32string_view input, const Font& font, Refusal& refusal) {
    if (font.substitution == nullptr || font.positioning == nullptr || !font.glyphOf) {
        return refuse(refusal, Reason::Font, 0, "the font was not read for Thai");
    }
    if (input.size() > maxTextLength) {
        return refuse(refusal, Reason::TooLong, 0, std::format("the text has {} characters, more than the {} this shaper answers for", input.size(), maxTextLength));
    }
    Shaped result;
    result.text                    = normalize::nfc(input);
    const std::u32string& text     = result.text;
    // Clusters: [leading vowel] consonant [above vowel] [below vowel] [tone] [spacing vowel], the marks in that order, and a spacing vowel
    // 0E33 only where no above vowel stands. Anything else is a stacking this shaper does not set.
    for (std::size_t i = 0; i < text.size();) {
        const ThaiClass cls = thaiClassOf(text[i]);
        if (isJoiner(text[i])) {
            return refuse(refusal, Reason::Joiner, i, std::format("{} (a joiner) is outside the Thai repertoire", hex(text[i])));
        }
        if (cls == ThaiClass::Refused) {
            return refuse(refusal, Reason::Syllable, i, std::format("{} is neither a Thai character this shaper sets nor in the ASCII printable range", hex(text[i])));
        }
        if (cls == ThaiClass::Ascii || cls == ThaiClass::Simple) {
            ++i;
            continue;
        }
        if (cls == ThaiClass::LeadingVowel) {
            ++i;
            if (i >= text.size() || thaiClassOf(text[i]) != ThaiClass::Consonant) {
                return refuse(refusal, Reason::Stacking, i - 1, std::format("{} is a vowel written before its consonant, and none follows", hex(text[i - 1])));
            }
        }
        if (thaiClassOf(text[i]) != ThaiClass::Consonant) {
            return refuse(refusal, Reason::Stacking, i, std::format("{} is a mark or vowel with no consonant to stand on", hex(text[i])));
        }
        ++i;
        bool above = false;
        bool below = false;
        bool tone  = false;
        while (i < text.size()) {
            const ThaiClass next = thaiClassOf(text[i]);
            if (next == ThaiClass::AboveVowel && !above && !below && !tone) {
                above = true;
            } else if (next == ThaiClass::BelowVowel && !below && !tone) {
                below = true;
            } else if (next == ThaiClass::Tone && !tone) {
                tone = true;
            } else if (next == ThaiClass::SpacingVowel) {
                if (text[i] == 0x0E33 && above) {
                    return refuse(refusal, Reason::Stacking, i, "U+0E33 after a vowel written above the consonant");
                }
                if (text[i] == 0x0E33 && below) {
                    return refuse(refusal, Reason::Stacking, i, "U+0E33 after a vowel written below the consonant");
                }
                ++i;
                break;
            } else if (next == ThaiClass::AboveVowel || next == ThaiClass::BelowVowel || next == ThaiClass::Tone) {
                return refuse(refusal, Reason::Stacking, i,
                              std::format("{} repeats a kind of mark on one consonant, or follows a later one: the order is above vowel, below vowel, tone mark", hex(text[i])));
            } else {
                break;
            }
            ++i;
        }
    }
    Glyphs glyphs;
    if (!mapGlyphs(font, text, 0, text.size(), glyphs, refusal)) {
        return std::nullopt;
    }
    const gsub::Substitution& substitution = *font.substitution;
    const auto                everywhere   = [](const Glyphs&, std::size_t) { return true; };
    for (const std::string_view feature : gsub::thaiFeatures) {
        if (const auto why = substitution.applyFeature(gsub::Script::Thai, font.language, feature, glyphs, everywhere); why.has_value()) {
            return refuse(refusal, Reason::Feature, 0, std::format("feature {}: {}", feature, why->what));
        }
    }
    if (const auto why = substitution.refuseUnapplied(gsub::Script::Thai, font.language, glyphs); why.has_value()) {
        return refuse(refusal, Reason::Feature, 0, std::format("an unapplied feature is reached: {}", why->what));
    }
    if (!place(font, gpos::Script::Thai, glyphs, text, thaiSide, thaiMark, 0, result.glyphs, refusal)) {
        return std::nullopt;
    }
    return result;
}

}  // namespace mdux::tools::indic
