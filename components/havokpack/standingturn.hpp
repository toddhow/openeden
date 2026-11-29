#ifndef OPENEDEN_COMPONENTS_HAVOKPACK_STANDINGTURN_H
#define OPENEDEN_COMPONENTS_HAVOKPACK_STANDINGTURN_H

// Task 0454: a standing Skyrim person who is told to face another way turns in place with the game's own clips
// (`npc_turnleft90`, `npc_turnright90`, `npc_turnleft180`, `npc_turnright180`, animations/<male|female>/) instead of
// the body changing its heading in one frame. The clips keep the root bone still; the turn is in the animation data's
// root motion (a cumulative yaw, counter-clockwise seen from above: left is positive), measured on the five masters:
//   turnleft90   1.97 s (female 1.67 s), +90 degrees, the turn itself between 0.3 s and 1.3 s (male)
//   turnright90  1.97 s, -90 degrees, 0.33 s to 1.63 s
//   turnleft180  2.5 s, +180 degrees, 0.27 s to 2.07 s;  turnright180  2.4 s, -180 degrees
// None has a translation (the turn-to-walk clips do). This header is the pure part: which clip, and how far through the
// turn a clip time is. Standard library only; any thread.
//
// Heading convention of the engine (ESM::Position rot[2]): 0 faces +Y and a positive heading turns towards +X, i.e.
// clockwise seen from above, so a change of heading of d radians is -d of Havok yaw: a negative change turns LEFT.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <vector>

namespace HavokPack::StandingTurn
{
    inline constexpr double kPi = 3.14159265358979323846;

    /// A standing turn smaller than this many degrees is not worth a clip (OURS, a look: the 90 degree clip is the
    /// game's smallest and takes about two seconds).
    inline constexpr float kMinTurnDegrees = 45.f;
    /// Beyond this many degrees the 180 degree clip is played (the clip nearest to the turn; OURS).
    inline constexpr float kHalfTurnDegrees = 135.f;

    /// The change of heading from `from` to `to` (radians, engine convention), wrapped to (-pi, pi]. Not finite gives
    /// 0.
    inline float headingDelta(float from, float to)
    {
        double d = static_cast<double>(to) - static_cast<double>(from);
        if (!std::isfinite(d))
            return 0.f;
        d = std::fmod(d, 2.0 * kPi);
        if (d > kPi)
            d -= 2.0 * kPi;
        else if (d <= -kPi)
            d += 2.0 * kPi;
        return static_cast<float>(d);
    }

    /// The turn clip (a file name without extension) for a change of heading of `delta` radians, or empty when the
    /// turn is below kMinTurnDegrees. A negative change is a left turn.
    inline std::string_view clipFor(float delta)
    {
        if (!std::isfinite(delta))
            return {};
        const float degrees = std::abs(delta) * static_cast<float>(180.0 / kPi);
        if (degrees < kMinTurnDegrees)
            return {};
        const bool left = delta < 0.f;
        if (degrees > kHalfTurnDegrees)
            return left ? "npc_turnleft180" : "npc_turnright180";
        return left ? "npc_turnleft90" : "npc_turnright90";
    }

    /// Task 0456: the clip for a turn that carries on from a turn already playing (the body is drawn part of the way
    /// round): there is no minimum, since the drawn heading is where the body really is. Empty only when almost
    /// nothing is left to turn (under half a degree) or the change is not a number.
    inline std::string_view clipForContinuing(float delta)
    {
        if (!std::isfinite(delta))
            return {};
        const float degrees = std::abs(delta) * static_cast<float>(180.0 / kPi);
        if (degrees < 0.5f)
            return {};
        const bool left = delta < 0.f;
        if (degrees > kHalfTurnDegrees)
            return left ? "npc_turnleft180" : "npc_turnright180";
        return left ? "npc_turnleft90" : "npc_turnright90";
    }

    /// Task 0456: how much further to the left (counter-clockwise, the look-at's yaw) a head must look while the body
    /// is drawn at `drawn` and not yet at `finalHeading`, to look at the same place: drawn minus final heading, wrapped
    /// (the engine's heading grows clockwise). 0 for a value that is not a number.
    inline float lookYawOffset(float drawn, float finalHeading)
    {
        return headingDelta(finalHeading, drawn);
    }

    /// The root yaw rows of a clip: (animation time in seconds, yaw in radians, counter-clockwise), the yaw unwrapped
    /// along the rows so that a half turn is 3.14 and not -3.14. `rotation` rows are (time, x, y, z, w), the rotation
    /// about Z as the animation data stores it. A row that is not finite is skipped.
    inline std::vector<std::array<float, 2>> unwrapRootYaw(const std::vector<std::array<float, 5>>& rotation)
    {
        std::vector<std::array<float, 2>> out;
        out.reserve(rotation.size());
        double previous = 0.0;
        for (const std::array<float, 5>& row : rotation)
        {
            if (!std::isfinite(row[0]) || !std::isfinite(row[3]) || !std::isfinite(row[4]))
                continue;
            double yaw = 2.0 * std::atan2(static_cast<double>(row[3]), static_cast<double>(row[4]));
            while (yaw - previous > kPi)
                yaw -= 2.0 * kPi;
            while (yaw - previous < -kPi)
                yaw += 2.0 * kPi;
            out.push_back({ row[0], static_cast<float>(yaw) });
            previous = yaw;
        }
        return out;
    }

    /// The root yaw at `time` seconds into the clip: linear between the rows, zero at time 0 (no row is stored there)
    /// and held after the last row. No rows, or a time that is not finite, gives 0.
    inline float yawAt(const std::vector<std::array<float, 2>>& rows, float time)
    {
        if (rows.empty() || !std::isfinite(time) || time <= 0.f)
            return 0.f;
        if (time >= rows.back()[0])
            return rows.back()[1];
        float t0 = 0.f;
        float y0 = 0.f;
        for (const std::array<float, 2>& row : rows)
        {
            if (time <= row[0])
            {
                const float span = row[0] - t0;
                return span > 0.f ? y0 + (row[1] - y0) * ((time - t0) / span) : row[1];
            }
            t0 = row[0];
            y0 = row[1];
        }
        return rows.back()[1];
    }

    /// How much of the whole turn is done at `time`, 0 to 1: the clip's root yaw so far over its total yaw. A clip
    /// with no turn in it (no rows, or a total under a hundredth of a radian) is a plain fade over `duration`, so a
    /// missing sidecar still ends the turn.
    inline float fractionAt(const std::vector<std::array<float, 2>>& rows, float time, float duration)
    {
        if (rows.empty() || std::abs(rows.back()[1]) < 0.01f)
            return duration > 0.f && std::isfinite(time) ? std::clamp(time / duration, 0.f, 1.f) : 1.f;
        return std::clamp(yawAt(rows, time) / rows.back()[1], 0.f, 1.f);
    }

    /// The heading to draw: `from` moved by `fraction` of the way to `to` along the way the clip turns (the short
    /// way: headingDelta).
    inline float drawnHeading(float from, float to, float fraction)
    {
        return from + headingDelta(from, to) * std::clamp(fraction, 0.f, 1.f);
    }
}

#endif
