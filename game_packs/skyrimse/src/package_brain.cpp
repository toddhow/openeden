#include "game_skyrimse/package_brain.hpp"

#include <algorithm>
#include <cmath>

namespace game_skyrimse
{
    namespace
    {
        namespace sdkgame = openeden::sdk::game;

        constexpr FormId kPlayerFormId = 0x14; // task 0310: the player's reference, as a package target

        /// The longest frame time one update takes into account (a stall must not run a pause out at once).
        constexpr float kMaxStepSeconds = 1.f;
        constexpr double kTwoPi = 6.283185307179586;

        std::uint64_t splitmix(std::uint64_t& state)
        {
            state += 0x9E3779B97F4A7C15ull;
            std::uint64_t z = state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        double distance2d(double ax, double ay, double bx, double by)
        {
            return std::hypot(ax - bx, ay - by);
        }

        /// Where an enter clip's motion starts, and the heading it starts with, for a seat at (x, y) facing `heading`:
        /// the motion ends on the seat with the seat's heading. The motion is in the actor's frame at the start of the
        /// clip (x to its right, y forward); a counter-clockwise yaw (Havok) is a clockwise change of the engine's
        /// heading.
        void enterStart(const ClipMotion& motion, double seatX, double seatY, float seatHeading, double& startX,
            double& startY, float& startHeading)
        {
            double dx = 0, dy = 0, yaw = 0;
            motion.total(dx, dy, yaw);
            const double hs = static_cast<double>(seatHeading) + yaw;
            startX = seatX - (std::cos(hs) * dx + std::sin(hs) * dy);
            startY = seatY - (-std::sin(hs) * dx + std::cos(hs) * dy);
            startHeading = static_cast<float>(hs);
        }

        /// The position and heading `time` seconds into a motion that starts at (x, y) facing `heading`.
        void motionAt(const ClipMotion& motion, float time, double x, double y, double heading, double& outX,
            double& outY, float& outHeading)
        {
            double dx = 0, dy = 0, yaw = 0;
            motion.sample(time, dx, dy, yaw);
            outX = x + std::cos(heading) * dx + std::sin(heading) * dy;
            outY = y - std::sin(heading) * dx + std::cos(heading) * dy;
            outHeading = static_cast<float>(heading - yaw);
        }
    }

    sdkgame::ActorSpeed packageSpeed(const PackageRecord& package)
    {
        if ((package.mFlags & kPreferredSpeedFlag) != 0
            && (package.mPreferredSpeed == 1 || package.mPreferredSpeed == 2))
            return sdkgame::ActorSpeed::Run;
        return sdkgame::ActorSpeed::Walk;
    }

    void PackageBrain::onConversation(sdkgame::WorldId reference, bool begins)
    {
        const auto it = mActors.find(reference);
        if (it == mActors.end())
            return;
        Actor& actor = it->second;
        // The game's simulation (and so update()) does not run while the conversation box is open, so the begin and the
        // end of one conversation can arrive before either was acted on: keep their order.
        if (begins)
        {
            actor.mTalkRequest = 1;
            actor.mTalkEndPending = false;
        }
        else if (actor.mTalkRequest == 1)
            actor.mTalkEndPending = true;
        else
            actor.mTalkRequest = 2;
    }

    void PackageBrain::forceStand(sdkgame::WorldId reference)
    {
        const auto it = mActors.find(reference);
        if (it != mActors.end() && it->second.mSeated)
            it->second.mForceStand = true;
    }

    bool PackageBrain::needsWakeToTalk(const Actor& actor)
    {
        return actor.mSeated && actor.mHasSlot && actor.mSlot.mPose == sdkgame::FurniturePose::Sleep;
    }

    bool PackageBrain::readyToTalk(sdkgame::WorldId reference) const
    {
        const auto it = mActors.find(reference);
        if (it == mActors.end())
            return true;
        return !needsWakeToTalk(it->second) && !it->second.mExiting;
    }

    bool PackageBrain::prepareTalk(sdkgame::WorldId reference)
    {
        const auto it = mActors.find(reference);
        if (it == mActors.end())
            return true;
        Actor& actor = it->second;
        // Only a sleeper has to get up first: anyone else is ready (a sitter talks seated, a walker stops at the
        // begin). The request is the one a begun conversation makes, so the wake itself is the existing code.
        if (needsWakeToTalk(actor) && !actor.mTalking && actor.mTalkRequest != 1)
            onConversation(reference, true);
        return readyToTalk(reference);
    }

    int weekdayOfDay(std::int32_t day)
    {
        const std::int64_t d = static_cast<std::int64_t>(day);
        return static_cast<int>((((d + 1) % 7) + 7) % 7);
    }

    bool scheduleActive(const PackageSchedule& schedule, float hour, std::int32_t day, bool clockValid)
    {
        if (!clockValid)
            return true;
        if (schedule.mDayOfWeek != -1)
        {
            const int wd = weekdayOfDay(day);
            const int filter = schedule.mDayOfWeek;
            bool pass = false;
            if (filter >= 0 && filter <= 6)
                pass = wd == filter;
            else if (filter == 7)
                pass = wd >= 1 && wd <= 5;
            else if (filter == 8)
                pass = wd == 0 || wd == 6;
            else if (filter == 9)
                pass = wd == 1 || wd == 3 || wd == 5;
            else if (filter == 10)
                pass = wd == 2 || wd == 4;
            if (!pass)
                return false;
        }
        if (schedule.mHour == -1)
            return true;
        if (schedule.mHour < 0 || schedule.mHour > 23 || schedule.mMinute > 59)
            return false;
        if (!std::isfinite(hour))
            return false;
        const int start = schedule.mHour * 60 + std::max<int>(schedule.mMinute, 0);
        const int duration = schedule.mDurationMinutes <= 0 ? 60 : schedule.mDurationMinutes;
        if (duration >= 1440)
            return true;
        const double now = static_cast<double>(hour) * 60.0;
        double delta = std::fmod(now - start, 1440.0);
        if (delta < 0.0)
            delta += 1440.0;
        return delta < duration;
    }

    const PackageRecord* selectPackage(const std::vector<const PackageRecord*>& packages, float hour, std::int32_t day,
        bool clockValid, PackageSource& source, FormId actorBase, FormId actorReference)
    {
        for (const PackageRecord* p : packages)
        {
            if (p == nullptr)
                continue;
            if (!scheduleActive(p->mSchedule, hour, day, clockValid))
            {
                source.packagePassedOver(actorBase, *p, "its schedule is not active");
                continue;
            }
            if (source.conditionsPass(*p, actorBase, actorReference))
                return p;
        }
        return nullptr;
    }

    PackageBrain::PackageBrain(PackageSource& source)
        : PackageBrain(source, Options{})
    {
    }

    PackageBrain::PackageBrain(PackageSource& source, Options options)
        : mSource(source)
        , mOptions(options)
    {
    }

    float PackageBrain::nextUnit(Actor& actor)
    {
        return static_cast<float>(static_cast<double>(splitmix(actor.mRng) >> 11) / 9007199254740992.0);
    }

    bool PackageBrain::wanders(const Actor& actor) const
    {
        return (actor.mBehavior == PackageBehavior::Sandbox || actor.mBehavior == PackageBehavior::Wander)
            && actor.mRadius >= kMinWanderRadius;
    }

    void PackageBrain::onActorAdded(const sdkgame::ActorInfo& info)
    {
        if (!info.handle.valid())
            return;
        Actor actor;
        actor.mHandle = info.handle;
        actor.mBase = static_cast<FormId>(info.base);
        actor.mHomeX = actor.mX = info.x;
        actor.mHomeY = actor.mY = info.y;
        actor.mHomeZ = actor.mZ = info.z;
        actor.mHeading = info.heading;
        actor.mRng = mOptions.mSeed ^ (static_cast<std::uint64_t>(info.handle.reference) * 0x9E3779B97F4A7C15ull);
        (void)splitmix(actor.mRng); // scramble the seed once
        actor.mFollowPlayer = mFollowRefs.count(info.handle.reference) != 0; // task 0196: still a follower after a door
        const auto forced = mForcedRefs.find(info.handle.reference); // task 0277: a scene's package outlives a door
        if (forced != mForcedRefs.end())
            actor.mForced = forced->second;
        actor.mRider = mRiderRefs.count(info.handle.reference) != 0; // task 0274
        mActors[info.handle.reference] = std::move(actor);
        ++mStats.mActorsAdded;
    }

    void PackageBrain::onActorRemoved(sdkgame::ActorHandle handle)
    {
        const auto it = mActors.find(handle.reference);
        if (it != mActors.end() && it->second.mHandle == handle)
        {
            releaseFurniture(it->second); // the core already forgot the actor: nothing to write
            mTravellerRefs.erase(handle.reference); // task 0277: a carried actor asks again when it is added
            mPackageFollowRefs.erase(handle.reference); // task 0334: the same
            mActors.erase(it);
        }
    }

    sdkgame::ActorHandle PackageBrain::moverOf(const Actor& actor) const
    {
        const auto it = mMounts.find(actor.mHandle.reference);
        return it != mMounts.end() && it->second.valid() ? it->second : actor.mHandle;
    }

    void PackageBrain::setMount(sdkgame::WorldId rider, sdkgame::ActorHandle horse)
    {
        if (horse.valid())
            mMounts[rider] = horse;
        else
            mMounts.erase(rider);
    }

    void PackageBrain::onGoalFinished(sdkgame::ActorHandle handle, sdkgame::GoalResult result)
    {
        for (const auto& [riderRef, horse] : mMounts) // task 0274: a result for a horse is its rider's
            if (horse == handle)
            {
                const auto rider = mActors.find(riderRef);
                if (rider != mActors.end())
                    handle = rider->second.mHandle;
                break;
            }
        const auto it = mActors.find(handle.reference);
        if (it == mActors.end() || it->second.mHandle != handle)
            return;
        Actor& actor = it->second;
        if (!actor.mGoalOut)
            return; // a result for a goal that was replaced
        actor.mGoalOut = false;
        if (actor.mToFurniture && actor.mHasSlot)
        {
            if (result == sdkgame::GoalResult::Arrived)
            {
                ++mStats.mArrived;
                actor.mX = actor.mSlot.mEntryX;
                actor.mY = actor.mSlot.mEntryY;
                actor.mZ = actor.mSlot.mEntryZ;
                actor.mUseNext = true; // the writer is not open here: written at the next update
                return;
            }
            if (result == sdkgame::GoalResult::NoPath)
                ++mStats.mNoPath;
            else
                ++mStats.mBlocked;
            if (mOptions.mSnapSleepers && actor.mBehavior == PackageBehavior::Sleep
                && actor.mSlot.mPose == sdkgame::FurniturePose::Sleep)
            {
                ++mStats.mSnapped;
                actor.mSkipEnter = true;
                actor.mUseNext = true; // the bed stays reserved; the use puts the actor on it
                return;
            }
            ++mStats.mFurnitureFailed;
            if (actor.mBadSlots.size() < kMaxBadSlots)
                actor.mBadSlots.push_back(actor.mSlot.mKey);
            releaseFurniture(actor);
            actor.mPhase = Phase::Failed;
            actor.mTimer = kFurnitureRetrySeconds;
            return;
        }
        if (actor.mToPatrol)
        {
            if (result == sdkgame::GoalResult::Arrived)
            {
                ++mStats.mArrived;
                actor.mX = actor.mGoalX;
                actor.mY = actor.mGoalY;
                actor.mZ = actor.mGoalZ;
                const float idle = mSource.patrolIdle(actor.mPatrolMarker);
                actor.mPhase = Phase::Patrolling;
                actor.mTimer = idle >= 0.f ? idle : kPatrolDefaultIdleSeconds;
                FormId further = kNullFormId;
                if (!mSource.linkedRef(actor.mPatrolMarker, kNullFormId, further) || further == kNullFormId
                    || further == kUnresolvedFormId)
                    fireEnd(actor); // task 0274: the last marker of the chain
                return;
            }
            if (result == sdkgame::GoalResult::NoPath)
                ++mStats.mNoPath;
            else
                ++mStats.mBlocked;
            actor.mPhase = Phase::Failed;
            actor.mTimer = kRetrySeconds;
            return;
        }
        if (actor.mToFollow)
        {
            if (result == sdkgame::GoalResult::Arrived)
                ++mStats.mArrived;
            else
            {
                if (result == sdkgame::GoalResult::NoPath)
                {
                    ++mStats.mNoPath;
                    if (actor.mEscortRef != kNullFormId)
                        actor.mEscortDirect
                            = true; // task 0332: no navmesh yet (an exterior): the leg is walked straight
                }
                else
                    ++mStats.mBlocked;
                if (actor.mFollowPlayer)
                    actor.mFollowPlayerTimer = kFollowerRetrySeconds; // task 0196: do not ask every repath
            }
            actor.mPhase = Phase::Following;
            return;
        }
        const bool wasLeg = !actor.mToAnchor;
        if (result == sdkgame::GoalResult::Arrived)
        {
            ++mStats.mArrived;
            actor.mX = actor.mGoalX;
            actor.mY = actor.mGoalY;
            actor.mZ = actor.mGoalZ;
            if (wanders(actor))
            {
                actor.mPhase = Phase::Pausing;
                actor.mTimer = kPauseMinSeconds + nextUnit(actor) * (kPauseMaxSeconds - kPauseMinSeconds);
                actor.mFaceHeading = static_cast<float>((nextUnit(actor) - 0.5) * kTwoPi);
                actor.mFaceNext = true;
            }
            else
                actor.mPhase = Phase::Done;
            return;
        }
        if (result == sdkgame::GoalResult::NoPath)
            ++mStats.mNoPath;
        else
            ++mStats.mBlocked;
        // Task 0277: a scene's Travel package that cannot be walked (a ledge the mover will not cross, no navmesh yet)
        // ends with the actor where it was going, as the game puts an actor whose package begins in an unloaded cell.
        // Task 0341 (`side quests`): the same for a quest alias's package marked MUST COMPLETE (PKDT flag 0x4:
        // Saadia's "come to the private room" in the Bannered Mare's west wing, up stairs the mover does not climb)
        const bool mustComplete = actor.mActive != nullptr
            && ((mSnapMustComplete && (actor.mActive->mFlags & 0x4u) != 0)
                || mSnapPackages.count(actor.mActive->mCommon.mId) != 0); // task 0349: a named package
        if (((mCarryTravellers && actor.mForced != nullptr && actor.mForced == actor.mActive) || mustComplete)
            && actor.mBehavior == PackageBehavior::Travel && actor.mToAnchor)
        {
            actor.mSnapNext = true;
            actor.mPhase = Phase::Failed;
            actor.mTimer = kElsewhereRetrySeconds;
            return;
        }
        if (wanders(actor) && wasLeg)
        {
            actor.mPhase = Phase::Pausing;
            actor.mTimer = kFailurePauseSeconds;
        }
        else
        {
            actor.mPhase = Phase::Failed;
            actor.mTimer = kRetrySeconds;
        }
    }

    void PackageBrain::goTo(
        Actor& actor, double x, double y, double z, sdkgame::ActorRequestWriter& writer, sdkgame::ActorSpeed speed)
    {
        const sdkgame::ActorGoal goal{ x, y, z, speed };
        if (!writer.goTo(moverOf(actor), goal))
        {
            ++mStats.mWritesRefused;
            actor.mGoalOut = false;
            actor.mPhase = Phase::Failed;
            actor.mTimer = kRetrySeconds;
            return;
        }
        if (speed == sdkgame::ActorSpeed::Run)
            ++mStats.mRuns;
        actor.mGoalOut = true;
        actor.mGoalX = x;
        actor.mGoalY = y;
        actor.mGoalZ = z;
        actor.mPhase = Phase::Walking;
        ++mStats.mGoalsIssued;
    }

    bool PackageBrain::sitAllowed(const Actor& actor) const
    {
        if (actor.mActive == nullptr || mFurniture == nullptr)
            return false;
        if (actor.mBehavior != PackageBehavior::Sandbox && actor.mBehavior != PackageBehavior::Wander)
            return false;
        const std::vector<std::uint8_t>& bools = actor.mActive->mBools;
        return bools.size() > SandboxBool::Sitting && bools[SandboxBool::Sitting] != 0;
    }

    bool PackageBrain::leanAllowed(const Actor& actor) const
    {
        if (actor.mActive == nullptr || mFurniture == nullptr)
            return false;
        if (actor.mBehavior != PackageBehavior::Sandbox && actor.mBehavior != PackageBehavior::Wander)
            return false;
        const std::vector<std::uint8_t>& bools = actor.mActive->mBools;
        return bools.size() > SandboxBool::Special && bools[SandboxBool::Special] != 0;
    }

    void PackageBrain::releaseFurniture(Actor& actor)
    {
        if (actor.mHasSlot)
        {
            const auto it = mReserved.find(actor.mSlot.mKey);
            if (it != mReserved.end() && it->second == actor.mHandle.reference)
                mReserved.erase(it);
        }
        actor.mHasSlot = false;
        actor.mToFurniture = false;
        actor.mUseNext = false;
        actor.mSeated = false;
        actor.mSeatTimer = -1.f;
        actor.mIdleTimer = -1.f;
        actor.mIdleVariant = 0;
        actor.mEntering = false;
        actor.mExiting = false;
        actor.mClipClock = 0.f;
        actor.mSkipEnter = false;
    }

    void PackageBrain::changeSeatIdle(Actor& actor, float seconds, sdkgame::ActorRequestWriter& writer)
    {
        if (actor.mIdleTimer < 0.f || !actor.mHasSlot || actor.mEntering || actor.mExiting || actor.mTalking)
            return;
        actor.mIdleTimer -= seconds;
        if (actor.mIdleTimer > 0.f)
            return;
        // Task 0449: a chair goes from the base idle to a seeded variant (the core plays the game's transition clip
        // where there is one, else cross-fades) and from a variant back to the base, the way the game's graph goes.
        // Task 0448: a bar stool or table seat takes any other of its clips (the core cross-fades between them).
        const SeatIdleList list = seatIdlesFor(actor.mSlot.mSeatKind);
        const std::size_t count = list.mCount;
        std::size_t next = 0;
        if (actor.mSlot.mSeatKind != SeatKind::Chair)
            next = (actor.mIdleVariant + 1 + static_cast<std::size_t>(nextUnit(actor) * static_cast<float>(count - 1)))
                % count;
        else if (actor.mIdleVariant == 0)
            next = 1 + std::min(count - 2, static_cast<std::size_t>(nextUnit(actor) * static_cast<float>(count - 1)));
        const FurnitureSlot& slot = actor.mSlot;
        const sdkgame::FurnitureUse use{ slot.mX, slot.mY, slot.mZ, slot.mHeading, slot.mPose,
            std::string_view(list.mNames[next]), slot.mClipPerSex };
        if (writer.useFurniture(actor.mHandle, use))
        {
            actor.mIdleVariant = next;
            actor.mSlot.mClip = list.mNames[next]; // a resumed talk and the get-up read the slot
            ++mStats.mSeatIdleChanges;
        }
        actor.mIdleTimer = kIdleVariantMinSeconds + nextUnit(actor) * (kIdleVariantMaxSeconds - kIdleVariantMinSeconds);
    }

    bool PackageBrain::standUp(Actor& actor, sdkgame::ActorRequestWriter& writer, bool quick)
    {
        if (actor.mSeated && actor.mHasSlot)
        {
            const FurnitureSlot& slot = actor.mSlot;
            const bool useQuick = quick && slot.mQuickExitMotion != nullptr && !slot.mQuickExitClip.empty();
            const ClipMotion* motion = useQuick ? slot.mQuickExitMotion : slot.mExitMotion;
            const std::string& clipName = useQuick ? slot.mQuickExitClip : slot.mExitClip;
            if (motion != nullptr && !clipName.empty() && !actor.mEntering && !actor.mExiting)
            {
                const sdkgame::FurnitureUse use{ slot.mX, slot.mY, slot.mZ, slot.mHeading, slot.mPose, clipName,
                    slot.mClipPerSex };
                if (writer.useFurniture(actor.mHandle, use))
                {
                    actor.mExiting = true;
                    actor.mExitMotion = motion;
                    actor.mClipClock = 0.f;
                    float heading = 0.f;
                    motionAt(*motion, motion->mDuration, slot.mX, slot.mY, slot.mHeading, actor.mExitX, actor.mExitY,
                        heading);
                    actor.mExitHeading = heading;
                    actor.mExitZ = slot.mZ;
                    return false;
                }
                ++mStats.mWritesRefused;
            }
            if (!writer.leaveFurniture(actor.mHandle, actor.mSlot.mEntryX, actor.mSlot.mEntryY, actor.mSlot.mEntryZ))
                ++mStats.mWritesRefused;
            actor.mX = actor.mSlot.mEntryX;
            actor.mY = actor.mSlot.mEntryY;
            actor.mZ = actor.mSlot.mEntryZ;
            ++mStats.mStandUps;
        }
        releaseFurniture(actor);
        return true;
    }

    void PackageBrain::finishExit(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        if (!writer.leaveFurniture(actor.mHandle, actor.mExitX, actor.mExitY, actor.mExitZ))
            ++mStats.mWritesRefused;
        actor.mX = actor.mExitX;
        actor.mY = actor.mExitY;
        actor.mZ = actor.mExitZ;
        ++mStats.mStandUps;
        ++mStats.mExits;
        releaseFurniture(actor);
        if (actor.mHasDeferred)
        {
            const PackageRecord* next = actor.mDeferred;
            actor.mDeferred = nullptr;
            actor.mHasDeferred = false;
            start(actor, next, writer);
            return;
        }
        if (actor.mWoken && !actor.mTalking && actor.mActive != nullptr)
        {
            // The conversation ended while the sleeper was getting up: back to its package.
            actor.mWoken = false;
            ++mStats.mResumes;
            begin(actor, writer);
        }
        else if (actor.mTalking)
            actor.mPhase = Phase::Done;
        else if (wanders(actor))
        {
            actor.mPhase = Phase::Pausing;
            actor.mTimer = 2.f;
        }
        else
            actor.mPhase = Phase::Done;
    }

    bool PackageBrain::tryFurniture(
        Actor& actor, sdkgame::FurniturePose pose, double radius, sdkgame::ActorRequestWriter& writer, bool lean)
    {
        if (mFurniture == nullptr)
            return false;
        if (lean)
        {
            // Task 0451: a counter lean spot, if the source has any; the dice are rolled only then, so a source with
            // none (and a setting that is off) leaves the random stream of every actor untouched.
            mFurniture->leanSlotsNear(actor.mHandle.reference, actor.mAnchorX, actor.mAnchorY, actor.mAnchorZ, radius,
                actor.mX, actor.mY, actor.mZ, mScratch);
            if (mScratch.empty() || nextUnit(actor) >= kLeanChance)
                return false;
        }
        else
            mFurniture->slotsNear(actor.mHandle.reference, actor.mAnchorX, actor.mAnchorY, actor.mAnchorZ, radius, pose,
                actor.mX, actor.mY, actor.mZ, mScratch);
        for (const FurnitureSlot& slot : mScratch)
        {
            const auto held = mReserved.find(slot.mKey);
            if (held != mReserved.end() && held->second != actor.mHandle.reference)
                continue;
            if (std::find(actor.mBadSlots.begin(), actor.mBadSlots.end(), slot.mKey) != actor.mBadSlots.end())
                continue;
            actor.mSlot = slot;
            actor.mHasSlot = true;
            actor.mToFurniture = true;
            actor.mToAnchor = false;
            actor.mToPatrol = false;
            actor.mToFollow = false;
            mReserved[slot.mKey] = actor.mHandle.reference;
            ++mStats.mFurnitureTrips;
            if (slot.mEnterMotion != nullptr && !slot.mEnterClip.empty())
            {
                enterStart(*slot.mEnterMotion, slot.mX, slot.mY, slot.mHeading, actor.mStartX, actor.mStartY,
                    actor.mStartHeading);
                actor.mStartZ = slot.mZ;
                goTo(actor, actor.mStartX, actor.mStartY, actor.mStartZ, writer);
            }
            else
                goTo(actor, slot.mEntryX, slot.mEntryY, slot.mEntryZ, writer);
            if (actor.mPhase == Phase::Walking)
                actor.mPhase = Phase::Approaching;
            else
            {
                ++mStats.mFurnitureFailed;
                releaseFurniture(actor); // the core refused the goal; the phase is Failed
            }
            return true;
        }
        ++mStats.mNoFurniture;
        return false;
    }

    void PackageBrain::fireEnd(Actor& actor)
    {
        if (actor.mEndFired || actor.mActive == nullptr || actor.mActive->mEndFunction.empty() || !mEndHook)
            return;
        actor.mEndFired = true;
        mEndHook(actor.mHandle.reference, *actor.mActive);
    }

    void PackageBrain::beginPatrol(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        FormId marker = actor.mPatrolMarker;
        if (marker == kNullFormId)
        {
            PackageTarget target;
            if (actor.mActive != nullptr && mSource.targetOf(*actor.mActive, target))
            {
                if (target.mType == PackageTargetType::SpecificReference)
                    marker = static_cast<FormId>(target.mValue);
                else if (target.mType == PackageTargetType::LinkedReference)
                {
                    FormId link = kNullFormId;
                    if (mSource.linkedRef(actor.mHandle.reference, static_cast<FormId>(target.mValue), link))
                        marker = link;
                }
            }
        }
        double x = 0, y = 0, z = 0;
        if (marker != kNullFormId && marker != kUnresolvedFormId && mSource.locate(marker, x, y, z))
        {
            if (actor.mPatrolFirst == kNullFormId)
                actor.mPatrolFirst = marker;
            actor.mPatrolMarker = marker;
            actor.mToAnchor = false;
            actor.mToPatrol = true;
            goTo(actor, x, y, z, writer, actor.mSpeed);
            if (actor.mPhase == Phase::Walking)
                ++mStats.mPatrolLegs;
            return;
        }
        ++mStats.mPatrolUnresolved;
        actor.mPhase = Phase::Failed;
        actor.mTimer = kRetrySeconds;
    }

    void PackageBrain::patrolNext(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        FormId next = kNullFormId;
        if (!mSource.linkedRef(actor.mPatrolMarker, kNullFormId, next) || next == kNullFormId
            || next == kUnresolvedFormId)
        {
            if (actor.mPatrolMarker == actor.mPatrolFirst)
            {
                // A chain of one marker (or one that cannot be followed from its first): wait here again.
                const float idle = mSource.patrolIdle(actor.mPatrolMarker);
                actor.mTimer = idle >= 0.f ? idle : kPatrolDefaultIdleSeconds;
                return;
            }
            next = actor.mPatrolFirst; // the end of a chain: back to its start
        }
        actor.mPatrolMarker = next;
        double x = 0, y = 0, z = 0;
        if (!mSource.locate(next, x, y, z))
        {
            actor.mPhase = Phase::Failed;
            actor.mTimer = kRetrySeconds;
            return;
        }
        actor.mToPatrol = true;
        goTo(actor, x, y, z, writer, actor.mSpeed);
        if (actor.mPhase == Phase::Walking)
            ++mStats.mPatrolLegs;
    }

    void PackageBrain::beginFollow(Actor& actor, sdkgame::ActorRequestWriter&)
    {
        PackageTarget target;
        if (actor.mActive != nullptr && mSource.targetOf(*actor.mActive, target)
            && target.mType == PackageTargetType::SpecificReference && target.mValue != kNullFormId
            && target.mValue != kUnresolvedFormId && target.mValue != actor.mHandle.reference
            && mActors.count(static_cast<sdkgame::WorldId>(target.mValue)) != 0)
        {
            actor.mFollowTarget = static_cast<FormId>(target.mValue);
            actor.mFollowTimer = 0.f;
            actor.mToFollow = false;
            actor.mPhase = Phase::Following;
            return;
        }
        ++mStats.mFollowUnresolved;
        actor.mPhase = Phase::Done;
    }

    void PackageBrain::runFollow(Actor& actor, float seconds, sdkgame::ActorRequestWriter& writer)
    {
        actor.mFollowTimer -= seconds;
        if (actor.mFollowTimer > 0.f || actor.mGoalOut)
            return;
        actor.mFollowTimer = kFollowRepathSeconds;
        const auto found = mActors.find(static_cast<sdkgame::WorldId>(actor.mFollowTarget));
        if (found == mActors.end())
            return;
        const Actor& target = found->second;
        double tx = target.mX, ty = target.mY, tz = target.mZ;
        (void)writer.actorPosition(target.mHandle, tx, ty, tz);
        double sx = actor.mX, sy = actor.mY, sz = actor.mZ;
        (void)writer.actorPosition(actor.mHandle, sx, sy, sz);
        actor.mX = sx;
        actor.mY = sy;
        actor.mZ = sz;
        const double d = distance2d(tx, ty, sx, sy);
        if (d <= kFollowDistance)
            return;
        const double ux = (sx - tx) / d;
        const double uy = (sy - ty) / d;
        actor.mToAnchor = false;
        actor.mToFollow = true;
        goTo(actor, tx + ux * kFollowStandOff, ty + uy * kFollowStandOff, tz, writer, actor.mSpeed);
        if (actor.mPhase == Phase::Walking)
        {
            ++mStats.mFollowLegs;
            actor.mPhase = Phase::Following;
        }
    }

    bool PackageBrain::setVehicleRider(sdkgame::WorldId reference, bool rides)
    {
        const bool changed = rides ? mRiderRefs.insert(reference).second : mRiderRefs.erase(reference) != 0;
        const auto it = mActors.find(reference);
        if (it != mActors.end())
        {
            it->second.mRider = rides;
            if (!rides)
                it->second.mEvaluatedOnce = false; // its packages are looked at again at the next update
        }
        return changed;
    }

    bool PackageBrain::setFollowPlayer(sdkgame::WorldId reference, bool follow)
    {
        if (reference == sdkgame::kNoWorldId)
            return false;
        const bool changed = follow ? mFollowRefs.insert(reference).second : mFollowRefs.erase(reference) != 0;
        if (!follow)
            mWaitRefs.erase(reference); // task 0239: a dismissed follower no longer waits
        if (!changed)
            return false;
        if (follow)
            ++mStats.mFollowerRecruits;
        else
            ++mStats.mFollowerDismissals;
        const auto it = mActors.find(reference);
        if (it != mActors.end())
            it->second.mFollowPlayer
                = follow; // the actor's own state changes at the next update(), where a writer exists
        return true;
    }

    bool PackageBrain::setFollowerWaiting(sdkgame::WorldId reference, bool waiting)
    {
        if (reference == sdkgame::kNoWorldId)
            return false;
        const bool changed = waiting ? mWaitRefs.insert(reference).second : mWaitRefs.erase(reference) != 0;
        if (changed && waiting)
            ++mStats.mFollowerWaits;
        return changed;
    }

    void PackageBrain::enterFollowPlayer(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        actor.mHasDeferred = false;
        actor.mDeferred = nullptr;
        actor.mWoken = false;
        actor.mToFurniture = false;
        actor.mToPatrol = false;
        actor.mToFollow = true; // the goal result handler of a follow leg only sets the phase back
        actor.mFollowTimer = 0.f;
        actor.mFollowPlayerTimer = 0.f;
        actor.mActive = nullptr;
        if (actor.mGoalOut)
        {
            if (!writer.cancelGoal(moverOf(actor)))
                ++mStats.mWritesRefused;
            actor.mGoalOut = false;
        }
        if (actor.mSeated || actor.mHasSlot)
            (void)standUp(actor, writer, true); // a get-up clip, when there is one, plays out in update()
        actor.mPhase = Phase::Following;
    }

    void PackageBrain::leaveFollowPlayer(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        if (actor.mGoalOut)
        {
            if (!writer.cancelGoal(moverOf(actor)))
                ++mStats.mWritesRefused;
            actor.mGoalOut = false;
        }
        actor.mToFollow = false;
        actor.mPhase = Phase::Waiting;
        actor.mHomeX = actor.mX; // a dismissed follower stays where it is: its packages anchor here
        actor.mHomeY = actor.mY;
        actor.mHomeZ = actor.mZ;
        actor.mActive = nullptr;
        actor.mEvaluatedOnce = false;
        actor.mSinceEval = 0.f;
    }

    void PackageBrain::runFollowPlayer(Actor& actor, float seconds, sdkgame::ActorRequestWriter& writer)
    {
        if (mWaitRefs.count(actor.mHandle.reference) != 0) // task 0239: "Wait here"
        {
            if (actor.mGoalOut)
            {
                if (!writer.cancelGoal(moverOf(actor)))
                    ++mStats.mWritesRefused;
                actor.mGoalOut = false;
            }
            actor.mToFollow = false;
            actor.mFollowPlayerTimer = 0.f; // the first look after "Follow me" is at once
            return;
        }
        actor.mFollowPlayerTimer -= seconds;
        if (actor.mFollowPlayerTimer > 0.f)
            return;
        actor.mFollowPlayerTimer = kFollowerRepathSeconds;
        double px = 0, py = 0, pz = 0;
        if (!writer.playerPosition(px, py, pz))
        {
            ++mStats.mFollowerNoPlayer;
            return;
        }
        double sx = actor.mX, sy = actor.mY, sz = actor.mZ;
        (void)writer.actorPosition(actor.mHandle, sx, sy, sz);
        actor.mX = sx;
        actor.mY = sy;
        actor.mZ = sz;
        if (actor.mEscortRef != kNullFormId && runEscort(actor, px, py, sx, sy, writer)) // task 0332
            return;
        const double d = distance2d(px, py, sx, sy);
        if (d <= kFollowDistance)
            return; // near enough: a goal still out is left to finish
        const double ux = (sx - px) / d;
        const double uy = (sy - py) / d;
        const double gx = px + ux * kFollowStandOff;
        const double gy = py + uy * kFollowStandOff;
        if (actor.mGoalOut && distance2d(gx, gy, actor.mGoalX, actor.mGoalY) < kFollowerGoalSlack)
            return; // the goal out still leads to where the player is
        const sdkgame::ActorSpeed speed
            = d > kFollowerRunDistance ? sdkgame::ActorSpeed::Run : sdkgame::ActorSpeed::Walk;
        actor.mToAnchor = false;
        actor.mToFollow = true;
        goTo(actor, gx, gy, pz, writer, speed);
        if (actor.mGoalOut)
        {
            ++mStats.mFollowerLegs;
            if (speed == sdkgame::ActorSpeed::Run)
                ++mStats.mFollowerRuns;
        }
        actor.mPhase = Phase::Following;
    }

    bool PackageBrain::runEscort(
        Actor& actor, double playerX, double playerY, double actorX, double actorY, sdkgame::ActorRequestWriter& writer)
    {
        double dx = 0, dy = 0, dz = 0;
        if (mSource.targetIsElsewhere(actor.mEscortRef) || !mSource.locate(actor.mEscortRef, dx, dy, dz))
            return false; // not reachable yet: the actor follows the player (and is carried through doors)
        if (distance2d(actorX, actorY, dx, dy) > kEscortReach)
            return false; // beyond the navmesh: keep to the player until the destination is within reach
        if (distance2d(actorX, actorY, dx, dy) <= actor.mEscortRadius)
        {
            // arrived: the package's end fragment runs (DA16: stage 28) and the actor stays here
            if (actor.mGoalOut)
            {
                if (!writer.cancelGoal(moverOf(actor)))
                    ++mStats.mWritesRefused;
                actor.mGoalOut = false;
            }
            if (actor.mEscortDirect && !writer.setMovement(moverOf(actor), 0.f, 0.f))
                ++mStats.mWritesRefused;
            actor.mEscortDirect = false;
            actor.mToFollow = false;
            actor.mPackageFollow = false;
            actor.mEscortRef = kNullFormId;
            mTravellerRefs.erase(actor.mHandle.reference);
            mPackageFollowRefs.erase(actor.mHandle.reference); // task 0334: an arrived escort no longer follows
            actor.mAnchorX = dx;
            actor.mAnchorY = dy;
            actor.mAnchorZ = dz;
            actor.mPhase = Phase::Done;
            ++mStats.mEscortsArrived;
            fireEnd(actor);
            return true;
        }
        if (distance2d(playerX, playerY, actorX, actorY) > kEscortWaitDistance)
        {
            // the player is far behind: the escort waits for him where it is
            if (actor.mEscortDirect && !writer.setMovement(moverOf(actor), 0.f, 0.f))
                ++mStats.mWritesRefused;
            if (actor.mGoalOut)
            {
                if (!writer.cancelGoal(moverOf(actor)))
                    ++mStats.mWritesRefused;
                actor.mGoalOut = false;
            }
            actor.mPhase = Phase::Following;
            return true;
        }
        if (actor.mEscortDirect)
        {
            // no navmesh answered: straight at the destination, re-aimed every look
            const double away = distance2d(actorX, actorY, dx, dy);
            const double ux = (dx - actorX) / away;
            const double uy = (dy - actorY) / away;
            if (!writer.setMovement(moverOf(actor), static_cast<float>(ux * kEscortDirectSpeed),
                    static_cast<float>(uy * kEscortDirectSpeed)))
                ++mStats.mWritesRefused;
            actor.mGoalOut = false;
            actor.mPhase = Phase::Following;
            return true;
        }
        if (actor.mGoalOut && distance2d(dx, dy, actor.mGoalX, actor.mGoalY) < kArriveTolerance)
            return true; // the goal out already leads to the destination
        actor.mToAnchor = false;
        actor.mToFollow = true;
        goTo(actor, dx, dy, dz, writer, sdkgame::ActorSpeed::Walk);
        actor.mPhase = Phase::Following;
        return true;
    }

    void PackageBrain::handleTalk(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        const int request = actor.mTalkRequest;
        const bool endToo = actor.mTalkEndPending;
        actor.mTalkRequest = 0;
        actor.mTalkEndPending = false;
        if (request == 1)
        {
            if (!actor.mTalking) // the core's prepare (stage S6g) and its begin are one conversation
                ++mStats.mConversations;
            actor.mTalking = true;
            if (actor.mSeated)
            {
                // A get-up already under way (stage S6g: the core asked for it before the conversation began) goes on.
                const bool getUp = actor.mSlot.mPose == sdkgame::FurniturePose::Sleep || actor.mForceStand;
                actor.mForceStand = false;
                if (getUp)
                {
                    actor.mWoken = true;
                    if (!actor.mExiting)
                    {
                        ++mStats.mWakeUps;
                        if (standUp(actor, writer, true))
                            actor.mPhase = Phase::Done;
                    }
                }
                // A sitter stays where it is.
                if (endToo)
                {
                    actor.mTalkRequest = 2;
                    handleTalk(actor, writer);
                }
                return;
            }
            if (actor.mGoalOut)
            {
                if (!writer.cancelGoal(moverOf(actor)))
                    ++mStats.mWritesRefused;
                actor.mGoalOut = false;
            }
            if (actor.mHasSlot)
                releaseFurniture(actor);
            actor.mWoken = true; // takes its package up again afterwards
            if (endToo)
            {
                actor.mTalkRequest = 2;
                handleTalk(actor, writer);
            }
            return;
        }
        if (request == 2 && actor.mTalking)
        {
            actor.mTalking = false;
            if (actor.mWoken && !actor.mSeated && !actor.mExiting)
            {
                actor.mWoken = false;
                if (actor.mActive != nullptr)
                {
                    ++mStats.mResumes;
                    begin(actor, writer);
                }
            }
            // A sleeper still getting up resumes when the get-up ends (finishExit looks at mWoken).
        }
    }

    void PackageBrain::runClip(Actor& actor, float seconds, sdkgame::ActorRequestWriter& writer)
    {
        const FurnitureSlot& slot = actor.mSlot;
        actor.mClipClock += seconds;
        if (actor.mEntering)
        {
            const ClipMotion& motion = *slot.mEnterMotion;
            double x = 0, y = 0;
            float heading = 0.f;
            motionAt(motion, actor.mClipClock, actor.mStartX, actor.mStartY, actor.mStartHeading, x, y, heading);
            if (actor.mClipClock < motion.mDuration)
            {
                if (!writer.placeFurniture(actor.mHandle, x, y, actor.mStartZ, heading))
                    ++mStats.mWritesRefused;
                return;
            }
            const sdkgame::FurnitureUse use{ slot.mX, slot.mY, slot.mZ, slot.mHeading, slot.mPose, slot.mClip,
                slot.mClipPerSex };
            if (!writer.useFurniture(actor.mHandle, use))
                ++mStats.mWritesRefused;
            actor.mEntering = false;
            actor.mX = slot.mX;
            actor.mY = slot.mY;
            actor.mZ = slot.mZ;
            return;
        }
        if (actor.mExiting)
        {
            const ClipMotion& motion = *actor.mExitMotion;
            double x = 0, y = 0;
            float heading = 0.f;
            motionAt(motion, actor.mClipClock, slot.mX, slot.mY, slot.mHeading, x, y, heading);
            if (actor.mClipClock < motion.mDuration)
            {
                if (!writer.placeFurniture(actor.mHandle, x, y, slot.mZ, heading))
                    ++mStats.mWritesRefused;
                return;
            }
            if (!writer.placeFurniture(actor.mHandle, actor.mExitX, actor.mExitY, actor.mExitZ, actor.mExitHeading))
                ++mStats.mWritesRefused;
            finishExit(actor, writer);
        }
    }

    void PackageBrain::begin(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        if (actor.mElsewhereRef != kNullFormId)
        {
            // Task 0277: the Travel target stands in another cell. Wait, and be carried through the player's doors;
            // when the target can be placed the actor walks to it, and when the player's cell is the target's and it
            // still cannot be placed the old answer (the home is the anchor) applies.
            double x = 0, y = 0, z = 0;
            if (!mSource.targetIsElsewhere(actor.mElsewhereRef) && mSource.locate(actor.mElsewhereRef, x, y, z))
            {
                actor.mAnchorX = x;
                actor.mAnchorY = y;
                actor.mAnchorZ = z;
                actor.mElsewhereRef = kNullFormId;
                mTravellerRefs.erase(actor.mHandle.reference);
            }
            else if (mSource.targetIsElsewhere(actor.mElsewhereRef))
            {
                // Task 0286: the world can move the actor into the target's cell: no wait and no carry
                if (mTravelMoveHook && mTravelMoveHook(actor.mHandle.reference, actor.mElsewhereRef))
                {
                    ++mStats.mTravelMoves;
                    actor.mElsewhereRef = kNullFormId;
                    mTravellerRefs.erase(actor.mHandle.reference);
                    actor.mPhase = Phase::Done;
                    return;
                }
                mTravellerRefs.insert(actor.mHandle.reference);
                actor.mPhase = Phase::Failed;
                actor.mTimer = kElsewhereRetrySeconds;
                return;
            }
            else
            {
                actor.mElsewhereRef = kNullFormId;
                mTravellerRefs.erase(actor.mHandle.reference);
            }
        }
        if (actor.mActivity == PackageActivity::UseMagic && actor.mActive != nullptr)
        {
            // Task 0348: a UseMagic package casts its spell (its first Object ID target) once, at the player, and
            // stands
            PackageTarget target;
            if (mUseMagicHook && mSource.targetOf(*actor.mActive, target) && target.mType == PackageTargetType::ObjectId
                && target.mValue != kNullFormId && target.mValue != kUnresolvedFormId)
                mUseMagicHook(actor.mHandle, static_cast<FormId>(target.mValue));
            actor.mPhase = Phase::Done;
            return;
        }
        if (actor.mPackageFollow) // task 0310
        {
            actor.mToFollow = true;
            actor.mFollowPlayerTimer = 0.f;
            actor.mPhase = Phase::Following;
            return;
        }
        if (actor.mActivity == PackageActivity::Patrol)
        {
            beginPatrol(actor, writer);
            return;
        }
        if (actor.mActivity == PackageActivity::Follow)
        {
            beginFollow(actor, writer);
            return;
        }
        if (mFurniture != nullptr
            && (actor.mBehavior == PackageBehavior::Sleep || actor.mBehavior == PackageBehavior::Eat))
        {
            const sdkgame::FurniturePose pose = actor.mBehavior == PackageBehavior::Sleep
                ? sdkgame::FurniturePose::Sleep
                : sdkgame::FurniturePose::Sit;
            if (tryFurniture(actor, pose, std::max(actor.mRadius, kMinFurnitureRadius), writer))
                return;
            // A sleeper with no bed in range looks in the whole neighbourhood before it gives up (a package with a
            // small radius, such as a squatter's, still means "go to bed").
            if (actor.mBehavior == PackageBehavior::Sleep
                && std::max(actor.mRadius, kMinFurnitureRadius) < kMaxPackageRadius
                && tryFurniture(actor, pose, kMaxPackageRadius, writer))
                return;
        }
        const double away = distance2d(actor.mX, actor.mY, actor.mAnchorX, actor.mAnchorY);
        if (wanders(actor))
        {
            if (away > actor.mRadius + kArriveTolerance)
            {
                actor.mToAnchor = true;
                goTo(actor, actor.mAnchorX, actor.mAnchorY, actor.mAnchorZ, writer, actor.mSpeed);
            }
            else
            {
                actor.mPhase = Phase::Pausing;
                actor.mTimer = kPauseMinSeconds + nextUnit(actor) * (kPauseMaxSeconds - kPauseMinSeconds);
            }
            return;
        }
        const double tolerance = actor.mBehavior == PackageBehavior::Travel
            ? kArriveTolerance
            : std::max<double>(actor.mRadius, kArriveTolerance);
        if (away > tolerance)
        {
            actor.mToAnchor = true;
            goTo(actor, actor.mAnchorX, actor.mAnchorY, actor.mAnchorZ, writer, actor.mSpeed);
        }
        else
            actor.mPhase = Phase::Done;
    }

    void PackageBrain::start(Actor& actor, const PackageRecord* package, sdkgame::ActorRequestWriter& writer)
    {
        if (actor.mSeated && !actor.mExiting)
        {
            if (!standUp(actor, writer))
            {
                // The get-up clip plays first: the next package starts when it ends (finishExit).
                actor.mDeferred = package;
                actor.mHasDeferred = true;
                if (actor.mGoalOut)
                {
                    if (!writer.cancelGoal(moverOf(actor)))
                        ++mStats.mWritesRefused;
                    actor.mGoalOut = false;
                }
                return;
            }
        }
        else if (actor.mHasSlot)
            releaseFurniture(actor);
        ++mStats.mSwitches;
        actor.mBadSlots.clear();
        if (actor.mGoalOut)
        {
            if (!writer.cancelGoal(moverOf(actor)))
                ++mStats.mWritesRefused;
            actor.mGoalOut = false;
        }
        actor.mActive = package;
        actor.mToAnchor = false;
        if (package == nullptr)
        {
            mPackageFollowRefs.erase(actor.mHandle.reference); // task 0334
            actor.mBehavior = PackageBehavior::Stand;
            actor.mPhase = Phase::Idle;
            return;
        }
        actor.mBehavior = mSource.behaviorOf(*package);
        actor.mActivity = PackageActivity::None;
        actor.mSpeed = packageSpeed(*package);
        actor.mToPatrol = false;
        actor.mEndFired = false; // task 0274
        actor.mToFollow = false;
        actor.mPackageFollow = false; // task 0310
        actor.mEscortRef = kNullFormId; // task 0332
        actor.mEscortDirect = false;
        actor.mPatrolFirst = kNullFormId;
        actor.mPatrolMarker = kNullFormId;
        actor.mFollowTarget = kNullFormId;
        actor.mElsewhereRef = kNullFormId;
        mTravellerRefs.erase(actor.mHandle.reference);
        mPackageFollowRefs.erase(actor.mHandle.reference);
        if (actor.mBehavior == PackageBehavior::Stand || actor.mBehavior == PackageBehavior::Unsupported)
            actor.mActivity = mSource.activityOf(*package);
        // Task 0310: a Follow or Escort package that names the PLAYER leads the actor along behind him (Barbas's
        // DA03BarbasFollowPlayer and DA03BarbasEscortToShrine); the escort's far destination is not walked to
        if (mFollowPlayerPackages
            && (actor.mActivity == PackageActivity::Follow || actor.mActivity == PackageActivity::Escort))
        {
            PackageTarget target;
            if (mSource.targetOf(*package, target) && target.mType == PackageTargetType::SpecificReference
                && target.mValue == kPlayerFormId)
            {
                actor.mPackageFollow = true;
                // Task 0332: the actor goes through the doors the player uses, and an escort to a marker leads him
                // there
                mTravellerRefs.insert(actor.mHandle.reference);
                actor.mEscortRef = kNullFormId;
                if (actor.mActivity == PackageActivity::Escort && !package->mLocations.empty()
                    && package->mLocations.front().mType == PackageLocationType::NearReference
                    && package->mLocations.front().mValue != kNullFormId
                    && package->mLocations.front().mValue != kUnresolvedFormId)
                {
                    actor.mEscortRef = static_cast<FormId>(package->mLocations.front().mValue);
                    actor.mEscortRadius
                        = std::max(kEscortMinRadius, static_cast<double>(package->mLocations.front().mRadius));
                }
            }
        }
        if (actor.mPackageFollow)
            mPackageFollowRefs.insert(actor.mHandle.reference); // task 0334
        if (actor.mActivity == PackageActivity::Escort)
            ++mStats.mEscortsSkipped;
        if (mSource.tracesPackages())
        {
            PackageTarget traced;
            const bool hasTarget = mSource.targetOf(*package, traced);
            mSource.packageChosen(static_cast<FormId>(actor.mHandle.reference), actor.mBase, package,
                "behavior " + std::to_string(static_cast<int>(actor.mBehavior)) + " activity "
                    + std::to_string(static_cast<int>(actor.mActivity)) + " target "
                    + (hasTarget ? std::to_string(static_cast<int>(traced.mType)) + "/" + std::to_string(traced.mValue)
                                 : std::string("none"))
                    + (actor.mPackageFollow ? " follows the player" : ""));
        }
        if (actor.mBehavior == PackageBehavior::Unsupported && actor.mActivity == PackageActivity::None)
            ++mStats.mUnsupported;
        const bool sandboxLike
            = actor.mBehavior == PackageBehavior::Sandbox || actor.mBehavior == PackageBehavior::Wander;
        actor.mAnchorX = actor.mHomeX;
        actor.mAnchorY = actor.mHomeY;
        actor.mAnchorZ = actor.mHomeZ;
        actor.mRadius = sandboxLike ? kDefaultSandboxRadius : 0.f;
        if (!package->mLocations.empty())
        {
            const PackageLocation& loc = package->mLocations.front();
            bool placed = true;
            switch (loc.mType)
            {
                case PackageLocationType::NearReference:
                {
                    double x = 0, y = 0, z = 0;
                    // Task 0327: a scene's target in another cell than the player's is not walked to, even when its
                    // cell was loaded earlier (the player began outside, in the College's courtyard): the actor waits
                    // and is carried through the doors (begin() below)
                    const bool leadsPlayer = tracksScenePackages() && actor.mForced == package;
                    if (loc.mValue != kNullFormId && loc.mValue != kUnresolvedFormId
                        && !(leadsPlayer && mSource.targetIsElsewhere(static_cast<FormId>(loc.mValue)))
                        && mSource.locate(static_cast<FormId>(loc.mValue), x, y, z))
                    {
                        actor.mAnchorX = x;
                        actor.mAnchorY = y;
                        actor.mAnchorZ = z;
                    }
                    else
                        placed = false;
                    break;
                }
                case PackageLocationType::NearEditorLocation:
                    break;
                case PackageLocationType::NearLinkedReference:
                {
                    // Stage S6f: the reference the ACTOR is linked to with this keyword.
                    FormId link = kNullFormId;
                    double x = 0, y = 0, z = 0;
                    if (loc.mValue != kUnresolvedFormId
                        && mSource.linkedRef(actor.mHandle.reference, static_cast<FormId>(loc.mValue), link)
                        && link != kNullFormId && link != kUnresolvedFormId && mSource.locate(link, x, y, z))
                    {
                        actor.mAnchorX = x;
                        actor.mAnchorY = y;
                        actor.mAnchorZ = z;
                    }
                    else
                        placed = false;
                    break;
                }
                case PackageLocationType::NearPackageStart:
                case PackageLocationType::NearSelf:
                    actor.mAnchorX = actor.mX;
                    actor.mAnchorY = actor.mY;
                    actor.mAnchorZ = actor.mZ;
                    break;
                default:
                    placed = false; // in cell, linked reference, alias, object id/type, unknown: not placeable yet
                    break;
            }
            if (!placed && tracksScenePackages() && actor.mForced == package // only a scene's package leads the player
                && actor.mBehavior == PackageBehavior::Travel && loc.mType == PackageLocationType::NearReference
                && loc.mValue != kNullFormId && loc.mValue != kUnresolvedFormId
                && mSource.targetIsElsewhere(static_cast<FormId>(loc.mValue)))
                actor.mElsewhereRef = static_cast<FormId>(loc.mValue); // task 0277: begin() waits for the target
            if (!placed)
                ++mStats.mUnresolvedLocations;
            const auto radius = static_cast<double>(loc.mRadius);
            actor.mRadius = static_cast<float>(std::clamp(radius, 0.0, static_cast<double>(kMaxPackageRadius)));
        }
        // Task 0348: a package's OnBegin fragment (the ward lesson's package sets the quest's TimerInit)
        if (package != nullptr && !package->mBeginFunction.empty() && mBeginHook)
            mBeginHook(actor.mHandle.reference, *package);
        begin(actor, writer);
    }

    void PackageBrain::evaluate(Actor& actor, sdkgame::ActorRequestWriter& writer)
    {
        ++mStats.mEvaluations;
        const sdkgame::ActorClock clock = writer.clock();
        const PackageRecord* chosen = actor.mForced != nullptr
            ? actor.mForced
            : selectPackage(actor.mPackages, clock.hour, clock.day, clock.valid, mSource, actor.mBase,
                static_cast<FormId>(actor.mHandle.reference));
        if (mSource.tracesPackages()) // task 0340 (a developer aid): what each evaluation chose and from how many
            mSource.packageChosen(static_cast<FormId>(actor.mHandle.reference), actor.mBase, chosen,
                "evaluated among " + std::to_string(actor.mPackages.size())
                    + (actor.mForced != nullptr ? " (forced)" : ""));
        if (chosen == nullptr)
        {
            ++mStats.mNoPackage;
            if (actor.mPhase == Phase::Waiting)
                actor.mPhase = Phase::Idle;
        }
        if (chosen != actor.mActive)
        {
            start(actor, chosen, writer);
            actor.mGreetWait = 0;
        }
        // Task 0271: a ForceGreet package wants the player talked to
        FormId greetTopic = kNullFormId;
        const bool greets = chosen != nullptr && mGreetHook && mSource.forceGreetTopic(*chosen, greetTopic);
        if (greets)
        {
            // Task 0305: the greeting package leads the actor to the player (DLC1VQ00's messenger waits outside the
            // town); the core's forced greeting only opens within the range the Lua script allows
            double px = 0, py = 0, pz = 0;
            if (!actor.mFollowPlayer && !actor.mRider && writer.playerPosition(px, py, pz))
            {
                double sx = actor.mX, sy = actor.mY, sz = actor.mZ;
                (void)writer.actorPosition(actor.mHandle, sx, sy, sz);
                if (distance2d(px, py, sx, sy) > mGreetFrom)
                {
                    actor.mGreetApproach = true;
                    return;
                }
            }
            if (actor.mGreetWait <= 0)
            {
                actor.mGreetWait = kGreetAskEvaluations;
                mGreetHook(actor.mHandle.reference, actor.mBase, greetTopic);
            }
            else
                --actor.mGreetWait;
        }
    }

    void PackageBrain::run(Actor& actor, float seconds, sdkgame::ActorRequestWriter& writer)
    {
        if (actor.mSnapNext)
        {
            actor.mSnapNext = false;
            if (writer.placeActor(actor.mHandle, actor.mAnchorX, actor.mAnchorY, actor.mAnchorZ, actor.mHeading))
            {
                ++mStats.mTravelSnaps;
                actor.mX = actor.mAnchorX;
                actor.mY = actor.mAnchorY;
                actor.mZ = actor.mAnchorZ;
                actor.mPhase = Phase::Done;
            }
            else
            {
                ++mStats.mWritesRefused;
                actor.mPhase = Phase::Failed;
                actor.mTimer = kRetrySeconds;
            }
            return;
        }
        if (actor.mUseNext)
        {
            actor.mUseNext = false;
            const FurnitureSlot& slot = actor.mSlot;
            const bool clip = !actor.mSkipEnter && slot.mEnterMotion != nullptr && !slot.mEnterClip.empty();
            actor.mSkipEnter = false;
            const sdkgame::FurnitureUse use = clip ? sdkgame::FurnitureUse{ actor.mStartX, actor.mStartY, actor.mStartZ,
                actor.mStartHeading, slot.mPose, slot.mEnterClip, slot.mClipPerSex }
                                                   : sdkgame::FurnitureUse{ slot.mX, slot.mY, slot.mZ, slot.mHeading,
                                                         slot.mPose, slot.mClip, slot.mClipPerSex };
            if (actor.mHasSlot && writer.useFurniture(actor.mHandle, use))
            {
                actor.mToFurniture = false;
                actor.mSeated = true;
                actor.mPhase = Phase::Seated;
                actor.mX = use.x;
                actor.mY = use.y;
                actor.mZ = use.z;
                if (clip)
                {
                    actor.mEntering = true;
                    actor.mClipClock = 0.f;
                    ++mStats.mEnters;
                }
                ++mStats.mSeatings;
                const bool forever
                    = actor.mBehavior == PackageBehavior::Sleep || actor.mBehavior == PackageBehavior::Eat;
                actor.mSeatTimer
                    = forever ? -1.f : kSitMinSeconds + nextUnit(actor) * (kSitMaxSeconds - kSitMinSeconds);
                actor.mIdleVariant = 0;
                // task 0448: a bar stool or table seat (only with the bar clips on) cycles whatever the chair setting
                actor.mIdleTimer = actor.mSlot.mPose == sdkgame::FurniturePose::Sit
                        && (mOptions.mSeatIdleVariants || actor.mSlot.mSeatKind != SeatKind::Chair)
                        && actor.mSlot.mClip == seatIdlesFor(actor.mSlot.mSeatKind).mNames[0]
                    ? kIdleVariantMinSeconds + nextUnit(actor) * (kIdleVariantMaxSeconds - kIdleVariantMinSeconds)
                    : -1.f;
            }
            else
            {
                ++mStats.mWritesRefused;
                ++mStats.mFurnitureFailed;
                if (actor.mHasSlot && actor.mBadSlots.size() < kMaxBadSlots)
                    actor.mBadSlots.push_back(actor.mSlot.mKey);
                releaseFurniture(actor);
                actor.mPhase = Phase::Failed;
                actor.mTimer = kFurnitureRetrySeconds;
            }
            return;
        }
        if (actor.mEntering || actor.mExiting)
        {
            runClip(actor, seconds, writer);
            return;
        }
        if (actor.mTalking)
            return; // the actor waits while the player talks to it
        if (actor.mFaceNext)
        {
            actor.mFaceNext = false;
            if (!writer.setHeading(moverOf(actor), actor.mFaceHeading))
                ++mStats.mWritesRefused;
        }
        switch (actor.mPhase)
        {
            case Phase::Pausing:
            {
                actor.mTimer -= seconds;
                if (actor.mTimer > 0.f)
                    return;
                if (sitAllowed(actor) && nextUnit(actor) < kSitChance
                    && tryFurniture(
                        actor, sdkgame::FurniturePose::Sit, std::max(actor.mRadius, kMinFurnitureRadius), writer))
                    return;
                if (leanAllowed(actor)
                    && tryFurniture(
                        actor, sdkgame::FurniturePose::Sit, std::max(actor.mRadius, kMinFurnitureRadius), writer, true))
                    return;
                const double angle = static_cast<double>(nextUnit(actor)) * kTwoPi;
                const double reach
                    = static_cast<double>(actor.mRadius) * std::sqrt(static_cast<double>(nextUnit(actor)));
                actor.mToAnchor = false;
                goTo(actor, actor.mAnchorX + std::cos(angle) * reach, actor.mAnchorY + std::sin(angle) * reach,
                    actor.mAnchorZ, writer, actor.mSpeed);
                return;
            }
            case Phase::Patrolling:
            {
                actor.mTimer -= seconds;
                if (actor.mTimer > 0.f)
                    return;
                patrolNext(actor, writer);
                return;
            }
            case Phase::Following:
                runFollow(actor, seconds, writer);
                return;
            case Phase::Seated:
            {
                changeSeatIdle(actor, seconds, writer);
                if (actor.mSeatTimer < 0.f)
                    return; // sleeping or eating: until the package ends
                actor.mSeatTimer -= seconds;
                if (actor.mSeatTimer > 0.f)
                    return;
                if (!standUp(actor, writer))
                    return; // the get-up clip is playing
                if (wanders(actor))
                {
                    actor.mPhase = Phase::Pausing;
                    actor.mTimer = 2.f;
                }
                else
                    actor.mPhase = Phase::Done;
                return;
            }
            case Phase::Failed:
            {
                actor.mTimer -= seconds;
                if (actor.mTimer > 0.f)
                    return;
                if (actor.mActive != nullptr)
                    begin(actor, writer);
                else
                    actor.mPhase = Phase::Idle;
                return;
            }
            default:
                return;
        }
    }

    void PackageBrain::update(float seconds, sdkgame::ActorRequestWriter& writer)
    {
        if (!std::isfinite(seconds) || seconds < 0.f)
            seconds = 0.f;
        seconds = std::min(seconds, kMaxStepSeconds);
        const std::uint32_t revision = mSource.packagesRevision();
        const bool listsChanged = revision != mPackagesRevision; // task 0277: ask for every actor's packages again
        mPackagesRevision = revision;
        for (auto& [key, actor] : mActors)
        {
            if (listsChanged)
                actor.mResolved = false;
            if (!actor.mResolved)
            {
                if (!mSource.ready())
                    continue;
                actor.mResolved = true;
                actor.mListRevision = mSource.packageListRevision();
                if (!mSource.packagesForReference(key, actor.mBase, actor.mPackages))
                    actor.mPackages.clear();
                actor.mEvaluatedOnce = false;
            }
            else if (const std::uint64_t listRevision = mSource.packageListRevision();
                     listRevision != actor.mListRevision)
            {
                // task 0274: a quest started or moved on; a list that really changed is evaluated again
                actor.mListRevision = listRevision;
                std::vector<const PackageRecord*> now;
                if (!mSource.packagesForReference(key, actor.mBase, now))
                    now.clear();
                if (now != actor.mPackages)
                {
                    actor.mPackages = std::move(now);
                    actor.mEvaluatedOnce = false;
                }
            }
            if (actor.mRider) // task 0274: the cart rules move it
                continue;
            if (actor.mTalkRequest != 0)
                handleTalk(actor, writer);
            // Task 0196: a follower of the player does not evaluate packages; a get-up clip still plays out.
            // Task 0340: a package a scene forces (C01AmbushScene sends Farkas, a follower, to the ambush point) wins
            // over following; when the scene lets go the follower follows again
            const bool follows = actor.mFollowPlayer && actor.mForced == nullptr;
            if (follows && !actor.mFollowEntered)
            {
                actor.mFollowEntered = true;
                enterFollowPlayer(actor, writer);
            }
            else if (!follows && actor.mFollowEntered)
            {
                actor.mFollowEntered = false;
                leaveFollowPlayer(actor, writer);
            }
            if (follows)
            {
                if (actor.mEntering || actor.mExiting)
                    run(actor, seconds, writer);
                else if (!actor.mTalking)
                    runFollowPlayer(actor, seconds, writer);
                continue;
            }
            if (actor.mGreetApproach) // task 0305
            {
                double px = 0, py = 0, pz = 0;
                bool near = true;
                if (writer.playerPosition(px, py, pz))
                {
                    double sx = actor.mX, sy = actor.mY, sz = actor.mZ;
                    (void)writer.actorPosition(actor.mHandle, sx, sy, sz);
                    actor.mX = sx;
                    actor.mY = sy;
                    actor.mZ = sz;
                    near = distance2d(px, py, sx, sy) <= mGreetStop;
                }
                if (near || actor.mTalking)
                {
                    actor.mGreetApproach = false;
                    if (actor.mGreetApproaching)
                    {
                        actor.mGreetApproaching = false;
                        leaveFollowPlayer(actor, writer);
                    }
                }
                else
                {
                    if (!actor.mGreetApproaching)
                    {
                        actor.mGreetApproaching = true;
                        enterFollowPlayer(actor, writer);
                    }
                    if (actor.mEntering || actor.mExiting)
                        run(actor, seconds, writer);
                    else
                        runFollowPlayer(actor, seconds, writer);
                    continue;
                }
            }
            actor.mSinceEval += seconds;
            if (!actor.mTalking && !actor.mExiting
                && (!actor.mEvaluatedOnce || actor.mSinceEval >= mOptions.mReevaluateSeconds))
            {
                const bool first = !actor.mEvaluatedOnce;
                actor.mEvaluatedOnce = true;
                actor.mSinceEval = 0.f;
                if (first)
                    actor.mSinceEval = -nextUnit(actor) * mOptions.mReevaluateSeconds; // spread the actors over frames
                evaluate(actor, writer);
            }
            if (actor.mPackageFollow && !actor.mEntering && !actor.mExiting && !actor.mTalking) // task 0310
                runFollowPlayer(actor, seconds, writer);
            else
                run(actor, seconds, writer);
        }
    }

    bool PackageBrain::forcePackage(sdkgame::WorldId reference, const PackageRecord* package)
    {
        if (tracksScenePackages()) // task 0277: remembered by placement, so the package outlives the actor being
                                   // removed
        {
            if (package != nullptr)
                mForcedRefs[reference] = package;
            else
                mForcedRefs.erase(reference);
        }
        const auto it = mActors.find(reference);
        if (it == mActors.end())
            return false;
        it->second.mForced = package;
        it->second.mEvaluatedOnce = false; // evaluated again at the next update
        return true;
    }

    void PackageBrain::sleepers(std::vector<Sleeper>& out) const
    {
        for (const auto& [reference, a] : mActors) // a std::map: ascending placement order
            if (a.mSeated && a.mHasSlot && a.mSlot.mPose == sdkgame::FurniturePose::Sleep && !a.mEntering && !a.mExiting
                && !a.mTalking)
                out.push_back({ reference, a.mSlot.mX, a.mSlot.mY, a.mSlot.mZ });
    }

    std::optional<PackageBrain::ActorView> PackageBrain::view(sdkgame::WorldId reference) const
    {
        const auto it = mActors.find(reference);
        if (it == mActors.end())
            return std::nullopt;
        const Actor& a = it->second;
        ActorView v;
        v.mActive = a.mActive;
        v.mBehavior = a.mBehavior;
        v.mPhase = a.mPhase;
        v.mX = a.mX;
        v.mY = a.mY;
        v.mZ = a.mZ;
        v.mAnchorX = a.mAnchorX;
        v.mAnchorY = a.mAnchorY;
        v.mAnchorZ = a.mAnchorZ;
        v.mRadius = a.mRadius;
        v.mPackages = a.mPackages.size();
        v.mSeated = a.mSeated;
        v.mSlotKey = a.mHasSlot ? a.mSlot.mKey : 0;
        v.mActivity = a.mActivity;
        v.mSpeed = a.mSpeed;
        v.mTalking = a.mTalking;
        v.mEntering = a.mEntering;
        v.mExiting = a.mExiting;
        v.mPatrolMarker = a.mPatrolMarker;
        return v;
    }
}
