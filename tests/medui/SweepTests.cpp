// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-11
//
// MduX — tests/medui
// Role: BDD scenarios for a `SweepWaveform` (#543): the calibration's geometry, where time puts a sample, what the
//       erase bar and a hole leave blank, what saturates, and what is refused.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-078 Swept clinical waveforms
// LLM: columns are read back from the recorded quads. A blank column is the safety property: it must never be filled.

import std;
import speclab;
import mdux.core.units;
import mdux.draw;
import mdux.evidence.report;
import mdux.medui.schema;
import mdux.medui.screen;

#include "../framework/SpecLabBridge.hpp"

namespace {

namespace ms = mdux::medui;

constexpr std::array<std::string_view, 1> streams{"ecg"};
constexpr std::array<std::string_view, 1> names{"STR-ECG"};
constexpr std::array<std::string_view, 1> colours{"Theme.Colors.Title"};

/// Ten seconds across 100 columns, so one column is 100 ms; no stated scale.
constexpr ms::SweepSpec plain{.streamSources = streams,
                              .labelKeys     = names,
                              .colorTokens   = colours,
                              .sweepMs       = 10000,
                              .eraseBar      = 8,
                              .grid          = ms::WaveformGrid::None};

/// 200 ms and 0.5 mV a square of 5 mm on a 0.42 mm pitch.
constexpr ms::SweepSpec calibrated{.streamSources  = streams,
                                   .labelKeys      = names,
                                   .colorTokens    = colours,
                                   .sweepMs        = 10000,
                                   .eraseBar       = 16,
                                   .grid           = ms::WaveformGrid::Calibrated,
                                   .gridTimeMs     = 200,
                                   .squareMm       = 5,
                                   .pixelPitchUm   = 420,
                                   .gridAmplitude  = 5,
                                   .amplitudeMin   = -10,
                                   .fractionDigits = 1,
                                   .unitId         = "mV",
                                   .unit           = "mV"};

constexpr mdux::core::Rect       plot{.x = 0, .y = 0, .width = 100, .height = 50};
constexpr mdux::draw::DrawBudget budget{.maxVertices = 4096, .maxIndices = 6144, .maxCommands = 64};
constexpr std::uint64_t          second = 1'000'000;

/// The quads one expansion recorded, by column: the lowest and highest row boundary of each.
struct Traced {
    std::optional<ms::SweepError>      error;
    std::size_t                        vertices{0};
    std::map<int, std::pair<int, int>> columns;
};

[[nodiscard]] Traced trace(std::span<const ms::TimedSample> samples,
                           std::uint64_t                    nowUs,
                           std::uint64_t                    periodUs    = 50'000,
                           std::optional<ms::TimedRing>     ring        = {},
                           double                           valueMin    = 0.0,
                           double                           rowsPerUnit = 49.0) {
    std::vector<mdux::draw::UiVertex>    vertices(budget.maxVertices);
    std::vector<mdux::draw::Index>       indices(budget.maxIndices);
    std::vector<mdux::draw::DrawCommand> commands(budget.maxCommands);
    auto                                 list = mdux::draw::DrawList::create(vertices, indices, commands, budget);
    speclab::core::Assertions::require(list.has_value(), "the draw list is made");
    const auto drawn = ms::recordSweep(
        *list,
        plain,
        plot,
        ring.value_or(ms::TimedRing{samples, 0, samples.size()}),
        {.valueMin = valueMin, .valueMax = valueMin + (plot.height - 1) / rowsPerUnit, .rowsPerUnit = rowsPerUnit, .nowUs = nowUs, .periodUs = periodUs},
        {255, 255, 255, 255});
    Traced traced{.error = drawn.has_value() ? std::nullopt : std::optional{drawn.error()}, .vertices = list->vertices().size()};
    for (std::size_t quad = 0; quad + 4 <= list->vertices().size(); quad += 4) {
        const auto corners                     = list->vertices().subspan(quad, 4);
        const auto [low, high]                 = std::ranges::minmax(corners | std::views::transform([](const mdux::draw::UiVertex& v) {
                                                         return v.y;
                                                     }));
        const auto left                        = std::ranges::min(corners | std::views::transform([](const mdux::draw::UiVertex& v) {
                                               return v.x;
                                           }));
        traced.columns[static_cast<int>(left)] = {static_cast<int>(low), static_cast<int>(high)};
    }
    return traced;
}

/// A level at `value` every 50 ms from `from` to `to`, without those of `[holeFrom, holeTo)`.
[[nodiscard]] std::vector<ms::TimedSample>
level(std::uint64_t from, std::uint64_t to, float value = 0.5F, std::uint64_t holeFrom = 0, std::uint64_t holeTo = 0) {
    std::vector<ms::TimedSample> samples;
    for (std::uint64_t t = from; t <= to; t += 50'000) {
        if (t < holeFrom || t >= holeTo) {
            samples.push_back({.atUs = t, .value = value});
        }
    }
    return samples;
}

const mdux::spec::Register sweepGeometryFigures{"A calibrated sweep's grid lines and width follow from the calibration and the pitch", "evidence-unit", [] {
                                                    return speclab::Test("medui-sweep-geometry")
                                                        .Given("5 mm squares of 200 ms on a 0.42 mm pitch", [] {})
                                                        .When("the geometry is asked", [] {})
                                                        .Then("lines are rounded from the figures without accumulating, and the node must hold them",
                                                              [] {
                                                                  mdux::spec::Checks checks;
                                                                  checks.expect(ms::sweepSquarePixels(calibrated) == 12, "a square takes 12 px");
                                                                  checks.expect(ms::sweepGridLine(calibrated, 1) == 12, "line 1 at 11.90");
                                                                  checks.expect(ms::sweepGridLine(calibrated, 2) == 24, "line 2 at 23.81");
                                                                  checks.expect(ms::sweepGridLine(calibrated, 21) == 250,
                                                                                "line 21 at 250.0, not 21 squares of 12");
                                                                  checks.expect(ms::sweepColumns(calibrated, 2000) == 596,
                                                                                "50 squares and the last column, whatever the node");
                                                                  checks.expect(ms::sweepFits(calibrated, {0, 0, 800, 150}), "a node that holds it");
                                                                  checks.expect(!ms::sweepFits(calibrated, {0, 0, 600, 150}), "too narrow: never rescaled");
                                                                  checks.expect(!ms::sweepFits(calibrated, {0, 0, 800, 50}), "too short for a square");
                                                                  ms::SweepSpec incomplete = calibrated;
                                                                  incomplete.pixelPitchUm  = 0;
                                                                  checks.expect(!ms::sweepConsistent(incomplete), "a calibrated grid with a figure missing");
                                                                  ms::SweepSpec stray = plain;
                                                                  stray.gridTimeMs    = 200;
                                                                  checks.expect(!ms::sweepConsistent(stray), "a figure without a calibrated grid");
                                                                  checks.expect(ms::sweepConsistent(calibrated) && ms::sweepConsistent(plain),
                                                                                "the two valid forms");
                                                                  checks.raise();
                                                              })
                                                        .Execute();
                                                }};

const mdux::spec::Register sweepErase{"The erase bar is blank and the previous sweep shows only ahead of it", "evidence-unit", [] {
                                          return speclab::Test("medui-sweep-erase-bar")
                                              .Given("a level trace kept up to 25 s on a 10 s sweep", [] {})
                                              .When("it is expanded", [] {})
                                              .Then("columns 51 to 58 are blank and every other column is drawn",
                                                    [] {
                                                        mdux::spec::Checks checks;
                                                        const auto         samples = level(0, 25 * second);
                                                        const auto         traced  = trace(samples, 25 * second);
                                                        checks.expect(!traced.error.has_value(), "accepted");
                                                        for (int column = 0; column < 100; ++column) {
                                                            const bool inBar = column >= 51 && column <= 58;
                                                            checks.expect(traced.columns.contains(column) != inBar, std::format("column {}", column));
                                                        }
                                                        // A stream that stopped 15 s ago is not shown as though it still ran.
                                                        checks.expect(trace(samples, 40 * second).columns.empty(),
                                                                      "samples older than the previous sweep are gone");
                                                        const auto early = trace(samples, 5 * second);
                                                        checks.expect(early.columns.contains(50) && !early.columns.contains(70),
                                                                      "samples later than the frame are not drawn");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const mdux::spec::Register sweepHoles{"A hole in the samples is a hole on the screen", "evidence-unit", [] {
                                          return speclab::Test("medui-sweep-holes")
                                              .Given("a trace with no sample from 21 s to 22 s", [] {})
                                              .When("it is expanded at 25 s", [] {})
                                              .Then("the columns of that second are blank",
                                                    [] {
                                                        mdux::spec::Checks checks;
                                                        const auto         traced = trace(level(0, 25 * second, 0.5F, 21 * second, 22 * second), 25 * second);
                                                        for (int column = 10; column < 20; ++column) {
                                                            checks.expect(!traced.columns.contains(column), std::format("column {} is not bridged", column));
                                                        }
                                                        checks.expect(traced.columns.contains(9) && traced.columns.contains(20), "and its edges are drawn");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const mdux::spec::Register sweepSaturation{"A value past a rail is drawn thick at the rail", "evidence-unit", [] {
                                               return speclab::Test("medui-sweep-saturation")
                                                   .Given("levels inside and outside the range", [] {})
                                                   .When("they are expanded", [] {})
                                                   .Then("a clipped column is four rows at the rail, an exact peak one",
                                                         [] {
                                                             mdux::spec::Checks checks;
                                                             const auto         over  = trace(level(0, second, 7.0F), second);
                                                             const auto         under = trace(level(0, second, -3.0F), second);
                                                             const auto         peak  = trace(level(0, second, 1.0F), second);
                                                             checks.expect(over.columns.at(5) == std::pair{0, 4}, "four rows at the top");
                                                             checks.expect(under.columns.at(5) == std::pair{46, 50}, "four rows at the bottom");
                                                             checks.expect(peak.columns.at(5) == std::pair{0, 1}, "a value on the rail is not marked");
                                                             checks.raise();
                                                         })
                                                   .Execute();
                                           }};

const mdux::spec::Register sweepNearRail{"A value less than half a row past a rail is still marked as clipped", "evidence-unit", [] {
                                             return speclab::Test("medui-sweep-near-rail")
                                                 .Given("levels just beyond each rail, and on each", [] {})
                                                 .When("they are expanded", [] {})
                                                 .Then("only the ones beyond are drawn thick",
                                                       [] {
                                                           mdux::spec::Checks checks;
                                                           // 49 rows a unit: 0.005 is a quarter of a row.
                                                           const auto over  = trace(level(0, second, 1.005F), second);
                                                           const auto under = trace(level(0, second, -0.005F), second);
                                                           const auto top   = trace(level(0, second, 1.0F), second);
                                                           const auto base  = trace(level(0, second, 0.0F), second);
                                                           checks.expect(over.columns.at(5) == std::pair{0, 4}, "just above the top is marked");
                                                           checks.expect(under.columns.at(5) == std::pair{46, 50}, "just below the bottom is marked");
                                                           checks.expect(top.columns.at(5) == std::pair{0, 1}, "the top rail's value is not");
                                                           checks.expect(base.columns.at(5) == std::pair{49, 50}, "the bottom rail's value is not");
                                                           checks.raise();
                                                       })
                                                 .Execute();
                                         }};

const mdux::spec::Register sweepRefusals{
    "A ring that cannot be read is refused whole, with nothing recorded",
    "evidence-unit",
    [] {
        return speclab::Test("medui-sweep-refusals")
            .Given("rings with one fault each", [] {})
            .When("they are expanded", [] {})
            .Then("each is refused by name and the list is as it was",
                  [] {
                      mdux::spec::Checks checks;
                      const auto         refused = [&](const Traced& traced, ms::SweepError expected, std::string_view what) {
                          checks.expect(traced.error == expected && traced.vertices == 0, std::string{what});
                      };
                      auto bad         = level(0, second);
                      bad.back().value = std::numeric_limits<float>::quiet_NaN();
                      refused(trace(bad, second), ms::SweepError::NonFiniteSample, "a sample that is not a number");
                      bad.back().value = std::numeric_limits<float>::infinity();
                      refused(trace(bad, second), ms::SweepError::NonFiniteSample, "an infinite sample");
                      auto unordered        = level(0, second);
                      unordered.back().atUs = 0;
                      refused(trace(unordered, second), ms::SweepError::UnorderedSamples, "time running backwards");
                      const auto fine = level(0, second);
                      refused(trace({}, second, 50'000, ms::TimedRing{fine, 0, fine.size() + 1}), ms::SweepError::MalformedRing, "a count past the storage");
                      refused(trace({}, second, 50'000, ms::TimedRing{fine, fine.size(), 1}), ms::SweepError::MalformedRing, "a start past the storage");
                      refused(trace(fine, second, 0), ms::SweepError::MalformedScale, "no period");
                      refused(trace(fine, second, 50'000, {}, 0.0, 0.0), ms::SweepError::MalformedScale, "no scale");
                      const std::vector<ms::TimedSample> many(ms::maxSweepSamples + 1);
                      refused(trace(many, second), ms::SweepError::TooManySamples, "never cut short");
                      checks.raise();
                  })
            .Execute();
    }};

const mdux::spec::Register sweepBindings{"A channel is bound by its stream, in the scale and unit its grid states", "evidence-unit", [] {
                                             return speclab::Test("medui-sweep-bindings")
                                                 .Given("a calibrated channel and an uncalibrated one", [] {})
                                                 .When("slots are bound", [] {})
                                                 .Then("anything else is refused by name",
                                                       [] {
                                                           mdux::spec::Checks                               checks;
                                                           static constexpr std::array<std::string_view, 1> other{"resp"};
                                                           ms::SweepSpec                                    uncalibrated = plain;
                                                           uncalibrated.streamSources                                    = other;
                                                           const std::array<ms::CompiledNode, 2> nodes{
                                                               ms::CompiledNode{ .id = "ecg",   .bounds = {0, 0, 800, 150},   .payload = calibrated},
                                                               ms::CompiledNode{.id = "resp", .bounds = {0, 150, 800, 150}, .payload = uncalibrated}
                                                           };
                                                           const ms::ScreenPackage              screen{.id            = "sweeps",
                                                                                                       .schemaVersion = mdux::evidence::kSchemaVersion,
                                                                                                       .surfaceWidth  = 800,
                                                                                                       .surfaceHeight = 300,
                                                                                                       .nodes         = nodes};
                                                           const std::array<ms::TimedSample, 1> samples{ms::TimedSample{}};
                                                           const ms::TimedRing                  ring{samples, 0, 1};
                                                           const ms::SweepSlot ecg{.streamSource = "ecg", .ring = &ring, .periodUs = 4000, .unit = "mV"};
                                                           const ms::SweepSlot resp{
                                                               .streamSource = "resp",
                                                               .ring         = &ring,
                                                               .periodUs     = 40000,
                                                               .range        = ms::SweepRange{-1.0F, 1.0F}
                                                           };
                                                           const auto refused = [&](ms::SweepSlot slot, ms::ScreenError expected, std::string_view what) {
                                                               const std::array<ms::SweepSlot, 1> slots{slot};
                                                               const auto                         made = ms::SweepBinding::create(screen, slots);
                                                               checks.expect(!made.has_value() && made.error() == expected, std::string{what});
                                                           };
                                                           const std::array<ms::SweepSlot, 2> both{ecg, resp};
                                                           checks.expect(ms::SweepBinding::create(screen, both).has_value(), "the two valid channels");
                                                           const std::array<ms::SweepSlot, 2> twice{ecg, ecg};
                                                           const auto                         doubled = ms::SweepBinding::create(screen, twice);
                                                           checks.expect(!doubled.has_value() && doubled.error() == ms::ScreenError::DuplicateSweepSlot,
                                                                         "a stream bound twice");

                                                           ms::SweepSlot slot = ecg;
                                                           slot.streamSource  = "spo2";
                                                           refused(slot, ms::ScreenError::UnknownSweepStream, "a stream no waveform carries");
                                                           slot      = ecg;
                                                           slot.ring = nullptr;
                                                           refused(slot, ms::ScreenError::MissingSweepRing, "no ring");
                                                           slot          = ecg;
                                                           slot.periodUs = 0;
                                                           refused(slot, ms::ScreenError::MalformedSweepSlot, "no period");
                                                           slot      = ecg;
                                                           slot.unit = "uV";
                                                           refused(slot, ms::ScreenError::SweepUnitMismatch, "samples in another unit");
                                                           slot.unit = {};
                                                           refused(slot, ms::ScreenError::SweepUnitMismatch, "samples in no unit");
                                                           slot       = ecg;
                                                           slot.range = ms::SweepRange{0.0F, 1.0F};
                                                           refused(slot, ms::ScreenError::MalformedSweepSlot, "a range over a calibrated grid");
                                                           slot       = resp;
                                                           slot.range = std::nullopt;
                                                           refused(slot, ms::ScreenError::MalformedSweepSlot, "no range without a grid");
                                                           slot.range = ms::SweepRange{1.0F, 1.0F};
                                                           refused(slot, ms::ScreenError::MalformedSweepSlot, "an empty range");
                                                           slot.range = ms::SweepRange{0.0F, std::numeric_limits<float>::infinity()};
                                                           refused(slot, ms::ScreenError::MalformedSweepSlot, "an infinite range");
                                                           checks.expect(!ms::layerMayCover(ms::NodePayload{plain}), "no popup or layer covers a waveform");
                                                           checks.raise();
                                                       })
                                                 .Execute();
                                         }};

}  // namespace
