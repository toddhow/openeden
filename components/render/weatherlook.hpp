#ifndef OPENEDEN_COMPONENTS_RENDER_WEATHERLOOK_H
#define OPENEDEN_COMPONENTS_RENDER_WEATHERLOOK_H

#include <string>
#include <string_view>

namespace Render::WeatherLook
{
    // Task 0094, stage W6: what the hardware tier does to the weather settings once `[Rendering] weather look` is
    // enhanced or dramatic. Pure (no settings, no device): the render manager hands it the raw settings and which of
    // them the user wrote, and reads the result once at start.
    //
    // With the preset `vanilla` nothing here changes anything, so the individual settings behave exactly as before.
    // With a preset, on the minimal and low tiers the heavy items (the cloud glow of a strike, the rain's splashes with
    // their ground probe, the volumetric storm haze) are dropped, and the quality names default to the tier's (low on
    // minimal and low; medium on medium; high on high, but the volumetric clouds stay medium on high since the budget
    // was measured there); a setting the user wrote is never touched ("a written value wins", as for the preset
    // itself).
    enum class Tier
    {
        Minimal,
        Low,
        Medium,
        High,
    };

    struct Inputs
    {
        bool mPresetActive = false; // `weather look` is not vanilla
        Tier mTier = Tier::High;
        bool mSplashes = false;
        bool mLightningClouds = false;
        bool mStormHaze = false;
        std::string_view mRainQuality = "medium";
        std::string_view mCloudQuality = "medium";
        std::string_view mBoltDetail = "medium";
        // Which of them the user wrote in settings.cfg.
        bool mSplashesWritten = false;
        bool mLightningCloudsWritten = false;
        bool mStormHazeWritten = false;
        bool mRainQualityWritten = false;
        bool mCloudQualityWritten = false;
        bool mBoltDetailWritten = false;
    };

    struct Effective
    {
        bool mSplashes = false;
        bool mLightningClouds = false;
        bool mStormHaze = false;
        std::string mRainQuality;
        std::string mCloudQuality;
        std::string mBoltDetail;
        bool mHeavyItemsCut = false; // something above was switched off by the tier
    };

    /// Heavy items run on the medium and high tiers only.
    inline bool heavyItemsAllowed(Tier tier)
    {
        return tier == Tier::Medium || tier == Tier::High;
    }

    /// The quality name a tier chooses when nobody wrote one. `cloud`: the volumetric clouds (never above medium).
    inline const char* qualityFor(Tier tier, bool cloud)
    {
        switch (tier)
        {
            case Tier::Minimal:
            case Tier::Low:
                return "low";
            case Tier::Medium:
                return "medium";
            case Tier::High:
                break;
        }
        return cloud ? "medium" : "high";
    }

    inline Effective resolve(const Inputs& in)
    {
        Effective out;
        out.mSplashes = in.mSplashes;
        out.mLightningClouds = in.mLightningClouds;
        out.mStormHaze = in.mStormHaze;
        out.mRainQuality = std::string(in.mRainQuality);
        out.mCloudQuality = std::string(in.mCloudQuality);
        out.mBoltDetail = std::string(in.mBoltDetail);
        if (!in.mPresetActive)
            return out;
        if (!heavyItemsAllowed(in.mTier))
        {
            const auto cut = [&out](bool& value, bool written) {
                if (value && !written)
                {
                    value = false;
                    out.mHeavyItemsCut = true;
                }
            };
            cut(out.mSplashes, in.mSplashesWritten);
            cut(out.mLightningClouds, in.mLightningCloudsWritten);
            cut(out.mStormHaze, in.mStormHazeWritten);
        }
        if (!in.mRainQualityWritten)
            out.mRainQuality = qualityFor(in.mTier, false);
        if (!in.mBoltDetailWritten)
            out.mBoltDetail = qualityFor(in.mTier, false);
        if (!in.mCloudQualityWritten)
            out.mCloudQuality = qualityFor(in.mTier, true);
        return out;
    }
}

#endif
