#include "renderoverlay.hpp"

#include <algorithm>
#include <cmath>

namespace Render::Overlay
{
    namespace
    {
        constexpr std::string_view sPost = "Exposure and post";
        constexpr std::string_view sSky = "Sky and atmosphere";
        constexpr std::string_view sMaterials = "Shadows and materials";
        constexpr std::string_view sWater = "Water";
        constexpr std::string_view sGrass = "Grass and foliage";

        // Task 0402. Which strengths are live was read from the code, not assumed
        // (docs/tasks/0402-rendering-overlay.md):
        //  - hdr exposure, hdr bloom strength, ao strength, sss strength: RenderManager::applyOverlayLive writes the
        //    tonemap's parameters (bloom, ao and sss only if the pass exists);
        //  - volumetrics density, volumetric clouds density: read every frame by RenderManager::updateVolume and
        //    updateCloudVolume;
        //  - grass collision strength: read every frame by RenderManager::setGrassActors;
        //  - neutral tree sway strength: applyOverlayLive calls SkyrimTreeSway::Driver::setStrength.
        // Every switch, and every other strength, is read once at start-up (the pass or pipeline is built from it).
        const std::vector<Feature> sFeatures = {
            { sPost, "HDR exposure", "Rendering", "", "hdr exposure", -4.f, 4.f, 0.1f, true, "hdr" },
            { sPost, "Bloom", "Rendering", "hdr bloom", "hdr bloom strength", 0.f, 0.3f, 0.01f, true, "hdr" },
            { sPost, "Auto exposure", "Rendering", "auto exposure", "auto exposure key", 0.02f, 0.4f, 0.01f, false,
                "hdr" },
            { sPost, "Ambient occlusion", "Rendering", "ao", "ao strength", 0.f, 4.f, 0.1f, true, "hdr, gbuffer, pbr" },
            { sPost, "Skin scattering", "Rendering", "sss", "sss strength", 0.f, 1.f, 0.05f, true, "hdr, gbuffer" },
            { sPost, "Depth of field", "Rendering", "depth of field", "depth of field max blur", 0.f, 4.f, 0.1f, false,
                "hdr, gbuffer" },
            { sPost, "Motion blur", "Rendering", "motion blur", "motion blur max blur", 0.f, 8.f, 0.5f, false,
                "hdr, gbuffer" },
            { sPost, "Lens effects", "Rendering", "lens effects", "lens vignette", 0.f, 1.f, 0.05f, false, "hdr" },
            { sPost, "Lens raindrops", "Rendering", "lens raindrops", "lens raindrop density", 0.f, 2.f, 0.1f, false,
                "hdr" },
            { sPost, "Temporal anti-aliasing", "Rendering", "taa", "taa sharpness", 0.f, 1.f, 0.05f, false,
                "hdr, gbuffer" },
            { sPost, "Screen space reflections", "Rendering", "screen space reflections", "ssr strength", 0.f, 2.f,
                0.1f, false, "hdr, gbuffer, pbr" },

            { sSky, "Physical atmosphere", "Rendering", "physical atmosphere", "physical atmosphere intensity", 0.f,
                3.f, 0.1f, false, "hdr, gbuffer" },
            { sSky, "Height fog", "Rendering", "height fog", "height fog density", 0.f, 4.f, 0.1f, false,
                "physical atmosphere" },
            { sSky, "Physical sun", "Rendering", "physical sun", "physical sun intensity", 1.f, 40.f, 1.f, false,
                "physical atmosphere" },
            { sSky, "Aurora", "Rendering", "aurora", "aurora intensity", 0.f, 2.f, 0.1f, false, "hdr, atmosphere" },
            { sSky, "Volumetric fog", "Rendering", "volumetrics", "volumetrics density", 0.f, 8.f, 0.1f, true, "hdr" },
            { sSky, "Volumetric clouds", "Rendering", "volumetric clouds", "volumetric clouds density", 0.f, 4.f, 0.1f,
                true, "hdr, atmosphere" },
            { sSky, "Cloud shadows", "Rendering", "cloud shadows", "cloud shadow strength", 0.f, 1.f, 0.05f, false,
                "hdr" },
            { sSky, "Wetness and puddles", "Rendering", "wetness", "wetness strength", 0.f, 1.f, 0.05f, false, "hdr" },
            { sSky, "Snow and ash cover", "Rendering", "cover", "cover strength", 0.f, 1.f, 0.05f, false, "hdr" },

            { sMaterials, "Shadows", "Shadows", "enable shadows", "", 0.f, 1.f, 1.f, false, "" },
            { sMaterials, "Point light shadows", "Shadows", "point light shadows", "", 0.f, 1.f, 1.f, false,
                "hdr, gbuffer, pbr" },
            { sMaterials, "Physically based materials", "Rendering", "pbr", "", 0.f, 1.f, 1.f, false, "hdr, gbuffer" },
            { sMaterials, "GGX energy compensation", "Rendering", "pbr energy compensation", "", 0.f, 1.f, 1.f, false,
                "pbr" },
            { sMaterials, "Micro shadows", "Rendering", "micro shadows", "micro shadow strength", 0.f, 2.f, 0.1f, false,
                "pbr" },
            { sMaterials, "Parallax", "Rendering", "parallax", "parallax scale", 0.f, 4.f, 0.1f, false, "" },
            { sMaterials, "Baked light probes (interiors)", "Rendering", "gi", "gi strength", 0.f, 2.f, 0.1f, false,
                "hdr, gbuffer, pbr" },
            { sMaterials, "Sky visibility (exteriors)", "Rendering", "gi exterior", "gi exterior strength", 0.f, 2.f,
                0.1f, false, "gi" },
            { sMaterials, "Terrain variation", "Rendering", "terrain variation", "terrain variation strength", 0.f, 1.f,
                0.05f, false, "" },

            { sWater, "Shore blending", "Rendering", "water shore", "water shore fade", 1.f, 400.f, 1.f, false, "" },
            { sWater, "Caustics", "Rendering", "water caustics", "water caustics strength", 0.f, 8.f, 0.1f, false, "" },

            { sGrass, "Grass (game pack worlds)", "Game", "neutral grass", "", 0.f, 1.f, 1.f, false, "neutral world" },
            { sGrass, "Grass lighting", "Rendering", "grass lighting", "", 0.f, 1.f, 1.f, false, "neutral grass" },
            { sGrass, "Grass collision", "Rendering", "grass collision", "grass collision strength", 0.f, 2.f, 0.1f,
                true, "neutral grass" },
            { sGrass, "Tree sway (game pack worlds)", "Game", "neutral tree sway", "neutral tree sway strength", 0.f,
                2.5f, 0.1f, true, "neutral world" },
            { sGrass, "Foliage translucency", "Rendering", "translucency", "translucency strength", 0.f, 2.f, 0.1f,
                false, "" },
        };

        const std::vector<std::string_view> sGroups = { sPost, sSky, sMaterials, sWater, sGrass };
    }

    const std::vector<Feature>& features()
    {
        return sFeatures;
    }

    const std::vector<std::string_view>& groups()
    {
        return sGroups;
    }

    float snapToStep(float value, float min, float max, float step)
    {
        if (!(value == value)) // NaN
            return min;
        value = std::clamp(value, min, max);
        if (!(step > 0.f))
            return value;
        const float snapped = std::clamp(min + std::round((value - min) / step) * step, min, max);
        // The end of the range is always reachable, even when it is not on the step's grid.
        return std::abs(max - value) < std::abs(snapped - value) ? max : snapped;
    }

    Model::Model(std::unique_ptr<ValueStore> store)
        : mStore(std::move(store))
    {
        const std::size_t count = idCount();
        mStart.assign(count, 0.f);
        for (std::size_t id = 0; id < count; ++id)
            if (exists(id))
                mStart[id] = readStore(id);
        mSaved = mStart;
        mPending = mStart;
    }

    bool Model::exists(std::size_t id) const
    {
        if (id >= idCount())
            return false;
        const Feature& feature = features()[id / 2];
        return isToggle(id) ? !feature.toggleKey.empty() : !feature.strengthKey.empty();
    }

    std::string_view Model::categoryOf(std::size_t id) const
    {
        return features()[id / 2].category;
    }

    std::string_view Model::keyOf(std::size_t id) const
    {
        const Feature& feature = features()[id / 2];
        return isToggle(id) ? feature.toggleKey : feature.strengthKey;
    }

    float Model::readStore(std::size_t id) const
    {
        if (isToggle(id))
            return mStore->getBool(categoryOf(id), keyOf(id)) ? 1.f : 0.f;
        const Feature& feature = features()[id / 2];
        return std::clamp(mStore->getFloat(categoryOf(id), keyOf(id)), feature.min, feature.max);
    }

    void Model::writeStore(std::size_t id, float value)
    {
        if (isToggle(id))
            mStore->setBool(categoryOf(id), keyOf(id), value >= 0.5f);
        else
            mStore->setFloat(categoryOf(id), keyOf(id), value);
    }

    float Model::value(std::size_t id) const
    {
        return exists(id) ? mPending[id] : 0.f;
    }

    bool Model::isLive(std::size_t id) const
    {
        return exists(id) && !isToggle(id) && features()[id / 2].strengthLive;
    }

    bool Model::needsRestart(std::size_t id) const
    {
        return exists(id) && !isLive(id) && mPending[id] != mStart[id];
    }

    void Model::set(std::size_t id, float value)
    {
        if (!exists(id))
            return;
        const Feature& feature = features()[id / 2];
        value = isToggle(id) ? (value >= 0.5f ? 1.f : 0.f) : snapToStep(value, feature.min, feature.max, feature.step);
        if (value == mPending[id])
            return;
        mPending[id] = value;
        ++mRevision;
        if (isLive(id))
        {
            writeStore(id, value);
            ++mLiveRevision;
        }
    }

    bool Model::dirty() const
    {
        for (std::size_t id = 0; id < idCount(); ++id)
            if (exists(id) && mPending[id] != mSaved[id])
                return true;
        return false;
    }

    bool Model::save()
    {
        for (std::size_t id = 0; id < idCount(); ++id)
        {
            if (!exists(id))
                continue;
            if (!isLive(id) && mPending[id] != mSaved[id])
                writeStore(id, mPending[id]);
            mSaved[id] = mPending[id];
        }
        ++mRevision;
        return mStore->save();
    }

    void Model::revertUnsaved()
    {
        for (std::size_t id = 0; id < idCount(); ++id)
            if (isLive(id) && readStore(id) != mSaved[id])
                writeStore(id, mSaved[id]);
    }

    void Model::resetFeature(std::size_t feature)
    {
        for (std::size_t id = toggleId(feature); id <= strengthId(feature); ++id)
            set(id, mSaved[id]);
    }

    void Model::addFrame(float dtSeconds, float mainMs, float gpuMs)
    {
        if (!(dtSeconds > 0.f) || dtSeconds > 5.f)
            return; // a loading frame is not a frame
        mSeconds += dtSeconds;
        mFrameSum += dtSeconds * 1000.0;
        ++mFrames;
        if (mainMs >= 0.f && gpuMs >= 0.f)
        {
            mMainSum += mainMs;
            mGpuSum += gpuMs;
            ++mGpuFrames;
        }
        if (mSeconds >= 0.999) // 100 frames of 0.01f are 0.99999997 s
        {
            mTimers.valid = true;
            mTimers.frameMs = static_cast<float>(mFrameSum / mFrames);
            mTimers.haveGpu = mGpuFrames > 0;
            mTimers.mainMs = mGpuFrames > 0 ? static_cast<float>(mMainSum / mGpuFrames) : 0.f;
            mTimers.gpuMs = mGpuFrames > 0 ? static_cast<float>(mGpuSum / mGpuFrames) : 0.f;
            mSeconds = mFrameSum = mMainSum = mGpuSum = 0.0;
            mFrames = mGpuFrames = 0;
            ++mRevision;
        }
    }
}
