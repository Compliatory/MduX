// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.kbdbake
// Role: Implementation of the host-only keyboard-layout baker.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/TextEntryCompileTests.cpp and docs/recipes/keyboard.schema.json first. The screen compiler
//      reads the committed layout with readLayout(), so what it accepts is exactly what refusalOf() accepts.

module;

module mdux.tools.kbdbake;

import std;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.compose;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.toml;

namespace mdux::tools::kbdbake {

namespace evidence = mdux::evidence;
namespace json     = mdux::evidence::json;
namespace cli      = mdux::tools::cli;
namespace toml     = mdux::tools::toml;
namespace ms       = mdux::medui;

namespace {

constexpr std::string_view recipeUnparsed      = "KBB001";
constexpr std::string_view recipeMissingMember = "KBB002";
constexpr std::string_view layoutRefused       = "KBB003";
constexpr std::string_view outputUnwritable    = "KBB004";
constexpr std::string_view artifactMissing     = "KBB005";
constexpr std::string_view artifactDiffers     = "KBB006";

void report(std::vector<cli::Diagnostic>& diagnostics,
            std::string                   file,
            std::size_t                   line,
            std::string_view              code,
            std::string                   message,
            std::string                   fixHint = {}) {
    diagnostics.push_back(cli::Diagnostic{.file     = std::move(file),
                                          .line     = line,
                                          .code     = std::string{code},
                                          .severity = cli::Severity::Error,
                                          .message  = std::move(message),
                                          .fixHint  = std::move(fixHint)});
}

[[nodiscard]] std::span<const std::byte> asBytes(const std::string& text) noexcept {
    return std::as_bytes(std::span{text.data(), text.size()});
}

[[nodiscard]] evidence::FileRecord fileRecord(std::string path, std::span<const std::byte> bytes) {
    return {.path = std::move(path), .sha256 = evidence::sha256(bytes)};
}

[[nodiscard]] bool writeBytes(const std::filesystem::path& path, std::span<const std::byte> bytes, std::vector<cli::Diagnostic>& diagnostics) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    if (!file) {
        report(diagnostics, path.generic_string(), 0, outputUnwritable, "cannot open for writing");
        return false;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        report(diagnostics, path.generic_string(), 0, outputUnwritable, "write failed");
        return false;
    }
    return true;
}

[[nodiscard]] bool
compare(std::string_view label, std::span<const std::byte> produced, const std::filesystem::path& path, std::vector<cli::Diagnostic>& diagnostics) {
    const auto committed = readFile(path);
    if (!committed.has_value()) {
        report(diagnostics,
               path.generic_string(),
               0,
               artifactMissing,
               std::string{label} + " is missing or unreadable",
               "Run `cmake --build <dir> --target mdux-bake-update` to stage it.");
        return false;
    }
    if (produced.size() != committed->size() || !std::ranges::equal(produced, *committed)) {
        report(diagnostics,
               path.generic_string(),
               0,
               artifactDiffers,
               std::format("{} differs from the committed bytes", label),
               "Re-bake the artifact and review the diff.");
        return false;
    }
    return true;
}

[[nodiscard]] bool isSlug(std::string_view text) noexcept {
    return !text.empty() && std::ranges::all_of(text, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

/// A scalar a key may type: the space, a letter, digit or sign as NFC writes it, or a combining mark.
[[nodiscard]] bool typeable(char32_t scalar) noexcept {
    if (scalar < 0x20 || (scalar >= 0x7F && scalar < 0xA0) || (scalar >= 0xD800 && scalar <= 0xDFFF) || scalar > 0x10FFFF) {
        return false;
    }
    return ms::isCombiningMark(scalar) || ms::isNormalisedScalar(scalar);
}

[[nodiscard]] json::Value rowsOf(const Layout& layout) {
    std::vector<json::Value> rows;
    std::size_t              first = 0;
    for (const std::uint8_t length : layout.rowLengths) {
        std::vector<json::Value> row;
        for (std::size_t index = first; index < first + length; ++index) {
            const ms::KeyboardKey& key    = layout.keys[index];
            json::Value            record = json::Value::emptyObject();
            static_cast<void>(record.set("command", json::Value::string(std::string{ms::toWire(key.command)})));
            static_cast<void>(record.set("scalar", json::Value::unsignedInteger(key.scalar)));
            static_cast<void>(record.set("shifted", json::Value::unsignedInteger(key.shifted)));
            row.push_back(std::move(record));
        }
        first += length;
        rows.push_back(json::Value::array(std::move(row)));
    }
    return json::Value::array(std::move(rows));
}

}  // namespace

std::string refusalOf(const Layout& layout) {
    if (!isSlug(layout.id)) {
        return "the layout id is not a lowercase slug";
    }
    if (layout.locale.empty()) {
        return "the layout names no locale";
    }
    if (!ms::keyboardShaped(ms::KeyboardLocale{.locale = layout.locale, .rowLengths = layout.rowLengths, .keys = layout.keys})) {
        return std::format("rows must be 1 to {}, each of 1 to {} keys, naming every key", ms::maxKeyboardRows, ms::maxKeyboardRowKeys);
    }
    bool types = false;
    for (std::size_t index = 0; index < layout.keys.size(); ++index) {
        const ms::KeyboardKey& key = layout.keys[index];
        if (key.command != ms::KeyCommand::Scalar) {
            if (key.scalar != 0 || key.shifted != 0) {
                return std::format("key {} is a command and also names a scalar", index);
            }
            continue;
        }
        types = true;
        if (!typeable(key.scalar) || (key.shifted != 0 && !typeable(key.shifted))) {
            return std::format("key {} types a control, or a scalar NFC text cannot hold", index);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (layout.keys[earlier].command == ms::KeyCommand::Scalar && layout.keys[earlier].scalar == key.scalar) {
                return std::format("keys {} and {} type the same scalar", earlier, index);
            }
        }
    }
    if (!types) {
        return "the layout types nothing";
    }
    return {};
}

std::optional<std::string> writeLayout(const Layout& layout) {
    if (!refusalOf(layout).empty()) {
        return std::nullopt;
    }
    json::Value                   root = json::Value::emptyObject();
    const evidence::PackageHeader header{.schemaVersion = evidence::kSchemaVersion, .id = layout.id, .kind = std::string{packageKind}};
    if (!header.writeInto(root).has_value() || !root.set("locale", json::Value::string(layout.locale)).has_value()
        || !root.set("rows", rowsOf(layout)).has_value()) {
        return std::nullopt;
    }
    auto written = json::write(root);
    if (!written.has_value()) {
        return std::nullopt;
    }
    return *written;
}

std::optional<Layout> readLayout(std::string_view text) {
    auto document = json::parse(text);
    if (!document.has_value() || document->kind() != json::Value::Kind::Object || document->members().size() != 5) {
        return std::nullopt;
    }
    const auto header = evidence::PackageHeader::readFrom(*document);
    const auto locale = document->require("locale");
    const auto rows   = document->require("rows");
    if (!header.has_value() || header->kind != packageKind || header->schemaVersion != evidence::kSchemaVersion || !locale.has_value() || !rows.has_value()
        || (*rows)->kind() != json::Value::Kind::Array) {
        return std::nullopt;
    }
    const auto written = (*locale)->asString();
    if (!written.has_value()) {
        return std::nullopt;
    }
    Layout layout{.id = header->id, .locale = std::string{*written}, .rowLengths = {}, .keys = {}};
    for (const json::Value& row : (*rows)->elements()) {
        if (row.kind() != json::Value::Kind::Array || row.elements().size() > ms::maxKeyboardRowKeys) {
            return std::nullopt;
        }
        layout.rowLengths.push_back(static_cast<std::uint8_t>(row.elements().size()));
        for (const json::Value& record : row.elements()) {
            if (record.kind() != json::Value::Kind::Object || record.members().size() != 3) {
                return std::nullopt;
            }
            const auto command = record.require("command");
            const auto scalar  = record.require("scalar");
            const auto shifted = record.require("shifted");
            if (!command.has_value() || !scalar.has_value() || !shifted.has_value()) {
                return std::nullopt;
            }
            const auto name  = (*command)->asString();
            const auto plain = (*scalar)->asUInt();
            const auto upper = (*shifted)->asUInt();
            if (!name.has_value() || !plain.has_value() || !upper.has_value() || *plain > 0x10FFFF || *upper > 0x10FFFF) {
                return std::nullopt;
            }
            const auto kind = ms::keyCommandFromWire(*name);
            if (!kind.has_value()) {
                return std::nullopt;
            }
            layout.keys.push_back({.command = *kind, .scalar = static_cast<char32_t>(*plain), .shifted = static_cast<char32_t>(*upper)});
        }
    }
    if (!refusalOf(layout).empty()) {
        return std::nullopt;
    }
    return layout;
}

json::Value Recipe::toOptions() const {
    json::Value options = json::Value::emptyObject();
    static_cast<void>(options.set("id", json::Value::string(layout.id)));
    static_cast<void>(options.set("locale", json::Value::string(layout.locale)));
    static_cast<void>(options.set("rows", rowsOf(layout)));
    return options;
}

std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    std::vector<std::byte> bytes;
    std::array<char, 8192> buffer{};
    while (file.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || file.gcount() > 0) {
        const auto  count = static_cast<std::size_t>(file.gcount());
        const auto* begin = reinterpret_cast<const std::byte*>(buffer.data());
        bytes.insert(bytes.end(), begin, begin + count);
        if (file.eof()) {
            break;
        }
    }
    if (file.bad()) {
        return std::nullopt;
    }
    return bytes;
}

std::optional<Recipe> parseRecipe(std::string_view text, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    toml::Document document;
    try {
        document = toml::parse(text);
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeUnparsed, error.what());
        return std::nullopt;
    }
    const toml::Table* package = document.table("package");
    const toml::Table* keys    = document.table("keys");
    if (package == nullptr || keys == nullptr) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeMissingMember,
               "recipe needs a [package] and a [keys] table",
               "Add id and locale under [package], and rowLengths, commands, scalars and shifted under [keys].");
        return std::nullopt;
    }
    Recipe recipe;
    try {
        recipe.layout.id     = package->require("id").asString();
        recipe.layout.locale = package->require("locale").asString();
        const auto lengths   = keys->require("rowLengths").asIntegerArray();
        const auto commands  = keys->require("commands").asStringArray();
        const auto scalars   = keys->require("scalars").asIntegerArray();
        const auto shifted   = keys->require("shifted").asIntegerArray();
        if (scalars.size() != commands.size() || shifted.size() != commands.size()) {
            report(diagnostics, std::string{recipePath}, keys->line(), recipeMissingMember, "[keys] needs commands, scalars and shifted of one length");
            return std::nullopt;
        }
        for (const std::int64_t length : lengths) {
            if (length < 1 || length > static_cast<std::int64_t>(ms::maxKeyboardRowKeys)) {
                report(diagnostics, std::string{recipePath}, keys->line(), layoutRefused, "a row length is out of bounds");
                return std::nullopt;
            }
            recipe.layout.rowLengths.push_back(static_cast<std::uint8_t>(length));
        }
        for (std::size_t index = 0; index < commands.size(); ++index) {
            const auto command = ms::keyCommandFromWire(commands[index]);
            if (!command.has_value() || scalars[index] < 0 || scalars[index] > 0x10FFFF || shifted[index] < 0 || shifted[index] > 0x10FFFF) {
                report(diagnostics, std::string{recipePath}, keys->line(), layoutRefused, std::format("key {} names no command or no code point", index));
                return std::nullopt;
            }
            recipe.layout.keys.push_back(
                {.command = *command, .scalar = static_cast<char32_t>(scalars[index]), .shifted = static_cast<char32_t>(shifted[index])});
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember, error.what());
        return std::nullopt;
    }
    if (const std::string refusal = refusalOf(recipe.layout); !refusal.empty()) {
        report(diagnostics, std::string{recipePath}, keys->line(), layoutRefused, refusal);
        return std::nullopt;
    }
    return recipe;
}

std::optional<BakeOutputs>
run(const Recipe& recipe, std::string_view recipePath, std::span<const std::byte> recipeBytes, std::vector<cli::Diagnostic>& diagnostics) {
    auto packageJson = writeLayout(recipe.layout);
    if (!packageJson.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, layoutRefused, "keyboard layout is invalid: " + refusalOf(recipe.layout));
        return std::nullopt;
    }
    BakeOutputs outputs{.packageJson = std::move(*packageJson), .reportJson = {}, .packageId = recipe.layout.id};

    evidence::BakeReport bakeReport;
    bakeReport.tool        = std::string{toolName};
    bakeReport.toolVersion = MDUX_TOOL_VERSION;
    bakeReport.recipe      = fileRecord(std::string{recipePath}, recipeBytes);
    bakeReport.options     = recipe.toOptions();
    bakeReport.outputs     = {fileRecord("package.json", asBytes(outputs.packageJson))};
    auto reportJson        = bakeReport.write();
    if (!reportJson.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               layoutRefused,
               std::string{"keyboard report is invalid: "} + std::string{evidence::describe(reportJson.error())});
        return std::nullopt;
    }
    outputs.reportJson = std::move(*reportJson);
    return outputs;
}

bool write(const BakeOutputs& outputs, const std::filesystem::path& outputDir, std::vector<cli::Diagnostic>& diagnostics) {
    std::error_code error;
    std::filesystem::create_directories(outputDir, error);
    if (error) {
        report(diagnostics, outputDir.generic_string(), 0, outputUnwritable, "cannot create output directory: " + error.message());
        return false;
    }
    bool ok = writeBytes(outputDir / "package.json", asBytes(outputs.packageJson), diagnostics);
    ok      = writeBytes(outputDir / "report.json", asBytes(outputs.reportJson), diagnostics) && ok;
    return ok;
}

bool verify(const BakeOutputs&            outputs,
            const std::filesystem::path&  packagePath,
            const std::filesystem::path&  reportPathValue,
            std::vector<cli::Diagnostic>& diagnostics) {
    bool ok = compare("package.json", asBytes(outputs.packageJson), packagePath, diagnostics);
    ok      = compare("report.json", asBytes(outputs.reportJson), reportPathValue, diagnostics) && ok;
    return ok;
}

}  // namespace mdux::tools::kbdbake
