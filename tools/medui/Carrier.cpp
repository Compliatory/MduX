// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — mdux.tools.medui.carrier
// Role: implementation of the colour-only state check over the baked runs.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-034 Colour is never the only carrier of a state
// LLM: Read Carrier.cppm. A run or record that cannot be read throws: the budget stage validated both, so reaching
//      one here is a compiler defect, and skipping it would report a clean screen that was never compared.

module;

module mdux.tools.medui.carrier;

import std;
import mdux.font.schema;
import mdux.medui.schema;
import mdux.text.draw;
import mdux.text.schema;
import mdux.tools.cli;
import mdux.tools.medui.diagnostics;
import mdux.tools.medui.layout;
import mdux.tools.medui.textbudget;

namespace mdux::tools::medui {

namespace {

namespace ms = mdux::medui;

/// One inked glyph of a run, relative to the run's ink box: what reaches the screen, wherever it is placed.
struct Mark {
    std::int64_t  y{0};
    std::int64_t  x{0};
    std::uint32_t glyph{0};

    auto operator<=>(const Mark&) const = default;
};

[[nodiscard]] std::vector<Mark> drawnAs(const mdux::font::FontPackage& font, const LocaleText& locale, std::string_view key) {
    const mdux::text::TextRun* run = locale.package->find(key);
    if (run == nullptr || run->byteEnd() > locale.sidecar.size()) {
        throw std::logic_error(std::format("locale '{}' has no readable run for state key '{}'", locale.package->locale, key));
    }
    const auto records = locale.sidecar.subspan(static_cast<std::size_t>(run->byteOffset), static_cast<std::size_t>(run->byteLength));

    std::vector<Mark> marks;
    for (std::size_t offset = 0; offset + mdux::text::draw::recordSize <= records.size(); offset += mdux::text::draw::recordSize) {
        const auto placement = mdux::text::draw::decodeRecord(records.subspan(offset, mdux::text::draw::recordSize));
        if (!placement.has_value() || placement->packageIndex >= font.glyphs.size()) {
            throw std::logic_error(std::format("locale '{}' holds a malformed run for state key '{}'", locale.package->locale, key));
        }
        const mdux::font::GlyphRecord& glyph = font.glyphs[placement->packageIndex];
        if (glyph.isBlank()) {
            continue;
        }
        marks.push_back({.y     = std::int64_t{placement->y} - glyph.bitmapOriginY,
                         .x     = std::int64_t{placement->x} + glyph.bitmapOriginX,
                         .glyph = static_cast<std::uint32_t>(placement->packageIndex)});
    }
    if (marks.empty()) {
        return marks;
    }
    const std::int64_t top  = std::ranges::min(marks, {}, &Mark::y).y;
    const std::int64_t left = std::ranges::min(marks, {}, &Mark::x).x;
    for (Mark& mark : marks) {
        mark.y -= top;
        mark.x -= left;
    }
    std::ranges::sort(marks);
    return marks;
}

}  // namespace

std::vector<cli::Diagnostic> checkStateCarriers(const ms::ScreenPackage&        screen,
                                                const LayoutResult&             layout,
                                                const mdux::font::FontPackage&  font,
                                                std::span<const LocaleText>     locales,
                                                std::string_view                file) {
    std::vector<cli::Diagnostic> diagnostics;
    for (const ms::CompiledNode& node : screen.nodes) {
        // An armed `ConfirmAction` must not read like an idle one (#540): the word is what says that the next
        // press will act.
        if (const auto* confirm = std::get_if<ms::ConfirmSpec>(&node.payload); confirm != nullptr && !confirm->confirmLabelKey.empty()) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            for (const LocaleText& locale : locales) {
                if (drawnAs(font, locale, confirm->labelKey) != drawnAs(font, locale, confirm->confirmLabelKey)) {
                    continue;
                }
                diagnostics.push_back(diagnose(Code::ConfirmWordsNotDistinct,
                                               std::string{file},
                                               source != layout.nodes.end() ? source->source.position.line : 0,
                                               source != layout.nodes.end() ? source->source.position.column : 0,
                                               std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                           node.id,
                                                           confirm->labelKey,
                                                           confirm->confirmLabelKey,
                                                           std::string_view{locale.package->locale})));
            }
            continue;
        }
        // The state word says which mode this is, and the release word that the hold has lasted (#548): neither may
        // read as the other, as the other mode's word or as the author's label.
        if (const auto* lock = std::get_if<ms::ScreenLockSpec>(&node.payload); lock != nullptr) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            std::vector<std::string_view> words{ms::lockStateKey(ms::LockMode::Lock), ms::lockStateKey(ms::LockMode::Cleaning), lock->labelKey};
            if (lock->unlock == ms::UnlockGesture::HoldToUnlock) {
                words.push_back(ms::lockReleaseKey);
            }
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                for (const std::string_view word : words) {
                    // The other mode's word is compared where the locale has it.
                    drawn.push_back(locale.package->find(word) != nullptr ? drawnAs(font, locale, word) : std::vector<Mark>{});
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later].empty() || drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::LockWordsNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   words[earlier],
                                                                   words[later],
                                                                   std::string_view{locale.package->locale})));
                    }
                }
            }
            continue;
        }
        // A field must not read as another, nor an identity that is shown and unconfirmed as one that is not shown (#547).
        if (const auto* banner = std::get_if<ms::PatientBannerSpec>(&node.payload); banner != nullptr) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            std::vector<std::string_view> words;
            for (const ms::PatientColumn& column : banner->columns) {
                words.push_back(ms::patientCaptionKey(column.field));
            }
            words.push_back(ms::patientUnconfirmedKey);
            words.push_back(ms::patientUnavailableKey);
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                for (const std::string_view word : words) {
                    drawn.push_back(drawnAs(font, locale, word));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::PatientWordsNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   words[earlier],
                                                                   words[later],
                                                                   std::string_view{locale.package->locale})));
                    }
                }
            }
            continue;
        }
        // A warning must not read like the plain read-back, nor cancel like confirm (#541): every fixed word of a
        // `QuantityInput` draws its own text.
        if (std::holds_alternative<ms::QuantitySpec>(node.payload)) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                for (const ms::QuantityWord word : ms::quantityWords) {
                    drawn.push_back(drawnAs(font, locale, ms::quantityWordKey(word)));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::QuantityWordsNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   ms::quantityWordKey(ms::quantityWords[earlier]),
                                                                   ms::quantityWordKey(ms::quantityWords[later]),
                                                                   std::string_view{locale.package->locale})));
                    }
                }
            }
            continue;
        }
        // A channel is told from another by its name, and a frozen one by its word (#543): no two of a waveform's
        // labels, nor a label and the frozen word, draw the same text.
        if (const auto* sweep = std::get_if<ms::SweepSpec>(&node.payload); sweep != nullptr) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            std::vector<std::string_view> words{sweep->labelKeys.begin(), sweep->labelKeys.end()};
            words.push_back(ms::sweepFrozenKey);
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                for (const std::string_view word : words) {
                    drawn.push_back(drawnAs(font, locale, word));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::SweepWordsNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   words[earlier],
                                                                   words[later],
                                                                   std::string_view{locale.package->locale})));
                    }
                }
            }
            continue;
        }
        // An event is told from another by its words (#544): no two of a trend's markers draw the same text.
        if (const auto* trend = std::get_if<ms::ChartSpec>(&node.payload); trend != nullptr && trend->kind == ms::ChartKind::TrendChart) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                for (const std::string_view word : trend->markerKeys) {
                    drawn.push_back(drawnAs(font, locale, word));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::TrendMarkersNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   trend->markerKeys[earlier],
                                                                   trend->markerKeys[later],
                                                                   std::string_view{locale.package->locale})));
                    }
                }
            }
            continue;
        }
        // The two limits are told apart by their words and positions (#542): no two fixed words of a `LimitEditor`
        // draw the same text.
        if (std::holds_alternative<ms::LimitSpec>(node.payload)) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                for (const ms::LimitWord word : ms::limitWords) {
                    drawn.push_back(drawnAs(font, locale, ms::limitWordKey(word)));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::LimitWordsNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   ms::limitWordKey(ms::limitWords[earlier]),
                                                                   ms::limitWordKey(ms::limitWords[later]),
                                                                   std::string_view{locale.package->locale})));
                    }
                }
            }
            continue;
        }
        // Two options, or a switch's two states, that draw the same words cannot be told apart by an
        // operator whatever their keys are (#449).
        const auto* choice    = std::get_if<ms::ChoiceSpec>(&node.payload);
        const auto* selection = std::get_if<ms::SelectionSpec>(&node.payload);
        const auto* group     = std::get_if<ms::ButtonGroupSpec>(&node.payload);
        const auto* table     = std::get_if<ms::TableSpec>(&node.payload);
        const auto* dialog    = std::get_if<ms::DialogSpec>(&node.payload);
        const auto* alarm     = std::get_if<ms::AlarmSpec>(&node.payload);
        const auto* tile      = std::get_if<ms::ParameterTileSpec>(&node.payload);
        // Nor two tabs (#532): the word is what says which page a tab shows.
        const auto* menu  = std::get_if<ms::MenuSpec>(&node.payload);
        const auto* toast = std::get_if<ms::ToastSpec>(&node.payload);
        const auto* paged = std::get_if<ms::PagedSpec>(&node.payload);
        const bool  tabbed = paged != nullptr && ms::pagedTitled(paged->kind);  // nor two wizard steps (#535)
        // Nor two of an alarm's messages, nor two priority words (#537).
        static constexpr std::array<std::string_view, 3> alarmWords{ms::alarmWordKey(ms::AlarmPriority::High),
                                                                    ms::alarmWordKey(ms::AlarmPriority::Medium),
                                                                    ms::alarmWordKey(ms::AlarmPriority::Low)};
        // Nor two answers of a dialog (#533): the word is what says which is which.
        std::array<std::string_view, 2> answers{};
        if (dialog != nullptr) {
            for (std::size_t answer = 0; answer < answers.size(); ++answer) {
                answers[answer] = ms::dialogAnswerKey(dialog->buttons, answer);
            }
        }
        if (menu != nullptr || toast != nullptr || choice != nullptr || selection != nullptr || group != nullptr || table != nullptr || alarm != nullptr || tile != nullptr || tabbed
            || (dialog != nullptr && ms::dialogAnswers(dialog->buttons) > 1)) {
            // Nor two keys of a matrix that read the same (#487), nor two column headers, cell words or
            // cell states of a table (#492).
            std::array<std::span<const std::string_view>, 3> lists{};
            if (toast != nullptr) {
                lists[0] = toast->messageKeys;  // two notices that read the same say one thing (#536)
            } else if (menu != nullptr) {
                lists[0] = menu->itemKeys;  // two items that read the same cannot be told apart (#534)
            } else if (tabbed) {
                lists[0] = paged->tabKeys;
            } else if (table != nullptr) {
                lists = {table->columnKeys, table->textKeys, table->stateKeys};
            } else if (dialog != nullptr) {
                lists[0] = answers;
            } else if (tile != nullptr) {
                lists[0] = alarmWords;
            } else if (alarm != nullptr) {
                lists = {alarm->messageKeys, alarmWords};
            } else {
                lists[0] = choice != nullptr ? choice->keys : selection != nullptr ? selection->keys : group->keys;
            }
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            for (const std::span<const std::string_view> listed : lists) {
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                drawn.reserve(listed.size());
                for (const std::string_view key : listed) {
                    drawn.push_back(drawnAs(font, locale, key));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        // One key twice was reported by semantic analysis, which stops the compile.
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::DuplicateListMember,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': '{}' and '{}' draw the same text in locale '{}'",
                                                                   node.id,
                                                                   listed[earlier],
                                                                   listed[later],
                                                                   std::string_view{locale.package->locale})));
                        break;
                    }
                }
            }
            }
            continue;
        }
        // A region is told from another by the name written for it (#549): a left and a right site that read alike
        // would let a selection be confirmed on the wrong side.
        if (const auto* selector = std::get_if<ms::RegionSelectorSpec>(&node.payload); selector != nullptr) {
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                drawn.reserve(selector->regions.size());
                for (const ms::RegionHit& region : selector->regions) {
                    drawn.push_back(drawnAs(font, locale, region.textKey));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        diagnostics.push_back(diagnose(Code::RegionLabelsNotDistinct,
                                                       std::string{file},
                                                       source != layout.nodes.end() ? source->source.position.line : 0,
                                                       source != layout.nodes.end() ? source->source.position.column : 0,
                                                       std::format("node '{}': regions '{}' and '{}' draw the same name in locale '{}'",
                                                                   node.id,
                                                                   selector->regions[earlier].textKey,
                                                                   selector->regions[later].textKey,
                                                                   std::string_view{locale.package->locale})));
                        break;
                    }
                }
            }
            continue;
        }
        if (const auto* device = std::get_if<ms::DeviceStatusSpec>(&node.payload); device != nullptr) {
            // The word has to tell every state apart on its own, in every locale, as the symbol does (ADR-081).
            const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
                return candidate.id == node.id;
            });
            const std::size_t line   = source != layout.nodes.end() ? source->source.position.line : 0;
            const std::size_t column = source != layout.nodes.end() ? source->source.position.column : 0;
            for (const LocaleText& locale : locales) {
                std::vector<std::vector<Mark>> drawn;
                drawn.reserve(device->stateKeys.size());
                for (const std::string_view key : device->stateKeys) {
                    drawn.push_back(drawnAs(font, locale, key));
                }
                for (std::size_t later = 1; later < drawn.size(); ++later) {
                    for (std::size_t earlier = 0; earlier < later; ++earlier) {
                        if (drawn[later] != drawn[earlier]) {
                            continue;
                        }
                        const bool tinted = ms::deviceStatusToken(*device, later) != ms::deviceStatusToken(*device, earlier);
                        diagnostics.push_back(diagnose(tinted ? Code::ColorOnlyState : Code::DeviceStatesNotDistinct,
                                                       std::string{file},
                                                       line,
                                                       column,
                                                       std::format("node '{}': states {} ('{}') and {} ('{}') draw the same text in locale '{}'",
                                                                   node.id,
                                                                   earlier,
                                                                   device->stateKeys[earlier],
                                                                   later,
                                                                   device->stateKeys[later],
                                                                   std::string_view{locale.package->locale})));
                        break;
                    }
                }
            }
            continue;
        }
        const auto* status = std::get_if<ms::StatusIndicatorSpec>(&node.payload);
        if (status == nullptr || status->colorTokens.size() != status->stateKeys.size()) {
            continue;
        }
        const auto source = std::ranges::find_if(layout.nodes, [&](const ResolvedNode& candidate) {
            return candidate.id == node.id;
        });
        const std::size_t line   = source != layout.nodes.end() ? source->source.position.line : 0;
        const std::size_t column = source != layout.nodes.end() ? source->source.position.column : 0;

        for (const LocaleText& locale : locales) {
            std::vector<std::vector<Mark>> drawn;
            drawn.reserve(status->stateKeys.size());
            for (const std::string_view key : status->stateKeys) {
                drawn.push_back(drawnAs(font, locale, key));
            }
            for (std::size_t later = 1; later < drawn.size(); ++later) {
                for (std::size_t earlier = 0; earlier < later; ++earlier) {
                    // One key in two colours was reported by semantic analysis, which stops the compile.
                    if (status->colorTokens[later] == status->colorTokens[earlier] || drawn[later] != drawn[earlier]) {
                        continue;
                    }
                    diagnostics.push_back(diagnose(Code::ColorOnlyState,
                                                   std::string{file},
                                                   line,
                                                   column,
                                                   std::format("node '{}': states {} ('{}') and {} ('{}') draw the same text in locale '{}' "
                                                               "and differ only in colour ({} and {})",
                                                               node.id,
                                                               earlier,
                                                               status->stateKeys[earlier],
                                                               later,
                                                               status->stateKeys[later],
                                                               std::string_view{locale.package->locale},
                                                               status->colorTokens[earlier],
                                                               status->colorTokens[later])));
                    break;
                }
            }
        }
    }
    return diagnostics;
}

}  // namespace mdux::tools::medui
