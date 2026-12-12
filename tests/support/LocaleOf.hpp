// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-12
//
// MduX — tests/support
// Role: One `TextBinding` that `TextBinding::create()` has proved, joined into the `LocaleBinding` `render()` takes (#557),
//       with the committed siblings of a committed screen's other locales.
// Zone: test | Alloc: unrestricted | Throws: allowed
// Compliance: ADR-004 Trust zones in C++ (governed zone: this suite links MduX::Core only)
// Compliance: ADR-091 Runtime locale selection over the screen's approved set
// LLM: Included after the imports of the suites that use it. A screen approving one locale joins just it, allocating
//      nothing, so a noheap window may call it; one approving several reads each sibling's committed package once, which
//      allocates, so a noheap suite must call it before its window. It throws rather than returning an unbound binding:
//      an unbound one would defer every word and let a broken fixture read as a pass.

#pragma once

namespace mdux::spec {

namespace detail {

/// One sibling locale's committed packages, parsed once and kept for the life of the process: a `TextBinding` views them.
struct Sibling {
    std::string             json;
    std::string             runs;
    mdux::text::TextPackage text;
};

[[nodiscard]] inline std::string readCommitted(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        throw std::logic_error{"cannot open " + path.string()};
    }
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

[[nodiscard]] inline const Sibling& sibling(std::string_view packageId) {
    static std::map<std::string, std::unique_ptr<Sibling>, std::less<>> cache;
    if (const auto found = cache.find(packageId); found != cache.end()) {
        return *found->second;
    }
    const std::filesystem::path directory = std::filesystem::path{MDUX_REPO_ROOT} / "generated" / "text" / packageId;
    auto                        made      = std::make_unique<Sibling>();
    made->json                            = readCommitted(directory / "package.json");
    made->runs                            = readCommitted(directory / "runs.bin");
    auto parsed                           = mdux::text::TextPackage::parse(made->json);
    if (!parsed.has_value()) {
        throw std::logic_error{"the committed text package '" + std::string{packageId} + "' does not parse"};
    }
    made->text = std::move(*parsed);
    return *cache.emplace(std::string{packageId}, std::move(made)).first->second;
}

}  // namespace detail

/// `text` as the member of `screen`'s approved set it belongs to, selected. A screen that approves one locale joins just
/// it. One that approves several joins the committed package of each of the others, bound to the same fonts, so that a
/// suite which proves one locale at a time still renders a committed screen through the set a device holds. An unbound
/// binding is returned unbound.
[[nodiscard]] inline mdux::medui::LocaleBinding localeOf(const mdux::medui::ScreenPackage& screen, const mdux::medui::TextBinding& text) {
    if (!text.bound()) {
        return {};
    }
    if (screen.approvedTextPackages.size() == 1) {
        // The common, hand-built case, which allocates nothing: a suite measuring allocations may call it in its window.
        const std::array<mdux::medui::TextBinding, 1> only{text};
        auto                                          joined = mdux::medui::LocaleBinding::from(screen, only, 0);
        if (!joined.has_value()) {
            throw std::logic_error{std::string{"the text binding does not join its screen's locale set: "} + std::string{mdux::medui::describe(joined.error())}};
        }
        return *joined;
    }
    std::vector<mdux::medui::TextBinding> members;
    std::uint32_t                         selected = 0;
    std::vector<const mdux::font::FontPackage*> roles;
    for (std::uint8_t index = 1; text.fontAt(index) != nullptr; ++index) {
        roles.push_back(text.fontAt(index));
    }
    for (std::size_t index = 0; index < screen.approvedTextPackages.size(); ++index) {
        const auto& approval = screen.approvedTextPackages[index];
        if (approval.locale == text.locale()) {
            selected = static_cast<std::uint32_t>(index);
            members.push_back(text);
            continue;
        }
        const detail::Sibling& other = detail::sibling(approval.packageId);
        auto                   made  = mdux::medui::TextBinding::create(screen,
                                                      *text.font(),
                                                      other.text,
                                                      std::as_bytes(std::span{other.json.data(), other.json.size()}),
                                                      std::as_bytes(std::span{other.runs.data(), other.runs.size()}),
                                                      roles);
        if (!made.has_value()) {
            throw std::logic_error{"a sibling locale does not bind: " + std::string{mdux::medui::describe(made.error())}};
        }
        members.push_back(*made);
    }
    if (members.empty()) {
        members.push_back(text);  // a hand-built screen that names no approval: the join refuses it, with its reason
    }
    auto joined = mdux::medui::LocaleBinding::from(screen, members, selected);
    if (!joined.has_value()) {
        throw std::logic_error{std::string{"the text binding does not join its screen's locale set: "} + std::string{mdux::medui::describe(joined.error())}};
    }
    return *joined;
}

}  // namespace mdux::spec
