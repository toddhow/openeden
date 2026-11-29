#ifndef OPENMW_MWRENDER_UNPAUSEDCLOCK_HPP
#define OPENMW_MWRENDER_UNPAUSEDCLOCK_HPP

// Task 0455 (shared with the talk gestures of task 0452): a clock for things that must keep moving in front of an open
// conversation box. A conversation box pauses the simulation, so the group time an animation controller is given stands
// still (RenderManager::update hands dt 0 down). This clock follows the group time while it moves and the wall clock
// while the group time stands still, a step of at most kMaxWallStep so a stall does not jump. Both times are given.
//
// Only a neutral conversation keeps things moving: every other pause (the Escape menu, the inventory, the journal, a
// loading pause) freezes the people, as in the game. So the wall clock is followed only while conversationOpen() is
// true (World sets it every frame from the dialogue session); otherwise the clock stands still with the group time.

#include <algorithm>
#include <atomic>
#include <chrono>

namespace MWRender
{
    /// Seconds on the steady wall clock (the origin means nothing).
    inline float wallSeconds() noexcept
    {
        return std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    class UnpausedClock
    {
    public:
        static constexpr float kMaxWallStep = 0.25f;

        /// Set by the world once a frame: a neutral conversation box is open.
        static void setConversationOpen(bool open) noexcept { flag().store(open, std::memory_order_relaxed); }
        [[nodiscard]] static bool conversationOpen() noexcept { return flag().load(std::memory_order_relaxed); }

        /// Takes the controller's group time and a wall time (seconds, any origin); returns this call's step.
        float advance(float groupTime, float wallTime) noexcept
        {
            if (!mSet)
            {
                mSet = true;
                mLastGroup = groupTime;
                mLastWall = wallTime;
            }
            const float simulated = groupTime - mLastGroup;
            const float wallStep
                = conversationOpen() ? std::min(std::max(wallTime - mLastWall, 0.f), kMaxWallStep) : 0.f;
            const float step = simulated > 0.f ? simulated : wallStep;
            if (!(simulated > 0.f))
                mPaused += step;
            mNow += step;
            mLastGroup = groupTime;
            mLastWall = wallTime;
            return step;
        }

        [[nodiscard]] float now() const noexcept { return mNow; }

        /// The wall time that passed while the group time stood still. `groupTime + paused()` is a time that is the
        /// group time while the game runs and goes on in front of an open conversation box, continuous across both
        /// (for clips that are sampled at a time, such as an idle).
        [[nodiscard]] float paused() const noexcept { return mPaused; }

    private:
        static std::atomic<bool>& flag() noexcept
        {
            static std::atomic<bool> sOpen{ false };
            return sOpen;
        }

        bool mSet = false;
        float mNow = 0.f;
        float mPaused = 0.f;
        float mLastGroup = 0.f;
        float mLastWall = 0.f;
    };
}

#endif
