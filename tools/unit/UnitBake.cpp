// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.unitbake
// Role: Implementation of the host-only unit-table baker.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/RangeCompileTests.cpp and docs/recipes/unit.schema.json first. The screen compiler reads
//      the committed table with readTable(), so what it accepts is exactly what refusalOf() accepts.

module;

module mdux.tools.unitbake;

import std;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.tools.cli;
import mdux.tools.toml;

namespace mdux::tools::unitbake {

namespace evidence = mdux::evidence;
namespace json     = mdux::evidence::json;
namespace cli      = mdux::tools::cli;
namespace toml     = mdux::tools::toml;

namespace {

constexpr std::string_view recipeUnparsed      = "UNB001";
constexpr std::string_view recipeMissingMember = "UNB002";
constexpr std::string_view tableRefused        = "UNB003";
constexpr std::string_view outputUnwritable    = "UNB004";
constexpr std::string_view artifactMissing     = "UNB005";
constexpr std::string_view artifactDiffers     = "UNB006";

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

[[nodiscard]] bool isSlug(std::string_view text, bool upperToo) noexcept {
    return !text.empty() && std::ranges::all_of(text, [upperToo](char c) {
        return (c >= 'a' && c <= 'z') || (upperToo && c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    });
}

[[nodiscard]] bool isSymbol(std::string_view text) noexcept {
    // Printable ASCII without a space or '#' (which a numeric pattern reads as a digit slot), and the two signs
    // clinical units need (#496): U+00B0 DEGREE SIGN and U+00B5 MICRO SIGN, as their UTF-8 pairs. The Greek mu
    // is refused: it draws the same and is another character.
    if (text.empty() || text.size() > maxSymbolSize) {
        return false;
    }
    for (std::size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        if (c > ' ' && c <= '~' && c != '#') {
            continue;
        }
        if (c == '\xC2' && at + 1 < text.size() && (text[at + 1] == '\xB0' || text[at + 1] == '\xB5')) {
            ++at;
            continue;
        }
        return false;
    }
    return true;
}

[[nodiscard]] json::Value rowsOf(const Table& table) {
    std::vector<json::Value> rows;
    rows.reserve(table.units.size());
    for (const Unit& unit : table.units) {
        json::Value row = json::Value::emptyObject();
        static_cast<void>(row.set("id", json::Value::string(unit.id)));
        static_cast<void>(row.set("quantity", json::Value::string(unit.quantity)));
        static_cast<void>(row.set("symbol", json::Value::string(unit.symbol)));
        rows.push_back(std::move(row));
    }
    return json::Value::array(std::move(rows));
}

}  // namespace

const Unit* Table::find(std::string_view unitId) const noexcept {
    const auto found = std::ranges::find(units, unitId, &Unit::id);
    return found == units.end() ? nullptr : &*found;
}

std::string refusalOf(const Table& table) {
    if (!isSlug(table.id, false)) {
        return "the table id is not a lowercase slug";
    }
    if (table.units.empty()) {
        return "the table lists no unit";
    }
    for (std::size_t index = 0; index < table.units.size(); ++index) {
        const Unit& unit = table.units[index];
        if (!isSlug(unit.id, true)) {
            return std::format("unit id '{}' is not letters, digits and '-'", unit.id);
        }
        if (!isSlug(unit.quantity, false)) {
            return std::format("quantity '{}' of unit '{}' is not a lowercase slug", unit.quantity, unit.id);
        }
        if (!isSymbol(unit.symbol)) {
            return std::format("symbol of unit '{}' is not 1 to {} bytes of printable ASCII (no space, no '#'), the degree sign or the micro sign", unit.id, maxSymbolSize);
        }
        if (index > 0 && table.units[index - 1].id >= unit.id) {
            return std::format("unit '{}' is repeated or out of order", unit.id);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            // HAZ-RANGE-001: two units for one quantity lets two screens ask for the same value in
            // different scales, and a number typed for one is accepted by the other.
            if (table.units[earlier].quantity == unit.quantity) {
                return std::format("units '{}' and '{}' both measure '{}'; a table holds one unit per quantity",
                                   table.units[earlier].id,
                                   unit.id,
                                   unit.quantity);
            }
            if (table.units[earlier].symbol == unit.symbol) {
                return std::format("units '{}' and '{}' show the same symbol", table.units[earlier].id, unit.id);
            }
        }
    }
    return {};
}

std::optional<std::string> writeTable(const Table& table) {
    if (!refusalOf(table).empty()) {
        return std::nullopt;
    }
    json::Value                   root = json::Value::emptyObject();
    const evidence::PackageHeader header{.schemaVersion = evidence::kSchemaVersion, .id = table.id, .kind = std::string{packageKind}};
    if (!header.writeInto(root).has_value() || !root.set("units", rowsOf(table)).has_value()) {
        return std::nullopt;
    }
    auto written = json::write(root);
    if (!written.has_value()) {
        return std::nullopt;
    }
    return *written;
}

std::optional<Table> readTable(std::string_view text) {
    auto document = json::parse(text);
    if (!document.has_value() || document->kind() != json::Value::Kind::Object || document->members().size() != 4) {
        return std::nullopt;
    }
    const auto header = evidence::PackageHeader::readFrom(*document);
    const auto units  = document->require("units");
    if (!header.has_value() || header->kind != packageKind || header->schemaVersion != evidence::kSchemaVersion || !units.has_value()
        || (*units)->kind() != json::Value::Kind::Array) {
        return std::nullopt;
    }
    Table table;
    table.id = header->id;
    for (const json::Value& row : (*units)->elements()) {
        if (row.kind() != json::Value::Kind::Object || row.members().size() != 3) {
            return std::nullopt;
        }
        Unit       unit;
        const auto member = [&row](std::string_view key, std::string& into) {
            const auto value = row.require(key);
            if (!value.has_value()) {
                return false;
            }
            const auto read = (*value)->asString();
            if (!read.has_value()) {
                return false;
            }
            into = std::string{*read};
            return true;
        };
        if (!member("id", unit.id) || !member("quantity", unit.quantity) || !member("symbol", unit.symbol)) {
            return std::nullopt;
        }
        table.units.push_back(std::move(unit));
    }
    if (!refusalOf(table).empty()) {
        return std::nullopt;
    }
    return table;
}

json::Value Recipe::toOptions() const {
    json::Value options = json::Value::emptyObject();
    static_cast<void>(options.set("id", json::Value::string(table.id)));
    static_cast<void>(options.set("units", rowsOf(table)));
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
    const toml::Table* units   = document.table("units");
    if (package == nullptr || units == nullptr) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeMissingMember,
               "recipe needs a [package] and a [units] table",
               "Add id under [package], and the parallel arrays ids, quantities and symbols under [units].");
        return std::nullopt;
    }
    Recipe recipe;
    try {
        recipe.table.id       = package->require("id").asString();
        const auto ids        = units->require("ids").asStringArray();
        const auto quantities = units->require("quantities").asStringArray();
        const auto symbols    = units->require("symbols").asStringArray();
        if (quantities.size() != ids.size() || symbols.size() != ids.size()) {
            report(diagnostics, std::string{recipePath}, units->line(), recipeMissingMember, "[units] needs three arrays of one length");
            return std::nullopt;
        }
        for (std::size_t index = 0; index < ids.size(); ++index) {
            recipe.table.units.push_back(Unit{.id = ids[index], .quantity = quantities[index], .symbol = symbols[index]});
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember, error.what());
        return std::nullopt;
    }
    std::ranges::sort(recipe.table.units, {}, &Unit::id);
    if (const std::string refusal = refusalOf(recipe.table); !refusal.empty()) {
        report(diagnostics, std::string{recipePath}, units->line(), tableRefused, refusal);
        return std::nullopt;
    }
    return recipe;
}

std::optional<BakeOutputs>
run(const Recipe& recipe, std::string_view recipePath, std::span<const std::byte> recipeBytes, std::vector<cli::Diagnostic>& diagnostics) {
    auto packageJson = writeTable(recipe.table);
    if (!packageJson.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, tableRefused, "unit table is invalid: " + refusalOf(recipe.table));
        return std::nullopt;
    }
    BakeOutputs outputs{.packageJson = std::move(*packageJson), .reportJson = {}, .packageId = recipe.table.id};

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
               tableRefused,
               std::string{"unit report is invalid: "} + std::string{evidence::describe(reportJson.error())});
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

}  // namespace mdux::tools::unitbake
