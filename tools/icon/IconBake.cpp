// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.tools.iconbake
// Role: Implementation of the host-only symbol baker.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/icon/IconBakeTests.cpp and docs/recipes/icon.schema.json first. Every source is an input of the
//      bake report, so editing a bitmap without re-baking fails the evidence comparison.

module;

module mdux.tools.iconbake;

import std;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.icon.schema;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.toml;

namespace mdux::tools::iconbake {

namespace evidence = mdux::evidence;
namespace json     = mdux::evidence::json;
namespace cli      = mdux::tools::cli;
namespace toml     = mdux::tools::toml;

namespace {

constexpr std::string_view recipeUnparsed      = "ICB001";
constexpr std::string_view recipeMissingMember = "ICB002";
constexpr std::string_view sourceUnreadable    = "ICB003";
constexpr std::string_view bitmapMalformed     = "ICB004";
constexpr std::string_view bitmapRejected      = "ICB005";
constexpr std::string_view packageInvalid      = "ICB006";
constexpr std::string_view outputUnwritable    = "ICB007";
constexpr std::string_view artifactMissing     = "ICB008";
constexpr std::string_view artifactDiffers     = "ICB009";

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

}  // namespace

json::Value Recipe::toOptions() const {
    std::vector<json::Value> rows;
    rows.reserve(symbols.size());
    for (const RecipeSymbol& symbol : symbols) {
        json::Value row = json::Value::emptyObject();
        static_cast<void>(row.set("directional", json::Value::boolean(symbol.directional)));
        static_cast<void>(row.set("id", json::Value::string(symbol.id)));
        static_cast<void>(row.set("licence", json::Value::string(symbol.licence)));
        static_cast<void>(row.set("origin", json::Value::string(symbol.origin)));
        static_cast<void>(row.set("source", json::Value::string(symbol.source)));
        rows.push_back(std::move(row));
    }
    json::Value options = json::Value::emptyObject();
    static_cast<void>(options.set("id", json::Value::string(id)));
    static_cast<void>(options.set("symbols", json::Value::array(std::move(rows))));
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
    const toml::Table* symbols = document.table("symbols");
    if (package == nullptr || symbols == nullptr) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeMissingMember,
               "recipe needs a [package] and a [symbols] table",
               "Add id under [package], and the parallel arrays ids, sources, directional, licences and origins under [symbols].");
        return std::nullopt;
    }
    Recipe recipe;
    try {
        recipe.id              = package->require("id").asString();
        const auto ids         = symbols->require("ids").asStringArray();
        const auto sources     = symbols->require("sources").asStringArray();
        const auto licences    = symbols->require("licences").asStringArray();
        const auto origins     = symbols->require("origins").asStringArray();
        const auto directional = symbols->require("directional").asArray();
        if (ids.empty() || sources.size() != ids.size() || licences.size() != ids.size() || origins.size() != ids.size()
            || directional.size() != ids.size()) {
            report(diagnostics,
                   std::string{recipePath},
                   symbols->line(),
                   recipeMissingMember,
                   "[symbols] needs five non-empty arrays of the same length: ids, sources, directional, licences, origins");
            return std::nullopt;
        }
        for (std::size_t index = 0; index < ids.size(); ++index) {
            recipe.symbols.push_back(RecipeSymbol{.id          = ids[index],
                                                  .source      = sources[index],
                                                  .directional = directional[index].asBoolean(),
                                                  .licence     = licences[index],
                                                  .origin      = origins[index]});
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember, error.what());
        return std::nullopt;
    }
    return recipe;
}

std::optional<mdux::icon::Symbol> rasterSymbol(std::string_view bitmap, std::string_view sourcePath, std::vector<cli::Diagnostic>& diagnostics) {
    std::vector<std::string_view> rows;
    for (std::size_t at = 0; at < bitmap.size();) {
        const std::size_t end = std::min(bitmap.find('\n', at), bitmap.size());
        std::string_view  row = bitmap.substr(at, end - at);
        if (row.ends_with('\r')) {
            row.remove_suffix(1);  // a checkout with CRLF endings bakes the same geometry
        }
        rows.push_back(row);
        at = end + 1;
    }
    const auto refuse = [&](std::size_t line, std::string_view code, std::string message) {
        report(diagnostics, std::string{sourcePath}, line, code, std::move(message), "A symbol is equal-length rows of '#' and '.'.");
        return std::nullopt;
    };
    if (rows.empty() || rows.size() > mdux::medui::maxIconExtent || rows.front().empty() || rows.front().size() > mdux::medui::maxIconExtent) {
        return refuse(1, bitmapMalformed, std::format("a symbol is 1 to {} pixels on each side", mdux::medui::maxIconExtent));
    }
    mdux::icon::Symbol symbol;
    symbol.width  = static_cast<std::uint16_t>(rows.front().size());
    symbol.height = static_cast<std::uint16_t>(rows.size());
    for (std::size_t y = 0; y < rows.size(); ++y) {
        if (rows[y].size() != symbol.width || rows[y].find_first_not_of("#.") != std::string_view::npos) {
            return refuse(y + 1, bitmapMalformed, "this row differs in length from the first, or holds a character other than '#' and '.'");
        }
        for (std::size_t x = 0; x < rows[y].size();) {
            if (rows[y][x] != '#') {
                ++x;
                continue;
            }
            std::size_t end = x;
            while (end < rows[y].size() && rows[y][end] == '#') {
                ++end;
            }
            const auto left  = static_cast<std::uint16_t>(x);
            const auto width = static_cast<std::uint16_t>(end - x);
            const auto above = std::ranges::find_if(symbol.rects, [&](const mdux::medui::IconRect& rect) {
                return rect.x == left && rect.width == width && rect.y + rect.height == static_cast<int>(y);
            });
            if (above != symbol.rects.end()) {
                above->height = static_cast<std::uint16_t>(above->height + 1);
            } else {
                symbol.rects.push_back({.x = left, .y = static_cast<std::uint16_t>(y), .width = width, .height = 1});
            }
            x = end;
        }
    }
    if (symbol.rects.size() > mdux::medui::maxIconRects) {
        return refuse(0, bitmapRejected, std::format("the symbol needs {} rectangles, past the limit of {}", symbol.rects.size(), mdux::medui::maxIconRects));
    }
    const auto column = [&](std::size_t x) {
        return std::ranges::any_of(rows, [x](std::string_view row) {
            return row[x] == '#';
        });
    };
    if (rows.front().find('#') == std::string_view::npos || rows.back().find('#') == std::string_view::npos || !column(0) || !column(symbol.width - 1U)) {
        return refuse(0, bitmapRejected, "the ink must reach all four edges: the node's rectangle is the symbol's, and margins are layout's");
    }
    return symbol;
}

std::optional<BakeOutputs> run(const Recipe&                 recipe,
                               std::string_view              recipePath,
                               std::span<const std::byte>    recipeBytes,
                               const std::filesystem::path&  root,
                               std::vector<cli::Diagnostic>& diagnostics) {
    mdux::icon::IconPackage           package;
    std::vector<evidence::FileRecord> inputs;
    package.header.id = recipe.id;
    for (const RecipeSymbol& entry : recipe.symbols) {
        const auto bytes = readFile(root / entry.source);
        if (!bytes.has_value()) {
            report(diagnostics, entry.source, 0, sourceUnreadable, "cannot read the symbol's source");
            return std::nullopt;
        }
        auto symbol = rasterSymbol({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, entry.source, diagnostics);
        if (!symbol.has_value()) {
            return std::nullopt;
        }
        symbol->id          = entry.id;
        symbol->directional = entry.directional;
        symbol->licence     = entry.licence;
        symbol->origin      = entry.origin;
        inputs.push_back(fileRecord(entry.source, *bytes));
        package.symbols.push_back(std::move(*symbol));
    }
    std::ranges::sort(package.symbols, [](const mdux::icon::Symbol& a, const mdux::icon::Symbol& b) {
        return std::tie(a.id, a.width, a.height) < std::tie(b.id, b.width, b.height);
    });
    auto packageJson = package.write();
    if (!packageJson.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               packageInvalid,
               std::string{"icon package is invalid: "} + std::string{mdux::icon::describe(packageJson.error())});
        return std::nullopt;
    }
    BakeOutputs outputs{.packageJson = std::move(*packageJson), .reportJson = {}, .packageId = recipe.id};

    std::ranges::sort(inputs, {}, &evidence::FileRecord::path);
    evidence::BakeReport bakeReport;
    bakeReport.tool        = std::string{toolName};
    bakeReport.toolVersion = MDUX_TOOL_VERSION;
    bakeReport.recipe      = fileRecord(std::string{recipePath}, recipeBytes);
    bakeReport.inputs      = std::move(inputs);
    bakeReport.options     = recipe.toOptions();
    bakeReport.outputs     = {fileRecord("package.json", asBytes(outputs.packageJson))};
    auto reportJson        = bakeReport.write();
    if (!reportJson.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               packageInvalid,
               std::string{"icon report is invalid: "} + std::string{evidence::describe(reportJson.error())});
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

}  // namespace mdux::tools::iconbake
