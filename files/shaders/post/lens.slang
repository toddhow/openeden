// Lens effects, in Slang (task 0383, stage B3 of the Community Shaders parity plan; decision 0009: new shaders are
// written in Slang; ideas only, no code of another project). One compute pass (Render::LensPass,
// components/render/lens.cpp) over the HDR scene after motion blur, before the exposure measure, bloom and the tonemap,
// so the flare is bloomed and the vignette is seen by the exposure like any other picture:
//
//   chromatic aberration  the red channel is read a little farther from the middle of the picture and the blue a little
//                         nearer, by an amount that grows with the radius: coloured fringes at the edges only.
//   vignette              the colour is darkened toward the corners.
//   lens flare            ghosts of the sun on the line through the middle of the picture and the sun: soft tinted discs.
//                         Their strength is the sun's visibility (the occlusion query the sky already makes, followed in
//                         time on the CPU) times a fade as the sun leaves the picture; there is nothing when the sun
//                         is behind the camera, hidden or down. No texture is read for them: the shape is computed.
//
// The CPU twin of the formulas is components/render/lensmath.hpp (Render::Lens); change them together. The constants
// below are read back by a test (RenderLensShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- lensmath.hpp constants ----
static const float VIGNETTE_START = 0.35;
static const float VIGNETTE_END = 1.0;
static const int GHOST_COUNT = 4;
static const float GHOST_POSITION[4] = { -0.4, -0.9, 0.55, -1.5 };
static const float GHOST_RADIUS[4] = { 0.07, 0.13, 0.05, 0.2 };
static const float GHOST_STRENGTH[4] = { 1.0, 0.5, 0.8, 0.25 };
// Only the look of the ghosts: not in the twin.
static const float3 GHOST_TINT[4] = { float3(1.0, 0.9, 0.7), float3(0.7, 0.9, 1.0), float3(1.0, 0.8, 0.9), float3(0.8, 1.0, 0.8) };

// The bindings of the pass's descriptor set (components/render/lens.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene, linear filtering
[[vk::binding(1, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;

struct Push
{
    float4 a; // x: vignette strength, y: aberration (a fraction), z: the flare's brightness (0: none), w: width / height
    float4 b; // xy: the sun's picture coordinates, zw: the image size in texels
    float4 c; // xyz: the sun's tint, w: unused
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float smoothStep01(float a, float b, float x)
{
    float t = clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

float3 safeColour(float3 c)
{
    c = clamp(c, float3(0.0, 0.0, 0.0), float3(60000.0, 60000.0, 60000.0));
    if (!all(c == c))
        return float3(0.0, 0.0, 0.0);
    return c;
}

// Render::Lens::ghostShape
float ghostShape(float t)
{
    if (t >= 1.0)
        return 0.0;
    float body = 0.3 + 0.7 * smoothStep01(0.3, 1.0, t);
    return body * (1.0 - smoothStep01(0.85, 1.0, t));
}

[shader("compute")]
[numthreads(16, 16, 1)]
void lensMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = float2(push.b.z, push.b.w);
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    float2 uv = (float2(id.xy) + 0.5) / size;
    float aspect = push.a.w;

    // Render::Lens::radius
    float2 fromMiddle = uv - 0.5;
    float corner = 0.5 * sqrt(aspect * aspect + 1.0);
    float r = length(fromMiddle * float2(aspect, 1.0)) / corner;

    // Render::Lens::aberrationScale: the red and the blue move in opposite directions along the line from the middle.
    float3 colour;
    float shift = max(push.a.y, 0.0) * clamp(r, 0.0, 1.5);
    if (shift > 0.0)
    {
        float2 offset = fromMiddle * shift;
        colour = float3(sceneColor.SampleLevel(uv + offset, 0.0).r, sceneColor.SampleLevel(uv, 0.0).g,
            sceneColor.SampleLevel(uv - offset, 0.0).b);
    }
    else
        colour = sceneColor.SampleLevel(uv, 0.0).rgb;
    colour = safeColour(colour);

    // Render::Lens::vignetteFactor
    colour *= 1.0 - clamp(push.a.x, 0.0, 1.0) * smoothStep01(VIGNETTE_START, VIGNETTE_END, r);

    if (push.a.z > 0.0)
    {
        float3 flare = float3(0.0, 0.0, 0.0);
        float2 sun = push.b.xy;
        for (int i = 0; i < GHOST_COUNT; ++i)
        {
            float2 centre = 0.5 + (sun - 0.5) * GHOST_POSITION[i];
            float d = length((uv - centre) * float2(aspect, 1.0));
            float s = ghostShape(d / GHOST_RADIUS[i]);
            flare += GHOST_TINT[i] * (GHOST_STRENGTH[i] * s);
        }
        colour += flare * push.c.xyz * push.a.z;
    }
    resultStore[int2(id.xy)] = float4(colour, 1.0);
}
