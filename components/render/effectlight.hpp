#ifndef OPENEDEN_COMPONENTS_RENDER_EFFECTLIGHT_HPP
#define OPENEDEN_COMPONENTS_RENDER_EFFECTLIGHT_HPP

// Task 0447: the scene lighting of a Skyrim effect shape (BSEffectShaderProperty with the Effect_Lighting flag, SLSF2
// bit 30, and its "Lighting Influence" byte). The CPU twin of the block in files/shaders/default/default.frag.slang
// (search "Task 0447"): change both together.
//
// RECALLED-VERIFY: nif.xml names the byte (default 255) and the flag but describes neither. The reading here (the
// colour is multiplied by the scene's light, blended in by influence / 255, only when the flag is set) is ours; it
// fits the data (web shapes carry the flag and 255, flame cards carry 255 and no flag).

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Render::EffectLight
{
    inline float influenceOfByte(std::uint8_t byte)
    {
        return static_cast<float>(byte) / 255.f;
    }

    /// What the effect's colour is multiplied by: 1 (unlit) at influence 0, the scene's light at influence 1. The light
    /// is capped at 1, so a bright scene leaves the effect as it was and only a dark one dims it. Bad input is unlit.
    inline float factor(float influence, float light)
    {
        if (!std::isfinite(influence) || !std::isfinite(light))
            return 1.f;
        const float t = std::clamp(influence, 0.f, 1.f);
        const float l = std::clamp(light, 0.f, 1.f);
        return 1.f + (l - 1.f) * t;
    }
}

#endif
