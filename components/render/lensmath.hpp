#ifndef OPENEDEN_RENDER_LENSMATH_H
#define OPENEDEN_RENDER_LENSMATH_H

#include <algorithm>
#include <cmath>

namespace Render::Lens
{
    /*
     * The pure parts of the lens effects (task 0383, stage B3 of the Community Shaders parity plan; ideas only, no code
     * of any other project): a vignette, a radial colour fringe (chromatic aberration) and a lens flare of ghosts
     * of the sun. One compute pass (files/shaders/post/lens.slang) after motion blur does all three on the HDR scene.
     * This file is the C++ twin of those formulas (the constants are read back from the shader by a test) and needs no
     * Vulkan.
     *
     * Radius: the distance of a pixel from the middle of the picture, 0 there and 1 at a corner (aspect corrected).
     */

    constexpr float vignetteStart = 0.35f;
    constexpr float vignetteEnd = 1.0f;
    constexpr int ghostCount = 4;
    // Where each ghost lies on the line from the picture's middle through the sun (1 is the sun itself, negative is
    // on the far side of the middle), its radius (of the picture's height), its strength and its tint.
    constexpr float ghostPosition[ghostCount] = { -0.4f, -0.9f, 0.55f, -1.5f };
    constexpr float ghostRadius[ghostCount] = { 0.07f, 0.13f, 0.05f, 0.2f };
    constexpr float ghostStrength[ghostCount] = { 1.0f, 0.5f, 0.8f, 0.25f };
    // The brightness of a full-strength ghost in the HDR scene's linear units, before the setting.
    constexpr float flareBrightness = 1.8f;
    // The flare is whole while the sun is inside the picture and gone when it is this far out (0: middle, 1: edge).
    constexpr float flareFadeStart = 0.9f;
    constexpr float flareFadeEnd = 1.3f;
    // How fast the occlusion query's answer is followed (per second).
    constexpr float visibilityRate = 8.f;

    inline float smoothstep(float a, float b, float x)
    {
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // 0 in the middle, 1 at a corner. u and v are texture coordinates (0 to 1).
    inline float radius(float u, float v, float aspect)
    {
        const float x = (u - 0.5f) * aspect;
        const float y = v - 0.5f;
        const float corner = 0.5f * std::sqrt(aspect * aspect + 1.f);
        if (!(corner > 0.f))
            return 0.f;
        return std::sqrt(x * x + y * y) / corner;
    }

    // The colour is multiplied by this: 1 inside the start radius, falling to 1 - strength at the corner.
    inline float vignetteFactor(float r, float strength)
    {
        if (!std::isfinite(r) || !std::isfinite(strength))
            return 1.f;
        return 1.f - std::clamp(strength, 0.f, 1.f) * smoothstep(vignetteStart, vignetteEnd, r);
    }

    // The red channel is read this much (of the offset from the middle) farther out and the blue this much nearer in;
    // strength is a fraction (0.006 for 0.6 percent), r the radius of the pixel.
    inline float aberrationScale(float r, float strength)
    {
        if (!std::isfinite(r) || !std::isfinite(strength))
            return 0.f;
        return std::max(strength, 0.f) * std::clamp(r, 0.f, 1.5f);
    }

    // The shape of a ghost: t is the distance from its centre over its radius. A soft disc, brighter at its edge.
    inline float ghostShape(float t)
    {
        if (!std::isfinite(t) || t >= 1.f)
            return 0.f;
        const float body = 0.3f + 0.7f * smoothstep(0.3f, 1.f, t);
        return body * (1.f - smoothstep(0.85f, 1.f, t));
    }

    // 1 while the sun's picture coordinates are inside the picture, 0 when it is well outside.
    inline float screenFade(float u, float v)
    {
        if (!std::isfinite(u) || !std::isfinite(v))
            return 0.f;
        const float d = 2.f * std::max(std::fabs(u - 0.5f), std::fabs(v - 0.5f));
        return 1.f - smoothstep(flareFadeStart, flareFadeEnd, d);
    }

    struct Vec2
    {
        float u;
        float v;
        bool valid;
    };

    // The sun's picture coordinates from its direction in view space (the camera looks along minus z) and the
    // projection's [0][0] and [1][1], as the other post passes turn a direction into a texel. Not valid when the sun
    // is behind the camera.
    inline Vec2 sunUv(float viewX, float viewY, float viewZ, float projectionX, float projectionY)
    {
        if (!(viewZ < -1e-4f) || !std::isfinite(viewX) || !std::isfinite(viewY) || !std::isfinite(projectionX)
            || !std::isfinite(projectionY))
            return { 0.5f, 0.5f, false };
        const float ndcX = viewX * projectionX / -viewZ;
        const float ndcY = viewY * projectionY / -viewZ;
        return { ndcX * 0.5f + 0.5f, ndcY * 0.5f + 0.5f, true };
    }

    // Follow the occlusion query's answer over the frame's time, so one noisy frame does not flash.
    inline float followVisibility(float current, float target, float dt)
    {
        if (!std::isfinite(target) || !std::isfinite(dt))
            return std::clamp(current, 0.f, 1.f);
        const float k = 1.f - std::exp(-visibilityRate * std::clamp(dt, 0.f, 0.25f));
        return std::clamp(current + (std::clamp(target, 0.f, 1.f) - current) * k, 0.f, 1.f);
    }
}

#endif
