#include "skyrimturn.hpp"

#include <cmath>
#include <cstdlib>

#include <components/debug/debuglog.hpp>
#include <components/havokpack/standingturn.hpp>
#include <components/misc/convert.hpp>

#include "skyrimpose.hpp"

namespace MWRender::SkyrimTurn
{
    namespace
    {
        void setHeading(Anim::Transform& root, const ESM::Position& base, float heading)
        {
            ESM::Position at = base;
            at.rot[2] = heading;
            root.setAttitude(vsg::quat(Misc::Convert::makeOsgQuat(at)));
        }
    }

    Controller::Controller(SkyrimPose::Controller* pose)
        : mPose(pose)
    {
        hints.autoPlay = true;
    }

    bool Controller::begin(const ESM::Position& base, float from, float to, std::string_view clip)
    {
        if (mPose == nullptr || clip.empty() || !std::isfinite(from) || !std::isfinite(to))
            return false;
        const std::lock_guard lock(mMutex);
        // A turn in progress is replaced by the new one: the pose controller is ours then (its generation is the one we
        // saw), so it is not "busy".
        if (mPose->active() && !(mActive && mPose->generation() == mGeneration))
            return false;
        mPose->playOnce(clip, true, true); // layered: it fades in over the idle and out again (task 0456)
        mGeneration = mPose->generation();
        mBase = base;
        mFrom = from;
        mTo = to;
        mDrawn = from;
        mOffset.store(HavokPack::StandingTurn::lookYawOffset(from, to), std::memory_order_relaxed);
        mActive = true;
        mNeedStart = true;
        return true;
    }

    void Controller::cancel()
    {
        const std::lock_guard lock(mMutex);
        mActive = false;
        mOffset.store(0.f, std::memory_order_relaxed);
        // The drawn heading is put back by the caller (World rotates the object right after), the clip is ended here.
        if (mPose != nullptr && mGeneration == mPose->generation())
            mPose->setClip({}, false);
    }

    bool Controller::turning() const
    {
        const std::lock_guard lock(mMutex);
        return mActive;
    }

    float Controller::drawnHeadingOr(float fallback) const
    {
        const std::lock_guard lock(mMutex);
        return mActive ? mDrawn : fallback;
    }

    void Controller::finish(Anim::Transform* root, bool endClip) const
    {
        if (root != nullptr)
            setHeading(*root, mBase, mTo);
        if (endClip && mPose != nullptr && mGeneration == mPose->generation())
            mPose->setClip({}, false);
        mActive = false;
        mOffset.store(0.f, std::memory_order_relaxed);
    }

    void Controller::run(vsg::Object& target, float time) const
    {
        const std::lock_guard lock(mMutex);
        if (!mActive)
            return;
        auto* root = dynamic_cast<Anim::Transform*>(&target);
        if (mPose == nullptr || mGeneration != mPose->generation())
        {
            // Another clip took the pose controller (a fight, a seat): the turn is over, the body is where it was
            // asked to be.
            finish(root, false);
            return;
        }
        if (mNeedStart)
        {
            mNeedStart = false;
            mStartedAt = time;
            if (root != nullptr)
                setHeading(*root, mBase, mFrom);
        }
        const HavokPack::ClipProgress progress = mPose->progress();
        if (!progress.mMeta || !progress.mStarted)
        {
            if (time - mStartedAt > kStartTimeout)
                finish(root, true); // a clip that never decoded: no turn, no stuck body
            return;
        }
        const float duration = progress.mMeta->mDuration;
        const float clipTime = progress.mPlaybackTime * progress.mMeta->speed();
        const float fraction = HavokPack::StandingTurn::fractionAt(progress.mMeta->mRootYaw, clipTime, duration);
        mDrawn = HavokPack::StandingTurn::drawnHeading(mFrom, mTo, fraction);
        mOffset.store(HavokPack::StandingTurn::lookYawOffset(mDrawn, mTo), std::memory_order_relaxed);
        if (root != nullptr)
            setHeading(*root, mBase, mDrawn);
        static const bool trace = std::getenv("OPENEDEN_TURN_TRACE") != nullptr;
        if (trace)
            Log(Debug::Info) << "NTURN t=" << time << " clip=" << clipTime << "/" << duration
                             << " fraction=" << fraction
                             << " heading=" << HavokPack::StandingTurn::drawnHeading(mFrom, mTo, fraction);
        if (clipTime >= duration - 1e-3f)
            finish(root, true);
    }
}
