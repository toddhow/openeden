#ifndef OPENEDEN_RENDER_SSRMATH_H
#define OPENEDEN_RENDER_SSRMATH_H

#include <algorithm>
#include <cmath>

namespace Render::Ssr
{
    /*
     * The pure parts of screen-space reflections (task 0393, stage E1 of the Community Shaders parity plan; ideas only,
     * no code of any other project). A compute pass (files/shaders/post/ssr.slang) marches the stored linear depth
     * along each glossy pixel's mirror direction and, where the picture shows the reflected surface, puts that colour
     * in place of the environment reflection the surface shader already added. This file is the C++ twin of the
     * formulas (the constants are read back from the shader by a test) and needs no Vulkan.
     *
     * Why a replacement and not an addition: the scene colour already holds an environment reflection (a baked probe,
     * or the sky in a puddle), `T`. The object and terrain shaders write that term and its weight `W` (the Fresnel and
     * scale it was multiplied by) to the G-buffer's reflection output (GBUFFER_REFLECT), so the pass can take `T` out
     * and put `W * hit` in, by the share `confidence` that the ray found something: scene + confidence * (W * hit - T).
     * Where the ray finds nothing the confidence is 0 and the pixel is untouched, so the reflection never doubles.
     */

    // A pixel whose reflection weight is below this has no environment reflection to replace.
    constexpr float minWeight = 1.0e-3f;
    // The hit fades out over this share of the picture at its edges (a ray that leaves the picture knows nothing).
    constexpr float edgeFadeUv = 0.1f;
    // The reflection fades out over the last part of the maximum distance, starting here (a share of it).
    constexpr float distanceFadeStart = 0.7f;
    // A hit surface that faces away from the ray (dot of its normal and the ray, above 0) is a back face; it fades in
    // over this much of a facing dot below 0.
    constexpr float facingFadeWidth = 0.15f;
    // The roughness fade starts at this share of the maximum roughness and is gone at the maximum.
    constexpr float roughnessFadeStart = 0.5f;
    // The ray starts this far off the surface along its normal: a share of the pixel's depth, at least the minimum
    // (game units).
    constexpr float rayBiasFraction = 0.002f;
    constexpr float rayBiasMin = 1.0f;
    // The ray is cut at this view distance in front of the camera (game units).
    constexpr float nearPlaneUnits = 1.0f;
    // A step's depth gap, as a share of the pixel's depth, that is let through the thickness test (so a coarse step
    // cannot jump over a thin thing: the gap widens the thickness).
    constexpr float stepThicknessShare = 1.0f;
    constexpr int minSteps = 8;
    constexpr int maxSteps = 128;
    constexpr int refineSteps = 5;

    // The reflection output needs the material output (which needs the G-buffer and pbr), as the ambient output does.
    inline bool useSsr(bool settingOn, bool gbuffer, bool materialOutput)
    {
        return settingOn && gbuffer && materialOutput;
    }

    inline int clampSteps(int steps)
    {
        return std::clamp(steps, minSteps, maxSteps);
    }

    inline float smoothstep(float a, float b, float x)
    {
        if (!(b > a))
            return x >= b ? 1.f : 0.f;
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // 1 inside the picture, falling to 0 at its edge over edgeFadeUv of it. (u, v) in 0..1.
    inline float edgeFade(float u, float v)
    {
        const float d = std::min({ u, v, 1.f - u, 1.f - v });
        return smoothstep(0.f, edgeFadeUv, d);
    }

    // `ratio`: how far along the ray's maximum distance the hit is, 0..1.
    inline float distanceFade(float ratio)
    {
        return 1.f - smoothstep(distanceFadeStart, 1.f, ratio);
    }

    // 1 for a surface that faces the ray, 0 for one that faces away; `facing` is dot(hit normal, ray direction).
    inline float facingFade(float facing)
    {
        return 1.f - smoothstep(-facingFadeWidth, 0.f, facing);
    }

    // 1 for a mirror-like surface, 0 from the maximum roughness on.
    inline float roughnessFade(float roughness, float maxRoughness)
    {
        return 1.f - smoothstep(roughnessFadeStart * maxRoughness, maxRoughness, roughness);
    }

    inline float rayBias(float depth)
    {
        return std::max(rayBiasMin, rayBiasFraction * std::max(depth, 0.f));
    }

    // The share of the environment reflection the picture's own replaces. 0 where the ray found nothing.
    inline float confidence(
        bool found, float hitU, float hitV, float ratio, float facing, float roughness, float maxRoughness)
    {
        if (!found)
            return 0.f;
        return edgeFade(hitU, hitV) * distanceFade(ratio) * facingFade(facing) * roughnessFade(roughness, maxRoughness);
    }

    // The depth gap, in game units, within which a ray that has gone behind a surface still hits it: the setting's
    // thickness, widened by the ray's own depth change over a step and by a share of the surface's depth (so a distant
    // surface, whose depth steps are big, is not thinner than a near one).
    inline float thickness(float baseThickness, float sceneDepth, float stepDepthGap)
    {
        return std::max(
            baseThickness + 0.01f * std::max(sceneDepth, 0.f), stepThicknessShare * std::fabs(stepDepthGap));
    }

    struct Rgb
    {
        float r;
        float g;
        float b;
    };

    // scene + confidence * strength * (weight * hit - environment), never below 0 (the haze of distance scales the
    // environment term in the scene after it was written, so a long way off the taking-out can overshoot).
    inline Rgb composite(Rgb scene, Rgb environment, float weight, Rgb hit, float confidence, float strength)
    {
        const float k = confidence * strength;
        const auto one = [&](float s, float t, float h) { return std::max(s + k * (weight * h - t), 0.f); };
        return { one(scene.r, environment.r, hit.r), one(scene.g, environment.g, hit.g),
            one(scene.b, environment.b, hit.b) };
    }
}

#endif
