// The terrain's fragment stage, in Slang (task 0072, terrain family): the twin of terrain/main.frag. It must declare
// what the GLSL declares with the same defines (checked by SlangPermutations); the define sets with a file are listed
// in terrain/main.frag.sets (a part of those the settings can make, which the GLSL draws). The statements follow the
// GLSL one for one and its comments give the reasons; change both together. GLSL's mat3(a, b, c) takes columns and
// float3x3(a, b, c) rows, so the tangent frame is transposed; mat3(m) of a mat4 is (float3x3)m; texelFetch is Load,
// textureSize GetDimensions, dFdx ddx, mix lerp.
import glsl;

static const int colorMode = 2;

#include "lib/sets.slang"
#ifdef MODE_CONSTANTS
// Task 0363 (stage c): the constants permutation. Every define the terrain's settings can make but the interface does
// not depend on is declared as a specialization constant (lib/modeconstants.slang, Pipeline::terrainConstants): the
// features are compiled in and each use branches on its constant alone. The names below are defined only so that this
// file's own #ifdefs and the textual includes (wetness, cover, skyvis, ambient cube, puddle map) take their "on" path;
// the modules (shadow, pixellighting, pbrlighting, parallax) read MODE_CONSTANTS themselves. TERRAIN_MAPS, TERRAIN_PBR,
// PARALLAX_POM and the G-buffer defines stay defines: they change the bindings and the outputs.
import lib.modeconstants;
#define GI_SKY
#define AMBIENT_CUBE
#define WETNESS
#define WETNESS_PUDDLES
#define COVER
#define AO_TERRAIN
#ifdef TERRAIN_MAPS
#define POINT_SHADOW
#endif
// IF_BEGIN(c) ... IF_END is "if (c) { ... }" in the constants form and nothing in the define form (so that the
// define form's SPIR-V stays byte for byte what it was).
#define IF_BEGIN(c) if (c) {
#define IF_END }
#else
#define IF_BEGIN(c)
#define IF_END
#endif
import lib.view.scene;
import lib.view.linear;
import lib.view.fog;
import lib.view.shadow;
import lib.light.directional;
#include "lib/material/terms.slang"
#ifdef GI_SKY
#include "lib/view/skyvis.slang"
#endif
#ifdef AMBIENT_CUBE
#include "lib/view/ambientcube.slang"
#endif
#if defined(WETNESS) || defined(TERRAIN_PBR)
import lib.material.pbr;
#endif
#ifdef WETNESS
#include "lib/material/wetness.slang"
#ifdef WETNESS_PUDDLES
// Task 0095: puddles from the baked puddle map (the terrain only; objects keep the noise puddles).
#include "lib/material/puddlemap.slang"
#endif
#endif
#ifdef COVER
#include "lib/material/cover.slang"
#endif
#include "terrain/bindings.slang"
import terrain.data;
import terrain.inout;
import lib.view.dither;

// Task 0087: the batch's uniform, as terrain.vert.slang declares it; the fragment stage reads only the fade.
[[vk::binding(BATCH_DATA_BINDING, TEXTURE_SET)]] ConstantBuffer<Data> data;

[[vk::binding(BLENDMAP_BINDING, TEXTURE_SET)]] Sampler2D blendMap;

[[vk::binding(LAYER_BINDING, TEXTURE_SET)]] Sampler2DArray diffuseMap;

[[vk::binding(COLORMAP_BINDING, TEXTURE_SET)]] Sampler2D colorMap;

#ifdef TERRAIN_MAPS
// Terrain normal and specular maps (task 0012, V4i): each layer's flags hold its normal map's index in normalLayers
// (0xffff for none), then parallax (bit 16) and specular (bit 17).
[[vk::binding(NORMAL_LAYER_BINDING, TEXTURE_SET)]] Sampler2DArray normalLayers;
[[vk::binding(LAYER_FLAGS_BINDING, TEXTURE_SET)]] StructuredBuffer<uint> layerFlags;
static const uint NO_NORMAL_MAP = 0xffffu;
static const uint PARALLAX_FLAG = 1u << 16;
static const uint SPECULAR_FLAG = 1u << 17;
import lib.view.screencoord;
#ifdef POINT_SHADOW
import lib.light.pointshadow;
#endif
import lib.light.pixellighting;
#ifdef PARALLAX_POM
// Task 0045: the layers' `_p` height files and per layer its array index (x) and depth (y); pomLayer is the array
// layer the height function reads.
[[vk::binding(HEIGHT_LAYER_BINDING, TEXTURE_SET)]] Sampler2DArray heightLayers;
[[vk::binding(LAYER_HEIGHTS_BINDING, TEXTURE_SET)]] StructuredBuffer<float4> layerHeights;
static float pomLayer = 0.0;
float pomHeight(float2 uv, float lod)
{
    return heightLayers.SampleLevel(float3(uv, pomLayer), lod).r;
}
float2 pomTextureSize()
{
    uint width, height, elements, levels;
    heightLayers.GetDimensions(0, width, height, elements, levels);
    return float2(int2(int(width), int(height)));
}
#endif
#include "lib/material/parallax.slang"
#ifdef TERRAIN_PBR
// Task 0044: bit 18 (the `_rmaos` layout) and bits 20 to 31 (the material map's index, 0xfff for none) of the flags;
// the maps; per layer a roughness scale and a reflectance.
static const uint RMAOS_FLAG = 1u << 18;
static const uint MATERIAL_SHIFT = 20u;
static const uint NO_MATERIAL_MAP = 0xfffu;
[[vk::binding(MATERIAL_LAYER_BINDING, TEXTURE_SET)]] Sampler2DArray materialLayers;
[[vk::binding(LAYER_SCALES_BINDING, TEXTURE_SET)]] StructuredBuffer<float4> layerScales;
import lib.light.pbrlighting;
#endif
#endif

struct FragmentInput
{
    TerrainInout io;
    float4 fragCoord : SV_Position;
};

struct FragmentOutput
{
    float4 color : SV_Target0;
#ifdef GBUFFER
    float4 normal : SV_Target1;
    float linearDepth : SV_Target2;
    float2 motion : SV_Target3;
#ifdef GBUFFER_MATERIAL
    float4 materialValues : SV_Target4;
#endif
#ifdef GBUFFER_AMBIENT
    float4 ambientPart : SV_Target5;
#endif
#ifdef GBUFFER_REFLECT
    float4 reflectPart : SV_Target6;
#endif
#ifdef GBUFFER_SUN
    // Task 0416: the sun's own part of the colour (contact shadows); the last output, after the reflection one.
#ifdef GBUFFER_REFLECT
    float4 sunPart : SV_Target7;
#else
    float4 sunPart : SV_Target6;
#endif
#endif
#endif
};

// OpenEden (task 0394, stage C4 of the Community Shaders parity plan; ideas only): terrain variation. The ground layers
// repeat every few hundred units, which shows as a pattern from a distance. Where cTerrainVariation (the strength, 0 =
// off; settings value 1112, Resource::settingsConstantTable) is above 0, the diffuse of each layer is also read at a
// rotated, shifted copy of its coordinates and the two are mixed by a smooth noise of the world position, so the same
// texels never line up in a regular grid. The derivatives are rotated with the coordinates, so the mip level and the
// sharpness are the same and there is no seam where the mix changes. The normal and material maps are not varied.
[vk::constant_id(1112)] const float cTerrainVariation = 0.0;

static const float variationCos = 0.5403023; // a rotation of 1 radian
static const float variationSin = 0.8414710;

float variationHash(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float variationNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(variationHash(i), variationHash(i + float2(1, 0)), f.x),
        lerp(variationHash(i + float2(0, 1)), variationHash(i + float2(1, 1)), f.x), f.y);
}

// The weight of the rotated copy at a world position, 0 to cTerrainVariation.
float terrainVariationWeight(float2 worldXY)
{
    float n = variationNoise(worldXY / 1700.0) * 0.65 + variationNoise(worldXY / 610.0 + 17.0) * 0.35;
    return smoothstep(0.38, 0.62, n) * cTerrainVariation;
}

// OpenEden (task 0450, option 1 of task 0437): the far detail layer. A baked LOD tile draws one ground picture (128 texels
// a side, 64 to 512 units a texel) whose colour holds only what the 128 unit splat weights and vertex colours hold, so at
// distance it is soft blotches. Where cTerrainFarDetail (the amplitude, 0 = off; settings value 1119) is above 0 and the
// batch is a baked LOD tile's (the builder of the tiles writes 1 into the uniform's pad0; a live chunk keeps 0), the
// colour is multiplied by a noise of the world
// position: three wavelengths (so the pattern does not repeat visibly), each faded out where it is finer than a few
// pixels (no shimmer), all faded in with the distance from farDetailNear to farDetailFar (no tone step at the hand-over
// to the live terrain; the live range is a few thousand units). The noise has a mean of 0, so the tile's mean colour is
// kept. Invented detail, not the real ground texture.
[vk::constant_id(1119)] const float cTerrainFarDetail = 0.0;
static const float farDetailNear = 6000.0;
static const float farDetailFar = 16000.0;

float farDetailFactor(float3 worldPos, float viewDistance)
{
    float2 p = worldPos.xy;
    // World units a pixel covers along the ground; a wavelength under 1.5 pixels is gone and over 4 pixels is whole.
    float pixel = max(length(ddx(p)), length(ddy(p)));
    // Four wavelengths, each weighted by how well it resolves (a pixel footprint above a quarter of it fades it out) and
    // the sum is renormalised by the weights, so the contrast stays the same whichever octaves a distance leaves: the
    // far ground keeps its pattern in the coarser ones, the middle ground the finer ones.
    float sum = 0.0;
    float energy = 0.05;
    const float lengths[4] = { 80.0, 230.0, 650.0, 1800.0 };
    for (int k = 0; k < 4; ++k)
    {
        float w = smoothstep(1.5 * pixel, 4.0 * pixel, lengths[k]);
        sum += w * (variationNoise(p / lengths[k] + float(k) * 13.7 + 3.1) * 2.0 - 1.0);
        energy += w * w;
    }
    float n = clamp(sum * 1.4 / sqrt(energy), -1.0, 1.0);
    return 1.0 + cTerrainFarDetail * n * smoothstep(farDetailNear, farDetailFar, viewDistance);
}

float4 terrainDiffuse(float2 uv, float layer, float2 dx, float2 dy, float weight)
{
    float4 a = diffuseMap.SampleGrad(float3(uv, layer), dx, dy);
    if (weight > 0.0)
    {
        float2x2 r = float2x2(variationCos, -variationSin, variationSin, variationCos);
        float4 b = diffuseMap.SampleGrad(float3(mul(r, uv) + float2(0.37, 0.71), layer), mul(r, dx), mul(r, dy));
        a = lerp(a, b, weight);
    }
    return a;
}


[shader("fragment")]
FragmentOutput fragMain(FragmentInput input)
{
    FragmentOutput output;
    uint blendWidth, blendHeight;
    blendMap.GetDimensions(blendWidth, blendHeight);
    float blendTexSize = float(int(blendWidth));
    float4 blendCoeffs;
    int4 textures;
    if (blendHeight > blendWidth)
    {
        // Task 0149: a splat blend map, see terrain/main.frag.
        int splatK = int(blendHeight) - int(blendWidth);
        int splatS = int(blendWidth) / splatK;
        float2 slotPos = clamp(input.io.texCoord, float2(0.0), float2(1.0)) * float(splatK);
        int2 slot = min(int2(slotPos), int2(splatK - 1, splatK - 1));
        float2 vertexPos = (slotPos - float2(slot)) * float(splatS - 1);
        // Bilinear by hand, as in the GLSL.
        int2 vertex0 = min(int2(vertexPos), int2(splatS - 1, splatS - 1));
        int2 vertex1 = min(vertex0 + 1, int2(splatS - 1, splatS - 1));
        float2 vertexFrac = vertexPos - float2(vertex0);
        int2 slotOrigin = slot * splatS;
        blendCoeffs = lerp(
            lerp(blendMap.Load(int3(slotOrigin + vertex0, 0)), blendMap.Load(int3(slotOrigin + int2(vertex1.x, vertex0.y), 0)), vertexFrac.x),
            lerp(blendMap.Load(int3(slotOrigin + int2(vertex0.x, vertex1.y), 0)), blendMap.Load(int3(slotOrigin + vertex1, 0)), vertexFrac.x),
            vertexFrac.y);
        textures = int4(blendMap.Load(int3(slot.x, int(blendWidth) + slot.y, 0)) * 255.0 + 0.5);
        blendTexSize = float(splatS - 1) * float(splatK) * 0.5;
    }
    else
    {
        float2 blendCoord = input.io.texCoord * blendTexSize;
        int2 blendTexel = int2(blendCoord);
        float2 blendPos = blendCoord - float2(blendTexel);
        blendPos = clamp((blendPos - 0.5) * 2 + 0.5, 0.0, 1.0);
        blendCoeffs = float4(blendPos, 1 - blendPos);
        blendCoeffs = blendCoeffs.zxzx * blendCoeffs.wwyy;
        textures = int4(blendMap.Load(int3(blendTexel, 0)) * 255);
    }
    float2 diffuseTexCoord = input.io.texCoord * blendTexSize;
    float variationW = 0.0;
    if (cTerrainVariation > 0.0)
        variationW = terrainVariationWeight(mul(scene.invView, float4(input.io.viewPos, 1.0)).xy);

    float4 outColor = float4(0, 0, 0, 1);
#ifdef COVER
#ifdef MODE_CONSTANTS
    CoverSurface coverS;
    coverS.mask = 0.0;
    coverS.kind = 0;
    coverS.amount = 0.0;
    coverS.upwardness = 0.0;
    coverS.exposure = 1.0;
    IF_BEGIN(cCover)
    coverS = coverSurfaceAt(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
        mul((float3x3)scene.invView, normalize(input.io.viewNormal)));
    IF_END
#else
    CoverSurface coverS = coverSurfaceAt(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
        mul((float3x3)scene.invView, normalize(input.io.viewNormal)));
#endif
#endif
#ifdef TERRAIN_MAPS
    float3x3 normalToView = transpose(float3x3(input.io.viewTangent, input.io.viewBinormal, input.io.viewNormal));
    float3 eyeDir = mul(transpose(normalToView), normalize(-input.io.viewPos));
    float3 blendedNormal = float3(0);
    float specularStrength = 0.0;
#ifdef PARALLAX_POM
    float2 pomDx = ddx(diffuseTexCoord);
    float2 pomDy = ddy(diffuseTexCoord);
    float2 pomShift = float2(0.0);
    bool pomActive = false;
    {
        int first = -1;
        int second = -1;
        for (int i = 0; i < 4; ++i)
        {
            if (layerHeights[textures[i]].x < 0.0)
                continue;
            if (first < 0 || blendCoeffs[i] > blendCoeffs[first])
            {
                second = first;
                first = i;
            }
            else if (second < 0 || blendCoeffs[i] > blendCoeffs[second])
                second = i;
        }
        float up = mul((float3x3)scene.invView, normalize(input.io.viewNormal)).z;
        float pomFade = pomDistanceFade(length(input.io.viewPos)) * pomSlopeFade(up);
        float worldPerUv = pomWorldPerUvPlanar(mul((float3x3)scene.invView, input.io.viewPos), pomDx, pomDy);
        if (first >= 0 && pomFade > 0.0)
        {
            float weightSecond = second >= 0 ? blendCoeffs[second] : 0.0;
            float weightFirst = blendCoeffs[first];
            float mixSecond = weightSecond / max(weightFirst + weightSecond, 1e-4);
            float4 heightInfo = layerHeights[textures[first]];
            pomLayer = heightInfo.x;
            pomShift = pomOffset(diffuseTexCoord, eyeDir, pomUvDepth(heightInfo.y, worldPerUv) * pomFade,
                1.0 - heightLayers.SampleLevel(float3(0.5, 0.5, pomLayer), 16.0).r, pomDx, pomDy);
            if (mixSecond > 0.02)
            {
                heightInfo = layerHeights[textures[second]];
                pomLayer = heightInfo.x;
                float2 shiftSecond = pomOffset(diffuseTexCoord, eyeDir,
                    pomUvDepth(heightInfo.y, worldPerUv) * pomFade,
                    1.0 - heightLayers.SampleLevel(float3(0.5, 0.5, pomLayer), 16.0).r, pomDx, pomDy);
                pomShift = lerp(pomShift, shiftSecond, mixSecond);
            }
            pomActive = true;
        }
    }
#endif
#ifdef TERRAIN_PBR
    PbrSurface terrainS;
    terrainS.roughness = 0.0;
    terrainS.metalness = 0.0;
    terrainS.reflectance = 0.0;
    terrainS.occlusion = 0.0;
    terrainS.subsurface = 0.0;
#endif
    // Gradients taken once in uniform control flow, so that a layer of no weight can be skipped: most pixels have one
    // or two layers. A layer moved by parallax keeps the base coordinate's gradients (its own mip level differs
    // slightly); without parallax the result is the same as sampling every layer.
    const float2 layerDdx = ddx(diffuseTexCoord);
    const float2 layerDdy = ddy(diffuseTexCoord);
    for (int i = 0; i < 4; ++i)
    {
        if (!(blendCoeffs[i] > 0.0))
            continue;
        uint flags = layerFlags[textures[i]];
        uint normalIndex = flags & NO_NORMAL_MAP;
        bool hasNormalMap = normalIndex != NO_NORMAL_MAP;
        float4 baseNormalTex = normalLayers.SampleGrad(float3(diffuseTexCoord, float(normalIndex)), layerDdx, layerDdy);
        float height = baseNormalTex.a;
        float2 parallaxOffset = getParallaxOffset(eyeDir, height);
        float2 layerCoord
            = diffuseTexCoord + ((hasNormalMap && (flags & PARALLAX_FLAG) != 0u) ? parallaxOffset : float2(0.0));
#ifdef PARALLAX_POM
        if (pomActive && layerHeights[textures[i]].x >= 0.0)
            layerCoord = diffuseTexCoord + pomShift;
#endif
        float4 diffuseTex = terrainDiffuse(layerCoord, float(textures[i]), layerDdx, layerDdy, variationW);
        outColor.xyz += diffuseTex.xyz * blendCoeffs[i];
        specularStrength += ((flags & SPECULAR_FLAG) != 0u ? diffuseTex.a : 0.0) * blendCoeffs[i];
        // The base coordinate's sample already holds the normal when the layer is not moved
        float4 normalTex = baseNormalTex;
        if (any(layerCoord != diffuseTexCoord))
            normalTex = normalLayers.SampleGrad(float3(layerCoord, float(normalIndex)), layerDdx, layerDdy);
        float3 mapNormal = normalTex.xyz * 2.0 - 1.0;
        blendedNormal += (hasNormalMap ? mapNormal : float3(0.0, 0.0, 1.0)) * blendCoeffs[i];
#ifdef TERRAIN_PBR
        uint materialIndex = (flags >> MATERIAL_SHIFT) & NO_MATERIAL_MAP;
        float4 layerMap = materialLayers.SampleGrad(float3(layerCoord, float(materialIndex)), layerDdx, layerDdy);
        float4 layerScale = layerScales[textures[i]];
        PbrSurface layerS;
        layerS.roughness = 0.95;
        layerS.metalness = 0.0;
        layerS.reflectance = layerScale.y >= 0.0 ? layerScale.y : pbrDefaultReflectance;
        layerS.occlusion = 1.0;
        layerS.subsurface = 0.0;
        if (materialIndex != NO_MATERIAL_MAP)
            layerS = pbrSurfaceFromMap(layerS, (flags & RMAOS_FLAG) != 0u, layerMap, layerScale.x);
        terrainS.roughness += layerS.roughness * blendCoeffs[i];
        terrainS.metalness += layerS.metalness * blendCoeffs[i];
        terrainS.reflectance += layerS.reflectance * blendCoeffs[i];
        terrainS.occlusion += layerS.occlusion * blendCoeffs[i];
#endif
    }
#if defined(COVER) && defined(TERRAIN_PBR)
    IF_BEGIN(cCover)
    terrainS.roughness = lerp(terrainS.roughness, coverRoughnessOf(coverS.kind), coverS.mask);
    terrainS.metalness *= 1.0 - coverS.mask;
    IF_END
#endif
    float3 viewNormal = normalize(mul(normalToView, blendedNormal));
    // The shadow bias keeps the geometry normal, as OpenMW's shadows did.
    float sunShadow = shadow(input.io.viewPos, input.io.viewNormal);
#ifdef POINT_SHADOW
    IF_BEGIN(cPointShadow)
    pointShadowNormal = normalize(input.io.viewNormal);
    IF_END
#endif
    // terrain.frag's specular: shininess 128 and the layer's diffuse alpha as a grey specular colour.
    const float shininess = 128.0;
    float3 pointDiffuse, pointSpecular;
#ifdef TERRAIN_PBR
    float3 pbrBase = toLinearIfView(outColor.xyz);
    float3 pbrF0 = pbrSpecularF0(pbrBase, terrainS.metalness, terrainS.reflectance);
    pbrPointLights(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos,
        terrainS.roughness, pbrF0, pointDiffuse, pointSpecular);
    float3 diffuse = pointDiffuse + directionalDiffuse(viewNormal) * sunShadow;
    float3 specularLight = pointSpecular
        + scene.lightSpecular.xyz
            * pbrSpecularLobe(
                viewNormal, normalize(input.io.viewPos), scene.lightViewPos.xyz, terrainS.roughness, pbrF0)
            * sunShadow;
#else
    pointLightsPerPixel(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos,
        shininess, pointDiffuse, pointSpecular);
    float3 diffuse = pointDiffuse + directionalDiffuse(viewNormal) * sunShadow;
    float3 specularLight = pointSpecular
        + scene.lightSpecular.xyz
            * specularIntensity(viewNormal, normalize(input.io.viewPos), shininess, scene.lightViewPos.xyz)
            * sunShadow;
#endif
#else
    // Task 0396: a layer of no weight is skipped (most pixels hold one or two of the four), so its gradients are taken
    // once, in uniform control flow, before the loop. A skipped layer added texel * 0 = 0 (the texels are normalised
    // 8 bit or block compressed values, so neither NaN nor infinity), so the sum is unchanged. With the variation off
    // terrainDiffuse is one SampleGrad. The gradients are the coarse ones: they
    // give the same pixels as the implicit sample this replaced (the fine ones moved a few pixels in a frame).
    const float2 plainDdx = ddx_coarse(diffuseTexCoord);
    const float2 plainDdy = ddy_coarse(diffuseTexCoord);
    for (int i = 0; i < 4; ++i)
    {
        if (!(blendCoeffs[i] > 0.0))
            continue;
        outColor.xyz += terrainDiffuse(diffuseTexCoord, float(textures[i]), plainDdx, plainDdy, variationW).xyz
            * blendCoeffs[i];
    }

    float sunShadow = shadow(input.io.viewPos, input.io.viewNormal);
    float3 diffuse = input.io.pointLightDiffuse + directionalDiffuse(normalize(input.io.viewNormal)) * sunShadow;
#endif

    // The layers are blended on encoded values and converted once (task 0025).
    outColor.xyz = toLinearIfView(outColor.xyz);
    if (cTerrainFarDetail > 0.0 && data.batch.pad0 > 0.5)
        outColor.xyz *= farDetailFactor(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz, length(input.io.viewPos));
#ifdef COVER
    IF_BEGIN(cCover)
    outColor.xyz = lerp(outColor.xyz, coverColourOf(coverS.kind), coverS.mask);
    IF_END
#endif
#ifdef WETNESS
#ifdef TERRAIN_PBR
    float wetTerrainRoughness = terrainS.roughness;
#else
    const float wetTerrainRoughness = 0.95;
#endif
    float3 wetWorldPos = mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz;
#ifdef MODE_CONSTANTS
    WetSurface wetS;
    wetS.wet = 0.0;
    wetS.exposure = 1.0;
    wetS.puddle = 0.0;
    float wetPuddleDark = wetPuddleDarkening;
    float wetRippleGate = 1.0;
    PuddleShade wetPm = {};
    IF_BEGIN(cWetness)
    wetS = wetSurfaceAt(wetWorldPos, mul((float3x3)scene.invView, normalize(input.io.viewNormal)));
    IF_BEGIN(cWetnessPuddles)
    wetPm = puddleShadeAt(
        wetWorldPos, wetS.wet, mul((float3x3)scene.invView, normalize(input.io.viewNormal)).z, false);
    if (wetPm.covered)
    {
        wetS.puddle = wetS.wet > 0.0 ? wetPm.coverage : 0.0;
        wetPuddleDark = wetPuddleDarkening * puddleDepthTint(wetPm.depth);
        wetRippleGate = wetPm.rippleGate;
    }
    IF_END
    if (wetS.wet > 0.0)
        outColor.xyz *= wetDarkening(wetS.wet, wetTerrainRoughness) * lerp(1.0, wetPuddleDark, wetS.puddle);
    IF_END
#else
    WetSurface wetS = wetSurfaceAt(wetWorldPos, mul((float3x3)scene.invView, normalize(input.io.viewNormal)));
    float wetPuddleDark = wetPuddleDarkening;
    float wetRippleGate = 1.0;
#ifdef WETNESS_PUDDLES
    PuddleShade wetPm = puddleShadeAt(
        wetWorldPos, wetS.wet, mul((float3x3)scene.invView, normalize(input.io.viewNormal)).z, false);
    if (wetPm.covered)
    {
        wetS.puddle = wetS.wet > 0.0 ? wetPm.coverage : 0.0;
        wetPuddleDark = wetPuddleDarkening * puddleDepthTint(wetPm.depth);
        wetRippleGate = wetPm.rippleGate;
    }
#endif
    if (wetS.wet > 0.0)
        outColor.xyz *= wetDarkening(wetS.wet, wetTerrainRoughness) * lerp(1.0, wetPuddleDark, wetS.puddle);
#endif
#endif

    uint colorWidth, colorHeight;
    colorMap.GetDimensions(colorWidth, colorHeight);
    float2 colorTexSize = float2(int2(int(colorWidth), int(colorHeight)));
    float2 colorCoord = (input.io.texCoord - 0.5) * colorTexSize / (colorTexSize + 1) + 0.5;
    float4 vertexColor = colorMap.Sample(colorCoord);
#ifdef COVER
    IF_BEGIN(cCover)
    vertexColor.xyz = lerp(vertexColor.xyz, float3(dot(vertexColor.xyz, float3(1.0 / 3.0))), coverS.mask);
    IF_END
#endif
#ifdef AO_TERRAIN
    // Task 0048: the ambient part of this pixel's colour (see the GLSL); set in each lighting branch.
    float3 terrainAmbientPart = float3(0.0);
#endif
#ifdef GBUFFER_REFLECT
    // Task 0393: the puddle's sky reflection added to the colour, its weight, its roughness (-1: none) and the
    // puddle's own normal, for the screen-space reflection pass.
    float3 reflPartT = float3(0.0);
    float reflPartW = 0.0;
    float reflPartRough = -1.0;
    float3 reflPartNormal = float3(0.0);
#endif
#ifdef GBUFFER_SUN
    // Task 0416: the sun's own part of the colour (its light after the shadow, times the layers' colour and the
    // material's diffuse), for the contact shadow pass; the lighting below multiplies the same factors.
    float3 sunPartColour = float3(0.0);
    {
#ifdef TERRAIN_MAPS
        float3 sunNormal = viewNormal;
#else
        float3 sunNormal = normalize(input.io.viewNormal);
#endif
        float sunDiffuseScale = 1.0;
#ifdef TERRAIN_PBR
        sunDiffuseScale = 1.0 - terrainS.metalness;
#endif
        sunPartColour = outColor.xyz
            * (max(directionalDiffuse(sunNormal) * sunShadow, float3(0.0)) * getDiffuse(vertexColor).xyz * sunDiffuseScale);
    }
#endif
#ifdef TERRAIN_PBR
    {
        float3 terrainAmbient = scene.ambient.xyz;
#ifdef AMBIENT_CUBE
        IF_BEGIN(cAmbientCube)
        terrainAmbient = ambientCubeAmbient(mul((float3x3)scene.invView, normalize(input.io.viewNormal)), terrainAmbient);
        IF_END
#endif
#ifdef GI_SKY
        IF_BEGIN(cGiSky)
        terrainAmbient = skyVisAmbient(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
            mul((float3x3)scene.invView, normalize(input.io.viewNormal)), terrainAmbient);
        IF_END
#endif
        float terrainDiffuseScale = 1.0 - terrainS.metalness;
#ifdef AO_TERRAIN
        IF_BEGIN(cAoTerrain)
        terrainAmbientPart
            = outColor.xyz * (terrainAmbient * getAmbient(vertexColor) * (terrainDiffuseScale * terrainS.occlusion));
        IF_END
#endif
        outColor *= materialTermsScaled(
            terrainAmbient, diffuse, vertexColor, terrainDiffuseScale * terrainS.occlusion, terrainDiffuseScale);
        outColor.xyz += specularLight;
    }
#else
#ifdef MODE_CONSTANTS
    // The define form's three branches (cube, sky field, neither) as one ambient: with neither constant on it is
    // scene.ambient, which materialTerms uses too.
    float3 terrainSkyAmbient = scene.ambient.xyz;
    IF_BEGIN(cAmbientCube)
    terrainSkyAmbient
        = ambientCubeAmbient(mul((float3x3)scene.invView, normalize(input.io.viewNormal)), terrainSkyAmbient);
    IF_END
    IF_BEGIN(cGiSky)
    terrainSkyAmbient = skyVisAmbient(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
        mul((float3x3)scene.invView, normalize(input.io.viewNormal)), terrainSkyAmbient);
    IF_END
    IF_BEGIN(cAoTerrain)
    terrainAmbientPart = outColor.xyz * (terrainSkyAmbient * getAmbient(vertexColor));
    IF_END
    outColor *= materialTermsAmbient(terrainSkyAmbient, diffuse, vertexColor);
#elif defined(AMBIENT_CUBE)
    float3 terrainSkyAmbient
        = ambientCubeAmbient(mul((float3x3)scene.invView, normalize(input.io.viewNormal)), scene.ambient.xyz);
#ifdef GI_SKY
    terrainSkyAmbient = skyVisAmbient(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
        mul((float3x3)scene.invView, normalize(input.io.viewNormal)), terrainSkyAmbient);
#endif
#ifdef AO_TERRAIN
    terrainAmbientPart = outColor.xyz * (terrainSkyAmbient * getAmbient(vertexColor));
#endif
    outColor *= materialTermsAmbient(terrainSkyAmbient, diffuse, vertexColor);
#elif defined(GI_SKY)
    float3 terrainSkyAmbient = skyVisAmbient(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
        mul((float3x3)scene.invView, normalize(input.io.viewNormal)), scene.ambient.xyz);
#ifdef AO_TERRAIN
    terrainAmbientPart = outColor.xyz * (terrainSkyAmbient * getAmbient(vertexColor));
#endif
    outColor *= materialTermsAmbient(terrainSkyAmbient, diffuse, vertexColor);
#else
#ifdef AO_TERRAIN
    terrainAmbientPart = outColor.xyz * (scene.ambient.xyz * getAmbient(vertexColor));
#endif
    outColor *= materialTerms(diffuse, vertexColor);
#endif
#ifdef TERRAIN_MAPS
    outColor.xyz += specularStrength * specularLight;
#endif
#endif
#ifdef WETNESS
    IF_BEGIN(cWetness)
    if (wetS.wet > 0.0)
    {
        float3 wetN = normalize(input.io.viewNormal);
        if (wetS.puddle > 0.0)
        {
            float3 wetPN = wetPuddleNormal(wetWorldPos);
            // Task 0095: the rain's ripples only show where the water is deep enough.
            if (wetRippleGate < 1.0)
                wetPN = normalize(lerp(float3(0.0, 0.0, 1.0), wetPN, wetRippleGate));
            wetN = normalize(lerp(wetN, mul(transpose((float3x3)scene.invView), wetPN), wetS.puddle));
        }
        float wetRough = lerp(wetRoughnessOf(wetTerrainRoughness, wetS.wet), wetPuddleRoughness, wetS.puddle);
        float wetShadow = sunShadow; // the same lookup as the lighting's (same position and normal)
        outColor.xyz += scene.lightSpecular.xyz
            * pbrSpecularLobe(wetN, normalize(input.io.viewPos), scene.lightViewPos.xyz, wetRough, float3(0.04))
            * wetShadow * wetS.wet;
        if (wetS.puddle > 0.0)
        {
            float3 wetEye = mul((float3x3)scene.invView, normalize(input.io.viewPos));
            float3 wetNW = mul((float3x3)scene.invView, wetN);
            float3 wetSky = wetSkyReflection(wetWorldPos, reflect(wetEye, wetNW), wetPuddleRoughness);
            outColor.xyz += wetSky * (wetFresnel(dot(wetNW, -wetEye)) * wetPuddleReflection * wetS.puddle);
#ifdef GBUFFER_REFLECT
            float wetReflW = wetFresnel(dot(wetNW, -wetEye)) * wetPuddleReflection * wetS.puddle;
            reflPartT = wetSky * wetReflW;
            reflPartW = wetReflW;
            reflPartRough = wetPuddleRoughness;
            reflPartNormal = wetN;
#endif
        }
    }
    IF_END
#if defined(WETNESS_DEBUG) || defined(MODE_CONSTANTS)
    IF_BEGIN(cWetnessDebug)
    outColor.xyz = float3(wetS.wet, wetS.exposure, wetS.puddle);
    IF_END
#endif
#ifdef WETNESS_PUDDLES
    // Task 0095: a debug view of the puddle map (the setting `wetness puddle debug`).
    IF_BEGIN(cWetnessPuddles)
    if (puddleDebugMode() != 0u)
        outColor.xyz = puddleDebugColour(wetPm);
    IF_END
#endif
#endif
#if defined(COVER_DEBUG) || defined(MODE_CONSTANTS)
    IF_BEGIN(cCoverDebug)
    outColor.xyz = float3(coverS.amount, coverS.upwardness, coverS.mask);
    IF_END
#endif
#ifdef MODE_CONSTANTS
    float4 fogStart = float4(0.0);
    IF_BEGIN(cAmbientCube)
    fogStart = fogStartColour(); // task 0362 item 1: a game pack's fog starts in another colour
    IF_END
#elif defined(AMBIENT_CUBE)
    const float4 fogStart = fogStartColour(); // task 0362 item 1: a game pack's fog starts in another colour
#else
    const float4 fogStart = float4(0.0);
#endif
    outColor.xyz = applyFog(outColor.xyz, input.io.viewPos, input.fragCoord.xy, fogStart);
#ifdef GBUFFER_REFLECT
    {
        // The reflection and its weight keep the fog's share of the colour.
        float3 reflFogKeep = applyFog(float3(1.0), input.io.viewPos, input.fragCoord.xy, fogStart)
            - applyFog(float3(0.0), input.io.viewPos, input.fragCoord.xy, fogStart);
        // Task 0404 stage 3: under `post` composition the haze comes after the scene; the term is taken out with it.
        reflFogKeep *= aerialKeepAfterScene(input.io.viewPos, input.fragCoord.xy);
        reflPartT *= reflFogKeep;
        reflPartW *= dot(reflFogKeep, float3(1.0 / 3.0));
    }
#endif
#ifdef GBUFFER_SUN
    {
        // The sun's part keeps the fog's share of the colour, and the haze after the scene (task 0404), as above.
        float3 sunFogKeep = applyFog(float3(1.0), input.io.viewPos, input.fragCoord.xy, fogStart)
            - applyFog(float3(0.0), input.io.viewPos, input.fragCoord.xy, fogStart);
        sunFogKeep *= aerialKeepAfterScene(input.io.viewPos, input.fragCoord.xy);
        sunPartColour *= sunFogKeep;
    }
#endif
#ifdef AO_TERRAIN
    // The fog's share of the colour, as default/main.frag does it for objects.
    IF_BEGIN(cAoTerrain)
    terrainAmbientPart *= applyFog(float3(1.0), input.io.viewPos, input.fragCoord.xy, fogStart)
        - applyFog(float3(0.0), input.io.viewPos, input.fragCoord.xy, fogStart);
    IF_END
#endif

#if defined(DEBUG_SHADOW) || defined(MODE_CONSTANTS)
    IF_BEGIN(cDebugShadow)
    outColor = debugShadow(outColor, input.fragCoord.xy);
    IF_END
#endif

#ifdef GBUFFER
    float4 outNormal;
#ifdef TERRAIN_MAPS
    outNormal = float4(viewNormal, 1.0);
#else
    outNormal = float4(normalize(input.io.viewNormal), 1.0);
#endif
    output.linearDepth = -input.io.viewPos.z;
    output.motion = float2(0.0);
#ifdef GBUFFER_MATERIAL
    // Render::Pbr::terrainRoughness in the normal's w; reflectance 0.5, occlusion 1.
#ifdef TERRAIN_PBR
    outNormal.w = terrainS.roughness;
    output.materialValues = float4(terrainS.metalness, terrainS.reflectance, terrainS.occlusion, 0.0);
#else
    outNormal.w = 0.95;
    output.materialValues = float4(0.0, 0.5, 1.0, 0.0);
#endif
#endif
#ifdef GBUFFER_AMBIENT
#ifdef MODE_CONSTANTS
    output.ambientPart = float4(0.0);
    IF_BEGIN(cAoTerrain)
    output.ambientPart = float4(terrainAmbientPart, 1.0);
    IF_END
#elif defined(AO_TERRAIN)
    output.ambientPart = float4(terrainAmbientPart, 1.0);
#else
    output.ambientPart = float4(0.0);
#endif
#endif
#ifdef GBUFFER_REFLECT
    output.reflectPart = float4(reflPartT, reflPartW);
    if (reflPartRough >= 0.0)
    {
        // A puddle mirrors with its own, flat normal and at its own roughness.
        outNormal.xyz = reflPartNormal;
        outNormal.w = reflPartRough;
    }
#endif
#ifdef GBUFFER_SUN
    output.sunPart = float4(sunPartColour, 1.0);
#endif
    output.normal = outNormal;
#endif

#if defined(DEBUG_CHUNKS) || defined(MODE_CONSTANTS)
    IF_BEGIN(cDebugChunks)
    float b = 0.005;
    if (input.io.texCoord.x < b || input.io.texCoord.y < b || input.io.texCoord.x > 1 - b
        || input.io.texCoord.y > 1 - b)
        outColor.xyz = float3(1, 0, 0);
    if (input.io.localTexCoord.x < b || input.io.localTexCoord.y < b || input.io.localTexCoord.x > 1 - b
        || input.io.localTexCoord.y > 1 - b)
        outColor.xyz = float3(0, 0, 1);
    IF_END
#endif
    // Task 0087: the dither of the GLSL's last statement (see terrain/main.frag).
    float code = input.io.chunkFade < 1.0 ? input.io.chunkFade : data.batch.fade;
    if (code < 0.0)
    {
        if (dither8(int(input.fragCoord.x) & 7, int(input.fragCoord.y) & 7, -1.0 - code) != 0.0)
            discard;
    }
    else if (code < 1.0 && dither8(int(input.fragCoord.x) & 7, int(input.fragCoord.y) & 7, code) == 0.0)
        discard;
    output.color = outColor;
    return output;
}
