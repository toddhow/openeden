#ifndef OPENEDEN_RENDER_WEATHERTRANSITION_H
#define OPENEDEN_RENDER_WEATHERTRANSITION_H

// OpenEden (task 0094, stage W4): smooth weather transitions. No game types, no shader, no clock, no allocation.
//
// In plain words. While the weather manager moves from one weather to the next, its precipitation alpha falls to 0 at
// the next weather's rain threshold and rises again (a V), and the weather state of stage W0 is derived from it, so a
// rain to thunderstorm transition makes the storminess dip to nothing in the middle and the storm clouds, the wetness
// and the rest follow the dip. With `weather smooth transitions` on, the storm parameters (storminess, the cloud
// targets) instead come from the two weathers' OWN full states, blended by one shared easing of the transition factor,
// so they rise (or fall) together, never dip, and join their neighbours with no jump at factor 0 and 1. The wetness
// and snow targets read the same easing. A bounded slew (`Smoother`) sits on top, so a rapid `ChangeWeather` that
// moves the target cannot make the look flicker. The visible particles (rain, snow) keep the vanilla alpha ramp, only
// eased at its ends (`easedAlpha`), so they never start at a pop.

#include <algorithm>
#include <cmath>

#include <components/render/weatherstate.hpp>

namespace Render::WeatherTransition
{
    /// The storm look moves at most this much (0 to 1 scale) a second toward its target: a full change takes 2 s.
    constexpr float stormSlewPerSecond = 0.5f;

    inline float finiteOr(float value, float fallback)
    {
        return std::isfinite(value) ? value : fallback;
    }

    /// The shared easing: smootherstep of the transition factor (0 to 1), flat at both ends. Bad input is 0.
    inline float ease(float f)
    {
        // In double: the float polynomial rounds to a value that is not monotone next to 1.
        const double x = std::clamp(static_cast<double>(finiteOr(f, 0.f)), 0.0, 1.0);
        return static_cast<float>(x * x * x * (x * (x * 6.0 - 15.0) + 10.0));
    }

    /// The precipitation alpha with the ramp's ends eased (the vanilla alpha ramps linearly).
    inline float easedAlpha(float alpha)
    {
        return ease(alpha);
    }

    /// `WeatherState::intensityOf` with the eased alpha.
    inline float easedIntensityOf(WeatherState::Precipitation kind, float alpha, int rainMaxRaindrops)
    {
        return WeatherState::intensityOf(kind, easedAlpha(alpha), rainMaxRaindrops);
    }

    /// How hard a weather wets the ground at full strength: rain by its drop count against the heaviest rain (so a
    /// light rain wets less than a downpour); nothing else wets.
    inline float wetnessTargetOf(WeatherState::Precipitation kind, int rainMaxRaindrops)
    {
        if (kind != WeatherState::Precipitation::Rain)
            return 0.f;
        return WeatherState::saturate(
            static_cast<float>(std::max(rainMaxRaindrops, 0)) / WeatherState::heaviestRaindrops);
    }

    /// The wetness target between two weathers' targets, by the eased factor.
    inline float blendedWetnessTarget(float a, float b, float factor)
    {
        if (!std::isfinite(a) || !std::isfinite(b))
            return 0.f;
        const float t = ease(factor);
        return std::clamp(a * (1.f - t) + b * t, 0.f, 1.f);
    }

    /// One step toward a target, at most `perSecond * dt`; bad numbers leave the value alone.
    inline float slew(float current, float target, float dt, float perSecond)
    {
        if (!std::isfinite(current) || !std::isfinite(target) || !std::isfinite(dt) || !std::isfinite(perSecond)
            || dt <= 0.f || perSecond <= 0.f)
            return current;
        const float step = perSecond * dt;
        if (target > current)
            return std::min(current + step, target);
        return std::max(current - step, target);
    }

    /// The state between two weathers' full states by the eased factor. The ends are exact (a or b). The kind and
    /// the strike fields come from the nearer one; the numbers blend; the wind direction blends and is made a unit
    /// vector again (kept as the nearer one's when the two cancel).
    inline WeatherState::State blend(const WeatherState::State& a, const WeatherState::State& b, float factor)
    {
        const float t = ease(factor);
        if (t <= 0.f)
            return a;
        if (t >= 1.f)
            return b;
        const auto mix = [t](float x, float y) { return x * (1.f - t) + y * t; };
        WeatherState::State out = t < 0.5f ? a : b;
        out.intensity = mix(a.intensity, b.intensity);
        out.windSpeed = mix(a.windSpeed, b.windSpeed);
        out.storminess = mix(a.storminess, b.storminess);
        out.cloud.coverage = mix(a.cloud.coverage, b.cloud.coverage);
        out.cloud.baseMeters = mix(a.cloud.baseMeters, b.cloud.baseMeters);
        out.cloud.thicknessMeters = mix(a.cloud.thicknessMeters, b.cloud.thicknessMeters);
        out.cloud.darkness = mix(a.cloud.darkness, b.cloud.darkness);
        out.cloud.anvil = mix(a.cloud.anvil, b.cloud.anvil);
        float dir[3];
        float length = 0.f;
        for (int i = 0; i < 3; ++i)
        {
            dir[i] = mix(a.windDir[i], b.windDir[i]);
            length += dir[i] * dir[i];
        }
        length = std::sqrt(length);
        if (length > 1e-4f && std::isfinite(length))
            for (int i = 0; i < 3; ++i)
                out.windDir[i] = dir[i] / length;
        return out;
    }

    /// Follows a target state with a bounded slew on the storm look (storminess and the cloud targets); everything
    /// else is taken from the target as it comes. The first step adopts the target.
    struct Smoother
    {
        bool started = false;
        WeatherState::State value;

        const WeatherState::State& step(const WeatherState::State& target, float dt)
        {
            if (!started)
            {
                value = target;
                started = true;
                return value;
            }
            if (!std::isfinite(dt) || dt <= 0.f)
                return value;
            const WeatherState::State before = value;
            value = target;
            value.storminess = slew(before.storminess, target.storminess, dt, stormSlewPerSecond);
            value.cloud.coverage = slew(before.cloud.coverage, target.cloud.coverage, dt, stormSlewPerSecond);
            value.cloud.darkness = slew(before.cloud.darkness, target.cloud.darkness, dt, stormSlewPerSecond);
            value.cloud.anvil = slew(before.cloud.anvil, target.cloud.anvil, dt, stormSlewPerSecond);
            return value;
        }

        void reset() { started = false; }
    };
}

#endif
