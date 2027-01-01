// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-18
//
// MduX — mdux.medui.schema
// Role: Governed-zone compiled-screen types: what a `.medui` screen becomes once the compiler has resolved it, in the
//       form a device holds it.
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only, no Vulkan, no windowing)
// Compliance: ADR-005 Error handling and exceptions policy (Result-returning, noexcept)
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// Compliance: ADR-012 What a compiled screen emits, and which parts are committed
// Compliance: ADR-056 Right-to-left layout as a second compiled arrangement
// LLM: Read ADR-012 decision 3: generated screens static_assert validate(), so everything stays constexpr and
//      non-owning. Any owning member breaks every committed screen header at compile time.
//
// Part of MduXCore, and canonical: the emitters (#197), the compiler driver (#198) and the
// allocation-free runtime (#199) import this rather than restating its records. Two files
// describing the same artifact disagree eventually, and the disagreement surfaces as a
// byte-comparison failure nobody can localise - the Wave 2 lesson, applied here before there is
// anything to re-learn it on.
//
// Header-only by design; there is no `src/medui/Schema.cpp`. Everything is `constexpr`, because
// ADR-012 decision 3 puts `static_assert(package.validate().has_value())` in the generated source:
// a malformed screen has to be a compile error on the device build, not a startup failure in a
// theatre. `mdux.ml.schema` is the model followed here. `mdux.text.schema`'s `TextPackage`
// deliberately is not - it owns `std::string` and `std::vector`, so it could not appear in a
// `static_assert` at all.
//
// ## Non-owning, and what that costs the caller
//
// Every string is a `std::string_view` and the node list is a `std::span`. The generated
// translation unit owns the storage, statically, so a `ScreenPackage` is a handful of pointers that
// costs nothing to copy and needs no lifetime management. The cost is that a host tool assembling a
// screen cannot use this type as its accumulator - it builds an owning form and takes a view of it.
// That is the same split `mdux.ml.schema` makes with `mdux-mlbake`, and it is the price of a type a
// device can hold in `.rodata`.
//
// ## The layout is locale-free; the approved package identities are not
//
// ADR-011, as amended by #203, carries `textKey` and `colorToken` as **validated names** rather than
// as glyph runs and RGBA8. The device resolves each against a governed table for the locale it is
// running - a bounded lookup, not a parse - and the per-locale glyph runs stay in the text package
// where ADR-010 put them.
//
// The screen still carries no locale-selected glyph run, so one layout serves every approved
// locale. It does carry the identity of every text package the compiler measured: locale, package
// id and canonical `package.json` digest. A changed translation therefore rewrites this small
// approval manifest, deliberately - otherwise a different, individually valid package could be
// substituted after review while every local consistency check still passed.
//
// The locale in that record is a *tag*, and `isLocaleTag()` below says what that means (#281).
// Until then the only rule was non-empty, so `en/US`, `(locale-free)` and a kilobyte of text were
// all legal approved locales - while consumers had begun deriving filenames and identifiers from
// the tag. Constraining it here rather than at each consumer makes it a compile error in the
// generated screen's own `static_assert`, which is the earliest place it can be one.
//
// The cost, stated as a cost: one rectangle serves every locale, so it must be the one that
// survives the widest approved translation. That is what #195 measures, and why the budget below
// cannot be derived from the node count.
//
// ## The colour table, and why its contents are here rather than supplied
//
// ADR-011 puts the *resolution* of `Theme.Colors.<Token>` on the device, as a bounded scan of a
// governed table - TrustSC's `THEME_COLORS` and `resolve_color_token()` are the reference, and both
// live in its governed crate. So `themeColors`, `ThemeColor` and `resolveColorToken()` are here,
// beside the package that carries the names: a consumer holding this schema holds the whole
// device-side contract, and #199 inherits a resolver rather than writing a second one.
//
// The table's *contents* are here for the same reason, and it is worth stating because the opposite
// is defensible in isolation: a palette looks like a product decision, and the theme names semantic
// analysis validates against are indeed a compiler input (#193). But the parity programme's purpose
// is that one `.medui` screen means the same thing in both projects, and it does not if a token
// renders one colour here and another there. TrustSC settles this in its governed crate; MduX
// matches it entry for entry, and a change to the palette is a change to make in both projects at
// once.
//
// ## What `validate()` checks, and what it deliberately does not
//
// It checks what a consumer is entitled to assume without looking: an identified screen, a positive
// surface, nodes with unique ids and rectangles that lie inside that surface, colour tokens the
// governed table actually defines, and a budget the index width can address.
//
// It does **not** check that the budget is large enough for what the screen draws: `budgetHolds()` in
// `mdux.medui.cost` does (ADR-068), and an emitted screen asserts it beside `validate()`. This type only carries the
// budget and the one count, `CompiledNode::glyphBound`, that cannot be derived from a payload. What it *can* say is
// that a screen with nodes and an empty budget draws nothing, and that a budget past
// `mdux::draw::maxIndexableVertices` cannot be indexed - both are refused.

module;

export module mdux.medui.schema;

import std;
import mdux.core.result;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;

// Re-exported, not merely imported. `TextInputSpec::charsetRanges` is a span of
// `mdux::font::CharsetRange`, so the type is part of this contract rather than an implementation
// detail behind it: a consumer holding a compiled screen has to be able to name what a field admits,
// and the generated translation unit that owns the storage has to be able to declare the array.
export import mdux.font.schema;
export import mdux.medui.motion;

export namespace mdux::medui {

/// The `<kind>` component of `generated/<kind>/<id>/`, and the value of a package's `kind` member.
inline constexpr std::string_view packageKind = "screen";

/// The prefix every colour a node draws with must carry, and which it must carry *something* after:
/// the package holds names, never values, and `Theme.Colors.` on its own is not a name.
inline constexpr std::string_view colorTokenPrefix = "Theme.Colors.";

enum class SchemaError : std::uint8_t {
    UnsupportedSchemaVersion,     ///< the package declares a version this module does not read
    EmptyId,                      ///< the screen has no id, so no directory and no evidence entry
    NonPositiveSurface,           ///< a surface with no extent cannot contain a rectangle
    EmptyNodeId,                  ///< a node with no id cannot be named by a golden or a requirement
    DuplicateNodeId,              ///< two nodes share an id, so a golden could name either
    DegenerateBounds,             ///< a rectangle with no extent, which `DrawList` refuses to record
    BoundsOutsideSurface,         ///< a rectangle the declared surface does not contain
    MalformedColorToken,          ///< a colour that is not a `Theme.Colors.<Token>` name
    UnknownColorToken,            ///< a well-formed name the governed table does not define
    UnknownPayload,               ///< a payload this module cannot name, or one left valueless
    EmptyRequiredName,            ///< a spec field the component dictionary requires is empty
    NoStates,                     ///< a status indicator that can show nothing
    StateColorCountMismatch,      ///< per-state tints that do not pair one-to-one with the states
    StateIconCountMismatch,       ///< a device status whose symbols do not pair one-to-one with its states (#546)
    TooManyDeviceStates,          ///< a device status with more states than `maxDeviceStates`
    IndistinctDeviceStates,       ///< two states of a device status name the same word or draw the same symbol
    DeviceSymbolDoesNotFit,       ///< a state's symbol, or the word beside it, does not fit the node
    PatientBannerInconsistent,    ///< a banner whose fields, cells or charsets do not agree (#547)
    PatientBannerTooSmall,        ///< a banner whose columns or status word do not lie inside it, in order
    PatientBannerCovered,         ///< a node shares a pixel with a banner and is not a ground painted before it
    PatientBannerMissing,         ///< a patient-data screen carries no `PatientBanner`
    RegionListMalformed,          ///< a RegionSelector with no region, too many, or two with one ID (#549)
    RegionTooSmall,               ///< a region too small to draw its outlines in
    RegionOutsideImage,           ///< a region not wholly inside its image
    RegionsOverlap,               ///< two regions share a pixel
    LockInconsistent,             ///< a ScreenLock whose mode, gesture, hold, words and trace do not agree (#548)
    LockTooSmall,                 ///< a ScreenLock too small for its symbol, words and gesture area
    LockCovered,                  ///< a node shares a pixel with a ScreenLock, or a screen has two
    NonPositiveMaxLength,         ///< a text input that can hold no character
    EmptyBudget,                  ///< a screen with nodes whose budget can hold no primitive
    BudgetExceedsIndexWidth,      ///< more vertices than a 16-bit index can address
    EmptyApprovedLocale,          ///< a text-package approval does not name its locale
    MalformedApprovedLocale,      ///< a locale tag outside the closed subset `isLocaleTag()` admits
    EmptyApprovedPackageId,       ///< a text-package approval does not name its package
    EmptyApprovedPackageDigest,   ///< a text-package approval carries no package identity
    DuplicateApprovedLocale,      ///< two text-package approvals claim the same locale
    MissingTextPackageApproval,   ///< a text-bearing screen approves no text package
    MalformedFontSheet,           ///< the font sheet's fonts, pages or extent are inconsistent
    UnknownFontIndex,             ///< a node names a font the sheet does not hold
    EmptyApprovedImageId,         ///< an image-package approval does not name its package
    EmptyApprovedImageDigest,     ///< an image-package approval carries no package identity
    NonPositiveImageExtent,       ///< an image-package approval has no intrinsic extent
    ImageExtentMismatch,          ///< an Image node differs from its package's intrinsic extent
    TooManyApprovedImages,        ///< S1 has one immutable RGBA descriptor per screen
    DuplicateApprovedImage,       ///< two image approvals claim the same package id
    MissingImagePackageApproval,  ///< an Image names no approved image package
    UnspecifiedNamedValue,        ///< a closed-set field left at its `Unspecified` sentinel
    NamedValueOutOfRange,         ///< a closed-set field holding no enumerator of its type
    NarrowedCharsetIsEmpty,       ///< a node names a charset but carries no set, so nothing narrows
    UnnamedCharsetRanges,         ///< a node carries a charset set that no `charset:` asked for
    CharsetRangeDescending,       ///< a range ending before it begins, which admits nothing
    CharsetRangesOverlap,         ///< ranges out of order or overlapping, so the set is ambiguous
    CodePointOutOfRange,          ///< a range naming something past the last Unicode scalar value
    SurrogateCodePoint,           ///< a range admitting a lone surrogate, which is no character
    EmptyApprovedThemeId,         ///< a theme approval does not name its package
    MalformedApprovedThemeId,     ///< a theme id outside the slug grammar `isThemeId()` admits
    EmptyApprovedThemeDigest,     ///< a theme approval carries no package identity
    DuplicateApprovedTheme,       ///< two theme approvals claim the same id
    TooManyApprovedThemes,        ///< more themes than the closed selector set `maxApprovedThemes` admits
    EmptyIcon,                    ///< an Icon carries no geometry, so it would draw nothing
    IconTooLarge,                 ///< an Icon past `maxIconExtent` or `maxIconRects`
    IconGeometryOutsideNode,      ///< an Icon rectangle is empty or reaches outside its node
    MissingIconPackageApproval,   ///< an Icon on a screen that approves no symbol package
    InvalidIconApproval,          ///< an unnamed, undigested or duplicated symbol-package approval
    TooManyApprovedIconPackages,  ///< more than `maxApprovedIconPackages`
    ChoiceKeyCount,               ///< a choice control with a number of keys its kind does not take
    DuplicateChoiceKey,           ///< a choice control naming one key twice
    ChoiceCellTooSmall,           ///< an option too small to hold its mark and a label
    RangeInconsistent,            ///< a range whose bounds and step do not make a grid
    RangePatternMalformed,        ///< a range's rendering does not hold its values and a unit
    RangeTooSmall,                ///< a range control too small for its readout, or for one pixel per grid step
    SelectionOptionCount,         ///< a selection control with no option, or more than it may carry
    SelectionRowsInconsistent,    ///< visible rows out of bounds, even on a wheel, or a selection mode and limit that disagree
    SelectionTooSmall,            ///< a selection control too small for its rows and buttons
    SelectionPopupMisplaced,      ///< a Dropdown's list is not where its node and surface put it
    SelectionPopupCovers,         ///< a Dropdown's list would cover a critical control or a live value
    RepeatInvalid,                ///< hold-to-repeat durations outside their bounds, one without the other, or on a control that cannot repeat
    NavigationInvalid,            ///< a navigation whose target, timing or requirement do not agree
    LabelPlacementUnspecified,    ///< an IconButton states no label placement
    IconButtonTooSmall,           ///< an IconButton too small for its symbol and its label
    ButtonGroupShape,             ///< a ButtonGroup with no key, too many, or a count its columns do not divide
    ButtonGroupKeyTooSmall,       ///< a ButtonGroup key smaller than a control's least extent
    DialogInconsistent,           ///< a dialog whose kind, answers, keys and requirement do not agree
    DialogTooSmall,               ///< a dialog too small for its title, its content and its answers
    CardTooSmall,                 ///< a card too small for its title band and any content (#532)
    PagedInconsistent,            ///< a Tabs or Pager whose kind, keys, page count and source do not agree
    PagedTooSmall,                ///< a Tabs or Pager too small for its strip and any content
    PageGuardInconsistent,        ///< a node placed in a page that no Tabs or Pager has, or that may not be hidden
    MenuInconsistent,             ///< a Menu whose items, targets and rows do not agree (#534)
    MenuTooSmall,                 ///< a Menu too small for one row, or for its paging strip
    DrawerInconsistent,           ///< a Drawer with no logical edge, no source or an inconsistent transition
    ToastInconsistent,            ///< a Toast whose messages, source, queue, duration or fade do not agree (#536)
    ToastPlacement,               ///< a Toast too small, not alone, or sharing a pixel it may not (#536)
    ConfirmInconsistent,          ///< a ConfirmAction whose mode, timings and words do not agree (#540)
    ConfirmTooSmall,              ///< a ConfirmAction too small for its word and its bar or track (#540)
    AlarmInconsistent,            ///< an alarm component whose kind, rows, messages and requirement do not agree
    AlarmTooSmall,                ///< an alarm component too small for its rows
    ParameterTileTooSmall,  ///< a tile's rectangle holds no label row, value and limit column (#538)
    QuantityInconsistent,   ///< a QuantityInput whose limits, template, unit and confirmation do not agree (#541)
    QuantityTooSmall,       ///< a QuantityInput's rectangle holds no word, value and answer row (#541)
    QuantityKeypad,         ///< a QuantityInput without exactly one fitting NumericKeypad (#541)
    LimitInconsistent,      ///< a LimitEditor whose grid, rendering and unit do not agree (#542)
    LimitTooSmall,          ///< a LimitEditor's rectangle holds no two tracks, status and answer row (#542)
    SweepInconsistent,      ///< a SweepWaveform whose channels, sweep, erase bar and calibration do not agree (#543)
    SweepTooSmall,          ///< a SweepWaveform's rectangle holds no band, or its calibrated sweep does not fit (#543)
    ScalarInconsistent,           ///< an indicator's kind, range, angles or orientation do not agree
    ScalarZonesInvalid,           ///< zones out of the range, overlapping, unordered, too many or on a kind without them
    ScalarTooSmall,               ///< a node too small for the indicator or scale it holds
    ScaleTicksInvalid,            ///< committed ticks are not the ones the scale's range and steps put there
    ChartInconsistent,            ///< a chart's kind, series, categories, bounds or axis ranges do not agree
    ChartTooSmall,                ///< a node too small for its chart, or a plot that is not the node's
    ChartTicksInvalid,            ///< committed axis ticks are not the ones the axis ranges put there
    TableInconsistent,            ///< a table's columns, kinds, row bounds or cell lists do not agree
    TableTooSmall,                ///< a node too small for its header, a page of rows and its pager
    MotionInconsistent,           ///< a period, transition or duration outside its closed set (#531)
    TextAreaInconsistent,         ///< a TextArea's lines or length outside their bounds, or a mask on it
    KeyboardInconsistent,         ///< a keyboard with no target, no locale, a repeated locale or rows that do not name its keys
    KeyboardKeyTooSmall,          ///< a keyboard key smaller than a control's least extent
    KeyboardTargetNotAField,      ///< a keyboard whose target is no TextInput or TextArea of the screen
    DateTimeInconsistent,         ///< a date or time control whose format, range, step or locales disagree (#489)
    MirroredLayoutInconsistent,   ///< the right-to-left variant is not the reflection of the left-to-right one (ADR-056)
    FocusInconsistent,            ///< a focus order, initial focus or neighbour table names no node, or twice (ADR-060)
    DateTimeTooSmall,             ///< a date or time control with a cell smaller than a control's least extent (#489)
    MarkInconsistent,             ///< a mark's kind, correction, symbology, payload or grid disagree
    MarkGeometryOutsideGrid,      ///< a mark has no dark module, too many runs, or a run outside its grid
    MarkTooSmall,                 ///< a node is too small for its mark's grid and quiet zone
    RoleInconsistent,             ///< a role set, an active role or a node's role gate that the screen's own rules refuse (#550, ADR-085)
    RequiredSlotsInconsistent,    ///< a required-slot list that is not the screen's own value-reading nodes, in node order (#437, ADR-094)
};

[[nodiscard]] constexpr std::string_view describe(SchemaError error) noexcept {
    switch (error) {
        case SchemaError::NarrowedCharsetIsEmpty:
            return "a text input names a charset but carries no resolved set";
        case SchemaError::UnnamedCharsetRanges:
            return "a text input carries a resolved charset it never named";
        case SchemaError::CharsetRangeDescending:
            return "a charset range ends before it begins";
        case SchemaError::CharsetRangesOverlap:
            return "the charset ranges are not sorted and disjoint";
        case SchemaError::CodePointOutOfRange:
            return "a charset range names a value past the last Unicode scalar value";
        case SchemaError::SurrogateCodePoint:
            return "a charset range admits a surrogate, which is not a character";
        case SchemaError::UnspecifiedNamedValue:
            return "a field whose value must come from a closed set was left unspecified";
        case SchemaError::NamedValueOutOfRange:
            return "a closed-set field holds a value that is not one of its members";
        case SchemaError::UnsupportedSchemaVersion:
            return "the package declares an unsupported schemaVersion";
        case SchemaError::EmptyId:
            return "the screen has no id";
        case SchemaError::NonPositiveSurface:
            return "the surface has no extent";
        case SchemaError::EmptyNodeId:
            return "a node has no id";
        case SchemaError::DuplicateNodeId:
            return "two nodes share an id";
        case SchemaError::DegenerateBounds:
            return "a node's rectangle has no extent";
        case SchemaError::BoundsOutsideSurface:
            return "a node's rectangle leaves the declared surface";
        case SchemaError::MalformedColorToken:
            return "a colour is not a Theme.Colors.<Token> name";
        case SchemaError::UnknownColorToken:
            return "a colour names a token the governed table does not define";
        case SchemaError::UnknownPayload:
            return "a node carries a payload this module cannot name";
        case SchemaError::EmptyRequiredName:
            return "a name the component dictionary requires is empty";
        case SchemaError::NoStates:
            return "a status indicator declares no state to show";
        case SchemaError::StateColorCountMismatch:
            return "per-state colours do not pair one-to-one with the states";
        case SchemaError::StateIconCountMismatch:
            return "per-state symbols do not pair one-to-one with the states";
        case SchemaError::TooManyDeviceStates:
            return "a device status carries more states than it may";
        case SchemaError::IndistinctDeviceStates:
            return "two states of a device status name the same word or draw the same symbol";
        case SchemaError::DeviceSymbolDoesNotFit:
            return "a device status node has no room for a state's symbol and its word";
        case SchemaError::PatientBannerInconsistent:
            return "a patient banner's fields are not Name and another identifier in order, or a field's cells or charset do not suit it";
        case SchemaError::PatientBannerTooSmall:
            return "a patient banner's columns and status word do not lie in order inside it";
        case SchemaError::PatientBannerCovered:
            return "a node shares a pixel with a patient banner";
        case SchemaError::PatientBannerMissing:
            return "a screen that shows patient data has no patient banner";
        case SchemaError::RegionListMalformed:
            return "a RegionSelector declares no region, too many, or two with one ID";
        case SchemaError::RegionTooSmall:
            return "a region is too small to draw its outlines in";
        case SchemaError::RegionOutsideImage:
            return "a region does not lie wholly inside its image";
        case SchemaError::RegionsOverlap:
            return "two regions of a RegionSelector share a pixel";
        case SchemaError::LockInconsistent:
            return "a ScreenLock's mode, gesture, hold, words and requirement do not agree";
        case SchemaError::LockTooSmall:
            return "a ScreenLock is too small for its symbol, words and gesture area";
        case SchemaError::LockCovered:
            return "a node shares a pixel with a ScreenLock, or the screen has two";
        case SchemaError::NonPositiveMaxLength:
            return "a text input accepts no character";
        case SchemaError::EmptyBudget:
            return "the screen has nodes and a budget that can hold no primitive";
        case SchemaError::BudgetExceedsIndexWidth:
            return "the vertex budget exceeds what a 16-bit index can address";
        case SchemaError::EmptyApprovedLocale:
            return "an approved text package does not name its locale";
        case SchemaError::MalformedApprovedLocale:
            return "an approved locale is not a well-formed language tag";
        case SchemaError::EmptyApprovedPackageId:
            return "an approved text package does not name its package id";
        case SchemaError::EmptyApprovedPackageDigest:
            return "an approved text package does not carry its package digest";
        case SchemaError::DuplicateApprovedLocale:
            return "two approved text packages claim the same locale";
        case SchemaError::MalformedFontSheet:
            return "the font sheet is not a contiguous stack of distinct fonts within the page bounds";
        case SchemaError::UnknownFontIndex:
            return "a node names a font index the screen's font sheet does not hold";
        case SchemaError::MissingTextPackageApproval:
            return "a text-bearing screen approves no text package";
        case SchemaError::EmptyApprovedImageId:
            return "an approved image package does not name its package id";
        case SchemaError::EmptyApprovedImageDigest:
            return "an approved image package does not carry its package digest";
        case SchemaError::NonPositiveImageExtent:
            return "an approved image package has no intrinsic extent";
        case SchemaError::ImageExtentMismatch:
            return "an Image node differs from its approved package's intrinsic extent";
        case SchemaError::TooManyApprovedImages:
            return "S1 supports at most one approved image package per screen";
        case SchemaError::DuplicateApprovedImage:
            return "two approved image packages claim the same package id";
        case SchemaError::MissingImagePackageApproval:
            return "an Image names no approved image package";
        case SchemaError::EmptyApprovedThemeId:
            return "an approved theme does not name its package id";
        case SchemaError::MalformedApprovedThemeId:
            return "an approved theme id is not a lowercase slug";
        case SchemaError::EmptyApprovedThemeDigest:
            return "an approved theme does not carry its package digest";
        case SchemaError::DuplicateApprovedTheme:
            return "two approved themes claim the same id";
        case SchemaError::EmptyIcon:
            return "an Icon carries no geometry";
        case SchemaError::IconTooLarge:
            return "an Icon exceeds the largest symbol extent or rectangle count";
        case SchemaError::IconGeometryOutsideNode:
            return "an Icon rectangle is empty or reaches outside its node";
        case SchemaError::MissingIconPackageApproval:
            return "an Icon is on a screen that approves no symbol package";
        case SchemaError::InvalidIconApproval:
            return "a symbol package approval is unnamed, carries no digest or is duplicated";
        case SchemaError::TooManyApprovedIconPackages:
            return "the screen approves more symbol packages than are admitted";
        case SchemaError::TooManyApprovedThemes:
            return "the screen approves more themes than the closed selector admits";
        case SchemaError::ChoiceKeyCount:
            return "a choice control carries a number of keys its kind does not take";
        case SchemaError::DuplicateChoiceKey:
            return "a choice control names one key twice";
        case SchemaError::ChoiceCellTooSmall:
            return "an option of a choice control is too small for its mark and a label";
        case SchemaError::RangeInconsistent:
            return "a range's minimum, maximum and step do not make a grid";
        case SchemaError::RangePatternMalformed:
            return "a range's rendering does not hold every value it admits, followed by its unit";
        case SchemaError::RangeTooSmall:
            return "a range control is too small for its readout and one pixel per grid step";
        case SchemaError::SelectionOptionCount:
            return "a selection control carries a number of options it does not take";
        case SchemaError::SelectionRowsInconsistent:
            return "a selection control's visible rows, selection mode and limit are inconsistent";
        case SchemaError::SelectionTooSmall:
            return "a selection control is too small for its rows and buttons";
        case SchemaError::SelectionPopupMisplaced:
            return "a Dropdown's list is not where its node and surface put it";
        case SchemaError::SelectionPopupCovers:
            return "a Dropdown's list would cover a critical control or a live value";
        case SchemaError::RepeatInvalid:
            return "hold-to-repeat durations are outside their bounds or on a control that cannot repeat";
        case SchemaError::NavigationInvalid:
            return "a control's navigation names its target, timing or requirement inconsistently";
        case SchemaError::LabelPlacementUnspecified:
            return "an IconButton states no label placement";
        case SchemaError::IconButtonTooSmall:
            return "an IconButton is too small for its symbol and its label";
        case SchemaError::ButtonGroupShape:
            return "a ButtonGroup has no key, too many, or a count its columns do not divide";
        case SchemaError::TextAreaInconsistent:
            return "a TextArea's lines or length are outside their bounds, or it declares a mask";
        case SchemaError::KeyboardInconsistent:
            return "a keyboard has no target or locale, repeats a locale, or its rows do not name its keys";
        case SchemaError::KeyboardKeyTooSmall:
            return "a keyboard key is smaller than a control's least extent";
        case SchemaError::KeyboardTargetNotAField:
            return "a keyboard's target is no TextInput or TextArea of the screen";
        case SchemaError::FocusInconsistent:
            return "the focus order, initial focus or neighbour table is inconsistent";
        case SchemaError::MirroredLayoutInconsistent:
            return "the right-to-left variant is not the reflection of the left-to-right layout under the never-mirror rule";
        case SchemaError::DateTimeInconsistent:
            return "a date or time control's format, range, step or locale list is inconsistent";
        case SchemaError::DateTimeTooSmall:
            return "a date or time control has a cell smaller than a control's least extent";
        case SchemaError::DialogInconsistent:
            return "a dialog's kind, answers, keys and requirement do not agree";
        case SchemaError::DialogTooSmall:
            return "a dialog is too small for its title, its content and its answers";
        case SchemaError::CardTooSmall:
            return "a card is too small for its title band and any content";
        case SchemaError::PagedInconsistent:
            return "a Tabs or Pager's kind, keys, page count and source do not agree";
        case SchemaError::PagedTooSmall:
            return "a Tabs or Pager is too small for its strip and any content";
        case SchemaError::PageGuardInconsistent:
            return "a node is in a page no Tabs or Pager has, or one that may not be hidden";
        case SchemaError::MenuInconsistent:
            return "a Menu's items, targets and rows do not agree";
        case SchemaError::MenuTooSmall:
            return "a Menu is too small for one row, or for its paging strip";
        case SchemaError::DrawerInconsistent:
            return "a Drawer's edge, source and transition are not consistent";
        case SchemaError::ToastInconsistent:
            return "a Toast's messages, source, queue, duration and fade do not agree";
        case SchemaError::ToastPlacement:
            return "a Toast is too small, is not the screen's only one, or covers or is covered by a node it may not be";
        case SchemaError::ConfirmInconsistent:
            return "a ConfirmAction's mode, hold, timeout and words do not agree";
        case SchemaError::ConfirmTooSmall:
            return "a ConfirmAction is too small for its word and its bar or track";
        case SchemaError::AlarmInconsistent:
            return "an alarm component's kind, rows, messages and requirement do not agree";
        case SchemaError::AlarmTooSmall:
            return "an alarm component is too small for its rows";
        case SchemaError::ParameterTileTooSmall:
            return "a ParameterTile is too small for its arrangement";
        case SchemaError::QuantityInconsistent:
            return "a QuantityInput's limits, template, unit and confirmation do not agree";
        case SchemaError::QuantityTooSmall:
            return "a QuantityInput is too small for its word, value and answers";
        case SchemaError::QuantityKeypad:
            return "a QuantityInput needs exactly one NumericKeypad offering the keys its template takes";
        case SchemaError::LimitInconsistent:
            return "a LimitEditor's grid, rendering and unit do not agree";
        case SchemaError::LimitTooSmall:
            return "a LimitEditor is too small for its two tracks, status row and answers";
        case SchemaError::SweepInconsistent:
            return "a SweepWaveform's channels, sweep, erase bar and calibration do not agree";
        case SchemaError::SweepTooSmall:
            return "a SweepWaveform is too small for its channel bands, or its calibrated sweep does not fit";
        case SchemaError::ButtonGroupKeyTooSmall:
            return "a ButtonGroup key is smaller than a control's least extent";
        case SchemaError::ScalarInconsistent:
            return "a scalar indicator's kind, range, angles or orientation are inconsistent";
        case SchemaError::ScalarZonesInvalid:
            return "zones leave the range, overlap, are out of order or too many, or the kind takes none";
        case SchemaError::ScalarTooSmall:
            return "a node is too small for the indicator or scale it holds";
        case SchemaError::ChartInconsistent:
            return "a chart's series, categories, point bound or axis ranges are inconsistent";
        case SchemaError::ChartTooSmall:
            return "a node is too small for the chart it holds, or its plot is not the node's";
        case SchemaError::ChartTicksInvalid:
            return "committed axis ticks are not those the chart's ranges put there";
        case SchemaError::TableInconsistent:
            return "a table's columns, cell kinds, row bounds or word lists do not agree";
        case SchemaError::MotionInconsistent:
            return "a motion period, transition or duration is outside its closed set";
        case SchemaError::TableTooSmall:
            return "a node is too small for its table's header, page of rows and pager";
        case SchemaError::MarkInconsistent:
            return "a mark's kind, correction level, symbology, payload or module grid do not agree";
        case SchemaError::MarkGeometryOutsideGrid:
            return "a mark has no dark module, too many runs, or a run outside its grid";
        case SchemaError::MarkTooSmall:
            return "a node is too small for its mark's grid and quiet zone at the recorded module size";
        case SchemaError::RoleInconsistent:
            return "a role set, an active role or a node's role gate disagree with the screen's own rules";
        case SchemaError::RequiredSlotsInconsistent:
            return "the required-slot list is not the screen's value-reading nodes, each once, in node order";
        case SchemaError::ScaleTicksInvalid:
            return "a scale's committed ticks are not the ones its range and steps put there";
    }
    return "unknown schema error";
}

/**
 * @brief One entry of the governed token to RGBA table: a name a screen may carry, and its colour.
 *
 * The device side of ADR-011's boundary. A compiled screen carries `Theme.Colors.<Token>` as a
 * *name*, and the runtime turns it into a colour by scanning this table - a bounded scan over fixed
 * data, which is neither parsing nor unbounded work, and therefore not what the compile boundary
 * exists to keep off a device.
 *
 * **sRGB-encoded RGBA, straight alpha, in 0..1** (ADR-032, #432), and `float` rather than the
 * `ColorRgba8` a vertex carries. "sRGB-encoded" is the encoding of the number, which is the same
 * thing as saying the value is the display-referred code value: `quantise()` scales it to a byte,
 * the offscreen target is `R8G8B8A8_UNORM` and writes that byte unchanged, and a display that takes
 * those bytes as sRGB shows the colour the number names. This module said "linear" until #432; it
 * was wrong for every consumer in the tree, and every contrast ratio the verifier computes
 * (`mdux::verify::contrastRatio()`) already linearises these values as sRGB. Float rather than bytes
 * is a parity decision: TrustSC's `THEME_COLORS` is `&[(&str, [f32; 4])]` and its
 * `resolve_color_token()` returns `Option<[f32; 4]>`. Converting to the `R8G8B8A8_UNORM` form
 * `mdux.draw` records is the adapter's step, and is deliberately not folded in here - a table that
 * stored bytes would have chosen a rounding rule that the two projects could then disagree about
 * silently.
 */
struct ThemeColor {
    std::string_view     token;    ///< the full name, e.g. `Theme.Colors.ScoreDigits`
    std::array<float, 4> value{};  ///< sRGB-encoded RGBA (ADR-032), straight alpha, each channel in 0..1

    [[nodiscard]] constexpr bool operator==(const ThemeColor&) const noexcept = default;
};

enum class ThemeError : std::uint8_t {
    MalformedToken,  ///< the name is not of the form `Theme.Colors.<Token>`
    UnknownToken,    ///< well-formed, but the governed table does not define it
};

[[nodiscard]] constexpr std::string_view describe(ThemeError error) noexcept {
    switch (error) {
        case ThemeError::MalformedToken:
            return "the colour is not a Theme.Colors.<Token> name";
        case ThemeError::UnknownToken:
            return "the governed colour table does not define this token";
    }
    return "unknown theme error";
}

/**
 * @brief The governed token to RGBA table: the single approved source of truth for what a name
 *        renders as.
 *
 * Entry for entry TrustSC's `THEME_COLORS` (its ADR-014) as far as the eight names it shared went,
 * and no longer value for value: #432 changed `ScoreDigits` and `Fault` and added `Background` and
 * `Text` (the ten tokens MedUI DEC-013 names), because the original values drew text at 1.5:1 to
 * 3.5:1 against the grounds the example screens put it on. TrustSC's maintainers agreed that MduX is
 * the reference where the contract is silent on values, and TrustSC keeps its own colours until it
 * adopts these; the two projects therefore differ on those four entries on purpose, and a screen
 * means the same *token* in both while showing a different colour. The values are an engineering
 * proposal, **not clinically validated**, and the 4.5:1 text threshold they were checked against is
 * a provisional figure rather than a contract rule - see ADR-032.
 *
 * Consequently this table is **not** a product input. An earlier revision of this module left the
 * contents to the caller on the argument that a palette is a clinical decision; TrustSC settles it
 * the other way, in its governed crate, and the parity criterion decides between the two. A product
 * that needs a different palette is a change to make in both projects at once, not one to make here
 * by supplying a different span.
 */
inline constexpr std::array<ThemeColor, 10> themeColors{
    ThemeColor{.token = "Theme.Colors.TopbarBackground", .value = {0.82F, 0.84F, 0.86F, 1.0F}},
    ThemeColor{           .token = "Theme.Colors.Title", .value = {0.10F, 0.12F, 0.16F, 1.0F}},
    ThemeColor{     .token = "Theme.Colors.ScoreDigits", .value = {0.07F, 0.39F, 0.23F, 1.0F}},
    ThemeColor{         .token = "Theme.Colors.Nominal", .value = {0.13F, 0.72F, 0.42F, 1.0F}},
    ThemeColor{           .token = "Theme.Colors.Alert", .value = {0.95F, 0.65F, 0.15F, 1.0F}},
    ThemeColor{           .token = "Theme.Colors.Fault", .value = {0.80F, 0.16F, 0.14F, 1.0F}},
    ThemeColor{         .token = "Theme.Colors.Neutral", .value = {0.62F, 0.66F, 0.70F, 1.0F}},
    ThemeColor{   .token = "Theme.Colors.PrimaryAction", .value = {0.16F, 0.44F, 0.86F, 1.0F}},
    ThemeColor{      .token = "Theme.Colors.Background", .value = {0.96F, 0.97F, 0.98F, 1.0F}},
    ThemeColor{            .token = "Theme.Colors.Text", .value = {0.10F, 0.12F, 0.16F, 1.0F}}
};

/**
 * @brief Whether `token` has the shape a colour name must have.
 *
 * The prefix, then a non-empty suffix of the characters an identifier may contain - ASCII letters,
 * digits, `_` and `-` - with `.` admitted between segments, because the parser builds a dotted path
 * and a name such as `Theme.Colors.Status.Ok` is expressible. No empty segment: a trailing dot or a
 * `..` names nothing.
 *
 * Shape is not existence. A well-formed token may still be absent from the governed table, which is
 * what `resolveColorToken()` reports separately - and the distinction matters, because a malformed
 * name is an emitter defect while an absent one is a table that does not define it.
 */
[[nodiscard]] constexpr bool isColorToken(std::string_view token) noexcept {
    if (!token.starts_with(colorTokenPrefix) || token.size() == colorTokenPrefix.size()) {
        return false;
    }

    bool segmentEmpty = true;
    for (const char character : token.substr(colorTokenPrefix.size())) {
        if (character == '.') {
            if (segmentEmpty) {
                return false;
            }
            segmentEmpty = true;
            continue;
        }
        const bool admitted = (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9')
                              || character == '_' || character == '-';
        if (!admitted) {
            return false;
        }
        segmentEmpty = false;
    }
    return !segmentEmpty;
}

/**
 * @brief Resolves a name a compiled screen carries against the governed table.
 *
 * A bounded scan with a `Result` on miss - never an allocation, never a throw, as ADR-011 requires
 * and as `mdux-governed-lint` and `governed.noThrow.symbolScan` hold this module to. Linear, like
 * TrustSC's `resolve_color_token()`, over a table of ten entries.
 *
 * Two errors rather than one, which is where this parts from the sibling's `Option`: a name that is
 * not a name at all is an emitter defect, and a well-formed name the table does not define is a
 * screen compiled against a different palette. Both are misses to a caller that only asks whether
 * it got a colour, and they need different people to fix them.
 */
[[nodiscard]] constexpr mdux::core::Result<std::array<float, 4>, ThemeError> resolveColorToken(std::string_view token) noexcept {
    if (!isColorToken(token)) {
        return mdux::core::err(ThemeError::MalformedToken);
    }
    for (const ThemeColor& entry : themeColors) {
        if (entry.token == token) {
            return entry.value;
        }
    }
    return mdux::core::err(ThemeError::UnknownToken);
}

// ## Token families beyond colour (#398)
//
// Spacing, radius, stroke width and typography are the other four families a theme names. They
// differ from colour in one respect that decides where they live: a colour is *selected at run time*
// (a night mode is a different colour for the same rectangle), while each of these is a **length or a
// font**, and a length decides where a rectangle is. ADR-011 solves every rectangle at compile time,
// so a length that varied with the selected theme would need a layout per theme or a layout at run
// time - the second is forbidden and the first is a different screen. These four families are
// therefore *governed constants*, resolved by the compiler into the artifact and by nothing at run
// time, and every theme of a product shares them. A theme that differed would be a different screen
// compiled against the same name, which is exactly what the screen digest check exists to refuse.
//
// They sit beside `themeColors` for its reason: one `.medui` screen must mean the same thing in
// every consumer, and a spacing token that is 8 px in one tool and 6 px in another is a layout
// disagreement nobody can see in a diff of names.

/// The prefix of a spacing token, and the same for the other three families below.
inline constexpr std::string_view spacingTokenPrefix    = "Theme.Spacing.";
inline constexpr std::string_view radiusTokenPrefix     = "Theme.Radius.";
inline constexpr std::string_view strokeTokenPrefix     = "Theme.Stroke.";
inline constexpr std::string_view typographyTokenPrefix = "Theme.Typography.";

/// One entry of a length family: a name, and the pixels it stands for.
struct ThemeLength {
    std::string_view token;   ///< the full name, e.g. `Theme.Spacing.Medium`
    std::int32_t     pixels;  ///< a whole number of surface pixels, never negative

    [[nodiscard]] constexpr bool operator==(const ThemeLength&) const noexcept = default;
};

/// The weights a font package may supply. Closed: a weight the baker cannot produce is not a role.
enum class FontWeight : std::uint8_t {
    Regular,
    Bold,
};

[[nodiscard]] constexpr std::string_view name(FontWeight weight) noexcept {
    switch (weight) {
        case FontWeight::Regular:
            return "Regular";
        case FontWeight::Bold:
            return "Bold";
    }
    return "unknown";
}

/**
 * @brief One typography role: which baked font package, at what pixel size and weight.
 *
 * `fontPackage` is a font package *id*, resolved against the packages a screen approves. A role is
 * satisfiable only when the product ships a package of that id at that size and weight, which is
 * what the font baker's several-sizes work (F2, #388) delivers; until then the table lists the one
 * role the committed `dejavu-ui` package can supply, rather than names the build could not honour.
 */
struct ThemeTypography {
    std::string_view token;        ///< the full name, e.g. `Theme.Typography.Body`
    std::string_view fontPackage;  ///< the font package id the role draws with
    std::int32_t     pixelSize;    ///< the pixel size the package was baked at
    FontWeight       weight;       ///< the weight the package supplies

    [[nodiscard]] constexpr bool operator==(const ThemeTypography&) const noexcept = default;
};

// The step names of the three families below are MEDUI-DEC-013's; the values are MduX's own (#648).

/// Spacing between and around components, in surface pixels.
inline constexpr std::array<ThemeLength, 6> themeSpacing{
    ThemeLength{  .token = "Theme.Spacing.None",  .pixels = 0},
    ThemeLength{.token = "Theme.Spacing.XSmall",  .pixels = 2},
    ThemeLength{ .token = "Theme.Spacing.Small",  .pixels = 4},
    ThemeLength{.token = "Theme.Spacing.Medium",  .pixels = 8},
    ThemeLength{ .token = "Theme.Spacing.Large", .pixels = 16},
    ThemeLength{.token = "Theme.Spacing.XLarge", .pixels = 32}
};

/// Corner radius of a rounded rectangle (A3, #397), in surface pixels.
inline constexpr std::array<ThemeLength, 4> themeRadius{
    ThemeLength{  .token = "Theme.Radius.None",  .pixels = 0},
    ThemeLength{ .token = "Theme.Radius.Small",  .pixels = 2},
    ThemeLength{.token = "Theme.Radius.Medium",  .pixels = 6},
    ThemeLength{ .token = "Theme.Radius.Large", .pixels = 12}
};

/// Stroke width of a border or line (A3, #397), in surface pixels.
inline constexpr std::array<ThemeLength, 4> themeStroke{
    ThemeLength{  .token = "Theme.Stroke.None", .pixels = 0},
    ThemeLength{  .token = "Theme.Stroke.Thin", .pixels = 1},
    ThemeLength{.token = "Theme.Stroke.Medium", .pixels = 2},
    ThemeLength{ .token = "Theme.Stroke.Thick", .pixels = 4}
};

/// Typography roles (#452, ADR-040). `Body` is first: it is what every text draws in when it names no role, and
/// its position is the font index a compiled node carries by default.
inline constexpr std::array<ThemeTypography, 4> themeTypography{
    ThemeTypography{   .token = "Theme.Typography.Body",             .fontPackage = "dejavu-ui", .pixelSize = 16, .weight = FontWeight::Regular},
    ThemeTypography{.token = "Theme.Typography.Caption",          .fontPackage = "dejavu-ui-12", .pixelSize = 12, .weight = FontWeight::Regular},
    ThemeTypography{.token = "Theme.Typography.Heading",     .fontPackage = "dejavu-ui-bold-24", .pixelSize = 24,    .weight = FontWeight::Bold},
    ThemeTypography{  .token = "Theme.Typography.Value", .fontPackage = "dejavu-digits-bold-40", .pixelSize = 40,    .weight = FontWeight::Bold}
};

enum class LengthTokenError : std::uint8_t {
    NotThisFamily,  ///< the name does not start with the family's prefix
    UnknownToken,   ///< well-formed, but the family's table does not define it
};

namespace detail {

template <std::size_t Count>
[[nodiscard]] constexpr mdux::core::Result<std::int32_t, LengthTokenError>
resolveLength(const std::array<ThemeLength, Count>& table, std::string_view prefix, std::string_view token) noexcept {
    if (!token.starts_with(prefix) || token.size() == prefix.size()) {
        return mdux::core::err(LengthTokenError::NotThisFamily);
    }
    for (const ThemeLength& entry : table) {
        if (entry.token == token) {
            return entry.pixels;
        }
    }
    return mdux::core::err(LengthTokenError::UnknownToken);
}

}  // namespace detail

/// Resolves a `Theme.Spacing.<Token>` name to pixels. A bounded scan, as `resolveColorToken()` is.
[[nodiscard]] constexpr mdux::core::Result<std::int32_t, LengthTokenError> resolveSpacingToken(std::string_view token) noexcept {
    return detail::resolveLength(themeSpacing, spacingTokenPrefix, token);
}

/// Resolves a `Theme.Radius.<Token>` name to pixels.
[[nodiscard]] constexpr mdux::core::Result<std::int32_t, LengthTokenError> resolveRadiusToken(std::string_view token) noexcept {
    return detail::resolveLength(themeRadius, radiusTokenPrefix, token);
}

/// Resolves a `Theme.Stroke.<Token>` name to pixels.
[[nodiscard]] constexpr mdux::core::Result<std::int32_t, LengthTokenError> resolveStrokeToken(std::string_view token) noexcept {
    return detail::resolveLength(themeStroke, strokeTokenPrefix, token);
}

/// Resolves a `Theme.Typography.<Role>` name to its role, or nullptr when the table has none.
[[nodiscard]] constexpr const ThemeTypography* findTypographyRole(std::string_view token) noexcept {
    for (const ThemeTypography& entry : themeTypography) {
        if (entry.token == token) {
            return &entry;
        }
    }
    return nullptr;
}

/**
 * @brief A channel of the governed table as the byte an `R8G8B8A8_UNORM` target carries.
 *
 * Quantisation and nothing else: the governed table stores sRGB-encoded RGBA (ADR-032), a vertex
 * colour is read by the shader as a plain 0..1 UNORM value, so the byte is the encoded value scaled.
 * No transfer function is applied here or in the shader, and none must be applied by the surface
 * the frame is presented to: the table is already display-referred, so a presented image has to be a
 * UNORM format (or an `_SRGB` view that is *not* asked to encode), and applying one anywhere else is
 * how a colour ends up encoded twice - which is what the windowed example did until #432.
 *
 * The multiply and the add are separate statements so that neither the rounding nor the result
 * depends on whether the compiler fuses them. `mdux_enforce_fp_determinism(MduXCore)` already turns
 * contraction off for this target, and this is the belt to that pair of braces: a frame that is
 * byte-compared across toolchains cannot afford a last-bit difference in a colour.
 *
 * Exported rather than kept private to the runtime, and that move is #252's rather than tidiness.
 * The runtime turns a token into the bytes a frame carries; the verifier compares those bytes back
 * against the same token. Two copies of this arithmetic would agree until the day one of them
 * rounded differently, and the failure would read as a rendering defect rather than as the drift it
 * was.
 *
 * **NaN is mapped to zero rather than clamped.** A NaN compares false against every bound, so the
 * two clamps below would both let it through and the conversion to `std::uint8_t` would be undefined
 * - which is a poor way for a governed function to answer a question. `!(channel >= 0.0F)` is the
 * one test that catches it and negatives together. Zero because a channel this function cannot
 * interpret contributes nothing, and because the alternative is an error path on a function whose
 * only production input is a `constexpr` table of literals: the value is unreachable through
 * `resolveColorToken()`, and being total costs one comparison.
 */
[[nodiscard]] constexpr std::uint8_t quantise(float channel) noexcept {
    if (!(channel >= 0.0F)) {
        return 0;
    }
    const float clamped = channel > 1.0F ? 1.0F : channel;
    const float scaled  = clamped * 255.0F;
    const float rounded = scaled + 0.5F;
    return static_cast<std::uint8_t>(rounded);
}

/// The governed table's sRGB-encoded RGBA as the quantised colour a frame actually shows.
[[nodiscard]] constexpr mdux::core::ColorRgba8 quantise(const std::array<float, 4>& encoded) noexcept {
    return mdux::core::ColorRgba8{.r = quantise(encoded[0]), .g = quantise(encoded[1]), .b = quantise(encoded[2]), .a = quantise(encoded[3])};
}

/**
 * @brief The linear-light value of each of the 256 sRGB code values (#432, ADR-032).
 *
 * Entry `i` is `c / 12.92` for `c = i / 255` up to 0.04045 and `((c + 0.055) / 1.055)^2.4` above it,
 * the curve MEDUI-DEC-016 L01 states. Written out as literals because that curve needs `pow()`, which
 * is neither `constexpr` nor reproducible bit for bit across the libms four toolchains bring, and a
 * ratio taken from this table decides which bytes a byte-compared frame carries. `medui_spec` holds
 * every entry to the formula.
 */
// clang-format off
inline constexpr std::array<double, 256> srgbLinear{
    0.0, 0.0003035269835488375, 0.000607053967097675, 0.0009105809506465125,
    0.00121410793419535, 0.0015176349177441874, 0.001821161901293025, 0.0021246888848418626,
    0.0024282158683907, 0.0027317428519395373, 0.003035269835488375, 0.003346535763899161,
    0.003676507324047436, 0.004024717018496307, 0.004391442037410293, 0.004776953480693729,
    0.005181516702338386, 0.005605391624202723, 0.006048833022857054, 0.006512090792594475,
    0.006995410187265387, 0.007499032043226175, 0.008023192985384994, 0.008568125618069307,
    0.009134058702220787, 0.00972121732023785, 0.010329823029626936, 0.010960094006488246,
    0.011612245179743885, 0.012286488356915872, 0.012983032342173012, 0.013702083047289686,
    0.014443843596092545, 0.01520851442291271, 0.01599629336550963, 0.016807375752887384,
    0.017641954488384078, 0.018500220128379697, 0.019382360956935723, 0.0202885630566524,
    0.021219010376003555, 0.02217388479338738, 0.02315336617811041, 0.024157632448504756,
    0.02518685962736163, 0.026241221894849898, 0.027320891639074894, 0.028426039504420793,
    0.0295568344378088, 0.030713443732993635, 0.03189603307301153, 0.033104766570885055,
    0.03433980680868217, 0.03560131487502034, 0.03688945040110004, 0.0382043715953465,
    0.03954623527673284, 0.04091519690685319, 0.042311410620809675, 0.043735029256973465,
    0.04518620438567554, 0.046665086336880095, 0.04817182422688942, 0.04970656598412723,
    0.05126945837404324, 0.052860647023180246, 0.05448027644244237, 0.05612849004960009,
    0.05780543019106723, 0.0595112381629812, 0.06124605423161761, 0.06301001765316767,
    0.06480326669290577, 0.06662593864377289, 0.06847816984440017, 0.07036009569659588,
    0.07227185068231748, 0.07421356838014963, 0.07618538148130785, 0.07818742180518633,
    0.08021982031446832, 0.0822827071298148, 0.08437621154414882, 0.08650046203654976,
    0.08865558628577294, 0.09084171118340768, 0.09305896284668745, 0.0953074666309647,
    0.09758734714186246, 0.09989872824711389, 0.10224173308810132, 0.10461648409110419,
    0.10702310297826761, 0.10946171077829933, 0.1119324278369056, 0.11443537382697373,
    0.11697066775851084, 0.11953842798834562, 0.12213877222960187, 0.12477181756095049,
    0.12743768043564743, 0.1301364766903643, 0.13286832155381798, 0.13563332965520566,
    0.13843161503245183, 0.14126329114027164, 0.14412847085805777, 0.14702726649759498,
    0.14995978981060856, 0.15292615199615017, 0.1559264637078274, 0.1589608350608804,
    0.162029375639111, 0.1651321945016676, 0.16826940018969075, 0.1714411007328226,
    0.17464740365558504, 0.17788841598362912, 0.18116424424986022, 0.184474994500441,
    0.18782077230067787, 0.19120168274079138, 0.1946178304415758, 0.19806931955994886,
    0.20155625379439707, 0.20507873639031693, 0.20863687014525575, 0.21223075741405523,
    0.21586050011389926, 0.2195261997292692, 0.2232279573168085, 0.22696587351009836,
    0.23074004852434915, 0.23455058216100522, 0.238397573812271, 0.24228112246555486,
    0.24620132670783548, 0.25015828472995344, 0.25415209433082675, 0.2581828529215958,
    0.26225065752969623, 0.26635560480286247, 0.2704977910130658, 0.27467731206038465,
    0.2788942634768104, 0.2831487404299921, 0.2874408377269175, 0.29177064981753587,
    0.2961382707983211, 0.3005437944157765, 0.3049873140698863, 0.30946892281750854,
    0.31398871337571754, 0.31854677812509186, 0.32314320911295075, 0.3277780980565422,
    0.33245153634617935, 0.33716361504833037, 0.3419144249086609, 0.3467040563550296,
    0.35153259950043936, 0.3564001441459435, 0.3613067797835095, 0.3662525955988395,
    0.3712376804741491, 0.3762621229909065, 0.38132601143253014, 0.386429433787049,
    0.39157247774972326, 0.39675523072562685, 0.4019777798321958, 0.4072402119017367,
    0.41254261348390375, 0.4178850708481375, 0.4232676699860717, 0.4286904966139066,
    0.43415363617474895, 0.4396571738409188, 0.44520119451622786, 0.45078578283822346,
    0.45641102318040466, 0.4620769996544071, 0.467783796112159, 0.47353149614800955,
    0.4793201831008268, 0.4851499400560704, 0.4910208498478356, 0.4969329950608704,
    0.5028864580325687, 0.5088813208549338, 0.5149176653765214, 0.5209955732043543,
    0.5271151257058131, 0.5332764040105052, 0.5394794890121072, 0.5457244613701866,
    0.5520114015120001, 0.5583403896342679, 0.5647115057049292, 0.5711248294648731,
    0.5775804404296506, 0.5840784178911641, 0.5906188409193369, 0.5972017883637634,
    0.6038273388553378, 0.6104955708078648, 0.6172065624196511, 0.6239603916750761,
    0.6307571363461468, 0.6375968739940326, 0.6444796819705821, 0.6514056374198242,
    0.6583748172794485, 0.665387298282272, 0.6724431569576875, 0.6795424696330938,
    0.6866853124353135, 0.6938717612919899, 0.7011018919329731, 0.7083757798916868,
    0.7156935005064807, 0.7230551289219693, 0.7304607400903537, 0.7379104087727308,
    0.7454042095403874, 0.7529422167760779, 0.7605245046752924, 0.768151147247507,
    0.7758222183174236, 0.7835377915261935, 0.7912979403326302, 0.799102738014409,
    0.8069522576692516, 0.8148465722161012, 0.8227857543962835, 0.8307698767746546,
    0.83879901174074, 0.846873231509858, 0.8549926081242338, 0.8631572134541023,
    0.8713671191987972, 0.8796223968878317, 0.8879231178819663, 0.8962693533742664,
    0.9046611743911496, 0.9130986517934192, 0.9215818562772946, 0.9301108583754237,
    0.938685728457888, 0.9473065367331999, 0.9559733532492861, 0.9646862478944651,
    0.9734452903984125, 0.9822505503331171, 0.9911020971138298, 1.0
};
// clang-format on

/**
 * @brief The relative-luminance contrast ratio of two opaque sRGB-encoded colours, from 1 to 21
 *        (#432, ADR-032).
 *
 * Luminance is `0.2126 R + 0.7152 G + 0.0722 B` over the `srgbLinear` channels and the ratio is
 * `(lighter + 0.05) / (darker + 0.05)`. Alpha is ignored; a caller with a translucent colour
 * composites it first. The one arithmetic the pairing of a word with its face, the choice of a
 * `TextInput`'s field and `mdux::verify::contrastRatio()` are all computed with, so a pair the
 * runtime accepts at a threshold is a pair the verifier measures at or above it.
 */
[[nodiscard]] constexpr double inkContrast(mdux::core::ColorRgba8 a, mdux::core::ColorRgba8 b) noexcept {
    const auto luminance = [](mdux::core::ColorRgba8 colour) constexpr noexcept {
        const double red   = 0.2126 * srgbLinear[colour.r];
        const double green = 0.7152 * srgbLinear[colour.g];
        const double blue  = 0.0722 * srgbLinear[colour.b];
        return red + green + blue;
    };
    const double x = luminance(a);
    const double y = luminance(b);
    return x > y ? (x + 0.05) / (y + 0.05) : (y + 0.05) / (x + 0.05);
}

/**
 * @brief The ink a face of colour `face` carries its word in: the most contrasting of `title`,
 *        white and `background` (#432, ADR-032).
 *
 * The rule for a `Button`, a `CriticalButton` and a bound `StatusIndicator`, which are drawn as an
 * **opaque** face of their token with a word over it. With the default palette it gives `Title` on
 * `Nominal`, `Alert`, `Neutral` and `TopbarBackground` and white on `Fault` and `PrimaryAction`,
 * which are the measured pairings of #432 (6.4, 8.1, 6.8, 11.3, 5.4 and 4.7:1); there `background`
 * is a near-white that never beats white, so it is a candidate only where a theme makes it useful.
 * It is a rule over the face rather than a table of token names so a baked theme gets a legible
 * pairing from its own colours: the shipped `dark` and `high-contrast` themes have a light `Title`,
 * and a light face in them is paired with their dark `Background` instead.
 *
 * White is not a theme token (the contract has ten and none is white), so it is the one colour this
 * function introduces. The ratio is `inkContrast()`, the verifier's own arithmetic. A tie goes to
 * `title`, then white. The most contrasting candidate is not necessarily a legible one: a theme can
 * give a face none of the three reads on, which `mdux-verify-ui --min-contrast` reports.
 */
[[nodiscard]] constexpr mdux::core::ColorRgba8
inkOn(mdux::core::ColorRgba8 face, mdux::core::ColorRgba8 title, mdux::core::ColorRgba8 background) noexcept {
    constexpr mdux::core::ColorRgba8 white{.r = 255, .g = 255, .b = 255, .a = 255};

    mdux::core::ColorRgba8 best      = title;
    double                 bestRatio = inkContrast(face, title);
    if (const double candidate = inkContrast(face, white); candidate > bestRatio) {
        best      = white;
        bestRatio = candidate;
    }
    if (const double candidate = inkContrast(face, background); candidate > bestRatio) {
        best = background;
    }
    return best;
}

/**
 * @brief One node's absolute rectangle, in integer surface pixels.
 *
 * Integer throughout, as ADR-011 decision 5 requires: the solver never divides into a fraction, so
 * two toolchains cannot disagree about where a rectangle is. Signed rather than unsigned because
 * `mdux::core::Px` is signed and a mixed-signedness comparison is a defect waiting for a reviewer.
 */
struct NodeRect {
    std::int32_t x{0};
    std::int32_t y{0};
    std::int32_t width{0};
    std::int32_t height{0};

    [[nodiscard]] constexpr bool operator==(const NodeRect&) const noexcept = default;
};

/**
 * @brief What one component needs the device to know about it, one type per component.
 *
 * The dictionary is closed and each entry admits a different set of fields, so a single record with
 * every field on it would carry a `format` for a `Label` and a `stateKeys` for a `Clock`. An earlier
 * revision of this module did exactly that, and it was worse than untidy: it was **lossy**. A flat
 * node had nowhere to put a `Clock`'s format, a `NumericDisplay`'s template and source, a
 * `StatusIndicator`'s state keys and per-state tints, a `CriticalButton`'s `on_press`, or a
 * `VulkanViewport`'s stream - so a device holding the package could not have rendered four of the
 * eleven components at all.
 *
 * Every field is a **validated name**, never a resolved value, exactly as `colorToken` is. The
 * compiler has already proved each one resolves - keys against every approved locale (#193), colour
 * tokens against the governed table, named values against the tables a build supplies (#195) - so
 * the device performs bounded lookups and no parsing.
 *
 * Two of those fields are **not** names: `format` is a `ClockFormat` and `onPress` a `SystemEvent`,
 * both closed enumerations. `charset` stays a name, because a glyph set is resolved against the
 * packages a build bakes rather than against a fixed vocabulary - which is also where TrustSC
 * leaves it, so all three now agree with the sibling.
 *
 * Closing them was tried once and withdrawn (#218), and what made the second attempt work is worth
 * recording. The blocker was never this module: it was that the shared contract required unknown
 * formats and system events to fail compilation while never saying what a *known* one is. Two
 * implementations rejecting different sets both conformed. MEDUI-DEC-006 enumerates the members and
 * allocates `MEDUI-E034` for one outside the set, so this file transcribes a contract rather than
 * inventing a local rule - and the fixtures, the semantic domains and #195's budget rule moved with
 * it in the same change.
 */
// Every spec member carries a default initialiser. `-Wmissing-field-initializers` is an error in
// this tree, and the emitter (#197) writes these initialisers from a screen - a type whose optional
// fields still have to be spelled out at every site is a trap for generated code, and an empty name
// is what "absent" means for all of them anyway.
struct PanelSpec {
    std::string_view colorToken{};  ///< the Row background that produced this synthetic node

    [[nodiscard]] constexpr bool operator==(const PanelSpec&) const noexcept = default;
};

struct LabelSpec {
    std::string_view textKey{};
    std::string_view colorToken{};
    std::uint8_t     fontIndex{0};  ///< into the screen's font sheet; 0 is the Body font (#452)

    [[nodiscard]] constexpr bool operator==(const LabelSpec&) const noexcept = default;
};

/**
 * @brief A clock's rendering, closed by the shared contract (MEDUI-DEC-006).
 *
 * `Unspecified` is first so that a value-initialised aggregate lands on it. A C++ aggregate fills an
 * omitted member with the first enumerator, where the Rust sibling's struct literal must name every
 * field; the sentinel is what recovers the property C++ does not give for free, and
 * `validatePayload()` refuses it. Without it, an omitted `format` would silently mean `TimeSeconds`.
 *
 * The renderings are fixed by the contract, not by this implementation, which is what lets the
 * budget stage measure a clock rather than look it up.
 */
enum class ClockFormat : std::uint8_t {
    Unspecified,      ///< never valid in a compiled screen; the aggregate default
    TimeSeconds,      ///< `HH:MM:SS`
    DateTimeSeconds,  ///< `YYYY-MM-DD HH:MM:SS`
    // Local extensions (#496, ADR-051): the field order and the words are the locale's, laid out by the baker.
    Time12,           ///< hour 1-12, minute, second and the day period
    DateNumeric,      ///< day, month and year as numbers, in the locale's order
    DateAbbreviated,  ///< weekday, day, month and year, with abbreviated names
    DateFull,         ///< weekday, day, month and year, with full names
};

/// Whether a format is laid out per locale rather than being one fixed rendering.
[[nodiscard]] constexpr bool localeResolved(ClockFormat format) noexcept {
    return format == ClockFormat::Time12 || format == ClockFormat::DateNumeric || format == ClockFormat::DateAbbreviated || format == ClockFormat::DateFull;
}

/// The id under which a text package carries the layout of a locale-resolved format; empty for any other.
[[nodiscard]] constexpr std::string_view clockMessageId(ClockFormat format) noexcept {
    switch (format) {
        case ClockFormat::Time12:
            return "clock.Time12";
        case ClockFormat::DateNumeric:
            return "clock.DateNumeric";
        case ClockFormat::DateAbbreviated:
            return "clock.DateAbbreviated";
        case ClockFormat::DateFull:
            return "clock.DateFull";
        case ClockFormat::Unspecified:
        case ClockFormat::TimeSeconds:
        case ClockFormat::DateTimeSeconds:
            return {};
    }
    return {};
}

/// The widest rendering each format produces, which is what a text budget measures.
[[nodiscard]] constexpr std::string_view rendering(ClockFormat format) noexcept {
    switch (format) {
        case ClockFormat::TimeSeconds:
            return "HH:MM:SS";
        case ClockFormat::DateTimeSeconds:
            return "YYYY-MM-DD HH:MM:SS";
        case ClockFormat::Unspecified:
        case ClockFormat::Time12:
        case ClockFormat::DateNumeric:
        case ClockFormat::DateAbbreviated:
        case ClockFormat::DateFull:
            return {};
    }
    // Named rather than defaulted so that a new enumerator is a warning at this switch instead of a
    // silent empty rendering, and an out-of-range cast returns nothing rather than aliasing a member.
    return {};
}

struct ClockSpec {
    ClockFormat  format{ClockFormat::Unspecified};
    std::uint8_t fontIndex{0};  ///< as `LabelSpec::fontIndex`

    [[nodiscard]] constexpr bool operator==(const ClockSpec&) const noexcept = default;
};

// ===========================================================================
// Time-critical displays (#545, ADR-080)
// ===========================================================================

/// Which of the three duration displays a `DurationSpec` is. The kind says what the digits mean: a `Timer` and a
/// `Stopwatch` show time elapsed, a `Countdown` time remaining. `Unspecified` leads for `ClockFormat`'s reason.
enum class DurationKind : std::uint8_t { Unspecified, Timer, Countdown, Stopwatch };

/// The closed set `duration_format`. Each member is a fixed pattern measured at build time; no other duration
/// shape exists. `Unspecified` leads for `ClockFormat`'s reason.
enum class DurationFormat : std::uint8_t { Unspecified, MinutesSeconds, HoursMinutesSeconds };

/// What a bound duration counts. The host states it with the value, and it must be the one the component's kind
/// has, so a time elapsed is never shown as a time remaining.
enum class DurationMeaning : std::uint8_t { Unspecified, Elapsed, Remaining };

/// Where a bound duration stands. The host states it with the value; there is no default. `Expired` is a
/// `Countdown`'s alone, and is exactly the countdown at zero.
enum class DurationRun : std::uint8_t { Unspecified, Running, Stopped, Expired };

/// Why a bound duration cannot be shown. Nothing is wrapped, truncated, saturated or clamped.
enum class DurationFault : std::uint8_t {
    NotADuration,        ///< the kind, format or meaning is `Unspecified` or outside its set
    MeaningMismatch,     ///< an elapsed time bound to a `Countdown`, or a remaining one to a `Timer` or `Stopwatch`
    UnknownState,        ///< the run state is not a member of its set, `Unspecified` included
    StateNotApplicable,  ///< `Expired` on a display that counts up
    Negative,            ///< a duration below zero
    ExpiryMismatch,      ///< a `Countdown` at zero that is not `Expired`, or `Expired` with time remaining
    Overflow,            ///< more than the format can show
};

[[nodiscard]] constexpr std::string_view toWire(DurationFormat format) noexcept {
    switch (format) {
        case DurationFormat::MinutesSeconds:
            return "MinutesSeconds";
        case DurationFormat::HoursMinutesSeconds:
            return "HoursMinutesSeconds";
        case DurationFormat::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DurationFormat> durationFormatFromWire(std::string_view wire) noexcept {
    for (const DurationFormat format : {DurationFormat::MinutesSeconds, DurationFormat::HoursMinutesSeconds}) {
        if (wire == toWire(format)) {
            return format;
        }
    }
    return std::nullopt;
}

/// The component name of a kind; empty for `Unspecified`.
[[nodiscard]] constexpr std::string_view toWire(DurationKind kind) noexcept {
    switch (kind) {
        case DurationKind::Timer:
            return "Timer";
        case DurationKind::Countdown:
            return "Countdown";
        case DurationKind::Stopwatch:
            return "Stopwatch";
        case DurationKind::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DurationKind> durationKindFromWire(std::string_view wire) noexcept {
    for (const DurationKind kind : {DurationKind::Timer, DurationKind::Countdown, DurationKind::Stopwatch}) {
        if (wire == toWire(kind)) {
            return kind;
        }
    }
    return std::nullopt;
}

/// The one rendering each format has. Its `M`, `H` and `S` are digit slots, as a clock's are.
[[nodiscard]] constexpr std::string_view rendering(DurationFormat format) noexcept {
    switch (format) {
        case DurationFormat::MinutesSeconds:
            return "MM:SS";
        case DurationFormat::HoursMinutesSeconds:
            return "HH:MM:SS";
        case DurationFormat::Unspecified:
            return {};
    }
    return {};
}

/// The longest duration a format shows, in whole seconds: 99:59 or 99:59:59. Zero for `Unspecified`.
[[nodiscard]] constexpr std::int64_t maxDurationSeconds(DurationFormat format) noexcept {
    switch (format) {
        case DurationFormat::MinutesSeconds:
            return 99 * 60 + 59;
        case DurationFormat::HoursMinutesSeconds:
            return 99 * 3600 + 59 * 60 + 59;
        case DurationFormat::Unspecified:
            return 0;
    }
    return 0;
}

[[nodiscard]] constexpr DurationMeaning meaningOf(DurationKind kind) noexcept {
    switch (kind) {
        case DurationKind::Countdown:
            return DurationMeaning::Remaining;
        case DurationKind::Timer:
        case DurationKind::Stopwatch:
            return DurationMeaning::Elapsed;
        case DurationKind::Unspecified:
            return DurationMeaning::Unspecified;
    }
    return DurationMeaning::Unspecified;
}

/**
 * @brief The whole seconds a bound duration is shown as, or why it cannot be shown. The one rule: the runtime,
 * the compiler's samples and the host tools ask this.
 *
 * Time elapsed is truncated, so a second is shown once it has passed. Time remaining is rounded up, so a
 * `Countdown` shows 00:00 only when nothing remains, and that is `Expired`.
 */
[[nodiscard]] constexpr mdux::core::Result<std::int64_t, DurationFault>
durationShown(DurationKind kind, DurationFormat format, DurationMeaning meaning, DurationRun run, std::int64_t milliseconds) noexcept {
    const DurationMeaning wanted = meaningOf(kind);
    if (wanted == DurationMeaning::Unspecified || maxDurationSeconds(format) == 0 || meaning == DurationMeaning::Unspecified
        || meaning > DurationMeaning::Remaining) {
        return mdux::core::err(DurationFault::NotADuration);
    }
    if (meaning != wanted) {
        return mdux::core::err(DurationFault::MeaningMismatch);
    }
    if (run == DurationRun::Unspecified || run > DurationRun::Expired) {
        return mdux::core::err(DurationFault::UnknownState);
    }
    if (run == DurationRun::Expired && wanted != DurationMeaning::Remaining) {
        return mdux::core::err(DurationFault::StateNotApplicable);
    }
    if (milliseconds < 0) {
        return mdux::core::err(DurationFault::Negative);
    }
    if (wanted == DurationMeaning::Remaining && (milliseconds == 0) != (run == DurationRun::Expired)) {
        return mdux::core::err(DurationFault::ExpiryMismatch);
    }
    // Divided before rounding, so that the largest value cannot overflow.
    std::int64_t seconds = milliseconds / 1000;
    if (wanted == DurationMeaning::Remaining && milliseconds % 1000 != 0) {
        ++seconds;
    }
    if (seconds > maxDurationSeconds(format)) {
        return mdux::core::err(DurationFault::Overflow);
    }
    return seconds;
}

/// A `Timer`, `Countdown` or `Stopwatch`: its digits are bound by the host and it holds no clock or counter.
struct DurationSpec {
    std::string_view requirement{};
    std::string_view source{};
    std::string_view colorToken{};
    DurationKind     kind{DurationKind::Unspecified};
    DurationFormat   format{DurationFormat::Unspecified};

    [[nodiscard]] constexpr bool operator==(const DurationSpec&) const noexcept = default;
};

/// The clear margin inside a duration display, which holds the frame an expired countdown draws.
inline constexpr std::int32_t durationPadding = 3;
inline constexpr std::int32_t durationFrame   = 2;  ///< how thick that frame is

/// The side of the two marks beside the digits, from the size of the font the digits are drawn in.
[[nodiscard]] constexpr std::int32_t durationMarkSide(std::int32_t pixelSize) noexcept {
    return std::max<std::int32_t>(8, pixelSize * 3 / 4);
}

/// The cells of a duration display, left to right and never mirrored (ADR-056): which way it counts, whether it is
/// stopped or expired, and the digits. `digits` runs to the node's inner right and bottom edges.
struct DurationLayout {
    NodeRect direction{};
    NodeRect status{};
    NodeRect digits{};
};

[[nodiscard]] constexpr DurationLayout durationLayout(NodeRect bounds, std::int32_t pixelSize) noexcept {
    const std::int32_t side = durationMarkSide(pixelSize);
    const std::int32_t gap  = std::max<std::int32_t>(2, side / 4);
    const std::int32_t left = bounds.x + durationPadding;
    const std::int32_t top  = bounds.y + durationPadding;
    const std::int32_t text = left + 2 * (side + gap);
    // The marks start where the digits' ink does, which is the top of its cell.
    return {.direction = {.x = left, .y = top, .width = side, .height = side},
            .status    = {.x = left + side + gap, .y = top, .width = side, .height = side},
            .digits    = {.x = text, .y = top, .width = bounds.x + bounds.width - durationPadding - text, .height = bounds.height - 2 * durationPadding}};
}

/// How much wider than its digits a duration display must be.
[[nodiscard]] constexpr std::int32_t durationChrome(std::int32_t pixelSize) noexcept {
    const std::int32_t side = durationMarkSide(pixelSize);
    return 2 * durationPadding + 2 * (side + std::max<std::int32_t>(2, side / 4));
}

/**
 * @brief A translated line with host-bound slots (#496, ADR-051): a plural, or a sentence with values in it.
 *
 * `textKey` names a message of the locale's text package, which owns the slots and where each stands; the host
 * binds one integer per slot. Unbound, nothing is drawn: not a zero and not a first word.
 */
struct MessageSpec {
    std::string_view textKey{};
    std::string_view source{};
    std::string_view colorToken{};
    std::string_view requirement{};  ///< optional; empty when it declares none

    [[nodiscard]] constexpr bool operator==(const MessageSpec&) const noexcept = default;
};

struct ImageSpec {
    std::string_view source{};  ///< the baked image package's id, from `img("ID")`

    [[nodiscard]] constexpr bool operator==(const ImageSpec&) const noexcept = default;
};

// RegionSelector (#549, ADR-084): a baked image with a closed list of named, traced hit regions below which the
// selected region's name is written. Region coordinates are relative to the image's top-left corner and are never
// mirrored: an anatomical side is a property of the picture, not of the reading direction (ADR-056).

inline constexpr std::size_t  maxRegions          = 16;  ///< the most regions one selector may name
inline constexpr std::int32_t regionMinimumExtent = 32;  ///< the least width and height of a region: its outlines fit
inline constexpr std::int32_t regionCaptionHeight = 32;  ///< the band under the image the selected name is written in
inline constexpr std::int32_t maxRegionCoordinate = 65535;

/// One named hit region. `textKey` is the region's ID and the key of its name; the rectangle is half-open, in image
/// pixels from the image's top-left corner.
struct RegionHit {
    std::string_view textKey{};
    std::int32_t     x{0};
    std::int32_t     y{0};
    std::int32_t     width{0};
    std::int32_t     height{0};
    std::string_view requirement{};

    [[nodiscard]] constexpr bool operator==(const RegionHit&) const noexcept = default;
};

struct RegionSelectorSpec {
    std::string_view           image{};        ///< the baked image package's id, from `img("ID")`
    std::string_view           source{};       ///< the host's selected region index
    std::string_view           requirement{};  ///< the control's; each region carries its own beside it
    std::span<const RegionHit> regions{};

    [[nodiscard]] constexpr bool operator==(const RegionSelectorSpec& other) const noexcept {
        return image == other.image && source == other.source && requirement == other.requirement && std::ranges::equal(regions, other.regions);
    }
};

/// Whether `region` is a rectangle of an acceptable size at a non-negative position, small enough that no sum of
/// its members overflows. Tested before anything is added to it.
[[nodiscard]] constexpr bool regionBounded(const RegionHit& region) noexcept {
    return region.x >= 0 && region.y >= 0 && region.x <= maxRegionCoordinate && region.y <= maxRegionCoordinate
           && region.width >= regionMinimumExtent && region.height >= regionMinimumExtent && region.width <= maxRegionCoordinate
           && region.height <= maxRegionCoordinate;
}

/// Whether two bounded regions share a pixel. Half-open: regions that touch along an edge do not.
[[nodiscard]] constexpr bool regionsOverlap(const RegionHit& a, const RegionHit& b) noexcept {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

// The geometry of a selector inside its node: the image fills the node above the caption band, at one pixel a
// pixel. One answer for the runtime, the compiler's touch targets and budget, and the verifier.

[[nodiscard]] constexpr NodeRect regionImageArea(NodeRect bounds) noexcept {
    return {.x = bounds.x, .y = bounds.y, .width = bounds.width, .height = bounds.height - regionCaptionHeight};
}

[[nodiscard]] constexpr NodeRect regionCaptionArea(NodeRect bounds) noexcept {
    return {.x = bounds.x, .y = bounds.y + bounds.height - regionCaptionHeight, .width = bounds.width, .height = regionCaptionHeight};
}

/// Region `index` on the surface; empty past the end of the list.
[[nodiscard]] constexpr NodeRect regionArea(const RegionSelectorSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    if (index >= spec.regions.size()) {
        return {};
    }
    const RegionHit& region = spec.regions[index];
    return {.x = bounds.x + region.x, .y = bounds.y + region.y, .width = region.width, .height = region.height};
}

// The selection mark, inside the region: a ring of the title colour edged with the ground's, then a block of the same
// two colours at each corner. It starts clear of the band a keyboard focus or press halo covers (`regionHaloWidth`),
// so a focused region still shows whether it is the selected one.

inline constexpr std::int32_t regionHaloWidth   = 6;  ///< the ground band a focus or press mark is drawn over
inline constexpr std::int32_t regionSelectInset = 7;  ///< where the selection ring starts
inline constexpr std::int32_t regionCornerSide  = 6;  ///< a selection corner block's side

struct VulkanViewportSpec {
    std::string_view streamSource{};

    [[nodiscard]] constexpr bool operator==(const VulkanViewportSpec&) const noexcept = default;
};

struct SignalTraceSpec {
    std::string_view streamSource{};
    std::string_view colorToken{};

    [[nodiscard]] constexpr bool operator==(const SignalTraceSpec&) const noexcept = default;
};

// ## Sweep waveforms (#543, ADR-078)
//
// The geometry is governed and shared, so the runtime draws where the compiler checked and the verifier
// looks. A calibrated grid is a statement about time and amplitude, so every figure it needs is compiled:
// the square's physical side, the panel's pixel pitch, the time and the amplitude one square spans, the
// unit, and the value on the bottom grid line of each channel.

/// A `SweepWaveform`'s `grid:`. `Unspecified` is the aggregate default, so `None` is a stated choice.
enum class WaveformGrid : std::uint8_t { Unspecified, None, Calibrated };

[[nodiscard]] constexpr std::string_view toWire(WaveformGrid grid) noexcept {
    switch (grid) {
        case WaveformGrid::None:
            return "None";
        case WaveformGrid::Calibrated:
            return "Calibrated";
        case WaveformGrid::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<WaveformGrid> waveformGridFromWire(std::string_view wire) noexcept {
    for (const WaveformGrid grid : {WaveformGrid::None, WaveformGrid::Calibrated}) {
        if (toWire(grid) == wire) {
            return grid;
        }
    }
    return std::nullopt;
}

inline constexpr std::size_t   maxSweepChannels = 8;     ///< the most channels one node declares
inline constexpr std::size_t   maxSweepSamples  = 8192;  ///< the most samples one channel's ring may hold
inline constexpr std::uint32_t minSweepMs       = 1000;
inline constexpr std::uint32_t maxSweepMs       = 60000;
inline constexpr std::int32_t  minEraseBar      = 4;     ///< pixels; at most a quarter of the plot
inline constexpr std::uint32_t minSquareMm      = 1;
inline constexpr std::uint32_t maxSquareMm      = 20;
inline constexpr std::uint32_t minGridTimeMs    = 10;
inline constexpr std::uint32_t maxGridTimeMs    = 10000;
/// The largest magnitude of `grid_amplitude` and `amplitude_min` without their decimal point, and the most
/// fraction digits.
inline constexpr std::int64_t  sweepAmplitudeLimit   = 99999;
inline constexpr std::uint8_t  maxSweepFraction      = 3;
inline constexpr std::int32_t  sweepMinSquarePixels  = 4;  ///< a finer grid reads as a fill
inline constexpr std::int32_t  sweepLabelRow         = 24;  ///< a channel's label, scale caption and frozen word
inline constexpr std::int32_t  sweepBandGap          = 4;
inline constexpr std::int32_t  sweepMinPlotHeight    = 24;
inline constexpr std::int32_t  sweepMinPlotWidth     = 64;
inline constexpr std::int32_t  sweepMarkerPad        = 4;  ///< around the scale marker in its gutter
inline constexpr std::int32_t  sweepSaturationRows   = 4;  ///< how thick a clipped column is drawn at its rail
inline constexpr std::int32_t  sweepDash             = 4;  ///< the frozen outline's dash, and its gap
inline constexpr std::int32_t  sweepDashStroke       = 2;
inline constexpr std::uint8_t  sweepGridAlpha        = 72;
/// The ink of everything but the traces and their labels: the grid, the markers, the captions and the frozen word.
inline constexpr std::string_view sweepInkToken = "Theme.Colors.Title";
/// The word every approved text package of a screen holding a `SweepWaveform` carries.
inline constexpr std::string_view sweepFrozenKey = "STR-SWEEP-FROZEN";

/// A `SweepWaveform`: one band per channel, a sweep that overwrites in place behind an erase bar.
struct SweepSpec {
    std::string_view                  requirement{};
    std::span<const std::string_view> streamSources{};  ///< one per channel
    std::span<const std::string_view> labelKeys{};      ///< one per channel: the channel's name
    std::span<const std::string_view> colorTokens{};    ///< one per channel
    std::uint32_t                     sweepMs{0};       ///< the time one sweep spans
    std::int32_t                      eraseBar{0};      ///< pixels blanked ahead of the write position
    WaveformGrid                      grid{WaveformGrid::Unspecified};
    // The calibration, all zero or empty unless `grid` is `Calibrated`.
    std::uint32_t    gridTimeMs{0};     ///< the time one square spans
    std::uint32_t    squareMm{0};       ///< the physical side of one square
    std::uint32_t    pixelPitchUm{0};   ///< the panel pitch the recipe declared (ADR-049)
    std::int64_t     gridAmplitude{0};  ///< the amplitude one square spans, fixed-point
    std::int64_t     amplitudeMin{0};   ///< the value on the bottom grid line, fixed-point
    std::uint8_t     fractionDigits{0};
    std::string_view unitId{};  ///< the unit the host states its samples are in
    std::string_view unit{};    ///< its symbol, from the baked unit table

    // Written out: `std::span` has no `operator==` for a default to use.
    [[nodiscard]] constexpr bool operator==(const SweepSpec& other) const noexcept {
        return requirement == other.requirement && std::ranges::equal(streamSources, other.streamSources) && std::ranges::equal(labelKeys, other.labelKeys)
               && std::ranges::equal(colorTokens, other.colorTokens) && sweepMs == other.sweepMs && eraseBar == other.eraseBar && grid == other.grid
               && gridTimeMs == other.gridTimeMs && squareMm == other.squareMm && pixelPitchUm == other.pixelPitchUm && gridAmplitude == other.gridAmplitude
               && amplitudeMin == other.amplitudeMin && fractionDigits == other.fractionDigits && unitId == other.unitId && unit == other.unit;
    }
};

/// The side of one square in whole pixels, rounded up: the room a scale marker takes. Zero without a grid.
[[nodiscard]] constexpr std::int32_t sweepSquarePixels(const SweepSpec& spec) noexcept {
    if (spec.grid != WaveformGrid::Calibrated || spec.pixelPitchUm == 0) {
        return 0;
    }
    const std::uint64_t micrometres = std::uint64_t{spec.squareMm} * 1000U;
    return static_cast<std::int32_t>((micrometres + spec.pixelPitchUm - 1U) / spec.pixelPitchUm);
}

/// The distance of grid line `index` from its origin, in pixels, rounded half up. Calibrated only.
[[nodiscard]] constexpr std::int64_t sweepGridLine(const SweepSpec& spec, std::int64_t index) noexcept {
    const std::int64_t pitch = spec.pixelPitchUm == 0 ? 1 : static_cast<std::int64_t>(spec.pixelPitchUm);
    return (2 * index * static_cast<std::int64_t>(spec.squareMm) * 1000 + pitch) / (2 * pitch);
}

/// Where the traces of channels start, from the node's left edge: the scale marker's gutter.
[[nodiscard]] constexpr std::int32_t sweepGutter(const SweepSpec& spec) noexcept {
    const std::int32_t square = sweepSquarePixels(spec);
    return square == 0 ? 0 : square + 2 * sweepMarkerPad;
}

/// How many columns the sweep takes in a node `width` wide. With a calibrated grid it follows from the
/// calibration and not from the node: `sweepMs / gridTimeMs` squares of the declared size, plus the column
/// the sweep ends in. Without one the sweep fills the node.
[[nodiscard]] constexpr std::int64_t sweepColumns(const SweepSpec& spec, std::int32_t width) noexcept {
    if (spec.grid != WaveformGrid::Calibrated) {
        return width;
    }
    const std::uint64_t den = std::uint64_t{spec.gridTimeMs} * spec.pixelPitchUm;
    if (den == 0) {
        return 0;
    }
    return static_cast<std::int64_t>((std::uint64_t{spec.sweepMs} * spec.squareMm * 1000U + den / 2U) / den) + 1;
}

/// The column the instant `timeUs` is written in, in a plot of `columns`: its place within the sweep.
[[nodiscard]] constexpr std::int32_t sweepColumn(const SweepSpec& spec, std::int64_t columns, std::uint64_t timeUs) noexcept {
    if (columns <= 0 || spec.sweepMs == 0) {
        return 0;
    }
    const std::uint64_t within = timeUs % (std::uint64_t{spec.sweepMs} * 1000U);
    std::uint64_t       column = 0;
    if (spec.grid == WaveformGrid::Calibrated) {
        const std::uint64_t den = std::uint64_t{spec.gridTimeMs} * 1000U * spec.pixelPitchUm;
        column                  = den == 0 ? 0 : (within * spec.squareMm * 1000U + den / 2U) / den;
    } else {
        column = within * static_cast<std::uint64_t>(columns) / (std::uint64_t{spec.sweepMs} * 1000U);
    }
    return static_cast<std::int32_t>(std::min<std::uint64_t>(column, static_cast<std::uint64_t>(columns) - 1U));
}

/// The parts of one channel's band: its label, its scale caption, its frozen word and its plot.
struct SweepBand {
    NodeRect label{};
    NodeRect caption{};
    NodeRect frozen{};
    NodeRect plot{};

    [[nodiscard]] constexpr bool operator==(const SweepBand&) const noexcept = default;
};

/// Channel `channel` of a node in `bounds`: equal bands from the top, nothing mirrored (ADR-056).
[[nodiscard]] constexpr SweepBand sweepBand(const SweepSpec& spec, NodeRect node, std::size_t channel) noexcept {
    // Everything lies inside the node's one-pixel frame.
    const NodeRect bounds{.x = node.x + 1, .y = node.y + 1, .width = node.width - 2, .height = node.height - 2};
    const std::size_t channels = spec.streamSources.empty() ? 1 : spec.streamSources.size();
    const auto        height   = static_cast<std::int32_t>(bounds.height / static_cast<std::int32_t>(channels));
    const std::int32_t top     = bounds.y + height * static_cast<std::int32_t>(channel);
    const std::int32_t fifth   = bounds.width / 5;
    const std::int32_t gutter  = sweepGutter(spec);
    const std::int64_t columns = sweepColumns(spec, bounds.width);
    const std::int32_t width   = static_cast<std::int32_t>(std::clamp<std::int64_t>(columns, 0, 1 << 20));
    return {.label   = {.x = bounds.x, .y = top, .width = 2 * fifth, .height = sweepLabelRow},
            .caption = {.x = bounds.x + 2 * fifth, .y = top, .width = 2 * fifth, .height = sweepLabelRow},
            .frozen  = {.x = bounds.x + 4 * fifth, .y = top, .width = bounds.width - 4 * fifth, .height = sweepLabelRow},
            .plot    = {.x = bounds.x + gutter, .y = top + sweepLabelRow, .width = width, .height = height - sweepLabelRow - sweepBandGap}};
}

/// Whether the node holds the waveform as declared. A calibrated grid that would not fit is refused and
/// never drawn at another scale.
[[nodiscard]] constexpr bool sweepFits(const SweepSpec& spec, NodeRect bounds) noexcept {
    if (spec.streamSources.empty() || spec.streamSources.size() > maxSweepChannels) {
        return false;
    }
    const SweepBand    band   = sweepBand(spec, bounds, 0);
    const std::int32_t square = sweepSquarePixels(spec);
    if (spec.grid == WaveformGrid::Calibrated && (square < sweepMinSquarePixels || band.plot.height <= square + 2 * sweepMarkerPad)) {
        return false;
    }
    return band.plot.width >= sweepMinPlotWidth && band.plot.height >= sweepMinPlotHeight && band.plot.width <= bounds.width - 2 - sweepGutter(spec)
           && spec.eraseBar >= minEraseBar && spec.eraseBar <= band.plot.width / 4 && band.label.width > 0 && band.frozen.width > 0;
}

/// A scale caption's rendering: digit slots, then the unit. The value is what fills them.
struct SweepCaption {
    std::array<char, 24> pattern{};
    std::size_t          length{0};
    std::int64_t         value{0};

    [[nodiscard]] constexpr std::string_view view() const noexcept {
        return {pattern.data(), length};
    }
};

namespace detail {

/// Appends one character, dropping it once the pattern is full. A function rather than a lambda: MSVC 19.52 raised an
/// internal compiler error (C1001) in the backend on the capturing `constexpr` lambda this replaced (#613).
constexpr void placeCaptionCharacter(SweepCaption& caption, char character) noexcept {
    if (caption.length < caption.pattern.size()) {
        caption.pattern[caption.length++] = character;
    }
}

[[nodiscard]] constexpr SweepCaption sweepCaption(std::int64_t value, std::uint8_t fractionDigits, std::string_view unit) noexcept {
    SweepCaption caption{.value = value};
    std::size_t  digits = 1;
    for (std::int64_t rest = value / 10; rest != 0; rest /= 10) {
        ++digits;
    }
    digits           = std::max<std::size_t>(digits, std::size_t{fractionDigits} + 1U);
    for (std::size_t digit = 0; digit < digits; ++digit) {
        if (fractionDigits != 0 && digit + fractionDigits == digits) {
            placeCaptionCharacter(caption, '.');
        }
        placeCaptionCharacter(caption, '#');
    }
    placeCaptionCharacter(caption, ' ');
    for (const char character : unit) {
        placeCaptionCharacter(caption, character);
    }
    return caption;
}

}  // namespace detail

/// What a calibrated grid's horizontal square spans: "200 ms".
[[nodiscard]] constexpr SweepCaption sweepTimeCaption(const SweepSpec& spec) noexcept {
    return detail::sweepCaption(spec.gridTimeMs, 0, "ms");
}

/// What a calibrated grid's vertical square spans, in the compiled unit: "0.5 mV".
[[nodiscard]] constexpr SweepCaption sweepAmplitudeCaption(const SweepSpec& spec) noexcept {
    return detail::sweepCaption(spec.gridAmplitude, spec.fractionDigits, spec.unit);
}

/// The most one node records, its labels and frozen words apart (`CompiledNode::glyphBound` counts those):
/// per channel a quad a column, the grid, the scale marker, its captions and the frozen outline.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost sweepCost(const SweepSpec& spec, NodeRect bounds) noexcept {
    const SweepBand   band    = sweepBand(spec, bounds, 0);
    const std::size_t width   = band.plot.width > 0 ? static_cast<std::size_t>(band.plot.width) : 0;
    const std::size_t height  = band.plot.height > 0 ? static_cast<std::size_t>(band.plot.height) : 0;
    std::size_t       quads   = width;  // the trace
    quads += 2 * (width / (2 * sweepDash) + 1) + 2 * (height / (2 * sweepDash) + 1);  // the frozen outline
    if (spec.grid == WaveformGrid::Calibrated && sweepSquarePixels(spec) > 0) {
        const std::size_t square = static_cast<std::size_t>(sweepSquarePixels(spec));
        const std::size_t least  = square > 1 ? square - 1 : 1;
        quads += (width / least + 2) + (height / least + 2);                     // the grid
        quads += 2 + sweepTimeCaption(spec).length + sweepAmplitudeCaption(spec).length;  // marker and captions
    }
    quads *= spec.streamSources.size();
    quads += 4;  // the node's frame
    return {.vertices = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.vertices),
            .indices  = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.indices),
            .commands = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.commands)};
}

/// Whether every compiled figure of a waveform agrees: the lists, the sweep, the erase bar and, for a
/// calibrated grid, a complete calibration. A grid that is not calibrated carries no figure of one.
[[nodiscard]] constexpr bool sweepConsistent(const SweepSpec& spec) noexcept {
    const std::size_t channels = spec.streamSources.size();
    if (channels == 0 || channels > maxSweepChannels || spec.labelKeys.size() != channels || spec.colorTokens.size() != channels
        || spec.sweepMs < minSweepMs || spec.sweepMs > maxSweepMs || spec.eraseBar < minEraseBar) {
        return false;
    }
    for (std::size_t later = 0; later < channels; ++later) {
        if (spec.streamSources[later].empty() || spec.labelKeys[later].empty()) {
            return false;
        }
        for (std::size_t earlier = 0; earlier < later; ++earlier) {
            if (spec.streamSources[earlier] == spec.streamSources[later] || spec.labelKeys[earlier] == spec.labelKeys[later]) {
                return false;
            }
        }
    }
    if (spec.grid == WaveformGrid::None) {
        return spec.gridTimeMs == 0 && spec.squareMm == 0 && spec.pixelPitchUm == 0 && spec.gridAmplitude == 0 && spec.amplitudeMin == 0
               && spec.fractionDigits == 0 && spec.unitId.empty() && spec.unit.empty();
    }
    return spec.grid == WaveformGrid::Calibrated && spec.gridTimeMs >= minGridTimeMs && spec.gridTimeMs <= maxGridTimeMs && spec.gridTimeMs <= spec.sweepMs
           && spec.squareMm >= minSquareMm && spec.squareMm <= maxSquareMm && spec.pixelPitchUm != 0 && spec.gridAmplitude > 0
           && spec.gridAmplitude <= sweepAmplitudeLimit && spec.amplitudeMin >= -sweepAmplitudeLimit && spec.amplitudeMin <= sweepAmplitudeLimit
           && spec.fractionDigits <= maxSweepFraction && !spec.unitId.empty() && !spec.unit.empty() && spec.unit.size() <= 8;
}

/// The least and most a `repeat_delay` and a `repeat_interval` may be, in milliseconds (#487). Design
/// constraints chosen here, provisional and not clinically validated (ADR-044).
inline constexpr std::uint32_t minRepeatDelayMs    = 250;
inline constexpr std::uint32_t minRepeatIntervalMs = 100;
inline constexpr std::uint32_t maxRepeatMs         = 10'000;

/// Hold-to-repeat of one control (#487): both zero for a control that does not repeat, which is every
/// control that does not say otherwise.
struct HoldRepeat {
    std::uint32_t delayMs{0};     ///< from the press to the first repeated activation
    std::uint32_t intervalMs{0};  ///< between repeated activations

    [[nodiscard]] constexpr bool active() const noexcept {
        return delayMs != 0 && intervalMs != 0;
    }
    [[nodiscard]] constexpr bool operator==(const HoldRepeat&) const noexcept = default;
};

/// Whether `repeat` is absent altogether, or present with both durations inside their bounds.
[[nodiscard]] constexpr bool repeatConsistent(HoldRepeat repeat) noexcept {
    if (repeat.delayMs == 0 && repeat.intervalMs == 0) {
        return true;
    }
    return repeat.delayMs >= minRepeatDelayMs && repeat.delayMs <= maxRepeatMs && repeat.intervalMs >= minRepeatIntervalMs && repeat.intervalMs <= maxRepeatMs;
}

/**
 * @brief Where a control takes the operator, closed (#529, ADR-059). `Unspecified` is a control that navigates
 * nowhere. `Show` names one screen of the product; `Next` and `Previous` follow the product's declared order of
 * screens; `Back` returns to the screen left.
 */
enum class NavigationAction : std::uint8_t { Unspecified, Show, Next, Previous, Back };

[[nodiscard]] constexpr std::string_view toWire(NavigationAction action) noexcept {
    switch (action) {
        case NavigationAction::Show:        return "Show";
        case NavigationAction::Next:        return "Next";
        case NavigationAction::Previous:    return "Previous";
        case NavigationAction::Back:        return "Back";
        case NavigationAction::Unspecified: break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<NavigationAction> navigationActionFromWire(std::string_view wire) noexcept {
    for (const NavigationAction action : {NavigationAction::Show, NavigationAction::Next, NavigationAction::Previous, NavigationAction::Back}) {
        if (wire == toWire(action)) {
            return action;
        }
    }
    return std::nullopt;
}

/// A control's compiled navigation: the action, the screen a `Show` names, and how the screen change is drawn.
struct NavigationSpec {
    NavigationAction action{NavigationAction::Unspecified};
    std::string_view target{};  ///< a screen id of the product; set for `Show` only
    TransitionSpec   transition{};

    [[nodiscard]] constexpr bool declared() const noexcept {
        return action != NavigationAction::Unspecified;
    }
    [[nodiscard]] constexpr bool operator==(const NavigationSpec&) const noexcept = default;
};

/// Whether a target is named exactly by `Show`, the timing is whole, and a navigating control is traced.
[[nodiscard]] constexpr bool navigationConsistent(const NavigationSpec& navigation, std::string_view requirement) noexcept {
    if (!navigation.declared()) {
        return navigation.target.empty() && !navigation.transition.declared();
    }
    return (navigation.action == NavigationAction::Show) != navigation.target.empty() && !requirement.empty()
           && transitionConsistent(navigation.transition);
}

struct ButtonSpec {
    std::string_view labelKey{};
    std::string_view colorToken{};
    std::string_view source{};
    std::string_view requirement{};  ///< optional on a Button; empty when it declares none
    HoldRepeat       repeat{};       ///< local extension (#487)
    NavigationSpec   navigation{};   ///< local extension (#529)

    [[nodiscard]] constexpr bool operator==(const ButtonSpec&) const noexcept = default;
};

/**
 * @brief What a critical control can ask the host to do, closed by the shared contract.
 *
 * Closing this is not tidiness. A screen able to name any event can name one the host does not
 * implement, and the press of a critical button is the worst place to find that out. `Unspecified`
 * leads for the same reason it does in `ClockFormat`.
 */
enum class SystemEvent : std::uint8_t {
    Unspecified,  ///< never valid in a compiled screen; the aggregate default
    NoOp,         ///< the press is recorded and does nothing else
    TriggerHalt,  ///< the press requests the host's halt path
    AcknowledgeAlarm,  ///< the press requests the host's acknowledgement of the active alarms (#537)
    PauseAudio,        ///< the press requests the host's audio pause (#537); the host owns the audio
};

/// The contract spelling of a clock format. Empty for `Unspecified` or an out-of-range cast, so a
/// caller writing this into a package writes nothing rather than a member the value is not.
[[nodiscard]] constexpr std::string_view toWire(ClockFormat format) noexcept {
    switch (format) {
        case ClockFormat::TimeSeconds:
            return "TimeSeconds";
        case ClockFormat::DateTimeSeconds:
            return "DateTimeSeconds";
        case ClockFormat::Time12:
            return "Time12";
        case ClockFormat::DateNumeric:
            return "DateNumeric";
        case ClockFormat::DateAbbreviated:
            return "DateAbbreviated";
        case ClockFormat::DateFull:
            return "DateFull";
        case ClockFormat::Unspecified:
            return {};
    }
    return {};
}

/// The contract spelling of a system event, under the same rule as `toWire(ClockFormat)`.
[[nodiscard]] constexpr std::string_view toWire(SystemEvent event) noexcept {
    switch (event) {
        case SystemEvent::NoOp:
            return "NoOp";
        case SystemEvent::TriggerHalt:
            return "TriggerHalt";
        case SystemEvent::AcknowledgeAlarm:
            return "AcknowledgeAlarm";
        case SystemEvent::PauseAudio:
            return "PauseAudio";
        case SystemEvent::Unspecified:
            return {};
    }
    return {};
}

/// The inverse. Nothing for a spelling outside the set - including `""`, so a missing member in a
/// package is refused rather than read as `Unspecified` and caught later.
[[nodiscard]] constexpr std::optional<ClockFormat> clockFormatFromWire(std::string_view wire) noexcept {
    if (wire == "TimeSeconds") {
        return ClockFormat::TimeSeconds;
    }
    if (wire == "DateTimeSeconds") {
        return ClockFormat::DateTimeSeconds;
    }
    for (const ClockFormat format : {ClockFormat::Time12, ClockFormat::DateNumeric, ClockFormat::DateAbbreviated, ClockFormat::DateFull}) {
        if (wire == toWire(format)) {
            return format;
        }
    }
    return std::nullopt;
}

/// The inverse for a system event, under the same rule.
[[nodiscard]] constexpr std::optional<SystemEvent> systemEventFromWire(std::string_view wire) noexcept {
    if (wire == "NoOp") {
        return SystemEvent::NoOp;
    }
    if (wire == "TriggerHalt") {
        return SystemEvent::TriggerHalt;
    }
    for (const SystemEvent event : {SystemEvent::AcknowledgeAlarm, SystemEvent::PauseAudio}) {
        if (wire == toWire(event)) {
            return event;
        }
    }
    return std::nullopt;
}

// ----------------------------------------------------------------------------------------------------------------
// Bounded quantity entry (#541, ADR-076): a dose, rate or volume typed over a keypad, read back, then confirmed.
// `mdux.medui.quantity` is the one place a typed quantity becomes a value the host may apply.
// ----------------------------------------------------------------------------------------------------------------

/// The closed `quantity_confirm` set. `ReadBack` is its only member and is required, so the step is never implicit.
enum class QuantityConfirm : std::uint8_t { Unspecified, ReadBack };

[[nodiscard]] constexpr std::string_view toWire(QuantityConfirm confirm) noexcept {
    return confirm == QuantityConfirm::ReadBack ? std::string_view{"ReadBack"} : std::string_view{};
}

[[nodiscard]] constexpr std::optional<QuantityConfirm> quantityConfirmFromWire(std::string_view wire) noexcept {
    if (wire == "ReadBack") {
        return QuantityConfirm::ReadBack;
    }
    return std::nullopt;
}

/// The most digits a quantity's template has, whole and fraction together.
inline constexpr std::size_t maxQuantityDigits = 9;
/// The most characters an entry holds: the digits, a separator and two more, so that a character too many is shown
/// and refused rather than dropped.
inline constexpr std::size_t maxQuantityEntry = maxQuantityDigits + 3;

/**
 * @brief A bounded quantity an operator enters (#541, ADR-076).
 *
 * `hardMin` to `softMax` are fixed-point integers with `fractionDigits` decimals, the template's own. No value is
 * negative. A value outside the hard range is refused, never clamped; one outside a soft limit is applied only after
 * a read-back that says so. `pattern` is the template's rendering: `#` slots, the point where `fractionDigits` puts
 * it, a space and the unit's symbol.
 */
struct QuantitySpec {
    std::string_view requirement{};  ///< required: the control writes a therapy quantity
    std::string_view source{};
    std::string_view templateId{};
    std::string_view pattern{};
    std::string_view unitId{};
    std::string_view unit{};  ///< the unit's symbol, which the pattern ends with
    QuantityConfirm  confirm{QuantityConfirm::Unspecified};
    std::uint8_t     fractionDigits{0};
    bool             hasSoftMin{false};
    bool             hasSoftMax{false};
    std::int64_t     hardMin{0};
    std::int64_t     hardMax{0};
    std::int64_t     softMin{0};  ///< meaningful only with `hasSoftMin`
    std::int64_t     softMax{0};  ///< meaningful only with `hasSoftMax`

    [[nodiscard]] constexpr bool operator==(const QuantitySpec&) const noexcept = default;
};

/// How a value stands against the soft limits.
enum class SoftBreach : std::uint8_t { None, Below, Above };

[[nodiscard]] constexpr std::string_view toWire(SoftBreach breach) noexcept {
    switch (breach) {
        case SoftBreach::Below: return "below";
        case SoftBreach::Above: return "above";
        case SoftBreach::None:  break;
    }
    return "within";
}

[[nodiscard]] constexpr SoftBreach quantitySoftBreach(const QuantitySpec& spec, std::int64_t value) noexcept {
    if (spec.hasSoftMin && value < spec.softMin) {
        return SoftBreach::Below;
    }
    return spec.hasSoftMax && value > spec.softMax ? SoftBreach::Above : SoftBreach::None;
}

[[nodiscard]] constexpr bool withinHardRange(const QuantitySpec& spec, std::int64_t value) noexcept {
    return value >= spec.hardMin && value <= spec.hardMax;
}

/// The digit slots before and after the point of a pattern written `#+(.#+)? SYMBOL`; nothing for any other
/// shape. A grouping separator or a sign is not that shape.
struct QuantityShape {
    std::size_t whole{0};
    std::size_t fraction{0};
};

[[nodiscard]] constexpr std::optional<QuantityShape> quantityShape(std::string_view pattern, std::string_view unit) noexcept {
    QuantityShape shape;
    std::size_t   at = 0;
    while (at < pattern.size() && pattern[at] == '#') {
        ++at;
        ++shape.whole;
    }
    if (at < pattern.size() && pattern[at] == '.') {
        ++at;
        while (at < pattern.size() && pattern[at] == '#') {
            ++at;
            ++shape.fraction;
        }
        if (shape.fraction == 0) {
            return std::nullopt;
        }
    }
    if (shape.whole == 0 || shape.whole + shape.fraction > maxQuantityDigits || unit.empty() || at >= pattern.size() || pattern[at] != ' '
        || pattern.substr(at + 1) != unit) {
        return std::nullopt;
    }
    return shape;
}

/// Whether the limits, the template and the unit describe one quantity.
[[nodiscard]] constexpr bool quantityConsistent(const QuantitySpec& spec) noexcept {
    const auto shape = quantityShape(spec.pattern, spec.unit);
    if (!shape.has_value() || shape->fraction != spec.fractionDigits || spec.confirm != QuantityConfirm::ReadBack) {
        return false;
    }
    std::int64_t most = 1;
    for (std::size_t digit = 0; digit < shape->whole + shape->fraction; ++digit) {
        most *= 10;
    }
    if (spec.hardMin < 0 || spec.hardMin >= spec.hardMax || spec.hardMax >= most) {
        return false;
    }
    if ((spec.hasSoftMin && !withinHardRange(spec, spec.softMin)) || (spec.hasSoftMax && !withinHardRange(spec, spec.softMax))) {
        return false;
    }
    return !(spec.hasSoftMin && spec.hasSoftMax && spec.softMin > spec.softMax);
}

/// The characters an entry of this quantity holds before it is refused as too long.
[[nodiscard]] constexpr std::size_t quantityCapacity(const QuantitySpec& spec) noexcept {
    const auto shape = quantityShape(spec.pattern, spec.unit);
    return shape.has_value() ? shape->whole + shape->fraction + 3U : 0U;
}

/// The fixed words a `QuantityInput` shows. Every approved text package of a screen holding one carries them all.
enum class QuantityWord : std::uint8_t { ReadBack, BelowSoft, AboveSoft, OutOfRange, Invalid, Cancel, Confirm };
inline constexpr std::array<QuantityWord, 7> quantityWords{QuantityWord::ReadBack,   QuantityWord::BelowSoft, QuantityWord::AboveSoft,
                                                          QuantityWord::OutOfRange, QuantityWord::Invalid,   QuantityWord::Cancel,
                                                          QuantityWord::Confirm};

[[nodiscard]] constexpr std::string_view quantityWordKey(QuantityWord word) noexcept {
    switch (word) {
        case QuantityWord::ReadBack:   return "STR-QUANTITY-READBACK";
        case QuantityWord::BelowSoft:  return "STR-QUANTITY-BELOW-SOFT";
        case QuantityWord::AboveSoft:  return "STR-QUANTITY-ABOVE-SOFT";
        case QuantityWord::OutOfRange: return "STR-QUANTITY-OUT-OF-RANGE";
        case QuantityWord::Invalid:    return "STR-QUANTITY-INVALID";
        case QuantityWord::Cancel:     return "STR-QUANTITY-CANCEL";
        case QuantityWord::Confirm:    return "STR-QUANTITY-CONFIRM";
    }
    return {};
}

// The one internal arrangement, solved from the rectangle: a word row (with its mark), the value with its unit, and
// the two answers of a read-back at the bottom, cancel at the start and confirm at the end.
inline constexpr std::int32_t quantityInset        = 8;
inline constexpr std::int32_t quantityGap          = 4;
inline constexpr std::int32_t quantityHeaderHeight = 24;
inline constexpr std::int32_t quantityValueHeight  = 32;
inline constexpr std::int32_t quantityButtonHeight = 56;
inline constexpr std::int32_t quantityButtonWidth  = 160;  ///< an answer's face, where the node is wide enough
inline constexpr std::int32_t quantityLeastButton  = 64;
inline constexpr std::int32_t quantityMarkSide     = 16;
inline constexpr std::int32_t quantityLeastHeight  = 2 * quantityInset + quantityHeaderHeight + quantityValueHeight + quantityButtonHeight + 2 * quantityGap;

/// The mark beside a warning or a refusal, at the start of the word row.
[[nodiscard]] constexpr NodeRect quantityMark(NodeRect bounds) noexcept {
    return {.x = bounds.x + quantityInset, .y = bounds.y + quantityInset + (quantityHeaderHeight - quantityMarkSide) / 2,
            .width = quantityMarkSide, .height = quantityMarkSide};
}

[[nodiscard]] constexpr NodeRect quantityHeader(NodeRect bounds) noexcept {
    const std::int32_t from = quantityInset + quantityMarkSide + quantityGap;
    return {.x = bounds.x + from, .y = bounds.y + quantityInset, .width = bounds.width - from - quantityInset, .height = quantityHeaderHeight};
}

[[nodiscard]] constexpr NodeRect quantityValue(NodeRect bounds) noexcept {
    return {.x = bounds.x + quantityInset, .y = bounds.y + quantityInset + quantityHeaderHeight + quantityGap,
            .width = bounds.width - 2 * quantityInset, .height = quantityValueHeight};
}

[[nodiscard]] constexpr std::int32_t quantityAnswerWidth(NodeRect bounds) noexcept {
    return std::min(quantityButtonWidth, (bounds.width - 3 * quantityInset) / 2);
}

[[nodiscard]] constexpr NodeRect quantityCancelFace(NodeRect bounds) noexcept {
    return {.x = bounds.x + quantityInset, .y = bounds.y + bounds.height - quantityInset - quantityButtonHeight,
            .width = quantityAnswerWidth(bounds), .height = quantityButtonHeight};
}

[[nodiscard]] constexpr NodeRect quantityConfirmFace(NodeRect bounds) noexcept {
    const std::int32_t width = quantityAnswerWidth(bounds);
    return {.x = bounds.x + bounds.width - quantityInset - width, .y = bounds.y + bounds.height - quantityInset - quantityButtonHeight,
            .width = width, .height = quantityButtonHeight};
}

/// The rectangle each answer's word is centred in: inside its face and clear of its outline.
[[nodiscard]] constexpr NodeRect quantityAnswerLabel(NodeRect face) noexcept {
    return {.x = face.x + 6, .y = face.y + 6, .width = face.width - 12, .height = face.height - 12};
}

[[nodiscard]] constexpr bool quantityFits(NodeRect bounds) noexcept {
    return bounds.height >= quantityLeastHeight && quantityAnswerWidth(bounds) >= quantityLeastButton;
}

// Screen lock and cleaning mode (#548, ADR-083). A `ScreenLock` is the screen's one compiled place for the host's
// locked state: while it is locked the screen takes no input but the unlock gesture (`mdux.medui.lock`).

/// What the locked state is for. A closed set; `Unspecified` is never valid.
enum class LockMode : std::uint8_t {
    Unspecified,
    Lock,      ///< the screen is not to be operated
    Cleaning,  ///< the screen is being wiped
};

[[nodiscard]] constexpr std::string_view toWire(LockMode mode) noexcept {
    switch (mode) {
        case LockMode::Lock:        return "Lock";
        case LockMode::Cleaning:    return "Cleaning";
        case LockMode::Unspecified: return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<LockMode> lockModeFromWire(std::string_view wire) noexcept {
    for (const LockMode mode : {LockMode::Lock, LockMode::Cleaning}) {
        if (wire == toWire(mode)) {
            return mode;
        }
    }
    return std::nullopt;
}

/// The gesture that asks for the screen to be unlocked. A closed set.
enum class UnlockGesture : std::uint8_t {
    Unspecified,
    HoldToUnlock,
    SlideToUnlock,
};

[[nodiscard]] constexpr std::string_view toWire(UnlockGesture gesture) noexcept {
    switch (gesture) {
        case UnlockGesture::HoldToUnlock:  return "HoldToUnlock";
        case UnlockGesture::SlideToUnlock: return "SlideToUnlock";
        case UnlockGesture::Unspecified:   return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<UnlockGesture> unlockGestureFromWire(std::string_view wire) noexcept {
    for (const UnlockGesture gesture : {UnlockGesture::HoldToUnlock, UnlockGesture::SlideToUnlock}) {
        if (wire == toWire(gesture)) {
            return gesture;
        }
    }
    return std::nullopt;
}

// Provisional figures: nothing here has been validated with operators, on a device or against a cleaning procedure.
inline constexpr std::uint32_t minUnlockHoldMs         = 1000;
inline constexpr std::uint32_t maxUnlockHoldMs         = 10000;
inline constexpr std::uint32_t unlockReleaseWindowMs   = 2000;  ///< after `hold`, how long the release may follow
inline constexpr std::uint32_t minUnlockSlideMs        = 500;   ///< a faster slide is taken for a wipe
inline constexpr std::uint32_t minUnlockContactGapMs   = 300;   ///< a press this soon after a release is bounce

[[nodiscard]] constexpr bool isUnlockHold(std::uint32_t ms) noexcept {
    return ms >= minUnlockHoldMs && ms <= maxUnlockHoldMs && ms % animationStepMs == 0;
}

/// Progress of a hold or a slide, in thousandths.
inline constexpr std::uint32_t unlockProgressFull = 1000;

struct ScreenLockSpec {
    std::string_view requirement{};  ///< required: the lock is traced
    std::string_view source{};       ///< the host's locked state
    std::string_view labelKey{};     ///< the author's instruction for the gesture
    LockMode         mode{LockMode::Unspecified};
    UnlockGesture    unlock{UnlockGesture::Unspecified};
    std::uint32_t    holdMs{0};  ///< `HoldToUnlock` only

    [[nodiscard]] constexpr bool operator==(const ScreenLockSpec&) const noexcept = default;
};

/// The fixed words every approved locale states (ADR-083): the two locked states and the prompt to let go.
[[nodiscard]] constexpr std::string_view lockStateKey(LockMode mode) noexcept {
    return mode == LockMode::Cleaning ? std::string_view{"STR-LOCK-CLEANING"} : std::string_view{"STR-LOCK-LOCKED"};
}
inline constexpr std::string_view lockReleaseKey = "STR-LOCK-RELEASE";

/// The face of each mode. Colour is one carrier of the three: the word and the symbol differ too (ADR-034).
[[nodiscard]] constexpr std::string_view lockFaceToken(LockMode mode) noexcept {
    return mode == LockMode::Cleaning ? std::string_view{"Theme.Colors.PrimaryAction"} : std::string_view{"Theme.Colors.Neutral"};
}

// Confirmed actions (#540, ADR-075). A `ConfirmAction` is a critical control that takes a second, declared gesture:
// `mdux.medui.confirm` is the one place its event comes from.

/// How a `ConfirmAction` is confirmed. A closed set; `Unspecified` is never valid.
enum class ConfirmMode : std::uint8_t {
    Unspecified,
    TwoStep,         ///< a second press of the same control while armed
    HoldToConfirm,   ///< held for `holdMs` of injected time
    SlideToConfirm,  ///< dragged from the thumb to the end of the track
};

[[nodiscard]] constexpr std::string_view toWire(ConfirmMode mode) noexcept {
    switch (mode) {
        case ConfirmMode::TwoStep:        return "TwoStep";
        case ConfirmMode::HoldToConfirm:  return "HoldToConfirm";
        case ConfirmMode::SlideToConfirm: return "SlideToConfirm";
        case ConfirmMode::Unspecified:    return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ConfirmMode> confirmModeFromWire(std::string_view wire) noexcept {
    for (const ConfirmMode mode : {ConfirmMode::TwoStep, ConfirmMode::HoldToConfirm, ConfirmMode::SlideToConfirm}) {
        if (wire == toWire(mode)) {
            return mode;
        }
    }
    return std::nullopt;
}

// Provisional bounds: no clinical or usability evidence fixes them (ADR-075).
inline constexpr std::uint32_t minConfirmHoldMs    = 1000;
inline constexpr std::uint32_t maxConfirmHoldMs    = 10000;
inline constexpr std::uint32_t minConfirmTimeoutMs = 2000;
inline constexpr std::uint32_t maxConfirmTimeoutMs = 30000;
/// The least injected time from a release on a `TwoStep` control to the next press on it: a press sooner is taken
/// for contact bounce (ADR-075). Provisional, and not validated with operators or on a device.
inline constexpr std::uint32_t minConfirmPressGapMs = 300;

[[nodiscard]] constexpr bool isConfirmHold(std::uint32_t ms) noexcept {
    return ms >= minConfirmHoldMs && ms <= maxConfirmHoldMs && ms % animationStepMs == 0;
}
[[nodiscard]] constexpr bool isConfirmTimeout(std::uint32_t ms) noexcept {
    return ms >= minConfirmTimeoutMs && ms <= maxConfirmTimeoutMs && ms % animationStepMs == 0;
}

/// Progress of a hold or a slide, in thousandths.
inline constexpr std::uint32_t confirmProgressFull = 1000;

struct ConfirmSpec {
    std::string_view requirement{};      ///< required: every activation is traced
    std::string_view labelKey{};         ///< the word of the unarmed face
    std::string_view confirmLabelKey{};  ///< `TwoStep` only: the word of the armed face
    std::string_view colorToken{};
    SystemEvent      onPress{SystemEvent::Unspecified};
    ConfirmMode      mode{ConfirmMode::Unspecified};
    std::uint32_t    holdMs{0};     ///< `HoldToConfirm` only
    std::uint32_t    timeoutMs{0};  ///< `TwoStep` only: how long the control stays armed

    [[nodiscard]] constexpr bool operator==(const ConfirmSpec&) const noexcept = default;
};

inline constexpr std::int32_t confirmInset        = 12;  ///< between the face's edge and its word, bar and track
inline constexpr std::int32_t confirmGap          = 4;   ///< between the word and the bar or track under it
inline constexpr std::int32_t confirmBarHeight    = 8;   ///< the progress bar of `HoldToConfirm`
inline constexpr std::int32_t confirmMinimumLine  = 16;  ///< the least height a word or a track gets

struct CriticalButtonSpec {
    std::string_view requirement{};  ///< required by the dictionary, and by #196's annotation rule
    std::string_view labelKey{};
    std::string_view colorToken{};
    SystemEvent      onPress{SystemEvent::Unspecified};

    [[nodiscard]] constexpr bool operator==(const CriticalButtonSpec&) const noexcept = default;
};

struct NumericDisplaySpec {
    std::string_view requirement{};
    std::string_view templateId{};  ///< `template:` in the source; `template` is a keyword here
    std::string_view source{};
    std::string_view colorToken{};
    std::uint8_t     fontIndex{0};  ///< as `LabelSpec::fontIndex`
    /// The unit symbol the template declares (#496, ADR-051): a bound rendering must be digits, a space and
    /// exactly this. Empty for a template without a unit.
    std::string_view unit{};
    /// The rendering of `templateId` as the build measured it (#258): a reading written any other way is refused,
    /// because another shape shows the same fixed-point value at another scale. A compiled screen always has one.
    std::string_view pattern{};

    [[nodiscard]] constexpr bool operator==(const NumericDisplaySpec&) const noexcept = default;
};

/**
 * @brief A status indicator's states, and the tint each one shows.
 *
 * `stateKeys` and `colorTokens` are parallel spans over storage the generated translation unit owns.
 * `colorTokens` is either empty - the component declares no per-state tint - or exactly as long as
 * `stateKeys`, which `validate()` enforces, because a shorter list would leave a state with no tint
 * and no way to say which.
 *
 * This is where per-state colour belongs, and settling it here answers the question #196 left open:
 * a golden reference pins one tint, so it refuses `ColorHash` on a node whose tint varies. The
 * variation lives in the node, not in the expectation.
 */
struct StatusIndicatorSpec {
    std::string_view                  requirement{};
    std::string_view                  source{};
    std::span<const std::string_view> stateKeys{};
    std::span<const std::string_view> colorTokens{};

    [[nodiscard]] constexpr bool operator==(const StatusIndicatorSpec& other) const noexcept {
        return requirement == other.requirement && source == other.source && std::ranges::equal(stateKeys, other.stateKeys)
               && std::ranges::equal(colorTokens, other.colorTokens);
    }
};

/**
 * @brief A text input's source, its cell count, and the set of characters it may display.
 *
 * `charset` is the name the source wrote and `charsetRanges` is what that name resolved to, and the
 * pair is the point of #297. A name alone is a claim about the *source*: the compiler proves every
 * code point the named set can produce is one the font package can draw (`MEDUI-E053`), which stops
 * a screen escaping its font. It is not a bound on what a *device* displays, because a device
 * handed only a name has nothing to compare a character against - so a field declared `charset:
 * DIGITS`, on a font that also admits letters, displayed the `A` a host handed it.
 *
 * The ranges close that. They are resolved by the compiler from the build's own character-set table
 * and carried here, so the device tests membership against data in the artifact and needs no table
 * shipped beside it. That is what distinguishes this from `NumericDisplaySpec::templateId`, which
 * #258 deliberately left a name: a template stands for a *rendering the host supplies at run time*
 * (`ReadingSlot::rendering`), while a charset stands for a set the compiler has already resolved and
 * already validated. Carrying it is closer to carrying resolved `bounds` than to carrying a product
 * table.
 *
 * Both or neither. `validate()` refuses a name with no ranges - a narrowing nothing can enforce -
 * and ranges with no name, which would be a set no source asked for.
 */
struct TextInputSpec {
    std::string_view source{};
    std::string_view colorToken{};
    std::int64_t     maxLength{0};
    std::string_view charset{};      ///< empty when the component narrows nothing
    std::string_view requirement{};  ///< optional on a TextInput

    /// The code points `charset` resolved to: sorted, non-overlapping, scalar values. Empty exactly
    /// when `charset` is, and spanning storage the generated translation unit owns, as
    /// `StatusIndicatorSpec`'s parallel lists do.
    std::span<const mdux::font::CharsetRange> charsetRanges{};

    /// The lines of a `TextArea` (#488, ADR-054); 0 for a `TextInput`. A line ends only at U+000A and
    /// holds `textLineCells()` scalars: nothing wraps.
    std::int64_t lines{0};
    bool         masked{false};  ///< `mask: Masked`: the value is held, a mask is what is drawn

    [[nodiscard]] constexpr bool operator==(const TextInputSpec& other) const noexcept {
        return source == other.source && colorToken == other.colorToken && maxLength == other.maxLength && charset == other.charset
               && requirement == other.requirement && std::ranges::equal(charsetRanges, other.charsetRanges) && lines == other.lines
               && masked == other.masked;
    }

    // The membership test lives in `mdux.medui.field` as `admits()`, not here as an accessor. One
    // definition: an empty set means "this node narrows nothing" rather than "this node admits
    // nothing", and a rule with two spellings is a rule two readers can disagree about.
};

/// The most lines a `TextArea` has, and the most scalars it holds, its line breaks included.
inline constexpr std::int64_t maxTextAreaLines  = 8;
inline constexpr std::int64_t maxTextAreaLength = 256;

/// The scalars one line of a `TextArea` holds: `max_length` shared over `max_lines`, rounded up.
[[nodiscard]] constexpr std::int64_t textLineCells(std::int64_t maxLength, std::int64_t lines) noexcept {
    return lines <= 0 ? maxLength : (maxLength + lines - 1) / lines;
}

/// What a key of an on-screen keyboard does (#488). `Scalar` types a scalar; the others are commands.
enum class KeyCommand : std::uint8_t { Scalar, Shift, DeleteBack, Commit, NewLine };

[[nodiscard]] constexpr std::string_view toWire(KeyCommand command) noexcept {
    switch (command) {
        case KeyCommand::Scalar:
            return "Scalar";
        case KeyCommand::Shift:
            return "Shift";
        case KeyCommand::DeleteBack:
            return "DeleteBack";
        case KeyCommand::Commit:
            return "Commit";
        case KeyCommand::NewLine:
            return "NewLine";
    }
    return {};
}

[[nodiscard]] constexpr std::optional<KeyCommand> keyCommandFromWire(std::string_view name) noexcept {
    for (const KeyCommand command : {KeyCommand::Scalar, KeyCommand::Shift, KeyCommand::DeleteBack, KeyCommand::Commit, KeyCommand::NewLine}) {
        if (toWire(command) == name) {
            return command;
        }
    }
    return std::nullopt;
}

/// What a `Keyboard` or a `NumericKeypad` offers: a baked layout, or one of the closed keypad sets.
enum class KeypadKeys : std::uint8_t { Layout, Digits, DigitsDecimal, DigitsSign };

[[nodiscard]] constexpr std::string_view toWire(KeypadKeys keys) noexcept {
    switch (keys) {
        case KeypadKeys::Layout:
            return "Layout";
        case KeypadKeys::Digits:
            return "Digits";
        case KeypadKeys::DigitsDecimal:
            return "DigitsDecimal";
        case KeypadKeys::DigitsSign:
            return "DigitsSign";
    }
    return {};
}

[[nodiscard]] constexpr std::optional<KeypadKeys> keypadKeysFromWire(std::string_view name) noexcept {
    for (const KeypadKeys keys : {KeypadKeys::Layout, KeypadKeys::Digits, KeypadKeys::DigitsDecimal, KeypadKeys::DigitsSign}) {
        if (toWire(keys) == name) {
            return keys;
        }
    }
    return std::nullopt;
}

/// One key. `scalar` and `shifted` are 0 for a command key; `shifted` is 0 where Shift changes nothing.
struct KeyboardKey {
    KeyCommand command{KeyCommand::Scalar};
    char32_t   scalar{0};
    char32_t   shifted{0};

    [[nodiscard]] constexpr bool operator==(const KeyboardKey&) const noexcept = default;
};

inline constexpr std::size_t maxKeyboardRows    = 8;
inline constexpr std::size_t maxKeyboardRowKeys = 16;
/// The gap kept between a key's face and the edge of its cell.
inline constexpr std::int32_t keyboardGap = 1;
/// The face of an on-screen key. Its legend is the ink the theme pairs with it.
inline constexpr std::string_view keyFaceToken = "Theme.Colors.Neutral";

/// The keys of one approved locale: `rowLengths[r]` keys on row `r`, all in reading order.
struct KeyboardLocale {
    std::string_view                locale{};
    std::span<const std::uint8_t>   rowLengths{};
    std::span<const KeyboardKey>    keys{};

    [[nodiscard]] constexpr bool operator==(const KeyboardLocale& other) const noexcept {
        return locale == other.locale && std::ranges::equal(rowLengths, other.rowLengths) && std::ranges::equal(keys, other.keys);
    }
};

/**
 * @brief An on-screen keyboard or numeric keypad that types into one field (#488, ADR-054).
 *
 * The keys of every approved locale are resolved at build time and carried here, as an `Icon`'s
 * geometry is: the device reads no layout package, and picks the list its bound text locale names.
 */
struct KeyboardSpec {
    std::string_view                target{};  ///< the `TextInput` or `TextArea` the keys type into
    std::string_view                layout{};  ///< `kbd("ID")`; empty for a keypad
    KeypadKeys                      kind{KeypadKeys::Layout};
    std::span<const KeyboardLocale> locales{};

    [[nodiscard]] constexpr const KeyboardLocale* find(std::string_view locale) const noexcept {
        for (const KeyboardLocale& candidate : locales) {
            if (candidate.locale == locale) {
                return &candidate;
            }
        }
        return nullptr;
    }

    [[nodiscard]] constexpr bool operator==(const KeyboardSpec& other) const noexcept {
        return target == other.target && layout == other.layout && kind == other.kind && std::ranges::equal(locales, other.locales);
    }
};

/// Whether the rows of one locale are within bounds and name exactly its keys.
[[nodiscard]] constexpr bool keyboardShaped(const KeyboardLocale& keys) noexcept {
    if (keys.rowLengths.empty() || keys.rowLengths.size() > maxKeyboardRows) {
        return false;
    }
    std::size_t total = 0;
    for (const std::uint8_t length : keys.rowLengths) {
        if (length == 0 || length > maxKeyboardRowKeys) {
            return false;
        }
        total += length;
    }
    return total == keys.keys.size();
}

/// The cell of key `key`, its press target: the rows share the height, a row's keys share its width.
/// Empty for a key the list does not have.
[[nodiscard]] constexpr NodeRect keyboardCell(const KeyboardLocale& keys, NodeRect bounds, std::size_t key) noexcept {
    std::size_t first = 0;
    const auto  rows  = static_cast<std::int64_t>(keys.rowLengths.size());
    for (std::int64_t row = 0; row < rows; ++row) {
        const std::size_t length = keys.rowLengths[static_cast<std::size_t>(row)];
        if (key < first + length) {
            const auto column  = static_cast<std::int64_t>(key - first);
            const auto columns = static_cast<std::int64_t>(length);
            const auto left    = static_cast<std::int32_t>(bounds.width * column / columns);
            const auto right   = static_cast<std::int32_t>(bounds.width * (column + 1) / columns);
            const auto top     = static_cast<std::int32_t>(bounds.height * row / rows);
            const auto bottom  = static_cast<std::int32_t>(bounds.height * (row + 1) / rows);
            return NodeRect{.x = bounds.x + left, .y = bounds.y + top, .width = right - left, .height = bottom - top};
        }
        first += length;
    }
    return NodeRect{};
}

/// The face a key is drawn as: its cell, pulled in from each side.
[[nodiscard]] constexpr NodeRect keyboardFace(NodeRect cell) noexcept {
    return NodeRect{.x      = cell.x + keyboardGap,
                    .y      = cell.y + keyboardGap,
                    .width  = cell.width - 2 * keyboardGap,
                    .height = cell.height - 2 * keyboardGap};
}

/**
 * @brief What `kindName()` calls a text field and a keyboard.
 */
[[nodiscard]] constexpr std::string_view textFieldName(const TextInputSpec& spec) noexcept {
    return spec.lines > 0 ? "TextArea" : "TextInput";
}
[[nodiscard]] constexpr std::string_view keyboardName(const KeyboardSpec& spec) noexcept {
    return spec.kind == KeypadKeys::Layout ? "Keyboard" : "NumericKeypad";
}

/**
 * @brief What a `Paragraph` does when a locale needs more lines than it allows (#447).
 *
 * Both are build-time rules: `Refuse` fails the build, `Ellipsis` lets the text baker cut the string
 * and mark the run. Nothing on a device reads this to shorten anything. `Unspecified` leads for the
 * reason it does in `ClockFormat`.
 */
enum class TextOverflow : std::uint8_t {
    Unspecified,  ///< never valid in a compiled screen; the aggregate default
    Refuse,       ///< a text that does not fit fails the build
    Ellipsis,     ///< the baker keeps `max_lines` lines and ends the last in `...`
};

/// The axis a `Divider` is drawn along (#447). It changes no pixel today - the line is the node's
/// rectangle - and records the author's intent for a mirrored or reflowed layout.
enum class Orientation : std::uint8_t {
    Unspecified,  ///< never valid in a compiled screen; the aggregate default
    Vertical,
    Horizontal,
};

[[nodiscard]] constexpr std::string_view toWire(TextOverflow value) noexcept {
    switch (value) {
        case TextOverflow::Refuse:
            return "Refuse";
        case TextOverflow::Ellipsis:
            return "Ellipsis";
        case TextOverflow::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::string_view toWire(Orientation value) noexcept {
    switch (value) {
        case Orientation::Vertical:
            return "Vertical";
        case Orientation::Horizontal:
            return "Horizontal";
        case Orientation::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<TextOverflow> textOverflowFromWire(std::string_view wire) noexcept {
    if (wire == "Refuse") {
        return TextOverflow::Refuse;
    }
    if (wire == "Ellipsis") {
        return TextOverflow::Ellipsis;
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::optional<Orientation> orientationFromWire(std::string_view wire) noexcept {
    if (wire == "Vertical") {
        return Orientation::Vertical;
    }
    if (wire == "Horizontal") {
        return Orientation::Horizontal;
    }
    return std::nullopt;
}

/// A multi-line message whose line count and overflow behaviour are authored (#447). Drawn exactly as
/// a `Label` is: the lines are in the baked run.
struct ParagraphSpec {
    std::string_view textKey{};
    std::string_view colorToken{};
    std::int64_t     maxLines{0};
    TextOverflow     overflow{TextOverflow::Unspecified};
    std::string_view requirement{};  ///< optional

    [[nodiscard]] constexpr bool operator==(const ParagraphSpec&) const noexcept = default;
};

/// A separating line: the node's rectangle, filled with its colour (#447).
struct DividerSpec {
    std::string_view colorToken{};
    Orientation      orientation{Orientation::Unspecified};
    std::string_view requirement{};  ///< optional

    [[nodiscard]] constexpr bool operator==(const DividerSpec&) const noexcept = default;
};

/// The largest width or height of a baked symbol, in pixels (#448).
inline constexpr std::int32_t maxIconExtent = 64;
/// The most rectangles one symbol may decompose into, and so the most one `Icon` records: the
/// component's worst-case cost is this many solid rectangles.
inline constexpr std::size_t maxIconRects = 256;

/// One solid rectangle of a symbol, relative to its node's origin, in pixels.
struct IconRect {
    std::uint16_t x{0};
    std::uint16_t y{0};
    std::uint16_t width{0};
    std::uint16_t height{0};

    [[nodiscard]] constexpr bool operator==(const IconRect&) const noexcept = default;
};

/**
 * @brief A symbol from a baked symbol package, drawn in one token (#448, ADR-036).
 *
 * The geometry is resolved at build time and carried here, as a `TextInput`'s character set is: the
 * device reads no symbol package, so there is none to substitute. The screen records the digest of
 * each package the geometry came from. A symbol has no state of its own and no scaling: the node's
 * rectangle is the baked size.
 */
struct IconSpec {
    std::string_view          iconId{};  ///< the symbol's id, from `icon("ID")`
    std::string_view          colorToken{};
    bool                      directional{false};  ///< recorded by the package; a mirrored layout (F5) reads it
    std::span<const IconRect> rects{};
    std::string_view          requirement{};  ///< optional

    [[nodiscard]] constexpr bool operator==(const IconSpec& other) const noexcept {
        return iconId == other.iconId && colorToken == other.colorToken && directional == other.directional && requirement == other.requirement
               && std::ranges::equal(rects, other.rects);
    }
};

/// Which of the two machine-readable marks a `MarkSpec` is (#493). `Unspecified` leads for `ClockFormat`'s reason.
enum class MarkKind : std::uint8_t {
    Unspecified,  ///< never valid in a compiled screen; the aggregate default
    QrCode,
    Barcode,
};

/// A `QrCode`'s error correction level, as authored.
enum class QrCorrection : std::uint8_t {
    Unspecified,  ///< the value of a `Barcode`; never valid on a `QrCode`
    L,
    M,
    Q,
    H,
};

/// A `Barcode`'s symbology, as authored.
enum class Symbology : std::uint8_t {
    Unspecified,  ///< the value of a `QrCode`; never valid on a `Barcode`
    Code128,
    GS1_128,
};

[[nodiscard]] constexpr std::string_view toWire(MarkKind value) noexcept {
    switch (value) {
        case MarkKind::QrCode:
            return "QrCode";
        case MarkKind::Barcode:
            return "Barcode";
        case MarkKind::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<MarkKind> markKindFromWire(std::string_view wire) noexcept {
    if (wire == "QrCode") {
        return MarkKind::QrCode;
    }
    if (wire == "Barcode") {
        return MarkKind::Barcode;
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view toWire(QrCorrection value) noexcept {
    switch (value) {
        case QrCorrection::L:
            return "L";
        case QrCorrection::M:
            return "M";
        case QrCorrection::Q:
            return "Q";
        case QrCorrection::H:
            return "H";
        case QrCorrection::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<QrCorrection> qrCorrectionFromWire(std::string_view wire) noexcept {
    for (const QrCorrection value : {QrCorrection::L, QrCorrection::M, QrCorrection::Q, QrCorrection::H}) {
        if (wire == toWire(value)) {
            return value;
        }
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view toWire(Symbology value) noexcept {
    switch (value) {
        case Symbology::Code128:
            return "Code128";
        case Symbology::GS1_128:
            return "GS1_128";
        case Symbology::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<Symbology> symbologyFromWire(std::string_view wire) noexcept {
    if (wire == "Code128") {
        return Symbology::Code128;
    }
    if (wire == "GS1_128") {
        return Symbology::GS1_128;
    }
    return std::nullopt;
}

/// The light modules around a QR symbol on every side, and around a barcode on its left and right.
inline constexpr std::int32_t qrQuietModules      = 4;
inline constexpr std::int32_t barcodeQuietModules = 10;
/// The widest module grids: a version 10 QR symbol, and the longest barcode the compiler encodes.
inline constexpr std::int32_t maxQrModules      = 57;
inline constexpr std::int32_t maxBarcodeModules = 700;
/// The most dark runs one mark records, and so its worst-case cost in solid rectangles.
inline constexpr std::size_t maxMarkRects = 1700;

/**
 * @brief A QR symbol or a barcode of a payload fixed at build time (#493, ADR-048).
 *
 * The compiler encodes the payload; the device receives the dark modules and has no encoder. It is
 * drawn dark on light whatever the theme, filling the node, at `modulePixels` device pixels per
 * module with the quiet zone inside the node. `modules` are in module units, from the grid's corner;
 * a barcode's grid has one row, as tall as its node.
 */
struct MarkSpec {
    MarkKind                  kind{MarkKind::Unspecified};
    QrCorrection              correction{QrCorrection::Unspecified};
    Symbology                 symbology{Symbology::Unspecified};
    std::string_view          payload{};
    std::uint16_t             columns{0};
    std::uint16_t             rows{0};
    std::uint16_t             modulePixels{0};
    std::span<const IconRect> modules{};
    std::string_view          requirement{};  ///< optional

    [[nodiscard]] constexpr bool operator==(const MarkSpec& other) const noexcept {
        return kind == other.kind && correction == other.correction && symbology == other.symbology && payload == other.payload && columns == other.columns
               && rows == other.rows && modulePixels == other.modulePixels && requirement == other.requirement && std::ranges::equal(modules, other.modules);
    }
};

/// The most device pixels a module may take so that the grid and its quiet zone stay inside `bounds`.
[[nodiscard]] constexpr std::int32_t markModulePixels(MarkKind kind, std::int32_t columns, std::int32_t rows, NodeRect bounds) noexcept {
    if (columns <= 0 || rows <= 0 || bounds.width <= 0 || bounds.height <= 0) {
        return 0;
    }
    if (kind == MarkKind::Barcode) {
        return bounds.width / (columns + 2 * barcodeQuietModules);
    }
    return std::min(bounds.width / (columns + 2 * qrQuietModules), bounds.height / (rows + 2 * qrQuietModules));
}

/// The rectangle of a mark's module grid: centred in its node; a barcode's bars take the whole height.
[[nodiscard]] constexpr NodeRect markGrid(const MarkSpec& spec, NodeRect bounds) noexcept {
    const std::int32_t width  = spec.columns * spec.modulePixels;
    const std::int32_t height = spec.kind == MarkKind::Barcode ? bounds.height : spec.rows * spec.modulePixels;
    return NodeRect{.x = bounds.x + (bounds.width - width) / 2, .y = bounds.y + (bounds.height - height) / 2, .width = width, .height = height};
}

/// Where one dark run of a mark is drawn.
[[nodiscard]] constexpr NodeRect markRun(const MarkSpec& spec, NodeRect bounds, IconRect run) noexcept {
    const NodeRect     grid   = markGrid(spec, bounds);
    const std::int32_t pixels = spec.modulePixels;
    const std::int32_t tall   = spec.kind == MarkKind::Barcode ? bounds.height : pixels;
    return NodeRect{.x = grid.x + run.x * pixels, .y = grid.y + run.y * tall, .width = run.width * pixels, .height = run.height * tall};
}

/// What one mark costs: the paper, and one quad per dark run.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost markCost(const MarkSpec& spec) noexcept {
    const std::size_t quads = spec.modules.size() + 1;
    return {.vertices = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.vertices),
            .indices  = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.indices),
            .commands = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.commands)};
}

/**
 * @brief Which of the five choice controls a `ChoiceSpec` is (#449).
 *
 * One payload for five dictionary names: they share every field and differ in how many keys they
 * carry and how their value is shown. `Unspecified` leads for `ClockFormat`'s reason.
 */
enum class ChoiceKind : std::uint8_t {
    Unspecified,  ///< never valid in a compiled screen; the aggregate default
    Checkbox,
    Switch,
    RadioGroup,
    SegmentedControl,
    ToggleButton,
    Checklist,  ///< one check box per item, each with its own value (#535, ADR-073)
};

/// The dictionary name of a choice control, empty for `Unspecified` or an out-of-range cast.
[[nodiscard]] constexpr std::string_view toWire(ChoiceKind kind) noexcept {
    switch (kind) {
        case ChoiceKind::Checkbox:
            return "Checkbox";
        case ChoiceKind::Switch:
            return "Switch";
        case ChoiceKind::RadioGroup:
            return "RadioGroup";
        case ChoiceKind::SegmentedControl:
            return "SegmentedControl";
        case ChoiceKind::ToggleButton:
            return "ToggleButton";
        case ChoiceKind::Checklist:
            return "Checklist";
        case ChoiceKind::Unspecified:
            return {};
    }
    return {};
}

/// The inverse. Nothing for a name that is not one of the six.
[[nodiscard]] constexpr std::optional<ChoiceKind> choiceKindFromWire(std::string_view wire) noexcept {
    for (const ChoiceKind kind : {ChoiceKind::Checkbox, ChoiceKind::Switch, ChoiceKind::RadioGroup, ChoiceKind::SegmentedControl, ChoiceKind::ToggleButton, ChoiceKind::Checklist}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// The most options a `RadioGroup` or `SegmentedControl` may carry: the bound on what one such node
/// records and on what a press searches.
inline constexpr std::size_t maxChoiceOptions = 8;

/**
 * @brief A binary or exclusive choice that writes device state (#449, ADR-037).
 *
 * `keys` is what the kind shows: one label (`Checkbox`, `ToggleButton`), the off and on words
 * (`Switch`), or one key per option (`RadioGroup`, `SegmentedControl`). `orientation` is a
 * `RadioGroup`'s axis and `Unspecified` for every other kind. The value is the host's and is never
 * compiled: a screen carries what can be chosen, not what is chosen.
 */
struct ChoiceSpec {
    ChoiceKind                        kind{ChoiceKind::Unspecified};
    std::string_view                  requirement{};  ///< required: the control writes device state
    std::string_view                  source{};
    std::string_view                  colorToken{};   ///< the face; labels and marks take the ink paired with it
    Orientation                       orientation{Orientation::Unspecified};
    std::span<const std::string_view> keys{};

    [[nodiscard]] constexpr bool operator==(const ChoiceSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && colorToken == other.colorToken
               && orientation == other.orientation && std::ranges::equal(keys, other.keys);
    }
};

/// Whether the kind is one choice among `keys`, rather than a boolean.
[[nodiscard]] constexpr bool isExclusive(ChoiceKind kind) noexcept {
    return kind == ChoiceKind::RadioGroup || kind == ChoiceKind::SegmentedControl;
}

/// How many press targets the control has: one per option of an exclusive choice or item of a `Checklist`,
/// one otherwise.
[[nodiscard]] constexpr std::size_t optionCount(const ChoiceSpec& spec) noexcept {
    return isExclusive(spec.kind) || spec.kind == ChoiceKind::Checklist ? spec.keys.size() : 1U;
}

/// How many values a binding may offer: `[0, valueCount)`. A boolean is 0 (off) or 1 (on). A `Checklist` takes one
/// optional boolean per item instead (`ChoiceSlot::checked`), and its `value` is 0.
[[nodiscard]] constexpr std::size_t valueCount(const ChoiceSpec& spec) noexcept {
    return isExclusive(spec.kind) ? spec.keys.size() : 2U;
}

// The geometry inside a choice control, in surface pixels. Governed constants for the reason the
// length tokens are: the compiler budgets each label against these rectangles, the runtime draws in
// them and the verifier looks in them, so they cannot be three opinions.
inline constexpr std::int32_t choiceInset      = 4;                                   ///< `Theme.Spacing.Small`, kept clear at each edge
inline constexpr std::int32_t choiceGap        = 8;                                   ///< `Theme.Spacing.Medium`, between a mark and its label
inline constexpr std::int32_t choiceMarkExtent = 16;                                  ///< a check box's or radio dot's side
inline constexpr std::int32_t choiceTrackWidth = 32;                                  ///< a switch track's width; its height is `choiceMarkExtent`
inline constexpr std::int32_t choiceBarHeight  = 6;                                   ///< the bar a segment or toggle button shows its value with
inline constexpr std::int32_t choiceCellHeight = choiceMarkExtent + 2 * choiceInset;  ///< the least height of one option

/// The least width of one option's cell: room for the mark, and at least a pixel of label.
[[nodiscard]] constexpr std::int32_t choiceCellWidth(ChoiceKind kind) noexcept {
    switch (kind) {
        case ChoiceKind::Switch:
            return choiceTrackWidth + choiceGap + 2 * choiceInset + 1;
        case ChoiceKind::Checkbox:
        case ChoiceKind::RadioGroup:
        case ChoiceKind::Checklist:
            return choiceMarkExtent + choiceGap + 2 * choiceInset + 1;
        case ChoiceKind::SegmentedControl:
        case ChoiceKind::ToggleButton:
        case ChoiceKind::Unspecified:
            break;
    }
    return choiceCellHeight;
}

/// Whether the options run down the node rather than along it.
[[nodiscard]] constexpr bool stacksVertically(const ChoiceSpec& spec) noexcept {
    return spec.orientation == Orientation::Vertical || spec.kind == ChoiceKind::Checklist;  // a list runs down
}

/// The rectangle of option `option`: the press target, and where its mark and label are drawn. The
/// cells partition the node exactly, so no pixel of it belongs to two options or to none. `option`
/// must be below `optionCount(spec)`.
[[nodiscard]] constexpr NodeRect choiceCell(const ChoiceSpec& spec, NodeRect bounds, std::size_t option) noexcept {
    const auto count = static_cast<std::int64_t>(optionCount(spec));
    if (count <= 1) {
        return bounds;
    }
    const auto         index = static_cast<std::int64_t>(option);
    const std::int64_t whole = stacksVertically(spec) ? bounds.height : bounds.width;
    const auto         from  = static_cast<std::int32_t>(whole * index / count);
    const auto         to    = static_cast<std::int32_t>(whole * (index + 1) / count);
    if (stacksVertically(spec)) {
        return NodeRect{.x = bounds.x, .y = bounds.y + from, .width = bounds.width, .height = to - from};
    }
    return NodeRect{.x = bounds.x + from, .y = bounds.y, .width = to - from, .height = bounds.height};
}

/// Where a cell shows the value: a box, a dot, a switch track, or a bar.
[[nodiscard]] constexpr NodeRect choiceMark(ChoiceKind kind, NodeRect cell) noexcept {
    if (kind == ChoiceKind::SegmentedControl || kind == ChoiceKind::ToggleButton) {
        return NodeRect{.x      = cell.x + choiceInset,
                        .y      = cell.y + cell.height - choiceInset - choiceBarHeight,
                        .width  = cell.width - 2 * choiceInset,
                        .height = choiceBarHeight};
    }
    return NodeRect{.x      = cell.x + choiceInset,
                    .y      = cell.y + choiceInset,
                    .width  = kind == ChoiceKind::Switch ? choiceTrackWidth : choiceMarkExtent,
                    .height = choiceMarkExtent};
}

/// Where a cell draws its word, and the box the compiler budgets that word against.
[[nodiscard]] constexpr NodeRect choiceLabel(ChoiceKind kind, NodeRect cell) noexcept {
    if (kind == ChoiceKind::SegmentedControl || kind == ChoiceKind::ToggleButton) {
        return NodeRect{.x      = cell.x + choiceInset,
                        .y      = cell.y + choiceInset,
                        .width  = cell.width - 2 * choiceInset,
                        .height = cell.height - 3 * choiceInset - choiceBarHeight};
    }
    const NodeRect     mark = choiceMark(kind, cell);
    const std::int32_t left = mark.x + mark.width + choiceGap;
    return NodeRect{.x = left, .y = cell.y + choiceInset, .width = cell.x + cell.width - choiceInset - left, .height = cell.height - 2 * choiceInset};
}

/// Which of the three range controls a `RangeSpec` is (#450). `Unspecified` leads for `ClockFormat`'s reason.
enum class RangeKind : std::uint8_t {
    Unspecified,  ///< never valid in a compiled screen; the aggregate default
    Slider,
    Stepper,
    RangeSlider,
};

/// The dictionary name of a range control, empty for `Unspecified` or an out-of-range cast.
[[nodiscard]] constexpr std::string_view toWire(RangeKind kind) noexcept {
    switch (kind) {
        case RangeKind::Slider:
            return "Slider";
        case RangeKind::Stepper:
            return "Stepper";
        case RangeKind::RangeSlider:
            return "RangeSlider";
        case RangeKind::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<RangeKind> rangeKindFromWire(std::string_view wire) noexcept {
    for (const RangeKind kind : {RangeKind::Slider, RangeKind::Stepper, RangeKind::RangeSlider}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// What a `Stepper` does at an end of its range. Required in the source, so the policy is always stated.
enum class WrapPolicy : std::uint8_t {
    Unspecified,  ///< every control that is not a `Stepper`
    Stop,         ///< a step past an end is refused
    Wrap,         ///< a step past an end goes to the other end
};

[[nodiscard]] constexpr std::string_view toWire(WrapPolicy policy) noexcept {
    switch (policy) {
        case WrapPolicy::Stop:
            return "Stop";
        case WrapPolicy::Wrap:
            return "Wrap";
        case WrapPolicy::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<WrapPolicy> wrapPolicyFromWire(std::string_view wire) noexcept {
    if (wire == "Stop") {
        return WrapPolicy::Stop;
    }
    if (wire == "Wrap") {
        return WrapPolicy::Wrap;
    }
    return std::nullopt;
}

/// The largest magnitude a bound may have, in the range's fixed-point units: ten digits, which is
/// `mdux.medui.reading`'s `maxDigitsPerField`.
inline constexpr std::int64_t maxRangeMagnitude = 9'999'999'999;
/// The longest rendering a range may carry, `mdux.medui.reading`'s `maxPatternLength`.
inline constexpr std::size_t maxRangePattern = 32;

/**
 * @brief A value, or a pair of limits, set within a declared range (#450, ADR-038).
 *
 * `minimum`, `maximum` and `step` are fixed-point integers with `fractionDigits` decimals, so the
 * grid is exact and no device compares floating-point numbers. `pattern` is the one rendering of a
 * value: an optional sign column, `#` digit slots with the decimal point where `fractionDigits`
 * puts it, a space, and the unit's symbol. The number and its unit are therefore one string, and
 * nothing can draw the first without the second. `source` is a `RangeSlider`'s low limit.
 */
struct RangeSpec {
    RangeKind        kind{RangeKind::Unspecified};
    std::string_view requirement{};  ///< required: the control writes device state
    std::string_view source{};
    std::string_view highSource{};  ///< a `RangeSlider`'s high limit; empty otherwise
    std::string_view colorToken{};  ///< the face; digits, track and thumb take the ink paired with it
    Orientation      orientation{Orientation::Unspecified};
    WrapPolicy       wrap{WrapPolicy::Unspecified};
    std::int64_t     minimum{0};
    std::int64_t     maximum{0};
    std::int64_t     step{0};
    std::uint8_t     fractionDigits{0};
    std::string_view unitId{};
    std::string_view pattern{};
    HoldRepeat       repeat{};  ///< a `Stepper`'s only (#487)

    [[nodiscard]] constexpr bool operator==(const RangeSpec&) const noexcept = default;
};

/// Whether `minimum`, `maximum` and `step` make a grid: ordered bounds within the digit limit, and a
/// positive step that divides the distance between them.
[[nodiscard]] constexpr bool rangeGridConsistent(std::int64_t minimum, std::int64_t maximum, std::int64_t step) noexcept {
    return minimum >= -maxRangeMagnitude && maximum <= maxRangeMagnitude && minimum < maximum && step > 0 && (maximum - minimum) % step == 0;
}

/// How many steps the grid has; zero for a grid that is not consistent.
[[nodiscard]] constexpr std::int64_t rangeIntervals(const RangeSpec& spec) noexcept {
    return rangeGridConsistent(spec.minimum, spec.maximum, spec.step) ? (spec.maximum - spec.minimum) / spec.step : 0;
}

/// Whether `value` is one the control can show: inside the bounds and on the step grid.
[[nodiscard]] constexpr bool onRangeGrid(const RangeSpec& spec, std::int64_t value) noexcept {
    return rangeIntervals(spec) > 0 && value >= spec.minimum && value <= spec.maximum && (value - spec.minimum) % spec.step == 0;
}

/// Whether `pattern` is the rendering `RangeSpec` documents, for these bounds.
[[nodiscard]] constexpr bool rangePatternFits(const RangeSpec& spec) noexcept {
    std::string_view rest = spec.pattern;
    if (rest.size() > maxRangePattern || spec.fractionDigits > 9) {
        return false;
    }
    if (spec.minimum < 0) {
        if (!rest.starts_with(' ')) {
            return false;
        }
        rest.remove_prefix(1);
    }
    const auto slots = [&rest]() noexcept {
        std::size_t count = 0;
        while (count < rest.size() && rest[count] == '#') {
            ++count;
        }
        rest.remove_prefix(count);
        return count;
    };
    const std::size_t whole    = slots();
    std::size_t       fraction = 0;
    if (spec.fractionDigits > 0) {
        if (!rest.starts_with('.')) {
            return false;
        }
        rest.remove_prefix(1);
        fraction = slots();
    }
    if (whole == 0 || fraction != spec.fractionDigits || whole + fraction > 10) {
        return false;
    }
    std::int64_t magnitude = spec.maximum > -spec.minimum ? spec.maximum : -spec.minimum;
    for (std::size_t digit = 0; digit < whole + fraction; ++digit) {
        magnitude /= 10;
    }
    return magnitude == 0 && rest.size() >= 2 && rest.front() == ' ' && rest[1] != ' ' && rest.find('#') == std::string_view::npos;
}

// The geometry inside a range control, in surface pixels, governed for the choice controls' reason.
inline constexpr std::int32_t rangeInset         = 4;   ///< `Theme.Spacing.Small`
inline constexpr std::int32_t rangeGap           = 4;   ///< between the readout and what is beside it
inline constexpr std::int32_t rangeReadoutHeight = 20;  ///< the box the compiler budgets the rendering against
inline constexpr std::int32_t rangeThumbExtent   = 16;  ///< a thumb's side
inline constexpr std::int32_t rangeStepWidth     = 32;  ///< a `Stepper`'s decrease and increase buttons

/// How many separately operated parts the control has: a `Stepper`'s two buttons (0 decreases, 1
/// increases), a `RangeSlider`'s two limits (0 low, 1 high), and one for a `Slider`.
[[nodiscard]] constexpr std::size_t rangeParts(RangeKind kind) noexcept {
    return kind == RangeKind::Stepper || kind == RangeKind::RangeSlider ? 2U : 1U;
}

/// The rectangle of part `part`, which must be below `rangeParts()`. A `RangeSlider` gives each limit
/// its own track - stacked when horizontal, side by side when vertical - so which limit a press
/// changes is decided by where it lands, never by which thumb happened to be nearer.
[[nodiscard]] constexpr NodeRect rangePart(const RangeSpec& spec, NodeRect bounds, std::size_t part) noexcept {
    if (spec.kind == RangeKind::Stepper) {
        const std::int32_t left = part == 0 ? bounds.x : bounds.x + bounds.width - rangeStepWidth;
        return NodeRect{.x = left, .y = bounds.y, .width = rangeStepWidth, .height = bounds.height};
    }
    if (spec.kind != RangeKind::RangeSlider) {
        return bounds;
    }
    const std::int32_t whole = spec.orientation == Orientation::Vertical ? bounds.width : bounds.height;
    const std::int32_t from  = part == 0 ? 0 : whole / 2;
    const std::int32_t to    = part == 0 ? whole / 2 : whole;
    if (spec.orientation == Orientation::Vertical) {
        return NodeRect{.x = bounds.x + from, .y = bounds.y, .width = to - from, .height = bounds.height};
    }
    return NodeRect{.x = bounds.x, .y = bounds.y + from, .width = bounds.width, .height = to - from};
}

/// Where a part's value and unit are written: a `Stepper`'s one readout between its buttons, or the
/// band above a slider part's track.
[[nodiscard]] constexpr NodeRect rangeReadout(const RangeSpec& spec, NodeRect bounds, std::size_t part) noexcept {
    if (spec.kind == RangeKind::Stepper) {
        return NodeRect{.x      = bounds.x + rangeStepWidth + rangeGap,
                        .y      = bounds.y + (bounds.height - rangeReadoutHeight) / 2,
                        .width  = bounds.width - 2 * (rangeStepWidth + rangeGap),
                        .height = rangeReadoutHeight};
    }
    const NodeRect area = rangePart(spec, bounds, part);
    return NodeRect{.x = area.x + rangeInset, .y = area.y + rangeInset, .width = area.width - 2 * rangeInset, .height = rangeReadoutHeight};
}

/// The band a slider part's thumb travels in, which is also the only part of it a pointer operates: a
/// touch on the number must not change it. Not meaningful for a `Stepper`.
[[nodiscard]] constexpr NodeRect rangeTrack(const RangeSpec& spec, NodeRect bounds, std::size_t part) noexcept {
    const NodeRect     area = rangePart(spec, bounds, part);
    const std::int32_t top  = area.y + rangeInset + rangeReadoutHeight + rangeGap;
    return NodeRect{.x = area.x + rangeInset, .y = top, .width = area.width - 2 * rangeInset, .height = area.y + area.height - rangeInset - top};
}

/// The pixels a slider part's thumb can move.
[[nodiscard]] constexpr std::int32_t rangeTravel(const RangeSpec& spec, NodeRect bounds, std::size_t part) noexcept {
    const NodeRect track = rangeTrack(spec, bounds, part);
    return (spec.orientation == Orientation::Vertical ? track.height : track.width) - rangeThumbExtent;
}

/// The thumb at grid position `index` of `[0, rangeIntervals()]`; the minimum is at the left, or at the
/// bottom of a vertical track.
[[nodiscard]] constexpr NodeRect rangeThumb(const RangeSpec& spec, NodeRect bounds, std::size_t part, std::int64_t index) noexcept {
    const NodeRect     track  = rangeTrack(spec, bounds, part);
    const std::int64_t travel = rangeTravel(spec, bounds, part);
    const std::int64_t steps  = rangeIntervals(spec) > 0 ? rangeIntervals(spec) : 1;
    const auto         offset = static_cast<std::int32_t>((2 * travel * index + steps) / (2 * steps));
    if (spec.orientation == Orientation::Vertical) {
        return NodeRect{.x      = track.x + (track.width - rangeThumbExtent) / 2,
                        .y      = track.y + static_cast<std::int32_t>(travel) - offset,
                        .width  = rangeThumbExtent,
                        .height = rangeThumbExtent};
    }
    return NodeRect{.x = track.x + offset, .y = track.y + (track.height - rangeThumbExtent) / 2, .width = rangeThumbExtent, .height = rangeThumbExtent};
}

/// Whether the node can hold the control: its readout, its buttons or thumb, and, on a slider, at least
/// one pixel of travel per grid step so that every value can be reached with a pointer.
[[nodiscard]] constexpr bool rangeFits(const RangeSpec& spec, NodeRect bounds) noexcept {
    if (spec.kind == RangeKind::Stepper) {
        return bounds.height >= rangeStepWidth && bounds.width > 2 * (rangeStepWidth + rangeGap);
    }
    const std::int64_t steps = rangeIntervals(spec);
    for (std::size_t part = 0; part < rangeParts(spec.kind); ++part) {
        const NodeRect track = rangeTrack(spec, bounds, part);
        if (track.width < rangeThumbExtent || track.height < rangeThumbExtent || rangeTravel(spec, bounds, part) < steps || rangeReadout(spec, bounds, part).width < 1) {
            return false;
        }
    }
    return true;
}

// ----------------------------------------------------------------------------------------------------------------
// Paired alarm limits (#542, ADR-077): a low and a high limit over one grid, edited one at a time and confirmed.
// The grid, the track, the thumb and the keys are a horizontal `Slider`'s, taken through `limitRange()`; what is
// this component's own is that the pair is ordered and that an edit is applied only by `mdux.medui.limits`.
// ----------------------------------------------------------------------------------------------------------------

/// One of the two limits. The order is the part order of the control: low is part 0.
enum class LimitSide : std::uint8_t { Low, High };

[[nodiscard]] constexpr std::string_view toWire(LimitSide side) noexcept {
    return side == LimitSide::Low ? std::string_view{"low"} : std::string_view{"high"};
}

/**
 * @brief A paired low and high alarm limit (#542, ADR-077).
 *
 * `minimum`, `maximum`, `step`, `fractionDigits` and `pattern` are a `RangeSpec`'s. Low is strictly below high, and
 * the editor never moves one limit because of an edit to the other.
 */
struct LimitSpec {
    std::string_view requirement{};  ///< required: the control writes an alarm limit
    std::string_view lowSource{};
    std::string_view highSource{};
    std::string_view colorToken{};
    std::int64_t     minimum{0};
    std::int64_t     maximum{0};
    std::int64_t     step{0};
    std::uint8_t     fractionDigits{0};
    std::string_view unitId{};
    std::string_view pattern{};

    [[nodiscard]] constexpr bool operator==(const LimitSpec&) const noexcept = default;
};

/// The grid and track of one limit, as the horizontal `Slider` it shares them with.
[[nodiscard]] constexpr RangeSpec limitRange(const LimitSpec& spec) noexcept {
    return RangeSpec{.kind           = RangeKind::Slider,
                     .requirement    = spec.requirement,
                     .source         = spec.lowSource,
                     .colorToken     = spec.colorToken,
                     .orientation    = Orientation::Horizontal,
                     .minimum        = spec.minimum,
                     .maximum        = spec.maximum,
                     .step           = spec.step,
                     .fractionDigits = spec.fractionDigits,
                     .unitId         = spec.unitId,
                     .pattern        = spec.pattern};
}

/// The parts of the control, in part order: the two limits, then the two answers of an edit.
enum class LimitPart : std::uint8_t { Low, High, Cancel, Confirm };
inline constexpr std::size_t limitParts = 4;

/// The fixed words a `LimitEditor` shows. Every approved text package of a screen holding one carries them all.
enum class LimitWord : std::uint8_t { Low, High, NewLow, NewHigh, Crossed, Cancel, Confirm };
inline constexpr std::array<LimitWord, 7> limitWords{LimitWord::Low,     LimitWord::High,   LimitWord::NewLow,  LimitWord::NewHigh,
                                                     LimitWord::Crossed, LimitWord::Cancel, LimitWord::Confirm};

[[nodiscard]] constexpr std::string_view limitWordKey(LimitWord word) noexcept {
    switch (word) {
        case LimitWord::Low:     return "STR-LIMIT-LOW";
        case LimitWord::High:    return "STR-LIMIT-HIGH";
        case LimitWord::NewLow:  return "STR-LIMIT-NEW-LOW";
        case LimitWord::NewHigh: return "STR-LIMIT-NEW-HIGH";
        case LimitWord::Crossed: return "STR-LIMIT-CROSSED";
        case LimitWord::Cancel:  return "STR-LIMIT-CANCEL";
        case LimitWord::Confirm: return "STR-LIMIT-CONFIRM";
    }
    return {};
}

// The one internal arrangement: the high limit's band on top and the low one's below it (higher is up), a status row
// for the value proposed or the refusal, and the answers of `QuantityInput` at the bottom.
inline constexpr std::int32_t limitStatusHeight = 24;
inline constexpr std::int32_t limitLeastBand    = 56;  ///< readout, gap, a 24px track and the two insets

[[nodiscard]] constexpr std::int32_t limitBandHeight(NodeRect bounds) noexcept {
    return (bounds.height - limitStatusHeight - quantityButtonHeight - 2 * quantityInset) / 2;
}

/// The whole area of one limit: its word, its value in force and its track.
[[nodiscard]] constexpr NodeRect limitBand(NodeRect bounds, LimitSide side) noexcept {
    const std::int32_t height = limitBandHeight(bounds);
    return {.x = bounds.x, .y = bounds.y + (side == LimitSide::High ? 0 : height), .width = bounds.width, .height = height};
}

/// Where the limit's own word is, at the start of its readout row.
[[nodiscard]] constexpr NodeRect limitLabel(const LimitSpec& spec, NodeRect bounds, LimitSide side) noexcept {
    const NodeRect readout = rangeReadout(limitRange(spec), limitBand(bounds, side), 0);
    return {.x = readout.x, .y = readout.y, .width = readout.width / 2, .height = readout.height};
}

/// Where the value in force is written, after the word.
[[nodiscard]] constexpr NodeRect limitValue(const LimitSpec& spec, NodeRect bounds, LimitSide side) noexcept {
    const NodeRect     readout = rangeReadout(limitRange(spec), limitBand(bounds, side), 0);
    const std::int32_t from    = readout.width / 2 + rangeGap;
    return {.x = readout.x + from, .y = readout.y, .width = readout.width - from, .height = readout.height};
}

[[nodiscard]] constexpr NodeRect limitTrack(const LimitSpec& spec, NodeRect bounds, LimitSide side) noexcept {
    return rangeTrack(limitRange(spec), limitBand(bounds, side), 0);
}

[[nodiscard]] constexpr NodeRect limitThumb(const LimitSpec& spec, NodeRect bounds, LimitSide side, std::int64_t value) noexcept {
    return rangeThumb(limitRange(spec), limitBand(bounds, side), 0, spec.step > 0 ? (value - spec.minimum) / spec.step : 0);
}

/// The status row below the two bands.
[[nodiscard]] constexpr NodeRect limitStatus(NodeRect bounds) noexcept {
    return {.x = bounds.x + quantityInset, .y = bounds.y + 2 * limitBandHeight(bounds), .width = bounds.width - 2 * quantityInset,
            .height = limitStatusHeight};
}

/// The mark of a refusal, at the start of the status row.
[[nodiscard]] constexpr NodeRect limitMark(NodeRect bounds) noexcept {
    const NodeRect row = limitStatus(bounds);
    return {.x = row.x, .y = row.y + (row.height - quantityMarkSide) / 2, .width = quantityMarkSide, .height = quantityMarkSide};
}

/// The refusal's words, after its mark.
[[nodiscard]] constexpr NodeRect limitRefusalWord(NodeRect bounds) noexcept {
    const NodeRect     row  = limitStatus(bounds);
    const std::int32_t from = quantityMarkSide + quantityGap;
    return {.x = row.x + from, .y = row.y, .width = row.width - from, .height = row.height};
}

/// The word naming what is proposed (`New high limit`).
[[nodiscard]] constexpr NodeRect limitProposalWord(NodeRect bounds) noexcept {
    const NodeRect row = limitStatus(bounds);
    return {.x = row.x, .y = row.y, .width = row.width / 2, .height = row.height};
}

/// The proposed value with its unit, after that word.
[[nodiscard]] constexpr NodeRect limitProposalValue(NodeRect bounds) noexcept {
    const NodeRect     row  = limitStatus(bounds);
    const std::int32_t from = row.width / 2 + rangeGap;
    return {.x = row.x + from, .y = row.y, .width = row.width - from, .height = row.height};
}

/// Part `part` as the control draws it: a limit's band, or the face of an answer.
[[nodiscard]] constexpr NodeRect limitPartArea(NodeRect bounds, std::size_t part) noexcept {
    if (part < 2) {
        return limitBand(bounds, part == 1 ? LimitSide::High : LimitSide::Low);
    }
    return part == 2 ? quantityCancelFace(bounds) : quantityConfirmFace(bounds);
}

/// Whether the node holds both tracks, with a pixel of travel per grid step, the status row and the answers.
[[nodiscard]] constexpr bool limitFits(const LimitSpec& spec, NodeRect bounds) noexcept {
    return limitBandHeight(bounds) >= limitLeastBand && quantityAnswerWidth(bounds) >= quantityLeastButton
           && rangeFits(limitRange(spec), limitBand(bounds, LimitSide::Low));
}

/// Which of the three selection controls a `SelectionSpec` is (#486). `Unspecified` leads for
/// `ClockFormat`'s reason.
enum class SelectionKind : std::uint8_t {
    Unspecified,
    Dropdown,
    WheelPicker,
    OptionList,
};

/// The dictionary name of a selection control, empty for `Unspecified` or an out-of-range cast.
[[nodiscard]] constexpr std::string_view toWire(SelectionKind kind) noexcept {
    switch (kind) {
        case SelectionKind::Dropdown:
            return "Dropdown";
        case SelectionKind::WheelPicker:
            return "WheelPicker";
        case SelectionKind::OptionList:
            return "OptionList";
        case SelectionKind::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<SelectionKind> selectionKindFromWire(std::string_view wire) noexcept {
    for (const SelectionKind kind : {SelectionKind::Dropdown, SelectionKind::WheelPicker, SelectionKind::OptionList}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// Whether an `OptionList` takes one entry or several. `Dropdown` and `WheelPicker` take one.
enum class SelectionMode : std::uint8_t {
    Unspecified,
    Single,
    Multiple,
};

[[nodiscard]] constexpr std::string_view toWire(SelectionMode mode) noexcept {
    switch (mode) {
        case SelectionMode::Single:
            return "Single";
        case SelectionMode::Multiple:
            return "Multiple";
        case SelectionMode::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<SelectionMode> selectionModeFromWire(std::string_view wire) noexcept {
    for (const SelectionMode mode : {SelectionMode::Single, SelectionMode::Multiple}) {
        if (toWire(mode) == wire) {
            return mode;
        }
    }
    return std::nullopt;
}

/// The most options one list may carry, so a set of chosen entries is one 32-bit mask.
inline constexpr std::size_t maxSelectionOptions = 32;
/// The most rows a list may show at once.
inline constexpr std::size_t maxVisibleRows = 8;

/**
 * @brief A choice from a closed list that writes device state (#486, ADR-043).
 *
 * `keys` is the list. `visibleRows` is how many entries are shown at once: the page of an
 * `OptionList` or an open `Dropdown`, and the odd window of a `WheelPicker`, whose centre row is the
 * selection. `mode` and `maxSelected` are an `OptionList`'s; the other two kinds are `Single`.
 * `popup` is where a `Dropdown` opens, in surface pixels, and empty for the other kinds. Nothing
 * here is the chosen value: that is the host's.
 */
struct SelectionSpec {
    SelectionKind                     kind{SelectionKind::Unspecified};
    std::string_view                  requirement{};   ///< required: the control writes device state
    std::string_view                  source{};
    std::string_view                  colorToken{};    ///< the face; words and marks take the ink paired with it
    SelectionMode                     mode{SelectionMode::Unspecified};
    std::uint8_t                      maxSelected{0};  ///< only for `Multiple`; 0 otherwise
    std::uint8_t                      visibleRows{0};
    NodeRect                          popup{};
    std::span<const std::string_view> keys{};
    TransitionSpec                    transition{};  ///< how a page change is shown; an `OptionList`'s only (#531)
    std::string_view                  animationRequirement{};  ///< what asks for it; required on a critical node

    [[nodiscard]] constexpr bool operator==(const SelectionSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && colorToken == other.colorToken && mode == other.mode
               && maxSelected == other.maxSelected && visibleRows == other.visibleRows && popup == other.popup && std::ranges::equal(keys, other.keys)
               && transition == other.transition && animationRequirement == other.animationRequirement;
    }
};

// The geometry inside a selection control, governed for the choice controls' reason.
inline constexpr std::int32_t selectionButtonHeight = choiceCellHeight;  ///< a paging or step button's height
inline constexpr std::int32_t selectionRowHeight    = choiceCellHeight;  ///< the least height of one row
/// The least width of a row: its mark, and at least a pixel of word.
inline constexpr std::int32_t selectionRowWidth = choiceMarkExtent + choiceGap + 2 * choiceInset + 1;

/// Whether the number of visible rows is one the kind takes: odd on a wheel, so one row is centred.
[[nodiscard]] constexpr bool selectionRowsConsistent(SelectionKind kind, std::size_t visibleRows) noexcept {
    return visibleRows >= 1 && visibleRows <= maxVisibleRows && (kind != SelectionKind::WheelPicker || visibleRows % 2 == 1);
}

/// Whether the list is longer than what it shows, so it has paging buttons. A wheel never pages.
[[nodiscard]] constexpr bool selectionPaged(const SelectionSpec& spec) noexcept {
    return spec.kind != SelectionKind::WheelPicker && spec.keys.size() > spec.visibleRows;
}

/// Where a `Dropdown` of these dimensions opens: under its node, or over it where the surface has no
/// room under. Nothing where neither holds the whole list, which is a build error.
[[nodiscard]] constexpr std::optional<NodeRect>
dropdownPopup(NodeRect bounds, std::size_t options, std::size_t visibleRows, std::int32_t surfaceHeight) noexcept {
    const std::int64_t height = static_cast<std::int64_t>(bounds.height) * static_cast<std::int64_t>(visibleRows)
                                + (options > visibleRows ? selectionButtonHeight : 0);
    if (height <= 0) {
        return std::nullopt;
    }
    if (static_cast<std::int64_t>(bounds.y) + bounds.height + height <= surfaceHeight) {
        return NodeRect{.x = bounds.x, .y = bounds.y + bounds.height, .width = bounds.width, .height = static_cast<std::int32_t>(height)};
    }
    if (static_cast<std::int64_t>(bounds.y) - height >= 0) {
        return NodeRect{.x = bounds.x, .y = static_cast<std::int32_t>(bounds.y - height), .width = bounds.width, .height = static_cast<std::int32_t>(height)};
    }
    return std::nullopt;
}

/// The area the rows divide between them.
[[nodiscard]] constexpr NodeRect selectionRows(const SelectionSpec& spec, NodeRect bounds) noexcept {
    if (spec.kind == SelectionKind::WheelPicker) {
        return NodeRect{.x = bounds.x, .y = bounds.y + selectionButtonHeight, .width = bounds.width, .height = bounds.height - 2 * selectionButtonHeight};
    }
    const NodeRect area = spec.kind == SelectionKind::Dropdown ? spec.popup : bounds;
    return NodeRect{.x = area.x, .y = area.y, .width = area.width, .height = area.height - (selectionPaged(spec) ? selectionButtonHeight : 0)};
}

/// The rectangle of visible row `row`, which must be below `visibleRows`.
[[nodiscard]] constexpr NodeRect selectionRow(const SelectionSpec& spec, NodeRect bounds, std::size_t row) noexcept {
    const NodeRect     area  = selectionRows(spec, bounds);
    const std::int64_t count = spec.visibleRows > 0 ? spec.visibleRows : 1;
    const auto         from  = static_cast<std::int32_t>(area.height * static_cast<std::int64_t>(row) / count);
    const auto         to    = static_cast<std::int32_t>(area.height * static_cast<std::int64_t>(row + 1) / count);
    return NodeRect{.x = area.x, .y = area.y + from, .width = area.width, .height = to - from};
}

/// A paging button (`OptionList`, open `Dropdown`) or a step button (`WheelPicker`): `forward` is the
/// right half of the pager, or the strip under the wheel.
[[nodiscard]] constexpr NodeRect selectionButton(const SelectionSpec& spec, NodeRect bounds, bool forward) noexcept {
    if (spec.kind == SelectionKind::WheelPicker) {
        return NodeRect{.x      = bounds.x,
                        .y      = forward ? bounds.y + bounds.height - selectionButtonHeight : bounds.y,
                        .width  = bounds.width,
                        .height = selectionButtonHeight};
    }
    const NodeRect     area = spec.kind == SelectionKind::Dropdown ? spec.popup : bounds;
    const std::int32_t half = area.width / 2;
    return NodeRect{.x      = forward ? area.x + half : area.x,
                    .y      = area.y + area.height - selectionButtonHeight,
                    .width  = forward ? area.width - half : half,
                    .height = selectionButtonHeight};
}

/// Where a row, and a closed `Dropdown`'s face, write their word. One width for both, so each key is
/// budgeted once and fits wherever it is shown.
[[nodiscard]] constexpr NodeRect selectionLabel(NodeRect row, bool face) noexcept {
    const std::int32_t left = row.x + choiceInset + (face ? 0 : choiceMarkExtent + choiceGap);
    return NodeRect{.x      = left,
                    .y      = row.y + choiceInset,
                    .width  = row.width - 2 * choiceInset - choiceMarkExtent - choiceGap,
                    .height = row.height - 2 * choiceInset};
}

/// Whether the node (and a `Dropdown`'s popup) can hold the rows and buttons.
[[nodiscard]] constexpr bool selectionFits(const SelectionSpec& spec, NodeRect bounds) noexcept {
    if (spec.visibleRows == 0 || bounds.width < selectionRowWidth || bounds.height < selectionRowHeight) {
        return false;
    }
    if (selectionPaged(spec) && bounds.width < 2 * selectionButtonHeight) {
        return false;
    }
    if (spec.kind == SelectionKind::Dropdown) {
        return true;  // every popup row is as high as the node
    }
    const NodeRect rows = selectionRows(spec, bounds);
    return rows.height >= static_cast<std::int32_t>(spec.visibleRows) * selectionRowHeight;
}

// ---------------------------------------------------------------------------
// Date and time entry (#489, ADR-055)
// ---------------------------------------------------------------------------

/// A day of the proleptic Gregorian calendar, the only calendar system in scope.
struct CivilDate {
    std::int32_t year{0};
    std::uint8_t month{0};
    std::uint8_t day{0};

    [[nodiscard]] constexpr auto operator<=>(const CivilDate&) const noexcept = default;
};

/// The days of a month, 0 for a month that does not exist.
[[nodiscard]] constexpr std::uint8_t daysInMonth(std::int32_t year, std::uint8_t month) noexcept {
    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2) {
        return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0) ? 29 : 28;
    }
    return month == 4 || month == 6 || month == 9 || month == 11 ? 30 : 31;
}

/// Whether the date exists and its year has four digits or fewer.
[[nodiscard]] constexpr bool validDate(const CivilDate& date) noexcept {
    return date.year >= 1 && date.year <= 9999 && date.day >= 1 && date.day <= daysInMonth(date.year, date.month);
}

/// `YYYYMMDD` as one integer, which is how a scenario and a press carry a date.
[[nodiscard]] constexpr std::int64_t encodeDate(const CivilDate& date) noexcept {
    return std::int64_t{date.year} * 10000 + std::int64_t{date.month} * 100 + date.day;
}

/// The date `YYYYMMDD` names, or nothing where it names none.
[[nodiscard]] constexpr std::optional<CivilDate> decodeDate(std::int64_t encoded) noexcept {
    if (encoded < 10101 || encoded > 99991231) {
        return std::nullopt;
    }
    const CivilDate date{.year  = static_cast<std::int32_t>(encoded / 10000),
                         .month = static_cast<std::uint8_t>(encoded / 100 % 100),
                         .day   = static_cast<std::uint8_t>(encoded % 100)};
    return validDate(date) ? std::optional{date} : std::nullopt;
}

/// The date `YYYY-MM-DD` names, or nothing where it is not that shape or names no day (`MEDUI-E033`).
[[nodiscard]] constexpr std::optional<CivilDate> dateFromWire(std::string_view text) noexcept {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return std::nullopt;
    }
    std::int64_t encoded = 0;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (index == 4 || index == 7) {
            continue;
        }
        if (text[index] < '0' || text[index] > '9') {
            return std::nullopt;
        }
        encoded = encoded * 10 + (text[index] - '0');
    }
    return decodeDate(encoded);
}

/// Which of the three controls a `DateTimeSpec` is. `Unspecified` leads for `ClockFormat`'s reason.
enum class DateTimeKind : std::uint8_t {
    Unspecified,
    DatePicker,
    TimePicker,
    Calendar,
};

[[nodiscard]] constexpr std::string_view toWire(DateTimeKind kind) noexcept {
    switch (kind) {
        case DateTimeKind::DatePicker:
            return "DatePicker";
        case DateTimeKind::TimePicker:
            return "TimePicker";
        case DateTimeKind::Calendar:
            return "Calendar";
        case DateTimeKind::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DateTimeKind> dateTimeKindFromWire(std::string_view wire) noexcept {
    for (const DateTimeKind kind : {DateTimeKind::DatePicker, DateTimeKind::TimePicker, DateTimeKind::Calendar}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// One field of a picker. The order of the enumerators is not the order of any locale.
enum class DateField : std::uint8_t {
    Day,
    Month,
    Year,
    Hour,
    Minute,
};
inline constexpr std::size_t dateFieldCount = 5;

/**
 * @brief What one approved locale decides for a date control, resolved at build time.
 *
 * Copied into the compiled screen as a keyboard's keys are: the device picks the entry its bound text
 * locale names, and computes neither an order nor a first day.
 */
struct DateLocale {
    std::string_view         locale{};
    std::uint8_t             firstWeekday{0};  ///< the leftmost column of a month, 0 for Monday
    std::array<DateField, 3> order{DateField::Day, DateField::Month, DateField::Year};  ///< a `DatePicker`'s columns

    [[nodiscard]] constexpr bool operator==(const DateLocale&) const noexcept = default;
};

/**
 * @brief A date or a time the operator enters (#489, ADR-055).
 *
 * Nothing here is the entered value: that is the host's, and no clock is read. `minDate` and `maxDate`
 * bound a `DatePicker` and a `Calendar`; `stepMinutes` is a `TimePicker`'s.
 */
struct DateTimeSpec {
    DateTimeKind                kind{DateTimeKind::Unspecified};
    std::string_view            requirement{};  ///< required: the control writes device state
    std::string_view            source{};
    std::string_view            colorToken{};
    ClockFormat                 format{ClockFormat::Unspecified};  ///< a picker's; `Unspecified` on a `Calendar`
    CivilDate                   minDate{};
    CivilDate                   maxDate{};
    std::uint8_t                stepMinutes{0};
    std::span<const DateLocale> locales{};

    [[nodiscard]] constexpr const DateLocale* find(std::string_view locale) const noexcept {
        for (const DateLocale& candidate : locales) {
            if (candidate.locale == locale) {
                return &candidate;
            }
        }
        return nullptr;
    }

    [[nodiscard]] constexpr bool operator==(const DateTimeSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && colorToken == other.colorToken
               && format == other.format && minDate == other.minDate && maxDate == other.maxDate && stepMinutes == other.stepMinutes
               && std::ranges::equal(locales, other.locales);
    }
};

/// Whether `format` is one a control of this kind takes. A `Calendar` takes none.
[[nodiscard]] constexpr bool dateTimeFormat(DateTimeKind kind, ClockFormat format) noexcept {
    if (kind == DateTimeKind::DatePicker) {
        return format == ClockFormat::DateNumeric || format == ClockFormat::DateAbbreviated || format == ClockFormat::DateFull;
    }
    if (kind == DateTimeKind::TimePicker) {
        return format == ClockFormat::TimeSeconds || format == ClockFormat::Time12;
    }
    return kind == DateTimeKind::Calendar && format == ClockFormat::Unspecified;
}

/// Whether the minute grid is one a `TimePicker` takes: whole minutes dividing the hour.
[[nodiscard]] constexpr bool timeStepConsistent(std::int64_t minutes) noexcept {
    return minutes >= 1 && minutes <= 60 && 60 % minutes == 0;
}

// The geometry inside a date control, governed so a press and a pixel cannot disagree.
//
// A picker is five equal rows: the whole value as the locale writes it, then one column per field with
// its name, a button that increases it, its value and a button that decreases it. A `Calendar` is eight:
// the month between its two buttons, the weekday names, and six weeks of seven days.
inline constexpr std::size_t pickerRows      = 5;
inline constexpr std::size_t calendarRows    = 8;
inline constexpr std::size_t calendarColumns = 7;
inline constexpr std::size_t calendarCells   = 42;
inline constexpr std::size_t calendarBack    = 0;  ///< the part showing the previous month
inline constexpr std::size_t calendarForward = 1;  ///< the part showing the next month
inline constexpr std::size_t calendarFirstDayPart = 2;

[[nodiscard]] constexpr std::size_t pickerColumns(DateTimeKind kind) noexcept {
    return kind == DateTimeKind::DatePicker ? 3U : 2U;
}

/// The `index`th of `count` equal slices of a length.
[[nodiscard]] constexpr std::int32_t sliceAt(std::int32_t length, std::size_t index, std::size_t count) noexcept {
    return static_cast<std::int32_t>(static_cast<std::int64_t>(length) * static_cast<std::int64_t>(index) / static_cast<std::int64_t>(count));
}

/// Row `row` of `rows`, columns `[column, column + span)` of `columns`.
[[nodiscard]] constexpr NodeRect
gridCell(NodeRect bounds, std::size_t row, std::size_t rows, std::size_t column, std::size_t columns, std::size_t span = 1) noexcept {
    const std::int32_t left = sliceAt(bounds.width, column, columns);
    const std::int32_t top  = sliceAt(bounds.height, row, rows);
    return NodeRect{.x      = bounds.x + left,
                    .y      = bounds.y + top,
                    .width  = sliceAt(bounds.width, column + span, columns) - left,
                    .height = sliceAt(bounds.height, row + 1, rows) - top};
}

/// What a picker's step asks, whatever the locale drew where: `2 * field` decreases a field and
/// `2 * field + 1` increases it, `field` counting Day, Month, Year or Hour, Minute. A press carries it as
/// `PressAction::value`; `PressAction::option` is the target pressed, `2 * column + increase`.
[[nodiscard]] constexpr DateField pickerFieldOf(DateTimeKind kind, std::size_t part) noexcept {
    const std::size_t base = kind == DateTimeKind::TimePicker ? static_cast<std::size_t>(DateField::Hour) : 0U;
    return static_cast<DateField>(base + part / 2);
}
[[nodiscard]] constexpr std::size_t pickerPart(DateField field, bool increase) noexcept {
    const auto index = static_cast<std::size_t>(field);
    return 2 * (index >= 3 ? index - 3 : index) + (increase ? 1U : 0U);
}

/// The field a locale puts in column `column`.
[[nodiscard]] constexpr DateField pickerFieldAt(DateTimeKind kind, const DateLocale& locale, std::size_t column) noexcept {
    if (kind == DateTimeKind::TimePicker) {
        return column == 0 ? DateField::Hour : DateField::Minute;
    }
    return locale.order[column < 3 ? column : 2];
}

/// The press target of a picker's button in column `column`.
[[nodiscard]] constexpr NodeRect pickerButton(DateTimeKind kind, NodeRect bounds, std::size_t column, bool increase) noexcept {
    return gridCell(bounds, increase ? 2 : 4, pickerRows, column, pickerColumns(kind));
}

/// The press target of a `Calendar` part: its two month buttons, then its 42 day cells.
[[nodiscard]] constexpr NodeRect calendarPart(NodeRect bounds, std::size_t part) noexcept {
    if (part == calendarBack || part == calendarForward) {
        return gridCell(bounds, 0, calendarRows, part == calendarBack ? 0 : calendarColumns - 1, calendarColumns);
    }
    const std::size_t cell = part - calendarFirstDayPart;
    return gridCell(bounds, 2 + cell / calendarColumns, calendarRows, cell % calendarColumns, calendarColumns);
}

/// How many parts a date control has.
[[nodiscard]] constexpr std::size_t dateTimeParts(DateTimeKind kind) noexcept {
    return kind == DateTimeKind::Calendar ? calendarFirstDayPart + calendarCells : 2 * pickerColumns(kind);
}

/// The rectangle of a part. A picker's columns have the same rectangles in every locale; which field a
/// column holds is the locale's, so this answers for the column the part's index names.
[[nodiscard]] constexpr NodeRect dateTimePartArea(DateTimeKind kind, NodeRect bounds, std::size_t part) noexcept {
    if (kind == DateTimeKind::Calendar) {
        return calendarPart(bounds, part);
    }
    return pickerButton(kind, bounds, part / 2, part % 2 == 1);
}

/// Whether every row and column is at least as large as a control's smallest cell.
[[nodiscard]] constexpr bool dateTimeFits(DateTimeKind kind, NodeRect bounds) noexcept {
    const std::size_t rows    = kind == DateTimeKind::Calendar ? calendarRows : pickerRows;
    const std::size_t columns = kind == DateTimeKind::Calendar ? calendarColumns : pickerColumns(kind);
    return bounds.width >= static_cast<std::int32_t>(columns) * choiceCellHeight
           && bounds.height >= static_cast<std::int32_t>(rows) * choiceCellHeight;
}

/**
 * @brief The payload of one compiled node: exactly one component's spec.
 *
 * `std::variant` rather than a hand-rolled union, and accessed only through `std::holds_alternative`
 * and `std::get_if`. Both are `noexcept` and `constexpr`; `std::get` is deliberately never used
 * anywhere in this module or its consumers, because it throws on the wrong alternative and ADR-005
 * does not allow a governed type to have a throwing accessor as its natural spelling.
 *
 * The alternative order is *not* a wire contract. Nothing serialises the index: the emitter writes
 * the component's dictionary name, which `kindName()` returns, so an alternative may be added
 * without renumbering an artifact.
 */
/// Where an `IconButton` puts its label relative to its symbol (#487). `End` is logical: the end of
/// the reading direction, never "right".
enum class LabelPlacement : std::uint8_t {
    Unspecified,
    Below,
    End,
};

[[nodiscard]] constexpr std::string_view toWire(LabelPlacement placement) noexcept {
    switch (placement) {
        case LabelPlacement::Below:
            return "Below";
        case LabelPlacement::End:
            return "End";
        case LabelPlacement::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<LabelPlacement> labelPlacementFromWire(std::string_view wire) noexcept {
    if (wire == "Below") {
        return LabelPlacement::Below;
    }
    if (wire == "End") {
        return LabelPlacement::End;
    }
    return std::nullopt;
}

/**
 * @brief A button identified by a symbol **and** a word (#487, ADR-044).
 *
 * The symbol's geometry is copied from a baked symbol package, as an `Icon`'s is (ADR-036), at the
 * largest baked size that fits the area `iconButtonIconArea()` gives it.
 */
struct IconButtonSpec {
    std::string_view          labelKey{};  ///< required: a control is never identified by a glyph alone
    std::string_view          colorToken{};
    std::string_view          source{};
    std::string_view          requirement{};  ///< optional, as on a `Button`
    LabelPlacement            placement{LabelPlacement::Unspecified};
    std::string_view          iconId{};
    bool                      directional{false};
    std::uint16_t             iconWidth{0};
    std::uint16_t             iconHeight{0};
    std::span<const IconRect> rects{};
    HoldRepeat                repeat{};
    NavigationSpec            navigation{};  ///< local extension (#529)

    [[nodiscard]] constexpr bool operator==(const IconButtonSpec& other) const noexcept {
        return labelKey == other.labelKey && colorToken == other.colorToken && source == other.source && requirement == other.requirement
               && placement == other.placement && iconId == other.iconId && directional == other.directional && iconWidth == other.iconWidth
               && iconHeight == other.iconHeight && repeat == other.repeat && navigation == other.navigation && std::ranges::equal(rects, other.rects);
    }
};

/// Where an `IconButton`'s symbol may be: the upper half under `Below`, a square at the start under `End`.
[[nodiscard]] constexpr NodeRect iconButtonIconArea(NodeRect bounds, LabelPlacement placement) noexcept {
    if (placement == LabelPlacement::End) {
        return NodeRect{.x      = bounds.x + choiceInset,
                        .y      = bounds.y + choiceInset,
                        .width  = bounds.height - 2 * choiceInset,
                        .height = bounds.height - 2 * choiceInset};
    }
    return NodeRect{.x      = bounds.x + choiceInset,
                    .y      = bounds.y + choiceInset,
                    .width  = bounds.width - 2 * choiceInset,
                    .height = bounds.height / 2 - choiceInset};
}

/// Where an `IconButton` writes its word, and the box the compiler budgets it against.
[[nodiscard]] constexpr NodeRect iconButtonLabel(NodeRect bounds, LabelPlacement placement) noexcept {
    if (placement == LabelPlacement::End) {
        return NodeRect{.x      = bounds.x + bounds.height,
                        .y      = bounds.y + choiceInset,
                        .width  = bounds.width - bounds.height - choiceInset,
                        .height = bounds.height - 2 * choiceInset};
    }
    return NodeRect{.x      = bounds.x + choiceInset,
                    .y      = bounds.y + bounds.height / 2,
                    .width  = bounds.width - 2 * choiceInset,
                    .height = bounds.height - bounds.height / 2 - choiceInset};
}

/// The rectangle an `IconButton`'s symbol is drawn in: its baked size, centred in its area.
[[nodiscard]] constexpr NodeRect iconButtonIcon(const IconButtonSpec& spec, NodeRect bounds) noexcept {
    const NodeRect area = iconButtonIconArea(bounds, spec.placement);
    return NodeRect{.x      = area.x + (area.width - spec.iconWidth) / 2,
                    .y      = area.y + (area.height - spec.iconHeight) / 2,
                    .width  = spec.iconWidth,
                    .height = spec.iconHeight};
}

/// Whether the node holds the symbol and has room left for the word.
[[nodiscard]] constexpr bool iconButtonFits(const IconButtonSpec& spec, NodeRect bounds) noexcept {
    const NodeRect area  = iconButtonIconArea(bounds, spec.placement);
    const NodeRect label = iconButtonLabel(bounds, spec.placement);
    return spec.iconWidth > 0 && spec.iconHeight > 0 && spec.iconWidth <= area.width && spec.iconHeight <= area.height && label.width > 0 && label.height > 0;
}

// ===========================================================================
// Device status (#546, ADR-081)
// ===========================================================================

/// The closed set `device_status`: which part of the device a `DeviceStatus` reports. It fixes no state list
/// (ADR-081 decision 2). `Unspecified` leads for `ClockFormat`'s reason.
enum class DeviceStatusKind : std::uint8_t { Unspecified, Battery, Mains, Connectivity, SignalQuality, Storage };

inline constexpr std::array<DeviceStatusKind, 5> deviceStatusKinds{DeviceStatusKind::Battery,
                                                                   DeviceStatusKind::Mains,
                                                                   DeviceStatusKind::Connectivity,
                                                                   DeviceStatusKind::SignalQuality,
                                                                   DeviceStatusKind::Storage};

[[nodiscard]] constexpr std::string_view toWire(DeviceStatusKind kind) noexcept {
    switch (kind) {
        case DeviceStatusKind::Battery:
            return "Battery";
        case DeviceStatusKind::Mains:
            return "Mains";
        case DeviceStatusKind::Connectivity:
            return "Connectivity";
        case DeviceStatusKind::SignalQuality:
            return "SignalQuality";
        case DeviceStatusKind::Storage:
            return "Storage";
        case DeviceStatusKind::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DeviceStatusKind> deviceStatusKindFromWire(std::string_view wire) noexcept {
    for (const DeviceStatusKind kind : deviceStatusKinds) {
        if (wire == toWire(kind)) {
            return kind;
        }
    }
    return std::nullopt;
}

/// The most states one `DeviceStatus` carries. Each copies a symbol's geometry into the screen.
inline constexpr std::size_t maxDeviceStates = 8;

/// The symbol of one state, copied from a baked symbol package as an `Icon`'s is (ADR-036).
struct DeviceStatusSymbol {
    std::string_view          iconId{};
    bool                      directional{false};  ///< only a directional symbol is reflected (ADR-056)
    std::uint16_t             width{0};
    std::uint16_t             height{0};
    std::span<const IconRect> rects{};

    [[nodiscard]] constexpr bool operator==(const DeviceStatusSymbol& other) const noexcept {
        return iconId == other.iconId && directional == other.directional && width == other.width && height == other.height
               && std::ranges::equal(rects, other.rects);
    }
};

/**
 * @brief A device status: one bound index selects a state's symbol, word and tint together (#546, ADR-081).
 *
 * `stateKeys` and `symbols` have one entry per state. `colorTokens` is empty - every state's face is
 * `deviceStatusNeutralToken` - or has one token per state.
 */
struct DeviceStatusSpec {
    std::string_view                    requirement{};
    std::string_view                    source{};
    DeviceStatusKind                    kind{DeviceStatusKind::Unspecified};
    std::span<const std::string_view>   stateKeys{};
    std::span<const DeviceStatusSymbol> symbols{};
    std::span<const std::string_view>   colorTokens{};

    [[nodiscard]] constexpr bool operator==(const DeviceStatusSpec& other) const noexcept {
        return requirement == other.requirement && source == other.source && kind == other.kind && std::ranges::equal(stateKeys, other.stateKeys)
               && std::ranges::equal(symbols, other.symbols) && std::ranges::equal(colorTokens, other.colorTokens);
    }
};

/// The face with no state shown, and of every state of a node that declares no `colors`.
inline constexpr std::string_view deviceStatusNeutralToken = "Theme.Colors.Neutral";

/// The face token of `state`; the neutral one for an index outside the declared tints.
[[nodiscard]] constexpr std::string_view deviceStatusToken(const DeviceStatusSpec& spec, std::size_t state) noexcept {
    return state < spec.colorTokens.size() ? spec.colorTokens[state] : deviceStatusNeutralToken;
}

/// Where a `DeviceStatus` draws its symbol and its word: an `IconButton`'s split with its label at the end.
[[nodiscard]] constexpr NodeRect deviceStatusIconArea(NodeRect bounds) noexcept {
    return iconButtonIconArea(bounds, LabelPlacement::End);
}
[[nodiscard]] constexpr NodeRect deviceStatusLabel(NodeRect bounds) noexcept {
    return iconButtonLabel(bounds, LabelPlacement::End);
}

/// The rectangle a state's symbol is drawn in: its baked size, centred in the symbol area. Never scaled.
[[nodiscard]] constexpr NodeRect deviceStatusSymbol(const DeviceStatusSymbol& symbol, NodeRect bounds) noexcept {
    const NodeRect area = deviceStatusIconArea(bounds);
    return NodeRect{.x      = area.x + (area.width - symbol.width) / 2,
                    .y      = area.y + (area.height - symbol.height) / 2,
                    .width  = symbol.width,
                    .height = symbol.height};
}

/// Whether every rectangle of `symbol` has an extent and lies inside its own box, and the box is one a baked
/// symbol may have. `deviceStatusSymbolsLookAlike()` reads only a symbol this accepts.
[[nodiscard]] constexpr bool deviceStatusSymbolInGrid(const DeviceStatusSymbol& symbol) noexcept {
    if (symbol.width == 0 || symbol.height == 0 || symbol.width > maxIconExtent || symbol.height > maxIconExtent || symbol.rects.empty()
        || symbol.rects.size() > maxIconRects) {
        return false;
    }
    for (const IconRect& rect : symbol.rects) {
        if (rect.width == 0 || rect.height == 0 || rect.x + rect.width > symbol.width || rect.y + rect.height > symbol.height) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Whether two states' symbols can put the same picture on the screen (#546, ADR-081).
 *
 * Covered pixels are compared, never the rectangle lists: one drawing can be cut into rectangles in many ways, listed
 * in any order and overlapped. Each drawing is aligned on its own ink, so that a margin or a larger box around it is
 * not a difference. Both layouts are compared, because the right-to-left one reflects a `directional` symbol.
 *
 * Both symbols must pass `deviceStatusSymbolInGrid()`; one that does not is reported as alike, which refuses it.
 * Bounded: at most `maxIconRects` rectangles of `maxIconExtent` rows each, on the stack.
 */
[[nodiscard]] constexpr bool deviceStatusSymbolsLookAlike(const DeviceStatusSymbol& first, const DeviceStatusSymbol& second) noexcept {
    if (!deviceStatusSymbolInGrid(first) || !deviceStatusSymbolInGrid(second)) {
        return true;
    }
    using Ink = std::array<std::uint64_t, static_cast<std::size_t>(maxIconExtent)>;
    static_assert(maxIconExtent <= 64, "a row of ink is one 64-bit word");
    const auto inkOf = [](const DeviceStatusSymbol& symbol, bool reflected) noexcept {
        const auto left = [&](const IconRect& rect) noexcept {
            return reflected ? symbol.width - rect.x - rect.width : static_cast<int>(rect.x);
        };
        int minX = maxIconExtent;
        int minY = maxIconExtent;
        for (const IconRect& rect : symbol.rects) {
            minX = std::min(minX, left(rect));
            minY = std::min(minY, static_cast<int>(rect.y));
        }
        Ink ink{};
        for (const IconRect& rect : symbol.rects) {
            const std::uint64_t run  = rect.width >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << rect.width) - 1U;
            const std::uint64_t bits = run << (left(rect) - minX);
            for (int row = rect.y - minY; row < rect.y - minY + rect.height; ++row) {
                ink[static_cast<std::size_t>(row)] |= bits;
            }
        }
        return ink;
    };
    return inkOf(first, false) == inkOf(second, false) || inkOf(first, first.directional) == inkOf(second, second.directional);
}

// ===========================================================================
// Patient identification (#547, ADR-082)
// ===========================================================================

/// The closed set `patient_field`, in the order the banner draws its members whatever order a screen wrote them
/// in. The member set has had no clinical review (ADR-082 decision 2). `Unspecified` leads for `ClockFormat`'s
/// reason.
enum class PatientField : std::uint8_t { Unspecified, Name, DateOfBirth, Identifier };

inline constexpr std::array<PatientField, 3> patientFields{PatientField::Name, PatientField::DateOfBirth, PatientField::Identifier};

[[nodiscard]] constexpr std::string_view toWire(PatientField field) noexcept {
    switch (field) {
        case PatientField::Name:
            return "Name";
        case PatientField::DateOfBirth:
            return "DateOfBirth";
        case PatientField::Identifier:
            return "Identifier";
        case PatientField::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<PatientField> patientFieldFromWire(std::string_view wire) noexcept {
    for (const PatientField field : patientFields) {
        if (wire == toWire(field)) {
            return field;
        }
    }
    return std::nullopt;
}

/// The text keys the banner writes, which every approved text package of its screen must carry.
[[nodiscard]] constexpr std::string_view patientCaptionKey(PatientField field) noexcept {
    switch (field) {
        case PatientField::Name:
            return "STR-PATIENT-NAME";
        case PatientField::DateOfBirth:
            return "STR-PATIENT-BIRTHDATE";
        case PatientField::Identifier:
            return "STR-PATIENT-ID";
        case PatientField::Unspecified:
            return {};
    }
    return {};
}
inline constexpr std::string_view patientUnconfirmedKey = "STR-PATIENT-UNCONFIRMED";  ///< the values are shown, not confirmed
inline constexpr std::string_view patientUnavailableKey = "STR-PATIENT-UNAVAILABLE";  ///< no identity is shown

/// The face of a confirmed identity, and of one that is not confirmed or not shown.
inline constexpr std::string_view patientConfirmedToken = "Theme.Colors.Neutral";
inline constexpr std::string_view patientDoubtToken     = "Theme.Colors.Alert";

/// The cells of a date of birth, written `YYYY-MM-DD` in every locale.
inline constexpr std::size_t patientDateCells = 10;
/// The most cells of a name or an identifier: `maxFieldCells`, a name never being cut to fit.
inline constexpr std::size_t maxPatientCells = 64;
/// The least height of each of the banner's two rows.
inline constexpr std::int32_t patientLeastRow = 8;
/// The gap before the first column, between two, and before the status word.
inline constexpr std::int32_t patientColumnGap = 12;

/// One field of a banner: where its caption and value are, relative to the node, and what its value may hold.
/// The compiler measures `width` and `gridWidth` against every approved locale; the device lays nothing out.
struct PatientColumn {
    PatientField                              field{PatientField::Unspecified};
    std::uint8_t                              cells{0};  ///< the most characters a value may have, never cut
    std::int32_t                              x{0};
    std::int32_t                              width{0};
    std::int32_t                              gridWidth{0};  ///< the width of `cells` cells, which anchors a mirrored value
    std::span<const mdux::font::CharsetRange> charsetRanges{};  ///< empty for a date, which the device writes

    [[nodiscard]] constexpr bool operator==(const PatientColumn& other) const noexcept {
        return field == other.field && cells == other.cells && x == other.x && width == other.width && gridWidth == other.gridWidth
               && std::ranges::equal(charsetRanges, other.charsetRanges);
    }
};

/**
 * @brief The identity strip of a patient-data screen (#547, ADR-082).
 *
 * `columns` are in `patient_field` order and hold `Name` and at least one other identifier. The host binds the
 * values and says whether it has confirmed them; the status word has its own area after the columns, so no value
 * moves between a confirmed identity and an unconfirmed one.
 */
struct PatientBannerSpec {
    std::string_view               requirement{};
    std::string_view               source{};
    std::span<const PatientColumn> columns{};
    std::int32_t                   statusX{0};
    std::int32_t                   statusWidth{0};

    [[nodiscard]] constexpr bool operator==(const PatientBannerSpec& other) const noexcept {
        return requirement == other.requirement && source == other.source && std::ranges::equal(columns, other.columns) && statusX == other.statusX
               && statusWidth == other.statusWidth;
    }
};

/// A column's caption: the upper half of the banner. Not reflected; `facing()` does that for a mirrored node.
[[nodiscard]] constexpr NodeRect patientCaptionArea(const PatientColumn& column, NodeRect bounds) noexcept {
    return {.x = bounds.x + column.x, .y = bounds.y, .width = column.width, .height = bounds.height / 2};
}
/// A column's value: the lower half.
[[nodiscard]] constexpr NodeRect patientValueArea(const PatientColumn& column, NodeRect bounds) noexcept {
    return {.x = bounds.x + column.x, .y = bounds.y + bounds.height / 2, .width = column.width, .height = bounds.height - bounds.height / 2};
}
/// The word saying an identity is not confirmed or not shown.
[[nodiscard]] constexpr NodeRect patientStatusArea(const PatientBannerSpec& spec, NodeRect bounds) noexcept {
    return {.x = bounds.x + spec.statusX, .y = bounds.y, .width = spec.statusWidth, .height = bounds.height};
}

/// Whether the columns and the status area are ordered, disjoint and inside a node of this extent. Computed wide:
/// the numbers come from a file.
[[nodiscard]] constexpr bool patientBannerFits(const PatientBannerSpec& spec, NodeRect bounds) noexcept {
    if (bounds.height < 2 * patientLeastRow || bounds.width <= 0) {
        return false;
    }
    std::int64_t end = 0;
    for (const PatientColumn& column : spec.columns) {
        if (column.x < end || column.width <= 0 || column.gridWidth <= 0 || column.gridWidth > column.width) {
            return false;
        }
        end = static_cast<std::int64_t>(column.x) + column.width;
    }
    return spec.statusX >= end && spec.statusWidth > 0 && static_cast<std::int64_t>(spec.statusX) + spec.statusWidth <= bounds.width;
}

/// The most keys one `ButtonGroup` may carry.
inline constexpr std::size_t maxButtonGroupKeys = 32;
/// The gap kept between a key's face and the edge of its cell, so neighbouring keys read as two.
inline constexpr std::int32_t buttonGroupGap = 2;

/// A key matrix: one command per key, in reading order, `columns` to a row (#487, ADR-044).
struct ButtonGroupSpec {
    std::string_view                  colorToken{};
    std::string_view                  source{};
    std::string_view                  requirement{};  ///< optional, as on a `Button`
    std::uint8_t                      columns{0};
    std::span<const std::string_view> keys{};         ///< one text key per command

    [[nodiscard]] constexpr bool operator==(const ButtonGroupSpec& other) const noexcept {
        return colorToken == other.colorToken && source == other.source && requirement == other.requirement && columns == other.columns
               && std::ranges::equal(keys, other.keys);
    }
};

/// Whether `keys` and `columns` make a full matrix.
[[nodiscard]] constexpr bool buttonGroupShaped(std::size_t keys, std::size_t columns) noexcept {
    return keys >= 1 && keys <= maxButtonGroupKeys && columns >= 1 && keys % columns == 0;
}

/// The cell of key `key`: its press target. The cells partition the node, so no pixel of it belongs to
/// two keys or to none. The node itself for a matrix that is not shaped.
[[nodiscard]] constexpr NodeRect buttonGroupCell(const ButtonGroupSpec& spec, NodeRect bounds, std::size_t key) noexcept {
    if (!buttonGroupShaped(spec.keys.size(), spec.columns)) {
        return bounds;
    }
    const auto columns = static_cast<std::int64_t>(spec.columns);
    const auto rows    = static_cast<std::int64_t>(spec.keys.size()) / columns;
    const auto column  = static_cast<std::int64_t>(key) % columns;
    const auto row     = static_cast<std::int64_t>(key) / columns;
    const auto left    = static_cast<std::int32_t>(bounds.width * column / columns);
    const auto right   = static_cast<std::int32_t>(bounds.width * (column + 1) / columns);
    const auto top     = static_cast<std::int32_t>(bounds.height * row / rows);
    const auto bottom  = static_cast<std::int32_t>(bounds.height * (row + 1) / rows);
    return NodeRect{.x = bounds.x + left, .y = bounds.y + top, .width = right - left, .height = bottom - top};
}

/// The face a key is drawn as, and the box its word is budgeted against: its cell, pulled in from each
/// neighbour. Edges on the node's own edge stay there, so the faces together span the node exactly.
[[nodiscard]] constexpr NodeRect buttonGroupFace(NodeRect cell, NodeRect bounds) noexcept {
    const std::int32_t left   = cell.x > bounds.x ? buttonGroupGap : 0;
    const std::int32_t top    = cell.y > bounds.y ? buttonGroupGap : 0;
    const std::int32_t right  = cell.x + cell.width < bounds.x + bounds.width ? buttonGroupGap : 0;
    const std::int32_t bottom = cell.y + cell.height < bounds.y + bounds.height ? buttonGroupGap : 0;
    return NodeRect{.x = cell.x + left, .y = cell.y + top, .width = cell.width - left - right, .height = cell.height - top - bottom};
}

// ## Scalar indicators (#490, ADR-045)
//
// A quantity against a declared range. Values are fixed-point integers, as a range control's are
// (ADR-038), so a non-finite value cannot be written at all and no device compares floating-point
// numbers. The geometry is governed for the choice controls' reason: the runtime draws it and the
// verifier looks for it with the same functions.

/// Which of the three indicators a `ScalarSpec` is. `Unspecified` leads for `ClockFormat`'s reason.
enum class ScalarKind : std::uint8_t {
    Unspecified,
    ProgressBar,
    Bar,
    ArcGauge,
};

[[nodiscard]] constexpr std::string_view toWire(ScalarKind kind) noexcept {
    switch (kind) {
        case ScalarKind::ProgressBar:
            return "ProgressBar";
        case ScalarKind::Bar:
            return "Bar";
        case ScalarKind::ArcGauge:
            return "ArcGauge";
        case ScalarKind::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ScalarKind> scalarKindFromWire(std::string_view wire) noexcept {
    for (const ScalarKind kind : {ScalarKind::ProgressBar, ScalarKind::Bar, ScalarKind::ArcGauge}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// A `Scale`'s `shape:`.
enum class ScaleShape : std::uint8_t {
    Unspecified,
    Linear,
    Radial,
};

[[nodiscard]] constexpr std::string_view toWire(ScaleShape shape) noexcept {
    switch (shape) {
        case ScaleShape::Linear:
            return "Linear";
        case ScaleShape::Radial:
            return "Radial";
        case ScaleShape::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ScaleShape> scaleShapeFromWire(std::string_view wire) noexcept {
    if (wire == "Linear") {
        return ScaleShape::Linear;
    }
    if (wire == "Radial") {
        return ScaleShape::Radial;
    }
    return std::nullopt;
}

/// A `Scale`'s `labels:`. `Unspecified` is the aggregate default, so `None` is a stated choice.
enum class ScaleLabels : std::uint8_t {
    Unspecified,
    None,
    Major,
};

[[nodiscard]] constexpr std::string_view toWire(ScaleLabels labels) noexcept {
    switch (labels) {
        case ScaleLabels::None:
            return "None";
        case ScaleLabels::Major:
            return "Major";
        case ScaleLabels::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ScaleLabels> scaleLabelsFromWire(std::string_view wire) noexcept {
    if (wire == "None") {
        return ScaleLabels::None;
    }
    if (wire == "Major") {
        return ScaleLabels::Major;
    }
    return std::nullopt;
}

/// A band over the half-open interval `[low, high)` of the range it annotates.
struct ScaleZone {
    std::int64_t     low{0};
    std::int64_t     high{0};
    std::string_view colorToken{};

    [[nodiscard]] constexpr bool operator==(const ScaleZone&) const noexcept = default;
};

/// One tick of a `Scale`, measured at build time: the line the device draws, in surface pixels, and,
/// on a labelled major tick, the box and pattern its number is written with.
struct ScaleTick {
    std::int64_t     value{0};
    std::int32_t     x0{0};
    std::int32_t     y0{0};
    std::int32_t     x1{0};
    std::int32_t     y1{0};
    bool             major{false};
    NodeRect         label{};    ///< empty where the tick carries no number
    std::string_view pattern{};  ///< `#` per digit, with the sign and point written in it

    [[nodiscard]] constexpr bool operator==(const ScaleTick&) const noexcept = default;
};

/// A `ProgressBar`, `Bar` or `ArcGauge`: a bound quantity drawn against `[minimum, maximum]`.
struct ScalarSpec {
    ScalarKind                 kind{ScalarKind::Unspecified};
    std::string_view           requirement{};
    std::string_view           source{};
    std::string_view           colorToken{};  ///< the frame, the fill and the value marker
    Orientation                orientation{Orientation::Unspecified};  ///< `Unspecified` on an `ArcGauge`
    std::int64_t               minimum{0};
    std::int64_t               maximum{0};
    std::uint8_t               fractionDigits{0};
    std::int32_t               startAngle{0};  ///< degrees, 0 along +x, clockwise; `ArcGauge` only
    std::int32_t               sweepAngle{0};  ///< degrees in (0, 360]; `ArcGauge` only
    std::span<const ScaleZone> zones{};        ///< ascending and disjoint; never on a `ProgressBar`

    // Written out: `std::span` has no `operator==` for a default to use.
    [[nodiscard]] constexpr bool operator==(const ScalarSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && colorToken == other.colorToken
               && orientation == other.orientation && minimum == other.minimum && maximum == other.maximum && fractionDigits == other.fractionDigits
               && startAngle == other.startAngle && sweepAngle == other.sweepAngle && std::ranges::equal(zones, other.zones);
    }
};

/// A static graduation: ticks and, optionally, numbers on the major ones. It binds nothing.
struct ScaleSpec {
    std::string_view           requirement{};
    std::string_view           colorToken{};
    ScaleShape                 shape{ScaleShape::Unspecified};
    ScaleLabels                labels{ScaleLabels::Unspecified};
    Orientation                orientation{Orientation::Unspecified};  ///< `Linear` only
    std::int64_t               minimum{0};
    std::int64_t               maximum{0};
    std::int64_t               majorStep{0};
    std::int64_t               minorStep{0};
    std::uint8_t               fractionDigits{0};
    std::int32_t               startAngle{0};  ///< `Radial` only
    std::int32_t               sweepAngle{0};  ///< `Radial` only
    std::span<const ScaleZone> zones{};
    std::span<const ScaleTick> ticks{};

    [[nodiscard]] constexpr bool operator==(const ScaleSpec& other) const noexcept {
        return requirement == other.requirement && colorToken == other.colorToken && shape == other.shape && labels == other.labels
               && orientation == other.orientation && minimum == other.minimum && maximum == other.maximum && majorStep == other.majorStep
               && minorStep == other.minorStep && fractionDigits == other.fractionDigits && startAngle == other.startAngle && sweepAngle == other.sweepAngle
               && std::ranges::equal(zones, other.zones) && std::ranges::equal(ticks, other.ticks);
    }
};

/// A face that says an activity is shown here. Static until fixed-step animation exists (#388 A9).
struct ActivityIndicatorSpec {
    std::string_view requirement{};
    std::string_view colorToken{};
    std::uint16_t    periodMs{0};  ///< one turn of the face, from `motionPeriodsMs`; 0 stands still (#531)
    std::string_view animationRequirement{};  ///< what asks for the motion; required on a critical node

    [[nodiscard]] constexpr bool operator==(const ActivityIndicatorSpec&) const noexcept = default;
};

inline constexpr std::size_t  maxScaleZones    = 8;
inline constexpr std::size_t  maxScaleTicks    = 101;
inline constexpr std::int32_t scalarFrame      = 2;   ///< from the node's edge to what is inside its 1px frame
inline constexpr std::int32_t scalarBand       = 4;   ///< a linear zone band's thickness, and an arc's
inline constexpr std::int32_t scalarMarker     = 2;   ///< the value marker's width
inline constexpr std::int32_t scaleLabelHeight = 20;  ///< as a range readout's
inline constexpr std::int32_t scaleLabelWidth  = 48;  ///< the widest number a `Scale` writes
inline constexpr std::int32_t arcMinimumRadius = 24;
inline constexpr std::int32_t radialLabelledMinimumRadius = 56;

namespace detail {

/// round(65536 * sin(d)) for whole degrees of the first quadrant.
inline constexpr std::array<std::int32_t, 91> sineQuadrant{
    0, 1144, 2287, 3430, 4572, 5712, 6850, 7987, 9121, 10252, 11380, 12505, 13626,
    14742, 15855, 16962, 18064, 19161, 20252, 21336, 22415, 23486, 24550, 25607, 26656, 27697,
    28729, 29753, 30767, 31772, 32768, 33754, 34729, 35693, 36647, 37590, 38521, 39441, 40348,
    41243, 42126, 42995, 43852, 44695, 45525, 46341, 47143, 47930, 48703, 49461, 50203, 50931,
    51643, 52339, 53020, 53684, 54332, 54963, 55578, 56175, 56756, 57319, 57865, 58393, 58903,
    59396, 59870, 60326, 60764, 61183, 61584, 61966, 62328, 62672, 62997, 63303, 63589, 63856,
    64104, 64332, 64540, 64729, 64898, 65048, 65177, 65287, 65376, 65446, 65496, 65526, 65536};

/// 65536 * sin of an angle in thousandths of a degree, by linear interpolation of the table above.
/// Integer throughout: a libm's last bit differs between toolchains, and a tick that moved with it
/// would change committed bytes.
[[nodiscard]] constexpr std::int64_t sineOf(std::int64_t millidegrees) noexcept {
    std::int64_t angle = millidegrees % 360'000;
    if (angle < 0) {
        angle += 360'000;
    }
    const std::int64_t sign = angle >= 180'000 ? -1 : 1;
    angle                   %= 180'000;
    if (angle > 90'000) {
        angle = 180'000 - angle;
    }
    const auto         whole = static_cast<std::size_t>(angle / 1000);
    const std::int64_t rest  = angle % 1000;
    const std::int64_t low   = sineQuadrant[whole];
    const std::int64_t high  = sineQuadrant[whole < 90 ? whole + 1 : 90];
    return sign * (low + ((high - low) * rest + 500) / 1000);
}

/// `numerator / denominator` rounded to the nearest integer, halves away from zero; denominator > 0.
[[nodiscard]] constexpr std::int64_t roundDivide(std::int64_t numerator, std::int64_t denominator) noexcept {
    return numerator >= 0 ? (numerator + denominator / 2) / denominator : -((-numerator + denominator / 2) / denominator);
}

}  // namespace detail

/// The point `radius` pixels from `(cx, cy)` along an angle in thousandths of a degree, clockwise from +x.
[[nodiscard]] constexpr std::pair<std::int32_t, std::int32_t> polarPoint(std::int32_t cx, std::int32_t cy, std::int32_t radius, std::int64_t millidegrees) noexcept {
    return {cx + static_cast<std::int32_t>(detail::roundDivide(radius * detail::sineOf(millidegrees + 90'000), 65536)),
            cy + static_cast<std::int32_t>(detail::roundDivide(radius * detail::sineOf(millidegrees), 65536))};
}

/// The circle an `ArcGauge` and a radial `Scale` are drawn on.
struct ScalarCircle {
    std::int32_t x{0};
    std::int32_t y{0};
    std::int32_t radius{0};
};

[[nodiscard]] constexpr ScalarCircle scalarCircle(NodeRect bounds) noexcept {
    const std::int32_t side = bounds.width < bounds.height ? bounds.width : bounds.height;
    return {.x = bounds.x + bounds.width / 2, .y = bounds.y + bounds.height / 2, .radius = side / 2 - scalarFrame};
}

/// Whether `value` is one the indicator can show. Outside the range is refused, never saturated: this is
/// a quantity against a declared range, not a sample against a display range (ADR-026 AC-05).
[[nodiscard]] constexpr bool inScalarRange(const ScalarSpec& spec, std::int64_t value) noexcept {
    return value >= spec.minimum && value <= spec.maximum;
}

/// The angle of `value`, in thousandths of a degree, on a sweep over `[minimum, maximum]`.
[[nodiscard]] constexpr std::int64_t sweepAngleAt(std::int64_t minimum, std::int64_t maximum, std::int32_t startAngle, std::int32_t sweepAngle,
                                                  std::int64_t value) noexcept {
    if (maximum <= minimum) {
        return std::int64_t{startAngle} * 1000;
    }
    return std::int64_t{startAngle} * 1000 + detail::roundDivide((value - minimum) * std::int64_t{sweepAngle} * 1000, maximum - minimum);
}

/// Whether a zone of `millidegrees` at `radius` pixels is at least three pixels long, so that some of
/// its tint shows between the strokes at its two limits.
[[nodiscard]] constexpr bool arcZoneVisible(std::int64_t millidegrees, std::int32_t radius) noexcept {
    return millidegrees * radius >= 171'888;  // 3 px * 180000 millidegrees / pi
}

/// Where a linear bar's quantity runs: inside the frame, less the strip a `Bar`'s zones are drawn in.
[[nodiscard]] constexpr NodeRect scalarTrack(const ScalarSpec& spec, NodeRect bounds) noexcept {
    NodeRect track{.x = bounds.x + scalarFrame, .y = bounds.y + scalarFrame, .width = bounds.width - 2 * scalarFrame, .height = bounds.height - 2 * scalarFrame};
    if (!spec.zones.empty()) {
        (spec.orientation == Orientation::Vertical ? track.width : track.height) -= scalarBand + 1;
    }
    return track;
}

/// How many pixels from the low end of a track the position of `value` is.
[[nodiscard]] constexpr std::int32_t scalarOffset(std::int64_t minimum, std::int64_t maximum, std::int32_t length, std::int64_t value) noexcept {
    return maximum <= minimum ? 0 : static_cast<std::int32_t>(detail::roundDivide((value - minimum) * std::int64_t{length}, maximum - minimum));
}

/// The span `[from, to)` of a linear track, measured from its low end: the left, or the bottom.
[[nodiscard]] constexpr NodeRect scalarSpan(const ScalarSpec& spec, NodeRect track, std::int32_t from, std::int32_t to) noexcept {
    if (spec.orientation == Orientation::Vertical) {
        return {.x = track.x, .y = track.y + track.height - to, .width = track.width, .height = to - from};
    }
    return {.x = track.x + from, .y = track.y, .width = to - from, .height = track.height};
}

[[nodiscard]] constexpr std::int32_t scalarLength(const ScalarSpec& spec, NodeRect bounds) noexcept {
    const NodeRect track = scalarTrack(spec, bounds);
    return spec.orientation == Orientation::Vertical ? track.height : track.width;
}

/// A linear bar's fill at `value`: empty at the minimum.
[[nodiscard]] constexpr NodeRect scalarFill(const ScalarSpec& spec, NodeRect bounds, std::int64_t value) noexcept {
    return scalarSpan(spec, scalarTrack(spec, bounds), 0, scalarOffset(spec.minimum, spec.maximum, scalarLength(spec, bounds), value));
}

/// The marker at `value`, which is what tells a bound minimum - no fill - from no value at all.
[[nodiscard]] constexpr NodeRect scalarMarkerRect(const ScalarSpec& spec, NodeRect bounds, std::int64_t value) noexcept {
    const std::int32_t length = scalarLength(spec, bounds);
    std::int32_t       from   = scalarOffset(spec.minimum, spec.maximum, length, value) - scalarMarker / 2;
    from                      = from < 0 ? 0 : from;
    from                      = from > length - scalarMarker ? length - scalarMarker : from;
    return scalarSpan(spec, scalarTrack(spec, bounds), from, from + scalarMarker);
}

/// The band of zone `index` of a linear bar, beside its track.
[[nodiscard]] constexpr NodeRect scalarZoneRect(const ScalarSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    const std::int32_t length = scalarLength(spec, bounds);
    const std::int32_t from   = scalarOffset(spec.minimum, spec.maximum, length, spec.zones[index].low);
    const std::int32_t to     = scalarOffset(spec.minimum, spec.maximum, length, spec.zones[index].high);
    NodeRect           band   = scalarSpan(spec, scalarTrack(spec, bounds), from, to);
    if (spec.orientation == Orientation::Vertical) {
        band.x     = bounds.x + bounds.width - scalarFrame - scalarBand;
        band.width = scalarBand;
    } else {
        band.y      = bounds.y + bounds.height - scalarFrame - scalarBand;
        band.height = scalarBand;
    }
    return band;
}

/// Whether zones are what the schema admits: within the range, non-empty, ascending and disjoint.
[[nodiscard]] constexpr bool scaleZonesOrdered(std::span<const ScaleZone> zones, std::int64_t minimum, std::int64_t maximum) noexcept {
    std::int64_t from = minimum;
    for (const ScaleZone& zone : zones) {
        if (zone.low < from || zone.high <= zone.low || zone.high > maximum) {
            return false;
        }
        from = zone.high;
    }
    return zones.size() <= maxScaleZones;
}

/// Whether the node can hold the indicator, with at least one pixel for every zone.
[[nodiscard]] constexpr bool scalarFits(const ScalarSpec& spec, NodeRect bounds) noexcept {
    if (spec.kind == ScalarKind::ArcGauge) {
        const ScalarCircle circle = scalarCircle(bounds);
        if (circle.radius < arcMinimumRadius) {
            return false;
        }
        for (const ScaleZone& zone : spec.zones) {
            const std::int64_t span = sweepAngleAt(spec.minimum, spec.maximum, 0, spec.sweepAngle, zone.high)
                                      - sweepAngleAt(spec.minimum, spec.maximum, 0, spec.sweepAngle, zone.low);
            if (!arcZoneVisible(span, circle.radius - scalarBand)) {
                return false;
            }
        }
        return true;
    }
    const NodeRect track  = scalarTrack(spec, bounds);
    const bool     upward = spec.orientation == Orientation::Vertical;
    if (track.width < (upward ? 4 : 16) || track.height < (upward ? 16 : 4)) {
        return false;
    }
    for (std::size_t index = 0; index < spec.zones.size(); ++index) {
        const NodeRect band = scalarZoneRect(spec, bounds, index);
        if ((upward ? band.height : band.width) < 3) {
            return false;
        }
    }
    return true;
}

/// How many ticks a `Scale` has; zero when its steps do not make a grid or there are more than the limit.
[[nodiscard]] constexpr std::size_t scaleTickCount(const ScaleSpec& spec) noexcept {
    if (spec.minorStep <= 0 || spec.majorStep <= 0 || spec.maximum <= spec.minimum || (spec.maximum - spec.minimum) % spec.majorStep != 0
        || spec.majorStep % spec.minorStep != 0) {
        return 0;
    }
    const std::int64_t count = (spec.maximum - spec.minimum) / spec.minorStep + 1;
    return count > static_cast<std::int64_t>(maxScaleTicks) ? 0 : static_cast<std::size_t>(count);
}

/// From a linear scale's end to its first and last tick: half a label, so the end numbers stay inside.
[[nodiscard]] constexpr std::int32_t scaleInset(const ScaleSpec& spec) noexcept {
    if (spec.labels != ScaleLabels::Major) {
        return scalarFrame;
    }
    return scalarFrame + (spec.orientation == Orientation::Vertical ? scaleLabelHeight : scaleLabelWidth) / 2;
}

/// A linear scale's pixel position of `value`, along its axis.
[[nodiscard]] constexpr std::int32_t scalePosition(const ScaleSpec& spec, NodeRect bounds, std::int64_t value) noexcept {
    const bool         upward = spec.orientation == Orientation::Vertical;
    const std::int32_t length = (upward ? bounds.height : bounds.width) - 1 - 2 * scaleInset(spec);
    const std::int32_t offset = scalarOffset(spec.minimum, spec.maximum, length, value);
    return upward ? bounds.y + bounds.height - 1 - scaleInset(spec) - offset : bounds.x + scaleInset(spec) + offset;
}

/**
 * @brief Tick `index` of a scale without its number: where the line goes and, on a labelled major tick,
 *        where the number is centred.
 *
 * The compiler writes this into the artifact and `validate()` compares each committed tick with it, so
 * a committed tick cannot stand anywhere but where its value puts it. The label's width is the font's,
 * which only the compiler holds: `labelCentre` is the point the box must be centred on.
 */
struct ScaleTickPlace {
    std::int64_t value{0};
    std::int32_t x0{0};
    std::int32_t y0{0};
    std::int32_t x1{0};
    std::int32_t y1{0};
    bool         major{false};
    std::int32_t labelCentreX{0};
    std::int32_t labelCentreY{0};
};

[[nodiscard]] constexpr ScaleTickPlace scaleTickPlace(const ScaleSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    ScaleTickPlace place{.value = spec.minimum + spec.minorStep * static_cast<std::int64_t>(index)};
    place.major               = spec.majorStep > 0 && (place.value - spec.minimum) % spec.majorStep == 0;
    const std::int32_t length = place.major ? 8 : 4;
    if (spec.shape == ScaleShape::Radial) {
        const ScalarCircle circle = scalarCircle(bounds);
        const std::int64_t angle  = sweepAngleAt(spec.minimum, spec.maximum, spec.startAngle, spec.sweepAngle, place.value);
        const std::int32_t outer  = circle.radius - scalarBand - 2;
        std::tie(place.x0, place.y0)                     = polarPoint(circle.x, circle.y, outer, angle);
        std::tie(place.x1, place.y1)                     = polarPoint(circle.x, circle.y, outer - length, angle);
        std::tie(place.labelCentreX, place.labelCentreY) = polarPoint(circle.x, circle.y, outer - 8 - scaleLabelWidth / 2, angle);
        return place;
    }
    const std::int32_t at = scalePosition(spec, bounds, place.value);
    if (spec.orientation == Orientation::Vertical) {
        place.x0           = bounds.x + scalarFrame + scalarBand + 1;
        place.x1           = place.x0 + length;
        place.y0           = at;
        place.y1           = at;
        place.labelCentreX = place.x0 + 10 + scaleLabelWidth / 2;
        place.labelCentreY = at;
        return place;
    }
    place.x0           = at;
    place.x1           = at;
    place.y0           = bounds.y + scalarFrame + scalarBand + 1;
    place.y1           = place.y0 + length;
    place.labelCentreX = at;
    place.labelCentreY = place.y0 + 10 + scaleLabelHeight / 2;
    return place;
}

/// How a scale writes `value` as a number: `#` per digit, the point where the fraction digits put it
/// and the sign written in the pattern, since the value and so its sign are fixed at build time.
struct ScaleNumber {
    std::array<char, 24> pattern{};
    std::size_t          size{0};

    [[nodiscard]] constexpr std::string_view view() const noexcept {
        return {pattern.data(), size};
    }
};

[[nodiscard]] constexpr ScaleNumber scaleNumber(std::int64_t value, std::uint8_t fractionDigits) noexcept {
    ScaleNumber  number;
    std::int64_t magnitude = value < 0 ? -value : value;
    std::size_t  digits    = 1;
    for (std::int64_t rest = magnitude / 10; rest > 0; rest /= 10) {
        ++digits;
    }
    digits = digits < static_cast<std::size_t>(fractionDigits) + 1 ? static_cast<std::size_t>(fractionDigits) + 1 : digits;
    if (value < 0) {
        number.pattern[number.size++] = '-';
    }
    for (std::size_t digit = 0; digit < digits && number.size + 1 < number.pattern.size(); ++digit) {
        if (fractionDigits > 0 && digit == digits - fractionDigits) {
            number.pattern[number.size++] = '.';
        }
        number.pattern[number.size++] = '#';
    }
    return number;
}

/// Whether committed tick `index` stands where `scaleTickPlace()` puts it and carries the number it
/// should: a box centred on that point and the pattern of that value, or neither on a tick without one.
[[nodiscard]] constexpr bool scaleTickAgrees(const ScaleSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    const ScaleTick      tick  = spec.ticks[index];
    const ScaleTickPlace place = scaleTickPlace(spec, bounds, index);
    if (tick.value != place.value || tick.major != place.major || tick.x0 != place.x0 || tick.y0 != place.y0 || tick.x1 != place.x1 || tick.y1 != place.y1) {
        return false;
    }
    if (spec.labels != ScaleLabels::Major || !place.major) {
        return tick.pattern.empty() && tick.label == NodeRect{};
    }
    const ScaleNumber number = scaleNumber(tick.value, spec.fractionDigits);
    return tick.pattern == number.view() && tick.label.width > 0 && tick.label.width <= scaleLabelWidth && tick.label.height == scaleLabelHeight
           && tick.label.x == place.labelCentreX - tick.label.width / 2 && tick.label.y == place.labelCentreY - scaleLabelHeight / 2 && tick.label.x >= bounds.x
           && tick.label.y >= bounds.y && tick.label.x + tick.label.width <= bounds.x + bounds.width && tick.label.y + tick.label.height <= bounds.y + bounds.height;
}

/// Whether the node can hold the scale: its ticks a pixel apart or more, and room for the numbers.
[[nodiscard]] constexpr bool scaleFits(const ScaleSpec& spec, NodeRect bounds) noexcept {
    const std::size_t ticks = scaleTickCount(spec);
    if (ticks < 2) {
        return false;
    }
    const bool labelled = spec.labels == ScaleLabels::Major;
    if (spec.shape == ScaleShape::Radial) {
        const ScalarCircle circle = scalarCircle(bounds);
        for (const ScaleZone& zone : spec.zones) {
            const std::int64_t span = sweepAngleAt(spec.minimum, spec.maximum, 0, spec.sweepAngle, zone.high)
                                      - sweepAngleAt(spec.minimum, spec.maximum, 0, spec.sweepAngle, zone.low);
            if (!arcZoneVisible(span, circle.radius - scalarBand / 2)) {
                return false;
            }
        }
        // Adjacent ticks at least two pixels apart where they start, as along a straight axis.
        const bool spaced = std::int64_t{spec.sweepAngle} * 1000 * (circle.radius - scalarBand - 2) >= 114'592 * static_cast<std::int64_t>(ticks - 1);
        return spaced && circle.radius >= (labelled ? radialLabelledMinimumRadius : arcMinimumRadius);
    }
    for (const ScaleZone& zone : spec.zones) {
        const std::int32_t from = scalePosition(spec, bounds, zone.low);
        const std::int32_t to   = scalePosition(spec, bounds, zone.high);
        if ((to > from ? to - from : from - to) < 3) {
            return false;
        }
    }
    const bool         upward = spec.orientation == Orientation::Vertical;
    const std::int32_t length = (upward ? bounds.height : bounds.width) - 1 - 2 * scaleInset(spec);
    const std::int32_t across = upward ? bounds.width : bounds.height;
    const std::int32_t needed = scalarFrame + scalarBand + 1 + (labelled ? 10 + (upward ? scaleLabelWidth : scaleLabelHeight) : 8) + scalarFrame;
    return length >= static_cast<std::int32_t>(ticks - 1) * 2 && across >= needed;
}

// ## Charts (#491, ADR-046)
//
// The build measures the axes: where every tick, gridline and number stands, and the plot area the
// data is mapped into. The device receives points only. The geometry is governed so that the runtime
// draws with the same functions the compiler writes with and the verifier looks with.

/// Which of the three charts a `ChartSpec` is. `Unspecified` leads for `ClockFormat`'s reason.
enum class ChartKind : std::uint8_t {
    Unspecified,
    LineChart,
    BarChart,
    ScatterChart,
    TrendChart,  ///< series over a time axis whose right edge the host supplies (#544)
};

[[nodiscard]] constexpr std::string_view toWire(ChartKind kind) noexcept {
    switch (kind) {
        case ChartKind::LineChart:
            return "LineChart";
        case ChartKind::BarChart:
            return "BarChart";
        case ChartKind::ScatterChart:
            return "ScatterChart";
        case ChartKind::TrendChart:
            return "TrendChart";
        case ChartKind::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ChartKind> chartKindFromWire(std::string_view wire) noexcept {
    for (const ChartKind kind : {ChartKind::LineChart, ChartKind::BarChart, ChartKind::ScatterChart, ChartKind::TrendChart}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// A chart's `grid:`. `Unspecified` is the aggregate default, so `None` is a stated choice.
enum class ChartGrid : std::uint8_t {
    Unspecified,
    None,
    Major,
    MajorMinor,
};

[[nodiscard]] constexpr std::string_view toWire(ChartGrid grid) noexcept {
    switch (grid) {
        case ChartGrid::None:
            return "None";
        case ChartGrid::Major:
            return "Major";
        case ChartGrid::MajorMinor:
            return "MajorMinor";
        case ChartGrid::Unspecified:
            return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<ChartGrid> chartGridFromWire(std::string_view wire) noexcept {
    for (const ChartGrid grid : {ChartGrid::None, ChartGrid::Major, ChartGrid::MajorMinor}) {
        if (toWire(grid) == wire) {
            return grid;
        }
    }
    return std::nullopt;
}

/// One major tick of an axis, measured at build time: its value, the pixel column (x axis) or row
/// (y axis) it stands on, and the box and pattern its number is written with.
struct ChartTick {
    std::int64_t     value{0};
    std::int32_t     position{0};
    NodeRect         label{};
    std::string_view pattern{};

    [[nodiscard]] constexpr bool operator==(const ChartTick&) const noexcept = default;
};

/**
 * @brief A `LineChart`, `BarChart`, `ScatterChart` or `TrendChart`.
 *
 * A `TrendChart` (#544, ADR-079) reuses the y axis, grid, series and plot of the others. Its x axis is time:
 * `xMinimum` is minus the span in seconds, `xMaximum` is zero, the right edge, and each x tick carries the
 * box its time label is centred in and no pattern. The members after `yTicks` are a `TrendChart`'s alone and
 * are default on every other kind.
 */
struct ChartSpec {
    ChartKind        kind{ChartKind::Unspecified};
    std::string_view requirement{};
    std::string_view source{};
    std::string_view axisColorToken{};  ///< the frame, axes, gridlines, numbers and category faces
    ChartGrid        grid{ChartGrid::Unspecified};
    std::uint8_t     series{0};
    std::uint16_t    maxPoints{0};  ///< points a series may hold; a `BarChart`'s is its category count
    std::int64_t     xMinimum{0};   ///< fixed-point; zero on a `BarChart`, whose x axis is its categories
    std::int64_t     xMaximum{0};
    std::int64_t     yMinimum{0};
    std::int64_t     yMaximum{0};
    std::uint8_t     xFractionDigits{0};
    std::uint8_t     yFractionDigits{0};
    NodeRect         plot{};  ///< where the data is mapped, inside the node
    std::span<const std::string_view> colorTokens{};   ///< one per series
    std::span<const std::string_view> categoryKeys{};  ///< `BarChart` only
    std::span<const ChartTick>        xTicks{};        ///< empty on a `BarChart`
    std::span<const ChartTick>        yTicks{};
    std::span<const std::string_view> markerKeys{};  ///< `TrendChart`: the closed list of event labels
    ClockFormat                       timeFormat{ClockFormat::Unspecified};  ///< `TimeSeconds` or `Time12`
    std::uint32_t                     maxIntervalS{0};  ///< samples further apart than this are never joined
    std::int32_t                      labelWidth{0};    ///< the widest time label over the approved locales
    std::int32_t                      dateWidth{0};     ///< the widest date over the approved locales

    // Written out: `std::span` has no `operator==` for a default to use.
    [[nodiscard]] constexpr bool operator==(const ChartSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && axisColorToken == other.axisColorToken && grid == other.grid
               && series == other.series && maxPoints == other.maxPoints && xMinimum == other.xMinimum && xMaximum == other.xMaximum && yMinimum == other.yMinimum
               && yMaximum == other.yMaximum && xFractionDigits == other.xFractionDigits && yFractionDigits == other.yFractionDigits && plot == other.plot
               && std::ranges::equal(colorTokens, other.colorTokens) && std::ranges::equal(categoryKeys, other.categoryKeys)
               && std::ranges::equal(xTicks, other.xTicks) && std::ranges::equal(yTicks, other.yTicks) && std::ranges::equal(markerKeys, other.markerKeys)
               && timeFormat == other.timeFormat && maxIntervalS == other.maxIntervalS && labelWidth == other.labelWidth && dateWidth == other.dateWidth;
    }
};

inline constexpr std::size_t maxChartSeries     = 4;    ///< one distinct marker or bar pattern each
inline constexpr std::size_t maxChartPoints     = 256;  ///< points of one series
inline constexpr std::size_t maxChartCategories = 12;

inline constexpr std::int32_t chartLabelHeight   = 20;  ///< an axis number and a category face
inline constexpr std::int32_t chartLabelWidth    = 48;  ///< the widest number an axis writes
inline constexpr std::int32_t chartLeftMargin    = 56;  ///< the y numbers, and room for a marker
inline constexpr std::int32_t chartRightMargin   = 26;  ///< half the last x number
inline constexpr std::int32_t chartTopMargin     = 12;  ///< half the top y number
inline constexpr std::int32_t chartBottomMargin  = 36;  ///< the x numbers or category faces, under the plot
inline constexpr std::int32_t chartLabelDrop     = 12;  ///< from the plot's bottom row to the x labels
inline constexpr std::int32_t chartMarkerSize    = 7;
inline constexpr std::int32_t chartMinimumPlot   = 48;  ///< the least width and height of a plot
inline constexpr std::int32_t chartBarMinimum    = 10;  ///< the narrowest bar that still shows its pattern
inline constexpr std::int32_t chartCategoryGap   = 8;   ///< between the bar groups of two categories
inline constexpr std::int32_t chartBarGap        = 2;   ///< between two bars of one category
inline constexpr std::int32_t chartDash          = 4;   ///< a minor gridline's dash, and its gap
/// The largest magnitude of an axis bound in its fixed-point units. Below it a `float` sample tells
/// every declared step from its neighbour; above it two values could arrive as one.
inline constexpr std::int64_t chartAxisLimit = std::int64_t{1} << 23;
/// A gridline's alpha: the axis colour thinned, so that no gridline reads as a series - or as a line
/// across a gap in one.
inline constexpr std::uint8_t chartGridAlpha = 72;

// ## The time axis and event rows of a `TrendChart` (#544, ADR-079)

inline constexpr std::int64_t minTrendSpanS     = 5 * 60;        ///< the shortest `time_span`
inline constexpr std::int64_t maxTrendSpanS     = 24 * 60 * 60;  ///< the longest `time_span`
inline constexpr std::size_t  maxTrendMarkers   = 8;             ///< event labels one chart declares
inline constexpr std::size_t  maxTrendEvents    = 4;             ///< events one frame shows; each has a row and a symbol
inline constexpr std::int64_t maxTrendIntervals = 6;             ///< the most intervals the time ticks cut the span into
inline constexpr std::int32_t trendLabelMinimum = 48;
inline constexpr std::int32_t trendLabelLimit   = 200;  ///< the widest time label
inline constexpr std::int32_t trendDateLimit    = 220;  ///< the widest date
inline constexpr std::int32_t trendLabelGap     = 4;    ///< between two time labels, and between the two dates
inline constexpr std::int32_t trendEventTop     = 4;    ///< from the node's top to the first event row
inline constexpr std::int32_t trendEventRow     = 20;   ///< one event's row: its symbol, label and time
inline constexpr std::int32_t trendSymbolRow    = 10;   ///< one event symbol's height in the strip above the plot
inline constexpr std::int32_t trendSymbolSize   = 9;
inline constexpr std::int32_t trendEventText    = 20;  ///< from the node's left edge to an event's label
inline constexpr std::int32_t trendBottomMargin = 56;  ///< the time labels and the dates, under the plot
/// The room above the plot of a chart with markers: every event row and the symbol strip.
inline constexpr std::int32_t trendEventHeight =
    trendEventTop + static_cast<std::int32_t>(maxTrendEvents) * (trendEventRow + trendSymbolRow);

/// Where a `TrendChart` in `bounds` puts its data. Half a time label fits on either side of the plot.
[[nodiscard]] constexpr NodeRect trendPlot(NodeRect bounds, bool markers, std::int32_t labelWidth) noexcept {
    const std::int32_t half  = labelWidth / 2;
    const std::int32_t left  = half > chartLeftMargin ? half : chartLeftMargin;
    const std::int32_t right = half + 1 > chartRightMargin ? half + 1 : chartRightMargin;
    const std::int32_t top   = markers ? trendEventHeight : chartTopMargin;
    return {.x = bounds.x + left, .y = bounds.y + top, .width = bounds.width - left - right, .height = bounds.height - top - trendBottomMargin};
}

/**
 * @brief How many equal intervals the time ticks cut a span into. Zero when none fits.
 *
 * The spacing is the shortest of a closed list of round durations that divides the span exactly, leaves at
 * most `maxTrendIntervals` intervals and keeps a label's width between two ticks; failing all, the two ends.
 */
[[nodiscard]] constexpr std::int64_t trendDivisions(std::int64_t spanS, std::int32_t length, std::int32_t labelWidth) noexcept {
    constexpr std::array<std::int64_t, 13> spacings{60, 120, 300, 600, 900, 1200, 1800, 3600, 7200, 10800, 14400, 21600, 43200};
    const std::int64_t                     least = std::int64_t{labelWidth} + trendLabelGap;
    if (spanS <= 0 || labelWidth <= 0) {
        return 0;
    }
    for (const std::int64_t spacing : spacings) {
        const std::int64_t count = spanS / spacing;
        if (spanS % spacing == 0 && count >= 1 && count <= maxTrendIntervals && (length - 1) / count >= least) {
            return count;
        }
    }
    return length - 1 >= least ? 1 : 0;
}

/// Where a chart of `kind` in `bounds` puts its data. A `BarChart` needs no room for a last x number.
[[nodiscard]] constexpr NodeRect chartPlot(ChartKind kind, NodeRect bounds) noexcept {
    const std::int32_t right = kind == ChartKind::BarChart ? chartMarkerSize : chartRightMargin;
    return {.x      = bounds.x + chartLeftMargin,
            .y      = bounds.y + chartTopMargin,
            .width  = bounds.width - chartLeftMargin - right,
            .height = bounds.height - chartTopMargin - chartBottomMargin};
}

/**
 * @brief How many equal intervals the major ticks of `[minimum, maximum]` cut an axis of `length`
 *        pixels into, `spacing` pixels apart or more. Zero when none does.
 *
 * Five, four, two or one, whichever is first to divide the range exactly - so that every number is a
 * value the axis really has - and to leave room for the numbers.
 */
[[nodiscard]] constexpr std::int64_t chartDivisions(std::int64_t minimum, std::int64_t maximum, std::int32_t length, std::int32_t spacing) noexcept {
    for (const std::int64_t count : {std::int64_t{5}, std::int64_t{4}, std::int64_t{2}, std::int64_t{1}}) {
        if (maximum > minimum && (maximum - minimum) % count == 0 && (length - 1) / count >= spacing) {
            return count;
        }
    }
    return 0;
}

[[nodiscard]] constexpr std::int64_t chartXDivisions(const ChartSpec& spec) noexcept {
    if (spec.kind == ChartKind::TrendChart) {
        return trendDivisions(spec.xMaximum - spec.xMinimum, spec.plot.width, spec.labelWidth);
    }
    return chartDivisions(spec.xMinimum, spec.xMaximum, spec.plot.width, chartLabelWidth + 4);
}

[[nodiscard]] constexpr std::int64_t chartYDivisions(const ChartSpec& spec) noexcept {
    return chartDivisions(spec.yMinimum, spec.yMaximum, spec.plot.height, chartLabelHeight + 2);
}

namespace detail {

[[nodiscard]] constexpr double chartScale(std::uint8_t fractionDigits) noexcept {
    double scale = 1.0;
    for (std::uint8_t digit = 0; digit < fractionDigits; ++digit) {
        scale *= 10.0;
    }
    return scale;
}

/// How far along `[low, high]`, in pixels of `span`, a finite `value` is; beyond an end is that end.
[[nodiscard]] constexpr std::int32_t chartAlong(double value, double low, double high, std::int32_t span) noexcept {
    if (!(value > low) || !(high > low)) {
        return 0;
    }
    if (value >= high) {
        return span;
    }
    return static_cast<std::int32_t>((value - low) / (high - low) * span + 0.5);
}

}  // namespace detail

/// The pixel column of an x value, in the axis's own units.
[[nodiscard]] constexpr std::int32_t chartColumn(const ChartSpec& spec, double x) noexcept {
    const double scale = detail::chartScale(spec.xFractionDigits);
    return spec.plot.x
           + detail::chartAlong(x, static_cast<double>(spec.xMinimum) / scale, static_cast<double>(spec.xMaximum) / scale, spec.plot.width - 1);
}

/// The pixel row of a y value. A sample beyond the range stands on the rail it overshot (ADR-026
/// AC-05); the caller refuses one that is not finite before asking.
[[nodiscard]] constexpr std::int32_t chartRow(const ChartSpec& spec, double y) noexcept {
    const double scale = detail::chartScale(spec.yFractionDigits);
    return spec.plot.y + spec.plot.height - 1
           - detail::chartAlong(y, static_cast<double>(spec.yMinimum) / scale, static_cast<double>(spec.yMaximum) / scale, spec.plot.height - 1);
}

/// Whether an x lies inside the x axis. Outside is refused, never saturated: a point moved along the
/// axis would read as having been measured then.
[[nodiscard]] constexpr bool chartHoldsX(const ChartSpec& spec, double x) noexcept {
    // Compared as floats, which is what a sample is: 0.2F is above the double 0.2, and a point on the
    // declared end of its axis must not be refused for it.
    const double scale = detail::chartScale(spec.xFractionDigits);
    return static_cast<float>(x) >= static_cast<float>(static_cast<double>(spec.xMinimum) / scale)
           && static_cast<float>(x) <= static_cast<float>(static_cast<double>(spec.xMaximum) / scale);
}

/// Major tick `index` of an axis without its number: its value, its pixel position and the centre its
/// number is placed on.
struct ChartTickPlace {
    std::int64_t value{0};
    std::int32_t position{0};
    std::int32_t labelCentreX{0};
    std::int32_t labelCentreY{0};
};

[[nodiscard]] constexpr ChartTickPlace chartXTickPlace(const ChartSpec& spec, std::int64_t index) noexcept {
    const std::int64_t count = chartXDivisions(spec);
    ChartTickPlace     place{.value = spec.xMinimum + (count > 0 ? (spec.xMaximum - spec.xMinimum) / count * index : 0)};
    place.position     = spec.plot.x + static_cast<std::int32_t>(count > 0 ? detail::roundDivide((spec.plot.width - 1) * index, count) : 0);
    place.labelCentreX = place.position;
    place.labelCentreY = spec.plot.y + spec.plot.height - 1 + chartLabelDrop + chartLabelHeight / 2;
    return place;
}

[[nodiscard]] constexpr ChartTickPlace chartYTickPlace(const ChartSpec& spec, std::int64_t index) noexcept {
    const std::int64_t count = chartYDivisions(spec);
    ChartTickPlace     place{.value = spec.yMinimum + (count > 0 ? (spec.yMaximum - spec.yMinimum) / count * index : 0)};
    place.position     = spec.plot.y + spec.plot.height - 1 - static_cast<std::int32_t>(count > 0 ? detail::roundDivide((spec.plot.height - 1) * index, count) : 0);
    place.labelCentreX = spec.plot.x - chartMarkerSize - chartLabelWidth / 2;
    place.labelCentreY = place.position;
    return place;
}

/// Whether a committed tick stands where `place` puts it and carries the number of its value.
[[nodiscard]] constexpr bool chartTickAgrees(const ChartTick& tick, const ChartTickPlace& place, std::uint8_t fractionDigits, NodeRect bounds) noexcept {
    const ScaleNumber number = scaleNumber(place.value, fractionDigits);
    return tick.value == place.value && tick.position == place.position && tick.pattern == number.view() && tick.label.width > 0
           && tick.label.width <= chartLabelWidth && tick.label.height == chartLabelHeight && tick.label.x == place.labelCentreX - tick.label.width / 2
           && tick.label.y == place.labelCentreY - chartLabelHeight / 2 && tick.label.x >= bounds.x && tick.label.y >= bounds.y
           && tick.label.x + tick.label.width <= bounds.x + bounds.width && tick.label.y + tick.label.height <= bounds.y + bounds.height;
}

/// Whether a committed time tick stands where `place` puts it, with the box its label is centred in.
[[nodiscard]] constexpr bool trendTickAgrees(const ChartTick& tick, const ChartTickPlace& place, std::int32_t labelWidth, NodeRect bounds) noexcept {
    return tick.value == place.value && tick.position == place.position && tick.pattern.empty() && tick.label.width == labelWidth
           && tick.label.height == chartLabelHeight && tick.label.x == place.labelCentreX - labelWidth / 2
           && tick.label.y == place.labelCentreY - chartLabelHeight / 2 && tick.label.x >= bounds.x && tick.label.y >= bounds.y
           && tick.label.x + tick.label.width <= bounds.x + bounds.width && tick.label.y + tick.label.height <= bounds.y + bounds.height;
}

/// The pixel column of an instant `elapsedS` seconds after the left edge of the time axis. The caller has
/// refused an instant outside `[0, span]`: nothing is moved onto an edge.
[[nodiscard]] constexpr std::int32_t trendColumn(const ChartSpec& spec, std::int64_t elapsedS) noexcept {
    const std::int64_t span = spec.xMaximum - spec.xMinimum;
    return spec.plot.x + static_cast<std::int32_t>(span > 0 ? detail::roundDivide((spec.plot.width - 1) * elapsedS, span) : 0);
}

/// The date at one end of the time axis, under the time labels: the left end's from the node's left edge,
/// the right end's to its right edge.
[[nodiscard]] constexpr NodeRect trendDateBox(const ChartSpec& spec, NodeRect bounds, bool end) noexcept {
    return {.x      = end ? bounds.x + bounds.width - spec.dateWidth : bounds.x,
            .y      = spec.plot.y + spec.plot.height - 1 + chartLabelDrop + chartLabelHeight,
            .width  = spec.dateWidth,
            .height = chartLabelHeight};
}

/// The row of the `index`th event shown: where its label and its time are written.
[[nodiscard]] constexpr NodeRect trendEventLabel(const ChartSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    return {.x      = bounds.x + trendEventText,
            .y      = bounds.y + trendEventTop + static_cast<std::int32_t>(index) * trendEventRow,
            .width  = bounds.width - trendEventText - spec.labelWidth - trendLabelGap,
            .height = trendEventRow};
}

[[nodiscard]] constexpr NodeRect trendEventTime(const ChartSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    return {.x      = bounds.x + bounds.width - spec.labelWidth,
            .y      = bounds.y + trendEventTop + static_cast<std::int32_t>(index) * trendEventRow,
            .width  = spec.labelWidth,
            .height = trendEventRow};
}

/// The width of one category's share of a `BarChart`'s plot.
[[nodiscard]] constexpr std::int32_t chartSlotWidth(const ChartSpec& spec) noexcept {
    return spec.categoryKeys.empty() ? 0 : spec.plot.width / static_cast<std::int32_t>(spec.categoryKeys.size());
}

[[nodiscard]] constexpr std::int32_t chartBarWidth(const ChartSpec& spec) noexcept {
    return spec.series == 0 ? 0 : (chartSlotWidth(spec) - chartCategoryGap - chartBarGap * (spec.series - 1)) / spec.series;
}

/// The face under category `index` that carries its word.
[[nodiscard]] constexpr NodeRect chartCategoryFace(const ChartSpec& spec, std::size_t index) noexcept {
    return {.x      = spec.plot.x + chartSlotWidth(spec) * static_cast<std::int32_t>(index) + chartBarGap,
            .y      = spec.plot.y + spec.plot.height - 1 + chartLabelDrop,
            .width  = chartSlotWidth(spec) - 2 * chartBarGap,
            .height = chartLabelHeight};
}

/**
 * @brief The bar of `series` in `category` showing `y`, drawn from zero.
 *
 * A bar's length is its value only from zero, so a `BarChart`'s range holds zero. A zero is one row
 * on the baseline, which no gap has.
 */
[[nodiscard]] constexpr NodeRect chartBar(const ChartSpec& spec, std::size_t category, std::size_t series, double y) noexcept {
    const std::int32_t width    = chartBarWidth(spec);
    const std::int32_t used     = width * spec.series + chartBarGap * (spec.series - 1);
    const std::int32_t x        = spec.plot.x + chartSlotWidth(spec) * static_cast<std::int32_t>(category) + (chartSlotWidth(spec) - used) / 2
                                  + (width + chartBarGap) * static_cast<std::int32_t>(series);
    const std::int32_t baseline = chartRow(spec, 0.0);
    const std::int32_t end      = chartRow(spec, y);
    const std::int32_t top      = end < baseline ? end : baseline;
    return {.x = x, .y = top, .width = width, .height = (end < baseline ? baseline - end : end - baseline) + 1};
}

/**
 * @brief The rectangles a series' marker or bar is made of, which is what tells series apart without
 *        colour (ADR-034, ADR-046).
 */
struct ChartShape {
    std::array<NodeRect, 8> parts{};
    std::size_t             count{0};

    constexpr void add(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) noexcept {
        if (width > 0 && height > 0 && count < parts.size()) {
            parts[count++] = {.x = x, .y = y, .width = width, .height = height};
        }
    }
    constexpr void outline(NodeRect area, std::int32_t thickness) noexcept {
        add(area.x, area.y, area.width, thickness);
        add(area.x, area.y + area.height - thickness, area.width, thickness);
        add(area.x, area.y + thickness, thickness, area.height - 2 * thickness);
        add(area.x + area.width - thickness, area.y + thickness, thickness, area.height - 2 * thickness);
    }
};

/// A point's marker: a square, a hollow square, a cross or two bars, by series.
[[nodiscard]] constexpr ChartShape chartMarker(std::size_t series, std::int32_t cx, std::int32_t cy) noexcept {
    constexpr std::int32_t half = chartMarkerSize / 2;
    const NodeRect         area{.x = cx - half, .y = cy - half, .width = chartMarkerSize, .height = chartMarkerSize};
    ChartShape             shape;
    switch (series) {
        case 0:
            shape.add(area.x, area.y, area.width, area.height);
            break;
        case 1:
            shape.outline(area, 1);
            break;
        case 2:
            shape.add(cx - half, cy, chartMarkerSize, 1);
            shape.add(cx, cy - half, 1, half);
            shape.add(cx, cy + 1, 1, half);
            break;
        default:
            shape.add(area.x, area.y, area.width, 2);
            shape.add(area.x, area.y + area.height - 2, area.width, 2);
            break;
    }
    return shape;
}

/// A bar's pattern: solid, outlined, outlined with a stripe down its middle, or doubly outlined, by
/// series. A bar too short for its pattern is drawn solid, and is then told apart by where it stands.
[[nodiscard]] constexpr ChartShape chartBarShape(std::size_t series, NodeRect bar) noexcept {
    ChartShape shape;
    if (series == 0 || bar.height < chartBarMinimum) {
        shape.add(bar.x, bar.y, bar.width, bar.height);
        return shape;
    }
    if (series == 1) {
        shape.outline(bar, 2);
    } else if (series == 2) {
        shape.outline(bar, 1);
        shape.add(bar.x + bar.width / 2 - 1, bar.y + 1, 2, bar.height - 2);
    } else {
        shape.outline(bar, 1);
        shape.outline({.x = bar.x + 3, .y = bar.y + 3, .width = bar.width - 6, .height = bar.height - 6}, 1);
    }
    return shape;
}

/**
 * @brief The symbol of the `index`th event shown, centred on `cx` with its top at `top`.
 *
 * A triangle down, a triangle up, two upright bars and a diamond: none is a series marker of `chartMarker()`,
 * and each stands in an event row and above the plot, never inside it.
 */
[[nodiscard]] constexpr ChartShape trendSymbol(std::size_t index, std::int32_t cx, std::int32_t top) noexcept {
    ChartShape             shape;
    constexpr std::int32_t half = trendSymbolSize / 2;
    switch (index) {
        case 0:
            for (std::int32_t row = 0; row <= half; ++row) {
                shape.add(cx - half + row, top + row + 2, trendSymbolSize - 2 * row, 1);
            }
            break;
        case 1:
            for (std::int32_t row = 0; row <= half; ++row) {
                shape.add(cx - row, top + row + 2, 1 + 2 * row, 1);
            }
            break;
        case 2:
            shape.add(cx - half, top, 3, trendSymbolSize);
            shape.add(cx + half - 2, top, 3, trendSymbolSize);
            break;
        default:
            shape.add(cx, top + 2, 1, 1);
            shape.add(cx - 2, top + 3, 5, 1);
            shape.add(cx - half, top + 4, trendSymbolSize, 1);
            shape.add(cx - 2, top + 5, 5, 1);
            shape.add(cx, top + 6, 1, 1);
            break;
    }
    return shape;
}

/// Where the `index`th event's symbol stands above the plot: at its own height, so that two events at one
/// instant are still two symbols.
[[nodiscard]] constexpr std::int32_t trendSymbolTop(const ChartSpec& spec, std::size_t index) noexcept {
    return spec.plot.y - static_cast<std::int32_t>(maxTrendEvents - index) * trendSymbolRow;
}

/// Whether a `TrendChart`'s time ticks are every one its span and label width put there.
[[nodiscard]] constexpr bool trendTicksAgree(const ChartSpec& spec, NodeRect bounds) noexcept {
    const std::int64_t count = chartXDivisions(spec);
    if (count <= 0 || spec.xTicks.size() != static_cast<std::size_t>(count) + 1) {
        return false;
    }
    for (std::size_t tick = 0; tick < spec.xTicks.size(); ++tick) {
        if (!trendTickAgrees(spec.xTicks[tick], chartXTickPlace(spec, static_cast<std::int64_t>(tick)), spec.labelWidth, bounds)) {
            return false;
        }
    }
    return true;
}

/// Whether the node holds the chart: a plot large enough, numbers that fit, and bars wide enough.
[[nodiscard]] constexpr bool chartFits(const ChartSpec& spec) noexcept {
    if (spec.plot.width < chartMinimumPlot || spec.plot.height < chartMinimumPlot || chartYDivisions(spec) == 0) {
        return false;
    }
    if (spec.kind == ChartKind::BarChart) {
        return chartBarWidth(spec) >= chartBarMinimum;
    }
    return chartXDivisions(spec) > 0;
}

/**
 * @brief The most a chart can add to a draw list with every series full: what a screen's budget must
 *        admit, and what `mdux-meduic` holds the recipe's budget to. A category's word adds one quad per
 *        glyph on top.
 */
[[nodiscard]] constexpr mdux::draw::PrimitiveCost chartCost(const ChartSpec& spec) noexcept {
    const bool  bars  = spec.kind == ChartKind::BarChart;
    std::size_t quads = 4 + 2 + spec.xTicks.size() + spec.yTicks.size() + spec.categoryKeys.size();  // frame, axes, tick marks, faces
    if (spec.grid != ChartGrid::None) {
        quads += spec.xTicks.size() + spec.yTicks.size();
        if (spec.grid == ChartGrid::MajorMinor) {
            const auto dashes = [](std::int32_t length) noexcept {
                return length > 0 ? static_cast<std::size_t>((length + 2 * chartDash - 1) / (2 * chartDash)) : std::size_t{0};
            };
            quads += (spec.yTicks.empty() ? 0 : spec.yTicks.size() - 1) * dashes(spec.plot.width);
            quads += (spec.xTicks.empty() ? 0 : spec.xTicks.size() - 1) * dashes(spec.plot.height);
        }
    }
    for (const ChartTick& tick : spec.xTicks) {
        quads += tick.pattern.size();
    }
    for (const ChartTick& tick : spec.yTicks) {
        quads += tick.pattern.size();
    }
    if (bars) {
        quads += spec.categoryKeys.size() * spec.series * ChartShape{}.parts.size();
    } else {
        quads += std::size_t{spec.series} * spec.maxPoints * 4;  // a marker is at most four rectangles
        if (spec.kind != ChartKind::ScatterChart && spec.maxPoints > 0) {
            quads += std::size_t{spec.series} * (spec.maxPoints - 1U);
        }
    }
    if (spec.kind == ChartKind::TrendChart) {
        // The digits and separators of every time label (`HH:MM:SS`) and of the two dates; the words of a
        // locale's day period, weekday and month are the node's `glyphBound`.
        const std::size_t events = spec.markerKeys.empty() ? 0 : maxTrendEvents;
        quads += (spec.xTicks.size() + events) * 8 + 2 * 6;
        // Per event: two symbols and a dashed line from the symbol strip to the foot of the plot.
        const std::int32_t line = spec.plot.height + static_cast<std::int32_t>(maxTrendEvents) * trendSymbolRow;
        quads += events * (2 * ChartShape{}.parts.size() + static_cast<std::size_t>(line > 0 ? (line + 2 * chartDash - 1) / (2 * chartDash) : 0));
    }
    return {.vertices = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.vertices),
            .indices  = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.indices),
            .commands = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.commands)};
}

/// Which of the two paged data views a `TableSpec` is (#492). `Unspecified` leads for `ClockFormat`'s reason.
enum class TableKind : std::uint8_t {
    Unspecified,
    Table,
    List,
};

[[nodiscard]] constexpr std::string_view toWire(TableKind kind) noexcept {
    switch (kind) {
        case TableKind::Table:
            return "Table";
        case TableKind::List:
            return "List";
        case TableKind::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<TableKind> tableKindFromWire(std::string_view wire) noexcept {
    for (const TableKind kind : {TableKind::Table, TableKind::List}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

/// The closed kinds of a cell. A cell never carries free text: every word and number shape is the build's.
enum class CellKind : std::uint8_t {
    Unspecified,
    Text,     ///< a key from the node's `texts` list
    Numeric,  ///< a number through one of the node's build-measured templates
    State,    ///< a position in the node's `states` list
};

[[nodiscard]] constexpr std::string_view toWire(CellKind kind) noexcept {
    switch (kind) {
        case CellKind::Text:
            return "Text";
        case CellKind::Numeric:
            return "Numeric";
        case CellKind::State:
            return "State";
        case CellKind::Unspecified:
            break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<CellKind> cellKindFromWire(std::string_view wire) noexcept {
    for (const CellKind kind : {CellKind::Text, CellKind::Numeric, CellKind::State}) {
        if (toWire(kind) == wire) {
            return kind;
        }
    }
    return std::nullopt;
}

inline constexpr std::size_t maxTableColumns     = 6;   ///< the most columns a `Table` declares
inline constexpr std::size_t maxTableRows        = 64;  ///< the largest `max_rows`
inline constexpr std::size_t maxTableRowsPerPage = 12;  ///< the largest `rows_per_page`
inline constexpr std::size_t maxCellWords        = 32;  ///< the most members of `texts` or of `states`

/**
 * @brief A paged table or list of closed-kind cells (#492, ADR-047).
 *
 * A `List` is the one-column case with no header: `columnKeys` is empty and `columnKinds` holds its
 * `item_kind`. `templateIds` names one numeric template per `Numeric` column, in column order. No
 * value is here: rows, their cells and each cell's data quality are the host's.
 */
struct TableSpec {
    TableKind                         kind{TableKind::Unspecified};
    std::string_view                  requirement{};  ///< optional: paging writes no device state
    std::string_view                  source{};
    std::string_view                  colorToken{};  ///< the face; words, numbers and lines take its ink
    std::uint8_t                      maxRows{0};
    std::uint8_t                      rowsPerPage{0};
    std::span<const std::string_view> columnKeys{};
    std::span<const CellKind>         columnKinds{};
    std::span<const std::string_view> textKeys{};
    std::span<const std::string_view> stateKeys{};
    std::span<const std::string_view> templateIds{};
    /// The rendering of each of `templateIds`, as the build measured it: what the device writes.
    std::span<const std::string_view> templatePatterns{};
    TransitionSpec                    transition{};  ///< how a page change is shown (#531)
    std::string_view                  animationRequirement{};  ///< what asks for it; required on a critical node

    [[nodiscard]] constexpr bool operator==(const TableSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && colorToken == other.colorToken && maxRows == other.maxRows
               && rowsPerPage == other.rowsPerPage && std::ranges::equal(columnKeys, other.columnKeys) && std::ranges::equal(columnKinds, other.columnKinds)
               && std::ranges::equal(textKeys, other.textKeys) && std::ranges::equal(stateKeys, other.stateKeys)
               && std::ranges::equal(templateIds, other.templateIds) && std::ranges::equal(templatePatterns, other.templatePatterns)
               && transition == other.transition && animationRequirement == other.animationRequirement;
    }
};

/// How many columns a row has: a `List`'s one.
[[nodiscard]] constexpr std::size_t tableColumns(const TableSpec& spec) noexcept {
    return spec.columnKinds.size();
}

/// Which `Numeric` column `column` is, counting from the first, which is its position in `templateIds`.
[[nodiscard]] constexpr std::size_t tableNumericIndex(const TableSpec& spec, std::size_t column) noexcept {
    std::size_t index = 0;
    for (std::size_t earlier = 0; earlier < column && earlier < spec.columnKinds.size(); ++earlier) {
        index += spec.columnKinds[earlier] == CellKind::Numeric ? 1U : 0U;
    }
    return index;
}

/// Whether the declared bounds let the rows fill more than one page, so the node has a pager.
[[nodiscard]] constexpr bool tablePaged(const TableSpec& spec) noexcept {
    return spec.maxRows > spec.rowsPerPage;
}

// The geometry inside a table, governed for the selection controls' reason.
inline constexpr std::int32_t tableRowHeight    = choiceCellHeight;     ///< the least height of a header or a row
inline constexpr std::int32_t tablePagerHeight  = choiceCellHeight;     ///< the pager under the rows
inline constexpr std::int32_t tableCellMinWidth = 3 * choiceCellHeight;  ///< the least width of one column
inline constexpr std::int32_t tableHeaderRule   = 2;                    ///< the line under a header, in pixels

[[nodiscard]] constexpr std::int32_t tableHeaderHeight(const TableSpec& spec) noexcept {
    return spec.kind == TableKind::Table ? tableRowHeight : 0;
}

/// The area the rows of one page divide between them.
[[nodiscard]] constexpr NodeRect tableBody(const TableSpec& spec, NodeRect bounds) noexcept {
    const std::int32_t header = tableHeaderHeight(spec);
    return NodeRect{.x = bounds.x, .y = bounds.y + header, .width = bounds.width, .height = bounds.height - header - (tablePaged(spec) ? tablePagerHeight : 0)};
}

/// Column `column` of a strip, which divides it with the others.
[[nodiscard]] constexpr NodeRect tableColumn(const TableSpec& spec, NodeRect strip, std::size_t column) noexcept {
    const std::int64_t count = tableColumns(spec) > 0 ? static_cast<std::int64_t>(tableColumns(spec)) : 1;
    const auto         from  = static_cast<std::int32_t>(strip.width * static_cast<std::int64_t>(column) / count);
    const auto         to    = static_cast<std::int32_t>(strip.width * static_cast<std::int64_t>(column + 1) / count);
    return NodeRect{.x = strip.x + from, .y = strip.y, .width = to - from, .height = strip.height};
}

/// The header cell over `column`, for a `Table`.
[[nodiscard]] constexpr NodeRect tableHeaderCell(const TableSpec& spec, NodeRect bounds, std::size_t column) noexcept {
    return tableColumn(spec, NodeRect{.x = bounds.x, .y = bounds.y, .width = bounds.width, .height = tableHeaderHeight(spec)}, column);
}

/// Row `row` of the shown page, which must be below `rowsPerPage`.
[[nodiscard]] constexpr NodeRect tableRow(const TableSpec& spec, NodeRect bounds, std::size_t row) noexcept {
    const NodeRect     body  = tableBody(spec, bounds);
    const std::int64_t count = spec.rowsPerPage > 0 ? spec.rowsPerPage : 1;
    const auto         from  = static_cast<std::int32_t>(body.height * static_cast<std::int64_t>(row) / count);
    const auto         to    = static_cast<std::int32_t>(body.height * static_cast<std::int64_t>(row + 1) / count);
    return NodeRect{.x = body.x, .y = body.y + from, .width = body.width, .height = to - from};
}

[[nodiscard]] constexpr NodeRect tableCell(const TableSpec& spec, NodeRect bounds, std::size_t row, std::size_t column) noexcept {
    return tableColumn(spec, tableRow(spec, bounds, row), column);
}

/// Where a header or a cell writes: inside its inset, so its word or number never meets its neighbour's.
[[nodiscard]] constexpr NodeRect tableLabel(NodeRect cell) noexcept {
    // Two pixels above and below, so a row holds a stacked Vietnamese diacritic; the usual inset at the sides.
    return NodeRect{.x = cell.x + choiceInset, .y = cell.y + 2, .width = cell.width - 2 * choiceInset, .height = cell.height - 4};
}

/// A pager button: a quarter of the node at its own end.
[[nodiscard]] constexpr NodeRect tableButton(NodeRect bounds, bool forward) noexcept {
    const std::int32_t quarter = bounds.width / 4;
    return NodeRect{.x      = forward ? bounds.x + bounds.width - quarter : bounds.x,
                    .y      = bounds.y + bounds.height - tablePagerHeight,
                    .width  = quarter,
                    .height = tablePagerHeight};
}

/// The track between the buttons, which shows where the shown rows lie among all of them.
[[nodiscard]] constexpr NodeRect tableTrack(NodeRect bounds) noexcept {
    const std::int32_t quarter = bounds.width / 4;
    return NodeRect{.x      = bounds.x + quarter + choiceInset,
                    .y      = bounds.y + bounds.height - tablePagerHeight / 2 - choiceInset,
                    .width  = bounds.width - 2 * quarter - 2 * choiceInset,
                    .height = 2 * choiceInset};
}

/// The part of the track the rows `[first, first + rowsPerPage)` of `rows` cover; empty with no rows.
[[nodiscard]] constexpr NodeRect tableThumb(const TableSpec& spec, NodeRect bounds, std::uint32_t rows, std::uint32_t first) noexcept {
    const NodeRect track = tableTrack(bounds);
    if (rows == 0 || first >= rows) {
        return NodeRect{.x = track.x, .y = track.y, .width = 0, .height = track.height};
    }
    const std::int64_t to    = std::min<std::int64_t>(static_cast<std::int64_t>(first) + spec.rowsPerPage, rows);
    const auto         left  = static_cast<std::int32_t>(track.width * static_cast<std::int64_t>(first) / rows);
    const auto         right = static_cast<std::int32_t>(track.width * to / rows);
    return NodeRect{.x = track.x + left, .y = track.y, .width = std::max(right - left, 2), .height = track.height};
}

/// Whether the shape is one the runtime draws: the kinds, the bounds, and a list per kind of cell used.
[[nodiscard]] constexpr bool tableShaped(const TableSpec& spec) noexcept {
    const std::size_t columns = tableColumns(spec);
    if (columns == 0 || columns > maxTableColumns || (spec.kind == TableKind::List ? columns != 1 || !spec.columnKeys.empty() : spec.columnKeys.size() != columns)) {
        return false;
    }
    if (spec.maxRows == 0 || spec.maxRows > maxTableRows || spec.rowsPerPage == 0 || spec.rowsPerPage > maxTableRowsPerPage || spec.rowsPerPage > spec.maxRows) {
        return false;
    }
    std::size_t texts = 0, states = 0, numbers = 0;
    for (const CellKind kind : spec.columnKinds) {
        if (toWire(kind).empty()) {
            return false;
        }
        texts += kind == CellKind::Text ? 1U : 0U;
        states += kind == CellKind::State ? 1U : 0U;
        numbers += kind == CellKind::Numeric ? 1U : 0U;
    }
    return (texts == 0) == spec.textKeys.empty() && (states == 0) == spec.stateKeys.empty() && spec.templateIds.size() == numbers && spec.templatePatterns.size() == numbers
           && spec.textKeys.size() <= maxCellWords && spec.stateKeys.size() <= maxCellWords;
}

/// Whether the node can hold its header, a page of rows and its pager.
[[nodiscard]] constexpr bool tableFits(const TableSpec& spec, NodeRect bounds) noexcept {
    if (spec.rowsPerPage == 0 || tableColumns(spec) == 0 || bounds.width / static_cast<std::int32_t>(tableColumns(spec)) < tableCellMinWidth) {
        return false;
    }
    if (tablePaged(spec) && bounds.width < 4 * tablePagerHeight) {
        return false;
    }
    return tableBody(spec, bounds).height >= static_cast<std::int32_t>(spec.rowsPerPage) * tableRowHeight;
}

/**
 * @brief What a table records on its fullest page besides the glyphs, which depend on the words bound.
 *
 * The face, a face under each header and each word cell, the rules between rows, a data-quality mark of
 * two primitives on every cell, and the pager. A word or a number adds one quad per glyph.
 */
[[nodiscard]] constexpr mdux::draw::PrimitiveCost tableCost(const TableSpec& spec) noexcept {
    const std::size_t cells = static_cast<std::size_t>(spec.rowsPerPage) * tableColumns(spec);
    // Face, header faces and rule, row rules, word faces, then the marks: the widest pair is two borders.
    const std::size_t quads = 1 + spec.columnKeys.size() + 1 + spec.rowsPerPage + cells;
    mdux::draw::PrimitiveCost cost{.vertices = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.vertices),
                                   .indices  = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.indices),
                                   .commands = static_cast<std::uint32_t>(quads * mdux::draw::quadCost.commands)};
    for (std::size_t cell = 0; cell < cells; ++cell) {
        cost = cost + mdux::draw::borderCost + mdux::draw::quadCost;
    }
    if (tablePaged(spec)) {
        // Two button outlines, two chevrons of two lines each, the track's outline and the thumb.
        cost = cost + mdux::draw::borderCost + mdux::draw::borderCost + mdux::draw::borderCost;
        for (std::size_t quad = 0; quad < 5; ++quad) {
            cost = cost + mdux::draw::quadCost;
        }
    }
    return cost;
}

// ----------------------------------------------------------------------------------------------------------------
// Alarm presentation (#537, ADR-062): the one closed priority set, shared with whatever else shows an alarm state.
// ----------------------------------------------------------------------------------------------------------------

/// The closed `alarm_priority` set. Bound by the host, never authored.
enum class AlarmPriority : std::uint8_t {
    Unspecified,  ///< never a valid binding; the aggregate default
    High,
    Medium,
    Low,
};

inline constexpr std::array<AlarmPriority, 3> alarmPriorities{AlarmPriority::High, AlarmPriority::Medium, AlarmPriority::Low};

[[nodiscard]] constexpr std::string_view toWire(AlarmPriority priority) noexcept {
    switch (priority) {
        case AlarmPriority::High:        return "High";
        case AlarmPriority::Medium:      return "Medium";
        case AlarmPriority::Low:         return "Low";
        case AlarmPriority::Unspecified: return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<AlarmPriority> alarmPriorityFromWire(std::string_view wire) noexcept {
    for (const AlarmPriority priority : alarmPriorities) {
        if (wire == toWire(priority)) {
            return priority;
        }
    }
    return std::nullopt;
}

/// The colour of a priority's mark. Colour never carries the priority alone: see the bars and the word. `Medium`
/// and `Low` share one colour, and are told apart by bars, word and flashing.
[[nodiscard]] constexpr std::string_view alarmColorToken(AlarmPriority priority) noexcept {
    switch (priority) {
        case AlarmPriority::High:        return "Theme.Colors.Fault";
        case AlarmPriority::Medium:      return "Theme.Colors.Alert";
        case AlarmPriority::Low:         return "Theme.Colors.Alert";
        case AlarmPriority::Unspecified: return {};
    }
    return {};
}

/// The fixed key of a priority's word, required in every approved locale of a screen that shows alarms.
[[nodiscard]] constexpr std::string_view alarmWordKey(AlarmPriority priority) noexcept {
    switch (priority) {
        case AlarmPriority::High:        return "STR-ALARM-HIGH";
        case AlarmPriority::Medium:      return "STR-ALARM-MEDIUM";
        case AlarmPriority::Low:         return "STR-ALARM-LOW";
        case AlarmPriority::Unspecified: return {};
    }
    return {};
}

/// The shape of a priority's mark: this many upright bars.
[[nodiscard]] constexpr std::int32_t alarmBars(AlarmPriority priority) noexcept {
    switch (priority) {
        case AlarmPriority::High:        return 3;
        case AlarmPriority::Medium:      return 2;
        case AlarmPriority::Low:         return 1;
        case AlarmPriority::Unspecified: return 0;
    }
    return 0;
}

/// The flashing period of a priority over injected time, or 0 for a steady mark. A property of the priority,
/// never of a screen; the host's reduced-motion setting does not remove it.
[[nodiscard]] constexpr std::uint32_t alarmFlashPeriodMs(AlarmPriority priority) noexcept {
    switch (priority) {
        case AlarmPriority::High:        return 500;
        case AlarmPriority::Medium:      return 2000;
        case AlarmPriority::Low:         return 0;
        case AlarmPriority::Unspecified: return 0;
    }
    return 0;
}

/// Whether the mark is drawn filled at `nowMs`: an unacknowledged alarm flashes between filled and outlined, or is
/// steadily filled when its priority does not flash; an acknowledged one is steadily outlined.
[[nodiscard]] constexpr bool alarmFilled(AlarmPriority priority, bool acknowledged, std::uint64_t nowMs) noexcept {
    if (acknowledged) {
        return false;
    }
    const std::uint32_t period = alarmFlashPeriodMs(priority);
    return period == 0 || nowMs % period < period / 2U;
}

enum class AlarmKind : std::uint8_t {
    Unspecified,
    Banner,  ///< `AlarmBanner`: at most one alarm
    List,    ///< `AlarmList`: up to `maxRows` alarms, in the host's order
};

/// The spelling of the component each kind is.
[[nodiscard]] constexpr std::string_view toWire(AlarmKind kind) noexcept {
    switch (kind) {
        case AlarmKind::Banner:      return "AlarmBanner";
        case AlarmKind::List:        return "AlarmList";
        case AlarmKind::Unspecified: return {};
    }
    return {};
}

[[nodiscard]] constexpr std::optional<AlarmKind> alarmKindFromWire(std::string_view wire) noexcept {
    for (const AlarmKind kind : {AlarmKind::Banner, AlarmKind::List}) {
        if (wire == toWire(kind)) {
            return kind;
        }
    }
    return std::nullopt;
}

struct AlarmSpec {
    AlarmKind                         kind{AlarmKind::Unspecified};
    std::string_view                  requirement{};
    std::string_view                  source{};
    std::span<const std::string_view> messageKeys{};  ///< the closed `messages` list, selected by index
    std::uint8_t                      maxRows{0};     ///< 1 on a banner

    [[nodiscard]] constexpr bool operator==(const AlarmSpec& other) const noexcept {
        return kind == other.kind && requirement == other.requirement && source == other.source && maxRows == other.maxRows
               && std::ranges::equal(messageKeys, other.messageKeys);
    }
};

inline constexpr std::size_t  maxAlarmRows        = 8;
inline constexpr std::size_t  maxAlarmMessages    = 64;
inline constexpr std::int32_t alarmInset          = 4;    ///< between a row's edge and what it holds
inline constexpr std::int32_t alarmGap            = 8;    ///< between the mark, the word and the message
inline constexpr std::int32_t alarmMarkExtent     = 32;   ///< the mark's side, where a row is tall enough
inline constexpr std::int32_t alarmWordExtent     = 128;  ///< the priority word's widest column
inline constexpr std::int32_t alarmRowLeast       = 24;   ///< the shortest row
inline constexpr std::int32_t alarmMessageLeast   = 64;   ///< the narrowest message column

/// Row `row` of an alarm node, top down: the node's height shared equally by its `maxRows`.
[[nodiscard]] constexpr NodeRect alarmRow(const AlarmSpec& spec, NodeRect bounds, std::size_t row) noexcept {
    const std::int32_t height = bounds.height / std::max<std::int32_t>(spec.maxRows, 1);
    return {.x = bounds.x, .y = bounds.y + static_cast<std::int32_t>(row) * height, .width = bounds.width, .height = height};
}

/// The square the priority mark is drawn in.
[[nodiscard]] constexpr NodeRect alarmMark(NodeRect row) noexcept {
    const std::int32_t side = std::max(std::min(alarmMarkExtent, row.height - 2 * alarmInset), 0);
    return {.x = row.x + alarmInset, .y = row.y + (row.height - side) / 2, .width = side, .height = side};
}

/// Bar `bar` of the `alarmBars(priority)` bars inside `mark`.
[[nodiscard]] constexpr NodeRect alarmBar(NodeRect mark, AlarmPriority priority, std::size_t bar) noexcept {
    const std::int32_t width = std::max(mark.width / 8, 2);
    const std::int32_t span  = (2 * alarmBars(priority) - 1) * width;
    const std::int32_t inset = std::max(mark.height / 5, 2);
    return {.x      = mark.x + (mark.width - span) / 2 + static_cast<std::int32_t>(bar) * 2 * width,
            .y      = mark.y + inset,
            .width  = width,
            .height = mark.height - 2 * inset};
}

/// Where the priority's word is drawn.
[[nodiscard]] constexpr NodeRect alarmWord(NodeRect row) noexcept {
    const NodeRect mark = alarmMark(row);
    return {.x      = mark.x + mark.width + alarmGap,
            .y      = row.y + alarmInset / 2,
            .width  = std::min(row.width / 4, alarmWordExtent),
            .height = row.height - alarmInset};
}

/// Where the message is drawn: the rest of the row.
[[nodiscard]] constexpr NodeRect alarmMessage(NodeRect row) noexcept {
    const NodeRect     word = alarmWord(row);
    const std::int32_t x    = word.x + word.width + alarmGap;
    return {.x = x, .y = word.y, .width = row.x + row.width - alarmInset - x, .height = word.height};
}

[[nodiscard]] constexpr bool alarmFits(const AlarmSpec& spec, NodeRect bounds) noexcept {
    if (spec.maxRows == 0 || spec.maxRows > maxAlarmRows) {
        return false;
    }
    const NodeRect row = alarmRow(spec, bounds, 0);
    return row.height >= alarmRowLeast && alarmMessage(row).width >= alarmMessageLeast;
}

/// The most solid primitives an alarm node records beside its words: the region's four edges, and per row the
/// mark's face or outline and its bars.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost alarmCost(const AlarmSpec& spec) noexcept {
    mdux::draw::PrimitiveCost cost = mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost;
    for (std::size_t row = 0; row < spec.maxRows && row < maxAlarmRows; ++row) {
        cost = cost + mdux::draw::borderCost + mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost;
    }
    return cost;
}

// ----------------------------------------------------------------------------------------------------------------
// Parameter tile (#538, ADR-064): one parameter's label, value with its unit, limits and alarm state.
// ----------------------------------------------------------------------------------------------------------------

struct ParameterTileSpec {
    std::string_view requirement{};
    std::string_view labelKey{};
    std::string_view templateId{};    ///< `template:`, as on a `NumericDisplay`; the value and both limits are written in it
    std::string_view source{};
    std::string_view limitsSource{};  ///< `limits_source:`
    std::string_view colorToken{};
    std::uint8_t     fontIndex{0};    ///< the value's typography role; the label, limits and alarm word are Body
    std::string_view unit{};          ///< the symbol of `unit:`, which the template's rendering ends with
    std::string_view pattern{};       ///< the template's compiled rendering; a bound one has to be exactly this

    [[nodiscard]] constexpr bool operator==(const ParameterTileSpec&) const noexcept = default;
};

inline constexpr std::int32_t tileInset        = 4;   ///< between the tile's edge and what it holds
inline constexpr std::int32_t tileGap          = 4;   ///< between two areas
inline constexpr std::int32_t tileHeader       = 24;  ///< the height of the label and alarm-state row
inline constexpr std::int32_t tileWordExtent   = 112;  ///< the alarm word's widest column
inline constexpr std::int32_t tileMarkSide     = 20;  ///< the alarm mark's side
inline constexpr std::int32_t tileLimitExtent  = 96;  ///< the limits' widest column
inline constexpr std::int32_t tileMarkerWidth  = 8;   ///< the bar that says which limit is which
inline constexpr std::int32_t tileMarkerHeight = 3;
inline constexpr std::int32_t tileLeastHeight  = 80;  ///< the header and two limit rows
inline constexpr std::int32_t tileValueLeast   = 64;  ///< the narrowest value column

/// The one internal arrangement of a tile, solved from its rectangle alone (ADR-064). The alarm word and its mark
/// close the header's end, the label takes the rest of it; below, the value with its unit takes the start and the
/// limits a column at the end, the high one above the low one.
struct TileLayout {
    NodeRect label{};
    NodeRect mark{};
    NodeRect word{};
    NodeRect value{};
    NodeRect high{};
    NodeRect low{};
    NodeRect highMarker{};  ///< a bar at the top of the high limit
    NodeRect lowMarker{};   ///< a bar at the bottom of the low limit
};

[[nodiscard]] constexpr TileLayout parameterTileLayout(NodeRect bounds) noexcept {
    const std::int32_t left  = bounds.x + tileInset;
    const std::int32_t right = bounds.x + bounds.width - tileInset;
    const std::int32_t top   = bounds.y + tileInset;
    const std::int32_t word  = std::max(std::min(bounds.width / 3, tileWordExtent), 0);
    const std::int32_t limit = std::max(std::min(bounds.width / 3, tileLimitExtent), 0);
    const std::int32_t body  = top + tileHeader + tileGap;
    const std::int32_t half  = std::max((bounds.y + bounds.height - tileInset - body) / 2, 0);
    TileLayout         layout;
    layout.word       = {.x = right - word, .y = top, .width = word, .height = tileHeader};
    layout.mark       = {.x = layout.word.x - tileGap - tileMarkSide, .y = top + (tileHeader - tileMarkSide) / 2, .width = tileMarkSide, .height = tileMarkSide};
    layout.label      = {.x = left, .y = top, .width = std::max(layout.mark.x - tileGap - left, 0), .height = tileHeader};
    layout.high       = {.x = right - limit, .y = body, .width = limit, .height = half};
    layout.low        = {.x = right - limit, .y = body + half, .width = limit, .height = half};
    layout.highMarker = {.x = layout.high.x - tileGap - tileMarkerWidth, .y = layout.high.y + 2, .width = tileMarkerWidth, .height = tileMarkerHeight};
    layout.lowMarker  = {.x = layout.highMarker.x, .y = layout.low.y + layout.low.height - 2 - tileMarkerHeight, .width = tileMarkerWidth,
                         .height = tileMarkerHeight};
    layout.value      = {.x = left, .y = body, .width = std::max(layout.highMarker.x - tileGap - left, 0), .height = 2 * half};
    return layout;
}

[[nodiscard]] constexpr bool parameterTileFits(NodeRect bounds) noexcept {
    return bounds.height >= tileLeastHeight && parameterTileLayout(bounds).value.width >= tileValueLeast;
}

/// The most solid primitives a tile records beside its text: its border, the alarm mark and its bars, and the two
/// limit markers.
[[nodiscard]] constexpr mdux::draw::PrimitiveCost parameterTileCost() noexcept {
    return mdux::draw::borderCost + mdux::draw::borderCost + mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost + mdux::draw::quadCost
           + mdux::draw::quadCost + mdux::draw::quadCost;
}

/// The closed `dialog_buttons` set (#533, ADR-061): which answers a dialog offers. There is no free button list.
enum class DialogButtons : std::uint8_t { Unspecified, Ok, OkCancel, YesNo, ConfirmCancel };

[[nodiscard]] constexpr std::string_view toWire(DialogButtons buttons) noexcept {
    switch (buttons) {
        case DialogButtons::Ok:            return "Ok";
        case DialogButtons::OkCancel:      return "OkCancel";
        case DialogButtons::YesNo:         return "YesNo";
        case DialogButtons::ConfirmCancel: return "ConfirmCancel";
        case DialogButtons::Unspecified:   break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DialogButtons> dialogButtonsFromWire(std::string_view wire) noexcept {
    for (const DialogButtons buttons : {DialogButtons::Ok, DialogButtons::OkCancel, DialogButtons::YesNo, DialogButtons::ConfirmCancel}) {
        if (wire == toWire(buttons)) {
            return buttons;
        }
    }
    return std::nullopt;
}

/// How many answers a set offers; 0 for `Unspecified`.
[[nodiscard]] constexpr std::size_t dialogAnswers(DialogButtons buttons) noexcept {
    switch (buttons) {
        case DialogButtons::Ok:            return 1;
        case DialogButtons::OkCancel:
        case DialogButtons::YesNo:
        case DialogButtons::ConfirmCancel: return 2;
        case DialogButtons::Unspecified:   break;
    }
    return 0;
}

/// The member's button name for answer `answer`, which is what reaches the host with the dialog's `source`;
/// empty past the set. The affirmative answer is first, in reading order.
[[nodiscard]] constexpr std::string_view dialogAnswerName(DialogButtons buttons, std::size_t answer) noexcept {
    if (answer >= dialogAnswers(buttons)) {
        return {};
    }
    switch (buttons) {
        case DialogButtons::Ok:            return "Ok";
        case DialogButtons::OkCancel:      return answer == 0 ? "Ok" : "Cancel";
        case DialogButtons::YesNo:         return answer == 0 ? "Yes" : "No";
        case DialogButtons::ConfirmCancel: return answer == 0 ? "Confirm" : "Cancel";
        case DialogButtons::Unspecified:   break;
    }
    return {};
}

/// The text key answer `answer`'s word is drawn from. The keys are fixed, so every approved text package of a
/// screen holding a dialog has to carry the words of its set.
[[nodiscard]] constexpr std::string_view dialogAnswerKey(DialogButtons buttons, std::size_t answer) noexcept {
    const std::string_view name = dialogAnswerName(buttons, answer);
    if (name == "Ok") {
        return "STR-DIALOG-OK";
    }
    if (name == "Cancel") {
        return "STR-DIALOG-CANCEL";
    }
    if (name == "Yes") {
        return "STR-DIALOG-YES";
    }
    if (name == "No") {
        return "STR-DIALOG-NO";
    }
    return name == "Confirm" ? std::string_view{"STR-DIALOG-CONFIRM"} : std::string_view{};
}

/// The answer `escape()` gives: the set's `Cancel`, or the number of answers where it has none.
[[nodiscard]] constexpr std::size_t dialogCancelAnswer(DialogButtons buttons) noexcept {
    return buttons == DialogButtons::OkCancel || buttons == DialogButtons::ConfirmCancel ? 1U : dialogAnswers(buttons);
}

/// `Dialog` holds child content below its title; `MessageBox` holds one text.
enum class DialogKind : std::uint8_t { Unspecified, Dialog, MessageBox };

[[nodiscard]] constexpr std::string_view toWire(DialogKind kind) noexcept {
    switch (kind) {
        case DialogKind::Dialog:      return "Dialog";
        case DialogKind::MessageBox:  return "MessageBox";
        case DialogKind::Unspecified: break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DialogKind> dialogKindFromWire(std::string_view wire) noexcept {
    if (wire == "Dialog") {
        return DialogKind::Dialog;
    }
    if (wire == "MessageBox") {
        return DialogKind::MessageBox;
    }
    return std::nullopt;
}

/// A closed question over a modal layer (#533, ADR-061). Its answers go to `source` by name; where it sits in a
/// product's layer, every answer also closes the layer.
struct DialogSpec {
    DialogKind       kind{DialogKind::Unspecified};
    DialogButtons    buttons{DialogButtons::Unspecified};
    std::string_view titleKey{};
    std::string_view textKey{};      ///< `MessageBox` only
    std::string_view source{};
    std::string_view requirement{};  ///< required on a `Dialog`

    [[nodiscard]] constexpr bool operator==(const DialogSpec&) const noexcept = default;
};

inline constexpr std::int32_t dialogInset        = 8;   ///< between a dialog's edge and its content
inline constexpr std::int32_t dialogTitleHeight  = 40;  ///< the band the title is drawn in
inline constexpr std::int32_t dialogButtonHeight = 56;  ///< an answer's face
inline constexpr std::int32_t dialogButtonBand   = dialogButtonHeight + 2 * dialogInset;
inline constexpr std::int32_t dialogButtonWidth  = 160;  ///< an answer's face, where the dialog is wide enough
inline constexpr std::int32_t dialogLeastButton  = 64;   ///< the narrowest face a dialog may give an answer

[[nodiscard]] constexpr NodeRect dialogTitle(NodeRect bounds) noexcept {
    return {.x = bounds.x + dialogInset, .y = bounds.y + dialogInset / 2, .width = bounds.width - 2 * dialogInset, .height = dialogTitleHeight - dialogInset};
}

/// What is left between the title and the answers: a `MessageBox`'s text, or a `Dialog`'s children.
[[nodiscard]] constexpr NodeRect dialogBody(NodeRect bounds) noexcept {
    return {.x      = bounds.x + dialogInset,
            .y      = bounds.y + dialogTitleHeight,
            .width  = bounds.width - 2 * dialogInset,
            .height = bounds.height - dialogTitleHeight - dialogButtonBand};
}

/// The face of answer `answer`: the answers sit side by side at the bottom, towards the reading end.
[[nodiscard]] constexpr NodeRect dialogButton(const DialogSpec& spec, NodeRect bounds, std::size_t answer) noexcept {
    const auto count = static_cast<std::int32_t>(std::max<std::size_t>(dialogAnswers(spec.buttons), 1));
    const auto width = std::min(dialogButtonWidth, (bounds.width - (count + 1) * dialogInset) / count);
    const auto after = count - static_cast<std::int32_t>(answer);
    return {.x      = bounds.x + bounds.width - after * (width + dialogInset),
            .y      = bounds.y + bounds.height - dialogInset - dialogButtonHeight,
            .width  = width,
            .height = dialogButtonHeight};
}

/// Whether the node holds a title, a body and every answer.
[[nodiscard]] constexpr bool dialogFits(const DialogSpec& spec, NodeRect bounds) noexcept {
    const NodeRect body = dialogBody(bounds);
    return dialogAnswers(spec.buttons) > 0 && body.width > 0 && body.height > 0 && dialogButton(spec, bounds, 0).width >= dialogLeastButton;
}

// Grouping containers (#532, ADR-070). A `Card` is a titled, bordered ground under its content; `Tabs` and
// `Pager` show one of several compiled arrangements. The authored component is `Card`: `Panel` already names
// the node the compiler synthesises under a `Row` background.

struct CardSpec {
    std::string_view titleKey{};    ///< empty for a card with no title
    std::string_view colorToken{};  ///< the background
    std::uint8_t     stroke{0};     ///< border width in pixels, a `Theme.Stroke` token; 0 draws none

    [[nodiscard]] constexpr bool operator==(const CardSpec&) const noexcept = default;
};

inline constexpr std::int32_t cardInset       = 8;   ///< between a card's edge and its content
inline constexpr std::int32_t cardTitleHeight = 40;  ///< the band a title is drawn in

[[nodiscard]] constexpr NodeRect cardTitle(NodeRect bounds) noexcept {
    return {.x = bounds.x + cardInset, .y = bounds.y + cardInset / 2, .width = bounds.width - 2 * cardInset, .height = cardTitleHeight - cardInset};
}

/// Where a card's children are laid out: inside the inset, below the title band when there is one.
[[nodiscard]] constexpr NodeRect cardBody(bool titled, NodeRect bounds) noexcept {
    const std::int32_t top = titled ? cardTitleHeight : cardInset;
    return {.x = bounds.x + cardInset, .y = bounds.y + top, .width = bounds.width - 2 * cardInset, .height = bounds.height - top - cardInset};
}

[[nodiscard]] constexpr bool cardFits(const CardSpec& spec, NodeRect bounds) noexcept {
    const NodeRect body = cardBody(!spec.titleKey.empty(), bounds);
    return body.width > 0 && body.height > 0;
}

/// `Tabs` selects by pressing a tab; `Pager` moves one page at a time; a `Wizard` (#535, ADR-073) moves one step at
/// a time and forward only from completed steps.
enum class PagedKind : std::uint8_t { Unspecified, Tabs, Pager, Wizard };

[[nodiscard]] constexpr std::string_view toWire(PagedKind kind) noexcept {
    switch (kind) {
        case PagedKind::Tabs:        return "Tabs";
        case PagedKind::Pager:       return "Pager";
        case PagedKind::Wizard:      return "Wizard";
        case PagedKind::Unspecified: break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<PagedKind> pagedKindFromWire(std::string_view wire) noexcept {
    if (wire == "Tabs") {
        return PagedKind::Tabs;
    }
    if (wire == "Pager") {
        return PagedKind::Pager;
    }
    if (wire == "Wizard") {
        return PagedKind::Wizard;
    }
    return std::nullopt;
}

inline constexpr std::size_t leastPages = 2;
inline constexpr std::size_t maxTabs    = 8;
inline constexpr std::size_t maxPages   = 16;

struct PagedSpec {
    PagedKind                         kind{PagedKind::Unspecified};
    std::span<const std::string_view> tabKeys{};  ///< `Tabs` and `Wizard`: one title per child
    std::uint8_t                      pages{0};   ///< `Pager`: the number of children
    std::string_view                  source{};   ///< the host value holding the page shown
    std::string_view                  requirement{};  ///< required on a `Wizard`
    TransitionSpec                    transition{};   ///< `Wizard` only: the change of step

    [[nodiscard]] constexpr bool operator==(const PagedSpec& other) const noexcept {
        return kind == other.kind && pages == other.pages && source == other.source && requirement == other.requirement
               && transition == other.transition && std::ranges::equal(tabKeys, other.tabKeys);
    }
};

/// Whether the kind names its pages: a tab or a step has a title.
[[nodiscard]] constexpr bool pagedTitled(PagedKind kind) noexcept {
    return kind == PagedKind::Tabs || kind == PagedKind::Wizard;
}

/// The number of pages: one per title for `Tabs` and `Wizard`, `pages` for `Pager`.
[[nodiscard]] constexpr std::size_t pageCount(const PagedSpec& spec) noexcept {
    return pagedTitled(spec.kind) ? spec.tabKeys.size() : spec.pages;
}

/// The face of a tab that is not shown: the screen's ground, so only the shown tab stands out as a block.
inline constexpr std::string_view unshownTabToken = "Theme.Colors.Background";

inline constexpr std::int32_t pagedStripHeight = 56;  ///< the row of tabs, or of the pager's buttons
inline constexpr std::int32_t leastTabWidth    = 64;
inline constexpr std::int32_t pagerButtonWidth = 96;
inline constexpr std::int32_t pagerTrackInset  = 8;

/// The row of tabs or steps at the top of a `Tabs` or `Wizard`, or of buttons at the bottom of a `Pager`.
[[nodiscard]] constexpr NodeRect pagedStrip(const PagedSpec& spec, NodeRect bounds) noexcept {
    const std::int32_t y = pagedTitled(spec.kind) ? bounds.y : bounds.y + bounds.height - pagedStripHeight;
    return {.x = bounds.x, .y = y, .width = bounds.width, .height = pagedStripHeight};
}

/// Where each page is laid out: what the strip leaves. A `Wizard` has its steps above and its buttons below.
[[nodiscard]] constexpr NodeRect pagedBody(PagedKind kind, NodeRect bounds) noexcept {
    const std::int32_t y      = pagedTitled(kind) ? bounds.y + pagedStripHeight : bounds.y;
    const std::int32_t strips = kind == PagedKind::Wizard ? 2 * pagedStripHeight : pagedStripHeight;
    return {.x = bounds.x, .y = y, .width = bounds.width, .height = bounds.height - strips};
}

/// Tab `index`: an equal share of the strip, an indivisible remainder left after the last.
[[nodiscard]] constexpr NodeRect tabCell(const PagedSpec& spec, NodeRect bounds, std::size_t index) noexcept {
    const auto count = static_cast<std::int32_t>(std::max<std::size_t>(spec.tabKeys.size(), 1));
    const auto width = bounds.width / count;
    return {.x = bounds.x + static_cast<std::int32_t>(index) * width, .y = bounds.y, .width = width, .height = pagedStripHeight};
}

/// A tab's face, inside its cell, and where its word starts on it. The runtime and the verifier both read these.
[[nodiscard]] constexpr NodeRect tabFace(NodeRect cell) noexcept {
    return {.x = cell.x + 2, .y = cell.y + 2, .width = cell.width - 4, .height = cell.height - 4};
}

[[nodiscard]] constexpr NodeRect tabLabel(NodeRect cell) noexcept {
    return {.x = cell.x + 8, .y = cell.y + 16, .width = cell.width - 16, .height = cell.height - 32};
}

// A `Wizard`'s step cell (#535): a check box that is ticked once the step is done, the step's word, and a bar under
// the current one. All shape, none of it colour (ADR-034).

[[nodiscard]] constexpr NodeRect stepMark(NodeRect cell) noexcept {
    return {.x = cell.x + (cell.width - choiceMarkExtent) / 2, .y = cell.y + 4, .width = choiceMarkExtent, .height = choiceMarkExtent};
}

[[nodiscard]] constexpr NodeRect stepLabel(NodeRect cell) noexcept {
    return {.x = cell.x + 8, .y = cell.y + 24, .width = cell.width - 16, .height = cell.height - 32};
}

[[nodiscard]] constexpr NodeRect stepBar(NodeRect cell) noexcept {
    return {.x = cell.x + 4, .y = cell.y + cell.height - 6, .width = cell.width - 8, .height = 4};
}

/// The previous button, or with `forward` the next one.
[[nodiscard]] constexpr NodeRect pagerButton(NodeRect bounds, bool forward) noexcept {
    return {.x      = forward ? bounds.x + bounds.width - pagerButtonWidth : bounds.x,
            .y      = bounds.y + bounds.height - pagedStripHeight,
            .width  = pagerButtonWidth,
            .height = pagedStripHeight};
}

/// The bar between a pager's buttons, whose filled share says which page is shown.
[[nodiscard]] constexpr NodeRect pagerTrack(NodeRect bounds) noexcept {
    return {.x      = bounds.x + pagerButtonWidth + pagerTrackInset,
            .y      = bounds.y + bounds.height - pagedStripHeight / 2 - 4,
            .width  = bounds.width - 2 * (pagerButtonWidth + pagerTrackInset),
            .height = 8};
}

/// The share of the track page `page` of `count` fills.
[[nodiscard]] constexpr NodeRect pagerThumb(NodeRect bounds, std::size_t count, std::size_t page) noexcept {
    const NodeRect     track = pagerTrack(bounds);
    const std::int32_t share = track.width / static_cast<std::int32_t>(std::max<std::size_t>(count, 1));
    return {.x = track.x + static_cast<std::int32_t>(page) * share, .y = track.y, .width = share, .height = track.height};
}

[[nodiscard]] constexpr bool pagedFits(const PagedSpec& spec, NodeRect bounds) noexcept {
    const NodeRect body = pagedBody(spec.kind, bounds);
    if (body.width <= 0 || body.height <= 0) {
        return false;
    }
    if (pagedTitled(spec.kind)) {
        return !spec.tabKeys.empty() && tabCell(spec, bounds, 0).width >= leastTabWidth
               && (spec.kind == PagedKind::Tabs || bounds.width >= 2 * pagerButtonWidth);
    }
    return pagerTrack(bounds).width >= static_cast<std::int32_t>(4 * pageCount(spec));
}

// Menus (#534, ADR-071). A `Menu` is a list of items, each leading to one screen of the product's compiled
// navigation graph. It pages by whole pages and refuses at either end (ADR-047); the strip is the `Pager`'s.

inline constexpr std::int32_t menuRowHeight = pagedStripHeight;  ///< one item
inline constexpr std::size_t  maxMenuItems  = 32;

struct MenuSpec {
    std::span<const std::string_view> itemKeys{};  ///< one word per item
    std::span<const std::string_view> targets{};   ///< one screen id per item, a node of the navigation graph
    std::uint8_t                      rows{0};     ///< items on a page, from the node's height (`menuRows()`)
    std::string_view                  requirement{};  ///< optional: a menu changes the screen, not device state

    [[nodiscard]] constexpr bool operator==(const MenuSpec& other) const noexcept {
        return rows == other.rows && requirement == other.requirement && std::ranges::equal(itemKeys, other.itemKeys)
               && std::ranges::equal(targets, other.targets);
    }
};

/// How many items a menu of `items` in a node `height` tall shows at once: all of them, or else as many as fit
/// above the paging strip. 0 where not even one does.
[[nodiscard]] constexpr std::size_t menuRows(std::size_t items, std::int32_t height) noexcept {
    if (height >= 0 && static_cast<std::size_t>(height / menuRowHeight) >= items) {
        return items;
    }
    return height < pagedStripHeight ? 0U : static_cast<std::size_t>((height - pagedStripHeight) / menuRowHeight);
}

[[nodiscard]] constexpr bool menuPaged(const MenuSpec& spec) noexcept {
    return spec.rows > 0 && spec.itemKeys.size() > spec.rows;
}

/// The number of pages; one for a menu that shows every item.
[[nodiscard]] constexpr std::size_t menuPages(const MenuSpec& spec) noexcept {
    return spec.rows == 0 ? 0U : (spec.itemKeys.size() + spec.rows - 1U) / spec.rows;
}

/// Row `row` of a page, which holds item `page * rows + row`.
[[nodiscard]] constexpr NodeRect menuRow(NodeRect bounds, std::size_t row) noexcept {
    return {.x = bounds.x, .y = bounds.y + static_cast<std::int32_t>(row) * menuRowHeight, .width = bounds.width, .height = menuRowHeight};
}

/// Whether the node holds its rows, and its two paging buttons and track where it pages.
[[nodiscard]] constexpr bool menuFits(const MenuSpec& spec, NodeRect bounds) noexcept {
    if (spec.rows == 0 || bounds.width < leastTabWidth) {
        return false;
    }
    return !menuPaged(spec) || pagerTrack(bounds).width >= static_cast<std::int32_t>(4 * menuPages(spec));
}

// Drawers (#534, ADR-072). A `Drawer` is a panel at a logical edge of an `Overlay`, shown while the host binds it
// open. It and its content are one popup layer: the compiler keeps it off everything `layerMayCover()` refuses.

/// The closed `edge` set. `Start` and `End` are logical: the right-to-left arrangement reflects the rectangle (ADR-056).
enum class DrawerEdge : std::uint8_t { Unspecified, Start, End };

[[nodiscard]] constexpr std::string_view toWire(DrawerEdge edge) noexcept {
    switch (edge) {
        case DrawerEdge::Start:       return "Start";
        case DrawerEdge::End:         return "End";
        case DrawerEdge::Unspecified: break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<DrawerEdge> drawerEdgeFromWire(std::string_view wire) noexcept {
    for (const DrawerEdge edge : {DrawerEdge::Start, DrawerEdge::End}) {
        if (wire == toWire(edge)) {
            return edge;
        }
    }
    return std::nullopt;
}

struct DrawerSpec {
    DrawerEdge       edge{DrawerEdge::Unspecified};
    std::string_view source{};        ///< the host's open or closed state
    std::string_view requirement{};   ///< optional: opening a drawer changes no device state
    TransitionSpec   transition{};    ///< undeclared: opening and closing are immediate

    [[nodiscard]] constexpr bool operator==(const DrawerSpec&) const noexcept = default;
};

inline constexpr std::int32_t drawerInset = 8;  ///< between a drawer's outline and its content

/// `PageRef::child` of a node held by a `Drawer`, the drawer's own node included: no pager has so many children.
inline constexpr std::uint8_t drawerChild = 255;

// Transient notices (#536, ADR-074). A `Toast` shows one of a closed set of notices for a bounded time, out of a
// bounded queue the host owns (`mdux.medui.notice`). It carries nothing safety related and takes no input.

inline constexpr std::size_t   maxNoticeQueue      = 8;      ///< provisional: no evidence fixes it (ADR-074)
inline constexpr std::size_t   maxNoticeMessages   = 16;     ///< the closed set one `Toast` selects from
inline constexpr std::uint32_t minNoticeDurationMs = 2000;   ///< provisional
inline constexpr std::uint32_t maxNoticeDurationMs = 60000;  ///< provisional
inline constexpr std::int32_t  noticeInsetX        = 12;
inline constexpr std::int32_t  noticeInsetY        = 8;

/// How long a notice may be shown: within the range, a whole number of animation steps.
[[nodiscard]] constexpr bool isNoticeDuration(std::uint32_t durationMs) noexcept {
    return durationMs >= minNoticeDurationMs && durationMs <= maxNoticeDurationMs && durationMs % animationStepMs == 0;
}

struct ToastSpec {
    std::span<const std::string_view> messageKeys{};  ///< the closed set, selected by index
    std::string_view                  source{};       ///< the host's notice stream
    std::uint32_t                     durationMs{0};  ///< how long each notice is shown, its fades included
    std::uint8_t                      queue{0};       ///< the queue's capacity, the notice shown included
    TransitionSpec                    fade{};         ///< undeclared: a notice appears and expires at once

    [[nodiscard]] constexpr bool operator==(const ToastSpec& other) const noexcept {
        return std::ranges::equal(messageKeys, other.messageKeys) && source == other.source && durationMs == other.durationMs && queue == other.queue
               && fade == other.fade;
    }
};

/// Where a notice's word is drawn.
[[nodiscard]] constexpr NodeRect noticeLabel(NodeRect bounds) noexcept {
    return {.x = bounds.x + noticeInsetX, .y = bounds.y + noticeInsetY, .width = bounds.width - 2 * noticeInsetX, .height = bounds.height - 2 * noticeInsetY};
}

using NodePayload = std::variant<PanelSpec,
                                 LabelSpec,
                                 ClockSpec,
                                 ImageSpec,
                                 VulkanViewportSpec,
                                 SignalTraceSpec,
                                 ButtonSpec,
                                 CriticalButtonSpec,
                                 NumericDisplaySpec,
                                 StatusIndicatorSpec,
                                 TextInputSpec,
                                 ParagraphSpec,
                                 DividerSpec,
                                 IconSpec,
                                 ChoiceSpec,
                                 RangeSpec,
                                 SelectionSpec,
                                 IconButtonSpec,
                                 ButtonGroupSpec,
                                 ScalarSpec,
                                 ScaleSpec,
                                 ActivityIndicatorSpec,
                                 ChartSpec,
                                 TableSpec,
                                 MarkSpec,
                                 MessageSpec,
                                 KeyboardSpec,
                                 DateTimeSpec,
                                 DialogSpec,
                                 AlarmSpec,
                                 ParameterTileSpec,
                                 CardSpec,
                                 PagedSpec,
                                 MenuSpec,
                                 DrawerSpec,
                                 ToastSpec,
                                 ConfirmSpec,
                                 QuantitySpec,
                                 LimitSpec,
                                 SweepSpec,
                                 DurationSpec,
                                 DeviceStatusSpec,
                                 PatientBannerSpec,
                                 ScreenLockSpec,
                                 RegionSelectorSpec>;

/**
 * @brief Which binding a node reads its bound value from (#437, ADR-094 decision 4).
 *
 * One member per typed binding that carries a value the host measured or was told: the bindings a frame
 * snapshot joins. A selection, a range value, an entry field, a page or a state is not here: each has an
 * unbound appearance its own ADR defines as a normal one (ADR-037, ADR-038, ADR-063 decision 4).
 */
enum class SlotKind : std::uint8_t {
    Reading,    ///< `ReadingBinding`, by node id: a `NumericDisplay` or a `Message`
    Time,       ///< `ReadingBinding::now()`: a `Clock`
    Status,     ///< `StatusBinding`: a `StatusIndicator` or a `DeviceStatus`
    Signal,     ///< `SignalBinding`, by stream source: a `SignalTrace`
    Viewport,   ///< `ViewportBinding`, by stream source: a `VulkanViewport`
    Scalar,     ///< `ScalarBinding`: a `ProgressBar`, `Bar` or `ArcGauge`
    Chart,      ///< `ChartBinding`, every series: a `LineChart`, `BarChart` or `ScatterChart`
    Trend,      ///< `TrendBinding`: a `TrendChart`
    Table,      ///< `TableBinding`: a `Table` or a `List`
    Alarm,      ///< `AlarmBinding`: an `AlarmBanner` or an `AlarmList`
    Parameter,  ///< `ParameterBinding`: a `ParameterTile`
    Quantity,   ///< `QuantityBinding`: the value in force of a `QuantityInput`
    Sweep,      ///< `SweepBinding`, every channel: a `SweepWaveform`
    Duration,   ///< `DurationBinding`: a `Timer`, `Countdown` or `Stopwatch`
    Patient,    ///< `PatientBinding`: a `PatientBanner`
};

inline constexpr std::size_t slotKindCount = 15;

[[nodiscard]] constexpr std::string_view toWire(SlotKind kind) noexcept {
    switch (kind) {
        case SlotKind::Reading:
            return "Reading";
        case SlotKind::Time:
            return "Time";
        case SlotKind::Status:
            return "Status";
        case SlotKind::Signal:
            return "Signal";
        case SlotKind::Viewport:
            return "Viewport";
        case SlotKind::Scalar:
            return "Scalar";
        case SlotKind::Chart:
            return "Chart";
        case SlotKind::Trend:
            return "Trend";
        case SlotKind::Table:
            return "Table";
        case SlotKind::Alarm:
            return "Alarm";
        case SlotKind::Parameter:
            return "Parameter";
        case SlotKind::Quantity:
            return "Quantity";
        case SlotKind::Sweep:
            return "Sweep";
        case SlotKind::Duration:
            return "Duration";
        case SlotKind::Patient:
            return "Patient";
    }
    return {};
}

/// The member `text` spells, or nullopt. The inverse of `toWire(SlotKind)`, and case-sensitive like it.
[[nodiscard]] constexpr std::optional<SlotKind> slotKindFromWire(std::string_view text) noexcept {
    for (std::size_t index = 0; index < slotKindCount; ++index) {
        const auto kind = static_cast<SlotKind>(index);
        if (toWire(kind) == text) {
            return kind;
        }
    }
    return std::nullopt;
}

/**
 * @brief The binding a node of this payload reads a bound value from, or nullopt when it reads none.
 *
 * The set is `hasQuality()`'s (`mdux.medui.cost`), the nodes ADR-063 says show a bound value, and a `Table`, whose
 * values are its cells. `tests/medui/SnapshotSlotTests.cpp` holds the two to each other, so a component that
 * starts to show a bound value cannot be left out of one of them.
 */
[[nodiscard]] constexpr std::optional<SlotKind> slotKindOf(const NodePayload& payload) noexcept {
    if (std::holds_alternative<NumericDisplaySpec>(payload) || std::holds_alternative<MessageSpec>(payload)) {
        return SlotKind::Reading;
    }
    if (std::holds_alternative<ClockSpec>(payload)) {
        return SlotKind::Time;
    }
    if (std::holds_alternative<StatusIndicatorSpec>(payload) || std::holds_alternative<DeviceStatusSpec>(payload)) {
        return SlotKind::Status;
    }
    if (std::holds_alternative<SignalTraceSpec>(payload)) {
        return SlotKind::Signal;
    }
    if (std::holds_alternative<VulkanViewportSpec>(payload)) {
        return SlotKind::Viewport;
    }
    if (std::holds_alternative<ScalarSpec>(payload)) {
        return SlotKind::Scalar;
    }
    if (const auto* chart = std::get_if<ChartSpec>(&payload); chart != nullptr) {
        return chart->kind == ChartKind::TrendChart ? SlotKind::Trend : SlotKind::Chart;
    }
    if (std::holds_alternative<TableSpec>(payload)) {
        return SlotKind::Table;
    }
    if (std::holds_alternative<AlarmSpec>(payload)) {
        return SlotKind::Alarm;
    }
    if (std::holds_alternative<ParameterTileSpec>(payload)) {
        return SlotKind::Parameter;
    }
    if (std::holds_alternative<QuantitySpec>(payload)) {
        return SlotKind::Quantity;
    }
    if (std::holds_alternative<SweepSpec>(payload)) {
        return SlotKind::Sweep;
    }
    if (std::holds_alternative<DurationSpec>(payload)) {
        return SlotKind::Duration;
    }
    if (std::holds_alternative<PatientBannerSpec>(payload)) {
        return SlotKind::Patient;
    }
    return std::nullopt;
}

/// One value a host must bind for a frame of the screen: the node that reads it and the binding it reads it from.
struct RequiredSlot {
    std::string_view nodeId{};
    SlotKind         kind{SlotKind::Reading};

    [[nodiscard]] constexpr bool operator==(const RequiredSlot&) const noexcept = default;
};

/// The token a face's border is drawn in (#524): the colour a theme draws its text in over its ground. It differs
/// from the ground in every theme by the same rule that keeps the text legible, so a border is always seen against
/// the ground, which the paired ink of a face is not (a dark theme's ink on a red face is its own ground).
inline constexpr std::string_view faceBorderToken = "Theme.Colors.Title";

/// How an actionable face is drawn beyond its colour (#524): a corner radius and a border width, in pixels.
/// Both are zero for a face that is only a rectangle.
struct FaceLook {
    mdux::core::Px radius{0};
    mdux::core::Px stroke{0};
};

/// The look a node's face has: a `Button` and a `CriticalButton`, bordered in `faceBorderToken`, over the radius and stroke tokens of
/// ADR-030 (`Theme.Radius.Medium`; `Theme.Stroke.Medium`, and `Theme.Stroke.Thick` for a critical control, so the two
/// differ in shape and not in colour alone, ADR-034). The token families are theme-invariant
/// (ADR-030 decision 2), so the look is the same in every approved theme; what a theme changes is the
/// colour of the face and of the border, which is the ink paired with the face.
[[nodiscard]] constexpr FaceLook faceLookOf(const NodePayload& payload) noexcept {
    const auto token = [](std::string_view name, bool radius) constexpr noexcept {
        const auto resolved = radius ? resolveRadiusToken(name) : resolveStrokeToken(name);
        return resolved.has_value() ? static_cast<mdux::core::Px>(*resolved) : mdux::core::Px{0};
    };
    if (std::holds_alternative<ButtonSpec>(payload)) {
        return FaceLook{.radius = token("Theme.Radius.Medium", true), .stroke = token("Theme.Stroke.Medium", false)};
    }
    if (std::holds_alternative<CriticalButtonSpec>(payload) || std::holds_alternative<ConfirmSpec>(payload)) {
        return FaceLook{.radius = token("Theme.Radius.Medium", true), .stroke = token("Theme.Stroke.Thick", false)};
    }
    return {};
}

/// The look of the component a `.medui` source names: the compiler resolves a node by name before it has a payload, and
/// asks the same question of it the runtime asks of a payload.
[[nodiscard]] constexpr FaceLook faceLookOfComponent(std::string_view component) noexcept {
    if (component == "Button") {
        return faceLookOf(NodePayload{ButtonSpec{}});
    }
    if (component == "CriticalButton" || component == "ConfirmAction") {
        return faceLookOf(NodePayload{CriticalButtonSpec{}});
    }
    return {};
}

/// The look as far as a rectangle `bounds` can hold it: no radius or stroke beyond half the shorter side.
[[nodiscard]] constexpr FaceLook fittedTo(FaceLook look, const NodeRect& bounds) noexcept {
    const mdux::core::Px half = std::min(bounds.width, bounds.height) / 2;
    return FaceLook{.radius = std::min(look.radius, half), .stroke = std::min(look.stroke, half)};
}

/// How far in from a face's edge nothing of its border lies, so a word placed beyond it cannot be taken for the
/// border: the larger of the fitted radius, whose corners the band curves through, and the fitted stroke.
[[nodiscard]] constexpr mdux::core::Px faceInset(FaceLook look, const NodeRect& bounds) noexcept {
    const FaceLook fitted = fittedTo(look, bounds);
    return std::max(fitted.radius, fitted.stroke);
}


/// A control that raises a closed `SystemEvent`: a `CriticalButton` or a `ConfirmAction` (#540). The one answer for
/// everything that treats a critical control apart: nothing covers or swallows it, no transition runs beside it, and
/// it is held to the stricter minima.
[[nodiscard]] constexpr bool isCriticalControl(const NodePayload& payload) noexcept {
    return std::holds_alternative<CriticalButtonSpec>(payload) || std::holds_alternative<ConfirmSpec>(payload);
}

/// The one never-cover table (ADR-043 decision 3, ADR-059): whether anything drawn above the screen's own
/// nodes - an open `Dropdown`'s list or a modal layer - may lie over a node of this payload. Never over a
/// critical control, a live value, a live picture, an alarm (#537) or the patient's identity (#547).
[[nodiscard]] constexpr bool layerMayCover(NodePayload payload) noexcept {
    return !isCriticalControl(payload) && !std::holds_alternative<SignalTraceSpec>(payload)
           && !std::holds_alternative<VulkanViewportSpec>(payload) && !std::holds_alternative<NumericDisplaySpec>(payload)
           && !std::holds_alternative<ClockSpec>(payload) && !std::holds_alternative<StatusIndicatorSpec>(payload)
           && !std::holds_alternative<ScalarSpec>(payload) && !std::holds_alternative<ActivityIndicatorSpec>(payload)
           && !std::holds_alternative<ChartSpec>(payload) && !std::holds_alternative<TableSpec>(payload) && !std::holds_alternative<MarkSpec>(payload)
           && !std::holds_alternative<MessageSpec>(payload) && !std::holds_alternative<AlarmSpec>(payload)
           && !std::holds_alternative<ParameterTileSpec>(payload) && !std::holds_alternative<QuantitySpec>(payload)
           && !std::holds_alternative<LimitSpec>(payload) && !std::holds_alternative<SweepSpec>(payload)
           && !std::holds_alternative<DurationSpec>(payload) && !std::holds_alternative<DeviceStatusSpec>(payload)
           && !std::holds_alternative<PatientBannerSpec>(payload) && !std::holds_alternative<ScreenLockSpec>(payload);
}

// The geometry of a `ScreenLock` (#548), left to right; `facing()` reflects it for a mirrored node. One answer for
// the compiler, the runtime, the gesture and the verifier.
inline constexpr std::int32_t lockInset         = 12;
inline constexpr std::int32_t lockSymbolSize    = 32;
inline constexpr std::int32_t lockSymbolGap     = 8;
inline constexpr std::int32_t lockLabelHeight   = 24;
inline constexpr std::int32_t lockControlHeight = 48;
inline constexpr std::int32_t lockThumbWidth    = 64;
inline constexpr std::int32_t lockLeastWidth    = 160;
inline constexpr std::int32_t lockLeastHeight   = 136;

[[nodiscard]] constexpr bool lockFits(NodeRect bounds) noexcept {
    return bounds.width >= lockLeastWidth && bounds.height >= lockLeastHeight;
}
[[nodiscard]] constexpr NodeRect lockSymbolArea(NodeRect bounds) noexcept {
    return {.x = bounds.x + lockInset, .y = bounds.y + lockInset, .width = lockSymbolSize, .height = lockSymbolSize};
}
/// Where the locked state's word is written.
[[nodiscard]] constexpr NodeRect lockStateArea(NodeRect bounds) noexcept {
    const std::int32_t left = lockInset + lockSymbolSize + lockSymbolGap;
    return {.x = bounds.x + left, .y = bounds.y + lockInset, .width = bounds.width - left - lockInset, .height = lockSymbolSize};
}
/// Where the instruction, and once a hold is long enough the prompt to let go, is written.
[[nodiscard]] constexpr NodeRect lockLabelArea(NodeRect bounds) noexcept {
    return {.x = bounds.x + lockInset, .y = bounds.y + lockInset + lockSymbolSize + 4, .width = bounds.width - 2 * lockInset, .height = lockLabelHeight};
}
/// The gesture area: the button a hold presses, or the track a slide follows.
[[nodiscard]] constexpr NodeRect lockControlArea(NodeRect bounds) noexcept {
    return {.x      = bounds.x + lockInset,
            .y      = bounds.y + bounds.height - lockInset - lockControlHeight,
            .width  = bounds.width - 2 * lockInset,
            .height = lockControlHeight};
}
[[nodiscard]] constexpr std::int32_t lockTravel(NodeRect bounds) noexcept {
    return lockControlArea(bounds).width - lockThumbWidth;
}
/// The slide's thumb at `progress` thousandths of the travel, left to right.
[[nodiscard]] constexpr NodeRect lockThumb(NodeRect bounds, std::uint32_t progress) noexcept {
    NodeRect thumb = lockControlArea(bounds);
    thumb.x += static_cast<std::int32_t>(static_cast<std::int64_t>(lockTravel(bounds)) * progress / unlockProgressFull);
    thumb.width = lockThumbWidth;
    return thumb;
}

/// The symbol of each mode, as rectangles relative to `lockSymbolArea()`: a padlock, and a wiping stroke.
inline constexpr std::size_t lockSymbolRects = 5;
[[nodiscard]] constexpr std::array<NodeRect, lockSymbolRects> lockSymbol(LockMode mode) noexcept {
    if (mode == LockMode::Cleaning) {
        return {NodeRect{.x = 2, .y = 21, .width = 10, .height = 6}, NodeRect{.x = 11, .y = 14, .width = 10, .height = 6},
                NodeRect{.x = 20, .y = 7, .width = 10, .height = 6}, NodeRect{.x = 2, .y = 29, .width = 28, .height = 2},
                NodeRect{.x = 24, .y = 2, .width = 6, .height = 3}};
    }
    return {NodeRect{.x = 9, .y = 4, .width = 3, .height = 12}, NodeRect{.x = 20, .y = 4, .width = 3, .height = 12},
            NodeRect{.x = 9, .y = 2, .width = 14, .height = 3}, NodeRect{.x = 5, .y = 15, .width = 22, .height = 15},
            NodeRect{.x = 14, .y = 20, .width = 4, .height = 3}};
}

/// Whether two rectangles share at least one pixel.
[[nodiscard]] constexpr bool sharesPixel(const NodeRect& a, const NodeRect& b) noexcept {
    return static_cast<std::int64_t>(a.x) < static_cast<std::int64_t>(b.x) + b.width
           && static_cast<std::int64_t>(b.x) < static_cast<std::int64_t>(a.x) + a.width
           && static_cast<std::int64_t>(a.y) < static_cast<std::int64_t>(b.y) + b.height
           && static_cast<std::int64_t>(b.y) < static_cast<std::int64_t>(a.y) + a.height;
}

/// How many separately operated parts a node has: the options of an exclusive choice, the buttons of a
/// `Stepper`, the limits of a `RangeSlider`; one for every other node.
[[nodiscard]] constexpr std::size_t controlParts(const NodePayload& payload) noexcept {
    if (const auto* choice = std::get_if<ChoiceSpec>(&payload)) {
        return optionCount(*choice);
    }
    if (const auto* range = std::get_if<RangeSpec>(&payload)) {
        return rangeParts(range->kind);
    }
    // The value, then the two answers of its read-back (#541).
    if (std::holds_alternative<QuantitySpec>(payload)) {
        return 3U;
    }
    // The two limits, then the two answers of an edit (#542).
    if (std::holds_alternative<LimitSpec>(payload)) {
        return limitParts;
    }
    // Its options, two buttons and a face; which of them is shown depends on the view (#486).
    if (const auto* selection = std::get_if<SelectionSpec>(&payload)) {
        return selection->keys.size() + 3U;
    }
    if (const auto* group = std::get_if<ButtonGroupSpec>(&payload)) {
        return group->keys.size();
    }
    if (const auto* dialog = std::get_if<DialogSpec>(&payload)) {
        return dialogAnswers(dialog->buttons);
    }
    // One per tab, or the pager's two buttons, back then forward (#532).
    if (const auto* paged = std::get_if<PagedSpec>(&payload)) {
        return paged->kind == PagedKind::Tabs ? paged->tabKeys.size() : 2U;
    }
    // One per region (#549), in the order declared.
    if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload)) {
        return selector->regions.size();
    }
    // One per row of the page shown, then the paging buttons, back then forward (#534).
    if (const auto* menu = std::get_if<MenuSpec>(&payload)) {
        return menu->rows + (menuPaged(*menu) ? 2U : 0U);
    }
    // A paged table's two buttons, back then forward (#492).
    if (const auto* table = std::get_if<TableSpec>(&payload); table != nullptr && tablePaged(*table)) {
        return 2;
    }
    if (const auto* date = std::get_if<DateTimeSpec>(&payload)) {
        return dateTimeParts(date->kind);
    }
    return 1;
}

/// Whether a mark over a part of this node lies over that part and not over the node. More than one part, and a
/// `RegionSelector` whatever its count: its one region is a part of the picture, never the band under it (#549).
[[nodiscard]] constexpr bool marksParts(const NodePayload& payload) noexcept {
    return controlParts(payload) > 1 || std::holds_alternative<RegionSelectorSpec>(payload);
}

/// The rectangle of part `part` of a node, which is the node itself where it has one part.
[[nodiscard]] constexpr NodeRect controlPart(const NodePayload& payload, NodeRect bounds, std::size_t part) noexcept {
    if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload)) {
        return regionArea(*selector, bounds, part);
    }
    if (const auto* choice = std::get_if<ChoiceSpec>(&payload)) {
        return choiceCell(*choice, bounds, part);
    }
    if (const auto* range = std::get_if<RangeSpec>(&payload)) {
        return rangePart(*range, bounds, part);
    }
    if (const auto* group = std::get_if<ButtonGroupSpec>(&payload)) {
        return buttonGroupCell(*group, bounds, part);
    }
    if (const auto* dialog = std::get_if<DialogSpec>(&payload)) {
        return dialogButton(*dialog, bounds, part);
    }
    if (std::holds_alternative<LimitSpec>(payload)) {
        return limitPartArea(bounds, part);
    }
    // The value (a press only focuses the control), then cancel and confirm (#541).
    if (std::holds_alternative<QuantitySpec>(payload)) {
        return part == 1 ? quantityCancelFace(bounds) : part == 2 ? quantityConfirmFace(bounds) : quantityValue(bounds);
    }
    if (const auto* paged = std::get_if<PagedSpec>(&payload)) {
        return paged->kind == PagedKind::Tabs ? tabCell(*paged, bounds, part) : pagerButton(bounds, part == 1);
    }
    if (const auto* menu = std::get_if<MenuSpec>(&payload)) {
        return part < menu->rows ? menuRow(bounds, part) : pagerButton(bounds, part != menu->rows);
    }
    if (const auto* table = std::get_if<TableSpec>(&payload); table != nullptr && tablePaged(*table)) {
        return tableButton(bounds, part == 1);
    }
    if (const auto* date = std::get_if<DateTimeSpec>(&payload)) {
        return dateTimePartArea(date->kind, bounds, part);
    }
    return bounds;
}

/// Where a pointer operates part `part`: the part itself, except on a slider, where it is the track.
// The geometry of a `ConfirmAction` (#540), left to right; `facing()` reflects it for a mirrored node. One answer for
// the runtime, the gesture, the compiler's touch targets and the verifier.

/// Where its word is drawn: over the bar or track, which therefore never covers it.
[[nodiscard]] constexpr NodeRect confirmLabelArea(ConfirmMode mode, NodeRect bounds) noexcept {
    const std::int32_t inner = bounds.height - 2 * confirmInset;
    std::int32_t       height = inner;
    if (mode == ConfirmMode::HoldToConfirm) {
        height = inner - confirmBarHeight - confirmGap;
    } else if (mode == ConfirmMode::SlideToConfirm) {
        height = inner - confirmGap - inner / 2;
    }
    return {.x = bounds.x + confirmInset, .y = bounds.y + confirmInset, .width = bounds.width - 2 * confirmInset, .height = height};
}

/// The progress bar of a hold, or the track of a slide; empty for `TwoStep`.
[[nodiscard]] constexpr NodeRect confirmTrack(ConfirmMode mode, NodeRect bounds) noexcept {
    if (mode == ConfirmMode::TwoStep) {
        return {};
    }
    const std::int32_t height = mode == ConfirmMode::HoldToConfirm ? confirmBarHeight : (bounds.height - 2 * confirmInset) / 2;
    return {.x      = bounds.x + confirmInset,
            .y      = bounds.y + bounds.height - confirmInset - height,
            .width  = bounds.width - 2 * confirmInset,
            .height = height};
}

/// How far a slide's thumb travels.
[[nodiscard]] constexpr std::int32_t confirmTravel(NodeRect bounds) noexcept {
    const NodeRect track = confirmTrack(ConfirmMode::SlideToConfirm, bounds);
    return track.width - track.height;
}

/// The thumb of a slide at `progress` thousandths of its travel: a square of the track's height.
[[nodiscard]] constexpr NodeRect confirmThumb(NodeRect bounds, std::uint32_t progress) noexcept {
    const NodeRect     track = confirmTrack(ConfirmMode::SlideToConfirm, bounds);
    const std::int64_t at    = static_cast<std::int64_t>(confirmTravel(bounds)) * std::min(progress, confirmProgressFull) / confirmProgressFull;
    return {.x = track.x + static_cast<std::int32_t>(at), .y = track.y, .width = track.height, .height = track.height};
}

/// Whether `bounds` holds the word and the bar or track of `mode`: a line of each, and for a slide a travel of at
/// least two thumbs, so that reaching the end is a movement and not a twitch.
[[nodiscard]] constexpr bool confirmFits(ConfirmMode mode, NodeRect bounds) noexcept {
    const NodeRect label = confirmLabelArea(mode, bounds);
    if (label.width < confirmMinimumLine || label.height < confirmMinimumLine) {
        return false;
    }
    if (mode != ConfirmMode::SlideToConfirm) {
        return true;
    }
    return confirmTrack(mode, bounds).height >= confirmMinimumLine && confirmTravel(bounds) >= 2 * confirmThumb(bounds, 0).width;
}

[[nodiscard]] constexpr NodeRect controlPressArea(const NodePayload& payload, NodeRect bounds, std::size_t part) noexcept {
    // A slide is pressed on its thumb and nowhere else (#540).
    if (const auto* confirm = std::get_if<ConfirmSpec>(&payload); confirm != nullptr && confirm->mode == ConfirmMode::SlideToConfirm) {
        return confirmThumb(bounds, 0);
    }
    if (const auto* range = std::get_if<RangeSpec>(&payload); range != nullptr && range->kind != RangeKind::Stepper) {
        return rangeTrack(*range, bounds, part);
    }
    // A limit is pressed on its track only: a touch on the number changes nothing (#542).
    if (const auto* limit = std::get_if<LimitSpec>(&payload); limit != nullptr && part < 2) {
        return limitTrack(*limit, bounds, part == 1 ? LimitSide::High : LimitSide::Low);
    }
    return controlPart(payload, bounds, part);
}

/// Whether a node of this payload may be placed in a tab or a page, where it is not on screen while another one
/// shows: what `layerMayCover()` admits to be covered, minus what takes input until answered and a nested
/// pager. A `@safety_critical` node is refused too, which a package does not record (ADR-070).
[[nodiscard]] constexpr bool mayBeHidden(NodePayload payload) noexcept {
    return layerMayCover(payload) && !std::holds_alternative<DialogSpec>(payload) && !std::holds_alternative<PagedSpec>(payload)
           && !std::holds_alternative<DrawerSpec>(payload) && !std::holds_alternative<ToastSpec>(payload);
}

/// What a `Toast` may lie over (#536, ADR-074): static content that takes no input and shows no bound value. An
/// allowlist, so a new component is not coverable until it is added here. Whether a node is verified (a golden
/// reference, `@safety_critical`) is the compiler's to refuse: a package records no annotation.
[[nodiscard]] constexpr bool noticeMayCover(NodePayload payload) noexcept {
    return std::holds_alternative<PanelSpec>(payload) || std::holds_alternative<LabelSpec>(payload) || std::holds_alternative<ParagraphSpec>(payload)
           || std::holds_alternative<DividerSpec>(payload) || std::holds_alternative<ImageSpec>(payload) || std::holds_alternative<IconSpec>(payload)
           || std::holds_alternative<CardSpec>(payload);
}

/// Where a node sits when something can hide it: 1 + the index of the `Tabs`, `Pager` or `Drawer` node, and which
/// child of a pager holds it, or `drawerChild` for a drawer and its content. `owner` 0 is a node always shown.
struct PageRef {
    std::uint16_t owner{0};
    std::uint8_t  child{0};

    [[nodiscard]] constexpr bool inDrawer() const noexcept {
        return owner != 0 && child == drawerChild;
    }
    [[nodiscard]] constexpr bool operator==(const PageRef&) const noexcept = default;
};

/**
 * @brief One compiled node: where it is, and everything the device needs to draw it.
 *
 * `id` and `bounds` are common to every component because a golden reference, a requirement trace
 * and the layout solver all address a node the same way. Everything else is the component's own.
 *
 * Deliberately *not* here: whether the source carried `@safety_critical` or an explicit `position:`.
 * A revision of this module carried both so that golden completeness could be re-derived from the
 * committed package; ADR-012 decision 4 now takes TrustSC's arrangement instead - one pass applies
 * the predicate once, and the tests that guard it live with the predicate (#196) rather than with the
 * artifact. A device therefore carries nothing a verifier reads, which is what decision 4 said in the
 * first place.
 */
struct CompiledNode {
    std::string_view id{};
    NodeRect         bounds{};
    NodePayload      payload{PanelSpec{}};
    /// Whether the node's own parts and text run from the right (ADR-056). True only in a screen's
    /// right-to-left variant, and only for a kind `mirrorsContent()` admits.
    bool mirrored{false};
    /// The most glyph quads the words of this node record in one frame, in whichever approved locale writes
    /// them longest, counted by the compiler from the approved text packages (ADR-068). The digits a compiled
    /// pattern places are not in it: `mdux.medui.cost` reads those from the payload.
    std::uint32_t glyphBound{0};
    /// The tab or page holding this node (#532); empty for a node outside every `Tabs` and `Pager`.
    PageRef page{};
    /// The roles that may use this node, as a bit per entry of the package's `roles` (#550, ADR-085); 0 for a node
    /// of every role. Present only in a package whose active `role` is one of them: a node a role may not use is
    /// not in that role's package at all, so the bit only lets `validate()` check that none slipped in.
    std::uint8_t gate{0};

    [[nodiscard]] constexpr bool operator==(const CompiledNode&) const noexcept = default;
};

/// The most roles one product declares (#550): a bit of `CompiledNode::gate` each.
inline constexpr std::size_t maxRoles = 8;
/// The longest role name.
inline constexpr std::size_t maxRoleNameLength = 16;

/// Whether `name` is a role name: a lowercase letter, then lowercase letters and digits. It is a word of the `.medui`
/// grammar and the last part of a variant's artifact id, so it has no `-` and no case (ADR-085).
[[nodiscard]] constexpr bool isRoleName(std::string_view name) noexcept {
    if (name.empty() || name.size() > maxRoleNameLength) {
        return false;
    }
    for (std::size_t index = 0; index < name.size(); ++index) {
        const char c = name[index];
        if (!((c >= 'a' && c <= 'z') || (index != 0 && c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return true;
}

/// Whether a node of this payload may be gated to roles (#550, ADR-085): a closed list of controls and text that a role
/// can do without. A critical control, an alarm, a banner, a lock or anything that holds other nodes is never gated:
/// absence of a node another rule requires is not something a role may decide.
[[nodiscard]] constexpr bool mayBeRoleGated(const NodePayload& payload) noexcept {
    if (const auto* choice = std::get_if<ChoiceSpec>(&payload); choice != nullptr) {
        return choice->kind == ChoiceKind::Checkbox || choice->kind == ChoiceKind::Switch || choice->kind == ChoiceKind::ToggleButton;
    }
    if (const auto* range = std::get_if<RangeSpec>(&payload); range != nullptr) {
        return range->kind == RangeKind::Slider || range->kind == RangeKind::Stepper;
    }
    return std::holds_alternative<ButtonSpec>(payload) || std::holds_alternative<IconButtonSpec>(payload) || std::holds_alternative<LabelSpec>(payload)
           || std::holds_alternative<ParagraphSpec>(payload) || std::holds_alternative<DividerSpec>(payload);
}

/// Whether two nodes of one screen are operated at once: unless they are in different pages of one pager, or one
/// is in a drawer and the other beneath it. An open drawer lies over the screen and takes its input.
[[nodiscard]] constexpr bool shownTogether(const CompiledNode& a, const CompiledNode& b) noexcept {
    if (a.page.inDrawer() != b.page.inDrawer()) {
        return false;
    }
    return a.page.owner == 0 || b.page.owner == 0 || a.page.owner != b.page.owner || a.page.child == b.page.child;
}

/// The direction a compiled screen's rectangles are arranged for (ADR-056).
enum class LayoutDirection : std::uint8_t { LeftToRight, RightToLeft };

/// The closed never-mirror rule (ADR-056): whether a node's own content follows the layout's
/// direction. Everything absent from this list keeps its orientation while its slot mirrors: measured
/// axes (charts, scales, indicators, range controls, waveforms), live values and clocks, images,
/// viewports, machine-readable marks, key matrices and keyboards, typed text and date controls. A new
/// payload kind is never mirrored until it is added here.
[[nodiscard]] constexpr bool mirrorsContent(const NodePayload& payload) noexcept {
    if (const auto* icon = std::get_if<IconSpec>(&payload); icon != nullptr) {
        return icon->directional;
    }
    return std::holds_alternative<PanelSpec>(payload) || std::holds_alternative<DividerSpec>(payload) || std::holds_alternative<LabelSpec>(payload)
           || std::holds_alternative<ParagraphSpec>(payload) || std::holds_alternative<StatusIndicatorSpec>(payload) || std::holds_alternative<ButtonSpec>(payload)
           || std::holds_alternative<CriticalButtonSpec>(payload) || std::holds_alternative<IconButtonSpec>(payload) || std::holds_alternative<ChoiceSpec>(payload)
           || std::holds_alternative<SelectionSpec>(payload) || std::holds_alternative<TableSpec>(payload) || std::holds_alternative<DialogSpec>(payload)
           || std::holds_alternative<AlarmSpec>(payload) || std::holds_alternative<ParameterTileSpec>(payload)
           || std::holds_alternative<CardSpec>(payload) || std::holds_alternative<PagedSpec>(payload) || std::holds_alternative<MenuSpec>(payload)
           || std::holds_alternative<DrawerSpec>(payload) || std::holds_alternative<ToastSpec>(payload) || std::holds_alternative<ConfirmSpec>(payload)
           || std::holds_alternative<QuantitySpec>(payload) || std::holds_alternative<DeviceStatusSpec>(payload)
           || std::holds_alternative<PatientBannerSpec>(payload) || std::holds_alternative<ScreenLockSpec>(payload);
}

/// `rect` reflected across a surface `width` pixels wide. Computed wide and narrowed, so a rectangle
/// read from a file and not yet validated cannot overflow it; `validate()` then refuses the result.
[[nodiscard]] constexpr NodeRect reflectedAcross(NodeRect rect, std::int32_t width) noexcept {
    const std::int64_t x = static_cast<std::int64_t>(width) - rect.x - rect.width;
    return NodeRect{.x = static_cast<std::int32_t>(x), .y = rect.y, .width = rect.width, .height = rect.height};
}

/// `part` as a mirrored node draws it: the same distance from `within`'s right edge as it was from its
/// left edge. The one reflection a device applies inside a node's already selected rectangle.
[[nodiscard]] constexpr NodeRect facing(bool mirrored, NodeRect part, NodeRect within) noexcept {
    return mirrored ? NodeRect{.x = within.x + (within.x + within.width - part.x - part.width), .y = part.y, .width = part.width, .height = part.height}
                    : part;
}

[[nodiscard]] constexpr NodeRect facing(const CompiledNode& node, NodeRect part) noexcept {
    return facing(node.mirrored, part, node.bounds);
}

/// Part `part` of a control as `node` draws it, and the area of it a pointer must hit.
[[nodiscard]] constexpr NodeRect controlPart(const CompiledNode& node, std::size_t part) noexcept {
    return facing(node, controlPart(node.payload, node.bounds, part));
}

[[nodiscard]] constexpr NodeRect controlPressArea(const CompiledNode& node, std::size_t part) noexcept {
    return facing(node, controlPressArea(node.payload, node.bounds, part));
}

/// The dictionary name of a node's component, e.g. `Label`. The spelling an emitter writes and a
/// reader recognises; see `NodePayload` for why the variant's index is not that spelling.
[[nodiscard]] constexpr std::string_view kindName(const CompiledNode& node) noexcept {
    if (std::holds_alternative<PanelSpec>(node.payload)) {
        return "Panel";
    }
    if (std::holds_alternative<LabelSpec>(node.payload)) {
        return "Label";
    }
    if (std::holds_alternative<ClockSpec>(node.payload)) {
        return "Clock";
    }
    if (const auto* duration = std::get_if<DurationSpec>(&node.payload)) {
        return toWire(duration->kind);
    }
    if (std::holds_alternative<ImageSpec>(node.payload)) {
        return "Image";
    }
    if (std::holds_alternative<VulkanViewportSpec>(node.payload)) {
        return "VulkanViewport";
    }
    if (std::holds_alternative<SignalTraceSpec>(node.payload)) {
        return "SignalTrace";
    }
    if (std::holds_alternative<ButtonSpec>(node.payload)) {
        return "Button";
    }
    if (std::holds_alternative<CriticalButtonSpec>(node.payload)) {
        return "CriticalButton";
    }
    if (std::holds_alternative<NumericDisplaySpec>(node.payload)) {
        return "NumericDisplay";
    }
    if (std::holds_alternative<StatusIndicatorSpec>(node.payload)) {
        return "StatusIndicator";
    }
    if (std::holds_alternative<ScreenLockSpec>(node.payload)) {
        return "ScreenLock";
    }
    if (std::holds_alternative<RegionSelectorSpec>(node.payload)) {
        return "RegionSelector";
    }
    if (std::holds_alternative<PatientBannerSpec>(node.payload)) {
        return "PatientBanner";
    }
    if (std::holds_alternative<DeviceStatusSpec>(node.payload)) {
        return "DeviceStatus";
    }
    if (std::holds_alternative<ParameterTileSpec>(node.payload)) {
        return "ParameterTile";
    }
    if (std::holds_alternative<CardSpec>(node.payload)) {
        return "Card";
    }
    if (std::holds_alternative<MenuSpec>(node.payload)) {
        return "Menu";
    }
    if (std::holds_alternative<DrawerSpec>(node.payload)) {
        return "Drawer";
    }
    if (std::holds_alternative<ToastSpec>(node.payload)) {
        return "Toast";
    }
    if (std::holds_alternative<ConfirmSpec>(node.payload)) {
        return "ConfirmAction";
    }
    if (std::holds_alternative<QuantitySpec>(node.payload)) {
        return "QuantityInput";
    }
    if (std::holds_alternative<LimitSpec>(node.payload)) {
        return "LimitEditor";
    }
    if (std::holds_alternative<SweepSpec>(node.payload)) {
        return "SweepWaveform";
    }
    if (const auto* paged = std::get_if<PagedSpec>(&node.payload)) {
        return toWire(paged->kind);
    }
    if (const auto* alarm = std::get_if<AlarmSpec>(&node.payload)) {
        return toWire(alarm->kind);
    }
    if (const auto* field = std::get_if<TextInputSpec>(&node.payload)) {
        return textFieldName(*field);
    }
    if (const auto* keyboard = std::get_if<KeyboardSpec>(&node.payload)) {
        return keyboardName(*keyboard);
    }
    if (std::holds_alternative<ParagraphSpec>(node.payload)) {
        return "Paragraph";
    }
    if (std::holds_alternative<DividerSpec>(node.payload)) {
        return "Divider";
    }
    if (std::holds_alternative<MessageSpec>(node.payload)) {
        return "Message";
    }
    if (std::holds_alternative<IconSpec>(node.payload)) {
        return "Icon";
    }
    if (std::holds_alternative<IconButtonSpec>(node.payload)) {
        return "IconButton";
    }
    if (std::holds_alternative<ButtonGroupSpec>(node.payload)) {
        return "ButtonGroup";
    }
    {
        const NodePayload payload = node.payload;  // by value, for `validatePayload()`'s reason
        if (const auto* dialog = std::get_if<DialogSpec>(&payload)) {
            return toWire(dialog->kind);
        }
    }
    if (std::holds_alternative<ScaleSpec>(node.payload)) {
        return "Scale";
    }
    if (std::holds_alternative<ActivityIndicatorSpec>(node.payload)) {
        return "ActivityIndicator";
    }
    {
        const NodePayload payload = node.payload;  // by value, for `validatePayload()`'s reason
        if (const auto* choice = std::get_if<ChoiceSpec>(&payload)) {
            return toWire(choice->kind);
        }
        if (const auto* range = std::get_if<RangeSpec>(&payload)) {
            return toWire(range->kind);
        }
        if (const auto* selection = std::get_if<SelectionSpec>(&payload)) {
            return toWire(selection->kind);
        }
        if (const auto* scalar = std::get_if<ScalarSpec>(&payload)) {
            return toWire(scalar->kind);
        }
        if (const auto* chart = std::get_if<ChartSpec>(&payload)) {
            return toWire(chart->kind);
        }
        if (const auto* table = std::get_if<TableSpec>(&payload)) {
            return toWire(table->kind);
        }
        if (const auto* mark = std::get_if<MarkSpec>(&payload)) {
            return toWire(mark->kind);
        }
        if (const auto* date = std::get_if<DateTimeSpec>(&payload)) {
            return toWire(date->kind);
        }
    }
    // An alternative this function does not know, or a valueless payload. Named as nothing rather
    // than as the last kind checked: labelling an unknown component `TextInput` is how a package
    // acquires a plausible wrong answer, and `validate()` refuses the same case outright.
    return {};
}

// Adding an alternative to `NodePayload` without teaching `kindName()` and `validatePayload()` about
// it would leave a node that names itself nothing and fails validation - which is fail-closed, but
// only discovered at run time. This makes it a build failure at the point of the change instead.
static_assert(std::variant_size_v<NodePayload> == 45, "an alternative was added or removed: update kindName() and validatePayload() to match");

/**
 * @brief The requirement a node is traced to, or empty when it declares none.
 *
 * Seventeen components can carry one, and #196 refuses `@safety_critical` without it - so this is the
 * function a traceability export walks rather than a field every node pretends to have.
 */
[[nodiscard]] constexpr std::string_view requirementOf(const CompiledNode& node) noexcept {
    // Copied for the reason `validatePayload()` documents at length: `std::get_if` over a subobject
    // of an `inline` variable is refused as a constant expression under `-fsanitize=undefined`, and
    // a traceability export walking a generated screen at compile time would hit exactly that.
    const NodePayload payload = node.payload;
    if (const auto* spec = std::get_if<ButtonSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<CriticalButtonSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ConfirmSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<QuantitySpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<PatientBannerSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ScreenLockSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<RegionSelectorSpec>(&payload)) {
        return spec->requirement;  // each region's own is in `RegionHit::requirement`
    }
    if (const auto* spec = std::get_if<LimitSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<SweepSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<NumericDisplaySpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<DurationSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<StatusIndicatorSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<DeviceStatusSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<AlarmSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ParameterTileSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<PagedSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<TextInputSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ParagraphSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<DividerSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<MarkSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<MessageSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<DateTimeSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<IconSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ChoiceSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<RangeSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<SelectionSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<IconButtonSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ButtonGroupSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<DialogSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ScalarSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ScaleSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ActivityIndicatorSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<ChartSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<TableSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<MenuSpec>(&payload)) {
        return spec->requirement;
    }
    if (const auto* spec = std::get_if<DrawerSpec>(&payload)) {
        return spec->requirement;
    }
    return {};
}

/// The longest locale tag an approval may carry. Not a rule of RFC 5646, which sets no maximum -
/// this repository's bound, chosen because consumers derive filenames and identifiers from the tag
/// and a name has to be a name. It admits language-script-region plus several variants, which is
/// past anything `mdux-textbake` can produce, and rejects a tag long enough to be a payload.
inline constexpr std::size_t maxLocaleTagLength = 35;

/**
 * @brief Whether `tag` is a locale tag this schema admits: `[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8})*`.
 *
 * A **closed subset** of RFC 5646, not the whole of it. Full BCP 47 is a registry and a parser, and
 * neither belongs in a `constexpr` device-side check; the subset above covers every locale the text
 * pipeline can bake today - `en-US`, `de-DE`, `fr-FR` and their script and variant forms - and
 * rejects everything the permissiveness admitted before: `en/US`, `(locale-free)`, `../etc`, a tag
 * carrying a newline, and a kilobyte of text.
 *
 * Case is not constrained. RFC 5646 declares tags case-insensitive and recommends `en-US` casing
 * without requiring it, so a schema that refused `en-us` would be inventing a rule; equality between
 * approvals stays exact, which is what makes duplicate detection a comparison rather than a fold.
 *
 * Shape is not existence, the same distinction `isColorToken()` draws: a well-formed tag may name a
 * locale no text package was ever baked for, which the approval manifest's digest answers and this
 * predicate does not.
 */
[[nodiscard]] constexpr bool isLocaleTag(std::string_view tag) noexcept {
    if (tag.empty() || tag.size() > maxLocaleTagLength) {
        return false;
    }

    // The primary subtag: letters only, two or three of them.
    std::size_t index = 0;
    while (index < tag.size() && tag[index] != '-') {
        const char character = tag[index];
        if (!((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z'))) {
            return false;
        }
        ++index;
    }
    if (index < 2 || index > 3) {
        return false;
    }

    // Everything after it is a `-` and two to eight alphanumerics, repeated. The loop never has to
    // know whether a subtag is a script, a region or a variant - telling them apart is the registry
    // half of BCP 47, and dropping it is what makes this subset a check rather than a parser.
    while (index < tag.size()) {
        ++index;  // `tag[index]` is the `-` the loop above or below stopped on.
        const std::size_t start = index;
        while (index < tag.size() && tag[index] != '-') {
            const char character = tag[index];
            const bool admitted  = (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9');
            if (!admitted) {
                return false;
            }
            ++index;
        }
        if (const std::size_t length = index - start; length < 2 || length > 8) {
            return false;
        }
    }
    return true;
}

/**
 * @brief One text package this screen was compiled and reviewed against.
 *
 * The package remains outside the screen: it owns the locale's glyph runs and sidecar. This record
 * is only its identity, sufficient for `TextBinding::create()` to refuse a different package even
 * when that package is internally valid, uses the same font and carries the same keys.
 */
struct TextPackageApproval {
    std::string_view locale;           ///< the package's locale; `isLocaleTag()` is the grammar
    std::string_view packageId;        ///< the package header id
    evidence::Digest packageSha256{};  ///< SHA-256 of its canonical `package.json`

    [[nodiscard]] constexpr bool operator==(const TextPackageApproval&) const noexcept = default;
};

/** @brief One baked image package this screen was compiled and reviewed against. */
struct ImagePackageApproval {
    std::string_view packageId;        ///< the image package header id and Image source
    evidence::Digest packageSha256{};  ///< SHA-256 of its canonical `package.json`
    std::uint32_t    width{0};         ///< intrinsic width checked against the node
    std::uint32_t    height{0};        ///< intrinsic height checked against the node

    [[nodiscard]] constexpr bool operator==(const ImagePackageApproval&) const noexcept = default;
};

/**
 * @brief One baked theme package this screen was compiled and reviewed against (#398).
 *
 * The position of an approval in `ScreenPackage::approvedThemes` is the **theme index** a device
 * selects with: the closed set a run-time selection ranges over is exactly this list, in the order
 * the compiler fixed. An index past its end is refused, never defaulted, and a theme package whose
 * canonical digest differs from the one recorded here is not this screen's theme.
 *
 * The same shape as `TextPackageApproval`, for the same reason: the screen records the identity of
 * every package it was reviewed against, so substituting a different, individually valid package
 * after review fails every consumer's check instead of passing quietly.
 */
struct ThemeApproval {
    std::string_view id;               ///< the theme package header id, also its name in a selector
    evidence::Digest packageSha256{};  ///< SHA-256 of its canonical `package.json`

    [[nodiscard]] constexpr bool operator==(const ThemeApproval&) const noexcept = default;
};

/// The most themes one screen may approve. A selector with more members than a person can tell
/// apart on a bedside display is not a safety feature, and the bound keeps the selection a small
/// closed set a golden per theme can cover.
inline constexpr std::size_t maxApprovedThemes = 8;

/// Whether `id` is a theme id: a lowercase slug of letters, digits and `-`, starting with a letter
/// or digit. The same grammar `mdux_bake_artifact()` enforces on an artifact id, because a theme id
/// is also a directory name under `generated/theme/`.
[[nodiscard]] constexpr bool isThemeId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    for (std::size_t index = 0; index < id.size(); ++index) {
        const char c     = id[index];
        const bool lower = c >= 'a' && c <= 'z';
        const bool digit = c >= '0' && c <= '9';
        if (!(lower || digit || (c == '-' && index != 0))) {
            return false;
        }
    }
    return true;
}

/// A symbol package whose geometry this screen carries (#448): its id and the digest of its bytes.
struct IconPackageApproval {
    std::string_view packageId;
    evidence::Digest packageSha256{};

    [[nodiscard]] constexpr bool operator==(const IconPackageApproval&) const noexcept = default;
};

inline constexpr std::size_t maxApprovedIconPackages = 4;

/**
 * @brief A whole compiled screen as generated code exposes it and the runtime consumes it.
 *
 * Non-owning and `constexpr`-constructible throughout, so a generated translation unit can place one
 * in read-only memory and `static_assert` that it validates.
 */
/// The most fonts one screen's sheet may stack: one per typography role.
inline constexpr std::size_t maxScreenFonts = themeTypography.size();

/// One font of a screen's sheet: the package it must be, and the pages it occupies.
struct FontApproval {
    std::string_view packageId{};
    std::uint32_t    pixelSize{0};
    std::uint32_t    firstPage{0};
    std::uint32_t    pageCount{0};
    /// `mdux::font::layoutDigest()` of the package the screen was compiled against.
    mdux::evidence::Digest layoutSha256{};

    [[nodiscard]] constexpr bool operator==(const FontApproval&) const noexcept = default;
};

/**
 * @brief The coverage sheet a screen with several fonts is drawn against (#452, ADR-040).
 *
 * Every font shares one page size, and the sheet is their `atlas.bin` files concatenated in this order, so the
 * renderer needs no new binding: it is given one R8 image `pageWidth` wide and `pageHeight * pages()` tall.
 * Index 0 is the Body font.
 */
struct FontSheet {
    std::uint32_t                 pageWidth{0};
    std::uint32_t                 pageHeight{0};
    std::span<const FontApproval> fonts{};

    [[nodiscard]] constexpr std::uint32_t pages() const noexcept {
        return fonts.empty() ? 0 : fonts.back().firstPage + fonts.back().pageCount;
    }
};

/// The font index a node's text is drawn in: zero for every component that cannot name a typography role.
[[nodiscard]] constexpr std::uint8_t fontIndexOf(const NodePayload& payload) noexcept {
    if (const auto* label = std::get_if<LabelSpec>(&payload)) {
        return label->fontIndex;
    }
    if (const auto* clock = std::get_if<ClockSpec>(&payload)) {
        return clock->fontIndex;
    }
    if (const auto* number = std::get_if<NumericDisplaySpec>(&payload)) {
        return number->fontIndex;
    }
    if (const auto* tile = std::get_if<ParameterTileSpec>(&payload)) {
        return tile->fontIndex;
    }
    return 0;
}

/// One control of a screen's authored focus order (ADR-060), and the group Tab stays within.
struct FocusStop {
    std::string_view nodeId{};
    std::uint8_t     group{0};

    [[nodiscard]] constexpr bool operator==(const FocusStop&) const noexcept = default;
};

/// "No neighbour that way" in a `FocusNeighbours` table.
inline constexpr std::uint16_t noFocusNeighbour = 0xFFFF;
/// The positions of `FocusNeighbours::towards`.
inline constexpr std::size_t towardsUp = 0, towardsDown = 1, towardsLeft = 2, towardsRight = 3;

/// Where a directional key goes from one focus stop, measured by the compiler: indices into the same table.
struct FocusNeighbours {
    std::string_view             nodeId{};
    std::uint8_t                 part{0};
    std::array<std::uint16_t, 4> towards{noFocusNeighbour, noFocusNeighbour, noFocusNeighbour, noFocusNeighbour};
    /// On a screen with a `Tabs` or `Pager`, which page this entry was measured for: 0 for none shown, else
    /// 1 + the page. A node's own directions differ with what is shown (#532).
    std::uint8_t view{0};

    [[nodiscard]] constexpr bool operator==(const FocusNeighbours&) const noexcept = default;
};

struct ScreenPackage {
    std::string_view                      id;
    std::uint64_t                         schemaVersion{evidence::kSchemaVersion};
    std::int32_t                          surfaceWidth{0};
    std::int32_t                          surfaceHeight{0};
    std::span<const TextPackageApproval>  approvedTextPackages;
    std::span<const ImagePackageApproval> approvedImagePackages{};
    std::span<const CompiledNode>         nodes;
    mdux::draw::DrawBudget                budget{};
    /// The closed, ordered set of themes a device may select among (#398). Empty means the screen
    /// carries one appearance, the governed palette `themeColors` states.
    std::span<const ThemeApproval> approvedThemes{};
    /// The symbol packages the `Icon` nodes were compiled from (#448). Provenance only: the geometry
    /// is in the nodes.
    std::span<const IconPackageApproval> approvedIconPackages{};
    /// The fonts a screen that uses typography roles draws with, stacked into one coverage sheet (#452).
    /// Empty when every text is in the Body font, whose one `atlas.bin` is then the sheet.
    FontSheet fontSheet{};
    /// The same nodes arranged for the other direction, compiled with the screen (ADR-056). In the
    /// left-to-right package these are the right-to-left rectangles. Empty for a hand-built package
    /// that carries one arrangement.
    std::span<const CompiledNode> mirroredNodes{};
    LayoutDirection               direction{LayoutDirection::LeftToRight};
    /// The authored traversal order (ADR-060); empty means compiled node order, in one group.
    std::span<const FocusStop> focusOrder{};
    /// The control focused when the screen is entered, or empty for none.
    std::string_view initialFocus{};
    /// The directional table of this arrangement and of the other one. Empty without an authored order.
    std::span<const FocusNeighbours> neighbours{};
    std::span<const FocusNeighbours> mirroredNeighbours{};
    /// The screen refuses a bound value with no stated `DataQuality` (#539, ADR-063): `render()` then takes no
    /// silent `Valid`. Declared by the screen's recipe; false leaves ADR-031's default.
    bool requiresStatedQuality{false};
    /// The screen shows or changes patient data, as its source declared with `@patient_data` (#547, ADR-082):
    /// `validate()` refuses it without a `PatientBanner`.
    bool showsPatientData{false};
    /// The closed role set of the product this screen is a variant for (#550, ADR-085): empty for a screen no role
    /// gates anything on, else two to `maxRoles` names. `validate()` refuses a set without an active `role`.
    std::span<const std::string_view> roles{};
    /// The role this package was compiled for. A node gated to other roles is absent from it, and the host may use it
    /// only while it states this role (`LockBinding::operatingAs()`): a screen that is a role variant and is shown to a host
    /// that states nothing, or another role, takes no input and draws nothing. The artifact id ends in `-<role>`.
    std::string_view role{};
    /// The closed list of values a host must bind for every frame (#437, ADR-094 decision 4): one entry per node that
    /// reads a bound value, in node order. Declared by the screen's recipe (`[snapshot] required = true`); empty leaves
    /// an unbound value a normal, drawn state, as before. `validate()` refuses a list that is not exactly that set, so
    /// a package cannot require some of its values and stay silent about the others.
    std::span<const RequiredSlot> requiredSlots{};

    /// The screen arranged for `wanted`: this package, or this package with its two node sets
    /// exchanged. Selection, never layout; nullopt when the other arrangement was not compiled. A host
    /// selects it with the active locale and binds and draws against the result.
    [[nodiscard]] constexpr std::optional<ScreenPackage> variant(LayoutDirection wanted) const noexcept {
        if (wanted == direction) {
            return *this;
        }
        if (mirroredNodes.size() != nodes.size()) {
            return std::nullopt;
        }
        ScreenPackage other = *this;
        other.nodes         = mirroredNodes;
        other.mirroredNodes      = nodes;
        other.neighbours         = mirroredNeighbours;
        other.mirroredNeighbours = neighbours;
        other.direction          = wanted;
        return other;
    }

    /// Checks every invariant a consumer is entitled to assume. See the module comment for the one
    /// invariant it deliberately leaves to the compiler: whether the budget is *large enough*.
    [[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> validate() const noexcept;

    /// Whether a node of that id exists. By value, not `find(id) != nullptr`: under `-fsanitize=undefined` GCC does
    /// not treat that comparison as a constant expression, and `consistent()` is evaluated at compile time.
    [[nodiscard]] constexpr bool holdsNode(std::string_view nodeId) const noexcept {
        for (const CompiledNode& node : nodes) {
            if (node.id == nodeId) {
                return true;
            }
        }
        return false;
    }

    /// The node with this id, or nullptr. Linear: a screen holds tens of nodes, and a map would
    /// cost more to build than every lookup it could serve - and could not be `constexpr` data.
    [[nodiscard]] constexpr const CompiledNode* find(std::string_view nodeId) const noexcept {
        for (const CompiledNode& node : nodes) {
            if (node.id == nodeId) {
                return &node;
            }
        }
        return nullptr;
    }
};

/**
 * @brief The compiled variant of one screen that the role the host states may use, or null (#550, ADR-085).
 *
 * Selection, never layout, and with no default: a host that states no role (an empty `stated`), a role no variant was
 * compiled for, two variants for one role, variants that do not declare one role set, or a variant that is not one
 * (`role` empty) all select nothing. It cannot allocate, and it keeps no view of anything: the answer points into
 * `variants`. The host still binds the role (`LockBinding::operatingAs()`) to every call it makes with the result.
 */
[[nodiscard]] constexpr const ScreenPackage* roleVariant(std::span<const ScreenPackage> variants, std::string_view stated) noexcept {
    if (stated.empty() || variants.empty()) {
        return nullptr;
    }
    const ScreenPackage* found = nullptr;
    for (std::size_t index = 0; index < variants.size(); ++index) {
        const ScreenPackage& variant = variants[index];
        if (variant.role.empty() || !std::ranges::equal(variant.roles, variants[0].roles)) {
            return nullptr;
        }
        // Variants of one screen: the same stem, which is the id without its `-role` suffix. `home-clinician` and
        // `settings-service` are two screens, whatever roles they were compiled for.
        const auto stemOf = [](const ScreenPackage& package) constexpr noexcept -> std::string_view {
            const std::string_view id = package.id;
            if (id.size() <= package.role.size() + 1 || !id.ends_with(package.role) || id[id.size() - package.role.size() - 1] != '-') {
                return {};
            }
            return std::string_view{id.data(), id.size() - package.role.size() - 1};
        };
        if (stemOf(variant).empty() || stemOf(variant) != stemOf(variants[0])) {
            return nullptr;
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (variants[earlier].role == variant.role || variants[earlier].id == variant.id) {
                return nullptr;
            }
        }
        if (variant.role == stated) {
            found = &variant;
        }
    }
    return found;
}

/// Whether `bounds` lies wholly inside a `width` x `height` surface.
///
/// Computed in 64-bit arithmetic: `x + width` on two `std::int32_t` at their extremes overflows,
/// and an overflowed comparison would admit exactly the rectangle this is written to refuse.
[[nodiscard]] constexpr bool containedBy(NodeRect bounds, std::int32_t width, std::int32_t height) noexcept {
    if (bounds.x < 0 || bounds.y < 0) {
        return false;
    }
    const std::int64_t right  = static_cast<std::int64_t>(bounds.x) + bounds.width;
    const std::int64_t bottom = static_cast<std::int64_t>(bounds.y) + bounds.height;
    return right <= width && bottom <= height;
}

/**
 * @brief Checks one colour name through the resolver the device will use.
 *
 * The resolver rather than the shape rule alone, so a screen that validates cannot fail the device
 * lookup for any reason `validate()` could have seen. The two errors stay apart because they are
 * different people's defects: a malformed name is the emitter's, and an unknown one is a screen
 * compiled against a palette this build does not have.
 */
[[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> checkColor(std::string_view token) noexcept {
    if (token.empty()) {
        return {};
    }
    const auto resolved = resolveColorToken(token);
    if (resolved.has_value()) {
        return {};
    }
    return mdux::core::err(resolved.error() == ThemeError::MalformedToken ? SchemaError::MalformedColorToken : SchemaError::UnknownColorToken);
}

/// Requires a colour the dictionary marks required: present, and resolving through the table.
///
/// Worth separating from `checkColor()`, which permits an absent one. The dictionary makes `color`
/// required on `Label`, `Button`, `CriticalButton`, `SignalTrace`, `NumericDisplay` and `TextInput`,
/// and optional nowhere except `StatusIndicator`'s per-state list - a distinction the flat node this
/// replaces could not express, since one shared field cannot be required for some components and
/// absent for others.
[[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> requireColor(std::string_view token) noexcept;

/// Requires a name the dictionary marks required.
[[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> require(std::string_view name) noexcept {
    return name.empty() ? mdux::core::ResultVoid<SchemaError>{mdux::core::err(SchemaError::EmptyRequiredName)} : mdux::core::ResultVoid<SchemaError>{};
}

/**
 * @brief Requires a closed-set field to hold one of its members.
 *
 * Two rejections rather than one, because they are different mistakes. `Unspecified` means the field
 * was never set - the aggregate default, which is what a C++ struct gives an omitted member. An
 * out-of-range value means something cast a number the type has no enumerator for; `toWire` returns
 * an empty spelling for it, so this catches what that spelling would otherwise hide.
 */
template <typename Member>
[[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> requireMember(Member value) noexcept {
    if (value == Member::Unspecified) {
        return mdux::core::err(SchemaError::UnspecifiedNamedValue);
    }
    if (toWire(value).empty()) {
        return mdux::core::err(SchemaError::NamedValueOutOfRange);
    }
    return {};
}

/**
 * @brief Checks one node's payload against what its component's dictionary entry requires.
 *
 * Only what the dictionary already fixes, and nothing this module invents on its own: a name a
 * component must declare is non-empty, every colour resolves, a status indicator has states to show,
 * and its per-state tints - if it declares any - pair one-to-one with them.
 *
 * Optional fields are checked when present and ignored when empty, because "absent" is a legal
 * value the dictionary allows for `requirement` on a `Button` or `charset` on a `TextInput`.
 *
 * ## Why the payload is taken by value
 *
 * Not an oversight, and not a style preference. `std::get_if` takes the address of its argument, and
 * GCC 16.1 under `-fsanitize=undefined` refuses `&object != nullptr` - the comparison inside
 * `get_if` - as a constant expression when `object` is a subobject of an `inline` variable with
 * external linkage. That is exactly the shape #197's generated screens have, and exactly what their
 * `static_assert(screen.validate().has_value())` evaluates, so the sanitizer leg failed to compile a
 * screen every other configuration accepted.
 *
 * The standard is not ambiguous here: the address of an object with static storage duration is a
 * core constant expression whatever instruments the translation unit, so this is a compiler defect
 * rather than a rule anyone should design around. Copying into a parameter gives `get_if` an
 * automatic object to point at, which every configuration accepts. The copy costs nothing that
 * matters - every alternative is trivially copyable, so it neither allocates nor throws - and
 * `medui-schema-inline-screen-validates` in the schema suite pins the property so a later
 * simplification back to a reference does not quietly break the sanitizer leg again.
 */
[[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> requireColor(std::string_view token) noexcept {
    if (const auto named = require(token); !named.has_value()) {
        return named;
    }
    return checkColor(token);
}

[[nodiscard]] constexpr mdux::core::ResultVoid<SchemaError> validatePayload(NodePayload payload) noexcept {
    if (const auto* spec = std::get_if<PanelSpec>(&payload)) {
        // A Panel exists because a Row declared a background, so it always has one.
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<LabelSpec>(&payload)) {
        if (const auto named = require(spec->textKey); !named.has_value()) {
            return named;
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ClockSpec>(&payload)) {
        return requireMember(spec->format);
    }
    if (const auto* spec = std::get_if<DurationSpec>(&payload)) {
        if (spec->kind == DurationKind::Unspecified || spec->format == DurationFormat::Unspecified) {
            return mdux::core::err(SchemaError::UnspecifiedNamedValue);
        }
        if (toWire(spec->kind).empty() || toWire(spec->format).empty()) {
            return mdux::core::err(SchemaError::NamedValueOutOfRange);
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<MessageSpec>(&payload)) {
        for (const std::string_view name : {spec->textKey, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ImageSpec>(&payload)) {
        return require(spec->source);
    }
    if (const auto* spec = std::get_if<VulkanViewportSpec>(&payload)) {
        return require(spec->streamSource);
    }
    if (const auto* spec = std::get_if<SignalTraceSpec>(&payload)) {
        if (const auto named = require(spec->streamSource); !named.has_value()) {
            return named;
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ButtonSpec>(&payload)) {
        if (const auto named = require(spec->labelKey); !named.has_value()) {
            return named;
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        if (!repeatConsistent(spec->repeat)) {
            return mdux::core::err(SchemaError::RepeatInvalid);
        }
        if (!navigationConsistent(spec->navigation, spec->requirement)) {
            return mdux::core::err(SchemaError::NavigationInvalid);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<IconButtonSpec>(&payload)) {
        for (const std::string_view name : {spec->labelKey, spec->source, spec->iconId}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (toWire(spec->placement).empty()) {
            return mdux::core::err(SchemaError::LabelPlacementUnspecified);
        }
        if (spec->rects.empty()) {
            return mdux::core::err(SchemaError::EmptyIcon);
        }
        if (!repeatConsistent(spec->repeat)) {
            return mdux::core::err(SchemaError::RepeatInvalid);
        }
        if (!navigationConsistent(spec->navigation, spec->requirement)) {
            return mdux::core::err(SchemaError::NavigationInvalid);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<RegionSelectorSpec>(&payload)) {
        for (const std::string_view name : {spec->image, spec->source, spec->requirement}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (spec->regions.empty() || spec->regions.size() > maxRegions) {
            return mdux::core::err(SchemaError::RegionListMalformed);
        }
        for (std::size_t index = 0; index < spec->regions.size(); ++index) {
            const RegionHit& region = spec->regions[index];
            if (const auto named = require(region.textKey); !named.has_value()) {
                return named;
            }
            if (const auto named = require(region.requirement); !named.has_value()) {
                return named;
            }
            if (!regionBounded(region)) {
                return mdux::core::err(SchemaError::RegionTooSmall);
            }
            // Earlier members are bounded by now, so the overlap sums cannot overflow.
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (spec->regions[earlier].textKey == region.textKey) {
                    return mdux::core::err(SchemaError::RegionListMalformed);
                }
                if (regionsOverlap(spec->regions[earlier], region)) {
                    return mdux::core::err(SchemaError::RegionsOverlap);
                }
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<ButtonGroupSpec>(&payload)) {
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        if (!buttonGroupShaped(spec->keys.size(), spec->columns)) {
            return mdux::core::err(SchemaError::ButtonGroupShape);
        }
        for (const std::string_view key : spec->keys) {
            if (const auto named = require(key); !named.has_value()) {
                return named;
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ParameterTileSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->labelKey, spec->templateId, spec->source, spec->limitsSource, spec->unit}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<AlarmSpec>(&payload)) {
        if (toWire(spec->kind).empty() || spec->maxRows == 0 || spec->maxRows > maxAlarmRows || (spec->kind == AlarmKind::Banner && spec->maxRows != 1)
            || spec->messageKeys.empty() || spec->messageKeys.size() > maxAlarmMessages) {
            return mdux::core::err(SchemaError::AlarmInconsistent);
        }
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        for (const std::string_view key : spec->messageKeys) {
            if (const auto named = require(key); !named.has_value()) {
                return named;
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<CardSpec>(&payload)) {
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ToastSpec>(&payload)) {
        const bool faded = !spec->fade.declared() || 2U * spec->fade.durationMs <= spec->durationMs;
        if (spec->messageKeys.empty() || spec->messageKeys.size() > maxNoticeMessages || spec->queue == 0 || spec->queue > maxNoticeQueue
            || !isNoticeDuration(spec->durationMs) || !transitionConsistent(spec->fade) || !faded) {
            return mdux::core::err(SchemaError::ToastInconsistent);
        }
        for (std::size_t index = 0; index < spec->messageKeys.size(); ++index) {
            const std::string_view key = spec->messageKeys[index];
            if (key.empty() || std::ranges::find(spec->messageKeys.first(index), key) != spec->messageKeys.begin() + static_cast<std::ptrdiff_t>(index)) {
                return mdux::core::err(SchemaError::ToastInconsistent);
            }
        }
        return require(spec->source);
    }
    if (const auto* spec = std::get_if<DrawerSpec>(&payload)) {
        if (toWire(spec->edge).empty() || !transitionConsistent(spec->transition)) {
            return mdux::core::err(SchemaError::DrawerInconsistent);
        }
        return require(spec->source);
    }
    if (const auto* spec = std::get_if<MenuSpec>(&payload)) {
        if (spec->itemKeys.empty() || spec->itemKeys.size() > maxMenuItems || spec->targets.size() != spec->itemKeys.size() || spec->rows == 0
            || spec->rows > spec->itemKeys.size()) {
            return mdux::core::err(SchemaError::MenuInconsistent);
        }
        for (std::size_t item = 0; item < spec->itemKeys.size(); ++item) {
            if (const auto named = require(spec->itemKeys[item]); !named.has_value()) {
                return named;
            }
            if (const auto named = require(spec->targets[item]); !named.has_value()) {
                return named;
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<PagedSpec>(&payload)) {
        const bool        titled = pagedTitled(spec->kind);
        const bool        wizard = spec->kind == PagedKind::Wizard;
        const std::size_t count  = pageCount(*spec);
        if (toWire(spec->kind).empty() || count < leastPages || count > (titled ? maxTabs : maxPages) || (titled ? spec->pages != 0 : !spec->tabKeys.empty())
            || (wizard ? !transitionConsistent(spec->transition) : spec->transition.declared())) {
            return mdux::core::err(SchemaError::PagedInconsistent);
        }
        if (wizard) {
            if (const auto traced = require(spec->requirement); !traced.has_value()) {
                return traced;
            }
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        for (const std::string_view key : spec->tabKeys) {
            if (const auto named = require(key); !named.has_value()) {
                return named;
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<DialogSpec>(&payload)) {
        if (toWire(spec->kind).empty() || toWire(spec->buttons).empty()) {
            return mdux::core::err(SchemaError::DialogInconsistent);
        }
        if (const auto named = require(spec->titleKey); !named.has_value()) {
            return named;
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        // The text belongs to a MessageBox and only to it; a Dialog is traced.
        if (spec->kind == DialogKind::MessageBox ? spec->textKey.empty() : !spec->textKey.empty() || spec->requirement.empty()) {
            return mdux::core::err(SchemaError::DialogInconsistent);
        }
        return {};
    }
    if (const auto* spec = std::get_if<ScalarSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        const bool arc = spec->kind == ScalarKind::ArcGauge;
        if (spec->minimum < -maxRangeMagnitude || spec->maximum > maxRangeMagnitude || spec->minimum >= spec->maximum || spec->fractionDigits > 9
            || (spec->orientation == Orientation::Unspecified) != arc
            || (arc ? spec->startAngle < 0 || spec->startAngle >= 360 || spec->sweepAngle <= 0 || spec->sweepAngle > 360
                    : spec->startAngle != 0 || spec->sweepAngle != 0)) {
            return mdux::core::err(SchemaError::ScalarInconsistent);
        }
        if (!scaleZonesOrdered(spec->zones, spec->minimum, spec->maximum) || (spec->kind == ScalarKind::ProgressBar && !spec->zones.empty())) {
            return mdux::core::err(SchemaError::ScalarZonesInvalid);
        }
        for (const ScaleZone& zone : spec->zones) {
            if (const auto tint = requireColor(zone.colorToken); !tint.has_value()) {
                return tint;
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ScaleSpec>(&payload)) {
        if (const auto member = requireMember(spec->shape); !member.has_value()) {
            return member;
        }
        if (const auto member = requireMember(spec->labels); !member.has_value()) {
            return member;
        }
        const bool radial = spec->shape == ScaleShape::Radial;
        if (spec->minimum < -maxRangeMagnitude || spec->maximum > maxRangeMagnitude || spec->fractionDigits > 9
            || (spec->orientation == Orientation::Unspecified) != radial
            || (radial ? spec->startAngle < 0 || spec->startAngle >= 360 || spec->sweepAngle <= 0 || spec->sweepAngle > 360
                       : spec->startAngle != 0 || spec->sweepAngle != 0)) {
            return mdux::core::err(SchemaError::ScalarInconsistent);
        }
        if (const std::size_t ticks = scaleTickCount(*spec); ticks < 2 || spec->ticks.size() != ticks) {
            return mdux::core::err(SchemaError::ScaleTicksInvalid);
        }
        if (!scaleZonesOrdered(spec->zones, spec->minimum, spec->maximum)) {
            return mdux::core::err(SchemaError::ScalarZonesInvalid);
        }
        for (const ScaleZone& zone : spec->zones) {
            if (const auto tint = requireColor(zone.colorToken); !tint.has_value()) {
                return tint;
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ActivityIndicatorSpec>(&payload)) {
        if (spec->periodMs != 0 && !isMotionPeriod(spec->periodMs)) {
            return mdux::core::err(SchemaError::MotionInconsistent);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ChartSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        if (const auto member = requireMember(spec->grid); !member.has_value()) {
            return member;
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        const bool bars    = spec->kind == ChartKind::BarChart;
        const bool scatter = spec->kind == ChartKind::ScatterChart;
        if (spec->kind == ChartKind::TrendChart) {
            // Bounded before it is negated: a malformed package may hold the least int64. Zero fails the range below.
            const std::int64_t span = spec->xMinimum < -maxTrendSpanS || spec->xMinimum > 0 ? 0 : -spec->xMinimum;
            if (spec->xMaximum != 0 || spec->xFractionDigits != 0 || span < minTrendSpanS || span > maxTrendSpanS || span % 60 != 0
                || (spec->timeFormat != ClockFormat::TimeSeconds && spec->timeFormat != ClockFormat::Time12) || spec->maxIntervalS == 0
                || std::cmp_greater(spec->maxIntervalS, span) || spec->labelWidth < trendLabelMinimum || spec->labelWidth > trendLabelLimit
                || spec->labelWidth % 2 != 0 || spec->dateWidth < trendLabelMinimum || spec->dateWidth > trendDateLimit
                || spec->markerKeys.size() > maxTrendMarkers) {
                return mdux::core::err(SchemaError::ChartInconsistent);
            }
            for (std::size_t index = 0; index < spec->markerKeys.size(); ++index) {
                if (const auto named = require(spec->markerKeys[index]); !named.has_value()) {
                    return named;
                }
                for (std::size_t earlier = 0; earlier < index; ++earlier) {
                    if (spec->markerKeys[earlier] == spec->markerKeys[index]) {
                        return mdux::core::err(SchemaError::ChartInconsistent);
                    }
                }
            }
        } else if (!spec->markerKeys.empty() || spec->timeFormat != ClockFormat::Unspecified || spec->maxIntervalS != 0 || spec->labelWidth != 0
                   || spec->dateWidth != 0) {
            return mdux::core::err(SchemaError::ChartInconsistent);
        }
        if (spec->series == 0 || spec->series > maxChartSeries || (scatter && spec->series != 1) || spec->colorTokens.size() != spec->series
            || spec->maxPoints == 0 || spec->maxPoints > maxChartPoints
            || (bars ? spec->categoryKeys.empty() || spec->categoryKeys.size() > maxChartCategories || spec->maxPoints != spec->categoryKeys.size()
                     : !spec->categoryKeys.empty())) {
            return mdux::core::err(SchemaError::ChartInconsistent);
        }
        if (spec->yMinimum < -chartAxisLimit || spec->yMaximum > chartAxisLimit || spec->yMinimum >= spec->yMaximum || spec->yFractionDigits > 9
            || (bars ? spec->yMinimum > 0 || spec->yMaximum < 0 || spec->xMinimum != 0 || spec->xMaximum != 0 || spec->xFractionDigits != 0
                     : spec->xMinimum < -chartAxisLimit || spec->xMaximum > chartAxisLimit || spec->xMinimum >= spec->xMaximum
                           || spec->xFractionDigits > 9)) {
            return mdux::core::err(SchemaError::ChartInconsistent);
        }
        for (const std::string_view key : spec->categoryKeys) {
            if (const auto named = require(key); !named.has_value()) {
                return named;
            }
        }
        for (const std::string_view token : spec->colorTokens) {
            if (const auto tint = requireColor(token); !tint.has_value()) {
                return tint;
            }
        }
        return requireColor(spec->axisColorToken);
    }
    if (const auto* spec = std::get_if<TableSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        if (const auto named = require(spec->source); !named.has_value()) {
            return named;
        }
        if (!tableShaped(*spec)) {
            return mdux::core::err(SchemaError::TableInconsistent);
        }
        if (!transitionConsistent(spec->transition)) {
            return mdux::core::err(SchemaError::MotionInconsistent);
        }
        for (const auto list : {spec->columnKeys, spec->textKeys, spec->stateKeys, spec->templateIds, spec->templatePatterns}) {
            for (const std::string_view name : list) {
                if (const auto named = require(name); !named.has_value()) {
                    return named;
                }
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<CriticalButtonSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->labelKey}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (const auto member = requireMember(spec->onPress); !member.has_value()) {
            return member;
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ConfirmSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->labelKey}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (const auto member = requireMember(spec->onPress); !member.has_value()) {
            return member;
        }
        // Each mode has exactly its own members: a hold on a two-step control would be read and do nothing.
        const bool twoStep = spec->mode == ConfirmMode::TwoStep;
        const bool hold    = spec->mode == ConfirmMode::HoldToConfirm;
        if (toWire(spec->mode).empty() || twoStep != !spec->confirmLabelKey.empty() || (twoStep && spec->confirmLabelKey == spec->labelKey)
            || (hold ? !isConfirmHold(spec->holdMs) : spec->holdMs != 0) || (twoStep ? !isConfirmTimeout(spec->timeoutMs) : spec->timeoutMs != 0)) {
            return mdux::core::err(SchemaError::ConfirmInconsistent);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<LimitSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->lowSource, spec->highSource, spec->unitId}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        // Two limits that cannot differ are no pair, and a source written twice would make one limit.
        if (!rangeGridConsistent(spec->minimum, spec->maximum, spec->step) || spec->lowSource == spec->highSource) {
            return mdux::core::err(SchemaError::LimitInconsistent);
        }
        if (!rangePatternFits(limitRange(*spec))) {
            return mdux::core::err(SchemaError::RangePatternMalformed);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<SweepSpec>(&payload)) {
        if (!sweepConsistent(*spec)) {
            return mdux::core::err(SchemaError::SweepInconsistent);
        }
        for (const std::string_view token : spec->colorTokens) {
            if (const auto named = requireColor(token); !named.has_value()) {
                return named;
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<QuantitySpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->templateId, spec->source, spec->unitId}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (!quantityConsistent(*spec)) {
            return mdux::core::err(SchemaError::QuantityInconsistent);
        }
        return {};
    }
    if (const auto* spec = std::get_if<NumericDisplaySpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->templateId, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<StatusIndicatorSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (spec->stateKeys.empty()) {
            return mdux::core::err(SchemaError::NoStates);
        }
        for (const std::string_view key : spec->stateKeys) {
            if (const auto named = require(key); !named.has_value()) {
                return named;
            }
        }
        // Empty is legal - the component declares no per-state tint. Anything else has to pair with
        // the states one for one, because a shorter list leaves a state with no tint and no way to
        // say which state that is.
        if (!spec->colorTokens.empty() && spec->colorTokens.size() != spec->stateKeys.size()) {
            return mdux::core::err(SchemaError::StateColorCountMismatch);
        }
        for (const std::string_view token : spec->colorTokens) {
            if (const auto colour = requireColor(token); !colour.has_value()) {
                return colour;
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<DeviceStatusSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if (spec->kind == DeviceStatusKind::Unspecified) {
            return mdux::core::err(SchemaError::UnspecifiedNamedValue);
        }
        if (toWire(spec->kind).empty()) {
            return mdux::core::err(SchemaError::NamedValueOutOfRange);
        }
        if (spec->stateKeys.empty()) {
            return mdux::core::err(SchemaError::NoStates);
        }
        if (spec->stateKeys.size() > maxDeviceStates) {
            return mdux::core::err(SchemaError::TooManyDeviceStates);
        }
        if (spec->symbols.size() != spec->stateKeys.size()) {
            return mdux::core::err(SchemaError::StateIconCountMismatch);
        }
        if (!spec->colorTokens.empty() && spec->colorTokens.size() != spec->stateKeys.size()) {
            return mdux::core::err(SchemaError::StateColorCountMismatch);
        }
        for (std::size_t state = 0; state < spec->stateKeys.size(); ++state) {
            const DeviceStatusSymbol& symbol = spec->symbols[state];
            for (const std::string_view name : {spec->stateKeys[state], symbol.iconId}) {
                if (const auto named = require(name); !named.has_value()) {
                    return named;
                }
            }
            if (symbol.rects.empty()) {
                return mdux::core::err(SchemaError::EmptyIcon);
            }
            if (symbol.width > maxIconExtent || symbol.height > maxIconExtent || symbol.rects.size() > maxIconRects) {
                return mdux::core::err(SchemaError::IconTooLarge);
            }
            // Rejected before any pixel of it is compared.
            if (!deviceStatusSymbolInGrid(symbol)) {
                return mdux::core::err(SchemaError::IconGeometryOutsideNode);
            }
            for (std::size_t earlier = 0; earlier < state; ++earlier) {
                const DeviceStatusSymbol& other = spec->symbols[earlier];
                // The picture, not the id: two ids of one picture tell the operator nothing apart.
                if (spec->stateKeys[earlier] == spec->stateKeys[state] || deviceStatusSymbolsLookAlike(other, symbol)) {
                    return mdux::core::err(SchemaError::IndistinctDeviceStates);
                }
            }
        }
        for (const std::string_view token : spec->colorTokens) {
            if (const auto colour = requireColor(token); !colour.has_value()) {
                return colour;
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<ScreenLockSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->source, spec->labelKey}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        const bool hold = spec->unlock == UnlockGesture::HoldToUnlock;
        if (toWire(spec->mode).empty() || toWire(spec->unlock).empty() || (hold ? !isUnlockHold(spec->holdMs) : spec->holdMs != 0)) {
            return mdux::core::err(SchemaError::LockInconsistent);
        }
        return {};
    }
    if (const auto* spec = std::get_if<PatientBannerSpec>(&payload)) {
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        // `Name` and at least one other identifier, each once and in the set's order.
        if (spec->columns.size() < 2 || spec->columns.size() > patientFields.size() || spec->columns.front().field != PatientField::Name) {
            return mdux::core::err(SchemaError::PatientBannerInconsistent);
        }
        PatientField previous = PatientField::Unspecified;
        for (const PatientColumn& column : spec->columns) {
            if (toWire(column.field).empty() || std::to_underlying(column.field) <= std::to_underlying(previous)) {
                return mdux::core::err(SchemaError::PatientBannerInconsistent);
            }
            previous         = column.field;
            const bool dated = column.field == PatientField::DateOfBirth;
            if (dated ? (column.cells != patientDateCells || !column.charsetRanges.empty())
                      : (column.cells == 0 || column.cells > maxPatientCells || column.charsetRanges.empty())) {
                return mdux::core::err(SchemaError::PatientBannerInconsistent);
            }
            for (std::size_t index = 0; index < column.charsetRanges.size(); ++index) {
                const mdux::font::CharsetRange& range = column.charsetRanges[index];
                if (range.last < range.first) {
                    return mdux::core::err(SchemaError::CharsetRangeDescending);
                }
                if (range.last > mdux::font::maxCodePoint) {
                    return mdux::core::err(SchemaError::CodePointOutOfRange);
                }
                if (range.first <= mdux::font::surrogateLast && range.last >= mdux::font::surrogateFirst) {
                    return mdux::core::err(SchemaError::SurrogateCodePoint);
                }
                if (index > 0 && range.first <= column.charsetRanges[index - 1].last) {
                    return mdux::core::err(SchemaError::CharsetRangesOverlap);
                }
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<ParagraphSpec>(&payload)) {
        if (const auto named = require(spec->textKey); !named.has_value()) {
            return named;
        }
        if (spec->maxLines <= 0) {
            return mdux::core::err(SchemaError::NonPositiveMaxLength);
        }
        if (const auto member = requireMember(spec->overflow); !member.has_value()) {
            return member;
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<MarkSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        if (const auto named = require(spec->payload); !named.has_value()) {
            return named;
        }
        const bool qr = spec->kind == MarkKind::QrCode;
        // The member the kind takes must be one of its set; a value cast from outside it spells nothing.
        if (const auto member = qr ? requireMember(spec->correction) : requireMember(spec->symbology); !member.has_value()) {
            return member;
        }
        const bool grid    = qr ? spec->columns == spec->rows && spec->columns >= 21 && spec->columns <= maxQrModules && (spec->columns - 17) % 4 == 0
                                : spec->rows == 1 && spec->columns > 0 && spec->columns <= maxBarcodeModules;
        const bool members = qr ? spec->symbology == Symbology::Unspecified : spec->correction == QrCorrection::Unspecified;
        if (!grid || !members) {
            return mdux::core::err(SchemaError::MarkInconsistent);
        }
        if (spec->modules.empty() || spec->modules.size() > maxMarkRects) {
            return mdux::core::err(SchemaError::MarkGeometryOutsideGrid);
        }
        for (const IconRect& run : spec->modules) {
            if (run.width == 0 || run.height == 0 || run.x + run.width > spec->columns || run.y + run.height > spec->rows) {
                return mdux::core::err(SchemaError::MarkGeometryOutsideGrid);
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<IconSpec>(&payload)) {
        if (const auto named = require(spec->iconId); !named.has_value()) {
            return named;
        }
        if (spec->rects.empty()) {
            return mdux::core::err(SchemaError::EmptyIcon);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<DividerSpec>(&payload)) {
        if (const auto member = requireMember(spec->orientation); !member.has_value()) {
            return member;
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<ChoiceSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        const std::size_t keys = spec->keys.size();
        const bool        listed = isExclusive(spec->kind) || spec->kind == ChoiceKind::Checklist;
        const bool        fits   = listed ? keys >= 1 && keys <= maxChoiceOptions : keys == (spec->kind == ChoiceKind::Switch ? 2U : 1U);
        if (!fits) {
            return mdux::core::err(SchemaError::ChoiceKeyCount);
        }
        for (std::size_t index = 0; index < keys; ++index) {
            if (const auto named = require(spec->keys[index]); !named.has_value()) {
                return named;
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (spec->keys[earlier] == spec->keys[index]) {
                    return mdux::core::err(SchemaError::DuplicateChoiceKey);
                }
            }
        }
        // A `RadioGroup` states its axis, a `SegmentedControl` runs along its node and a `Checklist` down it.
        // Anything else has one cell and no axis to state.
        if (spec->kind == ChoiceKind::RadioGroup) {
            if (const auto member = requireMember(spec->orientation); !member.has_value()) {
                return member;
            }
        } else if (spec->orientation != Orientation::Unspecified) {
            return mdux::core::err(SchemaError::NamedValueOutOfRange);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<RangeSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        for (const std::string_view name : {spec->requirement, spec->source, spec->unitId}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        if ((spec->kind == RangeKind::RangeSlider) == spec->highSource.empty()) {
            return mdux::core::err(SchemaError::EmptyRequiredName);
        }
        // A slider states its axis and no policy; a stepper states its policy and no axis.
        const bool stepper = spec->kind == RangeKind::Stepper;
        if (stepper != (spec->orientation == Orientation::Unspecified) || stepper == (spec->wrap == WrapPolicy::Unspecified)
            || (!stepper && toWire(spec->orientation).empty()) || (stepper && toWire(spec->wrap).empty())) {
            return mdux::core::err(SchemaError::NamedValueOutOfRange);
        }
        if (!rangeGridConsistent(spec->minimum, spec->maximum, spec->step)) {
            return mdux::core::err(SchemaError::RangeInconsistent);
        }
        if (!rangePatternFits(*spec)) {
            return mdux::core::err(SchemaError::RangePatternMalformed);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<SelectionSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        if (!transitionConsistent(spec->transition) || (spec->transition.declared() && spec->kind != SelectionKind::OptionList)) {
            return mdux::core::err(SchemaError::MotionInconsistent);
        }
        if (const auto member = requireMember(spec->mode); !member.has_value()) {
            return member;
        }
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        const std::size_t keys = spec->keys.size();
        if (keys < 1 || keys > maxSelectionOptions) {
            return mdux::core::err(SchemaError::SelectionOptionCount);
        }
        for (std::size_t index = 0; index < keys; ++index) {
            if (const auto named = require(spec->keys[index]); !named.has_value()) {
                return named;
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (spec->keys[earlier] == spec->keys[index]) {
                    return mdux::core::err(SchemaError::DuplicateChoiceKey);
                }
            }
        }
        const bool multiple = spec->mode == SelectionMode::Multiple;
        if (!selectionRowsConsistent(spec->kind, spec->visibleRows) || (multiple && spec->kind != SelectionKind::OptionList)
            || (multiple ? spec->maxSelected < 1 || spec->maxSelected > keys : spec->maxSelected != 0)) {
            return mdux::core::err(SchemaError::SelectionRowsInconsistent);
        }
        if (spec->kind != SelectionKind::Dropdown && spec->popup != NodeRect{}) {
            return mdux::core::err(SchemaError::SelectionPopupMisplaced);
        }
        return requireColor(spec->colorToken);
    }
    if (const auto* spec = std::get_if<KeyboardSpec>(&payload)) {
        if (const auto named = require(spec->target); !named.has_value()) {
            return named;
        }
        if (toWire(spec->kind).empty() || (spec->kind == KeypadKeys::Layout) != !spec->layout.empty() || spec->locales.empty()) {
            return mdux::core::err(SchemaError::KeyboardInconsistent);
        }
        for (std::size_t index = 0; index < spec->locales.size(); ++index) {
            const KeyboardLocale& keys = spec->locales[index];
            if (keys.locale.empty() || !keyboardShaped(keys)) {
                return mdux::core::err(SchemaError::KeyboardInconsistent);
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (spec->locales[earlier].locale == keys.locale) {
                    return mdux::core::err(SchemaError::KeyboardInconsistent);
                }
            }
            for (const KeyboardKey& key : keys.keys) {
                // A scalar key types something; a command key types nothing.
                if (toWire(key.command).empty() || (key.command == KeyCommand::Scalar) != (key.scalar != 0)
                    || (key.command != KeyCommand::Scalar && key.shifted != 0)) {
                    return mdux::core::err(SchemaError::KeyboardInconsistent);
                }
            }
        }
        return {};
    }
    if (const auto* spec = std::get_if<DateTimeSpec>(&payload)) {
        if (const auto member = requireMember(spec->kind); !member.has_value()) {
            return member;
        }
        for (const std::string_view name : {spec->requirement, spec->source}) {
            if (const auto named = require(name); !named.has_value()) {
                return named;
            }
        }
        const bool timed = spec->kind == DateTimeKind::TimePicker;
        if (!dateTimeFormat(spec->kind, spec->format) || (timed ? !timeStepConsistent(spec->stepMinutes) : spec->stepMinutes != 0)
            || (timed ? spec->minDate != CivilDate{} || spec->maxDate != CivilDate{}
                      : !validDate(spec->minDate) || !validDate(spec->maxDate) || spec->maxDate < spec->minDate)
            || spec->locales.empty()) {
            return mdux::core::err(SchemaError::DateTimeInconsistent);
        }
        for (std::size_t index = 0; index < spec->locales.size(); ++index) {
            const DateLocale& entry = spec->locales[index];
            unsigned          seen  = 0;
            for (const DateField field : entry.order) {
                seen |= field <= DateField::Year ? 1U << static_cast<unsigned>(field) : 8U;
            }
            if (entry.locale.empty() || entry.firstWeekday > 6 || seen != 7U) {
                return mdux::core::err(SchemaError::DateTimeInconsistent);
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (spec->locales[earlier].locale == entry.locale) {
                    return mdux::core::err(SchemaError::DateTimeInconsistent);
                }
            }
        }
        return requireColor(spec->colorToken);
    }
    // Fail closed. An earlier revision returned success here, which made this a fail-open contract:
    // a payload left valueless by an exceptional emplacement, or an alternative added without
    // teaching this function about it, would have been accepted as a valid node by the one function
    // consumers are entitled to trust. `std::visit` would give exhaustiveness, but it throws on a
    // valueless variant, which ADR-005 does not allow here - so the residual case is named instead,
    // and the `static_assert` above turns "an alternative was added" into a build failure.
    const auto* spec = std::get_if<TextInputSpec>(&payload);
    if (spec == nullptr) {
        return mdux::core::err(SchemaError::UnknownPayload);
    }
    if (const auto named = require(spec->source); !named.has_value()) {
        return named;
    }
    if (spec->maxLength <= 0) {
        return mdux::core::err(SchemaError::NonPositiveMaxLength);
    }
    if (spec->lines < 0 || spec->lines > maxTextAreaLines || (spec->lines > 0 && (spec->maxLength > maxTextAreaLength || spec->masked))) {
        return mdux::core::err(SchemaError::TextAreaInconsistent);
    }
    // Both or neither (#297). A name with no set is a narrowing the device cannot enforce, which is
    // the state this whole member exists to leave; a set with no name is one no source asked for.
    // Refusing both directions is what makes `narrows()` answerable from either field.
    if (spec->charset.empty() != spec->charsetRanges.empty()) {
        return mdux::core::err(spec->charset.empty() ? SchemaError::UnnamedCharsetRanges : SchemaError::NarrowedCharsetIsEmpty);
    }
    // The same four rules `FontPackage::validate()` applies to `restrictedCharset`, in the same
    // order and under the same names, because they are the same rules about the same type. Sorted
    // and disjoint is not tidiness: `permits()` reads the set as a union, so an overlapping pair
    // describes a set two readers could enumerate differently.
    for (std::size_t index = 0; index < spec->charsetRanges.size(); ++index) {
        const mdux::font::CharsetRange& range = spec->charsetRanges[index];
        if (range.last < range.first) {
            return mdux::core::err(SchemaError::CharsetRangeDescending);
        }
        if (range.last > mdux::font::maxCodePoint) {
            return mdux::core::err(SchemaError::CodePointOutOfRange);
        }
        if (range.first <= mdux::font::surrogateLast && range.last >= mdux::font::surrogateFirst) {
            return mdux::core::err(SchemaError::SurrogateCodePoint);
        }
        if (index > 0 && range.first <= spec->charsetRanges[index - 1].last) {
            return mdux::core::err(SchemaError::CharsetRangesOverlap);
        }
    }
    return requireColor(spec->colorToken);
}

/// Whether this payload is a `Scale` that writes numbers, which is text drawn with a font.
[[nodiscard]] constexpr bool labelledScale(const NodePayload& payload) noexcept {
    const auto* scale = std::get_if<ScaleSpec>(&payload);
    return scale != nullptr && scale->labels == ScaleLabels::Major;
}

/// Whether this payload needs the font/locale inputs the text-budget stage approves.
///
/// Kept beside `validatePayload()` so a component added to the closed payload set cannot acquire
/// text-bearing fields without the schema's approval-manifest rule being visible in the same edit.
[[nodiscard]] constexpr bool needsTextPackageApproval(NodePayload payload) noexcept {
    return std::holds_alternative<LabelSpec>(payload) || std::holds_alternative<ClockSpec>(payload) || std::holds_alternative<ButtonSpec>(payload)
           || std::holds_alternative<CriticalButtonSpec>(payload) || std::holds_alternative<NumericDisplaySpec>(payload)
           || std::holds_alternative<DurationSpec>(payload) || std::holds_alternative<DeviceStatusSpec>(payload)
           || std::holds_alternative<StatusIndicatorSpec>(payload) || std::holds_alternative<TextInputSpec>(payload)
           || std::holds_alternative<ParagraphSpec>(payload) || std::holds_alternative<ChoiceSpec>(payload) || std::holds_alternative<SelectionSpec>(payload)
           || std::holds_alternative<RangeSpec>(payload) || std::holds_alternative<IconButtonSpec>(payload) || std::holds_alternative<ButtonGroupSpec>(payload)
           || labelledScale(payload) || std::holds_alternative<ChartSpec>(payload) || std::holds_alternative<TableSpec>(payload)
           || std::holds_alternative<MessageSpec>(payload) || std::holds_alternative<KeyboardSpec>(payload)
           || std::holds_alternative<DateTimeSpec>(payload) || std::holds_alternative<DialogSpec>(payload)
           || std::holds_alternative<AlarmSpec>(payload) || std::holds_alternative<ParameterTileSpec>(payload)
           || std::holds_alternative<PatientBannerSpec>(payload) || std::holds_alternative<RegionSelectorSpec>(payload)
           || (std::holds_alternative<CardSpec>(payload) && !std::get_if<CardSpec>(&payload)->titleKey.empty())
           || (std::holds_alternative<PagedSpec>(payload) && pagedTitled(std::get_if<PagedSpec>(&payload)->kind))
           || std::holds_alternative<MenuSpec>(payload) || std::holds_alternative<ToastSpec>(payload) || std::holds_alternative<ConfirmSpec>(payload)
           || std::holds_alternative<QuantitySpec>(payload) || std::holds_alternative<LimitSpec>(payload) || std::holds_alternative<SweepSpec>(payload);
}

/// The colour a node paints its whole rectangle in, opaque and with nothing of its own over it, or
/// empty for any other node. What a node drawn later is seen against: a `Row`'s `Panel` and a
/// `Divider`. Shared by the runtime, the compiler's contrast check and the verifier so they cannot
/// disagree about what lies beneath a text.
[[nodiscard]] constexpr std::string_view backingTokenOf(const CompiledNode& node) noexcept {
    const NodePayload payload = node.payload;  // by value, for the reason `validatePayload()` gives
    if (const auto* panel = std::get_if<PanelSpec>(&payload)) {
        return panel->colorToken;
    }
    if (const auto* divider = std::get_if<DividerSpec>(&payload)) {
        return divider->colorToken;
    }
    // A card's title and border lie outside the body its content is laid out in (#532).
    if (const auto* card = std::get_if<CardSpec>(&payload)) {
        return card->colorToken;
    }
    // A drawer fills its rectangle with the ground's own colour, over whatever is beneath it (#534).
    if (std::holds_alternative<DrawerSpec>(payload)) {
        return unshownTabToken;
    }
    return {};
}

/// Whether two payloads of one kind are equal. Written over `get_if` rather than the variant's own
/// comparison, which can throw and so does not belong in the governed zone.
template <std::size_t... Index>
[[nodiscard]] constexpr bool samePayload(const NodePayload& a, const NodePayload& b, std::index_sequence<Index...>) noexcept {
    bool same = false;
    static_cast<void>(((a.index() == Index && b.index() == Index ? (same = *std::get_if<Index>(&a) == *std::get_if<Index>(&b), true) : false) || ...));
    return same;
}

/// Whether `right` is `left` arranged right to left: the same node, its rectangle reflected across the
/// surface, its content mirrored exactly when `mirrorsContent()` says so, and any absolute rectangle
/// inside its spec moved with it - a popup reflected, a measured axis translated and never reflected.
///
/// The nodes are taken by value: under `-fsanitize=null` GCC does not treat `get_if` on the address of a
/// generated screen's own node as a constant expression, and `validate()` must stay one.
[[nodiscard]] constexpr bool isMirrorOf(const CompiledNode left, const CompiledNode right, std::int32_t surfaceWidth) noexcept {
    if (left.id != right.id || left.mirrored || right.mirrored != mirrorsContent(left.payload) || right.bounds != reflectedAcross(left.bounds, surfaceWidth)
        || left.payload.index() != right.payload.index() || left.page != right.page || left.gate != right.gate) {
        return false;
    }
    const std::int32_t shift = right.bounds.x - left.bounds.x;
    const auto         moved = [shift](NodeRect rect) noexcept {
        if (rect != NodeRect{}) {
            rect.x += shift;
        }
        return rect;
    };
    if (const auto* selection = std::get_if<SelectionSpec>(&left.payload); selection != nullptr) {
        SelectionSpec expected = *selection;
        if (selection->popup != NodeRect{}) {
            expected.popup = reflectedAcross(selection->popup, surfaceWidth);
        }
        return *std::get_if<SelectionSpec>(&right.payload) == expected;
    }
    if (const auto* chart = std::get_if<ChartSpec>(&left.payload); chart != nullptr) {
        ChartSpec other = *std::get_if<ChartSpec>(&right.payload);
        if (other.plot != moved(chart->plot) || other.xTicks.size() != chart->xTicks.size() || other.yTicks.size() != chart->yTicks.size()) {
            return false;
        }
        for (std::size_t index = 0; index < chart->xTicks.size(); ++index) {
            ChartTick expected = chart->xTicks[index];
            expected.position += shift;
            expected.label = moved(expected.label);
            if (other.xTicks[index] != expected) {
                return false;
            }
        }
        for (std::size_t index = 0; index < chart->yTicks.size(); ++index) {
            ChartTick expected = chart->yTicks[index];
            expected.label     = moved(expected.label);
            if (other.yTicks[index] != expected) {
                return false;
            }
        }
        other.plot   = chart->plot;
        other.xTicks = chart->xTicks;
        other.yTicks = chart->yTicks;
        return other == *chart;
    }
    if (const auto* scale = std::get_if<ScaleSpec>(&left.payload); scale != nullptr) {
        ScaleSpec other = *std::get_if<ScaleSpec>(&right.payload);
        if (other.ticks.size() != scale->ticks.size()) {
            return false;
        }
        for (std::size_t index = 0; index < scale->ticks.size(); ++index) {
            ScaleTick expected = scale->ticks[index];
            expected.x0 += shift;
            expected.x1 += shift;
            expected.label = moved(expected.label);
            if (other.ticks[index] != expected) {
                return false;
            }
        }
        other.ticks = scale->ticks;
        return other == *scale;
    }
    return samePayload(left.payload, right.payload, std::make_index_sequence<std::variant_size_v<NodePayload>>{});
}

constexpr mdux::core::ResultVoid<SchemaError> ScreenPackage::validate() const noexcept {
    using mdux::core::err;

    if (schemaVersion != evidence::kSchemaVersion) {
        return err(SchemaError::UnsupportedSchemaVersion);
    }
    if (id.empty()) {
        return err(SchemaError::EmptyId);
    }
    if (surfaceWidth <= 0 || surfaceHeight <= 0) {
        return err(SchemaError::NonPositiveSurface);
    }

    for (std::size_t index = 0; index < approvedTextPackages.size(); ++index) {
        const TextPackageApproval& approval = approvedTextPackages[index];
        if (approval.locale.empty()) {
            return err(SchemaError::EmptyApprovedLocale);
        }
        // Empty first, then shape. `isLocaleTag()` refuses an empty tag too, so the order is what
        // keeps "the field was never filled in" a different diagnosis from "the tag is not a tag".
        if (!isLocaleTag(approval.locale)) {
            return err(SchemaError::MalformedApprovedLocale);
        }
        if (approval.packageId.empty()) {
            return err(SchemaError::EmptyApprovedPackageId);
        }
        if (approval.packageSha256 == evidence::Digest{}) {
            return err(SchemaError::EmptyApprovedPackageDigest);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (approvedTextPackages[earlier].locale == approval.locale) {
                return err(SchemaError::DuplicateApprovedLocale);
            }
        }
    }

    // A sheet is either absent or a stack of at least two fonts: one font needs no layout beyond its own atlas.
    if (!fontSheet.fonts.empty()) {
        if (fontSheet.fonts.size() < 2 || fontSheet.fonts.size() > maxScreenFonts || fontSheet.pageWidth == 0 || fontSheet.pageHeight == 0) {
            return err(SchemaError::MalformedFontSheet);
        }
        std::uint64_t next = 0;
        for (std::size_t index = 0; index < fontSheet.fonts.size(); ++index) {
            const FontApproval& font = fontSheet.fonts[index];
            if (font.packageId.empty() || font.pixelSize == 0 || font.pageCount == 0 || font.firstPage != next
                || font.layoutSha256 == mdux::evidence::Digest{}) {
                return err(SchemaError::MalformedFontSheet);
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (fontSheet.fonts[earlier].packageId == font.packageId) {
                    return err(SchemaError::MalformedFontSheet);
                }
            }
            next += font.pageCount;
        }
        if (next > mdux::font::maxAtlasPages || next * fontSheet.pageHeight > 4096) {
            return err(SchemaError::MalformedFontSheet);
        }
    }

    if (approvedImagePackages.size() > 1) {
        return err(SchemaError::TooManyApprovedImages);
    }
    for (std::size_t index = 0; index < approvedImagePackages.size(); ++index) {
        const ImagePackageApproval& approval = approvedImagePackages[index];
        if (approval.packageId.empty()) {
            return err(SchemaError::EmptyApprovedImageId);
        }
        if (approval.packageSha256 == evidence::Digest{}) {
            return err(SchemaError::EmptyApprovedImageDigest);
        }
        if (approval.width == 0 || approval.height == 0) {
            return err(SchemaError::NonPositiveImageExtent);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (approvedImagePackages[earlier].packageId == approval.packageId) {
                return err(SchemaError::DuplicateApprovedImage);
            }
        }
    }

    // A role variant (#550, ADR-085): a closed set of two to `maxRoles` names, one of them active, an id that ends in it, and
    // no node whose gate leaves the active role out. A package with no set has no gate and no active role, so that
    // neither is ever assumed from the other.
    if (roles.empty() != role.empty() || (roles.empty() && std::ranges::any_of(std::array{nodes, mirroredNodes}, [](const std::span<const CompiledNode> held) {
            return std::ranges::any_of(held, [](const CompiledNode& node) { return node.gate != 0; });
        }))) {
        return err(SchemaError::RoleInconsistent);
    }
    if (!roles.empty()) {
        if (roles.size() < 2 || roles.size() > maxRoles || !isRoleName(role)) {
            return err(SchemaError::RoleInconsistent);
        }
        std::size_t active = roles.size();
        for (std::size_t index = 0; index < roles.size(); ++index) {
            if (!isRoleName(roles[index])) {
                return err(SchemaError::RoleInconsistent);
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                if (roles[earlier] == roles[index]) {
                    return err(SchemaError::RoleInconsistent);
                }
            }
            if (roles[index] == role) {
                active = index;
            }
        }
        // `<base>-<role>`: two variants of one screen can never share an id, so a gesture begun under one is ended by
        // the other being shown (every gate compares the screen's id).
        if (active == roles.size() || id.size() <= role.size() + 1 || !id.ends_with(role) || id[id.size() - role.size() - 1] != '-') {
            return err(SchemaError::RoleInconsistent);
        }
        const auto lacksRole = [active](const CompiledNode& node) noexcept {
            return node.gate != 0 && ((node.gate >> active) & 1U) == 0;
        };
        for (const std::span<const CompiledNode> held : {nodes, mirroredNodes}) {
            for (const CompiledNode& node : held) {
                const bool undeclared = roles.size() < 8 && (node.gate >> roles.size()) != 0;
                if (lacksRole(node) || undeclared || (node.gate != 0 && !mayBeRoleGated(node.payload))) {
                    return err(SchemaError::RoleInconsistent);
                }
            }
        }
    }

    if (approvedThemes.size() > maxApprovedThemes) {
        return err(SchemaError::TooManyApprovedThemes);
    }
    for (std::size_t index = 0; index < approvedThemes.size(); ++index) {
        const ThemeApproval& approval = approvedThemes[index];
        if (approval.id.empty()) {
            return err(SchemaError::EmptyApprovedThemeId);
        }
        if (!isThemeId(approval.id)) {
            return err(SchemaError::MalformedApprovedThemeId);
        }
        if (approval.packageSha256 == evidence::Digest{}) {
            return err(SchemaError::EmptyApprovedThemeDigest);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (approvedThemes[earlier].id == approval.id) {
                return err(SchemaError::DuplicateApprovedTheme);
            }
        }
    }

    if (approvedIconPackages.size() > maxApprovedIconPackages) {
        return err(SchemaError::TooManyApprovedIconPackages);
    }
    for (std::size_t index = 0; index < approvedIconPackages.size(); ++index) {
        const IconPackageApproval& approval = approvedIconPackages[index];
        if (approval.packageId.empty() || approval.packageSha256 == evidence::Digest{}) {
            return err(SchemaError::InvalidIconApproval);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (approvedIconPackages[earlier].packageId == approval.packageId) {
                return err(SchemaError::InvalidIconApproval);
            }
        }
    }

    for (std::size_t index = 0; index < nodes.size(); ++index) {
        const CompiledNode& node = nodes[index];
        // See validatePayload()'s rationale: GCC 16.1 under UBSan rejects std::get_if over a
        // subobject of an external inline variable during constant evaluation. Generated screens
        // have exactly that storage shape, so inspect an automatic copy throughout this iteration.
        const NodePayload payload = node.payload;

        if (const auto* icon = std::get_if<IconSpec>(&payload)) {
            if (approvedIconPackages.empty()) {
                return err(SchemaError::MissingIconPackageApproval);
            }
            if (node.bounds.width > maxIconExtent || node.bounds.height > maxIconExtent || icon->rects.size() > maxIconRects) {
                return err(SchemaError::IconTooLarge);
            }
            for (const IconRect& rect : icon->rects) {
                if (rect.width == 0 || rect.height == 0 || rect.x + rect.width > node.bounds.width || rect.y + rect.height > node.bounds.height) {
                    return err(SchemaError::IconGeometryOutsideNode);
                }
            }
        }

        if (const auto* status = std::get_if<DeviceStatusSpec>(&payload)) {
            if (approvedIconPackages.empty()) {
                return err(SchemaError::MissingIconPackageApproval);
            }
            // The symbol area of `deviceStatusIconArea()` and the word beside it, computed wide: the bounds
            // come from a file and have not been shown to be on the surface here.
            const std::int64_t side = static_cast<std::int64_t>(node.bounds.height) - 2 * choiceInset;
            const std::int64_t word = static_cast<std::int64_t>(node.bounds.width) - node.bounds.height - choiceInset;
            for (const DeviceStatusSymbol& symbol : status->symbols) {
                if (symbol.width > maxIconExtent || symbol.height > maxIconExtent || symbol.rects.size() > maxIconRects) {
                    return err(SchemaError::IconTooLarge);
                }
                if (symbol.width == 0 || symbol.height == 0 || symbol.width > side || symbol.height > side || word <= 0) {
                    return err(SchemaError::DeviceSymbolDoesNotFit);
                }
                for (const IconRect& rect : symbol.rects) {
                    if (rect.width == 0 || rect.height == 0 || rect.x + rect.width > symbol.width || rect.y + rect.height > symbol.height) {
                        return err(SchemaError::IconGeometryOutsideNode);
                    }
                }
            }
        }

        if (const auto* choice = std::get_if<ChoiceSpec>(&payload);
            choice != nullptr && optionCount(*choice) >= 1 && optionCount(*choice) <= maxChoiceOptions) {
            // Every cell, so a press target and its marks are never smaller than they are drawn.
            for (std::size_t option = 0; option < optionCount(*choice); ++option) {
                const NodeRect cell = choiceCell(*choice, node.bounds, option);
                if (cell.width < choiceCellWidth(choice->kind) || cell.height < choiceCellHeight) {
                    return err(SchemaError::ChoiceCellTooSmall);
                }
            }
        }

        if (const auto* range = std::get_if<RangeSpec>(&payload); range != nullptr && !rangeFits(*range, node.bounds)) {
            return err(SchemaError::RangeTooSmall);
        }

        // Only a Stepper repeats among the range controls: a drag has no repetition to define.
        if (const auto* range = std::get_if<RangeSpec>(&payload);
            range != nullptr && (!repeatConsistent(range->repeat) || (range->kind != RangeKind::Stepper && range->repeat.active()))) {
            return err(SchemaError::RepeatInvalid);
        }

        if (const auto* button = std::get_if<IconButtonSpec>(&payload); button != nullptr && !toWire(button->placement).empty()) {
            if (approvedIconPackages.empty()) {
                return err(SchemaError::MissingIconPackageApproval);
            }
            if (button->iconWidth > maxIconExtent || button->iconHeight > maxIconExtent || button->rects.size() > maxIconRects) {
                return err(SchemaError::IconTooLarge);
            }
            if (!iconButtonFits(*button, node.bounds)) {
                return err(SchemaError::IconButtonTooSmall);
            }
            for (const IconRect& rect : button->rects) {
                if (rect.width == 0 || rect.height == 0 || rect.x + rect.width > button->iconWidth || rect.y + rect.height > button->iconHeight) {
                    return err(SchemaError::IconGeometryOutsideNode);
                }
            }
        }

        if (const auto* date = std::get_if<DateTimeSpec>(&payload); date != nullptr && !dateTimeFits(date->kind, node.bounds)) {
            return err(SchemaError::DateTimeTooSmall);
        }

        if (const auto* keyboard = std::get_if<KeyboardSpec>(&payload); keyboard != nullptr) {
            bool aimed = false;
            for (const CompiledNode& other : nodes) {
                const NodePayload target = other.payload;
                // A text field takes any keyboard; a quantity only a keypad (#541), checked with the quantity.
                aimed = aimed
                        || (other.id == keyboard->target
                            && (std::holds_alternative<TextInputSpec>(target)
                                || (std::holds_alternative<QuantitySpec>(target) && keyboard->kind != KeypadKeys::Layout)));
            }
            if (!aimed) {
                return err(SchemaError::KeyboardTargetNotAField);
            }
            for (const KeyboardLocale& keys : keyboard->locales) {
                for (std::size_t key = 0; key < keys.keys.size(); ++key) {
                    const NodeRect cell = keyboardCell(keys, node.bounds, key);
                    if (cell.width < choiceCellHeight || cell.height < choiceCellHeight) {
                        return err(SchemaError::KeyboardKeyTooSmall);
                    }
                }
            }
        }

        if (const auto* group = std::get_if<ButtonGroupSpec>(&payload); group != nullptr && buttonGroupShaped(group->keys.size(), group->columns)) {
            for (std::size_t key = 0; key < group->keys.size(); ++key) {
                const NodeRect cell = buttonGroupCell(*group, node.bounds, key);
                if (cell.width < choiceCellHeight || cell.height < choiceCellHeight) {
                    return err(SchemaError::ButtonGroupKeyTooSmall);
                }
            }
        }

        if (const auto* dialog = std::get_if<DialogSpec>(&payload); dialog != nullptr && !dialogFits(*dialog, node.bounds)) {
            return err(SchemaError::DialogTooSmall);
        }
        if (const auto* limit = std::get_if<LimitSpec>(&payload); limit != nullptr && !limitFits(*limit, node.bounds)) {
            return err(SchemaError::LimitTooSmall);
        }
        if (const auto* sweep = std::get_if<SweepSpec>(&payload); sweep != nullptr && validatePayload(payload).has_value() && !sweepFits(*sweep, node.bounds)) {
            return err(SchemaError::SweepTooSmall);
        }
        if (const auto* quantity = std::get_if<QuantitySpec>(&payload); quantity != nullptr) {
            if (!quantityFits(node.bounds)) {
                return err(SchemaError::QuantityTooSmall);
            }
            // Exactly one keypad, offering the separator key exactly when the template has a fraction.
            std::size_t keypads = 0;
            bool        fitting = true;
            for (const CompiledNode& other : nodes) {
                const NodePayload keys = other.payload;
                if (const auto* keypad = std::get_if<KeyboardSpec>(&keys); keypad != nullptr && keypad->target == node.id) {
                    ++keypads;
                    fitting = fitting && keypad->kind == (quantity->fractionDigits == 0 ? KeypadKeys::Digits : KeypadKeys::DigitsDecimal);
                }
            }
            if (keypads != 1 || !fitting) {
                return err(SchemaError::QuantityKeypad);
            }
        }

        if (const auto* menu = std::get_if<MenuSpec>(&payload); menu != nullptr && validatePayload(payload).has_value()) {
            if (menu->rows != menuRows(menu->itemKeys.size(), node.bounds.height)) {
                return err(SchemaError::MenuInconsistent);
            }
            if (!menuFits(*menu, node.bounds)) {
                return err(SchemaError::MenuTooSmall);
            }
        }
        if (const auto* card = std::get_if<CardSpec>(&payload); card != nullptr && !cardFits(*card, node.bounds)) {
            return err(SchemaError::CardTooSmall);
        }
        if (const auto* paged = std::get_if<PagedSpec>(&payload); paged != nullptr && validatePayload(payload).has_value()) {
            if (!pagedFits(*paged, node.bounds)) {
                return err(SchemaError::PagedTooSmall);
            }
            for (std::size_t earlier = 0; earlier < index; ++earlier) {
                const NodePayload before = nodes[earlier].payload;
                if (std::holds_alternative<PagedSpec>(before) || std::holds_alternative<DrawerSpec>(before)) {
                    return err(SchemaError::PagedInconsistent);  // one a screen (ADR-070, ADR-072)
                }
            }
        }
        // A drawer names itself, and its content names it: each lies in its rectangle and may be hidden.
        if (std::holds_alternative<DrawerSpec>(payload) && (node.page.owner != index + 1U || node.page.child != drawerChild)) {
            return err(SchemaError::PageGuardInconsistent);
        }
        if (node.page.inDrawer()) {
            if (node.page.owner > index + 1U) {
                return err(SchemaError::PageGuardInconsistent);
            }
            const CompiledNode& holder  = nodes[node.page.owner - 1U];
            const NodePayload   holding = holder.payload;
            if (!std::holds_alternative<DrawerSpec>(holding) || node.bounds.x < holder.bounds.x || node.bounds.y < holder.bounds.y
                || node.bounds.x + node.bounds.width > holder.bounds.x + holder.bounds.width
                || node.bounds.y + node.bounds.height > holder.bounds.y + holder.bounds.height) {
                return err(SchemaError::PageGuardInconsistent);
            }
            const auto* dropdown = std::get_if<SelectionSpec>(&payload);
            if (node.page.owner != index + 1U && (!mayBeHidden(payload) || (dropdown != nullptr && dropdown->kind == SelectionKind::Dropdown))) {
                return err(SchemaError::PageGuardInconsistent);
            }
        } else if (node.page.owner != 0) {
            if (node.page.owner > index) {
                return err(SchemaError::PageGuardInconsistent);
            }
            const CompiledNode& holder  = nodes[node.page.owner - 1U];
            const NodePayload   holding = holder.payload;
            const auto*         paged   = std::get_if<PagedSpec>(&holding);
            if (paged == nullptr || node.page.child >= pageCount(*paged) || !mayBeHidden(payload)) {
                return err(SchemaError::PageGuardInconsistent);
            }
            const NodeRect body = pagedBody(paged->kind, holder.bounds);
            if (node.bounds.x < body.x || node.bounds.y < body.y || node.bounds.x + node.bounds.width > body.x + body.width
                || node.bounds.y + node.bounds.height > body.y + body.height) {
                return err(SchemaError::PageGuardInconsistent);
            }
        } else if (node.page.child != 0) {
            return err(SchemaError::PageGuardInconsistent);
        }

        if (const auto* selection = std::get_if<SelectionSpec>(&payload);
            selection != nullptr && selectionRowsConsistent(selection->kind, selection->visibleRows)) {
            if (selection->kind == SelectionKind::Dropdown) {
                const auto placed = dropdownPopup(node.bounds, selection->keys.size(), selection->visibleRows, surfaceHeight);
                if (!placed.has_value() || *placed != selection->popup) {
                    return err(SchemaError::SelectionPopupMisplaced);
                }
                // The part of the covering rule a package can be checked for; the compiler also keeps
                // the list off every node with a golden reference, which a package does not record.
                for (const CompiledNode& other : nodes) {
                    if (&other != &node && !layerMayCover(other.payload) && sharesPixel(selection->popup, other.bounds)) {
                        return err(SchemaError::SelectionPopupCovers);
                    }
                }
            }
            if (!selectionFits(*selection, node.bounds)) {
                return err(SchemaError::SelectionTooSmall);
            }
        }

        // Only a payload `validatePayload()` accepts is measured: the geometry assumes its bounded values,
        // and any other is refused by that function below.
        // One switcher a screen, a drawer counted among them (ADR-072); nothing painted after a drawer's content
        // may lie over it, since a drawer is drawn where it stands in the order.
        if (std::holds_alternative<DrawerSpec>(payload)) {
            for (std::size_t other = 0; other < nodes.size(); ++other) {
                const NodePayload beside = nodes[other].payload;
                if (other != index && (std::holds_alternative<PagedSpec>(beside) || std::holds_alternative<DrawerSpec>(beside))) {
                    return err(SchemaError::PagedInconsistent);
                }
                if (other != index && !layerMayCover(beside) && sharesPixel(node.bounds, nodes[other].bounds)) {
                    return err(SchemaError::PageGuardInconsistent);
                }
                if (other > index && nodes[other].page.owner != index + 1U && sharesPixel(node.bounds, nodes[other].bounds)) {
                    return err(SchemaError::PageGuardInconsistent);
                }
            }
        }
        // One `Toast` a screen, in no page; it shares pixels only with static content, and nothing painted after it
        // shares one at all (ADR-074).
        if (std::holds_alternative<ToastSpec>(payload)) {
            if (node.page.owner != 0 || node.bounds.width <= 2 * noticeInsetX || node.bounds.height <= 2 * noticeInsetY) {
                return err(SchemaError::ToastPlacement);
            }
            for (std::size_t other = 0; other < nodes.size(); ++other) {
                const NodePayload beside = nodes[other].payload;
                if (other == index) {
                    continue;
                }
                if (std::holds_alternative<ToastSpec>(beside)
                    || (sharesPixel(node.bounds, nodes[other].bounds) && (other > index || !noticeMayCover(beside)))) {
                    return err(SchemaError::ToastPlacement);
                }
            }
        }
        if (const auto* confirm = std::get_if<ConfirmSpec>(&payload); confirm != nullptr && !confirmFits(confirm->mode, node.bounds)) {
            return err(SchemaError::ConfirmTooSmall);
        }
        // One lock a screen, and nothing shares a pixel with it, so a locked state never hides anything (ADR-083). A
        // container's own ground painted before it is the one exception.
        if (std::holds_alternative<ScreenLockSpec>(payload)) {
            if (!lockFits(node.bounds)) {
                return err(SchemaError::LockTooSmall);
            }
            for (std::size_t other = 0; other < nodes.size(); ++other) {
                const NodePayload beside = nodes[other].payload;
                if (other != index
                    && (std::holds_alternative<ScreenLockSpec>(beside)
                        || (sharesPixel(node.bounds, nodes[other].bounds)
                            && (other > index || !(std::holds_alternative<PanelSpec>(beside) || std::holds_alternative<CardSpec>(beside)))))) {
                    return err(SchemaError::LockCovered);
                }
            }
        }
        // One banner a screen, and nothing shares a pixel with the patient's identity (ADR-082): neither painted over it nor under it, except
        // a container's own ground painted before it.
        if (const auto* banner = std::get_if<PatientBannerSpec>(&payload); banner != nullptr && validatePayload(payload).has_value()) {
            if (!patientBannerFits(*banner, node.bounds)) {
                return err(SchemaError::PatientBannerTooSmall);
            }
            for (std::size_t other = 0; other < nodes.size(); ++other) {
                const NodePayload beside = nodes[other].payload;
                if (other != index && std::holds_alternative<PatientBannerSpec>(beside)) {
                    return err(SchemaError::PatientBannerCovered);
                }
                if (other != index && sharesPixel(node.bounds, nodes[other].bounds)
                    && (other > index || !(std::holds_alternative<PanelSpec>(beside) || std::holds_alternative<CardSpec>(beside)))) {
                    return err(SchemaError::PatientBannerCovered);
                }
            }
        }
        const bool measurable = (std::holds_alternative<ScalarSpec>(payload) || std::holds_alternative<ScaleSpec>(payload)) && validatePayload(payload).has_value();
        if (const auto* scalar = std::get_if<ScalarSpec>(&payload); scalar != nullptr && measurable && !scalarFits(*scalar, node.bounds)) {
            return err(SchemaError::ScalarTooSmall);
        }
        if (const auto* activity = std::get_if<ActivityIndicatorSpec>(&payload); activity != nullptr && scalarCircle(node.bounds).radius < 8) {
            return err(SchemaError::ScalarTooSmall);
        }
        if (const auto* alarm = std::get_if<AlarmSpec>(&payload); alarm != nullptr && validatePayload(payload).has_value() && !alarmFits(*alarm, node.bounds)) {
            return err(SchemaError::AlarmTooSmall);
        }
        if (std::holds_alternative<ParameterTileSpec>(payload) && !parameterTileFits(node.bounds)) {
            return err(SchemaError::ParameterTileTooSmall);
        }
        if (const auto* scale = std::get_if<ScaleSpec>(&payload); scale != nullptr && measurable) {
            if (!scaleFits(*scale, node.bounds)) {
                return err(SchemaError::ScalarTooSmall);
            }
            for (std::size_t tick = 0; tick < scale->ticks.size(); ++tick) {
                if (!scaleTickAgrees(*scale, node.bounds, tick)) {
                    return err(SchemaError::ScaleTicksInvalid);
                }
            }
        }

        if (const auto* chart = std::get_if<ChartSpec>(&payload); chart != nullptr && validatePayload(payload).has_value()) {
            const bool trend = chart->kind == ChartKind::TrendChart;
            const NodeRect placed = trend ? trendPlot(node.bounds, !chart->markerKeys.empty(), chart->labelWidth) : chartPlot(chart->kind, node.bounds);
            if (chart->plot != placed || !chartFits(*chart)
                || (trend && (node.bounds.width < 2 * chart->dateWidth + trendLabelGap || trendEventLabel(*chart, node.bounds, 0).width < trendLabelMinimum))) {
                return err(SchemaError::ChartTooSmall);
            }
            const auto agree = [&node](std::span<const ChartTick> ticks, std::int64_t count, std::uint8_t digits, const auto& placeOf) noexcept {
                if (count <= 0 || ticks.size() != static_cast<std::size_t>(count) + 1) {
                    return false;
                }
                for (std::size_t tick = 0; tick < ticks.size(); ++tick) {
                    if (!chartTickAgrees(ticks[tick], placeOf(static_cast<std::int64_t>(tick)), digits, node.bounds)) {
                        return false;
                    }
                }
                return true;
            };
            const bool yAgree = agree(chart->yTicks, chartYDivisions(*chart), chart->yFractionDigits, [chart](std::int64_t step) noexcept {
                return chartYTickPlace(*chart, step);
            });
            const bool xAgree = chart->kind == ChartKind::BarChart
                                    ? chart->xTicks.empty()
                                    : trend ? trendTicksAgree(*chart, node.bounds)
                                            : agree(chart->xTicks, chartXDivisions(*chart), chart->xFractionDigits, [chart](std::int64_t step) noexcept {
                                                  return chartXTickPlace(*chart, step);
                                              });
            if (!yAgree || !xAgree) {
                return err(SchemaError::ChartTicksInvalid);
            }
        }

        if (const auto* table = std::get_if<TableSpec>(&payload); table != nullptr && tableShaped(*table) && !tableFits(*table, node.bounds)) {
            return err(SchemaError::TableTooSmall);
        }

        if (const std::uint8_t fontIndex = fontIndexOf(payload); fontIndex != 0 && fontIndex >= fontSheet.fonts.size()) {
            return err(SchemaError::UnknownFontIndex);
        }
        if (approvedTextPackages.empty() && needsTextPackageApproval(payload)) {
            return err(SchemaError::MissingTextPackageApproval);
        }

        if (node.id.empty()) {
            return err(SchemaError::EmptyNodeId);
        }
        // Quadratic, and deliberately so: a screen holds tens of nodes, `constexpr` evaluation has
        // no allocator, and a sorted copy would need one. The alternative is not checking.
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (nodes[earlier].id == node.id) {
                return err(SchemaError::DuplicateNodeId);
            }
        }
        if (node.bounds.width <= 0 || node.bounds.height <= 0) {
            return err(SchemaError::DegenerateBounds);
        }
        if (!containedBy(node.bounds, surfaceWidth, surfaceHeight)) {
            return err(SchemaError::BoundsOutsideSurface);
        }
        if (const auto validPayload = validatePayload(payload); !validPayload.has_value()) {
            return validPayload;
        }
        if (const auto* mark = std::get_if<MarkSpec>(&payload); mark != nullptr && mark->columns > 0 && mark->rows > 0
            && (mark->modulePixels == 0 || mark->modulePixels > markModulePixels(mark->kind, mark->columns, mark->rows, node.bounds))) {
            return err(SchemaError::MarkTooSmall);
        }
        // A selector's image is approved like an `Image`'s, fills the node above the caption band at one pixel a
        // pixel, and holds every region whole (#549). Subtracted rather than added: the extents come from a file.
        if (const auto* selector = std::get_if<RegionSelectorSpec>(&payload); selector != nullptr) {
            const auto approval = std::ranges::find_if(approvedImagePackages, [selector](const ImagePackageApproval& candidate) {
                return candidate.packageId == selector->image;
            });
            if (approval == approvedImagePackages.end()) {
                return err(SchemaError::MissingImagePackageApproval);
            }
            if (approval->width != static_cast<std::uint32_t>(node.bounds.width) || node.bounds.height <= regionCaptionHeight
                || approval->height != static_cast<std::uint32_t>(node.bounds.height - regionCaptionHeight)) {
                return err(SchemaError::ImageExtentMismatch);
            }
            const std::int64_t imageWidth  = node.bounds.width;
            const std::int64_t imageHeight = node.bounds.height - regionCaptionHeight;
            for (const RegionHit& region : selector->regions) {
                if (region.width > imageWidth - region.x || region.height > imageHeight - region.y) {
                    return err(SchemaError::RegionOutsideImage);
                }
            }
        }
        if (const auto* image = std::get_if<ImageSpec>(&payload); image != nullptr) {
            const auto approval = std::ranges::find_if(approvedImagePackages, [image](const ImagePackageApproval& candidate) {
                return candidate.packageId == image->source;
            });
            if (approval == approvedImagePackages.end()) {
                return err(SchemaError::MissingImagePackageApproval);
            }
            if (approval->width != static_cast<std::uint32_t>(node.bounds.width) || approval->height != static_cast<std::uint32_t>(node.bounds.height)) {
                return err(SchemaError::ImageExtentMismatch);
            }
        }
    }

    if (showsPatientData && std::ranges::none_of(nodes, [](const CompiledNode& node) {
            return std::holds_alternative<PatientBannerSpec>(node.payload);
        })) {
        return err(SchemaError::PatientBannerMissing);
    }

    if (budget.maxVertices > mdux::draw::maxIndexableVertices) {
        return err(SchemaError::BudgetExceedsIndexWidth);
    }
    // A screen with nothing to draw may carry an empty budget; one with nodes may not, because the
    // first rectangle it records would be refused and the frame would silently be blank.
    if (!nodes.empty() && (budget.maxVertices == 0 || budget.maxIndices == 0 || budget.maxCommands == 0)) {
        return err(SchemaError::EmptyBudget);
    }

    // The focus order names nodes of this screen, each once, in groups that are contiguous runs.
    for (std::size_t index = 0; index < focusOrder.size(); ++index) {
        if (!holdsNode(focusOrder[index].nodeId)) {
            return err(SchemaError::FocusInconsistent);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (focusOrder[earlier].nodeId == focusOrder[index].nodeId) {
                return err(SchemaError::FocusInconsistent);
            }
        }
        const std::uint8_t previous = index == 0 ? std::uint8_t{0} : focusOrder[index - 1].group;
        if (focusOrder[index].group < previous || focusOrder[index].group > previous + (index == 0 ? 0 : 1)) {
            return err(SchemaError::FocusInconsistent);
        }
    }
    if (!initialFocus.empty() && !holdsNode(initialFocus)) {
        return err(SchemaError::FocusInconsistent);
    }
    for (const std::span<const FocusNeighbours> table : {neighbours, mirroredNeighbours}) {
        for (const FocusNeighbours& stop : table) {
            if (!holdsNode(stop.nodeId)) {
                return err(SchemaError::FocusInconsistent);
            }
            for (const std::uint16_t next : stop.towards) {
                if (next != noFocusNeighbour && next >= table.size()) {
                    return err(SchemaError::FocusInconsistent);
                }
            }
        }
    }

    // A required-slot list is the screen's own value-reading nodes, each once and in node order (ADR-094): the
    // list is derived, so one that names another node, another binding, or leaves a node out is not this screen's.
    if (!requiredSlots.empty()) {
        std::size_t next = 0;
        for (const CompiledNode& node : nodes) {
            // An automatic copy, as in the payload loop above: `slotKindOf()` asks `std::get_if`, which GCC under
            // `-fsanitize=null` does not evaluate at compile time over a generated screen's own node (#653).
            const NodePayload             payload = node.payload;
            const std::optional<SlotKind> kind    = slotKindOf(payload);
            if (!kind.has_value()) {
                continue;
            }
            if (next >= requiredSlots.size() || requiredSlots[next].nodeId != node.id || requiredSlots[next].kind != *kind) {
                return err(SchemaError::RequiredSlotsInconsistent);
            }
            ++next;
        }
        if (next != requiredSlots.size()) {
            return err(SchemaError::RequiredSlotsInconsistent);
        }
    }

    if (!mirroredNodes.empty() || direction != LayoutDirection::LeftToRight) {
        const bool forward = direction == LayoutDirection::LeftToRight;
        if (mirroredNodes.size() != nodes.size()) {
            return err(SchemaError::MirroredLayoutInconsistent);
        }
        for (std::size_t index = 0; index < nodes.size(); ++index) {
            const CompiledNode& left  = forward ? nodes[index] : mirroredNodes[index];
            const CompiledNode& right = forward ? mirroredNodes[index] : nodes[index];
            if (!isMirrorOf(left, right, surfaceWidth)) {
                return err(SchemaError::MirroredLayoutInconsistent);
            }
        }
    }

    return {};
}

}  // namespace mdux::medui
