#ifndef OPENEDEN_RENDER_RAINMATH_H
#define OPENEDEN_RENDER_RAINMATH_H

// OpenEden (task 0094, stage W1): the pure rules of the better rain. No game types, no renderer.
//
// In plain words. Vanilla rain is one cloud of identical streaks that all lean the same way (towards -Y, whatever the
// wind) and never touch anything. W1 gives it four things, each behind its own setting and off by default:
//  - layers: two kinds of drop from the one simulation. A few big, bright NEAR drops, and many fine, dim FAR ones.
//  Which
//    kind a drop is comes from a hash of its serial number (no random draw), so the vanilla random sequence is not
//    touched.
//  - wind direction: the streak leans the way the wind blows (the weather state's wind direction), by the same angle
//    vanilla uses (atan(wind / 50)) but never more than `maxSlant` (under 50 degrees), and it leans along the line the
//    drop really falls (vanilla's lean is the mirror image of that line).
//  - splashes: a deterministic subset of the drops (a hash of the serial) makes a small expanding ring where it crosses
//    the ground. The ground height is not found per drop: a small grid of cells keeps one height each, filled by a few
//    ray casts a frame from outside this file (`GroundGrid`).
//  - strength: scales how many drops there are (and a little their brightness).
// Every function here is a pure function of its arguments; nothing reads a clock.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace Render::Rain
{
    enum class Quality : std::uint8_t
    {
        Low = 0,
        Medium,
        High,
    };

    inline Quality parseQuality(const std::string& text)
    {
        if (text == "low")
            return Quality::Low;
        if (text == "high")
            return Quality::High;
        return Quality::Medium;
    }

    /// The W1 settings as the renderer reads them.
    struct Look
    {
        bool layers = false;
        bool splashes = false;
        bool windDirection = false;
        float strength = 1.f; // 0 to 2
        Quality quality = Quality::Medium;

        bool any() const { return layers || splashes || windDirection; }
    };

    inline float clampStrength(float strength)
    {
        return std::isfinite(strength) ? std::clamp(strength, 0.f, 2.f) : 1.f;
    }

    // ---- hashing: splitmix64, the same mixer the weather plan uses elsewhere (seeded, no clock) ----

    inline std::uint64_t mix(std::uint64_t x)
    {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    }

    /// A number in [0, 1) from a serial and a salt.
    inline float unit(std::uint32_t serial, std::uint32_t salt)
    {
        const std::uint64_t h = mix((static_cast<std::uint64_t>(salt) << 32) | serial);
        return static_cast<float>(h >> 40) * (1.f / 16777216.f);
    }

    // ---- layers ----

    constexpr std::uint32_t saltLayer = 1;
    constexpr std::uint32_t saltSplash = 2;

    /// The share of the drops that are near ones when the layers are on.
    constexpr float nearShare = 0.4f;

    /// 0 near, 1 far. With layers off every drop is near.
    inline std::uint8_t layerOf(std::uint32_t serial, bool layers)
    {
        if (!layers)
            return 0;
        return unit(serial, saltLayer) < nearShare ? 0 : 1;
    }

    struct LayerLook
    {
        float sizeScale = 1.f; // of the quad's length
        float widthScale = 1.f;
        float alphaScale = 1.f;
    };

    /// The near layer is vanilla's drop. The far layer is finer and dimmer (chosen by eye).
    inline LayerLook layerLook(std::uint8_t layer)
    {
        if (layer == 0)
            return {};
        return { 0.6f, 0.75f, 0.55f };
    }

    /// How many drops are alive compared with vanilla: strength times the quality's density (layers add fine drops).
    inline float emissionMultiplier(const Look& look)
    {
        float quality = 1.f;
        if (look.layers)
            quality = look.quality == Quality::Low ? 0.7f : (look.quality == Quality::High ? 1.4f : 1.f);
        return clampStrength(look.strength) * quality;
    }

    /// How bright the drops are, against vanilla: the square root of strength, at most 1.25 (so 1 is exactly 1).
    inline float alphaMultiplier(const Look& look)
    {
        return std::min(std::sqrt(clampStrength(look.strength)), 1.25f);
    }

    /// The drops the simulation can hold. The tiers cap the work; vanilla's capacity is `base`.
    inline std::size_t capacityFor(const Look& look, std::size_t base)
    {
        if (!look.layers)
            return base;
        switch (look.quality)
        {
            case Quality::Low:
                return base;
            case Quality::Medium:
                return base + base / 2;
            case Quality::High:
                return base * 2;
        }
        return base;
    }

    // ---- wind ----

    constexpr float windAngleDivisor = 50.f; // vanilla: angle = atan(windSpeed / 50)
    constexpr float maxSlant = 0.8f; // radians, 45.8 degrees: under the spec's 50

    /// The slant (radians, never negative) of the streaks for a vanilla-scale wind speed.
    inline float slantAngle(float windSpeed)
    {
        if (!std::isfinite(windSpeed))
            return 0.f;
        return std::min(std::atan(std::abs(windSpeed) / windAngleDivisor), maxSlant);
    }

    struct Horizontal
    {
        float x = 0.f;
        float y = -1.f;
    };

    /// The unit horizontal direction the wind blows. A bad or zero direction is vanilla's (towards -Y).
    inline Horizontal horizontalDirection(float x, float y)
    {
        const float length = std::sqrt(x * x + y * y);
        if (!std::isfinite(length) || length < 1e-4f)
            return {};
        return { x / length, y / length };
    }

    /// The fall velocity of a drop: horizontal part along the wind, vertical part `-speed / cos(slant)` as vanilla.
    struct Velocity
    {
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
    };

    inline Velocity velocity(float speed, float windSpeed, const Horizontal& direction)
    {
        const float slant = slantAngle(windSpeed);
        return { direction.x * speed * std::sin(slant), direction.y * speed * std::sin(slant),
            -speed / std::cos(slant) };
    }

    /// The unit vector along the streak, top pointing up: exactly the line the drop falls along (the fall velocity
    /// turned over; its horizontal share is sin(slant) over cos(slant), not tan(slant), as vanilla has it).
    inline Velocity streakAxis(float windSpeed, const Horizontal& direction)
    {
        const Velocity v = velocity(1.f, windSpeed, direction);
        const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return { -v.x / length, -v.y / length, -v.z / length };
    }

    // ---- splashes ----

    constexpr float splashLifetime = 0.4f;
    constexpr float splashStartSize = 5.f;
    constexpr float splashEndSize = 15.f;
    constexpr float splashHeightOffset = 0.75f; // above the ground, so the ring does not fight the surface

    /// The share of the drops that splash: a little in a drizzle, more in a downpour (intensity 0 to 1).
    inline float splashFraction(float intensity, Quality quality)
    {
        const float i = std::isfinite(intensity) ? std::clamp(intensity, 0.f, 1.f) : 0.f;
        const float base = 0.03f + 0.09f * i;
        return base * (quality == Quality::Low ? 0.5f : (quality == Quality::High ? 1.5f : 1.f));
    }

    inline bool splashSelected(std::uint32_t serial, float fraction)
    {
        return unit(serial, saltSplash) < fraction;
    }

    inline std::size_t splashCapacity(Quality quality)
    {
        return quality == Quality::Low ? 32 : (quality == Quality::High ? 128 : 64);
    }

    /// t is the age over the lifetime.
    inline float splashSize(float t)
    {
        const float c = std::clamp(std::isfinite(t) ? t : 1.f, 0.f, 1.f);
        // The ring opens fast and slows down.
        const float eased = 1.f - (1.f - c) * (1.f - c);
        return splashStartSize + (splashEndSize - splashStartSize) * eased;
    }

    inline float splashAlpha(float t)
    {
        const float c = std::clamp(std::isfinite(t) ? t : 1.f, 0.f, 1.f);
        return (1.f - c) * (1.f - c);
    }

    /// True when a drop fell from at or above the ground to under it.
    inline bool crossedGround(float previousZ, float nowZ, float groundZ)
    {
        return previousZ >= groundZ && nowZ < groundZ;
    }

    /// The splash texture's alpha (0 to 1) at u, v in [0, 1]: a soft ring and a small droplet at the centre.
    inline float splashTexel(float u, float v)
    {
        const float dx = u * 2.f - 1.f;
        const float dy = v * 2.f - 1.f;
        const float r = std::sqrt(dx * dx + dy * dy);
        const float ringOffset = (r - 0.72f) / 0.1f;
        const float ring = std::exp(-ringOffset * ringOffset);
        const float dot = std::exp(-(r * r) / 0.015f) * 0.6f;
        // Eight short spikes on the inner side of the ring, as a splash throws droplets.
        const float angle = std::atan2(dy, dx);
        const float spikes = 0.5f + 0.5f * std::cos(8.f * angle);
        const float spike = std::exp(-((r - 0.45f) / 0.08f) * ((r - 0.45f) / 0.08f)) * spikes * spikes * 0.3f;
        return std::clamp(std::max(std::max(ring, dot), spike), 0.f, 1.f);
    }

    // ---- the ground height grid ----

    /// One ground height per square cell, in a fixed table keyed by the cell's place in the world, so the cache
    /// survives the camera moving. A cell the probe found nothing under is remembered as such. Entries expire after
    /// `lifetimeFrames` so a roof found from inside is looked at again from outside.
    class GroundGrid
    {
    public:
        static constexpr int side = 16;
        static constexpr float cellSize = 48.f;
        static constexpr std::uint32_t lifetimeFrames = 900;

        enum class State : std::uint8_t
        {
            Unknown,
            NoGround,
            Known,
        };

        static int cellOf(float coordinate) { return static_cast<int>(std::floor(coordinate / cellSize)); }
        static float centreOf(int cell) { return (static_cast<float>(cell) + 0.5f) * cellSize; }

        State lookup(int ix, int iy, std::uint32_t frame, float& height) const
        {
            const Entry& e = at(ix, iy);
            if (!e.used || e.ix != ix || e.iy != iy || frame - e.stamp > lifetimeFrames)
                return State::Unknown;
            if (!e.hit)
                return State::NoGround;
            height = e.height;
            return State::Known;
        }

        void store(int ix, int iy, std::uint32_t frame, bool hit, float height)
        {
            Entry& e = at(ix, iy);
            e.used = true;
            e.ix = ix;
            e.iy = iy;
            e.stamp = frame;
            e.hit = hit && std::isfinite(height);
            e.height = e.hit ? height : 0.f;
        }

        void clear()
        {
            for (Entry& e : mEntries)
                e = Entry();
        }

        /// The next cell inside the (2 * radius + 1) square round (cx, cy) whose height is unknown, scanning from
        /// `cursor` (which moves on); false when every cell in the window is known. radius is at most side / 2 - 1.
        bool nextUnknown(int cx, int cy, int radius, std::uint32_t frame, std::uint32_t& cursor, int& ix, int& iy) const
        {
            const int r = std::clamp(radius, 0, side / 2 - 1);
            const std::uint32_t width = static_cast<std::uint32_t>(2 * r + 1);
            const std::uint32_t total = width * width;
            for (std::uint32_t n = 0; n < total; ++n)
            {
                const std::uint32_t k = (cursor + n) % total;
                const int x = cx - r + static_cast<int>(k % width);
                const int y = cy - r + static_cast<int>(k / width);
                float unused = 0.f;
                if (lookup(x, y, frame, unused) == State::Unknown)
                {
                    cursor = (k + 1) % total;
                    ix = x;
                    iy = y;
                    return true;
                }
            }
            return false;
        }

    private:
        struct Entry
        {
            int ix = 0;
            int iy = 0;
            std::uint32_t stamp = 0;
            float height = 0.f;
            bool used = false;
            bool hit = false;
        };

        static int wrapIndex(int v) { return ((v % side) + side) % side; }
        Entry& at(int ix, int iy) { return mEntries[wrapIndex(iy) * side + wrapIndex(ix)]; }
        const Entry& at(int ix, int iy) const { return mEntries[wrapIndex(iy) * side + wrapIndex(ix)]; }

        Entry mEntries[side * side];
    };
}

#endif
