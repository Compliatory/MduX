// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-10
//
// MduX — mdux.tools.verify.artifacts
// Role: Loading and authenticating the committed artifacts a rendered-truth verification reads.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-014 What rendered-truth verification checks, and what it cannot
// LLM: Read ADR-014 and both drivers (verify/Driver.cpp, verify-scenario/ScenarioDriver.cpp) first. This is the single
//      loader for both gates; a driver-local loader lets them disagree on what the committed package is.
//
// The screen driver (#253) and the scenario-capture driver (#321, ADR-021) verify against the
// **same** committed shader, font, text and image packages, so they load them the same way: parse
// the `package.json`, prove it is in canonical committed form, prove every declared digest and
// length matches the sidecar on disk, and prove the identity the screen's approval manifest names.
// A single implementation is what keeps the two gates from disagreeing about what "the committed
// mdux-ui shader" or "the approved en-US text package" is.
//
// Every function returns owned assets - the bytes the verification actually parsed - and never a
// filesystem path: ADR-007 decision 5 keeps a host-dependent path out of a byte-compared artifact,
// so a caller records the digest of what it read, not where it read it from.

module;

export module mdux.tools.verify.artifacts;

import std;
import mdux.tools.input;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.font.schema;
import mdux.image.schema;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.shader.schema;
import mdux.text.schema;
import mdux.tools.cli;

export namespace mdux::tools::verify {

/// The whole file's bytes, or nothing when it cannot be opened or fully read.
[[nodiscard]] std::optional<std::vector<std::byte>> readBytes(const std::filesystem::path& path);

/// The whole file's bytes as text, or nothing. An empty file is an empty string, not `nullopt`.
[[nodiscard]] std::optional<std::string> readText(const std::filesystem::path& path);

/// The lowercase-hex SHA-256 of already-read artifact text, spelled the way every evidence record
/// spells a digest. Taken from the bytes the run parsed, not by re-reading the file.
[[nodiscard]] std::string hexDigest(std::string_view text);

/// The committed `mdux-ui` shader package, its SPIR-V sidecar and the module views a `PackageView`
/// needs.
struct ShaderAssets {
    mdux::shader::ShaderPackage           package;
    std::vector<std::byte>                sidecar;
    std::vector<mdux::shader::ModuleView> modules;
    std::string                           sha256;  ///< of package.json, for the evidence artifact

    [[nodiscard]] mdux::shader::PackageView view() const noexcept {
        return {.id = package.header.id, .spirv = sidecar, .modules = modules, .descriptors = package.descriptors, .pushConstants = package.pushConstants};
    }
};

/// One approved locale: its text package and runs, and the font package and coverage atlas the text
/// package names.
struct LocaleAssets {
    std::string             locale;
    std::string             textJson;
    mdux::text::TextPackage text;
    std::vector<std::byte>  runs;
    std::string             fontJson;
    mdux::font::FontPackage font;
    /// The coverage the renderer and the verifier read: the font's pages, followed for a screen with a
    /// font sheet by those of each further font in sheet order (#452).
    std::vector<std::byte>  atlas;
    /// The further fonts of the screen's sheet, in sheet order after `font`; empty without a sheet.
    std::vector<mdux::font::FontPackage> roleFonts{};
    /// The canonical bytes of each of `roleFonts`, for the inputs a report names.
    std::vector<std::string> roleFontJson{};
    /// The rows of `atlas`, at `font.atlas.width` columns.
    std::uint32_t atlasRows{0};

    /// The pointers `TextBinding::create()` takes for `roleFonts`.
    [[nodiscard]] std::vector<const mdux::font::FontPackage*> rolePointers() const {
        std::vector<const mdux::font::FontPackage*> pointers;
        pointers.reserve(roleFonts.size());
        for (const mdux::font::FontPackage& role : roleFonts) {
            pointers.push_back(&role);
        }
        return pointers;
    }
};

/// One approved image package and its RGBA pixels.
struct ImageAssets {
    std::string               imageJson;
    mdux::image::ImagePackage image;
    std::vector<std::byte>    pixels;
};

/**
 * @brief Loads and authenticates `<artifactRoot>/shader/mdux-ui/package.json` and its sidecar.
 *
 * Refuses an unreadable or non-canonical package, a sidecar whose length or digest disagrees with
 * the package, and a module byte range that does not fit this host. Diagnostics carry `VUI005`.
 */
[[nodiscard]] std::optional<ShaderAssets>
loadShader(const std::filesystem::path& artifactRoot, std::vector<mdux::tools::cli::Diagnostic>& diagnostics, const mdux::tools::InputReader& reader = {});

/**
 * @brief Loads and authenticates the text package `approval` names, plus its runs, font package and
 *        coverage atlas.
 *
 * Refuses an unreadable or non-canonical package, a package whose id or locale disagrees with the
 * approval, a sidecar (runs, atlas) whose length or digest disagrees, and a font that does not
 * approve this locale. `sheet` is the screen's font sheet, empty for a screen drawn in one font: its
 * further fonts are loaded and authenticated the same way and their pages appended to `atlas`.
 * Diagnostics carry `VUI006`.
 */
[[nodiscard]] std::optional<LocaleAssets> loadLocale(const mdux::medui::TextPackageApproval&    approval,
                                                     const mdux::medui::FontSheet&              sheet,
                                                     const std::filesystem::path&               artifactRoot,
                                                     std::vector<mdux::tools::cli::Diagnostic>& diagnostics,
                                                     const mdux::tools::InputReader&            reader = {});

/**
 * @brief Loads and authenticates the image package `approval` names and its pixels.
 *
 * Refuses an unreadable or non-canonical package, an identity / extent / digest that disagrees with
 * the approval, and a pixel sidecar whose length or digest disagrees. Diagnostics carry `VUI006`.
 */
[[nodiscard]] std::optional<ImageAssets> loadImage(const mdux::medui::ImagePackageApproval&   approval,
                                                   const std::filesystem::path&               artifactRoot,
                                                   std::vector<mdux::tools::cli::Diagnostic>& diagnostics,
                                                   const mdux::tools::InputReader&            reader = {});

/**
 * @brief Loads every approved locale of `screen`, in the screen's own order (#557, ADR-091).
 *
 * `std::nullopt` as soon as one is refused, with that locale's `VUI006` in `diagnostics`.
 */
[[nodiscard]] std::optional<std::vector<LocaleAssets>> loadLocales(const mdux::medui::ScreenPackage&    screen,
                                                                   const std::filesystem::path&         artifactRoot,
                                                                   std::vector<mdux::tools::cli::Diagnostic>& diagnostics,
                                                                   const mdux::tools::InputReader&      reader = {});

/**
 * @brief Every one of `locales` proved together against `screen`, `selected` being the one in force.
 *
 * `locales` must be what `loadLocales()` returned: the binding refuses a set in another order, one of another
 * size and a package the screen did not approve, and holds pointers into `locales`, which must outlive it.
 */
[[nodiscard]] mdux::core::Result<mdux::medui::LocaleBinding, mdux::medui::ScreenError> bindLocales(const mdux::medui::ScreenPackage& screen,
                                                                                                std::span<const LocaleAssets>     locales,
                                                                                                std::size_t                       selected);

}  // namespace mdux::tools::verify
