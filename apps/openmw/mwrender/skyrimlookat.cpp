#include "skyrimlookat.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <components/debug/debuglog.hpp>

#include "skyrimpose.hpp"
#include "skyrimturn.hpp"

namespace MWRender::SkyrimLookAt
{
    namespace
    {
        // The longest step of one run: a stalled frame does not make the head jump.
        constexpr float kMaxStep = 0.1f;

        struct M3
        {
            float m[3][3]; // [row][column], the usual rotation matrix
        };

        M3 fromTransform(const vsg::mat3& r)
        {
            M3 out;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    out.m[i][j] = r(j, i); // the stored matrix is the transpose of the usual rotation matrix
            return out;
        }

        void toTransform(const M3& in, vsg::mat3& r)
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    r(j, i) = in.m[i][j];
        }

        M3 mul(const M3& a, const M3& b)
        {
            M3 out;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    out.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
            return out;
        }

        M3 transpose(const M3& a)
        {
            M3 out;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    out.m[i][j] = a.m[j][i];
            return out;
        }

        // yaw about +Z, then the pitch about +X is applied first: G = Rz(yaw) * Rx(pitch), so the head looks up and
        // then turns (the person's own up stays up).
        M3 turn(float yaw, float pitch)
        {
            const float cy = std::cos(yaw);
            const float sy = std::sin(yaw);
            const float cp = std::cos(pitch);
            const float sp = std::sin(pitch);
            const M3 rz{ { { cy, -sy, 0.f }, { sy, cy, 0.f }, { 0.f, 0.f, 1.f } } };
            const M3 rx{ { { 1.f, 0.f, 0.f }, { 0.f, cp, -sp }, { 0.f, sp, cp } } };
            return mul(rz, rx);
        }

        bool sameRotation(const vsg::mat3& a, const vsg::mat3& b)
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    if (a(i, j) != b(i, j))
                        return false;
            return true;
        }
    }

    Controller::Controller(std::array<Anim::BonePath, kSlots> paths, const SkyrimPose::Controller* pose)
        : mPose(pose)
    {
        hints.autoPlay = true;
        for (std::size_t i = 0; i < kSlots; ++i)
            mBones[i].mPath = std::move(paths[i]);
    }

    std::size_t Controller::boundBones() const
    {
        std::size_t n = 0;
        for (const BoneState& bone : mBones)
            if (!bone.mPath.empty() && bone.mPath.back())
                ++n;
        return n;
    }

    void Controller::setTarget(float yaw, float pitch)
    {
        mYaw.store(yaw, std::memory_order_relaxed);
        mPitch.store(pitch, std::memory_order_relaxed);
        mHas.store(true, std::memory_order_relaxed);
    }

    void Controller::clearTarget()
    {
        mHas.store(false, std::memory_order_relaxed);
    }

    void Controller::run(vsg::Object&, float time) const
    {
        // Task 0455: the group time stands still in front of an open conversation box, and the smoothing then never
        // moved. The step is the shared clock's (the first call gives 0).
        const float dt = std::clamp(mClock.advance(time, wallSeconds()), 0.f, kMaxStep);
        const float now = mClock.now();

        // Developer aid: OPENEDEN_LOOKAT_FORCE_YAW=<degrees> makes every person look that far to the left (negative:
        // right) at once, to check the bones' axes in a frame.
        static const float forcedYaw = []() {
            const char* text = std::getenv("OPENEDEN_LOOKAT_FORCE_YAW");
            return text != nullptr ? static_cast<float>(std::atof(text)) * InertialMotion::Gaze::kDegrees : 1000.f;
        }();
        const bool forced = forcedYaw < 999.f;
        const bool has
            = forced || (mHas.load(std::memory_order_relaxed) && (mPose == nullptr || !mPose->gazeBlocked()));
        // Developer aid: OPENEDEN_TURN_LOOKAT_OFF aims by the final heading again (the behaviour of task 0454), for A/B
        // runs.
        static const bool offsetOff = std::getenv("OPENEDEN_TURN_LOOKAT_OFF") != nullptr;
        const float turnOffset = mTurn != nullptr && !offsetOff ? mTurn->lookYawOffset() : 0.f; // task 0456
        mLast = mTracker.update(has, forced ? forcedYaw : mYaw.load(std::memory_order_relaxed) + turnOffset,
            forced ? 0.f : mPitch.load(std::memory_order_relaxed), dt);
        const bool turned = mTracker.turned();
        static const bool turnTrace = std::getenv("OPENEDEN_TURN_TRACE") != nullptr;
        if (turnTrace && mTurn != nullptr && mTurn->lookYawOffset() != 0.f)
            Log(Debug::Info) << "LOOKTURN t " << time << " target " << mYaw.load(std::memory_order_relaxed)
                             << " offset " << mTurn->lookYawOffset() << " has " << has << " head " << mLast.mHeadYaw
                             << " total " << (mLast.mHeadYaw + mLast.mNeckYaw + mLast.mSpineYaw);

        if (turned && !mTraceName.empty() && now - mTraceAt >= 1.f)
        {
            static const bool trace = std::getenv("OPENEDEN_LOOKAT_TRACE") != nullptr;
            if (trace)
                Log(Debug::Info) << "LOOKAT " << mTraceName << " head yaw "
                                 << mLast.mHeadYaw / InertialMotion::Gaze::kDegrees << " pitch "
                                 << mLast.mHeadPitch / InertialMotion::Gaze::kDegrees << " target "
                                 << (mHas.load() ? "yes" : "no");
            mTraceAt = now;
        }
        const float yaws[kSlots] = { mLast.mSpineYaw, mLast.mNeckYaw, mLast.mHeadYaw };
        const float pitches[kSlots] = { mLast.mSpinePitch, mLast.mNeckPitch, mLast.mHeadPitch };

        // Hierarchy order: a bone's parent chain already holds the turn of the bones above it.
        for (std::size_t i = 0; i < kSlots; ++i)
        {
            BoneState& bone = mBones[i];
            if (bone.mPath.empty() || !bone.mPath.back())
                continue;
            Anim::Transform& node = *bone.mPath.back();
            // If the node still holds what this controller wrote, nothing rewrote it this frame (no clip, or a clip
            // that does not drive it): the base is the one kept.
            vsg::mat3 base = node.rotation;
            if (bone.mWrote && sameRotation(node.rotation, bone.mOut))
                base = bone.mBase;
            if (!turned)
            {
                if (bone.mWrote)
                    node.rotation = base; // give the bone back (a clip that rewrites it later overwrites it anyway)
                bone.mWrote = false;
                continue;
            }
            // P: the model rotation of the parent chain (the root's own turn included).
            M3 parent{ { { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } } };
            for (std::size_t k = 0; k + 1 < bone.mPath.size(); ++k)
                if (bone.mPath[k])
                    parent = mul(parent, fromTransform(bone.mPath[k]->rotation));
            const M3 local = fromTransform(base);
            const M3 turned3 = mul(transpose(parent), mul(turn(yaws[i], pitches[i]), mul(parent, local)));
            toTransform(turned3, node.rotation);
            bone.mBase = base;
            bone.mOut = node.rotation;
            bone.mWrote = true;
        }
    }
}
