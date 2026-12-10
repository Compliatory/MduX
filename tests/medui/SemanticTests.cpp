// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-08-16
//
// MduX — tests/medui
// Role: BDD scenarios for `.medui` semantic analysis (issue #193).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (host tools zone)
// Compliance: ADR-011 The deterministic `.medui` compile boundary
// LLM: Semantic analysis of .medui sources (#193) over the fixtures/ corpus. Assert on MEDUI-EXXX codes and positions;
//      a check that moves to another stage must keep its code, as docs/medui/grammar.json publishes it.

import std;
import speclab;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.parser;
import mdux.tools.medui.semantic;

#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;

namespace md  = mdux::tools::medui;
namespace cli = mdux::tools::cli;

[[nodiscard]] mdux::text::TextPackage package(std::string locale, std::initializer_list<std::string_view> keys) {
    mdux::text::TextPackage result;
    result.header.id   = std::format("semantic-fixture-{}", locale);
    result.atlasId     = "semantic-fixture-atlas";
    result.locale      = std::move(locale);
    result.sidecarPath = "runs.bin";
    for (std::string_view key : keys) {
        result.runs.push_back(mdux::text::TextRun{.id = std::string{key}, .byteOffset = 0, .byteLength = 0, .sha256 = {}});
    }
    return result;
}

[[nodiscard]] md::SemanticResult analyze(std::string_view source, std::span<const std::string_view> themes, std::span<const mdux::text::TextPackage> packages) {
    md::ParseResult parsed = md::parse(source, "semantic-test.medui");
    if (!parsed.screen || !parsed.diagnostics.empty()) {
        Assertions::fail("semantic test source did not parse");
    }
    // Resource-identifier resolution (MEDUI-E035) is off unless a scenario supplies lists via the
    // overload below: most scenarios exercise value forms and domains, not `img()`/`template:`
    // resolution, and would otherwise have to declare every reference.
    return md::analyze(*parsed.screen,
                       "semantic-test.medui",
                       md::SemanticInputs{.themeTokens = themes, .textPackages = packages, .resources = md::ResourcePolicy::Skipped});
}

[[nodiscard]] md::SemanticResult analyze(std::string_view                         source,
                                         std::span<const std::string_view>        themes,
                                         std::span<const mdux::text::TextPackage>  packages,
                                         std::span<const std::string_view>        templateNames,
                                         std::span<const std::string_view>        imageIds) {
    md::ParseResult parsed = md::parse(source, "semantic-test.medui");
    if (!parsed.screen || !parsed.diagnostics.empty()) {
        Assertions::fail("semantic test source did not parse");
    }
    return md::analyze(*parsed.screen,
                       "semantic-test.medui",
                       md::SemanticInputs{.themeTokens = themes, .textPackages = packages, .numericTemplateNames = templateNames, .imageIds = imageIds});
}

[[nodiscard]] const cli::Diagnostic* find(const md::SemanticResult& result, md::Code code) {
    const std::string_view wanted = md::id(code);
    const auto             found  = std::ranges::find_if(result.diagnostics, [wanted](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == wanted;
    });
    return found == result.diagnostics.end() ? nullptr : &*found;
}

[[nodiscard]] std::size_t count(const md::SemanticResult& result, md::Code code) {
    const std::string_view wanted = md::id(code);
    return static_cast<std::size_t>(std::ranges::count_if(result.diagnostics, [wanted](const cli::Diagnostic& diagnostic) {
        return diagnostic.code == wanted;
    }));
}

constexpr std::string_view validNested = R"(Screen Valid {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Row {
        id: header;
        height: 32px;
        background: Theme.Colors.Header;
        Label {
            id: title;
            width: Fill;
            height: 32px;
            text: t("STR-TITLE");
            color: Theme.Colors.Title;
        }
    }
})";

}  // namespace

const mdux::spec::Register semanticNamesResolve{"Semantic analysis accepts known names recursively without substituting the AST", "evidence-unit", [] {
                                                    return speclab::Test("medui-semantic-known-names")
                                                        .Given("a Row child whose theme tokens and text key exist in two locales", [] {})
                                                        .When("the unresolved parsed screen is analyzed", [] {})
                                                        .Then("the recursive semantic pass accepts it",
                                                              [] {
                                                                  const std::array<std::string_view, 2> themes{"Theme.Colors.Header", "Theme.Colors.Title"};
                                                                  const std::array<mdux::text::TextPackage, 2> packages{package("en-US", {"STR-TITLE"}),
                                                                                                                        package("fr-FR", {"STR-TITLE"})};
                                                                  const md::SemanticResult                     result = analyze(validNested, themes, packages);
                                                                  mdux::spec::Checks                           checks;
                                                                  checks.expect(result.ok(), "known recursive names produce no diagnostics");
                                                                  checks.raise();
                                                              })
                                                        .Execute();
                                                }};

const mdux::spec::Register semanticDictionaryAccumulates{
    "The closed component dictionary reports unknown components, fields, and missing fields",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-component-dictionary")
            .Given("one unknown component and one incomplete Label with a misspelled field", [] {})
            .When("both nodes are analyzed in one pass", [] {})
            .Then("all dictionary findings carry their source positions",
                  [] {
                      constexpr std::string_view                   source = R"(Screen Dictionary {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Mystery {
        id: unknown;
    }
    Label {
        id: title;
        width: 80px;
        height: 20px;
        text: t("STR-TITLE");
        colour: Theme.Colors.Title;
    }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-TITLE"})};
                      const md::SemanticResult                     result           = analyze(source, themes, packages);
                      const cli::Diagnostic*                       unknownComponent = find(result, md::Code::UnknownComponent);
                      const cli::Diagnostic*                       missingField     = find(result, md::Code::MissingRequiredField);
                      const cli::Diagnostic*                       unknownField     = find(result, md::Code::UnknownField);

                      mdux::spec::Checks checks;
                      checks.expect(result.diagnostics.size() == 3, "three independent findings accumulate");
                      checks.expect(unknownComponent != nullptr && unknownComponent->line == 3 && unknownComponent->column == 5,
                                    "the unknown component points at its name");
                      checks.expect(missingField != nullptr && missingField->line == 6 && missingField->column == 5,
                                    "the missing color points at its component");
                      checks.expect(unknownField != nullptr && unknownField->line == 11 && unknownField->column == 9, "the unknown field points at its name");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register semanticResolutionDistinguishesFailures{
    "Theme and text resolution distinguish global absence from a locale-specific gap",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-resolution-diagnostics")
            .Given("unknown theme/text names and a second key missing in two approved locales", [] {})
            .When("the screen is analyzed against three locale packages", [] {})
            .Then("E030, E031, and one E032 per missing locale are reported",
                  [] {
                      constexpr std::string_view                   source = R"(Screen Resolution {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Row {
        id: content;
        height: 40px;
        Label {
            id: unknown;
            width: 100px;
            height: 20px;
            text: t("STR-UNKNOWN");
            color: Theme.Colors.Unknown;
        }
        Label {
            id: partial;
            width: 100px;
            height: 20px;
            text: t("STR-PARTIAL");
            color: Theme.Colors.Title;
        }
    }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 3> packages{package("en-US", {"STR-PARTIAL"}), package("fr-FR", {}), package("de-DE", {})};
                      const md::SemanticResult                     result       = analyze(source, themes, packages);
                      const cli::Diagnostic*                       unknownKey   = find(result, md::Code::UnknownTextKey);
                      const cli::Diagnostic*                       unknownColor = find(result, md::Code::UnknownColorToken);

                      mdux::spec::Checks checks;
                      checks.expect(count(result, md::Code::UnknownTextKey) == 1, "a key absent everywhere produces one E031");
                      checks.expect(count(result, md::Code::TextKeyMissingForLocale) == 2, "a partially present key produces one E032 per missing locale");
                      checks.expect(count(result, md::Code::UnknownColorToken) == 1, "an absent theme token produces E030");
                      checks.expect(unknownKey != nullptr && unknownKey->line == 10 && unknownKey->column == 19, "E031 points at t(KEY)");
                      checks.expect(unknownColor != nullptr && unknownColor->line == 11 && unknownColor->column == 20, "E030 points at Theme.Colors.Token");
                      checks.expect(std::ranges::any_of(result.diagnostics,
                                                        [](const cli::Diagnostic& d) {
                                                            return d.code == md::id(md::Code::TextKeyMissingForLocale) && d.message.contains("fr-FR");
                                                        }),
                                    "a missing-locale message names fr-FR");
                      checks.expect(std::ranges::any_of(result.diagnostics,
                                                        [](const cli::Diagnostic& d) {
                                                            return d.code == md::id(md::Code::TextKeyMissingForLocale) && d.message.contains("de-DE");
                                                        }),
                                    "a missing-locale message names de-DE");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register semanticHardcodedTextPrecedence{"A literal in a text-bearing field is rejected as hardcoded text at its value", "evidence-unit", [] {
                                                               return speclab::Test("medui-semantic-hardcoded-text")
                                                                   .Given("a Label whose text is a literal string", [] {})
                                                                   .When("the text field is analyzed", [] {})
                                                                   .Then("E017 takes precedence over a generic value-shape finding",
                                                                         [] {
                                                                             constexpr std::string_view                   source = R"(Screen Literal {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Label {
        id: title;
        width: 100px;
        height: 20px;
        text: "Product Name";
        color: Theme.Colors.Title;
    }
})";
                                                                             const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                                                                             const std::array<mdux::text::TextPackage, 0> packages{};
                                                                             const md::SemanticResult result  = analyze(source, themes, packages);
                                                                             const cli::Diagnostic*   literal = find(result, md::Code::HardcodedString);
                                                                             mdux::spec::Checks       checks;
                                                                             checks.expect(result.diagnostics.size() == 1,
                                                                                           "only the specific hardcoded-text finding is emitted");
                                                                             checks.expect(literal != nullptr && literal->line == 7 && literal->column == 15,
                                                                                           "E017 points at the literal value");
                                                                             checks.raise();
                                                                         })
                                                                   .Execute();
                                                           }};

const mdux::spec::Register semanticFieldDomains{
    "Known fields reject syntactically valid values from the wrong semantic domain",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-field-domains")
            .Given("a Row and Label with three mismatched field value forms", [] {})
            .When("the field domains are analyzed", [] {})
            .Then("each mismatch is MEDUI-E033 at the value",
                  [] {
                      constexpr std::string_view                   source = R"(Screen Domains {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Row {
        id: content;
        height: 40px;
        spacing: Theme.Colors.Title;
        Label {
            id: t("STR-TITLE");
            width: "120px";
            height: 20px;
            text: t("STR-TITLE");
            color: Theme.Colors.Title;
        }
    }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-TITLE"})};
                      const md::SemanticResult                     result = analyze(source, themes, packages);
                      mdux::spec::Checks                           checks;
                      checks.expect(count(result, md::Code::FieldValueKind) == 3, "all three mismatches report E033");
                      checks.expect(result.diagnostics.size() == 3, "domain mismatches do not cascade into name diagnostics");
                      if (result.diagnostics.size() == 3) {
                          checks.expect(result.diagnostics[0].line == 6 && result.diagnostics[0].column == 18, "Row spacing points at Theme.Colors.Title");
                          checks.expect(result.diagnostics[1].line == 8 && result.diagnostics[1].column == 17, "Label id points at t(\"STR-TITLE\")");
                          checks.expect(result.diagnostics[2].line == 9 && result.diagnostics[2].column == 20, "Label width points at the string literal");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register malformedColorIsSemanticOnly{
    "A malformed colour path has one semantic-domain diagnostic and no syntax duplicate",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-malformed-color")
            .Given("a Label color written as Theme.Color.Title", [] {})
            .When("the source is parsed and analyzed", [] {})
            .Then("only MEDUI-E033 is emitted",
                  [] {
                      constexpr std::string_view                   source = R"(Screen ColorPath {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Label {
        id: title;
        width: 120px;
        height: 20px;
        text: t("STR-TITLE");
        color: Theme.Color.Title;
    }
})";
                      const std::array<std::string_view, 0>        themes{};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-TITLE"})};
                      const md::SemanticResult                     result = analyze(source, themes, packages);
                      mdux::spec::Checks                           checks;
                      checks.expect(result.diagnostics.size() == 1, "the syntax and semantic phases do not duplicate the finding");
                      checks.expect(count(result, md::Code::FieldValueKind) == 1, "the malformed path reports E033");
                      if (result.diagnostics.size() == 1) {
                          checks.expect(result.diagnostics[0].line == 8 && result.diagnostics[0].column == 16, "E033 points at Theme.Color.Title");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register semanticSpecialValueForms{"Image references, positive integer limits, and dotted named values retain distinct forms",
                                                     "evidence-unit",
                                                     [] {
                                                         return speclab::Test("medui-semantic-special-value-forms")
                                                             .Given("valid Image, TextInput, Clock, and CriticalButton fields", [] {})
                                                             .When("their component-specific domains are analyzed", [] {})
                                                             .Then("the forms are accepted without weakening another field",
                                                                   [] {
                                                                       constexpr std::string_view                   source = R"(Screen Forms {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Image { id: logo; width: 32px; height: 32px; source: img("LOGO"); }
    TextInput { id: input; width: 120px; height: 20px; source: "NAME"; max_length: 16; color: Theme.Colors.Title; charset: Charset.DigitsToA; }
    Clock { id: clock; width: 80px; height: 20px; format: TimeSeconds; }
    CriticalButton { id: stop; requirement: "REQ-1"; width: 80px; height: 24px; label: t("STR-STOP"); color: Theme.Colors.Title; on_press: TriggerHalt; }
})";
                                                                       const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                                                                       const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-STOP"})};
                                                                       const md::SemanticResult                     result = analyze(source, themes, packages);
                                                                       mdux::spec::Checks                           checks;
                                                                       checks.expect(result.ok(), "all declared value forms are accepted");
                                                                       checks.raise();
                                                                   })
                                                             .Execute();
                                                     }};

const mdux::spec::Register semanticUnknownResourceId{
    "An img() or template: that names no baked resource is MEDUI-E035 at the reference",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-unknown-resource-id")
            .Given("Image and NumericDisplay references, one resolvable and one not", [] {})
            .When("analysis runs with the declared resource lists", [] {})
            .Then("the unresolved identifiers report MEDUI-E035 and the resolvable ones do not",
                  [] {
                      mdux::spec::Checks checks;
                      constexpr std::string_view source = R"(Screen Resources {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Image { id: good; width: 32px; height: 32px; source: img("LOGO"); }
    Image { id: bad; width: 32px; height: 32px; source: img("MISSING"); }
    NumericDisplay { id: n1; width: 64px; height: 24px; requirement: "R"; template: "TPL-OK"; source: "S"; color: Theme.Colors.Title; }
    NumericDisplay { id: n2; width: 64px; height: 24px; requirement: "R"; template: "TPL-GONE"; source: "S"; color: Theme.Colors.Title; }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 0> packages{};
                      const std::array<std::string_view, 1>        templates{"TPL-OK"};
                      const std::array<std::string_view, 1>        images{"LOGO"};
                      const md::SemanticResult                     result = analyze(source, themes, packages, templates, images);

                      checks.expect(count(result, md::Code::UnknownResourceId) == 2, "the two unresolved references report E035");
                      const cli::Diagnostic* first = find(result, md::Code::UnknownResourceId);
                      checks.expect(first != nullptr && first->line == 4, "the first E035 points at the unresolved img() reference on line 4");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register semanticHardcodedTextList{"A literal inside a text-key list is reported as hardcoded text at that element", "evidence-unit", [] {
                                                         return speclab::Test("medui-semantic-hardcoded-text-list")
                                                             .Given("a StatusIndicator states list mixing a literal and a governed key", [] {})
                                                             .When("the list is analyzed element by element", [] {})
                                                             .Then("the literal reports MEDUI-E017 without hiding valid keys",
                                                                   [] {
                                                                       constexpr std::string_view                   source = R"(Screen States {
    layout: Vertical { spacing: 0px; padding: 0px; }
    StatusIndicator {
        id: state;
        width: 100px;
        height: 20px;
        requirement: "REQ-STATE";
        source: "STATE";
        states: ["Ready", t("STR-STOP")];
    }
})";
                                                                       const std::array<std::string_view, 0>        themes{};
                                                                       const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-STOP"})};
                                                                       const md::SemanticResult                     result = analyze(source, themes, packages);
                                                                       const cli::Diagnostic* literal = find(result, md::Code::HardcodedString);
                                                                       mdux::spec::Checks     checks;
                                                                       checks.expect(result.diagnostics.size() == 1, "only the literal is rejected");
                                                                       checks.expect(literal != nullptr && literal->line == 9 && literal->column == 18,
                                                                                     "E017 points at the literal list element");
                                                                       checks.raise();
                                                                   })
                                                             .Execute();
                                                     }};

const mdux::spec::Register theLocalePolicyIsAskedForNotInferred{
    "Skipping the locale check is a mode a caller selects, not a meaning of an empty set",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-locale-policy")
            .Given("a screen with a text key and no approved locale supplied", [] {})
            .When("it is analyzed under each policy", [] {})
            .Then("the default reports the key and only the explicit mode skips it",
                  [] {
                      const std::string_view                       source = R"(Screen Policy {
    layout: Vertical { spacing: 0px; padding: 0px; }
    surface: 200px, 100px;

    Label {
        id: title;
        width: 100px;
        height: 20px;
        text: t("STR-TITLE");
        color: Theme.Colors.Title;
    }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 0> none{};

                      mdux::spec::Checks checks;

                      // The default has to be the one that fails closed: an empty package span means
                      // an approved set containing no locale, so every key is absent from all of
                      // them. A caller who wanted the check skipped and forgot to say so gets a
                      // finding rather than a clean result.
                      // Parsed once and checked, rather than dereferenced twice on faith: a fixture
                      // that stopped parsing would crash here instead of failing, and the helper at
                      // the top of this file already guards exactly this.
                      const md::ParseResult parsed = md::parse(source, "policy.medui");
                      if (!parsed.screen || !parsed.diagnostics.empty()) {
                          Assertions::fail("the locale-policy source did not parse");
                      }

                      const md::SemanticResult required = md::analyze(*parsed.screen,
                                                                      "policy.medui",
                                                                      md::SemanticInputs{.themeTokens = themes, .textPackages = none});
                      checks.expect(count(required, md::Code::UnknownTextKey) == 1, "the default policy reports a key with no locale to resolve in");

                      const md::SemanticResult skipped = md::analyze(
                          *parsed.screen,
                          "policy.medui",
                          md::SemanticInputs{.themeTokens = themes, .textPackages = none, .locales = md::LocalePolicy::Skipped});
                      checks.expect(skipped.ok(), "and the explicit mode skips it");
                      checks.expect(count(skipped, md::Code::UnknownTextKey) == 0, "reporting no key findings at all");
                      checks.raise();
                  })
            .Execute();
    }};

// The two compile-time claims #261 rests on. Both are properties the dictionary and #219 already
// give this compiler; neither had a scenario naming the component the issue is about, and an
// unnamed property is one a later edit can take away without a test noticing.

const mdux::spec::Register navigationTargets{
    "A control may name the screen it leads to",
    "unit",
    [] {
        return speclab::Test("medui-semantic-navigation-target")
            .Given("a button with a screen reference", [] {})
            .When("the screen is analysed", [] {})
            .Then("the reference is not held to the bare action names",
                  [] {
                      constexpr std::string_view source = R"(Screen Home {
    layout: Vertical { spacing: 0px; padding: 0px; }
    Button { id: open; width: 80px; height: 24px; label: t("STR-STOP"); source: "NAV"; requirement: "REQ-1"; color: Theme.Colors.Title; navigate: screen("detail"); }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-STOP"})};
                      const md::SemanticResult                     result = analyze(source, themes, packages);
                      mdux::spec::Checks                           checks;
                      checks.expect(result.ok(), std::format("screen(\"detail\") is accepted (findings: {})", result.diagnostics.size()));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aCriticalButtonMustDeclareItsRequirement{
    "A CriticalButton with no requirement: is refused, and the same button with one is accepted",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-critical-button-needs-requirement")
            .Given("two CriticalButtons differing only in whether they declare a requirement", [] {})
            .When("the component dictionary is applied to each", [] {})
            .Then("the untraced one is MEDUI-E012 naming the field, and the traced one is accepted",
                  [] {
                      constexpr std::string_view untraced = R"(Screen Halt {
    layout: Vertical { spacing: 0px; padding: 0px; }
    CriticalButton { id: stop; width: 80px; height: 24px; label: t("STR-STOP"); color: Theme.Colors.Title; on_press: TriggerHalt; }
})";
                      constexpr std::string_view traced   = R"(Screen Halt {
    layout: Vertical { spacing: 0px; padding: 0px; }
    CriticalButton { id: stop; requirement: "REQ-1"; width: 80px; height: 24px; label: t("STR-STOP"); color: Theme.Colors.Title; on_press: TriggerHalt; }
})";

                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-STOP"})};

                      const md::SemanticResult missing = analyze(untraced, themes, packages);
                      const cli::Diagnostic*   found   = find(missing, md::Code::MissingRequiredField);
                      mdux::spec::Checks       checks;
                      checks.expect(!missing.ok(), "a critical control with nothing to trace it to is not a screen this compiler emits");
                      checks.expect(count(missing, md::Code::MissingRequiredField) == 1, "the omission is reported once");
                      checks.expect(found != nullptr && found->message.find("requirement") != std::string::npos,
                                    "and the diagnostic names the field rather than the component alone");

                      // The other half of the claim: nothing about a CriticalButton is refused in
                      // general, so the scenario cannot pass because the component stopped
                      // compiling for some unrelated reason.
                      checks.expect(analyze(traced, themes, packages).ok(), "the same button with a requirement compiles");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aPressActionMustBeOneTheContractCloses{
    "A CriticalButton's on_press must name a member of the closed system-event set",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-on-press-is-closed")
            .Given("a CriticalButton whose on_press is a well-formed name outside the set", [] {})
            .When("the closed-set membership check runs", [] {})
            .Then("it is MEDUI-E034 and not MEDUI-E033, and the members are named in the message",
                  [] {
                      // The distinction is the fix. E033 means the *kind* is wrong - `on_press: 42`
                      // - and sends an author to re-read the grammar; E034 means the kind is right
                      // and only the membership is wrong, which is a screen naming an action nothing
                      // implements. #17 says where that is otherwise discovered: on the press.
                      constexpr std::string_view                   source = R"(Screen Halt {
    layout: Vertical { spacing: 0px; padding: 0px; }
    CriticalButton { id: stop; requirement: "REQ-1"; width: 80px; height: 24px; label: t("STR-STOP"); color: Theme.Colors.Title; on_press: HaltNow; }
})";
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-STOP"})};
                      const md::SemanticResult                     result  = analyze(source, themes, packages);
                      const cli::Diagnostic*                       outside = find(result, md::Code::NamedValueOutsideSet);

                      mdux::spec::Checks checks;
                      checks.expect(result.diagnostics.size() == 1, "one finding, not a kind diagnostic as well");
                      checks.expect(count(result, md::Code::NamedValueOutsideSet) == 1, "the unimplemented action reports E034");
                      checks.expect(count(result, md::Code::FieldValueKind) == 0, "and not E033, which would send the author to the wrong fix");
                      checks.expect(outside != nullptr && outside->message.find("TriggerHalt") != std::string::npos,
                                    "the message lists the members, so the fix needs no second document");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Screen header strictness (#425, MEDUI-DEC-014 and -015)
// ---------------------------------------------------------------------------

namespace {

/// Every distinct code a source draws, in first-seen order, from the parser and then the analyzer.
[[nodiscard]] std::vector<std::string> headerCodes(std::string_view source) {
    std::vector<std::string> codes;
    const auto               note = [&codes](const std::string& code) {
        if (!std::ranges::contains(codes, code)) {
            codes.push_back(code);
        }
    };
    md::ParseResult parsed = md::parse(source, "header.medui");
    for (const auto& d : parsed.diagnostics) {
        note(d.code);
    }
    if (parsed.screen) {
        md::SemanticResult analysed = md::analyze(*parsed.screen, "header.medui", md::SemanticInputs{.locales = md::LocalePolicy::Skipped, .resources = md::ResourcePolicy::Skipped});
        for (const auto& d : analysed.diagnostics) {
            note(d.code);
        }
    }
    return codes;
}

}  // namespace

const mdux::spec::Register screenHeaderIsStrict{
    "The screen header refuses a repeated or missing entry and an unknown layout kind with the pinned codes",
    "evidence-unit",
    [] {
        return speclab::Test("medui-header-strictness")
            .Given("headers that write something twice, omit an entry, add one, or name another kind", [] {})
            .When("each is parsed and analysed", [] {})
            .Then("a repeat is MEDUI-E010, a missing entry E012, an extra entry E013, an unknown kind E034, and a sound header draws none",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         screen = [](std::string_view header) { return std::format("Screen S {{ {} }}", header); };
                      const auto         only   = [&](std::string_view header, std::string_view code) {
                          const auto codes = headerCodes(screen(header));
                          checks.expect(codes.size() == 1 && codes.front() == code, std::format("'{}' draws exactly {} (saw {} code(s))", header, code, codes.size()));
                      };
                      const auto sound = headerCodes(screen("layout: Vertical { spacing: 0px; padding: 0px; } surface: 100px, 100px;"));
                      checks.expect(sound.empty(), "a sound header draws no code");
                      const auto either = headerCodes(screen("surface: 100px, 100px; layout: Vertical { padding: 0px; spacing: 0px; }"));
                      checks.expect(either.empty(), "layout and surface in either order, entries in either order");
                      only("layout: Vertical { spacing: 0px; padding: 0px; } layout: Vertical { spacing: 0px; padding: 0px; }", "MEDUI-E010");
                      only("layout: Vertical { spacing: 0px; spacing: 1px; padding: 0px; }", "MEDUI-E010");
                      only("layout: Vertical { spacing: 0px; padding: 0px; } surface: 10px, 10px; surface: 20px, 20px;", "MEDUI-E010");
                      only("layout: Vertical { padding: 0px; }", "MEDUI-E012");
                      only("layout: Vertical { spacing: 0px; }", "MEDUI-E012");
                      only("layout: Vertical { spacing: 0px; padding: 0px; margin: 0px; }", "MEDUI-E013");
                      only("layout: Diagonal { spacing: 0px; padding: 0px; }", "MEDUI-E034");
                      const auto sourceWith = [](std::string_view id) {
                          return std::format("Screen S {{ layout: Vertical {{ spacing: 0px; padding: 0px; }} Label {{ id: {}; width: 1px; height: 1px; text: t(\"K\"); color: Theme.Colors.C; }} }}", id);
                      };
                      checks.expect(std::ranges::contains(headerCodes(sourceWith("a.b")), std::string{"MEDUI-E033"}), "a dot is not in the identifier alphabet: MEDUI-E033");
                      for (const std::string_view id : {"1a", "12-3", "a1", "_x", "a-b"}) {
                          checks.expect(!std::ranges::contains(headerCodes(sourceWith(id)), std::string{"MEDUI-E010"}) && !std::ranges::contains(headerCodes(sourceWith(id)), std::string{"MEDUI-E033"}),
                                        std::format("'{}' is an identifier: the contract has no leading-digit rule", id));
                      }
                      const auto repeatedField = headerCodes("Screen S { layout: Vertical { spacing: 0px; padding: 0px; } Label { id: a; id: b; width: 1px; height: 1px; text: t(\"K\"); color: Theme.Colors.C; } }");
                      checks.expect(std::ranges::contains(repeatedField, std::string{"MEDUI-E010"}), "a field written twice in one component is MEDUI-E010");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register invalidInputIsADiagnosticNotAnInternalError{
    "A blank string and a state-colour count mismatch are diagnostics at the value, not internal errors",
    "evidence-unit",
    [] {
        return speclab::Test("medui-no-internal-error")
            .Given("a blank requirement, a blank source, and a StatusIndicator whose colors and states differ in count", [] {})
            .When("each is parsed and analysed", [] {})
            .Then("MEDUI-E033 and MEDUI-E036 are reported with a position, by the analyzer",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         button = [](std::string_view extra) {
                          return std::format("Screen S {{ layout: Vertical {{ spacing: 0px; padding: 0px; }} Button {{ id: b; width: 9px; height: 9px; label: t(\"K\"); color: Theme.Colors.C; {} }} }}", extra);
                      };
                      for (const std::string_view extra : {"source: \"\";", "source: \"  \\t\";", "requirement: \"\";"}) {
                          checks.expect(std::ranges::contains(headerCodes(button(extra)), std::string{"MEDUI-E033"}), std::format("'{}' is MEDUI-E033", extra));
                      }
                      const auto status = [](std::string_view colors) {
                          return std::format("Screen S {{ layout: Vertical {{ spacing: 0px; padding: 0px; }} StatusIndicator {{ id: s; width: 9px; height: 9px; requirement: \"R\"; source: \"S\"; states: [t(\"A\"), t(\"B\")]; colors: {}; }} }}", colors);
                      };
                      checks.expect(std::ranges::contains(headerCodes(status("[Theme.Colors.C]")), std::string{"MEDUI-E036"}), "one colour for two states is MEDUI-E036");
                      checks.expect(!std::ranges::contains(headerCodes(status("[Theme.Colors.C, Theme.Colors.D]")), std::string{"MEDUI-E036"}), "a colour per state is accepted");
                      checks.raise();
                  })
            .Execute();
    }};

// ---------------------------------------------------------------------------
// Value ranges, annotated Row and charset resolution (#435, MEDUI-DEC-015 and -018)
// ---------------------------------------------------------------------------

namespace {

/// The (line, column) of every MEDUI-E033 a source draws, locales and resources not asked for.
[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> rangePositions(std::string_view source) {
    std::vector<std::pair<std::size_t, std::size_t>> found;
    const md::ParseResult                            parsed = md::parse(source, "range.medui");
    if (parsed.screen) {
        const md::SemanticResult analysed =
            md::analyze(*parsed.screen, "range.medui", md::SemanticInputs{.locales = md::LocalePolicy::Skipped, .resources = md::ResourcePolicy::Skipped});
        for (const auto& d : analysed.diagnostics) {
            if (d.code == "MEDUI-E033") {
                found.emplace_back(d.line, d.column);
            }
        }
    }
    return found;
}

}  // namespace

const mdux::spec::Register writtenIntegersHaveARange{
    "A written integer outside 1 to 65535 (0 to 65535 for spacing, padding and coordinates) is MEDUI-E033 at that value",
    "evidence-unit",
    [] {
        return speclab::Test("medui-numeric-ranges")
            .Given("sizes, spacing, padding, coordinates, surface dimensions and max_length at and past their bounds", [] {})
            .When("each is analysed before any layout arithmetic", [] {})
            .Then("only the out-of-range one is reported, at the offending coordinate",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         screen = [](std::string_view header, std::string_view fields) {
                          return std::format("Screen S {{\n    layout: Vertical {{ {} }}\n    VulkanViewport {{ id: v; stream_source: \"S\"; {} }}\n}}", header, fields);
                      };
                      const std::string_view ok = "spacing: 0px; padding: 0px;";
                      const auto expectNone = [&](std::string source, std::string_view what) { checks.expect(rangePositions(source).empty(), std::format("{} is in range", what)); };
                      // The expected position is where `needle` first occurs, plus `offset` columns: the value, not the field name.
                      const auto expectAt = [&](std::string source, std::string_view needle, std::size_t offset, std::string_view what) {
                          const std::size_t at = source.find(needle);
                          checks.expect(at != std::string::npos, std::format("{}: the needle is in the source", what));
                          if (at == std::string::npos) {
                              return;
                          }
                          const std::size_t line      = static_cast<std::size_t>(std::ranges::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(at), '\n')) + 1;
                          const std::size_t lineStart = source.rfind('\n', at) == std::string::npos ? 0 : source.rfind('\n', at) + 1;
                          const std::size_t column    = at - lineStart + 1 + offset;
                          const auto        positions = rangePositions(source);
                          checks.expect(positions.size() == 1 && positions.front() == std::pair{line, column},
                                        std::format("{} is one MEDUI-E033 at {}:{} (saw {})", what, line, column, positions.size()));
                      };
                      expectNone(screen(ok, "width: 65535px; height: 1px;"), "65535px by 1px");
                      expectNone(screen(ok, "width: 1px; height: 1px; position: 0px, 65535px;"), "a position at 0 and 65535");
                      expectNone(screen("spacing: 65535px; padding: 65535px;", "width: 1px; height: 1px;"), "spacing and padding at 65535");
                      expectAt(screen(ok, "width: 65536px; height: 1px;"), "width: 65536px", 7, "width 65536");
                      expectAt(screen(ok, "width: 1px; height: 0px;"), "height: 0px", 8, "height 0");
                      expectAt(screen(ok, "width: 0px; height: 1px;"), "width: 0px", 7, "width 0");
                      expectAt(screen(ok, "width: 1px; height: 1px; position: 0px, 65536px;"), "65536px", 0, "a y coordinate of 65536");
                      expectAt(screen(ok, "width: 1px; height: 1px; position: 65536px, 0px;"), "65536px", 0, "an x coordinate of 65536");
                      expectAt(screen("spacing: 65536px; padding: 0px;", "width: 1px; height: 1px;"), "spacing: 65536px", 9, "layout spacing 65536");
                      expectAt(screen("spacing: Fill; padding: 0px;", "width: 1px; height: 1px;"), "spacing: Fill", 9, "layout spacing Fill");
                      expectAt(screen("spacing: 0px; padding: 65536px;", "width: 1px; height: 1px;"), "padding: 65536px", 9, "layout padding 65536");
                      expectNone("Screen S { layout: Vertical { spacing: 0px; padding: 0px; } surface: 65535px, 1px; }", "a surface of 65535 by 1");
                      expectAt("Screen S {\n layout: Vertical { spacing: 0px; padding: 0px; }\n surface: 0px, 600px;\n}", "surface: 0px", 9, "a zero surface width");
                      expectAt("Screen S {\n layout: Vertical { spacing: 0px; padding: 0px; }\n surface: 800px, 65536px;\n}", "65536px", 0, "a surface height of 65536");
                      const auto input = [](std::string_view length) {
                          return std::format("Screen S {{\n layout: Vertical {{ spacing: 0px; padding: 0px; }}\n TextInput {{ id: n; width: 9px; height: 9px; source: \"N\"; max_length: {}; color: Theme.Colors.C; }}\n}}", length);
                      };
                      expectNone(input("65535"), "max_length 65535");
                      checks.expect(rangePositions(input("65536")).size() == 1, "max_length 65536 is MEDUI-E033");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register annotatedRowIsRefused{
    "@safety_critical on a Row is MEDUI-E037 at the annotation, and on any other component it is not",
    "evidence-unit",
    [] {
        return speclab::Test("medui-annotated-row")
            .Given("a Row and a Column, each carrying @safety_critical", [] {})
            .When("they are analysed", [] {})
            .Then("the Row alone draws MEDUI-E037, at the '@'",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         analysed = [](std::string_view node) {
                          const md::ParseResult parsed = md::parse(std::format("Screen S {{\n layout: Vertical {{ spacing: 0px; padding: 0px; }}\n{}\n}}", node), "row.medui");
                          return parsed.screen ? md::analyze(*parsed.screen, "row.medui", md::SemanticInputs{.locales = md::LocalePolicy::Skipped, .resources = md::ResourcePolicy::Skipped})
                                               : md::SemanticResult{};
                      };
                      const md::SemanticResult row = analysed(" @safety_critical Row { id: r; height: 9px; }");
                      const cli::Diagnostic*   hit = find(row, md::Code::AnnotationNotAllowed);
                      checks.expect(hit != nullptr && hit->line == 3 && hit->column == 2, "the Row draws MEDUI-E037 at 3:2");
                      checks.expect(find(analysed(" Row { id: r; height: 9px; }"), md::Code::AnnotationNotAllowed) == nullptr, "an unannotated Row draws none");
                      checks.expect(find(analysed(" @safety_critical Column { id: c; width: 9px; height: 9px; }"), md::Code::AnnotationNotAllowed) == nullptr,
                                    "a Column may be annotated");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register charsetResolvesAgainstDeclaredSets{
    "A TextInput charset resolves against the declared character sets, and an omitted one is not checked",
    "evidence-unit",
    [] {
        return speclab::Test("medui-charset-resolution")
            .Given("a TextInput naming a charset, with the declared sets given, empty, or not asked for", [] {})
            .When("the screen is analysed", [] {})
            .Then("an undeclared name is MEDUI-E035 at the value; a declared one, no name, or a skipped check is not",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         source = [](std::string_view charset) {
                          return std::format("Screen S {{\n layout: Vertical {{ spacing: 0px; padding: 0px; }}\n TextInput {{ id: n; width: 9px; height: 9px; source: \"N\"; max_length: 4; {} color: Theme.Colors.C; }}\n}}", charset);
                      };
                      const std::array<std::string_view, 1> themes{"Theme.Colors.C"};
                      const std::array<std::string_view, 1> declared{"PATIENT-ID"};
                      const auto run = [&](std::string_view charset, std::span<const std::string_view> sets, md::ResourcePolicy policy) {
                          const md::ParseResult parsed = md::parse(source(charset), "charset.medui");
                          return md::analyze(*parsed.screen, "charset.medui", md::SemanticInputs{.themeTokens = themes, .charsets = sets, .locales = md::LocalePolicy::Skipped, .resources = policy});
                      };
                      const md::SemanticResult unknown = run("charset: ZzCharset;", declared, md::ResourcePolicy::Required);
                      const cli::Diagnostic*   hit     = find(unknown, md::Code::UnknownResourceId);
                      checks.expect(hit != nullptr && hit->line == 3 && hit->column == 83, std::format("an undeclared charset is MEDUI-E035 at its value (saw {}:{})", hit ? hit->line : 0, hit ? hit->column : 0));
                      checks.expect(run("charset: PATIENT-ID;", declared, md::ResourcePolicy::Required).ok(), "a declared charset resolves");
                      checks.expect(run("", {}, md::ResourcePolicy::Required).ok(), "an omitted charset leaves the set to the implementation");
                      checks.expect(find(run("charset: ZzCharset;", {}, md::ResourcePolicy::Required), md::Code::UnknownResourceId) != nullptr, "no declared sets means none resolves");
                      checks.expect(run("charset: ZzCharset;", {}, md::ResourcePolicy::Skipped).ok(), "a caller with no recipe asks for the check to be skipped");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register paragraphAndDividerDomains{
    "Paragraph and Divider take closed sets, and a safety-critical Paragraph may not declare Ellipsis (#447)",
    "evidence-unit",
    [] {
        return speclab::Test("medui-semantic-paragraph-divider")
            .Given("a valid pair, a critical Paragraph under Ellipsis, and members outside the sets", [] {})
            .When("each is analyzed", [] {})
            .Then("the first is accepted, the second is MDUX-X003 and the others are MEDUI-E034",
                  [] {
                      mdux::spec::Checks                           checks;
                      const std::array<std::string_view, 1>        themes{"Theme.Colors.Title"};
                      const std::array<mdux::text::TextPackage, 1> packages{package("en-US", {"STR-BODY"})};
                      const auto screenWith = [](std::string_view annotation, std::string_view overflow, std::string_view orientation) {
                          return std::format("Screen P {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n"
                                             "    {} Paragraph {{ id: body; width: 100px; height: 40px; text: t(\"STR-BODY\"); "
                                             "color: Theme.Colors.Title; max_lines: 2; overflow: {}; requirement: \"SRS-1\"; }}\n"
                                             "    Divider {{ id: rule; width: 100px; height: 2px; color: Theme.Colors.Title; orientation: {}; }}\n}}\n",
                                             annotation,
                                             overflow,
                                             orientation);
                      };
                      const auto run = [&](std::string_view annotation, std::string_view overflow, std::string_view orientation) {
                          return analyze(screenWith(annotation, overflow, orientation), themes, packages);
                      };

                      checks.expect(run("", "Ellipsis", "Vertical").ok(), "a non-critical Ellipsis is accepted");
                      checks.expect(run("@safety_critical(cv_check: [ColorHash])", "Refuse", "Horizontal").ok(), "a critical Refuse is accepted");
                      checks.expect(count(run("@safety_critical(cv_check: [ColorHash])", "Ellipsis", "Horizontal"), md::Code::TextTruncationRefused) == 1,
                                    "a critical Ellipsis is MDUX-X003");
                      checks.expect(count(run("", "Clip", "Horizontal"), md::Code::NamedValueOutsideSet) == 1, "an unknown policy is MEDUI-E034");
                      checks.expect(count(run("", "Refuse", "Diagonal"), md::Code::NamedValueOutsideSet) == 1, "an unknown axis is MEDUI-E034");
                      checks.raise();
                  })
            .Execute();
    }};
