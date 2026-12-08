// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tests/verify_ui
// Role: BDD scenarios for the rendered text contrast check of mdux-verify-ui (issues #428, #445).
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-033 Declared text contrast minima
// LLM: The #428 colours are the ones measured in that issue's frames, painted into a buffer; the end-to-end scenario
//      compiles a legible-by-declaration but unreadable screen and renders it on a real device.

import std;
import speclab;
import mdux.core.units;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.input;
import mdux.tools.medui.compile;
import mdux.tools.verify.driver;
import mdux.verify;

#include "../framework/SpecLabBridge.hpp"
#include "../framework/TemporaryDirectory.hpp"

namespace {

namespace md  = mdux::tools::medui;
namespace mv  = mdux::verify;
namespace ms  = mdux::medui;
namespace cli = mdux::tools::cli;
namespace vu  = mdux::tools::verify;
using mdux::core::ColorRgba8;
using speclab::core::Assertions;

[[nodiscard]] std::filesystem::path repoRoot() {
    return std::filesystem::path{MDUX_REPO_ROOT};
}

[[nodiscard]] std::string contentsOf(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    Assertions::require(static_cast<bool>(in), "{} could not be opened", path.generic_string());
    return std::string{std::istreambuf_iterator<char>{in}, {}};
}

/// Measures the committed `STR-EM-FREEZE` run painted in `ink` over `ground`, as a frame would hold it.
[[nodiscard]] std::optional<vu::MeasuredContrast> measured(ColorRgba8 ground, ColorRgba8 ink) {
    const auto font = mdux::font::FontPackage::parse(contentsOf(repoRoot() / "generated/font/dejavu-ui/package.json"));
    const auto text = mdux::text::TextPackage::parse(contentsOf(repoRoot() / "generated/text/endoscope-monitor-en-us/package.json"));
    Assertions::require(font.has_value() && text.has_value(), "the committed packages parse");
    const std::string atlas = contentsOf(repoRoot() / "generated/font/dejavu-ui/atlas.bin");
    const std::string runs  = contentsOf(repoRoot() / "generated/text/endoscope-monitor-en-us/runs.bin");
    const auto*       run   = text->find("STR-EM-FREEZE");
    Assertions::require(run != nullptr, "the run is committed");

    constexpr mdux::core::Px width  = 160;
    constexpr mdux::core::Px height = 40;
    const ms::CompiledNode   node{.id = "freeze", .bounds = {.x = 0, .y = 0, .width = width, .height = height}, .payload = ms::LabelSpec{.textKey = "STR-EM-FREEZE", .colorToken = "Theme.Colors.Title"}};
    const auto               records     = std::as_bytes(std::span{runs}).subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength));
    const auto               expectation = mv::TextExpectation::createSynthetic(node, mv::RenderScope::forLocale("en-US"), records, *font, std::as_bytes(std::span{atlas}), ground);
    Assertions::require(expectation.has_value(), "the expectation is constructible");

    std::vector<ColorRgba8> pixels(static_cast<std::size_t>(width * height), ground);
    for (std::size_t index = 0; index < expectation->glyphCount(); ++index) {
        const auto placed = expectation->glyph(index);
        if (!placed.has_value()) {
            continue;
        }
        for (mdux::core::Px dy = 0; dy < placed->rect.height; ++dy) {
            for (mdux::core::Px dx = 0; dx < placed->rect.width; ++dx) {
                if (const std::uint8_t coverage = expectation->coverage(*placed, dx, dy); coverage != 0) {
                    pixels[static_cast<std::size_t>((placed->rect.y + dy) * width + placed->rect.x + dx)] = mv::blend(ground, ink, coverage);
                }
            }
        }
    }
    const auto frame = mv::FramebufferView::createPacked(pixels, width, height);
    Assertions::require(frame.has_value(), "the buffer is a framebuffer");
    return vu::measureTextContrast(*frame, *expectation);
}

[[nodiscard]] std::size_t centi(const std::optional<vu::MeasuredContrast>& value) {
    return value.has_value() ? static_cast<std::size_t>(value->ratio * 100.0) : 0;
}

}  // namespace

const mdux::spec::Register renderedContrastMeasuresTheIssueFrames{
    "The rendered measurement reads the #428 frames as unreadable and a paired ink as readable",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-rendered-contrast-measurement")
            .Given("a run painted in the colours #428 measured, and in the ink ADR-032 pairs with a face", [] {})
            .When("the contrast is measured from the pixels", [] {})
            .Then("the first two fall far below 4.5:1 and the last meets it", [] {
                mdux::spec::Checks checks;
                const auto         freeze = measured({.r = 197, .g = 202, .b = 209, .a = 255}, {.r = 158, .g = 168, .b = 179, .a = 255});
                checks.expect(centi(freeze) == 146, std::format("the freeze label of #428 measures 1.46:1, got {}", centi(freeze)));
                const auto title = measured({.r = 0, .g = 0, .b = 0, .a = 255}, {.r = 26, .g = 31, .b = 41, .a = 255});
                checks.expect(centi(title) == 127, std::format("the Title label on the black surface measures 1.27:1, got {}", centi(title)));
                const auto paired = measured({.r = 158, .g = 168, .b = 179, .a = 255}, {.r = 26, .g = 31, .b = 41, .a = 255});
                checks.expect(centi(paired) >= 450, std::format("Title on Neutral is readable, got {}", centi(paired)));
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register renderedContrastFailsAnUnreadableScreen{
    "mdux-verify-ui fails a rendered text below its minimum, and refuses a text screen that declares none",
    "verify",
    [] {
        return speclab::Test("verify-ui-rendered-contrast-run")
            .Given("a screen with a Neutral label on the light ground, compiled with a 1:1 minimum", [] {})
            .When("the production driver verifies it, then with 4.5:1, then without the declaration", [] {})
            .Then("it passes its own declaration, fails 4.5:1 as VUI013 and is refused as VUI014", [] {
                mdux::spec::Checks             checks;
                mdux::test::TemporaryDirectory root{"mdux-verify-ui-contrast"};
                const std::string source = "Screen FaintLabel {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 400px, 100px;\n"
                                           "    Label { id: faint; width: 240px; height: 40px; text: t(\"STR-EM-TITLE\"); color: Theme.Colors.Neutral; }\n}\n";
                const std::string recipeText =
                    "[package]\nid = \"faint-label\"\nsource = \"virtual/FaintLabel.medui\"\nsurfaceWidth = 400\nsurfaceHeight = 100\n\n"
                    "[budget]\nmaxVertices = 1024\nmaxIndices = 1536\nmaxCommands = 16\n\n"
                    "[contrast]\ntextCentiRatio = 100\nsafetyCriticalCentiRatio = 100\n\n[panel]\npixelPitchMicrometres = 2000\n\n[viewing]\ndistanceMillimetres = 100\n\n"
                    "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/endoscope-monitor-en-us/package.json\", "
                    "\"generated/text/endoscope-monitor-fr-fr/package.json\", \"generated/text/endoscope-monitor-ru-ru/package.json\", "
                    "\"generated/text/endoscope-monitor-vi-vn/package.json\"]\n";
                std::vector<cli::Diagnostic> diagnostics;
                const auto                   recipe = md::parseRecipe(recipeText, "virtual/faint-label.toml", diagnostics);
                Assertions::require(recipe.has_value(), "the recipe parses");
                const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                    if (path.generic_string().ends_with("virtual/FaintLabel.medui")) {
                        const auto bytes = std::as_bytes(std::span{source});
                        return std::vector<std::byte>{bytes.begin(), bytes.end()};
                    }
                    return md::readFile(path);
                };
                const auto outputs = md::run(*recipe, "virtual/faint-label.toml", std::as_bytes(std::span{recipeText}), repoRoot(), diagnostics, nullptr, reader);
                Assertions::require(outputs.has_value(), "the screen compiles at 1:1");
                const std::filesystem::path bundle = root.path() / "screen" / "faint-label";
                Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");

                const vu::RunResult declared = vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                if (declared.state == vu::RunState::NoRenderDevice) {
                    checks.expect(false, "a device rendered the committed screens at bake time but is unavailable now");
                    checks.raise();
                    return;
                }
                checks.expect(declared.state == vu::RunState::Passed, "every check but contrast holds, and 1:1 is met");
                const vu::RunResult strict = vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated", .minContrast = 4.5});
                checks.expect(strict.state == vu::RunState::ChecksFailed, "the faint label fails 4.5:1");
                checks.expect(std::ranges::any_of(strict.diagnostics,
                                                  [](const cli::Diagnostic& d) {
                                                      return d.code == "VUI013" && d.message.contains("'faint'") && d.message.contains("rendered frame");
                                                  }),
                              "VUI013 names the node and says the frame was measured");

                std::filesystem::remove(bundle / "report.json");
                const vu::RunResult undeclared = vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                checks.expect(undeclared.state == vu::RunState::CouldNotRun
                                  && std::ranges::any_of(undeclared.diagnostics, [](const cli::Diagnostic& d) { return d.code == "VUI014"; }),
                              "a text screen with no declared minimum is not verified against a default");

                // A clock has no text key, and is text all the same.
                const std::string clockSource =
                    "Screen FaintLabel {\n    layout: Vertical { spacing: 0px; padding: 0px; }\n    surface: 400px, 100px;\n"
                    "    Clock { id: wall-clock; width: 240px; height: 40px; format: TimeSeconds; }\n}\n";
                const mdux::tools::InputReader clockReader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                    if (path.generic_string().ends_with("virtual/FaintLabel.medui")) {
                        const auto bytes = std::as_bytes(std::span{clockSource});
                        return std::vector<std::byte>{bytes.begin(), bytes.end()};
                    }
                    return md::readFile(path);
                };
                const auto clock = md::run(*recipe, "virtual/faint-label.toml", std::as_bytes(std::span{recipeText}), repoRoot(), diagnostics, nullptr, clockReader);
                Assertions::require(clock.has_value(), "the clock screen compiles");
                const std::filesystem::path clockBundle = root.path() / "clock-only" / "faint-label";
                Assertions::require(md::write(*clock, clockBundle, diagnostics), "the clock bundle is written");
                std::filesystem::remove(clockBundle / "report.json");
                const vu::RunResult unclocked = vu::run(clockBundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                checks.expect(std::ranges::any_of(unclocked.diagnostics, [](const cli::Diagnostic& d) { return d.code == "VUI014"; }),
                              "a screen whose only text is dynamic needs a declared minimum too");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register aRangeValueIsMeasuredAsDrawn{
    "mdux-verify-ui measures a range control's value, which no text key names (#450)",
    "verify",
    [] {
        return speclab::Test("verify-ui-range-contrast")
            .Given("the committed range-panel bundle", [] {})
            .When("it is verified at its declared minima, then at 21:1", [] {})
            .Then("the first passes and the second names each range control",
                  [] {
                      mdux::spec::Checks          checks;
                      const std::filesystem::path bundle = repoRoot() / "generated" / "screen" / "range-panel";
                      const vu::RunResult         held   = vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                      checks.expect(held.state == vu::RunState::Passed, "the committed screen passes");
                      const vu::RunResult strict = vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated", .minContrast = 21.0});
                      for (const std::string_view node : {"'pressure-limit'", "'flow-rate'", "'alarm-band'"}) {
                          checks.expect(std::ranges::any_of(strict.diagnostics,
                                                            [&](const cli::Diagnostic& d) {
                                                                return d.code == "VUI013" && d.message.contains(node) && d.message.contains("the value measures");
                                                            }),
                                        std::format("{} is measured", node));
                      }
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register aSymbolIsMeasuredAsDrawn{
    "The rendered check measures a symbol's rectangles against what surrounds them (#448)",
    "evidence-unit",
    [] {
        return speclab::Test("verify-ui-icon-contrast")
            .Given("a 4x4 node whose symbol covers its left half", [] {})
            .When("it is painted visibly, then not at all", [] {})
            .Then("the first measures high and the second 1:1",
                  [] {
                      mdux::spec::Checks                        checks;
                      static constexpr std::array<ms::IconRect, 1> half{ms::IconRect{.x = 0, .y = 0, .width = 2, .height = 4}};
                      const ms::IconSpec                           icon{.iconId = "half", .colorToken = "Theme.Colors.Title", .rects = half};
                      const ms::NodeRect                           node{.x = 0, .y = 0, .width = 4, .height = 4};
                      const ColorRgba8                             white{.r = 255, .g = 255, .b = 255, .a = 255};
                      const ColorRgba8                             black{.r = 0, .g = 0, .b = 0, .a = 255};

                      std::vector<ColorRgba8> pixels(16, white);
                      const auto              measure = [&] {
                          const auto frame = mv::FramebufferView::createPacked(pixels, 4, 4);
                          Assertions::require(frame.has_value(), "the buffer forms a frame");
                          return vu::measureIconContrast(*frame, node, icon, white, black);
                      };
                      const auto blank = measure();
                      checks.expect(blank.has_value() && blank->ratio < 1.01, "an undrawn symbol measures 1:1");
                      for (std::size_t y = 0; y < 4; ++y) {
                          pixels[y * 4]     = black;
                          pixels[y * 4 + 1] = black;
                      }
                      const auto drawn = measure();
                      checks.expect(drawn.has_value() && drawn->ratio > 20.9 && drawn->ink == black && drawn->ground == white,
                                    "a drawn one measures its two colours");
                      // Fewer than half of its pixels painted over in the ground's colour.
                      pixels[0]            = white;
                      const auto obscured = measure();
                      checks.expect(obscured.has_value() && obscured->ratio < 1.01, "one missing pixel of the symbol fails it");
                      // Painted over in a colour that contrasts with the ground all the same.
                      pixels[0]               = ColorRgba8{.r = 0, .g = 0, .b = 128, .a = 255};
                      const auto overpainted = measure();
                      checks.expect(overpainted.has_value() && overpainted->ratio > 4.5 && overpainted->repainted, "an overpaint is not the symbol");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register renderedScaleNumbers{
    "mdux-verify-ui fails a scale whose numbers are painted over",
    "verify",
    [] {
        return speclab::Test("verify-ui-rendered-scale-numbers")
            .Given("a numbered scale alone, and the same under a bar filled across its numbers", [] {})
            .When("the production driver verifies both", [] {})
            .Then("the first passes and the second is refused as VUI013 naming the scale", [] {
                mdux::spec::Checks             checks;
                mdux::test::TemporaryDirectory root{"mdux-verify-ui-scale"};
                const auto                     verified = [&](std::string_view id, std::string_view name, std::string_view over) {
                    const std::string source = std::format(
                        "Screen {} {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 60px;\n"
                        "    @safety_critical(cv_check: [Bounds])\n"
                        "    ProgressBar {{ id: anchor; width: 400px; height: 20px; source: \"A\"; requirement: \"REQ-1\"; min: 0; max: 100; color: Theme.Colors.Title; }}\n"
                        "    Overlay {{ id: o; width: 400px; height: 40px;\n"
                        "        Scale {{ id: s; width: 400px; height: 40px; min: 0; max: 100; major_step: 50; minor_step: 10; shape: Linear; labels: Major; "
                        "color: Theme.Colors.Title; }}\n{}    }}\n}}\n",
                        name,
                        over);
                    const std::string recipeText = std::format(
                        "[package]\nid = \"{}\"\nsource = \"virtual/Numbered.medui\"\nsurfaceWidth = 400\nsurfaceHeight = 60\n\n"
                        "[budget]\nmaxVertices = 2048\nmaxIndices = 3072\nmaxCommands = 32\n\n"
                        "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n[panel]\npixelPitchMicrometres = 2000\n\n[viewing]\ndistanceMillimetres = 100\n\n"
                        "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/scalar-panel-en-us/package.json\", "
                        "\"generated/text/scalar-panel-fr-fr/package.json\", \"generated/text/scalar-panel-ru-ru/package.json\", "
                        "\"generated/text/scalar-panel-vi-vn/package.json\"]\n",
                        id);
                    std::vector<cli::Diagnostic> diagnostics;
                    const auto                   recipe = md::parseRecipe(recipeText, "virtual/numbered.toml", diagnostics);
                    Assertions::require(recipe.has_value(), "the recipe parses");
                    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                        if (path.generic_string().ends_with("virtual/Numbered.medui")) {
                            const auto bytes = std::as_bytes(std::span{source});
                            return std::vector<std::byte>{bytes.begin(), bytes.end()};
                        }
                        return md::readFile(path);
                    };
                    const auto outputs = md::run(*recipe, "virtual/numbered.toml", std::as_bytes(std::span{recipeText}), repoRoot(), diagnostics, nullptr, reader);
                    Assertions::require(outputs.has_value(), "the screen compiles: {}", diagnostics.empty() ? std::string{} : diagnostics.front().message);
                    const std::filesystem::path bundle = root.path() / "screen" / std::string{id};
                    Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");
                    return vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                };
                const vu::RunResult clear = verified("scale-clear", "ScaleClear", "");
                checks.expect(clear.state == vu::RunState::Passed,
                              std::format("the scale alone passes ({})", clear.diagnostics.empty() ? std::string{} : clear.diagnostics.front().message));
                const vu::RunResult covered = verified(
                    "scale-covered",
                    "ScaleCovered",
                    "        ProgressBar { id: p; width: 400px; height: 40px; source: \"S\"; min: 0; max: 100; color: Theme.Colors.Title; }\n");
                checks.expect(covered.state == vu::RunState::ChecksFailed && std::ranges::any_of(covered.diagnostics,
                                                                                                [](const cli::Diagnostic& d) {
                                                                                                    return d.code == "VUI013" && d.message.contains("'s'")
                                                                                                           && d.message.contains("painted over");
                                                                                                }),
                              "the covered number is refused");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register renderedMessage{
    "mdux-verify-ui renders a message and fails one that is painted over",
    "verify",
    [] {
        return speclab::Test("verify-ui-rendered-message")
            .Given("a message alone, and the same under a bar filled across it", [] {})
            .When("the production driver verifies both", [] {})
            .Then("the first passes and the second is refused as VUI013 naming the message", [] {
                mdux::spec::Checks             checks;
                mdux::test::TemporaryDirectory root{"mdux-verify-ui-message"};
                const auto                     verified = [&](std::string_view id, std::string_view name, std::string_view over) {
                    const std::string source = std::format(
                        "Screen {} {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 60px;\n"
                        "    @safety_critical(cv_check: [Bounds])\n"
                        "    ProgressBar {{ id: anchor; width: 400px; height: 20px; source: \"A\"; requirement: \"REQ-1\"; min: 0; max: 100; color: Theme.Colors.Title; }}\n"
                        "    Overlay {{ id: o; width: 400px; height: 40px;\n"
                        "        Message {{ id: m; width: 400px; height: 40px; source: \"M\"; text: t(\"MSG-LP-PENDING\"); color: Theme.Colors.Title; }}\n{}    }}\n}}\n",
                        name,
                        over);
                    const std::string recipeText = std::format(
                        "[package]\nid = \"{}\"\nsource = \"virtual/Worded.medui\"\nsurfaceWidth = 400\nsurfaceHeight = 60\n\n"
                        "[budget]\nmaxVertices = 2048\nmaxIndices = 3072\nmaxCommands = 32\n\n"
                        "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n[panel]\npixelPitchMicrometres = 2000\n\n[viewing]\ndistanceMillimetres = 100\n\n"
                        "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/locale-panel-en-us/package.json\", "
                        "\"generated/text/locale-panel-fr-fr/package.json\", \"generated/text/locale-panel-ru-ru/package.json\", "
                        "\"generated/text/locale-panel-vi-vn/package.json\"]\n\n[samples]\nnodes = [\"m\"]\nvalues = [\"5\"]\n",
                        id);
                    std::vector<cli::Diagnostic> diagnostics;
                    const auto                   recipe = md::parseRecipe(recipeText, "virtual/worded.toml", diagnostics);
                    Assertions::require(recipe.has_value(), "the recipe parses");
                    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                        if (path.generic_string().ends_with("virtual/Worded.medui")) {
                            const auto bytes = std::as_bytes(std::span{source});
                            return std::vector<std::byte>{bytes.begin(), bytes.end()};
                        }
                        return md::readFile(path);
                    };
                    const auto outputs = md::run(*recipe, "virtual/worded.toml", std::as_bytes(std::span{recipeText}), repoRoot(), diagnostics, nullptr, reader);
                    Assertions::require(outputs.has_value(), "the screen compiles: {}", diagnostics.empty() ? std::string{} : diagnostics.front().message);
                    const std::filesystem::path bundle = root.path() / "screen" / std::string{id};
                    Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");
                    return vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                };
                const vu::RunResult clear = verified("message-clear", "MessageClear", "");
                checks.expect(clear.state == vu::RunState::Passed,
                              std::format("the message alone passes ({})", clear.diagnostics.empty() ? std::string{} : clear.diagnostics.front().message));
                const vu::RunResult covered = verified(
                    "message-covered",
                    "MessageCovered",
                    "        ProgressBar { id: p; width: 400px; height: 40px; source: \"S\"; min: 0; max: 100; color: Theme.Colors.Title; }\n");
                checks.expect(covered.state == vu::RunState::ChecksFailed && std::ranges::any_of(covered.diagnostics,
                                                                                                [](const cli::Diagnostic& d) {
                                                                                                    return d.code == "VUI013" && d.message.contains("'m'")
                                                                                                           && d.message.contains("painted over");
                                                                                                }),
                              "the covered message is refused");
                checks.raise();
            })
            .Execute();
    }};

const mdux::spec::Register renderedSamples{
    "mdux-verify-ui draws a sampled reading and clock, and fails each when painted over",
    "verify",
    [] {
        return speclab::Test("verify-ui-rendered-samples")
            .Given("a reading and a 12-hour clock with declared samples, and the same under a bar", [] {})
            .When("the production driver verifies both", [] {})
            .Then("the first passes and the second is refused as VUI013 naming each", [] {
                mdux::spec::Checks             checks;
                mdux::test::TemporaryDirectory root{"mdux-verify-ui-samples"};
                const auto                     verified = [&](std::string_view id, std::string_view name, std::string_view over) {
                    const std::string source = std::format(
                        "Screen {} {{\n    layout: Vertical {{ spacing: 0px; padding: 0px; }}\n    surface: 400px, 100px;\n"
                        "    @safety_critical(cv_check: [Bounds])\n"
                        "    ProgressBar {{ id: anchor; width: 400px; height: 20px; source: \"A\"; requirement: \"REQ-1\"; min: 0; max: 100; color: Theme.Colors.Title; }}\n"
                        "    Overlay {{ id: o; width: 400px; height: 40px;\n"
                        "        NumericDisplay {{ id: n; width: 400px; height: 20px; source: \"N\"; requirement: \"REQ-2\"; template: \"TPL\"; color: Theme.Colors.Title; }}\n{}    }}\n"
                        "    Overlay {{ id: o2; width: 400px; height: 40px;\n"
                        "        Clock {{ id: m; width: 400px; height: 40px; format: Time12; }}\n{}    }}\n}}\n",
                        name,
                        over,
                        over.empty() ? std::string{} : std::string{"        ProgressBar { id: q; width: 400px; height: 40px; source: \"T\"; min: 0; max: 100; color: Theme.Colors.Title; }\n"});
                    const std::string recipeText = std::format(
                        "[package]\nid = \"{}\"\nsource = \"virtual/Worded.medui\"\nsurfaceWidth = 400\nsurfaceHeight = 100\n\n"
                        "[budget]\nmaxVertices = 2048\nmaxIndices = 3072\nmaxCommands = 32\n\n"
                        "[contrast]\ntextCentiRatio = 450\nsafetyCriticalCentiRatio = 455\n\n[panel]\npixelPitchMicrometres = 2000\n\n[viewing]\ndistanceMillimetres = 100\n\n"
                        "[text]\nfontPackage = \"generated/font/dejavu-ui/package.json\"\npackages = [\"generated/text/locale-panel-en-us/package.json\", "
                        "\"generated/text/locale-panel-fr-fr/package.json\", \"generated/text/locale-panel-ru-ru/package.json\", "
                        "\"generated/text/locale-panel-vi-vn/package.json\"]\n\n[samples]\nnodes = [\"n\"]\nvalues = [\"42\"]\nclock = \"2026-12-08T15:04:09\"\nclockColor = \"Theme.Colors.Title\"\n\n[numericTemplates]\nnames = [\"TPL\"]\nrenderings = [\"##\"]\n",
                        id);
                    std::vector<cli::Diagnostic> diagnostics;
                    const auto                   recipe = md::parseRecipe(recipeText, "virtual/worded.toml", diagnostics);
                    Assertions::require(recipe.has_value(), "the recipe parses");
                    const mdux::tools::InputReader reader = [&](const std::filesystem::path& path) -> std::optional<std::vector<std::byte>> {
                        if (path.generic_string().ends_with("virtual/Worded.medui")) {
                            const auto bytes = std::as_bytes(std::span{source});
                            return std::vector<std::byte>{bytes.begin(), bytes.end()};
                        }
                        return md::readFile(path);
                    };
                    const auto outputs = md::run(*recipe, "virtual/worded.toml", std::as_bytes(std::span{recipeText}), repoRoot(), diagnostics, nullptr, reader);
                    Assertions::require(outputs.has_value(), "the screen compiles: {}", diagnostics.empty() ? std::string{} : diagnostics.front().message);
                    const std::filesystem::path bundle = root.path() / "screen" / std::string{id};
                    Assertions::require(md::write(*outputs, bundle, diagnostics), "the bundle is written");
                    return vu::run(bundle, vu::RunOptions{.artifactRoot = repoRoot() / "generated"});
                };
                const vu::RunResult clear = verified("samples-clear", "SamplesClear", "");
                checks.expect(clear.state == vu::RunState::Passed,
                              std::format("the two alone pass ({})", clear.diagnostics.empty() ? std::string{} : clear.diagnostics.front().message));
                const vu::RunResult covered = verified(
                    "samples-covered",
                    "SamplesCovered",
                    "        ProgressBar { id: p; width: 400px; height: 40px; source: \"S\"; min: 0; max: 100; color: Theme.Colors.Title; }\n");
                for (const std::string_view node : {"'n'", "'m'"}) {
                    checks.expect(covered.state == vu::RunState::ChecksFailed && std::ranges::any_of(covered.diagnostics,
                                                                                                    [node](const cli::Diagnostic& d) {
                                                                                                        return d.code == "VUI013" && d.message.contains(node)
                                                                                                               && d.message.contains("painted over");
                                                                                                    }),
                                  std::format("the covered value of {} is refused", node));
                }
                checks.raise();
            })
            .Execute();
    }};
