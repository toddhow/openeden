// The spatial resolve of the render scale, in Slang (task 0408 stage c, stage H0 of the Community Shaders parity plan;
// decision 0009: new shaders are written in Slang). One compute pass (Render::RenderScaleResolvePass,
// components/render/renderscaleresolve.cpp) that brings the scene colour, drawn at a fraction of the window, to the
// window's size: every output texel is a bicubic reconstruction (Catmull-Rom, or a sharper member of the family by
// `render scale sharpness`) of the 4 by 4 render texels around the position the output texel's centre has in the render
// picture, cut to the range of the four texels nearest to it, so it cannot ring or overshoot on an HDR highlight.
// Everything after this pass (depth of field, motion blur, lens, bloom, the tonemap) runs at the window's size.
//
// The CPU twin of the weights is components/render/renderscaleresolvemath.hpp (Render::RenderScale); change them
// together. The numbers are read back by a test (RenderScaleResolveShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// The bindings of the pass's descriptor set (components/render/renderscaleresolve.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene at the render size, read by texel (Load)
[[vk::binding(1, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore; // the window's size

struct Push
{
    float4 a; // xy: the render size in texels, zw: the output size in texels
    float4 b; // x: the bicubic parameter (-0.5: Catmull-Rom), yzw: unused
};
[[vk::push_constant]] ConstantBuffer<Push> push;

// Render::RenderScale::bicubicWeight
float bicubicWeight(float x, float a)
{
    float d = abs(x);
    if (d < 1.0)
        return ((a + 2.0) * d - (a + 3.0)) * d * d + 1.0;
    if (d < 2.0)
        return ((a * d - 5.0 * a) * d + 8.0 * a) * d - 4.0 * a;
    return 0.0;
}

float3 safeColour(float3 c)
{
    c = clamp(c, float3(0.0, 0.0, 0.0), float3(60000.0, 60000.0, 60000.0));
    if (!all(c == c))
        return float3(0.0, 0.0, 0.0);
    return c;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void renderscaleMain(uint3 id : SV_DispatchThreadID)
{
    float2 outSize = push.a.zw;
    if (float(id.x) >= outSize.x || float(id.y) >= outSize.y)
        return;
    float2 renderSize = push.a.xy;
    int2 maxTexel = int2(int(renderSize.x) - 1, int(renderSize.y) - 1);
    // The place of this output texel's centre in the render picture, in texels; the texel left and above it, and the
    // distance from that texel's centre.
    float2 p = (float2(id.xy) + 0.5) * (renderSize / outSize) - 0.5;
    float2 base = floor(p);
    float2 f = p - base;
    float a = push.b.x;
    float wx[4] = { bicubicWeight(1.0 + f.x, a), bicubicWeight(f.x, a), bicubicWeight(1.0 - f.x, a), bicubicWeight(2.0 - f.x, a) };
    float wy[4] = { bicubicWeight(1.0 + f.y, a), bicubicWeight(f.y, a), bicubicWeight(1.0 - f.y, a), bicubicWeight(2.0 - f.y, a) };
    int2 origin = int2(base) - 1;

    float3 sum = float3(0.0, 0.0, 0.0);
    float3 lowest = float3(1.0e30, 1.0e30, 1.0e30);
    float3 highest = float3(-1.0e30, -1.0e30, -1.0e30);
    for (int j = 0; j < 4; ++j)
    {
        float3 row = float3(0.0, 0.0, 0.0);
        for (int i = 0; i < 4; ++i)
        {
            int2 t = clamp(origin + int2(i, j), int2(0, 0), maxTexel);
            float3 c = safeColour(sceneColor.Load(int3(t, 0)).rgb);
            row += c * wx[i];
            // The four texels nearest to the sample point (taps 1 and 2 on each axis) bound the result.
            if (i >= 1 && i <= 2 && j >= 1 && j <= 2)
            {
                lowest = min(lowest, c);
                highest = max(highest, c);
            }
        }
        sum += row * wy[j];
    }
    resultStore[int2(id.xy)] = float4(clamp(sum, lowest, highest), 1.0);
}
