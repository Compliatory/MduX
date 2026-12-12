// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for the entry of a `QuantityInput` (#541): what is committed, and every way nothing is.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-076 Bounded quantity entry
// LLM: the negative cases are the safety ones; each must end with no commit and nothing rounded or clamped.

import std;
import speclab;
import mdux.core.units;
import mdux.evidence.report;
import mdux.medui.input;
import mdux.medui.quantity;
import mdux.evidence.digest;
import mdux.medui.schema;
import mdux.medui.screen;
import mdux.text.schema;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr ms::NodeRect rateArea{.x = 0, .y = 0, .width = 360, .height = 160};
constexpr ms::NodeRect keysArea{.x = 0, .y = 200, .width = 288, .height = 208};

/// 0.1 to 500.0, soft 1.0 to 250.0, one fraction digit.
constexpr ms::QuantitySpec rate{.requirement    = "SRS-1",
                                .source         = "panel.rate",
                                .templateId     = "TPL-RATE",
                                .pattern        = "###.# mL/h",
                                .unitId         = "mL-per-h",
                                .unit           = "mL/h",
                                .confirm        = ms::QuantityConfirm::ReadBack,
                                .fractionDigits = 1,
                                .hasSoftMin     = true,
                                .hasSoftMax     = true,
                                .hardMin        = 1,
                                .hardMax        = 5000,
                                .softMin        = 10,
                                .softMax        = 2500};

constexpr std::array<ms::CompiledNode, 2> nodes{
    ms::CompiledNode{.id = "rate", .bounds = rateArea, .payload = rate},
    ms::CompiledNode{.id = "keys", .bounds = keysArea, .payload = ms::KeyboardSpec{.target = "rate", .kind = ms::KeypadKeys::DigitsDecimal}}};

const ms::ScreenPackage screen{
    .id = "quantity", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = nodes};

constexpr std::array<ms::QuantitySlot, 1> inForce{ms::QuantitySlot{.nodeId = "rate", .value = 100}};

[[nodiscard]] ms::QuantityContext at(std::uint64_t nowMs) {
    return {.lockout = ms::Lockout::NoLock, .screen = "quantity", .nowMs = nowMs, .locale = "en-US", .values = inForce};
}

void type(ms::QuantityEntry& entry, std::u32string_view text, std::uint64_t nowMs = 0) {
    for (const char32_t scalar : text) {
        entry.type(screen, "rate", scalar, at(nowMs));
    }
}

/// An entry of `text` with its read-back asked for at `nowMs`.
[[nodiscard]] ms::QuantityEntry readBack(std::u32string_view text, std::uint64_t nowMs = 1000) {
    ms::QuantityEntry entry;
    type(entry, text, nowMs);
    entry.requestReadBack(screen, "rate", at(nowMs));
    return entry;
}

[[nodiscard]] ms::PressAction part(ms::QuantityPart which) {
    return {.nodeId = "rate", .requirement = "SRS-1", .quantity = which};
}

[[nodiscard]] std::optional<ms::QuantityCommit> confirm(ms::QuantityEntry& entry, std::uint64_t nowMs = 2000) {
    entry.pointerDown(screen, part(ms::QuantityPart::Confirm), at(nowMs));
    return entry.pointerUp(screen, part(ms::QuantityPart::Confirm), at(nowMs + 20));
}

const mdux::spec::Register quantityLocked{"A locked context starts no quantity entry", "evidence-unit", [] {
                                              return speclab::Test("medui-quantity-locked")
                                                  .Given("a locked screen", [] {})
                                                  .When("a digit is typed", [] {})
                                                  .Then("nothing starts",
                                                        [] {
                                                            mdux::spec::Checks  checks;
                                                            ms::QuantityContext locked = at(0);
                                                            locked.lockout             = ms::Lockout::Locked;
                                                            ms::QuantityEntry entry;
                                                            entry.type(screen, "rate", U'1', locked);
                                                            entry.keyDown(screen, "rate", locked);
                                                            checks.expect(entry.view().stage == ms::QuantityStage::Idle && entry.view().length == 0, "idle");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};

const mdux::spec::Register quantityCommits{
    "A quantity reaches the host once, only after its read-back is confirmed",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-commit")
            .Given("a rate of one fraction digit", [] {})
            .When("values are typed, read back and confirmed", [] {})
            .Then("each commits its exact fixed-point value and says which soft limit it crosses",
                  [] {
                      mdux::spec::Checks checks;
                      struct Case {
                          std::u32string_view typed;
                          std::int64_t        value;
                          ms::SoftBreach      breach;
                      };
                      for (const Case& each : {Case{U"12.5", 125, ms::SoftBreach::None},
                                               Case{U"12", 120, ms::SoftBreach::None},
                                               Case{U"250.0", 2500, ms::SoftBreach::None},
                                               Case{U"250.1", 2501, ms::SoftBreach::Above},
                                               Case{U"500", 5000, ms::SoftBreach::Above},
                                               Case{U"0.1", 1, ms::SoftBreach::Below},
                                               Case{U"1", 10, ms::SoftBreach::None}}) {
                          ms::QuantityEntry entry = readBack(each.typed);
                          checks.expect(entry.view().stage == ms::QuantityStage::ReadBack && entry.view().value == each.value, "read back as typed");
                          const auto committed = confirm(entry);
                          checks.expect(committed.has_value() && committed->value == each.value && committed->breach == each.breach
                                            && committed->fractionDigits == 1 && committed->nodeId == "rate" && committed->source == "panel.rate",
                                        std::format("{} is committed", each.value));
                          checks.expect(!confirm(entry, 3000).has_value() && entry.view().stage == ms::QuantityStage::Idle, "once");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityRefusals{
    "A value outside the hard range or the template is refused, never clamped or rounded",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-refusal")
            .Given("a rate from 0.1 to 500.0", [] {})
            .When("values it cannot hold are typed", [] {})
            .Then("each is refused at entry and nothing can be confirmed",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&](std::u32string_view typed, ms::QuantityRefusal why, std::string_view what) {
                          ms::QuantityEntry entry = readBack(typed);
                          checks.expect(entry.view().stage == ms::QuantityStage::Entering && entry.view().refusal == why, std::format("{} is refused", what));
                          checks.expect(!confirm(entry).has_value(), std::format("{} is not committed", what));
                          type(entry, U"1", 2100);
                          checks.expect(entry.view().refusal == why, "and takes nothing more");
                          entry.erase(screen, "rate", at(2200));
                          checks.expect(entry.view().length == 0 && entry.view().refusal == ms::QuantityRefusal::None, "delete empties it");
                      };
                      refused(U"500.1", ms::QuantityRefusal::OutOfRange, "above the hard range");
                      refused(U"0", ms::QuantityRefusal::OutOfRange, "below the hard range");
                      refused(U"1000", ms::QuantityRefusal::OutOfRange, "more whole digits than the greatest value");
                      refused(U"1.25", ms::QuantityRefusal::Invalid, "more fraction digits than the template");
                      refused(U"1.20", ms::QuantityRefusal::Invalid, "even a zero past the template");
                      refused(U".5", ms::QuantityRefusal::Invalid, "a naked point");
                      refused(U"5.", ms::QuantityRefusal::Invalid, "a point with nothing after it");
                      refused(U"1.2.", ms::QuantityRefusal::Invalid, "two points");
                      refused(U"05", ms::QuantityRefusal::Invalid, "a digit after a leading zero");
                      refused(U"-5", ms::QuantityRefusal::Invalid, "a sign");
                      refused(U"5,5", ms::QuantityRefusal::Invalid, "another locale's separator");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityDigitsFromRange{
    "The greatest value, not the template, bounds the whole digits typed",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-digits-from-range")
            .Given("templates wider than the hard maximum needs", [] {})
            .When("a digit too many is typed", [] {})
            .Then("it is refused as typed",
                  [] {
                      mdux::spec::Checks checks;
                      struct Case {
                          std::string_view    pattern;
                          std::uint8_t        fraction;
                          std::int64_t        most;
                          std::u32string_view held;
                          std::u32string_view tooMany;
                      };
                      for (const Case& each : {Case{"### mL/h", 0, 9, U"9", U"99"},
                                               Case{"###.# mL/h", 1, 95, U"9", U"10"},
                                               Case{"###.# mL/h", 1, 5, U"0.5", U"10"},
                                               Case{"### mL/h", 0, 10, U"10", U"100"}}) {
                          ms::QuantitySpec wide = rate;
                          wide.pattern          = each.pattern;
                          wide.fractionDigits   = each.fraction;
                          wide.hardMin          = 1;
                          wide.hardMax          = each.most;
                          wide.hasSoftMin       = false;
                          wide.hasSoftMax       = false;
                          const std::array<ms::CompiledNode, 2> own{ms::CompiledNode{.id = "rate", .bounds = rateArea, .payload = wide}, nodes[1]};
                          const ms::ScreenPackage               narrow{
                              .id = "quantity", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = own};
                          const auto typed = [&](std::u32string_view text) {
                              ms::QuantityEntry entry;
                              for (const char32_t scalar : text) {
                                  entry.type(narrow, "rate", scalar, at(0));
                              }
                              return entry.view().refusal;
                          };
                          checks.expect(typed(each.held) == ms::QuantityRefusal::None, std::format("{} takes the digits it needs", each.most));
                          checks.expect(typed(each.tooMany) == ms::QuantityRefusal::OutOfRange, std::format("{} refuses one more at once", each.most));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityForeignCharacter{
    "A character that is no digit or separator refuses the entry and is not stored",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-foreign-character")
            .Given("an entry holding two digits", [] {})
            .When("a character the number cannot hold is typed", [] {})
            .Then("the digits stay as typed, the entry is refused and the character is not among them",
                  [] {
                      mdux::spec::Checks checks;
                      for (const char32_t foreign : {U'-', U'x', U',', U'\u2603'}) {
                          ms::QuantityEntry entry;
                          type(entry, U"12");
                          entry.type(screen, "rate", foreign, at(0));
                          const ms::QuantityView view = entry.view();
                          checks.expect(view.refusal == ms::QuantityRefusal::Invalid, "refused");
                          checks.expect(view.length == 2 && view.typed[0] == U'1' && view.typed[1] == U'2' && view.typed[2] == 0,
                                        "only what a font of the number's characters can draw is held");
                          type(entry, U"3");
                          entry.requestReadBack(screen, "rate", at(0));
                          checks.expect(entry.view().length == 2 && entry.view().stage == ms::QuantityStage::Entering, "and nothing follows it");
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityAbandoned{
    "An entry interrupted, or whose ground moved, commits nothing",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-abandoned")
            .Given("a value being read back", [] {})
            .When("something interrupts it before it is confirmed", [] {})
            .Then("the entry is gone and nothing was committed",
                  [] {
                      mdux::spec::Checks checks;
                      const auto abandoned = [&](std::string_view what, const std::function<void(ms::QuantityEntry&)>& end) {
                          ms::QuantityEntry entry = readBack(U"12.5");
                          end(entry);
                          checks.expect(entry.view().stage == ms::QuantityStage::Idle, std::format("{} abandons it", what));
                          checks.expect(!confirm(entry, 5000).has_value(), "and a confirm commits nothing");
                      };
                      abandoned("cancel", [](ms::QuantityEntry& e) { e.cancel(); });
                      abandoned("focus moving", [](ms::QuantityEntry& e) { e.focusChanged("other"); });
                      abandoned("the keyboard losing the focus it had", [](ms::QuantityEntry& e) {
                          e.focusChanged("rate");
                          e.focusChanged("");
                      });
                      abandoned("a press elsewhere", [](ms::QuantityEntry& e) { e.pointerDown(screen, std::nullopt, at(1100)); });
                      abandoned("the cancel answer", [](ms::QuantityEntry& e) {
                          e.pointerDown(screen, part(ms::QuantityPart::Cancel), at(1100));
                          static_cast<void>(e.pointerUp(screen, part(ms::QuantityPart::Cancel), at(1120)));
                      });
                      const auto observed = [](ms::QuantityContext context, std::span<const std::string_view> off = {}) {
                          return [context, off](ms::QuantityEntry& e) { e.observe(screen, context, off); };
                      };
                      ms::QuantityContext changed = at(1100);
                      changed.screen              = "other";
                      abandoned("another screen", observed(changed));
                      changed       = at(1100);
                      changed.layer = "dialog";
                      abandoned("a layer", observed(changed));
                      changed        = at(1100);
                      changed.moving = true;
                      abandoned("a transition", observed(changed));
                      changed        = at(1100);
                      changed.locale = "fr-FR";
                      abandoned("another locale", observed(changed));
                      changed                = at(1100);
                      changed.format.decimal = U',';
                      abandoned("another number format", observed(changed));
                      abandoned("time going back", observed(at(999)));
                      abandoned("idle time", observed(at(1000 + ms::quantityIdleTimeoutMs)));
                      static constexpr std::array<ms::QuantitySlot, 1> moved{ms::QuantitySlot{.nodeId = "rate", .value = 101}};
                      changed        = at(1100);
                      changed.values = moved;
                      abandoned("the value in force changing", observed(changed));
                      changed        = at(1100);
                      changed.values = {};
                      abandoned("the value in force unbound", observed(changed));
                      static constexpr std::array<std::string_view, 1> off{"rate"};
                      abandoned("a disabled control", observed(at(1100), off));

                      ms::QuantityEntry kept = readBack(U"12.5");
                      kept.pointerDown(screen, ms::PressAction{.nodeId = "keys", .command = ms::SelectionCommand::Choose}, at(1100));
                      checks.expect(kept.view().stage == ms::QuantityStage::ReadBack, "a press on its own keypad keeps it");
                      type(kept, U"9", 1150);
                      checks.expect(kept.view().value == 125, "a digit does not change what is read back");
                      kept.erase(screen, "rate", at(1200));
                      checks.expect(kept.view().stage == ms::QuantityStage::Entering, "delete returns to the entry");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityLostGround{
    "An entry ends when the keyboard loses it or its declaration changes, and a pointer entry survives its own focus",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-lost-ground")
            .Given("entries made by keyboard and by pointer", [] {})
            .When("the focus empties, or the input is declared otherwise", [] {})
            .Then("only an entry whose ground stands can be confirmed",
                  [] {
                      mdux::spec::Checks checks;
                      ms::QuantityEntry  pointer = readBack(U"12.5");
                      pointer.focusChanged("");
                      checks.expect(confirm(pointer).has_value(), "no focus ever held it");

                      ms::QuantityEntry taken = readBack(U"12.5");
                      taken.focusChanged("rate");
                      taken.pointerDown(screen, ms::PressAction{.nodeId = "keys", .command = ms::SelectionCommand::Choose}, at(1100));
                      taken.focusChanged("");  // the press takes the focus to no control
                      checks.expect(confirm(taken).has_value(), "the pointer took it over");

                      ms::QuantityEntry keyed = readBack(U"12.5");
                      keyed.focusChanged("rate");
                      keyed.focusChanged("");
                      keyed.keyDown(screen, "rate", at(2000));
                      checks.expect(!keyed.keyUp(screen, "rate", at(2020)).has_value() && keyed.view().length == 0, "a later operator finds nothing");

                      ms::QuantitySpec narrower = rate;
                      narrower.hardMax          = 100;
                      const std::array<ms::CompiledNode, 2> other{ms::CompiledNode{.id = "rate", .bounds = rateArea, .payload = narrower}, nodes[1]};
                      const ms::ScreenPackage               changed{
                          .id = "quantity", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = other};
                      ms::QuantityEntry redeclared = readBack(U"12.5");
                      redeclared.pointerDown(changed, part(ms::QuantityPart::Confirm), at(2000));
                      checks.expect(!redeclared.pointerUp(screen, part(ms::QuantityPart::Confirm), at(2020)).has_value()
                                        && redeclared.view().stage == ms::QuantityStage::Idle,
                                    "limits changed under it");
                      ms::QuantityEntry typing = readBack(U"12.5");
                      typing.keyDown(changed, "rate", at(2000));
                      checks.expect(!typing.keyUp(screen, "rate", at(2020)).has_value(), "by key too");

                      // The press is made on the input as it was; what changes is what is there when it comes up.
                      ms::QuantityEntry held = readBack(U"12.5");
                      held.pointerDown(screen, part(ms::QuantityPart::Confirm), at(2000));
                      checks.expect(!held.pointerUp(changed, part(ms::QuantityPart::Confirm), at(2020)).has_value() && held.view().stage == ms::QuantityStage::Idle,
                                    "redeclared before the release");
                      ms::QuantityEntry down = readBack(U"12.5");
                      down.keyDown(screen, "rate", at(2000));
                      checks.expect(!down.keyUp(changed, "rate", at(2020)).has_value(), "before the key comes up too");
                      ms::ScreenPackage elsewhere = changed;
                      elsewhere.id                = "elsewhere";
                      ms::QuantityEntry away = readBack(U"12.5");
                      away.keyDown(screen, "rate", at(2000));
                      checks.expect(!away.keyUp(elsewhere, "rate", at(2020)).has_value(), "or another package brings the release");

                      ms::QuantityEntry wiped = readBack(U"12.5");
                      wiped.cancel();
                      type(wiped, U"1", 1100);
                      checks.expect(wiped.view().typed[1] == 0, "nothing of an earlier entry is held");
                      type(wiped, U"2", 1100);
                      wiped.erase(screen, "rate", at(1200));
                      checks.expect(wiped.view().typed[1] == 0, "nor of a deleted character");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityShownOnly{
    "An entry starts only on an input that is on display",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-shown-only")
            .Given("contexts that do not show the input", [] {})
            .When("it is typed into, confirmed by pointer and by key", [] {})
            .Then("no entry starts and nothing is committed",
                  [] {
                      mdux::spec::Checks  checks;
                      ms::QuantityContext covered = at(1000);
                      covered.layer               = "dialog";
                      ms::QuantityContext away    = at(1000);
                      away.screen                 = "other";
                      ms::QuantityContext moving  = at(1000);
                      moving.moving               = true;
                      for (ms::QuantityContext context : {covered, away, moving}) {
                          ms::QuantityEntry entry;
                          entry.type(screen, "rate", U'5', context);
                          checks.expect(entry.view().stage == ms::QuantityStage::Idle, "typing starts nothing");
                          entry.requestReadBack(screen, "rate", context);
                          entry.keyDown(screen, "rate", context);
                          checks.expect(!entry.keyUp(screen, "rate", context).has_value(), "nor does a key");
                          context.nowMs = 2000;
                          entry.pointerDown(screen, part(ms::QuantityPart::Confirm), context);
                          checks.expect(!entry.pointerUp(screen, part(ms::QuantityPart::Confirm), context).has_value(), "nor a press");
                          checks.expect(entry.view().stage == ms::QuantityStage::Idle, "still nothing");
                      }
                      // The same ids resolved on a package that is not the one the entry was started on.
                      const ms::ScreenPackage elsewhere{
                          .id = "elsewhere", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 480, .nodes = nodes};
                      ms::QuantityEntry entry = readBack(U"12.5");
                      entry.pointerDown(elsewhere, part(ms::QuantityPart::Confirm), at(2000));
                      checks.expect(!entry.pointerUp(screen, part(ms::QuantityPart::Confirm), at(2020)).has_value() && entry.view().stage == ms::QuantityStage::Idle,
                                    "a press on another package abandons the entry");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityGestures{
    "A confirmation is a second, separate and complete action",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-gestures")
            .Given("a value being read back", [] {})
            .When("the confirmation is too soon, incomplete or from the wrong input", [] {})
            .Then("nothing is committed until a whole press at the gap",
                  [] {
                      mdux::spec::Checks      checks;
                      constexpr std::uint64_t gap = ms::minQuantityConfirmGapMs;

                      ms::QuantityEntry early = readBack(U"12.5");
                      checks.expect(!confirm(early, 1000 + gap - 1).has_value(), "too soon");
                      checks.expect(!confirm(early, 1000 + gap - 1 + gap - 1).has_value(), "chatter restarts the gap");
                      checks.expect(confirm(early, 1000 + 4 * gap).has_value(), "a later press confirms");

                      ms::QuantityEntry slid = readBack(U"12.5");
                      slid.pointerDown(screen, part(ms::QuantityPart::Confirm), at(2000));
                      slid.pointerMove(screen, std::nullopt, at(2010));
                      slid.pointerMove(screen, part(ms::QuantityPart::Confirm), at(2020));
                      checks.expect(!slid.pointerUp(screen, part(ms::QuantityPart::Confirm), at(2030)).has_value(), "a press that left the answer is gone");
                      slid.pointerDown(screen, part(ms::QuantityPart::Confirm), at(2100));
                      checks.expect(!slid.pointerUp(screen, part(ms::QuantityPart::Cancel), at(2120)).has_value() && slid.view().stage == ms::QuantityStage::ReadBack,
                                    "released on the other answer, neither happens");
                      checks.expect(!slid.pointerUp(screen, part(ms::QuantityPart::Confirm), at(2200)).has_value(), "a release alone confirms nothing");

                      ms::QuantityEntry keyed;
                      type(keyed, U"12.5", 1000);
                      keyed.keyDown(screen, "rate", at(1000));
                      checks.expect(keyed.view().stage == ms::QuantityStage::ReadBack, "Enter asks for the read-back");
                      checks.expect(!keyed.keyUp(screen, "rate", at(1020)).has_value(), "and its release confirms nothing");
                      keyed.keyDown(screen, "rate", at(1000 + gap));
                      keyed.focusChanged("");
                      checks.expect(!keyed.keyUp(screen, "rate", at(1000 + gap + 20)).has_value(), "focus lost abandons the press");
                      checks.expect(keyed.view().stage == ms::QuantityStage::Idle, "and the entry the keyboard held");
                      type(keyed, U"12.5", 1000 + gap);
                      keyed.requestReadBack(screen, "rate", at(1000 + gap));
                      keyed.keyDown(screen, "rate", at(1000 + 2 * gap));
                      checks.expect(!keyed.keyUp(screen, "", at(1000 + 2 * gap + 20)).has_value(), "a modified or refused release confirms nothing");
                      keyed.keyDown(screen, "rate", at(1000 + 3 * gap));
                      checks.expect(keyed.keyUp(screen, "rate", at(1000 + 3 * gap + 20)).has_value(), "a second Enter confirms");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register quantityIntegerOnly{
    "The entry path holds no floating-point type or conversion",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-integer")
            .Given("the source of mdux.medui.quantity", [] {})
            .When("it is read", [] {})
            .Then("it names no floating-point type and no text-to-number conversion",
                  [] {
                      mdux::spec::Checks checks;
                      std::ifstream      file{std::filesystem::path{MDUX_REPO_ROOT} / "include/mdux/medui/Quantity.cppm"};
                      std::string source;
                      for (std::string line; std::getline(file, line);) {
                          source += line.substr(0, line.find("//")) + '\n';  // the code, not what its comments say of it
                      }
                      checks.expect(source.size() > 1000, "the module was read");
                      for (const std::string_view banned : {"float", "double", "from_chars", "strtod", "stof", "stod", "<cmath>", "std::pow"}) {
                          checks.expect(source.find(banned) == std::string::npos, std::format("no '{}'", banned));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

/// Two members of one locale set, as a host states them with every input call (#557, ADR-091).
const ms::LocaleKey keyA{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 0};
const ms::LocaleKey keyB{mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"set"}})), 1};

const mdux::spec::Register quantityEndsAtALocaleSwitch{
    "A quantity read back in one locale is confirmed in none other",
    "evidence-unit",
    [] {
        return speclab::Test("medui-quantity-locale-switch")
            .Given("a value read back in the locale the host stated", [] {})
            .When("the host states another member of the set and confirms", [] {})
            .Then("the entry is gone and nothing is committed",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         in = [](const ms::LocaleKey& key, std::uint64_t nowMs) {
                          ms::QuantityContext context = at(nowMs);
                          context.lockout             = ms::Lockout{ms::Lockout::NoLock, key};
                          return context;
                      };
                      ms::QuantityEntry entry;
                      for (const char32_t scalar : std::u32string_view{U"12.5"}) {
                          entry.type(screen, "rate", scalar, in(keyA, 1000));
                      }
                      entry.requestReadBack(screen, "rate", in(keyA, 1000));
                      checks.expect(entry.view().stage == ms::QuantityStage::ReadBack, "read back in the first locale");
                      entry.pointerDown(screen, part(ms::QuantityPart::Confirm), in(keyB, 2000));
                      checks.expect(!entry.pointerUp(screen, part(ms::QuantityPart::Confirm), in(keyB, 2020)).has_value(), "nothing is committed");
                      checks.expect(entry.view().stage == ms::QuantityStage::Idle, "and the entry has ended");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
