#ifndef OPENEDEN_RENDER_DIRECTIONALDETAIL_HPP
#define OPENEDEN_RENDER_DIRECTIONALDETAIL_HPP

// Task 0463: the procedural detail of a directional material (Skyrim SE's snow, ash and moss on the tops of rocks). The
// game's own texture is in no shipped archive (the MATO model ShaderTests\ShaderBox.nif is absent), so the covered part
// is the material's flat colour times a small, deterministic brightness variation, and the soft edge of the covered
// part is a little darker. C++ twin of `directionalShade` and `directionalEdgeShade` in
// lib/material/materialsettings.slang (a test reads the shader's constants back).

namespace Render::DirectionalDetail
{
    // shade = kShadeMin + kFine * fineNoise + kMid * midNoise, noises in 0 to 1: 0.86 to 1.10, mean 0.98.
    inline constexpr float kShadeMin = 0.86f;
    inline constexpr float kFine = 0.14f;
    inline constexpr float kMid = 0.10f;
    inline constexpr float kShadeMax = kShadeMin + kFine + kMid;
    // The brightness of the very edge of the covered part (mask 0); inside (mask 1) it is 1.
    inline constexpr float kEdgeDark = 0.84f;

    inline float shade(float fineNoise, float midNoise)
    {
        return kShadeMin + kFine * fineNoise + kMid * midNoise;
    }

    inline float edge(float mask)
    {
        const float m = mask < 0.f ? 0.f : (mask > 1.f ? 1.f : mask);
        return kEdgeDark + (1.f - kEdgeDark) * m;
    }
}

#endif
