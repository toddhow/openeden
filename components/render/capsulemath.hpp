#ifndef OPENEDEN_RENDER_CAPSULEMATH_H
#define OPENEDEN_RENDER_CAPSULEMATH_H

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>

namespace Render::Capsule
{
    /*
     * Capsule shadows (task 0400, stage C6 of the Community Shaders parity plan; the idea is the public one: soft
     * ambient occlusion from a few capsules that stand in for a character's body). The pure maths and the packing of
     * the GPU buffer; the CPU twin of files/shaders/post/capsule.slang, whose constants a test reads back: change them
     * together.
     *
     * A person is six capsules (the torso, the head as a sphere, two legs of two capsules each) built from the world
     * positions of nine bones. A surface point is occluded by a capsule by the cosine-weighted solid angle of a sphere
     * of radius `softness * radius` placed at the closest point of the capsule's axis (an inverse-square falloff that
     * is clamped to 1 at contact), faded to zero between 2.5 and 4 of those radii. The result is for the AMBIENT light
     * (what a sky overhead would give): the pass darkens the picture by it, scaled by a strength.
     */
    constexpr int maxActors = 16;
    constexpr int capsulesPerActor = 6;
    // One header (xyz the centre, w the bound radius), then per capsule: a (xyz, w radius) and b (xyz).
    constexpr int vectorsPerActor = 1 + 2 * capsulesPerActor;
    // Actors farther than this from the eye are left out (a few pixels of occlusion at most): game units.
    constexpr float maxActorDistance = 3000.f;
    // The sphere of occlusion is this many radii wide; it fades out between these two multiples of it.
    constexpr float softness = 1.5f;
    constexpr float fadeStartInReach = 2.5f;
    constexpr float fadeEndInReach = 4.f;
    constexpr float reachInRadii = softness * fadeEndInReach;
    // What counts as a person: the head's height above the feet's middle, game units (a Morrowind or Skyrim human is
    // about 128).
    constexpr float minHeight = 24.f;
    constexpr float maxHeight = 400.f;
    // Radii as fractions of that height.
    constexpr float torsoRadius = 0.12f;
    constexpr float headRadius = 0.075f;
    constexpr float thighRadius = 0.065f;
    constexpr float shinRadius = 0.05f;
    constexpr float footRadius = 0.055f;
    // The torso capsule reaches this fraction of its length past the chest bone toward the neck.
    constexpr float torsoExtension = 0.3f;
    // A pixel inside this many radii of the torso or head capsule's axis, or inside the leg capsules, is on the actor's
    // own body (clothes and armour are thicker than the capsules): that actor does not shade it.
    constexpr float ownBodyTorsoScale = 1.3f;
    constexpr float ownBodyLegScale = 1.0f;

    struct Segment
    {
        vsg::vec3 mA{};
        vsg::vec3 mB{};
        float mRadius = 0.f;
    };

    /// World (or eye-relative) positions of the bones a person's capsules come from.
    struct Pose
    {
        vsg::vec3 head{};
        vsg::vec3 chest{};
        vsg::vec3 pelvis{};
        std::array<vsg::vec3, 2> thigh{};
        std::array<vsg::vec3, 2> calf{};
        std::array<vsg::vec3, 2> foot{};
    };

    struct Actor
    {
        std::array<Segment, capsulesPerActor> mSegments{};
        vsg::vec3 mCentre{};
        float mBoundRadius = 0.f; // everything the actor can occlude lies inside this sphere around mCentre
        float mHeight = 0.f;

        /// The actor turned by a rotation (row-major 3 x 3, applied to column vectors): into view space.
        Actor transformed(const std::array<float, 9>& m) const
        {
            auto turn = [&m](const vsg::vec3& v) {
                return vsg::vec3(m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
                    m[6] * v.x + m[7] * v.y + m[8] * v.z);
            };
            Actor out = *this;
            for (Segment& segment : out.mSegments)
            {
                segment.mA = turn(segment.mA);
                segment.mB = turn(segment.mB);
            }
            out.mCentre = turn(mCentre);
            return out;
        }
    };

    inline bool useCapsuleShadows(bool wanted, bool hasGbuffer)
    {
        return wanted && hasGbuffer;
    }

    inline bool finite(const vsg::vec3& v)
    {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    /// The six capsules of a person; nothing when a position is not finite or the figure is not the size or the way
    /// up of a person (+Z up).
    inline std::optional<Actor> build(const Pose& pose)
    {
        for (const vsg::vec3& v : { pose.head, pose.chest, pose.pelvis, pose.thigh[0], pose.thigh[1], pose.calf[0],
                 pose.calf[1], pose.foot[0], pose.foot[1] })
            if (!finite(v))
                return std::nullopt;
        const vsg::vec3 feet = (pose.foot[0] + pose.foot[1]) * 0.5f;
        const vsg::vec3 up = pose.head - feet;
        const float height = vsg::length(up);
        if (!(height >= minHeight) || !(height <= maxHeight) || !(up.z > 0.5f * height))
            return std::nullopt;

        Actor actor;
        actor.mHeight = height;
        const vsg::vec3 torsoTop = pose.chest + (pose.chest - pose.pelvis) * torsoExtension;
        actor.mSegments[0] = { pose.pelvis, torsoTop, torsoRadius * height };
        actor.mSegments[1] = { pose.head, pose.head, headRadius * height };
        for (int side = 0; side < 2; ++side)
        {
            const std::size_t s = static_cast<std::size_t>(side);
            actor.mSegments[2 + 2 * s] = { pose.thigh[s], pose.calf[s], thighRadius * height };
            actor.mSegments[3 + 2 * s] = { pose.calf[s], pose.foot[s], footRadius * height };
        }
        // The shin has its own fraction in the maths below only through the lower leg's average; the constants stay
        // listed for the tuning: the calf-to-foot capsule uses footRadius, the thigh capsule thighRadius.
        (void)shinRadius;

        vsg::vec3 centre(0.f, 0.f, 0.f);
        for (const Segment& segment : actor.mSegments)
            centre = centre + (segment.mA + segment.mB) * 0.5f;
        actor.mCentre = centre * (1.f / static_cast<float>(capsulesPerActor));
        float bound = 0.f;
        for (const Segment& segment : actor.mSegments)
            for (const vsg::vec3& end : { segment.mA, segment.mB })
                bound = std::max(bound, vsg::length(end - actor.mCentre) + segment.mRadius * reachInRadii);
        actor.mBoundRadius = bound;
        return actor;
    }

    inline float smoothStep01(float a, float b, float x)
    {
        if (!(b > a))
            return x >= b ? 1.f : 0.f;
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    /// How much one capsule occludes the ambient light of the point `p` whose unit normal is `n`: 0 to 1.
    inline float segmentOcclusion(const vsg::vec3& p, const vsg::vec3& n, const Segment& segment)
    {
        const vsg::vec3 ab = segment.mB - segment.mA;
        const float lengthSquared = vsg::dot(ab, ab);
        float t = 0.f;
        if (lengthSquared > 1e-12f)
            t = std::clamp(vsg::dot(p - segment.mA, ab) / lengthSquared, 0.f, 1.f);
        const vsg::vec3 toAxis = segment.mA + ab * t - p;
        const float distance = vsg::length(toAxis);
        if (!(distance > 1e-4f))
            return 0.f;
        const float facing = std::clamp(vsg::dot(n, toAxis) / distance, 0.f, 1.f);
        const float reach = segment.mRadius * softness;
        const float ratio = reach / distance;
        const float occlusion = std::min(ratio * ratio, 1.f) * facing;
        const float fade = 1.f - smoothStep01(fadeStartInReach * reach, fadeEndInReach * reach, distance);
        return occlusion * fade;
    }

    /// Two occlusions together: what is left open by both is open.
    inline float combine(float a, float b)
    {
        return 1.f - (1.f - a) * (1.f - b);
    }

    /// The distance from `p` to the capsule's axis.
    inline float axisDistance(const vsg::vec3& p, const Segment& segment)
    {
        const vsg::vec3 ab = segment.mB - segment.mA;
        const float lengthSquared = vsg::dot(ab, ab);
        float t = 0.f;
        if (lengthSquared > 1e-12f)
            t = std::clamp(vsg::dot(p - segment.mA, ab) / lengthSquared, 0.f, 1.f);
        return vsg::length(segment.mA + ab * t - p);
    }

    /// True when `p` lies on the actor's own body: inside a capsule, the torso and the head with a margin.
    inline bool onOwnBody(const vsg::vec3& p, const Actor& actor)
    {
        for (int i = 0; i < capsulesPerActor; ++i)
        {
            const Segment& segment = actor.mSegments[static_cast<std::size_t>(i)];
            const float scale = i < 2 ? ownBodyTorsoScale : ownBodyLegScale;
            if (axisDistance(p, segment) < segment.mRadius * scale)
                return true;
        }
        return false;
    }

    inline float actorOcclusion(const vsg::vec3& p, const vsg::vec3& n, const Actor& actor)
    {
        if (vsg::length(p - actor.mCentre) > actor.mBoundRadius || onOwnBody(p, actor))
            return 0.f;
        float occlusion = 0.f;
        for (const Segment& segment : actor.mSegments)
            occlusion = combine(occlusion, segmentOcclusion(p, n, segment));
        return occlusion;
    }

    /// Writes an actor into `vectorsPerActor` vectors of the GPU buffer.
    inline void pack(const Actor& actor, vsg::vec4* out)
    {
        out[0] = vsg::vec4(actor.mCentre.x, actor.mCentre.y, actor.mCentre.z, actor.mBoundRadius);
        for (int i = 0; i < capsulesPerActor; ++i)
        {
            const Segment& s = actor.mSegments[static_cast<std::size_t>(i)];
            out[1 + 2 * i] = vsg::vec4(s.mA.x, s.mA.y, s.mA.z, s.mRadius);
            out[2 + 2 * i] = vsg::vec4(s.mB.x, s.mB.y, s.mB.z, 0.f);
        }
    }

    /// The nearest `maxActors` poses, nearest first, in a fixed array: no allocation, the same set whatever the order
    /// the poses are offered in (ties keep the earlier offer).
    class PoseList
    {
    public:
        int size() const { return mCount; }
        const Pose& pose(int i) const { return mPoses[static_cast<std::size_t>(i)]; }
        float distanceSquared(int i) const { return mDistances[static_cast<std::size_t>(i)]; }
        void clear() { mCount = 0; }
        /// The distance squared a new pose must beat to be kept (infinite while there is room).
        float limit() const
        {
            return mCount < maxActors ? std::numeric_limits<float>::infinity()
                                      : mDistances[static_cast<std::size_t>(maxActors - 1)];
        }

        void consider(const Pose& pose, float distanceSquared)
        {
            if (!(distanceSquared < limit()))
                return;
            int at = mCount < maxActors ? mCount : maxActors - 1;
            while (at > 0 && mDistances[static_cast<std::size_t>(at - 1)] > distanceSquared)
            {
                mPoses[static_cast<std::size_t>(at)] = mPoses[static_cast<std::size_t>(at - 1)];
                mDistances[static_cast<std::size_t>(at)] = mDistances[static_cast<std::size_t>(at - 1)];
                --at;
            }
            mPoses[static_cast<std::size_t>(at)] = pose;
            mDistances[static_cast<std::size_t>(at)] = distanceSquared;
            if (mCount < maxActors)
                ++mCount;
        }

    private:
        std::array<Pose, maxActors> mPoses{};
        std::array<float, maxActors> mDistances{};
        int mCount = 0;
    };
}

#endif
