#ifndef OPENMW_MWRENDER_SKYRIMTURN_HPP
#define OPENMW_MWRENDER_SKYRIMTURN_HPP

// Task 0454 (`[Game] neutral actor turn clips`): a standing Skyrim person who is told to face another way turns in
// place with the game's own clip (npc_turnleft90, npc_turnright90, npc_turnleft180, npc_turnright180) instead of
// changing its heading in one frame. The physics side has ALREADY put the final heading in the actor's position (the
// capsule, the collision, the Ptr: where it was asked to face); this controller only decides what is DRAWN. It plays
// the clip through the actor's pose controller (one shot, over the idle) and draws the body at the heading `from` moved
// towards `to` by the share of the clip's own root turn that has played (HavokPack::StandingTurn, from the animation
// data's root motion), so the feet and the body follow one clock: the clip. It ends on `to` exactly and gives the idle
// back.
//
// Nothing here moves a body anywhere but the drawn root's rotation. A walk, a furniture use, a placement or a new
// heading (anything the world rotates the actor for) cancels it with the final heading (Scene::cancelNeutralActorTurn).
//
// Threads: begin() and cancel() are called on the main thread (World::doPhysics); run() is called by the object's
// update (an update worker for some objects). One mutex guards the small state; run() allocates nothing and reads no
// clock.

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

#include <components/animation/controller.hpp>
#include <components/animation/transform.hpp>
#include <components/esm/position.hpp>

namespace MWRender::SkyrimPose
{
    class Controller;
}

namespace MWRender::SkyrimTurn
{
    /// Seconds the clip may take to start before the turn is given up (the clip is decoded on a worker the first time):
    /// the body then simply takes its final heading.
    inline constexpr float kStartTimeout = 4.f;

    class Controller : public Anim::Controller
    {
    public:
        /// `pose` is held by a raw pointer: the same object's keepAlive keeps it alive.
        explicit Controller(SkyrimPose::Controller* pose);

        /// Main thread. Starts a turn of the drawn body from heading `from` to heading `to` (radians, the engine's
        /// ESM::Position convention; `base` supplies the other two angles) with `clip` (a file name under the sex
        /// folder). False (and nothing started) when the pose controller is busy (a seat, a bed, a combat clip) or the
        /// two headings are not numbers.
        bool begin(const ESM::Position& base, float from, float to, std::string_view clip);
        /// Main thread. Ends a turn at once: the drawn body takes its final heading. A no-op when none runs.
        void cancel();
        [[nodiscard]] bool turning() const;

        /// Task 0456: the heading the body is drawn at now (while a turn plays; `fallback` otherwise). Main thread.
        [[nodiscard]] float drawnHeadingOr(float fallback) const;
        /// Task 0456: drawn heading minus the final heading, wrapped, while a turn plays (0 otherwise): what the
        /// look-at adds to its yaw so that the head aims by the body that is drawn. Any thread.
        [[nodiscard]] float lookYawOffset() const { return mOffset.load(std::memory_order_relaxed); }

        void run(vsg::Object& target, float time) const override;

    private:
        void finish(Anim::Transform* root, bool endClip) const; // mMutex held

        SkyrimPose::Controller* mPose;
        mutable std::mutex mMutex;
        mutable bool mActive = false;
        mutable bool mNeedStart = false;
        mutable float mStartedAt = 0.f;
        ESM::Position mBase;
        float mFrom = 0.f;
        float mTo = 0.f;
        mutable float mDrawn = 0.f; ///< the heading drawn last (mMutex)
        mutable std::atomic<float> mOffset{ 0.f };
        unsigned mGeneration = 0; ///< the pose controller's generation just after our clip started
    };
}

#endif
