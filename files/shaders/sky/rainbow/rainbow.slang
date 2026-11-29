// The rainbow (task 0094, stage W5 of the weather plan), in Slang: the primary and the faint secondary bow on a dome of
// its own, drawn like the aurora (after the moons and before the low cloud layers, so cloud hides it). No GLSL pair: the
// C++ side registers the path `sky/rainbow` on Pipeline::Graphics::slangOnlyPaths. Additive blend, no depth.
//
// The maths is Render::Rainbow (components/render/rainbowmath.hpp), whose constants repeat below (a test reads them back):
// change both together. A bow is a circle round the antisolar point; its radius is 42 degrees for red and 40.6 for
// violet (https://en.wikipedia.org/wiki/Rainbow). Nothing is animated: the share is eased on the CPU.
//
// Material (this layer has one of its own):
//   ambient.x     the share (0 to 1: wetness, rain gone, sun height and visibility, eased on the CPU)
//   ambient.y     `rainbow intensity` (0 to 2)
//   diffuse.xyz   the unit direction of the sun in the dome's frame (the antisolar point is its opposite)
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

static const float kPrimaryRedDeg = 42.0;
static const float kPrimaryVioletDeg = 40.6;
static const float kSecondaryRedDeg = 50.0;
static const float kSecondaryVioletDeg = 53.0;
static const float kDiscWidenDeg = 0.35;
static const float kSecondaryStrength = 0.3;
static const float kFeatherShare = 0.25;
static const float kPeakRadiance = 0.14;
static const float kHardCapRadiance = 0.28;
// Not in the C++ twin: the bow fades out over the lowest 2.3 degrees of the sky, so it does not end in a hard line at the
// horizon.
static const float kHorizonFade = 0.04;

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
    float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

// Render::Rainbow::profile
float profileOf(float t)
{
    if (t <= 0.0 || t >= 1.0)
        return 0.0;
    return smoothStepEdges(0.0, kFeatherShare, t) * (1.0 - smoothStepEdges(1.0 - kFeatherShare, 1.0, t));
}

// Render::Rainbow::spectrum: u 0 violet, 1 red.
float3 spectrum(float u)
{
    const float3 stops[5] = { float3(0.55, 0.15, 1.00), float3(0.10, 0.35, 1.00), float3(0.20, 1.00, 0.30),
        float3(1.00, 0.90, 0.10), float3(1.00, 0.15, 0.10) };
    float x = saturate(u) * 4.0;
    int i = min(int(x), 3);
    return lerp(stops[i], stops[i + 1], x - float(i));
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
    float3 sunDir = normalize(material.diffuse.xyz);
    float angle = degrees(acos(clamp(dot(-sunDir, dir), -1.0, 1.0)));
    // Render::Rainbow::primaryT / secondaryT
    float pInner = kPrimaryVioletDeg - kDiscWidenDeg;
    float pOuter = kPrimaryRedDeg + kDiscWidenDeg;
    float pt = (angle - pInner) / (pOuter - pInner);
    float sInner = kSecondaryRedDeg - kDiscWidenDeg;
    float sOuter = kSecondaryVioletDeg + kDiscWidenDeg;
    float st = (angle - sInner) / (sOuter - sInner);
    float p = profileOf(pt);
    float s = kSecondaryStrength * profileOf(st);
    if (p <= 0.0 && s <= 0.0)
        discard;
    float scale = share * clamp(material.ambient.y, 0.0, 2.0) * kPeakRadiance * smoothStepEdges(0.0, kHorizonFade, dir.z);
    float3 colour = (spectrum(pt) * p + spectrum(1.0 - st) * s) * scale;
    return float4(min(colour, float3(kHardCapRadiance, kHardCapRadiance, kHardCapRadiance)), 1.0);
}
