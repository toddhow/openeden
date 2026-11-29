#ifndef OPENMW_MWRENDER_SKYRIMPOSE_HPP
#define OPENMW_MWRENDER_SKYRIMPOSE_HPP

// Task 0135 stage S6b (furniture use, `[Game] neutral actor idles`): the pose a neutral Skyrim actor holds while it
// sits or sleeps. One controller per drawn actor, added AFTER the idle (or locomotion) controller so that, while it is
// active, its bone writes win. While inactive it does nothing (one mutex lock and a flag test a frame). The clip is a
// Havok clip (components/havokpack) decoded on a worker through SkyrimIdle::loadIdleAsync, looped from the moment it
// became active.
//
// Threads: setClip is called on the main thread (World::doPhysics, via Scene::setNeutralActorPose); run() is called by
// the object's update (an update worker for some objects). The few members both touch are guarded by one mutex; run()
// allocates nothing once the clip is resolved.

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <components/animation/controller.hpp>
#include <components/animation/transform.hpp>

#include <components/havokpack/clipevents.hpp>
#include <components/havokpack/seatblend.hpp>
#include <components/havokpack/seatgesture.hpp>

#include "skyrimclipmeta.hpp"
#include "skyrimidle.hpp"
#include "unpausedclock.hpp"

namespace MWRender::SkyrimPose
{
    class Controller : public Anim::Controller
    {
    public:
        using BoneMap = SkyrimIdle::Controller::BoneMap;

        /// `vfs` must outlive the controller (the game's VFS does). `skeletonNifPath` and `female` name the clip files.
        Controller(const VFS::Manager& vfs, std::string skeletonNifPath, bool female, BoneMap bones);

        /// Main thread. Starts looping `clip` (a file name under the animations folder, no extension); `perSex` says it
        /// is in the male/female sub-folder. An empty name switches the pose off (the idle shows again).
        void setClip(std::string_view clip, bool perSex);

        /// Task 0212: the sidecar project of a creature (`wolfproject`); empty (the default) is the person's. Set once,
        /// before the first clip, on the main thread.
        void setProject(std::string project) { mProject = std::move(project); }

        /// Task 0170 (combat): plays `clip` ONCE (no loop) from the moment it is decoded and holds its last pose until
        /// setClip("") ends it; the events and length of the clip arrive through meta(). Main thread.
        /// Task 0456: with `layered` the clip is not a hard cut: its weight over the pose under it (what the idle or
        /// locomotion controller wrote this frame) rises over the first seconds and falls over the last ones
        /// (HavokPack::OneShotFade, the seat blend's smoothstep), it does not block the head look-at (gazeBlocked), and
        /// a layered clip that replaces another layered one that is drawing fades in from the pose that one last drew.
        void playOnce(std::string_view clip, bool perSex, bool layered = false);

        /// Task 0178: the one-shot clip runs at `multiplier` times its speed (the bow's draw speed); playOnce and
        /// setClip put it back to 1. Main thread. A value that is not finite or not above 0 is ignored.
        void setRate(float multiplier);

        /// The one-shot clip's meta (null until the worker has read it, after a clip that failed to decode and while
        /// none is set), whether sampling of the decoded clip has begun and the playback time of the last sample. Main
        /// thread.
        /// Task 0183: with a positive `wait` the call blocks (the controller's lock held) until the worker has read the
        /// meta or the time has passed; only repeatable test runs ask for that. Main thread.
        [[nodiscard]] HavokPack::ClipProgress progress(
            std::chrono::milliseconds wait = std::chrono::milliseconds(0)) const;

        /// True between a setClip with a name and the next empty one.
        [[nodiscard]] bool active() const;
        /// Task 0445: a person in bed (a sleep clip) or playing a one-shot (combat) clip does not turn its head toward
        /// anyone. Any thread; set by setClip and playOnce.
        [[nodiscard]] bool gazeBlocked() const { return mGazeBlocked.load(std::memory_order_relaxed); }

        /// Task 0454: how many times a clip was asked for (setClip, playOnce, with a name or without). Whoever starts a
        /// clip and wants to end it later checks that no other asked in between. Any thread.
        [[nodiscard]] unsigned generation() const { return mGeneration.load(std::memory_order_relaxed); }

        /// Task 0457 (`[Game] neutral actor talk gestures`): a seated person gestures while it speaks. True while a
        /// chair, stool or table idle is drawing (no transition clip, no counter lean): then playGesture is taken. Any
        /// thread.
        [[nodiscard]] bool canGesture() const;
        /// Task 0457: lays the named standing gesture clip (animations/<sex>/<name>, or the shared folder) over the
        /// seat pose on the UPPER BODY only (HavokPack::SeatGesture), once, with a rise, a hold and a fall. Dropped
        /// while a gesture is still playing. Main thread.
        void playGesture(std::string_view name, bool shared);

        /// True once the active clip is decoded and bound (it is drawing).
        [[nodiscard]] bool drawing() const;

        void run(vsg::Object& target, float time) const override;

        /// Task 0456: the frame's pose controller step, for a layered clip: the number of seconds of the fades (0
        /// before the first frame of the clip is drawn). Developer trace and tests.
        [[nodiscard]] float layerFadeSeconds() const;

        /// Task 0267: how many bones a paired clip has driven and not given back yet (see run()).
        [[nodiscard]] std::size_t drivenBones() const;

    private:
        // Task 0267: a paired clip drives bones no other clip of the actor does (the NIF's top node `NPC` carries the
        // placement of the rider in the horse's frame). Nothing else would ever write them back, so the values the
        // nodes had before such a clip are kept and given back when the clip is replaced or ended. Only paired clips
        // fill this list: every other clip behaves as it did.
        struct DrivenBone
        {
            vsg::ref_ptr<Anim::Transform> mNode;
            vsg::vec3 mTranslation;
            vsg::mat3 mRotation;
            vsg::vec3 mScale;
        };
        void runPose(float time) const;
        void applyLayer(float playback, float total) const; ///< mMutex held
        void traceStep(float time) const; ///< developer trace, mMutex held
        void captureDriven() const;
        void restoreDriven() const;
        mutable std::vector<DrivenBone> mDriven;

        // Task 0449: a change between two chair idles is a transition clip (played once, then the target loops) and
        // a short cross-fade from the pose last drawn (HavokPack::SeatBlend); nothing else fades. All guarded by
        // mMutex; run() allocates nothing once the buffers have grown.
        void bindCurrent() const; ///< targets of mClip by bone name (mMutex held)
        void beginFade(float seconds) const; ///< keeps the pose last drawn as the fade's start (mMutex held)
        std::string mName; ///< the clip last asked for (the logical clip: the target during a transition)
        mutable bool mTrackLast = false; ///< the clip is a chair idle or its transition: keep the pose drawn
        mutable std::vector<vsg::ref_ptr<Anim::Transform>> mLastNodes; ///< the nodes mLast belongs to
        mutable std::vector<HavokPack::Transform> mLast; ///< the pose last drawn
        mutable bool mFadeWanted = false; ///< the clip that binds next fades in from mLast
        mutable float mFadeWantedSeconds = 0.f;
        mutable bool mFading = false;
        mutable bool mFadeNeedStart = false;
        mutable float mFadeStart = 0.f;
        mutable float mFadeLength = 0.f;
        mutable std::vector<vsg::ref_ptr<Anim::Transform>> mFadeNodes;
        mutable std::vector<HavokPack::Transform> mFadeFrom;
        mutable std::vector<int> mFadeIndex; ///< per target: its place in mFadeFrom, or -1
        mutable bool mTraceArm = false; ///< developer trace (OPENEDEN_SEAT_BLEND_TRACE): a fade just began
        mutable float mTraceUntil = -1.f;
        mutable bool mTransition = false; ///< mClip is a transition clip: it plays once, then mNext takes over
        mutable SkyrimIdle::ClipFuture mNextFuture;

        // Task 0457: the seated gesture (all guarded by mMutex; run() allocates nothing once the buffers have grown).
        void bindGesture() const; ///< the gesture clip's tracks to nodes and the seat clip's tracks (mMutex held)
        mutable SkyrimIdle::ClipFuture mGestureFuture;
        mutable bool mGestureWanted = false; ///< a request waits for its decode
        mutable std::shared_ptr<const HavokPack::BoundClip> mGestureClip;
        mutable float mGestureAsked = 0.f;
        mutable float mGestureStart = 0.f;
        mutable bool mGestureStarted = false;
        mutable std::vector<vsg::ref_ptr<Anim::Transform>> mGestureNodes; ///< per gesture track, null when not used
        mutable std::vector<HavokPack::Transform> mGestureRest; ///< the clip's first frame
        mutable std::vector<HavokPack::Transform> mGestureScratch;
        mutable std::vector<int> mGestureSeat; ///< per gesture track: the seat clip's track of the same bone, or -1
        mutable const HavokPack::BoundClip* mGestureSeatFor = nullptr; ///< the seat clip mGestureSeat was made for
        mutable std::atomic<bool> mGestureBusy{ false };
        mutable std::atomic<bool> mCanGesture{ false };

        const VFS::Manager& mVfs;
        std::string mSkeleton;
        std::string mProject; ///< task 0212
        bool mFemale;
        BoneMap mBones;

        mutable std::mutex mMutex;
        mutable UnpausedClock mClock; ///< task 0455
        mutable float mHoldPaused = 0.f; ///< task 0459: the paused time a clip that holds behind the box began with
        bool mActive = false;
        mutable bool mNeedStart = false; ///< the next run records the group time as the clip's start
        mutable float mStart = 0.f;
        mutable SkyrimIdle::ClipFuture mFuture;
        mutable bool mPending = false;
        std::atomic<bool> mGazeBlocked{ false }; ///< task 0445
        std::atomic<unsigned> mGeneration{ 0 }; ///< task 0454
        bool mOnce = false; ///< the clip plays once and holds its end (combat)
        float mRate = 1.f; ///< task 0178: speed multiplier of a one-shot clip
        mutable SkyrimClipMeta::MetaFuture mMetaFuture;
        mutable std::shared_ptr<const HavokPack::ClipMeta> mMeta;
        // Task 0456 (see playOnce): all guarded by mMutex.
        bool mLayered = false;
        mutable bool mLayerInit = false; ///< the first frame of the layered clip has been seen
        mutable bool mLayerCarry = false; ///< fade in from mLayerLast (a layered clip was drawing), not from the idle
        mutable float mLayerFade = 0.f;
        mutable std::vector<vsg::ref_ptr<Anim::Transform>> mLayerLastNodes;
        mutable std::vector<HavokPack::Transform> mLayerLast; ///< the pose last drawn by a layered clip
        mutable std::vector<HavokPack::Transform> mLayerFrom; ///< per target: the pose the clip fades in from (carry)
        mutable std::vector<HavokPack::Transform> mLayerUnder;
        mutable std::vector<std::pair<vsg::ref_ptr<Anim::Transform>, HavokPack::Transform>> mTraceSnap;
        mutable bool mTraceWasActive = false;
        mutable float mTraceWeight = 0.f;
        mutable int mTraceTail = 0;
        mutable bool mSampled = false; ///< a one-shot clip has been sampled at least once
        mutable float mPlaybackTime = 0.f; ///< playback seconds of the last sample of a one-shot clip
        mutable std::shared_ptr<const HavokPack::BoundClip> mClip;
        mutable std::vector<vsg::ref_ptr<Anim::Transform>> mTargets;
        mutable std::vector<HavokPack::Transform> mScratch;
    };
}

#endif
