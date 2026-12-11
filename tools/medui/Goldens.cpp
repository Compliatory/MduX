// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-17
//
// MduX — mdux.tools.medui.goldens
// Role: The `@safety_critical` annotation rules, the golden set they select, and the rule that nothing covers it.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// Compliance: ADR-012 What a compiled screen emits, and which parts are committed
// LLM: Read tests/medui/GoldenTests.cpp and ADR-011 first. One node yields at most one golden entry with merged checks,
//      and an empty requirement must still raise MEDUI-E070. checkCoveredNodes() (MEDUI-E072) mirrors the predicate in
//      collectGoldens(); change one and the other no longer agrees on which nodes are verified.

module;

module mdux.tools.medui.goldens;

import std;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.layout;
import mdux.tools.medui.semantic;
import mdux.medui.schema;
import mdux.verify;

namespace mdux::tools::medui {

namespace {

/// The one annotation that participates in the predicate. Others are carried by the AST and ignored
/// here; naming a rule for them would need a diagnostic code no accepted document has argued for.
constexpr std::string_view safetyCritical = "safety_critical";

/// The argument that lists the verifications a golden asks for.
constexpr std::string_view cvCheckArgument = "cv_check";

[[nodiscard]] const ast::Field* fieldFor(const ast::Node& node, std::string_view name) noexcept {
    const auto found = std::ranges::find(node.fields, name, &ast::Field::name);
    return found == node.fields.end() ? nullptr : &*found;
}

[[nodiscard]] const ast::Field* argumentFor(const ast::Annotation& annotation, std::string_view name) noexcept {
    const auto found = std::ranges::find(annotation.arguments, name, &ast::Field::name);
    return found == annotation.arguments.end() ? nullptr : &*found;
}

[[nodiscard]] bool isSafetyCritical(const ast::Annotation& annotation) noexcept {
    return annotation.name == safetyCritical;
}

/// Finds a component's field of one value domain, from the dictionary semantic analysis publishes.
///
/// The dictionary rather than a list of field names: `text` on a `Label` and `label` on a `Button`
/// are the same kind of thing, and a second list here would be one more place to forget a component.
[[nodiscard]] const ast::Field* fieldOfDomain(const ast::Node& node, FieldDomain domain) noexcept {
    const std::span<const ComponentRule> dictionary = componentDictionary();
    const auto                           component  = std::ranges::find(dictionary, node.component, &ComponentRule::name);
    if (component == dictionary.end()) {
        return nullptr;
    }
    for (const FieldRule& rule : component->fields) {
        if (rule.domain != domain) {
            continue;
        }
        if (const ast::Field* field = fieldFor(node, rule.name)) {
            return field;
        }
    }
    return nullptr;
}

/// Whether the component dictionary gives this component a `requirement:` field at all.
///
/// `Row` does not have one, and the dictionary is the pinned shared contract rather than something
/// this compiler may extend - so a container cannot carry `@safety_critical`, and the diagnostic
/// should say that rather than asking an author to add a field the language will then reject.
[[nodiscard]] bool admitsRequirement(const ast::Node& node) noexcept {
    const std::span<const ComponentRule> dictionary = componentDictionary();
    const auto                           component  = std::ranges::find(dictionary, node.component, &ComponentRule::name);
    if (component == dictionary.end()) {
        return false;
    }
    return std::ranges::any_of(component->fields, [](const FieldRule& rule) {
        return rule.name == "requirement";
    });
}

/// Whether `text` carries anything a requirement identifier could be. Blank is not traceable.
[[nodiscard]] bool isBlank(std::string_view text) noexcept {
    return std::ranges::all_of(text, [](unsigned char character) {
        return std::isspace(character) != 0;
    });
}

/// The text a golden pins, or empty when the node draws none - or draws one that varies.
///
/// Only a single static key qualifies. A list-valued field such as `StatusIndicator`'s `states:` is
/// deliberately not read: the state on screen is the varying part, and a golden that pinned one
/// would fail whenever the device showed another.
[[nodiscard]] std::string textKeyOf(const ast::Node& node) {
    // A word drawn in part of the node, not across it, is verified as that control's word (#449, #487),
    // not as the node's golden text: the verifier would otherwise be asked to look for it in the node.
    if (node.component == "Checkbox" || node.component == "ToggleButton" || node.component == "IconButton" || node.component == "ParameterTile"
        || node.component == "ConfirmAction") {  // its word changes once armed (#540)
        return {};
    }
    const ast::Field* field = fieldOfDomain(node, FieldDomain::TextKey);
    if (field == nullptr || field->value == nullptr || field->value->kind != ast::ValueKind::TextKey) {
        return {};
    }
    return field->value->text;
}

/// The colour token a golden pins, or empty when the node declares none - or declares several.
///
/// `StatusIndicator`'s `colors:` is a list, one per state, and which one is on screen is the
/// varying part. It is left unread for the same reason `states:` is: a golden pins the tint a
/// verifier can rely on, and a component that legitimately changes tint has none.
[[nodiscard]] std::string colorTokenOf(const ast::Node& node) {
    // A container's background lies under its children, which paint other colours inside the very
    // rectangle a golden would pin, so no single tint can be expected of it (A2-DRAFT-A6). It is
    // left empty, which makes `ColorHash` on a container refuse as underivable and leaves `Bounds`.
    // A tile paints its alarm mark and word beside its colour (#538): no single tint.
    if (node.component == "ParameterTile" || node.component == "Column" || node.component == "Grid" || node.component == "Overlay" || node.component == "Card"
        || node.component == "Tabs" || node.component == "Pager" || node.component == "Wizard") {
        return {};
    }
    // A chart paints its axes in one colour and each series in another (#491): no single tint.
    if (mdux::medui::chartKindFromWire(node.component).has_value()) {
        return {};
    }
    // Zone bands paint their own colours inside the node (#490), so it has no single tint either.
    if (std::ranges::any_of(node.fields, [](const ast::Field& field) { return field.name == "zones"; })) {
        return {};
    }
    const ast::Field* field = fieldOfDomain(node, FieldDomain::ColorToken);
    if (field == nullptr || field->value == nullptr || field->value->kind != ast::ValueKind::ColorToken) {
        return {};
    }
    return field->value->text;
}

/// Adds `check` unless it is already present. The list is short - two values exist - so a scan
/// costs less than the set that would replace it, and it keeps insertion order out of the result.
void addCheck(std::vector<CvCheck>& checks, CvCheck check) {
    if (std::ranges::find(checks, check) == checks.end()) {
        checks.push_back(check);
    }
}

/// Collects the checks one annotation asks for, failing loudly if validation was bypassed.
///
/// Accepts both `cv_check: [Bounds, ColorHash]` and the single-value `cv_check: Bounds`. The shared
/// language writes the list form and so does every example here; the single form is accepted because
/// it means one unambiguous thing, and rejecting it would need a diagnostic for a shape no author
/// could misread.
void collectAnnotationChecks(const ast::Annotation& annotation, std::vector<CvCheck>& into) {
    const ast::Field* argument = argumentFor(annotation, cvCheckArgument);
    if (argument == nullptr || argument->value == nullptr) {
        return;
    }

    const auto take = [&into](const ast::Value& value) {
        if (value.kind != ast::ValueKind::Identifier) {
            throw std::logic_error(std::format("goldens received a cv_check value that is not a name at line {}, column {}; "
                                               "validateSafetyAnnotations() is a required gate",
                                               value.position.line,
                                               value.position.column));
        }
        const std::optional<CvCheck> check = parseCvCheck(value.text);
        if (!check.has_value()) {
            throw std::logic_error(std::format("goldens received unknown cv_check '{}' at line {}, column {}; "
                                               "validateSafetyAnnotations() is a required gate",
                                               value.text,
                                               value.position.line,
                                               value.position.column));
        }
        addCheck(into, *check);
    };

    if (argument->value->kind == ast::ValueKind::List) {
        for (const std::shared_ptr<ast::Value>& element : argument->value->list) {
            if (element == nullptr) {
                throw std::logic_error("goldens received an empty cv_check element; validateSafetyAnnotations() is a required gate");
            }
            take(*element);
        }
        return;
    }
    take(*argument->value);
}

/// One pass over a parsed screen, applying the annotation rules.
class Validator {
public:
    explicit Validator(std::string file) : file_{std::move(file)} {}

    [[nodiscard]] SafetyResult run(const ast::Screen& screen) {
        for (const ast::Node& node : screen.nodes) {
            validateNode(node);
        }
        return SafetyResult{.diagnostics = std::move(diagnostics_)};
    }

private:
    void report(Code code, ast::Position position, std::string message) {
        diagnostics_.push_back(diagnose(code, file_, position.line, position.column, std::move(message)));
    }

    void validateNode(const ast::Node& node) {
        for (const ast::Annotation& annotation : node.annotations) {
            if (isSafetyCritical(annotation)) {
                validateAnnotation(node, annotation);
            }
        }
        for (const ast::Node& child : node.children) {
            validateNode(child);
        }
    }

    void validateAnnotation(const ast::Node& node, const ast::Annotation& annotation) {
        // An annotated container without a `background` is MEDUI-E012 at its component name, which the
        // semantic stage reports (MEDUI-DEC-011): it is a missing field, and every compile runs that
        // stage first.
        // Reported at the annotation rather than at the node: the annotation is the claim that
        // needs a requirement behind it, and the shared case pins that position.
        validateRequirement(node, annotation);
        validateColorHashIsDerivable(node, annotation);

        const ast::Field* argument = argumentFor(annotation, cvCheckArgument);
        if (argument == nullptr || argument->value == nullptr) {
            return;
        }
        if (argument->value->kind == ast::ValueKind::List) {
            for (const std::shared_ptr<ast::Value>& element : argument->value->list) {
                if (element != nullptr) {
                    validateCheckValue(*element);
                }
            }
            return;
        }
        validateCheckValue(*argument->value);
    }

    /**
     * @brief Requires something to trace the annotation to, not merely a field that exists.
     *
     * Presence alone was the first revision's rule and it was too weak: `requirement:` is a
     * `String` field, `Semantic.cpp`'s domain check accepts every quoted string including `""`, and
     * a safety-critical node whose requirement is the empty string is exactly the untraceable node
     * this rule exists to prevent. A blank value therefore reports `MEDUI-E070` as an absent one
     * does - the code means "carries no requirement", and an empty string carries none.
     *
     * The rule is enforced here rather than by tightening `FieldDomain::String`, because the
     * traceability requirement belongs to the annotation. `template:` and `source:` are the same
     * domain and are not the same claim.
     */
    void validateRequirement(const ast::Node& node, const ast::Annotation& annotation) {
        // A `Toast` may be neither annotated nor traced (MDUX-X044): asking it for a requirement would contradict that.
        if (node.component == "Toast") {
            return;
        }
        const ast::Field* requirement = fieldFor(node, "requirement");
        if (requirement != nullptr && requirement->value != nullptr && requirement->value->kind == ast::ValueKind::String
            && !isBlank(requirement->value->text)) {
            return;
        }

        // A container cannot satisfy this rule at all: the pinned dictionary gives `Row` no
        // `requirement:`, so saying "add requirement:" would send an author to a field the language
        // then rejects as unknown. Say what is actually wrong instead.
        if (!admitsRequirement(node)) {
            report(Code::SafetyCriticalWithoutRequirement,
                   annotation.position,
                   std::format("component '{}' takes no requirement in the shared component model, so it cannot be "
                               "@safety_critical; annotate the content it contains instead",
                               node.component));
            return;
        }
        report(Code::SafetyCriticalWithoutRequirement,
               annotation.position,
               requirement == nullptr ? std::format("component '{}' is annotated @safety_critical but declares no requirement", node.component)
                                      : std::format("component '{}' is annotated @safety_critical but its requirement is empty", node.component));
    }

    /**
     * @brief Refuses a `ColorHash` check on a node whose expected tint cannot be derived.
     *
     * `cvChecks` and `colorToken` are two halves of one claim: a verifier asked for `ColorHash`
     * reads the token to know what tint to expect. A `StatusIndicator` declares `colors:` as a list,
     * one per state, and a `Clock`, `Image` or `VulkanViewport` declares none at all - so a golden
     * over either would ask for a check with nothing to check it against.
     *
     * Rejecting is the fail-closed reading, and it is a decision this issue has to take rather than
     * defer, because the reference shape is frozen here for #16 and #197. The alternative - carrying
     * a per-state list of expected tints - is a genuine extension of the shape, and one both
     * consumers would have to agree to; it belongs with the components that would need it (#17),
     * not with a stage inventing a field ahead of them.
     */
    void validateColorHashIsDerivable(const ast::Node& node, const ast::Annotation& annotation) {
        const ast::Field* argument = argumentFor(annotation, cvCheckArgument);
        if (argument == nullptr || argument->value == nullptr || !colorTokenOf(node).empty()) {
            return;
        }

        const auto namesColorHash = [](const ast::Value& value) {
            return value.kind == ast::ValueKind::Identifier && parseCvCheck(value.text) == CvCheck::ColorHash;
        };

        const ast::Value* offending = nullptr;
        if (argument->value->kind == ast::ValueKind::List) {
            for (const std::shared_ptr<ast::Value>& element : argument->value->list) {
                if (element != nullptr && namesColorHash(*element)) {
                    offending = element.get();
                    break;
                }
            }
        } else if (namesColorHash(*argument->value)) {
            offending = argument->value.get();
        }

        if (offending != nullptr) {
            // A container's golden is its background and its children paint other colours inside it,
            // so the check does not apply to it: MEDUI-E073 (MEDUI-DEC-011). Another component with no
            // colour token keeps MEDUI-E071, which is what it reported before the contract named E073.
            const bool container = node.component == "Column" || node.component == "Grid" || node.component == "Overlay" || node.component == "Card"
                                   || node.component == "Tabs" || node.component == "Pager" || node.component == "Wizard";
            report(container ? Code::CvCheckNotApplicable : Code::UnknownCvCheck,
                   offending->position,
                   std::format("{} needs one declared colour token to compare against, and component '{}' declares "
                               "none that a golden could pin",
                               spell(CvCheck::ColorHash),
                               node.component));
        }
    }

    void validateCheckValue(const ast::Value& value) {
        if (value.kind != ast::ValueKind::Identifier) {
            // MEDUI-E033 rather than a new code: an annotation argument is an `ast::Field`, and
            // "a field value has the wrong semantic kind" is exactly what a quoted or numeric
            // cv_check is. A code invented for the annotation case would mean the same thing twice.
            report(Code::FieldValueKind, value.position, "cv_check takes a name, or a list of names, from the closed set");
            return;
        }
        if (!parseCvCheck(value.text).has_value()) {
            report(Code::UnknownCvCheck,
                   value.position,
                   std::format("'{}' is not a verification this compiler emits; the set is {} and {}",
                               value.text,
                               spell(CvCheck::Bounds),
                               spell(CvCheck::ColorHash)));
        }
    }

    std::string                  file_;
    std::vector<cli::Diagnostic> diagnostics_;
};

}  // namespace

SafetyResult validateSafetyAnnotations(const ast::Screen& screen, std::string file) {
    return Validator{std::move(file)}.run(screen);
}

namespace {

/// Whether two rectangles share a pixel; touching edges do not.
[[nodiscard]] bool sharePixel(const LayoutRect& first, const LayoutRect& second) noexcept {
    return first.x < second.x + second.width && second.x < first.x + first.width && first.y < second.y + second.height && second.y < first.y + first.height;
}

/// Whether `node` has a golden reference or is a critical control: the nodes nothing may cover.
[[nodiscard]] bool isVerified(const ResolvedNode& node) {
    if (node.component == "CriticalButton" || node.component == "ConfirmAction") {
        return true;
    }
    // The same predicate `collectGoldens()` applies: a container's background is selected only when
    // the container carries the annotation, and any other node when annotated or positioned.
    return std::ranges::any_of(node.source.annotations, isSafetyCritical) || node.positioned;
}

/// Whether `later` is painted over `earlier`, for two nodes of `layout` whose rectangles overlap.
[[nodiscard]] bool paintsOver(const LayoutResult& layout, std::size_t earlier, std::size_t later) {
    const ResolvedNode& first  = layout.nodes[earlier];
    const ResolvedNode& second = layout.nodes[later];
    // Different children of one Overlay: the later child is later, even when it is a background.
    for (const auto& [overlay, child] : first.overlays) {
        for (const auto& [otherOverlay, otherChild] : second.overlays) {
            if (overlay == otherOverlay && child != otherChild) {
                return otherChild > child;
            }
        }
    }
    // Otherwise the emitted order is the paint order: `resolveLayout()` places a background before
    // every node it overlaps, including a positioned node written before its container, so no
    // rule beyond the index is needed here (and none that could disagree with what the runtime paints).
    return later > earlier;
}

}  // namespace

namespace {

/// Whether two nodes are on different pages of one `Tabs` or `Pager`, so never on screen together (#532).
[[nodiscard]] bool onDifferentPages(const ResolvedNode& a, const ResolvedNode& b) {
    return !a.pageOf.empty() && a.pageOf == b.pageOf && a.page != b.page;
}

/// The popup of a resolved `Dropdown`, or nothing where the surface holds it neither below nor above.
/// Empty fields were reported by semantic analysis, which stops the compile before this.
[[nodiscard]] std::optional<mdux::medui::NodeRect> popupOf(const ResolvedNode& node, std::int64_t surfaceHeight) {
    const ast::Field* options = fieldFor(node.source, "options");
    const ast::Field* rows    = fieldFor(node.source, "visible_rows");
    if (options == nullptr || options->value == nullptr || rows == nullptr || rows->value == nullptr || rows->value->number <= 0) {
        return std::nullopt;
    }
    const mdux::medui::NodeRect bounds{.x      = static_cast<std::int32_t>(node.bounds.x),
                                       .y      = static_cast<std::int32_t>(node.bounds.y),
                                       .width  = static_cast<std::int32_t>(node.bounds.width),
                                       .height = static_cast<std::int32_t>(node.bounds.height)};
    return mdux::medui::dropdownPopup(bounds,
                                      options->value->list.size(),
                                      static_cast<std::size_t>(rows->value->number),
                                      static_cast<std::int32_t>(surfaceHeight));
}

/// The components whose pixels are live, which a popup may never lie over (`layerMayCover()`).
[[nodiscard]] bool isLive(std::string_view component) noexcept {
    static constexpr std::array<std::string_view, 32> live{
        "CriticalButton", "ConfirmAction", "SignalTrace",       "VulkanViewport", "NumericDisplay", "Clock",    "StatusIndicator", "ProgressBar",
        "Bar",            "ArcGauge",          "ActivityIndicator", "LineChart",   "BarChart", "ScatterChart",    "TrendChart", "Table",
        "List",           "QrCode",            "Barcode",        "Message",        "AlarmBanner", "AlarmList",    "ParameterTile",
        "QuantityInput", "LimitEditor", "SweepWaveform", "Timer",  "Countdown",        "Stopwatch",  "DeviceStatus",
        "PatientBanner", "ScreenLock"};
    return std::ranges::find(live, component) != live.end();
}

/// The components a `Toast` may lie over, as `noticeMayCover()` states them for a compiled screen.
constexpr std::array<std::string_view, 6> staticContent{"Label", "Paragraph", "Divider", "Image", "Icon", "Card"};

}  // namespace

SafetyResult checkPopups(const LayoutResult& layout, std::string file) {
    SafetyResult result;
    for (std::size_t index = 0; index < layout.nodes.size(); ++index) {
        const ResolvedNode& dropdown = layout.nodes[index];
        // An open drawer is a popup too, over its whole rectangle, and answers to the same rule (ADR-072).
        if (dropdown.component == "Drawer" && !dropdown.synthetic) {
            for (const ResolvedNode& covered : layout.nodes) {
                const bool background = covered.synthetic && !std::ranges::any_of(covered.source.annotations, isSafetyCritical);
                if (covered.pageOf == dropdown.id || background || !sharePixel(dropdown.bounds, covered.bounds)
                    || (!isVerified(covered) && !isLive(covered.component))) {
                    continue;
                }
                result.diagnostics.push_back(
                    diagnose(Code::PopupCovers,
                             file,
                             dropdown.source.position.line,
                             dropdown.source.position.column,
                             std::format("the open drawer '{}' would cover {} '{}', which must stay visible", dropdown.id, covered.component, covered.id)));
            }
            continue;
        }
        // A `Toast` takes no input and expires (ADR-074): it lies only over static content that no check measures,
        // nothing is painted over it, and no open list reaches it.
        if (dropdown.component == "Toast") {
            for (std::size_t other = 0; other < layout.nodes.size(); ++other) {
                const ResolvedNode& covered = layout.nodes[other];
                if (other == index) {
                    continue;
                }
                if (covered.component == "Dropdown") {
                    const auto popup = popupOf(covered, layout.surfaceHeight);
                    if (popup.has_value()
                        && sharePixel(LayoutRect{.x = popup->x, .y = popup->y, .width = popup->width, .height = popup->height}, dropdown.bounds)) {
                        result.diagnostics.push_back(diagnose(Code::PopupCovers,
                                                              file,
                                                              dropdown.source.position.line,
                                                              dropdown.source.position.column,
                                                              std::format("the open list of '{}' would cover the notice region of '{}'", covered.id, dropdown.id)));
                    }
                }
                if (!sharePixel(dropdown.bounds, covered.bounds)) {
                    continue;
                }
                const bool still = covered.synthetic
                                   || std::ranges::find(staticContent, std::string_view{covered.component}) != staticContent.end();
                if (other > index) {
                    result.diagnostics.push_back(diagnose(Code::NoticeMisplaced,
                                                          file,
                                                          covered.source.position.line,
                                                          covered.source.position.column,
                                                          std::format("'{}' is drawn over Toast '{}'", covered.id, dropdown.id)));
                } else if (!still || (isVerified(covered) && (!covered.synthetic || std::ranges::any_of(covered.source.annotations, isSafetyCritical)))) {
                    result.diagnostics.push_back(diagnose(Code::PopupCovers,
                                                          file,
                                                          dropdown.source.position.line,
                                                          dropdown.source.position.column,
                                                          std::format("Toast '{}' would cover {} '{}': a notice covers only static content that is not verified",
                                                                      dropdown.id,
                                                                      covered.component,
                                                                      covered.id)));
                }
            }
            continue;
        }
        if (dropdown.component != "Dropdown") {
            continue;
        }
        const auto popup = popupOf(dropdown, layout.surfaceHeight);
        if (!popup.has_value()) {
            result.diagnostics.push_back(
                diagnose(Code::LayoutOverflow,
                         file,
                         dropdown.source.position.line,
                         dropdown.source.position.column,
                         std::format("the open list of '{}' fits neither below nor above it on a surface {}px high", dropdown.id, layout.surfaceHeight)));
            continue;
        }
        const LayoutRect area{.x = popup->x, .y = popup->y, .width = popup->width, .height = popup->height};
        for (std::size_t other = 0; other < layout.nodes.size(); ++other) {
            const ResolvedNode& covered = layout.nodes[other];
            // A container's background is the ground the list is drawn over, unless it is itself verified.
            const bool background = covered.synthetic && !std::ranges::any_of(covered.source.annotations, isSafetyCritical);
            if (other == index || background || onDifferentPages(dropdown, covered) || !sharePixel(area, covered.bounds) || (!isVerified(covered) && !isLive(covered.component))) {
                continue;
            }
            result.diagnostics.push_back(
                diagnose(Code::PopupCovers,
                         file,
                         dropdown.source.position.line,
                         dropdown.source.position.column,
                         std::format("the open list of '{}' would cover {} '{}', which must stay visible", dropdown.id, covered.component, covered.id)));
        }
    }
    return result;
}

SafetyResult checkAlarmRegions(const LayoutResult& layout, std::string file) {
    SafetyResult result;
    for (std::size_t index = 0; index < layout.nodes.size(); ++index) {
        const ResolvedNode& alarm = layout.nodes[index];
        if (alarm.component != "AlarmBanner" && alarm.component != "AlarmList" && alarm.component != "ParameterTile") {
            continue;
        }
        const auto refuse = [&](const ResolvedNode& cover, std::string_view what) {
            result.diagnostics.push_back(diagnose(Code::AlarmRegionOccluded,
                                                  file,
                                                  cover.source.position.line,
                                                  cover.source.position.column,
                                                  std::format("{} {} '{}' could be drawn over the alarm region of '{}'", what, cover.component, cover.id, alarm.id)));
        };
        for (std::size_t other = 0; other < layout.nodes.size(); ++other) {
            const ResolvedNode& cover = layout.nodes[other];
            if (other > index && sharePixel(alarm.bounds, cover.bounds)) {
                refuse(cover, "the later");
            }
            // A notice painted before the region would still share its place with it.
            if (other < index && cover.component == "Toast" && sharePixel(alarm.bounds, cover.bounds)) {
                refuse(cover, "the notice region of");
            }
            // An open list is drawn over the whole screen, wherever its Dropdown is in paint order.
            if (other != index && cover.component == "Dropdown") {
                const auto popup = popupOf(cover, layout.surfaceHeight);
                if (popup.has_value()
                    && sharePixel(LayoutRect{.x = popup->x, .y = popup->y, .width = popup->width, .height = popup->height}, alarm.bounds)) {
                    refuse(cover, "the open list of");
                }
            }
        }
    }
    return result;
}

SafetyResult checkScreenLocks(const LayoutResult& layout, std::string file) {
    SafetyResult result;
    std::size_t  locks = 0;
    for (std::size_t index = 0; index < layout.nodes.size(); ++index) {
        const ResolvedNode& lock = layout.nodes[index];
        if (lock.component != "ScreenLock") {
            continue;
        }
        const auto refuse = [&](const ResolvedNode& other, std::string message) {
            result.diagnostics.push_back(
                diagnose(Code::ScreenLockCovers, file, other.source.position.line, other.source.position.column, std::move(message)));
        };
        if (++locks == 2) {
            refuse(lock, std::format("'{}' is the screen's second ScreenLock; a screen is locked once", lock.id));
        }
        for (std::size_t other = 0; other < layout.nodes.size(); ++other) {
            const ResolvedNode& cover = layout.nodes[other];
            // An open list is drawn over the whole screen, wherever its Dropdown is in paint order.
            if (other != index && cover.component == "Dropdown") {
                const auto popup = popupOf(cover, layout.surfaceHeight);
                if (popup.has_value()
                    && sharePixel(LayoutRect{.x = popup->x, .y = popup->y, .width = popup->width, .height = popup->height}, lock.bounds)) {
                    refuse(cover, std::format("the open list of {} '{}' would share pixels with the lock '{}'", cover.component, cover.id, lock.id));
                }
            }
            // A container's own ground painted before the lock is the one thing it may lie on.
            const bool ground = other < index && cover.synthetic && !std::ranges::any_of(cover.source.annotations, isSafetyCritical);
            if (other != index && !ground && sharePixel(lock.bounds, cover.bounds)) {
                refuse(cover, std::format("node {} '{}' would share pixels with the lock '{}'", cover.component, cover.id, lock.id));
            }
        }
    }
    return result;
}

SafetyResult checkPatientBanners(const LayoutResult& layout, std::string file) {
    SafetyResult result;
    for (std::size_t index = 0; index < layout.nodes.size(); ++index) {
        const ResolvedNode& banner = layout.nodes[index];
        if (banner.component != "PatientBanner") {
            continue;
        }
        const auto refuse = [&](const ResolvedNode& other, std::string_view what) {
            result.diagnostics.push_back(diagnose(Code::PatientBannerCovered,
                                                  file,
                                                  other.source.position.line,
                                                  other.source.position.column,
                                                  std::format("{} {} '{}' would share pixels with the patient banner '{}'", what, other.component, other.id, banner.id)));
        };
        for (std::size_t other = 0; other < layout.nodes.size(); ++other) {
            const ResolvedNode& cover = layout.nodes[other];
            // An open list is drawn over the whole screen, wherever its Dropdown is in paint order.
            if (other != index && cover.component == "Dropdown") {
                const auto popup = popupOf(cover, layout.surfaceHeight);
                if (popup.has_value()
                    && sharePixel(LayoutRect{.x = popup->x, .y = popup->y, .width = popup->width, .height = popup->height}, banner.bounds)) {
                    refuse(cover, "the open list of");
                }
            }
            // A container's own ground painted before the banner is the one thing it may lie on.
            const bool ground = other < index && cover.synthetic && !std::ranges::any_of(cover.source.annotations, isSafetyCritical);
            if (other != index && !ground && sharePixel(banner.bounds, cover.bounds)) {
                refuse(cover, "node");
            }
        }
    }
    return result;
}

SafetyResult checkCoveredNodes(const LayoutResult& layout, std::string file) {
    SafetyResult result;
    for (std::size_t covered = 0; covered < layout.nodes.size(); ++covered) {
        const ResolvedNode& verified = layout.nodes[covered];
        // A synthetic node is a container's background; it has a golden only when the container is annotated.
        if (!isVerified(verified) || (verified.synthetic && !std::ranges::any_of(verified.source.annotations, isSafetyCritical))) {
            continue;
        }
        for (std::size_t other = 0; other < layout.nodes.size(); ++other) {
            const ResolvedNode& cover = layout.nodes[other];
            const bool          descendant = verified.synthetic && other > covered && other < verified.descendantsEnd;
            if (other == covered || descendant || onDifferentPages(verified, cover) || !sharePixel(verified.bounds, cover.bounds) || !paintsOver(layout, covered, other)) {
                continue;
            }
            result.diagnostics.push_back(diagnose(Code::NodeCovered,
                                                  file,
                                                  cover.source.position.line,
                                                  cover.source.position.column,
                                                  std::format("{} '{}' is painted over '{}', which has a golden reference or is a critical control; a press would resolve to "
                                                              "the cover and the rendered evidence would measure the cover's pixels",
                                                              cover.source.component,
                                                              cover.id,
                                                              verified.id)));
            break;
        }
    }
    return result;
}

std::vector<GoldenReference> collectGoldens(const LayoutResult& layout) {
    std::vector<GoldenReference> references;

    for (const ResolvedNode& node : layout.nodes) {
        // A synthetic node is a container's background. A Row cannot be annotated - the pinned
        // dictionary gives it no `requirement:`, so `validateSafetyAnnotations()` rejects the
        // annotation before layout runs - so its background is skipped. A Column, Grid or Overlay
        // (A2-DRAFT-A6) can be, and then its background is the node a golden names: the container's
        // rectangle, under the id `<id>-background`, pinned like any other annotated node.
        if (node.synthetic && node.source.annotations.empty()) {
            continue;
        }
        // A `ScreenLock` draws nothing while open (#548), so a position or a golden could pin nothing of it.
        if (node.component == "ScreenLock") {
            continue;
        }

        std::vector<CvCheck> checks;

        const bool annotated = std::ranges::any_of(node.source.annotations, isSafetyCritical);
        for (const ast::Annotation& annotation : node.source.annotations) {
            if (isSafetyCritical(annotation)) {
                collectAnnotationChecks(annotation, checks);
            }
        }

        // ADR-011: a declared position is a safety-relevant claim by itself, so it adds `Bounds`
        // whether or not the node is annotated. A node matching both rules is here exactly once,
        // because this loop walks resolved nodes rather than the two rules in turn - which is what
        // makes "one merged entry, never two" a property of the shape rather than of a later dedupe.
        if (node.positioned) {
            addCheck(checks, CvCheck::Bounds);
        }

        if (!annotated && !node.positioned) {
            continue;
        }

        // An annotation naming no check still selects the node, and pins its bounds. That is read
        // from ADR-011's positioned rule rather than invented: if a declared position alone is
        // enough to make a rectangle worth verifying, an explicit safety-critical claim cannot be
        // worth less. The alternative - an entry with no checks - would be a golden a verifier
        // reads and does nothing with.
        if (checks.empty()) {
            addCheck(checks, CvCheck::Bounds);
        }
        std::ranges::sort(checks);

        references.push_back(GoldenReference{.nodeId     = node.id,
                                             .bounds     = node.bounds,
                                             .textKey    = textKeyOf(node.source),
                                             .colorToken = colorTokenOf(node.source),
                                             .cvChecks   = std::move(checks)});
    }

    return references;
}

}  // namespace mdux::tools::medui
