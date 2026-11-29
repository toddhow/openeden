// Capsule shadows, in Slang (task 0400, stage C6 of the Community Shaders parity plan; decision 0009: new shaders are
// written in Slang; ideas only, no code of any other project). One compute pass (Render::CapsulePass,
// components/render/capsuleshadow.cpp) over the HDR scene right after the scene, the atmosphere's haze and the
// screen-space reflections, before the velocity, occlusion and TAA passes, so TAA smooths the result.
//
// Each nearby person is a few capsules (a torso, a head and four leg pieces, built on the CPU from the bones' world
// positions and given here in VIEW space: components/render/capsulemath.hpp, Render::Capsule). For every pixel with a
// stored depth and normal the pass works out how much of the ambient light the capsules take: for each capsule the
// cosine-weighted solid angle of a sphere of SOFTNESS times its radius at the closest point of its axis (inverse square
// of the distance, 1 at contact, faded to 0 between FADE_START and FADE_END of those radii), the capsules of all actors
// combined as 1 - product(1 - occlusion). The colour is then scaled by 1 - strength * occlusion. The occlusion is for
// the AMBIENT light but the pass cannot tell the ambient part of a lit pixel, so it darkens the whole colour: this is
// right in shade and indoors and soft in the sun (strength is the knob).
//
// The CPU twin of the formulas is components/render/capsulemath.hpp; change them together. The constants below are read
// back by a test (RenderCapsuleShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- capsulemath.hpp constants ----
static const float SOFTNESS = 1.5;
static const float FADE_START = 2.5;
static const float FADE_END = 4.0;
static const int MAX_ACTORS = 16;
static const int CAPSULES_PER_ACTOR = 6;
static const int VECTORS_PER_ACTOR = 13;
static const float OWN_BODY_TORSO_SCALE = 1.3;
static const float OWN_BODY_LEG_SCALE = 1.0;

// The bindings of the pass's descriptor set (components/render/capsuleshadow.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene, read with Load
[[vk::binding(1, 0)]] Sampler2D linearDepth; // the stored linear depth in game units (0: nothing opaque)
[[vk::binding(2, 0)]] Sampler2D normalTex; // the stored view-space normal
struct Capsules
{
    float4 v[208]; // MAX_ACTORS * VECTORS_PER_ACTOR
};
[[vk::binding(3, 0)]] ConstantBuffer<Capsules> capsules;
[[vk::binding(4, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;

struct Push
{
    float4 a; // x: strength, y: the number of actors in the buffer, zw: the projection's [0][0] and [1][1]
    float4 b; // xy: the image size in texels, zw: debug view (0 none, 1 the occlusion, 2 left half untouched) and unused
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float smoothStep01(float a, float b, float x)
{
    if (!(b > a))
        return x >= b ? 1.0 : 0.0;
    float t = clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

float axisDistance(float3 p, float3 a, float3 b)
{
    float3 ab = b - a;
    float lengthSquared = dot(ab, ab);
    float t = 0.0;
    if (lengthSquared > 1e-12)
        t = clamp(dot(p - a, ab) / lengthSquared, 0.0, 1.0);
    return length(a + ab * t - p);
}

// Render::Capsule::segmentOcclusion
float segmentOcclusion(float3 p, float3 n, float3 a, float3 b, float radius)
{
    float3 ab = b - a;
    float lengthSquared = dot(ab, ab);
    float t = 0.0;
    if (lengthSquared > 1e-12)
        t = clamp(dot(p - a, ab) / lengthSquared, 0.0, 1.0);
    float3 toAxis = a + ab * t - p;
    float distance = length(toAxis);
    if (!(distance > 1e-4))
        return 0.0;
    float facing = clamp(dot(n, toAxis) / distance, 0.0, 1.0);
    float reach = radius * SOFTNESS;
    float ratio = reach / distance;
    float occlusion = min(ratio * ratio, 1.0) * facing;
    float fade = 1.0 - smoothStep01(FADE_START * reach, FADE_END * reach, distance);
    return occlusion * fade;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void capsuleMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = push.b.xy;
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    int2 texel = int2(id.xy);
    float3 scene = sceneColor.Load(int3(texel, 0)).rgb;
    float depth = linearDepth.Load(int3(texel, 0)).r;
    float3 n = normalTex.Load(int3(texel, 0)).xyz;
    if (!(depth > 0.0) || !(dot(n, n) > 0.25))
    {
        resultStore[texel] = float4(scene, 1.0);
        return;
    }
    n = normalize(n);
    float2 uv = (float2(texel) + 0.5) / size;
    float3 p = float3((uv * 2.0 - 1.0) / push.a.zw * depth, -depth);
    int count = min(int(push.a.y + 0.5), MAX_ACTORS);
    float occlusion = 0.0;
    for (int actor = 0; actor < count; ++actor)
    {
        int base = actor * VECTORS_PER_ACTOR;
        float4 header = capsules.v[base];
        if (length(p - header.xyz) > header.w)
            continue;
        // Render::Capsule::actorOcclusion: a pixel on the actor's own body is not shaded by it.
        bool onBody = false;
        float actorOcc = 0.0;
        for (int i = 0; i < CAPSULES_PER_ACTOR; ++i)
        {
            float4 a = capsules.v[base + 1 + 2 * i];
            float4 b = capsules.v[base + 2 + 2 * i];
            float scale = i < 2 ? OWN_BODY_TORSO_SCALE : OWN_BODY_LEG_SCALE;
            if (axisDistance(p, a.xyz, b.xyz) < a.w * scale)
            {
                onBody = true;
                break;
            }
            float o = segmentOcclusion(p, n, a.xyz, b.xyz, a.w);
            actorOcc = 1.0 - (1.0 - actorOcc) * (1.0 - o);
        }
        if (!onBody)
            occlusion = 1.0 - (1.0 - occlusion) * (1.0 - actorOcc);
    }
    if (push.b.z > 0.5 && push.b.z < 1.5)
    {
        resultStore[texel] = float4(occlusion * 3.0, occlusion * 3.0, occlusion * 3.0, 1.0);
        return;
    }
    // Debug view 2: the left half of the picture is left as it was, for a comparison inside one frame.
    if (push.b.z > 1.5 && float(id.x) < size.x * 0.5)
    {
        resultStore[texel] = float4(scene, 1.0);
        return;
    }
    float keep = 1.0 - clamp(push.a.x, 0.0, 1.0) * occlusion;
    resultStore[texel] = float4(scene * keep, 1.0);
}
