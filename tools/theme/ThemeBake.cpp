// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — mdux.tools.themebake
// Role: Implementation of the host-only theme baker.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/theme/ThemeBakeTests.cpp and docs/recipes/theme.schema.json first. The recipe lists colours under
//      their bare names; the baker, not the author, owns the `Theme.Colors.` prefix and the canonical order.

module;

module mdux.tools.themebake;

import std;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.theme.schema;
import mdux.tools.cli;
import mdux.tools.toml;

namespace mdux::tools::themebake {

namespace evidence = mdux::evidence;
namespace json     = mdux::evidence::json;
namespace cli      = mdux::tools::cli;
namespace toml     = mdux::tools::toml;

namespace {

constexpr std::string_view recipeUnparsed      = "THB001";
constexpr std::string_view recipeMissingMember = "THB002";
constexpr std::string_view colourMalformed     = "THB003";
constexpr std::string_view colourUnknown       = "THB004";
constexpr std::string_view colourMissing       = "THB005";
constexpr std::string_view packageInvalid      = "THB006";
constexpr std::string_view outputUnwritable    = "THB007";
constexpr std::string_view artifactMissing     = "THB008";
constexpr std::string_view artifactDiffers     = "THB009";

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

[[nodiscard]] std::optional<std::uint8_t> hexByte(std::string_view pair) noexcept {
    std::uint32_t value = 0;
    for (const char character : pair) {
        value <<= 4;
        if (character >= '0' && character <= '9') {
            value |= static_cast<std::uint32_t>(character - '0');
        } else if (character >= 'A' && character <= 'F') {
            value |= static_cast<std::uint32_t>(character - 'A' + 10);
        } else if (character >= 'a' && character <= 'f') {
            value |= static_cast<std::uint32_t>(character - 'a' + 10);
        } else {
            return std::nullopt;
        }
    }
    return static_cast<std::uint8_t>(value);
}

/// `#RRGGBB` (opaque) or `#RRGGBBAA`. Nothing else: no names, no `rgb()`, no shorthand a reviewer
/// would have to expand in their head.
[[nodiscard]] std::optional<std::array<std::uint8_t, 4>> parseColour(std::string_view text) noexcept {
    if (!text.starts_with('#') || (text.size() != 7 && text.size() != 9)) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 4> out{0, 0, 0, 255};
    const std::size_t           channels = (text.size() - 1) / 2;
    for (std::size_t channel = 0; channel < channels; ++channel) {
        const auto byte = hexByte(text.substr(1 + channel * 2, 2));
        if (!byte.has_value()) {
            return std::nullopt;
        }
        out[channel] = *byte;
    }
    return out;
}

[[nodiscard]] std::string formatColour(const std::array<std::uint8_t, 4>& rgba) {
    return std::format("#{:02X}{:02X}{:02X}{:02X}", rgba[0], rgba[1], rgba[2], rgba[3]);
}

}  // namespace

json::Value Recipe::toOptions() const {
    // Every default expanded, in the governed order: a recipe that wrote its colours in another
    // order bakes the same options, and a reviewer reads one shape.
    json::Value colourObject = json::Value::emptyObject();
    for (const RecipeColor& colour : colors) {
        static_cast<void>(colourObject.set(colour.name, json::Value::string(formatColour(colour.rgba8))));
    }
    json::Value options = json::Value::emptyObject();
    static_cast<void>(options.set("colors", std::move(colourObject)));
    static_cast<void>(options.set("id", json::Value::string(id)));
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
    const toml::Table* colours = document.table("colors");
    if (package == nullptr || colours == nullptr) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeMissingMember,
               "recipe needs a [package] and a [colors] table",
               "Add id under [package] and one entry per governed colour token under [colors].");
        return std::nullopt;
    }
    Recipe recipe;
    try {
        recipe.id = package->require("id").asString();
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember, error.what(), "[package] needs a string member 'id'.");
        return std::nullopt;
    }
    if (!mdux::medui::isThemeId(recipe.id)) {
        report(diagnostics,
               std::string{recipePath},
               package->line(),
               recipeMissingMember,
               "the theme id is not a lowercase slug",
               "Use letters a-z, digits and '-', starting with a letter or digit.");
        return std::nullopt;
    }

    // Walk the recipe's entries and refuse each name the vocabulary does not define, then walk the
    // vocabulary and refuse each token the recipe left out. Two passes so an unknown name is reported
    // as itself rather than as the absence of the name it was probably a misspelling of.
    bool ok = true;
    for (const auto& [name, value] : colours->entries()) {
        const std::string token = std::string{mdux::medui::colorTokenPrefix} + name;
        const bool        known = std::ranges::any_of(mdux::medui::themeColors, [&](const mdux::medui::ThemeColor& entry) {
            return entry.token == token;
        });
        if (!known) {
            report(diagnostics,
                   std::string{recipePath},
                   value.line(),
                   colourUnknown,
                   std::format("'{}' is not a governed colour token", token),
                   "See themeTokens in docs/medui/grammar.json for the set.");
            ok = false;
        }
    }
    for (const mdux::medui::ThemeColor& entry : mdux::medui::themeColors) {
        const std::string  name{entry.token.substr(mdux::medui::colorTokenPrefix.size())};
        const toml::Value* value = colours->find(name);
        if (value == nullptr) {
            report(diagnostics,
                   std::string{recipePath},
                   colours->line(),
                   colourMissing,
                   std::format("the theme leaves '{}' undefined", entry.token),
                   "A theme defines every governed colour token; nothing is completed from the default palette.");
            ok = false;
            continue;
        }
        std::optional<std::array<std::uint8_t, 4>> parsed;
        try {
            parsed = parseColour(value->asString());
        } catch (const toml::TomlError& error) {
            report(diagnostics,
                   std::string{recipePath},
                   error.line(),
                   colourMalformed,
                   error.what(),
                   "Write the colour as a string, \"#RRGGBB\" or \"#RRGGBBAA\".");
            ok = false;
            continue;
        }
        if (!parsed.has_value()) {
            report(diagnostics,
                   std::string{recipePath},
                   value->line(),
                   colourMalformed,
                   std::format("'{}' is not #RRGGBB or #RRGGBBAA", name),
                   "Hexadecimal digits only; no names, no shorthand.");
            ok = false;
            continue;
        }
        if ((*parsed)[3] != 255) {
            report(diagnostics,
                   std::string{recipePath},
                   value->line(),
                   colourMalformed,
                   std::format("'{}' is not opaque; its alpha is {}", name, (*parsed)[3]),
                   "A theme colour is opaque: faces, ink and the ground are drawn opaque (ADR-032). Write \"#RRGGBB\" or \"#RRGGBBFF\".");
            ok = false;
            continue;
        }
        recipe.colors.push_back(RecipeColor{.name = name, .rgba8 = *parsed});
    }
    if (!ok) {
        return std::nullopt;
    }
    return recipe;
}

std::optional<BakeOutputs>
run(const Recipe& recipe, std::string_view recipePath, std::span<const std::byte> recipeBytes, std::vector<cli::Diagnostic>& diagnostics) {
    mdux::theme::ThemePackage package;
    package.header.id = recipe.id;
    for (const mdux::medui::ThemeColor& entry : mdux::medui::themeColors) {
        const std::string name{entry.token.substr(mdux::medui::colorTokenPrefix.size())};
        const auto        found = std::ranges::find(recipe.colors, name, &RecipeColor::name);
        if (found == recipe.colors.end()) {
            report(diagnostics, std::string{recipePath}, 0, colourMissing, std::format("the theme leaves '{}' undefined", entry.token));
            return std::nullopt;
        }
        package.colors.push_back(mdux::theme::ThemeColorEntry{.token = std::string{entry.token}, .rgba8 = found->rgba8});
    }
    auto packageJson = package.write();
    if (!packageJson.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               packageInvalid,
               std::string{"theme package is invalid: "} + std::string{mdux::theme::describe(packageJson.error())});
        return std::nullopt;
    }
    BakeOutputs outputs{.packageJson = std::move(*packageJson), .reportJson = {}, .packageId = recipe.id};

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
               packageInvalid,
               std::string{"theme report is invalid: "} + std::string{evidence::describe(reportJson.error())});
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

}  // namespace mdux::tools::themebake
