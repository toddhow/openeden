#include "neutralgaze.hpp"

#include <algorithm>
#include <functional>

namespace MWWorld
{
    void NeutralGaze::toModel(
        double qx, double qy, double qz, double qw, double dx, double dy, double dz, double& mx, double& my, double& mz)
    {
        // v' = v + 2 w (u x v) + 2 u x (u x v) with u = -(qx, qy, qz): the rotation by the conjugate quaternion.
        const double ux = -qx;
        const double uy = -qy;
        const double uz = -qz;
        const double cx = uy * dz - uz * dy;
        const double cy = uz * dx - ux * dz;
        const double cz = ux * dy - uy * dx;
        const double ccx = uy * cz - uz * cy;
        const double ccy = uz * cx - ux * cz;
        const double ccz = ux * cy - uy * cx;
        mx = dx + 2.0 * (qw * cx + ccx);
        my = dy + 2.0 * (qw * cy + ccy);
        mz = dz + 2.0 * (qw * cz + ccz);
    }

    void NeutralGaze::update(std::span<const NeutralGazeActor> actors, double playerX, double playerY, double playerZ,
        std::vector<NeutralGazeResult>& out, const NeutralGazeConversation& conversation, double dt)
    {
        using namespace InertialMotion::Gaze;
        out.clear();
        mNext.clear();

        const void* const playerId = &sPlayerKey;
        const Candidate player{ playerId, static_cast<float>(playerX), static_cast<float>(playerY),
            static_cast<float>(playerZ + kEyeHeight), false };

        // The actors near the player are the pool everyone chooses from.
        mOthers.clear();
        const double range2 = kConsiderRange * kConsiderRange;
        for (const NeutralGazeActor& a : actors)
        {
            const double dx = a.mX - playerX;
            const double dy = a.mY - playerY;
            if (a.mId != nullptr && dx * dx + dy * dy <= range2)
                mOthers.push_back({ a.mId, static_cast<float>(a.mX), static_cast<float>(a.mY),
                    static_cast<float>(a.mZ + kEyeHeight), a.mSpeaking });
        }

        // Task 0458: the bystanders who watch the conversation, and who they follow.
        Watch watch;
        mWatchersNext.clear();
        mWatchCandidates.clear();
        const NeutralGazeActor* partner = nullptr;
        if (conversation.mActive && conversation.mPartnerId != nullptr)
            for (const NeutralGazeActor& a : actors)
                if (a.mId == conversation.mPartnerId)
                    partner = &a;
        if (partner != nullptr)
        {
            // the speaker changes only after the new state has lasted kSwitchDwell (a new conversation starts at once)
            if (!mWatching)
            {
                mWatching = true;
                mSpeakerPartner = conversation.mPartnerSpeaking;
                mSpeakerSince = 0.0;
            }
            if (conversation.mPartnerSpeaking == mSpeakerPartner)
                mSpeakerSince = 0.0;
            else
            {
                mSpeakerSince += dt;
                if (mSpeakerSince >= kSwitchDwell)
                {
                    mSpeakerPartner = conversation.mPartnerSpeaking;
                    mSpeakerSince = 0.0;
                }
            }
            watch.mActive = true;
            watch.mPartnerId = conversation.mPartnerId;
            watch.mPartnerSpeaking = mSpeakerPartner;
            const double watchRange2 = kWatchRange * kWatchRange;
            for (const NeutralGazeActor& a : actors)
            {
                if (a.mId == nullptr || a.mId == conversation.mPartnerId || a.mConversation)
                    continue;
                const double dx = a.mX - playerX;
                const double dy = a.mY - playerY;
                if (dx * dx + dy * dy > range2)
                    continue;
                const double ex = a.mX - partner->mX;
                const double ey = a.mY - partner->mY;
                const double d2 = ex * ex + ey * ey;
                if (d2 > watchRange2)
                    continue;
                const bool held = std::find(mWatchers.begin(), mWatchers.end(), a.mId) != mWatchers.end();
                mWatchCandidates.push_back({ a.mId, std::sqrt(d2) * (held ? kWatcherHold : 1.0) });
            }
            std::sort(
                mWatchCandidates.begin(), mWatchCandidates.end(), [](const WatchCandidate& l, const WatchCandidate& r) {
                    return l.mKey != r.mKey ? l.mKey < r.mKey : std::less<const void*>{}(l.mId, r.mId);
                });
            const std::size_t count = std::min(mWatchCandidates.size(), kMaxWatchers);
            for (std::size_t i = 0; i < count; ++i)
                mWatchersNext.push_back(mWatchCandidates[i].mId);
        }
        else
        {
            mWatching = false;
            mSpeakerPartner = false;
            mSpeakerSince = 0.0;
        }

        auto lastTargetOf = [this](const void* id) -> const void* {
            for (const Held& h : mLast)
                if (h.mActor == id)
                    return h.mTarget;
            return nullptr;
        };

        for (std::size_t i = 0; i < actors.size(); ++i)
        {
            const NeutralGazeActor& a = actors[i];
            if (a.mId == nullptr)
                continue;
            const void* const before = lastTargetOf(a.mId);
            const double px = a.mX - playerX;
            const double py = a.mY - playerY;
            bool has = false;
            Choice choice;
            if (px * px + py * py <= range2)
            {
                // forward = the model's +Y turned into the world
                const double fx = 2.0 * (a.mQx * a.mQy - a.mQw * a.mQz);
                const double fy = 1.0 - 2.0 * (a.mQx * a.mQx + a.mQz * a.mQz);
                const double flat = std::sqrt(fx * fx + fy * fy);
                Self self;
                self.mX = static_cast<float>(a.mX);
                self.mY = static_cast<float>(a.mY);
                self.mZ = static_cast<float>(a.mZ + kEyeHeight);
                if (flat > 1e-6)
                {
                    self.mForwardX = static_cast<float>(fx / flat);
                    self.mForwardY = static_cast<float>(fy / flat);
                }
                self.mSpeaking = a.mSpeaking;
                self.mConversation = a.mConversation;
                self.mWatcher = std::find(mWatchersNext.begin(), mWatchersNext.end(), a.mId) != mWatchersNext.end();
                // the pool holds the actor itself too: it must not look at itself
                mOthersWithoutSelf.clear();
                for (const Candidate& c : mOthers)
                    if (c.mId != a.mId)
                        mOthersWithoutSelf.push_back(c);
                choice = chooseTarget(self, mOthersWithoutSelf, player, before, Selection{}, watch);
                has = choice.mHas;
            }
            if (has)
            {
                double mx = 0.0;
                double my = 0.0;
                double mz = 0.0;
                toModel(a.mQx, a.mQy, a.mQz, a.mQw, choice.mX - a.mX, choice.mY - a.mY, choice.mZ - (a.mZ + kEyeHeight),
                    mx, my, mz);
                const Angles angles
                    = anglesToward(static_cast<float>(mx), static_cast<float>(my), static_cast<float>(mz));
                out.push_back({ i, true, angles.mYaw, angles.mPitch });
                mNext.push_back({ a.mId, choice.mId });
            }
            else if (before != nullptr)
                out.push_back({ i, false, 0.f, 0.f });
        }
        mLast.swap(mNext);
        mWatchers.swap(mWatchersNext);
    }
}
