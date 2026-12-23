// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-21
//
// MduX — mdux.tools.medui.package
// Role: The compiled screen as a document a host tool owns, and as the canonical JSON bytes that document is committed
//       as.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-007 Evidence pipeline doctrine (canonical form, byte-identity)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// Compliance: ADR-012 What a compiled screen emits, and which parts are committed
// LLM: Read include/mdux/medui/Schema.cppm's ScreenPackage first. Interned text must stay in a std::deque; a vector
//      reallocation moves SSO strings and dangles every string_view the package hands out.
//
// Host-only, and the stage where the compiler's own types stop and the shared ones begin. Every
// earlier stage works on the AST and the layout: types that own their strings, carry positions, and
// exist to produce diagnostics. `mdux::medui::ScreenPackage` is none of those things - it is what a
// device holds, non-owning and `constexpr`-constructible, so that a generated translation unit can
// place one in read-only memory. This module is the join.
//
// ## Why a document, and not just a package
//
// `ScreenPackage` is a view: `std::string_view` names and `std::span` nodes, pointing at storage
// somebody else owns. That is exactly right for generated code, where the storage is namespace-scope
// `constexpr` data with static lifetime, and unusable on the host, where the strings are built at run
// time from a file.
//
// `ScreenDocument` is that missing owner. It holds the text and the nodes, and hands out a
// `ScreenPackage` viewing them - so the host compiler and the device runtime share **one** definition
// of what a compiled screen is, which is the property #197 exists to deliver. The alternative, a
// second host-side screen type with owning members, is two definitions that agree until they do not.
//
// Text is interned in a `std::deque<std::string>` rather than a `std::vector<std::string>`, and the
// reason is not style. A `std::string` short enough for the small-string optimisation stores its
// characters inside the object, so moving that object moves the characters and every `string_view`
// onto them dangles. A deque never relocates an element it already holds, and the container
// requirements keep references to its elements valid across both the deque's move construction and
// its move assignment - the latter because `std::allocator` propagates on move assignment, which
// makes that operation an adoption of the existing storage rather than a relocation of elements. So
// a document may be returned by value, which every function here does, and move-assigned into a
// result, which `readPackage()` does, without invalidating the package it hands out.
//
// That is the whole justification for the defaulted move operations on a type full of views, so it
// is asserted rather than argued: a scenario moves a document both ways and reads every name back
// through the package afterwards.
//
// Copying is deleted for the same reason, stated as a rule rather than left to be discovered: a
// copied document would hold copied strings while its nodes still viewed the original's. There is no
// correct memberwise copy, so there is none.
//
// ## What the artifact contains, and what it deliberately does not
//
// `package.json` carries the compiled nodes, their absolute rectangles, the draw budget, and the
// validated names each node draws with, plus the locale/package/digest approval records the runtime
// uses to authenticate a binding. It carries no selected locale, no resolved colour, no glyph run
// and no vertex - ADR-011 fixes that boundary and ADR-012 explains it. One consequence is worth naming
// because it is unusual for this repository: **a screen package contains no floating-point number at
// all**, so the `{"bits": N}` encoding that ADR-007 requires for a float never appears in one. Every
// number here is an integer the layout solver computed in integer arithmetic.
//
// ## The JSON shape
//
// Members are camelCase, as ADR-012 decision 1 fixes for all three files in a screen's directory.
// A node names its component in `kind` and carries that component's own fields in `spec`:
//
// ```json
// { "bounds": { "height": 60, "width": 120, "x": 250, "y": 60 },
//   "id": "score",
//   "kind": "NumericDisplay",
//   "spec": { "colorToken": "Theme.Colors.ScoreDigits",
//             "requirement": "REQ-NS-001",
//             "source": "SEDATION_INDEX",
//             "templateId": "TPL-SEDATION-INDEX-160" } }
// ```
//
// One member name for the payload rather than eleven named after their components: a reader that
// switches on `kind` reads `spec` whatever the answer, and adding a component to the dictionary adds
// no member name to the file format. The variant's alternative *index* is never written - `kind`
// holds the dictionary spelling, so an alternative may be added to `NodePayload` without renumbering
// a committed artifact.
//
// The example is in the byte order the file actually has, because `mdux.evidence.json` sorts every
// object's members lexicographically and these artifacts are byte-compared across toolchains. An
// optional name the component did not declare is omitted rather than written empty, matching what
// `goldens.json` already does with `textKey` and `colorToken`.
//
// ## Reading is as strict as writing
//
// `readPackage()` rejects a member it does not know, in either the package or a spec. That is
// deliberate and it is the fail-closed direction: these files are reviewed and byte-compared, so a
// member the reader silently ignored would be a member a reviewer believed was doing something. It
// also rejects a `kind` outside the dictionary, a spec whose shape does not match its `kind`, and a
// package the schema refuses - the same `validate()` a device would run, so a hand-edited artifact
// fails here rather than at the `static_assert` in generated code with no file name attached.

module;

export module mdux.tools.medui.package;

import std;
import mdux.draw;
import mdux.font.schema;
import mdux.icon.schema;
import mdux.tools.unitbake;
import mdux.medui.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.goldens;
import mdux.tools.medui.keyboard;
import mdux.tools.medui.layout;
import mdux.tools.medui.textbudget;

export namespace mdux::tools::medui {

/// The bitmap an `IconButton` draws (#487, ADR-044): the largest baked size of `id` that fits the area
/// its placement gives the symbol, the first listed among equals; `nullptr` when none fits.
[[nodiscard]] const mdux::icon::Symbol* iconButtonSymbol(std::span<const mdux::icon::Symbol> symbols,
                                                         std::string_view                    id,
                                                         mdux::medui::NodeRect               bounds,
                                                         mdux::medui::LabelPlacement         placement) noexcept;

/// A mark's module grid as a compiled screen records it: its extent and its dark runs.
struct EncodedMark {
    std::uint16_t                      columns{0};
    std::uint16_t                      rows{0};
    std::vector<mdux::medui::IconRect> modules{};
};

/**
 * @brief Encodes a `QrCode` or `Barcode` node's payload (#493, ADR-048).
 *
 * `member` is the authored `error_correction` or `symbology`. Horizontal runs of dark modules, merged
 * down while identical, as a symbol's rectangles are.
 *
 * @return The grid, or why the symbology cannot carry the payload.
 */
[[nodiscard]] std::expected<EncodedMark, std::string> encodeMark(mdux::medui::MarkKind kind, std::string_view payload, std::string_view member);

/**
 * @brief What a compiled screen needs that its source does not carry.
 *
 * `id` is the artifact slug - `generated/screen/<id>/` - which ADR-012 requires to match
 * `^[a-z0-9][a-z0-9-]*$` while a screen's name in the grammar is CamelCase. The mapping is the
 * recipe's business (#198); this stage records the slug it is given.
 *
 * `budget` is **declared, not computed**. Computing it needs a per-component cost model, and that
 * model is the runtime's: #199 owns how a node becomes vertices, and a bound this stage invented
 * would be a second answer to a question the runtime has not yet answered once. Until then the
 * product declares its ceiling in the recipe, the schema refuses an empty one on a screen with
 * nodes, and `DrawList` fails closed against it at run time.
 */
struct PackageInputs {
    std::string_view                                   id;
    mdux::draw::DrawBudget                             budget{};
    std::span<const mdux::medui::TextPackageApproval>  approvedTextPackages;
    std::span<const mdux::medui::ImagePackageApproval> approvedImagePackages{};

    /// The closed, ordered set of themes the screen may be drawn in (#398). Empty for a screen with
    /// one appearance, which then writes no `approvedThemes` member at all.
    std::span<const mdux::medui::ThemeApproval> approvedThemes{};

    /// The build's dynamic-text table, so a `TextInput`'s `charset:` can be *resolved* into the
    /// compiled node rather than carried into it as a name (#297).
    ///
    /// `DynamicTextRule` borrowed from the budget stage rather than restated: it is the same table,
    /// read for a second purpose, and the budget stage's question - "can this name produce something
    /// the font cannot draw" - is only answerable about the same ranges this one writes down. Two
    /// stages resolving one name through two tables is exactly the drift that would make a screen's
    /// compile-time check and its run-time check disagree.
    std::span<const DynamicTextRule> charsets{};
    /// The recipe's numeric templates (#492): a `Table` carries the rendering of each it names.
    std::span<const NumericTemplateRule> numericTemplates{};

    /// The approved symbol packages, by id and digest, and the symbols they hold (#448). An `Icon`
    /// node's geometry is copied from the symbol of its id and size, so a device reads no package.
    std::span<const mdux::medui::IconPackageApproval> approvedIconPackages{};
    std::span<const mdux::icon::Symbol>               symbols{};

    /// The recipe's baked unit table (#450). A range control's rendering takes its unit's symbol from
    /// it, so a device reads no table.
    std::span<const mdux::tools::unitbake::Unit> units{};

    /// Every `Keyboard` and `NumericKeypad` with its keys per approved locale (#488): the screen
    /// carries them, so a device reads no layout package.
    std::span<const ResolvedKeyboard> keyboards{};

    /// The recipe's panel pixel pitch, which a calibrated `SweepWaveform` grid is drawn at (#543); empty for a
    /// recipe that declares no `[panel]`, which a screen with a calibrated grid may not be.
    std::optional<std::uint32_t> pixelPitchMicrometres{};

    /// The calendar conventions of every date and time control, per approved locale (#489): the screen
    /// carries them, so a device reads no calendar data.
    std::span<const ResolvedDates> dates{};

    /// The column layout of every `PatientBanner` (#547), which the budget stage solved.
    std::span<const ResolvedPatient> patients{};

    /// The screen's font sheet (#452), and the role token each of its fonts serves, in sheet order
    /// with `Theme.Typography.Body` first. Both empty for a screen drawn in the Body font alone,
    /// which then writes no `fontSheet` member at all.
    mdux::medui::FontSheet            fontSheet{};
    std::span<const std::string_view> fontRoles{};
    /// The font a `Scale`'s numbers are measured in (#490); null for a screen that draws no text.
    const mdux::font::FontPackage* labelFont{nullptr};
    /// The approved locales' text packages: a `TrendChart`'s time labels are as wide as the widest (#544).
    std::span<const mdux::text::TextPackage> texts{};
    /// The recipe's closed role set and the role this screen is the variant for (#550); both empty for a screen no role gates.
    /// A node's `@roles` becomes its gate against this list.
    std::span<const std::string> roles{};
    std::string_view             role{};
};

/**
 * @brief A compiled screen with its storage: the owner a `ScreenPackage` view points into.
 *
 * Move-only. See the module comment for why copying cannot be written correctly and why the text
 * lives in a deque.
 */
class ScreenDocument {
public:
    ScreenDocument() = default;

    ScreenDocument(const ScreenDocument&)            = delete;
    ScreenDocument& operator=(const ScreenDocument&) = delete;

    /// Moving is safe, and not by accident: see the module comment for why a deque's elements
    /// survive both move operations, and `medui-package-survives-a-move` for the assertion of it.
    ScreenDocument(ScreenDocument&&)            = default;
    ScreenDocument& operator=(ScreenDocument&&) = default;
    ~ScreenDocument()                           = default;

    /// The screen, as the device's own type. Views this document; valid while it lives.
    [[nodiscard]] mdux::medui::ScreenPackage package() const noexcept;

    /// Compiles the right-to-left arrangement of the nodes added so far (ADR-056). Called once, after
    /// the last `addNode()`; the compiler and the artifact reader share it, so they cannot differ.
    void arrangeMirrored();

    /// Records the header. Interns `id`, so the caller's storage need not outlive the call.
    void setHeader(std::string_view                                   id,
                   std::int32_t                                       surfaceWidth,
                   std::int32_t                                       surfaceHeight,
                   mdux::draw::DrawBudget                             budget,
                   std::span<const mdux::medui::TextPackageApproval>  approvedTextPackages,
                   std::span<const mdux::medui::ImagePackageApproval> approvedImagePackages = {},
                   std::span<const mdux::medui::ThemeApproval>        approvedThemes        = {},
                   std::span<const mdux::medui::IconPackageApproval>  approvedIconPackages  = {});

    /// Records the font sheet of a screen drawing in several typography roles. Interns its names.
    void setFontSheet(const mdux::medui::FontSheet& sheet);

    /// Records the focus order, initial focus and directional tables (ADR-060). Interns their names.
    /// Records that the screen was authored `@patient_data` (#547, ADR-082), which `validate()` holds to a banner.
    void declarePatientData(bool shows) noexcept {
        showsPatientData_ = shows;
    }

    /// Records the closed role set and the role this screen is the variant for (#550, ADR-085). Interns the names.
    void declareRoles(std::span<const std::string> names, std::string_view active);

    /// Records that the screen takes no unstated data quality (ADR-063).
    void requireStatedQuality(bool required) noexcept {
        requiresStatedQuality_ = required;
    }

    /// Records the values a host must bind for every frame (#437, ADR-094): the list `requiredSlotsOf()` derives, or
    /// the one a committed package states. Interns the ids. `package().validate()` refuses a list that is not the
    /// screen's own, so this does not check it.
    void setRequiredSlots(std::span<const mdux::medui::RequiredSlot> slots);

    void setFocus(std::span<const mdux::medui::FocusStop>       order,
                  std::string_view                              initial,
                  std::span<const mdux::medui::FocusNeighbours> neighbours,
                  std::span<const mdux::medui::FocusNeighbours> mirroredNeighbours);

    /// Appends a node. Its views must already point into this document - `intern()` produces them.
    ///
    /// Invalidates any package previously obtained from `package()`, whose node span is a view of a
    /// vector this grows. Call it again after the last node rather than holding one across a build.
    void addNode(mdux::medui::CompiledNode node);

    /// Records the words `mdux.medui.cost` cannot read from a node's payload (ADR-068), on the node and on its
    /// mirrored arrangement. Writes into the vector a `package()` already obtained views, so that view stays valid.
    void setGlyphBound(std::size_t index, std::uint32_t bound);

    /// Interns text and returns a stable view of the copy this document now owns.
    ///
    /// Empty text interns to an empty view without storing anything: "absent" is a legal value for
    /// every optional name, and it is not worth a deque entry.
    [[nodiscard]] std::string_view intern(std::string_view text);

    /// The id a navigation target resolves to in this screen (#550, ADR-085): a screen compiled for a role names its
    /// destination by stem, and the destination is that stem's variant for the same role. A screen with no role is
    /// unchanged.
    [[nodiscard]] std::string_view internTarget(std::string_view stem);

    /// Interns a list of names and returns a stable span of the views, for a `StatusIndicator`'s
    /// parallel `stateKeys` and `colorTokens`.
    [[nodiscard]] std::span<const std::string_view> internList(std::span<const std::string> items);

    /// Interns a resolved charset and returns a stable span of it, for a `TextInput`'s
    /// `charsetRanges`. Empty interns to an empty span: a node that narrows nothing owns no set.
    [[nodiscard]] std::span<const mdux::font::CharsetRange> internRanges(std::span<const mdux::font::CharsetRange> ranges);

    /// Interns a symbol's rectangles and returns a stable span of them, for an `Icon`.
    [[nodiscard]] std::span<const mdux::medui::IconRect> internIconRects(std::span<const mdux::medui::IconRect> rects);
    /// Interns a `DeviceStatus`'s per-state symbols; their ids and rectangles are interned by the caller.
    [[nodiscard]] std::span<const mdux::medui::DeviceStatusSymbol> internDeviceSymbols(std::span<const mdux::medui::DeviceStatusSymbol> symbols);
    /// Interns a `PatientBanner`'s columns; their charset ranges are interned by the caller.
    [[nodiscard]] std::span<const mdux::medui::PatientColumn> internPatientColumns(std::span<const mdux::medui::PatientColumn> columns);
    /// Interns a `RegionSelector`'s regions; their names are interned by the caller.
    [[nodiscard]] std::span<const mdux::medui::RegionHit> internRegions(std::span<const mdux::medui::RegionHit> regions);
    [[nodiscard]] std::span<const mdux::medui::ScaleZone> internZones(std::span<const mdux::medui::ScaleZone> zones);
    [[nodiscard]] std::span<const mdux::medui::ScaleTick> internTicks(std::span<const mdux::medui::ScaleTick> ticks);
    [[nodiscard]] std::span<const mdux::medui::ChartTick> internChartTicks(std::span<const mdux::medui::ChartTick> ticks);
    [[nodiscard]] std::span<const mdux::medui::CellKind>  internCellKinds(std::span<const mdux::medui::CellKind> kinds);
    [[nodiscard]] std::span<const std::uint8_t>                internRowLengths(std::span<const std::uint8_t> lengths);
    [[nodiscard]] std::span<const mdux::medui::KeyboardKey>    internKeys(std::span<const mdux::medui::KeyboardKey> keys);
    [[nodiscard]] std::span<const mdux::medui::KeyboardLocale> internKeyboardLocales(std::span<const mdux::medui::KeyboardLocale> locales);
    /// Copies one date control's locales into the document's storage.
    [[nodiscard]] std::span<const mdux::medui::DateLocale> internDateLocales(std::span<const mdux::medui::DateLocale> locales);

private:
    std::deque<std::string>                           text_;
    std::deque<std::vector<std::string_view>>         lists_;
    std::deque<std::vector<mdux::font::CharsetRange>> charsets_;
    std::vector<mdux::medui::TextPackageApproval>     approvedTextPackages_;
    std::vector<mdux::medui::ImagePackageApproval>    storedImagePackages;
    std::vector<mdux::medui::ThemeApproval>           storedThemes;
    std::vector<mdux::medui::IconPackageApproval>     storedIconPackages;
    std::deque<std::vector<mdux::medui::IconRect>>    storedIconRects;
    std::deque<std::vector<mdux::medui::DeviceStatusSymbol>> storedDeviceSymbols;
    std::deque<std::vector<mdux::medui::ScaleZone>>   storedZones;
    std::deque<std::vector<mdux::medui::ScaleTick>>   storedTicks;
    std::deque<std::vector<mdux::medui::ChartTick>>   storedChartTicks;
    std::deque<std::vector<mdux::medui::CellKind>>    storedCellKinds;
    std::deque<std::vector<std::uint8_t>>                storedRowLengths;
    std::deque<std::vector<mdux::medui::KeyboardKey>>    storedKeys;
    std::deque<std::vector<mdux::medui::KeyboardLocale>> storedKeyboardLocales;
    std::deque<std::vector<mdux::medui::DateLocale>>     storedDateLocales;
    std::vector<mdux::medui::CompiledNode>            nodes_;
    std::vector<mdux::medui::CompiledNode>            mirrored_;
    std::vector<mdux::medui::FocusStop>               focusOrder_;
    std::vector<mdux::medui::FocusNeighbours>         neighbours_;
    std::vector<mdux::medui::FocusNeighbours>         mirroredNeighbours_;
    std::string_view                                  initialFocus_;
    bool                                              requiresStatedQuality_{false};
    std::vector<mdux::medui::RequiredSlot>            requiredSlots_;
    std::deque<std::vector<mdux::medui::PatientColumn>> storedPatientColumns_;
    std::deque<std::vector<mdux::medui::RegionHit>>     storedRegions_;
    bool                                              showsPatientData_{false};
    std::vector<std::string_view>                     roles_;
    std::string_view                                  role_;
    std::vector<mdux::medui::FontApproval>            storedFonts;
    std::uint32_t                                     fontPageWidth{0};
    std::uint32_t                                     fontPageHeight{0};
    std::string_view                                  id_;
    std::int32_t                                      surfaceWidth_{0};
    std::int32_t                                      surfaceHeight_{0};
    mdux::draw::DrawBudget                            budget_{};
};

/**
 * @brief Builds the compiled screen from a resolved layout.
 *
 * Returns a document rather than a result type with a diagnostic list, for the reason
 * `collectGoldens()` gives: every rule that can reject a screen was decided by an earlier stage, and
 * a permanently empty diagnostic vector would suggest this one can reject a screen when it cannot.
 * The component dictionary was checked by semantic analysis, the rectangles by the layout solver,
 * and - the case #197 raised as an open gap - **compiled** id uniqueness by the layout solver too,
 * which re-runs it after synthesising a Row's background node (`Layout.cpp`, `validateUniqueIds()`).
 * That gap is therefore closed upstream, and this stage inherits the guarantee rather than repeating
 * the check.
 *
 * A screen reaching here that breaks any of those means a gate was bypassed - the AST is public and
 * can be built by hand - and throws, as layout and goldens do for the same reason. So does a budget
 * the schema refuses: `PackageInputs` documents it as a precondition the recipe reader diagnoses,
 * because this stage has no diagnostic code for a recipe's value and inventing one is the mistake
 * #219 exists to avoid repeating.
 *
 * @throws std::logic_error if a gate was bypassed, or if the resulting package does not validate.
 */
[[nodiscard]] ScreenDocument buildPackage(const LayoutResult& layout, PackageInputs inputs);

/// The canonical `package.json` bytes for a validated screen, trailing newline included.
///
/// @throws std::logic_error if the package does not validate, or if a name is not valid UTF-8 - both
///         of which mean it did not come from `buildPackage()` or `readPackage()`.
[[nodiscard]] std::string writePackage(const mdux::medui::ScreenPackage& package);

/// The values a host must bind for a frame of `package` (#437, ADR-094 decision 4): one slot per node that reads a
/// bound value (`mdux::medui::slotKindOf()`), in node order. The views point into `package`.
[[nodiscard]] std::vector<mdux::medui::RequiredSlot> requiredSlotsOf(const mdux::medui::ScreenPackage& package);

/// The canonical `goldens.json` bytes: ADR-012's sidecar, written as `[]` when a screen pins nothing.
///
/// @throws std::logic_error if a reference carries text that is not valid UTF-8.
[[nodiscard]] std::string writeGoldens(std::span<const GoldenReference> goldens);

/// A screen read back from committed bytes, and any diagnostic that prevented one.
///
/// `document` is meaningful only when `diagnostics` is empty; a failed read leaves it empty rather
/// than partially filled, so a caller cannot consume half a screen.
struct PackageReadResult {
    ScreenDocument                            document;
    std::vector<mdux::tools::cli::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept {
        return diagnostics.empty();
    }
};

/**
 * @brief Parses canonical `package.json` bytes into a document.
 *
 * Strict in the ways the module comment describes. Diagnostics carry `SCP0NN` codes, a family local
 * to this tool in the same sense as `mdux-shaderemit`'s `SHE0NN` - the `MEDUI-E0NN` registry is the
 * shared contract for what a *screen source* may say, and a malformed committed artifact is not that.
 *
 * @param file the path to name in diagnostics, e.g. `generated/screen/neurosense-500/package.json`
 */
[[nodiscard]] PackageReadResult readPackage(std::string_view text, std::string file);

}  // namespace mdux::tools::medui
