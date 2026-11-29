// The physical sky (task 0364d1), in Slang (decision 0009). A triangle over the whole screen that shows, for every pixel's
// view direction, the radiance the physical atmosphere's sky view table holds (files/shaders/comp/physicalatmosphere/
// physicalatmosphere.slang, Render::PhysicalAtmospherePass). It takes the place of the vanilla dome's gradient: the C++
// side puts it first among the sky layers, with depth off, and registers the path `sky/physicalsky` on
// Pipeline::Graphics::slangOnlyPaths (no GLSL pair), so it has the MATERIAL and DIFFUSE_MAP modes' set 2: the sky view
// as the texture at binding 0 and the material at binding 1.
//
// What the material carries (Pipeline::Data::Material, std140):
//   ambient   x the camera's radius from the planet's centre (km), y sin(sun elevation) (unused here), z the sky's
//             brightness (the sun illuminance in the scene's units), w the night weight (0 by day, 1 at night)
//   diffuse   xy the unit direction of the sun's horizontal part
//
// At night (a night weight above 0) the weather's own gradient (the sky and fog colours the scene block holds) is added
// beneath the stars and moons, since the physical sky is dark when the sun is far below the horizon. The sun's own disc
// is not drawn here (stage D2).
//
// The table lookup repeats Render::PhysicalAtmosphere::skyViewUv: change both together.
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

static const float BOTTOM_RADIUS = 6360.0;
static const float PI = 3.14159265358979;
static const int SKY_VIEW_WIDTH = 192;
static const int SKY_VIEW_HEIGHT = 108;
// Task 0428: the sky below the horizon (a pixel no geometry covers) reads the sky just above it, not the table's planet
// ground. C++ twin: Render::PhysicalAtmosphere::skyZenithCos.
static const float HORIZON_MARGIN = 0.003;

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
[[vk::binding(0, 2)]] Sampler2D skyView;
[[vk::binding(1, 2)]] ConstantBuffer<Material> material;

import lib.view.linear;
import lib.view.scene;

struct VertexOutput
{
    [[vk::location(0)]] float2 ndc : V_NDC;
    float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertMain(uint vertexIndex : SV_VulkanVertexID)
{
    VertexOutput output;
    float2 corner = float2(float((vertexIndex << 1) & 2), float(vertexIndex & 2));
    output.ndc = corner * 2.0 - 1.0;
    output.position = float4(output.ndc, 0.0, 1.0);
    return output;
}

float unitToTexel(float x, int size)
{
    return (x * float(size - 1) + 0.5) / float(size);
}

float2 skyViewUv(float r, float zenithCos, float azimuthCos)
{
    float phi = asin(clamp(BOTTOM_RADIUS / max(r, BOTTOM_RADIUS), 0.0, 1.0));
    float horizonAngle = PI - phi;
    float theta = acos(clamp(zenithCos, -1.0, 1.0));
    float v;
    if (theta <= horizonAngle)
    {
        float coord = horizonAngle > 0.0 ? theta / horizonAngle : 0.0;
        v = 0.5 * (1.0 - sqrt(max(1.0 - coord, 0.0)));
    }
    else
    {
        float coord = phi > 0.0 ? (theta - horizonAngle) / phi : 0.0;
        v = 0.5 + 0.5 * sqrt(clamp(coord, 0.0, 1.0));
    }
    float psi = acos(clamp(azimuthCos, -1.0, 1.0));
    float u = sqrt(psi / PI);
    return float2(unitToTexel(u, SKY_VIEW_WIDTH), unitToTexel(v, SKY_VIEW_HEIGHT));
}

struct FragmentInput
{
    [[vk::location(0)]] float2 ndc : V_NDC;
};

[shader("fragment")]
float4 fragMain(FragmentInput input) : SV_Target0
{
    float4 h = mul(scene.invProjection, float4(input.ndc, 0.5, 1.0));
    float3 viewDir = normalize(h.xyz / h.w);
    float3 d = normalize(mul((float3x3)scene.invView, viewDir));
    float2 horizontal = d.xy;
    float horizontalLength = length(horizontal);
    float cosAzimuth = horizontalLength > 1e-4 ? dot(horizontal / horizontalLength, material.diffuse.xy) : 1.0;
    float horizonSin = BOTTOM_RADIUS / max(material.ambient.x, BOTTOM_RADIUS);
    float horizonCos = -sqrt(max(1.0 - horizonSin * horizonSin, 0.0));
    float skyZenithCos = max(d.z, horizonCos + HORIZON_MARGIN);
    float2 uv = skyViewUv(material.ambient.x, skyZenithCos, cosAzimuth);
    float3 sky = max(skyView.SampleLevel(uv, 0.0).rgb, float3(0.0, 0.0, 0.0)) * material.ambient.z;
    float3 colour = sky;
    if (material.ambient.w > 0.0)
    {
        float3 horizon = toEncodedIfView(scene.fogColor.xyz);
        float3 top = toEncodedIfView(scene.skyColor.xyz);
        float3 gradient = toLinearIfView(lerp(horizon, top, smoothstep(0.0, 0.6, d.z)));
        colour += gradient * material.ambient.w;
    }
    return float4(colour, 1.0);
}
