// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-22
//
// MduX — mdux.tools.medui.check
// Role: Implementation of the single-file checker.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read tests/medui/CheckTests.cpp first. Skipped stages must emit an MDC0NN note; dropping one makes a partial run
//      of mdux-medui-check look like a complete clean pass.

module;

module mdux.tools.medui.check;

import std;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.toml;
import mdux.tools.medui.ast;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.goldens;
import mdux.tools.medui.layout;
import mdux.tools.medui.parser;
import mdux.tools.medui.semantic;
import mdux.tools.normalize;

namespace mdux::tools::medui {

namespace {

namespace ms   = mdux::medui;
namespace toml = mdux::tools::toml;

/// Codes for what a run could not cover. Local to this tool, in the sense `SHE0NN` and `SCP0NN` are:
/// the `MEDUI-E0NN` registry is the shared contract for what a screen may *say*, and "this run did
/// not check X" is a statement about the run rather than about the screen.
constexpr std::string_view textNotChecked      = "MDC001";
constexpr std::string_view layoutNotChecked    = "MDC002";
constexpr std::string_view resourcesNotChecked = "MDC003";

void note(std::vector<cli::Diagnostic>& diagnostics, std::string file, std::string_view code, std::string message, std::string fixHint) {
    cli::Diagnostic entry;
    entry.file     = std::move(file);
    entry.code     = std::string{code};
    entry.severity = cli::Severity::Note;
    entry.message  = std::move(message);
    entry.fixHint  = std::move(fixHint);
    diagnostics.push_back(std::move(entry));
}

/// One translatable string, by an id every locale shares: `strings:KEY`, `messages:KEY.form`, ...
struct Worded {
    std::string id;
    std::string text;
};

[[nodiscard]] std::vector<std::string> arrayOf(const toml::Table* table, std::string_view member) {
    const toml::Value* value = table == nullptr ? nullptr : table->find(member);
    return value == nullptr ? std::vector<std::string>{} : value->asStringArray();
}

[[nodiscard]] std::vector<Worded> wordsOf(const toml::Document& document) {
    std::vector<Worded> found;
    const auto          keyed = [&found](std::string_view table, const std::vector<std::string>& values, const auto& name) {
        for (std::size_t index = 0; index < values.size(); ++index) {
            if (!values[index].empty()) {
                found.push_back({std::format("{}:{}", table, name(index)), values[index]});
            }
        }
    };
    const toml::Table* strings = document.table("strings");
    const auto         keys    = arrayOf(strings, "keys");
    keyed("strings", arrayOf(strings, "values"), [&](std::size_t index) { return index < keys.size() ? keys[index] : std::to_string(index); });

    const toml::Table* messages    = document.table("messages");
    const auto         messageKeys = arrayOf(messages, "keys");
    const auto         forms       = arrayOf(messages, "forms");
    keyed("messages", arrayOf(messages, "values"), [&](std::size_t index) {
        return index < messageKeys.size() && index < forms.size() ? messageKeys[index] + "." + forms[index] : std::to_string(index);
    });

    const toml::Table* slots = document.table("slots");
    const auto         owner = arrayOf(slots, "messages");
    const auto         names = arrayOf(slots, "names");
    // A variant slot's words are its alternatives, split on `|`: each is compared on its own.
    const auto words = arrayOf(slots, "words");
    for (std::size_t index = 0; index < words.size(); ++index) {
        const std::string slot  = index < owner.size() && index < names.size() ? owner[index] + "." + names[index] : std::to_string(index);
        std::size_t       begin = 0;
        for (std::size_t position = 0; !words[index].empty() && begin <= words[index].size(); ++position) {
            const std::size_t end = std::min(words[index].find('|', begin), words[index].size());
            found.push_back({std::format("slots:{}.{}", slot, position), words[index].substr(begin, end - begin)});
            begin = end + 1;
        }
    }

    // The members of `tools/i18n/text_recipes.py`, under its ids.
    const toml::Table* calendar = document.table("calendar");
    for (const std::string_view member : {"dayPeriods", "months", "monthsAbbreviated", "weekdays", "weekdaysAbbreviated", "fieldNames"}) {
        keyed("calendar", arrayOf(calendar, member), [&](std::size_t index) { return std::format("{}.{}", member, index); });
    }
    const auto formats = arrayOf(calendar, "formats");
    keyed("calendar", arrayOf(calendar, "patterns"), [&](std::size_t index) {
        return "patterns." + (index < formats.size() ? formats[index] : std::to_string(index));
    });
    if (const toml::Value* title = calendar == nullptr ? nullptr : calendar->find("monthTitle"); title != nullptr) {
        found.push_back({"calendar:monthTitle", title->asString()});
    }
    return found;
}

/// NFC, as the baker will compose it, then lowercase for the scripts the approved locales write: ASCII, Latin-1, Latin Extended-A and its Vietnamese
/// additions, and Cyrillic. Other letters are left alone.
[[nodiscard]] std::u32string folded(std::string_view utf8) {
    std::u32string decoded;
    for (std::size_t index = 0; index < utf8.size();) {
        const auto        lead   = static_cast<unsigned char>(utf8[index]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        char32_t          point  = length == 1 ? lead : lead & (0x7FU >> length);
        for (std::size_t next = 1; next < length && index + next < utf8.size(); ++next) {
            point = (point << 6U) | (static_cast<unsigned char>(utf8[index + next]) & 0x3FU);
        }
        index += length;
        decoded.push_back(point);
    }
    std::u32string out = normalize::nfc(decoded);
    for (char32_t& point : out) {
        const bool even = (point & 1U) == 0;
        // Latin Extended-A pairs its capitals on even code points in some runs and on odd ones in others.
        const bool extendedCapital = (even && ((point >= 0x100 && point <= 0x137) || (point >= 0x14A && point <= 0x177)))
                                     || (!even && ((point >= 0x139 && point <= 0x148) || (point >= 0x179 && point <= 0x17D)));
        if ((point >= U'A' && point <= U'Z') || (point >= 0xC0 && point <= 0xDE && point != 0xD7) || (point >= 0x410 && point <= 0x42F)) {
            point += 32;
        } else if (point >= 0x400 && point <= 0x40F) {
            point += 80;
        } else if (point == 0x178) {
            point = 0xFF;
        } else if (extendedCapital || point == 0x1A0 || point == 0x1AF || (even && point >= 0x1EA0 && point <= 0x1EF9)) {
            point += 1;
        }
    }
    return out;
}

/// `text` with each `{placeholder}` blanked: its name is syntax, not a word anybody translates.
[[nodiscard]] std::u32string withoutPlaceholders(std::u32string text) {
    for (std::size_t open = text.find(U'{'); open != std::u32string::npos; open = text.find(U'{', open + 1)) {
        const std::size_t close = text.find(U'}', open);
        if (close == std::u32string::npos) {
            break;
        }
        std::fill(text.begin() + static_cast<std::ptrdiff_t>(open), text.begin() + static_cast<std::ptrdiff_t>(close) + 1, U' ');
    }
    return text;
}

/// Whether `term` stands in `text` as a word: no letter or digit of the approved scripts touches either end.
[[nodiscard]] bool usesWord(const std::u32string& text, const std::u32string& term) {
    const auto joins = [](char32_t point) {
        return (point >= U'a' && point <= U'z') || (point >= U'0' && point <= U'9') || (point >= 0xC0 && point <= 0x24F && point != 0xD7 && point != 0xF7)
               || (point >= 0x400 && point <= 0x4FF) || (point >= 0x1E00 && point <= 0x1EFF);
    };
    for (std::size_t at = text.find(term); !term.empty() && at != std::u32string::npos; at = text.find(term, at + 1)) {
        const std::size_t end = at + term.size();
        if ((at == 0 || !joins(text[at - 1])) && (end == text.size() || !joins(text[end]))) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] std::string languageOf(const toml::Document& document) {
    const toml::Table* package = document.table("package");
    const toml::Value* locale  = package == nullptr ? nullptr : package->find("locale");
    const std::string  tag     = locale == nullptr ? std::string{} : locale->asString();
    return tag.substr(0, tag.find('-'));
}

}  // namespace

std::vector<cli::Diagnostic> checkTranslations(const TranslationInput& source, const TranslationInput& target, const TranslationInput& glossary) {
    std::vector<cli::Diagnostic> diagnostics;
    const std::string*           reading = &source.file;
    try {
        const toml::Document from = toml::parse(source.text);
        reading                   = &target.file;
        const toml::Document to   = toml::parse(target.text);
        reading                   = &glossary.file;
        const toml::Document terms = toml::parse(glossary.text);

        const std::vector<std::string> identical     = arrayOf(terms.table("identical"), "ids");
        const std::vector<std::string> sourceTerms   = arrayOf(terms.table("terms"), "source");
        const std::vector<std::string> approvedTerms = arrayOf(terms.table("terms"), "target");
        if (sourceTerms.size() != approvedTerms.size()) {
            diagnostics.push_back(diagnose(Code::SourceUnreadable, glossary.file, 0, 0, "[terms] source and target are not parallel"));
            return diagnostics;
        }

        reading                               = &source.file;
        const std::vector<Worded> sourceWords = wordsOf(from);
        reading                               = &target.file;
        const std::vector<Worded> targetWords = wordsOf(to);
        const bool                sameTongue  = languageOf(from) == languageOf(to);
        for (const Worded& translated : targetWords) {
            auto original = std::ranges::find(sourceWords, translated.id, &Worded::id);
            // A plural form the source language lacks was translated from its `other`.
            if (original == sourceWords.end() && translated.id.starts_with("messages:")) {
                original = std::ranges::find(sourceWords, translated.id.substr(0, translated.id.rfind('.')) + ".other", &Worded::id);
            }
            if (original == sourceWords.end()) {
                continue;
            }
            const std::u32string was = folded(original->text);
            const std::u32string now      = folded(translated.text);
            const std::u32string wasWords = withoutPlaceholders(was);
            const std::u32string nowWords = withoutPlaceholders(now);
            const bool           words =
                std::ranges::any_of(wasWords, [](char32_t point) { return (point >= U'a' && point <= U'z') || point >= 0xC0; });
            if (!sameTongue && words && original->text == translated.text && !std::ranges::any_of(identical, [&translated](const std::string& allowed) {
                    // A trailing `*` covers a family of ids, such as the names of components.
                    return allowed.ends_with('*') ? translated.id.starts_with(allowed.substr(0, allowed.size() - 1)) : translated.id == allowed;
                })) {
                diagnostics.push_back(diagnose(Code::UntranslatedString, target.file, 0, 0,
                                               std::format("'{}' is left as the source wrote it: \"{}\"", translated.id, translated.text)));
            }
            for (std::size_t index = 0; index < sourceTerms.size(); ++index) {
                if (usesWord(wasWords, folded(sourceTerms[index])) && !usesWord(nowWords, folded(approvedTerms[index]))) {
                    diagnostics.push_back(diagnose(Code::GlossaryTermMissing, target.file, 0, 0,
                                                   std::format("'{}' translates \"{}\" without the glossary's \"{}\": \"{}\"", translated.id,
                                                               sourceTerms[index], approvedTerms[index], translated.text)));
                }
            }
        }
    } catch (const std::exception& error) {
        diagnostics.push_back(diagnose(Code::SourceUnreadable, *reading, 0, 0, error.what()));
    }
    return diagnostics;
}

CheckResult checkScreen(std::string_view source, std::string file) {
    CheckResult result;

    // 1. Parse. Everything after this reads an AST, so a file that does not parse stops here rather
    //    than producing a second opinion about a screen nobody could read.
    ParseResult parsed = parse(source, file);
    if (!parsed.diagnostics.empty() || !parsed.screen.has_value()) {
        result.diagnostics = std::move(parsed.diagnostics);
        if (result.diagnostics.empty()) {
            result.diagnostics.push_back(diagnose(Code::SourceUnreadable, file, 0, 0, "the source produced no screen and no diagnostic"));
        }
        return result;
    }
    const ast::Screen& screen = *parsed.screen;

    // 2. Semantic analysis, against the governed theme table and no approved locale. `analyze()`
    //    runs the key checks unless a caller asks for `LocalePolicy::Skipped`, which is what the
    //    call below does - an empty package list on its own still means every key is absent. See the
    //    note recorded further down for what asking for that leaves uncovered.
    std::vector<std::string_view> themeTokens;
    themeTokens.reserve(ms::themeColors.size());
    for (const ms::ThemeColor& colour : ms::themeColors) {
        themeTokens.push_back(colour.token);
    }

    // The one caller that asks for the partial mode, and the reason the mode is a request rather
    // than something inferred from an empty package list: this file may belong to no recipe at all.
    const SemanticResult semantic = analyze(screen,
                                            file,
                                            {.themeTokens          = themeTokens,
                                             .textPackages         = {},
                                             .numericTemplateNames = {},
                                             .imageIds             = {},
                                             .locales              = LocalePolicy::Skipped,
                                             .resources            = ResourcePolicy::Skipped});
    if (!semantic.ok()) {
        result.diagnostics = semantic.diagnostics;
        return result;
    }

    // 3. Annotations. Before layout, as the compiler runs them: the shared conformance suite pins
    //    MEDUI-E070 on a screen with no `surface:`, which the solver cannot resolve at all.
    const SafetyResult safety = validateSafetyAnnotations(screen, file);
    if (!safety.ok()) {
        result.diagnostics = safety.diagnostics;
        return result;
    }

    // 4. Layout and goldens, when the file says what surface it is drawn for. A screen without one
    //    is not malformed - the compiler takes the surface from the recipe - so this is a gap in
    //    what can be checked here rather than a finding about the file.
    if (screen.surface.has_value()) {
        const LayoutResult layout = resolveLayout(screen, file, {.surfaceWidth = screen.surface->x, .surfaceHeight = screen.surface->y});
        if (!layout.ok()) {
            result.diagnostics = layout.diagnostics;
            return result;
        }
        result.layoutChecked = true;

        // MEDUI-E072: a verified node covered by a later one, which needs the resolved rectangles.
        if (const SafetyResult covered = checkCoveredNodes(layout, file); !covered.ok()) {
            result.diagnostics = covered.diagnostics;
            return result;
        }

        // Called for its own sake: it throws if the annotation gate was bypassed, and running it
        // here is what makes a golden that cannot be derived show up in a check rather than in a
        // compile three commits later.
        static_cast<void>(collectGoldens(layout));
    } else {
        note(result.diagnostics,
             file,
             layoutNotChecked,
             "this screen declares no `surface:`, so layout, overflow and golden bounds were not checked",
             "add `surface: <width>px, <height>px;` to check it here, or compile it through a recipe that declares one");
    }

    // 5. What a file on its own cannot answer. Reported every time, including on a screen that draws
    //    no text: "there was nothing to check" and "the check did not run" are different statements,
    //    and only the second one is true here.
    note(result.diagnostics,
         file,
         textNotChecked,
         "text keys, text budgets, text contrast and whether two state keys read alike were not checked: a single file names no approved "
         "locale, theme or minimum",
         "compile through a recipe with a [text] table to check keys against every approved locale and "
         "boxes against the widest translation");

    // The same statement for resource identifiers: a standalone file names no recipe, so there is no
    // baked image-package or numeric-template table to resolve an `img()` or `template:` against, and
    // MEDUI-E035 could not run. A clean result here is not evidence those references resolve.
    note(result.diagnostics,
         file,
         resourcesNotChecked,
         "img() and template: identifiers were not checked: a single file names no baked resources",
         "compile through a recipe that approves the image packages and declares the numeric templates "
         "this screen references");

    return result;
}

}  // namespace mdux::tools::medui
