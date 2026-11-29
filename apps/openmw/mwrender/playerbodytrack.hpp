#ifndef OPENMW_MWRENDER_PLAYERBODYTRACK_HPP
#define OPENMW_MWRENDER_PLAYERBODYTRACK_HPP

// Task 0222 (the player has a Skyrim body): the pure rules of the player's drawn body. Nothing here reads a file or
// touches the renderer, so a test runs them as they are.
//
//   * GroundSpeed turns the player's position over frames into the speed the gait blends by (the same number the
//     physics side gives a neutral actor, task 0148): the horizontal distance over the frame time. A frame time that
//     is zero, negative or not finite (a paused game) changes nothing; a jump over kTeleportUnits in one frame (a door,
//     a teleport) is no walk: speed 0 and the place is taken over (so is one that implies over kMaxGroundSpeed).
//   * SwingWatch tells the frame a swing began, from the token the pack counts up (PlayerBodyState::swingToken).
//   * SwingRelease (task 0469) says when a swing clip the body played once is over: the pose controller holds the last
//     pose of a one-shot clip for ever, and for the player's body nothing else ends it.
//   * RebuildGate says when the body must be made again: the pack's revision changed to something other than 0 ("not
//     ready") and it is not the one already built or already failed.
//
// Threads: main thread only. No allocation.

#include <cmath>
#include <cstdint>

namespace MWRender::PlayerBodyTrack
{
    /// A move of more than this in one frame is a teleport, not a walk. Game units (a run is about 350 a second, so a
    /// frame of a second stays under it; the longest frame the game allows is 0.2 s).
    inline constexpr double kTeleportUnits = 1000.0;

    /// Task 0432: no walk, run or fall of the stub player reaches this horizontal speed (a run is 350 units a second),
    /// so a jump that implies more is a teleport too, however short: a 900 unit hop gave 54,000 units a second and the
    /// legs spun at the run for half a second afterwards (the smoothed speed read 1,678).
    inline constexpr double kMaxGroundSpeed = 1500.0;

    class GroundSpeed
    {
    public:
        float update(double x, double y, float dt)
        {
            if (!(dt > 0.f) || !std::isfinite(dt))
                return mSpeed;
            if (!std::isfinite(x) || !std::isfinite(y))
            {
                mSpeed = 0.f;
                return mSpeed;
            }
            if (!mHave)
            {
                mHave = true;
                mX = x;
                mY = y;
                mSpeed = 0.f;
                return mSpeed;
            }
            const double dx = x - mX;
            const double dy = y - mY;
            mX = x;
            mY = y;
            const double distance = std::sqrt(dx * dx + dy * dy);
            const double speed = distance / static_cast<double>(dt);
            mSpeed = (distance > kTeleportUnits || speed > kMaxGroundSpeed) ? 0.f : static_cast<float>(speed);
            return mSpeed;
        }

        void reset()
        {
            mHave = false;
            mSpeed = 0.f;
        }

    private:
        bool mHave = false;
        double mX = 0.0;
        double mY = 0.0;
        float mSpeed = 0.f;
    };

    class SwingWatch
    {
    public:
        /// True once for each change of the token to a number above the one seen last.
        bool poll(std::uint32_t token)
        {
            if (token == mSeen)
                return false;
            const bool grew = token > mSeen;
            mSeen = token;
            return grew;
        }
        /// Takes the token as already seen (a body made while a swing is underway does not play it from the start).
        void adopt(std::uint32_t token) { mSeen = token; }

    private:
        std::uint32_t mSeen = 0;
    };

    /// Task 0469: the end of a one-shot clip on the player's body. `begin()` at each swing; `update()` each frame while
    /// it is active, with the clip's playback length and how far it has played (when the sidecar's data is known); true
    /// once, when the clip has played to its end (or, with no data, after kNoDataSeconds): the caller then gives the
    /// body back to the idle and the gait.
    class SwingRelease
    {
    public:
        /// A clip whose length is not known (its sidecar never arrived) is let go after this long.
        static constexpr float kNoDataSeconds = 3.f;

        void begin()
        {
            mActive = true;
            mElapsed = 0.f;
        }
        void cancel() { mActive = false; }
        [[nodiscard]] bool active() const { return mActive; }

        bool update(float dt, bool haveDuration, float duration, float playbackTime)
        {
            if (!mActive)
                return false;
            if (std::isfinite(dt) && dt > 0.f)
                mElapsed += dt;
            const bool known = haveDuration && std::isfinite(duration) && duration > 0.f;
            const bool over = known ? (std::isfinite(playbackTime) && playbackTime >= duration)
                                    : mElapsed >= kNoDataSeconds;
            if (over)
                mActive = false;
            return over;
        }

    private:
        bool mActive = false;
        float mElapsed = 0.f;
    };

    class RebuildGate
    {
    public:
        [[nodiscard]] bool wants(std::uint32_t revision) const { return revision != 0 && revision != mHandled; }
        void built(std::uint32_t revision) { mHandled = revision; }
        /// The build of this revision failed: it is not tried again until the revision changes.
        void failed(std::uint32_t revision) { mHandled = revision; }

    private:
        std::uint32_t mHandled = 0;
    };
}

#endif
