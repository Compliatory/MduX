// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/vectors
// Role: BDD scenarios proving each reference-vector file is valid against its JSON Schema.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// LLM: The schemas under tests/vectors/schemas are what a sibling port validates its own copy against; keep them
//      in step with the writers of the three vector files, and keep additionalProperties false so a typo fails.
//
// Each suite that consumes a vector file checks the numbers; this one checks the file's *shape* with
// `mdux.tools.schema`, the validator MduX already runs the shared contract's documents through, so
// a malformed vector fails here and not as a confusing mismatch inside a geometry test.

import std;
import speclab;
import mdux.evidence.json;
import mdux.tools.schema;

#include "../framework/SpecLabBridge.hpp"
#include "VectorFile.hpp"

namespace {

namespace vec = mdux::test::vectors;

[[nodiscard]] mdux::evidence::json::Value schemaFor(std::string_view name) {
    return vec::load(std::format("schemas/{}.schema.json", name));
}

}  // namespace

const mdux::spec::Register everyVectorFileIsValidAgainstItsSchema{
    "Every reference-vector file is valid against its schema, and the schema refuses a corrupted file",
    "evidence-unit",
    [] {
        return speclab::Test("vectors-schema")
            .Given("the three vector files under tests/vectors and their schemas", [] {})
            .When("each file is validated, and then one value of each is deliberately broken", [] {})
            .Then("the intact file has no violation and the broken one has at least one",
                  [] {
                      mdux::spec::Checks checks;
                      for (const std::string_view name : {"draw-tessellation", "container-layout", "line-breaking"}) {
                          const auto schema = schemaFor(name);
                          checks.expect(mdux::tools::schema::checkSchema(schema).empty(), std::format("{}: the schema is inside the validator's subset", name));
                          const auto file       = vec::load(std::format("{}.json", name));
                          const auto violations = mdux::tools::schema::validate(file, schema);
                          checks.expect(violations.empty(), std::format("{}: valid ({})", name, violations.empty() ? "no violation" : violations.front()));

                          // The schema subset has no `oneOf`, so "exactly one outcome" is held here: a case that
                          // carried both a refusal and an expected result would let the reader ignore the second.
                          for (const auto& entry : vec::member(file, "cases").elements()) {
                              const auto has = [&entry](std::string_view key) { return entry.find(key) != nullptr; };
                              const bool refusal = has("refused") || has("diagnostics");
                              const bool result  = has("vertices") || has("indices") || has("cost") || has("nodes") || has("expectedLines");
                              checks.expect(refusal != result, std::format("{}: case '{}' states exactly one outcome", name, vec::text(vec::member(entry, "id"))));
                          }

                          // A schema that accepted anything would pass the line above for the wrong reason.
                          checks.expect(!vec::member(file, "cases").elements().empty(), std::format("{}: has cases", name));
                          mdux::evidence::json::Value mutated = mdux::evidence::json::Value::emptyObject();
                          (void)mutated.set("schemaVersion", mdux::evidence::json::Value::integer(1));
                          (void)mutated.set("description", mdux::evidence::json::Value::string("x"));
                          (void)mutated.set("cases", mdux::evidence::json::Value::array({mdux::evidence::json::Value::string("not a case")}));
                          checks.expect(!mdux::tools::schema::validate(mutated, schema).empty(), std::format("{}: a case that is not an object is refused", name));
                          mdux::evidence::json::Value noCases = mdux::evidence::json::Value::emptyObject();
                          (void)noCases.set("schemaVersion", mdux::evidence::json::Value::integer(1));
                          checks.expect(!mdux::tools::schema::validate(noCases, schema).empty(), std::format("{}: a file with no cases is refused", name));
                      }
                      checks.raise();
                  })
            .Execute();
    }};
