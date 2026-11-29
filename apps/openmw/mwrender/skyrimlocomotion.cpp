#include "skyrimlocomotion.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include <cstdlib>

#include <components/debug/debuglog.hpp>
#include <components/misc/loadtrace.hpp>

namespace MWRender::SkyrimLocomotion
{
    namespace
    {
        // A frame longer than this counts as this long: a pause (a loading screen, a breakpoint) must not throw the
        // smoothed speed or the cycle phase.
        constexpr float kMaxStep = 0.1f;
        // A weight below this is not worth sampling a clip for.
        constexpr float kMinWeight = 1e-4f;
    }

    Controller::Controller(SkyrimIdle::ClipFuture idle, SkyrimIdle::ClipFuture walk, SkyrimIdle::ClipFuture run,
        BoneMap bones, float idlePhaseFraction, HavokPack::Gait::Params params)
        : mParams(params)
        , mIdlePhaseFraction(idlePhaseFraction)
    {
        hints.autoPlay = true;
        mIdle.mFuture = std::move(idle);
        mWalk.mFuture = std::move(walk);
        mRun.mFuture = std::move(run);
        // The union of the bones, ordered by name so that the slots do not depend on the hash map's order.
        std::vector<std::pair<std::string, vsg::ref_ptr<Anim::Transform>>> sorted(bones.begin(), bones.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        mTargets.reserve(sorted.size());
        mIndex.reserve(sorted.size());
        for (auto& [name, node] : sorted)
        {
            mIndex.emplace(name, static_cast<int>(mTargets.size()));
            mTargets.push_back(std::move(node));
        }
        mAccum.resize(mTargets.size());
        mAccumWeight.resize(mTargets.size());
    }

    void Controller::playGesture(std::string_view name, bool shared)
    {
        if (!mGestureLoader || mGestureBusy.load(std::memory_order_relaxed))
            return;
        SkyrimIdle::ClipFuture clip = mGestureLoader(name, shared);
        std::scoped_lock lock(mGestureMutex);
        mGestureRequest = std::move(clip);
        mGestureRequested = true;
        mGestureBusy.store(true, std::memory_order_relaxed);
    }

    void Controller::poll(Slot& slot) const
    {
        if (!slot.mPending)
            return;
        if (!slot.mFuture.valid())
        {
            slot.mPending = false;
            return;
        }
        if (slot.mFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        slot.mPending = false;
        slot.mClip = slot.mFuture.get();
        slot.mFuture = {};
        if (!slot.mClip)
            return;
        const std::size_t tracks = slot.mClip->mClip.mNumTransformTracks;
        slot.mBone.assign(tracks, -1);
        std::size_t bound = 0;
        for (std::size_t i = 0; i < tracks && i < slot.mClip->mTrackBones.size(); ++i)
        {
            const auto it = mIndex.find(slot.mClip->mTrackBones[i]);
            if (it != mIndex.end())
            {
                slot.mBone[i] = it->second;
                ++bound;
            }
        }
        if (bound == 0)
        {
            slot.mClip.reset(); // a clip of another skeleton: as if it were missing
            return;
        }
        slot.mScratch.resize(tracks);
    }

    void Controller::run(vsg::Object&, float groupTime) const
    {
        Misc::LoadTrace::Scope trace("skyrimlocomotion.run");
        // Task 0452: the gesture's own clock. It follows the group time; while the group time stands still (a
        // conversation box pauses the simulation) it follows the wall clock, so a gesture plays in front of an open box
        // too.
        const float pausedBefore = mGestureClock.paused();
        mGestureClock.advance(groupTime, wallSeconds());
        // Task 0459: behind an open conversation box the body does not move, so the ground speed it last measured is
        // stale: the person stops walking on the spot and stands.
        const bool behindBox = mGestureClock.paused() > pausedBefore;
        // Task 0455: the idle sway, the fidgets and the gait follow the same clock (the group time, plus the wall time
        // that passed while it stood still), so a person in front of an open conversation box does not freeze.
        const float time = groupTime + mGestureClock.paused();
        poll(mIdle);
        poll(mWalk);
        poll(mRun);
        if (mHaveFidget)
            poll(mFidget);
        // Task 0452: take a waiting gesture request, then follow its clip's decode.
        {
            std::scoped_lock lock(mGestureMutex);
            if (mGestureRequested)
            {
                mGestureRequested = false;
                mGesture = Slot();
                mGesture.mFuture = std::move(mGestureRequest);
                mGestureRequest = {};
                mGestureActive = true;
                mGestureStarted = false;
                mGestureAsked = mGestureClock.now();
            }
        }
        if (mGestureActive)
            poll(mGesture);
        mState.mIdleReady = mIdle.ready();
        mState.mWalkReady = mWalk.ready();
        mState.mRunReady = mRun.ready();

        float target = mGroundSpeed.load(std::memory_order_relaxed);
        // Developer aid: a constant ground speed for every actor, to look at a cycle on a standing NPC.
        static const float sForced = [] {
            const char* v = std::getenv("OPENEDEN_NEUTRAL_LOCO_FORCE");
            return v ? static_cast<float>(std::atof(v)) : -1.f;
        }();
        if (sForced >= 0.f)
            target = sForced;
        if (!std::isfinite(target) || target < 0.f || behindBox)
            target = 0.f;
        float dt = 0.f;
        if (mHaveTime)
            dt = std::clamp(time - mLastTime, 0.f, kMaxStep);
        else
            mState.mSmoothedSpeed = target; // the first frame: no ramp from nothing
        mHaveTime = true;
        mLastTime = time;
        // Developer aid (task 0432): OPENEDEN_NEUTRAL_LOCO_NOFALL=1 smooths a stop with the slow time constant as
        // before the quick fall, for a before and after from one executable.
        static const bool sNoFall = std::getenv("OPENEDEN_NEUTRAL_LOCO_NOFALL") != nullptr;
        HavokPack::Gait::Params smoothing = mParams;
        if (sNoFall)
            smoothing.mFallTau = smoothing.mSmoothTau;
        mState.mSmoothedSpeed = HavokPack::Gait::followSpeed(mState.mSmoothedSpeed, target, dt, smoothing, mFall);

        // One gait at a time: the gait follows the speed with a hysteresis band and the cycles cross-fade over
        // Params::mCrossFade. On the first frame the gait is simply the speed's (no fade from nothing).
        const bool firstFrame = !mHaveGait;
        mHaveGait = true;
        mIsRun = HavokPack::Gait::wantRun(mState.mSmoothedSpeed, mIsRun, mParams);
        if (firstFrame)
            mState.mRunMix = mIsRun ? 1.f : 0.f;
        else
            mState.mRunMix = HavokPack::Gait::advanceRunMix(mState.mRunMix, mIsRun, dt, mParams.mCrossFade);
        HavokPack::Gait::Weights w = HavokPack::Gait::weights(mState.mSmoothedSpeed, mState.mRunMix, mParams);
        // A gait whose clip is missing or not decoded yet hands its weight to the next slower one.
        if (!mRun.ready())
        {
            w.mWalk += w.mRun;
            w.mRun = 0.f;
        }
        if (!mWalk.ready())
        {
            w.mIdle += w.mWalk;
            w.mWalk = 0.f;
        }
        mState.mWeights = w;

        if (w.mCyclesPerSecond > 0.f)
            mState.mPhase = HavokPack::Gait::advancePhase(mState.mPhase, w.mCyclesPerSecond, dt);
        else
            mState.mPhase = 0.f; // a stop; the next start begins with the left foot

        std::fill(mAccumWeight.begin(), mAccumWeight.end(), 0.f);
        const auto add = [this](Slot& slot, float weight, float clipTime) {
            if (weight < kMinWeight || !slot.ready())
                return;
            HavokPack::samplePose(*slot.mClip, clipTime, slot.mScratch);
            for (std::size_t i = 0; i < slot.mBone.size(); ++i)
            {
                const int bone = slot.mBone[i];
                if (bone < 0)
                    continue;
                float& have = mAccumWeight[bone];
                if (have <= 0.f)
                    mAccum[bone] = slot.mScratch[i];
                else
                    mAccum[bone] = HavokPack::Gait::blend(mAccum[bone], slot.mScratch[i], weight / (have + weight));
                have += weight;
            }
        };
        if (mIdle.ready() && !mIdleOffsetSet)
        {
            mIdleOffsetSet = true;
            mIdleOffset = mIdlePhaseFraction * mIdle.mClip->mClip.mDuration;
        }
        // Task 0361: while the actor stands, its idle variant takes over for a few seconds now and then.
        float fidgetWeight = 0.f;
        float fidgetTime = 0.f;
        if (mHaveFidget && mFidget.ready() && w.mIdle > 0.f)
        {
            const HavokPack::Fidget::Play play
                = HavokPack::Fidget::at(mFidgetSchedule, time, mFidget.mClip->mClip.mDuration);
            fidgetWeight = play.mWeight;
            fidgetTime = play.mClipTime;
        }
        static const bool sFidgetTrace = std::getenv("OPENEDEN_NEUTRAL_LOCO_TRACE") != nullptr;
        if (sFidgetTrace && mHaveFidget && (fidgetWeight > 0.f) != (mState.mFidgetWeight > 0.f))
            Log(Debug::Info) << "NFIDGET " << mTraceName << " t=" << time << (fidgetWeight > 0.f ? " starts" : " ends")
                             << " clip=" << (mFidget.ready() ? "ready" : "missing")
                             << " first=" << mFidgetSchedule.mFirst << " period=" << mFidgetSchedule.mPeriod;
        // Task 0452: a speaking gesture takes the place of the idle variant while it plays.
        float gestureWeight = 0.f;
        float gestureTime = 0.f;
        if (mGestureActive)
        {
            if (!mGesture.mPending && !mGesture.ready())
            {
                mGestureActive = false; // the clip does not exist or does not fit this skeleton
                mGestureBusy.store(false, std::memory_order_relaxed);
            }
            else if (mGesture.mPending && mGestureClock.now() - mGestureAsked > 2.f)
            {
                mGestureActive = false; // still decoding: the line is long over
                mGesture = Slot();
                mGestureBusy.store(false, std::memory_order_relaxed);
            }
            else if (mGesture.ready())
            {
                if (!mGestureStarted)
                {
                    mGestureStarted = true;
                    mGestureStart = mGestureClock.now();
                }
                gestureTime = mGestureClock.now() - mGestureStart;
                gestureWeight = HavokPack::TalkGesture::weight(gestureTime, mGesture.mClip->mClip.mDuration);
                if (gestureTime >= std::min(mGesture.mClip->mClip.mDuration, HavokPack::TalkGesture::kMaxSeconds))
                {
                    mGestureActive = false;
                    mGesture = Slot();
                    mGestureBusy.store(false, std::memory_order_relaxed);
                    gestureWeight = 0.f;
                }
            }
        }
        if (gestureWeight > 0.f)
            fidgetWeight = 0.f;
        mState.mFidgetWeight = fidgetWeight;
        add(mIdle, w.mIdle * (1.f - fidgetWeight) * (1.f - gestureWeight), time + mIdleOffset);
        if (fidgetWeight > 0.f)
            add(mFidget, w.mIdle * fidgetWeight, fidgetTime);
        if (gestureWeight > 0.f)
            add(mGesture, w.mIdle * gestureWeight, gestureTime);
        if (mWalk.ready())
            add(mWalk, w.mWalk,
                HavokPack::Gait::clipTime(mState.mPhase, mParams.mWalkLeftFoot, mWalk.mClip->mClip.mDuration));
        if (mRun.ready())
            add(mRun, w.mRun,
                HavokPack::Gait::clipTime(mState.mPhase, mParams.mRunLeftFoot, mRun.mClip->mClip.mDuration));

        for (std::size_t i = 0; i < mTargets.size(); ++i)
            if (mAccumWeight[i] > 0.f && mTargets[i])
                SkyrimIdle::apply(mAccum[i], *mTargets[i]);

        // Developer trace (one getenv for the process): the blend of every 10th run of a moving actor.
        static const bool sTrace = std::getenv("OPENEDEN_NEUTRAL_LOCO_TRACE") != nullptr;
        // Task 0432: OPENEDEN_NEUTRAL_LOCO_TRACE=2 logs every run, not every 10th (the stop and the gait switch take a
        // few frames).
        static const unsigned sTraceEvery = [] {
            const char* v = std::getenv("OPENEDEN_NEUTRAL_LOCO_TRACE");
            return v != nullptr && v[0] == '2' ? 1u : 10u;
        }();
        // The ground speed the cycle rate implies (cycles a second times the mixed stride): equal to the smoothed speed
        // outside the idle's fade, which is the foot-slide measure of the in-game check.
        const float gait = w.mWalk + w.mRun;
        const float played = w.mCyclesPerSecond
            * (gait > 0.f ? mParams.mWalkStride + (mParams.mRunStride - mParams.mWalkStride) * (w.mRun / gait)
                          : mParams.mWalkStride);
        // The playback rate of the cycle shown (1.0 is the clip at its own speed).
        const float walkSeconds = mWalk.ready() ? mWalk.mClip->mClip.mDuration : 1.f;
        const float runSeconds = mRun.ready() ? mRun.mClip->mClip.mDuration : 1.f;
        const float cycleSeconds = walkSeconds + (runSeconds - walkSeconds) * mState.mRunMix;
        if (sTrace && (mState.mSmoothedSpeed > 1.f || target > 0.f) && (++mTraceCounter % sTraceEvery) == 0)
            Log(Debug::Info) << "NLOCO " << mTraceName << " t=" << time << " target=" << target
                             << " smoothed=" << mState.mSmoothedSpeed << " idle=" << w.mIdle << " walk=" << w.mWalk
                             << " run=" << w.mRun << " phase=" << mState.mPhase << " cps=" << w.mCyclesPerSecond
                             << " played=" << played << " mix=" << mState.mRunMix
                             << " rate=" << w.mCyclesPerSecond * cycleSeconds;
    }
}
