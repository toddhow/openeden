#ifndef OPENEDEN_RENDER_STORMEXTRAS_H
#define OPENEDEN_RENDER_STORMEXTRAS_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "weatherstate.hpp"

/*
 * OpenEden (task 0094, stage W5, the storm items): the pure maths of
 *  - the volumetric clouds for ash, blight and blizzard (`[Rendering] storm clouds ash`, toddhow's answer 9: these
 *    weathers move to the volume earlier than the plan's W5): which weathers, the volume's share, a red-brown tint
 * (cool for the blizzard) and an overcast coverage floor; and
 *  - the storm haze (`[Rendering] storm haze`): the volumetric fog gets denser with the intensity of ash, blight and
 * snow and streams with the wind (a noise advected along the wind, in `files/shaders/comp/volume/volume.slang`). No VSG
 * or game types, no device. Everything is the identity at its zero: a setting off, a weather that is not one of these,
 * or amount 0 changes nothing (a test compares the parameter block bit for bit). The fog shader repeats the `haze*`
 * constants (a test reads them back): change both together. The look numbers are OURS, chosen by looking at frames.
 */
namespace Render::StormExtras
{
    using Kind = WeatherState::Precipitation;

    // --- The volume for wind storms ----------------------------------------------------------------------------------

    // The volume's picture is multiplied by these before it is drawn (the cloud dome's material colour, mixed in by the
    // volume's share). Ash and blight are red-brown (the sky of Morrowind's storms), the blizzard a cool white.
    constexpr std::array<float, 3> ashTint{ 1.00f, 0.66f, 0.50f };
    constexpr std::array<float, 3> blightTint{ 1.00f, 0.54f, 0.42f };
    constexpr std::array<float, 3> blizzardTint{ 0.90f, 0.95f, 1.00f };
    // These storms are solid overcast: the coverage never falls below these (the cloud pictures of the vanilla weathers
    // would otherwise give gaps through which the clear blue sky of the atmosphere shows).
    constexpr float ashCoverageFloor = 1.0f;
    constexpr float blightCoverageFloor = 1.0f;
    constexpr float blizzardCoverageFloor = 1.0f;

    inline float saturate(float v)
    {
        return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
    }

    inline bool isWindStorm(Kind kind)
    {
        return kind == Kind::Ash || kind == Kind::Blight || kind == Kind::Blizzard;
    }

    /// The share of the sky the volume draws: the vanilla target, except that with the setting on a wind storm takes
    /// it.
    inline float shareTarget(bool setting, Kind kind, float vanillaTarget)
    {
        return setting && isWindStorm(kind) ? 1.f : vanillaTarget;
    }

    inline std::array<float, 3> tint(Kind kind)
    {
        switch (kind)
        {
            case Kind::Ash:
                return ashTint;
            case Kind::Blight:
                return blightTint;
            case Kind::Blizzard:
                return blizzardTint;
            default:
                return { 1.f, 1.f, 1.f };
        }
    }

    /// The tint blended in with the volume's share (the vanilla picture shows the rest of the sky).
    inline std::array<float, 3> tintAtShare(Kind kind, float share)
    {
        const float s = saturate(share);
        const auto t = tint(kind);
        return { (1.f - s) + s * t[0], (1.f - s) + s * t[1], (1.f - s) + s * t[2] };
    }

    inline float coverageFloor(Kind kind)
    {
        switch (kind)
        {
            case Kind::Ash:
                return ashCoverageFloor;
            case Kind::Blight:
                return blightCoverageFloor;
            case Kind::Blizzard:
                return blizzardCoverageFloor;
            default:
                return 0.f;
        }
    }

    /// The volume's coverage: never lowered; a wind storm is raised to its floor when the setting is on.
    inline float coverage(bool setting, Kind kind, float vanilla)
    {
        const float v = saturate(vanilla);
        return setting && isWindStorm(kind) ? std::max(v, coverageFloor(kind)) : v;
    }

    // --- The storm haze ---------------------------------------------------------------------------------------------

    /// How much of the haze each kind of precipitation gives at full intensity (rain has none: it has its own fog).
    inline float hazeWeight(Kind kind)
    {
        switch (kind)
        {
            case Kind::Ash:
            case Kind::Blight:
                return 1.f;
            case Kind::Blizzard:
                return 0.8f;
            case Kind::Snow:
                return 0.6f;
            default:
                return 0.f;
        }
    }

    /// The haze amount the weather asks for, 0 to 1.
    inline float hazeTarget(bool setting, Kind kind, float intensity)
    {
        return setting ? hazeWeight(kind) * saturate(intensity) : 0.f;
    }

    // The amount moves to its target over about this many seconds of simulation time (a change of weather thickens the
    // air over a few seconds, not in a frame).
    constexpr float hazeRiseSeconds = 8.f;

    inline float hazeEase(float current, float target, float seconds)
    {
        const float c = saturate(current);
        const float dt = std::isfinite(seconds) ? std::max(seconds, 0.f) : 0.f;
        const float step = dt / hazeRiseSeconds;
        return std::clamp(c + std::clamp(saturate(target) - c, -step, step), 0.f, 1.f);
    }

    // The fog's density is multiplied by 1 + hazeDensityBoost * amount (on top of the weather's own fog).
    constexpr float hazeDensityBoost = 1.2f;

    inline float hazeDensityScale(float amount)
    {
        return 1.f + hazeDensityBoost * saturate(amount);
    }

    // The streaks: a value noise on a lattice whose cells are hazeAlongUnits long in the wind's direction and
    // hazeAcrossUnits wide across it, so the streaks are long and narrow; its density varies by +- hazeStreakDepth
    // times the amount. The shader repeats these.
    constexpr float hazeStreakDepth = 0.6f;
    constexpr float hazeAlongUnits = 4096.f;
    constexpr float hazeAcrossUnits = 1024.f;
    // The lattice repeats every 32 cells, so the offset along the wind is wrapped by 32 cells of it and the pattern is
    // the same after a wrap.
    constexpr float hazeLatticeCells = 32.f;
    constexpr float hazeOffsetPeriod = hazeLatticeCells * hazeAlongUnits;
    constexpr std::uint32_t hazeAngleBuckets = 256;

    /// How fast the streaks travel, game units a second: a calm storm still drifts, the weather's wind (0 to 1) makes
    /// it faster; winds past 1.5 count as 1.5.
    inline float streamSpeedUnits(float windSpeed)
    {
        const float w = std::isfinite(windSpeed) ? std::clamp(windSpeed, 0.f, 1.5f) : 0.f;
        return 250.f * (0.3f + w);
    }

    inline double wrapStreamOffset(double units)
    {
        if (!std::isfinite(units))
            return 0.0;
        const double period = static_cast<double>(hazeOffsetPeriod);
        double wrapped = std::fmod(units, period);
        if (wrapped < 0.0)
            wrapped += period;
        return wrapped;
    }

    /// The wind's direction as one of 256 steps of the full circle (x east, y north), 0 for no direction.
    inline std::uint32_t angleBucket(float x, float y)
    {
        if (!std::isfinite(x) || !std::isfinite(y) || (x == 0.f && y == 0.f))
            return 0;
        const float turns = std::atan2(y, x) / 6.28318530717959f;
        const long steps = std::lround(turns * static_cast<float>(hazeAngleBuckets));
        return static_cast<std::uint32_t>(((steps % 256) + 256) % 256);
    }

    inline float angleOfBucket(std::uint32_t bucket)
    {
        return static_cast<float>(bucket % hazeAngleBuckets) * 6.28318530717959f / static_cast<float>(hazeAngleBuckets);
    }

    /// The amount and the direction in ONE float (the fog block's fog.z, free outside the shaft mode): the bucket times
    /// two plus the amount (cut to 0.999 so it never carries into the bucket). 0 is exactly "no haze".
    inline float packHaze(float amount, std::uint32_t bucket)
    {
        return static_cast<float>(std::min<std::uint32_t>(bucket, hazeAngleBuckets - 1)) * 2.f
            + std::min(saturate(amount), 0.999f);
    }

    inline std::uint32_t unpackBucket(float packed)
    {
        return packed > 0.f ? static_cast<std::uint32_t>(std::floor(packed * 0.5f)) : 0u;
    }

    inline float unpackAmount(float packed)
    {
        return packed > 0.f ? packed - 2.f * static_cast<float>(unpackBucket(packed)) : 0.f;
    }
}

#endif
