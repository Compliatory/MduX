// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// MduX — tests/medui
// Role: BDD scenarios for the required-slot list a screen recipe declares with `[snapshot]` (issue #437).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-094 Frame snapshot identity and the frame boundary
// LLM: slotKindOf() and hasQuality() are two spellings of "shows a bound value", held together here over every
//      committed screen. A component that starts to show one must reach both, or its node is silently not required.

import std;
import speclab;
import mdux.medui.cost;
import mdux.medui.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.medui.emit;
import mdux.tools.medui.package;

#include "../framework/SpecLabBridge.hpp"
#include "../framework/TemporaryDirectory.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace ms  = mdux::medui;
namespace cli = mdux::tools::cli;
using speclab::core::Assertions;

struct Compiled {
    std::vector<cli::Diagnostic>      diagnostics;
    std::optional<md::CompileOutputs> outputs;

    [[nodiscard]] std::string first() const {
        return diagnostics.empty() ? std::string{"<none>"} : diagnostics.front().code + " " + diagnostics.front().message;
    }
};

[[nodiscard]] std::string readText(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "{} opens", path.generic_string());
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// Compiles the committed screen `id` with `extra` appended to its recipe.
[[nodiscard]] Compiled compileWith(std::string_view id, std::string_view extra) {
    const std::filesystem::path repo{MDUX_REPO_ROOT};
    const std::string           recipeText = readText(repo / "recipes/screen" / std::format("{}.toml", id)) + std::string{extra};
    const std::string           recipePath = std::format("virtual/{}.toml", id);

    Compiled   result;
    const auto recipe = md::parseRecipe(recipeText, recipePath, result.diagnostics);
    if (!recipe.has_value()) {
        return result;
    }
    const mdux::tools::InputReader reader = [](const std::filesystem::path& path) {
        return md::readFile(path);
    };
    result.outputs = md::run(*recipe, recipePath, std::as_bytes(std::span{recipeText}), repo, result.diagnostics, nullptr, reader);
    return result;
}

constexpr std::string_view required = "\n[snapshot]\nrequired = true\n";

/// The list `validate()` accepts for `package`, written by hand rather than by the function under test.
[[nodiscard]] std::vector<ms::RequiredSlot> expectedSlots(const ms::ScreenPackage& package) {
    std::vector<ms::RequiredSlot> slots;
    for (const ms::CompiledNode& node : package.nodes) {
        if (const auto kind = ms::slotKindOf(node.payload); kind.has_value()) {
            slots.push_back({.nodeId = node.id, .kind = *kind});
        }
    }
    return slots;
}

const mdux::spec::Register declaredList{
    "a screen recipe that requires a snapshot compiles the closed list of its value-reading nodes",
    "unit",
    [] {
        return speclab::Test("snapshot-slots-declared")
            .Given("the committed endoscope monitor, whose recipe declares a snapshot table", [] {})
            .When("it is compiled", [] {})
            .Then("the package lists a slot for each node that reads a bound value, in node order, and reads back the same",
                  [] {
                      mdux::spec::Checks checks;
                      const Compiled     compiled = compileWith("endoscope-monitor", "");
                      Assertions::require(compiled.outputs.has_value(), "the screen compiles: {}", compiled.first());
                      checks.expect(compiled.outputs->packageJson.contains("\"requiredSlots\": ["), "the package states the list");
                      checks.expect(compiled.outputs->packageJson == readText(std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/endoscope-monitor/package.json"),
                                    "the bytes are the committed ones");

                      const md::PackageReadResult read = md::readPackage(compiled.outputs->packageJson, "package.json");
                      Assertions::require(read.ok(), "the package reads back");
                      const ms::ScreenPackage package = read.document.package();
                      Assertions::require(!package.requiredSlots.empty(), "the list is not empty");
                      checks.expect(std::ranges::equal(package.requiredSlots, expectedSlots(package)), "the list is the screen's value-reading nodes");
                      checks.expect(package.validate().has_value(), "the package is valid");
                      checks.expect(md::writePackage(package) == compiled.outputs->packageJson, "writing what was read gives the same bytes");

                      // The monitor shows a clock, a numeric reading, a status and a trace; each takes its own binding.
                      const auto kindOf = [&](bool (*holds)(const ms::NodePayload&)) -> std::optional<ms::SlotKind> {
                          for (const ms::CompiledNode& node : package.nodes) {
                              if (holds(node.payload)) {
                                  const auto found = std::ranges::find(package.requiredSlots, node.id, &ms::RequiredSlot::nodeId);
                                  return found == package.requiredSlots.end() ? std::nullopt : std::optional{found->kind};
                              }
                          }
                          return std::nullopt;
                      };
                      const auto is = []<typename Spec>() {
                          return +[](const ms::NodePayload& payload) { return std::holds_alternative<Spec>(payload); };
                      };
                      checks.expect(kindOf(is.operator()<ms::ClockSpec>()) == ms::SlotKind::Time, "the clock reads the snapshot's time");
                      checks.expect(kindOf(is.operator()<ms::NumericDisplaySpec>()) == ms::SlotKind::Reading, "the numeric display reads a reading");
                      checks.expect(kindOf(is.operator()<ms::SignalTraceSpec>()) == ms::SlotKind::Signal, "the trace reads a signal");
                      checks.expect(!kindOf(is.operator()<ms::ButtonSpec>()).has_value() && !kindOf(is.operator()<ms::LabelSpec>()).has_value(),
                                    "a button and a label read nothing");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register untouchedWithout{
    "a screen recipe without a snapshot table compiles no required-slot list",
    "unit",
    [] {
        return speclab::Test("snapshot-slots-absent")
            .Given("the committed trend panel, whose recipe declares none", [] {})
            .When("it is compiled", [] {})
            .Then("the package has no list and is byte for byte the committed one",
                  [] {
                      mdux::spec::Checks checks;
                      const Compiled     compiled = compileWith("trend-panel", "");
                      Assertions::require(compiled.outputs.has_value(), "the screen compiles: {}", compiled.first());
                      checks.expect(!compiled.outputs->packageJson.contains("requiredSlots"), "no list is written");
                      const std::string committed = readText(std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/trend-panel/package.json");
                      checks.expect(compiled.outputs->packageJson == committed, "the bytes are the committed ones");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register refusedTables{
    "a snapshot table that requires nothing is refused",
    "unit",
    [] {
        return speclab::Test("snapshot-slots-refused-tables")
            .Given("recipes whose snapshot table is false, has no member, or is on a screen that reads no bound value", [] {})
            .When("each is compiled", [] {})
            .Then("each is refused with a recipe diagnostic that names the table",
                  [] {
                      mdux::spec::Checks checks;
                      const auto refused = [&](std::string_view id, std::string_view table, std::string_view what) {
                          const Compiled compiled = compileWith(id, table);
                          const bool     named    = std::ranges::any_of(compiled.diagnostics, [](const cli::Diagnostic& d) { return d.message.contains("[snapshot]") || d.fixHint.contains("[snapshot]"); });
                          checks.expect(!compiled.outputs.has_value() && named, std::format("{} is refused, got {}", what, compiled.first()));
                      };
                      refused("trend-panel", "\n[snapshot]\nrequired = false\n", "a table that says false");
                      refused("trend-panel", "\n[snapshot]\n", "a table with no member");
                      // The button panel holds buttons, a group and a stepper: nothing a host binds a measured value to.
                      refused("button-panel", required, "a screen on which no node reads a bound value");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register inconsistentLists{
    "a package whose required-slot list is not its own value-reading nodes is refused",
    "unit",
    [] {
        return speclab::Test("snapshot-slots-inconsistent")
            .Given("the compiled list of the endoscope monitor", [] {})
            .When("a slot is dropped, renamed, given another binding, repeated or reordered", [] {})
            .Then("validate refuses each package",
                  [] {
                      mdux::spec::Checks checks;
                      const Compiled     compiled = compileWith("endoscope-monitor", "");
                      Assertions::require(compiled.outputs.has_value(), "the screen compiles: {}", compiled.first());
                      const md::PackageReadResult read = md::readPackage(compiled.outputs->packageJson, "package.json");
                      Assertions::require(read.ok(), "the package reads back");
                      const ms::ScreenPackage             package = read.document.package();
                      const std::vector<ms::RequiredSlot> good{package.requiredSlots.begin(), package.requiredSlots.end()};
                      Assertions::require(good.size() >= 2, "the monitor has at least two slots, got {}", good.size());

                      const auto refused = [&](std::vector<ms::RequiredSlot> slots, std::string_view what) {
                          ms::ScreenPackage changed = package;
                          changed.requiredSlots     = slots;
                          const auto result         = changed.validate();
                          checks.expect(!result.has_value() && result.error() == ms::SchemaError::RequiredSlotsInconsistent, std::format("{} is refused", what));
                      };
                      std::vector<ms::RequiredSlot> changed = good;
                      changed.pop_back();
                      refused(changed, "a list with a slot dropped");
                      changed = good;
                      changed.front().nodeId = "no-such-node";
                      refused(changed, "a list naming a node the screen does not hold");
                      changed = good;
                      changed.front().kind = changed.front().kind == ms::SlotKind::Patient ? ms::SlotKind::Reading : ms::SlotKind::Patient;
                      refused(changed, "a list naming another binding");
                      changed = good;
                      changed.push_back(good.back());
                      refused(changed, "a list with a slot repeated");
                      changed = good;
                      std::swap(changed.front(), changed.back());
                      refused(changed, "a list out of node order");

                      // A button is no value: a list that requires one is not this screen's either.
                      const auto button = std::ranges::find_if(package.nodes, [](const ms::CompiledNode& node) { return std::holds_alternative<ms::ButtonSpec>(node.payload); });
                      Assertions::require(button != package.nodes.end(), "the monitor has a button");
                      changed = good;
                      changed.push_back({.nodeId = button->id, .kind = ms::SlotKind::Reading});
                      refused(changed, "a list requiring a node that reads no value");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register emittedList{
    "mdux-screenemit emits the required-slot list of a package that states one",
    "unit",
    [] {
        return speclab::Test("snapshot-slots-emitted")
            .Given("the committed endoscope monitor, which declares a snapshot table, and the committed trend panel, which does not", [] {})
            .When("each is rendered to C++", [] {})
            .Then("the first defines and names the list, and the second does not mention it",
                  [] {
                      mdux::spec::Checks checks;
                      const Compiled     compiled = compileWith("endoscope-monitor", "");
                      Assertions::require(compiled.outputs.has_value(), "the screen compiles: {}", compiled.first());
                      mdux::test::TemporaryDirectory root{"mdux-meduic-snapshot-slots"};
                      std::vector<cli::Diagnostic>   diagnostics;
                      const std::filesystem::path    bundle = root.path() / "endoscope-monitor";
                      Assertions::require(md::write(*compiled.outputs, bundle, diagnostics), "the bundle is written");
                      const auto emitted = md::renderScreen(bundle / "package.json", diagnostics);
                      Assertions::require(emitted.has_value(), "the bundle renders");
                      for (const std::string* source : {&emitted->moduleSource, &emitted->headerSource}) {
                          checks.expect(source->contains("inline constexpr mdux::medui::RequiredSlot requiredSlots[] = {"), "the list is defined");
                          checks.expect(source->contains(".requiredSlots = requiredSlots,"), "the package names it");
                          checks.expect(source->contains(".kind = mdux::medui::SlotKind::Time}"), "a slot spells its binding");
                      }
                      const auto plain = md::renderScreen(std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen/trend-panel/package.json", diagnostics);
                      Assertions::require(plain.has_value(), "the committed bundle renders");
                      checks.expect(!plain->moduleSource.contains("requiredSlots") && !plain->headerSource.contains("requiredSlots"), "a screen without a list keeps its emission");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register sameSetAsQuality{
    "every committed screen node reads a bound value exactly when it shows a data quality or is a table",
    "unit",
    [] {
        return speclab::Test("snapshot-slots-match-quality")
            .Given("every committed screen package", [] {})
            .When("each node is asked for its slot kind and for whether it shows a data quality", [] {})
            .Then("the two agree on every node, and every slot kind but one is met",
                  [] {
                      mdux::spec::Checks                  checks;
                      std::array<bool, ms::slotKindCount> met{};
                      std::size_t                         screens = 0;
                      for (const auto& entry : std::filesystem::directory_iterator{std::filesystem::path{MDUX_REPO_ROOT} / "generated/screen"}) {
                          const std::filesystem::path path = entry.path() / "package.json";
                          if (!std::filesystem::exists(path)) {
                              continue;
                          }
                          const md::PackageReadResult read = md::readPackage(readText(path), path.generic_string());
                          Assertions::require(read.ok(), "{} reads", path.generic_string());
                          ++screens;
                          for (const ms::CompiledNode& node : read.document.package().nodes) {
                              const auto kind  = ms::slotKindOf(node.payload);
                              const bool value = ms::hasQuality(node.payload) || std::holds_alternative<ms::TableSpec>(node.payload);
                              checks.expect(kind.has_value() == value, std::format("{} of {} agrees", node.id, entry.path().filename().generic_string()));
                              if (kind.has_value()) {
                                  met[static_cast<std::size_t>(*kind)] = true;
                              }
                          }
                      }
                      checks.expect(screens > 50, std::format("the committed screens were read, got {}", screens));
                      for (std::size_t index = 0; index < ms::slotKindCount; ++index) {
                          const auto kind = static_cast<ms::SlotKind>(index);
                          checks.expect(ms::slotKindFromWire(ms::toWire(kind)) == kind, std::format("{} spells itself", ms::toWire(kind)));
                          checks.expect(met[index], std::format("a committed screen holds a {} slot", ms::toWire(kind)));
                      }
                      checks.expect(!ms::slotKindFromWire("reading").has_value() && !ms::slotKindFromWire("").has_value(), "another spelling is no kind");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
