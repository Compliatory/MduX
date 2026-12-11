// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-12
//
// MduX — mdux.tools.medui.diagnostics
// Role: The `.medui` diagnostic registry table.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read tests/medui/DiagnosticsTests.cpp and the block layout on the enum in Diagnostics.cppm. Never renumber or
//      reuse a code: summaries define meaning, and agents key off the stable identifier.
//
// The table is the interesting part of this file; everything else is lookup. Each row's `summary`
// says what the code means rather than what one call site happened to print, because the summary is
// what a reader consults when deciding whether an existing code already covers a new situation -
// and reusing a code whose meaning nearly fits is how a stable identifier stops being stable.

module;

module mdux.tools.medui.diagnostics;

import std;
import mdux.tools.cli;

namespace mdux::tools::medui {

namespace {

using cli::Severity;

// Numbers are assigned in blocks, with gaps left inside each block on purpose: a new grammar rule
// should land next to the grammar rules rather than at the end of the table, and it can only do
// that if its block has room. The blocks are documented on the enum in Diagnostics.cppm.
constexpr std::array<CodeInfo, 106> table{
    {
     {Code::RecipeUnreadable,
         "MEDUI-E000",
         Severity::Error,
         "the recipe file could not be opened",
         "check the path passed on the command line, and that the file is readable"},
     {Code::RecipeUnparsed,
         "MEDUI-E001",
         Severity::Error,
         "the recipe is not valid TOML in the subset mdux.tools.toml accepts",
         "see recipes/font/dejavu-ui.toml for the accepted shape; there is no [[table]] support"},
     {Code::RecipeMissingMember,
         "MEDUI-E002",
         Severity::Error,
         "the recipe is missing a member the compiler requires",
         "add the named key; every recipe knob is required because a defaulted one would not appear "
         "in report.json (ADR-007)"},
     {Code::SourceUnreadable, "MEDUI-E003", Severity::Error, "the .medui source named by the recipe could not be opened", "check the path in the recipe"},
     {Code::SourceNotUtf8, "MEDUI-E004", Severity::Error, "the .medui source is not valid UTF-8", "re-save the file as UTF-8 without a byte-order mark"},

     {Code::UnexpectedToken, "MEDUI-E010", Severity::Error, "the parser found a token that cannot appear here", ""},
     {Code::UnknownComponent,
         "MEDUI-E011",
         Severity::Error,
         "the component name is not in the dictionary",
         "see the component table in the medui-authoring skill; the dictionary is closed"},
     {Code::MissingRequiredField, "MEDUI-E012", Severity::Error, "a component is missing a field its dictionary entry requires", ""},
     {Code::UnknownField,
         "MEDUI-E013",
         Severity::Error,
         "a component carries a field its dictionary entry does not define",
         "check the spelling; unknown fields are rejected rather than ignored, so a typo cannot "
         "silently do nothing"},
     {Code::DuplicateNodeId,
         "MEDUI-E014",
         Severity::Error,
         "two nodes in one screen share an id",
         "ids address nodes in golden references and requirement traces, so they must be unique "
         "within a screen"},
     {Code::NestedRow,
         "MEDUI-E015",
         Severity::Error,
         "a Row contains another Row",
         "flatten the inner Row into its parent. Row is a single level so that layout stays one "
         "flattening pass (ADR-011 decision 5)"},
     {Code::ForbiddenConstruct,
         "MEDUI-E016",
         Severity::Error,
         "the source uses a loop, conditional, recursion or scripting construct",
         "express the screen at its maximum extent and hide what is unused. These make the primitive "
         "count depend on data the compiler cannot see, so DrawBudget could not be computed exactly "
         "(ADR-011 decision 5)"},
     {Code::HardcodedString,
         "MEDUI-E017",
         Severity::Error,
         "a literal string appears where a text key is required",
         "use t(\"STR-KEY\") against an approved text package. A hardcoded string cannot be validated "
         "against every approved locale, which is what the budget check needs"},

     {Code::UnknownColorToken,
         "MEDUI-E030",
         Severity::Error,
         "a Theme.Colors token is not in the governed table",
         "check the spelling against the theme token table. Unknown tokens are a compile error rather "
         "than a fallback colour, because a fallback would render something nobody approved"},
     {Code::UnknownTextKey, "MEDUI-E031", Severity::Error, "a text key is not in the approved text package at all", ""},
     {Code::TextKeyMissingForLocale,
         "MEDUI-E032",
         Severity::Error,
         "a text key exists but is missing from at least one approved locale",
         "add the translation, or remove the locale from the recipe's approved list. A key present in "
         "one locale and absent in another is a screen that renders blank on a shipped device"},
     {Code::FieldValueKind,
         "MEDUI-E033",
         Severity::Error,
         "a field value has the wrong semantic kind",
         "use the value form assigned to this field in the shared component model"},
     {Code::NamedValueOutsideSet,
         "MEDUI-E034",
         Severity::Error,
         "a named value is outside the closed set its field admits",
         "use one of the members the shared component model lists for this field. This is not "
         "MEDUI-E033: the value is a well-formed identifier, so its kind is right and only its "
         "membership is wrong"},
     {Code::UnknownResourceId,
         "MEDUI-E035",
         Severity::Error,
         "an img() or template identifier does not resolve to a baked resource",
         "the identifiers a screen may use are the ones the product baked; declare the image package "
         "or the numeric-template table entry, or correct the name"},

     {Code::StateColorCountMismatch,
         "MEDUI-E036",
         Severity::Error,
         "a `colors` list does not hold one colour per entry of `states`",
         "write one `Theme.Colors.<Token>` for each state, or omit `colors` (MEDUI-DEC-015)"},
     {Code::AnnotationNotAllowed,
         "MEDUI-E037",
         Severity::Error,
         "an annotation on a component that cannot be annotated",
         "remove the annotation from the Row; annotate the components it holds instead (MEDUI-DEC-015)"},
     {Code::TextBudgetExceeded,
         "MEDUI-E050",
         Severity::Error,
         "a component's bounds cannot contain the widest approved translation",
         "widen the component or shorten the translation. The check is against the widest approved "
         "locale, not the authoring one"},
     {Code::LayoutOverflow,
         "MEDUI-E051",
         Severity::Error,
         "a node does not fit the space its parent allows",
         "the solver reports overflow rather than clamping, because a clamped layout renders "
         "something the author did not describe"},
     {Code::SurfaceExceeded, "MEDUI-E052", Severity::Error, "a node falls outside the declared surface", ""},
     {Code::CharsetEscape,
         "MEDUI-E053",
         Severity::Error,
         "dynamic text could produce a character outside the restricted charset",
         "restrict the format, or extend the charset in the font recipe and re-bake. The charset is "
         "what makes \"no shaping on device\" checkable rather than conventional (ADR-010)"},
     {Code::PositionRequiresFixedSize,
         "MEDUI-E054",
         Severity::Error,
         "a positioned node has Fill for its width or height",
         "give a positioned node fixed pixel dimensions. Distinct from MEDUI-E051: nothing overflowed, "
         "the node's geometry simply cannot be resolved out of flow"},

     {Code::ImageSizeMismatch,
         "MEDUI-E055",
         Severity::Error,
         "an Image's width and height differ from the intrinsic size of the image it names",
         "an image renders at its intrinsic size; write that width and height, or name another image (MEDUI-DEC-015)"},
     {Code::SafetyCriticalWithoutRequirement,
         "MEDUI-E070",
         Severity::Error,
         "a @safety_critical node carries no requirement:",
         "add requirement:, or remove the annotation. A safety-critical node with no requirement "
         "cannot be traced, and tracing is what the annotation is for"},
     {Code::UnknownCvCheck, "MEDUI-E071", Severity::Error, "a cv_check names a verification this compiler does not emit", ""},
     {Code::NodeCovered,
         "MEDUI-E072",
         Severity::Error,
         "node with a golden reference, or a critical button, covered by a later node",
         "move the covering node out of the verified node's rectangle, or put the two in different children "
         "of an Overlay with the verified one later. A press would resolve to the cover, and rendered "
         "evidence would measure the cover's pixels (MEDUI-DEC-011)"},
     {Code::CvCheckNotApplicable,
         "MEDUI-E073",
         Severity::Error,
         "CV check not applicable to the annotated node",
         "a container's golden is its background and only `Bounds` applies: its children paint other "
         "colours inside the rectangle (MEDUI-DEC-011)"},
     {Code::ContrastBelowMinimum,
         "MDUX-X001",
         Severity::Error,
         "text does not reach the declared contrast minimum against its ground in an approved theme",
         "change the node's colour token, what lies beneath it or the theme's colours; the minimum is the "
         "recipe's [contrast] table. A local extension of this compiler (ADR-033), not part of the shared contract"},
     {Code::ColorOnlyState,
         "MDUX-X002",
         Severity::Error,
         "two states of a closed set are told apart by colour alone",
         "give each state its own words in every approved locale: colour may repeat what the word says, never replace it. "
         "A local extension of this compiler (ADR-034), not part of the shared contract"},
     {Code::TextTruncationRefused,
         "MDUX-X003",
         Severity::Error,
         "truncated text where truncation is not authorised",
         "only a Paragraph with overflow: Ellipsis, not @safety_critical, may show a run the text baker cut, and its max_lines "
         "must equal the [elide] line count of every locale that was cut. A local extension of this compiler (ADR-035), not part of the shared contract"},
     {Code::IconSizeUnbaked,
         "MDUX-X004",
         Severity::Error,
         "an Icon's size is not one its symbol was baked at",
         "give the node one of the symbol's baked sizes, or add a bitmap of that size to the symbol recipe; nothing is scaled. "
         "A local extension of this compiler (ADR-036), not part of the shared contract"},
     {Code::ListLengthMismatch,
         "MDUX-X005",
         Severity::Error,
         "a list has a length its component does not take",
         "a Switch's states are exactly two keys, off then on; a RadioGroup or SegmentedControl takes at most eight options and a Checklist eight items; a Wizard has one child per step; a "
         "Dropdown, WheelPicker, OptionList or ButtonGroup at most thirty-two; a Menu has one target per item; a Table has one column_kinds per column, one template "
         "per Numeric column, and only the word lists its cells use, of at most thirty-two keys. "
         "A local extension of this compiler (ADR-037), not part of the shared contract"},
     {Code::DuplicateListMember,
         "MDUX-X006",
         Severity::Error,
         "one list names two members an operator cannot tell apart",
         "give every option, state, step and item its own key, and its own words in every approved locale. "
         "A local extension of this compiler (ADR-037), not part of the shared contract"},
     {Code::RangeInconsistent,
         "MDUX-X007",
         Severity::Error,
         "a field's numbers do not agree with each other",
         "write min below max, a positive step that divides the distance between them, and the same number of fraction digits "
         "in all three (ADR-038); give a list 1 to 8 visible_rows, an odd number on a WheelPicker, and a max_selected only "
         "where selection is Multiple and no larger than the options (ADR-043); give a ButtonGroup columns that divide its "
         "labels, and repeat durations only with repeat: Repeat, a delay of 250 ms to 10 s and an interval of 100 ms to 10 s "
         "(ADR-044); give a Table or List a rows_per_page no larger than its max_rows (ADR-047). A local extension of this compiler, "
         "not part of the shared contract"},
     {Code::TypographyRoleUnserved,
         "MDUX-X008",
         Severity::Error,
         "a typography role has no font to be drawn in",
         "list the role and its font package under [text] 'roles' and 'rolePackages', and bake the text keys the role draws "
         "against that font with the text recipe's [fonts] table. A local extension of this compiler (ADR-040), not part of "
         "the shared contract"},
     {Code::ConditionalFieldMissing,
         "MDUX-X009",
         Severity::Error,
         "a field another field's value requires is missing",
         "give a list with selection: Multiple its max_selected, and a control with repeat: Repeat its repeat_delay and "
         "repeat_interval, and a Table or List the texts, states or templates its cell kinds use. A local extension of this compiler "
         "(ADR-043, ADR-044, ADR-047), not part of the shared contract"},
     {Code::PopupCovers,
         "MDUX-X010",
         Severity::Error,
         "a Dropdown's open list, an open Drawer or a Toast would cover something that must stay visible",
         "move the Dropdown or narrow the Drawer; a list may also show fewer rows: its list opens below it, or above where there is no room below, and may not "
         "cover a CriticalButton or ConfirmAction, a node with a golden reference, a live value or a live picture. A local extension of this "
         "compiler (ADR-043), not part of the shared contract"},
     {Code::RepeatOnCriticalControl,
         "MDUX-X011",
         Severity::Error,
         "hold-to-repeat on a critical control",
         "remove repeat and its durations: a CriticalButton, a ConfirmAction and a @safety_critical control act once per deliberate gesture. A local "
         "extension of this compiler (ADR-044), not part of the shared contract"},
     {Code::OverlappingZones,
         "MDUX-X012",
         Severity::Error,
         "two zones overlap",
         "give each zone its own half-open interval [low, high); adjacent zones may share a limit. A local extension of this "
         "compiler (ADR-045), not part of the shared contract"},
     {Code::DeclaredBoundExceedsLimit,
         "MDUX-X013",
         Severity::Error,
         "a count above the limit the implementation declares",
         "use fewer zones, or a larger minor_step so the scale has fewer ticks; give a Table or List at most 64 rows, 12 a page "
         "and 6 columns, or raise [budget]; give a Menu at most 32 items. A local extension of this compiler (ADR-045, ADR-047), not part of the shared contract"},
     {Code::PayloadNotEncodable,
         "MDUX-X014",
         Severity::Error,
         "a mark's payload cannot be encoded, or its module grid does not fit its node",
         "a QrCode carries printable ASCII up to version 10; a Barcode at most 48 characters, and a GS1_128 payload is written "
         "(AI)data with its check digits correct. Shorten the payload or widen the node: a module is at least one device pixel and "
         "the quiet zone is inside the node. A local extension of this compiler (ADR-048), not part of the shared contract"},
     {Code::TouchTargetBelowMinimum,
         "MDUX-X015",
         Severity::Error,
         "a touch target is smaller, or nearer its neighbour, than the product's profile allows",
         "enlarge the control or move it away from its neighbour; the minima are in millimetres at the pixel pitch [panel] declares, "
         "for the profile [touch] selects, and stricter for a safety-critical control. They are provisional and not clinically "
         "validated. A local extension of this compiler (ADR-049), not part of the shared contract"},
     {Code::TextBelowLegibleSize,
         "MDUX-X016",
         Severity::Error,
         "a text is too small to be read at the product's declared viewing distance, or its script has no recorded minimum",
         "draw it in a larger typography role; the minimum is a cap height, as a visual angle at the distance [viewing] declares on the "
         "pixel pitch [panel] declares, stricter for safety-critical text. The figures are provisional and not clinically validated, and a "
         "script with none is refused. A local extension of this compiler (ADR-050), not part of the shared contract"},
     {Code::LocaleRenderingMissing,
         "MDUX-X017",
         Severity::Error,
         "an approved locale lacks, or disagrees on, a rendering the screen needs",
         "give every approved locale's text package a [numberFormat], and the message or [calendar] format the screen draws, with the "
         "same slots in each; the device formats nothing and falls back to no other locale. A local extension of this compiler "
         "(ADR-051), not part of the shared contract"},
     {Code::ReferenceKindMismatch,
         "MDUX-X018",
         Severity::Error,
         "a field naming another node names none, or one of a kind it does not accept",
         "name a TextInput or a TextArea of this screen as the keyboard's target. A local extension of this compiler (ADR-054), not part "
         "of the shared contract"},
     {Code::KeyboardEscapesCharset,
         "MDUX-X019",
         Severity::Error,
         "a keyboard can produce a scalar its target does not accept, or shows a key it cannot draw",
         "give the target's charset and the screen's font every scalar the layout of every approved locale types. A local extension of this compiler (ADR-054), not part of the shared contract"},
     {Code::UnrequestedMotion,
         "MDUX-X020",
         Severity::Error,
         "a @safety_critical node moves and no requirement asks for it",
         "remove the transition or the period, or name the requirement that asks for it in animation_requirement. A local extension of this compiler (ADR-058), not part of the shared contract"},
     {Code::MotionTimingOutOfRange,
         "MDUX-X021",
         Severity::Error,
         "a transition duration or a period is outside the closed range",
         "give a transition 100 to 500 ms in whole steps of 20 ms, and a period of 500, 1000 or 2000 ms. A local extension of this compiler (ADR-058), not part of the shared contract"},
     {Code::NavigationTargetUnknown,
         "MDUX-X022",
         Severity::Error,
         "a control navigates to a screen its product does not hold, or the product names an unusable screen set",
         "add the screen to the product recipe's 'screens', or navigate to one that is there. A local extension of this compiler (ADR-059), not part of the shared contract"},
     {Code::UnreachableScreen,
         "MDUX-X023",
         Severity::Error,
         "no compiled edge leads from the start screen to this screen",
         "give a control of a reachable screen a 'navigate' that leads here, or drop the screen from the product. A local extension of this compiler (ADR-059), not part of the shared contract"},
     {Code::NoWayBack,
         "MDUX-X024",
         Severity::Error,
         "a screen has no way back to the start and does not declare itself terminal",
         "give the screen a control that navigates Back or towards the start, or list it in the recipe's 'terminal'. A local extension of this compiler (ADR-059), not part of the shared contract"},
     {Code::LayerCoversReserved,
         "MDUX-X025",
         Severity::Error,
         "a modal layer would lie over a critical control, a live value or a live picture of a screen it opens over",
         "move or shrink the layer's content, or open it only over screens that keep that area free. A local extension of this compiler (ADR-059), not part of the shared contract"},
     {Code::FocusOrderMalformed,
         "MDUX-X026",
         Severity::Error,
         "focus_order is not a list of node ids or of non-empty groups of node ids",
         "write focus_order: [a, b]; or focus_order: [[a, b], [c]];. A local extension of this compiler (ADR-060), not part of the shared contract"},
     {Code::FocusOrderNotFocusable,
         "MDUX-X027",
         Severity::Error,
         "focus_order names something the keyboard does not operate",
         "name only controls of this screen. A local extension of this compiler (ADR-060), not part of the shared contract"},
     {Code::FocusOrderDuplicate,
         "MDUX-X028",
         Severity::Error,
         "focus_order names a node twice",
         "list every control once. A local extension of this compiler (ADR-060), not part of the shared contract"},
     {Code::FocusOrderIncomplete,
         "MDUX-X029",
         Severity::Error,
         "a control the keyboard can reach is missing from focus_order",
         "add it to focus_order, in the place an operator expects it. A local extension of this compiler (ADR-060), not part of the shared contract"},
     {Code::FocusOrderUnreachable,
         "MDUX-X030",
         Severity::Error,
         "focus_order names a control no pointer can reach",
         "uncover the control or remove it from the order. A local extension of this compiler (ADR-060), not part of the shared contract"},
     {Code::InitialFocusInvalid,
         "MDUX-X031",
         Severity::Error,
         "initial_focus does not name a control the keyboard can reach",
         "name a control of this screen, or remove initial_focus. A local extension of this compiler (ADR-060), not part of the shared contract"},
     {Code::MultipleDialogs,
         "MDUX-X032",
         Severity::Error,
         "a screen holds more than one Dialog or MessageBox, so which one a cancel answers is not defined",
         "put each dialog on its own layer screen. A local extension of this compiler (ADR-061), not part of the shared contract"},
     {Code::DialogOutsideLayer,
         "MDUX-X033",
         Severity::Error,
         "a Dialog or MessageBox is on a screen the product does not show as a modal layer",
         "list the screen under the product's `layers`: a dialog is only modal in a layer. A local extension of this compiler (ADR-061), not part of the shared contract"},
     {Code::AlarmRegionOccluded,
         "MDUX-X034",
         Severity::Error,
         "an AlarmBanner or AlarmList could be drawn over: by a node painted after it, by an open list or by a modal layer",
         "move what overlaps the alarm region, or the region. A local extension of this compiler (ADR-062), not part of the shared contract"},
     {Code::UntranslatedString,
         "MDUX-X035",
         Severity::Error,
         "a string of a text recipe is identical to the source string although the locale's language differs",
         "translate it, or list its id under [identical] in the locale's glossary if the two languages really write it alike. A local extension of this compiler (ADR-067), not part of the shared contract"},
     {Code::GlossaryTermMissing,
         "MDUX-X036",
         Severity::Error,
         "a source string uses a glossary term and its translation does not use the locale's approved term",
         "use the glossary's term, or have the glossary changed by whoever answers for clinical wording. A local extension of this compiler (ADR-067), not part of the shared contract"},
     {Code::CriticalActionMoves,
         "MDUX-X037",
         Severity::Error,
         "a transition is declared where a CriticalButton or ConfirmAction can be on screen, and nothing is activatable while it runs",
         "remove the transition, or move the critical control to a screen that no transition shows, leaves or turns. A local extension of this compiler (ADR-058), not part of the shared contract"},
     {Code::BudgetBelowWorstCase,
         "MDUX-X038",
         Severity::Error,
         "the recipe's draw budget cannot hold the screen's worst case: every value, page, popup and state at its fullest",
         "raise [budget] in the recipe to what the message states, or put less on the screen. A local extension of this compiler (ADR-068), not part of the shared contract"},
     {Code::NodeMayNotBeHidden,
         "MDUX-X039",
         Severity::Error,
         "a node that must stay on screen is inside a tab, a page, a step or a drawer, which can hide it",
         "move the node outside the Tabs, Pager, Wizard or Drawer (which also takes no Dropdown): a critical control, a live reading, trace, indicator, list or mark, a dialog and anything marked @safety_critical stay visible whatever page is shown. A local extension of this compiler (ADR-070), not part of the shared contract"},
     {Code::MultiplePagedContainers,
         "MDUX-X040",
         Severity::Error,
         "a screen has a second Tabs, Pager, Wizard or Drawer, or one inside another",
         "keep one Tabs, Pager, Wizard or Drawer per screen and split the rest into screens joined by navigation. A local extension of this compiler (ADR-070), not part of the shared contract"},
     {Code::KeyboardTargetOnAnotherPage,
         "MDUX-X041",
         Severity::Error,
         "a keyboard types into a field that is on a page the keyboard is not on",
         "put the keyboard and its target field on the same page, or both outside the Tabs, Pager or Wizard. A local extension of this compiler (ADR-070), not part of the shared contract"},
     {Code::NavigationTargetNotInGraph,
         "MDUX-X042",
         Severity::Error,
         "a Menu item's target is not a screen of the product's navigation graph",
         "list the screen under the product's `screens` or `layers`, or change the item's target (a Menu on a layer may only name screens). A local extension of this compiler (ADR-071), not part of the shared contract"},
     {Code::DrawerMisplaced,
         "MDUX-X043",
         Severity::Error,
         "a Drawer is not at an edge of an Overlay, something is drawn over it, it is on a frame or a modal layer, or it lies over its product's frame",
         "make the Drawer an unpositioned child of an Overlay, the last one wherever its siblings reach into its rectangle, keep it off a product's frame screen and modal layers, and clear of every node of the frame. A local extension of this compiler (ADR-072), not part of the shared contract"},
     {Code::NoticeCarriesSafetyInformation,
         "MDUX-X044",
         Severity::Error,
         "notice-carries-safety-information: a Toast is annotated @safety_critical or traced to a requirement",
         "remove the annotation and the requirement, or present the information as what it is: safety information belongs to the alarm "
         "components, AlarmBanner and AlarmList (ADR-062), which stay on screen until the host clears them. A Toast expires and can be missed. "
         "A local extension of this compiler (ADR-074), not part of the shared contract"},
     {Code::NoticeMisplaced,
         "MDUX-X045",
         Severity::Error,
         "a Toast is not the one unpositioned child of an Overlay a screen may hold, is painted over, or is where no notice may be",
         "keep one Toast a screen, a child of an Overlay placed by the Overlay's align and valign, and written after what it overlaps; keep it off a product's "
         "frame screen and modal layers, and clear of every node of the frame. A local extension of this compiler (ADR-074), not part of the shared contract"},
     {Code::ConfirmWordsNotDistinct,
         "MDUX-X046",
         Severity::Error,
         "a TwoStep ConfirmAction's armed word cannot be told from its unarmed one, in the source or in a bound locale",
         "give confirm_label its own key, whose text differs from label's in every locale. A local extension of this compiler (ADR-075), not part of the shared contract"},
     {Code::SlideWithoutKeyboardPath,
         "MDUX-X047",
         Severity::Error,
         "a SlideToConfirm is on a screen that declares focus_order or initial_focus, and a keyboard cannot slide it",
         "use TwoStep or HoldToConfirm on a screen operated without a pointer. A local extension of this compiler (ADR-075), not part of the shared contract"},
     {Code::QuantityTemplateMismatch,
         "MDUX-X048",
         Severity::Error,
         "a QuantityInput's template, unit and limits do not describe one quantity",
         "write the template's rendering as '#' slots, a point and the limits' fraction digits, a space and the symbol of the declared unit, with no "
         "grouping or sign, give the same unit in [numericTemplates] units, and give the template enough slots for hard_max. A local extension of "
         "this compiler (ADR-076), not part of the shared contract"},
     {Code::QuantityKeypadMismatch,
         "MDUX-X049",
         Severity::Error,
         "a QuantityInput does not have exactly one NumericKeypad, always on display, offering the keys its limits take",
         "give it one NumericKeypad whose target is the input, with keys: DigitsDecimal where the limits have a fraction and Digits where they have "
         "none, outside any page, drawer or dialog. A local extension of this compiler (ADR-076), not part of the shared contract"},
     {Code::QuantityWordsNotDistinct,
         "MDUX-X050",
         Severity::Error,
         "two of the words a QuantityInput shows draw the same text in a bound locale",
         "give STR-QUANTITY-READBACK, -BELOW-SOFT, -ABOVE-SOFT, -OUT-OF-RANGE, -INVALID, -CANCEL and -CONFIRM each their own text: a warning must "
         "not read like the plain read-back, nor cancel like confirm (ADR-034). A local extension of this compiler (ADR-076), not part of the shared contract"},
     {Code::QuantityMisplaced,
         "MDUX-X051",
         Severity::Error,
         "a QuantityInput is on a product's frame screen, a modal layer or a Dialog",
         "put it on a screen of its own: an entry must not survive a navigation or be taken beneath a layer. A local extension of this compiler "
         "(ADR-076), not part of the shared contract"},
     {Code::LimitWordsNotDistinct,
         "MDUX-X052",
         Severity::Error,
         "two of the words a LimitEditor shows draw the same text in a bound locale",
         "give STR-LIMIT-LOW, -HIGH, -NEW-LOW, -NEW-HIGH, -CROSSED, -CANCEL and -CONFIRM each their own text: the two limits are told apart by "
         "their words and positions, never by colour (ADR-034). A local extension of this compiler (ADR-077), not part of the shared contract"},
     {Code::LimitMisplaced,
         "MDUX-X053",
         Severity::Error,
         "a LimitEditor is on a product's frame screen, a modal layer or a Dialog",
         "put it on a screen of its own: an edit of an alarm limit must not survive a navigation or be taken beneath a layer. A local extension "
         "of this compiler (ADR-077), not part of the shared contract"},
     {Code::SweepCalibrationUnfit,
         "MDUX-X054",
         Severity::Error,
         "a SweepWaveform's calibration cannot be drawn on its node",
         "the sweep takes sweep/grid_time squares of grid_square_mm at the recipe's [panel] pitch, and each channel's band must hold one "
         "square: widen the node, shorten the sweep, raise grid_time or lower grid_square_mm. A square narrower than 4 px or an erase_bar "
         "above a quarter of the sweep is refused. The grid is never drawn at another scale. A local extension of this compiler (ADR-078), "
         "not part of the shared contract"},
     {Code::SweepWordsNotDistinct,
         "MDUX-X055",
         Severity::Error,
         "two of a SweepWaveform's channel names, or a name and the frozen word, draw the same text in a bound locale",
         "give each channel its own name and STR-SWEEP-FROZEN its own word: one channel must not be read as another, nor a name as the "
         "frozen state. A local extension of this compiler (ADR-078), not part of the shared contract"},
     {Code::TrendMarkersNotDistinct,
         "MDUX-X056",
         Severity::Error,
         "two of a TrendChart's event markers draw the same text in a bound locale",
         "give each marker its own words: one event must not be read as another, and the symbol only says which row is which. A local "
         "extension of this compiler (ADR-079), not part of the shared contract"},
     {Code::DeviceStatesNotDistinct,
         "MDUX-X057",
         Severity::Error,
         "two states of a DeviceStatus draw the same symbol, or the same words, in the source or in a bound locale",
         "give each state its own symbol and its own words: the symbol and the word each have to tell every state apart. A local "
         "extension of this compiler (ADR-081), not part of the shared contract"},
     {Code::PatientBannerMissing,
         "MDUX-X058",
         Severity::Error,
         "patient-banner-missing: a screen marked @patient_data has no PatientBanner",
         "add a PatientBanner with a requirement, outside every Tabs, Pager, Wizard and Drawer; if the screen shows no patient data, "
         "remove @patient_data. A local extension of this compiler (ADR-082), not part of the shared contract"},
     {Code::PatientFieldsInsufficient,
         "MDUX-X059",
         Severity::Error,
         "a PatientBanner's fields are not Name and at least one other identifier",
         "list Name with DateOfBirth, Identifier or both: a name alone does not tell two patients apart. A local extension of this "
         "compiler (ADR-082), not part of the shared contract"},
     {Code::PatientWordsNotDistinct,
         "MDUX-X060",
         Severity::Error,
         "two words of a PatientBanner draw the same text in a bound locale",
         "give each caption and each status word its own text: a field must not read as another, nor an unconfirmed identity as an "
         "unavailable one. A local extension of this compiler (ADR-082), not part of the shared contract"},
     {Code::PatientBannerCovered,
         "MDUX-X061",
         Severity::Error,
         "something would be drawn over a PatientBanner, or under it",
         "move the node, open list or notice away from the banner: only a container's own background may lie beneath it, on the "
         "screen and on a product's frame. A local extension of this compiler (ADR-082), not part of the shared contract"},
     {Code::PatientBannersDiffer,
         "MDUX-X062",
         Severity::Error,
         "a screen has two PatientBanners, or two screens of a product show the patient's identity with different fields or sizes",
         "keep one PatientBanner a screen, and give every banner of a product the same fields and the same [patientBanner] sizes and "
         "charsets, so identity is presented one way. A local extension of this compiler (ADR-082), not part of the shared contract"},
     {Code::ScreenLockCovers,
         "MDUX-X063",
         Severity::Error,
         "something would share pixels with a ScreenLock, or a screen has two",
         "give the ScreenLock room of its own: only a container's own background may lie beneath it, so that a locked screen never "
         "hides an alarm, a reading or a control. A local extension of this compiler (ADR-083), not part of the shared contract"},
     {Code::ScreenLockMisplaced,
         "MDUX-X064",
         Severity::Error,
         "a ScreenLock is on a modal layer, or on a screen a product can navigate away from",
         "put the ScreenLock on the product's frame, or on the only screen of a single-screen product, so that it is on display for as "
         "long as it is locked. A local extension of this compiler (ADR-083), not part of the shared contract"},
     {Code::UnlockWithoutKeyboardPath,
         "MDUX-X065",
         Severity::Error,
         "a SlideToUnlock lock is on a screen that declares focus_order or initial_focus, and a keyboard cannot slide it",
         "use HoldToUnlock, which the commit key can work, on a screen operated without a pointer. A local extension of this compiler "
         "(ADR-083), not part of the shared contract"},
     {Code::LockWordsNotDistinct,
         "MDUX-X066",
         Severity::Error,
         "two words of a ScreenLock draw the same text in a bound locale",
         "give the label its own text, and keep the locked, cleaning and release words apart: the words say which mode this is and "
         "when to let go. A local extension of this compiler (ADR-083), not part of the shared contract"},
     {Code::OverlappingRegions,
         "MDUX-X067",
         Severity::Error,
         "two regions of a RegionSelector share a pixel",
         "give each region its own half-open rectangle, so that a press names one region; neighbouring regions may share an edge. A "
         "local extension of this compiler (ADR-084), not part of the shared contract"},
     {Code::RegionOutsideImage,
         "MDUX-X068",
         Severity::Error,
         "a region does not lie wholly inside its image",
         "region coordinates are pixels from the image's top-left corner: move or shrink the region until it is inside the image. A "
         "local extension of this compiler (ADR-084), not part of the shared contract"},
     {Code::RegionLabelsNotDistinct,
         "MDUX-X069",
         Severity::Error,
         "two regions of a RegionSelector draw the same name in a bound locale",
         "name each region in full, its side included, in every locale: a left and a right site must not read alike. A local extension "
         "of this compiler (ADR-084), not part of the shared contract"},
     {Code::RegionTooSmall,
         "MDUX-X070",
         Severity::Error,
         "a region is too small to draw its outlines in",
         "make the region at least 32px by 32px; a touch profile may ask for more. A local extension of this compiler (ADR-084), not "
         "part of the shared contract"},
     {Code::RoleSetMalformed,
         "MDUX-X071",
         Severity::Error,
         "a recipe's [roles] table is not a closed role set this screen can be a variant of",
         "name two to eight distinct roles of lowercase letters and digits, make 'active' one of them, end the package id in '-' and "
         "the active role, and write @roles on at least one node: a set nothing is gated by is not a role variant. A local extension of "
         "this compiler (ADR-085), not part of the shared contract"},
     {Code::RoleListEmpty,
         "MDUX-X072",
         Severity::Error,
         "an @roles annotation names no role",
         "write the roles that may use the node, @roles(service), or remove the annotation: an empty list would gate a node away "
         "from everyone or from no one, and either is a guess. A local extension of this compiler (ADR-085), not part of the shared contract"},
     {Code::DuplicateRole,
         "MDUX-X073",
         Severity::Error,
         "an @roles annotation names a role twice",
         "name each role once. A local extension of this compiler (ADR-085), not part of the shared contract"},
     {Code::RoleGateNotAdmitted,
         "MDUX-X074",
         Severity::Error,
         "this node may not be gated to roles",
         "only a Button, IconButton, Label, Paragraph, Divider, Checkbox, Switch, ToggleButton, Slider or Stepper may be, directly in the "
         "screen or in a Row, Column, Grid or Overlay, never @safety_critical, never the initial focus, and never a name the screen's "
         "other rules require; a critical control, an alarm, a banner or a lock is absent for no role. A local extension of this "
         "compiler (ADR-085), not part of the shared contract"},
     {Code::ProductRolesDiffer,
         "MDUX-X075",
         Severity::Error,
         "a product and the screens it holds are not compiled for one role",
         "a product is one role's: every screen, layer and frame that is a role variant must be the variant of the product's role, "
         "the product's id must end in '-' and that role, and a role product holds no screen no control of its role reaches. A local "
         "extension of this compiler (ADR-085), not part of the shared contract"}
     }
};

}  // namespace

std::span<const CodeInfo> registry() noexcept { return table; }

const CodeInfo* tryInfo(Code code) noexcept {
    for (const CodeInfo& row : table) {
        if (row.code == code) {
            return &row;
        }
    }
    return nullptr;
}

const CodeInfo& info(Code code) {
    if (const CodeInfo* row = tryInfo(code)) {
        return *row;
    }
    // Fails loudly rather than returning the first row.
    //
    // An earlier revision returned `table.front()` on the argument that the completeness test makes
    // this unreachable. Two reviewers objected independently, and they were right: the completeness
    // test covers every *enumerator*, and `Code` has a fixed underlying type, so
    // `static_cast<Code>(200)` is a well-formed value of the type that no enumerator names. A cast,
    // a value read from data, or an uninitialised member would all have mapped silently to
    // MEDUI-E000 - "the recipe file could not be opened" - with that code's severity and fix hint
    // attached to an unrelated failure. A registry whose purpose is that a code means one thing
    // cannot have a path that quietly assigns the wrong one.
    //
    // Throwing is available here because this is the host-tools zone (ADR-004, ADR-005): the
    // compiler never reaches a device, and `tools/CMakeLists.txt` says as much. Callers that need
    // the non-throwing form have `tryInfo()`.
    throw std::logic_error{
        std::format("mdux::tools::medui::info: no registry row for Code value {}. Every enumerator "
                    "must have a row in Diagnostics.cpp's table; a value outside the enumerators "
                    "means a cast or an uninitialised Code reached this call.",
                    static_cast<unsigned>(code))};
}

std::string_view id(Code code) { return info(code).id; }

std::string legacyId(Code code) {
    const std::string_view canonical = id(code);
    // An implementation-local code was never published under another spelling.
    if (!canonical.starts_with("MEDUI-E")) {
        return std::string{canonical};
    }
    return std::string{"MDX"} + std::string{canonical.substr(5)};
}

std::span<const std::string_view> retired() noexcept {
    static constexpr std::array<std::string_view, 0> none{};
    return none;
}

cli::Diagnostic diagnose(Code code, std::string file, std::size_t line, std::size_t column,
                         std::string message, std::string fixHint) {
    const CodeInfo& row = info(code);
    return cli::Diagnostic{.file = std::move(file),
                           .line = line,
                           .column = column,
                           .code = std::string{row.id},
                           .severity = row.severity,
                           .message = std::move(message),
                           .fixHint = fixHint.empty() ? std::string{row.fixHint} : std::move(fixHint)};
}

}  // namespace mdux::tools::medui
