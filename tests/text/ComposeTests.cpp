// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — tests/text
// Role: The governed input composition (#497) against the baker's normaliser, and the field editor's mark rules.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-053 Governed text entry across scripts
// Compliance: ADR-039 Mark positioning and normalisation in the text baker
// LLM: Two implementations of NFC must agree: mdux.tools.normalize, which bakes the words, and mdux.medui.compose,
//      which composes what an operator types. Their tables come from one committed UnicodeData.txt.

import std;
import speclab;
import mdux.core.result;
import mdux.font.schema;
import mdux.medui.compose;
import mdux.medui.input;
import mdux.tools.normalize;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms        = mdux::medui;
namespace normalize = mdux::tools::normalize;

/// What NFC makes of a sequence, when it is one scalar.
[[nodiscard]] std::optional<char32_t> single(std::u32string_view sequence) {
    const std::u32string composed = normalize::nfc(sequence);
    return composed.size() == 1 ? std::optional{composed.front()} : std::nullopt;
}

/// The letters the baker's normaliser covers: Latin, Greek, Cyrillic and Latin Extended Additional.
[[nodiscard]] std::vector<char32_t> letters() {
    std::vector<char32_t> all;
    for (const auto& [first, last] : {std::pair<char32_t, char32_t>{0x20, 0x2FF}, {0x370, 0x52F}, {0x1E00, 0x1EFF}}) {
        for (char32_t point = first; point <= last; ++point) {
            all.push_back(point);
        }
    }
    return all;
}

constexpr std::array<mdux::font::CharsetRange, 3> fontRanges{
    mdux::font::CharsetRange{.first = U' ', .last = U'~'},
    mdux::font::CharsetRange{.first = 0xC0, .last = 0x1B0},
    mdux::font::CharsetRange{.first = 0x1EA0, .last = 0x1EF9},
};

[[nodiscard]] std::u32string typed(const ms::FieldEditor& editor) {
    return {editor.value().begin(), editor.value().end()};
}

}  // namespace

const mdux::spec::Register inputCompositionAgreesWithTheBaker{
    "A mark typed after a letter composes as the baker's NFC does",
    "evidence-unit",
    [] {
        return speclab::Test("text-input-composition-agrees-with-nfc")
            .Given("every letter the baker normalises and every combining diacritical mark", [] {})
            .When("each pair, and each pair of marks, is composed at the input boundary", [] {})
            .Then("the result is the baker's single scalar, or nothing when the baker keeps several",
                  [] {
                      mdux::spec::Checks checks;
                      std::size_t        composed = 0;
                      std::size_t        wrong    = 0;
                      for (const char32_t letter : letters()) {
                          if (ms::isCombiningMark(letter) || normalize::nfc(std::u32string{letter}) != std::u32string{letter}) {
                              continue;
                          }
                          for (char32_t mark = 0x300; mark <= 0x36F; ++mark) {
                              const auto ours   = ms::composeWithMark(letter, mark);
                              const auto theirs = single(std::u32string{letter, mark});
                              composed += ours.has_value() ? 1U : 0U;
                              wrong += ours != theirs ? 1U : 0U;
                          }
                      }
                      checks.expect(wrong == 0, std::format("{} pairs disagree", wrong));
                      checks.expect(composed > 500, std::format("{} pairs compose", composed));

                      // Two marks, in either order: what an operator reaches through the first composition.
                      std::size_t twice = 0;
                      for (char32_t letter = U'A'; letter <= U'z'; ++letter) {
                          for (char32_t first = 0x300; first <= 0x345; ++first) {
                              const auto held = ms::composeWithMark(letter, first);
                              if (!held) {
                                  continue;
                              }
                              for (char32_t second = 0x300; second <= 0x345; ++second) {
                                  const auto ours = ms::composeWithMark(*held, second);
                                  twice += ours.has_value() ? 1U : 0U;
                                  wrong += ours != single(std::u32string{letter, first, second}) ? 1U : 0U;
                              }
                          }
                      }
                      checks.expect(wrong == 0, std::format("{} triples disagree", wrong));
                      checks.expect(twice > 100, std::format("{} triples compose", twice));

                      checks.expect(ms::normalisedScalar(0x212B) == 0x00C5 && ms::normalisedScalar(0x2126) == 0x03A9 &&
                                        ms::normalisedScalar(0x1F71) == 0x03AC,
                                    "a singleton is replaced by the letter NFC writes");
                      checks.expect(!ms::isNormalisedScalar(0x0301) && !ms::isNormalisedScalar(0x212A) && ms::isNormalisedScalar(0x1EC5),
                                    "a mark and a singleton are not values; a precomposed letter is");
                      for (const char32_t mark : {char32_t{0x05B0}, char32_t{0x064E}, char32_t{0x093F}, char32_t{0x0E31}, char32_t{0x3099}, char32_t{0x1D165}}) {
                          checks.expect(!ms::isNormalisedScalar(mark), std::format("U+{:04X} is a mark of its script", static_cast<std::uint32_t>(mark)));
                      }
                      for (const char32_t scalar : {char32_t{0x0958}, char32_t{0xF900}, char32_t{0xFB1D}, char32_t{0x1161}, char32_t{0x11A8}, char32_t{0x2F800}}) {
                          checks.expect(!ms::isNormalisedScalar(scalar), std::format("U+{:04X} is not NFC on its own", static_cast<std::uint32_t>(scalar)));
                      }
                      // The tables against the baker, over everything it normalises.
                      std::size_t disagreeing = 0;
                      for (const char32_t scalar : letters()) {
                          const bool stands = normalize::nfc(std::u32string{scalar}) == std::u32string{scalar};
                          disagreeing += !ms::isCombiningMark(scalar) && ms::isNormalisedScalar(scalar) != stands ? 1U : 0U;
                      }
                      checks.expect(disagreeing == 0, std::format("{} letters disagree with the baker", disagreeing));
                      checks.expect(ms::isNormalisedScalar(0x05D0) && ms::isNormalisedScalar(0x0915) && ms::isNormalisedScalar(0x4E00), "letters are not");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aMarkFollowsOnlyTheLetterJustTyped{
    "A combining mark composes only with the letter the edit before it entered",
    "evidence-unit",
    [] {
        return speclab::Test("text-input-mark-needs-its-letter")
            .Given("a field that is being edited", [] {})
            .When("letters and marks are typed, with other edits between them", [] {})
            .Then("an accepted mark changes one cell, and a refused one changes nothing",
                  [] {
                      mdux::spec::Checks      checks;
                      std::array<char32_t, 4> storage{};
                      auto                    made = ms::FieldEditor::create("name", storage, {}, fontRanges, {}, 3);
                      checks.expect(made.has_value(), "the editor is created");
                      if (!made) {
                          checks.raise();
                          return;
                      }
                      ms::FieldEditor& editor = *made;
                      editor.focus({.kind = ms::FocusKind::Enter, .nodeId = "name"});
                      const auto type = [&](char32_t scalar) {
                          return editor.apply({.kind = ms::EditKind::InsertScalar, .scalar = scalar});
                      };
                      const auto refused = [&](char32_t scalar, ms::InputError why, std::string_view what) {
                          const std::u32string before = typed(editor);
                          const auto           got    = type(scalar);
                          checks.expect(!got && got.error() == why && typed(editor) == before, std::string{what});
                      };

                      refused(0x0301, ms::InputError::MarkWithoutBase, "a mark in an empty field has no letter");
                      checks.expect(type(U'e').has_value() && type(0x0302).has_value() && type(0x0323).has_value(), "e, circumflex, dot below");
                      checks.expect(typed(editor) == U"ệ" && editor.caret() == 1U, "one letter in one cell");

                      checks.expect(type(U'a').has_value() && type(U'b').has_value(), "the field fills");
                      refused(0x0301, ms::InputError::NoPrecomposedForm, "b with acute has no precomposed form");
                      refused(0x0307, ms::InputError::MarkWithoutBase, "a refused mark closes the letter");

                      checks.expect(editor.apply({.kind = ms::EditKind::DeleteBack}).has_value(), "b is deleted");
                      refused(0x0301, ms::InputError::MarkWithoutBase, "the letter left of the caret after a deletion is not open");

                      checks.expect(editor.apply({.kind = ms::EditKind::DeleteBack}).has_value() && type(U'o').has_value() && type(U'u').has_value(), "refill");
                      checks.expect(type(0x031B).has_value(), "a mark composes in a full field: it adds nothing");
                      checks.expect(typed(editor) == U"ệoư", "the horn went on the u");

                      editor.focus({.kind = ms::FocusKind::Leave, .nodeId = "name"});
                      editor.focus({.kind = ms::FocusKind::Enter, .nodeId = "name"});
                      refused(0x0301, ms::InputError::MarkWithoutBase, "leaving the field closes the letter");

                      checks.expect(editor.apply({.kind = ms::EditKind::DeleteBack}).has_value() && type(U'u').has_value(), "type u again");
                      checks.expect(editor.handleKey({.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}).has_value(), "a commit key");
                      refused(0x0301, ms::InputError::MarkWithoutBase, "a key between a letter and a mark separates them");

                      checks.expect(editor.apply({.kind = ms::EditKind::DeleteBack}).has_value() && type(U'u').has_value(), "type u once more");
                      editor.interrupt();
                      refused(0x0301, ms::InputError::MarkWithoutBase, "dropped input closes the letter");

                      checks.expect(editor.apply({.kind = ms::EditKind::DeleteBack}).has_value() && type(0x212B).has_value(), "type the angstrom sign");
                      checks.expect(editor.value().back() == 0x00C5, "it is held as the letter NFC writes");

                      std::array<char32_t, 4>          other{};
                      static constexpr std::array<char32_t, 2> decomposed{U'e', 0x0301};
                      const auto bound = ms::FieldEditor::create("name", other, decomposed, fontRanges, {}, 3);
                      checks.expect(!bound && bound.error() == ms::InputError::NotNormalised, "a decomposed initial value is refused");

                      // The node's charset judges the composed letter, not the mark.
                      static constexpr std::array<mdux::font::CharsetRange, 1> plain{mdux::font::CharsetRange{.first = U'a', .last = U'z'}};
                      auto narrow = ms::FieldEditor::create("code", other, {}, fontRanges, plain, 3);
                      checks.expect(narrow.has_value(), "a narrowed editor");
                      if (narrow) {
                          narrow->focus({.kind = ms::FocusKind::Enter, .nodeId = "code"});
                          checks.expect(narrow->apply({.kind = ms::EditKind::InsertScalar, .scalar = U'a'}).has_value(), "a is in the charset");
                          const auto accented = narrow->apply({.kind = ms::EditKind::InsertScalar, .scalar = 0x0301});
                          checks.expect(!accented && accented.error() == ms::InputError::ScalarNotPermitted && narrow->value().back() == U'a',
                                        "á is not, so the mark is refused and the a stays");
                      }
                      checks.raise();
                  })
            .Execute();
    }};
