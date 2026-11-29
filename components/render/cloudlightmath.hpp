#ifndef OPENEDEN_RENDER_CLOUDLIGHTMATH_H
#define OPENEDEN_RENDER_CLOUDLIGHTMATH_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <vsg/maths/vec3.h>

#include <components/misc/constants.hpp>

#include "physicalatmospheremath.hpp"
#include "physicalsun.hpp"

/*
 * OpenEden (task 0419, stage D4 of the Community Shaders parity plan; ideas only): the light a volumetric cloud takes
 * from the physical atmosphere. `[Rendering] clouds unified` (off by default; needs the volumetric clouds, the physical
 * atmosphere and its aerial perspective).
 *
 * Sun colour. A cloud at height h meets the sun through the air above h, not through the air above the camera, so at a
 * low sun a cloud top is whiter than the ground. The scene's sun light (`scene.lightDiffuse`) is the camera's. The CPU
 * works out the sun light at the layer's base and top with the same rule the scene's sun light uses
 * (PhysicalSun::lightColourAt, the transmittance from the cloud's radius), once a frame, and the march lerps between
 * the two by the sample's height fraction. Nothing is looked up per pixel, so no new descriptor is needed (the
 * transmittance table is a CPU function of height and elevation).
 *
 * Ambient. The shader takes the sky's hue from the aerial volume's last slice at the pixel (the layers' law, 0404
 * stage 4: PhysicalAtmosphere::skyLayerTint) plus a ground bounce: a share of the sun's light on the ground times the
 * ground albedo, for the underside of the layer.
 *
 * Twin: files/shaders/comp/cloud/cloud.slang (`kGroundAlbedo`, `kGroundBounceShare`, `groundBounce`); change them
 * together (a test reads the constants back).
 */
namespace Render::CloudLight
{
    /// The ground's albedo (the physical atmosphere's, task 0364d1) and the share of the sun's light on the ground that
    /// reaches a cloud's underside as bounce (ours, set by frames in stage d).
    inline constexpr float kGroundAlbedo = PhysicalAtmosphere::groundAlbedo;
    inline constexpr float kGroundBounceShare = 0.25f;

    /// How many times the weather's sun light a cloud's may be (a guard against a table value blowing up; the light
    /// keeps the weather's brightness, so the model never reaches it).
    inline constexpr float kMaxSunScale = 8.f;

    /// The default of `clouds unified haze` (0 to 2).
    inline constexpr float kDefaultHazeScale = 0.35f;

    /// The sun light at height `heightUnits` (game units above the world's sea level plane), as the scene's sun light
    /// is worked out for the camera. `weather` is the weather's linear light, `clearShare` its glare view, `scale` the
    /// air's size of the world, `mieScale` the aerosol factor, `elevation` the sun's, in radians.
    inline vsg::vec3 sunLightAtHeight(const vsg::vec3& weather, float heightUnits, float scale, float elevation,
        float tableElevation, float mieScale, float clearShare)
    {
        const float radius = PhysicalAtmosphere::cameraRadiusKm(heightUnits, scale);
        const vsg::vec3 light
            = PhysicalSun::lightColourAt(weather, radius, elevation, tableElevation, mieScale, clearShare);
        const auto clean = [](float v, float w) {
            if (!std::isfinite(v))
                return std::max(w, 0.f);
            return std::clamp(v, 0.f, std::max(w, 1e-3f) * kMaxSunScale);
        };
        return vsg::vec3(clean(light.x, weather.x), clean(light.y, weather.y), clean(light.z, weather.z));
    }

    /// The same rule with one elevation for both (the colour tables follow the orbit).
    inline vsg::vec3 sunLightAtHeight(
        const vsg::vec3& weather, float heightUnits, float scale, float elevation, float mieScale, float clearShare)
    {
        return sunLightAtHeight(weather, heightUnits, scale, elevation, elevation, mieScale, clearShare);
    }

    /// Task 0419 follow-up a4: the cirrus' sun tint (its material's `emissive.xyz`, which before was
    /// Atmosphere::sunGlowTint). The sun's light at the cirrus altitude `altitudeMeters` (the same function the volume
    /// clouds take their sun from), as a hue: divided by its brightest channel, so the tint keeps the old meaning (the
    /// shader's own `lit` and phase factors give the brightness, and the dark side of the planet). Bad input gives
    /// white.
    inline vsg::vec3 cirrusSunTint(const vsg::vec3& weather, float altitudeMeters, float scale, float elevation,
        float tableElevation, float mieScale, float clearShare)
    {
        const vsg::vec3 white(1.f, 1.f, 1.f);
        if (!std::isfinite(altitudeMeters) || !std::isfinite(scale) || !std::isfinite(elevation)
            || !std::isfinite(tableElevation) || !std::isfinite(mieScale) || !std::isfinite(clearShare)
            || !std::isfinite(weather.x) || !std::isfinite(weather.y) || !std::isfinite(weather.z))
            return white;
        const float heightUnits = altitudeMeters * Constants::UnitsPerMeter;
        const vsg::vec3 light
            = sunLightAtHeight(weather, heightUnits, scale, elevation, tableElevation, mieScale, clearShare);
        const float peak = std::max({ light.x, light.y, light.z });
        if (!(peak > 1e-6f) || !std::isfinite(peak))
            return white;
        return vsg::vec3(light.x / peak, light.y / peak, light.z / peak);
    }

    /// The ground bounce on the layer's underside: the sun's light at the layer's base, times the albedo and the share,
    /// by the sun's height (its sine) and the layer's height fraction (nothing at the top).
    inline vsg::vec3 groundBounce(const vsg::vec3& sunAtBase, float sunUp, float heightFraction)
    {
        const float k
            = kGroundAlbedo * kGroundBounceShare * std::max(sunUp, 0.f) * (1.f - std::clamp(heightFraction, 0.f, 1.f));
        return sunAtBase * k;
    }

    struct Input
    {
        bool enabled = false;
        vsg::vec3 weatherLight{ 0.f, 0.f, 0.f }; // the weather's sun light before the physical hue (linear)
        float clearShare = 1.f;
        // How much of the unified lighting applies, 0 to 1: the weather's glare view (a storm, ash, blight and a
        // blizzard keep the weather's own cloud look, task 0094 W2 and W5) times what the storm amount leaves.
        float share = 1.f;
        // How many times the world scale the air in front of a cloud is taken to be: 1 is the sky's own scale (a cloud
        // 20 km away is 240 km of air, fully hazed), lower keeps distant clouds clearer. Ours, by frames (stage d).
        float hazeScale = kDefaultHazeScale;
        float baseUnits = 0.f; // the layer's base and top, game units
        float topUnits = 0.f;
        float scale = 12.f;
        float elevation = 0.f; // radians
        float mieScale = 1.f;
    };

    /// Three vec4s appended to the cloud parameter block: x of the first is the share (0 to 1) of unified lighting, y
    /// the haze distance scale, `sunBase` and `sunTop` hold the sun light (rgb) at the layer's base and top.
    inline constexpr std::uint32_t paramsVec4s = 3;
    inline constexpr std::uint32_t paramsFloats = paramsVec4s * 4;

    inline std::array<float, paramsFloats> buildParams(const Input& in)
    {
        std::array<float, paramsFloats> p{};
        const bool ok = in.enabled && std::isfinite(in.baseUnits) && std::isfinite(in.topUnits)
            && in.topUnits > in.baseUnits && std::isfinite(in.elevation) && std::isfinite(in.scale)
            && std::isfinite(in.mieScale) && std::isfinite(in.clearShare) && std::isfinite(in.share)
            && std::isfinite(in.weatherLight.x) && std::isfinite(in.weatherLight.y) && std::isfinite(in.weatherLight.z);
        if (!ok)
            return p;
        const vsg::vec3 base
            = sunLightAtHeight(in.weatherLight, in.baseUnits, in.scale, in.elevation, in.mieScale, in.clearShare);
        const vsg::vec3 top
            = sunLightAtHeight(in.weatherLight, in.topUnits, in.scale, in.elevation, in.mieScale, in.clearShare);
        p[0] = std::clamp(in.share, 0.f, 1.f);
        p[1] = std::isfinite(in.hazeScale) ? std::clamp(in.hazeScale, 0.f, 2.f) : kDefaultHazeScale;
        if (!(p[0] > 0.f))
            return std::array<float, paramsFloats>{};
        p[4] = base.x;
        p[5] = base.y;
        p[6] = base.z;
        p[8] = top.x;
        p[9] = top.y;
        p[10] = top.z;
        return p;
    }
}

#endif
