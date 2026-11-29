#ifndef OPENMW_MWRENDER_SKYRIMLOOKAT_HPP
#define OPENMW_MWRENDER_SKYRIMLOOKAT_HPP

// Task 0445 (`[Game] neutral actor look at`): a neutral Skyrim person turns the head, and the neck and spine a little,
// toward a target the world picks (the speaker of a scene line, a conversation partner, the player when he is near).
//
// The controller is added AFTER the idle, locomotion and pose controllers of the actor, so it runs on top of the clip
// pose of the same update. The clip controllers rewrite every bone they own each frame, so the controller must not
// accumulate: it remembers what it wrote per bone and, when it finds its own output still in the node (nothing
// rewrote it), starts from the base it kept instead.
//
// A bone's turn is a rotation in the actor's model space (yaw about +Z, pitch about +X, InertialMotion::Gaze). A bone
// stores a LOCAL rotation, so with P the model rotation of the bone's parent and L its local rotation, the new local
// rotation is  P^T * G * P * L  (G the turn). The scale of bones is taken as 1.
//
// Threads: setTarget/clearTarget are called on the main thread (World::doPhysics via Scene::setNeutralActorGaze);
// run() is called by the object's update (an update worker for some objects). The request is three atomics; the
// tracker and the bone memory belong to run(). run() allocates nothing. Its time step is the group time, or while that
// stands still (a conversation box pauses the simulation, task 0455) the wall clock (UnpausedClock).

#include <array>
#include <atomic>
#include <string>
#include <vector>

#include <vsg/maths/mat3.h>

#include <components/animation/bones.hpp>
#include <components/animation/controller.hpp>
#include <components/animation/transform.hpp>
#include <components/inertialmotion/gaze.hpp>

#include "unpausedclock.hpp"

namespace MWRender::SkyrimPose
{
    class Controller;
}
namespace MWRender::SkyrimTurn
{
    class Controller;
}

namespace MWRender::SkyrimLookAt
{
    /// The bones that turn, in hierarchy order (each is a descendant of the one before it).
    enum class Slot : std::size_t
    {
        Spine = 0,
        Neck = 1,
        Head = 2,
    };
    inline constexpr std::size_t kSlots = 3;

    class Controller : public Anim::Controller
    {
    public:
        /// `paths[slot]` is the chain of transforms from the skeleton's root to the bone (BonePath); an empty path
        /// leaves that bone alone. `pose` (may be null) says when the person lies in bed or plays a combat clip: the
        /// head is then left to the clip. Held by a raw pointer: it is kept alive by the same object's `keepAlive`.
        Controller(std::array<Anim::BonePath, kSlots> paths, const SkyrimPose::Controller* pose);

        /// Main thread: look toward (yaw, pitch) radians in the actor's model space.
        void setTarget(float yaw, float pitch);
        /// Task 0456: while the person turns in place with a clip (the world already holds the final heading, the body
        /// is drawn part of the way round) the target is aimed by the drawn body: the turn controller's offset is added
        /// to the yaw. Held by a raw pointer (the same object's keepAlive). Set once, before the first run.
        void setTurn(const SkyrimTurn::Controller* turn) { mTurn = turn; }

        /// Main thread: look straight ahead again (the turn eases out).
        void clearTarget();

        void run(vsg::Object& target, float time) const override;

        /// Developer aid: with OPENEDEN_LOOKAT_TRACE set, the head yaw and pitch are logged about once a second while
        /// the head is turned, under this name.
        void setTraceName(std::string name) { mTraceName = std::move(name); }

        /// For tests and the trace: the angles of the last run.
        [[nodiscard]] InertialMotion::Gaze::BoneAngles lastAngles() const { return mLast; }
        [[nodiscard]] std::size_t boundBones() const;

    private:
        struct BoneState
        {
            Anim::BonePath mPath;
            vsg::mat3 mBase; ///< what the clip wrote (the local rotation before the turn)
            vsg::mat3 mOut; ///< what this controller wrote
            bool mWrote = false;
        };

        mutable std::array<BoneState, kSlots> mBones;
        const SkyrimPose::Controller* mPose;
        const SkyrimTurn::Controller* mTurn = nullptr;
        std::atomic<bool> mHas{ false };
        std::atomic<float> mYaw{ 0.f };
        std::atomic<float> mPitch{ 0.f };
        mutable InertialMotion::Gaze::Tracker mTracker;
        mutable InertialMotion::Gaze::BoneAngles mLast;
        mutable UnpausedClock mClock; // task 0455: steps in front of an open conversation box too
        std::string mTraceName;
        mutable float mTraceAt = -1000.f;
    };
}

#endif
