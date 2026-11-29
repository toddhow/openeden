// Motion blur, in Slang (task 0381, stage B2 of the Community Shaders parity plan; decision 0009: new shaders are
// written in Slang; ideas only, no code of another project). One compute pass (Render::MotionBlurPass,
// components/render/motionblur.cpp) over the HDR scene after depth of field, before the exposure measure, bloom and the
// tonemap.
//
// Every pixel has a screen motion over the last frame (the velocity image of Render::Velocity: currentUV - previousUV,
// camera motion from the depth plus skinned actors' motion; the sky has none stored, so its camera rotation is worked out
// here from the same matrix). It is turned into pixels, multiplied by shutter / dt (so the blur is as long as the motion
// during the shutter time whatever the frame rate) and cut to a limit. The pixel then gathers colour along that line,
// the samples spread over the shutter and jittered by interleaved gradient noise (the same every frame: no flicker).
//
// Depth aware (McGuire's idea of sample weights, written here from the description): a sample in front of the pixel (or
// level with it) counts by how far its OWN blur reaches this pixel, a sample behind it only as far as the PIXEL's own
// blur reaches, so a still foreground does not smear over a moving background and a fast foreground bleeds over what is
// behind it. A pixel whose own blur is under one pixel is passed through: a still pixel next to a fast actor is not
// blurred by the actor (a known limit, no neighbourhood-maximum pass).
//
// The CPU twin of the formulas is components/render/motionblurmath.hpp (Render::MotionBlur); change them together. The
// constants below are read back by a test (RenderMotionBlurShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- motionblurmath.hpp constants ----
static const float MIN_BLUR_PIXELS = 1.0;
static const float SKY_DEPTH = 100000000.0;
static const float DEPTH_TOLERANCE_FRACTION = 0.1;
static const float MIN_DEPTH_TOLERANCE = 16.0;
static const int MAX_TAPS = 32;

// The bindings of the pass's descriptor set (components/render/motionblur.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene, linear filtering
[[vk::binding(1, 0)]] Sampler2D linearDepth; // the stored linear depth in game units (0: nothing opaque), nearest
[[vk::binding(2, 0)]] Sampler2D velocityTex; // currentUV - previousUV, from the velocity pass, nearest
[[vk::binding(3, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;

struct Push
{
    float4x4 toPrevClip; // this frame's view space to the previous frame's clip space (Render::Velocity::toPreviousClip)
    float4 a; // x: shutter / dt, y: the longest blur (pixels), z: taps, w: unused
    float4 b; // xy: the projection's [0][0] and [1][1], zw: the image size in texels
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float gradientNoise(int2 p)
{
    float v = 0.06711056 * float(p.x) + 0.00583715 * float(p.y);
    float inner = v - floor(v);
    float w = 52.9829189 * inner;
    return w - floor(w);
}

// Task 0408 stage c: the blur runs at the output size; the stored depth and velocity are the scene's, smaller when the
// render scale is below 1. renderTexelOf is Render::RenderScale::renderTexel (components/render/renderscale.hpp), the
// identity when the two sizes are equal.
int2 renderTexelOf(int2 outTexel)
{
    uint rw, rh;
    linearDepth.GetDimensions(rw, rh);
    float2 ratio = float2(float(rw), float(rh)) / float2(push.b.z, push.b.w);
    return min(int2(int(rw) - 1, int(rh) - 1), int2(floor((float2(outTexel) + 0.5) * ratio)));
}

// The screen motion of this texel over the last frame, in UV units.
float2 motionOf(int2 texel, float depth)
{
    float2 size = float2(push.b.z, push.b.w);
    if (depth > 0.0)
    {
        float2 v = velocityTex.Load(int3(renderTexelOf(texel), 0)).rg;
        if (!all(v == v))
            return float2(0.0, 0.0);
        return v;
    }
    // No stored depth: the sky (and blended things), a direction through the rotation part of the matrix, as the
    // temporal anti-aliasing resolve does.
    float2 uv = (float2(texel) + 0.5) / size;
    float3 dir = float3((uv * 2.0 - 1.0) / push.b.xy, -1.0);
    float4 clip = mul(push.toPrevClip, float4(dir, 0.0));
    if (!(clip.w > 0.0))
        return float2(0.0, 0.0);
    float2 previousUv = clip.xy / clip.w * 0.5 + 0.5;
    return uv - previousUv;
}

// Render::MotionBlur::blurVector: pixels, scaled by shutter / dt, cut to the limit.
float2 blurVectorOf(float2 motionUv)
{
    float2 v = motionUv * float2(push.b.z, push.b.w) * push.a.x;
    if (!all(v == v))
        return float2(0.0, 0.0);
    float len = length(v);
    if (len > push.a.y && len > 0.0)
        v *= max(push.a.y, 0.0) / len;
    return v;
}

float depthOrSky(float depth)
{
    if (!(depth > 0.0) || depth > 3.0e38)
        return SKY_DEPTH;
    return depth;
}

float spreadCover(float len, float dist)
{
    return clamp(0.5 * len - dist + 1.0, 0.0, 1.0);
}

float behindShare(float sampleDepth, float pixelDepth)
{
    float tolerance = max(pixelDepth * DEPTH_TOLERANCE_FRACTION, MIN_DEPTH_TOLERANCE);
    return clamp((sampleDepth - pixelDepth) / tolerance, 0.0, 1.0);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void blurMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = float2(push.b.z, push.b.w);
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    int2 texel = int2(id.xy);
    float3 centreColour = sceneColor.Load(int3(texel, 0)).rgb;
    centreColour = clamp(centreColour, float3(0.0, 0.0, 0.0), float3(60000.0, 60000.0, 60000.0));
    if (!all(centreColour == centreColour))
        centreColour = float3(0.0, 0.0, 0.0);
    float rawDepth = linearDepth.Load(int3(renderTexelOf(texel), 0)).r;
    float centreDepth = depthOrSky(rawDepth);
    float2 vC = blurVectorOf(motionOf(texel, rawDepth));
    float lenC = length(vC);
    if (lenC < MIN_BLUR_PIXELS)
    {
        resultStore[texel] = float4(centreColour, 1.0);
        return;
    }
    int taps = clamp(int(push.a.z), 4, MAX_TAPS);
    float noise = gradientNoise(texel);
    int2 maxTexel = int2(int(size.x) - 1, int(size.y) - 1);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    for (int i = 0; i < taps; ++i)
    {
        float t = (float(i) + noise) / float(taps) - 0.5;
        float2 offset = vC * t;
        float2 p = float2(texel) + 0.5 + offset;
        int2 sampleTexel = clamp(int2(floor(p)), int2(0, 0), maxTexel);
        float sampleRaw = linearDepth.Load(int3(renderTexelOf(sampleTexel), 0)).r;
        float sampleDepth = depthOrSky(sampleRaw);
        float lenS = length(blurVectorOf(motionOf(sampleTexel, sampleRaw)));
        float dist = length(offset);
        float w = (1.0 - behindShare(sampleDepth, centreDepth)) * spreadCover(lenS, dist)
            + behindShare(sampleDepth, centreDepth) * spreadCover(lenC, dist);
        float3 colour = sceneColor.SampleLevel(p / size, 0.0).rgb;
        colour = clamp(colour, float3(0.0, 0.0, 0.0), float3(60000.0, 60000.0, 60000.0));
        if (!all(colour == colour))
            colour = float3(0.0, 0.0, 0.0);
        sum += colour * w;
        weight += w;
    }
    // Nothing reached this pixel (every sample was a still or distant thing that covers it not at all): keep it.
    if (weight < 1.0e-4)
        resultStore[texel] = float4(centreColour, 1.0);
    else
        resultStore[texel] = float4(sum / weight, 1.0);
}
