// The object shader's fragment stage, in Slang (task 0072, stage f): the twin of default/main.frag. It must declare
// what the GLSL declares with the same defines (checked by SlangPermutations); the define sets with a file are listed in
// default/main.frag.sets, and a set with TEXCOORD or PARTICLE names its count of texture coordinate sets (UVSETS_<n>,
// lib/uvsets.slang). The statements follow the GLSL one for one and its comments give the reasons; change both
// together. The specialization constants are switched on, never compared with a literal (an OpSpecConstantOp,
// files/shaders/CLAUDE.md). GLSL's mat3(a, b, c) takes columns and float3x3(a, b, c) rows, so the tangent frame is
// transposed; M * v is mul(M, v); texture is Sample, textureLod SampleLevel, textureSize GetDimensions, dFdx ddx, mix
// lerp, .st .xy; gl_SampleMask[0] is the SV_Coverage output.
import glsl;

#include "lib/sets.slang"
#include "lib/view/bindings.slang"

#include "lib/material/bindings.slang"
#include "lib/material/descriptors_frag.slang"

[[vk::constant_id(1)]] const int alphaTestMode = 0;
[[vk::constant_id(2)]] const int colorMode = 0;
[[vk::constant_id(START_UVSET_CONSTANTS + DIFFUSE_UNIT)]] const int diffuseUV = 0;
[[vk::constant_id(START_UVSET_CONSTANTS + DARK_UNIT)]] const int darkUV = 0;
[[vk::constant_id(START_UVSET_CONSTANTS + DETAIL_UNIT)]] const int detailUV = 0;
[[vk::constant_id(START_UVSET_CONSTANTS + DECAL_UNIT)]] const int decalUV = 0;
[[vk::constant_id(START_UVSET_CONSTANTS + GLOW_UNIT)]] const int glowUV = 0;
// The GLSL's numUvSets (0) is the length of the texture coordinate array, fixed here by UVSETS_<n>, and its specular
// (3) and bumpUV are never read.

#ifdef MODE_CONSTANTS
// Task 0363 (stage d, plan M): the constants permutation. The settings-driven defines of this stage (the material
// model, the probes and the sky field, the ambient cube, wetness, cover, the point light shadows, the far cluster fade,
// the coverage adjustment and the per pixel lighting) are specialization constants (lib/modeconstants.slang,
// lib/objectconstants.slang; Pipeline::objectFragmentConstants): the features are compiled in and each use branches on
// its constant alone. The names below are defined only so that this file's own #ifdefs and the textual includes take
// their "on" path; the modules (shadow, pixellighting, pbrlighting, parallax) read MODE_CONSTANTS themselves. The
// content defines (texture units, varyings, MATERIAL, the G-buffer outputs, ALPHA_TO_COVERAGE, the parallax maps, the
// particle path) stay defines: they change the interface or the outputs. IF_BEGIN(c) ... IF_END is "if (c) { ... }" in
// this form and nothing in the define form (so that the define form's SPIR-V stays byte for byte what it was).
import lib.modeconstants;
import lib.objectconstants;
#define GI
#define GI_SKY
#define AMBIENT_CUBE
#define WETNESS
#define WETNESS_PUDDLES
#define WETNESS_DEBUG
#define COVER
#define COVER_DEBUG
#define PBR
#define PBR_PHYSICAL
#ifdef MATERIAL
#define LOD_FADE
#endif
#define ADJUST_COVERAGE
// Plan B: the parallax, the discard of displaced coordinates, the normal map's two-channel form, the material map's
// layout and the precipitation light are constants too; each only where the units it reads exist.
#ifdef HEIGHT_MAP
#define PARALLAX_POM
#define PARALLAX_DISCARD
#endif
#ifdef NORMAL_MAP
#define PARALLAX
#define RECONSTRUCT_NORMAL_Z
#endif
#ifdef MATERIAL_MAP
#define MATERIAL_MAP_RMAOS
#endif
#if defined(DIFFUSE_MAP) && defined(TEXCOORD)
#define PRECIPITATION_LIT
#endif
#ifdef NORMAL
#define POINT_SHADOW
// Per pixel lighting, the material model's lit surfaces and the wetness and cover on them exist wherever there is a
// normal; whether a draw takes them is cPerPixel, cPbrLit, cWetLit and cCoverLit.
#define PER_PIXEL_LIGHTING 1
#define PBR_LIT 1
#define WET_LIT 1
#define COVER_LIT 1
#endif
#define IF_BEGIN(c) if (c) {
#define IF_END }
#else
#define IF_BEGIN(c)
#define IF_END
// Normal and specular maps light each pixel, as OpenMW's PER_PIXEL_LIGHTING (task 0012, V4h).
#if defined(NORMAL) && (defined(NORMAL_MAP) || defined(SPECULAR_MAP) || defined(PBR) || defined(FORCE_PER_PIXEL_LIGHTING))
#define PER_PIXEL_LIGHTING 1
#endif
// Task 0027, R1: lit surfaces with the material model's lighting.
#if defined(NORMAL) && defined(PBR)
#define PBR_LIT 1
#endif
// Task 0037: rain wetness, in the lit surfaces that take the material model.
#if defined(NORMAL) && defined(PBR) && defined(WETNESS)
#define WET_LIT 1
#endif
// Task 0039: snow and ash cover, in the same surfaces.
#if defined(NORMAL) && defined(PBR) && defined(COVER)
#define COVER_LIT 1
#endif
#endif

import lib.view.scene;
import lib.view.linear;
import lib.view.env;
import lib.view.fog;
import lib.view.shadow;
import lib.view.dither;
import lib.object.object;
#include "lib/material/alphatest.slang"
#include "lib/material/terms.slang"
import lib.material.grasstransmissionsettings;
#if defined(GBUFFER_MATERIAL) || defined(PBR)
import lib.material.pbr;
#endif
#ifdef GI
import lib.view.gi;
import lib.view.reflection;
#ifdef GI_SKY
#include "lib/view/skyvis.slang"
#endif
#endif
#ifdef AMBIENT_CUBE
#include "lib/view/ambientcube.slang"
#endif
#ifdef WET_LIT
#include "lib/material/wetness.slang"
#ifdef WETNESS_PUDDLES
// Task 0095, stage W-c: puddles from the baked puddle map, on the surfaces the bake knows (roads, decks).
#include "lib/material/puddlemap.slang"
#endif
#endif
#ifdef COVER_LIT
#include "lib/material/cover.slang"
#endif
import lib.light.directional;
#ifdef PER_PIXEL_LIGHTING
import lib.view.screencoord;
#ifdef POINT_SHADOW
import lib.light.pointshadow;
#endif
import lib.light.pixellighting;
#ifdef PBR_LIT
import lib.light.pbrlighting;
#endif
#endif
#if defined(AMBIENT_CUBE) && defined(PER_PIXEL_LIGHTING)
// Task 0376 stage b: Skyrim's light sum for a game pack's surfaces.
#include "lib/light/displaylight.slang"
#endif
#ifdef PRECIPITATION_LIT
// Task 0040: rain lit as scattering streaks.
import lib.light.precipitation;
#endif
#ifdef PARALLAX_POM
// Task 0045: the height file, read with the caller's derivatives.
float pomHeight(float2 uv, float lod)
{
    return heightMap.SampleLevel(uv, lod).r;
}
float2 pomTextureSize()
{
    uint width, height;
    heightMap.GetDimensions(width, height);
    return float2(int2(int(width), int(height)));
}
#endif
#if defined(PARALLAX) || defined(PARALLAX_POM)
#include "lib/material/parallax.slang"
#endif
// Task 0045: with a height file the descriptor's spare float holds two half floats (Render::Parallax::packScales).
#ifdef HEIGHT_MAP
#define MATERIAL_ROUGHNESS_SCALE unpackHalf2x16(floatBitsToUint(material.align_dummy2)).x
#else
#define MATERIAL_ROUGHNESS_SCALE material.align_dummy2
#endif
#ifdef PARTICLE_OCCLUSION
import lib.particle.weatherocclusion;
#endif
#ifdef SOFT_PARTICLE
// Soft particles fade against the opaque scene's depth (task 0012, V4k).
import lib.view.screencoord;
[[vk::binding(VIEW_REFLECT_DEPTH_MAP_BINDING, VIEW_SET)]] Sampler2D reflectDepthMap;
#endif

#include "lib/uvsets.slang"
import lib.inout;
#include "lib/sets.slang"
#include "lib/view/bindings.slang"

struct FragmentInput
{
    CommonInout io;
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
#if defined(MATERIAL) && defined(ALPHA_TO_COVERAGE)
    uint sampleMask : SV_Coverage;
#endif
};

#ifdef GBUFFER_SUN
// Task 0416 (contact shadows): the sun's own share of the lit colour, `base * (sun light * the material's diffuse *
// scale)`, as the lighting multiply forms it; unlit surfaces have none.
float3 contactSunPart(float3 base, float3 sunLight, float4 vertexColor, float diffuseScale)
{
    switch (colorMode)
    {
        case 3:
        case 5:
            return float3(0.0);
        default:
            break;
    }
    return base * (max(sunLight, float3(0.0)) * getDiffuse(vertexColor).xyz * diffuseScale);
}
#endif

[shader("fragment")]
FragmentOutput fragMain(FragmentInput input)
{
    FragmentOutput output;
    float4 outColor;
#ifdef GBUFFER
    output.normal = float4(0.0);
    output.linearDepth = 0.0;
    output.motion = float2(0.0);
#ifdef GBUFFER_MATERIAL
    output.materialValues = float4(0.0);
#endif
#ifdef GBUFFER_AMBIENT
    output.ambientPart = float4(0.0);
#endif
#ifdef GBUFFER_REFLECT
    output.reflectPart = float4(0.0);
#endif
#ifdef GBUFFER_SUN
    output.sunPart = float4(0.0);
#endif
#endif
#if defined(MATERIAL) && defined(ALPHA_TO_COVERAGE)
    // Once the shader writes the sample mask, every path must (see the GLSL): all samples by default.
    output.sampleMask = 0xffffffffu;
#endif
    // Parallax moves the diffuse and normal map coordinates (objects.frag).
    float2 offset = float2(0.0);
#if defined(HEIGHT_MAP) && defined(PARALLAX_POM)
    // Task 0045: the slope of the height field where the ray ended and a little occlusion in recesses.
    float2 pomNormalXY = float2(0.0);
    float pomShade = 1.0;
#endif
#if defined(NORMAL_MAP) && defined(TEXCOORD)
    float3x3 normalToView = transpose(float3x3(input.io.viewTangent, input.io.viewBinormal, input.io.viewNormal));
#if defined(HEIGHT_MAP) && defined(PARALLAX_POM)
    // Task 0045: the height file wins over a normal map's alpha (see the GLSL).
    IF_BEGIN(cPom)
    {
        float2 pomDx = ddx(input.io.texCoord[diffuseUV].xy);
        float2 pomDy = ddy(input.io.texCoord[diffuseUV].xy);
        float pomFade = pomDistanceFade(length(input.io.viewPos));
#ifdef MATERIAL
        float pomMeshDepth = unpackHalf2x16(floatBitsToUint(material.align_dummy2)).y;
#else
        float pomMeshDepth = 0.0;
#endif
        float pomDepth = pomDepthFromField(pomMeshDepth, pomWorldPerUv(input.io.viewPos, pomDx, pomDy)) * pomFade;
        if (pomFade > 0.0 && dot(scene.lightViewPos.xyz, scene.lightViewPos.xyz) != 0)
        {
            PomResult pom = pomMarch(input.io.texCoord[diffuseUV].xy,
                mul(transpose(normalToView), normalize(-input.io.viewPos)), pomDepth,
                1.0 - heightMap.SampleLevel(float2(0.5), 16.0).r, pomDx, pomDy);
            offset = pom.offset;
            pomNormalXY = pom.slope * pomFade;
            pomShade = 1.0 - POM_CAVITY_SHADE * pom.cavity * pomFade;
        }
#ifdef PARALLAX_DISCARD
        IF_BEGIN(cParallaxDiscard)
        float2 pomUv = input.io.texCoord[diffuseUV].xy + offset;
        if (pomUv.x < 0.0 || pomUv.y < 0.0 || pomUv.x > 1.0 || pomUv.y > 1.0)
            discard;
        IF_END
#endif
    }
    IF_END
#endif
#ifdef MODE_CONSTANTS
#ifdef PARALLAX
    IF_BEGIN(cParallax)
    float height = normalMap.Sample(input.io.texCoord[diffuseUV]).a;
    offset = getParallaxOffset(mul(transpose(normalToView), normalize(-input.io.viewPos)), height);
    IF_END
#endif
#elif !(defined(HEIGHT_MAP) && defined(PARALLAX_POM)) && defined(PARALLAX)
    float height = normalMap.Sample(input.io.texCoord[diffuseUV]).a;
    offset = getParallaxOffset(mul(transpose(normalToView), normalize(-input.io.viewPos)), height);
#endif
#endif
#ifdef DIFFUSE_MAP
    outColor = diffuseMap.Sample(input.io.texCoord[diffuseUV].xy + offset);
#ifdef ADJUST_COVERAGE
    IF_BEGIN(cAdjustCoverage)
    uint diffuseWidth, diffuseHeight;
    diffuseMap.GetDimensions(diffuseWidth, diffuseHeight);
    outColor.a *= coveragePreservingAlphaScale((input.io.texCoord[diffuseUV].xy + offset)
        * float2(int2(int(diffuseWidth), int(diffuseHeight))));
    IF_END
#endif
#else
    outColor = float4(1);
#endif
#if defined(HEIGHT_MAP) && defined(PARALLAX_POM)
    outColor.xyz *= pomShade;
#endif
#ifdef DARK_MAP
    outColor *= darkMap.Sample(input.io.texCoord[darkUV]);
#ifdef ADJUST_COVERAGE
    IF_BEGIN(cAdjustCoverage)
    uint darkWidth, darkHeight;
    darkMap.GetDimensions(darkWidth, darkHeight);
    outColor.a
        *= coveragePreservingAlphaScale(input.io.texCoord[darkUV] * float2(int2(int(darkWidth), int(darkHeight))));
    IF_END
#endif
#endif
#ifdef DETAIL_MAP
    outColor.xyz *= detailMap.Sample(input.io.texCoord[detailUV]).xyz * 2;
#endif

#ifdef MATERIAL
#ifdef ALPHA_TO_COVERAGE
    // Alpha to coverage in multisampled views (task 0012, V4j); the coverage is written to the sample mask below.
    bool toCoverage = scene.groundcoverParams.w > 1.0 && alphaTestToCoverage();
    float coverage = 1.0;
    if (toCoverage)
    {
        coverage = coverageAlpha(outColor.a, material.alphaTestCutoff);
        // No sample would be written: not shaded either (as the alpha test below discards)
        if (coverage <= 0.0)
            discard;
        outColor.a = coverage;
    }
    else if (!alphaTest(outColor.a, material.alphaTestCutoff))
        discard;
#else
    if (!alphaTest(outColor.a, material.alphaTestCutoff))
        discard;
#endif
#endif
#ifdef LOD_FADE
    // Task 0059: a far object cluster fading in or out; the fade is the material's specular alpha.
    IF_BEGIN(cLodFade)
    if (dither8(int(input.fragCoord.x) & 7, int(input.fragCoord.y) & 7, material.specular.a) == 0.0)
        discard;
    IF_END
#endif
    if (/*depthPass*/ dot(scene.lightViewPos.xyz, scene.lightViewPos.xyz) == 0)
    {
        if (outColor.a < 0.5)
            discard;
        output.color = outColor;
        return output;
    }
#ifdef PARTICLE_OCCLUSION
    if (isOccludedParticle(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz))
        discard;
#endif

#ifdef DECAL_MAP
    float4 decalTex = decalMap.Sample(input.io.texCoord[decalUV]);
    outColor.xyz = lerp(outColor.xyz, decalTex.xyz, decalTex.a);
#endif
    // Task 0025: the maps are combined on encoded values and converted once.
    outColor.xyz = toLinearIfView(outColor.xyz);

#if defined(COLOR) || defined(PARTICLE)
    // PARTICLE: the particle's own colour and alpha, which the GLSL never reads (lib/material/terms.slang, task 0072,
    // stage h; files/shaders/CLAUDE.md).
    float4 vertexColor = input.io.color;
#else
    float4 vertexColor = float4(1);
#endif

#if defined(GBUFFER_MATERIAL) || defined(PBR)
    // The specular map's shininess and colour, when the surface has one (task 0027, tier 1).
    float pbrShininess = 0.0;
    float3 pbrSpecular = float3(0.0);
#endif
#ifdef GBUFFER_AMBIENT
    float3 ambientPart = float3(0.0);
#endif
#ifdef GBUFFER_SUN
    // Task 0416: the sun's light after its shadow (before the material), and its part of the colour.
    float3 sunLightRaw = float3(0.0);
    float3 sunPartColour = float3(0.0);
#endif
#ifdef GBUFFER_REFLECT
    // Task 0393: the environment reflection added to the colour (rgb), the weight it was added with, and the
    // roughness it was added at (-1: none), for the screen-space reflection pass.
    float3 reflPartT = float3(0.0);
    float reflPartW = 0.0;
    float reflPartRough = -1.0;
#endif
    // The ambient light: the cell's flat colour, or the baked probes' value (task 0028).
    float3 ambientLight = scene.ambient.xyz;
    // Task 0375 (follow-up): the share of the light sources' specular the surface keeps. A Skyrim material (its
    // emissive alpha marked below zero, MWRender::SkyrimMaterial::specularMaskMark) keeps the normal map's alpha, which
    // is the game's specular mask; everything else keeps all of it.
    float specularMask = 1.0;
#ifdef NORMAL
#if defined(NORMAL_MAP) && defined(TEXCOORD)
    float4 normalTexel = normalMap.Sample(input.io.texCoord[diffuseUV] + offset);
    float3 tangentNormal = normalTexel.xyz * 2.0 - 1.0;
    if (material.emissive.a < -0.5)
        specularMask = normalTexel.a;
#if defined(HEIGHT_MAP) && defined(PARALLAX_POM)
    tangentNormal.xy += pomNormalXY;
#endif
#ifdef RECONSTRUCT_NORMAL_Z
    IF_BEGIN(cReconstructNormalZ)
    // A steep texel (or the parallax slope added above) can make x^2 + y^2 exceed 1: sqrt of a negative is NaN
    tangentNormal.z = sqrt(max(1.0 - dot(tangentNormal.xy, tangentNormal.xy), 0.0));
    IF_END
#endif
    float3 viewNormal = normalize(mul(normalToView, tangentNormal));
    // With a normal map, the environment coordinates use the pixel's normal (objects.frag).
    float3 envReflect = reflect(normalize(input.io.viewPos), viewNormal);
    float envM = 2.0
        * sqrt(envReflect.x * envReflect.x + envReflect.y * envReflect.y + (envReflect.z + 1.0) * (envReflect.z + 1.0));
    float2 envUV = envReflect.xy / envM + 0.5;
#else
    float3 viewNormal = normalize(input.io.viewNormal);
    float2 envUV = input.io.envUV;
#endif
    // The shadow bias uses the geometry normal, as OpenMW's shadowing never saw the normal map.
    float3 shadowNormal = normalize(input.io.viewNormal);
#ifdef MATERIAL
    // Task 0397 (stage C5 of the Community Shaders parity plan; ideas only): a thin foliage shape (a leaf card a game pack
    // marked with ambient alpha 4, Skyrim: MWRender::SkyrimMaterial::foliageMark) is lit on the face the eye sees, as a
    // double sided leaf is, and takes the sun that comes through it below. `translucent` is 0 for every other surface and
    // with the setting off (cTranslucency 0), which changes nothing.
    float translucent = 0.0;
    if (cTranslucency > 0.0 && material.ambient.a > 3.5 && material.ambient.a < 4.5)
    {
        translucent = 1.0;
        if (dot(viewNormal, input.io.viewPos) > 0.0)
            viewNormal = -viewNormal;
        // The shadow's normal offset must move the lookup toward the light, whichever face the eye sees.
        if (dot(shadowNormal, scene.lightViewPos.xyz) < 0.0)
            shadowNormal = -shadowNormal;
    }
#endif
    float sunShadow = shadow(input.io.viewPos, shadowNormal);
#ifdef MATERIAL
    // Task 0460 (`[Game] neutral directional materials`): a static model whose base names a directional material (Skyrim SE:
    // STAT DNAM and MATO, the snow, ash and moss on the tops of rocks and mountains) is marked with a NEGATIVE
    // `material.shininess` (-2 - cos of the widest angle; no other material has one, the lit shader reads no shininess),
    // its colour in `material.specular.rgb`, its falloff scale in `specular.a` and its falloff bias in the spare float.
    // The share of the colour is the falloff of how directly the surface faces up, cut at the widest angle and eaten by
    // a world noise; it replaces the surface colour, so the lights shade it like the rock it covers. cDirectionalMaterial
    // is 0 with the setting off, which changes nothing.
    if (cDirectionalMaterial > 0.0 && material.shininess < -0.5)
    {
        float3 dirWorldNormal = mul((float3x3)scene.invView, viewNormal);
        float3 dirWorldPos = mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz;
        float dirCosMax = -2.0 - material.shininess;
        float dirShare = saturate(dirWorldNormal.z * material.specular.a + material.align_dummy2);
        float dirLimit = smoothstep(dirCosMax - 0.05, dirCosMax + 0.05, dirWorldNormal.z);
        float dirNoise = directionalNoise((dirWorldPos.xy + dirWorldPos.z * 0.7) / directionalNoiseCell);
        float dirMask = directionalMask(dirShare * dirLimit * cDirectionalMaterial, dirNoise);
        float3 dirColour = saturate(material.specular.rgb * directionalShade(dirWorldPos) * directionalEdgeShade(dirMask)); // task 0463
        outColor.xyz = lerp(outColor.xyz, dirColour, dirMask);
    }
#endif
#ifdef MODE_CONSTANTS
    // Task 0363 (stage d): the lit surface's features, each taken by its own constant (the define form is below).
    // Everything the features write is declared first with the value it has when the feature is off.
    if (cPointShadow)
        pointShadowNormal = normalize(input.io.viewNormal);
    // Task 0037: rain wetness at this point (see the GLSL).
    WetSurface wetS;
    wetS.wet = 0.0;
    wetS.exposure = 1.0;
    wetS.puddle = 0.0;
    float3 wetWorldPos = mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz;
    float wetPuddleDark = wetPuddleDarkening;
    float wetRippleGate = 1.0;
    PuddleShade wetPm = {};
    if (cWetLit)
    {
        wetS = wetSurfaceAt(wetWorldPos, mul((float3x3)scene.invView, viewNormal));
        if (cWetnessPuddles)
        {
            // Task 0095, stage W-c (see the GLSL).
            wetPm = puddleShadeAt(
                wetWorldPos, wetS.wet, mul((float3x3)scene.invView, normalize(input.io.viewNormal)).z, true);
            if (wetPm.covered)
            {
                wetS.puddle = wetS.wet > 0.0 ? wetPm.coverage : 0.0;
                wetPuddleDark = wetPuddleDarkening * puddleDepthTint(wetPm.depth);
                wetRippleGate = wetPm.rippleGate;
            }
        }
#ifdef MATERIAL
        float wetSkin = material.subsurface > 0.5 ? 1.0 : 0.0;
#else
        float wetSkin = 0.0;
#endif
        float wetGlow = smoothstep(0.0, 0.3, dot(getEmission(vertexColor), float3(1.0)));
        float wetKeep = (1.0 - wetSkin) * (1.0 - wetGlow);
        wetS.wet *= wetKeep;
        wetS.puddle *= wetKeep;
        if (wetS.puddle > 0.0)
        {
            float3 wetPN = wetPuddleNormal(wetWorldPos);
            // The rain's ripples only show where the water is deep enough (the baked map).
            if (wetRippleGate < 1.0)
                wetPN = normalize(lerp(float3(0.0, 0.0, 1.0), wetPN, wetRippleGate));
            viewNormal = normalize(lerp(viewNormal, mul(transpose((float3x3)scene.invView), wetPN), wetS.puddle));
        }
    }
    // Task 0039: snow or ash on this point (see the GLSL).
    CoverSurface coverS;
    coverS.mask = 0.0;
    coverS.kind = 0;
    coverS.amount = 0.0;
    coverS.upwardness = 0.0;
    coverS.exposure = 1.0;
    if (cCoverLit)
    {
        coverS = coverSurfaceAt(
            mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz, mul((float3x3)scene.invView, viewNormal));
        if (coverS.mask > 0.0)
        {
#ifdef MATERIAL
            float coverSkin = material.subsurface > 0.5 ? 1.0 : 0.0;
#else
            float coverSkin = 0.0;
#endif
            float coverGlow = smoothstep(0.0, 0.3, dot(getEmission(vertexColor), float3(1.0)));
            coverS.mask *= (1.0 - coverSkin) * (1.0 - coverGlow);
        }
    }
    // Task 0355 stage e: the cell's ambient cube by the surface's world normal (the flat ambient where none is loaded).
    float3 displayCubeAmbient = ambientLight;
    if (cAmbientCube)
    {
        ambientLight = ambientCubeAmbient(mul((float3x3)scene.invView, viewNormal), ambientLight);
        displayCubeAmbient = ambientLight;
    }
    float skyReflVisibility = 1.0;
    float skyDataWeight = 0.0;
    if (cGi)
    {
        ambientLight = giAmbient(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
            mul((float3x3)scene.invView, viewNormal), ambientLight);
        if (cGiSky)
        {
            // Task 0036: the exterior sky-visibility field.
            ambientLight = skyVisAmbientKeep(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
                mul((float3x3)scene.invView, viewNormal), ambientLight,
                mul((float3x3)scene.invView, reflect(normalize(input.io.viewPos), viewNormal)), skyReflVisibility,
                skyDataWeight);
        }
    }
    float shininess = 1e-4;
    float3 specularColor = float3(0);
    float3 pointDiffuse = float3(0);
    float3 pointSpecular = float3(0);
    float3 diffuseLight = float3(0);
    float3 specularLight = float3(0);
    PbrSurface pbrLit = {};
    float3 pbrF0 = float3(0);
    if (cPerPixel)
    {
        // OpenMW's doLighting with PER_PIXEL_LIGHTING: point lights summed here, specular from the specular map.
#if defined(SPECULAR_MAP) && defined(TEXCOORD)
        float4 specularTex = specularMap.Sample(input.io.texCoord[diffuseUV]);
        shininess = max(specularTex.a * 255.0, 1e-4);
        specularColor = toLinearIfView(specularTex.xyz);
        pbrShininess = shininess;
        pbrSpecular = specularTex.xyz;
#endif
        if (cPbrLit)
        {
            // The material model (lib/material/pbr.glsl).
#ifdef MATERIAL
            pbrLit = pbrSurfaceFrom(material.pbr, material.subsurface, pbrShininess, pbrSpecular);
#else
            pbrLit = pbrSurfaceFrom(float4(-1.0, 0.0, -1.0, 1.0), 0.0, pbrShininess, pbrSpecular);
#endif
#if defined(MATERIAL_MAP) && defined(TEXCOORD) && defined(MATERIAL)
#ifdef MODE_CONSTANTS
            if (cRmaos)
                pbrLit = pbrApplyMapRmaos(pbrLit, material.pbr,
                    materialMap.Sample(input.io.texCoord[diffuseUV] + offset), MATERIAL_ROUGHNESS_SCALE);
            else
                pbrLit = pbrApplyMap(
                    pbrLit, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset).rgb);
#elif defined(MATERIAL_MAP_RMAOS)
            // Task 0044: the True PBR layout; the scale is in the descriptor's spare float (0: none).
            pbrLit = pbrApplyMapRmaos(pbrLit, material.pbr,
                materialMap.Sample(input.io.texCoord[diffuseUV] + offset), MATERIAL_ROUGHNESS_SCALE);
#else
            pbrLit = pbrApplyMap(
                pbrLit, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset).rgb);
#endif
#endif
            float3 pbrBase = outColor.xyz;
            // Task 0039: a layer of snow or ash replaces the surface's colour; it is not a metal, and it is rough.
            if (cCoverLit)
            {
                if (coverS.mask > 0.0)
                {
                    float3 coverColour = coverColourOf(coverS.kind);
                    pbrBase = lerp(pbrBase, coverColour, coverS.mask);
                    outColor.xyz = lerp(outColor.xyz, coverColour, coverS.mask);
                    pbrLit.metalness *= 1.0 - coverS.mask;
                    pbrLit.roughness = lerp(pbrLit.roughness, coverRoughnessOf(coverS.kind), coverS.mask);
                }
            }
            // Task 0037: wet surfaces are darker and smoother (a puddle most of all). Metals keep their colour.
            if (cWetLit)
            {
                if (wetS.wet > 0.0)
                {
                    float wetSurface = wetS.wet * (1.0 - pbrLit.metalness);
                    outColor.xyz *= wetDarkening(wetSurface, pbrLit.roughness) * lerp(1.0, wetPuddleDark, wetS.puddle);
                    pbrLit.roughness
                        = lerp(wetRoughnessOf(pbrLit.roughness, wetSurface), wetPuddleRoughness, wetS.puddle);
                }
            }
            pbrF0 = pbrSpecularF0(pbrBase, pbrLit.metalness, pbrLit.reflectance);
            sunShadow *= pbrMicroShadow(pbrLit.occlusion, dot(viewNormal, scene.lightViewPos.xyz));
            pbrPointLights(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos,
                pbrLit.roughness, pbrF0, pointDiffuse, pointSpecular);
            diffuseLight = pointDiffuse + directionalDiffuse(viewNormal) * sunShadow;
#ifdef GBUFFER_SUN
    sunLightRaw = directionalDiffuse(viewNormal) * sunShadow;
#endif
            specularLight = pointSpecular
                + scene.lightSpecular.xyz
                    * pbrSpecularLobe(
                        viewNormal, normalize(input.io.viewPos), scene.lightViewPos.xyz, pbrLit.roughness, pbrF0)
                    * sunShadow;
        }
        else
        {
            pointLightsPerPixel(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal,
                input.io.viewPos, shininess, pointDiffuse, pointSpecular);
            diffuseLight = pointDiffuse + directionalDiffuse(viewNormal) * sunShadow;
#ifdef GBUFFER_SUN
    sunLightRaw = directionalDiffuse(viewNormal) * sunShadow;
#endif
            specularLight = pointSpecular
                + scene.lightSpecular.xyz
                    * specularIntensity(viewNormal, normalize(input.io.viewPos), shininess, scene.lightViewPos.xyz)
                    * sunShadow;
        }
    }
    else
    {
        diffuseLight = input.io.pointLightDiffuse + directionalDiffuse(viewNormal) * sunShadow;
#ifdef GBUFFER_SUN
    sunLightRaw = directionalDiffuse(viewNormal) * sunShadow;
#endif
    }
    // Task 0376 stage b: a game pack's surface lit per pixel adds its light as Skyrim does (lib/light/displaylight).
    if (cAmbientCube)
    {
        if (cPerPixel)
        {
            if (displayLightModel())
            {
                float3 displayDiffuse, displaySpecular;
                displayLights(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos,
                    sunShadow, shininess, cPbrLit, pbrLit.roughness, pbrF0, displayDiffuse, displaySpecular);
                float3 displayAmbientD = displayAmbient(
                    mul((float3x3)scene.invView, viewNormal), scene.ambient.xyz, displayCubeAmbient, ambientLight);
                displayCombine(
                    displayAmbientD, displayDiffuse, displaySpecular, ambientLight, diffuseLight, specularLight);
            }
        }
    }
#else
#ifdef POINT_SHADOW
    pointShadowNormal = normalize(input.io.viewNormal);
#endif
#ifdef WET_LIT
    // Task 0037: rain wetness at this point (see the GLSL).
    WetSurface wetS = wetSurfaceAt(
        mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz, mul((float3x3)scene.invView, viewNormal));
    float3 wetWorldPos = mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz;
    float wetPuddleDark = wetPuddleDarkening;
    float wetRippleGate = 1.0;
#ifdef WETNESS_PUDDLES
    // Task 0095, stage W-c (see the GLSL).
    PuddleShade wetPm = puddleShadeAt(
        wetWorldPos, wetS.wet, mul((float3x3)scene.invView, normalize(input.io.viewNormal)).z, true);
    if (wetPm.covered)
    {
        wetS.puddle = wetS.wet > 0.0 ? wetPm.coverage : 0.0;
        wetPuddleDark = wetPuddleDarkening * puddleDepthTint(wetPm.depth);
        wetRippleGate = wetPm.rippleGate;
    }
#endif
    {
#ifdef MATERIAL
        float wetSkin = material.subsurface > 0.5 ? 1.0 : 0.0;
#else
        float wetSkin = 0.0;
#endif
        float wetGlow = smoothstep(0.0, 0.3, dot(getEmission(vertexColor), float3(1.0)));
        float wetKeep = (1.0 - wetSkin) * (1.0 - wetGlow);
        wetS.wet *= wetKeep;
        wetS.puddle *= wetKeep;
        if (wetS.puddle > 0.0)
        {
            float3 wetPN = wetPuddleNormal(wetWorldPos);
            // The rain's ripples only show where the water is deep enough (the baked map).
            if (wetRippleGate < 1.0)
                wetPN = normalize(lerp(float3(0.0, 0.0, 1.0), wetPN, wetRippleGate));
            viewNormal = normalize(lerp(viewNormal, mul(transpose((float3x3)scene.invView), wetPN), wetS.puddle));
        }
    }
#endif
#ifdef COVER_LIT
    // Task 0039: snow or ash on this point (see the GLSL).
    CoverSurface coverS = coverSurfaceAt(
        mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz, mul((float3x3)scene.invView, viewNormal));
    if (coverS.mask > 0.0)
    {
#ifdef MATERIAL
        float coverSkin = material.subsurface > 0.5 ? 1.0 : 0.0;
#else
        float coverSkin = 0.0;
#endif
        float coverGlow = smoothstep(0.0, 0.3, dot(getEmission(vertexColor), float3(1.0)));
        coverS.mask *= (1.0 - coverSkin) * (1.0 - coverGlow);
    }
#endif
#if defined(AMBIENT_CUBE) && defined(NORMAL)
    // Task 0355 stage e: the cell's ambient cube by the surface's world normal (the flat ambient where none is loaded).
    ambientLight = ambientCubeAmbient(mul((float3x3)scene.invView, viewNormal), ambientLight);
    float3 displayCubeAmbient = ambientLight;
#endif
#ifdef GI
    ambientLight = giAmbient(
        mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz, mul((float3x3)scene.invView, viewNormal), ambientLight);
#ifdef GI_SKY
    // Task 0036: the exterior sky-visibility field.
    float skyReflVisibility;
    float skyDataWeight;
    ambientLight = skyVisAmbientKeep(mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz,
        mul((float3x3)scene.invView, viewNormal), ambientLight,
        mul((float3x3)scene.invView, reflect(normalize(input.io.viewPos), viewNormal)), skyReflVisibility, skyDataWeight);
#endif
#endif
#ifdef PER_PIXEL_LIGHTING
    // OpenMW's doLighting with PER_PIXEL_LIGHTING: point lights summed here, specular from the specular map.
#if defined(SPECULAR_MAP) && defined(TEXCOORD)
    float4 specularTex = specularMap.Sample(input.io.texCoord[diffuseUV]);
    float shininess = max(specularTex.a * 255.0, 1e-4);
    float3 specularColor = toLinearIfView(specularTex.xyz);
#if defined(GBUFFER_MATERIAL) || defined(PBR)
    pbrShininess = shininess;
    pbrSpecular = specularTex.xyz;
#endif
#else
    float shininess = 1e-4;
    float3 specularColor = float3(0);
#endif
    float3 pointDiffuse, pointSpecular;
#ifdef PBR_LIT
    // The material model (lib/material/pbr.glsl).
#ifdef MATERIAL
    PbrSurface pbrLit = pbrSurfaceFrom(material.pbr, material.subsurface, pbrShininess, pbrSpecular);
#else
    PbrSurface pbrLit = pbrSurfaceFrom(float4(-1.0, 0.0, -1.0, 1.0), 0.0, pbrShininess, pbrSpecular);
#endif
#if defined(MATERIAL_MAP) && defined(TEXCOORD) && defined(MATERIAL)
#ifdef MODE_CONSTANTS
    if (cRmaos)
        pbrLit = pbrApplyMapRmaos(pbrLit, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset),
            MATERIAL_ROUGHNESS_SCALE);
    else
        pbrLit = pbrApplyMap(pbrLit, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset).rgb);
#elif defined(MATERIAL_MAP_RMAOS)
    // Task 0044: the True PBR layout; the scale is in the descriptor's spare float (0: none).
    pbrLit = pbrApplyMapRmaos(
        pbrLit, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset), MATERIAL_ROUGHNESS_SCALE);
#else
    pbrLit = pbrApplyMap(pbrLit, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset).rgb);
#endif
#endif
    float3 pbrBase = outColor.xyz;
#ifdef COVER_LIT
    // Task 0039: a layer of snow or ash replaces the surface's colour; it is not a metal, and it is rough.
    if (coverS.mask > 0.0)
    {
        float3 coverColour = coverColourOf(coverS.kind);
        pbrBase = lerp(pbrBase, coverColour, coverS.mask);
        outColor.xyz = lerp(outColor.xyz, coverColour, coverS.mask);
        pbrLit.metalness *= 1.0 - coverS.mask;
        pbrLit.roughness = lerp(pbrLit.roughness, coverRoughnessOf(coverS.kind), coverS.mask);
    }
#endif
#ifdef WET_LIT
    // Task 0037: wet surfaces are darker and smoother (a puddle most of all). Metals keep their colour.
    if (wetS.wet > 0.0)
    {
        float wetSurface = wetS.wet * (1.0 - pbrLit.metalness);
        outColor.xyz *= wetDarkening(wetSurface, pbrLit.roughness) * lerp(1.0, wetPuddleDark, wetS.puddle);
        pbrLit.roughness = lerp(wetRoughnessOf(pbrLit.roughness, wetSurface), wetPuddleRoughness, wetS.puddle);
    }
#endif
    float3 pbrF0 = pbrSpecularF0(pbrBase, pbrLit.metalness, pbrLit.reflectance);
    sunShadow *= pbrMicroShadow(pbrLit.occlusion, dot(viewNormal, scene.lightViewPos.xyz));
    pbrPointLights(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos,
        pbrLit.roughness, pbrF0, pointDiffuse, pointSpecular);
    float3 diffuseLight = pointDiffuse + directionalDiffuse(viewNormal) * sunShadow;
#ifdef GBUFFER_SUN
    sunLightRaw = directionalDiffuse(viewNormal) * sunShadow;
#endif
    float3 specularLight = pointSpecular
        + scene.lightSpecular.xyz
            * pbrSpecularLobe(
                viewNormal, normalize(input.io.viewPos), scene.lightViewPos.xyz, pbrLit.roughness, pbrF0)
            * sunShadow;
#else
    pointLightsPerPixel(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos,
        shininess, pointDiffuse, pointSpecular);
    float3 diffuseLight = pointDiffuse + directionalDiffuse(viewNormal) * sunShadow;
#ifdef GBUFFER_SUN
    sunLightRaw = directionalDiffuse(viewNormal) * sunShadow;
#endif
    float3 specularLight = pointSpecular
        + scene.lightSpecular.xyz
            * specularIntensity(viewNormal, normalize(input.io.viewPos), shininess, scene.lightViewPos.xyz)
            * sunShadow;
#endif
#ifdef AMBIENT_CUBE
    // Task 0376 stage b: a game pack's surface adds its light as Skyrim does (lib/light/displaylight).
    if (displayLightModel())
    {
        float3 displayDiffuse, displaySpecular;
#ifdef PBR_LIT
        displayLights(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos, sunShadow,
            shininess, true, pbrLit.roughness, pbrF0, displayDiffuse, displaySpecular);
#else
        displayLights(viewPosToScreenCoord(input.io.viewPos, scene.projection), viewNormal, input.io.viewPos, sunShadow,
            shininess, false, 0.5, float3(0.04), displayDiffuse, displaySpecular);
#endif
        float3 displayAmbientD = displayAmbient(
            mul((float3x3)scene.invView, viewNormal), scene.ambient.xyz, displayCubeAmbient, ambientLight);
        displayCombine(displayAmbientD, displayDiffuse, displaySpecular, ambientLight, diffuseLight, specularLight);
    }
#endif
#else
    float3 diffuseLight = input.io.pointLightDiffuse + directionalDiffuse(viewNormal) * sunShadow;
#ifdef GBUFFER_SUN
    sunLightRaw = directionalDiffuse(viewNormal) * sunShadow;
#endif
#endif
#ifdef MATERIAL
    // Task 0397: the sun on the far side of a thin foliage card comes through it, coloured by the leaf. The card is lit
    // on the face the eye sees (above), so `behind` is the share of the sun that lands on its other face; looking toward
    // the sun (`forward`) brightens it, as the light scattered forward by a canopy does. At most 1 of the sun's light
    // times the strength, the same as a lit face, so a leaf never gives more light than it takes. The albedo's own
    // saturation, pushed half way, gives the transmitted light its colour (a leaf passes yellow-green).
    if (translucent > 0.5)
    {
        float3 toLight = scene.lightViewPos.xyz;
        float behind = saturate(-dot(viewNormal, toLight));
        float forward = saturate(dot(normalize(input.io.viewPos), toLight));
        float lobe = forward * forward;
        lobe *= lobe;
        float luma = dot(outColor.xyz, float3(0.2126, 0.7152, 0.0722));
        float3 leafTint = clamp(lerp(float3(1.0), outColor.xyz / max(luma, 0.05), 0.5), 0.5, 2.0);
        diffuseLight += leafTint * scene.lightDiffuse.xyz * (sunShadow * behind * (0.5 + 0.5 * lobe) * cTranslucency);
    }
    // Task 0413 (stage F4 of the Community Shaders parity plan; ideas only): the sun through a grass blade, per pixel and
    // scaled by the pixel's own sun shadow (task 0390's vertex glow knew no shadow, and is 0 with this on). A grass tuft
    // carries ambient alpha 5 (MWRender::kGrassTransmissionMark, only with the setting); the lobe and gain are 0390's
    // (components/render/grasstransmission.hpp). The blade's own albedo tints the light it passes.
    if (cGrassTransmission > 0.0 && material.ambient.a > 4.5)
    {
        float grassForward = saturate(dot(normalize(input.io.viewPos), scene.lightViewPos.xyz));
        float grassLobe = kGrassPassGain * grassForward * grassForward * grassForward;
        float grassLuma = dot(outColor.xyz, float3(0.2126, 0.7152, 0.0722));
        float3 grassTint = clamp(lerp(float3(1.0), outColor.xyz / max(grassLuma, 0.05), 0.5), 0.5, 2.0);
        diffuseLight += grassTint * scene.lightDiffuse.xyz * (sunShadow * grassLobe * cGrassTransmission);
    }
#endif
#endif
#else
    float3 diffuseLight = float3(0);
#endif
#ifdef MODE_CONSTANTS
#ifdef PBR_LIT
    if (cPbrLit)
    {
        // Metals have no diffuse (and tint their specular with the base colour); see the GLSL for `physical`.
        float pbrNoV = max(dot(viewNormal, -normalize(input.io.viewPos)), 1e-3);
        float pbrDiffuseScale = 1.0;
        float pbrAmbientScale = 1.0;
        float pbrSpecularScale = 1.0;
        if (cPbrPhysical)
        {
            float3 pbrKd = float3(1.0) - pbrFresnel(pbrNoV, pbrF0);
            pbrDiffuseScale = (1.0 - pbrLit.metalness) * dot(pbrKd, float3(1.0 / 3.0));
            pbrAmbientScale = (1.0 - pbrLit.metalness) * pbrLit.occlusion;
            pbrSpecularScale = 1.0;
        }
        else
        {
            pbrDiffuseScale = 1.0 - pbrLit.metalness;
            pbrAmbientScale = pbrDiffuseScale;
            pbrSpecularScale = max(clamp((pbrLit.reflectance - 0.5) * 2.0, 0.0, 1.0), pbrLit.metalness);
        }
#ifdef GBUFFER_AMBIENT
        // The part of the colour that ambient light makes, as materialTermsScaled adds it.
        ambientPart = outColor.xyz * (ambientLight * getAmbient(vertexColor) * pbrAmbientScale);
#endif
#ifdef GBUFFER_SUN
        sunPartColour = contactSunPart(outColor.xyz, sunLightRaw, vertexColor, pbrDiffuseScale);
#endif
        outColor *= materialTermsScaled(ambientLight, diffuseLight, vertexColor, pbrAmbientScale, pbrDiffuseScale);
        outColor.xyz += specularLight * (pbrSpecularScale * specularMask);
        if (cGi)
        {
            // Baked reflection probes (task 0028, stage d), only where the surface reflects at all.
            // a dielectric of the default reflectance reflects nothing here: no probe lookup
            if (giReflectionEnabled() && pbrSpecularScale > 0.0)
            {
                float3 reflWorldPos = mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz;
                float3 reflWorldDir = mul((float3x3)scene.invView, reflect(normalize(input.io.viewPos), viewNormal));
                float2 reflAB = reflEnvBrdf(pbrLit.roughness, pbrNoV);
                float3 reflLight = giReflection(reflWorldPos, reflWorldDir, pbrLit.roughness, scene.ambient.xyz);
                float reflScale = pbrSpecularScale * specularMask;
                if (cPbrPhysical)
                    reflScale = pbrSpecularScale * specularMask * pbrLit.occlusion;
                if (cGiSky)
                {
                    // The sky image lights a surface only as far as it sees the sky in the mirror direction, and a
                    // rough dielectric gets little of it (skyReflectionFactor); interior probes are unchanged.
                    if (giReflectionIsSkyEnvironment())
                        reflScale *= skyReflectionFactor(
                            skyReflVisibility, skyDataWeight, pbrLit.roughness, pbrLit.metalness);
                }
                outColor.xyz += reflLight * (pbrF0 * reflAB.x + float3(reflAB.y)) * reflScale;
#ifdef GBUFFER_REFLECT
                reflPartT += reflLight * (pbrF0 * reflAB.x + float3(reflAB.y)) * reflScale;
                reflPartW += dot((pbrF0 * reflAB.x + float3(reflAB.y)) * reflScale, float3(1.0 / 3.0));
                reflPartRough = pbrLit.roughness;
#endif
            }
        }
        if (cWetLit)
        {
            if (wetS.puddle > 0.0)
            {
                // The sky in the puddle (task 0037).
                float3 wetEye = mul((float3x3)scene.invView, normalize(input.io.viewPos));
                float3 wetN = mul((float3x3)scene.invView, viewNormal);
                float3 wetDir = reflect(wetEye, wetN);
                float3 wetSky = wetSkyReflection(wetWorldPos, wetDir, wetPuddleRoughness);
                outColor.xyz += wetSky * (wetFresnel(dot(wetN, -wetEye)) * wetPuddleReflection * wetS.puddle);
#ifdef GBUFFER_REFLECT
                float wetReflW = wetFresnel(dot(wetN, -wetEye)) * wetPuddleReflection * wetS.puddle;
                reflPartT += wetSky * wetReflW;
                reflPartW += wetReflW;
                reflPartRough = reflPartRough < 0.0 ? wetPuddleRoughness : min(reflPartRough, wetPuddleRoughness);
#endif
            }
            if (cWetnessDebug)
                outColor.xyz = float3(wetS.wet, wetS.exposure, wetS.puddle);
            if (cWetnessPuddles)
            {
                // Task 0095: a debug view of the puddle map (the setting `wetness puddle debug`).
                if (puddleDebugMode() != 0u)
                    outColor.xyz = puddleDebugColour(wetPm);
            }
        }
        if (cCoverDebug)
            outColor.xyz = float3(coverS.amount, coverS.upwardness, coverS.mask);
    }
    else
    {
#ifdef GBUFFER_SUN
        sunPartColour = contactSunPart(outColor.xyz, sunLightRaw, vertexColor, 1.0);
#endif
        outColor *= materialTermsAmbient(ambientLight, diffuseLight, vertexColor);
        if (cPerPixel)
            outColor.xyz += specularColor * specularLight * specularMask;
    }
#else
    // The same lighting terms as materialTerms when nothing changed the ambient.
#ifdef GBUFFER_SUN
    sunPartColour = contactSunPart(outColor.xyz, sunLightRaw, vertexColor, 1.0);
#endif
    outColor *= materialTermsAmbient(ambientLight, diffuseLight, vertexColor);
#endif
#else
#ifdef PBR_LIT
    {
        // Metals have no diffuse (and tint their specular with the base colour); see the GLSL for `physical`.
        float pbrNoV = max(dot(viewNormal, -normalize(input.io.viewPos)), 1e-3);
#ifdef PBR_PHYSICAL
        float3 pbrKd = float3(1.0) - pbrFresnel(pbrNoV, pbrF0);
        float pbrDiffuseScale = (1.0 - pbrLit.metalness) * dot(pbrKd, float3(1.0 / 3.0));
        float pbrAmbientScale = (1.0 - pbrLit.metalness) * pbrLit.occlusion;
        float pbrSpecularScale = 1.0;
#else
        float pbrDiffuseScale = 1.0 - pbrLit.metalness;
        float pbrAmbientScale = pbrDiffuseScale;
        float pbrSpecularScale = max(clamp((pbrLit.reflectance - 0.5) * 2.0, 0.0, 1.0), pbrLit.metalness);
#endif
#ifdef GBUFFER_AMBIENT
        // The part of the colour that ambient light makes, as materialTermsScaled adds it.
        ambientPart = outColor.xyz * (ambientLight * getAmbient(vertexColor) * pbrAmbientScale);
#endif
#ifdef GBUFFER_SUN
        sunPartColour = contactSunPart(outColor.xyz, sunLightRaw, vertexColor, pbrDiffuseScale);
#endif
        outColor *= materialTermsScaled(ambientLight, diffuseLight, vertexColor, pbrAmbientScale, pbrDiffuseScale);
        outColor.xyz += specularLight * (pbrSpecularScale * specularMask);
#ifdef GI
        // Baked reflection probes (task 0028, stage d), only where the surface reflects at all.
        if (giReflectionEnabled() && pbrSpecularScale > 0.0)
        {
            float3 reflWorldPos = mul(scene.invView, float4(input.io.viewPos, 1.0)).xyz;
            float3 reflWorldDir
                = mul((float3x3)scene.invView, reflect(normalize(input.io.viewPos), viewNormal));
            float2 reflAB = reflEnvBrdf(pbrLit.roughness, pbrNoV);
            float3 reflLight = giReflection(reflWorldPos, reflWorldDir, pbrLit.roughness, scene.ambient.xyz);
#ifdef PBR_PHYSICAL
            float reflScale = pbrSpecularScale * specularMask * pbrLit.occlusion;
#else
            float reflScale = pbrSpecularScale * specularMask;
#endif
#ifdef GI_SKY
            // The sky image lights a surface only as far as it sees the sky in the mirror direction, and a rough
            // dielectric gets little of it (skyReflectionFactor); interior probes are unchanged.
            if (giReflectionIsSkyEnvironment())
                reflScale *= skyReflectionFactor(skyReflVisibility, skyDataWeight, pbrLit.roughness, pbrLit.metalness);
#endif
            outColor.xyz += reflLight * (pbrF0 * reflAB.x + float3(reflAB.y)) * reflScale;
#ifdef GBUFFER_REFLECT
            reflPartT += reflLight * (pbrF0 * reflAB.x + float3(reflAB.y)) * reflScale;
            reflPartW += dot((pbrF0 * reflAB.x + float3(reflAB.y)) * reflScale, float3(1.0 / 3.0));
            reflPartRough = pbrLit.roughness;
#endif
        }
#endif
#ifdef WET_LIT
        if (wetS.puddle > 0.0)
        {
            // The sky in the puddle (task 0037).
            float3 wetEye = mul((float3x3)scene.invView, normalize(input.io.viewPos));
            float3 wetN = mul((float3x3)scene.invView, viewNormal);
            float3 wetDir = reflect(wetEye, wetN);
            float3 wetSky = wetSkyReflection(wetWorldPos, wetDir, wetPuddleRoughness);
            outColor.xyz += wetSky * (wetFresnel(dot(wetN, -wetEye)) * wetPuddleReflection * wetS.puddle);
#ifdef GBUFFER_REFLECT
            float wetReflW = wetFresnel(dot(wetN, -wetEye)) * wetPuddleReflection * wetS.puddle;
            reflPartT += wetSky * wetReflW;
            reflPartW += wetReflW;
            reflPartRough = reflPartRough < 0.0 ? wetPuddleRoughness : min(reflPartRough, wetPuddleRoughness);
#endif
        }
#ifdef WETNESS_DEBUG
        outColor.xyz = float3(wetS.wet, wetS.exposure, wetS.puddle);
#endif
#ifdef WETNESS_PUDDLES
        // Task 0095: a debug view of the puddle map (the setting `wetness puddle debug`).
        if (puddleDebugMode() != 0u)
            outColor.xyz = puddleDebugColour(wetPm);
#endif
#endif
#ifdef COVER_DEBUG
        outColor.xyz = float3(coverS.amount, coverS.upwardness, coverS.mask);
#endif
    }
#else
#if defined(GI) || defined(AMBIENT_CUBE)
#ifdef GBUFFER_SUN
    sunPartColour = contactSunPart(outColor.xyz, sunLightRaw, vertexColor, 1.0);
#endif
    outColor *= materialTermsAmbient(ambientLight, diffuseLight, vertexColor);
#else
#ifdef GBUFFER_SUN
    sunPartColour = contactSunPart(outColor.xyz, sunLightRaw, vertexColor, 1.0);
#endif
    outColor *= materialTerms(diffuseLight, vertexColor);
#endif
#ifdef PER_PIXEL_LIGHTING
    outColor.xyz += specularColor * specularLight * specularMask;
#endif
#endif
#endif

#if defined(NORMAL) && defined(MATERIAL)
    // Task 0427: an effect shape with Use_Falloff (a light shaft, a flame card; MWRender::SkyrimMaterial::effectFalloffMark
    // in the emissive alpha, the cone in the material's specular): its opacity follows how squarely the eye meets the
    // surface, so a shaft is clear at its edges. Twin: Render::EffectFalloff::opacity (components/render/effectfalloff.hpp).
    switch (colorMode) // a switch, not `colorMode == 3`: an expression over a specialization constant is refused
    {
        case 3:
            if (material.emissive.a > 5.5 && material.emissive.a < 6.5)
            {
                float falloffCos = abs(dot(normalize(input.io.viewNormal), normalize(input.io.viewPos)));
                float falloffT = smoothstep(material.specular.y, material.specular.x, falloffCos);
                outColor.a *= lerp(clamp(material.specular.w, 0.0, 1.0), min(material.specular.z, 1.0), falloffT);
            }
            // Task 0447: an effect shape with Effect_Lighting takes the scene's light (MWRender::SkyrimMaterial::
            // effectLightMark in the diffuse x, the influence in the diffuse y; an unlit effect never reads the diffuse
            // colour). The colour is multiplied by lerp(1, min(ambient + sun + point lights, 1), influence), so a web
            // is dim in a dark cave and unchanged in a lit place. Twin: Render::EffectLight::factor
            // (components/render/effectlight.hpp).
            if (material.diffuse.x > 1.5)
            {
                float3 effectSceneLight = min(ambientLight + diffuseLight, float3(1.0));
                outColor.xyz *= lerp(float3(1.0), effectSceneLight, clamp(material.diffuse.y, 0.0, 1.0));
            }
            break;
        default:
            break;
    }
#endif
#ifdef NORMAL
    if (object.envColor.w != 0)
        outColor.xyz += toLinearIfView(
            sceneEnv.Sample(float3(input.io.envUV, float(envIndex(scene.time)))).xyz * object.envColor.xyz);
#endif
#ifdef ENV_MAP
    float envLuma = 1.0;
#ifdef NORMAL
    float2 envTexCoordGen = envUV;
#else
    float2 envTexCoordGen = input.io.envUV;
#endif
    // The GLSL's bump map lines under BUMP_MAP and TEXCOORD are commented out.
    outColor.xyz += toLinearIfView(envMap.Sample(envTexCoordGen).xyz * envLuma);
#endif

#ifdef GLOW_MAP
    {
        float3 glow = glowMap.Sample(input.io.texCoord[glowUV]).xyz;
#ifdef MATERIAL
        // Task 0376 stage d: a game pack's External_Emittance shape (emissive alpha of size
        // MWRender::SkyrimMaterial::externalEmittanceMark) glows by the placement's emittance colour, held in the
        // material's specular colour, which nothing else of this shader reads.
        if (abs(material.emissive.a) > 2.0)
            glow *= material.specular.xyz;
#endif
        outColor.xyz += toLinearIfView(glow);
    }
#endif
#ifdef PRECIPITATION_LIT
    // Task 0040: a streak scatters the scene's light (see the GLSL). The texture colour stays.
    IF_BEGIN(cPrecipLit)
    outColor.xyz = toLinearIfView(diffuseMap.Sample(input.io.texCoord[diffuseUV].xy).xyz)
        * precipitationLight(input.io.viewPos, ambientLight);
    outColor.a *= precipFade(length(input.io.viewPos));
#ifdef GBUFFER_AMBIENT
    ambientPart = float3(0.0); // the streak's light is not the surface ambient that ambient occlusion would darken
#endif
#ifdef GBUFFER_SUN
    sunPartColour = float3(0.0);
#endif
    IF_END
#endif
    // Debug geometry (unlit colour mode 3) is not fogged, as the OSG build's debug shader was not.
    switch (colorMode)
    {
        case 3:
            break;
        default:
        {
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
#ifdef GBUFFER_AMBIENT
            // Fog keeps this share of the colour: the ambient part shrinks with it.
            ambientPart *= applyFog(float3(1.0), input.io.viewPos, input.fragCoord.xy, fogStart)
                - applyFog(float3(0.0), input.io.viewPos, input.fragCoord.xy, fogStart);
#endif
#ifdef GBUFFER_REFLECT
            {
                // The reflection and its weight keep the fog's share of the colour, as the ambient part does.
                float3 reflFogKeep = applyFog(float3(1.0), input.io.viewPos, input.fragCoord.xy, fogStart)
                    - applyFog(float3(0.0), input.io.viewPos, input.fragCoord.xy, fogStart);
                // Task 0404 stage 3: under `post` composition the haze comes after the scene; the term is taken out
                // with it.
                reflFogKeep *= aerialKeepAfterScene(input.io.viewPos, input.fragCoord.xy);
                reflPartT *= reflFogKeep;
                reflPartW *= dot(reflFogKeep, float3(1.0 / 3.0));
            }
#endif
#ifdef GBUFFER_SUN
            {
                // The sun's part keeps the fog's share of the colour, and the haze after the scene when the atmosphere
                // composes it later (task 0404), as the reflection does.
                float3 sunFogKeep = applyFog(float3(1.0), input.io.viewPos, input.fragCoord.xy, fogStart)
                    - applyFog(float3(0.0), input.io.viewPos, input.fragCoord.xy, fogStart);
                sunFogKeep *= aerialKeepAfterScene(input.io.viewPos, input.fragCoord.xy);
                sunPartColour *= sunFogKeep;
            }
#endif
            outColor.xyz = applyFog(outColor.xyz, input.io.viewPos, input.fragCoord.xy, fogStart);
            break;
        }
    }

#if defined(DEBUG_SHADOW) || defined(MODE_CONSTANTS)
    IF_BEGIN(cDebugShadow)
    outColor = debugShadow(outColor, input.fragCoord.xy);
    IF_END
#endif

#ifdef NORMAL
    if (object.alpha != 1)
    {
        int x = int(mod(input.fragCoord.x, 8.0));
        int y = int(mod(input.fragCoord.y, 8.0));
        float b = sceneEnv.Sample(float3(input.io.envUV, float(envIndex(scene.time)))).x;
        b = lerp(object.alpha, 1.0, b);
        float dither = dither8(x, y, b);
        if (dither == 0)
            discard;
    }
#endif
#ifdef SOFT_PARTICLE
    // OpenMW's calcSoftParticleFade without the view falloff (see the GLSL); only the main view has the depth copy.
    if (scene.groundcoverParams.w > 0.0)
    {
        float2 softCoord = input.fragCoord.xy / scene.resolution;
        float softSceneDepth = reflectDepthMap.Sample(softCoord).r;
        float3 softSceneViewPos = screenCoordToViewPos(softCoord, softSceneDepth, scene.invProjection).xyz;
#if defined(PARTICLE) || !defined(MATERIAL)
        float softFalloff = max(input.io.softParticleSize * 0.33, 0.0001);
        float softDelta = input.io.viewPos.z - softSceneViewPos.z;
        outColor.a *= 0.845 * pow(clamp(softDelta / softFalloff, 0.0, 1.0), 1.3);
#else
        float softDelta = input.io.viewPos.z - softSceneViewPos.z;
        // Task 0439: a Skyrim effect shape with Soft_Effect (SLSF1 bit 30; MWRender::SkyrimMaterial::makeMaterial puts the
        // shader's soft falloff depth, in game units, in the material's ambient alpha). Not a particle: its fade is
        // linear in the gap to the scene behind it. Twin: Render::EffectSoft::opacity (components/render/effectsoft.hpp).
        float softFalloff = max(material.ambient.a, 0.0001);
        outColor.a *= clamp(softDelta / softFalloff, 0.0, 1.0);
#endif
    }
#endif
#ifdef GBUFFER
#ifdef NORMAL
    output.normal = float4(viewNormal, 1.0);
#else
    output.normal = float4(0.0, 0.0, 1.0, 1.0);
#endif
    output.linearDepth = -input.io.viewPos.z;
#ifdef GBUFFER_AMBIENT
    output.ambientPart = float4(ambientPart, 1.0);
#endif
#ifdef GBUFFER_REFLECT
    output.reflectPart = float4(reflPartT, reflPartW);
#endif
#ifdef GBUFFER_SUN
    output.sunPart = float4(sunPartColour, 1.0);
#endif
#ifdef GBUFFER_MOTION
    output.motion = input.io.motion;
#endif
#ifdef GBUFFER_MATERIAL
#ifdef MATERIAL
    PbrSurface pbrOut = pbrSurfaceFrom(material.pbr, material.subsurface, pbrShininess, pbrSpecular);
#else
    PbrSurface pbrOut = pbrSurfaceFrom(float4(-1.0, 0.0, -1.0, 1.0), 0.0, pbrShininess, pbrSpecular);
#endif
#if defined(MATERIAL_MAP) && defined(TEXCOORD) && defined(MATERIAL)
#ifdef MODE_CONSTANTS
    if (cRmaos)
        pbrOut = pbrApplyMapRmaos(pbrOut, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset),
            MATERIAL_ROUGHNESS_SCALE);
    else
        pbrOut = pbrApplyMap(pbrOut, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset).rgb);
#elif defined(MATERIAL_MAP_RMAOS)
    pbrOut = pbrApplyMapRmaos(
        pbrOut, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset), MATERIAL_ROUGHNESS_SCALE);
#else
    pbrOut = pbrApplyMap(pbrOut, material.pbr, materialMap.Sample(input.io.texCoord[diffuseUV] + offset).rgb);
#endif
#endif
    output.normal.w = pbrOut.roughness;
#ifdef GBUFFER_REFLECT
    // Task 0393: the roughness the environment reflection was added at (wet and puddled surfaces are glossier).
    if (reflPartRough >= 0.0)
        output.normal.w = reflPartRough;
#endif
    output.materialValues = float4(pbrOut.metalness, pbrOut.reflectance, pbrOut.occlusion, pbrOut.subsurface);
#endif
#endif
#if defined(MATERIAL) && defined(ALPHA_TO_COVERAGE)
    // The coverage covers that share of the pixel's samples, as the hardware's alpha to coverage would (undithered).
    if (toCoverage)
    {
        int samples = int(scene.groundcoverParams.w);
        int covered = int(clamp(coverage, 0.0, 1.0) * float(samples) + 0.5);
        // A shift by 32 is undefined; 32 or more covered samples is the whole first mask word.
        output.sampleMask = covered >= 32 ? 0xffffffffu : (1u << uint(covered)) - 1u;
    }
#endif
    output.color = outColor;
    return output;
}
