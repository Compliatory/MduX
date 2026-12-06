// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/vectors
// Role: Test-only reader of the implementation-neutral reference vectors under tests/vectors.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone)
// LLM: The vector files are the comparison surface for sibling ports (#424); a suite reads them here and keeps no
//      copy of the numbers. This header is test code on purpose - no governed module gains a JSON reader.
//
// Include after `import std;`, `import speclab;` and `import mdux.evidence.json;`, and with
// `MDUX_REPO_ROOT` defined by the including target.

#pragma once

namespace mdux::test::vectors {

namespace json = mdux::evidence::json;

[[noreturn]] inline void fail(const std::string& message, std::source_location where = std::source_location::current()) {
    speclab::core::Assertions::fail(message, where);
}

/// The reference vectors, parsed. A missing file or a malformed one is a hard failure: a suite
/// that silently found nothing to compare would pass the very drift these files exist to catch.
[[nodiscard]] inline json::Value load(std::string_view name) {
    const std::filesystem::path path = std::filesystem::path{MDUX_REPO_ROOT} / "tests" / "vectors" / std::string{name};
    std::ifstream               in{path, std::ios::binary};
    if (!in) {
        fail(std::format("could not open {}", path.generic_string()));
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string text = buffer.str();
    auto              parsed = json::parse(text);
    if (!parsed.has_value()) {
        fail(std::format("{} is not valid canonical JSON: {}", name, json::describe(parsed.error().code)));
    }
    return std::move(*parsed);
}

[[nodiscard]] inline const json::Value& member(const json::Value& object, std::string_view key) {
    const json::Value* found = object.find(key);
    if (found == nullptr) {
        fail(std::format("a vector is missing '{}'", key));
    }
    return *found;
}

[[nodiscard]] inline std::string text(const json::Value& value) {
    auto string = value.asString();
    if (!string.has_value()) {
        fail("a vector member was not a string");
    }
    return std::string{*string};
}

[[nodiscard]] inline std::int64_t integer(const json::Value& value) {
    auto number = value.asInt();
    if (!number.has_value()) {
        fail("a vector member was not an integer");
    }
    return *number;
}

/// An IEEE-754 binary32 given as eight lower-case hex digits of its bit pattern, so no decimal
/// round trip is involved on either side of a comparison.
[[nodiscard]] inline float f32(const json::Value& value) {
    const std::string digits = text(value);
    if (digits.size() != 8) {
        fail(std::format("'{}' is not eight hex digits", digits));
    }
    std::uint32_t bits = 0;
    for (const char c : digits) {
        const int nibble = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (nibble < 0) {
            fail(std::format("'{}' is not lower-case hex", digits));
        }
        bits = (bits << 4) | static_cast<std::uint32_t>(nibble);
    }
    return std::bit_cast<float>(bits);
}

[[nodiscard]] inline std::string hex(float value) {
    return std::format("{:08x}", std::bit_cast<std::uint32_t>(value));
}

}  // namespace mdux::test::vectors
