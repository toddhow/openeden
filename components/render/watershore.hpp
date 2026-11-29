#ifndef OPENEDEN_RENDER_WATERSHORE_H
#define OPENEDEN_RENDER_WATERSHORE_H

#include <algorithm>
#include <cmath>

// OpenEden (task 0391, stage G1): the maths of the water's soft shore. The shader (water/water.frag.slang,
// shoreKeep) is the twin; apps/components_tests/render/testwatershore.cpp reads its constants back.
namespace Render::WaterShore
{
    // How much of the water surface to keep where the scene behind it is `thickness` world units away along the view
    // ray (a smoothstep from 0 at the waterline to 1 at `fade`). A fade of 0 or less (the feature is off) keeps all.
    inline float keep(float thickness, float fade)
    {
        if (!(fade > 0.f))
            return 1.f;
        const float t = std::clamp(thickness / fade, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // Task 0398 (stage G2): the depth look. The twin is shallowKeep / waterSigma in water/water.frag.slang.
    // 0 at the waterline, 1 from `shallowDepth` down, a smoothstep.
    inline float shallowKeep(float verticalDepth, float shallowDepth = 140.f)
    {
        const float t = std::clamp(verticalDepth / shallowDepth, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // The share of light that survives `path` world units of water in one channel (Beer-Lambert).
    inline float transmittance(float sigma, float path, float clarity = 1.f)
    {
        return std::exp(-sigma * path * clarity);
    }
}

#endif
