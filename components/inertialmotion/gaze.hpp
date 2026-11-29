#pragma once

#ifndef OPENMW_COMPONENTS_INERTIALMOTION_GAZE_H
#define OPENMW_COMPONENTS_INERTIALMOTION_GAZE_H

// Task 0445: a standing or seated person turns the head, and the neck and spine a little, toward whoever speaks or
// stands close. Two pure pieces, no engine type, no allocation, no clock:
//
//  * chooseTarget: who to look at (the speaker of a playing line, the other party of a conversation, the player when
//    he is near and in front, or nobody), with a little hysteresis so the choice does not flicker at the edge;
//  * Tracker: turns the angle to the target into smoothed angles for the spine, the neck and the head (a critically
//    damped spring per axis, InertialMotion::LeanSmoother, with a speed cap), limited so nothing turns past a human
//    head's range.
//
// Conventions: model space of the actor, +Y forward, +X right, +Z up. A positive yaw turns toward the left (counter
// clockwise seen from above, a rotation about +Z), a positive pitch looks up (a rotation about +X). Every constant
// below is OURS (the game's graph has no such numbers in its data), chosen by eye on the Bannered Mare.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <span>

#include "leansmoother.hpp"

namespace InertialMotion::Gaze
{
    inline constexpr float kPi = 3.14159265358979f;
    inline constexpr float kDegrees = kPi / 180.f;

    /// Tuning of the angles; the shares of each axis add up to 1, so the head, neck and spine together turn the full
    /// (clamped) angle and the head alone `headShare` of it.
    struct Limits
    {
        /// The whole turn, in radians: head 60 + neck 25 + spine 15 degrees at yaw 100. Beyond it the person looks as
        /// far as it can (a target behind is not chosen in the first place, see Selection::mViewHalfAngle).
        float mMaxYaw = 100.f * kDegrees;
        float mMaxPitchUp = 35.f * kDegrees;
        float mMaxPitchDown = 30.f * kDegrees;
        float mYawSpine = 0.15f;
        float mYawNeck = 0.25f;
        float mYawHead = 0.60f;
        float mPitchSpine = 0.10f;
        float mPitchNeck = 0.30f;
        float mPitchHead = 0.60f;
    };

    /// The turn of each bone, radians, in the actor's model space (yaw about +Z, pitch about +X).
    struct BoneAngles
    {
        float mSpineYaw = 0.f;
        float mNeckYaw = 0.f;
        float mHeadYaw = 0.f;
        float mSpinePitch = 0.f;
        float mNeckPitch = 0.f;
        float mHeadPitch = 0.f;
    };

    /// The yaw and pitch (radians) of a direction in model space; (0, 0) for a zero or non-finite vector.
    struct Angles
    {
        float mYaw = 0.f;
        float mPitch = 0.f;
    };

    inline Angles anglesToward(float dx, float dy, float dz) noexcept
    {
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
            return {};
        const float flat = std::sqrt(dx * dx + dy * dy);
        if (flat < 1e-4f && std::abs(dz) < 1e-4f)
            return {};
        // yaw: 0 straight ahead (+Y), positive to the left (-X): atan2(-x, y)
        const float yaw = flat < 1e-4f ? 0.f : std::atan2(-dx, dy);
        return { yaw, std::atan2(dz, std::max(flat, 1e-4f)) };
    }

    /// Smooths the angles toward a target and spreads them over the three bones.
    class Tracker
    {
    public:
        /// Advances by dt seconds. With `hasTarget` false the person eases back to looking straight ahead. A non
        /// positive or non finite dt only returns the current angles.
        BoneAngles update(bool hasTarget, float targetYaw, float targetPitch, float dt, const Limits& limits = {},
            const LeanSmootherParameters& smoothing = defaultSmoothing()) noexcept
        {
            float yaw = 0.f;
            float pitch = 0.f;
            if (hasTarget && std::isfinite(targetYaw) && std::isfinite(targetPitch))
            {
                yaw = std::clamp(targetYaw, -limits.mMaxYaw, limits.mMaxYaw);
                pitch = std::clamp(targetPitch, -limits.mMaxPitchDown, limits.mMaxPitchUp);
            }
            mYaw.update(yaw, dt, smoothing);
            mPitch.update(pitch, dt, smoothing);
            return anglesFor(mYaw.getValue(), mPitch.getValue(), limits);
        }

        [[nodiscard]] BoneAngles current(const Limits& limits = {}) const noexcept
        {
            return anglesFor(mYaw.getValue(), mPitch.getValue(), limits);
        }

        /// True while any angle is farther than a small epsilon from straight ahead.
        [[nodiscard]] bool turned() const noexcept
        {
            return std::abs(mYaw.getValue()) > kRestEpsilon || std::abs(mPitch.getValue()) > kRestEpsilon;
        }

        static constexpr float kRestEpsilon = 5e-4f; ///< about 0.03 degrees

        /// 0.25 s closes about 60 percent of a gap, and the cap of 3 radians a second (170 degrees a second) keeps a
        /// sudden new target from snapping: the head needs about 0.35 s for 60 degrees.
        static LeanSmootherParameters defaultSmoothing() noexcept { return { 0.25f, 3.f }; }

    private:
        static BoneAngles anglesFor(float yaw, float pitch, const Limits& limits) noexcept
        {
            BoneAngles out;
            out.mSpineYaw = yaw * limits.mYawSpine;
            out.mNeckYaw = yaw * limits.mYawNeck;
            out.mHeadYaw = yaw * limits.mYawHead;
            out.mSpinePitch = pitch * limits.mPitchSpine;
            out.mNeckPitch = pitch * limits.mPitchNeck;
            out.mHeadPitch = pitch * limits.mPitchHead;
            return out;
        }

        LeanSmoother mYaw;
        LeanSmoother mPitch;
    };

    // ---- who to look at ---------------------------------------------------------------------------------------------

    /// Someone who can be looked at: an identity (compared, never dereferenced), where their eyes are, and whether
    /// they are speaking a line now.
    struct Candidate
    {
        const void* mId = nullptr;
        float mX = 0.f;
        float mY = 0.f;
        float mZ = 0.f;
        bool mSpeaking = false;
    };

    /// The one looking: eye point and the unit forward direction on the ground (x, y).
    struct Self
    {
        float mX = 0.f;
        float mY = 0.f;
        float mZ = 0.f;
        float mForwardX = 0.f;
        float mForwardY = 1.f;
        bool mSpeaking = false;
        /// Task 0455: it is the player's conversation partner (the box is open): it looks at the player whatever the
        /// distance and the angle (it was spoken to, so it turns to the one who speaks).
        bool mConversation = false;
        /// Task 0458: it is one of the few bystanders chosen to watch the player's conversation (see Watch).
        bool mWatcher = false;
    };

    /// Task 0458: the state of the player's open conversation, for the bystanders who watch it. A watcher looks at
    /// whoever is talking: the partner while a line of the partner plays, the player otherwise.
    struct Watch
    {
        bool mActive = false;
        const void* mPartnerId = nullptr;
        bool mPartnerSpeaking = false;
    };

    struct Selection
    {
        float mPlayerRange = 300.f; ///< the player is looked at inside this distance (units, about 4 m)
        float mSpeakerRange = 1200.f; ///< a speaker is looked at inside this distance
        float mPartnerRange = 500.f; ///< a speaking person looks at someone (not speaking) inside this distance
        float mViewHalfAngle = 100.f * kDegrees; ///< only what lies within this angle of the front is looked at
        float mHoldAngle = 12.f * kDegrees; ///< extra angle and 15 percent extra distance a current target keeps
        float mHoldDistanceScale = 1.15f;
        float mWatchRange = 800.f; ///< a watcher looks at the current speaker of a conversation inside this distance
    };

    struct Choice
    {
        bool mHas = false;
        const void* mId = nullptr;
        float mX = 0.f;
        float mY = 0.f;
        float mZ = 0.f;
    };

    namespace detail
    {
        /// The angle (radians, 0..pi) between the actor's forward direction and the direction to (dx, dy).
        inline float angleFromFront(const Self& self, float dx, float dy) noexcept
        {
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-4f)
                return 0.f; // on top of each other: straight ahead
            const float dot = (dx * self.mForwardX + dy * self.mForwardY) / len;
            return std::acos(std::clamp(dot, -1.f, 1.f));
        }
    }

    /// Picks the target. `others` are the other actors (their `mSpeaking`), `player` the player. `currentId` is what
    /// was chosen last time (null for nothing): it is kept a little beyond the limits.
    ///
    /// 0. The player's conversation partner looks at the player (task 0455).
    /// 1. Not speaking: the nearest speaking other within mSpeakerRange and the view angle.
    /// 2. Speaking: the nearest listener (an actor that is not speaking, or the player) within mPartnerRange.
    /// 3. Otherwise the player, within mPlayerRange and the view angle.
    /// Ties go to the smaller pointer value of the id: no clock, no random numbers, no unordered iteration.
    inline Choice chooseTarget(const Self& self, std::span<const Candidate> others, const Candidate& player,
        const void* currentId, const Selection& rules = {}, const Watch& watch = {}) noexcept
    {
        struct Best
        {
            bool mFound = false;
            float mDistance = 0.f;
            const Candidate* mCandidate = nullptr;
        };

        auto reachable = [&](const Candidate& c, float range) {
            const float dx = c.mX - self.mX;
            const float dy = c.mY - self.mY;
            const float dz = c.mZ - self.mZ;
            const bool held = currentId != nullptr && c.mId == currentId;
            const float limit = held ? range * rules.mHoldDistanceScale : range;
            const float angle = held ? rules.mViewHalfAngle + rules.mHoldAngle : rules.mViewHalfAngle;
            const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!(distance <= limit))
                return -1.f;
            if (detail::angleFromFront(self, dx, dy) > angle)
                return -1.f;
            return distance;
        };

        auto consider = [&](Best& best, const Candidate& c, float range) {
            const float distance = reachable(c, range);
            if (distance < 0.f)
                return;
            if (!best.mFound || distance < best.mDistance
                || (distance == best.mDistance && std::less<const void*>{}(c.mId, best.mCandidate->mId)))
            {
                best.mFound = true;
                best.mDistance = distance;
                best.mCandidate = &c;
            }
        };

        if (self.mConversation && player.mId != nullptr)
            return { true, player.mId, player.mX, player.mY, player.mZ };

        // 0b. A watcher of the player's conversation looks at whoever talks (task 0458).
        if (self.mWatcher && watch.mActive)
        {
            const Candidate* speaker = nullptr;
            if (watch.mPartnerSpeaking)
            {
                for (const Candidate& other : others)
                    if (other.mId != nullptr && other.mId == watch.mPartnerId)
                        speaker = &other;
            }
            else if (player.mId != nullptr)
                speaker = &player;
            if (speaker != nullptr && reachable(*speaker, rules.mWatchRange) >= 0.f)
                return { true, speaker->mId, speaker->mX, speaker->mY, speaker->mZ };
        }

        Best best;
        if (!self.mSpeaking)
        {
            for (const Candidate& other : others)
                if (other.mSpeaking && other.mId != nullptr)
                    consider(best, other, rules.mSpeakerRange);
        }
        else
        {
            for (const Candidate& other : others)
                if (!other.mSpeaking && other.mId != nullptr)
                    consider(best, other, rules.mPartnerRange);
            consider(best, player, rules.mPartnerRange);
        }
        if (!best.mFound)
            consider(best, player, rules.mPlayerRange);
        if (!best.mFound)
            return {};
        return { true, best.mCandidate->mId, best.mCandidate->mX, best.mCandidate->mY, best.mCandidate->mZ };
    }
}

#endif
