#ifndef OPENEDEN_RENDER_LIGHTMODEL_H
#define OPENEDEN_RENDER_LIGHTMODEL_H

// OpenEden (task 0376 stage b): Skyrim's light sum for a game pack's surfaces, the C++ twin of
// files/shaders/lib/light/displaylight.slang: change both together.
//
// Skyrim's lighting shader adds its light colours as they are stored (display units): ambient + the directional light +
// each lamp times 1 - (d/r)^2 (nothing at or past its radius), then the sum is used. OpenEden's light list holds the
// colours in linear (View::CollectLights::pack, Render::Hdr::toLinear), and every other reader of that list (water,
// terrain, volumes, GI) needs them so; the display sum therefore encodes each colour back in the shader (a pure power
// law, so encode(toLinear(c)) is c exactly, sign kept for darkness lights), adds, and converts the sum once. A lamp's
// fade, applied to its display colour before the conversion (MWAnim::addLight), is then a plain multiplier.
//
// How the numbers reach the GPU: the spare fourth component of the six ambient-cube faces (Render::AmbientCube, which
// writes 0 there), so the view set has no new binding and no shader gets a new define:
//   [base + 2].w  1 for the display sum, 0 for the linear one (the shaders then do what they did)
//   [base + 3].w  the falloff exponent (Skyrim: 2)
//   [base + 4].w  a factor on each lamp's radius (the list holds the pack's radius, which `[extension.skyrimse] light
//                 falloff` scales by 0.6 for the linear sum)
//   [base + 5].w  a factor on each lamp's display colour
//   [base + 6].w  a factor on the ambient's display colour
//   [base + 7].w  a factor on the directional light's display colour

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include <vsg/maths/vec4.h>

#include "ambientcube.hpp"
#include "hdrmath.hpp"

namespace Render::LightModel
{
    struct Params
    {
        bool mDisplay = false;
        float mExponent = 2.f;
        float mRadiusScale = 1.f;
        float mLampScale = 1.f;
        float mAmbientScale = 1.f;
        float mSunScale = 1.f;
    };

    struct Light
    {
        float mLinear = 0.f; ///< one channel of the light list's colour (linear)
        float mWeight = 0.f; ///< attenuation times lambert (and cone, shadow)
    };

    /// A light list colour back in display units (the inverse of Render::Hdr::toLinear, sign kept).
    inline float encode(float linear)
    {
        return Hdr::toEncoded(linear);
    }

    /// Skyrim's attenuation: 1 - (d/r)^exponent, nothing at or past the radius.
    inline float attenuation(float distance, float radius, float exponent)
    {
        if (!(radius > 0.f) || !(distance < radius))
            return 0.f;
        return 1.f - std::pow(std::max(distance, 0.f) / radius, exponent);
    }

    /// One channel of the sum: the ambient and every light in display units, converted to linear once.
    inline float sumToLinear(const std::vector<Light>& lights, float ambientLinear)
    {
        float sum = encode(ambientLinear);
        for (const Light& l : lights)
            sum += encode(l.mLinear) * l.mWeight;
        return Hdr::toLinear(sum);
    }

    namespace detail
    {
        inline float usable(float v, float fallback, float lo, float hi)
        {
            return std::isfinite(v) && v >= lo && v <= hi ? v : fallback;
        }
    }

    /// Writes the parameters into the spare components of the ambient-cube faces of `header`
    /// (AmbientCube::headerTotalVec4s long). A number that is not finite or out of range takes Skyrim's value.
    inline void write(vsg::vec4* header, const Params& p)
    {
        vsg::vec4* at = header + AmbientCube::base;
        at[2].w = p.mDisplay ? 1.f : 0.f;
        at[3].w = detail::usable(p.mExponent, 2.f, 0.25f, 8.f);
        at[4].w = detail::usable(p.mRadiusScale, 1.f, 0.05f, 10.f);
        at[5].w = detail::usable(p.mLampScale, 1.f, 0.f, 10.f);
        at[6].w = detail::usable(p.mAmbientScale, 1.f, 0.f, 10.f);
        at[7].w = detail::usable(p.mSunScale, 1.f, 0.f, 10.f);
    }
}

#endif
