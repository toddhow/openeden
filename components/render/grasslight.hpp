#ifndef OPENEDEN_RENDER_GRASSLIGHT_H
#define OPENEDEN_RENDER_GRASSLIGHT_H

#include <algorithm>
#include <array>
#include <cmath>

namespace Render::GrassLight
{
    using Vec3 = std::array<float, 3>;

    /// The CPU twin of the grass lighting functions in files/shaders/lib/groundcover.slang (task 0390, stage F1 of the
    /// Community Shaders parity plan, `[Rendering] grass lighting`). Change the two together.

    /// How much of a grass card's own normal is kept beside the ground's. A card is a flat quad: its normal points
    /// sideways, so the sun lights half the tufts and leaves the rest dark, whatever the ground under them does.
    /// Skyrim's grass is lit like the ground it stands on; the card's normal only keeps a little shape. Ours (judged by
    /// frames).
    inline constexpr float kCardNormalShare = 0.35f;

    /// The brightest the sun's light through a leaf adds, as a share of the lit colour (ours, judged by frames).
    inline constexpr float kTransmissionGain = 1.2f;

    /// The sharpness of the glow: it shows only when the sun is nearly behind the tuft from the eye (ours).
    inline constexpr float kTransmissionPower = 3.f;

    /// A tuft's base is darker than its tip, as the grass shades itself (ours): the colour share at the root, reaching
    /// 1 at `kBaseShadeHeight` units above it.
    inline constexpr float kBaseShade = 0.65f;
    inline constexpr float kBaseShadeHeight = 32.f;

    inline float dot(const Vec3& a, const Vec3& b)
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    inline Vec3 normalize(const Vec3& v)
    {
        const float length = std::sqrt(dot(v, v));
        if (!(length > 1e-8f))
            return { 0.f, 0.f, 1.f };
        return { v[0] / length, v[1] / length, v[2] / length };
    }

    /// The normal the light sees: the ground's (a unit vector) plus the card's normal turned to the ground's side
    /// (a card has two faces and no front), weighed by `kCardNormalShare`.
    inline Vec3 lightNormal(const Vec3& ground, const Vec3& card)
    {
        const float side = dot(card, ground) >= 0.f ? 1.f : -1.f;
        return normalize({ ground[0] + kCardNormalShare * side * card[0], ground[1] + kCardNormalShare * side * card[1],
            ground[2] + kCardNormalShare * side * card[2] });
    }

    /// The share of the lit colour the sun adds through the leaf. `forward` is the unit direction from the eye to the
    /// tuft, `toSun` the unit direction from the tuft to the sun (the same space), `sunStrength` the sun's brightness
    /// (clamped to 0..1): the glow is only there when the sun is in front of the eye, behind the tuft.
    inline float transmission(const Vec3& forward, const Vec3& toSun, float sunStrength)
    {
        const float t = std::clamp(dot(forward, toSun), 0.f, 1.f);
        return kTransmissionGain * std::pow(t, kTransmissionPower) * std::clamp(sunStrength, 0.f, 1.f);
    }

    /// The tuft's self shade by its height above the root (model units times the instance scale).
    inline float baseShade(float height)
    {
        const float t = std::clamp(height / kBaseShadeHeight, 0.f, 1.f);
        return kBaseShade + (1.f - kBaseShade) * t;
    }
}

#endif
