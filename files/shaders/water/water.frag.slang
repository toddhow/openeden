// The water's fragment stage, in Slang (task 0072, water family): the twin of water/main.frag. It must declare what the
// GLSL declares with the same defines (checked by SlangPermutations); the define sets are BUMP_MAP with the
// shadow.settings defines (water/main.frag.sets). The statements follow the GLSL one for one; change both together,
// and components/render/watermath.hpp for the far fade of the ripples (task 0068), whose constants a test reads back
// from both files. GLSL's dFdx is ddx, mix is lerp, a row vector times a matrix is mul(v, m).
import glsl;

import lib.inout;
import lib.light.pointspecular;
#include "lib/material/bindings.slang"
#include "lib/material/descriptors_frag.slang"
import lib.view.fog;
import lib.view.linear;
import lib.view.reflect;
import lib.view.scene;
import lib.view.screencoord;
import lib.view.shadow;
import water.fresnel;
import water.rainripples;

struct FragmentInput
{
    CommonInout io;
    float4 fragCoord : SV_Position;
};

// OpenEden (task 0391, stage G1): the soft shore and the caustics. 0 means off; the values are
// settingsConstantTable's (components/resource/shadersettings.cpp). The C++ twin of the shore fade is
// components/render/watershore.hpp.
[vk::constant_id(1110)] const float cWaterShore = 0.0;
[vk::constant_id(1111)] const float cWaterCaustics = 0.0;
// OpenEden (task 0398, stage G2): the water's depth look. cWaterDepthLook is the share (0 = off, 1 = all), cWaterClarity
// scales how fast the light dies in the water (1 = the defaults below, which are ours, chosen from frames). The C++ twin is
// components/render/watershore.hpp (shallowKeep, transmittance).
[vk::constant_id(1113)] const float cWaterDepthLook = 0.0;
[vk::constant_id(1114)] const float cWaterClarity = 1.0;

// Extinction per world unit of path (1 unit is 1.43 cm), red first: Beer-Lambert, exp(-sigma * path * clarity).
static const float3 waterSigma = float3(0.0030, 0.00075, 0.00035);
static const float shallowDepth = 140.0; // vertical depth (world units) below which the ripples and the refraction calm down
static const float shallowRipple = 0.2; // the share of the ripple slope and refraction offset kept at the waterline

static const float causticScale = 110.0; // world units per tile of the pattern (about 1.5 m)
static const float causticDepthFalloff = 450.0; // view distance in the water over which caustics fade out
static const float causticFadeFar = 2500.0; // the pattern is gone at 2.5 times this distance
static const float causticFadeNear = 1000.0;

// A tileable caustic pattern, the sum of a few warped sine layers (the idea is a common one, written here for the game).
float causticPattern(float2 worldXY, float time)
{
    const float tau = 6.28318530718;
    float2 p = frac(worldXY / causticScale) * tau - 250.0;
    float2 i = p;
    float c = 1.0;
    const float inten = 0.005;
    for (int n = 0; n < 4; ++n)
    {
        float t = time * 0.5 * (1.0 - 3.5 / float(n + 1));
        i = p + float2(cos(t - i.x) + sin(t + i.y), sin(t - i.y) + cos(t + i.x));
        c += 1.0 / length(float2(p.x / (sin(i.x + t) / inten), p.y / (cos(i.y + t) / inten)));
    }
    c /= 4.0;
    c = 1.17 - pow(c, 1.4);
    return clamp(pow(abs(c), 8.0), 0.0, 1.5);
}

// How much of the surface to keep where the scene behind it is `thickness` away (the shore's smoothstep).
float shoreKeep(float thickness, float fade)
{
    float t = clamp(thickness / fade, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// Vertical depth of the water at this pixel -> 0 at the waterline, 1 from shallowDepth down (a smoothstep).
float shallowKeep(float verticalDepth)
{
    float t = clamp(verticalDepth / shallowDepth, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// OpenEden (task 0403): the look of the water type of this cell surface, from the three floats the vertex stage passes
// in `pointLightDiffuse` (components/render/waterlook.hpp: each is an integer below 2^19, rounded back here). None
// (all 0) for the infinite plane and for a surface with no look.
struct WaterTypeLook
{
    bool present;
    float3 shallow;
    float3 deep;
    float extinctionScale;
};

WaterTypeLook decodeWaterLook(float3 packed)
{
    uint a = uint(max(packed.x, 0.0) + 0.5);
    uint b = uint(max(packed.y, 0.0) + 0.5);
    uint c = uint(max(packed.z, 0.0) + 0.5);
    uint code = ((a >> 16) & 7u) | (((b >> 16) & 7u) << 3) | (((c >> 16) & 3u) << 6);
    WaterTypeLook look;
    look.present = code != 0u;
    look.deep = float3(float(a & 255u), float((a >> 8) & 255u), float(b & 255u)) / 255.0;
    look.shallow = float3(float((b >> 8) & 255u), float(c & 255u), float((c >> 8) & 255u)) / 255.0;
    // The clarity code, 1 to 255, on a log2 scale from 0.25 to 4 (waterlook.hpp: kMinScale, kMaxScale).
    look.extinctionScale = exp2(-2.0 + 4.0 * (float(max(code, 1u)) - 1.0) / 254.0);
    return look;
}

// How much brighter than the shared water the typed water's body colour is lit: the colours of the game's water types
// are dark by themselves (they are drawn with the surface's reflection added); ours, chosen from frames.
static const float typedBodyGain = 1.0;

static const float shininess = 255;

static const float3 waterColorDeep = float3(0.05, 0.3, 0.5);

static const float waveChoppyness = 0.2;
static const float waveScale = 175.0;

static const float2 bigWaves = float2(0.2, 0.3);
static const float2 midWaves = float2(0.9, 0.3);
static const float2 smallWaves = float2(0.1, 0.1);

static const float bump = 1.7;

static const float2 windDir = float2(0.5f, -0.8f);
static const float windSpeed = 0.2f;

float2 normalCoords(
    float2 uv, float scale, float speed, float time, float timer1, float timer2, float3 previousNormal, float2 dir)
{
    return uv * waveScale * scale + dir * time * windSpeed * speed
        - (previousNormal.xy / previousNormal.zz) * waveChoppyness + float2(time * timer1, time * timer2);
}

// OpenEden (task 0068): the far fade of the ripples; the reasons are in the GLSL. The C++ twin is
// components/render/watermath.hpp (octaveFade).
static const float bumpMapSize = 128.0;
static const float waterFadeFromFar = 20000.0; // the far plane from which the fade is on

float waterOctaveFade(float texelsPerPixel)
{
    return 1.0 / max(1.0, texelsPerPixel);
}

// The share of the octave `scale` to keep at this pixel; `uv` is the smooth, un-offset ripple coordinate.
float octaveFade(float2 uv, float scale)
{
    if (scene.zFar < waterFadeFromFar)
        return 1.0;
    float texelsPerUnit = waveScale * scale * bumpMapSize;
    return waterOctaveFade(texelsPerUnit * max(length(ddx(uv)), length(ddy(uv))));
}

float3 fadeOctave(float3 normal, float fade)
{
    return float3(normal.xy * fade, normal.z);
}

float3 bumpNormal(float2 coords)
{
    return 2.0 * bumpMap.Sample(coords).rgb - 1.0;
}

float3 getNormal(float3 worldPos)
{
    float2 uv = worldPos.xy / float2(13653.0, -13653.0);
    float2 dir = float2(1.0, -1.0) * normalize(worldPos.xy + float2(-20000.0, -69000.0));
    // The GLSL passes a zero normal here, so normalCoords divides 0 by 0. Its frames show that term as 0 on this
    // machine's driver (task 0072 stage d log); slangc folds 0 / 0 to a NaN constant, which made the whole ripple chain
    // noise. A normal of (0, 0, 1) gives the 0 the GLSL draws.
    float3 normal0
        = bumpNormal(normalCoords(uv, 0.05, 0.04, scene.time, -0.015, -0.005, float3(0.0, 0.0, 1.0), windDir));
    normal0 = fadeOctave(normal0, octaveFade(uv, 0.05));
    float3 normal1a = bumpNormal(normalCoords(uv, 0.02, 0.05, 0.1 * scene.time, 0.0, 0.0, normal0, windDir * 1.0));
    normal1a = fadeOctave(normal1a, octaveFade(uv, 0.02));
    float3 normal1
        = bumpNormal(normalCoords(uv, 0.001, 0.01, 0.0001 * scene.time, 0.0, 0.0, normal1a * 1.0, 0.1 * dir));
    normal1 = fadeOctave(normal1, octaveFade(uv, 0.001));
    float3 normal2 = bumpNormal(normalCoords(uv, 0.25, 0.01, scene.time, -0.04, -0.03, normal1, windDir));
    normal2 = fadeOctave(normal2, octaveFade(uv, 0.25));
    float3 normal3 = bumpNormal(normalCoords(uv, 0.5, 0.09, scene.time, 0.03, 0.04, normal2, windDir));
    normal3 = fadeOctave(normal3, octaveFade(uv, 0.5));

    float3 rainRipple = float3(0);
    if (scene.rainIntensity > 0.01)
        rainRipple = rainCombined(worldPos.xy / 1000.0, scene.time) * scene.rainIntensity * 10;

    float3 normal = normal1 * bigWaves.y + normal2 * midWaves.x + normal3 * midWaves.y + rainRipple;
    normal = normalize(float3(-normal.x, -normal.y, normal.z * bump));
    return normal;
}

float3 ambientReflection(float3 worldDir)
{
    float fraction
        = worldDir.z > 0 ? clamp(worldDir.z * 2 - 0.15, 0.0, 1.0) : 1 - clamp(-worldDir.z * 2 - 0.15, 0.35, 1.0);
    // OpenEden (task 0025): mixed on encoded colours like the sky's gradient it reflects.
    return toLinearIfView(lerp(toEncodedIfView(scene.fogColor.xyz), toEncodedIfView(scene.skyColor.xyz), fraction));
}

float3 colorRefraction(float waterDepth, float surfaceDepth, float3 refraction, WaterTypeLook look)
{
    float3 incidentLight = scene.lightDiffuse.xyz + scene.ambient.xyz;
    float inverseScatterAmount = exp(-0.00045 * waterDepth);
    float3 deepColor = incidentLight * toLinearIfView(waterColorDeep) * 0.25;
    deepColor = applyFog(deepColor, surfaceDepth);
    float3 plain = lerp(deepColor, refraction, clamp(inverseScatterAmount, 0.0, 1.0));
    if (cWaterDepthLook > 0.0)
    {
        // Beer-Lambert per channel: the bed keeps what the water lets through (red goes first) and the rest is the
        // water's own scattered colour.
        if (look.present)
        {
            // Task 0403: the water type's own colours: the body is its shallow colour in thin water and its deep colour
            // below, and its murk scales how fast the light dies.
            float deepMix = 1.0 - exp(-waterDepth * 0.01 * look.extinctionScale);
            float3 body = lerp(look.shallow, look.deep, deepMix);
            deepColor = applyFog(incidentLight * toLinearIfView(body) * typedBodyGain, surfaceDepth);
        }
        float3 transmit = exp(-waterSigma * (waterDepth * cWaterClarity));
        // exp(-sigma * path * k) is exp(-sigma * path) to the power k: the type's murk scales the extinction.
        if (look.present)
            transmit = pow(transmit, float3(look.extinctionScale));
        return lerp(plain, lerp(deepColor, refraction, transmit), cWaterDepthLook);
    }
    return plain;
}

int2 reflectMapSize()
{
    uint width;
    uint height;
    reflectMap.GetDimensions(width, height);
    return int2(width, height);
}

// OpenEden (task 0377): with WATER_DEPTH the surface also writes the view distance along the view axis to the
// G-buffer's linear depth (attachment 2, the only extra output the water's blend state lets through; location 1,
// the normals, is not written and its attachment is masked), so the physical
// atmosphere's aerial perspective hazes the sea; the colour is blended as before.
struct FragmentOutput
{
    [[vk::location(0)]] float4 color : SV_Target0;
#ifdef WATER_DEPTH
    [[vk::location(2)]] float linearDepth : SV_Target2;
#endif
};

[shader("fragment")]
FragmentOutput fragMain(FragmentInput input)
{
    float3 viewPos = input.io.viewPos;
    float3 worldPos = mul(scene.invView, float4(viewPos, 1)).xyz;

    float3 normal = getNormal(worldPos);
    float shallow = 1.0;
    if (cWaterDepthLook > 0.0)
    {
        // Vertical depth under the surface here, from the scene behind it along the view ray: very shallow water has
        // a calm surface (the ripple slope and the refraction offset shrink, so the shore does not shimmer).
        float2 uvBehind = input.fragCoord.xy / scene.resolution;
        float behind = reflectDepthMap.Sample(uvBehind).r;
        if (behind > 0.0)
        {
            float3 behindPos = screenCoordToViewPos(uvBehind, behind, scene.invProjection).xyz;
            float path = max(length(behindPos) - length(viewPos), 0.0);
            float vertical = path * abs(mul(scene.invView, float4(normalize(viewPos), 0)).z);
            shallow = lerp(1.0, shallowKeep(vertical), cWaterDepthLook);
        }
        float calm = lerp(shallowRipple, 1.0, shallow);
        normal = normalize(float3(normal.xy * calm, normal.z));
    }
    float3 viewNormal = mul(float4(normal, 0), scene.invView).xyz;
    float viewLength = length(viewPos);
    float3 viewVec = viewPos / viewLength;

    float3 reflectedDir = reflect(viewVec, viewNormal);
    float3 reflectedWorldDir = mul(scene.invView, float4(reflectedDir, 0)).xyz;
    bool eyeUnderwater = reflectedWorldDir.z < 0;
    float3 specular = pow(max(dot(reflectedDir, scene.lightViewPos.xyz), 0.0), shininess) * float3(1, 1, 1);

    float ior = eyeUnderwater ? 0.75 : 1.333; // water to air ; air to water
    float fresnel = fresnel_dielectric(viewVec, viewNormal, ior);

    float3 reflection;
    float3 fallbackReflection = ambientReflection(reflectedWorldDir);
    float4 reflected = screenSpaceReflection(
        scene.projection, scene.invProjection, viewPos, viewNormal, scene.zFar, input.fragCoord.xy);
    float3 reflectedColour = reflectMap.Sample(reflected.xy).xyz;
    if (reflectionHazeActive() && reflected.w > 0.0)
    {
        // Task 0404 stage 3: under `post` the scene copy is unhazed; haze what the ray found at its own distance.
        float reflectedDepth = reflectDepthMap.Sample(reflected.xy).r;
        if (reflectedDepth > 0.0)
            reflectedColour = hazeSceneColour(reflectedColour,
                screenCoordToViewPos(reflected.xy, reflectedDepth, scene.invProjection).xyz,
                reflected.xy * scene.resolution);
    }
    reflection = lerp(fallbackReflection, reflectedColour, reflected.w);

    float4 outColor;
    float2 screenCoord = input.fragCoord.xy / scene.resolution;
    if (fresnel < 1)
    {
        float4 refracted = screenSpaceRefraction(
            scene.projection, scene.invProjection, viewPos, viewNormal, 1 / ior, 2000, input.fragCoord.xy);
        refracted.xy = lerp(screenCoord, refracted.xy, refracted.w);
        if (cWaterDepthLook > 0.0)
            refracted.xy = lerp(screenCoord, refracted.xy, lerp(shallowRipple, 1.0, shallow));

        float refractDepth = reflectDepthMap.Sample(refracted.xy).r;
        float4 refractedPos = screenCoordToViewPos(refracted.xy, refractDepth, scene.invProjection);
        // OpenEden (task 0068): the long view reads the colour at the same texel as the depth (see the GLSL).
        float3 refraction;
        if (scene.zFar < waterFadeFromFar)
            refraction = reflectMap.Sample(refracted.xy).xyz;
        else
        {
            int2 size = reflectMapSize();
            int2 texel = clamp(int2(refracted.xy * float2(size)), int2(0), size - int2(1));
            refraction = reflectMap.Load(int3(texel, 0)).xyz;
        }
        // Task 0404 stage 5a: under `forward` the bed in the scene copy is hazed already, at its own distance; the whole
        // water pixel is hazed once more at the surface's, so take the bed's haze out first (identity under `post`).
        if (refractDepth > 0.0)
            refraction = unhazeSceneColour(refraction, refractedPos.xyz, refracted.xy * scene.resolution);

        float waterDepth = length(viewPos - refractedPos.xyz);
        float surfaceDepth = viewLength;
        if (eyeUnderwater)
        {
            surfaceDepth = waterDepth;
            waterDepth = viewLength;
        }
        if (cWaterCaustics > 0.0 && !eyeUnderwater && refractDepth > 0.0)
        {
            // The ground seen through the surface is lit by moving patterns: by the sun's height and light, strongest in
            // shallow water, gone with depth and with distance.
            float3 groundPos = mul(scene.invView, float4(refractedPos.xyz, 1)).xyz;
            float sunUp = clamp(mul(scene.invView, float4(scene.lightViewPos.xyz, 0)).z * 3.0, 0.0, 1.0);
            float sunLight = clamp(dot(scene.lightDiffuse.xyz, float3(0.3333)) * 2.0, 0.0, 1.0);
            float depthWeight = exp(-waterDepth / causticDepthFalloff);
            float distanceWeight = 1.0 - clamp((viewLength - causticFadeNear) / causticFadeFar, 0.0, 1.0);
            refraction.xyz *= 1.0
                + cWaterCaustics * causticPattern(groundPos.xy, scene.time) * sunUp * sunLight * depthWeight
                    * distanceWeight;
        }
        refraction.xyz = colorRefraction(waterDepth, viewLength, refraction.xyz, decodeWaterLook(input.io.pointLightDiffuse));
        outColor = float4(lerp(refraction, reflection, fresnel), 1.0);
    }
    else
        outColor = float4(reflection, 1.0);

    // The highlight is pow(x, 255): outside its narrow lobe it is nothing, and needs no shadow lookup
    if (max(specular.x, max(specular.y, specular.z)) > 1e-4)
        outColor.xyz += specular * shadow(viewPos, viewNormal);
    float3 pointSpec = pointLightSpecular(screenCoord, reflectedDir, viewPos, shininess);
    pointSpec *= clamp(1 - pointSpec.b * 2.5, 0.0, 1.0); // don't reflect ambient lights
    outColor.xyz += pointSpec;
    // Task 0404: the physical atmosphere's haze over the surface, from the aerial perspective volume at this fragment
    // (the water's own fog is off then). Before the shore blend below, whose far side already has its own haze.
    if (composeActive())
        outColor.xyz = composeAtmosphere(outColor.xyz, viewPos, input.fragCoord.xy);
    if (cWaterShore > 0.0 && !eyeUnderwater)
    {
        // The scene behind the surface along the view ray: where it is close the surface fades into it, so the
        // waterline is not a hard line (the colour, reflection and highlights fade together).
        float behindDepth = reflectDepthMap.Sample(screenCoord).r;
        float thickness = 1.0e9;
        if (behindDepth > 0.0)
            thickness = length(screenCoordToViewPos(screenCoord, behindDepth, scene.invProjection).xyz) - viewLength;
        float keep = shoreKeep(max(thickness, 0.0), cWaterShore);
        outColor.xyz = lerp(reflectMap.Sample(screenCoord).xyz, outColor.xyz, keep);
    }
    FragmentOutput output;
    output.color = outColor;
#ifdef WATER_DEPTH
    output.linearDepth = -viewPos.z;
#endif
    return output;
}
