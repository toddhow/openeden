#ifndef OPENEDEN_COMPONENTS_RENDER_EFFECTSOFT_HPP
#define OPENEDEN_COMPONENTS_RENDER_EFFECTSOFT_HPP

// Task 0439: the soft fade of a Skyrim effect shape (BSEffectShaderProperty with the Soft_Effect flag, SLSF1 bit 30).
// The CPU twin of the block in files/shaders/default/default.frag.slang (search "Task 0439"): change both together.
//
// A soft effect becomes transparent where it nears the opaque geometry behind it, so a card lying on a wall or a beam
// ending in a floor has no hard line. `gap` is the distance in game units, along the view axis, between the effect's
// surface and the scene behind it (positive when the effect is in front); `depth` is the shader's soft falloff depth in
// the same units. The fade is linear (RECALLED-VERIFY: the game's own curve is not known; soft particles use
// 0.845 * x^1.3, which is for particles only).

#include <algorithm>
#include <cmath>

namespace Render::EffectSoft
{
    inline float opacity(float depth, float gap)
    {
        if (!std::isfinite(depth) || !std::isfinite(gap))
            return 1.f;
        return std::clamp(gap / std::max(depth, 0.0001f), 0.f, 1.f);
    }
}

#endif
