// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-07
//
// MduX — tests/conformance
// Role: The pinned `conformance/contracts` consumer-manifest cases, run against MduX's validator.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// LLM: Feeds the pinned consumer-manifest cases to validateConsumerManifest(), the same validator gating MduX's own
//      manifest. Keep one validator; a test-local copy would let medui-conformance.toml drift from the contract.
//
// `schemas/consumer-manifest.schema.json` is the parsed shape of a consumer's
// `medui-conformance.toml`. Every `conformance/contracts` case whose `schema` is `consumer-manifest`
// carries a `document` and a `valid` flag; MduX's `validateConsumerManifest()` - the same one that
// gates MduX's own manifest - must accept exactly the documents the contract marks valid. This is
// what keeps the `profiles` key MduX now writes honest against the contract that defines it.
//
// The manifest MduX itself ships is validated by `CorpusFixture::manifest()`, exercised by every
// other conformance scenario; this file adds the corpus's adversarial documents.

import std;
import speclab;
import mdux.evidence.json;
import mdux.tools.schema;
import mdux.tools.toml;

#include "../framework/SpecLabBridge.hpp"
#include "../conformance/CorpusFixture.hpp"

namespace {

namespace json = mdux::evidence::json;
namespace toml = mdux::tools::toml;
using namespace mdux::conformance;

/// Runs one `medui-conformance.toml`-shaped string through the same path `manifest()` uses.
[[nodiscard]] std::optional<std::string> validateManifestText(std::string_view text) {
    const toml::Document document = toml::parse(text);
    return validateConsumerManifest(consumerManifestView(document, "<fixture>"));
}

/// Every backticked identifier of one table cell (`[A-Za-z0-9_-]+` between backticks).
[[nodiscard]] std::vector<std::string> backticked(std::string_view cell) {
    std::vector<std::string> values;
    for (std::size_t at = cell.find('`'); at != std::string_view::npos; at = cell.find('`', at + 1)) {
        const std::size_t close = cell.find('`', at + 1);
        if (close == std::string_view::npos) {
            break;
        }
        values.emplace_back(cell.substr(at + 1, close - at - 1));
        at = close;
    }
    return values;
}

[[nodiscard]] std::vector<std::string_view> cellsOf(std::string_view row) {
    std::vector<std::string_view> cells;
    row.remove_prefix(row.starts_with('|') ? 1 : 0);
    while (!row.empty()) {
        const std::size_t bar  = row.find('|');
        std::string_view  cell = row.substr(0, bar);
        cells.push_back(cell);
        if (bar == std::string_view::npos) {
            break;
        }
        row.remove_prefix(bar + 1);
    }
    return cells;
}

/// The dictionary entries `spec/component-model.md` defines, spelled as a `local_extensions` entry
/// (MEDUI-DEC-010): a component, `Component.field`, `Component.field=Member`. The compiled background
/// kind and the grammar's own names are reserved, so they count as defined.
[[nodiscard]] std::set<std::string> definedEntries(const std::filesystem::path& checkout) {
    std::set<std::string> entries{"Panel", "Screen", "Screen.layout", "Screen.surface", "Vertical", "Horizontal",
                                  "Vertical.spacing", "Vertical.padding", "Horizontal.spacing", "Horizontal.padding"};
    std::istringstream    lines{readFile(checkout / "spec" / "component-model.md")};
    enum class Table { None, Construct, Closed } table = Table::None;
    std::string              field;
    std::vector<std::string> owners;
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with("| Construct |")) {
            table = Table::Construct;
            continue;
        }
        if (line.starts_with("| Field | Component | Members |")) {
            table = Table::Closed;
            continue;
        }
        if (!line.starts_with('|')) {
            table = Table::None;
            continue;
        }
        if (line.starts_with("|---") || table == Table::None) {
            continue;
        }
        const std::vector<std::string_view> cells = cellsOf(line);
        if (table == Table::Construct && cells.size() >= 3) {
            const std::vector<std::string> component = backticked(cells[0]);
            if (component.size() != 1) {
                continue;
            }
            entries.insert(component.front());
            for (std::size_t column = 1; column < 3; ++column) {
                for (const std::string& name : backticked(cells[column])) {
                    entries.insert(std::format("{}.{}", component.front(), name));
                }
            }
        } else if (table == Table::Closed && cells.size() >= 3) {
            if (const std::vector<std::string> named = backticked(cells[0]); !named.empty()) {
                field = named.front();
            }
            if (std::vector<std::string> named = backticked(cells[1]); !named.empty()) {
                owners = std::move(named);
            }
            const std::vector<std::string> member = backticked(cells[2]);
            if (!member.empty()) {
                for (const std::string& owner : owners) {
                    entries.insert(std::format("{}.{}={}", owner, field, member.front()));
                }
            }
        }
    }
    return entries;
}

/// The decisions of the pinned checkout, `MEDUI-DEC-NNN`, from the file names under `decisions/`.
[[nodiscard]] std::set<std::string> decisionIds(const std::filesystem::path& checkout) {
    std::set<std::string> ids;
    for (const auto& entry : std::filesystem::directory_iterator{checkout / "decisions"}) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("MEDUI-DEC-") && name.size() >= 13) {
            ids.insert(name.substr(0, 13));
        }
    }
    return ids;
}

/// MEDUI-DEC-010's rules on declared local extensions that a schema cannot state: an entry must not
/// shadow one the pin defines, extend a reserved or grammar name, or add a member to an open field;
/// an entry is declared once; a decision proposal must be one of the pinned checkout's.
[[nodiscard]] std::vector<std::string> extensionProblems(const json::Value&           document,
                                                         const std::set<std::string>& defined,
                                                         const std::set<std::string>& decisions) {
    std::vector<std::string> problems;
    const json::Value* const list = document.find("local_extensions");
    if (list == nullptr) {
        return problems;
    }
    // Real field names a pinned case refuses on one component (MEDUI-DEC-015).
    const std::set<std::string> refused{"Button.on_press", "CriticalButton.source", "Row.requirement"};
    std::set<std::string>       declared;
    std::vector<std::string>    entries;
    for (const json::Value& extension : list->elements()) {
        entries.emplace_back(extension.find("entry")->asString().value_or(""));
        declared.insert(entries.back());
    }
    if (declared.size() != entries.size()) {
        problems.emplace_back("a local extension entry is declared twice");
    }
    for (const std::string& entry : entries) {
        const std::string component = entry.substr(0, entry.find('.'));
        const bool        dotted    = entry.contains('.');
        if (refused.contains(entry)) {
            problems.push_back(std::format("local extension '{}' is refused by a pinned case", entry));
        } else if (defined.contains(entry)) {
            problems.push_back(std::format("local extension '{}' is defined by the contract", entry));
        } else if (dotted && (component == "Panel" || component == "Screen" || component == "Vertical" || component == "Horizontal")) {
            problems.push_back(std::format("local extension '{}' extends a reserved or grammar name", entry));
        } else if (const std::size_t equal = entry.find('='); equal != std::string::npos) {
            const std::string field = entry.substr(0, equal);
            const bool        closed = std::ranges::any_of(defined, [&](const std::string& name) { return name.starts_with(field + "="); });
            if (!closed && !declared.contains(field) && !declared.contains(component)) {
                problems.push_back(std::format("local extension '{}' adds a member to a field that is not a closed set", entry));
            }
        }
    }
    for (const json::Value& extension : list->elements()) {
        const std::string proposal{extension.find("proposal")->asString().value_or("")};
        if (proposal.starts_with("MEDUI-DEC-") && !decisions.contains(proposal)) {
            problems.push_back(std::format("local extension proposal {} is not a decision of this commit", proposal));
        }
    }
    return problems;
}

const mdux::spec::Register manifestContractCases{
    "MduX's consumer-manifest validator agrees with every pinned contract case",
    "conformance",
    [] {
        return speclab::Test("medui-consumer-manifest-contract")
            .Given("the conformance/contracts consumer-manifest cases in the pinned checkout", [] {})
            .When("each document is run through validateConsumerManifest()", [] {})
            .Then("acceptance matches the case's `valid` flag",
                  [] {
                      mdux::spec::Checks checks;

                      const std::optional<std::filesystem::path> root = corpusRootOrSkip(checks);
                      if (!root) {
                          checks.raise();
                          return;
                      }
                      checks.expect(checkoutRevision(*root) == manifest().commit,
                                    "the checkout is at the revision medui-conformance.toml pins");

                      // The consumer-manifest schema is embedded (so `manifest()` needs no checkout);
                      // this is the guard that it has not drifted from the file the contract ships.
                      checks.expect(jsonEqual(consumerManifestSchema(), pinnedSchema(*root, "consumer-manifest")),
                                    "the embedded consumer-manifest schema equals schemas/consumer-manifest.schema.json");

                      const std::filesystem::path directory = *root / "conformance" / "contracts";
                      if (!std::filesystem::is_directory(directory)) {
                          checks.expect(false, "the pinned checkout has a conformance/contracts/ directory");
                          checks.raise();
                          return;
                      }

                      std::vector<std::filesystem::path> paths;
                      for (const auto& entry : std::filesystem::directory_iterator{directory}) {
                          if (entry.is_regular_file() && entry.path().extension() == ".json") {
                              paths.push_back(entry.path());
                          }
                      }
                      std::ranges::sort(paths);

                      const std::set<std::string> defined   = definedEntries(*root);
                      const std::set<std::string> decisions = decisionIds(*root);

                      // MduX's own declarations answer to the same rules as the contract's cases.
                      const std::filesystem::path own      = std::filesystem::path{MDUX_REPO_ROOT} / "medui-conformance.toml";
                      const json::Value           declared = consumerManifestView(toml::parse(readFile(own)), own.generic_string());
                      checks.expect(declared.find("local_extensions") != nullptr, "medui-conformance.toml declares its local extensions");
                      for (const std::string& problem : extensionProblems(declared, defined, decisions)) {
                          checks.expect(false, "medui-conformance.toml: " + problem);
                      }

                      std::size_t manifestCases = 0;
                      for (const std::filesystem::path& path : paths) {
                          const CorpusDocument read = readCorpusDocument(path);
                          if (read.realValued) {
                              // A theme document carries real-valued colours; it is outside the schema this suite validates.
                              checks.expect(read.owner != "consumer-manifest",
                                            std::format("{} is a consumer-manifest document with real-valued members, which this suite cannot read",
                                                        path.filename().string()));
                              continue;
                          }
                          if (!read.value) {
                              checks.expect(false, read.parseError);
                              continue;
                          }
                          const json::Value* const document = &*read.value;
                          if (requireString(*document, "schema", path) != "consumer-manifest") {
                              continue;
                          }
                          ++manifestCases;

                          const bool                       expectedValid = requireBool(*document, "valid", path);
                          const json::Value&               candidate     = member(*document, "document", path);
                          std::optional<std::string>       error         = validateConsumerManifest(candidate);
                          if (!error) {
                              // What the schema cannot state: MEDUI-DEC-010's rules over the declared extensions.
                              if (const std::vector<std::string> problems = extensionProblems(candidate, defined, decisions); !problems.empty()) {
                                  error = problems.front();
                              }
                          }
                          checks.expect(error.has_value() != expectedValid,
                                        std::format("{}: contract says valid={}, validator {}{}",
                                                    path.filename().string(),
                                                    expectedValid,
                                                    error ? "rejected: " : "accepted",
                                                    error.value_or(std::string{})));
                      }

                      checks.expect(manifestCases == 35,
                                    std::format("all 35 pinned consumer-manifest cases ran, saw {}", manifestCases));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register manifestValidatorRejectsBrokenClaims{
    "The manifest validator rejects a malformed medui-conformance.toml",
    "conformance",
    [] {
        return speclab::Test("medui-consumer-manifest-negative")
            .Given("medui-conformance.toml strings with one broken field each", [] {})
            .When("each is run through the validator that gates MduX's real manifest", [] {})
            .Then("every one is rejected, and the good baseline is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      constexpr std::string_view good =
                          "repository = \"https://github.com/Compliatory/MedUI\"\n"
                          "commit = \"9a57f6462b6f8dbdf1f0b8b4519674f1c6235dbb\"\n"
                          "capabilities = [\"syntax\"]\n"
                          "positions = \"full\"\n";
                      checks.expect(!validateManifestText(good).has_value(), "the well-formed baseline is accepted");
                      const auto profiles   = [&](std::string_view list) { return std::format("{}profiles = [{}]\n", good, list); };
                      const auto extensions = [&](std::string_view list) { return std::format("{}local_extensions = [{}]\n", good, list); };
                      constexpr std::string_view rendered = "{ id = \"MEDUI-PROFILE-RENDERED\", version = 1 }";
                      constexpr std::string_view gauge = "{ entry = \"Gauge\", proposal = \"https://github.com/Compliatory/MedUI/issues/99\" }";
                      checks.expect(!validateManifestText(profiles(rendered)).has_value(), "a profile claim is accepted");
                      checks.expect(!validateManifestText(extensions(gauge)).has_value(), "a declared extension is accepted");

                      const std::array<std::pair<std::string_view, std::string>, 13> broken{{
                          {"an unknown key", std::string{good} + "profile = [\"MEDUI-PROFILE-RENDERED\"]\n"},
                          {"an empty profiles array", profiles("")},
                          {"an unknown profile id", profiles("{ id = \"MEDUI-PROFILE-BOGUS\", version = 1 }")},
                          {"a duplicated profile", profiles(std::format("{}, {}", rendered, rendered))},
                          {"a profile id without its version", profiles("\"MEDUI-PROFILE-RENDERED\"")},
                          {"a profile of another version", profiles("{ id = \"MEDUI-PROFILE-RENDERED\", version = 2 }")},
                          {"an empty local_extensions array", extensions("")},
                          {"an extension without a proposal", extensions("{ entry = \"Gauge\" }")},
                          {"an extension proposed in another repository",
                           extensions("{ entry = \"Gauge\", proposal = \"https://github.com/Compliatory/MduX/issues/99\" }")},
                          {"an extension in the contract's namespace",
                           extensions("{ entry = \"MEDUI-E099\", proposal = \"https://github.com/Compliatory/MedUI/issues/99\" }")},
                          {"an extension under a reserved unknown name",
                           extensions("{ entry = \"ZzGauge\", proposal = \"https://github.com/Compliatory/MedUI/issues/99\" }")},
                          {"a table the contract does not define", std::string{good} + "[profiles]\n"},
                          {"a short commit",
                           "repository = \"https://github.com/Compliatory/MedUI\"\ncommit = \"abc123\"\ncapabilities = [\"syntax\"]\npositions = \"full\"\n"},
                      }};
                      for (const auto& [label, text] : broken) {
                          const std::optional<std::string> error = validateManifestText(text);
                          checks.expect(error.has_value(), std::format("{} is rejected", label));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
