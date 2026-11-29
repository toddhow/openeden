// OpenEden (task 0404, stage 1 of the unified composition, D3 of the Community Shaders parity plan): the physical
// atmosphere's haze applied in the forward shaders. The aerial perspective volume of task 0364d1 (a 64 x 64 x 32 grid
// of light scattered in front of a surface and the share of the surface's light that gets through, one slice per
// logarithmic step of distance from 20 m to 200 km) is bound to the view set (binding VIEW_AERIAL_BINDING) and read here at
// the fragment's own screen position and distance, with the arithmetic of `applyMain` in
// comp/physicalatmosphere/physicalatmosphere.slang. C++ twin: Render::PhysicalAtmosphere::compose
// (components/render/physicalatmospheremath.hpp); change all three together.
//
// The block (Render::PhysicalAtmospherePass, forward parameters):
//   a: x km per game unit, y 1 when the composition is active (an exterior above water with `atmosphere composition =
//      forward`, else 0 and every function here returns its input), z the sun's illuminance scale, w the night weight;
//   night: rgb the weather's night colour (linear); w and `reserved` are unused.
#ifndef LIB_VIEW_AERIAL_SLANG
#define LIB_VIEW_AERIAL_SLANG

#include "lib/sets.slang"
#include "lib/view/bindings.slang"

import lib.view.fogsettings;
import lib.view.linear;
import lib.view.scene;

static const int AERIAL_SLICES = 32;
static const float AERIAL_NEAR_KM = 0.02;
static const float AERIAL_FAR_KM = 200.0;

struct AerialParams
{
    float4 a;
    float4 night;
    float4 reserved;
};
[[vk::binding(VIEW_AERIAL_PARAMS_BINDING, VIEW_SET)]] ConstantBuffer<AerialParams> aerialParams;
[[vk::binding(VIEW_AERIAL_BINDING, VIEW_SET)]] Sampler3D aerialVolume;

// Branches on the specialization constant itself (never an expression over it: apps/openmw/mwrender/CLAUDE.md).
bool composeActive()
{
    if (cAtmosphereComposition)
        return aerialParams.a.y > 0.5 && linearView();
    return false;
}

float aerialSliceCoordinate(float distanceKm)
{
    return float(AERIAL_SLICES - 1) * log(max(distanceKm, 1e-9) / AERIAL_NEAR_KM) / log(AERIAL_FAR_KM / AERIAL_NEAR_KM);
}

// The debug view of the distance: the slice number over the last slice, blue near, green in the middle, red far.
// C++ twin: Render::PhysicalAtmosphere::debugDepthColour.
float3 aerialDebugDepthColour(float coordinate)
{
    float t = saturate(coordinate / float(AERIAL_SLICES - 1));
    return float3(t, 1.0 - abs(2.0 * t - 1.0), 1.0 - t);
}

// The haze of the air in front of a surface at `viewPos` (view space), over `src` (linear HDR): the surface's light
// times the air's transmittance plus the light the air scattered toward the eye.
float3 composeAtmosphere(float3 src, float3 viewPos, float2 fragCoord)
{
    float distanceKm = length(viewPos) * aerialParams.a.x;
    float coordinate = clamp(aerialSliceCoordinate(distanceKm), 0.0, float(AERIAL_SLICES - 1));
    if (cAtmosphereDebugDepth)
        return aerialDebugDepthColour(coordinate);
    float2 uv = fragCoord / scene.resolution;
    float4 v = aerialVolume.SampleLevel(float3(uv, (coordinate + 0.5) / float(AERIAL_SLICES)), 0.0);
    // Nearer than the first slice: fade in from nothing.
    v = lerp(float4(0.0, 0.0, 0.0, 1.0), v, saturate(distanceKm / AERIAL_NEAR_KM));
    float3 scattered = v.rgb * aerialParams.a.z + aerialParams.night.rgb * (1.0 - v.a) * aerialParams.a.w;
    return src * v.a + scattered;
}

// Task 0404 stage 3: with `atmosphere composition = post` the haze is applied after the scene, so what the scene's own
// shaders copy (the water's reflection copy) or subtract from it (the screen-space reflections' environment term) is
// unhazed. The volume is bound under `post` too (reserved.x = 1), and these two take the haze themselves. Both return
// their input when the composition is `forward` (the scene is hazed already) or the atmosphere is off.
bool reflectionHazeActive()
{
    if (cAtmosphereComposition)
        return false;
    return aerialParams.reserved.x > 0.5 && linearView();
}

float4 aerialVolumeAt(float3 viewPos, float2 fragCoord)
{
    float distanceKm = length(viewPos) * aerialParams.a.x;
    float coordinate = clamp(aerialSliceCoordinate(distanceKm), 0.0, float(AERIAL_SLICES - 1));
    float2 uv = fragCoord / scene.resolution;
    float4 v = aerialVolume.SampleLevel(float3(uv, (coordinate + 0.5) / float(AERIAL_SLICES)), 0.0);
    return lerp(float4(0.0, 0.0, 0.0, 1.0), v, saturate(distanceKm / AERIAL_NEAR_KM));
}

static const float kUnhazeMinTransmittance = 0.02;

// A colour taken from the unhazed scene at `viewPos`, hazed as the apply pass will haze that pixel.
float3 hazeSceneColour(float3 src, float3 viewPos, float2 fragCoord)
{
    if (!reflectionHazeActive())
        return src;
    float4 v = aerialVolumeAt(viewPos, fragCoord);
    return src * v.a + v.rgb * aerialParams.a.z + aerialParams.night.rgb * (1.0 - v.a) * aerialParams.a.w;
}

// Task 0404 stage 5a: a colour read back from the scene copy under `forward` is already hazed at its own fragment (the
// composition ran in the terrain or object shader). The water that shows it through its surface hazes the whole result
// at the SURFACE's distance, which is the only air the light crosses on its way to the eye, so the bed's own haze would
// count the air in front of the surface twice. This takes the bed's haze out again: hazed = c * T + S, so c = (hazed - S)
// / T, with T and S from the volume at the bed's fragment. Returns its input when the composition is not `forward`.
float3 unhazeSceneColour(float3 hazed, float3 viewPos, float2 fragCoord)
{
    if (!composeActive())
        return hazed;
    float4 v = aerialVolumeAt(viewPos, fragCoord);
    float3 scattered = v.rgb * aerialParams.a.z + aerialParams.night.rgb * (1.0 - v.a) * aerialParams.a.w;
    return max(hazed - scattered, float3(0.0)) / max(v.a, kUnhazeMinTransmittance);
}

// The share of a surface's colour that the apply pass will keep (the air's transmittance): 1 when it is not coming.
float aerialKeepAfterScene(float3 viewPos, float2 fragCoord)
{
    if (!reflectionHazeActive())
        return 1.0;
    return aerialVolumeAt(viewPos, fragCoord).a;
}

// Task 0404 stage 4: the sky layers (the cloud dome, the cirrus, the volumetric clouds' far fade) take their colour from
// the physical sky instead of the weather's fog colour, so a cloud and the sky next to it do not differ in hue at dawn
// and dusk. The sky radiance in a direction is the aerial volume's LAST slice at that direction's screen position: the
// ray has crossed the whole atmosphere by 200 km (zenith) or reached the horizon haze. reserved.y is 1 when the volume is
// live (under `post` and `forward` alike) and 0 with OPENEDEN_NO_SKY_LAYER_COLOUR. C++ twin:
// Render::PhysicalAtmosphere::skyLayerTint (components/render/physicalatmospheremath.hpp); change both together.
static const float kSkyLayerChromaShare = 0.6;
static const float kSkyLayerLumaGain = 2.0;
static const float kSkyLayerMaxChroma = 3.0;
// The sky's hue is taken only while the sun is low (sine of its elevation under the second number; full under the first),
// because by day a cloud or cirrus is white against a blue sky and must stay brighter and whiter than it.
static const float kSkyLayerSunLow = 0.15;
static const float kSkyLayerSunHigh = 0.45;

bool skyLayerActive()
{
    return aerialParams.reserved.y > 0.5 && scene.fogColor.w > 1.5;
}

// The light the sky has in the direction seen at screen position `uv` (0 to 1), in the scene's linear units.
float3 aerialSkyRadiance(float2 uv)
{
    float4 v = aerialVolume.SampleLevel(float3(uv, (float(AERIAL_SLICES) - 0.5) / float(AERIAL_SLICES)), 0.0);
    return max(v.rgb * aerialParams.a.z + aerialParams.night.rgb * (1.0 - v.a) * aerialParams.a.w, float3(0.0));
}

// `layerTint` is the layer's linear colour as it was (the fog colour plus a little, times the weather's tint); the result
// has the sky's hue (blended with white) and a brightness that follows the sky at low light but never passes the old one;
// all of it only while the sun is low (kSkyLayerSunLow, kSkyLayerSunHigh), fading to the old tint by day.
float3 skyLayerTint(float3 layerTint, float2 uv)
{
    if (!skyLayerActive())
        return layerTint;
    float sunUp = mul((float3x3)scene.invView, normalize(scene.lightViewPos.xyz)).z;
    float weight = 1.0 - smoothstep(kSkyLayerSunLow, kSkyLayerSunHigh, sunUp);
    if (weight <= 0.0)
        return layerTint;
    float3 sky = aerialSkyRadiance(uv);
    float skyLuma = dot(sky, float3(0.2126, 0.7152, 0.0722));
    float oldLuma = dot(layerTint, float3(0.2126, 0.7152, 0.0722));
    float3 chroma = min(sky / max(skyLuma, 1e-5), float3(kSkyLayerMaxChroma));
    chroma = lerp(float3(1.0), chroma, kSkyLayerChromaShare);
    return lerp(layerTint, chroma * min(oldLuma, skyLuma * kSkyLayerLumaGain), weight);
}

// Task 0419 (stage a2): the air between the eye and a cloud. The volume at a distance in km (not a view position) and
// the light that air scattered toward the eye over a cloud pixel (the apply pass's own arithmetic; C++ twin
// Render::PhysicalAtmosphere::compose with the surface's colour 0). `v.a` is the share of the cloud's light that gets
// through the air.
float4 aerialVolumeAtKm(float distanceKm, float2 uv)
{
    float coordinate = clamp(aerialSliceCoordinate(distanceKm), 0.0, float(AERIAL_SLICES - 1));
    float4 v = aerialVolume.SampleLevel(float3(uv, (coordinate + 0.5) / float(AERIAL_SLICES)), 0.0);
    return lerp(float4(0.0, 0.0, 0.0, 1.0), v, saturate(distanceKm / AERIAL_NEAR_KM));
}

float3 aerialInscatter(float4 v)
{
    return max(v.rgb * aerialParams.a.z + aerialParams.night.rgb * (1.0 - v.a) * aerialParams.a.w, float3(0.0));
}

float aerialKmPerUnit()
{
    return aerialParams.a.x;
}

#endif
