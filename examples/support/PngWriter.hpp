// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — examples/support
// Role: Writes a rendered frame as a PNG, for a person to look at (#516).
// Zone: example | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (examples zone)
// LLM: Nothing reads these images back and nothing is verified from them. Do not use this to produce evidence.
//
// `mdux.tools.verify.diff` has a stored-block encoder, which is enough for the one image of a failing run.
// A gallery writes a hundred and eighty frames, so this one compresses runs: each row is delta filtered
// (PNG filter 1), which turns a flat area into zeros, and the stream is one fixed-Huffman deflate block
// (RFC 1951 §3.2.6) whose only matches are repeats of the byte before.
//
// ## Include order
//
// After `import std;` and `import mdux.core.units;`.

#pragma once

namespace mdux::examples {

namespace png_detail {

/// Deflate's bit stream: values least significant bit first, Huffman codes most significant first.
class Bits {
public:
    void value(std::uint32_t bits, int count) {
        for (int index = 0; index < count; ++index) {
            current_ |= ((bits >> index) & 1U) << used_;
            if (++used_ == 8) {
                flush();
            }
        }
    }
    void code(std::uint32_t bits, int count) {
        for (int index = count - 1; index >= 0; --index) {
            value((bits >> index) & 1U, 1);
        }
    }
    /// The fixed literal/length code of `symbol` (0 to 287).
    void symbol(std::uint32_t symbol) {
        if (symbol < 144) {
            code(0x30U + symbol, 8);
        } else if (symbol < 256) {
            code(0x190U + symbol - 144U, 9);
        } else if (symbol < 280) {
            code(symbol - 256U, 7);
        } else {
            code(0xC0U + symbol - 280U, 8);
        }
    }
    /// A repeat of the previous byte, `length` times (3 to 258).
    void repeat(std::uint32_t length) {
        static constexpr std::array<std::uint16_t, 29> base{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                            31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr std::array<std::uint8_t, 29>  extra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        std::size_t                                    index = base.size() - 1;
        while (base[index] > length) {
            --index;
        }
        symbol(257U + static_cast<std::uint32_t>(index));
        value(length - base[index], extra[index]);
        code(0, 5);  // distance code 0: one byte back
    }
    [[nodiscard]] std::vector<std::uint8_t> finish() {
        if (used_ != 0) {
            flush();
        }
        return std::move(bytes_);
    }

private:
    void flush() {
        bytes_.push_back(static_cast<std::uint8_t>(current_));
        current_ = 0;
        used_    = 0;
    }
    std::vector<std::uint8_t> bytes_;
    std::uint32_t             current_{0};
    int                       used_{0};
};

[[nodiscard]] inline std::uint32_t crc32(std::span<const std::uint8_t> bytes) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

inline void bigEndian(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

inline void chunk(std::vector<std::uint8_t>& out, std::string_view type, std::span<const std::uint8_t> data) {
    bigEndian(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    bigEndian(out, crc32(std::span{out}.subspan(start)));
}

}  // namespace png_detail

/// `pixels` (row by row, `width * height` of them) as an RGBA8 PNG at `path`. False if it could not be written.
[[nodiscard]] inline bool
writePng(const std::filesystem::path& path, std::span<const mdux::core::ColorRgba8> pixels, std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || pixels.size() != std::size_t{width} * height) {
        return false;
    }
    std::vector<std::uint8_t> filtered;
    filtered.reserve((std::size_t{width} * 4 + 1) * height);
    for (std::uint32_t row = 0; row < height; ++row) {
        filtered.push_back(1);  // filter: Sub
        std::array<std::uint8_t, 4> left{};
        for (std::uint32_t column = 0; column < width; ++column) {
            const mdux::core::ColorRgba8      pixel = pixels[std::size_t{row} * width + column];
            const std::array<std::uint8_t, 4> now{pixel.r, pixel.g, pixel.b, pixel.a};
            for (std::size_t channel = 0; channel < 4; ++channel) {
                filtered.push_back(static_cast<std::uint8_t>(now[channel] - left[channel]));
            }
            left = now;
        }
    }

    png_detail::Bits bits;
    bits.value(1, 1);  // final block
    bits.value(1, 2);  // fixed Huffman codes
    for (std::size_t at = 0; at < filtered.size();) {
        std::size_t run = 0;
        while (at > 0 && run < 258 && at + run < filtered.size() && filtered[at + run] == filtered[at - 1]) {
            ++run;
        }
        if (run >= 3) {
            bits.repeat(static_cast<std::uint32_t>(run));
            at += run;
        } else {
            bits.symbol(filtered[at]);
            ++at;
        }
    }
    bits.symbol(256);  // end of block

    std::uint32_t low  = 1;
    std::uint32_t high = 0;
    for (const std::uint8_t byte : filtered) {
        low  = (low + byte) % 65521U;
        high = (high + low) % 65521U;
    }
    std::vector<std::uint8_t> zlib{0x78, 0x01};
    const auto                deflated = bits.finish();
    zlib.insert(zlib.end(), deflated.begin(), deflated.end());
    png_detail::bigEndian(zlib, (high << 16) | low);

    std::vector<std::uint8_t> header;
    png_detail::bigEndian(header, width);
    png_detail::bigEndian(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0});  // 8 bits, RGBA, deflate, no interlace

    std::vector<std::uint8_t> file{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png_detail::chunk(file, "IHDR", header);
    png_detail::chunk(file, "IDAT", zlib);
    png_detail::chunk(file, "IEND", {});

    std::ofstream out{path, std::ios::binary};
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    return out.good();
}

}  // namespace mdux::examples
