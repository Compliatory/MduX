// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — mdux.tools.cff
// Role: Host-only reader of `CFF ` and `CFF2` outlines: INDEX, DICT, charset, FDSelect and the variation store's shape, then
//       one Type 2 charstring at a time, flattened to integer points.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host-tools zone: never linked into MduXCore or MduX)
// Compliance: ADR-010 No on-device text shaping (everything this refuses never reaches a device)
// Compliance: ADR-028 Script support, shaping in the baker (D1: written here, no font library; D2: CFF and CFF2 without
//             variations; D3: integer arithmetic; D7: the outline refusal this module narrows)
// Compliance: ADR-087 CFF and CFF2 outlines in the baker
// LLM: Read ADR-087 first. A wrong outline is a misread glyph, so every value here is a refusal or an exact integer; a
//      bound that is not checked BEFORE the arithmetic or the allocation it guards is the silent failure. A new operator
//      is a new refusal until a test builds it by hand and states what it draws.
//
// ## What is read, and what is not
//
// The header, the Name, Top DICT, String and Global Subr INDEXes, the Top DICT's charset, CharStrings, Private, FDArray and
// FDSelect, each Font DICT and Private DICT, the local subroutines, and for `CFF2` the variation store's shape. Encoding is
// not read: an OpenType font maps characters through `cmap`. Widths are not read either: the advance is `hmtx`'s (ADR-010).
//
// ## What is refused, each with a code from `CffError`
//
// A structure the table's length does not hold (offsets, counts, sizes); a DICT operator or charstring operator outside the
// set below; a Type 1 charstring, a stroked font, a synthetic font; a fractional operand; `seac`-style accented glyphs
// (`endchar` with four arguments); a stack, subroutine depth, stem count, step count or point count past its declared
// bound; a font matrix that is not the head's unitsPerEm. A subroutine is never entered recursively: the interpreter keeps
// an explicit frame array whose length is the declared nesting bound, so there is no native recursion to overflow.
//
// ## Charstring operators read
//
// Path: rmoveto hmoveto vmoveto rlineto hlineto vlineto rrcurveto rcurveline rlinecurve vvcurveto hhcurveto vhcurveto
// hvcurveto, and the four flex forms (hflex, flex, hflex1, flex1; the flex depth is ignored and each is two cubics). Hints:
// hstem vstem hstemhm vstemhm, stepped over as `glyf` hinting is, and hintmask/cntrmask, whose mask is sized by the stems
// declared. Subroutines: callsubr callgsubr return. `endchar` in `CFF`. In `CFF2`: vsindex and blend, at the default instance
// (each value plus the deltas of the regions weighing exactly 1 there, integers only). Everything else - the arithmetic and storage operators, the
// deprecated Type 1 forms - is `CharstringOperatorUnsupported`.
//
// ## Curves
//
// Cubics are flattened into straight segments in 24.8 fixed point and the vertices rounded to whole font units. A segment
// is straight when the second differences of its control polygon bound the curve's deviation from its chord by a quarter
// font unit (`flatnessQuarterUnits`); rounding adds at most 0.71 unit, so a vertex is never more than one font unit from the
// curve. A cubic that does not reach that within `maxFlattenDepth` halvings is refused, never emitted coarser.

module;

export module mdux.tools.cff;

import std;
import mdux.core.result;

export namespace mdux::tools::cff {

/// Every refusal the reader emits. Stable once published; `TextBake` maps classes of them onto `TXT` codes and the tests pin
/// the individual values. Append only.
enum class CffError : std::uint8_t {
    // ---- structure: the table is not what its own offsets and counts say ----
    TruncatedHeader,           ///< the header, or the Top DICT length of `CFF2`, runs past the table
    UnsupportedVersion,        ///< the major version is not 1 (for 'CFF ') or 2 (for 'CFF2'), or the minor is not 0
    BadHeaderSize,             ///< hdrSize is smaller than the header or past the table
    BadOffsetSize,             ///< an offSize outside 1..4
    IndexTruncated,            ///< an INDEX's count, offset array or data runs past the table
    IndexOffsetsInvalid,       ///< an INDEX offset array does not start at 1, decreases, or points past its data
    DictTruncated,             ///< a DICT operand or operator runs past the DICT
    DictBadOperand,            ///< a reserved operand byte, a real number outside the supported shape, or an operand of the wrong type
    DictDuplicateOperator,     ///< a DICT states an operator twice
    DictOperandCount,          ///< a DICT operator has the wrong number of operands
    TopDictCount,              ///< the Top DICT INDEX does not hold exactly one font
    MissingCharStrings,        ///< the Top DICT has no CharStrings offset
    GlyphCountMismatch,        ///< the CharStrings INDEX does not hold `maxp.numGlyphs` glyphs
    OffsetOutOfTable,          ///< a charset, CharStrings, Private, Subrs, FDArray, FDSelect or VarStore offset leaves the table
    MalformedCharset,          ///< a charset that does not name exactly the glyphs the font has
    MalformedFdSelect,         ///< an FDSelect that is out of order, short, or names a Font DICT that does not exist
    MalformedFontDict,         ///< a CID font without FDArray or FDSelect, a non-CID font with them, or no Font DICT
    MalformedVariationStore,   ///< a variation store whose lengths, offsets or region indexes do not hold together
    FontMatrixMismatch,        ///< the font matrix is not a uniform 1/unitsPerEm scale
    GlyphIndexOutOfRange,      ///< a glyph index at or past the glyph count
    CharstringTruncated,       ///< an operand, a hint mask or a subroutine reached past the charstring that holds it
    CharstringOperandCount,    ///< an operator has an operand count it does not accept, or leaves operands unconsumed
    SubrIndexOutOfRange,       ///< a subroutine number outside the INDEX it addresses
    SubrMissingReturn,         ///< a subroutine ended without `return` or `endchar`
    ReturnOutsideSubroutine,   ///< `return` in the glyph's own charstring
    MissingEndchar,            ///< a `CFF` glyph ended without `endchar`
    TrailingBytes,             ///< bytes follow `endchar` in the glyph's own charstring
    PathBeforeMoveto,          ///< a drawing operator before the glyph's first moveto
    HintMaskWithoutStems,      ///< a hint or counter mask before any stem was declared
    BlendWithoutVariationStore,///< `blend` or `vsindex` in a font whose `CFF2` has no variation store, or a vsindex outside it
    // ---- operators: a form the baker does not read ----
    DictOperatorUnknown,       ///< a DICT operator outside the set this reader names
    CharstringTypeUnsupported, ///< CharstringType is not 2: Type 1 charstrings are not read
    PaintTypeUnsupported,      ///< PaintType is not 0: a stroked font has no fill to rasterise
    SyntheticFontUnsupported,  ///< a synthetic base font
    CharstringOperatorUnsupported, ///< an operator outside the set above (arithmetic, storage, Type 1 leftovers, `endchar` in CFF2)
    SeacUnsupported,           ///< `endchar` with four or five arguments: an accented glyph named by two others
    FractionalOperand,         ///< a 16.16 operand with a fractional part: no fractional coordinate enters a baked value
    VariationRegionUnsupported, ///< a CFF2 region the default instance weighs by a fraction: its deltas cannot be applied in integers
    // ---- bounds: a declared limit this reader holds a font to ----
    IndexTooLarge,             ///< an INDEX with more entries than `maxIndexCount`, or a FDArray with more than `maxFontDicts`
    DictTooLarge,              ///< a DICT with more entries than `maxDictEntries`, or an operand stack past its bound
    StackOverflow,             ///< the charstring operand stack passed its bound
    SubrDepthExceeded,         ///< subroutines nested deeper than `maxSubrDepth`
    StemLimitExceeded,         ///< more than `maxStemHints` stems
    StepBudgetExceeded,        ///< a glyph executed more than `maxSteps` operators and operands, subroutines counted per call
    PointBudgetExceeded,       ///< a glyph flattened to more than `maxGlyphPoints` points
    CoordinateOverflow,        ///< a point left the int16 range the `glyf` path also holds
    CurveNotFlat,              ///< a cubic still unflat after `maxFlattenDepth` halvings
    VariationBudgetExceeded,   ///< a variation store whose item data name more regions in total than `maxVariationRegionRefs`
};

/// A one-line statement of what `error` means, for a diagnostic.
[[nodiscard]] std::string_view describe(CffError error) noexcept;

/// The three classes a diagnostic code is chosen by.
enum class Refusal : std::uint8_t {
    Structure,  ///< the bytes are not a well-formed table
    Operator,   ///< well-formed, and a form the baker does not read
    Bound,      ///< well-formed, and past a bound this reader declares
};

[[nodiscard]] Refusal refusalOf(CffError error) noexcept;

/// The declared bounds. Every one is checked before the arithmetic or the allocation it guards.
inline constexpr std::size_t   maxIndexCount        = 65536;    ///< entries in any INDEX: the most a subroutine operand can address
inline constexpr std::size_t   maxFontDicts         = 256;      ///< Font DICTs: FDSelect format 0 and 3 name one with a byte
inline constexpr std::size_t   maxDictEntries       = 1024;     ///< operators in one DICT
inline constexpr std::size_t   maxDictOperandsCff   = 48;       ///< DICT operand stack of `CFF`
inline constexpr std::size_t   maxDictOperandsCff2  = 513;      ///< DICT operand stack of `CFF2`
inline constexpr std::size_t   maxStackCff          = 48;       ///< charstring operand stack of `CFF`
inline constexpr std::size_t   maxStackCff2         = 513;      ///< charstring operand stack of `CFF2`
inline constexpr std::size_t   maxSubrDepth         = 10;       ///< subroutine calls nested below the glyph's own charstring
inline constexpr std::size_t   maxStemHints         = 96;       ///< stems of one glyph
inline constexpr std::uint32_t maxSteps             = 1u << 20; ///< operators, operands and calls one glyph may execute
inline constexpr std::size_t   maxGlyphPoints       = 32768;    ///< flattened points of one glyph
inline constexpr int           maxFlattenDepth      = 9;        ///< halvings of one cubic: each quarters the second difference, and 4^9 covers one of 87000 units, far past any glyph
inline constexpr std::int64_t  flatnessQuarterUnits = 1;        ///< deviation bound of a flat segment, in quarter font units
inline constexpr std::size_t   maxVariationRegionRefs = 1u << 16;  ///< region indexes named by every item data of a variation store, together

/// Which table the bytes are.
enum class Flavour : std::uint8_t {
    Cff,   ///< 'CFF ', Compact Font Format 1
    Cff2,  ///< 'CFF2', Compact Font Format 2
};

/// A bounds-checked view of one INDEX: entry `i` is bytes `[offset(i), offset(i+1))` of `data`.
struct Index {
    std::span<const std::byte> offsets{};  ///< `(count + 1) * offSize` bytes, empty for an empty INDEX
    std::span<const std::byte> data{};
    std::uint32_t              count{0};
    std::uint8_t               offSize{0};

    /// Entry `i`, or nullopt past the count or for an offset the data does not hold.
    [[nodiscard]] std::optional<std::span<const std::byte>> entry(std::uint32_t i) const noexcept;
};

/// One Font DICT's contribution: the local subroutines of its Private DICT and its default variation index.
struct FontDict {
    Index         localSubrs{};
    std::uint16_t vsindex{0};
};

/// How a glyph selects its Font DICT.
struct FdSelect {
    std::span<const std::byte> bytes{};  ///< the table after its format byte
    std::uint8_t               format{0};  ///< 0, 3 or 4; 0 with empty bytes selects Font DICT 0 for every glyph
    std::uint32_t              count{0};   ///< format 0: the glyphs; format 3 and 4: the ranges
};

/// A parsed `CFF ` or `CFF2` table. Spans point into the caller's bytes, which must outlive it; every field is a copy of what
/// the table said once it was checked, so a `Font` is cheap to copy and never owns the table.
struct Font {
    Flavour                    flavour{Flavour::Cff};
    std::uint16_t              numGlyphs{0};
    std::span<const std::byte> table{};
    Index                      charStrings{};
    Index                      globalSubrs{};
    std::vector<FontDict>      fontDicts{};
    FdSelect                   fdSelect{};
    bool                       cid{false};
    bool                       hasVariationStore{false};
    std::vector<std::uint16_t> regionCounts{};  ///< per item variation data, the regions a `blend` delta row has
    /// Per item variation data, per region of its row: 1 when the region's scalar at the default instance is exactly 1, so
    /// its delta is added, and 0 when it is exactly 0. A region in between is refused when the store is read.
    std::vector<std::vector<std::uint8_t>> regionActive{};
    std::uint16_t              maxStack{maxStackCff2};  ///< the charstring stack bound: `maxstack` of a CFF2 Top DICT, at most `maxStackCff2`
};

/// A flattened point. Every point is on the outline; a contour is closed by its last point joining its first.
struct Point {
    std::int16_t x{0};
    std::int16_t y{0};
};

/// One glyph as straight contours in font units, the shape the rasteriser reads.
struct Glyph {
    std::vector<Point>         points{};
    std::vector<std::uint16_t> contourEnds{};  ///< index of each contour's last point, strictly increasing
};

/**
 * @brief Parses a `CFF ` or `CFF2` table against the font's glyph count and unitsPerEm.
 *
 * Reads no charstring: `glyph()` does that, one at a time. A table that is truncated, internally inconsistent or past a bound
 * is refused with the first problem found; `numGlyphs` and `unitsPerEm` are the `maxp` and `head` values the table must agree
 * with.
 */
[[nodiscard]] mdux::core::Result<Font, CffError> parse(std::span<const std::byte> table, Flavour flavour, std::uint16_t numGlyphs,
                                                       std::uint16_t unitsPerEm) noexcept;

/// Interprets one glyph's charstring and flattens it. Reads only `font.table`.
[[nodiscard]] mdux::core::Result<Glyph, CffError> glyph(const Font& font, std::uint16_t glyphIndex) noexcept;

}  // namespace mdux::tools::cff
