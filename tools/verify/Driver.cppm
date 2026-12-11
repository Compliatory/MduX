// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-02
//
// MduX — mdux.tools.verify.driver
// Role: Host-only rendered-truth verification driver for committed screen bundles.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host-tools zone)
// Compliance: ADR-007 Evidence pipeline doctrine
// Compliance: ADR-014 What rendered-truth verification checks, and what it cannot
// Compliance: ADR-033 Declared text contrast minima
// Compliance: ADR-031 Interaction and data-quality states (decision 8: the state matrix and its goldens)
// LLM: Read ADR-014 and include/mdux/verify/Verify.cppm first. Predicates belong to governed mdux.verify; this driver
//      owns I/O and Vulkan, and must not reimplement a predicate or name a Vulkan type in its interface.
//
// The governed predicates live in `mdux.verify`; this module owns everything they deliberately do
// not: artifact I/O, complete obligation enumeration, a headless Vulkan device, offscreen rendering
// and actionable diagnostics. It is neither installed nor linked into a device target.

module;

export module mdux.tools.verify.driver;

import std;
import mdux.core.units;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.cli;
import mdux.verify;

export namespace mdux::tools::verify {

inline constexpr std::string_view toolName = "mdux-verify-ui";

/// Stable process outcomes. In particular, an impossible run is not a verification failure.
enum class RunState : std::uint8_t {
    Passed,
    ChecksFailed,
    CouldNotRun,
    /// The one impossibility a host may legitimately have: no Vulkan 1.3 device to render on.
    /// Every other impossibility is `CouldNotRun` and must not be mistaken for an absent GPU.
    NoRenderDevice,
};

enum class ObligationKind : std::uint8_t { Golden, Text, State };

/// One item in the complete plan, owned so it remains usable after artifact readers return.
struct Obligation {
    ObligationKind kind{ObligationKind::Golden};
    std::string    nodeId;
    std::string    scope;
    std::string    check;
    /// For a `State` obligation, the state the node is drawn in, e.g. `interaction:Disabled` or
    /// `quality:Stale` (#455); empty otherwise, and for the screen's worst-case budget obligation.
    std::string    state{};

    [[nodiscard]] bool operator==(const Obligation&) const = default;
};

struct PlanResult {
    std::vector<Obligation>                   obligations;
    std::vector<mdux::tools::cli::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept {
        return diagnostics.empty();
    }
};

/**
 * @brief One `goldens.json` entry, owned so it outlives the reader, with a `view()` into it.
 *
 * The committed-goldens reader is exposed (#321, ADR-021) so the scenario-capture driver discharges
 * the identical golden obligations against a scenario's capture frames. `readGoldens()` performs the
 * same canonical-form, duplicate-id and unknown-check refusals it always has; nothing about that
 * changed when it moved out of the anonymous namespace.
 */
struct OwnedGolden {
    std::string                       nodeId;
    mdux::medui::NodeRect             bounds{};
    std::string                       textKey;
    std::string                       colorToken;
    std::vector<mdux::verify::CvCheck> checks;

    [[nodiscard]] mdux::verify::GoldenEntry view() const noexcept {
        return mdux::verify::GoldenEntry{.nodeId = nodeId, .bounds = bounds, .textKey = textKey, .colorToken = colorToken, .cvChecks = checks};
    }
};

/// Parses a committed `goldens.json`, sets `digestOut` to its lowercase-hex SHA-256, and reports one
/// diagnostic (VUI002/VUI003) per fault. `std::nullopt` on any fault.
[[nodiscard]] std::optional<std::vector<OwnedGolden>>
readGoldens(const std::filesystem::path& path, std::string& digestOut, std::vector<mdux::tools::cli::Diagnostic>& diagnostics);

/**
 * @brief Enumerates the entire golden-by-scope and text-by-approved-locale obligation set.
 *
 * Pure and exposed for direct library tests. Production obtains `goldens` from the committed
 * sidecar; this function deliberately does not render or construct synthetic expectations.
 */
[[nodiscard]] PlanResult enumerate(const mdux::medui::ScreenPackage& screen, std::span<const mdux::verify::GoldenEntry> goldens);

/// An owning copy of the governed outcome, suitable for #254's later serialization stage.
struct Outcome {
    mdux::verify::Finding   finding{mdux::verify::Finding::Held};
    std::string             nodeId;
    std::string             scope;
    std::string             check;
    mdux::medui::NodeRect   expected{};
    mdux::medui::NodeRect   found{};
    bool                    foundValid{false};
    mdux::core::ColorRgba8  expectedColor{};
    mdux::core::ColorRgba8  foundColor{};
    bool                    foundColorValid{false};
    std::size_t             glyphIndex{0};
    // Appended, not slotted beside `check`: this is an exported aggregate a caller may initialise
    // positionally, the same reason `Invocation`'s `frameImageDirectory` is last.
    mdux::verify::ObservationProfile profile{};  ///< which observation produced this outcome (ADR-016)
    /// What a golden check measured ink against (#439): the ground under the node and the UNORM
    /// slack (`mdux::verify::groundThresholdOf()`) with which it told ink from it, and the slack
    /// (`mdux::verify::blendToleranceOf()`) with which it accepted ink as a blend. Set only for golden
    /// outcomes (`measuredAgainstGround`); a text outcome leaves it false. Appended for the same
    /// positional-initialisation reason as `profile`. Not written to any committed artifact.
    mdux::core::ColorRgba8 ground{};
    std::size_t            groundThreshold{0};
    std::size_t            blendTolerance{0};
    bool                   measuredAgainstGround{false};
    /// The second colour a `ColorHash` check accepted besides the tint (#432): the paired ink of a
    /// labelled button in a locale scope (`GoldenExpectation::hasInk()` / `ink()`). `hasInk` is false
    /// for every other obligation, whose acceptance rule is the tint alone. Appended for the same
    /// positional-initialisation reason as `profile`. Not written to any committed artifact.
    mdux::core::ColorRgba8 ink{};
    bool                   hasInk{false};
    /// The border colour a `ColorHash` check also accepted (#524), for a button's face in every scope.
    mdux::core::ColorRgba8 border{};
    bool                   hasBorder{false};
    /// `Obligation::state` of the obligation this discharges; empty for a golden or text outcome.
    std::string            state{};

    [[nodiscard]] bool held() const noexcept {
        return finding == mdux::verify::Finding::Held;
    }
};

/**
 * @brief Runs every golden and mandatory-text obligation for one render scope against one frame.
 *
 * The per-scope check loop `run()` already performs, factored out unchanged so the scenario-capture
 * driver (#321, ADR-021) discharges the identical rendered-truth obligations against the frame a
 * `.scenario` capture settled - a different frame, the same checks, the same `mdux.verify`
 * expectations derived from the committed artifacts.
 *
 * @param screen  the compiled screen the frame was rendered from
 * @param goldens the committed `goldens.json` entries, as `run()` read them
 * @param scope   the render scope - an approved locale, or the locale-free scope
 * @param binding the authenticated text binding for `scope`'s locale, or `nullptr` for a textless
 *                screen or the locale-free scope
 * @param atlas   the coverage sheet the bound font package describes; empty when `binding` is null
 * @param frame   the readback to check
 *
 * `failure` is set only when validation and rendering have drifted apart - a golden naming a node
 * that vanished, or an expectation that became unconstructible after the pre-render pass accepted it.
 * A caller treats that as an impossible run (VUI008 / `CouldNotRun`), never as a check that did not
 * hold. When it is empty, `outcomes` holds exactly one entry per enumerated obligation for `scope`.
 */
struct FrameEvaluation {
    std::vector<Outcome>       outcomes;
    std::optional<std::string> failure;
};

/**
 * @brief One word the verifier looks for in a frame.
 *
 * A `Label`, `Paragraph`, `Button` or `CriticalButton` has one, and it is the node itself. A choice
 * control (#449) has one per word, in that word's own rectangle: the verifier states each as a
 * captioned face over `choiceLabel()`, which is what the runtime draws there, so the button's
 * predicates apply unchanged.
 */
struct TextTarget {
    mdux::medui::CompiledNode node{};   ///< the node, or `choiceWord()` of it
    std::string_view          owner{};  ///< the screen node the word belongs to
    std::string               id{};     ///< the obligation's: the node's id, or `<node>/<n>` for a choice word
    /// The value a choice control must be bound to for this word to be drawn: 1 for a `Switch`'s second
    /// word, 0 otherwise.
    std::uint32_t value{0};
    /// 0 for the static frame; `n` for the frame drawn with `TextTargets::views[n - 1]` in place of its
    /// control's static view: another page, an open `Dropdown`, another wheel position (#486).
    std::size_t frame{0};
};

/// Every `TextTarget` of a screen, in screen order. An expectation points into it.
struct TextTargets {
    std::vector<TextTarget> targets;
    /// The views a selection control's words need beyond the static frame; their `nodeId`s point into
    /// the screen.
    std::vector<mdux::medui::SelectionSlot> views;
    /// The tables whose cell words need other values than the static frame's (#492). Their frames
    /// follow `views`'.
    struct TableView {
        std::string_view nodeId{};
        std::uint32_t    shift{0};
    };
    std::vector<TableView> tableViews;
    /// The notices of a screen's `Toast` (#536), each needing a frame with it posted. Their frames follow `tableViews`'.
    struct NoticeView {
        std::string_view nodeId{};
        std::uint32_t    message{0};
    };
    std::vector<NoticeView> noticeViews;
    /// The states of the screen's confirmed actions (#540): armed, or a hold or slide at its start, middle and end.
    /// Their frames follow `noticeViews`'.
    std::vector<mdux::medui::ConfirmView> confirmViews;
    /// The states of an entry in each quantity input (#541), written with ASCII digits and a point: the run writes them
    /// as its locale does. Their frames follow `confirmViews`'.
    std::vector<mdux::medui::QuantityView> quantityViews;
    /// One state of a limit editor (#542): the pair in force and the edit over it, if any.
    struct LimitCase {
        mdux::medui::LimitSlot slot{};
        mdux::medui::LimitView view{};
    };
    /// The states of each limit editor beyond the rest frame. Their frames follow `quantityViews`'.
    std::vector<LimitCase> limitViews;
    /// The unlock states of a `ScreenLock` that write another word than the rest frame (#548). Their frames follow
    /// `limitViews`'.
    std::vector<mdux::medui::LockView> lockViews;
    /// Each region of each `RegionSelector` selected (#549), for the name written under the picture. Their frames
    /// follow `lockViews`'.
    std::vector<mdux::medui::ChoiceSlot> regionViews;
};

/**
 * @brief The rows a verification run binds to a screen's tables (#492), and the storage under them.
 *
 * Every table holds `max_rows` rows. A word cell shows word `(row + column + shift)`, a numeric cell
 * a number of at most two digits that its column's rendering holds.
 */
struct TableData {
    std::deque<std::vector<mdux::medui::TableCell>> cells;
    std::vector<mdux::medui::TableSlot>             slots;
};

/// What a `TableData` shows.
struct TablePage {
    bool             last{false};       ///< the last page rather than the first
    bool             qualities{false};  ///< cells carry each data-quality member in turn
    std::string_view shiftedNode{};     ///< the one table whose words are moved by `shift`
    std::uint32_t    shift{0};
};

[[nodiscard]] TableData tableData(const mdux::medui::ScreenPackage& screen, const TablePage& page = {});

[[nodiscard]] TextTargets textTargets(const mdux::medui::ScreenPackage& screen);

/// The values every choice control of `screen` is bound to for a static render: `value` for a
/// `Switch`, the first for every other, so each control is drawn with a mark and each word is drawn.
[[nodiscard]] std::vector<mdux::medui::ChoiceSlot> choiceSlots(const mdux::medui::ScreenPackage& screen, std::uint32_t value);

/// The views every selection control of `screen` has in the static render: closed at the first page
/// with the first option chosen (#486).
[[nodiscard]] std::vector<mdux::medui::SelectionSlot> selectionSlots(const mdux::medui::ScreenPackage& screen);

/// The views a selection control is shown in by the state matrix: the first, middle and last of its
/// pages or wheel positions, and for a `Dropdown` closed and open. Empty for another node.
[[nodiscard]] std::vector<mdux::medui::SelectionSlot> selectionStateViews(const mdux::medui::CompiledNode& node);

/// How many positions a range control is shown at: its minimum, middle and maximum.
inline constexpr std::uint32_t rangePositions = 3;

/// The slot that shows range control `node` at `position` of `rangePositions`; empty for another node.
[[nodiscard]] std::optional<mdux::medui::RangeSlot> rangeSlot(const mdux::medui::CompiledNode& node, std::uint32_t position);

/// Every range control of `screen` at its middle position, for a static render.
[[nodiscard]] std::vector<mdux::medui::RangeSlot> rangeSlots(const mdux::medui::ScreenPackage& screen);

/// The slot that shows a `ProgressBar`, `Bar` or `ArcGauge` at its minimum, middle or maximum
/// (`position` below `rangePositions`); empty for another node.
[[nodiscard]] std::optional<mdux::medui::ScalarSlot> scalarSlot(const mdux::medui::CompiledNode& node, std::uint32_t position);

/// Every scalar indicator of `screen` at `position`.
[[nodiscard]] std::vector<mdux::medui::ScalarSlot> scalarSlots(const mdux::medui::ScreenPackage& screen, std::uint32_t position = 1);

/// What is wrong with the way a scalar indicator showing `value`, or a `Scale`, is in `frame` (#490):
/// its fill, its marker or one of its zone bands is not where the compiled screen puts it, or the track
/// is filled beyond the value. Empty when the frame agrees, and for any other node.
[[nodiscard]] std::optional<std::string> indicatorMismatch(const mdux::verify::FramebufferView&  frame,
                                                           const mdux::medui::CompiledNode&      node,
                                                           std::optional<std::int64_t>           value,
                                                           const mdux::medui::ThemeBinding&      theme);

/// The data every chart of a screen is verified with (#491), and the storage its slots view.
struct ChartData {
    std::vector<std::vector<mdux::medui::ChartPoint>> points;
    std::vector<mdux::medui::ChartSlot>               slots;
};

/// A deterministic data set for each series of each chart: separated levels so that no series covers
/// another, one gap, one sample beyond the y range, and for bars a negative and a zero where the range
/// admits them.
[[nodiscard]] ChartData chartData(const mdux::medui::ScreenPackage& screen);

/// The data every `TrendChart` of a screen is verified with (#544), and the storage its slots view.
struct TrendData {
    std::vector<std::vector<mdux::medui::TrendSample>> samples;
    std::vector<std::vector<mdux::medui::TrendEvent>>  events;
    std::vector<mdux::medui::TrendSlot>                slots;
};

/// A deterministic history for each trend: its right edge past a midnight, every series losing the same two
/// stretches (one not written at all, one stated missing), one value beyond the y range and, where the chart
/// declares markers, two events.
[[nodiscard]] TrendData trendData(const mdux::medui::ScreenPackage& screen);

/**
 * @brief What is wrong with the way a `TrendChart` is in the frame (#544). `empty` is the screen with no data,
 *        `frame` shows `data`. Every measured sample's marker and every event's symbol and line must be where
 *        its instant puts it, joined samples must be joined, nothing at all may be drawn in the stretch with no
 *        data but the event lines, each time label must be centred on its tick and the right edge's date be
 *        written. Empty when it agrees, and for any other node.
 */
[[nodiscard]] std::optional<std::string> trendMismatch(const mdux::verify::FramebufferView& empty,
                                                       const mdux::verify::FramebufferView& frame,
                                                       const mdux::medui::CompiledNode&     node,
                                                       const TrendData&                     data,
                                                       const mdux::medui::ThemeBinding&     theme);

/**
 * @brief What is wrong with the way a chart is in the frame (#491). `empty` is the screen with no data:
 *        its plot must hold exactly the gridlines the screen declares, and its axes. `frame` shows
 *        `data`: each present datum's marker or bar must be there in its series colour, a bar pattern's
 *        holes included, and nothing may have been drawn across a gap. Empty when both agree, and for any
 *        other node.
 */
[[nodiscard]] std::optional<std::string> chartMismatch(const mdux::verify::FramebufferView& under,
                                                       const mdux::verify::FramebufferView& empty,
                                                       const mdux::verify::FramebufferView& frame,
                                                       const mdux::medui::CompiledNode&     node,
                                                       const ChartData&                     data,
                                                       const mdux::medui::ThemeBinding&     theme);

/// `switchedOn` is the same frame with every `Switch` on, needed only where the screen carries one;
/// `viewFrames` holds one frame per `TextTargets::views`, in order (#486). A text target named in
/// `skippedWords` is not checked and needs no frame: a scenario capture shows one view of a control. A node named in
/// `layeredNodes` is a reading with a live value over its field, which is two composites to `colorHash()` (#521).
[[nodiscard]] FrameEvaluation evaluateFrame(const mdux::medui::ScreenPackage&              screen,
                                            std::span<const mdux::verify::GoldenEntry>     goldens,
                                            mdux::verify::RenderScope                      scope,
                                            const mdux::medui::TextBinding*                binding,
                                            std::span<const std::byte>                     atlas,
                                            const mdux::verify::FramebufferView&           frame,
                                            const mdux::medui::ThemeBinding&               theme      = {},
                                            const mdux::verify::FramebufferView*           switchedOn = nullptr,
                                            std::span<const mdux::verify::FramebufferView> viewFrames   = {},
                                            std::span<const std::string>                   skippedWords = {},
                                            std::span<const std::string>                   layeredNodes = {});

/**
 * @brief One committed artifact the run bound, named by role rather than by filesystem path.
 *
 * #254 writes these into `verification.json`, which is byte-compared, and a path is exactly what
 * ADR-007 decision 5 keeps out of such a file: during a bake the screen bundle is read from
 * `${CMAKE_BINARY_DIR}/mdux_bake/screen/<id>/`, so a recorded path would name the machine that
 * produced the artifact. A role, an id and a digest identify the same input without that.
 *
 * The driver fills these where it already resolves and digests each artifact, so the writer has no
 * second resolution path to disagree with - the rule ADR-014 decision 2 states for expectations
 * applies just as much to the inputs the artifact names.
 */
struct BoundArtifact {
    std::string role;    ///< `screenPackage`, `goldens`, `shaderPackage`, `fontPackage`, `textPackage`
    std::string id;      ///< the artifact id; the screen's own id for its package and goldens
    std::string locale;  ///< the approved locale a text package carries; empty otherwise
    std::string sha256;  ///< lowercase hex, as every other evidence record spells a digest

    [[nodiscard]] bool operator==(const BoundArtifact&) const = default;
};

/**
 * @brief One member of the state matrix: a node, and one non-default state it can carry (#455).
 *
 * Exactly one of `interaction` and `quality` is non-zero. Which nodes can carry which is not decided
 * here: a case exists when `mdux::medui::StateBinding::create()` accepts its slot.
 */
struct StateCase {
    std::string           nodeId;
    mdux::medui::NodeRect bounds{};
    std::uint8_t          interaction{0};
    std::uint8_t          quality{0};
    std::string           label;  ///< `interaction:<Member>` or `quality:<Member>`, then `@status:<n>` for a shown state
    /// For a `StatusIndicator`, the state it shows beneath the mark - each has its own face colour -
    /// or nothing for the deferred indicator. Empty for every other node.
    std::optional<std::uint32_t> status{};
    /// For a choice control, the value it shows beneath the mark; for a range control, which of the
    /// `rangePositions`. Nothing for the unbound control, and for every other node.
    std::optional<std::uint32_t> value{};
    /// The option a `Focused` or `Pressed` mark is on; `bounds` is then that part of the node.
    std::uint8_t option{0};

    [[nodiscard]] bool operator==(const StateCase&) const = default;
};

/// Every stateful node of `screen`, in screen order, times every non-default state it can carry; a
/// `StatusIndicator` is taken once deferred and once per state it can show.
/// The states a `ConfirmAction` is drawn in besides the unarmed one (#540): armed, or its hold or slide at the
/// start, the middle and the end. Empty for any other node.
/// Every state of a `ScreenLock`'s unlock gesture that draws other than the rest frame (#548): half way and complete.
[[nodiscard]] std::vector<mdux::medui::LockView> lockStateViews(const mdux::medui::ScreenPackage& screen, const mdux::medui::CompiledNode& node);

[[nodiscard]] std::vector<mdux::medui::ConfirmView> confirmStateViews(const mdux::medui::ScreenPackage& screen,
                                                                    const mdux::medui::CompiledNode&   node);

[[nodiscard]] std::vector<StateCase> stateCases(const mdux::medui::ScreenPackage& screen);

/**
 * @brief The state matrix's obligations: three per case per scope, then one budget obligation per
 *        scope. Empty for a screen with no stateful node.
 */
[[nodiscard]] std::vector<Obligation> enumerateStates(const mdux::medui::ScreenPackage& screen, std::span<const std::string_view> scopes);

/// A static check of a node that says nothing while the node carries a state, and why (#455).
struct NotMeaningful {
    std::string nodeId;
    std::string check;
    std::string reason;

    [[nodiscard]] bool operator==(const NotMeaningful&) const = default;
};

/**
 * @brief What one state adds to a screen's draw list in one theme: the device-independent golden of
 *        its mark (#455, ADR-007).
 *
 * Taken from the draw list rather than from a frame, so it is a property of the committed inputs and
 * byte-compares on every toolchain. Coordinates are in quarter pixels, which absorbs the last bits
 * of a diagonal's float arithmetic. A mark does not depend on the locale.
 */
struct StateGolden {
    std::string              theme;  ///< the theme id, empty for the governed palette
    std::string              nodeId;
    std::string              state;
    std::size_t              vertices{0};
    std::size_t              indices{0};
    std::array<std::int32_t, 4> extent{};  ///< left, top, right, bottom of the added vertices, quarter pixels
    std::vector<std::string> colors{};     ///< distinct `#rrggbbaa`, in first-use order
    std::string              sha256{};     ///< over the added vertices: position, packed colour, draw mode
    std::string              refused{};    ///< the runtime's reason when it would not draw the state; else empty

    [[nodiscard]] bool operator==(const StateGolden&) const = default;
};

/// A theme the state goldens were taken in.
struct StateTheme {
    std::string                id;  ///< empty for the governed palette
    mdux::medui::ThemeBinding  binding;
};

/// The golden of every case in every theme, in theme order then case order. Device-free.
///
/// `words` is one authenticated locale, used for a range control only: without a font it draws neither
/// number nor thumb. `picture` is the baked image a `RegionSelector` is drawn over, which it needs for any mark (#549). A golden holds the mark's vertices, so which locale it is does not change it.
[[nodiscard]] std::vector<StateGolden> stateGoldens(const mdux::medui::ScreenPackage& screen,
                                                    std::span<const StateTheme>       themes,
                                                    const mdux::medui::TextBinding&   words   = {},
                                                    const mdux::medui::ImageBinding&  picture = {});

struct RunResult {
    RunState                                  state{RunState::CouldNotRun};
    std::size_t                               renderCount{0};
    /// The approved theme this run rendered in, or empty for the governed palette (#398). A pass
    /// is a claim about that appearance alone, so a result must say which one it was.
    std::string                               themeId;
    std::vector<Obligation>                   obligations;
    std::vector<Outcome>                      outcomes;
    std::vector<BoundArtifact>                inputs;
    std::vector<mdux::tools::cli::Diagnostic> diagnostics;

    /// The `VkPhysicalDeviceProperties.deviceName` of the device the run rendered on, verbatim.
    /// Empty when the run never reached a device. Not committed to any artifact - `verification.json`
    /// is byte-compared and a device name is host-dependent (ADR-007 decision 5) - but the derived
    /// MEDUI-PROFILE-RENDERED evidence envelope (#314, uncommitted) records it as its `backend`.
    std::string  backend;
    /// The `RunOptions::minContrast` this run was asked to check, 0 for none (#439). A check parameter
    /// of the derived evidence's `configuration` token.
    double       minContrast{0.0};
    /// The minima the screen's `report.json` declares (ADR-033), in hundredths, and the nodes the
    /// stricter one applies to. Zero for a screen that declares none, which only a screen drawing no
    /// text may do. Bound into the derived evidence's `configuration` token.
    std::uint32_t            textCentiRatio{0};
    std::uint32_t            safetyCriticalCentiRatio{0};
    std::vector<std::string> safetyCriticalNodes;
    /// The rendered surface, for the derived envelope's producer-scoped `configuration` token.
    std::int32_t surfaceWidth{0};
    std::int32_t surfaceHeight{0};

    /// Diff images this run wrote, one per render scope that had a failure. Empty when nothing
    /// failed, and empty when no destination was configured.
    ///
    /// Paths rather than digests, and it is worth saying why that is not the inconsistency it looks
    /// like beside `inputs`. `BoundArtifact` names inputs by digest because #254 commits them to a
    /// byte-compared file, where a path would name the machine that baked it. Nothing here is
    /// committed: these are attachments for a person, and what a person needs from one is where it
    /// is. See `mdux.tools.verify.diff` for why the image stays outside the artifact entirely.
    std::vector<std::filesystem::path> diffImages;

    /// Frame images this run wrote, one per render scope, pass or fail. Empty when no destination
    /// was configured.
    ///
    /// A diff image answers "why did this fail"; this one answers "what does this screen look
    /// like", which is a question a passing run is the only one that can answer honestly. Same
    /// storage rule as `diffImages`: paths, because these are attachments for a person and nothing
    /// here is committed.
    std::vector<std::filesystem::path> frameImages;

    /// The static checks that are not meaningful under a state, for the nodes that can carry one.
    std::vector<NotMeaningful> notMeaningful;
    /// The state goldens of the screen in the governed palette and in every approved theme.
    std::vector<StateGolden> stateGoldens;
    /// Renders the state matrix needed, counted apart from `renderCount`'s one per scope.
    std::size_t stateRenderCount{0};
    /// Frames the motion obligations rendered (#531).
    std::size_t motionRenderCount{0};
};

/**
 * @brief What a run is allowed to choose, which is locations and never expectations.
 *
 * Epic #16 states the rule this struct is held to - "the caller chooses locations, not expectations"
 * - and ADR-014 decision 2 is why: a verifier whose scope is an argument reports on whatever it was
 * asked about, in a file that reads as though it reported on the screen. So there is no member here
 * that could narrow, widen or substitute what is checked. Both of these move bytes; neither moves a
 * claim.
 */
struct RunOptions {
    /// Where the committed artifacts other than the screen bundle live - the `generated/` tree the
    /// shader, font and text packages sit under. The single-argument `run()` derives it from the
    /// bundle's own path.
    ///
    /// Empty is legal and means the current directory, which is what that derivation yields for a
    /// relative bundle like `screen/<id>`. So this is deliberately not checked for emptiness: an
    /// artifact that cannot be found is reported as the unreadable path it is (VUI005, VUI006),
    /// which names the file and is more use than a guess about why the root was wrong.
    std::filesystem::path artifactRoot;

    /// Where to write a diff image for each render scope that fails. Empty means write none, which
    /// is what a run that only wants a verdict asks for. Created if it does not exist.
    std::filesystem::path diffImageDirectory;

    /// Where to write the rendered frame for each render scope, whether or not it failed. Empty
    /// means write none. Created if it does not exist.
    ///
    /// Undimmed and unannotated, unlike the diff image: this is the frame the checks ran against, so
    /// anything drawn on it would be this tool's opinion about a screen rather than the screen. It
    /// moves bytes and never a claim - the same obligations run, in the same scopes, and the same
    /// status is returned whether or not it is set.
    std::filesystem::path frameImageDirectory;

    /// The id of the approved theme to render and check in, or empty for the governed palette every
    /// frame used before #398.
    ///
    /// Unlike the three members above this one changes *which colours are expected*, not where bytes
    /// go, so it is the one place this struct admits a choice of expectation - and it admits it only
    /// from the screen's own closed set: an id the screen did not approve is refused (VUI012), and
    /// the colours come from the committed theme package the screen's manifest names by digest, never
    /// from the caller. A run says in its summary which theme it checked, because a pass in `dark`
    /// is a claim about `dark` alone; every approved theme is checked by its own run.
    std::string themeId;

    /// Which of the screen's two compiled arrangements to render and check (ADR-056). A right-to-left
    /// run reflects the committed goldens across the surface, runs the same obligations on the mirrored
    /// nodes and then holds each node's pixels against the left-to-right frame: unchanged where it is
    /// never mirrored, reflected where it is a directional `Icon` (`VUI017`). The text it draws is the
    /// approved locales', so it proves layout and not a right-to-left translation.
    mdux::medui::LayoutDirection direction{mdux::medui::LayoutDirection::LeftToRight};

    /// An additional least contrast ratio a text may have against the ground under it (MEDUI-DEC-016
    /// L01, #428), or 0 for none. Every run already holds each rendered text to the minima its screen
    /// declares (ADR-033); this can only raise them. Unlike every member above it adds a *claim*, and
    /// any figure given here is the caller's own. A text below the minimum in force is a `VUI013` error
    /// naming the node and the ratio measured in the frame. It adds no obligation to the committed
    /// artifact.
    double minContrast{0.0};
};

/// The contrast of a text as it was drawn.
struct MeasuredContrast {
    double                 ratio{0.0};
    mdux::core::ColorRgba8 ink{};     ///< the pixel of the strongly covered texels farthest from the ground
    mdux::core::ColorRgba8 ground{};  ///< the commonest pixel of the node outside every placed glyph
    bool                   repainted{false};  ///< symbols only: a covered pixel is not the symbol's tint
};

/**
 * @brief Measures the contrast between a text and its ground in a rendered frame (ADR-033).
 *
 * Reads pixels, so a composition the token check cannot see - a glyph at partial coverage over a
 * face, a colour the runtime chose differently - is measured as an operator would see it. The ground
 * is the commonest colour of the node outside every placed glyph (of the whole node when the glyphs
 * cover it entirely). The ink is, among the pixels whose baked coverage is at least half the run's
 * highest, the one contrasting most with that ground: an anti-aliased edge cannot lower the figure
 * and nothing outside the glyphs can raise it.
 *
 * @return nothing when no such pixel lies inside the frame, which is a text that cannot be measured
 */
[[nodiscard]] std::optional<MeasuredContrast> measureTextContrast(const mdux::verify::FramebufferView&  frame,
                                                                  const mdux::verify::TextExpectation& expectation);

/**
 * @brief Measures the contrast between an `Icon` and its ground in a rendered frame (ADR-036).
 *
 * The figure is the least one over the positions the compiled rectangles cover, each against the
 * commonest pixel of the node outside them (`beneath` when the symbol covers the whole node) and
 * against each uncovered pixel beside it. A symbol not drawn, or drawn in part, therefore fails.
 *
 * `repainted` is set when a covered pixel is not `tint`: something drew over that part of the symbol,
 * which fails however well the overpaint contrasts.
 *
 * @return nothing when the node does not lie inside the frame or holds no rectangle
 */
[[nodiscard]] std::optional<MeasuredContrast> measureIconContrast(const mdux::verify::FramebufferView& frame,
                                                                  const mdux::medui::NodeRect&         node,
                                                                  const mdux::medui::IconSpec&         icon,
                                                                  mdux::core::ColorRgba8               beneath,
                                                                  mdux::core::ColorRgba8               tint, bool mirrored = false);

/**
 * @brief Reads the mark in a rendered frame and compares it with what its node encodes (#493, ADR-048).
 *
 * The decoder sees the node's pixels and nothing of the node's module grid. Every pixel must be the
 * mark's paper or its ink, and what is read must be the payload, at the authored correction level or
 * symbology.
 *
 * @return nothing when the frame scans to the payload, otherwise why not
 */
[[nodiscard]] std::optional<std::string> scanMark(const mdux::verify::FramebufferView& frame,
                                                  const mdux::medui::NodeRect&         node,
                                                  const mdux::medui::MarkSpec&         mark);

/// The declared minimum, in hundredths, that applies to `nodeId` in this run; 0 when none is declared.
[[nodiscard]] std::uint32_t contrastMinimumOf(const RunResult& result, std::string_view nodeId) noexcept;

/// Reads `<screenDirectory>/{package,goldens}.json`, resolves every referenced artifact and runs.
[[nodiscard]] RunResult run(const std::filesystem::path& screenDirectory);

/// Test/integration overload with an explicit committed-artifact root (`generated/`).
[[nodiscard]] RunResult run(const std::filesystem::path& screenDirectory, const std::filesystem::path& artifactRoot);

/// The full form. Every member of `options` may be empty; see `RunOptions` for what each empty value
/// means, and in particular why an empty `artifactRoot` is supported input rather than a mistake.
[[nodiscard]] RunResult run(const std::filesystem::path& screenDirectory, const RunOptions& options);

/// `frameImageDirectory` is last rather than beside its sibling, and deliberately: this is an
/// exported aggregate, so a caller may initialise it positionally, and inserting a `path` before
/// `format` would silently rebind an existing third argument from a `Format` to a path. Appending
/// leaves every such call site compiling and meaning what it did.
struct Invocation {
    std::filesystem::path    screenDirectory;
    std::filesystem::path    diffImageDirectory;
    mdux::tools::cli::Format format{mdux::tools::cli::Format::Text};
    std::filesystem::path    frameImageDirectory;
    /// Where to write `<screen>.medui-evidence.json`, the derived MEDUI-PROFILE-RENDERED envelope
    /// (#314). Empty means write none. Appended for the same positional-init reason as
    /// `frameImageDirectory`. Never committed and never byte-compared (ADR-014 D4, ADR-007 D5).
    std::filesystem::path    meduiEvidenceDirectory;
    /// `--theme=<id>`: render and check in one approved theme. Empty means the governed palette.
    std::string themeId;
    /// `--min-contrast=<ratio>`: see `RunOptions::minContrast`. Zero means no check.
    double minContrast{0.0};
    /// `--direction=rtl`: see `RunOptions::direction`.
    mdux::medui::LayoutDirection direction{mdux::medui::LayoutDirection::LeftToRight};
    /// `--product=<bundle>`, in place of `--screen`: check that product's composed frames (#529).
    std::filesystem::path productDirectory{};
};

[[nodiscard]] std::string usage();
[[nodiscard]] Invocation  parseArguments(std::span<const std::string_view> arguments);
[[nodiscard]] Invocation  parseArguments(int argc, const char* const* argv);

/// 0 pass, 1 verification failure, 2 usage, 3 run impossible.
[[nodiscard]] constexpr int exitStatus(RunState state) noexcept {
    switch (state) {
        case RunState::Passed:
            return 0;
        case RunState::ChecksFailed:
            return 1;
        case RunState::CouldNotRun:
        case RunState::NoRenderDevice:
            return 3;
    }
    return 3;
}

// ---------------------------------------------------------------------------
// A product's composed frames (#529, ADR-059), implemented in Composite.cpp. The comparisons are exact: both sides are
// the same geometry drawn by the same renderer, so a tolerance would only hide a part drawn over another.
// ---------------------------------------------------------------------------

/// A read-back frame, rows tightly packed.
struct Raster {
    std::span<const mdux::core::ColorRgba8> pixels{};
    std::int32_t                            width{0};
    std::int32_t                            height{0};
};

/// A node a layer may never cover, by name.
struct ReservedRegion {
    std::string          nodeId{};
    mdux::medui::NodeRect bounds{};
};

/**
 * @brief What is wrong with a layer drawn over a screen; empty when nothing is.
 *
 * `base` is the screen and its frame, `composite` the same with the layer drawn over, `alone` the layer by itself.
 * Outside `extent` the base must show unchanged; inside it the layer alone must; and no reserved region may meet
 * `extent`, whether or not it has anything drawn in it now.
 */
[[nodiscard]] std::vector<std::string> checkLayerComposite(Raster base, Raster composite, Raster alone, mdux::medui::NodeRect extent,
                                                           std::span<const ReservedRegion> reserved);

/// What is wrong with a screen drawn with the frame: each must show its own nodes as it does alone.
[[nodiscard]] std::vector<std::string> checkFrameComposite(Raster composed, Raster frame, Raster screen,
                                                           std::span<const mdux::medui::NodeRect> frameNodes,
                                                           std::span<const mdux::medui::NodeRect> screenNodes);

struct CompositeResult {
    RunState                                  state{RunState::CouldNotRun};
    std::size_t                               compositions{0};  ///< composed frames checked
    std::vector<mdux::tools::cli::Diagnostic> diagnostics{};
};

/**
 * @brief Renders and checks every composition of the product in `productDirectory`.
 *
 * Every screen package is held to the digest `product.json` records. One composition per locale of the screen, in
 * `options.themeId` and `options.direction`. Layers open from the screens whose compiled edges name them.
 */
[[nodiscard]] CompositeResult runProduct(const std::filesystem::path& productDirectory, const RunOptions& options);

}  // namespace mdux::tools::verify
