// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: Reference vectors and refusals for the host-side QR and Code 128 codec (issue #493).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-048 Machine-readable marks from build-time encoding
// LLM: The vectors here are published figures, not output of this codec; never regenerate one from the encoder.
//      A round trip alone would not catch a mistake the encoder and decoder share.

import std;
import speclab;
import mdux.tools.mark;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace mk = mdux::tools::mark;

// The picture of a grid as a screen draws it: `pixels` per module, with `quiet` light modules around.
[[nodiscard]] mk::Picture pictureOf(const mk::Grid& grid, int pixels, int quiet, int barHeight = 0) {
    const bool  linear = grid.rows == 1;
    mk::Picture picture;
    picture.width  = (grid.columns + 2 * quiet) * pixels;
    picture.height = linear ? barHeight : (grid.rows + 2 * quiet) * pixels;
    picture.dark.assign(static_cast<std::size_t>(picture.width) * static_cast<std::size_t>(picture.height), 0);
    for (int y = 0; y < picture.height; ++y) {
        const int row = linear ? 0 : y / pixels - quiet;
        for (int x = 0; x < picture.width; ++x) {
            const int column = x / pixels - quiet;
            if (row >= 0 && row < grid.rows && column >= 0 && column < grid.columns && grid.at(column, row)) {
                picture.dark[static_cast<std::size_t>(y * picture.width + x)] = 1;
            }
        }
    }
    return picture;
}

[[nodiscard]] std::string printableText(std::size_t length) {
    std::string text;
    for (std::size_t i = 0; i < length; ++i) {
        text.push_back(static_cast<char>(' ' + (i * 7 + 3) % 95));
    }
    return text;
}

}  // namespace

const mdux::spec::Register markCodecReferenceFigures{
    "The mark codec agrees with published figures for QR and Code 128 (#493)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-mark-reference-figures")
            .Given("figures published for the two symbologies", [] {})
            .When("the codec computes the same quantities", [] {})
            .Then("they are equal", [] {
                mdux::spec::Checks checks;

                const std::array<std::uint8_t, 16> numeric{0x10, 0x20, 0x0C, 0x56, 0x61, 0x80, 0xEC, 0x11, 0xEC, 0x11, 0xEC, 0x11, 0xEC, 0x11, 0xEC, 0x11};
                checks.expect(mk::reedSolomon(numeric, 10) == std::vector<std::uint8_t>{0xA5, 0x24, 0xD4, 0xC1, 0xED, 0x36, 0xC7, 0x87, 0x2C, 0x55},
                              "the error correction codewords of the 1-M worked example for 01234567");
                const std::array<std::uint8_t, 16> words{32, 91, 11, 120, 209, 114, 220, 77, 67, 64, 236, 17, 236, 17, 236, 17};
                checks.expect(mk::reedSolomon(words, 10) == std::vector<std::uint8_t>{196, 35, 39, 119, 235, 215, 231, 226, 93, 23},
                              "and of the 1-M example for HELLO WORLD");
                checks.expect(mk::formatBits(mk::Correction::M, 5) == 0b100000011001110U && mk::formatBits(mk::Correction::M, 0) == 0b101010000010010U
                                  && mk::formatBits(mk::Correction::L, 0) == 0b111011111000100U,
                              "the published format information strings");

                // Byte-mode capacities of versions 1 to 10, which depend on every block table entry.
                const std::array<std::array<std::size_t, 10>, 4> capacity{{{17, 32, 53, 78, 106, 134, 154, 192, 230, 271},
                                                                           {14, 26, 42, 62, 84, 106, 122, 152, 180, 213},
                                                                           {11, 20, 32, 46, 60, 74, 86, 108, 130, 151},
                                                                           {7, 14, 24, 34, 44, 58, 64, 84, 98, 119}}};
                for (std::size_t level = 0; level < capacity.size(); ++level) {
                    for (std::size_t version = 0; version < capacity[level].size(); ++version) {
                        const auto correction = static_cast<mk::Correction>(level);
                        const auto full       = mk::encodeQr(printableText(capacity[level][version]), correction);
                        checks.expect(full.has_value() && full->columns == 17 + 4 * static_cast<int>(version + 1),
                                      std::format("level {} version {} holds its published capacity", level, version + 1));
                        const auto over = mk::encodeQr(printableText(capacity[level][version] + 1), correction);
                        checks.expect(version + 1 == 10 ? !over.has_value() : over.has_value() && over->columns == 21 + 4 * static_cast<int>(version + 1),
                                      std::format("level {} version {} holds no more", level, version + 1));
                    }
                }

                // Every Code 128 pattern is eleven modules (the stop thirteen), its bars even, and its own.
                const auto patterns = mk::code128Patterns();
                checks.expect(patterns.size() == 107, "107 symbol values");
                std::set<std::string_view> distinct;
                for (std::size_t value = 0; value < patterns.size(); ++value) {
                    int total = 0;
                    int bars  = 0;
                    for (std::size_t i = 0; i < patterns[value].size(); ++i) {
                        const int width = patterns[value][i] - '0';
                        total += width;
                        bars += i % 2 == 0 && i < 6 ? width : 0;
                    }
                    checks.expect(total == (value == 106 ? 13 : 11) && bars % 2 == 0, std::format("pattern {} has the symbology's parity", value));
                    distinct.insert(patterns[value]);
                }
                checks.expect(distinct.size() == patterns.size(), "no two values share a pattern");

                // Start B, PJJ123C: the check symbol is 55.
                const auto symbol = mk::encodeCode128("PJJ123C");
                speclab::core::Assertions::require(symbol.has_value(), "encodes");
                std::string widths;
                int         run = 1;
                for (int x = 1; x <= symbol->columns; ++x) {
                    if (x < symbol->columns && symbol->at(x, 0) == symbol->at(x - 1, 0)) {
                        ++run;
                        continue;
                    }
                    widths.push_back(static_cast<char>('0' + run));
                    run = 1;
                }
                checks.expect(widths.starts_with(patterns[104]) && widths.substr(widths.size() - 13, 6) == patterns[55] && widths.ends_with(patterns[106]),
                              "start B, check symbol 55 and the stop pattern");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register markCodecRoundTrips{
    "Every version, level and printable character reads back from its picture, and damage is refused (#493)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-mark-round-trip")
            .Given("payloads spanning the versions, levels and code sets", [] {})
            .When("each is encoded, pictured and decoded", [] {})
            .Then("the decoder reads the payload, and refuses an altered or crowded picture", [] {
                mdux::spec::Checks checks;
                for (const auto correction : {mk::Correction::L, mk::Correction::M, mk::Correction::Q, mk::Correction::H}) {
                    for (std::size_t length = 1; length <= 110; length += 7) {
                        const std::string payload = printableText(length);
                        const auto        grid    = mk::encodeQr(payload, correction);
                        speclab::core::Assertions::require(grid.has_value(), "encodes");
                        const auto read = mk::decodeQr(pictureOf(*grid, 2, 4));
                        checks.expect(read.has_value() && read->text == payload && read->correction == correction && read->modulePixels == 2,
                                      std::format("{} characters at level {} read back", length, static_cast<int>(correction)));
                    }
                }
                const std::string all = printableText(95);
                for (std::size_t at = 0; at < all.size(); at += 40) {
                    const std::string payload = all.substr(at, 40);
                    const auto        grid    = mk::encodeCode128(payload);
                    speclab::core::Assertions::require(grid.has_value(), "encodes");
                    const auto read = mk::decodeBarcode(pictureOf(*grid, 1, 10, 8));
                    checks.expect(read.has_value() && read->text == payload && !read->gs1, "a barcode reads back");
                }
                for (const std::string_view payload : {"12", "123", "1234", "A123456", "A1234567B", "000123456789"}) {
                    const auto grid = mk::encodeCode128(payload);
                    speclab::core::Assertions::require(grid.has_value(), "encodes");
                    const auto read = mk::decodeBarcode(pictureOf(*grid, 3, 10, 8));
                    checks.expect(read.has_value() && read->text == payload, std::format("{} reads back through code set C", payload));
                }

                const std::string_view gs1 = "(01)09506000134352(10)ABC123(17)261231";
                const auto             grid = mk::encodeGs1(gs1);
                speclab::core::Assertions::require(grid.has_value(), "the element string encodes");
                const auto read = mk::decodeBarcode(pictureOf(*grid, 2, 10, 8));
                checks.expect(read.has_value() && read->gs1 && read->text == std::string{"010950600013435210ABC123"} + '\x1D' + "17261231",
                              "with FNC1 after the variable-length element only");
                checks.expect(read.has_value() && mk::gs1Data(gs1) == std::expected<std::string, std::string>{read->text}, "and gs1Data() says the same");

                // Every module of the grid matters, the remainder cells of versions 2 and 7 included.
                for (const std::size_t length : {4, 20, 100}) {
                    const auto probe = mk::encodeQr(printableText(length), mk::Correction::M);
                    speclab::core::Assertions::require(probe.has_value(), "encodes");
                    std::size_t accepted = 0;
                    for (int y = 0; y < probe->rows; ++y) {
                        for (int x = 0; x < probe->columns; ++x) {
                            mk::Picture picture = pictureOf(*probe, 1, 4);
                            picture.dark[static_cast<std::size_t>((4 + y) * picture.width + 4 + x)] ^= 1U;
                            accepted += mk::decodeQr(picture).has_value() ? 1U : 0U;
                        }
                    }
                    checks.expect(accepted == 0, std::format("{} of the single-module faults of a {}-module symbol read", accepted, probe->columns));
                }

                const auto symbol = mk::encodeQr("MDUX", mk::Correction::M);
                speclab::core::Assertions::require(symbol.has_value(), "encodes");
                mk::Picture damaged = pictureOf(*symbol, 1, 4);
                damaged.dark[static_cast<std::size_t>((4 + 20) * damaged.width + 4 + 20)] ^= 1U;
                checks.expect(!mk::decodeQr(damaged).has_value(), "one flipped data module is refused, not corrected");
                checks.expect(!mk::decodeQr(pictureOf(*symbol, 1, 3)).has_value(), "so is a three-module quiet zone");
                const auto bars = mk::encodeCode128("MDUX");
                speclab::core::Assertions::require(bars.has_value(), "encodes");
                checks.expect(!mk::decodeBarcode(pictureOf(*bars, 1, 9, 8)).has_value(), "and a nine-module quiet zone on a barcode");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register markCodecRefusals{
    "A payload a symbology cannot carry is refused with its reason (#493)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-mark-refusals")
            .Given("payloads each wrong in one way", [] {})
            .When("each is encoded", [] {})
            .Then("none yields a grid", [] {
                mdux::spec::Checks checks;
                checks.expect(!mk::encodeQr("", mk::Correction::L).has_value(), "an empty QR payload");
                checks.expect(!mk::encodeQr("caf\xC3\xA9", mk::Correction::L).has_value(), "a QR payload outside printable ASCII");
                checks.expect(!mk::encodeQr(printableText(272), mk::Correction::L).has_value(), "a QR payload past version 10");
                checks.expect(!mk::encodeCode128("").has_value() && !mk::encodeCode128("a\tb").has_value(), "an empty or control-character barcode");
                checks.expect(!mk::encodeCode128(printableText(49)).has_value(), "a barcode past its data limit");
                for (const std::string_view payload : {"",
                                                       "0109506000134352",
                                                       "(01)09506000134353",
                                                       "(01)0950600013435",
                                                       "(1)123",
                                                       "(10)",
                                                       "(10)A B",
                                                       "(310)000001",
                                                       "(10)ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGHIJKLMNOPQRSTUVW"}) {
                    checks.expect(!mk::encodeGs1(payload).has_value(), std::format("GS1 payload '{}'", payload));
                }
                checks.raise();
            })
            .Execute();
    }};
