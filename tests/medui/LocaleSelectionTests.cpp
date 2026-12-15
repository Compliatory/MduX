// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/medui
// Role: BDD scenarios for runtime locale selection over a screen's approved set (#557): what a set may hold, what a
//       selection may name, and what a frame, a gesture and a key do when the locale they were begun in is not the one
//       stated now.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-091 Runtime locale selection over the screen's approved set
// Compliance: ADR-056 Right-to-left layout as a second compiled arrangement
// LLM: every refusal here is a safety one: a set that is not the whole approved set, in order, with one font, or a
//      selection past it, must give no words at all. Nothing falls back to another locale.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.font.schema;
import mdux.medui.input;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;
using speclab::core::Assertions;

constexpr mdux::draw::DrawBudget budget{.maxVertices = 512, .maxIndices = 768, .maxCommands = 16};

[[nodiscard]] mdux::font::FontPackage fixtureFont(std::string_view id = "locale-ui") {
    mdux::font::FontPackage font;
    font.id                     = std::string{id};
    font.unitsPerEm             = 1000;
    font.pixelSize              = 10;
    font.locales                = {"en-US"};
    font.atlas.path             = "atlas.bin";
    font.atlas.width            = 8;
    font.atlas.height           = 8;
    font.atlas.byteLength       = 64;
    font.atlas.sha256           = std::string(64, 'a');
    font.atlas.occupancyPercent = 25;
    font.glyphs                 = {{.codePoint       = U'A',
                                    .glyphIndex      = 4,
                                    .advanceWidth    = 700,
                                    .leftSideBearing = 0,
                                    .x               = 0,
                                    .y               = 0,
                                    .width           = 4,
                                    .height          = 6,
                                    .bitmapOriginX   = 0,
                                    .bitmapOriginY   = 6}};
    font.restrictedCharset      = {{.first = U'A', .last = U'A'}};
    return font;
}

/// `count` v1 records, little-endian, each placing the one glyph a little further along, as
/// `mdux::text::draw::decodeRecord()` reads them. A member with more of them draws more rectangles.
[[nodiscard]] std::vector<std::byte> recordsOf(std::int16_t count) {
    std::vector<std::byte> out;
    const auto             emit = [&out](std::uint16_t value) {
        out.push_back(static_cast<std::byte>(value & 0xFFu));
        out.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
    };
    for (std::int16_t i = 0; i < count; ++i) {
        emit(0);
        emit(std::bit_cast<std::uint16_t>(static_cast<std::int16_t>(i * 8)));
        emit(0);
    }
    return out;
}

/// One locale's package: the same key and the same font in each, a different place for the glyph, so that two
/// members are told apart by the frame they draw.
struct Member {
    std::string             locale;
    std::string             direction;
    std::vector<std::byte>  records;
    mdux::text::TextPackage package;
    std::string             json;
    ms::TextPackageApproval approval;

    Member(std::string_view tag, std::string_view dir, std::int16_t glyphs, std::string_view atlas = "locale-ui") : locale{tag}, direction{dir}, records{recordsOf(glyphs)} {
        package.header.id         = "locale-text-" + locale;
        package.header.kind       = std::string{mdux::text::packageKind};
        package.atlasId           = std::string{atlas};
        package.locale            = locale;
        if (direction == "rtl") {
            package.direction = direction;
        }
        package.sidecarPath       = "runs.bin";
        package.sidecarByteLength = records.size();
        package.sidecarSha256     = mdux::evidence::sha256(records);
        package.runs.push_back(mdux::text::TextRun{.id = "STR-A", .byteOffset = 0, .byteLength = records.size(), .sha256 = mdux::evidence::sha256(records)});
        const auto written = package.write();
        Assertions::require(written.has_value(), "the fixture serializes");
        json     = *written;
        approval = {.locale = package.locale, .packageId = package.header.id, .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{json}))};
    }
};

constexpr ms::LabelSpec                   label{.textKey = "STR-A", .colorToken = "Theme.Colors.Title"};
constexpr std::array<ms::CompiledNode, 1> nodes{ms::CompiledNode{.id = "title", .bounds = {20, 30, 100, 40}, .payload = label}};

[[nodiscard]] ms::ScreenPackage screenOf(std::string_view id, std::span<const ms::TextPackageApproval> approvals) {
    return {.id                   = id,
            .schemaVersion        = mdux::evidence::kSchemaVersion,
            .surfaceWidth         = 200,
            .surfaceHeight        = 100,
            .approvedTextPackages = approvals,
            .nodes                = nodes,
            .budget               = budget};
}

/// The four locales a committed screen approves, in its order, over one font.
struct Four {
    mdux::font::FontPackage   font{fixtureFont()};
    std::array<Member, 4>     members{Member{"en-US", "ltr", 1}, Member{"fr-FR", "ltr", 2}, Member{"vi-VN", "ltr", 3}, Member{"ru-RU", "ltr", 4}};
    std::array<ms::TextPackageApproval, 4> approvals{members[0].approval, members[1].approval, members[2].approval, members[3].approval};
    ms::ScreenPackage         screen{screenOf("set", approvals)};

    [[nodiscard]] std::array<ms::LocalePackages, 4> packages() const {
        std::array<ms::LocalePackages, 4> out{};
        for (std::size_t i = 0; i < 4; ++i) {
            out[i] = {.font = &font, .text = &members[i].package, .packageJson = std::as_bytes(std::span{members[i].json}), .runs = members[i].records, .roleFonts = {}};
        }
        return out;
    }
    [[nodiscard]] ms::TextBinding bound(std::size_t index) const {
        const auto made = ms::TextBinding::create(screen, font, members[index].package, std::as_bytes(std::span{members[index].json}), members[index].records);
        Assertions::require(made.has_value(), "the fixture binds: {}", made.has_value() ? "" : ms::describe(made.error()));
        return *made;
    }
};

template <class Result>
[[nodiscard]] std::optional<ms::ScreenError> errorOf(const Result& result) {
    return result.has_value() ? std::optional<ms::ScreenError>{} : std::optional{result.error()};
}

struct Scratch {
    std::array<mdux::draw::UiVertex, 512>   vertices{};
    std::array<mdux::draw::Index, 768>      indices{};
    std::array<mdux::draw::DrawCommand, 16> commands{};
    [[nodiscard]] mdux::draw::DrawList      list() {
        auto created = mdux::draw::DrawList::create(vertices, indices, commands, budget);
        Assertions::require(created.has_value(), "the scratch satisfies the budget");
        return std::move(*created);
    }
};

template <class Body>
[[nodiscard]] auto scenario(std::string_view name, std::string_view given, std::string_view when, std::string_view then, Body body) {
    return speclab::Test(std::string{name}).Given(std::string{given}, [] {}).When(std::string{when}, [] {}).Then(std::string{then}, [body] {
        mdux::spec::Checks checks;
        body(checks);
        checks.raise();
    }).Execute();
}

const mdux::spec::Register aSetIsProvedAsAWhole{
    "A locale set is the screen's whole approved set, in its order, over one font",
    "evidence-unit",
    [] {
        return scenario("medui-locale-set", "a screen approving four locales", "a set is offered to create()", "only the whole set in order is joined", [](mdux::spec::Checks& checks) {
            const Four four;
            const auto joined = ms::LocaleBinding::create(four.screen, four.packages(), 0);
            checks.expect(joined.has_value(), "the four packages, in order, join");
            if (joined.has_value()) {
                checks.expect(joined->bound() && joined->count() == 4 && joined->selected() == 0 && joined->locale() == "en-US", "the first is selected");
            }

            const auto packages = four.packages();
            checks.expect(errorOf(ms::LocaleBinding::create(four.screen, std::span{packages}.first(3), 0)) == ms::ScreenError::LocaleSetMismatch, "a member missing");
            std::array<ms::LocalePackages, 4> swapped = packages;
            std::swap(swapped[1], swapped[2]);
            checks.expect(errorOf(ms::LocaleBinding::create(four.screen, swapped, 0)) == ms::ScreenError::LocaleSetMismatch, "two members swapped");
            checks.expect(errorOf(ms::LocaleBinding::create(four.screen, std::span<const ms::LocalePackages>{}, 0)) == ms::ScreenError::LocaleSetMismatch, "an empty set");
            std::array<ms::LocalePackages, 4> gone = packages;
            gone[2].text                           = nullptr;
            checks.expect(errorOf(ms::LocaleBinding::create(four.screen, gone, 0)) == ms::ScreenError::LocalePackageMissing, "a null package");
            checks.expect(errorOf(ms::LocaleBinding::create(four.screen, packages, 4)) == ms::ScreenError::UnknownLocale, "a start outside the set");

            // A member whose package is not the one the screen approved is refused by the package's own proof.
            Member forged{"vi-VN", "ltr", 7};
            forged.package.header.id = four.members[2].package.header.id;
            std::array<ms::LocalePackages, 4> substituted = packages;
            substituted[2].text                           = &forged.package;
            substituted[2].packageJson                    = std::as_bytes(std::span{forged.json});
            substituted[2].runs                           = forged.records;
            checks.expect(errorOf(ms::LocaleBinding::create(four.screen, substituted, 0)).has_value(), "a substituted package is refused");

            // A second font in one member would need the renderer to swap its atlas at a switch.
            const mdux::font::FontPackage other = fixtureFont("other-ui");
            Member                        elsewhere{"fr-FR", "ltr", 2, "other-ui"};
            std::array<ms::LocalePackages, 4> fonts = packages;
            fonts[1].font                           = &other;
            fonts[1].text                           = &elsewhere.package;
            fonts[1].packageJson                    = std::as_bytes(std::span{elsewhere.json});
            // The screen approves that package, so each member proves on its own; the set does not.
            const std::array<ms::TextPackageApproval, 4> approved{four.approvals[0], elsewhere.approval, four.approvals[2], four.approvals[3]};
            const ms::ScreenPackage                      mixedScreen = screenOf("mixed", approved);
            const auto mixed = errorOf(ms::LocaleBinding::create(mixedScreen, fonts, 0));
            checks.expect(mixed == ms::ScreenError::LocaleFontMismatch, std::format("members over different fonts are refused: {}", mixed.has_value() ? ms::describe(*mixed) : "joined"));
        });
    }};

const mdux::spec::Register aSetIsBoundedAndNeverEmpty{
    "A set larger than the bound is refused, and an unbound binding selects nothing",
    "evidence-unit",
    [] {
        return scenario("medui-locale-bound", "a screen approving nine locales", "a set is offered", "none is joined", [](mdux::spec::Checks& checks) {
            std::vector<Member> many;
            for (std::size_t i = 0; i < ms::maxApprovedLocales + 1; ++i) {
                many.emplace_back(std::format("l{}-XX", i), "ltr", static_cast<std::int16_t>(i + 1));
            }
            std::vector<ms::TextPackageApproval> approvals;
            for (const Member& member : many) {
                approvals.push_back(member.approval);
            }
            const ms::ScreenPackage     screen = screenOf("many", approvals);
            const mdux::font::FontPackage font = fixtureFont();
            std::vector<ms::LocalePackages> packages;
            for (const Member& member : many) {
                packages.push_back({.font = &font, .text = &member.package, .packageJson = std::as_bytes(std::span{member.json}), .runs = member.records, .roleFonts = {}});
            }
            checks.expect(errorOf(ms::LocaleBinding::create(screen, packages, 0)) == ms::ScreenError::TooManyLocales, "nine locales are more than the bound");

            const Four       four;
            ms::LocaleBinding unbound;
            checks.expect(!unbound.bound() && unbound.count() == 0, "an unbound binding is empty");
            checks.expect(errorOf(unbound.select(four.screen, 0)) == ms::ScreenError::LocaleSetMismatch, "and selects nothing");
        });
    }};

const mdux::spec::Register aSelectionStaysInTheSet{
    "A selection past the set, or on another screen's set, is refused and changes nothing",
    "evidence-unit",
    [] {
        return scenario("medui-locale-select", "a proved set", "an index is selected", "only a member of the set on its own screen is", [](mdux::spec::Checks& checks) {
            const Four four;
            const auto joined = ms::LocaleBinding::create(four.screen, four.packages(), 0);
            Assertions::require(joined.has_value(), "the set joins");
            const auto second = joined->select(four.screen, 1);
            checks.expect(second.has_value() && second->locale() == "fr-FR" && second->selected() == 1, "the second member is selected");
            checks.expect(second.has_value() && second->key() != joined->key(), "and the switch is visible in the key");
            checks.expect(second.has_value() && second->count() == 4 && second->member(0) != nullptr && second->member(0)->locale() == "en-US", "the whole set is still held");
            checks.expect(joined->locale() == "en-US", "the original is unchanged");
            checks.expect(errorOf(joined->select(four.screen, 4)) == ms::ScreenError::UnknownLocale, "an index one past the set");
            checks.expect(errorOf(joined->select(four.screen, 0xFFFFFFFFU)) == ms::ScreenError::UnknownLocale, "an index far past it");

            // The same set offered to a screen that is not the one it was proved against.
            // (Identity is the approved packages', as a `TextBinding`'s is: a screen approving others refuses it.)
            Four elsewhere;
            elsewhere.members[1]     = Member{"fr-FR", "ltr", 5};
            // The approval views its own member's strings, so it is made again where they now live.
            Member& moved            = elsewhere.members[1];
            moved.approval           = {.locale = moved.package.locale, .packageId = moved.package.header.id, .packageSha256 = moved.approval.packageSha256};
            elsewhere.approvals[1]   = moved.approval;
            checks.expect(errorOf(joined->select(elsewhere.screen, 1)) == ms::ScreenError::PackageNotApproved, "another screen's approvals are refused");
            Scratch scratch;
            auto    list = scratch.list();
            const auto frame = ms::render(elsewhere.screen, list, *joined);
            checks.expect(!frame.has_value() && frame.error() == ms::ScreenError::PackageNotApproved, "and so is a frame of it");
            checks.expect(list.vertices().empty(), "which records nothing");
        });
    }};

const mdux::spec::Register aSetIsForTheScreenItWasProvedFor{
    "A set proved for one screen is refused on another that approves the same packages",
    "evidence-unit",
    [] {
        return scenario("medui-locale-twin", "two screens approving the same four packages over one font sheet", "the set of one is offered to the other",
                        "select, render and the host's gesture key all refuse it", [](mdux::spec::Checks& checks) {
            const Four four;
            const ms::ScreenPackage twin = screenOf("twin", four.approvals);
            const auto joined = ms::LocaleBinding::create(four.screen, four.packages(), 0);
            Assertions::require(joined.has_value(), "the set joins");
            checks.expect(joined->approvedBy(four.screen), "it is the first screen's");
            checks.expect(!joined->approvedBy(twin), "and not the twin's, though the approvals and the sheet are the same");
            checks.expect(errorOf(joined->select(twin, 1)) == ms::ScreenError::PackageNotApproved, "select() refuses the twin");
            Scratch scratch;
            auto    list  = scratch.list();
            const auto frame = ms::render(twin, list, *joined);
            checks.expect(!frame.has_value() && frame.error() == ms::ScreenError::PackageNotApproved && list.vertices().empty(), "render() refuses it and records nothing");
            // Its own set, proved for the twin, is a different one: the key names the screen as well.
            const auto own = ms::LocaleBinding::create(twin, four.packages(), 0);
            Assertions::require(own.has_value(), "the twin joins its own set");
            checks.expect(own->key() != joined->key(), "a gesture begun on one screen is not the other's");
            checks.expect(own->approvedBy(twin) && !own->approvedBy(four.screen), "and each refuses the other's screen");
            // The identity is copied: it outlives the id string it was read from.
            std::string transient{"set"};
            ms::ScreenPackage named = four.screen;
            named.id                = transient;
            const auto copied       = ms::LocaleBinding::create(named, four.packages(), 0);
            Assertions::require(copied.has_value(), "joins");
            transient.assign("zzz");
            checks.expect(copied->approvedBy(four.screen) && !copied->approvedBy(twin), "a copy of the id, not a view of it");
        });
    }};

const mdux::spec::Register eachMemberDrawsItsOwnWords{
    "Each member draws its own words, and a frame is the member selected, not a fallback",
    "evidence-unit",
    [] {
        return scenario("medui-locale-frames", "four members holding one to four glyphs", "each is selected and drawn", "each frame is its member's alone", [](mdux::spec::Checks& checks) {
            const Four four;
            const auto joined = ms::LocaleBinding::create(four.screen, four.packages(), 0);
            Assertions::require(joined.has_value(), "the set joins");
            std::vector<float> lefts;  // the vertex count of each frame
            for (std::uint32_t index = 0; index < 4; ++index) {
                const auto chosen = joined->select(four.screen, index);
                Assertions::require(chosen.has_value(), "a member is selected");
                Scratch scratch;
                auto    list  = scratch.list();
                const auto frame = ms::render(four.screen, list, *chosen);
                checks.expect(frame.has_value() && !list.vertices().empty(), std::format("a frame is drawn: {}", frame.has_value() ? "empty" : ms::describe(frame.error())));
                if (frame.has_value() && !list.vertices().empty()) {
                    lefts.push_back(static_cast<float>(list.vertices().size()));
                }
            }
            checks.expect(lefts.size() == 4 && lefts[0] == 4.0F && lefts[1] == 8.0F && lefts[2] == 12.0F && lefts[3] == 16.0F,
                          std::format("each member draws as many glyphs as it holds: {} {} {} {}", lefts.size() > 0 ? lefts[0] : 0.0F, lefts.size() > 1 ? lefts[1] : 0.0F,
                                      lefts.size() > 2 ? lefts[2] : 0.0F, lefts.size() > 3 ? lefts[3] : 0.0F));
        });
    }};

const mdux::spec::Register aStaleKeyIsRefusedAtTheFrame{
    "A frame whose host states another locale than the one drawn is refused",
    "evidence-unit",
    [] {
        return scenario("medui-locale-stale-key", "a selection and locks stating a member", "the frame is drawn", "only the member stated is", [](mdux::spec::Checks& checks) {
            const Four four;
            const auto joined = ms::LocaleBinding::create(four.screen, four.packages(), 0);
            Assertions::require(joined.has_value(), "the set joins");
            const auto second = joined->select(four.screen, 1);
            Assertions::require(second.has_value(), "the second is selected");
            const auto locks = [&](const ms::LocaleKey& key) { return ms::LockBinding::unbound(four.screen).speaking(key); };
            const auto draw  = [&](const ms::LocaleBinding& shown, const ms::LockBinding& stated) {
                Scratch scratch;
                auto    list = scratch.list();
                return errorOf(ms::render(four.screen, list, shown, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, stated));
            };
            const auto first = draw(*joined, locks(joined->key()));
            checks.expect(!first.has_value(), std::format("the member stated is drawn: {}", first.has_value() ? ms::describe(*first) : ""));
            checks.expect(draw(*joined, locks(second->key())) == ms::ScreenError::LocaleMismatch, "a frame of the first, with the second stated, is refused");
            checks.expect(draw(*second, locks(joined->key())) == ms::ScreenError::LocaleMismatch, "and the reverse");
            checks.expect(!draw(*second, ms::LockBinding::unbound(four.screen)).has_value(), "a host that states no locale is not refused for it");
        });
    }};

const mdux::spec::Register anArrangementThatCannotShowTheLocaleIsRefused{
    "A right-to-left member is refused on the left-to-right arrangement, at the set, the selection and the frame",
    "evidence-unit",
    [] {
        return scenario("medui-locale-direction", "a set with a right-to-left member and a mirrored arrangement", "it is joined, selected and drawn on each", "the one that cannot show it is refused", [](mdux::spec::Checks& checks) {
            const mdux::font::FontPackage font = fixtureFont();
            const std::array<Member, 2>   members{Member{"en-US", "ltr", 1}, Member{"he-IL", "rtl", 2}};
            const std::array              approvals{members[0].approval, members[1].approval};
            const std::array<ms::CompiledNode, 1> mirroredNodes{
                ms::CompiledNode{.id = "title", .bounds = {20, 30, 100, 40}, .payload = label, .mirrored = true}};
            ms::ScreenPackage screen  = screenOf("both", approvals);
            screen.mirroredNodes      = mirroredNodes;
            const auto mirrored       = screen.variant(ms::LayoutDirection::RightToLeft);
            Assertions::require(mirrored.has_value(), "the screen has both arrangements");
            const std::array packages{ms::LocalePackages{.font = &font, .text = &members[0].package, .packageJson = std::as_bytes(std::span{members[0].json}), .runs = members[0].records, .roleFonts = {}},
                                      ms::LocalePackages{.font = &font, .text = &members[1].package, .packageJson = std::as_bytes(std::span{members[1].json}), .runs = members[1].records, .roleFonts = {}}};

            checks.expect(errorOf(ms::LocaleBinding::create(screen, packages, 1)) == ms::ScreenError::LayoutDirectionMismatch, "starting in it on the compiled order is refused");
            const auto here = ms::LocaleBinding::create(screen, packages, 0);
            Assertions::require(here.has_value(), "the left-to-right member starts here");
            checks.expect(errorOf(here->select(screen, 1)) == ms::ScreenError::LayoutDirectionMismatch, "selecting it on the compiled order is refused");
            checks.expect(here->locale() == "en-US", "and the selection is where it was");
            const auto there = ms::LocaleBinding::create(*mirrored, packages, 1);
            checks.expect(there.has_value() && there->rightToLeft(), "on the mirrored arrangement it is joined");
            Scratch scratch;
            auto    list  = scratch.list();
            const auto frame = ms::render(screen, list, *there);
            checks.expect(!frame.has_value() && frame.error() == ms::ScreenError::LayoutDirectionMismatch && list.vertices().empty(), "a frame of it on the other arrangement is refused");
            // ADR-056 decision 4 stands: the converse is allowed, so a left-to-right locale is drawn mirrored.
            const auto converse = ms::LocaleBinding::create(*mirrored, packages, 0);
            checks.expect(converse.has_value(), "a left-to-right locale on the mirrored arrangement is allowed");
        });
    }};

const mdux::spec::Register aSwitchIsDoneInTheBindingAlone{
    "Selecting a member needs no hashing and records nothing",
    "evidence-unit",
    [] {
        return scenario("medui-locale-switch-cost", "a proved set", "the selection is cycled", "the set's own key is unchanged and the keys differ per member", [](mdux::spec::Checks& checks) {
            const Four four;
            const auto joined = ms::LocaleBinding::create(four.screen, four.packages(), 0);
            Assertions::require(joined.has_value(), "the set joins");
            std::vector<ms::LocaleKey> keys;
            for (std::uint32_t index = 0; index < 4; ++index) {
                keys.push_back(joined->select(four.screen, index)->key());
            }
            for (std::size_t a = 0; a < keys.size(); ++a) {
                for (std::size_t b = a + 1; b < keys.size(); ++b) {
                    checks.expect(keys[a] != keys[b], "two members never share a key");
                }
            }
            checks.expect(keys[0] == joined->key() && keys[0].stated() && !ms::LocaleKey::none().stated(), "the unstated key is none");
            checks.expect(ms::LocaleKey::none() == ms::LocaleKey{}, "and the default is it");
            const Four same;
            const auto twin = ms::LocaleBinding::create(same.screen, same.packages(), 0);
            checks.expect(twin.has_value() && twin->key() == joined->key(), "the same set proved again has the same key");
        });
    }};

}  // namespace
