// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — mdux.theme.schema
// Role: Governed baked-theme package schema shared by the host baker, the screen compiler and the runtime.
// Zone: governed | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-005 Error handling and exceptions policy
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-030 Theme tokens and baked themes
// LLM: Read ADR-030 and tests/theme/SchemaTests.cpp. A theme defines *every* governed colour token exactly once; a
//      theme that omitted one would leave a node drawing in a colour no reviewer saw, so validate() refuses it.
//
// One baked theme: the colour every `Theme.Colors.<Token>` resolves to, for one appearance of one
// product (light, dark, high-contrast, a dimmed night mode). A screen approves an ordered, closed
// list of these by id and canonical digest (`mdux::medui::ThemeApproval`), and a device selects one
// by its position in that list.
//
// What a theme does *not* carry is any length or font. Spacing, radius, stroke width and typography
// are governed constants the compiler resolves into the artifact (ADR-030 decision 2), because a
// length that varied with the selected theme would need a layout per theme or a layout on the
// device, and ADR-011 permits neither. So the package holds eight-bit colours and nothing else,
// which is also what keeps two themes comparable by a reviewer reading a diff.
//
// Colours are stored as RGBA8 *bytes*, not the floats `themeColors` holds. Both are the same space
// (the adapter converts the float table to bytes with round-to-nearest), and a byte is what a
// designer reviews, what a contrast checker (G1) measures and what a golden compares. A byte
// converts to the float a resolver returns by division by 255, which is exact in the other
// direction, so no theme can disagree with itself about what it says.

module;

export module mdux.theme.schema;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.schema;

export namespace mdux::theme {

inline constexpr std::string_view packageKind = "theme";

enum class SchemaError : std::uint8_t {
    WrongKind,
    UnsupportedSchemaVersion,
    EmptyId,
    MalformedId,
    UnknownToken,
    DuplicateToken,
    MissingToken,
    MalformedPackage,
    ReportRejected,
    NonOpaqueColor,  ///< a token's alpha is not 255: faces, ink and the ground are drawn opaque (ADR-032)
};

[[nodiscard]] std::string_view describe(SchemaError error) noexcept;

/// One colour a theme assigns: a governed token name and straight-alpha RGBA8, whose alpha is 255 in a
/// valid package (`ThemePackage::validate()`): the runtime draws faces, ink and the ground opaque.
struct ThemeColorEntry {
    std::string                 token;
    std::array<std::uint8_t, 4> rgba8{};

    [[nodiscard]] bool operator==(const ThemeColorEntry&) const noexcept = default;
};

/**
 * @brief One baked theme: every governed colour token, and the bytes it renders as.
 *
 * `colors` is in the governed table's order (`mdux::medui::themeColors`), which is also the order
 * `write()` emits, so the canonical bytes depend on the vocabulary and the values only.
 */
struct ThemePackage {
    evidence::PackageHeader      header{.schemaVersion = evidence::kSchemaVersion, .id = {}, .kind = std::string{packageKind}};
    std::vector<ThemeColorEntry> colors;

    /// Checks the invariants a consumer is entitled to assume: kind, version, a slug id, and one
    /// entry per governed token with no extras, in the governed order, each fully opaque.
    [[nodiscard]] mdux::core::ResultVoid<SchemaError> validate() const noexcept;

    [[nodiscard]] mdux::core::Result<evidence::json::Value, SchemaError> toJson() const noexcept;
    [[nodiscard]] mdux::core::Result<std::string, SchemaError>           write() const noexcept;

    /// SHA-256 of the canonical bytes `write()` produces: the identity a screen approves.
    [[nodiscard]] mdux::core::Result<evidence::Digest, SchemaError> canonicalSha256() const noexcept;

    /// The bytes this theme assigns `token`, or nothing when `token` is not in the package. A
    /// bounded scan over at most `themeColors.size()` entries, allocating nothing.
    [[nodiscard]] std::optional<std::array<std::uint8_t, 4>> find(std::string_view token) const noexcept;

    /// Parses canonical package JSON and validates every invariant. Refuses a theme with a missing
    /// or unknown token rather than completing it from the governed palette.
    [[nodiscard]] static mdux::core::Result<ThemePackage, SchemaError> parse(std::string_view text) noexcept;
};

/// Converts one RGBA8 byte to the 0..1 float the governed table's `resolveColorToken()` returns.
[[nodiscard]] constexpr float channelToFloat(std::uint8_t channel) noexcept {
    return static_cast<float>(channel) / 255.0F;
}

/// Converts a governed table's float colour to the RGBA8 bytes a theme package stores,
/// round-to-nearest, the rule the render adapter uses.
[[nodiscard]] constexpr std::array<std::uint8_t, 4> toRgba8(const std::array<float, 4>& colour) noexcept {
    std::array<std::uint8_t, 4> out{};
    for (std::size_t channel = 0; channel < 4; ++channel) {
        const float scaled = colour[channel] * 255.0F + 0.5F;
        out[channel]       = scaled <= 0.0F ? std::uint8_t{0} : (scaled >= 255.0F ? std::uint8_t{255} : static_cast<std::uint8_t>(scaled));
    }
    return out;
}

}  // namespace mdux::theme
