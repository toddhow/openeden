#ifndef OPENEDEN_RENDER_RENDERSCALERESOLVEMATH_H
#define OPENEDEN_RENDER_RENDERSCALERESOLVEMATH_H

#include <algorithm>
#include <cmath>

/*
 * The maths of the spatial resolve of the render scale (task 0408 stage c; docs/tasks/0408-render-scale.md 4.2). The
 * scene is drawn at a fraction of the window and brought to the window's size by one compute pass
 * (files/shaders/post/renderscale.slang, Render::RenderScaleResolvePass): a bicubic reconstruction of the render-size
 * picture whose output is held inside the range of the four render texels around the sample (so it cannot ring or
 * overshoot on HDR highlights). The CPU twin of the formulas, header-only; change the shader with it. A test
 * (RenderScaleResolveShader) reads the constants back from the shader.
 *
 * The weights are the two-parameter family w(x) with a = -0.5 the Catmull-Rom spline. `render scale sharpness` s in
 * [0, 1] moves a from -0.5 (a plain Catmull-Rom resample, s = 0) to -1 (the sharpest member that still interpolates and
 * keeps the weights summing to 1, s = 1): a larger negative lobe is a sharpening, and the range limiter is its contrast
 * limit.
 */
namespace Render::RenderScale
{
    /// Catmull-Rom at s = 0, a = -1 at s = 1. The setting is clamped to [0, 1]; a value that is not a number is 0.
    inline float bicubicParameter(float sharpness)
    {
        const float s = std::isnan(sharpness) ? 0.f : std::clamp(sharpness, 0.f, 1.f);
        return -0.5f - 0.5f * s;
    }

    /// The bicubic weight of a tap `x` texels from the sample point (symmetric, zero at 2 and beyond).
    inline float bicubicWeight(float x, float a)
    {
        const float d = std::fabs(x);
        if (d < 1.f)
            return ((a + 2.f) * d - (a + 3.f)) * d * d + 1.f;
        if (d < 2.f)
            return ((a * d - 5.f * a) * d + 8.f * a) * d - 4.f * a;
        return 0.f;
    }

    /// The four weights for taps at -1, 0, 1, 2 texels from the texel whose centre is left of the sample, with `f` in
    /// [0, 1) the sample's distance from that texel's centre. They always sum to 1.
    struct Weights4
    {
        float w[4];
    };

    inline Weights4 bicubicWeights(float f, float a)
    {
        Weights4 r{};
        r.w[0] = bicubicWeight(1.f + f, a);
        r.w[1] = bicubicWeight(f, a);
        r.w[2] = bicubicWeight(1.f - f, a);
        r.w[3] = bicubicWeight(2.f - f, a);
        return r;
    }

    /// The resolved value of one channel from its 4 taps: the weighted sum cut to the range of the two middle taps.
    inline float limitedSum(float t0, float t1, float t2, float t3, const Weights4& w)
    {
        const float sum = w.w[0] * t0 + w.w[1] * t1 + w.w[2] * t2 + w.w[3] * t3;
        return std::clamp(sum, std::min(t1, t2), std::max(t1, t2));
    }
}

#endif
