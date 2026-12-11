// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-13
//
// MduX — mdux.tools.medui.ast
// Role: The `.medui` abstract syntax tree.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read ADR-011 decision 5 and Semantic.cppm first. Names stay unresolved strings here; teaching the AST the
//      component dictionary would force a parser change for every new component.
//
// Host-only, and deliberately *unresolved*. Component names, field names and theme tokens are all
// carried as the strings the author wrote, with their positions. Nothing here is checked against
// the component dictionary or the theme table.
//
// That is the boundary between this stage (#192) and the next (#193), and it is worth stating
// because the opposite arrangement is the tempting one. A parser that knew the dictionary could
// reject an unknown component at the point it reads the name, which reads like an improvement -
// until adding a component means touching the parser, and until a field's meaning depends on which
// component encloses it, at which point the parser is doing semantic analysis with a worse error
// vocabulary. Keeping names as names means #193 can be replaced without this file changing.
//
// What the parser *does* enforce is structure that no dictionary can express: nesting depth, the
// absence of control flow, and id uniqueness. Those are properties of the grammar rather than of
// any particular component, so they belong here (ADR-011 decision 5).
//
// Every node carries the line and column of the token that introduced it, so a diagnostic raised
// three stages later can still point at the source. Positions are cheap here and impossible to
// reconstruct later.

module;

export module mdux.tools.medui.ast;

import std;

export namespace mdux::tools::medui::ast {

/// Where something was written. 1-based, matching the shared diagnostic envelope.
struct Position {
    std::size_t line{0};
    std::size_t column{0};
};

/// A `Npx` length, or `Fill`.
struct Size {
    bool fill{false};
    std::int64_t pixels{0};
    Position position{};
};

/// `position: Xpx, Ypx` - out-of-flow placement at exact coordinates.
struct Point {
    std::int64_t x{0};
    std::int64_t y{0};
    Position position{};
    Position xPosition{};  ///< where the first coordinate is written, for a range diagnostic; 0:0 when document-loaded
    Position yPosition{};  ///< where the second coordinate is written
};

/// What a field's value is. `Identifier` covers bare words such as `Vertical` or `Fill`; the
/// parser does not know which are meaningful, only which are syntactically possible.
enum class ValueKind : std::uint8_t {
    Size,        ///< `512px` or `Fill`
    Point,       ///< `1392px, 80px`
    String,      ///< `"REQ-NS-001"` - a literal, which most fields must not accept (#193)
    TextKey,     ///< `t("STR-KEY")`
    ImageRef,    ///< `img("IMAGE-ID")`
    IconRef,     ///< `icon("SYMBOL-ID")` (#448)
    UnitRef,     ///< `unit("UNIT-ID")` (#450)
    KeyboardRef, ///< `kbd("LAYOUT-ID")` (#488)
    ScreenRef,   ///< `screen("SCREEN-ID")` (#529)
    ColorToken,  ///< `Theme.Colors.ScoreDigits`, carried unresolved
    Identifier,  ///< `Vertical`, `sedation-index`
    Number,      ///< a bare integer, e.g. `max_length: 16`
    Decimal,     ///< a signed or fractional literal, e.g. `-4` or `12.5` (#450); kept as written in `text`
    Duration,    ///< `500 ms`, `2 s`, `1 min` or `1 h` (#487): `number` as written, `text` the unit
    List,        ///< `[Bounds, ColorHash]`
    Zone,        ///< `zone(LOW, HIGH, Theme.Colors.<Token>)` (#490): `list` holds the three
    Region,      ///< `region("ID", Xpx, Ypx, Wpx, Hpx, "REQUIREMENT")` (#549): `list` holds the six
};

struct Value;

/// One `name: value;` inside a node or a layout block.
struct Field {
    std::string name;
    Position namePosition{};
    std::shared_ptr<Value> value;  ///< shared_ptr because Value is incomplete here and lists nest
};

struct Value {
    ValueKind kind{ValueKind::Identifier};
    Position position{};

    Size size{};                       ///< kind == Size
    Point point{};                     ///< kind == Point
    std::string text;                  ///< String, TextKey, ImageRef, IconRef, UnitRef, KeyboardRef, ScreenRef, ColorToken, Identifier, Decimal
    std::int64_t number{0};            ///< Number
    std::vector<std::shared_ptr<Value>> list;  ///< List, Zone, Region
};

/// `@safety_critical(cv_check: [Bounds, ColorHash])`, carried unresolved.
struct Annotation {
    std::string name;
    Position position{};
    std::vector<Field> arguments;
};

/**
 * @brief A component instance, or a `Row`.
 *
 * `children` is non-empty only for a container: `Row`, and the local extensions `Column`, `Grid` and
 * `Overlay` (A2-DRAFT-A6). The parser rejects a `Row` anywhere under a `Row` (`MEDUI-E015`) and a tree
 * of containers nested deeper than four, so the tree is bounded by construction rather than by
 * convention - the layout solver relies on that, and ADR-011 decision 5 records why the Row
 * restriction is a solver argument rather than a budget one.
 */
struct Node {
    std::string component;   ///< as written; not checked against the dictionary here
    Position position{};
    std::vector<Annotation> annotations;
    std::vector<Field> fields;
    std::vector<Node> children;
};

/// One `Screen <Name> { ... }`. A source declares exactly one.
struct Screen {
    std::string name;
    Position position{};
    std::vector<Field> layout;   ///< the `layout:` block's fields, e.g. spacing and padding
    std::string layoutKind;      ///< `Vertical`; empty when no `layout:` was declared
    Position layoutPosition{};
    Position layoutKindPosition{};  ///< where the kind is written; not serialized, so a document-loaded screen leaves it at 0:0
    std::optional<Point> surface;
    /// `focus_order` and `initial_focus` (ADR-060), as written.
    std::vector<Field> focus;
    /// Annotations written before `Screen`: `@patient_data` (#547, ADR-082).
    std::vector<Annotation> annotations;
    std::vector<Node> nodes;
};

/// A range bound or step as fixed-point (#450): `12.5` is 125 with one fraction digit.
struct Quantity {
    std::int64_t value{0};
    std::uint8_t fractionDigits{0};
};

/// The length of a `Duration` literal in milliseconds. Empty for another kind, a number that is not
/// positive, an unknown unit, or more than a day.
[[nodiscard]] inline std::optional<std::int64_t> durationMs(const Value& value) {
    constexpr std::int64_t dayMs = 24LL * 60 * 60 * 1000;
    if (value.kind != ValueKind::Duration || value.number <= 0 || value.number > dayMs) {
        return std::nullopt;
    }
    const std::int64_t unit = value.text == "ms" ? 1 : value.text == "s" ? 1000 : value.text == "min" ? 60'000 : value.text == "h" ? 3'600'000 : 0;
    if (unit == 0 || value.number > dayMs / unit) {
        return std::nullopt;
    }
    return value.number * unit;
}

/// The quantity a `Number` or `Decimal` literal writes. Empty for another kind, and for a literal past
/// ten digits, which no rendering can hold.
[[nodiscard]] inline std::optional<Quantity> quantityOf(const Value& value) {
    if (value.kind != ValueKind::Number && value.kind != ValueKind::Decimal) {
        return std::nullopt;
    }
    const std::string text     = value.kind == ValueKind::Number ? std::to_string(value.number) : value.text;
    std::string_view  rest     = text;
    const bool        negative = rest.starts_with('-');
    if (negative) {
        rest.remove_prefix(1);
    }
    Quantity    quantity;
    bool        fraction = false;
    std::size_t digits   = 0;
    for (const char c : rest) {
        if (c == '.' && !fraction) {
            fraction = true;
            continue;
        }
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        quantity.value = quantity.value * 10 + (c - '0');
        if (fraction) {
            ++quantity.fractionDigits;
        }
        if (quantity.value > 9'999'999'999 || ++digits > 18 || quantity.fractionDigits > 9) {
            return std::nullopt;
        }
    }
    if (negative) {
        quantity.value = -quantity.value;
    }
    return quantity;
}

/**
 * @brief The one rendering of a range's values (`mdux::medui::RangeSpec::pattern`).
 *
 * A sign column where the range goes below zero, enough `#` slots for the widest bound, the point
 * where the fraction digits put it, a space and the unit's symbol. Empty when the bounds need more
 * than ten digits.
 */
[[nodiscard]] inline std::string rangePattern(std::int64_t minimum, std::int64_t maximum, std::uint8_t fractionDigits, std::string_view symbol) {
    const std::int64_t magnitude = std::max(maximum, -minimum);
    std::size_t        digits    = std::to_string(magnitude).size();
    digits                       = std::max<std::size_t>(digits, fractionDigits + 1U);
    if (digits > 10) {
        return {};
    }
    std::string pattern = minimum < 0 ? " " : "";
    pattern.append(digits - fractionDigits, '#');
    if (fractionDigits > 0) {
        pattern += '.';
        pattern.append(fractionDigits, '#');
    }
    pattern += ' ';
    pattern += symbol;
    return pattern;
}

}  // namespace mdux::tools::medui::ast
