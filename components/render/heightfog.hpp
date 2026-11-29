#ifndef OPENEDEN_COMPONENTS_RENDER_HEIGHTFOG_H
#define OPENEDEN_COMPONENTS_RENDER_HEIGHTFOG_H

#include <algorithm>
#include <cmath>

namespace Render::HeightFog
{
    /**
     * Near-scene exponential height fog (task 0388, stage D7 of the Community Shaders parity plan; ideas only).
     * The CPU twin of the fog code in applyMain of files/shaders/comp/physicalatmosphere/physicalatmosphere.slang:
     * change both together (RenderPhysicalAtmosphereShader reads the constants back).
     *
     * The density falls off exponentially with height above a reference ground, d(h) = d0 * exp(-h / H), where the
     * reference is the terrain under the camera (so lower land, a valley or a river bank, holds denser mist than the
     * ground the camera stands on and higher land holds less). d0 is per game unit.
     */
    // The exponent at the camera is clamped (a camera in a deep hole does not get an unbounded density) and so is the
    // change over a ray.
    inline constexpr float maxStartExponent = 3.f;
    inline constexpr float minStartExponent = -30.f;
    inline constexpr float maxRayExponent = 6.f;
    inline constexpr float minRayExponent = -30.f;
    // Per game unit before the user's scale: with the weights below, mist at dawn thins the view to about 3 km at
    // ground level and a fog weather to about 1 km (starting values, by eye).
    inline constexpr float baseDensity = 1.2e-4f;
    // Weights of the three sources.
    inline constexpr float dayWeight = 0.25f; // always some mist
    inline constexpr float twilightGain = 1.f; // dawn and dusk
    inline constexpr float weatherGain = 3.f; // a fog weather
    // The sun's elevation (degrees) of the strongest twilight mist and its width.
    inline constexpr float twilightCentreDegrees = 2.f;
    inline constexpr float twilightWidthDegrees = 8.f;
    // The weather fog depth (Aerial::fogDepthFromRange; measured on Skyrim weathers: SkyrimClear 0.48, SkyrimFog 0.73;
    // Morrowind: clear 0.69, storm 1.0) where a fog weather's share starts and where it is whole.
    inline constexpr float weatherDepthStart = 0.65f;
    inline constexpr float weatherDepthFull = 0.75f;
    // The colour of the mist is the air's in-scattered light along a nearly level ray: the slope of that ray is the
    // pixel's, clamped to this range, and it is this long (km, the atmosphere's own units).
    inline constexpr float mistMinSlope = 0.01f;
    inline constexpr float mistMaxSlope = 0.1f;
    inline constexpr float mistLengthKm = 40.f;
    // The most the fog can cover a pixel.
    inline constexpr float maxOpacity = 0.9f;

    inline float twilightWeight(float sunElevationRadians)
    {
        const float degrees = sunElevationRadians * (180.f / 3.14159265358979f);
        const float x = (degrees - twilightCentreDegrees) / twilightWidthDegrees;
        return std::exp(-x * x);
    }

    inline float weatherWeight(float fogDepth)
    {
        return std::clamp((fogDepth - weatherDepthStart) / (weatherDepthFull - weatherDepthStart), 0.f, 1.f);
    }

    /// The density at the reference ground, per game unit. scale is the user's multiplier (0 is off).
    inline float groundDensity(float fogDepth, float sunElevationRadians, float scale)
    {
        if (!(scale > 0.f))
            return 0.f;
        return baseDensity * scale
            * (dayWeight + twilightGain * twilightWeight(sunElevationRadians) + weatherGain * weatherWeight(fogDepth));
    }

    /// The optical depth along a ray of length dist (game units) that starts cameraAboveGround units above the
    /// reference ground and rises dz units per unit of length (dz = the ray's z, -1 to 1). invHeight is 1 / H.
    inline float opticalDepth(float d0, float invHeight, float cameraAboveGround, float dz, float dist)
    {
        if (!(d0 > 0.f) || !(dist > 0.f))
            return 0.f;
        const float a0 = std::clamp(-cameraAboveGround * invHeight, minStartExponent, maxStartExponent);
        const float k = dz * invHeight;
        const float kd = k * dist;
        const float integral
            = std::fabs(kd) < 1e-4f ? dist : (1.f - std::exp(std::clamp(-kd, minRayExponent, maxRayExponent))) / k;
        return d0 * std::exp(a0) * integral;
    }

    inline float opacity(float tau)
    {
        return maxOpacity * (1.f - std::exp(-std::max(tau, 0.f)));
    }
}

#endif
