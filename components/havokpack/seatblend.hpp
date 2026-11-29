#ifndef OPENEDEN_COMPONENTS_HAVOKPACK_SEATBLEND_H
#define OPENEDEN_COMPONENTS_HAVOKPACK_SEATBLEND_H

// Task 0449: a seated Skyrim person changes between the game's chair idles (task 0444). A hard cut from one looping
// clip to another pops. The game has transition clips from the base idle to four of the variants
// (`chair_basevar1to*`, listed from Skyrim - Animations.bsa; none back to the base and none for the shoulders idle),
// and every other change, and the entry into and the exit from a transition clip, is a short pose cross-fade. Pure;
// standard library only. Formats layer.

#include "skeleton.hpp"

#include <string_view>

namespace HavokPack::SeatBlend
{
    /// Seconds a pose cross-fade takes into a clip (OURS, a look: the game blends its graph over about a third of a
    /// second).
    inline constexpr float kFadeSeconds = 0.3f;
    /// Seconds of the fade from the end pose of a transition clip into the idle it leads to (the clip ends close to
    /// the idle's start, so this is short).
    inline constexpr float kEndFadeSeconds = 0.15f;

    /// The longest a fade takes, however far the poses are apart.
    inline constexpr float kMaxFadeSeconds = 1.5f;
    /// The mean rate a fade may turn a bone at (its smoothstep peaks at 1.5 times this: 180 degrees a second is 3
    /// degrees a frame at 60 fps).
    inline constexpr float kFadeDegreesPerSecond = 120.f;

    /// How long to fade between two poses whose bones are at most `maxAngleDegrees` apart: the minimum, or longer so
    /// that no bone turns faster than kFadeDegreesPerSecond on average, at most kMaxFadeSeconds. A gap that is not a
    /// number gives the minimum.
    float fadeSecondsFor(float maxAngleDegrees, float minimumSeconds);

    /// One of the six chair idles of the pack's `kSeatIdles` (a clip file name without extension).
    bool isSeatIdle(std::string_view clip);

    /// Task 0459: whether a clip goes on with the wall clock behind an open conversation box (task 0455's
    /// UnpausedClock). The seat idles loop by nature, so they do. The enter, exit, transition and bed clips are ended
    /// by the package brain, which a paused game does not run: looped on the wall clock they replayed for ever (a man
    /// stood up and sat down every 2.8 s behind the box), so they hold their pose.
    bool followsPausedClock(std::string_view clip);

    /// The game's transition clip that goes from `from` to `to`, or empty when the archive has none. Only the base
    /// idle (`chair_idlebasevar1`) has them.
    std::string_view transitionClip(std::string_view from, std::string_view to);

    /// Smoothstep of elapsed / fade clamped to [0, 1]; a fade of no length (or less) is 1.
    float fadeWeight(float elapsed, float fade);

    /// Translation and scale are mixed linearly, the rotation by spherical interpolation along the short way.
    Transform blend(const Transform& a, const Transform& b, float weight);

    /// The angle between two transforms' rotations, in degrees.
    float angleDegrees(const Transform& a, const Transform& b);
}

#endif
