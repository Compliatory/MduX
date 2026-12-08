// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// MduX — tests/medui
// Role: BDD scenarios for compiling `TextArea`, `mask`, `Keyboard` and `NumericKeypad`, and for the layouts
//       they are compiled against (#488).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-054 Text entry components over baked keyboard layouts
// LLM: Every case mutates the committed keyboard-panel screen or recipe, served from memory. A key a field would
//      refuse must stay a build error: the device can only refuse it one keystroke at a time.

import std;
import speclab;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.kbdbake;
import mdux.tools.medui.compile;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.package;
import mdux.tools.medui.touch;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace ms  = mdux::medui;
namespace kb  = mdux::tools::kbdbake;
namespace cli = mdux::tools::cli;

constexpr std::string_view recipePath = "recipes/screen/keyboard-panel.toml";
constexpr std::string_view sourcePath = "recipes/screen/keyboard-panel/KeyboardPanel.medui";

[[nodiscard]] std::string committed(std::string_view relative) {
    const auto bytes = md::readFile(std::filesystem::path{MDUX_REPO_ROOT} / relative);
    speclab::core::Assertions::require(bytes.has_value(), "{} is committed", relative);
    return std::string{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
}

[[nodiscard]] std::string with(std::string text, std::string_view from, std::string_view to) {
    const std::size_t at = text.find(from);
    speclab::core::Assertions::require(at != std::string::npos, "the committed text holds '{}'", from);
    return text.replace(at, from.size(), to);
}

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] bool reports(md::Code code) const {
        return std::ranges::any_of(diagnostics, [code](const cli::Diagnostic& diagnostic) {
            return diagnostic.code == md::info(code).id;
        });
    }
};

[[nodiscard]] Compiled compile(const std::string& source, const std::string& recipeText) {
    Compiled   result;
    const auto recipe = md::parseRecipe(recipeText, recipePath, result.diagnostics);
    if (!recipe.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
        if (path.generic_string().ends_with(sourcePath)) {
            const auto view = std::as_bytes(std::span{source});
            return std::vector<std::byte>{view.begin(), view.end()};
        }
        return md::readFile(path);
    };
    result.outputs = md::run(*recipe,
                             recipePath,
                             std::as_bytes(std::span{recipeText}),
                             std::filesystem::path{MDUX_REPO_ROOT},
                             result.diagnostics,
                             nullptr,
                             reader);
    return result;
}

}  // namespace

const mdux::spec::Register textEntryCompiles{
    "A masked field, a text area, a keyboard and a keypad compile and survive a round trip (#488)", "evidence-unit", [] {
        return speclab::Test("medui-text-entry-compiles")
            .Given("the committed keyboard screen", [] {})
            .When("it is compiled and its package read back", [] {})
            .Then("the screen carries every locale's keys, the separator of each, and reproduces its bytes", [] {
                mdux::spec::Checks checks;
                const Compiled     compiled = compile(committed(sourcePath), committed(recipePath));
                speclab::core::Assertions::require(compiled.outputs.has_value(), "the screen compiles");
                const auto read = md::readPackage(compiled.outputs->packageJson, "package.json");
                speclab::core::Assertions::require(read.ok(), "the package reads back");
                const ms::ScreenPackage package = read.document.package();
                checks.expect(md::writePackage(package) == compiled.outputs->packageJson, "writing what was read reproduces the bytes");

                const auto* code = std::get_if<ms::TextInputSpec>(&package.find("access-code")->payload);
                const auto* note = std::get_if<ms::TextInputSpec>(&package.find("note")->payload);
                const auto* keys = std::get_if<ms::KeyboardSpec>(&package.find("note-keys")->payload);
                const auto* pad  = std::get_if<ms::KeyboardSpec>(&package.find("code-keys")->payload);
                speclab::core::Assertions::require(code && note && keys && pad, "each node has its payload");
                checks.expect(code->masked && code->lines == 0, "the code is a masked single line");
                checks.expect(!note->masked && note->lines == 2 && note->maxLength == 32, "the note is two lines");
                checks.expect(keys->target == "note" && keys->layout == "main" && keys->locales.size() == 4, "a keyboard holds every approved locale");
                checks.expect(pad->kind == ms::KeypadKeys::DigitsDecimal && pad->target == "access-code", "the keypad types into the code");

                // The same layout over a single line, its charset removed so that it admits every letter.
                const Compiled single = compile(with(with(committed(sourcePath), "target: note;", "target: access-code;"), "charset: CODE;", ""),
                                                committed(recipePath));
                speclab::core::Assertions::require(single.outputs.has_value(), "a keyboard of a single line compiles");
                const auto line = md::readPackage(single.outputs->packageJson, "package.json");
                speclab::core::Assertions::require(line.ok(), "and reads back");
                const auto  screen = line.document.package();
                const auto* narrow = std::get_if<ms::KeyboardSpec>(&screen.find("note-keys")->payload);
                for (std::size_t index = 0; narrow != nullptr && index < narrow->locales.size(); ++index) {
                    const auto breaks = [](const ms::KeyboardKey& key) { return key.command == ms::KeyCommand::NewLine; };
                    checks.expect(std::ranges::none_of(narrow->locales[index].keys, breaks)
                                      && narrow->locales[index].keys.size() + 1 == keys->locales[index].keys.size(),
                                  "only the line-break key is left out");
                }
                for (const auto& [locale, separator] : {std::pair{"en-US", U'.'}, std::pair{"fr-FR", U','}, std::pair{"vi-VN", U','}}) {
                    const ms::KeyboardLocale* held = pad->find(locale);
                    checks.expect(held != nullptr && held->keys.size() > 9 && held->keys[9].scalar == separator,
                                  std::format("{} offers its own decimal separator", locale));
                }
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register textEntryCompileRefusals{
    "A keyboard that escapes its field, lacks a locale or is too small is refused at build time (#488)", "evidence-unit", [] {
        return speclab::Test("medui-text-entry-refusals")
            .Given("the committed keyboard screen, wrong in one way at a time", [] {})
            .When("each is compiled", [] {})
            .Then("none produces an artifact, and the diagnostic names the reason", [] {
                mdux::spec::Checks checks;
                const std::string  source = committed(sourcePath);
                const std::string  recipe = committed(recipePath);
                const auto refused = [&](std::string_view what, md::Code code, const std::string& screen, const std::string& build) {
                    const Compiled compiled = compile(screen, build);
                    checks.expect(!compiled.outputs.has_value() && compiled.reports(code),
                                  std::format("{}: {}", what, compiled.diagnostics.empty() ? "no diagnostic" : compiled.diagnostics.front().message));
                };

                refused("a target that is no field", md::Code::ReferenceKindMismatch, with(source, "target: note;", "target: title;"), recipe);
                refused("a target that is no node", md::Code::ReferenceKindMismatch, with(source, "target: note;", "target: nowhere;"), recipe);
                refused("a layout outside the field's charset",
                        md::Code::KeyboardEscapesCharset,
                        with(source, "requirement: \"SRS-EN-ENTRY\";", "requirement: \"SRS-EN-ENTRY\";\n        charset: CODE;"),
                        recipe);
                refused("an approved locale with no layout",
                        md::Code::UnknownResourceId,
                        source,
                        with(with(recipe, "\"main\", \"main\", \"main\", \"main\"", "\"main\", \"main\", \"main\""),
                             "    \"generated/keyboard/cyrillic-ru-ru/package.json\",\n",
                             ""));
                refused("a layout name nobody lists", md::Code::UnknownResourceId, with(source, "kbd(\"main\")", "kbd(\"other\")"), recipe);
                refused("more lines than a text area holds", md::Code::DeclaredBoundExceedsLimit, with(source, "max_lines: 2;", "max_lines: 9;"), recipe);
                refused("keys below the gloved touch minimum", md::Code::TouchTargetBelowMinimum, source, with(recipe, "\"standard\"", "\"gloved\""));
                refused("legends unreadable at the declared distance",
                        md::Code::TextBelowLegibleSize,
                        source,
                        with(recipe, "distanceMillimetres = 700", "distanceMillimetres = 5000"));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register keyboardLocalesApart{
    "Keys of two locales are not held to a spacing between each other (#488)", "evidence-unit", [] {
        return speclab::Test("medui-keyboard-locales-apart")
            .Given("a keyboard whose two locales divide its row differently, each within the minima", [] {})
            .When("its touch targets are checked", [] {})
            .Then("nothing is reported", [] {
                mdux::spec::Checks checks;
                static constexpr std::array<std::uint8_t, 1>    two{2};
                static constexpr std::array<std::uint8_t, 1>    three{3};
                static constexpr std::array<ms::KeyboardKey, 3> keys{ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = U'a'},
                                                                     ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = U'b'},
                                                                     ms::KeyboardKey{.command = ms::KeyCommand::Scalar, .scalar = U'c'}};
                static constexpr std::array<ms::KeyboardLocale, 2> locales{
                    ms::KeyboardLocale{.locale = "en-US", .rowLengths = two, .keys = std::span{keys}.first(2)},
                    ms::KeyboardLocale{.locale = "fr-FR", .rowLengths = three, .keys = keys}};
                static constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{
                    .id      = "keys",
                    .bounds  = {0, 0, 96, 40},
                    .payload = ms::KeyboardSpec{.target = "field", .layout = "probe", .kind = ms::KeypadKeys::Layout, .locales = locales}}};
                const ms::ScreenPackage screen{.id = "apart", .surfaceWidth = 96, .surfaceHeight = 40, .nodes = nodes};
                checks.expect(md::touchTargets(screen).size() == 5, "every key of each locale is a target");
                const auto found = md::checkTouchTargets(screen, {}, 420, md::TouchProfile::Standard, "probe.medui");
                checks.expect(found.empty(), found.empty() ? std::string{} : found.front().message);
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register keyboardLayoutRefusals{
    "A keyboard layout that types what no field can hold is not baked (#488)", "evidence-unit", [] {
        return speclab::Test("medui-keyboard-layout-refusals")
            .Given("a layout of two keys", [] {})
            .When("it is written as it stands, and with each fault", [] {})
            .Then("only the sound one has bytes, and they read back", [] {
                mdux::spec::Checks checks;
                const kb::Layout   sound{.id         = "probe",
                                         .locale     = "en-US",
                                         .rowLengths = {2},
                                         .keys       = {{.command = ms::KeyCommand::Scalar, .scalar = U'a', .shifted = U'A'},
                                                        {.command = ms::KeyCommand::DeleteBack}}};
                const auto written = kb::writeLayout(sound);
                speclab::core::Assertions::require(written.has_value(), "the sound layout is written");
                const auto read = kb::readLayout(*written);
                checks.expect(read.has_value() && read->keys == sound.keys && read->rowLengths == sound.rowLengths, "and reads back");

                const auto refused = [&](std::string_view what, const auto& change) {
                    kb::Layout layout = sound;
                    change(layout);
                    checks.expect(!kb::refusalOf(layout).empty() && !kb::writeLayout(layout).has_value(), what);
                };
                refused("a control character", [](kb::Layout& layout) { layout.keys[0].scalar = U'\t'; });
                refused("a scalar NFC would not write", [](kb::Layout& layout) { layout.keys[0].scalar = char32_t{0x212B}; });
                refused("one scalar on two keys", [](kb::Layout& layout) {
                    layout.keys[1] = {.command = ms::KeyCommand::Scalar, .scalar = U'a'};
                });
                refused("a command key that types", [](kb::Layout& layout) { layout.keys[1].scalar = U'x'; });
                refused("rows that do not cover the keys", [](kb::Layout& layout) { layout.rowLengths = {3}; });
                refused("more rows than a keyboard holds", [](kb::Layout& layout) {
                    layout.rowLengths.assign(ms::maxKeyboardRows + 1, 0);
                });
                checks.raise();
            })
            .Execute();
    }};
