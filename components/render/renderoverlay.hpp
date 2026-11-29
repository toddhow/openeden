#ifndef OPENEDEN_COMPONENTS_RENDER_RENDEROVERLAY_H
#define OPENEDEN_COMPONENTS_RENDER_RENDEROVERLAY_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace Render::Overlay
{
    /*
     * The rendering settings overlay (task 0402, stage I1 of the Community Shaders parity plan; ideas only): a list of
     * the rendering features with an on/off switch and the main strength where one exists, and the state behind a
     * developer panel (Lua `openeden.renderoverlay`, files/data/openeden/renderoverlay.lua). No engine type here.
     *
     * The honest part: nearly every feature builds its passes and pipelines once, at start-up, from its setting. Only
     * the strengths marked `strengthLive` are read again while the game runs (the engine applies them from
     * RenderManager::applyOverlayLive or reads them every frame). Every other value is HELD by the model and written
     * to the settings only by save(); the panel marks it "restart needed" until the game starts with it.
     */

    /// One row of the panel: a feature, with an optional switch and an optional main strength.
    struct Feature
    {
        std::string_view group; // the tab
        std::string_view label;
        std::string_view category; // settings.cfg section of both keys
        std::string_view toggleKey; // empty: no switch (the feature is always there)
        std::string_view strengthKey; // empty: no slider
        float min = 0.f;
        float max = 1.f;
        float step = 0.05f;
        bool strengthLive = false; // the engine reads the strength again while it runs
        std::string_view needs; // what the feature needs on, for the panel's note ("" = nothing)
    };

    /// The catalogue, in panel order. Pure data: tested against settings-default.cfg.
    const std::vector<Feature>& features();

    /// The groups, in tab order.
    const std::vector<std::string_view>& groups();

    /// Ids: feature * 2 for its switch, feature * 2 + 1 for its slider.
    constexpr std::size_t toggleId(std::size_t feature)
    {
        return feature * 2;
    }
    constexpr std::size_t strengthId(std::size_t feature)
    {
        return feature * 2 + 1;
    }

    /// Where the values live (settings.cfg in the game; a map in the tests).
    class ValueStore
    {
    public:
        virtual ~ValueStore() = default;
        virtual bool getBool(std::string_view category, std::string_view key) const = 0;
        virtual float getFloat(std::string_view category, std::string_view key) const = 0;
        virtual void setBool(std::string_view category, std::string_view key, bool value) = 0;
        virtual void setFloat(std::string_view category, std::string_view key, float value) = 0;
        /// Writes the user settings file. Returns false when it could not.
        virtual bool save() = 0;
    };

    /// The last second's averages (the A/B readout).
    struct Timers
    {
        bool valid = false; // a second has passed since the start
        float frameMs = 0.f; // wall time of a frame
        bool haveGpu = false;
        float mainMs = 0.f; // GPU time of the main scene pass
        float gpuMs = 0.f; // GPU time of all timed passes together
    };

    class Model
    {
    public:
        explicit Model(std::unique_ptr<ValueStore> store);

        std::size_t featureCount() const { return features().size(); }
        std::size_t idCount() const { return features().size() * 2; }

        /// True when the id exists (the feature has that switch or slider).
        bool exists(std::size_t id) const;
        bool isToggle(std::size_t id) const { return id % 2 == 0; }
        /// A switch is 0 or 1. Not valid for an id that does not exist.
        float value(std::size_t id) const;
        /// Clamps (a switch to 0 or 1, a slider to its range, snapped to its step) and applies. A strength the engine
        /// reads while it runs goes to the store at once; every other value is held until save().
        void set(std::size_t id, float value);
        bool isLive(std::size_t id) const;
        /// The value is not what the running game was started with and the engine will not take it before a restart.
        bool needsRestart(std::size_t id) const;
        /// Any value differs from what is in the settings file (from the last save, or from start-up).
        bool dirty() const;
        /// Writes the held values and the live ones to the store and the file. Returns false on a write error.
        bool save();
        /// Puts every live value back to what the file holds, so that an unsaved experiment is not written when the
        /// game quits.
        void revertUnsaved();
        /// Back to the saved value of one feature's switch and strength.
        void resetFeature(std::size_t feature);
        /// Counts live changes; the engine re-applies when it moved.
        std::uint64_t liveRevision() const { return mLiveRevision; }
        /// Counts every change of any value (the panel redraws when it moved).
        std::uint64_t revision() const { return mRevision; }

        /// One frame: wall seconds, the main pass and the sum of all timed passes in ms (negative: not timed).
        void addFrame(float dtSeconds, float mainMs, float gpuMs);
        const Timers& timers() const { return mTimers; }

    private:
        std::string_view categoryOf(std::size_t id) const;
        std::string_view keyOf(std::size_t id) const;
        float readStore(std::size_t id) const;
        void writeStore(std::size_t id, float value);

        std::unique_ptr<ValueStore> mStore;
        std::vector<float> mStart; // what the game was started with
        std::vector<float> mSaved; // what the settings file holds
        std::vector<float> mPending; // what the panel shows
        std::uint64_t mLiveRevision = 0;
        std::uint64_t mRevision = 0;

        double mSeconds = 0.0;
        double mFrameSum = 0.0, mMainSum = 0.0, mGpuSum = 0.0;
        std::uint32_t mFrames = 0, mGpuFrames = 0;
        Timers mTimers;
    };

    /// The value a slider takes: inside the range and on its step (the range's end is always reachable).
    float snapToStep(float value, float min, float max, float step);
}

#endif
