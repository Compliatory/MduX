// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-02
//
// MduX — mdux.tools.textbake
// Role: Implementation of the text baker's recipe model and bake/verify core.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++
// Compliance: ADR-005 Error handling and exceptions policy
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-010 No on-device text shaping
// Compliance: ADR-052 Bidirectional text resolved at bake time
// Compliance: ADR-088 Arabic joining, Hebrew points and the first right-to-left locale
// LLM: Read TextBake.cppm, recipes/font/dejavu-ui.toml and tests/text/TextBakeTests.cpp first. Font and text outputs
//      are committed and byte-compared; a serialization change requires re-baking generated/font and generated/text.
//      A right-to-left line is shaped in logical order and only then ordered (shapeLineRtl); planShaping() must make the same choices
//      as the bake or a glyph is missing from a package. Left-to-right bytes must not change: the new scripts are read for a right-to-left text only.

module;

module mdux.tools.textbake;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.evidence.report;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.toml;
import mdux.tools.cff;
import mdux.tools.truetype;
import mdux.tools.gpos;
import mdux.tools.gsub;
import mdux.tools.joining;
import mdux.tools.linebreak;
import mdux.tools.thaibreak;
import mdux.tools.normalize;
import mdux.tools.bidi;
import mdux.tools.atlaspacker;
import mdux.text.raster;
import mdux.font.schema;
import mdux.medui.reading;
import mdux.tools.unitbake;

namespace mdux::tools::textbake {

namespace json     = mdux::evidence::json;
namespace truetype = mdux::tools::truetype;
namespace gpos     = mdux::tools::gpos;
namespace gsub     = mdux::tools::gsub;
namespace joining  = mdux::tools::joining;
namespace normalize = mdux::tools::normalize;
namespace thaibreak = mdux::tools::thaibreak;
namespace atlas    = mdux::tools::atlas;
namespace bidi     = mdux::tools::bidi;
namespace raster   = mdux::text::raster;
namespace fontpkg  = mdux::font;

namespace {

/// Diagnostic codes. Stable once published: an agent keys off these, and a reworded message must
/// not break it. See docs/governance/schemas/diagnostic.schema.json.
///
/// `TXT000` is the recipe-unreadable code, emitted by `mdux-textbake`'s `main()` (matching
/// `SHB000` in the shader baker). The numbered library codes below begin at `TXT001`.
constexpr std::string_view recipeUnparsed = "TXT001";
constexpr std::string_view recipeMissingMember = "TXT002";
constexpr std::string_view recipeEmptyAtlas = "TXT003";
constexpr std::string_view recipeEmptyLocale = "TXT004";
constexpr std::string_view packageInvalid = "TXT005";
constexpr std::string_view outputUnwritable = "TXT006";
constexpr std::string_view artifactMissing = "TXT007";
constexpr std::string_view artifactDiffers = "TXT008";
constexpr std::string_view recipeEmptyId = "TXT009";
constexpr std::string_view recipeSidecarPathHasSeparator = "TXT010";
// The font pipeline (#160). Each parser, rasteriser and packer refusal keeps its own code rather
// than collapsing into one "bake failed", because an author fixing a recipe needs to know whether
// the font, the size or the charset is the problem - which only holds if the size genuinely has
// its own code, hence TXT018 rather than reusing the charset's.
constexpr std::string_view recipeCharsetMalformed = "TXT011";
constexpr std::string_view recipeFontUnreadable   = "TXT012";
constexpr std::string_view fontUnparsed           = "TXT013";
constexpr std::string_view charsetNotInFont       = "TXT014";
constexpr std::string_view glyphOutlineRejected   = "TXT015";
constexpr std::string_view glyphRasterFailed      = "TXT016";
constexpr std::string_view atlasPackingFailed     = "TXT017";
constexpr std::string_view recipePixelSizeInvalid = "TXT018";
// The digits in a baked font must share an advance, or a numeric field jitters as its
// value changes. Its own code because it is a property of the *font*, not the recipe:
// the fix is a different font, not a different charset.
constexpr std::string_view tabularFiguresMismatch = "TXT019";

// #235's text path. A font recipe's own "cannot read the font" is TXT012, which is about a
// TrueType file; these are about a baked font *package*, which fails in different ways and sends
// an author somewhere else - so they get their own codes rather than overloading TXT012/TXT013.
constexpr std::string_view recipeStringsMalformed  = "TXT020";
constexpr std::string_view recipeFontPackageUnread = "TXT021";
constexpr std::string_view fontPackageUnparsed     = "TXT022";
constexpr std::string_view localeNotApproved       = "TXT023";
constexpr std::string_view stringNotDrawable       = "TXT024";
constexpr std::string_view runTooWide              = "TXT025";
constexpr std::string_view unsupportedRepertoire   = "TXT026";
constexpr std::string_view runOriginNegative       = "TXT027";
constexpr std::string_view recipeFormAmbiguous     = "TXT028";
// Build-time line breaking (#402).
constexpr std::string_view recipeWrapMalformed     = "TXT029";
constexpr std::string_view wordTooWide             = "TXT030";
// #451's mark positioning.
constexpr std::string_view markUnanchored          = "TXT031";
constexpr std::string_view markOnSoftDotted        = "TXT032";
constexpr std::string_view marksCollide            = "TXT033";
constexpr std::string_view shapingSourceUnusable   = "TXT034";
// `[atlas]` or `[fonts]` (#452) is not well formed.
constexpr std::string_view recipePagesMalformed = "TXT035";
constexpr std::string_view recipeFontsMalformed = "TXT036";
// `[subset]` (#453): the table, a text recipe it lists, and a string reaching outside the approved repertoire.
constexpr std::string_view recipeSubsetMalformed = "TXT037";
constexpr std::string_view subsetTextUnusable    = "TXT038";
constexpr std::string_view subsetNotApproved     = "TXT039";
// `[fallback]` (#454) is not well formed or names a face that cannot be read; a fallback glyph leaves the line box of
// the first face; a combining mark would come from a fallback face, whose anchors the baker does not read.
constexpr std::string_view recipeFallbackMalformed = "TXT040";
constexpr std::string_view fallbackOutsideLineBox  = "TXT041";
constexpr std::string_view markFromFallbackFace    = "TXT042";
// A wrapped run's line advance puts the ink of one line on another's.
constexpr std::string_view linesCollide = "TXT043";
// #496: locale number formats, messages and clock layouts.
constexpr std::string_view recipeFormatMalformed  = "TXT044";
constexpr std::string_view recipeMessageMalformed = "TXT045";
constexpr std::string_view pluralFormsMismatch    = "TXT046";
constexpr std::string_view messageUnbakeable      = "TXT047";
// Right-to-left text (#498, ADR-052).
constexpr std::string_view valueSplit             = "TXT048";
constexpr std::string_view directionUnbakeable    = "TXT049";
constexpr std::string_view digitsUndecided        = "TXT050";
constexpr std::string_view gsubUnusable           = "TXT051";
constexpr std::string_view substitutionRefused    = "TXT052";
constexpr std::string_view shapedGlyphNotBaked    = "TXT053";
constexpr std::string_view recipeShapingMalformed = "TXT054";
// Kerning (#552, ADR-086): a font whose kerning cannot be read or reduced to a pair adjustment, one whose two kerning
// sources disagree, and a kerned pair a mark separates under lookups that neither all skip nor all stop at it.
constexpr std::string_view kerningUnusable        = "TXT055";
constexpr std::string_view kerningSourcesDisagree = "TXT056";
constexpr std::string_view kerningAcrossMark      = "TXT057";
// CFF and CFF2 outlines (#553, ADR-087): a table that is not what its own offsets say, a form the reader does not read
// (an operator, a seac glyph, a Type 1 charstring, a fractional operand), and a bound it holds a font to (stack, subroutine
// depth, stems, steps, points). Three codes, so an author learns which of the three to fix, and the message names which.
constexpr std::string_view cffTableMalformed      = "TXT058";
constexpr std::string_view cffFormUnsupported     = "TXT059";
constexpr std::string_view cffBoundExceeded       = "TXT060";
// Cursive attachment of an Arabic line (#554, ADR-088): the font's `curs` lookups could not be applied to it.
constexpr std::string_view cursiveRefused         = "TXT061";

/// The diagnostic code for a refusal of the outline parser: one of the three CFF codes when the refusal came from the CFF
/// reader, `otherwise` for every other.
[[nodiscard]] std::string_view codeFor(truetype::ParseError error, std::string_view otherwise) noexcept {
    if (const auto refusal = truetype::cffError(error)) {
        switch (cff::refusalOf(*refusal)) {
            case cff::Refusal::Structure:
                return cffTableMalformed;
            case cff::Refusal::Operator:
                return cffFormUnsupported;
            case cff::Refusal::Bound:
                return cffBoundExceeded;
        }
    }
    return otherwise;
}

void report(std::vector<cli::Diagnostic>& diagnostics, std::string file, std::size_t line,
             std::string_view code, std::string message, std::string fixHint = {}) {
    diagnostics.push_back(cli::Diagnostic{.file = std::move(file),
                                          .line = line,
                                          .code = std::string{code},
                                          .severity = cli::Severity::Error,
                                          .message = std::move(message),
                                          .fixHint = std::move(fixHint)});
}

/// A path as it is recorded in a report: repository-relative with `/` separators, on every
/// platform. BakeReport::validate() rejects a backslash, and would be right to.
[[nodiscard]] std::string reportPath(const std::filesystem::path& path) {
    return path.generic_string();
}

[[nodiscard]] evidence::FileRecord fileRecord(std::string path,
                                              std::span<const std::byte> bytes) {
    return evidence::FileRecord{.path = std::move(path), .sha256 = evidence::sha256(bytes)};
}

[[nodiscard]] std::span<const std::byte> asBytes(const std::string& text) noexcept {
    return std::as_bytes(std::span{text.data(), text.size()});
}

/**
 * @brief Resolves `relativePath` under `root`, or nullopt when it would escape.
 *
 * `root / relativePath` is not the containment it looks like: std::filesystem's operator/
 * *replaces* the left operand when the right is absolute, so `source = "/etc/shadow"` reads that
 * file and ignores `root` entirely. A relative path with `..` components escapes the same way by a
 * different route. The recipe is repository content rather than network input, so this is not a
 * live attack surface today - but a baker that will one day run over a recipe somebody else wrote
 * should not have "the recipe is trusted" as its only defence.
 *
 * Shared by the font path's `source` and the text path's `font`, so the two cannot drift into
 * disagreeing about what is inside the repository.
 */
[[nodiscard]] std::optional<std::filesystem::path> confine(const std::filesystem::path& root,
                                                            std::string_view relativePath) {
    if (relativePath.empty() || std::filesystem::path{relativePath}.is_absolute()) {
        return std::nullopt;
    }
    // A backslash is refused rather than translated. A recipe records repository paths with `/` on
    // every platform, because `BakeReport::validate()` rejects a backslash in a recorded path - so
    // a Windows-spelled recipe that resolved here would read its file and then fail much later, as
    // a generic "the report is not valid", with nothing pointing at the recipe line that caused it.
    // Refusing early gives that recipe one answer on both toolchains.
    if (relativePath.find('\\') != std::string_view::npos) {
        return std::nullopt;
    }

    const std::filesystem::path resolved   = (root / relativePath).lexically_normal();
    const std::filesystem::path normalRoot = root.lexically_normal();
    // lexically_relative() gives the path from root to the target; a result that starts with ".."
    // means the target is outside root. Comparing the normalised forms is what makes `a/../../b`
    // fail rather than pass on a string prefix check.
    const auto relative = resolved.lexically_relative(normalRoot);
    if (relative.empty() || *relative.begin() == "..") {
        return std::nullopt;
    }

    // Lexical containment is not containment. A tracked entry can be a symlink - `assets/external
    // -> /outside/root` is lexically under the root and reads bytes that are not - and the report
    // would then record the repository-relative spelling while digesting host state nobody
    // committed. That is an artifact whose reproducibility depends on the machine, which is the
    // failure ADR-007 exists to prevent, so the check is repeated against the resolved forms.
    //
    // The root is canonicalised too, and that is not symmetry for its own sake: this repository is
    // built under paths that are themselves symlinks - macOS resolves /tmp to /private/tmp, and
    // CI's workspace is a mount - so canonicalising only the target would put every legitimate
    // path outside a root spelled differently.
    std::error_code    ec;
    const auto canonicalRoot   = std::filesystem::weakly_canonical(normalRoot, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto canonicalTarget = std::filesystem::weakly_canonical(resolved, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto canonicalRelative = canonicalTarget.lexically_relative(canonicalRoot);
    if (canonicalRelative.empty() || *canonicalRelative.begin() == "..") {
        return std::nullopt;
    }
    return resolved;
}

}  // namespace

// ---------------------------------------------------------------------------
// Recipe
// ---------------------------------------------------------------------------

json::Value Recipe::toOptions() const {
    json::Value options = json::Value::emptyObject();
    static_cast<void>(options.set("id", json::Value::string(id)));
    static_cast<void>(options.set("atlas", json::Value::string(atlas)));
    static_cast<void>(options.set("locale", json::Value::string(locale)));
    static_cast<void>(options.set("sidecar", json::Value::string(sidecar)));
    if (!font.has_value()) {
        // The resolved font package path, and how many runs were asked for. Not the strings
        // themselves: they are the recipe's own content, the recipe's digest is recorded a few
        // lines above this in every report, and their keys are already `package.json`'s run ids.
        // Copying them here would make one edited translation appear in three places of the same
        // artifact diff, which makes the diff harder to read rather than more complete.
        //
        // Both members are always present, including for a recipe with no strings - where they
        // read `""` and `0`. That pair is not ambiguous, because `parseStrings()` accepts the two
        // together or neither, so an empty path always means "this package positions nothing".
        // Emitting the members conditionally would instead give text reports two shapes, and a
        // reader comparing two of them would have to establish which shape they were looking at
        // before reading either.
        static_cast<void>(options.set("font", json::Value::string(fontPackage)));
        static_cast<void>(options.set("strings", json::Value::integer(static_cast<std::int64_t>(strings.size()))));
        if (wrap.has_value()) {
            // Emitted only when present, so a recipe without `[wrap]` keeps the report it had.
            // The widths are recorded: they are what decided where every line broke.
            static_cast<void>(options.set("lineAdvance", json::Value::integer(wrap->lineAdvance)));
            std::vector<json::Value> wrapped;
            for (std::size_t i = 0; i < wrap->keys.size(); ++i) {
                json::Value entry = json::Value::emptyObject();
                static_cast<void>(entry.set("key", json::Value::string(wrap->keys[i])));
                static_cast<void>(entry.set("maxWidth", json::Value::integer(wrap->maxWidths[i])));
                if (i < wrap->elideAtLines.size() && wrap->elideAtLines[i] != 0) {
                    static_cast<void>(entry.set("elideAtLines", json::Value::unsignedInteger(wrap->elideAtLines[i])));
                }
                wrapped.push_back(std::move(entry));
            }
            static_cast<void>(options.set("wrap", json::Value::array(std::move(wrapped))));
        }
        if (breaks.has_value()) {
            // Emitted only when present, so a recipe without `[breaks]` keeps the report it had. The offsets are what decided every Thai line.
            std::vector<json::Value> committed;
            for (std::size_t i = 0; i < breaks->keys.size(); ++i) {
                json::Value entry = json::Value::emptyObject();
                static_cast<void>(entry.set("key", json::Value::string(breaks->keys[i])));
                static_cast<void>(entry.set("digest", json::Value::string(breaks->digests[i])));
                std::vector<json::Value> at;
                for (const std::size_t offset : breaks->offsets[i]) {
                    at.push_back(json::Value::unsignedInteger(offset));
                }
                static_cast<void>(entry.set("offsets", json::Value::array(std::move(at))));
                committed.push_back(std::move(entry));
            }
            static_cast<void>(options.set("breaks", json::Value::array(std::move(committed))));
        }
        if (!fontOverrides.empty()) {
            std::vector<json::Value> overridden;
            for (const FontOverride& entry : fontOverrides) {
                json::Value value = json::Value::emptyObject();
                static_cast<void>(value.set("key", json::Value::string(entry.key)));
                static_cast<void>(value.set("font", json::Value::string(entry.fontPackage)));
                overridden.push_back(std::move(value));
            }
            static_cast<void>(options.set("fonts", json::Value::array(std::move(overridden))));
        }
        // #496. Members of a recipe that has them, so one without keeps the report it had. The words and the
        // translations are the recipe's own content, under its recorded digest.
        if (!numberFormat.empty()) {
            std::vector<json::Value> points;
            for (const char32_t point : numberFormat) {
                points.push_back(json::Value::unsignedInteger(point));
            }
            static_cast<void>(options.set("numberFormat", json::Value::array(std::move(points))));
        }
        if (!messages.empty()) {
            static_cast<void>(options.set("messages", json::Value::unsignedInteger(messages.size())));
        }
        if (firstWeekday.has_value()) {
            static_cast<void>(options.set("firstWeekday", json::Value::unsignedInteger(*firstWeekday)));
        }
        if (!unitTable.empty()) {
            static_cast<void>(options.set("unitTable", json::Value::string(unitTable)));
        }
    }
    if (font.has_value()) {
        // Every resolved knob, because ADR-007's rule is that a silently changed default must not
        // leave every report looking unchanged. The charset is recorded as its ranges rather than
        // as a count: two different ranges can total the same number of code points.
        static_cast<void>(options.set("source", json::Value::string(font->source)));
        static_cast<void>(options.set("pixelSize", json::Value::integer(font->pixelSize)));
        if (font->maxPages != 0) {
            static_cast<void>(options.set("pageWidth", json::Value::integer(font->pageWidth)));
            static_cast<void>(options.set("pageHeight", json::Value::integer(font->pageHeight)));
            static_cast<void>(options.set("maxPages", json::Value::integer(font->maxPages)));
        }
        std::vector<json::Value> localeValues;
        for (const std::string& tag : font->locales) {
            localeValues.push_back(json::Value::string(tag));
        }
        static_cast<void>(options.set("locales", json::Value::array(std::move(localeValues))));
        std::vector<json::Value> rangeValues;
        for (const CharsetRange& range : font->charset) {
            json::Value entry = json::Value::emptyObject();
            static_cast<void>(entry.set("name", json::Value::string(range.name)));
            static_cast<void>(entry.set("first", json::Value::integer(range.first)));
            static_cast<void>(entry.set("last", json::Value::integer(range.last)));
            rangeValues.push_back(std::move(entry));
        }
        static_cast<void>(options.set("charset", json::Value::array(std::move(rangeValues))));
        if (!font->marks.empty()) {
            std::vector<json::Value> markValues;
            for (const CharsetRange& range : font->marks) {
                json::Value entry = json::Value::emptyObject();
                static_cast<void>(entry.set("name", json::Value::string(range.name)));
                static_cast<void>(entry.set("first", json::Value::integer(range.first)));
                static_cast<void>(entry.set("last", json::Value::integer(range.last)));
                markValues.push_back(std::move(entry));
            }
            static_cast<void>(options.set("marks", json::Value::array(std::move(markValues))));
        }
        if (!font->fallback.empty()) {
            // The order is the resolution order, so it is recorded as written.
            std::vector<json::Value> faces;
            for (const std::string& path : font->fallback) {
                faces.push_back(json::Value::string(path));
            }
            static_cast<void>(options.set("fallback", json::Value::array(std::move(faces))));
        }
        if (!font->kerningSource.empty()) {
            static_cast<void>(options.set("kerningSource", json::Value::string(font->kerningSource)));
        }
        if (!font->shapingTexts.empty()) {
            std::vector<json::Value> texts;
            for (const std::string& path : font->shapingTexts) {
                texts.push_back(json::Value::string(path));
            }
            static_cast<void>(options.set("shapingTexts", json::Value::array(std::move(texts))));
        }
        if (!font->subsetTexts.empty()) {
            std::vector<json::Value> texts;
            for (const std::string& path : font->subsetTexts) {
                texts.push_back(json::Value::string(path));
            }
            std::vector<json::Value> dynamicValues;
            for (const CharsetRange& range : font->dynamic) {
                json::Value entry = json::Value::emptyObject();
                static_cast<void>(entry.set("name", json::Value::string(range.name)));
                static_cast<void>(entry.set("first", json::Value::integer(range.first)));
                static_cast<void>(entry.set("last", json::Value::integer(range.last)));
                dynamicValues.push_back(std::move(entry));
            }
            static_cast<void>(options.set("subsetTexts", json::Value::array(std::move(texts))));
            static_cast<void>(options.set("dynamic", json::Value::array(std::move(dynamicValues))));
        }
    }
    return options;
}

std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    std::vector<std::byte> bytes;
    std::array<char, 8192> buffer{};
    while (file.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) ||
           file.gcount() > 0) {
        const auto read = static_cast<std::size_t>(file.gcount());
        const auto* start = reinterpret_cast<const std::byte*>(buffer.data());
        bytes.insert(bytes.end(), start, start + read);
        if (file.eof()) {
            break;
        }
    }
    if (file.bad()) {
        return std::nullopt;
    }
    return bytes;
}

std::uint32_t FontSpec::codePointCount() const noexcept {
    std::uint32_t total = 0;
    for (const CharsetRange& range : charset) {
        total += range.count();
    }
    for (const CharsetRange& range : marks) {
        total += range.count();
    }
    return total;
}

namespace {

/// A Hebrew point: the vowel points, the dagesh and rafe, the shin and sin dots and the qamats qatan (ADR-088). The
/// cantillation marks (U+0591..U+05AF) and the upper and lower dots (U+05C4, U+05C5) are outside it.
[[nodiscard]] constexpr bool isHebrewMark(char32_t point) noexcept {
    return (point >= 0x05B0 && point <= 0x05BD) || point == 0x05BF || point == 0x05C1 || point == 0x05C2 || point == 0x05C7;
}

/// An Arabic vowel sign: fathatan to sukun (ADR-088). The maddah and hamza signs (U+0653..U+0655) compose into letters
/// and are not admitted on their own.
[[nodiscard]] constexpr bool isArabicMark(char32_t point) noexcept {
    return point >= 0x064B && point <= 0x0652;
}

/// A combining mark the baker positions: the generic block (ADR-039), Hebrew points and Arabic vowel signs (ADR-088).
[[nodiscard]] constexpr bool isMark(char32_t point) noexcept {
    return (point >= 0x0300 && point <= 0x036F) || isHebrewMark(point) || isArabicMark(point);
}

/// Whether the baker positions `mark`: the grapheme joiner and the double diacritics, which span two bases, are not
/// placed by one anchor and stay refused.
[[nodiscard]] constexpr bool isPositionableMark(char32_t mark) noexcept {
    return isMark(mark) && mark != 0x034F && !(mark >= 0x035C && mark <= 0x0362);
}

/// A mark of the generic block, which belongs to a Latin, Greek or Cyrillic letter, as distinct from a Hebrew or Arabic one.
[[nodiscard]] constexpr bool isGenericMark(char32_t mark) noexcept {
    return mark >= 0x0300 && mark <= 0x036F;
}

/// Reads the optional `[atlas]` table: power-of-two page edges and a page bound the product declares (#452).
[[nodiscard]] bool parsePages(const toml::Document& document, FontSpec& spec, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("atlas");
    if (table == nullptr) {
        return true;
    }
    std::int64_t width  = 0;
    std::int64_t height = 0;
    std::int64_t pages  = 0;
    try {
        width  = table->require("pageWidth").asInteger();
        height = table->require("pageHeight").asInteger();
        pages  = table->require("maxPages").asInteger();
    } catch (const toml::TomlError& error) {
        report(diagnostics,
               std::string{recipePath},
               error.line(),
               recipePagesMalformed,
               error.what(),
               "[atlas] needs 'pageWidth', 'pageHeight' and 'maxPages'.");
        return false;
    }
    const auto edge = [](std::int64_t value) {
        return value >= atlas::minimumAtlasEdge && value <= 4096 && std::has_single_bit(static_cast<std::uint64_t>(value));
    };
    if (!edge(width) || !edge(height) || pages < 1 || pages > fontpkg::maxAtlasPages || height * pages > 4096) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipePagesMalformed,
               std::format("[atlas] asks for {} pages of {}x{}", pages, width, height),
               "Page edges are powers of two from 64 to 4096, maxPages is 1..16, and all pages stacked are at most 4096 rows.");
        return false;
    }
    spec.pageWidth  = static_cast<std::uint32_t>(width);
    spec.pageHeight = static_cast<std::uint32_t>(height);
    spec.maxPages   = static_cast<std::uint32_t>(pages);
    return true;
}

/// Reads the optional `[marks]` table, shaped like `[charset]`, into `spec.marks`.
[[nodiscard]] bool parseMarks(const toml::Document& document, FontSpec& spec, std::string_view recipePath,
                              std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("marks");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::size_t line, std::string message) {
        report(diagnostics, std::string{recipePath}, line, recipeCharsetMalformed, std::move(message),
               "[marks] takes ascending, disjoint ranges of combining marks in U+0300..U+036F.");
        return false;
    };
    try {
        const auto names  = table->require("names").asArray();
        const auto firsts = table->require("firstCodePoints").asArray();
        const auto lasts  = table->require("lastCodePoints").asArray();
        if (names.empty() || names.size() != firsts.size() || names.size() != lasts.size()) {
            return refuse(0, "[marks] needs three non-empty arrays of equal length");
        }
        char32_t previous = 0;
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::int64_t first = firsts[i].asInteger();
            const std::int64_t last  = lasts[i].asInteger();
            if (first < 0x0300 || last > 0x036F || first > last || static_cast<char32_t>(first) <= previous) {
                return refuse(0, std::format("[marks] range {} ({}..{}) is not an ascending range of combining marks", i, first, last));
            }
            for (std::int64_t point = first; point <= last; ++point) {
                const auto mark = static_cast<char32_t>(point);
                if (!isPositionableMark(mark)) {
                    return refuse(0, std::format("[marks] cannot take U+{:04X}", static_cast<std::uint32_t>(mark)));
                }
            }
            previous = static_cast<char32_t>(last);
            spec.marks.push_back(CharsetRange{.name = names[i].asString(), .first = static_cast<char32_t>(first), .last = previous});
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.line(), error.what());
    }
    return true;
}

/// Reads the optional `[subset]` table (#453): the text recipes and the dynamic ranges, each range inside `[charset]`.
[[nodiscard]] bool parseSubset(const toml::Document& document, FontSpec& spec, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("subset");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::size_t line, std::string message) {
        report(diagnostics,
               std::string{recipePath},
               line,
               recipeSubsetMalformed,
               std::move(message),
               "[subset] takes 'texts', and 'names', 'firstCodePoints' and 'lastCodePoints' for the dynamic ranges inside [charset].");
        return false;
    };
    try {
        for (const toml::Value& value : table->require("texts").asArray()) {
            if (std::ranges::find(spec.subsetTexts, value.asString()) != spec.subsetTexts.end()) {
                return refuse(0, std::format("[subset] lists '{}' twice", value.asString()));
            }
            spec.subsetTexts.push_back(value.asString());
        }
        const auto names  = table->require("names").asArray();
        const auto firsts = table->require("firstCodePoints").asArray();
        const auto lasts  = table->require("lastCodePoints").asArray();
        if (spec.subsetTexts.empty() || names.empty() || names.size() != firsts.size() || names.size() != lasts.size()) {
            return refuse(0, "[subset] needs a non-empty 'texts' and three non-empty arrays of equal length");
        }
        std::int64_t previous = -1;
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::int64_t first = firsts[i].asInteger();
            const std::int64_t last  = lasts[i].asInteger();
            if (first <= previous || first > last || last > 0x10FFFF) {
                return refuse(0, std::format("[subset] range {} ({}..{}) is not ascending and disjoint", i, first, last));
            }
            previous = last;
            for (std::int64_t point = first; point <= last; ++point) {
                const auto scalar = static_cast<char32_t>(point);
                if (std::ranges::none_of(spec.charset, [scalar](const CharsetRange& range) { return scalar >= range.first && scalar <= range.last; })) {
                    return refuse(0, std::format("[subset] declares U+{:04X}, which [charset] does not approve", static_cast<std::uint32_t>(scalar)));
                }
            }
            spec.dynamic.push_back(CharsetRange{.name = names[i].asString(), .first = static_cast<char32_t>(first), .last = static_cast<char32_t>(last)});
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.line(), error.what());
    }
    return true;
}

/// Reads the optional `[fallback]` table (#454): `sources`, the further faces in resolution order.
[[nodiscard]] bool parseFallback(const toml::Document& document, FontSpec& spec, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("fallback");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::size_t line, std::string message) {
        report(diagnostics,
               std::string{recipePath},
               line,
               recipeFallbackMalformed,
               std::move(message),
               "[fallback] takes 'sources', a non-empty list of further .ttf paths, each once and none the [package] source.");
        return false;
    };
    try {
        for (const toml::Value& value : table->require("sources").asArray()) {
            const std::string path = value.asString();
            if (path.empty() || path == spec.source || std::ranges::find(spec.fallback, path) != spec.fallback.end()) {
                return refuse(0, std::format("[fallback] names '{}', which is empty or already in the chain", path));
            }
            spec.fallback.push_back(path);
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.line(), error.what());
    }
    if (spec.fallback.empty()) {
        return refuse(0, "[fallback] lists no source");
    }
    return true;
}

/// Reads the optional `[kerning]` table (ADR-086): `source`, one of "gpos", "kern" and "none".
[[nodiscard]] bool parseKerning(const toml::Document& document, FontSpec& spec, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("kerning");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::size_t line, std::string message) {
        report(diagnostics, std::string{recipePath}, line, kerningUnusable, std::move(message),
               "[kerning] takes 'source', one of \"gpos\", \"kern\" and \"none\". Without the table the font's own tables decide.");
        return false;
    };
    try {
        const std::string source = table->require("source").asString();
        if (source != "gpos" && source != "kern" && source != "none") {
            return refuse(0, std::format("[kerning] source '{}' is none of \"gpos\", \"kern\" and \"none\"", source));
        }
        spec.kerningSource = source;
    } catch (const toml::TomlError& error) {
        return refuse(error.line(), error.what());
    }
    return true;
}

/// Reads the optional `[shaping]` table (ADR-065): `texts`, the text recipes whose strings' `GSUB` substitutions this
/// font bakes glyph-keyed records for. A `[subset]` font does that for its subset texts already.
[[nodiscard]] bool parseShaping(const toml::Document& document, FontSpec& spec, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("shaping");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::size_t line, std::string message) {
        report(diagnostics, std::string{recipePath}, line, recipeShapingMalformed, std::move(message),
               "[shaping] takes 'texts', a non-empty list of text recipe paths, each once and none a [subset] text.");
        return false;
    };
    try {
        for (const toml::Value& value : table->require("texts").asArray()) {
            const std::string path = value.asString();
            if (path.empty() || std::ranges::find(spec.shapingTexts, path) != spec.shapingTexts.end()
                || std::ranges::find(spec.subsetTexts, path) != spec.subsetTexts.end()) {
                return refuse(0, std::format("[shaping] names '{}', which is empty or already listed", path));
            }
            spec.shapingTexts.push_back(path);
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.line(), error.what());
    }
    if (spec.shapingTexts.empty()) {
        return refuse(0, "[shaping] lists no text");
    }
    return true;
}

/// Reads the `[charset]` parallel arrays and the `[locales]` list into a FontSpec.
///
/// Parallel arrays rather than an array of tables because mdux.tools.toml implements a subset with
/// no `[[table]]` support - the same shape recipes/model/ecg-demo.toml uses for its layers. Entry
/// N of each array describes range N, so a length mismatch is rejected by name rather than
/// silently truncating to the shortest array and baking a charset nobody asked for.
[[nodiscard]] std::optional<FontSpec> parseFontSpec(const toml::Document& document, const toml::Table& package,
                                                    std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    FontSpec     spec;
    std::int64_t declaredPixelSize = 0;
    try {
        spec.source       = package.require("source").asString();
        declaredPixelSize = package.require("pixelSize").asInteger();
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember, error.what(),
               "A font recipe needs [package] 'source' and 'pixelSize'.");
        return std::nullopt;
    }
    if (spec.source.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeMissingMember, "[package] source is empty");
        return std::nullopt;
    }
    // Range-check the value TOML actually parsed, in its own width, *before* narrowing. Casting
    // the int64 to uint32 first would let -4294967280 and 4294967312 both arrive as 16 and bake
    // successfully at a size nobody wrote, which is worse than a rejected recipe because the
    // artifact would look deliberate.
    if (declaredPixelSize <= 0 || declaredPixelSize > static_cast<std::int64_t>(raster::maxPixelSize)) {
        // Its own code, not the charset's: an author who mistyped a size should not be sent to
        // look at [charset]. That was the whole argument for having distinct TXT codes.
        report(diagnostics, std::string{recipePath}, 0, recipePixelSizeInvalid,
               std::format("[package] pixelSize {} is outside 1..{}", declaredPixelSize, raster::maxPixelSize));
        return std::nullopt;
    }
    spec.pixelSize = static_cast<std::uint32_t>(declaredPixelSize);

    if (const toml::Table* locales = document.table("locales"); locales != nullptr) {
        try {
            for (const toml::Value& value : locales->require("ids").asArray()) {
                spec.locales.push_back(value.asString());
            }
        } catch (const toml::TomlError& error) {
            report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember, error.what());
            return std::nullopt;
        }
    }
    if (spec.locales.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeEmptyLocale,
               "a font recipe declares no locales",
               "Add [locales] with an 'ids' array. A font containing a glyph is not the same as "
               "a font approved for a locale.");
        return std::nullopt;
    }
    // Every entry, not just the list. A text recipe's single locale must be non-empty, and a font
    // recipe's list had no equivalent check - so `ids = [""]` passed and emitted `"locales": [""]`,
    // which reads downstream as a locale rather than as the mistake it is. Duplicates are refused
    // for the same reason: a second identical approval records nothing and only invites a reader
    // to wonder what distinguishes them.
    for (std::size_t i = 0; i < spec.locales.size(); ++i) {
        if (spec.locales[i].empty()) {
            report(diagnostics, std::string{recipePath}, 0, recipeEmptyLocale,
                   std::format("[locales] entry {} is empty", i),
                   "Use a BCP 47 tag such as 'en-US'.");
            return std::nullopt;
        }
        if (std::ranges::find(spec.locales.begin(), spec.locales.begin() + static_cast<std::ptrdiff_t>(i), spec.locales[i])
            != spec.locales.begin() + static_cast<std::ptrdiff_t>(i)) {
            report(diagnostics, std::string{recipePath}, 0, recipeEmptyLocale,
                   std::format("[locales] lists '{}' more than once", spec.locales[i]));
            return std::nullopt;
        }
    }

    const toml::Table* charset = document.table("charset");
    if (charset == nullptr) {
        return std::nullopt;  // not a font recipe at all; the caller decides what that means
    }
    std::vector<std::string>   names;
    std::vector<std::int64_t>  firsts;
    std::vector<std::int64_t>  lasts;
    try {
        for (const toml::Value& v : charset->require("names").asArray())
            names.push_back(v.asString());
        for (const toml::Value& v : charset->require("firstCodePoints").asArray())
            firsts.push_back(v.asInteger());
        for (const toml::Value& v : charset->require("lastCodePoints").asArray())
            lasts.push_back(v.asInteger());
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeCharsetMalformed, error.what(),
               "[charset] needs 'names', 'firstCodePoints' and 'lastCodePoints' arrays of equal length.");
        return std::nullopt;
    }
    if (names.size() != firsts.size() || names.size() != lasts.size()) {
        report(diagnostics, std::string{recipePath}, 0, recipeCharsetMalformed,
               std::format("[charset] arrays differ in length: names={}, firstCodePoints={}, lastCodePoints={}", names.size(),
                           firsts.size(), lasts.size()),
               "Entry N of each array describes range N, so all three must be the same length.");
        return std::nullopt;
    }
    if (names.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeCharsetMalformed, "[charset] declares no ranges");
        return std::nullopt;
    }
    constexpr std::int64_t surrogateFirst = 0xD800;
    constexpr std::int64_t surrogateLast   = 0xDFFF;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (firsts[i] < 0 || lasts[i] < 0 || firsts[i] > lasts[i] || lasts[i] > 0x10FFFF) {
            report(diagnostics, std::string{recipePath}, 0, recipeCharsetMalformed,
                   std::format("[charset] range '{}' is not an ascending pair inside Unicode: {}..{}", names[i], firsts[i], lasts[i]));
            return std::nullopt;
        }
        // U+D800..U+DFFF are UTF-16 surrogate code *points*, not scalar values: they exist only to
        // encode astral characters as pairs and can never be a character in their own right. A
        // package listing one would be describing a glyph for something that cannot appear in
        // text, so the range is refused rather than silently split.
        if (firsts[i] <= surrogateLast && lasts[i] >= surrogateFirst) {
            report(diagnostics, std::string{recipePath}, 0, recipeCharsetMalformed,
                   std::format("[charset] range '{}' ({}..{}) intersects the UTF-16 surrogate block U+D800..U+DFFF", names[i],
                               firsts[i], lasts[i]),
                   "Surrogates are not Unicode scalar values. Split the range around them.");
            return std::nullopt;
        }
        // The charset is what a dynamic control may compose on the device, which places no mark (ADR-039).
        if (firsts[i] <= 0x036F && lasts[i] >= 0x0300) {
            report(diagnostics, std::string{recipePath}, 0, recipeCharsetMalformed,
                   std::format("[charset] range '{}' ({}..{}) names combining marks", names[i], firsts[i], lasts[i]),
                   "Combining marks U+0300..U+036F belong in [marks].");
            return std::nullopt;
        }
        spec.charset.push_back(CharsetRange{.name  = names[i],
                                            .first = static_cast<char32_t>(firsts[i]),
                                            .last  = static_cast<char32_t>(lasts[i])});
    }

    // Ranges must not overlap each other. A code point covered twice is rasterised twice, takes
    // two atlas slots, and appears twice in `package.json`'s glyph list - so a consumer indexing
    // by code point gets an ambiguous package and the atlas grows for nothing. That is the same
    // reasoning that makes a missing glyph fatal: the package must describe the charset that was
    // asked for, and a duplicate makes it describe something else.
    //
    // Checked on a sorted copy so the diagnostic can name both ranges, while `spec.charset` keeps
    // the recipe's order - which is what package.json's glyph list is emitted in.
    std::vector<const CharsetRange*> sorted;
    sorted.reserve(spec.charset.size());
    for (const CharsetRange& range : spec.charset) {
        sorted.push_back(&range);
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const CharsetRange* a, const CharsetRange* b) noexcept { return a->first < b->first; });
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        if (sorted[i]->first <= sorted[i - 1]->last) {
            report(diagnostics, std::string{recipePath}, 0, recipeCharsetMalformed,
                   std::format("[charset] ranges '{}' ({}..{}) and '{}' ({}..{}) overlap", sorted[i - 1]->name,
                               static_cast<std::uint32_t>(sorted[i - 1]->first), static_cast<std::uint32_t>(sorted[i - 1]->last),
                               sorted[i]->name, static_cast<std::uint32_t>(sorted[i]->first),
                               static_cast<std::uint32_t>(sorted[i]->last)),
                   "Each code point must be named by exactly one range.");
            return std::nullopt;
        }
    }
    if (!parseMarks(document, spec, recipePath, diagnostics) || !parsePages(document, spec, recipePath, diagnostics)
        || !parseSubset(document, spec, recipePath, diagnostics) || !parseFallback(document, spec, recipePath, diagnostics)
        || !parseShaping(document, spec, recipePath, diagnostics) || !parseKerning(document, spec, recipePath, diagnostics)) {
        return std::nullopt;
    }
    return spec;
}

/**
 * @brief Reads an optional `[wrap]` table: `lineAdvance` (px), and parallel `keys` / `maxWidths`.
 *
 * Every key must name a `[strings]` key, and a width and the line advance must be positive. A
 * misspelt key is refused rather than ignored: ignoring it would bake a string on one line that the
 * author believed was wrapped, which is the silent failure this table exists to prevent.
 */
[[nodiscard]] bool parseWrap(const toml::Document& document, Recipe& recipe, std::string_view recipePath,
                             std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("wrap");
    if (table == nullptr) {
        return true;
    }
    WrapSpec spec;
    std::vector<std::string> keys;
    std::vector<std::int64_t> widths;
    try {
        const std::int64_t advance = table->require("lineAdvance").asInteger();
        if (advance <= 0 || advance > 1024) {
            report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                   std::format("[wrap] lineAdvance is {}, which is not in 1..1024", advance));
            return false;
        }
        spec.lineAdvance = static_cast<std::int32_t>(advance);
        keys             = table->require("keys").asStringArray();
        for (const toml::Value& v : table->require("maxWidths").asArray()) {
            widths.push_back(v.asInteger());
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeWrapMalformed, error.what(),
               "[wrap] needs 'lineAdvance' and parallel 'keys' and 'maxWidths' arrays.");
        return false;
    }
    if (keys.empty() || keys.size() != widths.size()) {
        report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
               std::format("[wrap] has {} keys and {} maxWidths", keys.size(), widths.size()),
               "The two arrays are parallel and non-empty.");
        return false;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const bool known = std::ranges::any_of(recipe.strings, [&](const TextString& s) { return s.key == keys[i]; });
        if (!known) {
            report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                   std::format("[wrap] names '{}', which is not a [strings] key", keys[i]));
            return false;
        }
        if (std::ranges::count(keys, keys[i]) != 1) {
            report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                   std::format("[wrap] names the key '{}' twice", keys[i]));
            return false;
        }
        if (widths[i] <= 0 || widths[i] > std::numeric_limits<std::int16_t>::max()) {
            report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                   std::format("[wrap] maxWidth for '{}' is {}, which is not in 1..32767", keys[i], widths[i]));
            return false;
        }
        spec.keys.push_back(keys[i]);
        spec.maxWidths.push_back(static_cast<std::int32_t>(widths[i]));
    }
    spec.elideAtLines.assign(spec.keys.size(), 0);
    recipe.wrap = std::move(spec);
    return true;
}

/**
 * @brief Reads an optional `[elide]` table: parallel `keys` / `maxLines` (#447).
 *
 * Every key must also be a `[wrap]` key - without a line width there is nothing to count lines
 * against - and is named once. The truncation it permits happens here, in the baker, and the run is
 * marked with it, so no screen can show a shortened string without having asked to.
 */
[[nodiscard]] bool parseElide(const toml::Document& document, Recipe& recipe, std::string_view recipePath,
                              std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("elide");
    if (table == nullptr) {
        return true;
    }
    std::vector<std::string> keys;
    std::vector<std::int64_t> limits;
    try {
        keys = table->require("keys").asStringArray();
        for (const toml::Value& v : table->require("maxLines").asArray()) {
            limits.push_back(v.asInteger());
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeWrapMalformed, error.what(),
               "[elide] needs parallel 'keys' and 'maxLines' arrays.");
        return false;
    }
    if (keys.empty() || keys.size() != limits.size()) {
        report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
               std::format("[elide] has {} keys and {} maxLines", keys.size(), limits.size()),
               "The two arrays are parallel and non-empty.");
        return false;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        std::size_t wrapped = 0;
        const bool  known   = recipe.wrap.has_value() && std::ranges::find(recipe.wrap->keys, keys[i]) != recipe.wrap->keys.end();
        if (known) {
            wrapped = static_cast<std::size_t>(std::ranges::find(recipe.wrap->keys, keys[i]) - recipe.wrap->keys.begin());
        }
        if (!known || std::ranges::count(keys, keys[i]) != 1 || limits[i] <= 0 || limits[i] > 1024) {
            report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                   std::format("[elide] entry '{}' with maxLines {} is not usable", keys[i], limits[i]),
                   "Each key is a [wrap] key, named once, with maxLines in 1..1024.");
            return false;
        }
        recipe.wrap->elideAtLines[wrapped] = static_cast<std::uint32_t>(limits[i]);
    }
    return true;
}

/**
 * @brief Reads an optional `[breaks]` table: parallel `keys`, `digests` and `offsets` (#556, ADR-090 decision 6).
 *
 * `offsets[i]` is the text form `"3,9,14"` of the code point offsets where a line of `keys[i]` may begin, `digests[i]` the
 * SHA-256 of that string's normalised text. Each key is a `[wrap]` key naming a string that holds Thai, once. Whether the offsets are
 * safe for the string is checked when the string is broken, with the digest, so that a list committed for another text is refused.
 */
[[nodiscard]] bool parseBreaks(const toml::Document& document, Recipe& recipe, std::string_view recipePath,
                               std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("breaks");
    if (table == nullptr) {
        return true;
    }
    BreakSpec spec;
    try {
        spec.keys    = table->require("keys").asStringArray();
        spec.digests = table->require("digests").asStringArray();
        for (const std::string& list : table->require("offsets").asStringArray()) {
            thaibreak::Refusal refusal;
            auto               parsed = thaibreak::parseOffsets(list, refusal);
            if (!parsed.has_value()) {
                report(diagnostics, std::string{recipePath}, 0, thaibreak::codeOf(refusal.reason), "[breaks] offsets: " + refusal.message,
                       "Each entry of 'offsets' is comma-separated decimal offsets, strictly increasing, such as \"3,9,14\".");
                return false;
            }
            spec.offsets.push_back(std::move(*parsed));
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeWrapMalformed, error.what(),
               "[breaks] needs parallel 'keys', 'digests' and 'offsets' arrays.");
        return false;
    }
    if (spec.keys.empty() || spec.keys.size() != spec.digests.size() || spec.keys.size() != spec.offsets.size()) {
        report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
               std::format("[breaks] has {} keys, {} digests and {} offsets", spec.keys.size(), spec.digests.size(), spec.offsets.size()),
               "The three arrays are parallel and non-empty.");
        return false;
    }
    for (std::size_t i = 0; i < spec.keys.size(); ++i) {
        const bool wrapped = recipe.wrap.has_value() && std::ranges::find(recipe.wrap->keys, spec.keys[i]) != recipe.wrap->keys.end();
        const auto text    = std::ranges::find(recipe.strings, spec.keys[i], &TextString::key);
        const bool digest  = spec.digests[i].size() == 64 &&
                            std::ranges::all_of(spec.digests[i], [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
        if (!wrapped || text == recipe.strings.end() || std::ranges::count(spec.keys, spec.keys[i]) != 1 || !digest) {
            report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                   std::format("[breaks] entry '{}' names no wrapped string, names one twice, or has a digest that is not 64 lower-case hexadecimal digits", spec.keys[i]),
                   "Each key is a [wrap] key, named once, with the SHA-256 of the string's normalised text.");
            return false;
        }
    }
    recipe.breaks = std::move(spec);
    return true;
}

/**
 * @brief Reads the optional `[fonts]` table: parallel `keys` and `packages` (#452).
 *
 * A key listed here is positioned against that font package instead of `[package] font`. A wrapped key cannot be
 * listed: `[wrap]` states one line advance for the package, which belongs to the package's own font.
 */
[[nodiscard]] bool parseFonts(const toml::Document& document, Recipe& recipe, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("fonts");
    if (table == nullptr) {
        return true;
    }
    std::vector<std::string> keys;
    std::vector<std::string> packages;
    try {
        keys     = table->require("keys").asStringArray();
        packages = table->require("packages").asStringArray();
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeFontsMalformed, error.what(), "[fonts] needs parallel 'keys' and 'packages' arrays.");
        return false;
    }
    if (keys.empty() || keys.size() != packages.size()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeFontsMalformed,
               std::format("[fonts] has {} keys and {} packages", keys.size(), packages.size()),
               "The two arrays are parallel and non-empty.");
        return false;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const bool known    = std::ranges::any_of(recipe.strings, [&](const TextString& s) {
            return s.key == keys[i];
        });
        const bool repeated = std::ranges::find(keys.begin(), keys.begin() + static_cast<std::ptrdiff_t>(i), keys[i])
                              != keys.begin() + static_cast<std::ptrdiff_t>(i);
        const bool wrapped = recipe.wrap.has_value() && std::ranges::find(recipe.wrap->keys, keys[i]) != recipe.wrap->keys.end();
        if (!known || repeated || wrapped || packages[i].empty() || packages[i] == recipe.fontPackage) {
            report(diagnostics,
                   std::string{recipePath},
                   0,
                   recipeFontsMalformed,
                   std::format("[fonts] entry '{}' names no string, repeats one, is wrapped, or names the recipe's own font", keys[i]));
            return false;
        }
        recipe.fontOverrides.push_back(FontOverride{.key = keys[i], .fontPackage = packages[i]});
    }
    return true;
}

/**
 * @brief Reads a text recipe's `[strings]` table and its `[package] font` key into `recipe`.
 *
 * Both are optional together and required together. A recipe with neither is the S1 shape - a
 * package with no runs - which stays valid because a locale can legitimately have nothing to say
 * yet, and because every text package in this repository was that shape until #235. A recipe with
 * one and not the other is a half-written recipe, and saying so here is more useful than baking an
 * empty package and leaving the author to wonder where their strings went.
 */
[[nodiscard]] bool parseStrings(const toml::Document& document, const toml::Table& package, Recipe& recipe,
                                std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* strings = document.table("strings");
    const toml::Value* font    = package.find("font");

    if (strings == nullptr && font == nullptr) {
        return true;
    }
    if (strings == nullptr || font == nullptr) {
        report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
               strings == nullptr ? "recipe names a font package and has no [strings] table"
                                  : "recipe has a [strings] table and names no font package",
               "A run is a string positioned against a font package: neither is meaningful alone.");
        return false;
    }

    std::vector<std::string> keys;
    std::vector<std::string> values;
    try {
        recipe.fontPackage = font->asString();
        keys               = strings->require("keys").asStringArray();
        values             = strings->require("values").asStringArray();
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeStringsMalformed, error.what(),
               "[strings] needs parallel 'keys' and 'values' string arrays.");
        return false;
    }

    if (keys.size() != values.size()) {
        report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
               std::format("[strings] has {} keys and {} values", keys.size(), values.size()),
               "The two arrays are parallel: one value per key, in the same order.");
        return false;
    }
    if (keys.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
               "[strings] is present and empty",
               "Remove the table to bake a package with no runs, or give it a key.");
        return false;
    }

    for (std::size_t i = 0; i < keys.size(); ++i) {
        // Empty on either side, refused here rather than at schema validation. An empty key cannot
        // be named by `t("")`; an empty value would bake a zero-length run, which validates and
        // draws nothing, so a missing translation would ship as a blank label rather than as a
        // build failure. Both are recipe-authoring mistakes, and a diagnostic naming the index is
        // more actionable than a schema error at line 0.
        if (keys[i].empty()) {
            report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
                   std::format("[strings] key {} is empty", i));
            return false;
        }
        if (values[i].empty()) {
            report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
                   std::format("[strings] value for '{}' is empty", keys[i]),
                   "An empty translation bakes a run that draws nothing, which ships as a blank label.");
            return false;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (keys[j] == keys[i]) {
                report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
                       std::format("[strings] names the key '{}' twice", keys[i]),
                       "A key becomes a run id, which is unique within a package.");
                return false;
            }
        }
        recipe.strings.push_back(TextString{.key = keys[i], .text = values[i]});
    }
    return parseWrap(document, recipe, recipePath, diagnostics) && parseElide(document, recipe, recipePath, diagnostics)
           && parseBreaks(document, recipe, recipePath, diagnostics) && parseFonts(document, recipe, recipePath, diagnostics);
}

[[nodiscard]] std::optional<std::vector<char32_t>> decodeUtf8(std::string_view input);

/// Splits `a|b|c`; an empty word is kept so that the caller can refuse it.
[[nodiscard]] std::vector<std::string> splitWords(const std::string& list) {
    std::vector<std::string> words;
    for (std::size_t from = 0; !list.empty();) {
        const std::size_t bar = list.find('|', from);
        words.push_back(list.substr(from, bar == std::string::npos ? std::string::npos : bar - from));
        if (bar == std::string::npos) {
            break;
        }
        from = bar + 1;
    }
    return words;
}

[[nodiscard]] bool parseNumberFormat(const toml::Document& document, Recipe& recipe, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("numberFormat");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::string message) {
        report(diagnostics, std::string{recipePath}, 0, recipeFormatMalformed, std::move(message),
               "[numberFormat] needs 'decimal', 'group', 'minus' and 'zeroDigit', each one character.");
        return false;
    };
    std::u32string format;
    try {
        for (const std::string_view key : {"decimal", "group", "minus", "zeroDigit"}) {
            const auto decoded = decodeUtf8(table->require(key).asString());
            if (!decoded.has_value() || decoded->size() != 1) {
                return refuse(std::format("[numberFormat] '{}' is not one character", key));
            }
            format += decoded->front();
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.what());
    }
    recipe.numberFormat = std::move(format);
    return true;
}

/// `[calendar]`: the names and the field order of each locale-resolved clock format, turned into messages.
[[nodiscard]] bool parseCalendar(const toml::Document& document, Recipe& recipe, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const toml::Table* table = document.table("calendar");
    if (table == nullptr) {
        return true;
    }
    const auto refuse = [&](std::string message) {
        report(diagnostics, std::string{recipePath}, 0, recipeMessageMalformed, std::move(message),
               "[calendar] names 'formats' with one 'patterns' entry each, and the name lists those patterns use.");
        return false;
    };
    // The fields each format shows, each exactly once: a layout that dropped the day period of a 12-hour clock,
    // or the year of a date, would read as a different instant.
    struct Format {
        std::string_view                  name;
        std::array<std::string_view, 4> fields;
    };
    static constexpr std::array<Format, 4> known{{{"Time12", {"hour12", "minute", "second", "period"}},
                                                  {"DateNumeric", {"day", "month", "year", ""}},
                                                  {"DateAbbreviated", {"weekdayShort", "day", "monthShort", "year"}},
                                                  {"DateFull", {"weekday", "day", "monthName", "year"}}}};
    try {
        const auto formats  = table->require("formats").asStringArray();
        const auto patterns = table->require("patterns").asStringArray();
        if (formats.empty() || formats.size() != patterns.size()) {
            return refuse("[calendar] 'formats' and 'patterns' must be parallel and not empty");
        }
        for (std::size_t index = 0; index < formats.size(); ++index) {
            const auto format = std::ranges::find(known, formats[index], &Format::name);
            if (format == known.end()) {
                return refuse(std::format("[calendar] '{}' is not Time12, DateNumeric, DateAbbreviated or DateFull", formats[index]));
            }
            MessageSpec message{.key = "clock." + formats[index], .forms = {{.category = "other", .value = patterns[index]}}};
            if (std::ranges::any_of(recipe.messages, [&message](const MessageSpec& other) { return other.key == message.key; })) {
                return refuse(std::format("[calendar] lists '{}' twice", formats[index]));
            }
            for (const std::string_view field : format->fields) {
                if (field.empty()) {
                    continue;
                }
                const std::string placeholder = std::format("{{{}}}", field);
                const std::size_t first       = patterns[index].find(placeholder);
                if (first == std::string::npos || patterns[index].find(placeholder, first + 1) != std::string::npos) {
                    return refuse(std::format("the '{}' pattern must hold {} exactly once", formats[index], placeholder));
                }
                MessageSlotSpec slot{.name = std::string{field}, .kind = "number", .pattern = field == "year" ? "####" : "##"};
                const auto      names = [&](std::string_view list, std::size_t count) {
                    slot.kind    = "variant";
                    slot.pattern = {};
                    slot.words   = table->require(list).asStringArray();
                    return slot.words.size() == count;
                };
                if ((field == "period" && !names("dayPeriods", 2)) || (field == "weekday" && !names("weekdays", 7))
                    || (field == "weekdayShort" && !names("weekdaysAbbreviated", 7)) || (field == "monthName" && !names("months", 12))
                    || (field == "monthShort" && !names("monthsAbbreviated", 12))) {
                    return refuse(std::format("the name list for {} does not hold one name per value", placeholder));
                }
                message.slots.push_back(std::move(slot));
            }
            recipe.messages.push_back(std::move(message));
        }
        // The words of the date controls (#489), all or none: a first day with no weekday names, or names with
        // no first day, could not draw a month.
        const bool day    = table->find("firstDay") != nullptr;
        const bool fields = table->find("fieldNames") != nullptr;
        const bool title  = table->find("monthTitle") != nullptr;
        if (day || fields || title) {
            if (!day || !fields || !title) {
                return refuse("[calendar] 'firstDay', 'fieldNames' and 'monthTitle' come together");
            }
            static constexpr std::array<std::string_view, 7> days{"monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"};
            const auto first = std::ranges::find(days, table->require("firstDay").asString());
            if (first == days.end()) {
                return refuse("[calendar] 'firstDay' is a day of the week in lower case, e.g. \"monday\"");
            }
            recipe.firstWeekday = static_cast<std::uint8_t>(first - days.begin());
            const auto words = [&](std::string_view list, std::size_t count, std::string_view name) -> std::optional<MessageSlotSpec> {
                MessageSlotSpec slot{.name = std::string{name}, .kind = "variant", .pattern = {}};
                slot.words = table->require(list).asStringArray();
                if (slot.words.size() != count) {
                    return std::nullopt;
                }
                return slot;
            };
            const auto add = [&](std::string key, std::string value, std::vector<MessageSlotSpec> slots) {
                MessageSpec message{.key = std::move(key), .forms = {{.category = "other", .value = std::move(value)}}};
                message.slots = std::move(slots);
                recipe.messages.push_back(std::move(message));
            };
            // Day, month, year, hour and minute, in that order whatever the locale: the screen decides the columns.
            const auto named    = words("fieldNames", 5, "field");
            const auto months   = words("months", 12, "monthName");
            const auto shorter  = words("monthsAbbreviated", 12, "monthShort");
            const auto weekdays = words("weekdaysAbbreviated", 7, "weekdayShort");
            if (!named || !months || !shorter || !weekdays) {
                return refuse("[calendar] a date control needs 5 'fieldNames', 12 'months', 12 'monthsAbbreviated' and 7 'weekdaysAbbreviated'");
            }
            const std::string heading = table->require("monthTitle").asString();
            for (const std::string_view placeholder : {std::string_view{"{monthName}"}, std::string_view{"{year}"}}) {
                const std::size_t at = heading.find(placeholder);
                if (at == std::string::npos || heading.find(placeholder, at + 1) != std::string::npos) {
                    return refuse(std::format("[calendar] 'monthTitle' must hold {} exactly once", placeholder));
                }
            }
            add("calendar.field", "{field}", {*named});
            add("calendar.month", "{monthName}", {*months});
            add("calendar.monthShort", "{monthShort}", {*shorter});
            add("calendar.weekday", "{weekdayShort}", {*weekdays});
            add("calendar.title", heading, {*months, MessageSlotSpec{.name = "year", .kind = "number", .pattern = "####"}});
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.what());
    }
    return true;
}

[[nodiscard]] bool parseMessages(const toml::Document& document, Recipe& recipe, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    const auto refuse = [&](std::string message) {
        report(diagnostics, std::string{recipePath}, 0, recipeMessageMalformed, std::move(message),
               "[messages] has parallel 'keys', 'forms' and 'values'; [slots] parallel 'messages', 'names', 'kinds', 'patterns', 'units' and 'words'.");
        return false;
    };
    const toml::Table* messages = document.table("messages");
    const toml::Table* slots    = document.table("slots");
    if (messages == nullptr) {
        return slots == nullptr ? parseCalendar(document, recipe, recipePath, diagnostics) : refuse("[slots] without [messages]");
    }
    try {
        const auto keys   = messages->require("keys").asStringArray();
        const auto forms  = messages->require("forms").asStringArray();
        const auto values = messages->require("values").asStringArray();
        if (const toml::Value* units = messages->find("unitTable"); units != nullptr) {
            recipe.unitTable = units->asString();
        }
        if (keys.empty() || forms.size() != keys.size() || values.size() != keys.size()) {
            return refuse("[messages] arrays are not parallel, or are empty");
        }
        for (std::size_t index = 0; index < keys.size(); ++index) {
            if (keys[index].empty() || keys[index].find('.') != std::string::npos || values[index].empty()
                || std::ranges::any_of(recipe.strings, [&](const TextString& entry) { return entry.key == keys[index]; })) {
                return refuse(std::format("message {} has an empty value, or a key that is empty, holds '.' or is also a string", index));
            }
            auto found = std::ranges::find(recipe.messages, keys[index], &MessageSpec::key);
            if (found == recipe.messages.end()) {
                found = recipe.messages.insert(recipe.messages.end(), MessageSpec{.key = keys[index]});
            } else if (std::ranges::any_of(found->forms, [&](const MessageForm& form) { return form.category == forms[index]; })) {
                return refuse(std::format("message '{}' gives the form '{}' twice", keys[index], forms[index]));
            }
            found->forms.push_back({.category = forms[index], .value = values[index]});
        }
        if (slots != nullptr) {
            const auto owners   = slots->require("messages").asStringArray();
            const auto names    = slots->require("names").asStringArray();
            const auto kinds    = slots->require("kinds").asStringArray();
            const auto patterns = slots->require("patterns").asStringArray();
            const auto units    = slots->require("units").asStringArray();
            const auto words    = slots->require("words").asStringArray();
            if (names.size() != owners.size() || kinds.size() != owners.size() || patterns.size() != owners.size() || units.size() != owners.size()
                || words.size() != owners.size()) {
                return refuse("[slots] arrays are not parallel");
            }
            for (std::size_t index = 0; index < owners.size(); ++index) {
                const auto owner = std::ranges::find(recipe.messages, owners[index], &MessageSpec::key);
                const bool variant = kinds[index] == "variant";
                if (owner == recipe.messages.end() || names[index].empty() || (!variant && kinds[index] != "number" && kinds[index] != "count")
                    || std::ranges::any_of(owner->slots, [&](const MessageSlotSpec& slot) { return slot.name == names[index]; })) {
                    return refuse(std::format("slot {} names no message, repeats a name, or has an unknown kind", index));
                }
                MessageSlotSpec slot{.name = names[index], .kind = kinds[index], .pattern = patterns[index], .unit = units[index], .words = splitWords(words[index])};
                // The runtime's own limits: a longer pattern would bake and then refuse every value.
                if (slot.pattern.size() > mdux::medui::maxPatternLength
                    || static_cast<std::size_t>(std::ranges::count(slot.pattern, '#')) > mdux::medui::maxDigitsPerField) {
                    return refuse(std::format("slot '{}' of '{}' is longer than the runtime draws: at most {} digits in {} characters",
                                              names[index], owners[index], mdux::medui::maxDigitsPerField, mdux::medui::maxPatternLength));
                }
                const bool shaped = !slot.pattern.empty() && slot.pattern.front() == '#' && slot.pattern.back() == '#'
                                    && slot.pattern.find_first_not_of(kinds[index] == "count" ? "#" : "#.,") == std::string::npos;
                if (variant ? !slot.pattern.empty() || !slot.unit.empty() || slot.words.empty()
                                  || std::ranges::any_of(slot.words, [](const std::string& word) { return word.empty(); })
                            : !shaped || !slot.words.empty()) {
                    return refuse(std::format("slot '{}' of '{}' does not fit its kind: a number is '#' with '.' or ',' between, a count '#' only", names[index], owners[index]));
                }
                owner->slots.push_back(std::move(slot));
            }
        }
    } catch (const toml::TomlError& error) {
        return refuse(error.what());
    }
    return parseCalendar(document, recipe, recipePath, diagnostics);
}

}  // namespace

std::optional<Recipe> parseRecipe(std::string_view text, std::string_view recipePath,
                                   std::vector<cli::Diagnostic>& diagnostics) {
    toml::Document document{};
    try {
        document = toml::parse(text);
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeUnparsed, error.what(),
               "See tools/text/TextBake.cppm for the recipe format.");
        return std::nullopt;
    }

    const toml::Table* package = document.table("package");
    if (package == nullptr) {
        report(diagnostics, std::string{recipePath}, 0, recipeMissingMember,
               "recipe has no [package] table",
               "Add a [package] table with 'id', 'atlas' and 'locale' keys.");
        return std::nullopt;
    }

    Recipe recipe;

    // A recipe carrying [charset] is a *font* recipe: it bakes an atlas out of a TrueType file
    // rather than positioning runs against one somebody else baked. The two share everything
    // around the edges - report, digests, write and verify - so they share this function and
    // `run()`, and differ only in what fills the sidecar. Dispatching on [charset] keeps
    // mdux-textbake one tool with one CLI, which is what #160 asks for.
    const bool isFontRecipe = document.table("charset") != nullptr;

    try {
        recipe.id = package->require("id").asString();
        if (!isFontRecipe) {
            recipe.atlas = package->require("atlas").asString();
            recipe.locale = package->require("locale").asString();
        }
        if (const toml::Value* sidecar = package->find("sidecar"); sidecar != nullptr) {
            recipe.sidecar = sidecar->asString();
        } else if (isFontRecipe) {
            recipe.sidecar = "atlas.bin";
        }
    } catch (const toml::TomlError& error) {
        report(diagnostics, std::string{recipePath}, error.line(), recipeMissingMember,
               error.what());
        return std::nullopt;
    }

    if (isFontRecipe) {
        // A recipe carrying both forms is refused rather than resolved. Dispatching on [charset]
        // alone would make a font recipe that also had [strings] bake a perfectly valid font
        // package and silently drop every string - and a merge or a copy/paste is all it takes to
        // produce one. For a tool whose output is evidence, an artifact of the wrong kind that
        // passes every check is worse than a stopped build.
        if (document.table("strings") != nullptr || package->find("font") != nullptr) {
            report(diagnostics, std::string{recipePath}, 0, recipeFormAmbiguous,
                   "recipe carries both the font form ([charset]) and the text form ([strings] / 'font')",
                   "A recipe bakes an atlas or positions runs against one, never both. Split it in two.");
            return std::nullopt;
        }
        auto spec = parseFontSpec(document, *package, recipePath, diagnostics);
        if (!spec.has_value()) {
            return std::nullopt;
        }
        recipe.font = std::move(*spec);
    } else if (!parseStrings(document, *package, recipe, recipePath, diagnostics) || !parseNumberFormat(document, recipe, recipePath, diagnostics)
               || !parseMessages(document, recipe, recipePath, diagnostics)) {
        return std::nullopt;
    }
    if (!isFontRecipe && (!recipe.messages.empty() || !recipe.numberFormat.empty()) && recipe.fontPackage.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeMessageMalformed, "messages and a number format need a font package and [strings]");
        return std::nullopt;
    }

    if (!isFontRecipe && recipe.atlas.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeEmptyAtlas,
               "recipe's 'atlas' is empty",
               "A text package references a font package id produced by S4 (#160).");
        return std::nullopt;
    }
    if (!isFontRecipe && recipe.locale.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeEmptyLocale,
               "recipe's 'locale' is empty",
               "Use a BCP 47 tag such as 'en-US'. An unlocalized text package is not meaningful.");
        return std::nullopt;
    }
    // `id` and `sidecar` get dedicated recipe-level checks (rather than falling through to schema
    // validation as generic TXT005 "assembled package is not valid") because both are recipe-authoring
    // mistakes and a fix hint at the recipe line is more actionable than one at schema line 0.
    if (recipe.id.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeEmptyId,
               "recipe's 'id' is empty",
               "The id is the <id> in generated/text/<id>/ and must be non-empty.");
        return std::nullopt;
    }
    if (recipe.sidecar.empty()) {
        report(diagnostics, std::string{recipePath}, 0, recipeSidecarPathHasSeparator,
               "recipe's 'sidecar' is empty; it must be a bare filename",
               "A sidecar sits beside package.json in generated/text/<id>/.");
        return std::nullopt;
    }
    if (recipe.sidecar.find('/') != std::string::npos ||
        recipe.sidecar.find('\\') != std::string::npos) {
        report(diagnostics, std::string{recipePath}, 0, recipeSidecarPathHasSeparator,
               "recipe's 'sidecar' contains a path separator; it must be a bare filename",
               "A sidecar sits beside package.json in generated/text/<id>/; a path would let it "
               "escape that directory.");
        return std::nullopt;
    }

    return recipe;
}

// ---------------------------------------------------------------------------
// run()
// ---------------------------------------------------------------------------

namespace {

/// One baked glyph, carrying everything the package records about it.
struct BakedGlyph {
    char32_t      codePoint{0};
    std::uint16_t glyphIndex{0};
    std::uint16_t advanceWidth{0};   ///< font units, as ADR-010 requires a baked glyph to carry
    std::int16_t  leftSideBearing{0};
    std::int32_t  bitmapOriginX{0};  ///< pixels, from the pen position to the bitmap's left edge
    std::int32_t  bitmapOriginY{0};  ///< pixels, from the baseline up to the bitmap's top edge
    raster::CoverageBitmap bitmap{};
    std::size_t            face{0};  ///< which face of the chain drew it (#454): 0 is the recipe's `source`
    bool shaped{false};  ///< glyph-keyed: reached only through `GSUB`
};

/// The line box of the first face of a chain, in whole pixels from the baseline, rounded outwards.
struct LineBox {
    std::int64_t ascent{0};
    std::int64_t descent{0};
};

[[nodiscard]] LineBox lineBoxOf(const truetype::Font& font, std::uint32_t pixelSize) noexcept {
    const auto up = [&](std::int64_t units) {
        return units <= 0 ? std::int64_t{0} : (units * static_cast<std::int64_t>(pixelSize) + font.unitsPerEm - 1) / font.unitsPerEm;
    };
    return LineBox{.ascent = up(font.ascender), .descent = up(-static_cast<std::int64_t>(font.descender))};
}

/// A fallback face's horizontal metric in the first face's font units, rounded half away from zero: a package has one
/// `unitsPerEm`, and every consumer scales an advance by it.
[[nodiscard]] std::int64_t toPrimaryUnits(std::int64_t units, std::uint16_t from, std::uint16_t to) noexcept {
    const std::int64_t scaled = units * to;
    return scaled >= 0 ? (scaled + from / 2) / from : -((-scaled + from / 2) / from);
}

/// Rasterises every code point the charset names, in recipe order.
///
/// Order matters and is the recipe's, not the font's: the packer sorts by size and then by id, so
/// its output does not depend on this order - but `package.json`'s glyph list is emitted in it,
/// and a reviewer reading a diff should see the charset they wrote.
///
/// `wanted` narrows what is rasterised (`[subset]`, #453); every code point of the ranges is still looked up, so an
/// approved repertoire the font cannot draw fails the bake whether or not a string reaches it today.
///
/// `faces` is the chain (#454): each code point is drawn by the first face that maps it, at the same pixel size and on
/// the same baseline, and one that no face maps fails the bake. There is no replacement glyph.
/// The OpenType language system a locale selects (ADR-065), empty for a script's default one.
[[nodiscard]] std::string_view languageSystemOf(std::string_view locale) noexcept {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 8> systems{{{"az", "AZE "},
                                                                                    {"bg", "BGR "},
                                                                                    {"ca", "CAT "},
                                                                                    {"mk", "MKD "},
                                                                                    {"mo", "MOL "},
                                                                                    {"ro", "ROM "},
                                                                                    {"sr", "SRB "},
                                                                                    {"tr", "TRK "}}};
    const std::string_view language = locale.substr(0, locale.find('-'));
    const auto             found    = std::ranges::find(systems, language, &std::pair<std::string_view, std::string_view>::first);
    return found == systems.end() ? std::string_view{} : found->second;
}

/// The script a code point decides for a substitution run, or nullopt for one that joins its neighbours'.
[[nodiscard]] constexpr std::optional<gsub::Script> substitutionScript(char32_t point) noexcept {
    if ((point >= U'A' && point <= U'Z') || (point >= U'a' && point <= U'z') || (point >= 0x00C0 && point <= 0x024F && point != 0x00D7 && point != 0x00F7)
        || (point >= 0x1E00 && point <= 0x1EFF)) {
        return gsub::Script::Latin;
    }
    if (point >= 0x0590 && point <= 0x05FF) {
        return gsub::Script::Hebrew;
    }
    if (point >= 0x0600 && point <= 0x06FF) {
        return gsub::Script::Arabic;
    }
    if (point >= 0x0370 && point <= 0x03FF) {
        return gsub::Script::Greek;
    }
    if (point >= 0x0400 && point <= 0x052F) {
        return gsub::Script::Cyrillic;
    }
    return std::nullopt;
}

/// One face's glyph for a code point: the first face of the chain that maps it.
struct FaceGlyph {
    std::size_t   face{0};
    std::uint16_t glyph{0};
};

[[nodiscard]] std::optional<FaceGlyph> faceGlyphFor(std::span<const truetype::Font> faces, char32_t point) {
    for (std::size_t face = 0; face < faces.size(); ++face) {
        if (const auto found = truetype::glyphForCodePoint(faces[face], point); found.has_value()) {
            return FaceGlyph{face, *found};
        }
    }
    return std::nullopt;
}

/// What the lookups see of a right-to-left line, which is as it was written: a character the
/// bidirectional algorithm mirrors ends a run, whatever the font draws it with, so that the substitution of a line
/// depends on its letters alone (`planShaping()` asks the same question of the string).
[[nodiscard]] std::optional<FaceGlyph> faceGlyphLogical(std::span<const truetype::Font> faces, char32_t point) {
    return bidi::isMirrored(point) ? std::nullopt : faceGlyphFor(faces, point);
}

/**
 * @brief Substitutes `points`, one script run at a time, with the lookups of `ccmp` and `locl`.
 *
 * `mapped[i]` is the face of the chain that draws `points[i]` and its glyph there, or nullopt for a code point none
 * draws, which ends a run, as a change of face does: a face's lookups see only its own glyphs. `substitutions` holds
 * one entry a face. The result carries, for each glyph, the position in `points` it came from.
 */
[[nodiscard]] std::optional<gsub::Refusal> substituteRuns(std::span<const gsub::Substitution> substitutions, std::string_view language,
                                                          std::span<const char32_t> points, std::span<const std::optional<FaceGlyph>> mapped,
                                                          std::vector<gsub::Glyph>& out, std::span<const joining::Form> forms = {},
                                                          bool tier2Only = false) {
    std::optional<gsub::Script> first;
    for (const char32_t point : points) {
        if (!first.has_value()) {
            first = substitutionScript(point);
        }
    }
    gsub::Script             current = first.value_or(gsub::Script::Latin);
    std::size_t              face = 0;
    std::vector<gsub::Glyph> run;
    std::optional<gsub::Refusal> refusal;
    const auto flush = [&] {
        if (!run.empty() && !refusal.has_value()) {
            // `tier2Only`: a right-to-left locale substitutes its Arabic and Hebrew, and leaves the Latin of a value
            // as the pen walk draws it (ADR-088), as it always has.
            if (!tier2Only || current == gsub::Script::Arabic || current == gsub::Script::Hebrew) {
                refusal = substitutions[face].apply(current, language, run);
            }
            out.insert(out.end(), run.begin(), run.end());
        }
        run.clear();
    };
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto script = substitutionScript(points[i]);
        if (script.has_value() && *script != current) {
            flush();
            current = *script;
        }
        if (!mapped[i].has_value()) {
            flush();
            continue;
        }
        if (mapped[i]->face != face) {
            flush();
            face = mapped[i]->face;
        }
        run.push_back({.id = mapped[i]->glyph, .source = i, .substituted = false, .form = forms.empty() ? joining::Form::None : forms[i]});
    }
    flush();
    return refusal;
}

[[nodiscard]] std::optional<std::vector<BakedGlyph>> rasteriseCharset(std::span<const truetype::Font> faces, const FontSpec& spec,
                                                                      const std::set<char32_t>* wanted, const std::set<std::pair<std::size_t, std::uint16_t>>& shapedIds,
                                                                      std::string_view recipePath,
                                                                      std::vector<cli::Diagnostic>& diagnostics) {
    std::vector<BakedGlyph> baked;
    baked.reserve(spec.codePointCount());
    bool failed = false;

    const truetype::Font& primary = faces.front();
    const LineBox         box     = lineBoxOf(primary, spec.pixelSize);

    // Rasterises one glyph of one face: a code point of the charset, or with `shaped` a glyph only `GSUB` reaches.
    const auto bake = [&](char32_t point, std::size_t face, std::uint16_t glyph, bool shaped) {
        const truetype::Font& font = faces[face];
        const std::optional<std::uint16_t> glyphIndex{glyph};
        auto metrics = truetype::metricsFor(font, *glyphIndex);
        if (!metrics.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, fontUnparsed,
                   std::format("U+{:04X} (glyph {}): {}", static_cast<std::uint32_t>(point), *glyphIndex,
                               truetype::describe(metrics.error())));
            failed = true;
            return;
        }
        auto outline = truetype::parseGlyph(font, *glyphIndex);
        if (!outline.has_value()) {
            // Composites land here, which is the ADR-010 seam: the parser refuses them and
            // this is where an author is told which character could not be pre-baked.
            report(diagnostics, std::string{recipePath}, 0, codeFor(outline.error(), glyphOutlineRejected),
                   std::format("U+{:04X} (glyph {}): {}", static_cast<std::uint32_t>(point), *glyphIndex,
                               truetype::describe(outline.error())));
            failed = true;
            return;
        }

        // Translate the parser's outline into the rasteriser's own input type. This copy was
        // the trust-zone boundary made concrete until #116, when mdux.text.raster joined this
        // zone; the rasteriser could now name `truetype::GlyphPoint` directly. It is kept
        // because the decoupling is what would let the rasteriser move back into MduXCore if a
        // device path is ever built (see Raster.cppm), and the copy costs one pass per glyph
        // at build time.
        std::vector<raster::OutlinePoint> points;
        points.reserve(outline->points.size());
        for (const truetype::GlyphPoint& gp : outline->points) {
            points.push_back(raster::OutlinePoint{.x = gp.x, .y = gp.y, .onCurve = gp.onCurve});
        }
        // A glyph with no outline at all - the space, and every other blank - is recognised
        // here rather than sent to the rasteriser. `rasterise()` refuses an empty request with
        // `EmptyOutline`, and it is right to: an empty span is a caller mistake in every
        // context except this one, where it is the font correctly saying "this character
        // draws nothing". Encoding that knowledge in the baker keeps the rasteriser's contract
        // strict, and the alternative - having it return success for an empty request - would
        // make a genuinely malformed call indistinguishable from a space.
        //
        // The packer gives a zero-sized glyph a slot but no area, so the space still appears
        // in the package with its advance, which is the whole point of baking it.
        std::uint16_t advance = metrics->advanceWidth;
        std::int16_t  bearing = metrics->leftSideBearing;
        if (face != 0) {
            const std::int64_t scaledAdvance = toPrimaryUnits(advance, font.unitsPerEm, primary.unitsPerEm);
            const std::int64_t scaledBearing = toPrimaryUnits(bearing, font.unitsPerEm, primary.unitsPerEm);
            if (scaledAdvance > std::numeric_limits<std::uint16_t>::max() || scaledBearing < std::numeric_limits<std::int16_t>::min()
                || scaledBearing > std::numeric_limits<std::int16_t>::max()) {
                report(diagnostics, std::string{recipePath}, 0, fontUnparsed,
                       std::format("U+{:04X}: the fallback face's metrics do not fit the first face's units", static_cast<std::uint32_t>(point)));
                failed = true;
                return;
            }
            advance = static_cast<std::uint16_t>(scaledAdvance);
            bearing = static_cast<std::int16_t>(scaledBearing);
        }
        raster::CoverageBitmap coverage{};
        if (outline->points.empty() || outline->endPtsOfContours.empty()) {
            baked.push_back(BakedGlyph{.codePoint       = point,
                                       .glyphIndex      = *glyphIndex,
                                       .advanceWidth    = advance,
                                       .leftSideBearing = bearing,
                                       .bitmapOriginX   = 0,
                                       .bitmapOriginY   = 0,
                                       .bitmap          = std::move(coverage),
                                       .face            = face,
                                   .shaped          = shaped});
            return;
        }

        const raster::RasterRequest request{
            .outline    = raster::Outline{.points = points, .contourEnds = outline->endPtsOfContours},
            .unitsPerEm = font.unitsPerEm,
            .pixelSize  = spec.pixelSize};
        auto bitmap = raster::rasterise(request);
        if (!bitmap.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, glyphRasterFailed,
                   std::format("U+{:04X} (glyph {}): {}", static_cast<std::uint32_t>(point), *glyphIndex,
                               raster::describe(bitmap.error())));
            failed = true;
            return;
        }

        // A run has one baseline and one line advance, chosen for the first face: a fallback glyph must stay inside
        // that face's line box, or it would reach a neighbouring line or leave the box a budget was measured for.
        if (face != 0
            && (bitmap->originY > box.ascent || static_cast<std::int64_t>(bitmap->height) - bitmap->originY > box.descent)) {
            report(diagnostics, std::string{recipePath}, 0, fallbackOutsideLineBox,
                   std::format("U+{:04X} from fallback face {} reaches {} px above and {} px below the baseline; the line box is {} and {}",
                               static_cast<std::uint32_t>(point), face, bitmap->originY, static_cast<std::int64_t>(bitmap->height) - bitmap->originY,
                               box.ascent, box.descent),
                   "Choose a fallback face with compatible vertical proportions.");
            failed = true;
            return;
        }

        baked.push_back(BakedGlyph{.codePoint       = point,
                                   .glyphIndex      = *glyphIndex,
                                   .advanceWidth    = advance,
                                   .leftSideBearing = bearing,
                                   .bitmapOriginX   = bitmap->originX,
                                   .bitmapOriginY   = bitmap->originY,
                                   .bitmap          = std::move(*bitmap),
                                   .face            = face,
                                   .shaped          = shaped});
    };

    std::vector<CharsetRange> ranges = spec.charset;
    ranges.insert(ranges.end(), spec.marks.begin(), spec.marks.end());
    for (const CharsetRange& range : ranges) {
        for (char32_t point = range.first; point <= range.last; ++point) {
            std::size_t                  face = 0;
            std::optional<std::uint16_t> glyphIndex;
            for (; face < faces.size(); ++face) {
                if (const auto found = truetype::glyphForCodePoint(faces[face], point); found.has_value()) {
                    glyphIndex = *found;
                    break;
                }
            }
            if (!glyphIndex.has_value()) {
                // Fatal, not skipped. A recipe that names a character the font cannot draw is a
                // recipe with a mistake in it, and silently omitting the glyph would produce a
                // package whose charset does not match what was asked for - which the .medui
                // compiler (#15) would then trust.
                report(diagnostics, std::string{recipePath}, 0, charsetNotInFont,
                       std::format("range '{}': {} has no glyph for U+{:04X}", range.name,
                                   faces.size() == 1 ? std::string{"the font"} : std::format("none of the {} faces", faces.size()),
                                   static_cast<std::uint32_t>(point)),
                       "Narrow the range, or bake a font that covers it.");
                failed = true;
                continue;
            }
            if (face != 0 && isMark(point)) {
                report(diagnostics, std::string{recipePath}, 0, markFromFallbackFace,
                       std::format("U+{:04X} is a combining mark only a fallback face draws", static_cast<std::uint32_t>(point)),
                       "Marks are placed from the first face's anchors: narrow [marks], or make a face that draws them the source.");
                failed = true;
                continue;
            }
            if (wanted != nullptr && !wanted->contains(point)) {
                continue;
            }
            bake(point, face, *glyphIndex, false);
        }
    }
    for (const auto& [face, id] : shapedIds) {
        bake(0, face, id, true);
    }
    if (failed) {
        return std::nullopt;
    }
    return baked;
}

/// The slot for each glyph, indexed by the id the packer was given - which is the glyph's index
/// in `glyphs`. Built once and validated once, then shared.
///
/// It used to be rebuilt independently by the blit and by the JSON writer, and the two disagreed
/// about a missing id: one skipped it, the other called `.at()` and threw out of a baker whose
/// contract is to return diagnostics. Building it here gives both call sites the same guarantee -
/// every glyph has exactly one slot, that slot is at least as large as its bitmap, and it lies
/// inside the sheet - so neither has to decide what a violation means.
using SlotIndex = std::vector<const atlas::GlyphSlot*>;

[[nodiscard]] std::optional<SlotIndex> indexSlots(const atlas::AtlasLayout& layout, const std::vector<BakedGlyph>& glyphs,
                                                  std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    SlotIndex index(glyphs.size(), nullptr);
    for (const atlas::GlyphSlot& slot : layout.slots) {
        if (slot.id >= glyphs.size()) {
            report(diagnostics, std::string{recipePath}, 0, atlasPackingFailed,
                   std::format("the packer returned a slot for id {}, which is not a baked glyph", slot.id));
            return std::nullopt;
        }
        if (index[slot.id] != nullptr) {
            report(diagnostics, std::string{recipePath}, 0, atlasPackingFailed,
                   std::format("the packer returned two slots for glyph {}", slot.id));
            return std::nullopt;
        }
        index[slot.id] = &slot;
    }
    for (std::uint32_t id = 0; id < glyphs.size(); ++id) {
        if (index[id] == nullptr) {
            report(diagnostics, std::string{recipePath}, 0, atlasPackingFailed,
                   std::format("the packer returned no slot for glyph {}", id));
            return std::nullopt;
        }
        const atlas::GlyphSlot& slot   = *index[id];
        const auto&             bitmap = glyphs[id].bitmap;
        if (slot.width != bitmap.width || slot.height != bitmap.height) {
            report(diagnostics, std::string{recipePath}, 0, atlasPackingFailed,
                   std::format("glyph {}'s slot is {}x{} but its bitmap is {}x{}", id, slot.width, slot.height, bitmap.width,
                               bitmap.height));
            return std::nullopt;
        }
        if (static_cast<std::uint64_t>(slot.x) + slot.width > layout.width || static_cast<std::uint64_t>(slot.y) + slot.height > layout.height
            || slot.page >= layout.pageCount) {
            report(diagnostics, std::string{recipePath}, 0, atlasPackingFailed,
                   std::format("glyph {}'s slot at ({},{}) {}x{} leaves the {}x{} sheet", id, slot.x, slot.y, slot.width,
                               slot.height, layout.width, layout.height));
            return std::nullopt;
        }
    }
    return index;
}

/// Blits each glyph's coverage into the packed sheet. The sheet starts at zero - fully
/// transparent - so the padding between slots stays empty rather than carrying whatever the
/// allocator left there.
[[nodiscard]] std::vector<std::byte> composeAtlas(const atlas::AtlasLayout& layout, const std::vector<BakedGlyph>& glyphs,
                                                  const SlotIndex& slots) {
    std::vector<std::byte> sheet(static_cast<std::size_t>(layout.width) * layout.height * layout.pageCount, std::byte{0});
    for (std::uint32_t index = 0; index < glyphs.size(); ++index) {
        const atlas::GlyphSlot& slot   = *slots[index];
        const auto&             bitmap = glyphs[index].bitmap;
        // Driven by the bitmap's own extent, not the slot's. indexSlots() has already established
        // that they agree, so this is belt and braces - but it is the loop that indexes
        // `bitmap.coverage`, and a source read should be bounded by the source.
        for (std::uint32_t y = 0; y < bitmap.height; ++y) {
            for (std::uint32_t x = 0; x < bitmap.width; ++x) {
                const std::size_t src = static_cast<std::size_t>(y) * bitmap.width + x;
                const std::size_t dst = (static_cast<std::size_t>(slot.page) * layout.height + slot.y + y) * layout.width + (slot.x + x);
                sheet[dst]            = static_cast<std::byte>(bitmap.coverage[src]);
            }
        }
    }
    return sheet;
}

/// Assembles the governed `font::FontPackage` for this bake.
///
/// S4 emitted this JSON by hand because the baker landed before `mdux.font.schema` did. Going
/// through the governed type now is the point of S5: one definition, imported by both the baker
/// that writes a package and the runtime that reads one, rather than a writer and a reader that
/// could drift (ADR-008 decision 1, mirrored to text by ADR-010). `FontPackage::write()` also
/// validates, so a package this baker emits is one that passed the same checks a consumer applies
/// on the way in.
[[nodiscard]] fontpkg::FontPackage buildFontPackage(const Recipe& recipe, const truetype::Font& font,
                                                    const atlas::AtlasLayout& layout, const std::vector<BakedGlyph>& glyphs,
                                                    const SlotIndex& slots, std::string_view sidecarName,
                                                    std::span<const std::byte> sheet, std::vector<fontpkg::KerningPair> kerning) {
    const FontSpec& spec = *recipe.font;

    fontpkg::FontPackage package;
    package.id         = recipe.id;
    package.unitsPerEm = font.unitsPerEm;
    package.pixelSize  = spec.pixelSize;
    package.locales    = spec.locales;

    const auto digest    = evidence::sha256(sheet);
    const auto hex       = evidence::toHex(digest);
    package.atlas.path             = std::string{sidecarName};
    package.atlas.width            = layout.width;
    package.atlas.height           = layout.height;
    package.atlas.byteLength       = sheet.size();
    package.atlas.sha256           = std::string{hex.data(), hex.size()};
    package.atlas.occupancyPercent = layout.occupancyPercent();
    package.atlas.pageCount        = layout.pageCount;

    package.glyphs.reserve(glyphs.size());
    for (std::uint32_t index = 0; index < glyphs.size(); ++index) {
        const BakedGlyph&       glyph = glyphs[index];
        const atlas::GlyphSlot& slot  = *slots[index];
        package.glyphs.push_back(fontpkg::GlyphRecord{.codePoint       = glyph.codePoint,
                                                      .glyphIndex      = glyph.glyphIndex,
                                                      .advanceWidth    = glyph.advanceWidth,
                                                      .leftSideBearing = glyph.leftSideBearing,
                                                      .x               = slot.x,
                                                      .y               = slot.y,
                                                      .width           = slot.width,
                                                      .height          = slot.height,
                                                      .bitmapOriginX   = glyph.bitmapOriginX,
                                                      .bitmapOriginY   = glyph.bitmapOriginY,
                                                      .page            = slot.page,
                                                      .shaped          = glyph.shaped,
                                                      .face            = static_cast<std::uint8_t>(glyph.shaped ? glyph.face : 0)});
    }
    // The schema requires ascending code-point order so its find() can binary-search. The bake
    // walks the recipe's ranges in the order they were written, which is not necessarily sorted.
    // Glyph-keyed records follow the code-point ones, by glyph index (ADR-065).
    std::sort(package.glyphs.begin(), package.glyphs.end(), [](const fontpkg::GlyphRecord& a, const fontpkg::GlyphRecord& b) noexcept {
        return std::tuple{a.shaped, a.shaped ? 0U : static_cast<std::uint32_t>(a.codePoint), a.face, a.glyphIndex}
               < std::tuple{b.shaped, b.shaped ? 0U : static_cast<std::uint32_t>(b.codePoint), b.face, b.glyphIndex};
    });

    // The restricted charset is the recipe's ranges, sorted. It is what the .medui compiler (#15)
    // will check a dynamic-text format against, and validate() refuses a package whose charset
    // names a code point it has no glyph for - so the table cannot promise more than the atlas
    // delivers.
    // A subset font's restricted charset is its dynamic ranges (#453): the static-only glyphs beside them depend on
    // today's strings, so nothing composed on the device may rely on one.
    const std::vector<CharsetRange>& admitted = spec.subsetTexts.empty() ? spec.charset : spec.dynamic;
    package.restrictedCharset.reserve(admitted.size());
    for (const CharsetRange& range : admitted) {
        package.restrictedCharset.push_back(fontpkg::CharsetRange{.first = range.first, .last = range.last});
    }
    std::sort(package.restrictedCharset.begin(), package.restrictedCharset.end(),
              [](const fontpkg::CharsetRange& a, const fontpkg::CharsetRange& b) noexcept { return a.first < b.first; });

    // The pairs the font kerns among the glyphs this package draws (ADR-086). The field is emitted even when empty, so a
    // consumer reads "this package bakes no kerning" instead of having to tell an absent member from an empty one.
    // ADR-010's rule stands: whatever is not here does not apply, because no runtime lookup can find it.
    package.kerning = std::move(kerning);
    return package;
}

[[nodiscard]] std::optional<std::vector<char32_t>> decodeUtf8(std::string_view input);

/// Why each glyph of a subset font is baked (#453): the dynamic range that declares it, or every static string that
/// needs it. `texts` receives each listed recipe's file record, in list order.
struct SubsetPlan {
    std::map<char32_t, std::vector<std::string>> required;
    std::set<char32_t>                           wanted;
    std::vector<evidence::FileRecord>            texts;
};

/**
 * @brief The characters a right-to-left string draws: a bracket as its mirror image only where the direction turns it.
 *
 * U+E000 and U+E001 stand for a message's number and word slots: each orders what is around it as the value will,
 * and neither is drawn from the string. A string that cannot be laid out asks for what it holds; the text bake refuses it.
 */
[[nodiscard]] std::u32string drawnRightToLeft(const std::u32string& points) {
    constexpr char32_t       number = 0xE000;
    constexpr char32_t       word   = 0xE001;
    std::u32string           line   = points;
    std::vector<std::size_t> numbers;
    std::vector<std::size_t> words;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == number) {
            line[i] = U'0';
            numbers.push_back(i);
        } else if (line[i] == word) {
            line[i] = U'\uFFFC';
            words.push_back(i);
        }
    }
    const auto text = bidi::RightToLeft::of(line, words);
    std::u32string drawn;
    if (!text.has_value()) {
        std::ranges::copy_if(points, std::back_inserter(drawn), [](char32_t point) { return point != 0xE000 && point != 0xE001; });
        return drawn;
    }
    for (const bidi::Visual& glyph : text->line(0, line.size())) {
        if (std::ranges::find(numbers, glyph.index) == numbers.end() && std::ranges::find(words, glyph.index) == words.end()) {
            drawn.push_back(glyph.point);
        }
    }
    return drawn;
}

/// The strings a text recipe draws: its own, and for the font package `self` it positions against, a message's literal
/// text and a slot's words, which are drawn from that atlas too.
[[nodiscard]] std::vector<TextString> stringsDrawn(const Recipe& text, const std::string& self) {
    std::vector<TextString> drawn = text.strings;
    if (text.fontPackage != self) {
        return drawn;
    }
    for (const MessageSpec& message : text.messages) {
        for (const MessageForm& form : message.forms) {
            // Left to right, each literal between slots is a string of its own, as `layMessages()` shapes it: a
            // context never reaches across a slot. Right to left the form stays whole, with a stand-in for each
            // slot, which decides the direction of what is written around it.
            const bool  rtl = mdux::text::isRightToLeftLocale(text.locale);
            std::string literal;
            std::string name;
            bool        placeholder = false;
            for (const char character : form.value) {
                if (character == '{') {
                    if (!rtl && !literal.empty()) {
                        drawn.push_back({.key = message.key, .text = std::exchange(literal, {})});
                    }
                    placeholder = true;
                    name.clear();
                } else if (character == '}') {
                    const auto slot = std::ranges::find(message.slots, name, &MessageSlotSpec::name);
                    if (rtl && placeholder && slot != message.slots.end()) {
                        // U+E000 for a number, U+E001 for a word: private use, which composition leaves alone.
                        literal += slot->kind == "variant" ? "\xEE\x80\x81" : "\xEE\x80\x80";
                    }
                    placeholder = false;
                } else if (placeholder) {
                    name += character;
                } else {
                    literal += character;
                }
            }
            if (!literal.empty()) {
                drawn.push_back({.key = message.key, .text = std::move(literal)});
            }
        }
        for (const MessageSlotSpec& slot : message.slots) {
            for (const std::string& word : slot.words) {
                drawn.push_back({.key = message.key, .text = word});
            }
        }
    }
    return drawn;
}

/// Whether a string is broken by UAX #14 and not by the space-and-hyphen rule: it holds an East Asian character (ADR-089
/// decision 2). No character of the Latin, Greek, Cyrillic, Hebrew or Arabic repertoire is one, so those strings are
/// broken exactly as they always were.
[[nodiscard]] bool breaksByUnicodeRules(std::u32string_view points) {
    return std::ranges::any_of(points, linebreak::isEastAsian);
}

/// The most places a wrapped string may break at: its candidate lines grow with the square of this count.
constexpr std::size_t maxLineBreaks = 256;

/// Calls `visit` on every line `points` could be drawn as, one at a time: the whole string, and for a wrapped one each
/// stretch from a break opportunity to the end of a word, with the three full stops of a truncation (#447) where it may
/// be truncated. A superset of what `breakLines()` and `elide()` try. Stops when `visit` returns false; false too,
/// before any call, for a wrapped string with more than `maxLineBreaks` break points.
template <typename Visit>
[[nodiscard]] bool forEachPossibleLine(const std::u32string& points, bool wrapped, bool elided, Visit visit,
                                       const std::vector<std::size_t>* committed = nullptr) {
    if (!wrapped) {
        return visit(points);
    }
    std::vector<std::size_t> starts{0};
    std::vector<std::size_t> ends{points.size()};
    if (thaibreak::containsThai(points)) {
        // A line of Thai text begins and ends where a committed opportunity says (ADR-090 decision 6). Without a list the string is
        // broken nowhere here, and refused when its lines are cut.
        if (committed == nullptr) {
            return visit(points);
        }
        for (const std::size_t offset : *committed) {
            if (offset > 0 && offset < points.size()) {
                starts.push_back(offset);
                ends.push_back(offset);
            }
        }
    } else if (breaksByUnicodeRules(points)) {
        // Every boundary UAX #14 offers is a place a line may start or end (ADR-089). A string it cannot answer for is
        // broken nowhere here and is refused when its lines are cut.
        const auto opportunities = linebreak::opportunitiesOf(points);
        if (!opportunities.has_value()) {
            return visit(points);
        }
        for (std::size_t i = 1; i < points.size(); ++i) {
            if ((*opportunities)[i] != linebreak::Opportunity::Prohibited && points[i] != U' ') {
                starts.push_back(i);
            }
            if ((*opportunities)[i] != linebreak::Opportunity::Prohibited && points[i - 1] != U' ') {
                ends.push_back(i);
            }
        }
    } else {
        for (std::size_t i = 1; i < points.size(); ++i) {
            if (points[i] != U' ' && (points[i - 1] == U' ' || points[i - 1] == U'-')) {
                starts.push_back(i);
            }
            if (points[i - 1] != U' ' && (points[i] == U' ' || points[i - 1] == U'-')) {
                ends.push_back(i);
            }
        }
    }
    if (starts.size() > maxLineBreaks || ends.size() > maxLineBreaks) {
        return false;
    }
    for (const std::size_t begin : starts) {
        for (const std::size_t end : ends) {
            if (end <= begin) {
                continue;
            }
            std::u32string line = points.substr(begin, end - begin);
            if (!visit(line) || (elided && !visit(line += U"..."))) {
                return false;
            }
        }
    }
    return true;
}

/// What the font bake adds to its atlas for `GSUB` (ADR-065).
struct ShapedPlan {
    std::map<std::pair<std::size_t, std::uint16_t>, std::vector<std::string>> glyphs;  ///< (face, glyph index) -> what needs it
    std::vector<evidence::FileRecord>                 texts;   ///< the `[shaping]` texts, as bake inputs
};

/**
 * @brief Substitutes every string of the `[subset]` and `[shaping]` texts that this font draws, under that text's
 *        language, and collects the glyphs no code-point record of the atlas holds.
 *
 * `baked` is the face and glyph index of every code point the atlas takes. For a wrapped string every line it could be
 * broken or truncated into is substituted, since a context sees only its own line.
 */
[[nodiscard]] std::optional<ShapedPlan> planShaping(const Recipe& recipe, std::string_view recipePath, const std::filesystem::path& root,
                                                    std::span<const truetype::Font> faces, std::span<const std::span<const std::byte>> faceBytes,
                                                    const std::set<std::pair<std::size_t, std::uint16_t>>& baked,
                                                    std::vector<cli::Diagnostic>& diagnostics) {
    const FontSpec&   spec = *recipe.font;
    const std::string self = std::format("generated/font/{}/package.json", recipe.id);
    ShapedPlan        plan;
    std::vector<std::string> paths = spec.subsetTexts;
    paths.insert(paths.end(), spec.shapingTexts.begin(), spec.shapingTexts.end());
    if (paths.empty()) {
        return plan;
    }
    // Read for Tier 1, and again for Tier 2 when a right-to-left text is listed: the second reads more of the font, and
    // a font that fails it must not fail a Tier 1 bake it has nothing to do with.
    const auto parseFaces = [&](bool tier2) -> std::optional<std::vector<gsub::Substitution>> {
        std::vector<gsub::Substitution> parsed;
        for (std::size_t face = 0; face < faceBytes.size(); ++face) {
            std::string error;
            auto        substitution = gsub::Substitution::parse(faceBytes[face], error, tier2);
            if (!substitution.has_value()) {
                report(diagnostics, std::string{recipePath}, 0, gsubUnusable,
                       std::format("'{}': {}", face == 0 ? spec.source : spec.fallback[face - 1], error));
                return std::nullopt;
            }
            parsed.push_back(std::move(*substitution));
        }
        return parsed;
    };
    auto substitutions = parseFaces(false);
    if (!substitutions.has_value()) {
        return std::nullopt;
    }
    std::optional<std::vector<gsub::Substitution>> rightToLeftSubstitutions;
    for (const std::string& path : paths) {
        const auto resolved = confine(root, path);
        const auto bytes    = resolved.has_value() ? readFile(*resolved) : std::nullopt;
        const auto text     = bytes.has_value()
                                  ? parseRecipe({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, path, diagnostics)
                                  : std::nullopt;
        if (!text.has_value() || text->font.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, recipeShapingMalformed, std::format("'{}' is not a readable text recipe", path));
            return std::nullopt;
        }
        if (std::ranges::find(spec.shapingTexts, path) != spec.shapingTexts.end()) {
            plan.texts.push_back(fileRecord(path, *bytes));
        }
        // Right-to-left text is substituted as it was written, which the bake does too (ADR-088); a locale with no
        // Hebrew or Arabic in its strings changes nothing there, and this is then a pass over letters no lookup reaches.
        const bool rtl = mdux::text::isRightToLeftLocale(text->locale);
        if (rtl && !rightToLeftSubstitutions.has_value()) {
            rightToLeftSubstitutions = parseFaces(true);
            if (!rightToLeftSubstitutions.has_value()) {
                return std::nullopt;
            }
        }
        const std::vector<gsub::Substitution>& faceSubstitutions = rtl ? *rightToLeftSubstitutions : *substitutions;
        for (const TextString& entry : stringsDrawn(*text, self)) {
            const auto other = std::ranges::find(text->fontOverrides, entry.key, &FontOverride::key);
            if ((other == text->fontOverrides.end() ? text->fontPackage : other->fontPackage) != self) {
                continue;
            }
            const auto decoded = decodeUtf8(entry.text);
            if (!decoded.has_value()) {
                report(diagnostics, path, 0, recipeStringsMalformed, std::format("the value for '{}' is not valid UTF-8", entry.key));
                return std::nullopt;
            }
            const std::u32string points = normalize::nfc(std::u32string{decoded->begin(), decoded->end()});
            bool                 wrapped = false;
            bool                 elided  = false;
            if (text->wrap.has_value()) {
                const auto at = static_cast<std::size_t>(std::ranges::find(text->wrap->keys, entry.key) - text->wrap->keys.begin());
                wrapped       = at < text->wrap->keys.size();
                elided        = at < text->wrap->elideAtLines.size() && text->wrap->elideAtLines[at] != 0;
            }
            bool       refused = false;
            const std::vector<std::size_t>* committed = nullptr;
            if (text->breaks.has_value()) {
                const auto listed = std::ranges::find(text->breaks->keys, entry.key);
                if (listed != text->breaks->keys.end()) {
                    committed = &text->breaks->offsets[static_cast<std::size_t>(listed - text->breaks->keys.begin())];
                }
            }
            const bool bounded = forEachPossibleLine(points, wrapped, elided, [&](const std::u32string& line) {
                std::vector<std::optional<FaceGlyph>> mapped;
                for (const char32_t point : line) {
                    mapped.push_back(rtl ? faceGlyphLogical(faces, point) : faceGlyphFor(faces, point));
                }
                std::vector<gsub::Glyph> shaped;
                const std::vector<joining::Form> forms = rtl ? joining::formsOf(line) : std::vector<joining::Form>{};
                if (const auto refusal = substituteRuns(faceSubstitutions, rtl ? std::string_view{} : languageSystemOf(text->locale), line, mapped, shaped, forms, rtl);
                    refusal.has_value()) {
                    refused = true;
                    report(diagnostics, std::string{recipePath}, 0, substitutionRefused,
                           std::format("'{}' of '{}' {}", entry.key, path, refusal->what), "Only the ccmp and locl features of Tier 1 are applied.");
                    return false;
                }
                for (const gsub::Glyph& glyph : shaped) {
                    const std::pair key{mapped[glyph.source]->face, glyph.id};
                    if (glyph.substituted && !baked.contains(key)) {
                        std::vector<std::string>& needers = plan.glyphs[key];
                        const std::string         who     = std::format("text:{}/{}", text->id, entry.key);
                        if (needers.empty() || needers.back() != who) {
                            needers.push_back(who);
                        }
                    }
                }
                return true;
            }, committed);
            if (!bounded) {
                if (!refused) {
                    report(diagnostics, std::string{recipePath}, 0, recipeShapingMalformed,
                           std::format("'{}' of '{}' wraps at more than {} places", entry.key, path, maxLineBreaks), "Split the string.");
                }
                return std::nullopt;
            }
        }
    }
    return plan;
}

[[nodiscard]] std::optional<SubsetPlan> planSubset(const Recipe& recipe, std::string_view recipePath, const std::filesystem::path& root,
                                                   std::vector<cli::Diagnostic>& diagnostics) {
    const FontSpec&   spec = *recipe.font;
    const std::string self = std::format("generated/font/{}/package.json", recipe.id);
    SubsetPlan        plan;
    const auto        within = [](const std::vector<CharsetRange>& ranges, char32_t point) {
        return std::ranges::any_of(ranges, [point](const CharsetRange& range) { return point >= range.first && point <= range.last; });
    };
    for (const CharsetRange& range : spec.dynamic) {
        for (char32_t point = range.first; point <= range.last; ++point) {
            plan.required[point].push_back("dynamic:" + range.name);
        }
    }
    for (const std::string& path : spec.subsetTexts) {
        const auto resolved = confine(root, path);
        const auto bytes    = resolved.has_value() ? readFile(*resolved) : std::nullopt;
        if (!bytes.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, subsetTextUnusable, std::format("cannot read the listed text recipe '{}'", path));
            return std::nullopt;
        }
        const auto text = parseRecipe({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, path, diagnostics);
        if (!text.has_value() || text->font.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, subsetTextUnusable, std::format("'{}' is not a text recipe", path));
            return std::nullopt;
        }
        bool positioned = false;
        const std::vector<TextString> drawn = stringsDrawn(*text, self);
        for (const TextString& entry : drawn) {
            const auto other = std::ranges::find(text->fontOverrides, entry.key, &FontOverride::key);
            if ((other == text->fontOverrides.end() ? text->fontPackage : other->fontPackage) != self) {
                continue;
            }
            positioned         = true;
            const auto decoded = decodeUtf8(entry.text);
            if (!decoded.has_value()) {
                report(diagnostics, std::string{path}, 0, recipeStringsMalformed, std::format("the value for '{}' is not valid UTF-8", entry.key));
                return std::nullopt;
            }
            // The same composed form the text bake positions, so both ask for the same glyphs.
            std::u32string points = normalize::nfc(std::u32string{decoded->begin(), decoded->end()});
            if (text->wrap.has_value()) {
                const auto at = static_cast<std::size_t>(std::ranges::find(text->wrap->keys, entry.key) - text->wrap->keys.begin());
                if (at < text->wrap->elideAtLines.size() && text->wrap->elideAtLines[at] != 0) {
                    points += U'.';  // the ellipsis a truncated run ends in (#447)
                }
            }
            if (mdux::text::isRightToLeftLocale(text->locale)) {
                points = drawnRightToLeft(points);
            }
            const std::string who = std::format("text:{}/{}", text->id, entry.key);
            for (const char32_t point : points) {
                if (within(spec.dynamic, point)) {
                    continue;
                }
                if (!within(spec.charset, point) && !within(spec.marks, point)) {
                    report(diagnostics,
                           std::string{recipePath},
                           0,
                           subsetNotApproved,
                           std::format("'{}' of '{}' needs U+{:04X}, which this font recipe does not approve", entry.key, path, static_cast<std::uint32_t>(point)),
                           "Add the code point to [charset] (or [marks]) if the font can draw it, or change the string.");
                    return std::nullopt;
                }
                std::vector<std::string>& needers = plan.required[point];
                if (needers.empty() || needers.back() != who) {
                    needers.push_back(who);
                }
            }
        }
        if (!positioned) {
            report(diagnostics,
                   std::string{recipePath},
                   0,
                   subsetTextUnusable,
                   std::format("'{}' positions no string against '{}'", path, self),
                   "List only the text recipes that draw in this font.");
            return std::nullopt;
        }
        plan.texts.push_back(fileRecord(path, *bytes));
    }
    for (const auto& [point, needers] : plan.required) {
        plan.wanted.insert(point);
    }
    return plan;
}

/// The font half of `run()`.
/// The pair kerning a font package bakes, and where it came from (ADR-086).
struct KerningPlan {
    std::vector<fontpkg::KerningPair> pairs;
    gpos::KernSource                  source{gpos::KernSource::None};
    std::size_t                       compared{0};  ///< pairs the legacy table was held to when `GPOS` was the source
    bool                              legacy{false};  ///< the font carries a legacy `kern` table
    bool                              unread{false};  ///< the recipe chose "none", so the font's tables were not read
    bool                              ignored{false};  ///< the recipe chose a source and the other table was left unread
};

[[nodiscard]] std::optional<KerningPlan> planKerning(std::span<const std::byte> face, const FontSpec& spec, const std::vector<BakedGlyph>& glyphs,
                                                     std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics);

[[nodiscard]] std::optional<BakeOutputs> runFontBake(const Recipe& recipe, std::string_view recipePath,
                                                     std::span<const std::byte> recipeBytes, const std::filesystem::path& root,
                                                     std::vector<cli::Diagnostic>& diagnostics) {
    const FontSpec& spec = *recipe.font;

    // Confine the source path to the repository before opening it. See `confine()` for why the
    // obvious `root / spec.source` is not containment.
    const auto sourcePath = confine(root, spec.source);
    if (!sourcePath.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, recipeFontUnreadable,
               std::format("font path '{}' is not a usable repository path", spec.source),
               "It must be relative, spelled with '/', and resolve inside the repository - symlinks included.");
        return std::nullopt;
    }

    auto fontBytes = readFile(*sourcePath);
    if (!fontBytes.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, recipeFontUnreadable,
               std::format("cannot read font '{}'", spec.source),
               "The path is resolved against the repository root.");
        return std::nullopt;
    }
    auto font = truetype::parse(*fontBytes);
    if (!font.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, codeFor(font.error(), fontUnparsed),
               std::format("'{}': {}", spec.source, truetype::describe(font.error())));
        return std::nullopt;
    }

    // The chain (#454): the source face first, then each fallback in order. The bytes outlive the parsed faces.
    std::vector<std::vector<std::byte>> fallbackBytes;
    fallbackBytes.reserve(spec.fallback.size());
    std::vector<truetype::Font> faces{*font};
    for (const std::string& path : spec.fallback) {
        const auto resolved = confine(root, path);
        auto       bytes    = resolved.has_value() ? readFile(*resolved) : std::nullopt;
        if (!bytes.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, recipeFallbackMalformed, std::format("cannot read the fallback face '{}'", path),
                   "The path is repository-relative and resolves inside the repository.");
            return std::nullopt;
        }
        fallbackBytes.push_back(std::move(*bytes));
        auto face = truetype::parse(fallbackBytes.back());
        if (!face.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, codeFor(face.error(), fontUnparsed), std::format("'{}': {}", path, truetype::describe(face.error())));
            return std::nullopt;
        }
        faces.push_back(std::move(*face));
    }

    std::optional<SubsetPlan> subset;
    if (!spec.subsetTexts.empty()) {
        subset = planSubset(recipe, recipePath, root, diagnostics);
        if (!subset.has_value()) {
            return std::nullopt;
        }
    }

    // The first face's glyph of every code point the atlas will hold: a substitution reaching one of those needs no
    // record of its own.
    std::set<std::pair<std::size_t, std::uint16_t>> encoded;
    for (const std::vector<CharsetRange>* ranges : {&spec.charset, &spec.marks}) {
        for (const CharsetRange& range : *ranges) {
            for (char32_t point = range.first; point <= range.last; ++point) {
                if (!subset.has_value() || subset->wanted.contains(point)) {
                    if (const auto drawn = faceGlyphFor(faces, point); drawn.has_value()) {
                        encoded.insert({drawn->face, drawn->glyph});
                    }
                }
            }
        }
    }
    std::vector<std::span<const std::byte>> chainBytes{*fontBytes};
    chainBytes.insert(chainBytes.end(), fallbackBytes.begin(), fallbackBytes.end());
    const auto shaping = planShaping(recipe, recipePath, root, faces, chainBytes, encoded, diagnostics);
    if (!shaping.has_value()) {
        return std::nullopt;
    }
    std::set<std::pair<std::size_t, std::uint16_t>> shapedIds;
    for (const auto& [index, needers] : shaping->glyphs) {
        shapedIds.insert(index);
    }

    auto glyphs = rasteriseCharset(faces, spec, subset.has_value() ? &subset->wanted : nullptr, shapedIds, recipePath, diagnostics);
    if (!glyphs.has_value()) {
        return std::nullopt;
    }

    std::vector<atlas::GlyphExtent> extents;
    extents.reserve(glyphs->size());
    for (std::uint32_t index = 0; index < glyphs->size(); ++index) {
        extents.push_back(atlas::GlyphExtent{.id     = index,
                                             .width  = (*glyphs)[index].bitmap.width,
                                             .height = (*glyphs)[index].bitmap.height});
    }
    auto layout = spec.maxPages == 0 ? atlas::pack(extents) : atlas::packPages(extents, spec.pageWidth, spec.pageHeight, spec.maxPages);
    if (!layout.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               atlasPackingFailed,
               std::string{atlas::describe(layout.error())},
               "Reduce the charset or the pixelSize, or raise [atlas] maxPages.");
        return std::nullopt;
    }

    auto slots = indexSlots(*layout, *glyphs, recipePath, diagnostics);
    if (!slots.has_value()) {
        return std::nullopt;
    }

    BakeOutputs outputs;
    outputs.sidecarName = recipe.sidecar;
    outputs.sidecar     = composeAtlas(*layout, *glyphs, *slots);
    outputs.packageId   = recipe.id;
    outputs.glyphCount  = static_cast<std::uint32_t>(glyphs->size());
    outputs.atlasWidth  = layout->width;
    outputs.atlasHeight = layout->height;

    auto kerning = planKerning(*fontBytes, spec, *glyphs, recipePath, diagnostics);
    if (!kerning.has_value()) {
        return std::nullopt;
    }
    const auto package     = buildFontPackage(recipe, *font, *layout, *glyphs, *slots, outputs.sidecarName, outputs.sidecar, kerning->pairs);
    auto       packageText = package.write();
    if (!packageText.has_value()) {
        // Its own code when the digits disagree: that is a property of the font, so the fix is a
        // different font rather than a different recipe, and sending an author to re-read their
        // charset would waste their time.
        const bool tabular = packageText.error() == fontpkg::SchemaError::TabularFigureMismatch;
        report(diagnostics, std::string{recipePath}, 0, tabular ? tabularFiguresMismatch : packageInvalid,
               std::format("font package is not valid: {}", fontpkg::describe(packageText.error())),
               tabular ? "A numeric field redrawn as its value changes will jitter unless every digit "
                         "shares an advance. Use a font with tabular figures."
                       : "");
        return std::nullopt;
    }
    outputs.packageJson = std::move(*packageText);

    evidence::BakeReport bakeReport;
    bakeReport.tool        = std::string{toolName};
    bakeReport.toolVersion = MDUX_TOOL_VERSION;
    bakeReport.recipe      = fileRecord(std::string{recipePath}, recipeBytes);
    bakeReport.inputs      = {fileRecord(spec.source, *fontBytes)};
    for (std::size_t i = 0; i < spec.fallback.size(); ++i) {
        bakeReport.inputs.push_back(fileRecord(spec.fallback[i], fallbackBytes[i]));
    }
    bakeReport.inputs.insert(bakeReport.inputs.end(), shaping->texts.begin(), shaping->texts.end());
    bakeReport.options     = recipe.toOptions();
    if (!shaping->glyphs.empty()) {
        std::vector<json::Value> shapedValues;
        for (const auto& [index, needers] : shaping->glyphs) {
            std::vector<json::Value> who;
            for (const std::string& needer : needers) {
                who.push_back(json::Value::string(needer));
            }
            json::Value entry = json::Value::emptyObject();
            static_cast<void>(entry.set("glyphIndex", json::Value::integer(index.second)));
            if (index.first != 0) {
                static_cast<void>(entry.set("face", json::Value::string(spec.fallback[index.first - 1])));
            }
            static_cast<void>(entry.set("requiredBy", json::Value::array(std::move(who))));
            shapedValues.push_back(std::move(entry));
        }
        static_cast<void>(bakeReport.options.set("shapedGlyphs", json::Value::array(std::move(shapedValues))));
    }
    {
        // Where the kerning came from, so that a reader never has to guess which table a pair was read from (ADR-086 D1).
        json::Value kern = json::Value::emptyObject();
        const char* source = kerning->source == gpos::KernSource::Gpos ? "GPOS" : kerning->source == gpos::KernSource::Legacy ? "kern" : "none";
        static_cast<void>(kern.set("source", json::Value::string(source)));
        static_cast<void>(kern.set("pairs", json::Value::integer(static_cast<std::int64_t>(kerning->pairs.size()))));
        // What became of the legacy table: absent, the source, held to GPOS and agreeing, left out by the recipe's choice,
        // or not read at all because the recipe bakes no kerning.
        const char* legacy = kerning->unread ? "unread" : !kerning->legacy ? "absent" : kerning->source == gpos::KernSource::Legacy ? "source"
                             : kerning->ignored ? "ignored" : "agrees";
        static_cast<void>(kern.set("legacyKern", json::Value::string(legacy)));
        if (kerning->source == gpos::KernSource::Gpos && kerning->legacy && !kerning->ignored) {
            static_cast<void>(kern.set("legacyPairsCompared", json::Value::integer(static_cast<std::int64_t>(kerning->compared))));
        }
        if (!spec.fallback.empty()) {
            // A glyph a fallback face draws takes no kerning: kerning never crosses faces (ADR-042), and a fallback face's
            // own lookups are not read.
            std::vector<json::Value> unkerned;
            for (const std::string& path : spec.fallback) {
                unkerned.push_back(json::Value::string(path));
            }
            static_cast<void>(kern.set("unkernedFaces", json::Value::array(std::move(unkerned))));
        }
        static_cast<void>(bakeReport.options.set("kerning", std::move(kern)));
    }
    // Which face drew each glyph of a chain (#454), and what required each glyph of a subset (#453).
    std::map<char32_t, std::string> faceOf;
    if (!spec.fallback.empty()) {
        for (const BakedGlyph& glyph : *glyphs) {
            if (glyph.shaped) {
                continue;
            }
            faceOf.emplace(glyph.codePoint, glyph.face == 0 ? spec.source : spec.fallback[glyph.face - 1]);
        }
        const LineBox box      = lineBoxOf(faces.front(), spec.pixelSize);
        json::Value   metrics  = json::Value::emptyObject();
        static_cast<void>(metrics.set("ascent", json::Value::integer(box.ascent)));
        static_cast<void>(metrics.set("descent", json::Value::integer(box.descent)));
        static_cast<void>(bakeReport.options.set("lineBox", std::move(metrics)));
    }
    std::vector<json::Value> glyphValues;
    if (subset.has_value()) {
        // The strings are inputs, so a changed one re-bakes the atlas; the source face stays first, which is how a text
        // bake finds it. Which glyphs were baked, and what required each, is recorded for a reviewer.
        bakeReport.inputs.insert(bakeReport.inputs.end(), subset->texts.begin(), subset->texts.end());
        for (const auto& [point, needers] : subset->required) {
            std::vector<json::Value> who;
            for (const std::string& needer : needers) {
                who.push_back(json::Value::string(needer));
            }
            json::Value entry = json::Value::emptyObject();
            static_cast<void>(entry.set("codePoint", json::Value::integer(point)));
            static_cast<void>(entry.set("requiredBy", json::Value::array(std::move(who))));
            if (const auto face = faceOf.find(point); face != faceOf.end()) {
                static_cast<void>(entry.set("face", json::Value::string(face->second)));
            }
            glyphValues.push_back(std::move(entry));
        }
    } else {
        for (const auto& [point, face] : faceOf) {
            json::Value entry = json::Value::emptyObject();
            static_cast<void>(entry.set("codePoint", json::Value::integer(point)));
            static_cast<void>(entry.set("face", json::Value::string(face)));
            glyphValues.push_back(std::move(entry));
        }
    }
    if (!glyphValues.empty()) {
        static_cast<void>(bakeReport.options.set("glyphs", json::Value::array(std::move(glyphValues))));
    }
    bakeReport.outputs     = {fileRecord("package.json", asBytes(outputs.packageJson)),
                              fileRecord(outputs.sidecarName, outputs.sidecar)};

    auto reportText = bakeReport.write();
    if (!reportText.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, packageInvalid,
               "bake report is not valid: " + std::string{evidence::describe(reportText.error())});
        return std::nullopt;
    }
    outputs.reportJson = std::move(*reportText);
    return outputs;
}

/// Decodes UTF-8 into scalar values, or nullopt at the first malformed byte.
///
/// A local decoder rather than a shared one: the only other UTF-8 code in the tools is the medui
/// lexer's `firstInvalidUtf8()`, which validates without decoding, and a shared decoder would be a
/// module boundary for forty lines. It rejects what the standard rejects - overlong forms,
/// surrogates, and anything past U+10FFFF - because each of those is a byte sequence that some
/// other decoder accepts and turns into a different character, and this one's output ends up in a
/// committed artifact.
[[nodiscard]] std::optional<std::vector<char32_t>> decodeUtf8(std::string_view input) {
    std::vector<char32_t> points;
    points.reserve(input.size());

    std::size_t i = 0;
    while (i < input.size()) {
        const auto    lead = static_cast<std::uint32_t>(static_cast<std::uint8_t>(input[i]));
        std::size_t   length = 0;
        std::uint32_t point  = 0;
        std::uint32_t lowest = 0;  ///< the smallest scalar this length may legally encode
        if (lead < 0x80u) {
            length = 1; point = lead;         lowest = 0u;
        } else if ((lead & 0xE0u) == 0xC0u) {
            length = 2; point = lead & 0x1Fu; lowest = 0x80u;
        } else if ((lead & 0xF0u) == 0xE0u) {
            length = 3; point = lead & 0x0Fu; lowest = 0x800u;
        } else if ((lead & 0xF8u) == 0xF0u) {
            length = 4; point = lead & 0x07u; lowest = 0x10000u;
        } else {
            return std::nullopt;  // a continuation byte, or a lead no encoding uses
        }
        if (i + length > input.size()) {
            return std::nullopt;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const auto continuation = static_cast<std::uint32_t>(static_cast<std::uint8_t>(input[i + k]));
            if ((continuation & 0xC0u) != 0x80u) {
                return std::nullopt;
            }
            point = (point << 6u) | (continuation & 0x3Fu);
        }
        // `lowest` is what rejects the overlong forms: U+0041 encoded in two bytes decodes to 65
        // just as the one-byte form does, and a decoder that accepted both would let two different
        // recipes bake byte-different sidecars for the same string.
        if (point < lowest || point > 0x10FFFFu || (point >= 0xD800u && point <= 0xDFFFu)) {
            return std::nullopt;
        }
        points.push_back(static_cast<char32_t>(point));
        i += length;
    }
    return points;
}

/// Encodes one v1 record: little-endian `uint16 packageIndex`, `int16 x`, `int16 y`.
///
/// Spelled out byte by byte rather than memcpy'd from a struct, for the reason
/// `mdux::text::draw::decodeRecord()` gives for decoding the same way: the sidecar is committed
/// bytes compared across toolchains, so the encoding must not inherit the host's byte order or its
/// struct padding. Two toolchains disagreeing here would move glyphs, not fail.
void appendRecord(std::vector<std::byte>& out, std::uint16_t packageIndex, std::int16_t x, std::int16_t y) {
    const auto emit16 = [&out](std::uint16_t value) {
        out.push_back(static_cast<std::byte>(value & 0xFFu));
        out.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
    };
    emit16(packageIndex);
    emit16(std::bit_cast<std::uint16_t>(x));
    emit16(std::bit_cast<std::uint16_t>(y));
}

/// Font units to pixels, rounded half up, in integers throughout.
///
/// **Precondition: `pen >= 0`.** The `+ unitsPerEm / 2` before the division is a half-*up* rule,
/// which is only half-away-from-zero while the input is non-negative; on a negative pen it would
/// bias toward zero and place a glyph a pixel right of where the same magnitude places it left.
/// `positionRun()` enforces the precondition rather than this function widening to handle a case
/// the format has no meaning for - see the pen check there.
[[nodiscard]] std::int64_t toPixels(std::int64_t pen, std::uint32_t pixelSize, std::uint16_t unitsPerEm) noexcept {
    const auto scaled = pen * static_cast<std::int64_t>(pixelSize) + static_cast<std::int64_t>(unitsPerEm) / 2;
    return scaled / static_cast<std::int64_t>(unitsPerEm);
}

/// A font package and the bytes it was parsed from.
///
/// The bytes are carried rather than re-read for the report's input record. Reading the file twice
/// would digest something the bake did not necessarily use - a file that changed between the two
/// reads would produce a report attesting to a bake that never happened, which is the one thing an
/// evidence artifact may not do.
struct LoadedFont {
    fontpkg::FontPackage   package;
    std::vector<std::byte> bytes;
};

/// Reads and validates the font package a text recipe names, checking it is the one the recipe
/// says it is and that it approves the recipe's locale.
/// `expectedId` is the recipe's `atlas` for its own font; empty for a `[fonts]` entry, whose id is the package's.
[[nodiscard]] std::optional<LoadedFont> loadFontPackage(const Recipe&                 recipe,
                                                        const std::string&            fontPath,
                                                        std::string_view              expectedId,
                                                        std::string_view              recipePath,
                                                        const std::filesystem::path&  root,
                                                        std::vector<cli::Diagnostic>& diagnostics) {
    const auto path = confine(root, fontPath);
    if (!path.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeFontPackageUnread,
               std::format("font package path '{}' is not a usable repository path", fontPath),
               "It must be relative, spelled with '/', and resolve inside the repository - symlinks included.");
        return std::nullopt;
    }
    auto bytes = readFile(*path);
    if (!bytes.has_value()) {
        report(diagnostics,
               std::string{recipePath},
               0,
               recipeFontPackageUnread,
               std::format("cannot read font package '{}'", fontPath),
               "Bake the font package first; the path is resolved against the repository root.");
        return std::nullopt;
    }
    // Not named `text`: that is the enclosing `mdux::text` namespace's name, and a local shadowing
    // it is C4459 on MSVC, where warnings are errors.
    const std::string_view packageText{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    auto package = fontpkg::FontPackage::parse(packageText);
    if (!package.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, fontPackageUnparsed, std::format("'{}': {}", fontPath, fontpkg::describe(package.error())));
        return std::nullopt;
    }

    // The recipe names the atlas twice - once as an id the package records, once as a path to read.
    // Checking they agree is what stops a recipe from recording runs as belonging to one font while
    // having measured them against another, which no consumer could detect: the compiler's own
    // wiring check (`checkLocaleWiring()`) compares the text package's `atlas` to the font it was
    // handed, and would pass on a package whose id was right and whose positions were not.
    if (!expectedId.empty() && package->id != expectedId) {
        report(diagnostics,
               std::string{recipePath},
               0,
               fontPackageUnparsed,
               std::format("recipe's atlas is '{}' and '{}' holds the font package '{}'", expectedId, fontPath, package->id),
               "The 'atlas' id and the 'font' path must name the same package.");
        return std::nullopt;
    }
    // A v1 record addresses a glyph with a `std::uint16_t`, so a package with more glyphs than
    // that cannot be indexed by one. Checked once here rather than per glyph: the alternative is a
    // static_cast that truncates, and a truncated index draws a different character rather than
    // failing - which is precisely the confusion `GlyphPlacement::packageIndex` is named to avoid.
    if (package->glyphs.size() > std::numeric_limits<std::uint16_t>::max()) {
        report(diagnostics, std::string{recipePath}, 0, fontPackageUnparsed,
               std::format("the font package '{}' holds {} glyphs, more than a v1 record can index",
                           package->id, package->glyphs.size()));
        return std::nullopt;
    }
    if (std::ranges::find(package->locales, recipe.locale) == package->locales.end()) {
        report(diagnostics, std::string{recipePath}, 0, localeNotApproved,
               std::format("the font package '{}' does not approve the locale '{}'", package->id, recipe.locale),
               "Add the locale to the font recipe, or bake this text against a font that approves it.");
        return std::nullopt;
    }
    return LoadedFont{.package = std::move(*package), .bytes = std::move(*bytes)};
}

/// Positions one string into v1 records. See TextBake.cppm for why this is a pen walk rather than
/// shaping, and why the pen accumulates in font units.
/// The font file a package was baked from, with the mark anchors and substitutions read out of it.
struct ShapingSource {
    std::string                          path;
    std::vector<std::vector<std::byte>>  bytes;          ///< one a face of the chain, the source face first
    std::vector<truetype::Font>          faces;          ///< spans into `bytes`
    std::vector<gsub::Substitution>      substitutions;  ///< one a face
    std::vector<std::string>             paths;          ///< one a face
    mutable std::set<std::size_t>        replaced;       ///< the faces a substitution replaced a glyph of
    std::optional<gpos::MarkPositioning> anchors;  ///< read only for a string that holds a mark
    std::optional<gpos::Kerning>         kerning;  ///< read with the anchors, to tell whether a mark stops a kerned pair
    std::optional<gpos::Cursive>         cursive;  ///< the `curs` lookups of `arab`, read for a right-to-left string with Arabic (ADR-088)
    std::set<char32_t>                   foreign;  ///< code points of the package a fallback face drew
};

/// Finds that file through the font package's own report: the report must be the one that attests this
/// `package.json`, and the file must still have the digest the report recorded for it.
[[nodiscard]] std::optional<ShapingSource> loadShapingSource(const std::string&            fontPath,
                                                             const LoadedFont&             font,
                                                             std::string_view              recipePath,
                                                             const std::filesystem::path&  root,
                                                             bool                          wantAnchors,
                                                             std::vector<cli::Diagnostic>& diagnostics, bool tier2 = false) {
    const std::string reportName = (std::filesystem::path{fontPath}.parent_path() / "report.json").generic_string();
    const auto refuse = [&](std::string message) -> std::optional<ShapingSource> {
        report(diagnostics, std::string{recipePath}, 0, shapingSourceUnusable, std::move(message),
               "A string is shaped from the file its font package was baked from: bake the font package first.");
        return std::nullopt;
    };

    const auto reportPathResolved = confine(root, reportName);
    const auto reportBytes = reportPathResolved.has_value() ? readFile(*reportPathResolved) : std::nullopt;
    if (!reportBytes.has_value()) {
        return refuse(std::format("cannot read the font package's report '{}'", reportName));
    }
    const auto bake = evidence::BakeReport::parse({reinterpret_cast<const char*>(reportBytes->data()), reportBytes->size()});
    if (!bake.has_value() || bake->inputs.empty()) {
        return refuse(std::format("'{}' is not a font bake report with a source face", reportName));
    }
    const evidence::Digest packageDigest = evidence::sha256(font.bytes);
    if (!std::ranges::any_of(bake->outputs, [&packageDigest](const evidence::FileRecord& output) {
            return output.path == "package.json" && output.sha256 == packageDigest;
        })) {
        return refuse(std::format("'{}' does not attest the font package '{}'", reportName, fontPath));
    }

    // The source face, then the fallback faces the report's options name (#454), which follow it among the inputs.
    const json::Value* fallback = bake->options.find("fallback");
    const std::size_t  count    = 1 + (fallback != nullptr && fallback->kind() == json::Value::Kind::Array ? fallback->elements().size() : 0);
    if (bake->inputs.size() < count) {
        return refuse(std::format("'{}' records fewer inputs than its font chain has faces", reportName));
    }
    std::vector<std::vector<std::byte>> chain;
    std::vector<gsub::Substitution>     substitutions;
    std::vector<std::string>            paths;
    for (std::size_t index = 0; index < count; ++index) {
        const evidence::FileRecord& input  = bake->inputs[index];
        const auto                  source = confine(root, input.path);
        auto                        bytes  = source.has_value() ? readFile(*source) : std::nullopt;
        if (!bytes.has_value() || evidence::sha256(*bytes) != input.sha256) {
            return refuse(std::format("'{}' is missing, or is not the file '{}' records", input.path, reportName));
        }
        std::string error;
        auto        substitution = gsub::Substitution::parse(*bytes, error, tier2);
        if (!substitution.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, gsubUnusable, std::format("'{}': {}", input.path, error));
            return std::nullopt;
        }
        substitutions.push_back(std::move(*substitution));
        paths.push_back(input.path);
        chain.push_back(std::move(*bytes));
    }
    const evidence::FileRecord& input = bake->inputs.front();
    std::string                 error;
    std::optional<gpos::MarkPositioning> anchors;
    std::optional<gpos::Kerning>         kerning;
    if (wantAnchors) {
        anchors = gpos::MarkPositioning::parse(chain.front(), substitutions.front().definitions(), error, tier2);
        if (!anchors.has_value()) {
            return refuse(std::format("'{}': {}", input.path, error));
        }
        // A package whose kerning came from a table has pairs a mark could stand between, even when every baked pair
        // cancelled to nothing and its array is empty: the source decides, never the pair count. The report says which
        // table the pairs came from, and only that one is read: the other is not this package's kerning, and a malformed
        // table of it is not a reason to refuse the line.
        const json::Value* baked  = bake->options.find("kerning");
        const json::Value* source = baked != nullptr && baked->kind() == json::Value::Kind::Object ? baked->find("source") : nullptr;
        const std::string_view used = source != nullptr ? source->asString().value_or("") : std::string_view{};
        if (used == "GPOS" || used == "kern") {
            kerning = gpos::Kerning::parse(chain.front(), error, used == "kern" ? gpos::KernSource::Legacy : gpos::KernSource::Gpos);
            if (!kerning.has_value()) {
                return refuse(std::format("'{}': {}", input.path, error));
            }
        }
    }
    std::optional<gpos::Cursive> cursive;
    if (tier2) {
        cursive = gpos::Cursive::parse(chain.front(), substitutions.front().definitions(), "arab", error);
        if (!cursive.has_value()) {
            return refuse(std::format("'{}': {}", input.path, error));
        }
    }
    // A face spans into its bytes, whose buffer a move of the vector keeps.
    std::vector<truetype::Font> faces;
    for (std::size_t index = 0; index < chain.size(); ++index) {
        const auto face = truetype::parse(chain[index]);
        if (!face.has_value()) {
            return refuse(std::format("'{}': {}", bake->inputs[index].path, truetype::describe(face.error())));
        }
        faces.push_back(*face);
    }
    std::set<char32_t> foreign;
    for (const fontpkg::GlyphRecord& glyph : font.package.glyphs) {
        if (!glyph.shaped && !truetype::glyphForCodePoint(faces.front(), glyph.codePoint).has_value()) {
            foreign.insert(glyph.codePoint);
        }
    }
    if (anchors.has_value()) {
        anchors->foreign = foreign;
    }
    return ShapingSource{.path          = input.path,
                         .bytes         = std::move(chain),
                         .faces         = std::move(faces),
                         .substitutions = std::move(substitutions),
                         .paths         = std::move(paths),
                         .replaced      = {},
                         .anchors       = std::move(anchors),
                         .kerning       = std::move(kerning),
                         .cursive       = std::move(cursive),
                         .foreign       = std::move(foreign)};
}

/**
 * @brief The code points a v1 record and an identity pen walk can actually render.
 *
 * `font.find()` proves an atlas slot exists. It does not prove that emitting that glyph at the pen,
 * left to right, in logical order, is a correct rendering of the string - and a `FontPackage` is
 * free to bake anything. An Arabic letter has a glyph, and a pen walk emits it isolated,
 * unjoined, and in the wrong direction. A combining acute has a glyph, and a pen walk places it
 * *after* the base's advance instead of over it. Both cases produce a package that validates,
 * byte-compares, and renders wrongly on a device - which is exactly what ADR-010 and this module's
 * contract say must not happen.
 *
 * So the repertoire is declared rather than inferred, and what it declares is ADR-010's own v1
 * scope: "Latin/Cyrillic/Greek LTR text with no ligatures, no GPOS, no contextual forms and no
 * RTL/contextual behaviour". Those three scripts are left-to-right and need no joining or
 * reordering, so once their combining marks are excluded the identity walk is the whole of their
 * shaping. Everything else is refused - and widening this is a change to ADR-010 followed by a
 * change here, never a side effect of a font recipe growing a range.
 *
 * The carve-outs are the marks and the one format character, all excluded by range because there
 * is no Unicode database here to ask by category:
 *
 * - **U+00AD SOFT HYPHEN.** A format character whose meaning is conditional: it renders as nothing
 *   unless a line breaks there, and a pen walk has no line breaking, so it would bake a visible
 *   hyphen into the middle of a word.
 * - **U+0483..U+0489.** The Cyrillic block's own combining marks (Mn and Me), which belong over
 *   the preceding base rather than after its advance - the same defect as U+0301, inside a block
 *   that is otherwise entirely identity-safe.
 *
 * The blocks are the principal ones of each script rather than every block that has ever carried a
 * Latin, Greek or Cyrillic character. Cyrillic Extended-A (U+2DE0..U+2DFF) is *entirely* combining
 * marks and Extended-B carries several, so both are left out until somebody carves them by hand;
 * omitting a block costs a build error, and admitting one wrongly costs a device rendering nobody
 * reviewed.
 */
struct RepertoireRange {
    char32_t first;
    char32_t last;
};

constexpr std::array<RepertoireRange, 9> v1Repertoire{{
    {U'\u0020', U'\u007E'},  // Basic Latin, printable
    {U'\u00A0', U'\u00AC'},  // Latin-1 Supplement, up to but not including the soft hyphen
    {U'\u00AE', U'\u00FF'},  // ...and past it
    {U'\u0100', U'\u024F'},  // Latin Extended-A and -B, which are contiguous
    {U'\u1E00', U'\u1EFF'},  // Latin Extended Additional: precomposed, so no marks to attach
    {U'\u0370', U'\u03FF'},  // Greek and Coptic
    {U'\u0400', U'\u0482'},  // Cyrillic, up to its combining marks
    {U'\u048A', U'\u04FF'},  // ...and past U+0483..U+0489, which are Mn and Me
    {U'\u0500', U'\u052F'},  // Cyrillic Supplement, which is letters only
}};

[[nodiscard]] constexpr bool inV1Repertoire(char32_t point) noexcept {
    return std::ranges::any_of(v1Repertoire, [point](const RepertoireRange& range) noexcept {
        return point >= range.first && point <= range.last;
    });
}

/// The Hebrew letters and punctuation a right-to-left locale may hold (ADR-052). The points are `isHebrewMark()` (ADR-088);
/// the cantillation marks are in neither.
constexpr std::array<RepertoireRange, 6> hebrewRepertoire{{
    {U'\u05BE', U'\u05BE'},
    {U'\u05C0', U'\u05C0'},
    {U'\u05C3', U'\u05C3'},
    {U'\u05C6', U'\u05C6'},
    {U'\u05D0', U'\u05EA'},
    {U'\u05EF', U'\u05F4'},
}};

[[nodiscard]] constexpr bool inHebrewRepertoire(char32_t point) noexcept {
    return std::ranges::any_of(hebrewRepertoire, [point](const RepertoireRange& range) noexcept {
        return point >= range.first && point <= range.last;
    });
}

/// The Arabic a right-to-left locale may hold (ADR-088): the comma, semicolon and question mark, the letters of the
/// Arabic alphabet (hamza to ghain, feh to yeh) and the vowel signs. The tatweel, the letters of other languages that
/// write Arabic, the Arabic-Indic digits and the joiners are outside it: each would need a decision no reader has made.
constexpr std::array<RepertoireRange, 5> arabicRepertoire{{
    {U'\u060C', U'\u060C'},
    {U'\u061B', U'\u061B'},
    {U'\u061F', U'\u061F'},
    {U'\u0621', U'\u063A'},
    {U'\u0641', U'\u064A'},
}};

[[nodiscard]] constexpr bool inArabicRepertoire(char32_t point) noexcept {
    return isArabicMark(point) || std::ranges::any_of(arabicRepertoire, [point](const RepertoireRange& range) noexcept {
               return point >= range.first && point <= range.last;
           });
}

/// Everything of Hebrew and Arabic a right-to-left locale may hold. Left to right, all of it is refused.
[[nodiscard]] constexpr bool inRightToLeftRepertoire(char32_t point) noexcept {
    return inHebrewRepertoire(point) || isHebrewMark(point) || inArabicRepertoire(point);
}

/// Whether a hyphen followed by `point` is a break opportunity: only before a letter or a digit.
/// ASCII is tested exactly; outside it every code point of the v1 repertoire at or above U+00C0 is a
/// letter except the two Latin-1 operators, and U+00A0..U+00BF are punctuation and symbols.
[[nodiscard]] constexpr bool startsWord(char32_t point) noexcept {
    if (point < 0x80) {
        return (point >= U'0' && point <= U'9') || (point >= U'A' && point <= U'Z') || (point >= U'a' && point <= U'z');
    }
    return point >= 0x00C0 && point != 0x00D7 && point != 0x00F7 && !isMark(point);
}

/// What the line-breaking core found: the half-open code-point ranges of the lines, or why it stopped.
struct BreakCore {
    enum class Stop : std::uint8_t { None, LeadingSpace, WordTooWide, Refused };

    std::vector<std::pair<std::size_t, std::size_t>> lines;
    Stop                                             stop{Stop::None};
    std::size_t                                      at{0};     ///< where the word that did not fit starts
    std::size_t                                      atEnd{0};  ///< one past its last code point
};

/**
 * @brief The break rule itself, over any measure of a code-point range (#402, #424).
 *
 * `width(begin, end)` is how wide `[begin, end)` is as a line. The rule reads nothing else from the
 * font, which is what lets `breakByAdvance()` publish it over plain per-scalar advances, and a
 * sibling implementation check itself against those vectors. `breakLines()` states the rule.
 */
template <typename Width>
[[nodiscard]] BreakCore breakCore(const std::vector<char32_t>& points, std::int64_t maxWidth, const Width& width,
                                  const std::vector<std::size_t>* committed = nullptr) {
    struct Chunk {
        std::size_t begin;
        std::size_t visibleEnd;  // one past the last non-space code point
        std::size_t end;         // one past the trailing spaces
    };
    BreakCore          result;
    std::vector<Chunk> chunks;
    std::size_t        i = 0;
    if (!points.empty() && points[0] == U' ') {
        result.stop = BreakCore::Stop::LeadingSpace;
        return result;
    }
    if (thaibreak::containsThai({points.data(), points.size()})) {
        // A string that holds Thai breaks at the opportunities committed for it and nowhere else (ADR-090 decision 6). Without a list, or
        // with one that is not increasing and inside the string, it is not broken at all: the callers say which, with their own codes.
        if (committed == nullptr) {
            result.stop = BreakCore::Stop::Refused;
            return result;
        }
        std::size_t begin = 0;
        const auto  close = [&](std::size_t end) {
            std::size_t visibleEnd = end;
            while (visibleEnd > begin && points[visibleEnd - 1] == U' ') {
                --visibleEnd;
            }
            chunks.push_back(Chunk{begin, visibleEnd, end});
            begin = end;
        };
        for (const std::size_t offset : *committed) {
            if (offset <= begin || offset >= points.size()) {
                result.stop = BreakCore::Stop::Refused;
                return result;
            }
            close(offset);
        }
        close(points.size());
        i = points.size();
    } else if (breaksByUnicodeRules({points.data(), points.size()})) {
        // UAX #14, with no boundary inside a value and its unit offered. A line ends at an allowed boundary, and the
        // spaces before it are dropped, as in the rule below. A hard break is not something a wrapped string may hold.
        const auto opportunities = linebreak::opportunitiesOf({points.data(), points.size()});
        // The boundary after the last character is always mandatory, so a hard break is looked for in the characters themselves:
        // at the start, the end, between, or alone.
        const auto hardBreak = [](char32_t point) {
            const linebreak::Class cls = linebreak::classOf(point);
            return cls == linebreak::Class::BK || cls == linebreak::Class::CR || cls == linebreak::Class::LF || cls == linebreak::Class::NL;
        };
        if (!opportunities.has_value() || std::ranges::any_of(points, hardBreak)) {
            result.stop = BreakCore::Stop::Refused;
            return result;
        }
        std::size_t begin = 0;
        for (std::size_t at = 1; at <= points.size(); ++at) {
            if ((*opportunities)[at] == linebreak::Opportunity::Prohibited) {
                continue;
            }
            if ((*opportunities)[at] == linebreak::Opportunity::Mandatory && at < points.size()) {
                result.stop = BreakCore::Stop::Refused;
                return result;
            }
            std::size_t visibleEnd = at;
            while (visibleEnd > begin && points[visibleEnd - 1] == U' ') {
                --visibleEnd;
            }
            chunks.push_back(Chunk{begin, visibleEnd, at});
            begin = at;
        }
        i = points.size();
    }
    while (i < points.size()) {
        const std::size_t begin = i;
        while (i < points.size() && points[i] != U' ') {
            const bool hyphenBreak = points[i] == U'-' && i > begin && i + 1 < points.size() && startsWord(points[i + 1]);
            ++i;
            if (hyphenBreak) {
                break;
            }
        }
        const std::size_t visibleEnd = i;
        while (i < points.size() && points[i] == U' ') {
            ++i;
        }
        chunks.push_back(Chunk{begin, visibleEnd, i});
    }
    if (chunks.empty()) {
        result.lines.emplace_back(std::size_t{0}, points.size());
        return result;
    }

    std::size_t first = 0;
    while (first < chunks.size()) {
        if (width(chunks[first].begin, chunks[first].visibleEnd) > maxWidth) {
            result.stop  = BreakCore::Stop::WordTooWide;
            result.at    = chunks[first].begin;
            result.atEnd = chunks[first].visibleEnd;
            return result;
        }
        std::size_t last = first;
        while (last + 1 < chunks.size() && width(chunks[first].begin, chunks[last + 1].visibleEnd) <= maxWidth) {
            ++last;
        }
        result.lines.emplace_back(chunks[first].begin, chunks[last].visibleEnd);
        first = last + 1;
    }
    return result;
}

/// Signed font units to pixels, rounded half away from zero, so a mark left of or below its origin rounds as its mirror does.
[[nodiscard]] std::int64_t toSignedPixels(std::int64_t units, const fontpkg::FontPackage& font) noexcept {
    return units >= 0 ? toPixels(units, font.pixelSize, font.unitsPerEm) : -toPixels(-units, font.pixelSize, font.unitsPerEm);
}

/// Bases that drop their dot under a mark above. Drawing one needs a substitution this baker does not make.
[[nodiscard]] constexpr bool isSoftDotted(char32_t point) noexcept {
    constexpr std::array<char32_t, 9> softDotted{0x0069, 0x006A, 0x012F, 0x0249, 0x03F3, 0x0456, 0x0458, 0x1E2D, 0x1ECB};
    return std::ranges::find(softDotted, point) != softDotted.end();
}

[[nodiscard]] constexpr gpos::Script scriptOf(char32_t base) noexcept {
    if (base >= 0x0590 && base <= 0x05FF) {
        return gpos::Script::Hebrew;
    }
    if (base >= 0x0600 && base <= 0x06FF) {
        return gpos::Script::Arabic;
    }
    if (base >= 0x0370 && base <= 0x03FF) {
        return gpos::Script::Greek;
    }
    if (base >= 0x0400 && base <= 0x052F) {
        return gpos::Script::Cyrillic;
    }
    return gpos::Script::Latin;
}

/// The kerning of the glyphs a package draws from its source face (ADR-086).
///
/// Between two code points of the v1 repertoire, in integer font units, from the source the font's own tables make
/// win: `GPOS` `kern` when the font has one, else the legacy `kern` table. A pair a record would move by more than the
/// first glyph's advance, two sources that disagree on a pair, and an adjustment the package cannot hold are refused.
std::optional<KerningPlan> planKerning(std::span<const std::byte> face, const FontSpec& spec, const std::vector<BakedGlyph>& glyphs,
                                       std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics) {
    KerningPlan plan;
    if (spec.kerningSource == "none") {
        plan.unread = true;  // an author's decision, which the report states
        return plan;
    }
    std::string error;
    // A recipe that chose a source has the other left unread: its malformation is not this bake's concern.
    std::optional<gpos::KernSource> only;
    if (spec.kerningSource == "gpos") {
        only = gpos::KernSource::Gpos;
    } else if (spec.kerningSource == "kern") {
        only = gpos::KernSource::Legacy;
    }
    const auto  kerning = gpos::Kerning::parse(face, error, only);
    if (!kerning.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, kerningUnusable, std::format("the kerning of the font cannot be read: {}", error),
               "A font whose kern tables are malformed is not baked: nothing is skipped silently. [kerning] source = \"none\" bakes no "
               "kerning, as a decision the report states (ADR-086).");
        return std::nullopt;
    }
    plan.source = kerning->source();
    plan.legacy = kerning->hasLegacy();
    // An author's choice between the two sources replaces the baker's: the one not chosen is not consulted.
    const bool wantsGpos   = spec.kerningSource == "gpos";
    const bool wantsLegacy = spec.kerningSource == "kern";
    if (wantsGpos || wantsLegacy) {
        const gpos::KernSource chosen = wantsGpos ? gpos::KernSource::Gpos : gpos::KernSource::Legacy;
        if (!kerning->has(chosen)) {
            report(diagnostics, std::string{recipePath}, 0, kerningUnusable,
                   std::format("[kerning] source is \"{}\", and the font has no such kerning", spec.kerningSource),
                   "Name a source the font has, or write \"none\".");
            return std::nullopt;
        }
        plan.ignored = plan.legacy && wantsGpos;
        plan.source  = chosen;
    }
    if (plan.source == gpos::KernSource::None) {
        return plan;
    }

    // The glyphs of the source face that the package holds by code point, in code-point order.
    std::vector<std::pair<char32_t, std::uint16_t>> drawn;
    for (const BakedGlyph& glyph : glyphs) {
        if (!glyph.shaped && glyph.face == 0 && inV1Repertoire(glyph.codePoint)) {
            drawn.emplace_back(glyph.codePoint, glyph.glyphIndex);
        }
    }
    std::ranges::sort(drawn);

    constexpr std::array<gpos::Script, 3> scripts{gpos::Script::Latin, gpos::Script::Greek, gpos::Script::Cyrillic};
    const auto scriptIndex = [](char32_t point) -> std::optional<std::size_t> {
        const auto own = substitutionScript(point);
        return own.has_value() ? std::optional{static_cast<std::size_t>(*own)} : std::nullopt;
    };
    const auto refuse = [&](char32_t left, char32_t right, std::string what, std::string help) {
        report(diagnostics, std::string{recipePath}, 0, kerningUnusable,
               std::format("the pair U+{:04X} U+{:04X} {}", static_cast<std::uint32_t>(left), static_cast<std::uint32_t>(right), what), std::move(help));
    };

    for (const auto& [leftPoint, leftGlyph] : drawn) {
        for (const auto& [rightPoint, rightGlyph] : drawn) {
            const auto leftScript  = scriptIndex(leftPoint);
            const auto rightScript = scriptIndex(rightPoint);
            if (leftScript.has_value() && rightScript.has_value() && *leftScript != *rightScript) {
                continue;  // two scripts are two runs, and a run is all a lookup sees
            }
            // A script of its own decides; two characters with none could be in any run, so every script must agree.
            std::vector<gpos::Script> candidates;
            if (leftScript.has_value() || rightScript.has_value()) {
                candidates.push_back(scripts[leftScript.has_value() ? *leftScript : *rightScript]);
            } else {
                candidates.assign(scripts.begin(), scripts.end());
            }
            gpos::KernValue decided;
            bool            first = true;
            for (const gpos::Script script : candidates) {
                const gpos::KernValue value = plan.source == gpos::KernSource::Gpos ? kerning->gpos(script, leftGlyph, rightGlyph)
                                                                                  : kerning->legacy(leftGlyph, rightGlyph);
                if (first) {
                    decided = value;
                    first   = false;
                } else if (value.value != decided.value || value.unrepresentable != decided.unrepresentable) {
                    refuse(leftPoint, rightPoint, "is kerned differently under Latin, Greek and Cyrillic, and neither character says which run it is in",
                           "The baked pair is one number: a font that kerns the pair per script cannot be baked for these characters.");
                    return std::nullopt;
                }
            }
            if (decided.unrepresentable) {
                refuse(leftPoint, rightPoint, "has a kern record that moves more than the first glyph's advance (a placement, a vertical move, or a second value record)",
                       "A pair adjustment is one horizontal number; a font that kerns this pair otherwise is not baked (ADR-086).");
                return std::nullopt;
            }
            if (plan.source == gpos::KernSource::Gpos && plan.legacy && !plan.ignored) {
                const gpos::KernValue legacy = kerning->legacy(leftGlyph, rightGlyph);
                ++plan.compared;
                if (legacy.value != decided.value) {
                    report(diagnostics, std::string{recipePath}, 0, kerningSourcesDisagree,
                           std::format("the font's GPOS kern feature gives U+{:04X} U+{:04X} {} font units and its kern table {}",
                                       static_cast<std::uint32_t>(leftPoint), static_cast<std::uint32_t>(rightPoint), decided.value, legacy.value),
                           "One source wins per font, and a font whose two sources differ is not baked: the maintainer decides which is the font's own (ADR-086).");
                    return std::nullopt;
                }
            }
            if (decided.value == 0) {
                continue;
            }
            if (decided.value < std::numeric_limits<std::int16_t>::min() || decided.value > std::numeric_limits<std::int16_t>::max()) {
                refuse(leftPoint, rightPoint, std::format("is kerned by {} font units, which a package cannot hold", decided.value),
                       "A pair adjustment is a signed 16-bit number of font units.");
                return std::nullopt;
            }
            plan.pairs.push_back({.left = leftPoint, .right = rightPoint, .adjustment = static_cast<std::int16_t>(decided.value)});
        }
    }
    return plan;
}

/// One glyph of a shaped line: pixels from the line's left edge and from its baseline, y down.
struct PlacedGlyph {
    const fontpkg::GlyphRecord* glyph{nullptr};
    std::int64_t                x{0};
    std::int64_t                y{0};
};

/// Why a line cannot be drawn as written, for the first code point that cannot.
struct ShapeFailure {
    std::string_view code;
    std::string      what;
    std::string      help;
};

struct ShapedLine {
    std::vector<PlacedGlyph>    glyphs;
    std::int64_t                pen{0};  ///< font units after the last glyph
    std::optional<ShapeFailure> failure;
};

/**
 * @brief Positions `[begin, end)` of a normalised string: a pen walk for the bases, GPOS anchors for the marks.
 *
 * A mark takes no advance. The first mark of a combining class attaches to the base (`mark`); a further mark of the
 * same class attaches to the one before it (`mkmk`), never back to the base, which would draw the two on top of each
 * other. A pair the font anchors nowhere is refused: no position is invented. Without a mark, the result is the pen
 * walk this baker has always done, record for record. A failure keeps walking, so a width can still be measured.
 */
/// What shaping a line may use: the mark anchors, and unless the text is right to left, the substitutions.
struct Shaping {
    const ShapingSource* source{nullptr};
    std::string_view     language{};
    bool                 substitute{true};
    bool                 placeMarks{true};      ///< false for message pieces, which place no mark
    bool*                substituted{nullptr};  ///< set once any glyph of any line was replaced
    bool                 rightToLeft{false};    ///< the locale is written right to left: Hebrew and Arabic may be drawn (ADR-088)

    [[nodiscard]] const gpos::MarkPositioning* anchors() const noexcept {
        return placeMarks && source != nullptr && source->anchors.has_value() ? &*source->anchors : nullptr;
    }

    /// The font's kerning, read with its anchors: what a mark between two letters does to a kerned pair.
    [[nodiscard]] const gpos::Kerning* kerning() const noexcept {
        return source != nullptr && source->kerning.has_value() ? &*source->kerning : nullptr;
    }
};

/// One glyph of a line before it is placed.
struct LineItem {
    char32_t                    point;  ///< the code point it came from
    const fontpkg::GlyphRecord* glyph;
    bool                        substituted{false};
    bool                        interleaved{false};  ///< a ligature that skipped a mark between its components (ADR-086)
    std::size_t                 source{0};            ///< the logical index of the code point, within the line (right to left only)
    std::optional<std::int64_t> advance{};            ///< font units, when cursive attachment changed it (ADR-088)
    std::int64_t                xOffset{0};           ///< font units, from the pen
    std::int64_t                yOffset{0};           ///< font units, y up
};

/// Replaces the items of a line with what `ccmp` and `locl` make of them (ADR-065). `logical` says the items are a
/// right-to-left line in the order it was written, which Arabic and Hebrew are substituted in (ADR-088): the closed
/// Arabic feature list, each letter in the form its neighbours give it, and the Latin of a value left as it is.
void substituteLine(const fontpkg::FontPackage& font, const Shaping& shaping, std::vector<LineItem>& items,
                    const auto& fail, bool logical = false) {
    if (shaping.source == nullptr || (!shaping.substitute && !logical)) {
        return;
    }
    const ShapingSource&                      source = *shaping.source;
    std::vector<char32_t>                 points;
    std::vector<std::optional<FaceGlyph>> mapped;
    for (const LineItem& item : items) {
        points.push_back(item.point);
        mapped.push_back(logical ? faceGlyphLogical(source.faces, item.point) : faceGlyphFor(source.faces, item.point));
    }
    std::vector<gsub::Glyph> shaped;
    std::vector<gsub::Glyph> runs;
    const std::vector<joining::Form> forms = logical ? joining::formsOf(points) : std::vector<joining::Form>{};
    if (const auto refusal = substituteRuns(source.substitutions, shaping.language, points, mapped, runs, forms, logical); refusal.has_value()) {
        fail(substitutionRefused, refusal->what,
             logical ? "Only the closed Arabic and Hebrew feature lists of ADR-088 are applied." : "Only the ccmp and locl features of Tier 1 are applied.");
        return;
    }
    if (std::ranges::none_of(runs, [](const gsub::Glyph& glyph) { return glyph.substituted; })) {
        return;
    }
    if (shaping.substituted != nullptr) {
        *shaping.substituted = true;
    }
    // The runs leave out what the face does not draw, which stays where it was.
    std::vector<LineItem> result;
    std::size_t           next = 0;
    const auto            keepUnmapped = [&](std::size_t until) {
        for (; next < until; ++next) {
            if (!mapped[next].has_value()) {
                result.push_back(items[next]);
            }
        }
    };
    for (const gsub::Glyph& glyph : runs) {
        keepUnmapped(glyph.source);
        const char32_t point = points[glyph.source];
        if (!glyph.substituted) {
            result.push_back(items[glyph.source]);
            continue;
        }
        // A glyph index means something only within its face.
        const std::size_t           face   = mapped[glyph.source]->face;
        const fontpkg::GlyphRecord* record = nullptr;
        for (const fontpkg::GlyphRecord& candidate : font.glyphs) {
            std::size_t drawnBy = candidate.face;
            if (!candidate.shaped) {
                const auto own = faceGlyphFor(source.faces, candidate.codePoint);
                drawnBy        = own.has_value() ? own->face : source.faces.size();
            }
            if (candidate.glyphIndex == glyph.id && drawnBy == face) {
                record = &candidate;
                break;
            }
        }
        if (record == nullptr) {
            fail(shapedGlyphNotBaked,
                 std::format("shapes U+{:04X} to glyph {}, which the font package '{}' does not hold", static_cast<std::uint32_t>(point), glyph.id,
                             font.id),
                 "List this text recipe in the font recipe's [shaping] texts (or its [subset] texts) and re-bake the font.");
            return;
        }
        if (source.substitutions[face].definitions().classOf(glyph.id) == 3 && !isMark(point)) {
            fail(substitutionRefused,
                 std::format("decomposes U+{:04X} into a mark the baker cannot place", static_cast<std::uint32_t>(point)),
                 "Write the string without this character.");
            return;
        }
        source.replaced.insert(face);
        result.push_back({.point = point, .glyph = record, .substituted = true, .interleaved = glyph.interleaved, .source = items[glyph.source].source});
    }
    keepUnmapped(items.size());
    items = std::move(result);
}

/// One mark placed on the base of its cluster, as the layout remembers it for the next mark.
struct Attached {
    std::uint16_t glyphIndex;
    std::uint8_t  combining;
    std::int64_t  x;  ///< font units, y up
    std::int64_t  y;
    std::int64_t  left;  ///< ink rectangle in pixels, y down
    std::int64_t  top;
    std::int64_t  right;
    std::int64_t  bottom;
};

/// The glyph of each code point of `points[begin, end)` the package draws, or the first failure; `source` is the index
/// relative to `begin`. `joined` is whether the line is shaped as a whole (right to left), which Arabic needs: shaped
/// one visual piece at a time it would be drawn unjoined.
template <typename Fail>
[[nodiscard]] std::vector<LineItem> buildItems(const fontpkg::FontPackage& font, const Shaping& shaping, const std::vector<char32_t>& points,
                                               std::size_t begin, std::size_t end, bool joined, const Fail& fail) {
    std::vector<LineItem> items;
    for (std::size_t i = begin; i < end; ++i) {
        const char32_t point = points[i];
        const auto     value = static_cast<std::uint32_t>(point);
        // Asked before `find()`, on purpose. A code point outside the model is refused whether or not the font happens
        // to bake it, and reporting "the font cannot draw this" for a glyph that is plainly in the atlas would send an
        // author to widen a charset that is already wide enough.
        const bool ownMark = isPositionableMark(point) && (isGenericMark(point) || shaping.rightToLeft);
        if (!inV1Repertoire(point) && !(shaping.rightToLeft && inRightToLeftRepertoire(point)) && !ownMark) {
            fail(unsupportedRepertoire, std::format("contains U+{:04X}, which this baker's shaping model does not cover", value),
                 "The scope is Latin, Greek and Cyrillic, and Hebrew and Arabic in a right-to-left locale (ADR-010, ADR-039, ADR-052, ADR-088).");
            continue;
        }
        if (!joined && inArabicRepertoire(point)) {
            fail(unsupportedRepertoire, std::format("contains the Arabic U+{:04X} where it cannot be joined to its neighbours", value),
                 "Arabic is shaped over a whole string. A message piece is drawn on its own, so Arabic is not baked in a message (ADR-088).");
            continue;
        }
        const fontpkg::GlyphRecord* glyph = font.find(point);
        if (glyph == nullptr) {
            // Fail rather than substitute. ADR-010 leaves the runtime no fallback, so a glyph this baker cannot place
            // is one that would be missing on the device.
            fail(stringNotDrawable, std::format("contains U+{:04X}, which the font package '{}' cannot draw", value, font.id),
                 "Widen the font recipe's charset or [marks], or write the string with characters it bakes. A [subset] font draws only what "
                 "the recipes its [subset] texts list need: list this one there and re-bake the font.");
            continue;
        }
        items.push_back({.point = point, .glyph = glyph, .source = i - begin});
    }
    return items;
}

/// Positions `items`, already in the order they are drawn, on a pen: bases advance it, marks attach to the base before them.
[[nodiscard]] ShapedLine layoutItems(const fontpkg::FontPackage& font, const Shaping& shaping, std::vector<LineItem> items, ShapedLine line) {
    const LineItem*       base      = nullptr;
    std::int64_t          baseUnits = 0;
    std::vector<Attached> cluster;

    const auto fail = [&line](std::string_view code, std::string what, std::string help) {
        if (!line.failure.has_value()) {
            line.failure = ShapeFailure{code, std::move(what), std::move(help)};
        }
    };
    const gpos::MarkPositioning* anchors = shaping.anchors();

    // The script run each item is in, as `substituteRuns()` sets them: a character with no script of its own stays in
    // the run before it, and the first run takes the first script the line states. Kerning does not cross two runs.
    std::vector<gsub::Script> runOf(items.size(), gsub::Script::Latin);
    {
        std::optional<gsub::Script> first;
        for (const LineItem& item : items) {
            if (!first.has_value()) {
                first = substitutionScript(item.point);
            }
        }
        gsub::Script current = first.value_or(gsub::Script::Latin);
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (const auto own = substitutionScript(items[i].point); own.has_value()) {
                current = *own;
            }
            runOf[i] = current;
        }
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        const char32_t              point = items[i].point;
        const auto                  value = static_cast<std::uint32_t>(point);
        const fontpkg::GlyphRecord* glyph = items[i].glyph;

        if (!isMark(point)) {
            // A run's origin is its own left edge, and `toPixels()` rounds only a non-negative pen.
            if (line.pen < 0) {
                fail(runOriginNegative, std::format("has kerning that moves the pen to {} font units, left of the run's origin", line.pen),
                     "A run starts at its own left edge; adjust the font package's kerning.");
                line.pen = 0;
            }
            // Offsets and an advance of cursive attachment (ADR-088) are zero and the glyph's own for every other line.
            line.glyphs.push_back({glyph, toPixels(line.pen, font.pixelSize, font.unitsPerEm) + toSignedPixels(items[i].xOffset, font),
                                   -toSignedPixels(items[i].yOffset, font)});
            base      = &items[i];
            baseUnits = line.pen + items[i].xOffset;
            cluster.clear();
            line.pen += items[i].advance.value_or(glyph->advanceWidth);
            // Kerning is between bases: a mark between two letters does not separate them.
            std::size_t next = i + 1;
            while (next < items.size() && isMark(items[next].point)) {
                ++next;
            }
            // Kerning is baked by code point, so it says nothing about a glyph a substitution chose, and it is
            // between letters of one script run, as the font's own lookups would find them.
            if (next < items.size() && !items[i].substituted && !items[next].substituted && runOf[i] == runOf[next]
                && static_cast<std::size_t>(runOf[i]) <= static_cast<std::size_t>(gsub::Script::Cyrillic)) {
                const std::int16_t kerned = font.kerningFor(point, items[next].point);
                // A glyph a fallback face draws has a number in that face, which the first face's lookups cannot judge.
                const bool foreign = anchors != nullptr && (anchors->foreign.contains(point) || anchors->foreign.contains(items[next].point));
                if (next > i + 1 && !foreign) {
                    // Marks between the two: the font kerns across them only where its lookups skip them (ADR-086 D4).
                    // Judged per lookup whatever the sum is: two lookups that cancel adjacent may differ across a mark.
                    std::vector<std::uint16_t> between;
                    for (std::size_t m = i + 1; m < next; ++m) {
                        between.push_back(items[m].glyph->glyphIndex);
                    }
                    const gpos::Kerning* kerning = shaping.kerning();
                    if (kerning == nullptr) {
                        if (kerned != 0) {
                            fail(kerningAcrossMark,
                                 std::format("has U+{:04X} and U+{:04X} kerned by {} with a mark between them, and no font file to say whether it kerns across it",
                                             value, static_cast<std::uint32_t>(items[next].point), kerned),
                                 "Write the pair without the mark between, or bake the string from a font package with its report.");
                        }
                    } else {
                        switch (kerning->crossing(static_cast<gpos::Script>(runOf[i]), glyph->glyphIndex, items[next].glyph->glyphIndex, between)) {
                            case gpos::Kerning::Crossing::Passes:
                                line.pen += kerned;
                                break;
                            case gpos::Kerning::Crossing::Blocked:
                                break;  // the font kerns nothing across it, and so neither does this line
                            case gpos::Kerning::Crossing::Mixed:
                                fail(kerningAcrossMark,
                                     std::format("has U+{:04X} and U+{:04X} with a mark between them that only some of the font's kern lookups, which hold the pair, skip",
                                                 value, static_cast<std::uint32_t>(items[next].point)),
                                     "No single adjustment is the font's: write the pair without the mark between.");
                                break;
                        }
                    }
                } else {
                    line.pen += kerned;
                }
            }
            continue;
        }

        if (base != nullptr && anchors != nullptr && anchors->foreign.contains(base->point)) {
            // Anchors are indexed by the first face's glyph numbers, which say nothing about a glyph another face drew.
            fail(markUnanchored, std::format("has the mark U+{:04X} on U+{:04X}, which a fallback face draws", value,
                                             static_cast<std::uint32_t>(base->point)),
                 "A mark is placed only on a letter of the font's first face.");
            continue;
        }
        if (base == nullptr || base->point == U' ' || base->point == 0x00A0 || anchors == nullptr) {
            fail(markUnanchored, std::format("has the mark U+{:04X} with no letter to carry it", value),
                 "A combining mark follows the letter it belongs to.");
            continue;
        }
        const std::uint8_t combining = normalize::combiningClass(point);
        // A substitution to the font's dotless i or j (`ccmp`) removes the dot a mark above would otherwise sit on.
        const bool dotRemoved = base->substituted && std::ranges::any_of(std::array{U'\u0131', U'\u0237'}, [&](char32_t dotless) {
            return truetype::glyphForCodePoint(shaping.source->faces.front(), dotless) == base->glyph->glyphIndex;
        });
        if (combining == 230 && isSoftDotted(base->point) && !dotRemoved) {
            fail(markOnSoftDotted,
                 std::format("puts U+{:04X} above U+{:04X}, whose dot would have to be removed", value,
                             static_cast<std::uint32_t>(base->point)),
                 "No precomposed form exists and the font's 'ccmp' does not remove the dot.");
            continue;
        }
        if (base->interleaved) {
            // The font anchors a ligature's marks per component, and a mark the ligature skipped belongs to one of them.
            fail(markUnanchored, std::format("has the mark U+{:04X} on a ligature a mark separated the components of", value),
                 "No component is guessed: write the string without a mark inside the ligature.");
            continue;
        }
        const auto previous = std::ranges::find(cluster.rbegin(), cluster.rend(), combining, &Attached::combining);
        const bool onMark   = previous != cluster.rend();
        const auto offset   = anchors->offset(scriptOf(base->point), onMark ? gpos::Target::Mark : gpos::Target::Base,
                                              onMark ? previous->glyphIndex : base->glyph->glyphIndex, glyph->glyphIndex);
        if (!offset.has_value()) {
            fail(markUnanchored,
                 std::format("has the mark U+{:04X}, for which the font anchors no position on {}", value,
                             onMark ? std::string{"the mark before it"}
                                    : std::format("U+{:04X}", static_cast<std::uint32_t>(base->point))),
                 "No position is guessed: write the string without this sequence, or approve a font that anchors it.");
            continue;
        }
        const std::int64_t unitsX = (onMark ? previous->x : baseUnits) + offset->x;
        const std::int64_t unitsY = (onMark ? previous->y : base->yOffset) + offset->y;
        const std::int64_t x      = toSignedPixels(unitsX, font);
        const std::int64_t y      = -toSignedPixels(unitsY, font);
        Attached           placed{glyph->glyphIndex,
                        combining,
                        unitsX,
                        unitsY,
                        x + glyph->bitmapOriginX,
                        y - glyph->bitmapOriginY,
                        x + glyph->bitmapOriginX + glyph->width,
                        y - glyph->bitmapOriginY + glyph->height};
        // A mark drawn over another, or over the accent a precomposed base already carries, reads as neither. Edges
        // may touch; more than half of the mark's box may not lie on the other. A mark that attaches into its base
        // (cedilla, ogonek: class below 216) overlaps it by design and is not held to the base.
        const auto covered = [&placed](std::int64_t left, std::int64_t top, std::int64_t right, std::int64_t bottom) {
            const std::int64_t width   = std::min(placed.right, right) - std::max(placed.left, left);
            const std::int64_t height  = std::min(placed.bottom, bottom) - std::max(placed.top, top);
            const std::int64_t smaller = std::min((placed.right - placed.left) * (placed.bottom - placed.top), (right - left) * (bottom - top));
            return width > 0 && height > 0 && 2 * width * height > smaller;
        };
        const std::int64_t baseX   = toSignedPixels(baseUnits, font) + base->glyph->bitmapOriginX;
        const std::int64_t baseTop = -std::int64_t{base->glyph->bitmapOriginY} - toSignedPixels(base->yOffset, font);
        const bool onBaseInk = combining >= 216 && covered(baseX, baseTop, baseX + base->glyph->width, baseTop + base->glyph->height);
        const bool onAMark   = std::ranges::any_of(cluster, [&covered](const Attached& other) {
            return covered(other.left, other.top, other.right, other.bottom);
        });
        if (onBaseInk || onAMark) {
            fail(marksCollide, std::format("draws the mark U+{:04X} over {}", value, onAMark ? "another mark" : "its letter"),
                 "The font's anchors do not separate them at this size.");
        }
        cluster.push_back(placed);
        line.glyphs.push_back({glyph, x, y});
    }
    return line;
}


[[nodiscard]] ShapedLine shapeLine(const fontpkg::FontPackage& font, const Shaping& shaping, const std::vector<char32_t>& points,
                                   std::size_t begin, std::size_t end) {
    ShapedLine line;
    const auto fail = [&line](std::string_view code, std::string what, std::string help) {
        if (!line.failure.has_value()) {
            line.failure = ShapeFailure{code, std::move(what), std::move(help)};
        }
    };
    std::vector<LineItem> items = buildItems(font, shaping, points, begin, end, false, fail);
    substituteLine(font, shaping, items, fail);
    return layoutItems(font, shaping, std::move(items), std::move(line));
}

/// The face of the chain that drew a glyph record of the package.
[[nodiscard]] std::size_t faceOfRecord(const ShapingSource& source, const fontpkg::GlyphRecord& record) {
    if (record.shaped) {
        return record.face;
    }
    const auto own = faceGlyphFor(source.faces, record.codePoint);
    return own.has_value() ? own->face : source.faces.size();
}

/**
 * @brief Positions `[begin, end)` of a right-to-left string: shaped in logical order, then drawn in visual order (ADR-088).
 *
 * The letters of a line are joined and substituted as they were written, since a letter's form depends on its neighbours
 * in reading order; the glyphs are then taken to the order the bidirectional algorithm gives. A letter and the marks
 * written after it are one cluster and travel together, base first, so the layout finds each mark after its base as it
 * does for a left-to-right line. The ordering never reads a code point's own class, only the algorithm's rank for the
 * cluster's base.
 */
[[nodiscard]] ShapedLine shapeLineRtl(const fontpkg::FontPackage& font, const Shaping& shaping, const bidi::RightToLeft& text,
                                      std::size_t begin, std::size_t end) {
    ShapedLine line;
    const auto fail = [&line](std::string_view code, std::string what, std::string help) {
        if (!line.failure.has_value()) {
            line.failure = ShapeFailure{code, std::move(what), std::move(help)};
        }
    };
    constexpr std::size_t unplaced = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> rank(end - begin, unplaced);
    std::vector<char32_t>    drawn(end - begin, U'\0');
    const std::vector<bidi::Visual> visual = text.line(begin, end);
    for (std::size_t place = 0; place < visual.size(); ++place) {
        const bidi::Visual& glyph = visual[place];
        if (glyph.index < begin || glyph.index >= end) {
            fail(directionUnbakeable, "has a character outside the line in its visual order", "Report this string.");
            return line;
        }
        if (glyph.mirrorless) {
            fail(directionUnbakeable,
                 std::format("holds U+{:04X}, which must be mirrored and no character depicts mirrored", static_cast<std::uint32_t>(glyph.point)),
                 "Drawing it needs the font's 'rtlm' feature, which this baker does not apply (ADR-088 decision 6).");
            return line;
        }
        rank[glyph.index - begin]  = place;
        drawn[glyph.index - begin] = glyph.point;
    }
    if (std::ranges::contains(rank, unplaced)) {
        fail(directionUnbakeable, "has a character the bidirectional algorithm removed", "Write the string without formatting characters.");
        return line;
    }

    std::vector<LineItem> items = buildItems(font, shaping, drawn, 0, drawn.size(), true, fail);
    if (line.failure.has_value()) {
        return layoutItems(font, shaping, std::move(items), std::move(line));  // measured as far as it goes; the caller refuses
    }
    // A mark belongs to a letter of its own script, written just before it, marks aside: it is never placed on a space, a
    // digit or another script's letter, whatever the font would anchor.
    for (std::size_t i = 0; i < items.size(); ++i) {
        const char32_t mark = items[i].point;
        if (!isHebrewMark(mark) && !isArabicMark(mark)) {
            continue;
        }
        std::size_t before = i;
        while (before > 0 && (isHebrewMark(items[before - 1].point) || isArabicMark(items[before - 1].point))) {
            --before;
        }
        const bool lettered = before > 0 && (isArabicMark(mark) ? (items[before - 1].point >= 0x0621 && items[before - 1].point <= 0x064A
                                                                    && inArabicRepertoire(items[before - 1].point) && !isArabicMark(items[before - 1].point))
                                                                 : (items[before - 1].point >= 0x05D0 && items[before - 1].point <= 0x05EA));
        if (!lettered) {
            fail(markUnanchored, std::format("has the mark U+{:04X} with no letter of its own script to carry it", static_cast<std::uint32_t>(mark)),
                 "A vowel sign or a Hebrew point follows the letter it belongs to.");
            return layoutItems(font, shaping, std::move(items), std::move(line));
        }
    }
    const bool arabic = std::ranges::any_of(items, [](const LineItem& item) { return inArabicRepertoire(item.point) && !isArabicMark(item.point); });
    if (arabic && shaping.source == nullptr) {
        fail(shapingSourceUnusable, "holds Arabic, which is joined from the font file its package was baked from, and that file is not available",
             "Bake the font package first, so that its report names its source (ADR-088).");
        return layoutItems(font, shaping, std::move(items), std::move(line));
    }
    substituteLine(font, shaping, items, fail, true);
    if (line.failure.has_value()) {
        return layoutItems(font, shaping, std::move(items), std::move(line));
    }

    // Joining, `curs`, mark placement and the Arabic lookups are applied from the source face only. A letter of a right-to-left
    // script drawn by a fallback face would be shaped by tables that are not its own, so it is refused, not half shaped (ADR-088).
    if (shaping.source != nullptr) {
        for (const LineItem& item : items) {
            if (item.glyph != nullptr && inRightToLeftRepertoire(item.point) && faceOfRecord(*shaping.source, *item.glyph) != 0) {
                fail(cursiveRefused, std::format("has U+{:04X}, which a fallback face draws, and Arabic and Hebrew are joined and placed from the source face only", static_cast<std::uint32_t>(item.point)),
                     "Have the source face of the font recipe draw every Arabic and Hebrew letter of the string.");
                return layoutItems(font, shaping, std::move(items), std::move(line));
            }
        }
    }

    // Cursive attachment (`curs`), over each stretch of glyphs of the first face, in the order they were written.
    if (arabic && shaping.source->cursive.has_value()) {
        const ShapingSource& source = *shaping.source;
        for (std::size_t first = 0; first < items.size();) {
            if (faceOfRecord(source, *items[first].glyph) != 0) {
                ++first;
                continue;
            }
            std::size_t last = first;
            while (last < items.size() && faceOfRecord(source, *items[last].glyph) == 0) {
                ++last;
            }
            std::vector<gpos::CursiveGlyph> run;
            for (std::size_t i = first; i < last; ++i) {
                run.push_back({.id = items[i].glyph->glyphIndex, .advance = isMark(items[i].point) ? 0 : items[i].glyph->advanceWidth});
            }
            std::string error;
            const auto  placed = source.cursive->attach(run, true, error);
            if (!placed.has_value()) {
                fail(cursiveRefused, "cannot be joined by the font's cursive attachment: " + error, "Write the string with fewer letters, or approve a font that attaches it.");
                return layoutItems(font, shaping, std::move(items), std::move(line));
            }
            for (std::size_t i = first; i < last; ++i) {
                if (isMark(items[i].point)) {
                    continue;
                }
                const gpos::CursivePlacement& one = (*placed)[i - first];
                if (one.advance != items[i].glyph->advanceWidth) {
                    items[i].advance = one.advance;
                }
                items[i].xOffset = one.xOffset;
                items[i].yOffset = one.yOffset;
            }
            first = last;
        }
    }

    // Clusters, in the order of their base's place in the line as drawn.
    struct Cluster {
        std::size_t           place;
        std::vector<LineItem> members;
    };
    std::vector<Cluster> clusters;
    for (LineItem& item : items) {
        if (!isMark(item.point) || clusters.empty()) {
            clusters.push_back({.place = rank[item.source], .members = {}});
        }
        clusters.back().members.push_back(std::move(item));
    }
    std::ranges::stable_sort(clusters, {}, &Cluster::place);
    for (std::size_t i = 1; i < clusters.size(); ++i) {
        if (clusters[i].place == clusters[i - 1].place) {
            // One letter that became several glyphs: which of them is drawn first depends on the direction of the run.
            fail(substitutionRefused, "has a letter the font substitutes by several glyphs, whose order right to left the baker does not decide",
                 "Write the string without this letter, or approve a font that substitutes it by one glyph (ADR-088).");
            break;
        }
    }
    std::vector<LineItem> ordered;
    for (Cluster& cluster : clusters) {
        std::ranges::move(cluster.members, std::back_inserter(ordered));
    }
    return layoutItems(font, shaping, std::move(ordered), std::move(line));
}

/**
 * @brief How wide `[begin, end)` is as a line, in pixels.
 *
 * The larger of the pen after its last glyph and the span of the ink its glyph bitmaps paint, marks included. The
 * ink term is what the text budget measures a box against, so a glyph overhanging its advance cannot make an accepted
 * line fail that check. A glyph that cannot be placed counts as zero: positionRun() refuses it with its own diagnostic.
 */
[[nodiscard]] std::int64_t lineWidthPx(const fontpkg::FontPackage& font, const Shaping& shaping,
                                       const std::vector<char32_t>& points, std::size_t begin, std::size_t end,
                                       bool rightToLeftLocale = false) {
    ShapedLine line;
    // A right-to-left line is shaped as written and measured in the order it is drawn in. A string that cannot be laid
    // out is measured as stored; positionRun() refuses it with its own diagnostic.
    const auto text = rightToLeftLocale ? bidi::RightToLeft::of({points.data(), points.size()}) : std::optional<bidi::RightToLeft>{};
    if (text.has_value()) {
        line = shapeLineRtl(font, shaping, *text, begin, end);
    } else {
        line = shapeLine(font, shaping, points, begin, end);
    }
    std::int64_t     inkLeft{0};
    std::int64_t     inkRight{0};
    bool             inked{false};
    for (const PlacedGlyph& placed : line.glyphs) {
        if (placed.glyph->isBlank()) {
            continue;
        }
        const std::int64_t x = placed.x + placed.glyph->bitmapOriginX;
        inkLeft              = inked ? std::min(inkLeft, x) : x;
        inkRight             = inked ? std::max(inkRight, x + placed.glyph->width) : x + placed.glyph->width;
        inked                = true;
    }
    const std::int64_t advance = line.pen < 0 ? std::int64_t{0} : toPixels(line.pen, font.pixelSize, font.unitsPerEm);
    return std::max(advance, inked ? inkRight - inkLeft : std::int64_t{0});
}

/**
 * @brief Cuts a broken string to `limit` lines, the last ending in `...` (#447).
 *
 * The first `limit - 1` lines are kept as broken. The last keeps whole words from where it started,
 * as many as fit the width with the three full stops after them; a word is never split, so a line
 * whose first word leaves no room for them is a build error. `...` is U+002E three times rather
 * than U+2026: every approved font already draws it, so no atlas is re-baked for a punctuation mark.
 */
[[nodiscard]] bool elide(const fontpkg::FontPackage& font, const Shaping& shaping, std::vector<char32_t>& points,
                         std::vector<std::pair<std::size_t, std::size_t>>& lines, std::uint32_t limit, std::int32_t maxWidth,
                         std::string_view key, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics,
                         bool rightToLeftLocale) {
    const auto [begin, fitted] = lines[limit - 1];
    for (std::size_t end = fitted; end > begin; --end) {
        // A word ends where the line did, before a space, or after the hyphen the break rule allows.
        const bool wordEnd = points[end - 1] != U' '
                             && (end == fitted || points[end] == U' '
                                 || (points[end - 1] == U'-' && end - 1 > begin && points[end - 2] != U' ' && startsWord(points[end])));
        if (!wordEnd) {
            continue;
        }
        std::vector<char32_t> candidate(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(end));
        candidate.insert(candidate.end(), 3, U'.');
        if (lineWidthPx(font, shaping, candidate, begin, candidate.size(), rightToLeftLocale) <= maxWidth) {
            lines.resize(limit);
            lines.back() = {begin, candidate.size()};
            points       = std::move(candidate);
            return true;
        }
    }
    report(diagnostics, std::string{recipePath}, 0, wordTooWide,
           std::format("the value for '{}' cannot be elided to {} lines: no whole word and '...' fit {}px", key, limit, maxWidth),
           "A word is never split. Allow more lines, widen the box, or reword this locale.");
    return false;
}

/**
 * @brief Splits a string into lines no wider than `maxWidth` pixels (#402, F9).
 *
 * The rule is a deliberately small subset of UAX #14 and is the whole algorithm:
 *
 *  1. A break is allowed after a run of U+0020 spaces and after U+002D (hyphen-minus) when a
 *     letter or digit follows. Nothing else is a break opportunity: no mid-word break, no
 *     hyphenation, no no-break handling beyond U+00A0 simply not being a space.
 *  2. Lines are filled greedily: a chunk joins the current line when the line, ending at the
 *     chunk's last visible glyph, still fits. Spaces at a line's end are dropped, never drawn.
 *  3. A chunk that does not fit on a line by itself is a build error. It is never split, truncated
 *     or ellipsised: a clinical word with a hole in it is worse than a stopped build.
 *
 * It is integer arithmetic over the committed font package's advances and kerning, in code-point
 * order, so the same inputs give the same bytes on every toolchain (ADR-007). Width is the larger of the pen advance and the ink span, measured with
 * the same rounding `positionRun()` places glyphs with.
 */
[[nodiscard]] std::optional<std::vector<std::pair<std::size_t, std::size_t>>>
breakLines(const fontpkg::FontPackage& font, const Shaping& shaping, const std::vector<char32_t>& points,
           std::int32_t maxWidth, std::string_view key, std::string_view recipePath, std::vector<cli::Diagnostic>& diagnostics,
           bool rightToLeftLocale, const BreakSpec* breaks) {
    const auto widthPx = [&](std::size_t begin, std::size_t end) {
        return lineWidthPx(font, shaping, points, begin, end, rightToLeftLocale);
    };

    // The opportunities committed for this string, checked against it before any line is cut (ADR-090 decision 6).
    const std::u32string_view      text{points.data(), points.size()};
    const std::vector<std::size_t>* committed = nullptr;
    if (breaks != nullptr) {
        const auto listed = std::ranges::find(breaks->keys, key);
        if (listed != breaks->keys.end()) {
            const auto at = static_cast<std::size_t>(listed - breaks->keys.begin());
            committed     = &breaks->offsets[at];
            thaibreak::Refusal why;
            if (!thaibreak::containsThai(text)) {
                why = {thaibreak::Reason::NotThai, 0, "a list of break opportunities is for a string that holds Thai, and this one holds none"};
            } else if (thaibreak::digestOf(text) != breaks->digests[at]) {
                why = {thaibreak::Reason::Stale, 0,
                       "the list was committed for another text than this string's: its digest is not the digest of the string as it is now"};
            } else if (thaibreak::validate(text, *committed, why)) {
                why.message.clear();
            }
            if (!why.message.empty()) {
                report(diagnostics, std::string{recipePath}, 0, thaibreak::codeOf(why.reason),
                       std::format("[breaks] for '{}': {}", key, why.message), "Commit the list again for the string as it is, and have it reviewed (ADR-090).");
                return std::nullopt;
            }
        }
    }
    if (thaibreak::containsThai(text) && committed == nullptr) {
        report(diagnostics, std::string{recipePath}, 0, thaibreak::codeOf(thaibreak::Reason::Missing),
               std::format("the wrapped value for '{}' holds Thai and has no committed break opportunities", key),
               "Thai is written without spaces and the baker segments nothing: add a [breaks] entry for this key, reviewed by a native reader (ADR-090).");
        return std::nullopt;
    }
    const BreakCore core = breakCore(points, maxWidth, widthPx, committed);
    if (core.stop == BreakCore::Stop::LeadingSpace) {
        // Indentation is not something this breaker can honour: it would either be dropped, changing
        // the text, or kept on a line it did not choose. Refused so the author removes it.
        report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
               std::format("the wrapped value for '{}' begins with a space", key),
               "A wrapped string may not start with spaces; remove them, or leave the key out of [wrap].");
        return std::nullopt;
    }
    if (core.stop == BreakCore::Stop::Refused) {
        report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
               std::format("the wrapped value for '{}' holds East Asian text that UAX #14 cannot break here", key),
               "A wrapped string may not hold a hard break, a number written in full-width digits, or a mark that normalisation may "
               "reorder (ADR-089).");
        return std::nullopt;
    }
    if (core.stop == BreakCore::Stop::WordTooWide) {
        report(diagnostics, std::string{recipePath}, 0, wordTooWide,
               std::format("in the value for '{}', the word at code point {} needs {}px and the line is {}px",
                           key, core.at, widthPx(core.at, core.atEnd), maxWidth),
               "A word is never split or truncated. Widen the box, or use a shorter word in this locale.");
        return std::nullopt;
    }
    return core.lines;
}

/// Hebrew or Arabic in a left-to-right locale would be drawn in the order it is stored, which is backwards.
[[nodiscard]] bool refuseHebrew(const std::vector<char32_t>& points, std::string_view key, std::string_view recipePath,
                                std::vector<cli::Diagnostic>& diagnostics) {
    const auto found = std::ranges::find_if(points, inRightToLeftRepertoire);
    if (found == points.end()) {
        return true;
    }
    report(diagnostics, std::string{recipePath}, 0, unsupportedRepertoire,
           std::format("the value for '{}' contains U+{:04X} in a left-to-right locale", key, static_cast<std::uint32_t>(*found)),
           "Hebrew and Arabic are baked only for a locale written right to left (ADR-052, ADR-088).");
    return false;
}

/**
 * @brief Lays a string of a right-to-left locale out for reordering, or says why it cannot be drawn (#498, ADR-052).
 *
 * Every character is checked before the algorithm runs: it removes formatting characters from what it returns, and a
 * string must never lose one silently.
 */
[[nodiscard]] std::optional<bidi::RightToLeft> rightToLeft(const std::vector<char32_t>& points, std::span<const std::size_t> opaque,
                                                           std::string_view key, std::string_view recipePath,
                                                           std::vector<cli::Diagnostic>& diagnostics) {
    for (std::size_t i = 0; i < points.size(); ++i) {
        const char32_t point = points[i];
        if (std::ranges::find(opaque, i) == opaque.end() && !inV1Repertoire(point) && !inRightToLeftRepertoire(point) && !isPositionableMark(point)) {
            report(diagnostics, std::string{recipePath}, 0, unsupportedRepertoire,
                   std::format("the value for '{}' contains U+{:04X}, which this baker's shaping model does not cover", key,
                               static_cast<std::uint32_t>(point)),
                   "Directional formatting characters are not written in a string: the locale gives the direction and the baker isolates values.");
            return std::nullopt;
        }
    }
    auto text = bidi::RightToLeft::of({points.data(), points.size()}, opaque);
    if (!text.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, directionUnbakeable,
               std::format("the value for '{}' has a bracket pair with one half inside a left-to-right value and one outside", key),
               "Put the whole bracketed part on one side.");
        return std::nullopt;
    }
    for (std::size_t i = 0; i < points.size(); ++i) {
        // A mark of the generic block outside a left-to-right value would be reordered in front of its letter. A Hebrew point
        // or an Arabic vowel sign is not: it travels with the letter before it (ADR-088).
        if (isGenericMark(points[i]) && std::ranges::none_of(text->islands(), [i](const bidi::Island& island) {
                return i >= island.begin && i < island.end;
            })) {
            report(diagnostics, std::string{recipePath}, 0, directionUnbakeable,
                   std::format("the value for '{}' puts a combining mark in right-to-left text", key),
                   "This baker places marks only inside left-to-right words.");
            return std::nullopt;
        }
    }
    return text;
}

/// The characters of `[begin, end)` in the order they are drawn, mirrored where the direction asks for it. Used for a
/// message's words, which are shaped one at a time and hold no Arabic (ADR-088).
[[nodiscard]] std::optional<std::vector<char32_t>> visualPoints(const bidi::RightToLeft& text, std::size_t begin, std::size_t end,
                                                                std::string_view key, std::string_view recipePath,
                                                                std::vector<cli::Diagnostic>& diagnostics) {
    std::vector<char32_t> out;
    for (const bidi::Visual& glyph : text.line(begin, end)) {
        if (glyph.mirrorless) {
            report(diagnostics, std::string{recipePath}, 0, directionUnbakeable,
                   std::format("the value for '{}' holds U+{:04X}, which must be mirrored and no character depicts mirrored", key,
                               static_cast<std::uint32_t>(glyph.point)),
                   "Drawing it needs the font's 'rtlm' feature, which this baker does not apply (ADR-088 decision 6).");
            return std::nullopt;
        }
        out.push_back(glyph.point);
    }
    return out;
}

[[nodiscard]] std::optional<std::vector<std::byte>> positionRun(const fontpkg::FontPackage& font, const Shaping& shaping,
                                                                 const TextString& entry, std::vector<char32_t>& points,
                                                                 std::uint32_t elideAtLines, bool& elided,
                                                                 const std::optional<std::int32_t>& wrapWidth,
                                                                 std::int32_t lineAdvance,
                                                                 bool rightToLeftLocale,
                                                                 std::string_view recipePath,
                                                                 std::vector<cli::Diagnostic>& diagnostics,
                                                                 const BreakSpec* breaks) {
    std::vector<std::byte> records;
    records.reserve(points.size() * text::recordSize);

    if (!rightToLeftLocale && !refuseHebrew(points, entry.key, recipePath, diagnostics)) {
        return std::nullopt;
    }
    // The values of the string as it was written, to see that a truncation cuts none of them.
    std::vector<bidi::Island> written;
    if (rightToLeftLocale) {
        written = bidi::islandsOf({points.data(), points.size()}).value_or(std::vector<bidi::Island>{});
    }

    // One half-open range of code points per line. Without a wrap width this is the whole string.
    std::vector<std::pair<std::size_t, std::size_t>> lines;
    if (wrapWidth.has_value()) {
        auto broken = breakLines(font, shaping, points, *wrapWidth, entry.key, recipePath, diagnostics, rightToLeftLocale, breaks);
        if (!broken.has_value()) {
            return std::nullopt;
        }
        lines = std::move(*broken);
        if (elideAtLines != 0 && lines.size() > elideAtLines) {
            if (breaksByUnicodeRules({points.data(), points.size()}) || thaibreak::containsThai({points.data(), points.size()})) {
                report(diagnostics, std::string{recipePath}, 0, recipeWrapMalformed,
                       std::format("the value for '{}' holds East Asian or Thai text and needs more than {} lines, and its truncation is not designed", entry.key,
                                   elideAtLines),
                       "Truncating East Asian text at a break opportunity is a decision no reader has made: allow the lines it needs (ADR-089).");
                return std::nullopt;
            }
            if (!elide(font, shaping, points, lines, elideAtLines, *wrapWidth, entry.key, recipePath, diagnostics, rightToLeftLocale)) {
                return std::nullopt;
            }
            elided = true;
        }
    } else {
        lines.emplace_back(std::size_t{0}, points.size());
    }

    // What each line draws, left to right: the stored order, or for a right-to-left locale the reordered one.
    std::vector<ShapedLine> shapedLines;
    if (rightToLeftLocale) {
        const auto text = rightToLeft(points, {}, entry.key, recipePath, diagnostics);
        if (!text.has_value()) {
            return std::nullopt;
        }
        const std::size_t cut       = elided ? points.size() - 3 : points.size();
        const auto        splitting = [&](const bidi::Island& island) {
            if (elided && island.begin < cut && cut < island.end) {
                return true;
            }
            for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
                if (island.begin < lines[i].second && island.end > lines[i + 1].first) {
                    return true;
                }
            }
            return false;
        };
        if (std::ranges::any_of(written, splitting)) {
            report(diagnostics, std::string{recipePath}, 0, valueSplit,
                   std::format("the value for '{}' is broken or truncated inside a left-to-right value", entry.key),
                   "A value and its unit stay on one line. Widen the box, allow more lines, or reword this locale.");
            return std::nullopt;
        }
        for (const auto& [begin, end] : lines) {
            shapedLines.push_back(shapeLineRtl(font, shaping, *text, begin, end));
        }
        // Lines of one run share their right edge, which is where a right-to-left line starts.
        std::int64_t widest = 0;
        for (const ShapedLine& line : shapedLines) {
            widest = std::max(widest, toPixels(std::max<std::int64_t>(line.pen, 0), font.pixelSize, font.unitsPerEm));
        }
        for (ShapedLine& line : shapedLines) {
            const std::int64_t offset = widest - toPixels(std::max<std::int64_t>(line.pen, 0), font.pixelSize, font.unitsPerEm);
            for (PlacedGlyph& placed : line.glyphs) {
                placed.x += offset;
            }
        }
    } else {
        for (const auto& [begin, end] : lines) {
            shapedLines.push_back(shapeLine(font, shaping, points, begin, end));
        }
    }

    // The ink of the lines already placed. A recipe chooses its line advance independently of the faces that draw its
    // lines (#454), so the positioned rectangles are what shows whether two lines run into each other.
    struct Ink {
        std::int64_t left;
        std::int64_t top;
        std::int64_t right;
        std::int64_t bottom;
    };
    std::vector<Ink> earlier;

    for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const std::size_t  previous = earlier.size();
        const std::int64_t lineY    = static_cast<std::int64_t>(lineIndex) * lineAdvance;
        if (lineY > std::numeric_limits<std::int16_t>::max()) {
            report(diagnostics, std::string{recipePath}, 0, runTooWide,
                   std::format("the value for '{}' reaches y={}px, past the {}px a v1 record can hold", entry.key, lineY,
                               std::numeric_limits<std::int16_t>::max()),
                   "Shorten the string or the line advance.");
            return std::nullopt;
        }
        const ShapedLine& line = shapedLines[lineIndex];
        if (line.failure.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, line.failure->code,
                   std::format("the value for '{}' {}", entry.key, line.failure->what), line.failure->help);
            return std::nullopt;
        }
        for (const PlacedGlyph& placed : line.glyphs) {
            const std::int64_t x = placed.x;
            const std::int64_t y = lineY + placed.y;
            if (x > std::numeric_limits<std::int16_t>::max() || x < std::numeric_limits<std::int16_t>::min()
                || y > std::numeric_limits<std::int16_t>::max() || y < std::numeric_limits<std::int16_t>::min()) {
                report(diagnostics, std::string{recipePath}, 0, runTooWide,
                       std::format("the value for '{}' reaches ({}, {})px, past what a v1 record can hold", entry.key, x, y),
                       "Split the string, or shorten it.");
                return std::nullopt;
            }
            // The record's index is into the *package's* glyph list, not the font's own glyph id -
            // `mdux::text::draw::GlyphPlacement` documents the distinction. `y` is zero for a base on the first line:
            // a run's origin is its baseline, and where it sits on a screen is decided at draw time.
            appendRecord(records, static_cast<std::uint16_t>(placed.glyph - font.glyphs.data()), static_cast<std::int16_t>(x),
                         static_cast<std::int16_t>(y));
            if (placed.glyph->isBlank()) {
                continue;
            }
            const Ink ink{x + placed.glyph->bitmapOriginX,
                          y - placed.glyph->bitmapOriginY,
                          x + placed.glyph->bitmapOriginX + placed.glyph->width,
                          y - placed.glyph->bitmapOriginY + placed.glyph->height};
            const auto hits = [&ink](const Ink& other) {
                return ink.left < other.right && other.left < ink.right && ink.top < other.bottom && other.top < ink.bottom;
            };
            if (std::ranges::any_of(std::span{earlier}.first(previous), hits)) {
                report(diagnostics, std::string{recipePath}, 0, linesCollide,
                       std::format("the value for '{}' puts U+{:04X} on the line above it at a line advance of {}px", entry.key,
                                   static_cast<std::uint32_t>(placed.glyph->codePoint), lineAdvance),
                       "Raise [wrap] lineAdvance.");
                return std::nullopt;
            }
            earlier.push_back(ink);
        }
    }
    return records;
}

/// The plural category of a count in a locale, by the language's cardinal rule over whole numbers. Evaluated
/// here, never on a device. Empty for a language this baker has no rule for.
[[nodiscard]] std::string_view pluralCategory(std::string_view locale, std::uint32_t count) noexcept {
    const std::string_view language = locale.substr(0, locale.find('-'));
    const std::uint32_t    tens     = count % 10;
    const std::uint32_t    hundreds = count % 100;
    if (language == "en") {
        return count == 1 ? "one" : "other";
    }
    if (language == "fr") {
        return count <= 1 ? "one" : "other";
    }
    if (language == "ru") {
        if (tens == 1 && hundreds != 11) {
            return "one";
        }
        return tens >= 2 && tens <= 4 && (hundreds < 12 || hundreds > 14) ? "few" : "many";
    }
    if (language == "vi") {
        return "other";
    }
    return {};
}

[[nodiscard]] text::NumberFormat numberFormatOf(const Recipe& recipe) {
    if (recipe.numberFormat.size() != 4) {
        return {};
    }
    return {.decimal = recipe.numberFormat[0], .group = recipe.numberFormat[1], .minus = recipe.numberFormat[2], .zeroDigit = recipe.numberFormat[3]};
}

/// The ink and pen of every line a message can produce, relative to the line's origin and baseline.
struct Envelope {
    std::int64_t left{0};
    std::int64_t top{0};
    std::int64_t right{0};
    std::int64_t bottom{0};

    void cover(std::int64_t x0, std::int64_t y0, std::int64_t x1, std::int64_t y1) noexcept {
        left   = std::min(left, x0);
        top    = std::min(top, y0);
        right  = std::max(right, x1);
        bottom = std::max(bottom, y1);
    }
};

/// A run not yet placed: its glyphs relative to the line origin, and where its records go.
struct PendingRun {
    std::string              id;
    std::vector<PlacedGlyph> glyphs;
};

/**
 * @brief Lays every message of a recipe out as runs and fixed slot positions (#496, ADR-051).
 *
 * A slot's box is as wide as the widest thing it can show, so what follows it never moves. Static pieces and
 * words become ordinary runs of v1 records; numbers stay patterns the device fills.
 */
[[nodiscard]] bool layMessages(const Recipe&                        recipe,
                               const fontpkg::FontPackage&          font,
                               text::TextPackage&                   package,
                               std::vector<std::byte>&              sidecar,
                               std::optional<evidence::FileRecord>& unitRecord,
                               const Shaping&                       messageShaping,
                               std::string_view                     recipePath,
                               const std::filesystem::path&         root,
                               std::vector<cli::Diagnostic>&        diagnostics) {
    const auto refuse = [&](std::string_view code, std::string message) {
        report(diagnostics, std::string{recipePath}, 0, code, std::move(message));
        return false;
    };
    std::optional<mdux::tools::unitbake::Table> units;
    if (!recipe.unitTable.empty()) {
        const auto path  = confine(root, recipe.unitTable);
        const auto bytes = path.has_value() ? readFile(*path) : std::nullopt;
        if (bytes.has_value()) {
            units      = mdux::tools::unitbake::readTable({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
            unitRecord = fileRecord(recipe.unitTable, *bytes);
        }
        if (!units.has_value()) {
            return refuse(recipeMessageMalformed, std::format("'{}' is not a readable unit table", recipe.unitTable));
        }
    }
    const text::NumberFormat format = numberFormatOf(recipe);

    for (const MessageSpec& spec : recipe.messages) {
        text::TextMessage message;
        message.id             = spec.key;
        std::uint32_t maxCount = 0;
        std::size_t   counts   = 0;
        for (const MessageSlotSpec& slot : spec.slots) {
            text::MessageSlot declared{.name = slot.name, .pattern = slot.pattern};
            if (slot.kind == "variant") {
                declared.kind     = text::SlotKind::Variant;
                declared.variants = static_cast<std::uint32_t>(slot.words.size());
            } else {
                declared.kind = slot.kind == "count" ? text::SlotKind::Count : text::SlotKind::Number;
                if (!!recipe.numberFormat.empty()) {
                    return refuse(recipeFormatMalformed, std::format("'{}' writes a number and the recipe has no [numberFormat]", spec.key));
                }
                if (!slot.unit.empty()) {
                    const mdux::tools::unitbake::Unit* unit = units.has_value() ? units->find(slot.unit) : nullptr;
                    if (unit == nullptr) {
                        return refuse(recipeMessageMalformed, std::format("slot '{}' of '{}' names the unit '{}', which the unit table does not hold",
                                                                          slot.name, spec.key, slot.unit));
                    }
                    declared.pattern += ' ' + unit->symbol;
                }
            }
            if (slot.kind == "count") {
                ++counts;
                if (slot.pattern.size() > 3) {
                    return refuse(recipeMessageMalformed, std::format("the count of '{}' has more than three digits", spec.key));
                }
                maxCount = slot.pattern.size() == 1 ? 9U : slot.pattern.size() == 2 ? 99U : text::maxPluralCount;
            }
            message.slots.push_back(std::move(declared));
        }
        if (counts > 1) {
            return refuse(recipeMessageMalformed, std::format("'{}' has more than one count slot", spec.key));
        }

        // The forms the locale needs: exactly the categories its rule gives over the counts the slot can hold.
        std::vector<std::string_view> categories;
        if (counts == 0) {
            categories = {"other"};
        } else {
            for (std::uint32_t count = 0; count <= maxCount; ++count) {
                const std::string_view category = pluralCategory(recipe.locale, count);
                if (category.empty()) {
                    return refuse(pluralFormsMismatch, std::format("this baker has no plural rule for the locale '{}'", recipe.locale));
                }
                auto found = std::ranges::find(categories, category);
                if (found == categories.end()) {
                    found = categories.insert(categories.end(), category);
                }
                const auto form = static_cast<std::uint32_t>(found - categories.begin());
                if (message.selection.empty() || message.selection.back().form != form) {
                    message.selection.push_back({.first = count, .form = form});
                }
            }
        }
        for (const MessageForm& form : spec.forms) {
            if (std::ranges::find(categories, std::string_view{form.category}) == categories.end()) {
                return refuse(pluralFormsMismatch, std::format("'{}' gives a form '{}' that '{}' never selects", spec.key, form.category, recipe.locale));
            }
        }

        Envelope                envelope;
        std::vector<PendingRun> runs;
        const bool rtl      = text::isRightToLeftLocale(recipe.locale);
        const auto composed = [&](const std::string& piece) -> std::optional<std::vector<char32_t>> {
            const auto decoded = decodeUtf8(piece);
            if (!decoded.has_value()) {
                return std::nullopt;
            }
            const std::u32string form = normalize::nfc(std::u32string{decoded->begin(), decoded->end()});
            return std::vector<char32_t>{form.begin(), form.end()};
        };
        // Shapes characters already in the order they are drawn, and appends their glyphs to `glyphs`.
        const auto shape = [&](const std::vector<char32_t>& points, std::int64_t pen, std::vector<PlacedGlyph>& glyphs, std::int64_t& advance) {
            if (!rtl && !refuseHebrew(points, spec.key, recipePath, diagnostics)) {
                return false;
            }
            ShapedLine line = shapeLine(font, messageShaping, points, 0, points.size());
            if (line.failure.has_value()) {
                return refuse(line.failure->code, std::format("the message '{}' {}", spec.key, line.failure->what));
            }
            for (PlacedGlyph& placed : line.glyphs) {
                placed.x += pen;
                if (!placed.glyph->isBlank()) {
                    envelope.cover(placed.x + placed.glyph->bitmapOriginX,
                                   placed.y - placed.glyph->bitmapOriginY,
                                   placed.x + placed.glyph->bitmapOriginX + placed.glyph->width,
                                   placed.y - placed.glyph->bitmapOriginY + placed.glyph->height);
                }
            }
            advance = toPixels(line.pen, font.pixelSize, font.unitsPerEm);
            glyphs.insert(glyphs.end(), line.glyphs.begin(), line.glyphs.end());
            return true;
        };

        for (std::size_t formIndex = 0; formIndex < categories.size(); ++formIndex) {
            const auto written = std::ranges::find(spec.forms, categories[formIndex], &MessageForm::category);
            if (written == spec.forms.end()) {
                return refuse(pluralFormsMismatch, std::format("'{}' has no '{}' form, which '{}' needs", spec.key, categories[formIndex], recipe.locale));
            }
            // The form as written: literal pieces and placeholders, in reading order. `line` is the same with each
            // placeholder as one character - a digit for a number, which is isolated with what is written against
            // it, an opaque character for a word.
            struct Item {
                std::size_t           begin{0};  ///< into `line`
                std::vector<char32_t> literal{};
                std::int32_t          slot{-1};
            };
            std::vector<Item>        items;
            std::vector<char32_t>    line;
            std::vector<std::size_t> words;
            std::vector<bool>        used(spec.slots.size(), false);
            const std::string&       value = written->value;
            for (std::size_t at = 0; at < value.size();) {
                if (value[at] != '{') {
                    const std::size_t next   = value.find('{', at);
                    const std::string piece  = value.substr(at, next == std::string::npos ? std::string::npos : next - at);
                    const auto        points = composed(piece);
                    if (piece.find('}') != std::string::npos || !points.has_value()) {
                        return refuse(messageUnbakeable, std::format("'{}' has a '}}' with no placeholder, or text that cannot be drawn", spec.key));
                    }
                    items.push_back({.begin = line.size(), .literal = *points});
                    line.insert(line.end(), points->begin(), points->end());
                    at = next == std::string::npos ? value.size() : next;
                    continue;
                }
                const std::size_t close = value.find('}', at);
                const std::string name  = close == std::string::npos ? std::string{} : value.substr(at + 1, close - at - 1);
                const auto        slot  = std::ranges::find(spec.slots, name, &MessageSlotSpec::name);
                if (slot == spec.slots.end() || used[static_cast<std::size_t>(slot - spec.slots.begin())]) {
                    return refuse(messageUnbakeable, std::format("'{}' holds a placeholder '{{{}}}' that is no slot, or twice the same", spec.key, name));
                }
                const auto index = static_cast<std::size_t>(slot - spec.slots.begin());
                used[index]      = true;
                at               = close + 1;
                items.push_back({.begin = line.size(), .slot = static_cast<std::int32_t>(index)});
                if (slot->kind == "variant") {
                    words.push_back(line.size());
                    line.push_back(U'\uFFFC');
                } else {
                    line.push_back(U'0');
                }
            }

            // What is drawn from left to right: whole items, or for a right-to-left locale the pieces reordering makes.
            struct Piece {
                std::size_t           item;
                std::vector<char32_t> points;
            };
            std::vector<Piece> pieces;
            if (rtl) {
                const auto text = rightToLeft(line, words, spec.key, recipePath, diagnostics);
                if (!text.has_value()) {
                    return false;
                }
                for (const bidi::Visual& glyph : text->line(0, line.size())) {
                    const auto owner = std::prev(std::ranges::upper_bound(items, glyph.index, {}, &Item::begin));
                    const auto item  = static_cast<std::size_t>(owner - items.begin());
                    if (glyph.mirrorless) {
                        return refuse(directionUnbakeable, std::format("'{}' holds a character that must be mirrored and no character depicts mirrored",
                                                                       spec.key));
                    }
                    if (pieces.empty() || pieces.back().item != item) {
                        pieces.push_back({.item = item, .points = {}});
                    }
                    pieces.back().points.push_back(glyph.point);
                }
            } else {
                for (std::size_t item = 0; item < items.size(); ++item) {
                    pieces.push_back({.item = item, .points = items[item].literal});
                }
            }

            std::vector<text::MessageSegment>     segments(items.size());
            std::vector<std::vector<PendingRun>>  drawn(items.size());
            std::int64_t                          pen = 0;
            for (const Piece& piece : pieces) {
                const Item&       item    = items[piece.item];
                const std::string prefix  = std::format("{}.{}.{}", spec.key, formIndex, piece.item);
                std::int64_t      advance = 0;
                if (item.slot < 0) {
                    if (drawn[piece.item].empty()) {
                        drawn[piece.item].push_back({.id = prefix, .glyphs = {}});
                    }
                    if (!shape(piece.points, pen, drawn[piece.item].front().glyphs, advance)) {
                        return false;
                    }
                    segments[piece.item] = {.run = prefix};
                    pen += advance;
                    continue;
                }
                const auto           index = static_cast<std::size_t>(item.slot);
                const auto*          slot  = &spec.slots[index];
                text::MessageSegment segment{.slot = item.slot};
                std::int64_t         widest = 0;
                if (slot->kind == "variant") {
                    std::vector<std::vector<char32_t>> shown;
                    std::vector<std::int64_t>          advances;
                    for (const std::string& word : slot->words) {
                        auto points = composed(word);
                        if (!points.has_value()) {
                            return refuse(messageUnbakeable, std::format("'{}' is not valid UTF-8", spec.key));
                        }
                        if (rtl) {
                            const auto text = rightToLeft(*points, {}, spec.key, recipePath, diagnostics);
                            if (!text.has_value()) {
                                return false;
                            }
                            points = visualPoints(*text, 0, points->size(), spec.key, recipePath, diagnostics);
                            if (!points.has_value()) {
                                return false;
                            }
                        }
                        std::vector<PlacedGlyph> measured;
                        std::int64_t             width = 0;
                        if (!shape(*points, 0, measured, width)) {
                            return false;
                        }
                        widest = std::max(widest, width);
                        advances.push_back(width);
                        shown.push_back(std::move(*points));
                    }
                    for (std::size_t word = 0; word < shown.size(); ++word) {
                        const std::string id = std::format("{}.{}", prefix, word);
                        PendingRun        run{.id = id, .glyphs = {}};
                        // A word shorter than the box keeps to the side it is read from.
                        if (!shape(shown[word], pen + (rtl ? widest - advances[word] : 0), run.glyphs, advance)) {
                            return false;
                        }
                        drawn[piece.item].push_back(std::move(run));
                        segment.variantRuns.push_back(id);
                    }
                } else {
                    const std::string& pattern = message.slots[index].pattern;
                    const auto         width   = mdux::medui::slotAdvance(font, pattern, format);
                    if (!width.has_value()) {
                        return refuse(messageUnbakeable,
                                      std::format("'{}': slot '{}': {}", spec.key, slot->name, mdux::medui::describe(width.error())));
                    }
                    widest    = *width;
                    segment.x = static_cast<std::uint32_t>(pen);
                    // The ink of every value the slot can hold, including a glyph that reaches past its advance.
                    const auto ink = mdux::medui::measurePattern(font, pattern, mdux::medui::PatternKind::Numeric, format);
                    if (!ink.has_value()) {
                        return refuse(messageUnbakeable,
                                      std::format("'{}': slot '{}': {}", spec.key, slot->name, mdux::medui::describe(ink.error())));
                    }
                    if (ink->inked) {
                        envelope.cover(pen + ink->left, ink->top, pen + ink->left + ink->width, ink->top + ink->height);
                    }
                }
                envelope.cover(pen, 0, pen + widest, 0);
                segments[piece.item] = std::move(segment);
                pen += widest;
            }
            // Runs are recorded in reading order, whatever order the pen met them in.
            for (std::vector<PendingRun>& made : drawn) {
                std::ranges::move(made, std::back_inserter(runs));
            }
            // Every slot in every form: a translation that dropped one would state less than the message means.
            if (std::ranges::find(used, false) != used.end()) {
                return refuse(messageUnbakeable, std::format("the '{}' form of '{}' does not place every slot", categories[formIndex], spec.key));
            }
            message.forms.push_back(std::move(segments));
        }

        // Shifted so that nothing of any line lies left of the origin or above the top.
        const std::int64_t shift = -envelope.left;
        if (envelope.right + shift > std::numeric_limits<std::int16_t>::max() || envelope.bottom - envelope.top > std::numeric_limits<std::int16_t>::max()) {
            return refuse(messageUnbakeable, std::format("'{}' is wider or taller than a v1 record can address", spec.key));
        }
        message.width    = static_cast<std::uint32_t>(envelope.right + shift);
        message.height   = static_cast<std::uint32_t>(envelope.bottom - envelope.top);
        message.baseline = static_cast<std::uint32_t>(-envelope.top);
        for (std::vector<text::MessageSegment>& form : message.forms) {
            for (text::MessageSegment& segment : form) {
                if (segment.slot >= 0 && segment.variantRuns.empty()) {
                    segment.x += static_cast<std::uint32_t>(shift);
                }
            }
        }
        for (const PendingRun& pending : runs) {
            std::vector<std::byte> records;
            for (const PlacedGlyph& placed : pending.glyphs) {
                appendRecord(records, static_cast<std::uint16_t>(placed.glyph - font.glyphs.data()), static_cast<std::int16_t>(placed.x + shift),
                             static_cast<std::int16_t>(placed.y));
            }
            text::TextRun run;
            run.id         = pending.id;
            run.byteOffset = sidecar.size();
            run.byteLength = records.size();
            run.sha256     = evidence::sha256(records);
            sidecar.insert(sidecar.end(), records.begin(), records.end());
            package.runs.push_back(std::move(run));
        }
        package.messages.push_back(std::move(message));
    }
    return true;
}

}  // namespace

BrokenText breakByAdvance(std::u32string_view text, std::span<const std::int32_t> advances, std::int32_t maxWidth,
                          std::int32_t lineAdvance, const std::vector<std::size_t>* committed) {
    BrokenText                result;
    // Thai text breaks at the committed opportunities, which must be safe for it, and a list is for Thai text only (ADR-090).
    const bool thai = thaibreak::containsThai(text);
    if (thai && committed == nullptr) {
        result.stop = BreakStop::NoCommittedBreaks;
        return result;
    }
    if (committed != nullptr) {
        thaibreak::Refusal why;
        if (!thaibreak::validate(text, *committed, why)) {
            result.stop = BreakStop::CommittedBreaksRefused;
            return result;
        }
    }
    const std::vector<char32_t> points{text.begin(), text.end()};
    std::vector<std::int64_t> prefix(points.size() + 1, 0);
    for (std::size_t i = 0; i < points.size(); ++i) {
        prefix[i + 1] = prefix[i] + (i < advances.size() ? advances[i] : 0);
    }
    const auto width = [&prefix](std::size_t begin, std::size_t end) { return prefix[end] - prefix[begin]; };

    const BreakCore core = breakCore(points, maxWidth, width, committed);
    if (core.stop == BreakCore::Stop::LeadingSpace) {
        result.stop = BreakStop::LeadingSpace;
        return result;
    }
    if (core.stop == BreakCore::Stop::Refused) {
        result.stop = BreakStop::Refused;
        return result;
    }
    if (core.stop == BreakCore::Stop::WordTooWide) {
        result.stop      = BreakStop::WordTooWide;
        result.wordStart = core.at;
        return result;
    }
    std::int64_t y = 0;
    for (const auto& [begin, end] : core.lines) {
        result.lines.push_back(BrokenLine{.start = begin, .end = end, .width = width(begin, end), .y = y});
        y += lineAdvance;
    }
    return result;
}

std::optional<BakeOutputs> run(const Recipe& recipe, std::string_view recipePath,
                                std::span<const std::byte> recipeBytes,
                                const std::filesystem::path& root,
                                std::vector<cli::Diagnostic>& diagnostics) {
    if (recipe.font.has_value()) {
        return runFontBake(recipe, recipePath, recipeBytes, root, diagnostics);
    }

    BakeOutputs outputs;
    outputs.sidecarName = recipe.sidecar;

    // The font package, read once and shared by every run. Absent when the recipe carries no
    // strings, which is the pre-#235 shape and still valid: a package with no runs reads nothing.
    std::optional<LoadedFont> font;
    if (!recipe.strings.empty()) {
        font = loadFontPackage(recipe, recipe.fontPackage, recipe.atlas, recipePath, root, diagnostics);
        if (!font.has_value()) {
            return std::nullopt;
        }
    }
    // The other fonts `[fonts]` names, each read once, in the order the recipe first names them (#452).
    std::map<std::string, LoadedFont> otherFonts;
    std::vector<std::string>          otherPaths;
    for (const FontOverride& entry : recipe.fontOverrides) {
        if (otherFonts.contains(entry.fontPackage)) {
            continue;
        }
        auto loaded = loadFontPackage(recipe, entry.fontPackage, {}, recipePath, root, diagnostics);
        if (!loaded.has_value()) {
            return std::nullopt;
        }
        if (loaded->package.id == recipe.atlas) {
            report(diagnostics,
                   std::string{recipePath},
                   0,
                   recipeFontsMalformed,
                   std::format("'{}' holds the recipe's own font package '{}'", entry.fontPackage, recipe.atlas));
            return std::nullopt;
        }
        otherPaths.push_back(entry.fontPackage);
        otherFonts.emplace(entry.fontPackage, std::move(*loaded));
    }

    text::TextPackage package;
    package.header.id = recipe.id;
    package.header.kind = std::string{text::packageKind};
    package.atlasId = recipe.atlas;
    package.locale = recipe.locale;
    package.sidecarPath = recipe.sidecar;
    if (text::isRightToLeftLocale(recipe.locale)) {
        package.direction = "rtl";
        // Which digits a right-to-left locale shows is decided and written down, never assumed (ADR-052).
        if (recipe.numberFormat.empty()) {
            report(diagnostics, std::string{recipePath}, 0, digitsUndecided,
                   std::format("the right-to-left locale '{}' declares no [numberFormat]", recipe.locale),
                   "State the digit set with zeroDigit, '0' for the European digits, with the decimal, group and minus signs.");
            return std::nullopt;
        }
    }

    // Every string is composed to one form before anything is measured, so a precomposed and a decomposed spelling
    // bake the same bytes (#451). The package records the form.
    std::vector<std::vector<char32_t>> normalised;
    // The font package path each string is positioned against: the recipe's own, or the `[fonts]` one.
    std::vector<std::string> fontOf;
    std::set<std::string>    needsAnchors;
    std::set<std::string>    needsJoining;  // font packages of a string holding Hebrew or Arabic (ADR-088)
    std::set<std::string>    needsArabic;   // ... and of one holding Arabic, which cannot be drawn without its font file
    for (const TextString& entry : recipe.strings) {
        const auto decoded = decodeUtf8(entry.text);
        if (!decoded.has_value()) {
            report(diagnostics, std::string{recipePath}, 0, recipeStringsMalformed,
                   std::format("the value for '{}' is not valid UTF-8", entry.key));
            return std::nullopt;
        }
        const std::u32string composed = normalize::nfc(std::u32string{decoded->begin(), decoded->end()});
        const auto           other    = std::ranges::find(recipe.fontOverrides, entry.key, &FontOverride::key);
        fontOf.push_back(other == recipe.fontOverrides.end() ? recipe.fontPackage : other->fontPackage);
        if (std::ranges::any_of(composed, isPositionableMark)) {
            needsAnchors.insert(fontOf.back());
        }
        if (std::ranges::any_of(composed, inRightToLeftRepertoire)) {
            needsJoining.insert(fontOf.back());
        }
        if (std::ranges::any_of(composed, inArabicRepertoire)) {
            needsArabic.insert(fontOf.back());
        }
        normalised.emplace_back(composed.begin(), composed.end());
    }

    // The font file is the very one the font package was baked from, proven by the digests that package's report
    // records. It is read for `ccmp` and `locl` (ADR-065), and for the anchors of a string that still holds a mark. A
    // string holding a mark, and a language with forms of its own, need it; otherwise a package with no report beside
    // it is shaped by `cmap` alone.
    const bool             rtlLocale = text::isRightToLeftLocale(recipe.locale);
    const std::string_view language  = rtlLocale ? std::string_view{} : languageSystemOf(recipe.locale);
    std::set<std::string>  used;
    if (!recipe.strings.empty()) {
        used.insert(recipe.fontPackage);
        used.insert(fontOf.begin(), fontOf.end());
    }
    std::map<std::string, ShapingSource> shaping;
    for (const std::string& path : used) {
        const bool anchored = needsAnchors.contains(path);
        const bool rightToLeftText = rtlLocale && needsJoining.contains(path);
        if (!anchored && language.empty()) {
            const auto beside = confine(root, (std::filesystem::path{path}.parent_path() / "report.json").generic_string());
            std::error_code ignored;
            // Arabic is read from the font file the package was baked from, or the string is refused: it is joined
            // there. Hebrew, like Latin, is drawn from the package alone when no report names the file.
            if (!(rtlLocale && needsArabic.contains(path))
                && ((rtlLocale && !rightToLeftText) || !beside.has_value() || !std::filesystem::exists(*beside, ignored))) {
                continue;
            }
        }
        auto source = loadShapingSource(path, path == recipe.fontPackage ? *font : otherFonts.at(path), recipePath, root, anchored, diagnostics,
                                        rightToLeftText);
        if (!source.has_value()) {
            return std::nullopt;
        }
        shaping.emplace(path, std::move(*source));
    }
    std::set<std::string> substitutedIn;

    for (std::size_t index = 0; index < recipe.strings.size(); ++index) {
        const TextString&           entry = recipe.strings[index];
        std::optional<std::int32_t> wrapWidth;
        std::uint32_t               elideAtLines = 0;
        if (recipe.wrap.has_value()) {
            const auto found = std::ranges::find(recipe.wrap->keys, entry.key);
            if (found != recipe.wrap->keys.end()) {
                const auto at = static_cast<std::size_t>(found - recipe.wrap->keys.begin());
                wrapWidth     = recipe.wrap->maxWidths[at];
                elideAtLines  = at < recipe.wrap->elideAtLines.size() ? recipe.wrap->elideAtLines[at] : 0;
            }
        }
        bool              elided  = false;
        const LoadedFont& drawn   = fontOf[index] == recipe.fontPackage ? *font : otherFonts.at(fontOf[index]);
        const auto        found   = shaping.find(fontOf[index]);
        bool              replaced = false;
        const Shaping     view{.source      = found == shaping.end() ? nullptr : &found->second,
                               .language    = language,
                               .substitute  = !rtlLocale,
                               .substituted = &replaced,
                               .rightToLeft = rtlLocale};
        auto              records = positionRun(drawn.package,
                                   view,
                                   entry,
                                   normalised[index],
                                   elideAtLines,
                                   elided,
                                   wrapWidth,
                                   recipe.wrap.has_value() ? recipe.wrap->lineAdvance : 0,
                                   text::isRightToLeftLocale(recipe.locale),
                                   recipePath,
                                   diagnostics,
                                   recipe.breaks.has_value() ? &*recipe.breaks : nullptr);
        if (!records.has_value()) {
            return std::nullopt;
        }
        if (replaced) {
            substitutedIn.insert(fontOf[index]);
        }
        // Appended in recipe order, each run starting where the last one ended. Contiguous rather
        // than padded: the schema's overlap and bounds rules are about ranges, not alignment, and
        // a gap would be bytes no run accounts for in an artifact whose whole point is that every
        // byte is accounted for.
        text::TextRun positioned;
        positioned.id         = entry.key;
        positioned.byteOffset = outputs.sidecar.size();
        positioned.byteLength = records->size();
        positioned.sha256     = evidence::sha256(*records);
        positioned.elidedAtLines = elided ? elideAtLines : 0;
        positioned.atlas         = fontOf[index] == recipe.fontPackage ? std::string{} : drawn.package.id;
        if (!positioned.atlas.empty()) {
            positioned.atlasLayoutSha256 = fontpkg::layoutDigest(drawn.package);
        }
        outputs.sidecar.insert(outputs.sidecar.end(), records->begin(), records->end());
        package.runs.push_back(std::move(positioned));
    }

    if (!recipe.numberFormat.empty()) {
        package.numberFormat = numberFormatOf(recipe);
    }
    package.firstWeekday = recipe.firstWeekday;
    std::optional<evidence::FileRecord> unitRecord;
    if (!recipe.messages.empty()) {
        const auto    found    = shaping.find(recipe.fontPackage);
        bool          replaced = false;
        const Shaping view{.source      = found == shaping.end() ? nullptr : &found->second,
                           .language    = language,
                           .substitute  = !rtlLocale,
                           .placeMarks  = false,
                           .substituted = &replaced,
                           .rightToLeft = rtlLocale};
        if (!layMessages(recipe, font->package, package, outputs.sidecar, unitRecord, view, recipePath, root, diagnostics)) {
            return std::nullopt;
        }
        if (replaced) {
            substitutedIn.insert(recipe.fontPackage);
        }
    }

    package.sidecarByteLength = outputs.sidecar.size();
    package.sidecarSha256 = evidence::sha256(outputs.sidecar);

    auto packageText = package.write();
    if (!packageText.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, packageInvalid,
               "assembled package is not valid: " +
                   std::string{text::describe(packageText.error())});
        return std::nullopt;
    }
    outputs.packageJson = std::move(*packageText);
    outputs.packageId = package.header.id;
    outputs.runCount = package.runs.size();

    // The font package is this bake's one input, and recording it is what makes the evidence chain
    // hold: re-baking the font changes its package.json, which changes this report's input digest,
    // which fails `evidence.text.<id>` until the runs are re-positioned against the new atlas. A
    // package with no runs reads nothing and records an empty list - present and structured rather
    // than omitted, so a reader distinguishes "no inputs" from "inputs not recorded".
    std::vector<evidence::FileRecord> inputs;
    if (font.has_value()) {
        inputs.push_back(fileRecord(recipe.fontPackage, font->bytes));
    }
    for (const std::string& path : otherPaths) {
        inputs.push_back(fileRecord(path, otherFonts.at(path).bytes));
    }
    if (unitRecord.has_value()) {
        inputs.push_back(*unitRecord);
    }
    // A file whose anchors placed a mark is an input too, once however many packages were baked from it.
    std::set<std::string> anchorFiles;
    for (const auto& [path, source] : shaping) {
        // A file that was read and changed nothing is not an input: the output does not depend on it.
        if ((needsAnchors.contains(path) || substitutedIn.contains(path) || needsArabic.contains(path)) && anchorFiles.insert(source.path).second) {
            inputs.push_back(fileRecord(source.path, source.bytes.front()));
        }
        // A fallback face (#454) is an input once its own lookups replaced a glyph.
        for (const std::size_t face : source.replaced) {
            if (face != 0 && anchorFiles.insert(source.paths[face]).second) {
                inputs.push_back(fileRecord(source.paths[face], source.bytes[face]));
            }
        }
    }

    evidence::BakeReport bakeReport;
    bakeReport.tool = std::string{toolName};
    bakeReport.toolVersion = MDUX_TOOL_VERSION;
    bakeReport.recipe = fileRecord(std::string{recipePath}, recipeBytes);
    bakeReport.inputs = std::move(inputs);
    bakeReport.options = recipe.toOptions();
    if (!substitutedIn.empty() || !language.empty() || !needsArabic.empty()) {
        // The language system and the closed feature list are what decided the glyphs (ADR-028 D3 item 3).
        json::Value shapingOptions = json::Value::emptyObject();
        static_cast<void>(shapingOptions.set("language", json::Value::string(language.empty() ? std::string{"dflt"} : std::string{language})));
        std::vector<json::Value> features;
        if (needsArabic.empty()) {
            for (const std::string_view feature : gsub::tier1Features) {
                features.push_back(json::Value::string(std::string{feature}));
            }
        } else {
            for (const std::string_view feature : gsub::arabicFeatures) {
                features.push_back(json::Value::string(std::string{feature}));
            }
            // The Unicode data the form of each letter came from, so that a new version is a visible diff (ADR-028 D3).
            static_cast<void>(shapingOptions.set("joining", json::Value::string(std::string{joining::dataDigest()})));
        }
        static_cast<void>(shapingOptions.set("features", json::Value::array(std::move(features))));
        static_cast<void>(bakeReport.options.set("shaping", std::move(shapingOptions)));
    }
    if (!needsAnchors.empty() || !needsArabic.empty()) {
        // Which GPOS features placed the marks and joined the letters, so that a change to the list is a visible diff
        // (ADR-028 D3).
        std::vector<json::Value> placed;
        if (!needsAnchors.empty()) {
            placed.push_back(json::Value::string("mark"));
            placed.push_back(json::Value::string("mkmk"));
        }
        if (!needsArabic.empty()) {
            placed.push_back(json::Value::string("curs"));
        }
        static_cast<void>(bakeReport.options.set("features", json::Value::array(std::move(placed))));
    }
    // report.json is deliberately absent from its own outputs: a file cannot carry its own
    // digest, for the same reason ADR-007 gives for there being no commit SHA in here.
    bakeReport.outputs = {fileRecord("package.json", asBytes(outputs.packageJson)),
                           fileRecord(outputs.sidecarName, outputs.sidecar)};

    auto reportText = bakeReport.write();
    if (!reportText.has_value()) {
        report(diagnostics, std::string{recipePath}, 0, packageInvalid,
               "bake report is not valid: " +
                   std::string{evidence::describe(reportText.error())});
        return std::nullopt;
    }
    outputs.reportJson = std::move(*reportText);

    return outputs;
}

// ---------------------------------------------------------------------------
// write() / verify()
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] bool writeBytes(const std::filesystem::path& path, std::span<const std::byte> bytes,
                                std::vector<cli::Diagnostic>& diagnostics) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    if (!file) {
        report(diagnostics, reportPath(path), 0, outputUnwritable, "cannot open for writing");
        return false;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        report(diagnostics, reportPath(path), 0, outputUnwritable, "write failed");
        return false;
    }
    return true;
}

/// Compares produced bytes against a committed file, reporting the first differing offset.
///
/// An offset is worth the few lines it costs: "package.json differs" sends a reader to a diff
/// tool, where "differs at byte 412 (produced 0x33, committed 0x34)" usually identifies the field
/// on its own.
[[nodiscard]] bool compareArtifact(std::string_view label, std::span<const std::byte> produced,
                                    const std::filesystem::path& committedPath,
                                    std::vector<cli::Diagnostic>& diagnostics) {
    auto committed = readFile(committedPath);
    if (!committed.has_value()) {
        report(diagnostics, reportPath(committedPath), 0, artifactMissing,
               std::string{label} + " is missing or unreadable",
               "Run `cmake --build <dir> --target mdux-bake-update` to stage it.");
        return false;
    }

    const std::size_t common = std::min(produced.size(), committed->size());
    for (std::size_t i = 0; i < common; ++i) {
        if (produced[i] != (*committed)[i]) {
            report(diagnostics, reportPath(committedPath), 0, artifactDiffers,
                   std::string{label} + " differs at byte " + std::to_string(i) + ": produced 0x" +
                       std::format("{:02x}", std::to_integer<unsigned>(produced[i])) +
                       ", committed 0x" +
                       std::format("{:02x}", std::to_integer<unsigned>((*committed)[i])),
                   "Run `cmake --build <dir> --target mdux-bake-update` and review the diff.");
            return false;
        }
    }
    if (produced.size() != committed->size()) {
        report(diagnostics, reportPath(committedPath), 0, artifactDiffers,
               std::string{label} + " length differs: produced " +
                   std::to_string(produced.size()) + " bytes, committed " +
                   std::to_string(committed->size()),
               "Run `cmake --build <dir> --target mdux-bake-update` and review the diff.");
        return false;
    }
    return true;
}

}  // namespace

bool write(const BakeOutputs& outputs, const std::filesystem::path& outputDir,
           std::vector<cli::Diagnostic>& diagnostics) {
    std::error_code code;
    std::filesystem::create_directories(outputDir, code);
    if (code) {
        report(diagnostics, reportPath(outputDir), 0, outputUnwritable,
               "cannot create output directory: " + code.message());
        return false;
    }

    bool ok = writeBytes(outputDir / "package.json", asBytes(outputs.packageJson), diagnostics);
    ok = writeBytes(outputDir / "report.json", asBytes(outputs.reportJson), diagnostics) && ok;
    ok = writeBytes(outputDir / outputs.sidecarName, outputs.sidecar, diagnostics) && ok;
    return ok;
}

bool verify(const BakeOutputs& outputs, const std::filesystem::path& packagePath,
            const std::filesystem::path& reportPath, std::vector<cli::Diagnostic>& diagnostics) {
    bool ok = compareArtifact("package.json", asBytes(outputs.packageJson), packagePath,
                              diagnostics);
    ok = compareArtifact("report.json", asBytes(outputs.reportJson), reportPath, diagnostics) && ok;
    // The sidecar is not named on the command line - it sits beside package.json, under the name
    // the package itself records. Verifying it here rather than trusting the package's digest is
    // the point: a package whose recorded digest matches a sidecar nobody compared proves nothing.
    ok = compareArtifact(outputs.sidecarName, outputs.sidecar,
                         packagePath.parent_path() / outputs.sidecarName, diagnostics) &&
         ok;
    return ok;
}

}  // namespace mdux::tools::textbake
