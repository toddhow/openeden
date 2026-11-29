#ifndef OPENMW_MWWORLD_NEUTRALGAZE_H
#define OPENMW_MWWORLD_NEUTRALGAZE_H

// Task 0445 (`[Game] neutral actor look at`): decides, once a frame, which drawn Skyrim person looks at whom, and turns
// the answer into the yaw and pitch the render side wants (radians in the actor's own model space, +Y forward). Pure:
// plain numbers in, plain numbers out, no Ptr, no clock, no random numbers. World::doPhysics gathers the actors and
// hands the results to MWRender::Scene::setNeutralActorGaze.
//
// An actor is considered only within kConsiderRange of the player (an actor farther away has no one to look at
// unless it was looking at someone last frame: then it is told to stop). Eye points are the feet plus kEyeHeight for
// everyone (the head height of a standing person, units; seated people look a little lower, which a head turn of a
// few degrees does not show).

#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include <components/inertialmotion/gaze.hpp>

namespace MWWorld
{
    struct NeutralGazeActor
    {
        const void* mId = nullptr;
        double mX = 0.0; ///< feet
        double mY = 0.0;
        double mZ = 0.0;
        double mQx = 0.0; ///< the rotation of the object (model space to world), a unit quaternion
        double mQy = 0.0;
        double mQz = 0.0;
        double mQw = 1.0;
        bool mSpeaking = false; ///< it has a scene line playing
        bool mConversation = false; ///< it is the player's conversation partner (task 0455): looks at the player
    };

    struct NeutralGazeResult
    {
        std::size_t mIndex = 0; ///< index into the actors the call was given
        bool mHas = false; ///< false: stop looking
        float mYaw = 0.f;
        float mPitch = 0.f;
    };

    /// Task 0458: the player's open conversation. `mPartnerId` is the id of the partner among the actors.
    struct NeutralGazeConversation
    {
        bool mActive = false;
        const void* mPartnerId = nullptr;
        bool mPartnerSpeaking = false; ///< a line of the partner plays (or waits to play)
    };

    class NeutralGaze
    {
    public:
        /// At most this many bystanders watch a conversation (the nearest to the partner, held ones first).
        static constexpr std::size_t kMaxWatchers = 3;
        /// A bystander watches only when it stands within this distance of the partner.
        static constexpr double kWatchRange = 800.0;
        /// The speaker a watcher follows changes only after the new state has lasted this long (seconds).
        static constexpr double kSwitchDwell = 0.4;
        /// A watcher that watched last frame counts as this much nearer (a share of the distance): no swapping.
        static constexpr double kWatcherHold = 0.85;

        static constexpr double kEyeHeight = 118.0;
        static constexpr double kConsiderRange = 1500.0;

        /// Results are appended to `out` (cleared first): one for each actor that looks at someone, and one with
        /// mHas false for each that looked at someone last frame and does not now. Allocates only while its vectors
        /// grow.
        void update(std::span<const NeutralGazeActor> actors, double playerX, double playerY, double playerZ,
            std::vector<NeutralGazeResult>& out, const NeutralGazeConversation& conversation = {}, double dt = 0.0);

        /// Forgets everything (a load, a new game).
        void clear()
        {
            mLast.clear();
            mNext.clear();
            mWatchers.clear();
            mWatching = false;
            mSpeakerPartner = false;
            mSpeakerSince = 0.0;
        }

        /// The vector `world` (dx, dy, dz) turned into the model space of an object whose rotation is the quaternion
        /// (x, y, z, w): the rotation by the conjugate.
        static void toModel(double qx, double qy, double qz, double qw, double dx, double dy, double dz, double& mx,
            double& my, double& mz);

    private:
        struct Held
        {
            const void* mActor;
            const void* mTarget;
        };
        std::vector<InertialMotion::Gaze::Candidate> mOthers;
        std::vector<InertialMotion::Gaze::Candidate> mOthersWithoutSelf;
        std::vector<Held> mLast;
        std::vector<Held> mNext;
        struct WatchCandidate
        {
            const void* mId;
            double mKey;
        };
        std::vector<WatchCandidate> mWatchCandidates;
        std::vector<const void*> mWatchers; ///< who watched last frame
        std::vector<const void*> mWatchersNext;
        bool mWatching = false; ///< a conversation was watched last frame
        bool mSpeakerPartner = false; ///< the speaker the watchers follow now (true: the partner)
        double mSpeakerSince = 0.0; ///< how long the raw state has differed from mSpeakerPartner
        static inline const int sPlayerKey = 0;
    };
}

#endif
