// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-16
//
// MduX — mdux.tools.medui.semantic
// Role: Build-time semantic analysis for parsed `.medui` screens.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read the medui-authoring skill and ADR-026 before adding a ComponentRule. Wrong kind (MEDUI-E033) and non-member
//      (MEDUI-E034) are distinct failures; merging them loses the author's fix hint.
//
// This stage validates the component dictionary, field value domains, and external names but
// deliberately does not substitute them. The AST remains the author's unresolved description;
// later compiler stages receive it only after this result is successful and perform layout and
// emission against their own governed inputs.

module;

export module mdux.tools.medui.semantic;

import std;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.ast;

export namespace mdux::tools::medui {

/// The syntactic value form one component field admits during semantic analysis.
enum class FieldDomain : std::uint8_t {
    Identifier,
    Size,
    Point,
    String,
    TextKey,
    TextKeyList,
    ColorToken,
    ColorTokenList,
    ImageRef,
    Number,
    /// An identifier that must also be a member of a closed set the shared contract enumerates.
    /// Kind and membership are separate failures: a wrong kind is `MEDUI-E033`, a non-member
    /// `MEDUI-E034`, and an author fixes them differently.
    ClockFormatName,
    SystemEventName,
    /// Local extension (A2-DRAFT-E10): the closed set `device_status`.
    DeviceStatusName,
    /// Local extension (A2-DRAFT-E10): a non-empty list of `icon("ID")`, one per state.
    IconRefList,
    /// Local extension (A2-DRAFT-E11): a non-empty list of members of the closed set `patient_field`.
    PatientFieldList,
    /// Local extension (A2-DRAFT-E9): the closed set `duration_format`, `MinutesSeconds | HoursMinutesSeconds`.
    DurationFormatName,
    /// Local extension (A2-DRAFT-A6): logical placement on the cross axis, `Start | Center | End`.
    /// Never left/right, so a mirrored layout (F5) needs no re-authoring.
    AlignName,
    /// Local extension (A2-DRAFT-A6): main-axis distribution of a container's flow children.
    DistributeName,
    /// Local extension (A2-DRAFT-A6): vertical placement inside an `Overlay`.
    VerticalAlignName,
    /// Local extension (A2-DRAFT-C1): what a `Paragraph` does with a text too long for it.
    OverflowName,
    /// Local extension (A2-DRAFT-C1): the axis of a `Divider`; `Horizontal` when omitted.
    OrientationName,
    /// Local extension (A2-DRAFT-C2): `icon("ID")`, a symbol of an approved symbol package.
    IconRef,
    /// Local extension (A2-DRAFT-B2): `unit("ID")`, a unit of the recipe's baked unit table.
    UnitRef,
    /// Local extension (A2-DRAFT-B2): an integer or decimal literal, signed, in the units of `unit`.
    Quantity,
    /// Local extension (A2-DRAFT-B2): what a `Stepper` does at an end, `Stop | Wrap`.
    WrapName,
    /// Local extension (A2-DRAFT-F2): `Theme.Typography.<Role>`, a governed typography role.
    TypographyToken,
    /// Local extension (A2-DRAFT-B3): whether an `OptionList` takes one entry or several.
    SelectionName,
    /// Local extension (A2-DRAFT-B4): where an `IconButton` puts its label, `Below | End`.
    LabelPlacementName,
    /// Local extension (A2-DRAFT-B4): whether a held press repeats, `None | Repeat`.
    RepeatName,
    /// Local extension (A2-DRAFT-B4): `N ms`, `N s`, `N min` or `N h`.
    Duration,
    /// Local extension (A2-DRAFT-C3): a non-empty list of `zone(LOW, HIGH, Theme.Colors.<Token>)`.
    ZoneList,
    /// Local extension (A2-DRAFT-E13): a non-empty list of `region("ID", Xpx, Ypx, Wpx, Hpx, "REQUIREMENT")`.
    RegionList,
    /// Local extension (A2-DRAFT-C3): a whole number of degrees, 0 or more.
    Degrees,
    /// Local extension (A2-DRAFT-C3): `Linear | Radial`.
    ScaleShapeName,
    /// Local extension (A2-DRAFT-C3): `None | Major`.
    ScaleLabelsName,
    /// Local extension (A2-DRAFT-C4): `None | Major | MajorMinor`.
    ChartGridName,
    /// Local extension (A2-DRAFT-E7): `None | Calibrated`.
    WaveformGridName,
    /// Local extension (A2-DRAFT-C5): a cell kind, `Text | Numeric | State`.
    CellKindName,
    /// Local extension (A2-DRAFT-C5): a non-empty list of cell kinds, one per column.
    CellKindList,
    /// Local extension (A2-DRAFT-C5): a non-empty list of quoted strings.
    StringList,
    /// Local extension (A2-DRAFT-C6): `L | M | Q | H`.
    QrCorrectionName,
    /// Local extension (A2-DRAFT-C6): `Code128 | GS1_128`.
    SymbologyName,
    /// Local extension (A2-DRAFT-B5): `kbd("ID")`, a keyboard layout the recipe lists per locale.
    KeyboardRef,
    /// Local extension (A2-DRAFT-B5): `Digits | DigitsDecimal | DigitsSign`.
    KeypadKeysName,
    /// Local extension (A2-DRAFT-B5): `Plain | Masked`.
    MaskName,
    /// Local extension (A2-DRAFT-B6): a `YYYY-MM-DD` date of the proleptic Gregorian calendar.
    DateLiteral,
    /// Local extension (#531): how a pager shows a page change, `Fade`.
    TransitionName,
    /// Local extension (#531): `Linear | EaseIn | EaseOut | EaseInOut`.
    EasingName,
    /// Local extension (#529): `screen("ID")`, or `Next | Previous | Back`.
    NavigationName,
    /// Local extension (#533): the closed `dialog_buttons` set, `Ok | OkCancel | YesNo | ConfirmCancel`.
    DialogButtonsName,
    /// Local extension (#534): the closed `edge` set, `Start | End`.
    DrawerEdgeName,
    ConfirmModeName,  ///< a `ConfirmAction`'s `mode` (#540)
    LockModeName,       ///< a `ScreenLock`'s `mode` (#548)
    UnlockGestureName,  ///< a `ScreenLock`'s `unlock` (#548)
    QuantityConfirmName,  ///< a `QuantityInput`'s `confirm` (#541)
    /// Local extension (#532): `Theme.Stroke.<Token>`, a governed stroke width.
    StrokeToken,
    /// Local extension (#534): `[screen("ID"), ...]`, one screen per item of a `Menu`.
    ScreenRefList,
};

/// One field admitted by a component and the value form that field accepts.
struct FieldRule {
    /// Field spelling from the canonical component dictionary.
    std::string_view name;
    /// Whether every instance of the component must carry this field.
    bool required{false};
    /// Syntactic value form accepted for this field.
    FieldDomain domain{FieldDomain::Identifier};
};

/// One component and its complete closed set of fields.
struct ComponentRule {
    /// Component spelling from the canonical component dictionary.
    std::string_view name;
    /// Complete required and optional field set for the component.
    std::span<const FieldRule> fields;
};

/**
 * @brief The closed component dictionary implemented by this semantic stage.
 *
 * Exposed so the pinned shared-conformance test can compare the transcription with the contract
 * it implements. Consumers should still treat Compliatory/MedUI as the canonical definition.
 */
[[nodiscard]] std::span<const ComponentRule> componentDictionary() noexcept;

/**
 * @brief Whether a caller is entitled to skip the locale-completeness check.
 *
 * The default is the one that fails closed. An empty `textPackages` span under `Required` means an
 * approved set containing no locale, so every key is absent from all of them - which is what a
 * compile must see rather than a clean result.
 *
 * `Skipped` exists for one caller: `mdux-medui-check` validates a file that may belong to no recipe,
 * so there are no approved locales to check against and reporting every `t("STR-KEY")` as absent
 * would be a vacuous truth dressed as a finding. It is a *mode a caller asks for*, not a meaning
 * read into an empty span, because the second kind would hand every present and future caller a
 * silently weaker check with nothing in the result to say so.
 */
enum class LocalePolicy : std::uint8_t {
    Required,  ///< keys must resolve in every approved locale; no locales means none resolve
    Skipped,   ///< the caller has no approved locale set and accepts that keys go unchecked
};

/// The same request/inference distinction for `img()`, `template:` and `charset:` resource identifiers: a
/// caller with no baked-resource lists (a standalone file check with no recipe) asks for the check
/// to be skipped rather than seeing every reference reported as `MEDUI-E035`.
enum class ResourcePolicy : std::uint8_t {
    Required,  ///< resource identifiers must resolve against the supplied lists; empty lists mean none resolve
    Skipped,   ///< the caller has no recipe context and accepts that resource identifiers go unchecked
};

/**
 * @brief External name tables against which one screen is checked.
 *
 * Text packages are prevalidated, one per approved locale, with unique locale names. The
 * analyzer reads only each package's locale and run IDs. Theme tokens are full names such as
 * `Theme.Colors.Title`; their concrete colour values belong to the later emitter stage.
 *
 * `numericTemplateNames` and `imageIds` are the resolvable resource identifiers a `NumericDisplay`
 * `template:` and an `Image` `source:` may name (`spec/component-model.md`, "Resource identifiers").
 * An identifier outside them is `MEDUI-E035`, as is a `charset:` name outside `charsets`. All three empty means no resource resolves, which is the
 * fail-closed reading for a screen that declares none.
 */
struct SemanticInputs {
    std::span<const std::string_view>        themeTokens{};
    std::span<const mdux::text::TextPackage> textPackages{};
    std::span<const std::string_view>        numericTemplateNames{};
    std::span<const std::string_view>        imageIds{};
    /// The symbol ids of the approved symbol packages, which an `Icon` `icon:` names.
    std::span<const std::string_view>        iconIds{};
    /// The unit ids of the recipe's baked unit table, which a range control's `unit:` names.
    std::span<const std::string_view>        unitIds{};
    std::span<const std::string_view>        keyboardIds{};  ///< the `[keyboards]` layout ids of the recipe (#488)
    /// The character sets the product declares, by the name a `TextInput` `charset:` writes. A name
    /// outside them is `MEDUI-E035`, under the same `resources` policy as `imageIds`.
    std::span<const std::string_view>        charsets{};
    /// The closed role set of the recipe's `[roles]` (#550, ADR-085): the names an `@roles` may write. Empty means none
    /// resolves, under the same `resources` policy as `imageIds`.
    std::span<const std::string_view>        roleNames{};
    LocalePolicy                             locales{LocalePolicy::Required};
    ResourcePolicy                           resources{ResourcePolicy::Required};
};

/// Accumulated semantic diagnostics; an empty result admits the screen to the next stage.
struct SemanticResult {
    std::vector<mdux::tools::cli::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept {
        return diagnostics.empty();
    }
};

/**
 * @brief Validates component fields and values, theme tokens, and locale-complete text keys.
 *
 * Value ranges are checked here, before any layout arithmetic (MEDUI-DEC-015): every written integer
 * is at most 65535, `width`, `height`, surface dimensions, `columns` and `max_length` are at least 1,
 * and a `Fill` spacing is not a pixel size. An out-of-range value is `MEDUI-E033` at that value.
 * `@safety_critical` on a `Row` is `MEDUI-E037`.
 *
 * Diagnostics accumulate in source traversal order. The screen is never modified and resolved
 * values are not returned: successful semantic validation is a gate, not a substitution pass.
 */
[[nodiscard]] SemanticResult analyze(const ast::Screen& screen, std::string file, SemanticInputs inputs);

}  // namespace mdux::tools::medui
