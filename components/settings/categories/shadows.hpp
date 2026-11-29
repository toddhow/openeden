#ifndef OPENMW_COMPONENTS_SETTINGS_CATEGORIES_SHADOWS_H
#define OPENMW_COMPONENTS_SETTINGS_CATEGORIES_SHADOWS_H

#include <components/settings/sanitizerimpl.hpp>
#include <components/settings/settingvalue.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace Settings
{
    struct ShadowsCategory : WithIndex
    {
        using WithIndex::WithIndex;

        // vsgopenmw-settings
        SettingValue<bool> mPCSS{ mIndex, "Shadows", "percentage closer soft shadows" };
        SettingValue<int> mBlockerSamples{ mIndex, "Shadows", "blocker samples", makeClampSanitizerInt(4, 16) };
        SettingValue<int> mPCFSamples{ mIndex, "Shadows", "pcf samples", makeClampSanitizerInt(4, 16) };
        SettingValue<bool> mFilterShadowMaps{ mIndex, "Shadows", "filter shadow maps" };

        SettingValue<bool> mEnableShadows{ mIndex, "Shadows", "enable shadows" };
        SettingValue<int> mNumberOfShadowMaps{ mIndex, "Shadows", "number of shadow maps",
            makeClampSanitizerInt(1, 8) };
        SettingValue<float> mMaximumShadowMapDistance{ mIndex, "Shadows", "maximum shadow map distance" };
        SettingValue<float> mShadowFadeStart{ mIndex, "Shadows", "shadow fade start", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mSplitPointUniformLogarithmicRatio{ mIndex, "Shadows",
            "split point uniform logarithmic ratio", makeClampSanitizerFloat(0, 1) };
        SettingValue<float> mSplitPointBias{ mIndex, "Shadows", "split point bias" };
        SettingValue<bool> mEnableDebugHud{ mIndex, "Shadows", "enable debug hud" };
        SettingValue<bool> mEnableDebugOverlay{ mIndex, "Shadows", "enable debug overlay" };
        SettingValue<std::string> mComputeSceneBounds{ mIndex, "Shadows", "compute scene bounds",
            makeEnumSanitizerString({ "primitives", "bounds", "none" }) };
        SettingValue<int> mShadowMapResolution{ mIndex, "Shadows", "shadow map resolution" };
        SettingValue<float> mMinimumLispsmNearFarRatio{ mIndex, "Shadows", "minimum lispsm near far ratio",
            makeMaxStrictSanitizerFloat(0) };
        SettingValue<float> mPolygonOffsetFactor{ mIndex, "Shadows", "polygon offset factor" };
        SettingValue<float> mPolygonOffsetUnits{ mIndex, "Shadows", "polygon offset units" };
        SettingValue<float> mNormalOffsetDistance{ mIndex, "Shadows", "normal offset distance" };
        SettingValue<bool> mUseFrontFaceCulling{ mIndex, "Shadows", "use front face culling" };
        SettingValue<bool> mActorShadows{ mIndex, "Shadows", "actor shadows" };
        SettingValue<bool> mPlayerShadows{ mIndex, "Shadows", "player shadows" };
        SettingValue<bool> mTerrainShadows{ mIndex, "Shadows", "terrain shadows" };
        SettingValue<bool> mObjectShadows{ mIndex, "Shadows", "object shadows" };
        SettingValue<bool> mEnableIndoorShadows{ mIndex, "Shadows", "enable indoor shadows" };
        // OpenEden (task 0395): a Skyrim interior's own key light casts the sun's cascades, objects included.
        SettingValue<bool> mNeutralInteriorSunShadows{ mIndex, "Shadows", "neutral interior sun shadows" };

        // OpenEden (task 0077): shadows from the nearest point lights.
        SettingValue<bool> mPointLightShadows{ mIndex, "Shadows", "point light shadows" };
        SettingValue<int> mPointLightShadowCount{ mIndex, "Shadows", "point light shadow count",
            makeClampSanitizerInt(1, 8) };
        SettingValue<int> mPointLightShadowResolution{ mIndex, "Shadows", "point light shadow resolution",
            makeClampSanitizerInt(128, 2048) };
        SettingValue<int> mPointLightShadowFilterTaps{ mIndex, "Shadows", "point light shadow filter taps",
            makeClampSanitizerInt(1, 16) };
        SettingValue<float> mPointLightShadowBias{ mIndex, "Shadows", "point light shadow bias",
            makeClampSanitizerFloat(0.25, 6) };
        SettingValue<bool> mPointLightShadowCache{ mIndex, "Shadows", "point light shadow cache" };
        SettingValue<int> mPointLightShadowRefreshFaces{ mIndex, "Shadows", "point light shadow refresh faces",
            makeClampSanitizerInt(1, 48) };
        SettingValue<int> mPointLightShadowRefreshFrames{ mIndex, "Shadows", "point light shadow refresh frames",
            makeClampSanitizerInt(2, 600) };
    };
}

#endif
