#ifndef OPENEDEN_RENDER_TRANSLUCENCYMATH_H
#define OPENEDEN_RENDER_TRANSLUCENCYMATH_H

#include <algorithm>

namespace Render::Translucency
{
    // Task 0397 (stage C5): the CPU twin of the share of the sun that comes through a thin foliage card, in
    // files/shaders/default/default.frag.slang (the block under `translucent`). Change both together.
    //
    // `nDotL` is the dot product of the card's normal, turned to face the eye, with the direction toward the sun: below
    // zero the sun is on the card's far side. `eyeDotL` is the dot product of the direction from the eye to the card
    // with the direction toward the sun: above zero the eye looks toward the sun. The result is the share of the sun's
    // diffuse light that is added (times the strength): never above 1, which is what a face lit head on takes, so a
    // leaf gives no more light than it takes.
    inline float transmittedShare(float nDotL, float eyeDotL)
    {
        const float behind = std::clamp(-nDotL, 0.f, 1.f);
        const float forward = std::clamp(eyeDotL, 0.f, 1.f);
        const float f2 = forward * forward;
        const float lobe = f2 * f2;
        return behind * (0.5f + 0.5f * lobe);
    }

    // The shader's threshold on the material's ambient alpha (MWRender::SkyrimMaterial::foliageMark is above it).
    inline constexpr float markThreshold = 3.5f;
}

#endif
