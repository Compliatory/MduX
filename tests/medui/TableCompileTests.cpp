// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling the paged table and list (#492): every refusal and what a package carries.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-047 Paged tables and lists with per-cell data quality
// LLM: Each diagnostic of #492 has a case here; add one when a rule is added.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.document;
import mdux.tools.medui.parser;
import mdux.tools.medui.compile;
import mdux.tools.medui.package;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;
namespace ms  = mdux::medui;
using speclab::core::Assertions;

constexpr std::string_view probeSource = "tests/medui/virtual/TableProbe.medui";
constexpr std::string_view probeRecipe = "tests/medui/virtual/table-probe.toml";

[[nodiscard]] std::string screenOf(std::string_view node) {
    return std::format("Screen TableProbe {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 480px, 300px;\n    {}\n}}\n", node);
}

constexpr std::string_view headers = "columns: [t(\"STR-TB-TYPE\"), t(\"STR-TB-VALUE\"), t(\"STR-TB-STATE\")];";
constexpr std::string_view cells   = "column_kinds: [Text, Numeric, State];";
constexpr std::string_view lists   = "texts: [t(\"STR-TB-A\"), t(\"STR-TB-B\")]; templates: [\"COUNT\"]; states: [t(\"STR-TB-ON\"), t(\"STR-TB-OFF\")];";
constexpr std::string_view paging  = "max_rows: 10; rows_per_page: 4;";

[[nodiscard]] std::string table(std::string_view columns = headers,
                                std::string_view columnKinds = cells,
                                std::string_view vocabulary = lists,
                                std::string_view rows = paging,
                                int width = 400,
                                int height = 152) {
    return screenOf(std::format("Table {{ id: t; width: {}px; height: {}px; source: \"S\"; {} {} {} {} color: Theme.Colors.TopbarBackground; }}",
                                width,
                                height,
                                columns,
                                columnKinds,
                                vocabulary,
                                rows));
}

[[nodiscard]] std::string list(std::string_view item, std::string_view vocabulary, std::string_view rows = "max_rows: 6; rows_per_page: 4;") {
    return screenOf(std::format("List {{ id: t; width: 200px; height: 128px; source: \"S\"; {} {} {} color: Theme.Colors.TopbarBackground; }}", item, vocabulary, rows));
}

[[nodiscard]] std::string recipe(std::uint32_t vertices) {
    return std::format(
        "[package]\nid = \"table-probe\"\nsource = \"{}\"\nsurfaceWidth = 480\nsurfaceHeight = 300\n\n"
        "[viewing]\ndistanceMillimetres = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[touch]\nprofile = \"standard\"\n\n[budget]\nmaxVertices = {}\nmaxIndices = 24576\nmaxCommands = 4096\n\n"
        "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n"
        "[numericTemplates]\nnames = [\"COUNT\", \"LONG\"]\nrenderings = [\"###\", \"##########\"]\n\n"
        "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/table-panel-en-us/package.json\", "
        "\"generated/text/table-panel-fr-fr/package.json\", \"generated/text/table-panel-ru-ru/package.json\", "
        "\"generated/text/table-panel-vi-vn/package.json\"]\n",
        probeSource,
        vertices);
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool coded(std::string_view code) const {
        return std::ranges::any_of(diagnostics, [&](const cli::Diagnostic& diagnostic) { return diagnostic.code == code; });
    }
    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] Compiled compile(const std::string& source, std::uint32_t vertices = 16384) {
    Compiled          result;
    const std::string recipeText = recipe(vertices);
    const auto        parsed     = md::parseRecipe(recipeText, probeRecipe, result.diagnostics);
    Assertions::require(parsed.has_value(), "the probe recipe parses");
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(probeSource)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs =
        md::run(*parsed, probeRecipe, std::as_bytes(std::span{recipeText}), std::filesystem::path{MDUX_REPO_ROOT}, result.diagnostics, nullptr, reader);
    return result;
}

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, Body body) {
    return speclab::Test(std::string{name})
        .Given("a screen with a table or a list", [] {})
        .When("it is compiled", [] {})
        .Then("the table rules hold",
              [body] {
                  mdux::spec::Checks checks;
                  body(checks);
                  checks.raise();
              })
        .Execute();
}

const mdux::spec::Register refusals{
    "Each table rule is refused with its diagnostic",
    "evidence-unit",
    [] {
        return scenario("medui-table-refusals", [](mdux::spec::Checks& checks) {
            std::string seven = "columns: [";
            std::string sevenKinds = "column_kinds: [";
            for (int index = 0; index < 7; ++index) {
                seven += std::format("{}t(\"STR-TB-TYPE\")", index == 0 ? "" : ", ");
                sevenKinds += index == 0 ? "Numeric" : ", Numeric";
            }
            const std::vector<std::tuple<std::string_view, std::string_view, std::string>> cases{
                {"two kinds for three columns", "MDUX-X005", table(headers, "column_kinds: [Text, State];")},
                {"seven columns", "MDUX-X013", table(seven + "];", sevenKinds + "];", "templates: [\"COUNT\"];")},
                {"max_rows past the limit", "MDUX-X013", table(headers, cells, lists, "max_rows: 65; rows_per_page: 4;")},
                {"a page past the limit", "MDUX-X013", table(headers, cells, lists, "max_rows: 64; rows_per_page: 13;")},
                {"more rows a page than rows", "MDUX-X007", table(headers, cells, lists, "max_rows: 3; rows_per_page: 4;")},
                {"an unknown cell kind", "MEDUI-E034", table(headers, "column_kinds: [Text, Image, State];")},
                {"an unknown item kind", "MEDUI-E034", list("item_kind: Image;", "texts: [t(\"STR-TB-A\")];")},
                {"no states for a State column", "MDUX-X009", table(headers, cells, "texts: [t(\"STR-TB-A\")]; templates: [\"COUNT\"];")},
                {"no template for a Numeric column", "MDUX-X009", table(headers, cells, "texts: [t(\"STR-TB-A\")]; states: [t(\"STR-TB-ON\")];")},
                {"states nothing shows", "MDUX-X005", list("item_kind: Text;", "texts: [t(\"STR-TB-A\")]; states: [t(\"STR-TB-ON\")];")},
                {"two templates for one Numeric column", "MDUX-X005",
                 table(headers, cells, "texts: [t(\"STR-TB-A\")]; templates: [\"COUNT\", \"LONG\"]; states: [t(\"STR-TB-ON\")];")},
                {"an unknown template", "MEDUI-E035", list("item_kind: Numeric;", "templates: [\"NOPE\"];")},
                {"a word named twice", "MDUX-X006", list("item_kind: Text;", "texts: [t(\"STR-TB-A\"), t(\"STR-TB-A\")];")},
                {"two states drawing the same word", "MDUX-X006", list("item_kind: State;", "states: [t(\"STR-TB-A\"), t(\"STR-TB-A\")];")},
                {"a node too narrow for its columns", "MEDUI-E051", table(headers, cells, lists, paging, 200)},
                {"a node too short for its rows", "MEDUI-E051", table(headers, cells, lists, paging, 400, 100)},
                {"a word wider than its cell", "MEDUI-E050", table(headers, cells, lists, paging, 220)},
                {"a number wider than its cell", "MEDUI-E050",
                 table(headers, "column_kinds: [Numeric, Numeric, Numeric];", "templates: [\"LONG\", \"LONG\", \"LONG\"];", paging, 220)},
                {"a missing max_rows", "MEDUI-E012", table(headers, cells, lists, "rows_per_page: 4;")},
            };
            for (const auto& [what, code, source] : cases) {
                const Compiled result = compile(source);
                checks.expect(!result.outputs.has_value() && result.coded(code), std::format("{}: expected {}, got {}", what, code, result.first()));
            }
        });
    }};

const mdux::spec::Register budgeted{
    "A budget that cannot hold a full page is refused",
    "evidence-unit",
    [] {
        return scenario("medui-table-budget", [](mdux::spec::Checks& checks) {
            const Compiled result = compile(table(), 64);
            checks.expect(!result.outputs.has_value() && result.coded("MDUX-X038"), "the full page is held to the declared budget: " + result.first());
        });
    }};

const mdux::spec::Register compiled{
    "A compiled table and list carry their columns and words, and read back as written",
    "evidence-unit",
    [] {
        return scenario("medui-table-package", [](mdux::spec::Checks& checks) {
            const Compiled result = compile(table());
            Assertions::require(result.outputs.has_value(), "the table compiles: {}", result.first());
            const auto read = md::readPackage(result.outputs->packageJson, "package.json");
            Assertions::require(read.ok(), "the package reads back");
            const ms::ScreenPackage package = read.document.package();
            const auto*             spec    = std::get_if<ms::TableSpec>(&package.nodes.front().payload);
            Assertions::require(spec != nullptr, "the node is a table");
            checks.expect(spec->kind == ms::TableKind::Table && spec->maxRows == 10 && spec->rowsPerPage == 4, "its bounds");
            checks.expect(spec->columnKeys.size() == 3 && spec->columnKinds.size() == 3 && spec->columnKinds[1] == ms::CellKind::Numeric, "its columns");
            checks.expect(spec->textKeys.size() == 2 && spec->stateKeys.size() == 2 && spec->templateIds.size() == 1, "its closed lists");
            checks.expect(spec->templatePatterns.size() == 1 && spec->templatePatterns[0] == "###", "the recipe's rendering is compiled in");

            const Compiled listed = compile(list("item_kind: State;", "states: [t(\"STR-TB-ON\"), t(\"STR-TB-OFF\")];"));
            Assertions::require(listed.outputs.has_value(), "the list compiles: {}", listed.first());
            const auto again = md::readPackage(listed.outputs->packageJson, "package.json");
            Assertions::require(again.ok(), "the list package reads back");
            const ms::ScreenPackage one  = again.document.package();
            const auto*             item = std::get_if<ms::TableSpec>(&one.nodes.front().payload);
            Assertions::require(item != nullptr, "the node is a list");
            checks.expect(item->kind == ms::TableKind::List && item->columnKeys.empty() && item->columnKinds.size() == 1, "one column, no header");
        });
    }};

}  // namespace
