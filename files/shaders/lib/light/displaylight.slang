// OpenEden (task 0376 stage b): Skyrim's light sum for a game pack's surfaces. The reasons and the header layout are in
// components/render/lightmodel.hpp (the C++ twin): change both together. Include after lib/view/ambientcube.slang and
// the per pixel lighting imports, under AMBIENT_CUBE and PER_PIXEL_LIGHTING (only a game pack's draws have the cube).
//
// Every colour the light list, the scene block and the cube hold is in the view's colour space (linear with HDR); in
// the display model each is taken back to display units (toEncodedIfView, a pure power law), the light is added there
// with Skyrim's attenuation 1 - (d/r)^exponent cut at the radius, and the sum is converted once (toLinearIfView).
#ifndef LIB_LIGHT_DISPLAYLIGHT_SLANG
#define LIB_LIGHT_DISPLAYLIGHT_SLANG

import lib.view.scene;
import lib.view.linear;
import lib.light.equations;
import lib.light.pointlights;
import lib.light.select;
import lib.light.pixellighting;
#if defined(POINT_SHADOW) || defined(MODE_CONSTANTS)
import lib.light.pointshadow;
#endif
#ifdef MODE_CONSTANTS
import lib.modeconstants;
#endif
#ifdef PBR_LIT
import lib.material.pbr;
#endif

bool displayLightModel()
{
    return skyHeader[AMBIENT_CUBE_BASE + 2].w > 0.5;
}

float displayFalloffExponent()
{
    return skyHeader[AMBIENT_CUBE_BASE + 3].w;
}

float displayRadiusScale()
{
    return skyHeader[AMBIENT_CUBE_BASE + 4].w;
}

float displayLampScale()
{
    return skyHeader[AMBIENT_CUBE_BASE + 5].w;
}

float displayAmbientScale()
{
    return skyHeader[AMBIENT_CUBE_BASE + 6].w;
}

float displaySunScale()
{
    return skyHeader[AMBIENT_CUBE_BASE + 7].w;
}

// Skyrim's attenuation (Render::LightModel::attenuation).
float displayAttenuation(float distance, float radius, float exponent)
{
    if (!(radius > 0.0) || !(distance < radius))
        return 0.0;
    return 1.0 - pow(max(distance, 0.0) / radius, exponent);
}

// The ambient in display units: the cube's faces encoded before they are weighted (the encoded sum of the faces is
// not the sum of the encoded faces), times the share by which later stages (the probes, the sky visibility) scaled
// the cube's linear ambient. `cubeLinear` is the cube's result, `finalLinear` what the shader went on with.
float3 displayAmbient(float3 worldNormal, float3 flatLinear, float3 cubeLinear, float3 finalLinear)
{
    float3 encoded;
    if (skyHeader[AMBIENT_CUBE_BASE].x < 0.5)
        encoded = toEncodedIfView(flatLinear);
    else
    {
        float length2 = dot(worldNormal, worldNormal);
        float3 n = length2 > 1e-20 ? worldNormal * rsqrt(length2) : float3(0.0, 0.0, 1.0);
        float3 sq = n * n;
        float3 cube = toEncodedIfView(skyHeader[AMBIENT_CUBE_BASE + (n.x >= 0.0 ? 2 : 3)].xyz) * sq.x
            + toEncodedIfView(skyHeader[AMBIENT_CUBE_BASE + (n.y >= 0.0 ? 4 : 5)].xyz) * sq.y
            + toEncodedIfView(skyHeader[AMBIENT_CUBE_BASE + (n.z >= 0.0 ? 6 : 7)].xyz) * sq.z;
        float3 gained = toEncodedIfView(flatLinear) - toEncodedIfView(skyHeader[AMBIENT_CUBE_BASE + 1].xyz);
        encoded = max(cube + gained, float3(0.0));
    }
    float3 safeCube = max(cubeLinear, float3(1e-6));
    float3 later = clamp(finalLinear / safeCube, float3(0.0), float3(16.0));
    return encoded * toEncodedIfView(later) * displayAmbientScale();
}

// The point lights and the sun in display units. `pbr` chooses the microfacet lobe for the specular (roughness, f0),
// else OpenMW's Blinn-Phong with `shininess`.
void displayLights(float2 screenCoord, float3 viewNormal, float3 viewPos, float sunShadow, float shininess, bool pbr,
    float roughness, float3 f0, out float3 diffuse, out float3 specular)
{
    float3 viewDir = normalize(viewPos);
    float exponent = displayFalloffExponent();
    float radiusScale = displayRadiusScale();
    float lampScale = displayLampScale();
    float sunScale = displaySunScale();
    float3 sunColour = toEncodedIfView(scene.lightDiffuse.xyz) * sunScale;
    diffuse = sunColour * lambert(scene.lightViewPos.xyz, viewNormal) * sunShadow;
    float3 sunSpecular = toEncodedIfView(scene.lightSpecular.xyz) * sunScale * sunShadow;
#ifdef PBR_LIT
    if (pbr)
        specular = sunSpecular * pbrSpecularLobe(viewNormal, viewDir, scene.lightViewPos.xyz, roughness, f0);
    else
#endif
        specular = sunSpecular * specularIntensity(viewNormal, viewDir, shininess, scene.lightViewPos.xyz);
    uint tileIndex = selectTile(screenCoord, viewPos.z);
    uint count = min(uint(pointLights[0].position.w), lightGrid[tileIndex].count);
    uint offset = lightGrid[tileIndex].offset;
    for (uint l = 0; l < count; ++l)
    {
        uint lightIdx = lightIndexList[offset + l];
        PointLight light = pointLights[lightIdx];
        float3 lightVec = light.position.xyz - viewPos;
        float d = length(lightVec);
        float radius = light.colorIntensity.w * radiusScale;
        if (d < radius)
        {
            float3 lightDir = lightVec / d;
            float illumination = displayAttenuation(d, radius, exponent) * pointLightCone(lightIdx, -lightDir);
#ifdef MODE_CONSTANTS
            if (cPointShadow && illumination > 0.0)
                illumination *= pointLightShadow(lightIndexList[offset + l], viewPos);
#elif defined(POINT_SHADOW)
            if (illumination > 0.0)
                illumination *= pointLightShadow(lightIndexList[offset + l], viewPos);
#endif
            float3 colour = toEncodedIfView(light.colorIntensity.xyz) * lampScale;
            diffuse += colour * lambert(lightDir, viewNormal) * illumination;
#ifdef PBR_LIT
            if (pbr)
                specular += max(colour, float3(0)) * illumination
                    * pbrSpecularLobe(viewNormal, viewDir, lightDir, roughness, f0);
            else
#endif
                specular += max(colour, float3(0)) * illumination
                    * specularIntensity(viewNormal, viewDir, shininess, lightDir);
        }
    }
}

// Converts the display sum once and splits it back into the ambient part (which ambient occlusion darkens and the
// G-buffer stores) and the rest, in the shares the display sum had.
void displayCombine(float3 ambientD, float3 diffuseD, float3 specularD, out float3 ambientL, out float3 diffuseL,
    out float3 specularL)
{
    float3 sumD = max(ambientD + diffuseD, float3(0.0));
    float3 total = toLinearIfView(sumD);
    float3 share = sumD > float3(1e-6) ? clamp(max(ambientD, float3(0.0)) / sumD, float3(0.0), float3(1.0))
                                       : float3(1.0);
    ambientL = total * share;
    diffuseL = total - ambientL;
    specularL = toLinearIfView(max(specularD, float3(0.0)));
}

#endif
