// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — recipes/image/body-map
// Role: Deterministic source-asset generator for body-map.qoi, the demonstration picture of the RegionSelector (#549).
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Not a CMake target: rerun by hand, then rebake with mdux-imagebake and commit body-map.qoi. It is a front view:
//      the patient's right is on the viewer's left, which the letters R and L in the corners state. The regions of
//      recipes/screen/region-panel are written against these rectangles, so move both together.
//
// A schematic figure, not an anatomical reference; nothing about it has had clinical review.
//
// This is authoring support, not part of any CMake target. Re-run explicitly when the picture changes;
// mdux-imagebake only decodes and validates the resulting QOI file.

#include <array>
#include <cstdint>
#include <fstream>
#include <string_view>
#include <vector>

namespace {

struct Pixel {
    std::uint8_t   r;
    std::uint8_t   g;
    std::uint8_t   b;
    std::uint8_t   a;
    constexpr bool operator==(const Pixel&) const = default;
};

constexpr std::uint32_t width  = 320;
constexpr std::uint32_t height = 256;
constexpr Pixel         background{209, 214, 219, 255};
constexpr Pixel         figure{122, 134, 150, 255};
constexpr Pixel         ink{26, 31, 41, 255};

[[nodiscard]] bool within(std::uint32_t x, std::uint32_t y, std::uint32_t left, std::uint32_t top, std::uint32_t across, std::uint32_t down) {
    return x >= left && x < left + across && y >= top && y < top + down;
}

[[nodiscard]] Pixel pixelAt(std::uint32_t x, std::uint32_t y) {
    // The letters, five by seven cells of four pixels: R at the viewer's left, L at the viewer's right.
    constexpr std::array<std::string_view, 7> letterR{"XXXX.", "X...X", "X...X", "XXXX.", "X.X..", "X..X.", "X...X"};
    constexpr std::array<std::string_view, 7> letterL{"X....", "X....", "X....", "X....", "X....", "X....", "XXXXX"};
    if (within(x, y, 16, 12, 20, 28) && letterR[(y - 12) / 4][(x - 16) / 4] == 'X')
        return ink;
    if (within(x, y, 284, 12, 20, 28) && letterL[(y - 12) / 4][(x - 284) / 4] == 'X')
        return ink;

    const std::int32_t dx = static_cast<std::int32_t>(x) - 160;
    const std::int32_t dy = static_cast<std::int32_t>(y) - 32;
    const bool         head  = dx * dx + dy * dy <= 24 * 24;
    const bool         torso = within(x, y, 112, 60, 96, 168);
    const bool         arms  = within(x, y, 68, 64, 32, 148) || within(x, y, 220, 64, 32, 148);
    const bool         legs  = within(x, y, 120, 232, 32, 24) || within(x, y, 168, 232, 32, 24);
    return head || torso || arms || legs ? figure : background;
}

void appendBe32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value >> 24));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

void flushRun(std::vector<std::uint8_t>& bytes, std::uint8_t& run) {
    if (run != 0) {
        bytes.push_back(static_cast<std::uint8_t>(0xc0u | (run - 1u)));
        run = 0;
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    std::vector<std::uint8_t> bytes{'q', 'o', 'i', 'f'};
    appendBe32(bytes, width);
    appendBe32(bytes, height);
    bytes.push_back(4);  // RGBA
    bytes.push_back(0);  // sRGB with linear alpha

    Pixel        previous{0, 0, 0, 255};
    std::uint8_t run = 0;
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const Pixel current = pixelAt(x, y);
            if (current == previous) {
                ++run;
                if (run == 62)
                    flushRun(bytes, run);
                continue;
            }
            flushRun(bytes, run);
            bytes.push_back(0xfe);  // QOI_OP_RGB; alpha is always opaque
            bytes.push_back(current.r);
            bytes.push_back(current.g);
            bytes.push_back(current.b);
            previous = current;
        }
    }
    flushRun(bytes, run);
    constexpr std::array<std::uint8_t, 8> end{0, 0, 0, 0, 0, 0, 0, 1};
    bytes.insert(bytes.end(), end.begin(), end.end());

    std::ofstream output{argv[1], std::ios::binary | std::ios::trunc};
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return output ? 0 : 1;
}
