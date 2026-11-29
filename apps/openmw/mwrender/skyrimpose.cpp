#include "skyrimpose.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include <components/debug/debuglog.hpp>

#include <components/havokpack/idle.hpp>
#include <components/havokpack/oneshotfade.hpp>
#include <components/havokpack/paired.hpp>
#include <components/havokpack/talkgesture.hpp>

namespace MWRender::SkyrimPose
{
    Controller::Controller(const VFS::Manager& vfs, std::string skeletonNifPath, bool female, BoneMap bones)
        : mVfs(vfs)
        , mSkeleton(std::move(skeletonNifPath))
        , mFemale(female)
        , mBones(std::move(bones))
    {
        hints.autoPlay = true;
    }

    void Controller::setClip(std::string_view clip, bool perSex)
    {
        mGeneration.fetch_add(1, std::memory_order_relaxed);
        static const bool traceSet = std::getenv("OPENEDEN_SEAT_BLEND_TRACE") != nullptr;
        if (traceSet)
            Log(Debug::Info) << "SEATBLEND setClip " << static_cast<const void*>(this) << " " << clip;
        // Task 0449: a change from one chair idle to another goes through the game's transition clip (when the
        // archive has one) or a short pose cross-fade from the pose last drawn. Nothing else fades.
        std::string previous;
        bool wasDrawing = false;
        {
            const std::lock_guard lock(mMutex);
            previous = mName;
            wasDrawing = mTrackLast && mClip != nullptr;
        }
        // Developer aid: OPENEDEN_SEAT_BLEND_OFF makes every change a hard cut (the behaviour of task 0444), for A/B
        // frames.
        static const bool blendOff = std::getenv("OPENEDEN_SEAT_BLEND_OFF") != nullptr;
        const bool seatChange = !blendOff && wasDrawing && HavokPack::SeatBlend::isSeatIdle(previous)
            && HavokPack::SeatBlend::isSeatIdle(clip) && previous != clip;
        const std::string_view transition
            = seatChange ? HavokPack::SeatBlend::transitionClip(previous, clip) : std::string_view();
        const char* sex = perSex ? (mFemale ? "female" : "male") : "";
        SkyrimIdle::ClipFuture future;
        SkyrimIdle::ClipFuture nextFuture;
        if (!transition.empty())
        {
            future = SkyrimIdle::loadIdleAsync(mVfs, mSkeleton, sex, transition);
            nextFuture = SkyrimIdle::loadIdleAsync(mVfs, mSkeleton, sex, clip);
        }
        else if (!clip.empty())
            future = SkyrimIdle::loadIdleAsync(mVfs, mSkeleton, sex, clip);
        // The futures this call replaces are moved here and die after the lock is let go (declared first, so they are
        // destroyed last): a future that holds the last reference of a running read must not be waited for under the
        // mutex the update thread needs (review fix of task 0171).
        SkyrimIdle::ClipFuture oldClip;
        SkyrimIdle::ClipFuture oldNext;
        SkyrimClipMeta::MetaFuture oldMeta;
        const std::lock_guard lock(mMutex);
        mOnce = false;
        if (!HavokPack::SeatBlend::followsPausedClock(clip))
            mHoldPaused = mClock.paused();
        mLayered = false;
        mLayerInit = false;
        mLayerCarry = false;
        mLayerLast.clear();
        mLayerLastNodes.clear();
        mGazeBlocked.store(clip.find("sleep") != std::string_view::npos, std::memory_order_relaxed);
        mSampled = false;
        mPlaybackTime = 0.f;
        oldMeta = std::move(mMetaFuture);
        mMetaFuture = {};
        mMeta.reset();
        mActive = !clip.empty();
        mName = std::string(clip);
        mTrackLast = HavokPack::SeatBlend::isSeatIdle(clip);
        mFadeWanted = seatChange && mActive;
        mFadeWantedSeconds = HavokPack::SeatBlend::kFadeSeconds;
        mFading = false;
        mTransition = !transition.empty();
        oldNext = std::move(mNextFuture);
        mNextFuture = std::move(nextFuture);
        if (clip.empty())
        {
            mClip.reset();
            mTargets.clear();
            mLastNodes.clear();
            mLast.clear();
        }
        // Switching from one clip to another (the sit-down to the sitting loop, task 0135 stage S6f) keeps the old clip
        // playing until the new one is decoded and bound: no frame of the idle pose in between.
        oldClip = std::move(mFuture);
        mFuture = std::move(future);
        mPending = mActive;
        mNeedStart = mActive;
    }

    void Controller::playOnce(std::string_view clip, bool perSex, bool layered)
    {
        mGeneration.fetch_add(1, std::memory_order_relaxed);
        // Developer aid (task 0456): OPENEDEN_TURN_FADE_OFF makes every layered clip a hard cut again, for A/B runs.
        static const bool fadeOff = std::getenv("OPENEDEN_TURN_FADE_OFF") != nullptr;
        if (fadeOff)
            layered = false;
        if (clip.empty())
        {
            setClip({}, false);
            return;
        }
        SkyrimIdle::ClipFuture future
            = SkyrimIdle::loadIdleAsync(mVfs, mSkeleton, perSex ? (mFemale ? "female" : "male") : "", clip);
        SkyrimClipMeta::MetaFuture metaFuture
            = SkyrimClipMeta::loadAsync(mVfs, mFemale, mProject, std::string(clip), future);
        SkyrimIdle::ClipFuture oldClip; // see setClip: they die after the lock
        SkyrimIdle::ClipFuture oldNext;
        SkyrimClipMeta::MetaFuture oldMeta;
        const std::lock_guard lock(mMutex);
        // A layered clip that replaces a layered one that is drawing fades in from that one's last pose.
        mLayerCarry = layered && mLayered && mOnce && mClip != nullptr && !mLayerLast.empty();
        mLayered = layered;
        mLayerInit = false;
        if (!mLayerCarry)
        {
            mLayerLast.clear();
            mLayerLastNodes.clear();
        }
        mOnce = true;
        // A layered clip is a turn in place: the head keeps looking at whoever it looks at (task 0456), aimed by the
        // body that is drawn (SkyrimTurn); a combat clip leaves the head to the clip.
        mGazeBlocked.store(!layered, std::memory_order_relaxed);
        mName.clear();
        mTrackLast = false;
        mFadeWanted = false;
        mFading = false;
        mTransition = false;
        oldNext = std::move(mNextFuture);
        mNextFuture = {};
        mRate = 1.f;
        mSampled = false;
        mPlaybackTime = 0.f;
        oldMeta = std::move(mMetaFuture);
        mMetaFuture = std::move(metaFuture);
        mMeta.reset();
        mActive = true;
        oldClip = std::move(mFuture);
        mFuture = std::move(future);
        mPending = true;
        mNeedStart = true;
    }

    void Controller::setRate(float multiplier)
    {
        if (!std::isfinite(multiplier) || !(multiplier > 0.f))
            return;
        const std::lock_guard lock(mMutex);
        mRate = multiplier;
    }

    HavokPack::ClipProgress Controller::progress(std::chrono::milliseconds wait) const
    {
        const std::lock_guard lock(mMutex);
        if (!mMeta && wait.count() > 0 && mMetaFuture.valid())
            (void)mMetaFuture.wait_for(wait);
        if (!mMeta && mMetaFuture.valid() && mMetaFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            mMeta = mMetaFuture.get();
        return { mMeta, mOnce && mSampled, mPlaybackTime };
    }

    bool Controller::active() const
    {
        const std::lock_guard lock(mMutex);
        return mActive;
    }

    bool Controller::canGesture() const
    {
        return mCanGesture.load(std::memory_order_relaxed);
    }

    void Controller::playGesture(std::string_view name, bool shared)
    {
        if (!mCanGesture.load(std::memory_order_relaxed) || mGestureBusy.load(std::memory_order_relaxed))
            return;
        static const bool traceGesture = std::getenv("OPENEDEN_GESTURE_TRACE") != nullptr;
        if (traceGesture)
            Log(Debug::Info) << "SEATGESTURE start " << static_cast<const void*>(this) << " " << name;
        SkyrimIdle::ClipFuture future = SkyrimIdle::loadIdleAsync(
            mVfs, mSkeleton, shared ? std::string_view() : (mFemale ? "female" : "male"), name);
        SkyrimIdle::ClipFuture old; // dies after the lock, as in setClip
        const std::lock_guard lock(mMutex);
        old = std::move(mGestureFuture);
        mGestureFuture = std::move(future);
        mGestureClip.reset();
        mGestureWanted = true;
        mGestureStarted = false;
        mGestureAsked = -1.f;
        mGestureBusy.store(true, std::memory_order_relaxed);
    }

    void Controller::bindGesture() const
    {
        const std::size_t tracks = mGestureClip->mClip.mNumTransformTracks;
        mGestureNodes.assign(tracks, nullptr);
        std::size_t bound = 0;
        for (std::size_t i = 0; i < tracks && i < mGestureClip->mTrackBones.size(); ++i)
        {
            const std::string& name = mGestureClip->mTrackBones[i];
            if (!HavokPack::SeatGesture::isUpperBodyBone(name))
                continue;
            const auto it = mBones.find(name);
            if (it != mBones.end())
            {
                mGestureNodes[i] = it->second;
                ++bound;
            }
        }
        mGestureScratch.resize(tracks);
        mGestureRest.resize(tracks);
        if (bound == 0)
        {
            mGestureClip.reset(); // a clip of another skeleton: as if it were missing
            return;
        }
        HavokPack::samplePose(*mGestureClip, 0.f, mGestureRest);
        mGestureSeatFor = nullptr;
    }

    bool Controller::drawing() const
    {
        const std::lock_guard lock(mMutex);
        return mActive && mClip != nullptr && !mPending;
    }

    std::size_t Controller::drivenBones() const
    {
        const std::lock_guard lock(mMutex);
        return mDriven.size();
    }

    void Controller::captureDriven() const
    {
        for (const vsg::ref_ptr<Anim::Transform>& node : mTargets)
        {
            if (!node)
                continue;
            const bool known = std::any_of(
                mDriven.begin(), mDriven.end(), [&](const DrivenBone& bone) { return bone.mNode == node; });
            if (!known)
                mDriven.push_back({ node, node->translation, node->rotation, node->scale });
        }
    }

    void Controller::restoreDriven() const
    {
        for (const DrivenBone& bone : mDriven)
        {
            bone.mNode->translation = bone.mTranslation;
            bone.mNode->rotation = bone.mRotation;
            bone.mNode->scale = bone.mScale;
        }
        mDriven.clear();
    }

    void Controller::bindCurrent() const
    {
        mTargets.assign(mClip->mClip.mNumTransformTracks, nullptr);
        std::size_t bound = 0;
        for (std::size_t i = 0; i < mTargets.size(); ++i)
        {
            const auto it = mBones.find(mClip->mTrackBones[i]);
            if (it != mBones.end())
            {
                mTargets[i] = it->second;
                ++bound;
            }
        }
        mScratch.resize(mTargets.size());
        if (bound == 0)
            mClip.reset();
        else if (HavokPack::Paired::isPaired(mClip->mClip))
            captureDriven(); // task 0267 (task 0456: only a paired clip; an ordinary clip's bones are the idle's)
        static const bool trace = std::getenv("OPENEDEN_NEUTRAL_ACTOR_TRACE") != nullptr;
        if (trace && mClip)
        {
            // Developer trace: the clip's first pose for the root and centre-of-mass tracks, where the
            // actor's origin sits relative to the figure (task 0135 stage S6b).
            // Task 0171: eight samples over the clip, so that a clip that moves the root or the pelvis
            // shows.
            for (int step = 0; step <= 8; ++step)
            {
                const float at = mClip->mClip.mDuration * static_cast<float>(step) / 8.f;
                HavokPack::samplePose(*mClip, std::min(at, mClip->mClip.mDuration - 1e-4f), mScratch);
                for (std::size_t i = 0; i < mTargets.size(); ++i)
                {
                    const std::string& name = mClip->mTrackBones[i];
                    if (name.find("com") != std::string::npos || name.find("root") != std::string::npos
                        || name.find("pelvis") != std::string::npos)
                        Log(Debug::Info) << "NPOSE " << name << " at " << at << " t " << mScratch[i].mTranslation[0]
                                         << " " << mScratch[i].mTranslation[1] << " " << mScratch[i].mTranslation[2]
                                         << " duration " << mClip->mClip.mDuration << (mTargets[i] ? "" : " (unbound)");
                }
            }
        }
    }

    void Controller::beginFade(float seconds) const
    {
        mFading = false;
        if (mFadeWanted && mClip && !mLast.empty() && mLast.size() == mLastNodes.size())
        {
            mFadeNodes = mLastNodes;
            mFadeFrom = mLast;
            mFadeIndex.assign(mTargets.size(), -1);
            for (std::size_t i = 0; i < mTargets.size(); ++i)
                for (std::size_t j = 0; j < mFadeNodes.size(); ++j)
                    if (mTargets[i] && mTargets[i] == mFadeNodes[j])
                    {
                        mFadeIndex[i] = static_cast<int>(j);
                        break;
                    }
            // A wider gap takes longer, so that no bone turns faster than the fade allows (arms crossed back to the
            // base turn a hand about 180 degrees).
            HavokPack::samplePose(*mClip, 0.f, mScratch);
            float gap = 0.f;
            for (std::size_t i = 0; i < mTargets.size(); ++i)
                if (mFadeIndex[i] >= 0)
                    gap = std::max(gap,
                        HavokPack::SeatBlend::angleDegrees(
                            mFadeFrom[static_cast<std::size_t>(mFadeIndex[i])], mScratch[i]));
            mFading = true;
            mFadeNeedStart = true;
            mFadeLength = HavokPack::SeatBlend::fadeSecondsFor(gap, seconds);
            mTraceUntil = -1.f; // armed by run(), which knows the time
            mTraceArm = true;
        }
        mFadeWanted = false;
        if (mClip && mTrackLast)
        {
            mLastNodes = mTargets;
            mLast.resize(mTargets.size());
        }
    }

    float Controller::layerFadeSeconds() const
    {
        const std::lock_guard lock(mMutex);
        return mLayerInit ? mLayerFade : 0.f;
    }

    void Controller::run(vsg::Object&, float groupTime) const
    {
        const std::lock_guard lock(mMutex);
        // Task 0455: a conversation box pauses the simulation; the seat and counter clips go on in front of it (see
        // UnpausedClock: the group time plus the wall time that passed while it stood still).
        mClock.advance(groupTime, wallSeconds());
        // Task 0459: only a clip that loops by nature goes on with the wall clock behind the box; an enter, exit, bed
        // or one-shot clip is ended by the package brain, which does not run while the game is paused, and looped for
        // ever (a man stood up and sat down every 2.8 s). It keeps the paused time it began with, so it holds its pose.
        const float time
            = groupTime + (mOnce || HavokPack::SeatBlend::followsPausedClock(mName) ? mClock.paused() : mHoldPaused);
        runPose(time);
        static const bool trace = std::getenv("OPENEDEN_TURN_TRACE") != nullptr;
        if (trace)
            traceStep(time);
    }

    void Controller::traceStep(float time) const
    {
        // Developer trace (task 0456): the largest rotation step of any bone of the actor since the last frame, drawn
        // while a one-shot clip plays and for two frames after it, to measure the start and the end of a turn.
        if (mTraceWasActive && !mActive)
            mTraceTail = 2;
        const bool report = (mActive && mOnce) || mTraceTail > 0;
        if (!mActive && mTraceTail > 0)
            --mTraceTail;
        mTraceWasActive = mActive;
        const bool same = mTraceSnap.size() == mBones.size();
        float step = 0.f;
        const std::string* worst = nullptr;
        std::size_t k = 0;
        if (!same)
            mTraceSnap.assign(mBones.size(), {});
        for (const auto& bone : mBones)
        {
            if (bone.second)
            {
                const HavokPack::Transform now = SkyrimIdle::read(*bone.second);
                if (same && mTraceSnap[k].first == bone.second)
                {
                    const float angle = HavokPack::SeatBlend::angleDegrees(mTraceSnap[k].second, now);
                    if (angle > step)
                    {
                        step = angle;
                        worst = &bone.first;
                    }
                }
                mTraceSnap[k] = { bone.second, now };
            }
            ++k;
        }
        if (report && same)
            Log(Debug::Info) << "TURNSTEP " << static_cast<const void*>(this) << " t " << time << " step " << step
                             << " once " << mOnce << " layered " << mLayered << " w " << mTraceWeight << " fade "
                             << mLayerFade << " bone " << (worst != nullptr ? *worst : std::string());
    }

    void Controller::applyLayer(float playback, float total) const
    {
        if (!mLayerInit)
        {
            // The first frame of the clip: the pose it fades in from, and how long that takes (a wider gap longer).
            mLayerInit = true;
            mLayerUnder.resize(mTargets.size());
            mLayerFrom.resize(mTargets.size());
            float gap = 0.f;
            for (std::size_t i = 0; i < mTargets.size(); ++i)
            {
                if (!mTargets[i])
                    continue;
                mLayerFrom[i] = SkyrimIdle::read(*mTargets[i]);
                if (mLayerCarry)
                    for (std::size_t j = 0; j < mLayerLastNodes.size() && j < mLayerLast.size(); ++j)
                        if (mLayerLastNodes[j] == mTargets[i])
                        {
                            mLayerFrom[i] = mLayerLast[j];
                            break;
                        }
                gap = std::max(gap, HavokPack::SeatBlend::angleDegrees(mLayerFrom[i], mScratch[i]));
            }
            mLayerFade = HavokPack::SeatBlend::fadeSecondsFor(gap, HavokPack::SeatBlend::kFadeSeconds);
            mLayerLastNodes = mTargets;
            mLayerLast.assign(mTargets.size(), {});
        }
        const float weight = HavokPack::OneShotFade::weight(playback, total, mLayerFade, mLayerFade);
        mTraceWeight = weight;
        if (weight < 1.f)
        {
            const bool carry = mLayerCarry && playback < mLayerFade;
            for (std::size_t i = 0; i < mTargets.size(); ++i)
            {
                if (!mTargets[i])
                    continue;
                // The idle's pose of this frame is in the node (the idle controller runs before this one).
                const HavokPack::Transform under = carry ? mLayerFrom[i] : SkyrimIdle::read(*mTargets[i]);
                mScratch[i] = HavokPack::SeatBlend::blend(under, mScratch[i], weight);
            }
        }
        std::copy(mScratch.begin(), mScratch.end(), mLayerLast.begin());
    }

    void Controller::runPose(float time) const
    {
        if (!mActive)
        {
            if (!mDriven.empty())
                restoreDriven(); // task 0267: a paired clip ended
            mCanGesture.store(false, std::memory_order_relaxed);
            if (mGestureWanted || mGestureClip)
            {
                mGestureWanted = false; // task 0457: the person got up
                mGestureClip.reset();
                mGestureFuture = {};
                mGestureBusy.store(false, std::memory_order_relaxed);
            }
            return;
        }
        if (mPending)
        {
            if (!mFuture.valid())
            {
                mPending = false;
                return;
            }
            if (mFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                if (!mClip)
                    return;
            }
            else
            {
                mPending = false;
                if (!mDriven.empty())
                    restoreDriven(); // task 0267: the clip this one replaces was a paired one
                mClip = mFuture.get();
                mFuture = {};
                if (mClip)
                {
                    bindCurrent();
                    beginFade(mFadeWantedSeconds);
                }
            }
        }
        if (!mClip)
            return;
        if (mNeedStart && !mPending)
        {
            mNeedStart = false;
            mStart = time;
        }
        float at = time - mStart;
        float onceTotal = 0.f;
        float onceElapsed = 0.f;
        if (mTransition && !mPending)
        {
            // Task 0449: the game's transition clip plays once, then the idle it leads to loops. Only once the clip
            // is bound: until then mClip is still the idle that plays.
            const float duration = mClip->mClip.mDuration;
            if (at >= duration)
            {
                if (mNextFuture.valid() && mNextFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                {
                    mTransition = false;
                    mClip = mNextFuture.get();
                    mNextFuture = {};
                    if (!mClip)
                        return;
                    mFadeWanted = true; // from the end pose of the transition clip
                    bindCurrent();
                    beginFade(HavokPack::SeatBlend::kEndFadeSeconds);
                    if (!mClip)
                        return;
                    mStart = time;
                    at = 0.f;
                }
                else
                    at = std::max(0.f, duration - 1e-4f); // hold the last pose until the target is decoded
            }
        }
        if (mOnce)
        {
            // Combat clips play once at the generator's speed and hold their last pose (samplePose wraps).
            if (!mMeta && mMetaFuture.valid()
                && mMetaFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                mMeta = mMetaFuture.get();
            const float speed = mMeta ? mMeta->speed() : 1.f;
            const float duration = mClip->mClip.mDuration;
            // Task 0456: while a replaced clip is held for the one still being decoded it is not "the clip" yet.
            const float playback = std::max(0.f, at) * mRate;
            if (!mPending || !mLayered)
            {
                mSampled = true;
                mPlaybackTime = playback;
            }
            at = std::max(0.f, at) * speed * mRate;
            if (duration > 0.f)
                at = std::min(at, duration - 1e-4f);
            onceTotal = speed > 0.f ? duration / (speed * mRate) : 0.f;
            onceElapsed = playback;
        }
        HavokPack::samplePose(*mClip, at, mScratch);
        if (mOnce && mLayered && onceTotal > 0.f && !mPending)
            applyLayer(onceElapsed, onceTotal);
        if (mFading)
        {
            if (mFadeNeedStart)
            {
                mFadeStart = time;
                mFadeNeedStart = false;
            }
            const float weight = HavokPack::SeatBlend::fadeWeight(time - mFadeStart, mFadeLength);
            if (weight >= 1.f)
                mFading = false;
            else
                for (std::size_t i = 0; i < mTargets.size() && i < mFadeIndex.size(); ++i)
                    if (mFadeIndex[i] >= 0)
                        mScratch[i] = HavokPack::SeatBlend::blend(
                            mFadeFrom[static_cast<std::size_t>(mFadeIndex[i])], mScratch[i], weight);
        }
        // Task 0457: a standing gesture clip's change laid over the seat pose on the upper body (a chair, stool or
        // table idle that is not changing: no transition clip).
        const bool seatSettled
            = mTrackLast && !mTransition && !mOnce && !mPending && HavokPack::SeatGesture::allowsGesture(mName);
        mCanGesture.store(seatSettled, std::memory_order_relaxed);
        if (mGestureWanted || mGestureClip)
        {
            const float now = mClock.now(); // task 0455's UnpausedClock: no clock of its own
            if (mGestureAsked < 0.f)
                mGestureAsked = now;
            const auto end = [this] {
                mGestureWanted = false;
                mGestureClip.reset();
                mGestureFuture = {};
                mGestureBusy.store(false, std::memory_order_relaxed);
            };
            if (mGestureWanted)
            {
                if (!mGestureFuture.valid())
                    end();
                else if (mGestureFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                {
                    mGestureWanted = false;
                    mGestureClip = mGestureFuture.get();
                    mGestureFuture = {};
                    if (mGestureClip)
                        bindGesture();
                    if (!mGestureClip)
                        end();
                }
                else if (now - mGestureAsked > 2.f)
                    end(); // still decoding: the line is long over
            }
            if (mGestureClip)
            {
                if (!mGestureStarted)
                {
                    mGestureStarted = true;
                    mGestureStart = now;
                }
                const float elapsed = now - mGestureStart;
                const float duration = mGestureClip->mClip.mDuration;
                if (elapsed >= std::min(duration, HavokPack::TalkGesture::kMaxSeconds))
                    end();
                else if (seatSettled)
                {
                    const float weight = HavokPack::TalkGesture::weight(elapsed, duration);
                    if (weight > 0.f)
                    {
                        static const bool traceGesture = std::getenv("OPENEDEN_GESTURE_TRACE") != nullptr;
                        if (traceGesture)
                            Log(Debug::Info) << "SEATGESTURE " << static_cast<const void*>(this) << " t=" << elapsed
                                             << " w=" << weight;
                        if (mGestureSeatFor != mClip.get())
                        {
                            mGestureSeatFor = mClip.get();
                            mGestureSeat.assign(mGestureNodes.size(), -1);
                            for (std::size_t g = 0; g < mGestureNodes.size(); ++g)
                                if (mGestureNodes[g])
                                    for (std::size_t t = 0; t < mTargets.size(); ++t)
                                        if (mTargets[t] == mGestureNodes[g])
                                        {
                                            mGestureSeat[g] = static_cast<int>(t);
                                            break;
                                        }
                        }
                        HavokPack::samplePose(*mGestureClip, elapsed, mGestureScratch);
                        for (std::size_t g = 0; g < mGestureNodes.size(); ++g)
                        {
                            const int seat = mGestureSeat[g];
                            if (seat >= 0)
                                mScratch[static_cast<std::size_t>(seat)]
                                    = HavokPack::SeatGesture::overlay(mScratch[static_cast<std::size_t>(seat)],
                                        mGestureScratch[g], mGestureRest[g], weight);
                        }
                    }
                }
            }
        }
        for (std::size_t i = 0; i < mTargets.size(); ++i)
            if (mTargets[i])
                SkyrimIdle::apply(mScratch[i], *mTargets[i]);
        static const bool trace = std::getenv("OPENEDEN_SEAT_BLEND_TRACE") != nullptr;
        if (trace && mTraceArm)
        {
            mTraceArm = false;
            mTraceUntil = time + 6.f;
        }
        if (trace && time <= mTraceUntil && mTrackLast && mLast.size() == mScratch.size())
        {
            // Developer trace: the largest rotation step of any bone since the last frame, around a change.
            float step = 0.f;
            for (std::size_t i = 0; i < mScratch.size(); ++i)
                step = std::max(step, HavokPack::SeatBlend::angleDegrees(mLast[i], mScratch[i]));
            Log(Debug::Info) << "SEATBLEND " << static_cast<const void*>(this) << " t " << time << " step " << step
                             << " fading " << mFading << " transition " << mTransition << " name " << mName;
        }
        if (mTrackLast && mLast.size() == mScratch.size())
            std::copy(mScratch.begin(), mScratch.end(), mLast.begin());
    }
}
