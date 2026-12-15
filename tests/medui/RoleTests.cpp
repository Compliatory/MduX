// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for role-gated controls (#550): what a role variant's package may hold, how a variant is selected,
//       and that a role not stated, or changed, takes no input.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-085 Role-gated controls compiled as one screen per role
// LLM: the negative cases are the safety ones: a host that states no role, or another one, must get nothing from a variant.

import std;
import speclab;
import mdux.core.units;
import mdux.evidence.digest;
import mdux.evidence.report;
import mdux.medui.confirm;
import mdux.medui.input;
import mdux.medui.lock;
import mdux.medui.navigation;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 2> roleNames{"clinician", "service"};

constexpr ms::NodeRect applyArea{.x = 0, .y = 0, .width = 200, .height = 64};
constexpr ms::NodeRect haltArea{.x = 200, .y = 0, .width = 200, .height = 64};
constexpr ms::NodeRect gatedArea{.x = 0, .y = 80, .width = 200, .height = 64};

constexpr ms::CompiledNode apply{.id = "apply", .bounds = applyArea, .payload = ms::ButtonSpec{.labelKey = "STR-A", .colorToken = "Theme.Colors.PrimaryAction", .source = "ui.apply", .requirement = "SRS-A"}};
constexpr ms::CompiledNode halt{.id      = "halt",
                                .bounds  = haltArea,
                                .payload = ms::CriticalButtonSpec{.requirement = "SRS-H", .labelKey = "STR-H", .colorToken = "Theme.Colors.PrimaryAction", .onPress = ms::SystemEvent::TriggerHalt}};
constexpr ms::CompiledNode calibrate{.id      = "calibrate",
                                     .bounds  = gatedArea,
                                     .payload = ms::ButtonSpec{.labelKey = "STR-C", .colorToken = "Theme.Colors.PrimaryAction", .source = "ui.calibrate", .requirement = "SRS-C"},
                                     .gate    = 0b10};
constexpr ms::CompiledNode nextItem{.id      = "next-item",
                                    .bounds  = gatedArea,
                                    .payload = ms::ButtonSpec{.labelKey = "STR-N", .colorToken = "Theme.Colors.PrimaryAction", .source = "ui.next", .requirement = "SRS-N"},
                                    .gate    = 0b01};

constexpr std::array<ms::CompiledNode, 3> serviceNodes{apply, halt, calibrate};
constexpr std::array<ms::CompiledNode, 3> clinicianNodes{apply, halt, nextItem};

const std::array approvals{ms::TextPackageApproval{.locale = "en-US", .packageId = "t", .packageSha256 = mdux::evidence::sha256(std::as_bytes(std::span{std::string_view{"t"}}))}};

[[nodiscard]] ms::ScreenPackage variant(std::string_view id, std::string_view role, std::span<const ms::CompiledNode> nodes) {
    return {.id            = id,
            .schemaVersion = mdux::evidence::kSchemaVersion,
            .surfaceWidth  = 400,
            .surfaceHeight = 160,
            .approvedTextPackages = approvals,
            .nodes         = nodes,
            .budget        = {.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 32},
            .roles         = roleNames,
            .role          = role};
}

const ms::ScreenPackage service   = variant("panel-service", "service", serviceNodes);
const ms::ScreenPackage clinician = variant("panel-clinician", "clinician", clinicianNodes);

[[nodiscard]] bool resolves(const ms::ScreenPackage& screen, ms::NodeRect area, const ms::LockBinding& locks) {
    const auto at       = ms::resolvePress(screen, area.x + 1, area.y + 1, locks);
    return at.has_value() && at->has_value();
}
[[nodiscard]] ms::LockBinding asRole(const ms::ScreenPackage& screen, std::string_view role) {
    return ms::LockBinding::unbound(screen).operatingAs(role);
}

// A role is stated on every input call through the binding every call already takes; nothing else defaults it.
static_assert(!std::is_aggregate_v<ms::LockBinding>);

const mdux::spec::Register validates{
    "A role variant is valid only when its set, its active role, its id and every gate agree",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-validate")
            .Given("two variants of one screen", [] {})
            .When("their members are damaged one at a time", [] {})
            .Then("each damage is refused and the pair is accepted",
                  [] {
                      mdux::spec::Checks checks;
                      checks.expect(service.validate().has_value() && clinician.validate().has_value(), "the two variants validate");
                      const auto refused = [&](std::string_view what, const ms::ScreenPackage& package) {
                          const auto result = package.validate();
                          checks.expect(!result.has_value() && result.error() == ms::SchemaError::RoleInconsistent, std::format("{} is refused", what));
                      };
                      ms::ScreenPackage broken = service;
                      broken.role = {};
                      refused("a set with no active role", broken);
                      broken = service;
                      broken.roles = {};
                      refused("an active role with no set", broken);
                      broken = service;
                      broken.role = "other";
                      refused("an active role outside the set", broken);
                      broken = service;
                      broken.id = "panel";
                      refused("an id that does not end in the role", broken);
                      broken = service;
                      broken.id = "paneservice";
                      refused("an id with no hyphen before the role", broken);
                      broken = service;
                      broken.id = "-service";
                      refused("an id that is only the role", broken);
                      constexpr std::array<std::string_view, 1> one{"service"};
                      constexpr std::array<std::string_view, 2> twice{"service", "service"};
                      constexpr std::array<std::string_view, 2> upper{"Service", "clinician"};
                      constexpr std::array<std::string_view, 2> hyphen{"service", "on-call"};
                      broken = service;
                      broken.roles = one;
                      refused("a set of one", broken);
                      broken.roles = twice;
                      refused("a repeated role", broken);
                      broken.roles = upper;
                      broken.role  = "Service";
                      refused("a name with a capital", broken);
                      broken.roles = hyphen;
                      broken.role  = "service";
                      refused("a name with a hyphen", broken);
                      constexpr std::array<std::string_view, 9> nine{"a", "b", "c", "d", "e", "f", "g", "h", "service"};
                      broken = service;
                      broken.roles = nine;
                      refused("more roles than a gate has bits", broken);

                      // A gate that leaves the active role out names a node that must not be here.
                      const std::array<ms::CompiledNode, 3> leaked{apply, halt, nextItem};
                      refused("a clinician-only node in the service variant", [&] {
                          ms::ScreenPackage package = service;
                          package.nodes             = leaked;
                          return package;
                      }());
                      ms::CompiledNode gatedCritical = halt;
                      gatedCritical.gate             = 0b10;
                      const std::array<ms::CompiledNode, 2> critical{apply, gatedCritical};
                      refused("a gated critical control", [&] {
                          ms::ScreenPackage package = service;
                          package.nodes             = critical;
                          return package;
                      }());
                      ms::CompiledNode beyond = calibrate;
                      beyond.gate             = 0b110;
                      const std::array<ms::CompiledNode, 2> past{apply, beyond};
                      refused("a gate naming a role the set does not hold", [&] {
                          ms::ScreenPackage package = service;
                          package.nodes             = past;
                          return package;
                      }());
                      ms::ScreenPackage ungated{.id = "plain", .schemaVersion = mdux::evidence::kSchemaVersion, .surfaceWidth = 400, .surfaceHeight = 160,
                                                .approvedTextPackages = approvals, .nodes = serviceNodes, .budget = {.maxVertices = 1024, .maxIndices = 1536, .maxCommands = 32}};
                      refused("a gate in a screen that declares no roles", ungated);
                      // The mirrored arrangement may not disagree about who may use a node.
                      std::array<ms::CompiledNode, 3> mirroredNodes{};
                      for (std::size_t index = 0; index < serviceNodes.size(); ++index) {
                          mirroredNodes[index]        = serviceNodes[index];
                          mirroredNodes[index].bounds = ms::reflectedAcross(serviceNodes[index].bounds, 400);
                          mirroredNodes[index].mirrored = ms::mirrorsContent(serviceNodes[index].payload);
                      }
                      ms::ScreenPackage both = service;
                      both.mirroredNodes     = mirroredNodes;
                      checks.expect(both.validate().has_value(), "a faithful mirrored arrangement validates");
                      mirroredNodes[2].gate = 0b11;
                      both.mirroredNodes    = mirroredNodes;
                      checks.expect(!both.validate().has_value(), "a mirrored node with another gate is refused");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register selects{
    "A host gets the variant of the role it states, and nothing when it states none or states a role no variant is for",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-select")
            .Given("a variant for each role of a closed set", [] {})
            .When("the host states a role", [] {})
            .Then("only an exact, unambiguous statement selects",
                  [] {
                      mdux::spec::Checks checks;
                      const std::array<ms::ScreenPackage, 2> both{clinician, service};
                      const auto*                            picked = ms::roleVariant(both, "service");
                      checks.expect(picked != nullptr && picked->id == "panel-service", "service gets its own");
                      picked = ms::roleVariant(both, "clinician");
                      checks.expect(picked != nullptr && picked->id == "panel-clinician", "clinician gets its own");
                      checks.expect(ms::roleVariant(both, "") == nullptr, "no role stated selects nothing");
                      checks.expect(ms::roleVariant(both, "Service") == nullptr && ms::roleVariant(both, "serv") == nullptr && ms::roleVariant(both, "service ") == nullptr,
                                    "a role that is not spelt exactly selects nothing");
                      checks.expect(ms::roleVariant(both, "admin") == nullptr, "a role of no variant selects nothing");
                      checks.expect(ms::roleVariant({}, "service") == nullptr, "no variants select nothing");
                      const std::array<ms::ScreenPackage, 1> alone{service};
                      checks.expect(ms::roleVariant(alone, "clinician") == nullptr, "a missing variant is not another role's");
                      const std::array<ms::ScreenPackage, 2> twins{service, service};
                      checks.expect(ms::roleVariant(twins, "service") == nullptr, "two variants of one role are ambiguous");
                      const ms::ScreenPackage elsewhere = variant("settings-service", "service", serviceNodes);
                      const std::array<ms::ScreenPackage, 2> strangers{clinician, elsewhere};
                      checks.expect(ms::roleVariant(strangers, "service") == nullptr && ms::roleVariant(strangers, "clinician") == nullptr,
                                    "two screens of different stems are not variants of one");
                      ms::ScreenPackage otherSet = clinician;
                      constexpr std::array<std::string_view, 3> wider{"clinician", "service", "engineer"};
                      otherSet.roles = wider;
                      const std::array<ms::ScreenPackage, 2> unlike{otherSet, service};
                      checks.expect(ms::roleVariant(unlike, "service") == nullptr, "variants that declare different sets select nothing");
                      ms::ScreenPackage plain = service;
                      plain.role              = {};
                      plain.roles             = {};
                      const std::array<ms::ScreenPackage, 2> mixed{plain, service};
                      checks.expect(ms::roleVariant(mixed, "service") == nullptr, "a screen that is no variant is not one");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register absent{
    "A node a role may not use is absent: no press resolves at its rectangle, and a critical control stays for both",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-absent")
            .Given("the two variants of one screen", [] {})
            .When("each is pressed where the other's gated control is", [] {})
            .Then("it resolves only in the variant that holds it",
                  [] {
                      mdux::spec::Checks checks;
                      const auto asService   = asRole(service, "service");
                      const auto asClinician = asRole(clinician, "clinician");
                      checks.expect(service.find("next-item") == nullptr && clinician.find("calibrate") == nullptr, "the gated nodes are not in the other package");
                      checks.expect(resolves(service, gatedArea, asService), "calibrate answers for the service role");
                      checks.expect(!resolves(clinician, gatedArea, asClinician) == false, "next-item answers for the clinician role");
                      checks.expect(clinician.find("calibrate") == nullptr, "and the clinician package has no calibrate");
                      const auto atCalibrate = ms::resolvePress(clinician, gatedArea.x + 1, gatedArea.y + 1, asClinician);
                      checks.expect(atCalibrate.has_value() && atCalibrate->has_value() && (*atCalibrate)->nodeId == "next-item", "what answers there is its own control");
                      for (const ms::NodeRect area : {applyArea, haltArea}) {
                          checks.expect(resolves(service, area, asService) && resolves(clinician, area, asClinician), "an ungated control and the critical one answer for both");
                      }
                      checks.expect(!service.validate().has_value() == false && service.find("halt") != nullptr, "halt is in both");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register failsClosed{
    "A variant takes no press, key or frame while the host states no role, or another one",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-fails-closed")
            .Given("the service variant", [] {})
            .When("it is worked with no role, the other role, a near spelling and its own", [] {})
            .Then("only its own role works it",
                  [] {
                      mdux::spec::Checks checks;
                      const std::array<std::string_view, 5> wrong{"", "clinician", "Service", "servic", "service2"};
                      for (const std::string_view stated : wrong) {
                          const auto locks = stated.empty() ? ms::LockBinding::unbound(service) : asRole(service, stated);
                          for (const ms::NodeRect area : {applyArea, haltArea, gatedArea}) {
                              checks.expect(!resolves(service, area, locks), std::format("'{}' presses nothing", stated));
                          }
                          checks.expect(ms::roleRefused(service, locks) && ms::suppressedByLock(service, locks) && ms::lockout(service, locks) == ms::Lockout::Locked,
                                        std::format("'{}' is refused and locks every gesture out", stated));
                      }
                      checks.expect(!ms::roleRefused(service, asRole(service, "service")), "its own role is not refused");
                      checks.expect(ms::lockout(service, asRole(service, "service")) == ms::Lockout::NoLock, "and locks nothing out");
                      checks.expect(!ms::roleRefused(service, ms::LockBinding{}) == false, "a default binding states no role");
                      ms::ScreenPackage plain = service;
                      plain.role              = {};
                      plain.roles             = {};
                      plain.nodes             = std::span<const ms::CompiledNode>{serviceNodes}.first(2);
                      checks.expect(!ms::roleRefused(plain, ms::LockBinding::unbound(plain)), "a screen that is no variant needs no role");

                      // Keys: nothing is focused or committed.
                      ms::KeyboardOperator keys;
                      keys.focusNext(service, ms::LockBinding::unbound(service), {}, {}, {}, {});
                      checks.expect(keys.focused().empty(), "no focus without a role");
                      keys.focusNext(service, asRole(service, "service"), {}, {}, {}, {});
                      checks.expect(!keys.focused().empty(), "focus with its own role");
                      keys.focusNext(service, asRole(service, "clinician"), {}, {}, {}, {});
                      checks.expect(keys.focused().empty(), "a change of role drops the focus");
                      keys.focus(service, "apply", asRole(service, "service"), {}, {}, {}, {});
                      checks.expect(keys.focused() == "apply", "focus is given again");
                      keys.focus(service, "apply", asRole(service, "service").operatingAs("clinician"), {}, {}, {}, {});
                      checks.expect(keys.focused().empty(), "and ends when the host states another role beside the same package");
                      keys.focus(service, "apply", asRole(service, "service"), {}, {}, {}, {});
                      const auto pressed = keys.enterDown(service, {.kind = ms::KeyKind::Down, .key = ms::KeyCode::Commit}, ms::LockBinding::unbound(service), {}, {}, {}, {}, {});
                      checks.expect(!pressed.has_value() && keys.focused().empty(), "Enter asks nothing without a role");

                      // Gestures that outlive a role change are ended through the lockout.
                      ms::PressAction repeating{.nodeId = "apply", .requirement = "SRS-A"};
                      repeating.repeat = {.delayMs = 500, .intervalMs = 100};
                      ms::HeldRepeat held;
                      checks.expect(held.press(repeating, 0, ms::Lockout::NoLock).has_value() && held.advance(500, ms::lockout(service, asRole(service, "service"))).has_value(), "it repeats under its role");
                      checks.expect(!held.advance(700, ms::lockout(service, asRole(service, "clinician"))).has_value() && !held.holding(), "a role change ends the hold");
                      ms::ConfirmGate confirm;
                      confirm.keyDown(service, "halt", {.lockout = ms::lockout(service, ms::LockBinding::unbound(service)), .screen = service.id}, 0);
                      checks.expect(confirm.view().phase == ms::ConfirmPhase::Idle, "no confirmation starts without a role");
                      checks.raise();
                  })
            .Execute();
    }};

// A role variant that also holds a ScreenLock: a role not stated is not an engaged lock (#550). The gate takes the input
// and ends what it holds, but never begins or finishes an unlock gesture, even where the lock's own slot is open.
constexpr ms::NodeRect lockArea{.x = 0, .y = 80, .width = 320, .height = 160};
constexpr std::array<ms::CompiledNode, 2> lockedNodes{
    apply,
    ms::CompiledNode{.id      = "guard",
                     .bounds  = lockArea,
                     .payload = ms::ScreenLockSpec{.requirement = "SRS-LK", .source = "ui.lock", .labelKey = "STR-A", .mode = ms::LockMode::Lock,
                                                   .unlock = ms::UnlockGesture::HoldToUnlock, .holdMs = 2000}}};
const ms::ScreenPackage guarded = [] {
    ms::ScreenPackage package = variant("guarded-service", "service", lockedNodes);
    package.surfaceHeight     = 240;
    return package;
}();

const mdux::spec::Register lockGate{
    "A role not stated is taken whole by the lock gate: no unlock gesture begins or ends under it, open lock or not",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-lock-gate")
            .Given("a role variant holding a ScreenLock", [] {})
            .When("a hold is made as no role, as another role, as its own, and the role changes under it", [] {})
            .Then("it unlocks only when its own role is stated throughout",
                  [] {
                      mdux::spec::Checks checks;
                      const ms::LockContext here{.screen = guarded.id, .locale = "en-US"};
                      const ms::NodeRect    handle = ms::lockControlArea(lockArea);
                      const auto            at     = ms::PointerEvent{.kind = ms::PointerKind::Down, .x = static_cast<mdux::core::Px>(handle.x + handle.width / 2),
                                                                     .y = static_cast<mdux::core::Px>(handle.y + handle.height / 2)};
                      auto                  upAt   = at;
                      upAt.kind                    = ms::PointerKind::Up;
                      // A binding views its slots, so both states are held here for as long as any binding is.
                      const std::array<ms::LockSlot, 1> lockedSlots{{{.nodeId = "guard", .locked = true}}};
                      const std::array<ms::LockSlot, 1> openSlots{{{.nodeId = "guard", .locked = false}}};
                      const auto binding = [&](bool locked, std::string_view stated) {
                          auto made = ms::LockBinding::create(guarded, locked ? lockedSlots : openSlots).value();
                          return stated.empty() ? made : made.operatingAs(stated);
                      };
                      // A complete hold at `from`; the roles stated at the press, the advance and the release.
                      const auto hold = [&](bool locked, std::string_view atPress, std::string_view atAdvance, std::string_view atRelease) {
                          ms::LockGate gate;
                          static_cast<void>(gate.take(at, guarded, binding(locked, atPress), here, 1000));
                          gate.advance(guarded, binding(locked, atAdvance), here, 3000);
                          const auto released = gate.take(upAt, guarded, binding(locked, atRelease), here, 3010);
                          return released.unlock.has_value();
                      };
                      checks.expect(hold(true, "service", "service", "service"), "its own role, locked, unlocks");
                      for (const bool locked : {true, false}) {
                          checks.expect(!hold(locked, "", "", ""), std::format("no role stated asks nothing (locked {})", locked));
                          checks.expect(!hold(locked, "clinician", "clinician", "clinician"), std::format("another role asks nothing (locked {})", locked));
                      }
                      checks.expect(!hold(true, "service", "service", ""), "a role that goes before the release ends the hold");
                      checks.expect(!hold(true, "service", "clinician", "service"), "a role that wavers at the advance ends the hold");
                      checks.expect(!hold(true, "", "service", "service"), "a press made with no role does not become a hold when the role arrives");
                      // What the gate takes is the whole of it.
                      ms::LockGate gate;
                      const auto   taken = gate.take(at, guarded, binding(false, ""), here, 0);
                      checks.expect(taken.taken && !taken.unlock.has_value(), "an open lock with no role still takes the press");
                      const auto freed = gate.take(upAt, guarded, binding(false, ""), here, 20);
                      checks.expect(freed.taken && !freed.unlock.has_value(), "and its release");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register products{
    "A product is one role's: its id ends in the role it states",
    "evidence-unit",
    [] {
        return speclab::Test("medui-role-product")
            .Given("a product of two screens", [] {})
            .When("it states a role", [] {})
            .Then("only a well formed one is consistent",
                  [] {
                      mdux::spec::Checks checks;
                      const std::array<std::string_view, 1> screens{"home"};
                      const auto build = [&](std::string_view id, std::string_view role) {
                          return ms::ProductPackage{.id = id, .start = "home", .screens = screens, .role = role};
                      };
                      checks.expect(build("shell", "").consistent(), "a product with no role is as it was");
                      checks.expect(build("shell-service", "service").consistent(), "a product ending in its role");
                      checks.expect(!build("shell", "service").consistent(), "an id that does not end in the role");
                      checks.expect(!build("shellservice", "service").consistent(), "no hyphen");
                      checks.expect(!build("-service", "service").consistent(), "an id that is only the role");
                      checks.expect(!build("shell-Service", "Service").consistent(), "a role with a capital");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
