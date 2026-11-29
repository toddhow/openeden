#ifndef OPENEDEN_RENDER_WATERLOOK_H
#define OPENEDEN_RENDER_WATERLOOK_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

// OpenEden (task 0403): the look of one water TYPE (Skyrim SE's WATR: shallow and deep colour, the distance the water
// is murky in) as the water shader gets it, per cell surface.
//
// The cell surfaces share one pipeline and one descriptor set, so the look travels where the surface's own transform
// already travels: the bottom row of the node's modelview matrix (which an affine matrix leaves 0, 0, 0, 1) holds three
// floats, water/water.vert.slang passes them on in the varying `pointLightDiffuse` (otherwise 0 and never read by the
// water) and water/water.frag.slang decodes them. Each float carries one integer below 2^19: such an integer is exact
// in a float, and the rounding of the interpolation (a few units in the last place, 0.0625 at 2^19) stays far below
// 0.5, so the fragment stage rounds it back. 7 values of 8 bits fit in 3 x 19 bits: deep rgb, shallow rgb and a clarity
// code.
//
// The shader's decode is the twin of `unpack` (apps/components_tests/render/testwaterlook.cpp reads the constants
// back).
namespace Render::WaterLook
{
    /// Encoded (display) colours, 0 to 1 per channel, and the distance in units in which the water is murky; 0 =
    /// unknown.
    struct Look
    {
        std::array<float, 3> mShallow{};
        std::array<float, 3> mDeep{};
        float mMurk = 0.f;
    };

    /// The extinction scale of the depth look for a murk distance: the shader's defaults (waterSigma) are for a water
    /// that is murky in `kReferenceMurk` units; a murkier water (a smaller distance) takes more, a clearer one less.
    /// Ours, chosen from frames; cut to [kMinScale, kMaxScale].
    inline constexpr float kReferenceMurk = 320.f;
    inline constexpr float kMinScale = 0.25f;
    inline constexpr float kMaxScale = 4.f;

    inline float extinctionScale(float murk)
    {
        if (!(murk > 0.f) || !std::isfinite(murk))
            return 1.f;
        return std::clamp(kReferenceMurk / murk, kMinScale, kMaxScale);
    }

    /// The clarity code: 1 to 255 on a log2 scale from kMinScale to kMaxScale (0 is "no look").
    inline std::uint32_t clarityCode(float scale)
    {
        const float lo = std::log2(kMinScale), hi = std::log2(kMaxScale);
        const float t = (std::log2(std::clamp(scale, kMinScale, kMaxScale)) - lo) / (hi - lo);
        return std::clamp(static_cast<std::uint32_t>(std::lround(t * 254.f)) + 1u, 1u, 255u);
    }

    inline float clarityOfCode(std::uint32_t code)
    {
        const float lo = std::log2(kMinScale), hi = std::log2(kMaxScale);
        const float t = (static_cast<float>(std::clamp(code, 1u, 255u)) - 1.f) / 254.f;
        return std::exp2(lo + t * (hi - lo));
    }

    inline std::uint32_t byteOf(float v)
    {
        return static_cast<std::uint32_t>(std::lround(std::clamp(std::isfinite(v) ? v : 0.f, 0.f, 1.f) * 255.f));
    }

    /// Three floats, each an integer below 2^19.
    inline std::array<float, 3> pack(const Look& look)
    {
        const std::uint32_t code = clarityCode(extinctionScale(look.mMurk));
        const std::uint32_t a = byteOf(look.mDeep[0]) | (byteOf(look.mDeep[1]) << 8) | ((code & 7u) << 16);
        const std::uint32_t b = byteOf(look.mDeep[2]) | (byteOf(look.mShallow[0]) << 8) | (((code >> 3) & 7u) << 16);
        const std::uint32_t c = byteOf(look.mShallow[1]) | (byteOf(look.mShallow[2]) << 8) | (((code >> 6) & 3u) << 16);
        return { static_cast<float>(a), static_cast<float>(b), static_cast<float>(c) };
    }

    /// What the fragment stage does with the three interpolated floats: none when they are all 0. The look's murk is
    /// returned as the extinction scale (`mMurk` holds the scale here).
    inline std::optional<Look> unpack(const std::array<float, 3>& v)
    {
        const auto asInt = [](float f) { return static_cast<std::uint32_t>(std::max(f, 0.f) + 0.5f); };
        const std::uint32_t a = asInt(v[0]), b = asInt(v[1]), c = asInt(v[2]);
        const std::uint32_t code = ((a >> 16) & 7u) | (((b >> 16) & 7u) << 3) | (((c >> 16) & 3u) << 6);
        if (code == 0)
            return std::nullopt;
        Look look;
        look.mDeep = { static_cast<float>(a & 255u) / 255.f, static_cast<float>((a >> 8) & 255u) / 255.f,
            static_cast<float>(b & 255u) / 255.f };
        look.mShallow = { static_cast<float>((b >> 8) & 255u) / 255.f, static_cast<float>(c & 255u) / 255.f,
            static_cast<float>((c >> 8) & 255u) / 255.f };
        look.mMurk = clarityOfCode(code);
        return look;
    }

    /// Whether a surface gets its look: the game gave one and both settings are on.
    inline std::optional<Look> lookFor(const std::optional<Look>& given, bool waterTypes, bool depthLook)
    {
        if (!waterTypes || !depthLook)
            return std::nullopt;
        return given;
    }
}

#endif
