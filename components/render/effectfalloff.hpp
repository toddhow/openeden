#ifndef OPENEDEN_COMPONENTS_RENDER_EFFECTFALLOFF_HPP
#define OPENEDEN_COMPONENTS_RENDER_EFFECTFALLOFF_HPP

// Task 0427: the falloff cone of a Skyrim effect shape (BSEffectShaderProperty with the Use_Falloff flag). The CPU twin
// of the block in files/shaders/default/default.frag.slang (search "Use_Falloff"): change both together.
//
// The shader stores a start angle, a stop angle, a start opacity and a stop opacity. The two angles are cosines of the
// angle between the surface normal and the direction to the eye (nif.xml: "at this cosine of angle ..."). The opacity
// is the start opacity where the surface faces the eye (|cos| at or above the start angle), the stop opacity where it
// is seen edge on (|cos| at or below the stop angle), and a smooth step between. This is how NifSkope's effect shader
// draws it (RECALLED-VERIFY: not checked against the game's own shader; the numbers of the installed light shafts were
// read from the files).

#include <algorithm>
#include <cmath>

namespace Render::EffectFalloff
{
    struct Params
    {
        float mStartAngle = 1.f; // cosine at which the opacity is mStartOpacity
        float mStopAngle = 0.f; // cosine at which the opacity is mStopOpacity
        float mStartOpacity = 1.f;
        float mStopOpacity = 1.f;
    };

    /// The factor the effect's alpha is multiplied by. `cosine` is the cosine between the normal and the view
    /// direction (its sign does not matter). A non finite input leaves the effect at full opacity.
    inline float opacity(const Params& p, float cosine)
    {
        if (!std::isfinite(p.mStartAngle) || !std::isfinite(p.mStopAngle) || !std::isfinite(p.mStartOpacity)
            || !std::isfinite(p.mStopOpacity) || !std::isfinite(cosine))
            return 1.f;
        const float c = std::fabs(cosine);
        float t;
        if (p.mStartAngle == p.mStopAngle)
            t = c >= p.mStartAngle ? 1.f : 0.f;
        else
        {
            // smoothstep(stop, start, c), as the shader's smoothstep(edge0, edge1, x)
            t = std::clamp((c - p.mStopAngle) / (p.mStartAngle - p.mStopAngle), 0.f, 1.f);
            t = t * t * (3.f - 2.f * t);
        }
        const float stop = std::clamp(p.mStopOpacity, 0.f, 1.f);
        const float start = std::min(p.mStartOpacity, 1.f);
        return stop + (start - stop) * t;
    }
}

#endif
