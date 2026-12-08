// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.mark
// Role: Host-only encoder and decoder of the QR and Code 128 marks a screen may carry.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-048 Machine-readable marks from build-time encoding
// LLM: Read ADR-048 first. decodeQr/decodeBarcode read pixels only and must never take the encoder's geometry or
//      matrix as input, or the round trip stops being evidence. No governed target may link this module.

module;

export module mdux.tools.mark;

import std;

export namespace mdux::tools::mark {

/// The largest QR version this repository encodes (57 x 57 modules).
inline constexpr int maxQrVersion = 10;
/// The most data characters one barcode carries.
inline constexpr std::size_t maxBarcodeData = 48;
/// The quiet zone of a QR symbol, in modules, on every side.
inline constexpr int qrQuietModules = 4;
/// The quiet zone of a Code 128 symbol, in modules, on the left and the right.
inline constexpr int barcodeQuietModules = 10;

enum class Correction : std::uint8_t {
    L,
    M,
    Q,
    H,
};

/// A module grid, row major, 1 where a module is dark. It carries no quiet zone.
struct Grid {
    int                       columns{0};
    int                       rows{0};
    std::vector<std::uint8_t> dark{};

    [[nodiscard]] bool at(int x, int y) const {
        return dark[static_cast<std::size_t>(y) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(x)] != 0;
    }
};

/**
 * @brief Encodes printable ASCII as a QR symbol, byte mode, in the smallest version that holds it.
 * @return The grid, or why the payload cannot be carried.
 */
[[nodiscard]] std::expected<Grid, std::string> encodeQr(std::string_view payload, Correction correction);

/// Encodes printable ASCII as a Code 128 symbol (code sets B and C). The grid has one row.
[[nodiscard]] std::expected<Grid, std::string> encodeCode128(std::string_view payload);

/**
 * @brief Encodes a GS1 element string, written `(AI)data(AI)data`, as a GS1-128 symbol.
 *
 * Predefined-length elements have their length checked, and the SSCC, GTIN and GLN check digits are
 * verified. Whether an application identifier exists, and what its data means, is not checked.
 */
[[nodiscard]] std::expected<Grid, std::string> encodeGs1(std::string_view payload);

/// The characters a reader of the GS1-128 symbol for `payload` reports, FNC1 separators as U+001D.
[[nodiscard]] std::expected<std::string, std::string> gs1Data(std::string_view payload);

/// A picture of a node as a reader sees it: row major, 1 where a pixel is dark.
struct Picture {
    int                       width{0};
    int                       height{0};
    std::vector<std::uint8_t> dark{};

    [[nodiscard]] bool at(int x, int y) const {
        return dark[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] != 0;
    }
};

struct DecodedQr {
    std::string text{};
    Correction  correction{Correction::L};
    int         version{0};
    int         modulePixels{0};
};

struct DecodedBarcode {
    std::string text{};  ///< FNC1 separators as U+001D, the leading one dropped
    bool        gs1{false};
    int         modulePixels{0};
};

/// Locates and reads one upright QR symbol in a picture. Refuses a damaged symbol: nothing is corrected.
[[nodiscard]] std::expected<DecodedQr, std::string> decodeQr(const Picture& picture);

/// Locates and reads one upright Code 128 symbol in a picture.
[[nodiscard]] std::expected<DecodedBarcode, std::string> decodeBarcode(const Picture& picture);

/// Reed-Solomon error correction codewords over GF(256), polynomial 0x11D; exported for its test.
[[nodiscard]] std::vector<std::uint8_t> reedSolomon(std::span<const std::uint8_t> data, int eccCount);

/// The 107 Code 128 symbol patterns as bar and space widths, in value order; exported for its test.
[[nodiscard]] std::span<const std::string_view> code128Patterns();

/// The 15 format-information bits of a correction level and mask pattern; exported for its test.
[[nodiscard]] std::uint32_t formatBits(Correction correction, int mask);

}  // namespace mdux::tools::mark
