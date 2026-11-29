#ifndef OPENEDEN_RENDER_CONTACTSHADOWMATH_H
#define OPENEDEN_RENDER_CONTACTSHADOWMATH_H

#include <algorithm>
#include <cmath>

namespace Render::ContactShadow
{
    /*
     * The pure parts of screen-space contact shadows (task 0416, stage C1 of the Community Shaders parity plan, option
     * b; ideas only, no code of any other project). The object and terrain shaders write the sun's own part of each
     * pixel's colour to the G-buffer's SUN output (GBUFFER_SUN); a compute pass (files/shaders/post/contact.slang)
     * marches the stored linear depth from each pixel toward the sun and takes `sunTerm * (1 - visibility)` out of the
     * colour where the ray goes behind a nearby surface. This file is the C++ twin of the formulas (the constants are
     * read back from the shader by a test) and needs no Vulkan.
     *
     * The march: from the pixel's view-space position, lifted off its surface by a small bias along its normal and the
     * sun direction, along the view-space direction to the sun, for at most `lengthUnits`; equal steps of the projected
     * screen line with 1/z linear (perspective-correct); a step whose ray point is behind the stored depth by less than
     * the thickness is an occluder. A ray that leaves the picture or the near plane finds nothing.
     */

    constexpr int minSteps = 4;
    constexpr int maxSteps = 64;
    // The ray starts this far off the surface: a share of the pixel's depth, at least the minimum (game units).
    constexpr float rayBiasFraction = 0.002f;
    constexpr float rayBiasMin = 0.75f;
    // The ray is cut at this view distance in front of the camera (game units).
    constexpr float nearPlaneUnits = 1.0f;
    // A step's depth gap, as a share, that is let through the thickness test (a coarse step cannot jump a thin thing).
    constexpr float stepThicknessShare = 1.0f;
    // The thickness grows with the surface's depth by this share (a distant surface is not thinner than a near one).
    constexpr float thicknessDepthShare = 0.01f;
    // The shadow fades out over the last part of the ray: full up to this share of its length.
    constexpr float lengthFadeStart = 0.6f;
    // The effect is gone when the sun is under this sine of elevation and full above the second (low sun: long shadows
    // but a thin sun term; no shadow from a sun that is down).
    constexpr float elevationFadeStart = 0.02f;
    constexpr float elevationFadeEnd = 0.2f;

    // The effect needs the G-buffer (stored depth and the sun output), as ambient occlusion does.
    inline bool useContactShadows(bool settingOn, bool gbuffer, bool materialOutput)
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

    // `sinElevation`: the z of the unit vector toward the sun (z up). 0 at and under the horizon, 1 high up.
    inline float sunFade(float sinElevation)
    {
        return smoothstep(elevationFadeStart, elevationFadeEnd, sinElevation);
    }

    inline float rayBias(float depth)
    {
        return std::max(rayBiasMin, rayBiasFraction * std::max(depth, 0.f));
    }

    // The depth gap within which a ray that has gone behind a surface still counts as blocked.
    inline float thickness(float baseThickness, float sceneDepth, float stepDepthGap)
    {
        return std::max(baseThickness + thicknessDepthShare * std::max(sceneDepth, 0.f),
            stepThicknessShare * std::fabs(stepDepthGap));
    }

    // `ratio`: how far along the ray the occluder is, 0..1. 1 up to lengthFadeStart, then falling to 0.
    inline float lengthFade(float ratio)
    {
        return 1.f - smoothstep(lengthFadeStart, 1.f, ratio);
    }

    // The share of the sun term that stays: 1 - strength * fade * occlusion.
    inline float visibility(float occlusion, float strength, float fade)
    {
        return 1.f - std::clamp(strength * fade * occlusion, 0.f, 1.f);
    }

    struct Rgb
    {
        float r;
        float g;
        float b;
    };

    // scene - sun * (1 - visibility), never below 0 (the haze of distance scales the sun term after it was written, so
    // a long way off the taking-out can overshoot).
    inline Rgb removeSun(Rgb scene, Rgb sun, float visibilityShare)
    {
        const float k = 1.f - std::clamp(visibilityShare, 0.f, 1.f);
        const auto one = [&](float s, float t) { return std::max(s - k * t, 0.f); };
        return { one(scene.r, sun.r), one(scene.g, sun.g), one(scene.b, sun.b) };
    }

    // The projection's scales (projection[0][0], [1][1]) and the image size in texels.
    struct View
    {
        float projX = 1.f;
        float projY = 1.f;
        float width = 1.f;
        float height = 1.f;
    };

    struct Vec3
    {
        float x;
        float y;
        float z;
    };

    // View space: the camera looks along -z; `depth` is the distance along that axis (positive).
    inline Vec3 viewPosOf(const View& view, float u, float v, float depth)
    {
        return { (u * 2.f - 1.f) / view.projX * depth, (v * 2.f - 1.f) / view.projY * depth, -depth };
    }

    inline void uvOf(const View& view, const Vec3& p, float& u, float& v)
    {
        const float d = -p.z;
        u = (p.x / (d * view.projX)) * 0.5f + 0.5f;
        v = (p.y / (d * view.projY)) * 0.5f + 0.5f;
    }

    // The same noise the shader uses (interleaved gradient noise, fixed per pixel).
    inline float gradientNoise(int x, int y)
    {
        const float v = 0.06711056f * float(x) + 0.00583715f * float(y);
        const float inner = v - std::floor(v);
        const float w = 52.9829189f * inner;
        return w - std::floor(w);
    }

    // The occlusion of the sun for the pixel (px, py) whose stored depth is `depth` and normal `n` (view space): 0
    // free, 1 blocked, with the length fade applied. `toSun` is the unit view-space direction toward the sun.
    // `depthAt(x, y)` gives the stored linear depth of a texel (0: nothing opaque there).
    template <typename DepthAt>
    float occlusion(const View& view, int px, int py, float depth, const Vec3& n, const Vec3& toSun, float lengthUnits,
        float baseThickness, int steps, DepthAt&& depthAt)
    {
        if (!(depth > 0.f) || !(lengthUnits > 0.f))
            return 0.f;
        steps = clampSteps(steps);
        const float u0 = (float(px) + 0.5f) / view.width;
        const float v0 = (float(py) + 0.5f) / view.height;
        const Vec3 p = viewPosOf(view, u0, v0, depth);
        const float bias = rayBias(depth);
        const Vec3 s0{ p.x + n.x * bias + toSun.x * bias, p.y + n.y * bias + toSun.y * bias,
            p.z + n.z * bias + toSun.z * bias };
        float tMax = lengthUnits;
        // Cut at the near plane when the ray comes toward the camera.
        if (s0.z + toSun.z * tMax > -nearPlaneUnits)
            tMax = (-nearPlaneUnits - s0.z) / std::max(toSun.z, 1.0e-6f);
        if (!(tMax > bias) || !(s0.z < -nearPlaneUnits))
            return 0.f;
        const Vec3 s1{ s0.x + toSun.x * tMax, s0.y + toSun.y * tMax, s0.z + toSun.z * tMax };
        float uA, vA, uB, vB;
        uvOf(view, s0, uA, vA);
        uvOf(view, s1, uB, vB);
        const float k0 = 1.f / (-s0.z);
        const float k1 = 1.f / (-s1.z);
        const float noise = gradientNoise(px, py);
        float prevZ = -s0.z;
        for (int i = 0; i < steps; ++i)
        {
            const float t = (float(i) + 0.5f + (noise - 0.5f) * 0.8f) / float(steps);
            const float u = uA + (uB - uA) * t;
            const float v = vA + (vB - vA) * t;
            if (u < 0.f || v < 0.f || u >= 1.f || v >= 1.f)
                break;
            const float zRay = 1.f / (k0 + (k1 - k0) * t);
            const float sceneZ = depthAt(int(u * view.width), int(v * view.height));
            if (sceneZ > 0.f)
            {
                const float diff = zRay - sceneZ;
                if (diff > 0.f && diff < thickness(baseThickness, sceneZ, zRay - prevZ))
                    return lengthFade(t);
            }
            prevZ = zRay;
        }
        return 0.f;
    }
}

#endif
