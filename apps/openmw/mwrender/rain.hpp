#ifndef OPENEDEN_MWRENDER_RAIN_H
#define OPENEDEN_MWRENDER_RAIN_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <vector>

#include <vsg/core/Array.h>
#include <vsg/maths/vec3.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Descriptor.h>

#include <components/render/rainmath.hpp>

namespace Pipeline
{
    class Builder;
}
namespace vsgUtil
{
    class CompileContext;
}
namespace vsg
{
    class Options;
    class VertexDraw;
}

namespace MWRender
{
    /// The current weather's rain (Sky::getRainParameters; OpenMW's WeatherResult rain fields).
    struct RainParameters
    {
        bool enabled = false;
        float speed = 0.f;
        float diameter = 0.f;
        float minHeight = 0.f;
        float maxHeight = 0.f;
        float entranceSpeed = 1.f;
        int maxRaindrops = 0;
        float windSpeed = 0.f;
        float alpha = 1.f;
    };

    /**
     * @brief The raindrops of OpenMW's procedural rain, with no renderer (task 0012, V4): SkyManager::createRain and
     * its RainShooter, RainCounter and WrapAroundOperator at cf3dbd3aa7.
     *
     * Each step:
     * - Drops age by dt and are removed once they reach their one-second life.
     * - The survivors move by the rain velocity times dt, and against the camera's movement, so they keep their place
     *   in the world. The velocity is (0, speed * sin(a), -speed / cos(a)), with a = -atan(windSpeed / 50).
     * - Each coordinate is wrapped into the box around the camera: rain diameter by rain diameter by
     *   (min height + max height) / 2, centred on the camera.
     * - New drops are emitted at maxRaindrops / entranceSpeed * 20 per second, with the fraction carried over, at
     *   uniformly random places in the box. The emission time step is capped at 0.2 s, as OpenMW's RainCounter did, so
     *   a long frame does not release a burst. Emissions beyond the capacity are dropped and counted (dropped()).
     * - A drop's size grows linearly with its age, from 5 when emitted to 15 at the end of its life, as osgParticle
     *   interpolates a particle template's size range over its lifetime (OSG 3.6.5 Particle::update).
     *
     * Positions are relative to the camera. The random sequence is seeded, so a run is repeatable. step() allocates
     * nothing; the constructor allocates the capacity.
     */
    class RainSimulation
    {
    public:
        struct Drop
        {
            vsg::vec3 position; // relative to the camera
            float age = 0.f;
            float size = 0.f;
            // Task 0094 stage W1 (below): which emission this was, near (0) or far (1) layer, and whether it splashes.
            std::uint32_t serial = 0;
            std::uint8_t layer = 0;
            bool splash = false;
        };

        /// A ring on the ground (task 0094, W1), relative to the camera like the drops.
        struct Splash
        {
            vsg::vec3 position;
            float age = 0.f;
        };

        /// What the better rain needs besides the weather's own numbers. A default one is vanilla rain.
        struct StepContext
        {
            vsg::vec3 cameraPosition; // absolute, for the ground grid
            Render::Rain::Look look;
            float windDirX = 0.f; // the weather state's wind direction, used with look.windDirection
            float windDirY = 0.f;
            float intensity = 1.f; // the weather state's rain intensity, for the share of drops that splash
            const Render::Rain::GroundGrid* ground = nullptr;
            std::uint32_t frame = 0;
        };

        explicit RainSimulation(std::size_t capacity, unsigned seed = 1, std::size_t splashCapacity = 0);

        void step(float dt, const vsg::vec3& cameraMove, const RainParameters& parameters);
        void step(float dt, const vsg::vec3& cameraMove, const RainParameters& parameters, const StepContext& context);
        /// Removes every drop and the carried-over emission.
        void clear();

        std::size_t size() const { return mCount; }
        std::size_t capacity() const { return mDrops.size(); }
        /// Emissions dropped because the capacity was full, since construction.
        std::size_t dropped() const { return mDropped; }
        const Drop& operator[](std::size_t index) const { return mDrops[index]; }
        std::size_t splashCount() const { return mSplashCount; }
        const Splash& splash(std::size_t index) const { return mSplashes[index]; }
        /// Splashes that took the place of an older one because the table was full.
        std::size_t splashesReplaced() const { return mSplashesReplaced; }

    private:
        void addSplash(const vsg::vec3& position);

        std::vector<Drop> mDrops;
        std::vector<Splash> mSplashes;
        std::size_t mSplashCount = 0;
        std::size_t mSplashNext = 0;
        std::size_t mSplashesReplaced = 0;
        std::uint32_t mSerial = 0;
        std::size_t mCount = 0;
        std::size_t mDropped = 0;
        float mEmitCarry = 0.f;
        std::minstd_rand mRandom;
    };

    /**
     * @brief Draws RainSimulation's drops around the camera (task 0012, V4). Each drop is a quad 0.2 x 2 times its
     * size, tilted by the wind, as OpenMW's fixed particle alignment, with the raindrop texture, lit by the ambient
     * light and the sun, fogged, and faded by 0.6 times the precipitation alpha. Without the raindrop texture, rain is
     * not drawn and a warning is logged.
     *
     * Owned by RenderManager; update() runs on the main thread. Storage for kMaxDrops drops is created on first use, so
     * updating allocates nothing.
     */
    class Rain
    {
    public:
        /// Drops alive at once; the rate OpenMW emits for one second of a drop's life stays below this.
        static constexpr std::size_t kMaxDrops = 8192;
        /// The capacity vanilla rain uses (the better rain's tiers scale it, up to kMaxDrops).
        static constexpr std::size_t kVanillaDrops = 4096;

        using Parameters = RainParameters;

        Rain(const Pipeline::Builder& builder, vsg::ref_ptr<vsgUtil::CompileContext> compile,
            vsg::ref_ptr<const vsg::Options> textureOptions);
        ~Rain();

        vsg::ref_ptr<vsg::Group> node() const { return mRoot; }

        /// Task 0094 stage W6, for the frame counters: drops alive and splash rings alive (0 before the first update).
        std::size_t dropCount() const { return mSimulation ? mSimulation->size() : 0; }
        std::size_t splashCount() const { return mSimulation ? mSimulation->splashCount() : 0; }

        /// Discards drops under the occlusion map's surface (PrecipitationOccluder). Set before the first update.
        void setOcclusionMap(vsg::ref_ptr<vsg::Descriptor> map) { mOcclusionMap = std::move(map); }

        /// Task 0040: draw the rain as streaks that scatter the scene's light (lib/light/precipitation.glsl), fade out
        /// with distance and lengthen with the rain's speed. Set before the first update; off by default.
        void setLit(bool lit) { mLit = lit; }

        /// Task 0094 stage W1: the settings (before the first update) and, each frame, the weather state's rain
        /// numbers.
        void setLook(const Render::Rain::Look& look) { mLook = look; }
        void setWeather(float intensity, float windDirX, float windDirY)
        {
            mIntensity = intensity;
            mWindDirX = windDirX;
            mWindDirY = windDirY;
        }
        /// Finds the top of the ground under (x, y): a ray from `from` straight down to `to`; true with the hit height.
        using GroundProbe = std::function<bool(const vsg::vec3& from, const vsg::vec3& to, float& hitZ)>;
        void setGroundProbe(GroundProbe probe) { mProbe = std::move(probe); }

        /// Advances and redraws the rain; visible false (underwater, sky off) hides it and keeps it still.
        void update(float dt, const vsg::vec3& cameraPosition, const Parameters& parameters, bool visible);

    private:
        void create();
        void draw(const vsg::vec3& cameraPosition, const Parameters& parameters);
        void drawSplashes(const vsg::vec3& cameraPosition, const Parameters& parameters);
        void probeGround(const vsg::vec3& cameraPosition, const Parameters& parameters);

        const Pipeline::Builder& mBuilder;
        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mTextureOptions;
        vsg::ref_ptr<vsg::Group> mRoot;
        vsg::ref_ptr<vsg::Descriptor> mOcclusionMap;
        vsg::ref_ptr<vsg::Node> mContents;
        vsg::ref_ptr<vsg::VertexDraw> mDraw;
        vsg::ref_ptr<vsg::vec3Array> mVertices;
        vsg::ref_ptr<vsg::vec4Array> mColors;
        vsg::ref_ptr<vsg::vec2Array> mUvs;

        std::unique_ptr<RainSimulation> mSimulation;
        vsg::vec3 mLastCameraPosition;
        bool mHasLastCameraPosition = false;
        bool mUnavailable = false;
        bool mReportedOverflow = false;
        bool mLit = false;

        // Task 0094 stage W1.
        Render::Rain::Look mLook;
        float mIntensity = 1.f;
        float mWindDirX = 0.f;
        float mWindDirY = 0.f;
        GroundProbe mProbe;
        Render::Rain::GroundGrid mGround;
        std::uint32_t mFrame = 0;
        std::uint32_t mProbeCursor = 0;
        vsg::ref_ptr<vsg::Node> mSplashContents;
        vsg::ref_ptr<vsg::VertexDraw> mSplashDraw;
        vsg::ref_ptr<vsg::vec3Array> mSplashVertices;
        vsg::ref_ptr<vsg::vec4Array> mSplashColors;
    };
}

#endif
