// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.icon.schema
// Role: Governed baked-symbol package schema shared by the icon baker and the screen compiler.
// Zone: governed | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-005 Error handling and exceptions policy
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-036 Icons over a baked symbol package
// LLM: Read ADR-036 and tests/icon/SchemaTests.cpp. A symbol's ink reaches all four edges of its extent, so the
//      node's rectangle is the drawn rectangle; validate() holds it, and a golden's Bounds check relies on it.
//
// One symbol package: for each symbol and baked size, the solid rectangles that draw it, whether it
// is directional (a mirrored layout reads that), and the licence and origin of its artwork. The
// screen compiler resolves `icon("ID")` against a package and copies the geometry into the compiled
// screen, so a device never reads this file.

module;

export module mdux.icon.schema;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.schema;

export namespace mdux::icon {

inline constexpr std::string_view packageKind = "icon";

enum class SchemaError : std::uint8_t {
    WrongKind,
    UnsupportedSchemaVersion,
    MalformedId,
    NoSymbols,
    MalformedSymbolId,
    UnrecordedLicence,
    ExtentOutOfRange,
    GeometryOutOfRange,
    InkShortOfEdge,
    UnorderedSymbols,
    MalformedPackage,
};

[[nodiscard]] std::string_view describe(SchemaError error) noexcept;

/// One symbol at one baked size.
struct Symbol {
    std::string                         id;
    std::uint16_t                       width{0};
    std::uint16_t                       height{0};
    bool                                directional{false};
    std::string                         licence;
    std::string                         origin;
    std::vector<mdux::medui::IconRect> rects;

    [[nodiscard]] bool operator==(const Symbol&) const noexcept = default;
};

struct IconPackage {
    evidence::PackageHeader header{.schemaVersion = evidence::kSchemaVersion, .id = {}, .kind = std::string{packageKind}};
    /// Strictly ascending by (id, width, height).
    std::vector<Symbol> symbols;

    [[nodiscard]] mdux::core::ResultVoid<SchemaError>          validate() const noexcept;
    [[nodiscard]] mdux::core::Result<std::string, SchemaError> write() const noexcept;
    [[nodiscard]] static mdux::core::Result<IconPackage, SchemaError> parse(std::string_view text) noexcept;
};

}  // namespace mdux::icon
