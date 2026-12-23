// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/conformance
// Role: The pinned `MEDUI-PROFILE-INTERACTION` and `MEDUI-PROFILE-KEYBOARD` observation vectors, run against the real input types.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-016 Locally versioned observation profiles
// Compliance: ADR-018 Bounded input, application update order and action policy
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: Runs INTERACTION I01-I06 and KEYBOARD K01-K03 through EventQueue, PressLatch, KeyboardOperator, FieldEditor,
//      resolvePress and normalizeSurfacePoint. A vector MduX cannot satisfy goes in knownGaps and must keep failing;
//      never make the harness compensate for a missing capability, or the gap list stops being true and a claim
//      could be added on a harness-only pass. A `boundary` runs through FrameBoundary, FrameSnapshot::join and
//      clockScalars (ADR-094): keep every observation of it one of theirs.
//
// `spec/profiles.md` rules I01-I06 and K01-K03. A vector names a surface, a back-to-front node list, an
// operation (`normalize`, `hit`, `events`, `edit`, `boundary`) and the observable outcome. `Harness` below is
// the host loop those vectors describe, wired the way `examples/support/MonitorApp.hpp`'s `updateMonitor()`
// wires it (ADR-018 clause 6): events are admitted to a caller-owned `EventQueue`, an overflow discards the
// batch and cancels both arms, and the rest is `PressLatch`, `KeyboardOperator`, `resolvePress()` and
// `FieldEditor`. Eligibility and removal are the host's state (ADR-018 keyboard amendment), so the harness
// holds them; nothing else in the harness decides an outcome.
//
// ## The claim, and why it is not made
//
// `medui-conformance.toml` claims neither profile (#437). Since the pin of MEDUI-DEC-019 `knownGaps` is empty and
// every vector passes; what follows is the mechanism, which stays for a vector a later pin adds. The result is split in two:
// every vector not in `knownGaps` must pass, and every vector in it must still fail. A gap that starts to pass
// fails the suite until it is removed, so the list can only shrink; a gap is a returned mismatch, so a vector
// that throws fails the suite instead of satisfying its gap; and `medui-conformance.toml` may claim a
// profile only once no gap of that profile remains, which `claimBlockedBy()` checks. The publication of the
// evidence at the exact commit is a separate step that remains for a human.

import std;
import speclab;
import mdux.core.result;
import mdux.core.units;
import mdux.evidence.json;
import mdux.font.schema;
import mdux.medui.input;
import mdux.medui.reading;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.tools.schema;
import mdux.tools.toml;

#include "../framework/SpecLabBridge.hpp"
#include "../conformance/CorpusFixture.hpp"

namespace {

namespace json = mdux::evidence::json;
namespace ms   = mdux::medui;
using namespace mdux::conformance;

inline constexpr std::string_view interactionProfile = "MEDUI-PROFILE-INTERACTION";
inline constexpr std::string_view keyboardProfile    = "MEDUI-PROFILE-KEYBOARD";

// ---------------------------------------------------------------------------
// Vectors MduX does not satisfy
// ---------------------------------------------------------------------------

/// A vector MduX cannot satisfy yet, with the reason. It must keep failing: a pass fails the suite.
struct KnownGap {
    std::string_view vector;  ///< the file stem under `conformance/profiles`
    std::string_view issue;   ///< where the gap is recorded
    std::string_view reason;
};

/// Empty since the re-pin to MedUI `68e23a6` (MEDUI-DEC-019), which made every vector start from a state an
/// implementation can be in. The mechanism stays: a vector a later pin adds and MduX cannot satisfy goes here.
inline constexpr std::array<KnownGap, 0> knownGaps{};

[[nodiscard]] const KnownGap* gapFor(std::string_view vector) {
    const auto found = std::ranges::find(knownGaps, vector, &KnownGap::vector);
    return found == knownGaps.end() ? nullptr : &*found;
}

// ---------------------------------------------------------------------------
// Reading a vector
// ---------------------------------------------------------------------------

[[nodiscard]] std::int64_t intOf(const json::Value& value, const std::filesystem::path& path) {
    const auto number = value.asInt();
    if (!number) {
        fail(std::format("{}: expected an integer", path.generic_string()));
    }
    return *number;
}

[[nodiscard]] std::vector<std::int64_t> intsOf(const json::Value& array, std::size_t count, const std::filesystem::path& path) {
    if (array.kind() != json::Value::Kind::Array || array.elements().size() != count) {
        fail(std::format("{}: expected an array of {} integers", path.generic_string(), count));
    }
    std::vector<std::int64_t> result;
    for (const json::Value& element : array.elements()) {
        result.push_back(intOf(element, path));
    }
    return result;
}

[[nodiscard]] std::optional<std::string> optString(const json::Value& object, std::string_view key) {
    const json::Value* found = object.find(key);
    if (found == nullptr || found->kind() != json::Value::Kind::String) {
        return std::nullopt;
    }
    return std::string{found->asString().value_or("")};
}

[[nodiscard]] bool optBool(const json::Value& object, std::string_view key) {
    const json::Value* found = object.find(key);
    return found != nullptr && found->kind() == json::Value::Kind::Bool && found->asBool().value_or(false);
}

/// Well-formed UTF-8 to scalars; the JSON reader only yields well-formed text, so a failure is a defect here.
[[nodiscard]] std::u32string scalarsOf(std::string_view text, const std::filesystem::path& path) {
    std::u32string result;
    for (std::size_t at = 0; at < text.size();) {
        const auto        lead   = static_cast<unsigned char>(text[at]);
        const std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 0;
        if (length == 0 || at + length > text.size()) {
            fail(std::format("{}: text is not well-formed UTF-8", path.generic_string()));
        }
        char32_t scalar = length == 1 ? lead : lead & (0xFFu >> (length + 1));
        for (std::size_t i = 1; i < length; ++i) {
            scalar = (scalar << 6) | (static_cast<unsigned char>(text[at + i]) & 0x3Fu);
        }
        result.push_back(scalar);
        at += length;
    }
    return result;
}

[[nodiscard]] std::string utf8Of(std::span<const char32_t> scalars) {
    std::string result;
    for (const char32_t scalar : scalars) {
        if (scalar < 0x80) {
            result.push_back(static_cast<char>(scalar));
        } else if (scalar < 0x800) {
            result.push_back(static_cast<char>(0xC0 | (scalar >> 6)));
            result.push_back(static_cast<char>(0x80 | (scalar & 0x3F)));
        } else if (scalar < 0x10000) {
            result.push_back(static_cast<char>(0xE0 | (scalar >> 12)));
            result.push_back(static_cast<char>(0x80 | ((scalar >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (scalar & 0x3F)));
        } else {
            result.push_back(static_cast<char>(0xF0 | (scalar >> 18)));
            result.push_back(static_cast<char>(0x80 | ((scalar >> 12) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | ((scalar >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (scalar & 0x3F)));
        }
    }
    return result;
}

/// One node of a vector, as the host holds it: stable strings, because `CompiledNode` and
/// `KeyboardOperator` keep views into them.
struct VectorNode {
    std::string  id;
    std::string  component;
    std::string  source;
    std::string  action;
    std::string  requirement;
    ms::NodeRect rect;
    bool         eligible{true};
};

/// One entry of a vector's `events` array, by its own spelling.
struct VectorEvent {
    std::string               type;
    std::optional<std::int64_t> x;
    std::optional<std::int64_t> y;
    std::string               node;
    bool                      eligible{true};
    std::string               key;
    bool                      repeat{false};
    bool                      modified{false};
    std::optional<std::string> text;
    std::vector<std::uint8_t>  bytes;  ///< a paste's UTF-8, as the vector gives it
};

[[nodiscard]] ms::NodeRect intersect(const ms::NodeRect& a, const ms::NodeRect& b) {
    const std::int64_t left   = std::max<std::int64_t>(a.x, b.x);
    const std::int64_t top    = std::max<std::int64_t>(a.y, b.y);
    const std::int64_t right  = std::min<std::int64_t>(static_cast<std::int64_t>(a.x) + a.width, static_cast<std::int64_t>(b.x) + b.width);
    const std::int64_t bottom = std::min<std::int64_t>(static_cast<std::int64_t>(a.y) + a.height, static_cast<std::int64_t>(b.y) + b.height);
    return ms::NodeRect{.x      = static_cast<std::int32_t>(left),
                        .y      = static_cast<std::int32_t>(top),
                        .width  = static_cast<std::int32_t>(std::max<std::int64_t>(0, right - left)),
                        .height = static_cast<std::int32_t>(std::max<std::int64_t>(0, bottom - top))};
}

[[nodiscard]] ms::NodeRect rectFrom(const json::Value& array, const std::filesystem::path& path) {
    const std::vector<std::int64_t> v = intsOf(array, 4, path);
    return ms::NodeRect{.x = static_cast<std::int32_t>(v[0]), .y = static_cast<std::int32_t>(v[1]), .width = static_cast<std::int32_t>(v[2]), .height = static_cast<std::int32_t>(v[3])};
}

// ---------------------------------------------------------------------------
// The host loop
// ---------------------------------------------------------------------------

/// What one run of a vector observed, in the vector's own vocabulary.
struct Observed {
    std::string                           unsupported;  ///< non-empty: the vector asks for something MduX has no way to express
    std::vector<std::string>              outputs;      ///< one rendered string per output, in order
    std::vector<std::vector<std::string>> batchOutputs;
    std::string                           focused;      ///< empty = none
    std::string                           armed;        ///< empty = none
    std::string                           text;
    std::size_t                           caret{0};
    std::pair<std::int64_t, std::int64_t> selection{0, 0};  ///< the span the field holds, or the collapsed caret
    std::vector<std::size_t>              rejected;
    std::uint32_t                         dropped{0};
    bool                                  valid{true};
    std::optional<std::pair<std::int64_t, std::int64_t>> point;
    std::string                           target;       ///< a hit's node id, empty = none
    std::vector<std::string>              order;        ///< the steps a `boundary` took, as `FrameBoundary` accepted them
    std::string                           binding;      ///< `ok` or `fail`: what `FrameSnapshot::join()` answered
    std::optional<std::uint64_t>          capture;      ///< the frame `FrameBoundary::capture()` gave back
    std::string                           timeText;     ///< the scalars the bound time draws
};

class Harness {
public:
    Harness(const json::Value& inputs, const std::filesystem::path& path) : path_{path} {
        surface_ = intsOf(member(inputs, "surface", path), 2, path);
        for (const json::Value& entry : inputs.find("nodes") != nullptr ? requireArray(inputs, "nodes", path) : std::span<const json::Value>{}) {
            VectorNode node;
            node.id        = requireString(entry, "id", path);
            node.component = requireString(entry, "component", path);
            node.source    = optString(entry, "source").value_or("");
            node.action    = optString(entry, "action").value_or("");
            node.requirement = optString(entry, "requirement").value_or("");
            // MduX's compiled bounds are the effective rectangle: the explicit ancestor clip and the surface
            // are intersected into it, which is what the contract's half-open search does with all three.
            node.rect     = intersect(intersect(rectFrom(member(entry, "rect", path), path), rectFrom(member(entry, "clip", path), path)),
                                      ms::NodeRect{.x = 0, .y = 0, .width = static_cast<std::int32_t>(surface_[0]), .height = static_cast<std::int32_t>(surface_[1])});
            node.eligible = requireBool(entry, "eligible", path);
            nodes_.push_back(std::move(node));
        }
        rebuild();
    }

    /// What `seed()` made of the state a vector starts from.
    struct Seeded {
        std::string unsupported;      ///< non-empty: MduX has no way to hold a state the contract allows
        bool        refused{false};   ///< `FieldEditor` refused a caret or selection outside the text: `valid:false` (MEDUI-DEC-019)
    };

    /// Declares the focused node and the editable values the vector supplies. A caret or selection the editor refuses
    /// is the scenario's own fault and is reported as `refused`; the answer is always the editor's, never a comparison
    /// made here.
    [[nodiscard]] Seeded seed(const json::Value& inputs) {
        std::vector<mdux::font::CharsetRange> glyphs;
        if (const json::Value* list = inputs.find("glyphs")) {
            for (const json::Value& glyph : list->elements()) {
                const std::u32string scalars = scalarsOf(glyph.asString().value_or(""), path_);
                if (scalars.size() != 1) {
                    fail(std::format("{}: a glyph is one scalar", path_.generic_string()));
                }
                glyphs.push_back({scalars[0], scalars[0]});
            }
        } else {
            glyphs.push_back({U' ', U'\U0010FFFF'});
        }
        charset_ = std::move(glyphs);
        std::ranges::sort(charset_, {}, &mdux::font::CharsetRange::first);

        std::string unsupported;
        bool        refused = false;

        const std::size_t maxLength = inputs.find("maxLength") != nullptr ? static_cast<std::size_t>(intOf(*inputs.find("maxLength"), path_)) : 32;
        const std::u32string initial = inputs.find("text") != nullptr ? scalarsOf(optString(inputs, "text").value_or(""), path_) : std::u32string{};
        for (const VectorNode& node : nodes_) {
            if (node.component != "TextInput") {
                continue;
            }
            Field field;
            field.storage.assign(std::max<std::size_t>(maxLength, 1), U'\0');
            // `text` is the focused field's; `texts` gives, by node, what a field holds while it is not focused.
            std::u32string start = (inputs.find("focused") != nullptr && inputs.find("text") != nullptr) ? initial : std::u32string{};
            if (const json::Value* texts = inputs.find("texts"); texts != nullptr && texts->kind() == json::Value::Kind::Object) {
                if (const json::Value* own = texts->find(node.id)) {
                    start = scalarsOf(own->asString().value_or(""), path_);
                }
            }
            auto made = ms::FieldEditor::create(node.id, field.storage, start, charset_, {}, maxLength);
            if (!made) {
                fail(std::format("{}: the initial text is not a valid field value ({})", path_.generic_string(), ms::describe(made.error())));
            }
            field.editor = *made;
            fields_.emplace(node.id, std::move(field));
        }

        const json::Value* focused = inputs.find("focused");
        if (focused != nullptr && focused->kind() == json::Value::Kind::String) {
            keyboard_.focus(screen(), focused->asString().value_or(""), ms::LockBinding::unbound(screen()), ineligible_);
            followFocus();
            if (const json::Value* caret = inputs.find("caret"); caret != nullptr) {
                const auto at = fields_.find(std::string{focused->asString().value_or("")});
                if (at != fields_.end() && at->second.editor) {
                    const auto moved = at->second.editor->apply(ms::EditOp{.kind = ms::EditKind::MoveCaret, .caretTo = static_cast<std::size_t>(intOf(*caret, path_))});
                    refused = refused || !moved;  // `CaretOutOfRange`: the editor holds no caret outside its text
                    if (const json::Value* selection = inputs.find("selection"); selection != nullptr && moved) {
                        const std::vector<std::int64_t> range = intsOf(*selection, 2, path_);
                        if (range[0] < 0 || range[1] < 0) {
                            fail(std::format("{}: a selection bound is negative, which `select()` has no argument for", path_.generic_string()));
                        }
                        // `select()` refuses a span that is reversed or ends past the text, and holds nothing.
                        const auto held = at->second.editor->select(static_cast<std::size_t>(range[0]), static_cast<std::size_t>(range[1]));
                        if (!held) {
                            refused = true;
                        // The editor puts the caret at the start of a span it holds, so a vector whose caret is elsewhere is not expressible.
                        } else if (range[0] != range[1] && at->second.editor->caret() != static_cast<std::size_t>(intOf(*caret, path_))) {
                            unsupported = unsupported.empty() ? "a caret that is not the start of the selection" : unsupported;
                        }
                    }
                }
            }
        } else if (const json::Value* caret = inputs.find("caret"); caret != nullptr) {
            for (auto& [id, field] : fields_) {
                field.heldCaret = static_cast<std::size_t>(intOf(*caret, path_));
                if (field.editor) {
                    ms::FieldEditor probe = *field.editor;
                    refused               = refused || !probe.enterAt(field.heldCaret).has_value();
                }
            }
        }
        // The plural form: each field's own remembered caret, for a field that is not the focused one. The editor
        // keeps none while it is left, so the host keeps it and gives it back with `enterAt()` (see `followFocus()`).
        // Whether the editor would take it is asked of a copy of the editor here, where the scenario supplies it.
        if (const json::Value* carets = inputs.find("carets"); carets != nullptr && carets->kind() == json::Value::Kind::Object) {
            for (const json::Member& entry : carets->members()) {
                const auto at = fields_.find(std::string{entry.key});
                if (at == fields_.end()) {
                    fail(std::format("{}: carets names '{}', which is not a field of the vector", path_.generic_string(), entry.key));
                }
                const auto held = static_cast<std::size_t>(intOf(entry.value, path_));
                if (at->second.editor && !at->second.editor->editing()) {
                    ms::FieldEditor probe = *at->second.editor;
                    refused               = refused || !probe.enterAt(held).has_value();
                }
                at->second.heldCaret = held;
            }
        }
        if (const json::Value* armed = inputs.find("armed"); armed != nullptr && armed->kind() == json::Value::Kind::String) {
            latch_.arm(retain(std::string{armed->asString().value_or("")}));
        }
        return {.unsupported = std::move(unsupported), .refused = refused};
    }

    /// Whether the queue could be made: `EventQueue::create()` refuses no storage, a zero limit and a count past it.
    [[nodiscard]] bool setQueue(std::size_t capacity, std::uint32_t droppedLimit, std::uint32_t initialDropped) {
        queueStorage_.assign(capacity, ms::InputEvent{});
        queue_ = ms::EventQueue::create(std::span<ms::InputEvent>{queueStorage_}, droppedLimit, initialDropped);
        return queue_.has_value();
    }

    /// The screen the vector describes, for a caller that joins a snapshot over it.
    [[nodiscard]] ms::ScreenPackage package() const {
        return screen();
    }

    [[nodiscard]] Observed finish(Observed seen) {
        seen.focused = std::string{keyboard_.focused()};
        seen.armed   = latch_.isArmed() ? std::string{latch_.armedNode()} : std::string{keyboard_.armed()};
        seen.dropped = queue_ ? queue_->droppedCount() : 0;
        return seen;
    }

    /// Admits one batch, then consumes it - or discards it whole on overflow (ADR-018 clause 2 and 6).
    [[nodiscard]] std::vector<std::string> runBatch(std::span<const VectorEvent> events, std::vector<std::size_t>& rejected, std::string& unsupported) {
        std::vector<std::string> outputs;

        struct Admitted {
            std::optional<ms::InputEvent> event;  ///< absent: a host event, applied in order
            const VectorEvent*            source{nullptr};
            std::size_t                   index{0};
        };
        std::vector<Admitted> admitted;
        bool                  overflowed = false;

        for (std::size_t index = 0; index < events.size(); ++index) {
            const VectorEvent& event = events[index];
            if (event.type == "eligibility" || event.type == "remove") {
                admitted.push_back({std::nullopt, &event, index});
                continue;
            }
            const std::optional<ms::InputEvent> translated = translate(event, unsupported);
            if (!unsupported.empty()) {
                return outputs;
            }
            if (!translated) {
                rejected.push_back(index);  // not a member of the closed vocabulary: refused before admission
                continue;
            }
            if (queue_->push(*translated) == ms::PushOutcome::DroppedNewest) {
                overflowed = true;
                continue;
            }
            admitted.push_back({translated, &event, index});
        }

        if (overflowed) {
            queue_->clear();
            latch_.cancel();
            keyboard_.cancel();
        }
        for (const Admitted& item : admitted) {
            if (!item.event) {
                applyHostEvent(*item.source);
                continue;
            }
            const auto popped = queue_->pop();
            if (overflowed || !popped) {
                continue;
            }
            consume(*popped, item.index, rejected, outputs);
        }
        return outputs;
    }

    /// The topmost eligible control at `x, y`, or empty.
    [[nodiscard]] std::string hit(std::int64_t x, std::int64_t y) {
        if (x < std::numeric_limits<std::int32_t>::min() || x > std::numeric_limits<std::int32_t>::max() || y < std::numeric_limits<std::int32_t>::min() || y > std::numeric_limits<std::int32_t>::max()) {
            return {};
        }
        const auto press = ms::resolvePress(screen(), static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), ms::LockBinding::unbound(screen()));
        if (!press) {
            fail(std::format("{}: resolvePress refused a vector node", path_.generic_string()));
        }
        if (!press->has_value() || !isEligible((*press)->nodeId)) {
            return {};
        }
        return std::string{(*press)->nodeId};
    }

    [[nodiscard]] std::string fieldText(std::string_view id, std::size_t& caret, std::pair<std::int64_t, std::int64_t>& selection) {
        const auto at = fields_.find(std::string{id});
        if (at == fields_.end() || !at->second.editor) {
            return {};
        }
        caret     = at->second.editor->caret().value_or(at->second.heldCaret);
        selection = {static_cast<std::int64_t>(caret), static_cast<std::int64_t>(caret)};
        if (const auto held = at->second.editor->selection()) {
            selection = {static_cast<std::int64_t>(held->first), static_cast<std::int64_t>(held->second)};
        }
        return utf8Of(at->second.editor->value());
    }

    [[nodiscard]] std::string firstFieldId() const {
        return fields_.empty() ? std::string{} : fields_.begin()->first;
    }

private:
    struct Field {
        std::vector<char32_t>         storage;
        std::optional<ms::FieldEditor> editor;
        std::size_t                    heldCaret{0};  ///< the caret the host keeps for the field while it is not focused: 0 until supplied or left
    };

    [[nodiscard]] std::string_view retain(std::string text) {
        return names_.emplace_back(std::move(text));
    }

    void rebuild() {
        compiled_.clear();
        for (const VectorNode& node : nodes_) {
            ms::NodePayload payload = ms::PanelSpec{};
            if (node.component == "Button") {
                payload = ms::ButtonSpec{.source = retain(node.source)};
            } else if (node.component == "CriticalButton") {
                const auto event = ms::systemEventFromWire(node.action);
                payload          = ms::CriticalButtonSpec{.requirement = retain(node.requirement), .onPress = event.value_or(ms::SystemEvent::Unspecified)};
            } else if (node.component == "TextInput") {
                payload = ms::TextInputSpec{.source = retain(node.source)};
            } else if (node.component == "Label") {
                payload = ms::LabelSpec{};
            } else {
                fail(std::format("{}: no payload for component '{}'", path_.generic_string(), node.component));
            }
            compiled_.push_back(ms::CompiledNode{.id = retain(node.id), .bounds = node.rect, .payload = payload});
        }
        ineligible_.clear();
        for (const VectorNode& node : nodes_) {
            if (!node.eligible) {
                ineligible_.push_back(retain(node.id));
            }
        }
    }

    [[nodiscard]] ms::ScreenPackage screen() const {
        return ms::ScreenPackage{.id                   = "vector",
                                 .surfaceWidth         = static_cast<std::int32_t>(surface_[0]),
                                 .surfaceHeight        = static_cast<std::int32_t>(surface_[1]),
                                 .approvedTextPackages = {},
                                 .nodes                = compiled_};
    }

    [[nodiscard]] bool isEligible(std::string_view id) const {
        return std::ranges::find(ineligible_, id) == ineligible_.end();
    }

    void followFocus() {
        for (auto& [id, field] : fields_) {
            if (!field.editor) {
                continue;
            }
            const bool focused = keyboard_.focused() == id;
            if (focused == field.editor->caret().has_value()) {
                continue;
            }
            // I06: a field takes focus at its current caret. The editor keeps none while it is left, so the host keeps
            // it: the one the scenario supplied (0 when it supplied none), then the one the field had when it was left.
            // `seed()` proved the editor takes a supplied one, and one it held itself is inside its text.
            if (focused) {
                if (!field.editor->enterAt(field.heldCaret)) {
                    fail(std::format("{}: the field refused the caret its host kept for it", path_.generic_string()));
                }
                continue;
            }
            field.heldCaret = field.editor->caret().value_or(field.heldCaret);
            field.editor->focus(ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = field.editor->nodeId()});
        }
    }

    /// The vector's event in MduX's vocabulary, or `nullopt` when MduX has no such event.
    [[nodiscard]] std::optional<ms::InputEvent> translate(const VectorEvent& event, std::string& unsupported) {
        const auto point = [&](ms::PointerKind kind) -> std::optional<ms::InputEvent> {
            if (!event.x || !event.y || *event.x < std::numeric_limits<std::int32_t>::min() || *event.x > std::numeric_limits<std::int32_t>::max() || *event.y < std::numeric_limits<std::int32_t>::min() || *event.y > std::numeric_limits<std::int32_t>::max()) {
                fail(std::format("{}: a pointer event needs an in-range point", path_.generic_string()));
            }
            return ms::PointerEvent{.kind = kind, .x = static_cast<mdux::core::Px>(*event.x), .y = static_cast<mdux::core::Px>(*event.y)};
        };
        const auto key = [&](ms::KeyKind kind, ms::KeyCode code) -> std::optional<ms::InputEvent> {
            return ms::KeyEvent{.kind = kind, .key = code, .repeat = event.repeat, .modified = event.modified};
        };

        if (event.type == "paste") {
            return ms::PasteEvent{.utf8 = event.bytes, .repeat = event.repeat};
        }
        if (event.type == "press") {
            return point(ms::PointerKind::Down);
        }
        if (event.type == "release") {
            return point(ms::PointerKind::Up);
        }
        if (event.type == "cancel") {
            return ms::PointerEvent{.kind = ms::PointerKind::Cancel};
        }
        if (event.type == "focus-loss") {
            return ms::FocusEvent{.kind = ms::FocusKind::Leave, .nodeId = {}};
        }
        if (event.type == "focus-next") {
            return key(ms::KeyKind::Down, ms::KeyCode::FocusNext);
        }
        if (event.type == "key-down" || event.type == "key-up") {
            const ms::KeyKind kind = event.type == "key-down" ? ms::KeyKind::Down : ms::KeyKind::Up;
            if (event.key == "Enter") {
                return key(kind, ms::KeyCode::Commit);
            }
            if (event.key == "Space") {
                return key(kind, ms::KeyCode::Unspecified);  // MduX's closed key set has no Space
            }
            fail(std::format("{}: key '{}' is not one this adapter maps", path_.generic_string(), event.key));
        }
        static constexpr std::array<std::pair<std::string_view, ms::KeyCode>, 6> editKeys{{{"left", ms::KeyCode::CaretLeft},
                                                                                           {"right", ms::KeyCode::CaretRight},
                                                                                           {"home", ms::KeyCode::CaretHome},
                                                                                           {"end", ms::KeyCode::CaretEnd},
                                                                                           {"backspace", ms::KeyCode::DeleteBack},
                                                                                           {"delete", ms::KeyCode::DeleteForward}}};
        for (const auto& [name, code] : editKeys) {
            if (event.type == name) {
                return key(ms::KeyKind::Down, code);
            }
        }
        if (event.type == "insert") {
            const std::u32string scalars = scalarsOf(event.text.value_or(""), path_);
            if (scalars.size() != 1) {
                unsupported = "an insert of other than one scalar";
                return std::nullopt;
            }
            return ms::TextEvent{.scalar = scalars[0], .repeat = event.repeat};
        }
        return std::nullopt;  // "unknown", or any spelling outside the vocabulary
    }

    void applyHostEvent(const VectorEvent& event) {
        if (event.type == "remove") {
            std::erase_if(nodes_, [&](const VectorNode& node) { return node.id == event.node; });
        } else {
            for (VectorNode& node : nodes_) {
                if (node.id == event.node) {
                    node.eligible = event.eligible;
                }
            }
        }
        const bool removed = event.type == "remove";
        // Held views into the old compiled list are views into `names_`, which outlives it.
        rebuild();
        if (latch_.isArmed() && (removed ? screen().find(latch_.armedNode()) == nullptr : !isEligible(latch_.armedNode()))) {
            latch_.cancel();
        }
        keyboard_.revalidate(screen(), ms::LockBinding::unbound(screen()), ineligible_);
        followFocus();
    }

    void consume(const ms::InputEvent& event, std::size_t index, std::vector<std::size_t>& rejected, std::vector<std::string>& outputs) {
        const auto describe = [&](const ms::PressAction& action) {
            if (action.event) {
                outputs.push_back(std::format("action:{}:{}:{}", action.nodeId, ms::toWire(*action.event), action.requirement));
            } else {
                outputs.push_back(std::format("source:{}:{}", action.nodeId, action.source));
            }
        };
        const auto asAction = [&](const auto& result) {
            if (!result) {
                fail(std::format("{}: an activation was refused as {}", path_.generic_string(), static_cast<int>(result.error())));
            }
        };

        if (const auto* pointer = std::get_if<ms::PointerEvent>(&event)) {
            if (pointer->kind == ms::PointerKind::Cancel) {
                latch_.cancel();
                keyboard_.cancel();
                return;
            }
            const std::string node = hit(pointer->x, pointer->y);
            if (pointer->kind == ms::PointerKind::Down) {
                latch_.arm(retain(node));
                keyboard_.pointerPressed(screen(), pointer->x, pointer->y, ms::LockBinding::unbound(screen()), ineligible_);
                followFocus();
            } else if (pointer->kind == ms::PointerKind::Up) {
                keyboard_.pointerReleased();
                if (latch_.release(node)) {
                    const auto press = ms::resolvePress(screen(), pointer->x, pointer->y, ms::LockBinding::unbound(screen()));
                    asAction(press);
                    if (press->has_value()) {
                        describe(**press);
                    }
                }
            }
        } else if (const auto* focus = std::get_if<ms::FocusEvent>(&event)) {
            if (focus->nodeId.empty()) {  // the window itself lost focus
                latch_.cancel();
                keyboard_.blur();
            }
            followFocus();
        } else if (const auto* keyEvent = std::get_if<ms::KeyEvent>(&event)) {
            if (keyEvent->key == ms::KeyCode::Commit) {
                if (keyEvent->kind == ms::KeyKind::Down) {
                    if (const auto commit = keyboard_.enterDown(screen(), *keyEvent, ms::LockBinding::unbound(screen()), ineligible_)) {
                        outputs.push_back(std::format("commit:{}:{}", commit->nodeId, commit->source));
                    }
                } else {
                    const auto action = keyboard_.enterUp(screen(), *keyEvent, ms::LockBinding::unbound(screen()), ineligible_);
                    asAction(action);
                    if (action->has_value()) {
                        describe(**action);
                    }
                }
                followFocus();
                return;
            }
            if (keyEvent->kind == ms::KeyKind::Down && keyEvent->key == ms::KeyCode::FocusNext) {
                keyboard_.focusNext(screen(), ms::LockBinding::unbound(screen()), ineligible_);
                latch_.cancel();  // traversal withdraws the arm, whichever input made it (I06)
                followFocus();
                return;
            }
            for (auto& [id, field] : fields_) {
                if (field.editor && field.editor->editing()) {
                    if (const auto handled = field.editor->handleKey(*keyEvent); !handled) {
                        rejected.push_back(index);
                    }
                }
            }
        } else if (const auto* paste = std::get_if<ms::PasteEvent>(&event)) {
            for (auto& [id, field] : fields_) {
                if (field.editor && field.editor->editing()) {
                    if (const auto handled = field.editor->handlePaste(*paste); !handled) {
                        rejected.push_back(index);
                    }
                }
            }
        } else if (const auto* text = std::get_if<ms::TextEvent>(&event)) {
            for (auto& [id, field] : fields_) {
                if (field.editor && field.editor->editing()) {
                    if (const auto handled = field.editor->handleText(*text); !handled) {
                        rejected.push_back(index);
                    }
                }
            }
        }
    }

    std::filesystem::path                  path_;
    std::vector<std::int64_t>              surface_;
    std::vector<VectorNode>                nodes_;
    std::deque<std::string>                names_;
    std::vector<ms::CompiledNode>          compiled_;
    std::vector<std::string_view>          ineligible_;
    std::vector<mdux::font::CharsetRange>          charset_;
    std::map<std::string, Field>           fields_;
    ms::KeyboardOperator                   keyboard_;
    ms::PressLatch                         latch_;
    std::vector<ms::InputEvent>            queueStorage_;
    std::optional<ms::EventQueue>          queue_;
};

[[nodiscard]] std::vector<VectorEvent> eventsOf(const json::Value& array, const std::filesystem::path& path) {
    std::vector<VectorEvent> events;
    for (const json::Value& entry : array.elements()) {
        VectorEvent event;
        event.type = requireString(entry, "type", path);
        if (const json::Value* point = entry.find("point")) {
            const std::vector<std::int64_t> p = intsOf(*point, 2, path);
            event.x                           = p[0];
            event.y                           = p[1];
        }
        event.node     = optString(entry, "node").value_or("");
        event.eligible = entry.find("eligible") != nullptr ? requireBool(entry, "eligible", path) : true;
        event.key      = optString(entry, "key").value_or("");
        event.repeat   = optBool(entry, "repeat");
        if (const json::Value* modifiers = entry.find("modifiers")) {
            event.modified = !modifiers->elements().empty();
        }
        event.text     = optString(entry, "text");
        if (const json::Value* bytes = entry.find("utf8")) {
            for (const json::Value& byte : bytes->elements()) {
                event.bytes.push_back(static_cast<std::uint8_t>(intOf(byte, path)));
            }
        } else if (event.type == "paste" && event.text) {
            event.bytes.assign(event.text->begin(), event.text->end());
        }
        events.push_back(std::move(event));
    }
    return events;
}

[[nodiscard]] std::string pointString(std::int64_t x, std::int64_t y) {
    return std::format("{},{}", x, y);
}

/// Runs one vector and returns what MduX observed.
/**
 * @brief One frame taken through `FrameBoundary`, with its snapshot joined by `FrameSnapshot::join()` (I05, ADR-094).
 *
 * The harness decides nothing here. The order is the steps the boundary accepted, the binding is the join's answer,
 * the capture is the stamp the boundary gave back, and the time text is the scalars `clockScalars()` gives for the
 * time the joined binding holds. A value the vector says belongs to another snapshot is offered as a typed binding
 * stamped with that snapshot, which is how a host would hold it.
 */
[[nodiscard]] Observed observeBoundary(const json::Value& inputs, const std::filesystem::path& path, Observed seen) {
    Harness harness{inputs, path};
    if (const Harness::Seeded seeded = harness.seed(inputs); seeded.refused || !seeded.unsupported.empty()) {
        seen.unsupported = seeded.unsupported;
        seen.valid       = !seeded.refused;
        return seen;
    }
    if (!harness.setQueue(ms::maxInputEvents, std::numeric_limits<std::uint32_t>::max(), 0)) {
        seen.valid = false;
        return seen;
    }
    const ms::ScreenPackage screen = harness.package();
    ms::FrameBoundary       frame;

    // Consume, then update: the outputs are what the application is updated from.
    if (const json::Value* list = inputs.find("events")) {
        const std::vector<VectorEvent> events = eventsOf(*list, path);
        seen.outputs                          = harness.runBatch(events, seen.rejected, seen.unsupported);
    }
    if (frame.consume().has_value()) {
        seen.order.emplace_back("consume");
    }
    if (frame.update().has_value()) {
        seen.order.emplace_back("update");
    }

    // Bind: the identity is the vector's, or none.
    const json::Value*               snapshot = inputs.find("snapshot");
    std::optional<ms::SnapshotStamp> stamp;
    std::optional<ms::CivilTime>     time;
    std::vector<ms::SnapshotStamp>   others;  // the stamps of the values the vector says belong elsewhere
    if (snapshot != nullptr && snapshot->kind() == json::Value::Kind::Object) {
        const auto id = ms::SnapshotId::create(requireString(*snapshot, "id", path));
        if (!id.has_value()) {
            fail(std::format("{}: the snapshot id is not a token ({})", path.generic_string(), ms::describe(id.error())));
        }
        const auto frameNumber = static_cast<std::uint64_t>(intOf(member(*snapshot, "frame", path), path));
        stamp                  = ms::SnapshotStamp{.id = *id, .frame = frameNumber};
        if (const json::Value* at = snapshot->find("time")) {
            const std::vector<std::int64_t> fields = intsOf(*at, 6, path);
            time = ms::CivilTime{.year   = static_cast<std::int32_t>(fields[0]),
                                 .month  = static_cast<std::uint8_t>(fields[1]),
                                 .day    = static_cast<std::uint8_t>(fields[2]),
                                 .hour   = static_cast<std::uint8_t>(fields[3]),
                                 .minute = static_cast<std::uint8_t>(fields[4]),
                                 .second = static_cast<std::uint8_t>(fields[5])};
        }
        if (const json::Value* values = snapshot->find("values")) {
            for (const json::Value& value : values->elements()) {
                const auto other = ms::SnapshotId::create(requireString(value, "snapshot", path));
                if (!other.has_value()) {
                    fail(std::format("{}: a value's snapshot id is not a token", path.generic_string()));
                }
                others.push_back(ms::SnapshotStamp{.id = *other, .frame = frameNumber});
            }
        }
    }

    const auto timeBinding = ms::ReadingBinding::create(screen, {}, time.has_value() ? &*time : nullptr, time.has_value() ? std::string_view{"Theme.Colors.Title"} : std::string_view{});
    if (!timeBinding.has_value()) {
        fail(std::format("{}: the snapshot's time does not bind ({})", path.generic_string(), ms::describe(timeBinding.error())));
    }
    const ms::ReadingBinding readings = stamp.has_value() ? timeBinding->stampedWith(*stamp) : *timeBinding;
    bool                     whole    = ms::FrameSnapshot::join(screen, stamp.has_value() ? &*stamp : nullptr, {.readings = &readings}, frame.lastFrame()).has_value();
    for (const ms::SnapshotStamp& other : others) {
        const ms::StatusBinding value = ms::StatusBinding{}.stampedWith(other);
        whole = ms::FrameSnapshot::join(screen, stamp.has_value() ? &*stamp : nullptr, {.readings = &readings, .status = &value}, frame.lastFrame()).has_value() && whole;
    }
    seen.binding = whole ? "ok" : "fail";
    if (!whole) {
        frame.abandon();
    } else if (frame.bind(*stamp).has_value()) {
        seen.order.push_back(std::format("bind:{}", stamp->id.view()));
    }

    // Render and capture: refused by the boundary itself when nothing was bound.
    if (const auto rendered = frame.render(); rendered.has_value()) {
        seen.order.push_back(std::format("render:{}", rendered->frame));
        if (readings.now() != nullptr) {
            std::array<char32_t, ms::maxPatternLength> scalars{};
            const auto                                 count = ms::clockScalars(ms::ClockFormat::TimeSeconds, *readings.now(), scalars);
            if (count.has_value()) {
                seen.timeText = utf8Of(std::span<const char32_t>{scalars}.first(*count));
            }
        }
    }
    if (const auto captured = frame.capture(); captured.has_value()) {
        seen.order.push_back(std::format("capture:{}", captured->frame));
        seen.capture = captured->frame;
    }
    return seen;
}

[[nodiscard]] Observed run(const json::Value& document, const std::filesystem::path& path) {
    const json::Value& inputs    = member(document, "inputs", path);
    const std::string  operation = requireString(inputs, "operation", path);
    Observed           seen;

    if (operation == "normalize") {
        const std::vector<std::int64_t> device = intsOf(member(inputs, "devicePoint", path), 2, path);
        const std::vector<std::int64_t> origin = intsOf(member(inputs, "origin", path), 2, path);
        // The contract's scale is device pixels per authored pixel; `normalizeSurfacePoint()`'s is the reverse ratio.
        const std::int64_t numerator   = intOf(member(inputs, "scaleNumerator", path), path);
        const std::int64_t denominator = intOf(member(inputs, "scaleDenominator", path), path);
        const auto fits                = [](std::int64_t value) { return value >= std::numeric_limits<std::int32_t>::min() && value <= std::numeric_limits<std::int32_t>::max(); };
        if (!fits(numerator) || !fits(denominator) || !fits(device[0]) || !fits(device[1]) || !fits(origin[0]) || !fits(origin[1])) {
            seen.valid = false;
            return seen;
        }
        const auto mapped = ms::normalizeSurfacePoint(static_cast<mdux::core::Px>(device[0]), static_cast<mdux::core::Px>(device[1]), static_cast<std::int32_t>(denominator),
                                                      static_cast<std::int32_t>(numerator), static_cast<mdux::core::Px>(origin[0]), static_cast<mdux::core::Px>(origin[1]));
        if (!mapped) {
            seen.valid = false;
            return seen;
        }
        seen.point = std::pair<std::int64_t, std::int64_t>{mapped->x, mapped->y};
        return seen;
    }

    if (operation == "boundary") {
        return observeBoundary(inputs, path, std::move(seen));
    }

    Harness harness{inputs, path};
    // A scenario whose caret or selection the editor refused is malformed (MEDUI-DEC-019): no event is consumed.
    if (const Harness::Seeded seeded = harness.seed(inputs); seeded.refused || !seeded.unsupported.empty()) {
        seen.unsupported = seeded.unsupported;
        seen.valid       = !seeded.refused;
        return seen;
    }

    if (operation == "hit") {
        const std::vector<std::int64_t> point = intsOf(member(inputs, "point", path), 2, path);
        seen.target                           = harness.hit(point[0], point[1]);
        return seen;
    }

    // `events` and `edit`: a host queue of the stated capacity, plain default otherwise.
    const std::size_t capacity = inputs.find("capacity") != nullptr ? static_cast<std::size_t>(intOf(*inputs.find("capacity"), path)) : ms::maxInputEvents;
    const auto optionalCount = [&](std::string_view key, std::uint32_t fallback) {
        return inputs.find(key) != nullptr ? static_cast<std::uint32_t>(intOf(*inputs.find(key), path)) : fallback;
    };
    if (!harness.setQueue(capacity, optionalCount("droppedLimit", std::numeric_limits<std::uint32_t>::max()), optionalCount("initialDropped", 0))) {
        seen.valid = false;
        return seen;
    }

    if (const json::Value* batches = inputs.find("batches")) {
        for (const json::Value& batch : batches->elements()) {
            const std::vector<VectorEvent> events = eventsOf(batch, path);
            seen.batchOutputs.push_back(harness.runBatch(events, seen.rejected, seen.unsupported));
        }
    } else if (const json::Value* list = inputs.find("events")) {
        const std::vector<VectorEvent> events = eventsOf(*list, path);
        seen.outputs                          = harness.runBatch(events, seen.rejected, seen.unsupported);
    }

    seen = harness.finish(std::move(seen));
    const std::string fieldId = inputs.find("focused") != nullptr && inputs.find("focused")->kind() == json::Value::Kind::String
                                    ? std::string{inputs.find("focused")->asString().value_or("")}
                                    : harness.firstFieldId();
    seen.text = harness.fieldText(fieldId, seen.caret, seen.selection);
    return seen;
}

// ---------------------------------------------------------------------------
// Comparing what was observed with what the vector pins
// ---------------------------------------------------------------------------

[[nodiscard]] std::string outputString(const json::Value& output, const std::filesystem::path& path) {
    const std::string kind = requireString(output, "kind", path);
    if (kind == "action") {
        return std::format("action:{}:{}:{}", requireString(output, "node", path), requireString(output, "action", path), requireString(output, "requirement", path));
    }
    return std::format("{}:{}:{}", kind, requireString(output, "node", path), requireString(output, "source", path));
}

[[nodiscard]] std::vector<std::string> outputStrings(const json::Value& array, const std::filesystem::path& path) {
    std::vector<std::string> result;
    for (const json::Value& output : array.elements()) {
        result.push_back(outputString(output, path));
    }
    return result;
}

[[nodiscard]] std::string joined(const std::vector<std::string>& values) {
    std::string result = "[";
    for (const std::string& value : values) {
        result += (result.size() > 1 ? ", " : "") + value;
    }
    return result + "]";
}

[[nodiscard]] std::string nameOrNone(const std::string& value) {
    return value.empty() ? "none" : value;
}

[[nodiscard]] std::string expectedName(const json::Value& value) {
    return value.kind() == json::Value::Kind::Null ? std::string{"none"} : std::string{value.asString().value_or("?")};
}

/// The disagreements between `seen` and the vector's `expected`; empty means the vector passes.
/// Every `expected` member is either compared or refused, so a new one cannot pass unread.
[[nodiscard]] std::vector<std::string> compare(const json::Value& expected, const Observed& seen, const std::filesystem::path& path) {
    std::vector<std::string> mismatches;
    if (!seen.unsupported.empty()) {
        mismatches.push_back(std::format("MduX has no way to express {}", seen.unsupported));
        return mismatches;
    }
    for (const json::Member& entry : expected.members()) {
        const std::string_view key = entry.key;
        const json::Value&     want = entry.value;
        if (key == "outputs") {
            if (const auto have = outputStrings(want, path); have != seen.outputs) {
                mismatches.push_back(std::format("outputs {} but MduX gave {}", joined(have), joined(seen.outputs)));
            }
        } else if (key == "batchOutputs") {
            std::vector<std::vector<std::string>> have;
            for (const json::Value& batch : want.elements()) {
                have.push_back(outputStrings(batch, path));
            }
            if (have != seen.batchOutputs) {
                mismatches.push_back("batchOutputs differ");
            }
        } else if (key == "focused") {
            if (expectedName(want) != nameOrNone(seen.focused)) {
                mismatches.push_back(std::format("focused {} but MduX gave {}", expectedName(want), nameOrNone(seen.focused)));
            }
        } else if (key == "armed") {
            if (expectedName(want) != nameOrNone(seen.armed)) {
                mismatches.push_back(std::format("armed {} but MduX gave {}", expectedName(want), nameOrNone(seen.armed)));
            }
        } else if (key == "target") {
            if (expectedName(want) != nameOrNone(seen.target)) {
                mismatches.push_back(std::format("target {} but MduX gave {}", expectedName(want), nameOrNone(seen.target)));
            }
        } else if (key == "text") {
            if (want.asString().value_or("?") != seen.text) {
                mismatches.push_back(std::format("text '{}' but MduX gave '{}'", want.asString().value_or("?"), seen.text));
            }
        } else if (key == "caret") {
            if (intOf(want, path) != static_cast<std::int64_t>(seen.caret)) {
                mismatches.push_back(std::format("caret {} but MduX gave {}", intOf(want, path), seen.caret));
            }
        } else if (key == "selection") {
            const std::vector<std::int64_t> range = intsOf(want, 2, path);
            if (range[0] != seen.selection.first || range[1] != seen.selection.second) {
                mismatches.push_back(std::format("selection [{}, {}] but MduX held [{}, {}]", range[0], range[1], seen.selection.first, seen.selection.second));
            }
        } else if (key == "rejectedEvents") {
            std::vector<std::size_t> have;
            for (const json::Value& index : want.elements()) {
                have.push_back(static_cast<std::size_t>(intOf(index, path)));
            }
            if (have != seen.rejected) {
                mismatches.push_back(std::format("rejectedEvents has {} entries but MduX rejected {}", have.size(), seen.rejected.size()));
            }
        } else if (key == "dropped") {
            if (intOf(want, path) != static_cast<std::int64_t>(seen.dropped)) {
                mismatches.push_back(std::format("dropped {} but MduX counted {}", intOf(want, path), seen.dropped));
            }
        } else if (key == "valid") {
            if (requireBool(expected, "valid", path) != seen.valid) {
                mismatches.push_back(std::format("valid {} but MduX said {}", requireBool(expected, "valid", path), seen.valid));
            }
        } else if (key == "point") {
            const std::vector<std::int64_t> point = intsOf(want, 2, path);
            if (!seen.point || seen.point->first != point[0] || seen.point->second != point[1]) {
                mismatches.push_back(std::format("point {} but MduX gave {}", pointString(point[0], point[1]),
                                                 seen.point ? pointString(seen.point->first, seen.point->second) : std::string{"none"}));
            }
        } else if (key == "order") {
            std::vector<std::string> have;
            for (const json::Value& step : want.elements()) {
                have.emplace_back(step.asString().value_or("?"));
            }
            if (have != seen.order) {
                mismatches.push_back(std::format("order {} but MduX took {}", joined(have), joined(seen.order)));
            }
        } else if (key == "binding") {
            if (want.asString().value_or("?") != seen.binding) {
                mismatches.push_back(std::format("binding {} but MduX answered {}", want.asString().value_or("?"), seen.binding));
            }
        } else if (key == "capture") {
            const bool none = want.kind() == json::Value::Kind::Null;
            if (none ? seen.capture.has_value() : (!seen.capture.has_value() || static_cast<std::int64_t>(*seen.capture) != intOf(want, path))) {
                mismatches.push_back(std::format("capture {} but MduX captured {}", none ? std::string{"none"} : std::to_string(intOf(want, path)),
                                                 seen.capture.has_value() ? std::to_string(*seen.capture) : std::string{"none"}));
            }
        } else if (key == "timeText") {
            if (want.asString().value_or("?") != seen.timeText) {
                mismatches.push_back(std::format("timeText {} but MduX draws {}", want.asString().value_or("?"), seen.timeText));
            }
        } else {
            fail(std::format("{}: expected member '{}' is not one this adapter reads", path.generic_string(), key));
        }
    }
    return mismatches;
}

// ---------------------------------------------------------------------------
// The claim guard
// ---------------------------------------------------------------------------

/// The profile a vector belongs to, from its own declaration.
[[nodiscard]] std::string profileOf(const json::Value& document, const std::filesystem::path& path) {
    return requireString(member(document, "profile", path), "id", path);
}

/// The vectors that keep a claim of any of `claimed` from being made: the gaps of its profiles. KEYBOARD is claimed
/// only together with INTERACTION (`spec/profiles.md`), so claiming it also demands INTERACTION's.
[[nodiscard]] std::vector<std::string> claimBlockedBy(std::span<const std::string> claimed, std::span<const std::pair<std::string, std::string>> vectorProfiles) {
    const bool interaction = std::ranges::find(claimed, std::string{interactionProfile}) != claimed.end();
    const bool keyboard    = std::ranges::find(claimed, std::string{keyboardProfile}) != claimed.end();
    std::vector<std::string> blocked;
    if (keyboard && !interaction) {
        blocked.emplace_back("MEDUI-PROFILE-KEYBOARD is claimed only together with MEDUI-PROFILE-INTERACTION");
    }
    for (const auto& [vector, profile] : vectorProfiles) {
        const bool inClaim = (interaction && profile == interactionProfile) || (keyboard && profile == keyboardProfile);
        if (inClaim && gapFor(vector) != nullptr) {
            blocked.push_back(vector);
        }
    }
    return blocked;
}

/// What running one vector said. A thrown exception is a defect in the vector or the adapter, never the
/// behaviour a known gap records, so it is held apart from the returned `mismatches`.
struct Verdict {
    std::vector<std::string> mismatches;
    std::string              thrown;

    /// A known gap holds only while the vector ran to a returned mismatch.
    [[nodiscard]] bool gapHolds() const noexcept {
        return thrown.empty() && !mismatches.empty();
    }
};

[[nodiscard]] Verdict evaluate(const json::Value& document, const std::filesystem::path& path) {
    Verdict verdict;
    try {
        const Observed seen = run(document, path);
        verdict.mismatches  = compare(member(document, "expected", path), seen, path);
    } catch (const std::exception& failure) {
        verdict.thrown = failure.what();
        verdict.mismatches.emplace_back(std::format("threw: {}", verdict.thrown));
    }
    return verdict;
}

struct Totals {
    std::size_t                                         ran{0};
    std::size_t                                         passed{0};
    std::size_t                                         pending{0};
    std::set<std::string>                               rulesRan;
    std::set<std::string>                               rulesPassed;
    std::vector<std::pair<std::string, std::string>>    vectorProfiles;
};

/// Runs every vector of `profile` under `root` and records the verdicts in `checks`.
[[nodiscard]] Totals runProfile(const std::filesystem::path& root, std::string_view profile, std::size_t expectedCount, mdux::spec::Checks& checks) {
    Totals                                   totals;
    std::vector<std::filesystem::path>       paths;
    const std::filesystem::path              directory = root / "conformance" / "profiles";
    for (const auto& entry : std::filesystem::directory_iterator{directory}) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            paths.push_back(entry.path());
        }
    }
    std::ranges::sort(paths);

    for (const std::filesystem::path& path : paths) {
        const CorpusDocument read = readCorpusDocument(path);
        if (read.realValued) {
            // INTERACTION and KEYBOARD vectors are integer-only; a real-valued one owned by either is a change to the contract.
            checks.expect(read.owner != interactionProfile && read.owner != keyboardProfile,
                          std::format("{} is a real-valued vector of {}, which this adapter cannot read", path.filename().string(), read.owner));
            continue;
        }
        if (!read.value) {
            checks.expect(false, read.parseError);
            continue;
        }
        if (profileOf(*read.value, path) != profile) {
            continue;
        }
        ++totals.ran;
        const std::string stem = path.stem().string();
        totals.vectorProfiles.emplace_back(stem, std::string{profile});

        const Verdict                  verdict    = evaluate(*read.value, path);
        const std::vector<std::string>& mismatches = verdict.mismatches;

        const KnownGap* gap = gapFor(stem);
        for (const json::Value& rule : requireArray(*read.value, "rules", path)) {
            totals.rulesRan.insert(std::string{rule.asString().value_or("?")});
            if (mismatches.empty()) {
                totals.rulesPassed.insert(std::string{rule.asString().value_or("?")});
            }
        }
        if (gap != nullptr) {
            ++totals.pending;
            std::cerr << std::format("  known gap {} ({}): {}\n", stem, gap->issue, mismatches.empty() ? std::string{"NOW PASSES"} : mismatches.front());
            checks.expect(verdict.thrown.empty(), std::format("{} threw instead of reaching the behaviour of its gap ({}): {}", stem, gap->issue, verdict.thrown));
            checks.expect(verdict.gapHolds() || !verdict.thrown.empty(), std::format("{} now passes; remove it from knownGaps ({})", stem, gap->issue));
        } else {
            totals.passed += mismatches.empty() ? 1 : 0;
            checks.expect(mismatches.empty(), std::format("{}: {}", stem, mismatches.empty() ? std::string{} : mismatches.front()));
        }
    }
    checks.expect(totals.ran == expectedCount, std::format("all {} pinned {} vectors ran, saw {}", expectedCount, profile, totals.ran));
    return totals;
}

void checkRegistry(const std::filesystem::path& root, std::string_view profile, const Totals& totals, mdux::spec::Checks& checks) {
    const std::vector<std::string> rules = registryRulesFor(root, profile);
    checks.expect(!rules.empty(), std::format("registry.json lists rules for {}", profile));
    for (const std::string& rule : rules) {
        checks.expect(totals.rulesRan.contains(rule), std::format("{} rule {} was exercised by a vector that ran", profile, rule));
    }
}

/// The vectors of `profile` in `knownGaps`, as a count, so the report states what stands between MduX and the claim.
[[nodiscard]] std::size_t gapsOf(const Totals& totals) {
    return totals.pending;
}

const mdux::spec::Register interactionVectors{
    "Every MEDUI-PROFILE-INTERACTION vector runs against the input types, and the ones MduX cannot satisfy still fail",
    "conformance",
    [] {
        return speclab::Test("medui-profile-interaction-vectors")
            .Given("the interaction vectors in the pinned MedUI checkout", [] {})
            .When("each is run through EventQueue, PressLatch, KeyboardOperator, FieldEditor and resolvePress", [] {})
            .Then("every vector outside knownGaps passes, every one inside still fails, and every registry rule ran",
                  [] {
                      mdux::spec::Checks                         checks;
                      const std::optional<std::filesystem::path> root = corpusRootOrSkip(checks);
                      if (!root) {
                          checks.raise();
                          return;
                      }
                      checks.expect(checkoutRevision(*root) == manifest().commit, "the checkout is at the revision medui-conformance.toml pins");
                      const Totals totals = runProfile(*root, interactionProfile, 71, checks);
                      checkRegistry(*root, interactionProfile, totals, checks);
                      std::cerr << std::format("MedUI INTERACTION profile: {} vector(s), {} pass, {} known gap(s), rules passing {} of {} at {}\n",
                                               totals.ran, totals.passed, gapsOf(totals), totals.rulesPassed.size(), totals.rulesRan.size(), manifest().commit);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register keyboardVectors{
    "Every MEDUI-PROFILE-KEYBOARD vector runs against the input types, and the ones MduX cannot satisfy still fail",
    "conformance",
    [] {
        return speclab::Test("medui-profile-keyboard-vectors")
            .Given("the keyboard vectors in the pinned MedUI checkout", [] {})
            .When("each is run through KeyboardOperator and the host loop", [] {})
            .Then("every vector outside knownGaps passes, every one inside still fails, and every registry rule ran",
                  [] {
                      mdux::spec::Checks                         checks;
                      const std::optional<std::filesystem::path> root = corpusRootOrSkip(checks);
                      if (!root) {
                          checks.raise();
                          return;
                      }
                      checks.expect(checkoutRevision(*root) == manifest().commit, "the checkout is at the revision medui-conformance.toml pins");
                      const Totals totals = runProfile(*root, keyboardProfile, 32, checks);
                      checkRegistry(*root, keyboardProfile, totals, checks);
                      std::cerr << std::format("MedUI KEYBOARD profile: {} vector(s), {} pass, {} known gap(s), rules passing {} of {} at {}\n",
                                               totals.ran, totals.passed, gapsOf(totals), totals.rulesPassed.size(), totals.rulesRan.size(), manifest().commit);
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register claimConsistency{
    "A claim of INTERACTION or KEYBOARD is made only when no vector of either is a known gap",
    "conformance",
    [] {
        return speclab::Test("medui-profile-interaction-claim")
            .Given("medui-conformance.toml and the list of vectors MduX does not satisfy", [] {})
            .When("the claim is checked against the list", [] {})
            .Then("a claim is made only when the list is empty, and an added claim is rejected while it is not",
                  [] {
                      mdux::spec::Checks checks;

                      std::vector<std::pair<std::string, std::string>> vectorProfiles;
                      for (const KnownGap& gap : knownGaps) {
                          const bool keyboard = gap.vector.starts_with("keyboard-");
                          vectorProfiles.emplace_back(std::string{gap.vector}, std::string{keyboard ? keyboardProfile : interactionProfile});
                      }

                      // Expected counts come from the profile each gap belongs to, so the test holds whatever the list
                      // holds: an emptied KEYBOARD side (the gap fixed) and a fully empty list alike.
                      const auto interactionGaps = static_cast<std::size_t>(std::ranges::count_if(vectorProfiles, [](const auto& entry) {
                          return entry.second == interactionProfile;
                      }));
                      const auto keyboardGaps    = static_cast<std::size_t>(std::ranges::count_if(vectorProfiles, [](const auto& entry) {
                          return entry.second == keyboardProfile;
                      }));

                      const std::vector<std::string> claimed = manifest().profiles;
                      checks.expect(claimBlockedBy(claimed, vectorProfiles).empty(),
                                    "medui-conformance.toml claims no INTERACTION or KEYBOARD profile while a vector of either is a known gap");

                      const std::array<std::string, 1> keyboardAlone{std::string{keyboardProfile}};
                      checks.expect(!claimBlockedBy(keyboardAlone, vectorProfiles).empty(), "KEYBOARD alone is rejected, it is claimed only with INTERACTION");

                      const std::array<std::string, 2> both{std::string{interactionProfile}, std::string{keyboardProfile}};
                      checks.expect(claimBlockedBy(both, vectorProfiles).size() == interactionGaps + keyboardGaps,
                                    "claiming both is rejected once for every vector in knownGaps");

                      const std::array<std::string, 1> interactionOnly{std::string{interactionProfile}};
                      checks.expect(claimBlockedBy(interactionOnly, vectorProfiles).size() == interactionGaps,
                                    "claiming INTERACTION alone is blocked by its own gaps (a KEYBOARD gap does not count)");

                      for (const KnownGap& gap : knownGaps) {
                          checks.expect(gap.issue.starts_with('#') && !gap.reason.empty(), std::format("known gap {} names an issue and a reason", gap.vector));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aThrowingVectorIsNotAKnownGap{
    "A vector that throws does not satisfy a known gap",
    "evidence-unit",
    [] {
        return speclab::Test("interaction-vector-throw-is-not-a-gap")
            .Given("a vector document the adapter cannot read, and one that returns an ordinary mismatch", [] {})
            .When("each is evaluated", [] {})
            .Then("the unreadable one is a thrown defect that holds no gap, the mismatching one holds its gap",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         broken = json::parse(R"({"expected":{}})");
                      checks.expect(broken.has_value(), "the fixture is valid JSON");
                      if (!broken.has_value()) {
                          checks.raise();
                          return;
                      }
                      const Verdict thrown = evaluate(*broken, "broken.json");
                      checks.expect(!thrown.thrown.empty(), "a document with no inputs throws");
                      checks.expect(!thrown.mismatches.empty(), "and is still a mismatch for an ordinary vector");
                      checks.expect(!thrown.gapHolds(), "but it does not satisfy a known gap");

                      const Verdict returned{.mismatches = {"focused a but MduX gave none"}, .thrown = {}};
                      checks.expect(returned.gapHolds(), "a returned mismatch does");
                      checks.expect(!Verdict{}.gapHolds(), "and a vector that now passes does not");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
