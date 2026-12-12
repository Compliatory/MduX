// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-12
//
// MduX — mdux.tools.medui.diagnostics
// Role: The `.medui` compiler's diagnostic code registry: one table, enumerated by tests.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// Compliance: ADR-012 What a compiled screen emits, and which parts are committed
// LLM: Read `mdux-meduic --explain` output and docs/medui/grammar.json first. Call sites must name Code:: enumerators,
//      never string literals, or the registry stops proving each code is emitted.
//
// Host-only. The compiler never reaches a device, so this module may allocate and throw freely -
// and the codes it publishes are the compiler's contract with an agent, which is the reason the
// registry exists at all.
//
// ## Why a registry rather than string literals
//
// Every other tool in this repository spells its codes as string literals at the call site:
// `constexpr std::string_view recipeUnparsed = "TXT001";` in `tools/text/TextBake.cpp`, and in
// `mdux-docs-lint` not even that - its nineteen `MDX-D###` call sites spell the code inline, with
// no table anywhere. That works until someone needs to answer a question about the *set*: is this
// code already taken, is this code still emitted, does every code have a fix hint. None of those
// is answerable by grep with any confidence, and all three are answerable by construction here.
//
// The shape is a `constexpr` table keyed by an enum. Call sites name `Code::UnknownColorToken`,
// never `"MEDUI-E030"`, so:
//
// - **An unregistered code cannot be emitted.** There is no overload taking a string.
// - **A registered-but-unused code is detectable**, because the enum is exhaustive and a test can
//   walk it. `DiagnosticsTests.cpp` does.
// - **A typo is a compile error** rather than a diagnostic nobody can grep for.
//
// ## The shared `MEDUI-E` prefix
//
// MedUI diagnostics are owned by the pinned `Compliatory/MedUI` contract rather than by either
// implementation. MduX's previously published `MDX-E###` identifiers map one-to-one to the same
// numbered `MEDUI-E###` identifiers for one release; the upstream alias manifest records that
// transition. Non-MedUI tools retain their existing local code families.
//
// **`E` is for the language, not for "error".** Severity is a separate field, and a `MEDUI-E` code
// may be a warning. Reading the letter as a severity would make `MEDUI-E###` at severity `warning`
// look like a mistake, so it is worth saying which reading is intended.
//
// ## Stability
//
// A code's meaning is fixed once published. Rewording `message` or `fixHint` is always allowed and
// never a breaking change; changing what a code *means* is not, and the replacement takes a new
// number rather than reusing a retired one. Numbers are therefore not reused even when a check is
// deleted - `retired` records that, so the gap is visible rather than looking like an oversight.

module;

export module mdux.tools.medui.diagnostics;

import std;
import mdux.tools.cli;

export namespace mdux::tools::medui {

/**
 * @brief Every diagnostic the `.medui` compiler can emit.
 *
 * Each enumerator has exactly one row in `registry()`, and a test asserts that. The order here is
 * the order of the table and has no other meaning; codes are assigned by number, not by position.
 *
 * Only codes whose meaning is already fixed by an accepted document appear. ADR-011, ADR-012 and
 * the `medui-authoring` skill between them mandate every one below; nothing here anticipates a
 * check that has not yet been argued for, because a code invented ahead of its rule is a code
 * whose meaning is decided by whoever implements it first.
 */
enum class Code : std::uint8_t {
    // 000-009: the recipe and the file, before any `.medui` text is read.
    RecipeUnreadable,
    RecipeUnparsed,
    RecipeMissingMember,
    SourceUnreadable,
    SourceNotUtf8,

    // 010-029: the grammar. See the `medui-authoring` skill for the shape being enforced.
    UnexpectedToken,
    UnknownComponent,
    MissingRequiredField,
    UnknownField,
    DuplicateNodeId,
    NestedRow,
    ForbiddenConstruct,
    HardcodedString,

    // 030-049: names that must resolve. ADR-011: validated at build time, substituted on device.
    UnknownColorToken,
    UnknownTextKey,
    TextKeyMissingForLocale,
    FieldValueKind,
    NamedValueOutsideSet,
    UnknownResourceId,
    StateColorCountMismatch,
    AnnotationNotAllowed,

    // 050-069: the bounds and budgets that make the runtime's job finite.
    TextBudgetExceeded,
    LayoutOverflow,
    SurfaceExceeded,
    CharsetEscape,
    PositionRequiresFixedSize,
    ImageSizeMismatch,

    // 070-089: safety-critical annotation rules, per the skill and ADR-012 decision 1.
    SafetyCriticalWithoutRequirement,
    UnknownCvCheck,
    NodeCovered,
    CvCheckNotApplicable,

    // `MDUX-X###`: implementation-local diagnostics of local extensions (ADR-027 D3).
    ContrastBelowMinimum,
    ColorOnlyState,
    TextTruncationRefused,
    IconSizeUnbaked,
    ListLengthMismatch,
    DuplicateListMember,
    RangeInconsistent,
    TypographyRoleUnserved,
    ConditionalFieldMissing,
    PopupCovers,
    RepeatOnCriticalControl,
    OverlappingZones,
    DeclaredBoundExceedsLimit,
    PayloadNotEncodable,
    TouchTargetBelowMinimum,
    TextBelowLegibleSize,
    LocaleRenderingMissing,  ///< MDUX-X017 (#496)
    ReferenceKindMismatch,   ///< MDUX-X018 (#488)
    KeyboardEscapesCharset,  ///< MDUX-X019 (#488)
    UnrequestedMotion,       ///< MDUX-X020 (#531)
    MotionTimingOutOfRange,  ///< MDUX-X021 (#531)
    NavigationTargetUnknown, ///< MDUX-X022 (#529)
    UnreachableScreen,       ///< MDUX-X023 (#529)
    NoWayBack,               ///< MDUX-X024 (#529)
    LayerCoversReserved,     ///< MDUX-X025 (#529)
    FocusOrderMalformed,     ///< MDUX-X026 (#530)
    FocusOrderNotFocusable,  ///< MDUX-X027 (#530)
    FocusOrderDuplicate,     ///< MDUX-X028 (#530)
    FocusOrderIncomplete,    ///< MDUX-X029 (#530)
    FocusOrderUnreachable,   ///< MDUX-X030 (#530)
    InitialFocusInvalid,     ///< MDUX-X031 (#530)
    MultipleDialogs,         ///< MDUX-X032 (#533)
    DialogOutsideLayer,      ///< MDUX-X033 (#533)
    AlarmRegionOccluded,     ///< MDUX-X034 (#537)
    UntranslatedString,      ///< MDUX-X035 (#558)
    GlossaryTermMissing,     ///< MDUX-X036 (#558)
    CriticalActionMoves,     ///< MDUX-X037 (#531)
    BudgetBelowWorstCase,    ///< MDUX-X038 (#561)
    NodeMayNotBeHidden,      ///< MDUX-X039 (#532)
    MultiplePagedContainers, ///< MDUX-X040 (#532)
    KeyboardTargetOnAnotherPage,  ///< MDUX-X041 (#532)
    NavigationTargetNotInGraph,  ///< MDUX-X042 (#534)
    DrawerMisplaced,             ///< MDUX-X043 (#534)
    NoticeCarriesSafetyInformation,  ///< MDUX-X044 (#536)
    NoticeMisplaced,                 ///< MDUX-X045 (#536)
    ConfirmWordsNotDistinct,         ///< MDUX-X046 (#540)
    SlideWithoutKeyboardPath,        ///< MDUX-X047 (#540)
    QuantityTemplateMismatch,        ///< MDUX-X048 (#541)
    QuantityKeypadMismatch,          ///< MDUX-X049 (#541)
    QuantityWordsNotDistinct,        ///< MDUX-X050 (#541)
    QuantityMisplaced,               ///< MDUX-X051 (#541)
    LimitWordsNotDistinct,           ///< MDUX-X052 (#542)
    LimitMisplaced,                  ///< MDUX-X053 (#542)
    SweepCalibrationUnfit,           ///< MDUX-X054 (#543)
    SweepWordsNotDistinct,           ///< MDUX-X055 (#543)
    TrendMarkersNotDistinct,         ///< MDUX-X056 (#544)
    DeviceStatesNotDistinct,         ///< MDUX-X057 (#546)
    PatientBannerMissing,            ///< MDUX-X058 (#547)
    PatientFieldsInsufficient,       ///< MDUX-X059 (#547)
    PatientWordsNotDistinct,         ///< MDUX-X060 (#547)
    PatientBannerCovered,            ///< MDUX-X061 (#547)
    PatientBannersDiffer,            ///< MDUX-X062 (#547)
    ScreenLockCovers,                ///< MDUX-X063 (#548)
    ScreenLockMisplaced,             ///< MDUX-X064 (#548)
    UnlockWithoutKeyboardPath,       ///< MDUX-X065 (#548)
    LockWordsNotDistinct,            ///< MDUX-X066 (#548)
    OverlappingRegions,              ///< MDUX-X067 (#549)
    RegionOutsideImage,              ///< MDUX-X068 (#549)
    RegionLabelsNotDistinct,         ///< MDUX-X069 (#549)
    RegionTooSmall,                  ///< MDUX-X070 (#549)
    RoleSetMalformed,                ///< MDUX-X071 (#550)
    RoleListEmpty,                   ///< MDUX-X072 (#550)
    DuplicateRole,                   ///< MDUX-X073 (#550)
    RoleGateNotAdmitted,             ///< MDUX-X074 (#550)
    ProductRolesDiffer,              ///< MDUX-X075 (#550)
};

/// One row of the registry. `constexpr`-friendly throughout: the table is built at compile time.
struct CodeInfo {
    Code code{};
    std::string_view id;       ///< the published `MEDUI-E###` string; stable once shipped
    cli::Severity severity{};  ///< the severity this code is emitted at, unless a call site lowers it
    std::string_view summary;  ///< what the code means, one clause, for documentation and tests
    std::string_view fixHint;  ///< what an author should do; empty when there is no single fix
};

/**
 * @brief The registry, in code order.
 *
 * `std::span` over a namespace-scope `constexpr` array in the module's implementation unit
 * rather than an inline variable, so there is exactly one table however many translation units
 * import this module.
 */
[[nodiscard]] std::span<const CodeInfo> registry() noexcept;

/// The row for `code`, or `nullptr` when no row names it. Non-throwing; `info()` is the form
/// most callers want.
[[nodiscard]] const CodeInfo* tryInfo(Code code) noexcept;

/**
 * @brief The row for `code`. Every enumerator has one, which `DiagnosticsTests` asserts.
 *
 * @throws std::logic_error if no row names `code`.
 *
 * Not `noexcept`, and it does not fall back to a default row. The completeness test covers every
 * *enumerator*, but `Code` has a fixed underlying type, so `static_cast<Code>(200)` is a well-formed
 * value the test cannot reach - and returning some row for it would attach one code's severity and
 * fix hint to an unrelated failure. A registry exists so that a code means one thing; a silent
 * wrong answer is the one outcome it must not have.
 *
 * Throwing is available because this is the host-tools zone (ADR-004, ADR-005). Use `tryInfo()`
 * where a miss is an expected outcome rather than a programming error.
 */
[[nodiscard]] const CodeInfo& info(Code code);

/**
 * @brief Gets the published identifier, for example `"MEDUI-E030"`.
 *
 * Throws for an unregistered value, as `info()` does.
 */
[[nodiscard]] std::string_view id(Code code);

/**
 * @brief Gets the one-release compatibility alias, for example `"MDX-E030"`.
 *
 * Canonical output always uses `id()`.
 */
[[nodiscard]] std::string legacyId(Code code);

/**
 * @brief Numbers that were published and then retired.
 *
 * Empty today, and present from the start so that the first retirement has somewhere to go rather
 * than prompting a decision under time pressure. A retired number is never reused: a consumer that
 * pinned behaviour to `MEDUI-E017` must not silently start matching a different rule.
 */
[[nodiscard]] std::span<const std::string_view> retired() noexcept;

/**
 * @brief Builds a `cli::Diagnostic` carrying `code`'s registered identity.
 *
 * The only way to produce a diagnostic from this compiler, and deliberately so - there is no
 * overload taking a code string, so an unregistered code cannot be emitted. `message` is the
 * caller's, because only the caller knows the offending value; `fixHint` comes from the registry
 * unless the caller has something more specific to say.
 *
 * `line` and `column` are 1-based, 0 meaning "no precise position on this axis", exactly as the
 * shared envelope defines them.
 */
[[nodiscard]] cli::Diagnostic diagnose(Code code, std::string file, std::size_t line,
                                       std::size_t column, std::string message,
                                       std::string fixHint = {});

}  // namespace mdux::tools::medui
