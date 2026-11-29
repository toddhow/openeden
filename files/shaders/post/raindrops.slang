// Raindrops on the camera lens, in Slang (task 0387, stage B4 of the Community Shaders parity plan; decision 0009: new
// shaders are written in Slang; ideas only, no code of another project). One compute pass (Render::RaindropPass,
// components/render/raindrops.cpp) over the HDR scene after the lens effects, before the exposure measure, bloom and
// the tonemap.
//
// The picture is cut into square cells in two sizes. Each cell holds at most one drop at a time: the drop grows, holds,
// slides down a little with some stop and go, and dries away; then the cell's next cycle begins. All numbers of a cell
// and cycle come from a hash of the cell and the cycle number, and the clock is the game's simulation time, so there is
// nothing random at run time. A drop is a small lens: the picture inside it is read from the opposite side of the
// drop's middle (an upside down, magnified view), with a darker rim and a small highlight.
//
// The CPU twin of the schedule is components/render/raindropsmath.hpp (Render::Raindrops); change them together. The
// constants below are read back by a test (RenderRaindropsShader).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- raindropsmath.hpp constants ----
static const int LAYER_COUNT = 2;
static const float LAYER_CELL[2] = { 0.22, 0.09 };
static const float PERIOD_MIN = 10.0;
static const float PERIOD_MAX = 20.0;
static const float HOLD_MIN = 1.5;
static const float HOLD_MAX = 4.0;
static const float SLIDE_DURATION = 5.0;
static const float SLIDE_MAX = 0.3;
static const float GROW_TIME = 0.4;
static const float DRY_START = 0.7;
static const float DRY_END = 0.95;
static const float DENSITY_CAP = 0.65;
static const float RADIUS_MIN = 0.10;
static const float RADIUS_MAX = 0.20;
static const float START_MIN = 0.28;
static const float START_MAX = 0.42;
static const float CENTRE_X_MIN = 0.30;
static const float CENTRE_X_MAX = 0.70;
static const float STRETCH = 1.2;
// Only the look: not in the twin. How far the picture is read from the other side of the drop (in drop radii).
static const float REFRACTION = 1.4;

[[vk::binding(0, 0)]] Sampler2D sceneColor; // the HDR scene, linear filtering
[[vk::binding(1, 0)]] [format("rgba16f")] RWTexture2D<float4> resultStore;

struct Push
{
    float4 a; // x: wetness 0 to 1 (times the density setting), y: time in seconds, z: width / height, w: size multiplier
    float4 b; // xy: the image size in texels
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float smoothStep01(float a, float b, float x)
{
    float t = clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

uint pcg(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// A number in [0, 1) from a seed and a stream.
float rnd(uint seed, uint stream)
{
    return float(pcg(seed ^ pcg(stream + 0x9e3779b9u)) >> 8u) * (1.0 / 16777216.0);
}

float3 safeColour(float3 c)
{
    c = clamp(c, float3(0.0, 0.0, 0.0), float3(60000.0, 60000.0, 60000.0));
    if (!all(c == c))
        return float3(0.0, 0.0, 0.0);
    return c;
}

// The picture seen through the drops of one layer at this pixel. `colour` is what is there so far; returns it changed.
float3 dropLayer(int layer, float2 uv, float aspect, float time, float wet, float sizeScale, float3 colour)
{
    float cellSize = LAYER_CELL[layer] * sizeScale;
    float2 p = float2(uv.x * aspect, uv.y) / cellSize;
    int2 cell = int2(floor(p));
    float2 f = p - float2(cell);

    uint seed = pcg(uint(cell.x + 4096) * 8191u + uint(cell.y + 4096)) ^ pcg(uint(layer) + 77u);
    float period = lerp(PERIOD_MIN, PERIOD_MAX, rnd(seed, 1u));
    float cyclesDone = time / period + rnd(seed, 2u);
    float cycle = floor(cyclesDone);
    float age = (cyclesDone - cycle) * period;
    uint cs = pcg(seed + uint(int(cycle) & 0xffff) * 40503u);

    float h0 = rnd(cs, 3u);
    // Render::Raindrops::presence
    float here = smoothStep01(h0, h0 + 0.1, wet * DENSITY_CAP);
    if (here <= 0.0)
        return colour;
    // Render::Raindrops::lifeFactor
    float life = smoothStep01(0.0, GROW_TIME, age) * (1.0 - smoothStep01(DRY_START * period, DRY_END * period, age));
    float size = here * life;
    if (size <= 0.0)
        return colour;

    float radius = lerp(RADIUS_MIN, RADIUS_MAX, rnd(cs, 4u)) * size;
    float hold = lerp(HOLD_MIN, HOLD_MAX, rnd(cs, 5u));
    // Render::Raindrops::slide
    float x = smoothStep01(0.0, 1.0, (age - hold) / SLIDE_DURATION);
    float slid = SLIDE_MAX * (x + 0.03 * sin(18.0 * x) * sin(3.14159265 * x));
    float2 centre = float2(lerp(CENTRE_X_MIN, CENTRE_X_MAX, rnd(cs, 6u)),
        lerp(START_MIN, START_MAX, rnd(cs, 7u)) + slid);

    float2 q = (f - centre) / float2(radius, radius * STRETCH);
    float d2 = dot(q, q);
    if (d2 >= 1.0)
        return colour;
    float d = sqrt(d2);
    float edge = 1.0 - smoothStep01(0.9, 1.0, d);

    // The picture through the drop: read from the opposite side of the middle, in the drop's own size.
    float2 toUv = float2(1.0 / aspect, 1.0) * cellSize;
    float2 offset = -q * float2(radius, radius * STRETCH) * REFRACTION * toUv;
    float3 seen = safeColour(sceneColor.SampleLevel(uv + offset, 0.0).rgb);
    // A darker rim, and a small highlight toward the upper left (the sky's light on the wet surface).
    float3 n = normalize(float3(q.x, q.y, sqrt(max(1.0 - d2, 0.0))));
    float3 lightDir = normalize(float3(-0.4, -0.5, 0.77));
    float spec = pow(max(dot(n, lightDir), 0.0), 40.0);
    float luma = dot(seen, float3(0.2126, 0.7152, 0.0722));
    seen *= 1.0 - 0.35 * smoothStep01(0.6, 1.0, d);
    seen += float3(1.0, 1.0, 1.0) * (spec * 0.2 * max(luma, 0.05));
    return lerp(colour, seen, edge);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void raindropsMain(uint3 id : SV_DispatchThreadID)
{
    float2 size = push.b.xy;
    if (float(id.x) >= size.x || float(id.y) >= size.y)
        return;
    float2 uv = (float2(id.xy) + 0.5) / size;
    float3 colour = safeColour(sceneColor.SampleLevel(uv, 0.0).rgb);
    float wet = push.a.x;
    if (wet > 0.0)
    {
        for (int layer = 0; layer < LAYER_COUNT; ++layer)
            colour = dropLayer(layer, uv, push.a.z, push.a.y, wet, push.a.w, colour);
    }
    resultStore[int2(id.xy)] = float4(colour, 1.0);
}
