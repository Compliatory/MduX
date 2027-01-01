// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-22
//
// MduX — mdux.medui.screen
// Role: Implementation of the governed screen runtime.
// Zone: governed | Alloc: none | Throws: never
// LLM: Read Screen.cppm and tests/medui/ScreenRuntimeTests.cpp. Every refusal is a Result; recorded geometry must stay
//      inside the node's bounds, which is checked against verticesBefore; the one exception is an open Dropdown's
//      list, drawn after every node inside its compiled popup (ADR-043).

module;

module mdux.medui.screen;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.image.schema;
import mdux.medui.compose;
import mdux.medui.field;
import mdux.medui.reading;
import mdux.medui.cost;
import mdux.medui.schema;
import mdux.medui.sweep;
import mdux.medui.trace;
import mdux.text.draw;
import mdux.text.schema;
import mdux.theme.schema;

namespace mdux::medui {

namespace {

/// The fill a `TextInput` is drawn on (#432, ADR-032), and the one it falls back to when the node's own
/// ink cannot be read on `Neutral`: a `TextInput` may name `Neutral` (or a colour near it) as its
/// `color:`, and a value drawn in the colour of the field under it would be invisible. `Background` is the
/// last candidate: the `dark` and `high-contrast` themes have a light `Neutral` and a light `Title`, so
/// it is the only fill their light ink reads on.
inline constexpr std::string_view inputFillToken         = "Theme.Colors.Neutral";
inline constexpr std::string_view inputFillFallbackToken = "Theme.Colors.Title";
inline constexpr std::string_view inputFillGroundToken   = "Theme.Colors.Background";

/// The contrast ratio an input's value must reach against its field: the 4.5:1 `mdux-verify-ui
/// --min-contrast` is run at on the committed screens (ADR-032, a provisional figure not reviewed by
/// anyone with domain competence), computed by `inkContrast()`, which is the verifier's arithmetic.
inline constexpr double inputInkContrast = 4.5;

}  // namespace

mdux::core::Result<std::string_view, ScreenError> inputFillTokenFor(const ThemeBinding& theme, std::string_view inkToken) noexcept {
    const auto ink = theme.resolve(inkToken);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const auto       inkColour = quantise(*ink);
    std::string_view best      = inputFillToken;
    double           bestRatio = -1.0;
    for (const std::string_view candidate : {inputFillToken, inputFillFallbackToken, inputFillGroundToken}) {
        const auto fill = theme.resolve(candidate);
        if (!fill.has_value()) {
            return mdux::core::err(fill.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        const double ratio = mdux::medui::inkContrast(quantise(*fill), inkColour);
        if (candidate == inputFillToken && ratio >= inputInkContrast) {
            return candidate;
        }
        if (ratio > bestRatio) {
            best      = candidate;
            bestRatio = ratio;
        }
    }
    if (bestRatio < inputInkContrast) {
        return mdux::core::err(ScreenError::FieldNotLegible);
    }
    return best;
}

namespace {

// A length drawn under a theme token's name, read from the one table that gives it a value (ADR-030). A name the
// table does not define does not compile.
[[nodiscard]] consteval mdux::core::Px radiusOf(std::string_view token) noexcept {
    return static_cast<mdux::core::Px>(*resolveRadiusToken(token));
}

[[nodiscard]] consteval mdux::core::Px strokeOf(std::string_view token) noexcept {
    return static_cast<mdux::core::Px>(*resolveStrokeToken(token));
}

[[nodiscard]] mdux::core::Rect toRect(const NodeRect& bounds) noexcept {
    return mdux::core::Rect{.x      = static_cast<mdux::core::Px>(bounds.x),
                            .y      = static_cast<mdux::core::Px>(bounds.y),
                            .width  = static_cast<mdux::core::Px>(bounds.width),
                            .height = static_cast<mdux::core::Px>(bounds.height)};
}

/// The box the ink of one run occupies, in the run's own coordinates.
///
/// `inked` false means the run paints nothing at all - a single space, say - which is a legitimate
/// run rather than an error, and one that produces no rectangles.
struct InkBox {
    bool           inked{false};
    mdux::core::Px left{0};
    mdux::core::Px top{0};
    mdux::core::Px right{0};   ///< exclusive
    mdux::core::Px bottom{0};  ///< exclusive

    [[nodiscard]] constexpr mdux::core::Px width() const noexcept {
        return right - left;
    }
    [[nodiscard]] constexpr mdux::core::Px height() const noexcept {
        return bottom - top;
    }
};

/**
 * @brief Measures where a run's ink begins, so it can be placed where the compiler measured it.
 *
 * The union of the glyph rectangles' left and top edges, blanks skipped - the same quantity #195's
 * `measureRun()` takes the full extent of, computed the same way and for the same reason: the box
 * the build-time budget proved fits is the box this places. See Screen.cppm, "Where a label's glyphs
 * go", for why that pairing is the decision rather than an arbitrary one.
 *
 * Placement arithmetic is `addGlyphRect()`'s and is not restated: `bitmapOriginX` from the pen, and
 * `bitmapOriginY` measured *up* from the baseline, hence subtracted on a downward y axis.
 */
[[nodiscard]] mdux::core::Result<InkBox, ScreenError> measureInk(const mdux::font::FontPackage& font, std::span<const std::byte> records) noexcept {
    InkBox box;
    for (std::size_t offset = 0; offset < records.size(); offset += mdux::text::draw::recordSize) {
        const auto placement = mdux::text::draw::decodeRecord(records.subspan(offset, mdux::text::draw::recordSize));
        if (!placement.has_value()) {
            return mdux::core::err(ScreenError::MalformedTextRun);
        }
        if (placement->packageIndex >= font.glyphs.size()) {
            return mdux::core::err(ScreenError::MalformedTextRun);
        }
        const mdux::font::GlyphRecord& glyph = font.glyphs[placement->packageIndex];
        if (glyph.isBlank()) {
            continue;
        }
        const auto left   = static_cast<mdux::core::Px>(placement->x + glyph.bitmapOriginX);
        const auto top    = static_cast<mdux::core::Px>(placement->y - glyph.bitmapOriginY);
        const auto right  = static_cast<mdux::core::Px>(left + static_cast<mdux::core::Px>(glyph.width));
        const auto bottom = static_cast<mdux::core::Px>(top + static_cast<mdux::core::Px>(glyph.height));
        if (!box.inked) {
            box = InkBox{.inked = true, .left = left, .top = top, .right = right, .bottom = bottom};
            continue;
        }
        box.left   = left < box.left ? left : box.left;
        box.top    = top < box.top ? top : box.top;
        box.right  = right > box.right ? right : box.right;
        box.bottom = bottom > box.bottom ? bottom : box.bottom;
    }
    return box;
}

/// The run a node's `textKey` names, as a span of the bound sidecar.
///
/// A lookup and nothing else. Every structural property of the range - inside the sidecar, a whole
/// number of records, within the cap, hashing to what the package recorded - was established once by
/// `TextBinding::create()`, which is what a binding *is*. Repeating them here would put a hash in a
/// frame; not establishing them anywhere would put a `subspan()` precondition in the hands of a
/// package nobody checked.
///
/// The failures left are the screen's rather than the binding's: a key this package does not
/// carry means the wrong locale, or the wrong package, was bound for this screen; and a run positioned against
/// another font than the one `fontIndex` names would draw that font's glyph numbers with these shapes (#452).
[[nodiscard]] mdux::core::Result<std::span<const std::byte>, ScreenError>
runFor(const TextBinding& binding, std::string_view textKey, std::uint8_t fontIndex = 0) noexcept {
    const mdux::text::TextRun* run = binding.text()->find(textKey);
    if (run == nullptr) {
        return mdux::core::err(ScreenError::UnknownTextKey);
    }
    const mdux::font::FontPackage* font = binding.fontAt(fontIndex);
    if (font == nullptr || (run->atlas.empty() ? binding.text()->atlasId : run->atlas) != font->id) {
        return mdux::core::err(ScreenError::RunFontMismatch);
    }
    return binding.runs().subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength));
}

/// Whether `rendering` is digit slots and separators, followed by a space and exactly `unit` when the node
/// declares one and by nothing when it does not (#496, ADR-051): the shape the compiler approved, so a
/// host's table cannot drop, swap or invent a unit.
[[nodiscard]] bool writesUnit(std::string_view rendering, std::string_view unit) noexcept {
    if (!unit.empty()) {
        if (rendering.size() < unit.size() + 2 || !rendering.ends_with(unit)) {
            return false;
        }
        rendering.remove_suffix(unit.size());
        if (rendering.back() != ' ') {
            return false;
        }
        rendering.remove_suffix(1);
    }
    return rendering.find_first_not_of("#.,") == std::string_view::npos;
}

/**
 * @brief Whether everything recorded since `verticesBefore` lies inside `bounds`.
 *
 * The runtime half of ADR-010 decision 4's amendment: a reading's shape was measured against this
 * node at build time, and this measures what was actually drawn against it again. The two are not
 * redundant, for the reason Screen.cppm gives about a `Label`'s ink - the build-time check reports a
 * useful diagnostic to the person who can fix it, and this one holds when the table the device was
 * given is not the table the compiler measured.
 *
 * Read off the recorded vertices rather than recomputed, so it measures the frame rather than a
 * second opinion about it.
 */
[[nodiscard]] bool readingFitsNode(const mdux::draw::DrawList& list, std::size_t verticesBefore, const NodeRect& bounds) noexcept {
    const std::span<const mdux::draw::UiVertex> recorded = list.vertices().subspan(verticesBefore);
    for (const mdux::draw::UiVertex& vertex : recorded) {
        if (vertex.x < static_cast<float>(bounds.x) || vertex.y < static_cast<float>(bounds.y)) {
            return false;
        }
        if (vertex.x > static_cast<float>(bounds.x + bounds.width) || vertex.y > static_cast<float>(bounds.y + bounds.height)) {
            return false;
        }
    }
    return true;
}

/// A `FieldError` as the screen runtime's caller sees it.
///
/// Collapsed to one enumerator, as `ReadingError` is and for its reason: a field's refusals all name
/// the same party - whoever supplied the value and the caret supplied both, and `FieldError`'s own
/// `describe()` tells them which it was. `ListRejected` is the exception for its usual reason, being
/// the frame's budget rather than the caller's value, and something a caller acts on differently.
[[nodiscard]] ScreenError asScreenError(FieldError error) noexcept {
    if (error == FieldError::ListRejected) {
        return ScreenError::BudgetExhausted;
    }
    // Named rather than flattened into `FieldRefused`, because it is the one field refusal a caller
    // can act on without reading `FieldError`: the character is drawable and the *node* excluded it,
    // so what is wrong is the value a host supplied and not the screen, the font or the budget.
    if (error == FieldError::CharacterOutsideFieldCharset) {
        return ScreenError::CharacterOutsideFieldCharset;
    }
    return ScreenError::FieldRefused;
}

/// How the bound locale writes a number. The compiler requires a screen that draws one to be given a format in
/// every approved locale (#496), and `TextBinding` admits no other package.
[[nodiscard]] mdux::text::NumberFormat numberFormatOf(const TextBinding& binding) noexcept {
    return binding.text() == nullptr ? mdux::text::NumberFormat{} : binding.text()->numberFormat.value_or(mdux::text::NumberFormat{});
}

}  // namespace

mdux::core::Result<TextBinding, ScreenError> TextBinding::create(const ScreenPackage&                            screen,
                                                                 const mdux::font::FontPackage&                  font,
                                                                 const mdux::text::TextPackage&                  text,
                                                                 std::span<const std::byte>                      packageJson,
                                                                 std::span<const std::byte>                      runs,
                                                                 std::span<const mdux::font::FontPackage* const> roleFonts) noexcept {
    // The sheet the screen lays out is the one the renderer's coverage image must be: each font has to be the one
    // listed, with the page size and page count its position in that image was computed from (#452).
    const FontSheet&                                           sheet = screen.fontSheet;
    std::array<const mdux::font::FontPackage*, maxScreenFonts> roles{};
    if (sheet.fonts.size() > maxScreenFonts || roleFonts.size() != (sheet.fonts.empty() ? 0 : sheet.fonts.size() - 1)) {
        return mdux::core::err(ScreenError::FontSheetMismatch);
    }
    for (std::size_t index = 0; index < sheet.fonts.size(); ++index) {
        const mdux::font::FontPackage* bound    = index == 0 ? &font : roleFonts[index - 1];
        const FontApproval&            approval = sheet.fonts[index];
        if (bound == nullptr || bound->id != approval.packageId || bound->pixelSize != approval.pixelSize || bound->atlas.width != sheet.pageWidth
            || bound->atlas.height != sheet.pageHeight || bound->atlas.pageCount != approval.pageCount
            || mdux::font::layoutDigest(*bound) != approval.layoutSha256) {
            return mdux::core::err(ScreenError::FontSheetMismatch);
        }
        if (index != 0) {
            roles[index] = bound;
        }
    }

    // The runs index `font.glyphs` by position, so a package baked against another font names the
    // same numbers for different shapes. Nothing downstream can detect that: every index would still
    // be in range, and the frame would draw a plausible sentence made of the wrong letters.
    if (text.atlasId != font.id) {
        return mdux::core::err(ScreenError::AtlasMismatch);
    }

    // The sidecar the package describes, exactly. Length first because it is free and rules out the
    // common mistake; the digest because a different sidecar of the same length passes every
    // structural check there is and renders different words.
    if (runs.size() != text.sidecarByteLength) {
        return mdux::core::err(ScreenError::SidecarMismatch);
    }
    if (mdux::evidence::sha256(runs) != text.sidecarSha256) {
        return mdux::core::err(ScreenError::SidecarMismatch);
    }

    for (const mdux::text::TextRun& run : text.runs) {
        // A run positioned against a sheet font must have been positioned against this glyph table (#452); the
        // sheet's own digests were checked against the bound packages above.
        for (const FontApproval& approval : sheet.fonts) {
            if (approval.packageId == run.atlas && approval.layoutSha256 != run.atlasLayoutSha256) {
                return mdux::core::err(ScreenError::RunFontMismatch);
            }
        }
        // Subtraction rather than `byteOffset + byteLength`, which wraps: a hand-built package with
        // `byteOffset = UINT64_MAX - 5` and `byteLength = 6` sums to zero and would pass an addition
        // form, then violate `subspan()`'s precondition. This is the form `TextPackage::validate()`
        // already uses, for the same reason - a package that reached here without going through it
        // is exactly the case this function exists for.
        if (run.byteOffset > runs.size() || run.byteLength > runs.size() - run.byteOffset) {
            return mdux::core::err(ScreenError::MalformedTextRun);
        }
        if (run.byteLength % mdux::text::draw::recordSize != 0) {
            return mdux::core::err(ScreenError::MalformedTextRun);
        }
        if (run.byteLength / mdux::text::draw::recordSize > maxGlyphsPerRun) {
            return mdux::core::err(ScreenError::RunTooLong);
        }
        // Each run's own digest as well as the sidecar's. The sidecar hash already covers these
        // bytes, so this catches a package whose *ranges* were rewritten to point at each other's
        // runs - which the whole-file hash cannot see.
        const auto slice = runs.subspan(static_cast<std::size_t>(run.byteOffset), static_cast<std::size_t>(run.byteLength));
        if (mdux::evidence::sha256(slice) != run.sha256) {
            return mdux::core::err(ScreenError::SidecarMismatch);
        }
    }

    // The compiler admits only canonical package bytes, so hashing the caller's already-loaded
    // artifact is the exact identity it recorded. The allocation-free canonical hash additionally
    // proves those bytes describe the `text` object that will drive rendering; otherwise approved
    // bytes for package A could be paired with parsed content from package B.
    const mdux::evidence::Digest packageSha256 = mdux::evidence::sha256(packageJson);
    const auto                   textSha256    = text.canonicalSha256();
    if (!textSha256.has_value() || *textSha256 != packageSha256) {
        return mdux::core::err(ScreenError::PackageNotApproved);
    }

    const auto approved = std::ranges::find_if(screen.approvedTextPackages, [&](const TextPackageApproval& candidate) {
        return candidate.locale == text.locale && candidate.packageId == text.header.id && candidate.packageSha256 == packageSha256;
    });
    if (approved == screen.approvedTextPackages.end()) {
        return mdux::core::err(ScreenError::PackageNotApproved);
    }

    return TextBinding{&font, &text, runs, packageSha256, sheet, roles};
}

mdux::core::Result<ImageBinding, ScreenError> ImageBinding::create(const ScreenPackage&             screen,
                                                                   const mdux::image::ImagePackage& image,
                                                                   std::span<const std::byte>       packageJson,
                                                                   std::span<const std::byte>       pixels) noexcept {
    if (pixels.size() != image.sidecarByteLength || mdux::evidence::sha256(pixels) != image.sidecarSha256) {
        return mdux::core::err(ScreenError::ImageSidecarMismatch);
    }
    const mdux::evidence::Digest packageSha256   = mdux::evidence::sha256(packageJson);
    const auto                   canonicalSha256 = image.canonicalSha256();
    if (!canonicalSha256.has_value() || *canonicalSha256 != packageSha256) {
        return mdux::core::err(ScreenError::ImageNotApproved);
    }
    const auto approved = std::ranges::find_if(screen.approvedImagePackages, [&](const ImagePackageApproval& candidate) {
        return candidate.packageId == image.header.id && candidate.packageSha256 == packageSha256 && candidate.width == image.width
               && candidate.height == image.height;
    });
    if (approved == screen.approvedImagePackages.end()) {
        return mdux::core::err(ScreenError::ImageNotApproved);
    }
    return ImageBinding{packageSha256, image.width, image.height};
}

mdux::core::Result<ThemeBinding, ScreenError>
ThemeBinding::create(const ScreenPackage& screen, std::span<const mdux::theme::ThemePackage> themes, std::uint32_t selected) noexcept {
    // The whole closed set is proved, not only the member being selected: a screen that approved
    // three themes and is handed two has not been given the set it was reviewed against, and the
    // missing one would be a selection that works in review and fails in the field.
    // `maxApprovedThemes` bounds the binding's own storage; a screen past it was never valid.
    if (themes.size() != screen.approvedThemes.size() || themes.empty() || themes.size() > maxApprovedThemes) {
        return mdux::core::err(ScreenError::ThemeNotApproved);
    }
    for (std::size_t index = 0; index < themes.size(); ++index) {
        const ThemeApproval& approval = screen.approvedThemes[index];
        const auto           digest   = themes[index].canonicalSha256();
        if (!digest.has_value() || themes[index].header.id != approval.id || *digest != approval.packageSha256) {
            return mdux::core::err(ScreenError::ThemeNotApproved);
        }
    }
    // Refused, never defaulted (#398). Past the end is not "the nearest theme" or "the first": a
    // device that selected a night mode it does not have must say so, not show a day screen.
    if (selected >= themes.size()) {
        return mdux::core::err(ScreenError::UnknownTheme);
    }
    ThemeBinding binding;
    binding.isBound_  = true;
    binding.selected_ = selected;
    binding.count_    = themes.size();
    for (std::size_t index = 0; index < themes.size(); ++index) {
        const std::string_view id = screen.approvedThemes[index].id;
        if (id.size() > binding.ids_[index].size()) {
            return mdux::core::err(ScreenError::ThemeNotApproved);
        }
        binding.approved_[index]  = screen.approvedThemes[index].packageSha256;
        binding.idLengths_[index] = static_cast<std::uint8_t>(id.size());
        std::ranges::copy(id, binding.ids_[index].begin());
    }
    for (std::size_t slot = 0; slot < binding.colors_.size(); ++slot) {
        // validate() (inside canonicalSha256) already guaranteed every governed token is present.
        const auto bytes = themes[selected].find(themeColors[slot].token);
        if (!bytes.has_value()) {
            return mdux::core::err(ScreenError::ThemeNotApproved);
        }
        binding.colors_[slot] = *bytes;
    }
    return binding;
}

namespace {

/// The digest a locale set is known by: the screen, how many members there are and each member's approved package
/// digest, in order. Streamed rather than built, so nothing allocates. Domain-separated from every other digest.
[[nodiscard]] mdux::evidence::Digest localeSetDigest(const ScreenPackage& screen, std::span<const TextBinding> members,
                                                     std::span<const mdux::evidence::Digest> approved) noexcept {
    mdux::evidence::Sha256 hasher;
    constexpr std::string_view domain = "mdux.medui.locale-set.v1";
    hasher.update(std::as_bytes(std::span{domain}));
    const auto word = [&hasher](std::uint64_t value) noexcept {
        std::array<std::byte, 8> bytes{};
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            bytes[index] = static_cast<std::byte>((value >> (8U * index)) & 0xFFU);
        }
        hasher.update(bytes);
    };
    word(screen.id.size());
    hasher.update(std::as_bytes(std::span{screen.id}));
    word(members.size());
    for (std::size_t index = 0; index < members.size(); ++index) {
        word(members[index].locale().size());
        hasher.update(std::as_bytes(std::span{members[index].locale()}));
        hasher.update(std::as_bytes(std::span{approved[index]}));
    }
    return hasher.finish();
}

}  // namespace

mdux::core::Result<LocaleBinding, ScreenError>
LocaleBinding::from(const ScreenPackage& screen, std::span<const TextBinding> members, std::uint32_t selected) noexcept {
    // The whole closed set is proved, not only the member being selected: a screen that approved four locales and is
    // handed three has not been given the set it was reviewed against, and the missing one would be a selection that
    // works in review and fails in the field (ADR-030 decision 5, for locale).
    if (screen.approvedTextPackages.size() > maxApprovedLocales || members.size() > maxApprovedLocales) {
        return mdux::core::err(ScreenError::TooManyLocales);
    }
    if (members.empty() || members.size() != screen.approvedTextPackages.size()) {
        return mdux::core::err(ScreenError::LocaleSetMismatch);
    }
    LocaleBinding binding;
    for (std::size_t index = 0; index < members.size(); ++index) {
        const TextPackageApproval& approval = screen.approvedTextPackages[index];
        // A binding of nothing, or one proved for another screen, is not a member of this set; and the approved set
        // is ordered, so a member at another position is a reordered set.
        if (!members[index].bound() || !members[index].approvedBy(screen)) {
            return mdux::core::err(ScreenError::PackageNotApproved);
        }
        if (members[index].locale() != approval.locale || members[index].text()->header.id != approval.packageId) {
            return mdux::core::err(ScreenError::LocaleSetMismatch);
        }
        // One atlas serves every member: a switch moves an index and nothing the renderer holds. A member whose font, or
        // whose role font at any index, is another package would draw glyph numbers from the wrong sheet.
        for (std::uint8_t font = 0; font < maxScreenFonts; ++font) {
            const mdux::font::FontPackage* const first = members[0].fontAt(font);
            const mdux::font::FontPackage* const here  = members[index].fontAt(font);
            if ((first == nullptr) != (here == nullptr) || (first != nullptr && (first->id != here->id || first->atlas.sha256 != here->atlas.sha256))) {
                return mdux::core::err(ScreenError::LocaleFontMismatch);
            }
        }
        // `approvedBy()` found this member's (locale, id, digest) among the approvals, and a locale appears once in them.
        binding.approved_[index] = approval.packageSha256;
        binding.members_[index]  = members[index];
    }
    // Refused, never defaulted: past the end is not "the nearest locale" or "the first". A device that selected a
    // language it does not have must say so, not show another one.
    if (selected >= members.size()) {
        return mdux::core::err(ScreenError::UnknownLocale);
    }
    // A screen id is at most 64 characters (`validate()`); a longer one cannot be retained, so it is refused.
    if (screen.id.empty() || screen.id.size() > binding.screenId_.size()) {
        return mdux::core::err(ScreenError::LocaleSetMismatch);
    }
    std::ranges::copy(screen.id, binding.screenId_.begin());
    binding.screenIdLength_ = static_cast<std::uint8_t>(screen.id.size());
    binding.count_    = members.size();
    binding.selected_ = selected;
    binding.set_      = localeSetDigest(screen, members, std::span{binding.approved_}.first(members.size()));
    if (!binding.admits(screen.direction)) {
        return mdux::core::err(ScreenError::LayoutDirectionMismatch);
    }
    return binding;
}

mdux::core::Result<LocaleBinding, ScreenError>
LocaleBinding::create(const ScreenPackage& screen, std::span<const LocalePackages> packages, std::uint32_t selected) noexcept {
    if (screen.approvedTextPackages.size() > maxApprovedLocales || packages.size() > maxApprovedLocales) {
        return mdux::core::err(ScreenError::TooManyLocales);
    }
    if (packages.empty() || packages.size() != screen.approvedTextPackages.size()) {
        return mdux::core::err(ScreenError::LocaleSetMismatch);
    }
    std::array<TextBinding, maxApprovedLocales> proved{};
    for (std::size_t index = 0; index < packages.size(); ++index) {
        const LocalePackages& offered = packages[index];
        if (offered.font == nullptr || offered.text == nullptr) {
            return mdux::core::err(ScreenError::LocalePackageMissing);
        }
        auto made = TextBinding::create(screen, *offered.font, *offered.text, offered.packageJson, offered.runs, offered.roleFonts);
        if (!made.has_value()) {
            return mdux::core::err(made.error());
        }
        proved[index] = *made;
    }
    return from(screen, std::span<const TextBinding>{proved}.first(packages.size()), selected);
}

mdux::core::Result<LocaleBinding, ScreenError> LocaleBinding::select(const ScreenPackage& screen, std::uint32_t index) const noexcept {
    if (!bound()) {
        return mdux::core::err(ScreenError::LocaleSetMismatch);
    }
    // A set proved for one screen selects nothing on another: the same approvals on a different screen are no proof.
    if (!approvedBy(screen)) {
        return mdux::core::err(ScreenError::PackageNotApproved);
    }
    if (index >= count_) {
        return mdux::core::err(ScreenError::UnknownLocale);
    }
    LocaleBinding next = *this;
    next.selected_     = index;
    if (!next.admits(screen.direction)) {
        return mdux::core::err(ScreenError::LayoutDirectionMismatch);
    }
    return next;
}

KeyboardView LocaleBinding::keyboards(std::string_view shifted) const noexcept {
    return KeyboardView{.locale = locale(), .shifted = shifted};
}

mdux::core::Result<std::array<float, 4>, ThemeError> ThemeBinding::resolve(std::string_view token) const noexcept {
    if (!isBound_) {
        return resolveColorToken(token);
    }
    if (!isColorToken(token)) {
        return mdux::core::err(ThemeError::MalformedToken);
    }
    for (std::size_t slot = 0; slot < colors_.size(); ++slot) {
        if (themeColors[slot].token == token) {
            const auto& bytes = colors_[slot];
            return std::array<float, 4>{mdux::theme::channelToFloat(bytes[0]),
                                        mdux::theme::channelToFloat(bytes[1]),
                                        mdux::theme::channelToFloat(bytes[2]),
                                        mdux::theme::channelToFloat(bytes[3])};
        }
    }
    return mdux::core::err(ThemeError::UnknownToken);
}

mdux::core::ColorRgba8 ThemeBinding::ground() const noexcept {
    const auto background = resolve("Theme.Colors.Background");
    return background.has_value() ? quantise(*background) : mdux::core::ColorRgba8{.r = 0, .g = 0, .b = 0, .a = 255};
}

mdux::core::Result<mdux::core::ColorRgba8, ThemeError> ThemeBinding::inkOnFace(mdux::core::ColorRgba8 face) const noexcept {
    const auto title = resolve("Theme.Colors.Title");
    if (!title.has_value()) {
        return mdux::core::err(title.error());
    }
    const auto background = resolve("Theme.Colors.Background");
    if (!background.has_value()) {
        return mdux::core::err(background.error());
    }
    return inkOn(face, quantise(*title), quantise(*background));
}

namespace {

/**
 * @brief The digest of the names a binding's slots carry, in slot order.
 *
 * What a slot-viewing binding keeps *by value*, so that `render()` can tell a slot that still names
 * the node or stream it was created for from one renamed to another valid one. The slot count and
 * each name's length are absorbed with the names, so no two different sequences share an encoding;
 * the order is part of it, so two slots that exchange names are a different join, which they are -
 * each value would be drawn under the other's node.
 *
 * SHA-256 rather than a short hash, for the module's existing reason: it is the one digest this
 * zone already carries, and it leaves no collision to argue about. The input is a handful of short
 * names, so the cost per frame is a few compression rounds; nothing is allocated. A binding with no
 * slots keeps the all-zero digest a default-constructed one has, so the two stay interchangeable.
 */
template <typename Slot, typename Name>
[[nodiscard]] mdux::evidence::Digest slotTargets(std::span<const Slot> slots, Name name) noexcept {
    if (slots.empty()) {
        return {};
    }
    mdux::evidence::Sha256 hash;
    const auto             absorbSize = [&hash](std::size_t size) noexcept {
        std::array<std::byte, 8> bytes{};
        auto                     value = static_cast<std::uint64_t>(size);
        for (std::byte& byte : bytes) {
            byte    = static_cast<std::byte>(value & 0xFFU);
            value >>= 8U;
        }
        hash.update(bytes);
    };
    absorbSize(slots.size());
    for (const Slot& slot : slots) {
        const std::string_view target = name(slot);
        absorbSize(target.size());
        hash.update(std::as_bytes(std::span<const char>{target.data(), target.size()}));
    }
    return hash.finish();
}

}  // namespace

mdux::core::Result<SignalBinding, ScreenError> SignalBinding::create(const ScreenPackage& screen, std::span<const SignalSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const SignalSlot& slot = slots[index];

        if (slot.ring == nullptr) {
            // A slot with no ring is a trace that would draw a dimmed field and nothing in it -
            // indistinguishable, on a monitor, from a flat line. Refused here rather than deferred
            // per frame, because it is a defect in how the caller assembled its slots.
            //
            // Its own error rather than `MalformedTraceStyle`, for the reason stated where the two
            // colour-token failures are kept apart: an absent ring is a slot the caller never
            // finished filling in, while a malformed style is a slot filled in wrongly. They send an
            // integrator to different places.
            return mdux::core::err(ScreenError::MissingSampleRing);
        }
        if (slot.style.strokeWidth < 1 || slot.style.strokeWidth > maxStrokeWidth) {
            return mdux::core::err(ScreenError::MalformedTraceStyle);
        }
        if (!std::isfinite(slot.style.minimum) || !std::isfinite(slot.style.maximum) || !(slot.style.maximum > slot.style.minimum)) {
            return mdux::core::err(ScreenError::MalformedTraceStyle);
        }

        // Quadratic in the slot count, which is a handful: a screen holds tens of nodes and rather
        // fewer traces, and a set would allocate. `ScreenPackage::find()` makes the same trade.
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].streamSource == slot.streamSource) {
                return mdux::core::err(ScreenError::DuplicateStream);
            }
        }

        const bool named = std::ranges::any_of(screen.nodes, [&](const CompiledNode& node) {
            const NodePayload payload = node.payload;
            const auto*       trace   = std::get_if<SignalTraceSpec>(&payload);
            return trace != nullptr && trace->streamSource == slot.streamSource;
        });
        if (!named) {
            // The check that earns this type. A mistyped stream name would otherwise leave the trace
            // drawing its reserved field forever, and the caller with no way to tell that from a
            // stream that has simply not started.
            return mdux::core::err(ScreenError::UnknownStreamSource);
        }
    }

    return SignalBinding{screen.id, slots, slotTargets(slots, [](const SignalSlot& slot) noexcept {
                             return slot.streamSource;
                         })};
}

mdux::core::Result<ViewportBinding, ScreenError> ViewportBinding::create(const ScreenPackage& screen, std::span<const ViewportSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const ViewportSlot& slot = slots[index];

        if (slot.grid == nullptr) {
            // A slot with no grid is a viewport that would draw nothing at all - indistinguishable
            // from an unbound one - so it is refused here as a defect in how the caller assembled
            // its slots, exactly as `SignalBinding::create()` refuses a ringless slot.
            return mdux::core::err(ScreenError::MissingWaterfallGrid);
        }
        if (!std::isfinite(slot.style.minimum) || !std::isfinite(slot.style.maximum) || !(slot.style.maximum > slot.style.minimum)) {
            return mdux::core::err(ScreenError::MalformedWaterfallStyle);
        }

        // Quadratic in the slot count, which is a handful - `ScreenPackage::find()` makes the same
        // trade, and a set would allocate.
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].streamSource == slot.streamSource) {
                return mdux::core::err(ScreenError::DuplicateViewportSource);
            }
        }

        const bool named = std::ranges::any_of(screen.nodes, [&](const CompiledNode& node) {
            const NodePayload payload  = node.payload;
            const auto*       viewport = std::get_if<VulkanViewportSpec>(&payload);
            return viewport != nullptr && viewport->streamSource == slot.streamSource;
        });
        if (!named) {
            // The check that earns this type. A mistyped stream name would otherwise leave the node
            // undrawn forever, with nothing to tell that from a stream that has simply not started.
            return mdux::core::err(ScreenError::UnknownViewportSource);
        }
    }

    return ViewportBinding{screen.id, slots, slotTargets(slots, [](const ViewportSlot& slot) noexcept {
                               return slot.streamSource;
                           })};
}

mdux::core::Result<ReadingBinding, ScreenError>
ReadingBinding::create(const ScreenPackage& screen, std::span<const ReadingSlot> readings, const CivilTime* now, std::string_view clockColorToken) noexcept {
    for (std::size_t index = 0; index < readings.size(); ++index) {
        const ReadingSlot& slot = readings[index];

        // Quadratic in the slot count, which is a handful - `ScreenPackage::find()` makes the same
        // trade, and a set would allocate.
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (readings[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateReading);
            }
        }

        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownReadingNode);
        }
        const NodePayload payload = node->payload;
        if (std::holds_alternative<MessageSpec>(payload)) {
            // The values are held to the locale's slot declarations when the frame is drawn.
            if (!slot.rendering.empty() || slot.values.size() > mdux::text::maxMessageSlots) {
                return mdux::core::err(ScreenError::MalformedPattern);
            }
            continue;
        }
        if (slot.rendering.empty() || slot.rendering.size() > maxPatternLength || !slot.values.empty()) {
            return mdux::core::err(ScreenError::MalformedPattern);
        }
        const auto* numeric = std::get_if<NumericDisplaySpec>(&payload);
        if (numeric == nullptr) {
            // A node that exists and is something else. The same refusal as one that does not
            // exist, because from the caller's side both are "this slot will never be drawn", and
            // the fix in both cases is to correct the id.
            return mdux::core::err(ScreenError::UnknownReadingNode);
        }
        // The unit first, so a rendering in the wrong unit is named for what it is; then the whole shape (ADR-064).
        if (!writesUnit(slot.rendering, numeric->unit)) {
            return mdux::core::err(ScreenError::ReadingUnitMismatch);
        }
        if (slot.rendering != numeric->pattern) {
            return mdux::core::err(ScreenError::ReadingRenderingMismatch);
        }
    }

    if (now != nullptr) {
        // A clock the artifact names no tint for. See `ReadingBinding` for why the host supplies one
        // and why that contradicts no golden; what is checked here is that it supplies an *approved*
        // one, resolved through the same governed table a screen's own token resolves through.
        if (const auto colour = resolveColorToken(clockColorToken); !colour.has_value()) {
            return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
    }

    return ReadingBinding{screen.id, readings, now, clockColorToken, slotTargets(readings, [](const ReadingSlot& slot) noexcept {
                              return slot.nodeId;
                          })};
}

namespace {

[[nodiscard]] constexpr ScreenError asScreenError(DurationFault fault) noexcept {
    switch (fault) {
        case DurationFault::NotADuration:
        case DurationFault::MeaningMismatch:
            return ScreenError::DurationMeaningMismatch;
        case DurationFault::UnknownState:
            return ScreenError::UnknownDurationState;
        case DurationFault::StateNotApplicable:
            return ScreenError::DurationStateNotApplicable;
        case DurationFault::Negative:
            return ScreenError::DurationNegative;
        case DurationFault::ExpiryMismatch:
            return ScreenError::DurationExpiryMismatch;
        case DurationFault::Overflow:
            return ScreenError::DurationOverflow;
    }
    return ScreenError::DurationOverflow;
}

}  // namespace

mdux::core::Result<DurationBinding, ScreenError> DurationBinding::create(const ScreenPackage& screen, std::span<const DurationSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const DurationSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateDurationSlot);
            }
        }
        const CompiledNode* const node    = screen.find(slot.nodeId);
        const NodePayload         payload = node == nullptr ? NodePayload{} : NodePayload{node->payload};
        const auto* const         spec    = std::get_if<DurationSpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownDurationNode);
        }
        if (const auto shown = durationShown(spec->kind, spec->format, slot.meaning, slot.run, slot.milliseconds); !shown.has_value()) {
            return mdux::core::err(asScreenError(shown.error()));
        }
    }
    return DurationBinding{screen.id, slots, slotTargets(slots, [](const DurationSlot& slot) noexcept {
                               return slot.nodeId;
                           })};
}

mdux::core::Result<AlarmBinding, ScreenError> AlarmBinding::create(const ScreenPackage& screen, std::span<const AlarmSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const AlarmSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateAlarmSlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownAlarmNode);
        }
        const NodePayload payload = node->payload;
        const auto*       spec    = std::get_if<AlarmSpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownAlarmNode);
        }
        // Refused, never truncated to the rows there are: a cut list would read as the whole one.
        if (slot.entries.size() > spec->maxRows) {
            return mdux::core::err(ScreenError::AlarmRowsExceeded);
        }
        for (const AlarmEntry& entry : slot.entries) {
            if (toWire(entry.priority).empty()) {
                return mdux::core::err(ScreenError::AlarmPriorityOutOfRange);
            }
            if (entry.message >= spec->messageKeys.size()) {
                return mdux::core::err(ScreenError::AlarmMessageOutOfRange);
            }
        }
    }
    return AlarmBinding{screen.id, slots, slotTargets(slots, [](const AlarmSlot& slot) noexcept {
                            return slot.nodeId;
                        })};
}

namespace {

/// Whether `rendering` can draw `value`: not negative and no more digits than it has slots.
[[nodiscard]] bool fitsTemplate(std::string_view rendering, std::int64_t value) noexcept {
    std::size_t slots = countSlots(rendering, PatternKind::Numeric);
    if (value < 0 || slots == 0 || slots > maxDigitsPerField) {
        return false;
    }
    for (; slots > 0; --slots) {
        value /= 10;
    }
    return value == 0;
}

}  // namespace

mdux::core::Result<QuantityBinding, ScreenError> QuantityBinding::create(const ScreenPackage& screen, std::span<const QuantitySlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const QuantitySlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateQuantitySlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownQuantityNode);
        }
        const NodePayload payload = node->payload;
        const auto*       spec    = std::get_if<QuantitySpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownQuantityNode);
        }
        // Refused, never clamped: a clamped value would read as a setting the device is not in.
        if (!withinHardRange(*spec, slot.value)) {
            return mdux::core::err(ScreenError::QuantityOutOfRange);
        }
    }
    return QuantityBinding{screen.id, slots, slotTargets(slots, [](const QuantitySlot& slot) noexcept {
                               return slot.nodeId;
                           })};
}

mdux::core::ResultVoid<ScreenError> checkLimitPair(const LimitSpec& spec, std::int64_t low, std::int64_t high) noexcept {
    for (const std::int64_t offered : {low, high}) {
        if (offered < spec.minimum || offered > spec.maximum) {
            return mdux::core::err(ScreenError::LimitOutOfRange);
        }
        if (!onRangeGrid(limitRange(spec), offered)) {
            return mdux::core::err(ScreenError::LimitOffGrid);
        }
    }
    if (low >= high) {
        return mdux::core::err(ScreenError::LimitsNotOrdered);
    }
    return {};
}

mdux::core::Result<std::int64_t, ScreenError> proposeLimit(const LimitSpec& spec, LimitSide side, std::int64_t partner, std::int64_t value) noexcept {
    const auto accepted = side == LimitSide::Low ? checkLimitPair(spec, value, partner) : checkLimitPair(spec, partner, value);
    if (!accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    return value;
}

mdux::core::Result<LimitBinding, ScreenError> LimitBinding::create(const ScreenPackage& screen, std::span<const LimitSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const LimitSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateLimitSlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownLimitNode);
        }
        const NodePayload payload = node->payload;
        const auto*       spec    = std::get_if<LimitSpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownLimitNode);
        }
        if (const auto accepted = checkLimitPair(*spec, slot.low, slot.high); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
    }
    return LimitBinding{screen.id, slots, slotTargets(slots, [](const LimitSlot& slot) noexcept {
                            return slot.nodeId;
                        })};
}

mdux::core::Result<SweepBinding, ScreenError> SweepBinding::create(const ScreenPackage& screen, std::span<const SweepSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const SweepSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].streamSource == slot.streamSource) {
                return mdux::core::err(ScreenError::DuplicateSweepSlot);
            }
        }
        if (slot.ring == nullptr) {
            return mdux::core::err(ScreenError::MissingSweepRing);
        }
        if (slot.periodUs == 0 || slot.periodUs > 1'000'000U) {
            return mdux::core::err(ScreenError::MalformedSweepSlot);
        }
        bool carried = false;
        for (const CompiledNode& node : screen.nodes) {
            const NodePayload payload = node.payload;  // by value, for `validatePayload()`'s reason
            const auto*       sweep   = std::get_if<SweepSpec>(&payload);
            if (sweep == nullptr || std::ranges::find(sweep->streamSources, slot.streamSource) == sweep->streamSources.end()) {
                continue;
            }
            carried = true;
            if (sweep->grid == WaveformGrid::Calibrated) {
                if (slot.unit != sweep->unitId) {
                    return mdux::core::err(ScreenError::SweepUnitMismatch);
                }
                if (slot.range.has_value()) {
                    return mdux::core::err(ScreenError::MalformedSweepSlot);
                }
            } else if (!slot.unit.empty() || !slot.range.has_value() || !std::isfinite(slot.range->minimum) || !std::isfinite(slot.range->maximum)
                       || !(slot.range->maximum > slot.range->minimum)) {
                return mdux::core::err(ScreenError::MalformedSweepSlot);
            }
        }
        if (!carried) {
            return mdux::core::err(ScreenError::UnknownSweepStream);
        }
    }
    return SweepBinding{screen.id, slots, slotTargets(slots, [](const SweepSlot& slot) noexcept {
                            return slot.streamSource;
                        })};
}

mdux::core::Result<ParameterBinding, ScreenError> ParameterBinding::create(const ScreenPackage& screen, std::span<const ParameterSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const ParameterSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateParameterSlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownParameterNode);
        }
        const NodePayload payload = node->payload;
        const auto*       spec    = std::get_if<ParameterTileSpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownParameterNode);
        }
        if (slot.rendering.empty() || slot.rendering.size() > maxPatternLength) {
            return mdux::core::err(ScreenError::MalformedPattern);
        }
        // The unit is part of the number: a rendering that writes another one, or none, is refused.
        if (!writesUnit(slot.rendering, spec->unit)) {
            return mdux::core::err(ScreenError::ReadingUnitMismatch);
        }
        // So is the point: another shape would show the same fixed-point value at another scale (ADR-064).
        if (slot.rendering != spec->pattern) {
            return mdux::core::err(ScreenError::ParameterRenderingMismatch);
        }
        for (const std::optional<std::int64_t>& number : {slot.value, slot.low, slot.high}) {
            if (number.has_value() && !fitsTemplate(slot.rendering, *number)) {
                return mdux::core::err(ScreenError::ParameterValueOffTemplate);
            }
        }
        if (slot.low.has_value() && slot.high.has_value() && *slot.low > *slot.high) {
            return mdux::core::err(ScreenError::ParameterLimitsInverted);
        }
        if (slot.alarm.has_value() && toWire(*slot.alarm).empty()) {
            return mdux::core::err(ScreenError::ParameterAlarmOutOfRange);
        }
    }
    return ParameterBinding{screen.id, slots, slotTargets(slots, [](const ParameterSlot& slot) noexcept {
                                return slot.nodeId;
                            })};
}

mdux::core::Result<StatusBinding, ScreenError> StatusBinding::create(const ScreenPackage& screen, std::span<const StatusSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const StatusSlot& slot = slots[index];

        // Quadratic in the slot count, which is a handful - `ScreenPackage::find()` makes the same
        // trade, and a set would allocate.
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateStatus);
            }
        }

        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownStatusNode);
        }
        const NodePayload payload   = node->payload;
        const auto*       indicator = std::get_if<StatusIndicatorSpec>(&payload);
        if (const auto* device = std::get_if<DeviceStatusSpec>(&payload); device != nullptr) {
            if (slot.state >= device->stateKeys.size() || slot.state >= device->symbols.size()) {
                return mdux::core::err(ScreenError::StateOutOfRange);
            }
            continue;
        }
        if (indicator == nullptr) {
            // A node that exists and is something else. `ReadingBinding::create()`'s rule: from the
            // caller's side this and a missing node are both "this slot will never be drawn", and
            // the fix for both is to correct the id.
            return mdux::core::err(ScreenError::UnknownStatusNode);
        }

        // The closed-list check this type exists for. The `states:` list is fixed in the artifact -
        // every key validated against every approved locale, the widest measured against this box -
        // so an index outside it names a state the screen was never compiled for. Refused here, at
        // start-up, and again in `render()` before the list is indexed.
        if (slot.state >= indicator->stateKeys.size()) {
            return mdux::core::err(ScreenError::StateOutOfRange);
        }

        // The one refusal about appearance rather than about names, and `StatusBinding` says why at
        // length: a node with no per-state tint shows the same rectangle in every state unless a
        // locale is bound, and an indicator that cannot indicate is the failure here that looks most
        // like a working one.
        if (indicator->colorTokens.size() != indicator->stateKeys.size()) {
            return mdux::core::err(ScreenError::StatusHasNoTint);
        }
    }

    return StatusBinding{screen.id, slots, slotTargets(slots, [](const StatusSlot& slot) noexcept {
                             return slot.nodeId;
                         })};
}

mdux::core::Result<ChoiceBinding, ScreenError> ChoiceBinding::create(const ScreenPackage& screen, std::span<const ChoiceSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const ChoiceSlot& slot = slots[index];

        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateChoice);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownChoiceNode);
        }
        const NodePayload payload = node->payload;
        // A `RegionSelector`'s selected region is bound as a choice among its list (#549).
        if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload); selector != nullptr) {
            if (!slot.checked.empty()) {
                return mdux::core::err(ScreenError::ChecklistLength);
            }
            if (slot.value >= selector->regions.size()) {
                return mdux::core::err(ScreenError::ChoiceOutOfRange);
            }
            continue;
        }
        const auto* choice = std::get_if<ChoiceSpec>(&payload);
        if (choice == nullptr) {
            return mdux::core::err(ScreenError::UnknownChoiceNode);
        }
        const bool listed = choice->kind == ChoiceKind::Checklist;
        if (slot.checked.size() != (listed ? choice->keys.size() : 0U)) {
            return mdux::core::err(ScreenError::ChecklistLength);
        }
        if (slot.value >= (listed ? 1U : valueCount(*choice))) {
            return mdux::core::err(ScreenError::ChoiceOutOfRange);
        }
    }

    return ChoiceBinding{screen.id, slots, slotTargets(slots, [](const ChoiceSlot& slot) noexcept {
                             return slot.nodeId;
                         })};
}

mdux::core::ResultVoid<ScreenError> checkScalarValue(const ScalarSpec& spec, std::int64_t value) noexcept {
    if (!inScalarRange(spec, value)) {
        return mdux::core::err(ScreenError::ScalarOutOfRange);
    }
    return {};
}

mdux::core::Result<ScalarBinding, ScreenError> ScalarBinding::create(const ScreenPackage& screen, std::span<const ScalarSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const ScalarSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateScalar);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownScalarNode);
        }
        const NodePayload payload = node->payload;
        const auto*       scalar  = std::get_if<ScalarSpec>(&payload);
        if (scalar == nullptr) {
            return mdux::core::err(ScreenError::UnknownScalarNode);
        }
        if (const auto accepted = checkScalarValue(*scalar, slot.value); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
    }
    return ScalarBinding{screen.id, slots, slotTargets(slots, [](const ScalarSlot& slot) noexcept {
                             return slot.nodeId;
                         })};
}

mdux::core::ResultVoid<ScreenError> checkTable(const TableSpec& spec, const TableSlot& slot) noexcept {
    if (!tableShaped(spec)) {
        return mdux::core::err(ScreenError::UnknownTableNode);
    }
    if (slot.rows > spec.maxRows) {
        return mdux::core::err(ScreenError::TableTooManyRows);
    }
    const std::size_t columns = tableColumns(spec);
    if (slot.cells.size() != static_cast<std::size_t>(slot.rows) * columns) {
        return mdux::core::err(ScreenError::TableCellCountMismatch);
    }
    if (slot.first % spec.rowsPerPage != 0 || (slot.first != 0 && slot.first >= slot.rows)) {
        return mdux::core::err(ScreenError::TablePageInvalid);
    }
    // The package is the caller's object, so its patterns are held to the reading rules again.
    for (const std::string_view pattern : spec.templatePatterns) {
        const std::size_t digits = countSlots(pattern, PatternKind::Numeric);
        if (pattern.size() > maxPatternLength || digits == 0 || digits > maxDigitsPerField) {
            return mdux::core::err(ScreenError::TableRenderingMismatch);
        }
    }
    // Every row, not only the shown page: a bad cell is refused when it is offered, not when paged to.
    for (std::size_t index = 0; index < slot.cells.size(); ++index) {
        const TableCell& cell = slot.cells[index];
        if (cell.quality.value_or(0) >= dataQualityCount) {
            return mdux::core::err(ScreenError::UnknownDataQuality);
        }
        if (!cell.value.has_value()) {
            continue;
        }
        const std::int64_t value  = *cell.value;
        const std::size_t  column = index % columns;
        if (value < 0) {
            return mdux::core::err(ScreenError::TableCellOutOfRange);
        }
        const CellKind kind = spec.columnKinds[column];
        if (kind != CellKind::Numeric) {
            const std::size_t members = kind == CellKind::Text ? spec.textKeys.size() : spec.stateKeys.size();
            if (static_cast<std::uint64_t>(value) >= members) {
                return mdux::core::err(ScreenError::TableCellOutOfRange);
            }
            continue;
        }
        std::int64_t remaining = value;
        for (std::size_t digit = countSlots(spec.templatePatterns[tableNumericIndex(spec, column)], PatternKind::Numeric); digit > 0; --digit) {
            remaining /= 10;
        }
        if (remaining != 0) {
            return mdux::core::err(ScreenError::TableCellOutOfRange);
        }
    }
    return {};
}

mdux::core::Result<std::uint32_t, ScreenError> tablePage(const TableSpec& spec, std::uint32_t rows, std::uint32_t first, bool forward) noexcept {
    if (spec.rowsPerPage == 0 || rows > spec.maxRows || first % spec.rowsPerPage != 0 || (first != 0 && first >= rows)) {
        return mdux::core::err(ScreenError::TablePageInvalid);
    }
    if (forward ? first + spec.rowsPerPage >= rows : first == 0) {
        return mdux::core::err(ScreenError::TableAtEnd);
    }
    return forward ? first + spec.rowsPerPage : first - spec.rowsPerPage;
}

mdux::core::Result<std::uint32_t, ScreenError> pagerPage(const PagedSpec& spec, std::uint32_t page, bool forward) noexcept {
    if (page >= pageCount(spec)) {
        return mdux::core::err(ScreenError::PageOutOfRange);
    }
    // A `Wizard` moves through `wizardStep()`, which knows what is complete.
    if (spec.kind == PagedKind::Wizard) {
        return mdux::core::err(ScreenError::StepIncomplete);
    }
    if (forward ? page + 1 >= pageCount(spec) : page == 0) {
        return mdux::core::err(ScreenError::PagerAtEnd);
    }
    return forward ? page + 1 : page - 1;
}

mdux::core::Result<std::uint32_t, ScreenError> wizardStep(const PagedSpec& spec, const PageSlot& slot, bool forward) noexcept {
    if (slot.page >= pageCount(spec)) {
        return mdux::core::err(ScreenError::PageOutOfRange);
    }
    if (spec.kind != PagedKind::Wizard || slot.completed.size() != pageCount(spec)) {
        return mdux::core::err(ScreenError::StepListLength);
    }
    if (!forward) {
        if (slot.page == 0) {
            return mdux::core::err(ScreenError::PagerAtEnd);
        }
        return slot.page - 1;
    }
    if (slot.page + 1 >= pageCount(spec)) {
        return mdux::core::err(ScreenError::PagerAtEnd);
    }
    for (std::uint32_t step = 0; step <= slot.page; ++step) {
        if (!slot.completed[step]) {
            return mdux::core::err(ScreenError::StepIncomplete);
        }
    }
    return slot.page + 1;
}

mdux::core::Result<std::uint32_t, ScreenError> menuPage(const MenuSpec& spec, std::uint32_t page, bool forward) noexcept {
    if (page >= menuPages(spec)) {
        return mdux::core::err(ScreenError::PageOutOfRange);
    }
    if (forward ? page + 1 >= menuPages(spec) : page == 0) {
        return mdux::core::err(ScreenError::PagerAtEnd);
    }
    return forward ? page + 1 : page - 1;
}

mdux::core::Result<PageBinding, ScreenError> PageBinding::create(const ScreenPackage& screen, std::span<const PageSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const PageSlot& slot = slots[index];
        for (std::size_t other = 0; other < index; ++other) {
            if (slots[other].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicatePageSlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownPageNode);
        }
        const NodePayload payload = node->payload;
        const auto*       spec    = std::get_if<PagedSpec>(&payload);
        const auto*       menu    = std::get_if<MenuSpec>(&payload);
        const bool drawer = std::holds_alternative<DrawerSpec>(payload);  // open is its one page, 0
        if (spec == nullptr && menu == nullptr && !drawer) {
            return mdux::core::err(ScreenError::UnknownPageNode);
        }
        if (slot.page >= (drawer ? 1U : menu != nullptr ? menuPages(*menu) : pageCount(*spec))) {
            return mdux::core::err(ScreenError::PageOutOfRange);
        }
        const bool wizard = spec != nullptr && spec->kind == PagedKind::Wizard;
        if (slot.completed.size() != (wizard ? pageCount(*spec) : 0U)) {
            return mdux::core::err(ScreenError::StepListLength);
        }
    }
    return PageBinding{screen.id, slots, slotTargets(slots, [](const PageSlot& slot) noexcept {
                           return slot.nodeId;
                       })};
}

mdux::core::Result<TableBinding, ScreenError> TableBinding::create(const ScreenPackage& screen, std::span<const TableSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const TableSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateTable);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownTableNode);
        }
        const NodePayload payload = node->payload;
        const auto*       spec    = std::get_if<TableSpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownTableNode);
        }
        if (const auto checked = checkTable(*spec, slot); !checked.has_value()) {
            return mdux::core::err(checked.error());
        }
    }
    return TableBinding{screen.id, slots, slotTargets(slots, [](const TableSlot& slot) noexcept {
                            return slot.nodeId;
                        })};
}

mdux::core::ResultVoid<ScreenError> checkChartSeries(const ChartSpec& spec, const ChartSlot& slot) noexcept {
    if (slot.series >= spec.series) {
        return mdux::core::err(ScreenError::ChartSeriesOutOfRange);
    }
    const bool bars = spec.kind == ChartKind::BarChart;
    if (bars) {
        if (slot.points.size() != spec.categoryKeys.size()) {
            return mdux::core::err(ScreenError::ChartCategoryCountMismatch);
        }
    } else if (slot.points.size() > spec.maxPoints) {
        return mdux::core::err(ScreenError::ChartTooManyPoints);
    }
    float previous = 0.0F;
    bool  any      = false;
    for (const ChartPoint& point : slot.points) {
        if (!point.present) {
            continue;
        }
        if (!std::isfinite(point.y) || (!bars && !std::isfinite(point.x))) {
            return mdux::core::err(ScreenError::ChartNonFiniteSample);
        }
        if (bars) {
            continue;
        }
        if (!chartHoldsX(spec, static_cast<double>(point.x))) {
            return mdux::core::err(ScreenError::ChartAbscissaOutOfRange);
        }
        // Checked across a gap too: a series that goes back is not one trend in two pieces.
        if (spec.kind == ChartKind::LineChart && any && !(point.x > previous)) {
            return mdux::core::err(ScreenError::ChartAbscissaNotIncreasing);
        }
        previous = point.x;
        any      = true;
    }
    return {};
}

namespace {

/// The latest instant a time axis may end at: far past any epoch, and low enough that no difference overflows.
constexpr std::int64_t trendLatestInstant = std::int64_t{1} << 62;

/// The civil time `secondsBefore` (0 to a day) before `end`, in the proleptic Gregorian calendar and `end`'s own
/// UTC offset. False before the year 1, which nothing can label.
[[nodiscard]] constexpr bool civilBefore(const CivilTime& end, std::int64_t secondsBefore, CivilTime& out) noexcept {
    constexpr std::int64_t day = 24 * 60 * 60;
    std::int64_t           at  = std::int64_t{end.hour} * 3600 + std::int64_t{end.minute} * 60 + end.second - secondsBefore;
    out                        = end;
    while (at < 0) {
        at += day;
        if (out.day > 1) {
            --out.day;
            continue;
        }
        if (out.month > 1) {
            --out.month;
        } else {
            out.month = 12;
            --out.year;
        }
        const bool leap = (out.year % 4 == 0 && out.year % 100 != 0) || out.year % 400 == 0;
        out.day         = out.month == 2 ? static_cast<std::uint8_t>(leap ? 29 : 28)
                          : (out.month == 4 || out.month == 6 || out.month == 9 || out.month == 11) ? std::uint8_t{30}
                                                                                                   : std::uint8_t{31};
    }
    out.hour   = static_cast<std::uint8_t>(at / 3600);
    out.minute = static_cast<std::uint8_t>((at / 60) % 60);
    out.second = static_cast<std::uint8_t>(at % 60);
    return out.year >= 1;
}

}  // namespace

mdux::core::ResultVoid<ScreenError> checkTrendSlot(const ChartSpec& spec, const TrendSlot& slot) noexcept {
    if (spec.kind != ChartKind::TrendChart) {
        return mdux::core::err(ScreenError::UnknownTrendNode);
    }
    const std::int64_t span = spec.xMaximum - spec.xMinimum;
    CivilTime          start{};
    if (slot.window.endS < 0 || slot.window.endS > trendLatestInstant || !civilTimeValid(slot.window.end, true, true) || slot.window.end.year < 1
        || slot.window.end.year > 9999 || span <= 0 || span > maxTrendSpanS || !civilBefore(slot.window.end, span, start)) {
        return mdux::core::err(ScreenError::InvalidTrendWindow);
    }
    const std::int64_t endS   = slot.window.endS;
    const std::int64_t startS = endS - span;
    for (std::size_t series = 0; series < slot.series.size(); ++series) {
        const std::span<const TrendSample> samples = slot.series[series];
        if (series >= spec.series) {
            if (!samples.empty()) {
                return mdux::core::err(ScreenError::TrendSeriesOutOfRange);
            }
            continue;
        }
        if (samples.size() > spec.maxPoints) {
            return mdux::core::err(ScreenError::TrendTooManyPoints);
        }
        for (std::size_t index = 0; index < samples.size(); ++index) {
            const TrendSample& sample = samples[index];
            if (sample.state != TrendState::Measured && sample.state != TrendState::Missing) {
                return mdux::core::err(ScreenError::UnstatedTrendSample);
            }
            if (sample.state == TrendState::Measured && !std::isfinite(sample.value)) {
                return mdux::core::err(ScreenError::NonFiniteTrendSample);
            }
            // Missing instants are held to the order too: a series that goes back is not one history.
            if (index > 0 && sample.atS <= samples[index - 1].atS) {
                return mdux::core::err(ScreenError::UnorderedTrendSamples);
            }
            if (sample.atS < startS || sample.atS > endS) {
                return mdux::core::err(ScreenError::TrendSampleOutsideSpan);
            }
        }
    }
    if (slot.events.size() > maxTrendEvents) {
        return mdux::core::err(ScreenError::TrendTooManyEvents);
    }
    for (std::size_t index = 0; index < slot.events.size(); ++index) {
        const TrendEvent& event = slot.events[index];
        if (event.marker >= spec.markerKeys.size()) {
            return mdux::core::err(ScreenError::UnknownTrendMarker);
        }
        if (event.atS < startS || event.atS > endS) {
            return mdux::core::err(ScreenError::TrendEventOutsideSpan);
        }
        if (index > 0 && event.atS < slot.events[index - 1].atS) {
            return mdux::core::err(ScreenError::UnorderedTrendEvents);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slot.events[earlier].atS == event.atS && slot.events[earlier].marker == event.marker) {
                return mdux::core::err(ScreenError::DuplicateTrendEvent);
            }
        }
    }
    return {};
}

mdux::core::Result<TrendBinding, ScreenError> TrendBinding::create(const ScreenPackage& screen, std::span<const TrendSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const TrendSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateTrendSlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownTrendNode);
        }
        const NodePayload payload = node->payload;
        const auto*       chart   = std::get_if<ChartSpec>(&payload);
        if (chart == nullptr) {
            return mdux::core::err(ScreenError::UnknownTrendNode);
        }
        if (const auto accepted = checkTrendSlot(*chart, slot); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
    }
    return TrendBinding{screen.id, slots, slots.empty() ? mdux::evidence::Digest{} : slotTargets(slots, [](const TrendSlot& slot) noexcept {
                            return slot.nodeId;
                        })};
}

mdux::core::Result<ChartBinding, ScreenError> ChartBinding::create(const ScreenPackage& screen, std::span<const ChartSlot> slots) noexcept {
    // The slot's series is part of what it is joined to, so it is hashed with the node's name.
    mdux::evidence::Sha256 hash;
    const auto             absorb = [&hash](std::uint64_t value) noexcept {
        std::array<std::byte, 8> bytes{};
        for (std::byte& byte : bytes) {
            byte    = static_cast<std::byte>(value & 0xFFU);
            value >>= 8U;
        }
        hash.update(bytes);
    };
    absorb(slots.size());
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const ChartSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId && slots[earlier].series == slot.series) {
                return mdux::core::err(ScreenError::DuplicateChartSeries);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownChartNode);
        }
        const NodePayload payload = node->payload;
        const auto*       chart   = std::get_if<ChartSpec>(&payload);
        // A `TrendChart` is bound by a `TrendBinding`: its x is a time, which a `ChartPoint` does not carry.
        if (chart == nullptr || chart->kind == ChartKind::TrendChart) {
            return mdux::core::err(ScreenError::UnknownChartNode);
        }
        if (const auto accepted = checkChartSeries(*chart, slot); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
        absorb(slot.nodeId.size());
        hash.update(std::as_bytes(std::span<const char>{slot.nodeId.data(), slot.nodeId.size()}));
        absorb(slot.series);
    }
    return ChartBinding{screen.id, slots, slots.empty() ? mdux::evidence::Digest{} : hash.finish()};
}

mdux::core::ResultVoid<ScreenError> checkRangeValues(const RangeSpec& spec, std::int64_t value, std::optional<std::int64_t> upper) noexcept {
    if ((spec.kind == RangeKind::RangeSlider) != upper.has_value()) {
        return mdux::core::err(ScreenError::RangeUpperMismatch);
    }
    for (const std::int64_t offered : {value, upper.value_or(value)}) {
        if (offered < spec.minimum || offered > spec.maximum) {
            return mdux::core::err(ScreenError::RangeValueOutOfBounds);
        }
        if (!onRangeGrid(spec, offered)) {
            return mdux::core::err(ScreenError::RangeValueOffGrid);
        }
    }
    if (value > upper.value_or(value)) {
        return mdux::core::err(ScreenError::RangeCrossed);
    }
    return {};
}

mdux::core::Result<std::int64_t, ScreenError> steppedValue(const RangeSpec& spec, std::int64_t current, bool increase) noexcept {
    if (current < spec.minimum || current > spec.maximum) {
        return mdux::core::err(ScreenError::RangeValueOutOfBounds);
    }
    if (!onRangeGrid(spec, current)) {
        return mdux::core::err(ScreenError::RangeValueOffGrid);
    }
    if (current == (increase ? spec.maximum : spec.minimum)) {
        if (spec.wrap == WrapPolicy::Wrap) {
            return increase ? spec.minimum : spec.maximum;
        }
        return mdux::core::err(ScreenError::RangeAtEnd);
    }
    return increase ? current + spec.step : current - spec.step;
}

std::int64_t rangeValueAt(const RangeSpec& spec, NodeRect bounds, std::size_t part, std::int32_t x, std::int32_t y) noexcept {
    const NodeRect     track  = rangeTrack(spec, bounds, part);
    const std::int64_t travel = rangeTravel(spec, bounds, part);
    const std::int64_t steps  = rangeIntervals(spec);
    if (travel <= 0 || steps <= 0) {
        return spec.minimum;
    }
    const std::int64_t along = spec.orientation == Orientation::Vertical
                                   ? static_cast<std::int64_t>(track.y) + track.height - rangeThumbExtent / 2 - y
                                   : static_cast<std::int64_t>(x) - track.x - rangeThumbExtent / 2;
    const std::int64_t offset = std::clamp<std::int64_t>(along, 0, travel);
    return spec.minimum + spec.step * ((2 * offset * steps + travel) / (2 * travel));
}

mdux::core::Result<std::optional<std::int64_t>, ScreenError>
rangeKey(const RangeSpec& spec, std::int64_t current, const mdux::medui::KeyEvent& event) noexcept {
    if (event.kind != KeyKind::Down || event.repeat || event.modified) {
        return std::optional<std::int64_t>{};
    }
    switch (event.key) {
        case KeyCode::CaretLeft:
        case KeyCode::CaretRight: {
            const auto stepped = steppedValue(spec, current, event.key == KeyCode::CaretRight);
            if (!stepped.has_value()) {
                return mdux::core::err(stepped.error());
            }
            return std::optional{*stepped};
        }
        case KeyCode::CaretHome:
            return std::optional{spec.minimum};
        case KeyCode::CaretEnd:
            return std::optional{spec.maximum};
        default:
            return std::optional<std::int64_t>{};
    }
}

mdux::core::ResultVoid<ScreenError> checkSelection(const SelectionSpec& spec, const SelectionSlot& slot) noexcept {
    const std::size_t count = spec.keys.size();
    if (slot.selected.has_value()) {
        const std::uint32_t mask = *slot.selected;
        if (count < maxSelectionOptions && (mask >> count) != 0) {
            return mdux::core::err(ScreenError::SelectionOutOfRange);
        }
        const auto chosen = static_cast<std::size_t>(std::popcount(mask));
        if (spec.mode == SelectionMode::Multiple) {
            if (chosen > spec.maxSelected) {
                return mdux::core::err(ScreenError::SelectionTooMany);
            }
        } else if (chosen == 0) {
            return mdux::core::err(ScreenError::SelectionOutOfRange);  // "none" is an absent value
        } else if (chosen > 1) {
            return mdux::core::err(ScreenError::SelectionTooMany);
        }
    }
    if (spec.visibleRows == 0 || slot.first % spec.visibleRows != 0 || slot.first >= count || (spec.kind == SelectionKind::WheelPicker && slot.first != 0)) {
        return mdux::core::err(ScreenError::SelectionPageInvalid);
    }
    if (slot.open && spec.kind != SelectionKind::Dropdown) {
        return mdux::core::err(ScreenError::SelectionOpenInvalid);
    }
    return {};
}

mdux::core::Result<std::uint32_t, ScreenError> selectionPage(const SelectionSpec& spec, std::uint32_t first, bool forward) noexcept {
    if (const auto accepted = checkSelection(spec, SelectionSlot{.first = first}); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    if (forward ? first + spec.visibleRows >= spec.keys.size() : first == 0) {
        return mdux::core::err(ScreenError::SelectionAtEnd);
    }
    return forward ? first + spec.visibleRows : first - spec.visibleRows;
}

mdux::core::Result<std::uint32_t, ScreenError>
selectionChosen(const SelectionSpec& spec, std::optional<std::uint32_t> selected, std::uint32_t option) noexcept {
    if (const auto accepted = checkSelection(spec, SelectionSlot{.selected = selected}); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    if (option >= spec.keys.size() || option >= maxSelectionOptions) {
        return mdux::core::err(ScreenError::SelectionOutOfRange);
    }
    const std::uint32_t bit = std::uint32_t{1} << option;
    if (spec.mode != SelectionMode::Multiple) {
        return bit;
    }
    const std::uint32_t next = selected.value_or(0) ^ bit;
    if (static_cast<std::size_t>(std::popcount(next)) > spec.maxSelected) {
        return mdux::core::err(ScreenError::SelectionTooMany);
    }
    return next;
}

mdux::core::Result<std::uint32_t, ScreenError> selectionStepped(const SelectionSpec& spec, std::optional<std::uint32_t> selected, bool forward) noexcept {
    if (const auto accepted = checkSelection(spec, SelectionSlot{.selected = selected}); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    if (!selected.has_value()) {
        if (!forward) {
            return mdux::core::err(ScreenError::SelectionAtEnd);
        }
        return std::uint32_t{1};
    }
    const auto current = static_cast<std::size_t>(std::countr_zero(*selected));
    if (forward ? current + 1 >= spec.keys.size() : current == 0) {
        return mdux::core::err(ScreenError::SelectionAtEnd);
    }
    return forward ? *selected << 1U : *selected >> 1U;
}

std::optional<std::uint32_t> selectionRowOption(const SelectionSpec& spec, const SelectionSlot& view, std::size_t row) noexcept {
    if (row >= spec.visibleRows) {
        return std::nullopt;
    }
    std::int64_t option = static_cast<std::int64_t>(view.first) + static_cast<std::int64_t>(row);
    if (spec.kind == SelectionKind::WheelPicker) {
        const std::int64_t centred = view.selected.has_value() && *view.selected != 0 ? std::countr_zero(*view.selected) : -1;
        option                     = centred + static_cast<std::int64_t>(row) - static_cast<std::int64_t>(spec.visibleRows / 2);
    }
    if (option < 0 || option >= static_cast<std::int64_t>(spec.keys.size())) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(option);
}

std::optional<NodeRect>
selectionPartArea(const SelectionSpec& spec, NodeRect bounds, const SelectionSlot& view, std::uint32_t part, bool mirrored) noexcept {
    const bool dropdown = spec.kind == SelectionKind::Dropdown;
    if (dropdown && part == selectionFacePart(spec)) {
        return bounds;
    }
    if (dropdown && !view.open) {
        return std::nullopt;
    }
    if (part == selectionBackPart(spec) || part == selectionForwardPart(spec)) {
        if (spec.kind != SelectionKind::WheelPicker && !selectionPaged(spec)) {
            return std::nullopt;
        }
        return facing(mirrored, selectionButton(spec, bounds, part == selectionForwardPart(spec)), dropdown ? spec.popup : bounds);
    }
    // A wheel's rows are not pressed: a press on a distant one would move several rows at once.
    if (spec.kind == SelectionKind::WheelPicker || part >= spec.keys.size() || part < view.first || part - view.first >= spec.visibleRows) {
        return std::nullopt;
    }
    return selectionRow(spec, bounds, part - view.first);
}

mdux::core::Result<SelectionBinding, ScreenError> SelectionBinding::create(const ScreenPackage& screen, std::span<const SelectionSlot> slots) noexcept {
    bool opened = false;
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const SelectionSlot& slot = slots[index];

        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateSelection);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownSelectionNode);
        }
        const NodePayload payload   = node->payload;
        const auto*       selection = std::get_if<SelectionSpec>(&payload);
        if (selection == nullptr) {
            return mdux::core::err(ScreenError::UnknownSelectionNode);
        }
        if (const auto accepted = checkSelection(*selection, slot); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
        if (slot.open && std::exchange(opened, true)) {
            return mdux::core::err(ScreenError::SelectionOpenInvalid);
        }
    }

    return SelectionBinding{screen.id, slots, slotTargets(slots, [](const SelectionSlot& slot) noexcept {
                                return slot.nodeId;
                            })};
}

mdux::core::Result<RangeBinding, ScreenError> RangeBinding::create(const ScreenPackage& screen, std::span<const RangeSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const RangeSlot& slot = slots[index];

        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateRange);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownRangeNode);
        }
        const NodePayload payload = node->payload;
        const auto*       range   = std::get_if<RangeSpec>(&payload);
        if (range == nullptr) {
            return mdux::core::err(ScreenError::UnknownRangeNode);
        }
        if (const auto accepted = checkRangeValues(*range, slot.value, slot.upper); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
    }

    return RangeBinding{screen.id, slots, slotTargets(slots, [](const RangeSlot& slot) noexcept {
                            return slot.nodeId;
                        })};
}

namespace {

/// Whether any day of the month of `date` lies in the control's range.
[[nodiscard]] bool monthInRange(const DateTimeSpec& spec, const CivilDate& date) noexcept {
    const CivilDate first{.year = date.year, .month = date.month, .day = 1};
    const CivilDate last{.year = date.year, .month = date.month, .day = daysInMonth(date.year, date.month)};
    return validDate(first) && !(last < spec.minDate) && !(spec.maxDate < first);
}

[[nodiscard]] bool dateInRange(const DateTimeSpec& spec, const CivilDate& date) noexcept {
    return validDate(date) && !(date < spec.minDate) && !(spec.maxDate < date);
}

}  // namespace

mdux::core::ResultVoid<ScreenError> checkDateTime(const DateTimeSpec& spec, const DateTimeSlot& slot) noexcept {
    bool accepted = false;
    switch (spec.kind) {
        case DateTimeKind::DatePicker:
            accepted = slot.hasValue && dateInRange(spec, slot.date);
            break;
        case DateTimeKind::TimePicker:
            // The grid is the control's: a time between two steps could not be stepped back to.
            accepted = slot.hasValue && slot.hour < 24 && slot.minute < 60 && timeStepConsistent(spec.stepMinutes)
                       && slot.minute % spec.stepMinutes == 0;
            break;
        case DateTimeKind::Calendar:
            accepted = slot.shown.day == 1 && monthInRange(spec, slot.shown) && (!slot.hasValue || dateInRange(spec, slot.date));
            break;
        case DateTimeKind::Unspecified:
            break;
    }
    if (!accepted) {
        return mdux::core::err(ScreenError::DateValueRefused);
    }
    return {};
}

mdux::core::Result<DateTimeSlot, ScreenError> dateTimeStepped(const DateTimeSpec& spec, const DateTimeSlot& slot, std::size_t part) noexcept {
    if (const auto held = checkDateTime(spec, slot); !held.has_value()) {
        return mdux::core::err(held.error());
    }
    DateTimeSlot next     = slot;
    const bool   increase = spec.kind == DateTimeKind::Calendar ? part == calendarForward : part % 2 == 1;
    const int    by       = increase ? 1 : -1;
    if (part >= (spec.kind == DateTimeKind::Calendar ? calendarFirstDayPart : dateTimeParts(spec.kind))) {
        return mdux::core::err(ScreenError::DateStepRefused);
    }
    if (spec.kind == DateTimeKind::Calendar) {
        const int month  = slot.shown.month + by;
        next.shown.month = static_cast<std::uint8_t>(month < 1 ? 12 : month > 12 ? 1 : month);
        next.shown.year  = slot.shown.year + (month < 1 ? -1 : month > 12 ? 1 : 0);
    } else {
        // Each field alone: no carry into the next, so one press never changes two numbers.
        const auto stepped = [&](std::uint8_t value, int amount, int least, int most, std::uint8_t& out) noexcept {
            const int moved = value + amount;
            if (moved < least || moved > most) {
                return false;
            }
            out = static_cast<std::uint8_t>(moved);
            return true;
        };
        bool moved = false;
        switch (pickerFieldOf(spec.kind, part)) {
            case DateField::Day:
                moved = stepped(slot.date.day, by, 1, daysInMonth(slot.date.year, slot.date.month), next.date.day);
                break;
            case DateField::Month:
                moved = stepped(slot.date.month, by, 1, 12, next.date.month);
                break;
            case DateField::Year:
                next.date.year = slot.date.year + by;
                moved          = true;
                break;
            case DateField::Hour:
                moved = stepped(slot.hour, by, 0, 23, next.hour);
                break;
            case DateField::Minute:
                moved = stepped(slot.minute, by * spec.stepMinutes, 0, 59, next.minute);
                break;
        }
        if (!moved) {
            return mdux::core::err(ScreenError::DateStepRefused);
        }
    }
    if (!checkDateTime(spec, next).has_value()) {
        return mdux::core::err(ScreenError::DateStepRefused);
    }
    return next;
}

std::uint8_t calendarDay(CivilDate shown, std::uint8_t firstWeekday, std::size_t cell) noexcept {
    const std::uint8_t days = daysInMonth(shown.year, shown.month);
    if (days == 0 || firstWeekday > 6 || cell >= calendarCells) {
        return 0;
    }
    const std::size_t leading = static_cast<std::size_t>(weekdayOf(shown.year, shown.month, 1) + 7 - firstWeekday) % calendarColumns;
    return cell >= leading && cell - leading < days ? static_cast<std::uint8_t>(cell - leading + 1) : std::uint8_t{0};
}

namespace {

/// What `create()` proves of the slots, and what the caller may have changed since.
[[nodiscard]] mdux::core::ResultVoid<ScreenError>
checkDateSlots(const ScreenPackage& screen, std::span<const DateTimeSlot> slots, std::string_view locale) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const CompiledNode* node    = screen.find(slots[index].nodeId);
        const NodePayload   payload = node == nullptr ? NodePayload{} : NodePayload{node->payload};
        const auto*         spec    = std::get_if<DateTimeSpec>(&payload);
        if (spec == nullptr) {
            return mdux::core::err(ScreenError::UnknownDateNode);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slots[index].nodeId) {
                return mdux::core::err(ScreenError::DuplicateDateSlot);
            }
        }
        if (spec->find(locale) == nullptr) {
            return mdux::core::err(ScreenError::DateLocaleMismatch);
        }
        if (const auto held = checkDateTime(*spec, slots[index]); !held.has_value()) {
            return held;
        }
    }
    return {};
}

}  // namespace

mdux::core::Result<DateTimeBinding, ScreenError>
DateTimeBinding::create(const ScreenPackage& screen, std::span<const DateTimeSlot> slots, const LocaleBinding& selection) noexcept {
    return create(screen, slots, selection.locale());
}

mdux::core::Result<DateTimeBinding, ScreenError>
DateTimeBinding::create(const ScreenPackage& screen, std::span<const DateTimeSlot> slots, std::string_view locale) noexcept {
    if (const auto accepted = checkDateSlots(screen, slots, locale); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    DateTimeBinding binding;
    binding.screenId_ = screen.id;
    binding.locale_   = locale;
    binding.slots_    = slots;
    binding.targets_  = slotTargets(slots, [](const DateTimeSlot& slot) noexcept {
        return slot.nodeId;
    });
    return binding;
}

mdux::core::Result<DateTimeBinding, ScreenError> DateTimeBinding::revalidated(const ScreenPackage& screen) const noexcept {
    if (const auto accepted = checkDateSlots(screen, slots_, locale_); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    DateTimeBinding binding;
    binding.screenId_ = screen.id;
    binding.locale_   = locale_;
    binding.slots_    = slots_;
    binding.targets_  = slotTargets(slots_, [](const DateTimeSlot& slot) noexcept {
        return slot.nodeId;
    });
    return binding;
}

std::string_view name(InteractionState state) noexcept {
    switch (state) {
        case InteractionState::Enabled:
            return "Enabled";
        case InteractionState::Disabled:
            return "Disabled";
        case InteractionState::Focused:
            return "Focused";
        case InteractionState::Pressed:
            return "Pressed";
        case InteractionState::Selected:
            return "Selected";
        case InteractionState::Invalid:
            return "Invalid";
    }
    return "Unknown";
}

std::string_view name(DataQuality quality) noexcept {
    switch (quality) {
        case DataQuality::Valid:
            return "Valid";
        case DataQuality::Stale:
            return "Stale";
        case DataQuality::Invalid:
            return "Invalid";
        case DataQuality::OutOfRange:
            return "OutOfRange";
    }
    return "Unknown";
}

namespace {

/// Whether `interaction` is a state of one part of a control with several rather than of the whole control.
[[nodiscard]] constexpr bool marksOneOption(std::uint8_t interaction) noexcept {
    return interaction == static_cast<std::uint8_t>(InteractionState::Focused) || interaction == static_cast<std::uint8_t>(InteractionState::Pressed);
}

}  // namespace

mdux::core::Result<StateBinding, ScreenError> StateBinding::create(const ScreenPackage& screen, std::span<const StateSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const StateSlot& slot = slots[index];

        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateState);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownStateNode);
        }
        // The closed sets, refused rather than clamped, wrapped or drawn as the nearest member: each
        // of those shows a state the node is not in.
        if (slot.interaction >= interactionStateCount) {
            return mdux::core::err(ScreenError::UnknownInteractionState);
        }
        if (slot.quality >= dataQualityCount) {
            return mdux::core::err(ScreenError::UnknownDataQuality);
        }
        const NodePayload payload = node->payload;
        if ((slot.interaction != 0 && !hasInteraction(payload)) || (slot.quality != 0 && !hasQuality(payload))) {
            return mdux::core::err(ScreenError::StateNotApplicable);
        }
        if (!hasInteraction(payload) && !hasQuality(payload)) {
            return mdux::core::err(ScreenError::UnknownStateNode);
        }
        if (slot.option != 0) {
            if (!marksParts(payload) || !marksOneOption(slot.interaction)) {
                return mdux::core::err(ScreenError::StateNotApplicable);
            }
            if (slot.option >= controlParts(payload)) {
                return mdux::core::err(ScreenError::ChoiceOutOfRange);
            }
        }
    }
    return StateBinding{screen.id, slots, slotTargets(slots, [](const StateSlot& slot) noexcept {
                            return slot.nodeId;
                        })};
}

mdux::core::Result<TextInputBinding, ScreenError> TextInputBinding::create(const ScreenPackage& screen, std::span<const TextInputSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const TextInputSlot& slot = slots[index];

        // Quadratic in the slot count, which is a handful - `ScreenPackage::find()` makes the same
        // trade, and a set would allocate.
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicateTextInput);
            }
        }

        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownTextInputNode);
        }
        const NodePayload payload = node->payload;
        const auto*       input   = std::get_if<TextInputSpec>(&payload);
        if (input == nullptr) {
            // A node that exists and is something else. `ReadingBinding::create()`'s rule: from the
            // caller's side this and a missing node are both "this slot will never be drawn".
            return mdux::core::err(ScreenError::UnknownTextInputNode);
        }

        // `maxLength` is `std::int64_t` in the schema and positive by `validatePayload()`, so the
        // cast is the narrowing this comparison needs rather than an assumption about the value.
        // Everything about *what fits* is `mdux.medui.field`'s to answer, and it answers it here as
        // well as per frame - the same doubling `StatusBinding` documents.
        const auto cells = input->maxLength <= 0 ? std::size_t{0} : static_cast<std::size_t>(input->maxLength);
        const auto fits  = input->lines > 0 ? textAreaAccepts(cells,
                                                             static_cast<std::size_t>(textLineCells(input->maxLength, input->lines)),
                                                             static_cast<std::size_t>(input->lines),
                                                             slot.text,
                                                             slot.caret)
                                            : fieldAccepts(cells, slot.text.size(), slot.caret);
        if (!fits.has_value()) {
            return mdux::core::err(asScreenError(fits.error()));
        }

        // The node's declared charset, checked where a host can still do something about it (#297).
        // This is the *first* line: `recordField()` asks the same question per frame, and a refusal
        // there rolls back the whole screen, so a value that was never going to be displayable is
        // much better refused when it is offered than when it is drawn.
        //
        // Not checked here: whether the font package can draw the character. That needs a
        // `FontPackage`, which a text-input binding is deliberately not given - the value and the
        // glyphs are joined by `TextBinding`, and asking a caller for a second artifact to build
        // this one would couple two bindings that are independent by design. The frame asks it.
        for (const char32_t point : slot.text) {
            if (input->lines > 0 && point == U'\n') {
                continue;  // a line break of a TextArea, drawn as no glyph
            }
            // One form for every bound value, whoever supplies it (ADR-053).
            if (!isNormalisedScalar(point)) {
                return mdux::core::err(ScreenError::TextInputNotNormalised);
            }
            if (!admits(input->charsetRanges, point)) {
                return mdux::core::err(ScreenError::CharacterOutsideFieldCharset);
            }
        }
    }

    return TextInputBinding{screen.id, slots, slotTargets(slots, [](const TextInputSlot& slot) noexcept {
                                return slot.nodeId;
                            })};
}

namespace {

/// Why a name or identifier may not be shown in this column, or nothing. The rules of a bound `TextInput` value
/// (one form, the declared charset) and two of identity: not blank, and never longer than the cells.
[[nodiscard]] std::optional<ScreenError> patientValueRefusal(const PatientColumn& column, std::span<const char32_t> value) noexcept {
    if (value.size() > column.cells) {
        return ScreenError::PatientValueTooLong;
    }
    const auto spaced = [](char32_t point) noexcept { return point == U' ' || point == U'\u00A0'; };
    if (value.empty() || spaced(value.front()) || spaced(value.back())) {
        return ScreenError::PatientValueBlank;
    }
    for (const char32_t point : value) {
        if (!isNormalisedScalar(point) || !admits(column.charsetRanges, point)) {
            return ScreenError::PatientValueRefused;
        }
    }
    return std::nullopt;
}

}  // namespace

mdux::core::Result<PatientBinding, ScreenError> PatientBinding::create(const ScreenPackage& screen, std::span<const PatientSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        const PatientSlot& slot = slots[index];
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slot.nodeId) {
                return mdux::core::err(ScreenError::DuplicatePatientSlot);
            }
        }
        const CompiledNode* node = screen.find(slot.nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownPatientNode);
        }
        const NodePayload payload = node->payload;
        const auto*       banner  = std::get_if<PatientBannerSpec>(&payload);
        if (banner == nullptr) {
            return mdux::core::err(ScreenError::UnknownPatientNode);
        }
        bool name       = false;
        bool born       = false;
        bool identified = false;
        for (const PatientColumn& column : banner->columns) {
            if (column.field == PatientField::DateOfBirth) {
                born = true;
                if (!slot.dateOfBirth.has_value()) {
                    return mdux::core::err(ScreenError::PatientFieldsDisagree);
                }
                if (!validDate(*slot.dateOfBirth)) {
                    return mdux::core::err(ScreenError::PatientDateInvalid);
                }
                continue;
            }
            const bool isName                    = column.field == PatientField::Name;
            (isName ? name : identified)         = true;
            const std::span<const char32_t> value = isName ? slot.name : slot.identifier;
            if (value.empty()) {
                return mdux::core::err(ScreenError::PatientFieldsDisagree);
            }
            if (const auto refused = patientValueRefusal(column, value); refused.has_value()) {
                return mdux::core::err(*refused);
            }
        }
        // A value for a field the screen does not show would be silently dropped.
        if ((!name && !slot.name.empty()) || (!identified && !slot.identifier.empty()) || (!born && slot.dateOfBirth.has_value())) {
            return mdux::core::err(ScreenError::PatientFieldsDisagree);
        }
    }
    return PatientBinding{screen.id, slots, slotTargets(slots, [](const PatientSlot& slot) noexcept {
                              return slot.nodeId;
                          })};
}

const CompiledNode* lockNode(const ScreenPackage& screen) noexcept {
    for (const CompiledNode& node : screen.nodes) {
        if (std::holds_alternative<ScreenLockSpec>(node.payload)) {
            return &node;
        }
    }
    return nullptr;
}

LockBinding LockBinding::unbound(const ScreenPackage& owner) noexcept {
    return LockBinding{owner.id, {}, lockNode(owner) != nullptr};
}

bool roleRefused(const ScreenPackage& screen, const LockBinding& locks) noexcept {
    return !screen.role.empty() && (locks.role().empty() || locks.role() != screen.role);
}

bool suppressedByLock(const ScreenPackage& screen, const LockBinding& locks) noexcept {
    if (roleRefused(screen, locks) || locks.engaged()) {
        return true;
    }
    const CompiledNode* const node = lockNode(screen);
    return node != nullptr && !locks.opens(screen, node->id);
}

Lockout lockout(const ScreenPackage& owner, const LockBinding& locks) noexcept {
    if (suppressedByLock(owner, locks)) {
        return Lockout{Lockout::Locked, locks.localeKey()};
    }
    return Lockout{lockNode(owner) != nullptr ? Lockout::Open : Lockout::NoLock, locks.localeKey()};
}

bool lockedOut(const ScreenPackage& owner, Lockout state) noexcept {
    return state == Lockout::Locked || (state == Lockout::NoLock && lockNode(owner) != nullptr);
}

std::size_t lockScreenKey(std::string_view screenId) noexcept {
    return std::hash<std::string_view>{}(screenId);
}

mdux::core::Result<LockBinding, ScreenError> LockBinding::create(const ScreenPackage& screen, std::span<const LockSlot> slots) noexcept {
    for (std::size_t index = 0; index < slots.size(); ++index) {
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (slots[earlier].nodeId == slots[index].nodeId) {
                return mdux::core::err(ScreenError::DuplicateLockSlot);
            }
        }
        const CompiledNode* const node = screen.find(slots[index].nodeId);
        if (node == nullptr || !std::holds_alternative<ScreenLockSpec>(node->payload)) {
            return mdux::core::err(ScreenError::UnknownLockNode);
        }
    }
    return LockBinding{screen.id, slots, lockNode(screen) != nullptr};
}

std::string_view describe(ScreenError error) noexcept {
    switch (error) {
        case ScreenError::MalformedColorToken:
            return "a node's colour token is not of the form Theme.Colors.<Token>";
        case ScreenError::UnknownColorToken:
            return "a node names a colour token the governed table does not define";
        case ScreenError::BudgetExhausted:
            return "the frame would exceed a draw budget it is held to";
        case ScreenError::UnknownTextKey:
            return "the bound text package carries no run for a node's text key";
        case ScreenError::MalformedTextRun:
            return "a run's range leaves the bound sidecar, or its bytes are not whole records";
        case ScreenError::RunTooLong:
            return "a run holds more records than this runtime will draw in one node";
        case ScreenError::AtlasMismatch:
            return "the text package was baked against a different font package";
        case ScreenError::SidecarMismatch:
            return "the sidecar is not the one the text package describes";
        case ScreenError::PackageNotApproved:
            return "the screen was not compiled against this text package";
        case ScreenError::TextOverflowsNode:
            return "a run's ink is larger than the node that names it";
        case ScreenError::ImageSidecarMismatch:
            return "the RGBA sidecar is not the one the image package describes";
        case ScreenError::ImageNotApproved:
            return "the screen was not compiled against this image package";
        case ScreenError::UnknownStreamSource:
            return "a signal slot names a stream no SignalTrace on this screen carries";
        case ScreenError::DuplicateStream:
            return "two signal slots name the same stream";
        case ScreenError::MissingSampleRing:
            return "a signal slot names a stream but carries no ring to read samples from";
        case ScreenError::MalformedTraceStyle:
            return "a signal slot's sample range is empty or not finite, or its stroke width is out of range";
        case ScreenError::MalformedSampleRing:
            return "a bound ring's oldest index or live count is not a position in its storage";
        case ScreenError::NonFiniteSample:
            return "a live sample is not a finite number";
        case ScreenError::TraceTooLong:
            return "a bound ring holds more samples than this runtime will expand in one trace";
        case ScreenError::TraceBandTooSmall:
            return "a bound trace's node is too small to hold its stroke";
        case ScreenError::UnknownViewportSource:
            return "a viewport slot names a stream no VulkanViewport on this screen carries";
        case ScreenError::DuplicateViewportSource:
            return "two viewport slots name the same stream";
        case ScreenError::MissingWaterfallGrid:
            return "a viewport slot names a stream but carries no grid to read rows from";
        case ScreenError::MalformedWaterfallGrid:
            return "a bound grid's shape does not describe a position in its own storage";
        case ScreenError::WaterfallTooManyRows:
            return "a bound grid holds more live rows than this runtime will expand in one waterfall";
        case ScreenError::WaterfallTooManyBins:
            return "a bound grid declares more bins per row than this runtime will expand in one waterfall";
        case ScreenError::NonFiniteWaterfallSample:
            return "a live waterfall sample is not a finite number";
        case ScreenError::MalformedWaterfallStyle:
            return "a viewport slot's numeric range is empty, inverted, or not finite";
        case ScreenError::WaterfallBandTooSmall:
            return "a bound waterfall's node is too small to hold one pixel per row or bin";
        case ScreenError::ScreenNotApproved:
            return "the binding was built for a different screen";
        case ScreenError::SlotRetargeted:
            return "a slot names another node or stream than the one its binding was created for";
        case ScreenError::UnknownStateNode:
            return "a state slot names no node on this screen that has a state to show";
        case ScreenError::DuplicateState:
            return "two state slots name the same node";
        case ScreenError::UnknownInteractionState:
            return "an interaction state is not a member of the closed set";
        case ScreenError::UnknownDataQuality:
            return "a data quality is not a member of the closed set";
        case ScreenError::UnknownSweepStream:
            return "a sweep slot names a stream no SweepWaveform on this screen carries";
        case ScreenError::DuplicateSweepSlot:
            return "two sweep slots name one stream";
        case ScreenError::MissingSweepRing:
            return "a sweep slot carries no ring";
        case ScreenError::MalformedSweepSlot:
            return "a sweep slot's period or range places nothing, or states a range a calibrated grid does not take";
        case ScreenError::SweepUnitMismatch:
            return "a sweep slot's samples are not stated in the unit the calibrated grid was compiled for";
        case ScreenError::SweepTimeInvalid:
            return "the injected time cannot be held in microseconds, or a channel is frozen in the future";
        case ScreenError::MalformedSweepRing:
            return "a sweep ring's oldest index or live count is not a position in its storage";
        case ScreenError::TooManySweepSamples:
            return "a sweep ring holds more samples than this runtime expands";
        case ScreenError::NonFiniteSweepSample:
            return "a sweep sample is not a finite number";
        case ScreenError::UnorderedSweepSamples:
            return "a sweep sample is not later than the one before it";
        case ScreenError::UnstatedDataQuality:
            return "this screen requires every bound value to state its data quality, and one states none";
        case ScreenError::SnapshotRequired:
            return "this screen requires a snapshot of its values, and the frame was given none that joined for it";
        case ScreenError::SnapshotChanged:
            return "the bindings of the frame are not the ones its snapshot was joined over";
        case ScreenError::StateNotApplicable:
            return "a state is offered to a node of a kind that cannot show it";
        case ScreenError::StateNodeTooSmall:
            return "a node is too small to hold the mark its state is drawn with";
        case ScreenError::FieldNotLegible:
            return "a text input's ink is the colour of both of the fields it can be drawn on";
        case ScreenError::StateNotLegible:
            return "no mark colour in the theme stands clear of the colours the node is drawn in";
        case ScreenError::UnknownTheme:
            return "the selected theme index is not a member of the screen's closed theme set";
        case ScreenError::UnknownAlarmNode:
            return "an alarm slot names no alarm component on this screen";
        case ScreenError::DuplicateAlarmSlot:
            return "two alarm slots name one node";
        case ScreenError::AlarmPriorityOutOfRange:
            return "an alarm's priority is not a member of the closed set";
        case ScreenError::AlarmMessageOutOfRange:
            return "an alarm's message is not a position in the node's list";
        case ScreenError::AlarmRowsExceeded:
            return "more active alarms than the node has rows";
        case ScreenError::UnknownParameterNode:
            return "a parameter slot names no ParameterTile on this screen";
        case ScreenError::DuplicateParameterSlot:
            return "two parameter slots name one node";
        case ScreenError::ParameterValueOffTemplate:
            return "a parameter's value or limit does not fit its template";
        case ScreenError::ParameterLimitsInverted:
            return "a parameter's low limit is above its high limit";
        case ScreenError::ParameterAlarmOutOfRange:
            return "a parameter's alarm state is not a member of the closed set";
        case ScreenError::ParameterTextUnbound:
            return "a parameter in alarm needs bound text for its label and alarm word";
        case ScreenError::AlarmTextUnbound:
            return "an active alarm needs bound text for its priority word and message";
        case ScreenError::ThemeNotApproved:
            return "the theme packages are not the ones this screen was compiled against";
        case ScreenError::UnknownReadingNode:
            return "a reading slot names no NumericDisplay on this screen";
        case ScreenError::DuplicateReading:
            return "two reading slots name the same node";
        case ScreenError::ReadingRenderingMismatch:
            return "a reading's rendering is not the one its template was compiled with";
        case ScreenError::ParameterRenderingMismatch:
            return "a parameter's rendering is not the one its template was compiled with";
        case ScreenError::MalformedPattern:
            return "a reading slot's rendering is empty or longer than this runtime will draw";
        case ScreenError::ReadingRefused:
            return "a reading could not be drawn from the value and pattern it was given";
        case ScreenError::ReadingOverflowsNode:
            return "a drawn reading's ink is larger than the node that holds it";
        case ScreenError::ReadingUnitMismatch:
            return "a reading's rendering does not write the unit its node declares";
        case ScreenError::UnknownStatusNode:
            return "a status slot names no StatusIndicator or DeviceStatus on this screen";
        case ScreenError::DuplicateStatus:
            return "two status slots name the same node";
        case ScreenError::StateOutOfRange:
            return "a status slot's state is not one this node's states list carries";
        case ScreenError::StatusHasNoTint:
            return "a bound StatusIndicator declares no per-state colour to tell its states apart";
        case ScreenError::UnknownKeyboardNode:
            return "a keyboard view names no keyboard of this screen";
        case ScreenError::KeyboardLocaleMismatch:
            return "a keyboard view's locale is not the bound text's, or a keyboard has no keys for it";
        case ScreenError::UnknownDateNode:
            return "a date slot names no date or time control of this screen";
        case ScreenError::DuplicateDateSlot:
            return "two date slots name the same node";
        case ScreenError::DateValueRefused:
            return "a date or time that does not exist, or outside what the control admits";
        case ScreenError::DateStepRefused:
            return "a step past an end of the range, or to a date that does not exist";
        case ScreenError::DateLocaleMismatch:
            return "the date binding's locale is not the bound text's, or a control has no entry for it";
        case ScreenError::LayoutDirectionMismatch:
            return "a right-to-left text package needs the screen's right-to-left arrangement";
        case ScreenError::KeyboardKeyOutsideFace:
            return "the bound font cannot draw a key's legend inside its key";
        case ScreenError::UnknownTextInputNode:
            return "a text-input slot names no TextInput on this screen";
        case ScreenError::DuplicateTextInput:
            return "two text-input slots name the same node";
        case ScreenError::TextInputNotNormalised:
            return "a text-input value is not in NFC without combining marks";
        case ScreenError::FieldRefused:
            return "a field could not be drawn from the value, caret and length it was given";
        case ScreenError::CharacterOutsideFieldCharset:
            return "a value carries a character the node's own charset does not admit";
        case ScreenError::FieldOverflowsNode:
            return "a drawn field's ink is larger than the node that holds it";
        case ScreenError::UnknownLimitNode:
            return "a limit slot names no LimitEditor on this screen";
        case ScreenError::DuplicateLimitSlot:
            return "two limit slots name the same node";
        case ScreenError::LimitOutOfRange:
            return "a limit lies outside the range of its editor";
        case ScreenError::LimitOffGrid:
            return "a limit is off the step grid of its editor";
        case ScreenError::LimitsNotOrdered:
            return "a low limit is not strictly below its high limit";
        case ScreenError::LimitViewMismatch:
            return "an edit view names no LimitEditor of this screen, or shows what it cannot";
        case ScreenError::UnknownQuantityNode:
            return "a quantity slot names no QuantityInput on this screen";
        case ScreenError::DuplicateQuantitySlot:
            return "two quantity slots name the same node";
        case ScreenError::QuantityOutOfRange:
            return "a bound quantity lies outside the hard range of its node";
        case ScreenError::QuantityViewMismatch:
            return "an entry view names no QuantityInput of this screen, or shows what it cannot";
        case ScreenError::ConfirmViewMismatch:
            return "a confirmation view names no ConfirmAction of this screen that can show it";
        case ScreenError::UnknownLockNode:
            return "a lock slot names no ScreenLock on this screen";
        case ScreenError::DuplicateLockSlot:
            return "two lock slots name the same node";
        case ScreenError::LockViewMismatch:
            return "an unlock view shows a phase this screen's ScreenLock has no gesture for";
        case ScreenError::LockTextUnbound:
            return "a locked ScreenLock has no bound text to say that it is locked or how to unlock it";
        case ScreenError::RegionTextUnbound:
            return "a RegionSelector with a selection has no bound text to name the selected region";
        case ScreenError::RegionNameBlank:
            return "the selected region's name draws nothing, so the selection would go unnamed";
        case ScreenError::RoleNotStated:
            return "a screen compiled for one role was offered to a host that states no role, or another one";
        case ScreenError::UnimplementedEvent:
            return "a pressed CriticalButton names no member of the closed system-event set";
        case ScreenError::UntracedCriticalControl:
            return "a pressed CriticalButton declares no requirement to trace its action to";
        case ScreenError::UnknownChoiceNode:
            return "a choice slot names no choice control on this screen";
        case ScreenError::DuplicateChoice:
            return "two choice slots name the same node";
        case ScreenError::ChoiceOutOfRange:
            return "a choice slot's value is not one this control can take";
        case ScreenError::UntracedControl:
            return "a pressed choice or range control declares no requirement to trace its action to";
        case ScreenError::UnknownScalarNode:
            return "a scalar slot names no scalar indicator on this screen";
        case ScreenError::DuplicateScalar:
            return "two scalar slots name the same node";
        case ScreenError::ScalarOutOfRange:
            return "a scalar value is outside the indicator's range";
        case ScreenError::UnknownTrendNode:
            return "a trend slot names no TrendChart on this screen";
        case ScreenError::DuplicateTrendSlot:
            return "two trend slots name one node";
        case ScreenError::InvalidTrendWindow:
            return "the right edge of a time axis is not an instant and a civil time that can be labelled";
        case ScreenError::TrendSeriesOutOfRange:
            return "samples are offered for a series the trend does not declare";
        case ScreenError::TrendTooManyPoints:
            return "a series holds more samples than the trend declares";
        case ScreenError::UnstatedTrendSample:
            return "a trend sample says neither measured nor missing";
        case ScreenError::NonFiniteTrendSample:
            return "a measured trend sample is not finite";
        case ScreenError::UnorderedTrendSamples:
            return "a trend sample is not later than the one before it";
        case ScreenError::TrendSampleOutsideSpan:
            return "a trend sample is outside the time span";
        case ScreenError::TrendTooManyEvents:
            return "a trend is offered more events than it shows";
        case ScreenError::UnknownTrendMarker:
            return "a trend event names a marker the chart does not declare";
        case ScreenError::UnorderedTrendEvents:
            return "a trend event is earlier than the one before it";
        case ScreenError::DuplicateTrendEvent:
            return "one trend event is given twice";
        case ScreenError::TrendEventOutsideSpan:
            return "a trend event is outside the time span";
        case ScreenError::UnknownDurationNode:
            return "a duration slot names no Timer, Countdown or Stopwatch on this screen";
        case ScreenError::DuplicateDurationSlot:
            return "two duration slots name the same node";
        case ScreenError::DurationMeaningMismatch:
            return "the bound duration does not count what the component shows: elapsed or remaining";
        case ScreenError::UnknownDurationState:
            return "a duration's run state is not stated";
        case ScreenError::DurationStateNotApplicable:
            return "only a Countdown can expire";
        case ScreenError::DurationNegative:
            return "a duration is negative";
        case ScreenError::DurationExpiryMismatch:
            return "a countdown is expired exactly when nothing remains";
        case ScreenError::DurationOverflow:
            return "a duration is longer than its format shows";
        case ScreenError::UnknownPatientNode:
            return "a patient slot names no PatientBanner on this screen";
        case ScreenError::DuplicatePatientSlot:
            return "two patient slots name the same node";
        case ScreenError::PatientFieldsDisagree:
            return "a patient banner's field has no value, or a value is offered for a field it does not show";
        case ScreenError::PatientValueBlank:
            return "a patient name or identifier is blank or has a space at an end";
        case ScreenError::PatientValueTooLong:
            return "a patient name or identifier is longer than its field; it is never cut";
        case ScreenError::PatientValueRefused:
            return "a patient name or identifier holds a character its field cannot show";
        case ScreenError::PatientDateInvalid:
            return "a date of birth is no date of the calendar";
        case ScreenError::UnknownLocale:
            return "a selected locale index is not a member of the screen's approved locale set";
        case ScreenError::LocaleSetMismatch:
            return "the locale packages offered are not the screen's approved set, in the order it lists them";
        case ScreenError::LocalePackageMissing:
            return "a locale of the approved set was offered no font or text package";
        case ScreenError::TooManyLocales:
            return "more locales than the runtime's closed set admits";
        case ScreenError::LocaleMismatch:
            return "the input state names another locale than the one the frame is drawn in";
        case ScreenError::LocaleFontMismatch:
            return "the members of a locale set are not drawn from one font atlas, so a switch would need another renderer";
        case ScreenError::UnknownChartNode:
            return "a chart slot names no chart on this screen";
        case ScreenError::DuplicateChartSeries:
            return "two chart slots name the same series of one node";
        case ScreenError::ChartSeriesOutOfRange:
            return "a chart slot names a series the chart does not declare";
        case ScreenError::ChartTooManyPoints:
            return "a series holds more points than the chart declares";
        case ScreenError::ChartCategoryCountMismatch:
            return "a bar series is not one entry per category";
        case ScreenError::ChartNonFiniteSample:
            return "a chart sample is not finite";
        case ScreenError::ChartAbscissaOutOfRange:
            return "a chart point's x is outside the x axis";
        case ScreenError::ChartAbscissaNotIncreasing:
            return "a line series does not increase along x";
        case ScreenError::UnknownPageNode:
            return "a page slot names no Tabs or Pager on this screen";
        case ScreenError::DuplicatePageSlot:
            return "two page slots name the same node";
        case ScreenError::PageOutOfRange:
            return "a page index is outside the node's pages";
        case ScreenError::PagerAtEnd:
            return "there is no page that way";
        case ScreenError::StepListLength:
            return "a wizard's completed steps are not one per step, or were bound to another node";
        case ScreenError::StepIncomplete:
            return "the current step, or one before it, is not complete";
        case ScreenError::ChecklistLength:
            return "a checklist's items are not one per item, or were bound to another control";
        case ScreenError::UnknownMotionNode:
            return "an active transition names no node with a declared transition, or names one twice";
        case ScreenError::UnknownTableNode:
            return "a table slot names no Table or List on this screen";
        case ScreenError::DuplicateTable:
            return "two table slots name the same node";
        case ScreenError::TableTooManyRows:
            return "a table slot holds more rows than the node's max_rows";
        case ScreenError::TableCellCountMismatch:
            return "a table slot does not hold one cell per column for each row";
        case ScreenError::TableCellOutOfRange:
            return "a cell's index is past its list, or its number does not fit its template";
        case ScreenError::TableRenderingMismatch:
            return "a table slot does not carry one usable rendering per Numeric column";
        case ScreenError::TablePageInvalid:
            return "a first row that is not the start of a page of these rows";
        case ScreenError::TableAtEnd:
            return "a page step past an end of the rows";
        case ScreenError::UnknownRangeNode:
            return "a range slot names no range control on this screen";
        case ScreenError::UnknownSelectionNode:
            return "a selection slot names no selection control on this screen";
        case ScreenError::DuplicateSelection:
            return "two selection slots name the same node";
        case ScreenError::SelectionOutOfRange:
            return "a selection names an option the list does not have, or none where one is needed";
        case ScreenError::SelectionTooMany:
            return "more options are chosen than the control takes";
        case ScreenError::SelectionPageInvalid:
            return "a selection's first row is not the start of a page of its list";
        case ScreenError::SelectionOpenInvalid:
            return "only a Dropdown opens, and only one at a time";
        case ScreenError::SelectionAtEnd:
            return "a page or wheel step past an end of the list";
        case ScreenError::DuplicateRange:
            return "two range slots name the same node";
        case ScreenError::RangeValueOutOfBounds:
            return "a range value is below the control's minimum or above its maximum";
        case ScreenError::RangeValueOffGrid:
            return "a range value is not on the control's step grid";
        case ScreenError::RangeUpperMismatch:
            return "a RangeSlider needs an upper limit and no other control takes one";
        case ScreenError::RangeCrossed:
            return "a RangeSlider's low limit is above its high limit";
        case ScreenError::FontSheetMismatch:
            return "the bound fonts are not the ones the screen's font sheet lists";
        case ScreenError::RunFontMismatch:
            return "a run was positioned against another font than the node draws with";
        case ScreenError::RangeAtEnd:
            return "the value is at the end of a range that does not wrap";
    }
    // Unreachable for a value of the enumeration, and named rather than defaulted so that adding an
    // enumerator without a case here is a warning at this switch instead of a blank string later.
    return "unknown screen error";
}

namespace {

/// A `TraceError` as the screen runtime's caller sees it.
///
/// One-for-one rather than collapsed to a single "the trace was refused", for the reason the two
/// colour-token failures are kept apart: a malformed ring is the producer's defect, a too-long one is
/// a caller asking for more than the cap admits, and a non-finite sample is a driver fault. Sending
/// all three to the same integrator would send two of them to the wrong person.
/// A `ReadingError` as the screen runtime's caller sees it.
///
/// Collapsed to one enumerator, unlike `TraceError`'s mapping, and the asymmetry is deliberate. A
/// trace's failures name different parties - the producer's ring, the integrator's cap, a driver's
/// NaN - and each needs a different person. A reading's are all the same party's: whoever supplied
/// the pattern and the value supplied both, and `ReadingError`'s own `describe()` is what tells them
/// which of the two it was. Minting five screen-level enumerators that all mean "ask the same
/// integrator" would be a wider error surface saying nothing more.
[[nodiscard]] ScreenError asScreenError(mdux::medui::ReadingError error) noexcept {
    if (error == ReadingError::ListRejected) {
        // The one that is not the caller's: the frame ran out of budget, which is what every other
        // path in this file reports as BudgetExhausted and what a caller can act on differently.
        return ScreenError::BudgetExhausted;
    }
    return ScreenError::ReadingRefused;
}

/**
 * @brief Draws one message of the bound locale at `node` (#496, ADR-051).
 *
 * Selection only: the plural form from the baked table, a word's run by its index, digits into slots whose
 * positions the baker fixed. A value a slot does not admit refuses the frame.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordMessage(mdux::draw::DrawList&             list,
                                                                const TextBinding&                text,
                                                                const mdux::text::TextMessage&    message,
                                                                std::span<const std::int64_t>     values,
                                                                const NodeRect&                   node,
                                                                mdux::core::ColorRgba8            colour,
                                                                FrameStats&                       stats) noexcept {
    if (values.size() != message.slots.size()) {
        return mdux::core::err(ScreenError::ReadingRefused);
    }
    if (std::cmp_greater(message.width, node.width) || std::cmp_greater(message.height, node.height)) {
        return mdux::core::err(ScreenError::TextOverflowsNode);
    }
    std::size_t form = 0;
    for (std::size_t index = 0; index < values.size(); ++index) {
        const mdux::text::MessageSlot& slot  = message.slots[index];
        const std::int64_t             value = values[index];
        if (value < 0 || (slot.kind == mdux::text::SlotKind::Variant && std::cmp_greater_equal(value, slot.variants))
            || (slot.kind == mdux::text::SlotKind::Count && std::cmp_greater(value, mdux::text::maxPluralCount))) {
            return mdux::core::err(ScreenError::ReadingRefused);
        }
        if (slot.kind == mdux::text::SlotKind::Count) {
            for (const mdux::text::PluralRange& range : message.selection) {
                if (std::cmp_greater_equal(value, range.first)) {
                    form = range.form;
                }
            }
        }
    }

    const mdux::font::FontPackage& face     = *text.fontAt(0);
    const auto                     format   = numberFormatOf(text);
    const auto                     originX  = static_cast<mdux::core::Px>(node.x);
    const auto                     baseline = static_cast<mdux::core::Px>(node.y) + static_cast<mdux::core::Px>(message.baseline);
    const std::size_t              before   = list.vertices().size();
    for (const mdux::text::MessageSegment& segment : message.forms[form]) {
        const std::size_t index = segment.slot < 0 ? 0 : static_cast<std::size_t>(segment.slot);
        if (segment.slot >= 0 && message.slots[index].kind != mdux::text::SlotKind::Variant) {
            const mdux::text::MessageSlot& slot = message.slots[index];
            if (const auto recorded = recordSlot(list,
                                                 face,
                                                 originX + static_cast<mdux::core::Px>(segment.x),
                                                 baseline,
                                                 slot.pattern,
                                                 values[index],
                                                 slot.kind == mdux::text::SlotKind::Count,
                                                 colour,
                                                 text.windowAt(0),
                                                 format);
                !recorded.has_value()) {
                return mdux::core::err(asScreenError(recorded.error()));
            }
            stats.steps += static_cast<std::uint32_t>(slot.pattern.size());
            continue;
        }
        const std::string_view key     = segment.slot < 0 ? std::string_view{segment.run}
                                                          : std::string_view{segment.variantRuns[static_cast<std::size_t>(values[index])]};
        const auto             records = runFor(text, key);
        if (!records.has_value()) {
            return mdux::core::err(records.error());
        }
        if (const auto recorded = mdux::text::draw::recordRun(list, face, *records, originX, baseline, colour, text.windowAt(0)); !recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        stats.steps += static_cast<std::uint32_t>(records->size() / mdux::text::draw::recordSize);
    }
    if (!readingFitsNode(list, before, node)) {
        return mdux::core::err(ScreenError::ReadingOverflowsNode);
    }
    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
    return {};
}

[[nodiscard]] ScreenError asScreenError(mdux::medui::SweepError error) noexcept {
    switch (error) {
        case SweepError::MalformedRing:
            return ScreenError::MalformedSweepRing;
        case SweepError::TooManySamples:
            return ScreenError::TooManySweepSamples;
        case SweepError::NonFiniteSample:
            return ScreenError::NonFiniteSweepSample;
        case SweepError::UnorderedSamples:
            return ScreenError::UnorderedSweepSamples;
        case SweepError::MalformedScale:
            return ScreenError::MalformedSweepSlot;
        case SweepError::ListRejected:
            return ScreenError::BudgetExhausted;
    }
    return ScreenError::MalformedSweepRing;
}

[[nodiscard]] ScreenError asScreenError(mdux::medui::TraceError error) noexcept {
    switch (error) {
        case TraceError::MalformedRing:
            return ScreenError::MalformedSampleRing;
        case TraceError::TooManySamples:
            return ScreenError::TraceTooLong;
        case TraceError::NonFiniteSample:
            return ScreenError::NonFiniteSample;
        case TraceError::MalformedStyle:
            return ScreenError::MalformedTraceStyle;
        case TraceError::BandTooSmall:
            return ScreenError::TraceBandTooSmall;
        case TraceError::ListRejected:
            return ScreenError::BudgetExhausted;
    }
    // Named rather than defaulted, so a new TraceError is a warning here rather than a frame refused
    // with a reason that names the wrong thing.
    return ScreenError::BudgetExhausted;
}

/// `asScreenError(TraceError)`'s reasoning, unchanged for the waterfall's own five parties: the
/// producer's grid, the integrator's two caps, a driver's NaN, and a malformed style.
[[nodiscard]] ScreenError asScreenError(mdux::medui::WaterfallError error) noexcept {
    switch (error) {
        case WaterfallError::MalformedGrid:
            return ScreenError::MalformedWaterfallGrid;
        case WaterfallError::TooManyRows:
            return ScreenError::WaterfallTooManyRows;
        case WaterfallError::TooManyBins:
            return ScreenError::WaterfallTooManyBins;
        case WaterfallError::NonFiniteSample:
            return ScreenError::NonFiniteWaterfallSample;
        case WaterfallError::MalformedStyle:
            return ScreenError::MalformedWaterfallStyle;
        case WaterfallError::BandTooSmall:
            return ScreenError::WaterfallBandTooSmall;
        case WaterfallError::ListRejected:
            return ScreenError::BudgetExhausted;
    }
    // Named rather than defaulted, so a new WaterfallError is a warning here rather than a frame
    // refused with a reason that names the wrong thing.
    return ScreenError::BudgetExhausted;
}

/**
 * @brief Records a face: an opaque rectangle of `face`, rounded and bordered when `look` says so.
 *
 * The border is `faceBorderToken`, not the ink paired with the face: that ink is chosen for the word against
 * the face and may be the ground itself, which would draw a border nobody could see and leave the face's painted
 * rectangle smaller than its node. It lies inside the
 * node's rectangle (`addBorder()`), so the face's bounds, its hit target and its layout are unchanged.
 * Counts each primitive in `stats.rects`.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordFace(mdux::draw::DrawList&    list,
                                                             const NodeRect&          bounds,
                                                             mdux::core::ColorRgba8   face,
                                                             FaceLook                 look,
                                                             const ThemeBinding&      theme,
                                                             FrameStats&              stats) noexcept {
    const mdux::core::Rect rect = toRect(bounds);
    if (look.radius == 0 && look.stroke == 0) {
        if (const auto recorded = list.addSolidRect(rect, face); !recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    }
    const FaceLook fitted = fittedTo(look, bounds);
    if (const auto recorded = list.addRoundedRect(rect, fitted.radius, face); !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    if (fitted.stroke > 0) {
        const auto border = theme.resolve(faceBorderToken);
        if (!border.has_value()) {
            return mdux::core::err(border.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        if (const auto recorded = list.addBorder(rect, fitted.radius, fitted.stroke, quantise(*border)); !recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
    }
    return {};
}

/**
 * @brief Records a captioned field: the node's whole rectangle as an opaque face of `colour`, with
 *        one run over it in the ink `theme.inkOnFace()` pairs with that face.
 *
 * The composition #259 settled for a bound `StatusIndicator` and #261 reuses for a `Button` and a
 * `CriticalButton`. One spelling rather than two, because the two components differ only in where
 * the tint and the key come from - a state's position in a closed list, or the single token and
 * label key the node carries - and not at all in what is recorded.
 *
 * Until #432 the face was dimmed to `boundFieldCoverage` under a word drawn in the same tint, which
 * is arithmetic that cannot reach 4.5:1 with these hues on a light ground (1.3:1 to 3.2:1 measured).
 * The face is now opaque and the word is ink on it: `Title`, white or `Background`, whichever
 * contrasts most (`inkOn()`, ADR-032). `ColorHash` then sees two colours in the node, the face and a blend of face
 * and ink, which `colorHash()` states as such.
 *
 * `text` may be unbound, which means "no locale joined yet": the face is then drawn with no word,
 * which is #255's rule applied to the one tint the node has. `textKey` is read only when `text` is
 * bound.
 *
 * Everything is measured before anything is recorded, deliberately. A refusal from `runFor()` or
 * `measureInk()` then rolls back a frame that has nothing of this node in it, rather than one
 * carrying a rectangle whose word was refused - and the field's coverage depends on whether a word
 * will cover it, so the measurement has to come first in any case.
 *
 * `look` rounds and borders the face (#524), where `faceLookOf()` says so: a button's.
 * `centred` puts the word in the middle of the face rather than on its start corner (#523): a button's
 * word, where `centresWord()` says so. The ink box is the one measured above, so this is arithmetic.
 *
 * Writes `stats.rects` and `stats.steps` and nothing else: which counter a *node* increments is the
 * caller's, because a bound state and a drawn button are different facts about a frame.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordCaptionedField(mdux::draw::DrawList&       list,
                                                                       const TextBinding&          text,
                                                                       const NodeRect&             bounds,
                                                                       std::string_view            textKey,
                                                                       const std::array<float, 4>& colour,
                                                                       const ThemeBinding&         theme,
                                                                       FrameStats&                 stats,
                                                                       bool                        fromEnd = false,
                                                                       bool                        centred = false,
                                                                       FaceLook                    look    = {}) noexcept {
    std::span<const std::byte> records{};
    InkBox                     ink{};
    if (text.bound()) {
        const auto found = runFor(text, textKey);
        if (!found.has_value()) {
            return mdux::core::err(found.error());
        }
        records = *found;

        const auto measured = measureInk(*text.font(), records);
        if (!measured.has_value()) {
            return mdux::core::err(measured.error());
        }
        ink = *measured;

        // Payload-proportional work, counted per record for the reason the label path gives:
        // `maxGlyphsPerRun` bounds it, and `steps` has to say so.
        stats.steps += static_cast<std::uint32_t>(records.size() / mdux::text::draw::recordSize);

        // The label path's re-measurement, for the label path's reason. #195 proved the widest text
        // this node can carry fits its box in every approved locale; this proves the text actually
        // on screen fits it in the package actually bound.
        // Clear of the face's border, where a button's word has to lie (#524): a word touching it could not
        // be told from it, and `mdux.verify` looks for the word only inside `faceInset()`.
        const mdux::core::Px band = faceInset(look, bounds);
        if (ink.inked
            && (ink.width() > static_cast<mdux::core::Px>(bounds.width) - 2 * band || ink.height() > static_cast<mdux::core::Px>(bounds.height) - 2 * band)) {
            return mdux::core::err(ScreenError::TextOverflowsNode);
        }
    }

    // The face is opaque whether or not a word will cover it: the word is a different colour now, so
    // nothing has to be dimmed for it to be seen.
    const mdux::core::ColorRgba8 fieldColour = quantise(colour);
    if (const auto recorded = recordFace(list, bounds, fieldColour, look, theme, stats); !recorded.has_value()) {
        return recorded;
    }

    if (ink.inked) {
        const auto wordColour = theme.inkOnFace(fieldColour);
        if (!wordColour.has_value()) {
            return mdux::core::err(wordColour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        // The ink box's corner on the face's corner, `measureInk()`'s placement rule and the label
        // path's arithmetic - not a second copy of a decision, the same one - or, for a button, the box
        // centred on the face (#523). `wordCorner()` is shared with `mdux.verify`.
        // A mirrored node's word keeps its distance from the right edge instead (ADR-056).
        const auto corner  = wordCorner(bounds, ink.width(), ink.height(), centred, fromEnd);
        const auto originX = fromEnd ? corner.left + ink.width() - ink.right : corner.left - ink.left;
        const auto originY = corner.top - ink.top;

        const std::size_t verticesBefore = list.vertices().size();
        if (const auto recorded = mdux::text::draw::recordRun(list, *text.font(), records, originX, originY, *wordColour, text.windowAt(0));
            !recorded.has_value()) {
            // The label path's reasoning about this error: every other way `recordRun()` can fail
            // here was already refused above, and the list declining a write is the one a caller can
            // act on.
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
    }
    return {};
}

/// The mark one cell of a choice control shows its value with, in the ink paired with the face. Off
/// and on differ in shape as well as in what is filled, so neither depends on colour.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordChoiceMark(mdux::draw::DrawList&  list,
                                                                   ChoiceKind             kind,
                                                                   const NodeRect&        mark,
                                                                   bool                   on,
                                                                   mdux::core::ColorRgba8 ink,
                                                                   mdux::core::ColorRgba8 face,
                                                                   FrameStats&            stats,
                                                                   bool                   mirrored = false) noexcept {
    constexpr mdux::core::Px thin    = strokeOf("Theme.Stroke.Thin");
    constexpr mdux::core::Px medium  = strokeOf("Theme.Stroke.Medium");
    constexpr mdux::core::Px rounded = radiusOf("Theme.Radius.Small");
    const mdux::core::Rect   box     = toRect(mark);

    const auto lift = [&](mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        ++stats.steps;
        return {};
    };

    switch (kind) {
        case ChoiceKind::Checklist:  // an item is marked as a `Checkbox` is
        case ChoiceKind::Checkbox: {
            const auto outline = lift(list.addBorder(box, rounded, medium, ink));
            if (!outline.has_value() || !on) {
                return outline;
            }
            const auto at = [&](mdux::core::Px x, mdux::core::Px y) noexcept {
                return mdux::draw::Point2F{static_cast<float>(box.x + x), static_cast<float>(box.y + y)};
            };
            return lift(list.addLine(at(3, 8), at(7, 12), 2.0F, ink)).and_then([&] {
                return lift(list.addLine(at(7, 12), at(13, 4), 2.0F, ink));
            });
        }
        case ChoiceKind::RadioGroup: {
            const auto ring = lift(list.addBorder(box, box.height / 2, medium, ink));
            if (!ring.has_value() || !on) {
                return ring;
            }
            return lift(list.addRoundedRect({box.x + 4, box.y + 4, box.width - 8, box.height - 8}, (box.height - 8) / 2, ink));
        }
        case ChoiceKind::Switch: {
            const mdux::core::Px   knob = box.height - 4;
            // A switch is thrown towards the reading end, so the two places exchange when mirrored. A tick
            // or a ring is a symbol and is never reflected.
            const mdux::core::Rect leading{box.x + 2, box.y + 2, knob, knob};
            const mdux::core::Rect trailing{box.right() - 2 - knob, box.y + 2, knob, knob};
            const mdux::core::Rect rest   = mirrored ? trailing : leading;
            const mdux::core::Rect thrown = mirrored ? leading : trailing;
            if (!on) {
                return lift(list.addBorder(box, box.height / 2, medium, ink)).and_then([&] {
                    return lift(list.addRoundedRect(rest, knob / 2, ink));
                });
            }
            return lift(list.addRoundedRect(box, box.height / 2, ink)).and_then([&] {
                return lift(list.addRoundedRect(thrown, knob / 2, face));
            });
        }
        case ChoiceKind::SegmentedControl:
        case ChoiceKind::ToggleButton:
            return lift(on ? list.addRoundedRect(box, rounded, ink) : list.addBorder(box, rounded, thin, ink));
        case ChoiceKind::Unspecified:
            break;
    }
    return mdux::core::err(ScreenError::ChoiceOutOfRange);
}

/// One value and its unit, through the control's one rendering. A negative value is written with its
/// sign in the column the compiler reserved for it.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordRangeValue(mdux::draw::DrawList&          list,
                                                                   const RangeSpec&               spec,
                                                                   const mdux::font::FontPackage& font,
                                                                   const NodeRect&                box,
                                                                   std::int64_t                   value,
                                                                   mdux::core::ColorRgba8         ink,
                                                                   mdux::text::draw::SheetWindow   window,
                                                                   const mdux::text::NumberFormat& format,
                                                                   FrameStats&                     stats) noexcept {
    std::array<char, maxRangePattern> rendering{};
    if (spec.pattern.empty() || spec.pattern.size() > rendering.size()) {
        return mdux::core::err(ScreenError::ReadingOverflowsNode);
    }
    std::ranges::copy(spec.pattern, rendering.begin());
    if (value < 0) {
        rendering[0] = '-';
    }
    const std::size_t before = list.vertices().size();
    if (const auto recorded =
            recordNumeric(list, font, toRect(box), std::string_view{rendering.data(), spec.pattern.size()}, value < 0 ? -value : value, ink, window, format);
        !recorded.has_value()) {
        return mdux::core::err(asScreenError(recorded.error()));
    }
    // The compiler measured this box against the font; measured again against what was drawn.
    if (!readingFitsNode(list, before, box)) {
        return mdux::core::err(ScreenError::ReadingOverflowsNode);
    }
    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
    stats.steps += static_cast<std::uint32_t>(spec.pattern.size());
    return {};
}

/// A rectangle of a scalar component, in one colour; an empty one records nothing.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordSolid(mdux::draw::DrawList& list, const NodeRect& rect, mdux::core::ColorRgba8 colour, FrameStats& stats) noexcept {
    if (rect.width <= 0 || rect.height <= 0) {
        return {};
    }
    if (const auto recorded = list.addSolidRect(toRect(rect), colour); !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    ++stats.steps;
    return {};
}

/// The one-pixel frame every scalar component draws on its own edge, so that what it paints is exactly
/// its rectangle whatever its value.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordScalarFrame(mdux::draw::DrawList& list, const NodeRect& bounds, mdux::core::ColorRgba8 colour, FrameStats& stats) noexcept {
    const std::array<NodeRect, 4> edges{
        NodeRect{                   .x = bounds.x,                     .y = bounds.y, .width = bounds.width,                 .height = 1},
        NodeRect{                   .x = bounds.x, .y = bounds.y + bounds.height - 1, .width = bounds.width,                 .height = 1},
        NodeRect{                   .x = bounds.x,                 .y = bounds.y + 1,            .width = 1, .height = bounds.height - 2},
        NodeRect{.x = bounds.x + bounds.width - 1,                 .y = bounds.y + 1,            .width = 1, .height = bounds.height - 2}
    };
    for (const NodeRect& edge : edges) {
        if (const auto drawn = recordSolid(list, edge, colour, stats); !drawn.has_value()) {
            return drawn;
        }
    }
    return {};
}

[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordArcBand(mdux::draw::DrawList&  list,
                                                                const ScalarCircle&    circle,
                                                                std::int32_t           radius,
                                                                std::int32_t           thickness,
                                                                std::int64_t           from,
                                                                std::int64_t           to,
                                                                mdux::core::ColorRgba8 colour,
                                                                FrameStats&            stats) noexcept {
    if (to <= from) {
        return {};
    }
    if (const auto recorded = list.addArc({static_cast<float>(circle.x), static_cast<float>(circle.y)},
                                          static_cast<float>(radius),
                                          static_cast<float>(thickness),
                                          static_cast<float>(from) / 1000.0F,
                                          static_cast<float>(to - from) / 1000.0F,
                                          colour);
        !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    ++stats.steps;
    return {};
}

/// A stroke along a radius, from `inner` to `outer` pixels out.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordSpoke(mdux::draw::DrawList&  list,
                                                              const ScalarCircle&    circle,
                                                              std::int32_t           inner,
                                                              std::int32_t           outer,
                                                              std::int64_t           angle,
                                                              float                  width,
                                                              mdux::core::ColorRgba8 colour,
                                                              FrameStats&            stats) noexcept {
    const auto [fromX, fromY] = polarPoint(circle.x, circle.y, inner, angle);
    const auto [toX, toY]     = polarPoint(circle.x, circle.y, outer, angle);
    if (const auto recorded = list.addLine({static_cast<float>(fromX), static_cast<float>(fromY)}, {static_cast<float>(toX), static_cast<float>(toY)}, width, colour);
        !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    ++stats.steps;
    return {};
}

/**
 * @brief A `ProgressBar`, `Bar` or `ArcGauge` (#490): frame, zone bands with a boundary stroke at each
 *        limit, and, with a value, the fill and the marker at it.
 *
 * The zones are told apart by where they are and by the strokes at their limits, never by tint alone,
 * and the fill keeps the node's own colour whatever zone the value is in (ADR-045).
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordScalar(mdux::draw::DrawList&  list,
                                                               const ScalarSpec&      spec,
                                                               const NodeRect&        bounds,
                                                               const ScalarSlot*      slot,
                                                               const ThemeBinding&    theme,
                                                               mdux::core::ColorRgba8 colour,
                                                               FrameStats&            stats) noexcept {
    if (const auto framed = recordScalarFrame(list, bounds, colour, stats); !framed.has_value()) {
        return framed;
    }
    const bool         arc    = spec.kind == ScalarKind::ArcGauge;
    const ScalarCircle circle = scalarCircle(bounds);
    const auto         angle  = [&spec](std::int64_t value) noexcept {
        return sweepAngleAt(spec.minimum, spec.maximum, spec.startAngle, spec.sweepAngle, value);
    };
    if (arc) {
        if (const auto drawn = recordArcBand(list, circle, circle.radius, 1, angle(spec.minimum), angle(spec.maximum), colour, stats); !drawn.has_value()) {
            return drawn;
        }
    }
    for (std::size_t index = 0; index < spec.zones.size(); ++index) {
        const ScaleZone& zone = spec.zones[index];
        const auto       tint = theme.resolve(zone.colorToken);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        if (arc) {
            if (const auto drawn = recordArcBand(list, circle, circle.radius - 2, scalarBand, angle(zone.low), angle(zone.high), quantise(*tint), stats);
                !drawn.has_value()) {
                return drawn;
            }
            for (const std::int64_t limit : {zone.low, zone.high}) {
                if (const auto drawn = recordSpoke(list, circle, circle.radius - 2 - scalarBand, circle.radius, angle(limit), 1.0F, colour, stats);
                    !drawn.has_value()) {
                    return drawn;
                }
            }
            continue;
        }
        const NodeRect band = scalarZoneRect(spec, bounds, index);
        if (const auto drawn = recordSolid(list, band, quantise(*tint), stats); !drawn.has_value()) {
            return drawn;
        }
        const bool upward = spec.orientation == Orientation::Vertical;
        // The strokes at the two limits, one pixel into the gap beside the track so that they show.
        for (const bool high : {false, true}) {
            NodeRect stroke = band;
            if (upward) {
                stroke.x      -= 1;
                stroke.width  += 1;
                stroke.y      = high ? band.y : band.y + band.height - 1;
                stroke.height = 1;
            } else {
                stroke.y      -= 1;
                stroke.height += 1;
                stroke.x      = high ? band.x + band.width - 1 : band.x;
                stroke.width  = 1;
            }
            if (const auto drawn = recordSolid(list, stroke, colour, stats); !drawn.has_value()) {
                return drawn;
            }
        }
    }
    if (slot == nullptr) {
        return {};
    }
    if (!arc) {
        if (const auto drawn = recordSolid(list, scalarFill(spec, bounds, slot->value), colour, stats); !drawn.has_value()) {
            return drawn;
        }
        return recordSolid(list, scalarMarkerRect(spec, bounds, slot->value), colour, stats);
    }
    const std::int32_t outer     = circle.radius - 3 - scalarBand;
    const std::int32_t thickness = circle.radius / 4;
    if (const auto drawn = recordArcBand(list, circle, outer, thickness, angle(spec.minimum), angle(slot->value), colour, stats); !drawn.has_value()) {
        return drawn;
    }
    return recordSpoke(list, circle, outer - thickness, circle.radius, angle(slot->value), static_cast<float>(scalarMarker), colour, stats);
}

/**
 * @brief A `Scale` (#490): the ticks and numbers the compiler placed, an axis through them and the zones.
 *
 * Without a font the numbers are not drawn, as no text is.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordScale(mdux::draw::DrawList&          list,
                                                              const ScaleSpec&               spec,
                                                              const NodeRect&                bounds,
                                                              const ThemeBinding&            theme,
                                                              mdux::core::ColorRgba8         colour,
                                                              const mdux::font::FontPackage* font,
                                                              mdux::text::draw::SheetWindow   window,
                                                              const mdux::text::NumberFormat& format,
                                                              FrameStats&                     stats) noexcept {
    if (const auto framed = recordScalarFrame(list, bounds, colour, stats); !framed.has_value()) {
        return framed;
    }
    if (spec.ticks.empty()) {
        return {};
    }
    const bool         radial = spec.shape == ScaleShape::Radial;
    const bool         upward = spec.orientation == Orientation::Vertical;
    const ScalarCircle circle = scalarCircle(bounds);
    const auto         angle  = [&spec](std::int64_t value) noexcept {
        return sweepAngleAt(spec.minimum, spec.maximum, spec.startAngle, spec.sweepAngle, value);
    };
    for (const ScaleZone& zone : spec.zones) {
        const auto tint = theme.resolve(zone.colorToken);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        if (radial) {
            if (const auto drawn = recordArcBand(list, circle, circle.radius, scalarBand, angle(zone.low), angle(zone.high), quantise(*tint), stats);
                !drawn.has_value()) {
                return drawn;
            }
            for (const std::int64_t limit : {zone.low, zone.high}) {
                if (const auto drawn = recordSpoke(list, circle, circle.radius - scalarBand - 2, circle.radius, angle(limit), 1.0F, colour, stats);
                    !drawn.has_value()) {
                    return drawn;
                }
            }
            continue;
        }
        const std::int32_t low  = scalePosition(spec, bounds, zone.low);
        const std::int32_t high = scalePosition(spec, bounds, zone.high);
        const NodeRect     band = upward ? NodeRect{.x = bounds.x + scalarFrame, .y = high, .width = scalarBand, .height = low - high}
                                         : NodeRect{.x = low, .y = bounds.y + scalarFrame, .width = high - low, .height = scalarBand};
        if (const auto drawn = recordSolid(list, band, quantise(*tint), stats); !drawn.has_value()) {
            return drawn;
        }
        for (const std::int32_t at : {low, high}) {
            const NodeRect stroke = upward ? NodeRect{.x = band.x, .y = at, .width = scalarBand + 1, .height = 1}
                                           : NodeRect{.x = at, .y = band.y, .width = 1, .height = scalarBand + 1};
            if (const auto drawn = recordSolid(list, stroke, colour, stats); !drawn.has_value()) {
                return drawn;
            }
        }
    }
    const ScaleTick& first = spec.ticks.front();
    const ScaleTick& last  = spec.ticks.back();
    if (radial) {
        if (const auto drawn = recordArcBand(list, circle, circle.radius - scalarBand - 2, 1, angle(spec.minimum), angle(spec.maximum), colour, stats);
            !drawn.has_value()) {
            return drawn;
        }
    } else {
        const NodeRect axis = upward ? NodeRect{.x = first.x0, .y = last.y0, .width = 1, .height = first.y0 - last.y0 + 1}
                                     : NodeRect{.x = first.x0, .y = first.y0, .width = last.x0 - first.x0 + 1, .height = 1};
        if (const auto drawn = recordSolid(list, axis, colour, stats); !drawn.has_value()) {
            return drawn;
        }
    }
    for (const ScaleTick& tick : spec.ticks) {
        if (radial) {
            if (const auto recorded = list.addLine({static_cast<float>(tick.x0), static_cast<float>(tick.y0)},
                                                   {static_cast<float>(tick.x1), static_cast<float>(tick.y1)},
                                                   tick.major ? 2.0F : 1.0F,
                                                   colour);
                !recorded.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        } else {
            const NodeRect line = upward ? NodeRect{.x = tick.x0, .y = tick.y0, .width = tick.x1 - tick.x0, .height = 1}
                                         : NodeRect{.x = tick.x0, .y = tick.y0, .width = 1, .height = tick.y1 - tick.y0};
            if (const auto drawn = recordSolid(list, line, colour, stats); !drawn.has_value()) {
                return drawn;
            }
        }
        if (tick.pattern.empty() || font == nullptr) {
            continue;
        }
        const std::size_t before = list.vertices().size();
        if (const auto recorded = recordNumeric(list, *font, toRect(tick.label), tick.pattern, tick.value < 0 ? -tick.value : tick.value, colour, window, format);
            !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        if (!readingFitsNode(list, before, tick.label)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
        stats.steps += static_cast<std::uint32_t>(tick.pattern.size());
    }
    return {};
}

/**
 * @brief A chart (#491): frame, gridlines, axes with their tick marks and numbers, a `BarChart`'s
 *        category faces, and the bound series.
 *
 * Nothing is plotted without a font: data against an unnumbered axis reads against any scale. Series
 * are told apart by marker or bar pattern as well as by colour, and a gap breaks the line.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordChart(mdux::draw::DrawList&         list,
                                                              const ChartSpec&              spec,
                                                              const CompiledNode&           node,
                                                              const ChartBinding&           charts,
                                                              const TextBinding&            text,
                                                              const ThemeBinding&           theme,
                                                              const std::array<float, 4>&   axis,
                                                              FrameStats&                   stats) noexcept {
    const NodeRect               bounds = node.bounds;
    const NodeRect               plot   = spec.plot;
    const mdux::core::ColorRgba8 colour = quantise(axis);
    if (const auto framed = recordScalarFrame(list, bounds, colour, stats); !framed.has_value()) {
        return framed;
    }
    const auto solid = [&list, &stats](NodeRect rect, mdux::core::ColorRgba8 tint) noexcept {
        return recordSolid(list, rect, tint, stats);
    };
    const std::int32_t baseRow    = plot.y + plot.height;  // the x axis, just under the plot
    const std::int32_t axisColumn = plot.x - 1;            // the y axis, just left of it

    if (spec.grid != ChartGrid::None) {
        const bool             minor      = spec.grid == ChartGrid::MajorMinor;
        mdux::core::ColorRgba8 gridColour = colour;
        gridColour.a                      = chartGridAlpha;
        for (std::size_t index = 0; index < spec.yTicks.size(); ++index) {
            const std::int32_t at = spec.yTicks[index].position;
            if (const auto drawn = solid({.x = plot.x, .y = at, .width = plot.width, .height = 1}, gridColour); !drawn.has_value()) {
                return drawn;
            }
            for (std::int32_t x = plot.x; minor && index + 1 < spec.yTicks.size() && x < plot.x + plot.width; x += 2 * chartDash) {
                const std::int32_t width = std::min(chartDash, plot.x + plot.width - x);
                if (const auto drawn = solid({.x = x, .y = (at + spec.yTicks[index + 1].position) / 2, .width = width, .height = 1}, gridColour); !drawn.has_value()) {
                    return drawn;
                }
            }
        }
        for (std::size_t index = 0; index < spec.xTicks.size(); ++index) {
            const std::int32_t at = spec.xTicks[index].position;
            if (const auto drawn = solid({.x = at, .y = plot.y, .width = 1, .height = plot.height}, gridColour); !drawn.has_value()) {
                return drawn;
            }
            for (std::int32_t y = plot.y; minor && index + 1 < spec.xTicks.size() && y < plot.y + plot.height; y += 2 * chartDash) {
                const std::int32_t height = std::min(chartDash, plot.y + plot.height - y);
                if (const auto drawn = solid({.x = (at + spec.xTicks[index + 1].position) / 2, .y = y, .width = 1, .height = height}, gridColour); !drawn.has_value()) {
                    return drawn;
                }
            }
        }
    }

    if (const auto drawn = solid({.x = axisColumn, .y = plot.y, .width = 1, .height = plot.height + 1}, colour); !drawn.has_value()) {
        return drawn;
    }
    if (const auto drawn = solid({.x = plot.x, .y = baseRow, .width = plot.width, .height = 1}, colour); !drawn.has_value()) {
        return drawn;
    }

    const auto number = [&](const ChartTick& tick) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!text.bound()) {
            return {};
        }
        const std::size_t before = list.vertices().size();
        if (const auto recorded = recordNumeric(list, *text.font(), toRect(tick.label), tick.pattern, tick.value < 0 ? -tick.value : tick.value, colour,
                                                text.windowAt(0), numberFormatOf(text));
            !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        if (!readingFitsNode(list, before, tick.label)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
        stats.steps += static_cast<std::uint32_t>(tick.pattern.size());
        return {};
    };
    for (const ChartTick& tick : spec.yTicks) {
        if (const auto drawn = solid({.x = axisColumn - 4, .y = tick.position, .width = 4, .height = 1}, colour); !drawn.has_value()) {
            return drawn;
        }
        if (const auto written = number(tick); !written.has_value()) {
            return written;
        }
    }
    for (const ChartTick& tick : spec.xTicks) {
        if (const auto drawn = solid({.x = tick.position, .y = baseRow + 1, .width = 1, .height = 4}, colour); !drawn.has_value()) {
            return drawn;
        }
        // A `TrendChart`'s x ticks are times, written by `recordTrend()` from the bound window.
        if (spec.kind == ChartKind::TrendChart) {
            continue;
        }
        if (const auto written = number(tick); !written.has_value()) {
            return written;
        }
    }
    for (std::size_t category = 0; category < spec.categoryKeys.size(); ++category) {
        if (const auto drawn = recordCaptionedField(list, text, chartCategoryFace(spec, category), spec.categoryKeys[category], axis, theme, stats);
            !drawn.has_value()) {
            return drawn;
        }
    }
    if (!text.bound() || spec.kind == ChartKind::TrendChart) {
        return {};
    }

    const auto tintOf = [&theme](std::string_view token) noexcept -> mdux::core::Result<mdux::core::ColorRgba8, ScreenError> {
        const auto resolved = theme.resolve(token);
        if (!resolved.has_value()) {
            return mdux::core::err(resolved.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        return quantise(*resolved);
    };
    // The lines of every series first, so that no line crosses a marker.
    for (std::size_t series = 0; spec.kind == ChartKind::LineChart && series < spec.series; ++series) {
        const ChartSlot* slot = charts.find(node.id, series);
        const auto       tint = tintOf(spec.colorTokens[series]);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error());
        }
        for (std::size_t index = 1; slot != nullptr && index < slot->points.size(); ++index) {
            const ChartPoint& from = slot->points[index - 1];
            const ChartPoint& to   = slot->points[index];
            if (!from.present || !to.present) {
                continue;
            }
            const mdux::draw::Point2F start{static_cast<float>(chartColumn(spec, static_cast<double>(from.x))) + 0.5F, static_cast<float>(chartRow(spec, static_cast<double>(from.y))) + 0.5F};
            const mdux::draw::Point2F end{static_cast<float>(chartColumn(spec, static_cast<double>(to.x))) + 0.5F, static_cast<float>(chartRow(spec, static_cast<double>(to.y))) + 0.5F};
            if (start.x == end.x && start.y == end.y) {
                continue;
            }
            if (const auto recorded = list.addLine(start, end, 1.0F, *tint); !recorded.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        }
    }
    for (std::size_t series = 0; series < spec.series; ++series) {
        const ChartSlot* slot = charts.find(node.id, series);
        if (slot == nullptr) {
            continue;
        }
        const auto tint = tintOf(spec.colorTokens[series]);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error());
        }
        for (std::size_t index = 0; index < slot->points.size(); ++index) {
            const ChartPoint& point = slot->points[index];
            if (!point.present) {
                continue;
            }
            const ChartShape shape = spec.kind == ChartKind::BarChart ? chartBarShape(series, chartBar(spec, index, series, static_cast<double>(point.y)))
                                                                      : chartMarker(series, chartColumn(spec, static_cast<double>(point.x)), chartRow(spec, static_cast<double>(point.y)));
            for (std::size_t part = 0; part < shape.count; ++part) {
                if (const auto drawn = solid(shape.parts[part], *tint); !drawn.has_value()) {
                    return drawn;
                }
            }
        }
        ++stats.charts;
    }
    return {};
}

/// An `ActivityIndicator`'s face: three quarters of a ring (ADR-045), turned by `from` thousandths of a degree (#531).
[[nodiscard]] mdux::core::ResultVoid<ScreenError>
recordActivity(mdux::draw::DrawList& list, const NodeRect& bounds, mdux::core::ColorRgba8 colour, std::int64_t from, FrameStats& stats) noexcept {
    if (const auto framed = recordScalarFrame(list, bounds, colour, stats); !framed.has_value()) {
        return framed;
    }
    const ScalarCircle circle = scalarCircle(bounds);
    return recordArcBand(list, circle, circle.radius - 2, circle.radius / 4, from, from + 270'000, colour, stats);
}

/// A 16 px chevron pointing up, down, left or right, in two strokes.
enum class Chevron : std::uint8_t { Up, Down, Left, Right };

[[nodiscard]] mdux::core::ResultVoid<ScreenError>
recordChevron(mdux::draw::DrawList& list, std::int32_t centreX, std::int32_t centreY, Chevron points, mdux::core::ColorRgba8 ink, FrameStats& stats) noexcept {
    const bool         vertical = points == Chevron::Up || points == Chevron::Down;
    const std::int32_t tip      = points == Chevron::Up || points == Chevron::Left ? -3 : 3;
    const auto         at       = [&](std::int32_t across, std::int32_t along) noexcept {
        return vertical ? mdux::draw::Point2F{static_cast<float>(centreX + across), static_cast<float>(centreY + along)}
                                      : mdux::draw::Point2F{static_cast<float>(centreX + along), static_cast<float>(centreY + across)};
    };
    for (const std::int32_t side : {-6, 6}) {
        if (const auto drawn = list.addLine(at(side, -tip), at(0, tip), 2.0F, ink); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        ++stats.steps;
    }
    return {};
}

/// The paging or step buttons of a selection control. A button with nowhere to go keeps its chevron and
/// loses its outline, as a spent `Stepper` button does.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordSelectionButtons(mdux::draw::DrawList&  list,
                                                                         const SelectionSpec&   spec,
                                                                         NodeRect               bounds,
                                                                         const SelectionSlot&   view,
                                                                         mdux::core::ColorRgba8 ink,
                                                                         FrameStats&            stats,
                                                                         bool                   mirrored) noexcept {
    const bool     wheel  = spec.kind == SelectionKind::WheelPicker;
    const NodeRect within = spec.kind == SelectionKind::Dropdown ? spec.popup : bounds;
    for (const bool forward : {false, true}) {
        const NodeRect area  = facing(mirrored, selectionButton(spec, bounds, forward), within);
        const bool     spent = wheel ? !selectionStepped(spec, view.selected, forward).has_value() : !selectionPage(spec, view.first, forward).has_value();
        if (!spent) {
            if (const auto outline = list.addBorder({area.x + 2, area.y + 2, area.width - 4, area.height - 4}, 4, 2, ink); !outline.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        }
        const Chevron points = wheel ? (forward ? Chevron::Down : Chevron::Up) : (forward != mirrored ? Chevron::Right : Chevron::Left);
        if (const auto drawn = recordChevron(list, area.x + area.width / 2, area.y + area.height / 2, points, ink, stats); !drawn.has_value()) {
            return drawn;
        }
    }
    return {};
}

/// The rows of a selection control: each option's word and, where a value is known, the mark that says
/// whether it is chosen. A wheel's centre row is framed whether or not anything is chosen.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordSelectionRows(mdux::draw::DrawList&       list,
                                                                      const SelectionSpec&        spec,
                                                                      NodeRect                    bounds,
                                                                      const SelectionSlot&        view,
                                                                      const TextBinding&          text,
                                                                      const std::array<float, 4>& colour,
                                                                      mdux::core::ColorRgba8      ink,
                                                                      const ThemeBinding&         theme,
                                                                      FrameStats&                 stats,
                                                                      bool                        mirrored) noexcept {
    const bool       wheel = spec.kind == SelectionKind::WheelPicker;
    const ChoiceKind mark  = spec.mode == SelectionMode::Multiple ? ChoiceKind::Checkbox : ChoiceKind::RadioGroup;
    for (std::size_t row = 0; row < spec.visibleRows; ++row) {
        const NodeRect area    = selectionRow(spec, bounds, row);
        const bool     centred = wheel && row == spec.visibleRows / 2U;
        if (centred) {
            if (const auto frame = list.addBorder(toRect(area), 4, 2, ink); !frame.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        }
        const auto option = selectionRowOption(spec, view, row);
        if (!option.has_value()) {
            continue;
        }
        if (view.selected.has_value() && (!wheel || centred)) {
            const bool on = ((*view.selected >> *option) & 1U) != 0;
            if (const auto marked = recordChoiceMark(list, mark, facing(mirrored, choiceMark(mark, area), area), on, ink, quantise(colour), stats);
                !marked.has_value()) {
                return marked;
            }
        }
        if (text.bound()) {
            if (const auto captioned =
                    recordCaptionedField(list, text, facing(mirrored, selectionLabel(area, false), area), spec.keys[*option], colour, theme, stats, mirrored);
                !captioned.has_value()) {
                return captioned;
            }
        }
    }
    return {};
}

/// A selection control as its node shows it: an `OptionList`'s page, a wheel, or a closed `Dropdown`
/// face with the chosen word and its chevron.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordSelection(mdux::draw::DrawList& list,
                                                                  const SelectionSpec&  spec,
                                                                  NodeRect              bounds,
                                                                  const SelectionSlot&  view,
                                                                  const TextBinding&    text,
                                                                  const ThemeBinding&   theme,
                                                                  FrameStats&           stats,
                                                                  bool                  mirrored) noexcept {
    const auto colour = theme.resolve(spec.colorToken);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face = quantise(*colour);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    if (const auto recorded = list.addSolidRect(toRect(bounds), face); !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;

    if (spec.kind == SelectionKind::Dropdown) {
        if (view.selected.has_value() && *view.selected != 0 && text.bound()) {
            const auto chosen = static_cast<std::size_t>(std::countr_zero(*view.selected));
            if (chosen >= spec.keys.size()) {
                return mdux::core::err(ScreenError::SelectionOutOfRange);
            }
            if (const auto captioned =
                    recordCaptionedField(list, text, facing(mirrored, selectionLabel(bounds, true), bounds), spec.keys[chosen], *colour, theme, stats, mirrored);
                !captioned.has_value()) {
                return captioned;
            }
        }
        return recordChevron(list,
                             mirrored ? bounds.x + choiceInset + choiceMarkExtent / 2 : bounds.x + bounds.width - choiceInset - choiceMarkExtent / 2,
                             bounds.y + bounds.height / 2,
                             view.open ? Chevron::Up : Chevron::Down,
                             *ink,
                             stats);
    }
    if (const auto rows = recordSelectionRows(list, spec, bounds, view, text, *colour, *ink, theme, stats, mirrored); !rows.has_value()) {
        return rows;
    }
    if (spec.kind == SelectionKind::WheelPicker || selectionPaged(spec)) {
        return recordSelectionButtons(list, spec, bounds, view, *ink, stats, mirrored);
    }
    return {};
}

/// An open `Dropdown`'s list: its own face, framed so it reads as lying over what is behind it.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordPopup(mdux::draw::DrawList& list,
                                                              const SelectionSpec&  spec,
                                                              NodeRect              bounds,
                                                              const SelectionSlot&  view,
                                                              const TextBinding&    text,
                                                              const ThemeBinding&   theme,
                                                              FrameStats&           stats,
                                                              bool                  mirrored) noexcept {
    const auto colour = theme.resolve(spec.colorToken);
    if (!colour.has_value()) {
        return mdux::core::err(ScreenError::UnknownColorToken);
    }
    const auto ink = theme.inkOnFace(quantise(*colour));
    if (!ink.has_value()) {
        return mdux::core::err(ScreenError::UnknownColorToken);
    }
    if (const auto recorded = list.addSolidRect(toRect(spec.popup), quantise(*colour)); !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    if (const auto rows = recordSelectionRows(list, spec, bounds, view, text, *colour, *ink, theme, stats, mirrored); !rows.has_value()) {
        return rows;
    }
    if (selectionPaged(spec)) {
        if (const auto buttons = recordSelectionButtons(list, spec, bounds, view, *ink, stats, mirrored); !buttons.has_value()) {
            return buttons;
        }
    }
    // The frame last, so no row's field covers it.
    if (const auto frame = list.addBorder(toRect(spec.popup), 0, 2, *ink); !frame.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    ++stats.steps;
    return {};
}

/// The parts of a range control over its face. `slot` and `font` are both null where no value is shown.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordRange(mdux::draw::DrawList&          list,
                                                              const RangeSpec&               spec,
                                                              const NodeRect&                bounds,
                                                              const RangeSlot*               slot,
                                                              const mdux::font::FontPackage* font,
                                                              mdux::core::ColorRgba8         ink,
                                                              mdux::text::draw::SheetWindow   window,
                                                              const mdux::text::NumberFormat& format,
                                                              FrameStats&                     stats) noexcept {
    constexpr mdux::core::Px medium  = strokeOf("Theme.Stroke.Medium");
    constexpr mdux::core::Px rounded = radiusOf("Theme.Radius.Medium");
    constexpr std::int32_t   rail    = 4;
    const auto               lift    = [&](mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        ++stats.steps;
        return {};
    };

    if (spec.kind == RangeKind::Stepper) {
        for (std::size_t part = 0; part < 2; ++part) {
            const NodeRect         area = rangePart(spec, bounds, part);
            const mdux::core::Rect button{area.x + rangeInset, area.y + rangeInset, area.width - 2 * rangeInset, area.height - 2 * rangeInset};
            const std::int32_t     middle = button.x + button.width / 2;
            const std::int32_t     centre = button.y + button.height / 2;
            // A button with nowhere to go keeps its sign and loses its outline.
            const bool spent = slot != nullptr && spec.wrap == WrapPolicy::Stop && slot->value == (part == 0 ? spec.minimum : spec.maximum);
            if (!spent) {
                if (const auto outline = lift(list.addBorder(button, rounded, medium, ink)); !outline.has_value()) {
                    return outline;
                }
            }
            if (const auto bar = lift(list.addSolidRect({middle - 6, centre - 1, 12, 2}, ink)); !bar.has_value()) {
                return bar;
            }
            if (part == 1) {
                // Two arms rather than a bar across the first, so no pixel is blended twice.
                for (const std::int32_t top : {centre - 6, centre + 1}) {
                    if (const auto arm = lift(list.addSolidRect({middle - 1, top, 2, 5}, ink)); !arm.has_value()) {
                        return arm;
                    }
                }
            }
        }
        if (slot != nullptr && font != nullptr) {
            return recordRangeValue(list, spec, *font, rangeReadout(spec, bounds, 0), slot->value, ink, window, format, stats);
        }
        return {};
    }

    for (std::size_t part = 0; part < rangeParts(spec.kind); ++part) {
        const NodeRect track = rangeTrack(spec, bounds, part);
        const auto     line  = spec.orientation == Orientation::Vertical
                                   ? mdux::core::Rect{track.x + (track.width - rail) / 2, track.y, rail, track.height}
                                   : mdux::core::Rect{track.x, track.y + (track.height - rail) / 2, track.width, rail};
        if (const auto drawn = lift(list.addSolidRect(line, ink)); !drawn.has_value()) {
            return drawn;
        }
        if (slot == nullptr || font == nullptr) {
            continue;
        }
        const std::int64_t value = part == 0 ? slot->value : slot->upper.value_or(slot->value);
        const NodeRect     thumb = rangeThumb(spec, bounds, part, (value - spec.minimum) / spec.step);
        if (const auto drawn = lift(list.addRoundedRect(toRect(thumb), rounded, ink)); !drawn.has_value()) {
            return drawn;
        }
        if (const auto written = recordRangeValue(list, spec, *font, rangeReadout(spec, bounds, part), value, ink, window, format, stats); !written.has_value()) {
            return written;
        }
    }
    return {};
}

}  // namespace

namespace {

/// The open list, unless it belongs to a page that is not shown or lies beneath an open drawer, where it is
/// neither drawn nor pressed.
[[nodiscard]] const SelectionSlot* shownList(const ScreenPackage& screen, const SelectionBinding& selections, const PageBinding& pages) noexcept {
    const SelectionSlot* open = selections.open();
    const CompiledNode*  node = open == nullptr ? nullptr : screen.find(open->nodeId);
    if (node != nullptr && (!nodeShown(screen, *node, pages) || openDrawer(screen, pages) != nullptr)) {
        return nullptr;
    }
    return open;
}

/// Whether an open drawer takes `node`'s input: everything outside it, except a critical control (ADR-072).
[[nodiscard]] bool beneathDrawer(const ScreenPackage& screen, const CompiledNode& node, const PageBinding& pages) noexcept {
    const NodePayload payload = node.payload;
    return !node.page.inDrawer() && !isCriticalControl(payload) && openDrawer(screen, pages) != nullptr;
}

/// What closing an open drawer asks of the host: a press outside it, or `Cancel` from the keyboard.
[[nodiscard]] PressAction drawerClose(const CompiledNode& drawer) noexcept {
    const NodePayload payload = drawer.payload;
    const auto*       spec    = std::get_if<DrawerSpec>(&payload);
    return PressAction{.nodeId      = drawer.id,
                       .requirement = spec == nullptr ? std::string_view{} : spec->requirement,
                       .source      = spec == nullptr ? std::string_view{} : spec->source,
                       .event       = std::nullopt,
                       .option      = 0,
                       .command     = SelectionCommand::Cancel};
}

/// A baked word over `area`, in `colour`, with nothing under it: centred, or from the reading edge.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordWord(mdux::draw::DrawList&  list,
                                                             const TextBinding&     text,
                                                             const NodeRect&        area,
                                                             std::string_view       textKey,
                                                             mdux::core::ColorRgba8 colour,
                                                             FrameStats&            stats,
                                                             bool                   fromEnd,
                                                             bool                   centred) noexcept {
    const auto records = runFor(text, textKey);
    if (!records.has_value()) {
        return mdux::core::err(records.error());
    }
    const auto ink = measureInk(*text.font(), *records);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error());
    }
    stats.steps += static_cast<std::uint32_t>(records->size() / mdux::text::draw::recordSize);
    if (!ink->inked) {
        return {};
    }
    if (ink->width() > static_cast<mdux::core::Px>(area.width) || ink->height() > static_cast<mdux::core::Px>(area.height)) {
        return mdux::core::err(ScreenError::TextOverflowsNode);
    }
    const auto        corner         = wordCorner(area, ink->width(), ink->height(), centred, fromEnd);
    const auto        originX        = fromEnd ? corner.left + ink->width() - ink->right : corner.left - ink->left;
    const std::size_t verticesBefore = list.vertices().size();
    if (const auto recorded = mdux::text::draw::recordRun(list, *text.font(), *records, originX, corner.top - ink->top, colour, text.windowAt(0));
        !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
    return {};
}

/**
 * @brief A `SweepWaveform` (#543): per channel the calibrated grid and its scale markers, the channel's name,
 *        its swept trace, and the words and outline of a freeze.
 *
 * Nothing mirrors (ADR-056). Without a bound font nothing is drawn at all: a trace without its channel's name
 * could be read as another's. A channel with no slot is its name and its grid, with no line.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordSweepWaveform(mdux::draw::DrawList& list,
                                                                      const SweepSpec&      spec,
                                                                      const CompiledNode&   node,
                                                                      const SweepBinding&   sweeps,
                                                                      const TextBinding&    text,
                                                                      const ThemeBinding&   theme,
                                                                      std::uint64_t         nowUs,
                                                                      FrameStats&           stats) noexcept {
    const auto tintOf = [&theme](std::string_view token) noexcept -> mdux::core::Result<mdux::core::ColorRgba8, ScreenError> {
        const auto resolved = theme.resolve(token);
        if (!resolved.has_value()) {
            return mdux::core::err(resolved.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        return quantise(*resolved);
    };
    const auto ink = tintOf(sweepInkToken);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error());
    }
    mdux::core::ColorRgba8 gridInk = *ink;
    gridInk.a                      = sweepGridAlpha;
    const auto solid = [&list, &stats](NodeRect rect, mdux::core::ColorRgba8 tint) noexcept {
        return recordSolid(list, rect, tint, stats);
    };
    const auto caption = [&](const SweepCaption& written, const NodeRect& box) noexcept -> mdux::core::ResultVoid<ScreenError> {
        const std::size_t before = list.vertices().size();
        if (const auto recorded =
                recordNumeric(list, *text.font(), toRect(box), written.view(), written.value, *ink, text.windowAt(0), numberFormatOf(text));
            !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        if (!readingFitsNode(list, before, box)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
        stats.steps += static_cast<std::uint32_t>(written.length);
        return {};
    };

    // The frame marks where the waveform region ends, whatever is bound: a golden's `Bounds` is held to it.
    const NodeRect& outer = node.bounds;
    for (const NodeRect edge : {NodeRect{outer.x, outer.y, outer.width, 1},
                                NodeRect{outer.x, outer.y + outer.height - 1, outer.width, 1},
                                NodeRect{outer.x, outer.y + 1, 1, outer.height - 2},
                                NodeRect{outer.x + outer.width - 1, outer.y + 1, 1, outer.height - 2}}) {
        if (const auto drawn = solid(edge, gridInk); !drawn.has_value()) {
            return drawn;
        }
    }

    for (std::size_t channel = 0; channel < spec.streamSources.size(); ++channel) {
        const SweepBand band = sweepBand(spec, node.bounds, channel);
        const NodeRect  plot = band.plot;
        const auto      tint = tintOf(spec.colorTokens[channel]);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error());
        }
        const std::int32_t baseRow = plot.y + plot.height - 1;
        if (spec.grid == WaveformGrid::Calibrated) {
            for (std::int64_t index = 0; sweepGridLine(spec, index) < plot.width; ++index) {
                const auto at = static_cast<std::int32_t>(sweepGridLine(spec, index));
                if (const auto drawn = solid({.x = plot.x + at, .y = plot.y, .width = 1, .height = plot.height}, gridInk); !drawn.has_value()) {
                    return drawn;
                }
            }
            for (std::int64_t index = 0; sweepGridLine(spec, index) < plot.height; ++index) {
                const auto at = static_cast<std::int32_t>(sweepGridLine(spec, index));
                if (const auto drawn = solid({.x = plot.x, .y = baseRow - at, .width = plot.width, .height = 1}, gridInk); !drawn.has_value()) {
                    return drawn;
                }
            }
            // The scale marker: one square tall and one wide, from the bottom grid line, left of the plot.
            const auto         square = static_cast<std::int32_t>(sweepGridLine(spec, 1));
            const std::int32_t left   = node.bounds.x + 1 + sweepMarkerPad;
            if (const auto drawn = solid({.x = left, .y = baseRow - square, .width = 2, .height = square + 1}, *ink); !drawn.has_value()) {
                return drawn;
            }
            if (const auto drawn = solid({.x = left, .y = baseRow, .width = square + 1, .height = 1}, *ink); !drawn.has_value()) {
                return drawn;
            }
        }
        if (const auto named = recordWord(list, text, band.label, spec.labelKeys[channel], *tint, stats, false, false); !named.has_value()) {
            return named;
        }
        if (spec.grid == WaveformGrid::Calibrated) {
            const std::int32_t half = band.caption.width / 2;
            if (const auto drawn = caption(sweepTimeCaption(spec), {band.caption.x, band.caption.y, half, band.caption.height}); !drawn.has_value()) {
                return drawn;
            }
            if (const auto drawn = caption(sweepAmplitudeCaption(spec), {band.caption.x + half, band.caption.y, half, band.caption.height});
                !drawn.has_value()) {
                return drawn;
            }
        }

        const SweepSlot* slot = sweeps.find(spec.streamSources[channel]);
        if (slot == nullptr) {
            continue;
        }
        if (slot->frozenAtUs.has_value() && *slot->frozenAtUs > nowUs) {
            return mdux::core::err(ScreenError::SweepTimeInvalid);
        }
        SweepScale scale{.nowUs = slot->frozenAtUs.value_or(nowUs), .periodUs = slot->periodUs};
        if (spec.grid == WaveformGrid::Calibrated) {
            // Rows per unit follow from the square alone: one square is `gridAmplitude`, at the declared pitch.
            double unit = 1.0;
            for (std::uint8_t digit = 0; digit < spec.fractionDigits; ++digit) {
                unit *= 10.0;
            }
            scale.valueMin    = static_cast<double>(spec.amplitudeMin) / unit;
            scale.rowsPerUnit = static_cast<double>(spec.squareMm) * 1000.0 / static_cast<double>(spec.pixelPitchUm)
                                / (static_cast<double>(spec.gridAmplitude) / unit);
            scale.valueMax    = scale.valueMin + static_cast<double>(plot.height - 1) / scale.rowsPerUnit;
        } else {
            scale.valueMin    = static_cast<double>(slot->range->minimum);
            scale.valueMax    = static_cast<double>(slot->range->maximum);
            scale.rowsPerUnit = static_cast<double>(plot.height - 1)
                                / (static_cast<double>(slot->range->maximum) - static_cast<double>(slot->range->minimum));
        }
        const std::size_t before = list.vertices().size();
        if (const auto recorded = mdux::medui::recordSweep(list, spec, toRect(plot), *slot->ring, scale, *tint); !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
        stats.steps += static_cast<std::uint32_t>(slot->ring->count);
        ++stats.sweeps;

        if (!slot->frozenAtUs.has_value()) {
            continue;
        }
        // A frozen channel says so in a word and by a dashed outline: neither is a colour (ADR-034).
        for (std::int32_t x = plot.x; x < plot.x + plot.width; x += 2 * sweepDash) {
            const std::int32_t width = std::min(sweepDash, plot.x + plot.width - x);
            for (const std::int32_t y : {plot.y, plot.y + plot.height - sweepDashStroke}) {
                if (const auto drawn = solid({.x = x, .y = y, .width = width, .height = sweepDashStroke}, *ink); !drawn.has_value()) {
                    return drawn;
                }
            }
        }
        for (std::int32_t y = plot.y; y < plot.y + plot.height; y += 2 * sweepDash) {
            const std::int32_t height = std::min(sweepDash, plot.y + plot.height - y);
            for (const std::int32_t x : {plot.x, plot.x + plot.width - sweepDashStroke}) {
                if (const auto drawn = solid({.x = x, .y = y, .width = sweepDashStroke, .height = height}, *ink); !drawn.has_value()) {
                    return drawn;
                }
            }
        }
        if (const auto said = recordWord(list, text, band.frozen, sweepFrozenKey, *ink, stats, true, false); !said.has_value()) {
            return said;
        }
    }
    return {};
}

/// A `ConfirmAction` (#540): its face, the bar or track its mode has, the outline of an engaged one, and the one
/// word the phase calls for. `phase` is `Idle` for a control nobody is working.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordConfirm(mdux::draw::DrawList& list,
                                                                const TextBinding&    text,
                                                                const CompiledNode&   node,
                                                                const ConfirmSpec&    spec,
                                                                ConfirmPhase          phase,
                                                                std::uint32_t         progress,
                                                                const ThemeBinding&   theme,
                                                                FrameStats&           stats) noexcept {
    const auto refusal = [](ThemeError error) noexcept {
        return mdux::core::err(error == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    };
    const auto colour = theme.resolve(spec.colorToken);
    if (!colour.has_value()) {
        return refusal(colour.error());
    }
    const mdux::core::ColorRgba8 face = quantise(*colour);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return refusal(ink.error());
    }
    const NodePayload payload = node.payload;  // copied for the reason `actionOf()` records
    if (const auto recorded = recordFace(list, node.bounds, face, faceLookOf(payload), theme, stats); !recorded.has_value()) {
        return recorded;
    }
    const auto outline = [&](const NodeRect& rect, mdux::core::Px radius, mdux::core::Px stroke) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (const auto drawn = list.addBorder(toRect(rect), radius, stroke, *ink); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    const auto solid = [&](const NodeRect& rect) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (const auto drawn = list.addSolidRect(toRect(rect), *ink); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    // An engaged control differs from an idle one by a shape, at any progress, and not by colour (ADR-034).
    if (phase != ConfirmPhase::Idle) {
        // Inside the band the state marks are drawn in, which it would otherwise paint over, and clear of the word.
        constexpr std::int32_t at = confirmInset - 3;
        const NodeRect inner{.x = node.bounds.x + at, .y = node.bounds.y + at, .width = node.bounds.width - 2 * at, .height = node.bounds.height - 2 * at};
        if (const auto drawn = outline(inner, 4, 2); !drawn.has_value()) {
            return drawn;
        }
    }
    if (const NodeRect track = confirmTrack(spec.mode, node.bounds); track != NodeRect{}) {
        if (const auto drawn = outline(facing(node, track), 0, 1); !drawn.has_value()) {
            return drawn;
        }
        if (spec.mode == ConfirmMode::SlideToConfirm) {
            if (const auto drawn = solid(facing(node, confirmThumb(node.bounds, progress))); !drawn.has_value()) {
                return drawn;
            }
        } else {
            NodeRect fill = track;
            fill.width    = static_cast<std::int32_t>(static_cast<std::int64_t>(track.width) * progress / confirmProgressFull);
            if (fill.width > 0) {
                if (const auto drawn = solid(facing(node, fill)); !drawn.has_value()) {
                    return drawn;
                }
            }
        }
    }
    return recordWord(list,
                      text,
                      facing(node, confirmLabelArea(spec.mode, node.bounds)),
                      phase == ConfirmPhase::Armed ? spec.confirmLabelKey : spec.labelKey,
                      *ink,
                      stats,
                      node.mirrored,
                      true);
}

/// A locked `ScreenLock` (#548): its face and outline, its symbol, the gesture area with the progress made, and its
/// two words. The word and the symbol, not the colour, say which of the two modes it is (ADR-034).
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordLock(mdux::draw::DrawList& list,
                                                             const TextBinding&    text,
                                                             const CompiledNode&   node,
                                                             const ScreenLockSpec& spec,
                                                             const LockView&       view,
                                                             const ThemeBinding&   theme,
                                                             FrameStats&           stats) noexcept {
    // A face without its words reads as a dead screen: neither that it is locked nor what to do (ADR-083).
    if (!text.bound()) {
        return mdux::core::err(ScreenError::LockTextUnbound);
    }
    const auto refusal = [](ThemeError error) noexcept {
        return mdux::core::err(error == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    };
    const auto colour = theme.resolve(lockFaceToken(spec.mode));
    if (!colour.has_value()) {
        return refusal(colour.error());
    }
    const mdux::core::ColorRgba8 face = quantise(*colour);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return refusal(ink.error());
    }
    const auto solid = [&](const NodeRect& rect, mdux::core::ColorRgba8 tint) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (const auto drawn = list.addSolidRect(toRect(rect), tint); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    const auto outline = [&](const NodeRect& rect, mdux::core::Px stroke) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (const auto drawn = list.addBorder(toRect(rect), 0, stroke, *ink); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    if (const auto drawn = solid(node.bounds, face); !drawn.has_value()) {
        return drawn;
    }
    if (const auto drawn = outline(node.bounds, 2); !drawn.has_value()) {
        return drawn;
    }
    const NodeRect symbol = facing(node, lockSymbolArea(node.bounds));
    for (const NodeRect& part : lockSymbol(spec.mode)) {
        if (const auto drawn = solid({.x = symbol.x + part.x, .y = symbol.y + part.y, .width = part.width, .height = part.height}, *ink);
            !drawn.has_value()) {
            return drawn;
        }
    }
    const NodeRect control = facing(node, lockControlArea(node.bounds));
    if (const auto drawn = outline(control, 1); !drawn.has_value()) {
        return drawn;
    }
    const std::uint32_t progress = view.phase == LockPhase::Idle ? 0U : view.progress;
    if (spec.unlock == UnlockGesture::SlideToUnlock) {
        if (const auto drawn = solid(facing(node, lockThumb(node.bounds, progress)), *ink); !drawn.has_value()) {
            return drawn;
        }
    } else if (progress > 0) {
        NodeRect fill = lockControlArea(node.bounds);
        fill.width    = static_cast<std::int32_t>(static_cast<std::int64_t>(fill.width) * progress / unlockProgressFull);
        if (fill.width > 0) {
            if (const auto drawn = solid(facing(node, fill), *ink); !drawn.has_value()) {
                return drawn;
            }
        }
    }
    if (const auto drawn = recordWord(list, text, facing(node, lockStateArea(node.bounds)), lockStateKey(spec.mode), *ink, stats, node.mirrored, false);
        !drawn.has_value()) {
        return drawn;
    }
    return recordWord(list,
                      text,
                      facing(node, lockLabelArea(node.bounds)),
                      view.phase == LockPhase::Ready ? lockReleaseKey : spec.labelKey,
                      *ink,
                      stats,
                      node.mirrored,
                      false);
}

/// The pattern with only as many whole-number slots as `value` needs, at least one: a quantity is never padded with
/// leading zeros, which a hand could read as another number. Every suffix is a shape the compiler measured.
[[nodiscard]] std::string_view trimmedPattern(const QuantitySpec& spec, std::int64_t value) noexcept {
    const auto shape = quantityShape(spec.pattern, spec.unit);
    if (!shape.has_value()) {
        return spec.pattern;
    }
    std::int64_t whole = value;
    for (std::size_t digit = 0; digit < shape->fraction; ++digit) {
        whole /= 10;
    }
    std::size_t needed = 1;
    while (whole >= 10) {
        whole /= 10;
        ++needed;
    }
    // remove_prefix, not substr: substr may throw, and Clang keeps that reference in a governed object.
    std::string_view shown = spec.pattern;
    if (needed < shape->whole) {
        shown.remove_prefix(shape->whole - needed);
    }
    return shown;
}

/// A `QuantityInput` (#541): its ground, the word of its state with a mark where it warns or refuses, the value or
/// what was typed with the unit, and in a read-back the two answers. `view` is `nullptr` for a node nobody is
/// entering; `bound` is the value `source` holds.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordQuantity(mdux::draw::DrawList&  list,
                                                                 const TextBinding&     text,
                                                                 const CompiledNode&    node,
                                                                 const QuantitySpec&    spec,
                                                                 const QuantityView*    view,
                                                                 const QuantitySlot*    bound,
                                                                 const ThemeBinding&    theme,
                                                                 FrameStats&            stats) noexcept {
    const auto token = theme.resolve(keyFaceToken);
    if (!token.has_value()) {
        return mdux::core::err(token.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 ground = quantise(*token);
    const auto                   ink    = theme.inkOnFace(ground);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const auto solid = [&](const NodeRect& rect, mdux::core::ColorRgba8 colour) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (const auto drawn = list.addSolidRect(toRect(rect), colour); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    const auto outline = [&](const NodeRect& rect, mdux::core::Px stroke) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (const auto drawn = list.addBorder(toRect(rect), 0, stroke, *ink); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    if (const auto drawn = solid(node.bounds, ground); !drawn.has_value()) {
        return drawn;
    }
    const QuantityStage stage  = view != nullptr ? view->stage : QuantityStage::Idle;
    const NodeRect      header = facing(node, quantityHeader(node.bounds));
    const NodeRect      mark   = facing(node, quantityMark(node.bounds));
    const NodeRect      value  = quantityValue(node.bounds);
    const auto          word   = [&](QuantityWord which, const NodeRect& area, mdux::core::ColorRgba8 colour, bool centred) noexcept {
        return recordWord(list, text, area, quantityWordKey(which), colour, stats, node.mirrored, centred);
    };
    const mdux::text::NumberFormat format = numberFormatOf(text);

    if (stage == QuantityStage::Entering) {
        // A refusal is a word and an outlined mark, never a colour alone (ADR-034).
        if (view->refusal != QuantityRefusal::None) {
            if (const auto drawn = outline(mark, 3); !drawn.has_value()) {
                return drawn;
            }
            if (const auto drawn = word(view->refusal == QuantityRefusal::OutOfRange ? QuantityWord::OutOfRange : QuantityWord::Invalid, header, *ink, false);
                !drawn.has_value()) {
                return drawn;
            }
        }
        // The typed characters, then the unit, on the fixed-pitch grid of ADR-010 decision 4 as amended by #260.
        std::array<char32_t, maxFieldCells> cells{};
        std::size_t                         count = 0;
        for (std::size_t index = 0; index < view->length; ++index) {
            cells[count++] = view->typed[index];
        }
        const PatternPositions positions = patternPositions(spec.pattern, PatternKind::Numeric, format);
        std::size_t            suffix    = positions.count;
        while (suffix > 0 && !positions.slot[suffix - 1]) {
            --suffix;
        }
        for (std::size_t index = suffix; index < positions.count && count < cells.size(); ++index) {
            cells[count++] = positions.points[index];
        }
        const std::size_t capacity = quantityCapacity(spec) + (positions.count - suffix);
        if (const auto drawn = recordField(list,
                                           *text.fontAt(0),
                                           {},
                                           toRect(value),
                                           capacity,
                                           std::span{cells}.first(count),
                                           std::size_t{view->length},
                                           *ink,
                                           text.windowAt(0));
            !drawn.has_value()) {
            return mdux::core::err(ScreenError::FieldOverflowsNode);
        }
        ++stats.rects;
        return {};
    }

    const std::optional<std::int64_t> shown = stage == QuantityStage::ReadBack ? std::optional{view->value}
                                              : bound != nullptr             ? std::optional{bound->value}
                                                                             : std::nullopt;
    if (shown.has_value()) {
        const std::size_t before = list.vertices().size();
        if (const auto drawn = recordNumeric(list, *text.fontAt(0), toRect(value), trimmedPattern(spec, *shown), *shown, *ink, text.windowAt(0), format);
            !drawn.has_value()) {
            return mdux::core::err(ScreenError::MalformedPattern);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
    }
    if (stage != QuantityStage::ReadBack) {
        return {};
    }
    // A read-back is ruled under its value, so that it never reads like the value in force. The rule lies in the gap
    // above the answers, clear of the node's edge, where interaction and quality marks are drawn.
    if (const auto drawn = solid(NodeRect{.x = value.x, .y = value.y + value.height, .width = value.width, .height = 3}, *ink); !drawn.has_value()) {
        return drawn;
    }
    const SoftBreach breach = quantitySoftBreach(spec, view->value);
    if (breach != SoftBreach::None) {
        if (const auto drawn = solid(mark, *ink); !drawn.has_value()) {
            return drawn;
        }
    }
    const QuantityWord heading = breach == SoftBreach::Below   ? QuantityWord::BelowSoft
                                 : breach == SoftBreach::Above ? QuantityWord::AboveSoft
                                                               : QuantityWord::ReadBack;
    if (const auto drawn = word(heading, header, *ink, false); !drawn.has_value()) {
        return drawn;
    }
    // Cancel has a thin outline and confirm a heavy one: they differ by weight and by word, not by colour.
    const NodeRect cancel  = facing(node, quantityCancelFace(node.bounds));
    const NodeRect confirm = facing(node, quantityConfirmFace(node.bounds));
    // Each outline stands inside its face, so that a focus or press mark on the face's edge is not drawn over one.
    const auto inside = [](const NodeRect& face) noexcept {
        return NodeRect{.x = face.x + 3, .y = face.y + 3, .width = face.width - 6, .height = face.height - 6};
    };
    if (const auto drawn = outline(inside(cancel), 1); !drawn.has_value()) {
        return drawn;
    }
    if (const auto drawn = outline(inside(confirm), 3); !drawn.has_value()) {
        return drawn;
    }
    if (const auto drawn = word(QuantityWord::Cancel, quantityAnswerLabel(cancel), *ink, true); !drawn.has_value()) {
        return drawn;
    }
    return word(QuantityWord::Confirm, quantityAnswerLabel(confirm), *ink, true);
}

/// A `LimitEditor` (#542): its face, per limit its word, track and, where a pair is bound, the value in force with
/// its unit and its thumb; then, while one limit is edited, the proposed value or the refusal, and the answers.
/// `view` is `nullptr` for a node nobody is editing. Without a bound font there are tracks and no number.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordLimits(mdux::draw::DrawList& list,
                                                               const TextBinding&    text,
                                                               const CompiledNode&   node,
                                                               const LimitSpec&      spec,
                                                               const LimitView*      view,
                                                               const LimitSlot*      slot,
                                                               const ThemeBinding&   theme,
                                                               FrameStats&           stats) noexcept {
    constexpr mdux::core::Px medium  = strokeOf("Theme.Stroke.Medium");
    constexpr mdux::core::Px rounded = radiusOf("Theme.Radius.Medium");
    constexpr std::int32_t   rail    = 4;
    const auto token = theme.resolve(spec.colorToken);
    if (!token.has_value()) {
        return mdux::core::err(token.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face = quantise(*token);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const auto lift = [&](mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        ++stats.steps;
        return {};
    };
    if (const auto drawn = lift(list.addSolidRect(toRect(node.bounds), face)); !drawn.has_value()) {
        return drawn;
    }
    const bool words  = text.bound();
    const auto word   = [&](LimitWord which, const NodeRect& area, bool centred) noexcept {
        return recordWord(list, text, area, limitWordKey(which), *ink, stats, false, centred);
    };
    const auto value = [&](const NodeRect& box, std::int64_t held) noexcept {
        return recordRangeValue(list, limitRange(spec), *text.font(), box, held, *ink, text.windowAt(0), numberFormatOf(text), stats);
    };
    for (const LimitSide side : {LimitSide::Low, LimitSide::High}) {
        const NodeRect track = limitTrack(spec, node.bounds, side);
        if (const auto drawn = lift(list.addSolidRect({track.x, track.y + (track.height - rail) / 2, track.width, rail}, *ink)); !drawn.has_value()) {
            return drawn;
        }
        if (!words) {
            continue;
        }
        // The two limits are told apart by where they are and by their words, never by colour (ADR-034).
        if (const auto drawn = word(side == LimitSide::Low ? LimitWord::Low : LimitWord::High, limitLabel(spec, node.bounds, side), false);
            !drawn.has_value()) {
            return drawn;
        }
        if (slot == nullptr) {
            continue;
        }
        const std::int64_t held = side == LimitSide::Low ? slot->low : slot->high;
        if (const auto drawn = value(limitValue(spec, node.bounds, side), held); !drawn.has_value()) {
            return drawn;
        }
        if (const auto drawn = lift(list.addRoundedRect(toRect(limitThumb(spec, node.bounds, side, held)), rounded, *ink)); !drawn.has_value()) {
            return drawn;
        }
    }
    if (view == nullptr || !words || slot == nullptr) {
        return {};
    }
    const std::int64_t held = view->side == LimitSide::Low ? slot->low : slot->high;
    // Which limit is being edited is shown by an outline round its band, whatever the status row says.
    // It stops short of the node's edge: the ink can match the ground, and the face must still reach its bounds.
    const NodeRect band = limitBand(node.bounds, view->side);
    if (const auto drawn = lift(list.addBorder(toRect({band.x + medium, band.y + medium, band.width - 2 * medium, band.height - 2 * medium}), 0, medium, *ink));
        !drawn.has_value()) {
        return drawn;
    }
    // The proposed position is an outline beside the filled thumb of the value in force, which stays.
    if (view->proposed != held) {
        if (const auto drawn = lift(list.addBorder(toRect(limitThumb(spec, node.bounds, view->side, view->proposed)), rounded, medium, *ink));
            !drawn.has_value()) {
            return drawn;
        }
    }
    if (view->crossed) {
        // A refusal is a word and an outlined mark, never a colour alone.
        if (const auto drawn = lift(list.addBorder(toRect(limitMark(node.bounds)), 0, 3, *ink)); !drawn.has_value()) {
            return drawn;
        }
        if (const auto drawn = word(LimitWord::Crossed, limitRefusalWord(node.bounds), false); !drawn.has_value()) {
            return drawn;
        }
    } else {
        if (const auto drawn = word(view->side == LimitSide::Low ? LimitWord::NewLow : LimitWord::NewHigh, limitProposalWord(node.bounds), false);
            !drawn.has_value()) {
            return drawn;
        }
        if (const auto drawn = value(limitProposalValue(node.bounds), view->proposed); !drawn.has_value()) {
            return drawn;
        }
    }
    // The answers of `QuantityInput`: cancel outlined thin and confirm heavy. Confirm exists only for a proposal
    // that differs from the value in force and was not refused.
    const auto inside = [](const NodeRect& area) noexcept {
        return NodeRect{.x = area.x + 3, .y = area.y + 3, .width = area.width - 6, .height = area.height - 6};
    };
    const NodeRect cancel = quantityCancelFace(node.bounds);
    if (const auto drawn = lift(list.addBorder(toRect(inside(cancel)), 0, 1, *ink)); !drawn.has_value()) {
        return drawn;
    }
    if (const auto drawn = word(LimitWord::Cancel, quantityAnswerLabel(cancel), true); !drawn.has_value()) {
        return drawn;
    }
    if (view->crossed || view->proposed == held) {
        return {};
    }
    const NodeRect confirm = quantityConfirmFace(node.bounds);
    if (const auto drawn = lift(list.addBorder(toRect(inside(confirm)), 0, 3, *ink)); !drawn.has_value()) {
        return drawn;
    }
    return word(LimitWord::Confirm, quantityAnswerLabel(confirm), true);
}

/// A `Card` (#532): the ground its content lies on, its border, and its title in the ink paired with the ground.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordCard(mdux::draw::DrawList& list,
                                                             const CompiledNode&   node,
                                                             const CardSpec&       spec,
                                                             const TextBinding&    text,
                                                             const ThemeBinding&   theme,
                                                             FrameStats&           stats) noexcept {
    const auto colour = theme.resolve(spec.colorToken);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face = quantise(*colour);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    if (const auto recorded = list.addSolidRect(toRect(node.bounds), face); !recorded.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    if (spec.stroke > 0) {
        if (const auto recorded = list.addBorder(toRect(node.bounds), 0, spec.stroke, *ink); !recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
    }
    if (spec.titleKey.empty() || !text.bound()) {
        return {};
    }
    return recordWord(list, text, facing(node, cardTitle(node.bounds)), spec.titleKey, *ink, stats, node.mirrored, false);
}

/// The two paging buttons and the track of a `Pager` or a `Menu`. With no `page` there is nowhere to go and no
/// thumb; a button at its end loses its outline.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordPagerStrip(mdux::draw::DrawList&        list,
                                                                   const CompiledNode&          node,
                                                                   std::optional<std::uint32_t> page,
                                                                   std::size_t                  count,
                                                                   mdux::core::ColorRgba8       ink,
                                                                   FrameStats&                  stats) noexcept {
    const auto lift = [&stats](mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    for (const bool forward : {false, true}) {
        const NodeRect area = facing(node, pagerButton(node.bounds, forward));
        if (page.has_value() && (forward ? *page + 1U < count : *page > 0)) {
            if (const auto drawn = lift(list.addBorder({area.x + 2, area.y + 2, area.width - 4, area.height - 4}, 4, 2, ink)); !drawn.has_value()) {
                return drawn;
            }
        }
        if (const auto drawn =
                recordChevron(list, area.x + area.width / 2, area.y + area.height / 2, forward != node.mirrored ? Chevron::Right : Chevron::Left, ink, stats);
            !drawn.has_value()) {
            return drawn;
        }
    }
    if (const auto drawn = lift(list.addBorder(toRect(pagerTrack(node.bounds)), 0, 1, ink)); !drawn.has_value()) {
        return drawn;
    }
    if (!page.has_value()) {
        return {};
    }
    return lift(list.addSolidRect(toRect(facing(node, pagerThumb(node.bounds, count, *page))), ink));
}

/// A `Wizard`'s steps and its two buttons (#535). Unbound, every step is drawn bare and neither button offers a
/// move. Bound, a box is ticked for each completed step and a bar lies under the current one; a button is outlined
/// only where `wizardStep()` admits the move.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordWizard(mdux::draw::DrawList& list,
                                                               const CompiledNode&   node,
                                                               const PagedSpec&      spec,
                                                               const PageSlot*       slot,
                                                               const TextBinding&    text,
                                                               const ThemeBinding&   theme,
                                                               mdux::core::ColorRgba8 ink,
                                                               FrameStats&           stats) noexcept {
    const auto lift = [&stats](mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };
    const auto token = theme.resolve(unshownTabToken);
    if (!token.has_value()) {
        return mdux::core::err(token.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 ground = quantise(*token);
    const auto                   paired = theme.inkOnFace(ground);
    if (!paired.has_value()) {
        return mdux::core::err(paired.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const NodeRect strip = pagedStrip(spec, node.bounds);
    if (const auto ruled = lift(list.addSolidRect(toRect({.x = strip.x, .y = strip.y + strip.height - 1, .width = strip.width, .height = 1}), ink));
        !ruled.has_value()) {
        return ruled;
    }
    for (std::size_t step = 0; step < spec.tabKeys.size() && step < maxTabs; ++step) {
        const NodeRect cell = facing(node, tabCell(spec, node.bounds, step));
        if (text.bound()) {
            if (const auto drawn = lift(list.addSolidRect(toRect(stepLabel(cell)), ground)); !drawn.has_value()) {
                return drawn;
            }
            if (const auto drawn = recordWord(list, text, stepLabel(cell), spec.tabKeys[step], *paired, stats, node.mirrored, false); !drawn.has_value()) {
                return drawn;
            }
        }
        if (slot != nullptr && step < slot->completed.size()) {
            if (const auto marked = recordChoiceMark(list, ChoiceKind::Checkbox, stepMark(cell), slot->completed[step], ink, ground, stats);
                !marked.has_value()) {
                return marked;
            }
        }
        if (slot != nullptr && slot->page == step) {
            if (const auto drawn = lift(list.addSolidRect(toRect(stepBar(cell)), ink)); !drawn.has_value()) {
                return drawn;
            }
        }
        ++stats.steps;
    }
    for (const bool forward : {false, true}) {
        const NodeRect area = facing(node, pagerButton(node.bounds, forward));
        if (slot != nullptr && wizardStep(spec, *slot, forward).has_value()) {
            if (const auto drawn = lift(list.addBorder({area.x + 2, area.y + 2, area.width - 4, area.height - 4}, 4, 2, ink)); !drawn.has_value()) {
                return drawn;
            }
        }
        if (const auto drawn =
                recordChevron(list, area.x + area.width / 2, area.y + area.height / 2, forward != node.mirrored ? Chevron::Right : Chevron::Left, ink, stats);
            !drawn.has_value()) {
            return drawn;
        }
    }
    return {};
}

/// The strip of a `Tabs` or a `Pager` (#532), or a `Wizard`'s (#535). `slot` is null where the host bound no page: no tab is then
/// marked, and a pager has nowhere to go.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordStrip(mdux::draw::DrawList& list,
                                                              const CompiledNode&   node,
                                                              const PagedSpec&      spec,
                                                              const PageSlot*       slot,
                                                              const TextBinding&    text,
                                                              const ThemeBinding&   theme,
                                                              FrameStats&           stats) noexcept {
    const auto colour = theme.resolve(faceBorderToken);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 ink = quantise(*colour);
    const auto lift = [&stats](mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++stats.rects;
        return {};
    };

    if (spec.kind == PagedKind::Wizard) {
        return recordWizard(list, node, spec, slot, text, theme, ink, stats);
    }
    if (spec.kind == PagedKind::Tabs) {
        const NodeRect strip = pagedStrip(spec, node.bounds);
        if (const auto ruled = lift(list.addSolidRect(toRect({.x = strip.x, .y = strip.y + strip.height - 2, .width = strip.width, .height = 2}), ink));
            !ruled.has_value()) {
            return ruled;
        }
        for (std::size_t tab = 0; tab < spec.tabKeys.size() && tab < maxTabs; ++tab) {
            const NodeRect cell = facing(node, tabCell(spec, node.bounds, tab));
            // Shown and not shown differ by shape, a filled face against a bare word, not by colour alone.
            const bool     shown = slot != nullptr && slot->page == tab;
            const NodeRect face  = tabFace(cell);
            if (!text.bound()) {
                const NodeRect mark = shown ? face : NodeRect{.x = face.x, .y = face.y + face.height - 6, .width = face.width, .height = 4};
                if (const auto drawn = lift(list.addSolidRect(toRect(mark), ink)); !drawn.has_value()) {
                    return drawn;
                }
            } else {
                const auto token = theme.resolve(shown ? faceBorderToken : unshownTabToken);
                if (!token.has_value()) {
                    return mdux::core::err(token.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }
                const mdux::core::ColorRgba8 ground = quantise(*token);
                const auto                   paired = theme.inkOnFace(ground);
                if (!paired.has_value()) {
                    return mdux::core::err(paired.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }
                if (const auto drawn = lift(list.addSolidRect(toRect(face), ground)); !drawn.has_value()) {
                    return drawn;
                }
                if (const auto drawn = recordWord(list, text, tabLabel(cell), spec.tabKeys[tab], *paired, stats, node.mirrored, false); !drawn.has_value()) {
                    return drawn;
                }
            }
            ++stats.steps;
        }
        return {};
    }

    return recordPagerStrip(list,
                            node,
                            slot == nullptr ? std::optional<std::uint32_t>{} : std::optional{slot->page},
                            pageCount(spec),
                            ink,
                            stats);
}

/// A `Menu` (#534): one outlined row per item of the page shown, and the `Pager`'s strip where it pages.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordMenu(mdux::draw::DrawList& list,
                                                             const CompiledNode&   node,
                                                             const MenuSpec&       spec,
                                                             const PageSlot*       slot,
                                                             const TextBinding&    text,
                                                             const ThemeBinding&   theme,
                                                             FrameStats&           stats) noexcept {
    const auto colour = theme.resolve(faceBorderToken);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 ink    = quantise(*colour);
    const auto                   ground = theme.resolve(unshownTabToken);
    if (!ground.has_value()) {
        return mdux::core::err(ground.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face   = quantise(*ground);
    const auto                   paired = theme.inkOnFace(face);
    if (!paired.has_value()) {
        return mdux::core::err(paired.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const std::uint32_t page = slot == nullptr ? 0U : slot->page;
    for (std::size_t row = 0; row < spec.rows && row < maxMenuItems; ++row) {
        const std::size_t item = static_cast<std::size_t>(page) * spec.rows + row;
        if (item >= spec.itemKeys.size()) {
            break;
        }
        const NodeRect cell = facing(node, menuRow(node.bounds, row));
        if (const auto filled = list.addSolidRect(toRect(tabFace(cell)), face); !filled.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        if (const auto drawn = list.addBorder(toRect(tabFace(cell)), 0, 2, ink); !drawn.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        stats.rects += 2;
        if (text.bound()) {
            if (const auto written = recordWord(list, text, tabLabel(cell), spec.itemKeys[item], *paired, stats, node.mirrored, false); !written.has_value()) {
                return written;
            }
        }
        ++stats.steps;
    }
    if (!menuPaged(spec)) {
        return {};
    }
    return recordPagerStrip(list, node, std::optional{page}, menuPages(spec), ink, stats);
}

/// Whether the bound image is the one this selector's screen approved for it, at the size the node draws it.
[[nodiscard]] bool regionImageShown(const ScreenPackage& screen, const CompiledNode& node, const RegionSelectorSpec& spec, const ImageBinding& image) noexcept {
    if (!image.bound()) {
        return false;
    }
    const NodeRect picture = regionImageArea(node.bounds);
    return std::ranges::any_of(screen.approvedImagePackages, [&](const ImagePackageApproval& approval) noexcept {
        return approval.packageId == spec.image && image.matches(approval) && approval.width == static_cast<std::uint32_t>(picture.width)
               && approval.height == static_cast<std::uint32_t>(picture.height);
    });
}

/// `area` less `inset` pixels on every side.
[[nodiscard]] constexpr NodeRect shrunk(const NodeRect& area, std::int32_t inset) noexcept {
    return {.x = area.x + inset, .y = area.y + inset, .width = area.width - 2 * inset, .height = area.height - 2 * inset};
}

/// The picture, the regions' outlines, the selection and its name (#549). Every mark is in the title colour edged
/// with the ground's, so that one of the two stands clear of whatever the picture holds there. `slot` is the
/// selection; with none no region is marked and the band under the picture is empty.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordRegionSelector(mdux::draw::DrawList&     list,
                                                                       const CompiledNode&       node,
                                                                       const RegionSelectorSpec& spec,
                                                                       const ChoiceSlot*         slot,
                                                                       const TextBinding&        text,
                                                                       const ThemeBinding&       theme,
                                                                       FrameStats&               stats) noexcept {
    const auto ground = theme.resolve(unshownTabToken);
    const auto edge   = theme.resolve(faceBorderToken);
    if (!ground.has_value() || !edge.has_value()) {
        const ThemeError error = !ground.has_value() ? ground.error() : edge.error();
        return mdux::core::err(error == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 under = quantise(*ground);
    const mdux::core::ColorRgba8 over  = quantise(*edge);
    const auto                   ink   = theme.inkOnFace(under);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    // Proved by `ChoiceBinding::create()`, and checked again because it indexes a region.
    if (slot != nullptr && slot->value >= spec.regions.size()) {
        return mdux::core::err(ScreenError::ChoiceOutOfRange);
    }
    // A selection is shown with its name or not at all (ADR-084): the ring says a site was chosen and the words say
    // which. Without text, without the name in the bound package, or with a name that draws nothing, the frame is
    // refused before anything is recorded, as a locked screen without its words is (ADR-083). A name that does not
    // fit its band is refused by `recordWord()` below.
    if (slot != nullptr) {
        if (!text.bound()) {
            return mdux::core::err(ScreenError::RegionTextUnbound);
        }
        const auto records = runFor(text, spec.regions[slot->value].textKey);
        if (!records.has_value()) {
            return mdux::core::err(records.error());
        }
        const auto inked = measureInk(*text.font(), *records);
        if (!inked.has_value()) {
            return mdux::core::err(inked.error());
        }
        if (!inked->inked) {
            return mdux::core::err(ScreenError::RegionNameBlank);
        }
    }
    const auto exhausted = [] noexcept {
        return mdux::core::err(ScreenError::BudgetExhausted);
    };
    if (!list.addRect(toRect(regionImageArea(node.bounds)),
                      mdux::core::ColorRgba8{255, 255, 255, 255},
                      mdux::draw::DrawMode::SampledRgba,
                      mdux::draw::UvRect{.u0 = 0.0F, .v0 = 0.0F, .u1 = 1.0F, .v1 = 1.0F})
             .has_value()
        || !list.addSolidRect(toRect(regionCaptionArea(node.bounds)), under).has_value()) {
        return exhausted();
    }
    stats.rects += 2;
    for (std::size_t index = 0; index < spec.regions.size() && index < maxRegions; ++index) {
        const NodeRect area = regionArea(spec, node.bounds, index);
        if (!list.addBorder(toRect(area), 0, 1, under).has_value() || !list.addBorder(toRect(shrunk(area, 1)), 0, 1, over).has_value()) {
            return exhausted();
        }
        stats.rects += 2;
    }
    if (slot == nullptr) {
        return {};
    }
    // The selected region (ADR-034: shape and a name, not a tint): a thick ring and a block in each of its corners.
    const NodeRect ring = shrunk(regionArea(spec, node.bounds, slot->value), regionSelectInset);
    if (!list.addBorder(toRect(ring), 0, 5, under).has_value() || !list.addBorder(toRect(shrunk(ring, 1)), 0, 3, over).has_value()) {
        return exhausted();
    }
    stats.rects += 2;
    for (const bool right : {false, true}) {
        for (const bool bottom : {false, true}) {
            const NodeRect corner{.x      = right ? ring.x + ring.width - regionCornerSide : ring.x,
                                  .y      = bottom ? ring.y + ring.height - regionCornerSide : ring.y,
                                  .width  = regionCornerSide,
                                  .height = regionCornerSide};
            if (!list.addSolidRect(toRect(corner), under).has_value() || !list.addSolidRect(toRect(shrunk(corner, 1)), over).has_value()) {
                return exhausted();
            }
            stats.rects += 2;
        }
    }
    return recordWord(list, text, regionCaptionArea(node.bounds), spec.regions[slot->value].textKey, *ink, stats, false, true);
}

/// A `Drawer`'s ground, which covers what lies beneath it, and its outline (#534, ADR-072).
[[nodiscard]] mdux::core::ResultVoid<ScreenError>
recordDrawer(mdux::draw::DrawList& list, const CompiledNode& node, const ThemeBinding& theme, FrameStats& stats) noexcept {
    const auto ground = theme.resolve(unshownTabToken);
    const auto edge   = theme.resolve(faceBorderToken);
    if (!ground.has_value() || !edge.has_value()) {
        const ThemeError error = !ground.has_value() ? ground.error() : edge.error();
        return mdux::core::err(error == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    if (const auto filled = list.addSolidRect(toRect(node.bounds), quantise(*ground)); !filled.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    if (const auto drawn = list.addBorder(toRect(node.bounds), 0, 2, quantise(*edge)); !drawn.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    stats.rects += 2;
    return {};
}

/// A `Toast`'s face - the ground's own colour, outlined - and the word of the notice shown (#536, ADR-074).
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordNotice(mdux::draw::DrawList& list,
                                                               const CompiledNode&   node,
                                                               std::string_view      key,
                                                               const TextBinding&    text,
                                                               const ThemeBinding&   theme,
                                                               FrameStats&           stats) noexcept {
    const auto ground = theme.resolve(unshownTabToken);
    const auto edge   = theme.resolve(faceBorderToken);
    if (!ground.has_value() || !edge.has_value()) {
        const ThemeError error = !ground.has_value() ? ground.error() : edge.error();
        return mdux::core::err(error == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face   = quantise(*ground);
    const auto                   paired = theme.inkOnFace(face);
    if (!paired.has_value()) {
        return mdux::core::err(paired.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    if (const auto filled = list.addSolidRect(toRect(node.bounds), face); !filled.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    if (const auto drawn = list.addBorder(toRect(node.bounds), 0, 2, quantise(*edge)); !drawn.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    stats.rects += 2;
    return recordWord(list, text, noticeLabel(node.bounds), key, *paired, stats, node.mirrored, false);
}

/// Whether a `TextInput` is drawn this frame. The one decision the drawing path and the state-mark
/// legibility check share: with no value slot, or no text package to take a font from, the input is
/// deferred and nothing - no field, no value - is drawn for it.
[[nodiscard]] bool inputIsDrawn(const TextInputSlot* slot, const TextBinding& text) noexcept {
    return slot != nullptr && text.bound();
}


/// The colour of a theme token with its alpha replaced, as a draw colour.
[[nodiscard]] mdux::core::Result<mdux::core::ColorRgba8, ScreenError>
stateColour(const ThemeBinding& theme, std::string_view token, std::uint8_t alpha) noexcept {
    const auto colour = theme.resolve(token);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    mdux::core::ColorRgba8 quantised = quantise(*colour);
    quantised.a                      = alpha;
    return quantised;
}

/// The state a node's content shows this frame, or null: no slot is bound, or the node is a `DeviceStatus`
/// whose data quality is not `Valid`, whose state is then withheld rather than shown under a mark (ADR-081).
[[nodiscard]] const StatusSlot* shownStatus(const CompiledNode& node, const StatusBinding& status, const StateBinding& states) noexcept {
    const StatusSlot* const slot = status.find(node.id);
    if (std::holds_alternative<DeviceStatusSpec>(node.payload)) {
        const StateSlot* const stated = states.find(node.id);
        if (stated != nullptr && stated->quality != static_cast<std::uint8_t>(DataQuality::Valid)) {
            return nullptr;
        }
    }
    return slot;
}

/// Records the mark a state is drawn with, over a node's own content. Every mark is inside `bounds`.
class StateMarks {
public:
    /// `area` is what the marks are drawn over: the node, or the option a focus or press is on.
    /// `inputDrawn` is whether a `TextInput` node is drawn this frame (`inputIsDrawn()`),
    /// `shownState` the slot a `StatusIndicator` is drawn from, or null when it is deferred, and
    /// `liveContent` whether a `NumericDisplay` or `SignalTrace` is drawing its bound content; each
    /// is meaningless for any other node.
    StateMarks(mdux::draw::DrawList& list,
               const ScreenPackage&  screen,
               const CompiledNode&   node,
               const NodeRect&       area,
               const ThemeBinding&   theme,
               bool                  inputDrawn,
               const StatusSlot*     shownState,
               bool                  liveContent) noexcept
        : list_{list},
          rect_{toRect(insideBorder(node.payload, area))},
          radius_{innerRadius(node.payload, area)},
          screen_{screen},
          node_{node},
          payload_{node.payload},
          theme_{theme},
          inputDrawn_{inputDrawn},
          shownState_{shownState},
          liveContent_{liveContent} {}

    /// What a state's marks are drawn in: the node's area, less the border of a button's face (#524). A mark
    /// colour is chosen to stand clear of the face (`ink()`), never of the border, and one the colour of the
    /// border could not be told from it; inside the border it is seen against the face it was chosen for.
    [[nodiscard]] static NodeRect insideBorder(const NodePayload& payload, const NodeRect& area) noexcept {
        const mdux::core::Px band = fittedTo(faceLookOf(payload), area).stroke;
        return NodeRect{.x = area.x + band, .y = area.y + band, .width = area.width - 2 * band, .height = area.height - 2 * band};
    }

    /// The radius of the border's inner edge: the face's, less the band.
    [[nodiscard]] static mdux::core::Px innerRadius(const NodePayload& payload, const NodeRect& area) noexcept {
        const FaceLook fitted = fittedTo(faceLookOf(payload), area);
        return fitted.radius > fitted.stroke ? fitted.radius - fitted.stroke : mdux::core::Px{0};
    }

    /// How many primitives the marks recorded, for `FrameStats::rects`.
    [[nodiscard]] std::uint32_t recorded() const noexcept {
        return recorded_;
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> draw(InteractionState state) noexcept {
        switch (state) {
            case InteractionState::Enabled:
                return {};
            case InteractionState::Disabled:
                return scrim(neutral, 0xB0).and_then([&] {
                    return strike(neutral, 0xFF);
                });
            case InteractionState::Focused:
                return halo().and_then([&] {
                    return outline(primary, heavy);
                });
            case InteractionState::Pressed:
                return halo().and_then([&] {
                    return scrim(primary, 0x66);
                }).and_then([&] {
                    return outline(primary, light);
                });
            case InteractionState::Selected:
                return outline(primary, light).and_then([&] {
                    return leadingBar(primary);
                });
            case InteractionState::Invalid:
                return outline(fault, light).and_then([&] {
                    return footBar(fault);
                });
        }
        return mdux::core::err(ScreenError::UnknownInteractionState);
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> draw(DataQuality quality) noexcept {
        switch (quality) {
            case DataQuality::Valid:
                return {};
            case DataQuality::Stale:
                return scrim(neutral, 0xA0).and_then([&] {
                    return outline(neutral, light);
                });
            case DataQuality::Invalid:
                return strike(fault, 0xFF).and_then([&] {
                    return crossStrike(fault);
                });
            case DataQuality::OutOfRange:
                return outline(alert, heavy).and_then([&] {
                    return headBar(alert);
                });
        }
        return mdux::core::err(ScreenError::UnknownDataQuality);
    }

    /// The smallest node the marks can be drawn in without hiding it or being confused with one
    /// another: the heavy band on each side and four pixels of content between, so the light and heavy
    /// outlines are never clamped to the same width and the node is never wholly covered by its mark.
    [[nodiscard]] bool fits() const noexcept {
        return rect_.width >= minimumSide && rect_.height >= minimumSide;
    }

private:
    static constexpr std::string_view neutral = "Theme.Colors.Neutral";
    static constexpr std::string_view primary = "Theme.Colors.PrimaryAction";
    static constexpr std::string_view fault   = "Theme.Colors.Fault";
    static constexpr std::string_view alert   = "Theme.Colors.Alert";
    static constexpr std::string_view title       = "Theme.Colors.Title";
    static constexpr std::string_view background  = "Theme.Colors.TopbarBackground";
    static constexpr mdux::core::Px   heavy   = 4;
    static constexpr float            enoughContrast = 0.25F;
    static constexpr mdux::core::Px   light   = 2;
    static constexpr mdux::core::Px   minimumSide = 2 * heavy + 4;

    // `fits()` guarantees every band below is whole, so a band is exactly what was asked for.
    [[nodiscard]] static constexpr mdux::core::Px band(mdux::core::Px wanted) noexcept {
        return wanted;
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> lift(mdux::core::ResultVoid<mdux::draw::DrawError> recorded) noexcept {
        if (!recorded.has_value()) {
            return mdux::core::err(ScreenError::BudgetExhausted);
        }
        ++recorded_;
        return {};
    }

    /// A `RegionSelector`'s regions lie over a picture, against whose pixels no mark colour can be chosen, so a
    /// focus or press first lays a band of the ground's own colour for the mark to be seen on (#549). Nothing on
    /// any other node.
    [[nodiscard]] mdux::core::ResultVoid<ScreenError> halo() noexcept {
        if (!std::holds_alternative<RegionSelectorSpec>(payload_)) {
            return {};
        }
        const auto colour = stateColour(theme_, unshownTabToken, 0xFF);
        if (!colour.has_value()) {
            return mdux::core::err(colour.error());
        }
        return lift(list_.addBorder(rect_, radius(), regionHaloWidth, *colour));
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> scrim(std::string_view token, std::uint8_t alpha) noexcept {
        const auto colour = markColour(token, alpha);
        if (!colour.has_value()) {
            return mdux::core::err(colour.error());
        }
        return lift(list_.addRoundedRect(rect_, radius(), *colour));
    }

    /// The corner radius of the area the marks are drawn in, so a scrim and an outline follow a rounded
    /// button's corners instead of painting its ground square (#524).
    [[nodiscard]] mdux::core::Px radius() const noexcept {
        return radius_;
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> outline(std::string_view token, mdux::core::Px thickness) noexcept {
        const auto colour = markColour(token, 0xFF);
        if (!colour.has_value()) {
            return mdux::core::err(colour.error());
        }
        return lift(list_.addBorder(rect_, radius(), band(thickness), *colour));
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> bar(std::string_view token, mdux::core::Rect where) noexcept {
        const auto colour = markColour(token, 0xFF);
        if (!colour.has_value()) {
            return mdux::core::err(colour.error());
        }
        return lift(list_.addSolidRect(where, *colour));
    }

    // A bar spans the straight part of an edge, not its rounded corners (#524): `radius_` is the inner radius of a
    // button's border, and a bar reaching the corner of `rect_` would leave the rounded interior there.
    [[nodiscard]] mdux::core::ResultVoid<ScreenError> leadingBar(std::string_view token) noexcept {
        return bar(token, {node_.mirrored ? rect_.right() - band(heavy) : rect_.x, rect_.y + radius_, band(heavy), rect_.height - 2 * radius_});
    }
    [[nodiscard]] mdux::core::ResultVoid<ScreenError> footBar(std::string_view token) noexcept {
        const auto thickness = band(heavy);
        return bar(token, {rect_.x + radius_, rect_.bottom() - thickness, rect_.width - 2 * radius_, thickness});
    }
    [[nodiscard]] mdux::core::ResultVoid<ScreenError> headBar(std::string_view token) noexcept {
        return bar(token, {rect_.x + radius_, rect_.y, rect_.width - 2 * radius_, band(heavy)});
    }

    [[nodiscard]] mdux::core::ResultVoid<ScreenError> strike(std::string_view token, std::uint8_t alpha) noexcept {
        const auto colour = markColour(token, alpha);
        if (!colour.has_value()) {
            return mdux::core::err(colour.error());
        }
        // Inset by one pixel at each end, which is half the stroke: a two-pixel line centred on a
        // corner would put its vertices outside the node, over a neighbour.
        // And by the corner radius on a rounded face (#524), so the line's ends stay inside the interior.
        const auto in = static_cast<float>(1 + radius_);
        return lift(list_.addLine({static_cast<float>(rect_.x) + in, static_cast<float>(rect_.bottom()) - in},
                                  {static_cast<float>(rect_.right()) - in, static_cast<float>(rect_.y) + in},
                                  2.0F,
                                  *colour));
    }

    /// The falling diagonal, which with `strike()` makes a cross.
    [[nodiscard]] mdux::core::ResultVoid<ScreenError> crossStrike(std::string_view token) noexcept {
        const auto colour = markColour(token, 0xFF);
        if (!colour.has_value()) {
            return mdux::core::err(colour.error());
        }
        const auto in = static_cast<float>(1 + radius_);
        return lift(list_.addLine({static_cast<float>(rect_.x) + in, static_cast<float>(rect_.y) + in},
                                  {static_cast<float>(rect_.right()) - in, static_cast<float>(rect_.bottom()) - in},
                                  2.0F,
                                  *colour));
    }

    /// The tokens the node is seen against: its own face when it has one - one token for most
    /// components, the shown state's for a `StatusIndicator` - and, for a node with no opaque face of its
    /// own (a `Clock`, a `VulkanViewport`, and the partly transparent field of a live reading or
    /// trace), every earlier `Panel` it overlaps, because it is seen against whatever was drawn
    /// beneath it. Where no such panel covers it whole and the node names no colour of its own here,
    /// the clear ground (`Background`, #432) shows beneath it and is one of those faces. A live
    /// reading or trace is not judged against the ground: its own token is what the mark is held to.
    template <typename Visitor>
    void forEachFaceToken(Visitor&& visit) const noexcept {
        bool faced   = true;
        bool ownInk  = false;
        if (const auto* spec = std::get_if<ButtonSpec>(&payload_)) {
            visit(spec->colorToken);
        } else if (const auto* iconButton = std::get_if<IconButtonSpec>(&payload_)) {
            visit(iconButton->colorToken);
        } else if (const auto* group = std::get_if<ButtonGroupSpec>(&payload_)) {
            visit(group->colorToken);
        } else if (std::holds_alternative<DialogSpec>(payload_) || std::holds_alternative<PagedSpec>(payload_) || std::holds_alternative<MenuSpec>(payload_)) {
            visit(faceBorderToken);
        } else if (const auto* card = std::get_if<CardSpec>(&payload_)) {
            visit(card->colorToken);
        } else if (std::holds_alternative<RegionSelectorSpec>(payload_)) {
            visit(unshownTabToken);  // the halo a focus or press mark is drawn on (#549)
        } else if (const auto* choice = std::get_if<ChoiceSpec>(&payload_)) {
            visit(choice->colorToken);
        } else if (const auto* range = std::get_if<RangeSpec>(&payload_)) {
            visit(range->colorToken);
        } else if (const auto* limit = std::get_if<LimitSpec>(&payload_)) {
            visit(limit->colorToken);
        } else if (const auto* selection = std::get_if<SelectionSpec>(&payload_)) {
            visit(selection->colorToken);
        } else if (const auto* critical = std::get_if<CriticalButtonSpec>(&payload_)) {
            visit(critical->colorToken);
        } else if (const auto* confirmed = std::get_if<ConfirmSpec>(&payload_)) {
            visit(confirmed->colorToken);
        } else if (std::holds_alternative<KeyboardSpec>(payload_) || std::holds_alternative<QuantitySpec>(payload_)) {
            visit(keyFaceToken);
        } else if (const auto* input = std::get_if<TextInputSpec>(&payload_)) {
            // The fill it is drawn on since #432, not its ink - selected by the very function the
            // drawing path uses, so a mark is judged against the field that is drawn. When no field
            // can be drawn the frame is refused as `FieldNotLegible`; nothing is visited. A deferred
            // input draws no field at all, so it is seen against what lies beneath it, like a node
            // with no face.
            if (!inputDrawn_) {
                faced = false;
            } else if (const auto fillToken = inputFillTokenFor(theme_, input->colorToken); fillToken.has_value()) {
                visit(*fillToken);
            }
        } else if (const auto* number = std::get_if<NumericDisplaySpec>(&payload_)) {
            // A live reading's field is drawn at partial coverage, so the panel shows through it. An
            // unbound one is an opaque field in its own token, a face like a button's (#455).
            visit(number->colorToken);
            faced  = !liveContent_;
            ownInk = liveContent_;
        } else if (const auto* duration = std::get_if<DurationSpec>(&payload_)) {
            // As a reading: a dimmed field once bound, an opaque one before.
            visit(duration->colorToken);
            faced  = !liveContent_;
            ownInk = liveContent_;
        } else if (const auto* traceSpec = std::get_if<SignalTraceSpec>(&payload_)) {
            visit(traceSpec->colorToken);
            faced  = !liveContent_;
            ownInk = liveContent_;
        } else if (const auto* sweepSpec = std::get_if<SweepSpec>(&payload_)) {
            // Names, grid and traces over whatever is beneath.
            visit(sweepInkToken);
            for (const std::string_view token : sweepSpec->colorTokens) {
                visit(token);
            }
            faced = false;
        } else if (const auto* table = std::get_if<TableSpec>(&payload_)) {
            // An opaque face when its rows are drawn; with none it draws nothing at all (#492).
            if (liveContent_) {
                visit(table->colorToken);
            } else {
                faced = false;
            }
        } else if (const auto* date = std::get_if<DateTimeSpec>(&payload_)) {
            // An opaque face when a value is drawn; with none it draws nothing at all (#489).
            if (liveContent_) {
                visit(date->colorToken);
            } else {
                faced = false;
            }
        } else if (const auto* chart = std::get_if<ChartSpec>(&payload_)) {
            // A frame, axes and plotted marks over whatever is beneath.
            visit(chart->axisColorToken);
            for (const std::string_view token : chart->colorTokens) {
                visit(token);
            }
            faced = false;
        } else if (const auto* scalar = std::get_if<ScalarSpec>(&payload_)) {
            // A frame and a fill over whatever is beneath.
            visit(scalar->colorToken);
            faced = false;
        } else if (const auto* symbol = std::get_if<IconSpec>(&payload_)) {
            // A symbol is partly its own colour and partly whatever is beneath it.
            visit(symbol->colorToken);
            faced = false;
        } else if (const auto* device = std::get_if<DeviceStatusSpec>(&payload_)) {
            // An opaque face always: the shown state's, or the neutral one when none is shown.
            visit(shownState_ != nullptr ? deviceStatusToken(*device, shownState_->state) : deviceStatusNeutralToken);
        } else if (const auto* status = std::get_if<StatusIndicatorSpec>(&payload_)) {
            // The face of the state being shown, which is the only one on the display. Judging the
            // mark against every colour the indicator could take left no token clear of all of them
            // and refused the whole frame (#455). A deferred indicator draws no face at all.
            if (shownState_ != nullptr && shownState_->state < status->colorTokens.size()) {
                visit(status->colorTokens[shownState_->state]);
            } else {
                faced = false;
            }
        } else {
            faced = false;
        }
        if (faced) {
            return;
        }
        // No opaque face of its own: the node is seen against whatever was drawn beneath it.
        bool covered = std::holds_alternative<PanelSpec>(payload_) || std::holds_alternative<DividerSpec>(payload_)
                       || std::holds_alternative<ImageSpec>(payload_);
        for (const CompiledNode& earlier : screen_.nodes) {
            if (&earlier == &node_) {
                break;
            }
            if (!shownTogether(earlier, node_)) {
                continue;
            }
            const std::string_view backing = backingTokenOf(earlier);
            // Any overlap counts, not only containment: the mark is seen over the part that overlaps.
            if (!backing.empty() && earlier.bounds.x < node_.bounds.x + node_.bounds.width && node_.bounds.x < earlier.bounds.x + earlier.bounds.width
                && earlier.bounds.y < node_.bounds.y + node_.bounds.height && node_.bounds.y < earlier.bounds.y + earlier.bounds.height) {
                visit(backing);
                covered = covered
                          || (earlier.bounds.x <= node_.bounds.x && earlier.bounds.y <= node_.bounds.y
                              && earlier.bounds.x + earlier.bounds.width >= node_.bounds.x + node_.bounds.width
                              && earlier.bounds.y + earlier.bounds.height >= node_.bounds.y + node_.bounds.height);
            }
        }
        if (!covered && !ownInk) {
            visit(std::string_view{"Theme.Colors.Background"});
        }
    }

    [[nodiscard]] static float luma(const std::array<float, 4>& colour) noexcept {
        return 0.2126F * colour[0] + 0.7152F * colour[1] + 0.0722F * colour[2];
    }

    /// The smallest luma difference between `candidate` and any colour the node's face can be.
    [[nodiscard]] float contrastWithFace(std::string_view candidate) const noexcept {
        const auto mark = theme_.resolve(candidate);
        if (!mark.has_value()) {
            return 0.0F;
        }
        float worst = 1.0F;
        forEachFaceToken([&](std::string_view faceToken) noexcept {
            if (const auto face = theme_.resolve(faceToken); face.has_value()) {
                worst = std::min(worst, std::abs(luma(*mark) - luma(*face)));
            }
        });
        return worst;
    }

    /// Whether the node is a live reading, trace or scalar indicator that no earlier `Panel` covers whole,
    /// so the clear ground shows through it.
    [[nodiscard]] bool liveOnClearGround() const noexcept {
        // A scalar indicator (#490) is a one-pixel frame and a fill: nearly all of a mark lies over what is beneath.
        const bool live = liveContent_ && (std::holds_alternative<NumericDisplaySpec>(payload_) || std::holds_alternative<SignalTraceSpec>(payload_)
                                           || std::holds_alternative<DurationSpec>(payload_));
        if (!live && !std::holds_alternative<ScalarSpec>(payload_) && !std::holds_alternative<ChartSpec>(payload_)
            && !std::holds_alternative<SweepSpec>(payload_)) {
            return false;
        }
        for (const CompiledNode& earlier : screen_.nodes) {
            if (&earlier == &node_) {
                break;
            }
            if (shownTogether(earlier, node_) && !backingTokenOf(earlier).empty() && earlier.bounds.x <= node_.bounds.x && earlier.bounds.y <= node_.bounds.y
                && earlier.bounds.x + earlier.bounds.width >= node_.bounds.x + node_.bounds.width
                && earlier.bounds.y + earlier.bounds.height >= node_.bounds.y + node_.bounds.height) {
                return false;
            }
        }
        return true;
    }

    /// The smallest luma difference between `candidate` and any surface behind a live node: the clear
    /// ground, and every earlier `Panel` that covers part of it.
    [[nodiscard]] float contrastWithBacking(std::string_view candidate) const noexcept {
        const auto mark = theme_.resolve(candidate);
        if (!mark.has_value()) {
            return 0.0F;
        }
        float      worst = 1.0F;
        const auto judge = [&](std::string_view surfaceToken) noexcept {
            if (const auto surface = theme_.resolve(surfaceToken); surface.has_value()) {
                worst = std::min(worst, std::abs(luma(*mark) - luma(*surface)));
            }
        };
        judge("Theme.Colors.Background");
        for (const CompiledNode& earlier : screen_.nodes) {
            if (&earlier == &node_) {
                break;
            }
            const std::string_view backing = backingTokenOf(earlier);
            if (!backing.empty() && earlier.bounds.x < node_.bounds.x + node_.bounds.width && node_.bounds.x < earlier.bounds.x + earlier.bounds.width
                && earlier.bounds.y < node_.bounds.y + node_.bounds.height && node_.bounds.y < earlier.bounds.y + earlier.bounds.height) {
                judge(backing);
            }
        }
        return worst;
    }

    /// The token a mark is drawn in. A state names the colour that *means* it, but a mark in the very
    /// colour of the face it qualifies is invisible - a `Focused` outline on a `PrimaryAction` button,
    /// an `Invalid` outline on a `Fault` one - so when the preferred colour does not stand clear of
    /// the face, the more contrasting of the title and background tokens is used instead. The shape
    /// still carries the state; this keeps it readable.
    ///
    /// Candidates are theme tokens only, deliberately: a theme in which nothing stands clear is a
    /// theme defect the refusal reports, and a built-in black or white would hide it (#432 tried
    /// that and `theme-state-not-legible` caught it).
    ///
    /// A live reading or trace on the clear ground first looks for a token that stands clear of both
    /// its own colour and that ground, `Neutral` included: its field is nearly transparent, so a mark
    /// that only clears the digits can vanish into the ground (`TopbarBackground` on the light one).
    /// Where no token clears both, what lies behind decides, since almost all of the mark lies over it
    /// (the ground, and any panel covering part of the node): the state's own colour if it clears all
    /// of them, otherwise the token that clears them most, and a refusal if none does.
    ///
    /// The darker `ScoreDigits` and `Fault` of #432
    /// sit close in luma, so an `Invalid` mark over a `ScoreDigits` readout drawn *on a light panel*
    /// finds no token that clears both and is refused; ADR-032 records it.
    [[nodiscard]] std::optional<std::string_view> ink(std::string_view preferred) const noexcept {
        if (liveOnClearGround()) {
            for (const std::string_view candidate : {preferred, title, background, neutral}) {
                if (contrastWithFace(candidate) >= enoughContrast && contrastWithBacking(candidate) >= enoughContrast) {
                    return candidate;
                }
            }
            std::string_view onBacking = preferred;
            if (contrastWithBacking(preferred) < enoughContrast) {
                for (const std::string_view candidate : {title, background, neutral}) {
                    if (contrastWithBacking(candidate) > contrastWithBacking(onBacking)) {
                        onBacking = candidate;
                    }
                }
            }
            if (contrastWithBacking(onBacking) < enoughContrast) {
                return std::nullopt;
            }
            return onBacking;
        }
        if (contrastWithFace(preferred) >= enoughContrast) {
            return preferred;
        }
        std::string_view best      = preferred;
        float            bestScore = contrastWithFace(preferred);
        for (const std::string_view candidate : {title, background}) {
            const float score = contrastWithFace(candidate);
            if (score > bestScore) {
                best      = candidate;
                bestScore = score;
            }
        }
        // None stands clear: refused, because a state whose mark cannot be seen reads as the default,
        // and a disabled control that looks enabled is the hazard this exists to prevent.
        if (bestScore < enoughContrast) {
            return std::nullopt;
        }
        return best;
    }

    /// A draw colour for a mark preferring `token`, or why none can be seen.
    [[nodiscard]] mdux::core::Result<mdux::core::ColorRgba8, ScreenError> markColour(std::string_view token, std::uint8_t alpha) const noexcept {
        const auto chosen = ink(token);
        if (!chosen.has_value()) {
            return mdux::core::err(ScreenError::StateNotLegible);
        }
        return stateColour(theme_, *chosen, alpha);
    }

    mdux::draw::DrawList& list_;
    mdux::core::Rect      rect_;
    mdux::core::Px        radius_{0};
    const ScreenPackage&  screen_;
    const CompiledNode&   node_;
    const NodePayload&    payload_;
    const ThemeBinding&   theme_;
    bool                  inputDrawn_;
    const StatusSlot*     shownState_;
    bool                  liveContent_;
    std::uint32_t         recorded_{0};
};

/// A table's or list's shown page: header, rows, each cell's data quality, and the pager.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordTable(mdux::draw::DrawList& list,
                                                              const ScreenPackage&  screen,
                                                              const CompiledNode&   node,
                                                              const TableSpec&      spec,
                                                              const TableSlot&      slot,
                                                              const TextBinding&    text,
                                                              const ThemeBinding&   theme,
                                                              FrameStats&           stats) noexcept {
    const auto colour = theme.resolve(spec.colorToken);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face = quantise(*colour);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    if (const auto drawn = recordSolid(list, node.bounds, face, stats); !drawn.has_value()) {
        return drawn;
    }
    const std::size_t columns = tableColumns(spec);
    if (spec.kind == TableKind::Table) {
        for (std::size_t column = 0; column < columns; ++column) {
            const NodeRect box = facing(node, tableLabel(tableHeaderCell(spec, node.bounds, column)));
            if (const auto drawn = recordCaptionedField(list, text, box, spec.columnKeys[column], *colour, theme, stats, node.mirrored); !drawn.has_value()) {
                return drawn;
            }
        }
        const NodeRect body = tableBody(spec, node.bounds);
        if (const auto drawn = recordSolid(list, NodeRect{body.x, body.y - tableHeaderRule, body.width, tableHeaderRule}, *ink, stats); !drawn.has_value()) {
            return drawn;
        }
    }
    for (std::uint32_t row = 0; row < spec.rowsPerPage; ++row) {
        // A rule under every row, filled or not, so a value is never read along another row.
        const NodeRect strip = tableRow(spec, node.bounds, row);
        if (const auto drawn = recordSolid(list, NodeRect{strip.x, strip.y + strip.height - 1, strip.width, 1}, *ink, stats); !drawn.has_value()) {
            return drawn;
        }
        const std::uint64_t shown = static_cast<std::uint64_t>(slot.first) + row;
        if (shown >= slot.rows) {
            continue;
        }
        for (std::size_t column = 0; column < columns; ++column) {
            const TableCell& cell = slot.cells[static_cast<std::size_t>(shown) * columns + column];
            const NodeRect   area = facing(node, tableCell(spec, node.bounds, row, column));
            const NodeRect   box  = facing(node, tableLabel(tableCell(spec, node.bounds, row, column)));
            if (cell.value.has_value()) {
                const auto value = static_cast<std::uint64_t>(*cell.value);
                if (spec.columnKinds[column] == CellKind::Numeric) {
                    const std::string_view rendering = spec.templatePatterns[tableNumericIndex(spec, column)];
                    const std::size_t      before    = list.vertices().size();
                    if (const auto recorded =
                            recordNumeric(list, *text.font(), toRect(box), rendering, *cell.value, *ink, text.windowAt(0), numberFormatOf(text));
                        !recorded.has_value()) {
                        return mdux::core::err(asScreenError(recorded.error()));
                    }
                    if (!readingFitsNode(list, before, box)) {
                        return mdux::core::err(ScreenError::ReadingOverflowsNode);
                    }
                    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
                    stats.steps += static_cast<std::uint32_t>(rendering.size());
                } else {
                    const auto words = spec.columnKinds[column] == CellKind::Text ? spec.textKeys : spec.stateKeys;
                    if (value >= words.size()) {
                        return mdux::core::err(ScreenError::TableCellOutOfRange);
                    }
                    if (const auto drawn = recordCaptionedField(list, text, box, words[value], *colour, theme, stats, node.mirrored); !drawn.has_value()) {
                        return drawn;
                    }
                }
            }
            if (cell.quality.value_or(0) != 0) {
                StateMarks marks{list, screen, node, area, theme, false, nullptr, true};
                if (!marks.fits()) {
                    return mdux::core::err(ScreenError::StateNodeTooSmall);
                }
                if (const auto drawn = marks.draw(static_cast<DataQuality>(*cell.quality)); !drawn.has_value()) {
                    return drawn;
                }
                stats.rects += marks.recorded();
                ++stats.decorated;
            }
            ++stats.steps;
        }
    }
    if (!tablePaged(spec)) {
        return {};
    }
    // A button with nowhere to go keeps its chevron and loses its outline, as a selection's does.
    for (const bool forward : {false, true}) {
        const NodeRect area = facing(node, tableButton(node.bounds, forward));
        if (tablePage(spec, slot.rows, slot.first, forward).has_value()) {
            if (const auto outline = list.addBorder({area.x + 2, area.y + 2, area.width - 4, area.height - 4}, 4, 2, *ink); !outline.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        }
        if (const auto drawn =
                recordChevron(list, area.x + area.width / 2, area.y + area.height / 2, forward != node.mirrored ? Chevron::Right : Chevron::Left, *ink, stats);
            !drawn.has_value()) {
            return drawn;
        }
    }
    if (const auto outline = list.addBorder(toRect(tableTrack(node.bounds)), 0, 1, *ink); !outline.has_value()) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    ++stats.rects;
    ++stats.steps;
    return recordSolid(list, facing(node, tableThumb(spec, node.bounds, slot.rows, slot.first)), *ink, stats);
}

}  // namespace

/**
 * @brief The marks of a bound duration (#545, ADR-080): which way it counts, then whether it is stopped or expired.
 *
 * Each is told apart by its shape and never by colour alone (ADR-034): a triangle pointing up for time elapsed and
 * down for time remaining, two bars for a stopped display, and a solid square inside a frame for an expired one. A
 * running display has nothing in its second cell. At most nine rectangles, which is what `mdux.medui.cost` counts.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordDurationMarks(mdux::draw::DrawList&  list,
                                                                      const NodeRect&        node,
                                                                      const DurationLayout&  layout,
                                                                      DurationMeaning        meaning,
                                                                      DurationRun            run,
                                                                      mdux::core::ColorRgba8 colour,
                                                                      FrameStats&            stats) noexcept {
    // A node built by hand can be smaller than its marks, which would then lie over a neighbour.
    if (layout.status.x + layout.status.width > node.x + node.width || layout.status.y + layout.status.height > node.y + node.height) {
        return mdux::core::err(ScreenError::ReadingOverflowsNode);
    }
    bool       recorded = true;
    const auto solid    = [&](const NodeRect& rect) noexcept {
        recorded = recorded && list.addSolidRect(toRect(rect), colour).has_value();
        ++stats.rects;
    };
    const NodeRect& direction = layout.direction;
    for (std::int32_t row = 0; row < 4; ++row) {
        const std::int32_t step  = meaning == DurationMeaning::Elapsed ? row : 3 - row;
        const std::int32_t width = direction.width * (step + 1) / 4;
        const std::int32_t from  = direction.height * row / 4;
        solid({.x = direction.x + (direction.width - width) / 2, .y = direction.y + from, .width = width, .height = direction.height * (row + 1) / 4 - from});
    }
    const NodeRect& status = layout.status;
    if (run == DurationRun::Stopped) {
        const std::int32_t width = std::max<std::int32_t>(2, status.width * 3 / 10);
        solid({.x = status.x, .y = status.y, .width = width, .height = status.height});
        solid({.x = status.x + status.width - width, .y = status.y, .width = width, .height = status.height});
    } else if (run == DurationRun::Expired) {
        solid(status);
        solid({.x = node.x, .y = node.y, .width = node.width, .height = durationFrame});
        solid({.x = node.x, .y = node.y + node.height - durationFrame, .width = node.width, .height = durationFrame});
        solid({.x = node.x, .y = node.y + durationFrame, .width = durationFrame, .height = node.height - 2 * durationFrame});
        solid({.x = node.x + node.width - durationFrame, .y = node.y + durationFrame, .width = durationFrame, .height = node.height - 2 * durationFrame});
    }
    if (!recorded) {
        return mdux::core::err(ScreenError::BudgetExhausted);
    }
    return {};
}

/// The values a locale's clock layout takes from a civil time (#496). False for a slot it does not know.
[[nodiscard]] bool clockValues(const mdux::text::TextMessage& message, const CivilTime& now, std::span<std::int64_t> values) noexcept {
    if (message.slots.size() > values.size()) {
        return false;
    }
    for (std::size_t index = 0; index < message.slots.size(); ++index) {
        const std::string_view name = message.slots[index].name;
        if (name == "hour12") {
            values[index] = ((now.hour + 11) % 12) + 1;
        } else if (name == "minute") {
            values[index] = now.minute;
        } else if (name == "second") {
            values[index] = now.second;
        } else if (name == "period") {
            values[index] = now.hour >= 12 ? 1 : 0;
        } else if (name == "day") {
            values[index] = now.day;
        } else if (name == "month") {
            values[index] = now.month;
        } else if (name == "year") {
            values[index] = now.year;
        } else if (name == "monthName" || name == "monthShort") {
            values[index] = now.month - 1;
        } else if (name == "weekday" || name == "weekdayShort") {
            values[index] = weekdayOf(now.year, now.month, now.day);
        } else {
            return false;
        }
    }
    return true;
}

/**
 * @brief What a bound `TrendChart` adds to the frame `recordChart()` drew (#544, ADR-079): the time labels and
 *        dates of its window, its events and its series.
 *
 * Unbound it adds nothing, so no history is shown against no time. Everything is placed by the sample's own
 * instant. Two samples are joined only where both are measured and no more than `max_interval` apart: nothing is
 * interpolated, held or extended to an edge.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordTrend(mdux::draw::DrawList&       list,
                                                              const ChartSpec&            spec,
                                                              const CompiledNode&         node,
                                                              const TrendSlot&            slot,
                                                              const TextBinding&          text,
                                                              const ThemeBinding&         theme,
                                                              const std::array<float, 4>& axis,
                                                              FrameStats&                 stats) noexcept {
    const mdux::core::ColorRgba8 colour = quantise(axis);
    const NodeRect               plot   = spec.plot;
    const std::int64_t           span   = spec.xMaximum - spec.xMinimum;
    const std::int64_t           startS = slot.window.endS - span;

    // The instant `before` seconds back from the right edge, written in `format` with its left at `left(width)`
    // on the box's row: the widths are the glyphs' own, so a centred or right-aligned time stands where asked.
    const auto written = [&](ClockFormat format, std::int64_t before, NodeRect box, auto&& left) noexcept -> mdux::core::ResultVoid<ScreenError> {
        CivilTime at{};
        if (!civilBefore(slot.window.end, before, at)) {
            return mdux::core::err(ScreenError::InvalidTrendWindow);
        }
        if (localeResolved(format)) {
            const mdux::text::TextMessage* message = text.text()->findMessage(clockMessageId(format));
            if (message == nullptr || message->slots.size() > mdux::text::maxMessageSlots) {
                return mdux::core::err(ScreenError::UnknownTextKey);
            }
            std::array<std::int64_t, mdux::text::maxMessageSlots> values{};
            if (!clockValues(*message, at, values)) {
                return mdux::core::err(ScreenError::ReadingRefused);
            }
            if (std::cmp_greater(message->width, box.width)) {
                return mdux::core::err(ScreenError::TextOverflowsNode);
            }
            box.x     = left(static_cast<std::int32_t>(message->width));
            box.width = static_cast<std::int32_t>(message->width);
            return recordMessage(list, text, *message, std::span{values}.first(message->slots.size()), box, colour, stats);
        }
        const auto extent = measurePattern(*text.font(), rendering(format), PatternKind::Clock, numberFormatOf(text));
        if (!extent.has_value()) {
            return mdux::core::err(asScreenError(extent.error()));
        }
        if (std::cmp_greater(extent->width, box.width)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        box.x     = left(static_cast<std::int32_t>(extent->width));
        box.width = static_cast<std::int32_t>(extent->width);
        const std::size_t vertices = list.vertices().size();
        if (const auto recorded = recordClock(list, *text.font(), toRect(box), format, at, colour, text.windowAt(0), numberFormatOf(text));
            !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        if (!readingFitsNode(list, vertices, box)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - vertices) / 4);
        stats.steps += static_cast<std::uint32_t>(rendering(format).size());
        return {};
    };

    for (const ChartTick& tick : spec.xTicks) {
        const auto drawn = written(spec.timeFormat, -tick.value, tick.label, [&tick](std::int32_t width) noexcept {
            return tick.position - width / 2;
        });
        if (!drawn.has_value()) {
            return drawn;
        }
    }
    // The date at the right edge always, and at the left edge where the span crosses a day: no time on the axis
    // is then of an unnamed day.
    CivilTime start{};
    if (!civilBefore(slot.window.end, span, start)) {
        return mdux::core::err(ScreenError::InvalidTrendWindow);
    }
    if (start.day != slot.window.end.day || start.month != slot.window.end.month || start.year != slot.window.end.year) {
        const NodeRect box = trendDateBox(spec, node.bounds, false);
        if (const auto drawn = written(ClockFormat::DateAbbreviated, span, box, [&box](std::int32_t) noexcept { return box.x; }); !drawn.has_value()) {
            return drawn;
        }
    }
    {
        const NodeRect box = trendDateBox(spec, node.bounds, true);
        if (const auto drawn = written(ClockFormat::DateAbbreviated, 0, box,
                                       [&box](std::int32_t width) noexcept { return box.x + box.width - width; });
            !drawn.has_value()) {
            return drawn;
        }
    }

    const auto shapeOf = [&list, &stats](const ChartShape& shape, mdux::core::ColorRgba8 tint) noexcept -> mdux::core::ResultVoid<ScreenError> {
        for (std::size_t part = 0; part < shape.count; ++part) {
            if (const auto drawn = recordSolid(list, shape.parts[part], tint, stats); !drawn.has_value()) {
                return drawn;
            }
        }
        return {};
    };

    // Events under the series, so that no event line hides a value.
    for (std::size_t index = 0; index < slot.events.size(); ++index) {
        const TrendEvent&  event  = slot.events[index];
        const std::int32_t column = trendColumn(spec, event.atS - startS);
        const std::int32_t top    = trendSymbolTop(spec, index);
        if (const auto drawn = shapeOf(trendSymbol(index, column, top), colour); !drawn.has_value()) {
            return drawn;
        }
        for (std::int32_t y = top + trendSymbolSize; y < plot.y + plot.height; y += 2 * chartDash) {
            const std::int32_t height = std::min(chartDash, plot.y + plot.height - y);
            if (const auto drawn = recordSolid(list, {.x = column, .y = y, .width = 1, .height = height}, colour, stats); !drawn.has_value()) {
                return drawn;
            }
        }
        const NodeRect row = trendEventLabel(spec, node.bounds, index);
        if (const auto drawn = shapeOf(trendSymbol(index, node.bounds.x + trendEventText / 2, row.y + (row.height - trendSymbolSize) / 2), colour);
            !drawn.has_value()) {
            return drawn;
        }
        if (const auto drawn = recordWord(list, text, row, spec.markerKeys[event.marker], colour, stats, false, false); !drawn.has_value()) {
            return drawn;
        }
        const NodeRect time = trendEventTime(spec, node.bounds, index);
        if (const auto drawn = written(spec.timeFormat, slot.window.endS - event.atS, time,
                                       [&time](std::int32_t width) noexcept { return time.x + time.width - width; });
            !drawn.has_value()) {
            return drawn;
        }
    }

    const auto columnOf = [&spec, startS](const TrendSample& sample) noexcept {
        return trendColumn(spec, sample.atS - startS);
    };
    const auto rowOf = [&spec](const TrendSample& sample) noexcept {
        return chartRow(spec, static_cast<double>(sample.value));
    };
    // The lines of every series first, so that no line crosses a marker.
    for (std::size_t series = 0; series < spec.series; ++series) {
        const auto tint = theme.resolve(spec.colorTokens[series]);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        const std::span<const TrendSample> samples = slot.series[series];
        for (std::size_t index = 1; index < samples.size(); ++index) {
            const TrendSample& from = samples[index - 1];
            const TrendSample& to   = samples[index];
            if (from.state != TrendState::Measured || to.state != TrendState::Measured
                || std::cmp_greater(to.atS - from.atS, spec.maxIntervalS)) {
                continue;
            }
            const mdux::draw::Point2F first{static_cast<float>(columnOf(from)) + 0.5F, static_cast<float>(rowOf(from)) + 0.5F};
            const mdux::draw::Point2F second{static_cast<float>(columnOf(to)) + 0.5F, static_cast<float>(rowOf(to)) + 0.5F};
            if (first.x == second.x && first.y == second.y) {
                continue;
            }
            if (const auto recorded = list.addLine(first, second, 1.0F, quantise(*tint)); !recorded.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        }
    }
    for (std::size_t series = 0; series < spec.series; ++series) {
        const auto tint = theme.resolve(spec.colorTokens[series]);
        if (!tint.has_value()) {
            return mdux::core::err(tint.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }
        for (const TrendSample& sample : slot.series[series]) {
            if (sample.state != TrendState::Measured) {
                continue;
            }
            if (const auto drawn = shapeOf(chartMarker(series, columnOf(sample), rowOf(sample)), quantise(*tint)); !drawn.has_value()) {
                return drawn;
            }
        }
        ++stats.charts;
    }
    return {};
}

/// The pixels kept free at the left of a date control's cell.
constexpr std::int32_t dateInset = 4;

[[nodiscard]] constexpr NodeRect dateTextBox(NodeRect cell) noexcept {
    return NodeRect{.x = cell.x + dateInset, .y = cell.y, .width = cell.width - 2 * dateInset, .height = cell.height};
}

/**
 * @brief Draws a date or time control from its slot (#489, ADR-055).
 *
 * Words and layouts are the locale's baked messages; the only digits placed here are in patterns of fixed
 * width, on the baseline of those words. The face is opaque, as a table's is.
 */
[[nodiscard]] mdux::core::ResultVoid<ScreenError> recordDateTime(mdux::draw::DrawList& list,
                                                                 const CompiledNode&   node,
                                                                 const DateTimeSpec&   spec,
                                                                 const DateTimeSlot&   slot,
                                                                 const TextBinding&    text,
                                                                 const ThemeBinding&   theme,
                                                                 FrameStats&           stats) noexcept {
    const DateLocale* const locale = spec.find(text.locale());
    if (locale == nullptr) {
        return mdux::core::err(ScreenError::DateLocaleMismatch);
    }
    const auto colour = theme.resolve(spec.colorToken);
    if (!colour.has_value()) {
        return mdux::core::err(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    const mdux::core::ColorRgba8 face = quantise(*colour);
    const auto                   ink  = theme.inkOnFace(face);
    if (!ink.has_value()) {
        return mdux::core::err(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
    }
    if (const auto drawn = recordSolid(list, node.bounds, face, stats); !drawn.has_value()) {
        return drawn;
    }

    const auto words = [&](std::string_view id, std::span<const std::int64_t> values, NodeRect cell) noexcept -> mdux::core::ResultVoid<ScreenError> {
        const mdux::text::TextMessage* message = text.text()->findMessage(id);
        if (message == nullptr || message->slots.size() > mdux::text::maxMessageSlots) {
            return mdux::core::err(ScreenError::UnknownTextKey);
        }
        return recordMessage(list, text, *message, values, dateTextBox(cell), *ink, stats);
    };
    // Digits stand on the baseline of the words beside them.
    const mdux::text::TextMessage* captions = text.text()->findMessage(spec.kind == DateTimeKind::Calendar ? "calendar.weekday" : "calendar.field");
    if (captions == nullptr) {
        return mdux::core::err(ScreenError::UnknownTextKey);
    }
    const auto digits = [&](std::string_view pattern, std::int64_t value, bool blankLeading, NodeRect cell) noexcept -> mdux::core::ResultVoid<ScreenError> {
        const std::size_t before = list.vertices().size();
        const NodeRect    box    = dateTextBox(cell);
        if (const auto recorded = recordSlot(list,
                                             *text.fontAt(0),
                                             static_cast<mdux::core::Px>(box.x),
                                             static_cast<mdux::core::Px>(box.y) + static_cast<mdux::core::Px>(captions->baseline),
                                             pattern,
                                             value,
                                             blankLeading,
                                             *ink,
                                             text.windowAt(0),
                                             numberFormatOf(text));
            !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        if (!readingFitsNode(list, before, box)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        stats.steps += static_cast<std::uint32_t>(pattern.size());
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
        return {};
    };
    // A button with somewhere to go is outlined; a spent one keeps its chevron alone.
    const auto button = [&](NodeRect area, Chevron points, bool spent) noexcept -> mdux::core::ResultVoid<ScreenError> {
        if (!spent) {
            if (const auto outline = list.addBorder({area.x + 2, area.y + 2, area.width - 4, area.height - 4}, 4, 2, *ink); !outline.has_value()) {
                return mdux::core::err(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
        }
        return recordChevron(list, area.x + area.width / 2, area.y + area.height / 2, points, *ink, stats);
    };

    if (spec.kind == DateTimeKind::Calendar) {
        for (const bool forward : {false, true}) {
            const std::size_t part = forward ? calendarForward : calendarBack;
            if (const auto drawn =
                    button(calendarPart(node.bounds, part), forward ? Chevron::Right : Chevron::Left, !dateTimeStepped(spec, slot, part).has_value());
                !drawn.has_value()) {
                return drawn;
            }
        }
        const std::array<std::int64_t, 2> title{slot.shown.month - 1, slot.shown.year};
        if (const auto drawn = words("calendar.title", title, gridCell(node.bounds, 0, calendarRows, 1, calendarColumns, calendarColumns - 2));
            !drawn.has_value()) {
            return drawn;
        }
        for (std::size_t column = 0; column < calendarColumns; ++column) {
            const std::array<std::int64_t, 1> day{static_cast<std::int64_t>((locale->firstWeekday + column) % calendarColumns)};
            if (const auto drawn = words("calendar.weekday", day, gridCell(node.bounds, 1, calendarRows, column, calendarColumns)); !drawn.has_value()) {
                return drawn;
            }
        }
        for (std::size_t cell = 0; cell < calendarCells; ++cell) {
            const std::uint8_t day = calendarDay(slot.shown, locale->firstWeekday, cell);
            const CivilDate    date{.year = slot.shown.year, .month = slot.shown.month, .day = day};
            // A day outside the range is not written: it cannot be chosen.
            if (day == 0 || !dateInRange(spec, date)) {
                continue;
            }
            const NodeRect area = calendarPart(node.bounds, calendarFirstDayPart + cell);
            if (slot.hasValue && slot.date == date) {
                if (const auto framed = list.addBorder({area.x, area.y, area.width, area.height}, 4, 2, *ink); !framed.has_value()) {
                    return mdux::core::err(ScreenError::BudgetExhausted);
                }
                ++stats.rects;
                ++stats.steps;
            }
            if (const auto drawn = digits("##", day, true, area); !drawn.has_value()) {
                return drawn;
            }
        }
        return {};
    }

    const bool      timed = spec.kind == DateTimeKind::TimePicker;
    const CivilTime now{.year   = timed ? 2000 : slot.date.year,
                        .month  = timed ? std::uint8_t{1} : slot.date.month,
                        .day    = timed ? std::uint8_t{1} : slot.date.day,
                        .hour   = slot.hour,
                        .minute = slot.minute,
                        .second = 0};
    // The whole value, as this locale writes it.
    const NodeRect line = gridCell(node.bounds, 0, pickerRows, 0, 1);
    if (spec.format == ClockFormat::TimeSeconds) {
        const std::size_t before = list.vertices().size();
        const NodeRect    box    = dateTextBox(line);
        if (const auto recorded =
                recordClock(list, *text.fontAt(0), toRect(box), spec.format, now, *ink, text.windowAt(0), numberFormatOf(text));
            !recorded.has_value()) {
            return mdux::core::err(asScreenError(recorded.error()));
        }
        if (!readingFitsNode(list, before, box)) {
            return mdux::core::err(ScreenError::ReadingOverflowsNode);
        }
        stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
    } else {
        const mdux::text::TextMessage*                        message = text.text()->findMessage(clockMessageId(spec.format));
        std::array<std::int64_t, mdux::text::maxMessageSlots> values{};
        if (message == nullptr || !clockValues(*message, now, values)) {
            return mdux::core::err(ScreenError::UnknownTextKey);
        }
        if (const auto drawn = words(clockMessageId(spec.format), std::span{values}.first(message->slots.size()), line); !drawn.has_value()) {
            return drawn;
        }
    }
    for (std::size_t column = 0; column < pickerColumns(spec.kind); ++column) {
        const DateField                   field = pickerFieldAt(spec.kind, *locale, column);
        const std::array<std::int64_t, 1> named{static_cast<std::int64_t>(field)};
        if (const auto drawn = words("calendar.field", named, gridCell(node.bounds, 1, pickerRows, column, pickerColumns(spec.kind)));
            !drawn.has_value()) {
            return drawn;
        }
        for (const bool increase : {true, false}) {
            if (const auto drawn = button(pickerButton(spec.kind, node.bounds, column, increase),
                                          increase ? Chevron::Up : Chevron::Down,
                                          !dateTimeStepped(spec, slot, pickerPart(field, increase)).has_value());
                !drawn.has_value()) {
                return drawn;
            }
        }
        const NodeRect cell = gridCell(node.bounds, 3, pickerRows, column, pickerColumns(spec.kind));
        mdux::core::ResultVoid<ScreenError> written{};
        if (field == DateField::Month && spec.format != ClockFormat::DateNumeric) {
            const std::array<std::int64_t, 1> month{slot.date.month - 1};
            written = words(spec.format == ClockFormat::DateFull ? "calendar.month" : "calendar.monthShort", month, cell);
        } else if (field == DateField::Year) {
            written = digits("####", slot.date.year, false, cell);
        } else {
            const std::int64_t hour  = spec.format == ClockFormat::Time12 ? ((slot.hour + 11) % 12) + 1 : slot.hour;
            const std::int64_t value = field == DateField::Day      ? slot.date.day
                                       : field == DateField::Month  ? slot.date.month
                                       : field == DateField::Hour   ? hour
                                                                    : slot.minute;
            written = digits("##", value, false, cell);
        }
        if (!written.has_value()) {
            return written;
        }
    }
    return {};
}

std::optional<TransitionSpec> transitionOf(const ScreenPackage& screen, std::string_view nodeId) noexcept {
    for (const CompiledNode& node : screen.nodes) {
        if (node.id != nodeId) {
            continue;
        }
        if (const auto* table = std::get_if<TableSpec>(&node.payload); table != nullptr && table->transition.declared()) {
            return table->transition;
        }
        if (const auto* selection = std::get_if<SelectionSpec>(&node.payload); selection != nullptr && selection->transition.declared()) {
            return selection->transition;
        }
        if (const auto* drawer = std::get_if<DrawerSpec>(&node.payload); drawer != nullptr && drawer->transition.declared()) {
            return drawer->transition;
        }
        if (const auto* paged = std::get_if<PagedSpec>(&node.payload); paged != nullptr && paged->transition.declared()) {
            return paged->transition;
        }
    }
    return std::nullopt;
}

bool motionRunning(const ScreenPackage& screen, const MotionView& motion) noexcept {
    if (motion.screenFade.has_value() && transitionFrame(motion.screenFade->transition, motion.screenFade->startMs, motion.nowMs, motion.reducedMotion).running) {
        return true;
    }
    for (const ActiveTransition& active : motion.transitions) {
        const auto spec = transitionOf(screen, active.nodeId);
        if (spec.has_value() && transitionFrame(*spec, active.startMs, motion.nowMs, motion.reducedMotion).running) {
            return true;
        }
    }
    return false;
}

namespace {

/// Whether `binding`, if offered, may stand in a snapshot stamped `stamp` for `screen`.
template <typename Binding>
[[nodiscard]] std::optional<SnapshotError> offeredAgrees(const Binding* binding, const ScreenPackage& screen, const SnapshotStamp& stamp) noexcept {
    if (binding == nullptr) {
        return std::nullopt;
    }
    if (!binding->approvedBy(screen)) {
        return SnapshotError::ForeignBinding;
    }
    if (binding->stamp() != nullptr && *binding->stamp() != stamp) {
        return SnapshotError::Mixed;
    }
    return std::nullopt;
}

/// Whether `binding` holds the value `held` finds, and says it is of the snapshot.
template <typename Binding, typename Held>
[[nodiscard]] std::optional<SnapshotError> requiredHeld(const Binding* binding, Held held) noexcept {
    if (binding == nullptr || !held(*binding)) {
        return SnapshotError::MissingSlot;
    }
    // A stamp that is present was compared with the snapshot's before any slot was asked for.
    return binding->stamp() != nullptr ? std::nullopt : std::optional{SnapshotError::Unstamped};
}

}  // namespace

mdux::core::Result<FrameSnapshot, SnapshotError>
FrameSnapshot::join(const ScreenPackage& screen, const SnapshotStamp* identity, const FrameValues& values, std::optional<std::uint64_t> lastFrame) noexcept {
    if (identity == nullptr) {
        return mdux::core::err(SnapshotError::Absent);
    }
    const SnapshotStamp& stamp = *identity;
    // The frame after the last, and no other: a repeated or skipped number is a frame the host cannot account for.
    if (lastFrame.has_value() && (*lastFrame == std::numeric_limits<std::uint64_t>::max() || stamp.frame != *lastFrame + 1)) {
        return mdux::core::err(SnapshotError::FrameOutOfOrder);
    }
    for (const std::optional<SnapshotError> refused :
         {offeredAgrees(values.readings, screen, stamp),   offeredAgrees(values.status, screen, stamp),     offeredAgrees(values.signals, screen, stamp),
          offeredAgrees(values.viewports, screen, stamp),  offeredAgrees(values.scalars, screen, stamp),    offeredAgrees(values.charts, screen, stamp),
          offeredAgrees(values.trends, screen, stamp),     offeredAgrees(values.tables, screen, stamp),     offeredAgrees(values.alarms, screen, stamp),
          offeredAgrees(values.parameters, screen, stamp), offeredAgrees(values.quantities, screen, stamp), offeredAgrees(values.sweeps, screen, stamp),
          offeredAgrees(values.durations, screen, stamp),  offeredAgrees(values.patients, screen, stamp)}) {
        if (refused.has_value()) {
            return mdux::core::err(*refused);
        }
    }
    for (const RequiredSlot& slot : screen.requiredSlots) {
        const CompiledNode* node = screen.find(slot.nodeId);
        // `validate()` holds the list to the nodes; a package that skipped it requires a value nothing can hold.
        if (node == nullptr || slotKindOf(node->payload) != slot.kind) {
            return mdux::core::err(SnapshotError::MissingSlot);
        }
        const std::string_view       id = node->id;
        std::optional<SnapshotError> refused;
        switch (slot.kind) {
            case SlotKind::Reading:
                refused = requiredHeld(values.readings, [id](const ReadingBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Time:
                refused = requiredHeld(values.readings, [](const ReadingBinding& b) { return b.now() != nullptr; });
                break;
            case SlotKind::Status:
                refused = requiredHeld(values.status, [id](const StatusBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Signal: {
                // `slotKindOf()` gave this kind for this payload, so the alternative is held; asked without a throwing get.
                const auto* const      spec   = std::get_if<SignalTraceSpec>(&node->payload);
                const std::string_view stream = spec != nullptr ? spec->streamSource : std::string_view{};
                refused = requiredHeld(values.signals, [stream](const SignalBinding& b) { return b.find(stream) != nullptr; });
                break;
            }
            case SlotKind::Viewport: {
                const auto* const      spec   = std::get_if<VulkanViewportSpec>(&node->payload);
                const std::string_view stream = spec != nullptr ? spec->streamSource : std::string_view{};
                refused = requiredHeld(values.viewports, [stream](const ViewportBinding& b) { return b.find(stream) != nullptr; });
                break;
            }
            case SlotKind::Scalar:
                refused = requiredHeld(values.scalars, [id](const ScalarBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Chart: {
                const auto* const spec   = std::get_if<ChartSpec>(&node->payload);
                const std::size_t series = spec != nullptr ? spec->series : 0;
                refused = requiredHeld(values.charts, [id, series](const ChartBinding& b) {
                    for (std::size_t index = 0; index < series; ++index) {
                        if (b.find(id, index) == nullptr) {
                            return false;
                        }
                    }
                    return series > 0;
                });
                break;
            }
            case SlotKind::Trend:
                refused = requiredHeld(values.trends, [id](const TrendBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Table:
                refused = requiredHeld(values.tables, [id](const TableBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Alarm:
                refused = requiredHeld(values.alarms, [id](const AlarmBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Parameter:
                refused = requiredHeld(values.parameters, [id](const ParameterBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Quantity:
                refused = requiredHeld(values.quantities, [id](const QuantityBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Sweep: {
                const auto* const                       spec    = std::get_if<SweepSpec>(&node->payload);
                const std::span<const std::string_view> streams = spec != nullptr ? spec->streamSources : std::span<const std::string_view>{};
                refused = requiredHeld(values.sweeps, [streams](const SweepBinding& b) {
                    for (const std::string_view stream : streams) {
                        if (b.find(stream) == nullptr) {
                            return false;
                        }
                    }
                    return !streams.empty();
                });
                break;
            }
            case SlotKind::Duration:
                refused = requiredHeld(values.durations, [id](const DurationBinding& b) { return b.find(id) != nullptr; });
                break;
            case SlotKind::Patient:
                refused = requiredHeld(values.patients, [id](const PatientBinding& b) { return b.find(id) != nullptr; });
                break;
        }
        if (refused.has_value()) {
            return mdux::core::err(*refused);
        }
    }
    return FrameSnapshot{screen.id, stamp};
}

mdux::core::Result<FrameStats, ScreenError> render(const ScreenPackage&    screen,
                                                   mdux::draw::DrawList&   list,
                                                   const LocaleBinding&    languages,
                                                   const ImageBinding&     image,
                                                   const SignalBinding&    signals,
                                                   const ReadingBinding&   readings,
                                                   const StatusBinding&    status,
                                                   const TextInputBinding& inputs,
                                                   const ViewportBinding&  viewports,
                                                   const ThemeBinding&     theme,
                                                   const StateBinding&     states,
                                                   const ChoiceBinding&    choices,
                                                   const RangeBinding&     ranges,
                                                   const SelectionBinding& selections,
                                                   const ScalarBinding&    scalars,
                                                   const ChartBinding&     charts,
                                                   const TableBinding&     tables,
                                                   const KeyboardView&     keyboards,
                                                   const DateTimeBinding&  dates,
                                                   const MotionView&       motion,
                                                   const AlarmBinding&     alarms,
                                                   const ParameterBinding& parameters,
                                                   const PageBinding&      pages,
                                                   const NoticeQueue&      notices,
                                                   const ConfirmView&      confirm,
                                                   const QuantityBinding&  quantities,
                                                   const QuantityView&     quantityEntry,
                                                   const LimitBinding&     limits,
                                                   const LimitView&        limitEdit,
                                                   const SweepBinding&     sweeps,
                                                   const TrendBinding&     trends,
                                                   const DurationBinding&  durations,
                                                   const PatientBinding&   patients,
                                                   const LockBinding&      locks,
                                                   const LockView&         unlocking,
                                                   const FrameSnapshot&    snapshot) noexcept {
    // Taken before anything is recorded: every refusal below rolls back to here, so a frame is
    // whole or absent. A half-drawn frame on a medical display is the worst outcome available,
    // because it looks like a reading.
    const mdux::draw::DrawList::Marker start = list.mark();

    const auto refuse = [&list, &start](ScreenError error) {
        // The rollback cannot fail for a marker this function took from this list moments ago; the
        // result is discarded rather than checked because there is no second recovery to attempt,
        // and the error being returned is the one the caller needs.
        static_cast<void>(list.rollback(start));
        return mdux::core::err(error);
    };

    // A role variant is drawn for the role it was compiled for and no other (#550): the gated words and controls of
    // another role are not on this frame, and neither are these on theirs.
    if (roleRefused(screen, locks)) {
        return refuse(ScreenError::RoleNotStated);
    }

    // The one selection of the frame (#557): its text package, number format, keyboard layout, date order and
    // arrangement are this member's and no other.
    const TextBinding& text = languages.text();
    // A binding retains the identity create() authenticated. Re-checking it against the target
    // screen closes the cross-screen substitution path without rehashing or allocating. It is the whole set
    // the screen approved, not only the member selected.
    if (!languages.approvedBy(screen)) {
        return refuse(ScreenError::PackageNotApproved);
    }
    // A right-to-left locale is only legible on the right-to-left arrangement (ADR-056). The converse
    // is admitted: the mirrored arrangement may be drawn with a left-to-right locale to prove layout.
    if (!languages.admits(screen.direction)) {
        return refuse(ScreenError::LayoutDirectionMismatch);
    }
    // Input state that was begun in another locale than this frame's is not this frame's (#557, ADR-091). A host that
    // states no locale to its input calls states nothing and is not refused here; what it states must agree.
    if (locks.localeKey().stated() && locks.localeKey() != languages.key()) {
        return refuse(ScreenError::LocaleMismatch);
    }
    if (!image.approvedBy(screen)) {
        return refuse(ScreenError::ImageNotApproved);
    }
    for (std::size_t index = 0; index < motion.transitions.size(); ++index) {
        const std::string_view id = motion.transitions[index].nodeId;
        if (!transitionOf(screen, id).has_value()
            || std::ranges::any_of(motion.transitions.first(index), [&](const ActiveTransition& other) { return other.nodeId == id; })) {
            return refuse(ScreenError::UnknownMotionNode);
        }
        // Checked whether or not this frame shows it: a change from a step that does not exist is refused.
        if (const CompiledNode* moved = screen.find(id); moved != nullptr) {
            const NodePayload payload = moved->payload;
            if (const auto* paged = std::get_if<PagedSpec>(&payload); paged != nullptr && motion.transitions[index].fromFirst >= pageCount(*paged)) {
                return refuse(ScreenError::PageOutOfRange);
            }
        }
    }
    // The frame of one node's page change, and the entry it left.
    const auto transitionAt = [&motion](std::string_view id, const TransitionSpec& spec) noexcept {
        for (const ActiveTransition& active : motion.transitions) {
            if (active.nodeId == id) {
                return std::pair{transitionFrame(spec, active.startMs, motion.nowMs, motion.reducedMotion), std::optional{active.fromFirst}};
            }
        }
        return std::pair{TransitionFrame{}, std::optional<std::uint32_t>{}};
    };
    const auto faded = [](std::uint8_t inForce, std::uint8_t opacity) noexcept {
        return static_cast<std::uint8_t>(static_cast<std::uint32_t>(inForce) * opacity / 255U);
    };

    // The same closure for signals, and the same reason: slots validated against screen A's traces
    // say nothing about screen B's. Weaker than the text binding's check by exactly as much as the
    // available evidence is weaker - an id rather than a digest - which `approvedBy()` says.
    if (!signals.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    if (!readings.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    if (!status.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    if (!inputs.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    // A queue made for another screen's notice would index another closed set (ADR-074).
    if (!notices.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    if (!viewports.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    // The theme binding retains the identity `create()` authenticated, as the text binding does, so
    // a binding approved by screen A cannot colour screen B.
    if (!theme.approvedBy(screen)) {
        return refuse(ScreenError::ThemeNotApproved);
    }
    if (!states.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    if (!choices.approvedBy(screen) || !ranges.approvedBy(screen) || !selections.approvedBy(screen) || !scalars.approvedBy(screen) || !charts.approvedBy(screen)
        || !tables.approvedBy(screen) || !dates.approvedBy(screen) || !pages.approvedBy(screen) || !trends.approvedBy(screen)
        || !durations.approvedBy(screen)) {
        return refuse(ScreenError::ScreenNotApproved);
    }
    // The columns a press resolves against are those of the locale being drawn (#489).
    if (!dates.slots().empty() && dates.locale() != text.locale()) {
        return refuse(ScreenError::DateLocaleMismatch);
    }
    // The keys a press will be resolved against are the keys of the locale being drawn (#488).
    if (!keyboards.locale.empty() && keyboards.locale != text.locale()) {
        return refuse(ScreenError::KeyboardLocaleMismatch);
    }
    // A view of this screen's unlock gesture shows a phase that gesture has (#548), or the frame is refused.
    const bool lockedNow = suppressedByLock(screen, locks);
    LockView   shownGesture{};
    if (unlocking.screen == lockScreenKey(screen.id) && unlocking.phase != LockPhase::Idle) {
        const CompiledNode* const held = lockNode(screen);
        const NodePayload         lockPayload = held == nullptr ? NodePayload{} : held->payload;
        const auto* const         spec = std::get_if<ScreenLockSpec>(&lockPayload);
        const bool fits = spec != nullptr && unlocking.progress <= unlockProgressFull
                          && (unlocking.phase == LockPhase::Sliding  ? spec->unlock == UnlockGesture::SlideToUnlock
                              : unlocking.phase == LockPhase::Holding ? spec->unlock == UnlockGesture::HoldToUnlock
                                                                      : spec->unlock == UnlockGesture::HoldToUnlock && unlocking.progress == unlockProgressFull);
        if (!fits) {
            return refuse(ScreenError::LockViewMismatch);
        }
        shownGesture = unlocking;
    }

    // A view of this screen names a `ConfirmAction` in a phase its mode has, or the frame is refused: an armed
    // face on a control that cannot be armed would show a state nothing is in (#540).
    if (confirm.screenId == screen.id && !confirm.nodeId.empty()) {
        const CompiledNode* named   = screen.find(confirm.nodeId);
        const NodePayload   payload = named == nullptr ? NodePayload{} : NodePayload{named->payload};
        const auto*         spec    = std::get_if<ConfirmSpec>(&payload);
        const bool          fits    = spec != nullptr && confirm.progress <= confirmProgressFull
                          && (confirm.phase == ConfirmPhase::Idle       ? confirm.progress == 0
                              : confirm.phase == ConfirmPhase::Armed    ? spec->mode == ConfirmMode::TwoStep && confirm.progress == 0
                              : confirm.phase == ConfirmPhase::Holding  ? spec->mode == ConfirmMode::HoldToConfirm
                              : confirm.phase == ConfirmPhase::Sliding  ? spec->mode == ConfirmMode::SlideToConfirm
                                                                        : false);
        if (!fits) {
            return refuse(ScreenError::ConfirmViewMismatch);
        }
    }
    const auto quantitiesAgain = QuantityBinding::create(screen, quantities.slots());
    if (!quantitiesAgain.has_value()) {
        return refuse(quantitiesAgain.error());
    }
    if (!quantities.approvedBy(screen) || !quantitiesAgain->sameTargetsAs(quantities)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    // An entry view of this screen names a `QuantityInput` and shows only what its stage can: a read-back of a value
    // outside the hard range is refused rather than drawn (#541).
    if (quantityEntry.screenId == screen.id && !quantityEntry.nodeId.empty()) {
        const CompiledNode* named   = screen.find(quantityEntry.nodeId);
        const NodePayload   payload = named == nullptr ? NodePayload{} : NodePayload{named->payload};
        const auto*         spec    = std::get_if<QuantitySpec>(&payload);
        const bool          fits    = spec != nullptr && quantityEntry.length <= quantityCapacity(*spec)
                          && (quantityEntry.stage == QuantityStage::Idle         ? quantityEntry.length == 0 && quantityEntry.refusal == QuantityRefusal::None
                              : quantityEntry.stage == QuantityStage::Entering   ? true
                              : quantityEntry.stage == QuantityStage::ReadBack
                                  ? quantityEntry.refusal == QuantityRefusal::None && withinHardRange(*spec, quantityEntry.value)
                                  : false);
        if (!fits) {
            return refuse(ScreenError::QuantityViewMismatch);
        }
    }
    const auto sweepsAgain = SweepBinding::create(screen, sweeps.slots());
    if (!sweepsAgain.has_value()) {
        return refuse(sweepsAgain.error());
    }
    if (!sweeps.approvedBy(screen) || !sweepsAgain->sameTargetsAs(sweeps)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    if (motion.nowMs > std::numeric_limits<std::uint64_t>::max() / 1000U) {
        return refuse(ScreenError::SweepTimeInvalid);
    }
    const auto limitsAgain = LimitBinding::create(screen, limits.slots());
    if (!limitsAgain.has_value()) {
        return refuse(limitsAgain.error());
    }
    if (!limits.approvedBy(screen) || !limitsAgain->sameTargetsAs(limits)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    // An edit view of this screen names a bound `LimitEditor` and proposes only what the pair admits (#542).
    if (limitEdit.screenId == screen.id && !limitEdit.nodeId.empty()) {
        const CompiledNode* named   = screen.find(limitEdit.nodeId);
        const NodePayload   payload = named == nullptr ? NodePayload{} : NodePayload{named->payload};
        const auto*         spec    = std::get_if<LimitSpec>(&payload);
        const LimitSlot*    slot    = spec == nullptr ? nullptr : limits.find(limitEdit.nodeId);
        const bool          fits    = slot != nullptr && limitEdit.editing
                          && proposeLimit(*spec, limitEdit.side, limitEdit.side == LimitSide::Low ? slot->high : slot->low, limitEdit.proposed)
                                 .has_value();
        if (!fits) {
            return refuse(ScreenError::LimitViewMismatch);
        }
    }
    if (!keyboards.shifted.empty()) {
        const CompiledNode* named = screen.find(keyboards.shifted);
        const NodePayload   shown = named == nullptr ? NodePayload{} : NodePayload{named->payload};
        if (!std::holds_alternative<KeyboardSpec>(shown)) {
            return refuse(ScreenError::UnknownKeyboardNode);
        }
    }

    // What `create()` proved, proved again. These five bindings keep a *view* of slots the caller
    // owns and writes between frames - that is how a new reading arrives - so everything `create()`
    // checked about a slot is something the producer can have changed since: the node or stream it
    // names, its pattern, its state, its ring. A slot renamed after creation used to stop matching
    // its node, which then drew its unbound field as though no reading had ever been offered, and
    // the frame was accepted. Running the same checks here refuses that frame by the error
    // `create()` would have given. It is the same function rather than a second copy of its rules,
    // so the two cannot drift; it allocates nothing, and an unbound binding has no slots to walk.
    //
    // Those checks pass for a slot renamed to *another* node or stream this screen carries, and that
    // is the case that matters most: nothing is unbound-looking about it, the value is simply drawn
    // under the wrong component. So the result is not discarded - it carries the digest of the
    // names the slots hold now, and the binding carries the one they held when it was made. A
    // difference is `SlotRetargeted`. A slot's target is fixed for the life of its binding; joining
    // it elsewhere means making a new binding, which is where a join is proved.
    const auto signalsAgain = SignalBinding::create(screen, signals.slots());
    if (!signalsAgain.has_value()) {
        return refuse(signalsAgain.error());
    }
    const auto readingsAgain = ReadingBinding::create(screen, readings.readings(), readings.now(), readings.clockColorToken());
    if (!readingsAgain.has_value()) {
        return refuse(readingsAgain.error());
    }
    // Proved again over the caller's storage: entries can have changed since the binding was made.
    const auto alarmsAgain = AlarmBinding::create(screen, alarms.slots());
    if (!alarmsAgain.has_value()) {
        return refuse(alarmsAgain.error());
    }
    const auto parametersAgain = ParameterBinding::create(screen, parameters.slots());
    if (!parametersAgain.has_value()) {
        return refuse(parametersAgain.error());
    }
    if (!parameters.approvedBy(screen) || !parametersAgain->sameTargetsAs(parameters)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    if (!alarms.approvedBy(screen) || !alarmsAgain->sameTargetsAs(alarms)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    const auto statusAgain = StatusBinding::create(screen, status.slots());
    if (!statusAgain.has_value()) {
        return refuse(statusAgain.error());
    }
    const auto inputsAgain = TextInputBinding::create(screen, inputs.slots());
    if (!inputsAgain.has_value()) {
        return refuse(inputsAgain.error());
    }
    const auto viewportsAgain = ViewportBinding::create(screen, viewports.slots());
    if (!viewportsAgain.has_value()) {
        return refuse(viewportsAgain.error());
    }
    const auto statesAgain = StateBinding::create(screen, states.slots());
    if (!statesAgain.has_value()) {
        return refuse(statesAgain.error());
    }
    const auto choicesAgain = ChoiceBinding::create(screen, choices.slots());
    if (!choicesAgain.has_value()) {
        return refuse(choicesAgain.error());
    }
    const auto rangesAgain = RangeBinding::create(screen, ranges.slots());
    if (!rangesAgain.has_value()) {
        return refuse(rangesAgain.error());
    }
    const auto selectionsAgain = SelectionBinding::create(screen, selections.slots());
    if (!selectionsAgain.has_value()) {
        return refuse(selectionsAgain.error());
    }
    const auto scalarsAgain = ScalarBinding::create(screen, scalars.slots());
    if (!scalarsAgain.has_value()) {
        return refuse(scalarsAgain.error());
    }
    const auto chartsAgain = ChartBinding::create(screen, charts.slots());
    if (!chartsAgain.has_value()) {
        return refuse(chartsAgain.error());
    }
    const auto trendsAgain = TrendBinding::create(screen, trends.slots());
    if (!trendsAgain.has_value()) {
        return refuse(trendsAgain.error());
    }
    if (!trendsAgain->sameTargetsAs(trends)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    const auto tablesAgain = TableBinding::create(screen, tables.slots());
    if (!tablesAgain.has_value()) {
        return refuse(tablesAgain.error());
    }
    const auto datesAgain = dates.revalidated(screen);
    if (!datesAgain.has_value()) {
        return refuse(datesAgain.error());
    }
    // The host's storage: a value, a run state or a meaning may have changed since the binding was made.
    const auto durationsAgain = DurationBinding::create(screen, durations.slots());
    if (!durationsAgain.has_value()) {
        return refuse(durationsAgain.error());
    }
    if (!durationsAgain->sameTargetsAs(durations)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    // The identity is read from the caller's storage, which may have changed since the binding was made.
    const auto patientsAgain = PatientBinding::create(screen, patients.slots());
    if (!patientsAgain.has_value()) {
        return refuse(patientsAgain.error());
    }
    if (!patients.approvedBy(screen) || !patientsAgain->sameTargetsAs(patients)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    const auto pagesAgain = PageBinding::create(screen, pages.slots());
    if (!pagesAgain.has_value()) {
        return refuse(pagesAgain.error());
    }
    if (!pagesAgain->sameTargetsAs(pages)) {
        return refuse(ScreenError::SlotRetargeted);
    }
    if (!datesAgain->sameTargetsAs(dates) || !tablesAgain->sameTargetsAs(tables) || !chartsAgain->sameTargetsAs(charts) || !scalarsAgain->sameTargetsAs(scalars) || !selectionsAgain->sameTargetsAs(selections) || !rangesAgain->sameTargetsAs(ranges) || !choicesAgain->sameTargetsAs(choices)
        || !statesAgain->sameTargetsAs(states) || !signalsAgain->sameTargetsAs(signals) || !readingsAgain->sameTargetsAs(readings)
        || !statusAgain->sameTargetsAs(status) || !inputsAgain->sameTargetsAs(inputs) || !viewportsAgain->sameTargetsAs(viewports)) {
        return refuse(ScreenError::SlotRetargeted);
    }

    // A screen that requires a snapshot draws from one that joined for it, and from nothing else (#437, ADR-094). The
    // join is proved again over the bindings this call was given: a slot or a stamp changed since is another frame.
    // Asked before anything is drawn, so the frame is whole or absent.
    if (!screen.requiredSlots.empty()) {
        if (!snapshot.approvedBy(screen)) {
            return refuse(ScreenError::SnapshotRequired);
        }
        if (!FrameSnapshot::join(screen, &*snapshot.stamp(),
                                 FrameValues{.readings   = &readings,
                                             .status     = &status,
                                             .signals    = &signals,
                                             .viewports  = &viewports,
                                             .scalars    = &scalars,
                                             .charts     = &charts,
                                             .trends     = &trends,
                                             .tables     = &tables,
                                             .alarms     = &alarms,
                                             .parameters = &parameters,
                                             .quantities = &quantities,
                                             .sweeps     = &sweeps,
                                             .durations  = &durations,
                                             .patients   = &patients})
                 .has_value()) {
            return refuse(ScreenError::SnapshotChanged);
        }
    }

    // A screen that asks for it takes no unstated quality (#539, ADR-063): every node that can show one has a
    // slot, bound or not, and every table cell holding a value names its member. `Valid` is then the host's
    // statement rather than the runtime's assumption. Asked before anything is drawn, so the frame is whole.
    if (screen.requiresStatedQuality) {
        for (const CompiledNode& node : screen.nodes) {
            if (hasQuality(node.payload) && states.find(node.id) == nullptr) {
                return refuse(ScreenError::UnstatedDataQuality);
            }
        }
        for (const TableSlot& slot : tables.slots()) {
            for (const TableCell& cell : slot.cells) {
                if (cell.value.has_value() && !cell.quality.has_value()) {
                    return refuse(ScreenError::UnstatedDataQuality);
                }
            }
        }
    }

    // Where the list stood before this frame. The screen's own budget bounds what *this screen*
    // draws, and `DrawList` can only enforce the budget it was created with - which may be larger,
    // because one list may carry several screens. Without this the declared ceiling was decorative:
    // a screen declaring room for one rectangle drew two whenever the caller passed a roomier list,
    // and a mistake in the baked budget was silently bypassed instead of being observable.
    const std::size_t vertexBase  = list.vertices().size();
    const std::size_t indexBase   = list.indices().size();
    const std::size_t commandBase = list.commands().size();

    const auto withinScreenBudget = [&]() noexcept {
        return list.vertices().size() - vertexBase <= screen.budget.maxVertices && list.indices().size() - indexBase <= screen.budget.maxIndices
               && list.commands().size() - commandBase <= screen.budget.maxCommands;
    };

    FrameStats stats;

    // The states (#399), drawn over a node *as that node's own last step*, so a mark keeps the node's
    // place in the screen's stacking order: a lower node's `Stale` scrim lies beneath a higher node
    // drawn later, never over it. The body below leaves a node by `continue` at a dozen places, so the
    // marks are emitted when the loop reaches the next node (and once more after the last) rather than
    // from each of those exits. Each mark is a fixed number of primitives, which
    // `mdux.medui.cost` counts for every node that admits a state (ADR-068); `withinScreenBudget()` stays the
    // per-frame check.
    const CompiledNode* previous = nullptr;
    const auto drawStatesOver = [&](const CompiledNode& drawnNode) noexcept -> std::optional<ScreenError> {
        const StateSlot* slot = states.find(drawnNode.id);
        if (slot == nullptr || (slot->interaction == 0 && slot->quality == 0)) {
            return std::nullopt;
        }
        // A `RegionSelector` whose picture is not drawn carries no mark (#549): a ring round a region, or a selection,
        // over a place where nothing can be seen would name a site nobody looked at. Other deferred nodes keep theirs:
        // there the mark is itself the statement (a stale or doubtful value, ADR-031), and nothing else says it.
        if (const auto* selector = std::get_if<RegionSelectorSpec>(&drawnNode.payload);
            selector != nullptr && !(image.bound() && regionImageShown(screen, drawnNode, *selector, image))) {
            return std::nullopt;
        }
        ++stats.steps;
        const auto* signalSpec = std::get_if<SignalTraceSpec>(&drawnNode.payload);
        const auto* sweepSpec  = std::get_if<SweepSpec>(&drawnNode.payload);
        const bool  swept      = sweepSpec != nullptr && text.bound() && std::ranges::any_of(sweepSpec->streamSources, [&](std::string_view stream) noexcept {
                               return sweeps.find(stream) != nullptr;
                           });
        const bool  live       = sweepSpec != nullptr    ? swept
                                 : signalSpec != nullptr ? signals.find(signalSpec->streamSource) != nullptr
                                                         : (readings.find(drawnNode.id) != nullptr || tables.find(drawnNode.id) != nullptr
                                                          || dates.find(drawnNode.id) != nullptr || parameters.find(drawnNode.id) != nullptr
                                                          || durations.find(drawnNode.id) != nullptr)
                                                             && text.bound();
        NodeRect    area       = drawnNode.bounds;
        const NodePayload payload    = drawnNode.payload;
        if (const auto* selection = std::get_if<SelectionSpec>(&payload); selection != nullptr && marksOneOption(slot->interaction)) {
            const SelectionSlot* held = selections.find(drawnNode.id);
            const auto           part =
                selectionPartArea(*selection, drawnNode.bounds, held != nullptr ? *held : SelectionSlot{}, slot->option, drawnNode.mirrored);
            // `option` 0 with no part shown means the host marked the control as a whole.
            if (part.has_value()) {
                area = *part;
            } else if (slot->option != 0) {
                return ScreenError::SelectionOutOfRange;
            }
        } else if (std::get_if<SelectionSpec>(&payload) == nullptr && marksParts(payload) && marksOneOption(slot->interaction)) {
            // Re-proved by `StateBinding::create()` above, and checked again because it indexes a part.
            if (slot->option >= controlParts(payload)) {
                return ScreenError::ChoiceOutOfRange;
            }
            area = controlPart(drawnNode, slot->option);
        }
        StateMarks marks{list,
                         screen,
                         drawnNode,
                         area,
                         theme,
                         inputIsDrawn(inputs.find(drawnNode.id), text),
                         shownStatus(drawnNode, status, states),
                         live};
        if (!marks.fits()) {
            return ScreenError::StateNodeTooSmall;
        }
        if (const auto drawn = marks.draw(static_cast<InteractionState>(slot->interaction)); !drawn.has_value()) {
            return drawn.error();
        }
        if (const auto drawn = marks.draw(static_cast<DataQuality>(slot->quality)); !drawn.has_value()) {
            return drawn.error();
        }
        if (!withinScreenBudget()) {
            return ScreenError::BudgetExhausted;
        }
        stats.rects += marks.recorded();
        ++stats.decorated;
        return std::nullopt;
    };
    // The open `Dropdown`, if any: its list and then its state marks are drawn after every node, which
    // is the overlay layer the compiler checked the list's rectangle for (#486).
    const SelectionSlot* openList = shownList(screen, selections, pages);
    const auto           isOpen   = [openList](const CompiledNode& candidate) noexcept {
        return openList != nullptr && candidate.id == openList->nodeId;
    };

    // A drawer's nodes fade with its transition (#534), as a `Wizard`'s steps do with its own (#535): the first half shows the arrangement left, the second the
    // one arrived at, so a closing drawer is still drawn while it fades out. What lies beneath never changes.
    const std::uint8_t baseOpacity = list.opacity();
    const auto         drawerShown = [&](const CompiledNode& node) noexcept -> std::pair<bool, std::uint8_t> {
        const bool open = nodeShown(screen, node, pages);
        if (node.page.owner == 0 || node.page.owner > screen.nodes.size()) {
            return {open, std::uint8_t{255}};
        }
        const CompiledNode& holder  = screen.nodes[node.page.owner - 1U];
        const NodePayload   holding = holder.payload;
        if (const auto* paged = std::get_if<PagedSpec>(&holding); paged != nullptr && paged->transition.declared()) {
            const auto [frame, from] = transitionAt(holder.id, paged->transition);
            if (!frame.running || !from.has_value()) {
                return {open, std::uint8_t{255}};
            }
            // The first half shows the step left, the second the one now bound.
            return {frame.outgoing ? node.page.child == *from : open, frame.opacity};
        }
        const auto* drawer = std::get_if<DrawerSpec>(&holding);
        if (drawer == nullptr || !node.page.inDrawer()) {
            return {open, std::uint8_t{255}};
        }
        const auto [frame, from] = transitionAt(holder.id, drawer->transition);
        if (!frame.running || !from.has_value()) {
            return {open, std::uint8_t{255}};
        }
        // A drawer has two states, so the one left is the one not bound; `fromFirst` says nothing more (ADR-072).
        return {frame.outgoing ? !open : open, frame.opacity};
    };

    for (const CompiledNode& node : screen.nodes) {
        // A node of a page that is not shown is not drawn, and carries no state mark (#532).
        const auto [shown, opacity] = drawerShown(node);
        if (!shown) {
            continue;
        }
        if (previous != nullptr && !isOpen(*previous)) {
            if (const auto failed = drawStatesOver(*previous); failed.has_value()) {
                return refuse(*failed);
            }
        }
        list.setOpacity(faded(baseOpacity, opacity));
        previous = &node;
        ++stats.nodes;
        ++stats.steps;

        if (const auto* imageSpec = std::get_if<ImageSpec>(&node.payload); imageSpec != nullptr) {
            if (!image.bound()) {
                ++stats.deferred;
                continue;
            }
            const auto approval = std::ranges::find_if(screen.approvedImagePackages, [imageSpec](const ImagePackageApproval& candidate) {
                return candidate.packageId == imageSpec->source;
            });
            if (approval == screen.approvedImagePackages.end() || !image.matches(*approval) || approval->width != static_cast<std::uint32_t>(node.bounds.width)
                || approval->height != static_cast<std::uint32_t>(node.bounds.height)) {
                return refuse(ScreenError::ImageNotApproved);
            }
            if (const auto recorded = list.addRect(toRect(node.bounds),
                                                   mdux::core::ColorRgba8{255, 255, 255, 255},
                                                   mdux::draw::DrawMode::SampledRgba,
                                                   mdux::draw::UvRect{.u0 = 0.0F, .v0 = 0.0F, .u1 = 1.0F, .v1 = 1.0F});
                !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
            continue;
        }

        // A `RegionSelector` (#549, ADR-084): the picture, an outline round every region, a heavier mark on the
        // selected one and its name under the picture. Nothing is mirrored: a side of the body stays where the
        // picture puts it (ADR-056). Without the picture nothing is drawn, and nothing is pressed either.
        if (const auto* selector = std::get_if<RegionSelectorSpec>(&node.payload); selector != nullptr) {
            if (!image.bound()) {
                ++stats.deferred;
                continue;
            }
            if (!regionImageShown(screen, node, *selector, image)) {
                return refuse(ScreenError::ImageNotApproved);
            }
            if (const auto failed = recordRegionSelector(list, node, *selector, choices.find(node.id), text, theme, stats); !failed.has_value()) {
                return refuse(failed.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `Label` and a `Paragraph` are one drawing: a baked run placed at the node. The lines of a
        // paragraph, and any elision, are already in the records (#447).
        const auto* label     = std::get_if<LabelSpec>(&node.payload);
        const auto* paragraph = std::get_if<ParagraphSpec>(&node.payload);
        if (label != nullptr || paragraph != nullptr) {
            const std::string_view textKey    = label != nullptr ? label->textKey : paragraph->textKey;
            const std::string_view colorToken = label != nullptr ? label->colorToken : paragraph->colorToken;
            if (!text.bound()) {
                // Nothing to join to. Deferred rather than refused: a caller that has not bound a
                // locale yet is in a normal state, not a broken one.
                ++stats.deferred;
                continue;
            }

            const auto labelColour = theme.resolve(colorToken);
            if (!labelColour.has_value()) {
                return refuse(labelColour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }

            const std::uint8_t fontIndex = fontIndexOf(node.payload);
            const auto         records   = runFor(text, textKey, fontIndex);
            if (!records.has_value()) {
                return refuse(records.error());
            }
            const mdux::font::FontPackage& face = *text.fontAt(fontIndex);

            const auto ink = measureInk(face, *records);
            if (!ink.has_value()) {
                return refuse(ink.error());
            }

            // Counted per record, not per node: this is the payload-proportional work that
            // `maxGlyphsPerRun` bounds, and `steps` has to say so or the bounded-work tests would be
            // reporting a constant that stopped being one.
            stats.steps += static_cast<std::uint32_t>(records->size() / mdux::text::draw::recordSize);

            if (!ink->inked) {
                // A run that paints nothing - a single space. Joined, measured, and found to have no
                // ink, which is a different outcome from having no package to join to, so it is not
                // counted as deferred.
                continue;
            }

            // The check that makes the placement rule safe against a package this module cannot
            // authenticate. #195 proved this box fits this rectangle for the package it measured;
            // this proves it for the package actually bound, at the cost of one comparison over a
            // walk the placement needs anyway. See Screen.cppm for why the two are not redundant.
            if (ink->width() > static_cast<mdux::core::Px>(node.bounds.width) || ink->height() > static_cast<mdux::core::Px>(node.bounds.height)) {
                return refuse(ScreenError::TextOverflowsNode);
            }

            // The ink box's corner goes to the node's corner. `originX`/`originY` are added to every
            // record, so subtracting where the ink starts puts that corner exactly on the origin.
            const auto originX = node.mirrored ? static_cast<mdux::core::Px>(node.bounds.x + node.bounds.width) - ink->right
                                               : static_cast<mdux::core::Px>(node.bounds.x) - ink->left;
            const auto originY = static_cast<mdux::core::Px>(node.bounds.y) - ink->top;

            const std::size_t verticesBefore = list.vertices().size();
            if (const auto recorded = mdux::text::draw::recordRun(list, face, *records, originX, originY, quantise(*labelColour), text.windowAt(fontIndex));
                !recorded.has_value()) {
                // `recordRun()` rolls its own run back and this rolls the whole frame back. Its error
                // is not forwarded: every way it can fail here is either something `runFor()` and
                // `measureInk()` already refused, or the list declining a write - and the second is
                // the one a caller can do anything about.
                return refuse(ScreenError::BudgetExhausted);
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            // Measured rather than predicted, for the reason the panel path gives below: a rectangle
            // costs four vertices, and reading the delta keeps this from carrying a second copy of
            // arithmetic `DrawList` owns. Blank glyphs record nothing, so this counts the inked ones.
            stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
            continue;
        }

        // A `Clock` the caller has a time for. First among the live components because it is the
        // one with nothing else to fall back on: it carries no colour token, so there is no field
        // to reserve and a `Clock` with no binding is still deferred whole, exactly as before #258.
        if (const auto* clock = std::get_if<ClockSpec>(&node.payload); clock != nullptr) {
            if (!text.bound() || readings.now() == nullptr) {
                // No locale bound, or no time in the reading binding. Deferred rather than
                // refused: a caller with no clock service, or one still starting up, is in a normal
                // state. The font comes from the text binding - see `ReadingBinding` for why that is
                // the schema's choice rather than this module's.
                ++stats.deferred;
                continue;
            }

            // The tint the host chose, already proved to resolve by `ReadingBinding::create()`.
            // Resolved again rather than carried, because a binding stores a token and this is the
            // one place a colour is needed - and re-resolving is a bounded scan of ten entries.
            const auto colour = theme.resolve(readings.clockColorToken());
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }

            if (localeResolved(clock->format)) {
                // The locale's own layout of this format; a package without it cannot show this clock.
                const mdux::text::TextMessage* message = text.text()->findMessage(clockMessageId(clock->format));
                if (message == nullptr || message->slots.size() > mdux::text::maxMessageSlots || clock->fontIndex != 0) {
                    return refuse(ScreenError::UnknownTextKey);
                }
                const CivilTime&   now  = *readings.now();
                const bool         date = clock->format != ClockFormat::Time12;
                if (!civilTimeValid(now, date, !date)) {
                    return refuse(ScreenError::ReadingRefused);
                }
                std::array<std::int64_t, mdux::text::maxMessageSlots> values{};
                if (!clockValues(*message, now, values)) {
                    return refuse(ScreenError::ReadingRefused);
                }
                if (const auto drawn = recordMessage(list, text, *message, std::span{values}.first(message->slots.size()), node.bounds, quantise(*colour), stats);
                    !drawn.has_value()) {
                    return refuse(drawn.error());
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.readings;
                continue;
            }

            const std::size_t verticesBefore = list.vertices().size();
            if (const auto recorded = recordClock(list,
                                                  *text.fontAt(clock->fontIndex),
                                                  toRect(node.bounds),
                                                  clock->format,
                                                  *readings.now(),
                                                  quantise(*colour),
                                                  text.windowAt(clock->fontIndex),
                                                  numberFormatOf(text));
                !recorded.has_value()) {
                return refuse(asScreenError(recorded.error()));
            }
            if (const auto fits = readingFitsNode(list, verticesBefore, node.bounds); !fits) {
                return refuse(ScreenError::ReadingOverflowsNode);
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }

            stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
            stats.steps += static_cast<std::uint32_t>(rendering(clock->format).size());
            ++stats.readings;
            continue;
        }

        // A `Message` the caller has values for. Unbound, or with no locale, it draws nothing.
        if (const auto* message = std::get_if<MessageSpec>(&node.payload); message != nullptr) {
            const ReadingSlot* slot = readings.find(node.id);
            if (slot == nullptr || !text.bound()) {
                ++stats.deferred;
                continue;
            }
            const auto colour = theme.resolve(message->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::text::TextMessage* laid = text.text()->findMessage(message->textKey);
            if (laid == nullptr) {
                return refuse(ScreenError::UnknownTextKey);
            }
            if (const auto drawn = recordMessage(list, text, *laid, slot->values, node.bounds, quantise(*colour), stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.readings;
            continue;
        }

        // A `Timer`, `Countdown` or `Stopwatch` the caller has a duration for (#545). The field as a reading's,
        // then the marks and the digits in the full tint. Unbound, or with no locale, it falls through to the
        // field path and shows no digit.
        if (const auto* duration = std::get_if<DurationSpec>(&node.payload); duration != nullptr) {
            const DurationSlot* slot = durations.find(node.id);
            if (slot != nullptr && text.bound()) {
                const auto seconds = durationShown(duration->kind, duration->format, slot->meaning, slot->run, slot->milliseconds);
                if (!seconds.has_value()) {
                    return refuse(asScreenError(seconds.error()));
                }
                const auto colour = theme.resolve(duration->colorToken);
                if (!colour.has_value()) {
                    return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }
                mdux::core::ColorRgba8 fieldColour = quantise(*colour);
                fieldColour.a                      = quantise((*colour)[3] * boundFieldCoverage);
                if (const auto recorded = list.addSolidRect(toRect(node.bounds), fieldColour); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;

                const mdux::font::FontPackage& font   = *text.fontAt(0);
                const DurationLayout           layout = durationLayout(node.bounds, static_cast<std::int32_t>(font.pixelSize));
                if (const auto drawn = recordDurationMarks(list, node.bounds, layout, slot->meaning, slot->run, quantise(*colour), stats);
                    !drawn.has_value()) {
                    return refuse(drawn.error());
                }
                const std::size_t verticesBefore = list.vertices().size();
                if (const auto recorded = recordDuration(list,
                                                         font,
                                                         toRect(layout.digits),
                                                         duration->format,
                                                         *seconds,
                                                         quantise(*colour),
                                                         text.windowAt(0),
                                                         numberFormatOf(text));
                    !recorded.has_value()) {
                    return refuse(asScreenError(recorded.error()));
                }
                if (const auto fits = readingFitsNode(list, verticesBefore, layout.digits); !fits) {
                    return refuse(ScreenError::ReadingOverflowsNode);
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                stats.steps += static_cast<std::uint32_t>(rendering(duration->format).size()) + 1;
                ++stats.readings;
                continue;
            }
        }

        // A `NumericDisplay` the caller has a reading for.
        if (const auto* numeric = std::get_if<NumericDisplaySpec>(&node.payload); numeric != nullptr) {
            const ReadingSlot* slot = readings.find(node.id);
            if (slot != nullptr && text.bound()) {
                // The slot is the host's storage, so a frame proves its shape again.
                if (!writesUnit(slot->rendering, numeric->unit)) {
                    return refuse(ScreenError::ReadingUnitMismatch);
                }
                if (slot->rendering != numeric->pattern) {
                    return refuse(ScreenError::ReadingRenderingMismatch);
                }
                const auto colour = theme.resolve(numeric->colorToken);
                if (!colour.has_value()) {
                    return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }

                // The field at reduced coverage, then the digits at full tint - the composition
                // `boundFieldCoverage` documents and `verify-golden-two-coverage-composition`
                // proves both golden checks admit. This node is the one that scenario's fixture
                // models, since `insufflation-pressure` is what carries `ColorHash` on the
                // committed screen.
                mdux::core::ColorRgba8 fieldColour = quantise(*colour);
                fieldColour.a                      = quantise((*colour)[3] * boundFieldCoverage);
                if (const auto recorded = list.addSolidRect(toRect(node.bounds), fieldColour); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;

                const std::size_t verticesBefore = list.vertices().size();
                if (const auto recorded = recordNumeric(list,
                                                        *text.fontAt(numeric->fontIndex),
                                                        toRect(node.bounds),
                                                        slot->rendering,
                                                        slot->value,
                                                        quantise(*colour),
                                                        text.windowAt(numeric->fontIndex),
                                                        numberFormatOf(text));
                    !recorded.has_value()) {
                    return refuse(asScreenError(recorded.error()));
                }
                // The check that makes the host-supplied pattern safe. The compiler measured this
                // node against the table it was given; this measures what was actually drawn against
                // the node, so a drifted table cannot put digits over a neighbour. See `ReadingSlot`.
                if (const auto fits = readingFitsNode(list, verticesBefore, node.bounds); !fits) {
                    return refuse(ScreenError::ReadingOverflowsNode);
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }

                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                stats.steps += static_cast<std::uint32_t>(slot->rendering.size());
                ++stats.readings;
                ++stats.steps;
                continue;
            }
            // No reading for this node, or no locale bound to draw one with. Falls through to the
            // field path below,
            // paints the opaque rectangle this node reserves - #255's behaviour, unchanged.
        }

        // A `TextInput` the caller has a value for. Unbound it is deferred: an empty box would say
        // the operator's entry was blank rather than absent, and those are different facts.
        if (const auto* input = std::get_if<TextInputSpec>(&node.payload); input != nullptr) {
            const TextInputSlot* slot = inputs.find(node.id);
            if (!inputIsDrawn(slot, text)) {
                // No value for this node, or no locale bound to take a font from. Deferred rather
                // than refused: a caller still starting up is in a normal state, and the font comes
                // from the text binding for the reason `ReadingBinding` gives - the schema already
                // requires a screen carrying a `TextInput` to approve a text package.
                ++stats.deferred;
                continue;
            }

            const auto colour = theme.resolve(input->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }

            const auto cells = input->maxLength <= 0 ? std::size_t{0} : static_cast<std::size_t>(input->maxLength);

            // A field that differs from its ground (#432, ADR-032): an opaque `Neutral` rectangle
            // under the value, so an input never reads as text floating on whatever is beneath it.
            // The node's own `color:` stays the ink, which is what the author chose to be read in;
            // on the default palette `Title` on `Neutral` is 6.8:1. Which fill an input has is this
            // module's rule rather than the artifact's, exactly as the button face's ink is.
            const auto fillToken = inputFillTokenFor(theme, input->colorToken);
            if (!fillToken.has_value()) {
                return refuse(fillToken.error());
            }
            const auto fill = theme.resolve(*fillToken);
            if (!fill.has_value()) {
                return refuse(fill.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), quantise(*fill)); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;

            const std::size_t verticesBefore = list.vertices().size();
            const auto        recorded       = input->lines > 0 ? recordTextArea(list,
                                                                   *text.font(),
                                                                   input->charsetRanges,
                                                                   toRect(node.bounds),
                                                                   cells,
                                                                   static_cast<std::size_t>(textLineCells(input->maxLength, input->lines)),
                                                                   static_cast<std::size_t>(input->lines),
                                                                   slot->text,
                                                                   slot->caret,
                                                                   quantise(*colour),
                                                                   text.windowAt(0))
                                                                : recordField(list,
                                                                *text.font(),
                                                                input->charsetRanges,
                                                                toRect(node.bounds),
                                                                cells,
                                                                slot->text,
                                                                slot->caret,
                                                                quantise(*colour),
                                                                text.windowAt(0),
                                                                input->masked);
            if (!recorded.has_value()) {
                // Forwarded rather than flattened, unlike the label path's: every way `recordField()`
                // refuses is a distinct thing the caller can act on, and none of them was already
                // refused here.
                return refuse(asScreenError(recorded.error()));
            }
            // The re-check that makes the grid safe when the bound font is not the font the compiler
            // measured. `cellWidth()` is derived from the package rather than supplied, so the two
            // sides agree whenever the bytes do - and this is what holds when they do not.
            if (const auto fits = readingFitsNode(list, verticesBefore, node.bounds); !fits) {
                return refuse(ScreenError::FieldOverflowsNode);
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }

            // Payload-proportional work, bounded by `maxFieldCells` exactly as a label's is by
            // `maxGlyphsPerRun`.
            stats.steps += static_cast<std::uint32_t>(slot->text.size());
            stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
            ++stats.fields;
            ++stats.steps;
            continue;
        }

        // An `AlarmBanner` or `AlarmList` (#537). Unbound it is deferred. Bound with no alarm it draws an outline: a
        // region the host reports empty, which is not a statement that all is well. Each alarm is a row: the mark in
        // its priority's colour and shape, filled or outlined by the flash over injected time, then the priority's
        // word and the message in the ground's ink, so the words stay legible whatever the phase.
        if (const auto* alarm = std::get_if<AlarmSpec>(&node.payload); alarm != nullptr) {
            const AlarmSlot* slot = alarms.find(node.id);
            if (slot == nullptr) {
                ++stats.deferred;
                continue;
            }
            // A mark alone does not say which alarm it is, so a frame that could show only that is refused (ADR-062).
            if (!slot->entries.empty() && !text.bound()) {
                return refuse(ScreenError::AlarmTextUnbound);
            }
            const auto ink = theme.resolve(faceBorderToken);
            if (!ink.has_value()) {
                return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const auto outline = [&](const NodeRect& rect, mdux::core::ColorRgba8 colour) noexcept {
                const auto drawn = list.addBorder(toRect(rect), 0, 1, colour);
                stats.rects += drawn.has_value() ? 1U : 0U;
                return drawn.has_value();
            };
            const auto fill = [&](const NodeRect& rect, mdux::core::ColorRgba8 colour) noexcept {
                const auto drawn = list.addSolidRect(toRect(rect), colour);
                stats.rects += drawn.has_value() ? 1U : 0U;
                return drawn.has_value();
            };
            // The region's own frame, whatever it holds: an empty one is the frame alone.
            if (const auto framed = recordScalarFrame(list, node.bounds, quantise(*ink), stats); !framed.has_value()) {
                return refuse(framed.error());
            }
            for (std::size_t row = 0; row < slot->entries.size(); ++row) {
                const AlarmEntry& entry = slot->entries[row];
                // Both proved by `AlarmBinding::create()` above, and checked again because they index.
                if (row >= alarm->maxRows) {
                    return refuse(ScreenError::AlarmRowsExceeded);
                }
                if (entry.message >= alarm->messageKeys.size()) {
                    return refuse(ScreenError::AlarmMessageOutOfRange);
                }
                const auto colour = theme.resolve(alarmColorToken(entry.priority));
                if (!colour.has_value()) {
                    return refuse(ScreenError::AlarmPriorityOutOfRange);
                }
                const NodeRect line   = alarmRow(*alarm, node.bounds, row);
                const NodeRect mark   = alarmMark(line);
                const bool     filled = alarmFilled(entry.priority, entry.acknowledged, motion.nowMs);
                if (filled ? !fill(facing(node, mark), quantise(*colour)) : !outline(facing(node, mark), quantise(*colour))) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                // The bars are the priority's shape: ink paired with the face while filled, the ground's ink while
                // not, so their number is read in either phase and without colour.
                const auto onFace = theme.inkOnFace(quantise(*colour));
                if (!onFace.has_value()) {
                    return refuse(ScreenError::UnknownColorToken);
                }
                for (std::size_t bar = 0; bar < static_cast<std::size_t>(alarmBars(entry.priority)); ++bar) {
                    if (!fill(facing(node, alarmBar(mark, entry.priority, bar)), filled ? *onFace : quantise(*ink))) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                }
                const std::array words{std::pair{alarmWord(line), alarmWordKey(entry.priority)},
                                       std::pair{alarmMessage(line), alarm->messageKeys[entry.message]}};
                for (const auto& [authored, key] : words) {
                    const NodeRect area    = facing(node, authored);
                    const auto     records = runFor(text, key, 0);
                    if (!records.has_value()) {
                        return refuse(records.error());
                    }
                    const mdux::font::FontPackage& face   = *text.fontAt(0);
                    const auto                     extent = measureInk(face, *records);
                    if (!extent.has_value()) {
                        return refuse(extent.error());
                    }
                    stats.steps += static_cast<std::uint32_t>(records->size() / mdux::text::draw::recordSize);
                    if (!extent->inked) {
                        continue;
                    }
                    if (extent->width() > static_cast<mdux::core::Px>(area.width) || extent->height() > static_cast<mdux::core::Px>(area.height)) {
                        return refuse(ScreenError::TextOverflowsNode);
                    }
                    const auto originX = node.mirrored ? static_cast<mdux::core::Px>(area.x + area.width) - extent->right
                                                       : static_cast<mdux::core::Px>(area.x) - extent->left;
                    const auto originY = static_cast<mdux::core::Px>(area.y + (area.height - static_cast<std::int32_t>(extent->height())) / 2) - extent->top;
                    const std::size_t verticesBefore = list.vertices().size();
                    if (const auto recorded = mdux::text::draw::recordRun(list, face, *records, originX, originY, quantise(*ink), text.windowAt(0));
                        !recorded.has_value()) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                }
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `ParameterTile` (#538, ADR-064). Unbound it is deferred. Bound, its frame and label are drawn with the
        // value in its template, each given limit in the same template beside the bar that says which it is, and the
        // alarm state as the priority's mark and word. Nothing absent is drawn.
        if (const auto* tile = std::get_if<ParameterTileSpec>(&node.payload); tile != nullptr) {
            const ParameterSlot* slot = parameters.find(node.id);
            if (slot == nullptr || !text.bound()) {
                if (slot != nullptr && slot->alarm.has_value()) {
                    return refuse(ScreenError::ParameterTextUnbound);
                }
                ++stats.deferred;
                continue;
            }
            // The slot is the host's storage, so a frame proves its shape again.
            if (slot->rendering != tile->pattern) {
                return refuse(ScreenError::ParameterRenderingMismatch);
            }
            const auto ink    = theme.resolve(faceBorderToken);
            const auto colour = theme.resolve(tile->colorToken);
            if (!ink.has_value() || !colour.has_value()) {
                return refuse(ScreenError::UnknownColorToken);
            }
            const TileLayout layout = parameterTileLayout(node.bounds);
            const auto       fill   = [&](const NodeRect& rect, mdux::core::ColorRgba8 tint) noexcept {
                const auto drawn  = list.addSolidRect(toRect(facing(node, rect)), tint);
                stats.rects      += drawn.has_value() ? 1U : 0U;
                return drawn.has_value();
            };
            if (const auto framed = recordScalarFrame(list, node.bounds, quantise(*ink), stats); !framed.has_value()) {
                return refuse(framed.error());
            }
            // A keyed word, at the area's start (its end when mirrored), centred on the line.
            const auto word = [&](const NodeRect& authored, std::string_view key, mdux::core::ColorRgba8 tint) noexcept -> std::optional<ScreenError> {
                const NodeRect area    = facing(node, authored);
                const auto     records = runFor(text, key, 0);
                if (!records.has_value()) {
                    return records.error();
                }
                const mdux::font::FontPackage& face   = *text.fontAt(0);
                const auto                     extent = measureInk(face, *records);
                if (!extent.has_value()) {
                    return extent.error();
                }
                stats.steps += static_cast<std::uint32_t>(records->size() / mdux::text::draw::recordSize);
                if (!extent->inked) {
                    return std::nullopt;
                }
                if (extent->width() > static_cast<mdux::core::Px>(area.width) || extent->height() > static_cast<mdux::core::Px>(area.height)) {
                    return ScreenError::TextOverflowsNode;
                }
                const auto originX = node.mirrored ? static_cast<mdux::core::Px>(area.x + area.width) - extent->right
                                                   : static_cast<mdux::core::Px>(area.x) - extent->left;
                const auto originY = static_cast<mdux::core::Px>(area.y + (area.height - static_cast<std::int32_t>(extent->height())) / 2) - extent->top;
                const std::size_t verticesBefore = list.vertices().size();
                if (const auto recorded = mdux::text::draw::recordRun(list, face, *records, originX, originY, tint, text.windowAt(0)); !recorded.has_value()) {
                    return ScreenError::BudgetExhausted;
                }
                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                return std::nullopt;
            };
            const auto number = [&](const NodeRect& authored, std::int64_t value, std::uint8_t font) noexcept -> std::optional<ScreenError> {
                const NodeRect    area           = facing(node, authored);
                const std::size_t verticesBefore = list.vertices().size();
                if (const auto recorded = recordNumeric(list, *text.fontAt(font), toRect(area), slot->rendering, value, quantise(*colour),
                                                        text.windowAt(font), numberFormatOf(text));
                    !recorded.has_value()) {
                    return asScreenError(recorded.error());
                }
                if (!readingFitsNode(list, verticesBefore, area)) {
                    return ScreenError::ReadingOverflowsNode;
                }
                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                stats.steps += static_cast<std::uint32_t>(slot->rendering.size());
                return std::nullopt;
            };
            if (const auto failed = word(layout.label, tile->labelKey, quantise(*colour)); failed.has_value()) {
                return refuse(*failed);
            }
            if (slot->value.has_value()) {
                if (const auto failed = number(layout.value, *slot->value, tile->fontIndex); failed.has_value()) {
                    return refuse(*failed);
                }
            }
            for (const auto& [limit, area, marker] : {std::tuple{slot->high, layout.high, layout.highMarker}, std::tuple{slot->low, layout.low, layout.lowMarker}}) {
                if (!limit.has_value()) {
                    continue;
                }
                if (!fill(marker, quantise(*colour))) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                if (const auto failed = number(area, *limit, 0); failed.has_value()) {
                    return refuse(*failed);
                }
            }
            if (slot->alarm.has_value()) {
                const AlarmPriority priority = *slot->alarm;
                const auto          tint     = theme.resolve(alarmColorToken(priority));
                if (!tint.has_value()) {
                    return refuse(ScreenError::ParameterAlarmOutOfRange);
                }
                const bool filled = alarmFilled(priority, slot->acknowledged, motion.nowMs);
                if (filled) {
                    if (!fill(layout.mark, quantise(*tint))) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                } else if (const auto drawn = list.addBorder(toRect(facing(node, layout.mark)), 0, 1, quantise(*tint)); !drawn.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                } else {
                    ++stats.rects;
                }
                const auto onFace = theme.inkOnFace(quantise(*tint));
                if (!onFace.has_value()) {
                    return refuse(ScreenError::UnknownColorToken);
                }
                for (std::size_t bar = 0; bar < static_cast<std::size_t>(alarmBars(priority)); ++bar) {
                    if (!fill(alarmBar(layout.mark, priority, bar), filled ? *onFace : quantise(*ink))) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                }
                if (const auto failed = word(layout.word, alarmWordKey(priority), quantise(*ink)); failed.has_value()) {
                    return refuse(*failed);
                }
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `StatusIndicator` the caller has a state for. Unbound it is deferred, exactly as it was
        // before #259: the node carries one tint per state and no state, so nothing this module
        // could paint would say which one the device is in.
        if (const auto* indicator = std::get_if<StatusIndicatorSpec>(&node.payload); indicator != nullptr) {
            const StatusSlot* slot = status.find(node.id);
            if (slot == nullptr) {
                ++stats.deferred;
                continue;
            }

            // Both were proved once by `StatusBinding::create()`. Both are checked again because the
            // lines below index these two spans, and a bound is worth more here than the branch it
            // costs - `validate()` is a property of the binary, not of a screen assembled by hand.
            if (slot->state >= indicator->stateKeys.size()) {
                return refuse(ScreenError::StateOutOfRange);
            }
            if (indicator->colorTokens.size() != indicator->stateKeys.size()) {
                return refuse(ScreenError::StatusHasNoTint);
            }

            const auto colour = theme.resolve(indicator->colorTokens[slot->state]);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }

            // The state's tint with the state's word over it - the composition `recordCaptionedField()`
            // owns, shared with a button since #261. An unbound text binding means no word, and the
            // field is then the opaque rectangle #255 draws.
            if (const auto captioned = recordCaptionedField(list, text, node.bounds, indicator->stateKeys[slot->state], *colour, theme, stats, node.mirrored);
                !captioned.has_value()) {
                return refuse(captioned.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }

            ++stats.states;
            ++stats.steps;
            continue;
        }

        // A `PatientBanner` (#547, ADR-082): the face, each field's caption and value, and a word wherever the
        // identity is not confirmed. A quality that is not `Valid`, no slot or no text shows no value: an
        // identity that is not vouched for, or cannot be labelled, is not drawn at all.
        if (const auto* banner = std::get_if<PatientBannerSpec>(&node.payload); banner != nullptr) {
            const PatientSlot* bound  = patients.find(node.id);
            const StateSlot*   stated = states.find(node.id);
            const bool         valid  = stated == nullptr || stated->quality == static_cast<std::uint8_t>(DataQuality::Valid);
            const PatientSlot* identity  = valid && text.bound() ? bound : nullptr;
            const bool         sure   = identity != nullptr && identity->confirmed;
            const auto         colour = theme.resolve(sure ? patientConfirmedToken : patientDoubtToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 face = quantise(*colour);
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), face); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            if (text.bound()) {
                const auto ink = theme.inkOnFace(face);
                if (!ink.has_value()) {
                    return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }
                for (const PatientColumn& column : banner->columns) {
                    if (const auto written = recordWord(list,
                                                        text,
                                                        facing(node, patientCaptionArea(column, node.bounds)),
                                                        patientCaptionKey(column.field),
                                                        *ink,
                                                        stats,
                                                        node.mirrored,
                                                        false);
                        !written.has_value()) {
                        return refuse(written.error());
                    }
                    if (identity == nullptr) {
                        continue;
                    }
                    std::array<char32_t, patientDateCells> date{};
                    std::span<const char32_t>              value = column.field == PatientField::Name ? identity->name : identity->identifier;
                    if (column.field == PatientField::DateOfBirth) {
                        // Proved by `PatientBinding::create()` just above, and checked again because it is drawn.
                        if (!identity->dateOfBirth.has_value() || !validDate(*identity->dateOfBirth)) {
                            return refuse(ScreenError::PatientDateInvalid);
                        }
                        const CivilDate born  = *identity->dateOfBirth;  // a year of one to four digits
                        const auto      digit = [](std::int32_t number, std::int32_t place) noexcept {
                            return static_cast<char32_t>(U'0' + static_cast<std::uint32_t>((number / place) % 10));
                        };
                        date  = {digit(born.year, 1000), digit(born.year, 100), digit(born.year, 10), digit(born.year, 1), U'-',
                                 digit(std::int32_t{born.month}, 10),  digit(std::int32_t{born.month}, 1),  U'-',                 digit(std::int32_t{born.day}, 10),  digit(std::int32_t{born.day}, 1)};
                        value = date;
                    }
                    // Mirrored, the value ends against the reading edge, under its caption: the cells it occupies are
                    // measured and placed there. They still run as the value is typed.
                    NodeRect cells = facing(node, patientValueArea(column, node.bounds));
                    if (node.mirrored) {
                        const auto used = measureField(*text.font(), value.size());
                        if (!used.has_value()) {
                            return refuse(asScreenError(used.error()));
                        }
                        cells.x += cells.width - static_cast<std::int32_t>(used->width);
                        cells.width = static_cast<std::int32_t>(used->width);
                    } else {
                        cells.width = column.gridWidth;
                    }
                    const std::size_t before = list.vertices().size();
                    if (const auto drawn = recordField(list,
                                                       *text.font(),
                                                       column.charsetRanges,
                                                       toRect(cells),
                                                       column.cells,
                                                       value,
                                                       std::nullopt,
                                                       *ink,
                                                       text.windowAt(0));
                        !drawn.has_value()) {
                        return refuse(asScreenError(drawn.error()));
                    }
                    if (!readingFitsNode(list, before, cells)) {
                        return refuse(ScreenError::FieldOverflowsNode);
                    }
                    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
                }
                if (!sure) {
                    if (const auto written = recordWord(list,
                                                        text,
                                                        facing(node, patientStatusArea(*banner, node.bounds)),
                                                        identity == nullptr ? patientUnavailableKey : patientUnconfirmedKey,
                                                        *ink,
                                                        stats,
                                                        node.mirrored,
                                                        true);  // centred, so it never reads as one more caption
                        !written.has_value()) {
                        return refuse(written.error());
                    }
                }
            }
            if (identity != nullptr) {
                ++stats.identities;
            } else {
                ++stats.deferred;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `DeviceStatus` (#546, ADR-081): one face over the node and, only for a bound state whose quality is
        // `Valid`, that state's symbol and word. Anything else draws the empty neutral face, so a status that is
        // unknown or no longer vouched for never reads as one of the states.
        if (const auto* device = std::get_if<DeviceStatusSpec>(&node.payload); device != nullptr) {
            const StatusSlot* bound = status.find(node.id);
            // Proved by `StatusBinding::create()` and checked again, because the lines below index these spans -
            // also for a state about to be withheld, which is still a caller's mistake.
            if (bound != nullptr && (bound->state >= device->stateKeys.size() || bound->state >= device->symbols.size())) {
                return refuse(ScreenError::StateOutOfRange);
            }
            if (!device->colorTokens.empty() && device->colorTokens.size() != device->stateKeys.size()) {
                return refuse(ScreenError::StatusHasNoTint);
            }
            const StatusSlot* slot   = shownStatus(node, status, states);
            const auto        colour = theme.resolve(slot != nullptr ? deviceStatusToken(*device, slot->state) : deviceStatusNeutralToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 face = quantise(*colour);
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), face); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            if (slot != nullptr) {
                const auto ink = theme.inkOnFace(face);
                if (!ink.has_value()) {
                    return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }
                if (const auto captioned = recordCaptionedField(
                        list, text, facing(node, deviceStatusLabel(node.bounds)), device->stateKeys[slot->state], *colour, theme, stats, node.mirrored);
                    !captioned.has_value()) {
                    return refuse(captioned.error());
                }
                const DeviceStatusSymbol& symbol = device->symbols[slot->state];
                const NodeRect            placed = facing(node, deviceStatusSymbol(symbol, node.bounds));
                for (const IconRect& rect : symbol.rects) {
                    // The symbol itself is reflected only when it is marked directional.
                    const NodeRect part = facing(node.mirrored && symbol.directional,
                                                 NodeRect{.x = placed.x + rect.x, .y = placed.y + rect.y, .width = rect.width, .height = rect.height},
                                                 placed);
                    if (const auto recorded = list.addSolidRect(toRect(part), *ink); !recorded.has_value()) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                    ++stats.rects;
                    ++stats.steps;
                }
                ++stats.states;
            } else {
                ++stats.deferred;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A choice control (#449): the face its token names, over the whole node; in each option's cell
        // the mark of the bound value and the option's word. With no value bound there is no mark.
        if (const auto* choice = std::get_if<ChoiceSpec>(&node.payload); choice != nullptr) {
            const ChoiceSlot* slot = choices.find(node.id);
            // Proved by `ChoiceBinding::create()` just above, and checked again because `value` indexes
            // the key list below.
            if (slot != nullptr && slot->value >= valueCount(*choice)) {
                return refuse(ScreenError::ChoiceOutOfRange);
            }
            if (slot != nullptr && slot->checked.size() != (choice->kind == ChoiceKind::Checklist ? choice->keys.size() : 0U)) {
                return refuse(ScreenError::ChecklistLength);
            }
            const auto colour = theme.resolve(choice->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 face = quantise(*colour);
            const auto                   ink  = theme.inkOnFace(face);
            if (!ink.has_value()) {
                return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), face); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;

            for (std::size_t option = 0; option < optionCount(*choice) && option < maxChoiceOptions; ++option) {
                const NodeRect cell = facing(node, choiceCell(*choice, node.bounds, option));
                // A `Checklist`'s item with no boolean has no mark, as an unbound control has none.
                const bool listed = choice->kind == ChoiceKind::Checklist;
                if (slot != nullptr && (!listed || (option < slot->checked.size() && slot->checked[option].has_value()))) {
                    const bool on = listed ? *slot->checked[option] : isExclusive(choice->kind) ? slot->value == option : slot->value == 1;
                    if (const auto marked = recordChoiceMark(list, choice->kind, facing(node.mirrored, choiceMark(choice->kind, cell), cell), on, *ink, face, stats, node.mirrored);
                        !marked.has_value()) {
                        return refuse(marked.error());
                    }
                }
                // A `Switch` says its state in words, so which word is the value's; without one it
                // says neither rather than guessing.
                const bool switched = choice->kind == ChoiceKind::Switch;
                const auto key      = switched ? (slot != nullptr ? static_cast<std::size_t>(slot->value) : choice->keys.size()) : option;
                if (key < choice->keys.size() && text.bound()) {
                    if (const auto captioned = recordCaptionedField(
                            list, text, facing(node.mirrored, choiceLabel(choice->kind, cell), cell), choice->keys[key], *colour, theme, stats, node.mirrored);
                        !captioned.has_value()) {
                        return refuse(captioned.error());
                    }
                }
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            if (slot != nullptr) {
                ++stats.choices;
            }
            ++stats.steps;
            continue;
        }

        // A selection control (#486): its face, and on it what it shows closed. An open `Dropdown`'s
        // list is drawn after the loop.
        if (const auto* selection = std::get_if<SelectionSpec>(&node.payload); selection != nullptr) {
            const SelectionSlot* slot = selections.find(node.id);
            if (slot != nullptr) {
                // Proved by `SelectionBinding::create()` above, and checked again because it indexes keys.
                if (const auto accepted = checkSelection(*selection, *slot); !accepted.has_value()) {
                    return refuse(accepted.error());
                }
            }
            SelectionSlot view               = slot != nullptr ? *slot : SelectionSlot{.nodeId = node.id};
            const auto [frame, from]         = transitionAt(node.id, selection->transition);
            const std::uint8_t opacityBefore = list.opacity();
            if (from.has_value()) {
                SelectionSlot left = view;
                left.first         = *from;
                // Checked whether or not this frame shows it: a transition from a page that does not exist is refused.
                if (const auto accepted = checkSelection(*selection, left); !accepted.has_value()) {
                    return refuse(accepted.error());
                }
                view = frame.outgoing ? left : view;
                list.setOpacity(faded(opacityBefore, frame.opacity));
            }
            const auto drawn = recordSelection(list, *selection, node.bounds, view, text, theme, stats, node.mirrored);
            list.setOpacity(opacityBefore);
            if (!drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            if (view.selected.has_value()) {
                ++stats.selections;
            }
            ++stats.steps;
            continue;
        }

        // A scalar indicator, a scale or an activity face (#490): drawn on whatever is beneath it, in the
        // node's one colour plus its zones'.
        if (const auto* scalar = std::get_if<ScalarSpec>(&node.payload); scalar != nullptr) {
            const ScalarSlot* slot = scalars.find(node.id);
            // Proved by `ScalarBinding::create()` just above, and checked again because it places pixels.
            if (slot != nullptr) {
                if (const auto accepted = checkScalarValue(*scalar, slot->value); !accepted.has_value()) {
                    return refuse(accepted.error());
                }
            }
            const auto colour = theme.resolve(scalar->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto drawn = recordScalar(list, *scalar, node.bounds, slot, theme, quantise(*colour), stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            if (slot != nullptr) {
                ++stats.scalars;
            }
            ++stats.steps;
            continue;
        }
        if (const auto* chart = std::get_if<ChartSpec>(&node.payload); chart != nullptr) {
            const auto colour = theme.resolve(chart->axisColorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto drawn = recordChart(list, *chart, node, charts, text, theme, *colour, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (chart->kind == ChartKind::TrendChart) {
                const TrendSlot* slot = trends.find(node.id);
                if (slot != nullptr && text.bound()) {
                    if (const auto drawn = recordTrend(list, *chart, node, *slot, text, theme, *colour, stats); !drawn.has_value()) {
                        return refuse(drawn.error());
                    }
                }
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }
        if (const auto* table = std::get_if<TableSpec>(&node.payload); table != nullptr) {
            const TableSlot* slot = tables.find(node.id);
            if (slot == nullptr || !text.bound()) {
                ++stats.deferred;
                continue;
            }
            TableSlot  view                  = *slot;
            const auto [frame, from]         = transitionAt(node.id, table->transition);
            const std::uint8_t opacityBefore = list.opacity();
            if (from.has_value()) {
                TableSlot left = view;
                left.first     = *from;
                if (const auto accepted = checkTable(*table, left); !accepted.has_value()) {
                    return refuse(accepted.error());
                }
                view = frame.outgoing ? left : view;
                list.setOpacity(faded(opacityBefore, frame.opacity));
            }
            const auto drawn = recordTable(list, screen, node, *table, view, text, theme, stats);
            list.setOpacity(opacityBefore);
            if (!drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.tables;
            ++stats.steps;
            continue;
        }
        if (const auto* scale = std::get_if<ScaleSpec>(&node.payload); scale != nullptr) {
            const auto colour = theme.resolve(scale->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto drawn = recordScale(list, *scale, node.bounds, theme, quantise(*colour), text.bound() ? text.font() : nullptr,
                                               text.bound() ? text.windowAt(0) : mdux::text::draw::SheetWindow{}, numberFormatOf(text), stats);
                !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }
        if (const auto* activity = std::get_if<ActivityIndicatorSpec>(&node.payload); activity != nullptr) {
            const auto colour = theme.resolve(activity->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            // The still face is the turn's first step, so an unbound clock and reduced motion draw the same pixels.
            const std::int64_t turned = activity->periodMs == 0 || motion.reducedMotion
                                            ? 0
                                            : static_cast<std::int64_t>(periodicStep(activity->periodMs, motion.nowMs)) * 360'000
                                                  / (activity->periodMs / animationStepMs);
            if (const auto drawn = recordActivity(list, node.bounds, quantise(*colour), turned, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A range control (#450): the face its token names; on it the track or the two buttons, and,
        // where a value is bound and there is a font to write it with, the number with its unit and the
        // thumb. Never one without the other: a thumb alone would be a value with no unit.
        if (const auto* range = std::get_if<RangeSpec>(&node.payload); range != nullptr) {
            const RangeSlot* slot = text.bound() ? ranges.find(node.id) : nullptr;
            // Proved by `RangeBinding::create()` just above, and checked again because it places pixels.
            if (slot != nullptr) {
                if (const auto accepted = checkRangeValues(*range, slot->value, slot->upper); !accepted.has_value()) {
                    return refuse(accepted.error());
                }
            }
            const auto colour = theme.resolve(range->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 face = quantise(*colour);
            const auto                   ink  = theme.inkOnFace(face);
            if (!ink.has_value()) {
                return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), face); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            const auto drawn = recordRange(list, *range, node.bounds, slot, slot != nullptr ? text.font() : nullptr, *ink, text.windowAt(0), numberFormatOf(text), stats);
            if (!drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            if (slot != nullptr) {
                ++stats.ranges;
            }
            ++stats.steps;
            continue;
        }

        // A `Button` or a `CriticalButton` whose label this caller can draw. Both draw the same
        // thing - the face their single token names, with their label's word over it - and neither
        // is ever deferred, for the reason the module comment gives under "Why a button's rectangle
        // is its face": that rectangle is the control's hit target as well as its golden's, and a
        // control an operator cannot see is worse than one they cannot read. With no locale bound
        // this falls through to the field path below and paints the opaque face, exactly as an
        // unbound `NumericDisplay` paints its field.
        //
        // What a press *does* is not asked here. `resolvePress()` owns that, and it is a separate
        // question from what a frame shows: a screen is drawn many times between presses, and the
        // press path reads no binding and records nothing.
        // A `QuantityInput` (#541). Unbound text it falls through to the field path and draws nothing of its own.
        if (const auto* quantity = std::get_if<QuantitySpec>(&node.payload); quantity != nullptr && text.bound()) {
            const bool entering = quantityEntry.screenId == screen.id && quantityEntry.nodeId == node.id;
            if (const auto drawn = recordQuantity(list, text, node, *quantity, entering ? &quantityEntry : nullptr, quantities.find(node.id), theme, stats);
                !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `LimitEditor` (#542): tracks always, numbers and thumbs only for a bound pair in a bound font.
        if (const auto* limit = std::get_if<LimitSpec>(&node.payload); limit != nullptr) {
            const LimitSlot* slot = limits.find(node.id);
            if (slot != nullptr) {
                if (const auto accepted = checkLimitPair(*limit, slot->low, slot->high); !accepted.has_value()) {
                    return refuse(accepted.error());
                }
            }
            const bool editing = limitEdit.screenId == screen.id && limitEdit.nodeId == node.id && limitEdit.editing;
            if (const auto drawn = recordLimits(list, text, node, *limit, editing ? &limitEdit : nullptr, slot, theme, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `ScreenLock` (#548): its locked face, or nothing at all while the screen is open. It is drawn locked
        // whether or not the host has bound it, because the screen takes no input then.
        if (const auto* lockSpec = std::get_if<ScreenLockSpec>(&node.payload); lockSpec != nullptr) {
            if (lockedNow) {
                if (const auto drawn = recordLock(list, text, node, *lockSpec, shownGesture, theme, stats); !drawn.has_value()) {
                    return refuse(drawn.error());
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
            }
            ++stats.steps;
            continue;
        }

        // A `ConfirmAction` (#540). Unbound it falls through to the field path and is its face alone.
        if (const auto* confirmSpec = std::get_if<ConfirmSpec>(&node.payload); confirmSpec != nullptr && text.bound()) {
            const bool worked = confirm.screenId == screen.id && confirm.nodeId == node.id;
            if (const auto drawn = recordConfirm(list,
                                                 text,
                                                 node,
                                                 *confirmSpec,
                                                 worked ? confirm.phase : ConfirmPhase::Idle,
                                                 worked ? confirm.progress : 0U,
                                                 theme,
                                                 stats);
                !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        if (const std::optional<ButtonFace> face = buttonFace(node.payload); face.has_value() && text.bound()) {
            const auto colour = theme.resolve(face->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto captioned = recordCaptionedField(list, text, node.bounds, face->labelKey, *colour, theme, stats, node.mirrored, centresWord(node.payload), faceLookOf(node.payload)); !captioned.has_value()) {
                return refuse(captioned.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }

            ++stats.steps;
            continue;
        }

        // An `IconButton` (#487): the face its token names, its symbol and its word in the ink paired
        // with the face. Unbound it falls through to the field path and is its face alone.
        if (const auto* button = std::get_if<IconButtonSpec>(&node.payload); button != nullptr && text.bound()) {
            const auto colour = theme.resolve(button->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 face = quantise(*colour);
            const auto                   ink  = theme.inkOnFace(face);
            if (!ink.has_value()) {
                return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), face); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            if (const auto captioned =
                    recordCaptionedField(
                    list, text, facing(node, iconButtonLabel(node.bounds, button->placement)), button->labelKey, *colour, theme, stats, node.mirrored);
                !captioned.has_value()) {
                return refuse(captioned.error());
            }
            const NodeRect symbol = facing(node, iconButtonIcon(*button, node.bounds));
            for (const IconRect& rect : button->rects) {
                // The symbol itself is reflected only when it is marked directional.
                const NodeRect placed = facing(node.mirrored && button->directional,
                                               NodeRect{.x = symbol.x + rect.x, .y = symbol.y + rect.y, .width = rect.width, .height = rect.height},
                                               symbol);
                if (const auto recorded = list.addSolidRect(toRect(placed), *ink); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A card (#532): its ground, its border and its title. Its children are nodes of their own, drawn after it.
        if (const auto* card = std::get_if<CardSpec>(&node.payload); card != nullptr) {
            if (const auto drawn = recordCard(list, node, *card, text, theme, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // `Tabs` and `Pager` (#532): the strip only. The page shown is the nodes placed in it.
        if (const auto* paged = std::get_if<PagedSpec>(&node.payload); paged != nullptr) {
            const PageSlot* slot = pages.find(node.id);
            if (const auto drawn = recordStrip(list, node, *paged, slot, text, theme, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `Menu` (#534): its rows and, where it pages, the strip.
        // A drawer's ground and outline (#534); its content is nodes of their own, drawn after it.
        if (std::holds_alternative<DrawerSpec>(node.payload)) {
            if (const auto drawn = recordDrawer(list, node, theme, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `Toast` (#536): the notice its queue shows at the injected time, or nothing. One with no queue bound to
        // it, or no words to write, is deferred like any other unbound live content.
        if (const auto* toast = std::get_if<ToastSpec>(&node.payload); toast != nullptr) {
            if (!notices.bound() || notices.nodeId() != node.id || !text.bound()) {
                ++stats.deferred;
                continue;
            }
            if (const auto notice = notices.shownAt(motion.nowMs, motion.reducedMotion); notice.has_value()) {
                list.setOpacity(faded(baseOpacity, notice->opacity));
                if (const auto drawn = recordNotice(list, node, toast->messageKeys[notice->message], text, theme, stats); !drawn.has_value()) {
                    return refuse(drawn.error());
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.steps;
            }
            continue;
        }

        if (const auto* menu = std::get_if<MenuSpec>(&node.payload); menu != nullptr) {
            if (const auto drawn = recordMenu(list, node, *menu, pages.find(node.id), text, theme, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A dialog (#533): its title, a `MessageBox`'s text, and one face per answer, each with its word.
        // A `Dialog`'s children are nodes of their own, drawn after it.
        if (const auto* dialog = std::get_if<DialogSpec>(&node.payload); dialog != nullptr) {
            const auto ink = theme.resolve(faceBorderToken);
            if (!ink.has_value()) {
                return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            if (text.bound()) {
                const std::size_t lines = dialog->kind == DialogKind::MessageBox ? 2U : 1U;
                for (std::size_t line = 0; line < lines; ++line) {
                    const NodeRect area    = facing(node, line == 0 ? dialogTitle(node.bounds) : dialogBody(node.bounds));
                    const auto     records = runFor(text, line == 0 ? dialog->titleKey : dialog->textKey, 0);
                    if (!records.has_value()) {
                        return refuse(records.error());
                    }
                    const mdux::font::FontPackage& face = *text.fontAt(0);
                    const auto                     extent = measureInk(face, *records);
                    if (!extent.has_value()) {
                        return refuse(extent.error());
                    }
                    stats.steps += static_cast<std::uint32_t>(records->size() / mdux::text::draw::recordSize);
                    if (!extent->inked) {
                        continue;
                    }
                    if (extent->width() > static_cast<mdux::core::Px>(area.width) || extent->height() > static_cast<mdux::core::Px>(area.height)) {
                        return refuse(ScreenError::TextOverflowsNode);
                    }
                    const auto originX = node.mirrored ? static_cast<mdux::core::Px>(area.x + area.width) - extent->right
                                                       : static_cast<mdux::core::Px>(area.x) - extent->left;
                    const auto originY = static_cast<mdux::core::Px>(area.y) - extent->top;
                    const std::size_t verticesBefore = list.vertices().size();
                    if (const auto recorded = mdux::text::draw::recordRun(list, face, *records, originX, originY, quantise(*ink), text.windowAt(0));
                        !recorded.has_value()) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                    stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                }
            }
            for (std::size_t answer = 0; answer < dialogAnswers(dialog->buttons); ++answer) {
                const NodeRect face = facing(node, dialogButton(*dialog, node.bounds, answer));
                if (text.bound()) {
                    if (const auto captioned = recordCaptionedField(list, text, face, dialogAnswerKey(dialog->buttons, answer), *ink, theme, stats, node.mirrored);
                        !captioned.has_value()) {
                        return refuse(captioned.error());
                    }
                } else {
                    if (const auto recorded = list.addSolidRect(toRect(face), quantise(*ink)); !recorded.has_value()) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                    ++stats.rects;
                }
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            continue;
        }

        // A `ButtonGroup` (#487): one face per key, each with its word. Unbound, the faces alone, so
        // every press target is still visible.
        if (const auto* group = std::get_if<ButtonGroupSpec>(&node.payload); group != nullptr) {
            const auto colour = theme.resolve(group->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            for (std::size_t key = 0; key < group->keys.size() && key < maxButtonGroupKeys; ++key) {
                const NodeRect face = buttonGroupFace(buttonGroupCell(*group, node.bounds, key), node.bounds);
                if (text.bound()) {
                    if (const auto captioned = recordCaptionedField(list, text, face, group->keys[key], *colour, theme, stats); !captioned.has_value()) {
                        return refuse(captioned.error());
                    }
                } else {
                    if (const auto recorded = list.addSolidRect(toRect(face), quantise(*colour)); !recorded.has_value()) {
                        return refuse(ScreenError::BudgetExhausted);
                    }
                    ++stats.rects;
                }
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            continue;
        }

        // A date or time control (#489): drawn from its slot, and deferred without one.
        if (const auto* date = std::get_if<DateTimeSpec>(&node.payload); date != nullptr) {
            const DateTimeSlot* slot = dates.find(node.id);
            if (slot == nullptr || !text.bound()) {
                ++stats.deferred;
                continue;
            }
            if (const auto drawn = recordDateTime(list, node, *date, *slot, text, theme, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.dates;
            continue;
        }

        // An on-screen keyboard (#488): one face per key of the bound locale, each with its legend. With no
        // text bound there is no locale to take keys from, so the node is deferred.
        if (const auto* keyboard = std::get_if<KeyboardSpec>(&node.payload); keyboard != nullptr) {
            if (!text.bound()) {
                ++stats.deferred;
                continue;
            }
            const KeyboardLocale* const keys = keyboard->find(text.locale());
            if (keys == nullptr) {
                return refuse(ScreenError::KeyboardLocaleMismatch);
            }
            const auto fill = theme.resolve(keyFaceToken);
            if (!fill.has_value()) {
                return refuse(fill.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 face = quantise(*fill);
            const auto                   ink  = theme.inkOnFace(face);
            if (!ink.has_value()) {
                return refuse(ink.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const auto envelope = keyEnvelope(*text.font());
            if (!envelope.has_value()) {
                return refuse(ScreenError::KeyboardKeyOutsideFace);
            }
            const bool shifted = keyboards.shifted == node.id;
            for (std::size_t key = 0; key < keys->keys.size(); ++key) {
                const mdux::core::Rect box = toRect(keyboardFace(keyboardCell(*keys, node.bounds, key)));
                if (const auto recorded = list.addSolidRect(box, face); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;
                const std::size_t before = list.vertices().size();
                if (const auto recorded = recordKeyLegend(list, *text.font(), *envelope, box, keyLegend(keys->keys[key], shifted), *ink, text.windowAt(0));
                    !recorded.has_value()) {
                    return refuse(recorded.error() == FieldError::ListRejected ? ScreenError::BudgetExhausted : ScreenError::KeyboardKeyOutsideFace);
                }
                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - before) / 4);
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            continue;
        }

        // A swept waveform (#543). Without a font it is deferred: no trace without the name of its channel.
        if (const auto* sweep = std::get_if<SweepSpec>(&node.payload); sweep != nullptr) {
            if (!text.bound()) {
                ++stats.deferred;
                continue;
            }
            if (const auto drawn = recordSweepWaveform(list, *sweep, node, sweeps, text, theme, motion.nowMs * 1000U, stats); !drawn.has_value()) {
                return refuse(drawn.error());
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.steps;
            continue;
        }

        // A `SignalTrace` the caller has samples for. Everything else about the node - where it is,
        // which token it draws with - is still the artifact's; what the binding adds is the samples
        // and the scale, which no compiled screen can carry (see `SignalSlot`).
        if (const auto* trace = std::get_if<SignalTraceSpec>(&node.payload); trace != nullptr) {
            if (const SignalSlot* slot = signals.find(trace->streamSource); slot != nullptr) {
                const auto colour = theme.resolve(trace->colorToken);
                if (!colour.has_value()) {
                    return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
                }

                // The field at reduced coverage, then the stroke at full tint. See Screen.cppm,
                // `boundFieldCoverage`, for why one tint at two coverages is the only
                // composition a `ColorHash` golden and an additive draw list both admit.
                mdux::core::ColorRgba8 fieldColour = quantise(*colour);
                fieldColour.a                      = quantise((*colour)[3] * boundFieldCoverage);
                if (const auto recorded = list.addSolidRect(toRect(node.bounds), fieldColour); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;

                const std::size_t verticesBefore = list.vertices().size();
                if (const auto recorded = mdux::medui::recordTrace(list, toRect(node.bounds), *slot->ring, slot->style, quantise(*colour));
                    !recorded.has_value()) {
                    // `recordTrace()` rolls its own trace back and this rolls the whole frame back.
                    // Its error *is* forwarded, unlike the label path's: every way it fails is a
                    // distinct thing the caller can act on, and none of them was already refused here.
                    return refuse(asScreenError(recorded.error()));
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }

                // Payload-proportional work, bounded by `maxSamplesPerTrace` exactly as a label's is
                // by `maxGlyphsPerRun`. Counted here so the bounded-work tests keep reporting a
                // number that is still a function of what this frame actually did.
                stats.steps += static_cast<std::uint32_t>(slot->ring->count);
                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                ++stats.traces;
                ++stats.steps;
                continue;
            }
        }

        // A `VulkanViewport` the caller has a grid for. Unlike every branch above and below, an
        // unbound one falls through to nothing rather than to the generic field-painting path just
        // beyond this loop: `fieldColorToken()` has no case for `VulkanViewportSpec` (deliberately -
        // see the module comment), so an unmatched node reaches the `deferred` counter below exactly
        // as it did before #323.
        if (const auto* viewport = std::get_if<VulkanViewportSpec>(&node.payload); viewport != nullptr) {
            if (const ViewportSlot* slot = viewports.find(viewport->streamSource); slot != nullptr) {
                const std::size_t verticesBefore = list.vertices().size();
                if (const auto recorded = mdux::medui::recordWaterfall(list, toRect(node.bounds), *slot->grid, slot->style); !recorded.has_value()) {
                    // `recordWaterfall()` rolls its own writes back and this rolls the whole frame
                    // back, exactly as the trace path above. Its error is forwarded for the same
                    // reason: every way it fails is a distinct, actionable thing, and none of them
                    // was already refused here.
                    return refuse(asScreenError(recorded.error()));
                }
                if (!withinScreenBudget()) {
                    return refuse(ScreenError::BudgetExhausted);
                }

                // Payload-proportional work, bounded by `maxWaterfallRows * maxWaterfallBins` exactly
                // as a trace's is by `maxSamplesPerTrace`.
                stats.steps += static_cast<std::uint32_t>(slot->grid->rowCount * slot->grid->bins);
                stats.rects += static_cast<std::uint32_t>((list.vertices().size() - verticesBefore) / 4);
                ++stats.waterfalls;
                ++stats.steps;
                continue;
            }
        }

        // A mark (#493) is dark on light whatever the theme: a scanner reads contrast, not a palette. The
        // paper fills the node, so the quiet zone is part of what is drawn.
        if (const auto* mark = std::get_if<MarkSpec>(&node.payload); mark != nullptr) {
            constexpr mdux::core::ColorRgba8 paper{255, 255, 255, 255};
            constexpr mdux::core::ColorRgba8 ink{0, 0, 0, 255};
            if (const auto recorded = list.addSolidRect(toRect(node.bounds), paper); !recorded.has_value()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            ++stats.rects;
            ++stats.steps;
            for (const IconRect& run : mark->modules) {
                if (const auto recorded = list.addSolidRect(toRect(markRun(*mark, node.bounds, run)), ink); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            continue;
        }

        // An `Icon`'s geometry is already in the node (#448): solid rectangles in one token, at most
        // `maxIconRects` of them, and nothing read from outside the compiled screen.
        if (const auto* icon = std::get_if<IconSpec>(&node.payload); icon != nullptr) {
            const auto colour = theme.resolve(icon->colorToken);
            if (!colour.has_value()) {
                return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
            }
            const mdux::core::ColorRgba8 tint = quantise(*colour);
            for (const IconRect& rect : icon->rects) {
                // `mirrored` is set on an `Icon` only when its symbol is directional.
                const NodeRect placed = facing(
                    node, NodeRect{.x = node.bounds.x + rect.x, .y = node.bounds.y + rect.y, .width = rect.width, .height = rect.height});
                if (const auto recorded = list.addSolidRect(toRect(placed), tint); !recorded.has_value()) {
                    return refuse(ScreenError::BudgetExhausted);
                }
                ++stats.rects;
                ++stats.steps;
            }
            if (!withinScreenBudget()) {
                return refuse(ScreenError::BudgetExhausted);
            }
            continue;
        }

        const std::optional<std::string_view> field = fieldColorToken(node.payload);
        if (!field.has_value()) {
            // Visited and left undrawn. The module comment says which components these are and why
            // each one's appearance is not decidable from a compiled screen alone.
            ++stats.deferred;
            continue;
        }

        // One path for every node whose whole rectangle is filled with one token - the `Row`
        // background the solver synthesised, a `Divider` (#447), and since #255 the field a `NumericDisplay` or a
        // `SignalTrace` reserves. They differ in what will later be drawn *inside* the rectangle and
        // not at all in what fills it, so a second copy of this arithmetic would only be a place for
        // the two to drift.
        const auto colour = theme.resolve(*field);
        if (!colour.has_value()) {
            return refuse(colour.error() == ThemeError::MalformedToken ? ScreenError::MalformedColorToken : ScreenError::UnknownColorToken);
        }

        // A button with no locale bound is its face alone, with the look it has beside its word (#524).
        if (const auto recorded = recordFace(list, node.bounds, quantise(*colour), faceLookOf(node.payload), theme, stats); !recorded.has_value()) {
            return refuse(recorded.error());
        }
        // Measured rather than predicted: a rectangle costs four vertices and six indices, and
        // extends the current command or starts a new one depending on the clip. Reading the deltas
        // keeps this from carrying a second copy of arithmetic `DrawList` already owns.
        if (!withinScreenBudget()) {
            return refuse(ScreenError::BudgetExhausted);
        }
        ++stats.steps;
    }

    if (previous != nullptr && !isOpen(*previous)) {
        if (const auto failed = drawStatesOver(*previous); failed.has_value()) {
            return refuse(*failed);
        }
    }
    list.setOpacity(baseOpacity);

    if (openList != nullptr) {
        const CompiledNode* node = screen.find(openList->nodeId);
        if (node == nullptr) {
            return refuse(ScreenError::UnknownSelectionNode);
        }
        const NodePayload payload   = node->payload;
        const auto*       selection = std::get_if<SelectionSpec>(&payload);
        if (selection == nullptr) {
            return refuse(ScreenError::UnknownSelectionNode);
        }
        if (const auto drawn = recordPopup(list, *selection, node->bounds, *openList, text, theme, stats, node->mirrored); !drawn.has_value()) {
            return refuse(drawn.error());
        }
        if (const auto failed = drawStatesOver(*node); failed.has_value()) {
            return refuse(*failed);
        }
        if (!withinScreenBudget()) {
            return refuse(ScreenError::BudgetExhausted);
        }
    }

    return stats;
}

namespace {

/// Whether a surface coordinate falls inside a node's resolved rectangle, right and bottom exclusive.
///
/// 64-bit for `containedBy()`'s reason: `x + width` on two `std::int32_t` at their extremes overflows,
/// and an overflowed comparison would admit exactly the press this is written to exclude. A
/// validated screen cannot hold such a rectangle, and `resolvePress()` does not require one to have
/// been validated.
[[nodiscard]] constexpr bool covers(const NodeRect& bounds, std::int32_t x, std::int32_t y) noexcept {
    const std::int64_t left = bounds.x;
    const std::int64_t top  = bounds.y;
    return x >= left && y >= top && static_cast<std::int64_t>(x) < left + bounds.width && static_cast<std::int64_t>(y) < top + bounds.height;
}

/// The node on top at a surface coordinate among those `visible` admits; `screen.nodes.size()` when there is none.
template <typename Visible>
[[nodiscard]] std::size_t topmostAt(const ScreenPackage& screen, std::int64_t x, std::int64_t y, Visible visible) noexcept {
    if (x < 0 || y < 0 || x >= screen.surfaceWidth || y >= screen.surfaceHeight) {
        return screen.nodes.size();
    }
    for (std::size_t index = screen.nodes.size(); index > 0; --index) {
        if (visible(screen.nodes[index - 1]) && covers(screen.nodes[index - 1].bounds, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y))) {
            return index - 1;
        }
    }
    return screen.nodes.size();
}

/// Whether at least one pixel of `bounds`, an area of node `target`, is on the surface and not covered
/// by a later node. If any such pixel exists, one exists whose column is the area's left edge or a
/// later node's right edge, and whose row is its top edge or a later node's bottom edge, so only those
/// are tried.
template <typename Visible>
[[nodiscard]] bool pointerReachable(const ScreenPackage& screen, std::size_t target, const NodeRect& bounds, Visible visible) noexcept {
    const std::int64_t left   = std::max<std::int64_t>(bounds.x, 0);
    const std::int64_t top    = std::max<std::int64_t>(bounds.y, 0);
    const std::int64_t right  = static_cast<std::int64_t>(bounds.x) + bounds.width;
    const std::int64_t bottom = static_cast<std::int64_t>(bounds.y) + bounds.height;
    for (std::size_t i = target; i < screen.nodes.size(); ++i) {
        const std::int64_t x = i == target ? left : static_cast<std::int64_t>(screen.nodes[i].bounds.x) + screen.nodes[i].bounds.width;
        if (x < left || x >= right) {
            continue;
        }
        for (std::size_t j = target; j < screen.nodes.size(); ++j) {
            const std::int64_t y = j == target ? top : static_cast<std::int64_t>(screen.nodes[j].bounds.y) + screen.nodes[j].bounds.height;
            if (y >= top && y < bottom && topmostAt(screen, x, y, visible) == target) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] bool isEligible(std::string_view id, KeyboardOperator::Ineligible ineligible) noexcept {
    return std::ranges::find(ineligible, id) == ineligible.end();
}

/// How many focus stops a node has if it is a control: one per separately operated part.
[[nodiscard]] std::size_t stopsOf(const CompiledNode& node) noexcept {
    const NodePayload payload = node.payload;  // copied for the reason `actionOf()` records
    // A `LimitEditor` is one stop per limit (#542). Its answers, and a `QuantityInput`'s, are the commit and cancel keys.
    if (std::holds_alternative<LimitSpec>(payload)) {
        return 2U;
    }
    return std::holds_alternative<QuantitySpec>(payload) ? 1U : controlParts(payload);
}

/// What `spec`'s control shows now: its slot, or closed at the first page.
[[nodiscard]] SelectionSlot viewOf(const SelectionBinding& selections, std::string_view nodeId) noexcept {
    const SelectionSlot* slot = selections.find(nodeId);
    return slot != nullptr ? *slot : SelectionSlot{.nodeId = nodeId};
}

/// Whether a control is worked by a pointer alone: on-screen keys (ADR-054: a device with keys to move a focus
/// has keys to type), a date control's buttons and days (ADR-055), and a `SlideToConfirm`, whose drag has no key
/// that means the same (ADR-075).
[[nodiscard]] bool pointerOnly(const NodePayload& payload) noexcept {
    const auto* confirm = std::get_if<ConfirmSpec>(&payload);
    return std::holds_alternative<KeyboardSpec>(payload) || std::holds_alternative<DateTimeSpec>(payload)
           || (confirm != nullptr && confirm->mode == ConfirmMode::SlideToConfirm);
}

[[nodiscard]] bool isFocusable(const ScreenPackage&         screen,
                               std::size_t                  index,
                               std::size_t                  option,
                               KeyboardOperator::Ineligible ineligible,
                               const SelectionBinding&      selections,
                               const TableBinding&          tables,
                               const PageBinding&           pages,
                               const ImageBinding&          image) noexcept {
    const CompiledNode& node    = screen.nodes[index];
    const NodePayload   payload = node.payload;  // copied for the reason `actionOf()` records
    const bool          control = hasInteraction(payload) && !pointerOnly(payload);
    if (!control || option >= stopsOf(node) || !isEligible(node.id, ineligible) || !nodeShown(screen, node, pages) || beneathDrawer(screen, node, pages)) {
        return false;
    }
    // A selector whose picture is not shown has no region to choose (#549).
    if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload); selector != nullptr && !regionImageShown(screen, node, *selector, image)) {
        return false;
    }
    // An unbound pager has nowhere to go from, so its buttons are not stops (#532).
    if (const auto* paged = std::get_if<PagedSpec>(&payload); paged != nullptr && paged->kind == PagedKind::Pager && pages.find(node.id) == nullptr) {
        return false;
    }
    // A `Wizard`'s button is a stop only where it moves: forward from an incomplete step is refused here as it is
    // to a pointer (#535).
    if (const auto* paged = std::get_if<PagedSpec>(&payload); paged != nullptr && paged->kind == PagedKind::Wizard) {
        const PageSlot* slot = pages.find(node.id);
        if (slot == nullptr || !wizardStep(*paged, *slot, option == 1).has_value()) {
            return false;
        }
    }
    // A row of a menu's page that holds no item is not a stop (#534).
    if (const auto* menu = std::get_if<MenuSpec>(&payload); menu != nullptr && option < menu->rows) {
        const PageSlot* slot = pages.find(node.id);
        if (static_cast<std::size_t>(slot == nullptr ? 0U : slot->page) * menu->rows + option >= menu->itemKeys.size()) {
            return false;
        }
    }
    // While a list is open the keyboard stays in it, or on a critical control, as the pointer does.
    const SelectionSlot* open = shownList(screen, selections, pages);
    if (open != nullptr && open->nodeId != node.id && !isCriticalControl(payload)) {
        return false;
    }
    const auto visible = [&](const CompiledNode& other) noexcept { return nodeShown(screen, other, pages); };
    // An unbound table is not drawn, so its pager is not a stop.
    if (std::holds_alternative<TableSpec>(payload) && tables.find(node.id) == nullptr) {
        return false;
    }
    if (const auto* selection = std::get_if<SelectionSpec>(&payload); selection != nullptr) {
        const auto part = selectionPartArea(*selection, node.bounds, viewOf(selections, node.id), static_cast<std::uint32_t>(option), node.mirrored);
        if (!part.has_value()) {
            return false;
        }
        // A popup's parts are drawn over every node, so only what is under the node's own rectangle
        // can be covered.
        return (open != nullptr && open->nodeId == node.id && option != selectionFacePart(*selection))
               || pointerReachable(screen, index, *part, visible);
    }
    return pointerReachable(screen, index, controlPressArea(node, option), visible);
}

/// The index of `id`, if its `option` is a focusable stop; `screen.nodes.size()` otherwise.
[[nodiscard]] std::size_t focusableIndex(const ScreenPackage&         screen,
                                         std::string_view             id,
                                         std::size_t                  option,
                                         KeyboardOperator::Ineligible ineligible,
                                         const SelectionBinding&      selections,
                                         const TableBinding&          tables,
                                         const PageBinding&           pages,
                                         const ImageBinding&          image) noexcept {
    for (std::size_t index = 0; index < screen.nodes.size(); ++index) {
        if (!id.empty() && screen.nodes[index].id == id) {
            return isFocusable(screen, index, option, ineligible, selections, tables, pages, image) ? index : screen.nodes.size();
        }
    }
    return screen.nodes.size();
}

/// What activating `node` asks for; `nullopt` for a node that asks nothing. `option` is the part of a
/// control with several, and 0 for every other node. A slider asks for a value only a pointer gives, so
/// `value` is the one under it and `Enter` on a slider asks nothing (`rangeKey()` is its keyboard).
[[nodiscard]] mdux::core::Result<std::optional<PressAction>, ScreenError>
actionOf(const CompiledNode& node, std::size_t option, std::optional<std::int64_t> value, const SelectionBinding& selections) noexcept {
    // The payload is copied for `validatePayload()`'s documented reason: `std::get_if` over a
    // subobject of an external `inline` variable is refused during constant evaluation under
    // GCC 16.1 with `-fsanitize=undefined`, and a generated screen has exactly that storage.
    const NodePayload payload = node.payload;

    // A key (#488): what it types is `keyStroke()`'s to say, for the view the host holds.
    if (std::holds_alternative<KeyboardSpec>(payload)) {
        return PressAction{.nodeId = node.id, .option = static_cast<std::uint32_t>(option)};
    }

    if (const auto* button = std::get_if<ButtonSpec>(&payload); button != nullptr) {
        return PressAction{.nodeId = node.id, .requirement = button->requirement, .source = button->source, .event = std::nullopt, .repeat = button->repeat, .navigation = button->navigation};
    }

    if (const auto* button = std::get_if<IconButtonSpec>(&payload); button != nullptr) {
        return PressAction{.nodeId = node.id, .requirement = button->requirement, .source = button->source, .event = std::nullopt, .repeat = button->repeat, .navigation = button->navigation};
    }

    if (const auto* group = std::get_if<ButtonGroupSpec>(&payload); group != nullptr) {
        return PressAction{.nodeId      = node.id,
                           .requirement = group->requirement,
                           .source      = group->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option)};
    }

    // A tab asks for its page; a pager button for the one before or after, which `pagerPage()` computes (#532).
    if (const auto* paged = std::get_if<PagedSpec>(&payload); paged != nullptr) {
        const SelectionCommand command = paged->kind == PagedKind::Tabs ? SelectionCommand::Choose
                                         : option == 1                  ? SelectionCommand::NextPage
                                                                        : SelectionCommand::PreviousPage;
        return PressAction{.nodeId      = node.id,
                           .requirement = paged->requirement,
                           .source      = paged->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option),
                           .command     = command};
    }

    // An answer closes the layer the dialog is shown in (#533): `Back` is the one move it asks for.
    if (const auto* dialog = std::get_if<DialogSpec>(&payload); dialog != nullptr) {
        return PressAction{.nodeId      = node.id,
                           .requirement = dialog->requirement,
                           .source      = dialog->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option),
                           .navigation  = {.action = NavigationAction::Back},
                           .answer      = dialogAnswerName(dialog->buttons, option)};
    }

    if (const auto* critical = std::get_if<CriticalButtonSpec>(&payload); critical != nullptr) {
        // Both of these are already compile errors and neither can reach a device through the
        // normal path; see Screen.cppm for why a press is nevertheless the wrong place to be
        // lenient about them. `toWire()` is the membership test the schema uses, so an event
        // cast from a number the enumeration has no name for is caught here as well as one left
        // at `Unspecified`.
        if (critical->onPress == SystemEvent::Unspecified || toWire(critical->onPress).empty()) {
            return mdux::core::err(ScreenError::UnimplementedEvent);
        }
        if (critical->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedCriticalControl);
        }
        return PressAction{.nodeId = node.id, .requirement = critical->requirement, .source = {}, .event = critical->onPress};
    }

    // A `QuantityInput` (#541): what was pressed, and no value. `mdux.medui.quantity` acts on it.
    if (const auto* quantity = std::get_if<QuantitySpec>(&payload); quantity != nullptr) {
        if (quantity->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        return PressAction{.nodeId      = node.id,
                           .requirement = quantity->requirement,
                           .source      = quantity->source,
                           .option      = static_cast<std::uint32_t>(option),
                           .quantity    = option == 1 ? QuantityPart::Cancel : option == 2 ? QuantityPart::Confirm : QuantityPart::Field};
    }

    // A `LimitEditor` (#542): what was pressed, with no `value` and no `source` to write. `mdux.medui.limits` acts on it.
    if (const auto* limit = std::get_if<LimitSpec>(&payload); limit != nullptr) {
        if (limit->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        PressAction action{.nodeId = node.id, .requirement = limit->requirement, .option = static_cast<std::uint32_t>(option)};
        const auto  part = static_cast<LimitPart>(option);
        if (value.has_value() || part == LimitPart::Cancel || part == LimitPart::Confirm) {
            action.limit = LimitPress{.part = part, .at = value.value_or(0)};
        }
        return action;
    }

    // A `ConfirmAction` (#540) resolves to the start of its gesture and to **no event**: a host that took this for a
    // press and acted on it would have nothing to act on. `mdux.medui.confirm` mints the event.
    if (const auto* confirm = std::get_if<ConfirmSpec>(&payload); confirm != nullptr) {
        if (confirm->onPress == SystemEvent::Unspecified || toWire(confirm->onPress).empty() || toWire(confirm->mode).empty()) {
            return mdux::core::err(ScreenError::UnimplementedEvent);
        }
        if (confirm->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedCriticalControl);
        }
        return PressAction{.nodeId = node.id, .requirement = confirm->requirement, .confirm = confirm->mode};
    }

    // A region of a `RegionSelector` (#549): its own ID and requirement travel with the press.
    if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload); selector != nullptr) {
        if (option >= selector->regions.size()) {
            return std::optional<PressAction>{};
        }
        const RegionHit& region = selector->regions[option];
        if (region.requirement.empty() || region.textKey.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        return PressAction{.nodeId      = node.id,
                           .requirement = region.requirement,
                           .source      = selector->source,
                           .option      = static_cast<std::uint32_t>(option),
                           .region      = region.textKey};
    }

    if (const auto* choice = std::get_if<ChoiceSpec>(&payload); choice != nullptr) {
        // Refused for the reason a critical press is: a control that writes device state is traceable.
        if (choice->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        return PressAction{.nodeId      = node.id,
                           .requirement = choice->requirement,
                           .source      = choice->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option)};
    }

    if (const auto* range = std::get_if<RangeSpec>(&payload); range != nullptr) {
        if (range->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        if (range->kind != RangeKind::Stepper && !value.has_value()) {
            return std::optional<PressAction>{};
        }
        return PressAction{.nodeId      = node.id,
                           .requirement = range->requirement,
                           .source      = range->kind == RangeKind::RangeSlider && option == 1 ? range->highSource : range->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option),
                           .value       = value,
                           .repeat      = range->repeat};
    }

    if (const auto* selection = std::get_if<SelectionSpec>(&payload); selection != nullptr) {
        if (selection->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        const auto       part  = static_cast<std::uint32_t>(option);
        const bool       wheel = selection->kind == SelectionKind::WheelPicker;
        SelectionCommand command{SelectionCommand::Choose};
        if (part == selectionBackPart(*selection)) {
            command = wheel ? SelectionCommand::StepBack : SelectionCommand::PreviousPage;
        } else if (part == selectionForwardPart(*selection)) {
            command = wheel ? SelectionCommand::StepForward : SelectionCommand::NextPage;
        } else if (part == selectionFacePart(*selection)) {
            const SelectionSlot* held = selections.find(node.id);
            command                   = held != nullptr && held->open ? SelectionCommand::Cancel : SelectionCommand::Open;
        }
        return PressAction{.nodeId      = node.id,
                           .requirement = selection->requirement,
                           .source      = selection->source,
                           .event       = std::nullopt,
                           .option      = part,
                           .command     = command};
    }

    // A date control (#489): a picker's button steps one field, a calendar's buttons turn the month and
    // its days choose. The host passes a picker's `value`, or a calendar's `option`, to `dateTimeStepped()`.
    if (const auto* date = std::get_if<DateTimeSpec>(&payload); date != nullptr) {
        if (date->requirement.empty()) {
            return mdux::core::err(ScreenError::UntracedControl);
        }
        SelectionCommand command = option % 2 == 1 ? SelectionCommand::StepForward : SelectionCommand::StepBack;
        if (date->kind == DateTimeKind::Calendar) {
            command = option == calendarBack      ? SelectionCommand::PreviousPage
                      : option == calendarForward ? SelectionCommand::NextPage
                                                  : SelectionCommand::Choose;
        }
        return PressAction{.nodeId      = node.id,
                           .requirement = date->requirement,
                           .source      = date->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option),
                           .value       = value,
                           .command     = command};
    }

    // A pager button asks for a page and writes no device state, so it needs no requirement. Whether
    // the page exists is `tablePage()`'s answer, which refuses at either end (#492).
    if (const auto* table = std::get_if<TableSpec>(&payload); table != nullptr && tablePaged(*table) && option < 2) {
        return PressAction{.nodeId      = node.id,
                           .requirement = table->requirement,
                           .source      = table->source,
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(option),
                           .command     = option == 1 ? SelectionCommand::NextPage : SelectionCommand::PreviousPage};
    }

    return std::optional<PressAction>{};
}

/// The slots are the caller's storage and may have changed since `create()`: input is resolved only
/// from views `render()` would accept, so a press never chooses from a page that cannot be drawn.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> stillAccepted(const ScreenPackage& screen, const SelectionBinding& selections) noexcept {
    if (!selections.approvedBy(screen)) {
        return mdux::core::err(ScreenError::ScreenNotApproved);
    }
    const auto again = SelectionBinding::create(screen, selections.slots());
    if (!again.has_value()) {
        return mdux::core::err(again.error());
    }
    if (!again->sameTargetsAs(selections)) {
        return mdux::core::err(ScreenError::SlotRetargeted);
    }
    return {};
}

/// The same for the tables: a pager is operated only from rows `render()` would draw.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> stillAccepted(const ScreenPackage& screen, const TableBinding& tables) noexcept {
    if (!tables.approvedBy(screen)) {
        return mdux::core::err(ScreenError::ScreenNotApproved);
    }
    const auto again = TableBinding::create(screen, tables.slots());
    if (!again.has_value()) {
        return mdux::core::err(again.error());
    }
    if (!again->sameTargetsAs(tables)) {
        return mdux::core::err(ScreenError::SlotRetargeted);
    }
    return {};
}

/// The same for the pages: what is shown is resolved from indices `render()` would accept.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> stillAccepted(const ScreenPackage& screen, const PageBinding& pages) noexcept {
    if (!pages.approvedBy(screen)) {
        return mdux::core::err(ScreenError::ScreenNotApproved);
    }
    const auto again = PageBinding::create(screen, pages.slots());
    if (!again.has_value()) {
        return mdux::core::err(again.error());
    }
    if (!again->sameTargetsAs(pages)) {
        return mdux::core::err(ScreenError::SlotRetargeted);
    }
    return {};
}

/// The same for dates and times (#489): a part is pressed only on the control `render()` would draw it for.
[[nodiscard]] mdux::core::ResultVoid<ScreenError> stillAccepted(const ScreenPackage& screen, const DateTimeBinding& dates) noexcept {
    if (!dates.approvedBy(screen)) {
        return mdux::core::err(ScreenError::ScreenNotApproved);
    }
    const auto again = dates.revalidated(screen);
    if (!again.has_value()) {
        return mdux::core::err(again.error());
    }
    if (!again->sameTargetsAs(dates)) {
        return mdux::core::err(ScreenError::SlotRetargeted);
    }
    return {};
}

/// The press on the part of a selection control under a coordinate, or nothing.
[[nodiscard]] mdux::core::Result<std::optional<PressAction>, ScreenError>
selectionPress(const CompiledNode& node, const SelectionSpec& spec, std::int32_t x, std::int32_t y, const SelectionBinding& selections) noexcept {
    const SelectionSlot view = viewOf(selections, node.id);
    for (std::uint32_t part = 0; part <= selectionFacePart(spec); ++part) {
        if (const auto area = selectionPartArea(spec, node.bounds, view, part, node.mirrored); area.has_value() && covers(*area, x, y)) {
            return actionOf(node, part, std::nullopt, selections);
        }
    }
    return std::optional<PressAction>{};
}

/// The press a critical control takes at a point inside it: a `SlideToConfirm` only on its thumb (#540).
[[nodiscard]] mdux::core::Result<std::optional<PressAction>, ScreenError>
criticalPress(const CompiledNode& node, std::int32_t x, std::int32_t y, const SelectionBinding& selections) noexcept {
    const NodePayload payload = node.payload;
    if (const auto* confirm = std::get_if<ConfirmSpec>(&payload);
        confirm != nullptr && confirm->mode == ConfirmMode::SlideToConfirm && !covers(facing(node, confirmThumb(node.bounds, 0)), x, y)) {
        return std::optional<PressAction>{};
    }
    return actionOf(node, 0, std::nullopt, selections);
}

/// What a part of a `Menu` asks for on the page shown (#534): a row asks for its item's screen, which the
/// navigator follows only along a compiled edge; a paging button asks for the page `menuPage()` computes.
/// Nothing for a row with no item.
[[nodiscard]] std::optional<PressAction> menuAction(const CompiledNode& node, const MenuSpec& spec, std::size_t part, const PageBinding& pages) noexcept {
    if (part >= spec.rows) {
        return PressAction{.nodeId      = node.id,
                           .requirement = spec.requirement,
                           .source      = {},
                           .event       = std::nullopt,
                           .option      = static_cast<std::uint32_t>(part),
                           .command     = part == spec.rows ? SelectionCommand::PreviousPage : SelectionCommand::NextPage};
    }
    const PageSlot*   slot = pages.find(node.id);
    const std::size_t item = static_cast<std::size_t>(slot == nullptr ? 0U : slot->page) * spec.rows + part;
    if (item >= spec.itemKeys.size() || item >= spec.targets.size()) {
        return std::nullopt;
    }
    return PressAction{.nodeId      = node.id,
                       .requirement = spec.requirement,
                       .source      = {},
                       .event       = std::nullopt,
                       .option      = static_cast<std::uint32_t>(item),
                       .navigation  = {.action = NavigationAction::Show, .target = spec.targets[item]}};
}

}  // namespace

const CompiledNode* openDrawer(const ScreenPackage& screen, const PageBinding& pages) noexcept {
    for (const CompiledNode& node : screen.nodes) {
        const NodePayload payload = node.payload;
        if (std::holds_alternative<DrawerSpec>(payload) && pages.find(node.id) != nullptr) {
            return &node;
        }
    }
    return nullptr;
}

std::size_t focusStopCount(const CompiledNode& node) noexcept {
    const NodePayload payload = node.payload;  // copied for the reason `actionOf()` records
    const bool control = hasInteraction(payload) && !pointerOnly(payload);
    return control ? stopsOf(node) : 0U;
}

std::optional<NodeRect> focusStopArea(const CompiledNode& node, std::size_t part) noexcept {
    if (part >= focusStopCount(node)) {
        return std::nullopt;
    }
    const NodePayload payload = node.payload;
    if (const auto* selection = std::get_if<SelectionSpec>(&payload); selection != nullptr) {
        return selectionPartArea(*selection, node.bounds, SelectionSlot{.nodeId = node.id}, static_cast<std::uint32_t>(part), node.mirrored);
    }
    return controlPressArea(node, part);
}

bool focusStopReachable(const ScreenPackage& screen, std::size_t index, std::size_t part) noexcept {
    if (index >= screen.nodes.size()) {
        return false;
    }
    const auto area = focusStopArea(screen.nodes[index], part);
    // Compiled pages are measured one at a time: only what can be on screen with this node can cover it.
    return area.has_value() && pointerReachable(screen, index, *area, [&](const CompiledNode& other) noexcept {
        return shownTogether(other, screen.nodes[index]);
    });
}

mdux::core::Result<std::optional<PressAction>, ScreenError> resolvePress(const ScreenPackage&    screen,
                                                                         std::int32_t            x,
                                                                         std::int32_t            y,
                                                                         const LockBinding&      locks,
                                                                         const SelectionBinding& selections,
                                                                         const TableBinding&     tables,
                                                                         const KeyboardView&     keyboards,
                                                                         const DateTimeBinding&  dates,
                                                                         const MotionView&       motion,
                                                                         const PageBinding&      pages,
                                                                         const ImageBinding&     image) noexcept {
    // A locked screen takes no press, a `CriticalButton` included (#548, ADR-083).
    if (suppressedByLock(screen, locks)) {
        return std::optional<PressAction>{};
    }
    // Nothing is activatable while a transition runs: what is on screen is neither the arrangement left nor the one
    // arrived at (#531).
    if (motionRunning(screen, motion)) {
        return std::optional<PressAction>{};
    }
    if (const auto accepted = stillAccepted(screen, dates); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    if (const auto accepted = stillAccepted(screen, selections); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    if (const auto accepted = stillAccepted(screen, tables); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    if (const auto accepted = stillAccepted(screen, pages); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    const auto visible = [&](const CompiledNode& other) noexcept { return nodeShown(screen, other, pages); };
    // An open list lies over every node. A press outside it asks to cancel and reaches nothing
    // beneath, except a critical control, which an open list never covers and never swallows.
    if (const SelectionSlot* open = shownList(screen, selections, pages); open != nullptr) {
        const CompiledNode* node = screen.find(open->nodeId);
        if (node == nullptr) {
            return mdux::core::err(ScreenError::UnknownSelectionNode);
        }
        const NodePayload payload   = node->payload;
        const auto*       selection = std::get_if<SelectionSpec>(&payload);
        if (selection == nullptr) {
            return mdux::core::err(ScreenError::UnknownSelectionNode);
        }
        if (covers(selection->popup, x, y)) {
            return selectionPress(*node, *selection, x, y, selections);
        }
        const std::size_t under = topmostAt(screen, x, y, visible);
        if (under < screen.nodes.size()) {
            if (isCriticalControl(screen.nodes[under].payload)) {
                return criticalPress(screen.nodes[under], x, y, selections);
            }
        }
        if (x < 0 || y < 0 || x >= screen.surfaceWidth || y >= screen.surfaceHeight) {
            return std::optional<PressAction>{};
        }
        return actionOf(*node, selectionFacePart(*selection), std::nullopt, selections);
    }
    // An open drawer is one popup layer (ADR-072): a press outside it asks to close it and reaches nothing
    // beneath, except a critical control, which a drawer never covers and never swallows.
    if (const CompiledNode* drawer = openDrawer(screen, pages); drawer != nullptr && !covers(drawer->bounds, x, y)) {
        const std::size_t under = topmostAt(screen, x, y, visible);
        if (under < screen.nodes.size()) {
            if (isCriticalControl(screen.nodes[under].payload)) {
                return criticalPress(screen.nodes[under], x, y, selections);
            }
        }
        if (x < 0 || y < 0 || x >= screen.surfaceWidth || y >= screen.surfaceHeight) {
            return std::optional<PressAction>{};
        }
        return std::optional<PressAction>{drawerClose(*drawer)};
    }
    // From the end, so the node drawn over its neighbours is the one a press resolves to. See
    // Screen.cppm for why that is the only answer an operator's eyes agree with.
    for (std::size_t index = screen.nodes.size(); index > 0; --index) {
        const CompiledNode& node = screen.nodes[index - 1];
        if (!visible(node) || !covers(node.bounds, x, y)) {
            continue;
        }

        // A node that is not a control yields nothing, and is *not* transparent to a press: a panel,
        // a viewport or a label drawn over a button covers it, and resolving through to the button
        // underneath would fire a control the operator cannot see.
        const NodePayload payload = node.payload;
        if (const auto* keyboard = std::get_if<KeyboardSpec>(&payload); keyboard != nullptr) {
            // With no locale in view no key was drawn, so none is pressed.
            if (keyboards.locale.empty()) {
                return std::optional<PressAction>{};
            }
            const KeyboardLocale* const keys = keyboard->find(keyboards.locale);
            if (keys == nullptr) {
                return mdux::core::err(ScreenError::KeyboardLocaleMismatch);
            }
            for (std::size_t key = 0; key < keys->keys.size(); ++key) {
                if (covers(keyboardCell(*keys, node.bounds, key), x, y)) {
                    return actionOf(node, key, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* date = std::get_if<DateTimeSpec>(&payload); date != nullptr) {
            // With no slot nothing was drawn, so nothing is pressed.
            const DateTimeSlot* slot  = dates.find(node.id);
            const DateLocale*   shown = slot == nullptr ? nullptr : date->find(dates.locale());
            if (shown == nullptr) {
                return std::optional<PressAction>{};
            }
            if (date->kind == DateTimeKind::Calendar) {
                for (const std::size_t part : {calendarBack, calendarForward}) {
                    if (covers(calendarPart(node.bounds, part), x, y)) {
                        return actionOf(node, part, std::nullopt, selections);
                    }
                }
                for (std::size_t cell = 0; cell < calendarCells; ++cell) {
                    const std::uint8_t day = calendarDay(slot->shown, shown->firstWeekday, cell);
                    const CivilDate    chosen{.year = slot->shown.year, .month = slot->shown.month, .day = day};
                    if (day != 0 && dateInRange(*date, chosen) && covers(calendarPart(node.bounds, calendarFirstDayPart + cell), x, y)) {
                        return actionOf(node, calendarFirstDayPart + cell, encodeDate(chosen), selections);
                    }
                }
                return std::optional<PressAction>{};
            }
            for (std::size_t column = 0; column < pickerColumns(date->kind); ++column) {
                for (const bool increase : {false, true}) {
                    if (covers(pickerButton(date->kind, node.bounds, column, increase), x, y)) {
                        // The target pressed, and which field the locale drew there.
                        const std::size_t step = pickerPart(pickerFieldAt(date->kind, *shown, column), increase);
                        return actionOf(node, 2 * column + (increase ? 1U : 0U), static_cast<std::int64_t>(step), selections);
                    }
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* paged = std::get_if<PagedSpec>(&payload); paged != nullptr) {
            // Only a tab or a button is pressed. An unbound pager or wizard has nowhere to go from, and a wizard's
            // button resolves only where `wizardStep()` admits the move (#535).
            const bool      pager = paged->kind == PagedKind::Pager;
            const PageSlot* slot  = pages.find(node.id);
            for (std::size_t part = 0; part < controlParts(payload) && (!pager || slot != nullptr); ++part) {
                if (paged->kind == PagedKind::Wizard && (slot == nullptr || !wizardStep(*paged, *slot, part == 1).has_value())) {
                    continue;
                }
                if (covers(facing(node, controlPressArea(payload, node.bounds, part)), x, y)) {
                    return actionOf(node, part, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* menu = std::get_if<MenuSpec>(&payload); menu != nullptr) {
            // Only a row with an item, or a paging button, is pressed.
            for (std::size_t part = 0; part < controlParts(payload); ++part) {
                if (covers(facing(node, controlPressArea(payload, node.bounds, part)), x, y)) {
                    return menuAction(node, *menu, part, pages);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* limit = std::get_if<LimitSpec>(&payload); limit != nullptr) {
            // A track or an answer. Whether the answers are shown is the editor's to know. Anywhere else is not a press.
            for (std::size_t part = 0; part < limitParts; ++part) {
                if (!covers(controlPressArea(payload, node.bounds, part), x, y)) {
                    continue;
                }
                if (part >= 2) {
                    return actionOf(node, part, std::nullopt, selections);
                }
                const LimitSide side = part == 1 ? LimitSide::High : LimitSide::Low;
                return actionOf(node, part, rangeValueAt(limitRange(*limit), limitBand(node.bounds, side), 0, x, y), selections);
            }
            return std::optional<PressAction>{};
        }
        if (std::holds_alternative<QuantitySpec>(payload)) {
            // The value, which only takes the focus, and the two answers of a read-back. Whether the answers are
            // shown is the gate's to know: it ignores them outside a read-back. Anywhere else is not a press.
            for (const std::size_t part : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
                if (covers(facing(node, controlPart(payload, node.bounds, part)), x, y)) {
                    return actionOf(node, part, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* dialog = std::get_if<DialogSpec>(&payload); dialog != nullptr) {
            // Only an answer is pressed. Anywhere else on the dialog reaches nothing, a child's own node having
            // been met first.
            for (std::size_t answer = 0; answer < dialogAnswers(dialog->buttons); ++answer) {
                if (covers(facing(node, dialogButton(*dialog, node.bounds, answer)), x, y)) {
                    return actionOf(node, answer, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* group = std::get_if<ButtonGroupSpec>(&payload); group != nullptr) {
            // The cells partition the node, so one of them holds a point the node holds.
            for (std::size_t key = 0; key < group->keys.size() && key < maxButtonGroupKeys; ++key) {
                if (covers(buttonGroupCell(*group, node.bounds, key), x, y)) {
                    return actionOf(node, key, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload); selector != nullptr) {
            // With no picture in view nothing was drawn, so nothing is pressed (#549). The regions do not overlap,
            // so at most one holds the point; between them, and on the caption, there is no region.
            if (regionImageShown(screen, node, *selector, image)) {
                for (std::size_t region = 0; region < selector->regions.size() && region < maxRegions; ++region) {
                    if (covers(regionArea(*selector, node.bounds, region), x, y)) {
                        return actionOf(node, region, std::nullopt, selections);
                    }
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* choice = std::get_if<ChoiceSpec>(&payload); choice != nullptr) {
            // The cells partition the node, so one of them holds a point the node holds.
            for (std::size_t option = 0; option < optionCount(*choice) && option < maxChoiceOptions; ++option) {
                if (covers(facing(node, choiceCell(*choice, node.bounds, option)), x, y)) {
                    return actionOf(node, option, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* range = std::get_if<RangeSpec>(&payload); range != nullptr) {
            // Only a button or a track operates it: a touch on the number changes nothing.
            for (std::size_t part = 0; part < rangeParts(range->kind); ++part) {
                if (covers(controlPressArea(payload, node.bounds, part), x, y)) {
                    if (range->kind == RangeKind::Stepper) {
                        return actionOf(node, part, std::nullopt, selections);
                    }
                    return actionOf(node, part, rangeValueAt(*range, node.bounds, part, x, y), selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (const auto* selection = std::get_if<SelectionSpec>(&payload); selection != nullptr) {
            return selectionPress(node, *selection, x, y, selections);
        }
        if (const auto* table = std::get_if<TableSpec>(&payload); table != nullptr) {
            // Only a pager button is pressed: a touch on a row asks nothing, and so does one where an
            // unbound table would have its pager, which nobody can see.
            for (std::size_t part = 0; tablePaged(*table) && tables.find(node.id) != nullptr && part < 2; ++part) {
                if (covers(facing(node, tableButton(node.bounds, part == 1)), x, y)) {
                    return actionOf(node, part, std::nullopt, selections);
                }
            }
            return std::optional<PressAction>{};
        }
        if (isCriticalControl(payload)) {
            return criticalPress(node, x, y, selections);
        }
        return actionOf(node, 0, std::nullopt, selections);
    }

    return std::optional<PressAction>{};
}

namespace {

/// One stop as traversal sees it.
struct Stop {
    const ScreenPackage* package{nullptr};
    std::size_t          index{0};
    std::size_t          part{0};
    std::uint8_t         group{0};
    bool                 beneath{false};
};

/// Visits the stops in order: the authored order or the compiled one, then the critical controls beneath an
/// open layer. `visit` returns true to end the walk.
template <typename Visit>
void forEachStop(const ScreenPackage& screen, const std::optional<ScreenPackage>& beneath, Visit visit) noexcept {
    const auto parts = [&visit](const ScreenPackage& package, std::size_t index, std::uint8_t group, bool under) {
        for (std::size_t part = 0; part < stopsOf(package.nodes[index]); ++part) {
            if (visit(Stop{.package = &package, .index = index, .part = part, .group = group, .beneath = under})) {
                return true;
            }
        }
        return false;
    };
    if (screen.focusOrder.empty()) {
        for (std::size_t index = 0; index < screen.nodes.size(); ++index) {
            if (parts(screen, index, 0, false)) {
                return;
            }
        }
    } else {
        for (const FocusStop& stop : screen.focusOrder) {
            for (std::size_t index = 0; index < screen.nodes.size(); ++index) {
                if (screen.nodes[index].id == stop.nodeId && parts(screen, index, stop.group, false)) {
                    return;
                }
            }
        }
    }
    if (beneath.has_value()) {
        for (std::size_t index = 0; index < beneath->nodes.size(); ++index) {
            const NodePayload payload = beneath->nodes[index].payload;
            if (isCriticalControl(payload) && parts(*beneath, index, 0, true)) {
                return;
            }
        }
    }
}

}  // namespace

void KeyboardOperator::take(std::string_view nodeId, std::size_t part, bool beneath) noexcept {
    if (nodeId != focused_ || part != option_ || beneath != onBeneath_) {
        disengage();
    }
    focused_   = nodeId;
    option_    = static_cast<std::uint32_t>(part);
    onBeneath_ = beneath;
}

void KeyboardOperator::traverse(const ScreenPackage& screen, Ineligible ineligible, const SelectionBinding& selections, const TableBinding& tables, const PageBinding& pages, bool forward) noexcept {
    std::size_t count = 0;
    std::size_t from  = 0;
    bool        found = false;
    Stop        here{};
    forEachStop(screen, beneath_, [&](const Stop& stop) {
        if (!found && !focused_.empty() && stop.beneath == onBeneath_ && stop.package->nodes[stop.index].id == focused_ && stop.part == option_) {
            from  = count;
            here  = stop;
            found = true;
        }
        ++count;
        return false;
    });

    armed_ = {};
    // Groups bound Tab, except while a list is open (its stops are already the only ones) and for what is
    // beneath a layer, which belongs to every group.
    const bool bounded = found && !here.beneath && shownList(screen, selections, pages) == nullptr;
    for (std::size_t step = 1; step <= count; ++step) {
        std::size_t wanted = 0;
        if (!found) {
            wanted = forward ? step - 1 : count - step;
        } else {
            wanted = forward ? (from + step) % count : (from + count - step) % count;
        }
        Stop        candidate{};
        std::size_t position = 0;
        forEachStop(screen, beneath_, [&](const Stop& stop) {
            candidate = stop;
            return position++ == wanted;
        });
        if (bounded && !candidate.beneath && candidate.group != here.group) {
            continue;
        }
        const ScreenPackage& package = *candidate.package;
        if (isFocusable(package, candidate.index, candidate.part, ineligible, candidate.beneath ? SelectionBinding{} : selections, tables, pages, image_)) {
            take(package.nodes[candidate.index].id, candidate.part, candidate.beneath);
            return;
        }
    }
    blur();
}

void KeyboardOperator::crossGroup(const ScreenPackage& screen, Ineligible ineligible, const SelectionBinding& selections, const TableBinding& tables, const PageBinding& pages, bool forward) noexcept {
    armed_ = {};
    std::optional<std::uint8_t> current;
    std::uint8_t                last = 0;
    forEachStop(screen, beneath_, [&](const Stop& stop) {
        if (!stop.beneath) {
            last = std::max(last, stop.group);
            if (!onBeneath_ && stop.package->nodes[stop.index].id == focused_) {
                current = stop.group;
            }
        }
        return false;
    });
    const std::size_t groups = static_cast<std::size_t>(last) + 1;
    for (std::size_t step = 1; step <= groups; ++step) {
        const std::size_t from   = current.has_value() ? *current : (forward ? groups - 1 : 0);
        const std::size_t wanted = forward ? (from + step) % groups : (from + groups - step % groups) % groups;
        bool              taken  = false;
        forEachStop(screen, beneath_, [&](const Stop& stop) {
            if (!stop.beneath && stop.group == wanted && isFocusable(*stop.package, stop.index, stop.part, ineligible, selections, tables, pages, image_)) {
                take(stop.package->nodes[stop.index].id, stop.part, false);
                taken = true;
            }
            return taken;
        });
        if (taken) {
            return;
        }
    }
}

void KeyboardOperator::focusNext(const ScreenPackage&    screen,
                                 const LockBinding&      locks,
                                 Ineligible              ineligible,
                                 const SelectionBinding& selections,
                                 const TableBinding&     tables,
                                 const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    traverse(screen, ineligible, selections, tables, pages, true);
}

void KeyboardOperator::focusPrevious(const ScreenPackage&    screen,
                                     const LockBinding&      locks,
                                     Ineligible              ineligible,
                                     const SelectionBinding& selections,
                                     const TableBinding&     tables,
                                     const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    traverse(screen, ineligible, selections, tables, pages, false);
}

void KeyboardOperator::focusNextGroup(const ScreenPackage&    screen,
                                      const LockBinding&      locks,
                                      Ineligible              ineligible,
                                      const SelectionBinding& selections,
                                      const TableBinding&     tables,
                                      const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    crossGroup(screen, ineligible, selections, tables, pages, true);
}

void KeyboardOperator::focusPreviousGroup(const ScreenPackage&    screen,
                                          const LockBinding&      locks,
                                          Ineligible              ineligible,
                                          const SelectionBinding& selections,
                                          const TableBinding&     tables,
                                          const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    crossGroup(screen, ineligible, selections, tables, pages, false);
}

void KeyboardOperator::enter(const ScreenPackage&    screen,
                             const LockBinding&      locks,
                             Ineligible              ineligible,
                             const SelectionBinding& selections,
                             const TableBinding&     tables,
                             const PageBinding&      pages) noexcept {
    blur();
    if (!locked(screen, locks) && !screen.initialFocus.empty()) {
        focus(screen, screen.initialFocus, locks, ineligible, selections, tables, pages);
    }
}

void KeyboardOperator::openLayer(const ScreenPackage&    layer,
                                 const ScreenPackage&    beneath,
                                 const LockBinding&      locks,
                                 Ineligible              ineligible,
                                 const SelectionBinding& selections,
                                 const TableBinding&     tables,
                                 const PageBinding&      pages) noexcept {
    marked_       = onBeneath_ ? std::string_view{} : focused_;
    markedOption_ = option_;
    beneath_      = beneath;
    enter(layer, locks, ineligible, selections, tables, pages);
}

void KeyboardOperator::closeLayer(const ScreenPackage&    screen,
                                  const LockBinding&      locks,
                                  Ineligible              ineligible,
                                  const SelectionBinding& selections,
                                  const TableBinding&     tables,
                                  const PageBinding&      pages) noexcept {
    beneath_.reset();
    blur();
    if (locked(screen, locks)) {
        marked_ = {};
        return;
    }
    if (const std::size_t index = focusableIndex(screen, marked_, markedOption_, ineligible, selections, tables, pages, image_); index < screen.nodes.size()) {
        take(screen.nodes[index].id, markedOption_, false);
    }
    marked_ = {};
}

void KeyboardOperator::step(bool increase) noexcept {
    if (spec_ == nullptr) {
        return;
    }
    // An end, or the other limit, is where the value stays: refused, never wrapped past or clamped to.
    const auto next = steppedValue(*spec_, staged_, increase);
    if (next.has_value() && *next >= low_ && *next <= high_) {
        staged_ = *next;
    }
}

void KeyboardOperator::move(const ScreenPackage&         screen,
                            const mdux::medui::KeyEvent& event,
                            const LockBinding&           locks,
                            Ineligible                   ineligible,
                            const SelectionBinding&      selections,
                            const TableBinding&          tables,
                            const MotionView&            motion,
                            const PageBinding&           pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    std::size_t towards = 0;
    switch (event.key) {
        case KeyCode::DirectionUp:    towards = towardsUp; break;
        case KeyCode::DirectionDown:  towards = towardsDown; break;
        case KeyCode::CaretLeft:
        case KeyCode::DirectionLeft:  towards = towardsLeft; break;
        case KeyCode::CaretRight:
        case KeyCode::DirectionRight: towards = towardsRight; break;
        default:                      return;
    }
    if (event.kind != KeyKind::Down || event.modified || motionRunning(screen, motion)) {
        return;
    }
    armed_              = {};
    const bool forward  = towards == towardsDown || towards == towardsRight;
    const bool increase = towards == towardsUp || towards == towardsRight;
    revalidate(screen, locks, ineligible, selections, tables, pages);  // an engaged slider no longer operable drops its stage
    if (!engaged_.empty()) {
        if (!event.repeat) {
            step(increase);
        }
        return;
    }
    if (focused_.empty()) {
        traverse(screen, ineligible, selections, tables, pages, true);
        return;
    }
    const std::span<const FocusNeighbours> table = owner(screen).neighbours;
    // A screen with a `Tabs` or `Pager` has one set of entries per page shown (#532).
    std::uint8_t view = 0;
    for (const CompiledNode& node : owner(screen).nodes) {
        const NodePayload payload = node.payload;
        if (std::holds_alternative<PagedSpec>(payload) || std::holds_alternative<DrawerSpec>(payload)) {
            const PageSlot* slot = pages.find(node.id);
            view                 = static_cast<std::uint8_t>(slot == nullptr ? 0U : slot->page + 1U);
        }
    }
    std::size_t at = 0;
    while (at < table.size() && (table[at].view != view || table[at].nodeId != focused_ || table[at].part != option_)) {
        ++at;
    }
    if (!onBeneath_) {
        // An open list's parts are shown only while it is open, so the table does not hold them. Its face is
        // above them: down steps face, rows, then the paging buttons, and past either end the table is followed.
        // Up and down only: left and right follow the table, open list or not.
        const bool vertical = towards == towardsUp || towards == towardsDown;
        if (const SelectionSlot* open = shownList(screen, selections, pages); vertical && open != nullptr && open->nodeId == focused_) {
            const CompiledNode* node  = screen.find(focused_);
            const std::size_t   stops = node == nullptr ? 0 : stopsOf(*node);
            for (std::size_t position = stops == 0 ? 0 : (option_ + 1U) % stops; stops != 0;) {
                if (forward ? position + 1 >= stops : position == 0) {
                    break;
                }
                position = forward ? position + 1 : position - 1;
                const std::size_t part = (position + stops - 1) % stops;
                if (focusableIndex(screen, focused_, part, ineligible, selections, tables, pages, image_) < screen.nodes.size()) {
                    take(node->id, part, false);
                    return;
                }
            }
        }
        if (at == table.size()) {
            at = 0;
            while (at < table.size() && (table[at].view != view || table[at].nodeId != focused_)) {
                ++at;
            }
        }
        for (std::size_t hop = 0; at < table.size() && hop < table.size(); ++hop) {
            const std::uint16_t next = table[at].towards[towards];
            if (next == noFocusNeighbour || next >= table.size()) {
                break;
            }
            at = next;
            if (const std::size_t index = focusableIndex(screen, table[at].nodeId, table[at].part, ineligible, selections, tables, pages, image_); index < screen.nodes.size()) {
                take(screen.nodes[index].id, table[at].part, false);
                return;
            }
        }
    }
    // Beneath a layer is no neighbour of it: down reaches the critical controls there, and any direction
    // returns to the layer.
    if (beneath_.has_value() && (onBeneath_ || towards == towardsDown)) {
        const bool leaving = !onBeneath_;
        bool       taken   = false;
        forEachStop(screen, beneath_, [&](const Stop& stop) {
            if (stop.beneath == leaving && isFocusable(*stop.package, stop.index, stop.part, ineligible, leaving ? SelectionBinding{} : selections, tables, pages, image_)) {
                take(stop.package->nodes[stop.index].id, stop.part, stop.beneath);
                taken = true;
            }
            return taken;
        });
    }
}

void KeyboardOperator::rotate(const ScreenPackage&            screen,
                              const mdux::medui::RotaryEvent& event,
                              const LockBinding&              locks,
                              Ineligible                      ineligible,
                              const SelectionBinding&         selections,
                              const TableBinding&             tables,
                              const MotionView&               motion,
                              const PageBinding&              pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    if (event.kind == RotaryKind::Unspecified || motionRunning(screen, motion)) {
        return;
    }
    armed_ = {};
    const std::int64_t asked   = event.detents;
    const auto         applied = static_cast<std::int32_t>(std::min<std::int64_t>(asked < 0 ? -asked : asked, detents_));
    detents_ -= applied;
    const bool forward = event.detents > 0;
    revalidate(screen, locks, ineligible, selections, tables, pages);
    for (std::int32_t detent = 0; detent < applied; ++detent) {
        if (!engaged_.empty()) {
            if (event.kind == RotaryKind::Turn) {
                step(forward);
            }
        } else if (event.kind == RotaryKind::PushTurn) {
            crossGroup(screen, ineligible, selections, tables, pages, forward);
        } else {
            traverse(screen, ineligible, selections, tables, pages, forward);
        }
    }
}

void KeyboardOperator::focus(const ScreenPackage&    screen,
                             std::string_view        nodeId,
                             const LockBinding&      locks,
                             Ineligible              ineligible,
                             const SelectionBinding& selections,
                             const TableBinding&     tables,
                             const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    if (!nodeId.empty() && nodeId == focused_ && !onBeneath_ && focusableIndex(screen, focused_, option_, ineligible, selections, tables, pages, image_) < screen.nodes.size()) {
        return;  // already there: the option and the arm stand
    }
    std::string_view target{};
    std::size_t      option = 0;
    if (const CompiledNode* node = screen.find(nodeId); node != nullptr) {
        // The first option a pointer can reach.
        for (std::size_t candidate = 0; candidate < stopsOf(*node) && target.empty(); ++candidate) {
            if (focusableIndex(screen, nodeId, candidate, ineligible, selections, tables, pages, image_) < screen.nodes.size()) {
                target = node->id;
                option = candidate;
            }
        }
    }
    if (target != focused_) {
        armed_ = {};
    }
    take(target, option, false);
}

void KeyboardOperator::pointerPressed(const ScreenPackage&    screen,
                                      std::int32_t            x,
                                      std::int32_t            y,
                                      const LockBinding&      locks,
                                      Ineligible              ineligible,
                                      const SelectionBinding& selections,
                                      const KeyboardView&     keyboards,
                                      const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    std::string_view  target{};
    // Nothing under an open list takes focus from a press: the list is what the operator sees.
    const auto        visible = [&](const CompiledNode& node) noexcept { return nodeShown(screen, node, pages); };
    const std::size_t index   = shownList(screen, selections, pages) != nullptr ? screen.nodes.size() : topmostAt(screen, x, y, visible);
    if (index < screen.nodes.size() && !beneathDrawer(screen, screen.nodes[index], pages)) {
        const NodePayload payload = screen.nodes[index].payload;
        if ((std::holds_alternative<TextInputSpec>(payload) || std::holds_alternative<QuantitySpec>(payload))
            && isEligible(screen.nodes[index].id, ineligible)) {
            target = screen.nodes[index].id;
        }
        // A press on a key edits the keyboard's own field, so the field takes or keeps the focus.
        if (const auto* keyboard = std::get_if<KeyboardSpec>(&payload);
            keyboard != nullptr && isEligible(screen.nodes[index].id, ineligible) && isEligible(keyboard->target, ineligible)) {
            // Only a key that is shown: with no words bound nothing is drawn, and nothing is pressed.
            const KeyboardLocale* const shown = keyboard->find(keyboards.locale);
            for (std::size_t key = 0; shown != nullptr && key < shown->keys.size(); ++key) {
                if (covers(keyboardCell(*shown, screen.nodes[index].bounds, key), x, y)) {
                    target = keyboard->target;
                }
            }
        }
    }
    if (target != focused_) {
        armed_ = {};
        take(target, 0, false);
    }
    disengage();
}

void KeyboardOperator::revalidate(const ScreenPackage&    screen,
                                  const LockBinding&      locks,
                                  Ineligible              ineligible,
                                  const SelectionBinding& selections,
                                  const TableBinding&     tables,
                                  const PageBinding&      pages) noexcept {
    if (locked(screen, locks)) {
        return;
    }
    const ScreenPackage& package = owner(screen);
    if (!focused_.empty()
        && focusableIndex(package, focused_, option_, ineligible, onBeneath_ ? SelectionBinding{} : selections, tables, pages, image_) == package.nodes.size()) {
        blur();
    }
}

std::optional<KeyboardCommit> KeyboardOperator::enterDown(const ScreenPackage&         screen,
                                                          const mdux::medui::KeyEvent& event,
                                                          const LockBinding&           locks,
                                                          Ineligible                   ineligible,
                                                          const SelectionBinding&      selections,
                                                          const TableBinding&          tables,
                                                          const MotionView&            motion,
                                                          const PageBinding&           pages) noexcept {
    if (locked(screen, locks)) {
        return std::nullopt;
    }
    if (event.key != KeyCode::Commit || event.kind != KeyKind::Down || event.repeat || event.modified) {
        return std::nullopt;
    }
    if (motionRunning(screen, motion)) {
        armed_ = {};
        return std::nullopt;
    }
    revalidate(screen, locks, ineligible, selections, tables, pages);
    const ScreenPackage& package = owner(screen);
    const std::size_t    index   = focusableIndex(package, focused_, option_, ineligible, onBeneath_ ? SelectionBinding{} : selections, tables, pages, image_);
    if (index == package.nodes.size()) {
        return std::nullopt;
    }
    const NodePayload payload = package.nodes[index].payload;
    if (const auto* field = std::get_if<TextInputSpec>(&payload); field != nullptr) {
        return KeyboardCommit{.nodeId = package.nodes[index].id, .source = field->source};
    }
    armed_ = package.nodes[index].id;
    return std::nullopt;
}

mdux::core::Result<std::optional<PressAction>, ScreenError> KeyboardOperator::enterUp(const ScreenPackage&         screen,
                                                                                      const mdux::medui::KeyEvent& event,
                                                                                      const LockBinding&           locks,
                                                                                      Ineligible                   ineligible,
                                                                                      const SelectionBinding&      selections,
                                                                                      const TableBinding&          tables,
                                                                                      const MotionView&            motion,
                                                                                      const RangeBinding&          ranges,
                                                                                      const PageBinding&           pages) noexcept {
    if (locked(screen, locks)) {
        return std::optional<PressAction>{};
    }
    if (event.key != KeyCode::Commit || event.kind != KeyKind::Up) {
        return std::optional<PressAction>{};
    }
    if (motionRunning(screen, motion)) {
        armed_ = {};
        return std::optional<PressAction>{};
    }
    if (const auto accepted = stillAccepted(screen, selections); !accepted.has_value()) {
        armed_ = {};
        return mdux::core::err(accepted.error());
    }
    if (const auto accepted = stillAccepted(screen, tables); !accepted.has_value()) {
        armed_ = {};
        return mdux::core::err(accepted.error());
    }
    revalidate(screen, locks, ineligible, selections, tables, pages);
    const std::string_view armed = std::exchange(armed_, {});
    const ScreenPackage&   package = owner(screen);
    const std::size_t      index   = focusableIndex(package, focused_, option_, ineligible, onBeneath_ ? SelectionBinding{} : selections, tables, pages, image_);
    if (event.modified || armed.empty() || armed != focused_ || index == package.nodes.size()) {
        return std::optional<PressAction>{};
    }
    const CompiledNode* const node  = &package.nodes[index];
    const auto* const         range = std::get_if<RangeSpec>(&node->payload);
    const NodePayload focusedPayload = node->payload;  // copied for the reason `actionOf()` records
    if (const auto* menu = std::get_if<MenuSpec>(&focusedPayload); menu != nullptr) {
        if (const auto accepted = stillAccepted(screen, pages); !accepted.has_value()) {
            return mdux::core::err(accepted.error());
        }
        return menuAction(*node, *menu, option_, onBeneath_ ? PageBinding{} : pages);
    }
    if (range == nullptr || range->kind == RangeKind::Stepper) {
        auto action = actionOf(*node, option_, std::nullopt, selections);
        // A choice or a cancel closes a Dropdown's list, so the row the focus is on is about to go: the face
        // takes it, as `escape()` does.
        const auto* const selection = std::get_if<SelectionSpec>(&node->payload);
        if (selection != nullptr && selection->kind == SelectionKind::Dropdown && action.has_value() && action->has_value()
            && ((*action)->command == SelectionCommand::Choose || (*action)->command == SelectionCommand::Cancel)) {
            option_ = selectionFacePart(*selection);
        }
        return action;
    }
    // A slider: engage it, or ask for what was staged.
    const RangeSlot* const slot = ranges.approvedBy(package) ? ranges.find(node->id) : nullptr;
    const bool             high = range->kind == RangeKind::RangeSlider && option_ == 1;
    if (slot == nullptr || (high && !slot->upper.has_value()) || !checkRangeValues(*range, slot->value, slot->upper).has_value()) {
        disengage();
        return std::optional<PressAction>{};
    }
    const std::int64_t held = high ? *slot->upper : slot->value;
    if (engaged_ == node->id) {
        // The host's value moved while the operator was adjusting it: what was staged answers a value that is
        // no longer there, so it is dropped rather than written over the new one.
        const bool current = slot->value == baseline_ && slot->upper == baselineUpper_;
        disengage();
        return current ? actionOf(*node, option_, staged_, selections) : mdux::core::Result<std::optional<PressAction>, ScreenError>{std::optional<PressAction>{}};
    }
    engaged_  = node->id;
    spec_     = range;
    staged_   = held;
    baseline_      = slot->value;
    baselineUpper_ = slot->upper;
    low_      = high ? slot->value : range->minimum;
    high_     = range->kind == RangeKind::RangeSlider && !high ? slot->upper.value_or(range->maximum) : range->maximum;
    return std::optional<PressAction>{};
}

mdux::core::Result<std::optional<PressAction>, ScreenError> KeyboardOperator::escape(const ScreenPackage&         screen,
                                                                                     const mdux::medui::KeyEvent& event,
                                                                                     const SelectionBinding&      selections,
                                                                                     const LockBinding&           locks,
                                                                                     const MotionView&            motion,
                                                                                     const PageBinding&           pages) noexcept {
    if (locked(screen, locks)) {
        return std::optional<PressAction>{};
    }
    const SelectionSlot* open = shownList(screen, selections, pages);
    if ((event.key != KeyCode::Cancel && event.key != KeyCode::Back) || event.kind != KeyKind::Down || event.repeat || event.modified || motionRunning(screen, motion)) {
        return std::optional<PressAction>{};
    }
    // With no list open, an open drawer is closed (#534); otherwise a dialog answers `Cancel` where its set has one (#533).
    if (open == nullptr) {
        if (const CompiledNode* drawer = openDrawer(screen, pages); drawer != nullptr) {
            armed_ = {};
            return std::optional<PressAction>{drawerClose(*drawer)};
        }
        for (const CompiledNode& node : screen.nodes) {
            const NodePayload payload = node.payload;
            if (const auto* dialog = std::get_if<DialogSpec>(&payload); dialog != nullptr) {
                const std::size_t cancel = dialogCancelAnswer(dialog->buttons);
                if (cancel < dialogAnswers(dialog->buttons)) {
                    armed_ = {};
                    return actionOf(node, cancel, std::nullopt, selections);
                }
            }
        }
        return std::optional<PressAction>{};
    }
    if (const auto accepted = stillAccepted(screen, selections); !accepted.has_value()) {
        return mdux::core::err(accepted.error());
    }
    const CompiledNode* node = screen.find(open->nodeId);
    if (node == nullptr) {
        return mdux::core::err(ScreenError::UnknownSelectionNode);
    }
    const NodePayload payload   = node->payload;
    const auto*       selection = std::get_if<SelectionSpec>(&payload);
    if (selection == nullptr) {
        return mdux::core::err(ScreenError::UnknownSelectionNode);
    }
    // Focus returns to the control, on its face, so the next key acts where the operator was.
    armed_   = {};
    focused_ = node->id;
    option_  = selectionFacePart(*selection);
    return actionOf(*node, option_, std::nullopt, selections);
}

char32_t keyLegend(const KeyboardKey& key, bool shifted) noexcept {
    switch (key.command) {
        case KeyCommand::Shift:
            return U'\u2191';
        case KeyCommand::DeleteBack:
            return U'\u2190';
        case KeyCommand::Commit:
            return U'\u21B5';
        case KeyCommand::NewLine:
            return U'\u00B6';
        case KeyCommand::Scalar:
            break;
    }
    const char32_t scalar = shifted && key.shifted != 0 ? key.shifted : key.scalar;
    if (scalar == U' ') {
        return 0;
    }
    // A mark has no glyph of its own in a restricted charset (ADR-039): it is shown on a letter it composes with.
    if (isCombiningMark(scalar)) {
        for (const char32_t carrier : {U'a', U'o', U'u', U'e'}) {
            if (const auto composed = composeWithMark(carrier, scalar); composed.has_value()) {
                return *composed;
            }
        }
    }
    return scalar;
}

std::optional<KeyStroke> keyStroke(const ScreenPackage& screen, std::string_view nodeId, const KeyboardView& view, std::uint32_t key) noexcept {
    const CompiledNode* node = screen.find(nodeId);
    if (node == nullptr) {
        return std::nullopt;
    }
    const NodePayload payload  = node->payload;
    const auto*       keyboard = std::get_if<KeyboardSpec>(&payload);
    if (keyboard == nullptr) {
        return std::nullopt;
    }
    const KeyboardLocale* const keys = keyboard->find(view.locale);
    if (keys == nullptr || key >= keys->keys.size()) {
        return std::nullopt;
    }
    const KeyboardKey& pressed = keys->keys[key];
    const bool         shifted = view.shifted == node->id && pressed.shifted != 0;
    return KeyStroke{.command = pressed.command, .scalar = shifted ? pressed.shifted : pressed.scalar, .target = keyboard->target};
}

}  // namespace mdux::medui
