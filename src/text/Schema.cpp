// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-06
//
// MduX — mdux.text.schema
// Role: Implementation of the governed text package types.
// Zone: governed | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++
// Compliance: ADR-005 Error handling and exceptions policy
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-010 No on-device text shaping
// LLM: Mirror of shader/Schema.cpp for text; read tests/text/SchemaTests.cpp. The hash-without-allocating path must
//      produce exactly the bytes write() emits, or package digests disagree.
//
// Every member written here goes through `mdux.evidence.json`'s canonical writer, so a package's
// bytes are identical on MSVC, libstdc++ and libc++. As with `mdux.shader.schema`, there is not a
// single floating-point value in the format: a text contract is ids, offsets and sizes, so the
// `{"bits": N}` float encoding ADR-007 requires never comes up here.

module;

module mdux.text.schema;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;

namespace mdux::text {

using mdux::core::err;
using mdux::core::Result;
using mdux::core::ResultVoid;
namespace json = mdux::evidence::json;

namespace {

/// Reads a required unsigned member that must fit in 64 bits.
[[nodiscard]] Result<std::uint64_t, SchemaError> requireUint64(const json::Value& object,
                                                                std::string_view key) noexcept {
    const auto member = object.require(key);
    if (!member.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    const auto value = (*member)->asUInt();
    if (!value.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return *value;
}

[[nodiscard]] Result<std::string, SchemaError> requireString(const json::Value& object,
                                                              std::string_view key) noexcept {
    const auto member = object.require(key);
    if (!member.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    const auto text = (*member)->asString();
    if (!text.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return std::string{*text};
}

[[nodiscard]] Result<evidence::Digest, SchemaError> requireDigest(const json::Value& object,
                                                                   std::string_view key) noexcept {
    auto hex = requireString(object, key);
    if (!hex.has_value()) {
        return err(hex.error());
    }
    auto digest = evidence::digestFromHex(*hex);
    if (!digest.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return *digest;
}

[[nodiscard]] json::Value digestToJson(const evidence::Digest& digest) noexcept {
    const std::array<char, 64> hex = evidence::toHex(digest);
    return json::Value::string(std::string{hex.data(), hex.size()});
}

/// `object.set(key, value)`, collapsing the json error into MalformedPackage.
///
/// A json::Error out of set() means a duplicate key, which for a writer building a fresh object
/// from a fixed key list is a bug in this file rather than anything a caller did - so it is not
/// worth a distinct SchemaError a caller would have no way to act on.
[[nodiscard]] ResultVoid<SchemaError> setMember(json::Value& object, std::string key,
                                                 json::Value value) noexcept {
    if (auto done = object.set(std::move(key), std::move(value)); !done.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return {};
}

/// Allocation-free mirror of the canonical JSON writer for TextPackage's fixed schema.
class PackageDigestWriter {
public:
    void text(std::string_view value) noexcept {
        hasher_.update(std::as_bytes(std::span{value.data(), value.size()}));
    }

    template <std::size_t Size>
    void text(const std::array<char, Size>& value) noexcept {
        hasher_.update(std::as_bytes(std::span{value}));
    }

    void escaped(std::string_view value) noexcept {
        text("\"");
        for (const char character : value) {
            switch (character) {
                case '"':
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
                        const auto byte = static_cast<unsigned char>(character);
                        const std::array<char, 6> escapedCharacter{
                            '\\', 'u', '0', '0', digits[(byte >> 4) & 0x0fu], digits[byte & 0x0fu]
                        };
                        text(escapedCharacter);
                    } else {
                        const std::array<char, 1> raw{character};
                        text(raw);
                    }
                    break;
            }
        }
        text("\"");
    }

    void unsignedInteger(std::uint64_t value) noexcept {
        std::array<char, 20> digits{};
        std::size_t length = 0;
        do {
            digits[length++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        for (std::size_t index = length; index > 0; --index) {
            const std::array<char, 1> digit{digits[index - 1]};
            text(digit);
        }
    }

    void digest(const evidence::Digest& value) noexcept {
        const std::array<char, 64> hex = evidence::toHex(value);
        text("\"");
        text(hex);
        text("\"");
    }

    [[nodiscard]] evidence::Digest finish() const noexcept {
        return hasher_.finish();
    }

private:
    evidence::Sha256 hasher_{};
};

[[nodiscard]] ResultVoid<SchemaError> pushElement(json::Value& array, json::Value value) noexcept {
    if (auto done = array.push(std::move(value)); !done.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return {};
}

/// Canonical JSON layout for the nested members, without allocating: the writer's two-space indentation, one
/// element per line, `[]` for an empty array. Keys must be given in sorted order.
class Nested {
public:
    Nested(PackageDigestWriter& writer) noexcept : writer_{writer} {}

    void open(char bracket) noexcept {
        raw(bracket);
        ++depth_;
        first_[depth_] = true;
    }

    void close(char bracket) noexcept {
        const bool empty = first_[depth_];
        --depth_;
        if (!empty) {
            line();
        }
        raw(bracket);
    }

    void element() noexcept {
        if (!first_[depth_]) {
            writer_.text(",");
        }
        first_[depth_] = false;
        line();
    }

    void key(std::string_view name) noexcept {
        element();
        writer_.escaped(name);
        writer_.text(": ");
    }

private:
    void raw(char character) noexcept {
        const std::array<char, 1> one{character};
        writer_.text(one);
    }

    void line() noexcept {
        writer_.text("\n");
        for (std::size_t level = 0; level < depth_; ++level) {
            writer_.text("  ");
        }
    }

    PackageDigestWriter& writer_;
    std::array<bool, 8>  first_{};
    std::size_t          depth_{1};  ///< inside the root object
};

void digestMessages(PackageDigestWriter& writer, std::span<const TextMessage> messages) noexcept {
    Nested nested{writer};
    nested.open('[');
    for (const TextMessage& message : messages) {
        nested.element();
        nested.open('{');
        nested.key("baseline");
        writer.unsignedInteger(message.baseline);
        nested.key("forms");
        nested.open('[');
        for (const auto& form : message.forms) {
            nested.element();
            nested.open('[');
            for (const MessageSegment& segment : form) {
                nested.element();
                nested.open('{');
                if (segment.slot < 0) {
                    nested.key("run");
                    writer.escaped(segment.run);
                } else if (!segment.variantRuns.empty()) {
                    nested.key("runs");
                    nested.open('[');
                    for (const std::string& run : segment.variantRuns) {
                        nested.element();
                        writer.escaped(run);
                    }
                    nested.close(']');
                    nested.key("slot");
                    writer.unsignedInteger(static_cast<std::uint64_t>(segment.slot));
                } else {
                    nested.key("slot");
                    writer.unsignedInteger(static_cast<std::uint64_t>(segment.slot));
                    nested.key("x");
                    writer.unsignedInteger(segment.x);
                }
                nested.close('}');
            }
            nested.close(']');
        }
        nested.close(']');
        nested.key("height");
        writer.unsignedInteger(message.height);
        nested.key("id");
        writer.escaped(message.id);
        if (!message.selection.empty()) {
            nested.key("selection");
            nested.open('[');
            for (const PluralRange& range : message.selection) {
                nested.element();
                nested.open('{');
                nested.key("first");
                writer.unsignedInteger(range.first);
                nested.key("form");
                writer.unsignedInteger(range.form);
                nested.close('}');
            }
            nested.close(']');
        }
        nested.key("slots");
        nested.open('[');
        for (const MessageSlot& slot : message.slots) {
            nested.element();
            nested.open('{');
            nested.key("kind");
            writer.escaped(toWire(slot.kind));
            nested.key("name");
            writer.escaped(slot.name);
            if (slot.kind == SlotKind::Variant) {
                nested.key("variants");
                writer.unsignedInteger(slot.variants);
            } else {
                nested.key("pattern");
                writer.escaped(slot.pattern);
            }
            nested.close('}');
        }
        nested.close(']');
        nested.key("width");
        writer.unsignedInteger(message.width);
        nested.close('}');
    }
    nested.close(']');
}

[[nodiscard]] constexpr bool usableFormatPoint(char32_t point) noexcept {
    return point >= 0x20 && point <= 0xFFFF && !(point >= 0xD800 && point <= 0xDFFF) && !(point >= 0x7F && point < 0xA0);
}

/// No mark may be mistaken for a digit, nor one mark for another.
[[nodiscard]] constexpr bool usable(const NumberFormat& format) noexcept {
    const auto isDigit = [&format](char32_t point) noexcept {
        return (point >= format.zeroDigit && point <= format.zeroDigit + 9) || (point >= U'0' && point <= U'9');
    };
    return usableFormatPoint(format.decimal) && usableFormatPoint(format.group) && usableFormatPoint(format.minus) && usableFormatPoint(format.zeroDigit)
           && usableFormatPoint(format.zeroDigit + 9) && format.decimal != format.group && format.minus != format.decimal && format.minus != format.group
           && !isDigit(format.decimal) && !isDigit(format.group)
           && !isDigit(format.minus);
}

[[nodiscard]] bool consistent(const TextPackage& package, const TextMessage& message) noexcept {
    if (message.id.empty() || package.find(message.id) != nullptr || message.width == 0 || message.height == 0 || message.baseline > message.height
        || message.slots.size() > maxMessageSlots || message.forms.empty() || message.forms.size() > maxMessageForms) {
        return false;
    }
    std::size_t counts = 0;
    for (std::size_t index = 0; index < message.slots.size(); ++index) {
        const MessageSlot& slot = message.slots[index];
        counts += slot.kind == SlotKind::Count ? 1 : 0;
        const bool variant = slot.kind == SlotKind::Variant;
        if (slot.name.empty() || (variant ? !slot.pattern.empty() || slot.variants == 0 : slot.pattern.empty() || slot.variants != 0)) {
            return false;
        }
        for (std::size_t other = 0; other < index; ++other) {
            if (message.slots[other].name == slot.name) {
                return false;
            }
        }
    }
    if (counts > 1 || (counts == 0 ? message.forms.size() != 1 || !message.selection.empty() : message.selection.empty())) {
        return false;
    }
    if (message.selection.size() > maxPluralCount + 1U || (!message.selection.empty() && message.selection.front().first != 0)) {
        return false;
    }
    for (std::size_t index = 0; index < message.selection.size(); ++index) {
        const PluralRange& range = message.selection[index];
        if (range.form >= message.forms.size() || range.first > maxPluralCount || (index > 0 && range.first <= message.selection[index - 1].first)) {
            return false;
        }
    }
    for (const auto& form : message.forms) {
        for (const MessageSegment& segment : form) {
            if (segment.slot < 0) {
                if (package.find(segment.run) == nullptr || !segment.variantRuns.empty() || segment.x != 0) {
                    return false;
                }
                continue;
            }
            if (static_cast<std::size_t>(segment.slot) >= message.slots.size() || !segment.run.empty()) {
                return false;
            }
            const MessageSlot& slot = message.slots[static_cast<std::size_t>(segment.slot)];
            if (slot.kind != SlotKind::Variant) {
                if (!segment.variantRuns.empty()) {
                    return false;
                }
                continue;
            }
            if (segment.variantRuns.size() != slot.variants || segment.x != 0) {
                return false;
            }
            for (const std::string& run : segment.variantRuns) {
                if (package.find(run) == nullptr) {
                    return false;
                }
            }
        }
    }
    return true;
}

[[nodiscard]] Result<std::uint32_t, SchemaError> requireUint32(const json::Value& object, std::string_view key) noexcept {
    const auto value = requireUint64(object, key);
    if (!value.has_value() || *value > std::numeric_limits<std::int32_t>::max()) {
        return err(SchemaError::MalformedPackage);
    }
    return static_cast<std::uint32_t>(*value);
}

[[nodiscard]] Result<TextMessage, SchemaError> parseMessage(const json::Value& entry) noexcept {
    const auto malformed = err(SchemaError::MalformedPackage);
    if (entry.kind() != json::Value::Kind::Object) {
        return malformed;
    }
    TextMessage message;
    const auto  id       = requireString(entry, "id");
    const auto  width    = requireUint32(entry, "width");
    const auto  height   = requireUint32(entry, "height");
    const auto  baseline = requireUint32(entry, "baseline");
    const auto  slots    = entry.require("slots");
    const auto  forms    = entry.require("forms");
    if (!id.has_value() || !width.has_value() || !height.has_value() || !baseline.has_value() || !slots.has_value() || !forms.has_value()
        || (*slots)->kind() != json::Value::Kind::Array || (*forms)->kind() != json::Value::Kind::Array) {
        return malformed;
    }
    message.id       = *id;
    message.width    = *width;
    message.height   = *height;
    message.baseline = *baseline;
    for (const json::Value& value : (*slots)->elements()) {
        const auto kind = requireString(value, "kind");
        const auto name = requireString(value, "name");
        if (!kind.has_value() || !name.has_value()) {
            return malformed;
        }
        MessageSlot slot{.name = *name};
        if (*kind == "variant") {
            const auto variants = requireUint32(value, "variants");
            if (!variants.has_value()) {
                return malformed;
            }
            slot.kind     = SlotKind::Variant;
            slot.variants = *variants;
        } else if (*kind == "number" || *kind == "count") {
            const auto pattern = requireString(value, "pattern");
            if (!pattern.has_value()) {
                return malformed;
            }
            slot.kind    = *kind == "count" ? SlotKind::Count : SlotKind::Number;
            slot.pattern = *pattern;
        } else {
            return malformed;
        }
        message.slots.push_back(std::move(slot));
    }
    for (const json::Value& formValue : (*forms)->elements()) {
        if (formValue.kind() != json::Value::Kind::Array) {
            return malformed;
        }
        std::vector<MessageSegment> form;
        for (const json::Value& value : formValue.elements()) {
            if (value.kind() != json::Value::Kind::Object) {
                return malformed;
            }
            MessageSegment segment;
            if (value.find("slot") == nullptr) {
                const auto run = requireString(value, "run");
                if (!run.has_value()) {
                    return malformed;
                }
                segment.run = *run;
            } else {
                const auto slot = requireUint32(value, "slot");
                if (!slot.has_value()) {
                    return malformed;
                }
                segment.slot = static_cast<std::int32_t>(*slot);
                if (const json::Value* runs = value.find("runs"); runs != nullptr) {
                    if (runs->kind() != json::Value::Kind::Array) {
                        return malformed;
                    }
                    for (const json::Value& run : runs->elements()) {
                        const auto name = run.asString();
                        if (!name.has_value()) {
                            return malformed;
                        }
                        segment.variantRuns.emplace_back(*name);
                    }
                } else {
                    const auto x = requireUint32(value, "x");
                    if (!x.has_value()) {
                        return malformed;
                    }
                    segment.x = *x;
                }
            }
            form.push_back(std::move(segment));
        }
        message.forms.push_back(std::move(form));
    }
    if (const json::Value* selection = entry.find("selection"); selection != nullptr) {
        if (selection->kind() != json::Value::Kind::Array) {
            return malformed;
        }
        for (const json::Value& value : selection->elements()) {
            const auto first = requireUint32(value, "first");
            const auto form  = requireUint32(value, "form");
            if (!first.has_value() || !form.has_value()) {
                return malformed;
            }
            message.selection.push_back({.first = *first, .form = *form});
        }
    }
    return message;
}

/// A JSON value being assembled, remembering whether any member or element was refused. The message writer
/// is split over several functions, each small enough for the governed zone's frame limit on every target.
struct JsonWriter {
    bool ok{true};

    void set(json::Value& object, std::string key, json::Value value) noexcept {
        ok = ok && setMember(object, std::move(key), std::move(value)).has_value();
    }
    void push(json::Value& array, json::Value value) noexcept {
        ok = ok && pushElement(array, std::move(value)).has_value();
    }
};

[[nodiscard]] json::Value slotsToJson(const TextMessage& message, JsonWriter& writer) noexcept {
    json::Value slots = json::Value::array({});
    for (const MessageSlot& slot : message.slots) {
        json::Value value = json::Value::emptyObject();
        writer.set(value, "name", json::Value::string(slot.name));
        writer.set(value, "kind", json::Value::string(std::string{toWire(slot.kind)}));
        if (slot.kind == SlotKind::Variant) {
            writer.set(value, "variants", json::Value::unsignedInteger(slot.variants));
        } else {
            writer.set(value, "pattern", json::Value::string(slot.pattern));
        }
        writer.push(slots, std::move(value));
    }
    return slots;
}

[[nodiscard]] json::Value segmentToJson(const MessageSegment& segment, JsonWriter& writer) noexcept {
    json::Value value = json::Value::emptyObject();
    if (segment.slot < 0) {
        writer.set(value, "run", json::Value::string(segment.run));
        return value;
    }
    writer.set(value, "slot", json::Value::unsignedInteger(static_cast<std::uint64_t>(segment.slot)));
    if (segment.variantRuns.empty()) {
        writer.set(value, "x", json::Value::unsignedInteger(segment.x));
        return value;
    }
    json::Value runs = json::Value::array({});
    for (const std::string& run : segment.variantRuns) {
        writer.push(runs, json::Value::string(run));
    }
    writer.set(value, "runs", std::move(runs));
    return value;
}

[[nodiscard]] json::Value formsToJson(const TextMessage& message, JsonWriter& writer) noexcept {
    json::Value forms = json::Value::array({});
    for (const auto& form : message.forms) {
        json::Value segments = json::Value::array({});
        for (const MessageSegment& segment : form) {
            writer.push(segments, segmentToJson(segment, writer));
        }
        writer.push(forms, std::move(segments));
    }
    return forms;
}

[[nodiscard]] json::Value selectionToJson(const TextMessage& message, JsonWriter& writer) noexcept {
    json::Value selection = json::Value::array({});
    for (const PluralRange& range : message.selection) {
        json::Value value = json::Value::emptyObject();
        writer.set(value, "first", json::Value::unsignedInteger(range.first));
        writer.set(value, "form", json::Value::unsignedInteger(range.form));
        writer.push(selection, std::move(value));
    }
    return selection;
}

[[nodiscard]] Result<json::Value, SchemaError> messageToJson(const TextMessage& message) noexcept {
    JsonWriter  writer;
    json::Value entry = json::Value::emptyObject();
    writer.set(entry, "id", json::Value::string(message.id));
    writer.set(entry, "width", json::Value::unsignedInteger(message.width));
    writer.set(entry, "height", json::Value::unsignedInteger(message.height));
    writer.set(entry, "baseline", json::Value::unsignedInteger(message.baseline));
    writer.set(entry, "slots", slotsToJson(message, writer));
    writer.set(entry, "forms", formsToJson(message, writer));
    if (!message.selection.empty()) {
        writer.set(entry, "selection", selectionToJson(message, writer));
    }
    if (!writer.ok) {
        return err(SchemaError::MalformedPackage);
    }
    return entry;
}

/// True when [aStart, aEnd) and [bStart, bEnd) share a byte.
[[nodiscard]] constexpr bool overlaps(std::uint64_t aStart, std::uint64_t aEnd,
                                       std::uint64_t bStart, std::uint64_t bEnd) noexcept {
    return aStart < bEnd && bStart < aEnd;
}

}  // namespace

// ---------------------------------------------------------------------------
// describe()
// ---------------------------------------------------------------------------

std::string_view describe(SchemaError error) noexcept {
    switch (error) {
    case SchemaError::WrongKind:               return "package kind is not \"text\"";
    case SchemaError::EmptyAtlasId:            return "atlas id is empty; a text package must reference a font package";
    case SchemaError::EmptyLocale:             return "locale is empty; an unlocalized text package is not meaningful";
    case SchemaError::EmptySidecarPath:        return "sidecar path is empty";
    case SchemaError::SidecarPathHasSeparator:
        return "sidecar path contains a path separator; it must be a bare filename";
    case SchemaError::EmptyRunId:              return "run id is empty";
    case SchemaError::DuplicateRunId:          return "two runs share an id";
    case SchemaError::UnalignedRun:
        return "run byte length is not a multiple of the run-record size";
    case SchemaError::RunOutOfBounds:          return "run range extends past the end of the sidecar";
    case SchemaError::OverlappingRuns:         return "two run ranges overlap";
    case SchemaError::UnsupportedSchemaVersion: return "unsupported schemaVersion";
    case SchemaError::UnsupportedNormalization: return "normalization is not \"NFC\"";
    case SchemaError::MalformedPackage:        return "package JSON did not have the expected shape";
    case SchemaError::BadNumberFormat:         return "numberFormat is not four usable, distinguishable code points";
    case SchemaError::BadMessage:              return "a message's slots, segments or plural table are inconsistent";
    case SchemaError::ReportRejected:         return "package header failed validation";
    case SchemaError::DirectionMismatch:      return "direction is not the paragraph direction of the locale";
    }
    return "unknown text schema error";
}

// ---------------------------------------------------------------------------
// TextPackage::validate()
// ---------------------------------------------------------------------------

ResultVoid<SchemaError> TextPackage::validate() const noexcept {
    if (auto headerOk = header.validate(); !headerOk.has_value()) {
        return err(SchemaError::ReportRejected);
    }
    if (header.kind != packageKind) {
        return err(SchemaError::WrongKind);
    }
    if (header.schemaVersion != evidence::kSchemaVersion) {
        return err(SchemaError::UnsupportedSchemaVersion);
    }
    if (atlasId.empty()) {
        return err(SchemaError::EmptyAtlasId);
    }
    if (locale.empty()) {
        return err(SchemaError::EmptyLocale);
    }

    if (direction != (isRightToLeftLocale(locale) ? "rtl" : "")) {
        return err(SchemaError::DirectionMismatch);
    }
    if (!normalization.empty() && normalization != "NFC") {
        return err(SchemaError::UnsupportedNormalization);
    }
    if (sidecarPath.empty()) {
        return err(SchemaError::EmptySidecarPath);
    }
    if (sidecarPath.find('/') != std::string::npos ||
        sidecarPath.find('\\') != std::string::npos) {
        return err(SchemaError::SidecarPathHasSeparator);
    }

    // No "no runs" rejection: an empty screen has zero runs, and zero runs is a valid (zero-byte)
    // sidecar. An empty sidecar with no runs is the smallest valid text package.

    // Bounds pass: check each run in isolation first. `byteEnd()` is `byteOffset + byteLength`,
    // which can wrap an unsigned when the run is huge; calling it here would be safe (any wrapping
    // run fails its own bounds check below), but reasoning about it should not have to. The bounds
    // check below is computed by subtraction from `sidecarByteLength`, which cannot overflow because
    // we have just established `byteOffset <= sidecarByteLength`. Only after every run passes its
    // bounds check does the pairwise overlap pass call `byteEnd()` on runs that are known to fit.
    for (const TextRun& run : runs) {
        if (run.id.empty()) {
            return err(SchemaError::EmptyRunId);
        }
        if (run.byteLength % recordSize != 0) {
            return err(SchemaError::UnalignedRun);
        }
        // Checked against the recorded sidecar length rather than by adding and hoping: the
        // subtraction cannot overflow, where byteOffset + byteLength could.
        if (run.byteOffset > sidecarByteLength ||
            run.byteLength > sidecarByteLength - run.byteOffset) {
            return err(SchemaError::RunOutOfBounds);
        }
    }

    // Pairwise overlap pass. `byteEnd()` is safe to call now, since every run's bounds check has
    // established `byteOffset + byteLength <= sidecarByteLength`, which cannot overflow a
    // `uint64_t` given a size the evidence pipeline can actually commit.
    for (std::size_t i = 0; i < runs.size(); ++i) {
        for (std::size_t j = i + 1; j < runs.size(); ++j) {
            if (runs[j].id == runs[i].id) {
                return err(SchemaError::DuplicateRunId);
            }
            if (overlaps(runs[i].byteOffset, runs[i].byteEnd(), runs[j].byteOffset,
                         runs[j].byteEnd())) {
                return err(SchemaError::OverlappingRuns);
            }
        }
    }

    if (numberFormat.has_value() && !usable(*numberFormat)) {
        return err(SchemaError::BadNumberFormat);
    }
    if (firstWeekday.has_value() && *firstWeekday > 6) {
        return err(SchemaError::MalformedPackage);
    }
    for (std::size_t i = 0; i < messages.size(); ++i) {
        if (!consistent(*this, messages[i])) {
            return err(SchemaError::BadMessage);
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (messages[j].id == messages[i].id) {
                return err(SchemaError::BadMessage);
            }
        }
    }

    return {};
}

// ---------------------------------------------------------------------------
// TextPackage::toJson() / write()
// ---------------------------------------------------------------------------

Result<json::Value, SchemaError> TextPackage::toJson() const noexcept {
    if (auto valid = validate(); !valid.has_value()) {
        return err(valid.error());
    }

    json::Value root = json::Value::emptyObject();
    if (auto written = header.writeInto(root); !written.has_value()) {
        return err(SchemaError::MalformedPackage);
    }

    if (auto done = setMember(root, "atlas", json::Value::string(atlasId)); !done.has_value()) {
        return err(done.error());
    }
    if (!direction.empty()) {
        if (auto done = setMember(root, "direction", json::Value::string(direction)); !done.has_value()) {
            return err(done.error());
        }
    }
    if (auto done = setMember(root, "locale", json::Value::string(locale)); !done.has_value()) {
        return err(done.error());
    }
    if (!normalization.empty()) {
        if (auto done = setMember(root, "normalization", json::Value::string(normalization)); !done.has_value()) {
            return err(done.error());
        }
    }

    // Written only when present, so a package with none keeps the bytes it had.
    if (firstWeekday.has_value()) {
        if (auto done = setMember(root, "firstWeekday", json::Value::unsignedInteger(*firstWeekday)); !done.has_value()) {
            return err(done.error());
        }
    }
    if (numberFormat.has_value()) {
        json::Value format = json::Value::emptyObject();
        for (const auto& [key, point] : {std::pair{"decimal", numberFormat->decimal},
                                         std::pair{"group", numberFormat->group},
                                         std::pair{"minus", numberFormat->minus},
                                         std::pair{"zeroDigit", numberFormat->zeroDigit}}) {
            if (auto done = setMember(format, key, json::Value::unsignedInteger(point)); !done.has_value()) {
                return err(done.error());
            }
        }
        if (auto done = setMember(root, "numberFormat", std::move(format)); !done.has_value()) {
            return err(done.error());
        }
    }
    if (!messages.empty()) {
        json::Value list = json::Value::array({});
        for (const TextMessage& message : messages) {
            auto entry = messageToJson(message);
            if (!entry.has_value()) {
                return err(entry.error());
            }
            if (auto done = pushElement(list, std::move(*entry)); !done.has_value()) {
                return err(done.error());
            }
        }
        if (auto done = setMember(root, "messages", std::move(list)); !done.has_value()) {
            return err(done.error());
        }
    }

    json::Value sidecar = json::Value::emptyObject();
    if (auto done = setMember(sidecar, "path", json::Value::string(sidecarPath));
        !done.has_value()) {
        return err(done.error());
    }
    if (auto done = setMember(sidecar, "byteLength",
                              json::Value::unsignedInteger(sidecarByteLength));
        !done.has_value()) {
        return err(done.error());
    }
    if (auto done = setMember(sidecar, "sha256", digestToJson(sidecarSha256)); !done.has_value()) {
        return err(done.error());
    }
    if (auto done = setMember(root, "sidecar", std::move(sidecar)); !done.has_value()) {
        return err(done.error());
    }

    json::Value runArray = json::Value::array({});
    for (const TextRun& run : runs) {
        json::Value entry = json::Value::emptyObject();
        if (auto done = setMember(entry, "id", json::Value::string(run.id));
            !done.has_value()) {
            return err(done.error());
        }
        if (auto done = setMember(entry, "byteOffset",
                                  json::Value::unsignedInteger(run.byteOffset));
            !done.has_value()) {
            return err(done.error());
        }
        if (auto done = setMember(entry, "byteLength",
                                  json::Value::unsignedInteger(run.byteLength));
            !done.has_value()) {
            return err(done.error());
        }
        if (!run.atlas.empty()) {
            if (auto done = setMember(entry, "atlas", json::Value::string(run.atlas)); !done.has_value()) {
                return err(done.error());
            }
            if (auto done = setMember(entry, "atlasLayoutSha256", digestToJson(run.atlasLayoutSha256)); !done.has_value()) {
                return err(done.error());
            }
        }
        if (run.elidedAtLines != 0) {
            // Written only for an elided run, so a package with none keeps the bytes it had.
            if (auto done = setMember(entry, "elidedAtLines", json::Value::unsignedInteger(run.elidedAtLines));
                !done.has_value()) {
                return err(done.error());
            }
        }
        if (auto done = setMember(entry, "sha256", digestToJson(run.sha256)); !done.has_value()) {
            return err(done.error());
        }
        if (auto done = pushElement(runArray, std::move(entry)); !done.has_value()) {
            return err(done.error());
        }
    }
    if (auto done = setMember(root, "runs", std::move(runArray)); !done.has_value()) {
        return err(done.error());
    }

    return root;
}

Result<std::string, SchemaError> TextPackage::write() const noexcept {
    auto document = toJson();
    if (!document.has_value()) {
        return err(document.error());
    }
    auto text = json::write(*document);
    if (!text.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    return *text;
}

Result<evidence::Digest, SchemaError> TextPackage::canonicalSha256() const noexcept {
    if (auto valid = validate(); !valid.has_value()) {
        return err(valid.error());
    }

    PackageDigestWriter writer;
    writer.text("{\n  \"atlas\": ");
    writer.escaped(atlasId);
    if (!direction.empty()) {
        writer.text(",\n  \"direction\": ");
        writer.escaped(direction);
    }
    if (firstWeekday.has_value()) {
        writer.text(",\n  \"firstWeekday\": ");
        writer.unsignedInteger(*firstWeekday);
    }
    writer.text(",\n  \"id\": ");
    writer.escaped(header.id);
    writer.text(",\n  \"kind\": ");
    writer.escaped(header.kind);
    writer.text(",\n  \"locale\": ");
    writer.escaped(locale);
    if (!messages.empty()) {
        writer.text(",\n  \"messages\": ");
        digestMessages(writer, messages);
    }
    if (!normalization.empty()) {
        writer.text(",\n  \"normalization\": ");
        writer.escaped(normalization);
    }
    if (numberFormat.has_value()) {
        writer.text(",\n  \"numberFormat\": {\n    \"decimal\": ");
        writer.unsignedInteger(numberFormat->decimal);
        writer.text(",\n    \"group\": ");
        writer.unsignedInteger(numberFormat->group);
        writer.text(",\n    \"minus\": ");
        writer.unsignedInteger(numberFormat->minus);
        writer.text(",\n    \"zeroDigit\": ");
        writer.unsignedInteger(numberFormat->zeroDigit);
        writer.text("\n  }");
    }
    writer.text(",\n  \"runs\": ");
    if (runs.empty()) {
        writer.text("[]");
    } else {
        writer.text("[\n");
        for (std::size_t index = 0; index < runs.size(); ++index) {
            const TextRun& run = runs[index];
            writer.text("    {\n      ");
            if (!run.atlas.empty()) {
                writer.text("\"atlas\": ");
                writer.escaped(run.atlas);
                writer.text(",\n      \"atlasLayoutSha256\": ");
                writer.digest(run.atlasLayoutSha256);
                writer.text(",\n      ");
            }
            writer.text("\"byteLength\": ");
            writer.unsignedInteger(run.byteLength);
            writer.text(",\n      \"byteOffset\": ");
            writer.unsignedInteger(run.byteOffset);
            if (run.elidedAtLines != 0) {
                writer.text(",\n      \"elidedAtLines\": ");
                writer.unsignedInteger(run.elidedAtLines);
            }
            writer.text(",\n      \"id\": ");
            writer.escaped(run.id);
            writer.text(",\n      \"sha256\": ");
            writer.digest(run.sha256);
            writer.text(index + 1 < runs.size() ? "\n    },\n" : "\n    }\n");
        }
        writer.text("  ]");
    }
    writer.text(",\n  \"schemaVersion\": ");
    writer.unsignedInteger(header.schemaVersion);
    writer.text(",\n  \"sidecar\": {\n    \"byteLength\": ");
    writer.unsignedInteger(sidecarByteLength);
    writer.text(",\n    \"path\": ");
    writer.escaped(sidecarPath);
    writer.text(",\n    \"sha256\": ");
    writer.digest(sidecarSha256);
    writer.text("\n  }\n}\n");
    return writer.finish();
}

// ---------------------------------------------------------------------------
// TextPackage::parse()
// ---------------------------------------------------------------------------

Result<TextPackage, SchemaError> TextPackage::parse(std::string_view text) noexcept {
    auto document = json::parse(text);
    if (!document.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    if (document->kind() != json::Value::Kind::Object) {
        return err(SchemaError::MalformedPackage);
    }

    TextPackage package;

    auto header = evidence::PackageHeader::readFrom(*document);
    if (!header.has_value()) {
        return err(SchemaError::MalformedPackage);
    }
    package.header = std::move(*header);

    auto atlas = requireString(*document, "atlas");
    if (!atlas.has_value()) {
        return err(atlas.error());
    }
    package.atlasId = std::move(*atlas);

    auto locale = requireString(*document, "locale");
    if (!locale.has_value()) {
        return err(locale.error());
    }
    package.locale = std::move(*locale);

    // Left to right is spelled by absence, so only "rtl" is ever written.
    if (document->find("direction") != nullptr) {
        auto direction = requireString(*document, "direction");
        if (!direction.has_value()) {
            return err(direction.error());
        }
        if (*direction != "rtl") {
            return err(SchemaError::DirectionMismatch);
        }
        package.direction = std::move(*direction);
    }

    // Absent in a package baked before ADR-039; empty is spelled by absence, never written.
    package.normalization.clear();
    if (document->find("normalization") != nullptr) {
        auto normalization = requireString(*document, "normalization");
        if (!normalization.has_value()) {
            return err(normalization.error());
        }
        if (normalization->empty()) {
            return err(SchemaError::UnsupportedNormalization);
        }
        package.normalization = std::move(*normalization);
    }

    const auto sidecar = document->require("sidecar");
    if (!sidecar.has_value() || (*sidecar)->kind() != json::Value::Kind::Object) {
        return err(SchemaError::MalformedPackage);
    }
    auto sidecarPath = requireString(**sidecar, "path");
    if (!sidecarPath.has_value()) {
        return err(sidecarPath.error());
    }
    package.sidecarPath = std::move(*sidecarPath);
    auto sidecarLength = requireUint64(**sidecar, "byteLength");
    if (!sidecarLength.has_value()) {
        return err(sidecarLength.error());
    }
    package.sidecarByteLength = *sidecarLength;
    auto sidecarDigest = requireDigest(**sidecar, "sha256");
    if (!sidecarDigest.has_value()) {
        return err(sidecarDigest.error());
    }
    package.sidecarSha256 = *sidecarDigest;

    const auto runArray = document->require("runs");
    if (!runArray.has_value() || (*runArray)->kind() != json::Value::Kind::Array) {
        return err(SchemaError::MalformedPackage);
    }
    for (const json::Value& entry : (*runArray)->elements()) {
        if (entry.kind() != json::Value::Kind::Object) {
            return err(SchemaError::MalformedPackage);
        }
        TextRun run;
        auto id = requireString(entry, "id");
        if (!id.has_value()) {
            return err(id.error());
        }
        run.id = std::move(*id);
        auto offset = requireUint64(entry, "byteOffset");
        if (!offset.has_value()) {
            return err(offset.error());
        }
        run.byteOffset = *offset;
        auto length = requireUint64(entry, "byteLength");
        if (!length.has_value()) {
            return err(length.error());
        }
        run.byteLength = *length;
        auto digest = requireDigest(entry, "sha256");
        if (!digest.has_value()) {
            return err(digest.error());
        }
        run.sha256 = *digest;
        if (const json::Value* named = entry.find("atlas"); named != nullptr) {
            const auto name = named->asString();
            // A run in the package's own atlas is spelled by absence, so naming it is not canonical.
            if (!name.has_value() || name->empty() || *name == package.atlasId) {
                return err(SchemaError::MalformedPackage);
            }
            run.atlas   = *name;
            auto layout = requireDigest(entry, "atlasLayoutSha256");
            if (!layout.has_value()) {
                return err(layout.error());
            }
            run.atlasLayoutSha256 = *layout;
        } else if (entry.find("atlasLayoutSha256") != nullptr) {
            return err(SchemaError::MalformedPackage);
        }
        if (entry.find("elidedAtLines") != nullptr) {
            auto elided = requireUint64(entry, "elidedAtLines");
            if (!elided.has_value()) {
                return err(elided.error());
            }
            // Zero is spelled by absence, so a written zero is not a canonical package.
            if (*elided == 0 || *elided > std::numeric_limits<std::uint32_t>::max()) {
                return err(SchemaError::MalformedPackage);
            }
            run.elidedAtLines = static_cast<std::uint32_t>(*elided);
        }
        package.runs.push_back(std::move(run));
    }

    if (document->find("firstWeekday") != nullptr) {
        const auto day = requireUint32(*document, "firstWeekday");
        if (!day.has_value() || *day > 6) {
            return err(SchemaError::MalformedPackage);
        }
        package.firstWeekday = static_cast<std::uint8_t>(*day);
    }
    if (const json::Value* format = document->find("numberFormat"); format != nullptr) {
        const auto decimal = requireUint32(*format, "decimal");
        const auto group   = requireUint32(*format, "group");
        const auto minus   = requireUint32(*format, "minus");
        const auto zero    = requireUint32(*format, "zeroDigit");
        if (!decimal.has_value() || !group.has_value() || !minus.has_value() || !zero.has_value()) {
            return err(SchemaError::MalformedPackage);
        }
        package.numberFormat = NumberFormat{.decimal   = static_cast<char32_t>(*decimal),
                                            .group     = static_cast<char32_t>(*group),
                                            .minus     = static_cast<char32_t>(*minus),
                                            .zeroDigit = static_cast<char32_t>(*zero)};
    }
    if (const json::Value* list = document->find("messages"); list != nullptr) {
        // An empty list is spelled by absence.
        if (list->kind() != json::Value::Kind::Array || list->elements().empty()) {
            return err(SchemaError::MalformedPackage);
        }
        for (const json::Value& entry : list->elements()) {
            auto message = parseMessage(entry);
            if (!message.has_value()) {
                return err(message.error());
            }
            package.messages.push_back(std::move(*message));
        }
    }

    if (auto valid = package.validate(); !valid.has_value()) {
        return err(valid.error());
    }
    return package;
}

std::string_view toWire(SlotKind kind) noexcept {
    switch (kind) {
    case SlotKind::Number:  return "number";
    case SlotKind::Count:   return "count";
    case SlotKind::Variant: return "variant";
    }
    return {};
}

const TextMessage* TextPackage::findMessage(std::string_view id) const noexcept {
    for (const TextMessage& message : messages) {
        if (message.id == id) {
            return &message;
        }
    }
    return nullptr;
}

const TextRun* TextPackage::find(std::string_view id) const noexcept {
    for (const TextRun& run : runs) {
        if (run.id == id) {
            return &run;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// PackageView
// ---------------------------------------------------------------------------

const RunView* PackageView::find(std::string_view runId) const noexcept {
    for (const RunView& run : runs) {
        if (run.id == runId) {
            return &run;
        }
    }
    return nullptr;
}

std::span<const std::byte> PackageView::runBytes(std::string_view runId) const noexcept {
    const RunView* run = find(runId);
    if (run == nullptr) {
        return {};
    }
    // Bounds-checked even though the generated data is machine-written: a view can also be
    // assembled by hand in a test, and a span past the end of the sidecar is the one mistake
    // here that would not fail visibly. `RunView` carries `uint64_t` offsets (parity with the
    // owning `TextRun`); `runsBytes.size()` is `size_t`, so the comparison is widened rather
    // than narrowed, and the empty-span return is what catches an out-of-range view before the
    // subspan.
    if (run->byteOffset > runsBytes.size() ||
        run->byteLength > runsBytes.size() - run->byteOffset) {
        return {};
    }
    return runsBytes.subspan(static_cast<std::size_t>(run->byteOffset),
                              static_cast<std::size_t>(run->byteLength));
}

}  // namespace mdux::text
