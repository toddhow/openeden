#ifndef OPENEDEN_RENDER_MOTIONBLURMATH_H
#define OPENEDEN_RENDER_MOTIONBLURMATH_H

#include <algorithm>
#include <cmath>

namespace Render::MotionBlur
{
    /*
     * The pure parts of motion blur (task 0381, stage B2 of the Community Shaders parity plan; ideas only, no code of
     * any other project). A compute pass (files/shaders/post/motionblur.slang) reads the stored screen motion
     * (Render::Velocity: currentUV - previousUV, camera and skinned actors) and gathers the colour along each pixel's
     * motion over a shutter time. This file is the C++ twin of those formulas (the constants are read back from the
     * shader by a test) and needs no Vulkan.
     *
     * The blur is as long as the screen motion during the shutter time: velocity per frame / dt * shutter, so it does
     * not depend on the frame rate. It is cut to a limit in pixels, and a gather is depth aware: a sample behind the
     * pixel may only spread over it as far as the pixel's own blur reaches, so a still foreground does not smear over a
     * moving background, and a fast foreground bleeds over what is behind it.
     */

    // The frame's dt is limited before the shutter is divided by it.
    constexpr float minDt = 1.f / 500.f;
    constexpr float maxDt = 0.1f;
    // The motion over a frame is multiplied by at most this (a shutter longer than four frames is not a blur).
    constexpr float maxScale = 4.f;
    // A pixel whose blur is shorter than this is passed through untouched.
    constexpr float minBlurPixels = 1.f;
    // A pixel with no stored depth (sky, blended things) is this far away (game units).
    constexpr float skyDepthUnits = 1.0e8f;
    // A sample is behind the pixel by this share of the pixel's depth (at least minDepthTolerance units) apart.
    constexpr float depthToleranceFraction = 0.1f;
    constexpr float minDepthTolerance = 16.f;
    constexpr int minTaps = 4;
    constexpr int maxTaps = 32;

    struct Vec2
    {
        float x;
        float y;
    };

    // Shutter time over the frame's time: the screen motion of one frame is multiplied by this to give the motion
    // during the shutter. 0 for anything that is not a usable number.
    inline float shutterScale(float shutterSeconds, float dt)
    {
        if (!std::isfinite(shutterSeconds) || !std::isfinite(dt) || !(shutterSeconds > 0.f))
            return 0.f;
        return std::min(shutterSeconds / std::clamp(dt, minDt, maxDt), maxScale);
    }

    // The blur vector in pixels from a velocity in UV units of one frame; its length is cut to maxPixels (direction
    // kept). Not a usable number: no blur.
    inline Vec2 blurVector(Vec2 velocityUv, float width, float height, float scale, float maxPixels)
    {
        Vec2 v{ velocityUv.x * width * scale, velocityUv.y * height * scale };
        if (!std::isfinite(v.x) || !std::isfinite(v.y))
            return { 0.f, 0.f };
        const float length = std::hypot(v.x, v.y);
        if (length > maxPixels && length > 0.f)
        {
            const float k = std::max(maxPixels, 0.f) / length;
            v.x *= k;
            v.y *= k;
        }
        return v;
    }

    // Where along the blur vector (the shutter runs from -0.5 to 0.5 of it, centred on the pixel) sample i of n lies:
    // the middle of its cell moved by `noise` (0 to 1) of the cell.
    inline float sampleOffset(int i, int n, float noise)
    {
        return (static_cast<float>(i) + noise) / static_cast<float>(n) - 0.5f;
    }

    // Interleaved gradient noise in [0, 1): a stable per-pixel number for the sample jitter.
    inline float gradientNoise(int x, int y)
    {
        const float v = 0.06711056f * static_cast<float>(x) + 0.00583715f * static_cast<float>(y);
        const float inner = v - std::floor(v);
        const float w = 52.9829189f * inner;
        return w - std::floor(w);
    }

    // How much of its colour a sample whose blur is `length` pixels long spreads over a pixel `distance` pixels from
    // it: the sample's own blur reaches half its length either way; one pixel of soft edge.
    inline float spreadCover(float length, float distance)
    {
        return std::clamp(0.5f * length - distance + 1.f, 0.f, 1.f);
    }

    // No stored depth means as far as the sky.
    inline float depthOrSky(float depthUnits)
    {
        if (!(depthUnits > 0.f) || !std::isfinite(depthUnits))
            return skyDepthUnits;
        return depthUnits;
    }

    // 0 when the sample is as near as the pixel or nearer, 1 when it is clearly behind it.
    inline float behindShare(float sampleDepth, float pixelDepth)
    {
        const float tolerance = std::max(pixelDepth * depthToleranceFraction, minDepthTolerance);
        return std::clamp((sampleDepth - pixelDepth) / tolerance, 0.f, 1.f);
    }

    // A sample in front (or level) counts with its own spread, one behind with the pixel's own.
    inline float sampleWeight(float behind, float coverOfSample, float coverOfPixel)
    {
        return (1.f - behind) * coverOfSample + behind * coverOfPixel;
    }

    inline int clampTaps(int taps)
    {
        return std::clamp(taps, minTaps, maxTaps);
    }
}

#endif
