// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — mdux.theme.schema
// Role: Implementation of the governed baked-theme package schema.
// Zone: governed | Alloc: unrestricted | Throws: never
// LLM: Read tests/theme/SchemaTests.cpp. parse() must refuse, not complete, a theme missing a governed token: a
//      completed token is a colour nobody reviewed in that theme.

module;

module mdux.theme.schema;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.schema;

namespace mdux::theme {

using mdux::core::err;
using mdux::core::Result;
using mdux::core::ResultVoid;
namespace json = mdux::evidence::json;

std::string_view describe(SchemaError error) noexcept {
    switch (error) {
        case SchemaError::WrongKind:
            return "package kind is not \"theme\"";
        case SchemaError::UnsupportedSchemaVersion:
            return "unsupported schemaVersion";
        case SchemaError::EmptyId:
            return "theme package id is empty";
        case SchemaError::MalformedId:
            return "theme package id is not a lowercase slug";
        case SchemaError::UnknownToken:
            return "theme names a colour token the governed vocabulary does not define";
        case SchemaError::DuplicateToken:
            return "theme defines a colour token twice";
        case SchemaError::MissingToken:
            return "theme leaves a governed colour token undefined";
        case SchemaError::MalformedPackage:
            return "package JSON did not have the expected shape";
        case SchemaError::ReportRejected:
            return "package header failed validation";
        case SchemaError::NonOpaqueColor:
            return "theme assigns a colour token an alpha other than 255; faces, ink and the ground are drawn opaque";
    }
    return "unknown theme schema error";
}

ResultVoid<SchemaError> ThemePackage::validate() const noexcept {
    if (!header.validate().has_value()) {
        return err(SchemaError::ReportRejected);
    }
    if (header.kind != packageKind) {
        return err(SchemaError::WrongKind);
    }
    if (header.schemaVersion != evidence::kSchemaVersion) {
        return err(SchemaError::UnsupportedSchemaVersion);
    }
    if (header.id.empty()) {
        return err(SchemaError::EmptyId);
    }
    if (!mdux::medui::isThemeId(header.id)) {
        return err(SchemaError::MalformedId);
    }
    // Every entry must be a governed token, once. Checked before completeness so an unknown name
    // is reported as what it is rather than as "a token is missing" somewhere else in the list.
    for (std::size_t index = 0; index < colors.size(); ++index) {
        const auto known = std::ranges::find_if(mdux::medui::themeColors, [&](const mdux::medui::ThemeColor& entry) {
            return entry.token == colors[index].token;
        });
        if (known == mdux::medui::themeColors.end()) {
            return err(SchemaError::UnknownToken);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (colors[earlier].token == colors[index].token) {
                return err(SchemaError::DuplicateToken);
            }
        }
    }
    if (colors.size() != mdux::medui::themeColors.size()) {
        return err(SchemaError::MissingToken);
    }
    // The canonical order. With no unknown, no duplicate and the right count the set is complete,
    // so a mismatch here is only an ordering difference, reported as the malformed package it is.
    for (std::size_t index = 0; index < colors.size(); ++index) {
        if (colors[index].token != mdux::medui::themeColors[index].token) {
            return err(SchemaError::MalformedPackage);
        }
    }
    // Opaque, because the runtime's faces, ink and clear colour are (ADR-032): a translucent face
    // would be blended with what is beneath it and a translucent ink could vanish, while the
    // verifier measures the colour the token names. Checked last, so a structural defect is
    // reported as that and not as a colour one.
    for (const ThemeColorEntry& entry : colors) {
        if (entry.rgba8[3] != 255) {
            return err(SchemaError::NonOpaqueColor);
        }
    }
    return {};
}

Result<json::Value, SchemaError> ThemePackage::toJson() const noexcept {
    if (const auto valid = validate(); !valid.has_value()) {
        return err(valid.error());
    }
    json::Value root = json::Value::emptyObject();
    if (!header.writeInto(root).has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    std::vector<json::Value> rows;
    rows.reserve(colors.size());
    for (const ThemeColorEntry& entry : colors) {
        json::Value              row = json::Value::emptyObject();
        std::vector<json::Value> bytes;
        bytes.reserve(4);
        for (const std::uint8_t channel : entry.rgba8) {
            bytes.push_back(json::Value::unsignedInteger(channel));
        }
        if (!row.set("rgba8", json::Value::array(std::move(bytes))).has_value() || !row.set("token", json::Value::string(entry.token)).has_value()) {
            return err(SchemaError::MalformedPackage);
        }
        rows.push_back(std::move(row));
    }
    if (!root.set("colors", json::Value::array(std::move(rows))).has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return root;
}

Result<std::string, SchemaError> ThemePackage::write() const noexcept {
    auto document = toJson();
    if (!document.has_value()) {
        return err(document.error());
    }
    auto output = json::write(*document);
    if (!output.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return *output;
}

namespace {

/// Streams text into a SHA-256 without building it. The same device `mdux.image.schema` uses, for
/// the same reason: a digest taken from `write()` allocates a string, and a theme switch on a device
/// must not (ADR-030 decision 5, and the `noheap` scenario that holds it).
class DigestWriter {
public:
    void text(std::string_view value) noexcept {
        hasher.update(std::as_bytes(std::span{value.data(), value.size()}));
    }

    void escaped(std::string_view value) noexcept {
        text("\"");
        for (const char character : value) {
            switch (character) {
                case '\"':
                    text("\\\"");
                    break;
                case '\\':
                    text("\\\\");
                    break;
                case '\b':
                    text("\\b");
                    break;
                case '\f':
                    text("\\f");
                    break;
                case '\n':
                    text("\\n");
                    break;
                case '\r':
                    text("\\r");
                    break;
                case '\t':
                    text("\\t");
                    break;
                default:
                    if (static_cast<unsigned char>(character) < 0x20) {
                        constexpr std::string_view digits = "0123456789abcdef";
                        const auto                 byte   = static_cast<unsigned char>(character);
                        const std::array<char, 6>  escapedCharacter{'\\', 'u', '0', '0', digits[(byte >> 4) & 0x0fu], digits[byte & 0x0fu]};
                        hasher.update(std::as_bytes(std::span{escapedCharacter}));
                    } else {
                        const std::array<char, 1> single{character};
                        hasher.update(std::as_bytes(std::span{single}));
                    }
                    break;
            }
        }
        text("\"");
    }

    void unsignedInteger(std::uint64_t value) noexcept {
        std::array<char, 20> digits{};
        std::size_t          length = 0;
        do {
            digits[length++] = static_cast<char>('0' + value % 10);
            value           /= 10;
        } while (value != 0);
        while (length > 0) {
            const std::array<char, 1> single{digits[--length]};
            hasher.update(std::as_bytes(std::span{single}));
        }
    }

    [[nodiscard]] evidence::Digest finish() const noexcept {
        return hasher.finish();
    }

private:
    evidence::Sha256 hasher{};
};

}  // namespace

Result<evidence::Digest, SchemaError> ThemePackage::canonicalSha256() const noexcept {
    if (const auto valid = validate(); !valid.has_value()) {
        return err(valid.error());
    }
    // The bytes `write()` produces, spelled out: keys in sorted order, two-space indentation, one
    // array element per line. `canonicalSha256` equals the digest of `write()` is a scenario, so a
    // change to either spelling that the other does not follow fails there rather than in the field.
    DigestWriter writer;
    writer.text("{\n  \"colors\": [");
    for (std::size_t index = 0; index < colors.size(); ++index) {
        writer.text(index == 0 ? "\n    {\n      \"rgba8\": [" : ",\n    {\n      \"rgba8\": [");
        for (std::size_t channel = 0; channel < 4; ++channel) {
            writer.text(channel == 0 ? "\n        " : ",\n        ");
            writer.unsignedInteger(colors[index].rgba8[channel]);
        }
        writer.text("\n      ],\n      \"token\": ");
        writer.escaped(colors[index].token);
        writer.text("\n    }");
    }
    writer.text("\n  ],\n  \"id\": ");
    writer.escaped(header.id);
    writer.text(",\n  \"kind\": ");
    writer.escaped(header.kind);
    writer.text(",\n  \"schemaVersion\": ");
    writer.unsignedInteger(header.schemaVersion);
    writer.text("\n}\n");
    return writer.finish();
}

std::optional<std::array<std::uint8_t, 4>> ThemePackage::find(std::string_view token) const noexcept {
    for (const ThemeColorEntry& entry : colors) {
        if (entry.token == token) {
            return entry.rgba8;
        }
    }
    return std::nullopt;
}

Result<ThemePackage, SchemaError> ThemePackage::parse(std::string_view text) noexcept {
    auto document = json::parse(text);
    if (!document.has_value() || document->kind() != json::Value::Kind::Object) {
        return err(SchemaError::MalformedPackage);
    }
    ThemePackage package;
    auto         header = evidence::PackageHeader::readFrom(*document);
    if (!header.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    package.header = std::move(*header);
    if (document->members().size() != 4) {
        // header (id, kind, schemaVersion) plus `colors`; an extra member is a field this reader
        // would silently drop, so a package carrying one is not the package it claims to be.
        return err(SchemaError::MalformedPackage);
    }
    const auto colors = document->require("colors");
    if (!colors.has_value() || (*colors)->kind() != json::Value::Kind::Array) {
        return err(SchemaError::MalformedPackage);
    }
    for (const json::Value& row : (*colors)->elements()) {
        if (row.kind() != json::Value::Kind::Object || row.members().size() != 2) {
            return err(SchemaError::MalformedPackage);
        }
        const auto token = row.require("token");
        const auto bytes = row.require("rgba8");
        if (!token.has_value() || !bytes.has_value() || (*bytes)->kind() != json::Value::Kind::Array || (*bytes)->elements().size() != 4) {
            return err(SchemaError::MalformedPackage);
        }
        const auto name = (*token)->asString();
        if (!name.has_value()) {
            return err(SchemaError::MalformedPackage);
        }
        ThemeColorEntry entry{.token = std::string{*name}, .rgba8 = {}};
        for (std::size_t channel = 0; channel < 4; ++channel) {
            const auto value = (*bytes)->elements()[channel].asUInt();
            if (!value.has_value() || *value > 255) {
                return err(SchemaError::MalformedPackage);
            }
            entry.rgba8[channel] = static_cast<std::uint8_t>(*value);
        }
        package.colors.push_back(std::move(entry));
    }
    if (const auto valid = package.validate(); !valid.has_value()) {
        return err(valid.error());
    }
    return package;
}

}  // namespace mdux::theme
