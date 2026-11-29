#ifndef OPENEDEN_RENDER_RAINDROPSMATH_H
#define OPENEDEN_RENDER_RAINDROPSMATH_H

#include <algorithm>
#include <cmath>

namespace Render::Raindrops
{
    /*
     * The pure parts of the raindrops on the camera lens (task 0387, stage B4 of the Community Shaders parity plan;
     * ideas only, no code of any other project). One compute pass (files/shaders/post/raindrops.slang) after the lens
     * effects draws drops of water on the lens that refract the picture behind them, slide down and dry away. This
     * file is the C++ twin of the pass's schedule (the constants are read back from the shader by a test) and needs no
     * Vulkan.
     *
     * The picture is cut into square cells (two sizes: a layer of large drops and one of small ones). Each cell holds
     * at most one drop at a time. A drop lives one cycle (a period of PERIOD_MIN to PERIOD_MAX seconds, a length and a
     * phase taken from a hash of the cell, so nothing is random at run time): it grows, holds, slides down and dries
     * away; then the cell's next cycle begins with a new drop. A cell with no drop in the cycle (its number is above
     * what the wetness allows) stays clear.
     */

    constexpr int layerCount = 2;
    // The side of a cell in picture heights: large drops first, small ones second.
    constexpr float layerCell[layerCount] = { 0.22f, 0.09f };

    constexpr float periodMin = 10.f;
    constexpr float periodMax = 20.f;
    constexpr float holdMin = 1.5f;
    constexpr float holdMax = 4.f;
    constexpr float slideDuration = 5.f;
    // How far (in cells) a drop slides down in a cycle.
    constexpr float slideMax = 0.3f;
    // Seconds a drop takes to grow to its size.
    constexpr float growTime = 0.4f;
    // A drop shrinks away between these fractions of its period.
    constexpr float dryStart = 0.7f;
    constexpr float dryEnd = 0.95f;
    // The share of cells that hold a drop while the lens is fully wet.
    constexpr float densityCap = 0.65f;
    // Where a drop sits in its cell and how large it is, all in cell units (a cell is 1 by 1).
    constexpr float radiusMin = 0.10f;
    constexpr float radiusMax = 0.20f;
    constexpr float startMin = 0.28f;
    constexpr float startMax = 0.42f;
    constexpr float centreXMin = 0.30f;
    constexpr float centreXMax = 0.70f;
    // A drop is this much taller than wide (it is stretched along its slide).
    constexpr float stretch = 1.2f;

    // How fast the lens wets and dries (per second, exponential).
    constexpr float riseRate = 0.5f;
    constexpr float fallRate = 0.1f;

    inline float smoothstep(float a, float b, float x)
    {
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // What the lens is heading for: the weather's rain strength while it rains outdoors above water, else dry.
    inline float target(bool raining, float rainAlpha, bool underwater)
    {
        if (!raining || underwater || !std::isfinite(rainAlpha))
            return 0.f;
        return std::clamp(rainAlpha, 0.f, 1.f);
    }

    // Follow the target over the frame's time: wetting is quick, drying is slow.
    inline float follow(float current, float goal, float dt)
    {
        if (!std::isfinite(goal) || !std::isfinite(dt) || !std::isfinite(current))
            return std::isfinite(current) ? std::clamp(current, 0.f, 1.f) : 0.f;
        goal = std::clamp(goal, 0.f, 1.f);
        const float rate = goal > current ? riseRate : fallRate;
        const float k = 1.f - std::exp(-rate * std::clamp(dt, 0.f, 0.25f));
        return std::clamp(current + (goal - current) * k, 0.f, 1.f);
    }

    // 1 when the cell whose luck number is h0 (0 to 1) holds a drop at this wetness, fading in over a tenth of the
    // range so a drop shrinks away as the lens dries instead of popping.
    inline float presence(float wet, float h0)
    {
        return smoothstep(h0, h0 + 0.1f, wet * densityCap);
    }

    // The size of a drop at this age (seconds into its cycle) as a share of its full size: it grows, then dries away.
    inline float lifeFactor(float age, float period)
    {
        return smoothstep(0.f, growTime, age) * (1.f - smoothstep(dryStart * period, dryEnd * period, age));
    }

    // How far down (in cells) a drop has slid at this age: it waits `hold` seconds, then slides over `duration`
    // seconds, with a little stop and go.
    inline float slide(float age, float hold, float duration)
    {
        const float x = smoothstep(0.f, 1.f, (age - hold) / duration);
        return slideMax * (x + 0.03f * std::sin(18.f * x) * std::sin(3.14159265f * x));
    }
}

#endif
