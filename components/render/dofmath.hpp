#ifndef OPENEDEN_RENDER_DOFMATH_H
#define OPENEDEN_RENDER_DOFMATH_H

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace Render::Dof
{
    /*
     * The pure parts of depth of field (task 0380, stage B1 of the Community Shaders parity plan; ideas only, no code
     * of any other project). A compute pass (files/shaders/post/dof.slang) works out a circle of confusion for every
     * pixel from the scene's linear depth with the thin lens equation, then gathers the colour of the pixels whose
     * circle reaches this one. This file is the C++ twin of those formulas (the constants are read back from the
     * shader by a test) and needs no Vulkan.
     *
     * Thin lens: a lens of focal length f and f-number N focused on distance s shows a point at distance d as a disc of
     * diameter  c = f * f / (N * (s - f)) * |d - s| / d  on the sensor. The sensor's size is whatever makes the
     * camera's real field of view: one pixel is  1 / focalPixels  radians-ish of the image plane, so the disc in pixels
     * is c_px = (f * focalPixels / N) * |d - s| / (d * (s - f)) (focalPixels = 0.5 * height * projection(1, 1), the
     * distance to the image plane in pixels; f, s and d in metres). The focal length is therefore only the strength of
     * the effect, the picture's own field of view is not changed.
     */

    // One game unit in metres is 1 / unitsPerMeter (Morrowind's 64 units are about 0.91 m; the same value Skyrim's pack
    // converts with).
    constexpr float unitsPerMeter = 69.99125109f;
    // A sky pixel (linear depth 0) is at this distance; the lens is far past its hyperfocal distance there.
    constexpr float skyDistanceMeters = 100000.f;
    // The focus never goes nearer than this (the near plane of the camera is 0.7 m or so).
    constexpr float minFocusMeters = 0.5f;
    // A frame longer than this counts as this much when the focus follows (a loading screen, a pause).
    constexpr float maxStep = 0.5f;
    // The sample disc: a golden-angle spiral (Vogel) turned by a per-pixel angle from interleaved gradient noise.
    constexpr float goldenAngle = 2.39996323f;
    constexpr float twoPi = 6.28318531f;
    constexpr int minTaps = 8;
    constexpr int maxTaps = 64;

    struct Lens
    {
        float focalLengthMeters = 0.085f;
        float fNumber = 1.8f;
        float focalPixels = 800.f; // 0.5 * the picture's height * projection(1, 1)
        float maxBlurPixels = 16.f; // the largest circle of confusion drawn
    };

    inline float depthMeters(float linearDepthUnits)
    {
        // Sky and anything that wrote no depth: the far limit.
        if (!(linearDepthUnits > 0.f) || !std::isfinite(linearDepthUnits))
            return skyDistanceMeters;
        return std::min(linearDepthUnits / unitsPerMeter, skyDistanceMeters);
    }

    inline float saneFocus(float focusMeters, const Lens& lens)
    {
        // The lens equation needs s > f; a focus of the focal length or nearer would divide by zero.
        const float least = std::max(minFocusMeters, lens.focalLengthMeters * 1.5f);
        if (!std::isfinite(focusMeters))
            return least;
        return std::max(focusMeters, least);
    }

    // The diameter in pixels of the disc that a point at this depth draws, never above the lens' limit; 0 in focus.
    inline float cocPixels(float linearDepthUnits, float focusMeters, const Lens& lens)
    {
        const float d = depthMeters(linearDepthUnits);
        const float s = saneFocus(focusMeters, lens);
        const float f = lens.focalLengthMeters;
        const float c = (f * lens.focalPixels / std::max(lens.fNumber, 0.1f)) * std::fabs(d - s) / (d * (s - f));
        return std::min(c, lens.maxBlurPixels);
    }

    // The nearest and farthest distances (metres) that stay sharp to within `tolerance` pixels of the focus s:
    // c(d) = tolerance solved for d on each side. The far limit is infinite when the lens never blurs that much.
    struct FocusRange
    {
        float near;
        float far; // infinity when everything beyond is sharp enough
    };
    inline FocusRange sharpRange(float focusMeters, float tolerancePixels, const Lens& lens)
    {
        const float s = saneFocus(focusMeters, lens);
        const float f = lens.focalLengthMeters;
        // k * |d - s| / d = tol with k = f * focalPixels / (N (s - f)).
        const float k = f * lens.focalPixels / (std::max(lens.fNumber, 0.1f) * (s - f));
        const float t = std::max(tolerancePixels, 0.f);
        FocusRange range;
        range.near = k * s / (k + t); // d < s: k (s - d) / d = t
        range.far = k > t ? k * s / (k - t) : INFINITY; // d > s: k (d - s) / d = t
        return range;
    }

    // How far the focus moves in a frame towards its target: exponential, by the frame's dt. The first frame (or the
    // first after a rebuild) takes the target. `speed` is per second.
    inline float focusStep(float previous, float target, float dt, float speed, bool first)
    {
        if (first || !std::isfinite(previous))
            return target;
        const float clamped = std::clamp(std::isfinite(dt) ? dt : 0.f, 0.f, maxStep);
        const float rate = std::max(speed, 0.f);
        return previous + (target - previous) * (1.f - std::exp(-rate * clamped));
    }

    // The distance to focus on from the depths (game units) read round the middle of the screen: the median of those
    // that hit something (a thin object in the crosshair does not pull the focus through it). Nothing hit (all sky):
    // no target, the focus stays where it is.
    inline std::optional<float> autoFocusTarget(const std::array<float, 5>& depthsUnits)
    {
        std::array<float, 5> valid{};
        int count = 0;
        for (float depth : depthsUnits)
            if (depth > 0.f && std::isfinite(depth))
                valid[count++] = depth;
        if (count == 0)
            return std::nullopt;
        std::sort(valid.begin(), valid.begin() + count);
        const float median = count % 2 ? valid[count / 2] : 0.5f * (valid[count / 2 - 1] + valid[count / 2]);
        return std::max(median / unitsPerMeter, minFocusMeters);
    }

    // The tap at index i of n: a point in the unit disc, spiral order, turned by `rotation` radians.
    struct Tap
    {
        float x;
        float y;
        float radius; // 0..1
    };
    inline Tap vogelTap(int i, int n, float rotation)
    {
        const float r = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(n));
        const float a = static_cast<float>(i) * goldenAngle + rotation;
        return { r * std::cos(a), r * std::sin(a), r };
    }

    // Interleaved gradient noise in [0, 1): a stable per-pixel number for the disc's rotation.
    inline float gradientNoise(int x, int y)
    {
        const float v = 0.06711056f * static_cast<float>(x) + 0.00583715f * static_cast<float>(y);
        const float inner = v - std::floor(v);
        const float w = 52.9829189f * inner;
        return w - std::floor(w);
    }

    // How much of a tap's colour reaches the pixel: the tap's disc (cocPixels is its diameter) covers the pixel when
    // the pixel is within its radius; one pixel of soft edge.
    inline float tapCoverage(float tapCocPixels, float distancePixels)
    {
        return std::clamp(0.5f * tapCocPixels - distancePixels + 1.f, 0.f, 1.f);
    }

    inline int clampTaps(int taps)
    {
        return std::clamp(taps, minTaps, maxTaps);
    }
}

#endif
