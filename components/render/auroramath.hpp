#ifndef OPENEDEN_RENDER_AURORAMATH_H
#define OPENEDEN_RENDER_AURORAMATH_H

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "cloudvolumemath.hpp"

/*
 * OpenEden (task 0389, stage D6 of the Community Shaders parity plan; ideas only): the pure maths of the procedural
 * aurora, curtains of green and violet light high in the northern night sky, drawn by `files/shaders/sky/aurora/
 * aurora.slang` on a dome of its own. No VSG types and no device. The shader repeats `intensity` and the constants
 * below (a test reads them back): change both together.
 *
 * Photosensitivity (task 0040, D6): nothing here flashes. The pattern is a sum of sines whose time dependence goes
 * through a handful of phases advanced at fixed, slow angular speeds (the slowest period is 240 s, the fastest 48 s);
 * `maxRelativeRate` is the bound on how fast any pixel's brightness can change, as a fraction of the aurora's own peak
 * per second, and a test samples the whole sky to check it. The aurora's weather share eases at `shareRatePerSecond`,
 * and its peak is capped by `hardCapRadiance`.
 *
 * Directions: azimuth is measured from north (+Y) toward east (+X), elevation from the horizon, Z up.
 */
namespace Render::Aurora
{
    constexpr float pi = 3.14159265358979f;

    // Every angular speed is an integer multiple of 2 pi / periodSeconds, so the CPU can wrap the time exactly.
    constexpr float periodSeconds = 240.f;
    constexpr int foldKOne = 3; // 80 s
    constexpr int foldKTwo = 2; // 120 s
    constexpr int strideK = 5; // 48 s
    constexpr int modulationK = 1; // 240 s
    constexpr float tau = 2.f * pi;

    constexpr float envelopeInner = 0.9f; // radians of azimuth from north where the arc starts to thin
    constexpr float envelopeOuter = 1.7f;
    constexpr float baseHeight = 0.28f; // elevation of the curtain's lower edge due north, radians
    constexpr float baseDropPerAzimuth = 0.10f;
    constexpr float foldAmplitudeOne = 0.07f;
    constexpr float foldAmplitudeTwo = 0.04f;
    constexpr float foldFrequencyOne = 2.3f;
    constexpr float foldFrequencyTwo = 5.1f;
    constexpr float lowerEdgeWidth = 0.08f; // the lower edge is soft: a sharp one would move fast
    constexpr float heightScale = 0.20f;
    constexpr float zenithFadeStart = 0.8f;
    constexpr float zenithFadeEnd = 1.3f;
    constexpr float strideFrequency = 60.f; // rays per radian of azimuth
    constexpr float strideDepth = 0.25f;
    constexpr float modulationDepth = 0.35f;
    constexpr float horizonFadeEnd = 0.03f; // radians of elevation

    // The aurora's brightest pixel, in linear scene radiance, at `aurora intensity` 1; the setting runs 0 to 2 and the
    // hard cap holds whatever else multiplies.
    constexpr float peakRadiance = 0.06f;
    constexpr float hardCapRadiance = 0.12f;
    // The weather share moves at most this fraction of the full brightness per second (25 s from none to full).
    constexpr float shareRatePerSecond = 0.04f;
    // The bound `intensity` obeys: change per second as a fraction of its own peak (1), with margin over the analytic
    // ~0.14 (lower edge) + ~0.04 (stride) + 0.005 (modulation).
    constexpr float maxRelativeRate = 0.25f;

    // The sun must be this far under the horizon (radians: about 6 and 17 degrees) before the sky is dark enough.
    constexpr float nightStartDepth = 0.10f;
    constexpr float nightFullDepth = 0.30f;

    inline float nightFactor(float sunElevation)
    {
        if (!std::isfinite(sunElevation))
            return 0.f;
        return CloudVolume::smoothstep(nightStartDepth, nightFullDepth, -sunElevation);
    }

    // The weather's share of the aurora: none in storms or thick fog, and a given night's strength on top.
    // Task 0389 stage b: a game pack whose weather data says which weathers have an aurora gates the share by what
    // the weather (or the blend of two) allows; a weather with no such data (Morrowind) leaves it alone.
    inline float dataGate(bool driven, float allowed)
    {
        if (!driven)
            return 1.f;
        return std::isfinite(allowed) ? std::clamp(allowed, 0.f, 1.f) : 0.f;
    }

    inline float shareTarget(float sunElevation, bool isStorm, float landFogDepth, float nightStrength,
        bool dataDriven = false, float dataAllowed = 1.f)
    {
        return std::clamp(nightFactor(sunElevation) * CloudVolume::volumeShareTarget(isStorm, landFogDepth)
                * std::clamp(nightStrength, 0.f, 1.f) * dataGate(dataDriven, dataAllowed),
            0.f, 1.f);
    }

    inline float easedShare(float current, float target, float seconds)
    {
        const float step = std::max(seconds, 0.f) * shareRatePerSecond;
        return current + std::clamp(target - current, -step, step);
    }

    // Each night has a strength (0.4 to 1) and a phase seed (0 to 1) from a hash of the date: the same date gives the
    // same night in every session. Both are only taken while the aurora share is 0, so nothing jumps.
    constexpr float nightStrengthMin = 0.4f;
    inline std::uint32_t dateKey(int day, int month)
    {
        return static_cast<std::uint32_t>(std::clamp(month, 0, 11) * 32 + std::clamp(day, 0, 31));
    }
    inline float nightStrength(int day, int month)
    {
        const std::uint32_t seed = CloudVolume::noiseSeed + 0x00A0E0A1u;
        const float unit
            = CloudVolume::hashToUnit(CloudVolume::hashUint(dateKey(day, month) + CloudVolume::hashUint(seed)));
        return nightStrengthMin + (1.f - nightStrengthMin) * unit;
    }
    inline float phaseSeed(int day, int month)
    {
        const std::uint32_t seed = CloudVolume::noiseSeed + 0x00A0E0A2u;
        return CloudVolume::hashToUnit(CloudVolume::hashUint(dateKey(day, month) + CloudVolume::hashUint(seed)));
    }

    // The time, wrapped exactly by the period the speeds divide.
    inline float wrapSeconds(double seconds)
    {
        const double wrapped = std::fmod(std::isfinite(seconds) ? seconds : 0.0, static_cast<double>(periodSeconds));
        return static_cast<float>(wrapped < 0.0 ? wrapped + periodSeconds : wrapped);
    }

    inline float phaseOf(float seed, int index)
    {
        const float x = seed * 7.f + 0.37f * static_cast<float>(index + 1);
        return tau * (x - std::floor(x));
    }

    struct Sample
    {
        float value = 0.f; // 0 to 1
        float height = 0.f; // radians above the curtain's lower edge, for the colour
    };

    // The aurora at azimuth `a` (radians from north, -pi to pi) and elevation `e`, `t` seconds in (wrapped), for a
    // night's phase `seed`.
    inline Sample intensity(float a, float e, float t, float seed)
    {
        const float w1 = tau * static_cast<float>(foldKOne) / periodSeconds;
        const float w2 = tau * static_cast<float>(foldKTwo) / periodSeconds;
        const float w3 = tau * static_cast<float>(strideK) / periodSeconds;
        const float w4 = tau * static_cast<float>(modulationK) / periodSeconds;
        const float absA = std::fabs(a);
        const float envelope = 1.f - CloudVolume::smoothstep(envelopeInner, envelopeOuter, absA);
        const float base = baseHeight - baseDropPerAzimuth * absA
            + foldAmplitudeOne * std::sin(foldFrequencyOne * a + w1 * t + phaseOf(seed, 0))
            + foldAmplitudeTwo * std::sin(foldFrequencyTwo * a - w2 * t + phaseOf(seed, 1));
        const float h = e - base;
        const float lower = CloudVolume::smoothstep(0.f, lowerEdgeWidth, h);
        const float upper = std::exp(-std::max(h, 0.f) / heightScale)
            * (1.f - CloudVolume::smoothstep(zenithFadeStart, zenithFadeEnd, e));
        const float stride
            = (1.f - strideDepth) + strideDepth * std::sin(strideFrequency * a - w3 * t + phaseOf(seed, 2));
        const float modulation
            = (1.f - modulationDepth) + modulationDepth * (0.5f + 0.5f * std::sin(w4 * t + phaseOf(seed, 3)));
        const float fade = CloudVolume::smoothstep(0.f, horizonFadeEnd, e);
        return { std::clamp(envelope * lower * upper * stride * modulation * fade, 0.f, 1.f), h };
    }
}

#endif
