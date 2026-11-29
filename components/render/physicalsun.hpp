#ifndef OPENEDEN_RENDER_PHYSICALSUN_H
#define OPENEDEN_RENDER_PHYSICALSUN_H

// The physical sun (task 0378, stage D2 of the Community Shaders parity umbrella 0364): with `[Rendering] physical sun`
// the sun's disc takes its colour, brightness and size from the physical atmosphere (task 0364d1) instead of the
// weather's sun colour and a fixed size. The disc is the procedural sun's (task 0047, files/shaders/sky/sun/
// proceduralsun.slang, unchanged): this header only works out the numbers that go into its material, on the CPU, once a
// frame. Standard library, vsg maths and the other two Render math headers only; the C++ twin is the whole of it (no
// shader reads these constants).
//
// Units: the disc's pixel value is `intensity * brightness` in the scene's linear units, where 1.0 is a white surface
// lit by the sun (the same units as the exposure and tonemap passes read, so the automatic exposure of task 0364a
// treats the disc like any other bright thing: it needs no pre-exposure of its own). A real sun is about 46,000 times
// brighter than a lit white wall, far beyond the 100 the disc's shader accepts (Sun::maxIntensity): the disc is "as
// bright as the setting says", reddened and dimmed by the air in between exactly as the sun's light is.
#include <algorithm>
#include <cmath>

#include <vsg/maths/vec3.h>

#include <components/render/physicalatmospheremath.hpp>
#include <components/render/sunmath.hpp>

namespace Render::PhysicalSun
{
    constexpr float pi = 3.14159265358979f;
    /// The real sun's angular radius: 0.2665 degrees (half of 0.533).
    constexpr float realAngularRadius = 0.2665f * pi / 180.f;
    /// The quad the disc is drawn on is 450 units wide at 1000 units (MWRender::CelestialBody): its half width in
    /// units of the distance, which is the tangent of the angle from the quad's centre to its edge.
    constexpr float quadHalfWidthRatio = 0.225f;
    /// The disc a viewer sees: multiples of the real size (a real sun is 14 pixels across in a 60 degree view at 1600
    /// pixels; a game wants it larger).
    constexpr float defaultSize = 4.f;
    constexpr float minSize = 1.f;
    constexpr float maxSize = 40.f;
    /// The disc's brightness before the air takes its share (the clamp is Sun::maxIntensity). 12 keeps an orange sun
    /// orange after the tonemap (60 clipped every channel to white: frames of task 0378).
    constexpr float defaultIntensity = 12.f;

    inline float clampSize(float size)
    {
        if (std::isnan(size))
            return defaultSize;
        return std::clamp(size, minSize, maxSize);
    }

    /// The disc's radius as a fraction of the quad's half width, for an angular radius: tan(angle) over the quad's
    /// half width ratio, inside the limits of the procedural disc.
    inline float discRadiusFor(float angularRadius)
    {
        const float fraction = std::tan(std::max(angularRadius, 0.f)) / quadHalfWidthRatio;
        return std::clamp(fraction, Sun::minDiscRadius, Sun::maxDiscRadius);
    }

    inline float discRadiusForSize(float size)
    {
        return discRadiusFor(realAngularRadius * clampSize(size));
    }

    /// The share of the sun's light that reaches a camera at `radiusKm` from the planet's centre when the sun is
    /// `elevation` radians above the horizon (negative below it): nothing when the ground is in the way.
    inline vsg::vec3 sunTransmittance(float radiusKm, float elevation, float mieScale)
    {
        const float mu = std::sin(elevation);
        if (PhysicalAtmosphere::rayHitsGround(radiusKm, mu))
            return vsg::vec3(0.f, 0.f, 0.f);
        return PhysicalAtmosphere::transmittanceToTop(radiusKm, mu, mieScale);
    }

    struct Disc
    {
        vsg::vec3 colour{ 0.f, 0.f, 0.f }; // display encoded, the largest channel 1 (the shader decodes it by 2.2)
        float intensity = 0.f; // the pbr.x of the sun's material: how many times a lit white surface
    };

    /// The disc from the transmittance: the colour is its hue (so a sunset sun is orange and a high one nearly white),
    /// the brightness the setting times its largest channel (a low sun is also dimmer). A zero transmittance is a
    /// sun that is not there.
    inline Disc discFor(const vsg::vec3& transmittance, float intensity)
    {
        Disc disc;
        const float peak = std::max({ transmittance.x, transmittance.y, transmittance.z });
        if (!(peak > 1e-6f))
            return disc;
        const float encode = 1.f / 2.2f;
        disc.colour = vsg::vec3(std::pow(std::clamp(transmittance.x / peak, 0.f, 1.f), encode),
            std::pow(std::clamp(transmittance.y / peak, 0.f, 1.f), encode),
            std::pow(std::clamp(transmittance.z / peak, 0.f, 1.f), encode));
        const float base = std::isnan(intensity) ? defaultIntensity : intensity;
        disc.intensity = std::clamp(base * peak, 0.f, Sun::maxIntensity);
        return disc;
    }
    /// The transmittance below which the sun's light is still fading out toward the horizon (the largest channel).
    constexpr float lightFadePeak = 0.1f;

    /// The sun's light colour on the world (linear), from the weather's own: the hue is the air's (the transmittance
    /// toward the sun, so an orange low sun and a white high one), the brightness stays the weather's (its tables
    /// already dim a sunset: no second dimming). `clearShare` (the weather's glare view: 1 clear, 0 storm) keeps a
    /// cloudy weather's own colour, and the share fades in over the transmittance so the sun at the horizon, and one
    /// behind the ground (transmittance 0, so the night's mirrored moon light too), take nothing.
    inline vsg::vec3 lightColour(const vsg::vec3& weather, const vsg::vec3& transmittance, float clearShare)
    {
        const auto luma = [](const vsg::vec3& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
        const float peak = std::max({ transmittance.x, transmittance.y, transmittance.z });
        const float weatherLuma = luma(weather);
        if (!(peak > 1e-6f) || !(weatherLuma > 1e-6f))
            return weather;
        const vsg::vec3 hue(transmittance.x / peak, transmittance.y / peak, transmittance.z / peak);
        const vsg::vec3 physical = hue * (weatherLuma / luma(hue));
        const float fade = std::clamp(peak / lightFadePeak, 0.f, 1.f);
        const float share = std::clamp(clearShare, 0.f, 1.f) * fade * fade * (3.f - 2.f * fade);
        return vsg::vec3(weather.x + (physical.x - weather.x) * share, weather.y + (physical.y - weather.y) * share,
            weather.z + (physical.z - weather.z) * share);
    }
    /// Twilight: the sun's light keeps the air's hue until the sun is `twilightStart` below the horizon (the sky's
    /// afterglow), and takes the weather's colour again below that, so crossing the horizon does not pop the hue the
    /// way the ground blocking the direct ray would.
    constexpr float twilightStart = -2.f * pi / 180.f;
    constexpr float twilightEnd = 2.f * pi / 180.f;
    /// The lowest elevation the light's transmittance is worked out at (just above the horizon: the ground-blocked ray
    /// has no light at all, a step the afterglow does not have).
    constexpr float lightMinElevation = 0.3f * pi / 180.f;

    inline float twilightShare(float elevation)
    {
        const float x = std::clamp((elevation - twilightStart) / (twilightEnd - twilightStart), 0.f, 1.f);
        return x * x * (3.f - 2.f * x);
    }

    /// The whole rule for the scene's sun light: `weather` is the weather's linear colour, the camera is at `radiusKm`
    /// from the planet's centre, `clearShare` the weather's glare view. Task 0418: the hue comes from the drawn orbit's
    /// `elevation`, but the twilight share (where the light gives way to the weather's own) follows `tableElevation`,
    /// the height the colour tables (and so the ambient and the sky) are driven by. Morrowind's orbit is at 0 degrees
    /// from hour 6 while the tables are still at -14.5 degrees: with the orbit's share the light was the air's red
    /// while the ambient was still the night-blue sunrise start, and the clouds came out magenta.
    inline vsg::vec3 lightColourAt(const vsg::vec3& weather, float radiusKm, float elevation, float tableElevation,
        float mieScale, float clearShare)
    {
        const vsg::vec3 transmittance = sunTransmittance(radiusKm, std::max(elevation, lightMinElevation), mieScale);
        const vsg::vec3 tinted = lightColour(weather, transmittance, clearShare);
        const float share = twilightShare(tableElevation);
        return vsg::vec3(weather.x + (tinted.x - weather.x) * share, weather.y + (tinted.y - weather.y) * share,
            weather.z + (tinted.z - weather.z) * share);
    }

    /// The rule with one height for both (the colour tables follow the orbit).
    inline vsg::vec3 lightColourAt(
        const vsg::vec3& weather, float radiusKm, float elevation, float mieScale, float clearShare)
    {
        return lightColourAt(weather, radiusKm, elevation, elevation, mieScale, clearShare);
    }

    /// Task 0378 stage 3: the tint of a moon seen through the air. The weather's moon colour is the moon high in the
    /// sky; the tint is the transmittance toward the moon relative to the transmittance straight up, per channel, so a
    /// moon near the horizon is warm and dim and one overhead is untouched. Worked out at `max(elevation,
    /// lightMinElevation)` like the sun's light (no step when the ground starts to hide it; the moon's own alpha and
    /// shadow blend decide when it is seen).
    inline vsg::vec3 moonTint(float radiusKm, float elevation, float mieScale)
    {
        const vsg::vec3 up = sunTransmittance(radiusKm, 0.5f * pi, mieScale);
        const vsg::vec3 at = sunTransmittance(radiusKm, std::max(elevation, lightMinElevation), mieScale);
        const auto ratio = [](float a, float b) { return b > 1e-6f ? std::clamp(a / b, 0.f, 1.f) : 0.f; };
        return vsg::vec3(ratio(at.x, up.x), ratio(at.y, up.y), ratio(at.z, up.z));
    }
}

#endif
