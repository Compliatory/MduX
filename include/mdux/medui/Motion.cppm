// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// MduX — mdux.medui.motion
// Role: Fixed-step, tick-driven animation over injected time: closed easing, period and duration sets (#531).
// Zone: governed | Alloc: none | Throws: never
// Compliance: ADR-004 Trust zones in C++ (governed zone: std only)
// Compliance: ADR-018 Bounded input and update order (time is injected, never read)
// Compliance: ADR-058 Deterministic animation
// LLM: Read ADR-058 first. Every value is an integer: a float easing curve would differ between toolchains. A
//      transition shows the outgoing arrangement or the incoming one, never a mixture; nothing reads a clock.

export module mdux.medui.motion;

import std;

export namespace mdux::medui {

/// Injected time is quantised to this step before anything is derived from it.
inline constexpr std::uint32_t animationStepMs = 20;
/// The range a transition's duration may take. Provisional: no usability evidence fixes it (ADR-058).
inline constexpr std::uint32_t minTransitionMs = 100;
inline constexpr std::uint32_t maxTransitionMs = 500;

/// Full progress of a transition, in Q16.
inline constexpr std::uint32_t motionUnit = 1U << 16U;

enum class Easing : std::uint8_t { Unspecified, Linear, EaseIn, EaseOut, EaseInOut };

[[nodiscard]] constexpr std::string_view toWire(Easing easing) noexcept {
    switch (easing) {
        case Easing::Linear:    return "Linear";
        case Easing::EaseIn:    return "EaseIn";
        case Easing::EaseOut:   return "EaseOut";
        case Easing::EaseInOut: return "EaseInOut";
        case Easing::Unspecified: break;
    }
    return {};
}

[[nodiscard]] constexpr std::optional<Easing> easingFromWire(std::string_view wire) noexcept {
    for (const Easing easing : {Easing::Linear, Easing::EaseIn, Easing::EaseOut, Easing::EaseInOut}) {
        if (wire == toWire(easing)) {
            return easing;
        }
    }
    return std::nullopt;
}

/// The closed set of transitions. `Fade` is a fade through the ground: the outgoing arrangement fades out and the
/// incoming one fades in, so no frame mixes the two.
enum class TransitionKind : std::uint8_t { Unspecified, Fade };

[[nodiscard]] constexpr std::string_view toWire(TransitionKind kind) noexcept {
    return kind == TransitionKind::Fade ? std::string_view{"Fade"} : std::string_view{};
}

[[nodiscard]] constexpr std::optional<TransitionKind> transitionKindFromWire(std::string_view wire) noexcept {
    return wire == "Fade" ? std::optional{TransitionKind::Fade} : std::nullopt;
}

/// The closed set of periods of a periodic animation, all whole multiples of the step.
inline constexpr std::array<std::uint32_t, 3> motionPeriodsMs{500, 1000, 2000};
/// The closed set of duty cycles, in percent of the period during which a flashing element is shown.
inline constexpr std::array<std::uint32_t, 3> motionDutyPercents{25, 50, 75};

[[nodiscard]] constexpr bool isMotionPeriod(std::uint32_t periodMs) noexcept {
    return std::ranges::find(motionPeriodsMs, periodMs) != motionPeriodsMs.end();
}

[[nodiscard]] constexpr bool isTransitionDuration(std::uint32_t durationMs) noexcept {
    return durationMs >= minTransitionMs && durationMs <= maxTransitionMs && durationMs % animationStepMs == 0;
}

/// A compiled transition. A zero duration is no transition: the change is immediate.
struct TransitionSpec {
    TransitionKind kind{TransitionKind::Unspecified};
    std::uint16_t  durationMs{0};
    Easing         easing{Easing::Unspecified};

    [[nodiscard]] constexpr bool declared() const noexcept {
        return kind != TransitionKind::Unspecified;
    }
    [[nodiscard]] constexpr bool operator==(const TransitionSpec&) const noexcept = default;
};

/// Whether every member of a compiled transition belongs to its closed set, or none is set.
[[nodiscard]] constexpr bool transitionConsistent(const TransitionSpec& spec) noexcept {
    if (!spec.declared()) {
        return spec.durationMs == 0 && spec.easing == Easing::Unspecified;
    }
    return spec.kind == TransitionKind::Fade && isTransitionDuration(spec.durationMs) && !toWire(spec.easing).empty();
}

/// `t` in Q16 eased by a quadratic curve, in integer arithmetic. An unknown easing is linear.
[[nodiscard]] constexpr std::uint32_t eased(Easing easing, std::uint32_t t) noexcept {
    const std::uint64_t x    = std::min(t, motionUnit);
    const std::uint64_t rest = motionUnit - x;
    switch (easing) {
        case Easing::EaseIn:  return static_cast<std::uint32_t>((x * x) >> 16U);
        case Easing::EaseOut: return static_cast<std::uint32_t>(motionUnit - ((rest * rest) >> 16U));
        case Easing::EaseInOut:
            return static_cast<std::uint32_t>(x * 2U <= motionUnit ? (x * x) >> 15U : motionUnit - ((rest * rest) >> 15U));
        case Easing::Linear:
        case Easing::Unspecified: break;
    }
    return static_cast<std::uint32_t>(x);
}

/// What a transition draws at one instant.
struct TransitionFrame {
    bool         running{false};   ///< nothing is activatable while true
    bool         outgoing{false};  ///< draw the arrangement left, not the one arrived at
    std::uint8_t opacity{255};

    [[nodiscard]] constexpr bool operator==(const TransitionFrame&) const noexcept = default;
};

/**
 * @brief The frame of a transition started at `startMs`, seen at `nowMs`.
 *
 * Reduced motion, an undeclared transition and an elapsed one are the settled frame: the incoming arrangement,
 * opaque and activatable. Time running backwards is the first frame, so it never shows the change early.
 */
[[nodiscard]] constexpr TransitionFrame
transitionFrame(const TransitionSpec& spec, std::uint64_t startMs, std::uint64_t nowMs, bool reducedMotion) noexcept {
    if (reducedMotion || !spec.declared() || spec.durationMs == 0) {
        return {};
    }
    const std::uint64_t elapsed = nowMs > startMs ? (nowMs - startMs) / animationStepMs * animationStepMs : 0;
    if (elapsed >= spec.durationMs) {
        return {};
    }
    // The page changes at half the declared duration whatever the easing, which shapes each half's fade.
    const auto          progress = static_cast<std::uint32_t>(elapsed * motionUnit / spec.durationMs);
    const bool          outgoing = progress < motionUnit / 2;
    const std::uint32_t within   = eased(spec.easing, (outgoing ? progress : progress - motionUnit / 2) * 2U);
    const std::uint32_t shown    = outgoing ? motionUnit - within : within;
    return {.running  = true,
            .outgoing = outgoing,
            .opacity  = static_cast<std::uint8_t>(std::uint64_t{shown} * 255U / motionUnit)};
}

/// Which step of its period a periodic animation is in. Derived from injected time alone, so two nodes with the
/// same period are in phase.
[[nodiscard]] constexpr std::uint32_t periodicStep(std::uint32_t periodMs, std::uint64_t nowMs) noexcept {
    if (periodMs < animationStepMs) {
        return 0;
    }
    return static_cast<std::uint32_t>((nowMs % periodMs) / animationStepMs);
}

/// Whether a flashing element is shown at `nowMs`: the first `dutyPercent` of each period.
[[nodiscard]] constexpr bool flashShown(std::uint32_t periodMs, std::uint32_t dutyPercent, std::uint64_t nowMs) noexcept {
    return periodMs < animationStepMs || periodicStep(periodMs, nowMs) * animationStepMs * 100U < periodMs * dutyPercent;
}

}  // namespace mdux::medui
