#ifndef OPENMW_COMPONENTS_SETTINGS_CATEGORIES_RENDERING_H
#define OPENMW_COMPONENTS_SETTINGS_CATEGORIES_RENDERING_H

#include <string>

#include <components/settings/sanitizerimpl.hpp>
#include <components/settings/settingvalue.hpp>

namespace Settings
{
    // OpenEden (task 0023): groundwork for later rendering features. Everything is off by default, and off means the
    // renderer is exactly as it was.
    struct RenderingCategory : WithIndex
    {
        using WithIndex::WithIndex;

        SettingValue<bool> mGpuTiming{ mIndex, "Rendering", "gpu timing" };
        // Task 0363 (stage b): settings-driven defines of the Slang shaders become specialization constants.
        SettingValue<bool> mShaderConstants{ mIndex, "Rendering", "shader constants" };
        SettingValue<bool> mDeviceReport{ mIndex, "Rendering", "device report" };
        // 2026-11-09: a persistent VkPipelineCache under <user data>/openeden/shadercache.
        SettingValue<bool> mPipelineCache{ mIndex, "Rendering", "pipeline cache" };
        // Task 0054 (S0): extra columns in the frame stats file (memory, loaded cells, scene census).
        SettingValue<bool> mFrameCounters{ mIndex, "Rendering", "frame counters" };

        // Task 0025 (F2): the linear HDR path. Read at start.
        SettingValue<bool> mHdr{ mIndex, "Rendering", "hdr" };
        SettingValue<std::string> mHdrTonemap{ mIndex, "Rendering", "hdr tonemap" };
        SettingValue<float> mHdrExposure{ mIndex, "Rendering", "hdr exposure", makeClampSanitizerFloat(-8, 8) };
        SettingValue<bool> mHdrBloom{ mIndex, "Rendering", "hdr bloom" };
        SettingValue<float> mHdrBloomStrength{ mIndex, "Rendering", "hdr bloom strength",
            makeClampSanitizerFloat(0, 1) };

        // Task 0026 (F3): stored normals, depth and velocity. Read at start; needs `hdr`.
        SettingValue<bool> mGBuffer{ mIndex, "Rendering", "gbuffer" };
        SettingValue<std::string> mGBufferDebugView{ mIndex, "Rendering", "gbuffer debug view" };

        // Task 0027 (F4, R1): the material model and physically based lighting. Read at start; needs `hdr`.
        SettingValue<bool> mPbr{ mIndex, "Rendering", "pbr" };
        SettingValue<std::string> mPbrLook{ mIndex, "Rendering", "pbr look" };
        SettingValue<bool> mPbrMaterialMaps{ mIndex, "Rendering", "pbr material maps" };
        // Task 0386: multiple scattering energy compensation of the specular lobe, and micro shadows from the
        // material's own occlusion (read at start, need hdr and pbr).
        SettingValue<bool> mPbrEnergyCompensation{ mIndex, "Rendering", "pbr energy compensation" };
        SettingValue<bool> mMicroShadows{ mIndex, "Rendering", "micro shadows" };
        SettingValue<float> mMicroShadowStrength{ mIndex, "Rendering", "micro shadow strength" };

        // Task 0045: parallax occlusion mapping from the True PBR height files (`_p`). Read at start.
        SettingValue<bool> mParallax{ mIndex, "Rendering", "parallax" };
        SettingValue<std::string> mParallaxQuality{ mIndex, "Rendering", "parallax quality" };
        SettingValue<float> mParallaxScale{ mIndex, "Rendering", "parallax scale", makeClampSanitizerFloat(0, 4) };
        SettingValue<bool> mParallaxDiscardEdges{ mIndex, "Rendering", "parallax discard edges" };

        // Task 0049: the runtime texture downscaler. Sizes are texels on the longest side, 0 = no cap; read at start.
        SettingValue<int> mTextureMaxSize{ mIndex, "Rendering", "texture max size", makeClampSanitizerInt(0, 8192) };
        SettingValue<int> mTextureMaxSizeTerrain{ mIndex, "Rendering", "texture max size terrain",
            makeClampSanitizerInt(0, 8192) };
        SettingValue<int> mTextureMaxSizeObjects{ mIndex, "Rendering", "texture max size objects",
            makeClampSanitizerInt(0, 8192) };
        SettingValue<std::string> mTextureMemoryBudget{ mIndex, "Rendering", "texture memory budget" };
        SettingValue<bool> mTextureDownscaleReport{ mIndex, "Rendering", "texture downscale report" };

        // Task 0029 (R2): ambient occlusion from the stored depth and normals. Read at start; needs hdr, gbuffer and
        // pbr.
        SettingValue<bool> mAo{ mIndex, "Rendering", "ao" };
        SettingValue<float> mAoRadius{ mIndex, "Rendering", "ao radius", makeClampSanitizerFloat(8, 1000) };
        SettingValue<float> mAoStrength{ mIndex, "Rendering", "ao strength", makeClampSanitizerFloat(0, 4) };
        SettingValue<int> mAoSlices{ mIndex, "Rendering", "ao slices", makeClampSanitizerInt(1, 8) };
        SettingValue<int> mAoSteps{ mIndex, "Rendering", "ao steps", makeClampSanitizerInt(1, 16) };
        SettingValue<bool> mAoTerrain{ mIndex, "Rendering", "ao terrain" };
        // Task 0076: temporal accumulation of the occlusion. Read at start; needs ao.
        SettingValue<bool> mAoTemporal{ mIndex, "Rendering", "ao temporal" };
        SettingValue<float> mAoTemporalHistory{ mIndex, "Rendering", "ao temporal history",
            makeClampSanitizerFloat(0.5f, 0.98f) };
        SettingValue<float> mAoTemporalClamp{ mIndex, "Rendering", "ao temporal clamp", makeClampSanitizerFloat(0, 4) };
        SettingValue<std::string> mAoTemporalDebug{ mIndex, "Rendering", "ao temporal debug" };

        // Task 0364d1: the physical atmosphere (sky and aerial perspective from LUTs). Read at start; needs hdr (the
        // aerial perspective on the scene also needs gbuffer).
        SettingValue<bool> mPhysicalAtmosphere{ mIndex, "Rendering", "physical atmosphere" };
        SettingValue<float> mPhysicalAtmosphereScale{ mIndex, "Rendering", "physical atmosphere scale",
            makeClampSanitizerFloat(1, 200) };
        SettingValue<float> mPhysicalAtmosphereIntensity{ mIndex, "Rendering", "physical atmosphere intensity",
            makeClampSanitizerFloat(0, 100) };
        SettingValue<float> mPhysicalAtmosphereHaze{ mIndex, "Rendering", "physical atmosphere haze",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<bool> mPhysicalAtmosphereAerial{ mIndex, "Rendering", "physical atmosphere aerial perspective" };
        // Task 0404 (stage D3): where the physical atmosphere's haze is applied: "forward" (in every opaque, terrain
        // and water fragment shader, the default since stage 6) or "post" (a pass after the scene). Read at start.
        SettingValue<std::string> mAtmosphereComposition{ mIndex, "Rendering", "atmosphere composition" };
        // Task 0404 (stage 2): "none" or "depth", a debug view of the distance the haze uses. Read at start.
        SettingValue<std::string> mAtmosphereDebug{ mIndex, "Rendering", "atmosphere debug" };
        // Task 0388 (stage D7): near-scene exponential height fog in the physical atmosphere's apply pass. Read at
        // start; needs physical atmosphere with aerial perspective.
        SettingValue<bool> mHeightFog{ mIndex, "Rendering", "height fog" };
        SettingValue<float> mHeightFogDensity{ mIndex, "Rendering", "height fog density",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<float> mHeightFogHeight{ mIndex, "Rendering", "height fog height",
            makeClampSanitizerFloat(50, 20000) };
        // Task 0378 (stage D2): the sun's disc takes its colour, brightness and size from the physical atmosphere. Read
        // at start; needs physical atmosphere and procedural sun.
        SettingValue<bool> mPhysicalSun{ mIndex, "Rendering", "physical sun" };
        // Stage 2: the sun's light on the world takes the air's hue.
        SettingValue<bool> mPhysicalSunLight{ mIndex, "Rendering", "physical sun light" };
        // Task 0419 (stage D4): the volumetric clouds are lit from the physical atmosphere (needs volumetric clouds and
        // the physical atmosphere with its aerial perspective).
        SettingValue<bool> mCloudsUnified{ mIndex, "Rendering", "clouds unified" };
        SettingValue<float> mCloudsUnifiedHaze{ mIndex, "Rendering", "clouds unified haze",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<float> mPhysicalSunSize{ mIndex, "Rendering", "physical sun size",
            makeClampSanitizerFloat(1, 40) };
        SettingValue<float> mPhysicalSunIntensity{ mIndex, "Rendering", "physical sun intensity",
            makeClampSanitizerFloat(1, 100) };

        // Task 0364a: automatic exposure (scene luminance histogram, adaptation over time). Read at start; needs hdr.
        SettingValue<bool> mAutoExposure{ mIndex, "Rendering", "auto exposure" };
        SettingValue<float> mAutoExposureKey{ mIndex, "Rendering", "auto exposure key",
            makeClampSanitizerFloat(0.01f, 2) };
        SettingValue<float> mAutoExposureMin{ mIndex, "Rendering", "auto exposure min",
            makeClampSanitizerFloat(-10, 10) };
        SettingValue<float> mAutoExposureMax{ mIndex, "Rendering", "auto exposure max",
            makeClampSanitizerFloat(-10, 10) };
        SettingValue<float> mAutoExposureSpeedUp{ mIndex, "Rendering", "auto exposure speed up",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<float> mAutoExposureSpeedDown{ mIndex, "Rendering", "auto exposure speed down",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<float> mAutoExposureLowPercentile{ mIndex, "Rendering", "auto exposure low percentile",
            makeClampSanitizerFloat(0, 0.5f) };
        SettingValue<float> mAutoExposureHighlightPercentile{ mIndex, "Rendering", "auto exposure highlight percentile",
            makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mAutoExposureHighlightWhite{ mIndex, "Rendering", "auto exposure highlight white",
            makeClampSanitizerFloat(0.1f, 16) };
        SettingValue<float> mAutoExposureHighPercentile{ mIndex, "Rendering", "auto exposure high percentile",
            makeClampSanitizerFloat(0.5f, 1) };

        // Task 0380: depth of field (thin lens, gather blur of the HDR scene). Read at start; needs hdr and gbuffer.
        SettingValue<bool> mDepthOfField{ mIndex, "Rendering", "depth of field" };
        SettingValue<float> mDepthOfFieldFocusDistance{ mIndex, "Rendering", "depth of field focus distance",
            makeClampSanitizerFloat(0, 100000) };
        SettingValue<float> mDepthOfFieldFocalLength{ mIndex, "Rendering", "depth of field focal length",
            makeClampSanitizerFloat(10, 400) };
        SettingValue<float> mDepthOfFieldFNumber{ mIndex, "Rendering", "depth of field f number",
            makeClampSanitizerFloat(0.7f, 32) };
        SettingValue<float> mDepthOfFieldMaxBlur{ mIndex, "Rendering", "depth of field max blur",
            makeClampSanitizerFloat(0, 10) };
        SettingValue<int> mDepthOfFieldTaps{ mIndex, "Rendering", "depth of field taps", makeClampSanitizerInt(8, 64) };
        SettingValue<float> mDepthOfFieldFocusSpeed{ mIndex, "Rendering", "depth of field focus speed",
            makeClampSanitizerFloat(0, 50) };

        // Task 0393: screen-space reflections replace the environment reflection of glossy and wet surfaces by what the
        // picture shows in the mirror direction. Read at start; needs hdr, gbuffer and pbr. Distances are game units.
        SettingValue<bool> mSsr{ mIndex, "Rendering", "screen space reflections" };
        SettingValue<float> mSsrStrength{ mIndex, "Rendering", "ssr strength", makeClampSanitizerFloat(0, 8) };
        SettingValue<float> mSsrMaxDistance{ mIndex, "Rendering", "ssr max distance",
            makeClampSanitizerFloat(100, 100000) };
        SettingValue<float> mSsrMaxRoughness{ mIndex, "Rendering", "ssr max roughness",
            makeClampSanitizerFloat(0.05f, 1) };
        SettingValue<float> mSsrThickness{ mIndex, "Rendering", "ssr thickness", makeClampSanitizerFloat(1, 400) };
        SettingValue<int> mSsrSteps{ mIndex, "Rendering", "ssr steps", makeClampSanitizerInt(8, 128) };

        // Task 0400: capsule shadows, soft ambient occlusion from capsules that stand in for nearby people. Read at
        // start; needs hdr and gbuffer. The strength is how much of the colour the occlusion takes where it is 1.
        SettingValue<bool> mCapsuleShadows{ mIndex, "Rendering", "capsule shadows" };
        SettingValue<float> mCapsuleShadowStrength{ mIndex, "Rendering", "capsule shadow strength",
            makeClampSanitizerFloat(0, 1) };
        // Task 0416: contact shadows, the sun's light taken out of a pixel when a short ray toward the sun passes
        // behind a nearby surface of the picture. Read at start; needs hdr, gbuffer and pbr (the sun output follows the
        // material output). Length and thickness are game units.
        SettingValue<bool> mContactShadows{ mIndex, "Rendering", "contact shadows" };
        SettingValue<float> mContactShadowStrength{ mIndex, "Rendering", "contact shadow strength",
            makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mContactShadowLength{ mIndex, "Rendering", "contact shadow length",
            makeClampSanitizerFloat(1, 500) };
        SettingValue<float> mContactShadowThickness{ mIndex, "Rendering", "contact shadow thickness",
            makeClampSanitizerFloat(0.5f, 100) };
        SettingValue<int> mContactShadowSteps{ mIndex, "Rendering", "contact shadow steps",
            makeClampSanitizerInt(4, 64) };
        // Task 0401: the dynamic cubemap. A reflection probe captured at the camera while the game runs (rays through
        // the physics world, a few hundred a frame) replaces the sky-colours-only environment outdoors and fills
        // interiors that have no baked probes. Read at start; needs gi or gi exterior (the reflection buffer).
        // Distances are game units.
        SettingValue<bool> mDynamicCubemap{ mIndex, "Rendering", "dynamic cubemap" };
        SettingValue<int> mDynamicCubemapResolution{ mIndex, "Rendering", "dynamic cubemap resolution",
            makeClampSanitizerInt(8, 64) };
        SettingValue<int> mDynamicCubemapRays{ mIndex, "Rendering", "dynamic cubemap rays per frame",
            makeClampSanitizerInt(16, 4096) };
        SettingValue<float> mDynamicCubemapAlbedo{ mIndex, "Rendering", "dynamic cubemap albedo",
            makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mDynamicCubemapDistance{ mIndex, "Rendering", "dynamic cubemap distance",
            makeClampSanitizerFloat(500, 200000) };

        // Task 0381: motion blur (gather along the stored screen motion). Read at start; needs hdr and gbuffer.
        SettingValue<bool> mMotionBlur{ mIndex, "Rendering", "motion blur" };
        SettingValue<float> mMotionBlurShutter{ mIndex, "Rendering", "motion blur shutter",
            makeClampSanitizerFloat(0.5f, 50) };
        SettingValue<float> mMotionBlurMaxBlur{ mIndex, "Rendering", "motion blur max blur",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<int> mMotionBlurTaps{ mIndex, "Rendering", "motion blur taps", makeClampSanitizerInt(4, 32) };

        // Task 0383: lens effects (vignette, colour fringe, sun flare). Read at start; needs hdr. A strength of 0
        // leaves that effect out.
        SettingValue<bool> mLensEffects{ mIndex, "Rendering", "lens effects" };
        SettingValue<float> mLensVignette{ mIndex, "Rendering", "lens vignette", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mLensAberration{ mIndex, "Rendering", "lens aberration", makeClampSanitizerFloat(0, 5) };
        SettingValue<float> mLensFlare{ mIndex, "Rendering", "lens flare", makeClampSanitizerFloat(0, 3) };

        // Task 0412: a 3D colour grade (a .cube file in the VFS) applied at the display end of the tonemap, after the
        // image space grade. Empty = off. Read at start; needs hdr. The strength mixes the table with the identity (0
        // to 1).
        SettingValue<std::string> mColourGradeLut{ mIndex, "Rendering", "colour grade lut" };
        SettingValue<float> mColourGradeLutStrength{ mIndex, "Rendering", "colour grade lut strength",
            makeClampSanitizerFloat(0, 1) };

        // Task 0387: raindrops on the camera lens while it rains outdoors. Read at start; needs hdr.
        SettingValue<bool> mLensRaindrops{ mIndex, "Rendering", "lens raindrops" };
        SettingValue<float> mLensRaindropDensity{ mIndex, "Rendering", "lens raindrop density",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<float> mLensRaindropSize{ mIndex, "Rendering", "lens raindrop size",
            makeClampSanitizerFloat(0.25, 4) };

        // Task 0033 (R7): screen-space subsurface scattering on skin. Read at start; needs hdr, gbuffer and pbr. The
        // width is in game units.
        SettingValue<bool> mSss{ mIndex, "Rendering", "sss" };
        SettingValue<float> mSssStrength{ mIndex, "Rendering", "sss strength", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mSssWidth{ mIndex, "Rendering", "sss width", makeClampSanitizerFloat(0.1f, 10) };
        // Task 0075: temporal anti-aliasing. Read at start; needs hdr, gbuffer and a single-sampled scene. The history
        // weight is the share of the previous frame in the resolved colour; clipping is "variance" or "minmax"; debug
        // is "none", "weight", "reject" or "velocity".
        SettingValue<bool> mTaa{ mIndex, "Rendering", "taa" };
        SettingValue<float> mTaaSharpness{ mIndex, "Rendering", "taa sharpness", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mTaaJitterScale{ mIndex, "Rendering", "taa jitter scale", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mTaaHistory{ mIndex, "Rendering", "taa history", makeClampSanitizerFloat(0.5f, 0.98f) };
        SettingValue<std::string> mTaaClipping{ mIndex, "Rendering", "taa clipping" };
        SettingValue<float> mTaaClipGamma{ mIndex, "Rendering", "taa clip gamma", makeClampSanitizerFloat(0.5f, 4) };
        SettingValue<std::string> mTaaDebug{ mIndex, "Rendering", "taa debug" };
        // Task 0408: the scene is drawn at this fraction of the window (0.5 to 1) and resolved to the window's size by
        // one spatial pass; the GUI, the post effects and screenshots stay at the window's size. Read at start. Needs
        // hdr. 1 is the build before bit for bit. Sharpness is the resolve's contrast-limited sharpen (0 to 1).
        SettingValue<float> mRenderScale{ mIndex, "Rendering", "render scale", makeClampSanitizerFloat(0.5f, 1) };
        SettingValue<float> mRenderScaleSharpness{ mIndex, "Rendering", "render scale sharpness",
            makeClampSanitizerFloat(0, 1) };
        // Stage d: an offset added to the texture sampler's LOD bias log2(scale) below scale 1 (tuning, -2 to 2).
        SettingValue<float> mRenderScaleMipBias{ mIndex, "Rendering", "render scale mip bias",
            makeClampSanitizerFloat(-2, 2) };
        SettingValue<bool> mAtmosphere{ mIndex, "Rendering", "atmosphere" };
        SettingValue<std::string> mAtmosphereLook{ mIndex, "Rendering", "atmosphere look" };
        // Decision 0010 answer 4: the atmosphere's sun height follows the hour of the colour tables, not the drawn sun.
        SettingValue<bool> mSunFollowsColourTables{ mIndex, "Rendering", "sun follows colour tables" };
        // Task 0047: the sun as a computed disc (read at start; needs hdr and the Slang shader built): its size, its
        // HDR intensity and the strength of its glow.
        SettingValue<bool> mProceduralSun{ mIndex, "Rendering", "procedural sun" };
        SettingValue<float> mProceduralSunSize{ mIndex, "Rendering", "procedural sun size",
            makeClampSanitizerFloat(0.25f, 2.5f) };
        SettingValue<float> mProceduralSunIntensity{ mIndex, "Rendering", "procedural sun intensity",
            makeClampSanitizerFloat(1, 100) };
        SettingValue<float> mProceduralSunGlow{ mIndex, "Rendering", "procedural sun glow",
            makeClampSanitizerFloat(0, 4) };

        // Task 0028: ambient light from baked light probes. Read at start; needs hdr and pbr.
        SettingValue<bool> mGi{ mIndex, "Rendering", "gi" };
        SettingValue<float> mGiStrength{ mIndex, "Rendering", "gi strength", makeClampSanitizerFloat(0, 2) };
        // Stage d: scales the reflections of the baked reflection probes (0 turns them off), and draws the probes.
        SettingValue<float> mGiReflectionStrength{ mIndex, "Rendering", "gi reflection strength",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<bool> mGiDebug{ mIndex, "Rendering", "gi debug" };
        // The baker (openmw --bake-gi): rays per probe, bounces, probe spacing in game units, random seed, and how many
        // milliseconds of each frame it may use.
        SettingValue<int> mGiBakeRays{ mIndex, "Rendering", "gi bake rays", makeClampSanitizerInt(1, 65536) };
        SettingValue<int> mGiBakeBounces{ mIndex, "Rendering", "gi bake bounces", makeClampSanitizerInt(0, 8) };
        SettingValue<float> mGiBakeSpacing{ mIndex, "Rendering", "gi bake spacing", makeClampSanitizerFloat(16, 4096) };
        SettingValue<int> mGiBakeSeed{ mIndex, "Rendering", "gi bake seed", makeClampSanitizerInt(0, 2147483647) };
        // Reflection probes: the most to place, rays averaged per texel, and the map's width in texels (8, 16, 32 or
        // 64; other values are rounded down to one of these).
        SettingValue<int> mGiBakeReflectionProbes{ mIndex, "Rendering", "gi bake reflection probes",
            makeClampSanitizerInt(0, 16) };
        SettingValue<int> mGiBakeReflectionSamples{ mIndex, "Rendering", "gi bake reflection samples",
            makeClampSanitizerInt(1, 64) };
        SettingValue<int> mGiBakeReflectionResolution{ mIndex, "Rendering", "gi bake reflection resolution",
            makeClampSanitizerInt(8, 64) };
        SettingValue<int> mGiBakeBudget{ mIndex, "Rendering", "gi bake budget ms", makeClampSanitizerInt(1, 200) };
        // Task 0036: ambient light for exteriors from a baked field of how much sky each place sees, lit by the live
        // sky (read at start; needs hdr, pbr and atmosphere), its strength, and the baker (openmw --bake-gi-exterior):
        // rays per probe and the distance between columns in game units (rounded to a size that divides a cell).
        SettingValue<bool> mGiExterior{ mIndex, "Rendering", "gi exterior" };
        SettingValue<float> mGiExteriorStrength{ mIndex, "Rendering", "gi exterior strength",
            makeClampSanitizerFloat(0, 2) };
        // Task 0037: rain wetness (read at start; needs hdr and pbr): its strength, whether flat ground collects
        // puddles, the seconds of game time a soaked surface takes to dry, and a debug view of wetness and cover.
        SettingValue<bool> mWetness{ mIndex, "Rendering", "wetness" };
        SettingValue<float> mWetnessStrength{ mIndex, "Rendering", "wetness strength", makeClampSanitizerFloat(0, 1) };
        SettingValue<bool> mWetnessPuddles{ mIndex, "Rendering", "wetness puddles" };
        SettingValue<float> mWetnessDryTime{ mIndex, "Rendering", "wetness dry time",
            makeClampSanitizerFloat(1, 86400) };
        SettingValue<bool> mWetnessDebug{ mIndex, "Rendering", "wetness debug" };
        // Task 0095 (puddles v2, stage W-d): the terrain's puddles from the baked puddle map (read at start; needs
        // wetness and wetness puddles), their depth strength (it scales the water the rain supplies), the water the
        // rain supplies at full wetness and what the ground absorbs first (world units of depth), and a debug view
        // (off, capacity, level or cell).
        SettingValue<bool> mWetnessPuddleMap{ mIndex, "Rendering", "wetness puddle map" };
        SettingValue<float> mWetnessPuddleDepth{ mIndex, "Rendering", "wetness puddle depth",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<float> mWetnessPuddleSupply{ mIndex, "Rendering", "wetness puddle supply",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<float> mWetnessPuddleAbsorption{ mIndex, "Rendering", "wetness puddle absorption",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<std::string> mWetnessPuddleDebug{ mIndex, "Rendering", "wetness puddle debug" };
        // Task 0094 (weather plan, stage W0): log the weather state contract when it changes.
        SettingValue<bool> mWeatherStateDebug{ mIndex, "Rendering", "weather state debug" };
        // Task 0094 (weather plan, stage W1): better rain. Layers, splashes and the true wind direction are separate
        // switches (off); strength scales the number of drops; quality is low, medium or high.
        SettingValue<bool> mRainLayers{ mIndex, "Rendering", "rain layers" };
        SettingValue<bool> mRainSplashes{ mIndex, "Rendering", "rain splashes" };
        SettingValue<bool> mRainWindDirection{ mIndex, "Rendering", "rain wind direction" };
        SettingValue<float> mRainStrength{ mIndex, "Rendering", "rain strength", makeClampSanitizerFloat(0, 2) };
        SettingValue<std::string> mRainQuality{ mIndex, "Rendering", "rain quality" };
        SettingValue<bool> mWetnessPuddleStaticNoise{ mIndex, "Rendering", "wetness puddle static noise" };
        // Task 0095 (puddles v2, stage W-e): the topographic fallback, small shallow puddles in the fine dips of ground
        // the puddle map found no pit on (needs `wetness puddle map`), and its strength.
        SettingValue<bool> mWetnessPuddleTopographic{ mIndex, "Rendering", "wetness puddle topographic" };
        SettingValue<float> mWetnessPuddleTopographicStrength{ mIndex, "Rendering",
            "wetness puddle topographic strength", makeClampSanitizerFloat(0, 2) };
        // Task 0390 (Community Shaders parity, stage F1): Skyrim grass lit like the ground under it (needs `neutral
        // grass`).
        SettingValue<bool> mGrassLighting{ mIndex, "Rendering", "grass lighting" };
        // Task 0399 (Community Shaders parity, stage F2): Skyrim grass bends away from the nearest actors and the
        // player (needs `neutral grass`). The strength multiplies the lean and the press (0 to 2).
        SettingValue<bool> mGrassCollision{ mIndex, "Rendering", "grass collision" };
        SettingValue<float> mGrassCollisionStrength{ mIndex, "Rendering", "grass collision strength",
            makeClampSanitizerFloat(0, 2) };
        // Task 0095 (puddles v2, stage W-b): what `openmw --bake-puddles` reads. Texel spacing in world units, the
        // maximum puddle depth in world units, the smallest pond a pit may have (texels), how far along the water's
        // path ground still counts as the pit's catchment (world units), the cells of halo the baker looks at round a
        // cell, and whether static surfaces are captured (stage W-c; true is refused until then).
        SettingValue<int> mPuddleBakeSpacing{ mIndex, "Rendering", "puddle bake spacing",
            makeClampSanitizerInt(8, 128) };
        SettingValue<float> mPuddleBakeCapacityCap{ mIndex, "Rendering", "puddle bake capacity cap",
            makeClampSanitizerFloat(0.0625f, 15.9375f) };
        SettingValue<int> mPuddleBakeMinArea{ mIndex, "Rendering", "puddle bake min area",
            makeClampSanitizerInt(1, 4096) };
        SettingValue<int> mPuddleBakeCatchmentRadius{ mIndex, "Rendering", "puddle bake catchment radius",
            makeClampSanitizerInt(0, 1000000) };
        SettingValue<int> mPuddleBakeHalo{ mIndex, "Rendering", "puddle bake halo", makeClampSanitizerInt(0, 4) };
        SettingValue<bool> mPuddleBakeStatics{ mIndex, "Rendering", "puddle bake statics" };
        // Also measure (and log) the catchment ratios without the distance bound: a report that costs a flow
        // accumulation per cell and changes nothing in the pack.
        SettingValue<bool> mPuddleBakeStatistics{ mIndex, "Rendering", "puddle bake statistics" };
        // Task 0039: snow and ash cover (read at start; needs hdr and pbr): its strength, the seconds of game time it
        // takes to build up while it snows or ash falls and to melt after, and a debug view of cover and upwardness.
        SettingValue<bool> mCover{ mIndex, "Rendering", "cover" };
        SettingValue<float> mCoverStrength{ mIndex, "Rendering", "cover strength", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mCoverBuildTime{ mIndex, "Rendering", "cover build time",
            makeClampSanitizerFloat(1, 86400) };
        SettingValue<float> mCoverMeltTime{ mIndex, "Rendering", "cover melt time",
            makeClampSanitizerFloat(1, 864000) };
        SettingValue<bool> mCoverDebug{ mIndex, "Rendering", "cover debug" };
        // Task 0038: lit clouds (read at start; needs hdr), their look (`lit` or `flat`), and cloud shadows on the
        // ground (read at start; needs hdr and atmosphere), their strength and a debug view of the shadow mask.
        SettingValue<bool> mClouds{ mIndex, "Rendering", "clouds" };
        SettingValue<std::string> mCloudsLook{ mIndex, "Rendering", "clouds look" };
        SettingValue<bool> mCloudShadows{ mIndex, "Rendering", "cloud shadows" };
        SettingValue<float> mCloudShadowStrength{ mIndex, "Rendering", "cloud shadow strength",
            makeClampSanitizerFloat(0, 1) };
        SettingValue<bool> mCloudShadowDebug{ mIndex, "Rendering", "cloud shadow debug" };
        // Task 0040: lit rain and snow (read at start; needs hdr), lightning as light (needs hdr), its strength (the
        // brightness of a flash can never pass the cap in components/render/lightningmath.hpp) and a test aid that
        // holds one flash at a given age in seconds (-1: off), and the sun's glow in haze (needs hdr and atmosphere),
        // its strength and a debug view.
        SettingValue<bool> mPrecipitationLighting{ mIndex, "Rendering", "precipitation lighting" };
        SettingValue<bool> mLightning{ mIndex, "Rendering", "lightning" };
        SettingValue<float> mLightningStrength{ mIndex, "Rendering", "lightning strength",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<float> mLightningDebugAge{ mIndex, "Rendering", "lightning debug age",
            makeClampSanitizerFloat(-1, 10) };
        SettingValue<bool> mSunGlow{ mIndex, "Rendering", "sun glow" };
        SettingValue<float> mSunGlowStrength{ mIndex, "Rendering", "sun glow strength", makeClampSanitizerFloat(0, 2) };
        SettingValue<bool> mSunGlowDebug{ mIndex, "Rendering", "sun glow debug" };
        // OpenEden (task 0041): the volumetric fog.
        SettingValue<bool> mVolumetrics{ mIndex, "Rendering", "volumetrics" };
        SettingValue<std::string> mVolumetricsQuality{ mIndex, "Rendering", "volumetrics quality" };
        SettingValue<float> mVolumetricsDensity{ mIndex, "Rendering", "volumetrics density",
            makeClampSanitizerFloat(0, 8) };
        SettingValue<float> mVolumetricsAnisotropy{ mIndex, "Rendering", "volumetrics anisotropy",
            makeClampSanitizerFloat(-0.95f, 0.95f) };
        SettingValue<bool> mVolumetricsTemporal{ mIndex, "Rendering", "volumetrics temporal" };
        SettingValue<bool> mVolumetricsDebug{ mIndex, "Rendering", "volumetrics debug" };
        // OpenEden (task 0042): ray-marched volumetric clouds (read at start; need hdr and atmosphere).
        SettingValue<bool> mVolumetricClouds{ mIndex, "Rendering", "volumetric clouds" };
        SettingValue<std::string> mVolumetricCloudsQuality{ mIndex, "Rendering", "volumetric clouds quality" };
        SettingValue<float> mVolumetricCloudsCoverageScale{ mIndex, "Rendering", "volumetric clouds coverage scale",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<float> mVolumetricCloudsDensity{ mIndex, "Rendering", "volumetric clouds density",
            makeClampSanitizerFloat(0, 4) };
        SettingValue<bool> mVolumetricCloudsShadows{ mIndex, "Rendering", "volumetric clouds shadows" };
        SettingValue<std::string> mVolumetricCloudsDebug{ mIndex, "Rendering", "volumetric clouds debug" };
        // OpenEden (task 0042, follow-up of 2026-11-05): clouds to the horizon, a curved layer and less repetition. All
        // off by default.
        SettingValue<bool> mVolumetricCloudsHorizon{ mIndex, "Rendering", "volumetric clouds horizon" };
        SettingValue<bool> mVolumetricCloudsCurved{ mIndex, "Rendering", "volumetric clouds curved layer" };
        SettingValue<float> mVolumetricCloudsPlanetRadius{ mIndex, "Rendering", "volumetric clouds planet radius",
            makeClampSanitizerFloat(100, 1000000) };
        SettingValue<bool> mVolumetricCloudsVariety{ mIndex, "Rendering", "volumetric clouds variety" };
        // OpenEden (task 0094 stage W2): storm clouds on the volumetric layer.
        SettingValue<bool> mStormClouds{ mIndex, "Rendering", "storm clouds" };
        SettingValue<bool> mStormCloudsAnvil{ mIndex, "Rendering", "storm clouds anvil" };
        SettingValue<float> mStormCloudsStrength{ mIndex, "Rendering", "storm clouds strength",
            makeClampSanitizerFloat(0, 1) };
        // OpenEden (task 0094 stage W4): the storm parameters, wetness and cover follow one eased transition factor.
        // Task 0094 (weather plan, stage W6): the preset (vanilla, enhanced, dramatic) that selects the settings above
        // and below as defaults (components/settings/weatherlook.hpp); read again at start for the tier rules.
        SettingValue<std::string> mWeatherLook{ mIndex, "Rendering", "weather look" };
        SettingValue<bool> mWeatherSmoothTransitions{ mIndex, "Rendering", "weather smooth transitions" };
        // OpenEden (task 0094 stage W5): ash, blight and blizzard on the volumetric layer (red-brown tint), the storm
        // haze in the volumetric fog, and the rainbow after rain.
        SettingValue<bool> mStormCloudsAsh{ mIndex, "Rendering", "storm clouds ash" };
        SettingValue<bool> mStormHaze{ mIndex, "Rendering", "storm haze" };
        SettingValue<bool> mRainbow{ mIndex, "Rendering", "rainbow" };
        SettingValue<float> mRainbowIntensity{ mIndex, "Rendering", "rainbow intensity",
            makeClampSanitizerFloat(0, 2) };
        // OpenEden (task 0094 stage W3): visible lightning on top of `lightning` (task 0040).
        SettingValue<bool> mLightningClouds{ mIndex, "Rendering", "lightning clouds" };
        SettingValue<bool> mLightningBolts{ mIndex, "Rendering", "lightning bolts" };
        SettingValue<std::string> mLightningBoltDetail{ mIndex, "Rendering", "lightning bolt detail" };
        SettingValue<bool> mLightningThunderDelay{ mIndex, "Rendering", "lightning thunder delay" };
        SettingValue<int> mLightningDebugDistance{ mIndex, "Rendering", "lightning debug distance",
            makeClampSanitizerInt(0, 3) };
        // OpenEden (task 0167): Morrowind's moons drawn (their phase pictures were black on the night sky).
        SettingValue<bool> mLitMoons{ mIndex, "Rendering", "lit moons" };
        // OpenEden (task 0079): the cirrus layer (read at start; needs hdr and atmosphere).
        SettingValue<bool> mAurora{ mIndex, "Rendering", "aurora" };
        SettingValue<float> mAuroraIntensity{ mIndex, "Rendering", "aurora intensity", makeClampSanitizerFloat(0, 2) };
        // Task 0391 (stage G1): the water's soft shore and caustics (water/water.frag.slang). Read when the shader
        // settings are made.
        SettingValue<bool> mWaterShore{ mIndex, "Rendering", "water shore" };
        SettingValue<float> mWaterShoreFade{ mIndex, "Rendering", "water shore fade",
            makeClampSanitizerFloat(1, 4000) };
        // Task 0394 (stage C4): the terrain's anti-tiling (terrain/terrain.frag.slang).
        SettingValue<bool> mTerrainVariation{ mIndex, "Rendering", "terrain variation" };
        SettingValue<float> mTerrainVariationStrength{ mIndex, "Rendering", "terrain variation strength",
            makeClampSanitizerFloat(0, 1) };
        // Task 0397 (stage C5): translucency of thin foliage (default/default.frag.slang). Read at start.
        SettingValue<bool> mTranslucency{ mIndex, "Rendering", "translucency" };
        SettingValue<float> mTranslucencyStrength{ mIndex, "Rendering", "translucency strength",
            makeClampSanitizerFloat(0, 2) };
        // Task 0413 (stage F4): the sun through a grass blade, per pixel and shadowed (needs `neutral grass`). Read at
        // start.
        SettingValue<bool> mGrassTransmission{ mIndex, "Rendering", "grass transmission" };
        SettingValue<float> mGrassTransmissionStrength{ mIndex, "Rendering", "grass transmission strength",
            makeClampSanitizerFloat(0, 2) };
        SettingValue<bool> mWaterCaustics{ mIndex, "Rendering", "water caustics" };
        // Task 0398 (stage G2): the water's depth look.
        SettingValue<bool> mWaterDepthLook{ mIndex, "Rendering", "water depth look" };
        SettingValue<float> mWaterDepthLookStrength{ mIndex, "Rendering", "water depth look strength",
            makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mWaterClarity{ mIndex, "Rendering", "water clarity", makeClampSanitizerFloat(0.1f, 10) };
        SettingValue<float> mWaterCausticsStrength{ mIndex, "Rendering", "water caustics strength",
            makeClampSanitizerFloat(0, 8) };
        SettingValue<bool> mCirrus{ mIndex, "Rendering", "cirrus" };
        SettingValue<float> mCirrusCoverage{ mIndex, "Rendering", "cirrus coverage", makeClampSanitizerFloat(0, 2) };
        SettingValue<float> mCirrusOpacity{ mIndex, "Rendering", "cirrus opacity", makeClampSanitizerFloat(0, 1.5) };
        SettingValue<float> mCirrusAltitude{ mIndex, "Rendering", "cirrus altitude", makeClampSanitizerFloat(6, 12) };
        SettingValue<float> mCirrusWindScale{ mIndex, "Rendering", "cirrus wind scale",
            makeClampSanitizerFloat(0, 20) };
        SettingValue<std::string> mCirrusQuality{ mIndex, "Rendering", "cirrus quality" };
        SettingValue<std::string> mCirrusDebug{ mIndex, "Rendering", "cirrus debug" };
        SettingValue<int> mGiBakeSkyRays{ mIndex, "Rendering", "gi bake sky rays", makeClampSanitizerInt(1, 65536) };
        SettingValue<float> mGiBakeSkySpacing{ mIndex, "Rendering", "gi bake sky spacing",
            makeClampSanitizerFloat(128, 2048) };
    };
}

#endif
