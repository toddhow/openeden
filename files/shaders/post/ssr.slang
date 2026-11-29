// Screen-space reflections, in Slang (task 0393, stage E1 of the Community Shaders parity plan; decision 0009: new shaders
// are written in Slang; ideas only, no code of any other project). One compute pass (Render::SsrPass,
// components/render/ssr.cpp) over the HDR scene right after it (and after the physical atmosphere's haze), before the
// velocity, occlusion and TAA passes, so TAA cleans its noise.
//
// The object and terrain shaders already add an environment reflection to a glossy or wet surface's colour (a baked
// probe, the sky in a puddle): `T`. With GBUFFER_REFLECT they also write T and the weight W it was multiplied by (the
// Fresnel and scale, one number) to the reflection output. This pass marches the stored linear depth along the mirror
// direction of such a pixel and, where it finds a surface, takes T out and puts W times the colour of what it found in:
// scene + confidence * strength * (W * hit - T). A ray that finds nothing has confidence 0: the pixel is untouched, so the
// reflection never doubles. The normal image's w is the roughness the reflection was added at (a puddle's, not the dry
// ground's), and for a puddle the normal is the puddle's own flat normal.
//
// The ray: from the pixel's view-space position (off its surface by a small bias), in the mirror direction, cut at the near
// plane and the maximum distance; marched in equal steps of the screen-space line with 1/z linear along it
// (perspective-correct); a step whose ray point is behind the stored depth by less than the thickness is a hit (the
// thickness widens by the ray's own depth change over a step, so a coarse step cannot jump a thin thing), then refined by a
// few bisections. The steps start at an offset by interleaved gradient noise (the same every frame; TAA's jitter does the
// rest).
//
// The CPU twin of the formulas is components/render/ssrmath.hpp (Render::Ssr); change them together. The constants below
// are read back by a test (RenderSsrShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- ssrmath.hpp constants ----
static const float MIN_WEIGHT = 0.001;
static const float EDGE_FADE_UV = 0.1;
static const float DISTANCE_FADE_START = 0.7;
static const float FACING_FADE_WIDTH = 0.15;
static const float ROUGHNESS_FADE_START = 0.5;
static const float RAY_BIAS_FRACTION = 0.002;
static const float RAY_BIAS_MIN = 1.0;
static const float NEAR_PLANE_UNITS = 1.0;
static const float STEP_THICKNESS_SHARE = 1.0;
static const int MAX_STEPS = 128;
static const int REFINE_STEPS = 5;

// The bindings of the pass's descriptor set (components/render/ssr.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene (after the haze), read with Load
[[vk::binding(1, 0)]] Sampler2D linearDepth; // the stored linear depth in game units (0: nothing opaque)
[[vk::binding(2, 0)]] Sampler2D normalTex; // the stored view-space normal; w is the roughness of the reflection
[[vk::binding(3, 0)]] Sampler2D reflectTex; // rgb: the environment reflection in the colour, a: its weight
[[vk::binding(4, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;

struct Push
{
    float4 a; // x: strength, y: the longest ray (game units), z: the roughness where the reflection is gone, w: thickness
    float4 b; // xy: the projection's [0][0] and [1][1], zw: the image size in texels
    float4 c; // x: steps, y: debug view (0 none, 1 the weight, 2 the reflection term, 3 found and confidence)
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

// The ray's view distance along the view axis at the screen-line fraction t: 1/z is linear along the line.
float rayDepthAt(float k0, float k1, float t)
{
    return 1.0 / lerp(k0, k1, t);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void ssrMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = float2(push.b.z, push.b.w);
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    int2 texel = int2(id.xy);
    float3 scene = safeColour(sceneColor.Load(int3(texel, 0)).rgb);
    float4 refl = reflectTex.Load(int3(texel, 0));
    float depth = linearDepth.Load(int3(texel, 0)).r;
    float4 nr = normalTex.Load(int3(texel, 0));
    float3 pixelNormal = nr.xyz;
    float roughnessFade = 1.0 - smoothStep01(ROUGHNESS_FADE_START * push.a.z, push.a.z, nr.w);
    if (push.c.y > 0.5 && push.c.y < 1.5)
    {
        resultStore[texel] = float4(refl.a * 8.0, refl.a * 8.0, refl.a * 8.0, 1.0);
        return;
    }
    if (push.c.y > 1.5 && push.c.y < 2.5)
    {
        resultStore[texel] = float4(refl.rgb * 4.0, 1.0);
        return;
    }
    if (!(refl.a > MIN_WEIGHT) || !(depth > 0.0) || !(dot(pixelNormal, pixelNormal) > 0.25) || !(roughnessFade > 0.0)
        || !all(refl.rgb == refl.rgb))
    {
        resultStore[texel] = float4(scene, 1.0);
        return;
    }
    float3 N = normalize(pixelNormal);
    float2 uv0 = (float2(texel) + 0.5) / size;
    float3 P = viewPosOf(uv0, depth);
    float3 V = normalize(P);
    float3 R = reflect(V, N);
    float maxDistance = max(push.a.y, 1.0);
    float bias = max(RAY_BIAS_MIN, RAY_BIAS_FRACTION * depth);
    float3 S0 = P + N * bias;
    float tMax = maxDistance;
    // Cut at the near plane when the ray comes back towards the camera.
    if (S0.z + R.z * tMax > -NEAR_PLANE_UNITS)
        tMax = (-NEAR_PLANE_UNITS - S0.z) / max(R.z, 1.0e-6);
    if (!(tMax > bias) || !(S0.z < -NEAR_PLANE_UNITS))
    {
        resultStore[texel] = float4(scene, 1.0);
        return;
    }
    float3 S1 = S0 + R * tMax;
    float2 uvA = uvOf(S0);
    float2 uvB = uvOf(S1);
    float k0 = 1.0 / (-S0.z);
    float k1 = 1.0 / (-S1.z);
    int steps = clamp(int(push.c.x), 8, MAX_STEPS);
    float noise = gradientNoise(texel);
    float thicknessBase = push.a.w;

    bool found = false;
    float hitT = 0.0;
    float lo = 0.0;
    float prevZ = -S0.z;
    for (int i = 0; i < MAX_STEPS; ++i)
    {
        if (i >= steps)
            break;
        float t = (float(i) + 0.5 + (noise - 0.5) * 0.8) / float(steps);
        float2 uv = lerp(uvA, uvB, t);
        if (uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0)
            break;
        float zRay = rayDepthAt(k0, k1, t);
        float sceneZ = linearDepth.Load(int3(int2(uv * size), 0)).r;
        if (sceneZ > 0.0)
        {
            float diff = zRay - sceneZ;
            float thick = max(thicknessBase + 0.01 * sceneZ, STEP_THICKNESS_SHARE * abs(zRay - prevZ));
            if (diff > 0.0 && diff < thick)
            {
                found = true;
                hitT = t;
                break;
            }
        }
        lo = t;
        prevZ = zRay;
    }
    if (found)
    {
        // Bisect between the last step that was in front and the hit.
        float hi = hitT;
        for (int r = 0; r < REFINE_STEPS; ++r)
        {
            float mid = 0.5 * (lo + hi);
            float2 uvm = clamp(lerp(uvA, uvB, mid), float2(0.0, 0.0), float2(0.9999, 0.9999));
            float sz = linearDepth.Load(int3(int2(uvm * size), 0)).r;
            if (sz > 0.0 && rayDepthAt(k0, k1, mid) > sz)
                hi = mid;
            else
                lo = mid;
        }
        hitT = hi;
    }
    if (!found)
    {
        resultStore[texel] = push.c.y > 2.5 ? float4(0.6, 0.0, 0.0, 1.0) : float4(scene, 1.0);
        return;
    }

    float2 uvHit = clamp(lerp(uvA, uvB, hitT), float2(0.0, 0.0), float2(0.9999, 0.9999));
    int2 hitTexel = clamp(int2(uvHit * size), int2(0, 0), int2(int(size.x) - 1, int(size.y) - 1));
    float hitZ = linearDepth.Load(int3(hitTexel, 0)).r;
    if (!(hitZ > 0.0))
    {
        resultStore[texel] = float4(scene, 1.0);
        return;
    }
    float3 hitPos = viewPosOf((float2(hitTexel) + 0.5) / size, hitZ);
    float ratio = length(hitPos - S0) / maxDistance;
    float3 hitNormal = normalTex.Load(int3(hitTexel, 0)).xyz;
    float facing = dot(normalize(hitNormal), R);
    float edge = smoothStep01(0.0, EDGE_FADE_UV, min(min(uvHit.x, uvHit.y), min(1.0 - uvHit.x, 1.0 - uvHit.y)));
    float distanceFade = 1.0 - smoothStep01(DISTANCE_FADE_START, 1.0, ratio);
    float facingFade = 1.0 - smoothStep01(-FACING_FADE_WIDTH, 0.0, facing);
    float confidence = edge * distanceFade * facingFade * roughnessFade;
    if (push.c.y > 2.5)
    {
        resultStore[texel] = float4(0.0, confidence, 0.0, 1.0);
        return;
    }
    float3 hit = safeColour(sceneColor.Load(int3(hitTexel, 0)).rgb);
    float k = confidence * push.a.x;
    float3 outColour = max(scene + k * (refl.a * hit - refl.rgb), float3(0.0, 0.0, 0.0));
    resultStore[texel] = float4(outColour, 1.0);
}
