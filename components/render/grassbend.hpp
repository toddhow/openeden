#ifndef OPENEDEN_RENDER_GRASSBEND_H
#define OPENEDEN_RENDER_GRASSBEND_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace Render::GrassBend
{
    /// Grass collision (task 0399, stage F2 of the Community Shaders parity plan, `[Rendering] grass collision`): the
    /// tufts of the neutral grass bend away from the nearest actors. The CPU twin of `grassBendDisplacement` in
    /// files/shaders/lib/groundcoverbend.slang; change the two together.
    ///
    /// The data: a vec4 buffer (view binding VIEW_ACTORS_BINDING), element 0 = { count, strength, 0, 0 } and
    /// elements 1.. one actor each = { feet x, y, z, radius } in world units. A count of 0 (the default, and what a
    /// stand-in holds) bends nothing.
    inline constexpr std::size_t kMaxActors = 16;
    inline constexpr std::size_t kBufferVec4s = 1 + kMaxActors;

    /// An actor within this distance of the focus is offered to the buffer (ours: the grass fades out well before it).
    inline constexpr float kRange = 1800.f;

    /// How far from an actor's centre a tuft is touched: radius times the scale plus the margin (ours, by frames).
    inline constexpr float kReachScale = 2.f;
    inline constexpr float kReachMargin = 24.f;

    /// A vertex leans out by this share of its own height (times the falloff and the height weight), and is pressed
    /// down by the other.
    inline constexpr float kPushShare = 0.55f;
    inline constexpr float kPressShare = 0.3f;

    /// The base of a tuft stays put: the weight is (height / kHeightFull) squared, 1 from this height up.
    inline constexpr float kHeightFull = 48.f;

    /// An actor whose feet are further than this above or below the tuft's base does not touch it (a floor above).
    inline constexpr float kVerticalReach = 128.f;

    struct Actor
    {
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        float radius = 0.f;
    };

    struct Displacement
    {
        float x = 0.f;
        float y = 0.f;
        float z = 0.f; ///< negative: pressed down
    };

    inline float reachOf(float radius)
    {
        return radius * kReachScale + kReachMargin;
    }

    /// The weight of an actor at horizontal distance `d` from a tuft: 1 at the centre, 0 at the reach, smooth.
    inline float falloff(float d, float reach)
    {
        if (!(reach > 0.f) || !(d < reach))
            return 0.f;
        const float t = 1.f - std::max(d, 0.f) / reach;
        return t * t * (3.f - 2.f * t);
    }

    inline float heightWeight(float height)
    {
        const float t = std::clamp(height / kHeightFull, 0.f, 1.f);
        return t * t;
    }

    /// How far a vertex of a tuft is moved: `base` is the tuft's root in world units, `height` the vertex's height
    /// above it, the actors as the buffer holds them.
    inline Displacement displacement(
        const std::array<float, 3>& base, float height, const Actor* actors, std::size_t count, float strength)
    {
        Displacement out;
        const float weightH = heightWeight(height);
        if (weightH <= 0.f || !(strength > 0.f))
            return out;
        for (std::size_t i = 0; i < count && i < kMaxActors; ++i)
        {
            const Actor& a = actors[i];
            if (std::fabs(a.z - base[2]) > kVerticalReach)
                continue;
            const float dx = base[0] - a.x;
            const float dy = base[1] - a.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            const float w = falloff(d, reachOf(a.radius));
            if (w <= 0.f)
                continue;
            // Straight away from the actor; an actor standing on the root pushes along +x (no direction exists).
            const float inv = d > 1e-4f ? 1.f / d : 0.f;
            const float ux = d > 1e-4f ? dx * inv : 1.f;
            const float uy = d > 1e-4f ? dy * inv : 0.f;
            const float scale = w * weightH * strength * height;
            out.x += ux * kPushShare * scale;
            out.y += uy * kPushShare * scale;
            out.z -= kPressShare * scale;
        }
        return out;
    }

    /// The nearest actors to a focus, a fixed table (no allocation); fills the buffer's elements 1... in order of
    /// distance. Offer every candidate, then read `actors()`.
    class Nearest
    {
    public:
        Nearest(float focusX, float focusY, float focusZ)
            : mFocus{ focusX, focusY, focusZ }
        {
        }

        void offer(const Actor& actor)
        {
            const float dx = actor.x - mFocus[0];
            const float dy = actor.y - mFocus[1];
            const float dz = actor.z - mFocus[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (!std::isfinite(d2) || !(actor.radius > 0.f) || d2 > kRange * kRange)
                return;
            if (mCount == kMaxActors && d2 >= mDistance[mCount - 1])
                return;
            std::size_t at = mCount < kMaxActors ? mCount : kMaxActors - 1;
            while (at > 0 && mDistance[at - 1] > d2)
            {
                mActors[at] = mActors[at - 1];
                mDistance[at] = mDistance[at - 1];
                --at;
            }
            mActors[at] = actor;
            mDistance[at] = d2;
            if (mCount < kMaxActors)
                ++mCount;
        }

        const Actor* actors() const { return mActors.data(); }
        std::size_t count() const { return mCount; }

    private:
        std::array<float, 3> mFocus;
        std::array<Actor, kMaxActors> mActors{};
        std::array<float, kMaxActors> mDistance{};
        std::size_t mCount = 0;
    };
}

#endif
