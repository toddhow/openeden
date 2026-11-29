// Grass collision (task 0399, stage F2 of the Community Shaders parity plan; `[Rendering] grass collision`): the neutral
// grass bends away from the nearest actors. CPU twin: components/render/grassbend.hpp (change both together; the
// constants' reasons are there). The buffer (VIEW_ACTORS_BINDING): element 0 = { count, strength, 0, 0 }, elements 1..16
// = { feet x, y, z, radius } in world units. A count of 0 bends nothing.
#ifndef LIB_GROUNDCOVERBEND_SLANG
#define LIB_GROUNDCOVERBEND_SLANG

#include "lib/sets.slang"
#include "lib/view/bindings.slang"

[[vk::binding(VIEW_ACTORS_BINDING, VIEW_SET)]] StructuredBuffer<float4> grassActors;

static const float kGrassBendReachScale = 2.0;
static const float kGrassBendReachMargin = 24.0;
static const float kGrassBendPushShare = 0.55;
static const float kGrassBendPressShare = 0.3;
static const float kGrassBendHeightFull = 48.0;
static const float kGrassBendVerticalReach = 128.0;

// How far a vertex moves, in world units (z negative: pressed down). `base` is the tuft's root, `height` the vertex's
// height above it.
float3 grassBendDisplacement(float3 base, float height)
{
    float3 result = float3(0.0);
    uint n;
    uint stride;
    grassActors.GetDimensions(n, stride);
    if (n < 2u)
        return result;
    float4 header = grassActors[0];
    uint count = min(uint(max(header.x, 0.0)), min(n - 1u, 16u));
    float strength = header.y;
    float t = saturate(height / kGrassBendHeightFull);
    float weightH = t * t;
    if (count == 0u || !(strength > 0.0) || weightH <= 0.0)
        return result;
    for (uint i = 0u; i < count; ++i)
    {
        float4 actor = grassActors[1u + i];
        if (abs(actor.z - base.z) > kGrassBendVerticalReach)
            continue;
        float2 delta = base.xy - actor.xy;
        float d = length(delta);
        float reach = actor.w * kGrassBendReachScale + kGrassBendReachMargin;
        if (!(d < reach))
            continue;
        float u = 1.0 - max(d, 0.0) / reach;
        float w = u * u * (3.0 - 2.0 * u);
        float2 dir = d > 1e-4 ? delta / d : float2(1.0, 0.0);
        float scale = w * weightH * strength * height;
        result.xy += dir * kGrassBendPushShare * scale;
        result.z -= kGrassBendPressShare * scale;
    }
    return result;
}

#endif
