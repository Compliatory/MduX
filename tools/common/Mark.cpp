// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — mdux.tools.mark
// Role: QR and Code 128 encoding, and the pixel-only decoders that check a rendered mark.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-048 Machine-readable marks from build-time encoding
// LLM: The tables below are checked by the reference vectors in tests/medui/MarkCodecTests.cpp and by committed
//      grids; a changed entry changes committed screens. Keep the decoder strict: it corrects nothing.

module;

module mdux.tools.mark;

import std;

namespace mdux::tools::mark {

namespace {

using Bytes = std::vector<std::uint8_t>;

// Per version 1..10, in the order L, M, Q, H.
constexpr std::array<std::array<int, 10>, 4> eccPerBlock{{{7, 10, 15, 20, 26, 18, 20, 24, 30, 18},
                                                          {10, 16, 26, 18, 24, 16, 18, 22, 22, 26},
                                                          {13, 22, 18, 26, 18, 24, 18, 22, 20, 24},
                                                          {17, 28, 22, 16, 22, 28, 26, 26, 24, 28}}};
constexpr std::array<std::array<int, 10>, 4> blockCount{{{1, 1, 1, 1, 1, 2, 2, 2, 2, 4},
                                                         {1, 1, 1, 2, 2, 4, 4, 4, 5, 5},
                                                         {1, 1, 2, 2, 4, 4, 6, 6, 8, 8},
                                                         {1, 1, 2, 4, 4, 4, 5, 6, 8, 8}}};

[[nodiscard]] constexpr std::size_t levelIndex(Correction correction) {
    return static_cast<std::size_t>(correction);
}

[[nodiscard]] constexpr int totalCodewords(int version) {
    int modules = (16 * version + 128) * version + 64;
    if (version >= 2) {
        const int alignments = version / 7 + 2;
        modules -= (25 * alignments - 10) * alignments - 55;
        if (version >= 7) {
            modules -= 36;
        }
    }
    return modules / 8;
}

[[nodiscard]] constexpr int dataCodewords(int version, Correction correction) {
    const auto v = static_cast<std::size_t>(version - 1);
    return totalCodewords(version) - eccPerBlock[levelIndex(correction)][v] * blockCount[levelIndex(correction)][v];
}

[[nodiscard]] std::uint8_t multiply(std::uint8_t left, std::uint8_t right) {
    unsigned product = 0;
    for (int bit = 7; bit >= 0; --bit) {
        product = (product << 1U) ^ ((product >> 7U) * 0x11DU);
        product ^= ((static_cast<unsigned>(right) >> static_cast<unsigned>(bit)) & 1U) * static_cast<unsigned>(left);
    }
    return static_cast<std::uint8_t>(product);
}

// The grid being built, with the cells data must not touch.
struct Matrix {
    int   size{0};
    Bytes dark{};
    Bytes reserved{};

    explicit Matrix(int version)
        : size{17 + 4 * version},
          dark(static_cast<std::size_t>(size) * static_cast<std::size_t>(size)),
          reserved(dark.size()) {}

    [[nodiscard]] std::size_t index(int x, int y) const {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x);
    }
    void set(int x, int y, bool value) {
        dark[index(x, y)]     = value ? 1 : 0;
        reserved[index(x, y)] = 1;
    }
};

[[nodiscard]] std::vector<int> alignmentPositions(int version) {
    if (version == 1) {
        return {};
    }
    const int last = 17 + 4 * version - 7;
    if (version < 7) {
        return {6, last};
    }
    return {6, (6 + last) / 2, last};
}

[[nodiscard]] std::uint32_t versionBits(int version) {
    std::uint32_t remainder = static_cast<std::uint32_t>(version);
    for (int step = 0; step < 12; ++step) {
        remainder = (remainder << 1U) ^ ((remainder >> 11U) * 0x1F25U);
    }
    return (static_cast<std::uint32_t>(version) << 12U) | remainder;
}

// The two places of format bit `bit`, for a grid of `size`.
[[nodiscard]] std::array<std::pair<int, int>, 2> formatCells(int bit, int size) {
    std::pair<int, int> first{};
    if (bit < 6) {
        first = {8, bit};
    } else if (bit < 8) {
        first = {8, bit + 1};
    } else if (bit == 8) {
        first = {7, 8};
    } else {
        first = {14 - bit, 8};
    }
    const std::pair<int, int> second = bit < 8 ? std::pair<int, int>{size - 1 - bit, 8} : std::pair<int, int>{8, size - 15 + bit};
    return {first, second};
}

void drawFunctionPatterns(Matrix& matrix, int version) {
    const int size = matrix.size;
    for (int i = 0; i < size; ++i) {
        matrix.set(6, i, i % 2 == 0);
        matrix.set(i, 6, i % 2 == 0);
    }
    const std::array<std::pair<int, int>, 3> finders{{{3, 3}, {size - 4, 3}, {3, size - 4}}};
    for (const auto& [cx, cy] : finders) {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int x = cx + dx;
                const int y = cy + dy;
                if (x < 0 || x >= size || y < 0 || y >= size) {
                    continue;
                }
                const int ring = std::max(std::abs(dx), std::abs(dy));
                matrix.set(x, y, ring != 2 && ring != 4);
            }
        }
    }
    const std::vector<int> positions = alignmentPositions(version);
    for (std::size_t row = 0; row < positions.size(); ++row) {
        for (std::size_t column = 0; column < positions.size(); ++column) {
            const std::size_t last = positions.size() - 1;
            if ((row == 0 && column == 0) || (row == 0 && column == last) || (row == last && column == 0)) {
                continue;
            }
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    matrix.set(positions[column] + dx, positions[row] + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
                }
            }
        }
    }
    for (int bit = 0; bit < 15; ++bit) {
        for (const auto& [x, y] : formatCells(bit, size)) {
            matrix.set(x, y, false);
        }
    }
    matrix.set(8, size - 8, true);
    if (version >= 7) {
        const std::uint32_t bits = versionBits(version);
        for (int i = 0; i < 18; ++i) {
            const bool value = ((bits >> static_cast<unsigned>(i)) & 1U) != 0U;
            matrix.set(size - 11 + i % 3, i / 3, value);
            matrix.set(i / 3, size - 11 + i % 3, value);
        }
    }
}

// The data cells in the order the codeword bits fill them.
[[nodiscard]] std::vector<std::pair<int, int>> dataCells(const Matrix& matrix) {
    std::vector<std::pair<int, int>> cells;
    for (int right = matrix.size - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;
        }
        const bool upward = ((right + 1) & 2) == 0;
        for (int step = 0; step < matrix.size; ++step) {
            const int y = upward ? matrix.size - 1 - step : step;
            for (const int x : {right, right - 1}) {
                if (matrix.reserved[matrix.index(x, y)] == 0) {
                    cells.emplace_back(x, y);
                }
            }
        }
    }
    return cells;
}

[[nodiscard]] bool masked(int mask, int x, int y) {
    switch (mask) {
        case 0:
            return (x + y) % 2 == 0;
        case 1:
            return y % 2 == 0;
        case 2:
            return x % 3 == 0;
        case 3:
            return (x + y) % 3 == 0;
        case 4:
            return (x / 3 + y / 2) % 2 == 0;
        case 5:
            return x * y % 2 + x * y % 3 == 0;
        case 6:
            return (x * y % 2 + x * y % 3) % 2 == 0;
        default:
            return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

[[nodiscard]] long penalty(const Matrix& matrix) {
    const int size  = matrix.size;
    long      total = 0;
    const auto at   = [&](bool columns, int line, int position) {
        return matrix.dark[columns ? matrix.index(line, position) : matrix.index(position, line)] != 0;
    };
    constexpr std::array<bool, 11> leading{true, false, true, true, true, false, true, false, false, false, false};
    for (const bool columns : {false, true}) {
        for (int line = 0; line < size; ++line) {
            int run = 1;
            for (int position = 1; position <= size; ++position) {
                if (position < size && at(columns, line, position) == at(columns, line, position - 1)) {
                    ++run;
                    continue;
                }
                total += run >= 5 ? run - 2 : 0;
                run = 1;
            }
            for (int start = 0; start + 11 <= size; ++start) {
                bool forward  = true;
                bool backward = true;
                for (int i = 0; i < 11; ++i) {
                    const bool value = at(columns, line, start + i);
                    forward          = forward && value == leading[static_cast<std::size_t>(i)];
                    backward         = backward && value == leading[static_cast<std::size_t>(10 - i)];
                }
                total += (forward ? 40 : 0) + (backward ? 40 : 0);
            }
        }
    }
    long darkCount = 0;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const bool value = matrix.dark[matrix.index(x, y)] != 0;
            darkCount += value ? 1 : 0;
            if (x + 1 < size && y + 1 < size && (matrix.dark[matrix.index(x + 1, y)] != 0) == value && (matrix.dark[matrix.index(x, y + 1)] != 0) == value
                && (matrix.dark[matrix.index(x + 1, y + 1)] != 0) == value) {
                total += 3;
            }
        }
    }
    const long cells = static_cast<long>(size) * size;
    total += std::abs(darkCount * 20 - cells * 10) / cells * 10;
    return total;
}

void applyMask(Matrix& matrix, int mask, Correction correction) {
    for (int y = 0; y < matrix.size; ++y) {
        for (int x = 0; x < matrix.size; ++x) {
            if (matrix.reserved[matrix.index(x, y)] == 0 && masked(mask, x, y)) {
                matrix.dark[matrix.index(x, y)] ^= 1U;
            }
        }
    }
    const std::uint32_t bits = formatBits(correction, mask);
    for (int bit = 0; bit < 15; ++bit) {
        for (const auto& [x, y] : formatCells(bit, matrix.size)) {
            matrix.set(x, y, ((bits >> static_cast<unsigned>(bit)) & 1U) != 0U);
        }
    }
}

[[nodiscard]] bool printable(char c) {
    return c >= ' ' && c <= '~';
}

// ----------------------------------------------------------------------------------------- Code 128

constexpr std::array<std::string_view, 107> patterns{
    "212222", "222122", "222221", "121223", "121322", "131222", "122213", "122312", "132212", "221213", "221312", "231212", "112232", "122132",
    "122231", "113222", "123122", "123221", "223211", "221132", "221231", "213212", "223112", "312131", "311222", "321122", "321221", "312212",
    "322112", "322211", "212123", "212321", "232121", "111323", "131123", "131321", "112313", "132113", "132311", "211313", "231113", "231311",
    "112133", "112331", "132131", "113123", "113321", "133121", "313121", "211331", "231131", "213113", "213311", "213131", "311123", "311321",
    "331121", "312113", "312311", "332111", "314111", "221411", "431111", "111224", "111422", "121124", "121421", "141122", "141221", "112214",
    "112412", "122114", "122411", "142112", "142211", "241211", "221114", "413111", "241112", "134111", "111242", "121142", "121241", "114212",
    "124112", "124211", "411212", "421112", "421211", "212141", "214121", "412121", "111143", "111341", "131141", "114113", "114311", "411113",
    "411311", "113141", "114131", "311141", "411131", "211412", "211214", "211232", "2331112"};

constexpr int  codeC      = 99;
constexpr int  codeB      = 100;
constexpr int  fnc1       = 102;
constexpr int  startB     = 104;
constexpr int  startC     = 105;
constexpr int  stopSymbol = 106;
constexpr char separator  = '\x1D';

[[nodiscard]] std::size_t digitRun(std::string_view text, std::size_t from) {
    std::size_t end = from;
    while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
        ++end;
    }
    return end - from;
}

// `data` is printable ASCII with `separator` standing for FNC1.
[[nodiscard]] Grid code128Symbols(std::string_view data, bool gs1) {
    const std::size_t leading = digitRun(data, 0);
    bool              inC     = leading >= 4 || (leading == data.size() && leading >= 2 && leading % 2 == 0);
    std::vector<int>  values{inC ? startC : startB};
    if (gs1) {
        values.push_back(fnc1);
    }
    std::size_t at = 0;
    while (at < data.size()) {
        if (data[at] == separator) {
            values.push_back(fnc1);
            ++at;
            continue;
        }
        const std::size_t run = digitRun(data, at);
        if (inC) {
            if (run >= 2) {
                values.push_back((data[at] - '0') * 10 + (data[at + 1] - '0'));
                at += 2;
            } else {
                values.push_back(codeB);
                inC = false;
            }
            continue;
        }
        // Worth switching for six digits, or four that end the data; an odd run sends one digit in B first.
        if (run >= 6 || (run >= 4 && at + run == data.size())) {
            if (run % 2 != 0) {
                values.push_back(data[at] - ' ');
                ++at;
            }
            values.push_back(codeC);
            inC = true;
            continue;
        }
        values.push_back(data[at] - ' ');
        ++at;
    }
    long checksum = values.front();
    for (std::size_t i = 1; i < values.size(); ++i) {
        checksum += static_cast<long>(i) * values[i];
    }
    values.push_back(static_cast<int>(checksum % 103));
    values.push_back(stopSymbol);

    Grid grid;
    grid.rows = 1;
    for (const int value : values) {
        bool bar = true;
        for (const char width : patterns[static_cast<std::size_t>(value)]) {
            grid.dark.insert(grid.dark.end(), static_cast<std::size_t>(width - '0'), bar ? 1 : 0);
            bar = !bar;
        }
    }
    grid.columns = static_cast<int>(grid.dark.size());
    return grid;
}

// ------------------------------------------------------------------------------------------ GS1

struct Predefined {
    std::string_view prefix;
    std::size_t      identifier;  ///< digits in the application identifier
    std::size_t      data;        ///< characters of data
};

// The application identifiers whose element length is fixed in advance, so that no separator follows.
constexpr std::array predefined{Predefined{"00", 2, 18}, Predefined{"01", 2, 14}, Predefined{"02", 2, 14}, Predefined{"03", 2, 14},
                                Predefined{"04", 2, 16}, Predefined{"11", 2, 6},  Predefined{"12", 2, 6},  Predefined{"13", 2, 6},
                                Predefined{"14", 2, 6},  Predefined{"15", 2, 6},  Predefined{"16", 2, 6},  Predefined{"17", 2, 6},
                                Predefined{"18", 2, 6},  Predefined{"19", 2, 6},  Predefined{"20", 2, 2},  Predefined{"31", 4, 6},
                                Predefined{"32", 4, 6},  Predefined{"33", 4, 6},  Predefined{"34", 4, 6},  Predefined{"35", 4, 6},
                                Predefined{"36", 4, 6},  Predefined{"41", 3, 13}};

[[nodiscard]] bool checkDigitHolds(std::string_view digits) {
    int sum    = 0;
    int weight = 3;
    for (std::size_t i = digits.size() - 1; i-- > 0;) {
        sum += (digits[i] - '0') * weight;
        weight = 4 - weight;
    }
    return (10 - sum % 10) % 10 == digits.back() - '0';
}

// ------------------------------------------------------------------------------------------ Pictures

struct Box {
    int left{0};
    int top{0};
    int right{0};  ///< exclusive
    int bottom{0};
};

[[nodiscard]] std::optional<Box> darkBox(const Picture& picture) {
    Box  box{picture.width, picture.height, 0, 0};
    bool any = false;
    for (int y = 0; y < picture.height; ++y) {
        for (int x = 0; x < picture.width; ++x) {
            if (picture.at(x, y)) {
                any        = true;
                box.left   = std::min(box.left, x);
                box.top    = std::min(box.top, y);
                box.right  = std::max(box.right, x + 1);
                box.bottom = std::max(box.bottom, y + 1);
            }
        }
    }
    return any ? std::optional{box} : std::nullopt;
}

[[nodiscard]] bool consistent(const Picture& picture) {
    return picture.width > 0 && picture.height > 0 && picture.dark.size() == static_cast<std::size_t>(picture.width) * static_cast<std::size_t>(picture.height);
}

}  // namespace

std::vector<std::uint8_t> reedSolomon(std::span<const std::uint8_t> data, int eccCount) {
    // The generator polynomial, highest coefficient implicit.
    Bytes generator(static_cast<std::size_t>(eccCount), 0);
    generator.back() = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < eccCount; ++i) {
        for (std::size_t j = 0; j < generator.size(); ++j) {
            generator[j] = multiply(generator[j], root);
            if (j + 1 < generator.size()) {
                generator[j] ^= generator[j + 1];
            }
        }
        root = multiply(root, 2);
    }
    Bytes remainder(static_cast<std::size_t>(eccCount), 0);
    for (const std::uint8_t byte : data) {
        const auto factor = static_cast<std::uint8_t>(byte ^ remainder.front());
        remainder.erase(remainder.begin());
        remainder.push_back(0);
        for (std::size_t i = 0; i < remainder.size(); ++i) {
            remainder[i] ^= multiply(generator[i], factor);
        }
    }
    return remainder;
}

std::span<const std::string_view> code128Patterns() {
    return patterns;
}

std::uint32_t formatBits(Correction correction, int mask) {
    constexpr std::array<std::uint32_t, 4> levelBits{1, 0, 3, 2};
    const std::uint32_t                    data      = (levelBits[levelIndex(correction)] << 3U) | static_cast<std::uint32_t>(mask);
    std::uint32_t                          remainder = data;
    for (int step = 0; step < 10; ++step) {
        remainder = (remainder << 1U) ^ ((remainder >> 9U) * 0x537U);
    }
    return ((data << 10U) | remainder) ^ 0x5412U;
}

std::expected<Grid, std::string> encodeQr(std::string_view payload, Correction correction) {
    if (payload.empty()) {
        return std::unexpected{std::string{"the payload is empty"}};
    }
    if (!std::ranges::all_of(payload, printable)) {
        return std::unexpected{std::string{"the payload holds a character outside printable ASCII"}};
    }
    int version = 0;
    for (int candidate = 1; candidate <= maxQrVersion; ++candidate) {
        const std::size_t header = candidate < 10 ? 12 : 20;
        if (header + payload.size() * 8 <= static_cast<std::size_t>(dataCodewords(candidate, correction)) * 8) {
            version = candidate;
            break;
        }
    }
    if (version == 0) {
        return std::unexpected{std::format("{} characters do not fit a version {} symbol at this correction level", payload.size(), maxQrVersion)};
    }

    std::vector<bool> bits;
    const auto        append = [&](std::uint32_t value, int count) {
        for (int i = count - 1; i >= 0; --i) {
            bits.push_back(((value >> static_cast<unsigned>(i)) & 1U) != 0U);
        }
    };
    append(4, 4);
    append(static_cast<std::uint32_t>(payload.size()), version < 10 ? 8 : 16);
    for (const char c : payload) {
        append(static_cast<std::uint8_t>(c), 8);
    }
    const std::size_t capacity = static_cast<std::size_t>(dataCodewords(version, correction)) * 8;
    append(0, static_cast<int>(std::min<std::size_t>(4, capacity - bits.size())));
    append(0, static_cast<int>((8 - bits.size() % 8) % 8));
    for (std::uint32_t pad = 0xEC; bits.size() < capacity; pad ^= 0xEC ^ 0x11) {
        append(pad, 8);
    }
    Bytes data(capacity / 8, 0);
    for (std::size_t i = 0; i < bits.size(); ++i) {
        if (bits[i]) {
            data[i / 8] |= static_cast<std::uint8_t>(0x80U >> (i % 8));
        }
    }

    const auto v           = static_cast<std::size_t>(version - 1);
    const int  blocks      = blockCount[levelIndex(correction)][v];
    const int  ecc         = eccPerBlock[levelIndex(correction)][v];
    const int  total       = totalCodewords(version);
    const int  shortBlocks = blocks - total % blocks;
    const int  shortData   = total / blocks - ecc;

    std::vector<Bytes> dataBlocks;
    std::vector<Bytes> eccBlocks;
    std::size_t        offset = 0;
    for (int block = 0; block < blocks; ++block) {
        const auto length = static_cast<std::size_t>(shortData + (block < shortBlocks ? 0 : 1));
        dataBlocks.emplace_back(data.begin() + static_cast<std::ptrdiff_t>(offset), data.begin() + static_cast<std::ptrdiff_t>(offset + length));
        eccBlocks.push_back(reedSolomon(dataBlocks.back(), ecc));
        offset += length;
    }
    Bytes stream;
    for (std::size_t i = 0; i <= static_cast<std::size_t>(shortData); ++i) {
        for (const Bytes& block : dataBlocks) {
            if (i < block.size()) {
                stream.push_back(block[i]);
            }
        }
    }
    for (std::size_t i = 0; i < static_cast<std::size_t>(ecc); ++i) {
        for (const Bytes& block : eccBlocks) {
            stream.push_back(block[i]);
        }
    }

    Matrix base{version};
    drawFunctionPatterns(base, version);
    const auto cells = dataCells(base);
    for (std::size_t i = 0; i < cells.size() && i < stream.size() * 8; ++i) {
        base.dark[base.index(cells[i].first, cells[i].second)] = static_cast<std::uint8_t>((static_cast<unsigned>(stream[i / 8]) >> (7 - i % 8)) & 1U);
    }

    Matrix best     = base;
    long   bestCost = std::numeric_limits<long>::max();
    for (int mask = 0; mask < 8; ++mask) {
        Matrix candidate = base;
        applyMask(candidate, mask, correction);
        if (const long cost = penalty(candidate); cost < bestCost) {
            bestCost = cost;
            best     = std::move(candidate);
        }
    }
    return Grid{.columns = best.size, .rows = best.size, .dark = std::move(best.dark)};
}

std::expected<Grid, std::string> encodeCode128(std::string_view payload) {
    if (payload.empty()) {
        return std::unexpected{std::string{"the payload is empty"}};
    }
    if (!std::ranges::all_of(payload, printable)) {
        return std::unexpected{std::string{"the payload holds a character outside printable ASCII"}};
    }
    if (payload.size() > maxBarcodeData) {
        return std::unexpected{std::format("{} characters exceed the {} a barcode carries here", payload.size(), maxBarcodeData)};
    }
    return code128Symbols(payload, false);
}

std::expected<std::string, std::string> gs1Data(std::string_view payload) {
    const auto  refuse = [](std::string reason) { return std::unexpected{std::move(reason)}; };
    std::string data;
    std::size_t at        = 0;
    bool        separates = false;
    if (payload.empty()) {
        return refuse("the payload is empty");
    }
    while (at < payload.size()) {
        const std::size_t close = payload.find(')', at);
        if (payload[at] != '(' || close == std::string_view::npos) {
            return refuse("a GS1 payload is written (AI)data(AI)data");
        }
        const std::string_view identifier = payload.substr(at + 1, close - at - 1);
        if (identifier.size() < 2 || identifier.size() > 4 || digitRun(identifier, 0) != identifier.size()) {
            return refuse(std::format("'{}' is not an application identifier of two to four digits", identifier));
        }
        const std::size_t      next  = std::min(payload.find('(', close), payload.size());
        const std::string_view value = payload.substr(close + 1, next - close - 1);
        if (value.empty()) {
            return refuse(std::format("application identifier {} has no data", identifier));
        }
        constexpr std::string_view allowed = "!\"%&'*+,-./0123456789:;<=>?ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz";
        if (value.find_first_not_of(allowed) != std::string_view::npos) {
            return refuse(std::format("the data of application identifier {} holds a character a GS1 element cannot carry", identifier));
        }
        const auto fixed = std::ranges::find(predefined, identifier.substr(0, 2), &Predefined::prefix);
        if (fixed != predefined.end()) {
            if (identifier.size() != fixed->identifier || value.size() != fixed->data || digitRun(value, 0) != value.size()) {
                return refuse(std::format("application identifier {} takes {} digits", identifier, fixed->data));
            }
            const bool checked = identifier == "00" || identifier == "01" || identifier == "02" || identifier.starts_with("41");
            if (checked && !checkDigitHolds(value)) {
                return refuse(std::format("the check digit of application identifier {} does not hold", identifier));
            }
        }
        if (separates) {
            data.push_back(separator);
        }
        data.append(identifier).append(value);
        separates = fixed == predefined.end();
        at        = next;
    }
    if (data.size() > maxBarcodeData) {
        return refuse(std::format("{} characters exceed the {} a barcode carries here", data.size(), maxBarcodeData));
    }
    return data;
}

std::expected<Grid, std::string> encodeGs1(std::string_view payload) {
    const auto data = gs1Data(payload);
    if (!data.has_value()) {
        return std::unexpected{data.error()};
    }
    return code128Symbols(*data, true);
}

std::expected<DecodedQr, std::string> decodeQr(const Picture& picture) {
    const auto refuse = [](std::string reason) { return std::unexpected{std::move(reason)}; };
    if (!consistent(picture)) {
        return refuse("the picture is empty or its size does not match its pixels");
    }
    const auto box = darkBox(picture);
    if (!box.has_value()) {
        return refuse("nothing dark in the picture");
    }
    int run = 0;
    while (box->left + run < box->right && picture.at(box->left + run, box->top)) {
        ++run;
    }
    const int extent = box->right - box->left;
    if (run == 0 || run % 7 != 0 || extent != box->bottom - box->top) {
        return refuse("no finder pattern at the top left of a square symbol");
    }
    const int modulePixels = run / 7;
    const int size         = extent / modulePixels;
    const int version      = (size - 17) / 4;
    if (extent % modulePixels != 0 || version < 1 || version > maxQrVersion || size != 17 + 4 * version) {
        return refuse("the symbol is not a whole number of modules of a supported version");
    }
    const int margin = qrQuietModules * modulePixels;
    if (box->left < margin || box->top < margin || picture.width - box->right < margin || picture.height - box->bottom < margin) {
        return refuse("the quiet zone is narrower than four modules");
    }

    Matrix read{version};
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const bool value = picture.at(box->left + x * modulePixels, box->top + y * modulePixels);
            for (int dy = 0; dy < modulePixels; ++dy) {
                for (int dx = 0; dx < modulePixels; ++dx) {
                    if (picture.at(box->left + x * modulePixels + dx, box->top + y * modulePixels + dy) != value) {
                        return refuse("a module is not one colour");
                    }
                }
            }
            read.dark[read.index(x, y)] = value ? 1 : 0;
        }
    }

    std::optional<std::pair<Correction, int>> format;
    for (const Correction correction : {Correction::L, Correction::M, Correction::Q, Correction::H}) {
        for (int mask = 0; mask < 8; ++mask) {
            const std::uint32_t bits  = formatBits(correction, mask);
            bool                holds = true;
            for (int bit = 0; bit < 15 && holds; ++bit) {
                for (const auto& [x, y] : formatCells(bit, size)) {
                    holds = holds && (read.dark[read.index(x, y)] != 0) == (((bits >> static_cast<unsigned>(bit)) & 1U) != 0U);
                }
            }
            if (holds) {
                format = std::pair{correction, mask};
            }
        }
    }
    if (!format.has_value()) {
        return refuse("the format information does not read");
    }
    const auto [correction, mask] = *format;

    Matrix patternsOnly{version};
    drawFunctionPatterns(patternsOnly, version);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const std::size_t i = patternsOnly.index(x, y);
            bool              formatCell = false;
            for (int bit = 0; bit < 15; ++bit) {
                for (const auto& [fx, fy] : formatCells(bit, size)) {
                    formatCell = formatCell || (fx == x && fy == y);
                }
            }
            if (patternsOnly.reserved[i] != 0 && !formatCell && patternsOnly.dark[i] != read.dark[i]) {
                return refuse("a function pattern is damaged");
            }
        }
    }

    const auto cells = dataCells(patternsOnly);
    const int  total = totalCodewords(version);
    Bytes      stream(static_cast<std::size_t>(total), 0);
    for (std::size_t i = 0; i < stream.size() * 8; ++i) {
        const auto [x, y] = cells[i];
        const bool value  = (read.dark[read.index(x, y)] != 0) != masked(mask, x, y);
        if (value) {
            stream[i / 8] |= static_cast<std::uint8_t>(0x80U >> (i % 8));
        }
    }

    // The cells left over once every codeword is placed hold zero bits: only the mask shows in them.
    for (std::size_t i = stream.size() * 8; i < cells.size(); ++i) {
        const auto [x, y] = cells[i];
        if ((read.dark[read.index(x, y)] != 0) != masked(mask, x, y)) {
            return refuse("a remainder module is damaged");
        }
    }

    const auto         v           = static_cast<std::size_t>(version - 1);
    const int          blocks      = blockCount[levelIndex(correction)][v];
    const int          ecc         = eccPerBlock[levelIndex(correction)][v];
    const int          shortBlocks = blocks - total % blocks;
    const int          shortData   = total / blocks - ecc;
    std::vector<Bytes> dataBlocks(static_cast<std::size_t>(blocks));
    std::vector<Bytes> eccBlocks(static_cast<std::size_t>(blocks));
    std::size_t        next = 0;
    for (int i = 0; i <= shortData; ++i) {
        for (int block = 0; block < blocks; ++block) {
            if (i < shortData || block >= shortBlocks) {
                dataBlocks[static_cast<std::size_t>(block)].push_back(stream[next++]);
            }
        }
    }
    for (int i = 0; i < ecc; ++i) {
        for (int block = 0; block < blocks; ++block) {
            eccBlocks[static_cast<std::size_t>(block)].push_back(stream[next++]);
        }
    }
    Bytes data;
    for (std::size_t block = 0; block < dataBlocks.size(); ++block) {
        if (reedSolomon(dataBlocks[block], ecc) != eccBlocks[block]) {
            return refuse("a block's error correction codewords do not match its data");
        }
        data.insert(data.end(), dataBlocks[block].begin(), dataBlocks[block].end());
    }

    std::size_t position = 0;
    const auto  take     = [&](int count) {
        std::uint32_t value = 0;
        for (int i = 0; i < count; ++i, ++position) {
            value = (value << 1U) | (position / 8 < data.size() ? (static_cast<unsigned>(data[position / 8]) >> (7 - position % 8)) & 1U : 0U);
        }
        return value;
    };
    if (take(4) != 4) {
        return refuse("the symbol is not in byte mode");
    }
    const std::uint32_t count = take(version < 10 ? 8 : 16);
    if (position + count * 8 > data.size() * 8) {
        return refuse("the character count runs past the data");
    }
    std::string text;
    for (std::uint32_t i = 0; i < count; ++i) {
        text.push_back(static_cast<char>(take(8)));
    }
    if (take(4) != 0) {
        return refuse("a second segment follows the payload");
    }
    return DecodedQr{.text = std::move(text), .correction = correction, .version = version, .modulePixels = modulePixels};
}

std::expected<DecodedBarcode, std::string> decodeBarcode(const Picture& picture) {
    const auto refuse = [](std::string reason) { return std::unexpected{std::move(reason)}; };
    if (!consistent(picture)) {
        return refuse("the picture is empty or its size does not match its pixels");
    }
    const auto box = darkBox(picture);
    if (!box.has_value()) {
        return refuse("nothing dark in the picture");
    }
    for (int y = box->top + 1; y < box->bottom; ++y) {
        for (int x = box->left; x < box->right; ++x) {
            if (picture.at(x, y) != picture.at(x, box->top)) {
                return refuse("the bars are not straight");
            }
        }
    }
    std::vector<int> runs;
    for (int x = box->left; x < box->right; ++x) {
        if (runs.empty() || picture.at(x, box->top) != picture.at(x - 1, box->top)) {
            runs.push_back(0);
        }
        ++runs.back();
    }
    if (runs.size() < 6 + 6 + 7 || (runs.size() - 7) % 6 != 0) {
        return refuse("the number of bars is not that of a Code 128 symbol");
    }
    // Every start pattern is eleven modules wide.
    const int startWidth = std::accumulate(runs.begin(), runs.begin() + 6, 0);
    if (startWidth % 11 != 0 || startWidth == 0) {
        return refuse("the start pattern is not eleven modules wide");
    }
    const int modulePixels = startWidth / 11;
    const int margin       = barcodeQuietModules * modulePixels;
    if (box->left < margin || picture.width - box->right < margin) {
        return refuse("the quiet zone is narrower than ten modules");
    }
    std::vector<int> values;
    std::size_t      at = 0;
    while (at < runs.size()) {
        const std::size_t length = runs.size() - at == 7 ? 7 : 6;
        std::string       widths;
        for (std::size_t i = 0; i < length; ++i) {
            const int run = runs[at + i];
            if (run % modulePixels != 0 || run / modulePixels > 4) {
                return refuse("a bar or space is not one to four modules wide");
            }
            widths.push_back(static_cast<char>('0' + run / modulePixels));
        }
        const auto found = std::ranges::find(patterns, std::string_view{widths});
        if (found == patterns.end()) {
            return refuse("a pattern is not a Code 128 symbol");
        }
        values.push_back(static_cast<int>(found - patterns.begin()));
        at += length;
    }
    if (values.back() != stopSymbol || (values.front() != startB && values.front() != startC)) {
        return refuse("the start or stop pattern is missing");
    }
    long checksum = values.front();
    for (std::size_t i = 1; i + 2 < values.size(); ++i) {
        checksum += static_cast<long>(i) * values[i];
    }
    if (checksum % 103 != values[values.size() - 2]) {
        return refuse("the check symbol does not match");
    }
    DecodedBarcode decoded{.text = {}, .gs1 = false, .modulePixels = modulePixels};
    bool           inC = values.front() == startC;
    for (std::size_t i = 1; i + 2 < values.size(); ++i) {
        const int value = values[i];
        if (value == fnc1) {
            if (i == 1) {
                decoded.gs1 = true;
            } else {
                decoded.text.push_back(separator);
            }
        } else if (inC && value < 100) {
            decoded.text.push_back(static_cast<char>('0' + value / 10));
            decoded.text.push_back(static_cast<char>('0' + value % 10));
        } else if (inC && value == codeB) {
            inC = false;
        } else if (!inC && value == codeC) {
            inC = true;
        } else if (!inC && value < 95) {
            decoded.text.push_back(static_cast<char>(' ' + value));
        } else {
            return refuse("the symbol uses a code this reader does not read");
        }
    }
    return decoded;
}

}  // namespace mdux::tools::mark
