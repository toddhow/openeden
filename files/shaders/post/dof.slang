// Depth of field, in Slang (task 0380, stage B1 of the Community Shaders parity plan; decision 0009: new shaders are
// written in Slang; ideas only, no code of another project). Three compute passes (Render::DofPass,
// components/render/dof.cpp) over the HDR scene after the TAA overlay, before the exposure measure, bloom and tonemap:
//
//   focusMain  one thread: the distance the lens is focused on. A fixed distance from the settings, or the median of
//              five depth reads round the middle of the screen, followed over time (exponential, by the frame's dt;
//              the first frame takes it). A view of sky only leaves the focus where it was. Written to a one-entry
//              buffer; nothing is read back by the CPU.
//   cocMain    full size: the circle of confusion of every pixel (a signed diameter in pixels: negative in front of
//              the focus, positive behind it) from the linear depth with the thin lens equation, stored beside the
//              pixel's colour in one image.
//   blurMain   full size: gathers the colour of the pixels whose circle reaches this one, on a golden-angle spiral
//              turned by interleaved gradient noise. A tap behind this pixel may spread over it only as far as this
//              pixel's own circle (a sharp thing in front of a blurred background stays sharp), a tap in front spreads
//              by its whole circle (a blurred foreground bleeds over what is behind it).
//
// The CPU twin of the formulas is components/render/dofmath.hpp (Render::Dof); change them together. The constants
// below are read back by a test (RenderDofShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- dofmath.hpp constants ----
static const float UNITS_PER_METER = 69.99125109;
static const float SKY_DISTANCE_METERS = 100000.0;
static const float MIN_FOCUS_METERS = 0.5;
static const float MAX_STEP = 0.5;
static const float GOLDEN_ANGLE = 2.39996323;
static const float TWO_PI = 6.28318531;
static const int MAX_TAPS = 64;

// The bindings of the pass's descriptor set (components/render/dof.cpp).
[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene, linear filtering
[[vk::binding(1, 0)]] Sampler2D linearDepth; // the stored linear depth in game units (0: nothing opaque), nearest
[[vk::binding(2, 0)]] [format("rgba16f")] RWTexture2D<float4> cocStore; // rgb: colour, a: signed circle (pixels)
[[vk::binding(3, 0)]] Sampler2D cocTex; // the same image, sampled, linear filtering
[[vk::binding(4, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;
[[vk::binding(5, 0)]] RWStructuredBuffer<float4> focusState; // x: the focus in metres

struct Push
{
    float4 a; // x: the fixed focus in metres (0: follow the middle of the screen), y: focal length (m), z: f-number, w: focalPixels
    float4 b; // x: the largest circle (pixels), y: taps, z: the frame's dt, w: how fast the focus follows (per second)
    float4 c; // x: width, y: height, z: 1 on the first frame after a build, w: unused
};
[[vk::push_constant]] ConstantBuffer<Push> push;

// Task 0408 stage c: this pass writes at the output size, and the stored depth is the scene's, which is smaller when the
// render scale is below 1. renderTexelOf is Render::RenderScale::renderTexel (components/render/renderscale.hpp): the
// render-size texel that covers the centre of an output texel, the identity when the two sizes are equal.
int2 renderTexelOf(int2 outTexel, int2 outSize)
{
    uint rw, rh;
    linearDepth.GetDimensions(rw, rh);
    float2 ratio = float2(float(rw), float(rh)) / float2(outSize);
    return min(int2(int(rw) - 1, int(rh) - 1), int2(floor((float2(outTexel) + 0.5) * ratio)));
}

float depthMeters(float units)
{
    if (!(units > 0.0) || units > 3.0e38)
        return SKY_DISTANCE_METERS;
    return min(units / UNITS_PER_METER, SKY_DISTANCE_METERS);
}

float saneFocus(float focus)
{
    float least = max(MIN_FOCUS_METERS, push.a.y * 1.5);
    return max(focus, least);
}

// Dof::cocPixels without the sign and the limit.
float circleOf(float units, float focus)
{
    float d = depthMeters(units);
    float s = saneFocus(focus);
    float f = push.a.y;
    return (f * push.a.w / max(push.a.z, 0.1)) * abs(d - s) / (d * (s - f));
}

[shader("compute")]
[numthreads(1, 1, 1)]
void focusMain(uint3 id : SV_DispatchThreadID)
{
    float previous = focusState[0].x;
    bool first = push.c.z > 0.5 || !(previous > 0.0) || previous > 3.0e38;
    float target = previous;
    bool have = false;
    int count = 0;
    if (push.a.x > 0.0)
    {
        target = push.a.x;
        have = true;
    }
    else
    {
        int2 size = int2(int(push.c.x), int(push.c.y));
        int2 centre = size / 2;
        int2 stepPx = max(size / 32, int2(1, 1));
        int2 spots[5] = { centre, centre + int2(stepPx.x, 0), centre - int2(stepPx.x, 0), centre + int2(0, stepPx.y),
            centre - int2(0, stepPx.y) };
        float valid[5];

        for (int i = 0; i < 5; ++i)
        {
            float depth = linearDepth.Load(int3(renderTexelOf(spots[i], size), 0)).r;
            if (depth > 0.0 && depth < 3.0e38)
            {
                valid[count] = depth;
                count += 1;
            }
        }
        if (count > 0)
        {
            // Insertion sort of at most five numbers.
            for (int i = 1; i < count; ++i)
            {
                float key = valid[i];
                int j = i - 1;
                while (j >= 0 && valid[j] > key)
                {
                    valid[j + 1] = valid[j];
                    j -= 1;
                }
                valid[j + 1] = key;
            }
            float median = (count % 2) == 1 ? valid[count / 2] : 0.5 * (valid[count / 2 - 1] + valid[count / 2]);
            target = max(median / UNITS_PER_METER, MIN_FOCUS_METERS);
            have = true;
        }
    }
    float focus = previous;
    if (first)
        focus = have ? target : 10.0;
    else if (have)
    {
        float dt = clamp(push.b.z, 0.0, MAX_STEP);
        focus = previous + (target - previous) * (1.0 - exp(-max(push.b.w, 0.0) * dt));
    }
    // yzw: what the rule saw, for the trace aid OPENEDEN_DOF_TRACE (target in metres or 0, valid depth reads, 1 when fixed)
    focusState[0] = float4(focus, have ? target : 0.0, float(count), push.a.x > 0.0 ? 1.0 : 0.0);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void cocMain(uint3 id : SV_DispatchThreadID)
{
    int2 size = int2(int(push.c.x), int(push.c.y));
    if (int(id.x) >= size.x || int(id.y) >= size.y)
        return;
    float3 colour = sceneColor.Load(int3(int2(id.xy), 0)).rgb;
    colour = clamp(colour, float3(0.0, 0.0, 0.0), float3(60000.0, 60000.0, 60000.0));
    if (!all(colour == colour))
        colour = float3(0.0, 0.0, 0.0);
    float depth = linearDepth.Load(int3(renderTexelOf(int2(id.xy), size), 0)).r;
    float focus = focusState[0].x;
    float circle = min(circleOf(depth, focus), push.b.x);
    float d = depthMeters(depth);
    float side = d < saneFocus(focus) ? -1.0 : 1.0;
    cocStore[int2(id.xy)] = float4(colour, side * circle);
}

float gradientNoise(int2 p)
{
    float v = 0.06711056 * float(p.x) + 0.00583715 * float(p.y);
    float inner = v - floor(v);
    float w = 52.9829189 * inner;
    return w - floor(w);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void blurMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = float2(push.c.x, push.c.y);
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    float4 centre = cocTex.Load(int3(int2(id.xy), 0));
    float limit = push.b.x;
    if (limit < 0.5)
    {
        resultStore[int2(id.xy)] = float4(centre.rgb, 1.0);
        return;
    }
    float centreCircle = abs(centre.a);
    float reach = 0.5 * limit;
    int taps = clamp(int(push.b.y), 1, MAX_TAPS);
    float rotation = gradientNoise(int2(id.xy)) * TWO_PI;
    float3 sum = centre.rgb;
    float weight = 1.0;
    for (int i = 0; i < taps; ++i)
    {
        float r = sqrt((float(i) + 0.5) / float(taps));
        float a = float(i) * GOLDEN_ANGLE + rotation;
        float radius = r * reach;
        float2 offset = float2(cos(a), sin(a)) * radius;
        float2 uv = (float2(id.xy) + float2(0.5, 0.5) + offset) / size;
        float4 tap = cocTex.SampleLevel(uv, 0.0);
        float tapCircle = abs(tap.a);
        // A tap behind this pixel cannot hide it: its circle is cut to this pixel's own.
        if (tap.a > centre.a)
            tapCircle = min(tapCircle, centreCircle);
        float w = clamp(0.5 * tapCircle - radius + 1.0, 0.0, 1.0);
        sum += tap.rgb * w;
        weight += w;
    }
    resultStore[int2(id.xy)] = float4(sum / weight, 1.0);
}
