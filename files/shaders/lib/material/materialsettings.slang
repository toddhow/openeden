// The values of the GLSL include "material.settings" (Resource::ShaderSettings) as specialization constants, with the
// ids of Resource::settingsConstantTable (task 0072). The pipeline code always sets them; the default is that of
// `[Shaders] clamp lighting` in files/settings-default.cfg. Change this file and the table together.
#ifndef LIB_MATERIAL_MATERIALSETTINGS_SLANG
#define LIB_MATERIAL_MATERIALSETTINGS_SLANG

[vk::constant_id(1080)] const bool cClampLighting = true;
// Task 0386 (stage C3): multiple scattering energy compensation of the GGX lobe (`[Rendering] pbr energy compensation`).
[vk::constant_id(1081)] const bool cPbrEnergyCompensation = false;
// Task 0386 (stage C2): how much the material's own occlusion darkens the direct light (`[Rendering] micro shadows`,
// `micro shadow strength`); 0 is off.
[vk::constant_id(1082)] const float cMicroShadowStrength = 0.0;
// Task 0397 (stage C5): the strength of the thin foliage's translucency (`[Rendering] translucency`,
// `translucency strength`); 0 is off. Only a material a game pack marked as foliage (ambient alpha above 3.5) takes it.
[vk::constant_id(1115)] const float cTranslucency = 0.0;
// Task 0460: the strength of the directional materials (`[Game] neutral directional materials`, `strength`); 0 is off. Only
// a material a game pack marked (a negative shininess) takes it.
[vk::constant_id(1120)] const float cDirectionalMaterial = 0.0;
// The size in view units of the noise that breaks the material's edge up.
static const float directionalNoiseCell = 14.0;
static const float directionalEdge = 0.12;
// Task 0463: the procedural detail of the covered part (C++ twin: components/render/directionaldetail.hpp). The game's own
// texture is in no shipped archive, so the flat colour varies in brightness by a fine and a coarse noise, and its edge is darker.
static const float directionalFineCell = 3.0;
static const float directionalMidCell = 60.0;
static const float directionalShadeMin = 0.86;
static const float directionalShadeFine = 0.14;
static const float directionalShadeMid = 0.1;
static const float directionalEdgeDark = 0.84;

float directionalHash(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

// Smooth value noise in 0 to 1 (bilinear over a hashed lattice); the edge of the covered part follows it.
float directionalNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = directionalHash(i);
    float b = directionalHash(i + float2(1.0, 0.0));
    float c = directionalHash(i + float2(0.0, 1.0));
    float d = directionalHash(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// The share of a surface that is covered: `strength` (0 to 1) against the noise, with a soft edge.
float directionalMask(float strength, float noiseValue)
{
    float x = saturate(strength) * (1.0 + 2.0 * directionalEdge) - directionalEdge;
    return smoothstep(noiseValue - directionalEdge, noiseValue + directionalEdge, x);
}

float directionalShade(float3 worldPos)
{
    float2 q = worldPos.xy + worldPos.z * 0.7;
    return directionalShadeMin + directionalShadeFine * directionalNoise(q / directionalFineCell + 17.3)
        + directionalShadeMid * directionalNoise(q / directionalMidCell + 5.1);
}

float directionalEdgeShade(float mask)
{
    return lerp(directionalEdgeDark, 1.0, saturate(mask));
}

#endif
