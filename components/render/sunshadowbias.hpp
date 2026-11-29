#ifndef OPENEDEN_RENDER_SUNSHADOWBIAS_H
#define OPENEDEN_RENDER_SUNSHADOWBIAS_H

#include <algorithm>
#include <cmath>

namespace Render::SunShadow
{
    /*
     * The receiver bias of the sun's shadow maps (task 0424), the C++ twin of `sunShadowReceiverBias` in
     * files/shaders/lib/view/shadow.slang (the constants are read back from the shader by a test).
     *
     * A cascade is a cube round the sphere of its frustum slice (Render::cascade), so the depth range equals the width
     * and one texel is the same share of the normalised depth as of the uv. A plane that makes the angle theta with the
     * light direction rises tan(theta) texels in depth across one texel, and the shadow comparison filters over the
     * neighbouring texels, so the receiver has to be moved toward the light by that much or it shadows itself in
     * stripes (shadow acne). The old bias, 0.001 * (1 - N.L) of the range, was at most about one texel and about half a
     * texel at 60 degrees, so slopes steeper than 45 degrees showed the stripes (the near terrain of the Skyrim snow
     * slopes). The new bias is `slopeTexels` texels of depth per unit of tan(theta), tan limited to `maxTan` (the
     * surface is dark by Lambert there anyway) and N.L to at least `minNDotL`, never below the old floor.
     */
    constexpr float slopeTexels = 1.25f;
    constexpr float maxTan = 5.f;
    constexpr float minNDotL = 0.1f;
    constexpr float floorBias = 0.0001f;

    /// `texelDepth` is one texel of the cascade in normalised depth (1 / resolution when depth range = width).
    inline float receiverBias(float nDotL, float texelDepth)
    {
        const float n = std::clamp(nDotL, minNDotL, 1.f);
        const float tanTheta = std::min(std::sqrt(std::max(1.f - n * n, 0.f)) / n, maxTan);
        return std::max(slopeTexels * tanTheta * texelDepth, floorBias);
    }
}

#endif
