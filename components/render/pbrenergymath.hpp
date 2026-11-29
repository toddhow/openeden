#ifndef OPENEDEN_RENDER_PBRENERGYMATH_H
#define OPENEDEN_RENDER_PBRENERGYMATH_H

#include <algorithm>
#include <cmath>

namespace Render::PbrEnergy
{
    // Task 0386 (stages C3 and C2): the CPU twin of pbrDirectionalAlbedo, pbrEnergyCompensation and pbrMicroShadow in
    // files/shaders/lib/material/pbr.slang. Change both together.

    // The directional albedo E of a white specular lobe: Karis' analytic fit of the split-sum environment BRDF
    // ("Physically Based Shading on Mobile", 2014), x + y, kept in [0.05, 1].
    inline float directionalAlbedo(float roughness, float nDotV)
    {
        const float r0 = roughness * -1.f + 1.f;
        const float r1 = roughness * -0.0275f + 0.0425f;
        const float r2 = roughness * -0.572f + 1.04f;
        const float r3 = roughness * 0.022f + -0.04f;
        const float a004 = std::min(r0 * r0, std::exp2(-9.28f * nDotV)) * r0 + r1;
        const float x = std::max(-1.04f * a004 + r2, 0.f);
        const float y = std::max(1.04f * a004 + r3, 0.f);
        return std::clamp(x + y, 0.05f, 1.f);
    }

    // The factor a single scattering lobe of specular colour f0 is multiplied by: 1 + f0 * (1 / E - 1).
    inline float compensation(float f0, float roughness, float nDotV)
    {
        return 1.f + f0 * (1.f / directionalAlbedo(roughness, nDotV) - 1.f);
    }

    // Micro shadowing of the sun by the material's occlusion: aperture 1 / sqrt(1 - ao), shadow saturate(NoL *
    // aperture) squared, blended in by strength; 1 when off or when the surface has no occlusion data.
    inline float microShadow(float occlusion, float nDotL, float strength)
    {
        if (!(strength > 0.f) || occlusion >= 0.999f)
            return 1.f;
        const float aperture = 1.f / std::sqrt(1.f - std::clamp(occlusion, 0.f, 0.999f));
        const float s = std::clamp(nDotL * aperture, 0.f, 1.f);
        const float t = std::clamp(strength, 0.f, 1.f);
        return 1.f + (s * s - 1.f) * t;
    }
}

#endif
