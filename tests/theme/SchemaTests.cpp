// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/theme
// Role: Theme package schema, ThemeBinding selection and theme-switching scenarios (#398).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-030 Theme tokens and baked themes
// LLM: Governed theme schema and selection scenarios; read include/mdux/theme/Schema.cppm and ThemeBinding in
//      include/mdux/medui/Screen.cppm. An index outside the closed set must stay a refusal, never a default.

import std;
import speclab;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.theme.schema;
#include "../framework/SpecLabBridge.hpp"

namespace {

using speclab::core::Assertions;
namespace ms    = mdux::medui;
namespace theme = mdux::theme;

/// The governed palette as a theme: every token, at the bytes the render adapter would produce.
[[nodiscard]] theme::ThemePackage governedPalette(std::string id) {
    theme::ThemePackage package;
    package.header.id = std::move(id);
    for (const ms::ThemeColor& entry : ms::themeColors) {
        package.colors.push_back(theme::ThemeColorEntry{.token = std::string{entry.token}, .rgba8 = theme::toRgba8(entry.value)});
    }
    return package;
}

/// The same vocabulary with every colour changed, so a frame drawn in it cannot be mistaken for the
/// palette one.
[[nodiscard]] theme::ThemePackage inverted(std::string id) {
    theme::ThemePackage package = governedPalette(std::move(id));
    for (theme::ThemeColorEntry& entry : package.colors) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            entry.rgba8[channel] = static_cast<std::uint8_t>(255 - entry.rgba8[channel]);
        }
    }
    return package;
}

[[nodiscard]] mdux::evidence::Digest digestOf(const theme::ThemePackage& package) {
    const auto digest = package.canonicalSha256();
    Assertions::require(digest.has_value(), "a valid theme package has a digest");
    return *digest;
}

constexpr mdux::draw::DrawBudget budget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 8};

constexpr ms::PanelSpec                   panelSpec{.colorToken = "Theme.Colors.Alert"};
constexpr std::array<ms::CompiledNode, 1> nodes{
    ms::CompiledNode{.id = "bar", .bounds = {0, 0, 100, 20}, .payload = panelSpec}
};

/// A screen whose approval manifest names `approvals`, in order.
[[nodiscard]] ms::ScreenPackage screenWith(std::string_view id, std::span<const ms::ThemeApproval> approvals) {
    return ms::ScreenPackage{.id                    = id,
                             .schemaVersion         = mdux::evidence::kSchemaVersion,
                             .surfaceWidth          = 200,
                             .surfaceHeight         = 100,
                             .approvedTextPackages  = {},
                             .approvedImagePackages = {},
                             .nodes                 = nodes,
                             .budget                = budget,
                             .approvedThemes        = approvals};
}

struct Frame {
    std::array<mdux::draw::UiVertex, 512>  vertices{};
    std::array<mdux::draw::Index, 768>     indices{};
    std::array<mdux::draw::DrawCommand, 8> commands{};
};

/// The packed colour of the first vertex a frame recorded.
[[nodiscard]] std::uint32_t firstColour(const ms::ScreenPackage& screen, const ms::ThemeBinding& binding) {
    static Frame frame;
    auto         created = mdux::draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
    Assertions::require(created.has_value(), "the scratch satisfies the budget");
    mdux::draw::DrawList list     = std::move(*created);
    const auto           rendered = ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, binding);
    Assertions::require(rendered.has_value(), "the frame is recorded");
    Assertions::require(!list.vertices().empty(), "the panel recorded a rectangle");
    return list.vertices().front().color;
}

[[nodiscard]] std::uint32_t pack(std::array<std::uint8_t, 4> rgba) {
    // R8G8B8A8 in memory order, little-endian: R is the low byte.
    return static_cast<std::uint32_t>(rgba[0]) | (static_cast<std::uint32_t>(rgba[1]) << 8) | (static_cast<std::uint32_t>(rgba[2]) << 16)
           | (static_cast<std::uint32_t>(rgba[3]) << 24);
}

}  // namespace

const mdux::spec::Register themeRoundTrip{"A theme package round-trips through canonical JSON", "evidence-unit", [] {
                                              return speclab::Test("theme-schema-round-trip")
                                                  .Given("a theme package holding every governed colour token", [] {})
                                                  .When("it is serialized and parsed", [] {})
                                                  .Then("every colour survives and the two digest routes agree",
                                                        [] {
                                                            const theme::ThemePackage package = inverted("night");
                                                            const auto                written = package.write();
                                                            Assertions::require(written.has_value(), "write failed");
                                                            const auto parsed = theme::ThemePackage::parse(*written);
                                                            Assertions::require(parsed.has_value(), "parse failed");
                                                            mdux::spec::Checks checks;
                                                            checks.expect(parsed->colors == package.colors, "every colour survives");
                                                            checks.expect(parsed->header.id == "night", "the id survives");
                                                            checks.expect(parsed->write() == written, "the package re-serializes to the same bytes");
                                                            // The allocation-free digest the runtime takes must be the digest of the
                                                            // bytes the baker commits, or no screen could ever approve a baked theme.
                                                            checks.expect(package.canonicalSha256()
                                                                              == mdux::evidence::sha256(std::as_bytes(std::span{*written})),
                                                                          "canonicalSha256() equals the digest of write()");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};

const mdux::spec::Register themeRefusals{
    "A theme package that is not the whole governed vocabulary is refused",
    "evidence-unit",
    [] {
        return speclab::Test("theme-schema-refusals")
            .Given("themes that leave out, repeat, invent or reorder a token", [] {})
            .When("each is validated", [] {})
            .Then("each is refused with its own reason",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         errorOf = [](const theme::ThemePackage& package) -> std::optional<theme::SchemaError> {
                          const auto valid = package.validate();
                          return valid.has_value() ? std::nullopt : std::optional{valid.error()};
                      };

                      checks.expect(!errorOf(governedPalette("ok")).has_value(), "the full vocabulary is accepted");

                      theme::ThemePackage missing = governedPalette("missing");
                      missing.colors.pop_back();
                      checks.expect(errorOf(missing) == theme::SchemaError::MissingToken, "a missing token is refused, not completed");

                      theme::ThemePackage duplicate = governedPalette("duplicate");
                      duplicate.colors.push_back(duplicate.colors.front());
                      checks.expect(errorOf(duplicate) == theme::SchemaError::DuplicateToken, "a repeated token is refused");

                      theme::ThemePackage unknown = governedPalette("unknown");
                      unknown.colors.back().token = "Theme.Colors.NotInTheTable";
                      checks.expect(errorOf(unknown) == theme::SchemaError::UnknownToken, "an invented token is refused");

                      theme::ThemePackage reordered = governedPalette("reordered");
                      std::swap(reordered.colors[0], reordered.colors[1]);
                      checks.expect(errorOf(reordered) == theme::SchemaError::MalformedPackage, "a reordered list is not canonical");

                      theme::ThemePackage translucent = governedPalette("translucent");
                      translucent.colors[3].rgba8[3]  = 128;
                      checks.expect(errorOf(translucent) == theme::SchemaError::NonOpaqueColor, "a colour with an alpha other than 255 is refused");

                      checks.expect(errorOf(governedPalette("")) == theme::SchemaError::ReportRejected
                                        || errorOf(governedPalette("")) == theme::SchemaError::EmptyId,
                                    "an empty id is refused");
                      checks.expect(errorOf(governedPalette("Night Mode")) == theme::SchemaError::MalformedId, "an id that is not a slug is refused");

                      // And through the reader, which is where a hand-edited file arrives.
                      theme::ThemePackage extra = governedPalette("extra");
                      auto                text  = extra.write();
                      Assertions::require(text.has_value(), "write failed");
                      std::string edited = *text;
                      edited.replace(edited.find("\"kind\""), 0, "\"note\": \"x\",\n  ");
                      checks.expect(!theme::ThemePackage::parse(edited).has_value(), "an unrecognised member is refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lightIsTheGovernedPalette{"The reference theme is the governed palette, byte for byte", "evidence-unit", [] {
                                                         return speclab::Test("theme-reference-is-palette")
                                                             .Given("the governed colour table and a theme built from it", [] {})
                                                             .When("each token is resolved both ways", [] {})
                                                             .Then("they agree for every token, so selecting the reference theme changes nothing",
                                                                   [] {
                                                                       mdux::spec::Checks checks;
                                                                       const auto         light = governedPalette("light");
                                                                       for (const ms::ThemeColor& entry : ms::themeColors) {
                                                                           const auto bytes = light.find(entry.token);
                                                                           Assertions::require(bytes.has_value(), "the theme defines the token");
                                                                           const auto quantised = ms::quantise(entry.value);
                                                                           checks.expect(quantised.r == (*bytes)[0] && quantised.g == (*bytes)[1]
                                                                                             && quantised.b == (*bytes)[2] && quantised.a == (*bytes)[3],
                                                                                         std::format("{} quantises to the bytes the theme holds", entry.token));
                                                                       }
                                                                       checks.raise();
                                                                   })
                                                             .Execute();
                                                     }};

const mdux::spec::Register selectingATheme{"Selecting a theme changes the colour a node draws in", "evidence-unit", [] {
                                               return speclab::Test("theme-binding-selects")
                                                   .Given("a screen approving the palette and an inverted theme", [] {})
                                                   .When("each is selected by index", [] {})
                                                   .Then("the frame carries that theme's colour, and an unbound frame the palette's",
                                                         [] {
                                                             const std::array<theme::ThemePackage, 2> themes{governedPalette("light"), inverted("night")};
                                                             const std::array                         approvals{
                                                                 ms::ThemeApproval{.id = "light", .packageSha256 = digestOf(themes[0])},
                                                                 ms::ThemeApproval{.id = "night", .packageSha256 = digestOf(themes[1])}
                                                             };
                                                             const ms::ScreenPackage screen = screenWith("themed", approvals);
                                                             Assertions::require(screen.validate().has_value(), "the screen validates");

                                                             mdux::spec::Checks checks;
                                                             const auto         first  = ms::ThemeBinding::create(screen, themes, 0);
                                                             const auto         second = ms::ThemeBinding::create(screen, themes, 1);
                                                             Assertions::require(first.has_value() && second.has_value(), "both selections bind");

                                                             const auto alert = [&](const theme::ThemePackage& package) {
                                                                 return pack(*package.find("Theme.Colors.Alert"));
                                                             };
                                                             checks.expect(firstColour(screen, *first) == alert(themes[0]),
                                                                           "index 0 draws the first theme's colour");
                                                             checks.expect(firstColour(screen, *second) == alert(themes[1]),
                                                                           "index 1 draws the second theme's colour");
                                                             checks.expect(alert(themes[0]) != alert(themes[1]), "the two themes really differ at this token");
                                                             checks.expect(firstColour(screen, ms::ThemeBinding{}) == firstColour(screen, *first),
                                                                           "no selection and the reference theme draw alike");
                                                             checks.raise();
                                                         })
                                                   .Execute();
                                           }};

const mdux::spec::Register unknownThemeIndex{"A theme index outside the closed set is refused, never defaulted", "evidence-unit", [] {
                                                 return speclab::Test("theme-binding-unknown-index")
                                                     .Given("a screen approving two themes", [] {})
                                                     .When("a selection past the end of the set is made", [] {})
                                                     .Then("it is UnknownTheme, for every index from the size up",
                                                           [] {
                                                               const std::array<theme::ThemePackage, 2> themes{governedPalette("light"), inverted("night")};
                                                               const std::array                         approvals{
                                                                   ms::ThemeApproval{.id = "light", .packageSha256 = digestOf(themes[0])},
                                                                   ms::ThemeApproval{.id = "night", .packageSha256 = digestOf(themes[1])}
                                                               };
                                                               const ms::ScreenPackage screen = screenWith("themed", approvals);
                                                               mdux::spec::Checks      checks;
                                                               for (const std::uint32_t index : {2U, 3U, 255U, std::numeric_limits<std::uint32_t>::max()}) {
                                                                   const auto made = ms::ThemeBinding::create(screen, themes, index);
                                                                   checks.expect(!made.has_value() && made.error() == ms::ScreenError::UnknownTheme,
                                                                                 std::format("index {} is refused as UnknownTheme", index));
                                                               }
                                                               checks.raise();
                                                           })
                                                     .Execute();
                                             }};

const mdux::spec::Register mismatchedThemeDigest{
    "A theme package mismatched with the screen is refused",
    "evidence-unit",
    [] {
        return speclab::Test("theme-binding-mismatch")
            .Given("a screen that approved two themes by id and digest", [] {})
            .When("it is offered a changed package, a wrong set, or used by another screen", [] {})
            .Then("each is ThemeNotApproved",
                  [] {
                      const std::array<theme::ThemePackage, 2> themes{governedPalette("light"), inverted("night")};
                      const std::array                         approvals{
                          ms::ThemeApproval{.id = "light", .packageSha256 = digestOf(themes[0])},
                          ms::ThemeApproval{.id = "night", .packageSha256 = digestOf(themes[1])}
                      };
                      const ms::ScreenPackage screen = screenWith("themed", approvals);
                      mdux::spec::Checks      checks;
                      const auto              refused = [&](std::span<const theme::ThemePackage> offered) {
                          const auto made = ms::ThemeBinding::create(screen, offered, 0);
                          return !made.has_value() && made.error() == ms::ScreenError::ThemeNotApproved;
                      };

                      // One byte of one colour differs: still a valid theme, no longer this screen's.
                      std::array<theme::ThemePackage, 2> altered = themes;
                      altered[1].colors[3].rgba8[0]             ^= 1U;
                      checks.expect(refused(altered), "a valid package with one changed byte is not the approved one");

                      // Right content, wrong id.
                      std::array<theme::ThemePackage, 2> renamed = themes;
                      renamed[1].header.id                       = "day";
                      checks.expect(refused(renamed), "a package under another id is not the approved one");

                      // Right members, wrong order: the position is the selector.
                      const std::array<theme::ThemePackage, 2> swapped{themes[1], themes[0]};
                      checks.expect(refused(swapped), "the same themes in another order are not the approved set");

                      // A set larger than the binding can hold is refused, not written past the end.
                      std::vector<theme::ThemePackage> many(ms::maxApprovedThemes + 1, themes[0]);
                      std::vector<ms::ThemeApproval>   manyApprovals(many.size(), ms::ThemeApproval{.id = "light", .packageSha256 = digestOf(themes[0])});
                      const ms::ScreenPackage          oversized = screenWith("oversized", manyApprovals);
                      const auto                       tooMany   = ms::ThemeBinding::create(oversized, many, 0);
                      checks.expect(!tooMany.has_value() && tooMany.error() == ms::ScreenError::ThemeNotApproved,
                                    "more themes than the binding holds are refused");

                      // The whole set must be handed over, not the member being selected.
                      checks.expect(refused(std::span<const theme::ThemePackage>{themes}.first(1)), "a partial set is refused");
                      checks.expect(refused(std::span<const theme::ThemePackage>{}), "no set at all is refused");

                      // A binding made for this screen cannot colour another.
                      const auto bound = ms::ThemeBinding::create(screen, themes, 1);
                      Assertions::require(bound.has_value(), "the genuine set binds");
                      const std::array otherApprovals{
                          ms::ThemeApproval{.id = "light",       .packageSha256 = digestOf(themes[0])},
                          ms::ThemeApproval{.id = "night", .packageSha256 = mdux::evidence::Digest{7}}
                      };
                      const ms::ScreenPackage other = screenWith("other", otherApprovals);
                      static Frame            frame;
                      auto                    created = mdux::draw::DrawList::create(frame.vertices, frame.indices, frame.commands, budget);
                      Assertions::require(created.has_value(), "scratch");
                      mdux::draw::DrawList list     = std::move(*created);
                      const auto           rendered = ms::render(other, list, {}, {}, {}, {}, {}, {}, {}, *bound);
                      checks.expect(!rendered.has_value() && rendered.error() == ms::ScreenError::ThemeNotApproved,
                                    "a binding approved by one screen is refused by another");
                      checks.expect(list.vertices().empty(), "the refused frame left the list as it found it");

                      // Sharing the selected theme at its index is not enough: the whole approved set is
                      // part of what the binding proved.
                      const std::array siblingApprovals{
                          ms::ThemeApproval{            .id = "light", .packageSha256 = mdux::evidence::Digest{9}},
                          ms::ThemeApproval{.id = themes[1].header.id,       .packageSha256 = digestOf(themes[1])}
                      };
                      const ms::ScreenPackage sibling = screenWith("sibling", siblingApprovals);
                      checks.expect(!bound->approvedBy(sibling), "a screen that approves another set around the same theme refuses the binding");
                      checks.expect(bound->approvedBy(screen), "the screen it was made for still accepts it");

                      // The same digests under other ids are another manifest.
                      const std::array renamedApprovals{
                          ms::ThemeApproval{     .id = "light", .packageSha256 = digestOf(themes[0])},
                          ms::ThemeApproval{.id = "other-name", .packageSha256 = digestOf(themes[1])}
                      };
                      const ms::ScreenPackage renamedScreen = screenWith("renamed", renamedApprovals);
                      checks.expect(!bound->approvedBy(renamedScreen), "the same digests under other ids are refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register themeApprovalValidation{
    "A screen's theme manifest is validated",
    "evidence-unit",
    [] {
        return speclab::Test("theme-approval-validation")
            .Given("manifests that name no id, a malformed id, no digest, a repeat or too many themes", [] {})
            .When("the screen validates", [] {})
            .Then("each is refused with its own reason",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         errorFor = [](std::span<const ms::ThemeApproval> approvals) -> std::optional<ms::SchemaError> {
                          const auto valid = screenWith("themed", approvals).validate();
                          return valid.has_value() ? std::nullopt : std::optional{valid.error()};
                      };
                      const mdux::evidence::Digest digest{1};
                      const std::array             good{
                          ms::ThemeApproval{.id = "light", .packageSha256 = digest}
                      };
                      checks.expect(!errorFor(good).has_value(), "a well-formed manifest validates");
                      const std::array noId{
                          ms::ThemeApproval{.id = {}, .packageSha256 = digest}
                      };
                      checks.expect(errorFor(noId) == ms::SchemaError::EmptyApprovedThemeId, "an unnamed theme is refused");
                      const std::array badId{
                          ms::ThemeApproval{.id = "Night Mode", .packageSha256 = digest}
                      };
                      checks.expect(errorFor(badId) == ms::SchemaError::MalformedApprovedThemeId, "a non-slug id is refused");
                      const std::array noDigest{
                          ms::ThemeApproval{.id = "light", .packageSha256 = {}}
                      };
                      checks.expect(errorFor(noDigest) == ms::SchemaError::EmptyApprovedThemeDigest, "an unidentified theme is refused");
                      const std::array twice{
                          ms::ThemeApproval{.id = "light", .packageSha256 = digest},
                          ms::ThemeApproval{.id = "light", .packageSha256 = digest}
                      };
                      checks.expect(errorFor(twice) == ms::SchemaError::DuplicateApprovedTheme, "a repeated id is refused");
                      std::array<ms::ThemeApproval, ms::maxApprovedThemes + 1> many{};
                      for (std::size_t index = 0; index < many.size(); ++index) {
                          static constexpr std::array<std::string_view, 9> names{"a", "b", "c", "d", "e", "f", "g", "h", "i"};
                          many[index] = ms::ThemeApproval{.id = names[index], .packageSha256 = digest};
                      }
                      checks.expect(errorFor(many) == ms::SchemaError::TooManyApprovedThemes, "a selector past the bound is refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register lengthTokens{
    "The length token families resolve and refuse as the colour family does",
    "evidence-unit",
    [] {
        return speclab::Test("theme-length-tokens")
            .Given("the spacing, radius, stroke and typography vocabularies", [] {})
            .When("names are resolved", [] {})
            .Then("known names give their pixels and anything else is refused by kind",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(ms::resolveSpacingToken("Theme.Spacing.Medium") == 8, "Medium spacing is 8px");
                      checks.expect(ms::resolveRadiusToken("Theme.Radius.None") == 0, "no radius is 0px");
                      checks.expect(ms::resolveStrokeToken("Theme.Stroke.Thick") == 4, "Thick stroke is 4px");
                      // MEDUI-DEC-013's step names, in its order (#648): a name added, lost or moved changes what a screen means.
                      const auto steps = [](const auto& table, std::string_view prefix) {
                          std::string names;
                          for (const ms::ThemeLength& entry : table) {
                              names += std::format("{}={} ", entry.token.substr(prefix.size()), entry.pixels);
                          }
                          return names;
                      };
                      checks.expect(steps(ms::themeSpacing, ms::spacingTokenPrefix) == "None=0 XSmall=2 Small=4 Medium=8 Large=16 XLarge=32 ", "spacing steps");
                      checks.expect(steps(ms::themeRadius, ms::radiusTokenPrefix) == "None=0 Small=2 Medium=6 Large=12 ", "radius steps");
                      checks.expect(steps(ms::themeStroke, ms::strokeTokenPrefix) == "None=0 Thin=1 Medium=2 Thick=4 ", "stroke steps");
                      const auto unknown = ms::resolveSpacingToken("Theme.Spacing.Huge");
                      checks.expect(!unknown.has_value() && unknown.error() == ms::LengthTokenError::UnknownToken, "an unknown spacing name is UnknownToken");
                      const auto crossed = ms::resolveSpacingToken("Theme.Radius.Small");
                      checks.expect(!crossed.has_value() && crossed.error() == ms::LengthTokenError::NotThisFamily, "another family's name is NotThisFamily");
                      const auto bare = ms::resolveStrokeToken("Theme.Stroke.");
                      checks.expect(!bare.has_value(), "a bare prefix names nothing");
                      const ms::ThemeTypography* body = ms::findTypographyRole("Theme.Typography.Body");
                      checks.expect(body != nullptr && body->fontPackage == "dejavu-ui" && body->pixelSize == 16 && body->weight == ms::FontWeight::Regular,
                                    "the Body role names the committed font at its baked size");
                      checks.expect(ms::findTypographyRole("Theme.Typography.Huge") == nullptr, "an unknown role is absent");
                      // Every entry of every table is well-formed and carries its own family's prefix.
                      for (const auto& entry : ms::themeSpacing)
                          checks.expect(entry.token.starts_with(ms::spacingTokenPrefix) && entry.pixels >= 0,
                                        std::format("{} is a spacing entry", entry.token));
                      for (const auto& entry : ms::themeRadius)
                          checks.expect(entry.token.starts_with(ms::radiusTokenPrefix) && entry.pixels >= 0, std::format("{} is a radius entry", entry.token));
                      for (const auto& entry : ms::themeStroke)
                          checks.expect(entry.token.starts_with(ms::strokeTokenPrefix) && entry.pixels >= 0, std::format("{} is a stroke entry", entry.token));
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aThemeThatCannotShowAStateRefusesTheFrame{
    "A theme in which no mark can be told from a control's face refuses the state rather than hide it",
    "evidence-unit",
    [] {
        return speclab::Test("theme-state-not-legible")
            .Given("a theme whose every colour is the same grey, and a focused button", [] {})
            .When("the frame is recorded", [] {})
            .Then("it is StateNotLegible, because a mark nobody can see reads as Enabled",
                  [] {
                      theme::ThemePackage grey = governedPalette("grey");
                      for (theme::ThemeColorEntry& entry : grey.colors) {
                          entry.rgba8 = {128, 128, 128, 255};
                      }
                      const std::array themes{grey};
                      const std::array approvals{
                          ms::ThemeApproval{.id = "grey", .packageSha256 = digestOf(grey)}
                      };
                      constexpr ms::ButtonSpec buttonSpec{.labelKey = "K", .colorToken = "Theme.Colors.Neutral", .source = "go"};
                      constexpr std::array     faceNodes{
                          ms::CompiledNode{.id = "go", .bounds = {0, 0, 40, 20}, .payload = buttonSpec}
                      };
                      const ms::ScreenPackage screen{.id                    = "grey-screen",
                                                     .schemaVersion         = mdux::evidence::kSchemaVersion,
                                                     .surfaceWidth          = 100,
                                                     .surfaceHeight         = 40,
                                                     .approvedTextPackages  = {},
                                                     .approvedImagePackages = {},
                                                     .nodes                 = faceNodes,
                                                     .budget                = budget,
                                                     .approvedThemes        = approvals};
                      const auto              binding = ms::ThemeBinding::create(screen, themes, 0);
                      Assertions::require(binding.has_value(), "the theme binds");
                      const std::array slots{
                          ms::StateSlot{.nodeId = "go", .interaction = static_cast<std::uint8_t>(ms::InteractionState::Focused)}
                      };
                      const auto states = ms::StateBinding::create(screen, slots);
                      Assertions::require(states.has_value(), "the state binds");
                      static Frame frame;
                      auto         created = mdux::draw::DrawList::create(frame.vertices, frame.indices, frame.commands, screen.budget);
                      Assertions::require(created.has_value(), "scratch");
                      mdux::draw::DrawList list     = std::move(*created);
                      const auto           rendered = ms::render(screen, list, {}, {}, {}, {}, {}, {}, {}, *binding, *states);
                      mdux::spec::Checks   checks;
                      checks.expect(!rendered.has_value() && rendered.error() == ms::ScreenError::StateNotLegible, "an invisible mark refuses the frame");
                      checks.expect(list.vertices().empty(), "and leaves nothing recorded");
                      checks.raise();
                  })
            .Execute();
    }};
