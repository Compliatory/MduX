// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-13
//
// MduX — mdux.tools.medui.parser
// Role: The `.medui` recursive-descent parser.
// Zone: host-tool | Alloc: unrestricted | Throws: never
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Read tests/medui/ParserTests.cpp first. The forbidden control-flow words must stay rejected with MEDUI-E016;
//      admitting one makes the primitive count data-dependent and the DrawBudget inexact.

module;

module mdux.tools.medui.parser;

import std;
import mdux.tools.cli;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.lexer;

namespace mdux::tools::medui {

namespace {

/// Words that must never appear. Not a style rule - see ADR-011 decision 5 and the module header.
///
/// Matched on identifiers only, so a *field* called `for` would also be rejected. That is intended:
/// the point is that the language has no control flow, and a field named after a construct the
/// language does not have is at best confusing.
constexpr std::array<std::string_view, 11> forbiddenWords{
    "if", "else", "for", "while", "loop", "match", "fn", "let", "return", "import", "while_let",
};

[[nodiscard]] bool isForbidden(std::string_view word) noexcept {
    return std::ranges::find(forbiddenWords, word) != forbiddenWords.end();
}

class Parser {
public:
    Parser(std::vector<Token> tokens, std::string file)
        : tokens_{std::move(tokens)}, file_{std::move(file)} {}

    [[nodiscard]] std::vector<cli::Diagnostic> take() { return std::move(diagnostics_); }

    [[nodiscard]] std::optional<ast::Screen> parseScreen() {
        // Screen annotations come first (`@patient_data`, ADR-082); which names exist is the semantic stage's.
        std::vector<ast::Annotation> annotations;
        while (at(TokenKind::At)) {
            std::optional<ast::Annotation> annotation = parseAnnotation();
            if (!annotation) {
                return std::nullopt;
            }
            annotations.push_back(std::move(*annotation));
        }
        // Captured before expectWord() consumes it: Ast.cppm says a node carries the position of
        // the token that introduced it, and parseLayout/parseSurface both do this. This one read
        // the position *after* advancing, so it pointed at the screen name.
        const ast::Position screenKeyword = position();
        if (!expectWord("Screen")) {
            return std::nullopt;
        }
        ast::Screen screen;
        screen.position    = screenKeyword;
        screen.annotations = std::move(annotations);

        const Token* name = expect(TokenKind::Identifier, "a screen name");
        if (name == nullptr) {
            return std::nullopt;
        }
        screen.name = name->text;

        if (expect(TokenKind::LBrace, "'{' after the screen name") == nullptr) {
            return std::nullopt;
        }

        while (!at(TokenKind::RBrace) && !at(TokenKind::EndOfFile)) {
            if (!parseScreenMember(screen)) {
                recover();
            }
        }
        static_cast<void>(expect(TokenKind::RBrace, "'}' closing the screen"));

        // A source declares exactly one screen. Without this, `Screen A { } Screen B { }` and
        // `Screen A { } garbage` both parsed clean and returned a screen - the trailing content was
        // simply never looked at. #200's file checker would have reported such a file as valid.
        if (!at(TokenKind::EndOfFile)) {
            report(Code::UnexpectedToken,
                   std::format("unexpected {} after the screen's closing brace",
                               describe(current().kind)),
                   "a .medui source declares exactly one Screen, and nothing follows it");
        }

        checkDuplicateIds(screen);
        return screen;
    }

private:
    // -- token access -------------------------------------------------------

    [[nodiscard]] const Token& current() const noexcept { return tokens_[index_]; }
    [[nodiscard]] bool at(TokenKind kind) const noexcept { return current().kind == kind; }
    [[nodiscard]] ast::Position position() const noexcept {
        return ast::Position{.line = current().line, .column = current().column};
    }

    const Token& advance() noexcept {
        const Token& t = tokens_[index_];
        if (index_ + 1 < tokens_.size()) {
            ++index_;
        }
        return t;
    }

    void report(Code code, std::string message, std::string fixHint = {}) {
        diagnostics_.push_back(
            diagnose(code, file_, current().line, current().column, std::move(message),
                     std::move(fixHint)));
    }

    const Token* expect(TokenKind kind, std::string_view what) {
        if (at(kind)) {
            return &advance();
        }
        report(Code::UnexpectedToken,
               std::format("expected {}, found {}", what, describe(current().kind)));
        return nullptr;
    }

    bool expectWord(std::string_view word) {
        if (at(TokenKind::Identifier) && current().text == word) {
            static_cast<void>(advance());
            return true;
        }
        report(Code::UnexpectedToken,
               std::format("expected '{}', found {}", word, describe(current().kind)));
        return false;
    }

    /// Skips to just past the next `;`, or to a `}` which the caller's loop will see.
    void recover() {
        while (!at(TokenKind::EndOfFile)) {
            if (at(TokenKind::Semicolon)) {
                static_cast<void>(advance());
                return;
            }
            if (at(TokenKind::RBrace)) {
                return;
            }
            static_cast<void>(advance());
        }
    }

    /// Recovery after a field value that no `;` followed. Consumes the stray tokens the author
    /// wrote where the `;` belongs (`width: 100px 100px;`), but stops at the next field boundary
    /// (`name :`) so that field is still parsed by the caller's loop, and at the block's `}`.
    void recoverAfterMissingFieldTerminator() {
        while (!at(TokenKind::EndOfFile) && !at(TokenKind::RBrace)) {
            if (at(TokenKind::Semicolon)) {
                static_cast<void>(advance());
                return;
            }
            if (at(TokenKind::Identifier) && peekIs(TokenKind::Colon)) {
                return;
            }
            static_cast<void>(advance());
        }
    }

    /// Rejects a control-flow word wherever an identifier may appear. Returns true if it fired.
    bool rejectIfForbidden() {
        if (at(TokenKind::Identifier) && isForbidden(current().text)) {
            report(Code::ForbiddenConstruct,
                   std::format("'{}' is not part of the .medui language", current().text));
            return true;
        }
        return false;
    }

    // -- grammar ------------------------------------------------------------

    bool parseScreenMember(ast::Screen& screen) {
        if (rejectIfForbidden()) {
            return false;
        }
        if (at(TokenKind::At)) {
            std::vector<ast::Annotation> annotations;
            while (at(TokenKind::At)) {
                std::optional<ast::Annotation> annotation = parseAnnotation();
                if (!annotation) {
                    return false;
                }
                annotations.push_back(std::move(*annotation));
            }
            return parseNodeInto(screen.nodes, std::move(annotations), Nesting{});
        }
        if (!at(TokenKind::Identifier)) {
            report(Code::UnexpectedToken,
                   std::format("expected a component, 'layout' or 'surface', found {}",
                               describe(current().kind)));
            return false;
        }

        const std::string word = current().text;
        if (word == "layout") {
            return parseLayout(screen);
        }
        if (word == "surface") {
            return parseSurface(screen);
        }
        if (word == "focus_order" || word == "initial_focus") {
            std::optional<ast::Field> field = parseField();
            if (!field) {
                return false;
            }
            if (declares(screen.focus, field->name)) {
                reportRepeat(field->name, field->namePosition);
            } else {
                screen.focus.push_back(std::move(*field));
            }
            return true;
        }
        return parseNodeInto(screen.nodes, {}, Nesting{});
    }

    /// Reports a name that is written twice in one scope (MEDUI-DEC-014): the repeat is the error,
    /// at the repeated name, and the first occurrence stays the one that counts.
    void reportRepeat(std::string_view what, const ast::Position& where) {
        diagnostics_.push_back(diagnose(Code::UnexpectedToken, file_, where.line, where.column,
                                        std::format("'{}' is written twice; a screen has one", what)));
    }

    [[nodiscard]] static bool declares(const std::vector<ast::Field>& fields, std::string_view name) {
        return std::ranges::any_of(fields, [name](const ast::Field& f) { return f.name == name; });
    }

    bool parseLayout(ast::Screen& screen) {
        const bool repeated = !screen.layoutKind.empty();
        if (repeated) {
            reportRepeat("layout", position());
        } else {
            screen.layoutPosition = position();
        }
        static_cast<void>(advance());  // 'layout'
        if (expect(TokenKind::Colon, "':' after 'layout'") == nullptr) {
            return false;
        }
        // Before expect(): a forbidden word is an Identifier, so without this `layout: if { }`
        // parsed clean. "Wherever an identifier may appear" has to include this one.
        if (rejectIfForbidden()) {
            return false;
        }
        const Token* kind = expect(TokenKind::Identifier, "a layout kind such as 'Vertical'");
        if (kind == nullptr) {
            return false;
        }
        // A second `layout:` is reported above and parsed into a scratch screen, so the first stays.
        ast::Screen  scratch;
        ast::Screen& target = repeated ? scratch : screen;
        target.layoutKind   = kind->text;
        target.layoutKindPosition = ast::Position{.line = kind->line, .column = kind->column};

        if (at(TokenKind::LBrace)) {
            static_cast<void>(advance());
            while (!at(TokenKind::RBrace) && !at(TokenKind::EndOfFile)) {
                std::optional<ast::Field> field = parseField();
                if (!field) {
                    recover();
                    continue;
                }
                if (declares(target.layout, field->name)) {
                    reportRepeat(field->name, field->namePosition);
                    continue;
                }
                target.layout.push_back(std::move(*field));
            }
            static_cast<void>(expect(TokenKind::RBrace, "'}' closing the layout block"));
        }
        if (at(TokenKind::Semicolon)) {
            static_cast<void>(advance());
        }
        return true;
    }

    bool parseSurface(ast::Screen& screen) {
        const ast::Position where = position();
        const bool          repeated = screen.surface.has_value();
        if (repeated) {
            reportRepeat("surface", where);
        }
        static_cast<void>(advance());  // 'surface'
        if (expect(TokenKind::Colon, "':' after 'surface'") == nullptr) {
            return false;
        }
        const ast::Position         widthAt = position();
        std::optional<std::int64_t> width   = parsePixels();
        if (!width || expect(TokenKind::Comma, "',' between the surface dimensions") == nullptr) {
            return false;
        }
        const ast::Position         heightAt = position();
        std::optional<std::int64_t> height   = parsePixels();
        if (!height) {
            return false;
        }
        if (!repeated) {
            screen.surface = ast::Point{.x = *width, .y = *height, .position = where, .xPosition = widthAt, .yPosition = heightAt};
        }
        static_cast<void>(expect(TokenKind::Semicolon, "';' after the surface"));
        return true;
    }

    std::optional<ast::Annotation> parseAnnotation() {
        ast::Annotation annotation;
        annotation.position = position();
        static_cast<void>(advance());  // '@'

        const Token* name = expect(TokenKind::Identifier, "an annotation name");
        if (name == nullptr) {
            return std::nullopt;
        }
        annotation.name = name->text;

        if (at(TokenKind::LParen)) {
            static_cast<void>(advance());
            while (!at(TokenKind::RParen) && !at(TokenKind::EndOfFile)) {
                // `@roles(service, calibration)` (#550, ADR-085) lists role names bare. Each is carried as an argument named
                // `role`, so the rest of the toolchain meets the one shape an annotation argument has; Serialize.cpp writes
                // the names bare again.
                if (annotation.name == "roles" && at(TokenKind::Identifier) && !peekIs(TokenKind::Colon)) {
                    const Token& word = current();
                    ast::Field   role;
                    role.name         = "role";
                    role.namePosition = ast::Position{.line = word.line, .column = word.column};
                    role.value        = std::make_shared<ast::Value>();
                    role.value->kind     = ast::ValueKind::Identifier;
                    role.value->position = role.namePosition;
                    role.value->text     = word.text;
                    annotation.arguments.push_back(std::move(role));
                    static_cast<void>(advance());
                    if (at(TokenKind::Comma)) {
                        static_cast<void>(advance());
                    }
                    continue;
                }
                std::optional<ast::Field> argument = parseField(/*terminated=*/false);
                if (!argument) {
                    return std::nullopt;
                }
                annotation.arguments.push_back(std::move(*argument));
                if (at(TokenKind::Comma)) {
                    static_cast<void>(advance());
                }
            }
            if (expect(TokenKind::RParen, "')' closing the annotation") == nullptr) {
                return std::nullopt;
            }
        }
        return annotation;
    }

    /// Where a node sits: how many containers enclose it, and whether one of them is a Row.
    struct Nesting {
        std::size_t containers{0};
        bool        insideRow{false};
    };

    /// The most containers one node may be inside (A2-DRAFT-A6). Layout is solved in one recursive
    /// pass over a tree this deep, so the bound is what keeps that pass, and every later walk,
    /// finite for any source.
    static constexpr std::size_t maxContainerDepth = 4;

    /// `Row` is the pinned container; every other one is a local extension.
    [[nodiscard]] static bool isContainer(std::string_view component) noexcept {
        return component == "Row" || component == "Column" || component == "Grid" || component == "Overlay" || component == "Dialog"
               || component == "Card" || component == "Tabs" || component == "Pager" || component == "Wizard"
               || component == "Drawer";
    }

    bool parseNodeInto(std::vector<ast::Node>& into, std::vector<ast::Annotation> annotations,
                       Nesting nesting) {
        if (rejectIfForbidden()) {
            return false;
        }
        const Token* component = expect(TokenKind::Identifier, "a component name");
        if (component == nullptr) {
            return false;
        }

        ast::Node node;
        node.component = component->text;
        node.position = ast::Position{.line = component->line, .column = component->column};
        node.annotations = std::move(annotations);

        const bool isRow       = node.component == "Row";
        const bool container   = isContainer(node.component);
        if (isRow && nesting.insideRow) {
            // ADR-011 decision 5: a solver restriction, not a budget one. The hint says so, and
            // deliberately does not borrow the budget argument, which does not apply here. A Row
            // anywhere under a Row is refused, not only a direct child, so the pinned rule keeps
            // its meaning now that a Row can hold a Column.
            diagnostics_.push_back(diagnose(
                Code::NestedRow, file_, node.position.line, node.position.column,
                "a Row cannot contain another Row"));
        }
        Nesting inner = nesting;
        if (container) {
            inner.containers = nesting.containers + 1;
            inner.insideRow  = nesting.insideRow || isRow;
            if (inner.containers > maxContainerDepth) {
                diagnostics_.push_back(diagnose(
                    Code::UnexpectedToken, file_, node.position.line, node.position.column,
                    std::format("'{}' nests containers {} deep; at most {} are allowed",
                                node.component, inner.containers, maxContainerDepth),
                    "flatten the screen: layout is solved in one pass over a tree of bounded depth"));
            }
        }

        if (expect(TokenKind::LBrace, "'{' after the component name") == nullptr) {
            return false;
        }

        while (!at(TokenKind::RBrace) && !at(TokenKind::EndOfFile)) {
            if (rejectIfForbidden()) {
                recover();
                continue;
            }
            // A nested component inside a container is `Identifier {`; a field is `Identifier :`.
            if (container && at(TokenKind::Identifier) && peekIsBrace()) {
                if (inner.containers > maxContainerDepth) {
                    // Already reported at the container; stop descending so a hostile source
                    // cannot make the parser recurse deeper than the bound.
                    recover();
                    continue;
                }
                if (!parseNodeInto(node.children, {}, inner)) {
                    recover();
                }
                continue;
            }
            if (at(TokenKind::At)) {
                // Only a container has children. The unannotated branch above already enforced
                // that; this one did not, so `Card { @x Label { } }` was accepted and - worse -
                // `Card { @x Row { } }` placed a Row at depth two with no MEDUI-E015, because the
                // annotated path also passed insideRow=false. Reported independently by three
                // reviewers on #209, and the AST contract in Ast.cppm says children is non-empty
                // only for a container, which the layout solver relies on.
                if (!container) {
                    report(Code::UnexpectedToken,
                           std::format("'{}' cannot contain another component", node.component),
                           "only a container (Row, Column, Grid, Overlay, Card, Tabs, Pager, Wizard or Dialog) holds child "
                           "components; move this out, or make the parent a container");
                    recover();
                    continue;
                }
                std::vector<ast::Annotation> childAnnotations;
                bool bad = false;
                while (at(TokenKind::At)) {
                    std::optional<ast::Annotation> annotation = parseAnnotation();
                    if (!annotation) { bad = true; break; }
                    childAnnotations.push_back(std::move(*annotation));
                }
                if (bad || inner.containers > maxContainerDepth
                    || !parseNodeInto(node.children, std::move(childAnnotations), inner)) {
                    recover();
                }
                continue;
            }
            std::optional<ast::Field> field = parseField();
            if (!field) {
                recover();
                continue;
            }
            if (declares(node.fields, field->name)) {
                reportRepeat(field->name, field->namePosition);
                continue;
            }
            node.fields.push_back(std::move(*field));
        }
        static_cast<void>(expect(TokenKind::RBrace, "'}' closing the component"));

        into.push_back(std::move(node));
        return true;
    }

    [[nodiscard]] bool peekIsBrace() const noexcept {
        return index_ + 1 < tokens_.size() && tokens_[index_ + 1].kind == TokenKind::LBrace;
    }

    std::optional<ast::Field> parseField(bool terminated = true) {
        if (rejectIfForbidden()) {
            return std::nullopt;
        }
        const Token* name = expect(TokenKind::Identifier, "a field name");
        if (name == nullptr) {
            return std::nullopt;
        }
        ast::Field field;
        field.name = name->text;
        field.namePosition = ast::Position{.line = name->line, .column = name->column};

        if (expect(TokenKind::Colon, "':' after the field name") == nullptr) {
            return std::nullopt;
        }
        std::shared_ptr<ast::Value> value = parseValue();
        if (value == nullptr) {
            return std::nullopt;
        }
        field.value = std::move(value);

        if (terminated && expect(TokenKind::Semicolon, "';' after the field") == nullptr) {
            // The field value parsed but a stray token sits where the ';' belongs
            // (`width: 100px 100px;`). Consume it here rather than returning with the cursor still
            // on it: the caller's member loop would otherwise re-enter parseField and report the
            // same token a second time as a bad field name, and the shared conformance corpus pins
            // exactly one MEDUI-E010 for this shape. Recovery stops at the next `name :` so a
            // following field (`width: 100px height: 20px;`) is still parsed.
            recoverAfterMissingFieldTerminator();
        }
        return field;
    }

    std::optional<std::int64_t> parsePixels() {
        const Token* number = expect(TokenKind::Number, "a pixel count");
        if (number == nullptr) {
            return std::nullopt;
        }
        if (number->text.starts_with('-')) {
            report(Code::UnexpectedToken, std::format("'{}' is not a pixel count: lengths are not negative", number->text));
            return std::nullopt;
        }
        if (!at(TokenKind::Identifier) || current().text != "px") {
            report(Code::UnexpectedToken,
                   std::format("expected 'px' after {}, found {}", number->text,
                               describe(current().kind)),
                   "lengths are written as Npx, e.g. 512px; there are no other units");
            return std::nullopt;
        }
        static_cast<void>(advance());  // 'px'

        std::int64_t pixels = 0;
        const auto [ptr, ec] = std::from_chars(
            number->text.data(), number->text.data() + number->text.size(), pixels);
        if (ec != std::errc{}) {
            report(Code::UnexpectedToken,
                   std::format("'{}' is not a pixel count this compiler can represent",
                               number->text));
            return std::nullopt;
        }
        static_cast<void>(ptr);
        return pixels;
    }

    std::shared_ptr<ast::Value> parseValue() {
        auto value = std::make_shared<ast::Value>();
        value->position = position();

        if (at(TokenKind::String)) {
            value->kind = ast::ValueKind::String;
            value->text = advance().text;
            return value;
        }
        if (at(TokenKind::LBracket)) {
            static_cast<void>(advance());
            value->kind = ast::ValueKind::List;
            while (!at(TokenKind::RBracket) && !at(TokenKind::EndOfFile)) {
                std::shared_ptr<ast::Value> element = parseValue();
                if (element == nullptr) {
                    return nullptr;
                }
                value->list.push_back(std::move(element));
                if (at(TokenKind::Comma)) {
                    static_cast<void>(advance());
                }
            }
            if (expect(TokenKind::RBracket, "']' closing the list") == nullptr) {
                return nullptr;
            }
            return value;
        }
        if (at(TokenKind::Number)) {
            const Token number = current();
            // `12.5` and `-4` are the signed and fractional literals of a range bound (#450). The
            // point is part of the number only where nothing separates the three tokens.
            const bool fractional = adjacentFraction();
            if (fractional || number.text.starts_with('-')) {
                std::string text = advance().text;
                if (fractional) {
                    static_cast<void>(advance());  // '.'
                    text += '.';
                    text += advance().text;
                }
                value->kind = ast::ValueKind::Decimal;
                value->text = std::move(text);
                return value;
            }
            // `500 ms` (#487): a count and one of the four duration units. Any other identifier after a
            // number is still read as an attempted pixel unit below.
            if (peekIs(TokenKind::Identifier)) {
                const std::string_view unit = tokens_[index_ + 1].text;
                if (unit == "ms" || unit == "s" || unit == "min" || unit == "h") {
                    std::int64_t parsed  = 0;
                    const auto [ptr, ec] = std::from_chars(number.text.data(), number.text.data() + number.text.size(), parsed);
                    if (ec != std::errc{} || ptr != number.text.data() + number.text.size()) {
                        report(Code::UnexpectedToken, std::format("'{}' is not an integer this compiler can represent", number.text));
                        return nullptr;
                    }
                    static_cast<void>(advance());
                    value->kind   = ast::ValueKind::Duration;
                    value->number = parsed;
                    value->text   = advance().text;
                    return value;
                }
            }

            // A standalone integer is a semantic value form (`max_length: 16`). An identifier
            // immediately after it still means the author attempted a unit, so route that shape
            // through parsePixels() to retain the precise unknown-unit diagnostic.
            if (!peekIs(TokenKind::Identifier)) {
                std::int64_t parsed = 0;
                const auto [ptr, ec] = std::from_chars(
                    number.text.data(), number.text.data() + number.text.size(), parsed);
                if (ec != std::errc{} || ptr != number.text.data() + number.text.size()) {
                    report(Code::UnexpectedToken,
                           std::format("'{}' is not an integer this compiler can represent",
                                       number.text));
                    return nullptr;
                }
                static_cast<void>(advance());
                value->kind = ast::ValueKind::Number;
                value->number = parsed;
                return value;
            }

            std::optional<std::int64_t> pixels = parsePixels();
            if (pixels) {
                // `Xpx, Ypx` is a point; a lone `Xpx` is a size. The comma decides.
                if (at(TokenKind::Comma)) {
                    static_cast<void>(advance());
                    const ast::Position         yAt = position();
                    std::optional<std::int64_t> y   = parsePixels();
                    if (!y) {
                        return nullptr;
                    }
                    value->kind = ast::ValueKind::Point;
                    value->point = ast::Point{.x = *pixels, .y = *y, .position = value->position, .xPosition = value->position, .yPosition = yAt};
                    return value;
                }
                value->kind = ast::ValueKind::Size;
                value->size = ast::Size{.fill = false, .pixels = *pixels,
                                        .position = value->position};
                return value;
            }
            return nullptr;
        }
        if (at(TokenKind::Identifier)) {
            if (rejectIfForbidden()) {
                return nullptr;
            }
            const std::string word = current().text;

            if (word == "t" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 't'
                static_cast<void>(advance());  // '('
                const Token* key = expect(TokenKind::String, "a text key, as t(\"STR-KEY\")");
                if (key == nullptr || expect(TokenKind::RParen, "')' closing t(") == nullptr) {
                    return nullptr;
                }
                value->kind = ast::ValueKind::TextKey;
                value->text = key->text;
                return value;
            }
            if (word == "img" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'img'
                static_cast<void>(advance());  // '('
                const Token* key = expect(TokenKind::String, "an image reference, as img(\"ID\")");
                if (key == nullptr || expect(TokenKind::RParen, "')' closing img(") == nullptr) {
                    return nullptr;
                }
                value->kind = ast::ValueKind::ImageRef;
                value->text = key->text;
                return value;
            }
            if (word == "kbd" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'kbd'
                static_cast<void>(advance());  // '('
                const Token* key = expect(TokenKind::String, "a keyboard layout reference, as kbd(\"ID\")");
                if (key == nullptr || expect(TokenKind::RParen, "')' closing kbd(") == nullptr) {
                    return nullptr;
                }
                value->kind = ast::ValueKind::KeyboardRef;
                value->text = key->text;
                return value;
            }
            if (word == "screen" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'screen'
                static_cast<void>(advance());  // '('
                const Token* key = expect(TokenKind::String, "a screen reference, as screen(\"ID\")");
                if (key == nullptr || expect(TokenKind::RParen, "')' closing screen(") == nullptr) {
                    return nullptr;
                }
                value->kind = ast::ValueKind::ScreenRef;
                value->text = key->text;
                return value;
            }
            if (word == "unit" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'unit'
                static_cast<void>(advance());  // '('
                const Token* key = expect(TokenKind::String, "a unit reference, as unit(\"ID\")");
                if (key == nullptr || expect(TokenKind::RParen, "')' closing unit(") == nullptr) {
                    return nullptr;
                }
                value->kind = ast::ValueKind::UnitRef;
                value->text = key->text;
                return value;
            }
            if (word == "icon" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'icon'
                static_cast<void>(advance());  // '('
                const Token* key = expect(TokenKind::String, "a symbol reference, as icon(\"ID\")");
                if (key == nullptr || expect(TokenKind::RParen, "')' closing icon(") == nullptr) {
                    return nullptr;
                }
                value->kind = ast::ValueKind::IconRef;
                value->text = key->text;
                return value;
            }
            if (word == "zone" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'zone'
                static_cast<void>(advance());  // '('
                value->kind = ast::ValueKind::Zone;
                for (std::size_t argument = 0; argument < 3; ++argument) {
                    if (argument > 0 && expect(TokenKind::Comma, "',' between a zone's low, high and colour") == nullptr) {
                        return nullptr;
                    }
                    std::shared_ptr<ast::Value> element = parseValue();
                    if (element == nullptr) {
                        return nullptr;
                    }
                    value->list.push_back(std::move(element));
                }
                if (expect(TokenKind::RParen, "')' closing zone(") == nullptr) {
                    return nullptr;
                }
                return value;
            }
            if (word == "region" && peekIs(TokenKind::LParen)) {
                static_cast<void>(advance());  // 'region'
                static_cast<void>(advance());  // '('
                value->kind = ast::ValueKind::Region;
                // Read member by member rather than as values: `Xpx, Ypx` read as one value is a position.
                const auto quoted = [this, &value](std::string_view what) {
                    const ast::Position at    = position();
                    const Token*        token = expect(TokenKind::String, what);
                    if (token == nullptr) {
                        return false;
                    }
                    auto element      = std::make_shared<ast::Value>();
                    element->kind     = ast::ValueKind::String;
                    element->position = at;
                    element->text     = token->text;
                    value->list.push_back(std::move(element));
                    return true;
                };
                if (!quoted("a region's ID, as region(\"STR-ID\", Xpx, Ypx, Wpx, Hpx, \"REQUIREMENT\")")) {
                    return nullptr;
                }
                for (std::size_t argument = 0; argument < 4; ++argument) {
                    if (expect(TokenKind::Comma, "',' between a region's ID, position and size") == nullptr) {
                        return nullptr;
                    }
                    const ast::Position               at     = position();
                    const std::optional<std::int64_t> pixels = parsePixels();
                    if (!pixels) {
                        return nullptr;
                    }
                    auto element      = std::make_shared<ast::Value>();
                    element->kind     = ast::ValueKind::Size;
                    element->position = at;
                    element->size     = ast::Size{.fill = false, .pixels = *pixels, .position = at};
                    value->list.push_back(std::move(element));
                }
                if (expect(TokenKind::Comma, "',' before a region's requirement") == nullptr || !quoted("a region's requirement, a quoted identifier")
                    || expect(TokenKind::RParen, "')' closing region(") == nullptr) {
                    return nullptr;
                }
                return value;
            }
            if (word == "Fill") {
                static_cast<void>(advance());
                value->kind = ast::ValueKind::Size;
                value->size = ast::Size{.fill = true, .pixels = 0, .position = value->position};
                return value;
            }

            // A dotted path: `Theme.Colors.ScoreDigits`. Kept whole and unresolved (#193).
            std::string path = advance().text;
            while (at(TokenKind::Dot)) {
                static_cast<void>(advance());
                const Token* part = expect(TokenKind::Identifier, "a name after '.'");
                if (part == nullptr) {
                    return nullptr;
                }
                path += '.';
                path += part->text;
            }
            // A dotted path is only a *colour token* when it is one. `Foo.Bar` and a truncated
            // `Theme.Colors` were both classified as ColorToken, which would have sent #193 to the
            // theme table for a value that never named a colour - and produced MEDUI-E030 "not in the
            // governed table" for what is really a malformed value.
            const bool isThemeColor = path.starts_with("Theme.Colors.") &&
                                      path.size() > std::string_view{"Theme.Colors."}.size();
            // Any other dotted path is an Identifier for #193 to interpret. This is syntactically
            // valid: whether a particular field admits a named value is a semantic-domain check.
            value->kind = isThemeColor ? ast::ValueKind::ColorToken : ast::ValueKind::Identifier;
            value->text = std::move(path);
            return value;
        }

        report(Code::UnexpectedToken,
               std::format("expected a value, found {}", describe(current().kind)));
        return nullptr;
    }

    /// Whether the current number is followed, with nothing between, by '.' and an unsigned number.
    [[nodiscard]] bool adjacentFraction() const noexcept {
        if (index_ + 2 >= tokens_.size()) {
            return false;
        }
        const Token& whole    = tokens_[index_];
        const Token& point    = tokens_[index_ + 1];
        const Token& fraction = tokens_[index_ + 2];
        return point.kind == TokenKind::Dot && fraction.kind == TokenKind::Number && !fraction.text.starts_with('-') && point.line == whole.line
               && fraction.line == whole.line && point.column == whole.column + whole.text.size() && fraction.column == point.column + 1;
    }

    [[nodiscard]] bool peekIs(TokenKind kind) const noexcept {
        return index_ + 1 < tokens_.size() && tokens_[index_ + 1].kind == kind;
    }

    // -- post-parse structural checks ---------------------------------------

    /// Ids must be unique across the whole screen, not merely within a parent: golden references
    /// (#196) and requirement traces address a node by id alone.
    void checkDuplicateIds(const ast::Screen& screen) {
        std::map<std::string, ast::Position> seen;
        const auto visit = [&](auto&& self, const ast::Node& node) -> void {
            for (const ast::Field& field : node.fields) {
                if (field.name != "id" || field.value == nullptr) {
                    continue;
                }
                const std::string& id = field.value->text;
                if (id.empty()) {
                    continue;
                }
                // Pointed at the id *value*, not the `id` keyword: the shared conformance corpus
                // pins MEDUI-E014 at the duplicated name itself, which is also what an author
                // scans for.
                const ast::Position where = field.value->position;
                const auto [it, inserted] = seen.emplace(id, where);
                if (!inserted) {
                    diagnostics_.push_back(diagnose(
                        Code::DuplicateNodeId, file_, where.line, where.column,
                        std::format("node id '{}' is already used at line {}, column {}", id,
                                    it->second.line, it->second.column)));
                }
            }
            for (const ast::Node& child : node.children) {
                self(self, child);
            }
        };
        for (const ast::Node& node : screen.nodes) {
            visit(visit, node);
        }
        checkBackgroundIdCollisions(screen);
    }

    /// Node ids are unique once the synthesized `<container id>-background` nodes are counted
    /// (`spec/component-model.md`, "Resource identifiers"): a container with a `background` owns that
    /// id, so an authored id equal to it - before or after the container - is `MEDUI-E014` at the
    /// authored `id` value. The generic duplicate check above cannot see it, because the synthesized
    /// node is not in the source.
    void checkBackgroundIdCollisions(const ast::Screen& screen) {
        std::map<std::string, ast::Position> owned;  // synthesized id -> the container's `id` value
        const auto collect = [&](auto&& self, const ast::Node& node) -> void {
            const bool        container = node.component == "Row" || node.component == "Column" || node.component == "Grid" || node.component == "Overlay";
            const ast::Field* id        = nullptr;
            bool              background = false;
            for (const ast::Field& field : node.fields) {
                if (field.name == "id" && field.value != nullptr) {
                    id = &field;
                } else if (field.name == "background") {
                    background = true;
                }
            }
            if (container && background && id != nullptr && !id->value->text.empty()) {
                owned.emplace(id->value->text + "-background", id->value->position);
            }
            for (const ast::Node& child : node.children) {
                self(self, child);
            }
        };
        for (const ast::Node& node : screen.nodes) {
            collect(collect, node);
        }
        if (owned.empty()) {
            return;
        }
        const auto check = [&](auto&& self, const ast::Node& node) -> void {
            for (const ast::Field& field : node.fields) {
                if (field.name != "id" || field.value == nullptr) {
                    continue;
                }
                if (const auto found = owned.find(field.value->text); found != owned.end()) {
                    const ast::Position where = field.value->position;
                    diagnostics_.push_back(diagnose(Code::DuplicateNodeId,
                                                    file_,
                                                    where.line,
                                                    where.column,
                                                    std::format("node id '{}' is the background that the container at line {}, column {} synthesizes",
                                                                field.value->text,
                                                                found->second.line,
                                                                found->second.column)));
                }
            }
            for (const ast::Node& child : node.children) {
                self(self, child);
            }
        };
        for (const ast::Node& node : screen.nodes) {
            check(check, node);
        }
    }

    std::vector<Token> tokens_;
    std::string file_;
    std::size_t index_{0};
    std::vector<cli::Diagnostic> diagnostics_;
};

}  // namespace

ParseResult parse(std::string_view source, std::string file) {
    ParseResult result;

    LexResult lexed = lex(source, file);
    result.diagnostics = std::move(lexed.diagnostics);
    if (lexed.tokens.empty()) {
        return result;  // only when the source was rejected whole, e.g. bad UTF-8
    }

    Parser parser{std::move(lexed.tokens), std::move(file)};
    result.screen = parser.parseScreen();
    std::vector<cli::Diagnostic> parsed = parser.take();
    result.diagnostics.insert(result.diagnostics.end(), std::make_move_iterator(parsed.begin()),
                              std::make_move_iterator(parsed.end()));
    return result;
}

}  // namespace mdux::tools::medui
