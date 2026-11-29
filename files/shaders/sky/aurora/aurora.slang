// The aurora (task 0389, stage D6 of the Community Shaders parity plan; ideas only), in Slang: curtains of green and
// violet light high in the northern night sky on a dome of its own, drawn after the moons and before the low cloud layers
// (so low clouds hide it). No GLSL pair: the C++ side registers the path `sky/aurora` on Pipeline::Graphics::
// slangOnlyPaths. Additive blend (src ONE, dst ONE), no depth.
//
// The maths is Render::Aurora (components/render/auroramath.hpp); the constants and `intensity` below repeat it, change
// both together (a test reads the constants back). Nothing reads a clock: the time, wrapped by the period every angular
// speed divides, and the night's phase seed arrive in the material. PHOTOSENSITIVITY: nothing flashes; the pattern is
// sines advanced at fixed slow speeds, its change per second is bounded by Render::Aurora::maxRelativeRate (tested), and
// the weather share eases at shareRatePerSecond.
//
// Material (this layer has one of its own):
//   ambient.x     the share (0 to 1: night, weather, this night's strength, eased on the CPU)
//   ambient.y     `aurora intensity` (0 to 2)
//   specular.x    the time in seconds wrapped by kPeriodSeconds, specular.y the night's phase seed (0 to 1)
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

static const float kPeriodSeconds = 240.0;
static const int kFoldKOne = 3;
static const int kFoldKTwo = 2;
static const int kStrideK = 5;
static const int kModulationK = 1;
static const float kEnvelopeInner = 0.9;
static const float kEnvelopeOuter = 1.7;
static const float kBaseHeight = 0.28;
static const float kBaseDropPerAzimuth = 0.10;
static const float kFoldAmplitudeOne = 0.07;
static const float kFoldAmplitudeTwo = 0.04;
static const float kFoldFrequencyOne = 2.3;
static const float kFoldFrequencyTwo = 5.1;
static const float kLowerEdgeWidth = 0.08;
static const float kHeightScale = 0.20;
static const float kZenithFadeStart = 0.8;
static const float kZenithFadeEnd = 1.3;
static const float kStrideFrequency = 60.0;
static const float kStrideDepth = 0.25;
static const float kModulationDepth = 0.35;
static const float kHorizonFadeEnd = 0.03;
static const float kPeakRadiance = 0.06;
static const float kHardCapRadiance = 0.12;

static const float kDomeBelowHorizonRadians = 0.05235988;
static const float kPi = 3.14159265358979;
static const int kDomeColumns = 32;
static const int kDomeRows = 8;
static const float kDomeRadius = 900.0;

// lib/sets.glsl
static const int VIEW_SET = 0;
static const int TEXTURE_SET = 2;

// lib/pushconstants.glsl
struct PushConstants
{
    float4x4 projection;
    float4x4 modelview;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> pc;

// lib/material/data.glsl (std140)
struct Material
{
    float4 ambient;
    float4 diffuse;
    float4 emissive;
    float4 specular;
    float shininess;
    float alphaTestCutoff;
    float subsurface;
    float align_dummy2;
    float4 pbr;
};
// lib/material/bindings.glsl: MATERIAL_BINDING = 1 in TEXTURE_SET
[[vk::binding(1, 2)]] ConstantBuffer<Material> material;

// The scene uniform: one declaration for every shader (lib/view/data.slang, lib/view/scene.slang).
import lib.view.scene;

// ---------------------------------------------------------------------------------------------------------------------
// The dome (Render::Cirrus::domeVertex)
// ---------------------------------------------------------------------------------------------------------------------

float3 domeVertex(uint index)
{
    const int cornerColumn[6] = { 0, 1, 0, 1, 1, 0 };
    const int cornerRow[6] = { 0, 0, 1, 0, 1, 1 };
    uint quad = index / 6u;
    uint corner = index % 6u;
    int column = int(quad % uint(kDomeColumns)) + cornerColumn[corner];
    int row = int(quad / uint(kDomeColumns)) + cornerRow[corner];
    float azimuth = 2.0 * kPi * float(column) / float(kDomeColumns);
    float elevation = -kDomeBelowHorizonRadians + (0.5 * kPi + kDomeBelowHorizonRadians) * float(row) / float(kDomeRows);
    float c = cos(elevation);
    return float3(c * cos(azimuth), c * sin(azimuth), sin(elevation));
}

struct VertexOutput
{
    [[vk::location(0)]] float3 domeDir : V_DOMEDIR;
    float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertMain(uint vertexIndex : SV_VulkanVertexID)
{
    VertexOutput output;
    float3 dir = domeVertex(vertexIndex);
    float4 position = mul(pc.projection, mul(pc.modelview, float4(dir * kDomeRadius, 1.0)));
    // vsgopenmw-reverse-depth: farDepth + epsilon, as the procedural sun. Depth is neither tested nor written here.
    position.z = 0.001;
    output.position = position;
    output.domeDir = dir;
    return output;
}


float smoothStepEdges(float e0, float e1, float x)
{
    if (e1 <= e0)
        return x < e0 ? 0.0 : 1.0;
    float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

float phaseOf(float seed, int index)
{
    float x = seed * 7.0 + 0.37 * float(index + 1);
    return 2.0 * kPi * (x - floor(x));
}

// Render::Aurora::intensity: x the value (0 to 1), y the height above the curtain's lower edge.
float2 auroraAt(float a, float e, float t, float seed)
{
    float tau = 2.0 * kPi;
    float w1 = tau * float(kFoldKOne) / kPeriodSeconds;
    float w2 = tau * float(kFoldKTwo) / kPeriodSeconds;
    float w3 = tau * float(kStrideK) / kPeriodSeconds;
    float w4 = tau * float(kModulationK) / kPeriodSeconds;
    float absA = abs(a);
    float envelope = 1.0 - smoothStepEdges(kEnvelopeInner, kEnvelopeOuter, absA);
    float base = kBaseHeight - kBaseDropPerAzimuth * absA
        + kFoldAmplitudeOne * sin(kFoldFrequencyOne * a + w1 * t + phaseOf(seed, 0))
        + kFoldAmplitudeTwo * sin(kFoldFrequencyTwo * a - w2 * t + phaseOf(seed, 1));
    float h = e - base;
    float lower = smoothStepEdges(0.0, kLowerEdgeWidth, h);
    float upper = exp(-max(h, 0.0) / kHeightScale) * (1.0 - smoothStepEdges(kZenithFadeStart, kZenithFadeEnd, e));
    float stride = (1.0 - kStrideDepth) + kStrideDepth * sin(kStrideFrequency * a - w3 * t + phaseOf(seed, 2));
    float modulation = (1.0 - kModulationDepth) + kModulationDepth * (0.5 + 0.5 * sin(w4 * t + phaseOf(seed, 3)));
    float fade = smoothStepEdges(0.0, kHorizonFadeEnd, e);
    return float2(clamp(envelope * lower * upper * stride * modulation * fade, 0.0, 1.0), h);
}

struct FragmentInput
{
    [[vk::location(0)]] float3 domeDir : V_DOMEDIR;
    float4 fragCoord : SV_Position;
};

[shader("fragment")]
float4 fragMain(FragmentInput input) : SV_Target0
{
    float3 dir = normalize(input.domeDir);
    float share = saturate(material.ambient.x);
    if (share <= 0.0 || dir.z <= 0.0)
        discard;
    float a = atan2(dir.x, dir.y);
    float e = asin(clamp(dir.z, -1.0, 1.0));
    float2 s = auroraAt(a, e, material.specular.x, material.specular.y);
    if (s.x <= 0.0)
        discard;
    // Green low, violet high.
    float high = smoothStepEdges(0.0, 0.45, s.y);
    float3 colour = lerp(float3(0.20, 1.0, 0.40), float3(0.60, 0.30, 1.0), high);
    float radiance = min(s.x * share * clamp(material.ambient.y, 0.0, 2.0) * kPeakRadiance, kHardCapRadiance);
    return float4(colour * radiance, 1.0);
}
