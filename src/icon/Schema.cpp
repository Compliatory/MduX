// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.icon.schema
// Role: Implementation of the governed baked-symbol package schema.
// Zone: governed | Alloc: unrestricted | Throws: never
// LLM: Read tests/icon/SchemaTests.cpp. parse() ends in validate(), so a hand-edited package meets the checks a
//      baked one did.

module;

module mdux.icon.schema;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.schema;

namespace mdux::icon {

using mdux::core::err;
using mdux::core::Result;
using mdux::core::ResultVoid;
namespace json = mdux::evidence::json;

std::string_view describe(SchemaError error) noexcept {
    switch (error) {
        case SchemaError::WrongKind:
            return "package kind is not \"icon\"";
        case SchemaError::UnsupportedSchemaVersion:
            return "unsupported schemaVersion";
        case SchemaError::MalformedId:
            return "icon package id is not a lowercase slug";
        case SchemaError::NoSymbols:
            return "icon package holds no symbol";
        case SchemaError::MalformedSymbolId:
            return "a symbol id is not a lowercase slug";
        case SchemaError::UnrecordedLicence:
            return "a symbol records no licence or no origin";
        case SchemaError::ExtentOutOfRange:
            return "a symbol's extent is empty or past maxIconExtent";
        case SchemaError::GeometryOutOfRange:
            return "a symbol has no rectangle, too many, or one empty or outside its extent";
        case SchemaError::InkShortOfEdge:
            return "a symbol's ink does not reach all four edges of its extent";
        case SchemaError::UnorderedSymbols:
            return "symbols are not strictly ascending by id and size";
        case SchemaError::MalformedPackage:
            return "package JSON did not have the expected shape";
    }
    return "unknown icon schema error";
}

ResultVoid<SchemaError> IconPackage::validate() const noexcept {
    if (header.kind != packageKind) {
        return err(SchemaError::WrongKind);
    }
    if (header.schemaVersion != evidence::kSchemaVersion) {
        return err(SchemaError::UnsupportedSchemaVersion);
    }
    if (!header.validate().has_value() || !mdux::medui::isThemeId(header.id)) {
        return err(SchemaError::MalformedId);
    }
    if (symbols.empty()) {
        return err(SchemaError::NoSymbols);
    }
    for (std::size_t index = 0; index < symbols.size(); ++index) {
        const Symbol& symbol = symbols[index];
        // The slug grammar theme ids use, which is the one this repository's ids share.
        if (!mdux::medui::isThemeId(symbol.id)) {
            return err(SchemaError::MalformedSymbolId);
        }
        if (symbol.licence.empty() || symbol.origin.empty()) {
            return err(SchemaError::UnrecordedLicence);
        }
        if (symbol.width == 0 || symbol.height == 0 || symbol.width > mdux::medui::maxIconExtent || symbol.height > mdux::medui::maxIconExtent) {
            return err(SchemaError::ExtentOutOfRange);
        }
        if (symbol.rects.empty() || symbol.rects.size() > mdux::medui::maxIconRects) {
            return err(SchemaError::GeometryOutOfRange);
        }
        bool left   = false;
        bool top    = false;
        bool right  = false;
        bool bottom = false;
        for (const mdux::medui::IconRect& rect : symbol.rects) {
            if (rect.width == 0 || rect.height == 0 || rect.x + rect.width > symbol.width || rect.y + rect.height > symbol.height) {
                return err(SchemaError::GeometryOutOfRange);
            }
            left   = left || rect.x == 0;
            top    = top || rect.y == 0;
            right  = right || rect.x + rect.width == symbol.width;
            bottom = bottom || rect.y + rect.height == symbol.height;
        }
        if (!(left && top && right && bottom)) {
            return err(SchemaError::InkShortOfEdge);
        }
        if (index > 0) {
            const Symbol& previous = symbols[index - 1];
            if (std::tie(previous.id, previous.width, previous.height) >= std::tie(symbol.id, symbol.width, symbol.height)) {
                return err(SchemaError::UnorderedSymbols);
            }
        }
    }
    return {};
}

Result<std::string, SchemaError> IconPackage::write() const noexcept {
    if (const auto valid = validate(); !valid.has_value()) {
        return err(valid.error());
    }
    json::Value root = json::Value::emptyObject();
    if (!header.writeInto(root).has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    std::vector<json::Value> rows;
    rows.reserve(symbols.size());
    for (const Symbol& symbol : symbols) {
        std::vector<json::Value> rects;
        rects.reserve(symbol.rects.size());
        for (const mdux::medui::IconRect& rect : symbol.rects) {
            std::vector<json::Value> four;
            four.reserve(4);
            for (const std::uint16_t part : {rect.x, rect.y, rect.width, rect.height}) {
                four.push_back(json::Value::unsignedInteger(part));
            }
            rects.push_back(json::Value::array(std::move(four)));
        }
        json::Value row = json::Value::emptyObject();
        const bool  set = row.set("directional", json::Value::boolean(symbol.directional)).has_value()
                         && row.set("height", json::Value::unsignedInteger(symbol.height)).has_value()
                         && row.set("id", json::Value::string(symbol.id)).has_value()
                         && row.set("licence", json::Value::string(symbol.licence)).has_value()
                         && row.set("origin", json::Value::string(symbol.origin)).has_value()
                         && row.set("rects", json::Value::array(std::move(rects))).has_value()
                         && row.set("width", json::Value::unsignedInteger(symbol.width)).has_value();
        if (!set) {
            return err(SchemaError::MalformedPackage);
        }
        rows.push_back(std::move(row));
    }
    if (!root.set("symbols", json::Value::array(std::move(rows))).has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    auto output = json::write(root);
    if (!output.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return *output;
}

Result<IconPackage, SchemaError> IconPackage::parse(std::string_view text) noexcept {
    auto document = json::parse(text);
    if (!document.has_value() || document->kind() != json::Value::Kind::Object || document->members().size() != 4) {
        return err(SchemaError::MalformedPackage);
    }
    IconPackage package;
    auto        header = evidence::PackageHeader::readFrom(*document);
    if (!header.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    package.header     = std::move(*header);
    const auto symbols = document->require("symbols");
    if (!symbols.has_value() || (*symbols)->kind() != json::Value::Kind::Array) {
        return err(SchemaError::MalformedPackage);
    }
    for (const json::Value& row : (*symbols)->elements()) {
        if (row.kind() != json::Value::Kind::Object || row.members().size() != 7) {
            return err(SchemaError::MalformedPackage);
        }
        Symbol     symbol;
        const auto text16 = [&](std::string_view key, std::string& into) {
            const auto member = row.require(key);
            if (!member.has_value()) {
                return false;
            }
            const auto value = (*member)->asString();
            if (!value.has_value()) {
                return false;
            }
            into = std::string{*value};
            return true;
        };
        const auto number = [](const json::Value& value, std::uint16_t& into) {
            const auto read = value.asUInt();
            if (!read.has_value() || *read > 0xFFFF) {
                return false;
            }
            into = static_cast<std::uint16_t>(*read);
            return true;
        };
        const auto width       = row.require("width");
        const auto height      = row.require("height");
        const auto directional = row.require("directional");
        const auto rects       = row.require("rects");
        if (!text16("id", symbol.id) || !text16("licence", symbol.licence) || !text16("origin", symbol.origin) || !width.has_value()
            || !height.has_value() || !directional.has_value() || !rects.has_value() || !number(**width, symbol.width)
            || !number(**height, symbol.height) || (*rects)->kind() != json::Value::Kind::Array) {
            return err(SchemaError::MalformedPackage);
        }
        const auto flag = (*directional)->asBool();
        if (!flag.has_value()) {
            return err(SchemaError::MalformedPackage);
        }
        symbol.directional = *flag;
        for (const json::Value& four : (*rects)->elements()) {
            mdux::medui::IconRect rect;
            if (four.kind() != json::Value::Kind::Array || four.elements().size() != 4 || !number(four.elements()[0], rect.x)
                || !number(four.elements()[1], rect.y) || !number(four.elements()[2], rect.width) || !number(four.elements()[3], rect.height)) {
                return err(SchemaError::MalformedPackage);
            }
            symbol.rects.push_back(rect);
        }
        package.symbols.push_back(std::move(symbol));
    }
    if (const auto valid = package.validate(); !valid.has_value()) {
        return err(valid.error());
    }
    return package;
}

}  // namespace mdux::icon
