#ifndef OPENEDEN_RENDER_DYNAMICCUBEMAP_H
#define OPENEDEN_RENDER_DYNAMICCUBEMAP_H

// OpenEden (task 0401, stage E2 of the Community Shaders parity plan; ideas only): the dynamic cubemap. A reflection
// probe (reflectionmath.hpp: an octahedral map, the whole sphere of directions unfolded into one square) that is
// captured at the camera while the game runs, instead of being baked or made of the sky colours alone. Each texel is
// one ray from the camera through a `Gi::RayWorld` (the game's Jolt world: terrain height field, statics, doors): a ray
// that finds a surface reads that surface lit by the scene's sun (with one shadow ray) and ambient light and faded into
// the horizon colour by distance; a ray that escapes reads the sky (outdoors) or the ambient light (indoors). The
// physics world carries no textures, so every surface has one reflectance (the baker's choice too, probebake.hpp).
//
// A capture is a sweep: begin() fixes the camera position and the lighting, step() takes a few texels at a time (a
// few hundred rays a frame), and when the last texel is done the caller packs texels() into the reflection buffer
// (reflectiongpu.hpp) and begins the next sweep. Pure, deterministic, no game types; the same sweep gives the same
// texels whatever the slice sizes.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <vsg/maths/vec3.h>

#include "probebake.hpp"
#include "reflectionmath.hpp"
#include "skyenvmath.hpp"

namespace Render::DynamicCubemap
{
    // The settings of one sweep. Colours are linear light; directions are unit vectors in the world.
    struct Params
    {
        vsg::vec3 zenith{ 0.f, 0.f, 0.f };
        vsg::vec3 horizon{ 0.f, 0.f, 0.f };
        vsg::vec3 ground{ 0.f, 0.f, 0.f };
        vsg::vec3 ambient{ 0.f, 0.f, 0.f };
        // Toward the sun (or the moon at night) and the light's colour; ignored when !outdoors.
        vsg::vec3 sunDirection{ 0.f, 0.f, 1.f };
        vsg::vec3 sunColour{ 0.f, 0.f, 0.f };
        // The reflectance of every surface the rays find (OURS; the physics world has no textures).
        float albedo = 0.35f;
        // How far a ray looks (game units; OURS).
        float maxDistance = 20000.f;
        // The distance at which a surface is 63 percent horizon colour (aerial haze; OURS, from the exterior fog).
        float fogDistance = 12000.f;
        bool outdoors = true;
    };

    // Shadow and lighting rays start this far off the surface along its normal, and a shadow ray looks this far.
    constexpr float surfaceOffset = 4.f;
    constexpr float shadowReach = 6000.f;

    // The largest valid map width (8, 16, 32 or 64) not above `wanted`; the smallest for anything below 8.
    inline std::uint32_t validResolution(int wanted)
    {
        std::uint32_t resolution = Gi::minReflectionResolution;
        while (resolution * 2 <= static_cast<std::uint32_t>(std::max(wanted, 0))
            && resolution * 2 <= Gi::maxReflectionResolution)
            resolution *= 2;
        return resolution;
    }

    // The light of a surface hit at `hit` (`normal` facing the ray) at `distance` from the camera.
    inline vsg::vec3 surfaceRadiance(
        const Params& p, const Gi::RayWorld& world, const vsg::vec3& hit, const vsg::vec3& normal, float distance)
    {
        vsg::vec3 light = p.ambient;
        if (p.outdoors)
        {
            const float ndl = dot(normal, p.sunDirection);
            if (ndl > 0.f)
            {
                const vsg::vec3 from = hit + normal * surfaceOffset;
                vsg::vec3 blockedAt, blockedNormal;
                if (!world.cast(from, from + p.sunDirection * shadowReach, blockedAt, blockedNormal))
                    light = light + p.sunColour * ndl;
            }
        }
        vsg::vec3 colour = light * p.albedo;
        if (p.outdoors && p.fogDistance > 0.f)
        {
            const float haze = 1.f - std::exp(-std::max(distance, 0.f) / p.fogDistance);
            colour = colour * (1.f - haze) + p.horizon * haze;
        }
        return colour;
    }

    class Capture
    {
    public:
        explicit Capture(std::uint32_t resolution)
            : mResolution(resolution)
        {
            mTexels.assign(static_cast<std::size_t>(resolution) * resolution, vsg::vec3(0.f, 0.f, 0.f));
        }

        // Starts a sweep from `origin`; the texels are those of the last finished sweep until this one completes
        // (a half-written map never reaches the caller: it reads texels() only when step() returned true).
        void begin(const vsg::vec3& origin, const Params& params)
        {
            mOrigin = origin;
            mParams = params;
            mNext = 0;
            mActive = true;
        }

        // Takes up to `rays` more texels; true on the call that completes the sweep.
        bool step(const Gi::RayWorld& world, std::size_t rays)
        {
            if (!mActive)
                return false;
            const std::size_t total = mTexels.size();
            const std::size_t end = std::min(mNext + rays, total);
            for (; mNext < end; ++mNext)
            {
                const std::uint32_t x = static_cast<std::uint32_t>(mNext % mResolution);
                const std::uint32_t y = static_cast<std::uint32_t>(mNext / mResolution);
                mTexels[mNext] = shade(world, Gi::reflectionTexelDirection(mResolution, x, y));
            }
            if (mNext < total)
                return false;
            mActive = false;
            return true;
        }

        bool active() const { return mActive; }
        std::size_t done() const { return mNext; }
        std::uint32_t resolution() const { return mResolution; }
        const vsg::vec3& origin() const { return mOrigin; }
        const Params& params() const { return mParams; }
        // The base map (resolution * resolution texels, row by row): complete only after step() returned true.
        const std::vector<vsg::vec3>& texels() const { return mTexels; }

    private:
        vsg::vec3 shade(const Gi::RayWorld& world, const vsg::vec3& dir) const
        {
            vsg::vec3 hit, hitNormal;
            if (world.cast(mOrigin, mOrigin + dir * mParams.maxDistance, hit, hitNormal))
            {
                const vsg::vec3 normal = Gi::facingNormal(hitNormal, dir);
                return surfaceRadiance(mParams, world, hit, normal, length(hit - mOrigin));
            }
            if (!mParams.outdoors)
                return mParams.ambient;
            return Gi::skyRadiance(mParams.zenith, mParams.horizon, mParams.ground, dir);
        }

        std::uint32_t mResolution;
        std::vector<vsg::vec3> mTexels;
        vsg::vec3 mOrigin{ 0.f, 0.f, 0.f };
        Params mParams;
        std::size_t mNext = 0;
        bool mActive = false;
    };
}

#endif
