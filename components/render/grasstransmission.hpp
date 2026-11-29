#ifndef OPENEDEN_RENDER_GRASSTRANSMISSION_H
#define OPENEDEN_RENDER_GRASSTRANSMISSION_H

#include <algorithm>
#include <cmath>

#include <components/render/grasslight.hpp>

namespace Render::GrassTransmission
{
    /// The CPU twin of the grass transmission term in files/shaders/default/default.frag.slang (task 0413, stage F4 of
    /// the Community Shaders parity plan, `[Rendering] grass transmission`). Change the two together.
    ///
    /// Task 0390 already added the sun through the leaf in the VERTEX stage, as a multiplier of the lit colour that
    /// knew nothing of the sun's shadow: a tuft in a tree's or a building's shadow glowed as much as one in the sun.
    /// This term is evaluated per PIXEL, scaled by the pixel's own sun shadow, and takes the place of the vertex term
    /// when on. It uses the same lobe and gain (one lobe, not two), so a fully lit tuft looks as it did.
    inline constexpr float kGain = GrassLight::kTransmissionGain;
    inline constexpr float kPower = GrassLight::kTransmissionPower;

    /// A grass tuft's material mark (ambient alpha), above task 0397's foliage band (`> 3.5` and `< 4.5`), so a tuft is
    /// never taken for a leaf card (whose normal that rule turns to the eye). Change it with the shader and
    /// MWRender::kGrassTransmissionMark.
    inline constexpr float kMark = 5.f;
    inline constexpr float kMarkThreshold = 4.5f;

    /// The share of the sun's diffuse light that comes through the blade, added to the tuft's diffuse light before the
    /// albedo is applied. `eyeDotSun` is the dot product of the direction from the eye to the tuft with the direction
    /// toward the sun; `sunShadow` the pixel's sun visibility (0 shadowed, 1 lit); `strength` the setting.
    inline float share(float eyeDotSun, float sunShadow, float strength)
    {
        const float forward = std::clamp(eyeDotSun, 0.f, 1.f);
        return strength * kGain * std::pow(forward, kPower) * std::clamp(sunShadow, 0.f, 1.f);
    }
}

#endif
