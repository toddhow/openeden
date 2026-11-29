#ifndef OPENMW_MWRENDER_SKYRIMLOCOMOTION_HPP
#define OPENMW_MWRENDER_SKYRIMLOCOMOTION_HPP

// Task 0148 (M-S3, locomotion, `[Game] neutral actor locomotion`): a neutral Skyrim actor blends the standing idle with
// the walk and run cycles of its sex (mt_walkforward / mt_runforward, decoded on workers like the idle of task 0145) by
// its measured ground speed. The maths is in components/havokpack/locomotion.hpp (Gait::weights and friends).
//
// Why not CreativeMotion's blend (task 0124)? CreativeMotion's runtime converts clips to opas::anim::Clip and drives
// them from Morrowind's group table (MWAnim::Play); a Skyrim neutral actor is a bare MWAnim::ObjectAnimation with no
// Play and no CharacterController, and its clips are Havok clips read by components/havokpack. Taking this slice
// through CM would need the havok-to-opas clip conversion plus the AnimSet of task 0124 stage C1, neither of which
// exists. So this slice extends the 0145 controller: the same clip futures, the same bone writes, three clips instead
// of one, and a pure blend that a CM graph can replace later (Gait::weights is the whole decision).
//
// Threads: the controller is created on the main thread (Scene::insertNeutralActor); setGroundSpeed is called on the
// main thread (World::doPhysics) and only stores a relaxed atomic float; run() is called by the object's update (an
// update worker for some objects), one object at a time. run() allocates nothing once a clip is resolved: scratch and
// accumulator buffers are sized when the clips are resolved. Nothing in it blocks (futures are polled with a zero
// wait).

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <vsg/core/ref_ptr.h>

#include <components/animation/controller.hpp>
#include <components/animation/transform.hpp>
#include <components/havokpack/idlefidget.hpp>
#include <components/havokpack/locomotion.hpp>
#include <components/havokpack/talkgesture.hpp>

#include "skyrimidle.hpp"
#include "unpausedclock.hpp"

namespace MWRender::SkyrimLocomotion
{
    /// The clips a walking person plays (animations/<male|female>/<name>.hkx; task 0148 chose them from the listing of
    /// Skyrim - Animations.bsa: the other mt_walk* / mt_run* clips are the strafe and backward variants).
    inline constexpr std::string_view sWalkClip = "mt_walkforward";
    inline constexpr std::string_view sRunClip = "mt_runforward";

    class Controller : public Anim::Controller
    {
    public:
        using BoneMap = SkyrimIdle::Controller::BoneMap;

        /// `idlePhaseFraction` (0..1) is the idle's start, as in the idle controller. A null future is a clip that does
        /// not exist (its weight goes to the next slower gait, finally to the idle).
        Controller(SkyrimIdle::ClipFuture idle, SkyrimIdle::ClipFuture walk, SkyrimIdle::ClipFuture run, BoneMap bones,
            float idlePhaseFraction, HavokPack::Gait::Params params = {});

        /// Main thread. The actor's measured ground speed in units a second (0 when it stands or is blocked).
        /// A name for the developer trace (OPENEDEN_NEUTRAL_LOCO_TRACE): which actor a line belongs to.
        void setTraceName(std::string name) { mTraceName = std::move(name); }
        /// Task 0361: a one-shot idle variant (HavokPack::Fidget) laid over the standing idle on the actor's own
        /// schedule. Main thread, before the first run. A null future is a variant that does not exist: the plain idle.
        void setFidget(SkyrimIdle::ClipFuture clip, HavokPack::Fidget::Schedule schedule)
        {
            mFidget.mFuture = std::move(clip);
            mFidgetSchedule = schedule;
            mHaveFidget = true;
        }
        /// Task 0452 (`[Game] neutral actor talk gestures`): how this actor's gesture clips are loaded (the scene gives
        /// it the skeleton and sex). Main thread, before the first playGesture.
        using GestureLoader = std::function<SkyrimIdle::ClipFuture(std::string_view name, bool shared)>;
        void setGestureLoader(GestureLoader loader) { mGestureLoader = std::move(loader); }
        /// Task 0452: lays the named clip over the standing idle once, now (a rise, a hold and a fall:
        /// HavokPack::TalkGesture::weight), unless a gesture is still playing or ended less than kGapSeconds ago (the
        /// request is then dropped). Only a STANDING actor shows it (a walker's idle weight is 0). Main thread.
        void playGesture(std::string_view name, bool shared);
        void setGroundSpeed(float unitsPerSecond) { mGroundSpeed.store(unitsPerSecond, std::memory_order_relaxed); }

        void run(vsg::Object& target, float time) const override;

        /// What the last run did, for tests and the trace.
        struct State
        {
            HavokPack::Gait::Weights mWeights;
            float mSmoothedSpeed = 0.f;
            float mPhase = 0.f;
            float mRunMix = 0.f; ///< 0 the walk cycle, 1 the run cycle (cross-fading)
            bool mIdleReady = false;
            bool mWalkReady = false;
            bool mRunReady = false;
            float mFidgetWeight = 0.f; ///< task 0361: how much of the standing idle is the variant now
        };
        const State& state() const { return mState; }

    private:
        struct Slot
        {
            SkyrimIdle::ClipFuture mFuture;
            std::shared_ptr<const HavokPack::BoundClip> mClip;
            std::vector<int> mBone; // per track: index into mTargets, -1 for none
            std::vector<HavokPack::Transform> mScratch;
            bool mPending = true;
            bool ready() const { return mClip != nullptr; }
        };
        void poll(Slot& slot) const;

        std::atomic<float> mGroundSpeed{ 0.f };
        HavokPack::Gait::Params mParams;
        float mIdlePhaseFraction;

        mutable Slot mIdle, mWalk, mRun, mFidget;
        // Task 0452: the speaking gesture. A request (main thread) waits in mGestureRequest until run() takes it.
        GestureLoader mGestureLoader;
        mutable std::mutex mGestureMutex;
        mutable SkyrimIdle::ClipFuture mGestureRequest;
        mutable bool mGestureRequested = false;
        mutable Slot mGesture;
        mutable bool mGestureActive = false; ///< a gesture clip is chosen (decoding, or playing)
        mutable bool mGestureStarted = false;
        mutable float mGestureAsked = 0.f; ///< group time the request was taken
        mutable float mGestureStart = 0.f;
        mutable UnpausedClock mGestureClock; ///< see run()
        mutable std::atomic<bool> mGestureBusy{ false }; ///< a gesture is playing or waiting (read by playGesture)
        HavokPack::Fidget::Schedule mFidgetSchedule;
        bool mHaveFidget = false;
        mutable std::vector<vsg::ref_ptr<Anim::Transform>> mTargets;
        mutable std::unordered_map<std::string, int> mIndex; // bone name -> slot in mTargets
        mutable std::vector<HavokPack::Transform> mAccum;
        mutable std::vector<float> mAccumWeight;
        mutable float mIdleOffset = 0.f;
        mutable bool mIdleOffsetSet = false;
        mutable float mLastTime = 0.f;
        mutable bool mHaveTime = false;
        mutable bool mHaveGait = false;
        mutable bool mIsRun = false;
        mutable HavokPack::Gait::FallState mFall; ///< task 0432: the quick fall of the smoothed speed at a stop
        mutable unsigned mTraceCounter = 0;
        std::string mTraceName;
        mutable State mState;
    };
}

#endif
