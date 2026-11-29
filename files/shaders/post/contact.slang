// Screen-space contact shadows, in Slang (task 0416, stage C1 of the Community Shaders parity plan, option b; decision 0009:
// new shaders are written in Slang; ideas only, no code of any other project). One compute pass (Render::ContactPass,
// components/render/contactshadow.cpp) over the HDR scene right after it (after the haze and the screen-space
// reflections), before the velocity, occlusion and TAA passes, so TAA cleans its noise.
//
// The object and terrain shaders write the sun's own part of each lit pixel's colour (its light after the cascade shadow
// times the albedo and the material's diffuse, with the fog's keep share) to the G-buffer's sun output (GBUFFER_SUN).
// This pass marches the stored linear depth from each pixel toward the sun (a short ray, `length` game units) and, where
// the ray goes behind a nearby surface by less than the thickness, takes `sunTerm * strength * occlusion` out of the
// colour: scene - sunTerm * (1 - visibility). Nothing else of the colour (ambient, point lights, specular, emission) is
// touched. A pixel with no sun term, or with no stored depth (the sky), is passed through.
//
// The CPU twin of the formulas is components/render/contactshadowmath.hpp (Render::ContactShadow); change them together.
// The constants below are read back by a test (RenderContactShadowShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- contactshadowmath.hpp constants ----
static const float RAY_BIAS_FRACTION = 0.002;
static const float RAY_BIAS_MIN = 0.75;
static const float NEAR_PLANE_UNITS = 1.0;
static const float STEP_THICKNESS_SHARE = 1.0;
static const float THICKNESS_DEPTH_SHARE = 0.01;
static const float LENGTH_FADE_START = 0.6;
static const int MIN_STEPS = 4;
static const int MAX_STEPS = 64;

// The bindings of the pass's descriptor set (components/render/contactshadow.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene (after the haze and the reflections), read with Load
[[vk::binding(1, 0)]] Sampler2D linearDepth; // the stored linear depth in game units (0: nothing opaque)
[[vk::binding(2, 0)]] Sampler2D normalTex; // the stored view-space normal
[[vk::binding(3, 0)]] Sampler2D sunTex; // rgb: the sun's own part of the colour
[[vk::binding(4, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;

struct Push
{
    float4 a; // x: the strength (already times the sun's fade), y: the ray's length (game units), z: thickness, w: steps
    float4 b; // xy: the projection's [0][0] and [1][1], zw: the image size in texels
    float4 c; // xyz: the unit view-space direction to the sun, w: debug view (0 none, 1 occlusion, 2 sun term, 3 taken out)
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float gradientNoise(int2 p)
{
    float v = 0.06711056 * float(p.x) + 0.00583715 * float(p.y);
    float inner = v - floor(v);
    float w = 52.9829189 * inner;
    return w - floor(w);
}

float3 viewPosOf(float2 uv, float depth)
{
    return float3((uv * 2.0 - 1.0) / push.b.xy * depth, -depth);
}

float2 uvOf(float3 viewPos)
{
    float d = -viewPos.z;
    return (viewPos.xy / (d * push.b.xy)) * 0.5 + 0.5;
}

float smoothStep01(float a, float b, float x)
{
    if (!(b > a))
        return x >= b ? 1.0 : 0.0;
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

[shader("compute")]
[numthreads(16, 16, 1)]
void contactMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = float2(push.b.z, push.b.w);
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    int2 texel = int2(id.xy);
    float3 scene = safeColour(sceneColor.Load(int3(texel, 0)).rgb);
    float3 sun = sunTex.Load(int3(texel, 0)).rgb;
    float depth = linearDepth.Load(int3(texel, 0)).r;
    float debugView = push.c.w;
    if (!all(sun == sun) || !(dot(sun, sun) > 1.0e-10) || !(depth > 0.0))
    {
        resultStore[texel] = float4(debugView > 0.5 ? float3(0.0, 0.0, 0.0) : scene, 1.0);
        return;
    }
    sun = safeColour(sun);
    float3 N = normalTex.Load(int3(texel, 0)).xyz;
    N = dot(N, N) > 0.25 ? normalize(N) : float3(0.0, 0.0, 1.0);
    float3 L = push.c.xyz;
    float2 uv0 = (float2(texel) + 0.5) / size;
    float3 P = viewPosOf(uv0, depth);
    float bias = max(RAY_BIAS_MIN, RAY_BIAS_FRACTION * depth);
    float3 S0 = P + N * bias + L * bias;
    float tMax = max(push.a.y, 1.0);
    // Cut at the near plane when the ray comes back towards the camera.
    if (S0.z + L.z * tMax > -NEAR_PLANE_UNITS)
        tMax = (-NEAR_PLANE_UNITS - S0.z) / max(L.z, 1.0e-6);
    float occlusion = 0.0;
    if (tMax > bias && S0.z < -NEAR_PLANE_UNITS)
    {
        float3 S1 = S0 + L * tMax;
        float2 uvA = uvOf(S0);
        float2 uvB = uvOf(S1);
        float k0 = 1.0 / (-S0.z);
        float k1 = 1.0 / (-S1.z);
        int steps = clamp(int(push.a.w), MIN_STEPS, MAX_STEPS);
        float noise = gradientNoise(texel);
        float prevZ = -S0.z;
        for (int i = 0; i < MAX_STEPS; ++i)
        {
            if (i >= steps)
                break;
            float t = (float(i) + 0.5 + (noise - 0.5) * 0.8) / float(steps);
            float2 uv = lerp(uvA, uvB, t);
            if (uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0)
                break;
            float zRay = 1.0 / lerp(k0, k1, t);
            float sceneZ = linearDepth.Load(int3(int2(uv * size), 0)).r;
            if (sceneZ > 0.0)
            {
                float diff = zRay - sceneZ;
                float thick = max(push.a.z + THICKNESS_DEPTH_SHARE * sceneZ, STEP_THICKNESS_SHARE * abs(zRay - prevZ));
                if (diff > 0.0 && diff < thick)
                {
                    occlusion = 1.0 - smoothStep01(LENGTH_FADE_START, 1.0, t);
                    break;
                }
            }
            prevZ = zRay;
        }
    }
    float vis = 1.0 - clamp(push.a.x * occlusion, 0.0, 1.0);
    if (debugView > 0.5 && debugView < 1.5)
    {
        resultStore[texel] = float4(occlusion, occlusion, occlusion, 1.0);
        return;
    }
    if (debugView > 1.5 && debugView < 2.5)
    {
        resultStore[texel] = float4(sun * 4.0, 1.0);
        return;
    }
    if (debugView > 2.5)
    {
        resultStore[texel] = float4(sun * (1.0 - vis) * 4.0, 1.0);
        return;
    }
    float3 outColour = max(scene - sun * (1.0 - vis), float3(0.0, 0.0, 0.0));
    resultStore[texel] = float4(outColour, 1.0);
}
