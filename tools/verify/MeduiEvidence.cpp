// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-09-08
//
// MduX — mdux.tools.verify.medui_evidence
// Role: Implementation of the MEDUI-PROFILE-RENDERED evidence-envelope deriver.
// Zone: host-tool | Alloc: unrestricted | Throws: allowed
// LLM: Read MeduiEvidence.cppm and tests/verify_ui/MeduiEvidenceTests.cpp first. Each row must carry the full 15-field
//      E01 identity; the envelope is derived and uncommitted, so never write it under generated/. The configuration token
//      is per obligation and binds ground, ground threshold, blend tolerance, theme, min-contrast and the declared minimum: a new check parameter must be added to it.

module;

module mdux.tools.verify.medui_evidence;

import std;
import mdux.core.result;
import mdux.evidence.digest;
import mdux.evidence.json;
import mdux.tools.toml;
import mdux.tools.verify.driver;
import mdux.verify;

namespace mdux::tools::verify {

namespace {

namespace json = mdux::evidence::json;
namespace toml = mdux::tools::toml;
using mdux::core::err;

/// How a run's check name is treated when deriving the shared envelope.
enum class Classification : std::uint8_t { Mapped, ImplementationLocal, Unknown };

struct CheckClass {
    Classification                                      kind{Classification::Unknown};
    std::optional<mdux::verify::CanonicalRenderedCheck> shared{};  ///< the shared rendered check when `kind == Mapped`
};

/// Every check name the run may carry falls in exactly one bucket: mapped to a shared rendered
/// check, a known implementation-local check (`InkContainment` and `LocalizedTextPresence`,
/// ADR-016 §4), or unrecognised - in which case the deriver refuses rather than quietly dropping it.
///
/// The mapping is **not restated here**. It is `mdux::verify::canonicalRenderedCheckFor()` applied to
/// the check's own local profile, the same function that decides what `verification.json` records as a
/// `candidateProfile`, so the committed artifact and this envelope cannot disagree about which local
/// check is which shared one (#422).
[[nodiscard]] CheckClass classify(std::string_view localCheck) {
    // The one resolver `writeVerification()` uses, so the state checks (#455) are known here too:
    // they have no shared equivalent and stay implementation-local.
    const std::optional<mdux::verify::ObservationProfile> profile = mdux::verify::profileForCheckName(localCheck);
    if (!profile.has_value()) {
        return {.kind = Classification::Unknown};
    }
    if (const auto shared = mdux::verify::canonicalRenderedCheckFor(*profile)) {
        return {.kind = Classification::Mapped, .shared = *shared};
    }
    return {.kind = Classification::ImplementationLocal};
}

[[nodiscard]] std::string_view rowOutcome(mdux::verify::Finding finding) {
    switch (finding) {
        case mdux::verify::Finding::Held:
            return "pass";
        case mdux::verify::Finding::NoBaseline:
            return "missing-baseline";
        default:
            return "fail";
    }
}

/// `evidence.schema.json`'s asset-id alphabet is `^[a-z0-9][a-z0-9./_-]*$` - lowercase only. A
/// locale such as `en-US` is spelled as an approved-locale name elsewhere but folds to `en-us`
/// here; every other id segment is already lowercase.
[[nodiscard]] std::string toAssetSegment(std::string_view value) {
    std::string folded{value};
    std::ranges::transform(folded, folded.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return folded;
}

/// The asset id for a bound-artifact role. `screenPackage` is the envelope's `artifact`, not an
/// asset; `goldens` is the screen's sidecar. The rest carry a logical resource.
[[nodiscard]] std::string assetId(const BoundArtifact& input) {
    if (input.role == "goldens") {
        return "goldens/" + toAssetSegment(input.id);
    }
    if (input.role == "shaderPackage") {
        return "shader/" + toAssetSegment(input.id);
    }
    if (input.role == "imagePackage") {
        return "image/" + toAssetSegment(input.id);
    }
    if (input.role == "fontPackage") {
        return "font/" + toAssetSegment(input.locale);
    }
    if (input.role == "textPackage") {
        return "text/" + toAssetSegment(input.locale);
    }
    return {};  // screenPackage, or a role added since
}

[[nodiscard]] bool setMember(json::Value& object, std::string key, json::Value value) {
    return object.set(std::move(key), std::move(value)).has_value();
}

/// The `{ id, digest }` asset array for one scope, sorted ascending and de-duplicated. `locale` is
/// the scope's approved locale, or empty for a locale-free scope: a per-locale package (font, text)
/// is included only for its own locale.
[[nodiscard]] std::optional<json::Value> assetsForScope(const RunResult& result, std::string_view locale) {
    std::vector<std::pair<std::string, std::string>> assets;  // id -> digest
    for (const BoundArtifact& input : result.inputs) {
        const std::string id = assetId(input);
        if (id.empty()) {
            continue;
        }
        if (!input.locale.empty() && input.locale != locale) {
            continue;
        }
        if (std::ranges::none_of(assets, [&id](const auto& entry) { return entry.first == id; })) {
            assets.emplace_back(id, input.sha256);
        }
    }
    std::ranges::sort(assets, {}, &std::pair<std::string, std::string>::first);

    std::vector<json::Value> entries;
    entries.reserve(assets.size());
    for (const auto& [id, digest] : assets) {
        json::Value entry = json::Value::emptyObject();
        if (!setMember(entry, "id", json::Value::string(id)) || !setMember(entry, "digest", json::Value::string(digest))) {
            return std::nullopt;
        }
        entries.push_back(std::move(entry));
    }
    return json::Value::array(std::move(entries));
}

/// The producer-scoped `configuration` token for one obligation: SHA-256 of a canonical little JSON
/// binding everything that determines what `mdux-verify-ui` rendered *and* how it decided (#439,
/// `spec/profiles.md` of MEDUI-PROFILE-RENDERED).
///
/// Run-wide: the backend, the surface and the straight-RGBA8 readback format, the producer version
/// (so a contract change re-scopes it), the approved theme id (empty for the governed palette) and the
/// `--min-contrast` claim (`"0"` for none, else the figure as `std::format` spells it). Per node, the
/// contrast minimum its screen declares for it (ADR-033), which with that claim is the one applied.
///
/// Per obligation, because they differ between nodes and checks: the ink-measurement **ground** the
/// check compared against (the driver's resolved RGBA8), the **ground threshold** - the UNORM slack with
/// which the check tells ink from that ground, `mdux::verify::groundThresholdOf()` - and the **blend
/// tolerance** with which it accepts ink as a blend of ground and tint, `blendToleranceOf()`; both are
/// the functions the check itself decides with, and they are distinct numbers (the threshold is zero
/// for both checks, the tolerance is the composite count for `ColorHash`). A `ColorHash` obligation
/// whose expectation also accepts the paired **ink** of a labelled button (#432) binds that colour
/// too, under `ink`; the key is absent where the tint alone is accepted, which is also what marks the
/// acceptance rule. The R01/R03 checks MduX maps take no margin (R02, the one
/// that does, is not mapped - `canonicalRenderedCheckFor()`), so none is bound; a mapped check that
/// gains one must add it here. An outcome that recorded no ground (a hand-built result) binds none.
[[nodiscard]] std::string configurationToken(const RunResult& result, const Outcome& outcome) {
    json::Value config = json::Value::emptyObject();
    static_cast<void>(config.set("backend", json::Value::string(result.backend)));
    static_cast<void>(config.set("format", json::Value::string("Rgba8Unorm")));
    static_cast<void>(config.set("producerVersion", json::Value::string(MDUX_TOOL_VERSION)));
    std::vector<json::Value> surface;
    surface.push_back(json::Value::integer(result.surfaceWidth));
    surface.push_back(json::Value::integer(result.surfaceHeight));
    static_cast<void>(config.set("surface", json::Value::array(std::move(surface))));
    static_cast<void>(config.set("theme", json::Value::string(result.themeId)));
    static_cast<void>(config.set("minContrast", json::Value::string(result.minContrast > 0.0 ? std::format("{}", result.minContrast) : std::string{"0"})));
    // The minimum the screen declares for this node (ADR-033), absent for a screen declaring none.
    if (const std::uint32_t declared = contrastMinimumOf(result, outcome.nodeId); declared != 0) {
        static_cast<void>(config.set("declaredContrastCentiRatio", json::Value::unsignedInteger(declared)));
    }
    if (outcome.measuredAgainstGround) {
        std::vector<json::Value> ground;
        ground.push_back(json::Value::integer(outcome.ground.r));
        ground.push_back(json::Value::integer(outcome.ground.g));
        ground.push_back(json::Value::integer(outcome.ground.b));
        ground.push_back(json::Value::integer(outcome.ground.a));
        static_cast<void>(config.set("ground", json::Value::array(std::move(ground))));
        static_cast<void>(config.set("groundThreshold", json::Value::unsignedInteger(outcome.groundThreshold)));
        static_cast<void>(config.set("blendTolerance", json::Value::unsignedInteger(outcome.blendTolerance)));
        if (outcome.hasInk) {
            // The check also accepted blends of this colour over the tint (#432); absent for every
            // obligation that accepts the tint alone, whose token is therefore unchanged.
            std::vector<json::Value> ink;
            ink.push_back(json::Value::integer(outcome.ink.r));
            ink.push_back(json::Value::integer(outcome.ink.g));
            ink.push_back(json::Value::integer(outcome.ink.b));
            ink.push_back(json::Value::integer(outcome.ink.a));
            static_cast<void>(config.set("ink", json::Value::array(std::move(ink))));
        }
        if (outcome.hasBorder) {
            // And blends of the face's border colour (#524), likewise absent where it was not accepted.
            std::vector<json::Value> border;
            border.push_back(json::Value::integer(outcome.border.r));
            border.push_back(json::Value::integer(outcome.border.g));
            border.push_back(json::Value::integer(outcome.border.b));
            border.push_back(json::Value::integer(outcome.border.a));
            static_cast<void>(config.set("border", json::Value::array(std::move(border))));
        }
    }

    const auto text = json::write(config);
    if (!text.has_value()) {
        return std::string(64, '0');
    }
    const auto bytes  = std::as_bytes(std::span{*text});
    const auto digest = mdux::evidence::toHex(mdux::evidence::sha256(bytes));
    return std::string{digest.data(), digest.size()};
}

}  // namespace

std::string_view describe(EvidenceError error) noexcept {
    switch (error) {
        case EvidenceError::NotRun:
            return "the run did not render and evaluate, so there is no evidence to publish";
        case EvidenceError::NoMappableObligation:
            return "every outcome was implementation-local, so the shared envelope would be empty";
        case EvidenceError::OutcomeMismatch:
            return "the run's outcomes and obligations are not a complete one-to-one set";
        case EvidenceError::UnknownCheck:
            return "an outcome names a check this deriver does not recognise";
        case EvidenceError::ManifestUnreadable:
            return "medui-conformance.toml could not be read for the contract revision";
        case EvidenceError::SerializationFailed:
            return "the evidence envelope could not be assembled";
    }
    return "unknown evidence error";
}

mdux::core::Result<RenderedEvidence, EvidenceError>
deriveRenderedEvidence(const RunResult& result, std::string_view screenId, const std::filesystem::path& manifestPath) {
    // A run that never rendered and evaluated - an absent device, an unreadable artifact, or a
    // zero-obligation screen that failed before any render - has no evidence to publish.
    if ((result.state != RunState::Passed && result.state != RunState::ChecksFailed)
        || result.renderCount == 0 || result.outcomes.empty()) {
        return err(EvidenceError::NotRun);
    }
    // The driver appends one outcome per enumerated obligation in one pass; a set that is not a
    // complete one-to-one pairing (a hand-built RunResult, or a future driver change) must not be
    // published as evidence - the same "derive, don't trust" rule `writeVerification()` applies.
    if (result.outcomes.size() != result.obligations.size()) {
        return err(EvidenceError::OutcomeMismatch);
    }
    for (std::size_t index = 0; index < result.outcomes.size(); ++index) {
        const Outcome&    outcome    = result.outcomes[index];
        const Obligation& obligation = result.obligations[index];
        if (outcome.nodeId != obligation.nodeId || outcome.scope != obligation.scope || outcome.check != obligation.check) {
            return err(EvidenceError::OutcomeMismatch);
        }
        if (classify(outcome.check).kind == Classification::Unknown) {
            return err(EvidenceError::UnknownCheck);
        }
    }

    std::string contract;
    try {
        std::ifstream    in{manifestPath, std::ios::binary};
        std::string      text{std::istreambuf_iterator<char>{in}, {}};
        const toml::Document document = toml::parse(text);
        contract                      = document.root().require("commit").asString();
    } catch (const std::exception&) {
        return err(EvidenceError::ManifestUnreadable);
    }

    const std::string artifactSha   = [&] {
        for (const BoundArtifact& input : result.inputs) {
            if (input.role == "screenPackage") {
                return input.sha256;
            }
        }
        return std::string{};
    }();

    std::vector<json::Value> obligations;
    std::vector<json::Value> rows;
    std::size_t              excluded = 0;

    for (std::size_t index = 0; index < result.outcomes.size(); ++index) {
        const Outcome&   outcome    = result.outcomes[index];
        const CheckClass checkClass = classify(outcome.check);
        if (checkClass.kind == Classification::ImplementationLocal) {
            ++excluded;
            continue;
        }
        const mdux::verify::CanonicalRenderedCheck& shared = *checkClass.shared;

        const std::string_view scope      = result.obligations[index].scope;
        const bool             localeFree = scope == mdux::verify::localeFreeScopeName;
        const std::string_view locale     = localeFree ? std::string_view{} : scope;

        std::optional<json::Value> assets = assetsForScope(result, locale);
        if (!assets.has_value()) {
            return err(EvidenceError::SerializationFailed);
        }

        const std::string configuration = configurationToken(result, outcome);

        json::Value identity = json::Value::emptyObject();

        json::Value producer = json::Value::emptyObject();
        json::Value profile  = json::Value::emptyObject();
        json::Value check    = json::Value::emptyObject();
        const bool  built =
            setMember(producer, "name", json::Value::string("mdux-verify-ui"))
            && setMember(producer, "version", json::Value::string(MDUX_TOOL_VERSION))
            && setMember(producer, "source", json::Value::string(MDUX_BUILD_DIAGNOSTIC_SHA))
            && setMember(profile, "id", json::Value::string(std::string{shared.profileId}))
            && setMember(profile, "version", json::Value::unsignedInteger(shared.profileVersion))
            && setMember(check, "id", json::Value::string(std::string{shared.checkId}))
            && setMember(check, "version", json::Value::unsignedInteger(shared.checkVersion))
            && setMember(identity, "contract", json::Value::string(contract))
            && setMember(identity, "producer", std::move(producer))
            && setMember(identity, "profile", std::move(profile))
            && setMember(identity, "artifact", json::Value::string(artifactSha))
            && setMember(identity, "assets", std::move(*assets))
            && setMember(identity, "screen", json::Value::string(std::string{screenId}))
            && setMember(identity, "node", json::Value::string(outcome.nodeId))
            && setMember(identity, "locale", localeFree ? json::Value::null() : json::Value::string(std::string{locale}))
            && setMember(identity, "scenario", json::Value::string("static"))
            && setMember(identity, "capture", json::Value::string(std::format("{}.{}", screenId, scope)))
            && setMember(identity, "frame", json::Value::unsignedInteger(0))
            && setMember(identity, "check", std::move(check))
            && setMember(identity, "backend", json::Value::string(result.backend))
            && setMember(identity, "configuration", json::Value::string(configuration));
        if (!built) {
            return err(EvidenceError::SerializationFailed);
        }

        json::Value row = json::Value::emptyObject();
        if (!setMember(row, "identity", json::Value{identity}) || !setMember(row, "outcome", json::Value::string(std::string{rowOutcome(outcome.finding)}))) {
            return err(EvidenceError::SerializationFailed);
        }
        obligations.push_back(std::move(identity));
        rows.push_back(std::move(row));
    }

    if (obligations.empty()) {
        return err(EvidenceError::NoMappableObligation);
    }

    json::Value envelope = json::Value::emptyObject();
    if (!setMember(envelope, "obligations", json::Value::array(std::move(obligations)))
        || !setMember(envelope, "rows", json::Value::array(std::move(rows)))) {
        return err(EvidenceError::SerializationFailed);
    }

    return RenderedEvidence{.envelope = std::move(envelope), .excludedOutcomes = excluded};
}

}  // namespace mdux::tools::verify
