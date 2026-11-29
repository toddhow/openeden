#ifndef OPENEDEN_RENDER_STORMCLOUDMATH_H
#define OPENEDEN_RENDER_STORMCLOUDMATH_H

#include <algorithm>
#include <array>
#include <cmath>

#include "cloudvolumemath.hpp"

/*
 * OpenEden (task 0094, stage W2): the pure maths of the storm clouds. No VSG or game types, no device.
 *
 * Storm clouds change the volumetric cloud layer (task 0042) when the weather is stormy: the base comes down (1500 m
 * toward 800 m), the top goes up (an anvil widens the density near the ceiling), the underside gets darker and the
 * layer gets large-scale cells with dark cores and gaps. One number drives it all, the storm AMOUNT: the weather's
 * storminess (`Render::WeatherState`, W0) times the setting's strength, eased on game time so a `ChangeWeather` does
 * not flicker. At amount 0 every function here is the identity of the 0042 maths (bit equal), so fair weather and the
 * setting off cost and change nothing. `files/shaders/comp/cloud/cloud.slang` repeats the shape functions
 * (`stormGradient`, the cell offset, the underside) and a test reads its constants back: change them together.
 */
namespace Render::StormClouds
{
    // The vanilla storm's reach (chosen by looking at frames).
    constexpr float stormBaseMeters = 800.f;
    constexpr float topRaiseMeters = 700.f; // the top rises this much at full amount
    constexpr float anvilRaiseMeters = 800.f; // and this much more with a full anvil
    constexpr float coverageBoost = 0.2f; // added to the weather's coverage at full amount
    constexpr float anvilShoulder = 0.9f; // the height fraction where the top starts to fall off with a full anvil
    constexpr float coreRange = 0.25f; // the cell modulation's reach in coverage at full amount
    constexpr float coreBias = 0.1f; // the cells lean toward gaps by this much (a solid sheet shows no structure)
    constexpr float undersideDarkness = 0.35f; // how much light the base loses at full amount
    constexpr float undersideReach = 0.7f; // the height fraction up to which the darkening fades out
    constexpr float sunDimming = 0.15f;
    constexpr float ambientDimming = 0.15f;
    constexpr float extinctionBoost = 0.15f;
    // The eased amount rises over about 6 s of game time and falls over about 9 s; a target within the dead band of
    // the current value (other than the ends 0 and 1) is ignored.
    constexpr float riseSeconds = 6.f;
    constexpr float fallSeconds = 9.f;
    constexpr float deadBand = 0.03f;

    struct Settings
    {
        bool enabled = false;
        bool anvil = false;
        float strength = 1.f;
    };

    inline float saturate(float v)
    {
        return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
    }

    /// The storm amount, 0 to 1: the weather's storminess times the strength; 0 when off.
    inline float amountOf(const Settings& settings, float storminess)
    {
        if (!settings.enabled)
            return 0.f;
        return saturate(storminess) * saturate(settings.strength);
    }

    /// The anvil amount, 0 to 1: the weather's anvil target (a thunderstorm) times the amount, only with the setting.
    inline float anvilOf(const Settings& settings, float anvilTarget, float amount)
    {
        if (!settings.enabled || !settings.anvil)
            return 0.f;
        return saturate(anvilTarget) * saturate(amount);
    }

    /// The layer's base in metres: lowered by the amount, never above the vanilla one.
    inline float baseMeters(float amount)
    {
        return CloudVolume::layerBaseMeters + (stormBaseMeters - CloudVolume::layerBaseMeters) * saturate(amount);
    }

    inline float topMeters(float amount, float anvil)
    {
        const float a = saturate(amount);
        return CloudVolume::layerTopMeters + topRaiseMeters * a + anvilRaiseMeters * saturate(anvil) * a;
    }

    /// The weather's coverage with the storm's boost.
    inline float coverage(float vanilla, float amount)
    {
        return std::clamp(saturate(vanilla) + coverageBoost * saturate(amount), 0.f, 1.f);
    }

    /// `CloudVolume::heightGradient` with the top's fall-off starting higher by the anvil amount (0: bit equal).
    inline float heightGradient(float fraction, float anvil)
    {
        const float f = saturate(fraction);
        const float shoulder = 0.6f + (anvilShoulder - 0.6f) * saturate(anvil);
        return CloudVolume::smoothstep(0.f, 0.1f, f) * (1.f - CloudVolume::smoothstep(shoulder, 1.f, f));
    }

    /// The cell modulation added to the coverage: `noise` is a 0 to 1 large-scale noise value; the cells are dark cores
    /// (above the lean) and gaps (below it), odd about the noise value 0.5 + coreBias / (2 coreRange) and 0 at amount
    /// 0.
    inline float coreOffset(float noise, float amount)
    {
        return ((saturate(noise) - 0.5f) * 2.f * coreRange - coreBias) * saturate(amount);
    }

    /// The share of light that stays at height fraction `fraction` (the underside is the darkest).
    inline float undersideLight(float fraction, float amount)
    {
        const float reach = 1.f - CloudVolume::smoothstep(0.f, undersideReach, saturate(fraction));
        return 1.f - undersideDarkness * saturate(amount) * reach;
    }

    inline float sunScale(float amount)
    {
        return 1.f - sunDimming * saturate(amount);
    }
    inline float ambientScale(float amount)
    {
        return 1.f - ambientDimming * saturate(amount);
    }
    inline float extinctionScale(float amount)
    {
        return 1.f + extinctionBoost * saturate(amount);
    }

    /// Moves `current` toward `target` over game time: rate limited, with a dead band so a target that flips back and
    /// forth inside it changes nothing; the ends 0 and 1 are always reached.
    inline float easeAmount(float current, float target, float seconds)
    {
        const float c = saturate(current);
        const float t = saturate(target);
        const float dt = std::isfinite(seconds) ? std::max(seconds, 0.f) : 0.f;
        const float difference = t - c;
        const bool end = t <= 0.f || t >= 1.f;
        if (!end && std::fabs(difference) < deadBand)
            return c;
        const float step = dt / (difference > 0.f ? riseSeconds : fallSeconds);
        const float moved = c + std::clamp(difference, -step, step);
        return std::clamp(moved, 0.f, 1.f);
    }

    /// The share of the sky the volume draws (`CloudVolume::volumeShareTarget` is the vanilla rule: 0 for the weathers
    /// with a wind over the storm speed and for a land fog depth of 1 or more, which includes the thunderstorm). With
    /// the storm clouds on, a weather that rains and is not a wind storm (ash, blight, blizzard) takes the volume
    /// fully, so the thunderstorm gets its storm sky; every other weather keeps the vanilla rule.
    inline float shareTarget(const Settings& settings, bool isStorm, bool raining, float landFogDepth)
    {
        if (settings.enabled && !isStorm && raining)
            return 1.f;
        return CloudVolume::volumeShareTarget(isStorm, landFogDepth);
    }

    /// The storm vec4 of the parameter block (cloudvolumegpu.hpp): amount, anvil, the underside's strength, the cell
    /// modulation's strength (a share of `coreRange`, which the shader repeats). All zero for no storm.
    inline std::array<float, 4> buildParams(float amount, float anvil)
    {
        const float a = saturate(amount);
        return { a, saturate(anvil), undersideDarkness * a, a };
    }
}

#endif
