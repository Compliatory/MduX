// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — tests/governance
// Role: Assembles the committed interaction-pattern records into one ComplianceProgram and validates it (ADR-057).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-057 Lifecycle records per interaction pattern
// LLM: The register holds records, not a program: the safety class and the unrecorded outcomes are supplied here only
//      so that validate() can run. Neither is a claim about MduX; do not copy them into the records.

import std;
import mdux.core.result;
import mdux.evidence.json;
import mdux.governance;
import mdux.test;

#include "../framework/MduXTest.hpp"

using namespace mdux::governance;
namespace json = mdux::evidence::json;

namespace {

[[nodiscard]] std::string readText(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    REQUIRE_MESSAGE(stream.good(), "cannot open " + path.string());
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

/// Appends one record per element of `document[key]`, using the record type's own reader.
template <typename Record>
void readInto(const json::Value& document, std::string_view key, std::vector<Record>& out, const std::string& file) {
    const json::Value* member = document.find(key);
    REQUIRE_MESSAGE(member != nullptr && member->kind() == json::Value::Kind::Array, file + ": missing " + std::string(key));
    for (const json::Value& element : member->elements()) {
        auto record = Record::fromJson(element);
        REQUIRE_MESSAGE(record.has_value(), file + ": a record under " + std::string(key) + " does not parse");
        out.push_back(std::move(*record));
    }
}

[[nodiscard]] std::vector<std::filesystem::path> recordFiles() {
    const std::filesystem::path directory = std::filesystem::path(MDUX_TEST_SOURCE_ROOT) / "software_development_file/records";
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    REQUIRE(!files.empty());
    return files;
}

[[nodiscard]] ComplianceProgram registeredProgram() {

    // validate() needs a declared class; the register declares none, so the most demanding one is used here.
    ComplianceProgram program{.safetyClass = SafetyClass::C};
    for (const auto& file : recordFiles()) {
        const std::string name = file.filename().string();
        const auto document = json::parse(readText(file));
        REQUIRE_MESSAGE(document.has_value(), name + ": not canonical-subset JSON");
        readInto(*document, "requirements", program.requirements, name);
        readInto(*document, "hazards", program.hazards, name);
        readInto(*document, "verification_cases", program.verificationCases, name);
    }
    return program;
}

}  // namespace

TEST_CASE("the committed interaction-pattern records form a valid ComplianceProgram", "[governance][records]") {
    const ComplianceProgram program = registeredProgram();
    const auto outcome = program.validate();
    std::string failures;
    if (!outcome.has_value()) {
        for (const ValidationFailure& failure : outcome.error()) {
            failures += std::format("\n{}: {} {}", failure.subject, describe(failure.code), failure.detail);
        }
    }
    CHECK_MESSAGE(outcome.has_value(), "the register does not validate:" + failures);
    CHECK(!program.hazards.empty());
}

TEST_CASE("an open hazard of the register is not also a controlled one", "[governance][records]") {
    std::set<std::string, std::less<>> identifiers;
    for (const Hazard& hazard : registeredProgram().hazards) {
        identifiers.insert(hazard.id);
    }
    // Open hazards stay outside the ComplianceProgram, whose Hazard type requires a control.
    std::size_t open = 0;
    for (const auto& file : recordFiles()) {
        const auto document = json::parse(readText(file));
        REQUIRE(document.has_value());
        const json::Value* member = document->find("open_hazards");
        REQUIRE_MESSAGE(member != nullptr && member->kind() == json::Value::Kind::Array,
                        file.filename().string() + ": missing open_hazards");
        for (const json::Value& element : member->elements()) {
            const json::Value* id = element.find("id");
            REQUIRE(id != nullptr);
            const auto text = id->asString();
            REQUIRE(text.has_value());
            CHECK_MESSAGE(identifiers.insert(std::string(*text)).second,
                          std::string(*text) + " is both controlled and open, or listed twice");
            ++open;
        }
    }
    CHECK(open > 0);
}

TEST_CASE("the register claims no verification outcome", "[governance][records]") {
    for (const VerificationCase& verification : registeredProgram().verificationCases) {
        CHECK_MESSAGE(!verification.passed, verification.id + " claims a pass the CI run is the record of");
    }
}
