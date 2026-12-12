// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-01
//
// MduX — mdux.verify
// Role: Implementation of the four rendered-truth checks and the two expectation views.
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone)
// Compliance: ADR-005 Error handling and exceptions policy
// Compliance: ADR-014 What rendered-truth verification checks, and what it cannot
// LLM: Arithmetic only; read Verify.cppm for what each check can and cannot see. The coverage compositing here must
//      match the shader blend, or ColorHash rejects correct frames (tests/verify/).
//
// See Verify.cppm for what each check claims, why an expectation carries two resolved colours, and
// which failures each check is structurally unable to see. This file adds only the arithmetic.

module;

module mdux.verify;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.draw;
import mdux.text.schema;

namespace mdux::verify {

using mdux::core::ColorRgba8;
using mdux::core::err;
using mdux::core::Px;
using mdux::core::Result;
using mdux::medui::NodeRect;

namespace {

/// A measured rectangle, with exclusive right and bottom edges.
///
/// The same shape `mdux.medui.screen`'s `InkBox` and `ScreenPixelTests`' both use, and for the same
/// reason: a union of rectangles is written far more simply against edges than against an origin and
/// an extent, and converting once at the end keeps the conversion in one place.
struct Box {
    bool inked{false};
    Px   left{0};
    Px   top{0};
    Px   right{0};
    Px   bottom{0};

    void add(Px x, Px y, Px width, Px height) noexcept {
        const Px boxRight  = x + width;
        const Px boxBottom = y + height;
        if (!inked) {
            inked  = true;
            left   = x;
            top    = y;
            right  = boxRight;
            bottom = boxBottom;
            return;
        }
        left   = x < left ? x : left;
        top    = y < top ? y : top;
        right  = boxRight > right ? boxRight : right;
        bottom = boxBottom > bottom ? boxBottom : bottom;
    }
};

/// Whether a composited texel is a pixel the frame must differ from its ground at: more than one
/// UNORM step on some colour channel - the slack ADR-014 grants a device blend - plus one more for
/// each composite that produced the ground, because that ground and the glyph blend over it may each
/// round a step the other way (review of #420).
[[nodiscard]] bool differsFromGround(ColorRgba8 ground, ColorRgba8 blended, std::size_t groundComposites) noexcept {
    const auto slack = static_cast<int>(1 + groundComposites);
    const auto far   = [slack](std::uint8_t a, std::uint8_t b) noexcept { return (a > b ? a - b : b - a) > slack; };
    return far(ground.r, blended.r) || far(ground.g, blended.g) || far(ground.b, blended.b);
}

[[nodiscard]] NodeRect asRect(const Box& box) noexcept {
    return NodeRect{.x = box.left, .y = box.top, .width = box.right - box.left, .height = box.bottom - box.top};
}

/// A one-pixel rectangle, so a finding about a single pixel can still name a place.
[[nodiscard]] NodeRect atPixel(Px x, Px y) noexcept {
    return NodeRect{.x = x, .y = y, .width = 1, .height = 1};
}

[[nodiscard]] bool holds(NodeRect rect, Px x, Px y) noexcept {
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}

/// Whether every channel of `pixel` is within `steps` UNORM steps of `expected`.
///
/// One step per quantisation the device performed. A single glyph is one blend and therefore one
/// step; a pixel two overlapping quads deep was quantised to eight bits twice, so it may differ in
/// the last bit twice. Bounded by the number of glyphs covering the pixel, never by a fixed slack.
[[nodiscard]] bool withinSteps(ColorRgba8 pixel, ColorRgba8 expected, std::size_t steps) noexcept {
    const auto close = [steps](std::uint8_t left, std::uint8_t right) noexcept {
        const auto difference = static_cast<std::int64_t>(left) - static_cast<std::int64_t>(right);
        const auto allowed    = static_cast<std::int64_t>(steps == 0 ? 1 : steps);
        return difference <= allowed && difference >= -allowed;
    };
    return close(pixel.r, expected.r) && close(pixel.g, expected.g) && close(pixel.b, expected.b) && close(pixel.a, expected.a);
}

/**
 * @brief Two coverages of one tint over one ground, as the draw path composites them.
 *
 * `1 - (1 - a1)(1 - a2)`, in integers. The draw path records one quad per glyph and blends them in
 * turn, so expanding `t*a2 + (t*a1 + g*(1-a1))*(1-a2)` leaves the tint weighted by exactly this
 * expression and the ground by its complement. Commutative, so the order glyphs are visited in does
 * not change the answer.
 */
[[nodiscard]] std::uint8_t composeCoverage(std::uint8_t first, std::uint8_t second) noexcept {
    const auto remaining = (255 - static_cast<int>(first)) * (255 - static_cast<int>(second));
    return static_cast<std::uint8_t>(255 - (remaining + 127) / 255);
}

/// Whether a pixel is the ground, allowing one step per composite that produced that ground.
///
/// `composites == 0` is an equality, and is what every ground a driver can name without blending
/// deserves - a clear colour, or an opaque panel `SRC_ALPHA` reproduces byte for byte. A ground the
/// device itself composited is a value its blend unit produced at whatever precision it has, so a
/// last-bit disagreement there is the same one this file already admits for a glyph, arising the
/// same way. See `TextExpectation::create()` for the measurement that made this necessary.
///
/// `withinSteps()` cannot serve: it reads zero steps as one, which is right for a glyph and would
/// silently give away the exactness this preserves.
[[nodiscard]] bool isGround(ColorRgba8 pixel, ColorRgba8 ground, std::size_t composites) noexcept {
    return composites == 0 ? pixel == ground : withinSteps(pixel, ground, composites);
}

/// The bounding box of every pixel of `region` that is not `ground`.
///
/// "Painted" is defined against the ground rather than against the tint deliberately: an
/// anti-aliased edge is a blend, so it is neither the ground nor the tint, and a scan that looked
/// only for the tint would measure a box one pixel small on every side.
///
/// `groundComposites` is `isGround()`'s, and zero keeps the exact comparison every caller had before
/// #261 - see that function for which ground needs the slack and why.
[[nodiscard]] Box paintedBox(const FramebufferView& frame, NodeRect region, ColorRgba8 ground, std::size_t groundComposites = 0) noexcept {
    Box box;
    for (Px y = region.y; y < region.y + region.height; ++y) {
        for (Px x = region.x; x < region.x + region.width; ++x) {
            const std::optional<ColorRgba8> pixel = frame.pixelAt(x, y);
            if (!pixel.has_value() || isGround(*pixel, ground, groundComposites)) {
                continue;
            }
            box.add(x, y, 1, 1);
        }
    }
    return box;
}

/// The outcome every check starts from, so the reporting fields are filled in one place.
///
/// `profile` names the observation this check performs (ADR-015 D2 / ADR-016), and it is set here
/// rather than by each check so that no check can report an outcome without one.
[[nodiscard]] CheckOutcome opened(std::string_view nodeId, RenderScope scope, std::string_view check, ObservationProfile profile, NodeRect expected) noexcept {
    return CheckOutcome{.finding = Finding::Held, .nodeId = nodeId, .scope = scope.name(), .check = check, .expected = expected, .profile = profile};
}

[[nodiscard]] CheckOutcome failed(CheckOutcome outcome, Finding finding) noexcept {
    outcome.finding = finding;
    return outcome;
}

}  // namespace

std::string_view describe(VerifyError error) noexcept {
    switch (error) {
        case VerifyError::EmptyFramebuffer:
            return "the framebuffer has zero width or height";
        case VerifyError::UnsupportedFormat:
            return "the framebuffer's pixel format is not one this module decodes";
        case VerifyError::RowStrideTooSmall:
            return "the row stride cannot hold one row of pixels of the declared format";
        case VerifyError::FramebufferTooSmall:
            return "the byte span is shorter than the declared extent requires";
        case VerifyError::DanglingGoldenId:
            return "the golden names a node the compiled screen does not contain";
        case VerifyError::GoldenBoundsDisagree:
            return "the golden's rectangle is not the rectangle the named node occupies";
        case VerifyError::GoldenTextKeyDisagrees:
            return "the golden's text key is not the one the named node carries";
        case VerifyError::GoldenColorTokenDisagrees:
            return "the golden's colour token is not the one the named node carries";
        case VerifyError::NoChecksDeclared:
            return "the golden entry declares no cvChecks, so it can discharge nothing";
        case VerifyError::ChecksNotCanonical:
            return "the golden entry's cvChecks are not sorted and deduplicated";
        case VerifyError::ColorHashWithoutTint:
            return "the golden entry asks for ColorHash and names no colour token";
        case VerifyError::UnresolvedColorToken:
            return "the governed colour table does not define this token";
        case VerifyError::NodeCarriesNoTextKey:
            return "a text obligation was raised over a node whose spec carries no textKey";
        case VerifyError::ScopeIsLocaleFree:
            return "a text obligation must name the approved locale it is discharged in";
        case VerifyError::MalformedRun:
            return "the run's byte length is not a whole number of records";
        case VerifyError::EmptyRun:
            return "the approved locale's run paints no ink for this node";
        case VerifyError::RunTooLong:
            return "the run holds more records than the runtime's per-node cap admits";
        case VerifyError::GlyphIndexOutOfRange:
            return "a record names a glyph index the font package does not contain";
        case VerifyError::TextBindingUnbound:
            return "the text binding carries no packages, so it authorises nothing";
        case VerifyError::BindingNotApproved:
            return "this screen's manifest does not approve the bound text package";
        case VerifyError::NodeNotInScreen:
            return "the node is not one this screen contains";
        case VerifyError::ScopeIsNotTheBoundLocale:
            return "the render scope names a locale other than the bound package's";
        case VerifyError::UnknownTextKey:
            return "the bound text package carries no run for this node's text key";
        case VerifyError::AtlasSizeMismatch:
            return "the coverage sheet is not the size the font package declares";
        case VerifyError::GlyphOutsideAtlas:
            return "a glyph's slot leaves the coverage sheet";
        case VerifyError::DigestRoiDegenerate:
            return "the raw-image-digest region has a non-positive width or height";
    }
    return "unknown verification error";
}

std::string_view describe(Finding finding) noexcept {
    switch (finding) {
        case Finding::Held:
            return "the check held";
        case Finding::RegionOutsideFrame:
            return "the rectangle to inspect is not inside the rendered frame";
        case Finding::NoTintToCompare:
            return "the expectation resolved no tint, so no colour claim can be made";
        case Finding::NothingPainted:
            return "the rectangle shows its ground everywhere: nothing was drawn there";
        case Finding::BoundsDiffer:
            return "the content in the rectangle does not occupy the rectangle it was pinned to";
        case Finding::TintAbsent:
            return "content is present and no pixel of it carries the resolved tint";
        case Finding::ForeignColour:
            return "a painted pixel is not the resolved tint blended over the ground";
        case Finding::InkLeftItsNode:
            return "the run's ink, placed as the runtime places it, is not inside its node";
        case Finding::InkExtentDiffers:
            return "the ink in the frame is not where the committed run says it would be";
        case Finding::GlyphMissing:
            return "a non-blank record of the approved run painted nothing";
        case Finding::CoverageDiffers:
            return "a glyph's pixels are not what its baked coverage would paint in this tint";
        case Finding::InkOutsideTheRun:
            return "the node shows ink where this locale's run paints none";
        case Finding::NoBaseline:
            return "there is no committed digest to compare this region against";
        case Finding::DigestMismatch:
            return "the region's SHA-256 is not the committed baseline digest";
        case Finding::MarkNotVisible:
            return "the state changed too little of the node's luminance to be seen";
        case Finding::MarkLeftItsNode:
            return "the state changed pixels outside its node";
        case Finding::StatesIndistinct:
            return "two states of the node differ in hue at most";
        case Finding::StateRefused:
            return "the screen runtime refused to draw the state";
    }
    return "unknown verification finding";
}

ColorRgba8 blend(ColorRgba8 ground, ColorRgba8 tint, std::uint8_t coverage) noexcept {
    // `a = (tint.a / 255) * (coverage / 255)`, kept as the numerator over 255*255 so the whole
    // computation stays in integers. Rounding to nearest, with the sign of the span carried through
    // because a tint darker than its ground moves the channel down.
    const auto alpha = static_cast<std::int64_t>(tint.a) * static_cast<std::int64_t>(coverage);
    const auto mix   = [alpha](std::uint8_t from, std::uint8_t to) noexcept {
        constexpr std::int64_t full   = 255 * 255;
        const std::int64_t     span   = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
        const std::int64_t     scaled = span * alpha;
        const std::int64_t     step   = scaled >= 0 ? (scaled + full / 2) / full : -((-scaled + full / 2) / full);
        return static_cast<std::uint8_t>(static_cast<std::int64_t>(from) + step);
    };
    // The alpha channel is the destination's: the target is opaque and the blend writes coverage
    // into the source's alpha, not into the frame's.
    return ColorRgba8{.r = mix(ground.r, tint.r), .g = mix(ground.g, tint.g), .b = mix(ground.b, tint.b), .a = ground.a};
}

double contrastRatio(ColorRgba8 foreground, ColorRgba8 ground) noexcept {
    return mdux::medui::inkContrast(blend(ground, foreground, 255), ground);
}

// The geometry and blend predicates the rendered checks share with MEDUI-PROFILE-RENDERED's
// corpus. See Verify.cppm for what each one decides and why it is exported rather than kept local.

bool rectContainedBy(NodeRect inner, NodeRect outer) noexcept {
    const auto innerRight  = static_cast<std::int64_t>(inner.x) + inner.width;
    const auto innerBottom = static_cast<std::int64_t>(inner.y) + inner.height;
    const auto outerRight  = static_cast<std::int64_t>(outer.x) + outer.width;
    const auto outerBottom = static_cast<std::int64_t>(outer.y) + outer.height;
    return inner.x >= outer.x && inner.y >= outer.y && innerRight <= outerRight && innerBottom <= outerBottom;
}

NodeRect inflate(NodeRect rect, std::int32_t margin) noexcept {
    // 64-bit throughout, then a saturating narrow: an extent close to INT32_MAX plus twice a large
    // margin must not wrap into a small rectangle that then "contains" ink it does not.
    constexpr auto lo   = static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min());
    constexpr auto hi   = static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max());
    const auto     clip = [](std::int64_t value) noexcept {
        return static_cast<std::int32_t>(value < lo ? lo : (value > hi ? hi : value));
    };
    const auto m = static_cast<std::int64_t>(margin);
    return NodeRect{.x      = clip(static_cast<std::int64_t>(rect.x) - m),
                    .y      = clip(static_cast<std::int64_t>(rect.y) - m),
                    .width  = clip(static_cast<std::int64_t>(rect.width) + 2 * m),
                    .height = clip(static_cast<std::int64_t>(rect.height) + 2 * m)};
}

bool couldBeBlend(ColorRgba8 pixel, ColorRgba8 ground, ColorRgba8 tint, std::int64_t allowance) noexcept {
    // The feasible coverage, as a closed interval of rationals, narrowed channel by channel from
    // the whole of [0, 1].
    std::int64_t lowNum  = 0;
    std::int64_t lowDen  = 1;
    std::int64_t highNum = 1;
    std::int64_t highDen = 1;

    const std::array<std::int64_t, 4> pixels{pixel.r, pixel.g, pixel.b, pixel.a};
    const std::array<std::int64_t, 4> grounds{ground.r, ground.g, ground.b, ground.a};
    const std::array<std::int64_t, 4> tints{tint.r, tint.g, tint.b, tint.a};

    for (std::size_t channel = 0; channel < pixels.size(); ++channel) {
        const std::int64_t span     = tints[channel] - grounds[channel];
        const std::int64_t distance = pixels[channel] - grounds[channel];
        if (span == 0) {
            // Every coverage produces the ground on this channel, so the channel says nothing about
            // the coverage - and everything about the pixel.
            if (distance > allowance || distance < -allowance) {
                return false;
            }
            continue;
        }

        // coverage * span is distance, to within one step: coverage lies between the two bounds
        // below, in whichever order the sign of `span` puts them.
        std::int64_t candidateLowNum  = distance - allowance;
        std::int64_t candidateHighNum = distance + allowance;
        std::int64_t denominator      = span;
        if (denominator < 0) {
            denominator                = -denominator;
            const std::int64_t swapped = -candidateLowNum;
            candidateLowNum            = -candidateHighNum;
            candidateHighNum           = swapped;
        }
        if (candidateLowNum * lowDen > lowNum * denominator) {
            lowNum = candidateLowNum;
            lowDen = denominator;
        }
        if (candidateHighNum * highDen < highNum * denominator) {
            highNum = candidateHighNum;
            highDen = denominator;
        }
        if (lowNum * highDen > highNum * lowDen) {
            return false;
        }
    }
    return true;
}


Result<FramebufferView, VerifyError>
FramebufferView::create(std::span<const std::byte> bytes, Px width, Px height, std::size_t rowStride, PixelFormat format) noexcept {
    if (width <= 0 || height <= 0) {
        return err(VerifyError::EmptyFramebuffer);
    }
    const std::size_t stride = bytesPerPixel(format);
    if (stride == 0) {
        // Only reachable from a cast outside the enumeration. Refused rather than divided by, for
        // the reason the enumeration exists at all: a misread buffer is a plausible wrong answer.
        return err(VerifyError::UnsupportedFormat);
    }

    // `width` is an `int32_t` and `stride` is four, so this product cannot overflow 64 bits.
    const auto rowBytes = static_cast<std::uint64_t>(width) * stride;
    if (static_cast<std::uint64_t>(rowStride) < rowBytes) {
        return err(VerifyError::RowStrideTooSmall);
    }

    // The last row need not be padded, so the requirement is every full row but the last, plus one
    // row of pixels. The multiplication is *checked* rather than merely widened: `rowStride` is a
    // `size_t` a caller chooses, and unsigned 64-bit arithmetic wraps as happily as any other. With
    // `height = 2` and `rowStride = SIZE_MAX` the sum wraps to three, which would admit a four-byte
    // span and then read at offset `SIZE_MAX` - so the bound is established by division and
    // subtraction, which cannot wrap, before anything is multiplied.
    const auto rows = static_cast<std::uint64_t>(height) - 1;
    const auto room = static_cast<std::uint64_t>(bytes.size());
    if (room < rowBytes) {
        return err(VerifyError::FramebufferTooSmall);
    }
    if (rows != 0 && static_cast<std::uint64_t>(rowStride) > (room - rowBytes) / rows) {
        return err(VerifyError::FramebufferTooSmall);
    }
    return FramebufferView{bytes, width, height, rowStride, format};
}

Result<FramebufferView, VerifyError> FramebufferView::createPacked(std::span<const ColorRgba8> pixels, Px width, Px height) noexcept {
    if (width <= 0 || height <= 0) {
        return err(VerifyError::EmptyFramebuffer);
    }
    const std::size_t rowStride = static_cast<std::size_t>(width) * bytesPerPixel(PixelFormat::Rgba8Unorm);
    return create(std::as_bytes(pixels), width, height, rowStride, PixelFormat::Rgba8Unorm);
}

std::optional<ColorRgba8> FramebufferView::pixelAt(Px x, Px y) const noexcept {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) {
        return std::nullopt;
    }
    const std::size_t pixelBytes = bytesPerPixel(format_);
    if (bytes_.size() < pixelBytes) {
        return std::nullopt;
    }
    // Subtraction rather than `offset + pixelBytes > size`, which wraps: the addition form's own
    // guard can overflow past the end of the caller's span, which is exactly how a `SIZE_MAX` stride
    // used to get through. `create()` has already bounded the product below, and this is the second
    // gate rather than the only one.
    const std::size_t offset = static_cast<std::size_t>(y) * rowStride_ + static_cast<std::size_t>(x) * pixelBytes;
    if (offset > bytes_.size() - pixelBytes) {
        return std::nullopt;
    }
    const auto channel = [this, offset](std::size_t index) noexcept {
        return std::to_integer<std::uint8_t>(bytes_[offset + index]);
    };
    return ColorRgba8{.r = channel(0), .g = channel(1), .b = channel(2), .a = channel(3)};
}

Result<GoldenExpectation, VerifyError> GoldenExpectation::create(const GoldenEntry&                entry,
                                                                 const mdux::medui::ScreenPackage& screen,
                                                                 RenderScope                       scope,
                                                                 ColorRgba8                        ground,
                                                                 std::size_t                       composites,
                                                                 const mdux::medui::ThemeBinding&  theme) noexcept {
    // The same refusal a text binding gets: a theme approved for another screen would resolve this
    // screen's tokens to colours nobody reviewed it against.
    if (!theme.approvedBy(screen)) {
        return err(VerifyError::BindingNotApproved);
    }
    const mdux::medui::CompiledNode* node = screen.find(entry.nodeId);
    if (node == nullptr) {
        // The verifier's first lookup, and the failure ADR-014's ownership table assigns to it. A
        // golden addressing a node that does not exist is a sidecar that drifted from its package.
        return err(VerifyError::DanglingGoldenId);
    }
    if (entry.bounds != node->bounds) {
        return err(VerifyError::GoldenBoundsDisagree);
    }
    if (entry.textKey != textKeyOf(*node)) {
        return err(VerifyError::GoldenTextKeyDisagrees);
    }
    if (entry.colorToken != colorTokenOf(*node)) {
        return err(VerifyError::GoldenColorTokenDisagrees);
    }
    if (entry.cvChecks.empty()) {
        return err(VerifyError::NoChecksDeclared);
    }
    for (std::size_t index = 1; index < entry.cvChecks.size(); ++index) {
        // Strictly ascending, which is sorted and deduplicated in one comparison. The sidecar is
        // byte-compared across four toolchains, so a set whose order depended on which rule selected
        // the node first could not survive that - an entry that is not in canonical form did not
        // come from the compiler that writes them.
        if (static_cast<std::uint8_t>(entry.cvChecks[index - 1]) >= static_cast<std::uint8_t>(entry.cvChecks[index])) {
            return err(VerifyError::ChecksNotCanonical);
        }
    }

    const bool wantsTint = std::ranges::find(entry.cvChecks, CvCheck::ColorHash) != entry.cvChecks.end();
    if (wantsTint && entry.colorToken.empty()) {
        // The two halves of one claim, as `collectGoldens()` treats them: a verifier asked to
        // compare a tint has to be told which tint, and an entry that asked without saying is one
        // this module could only skip.
        return err(VerifyError::ColorHashWithoutTint);
    }

    bool       hasTint = false;
    ColorRgba8 tint{};
    bool       hasInk = false;
    ColorRgba8 ink{};
    bool       hasBorder = false;
    ColorRgba8 border{};
    if (!entry.colorToken.empty()) {
        const auto resolved = theme.resolve(entry.colorToken);
        if (!resolved.has_value()) {
            return err(VerifyError::UnresolvedColorToken);
        }
        hasTint = true;
        tint    = mdux::medui::quantise(*resolved);
        // A button is a face with a word of a second colour over it (#432), so what `ColorHash` may
        // find in its rectangle is the face, the ground, and blends of the face and that ink - but
        // only where the word is drawn. A locale-free render paints the face alone, and a
        // button with no label key has no word in any scope, so a pixel of the ink there is a
        // painting nothing explains and must stay `ForeignColour`. Its border (#524) is a third colour,
        // admitted in every scope through `hasBorder()` rather than through the ink.
        // A choice or range control is the same composition (#449, #450), and its marks are in that ink
        // whether or not a locale is bound.
        // An `IconButton` and a `ButtonGroup` (#487) write their words and symbol only with a locale bound.
        const bool captioned = !scope.isLocaleFree()
                               && ((mdux::medui::buttonFace(node->payload).has_value() && !entry.textKey.empty())
                                   // A confirmed action's word, bar, track and thumb (#540).
                                   || std::holds_alternative<mdux::medui::ConfirmSpec>(node->payload)
                                   || std::holds_alternative<mdux::medui::IconButtonSpec>(node->payload)
                                   || std::holds_alternative<mdux::medui::ButtonGroupSpec>(node->payload)
                                   || std::holds_alternative<mdux::medui::DialogSpec>(node->payload));
        if (captioned || std::holds_alternative<mdux::medui::ChoiceSpec>(node->payload) || std::holds_alternative<mdux::medui::RangeSpec>(node->payload)
            || std::holds_alternative<mdux::medui::SelectionSpec>(node->payload) || std::holds_alternative<mdux::medui::LimitSpec>(node->payload)
            // A date control (#489) is the same composition, drawn only with a locale bound.
            || (!scope.isLocaleFree() && std::holds_alternative<mdux::medui::DateTimeSpec>(node->payload))) {
            const auto paired = theme.inkOnFace(tint);
            if (!paired.has_value()) {
                return err(VerifyError::UnresolvedColorToken);
            }
            hasInk = true;
            ink    = *paired;
        }
        // A button's face is bordered in every scope (#524), in the theme's own text colour.
        if (mdux::medui::buttonFace(node->payload).has_value() || std::holds_alternative<mdux::medui::ConfirmSpec>(node->payload)) {
            const auto resolvedBorder = theme.resolve(mdux::medui::faceBorderToken);
            if (!resolvedBorder.has_value()) {
                return err(VerifyError::UnresolvedColorToken);
            }
            hasBorder = true;
            border    = mdux::medui::quantise(*resolvedBorder);
        }
    }
    // One composite at minimum: a node that painted nothing still had its ground written once, and an
    // allowance of zero would make every rounding a `ForeignColour`.
    return GoldenExpectation{node, scope, entry.cvChecks, ground, hasTint, tint, hasInk, ink, hasBorder, border, composites == 0 ? 1 : composites};
}

Result<TextExpectation, VerifyError> TextExpectation::create(const mdux::medui::ScreenPackage& screen,
                                                             const mdux::medui::CompiledNode&  node,
                                                             const mdux::medui::TextBinding&   binding,
                                                             std::span<const std::byte>        atlas,
                                                             RenderScope                       scope,
                                                             ColorRgba8                        ground,
                                                             std::size_t                       groundComposites,
                                                             const mdux::medui::ThemeBinding&  theme) noexcept {
    if (!theme.approvedBy(screen)) {
        return err(VerifyError::BindingNotApproved);
    }
    // Everything below is provenance, and it is all this function adds over `createSynthetic()`.
    // `TextBinding::create()` has already proved that the font, the text package, its canonical
    // bytes and its sidecar describe each other; what it cannot know is which screen and which node
    // the caller means, so those are checked here.
    if (!binding.bound()) {
        return err(VerifyError::TextBindingUnbound);
    }
    if (!binding.approvedBy(screen)) {
        // A binding approved by screen A being used to verify screen B. The binding retains the
        // locale, package id and canonical digest it was proved against, so this is a comparison
        // against the manifest rather than a second hash.
        return err(VerifyError::BindingNotApproved);
    }
    // Or exactly one of the words of that node: `choiceWord()` derives the rectangle and key from the
    // screen, so nothing the caller states about them is taken on trust.
    const mdux::medui::CompiledNode* owner  = screen.find(node.id);
    bool                             isWord = false;
    // Compared alternative by alternative: the variant's own `==` instantiates `std::get`, and with it
    // a `throw`, in a governed object at -O0 (ADR-005).
    const auto matches = [&node](const std::optional<mdux::medui::CompiledNode>& word) noexcept {
        const auto* expected = word.has_value() ? std::get_if<mdux::medui::ButtonSpec>(&word->payload) : nullptr;
        const auto* given    = std::get_if<mdux::medui::ButtonSpec>(&node.payload);
        if (expected != nullptr && given != nullptr) {
            return word->bounds == node.bounds && word->mirrored == node.mirrored && *expected == *given;
        }
        // A dialog's title and a `MessageBox`'s text are labels on the ground, not captions (#533).
        const auto* label = word.has_value() ? std::get_if<mdux::medui::LabelSpec>(&word->payload) : nullptr;
        const auto* asked = std::get_if<mdux::medui::LabelSpec>(&node.payload);
        return label != nullptr && asked != nullptr && word->bounds == node.bounds && word->mirrored == node.mirrored && *label == *asked;
    };
    if (owner != nullptr && owner != &node) {
        for (std::size_t index = 0; !isWord && choiceWord(*owner, index).has_value(); ++index) {
            isWord = matches(choiceWord(*owner, index));
        }
        const auto* selection = std::get_if<mdux::medui::SelectionSpec>(&owner->payload);
        for (std::size_t row = 0; selection != nullptr && !isWord && row <= selection->visibleRows; ++row) {
            for (std::size_t option = 0; !isWord && option < selection->keys.size(); ++option) {
                isWord = matches(selectionWord(*owner, row, option));
            }
        }
        // A table cell's word: any key of either list, in any visible cell (#492).
        const auto* table = std::get_if<mdux::medui::TableSpec>(&owner->payload);
        for (std::size_t row = 0; table != nullptr && !isWord && row < table->rowsPerPage; ++row) {
            for (std::size_t column = 0; !isWord && column < mdux::medui::tableColumns(*table); ++column) {
                for (const std::string_view key : table->textKeys) {
                    isWord = isWord || matches(tableWord(*owner, row, column, key));
                }
                for (const std::string_view key : table->stateKeys) {
                    isWord = isWord || matches(tableWord(*owner, row, column, key));
                }
            }
        }
    }
    if (owner != &node && !isWord) {
        // Not "a node with this id exists" but "this is that node". A caller holding a node from a
        // different screen would otherwise have its bounds verified against a manifest that never
        // mentioned it.
        return err(VerifyError::NodeNotInScreen);
    }
    if (scope.tag() != binding.text()->locale) {
        // The scope names the locale an outcome will be reported under. A scope saying `de-DE` over
        // a binding carrying `en-US` would produce a passing German outcome from an English frame,
        // which is precisely the confusion ADR-014 decision 3 exists to prevent.
        return err(VerifyError::ScopeIsNotTheBoundLocale);
    }

    const std::string_view key = textKeyOf(node);
    if (key.empty()) {
        return err(VerifyError::NodeCarriesNoTextKey);
    }
    const mdux::text::TextRun* run = binding.text()->find(key);
    if (run == nullptr) {
        return err(VerifyError::UnknownTextKey);
    }
    // Bounds before the span exists. The binding proved every range lies inside the sidecar, so this
    // is defence in depth rather than the first check - and subtraction rather than an addition that
    // could wrap, which is the form `TextBinding::create()` uses for the same reason.
    const std::span<const std::byte> sidecar = binding.runs();
    if (run->byteOffset > sidecar.size() || run->byteLength > sidecar.size() - run->byteOffset) {
        return err(VerifyError::MalformedRun);
    }
    const std::span<const std::byte> records = sidecar.subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength));

    // The font of the node's typography role. `atlas` is the screen's whole coverage sheet when it has
    // one, and that font's own pages are sliced out of it.
    const std::uint8_t             fontIndex = mdux::medui::fontIndexOf(node.payload);
    const mdux::font::FontPackage* font      = binding.fontAt(fontIndex);
    if (font == nullptr) {
        return err(VerifyError::TextBindingUnbound);
    }
    if ((run->atlas.empty() ? std::string_view{binding.text()->atlasId} : std::string_view{run->atlas}) != std::string_view{font->id}) {
        return err(VerifyError::MalformedRun);
    }
    if (!screen.fontSheet.fonts.empty()) {
        const std::uint64_t pageBytes = static_cast<std::uint64_t>(screen.fontSheet.pageWidth) * screen.fontSheet.pageHeight;
        if (static_cast<std::uint64_t>(atlas.size()) != pageBytes * screen.fontSheet.pages()) {
            return err(VerifyError::AtlasSizeMismatch);
        }
        const mdux::medui::FontApproval& approved = screen.fontSheet.fonts[fontIndex];
        atlas = atlas.subspan(static_cast<std::size_t>(pageBytes * approved.firstPage), static_cast<std::size_t>(pageBytes * approved.pageCount));
    }

    // Only a node of the screen is a face: the word of a choice, a row or a cell is a `ButtonSpec` stand-in
    // that keeps its start corner, as the runtime places it (#523).
    // A confirmed action's words are centred over its bar or track (#540), though each is a word of its node.
    // So are the two answers of a quantity's read-back (#541), but not the heading above them, and those of a
    // limit's edit (#542).
    const auto answers = [&node] {
        const auto* word = std::get_if<mdux::medui::ButtonSpec>(&node.payload);
        return word != nullptr
               && (word->labelKey == mdux::medui::limitWordKey(mdux::medui::LimitWord::Cancel)
                   || word->labelKey == mdux::medui::limitWordKey(mdux::medui::LimitWord::Confirm)
                   || word->labelKey == mdux::medui::quantityWordKey(mdux::medui::QuantityWord::Cancel)
                   || word->labelKey == mdux::medui::quantityWordKey(mdux::medui::QuantityWord::Confirm));
    };
    const bool centred = owner == &node ? mdux::medui::centresWord(node.payload)
                                        : owner != nullptr
                                              && (std::holds_alternative<mdux::medui::ConfirmSpec>(owner->payload)
                                                  // The selected region's name is centred under the picture (#549).
                                                  || std::holds_alternative<mdux::medui::RegionSelectorSpec>(owner->payload)
                                                  || ((std::holds_alternative<mdux::medui::QuantitySpec>(owner->payload)
                                                       || std::holds_alternative<mdux::medui::LimitSpec>(owner->payload))
                                                      && answers()));
    // A confirmed action's word area lies inside the face already, so it is scanned whole.
    return build(node, scope, records, *font, atlas, ground, groundComposites, theme, centred, centred && owner == &node);
}

Result<TextExpectation, VerifyError> TextExpectation::createSynthetic(const mdux::medui::CompiledNode& node,
                                                                      RenderScope                      scope,
                                                                      std::span<const std::byte>       records,
                                                                      const mdux::font::FontPackage&   font,
                                                                      std::span<const std::byte>       atlas,
                                                                      ColorRgba8                       ground,
                                                                      std::size_t                      groundComposites) noexcept {
    if (textKeyOf(node).empty()) {
        return err(VerifyError::NodeCarriesNoTextKey);
    }
    return build(node, scope, records, font, atlas, ground, groundComposites, mdux::medui::ThemeBinding{}, false, false);
}

Result<TextExpectation, VerifyError> TextExpectation::build(const mdux::medui::CompiledNode& node,
                                                            RenderScope                      scope,
                                                            std::span<const std::byte>       records,
                                                            const mdux::font::FontPackage&   font,
                                                            std::span<const std::byte>       atlas,
                                                            ColorRgba8                       ground,
                                                            std::size_t                      groundComposites,
                                                            const mdux::medui::ThemeBinding& theme,
                                                            bool                             centred,
                                                            bool                             onFace) noexcept {
    if (scope.isLocaleFree()) {
        // The locale-free scope exists so a textless screen keeps its geometric obligations, not so
        // a text obligation can lose the only thing that distinguishes one of its two from another.
        return err(VerifyError::ScopeIsLocaleFree);
    }
    if (records.size() % mdux::text::draw::recordSize != 0) {
        return err(VerifyError::MalformedRun);
    }
    const std::size_t count = records.size() / mdux::text::draw::recordSize;
    if (count == 0) {
        return err(VerifyError::EmptyRun);
    }
    if (count > mdux::medui::maxGlyphsPerRun) {
        // The runtime's cap rather than a second one. A run the device would refuse to draw is not a
        // run a verifier should describe as checkable.
        return err(VerifyError::RunTooLong);
    }

    // The sheet, before any glyph is read out of it. `byteLength` is `width * height * pageCount` for a
    // validated font package, and both are restated here because this module is handed the bytes
    // rather than the file: a caller that passed the wrong sidecar would otherwise sample coverage
    // from another font's shapes and find the run present in the wrong letters.
    const auto sheetWidth  = static_cast<std::uint64_t>(font.atlas.width);
    const auto sheetHeight = static_cast<std::uint64_t>(font.atlas.height);
    if (sheetWidth == 0 || sheetHeight == 0 || font.atlas.byteLength != sheetWidth * sheetHeight * font.atlas.pageCount) {
        return err(VerifyError::AtlasSizeMismatch);
    }
    if (static_cast<std::uint64_t>(atlas.size()) != font.atlas.byteLength) {
        return err(VerifyError::AtlasSizeMismatch);
    }

    const auto resolved = theme.resolve(colorTokenOf(node));
    if (!resolved.has_value()) {
        return err(VerifyError::UnresolvedColorToken);
    }

    // The ink box, measured exactly as `mdux.medui.screen` measures it before placing a run: the
    // union of the non-blank glyph rectangles, in the run's own coordinate frame. Computed here so
    // that a check compares the frame against where the runtime would have drawn, rather than
    // against a second opinion about where text belongs.
    Box ink;
    for (std::size_t index = 0; index < count; ++index) {
        const auto placement = mdux::text::draw::decodeRecord(records.subspan(index * mdux::text::draw::recordSize, mdux::text::draw::recordSize));
        if (!placement.has_value()) {
            return err(VerifyError::MalformedRun);
        }
        if (placement->packageIndex >= font.glyphs.size()) {
            return err(VerifyError::GlyphIndexOutOfRange);
        }
        const mdux::font::GlyphRecord& glyph = font.glyphs[placement->packageIndex];
        if (glyph.isBlank()) {
            continue;
        }
        if (static_cast<std::uint64_t>(glyph.x) + glyph.width > sheetWidth || static_cast<std::uint64_t>(glyph.y) + glyph.height > sheetHeight
            || glyph.page >= font.atlas.pageCount) {
            return err(VerifyError::GlyphOutsideAtlas);
        }
        ink.add(placement->x + glyph.bitmapOriginX, placement->y - glyph.bitmapOriginY, static_cast<Px>(glyph.width), static_cast<Px>(glyph.height));
    }
    if (!ink.inked) {
        // Every glyph blank. Legitimate for the runtime, which draws nothing; not something a
        // rendered-truth obligation can discharge, because a pass would be indistinguishable from a
        // screen that lost its text. See the interface comment for why this refuses rather than
        // passing vacuously.
        return err(VerifyError::EmptyRun);
    }

    // The placement rule, restated as the arithmetic it is: the ink box's corner goes on the node's
    // corner, so the origin added to every record is the node's corner less where the ink starts.
    // A mirrored node's text keeps its distance from the right edge (ADR-056).
    // A button's word is centred on its face (#523); `wordCorner()` is the runtime's own arithmetic, and
    // `centred` is the caller's, because only a node of the screen is a face.
    const Px       inkWidth  = ink.right - ink.left;
    const Px       inkHeight = ink.bottom - ink.top;
    const auto     corner    = mdux::medui::wordCorner(node.bounds, inkWidth, inkHeight, centred, node.mirrored);
    const Px       left      = corner.left;
    const Px       originX   = left - ink.left;
    const Px       originY   = corner.top - ink.top;
    const NodeRect placed{.x = left, .y = corner.top, .width = inkWidth, .height = inkHeight};

    // The same box again, but only over texels a blend can be told from the ground (#420). The
    // metrics' box is exact on extent; a frame is exact on pixels, and a texel whose blend lands
    // within one UNORM step of the ground is not a pixel the frame can be required to show.
    //
    // The colour the glyphs are drawn in. For a button it is the ink paired with its face, not the
    // face's own token (#432): `colorTokenOf()` names the face, which is the ground of this text, and
    // the runtime's word over it is `inkOnFace()` of that face. Asking the same function the runtime
    // asks is what keeps the expectation and the frame from disagreeing about a theme.
    ColorRgba8 tint = mdux::medui::quantise(*resolved);
    if (mdux::medui::buttonFace(node.payload).has_value()) {
        const auto paired = theme.inkOnFace(tint);
        if (!paired.has_value()) {
            return err(VerifyError::UnresolvedColorToken);
        }
        tint = *paired;
    }
    Box visible;
    for (std::size_t index = 0; index < count; ++index) {
        const auto placement = mdux::text::draw::decodeRecord(records.subspan(index * mdux::text::draw::recordSize, mdux::text::draw::recordSize));
        const mdux::font::GlyphRecord& glyph = font.glyphs[placement->packageIndex];
        if (glyph.isBlank()) {
            continue;
        }
        for (std::uint32_t dy = 0; dy < glyph.height; ++dy) {
            for (std::uint32_t dx = 0; dx < glyph.width; ++dx) {
                const auto offset = (static_cast<std::uint64_t>(glyph.page) * sheetHeight + glyph.y + dy) * sheetWidth + glyph.x + dx;
                const auto cover  = std::to_integer<std::uint8_t>(atlas[static_cast<std::size_t>(offset)]);
                if (!differsFromGround(ground, blend(ground, tint, cover), groundComposites)) {
                    continue;
                }
                visible.add(originX + placement->x + glyph.bitmapOriginX + static_cast<Px>(dx),
                            originY + placement->y - glyph.bitmapOriginY + static_cast<Px>(dy),
                            1,
                            1);
            }
        }
    }
    // A run none of whose texels can be told from the ground keeps the full box: there is nothing
    // narrower to claim, and `NothingPainted` is the finding such a frame earns.
    const NodeRect seen = visible.inked ? asRect(visible) : placed;

    return TextExpectation{&node, scope, records, &font, atlas, tint, ground, placed, seen, originX, originY, groundComposites, onFace};
}

std::optional<PlacedGlyph> TextExpectation::glyph(std::size_t index) const noexcept {
    if (index >= glyphCount()) {
        return std::nullopt;
    }
    const auto placement = mdux::text::draw::decodeRecord(records_.subspan(index * mdux::text::draw::recordSize, mdux::text::draw::recordSize));
    if (!placement.has_value() || placement->packageIndex >= font_->glyphs.size()) {
        // Both refused when the expectation was built, so neither is reachable through a live one.
        // Answered as "no glyph" rather than assumed away, because the alternative is indexing a
        // vector with a number this function did not check.
        return std::nullopt;
    }
    const mdux::font::GlyphRecord& glyph = font_->glyphs[placement->packageIndex];
    if (glyph.isBlank()) {
        return std::nullopt;
    }
    return PlacedGlyph{
        .rect   = NodeRect{.x      = originX_ + placement->x + glyph.bitmapOriginX,
                           .y      = originY_ + placement->y - glyph.bitmapOriginY,
                           .width  = static_cast<Px>(glyph.width),
                           .height = static_cast<Px>(glyph.height)},
        .atlasX = glyph.x,
        .atlasY = static_cast<std::uint32_t>(glyph.page * font_->atlas.height + glyph.y)
    };
}

std::uint8_t TextExpectation::coverage(const PlacedGlyph& placed, Px dx, Px dy) const noexcept {
    if (dx < 0 || dy < 0 || dx >= placed.rect.width || dy >= placed.rect.height) {
        return 0;
    }
    const auto texelX = static_cast<std::uint64_t>(placed.atlasX) + static_cast<std::uint64_t>(dx);
    const auto texelY = static_cast<std::uint64_t>(placed.atlasY) + static_cast<std::uint64_t>(dy);
    const auto offset = texelY * static_cast<std::uint64_t>(font_->atlas.width) + texelX;
    if (offset >= static_cast<std::uint64_t>(atlas_.size())) {
        return 0;
    }
    return std::to_integer<std::uint8_t>(atlas_[static_cast<std::size_t>(offset)]);
}

namespace {

[[nodiscard]] std::uint32_t luminance(mdux::core::ColorRgba8 pixel) noexcept {
    return (54U * pixel.r + 183U * pixel.g + 19U * pixel.b) >> 8U;
}

/// Whether at least `stateMinimumPixels` pixels of `bounds` differ in luminance between the frames.
[[nodiscard]] bool differInLuminance(const FramebufferView& first, const FramebufferView& second, NodeRect bounds) noexcept {
    std::uint32_t found = 0;
    for (mdux::core::Px y = bounds.y; y < bounds.y + bounds.height; ++y) {
        for (mdux::core::Px x = bounds.x; x < bounds.x + bounds.width; ++x) {
            const auto a = first.pixelAt(x, y);
            const auto b = second.pixelAt(x, y);
            if (!a.has_value() || !b.has_value()) {
                continue;
            }
            const std::uint32_t la = luminance(*a);
            const std::uint32_t lb = luminance(*b);
            if ((la > lb ? la - lb : lb - la) >= stateLumaStep && ++found >= stateMinimumPixels) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] bool sameExtent(const FramebufferView& first, const FramebufferView& second) noexcept {
    return first.width() == second.width() && first.height() == second.height();
}

}  // namespace

CheckOutcome stateMarkPresent(const FramebufferView& unmarked,
                              const FramebufferView& marked,
                              NodeRect               bounds,
                              std::string_view       nodeId,
                              RenderScope            scope) noexcept {
    CheckOutcome outcome = opened(nodeId, scope, spell(StateCheck::MarkPresent), profileOf(StateCheck::MarkPresent), bounds);
    if (!sameExtent(unmarked, marked) || !marked.contains(bounds)) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }
    return differInLuminance(unmarked, marked, bounds) ? outcome : failed(outcome, Finding::MarkNotVisible);
}

CheckOutcome stateMarkContained(const FramebufferView& unmarked,
                                const FramebufferView& marked,
                                NodeRect               bounds,
                                std::string_view       nodeId,
                                RenderScope            scope) noexcept {
    CheckOutcome outcome = opened(nodeId, scope, spell(StateCheck::MarkContained), profileOf(StateCheck::MarkContained), bounds);
    if (!sameExtent(unmarked, marked) || !marked.contains(bounds)) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }
    for (mdux::core::Px y = 0; y < marked.height(); ++y) {
        for (mdux::core::Px x = 0; x < marked.width(); ++x) {
            const bool inside = x >= bounds.x && x < bounds.x + bounds.width && y >= bounds.y && y < bounds.y + bounds.height;
            if (!inside && unmarked.pixelAt(x, y) != marked.pixelAt(x, y)) {
                outcome.found      = NodeRect{.x = x, .y = y, .width = 1, .height = 1};
                outcome.foundValid = true;
                return failed(outcome, Finding::MarkLeftItsNode);
            }
        }
    }
    return outcome;
}

CheckOutcome stateMarkDistinct(const FramebufferView& first,
                               const FramebufferView& second,
                               NodeRect               bounds,
                               std::string_view       nodeId,
                               RenderScope            scope) noexcept {
    CheckOutcome outcome = opened(nodeId, scope, spell(StateCheck::MarkDistinct), profileOf(StateCheck::MarkDistinct), bounds);
    if (!sameExtent(first, second) || !first.contains(bounds)) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }
    return differInLuminance(first, second, bounds) ? outcome : failed(outcome, Finding::StatesIndistinct);
}

CheckOutcome goldenBounds(const FramebufferView& frame, const GoldenExpectation& expectation) noexcept {
    CheckOutcome outcome = opened(expectation.nodeId(), expectation.scope(), spell(CvCheck::Bounds), profileOf(CvCheck::Bounds), expectation.bounds());
    if (!frame.contains(expectation.bounds())) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }

    const Box painted = paintedBox(frame, expectation.bounds(), expectation.ground(), groundThresholdOf(CvCheck::Bounds, expectation.composites()));
    if (!painted.inked) {
        // What a node that vanished, or was never drawn, looks like from the frame. It is also
        // exactly the state `tests/render/ScreenPixelTests.cpp` asserts as a tripwire today, since
        // both of the committed screen's golden nodes are still deferred.
        return failed(outcome, Finding::NothingPainted);
    }
    outcome.found      = asRect(painted);
    outcome.foundValid = true;
    if (outcome.found != expectation.bounds()) {
        // An equality rather than a containment, which is ADR-014's own worked example: a rectangle
        // moved by one pixel still overlaps its declared box, so only "the content *is* the box"
        // fails on it. See Verify.cppm for the partial fill this reading deliberately excludes.
        return failed(outcome, Finding::BoundsDiffer);
    }
    return outcome;
}

CheckOutcome colorHash(const FramebufferView& frame, const GoldenExpectation& expectation) noexcept {
    CheckOutcome outcome  = opened(expectation.nodeId(), expectation.scope(), spell(CvCheck::ColorHash), profileOf(CvCheck::ColorHash), expectation.bounds());
    outcome.expectedColor = expectation.tint();
    if (!expectation.hasTint()) {
        return failed(outcome, Finding::NoTintToCompare);
    }
    if (!frame.contains(expectation.bounds())) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }

    const NodeRect   region = expectation.bounds();
    const ColorRgba8 ground = expectation.ground();
    const ColorRgba8 tint   = expectation.tint();

    Box  painted;
    bool carriesTint = false;
    for (Px y = region.y; y < region.y + region.height; ++y) {
        for (Px x = region.x; x < region.x + region.width; ++x) {
            const std::optional<ColorRgba8> pixel = frame.pixelAt(x, y);
            if (!pixel.has_value() || isGround(*pixel, ground, groundThresholdOf(CvCheck::ColorHash, expectation.composites()))) {
                continue;
            }
            const auto allowance = static_cast<std::int64_t>(blendToleranceOf(CvCheck::ColorHash, expectation.composites()));
            // A pixel is the tint over the ground at some coverage, or - for a node that carries a
            // word in a second ink (#432) - that ink over the tint at some coverage. Each is a
            // claim about one colour pair, so a pixel of a third colour still fails; what the check
            // no longer assumes is that a node is painted in one tint.
            const bool ofTint = couldBeBlend(*pixel, ground, tint, allowance);
            const bool ofInk  = !ofTint && expectation.hasInk() && couldBeBlend(*pixel, tint, expectation.ink(), allowance);
            // A button's border (#524): the theme's text colour over the face, drawn at full coverage, and only where a
            // border is - a face painted wholly in that colour is a face in the wrong colour.
            const bool ofBorder = !ofTint && !ofInk && expectation.hasBorder() && expectation.inBorderZone(x, y) && couldBeBlend(*pixel, tint, expectation.border(), allowance);
            if (!ofTint && !ofInk && !ofBorder) {
                outcome.found           = atPixel(x, y);
                outcome.foundValid      = true;
                outcome.foundColor      = *pixel;
                outcome.foundColorValid = true;
                return failed(outcome, Finding::ForeignColour);
            }
            painted.add(x, y, 1, 1);
            carriesTint = carriesTint || *pixel == tint;
        }
    }

    if (!painted.inked) {
        return failed(outcome, Finding::NothingPainted);
    }
    outcome.found      = asRect(painted);
    outcome.foundValid = true;
    if (!carriesTint) {
        // Content that never reaches full coverage cannot be said to carry its tint. Reported rather
        // than rounded away: see Verify.cppm for why this direction is the fail-closed one.
        return failed(outcome, Finding::TintAbsent);
    }
    return outcome;
}

CheckOutcome inkContainment(const FramebufferView& frame, const TextExpectation& expectation) noexcept {
    CheckOutcome outcome = opened(expectation.nodeId(), expectation.scope(), spell(TextCheck::InkContainment), profileOf(TextCheck::InkContainment), expectation.bounds());
    // Inside `scanRegion()`: for a button the expected word has to clear the border, so a run placed over it is the
    // run's defect and not something the scan can miss (#524).
    if (!rectContainedBy(expectation.ink(), expectation.scanRegion())) {
        // The compile-time claim, failing before a pixel is read. #195 proved this box fits this
        // rectangle for the package it measured; a run that overflows here was bound from a package
        // nobody measured against this screen.
        outcome.found      = expectation.ink();
        outcome.foundValid = true;
        return failed(outcome, Finding::InkLeftItsNode);
    }
    if (!frame.contains(expectation.bounds())) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }

    // Two boxes, because over a ground the device itself composited the measurement is genuinely
    // uncertain and an equality would be claiming it is not.
    //
    // `certain` is what the frame definitely painted: pixels that differ from the ground by more
    // than the ground's own rounding could explain. `possible` is what it may have painted: pixels
    // that differ from the ground at all. Between them lies the band this check cannot resolve - a
    // glyph texel at coverage 1 or 2 over a dimmed field composites to within one step of that
    // field, so it is indistinguishable from a field pixel the device rounded, and no ground the
    // driver may supply can separate them. (Reading the ground back out of the frame would, and is
    // exactly what ADR-014 decision 2 forbids.)
    //
    // So the claim is a containment rather than an equality: everything certainly painted lies
    // inside the predicted box, and the predicted box lies inside everything possibly painted. That
    // still fails on every defect the equality caught - a run displaced by a pixel puts certain ink
    // outside the prediction, and a clipped or lost one leaves the prediction outside the possible
    // box - while a correct frame whose outermost glyph column is too faint to tell from its own
    // background now holds, which it did not before.
    const Box certain  = paintedBox(frame, expectation.scanRegion(), expectation.ground(), expectation.groundComposites());
    const Box possible = paintedBox(frame, expectation.scanRegion(), expectation.ground(), 0);
    outcome.expected   = expectation.ink();
    if (!certain.inked) {
        return failed(outcome, Finding::NothingPainted);
    }
    outcome.found      = asRect(certain);
    outcome.foundValid = true;

    // With no composites in the ground the two boxes are the same box, so this is the equality it
    // has always been - which is what keeps every existing expectation checked exactly as before.
    if (!rectContainedBy(outcome.found, expectation.ink()) || !possible.inked || !rectContainedBy(expectation.visibleInk(), asRect(possible))) {
        // The rendered half. A run that was clipped at the node's edge, displaced, or drawn from a
        // different package leaves ink whose extent is not the one the committed records predict.
        return failed(outcome, Finding::InkExtentDiffers);
    }
    return outcome;
}

CheckOutcome localizedTextPresence(const FramebufferView& frame, const TextExpectation& expectation) noexcept {
    CheckOutcome outcome  = opened(expectation.nodeId(), expectation.scope(), spell(TextCheck::LocalizedTextPresence), profileOf(TextCheck::LocalizedTextPresence), expectation.bounds());
    outcome.expectedColor = expectation.tint();
    if (!frame.contains(expectation.bounds())) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }

    const NodeRect    region           = expectation.scanRegion();
    const ColorRgba8  ground           = expectation.ground();
    const ColorRgba8  tint             = expectation.tint();
    const std::size_t groundComposites = expectation.groundComposites();

    // Every placed glyph has to be somewhere this function can look, before any of them is read.
    for (std::size_t index = 0; index < expectation.glyphCount(); ++index) {
        const std::optional<PlacedGlyph> placed = expectation.glyph(index);
        if (placed.has_value() && !frame.contains(placed->rect)) {
            outcome.glyphIndex = index;
            outcome.expected   = placed->rect;
            outcome.found      = placed->rect;
            outcome.foundValid = true;
            return failed(outcome, Finding::RegionOutsideFrame);
        }
    }

    // What the run paints at one pixel: the coverage of every glyph that covers it, composed, and
    // how many did.
    //
    // Composed rather than taken one glyph at a time, because the draw path draws one quad per
    // glyph and blends them in turn - so where two placed rectangles overlap, the frame holds
    // `1 - (1 - a1)(1 - a2)` of the tint and not either coverage alone. Nothing in
    // `FontPackage::validate()` requires an advance to clear its own bitmap, so a font with tight
    // advances or negative kerning can produce that overlap, and comparing against a single glyph's
    // coverage there would fail a correct frame. The composition is exact because every glyph of one
    // run carries one tint over one ground: expanding the two blends leaves the tint weighted by
    // exactly that expression.
    struct Painted {
        std::uint8_t coverage{0};
        std::size_t  layers{0};
        std::size_t  first{0};
    };
    const auto paintedAt = [&expectation](Px x, Px y) noexcept {
        Painted painted;
        for (std::size_t index = 0; index < expectation.glyphCount(); ++index) {
            const std::optional<PlacedGlyph> placed = expectation.glyph(index);
            if (!placed.has_value() || !holds(placed->rect, x, y)) {
                continue;
            }
            if (painted.layers == 0) {
                painted.first = index;
            }
            ++painted.layers;
            painted.coverage = composeCoverage(painted.coverage, expectation.coverage(*placed, x - placed->rect.x, y - placed->rect.y));
        }
        return painted;
    };

    // Whether a glyph's rectangle shows anything at all. It is what separates "this glyph is not on
    // screen" from "something is, and it is not this glyph as the baker covered it" - two sentences
    // a reader acts on differently, and a distinction the first disagreeing pixel cannot make: a run
    // in the wrong tint disagrees at its very first pixel having painted plenty.
    const auto glyphShowsInk = [&frame, ground, groundComposites](const PlacedGlyph& placed) noexcept {
        for (Px dy = 0; dy < placed.rect.height; ++dy) {
            for (Px dx = 0; dx < placed.rect.width; ++dx) {
                const std::optional<ColorRgba8> pixel = frame.pixelAt(placed.rect.x + dx, placed.rect.y + dy);
                if (pixel.has_value() && !isGround(*pixel, ground, groundComposites)) {
                    return true;
                }
            }
        }
        return false;
    };

    const NodeRect ink = expectation.ink();
    for (Px y = region.y; y < region.y + region.height; ++y) {
        for (Px x = region.x; x < region.x + region.width; ++x) {
            const std::optional<ColorRgba8> pixel = frame.pixelAt(x, y);
            if (!pixel.has_value()) {
                outcome.found      = atPixel(x, y);
                outcome.foundValid = true;
                return failed(outcome, Finding::RegionOutsideFrame);
            }

            // Outside the run's ink box no glyph can cover this pixel, so the answer is the ground
            // and the glyph walk is skipped. That keeps the per-pixel cost proportional to the run
            // only where the run is, rather than over the whole node.
            const bool    reachable = holds(ink, x, y);
            const Painted painted   = reachable ? paintedAt(x, y) : Painted{};
            if (painted.layers == 0) {
                if (!isGround(*pixel, ground, groundComposites)) {
                    // The atlas slot is exactly the glyph's bitmap, so a correct frame paints
                    // nothing here.
                    outcome.found           = atPixel(x, y);
                    outcome.foundValid      = true;
                    outcome.foundColor      = *pixel;
                    outcome.foundColorValid = true;
                    return failed(outcome, Finding::InkOutsideTheRun);
                }
                continue;
            }

            // One UNORM step per composite the device performed: it blends in floating point and
            // quantises back to eight bits at every step, so a pixel two quads deep can differ in
            // the last bit twice. Not a similarity threshold - a wrong shape misses by far more.
            const ColorRgba8 wanted = blend(ground, tint, painted.coverage);
            if (!withinSteps(*pixel, wanted, painted.layers + groundComposites)) {
                const std::optional<PlacedGlyph> placed = expectation.glyph(painted.first);
                outcome.glyphIndex                      = painted.first;
                outcome.expected                        = placed.has_value() ? placed->rect : region;
                outcome.found                           = atPixel(x, y);
                outcome.foundValid                      = true;
                outcome.foundColor                      = *pixel;
                outcome.foundColorValid                 = true;
                outcome.expectedColor                   = wanted;
                return failed(outcome, placed.has_value() && glyphShowsInk(*placed) ? Finding::CoverageDiffers : Finding::GlyphMissing);
            }
        }
    }

    // A non-blank glyph whose sheet slot is empty paints nothing, agrees with the ground everywhere,
    // and would otherwise pass having shown nothing at all - a package whose metrics and coverage
    // disagree, which is worth its own refusal rather than a silent hold.
    for (std::size_t index = 0; index < expectation.glyphCount(); ++index) {
        const std::optional<PlacedGlyph> placed = expectation.glyph(index);
        if (!placed.has_value()) {
            continue;
        }
        bool covered = false;
        for (Px dy = 0; dy < placed->rect.height && !covered; ++dy) {
            for (Px dx = 0; dx < placed->rect.width && !covered; ++dx) {
                covered = expectation.coverage(*placed, dx, dy) != 0;
            }
        }
        if (!covered) {
            outcome.glyphIndex = index;
            outcome.expected   = placed->rect;
            outcome.found      = placed->rect;
            outcome.foundValid = true;
            return failed(outcome, Finding::GlyphMissing);
        }
    }

    outcome.glyphIndex    = 0;
    outcome.expected      = region;
    outcome.expectedColor = tint;
    outcome.found         = ink;
    outcome.foundValid    = true;
    return outcome;
}

Result<RawImageExpectation, VerifyError> RawImageExpectation::create(std::string_view nodeId, RenderScope scope, NodeRect roi) noexcept {
    if (roi.width <= 0 || roi.height <= 0) {
        return err(VerifyError::DigestRoiDegenerate);
    }
    return RawImageExpectation{nodeId, scope, roi, false, mdux::evidence::Digest{}};
}

Result<RawImageExpectation, VerifyError>
RawImageExpectation::createWithBaseline(std::string_view nodeId, RenderScope scope, NodeRect roi, mdux::evidence::Digest baseline) noexcept {
    if (roi.width <= 0 || roi.height <= 0) {
        return err(VerifyError::DigestRoiDegenerate);
    }
    return RawImageExpectation{nodeId, scope, roi, true, baseline};
}

CheckOutcome rawImageDigest(const FramebufferView& frame, const RawImageExpectation& expectation) noexcept {
    CheckOutcome outcome = opened(expectation.nodeId(), expectation.scope(), "RawImageDigest", rawImageDigestProfile, expectation.roi());
    if (!frame.contains(expectation.roi())) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }

    // SHA-256 over the region's pixels row by row, four bytes per pixel, no stride padding - the
    // "tightly packed row-major RGBA8" TrustSC hashes. Streamed a pixel at a time into the fixed
    // 64-byte block buffer `Sha256` owns, so nothing here allocates.
    const NodeRect        roi = expectation.roi();
    mdux::evidence::Sha256 hasher;
    for (Px y = roi.y; y < roi.y + roi.height; ++y) {
        for (Px x = roi.x; x < roi.x + roi.width; ++x) {
            // `contains()` above has already bounded the walk to the frame, so every `pixelAt()`
            // here is engaged; the `value_or` is defensive and its argument is never reached.
            const ColorRgba8 pixel = frame.pixelAt(x, y).value_or(ColorRgba8{});
            const std::array<std::byte, 4> bytes{
                std::byte{pixel.r}, std::byte{pixel.g}, std::byte{pixel.b}, std::byte{pixel.a}};
            hasher.update(bytes);
        }
    }
    const mdux::evidence::Digest digest = hasher.finish();

    if (!expectation.hasBaseline()) {
        // The production answer, and distinct from a pass: ADR-016 keeps a committed baseline out of
        // the byte-compared bundle, so there is nothing to check against and the obligation stays
        // undischarged. TrustSC's `NoBaseline` behaves the same way.
        return failed(outcome, Finding::NoBaseline);
    }
    if (digest != expectation.baseline()) {
        return failed(outcome, Finding::DigestMismatch);
    }
    return outcome;
}

CheckOutcome regionPainted(const FramebufferView& frame, NodeRect rect, ColorRgba8 ground, std::string_view nodeId, RenderScope scope) noexcept {
    CheckOutcome outcome = opened(nodeId, scope, "RegionPainted", regionPaintedProfile, rect);
    if (!frame.contains(rect)) {
        return failed(outcome, Finding::RegionOutsideFrame);
    }
    for (Px y = rect.y; y < rect.y + rect.height; ++y) {
        for (Px x = rect.x; x < rect.x + rect.width; ++x) {
            const std::optional<ColorRgba8> pixel = frame.pixelAt(x, y);
            if (pixel.has_value() && !isGround(*pixel, ground, 0)) {
                outcome.found      = NodeRect{.x = x, .y = y, .width = 1, .height = 1};
                outcome.foundValid = true;
                return outcome;
            }
        }
    }
    return failed(outcome, Finding::NothingPainted);
}

}  // namespace mdux::verify
