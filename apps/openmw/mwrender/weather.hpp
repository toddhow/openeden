#ifndef VSGOPENMW_MWRENDER_SKY_H
#define VSGOPENMW_MWRENDER_SKY_H

// vsgopenmw-move-me("sky.hpp")

#include <components/misc/vsgmath.hpp>
#include <components/render/cloudgpu.hpp>
#include <components/render/weatherstate.hpp>
#include <components/vsgutil/composite.hpp>
#include <components/vsgutil/toggle.hpp>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <vsg/maths/quat.h>

#include "rain.hpp"

namespace Resource
{
    class ResourceSystem;
}
namespace vsgUtil
{
    class CompileContext;
}
namespace MWRender
{
    struct Atmosphere;
    class AtmosphereNight;
    class SkyStars;
    class Clouds;
    class Cirrus;
    class Aurora;
    class Rainbow;
    class PhysicalSky;
    class Sun;
    class Moon;
    struct WeatherResult;
    struct MoonState;

    /// Handles rendering of sky domes, celestial bodies as well as other objects that need to be rendered
    /// relative to the camera (e.g. weather particle effects)
    class Sky : public vsgUtil::Composite<vsg::Group>
    {
    public:
        Sky(Resource::ResourceSystem& resourceSystem, vsg::ref_ptr<vsgUtil::CompileContext> compile,
            bool occlusionQueryPrecise);
        ~Sky();

        vsg::ref_ptr<vsg::Node> resetNode();

        void update(float duration);

        void setEnabled(bool enabled);

        void setHour(double hour);
        ///< will be called even when sky is disabled.

        void setDate(int day, int month);
        ///< will be called even when sky is disabled.

        int getMasserPhase() const;
        ///< 0 new moon, 1 waxing or waning cresecent, 2 waxing or waning half,
        /// 3 waxing or waning gibbous, 4 full moon

        int getSecundaPhase() const;
        ///< 0 new moon, 1 waxing or waning cresecent, 2 waxing or waning half,
        /// 3 waxing or waning gibbous, 4 full moon

        void setMoonColour(bool red);
        ///< change Secunda colour to red

        void setWeather(const WeatherResult& weather);

        void setAtmosphereNightRoll(float roll);

        void sunEnable();

        void sunDisable();

        bool isEnabled();

        bool hasRain() const;

        float getRainIntensity() const;
        float getPrecipitationAlpha() const { return mPrecipitationAlpha; }

        void setRainSpeed(float speed);

        void setStormParticleDirection(const vsg::vec3& direction);

        /// The weather's particle effect model ("" for none) and its orientation (identity unless storming).
        const std::string& getParticleEffect() const { return mCurrentParticleEffect; }
        const vsg::quat& getParticleOrientation() const { return mParticleOrientation; }
        /// The current weather's rain, for Rain (task 0012).
        void getRainParameters(Rain::Parameters& out) const;

        /// OpenEden (task 0038): what the renderer needs to draw the clouds' shadows on the ground. The grids belong to
        /// the Sky and stay valid until the next call of setWeather or update; `valid` is false when cloud shadows are
        /// off or the weather has no cloud picture.
        struct CloudShadowInput
        {
            bool valid = false;
            const float* grid[2] = { nullptr, nullptr };
            float scroll = 0.f;
            float blend = 0.f;
            float share = 0.f;
            Render::Cloud::Rotation rotation[2] = { Render::Cloud::identityRotation, Render::Cloud::identityRotation };
        };
        CloudShadowInput getCloudShadow() const;

        /// OpenEden (task 0042): the ray-marched clouds. RenderManager gives the sky the resolved picture once the
        /// cloud passes exist; until then (and with the setting off) the sky is the vanilla one.
        void setVolumeClouds(vsg::ref_ptr<vsg::Descriptor> image);
        // Task 0364d1: the physical atmosphere's sky view table for the physical sky layer, and its per frame values.
        bool hasPhysicalSky() const;
        void setPhysicalSky(vsg::ref_ptr<vsg::Descriptor> skyView);
        void setPhysicalSkyFrame(const vsg::vec4& ambient, const vsg::vec4& diffuse);
        /// Task 0378 (stage D2): the sun disc's physical numbers (display encoded colour, how many times white, the
        /// disc's radius as a fraction of its quad's half width). Only for the procedural sun; applied after the
        /// weather's own colour every frame until cleared. `hasProceduralSun` is false with the textured sun.
        bool hasProceduralSun() const;
        void setPhysicalSun(const vsg::vec3& colour, float intensity, float radius);
        void setCirrusSunTint(const vsg::vec3& tint);
        void clearCirrusSunTint();
        void clearPhysicalSun();
        /// Task 0378 stage 3: lit moons are tinted by the air toward them (off clears it).
        void setPhysicalMoons(bool on, float radiusKm, float mieScale);
        /// What the cloud passes need each frame: the weather's coverage, the wind offsets in metres (wrapped by the
        /// noise tile), and the share of the sky the volume draws (0: the vanilla layers only).
        struct VolumeCloudInput
        {
            bool valid = false;
            float coverage = 0.f;
            float windX = 0.f;
            float windY = 0.f;
            float share = 0.f;
        };
        VolumeCloudInput getVolumeClouds() const;

        void setSunDirection(const vsg::vec3& direction);

        /// Task 0094 stage W5: what falls and how hard (the weather state), and the ground's wetness, for the rainbow
        /// and the tint of the wind storms. Main thread.
        void setPrecipitation(Render::WeatherState::Precipitation kind, float intensity)
        {
            mPrecipKind = kind;
            mPrecipIntensity = intensity;
        }
        void setRainWetness(float wetness) { mRainWetness = wetness; }

        void setMasserState(const MoonState& state);
        void setSecundaState(const MoonState& state);

        void setGlareTimeOfDayFade(float val);

        float getBaseWindSpeed() const { return mBaseWindSpeed; }
        vsg::vec4 getSkyColor() const { return mSkyColor; }
        float getLightSize() const { return mLightSize; }
        /// Task 0383: how much of the sun disc the last occlusion query saw (0 to 1) times the disc's alpha; 0 when the
        /// sun is off. The lens flare's strength.
        float getSunFlareVisibility();

    private:
        vsg::ref_ptr<vsg::Descriptor> getOrCreateCloudTexture(const std::string& file);
        void createRain();
        void destroyRain();
        void switchUnderwaterRain();
        void updateRainParameters();
        void updateParticleOrientation();
        void applyVolumeClouds(const WeatherResult& weather);
        void applyExtraClouds(const WeatherResult& weather);
        void applySunAndMoons(const WeatherResult& weather);
        void applyCirrus(const WeatherResult& weather);
        void applyAurora(const WeatherResult& weather);
        void updateAurora(float duration);
        void applyRainbow(const WeatherResult& weather);
        void updateRainbow(float duration);
        void updateCirrus(float duration);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        std::map<std::string, vsg::ref_ptr<vsg::Descriptor>> mCloudTextures;
        vsg::ref_ptr<const vsg::Options> mTextureOptions;
        vsg::ref_ptr<vsg::Switch> mSwitch;

        std::unique_ptr<Atmosphere> mAtmosphere;
        vsgUtil::Toggle<AtmosphereNight> mAtmosphereNight;
        vsgUtil::Toggle<SkyStars> mSkyStars; // task 0470: made only when the VFS has textures/sky/skystars.dds
        bool mSkyStarsOn = false;
        vsgUtil::Toggle<Clouds> mClouds;
        vsgUtil::Toggle<Clouds> mNextClouds;
        // Task 0127 stage W-S3: more cloud pictures over the first (a game pack's weather; empty for Morrowind, so
        // nothing extra is made), each with its own drift.
        std::vector<vsgUtil::Toggle<Clouds>> mExtraClouds;
        std::vector<float> mExtraCloudTimers;
        std::vector<float> mExtraCloudSpeeds;
        std::string mSunTextureName;
        std::string mSunGlareTextureName;
        bool mMasserAvailable = true;
        bool mSecundaAvailable = true;
        bool mLitMoons = false; // task 0127 stage W-S4, from the weather's result
        // Task 0378: the physical sun's numbers while it is on (the disc colour has no alpha: the weather's is kept)
        bool mPhysicalSunOn = false;
        vsg::vec3 mPhysicalSunColour{ 1.f, 1.f, 1.f };
        float mPhysicalSunIntensity = 0.f;
        float mPhysicalSunRadius = 0.f;
        float mPhysicalSunWeatherAlpha = 1.f;
        void applyPhysicalSun();
        vsgUtil::Toggle<Sun> mSun;
        vsgUtil::Toggle<Moon> mMasser;
        vsgUtil::Toggle<Moon> mSecunda;
        vsgUtil::Toggle<PhysicalSky> mPhysicalSky; // task 0364d1: made only with [Rendering] physical atmosphere
        vsgUtil::Toggle<Rainbow>
            mRainbow; // task 0094 stage W5: made only with [Rendering] rainbow (and hdr, atmosphere, slangc)
        vsgUtil::Toggle<Aurora> mAurora; // task 0389: made only with [Rendering] aurora (and hdr, atmosphere, slangc)
        vsgUtil::Toggle<Cirrus> mCirrus; // task 0079: made only with [Rendering] cirrus (and hdr, atmosphere, slangc)

        bool mIsStorm = false;

        int mDay = 0;
        int mMonth = 0;

        float mCloudAnimationTimer = 0.f;

        float mRainTimer = 0.f;

        // particle system rotation is independent of cloud rotation internally
        vsg::vec3 mStormParticleDirection;
        vsg::vec3 mStormDirection;
        vsg::vec3 mNextStormDirection;

        float mCloudBlendFactor = 0.f;
        // OpenEden (task 0038): the lit look of the clouds, and the weather's share of it (now, and heading for).
        bool mCloudsLit = false;
        // Cloud shadows (task 0038): whether they are on, the coarse grid of each cloud picture (built once per
        // picture, from its pixels), the two layers' current pictures and rotations (dome space to world).
        bool mCloudShadowsOn = false;
        std::map<std::string, std::vector<float>> mCloudGrids;
        std::map<std::string, float> mCloudMeanThickness; // task 0042: per picture, for the volumetric coverage
        const std::vector<float>* mCloudGrid[2] = { nullptr, nullptr };
        Render::Cloud::Rotation mCloudRotation[2]
            = { Render::Cloud::identityRotation, Render::Cloud::identityRotation };
        // Volumetric clouds (task 0042): the setting (the pictures' grids are built for the coverage), the resolved
        // picture once it exists, the share of the sky the volume draws now and heading for, the coverage the weather
        // gives (two layers, blended by the weather manager's factor) and the wind (double: it grows all session).
        bool mVolumeCloudsOn = false;
        // OpenEden (task 0042 follow-up): the volume's dome is lowered below the horizon and its fade is not applied.
        bool mVolumeHorizon = false;
        vsg::ref_ptr<vsg::Descriptor> mVolumeImage;
        float mVolumeShare = 0.f;
        float mVolumeShareTarget = 0.f;
        bool mVolumeShareSet = false;
        float mVolumeCoverage = 0.f;
        float mVolumeCoverageLogged = -1.f; // only to log a change
        double mVolumeWind[2] = { 0.0, 0.0 };
        // Cirrus (task 0079): the setting took effect (the cloud pictures' grids are then built for the weather share),
        // the share of the layer the weather allows now and heading for, the sum of the wind's drift along the layer's
        // wind (double: it grows all session; wrapped by the pattern's period) and of the simulation seconds (the
        // morph), the sun's true height, and what the settings gave.
        // Aurora (task 0389): the setting took effect, the share and its target, the simulation seconds (wrapped), the
        // night's strength and phase seed (latched while the share is 0).
        // Task 0094 stage W5: what falls (set by the render manager from the weather state), the ground's wetness, the
        // drawn sun's direction (unit, in the dome's frame), the weather's sun visibility and night fade, the rainbow's
        // share and its target.
        Render::WeatherState::Precipitation mPrecipKind = Render::WeatherState::Precipitation::None;
        float mPrecipIntensity = 0.f;
        float mRainWetness = 0.f;
        vsg::vec3 mSunDirection{ 0.f, 1.f, 0.f };
        bool mRainbowOn = false;
        bool mRainbowStorm = false;
        float mRainbowSunVisibility = 0.f;
        float mRainbowShare = 0.f;
        float mRainbowShareTarget = 0.f;
        float mRainbowShareLogged = 0.f; // only to log a change
        bool mAuroraOn = false;
        bool mAuroraNightSet = false;
        float mAuroraShare = 0.f;
        float mAuroraShareTarget = 0.f;
        float mAuroraNightStrength = 1.f;
        float mAuroraSeed = 0.f;
        double mAuroraSeconds = 0.0;
        bool mCirrusOn = false;
        bool mCirrusDebugOn = false; // a debug view is on: the vanilla cloud layers are not drawn
        float mCirrusShare = 0.f;
        float mCirrusShareTarget = 0.f;
        bool mCirrusShareSet = false;
        float mCirrusCoverageLogged = -1.f; // only to log a change
        bool mCirrusShareLogged = false; // the share was above 0 (to log when it reaches 0)
        double mCirrusDrift = 0.0;
        double mCirrusSeconds = 0.0;
        float mSunElevation = 0.f;
        vsg::vec3 mCirrusTint{ 1.f, 1.f, 1.f };
        bool mCirrusSunTintOn = false;
        vsg::vec3 mCirrusSunTint{ 1.f, 1.f, 1.f };
        float mCloudShare = 0.f;
        float mCloudShareTarget = 0.f;
        bool mCloudShareSet = false;
        float mCloudSpeed = 0.f;
        vsg::vec4 mSkyColor;

        std::string mCurrentParticleEffect;
        bool mRainRipplesEnabled = false;
        bool mSnowRipplesEnabled = false;
        vsg::quat mParticleOrientation;

        bool mRainEnabled = false;
        std::string mRainEffect;
        float mRainSpeed = 0.f;
        float mRainDiameter = 0.f;
        float mRainMinHeight = 0.f;
        float mRainMaxHeight = 0.f;
        float mRainEntranceSpeed = 1.f;
        int mRainMaxRaindrops = 0;
        float mWindSpeed = 0.f;
        float mBaseWindSpeed = 0.f;

        float mGlareTimeOfDayFade = 0.f;

        float mPrecipitationAlpha = 0.f;
        bool mDirtyParticlesEffect = false;

        vsg::vec4 mMoonScriptColor;
        float mLightSize{};
    };
}

#endif
