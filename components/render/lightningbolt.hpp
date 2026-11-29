#ifndef OPENEDEN_RENDER_LIGHTNINGBOLT_H
#define OPENEDEN_RENDER_LIGHTNINGBOLT_H

// OpenEden (task 0094, stage W3): the maths of visible lightning. No game types, no device, no shader twin of its own
// (the cloud glow's shader repeats the constants below; a test reads them back).
//
// In plain words. Task 0040 made a thunderstorm strike a flash of light (a capped, cold, double flicker brightness the
// weather manager adds to the sun, ambient and fog). W3 gives that strike a PLACE and a SHAPE:
//  - the place: from (seed, strike serial, vanilla distance index 0 near to 3 far) a point in the sky: a compass
//    direction, a distance in metres by index, a height inside the cloud layer, and the foot of the bolt on the ground;
//  - the bolt: a seeded midpoint-displacement polyline from the cloud to the ground with a few fainter branches, built
//    once when the flash starts into a fixed array (no allocation), drawn as a camera facing ribbon while the flash is
//    bright;
//  - the cloud glow: a point of in-scatter at the cloud end of the bolt that the volumetric cloud march adds to the
//    light of the cloud round it (the clouds light up from inside), with a falloff radius in metres;
//  - the light direction: the flash's light comes from the bolt's side of the sky instead of a random place;
//  - the thunder delay: the foot distance over the speed of sound, an optional delay before the thunder sound
//  (cosmetic).
//
// SAFETY (photosensitivity). Every brightness here is a function of the FLASH AMOUNT the task 0040 `Flasher` gives,
// which is capped at `Lightning::peakCap` and cannot start closer than `Lightning::minInterval` to the last flash: the
// bolt, the glow and the sky brightening can never be brighter, longer or more frequent than that flash, because they
// are built from the same number and take no other input. Tested with a dense storm run through the real Flasher
// (apps/components_tests/render/testlightningbolt.cpp).
//
// Everything is seeded (a hash of the seed, the serial and a salt): no clock, no generator state, the same strike makes
// the same bolt on every run. Coordinates are metres: x and y relative to the viewer at the moment of the strike, z
// absolute (the cloud layer's heights are absolute).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>

#include <components/render/lightningmath.hpp>

namespace Render::LightningBolt
{
    constexpr float pi = Lightning::pi;

    // ---- the strike's place -------------------------------------------------------------------------------------

    // The speed of sound used for the optional thunder delay, in metres per second of game time.
    constexpr float speedOfSoundMetersPerSecond = 343.f;

    // How far the foot of a bolt of each vanilla distance index is, in metres (near end, far end). Chosen so that the
    // thunder (which is heard after the flash) comes 1 to 3.5, 3.5 to 9, 9 to 16 and 16 to 25 seconds late with the
    // optional delay, and so that the farthest bolt is still a bolt and not a flicker on the horizon.
    constexpr std::array<float, 4> distanceNearMeters{ 400.f, 1200.f, 3000.f, 5500.f };
    constexpr std::array<float, 4> distanceFarMeters{ 1200.f, 3000.f, 5500.f, 8500.f };

    // The height of the cloud end of a bolt as a share of the cloud layer: between these.
    constexpr float cloudEndLow = 0.1f;
    constexpr float cloudEndHigh = 0.6f;
    // The cloud end is never less than this far above the ground.
    constexpr float minHeightMeters = 400.f;
    // The cloud end leans away from the foot's vertical by at most this share of the bolt's height.
    constexpr float maxLean = 0.25f;
    // The fallback layer when the numbers given are not usable (Render::CloudVolume's vanilla ones).
    constexpr float fallbackBaseMeters = 1500.f;
    constexpr float fallbackTopMeters = 4000.f;

    inline float finiteOr(float v, float fallback)
    {
        return std::isfinite(v) ? v : fallback;
    }

    inline unsigned clampIndex(unsigned index)
    {
        return std::min(index, 3u);
    }

    /// The foot distance in metres of a strike of this vanilla distance index for a unit value 0 to 1.
    inline float distanceMeters(unsigned distanceIndex, float unit)
    {
        const unsigned i = clampIndex(distanceIndex);
        const float u = std::isfinite(unit) ? std::clamp(unit, 0.f, 1.f) : 0.f;
        return distanceNearMeters[i] + (distanceFarMeters[i] - distanceNearMeters[i]) * u;
    }

    namespace Impl
    {
        // A salted unit value 0 to just under 1 from (seed, serial, salt): all integer hashing, the same on every
        // platform.
        inline float unitAt(std::uint32_t seed, std::uint32_t serial, std::uint32_t salt)
        {
            const std::uint32_t base = Lightning::Detail::hash(seed ^ (serial * 0x9E3779B9U));
            return Lightning::Detail::unit(Lightning::Detail::hash(base + salt * 0x85EBCA6BU + 0x165667B1U));
        }

        inline float lengthOf(const vsg::vec3& v)
        {
            return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        }

        inline vsg::vec3 normalized(const vsg::vec3& v, const vsg::vec3& fallback)
        {
            const float l = lengthOf(v);
            return (l > 1e-6f && std::isfinite(l)) ? v * (1.f / l) : fallback;
        }
    }

    /// The foot distance of strike `serial` of a vanilla distance index, in metres (what both the bolt and the thunder
    /// delay use, so the sound comes from where the bolt struck).
    inline float footDistanceFor(std::uint32_t seed, std::uint32_t serial, unsigned distanceIndex)
    {
        return distanceMeters(distanceIndex, Impl::unitAt(seed, serial, 1));
    }

    /// The time the thunder is late, in seconds: the distance over the speed of sound. 0 for a bad distance.
    inline float thunderDelaySeconds(float footDistanceMeters)
    {
        if (!(footDistanceMeters > 0.f) || !std::isfinite(footDistanceMeters))
            return 0.f;
        return footDistanceMeters / speedOfSoundMetersPerSecond;
    }

    inline float thunderDelayFor(std::uint32_t seed, std::uint32_t serial, unsigned distanceIndex)
    {
        return thunderDelaySeconds(footDistanceFor(seed, serial, distanceIndex));
    }

    struct Place
    {
        vsg::vec3 top{ 0.f, 0.f, 0.f }; // the cloud end
        vsg::vec3 foot{ 0.f, 0.f, 0.f }; // the ground end
        float azimuth = 0.f; // radians, the compass direction of the foot from the viewer
        float footDistance = 0.f; // metres, horizontal
    };

    /// The place of strike `serial`: the foot is `footDistanceFor` away in a compass direction picked by the hash, on
    /// the ground (`groundMeters`, absolute), the cloud end a height inside the layer (`baseMeters` to `topMeters`,
    /// absolute) and at least `minHeightMeters` above the ground, leaning off the vertical by at most `maxLean`. Layer
    /// numbers that are not usable fall back to the vanilla layer.
    inline Place place(std::uint32_t seed, std::uint32_t serial, unsigned distanceIndex, float baseMeters,
        float topMeters, float groundMeters)
    {
        const bool layerOk
            = std::isfinite(baseMeters) && std::isfinite(topMeters) && baseMeters > 0.f && topMeters > baseMeters;
        const float base = layerOk ? baseMeters : fallbackBaseMeters;
        const float top = layerOk ? topMeters : fallbackTopMeters;
        const float ground = std::isfinite(groundMeters) ? std::clamp(groundMeters, -1.0e5f, 1.0e5f) : 0.f;

        Place p;
        p.azimuth = 2.f * pi * Impl::unitAt(seed, serial, 2);
        p.footDistance = footDistanceFor(seed, serial, distanceIndex);
        p.foot = vsg::vec3(std::cos(p.azimuth) * p.footDistance, std::sin(p.azimuth) * p.footDistance, ground);

        float cloudZ
            = base + (top - base) * (cloudEndLow + (cloudEndHigh - cloudEndLow) * Impl::unitAt(seed, serial, 3));
        cloudZ = std::clamp(cloudZ, base, top);
        // never closer to the ground than minHeightMeters (a ground above the layer's base lifts the cloud end)
        cloudZ = std::max(cloudZ, ground + minHeightMeters);
        const float height = cloudZ - ground;
        const float leanAzimuth = 2.f * pi * Impl::unitAt(seed, serial, 4);
        const float lean = maxLean * height * Impl::unitAt(seed, serial, 5);
        p.top = vsg::vec3(p.foot.x + std::cos(leanAzimuth) * lean, p.foot.y + std::sin(leanAzimuth) * lean, cloudZ);
        return p;
    }

    // ---- the bolt ---------------------------------------------------------------------------------------------

    enum class Detail : std::uint8_t
    {
        Low = 0,
        Medium,
        High,
    };

    /// low, medium or high; anything else is medium.
    inline Detail detailFromName(std::string_view name)
    {
        if (name == "low")
            return Detail::Low;
        if (name == "high")
            return Detail::High;
        return Detail::Medium;
    }

    inline const char* detailName(Detail detail)
    {
        switch (detail)
        {
            case Detail::Low:
                return "low";
            case Detail::High:
                return "high";
            case Detail::Medium:
                break;
        }
        return "medium";
    }

    /// How many times the main channel is halved: 2^n segments in the main channel.
    inline unsigned subdivisions(Detail detail)
    {
        switch (detail)
        {
            case Detail::Low:
                return 4;
            case Detail::High:
                return 6;
            case Detail::Medium:
                break;
        }
        return 5;
    }

    inline unsigned branchCount(Detail detail)
    {
        switch (detail)
        {
            case Detail::Low:
                return 2;
            case Detail::High:
                return 6;
            case Detail::Medium:
                break;
        }
        return 4;
    }

    // The most segments of one bolt: 64 in the main channel plus 6 branches of 8 is 112; the array is larger so that a
    // change of the constants has room.
    constexpr std::size_t maxSegments = 192;
    // How far the bolt (branches included) may stray sideways from the box of its two ends, as a share of its length.
    constexpr float maxLateralShare = 0.4f;
    // The sideways jitter of a midpoint as a share of its segment's length.
    constexpr float jitterShare = 0.24f;
    constexpr unsigned branchSubdivisions = 3;
    constexpr float branchBrightness = 0.5f;
    constexpr float branchWidth = 0.55f;

    struct Segment
    {
        vsg::vec3 a;
        vsg::vec3 b;
        float width = 1.f; // a share of the main channel's width
        float brightness = 1.f; // 0 to 1; branches are fainter
    };

    struct Bolt
    {
        std::array<Segment, maxSegments> segments{};
        std::uint32_t count = 0; // segments in use: the main channel first, then the branches
        std::uint32_t mainCount = 0;
    };

    namespace Impl
    {
        // Halves the polyline `points` (count entries, ends fixed) `levels` times, each new midpoint pushed sideways by
        // a seeded amount; z is kept between `zLow` and `zHigh`. `salt` separates the main channel from each branch.
        // Returns the new count; the array holds at least 2^levels + 1 points.
        inline std::size_t subdivide(vsg::vec3* points, std::size_t count, unsigned levels, std::uint32_t seed,
            std::uint32_t serial, std::uint32_t salt, float zLow, float zHigh)
        {
            for (unsigned level = 0; level < levels; ++level)
            {
                for (std::size_t i = count; i-- > 0;)
                    points[2 * i] = points[i];
                for (std::size_t i = 0; i + 1 < count; ++i)
                {
                    const vsg::vec3& p = points[2 * i];
                    const vsg::vec3& q = points[2 * i + 2];
                    const vsg::vec3 mid = (p + q) * 0.5f;
                    const vsg::vec3 along = q - p;
                    const float len = lengthOf(along);
                    const vsg::vec3 axis = normalized(along, vsg::vec3(0.f, 0.f, -1.f));
                    // two directions across the segment
                    const vsg::vec3 helper
                        = std::fabs(axis.z) < 0.9f ? vsg::vec3(0.f, 0.f, 1.f) : vsg::vec3(1.f, 0.f, 0.f);
                    const vsg::vec3 u = normalized(vsg::cross(axis, helper), vsg::vec3(1.f, 0.f, 0.f));
                    const vsg::vec3 v = vsg::cross(axis, u);
                    const std::uint32_t key = salt * 977u + level * 131u + static_cast<std::uint32_t>(i) * 7919u;
                    const float r1 = 2.f * unitAt(seed, serial, key) - 1.f;
                    const float r2 = 2.f * unitAt(seed, serial, key + 1u) - 1.f;
                    vsg::vec3 m = mid + (u * r1 + v * r2) * (jitterShare * len);
                    m.z = std::clamp(m.z, zLow, zHigh);
                    points[2 * i + 1] = m;
                }
                count = 2 * count - 1;
            }
            return count;
        }

        inline void addSegment(Bolt& bolt, const vsg::vec3& a, const vsg::vec3& b, float width, float brightness)
        {
            if (bolt.count >= maxSegments)
                return;
            Segment& s = bolt.segments[bolt.count++];
            s.a = a;
            s.b = b;
            s.width = width;
            s.brightness = brightness;
        }
    }

    /// Builds the bolt of strike `serial` at `place` into `out` (any earlier contents are replaced). Deterministic;
    /// the main channel's first segment starts at `place.top` and its last ends at `place.foot`; nothing is ever below
    /// the foot's height or above the top's; branches stay inside the box of the two ends widened by
    /// `maxLateralShare` of the bolt's length.
    inline void generate(Bolt& out, std::uint32_t seed, std::uint32_t serial, const Place& place, Detail detail)
    {
        out.count = 0;
        out.mainCount = 0;
        const unsigned levels = subdivisions(detail);
        std::array<vsg::vec3, (std::size_t(1) << 6) + 1> points{};
        points[0] = place.top;
        points[1] = place.foot;
        const float zLow = std::min(place.top.z, place.foot.z);
        const float zHigh = std::max(place.top.z, place.foot.z);
        std::size_t count = Impl::subdivide(points.data(), 2, levels, seed, serial, 0u, zLow, zHigh);
        // The channel must start and end exactly at the two ends.
        points[0] = place.top;
        points[count - 1] = place.foot;
        for (std::size_t i = 0; i + 1 < count; ++i)
            Impl::addSegment(out, points[i], points[i + 1], 1.f, 1.f);
        out.mainCount = out.count;

        const float span = Impl::lengthOf(place.top - place.foot);
        const float reach = maxLateralShare * span;
        const float minX = std::min(place.top.x, place.foot.x) - reach;
        const float maxX = std::max(place.top.x, place.foot.x) + reach;
        const float minY = std::min(place.top.y, place.foot.y) - reach;
        const float maxY = std::max(place.top.y, place.foot.y) + reach;
        const unsigned branches = branchCount(detail);
        std::array<vsg::vec3, (std::size_t(1) << branchSubdivisions) + 1> branch{};
        for (unsigned b = 0; b < branches; ++b)
        {
            const std::uint32_t salt = 100u + b * 13u;
            // a point of the main channel in its upper four fifths, not an end
            const std::size_t last = count - 1;
            const std::size_t index
                = 1 + static_cast<std::size_t>(Impl::unitAt(seed, serial, salt) * 0.8f * static_cast<float>(last - 1));
            const vsg::vec3 start = points[std::min(index, last - 1)];
            const vsg::vec3 down
                = Impl::normalized(points[std::min(index + 1, last)] - start, vsg::vec3(0.f, 0.f, -1.f));
            const float az = 2.f * pi * Impl::unitAt(seed, serial, salt + 1u);
            const vsg::vec3 side(std::cos(az), std::sin(az), 0.f);
            const vsg::vec3 dir = Impl::normalized(down * 0.5f + side * 0.8f, side);
            const float length = span * (0.12f + 0.18f * Impl::unitAt(seed, serial, salt + 2u));
            vsg::vec3 end = start + dir * length;
            end.x = std::clamp(end.x, minX, maxX);
            end.y = std::clamp(end.y, minY, maxY);
            end.z = std::clamp(end.z, zLow, zHigh);
            branch[0] = start;
            branch[1] = end;
            const std::size_t n
                = Impl::subdivide(branch.data(), 2, branchSubdivisions, seed, serial, salt + 3u, zLow, zHigh);
            for (std::size_t i = 0; i < n; ++i)
            {
                branch[i].x = std::clamp(branch[i].x, minX, maxX);
                branch[i].y = std::clamp(branch[i].y, minY, maxY);
            }
            for (std::size_t i = 0; i + 1 < n; ++i)
                Impl::addSegment(out, branch[i], branch[i + 1], branchWidth, branchBrightness);
        }
    }

    // ---- drawing -----------------------------------------------------------------------------------------------

    struct Vertex
    {
        vsg::vec3 position;
        vsg::vec4 colour;
    };

    // The channel's half width: an angle seen from the eye (so it stays a thin bright line at any distance) with a
    // floor in metres, times the segment's width share; the glow ribbon is `glowScale` times wider and fainter.
    constexpr float coreAngle = 0.0008f;
    constexpr float minHalfWidthMeters = 0.5f;
    constexpr float glowScale = 5.f;
    constexpr float glowAlpha = 0.2f;
    // The radiance of the core in the HDR scene (bright enough to bloom); the alpha carries the flash's brightness.
    constexpr float radiance = 10.f;
    // Two layers of two triangles for every segment.
    constexpr std::size_t maxVertices = maxSegments * 12;

    /// A brightness the bolt is drawn with for the flash amount of the moment: the amount itself, never above the cap.
    inline float boltBrightness(float flashAmount)
    {
        if (!(flashAmount > 0.f))
            return 0.f;
        return flashAmount < Lightning::peakCap ? flashAmount : Lightning::peakCap;
    }

    /// Writes the bolt as camera facing triangles (a wide faint glow first, then the core) into `out` and returns the
    /// vertex count (a multiple of 3, at most `capacity`). `brightness` 0 to 1 (see `boltBrightness`); 0 or a bad value
    /// gives 0 vertices. A segment of no length, one that points at the eye, or one with a bad end is skipped.
    inline std::size_t buildRibbon(
        const Bolt& bolt, const vsg::vec3& eye, float brightness, Vertex* out, std::size_t capacity)
    {
        if (out == nullptr || !(brightness > 0.f) || !std::isfinite(brightness) || !std::isfinite(eye.x)
            || !std::isfinite(eye.y) || !std::isfinite(eye.z))
            return 0;
        const float b = std::min(brightness, 1.f);
        const vsg::vec3 base = Lightning::colour * radiance;
        std::size_t written = 0;
        for (int layer = 0; layer < 2; ++layer)
        {
            const bool glow = layer == 0;
            for (std::uint32_t i = 0; i < bolt.count; ++i)
            {
                if (written + 6 > capacity)
                    return written;
                const Segment& s = bolt.segments[i];
                const vsg::vec3 along = s.b - s.a;
                const float len = Impl::lengthOf(along);
                const vsg::vec3 mid = (s.a + s.b) * 0.5f;
                const vsg::vec3 toMid = mid - eye;
                const float distance = Impl::lengthOf(toMid);
                if (!(len > 1e-4f) || !(distance > 1e-3f) || !std::isfinite(len) || !std::isfinite(distance))
                    continue;
                const vsg::vec3 side = vsg::cross(along, toMid);
                const float sideLength = Impl::lengthOf(side);
                // a segment pointing at the eye has no width to give
                if (!(sideLength > 1e-4f * len * distance))
                    continue;
                const float half
                    = std::max(minHalfWidthMeters, coreAngle * distance) * s.width * (glow ? glowScale : 1.f);
                const vsg::vec3 w = side * (half / sideLength);
                const float alpha = std::clamp(b * 2.f * s.brightness, 0.f, 1.f) * (glow ? glowAlpha : 1.f);
                const vsg::vec4 colour(base.x, base.y, base.z, alpha);
                const vsg::vec3 a0 = s.a - w;
                const vsg::vec3 a1 = s.a + w;
                const vsg::vec3 b0 = s.b - w;
                const vsg::vec3 b1 = s.b + w;
                out[written++] = { a0, colour };
                out[written++] = { a1, colour };
                out[written++] = { b0, colour };
                out[written++] = { a1, colour };
                out[written++] = { b1, colour };
                out[written++] = { b0, colour };
            }
        }
        return written;
    }

    // ---- the cloud glow and the light -------------------------------------------------------------------------

    // The share of the flash amount the cloud glow takes (1: the glow is as strong as the flash, never more).
    constexpr float glowGain = 1.f;
    // The radius of the glow round the cloud end of the bolt, in metres, by distance index. Chosen by looking at
    // frames.
    constexpr std::array<float, 4> glowRadii{ 900.f, 1200.f, 1600.f, 2000.f };

    // The radiance the glow adds to the march's light at full strength, at the glow's centre (cloud.slang repeats it).
    constexpr float glowRadiance = 2.5f;

    inline float glowStrength(float flashAmount)
    {
        if (!(flashAmount > 0.f))
            return 0.f;
        return std::min(flashAmount * glowGain, Lightning::peakCap);
    }

    inline float glowRadiusMeters(unsigned distanceIndex)
    {
        return glowRadii[clampIndex(distanceIndex)];
    }

    /// The light's direction (unit, to the light) for a flash at `place` seen from `viewer` (metres, x and y relative):
    /// toward the middle of the bolt, never lower than `minLightElevation` so the ground is lit from above.
    constexpr float minLightElevation = 0.17f; // the sine of about 10 degrees
    inline vsg::vec3 lightDirection(const Place& place, const vsg::vec3& viewer)
    {
        const vsg::vec3 v(finiteOr(viewer.x, 0.f), finiteOr(viewer.y, 0.f), finiteOr(viewer.z, place.foot.z));
        const vsg::vec3 mid = (place.top + place.foot) * 0.5f;
        vsg::vec3 d = Impl::normalized(mid - v, vsg::vec3(0.f, 0.f, 1.f));
        if (d.z < minLightElevation)
        {
            const float flat = std::sqrt(d.x * d.x + d.y * d.y);
            const float scale = flat > 1e-6f ? std::sqrt(1.f - minLightElevation * minLightElevation) / flat : 0.f;
            d = vsg::vec3(d.x * scale, d.y * scale, minLightElevation);
        }
        return d;
    }
}

#endif
