#ifndef OPENEDEN_RENDER_RAINBOWMATH_H
#define OPENEDEN_RENDER_RAINBOWMATH_H

#include <algorithm>
#include <array>
#include <cmath>

/*
 * OpenEden (task 0094, stage W5): the pure maths of the rainbow, drawn by `files/shaders/sky/rainbow/rainbow.slang` on
 * a dome of its own (the aurora's pattern: Slang only, additive, no depth). No VSG or game types, no device.
 *
 * The physics (https://en.wikipedia.org/wiki/Rainbow): the primary bow is a circle round the ANTISOLAR point (the point
 * of the sky exactly opposite the sun), about 42 degrees in radius for red light on the outside and 40.6 for violet on
 * the inside; the secondary bow is fainter, outside it at about 50 to 53 degrees, with the colours in the other order.
 * The antisolar point lies as far below the horizon as the sun is above it, so no primary bow is seen against the sky
 * when the sun is higher than 42 degrees ("a primary rainbow isn't visible when the sun's elevation exceeds 42
 * degrees"). The sun's disc is half a degree wide, so each bow is widened a little at both edges (`discWidenDeg`).
 *
 * When it shows (the game rule, ours): the ground is wet (the weather manager's wetness, which falls over `wetness dry
 * time` after rain), it is no longer raining hard, the sun is above the horizon and below the limit, the sun is not
 * hidden by cloud (the weather's sun disc alpha) and the weather is no storm. The share eases slowly. Nothing flashes
 * and nothing moves but that share.
 *
 * The shader repeats the constants below (a test reads them back): change both together. The look numbers
 * (`peakRadiance`, `secondaryStrength`, `featherShare`) are ours, chosen by looking at frames.
 */
namespace Render::Rainbow
{
    constexpr float primaryRedDeg = 42.f;
    constexpr float primaryVioletDeg = 40.6f;
    constexpr float secondaryRedDeg = 50.f;
    constexpr float secondaryVioletDeg = 53.f;
    constexpr float discWidenDeg = 0.35f;
    constexpr float maxSunElevationDeg = 42.f;
    constexpr float secondaryStrength = 0.3f;
    constexpr float featherShare = 0.25f;
    // The bow's radiance added to the sky (linear HDR units). The sky is bright by day, so this is a faint pastel; the
    // cap bounds the sum whatever the user's intensity.
    constexpr float peakRadiance = 0.14f;
    constexpr float hardCapRadiance = 0.28f;
    constexpr float riseSeconds = 20.f;
    constexpr float fallSeconds = 12.f;

    constexpr float degreesPerRadian = 57.2957795130823f;

    inline float saturate(float v)
    {
        return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
    }

    inline float smoothstep(float e0, float e1, float x)
    {
        const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    /// 1 for a sun between 4 and 30 degrees up, falling to 0 at the horizon and again at the limit; 0 for anything
    /// else.
    inline float sunFactor(float sunElevationRadians)
    {
        if (!std::isfinite(sunElevationRadians))
            return 0.f;
        const float deg = sunElevationRadians * degreesPerRadian;
        return smoothstep(0.f, 4.f, deg) * (1.f - smoothstep(30.f, maxSunElevationDeg, deg));
    }

    /// How high the top of the primary bow is above the horizon, in degrees (negative: not seen).
    inline float arcTopDeg(float sunElevationRadians)
    {
        return maxSunElevationDeg - sunElevationRadians * degreesPerRadian;
    }

    inline float wetFactor(float wetness)
    {
        return smoothstep(0.1f, 0.35f, saturate(wetness));
    }

    inline float rainGoneFactor(float rainIntensity)
    {
        return std::isfinite(rainIntensity) ? 1.f - smoothstep(0.05f, 0.35f, std::clamp(rainIntensity, 0.f, 1.f)) : 0.f;
    }

    /// The share the sky should show: all the conditions at once.
    inline float shareTarget(
        float wetness, float rainIntensity, float sunElevationRadians, float sunVisibility, bool isStorm)
    {
        if (isStorm)
            return 0.f;
        return wetFactor(wetness) * rainGoneFactor(rainIntensity) * sunFactor(sunElevationRadians)
            * saturate(sunVisibility);
    }

    /// The share moves to its target at a bounded rate (a fifth of the range a second at most).
    inline float easedShare(float current, float target, float seconds)
    {
        const float c = saturate(current);
        const float dt = std::isfinite(seconds) ? std::max(seconds, 0.f) : 0.f;
        const float t = saturate(target);
        const float step = dt / (t > c ? riseSeconds : fallSeconds);
        return std::clamp(c + std::clamp(t - c, -step, step), 0.f, 1.f);
    }

    /// The angle in degrees between a view direction and the antisolar point (0 at the middle of the bow's circle).
    inline float angleFromAntisolarDeg(const std::array<float, 3>& sunDir, const std::array<float, 3>& viewDir)
    {
        const auto length
            = [](const std::array<float, 3>& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
        const float ls = length(sunDir);
        const float lv = length(viewDir);
        if (!(ls > 1e-6f) || !(lv > 1e-6f))
            return 0.f;
        const float d = -(sunDir[0] * viewDir[0] + sunDir[1] * viewDir[1] + sunDir[2] * viewDir[2]) / (ls * lv);
        return std::acos(std::clamp(d, -1.f, 1.f)) * degreesPerRadian;
    }

    /// 0 at the inner (violet) edge of the primary bow, 1 at the outer (red) one, both edges widened by the sun's disc;
    /// outside 0 and 1 it carries on.
    inline float primaryT(float angleDeg)
    {
        const float inner = primaryVioletDeg - discWidenDeg;
        const float outer = primaryRedDeg + discWidenDeg;
        return (angleDeg - inner) / (outer - inner);
    }

    /// 0 at the inner (red) edge of the secondary bow, 1 at the outer (violet) one.
    inline float secondaryT(float angleDeg)
    {
        const float inner = secondaryRedDeg - discWidenDeg;
        const float outer = secondaryVioletDeg + discWidenDeg;
        return (angleDeg - inner) / (outer - inner);
    }

    /// 0 outside the bow, feathered at both edges.
    inline float profile(float t)
    {
        if (!std::isfinite(t) || t <= 0.f || t >= 1.f)
            return 0.f;
        return smoothstep(0.f, featherShare, t) * (1.f - smoothstep(1.f - featherShare, 1.f, t));
    }

    /// The colour of the bow at u (0 violet, 1 red): violet, blue, green, yellow, red, each 0 to 1 per channel.
    inline std::array<float, 3> spectrum(float u)
    {
        static constexpr std::array<std::array<float, 3>, 5> stops{ { { 0.55f, 0.15f, 1.00f }, { 0.10f, 0.35f, 1.00f },
            { 0.20f, 1.00f, 0.30f }, { 1.00f, 0.90f, 0.10f }, { 1.00f, 0.15f, 0.10f } } };
        const float x = saturate(u) * 4.f;
        const int i = std::min(static_cast<int>(x), 3);
        const float f = x - static_cast<float>(i);
        std::array<float, 3> out{};
        for (int k = 0; k < 3; ++k)
            out[k] = stops[i][k] + (stops[i + 1][k] - stops[i][k]) * f;
        return out;
    }

    /// The radiance added to the sky at `angleDeg` from the antisolar point, per channel.
    inline std::array<float, 3> radianceRgb(float angleDeg, float share, float intensity)
    {
        std::array<float, 3> out{ 0.f, 0.f, 0.f };
        if (!std::isfinite(angleDeg))
            return out;
        const float pt = primaryT(angleDeg);
        const float st = secondaryT(angleDeg);
        const float p = profile(pt);
        const float s = secondaryStrength * profile(st);
        const auto primary = spectrum(pt);
        const auto secondary = spectrum(1.f - st);
        const float scale
            = saturate(share) * (std::isfinite(intensity) ? std::clamp(intensity, 0.f, 2.f) : 0.f) * peakRadiance;
        for (int k = 0; k < 3; ++k)
            out[k] = std::min((primary[k] * p + secondary[k] * s) * scale, hardCapRadiance);
        return out;
    }
}

#endif
