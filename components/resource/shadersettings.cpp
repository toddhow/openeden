#include "shadersettings.hpp"

#include <algorithm>
#include <limits>
#include <locale>
#include <sstream>

#include <vsg/core/Value.h>
#include <vsg/state/ShaderModule.h>

#include <components/fallback/fallback.hpp>
#include <components/render/cloudmath.hpp>
#include <components/render/cloudvolumemath.hpp>
#include <components/settings/settings.hpp>
#include <components/settings/values.hpp>
#include <components/vsgutil/shaderpermutation.hpp>

namespace
{
#include <files/shaders/lib/view/cascades.hpp>

    // The entry of a constant the Slang twins declare (task 0072), or none.
    const Resource::SettingsConstantInfo* findConstant(const std::string& identifier)
    {
        for (const auto& entry : Resource::settingsConstantTable())
        {
            if (entry.mName == identifier)
                return &entry;
        }
        return nullptr;
    }

    void add(
        const std::string& identifier, bool value, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        stream << "const bool " << identifier << " = " << (value ? "true" : "false") << ";\n";
        if (const auto* entry = findConstant(identifier))
            constants.constants[entry->mId] = vsg::Value<VkBool32>::create(value ? VK_TRUE : VK_FALSE);
    }
    void add(const std::string& identifier, int value, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        stream << "const int " << identifier << " = " << value << ";\n";
        if (const auto* entry = findConstant(identifier))
            constants.constants[entry->mId] = vsg::intValue::create(value);
    }
    void add(
        const std::string& identifier, float value, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        stream << "const float " << identifier << " = " << Resource::shaderFloatLiteral(value) << ";\n";
        if (const auto* entry = findConstant(identifier))
            constants.constants[entry->mId] = vsg::floatValue::create(value);
    }

    // Task 0363 (stage b): a constant the GLSL has no name for (the Slang twin of a stage that takes a settings define
    // as a constant).
    void setConstantOnly(const std::string& identifier, bool value, vsgUtil::SettingsConstants& constants)
    {
        if (const auto* entry = findConstant(identifier))
            constants.constants[entry->mId] = vsg::Value<VkBool32>::create(value ? VK_TRUE : VK_FALSE);
    }

    // Task 0072 (review of stages b and c): a settings file's define, written as the GLSL has always had it and
    // remembered so that the Slang twin of a stage that includes the file is chosen with it (vsgUtil::stageDefines).
    void addDefine(const std::string& name, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        stream << "#define " << name << " 1\n";
        constants.defines.insert(name);
    }

    void addFallbackBool(const std::string& setting, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        add(setting, Fallback::Map::getBool(setting), stream, constants);
    }
    void addFallbackInt(const std::string& setting, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        add(setting, Fallback::Map::getInt(setting), stream, constants);
    }
    void addFallbackFloat(const std::string& setting, std::stringstream& stream, vsgUtil::SettingsConstants& constants)
    {
        add(setting, Fallback::Map::getFloat(setting), stream, constants);
    }
}

namespace Resource
{
    std::string shaderFloatLiteral(float value)
    {
        // max_digits10 (9) significant digits: the shortest count that gives every float back exactly (the stream's
        // default of six turned 1.23456789 into 1.23457, a different float from the twin's specialization constant).
        std::ostringstream text;
        text.imbue(std::locale::classic());
        text.precision(std::numeric_limits<float>::max_digits10);
        text << value;
        return text.str();
    }

    std::span<const std::string_view> settingsDefineNames()
    {
        static constexpr std::string_view names[]
            = { "CLOUD_SHADOW", "CLOUD_SHADOW_DEBUG", "VOLUME_CLOUD_SHADOW", "DEBUG_SHADOW", "DEBUG_CHUNKS" };
        return names;
    }

    std::span<const SettingsConstantInfo> settingsConstantTable()
    {
        // Grouped by settings file, with room to grow in each group. Ids never change once a twin uses them.
        static constexpr SettingsConstantInfo table[] = {
            // fog.settings (lib/view/fog.glsl)
            { "cRadialFog", settingsConstantBase + 0, 'b' },
            { "cExponentialFog", settingsConstantBase + 1, 'b' },
            { "cSunGlow", settingsConstantBase + 2, 'b' },
            { "cSunGlowDebug", settingsConstantBase + 3, 'b' },
            { "cSunGlowStrength", settingsConstantBase + 4, 'f' },
            { "cVolumetrics", settingsConstantBase + 5, 'b' },
            { "cVolumetricsDebug", settingsConstantBase + 6, 'b' },
            { "cAerialHaze", settingsConstantBase + 7, 'b' },
            { "cAerialVisibility", settingsConstantBase + 8, 'f' },
            { "cAerialScaleHeight", settingsConstantBase + 9, 'f' },
            { "cAerialWeatherGain", settingsConstantBase + 10, 'f' },
            // Task 0404: the physical atmosphere's haze is applied in the fragment shaders (not by the post pass)
            { "cAtmosphereComposition", settingsConstantBase + 116, 'b' },
            { "cAtmosphereDebugDepth", settingsConstantBase + 117, 'b' },
            // cloud.settings (sky/clouds/main.frag)
            { "cCloudsLit", settingsConstantBase + 20, 'b' },
            { "cVolumetricClouds", settingsConstantBase + 21, 'b' },
            // light.settings (lib/light/equations.glsl)
            { "LightAttenuation_UseConstant", settingsConstantBase + 40, 'b' },
            { "LightAttenuation_ConstantValue", settingsConstantBase + 41, 'f' },
            { "LightAttenuation_UseLinear", settingsConstantBase + 42, 'b' },
            { "LightAttenuation_LinearMethod", settingsConstantBase + 43, 'i' },
            { "LightAttenuation_LinearValue", settingsConstantBase + 44, 'f' },
            { "LightAttenuation_LinearRadiusMult", settingsConstantBase + 45, 'f' },
            { "LightAttenuation_UseQuadratic", settingsConstantBase + 46, 'b' },
            { "LightAttenuation_QuadraticMethod", settingsConstantBase + 47, 'i' },
            { "LightAttenuation_QuadraticValue", settingsConstantBase + 48, 'f' },
            { "LightAttenuation_QuadraticRadiusMult", settingsConstantBase + 49, 'f' },
            { "cClassicFalloff", settingsConstantBase + 50, 'b' },
            // shadow.settings (lib/view/shadow.glsl); its #define lines are not constants
            { "cEnableShadows", settingsConstantBase + 60, 'b' },
            { "cPCSS", settingsConstantBase + 61, 'b' },
            { "cShadowMapCount", settingsConstantBase + 62, 'i' },
            { "cBlockerSamples", settingsConstantBase + 63, 'i' },
            { "cShadowSamples", settingsConstantBase + 64, 'i' },
            { "cShadowMaxDist", settingsConstantBase + 65, 'f' },
            { "cShadowFadeStart", settingsConstantBase + 66, 'f' },
            // Task 0363 (stage b): the shadow.settings "#define" lines as constants, for a stage whose Slang twin takes
            // them that way (vsgUtil::constantDefinesFor, `[Rendering] shader constants`). The water's fragment stage
            // so far; DEBUG_SHADOW is not one (the water never draws the shadow hud).
            { "cCloudShadow", settingsConstantBase + 67, 'b' },
            { "cCloudShadowDebug", settingsConstantBase + 68, 'b' },
            { "cVolumeCloudShadow", settingsConstantBase + 69, 'b' },
            // Task 0363 (stage c): the shadow hud and the chunk border debug views, for the terrain's constants
            // permutation (MODE_CONSTANTS); the settings files keep their #define lines for the GLSL.
            { "cDebugShadow", settingsConstantBase + 70, 'b' },
            { "cDebugChunks", settingsConstantBase + 71, 'b' },
            // material.settings (lib/material/terms.glsl)
            { "cClampLighting", settingsConstantBase + 80, 'b' },
            // Task 0386: GGX energy compensation and micro shadows (needs hdr and pbr)
            { "cPbrEnergyCompensation", settingsConstantBase + 81, 'b' },
            { "cMicroShadowStrength", settingsConstantBase + 82, 'f' },
            // ao.settings (post/ao.frag; task 0072, stage g): named as ambientocclusion.cpp named its defines
            { "AO_RADIUS", settingsConstantBase + 100, 'f' },
            { "AO_SLICES", settingsConstantBase + 101, 'i' },
            { "AO_STEPS", settingsConstantBase + 102, 'i' },
            // water.settings (water/water.frag.slang; task 0391): 0 means off
            { "cWaterShore", settingsConstantBase + 110, 'f' },
            { "cWaterCaustics", settingsConstantBase + 111, 'f' },
            // Task 0398: the water's depth look (share, 0 = off) and its clarity (extinction scale)
            { "cWaterDepthLook", settingsConstantBase + 113, 'f' },
            { "cWaterClarity", settingsConstantBase + 114, 'f' },
            // terrain/terrain.frag.slang (task 0394): the terrain variation's strength, 0 means off
            { "cTerrainVariation", settingsConstantBase + 112, 'f' },
            // terrain/terrain.frag.slang (task 0450): the far detail layer on baked tiles, the amplitude, 0 means off
            { "cTerrainFarDetail", settingsConstantBase + 119, 'f' },
            // lib/material/materialsettings.slang (task 0397): the strength of the thin foliage's translucency, 0 = off
            { "cTranslucency", settingsConstantBase + 115, 'f' },
            // lib/material/materialsettings.slang (task 0460): the strength of the directional materials, 0 = off
            { "cDirectionalMaterial", settingsConstantBase + 120, 'f' },
            // lib/material/grasstransmissionsettings.slang (task 0413): the grass transmission's strength, 0 = off
            { "cGrassTransmission", settingsConstantBase + 118, 'f' },
        };
        return table;
    }

    ShaderSettings::ShaderSettings()
    {
        constants = vsgUtil::SettingsConstants::create();
        std::stringstream source;
        addFallbackBool("LightAttenuation_UseConstant", source, *constants);
        addFallbackFloat("LightAttenuation_ConstantValue", source, *constants);
        addFallbackBool("LightAttenuation_UseLinear", source, *constants);
        addFallbackInt("LightAttenuation_LinearMethod", source, *constants);
        addFallbackFloat("LightAttenuation_LinearValue", source, *constants);
        addFallbackFloat("LightAttenuation_LinearRadiusMult", source, *constants);
        addFallbackBool("LightAttenuation_UseQuadratic", source, *constants);
        addFallbackInt("LightAttenuation_QuadraticMethod", source, *constants);
        addFallbackFloat("LightAttenuation_QuadraticValue", source, *constants);
        addFallbackFloat("LightAttenuation_QuadraticRadiusMult", source, *constants);
        //      fallback=LightAttenuation_OutQuadInLin,0
        add("cClassicFalloff", Settings::Manager::getBool("classic falloff", "Shaders"), source, *constants);

        objects["light.settings"] = vsg::ShaderModule::create(source.str());

        source.str("");
        add("cEnableShadows", Settings::Manager::getBool("enable shadows", "Shadows"), source, *constants);
        add("cPCSS", Settings::Manager::getBool("percentage closer soft shadows", "Shadows"), source, *constants);
        // The shadow system draws at most maxCascades maps (View::Shadow); the shaders' cascade arrays hold that many
        // (lib/view/cascades.glsl), and a larger count would read past them.
        add("cShadowMapCount",
            std::clamp(Settings::Manager::getInt("number of shadow maps", "Shadows"), 1, maxCascades), source,
            *constants);
        add("cBlockerSamples", std::clamp(Settings::Manager::getInt("blocker samples", "Shadows"), 0, 16), source,
            *constants);
        add("cShadowSamples", std::clamp(Settings::Manager::getInt("pcf samples", "Shadows"), 0, 16), source,
            *constants);
        add("cShadowMaxDist", Settings::Manager::getFloat("maximum shadow map distance", "Shadows"), source,
            *constants);
        add("cShadowFadeStart", Settings::Manager::getFloat("shadow fade start", "Shadows"), source, *constants);
        // OpenEden (task 0038): cloud shadows multiply the sun's shadow (lib/view/shadow.glsl). The editor and other
        // hosts that never load the game's settings see the defaults, which are off.
        const bool hdr = Settings::Manager::getBool("hdr", "Rendering");
        const bool cloudShadows = Render::Cloud::useShadows(Settings::Manager::getBool("cloud shadows", "Rendering"),
            hdr, Settings::Manager::getBool("atmosphere", "Rendering"));
        const bool cloudShadowDebug = cloudShadows && Settings::Manager::getBool("cloud shadow debug", "Rendering");
        if (cloudShadows)
        {
            addDefine("CLOUD_SHADOW", source, *constants);
            if (cloudShadowDebug)
                addDefine("CLOUD_SHADOW_DEBUG", source, *constants);
        }
        setConstantOnly("cCloudShadow", cloudShadows, *constants);
        setConstantOnly("cCloudShadowDebug", cloudShadowDebug, *constants);
        // OpenEden (task 0042): the ray marched clouds' shadow on the ground (lib/view/volumecloudshadow.glsl).
        const bool volumeCloudShadows
            = Render::CloudVolume::useVolumetricClouds(Settings::Manager::getBool("volumetric clouds", "Rendering"),
                  hdr, Settings::Manager::getBool("atmosphere", "Rendering"))
            && Settings::Manager::getBool("volumetric clouds shadows", "Rendering");
        if (volumeCloudShadows)
            addDefine("VOLUME_CLOUD_SHADOW", source, *constants);
        setConstantOnly("cVolumeCloudShadow", volumeCloudShadows, *constants);
        constants->constantDefines = Settings::Manager::getBool("shader constants", "Rendering");
        const bool debugShadow = Settings::Manager::getBool("enable debug hud", "Shadows");
        if (debugShadow)
            addDefine("DEBUG_SHADOW", source, *constants);
        setConstantOnly("cDebugShadow", debugShadow, *constants);
        objects["shadow.settings"] = vsg::ShaderModule::create(source.str());

        source.str("");
        // OpenEden (task 0038): the lit look of the sky's clouds (sky/clouds/main.frag).
        add("cCloudsLit",
            Render::Cloud::useClouds(Settings::Manager::getBool("clouds", "Rendering"), hdr)
                && Render::Cloud::parseLook(Settings::Manager::getString("clouds look", "Rendering"))
                    == Render::Cloud::Look::Lit,
            source, *constants);
        // OpenEden (task 0042): the volumetric clouds' result is drawn by the cloud dome (sky/clouds/main.frag) where
        // the dome's material says so.
        add("cVolumetricClouds",
            Render::CloudVolume::useVolumetricClouds(Settings::Manager::getBool("volumetric clouds", "Rendering"), hdr,
                Settings::Manager::getBool("atmosphere", "Rendering")),
            source, *constants);
        objects["cloud.settings"] = vsg::ShaderModule::create(source.str());

        source.str("");
        add("cClampLighting", Settings::Manager::getBool("clamp lighting", "Shaders"), source, *constants);
        // OpenEden (task 0386): both only with hdr and pbr; a host without the game's settings file sees them off.
        const bool pbrOn = hdr && Settings::Manager::getBool("pbr", "Rendering");
        add("cPbrEnergyCompensation", pbrOn && Settings::Manager::getBool("pbr energy compensation", "Rendering"),
            source, *constants);
        add("cMicroShadowStrength",
            pbrOn && Settings::Manager::getBool("micro shadows", "Rendering")
                ? std::clamp(Settings::Manager::getFloat("micro shadow strength", "Rendering"), 0.f, 1.f)
                : 0.f,
            source, *constants);
        // OpenEden (task 0397): translucency of marked thin foliage (the strength, 0 = off).
        add("cTranslucency",
            Settings::Manager::getBool("translucency", "Rendering")
                ? std::clamp(Settings::Manager::getFloat("translucency strength", "Rendering"), 0.f, 2.f)
                : 0.f,
            source, *constants);
        // OpenEden (task 0460): directional materials (1 = on, 0 = off).
        add("cDirectionalMaterial", Settings::Manager::getBool("neutral directional materials", "Game") ? 1.f : 0.f,
            source, *constants);
        // OpenEden (task 0413): grass transmission (the strength, 0 = off).
        add("cGrassTransmission",
            Settings::Manager::getBool("grass transmission", "Rendering")
                ? std::clamp(Settings::Manager::getFloat("grass transmission strength", "Rendering"), 0.f, 2.f)
                : 0.f,
            source, *constants);
        objects["material.settings"] = vsg::ShaderModule::create(source.str());

        source.str("");
        // openeden-vsg: OpenMW's fog modes (task 0012).
        add("cRadialFog", Settings::Manager::getBool("radial fog", "Fog"), source, *constants);
        add("cExponentialFog", Settings::Manager::getBool("exponential fog", "Fog"), source, *constants);
        // OpenEden (task 0040): the sun's glow in haze (lib/view/fog.glsl). The editor and other hosts that never load
        // the game's settings see the defaults, which are off.
        const bool sunGlow = Settings::Manager::getBool("sun glow", "Rendering") && hdr
            && Settings::Manager::getBool("atmosphere", "Rendering");
        add("cSunGlow", sunGlow, source, *constants);
        add("cSunGlowDebug", sunGlow && Settings::Manager::getBool("sun glow debug", "Rendering"), source, *constants);
        // Read only when it is on: a host without the game's settings file has no such key.
        add("cSunGlowStrength", sunGlow ? Settings::Manager::getFloat("sun glow strength", "Rendering") : 0.f, source,
            *constants);
        // OpenEden (task 0041): the volumetric fog (lib/view/volume.glsl); only the main view has a real volume.
        const bool volumetrics = hdr && Settings::Manager::getBool("volumetrics", "Rendering");
        add("cVolumetrics", volumetrics, source, *constants);
        add("cVolumetricsDebug", volumetrics && Settings::Manager::getBool("volumetrics debug", "Rendering"), source,
            *constants);
        // OpenEden (task 0066, stage c): the aerial perspective of the whole-map view (lib/view/fog.glsl). It needs the
        // world LOD, distant terrain and `map view`; the values are only read then, since other hosts have no such
        // keys.
        const bool aerial = Settings::Manager::getBool("enabled", "WorldLod")
            && Settings::Manager::getBool("distant terrain", "Terrain")
            && Settings::Manager::getBool("map view", "WorldLod") && Settings::Manager::getBool("haze", "WorldLod");
        add("cAerialHaze", aerial, source, *constants);
        add("cAerialVisibility", aerial ? Settings::Manager::getFloat("haze visibility", "WorldLod") : 1.f, source,
            *constants);
        add("cAerialScaleHeight", aerial ? Settings::Manager::getFloat("haze height", "WorldLod") : 1.f, source,
            *constants);
        add("cAerialWeatherGain", aerial ? Settings::Manager::getFloat("haze weather gain", "WorldLod") : 0.f, source,
            *constants);
        // OpenEden (task 0404): forward composition of the physical atmosphere (lib/view/aerial.slang). It needs the
        // physical atmosphere with its aerial perspective and hdr; other hosts have none of the keys.
        const bool forwardComposition = hdr && Settings::Manager::getBool("physical atmosphere", "Rendering")
            && Settings::Manager::getBool("physical atmosphere aerial perspective", "Rendering")
            && Settings::Manager::getString("atmosphere composition", "Rendering") == "forward";
        add("cAtmosphereComposition", forwardComposition, source, *constants);
        // Task 0404 stage 2: the debug view of the distance the haze uses (only meaningful with the composition).
        add("cAtmosphereDebugDepth",
            forwardComposition && Settings::Manager::getString("atmosphere debug", "Rendering") == "depth", source,
            *constants);
        objects["fog.settings"] = vsg::ShaderModule::create(source.str());

        source.str("");
        const bool debugChunks = Settings::Manager::getBool("debug chunks", "Terrain");
        if (debugChunks)
            addDefine("DEBUG_CHUNKS", source, *constants);
        setConstantOnly("cDebugChunks", debugChunks, *constants);
        objects["terrain.settings"] = vsg::ShaderModule::create(source.str());

        source.str("");
        // OpenEden (task 0072, stage g): the ambient occlusion pass (post/ao.frag). ambientocclusion.cpp wrote these
        // into its GLSL string from the values RenderManager passed it, which are these (sanitised) settings.
        const auto& rendering = Settings::rendering();
        add("AO_RADIUS", rendering.mAoRadius.get(), source, *constants);
        add("AO_SLICES", rendering.mAoSlices.get(), source, *constants);
        add("AO_STEPS", rendering.mAoSteps.get(), source, *constants);
        objects["ao.settings"] = vsg::ShaderModule::create(source.str());

        // OpenEden (task 0391): the water's soft shore (the fade distance, 0 = off) and caustics (the strength, 0 =
        // off). Slang only: the water twin reads them as constants; there is no settings file to import.
        std::stringstream water;
        const auto& rendering2 = Settings::rendering();
        add("cWaterShore", rendering2.mWaterShore.get() ? rendering2.mWaterShoreFade.get() : 0.f, water, *constants);
        add("cWaterCaustics", rendering2.mWaterCaustics.get() ? rendering2.mWaterCausticsStrength.get() : 0.f, water,
            *constants);
        // OpenEden (task 0398): the water's depth look (the share, 0 = off) and the clarity (extinction scale).
        add("cWaterDepthLook", rendering2.mWaterDepthLook.get() ? rendering2.mWaterDepthLookStrength.get() : 0.f, water,
            *constants);
        add("cWaterClarity", rendering2.mWaterClarity.get(), water, *constants);
        // OpenEden (task 0394): the terrain's anti-tiling (terrain/terrain.frag.slang), the strength, 0 = off.
        add("cTerrainVariation", rendering2.mTerrainVariation.get() ? rendering2.mTerrainVariationStrength.get() : 0.f,
            water, *constants);
        // OpenEden (task 0450): the far detail layer of baked terrain tiles, the amplitude, 0 = off.
        add("cTerrainFarDetail",
            Settings::worldLod().mTerrainFarDetail.get() ? Settings::worldLod().mTerrainFarDetailStrength.get() : 0.f,
            water, *constants);
    }
}
