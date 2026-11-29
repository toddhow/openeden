#ifndef OPENEDEN_RENDER_VOLUMEGPU_H
#define OPENEDEN_RENDER_VOLUMEGPU_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "stormextras.hpp"
#include "volumemath.hpp"

/*
 * OpenEden (task 0041): what the volumetric fog's shaders read from the parameter block (view set binding 15). The
 * block is std140 and ten vec4 long: six vec4 and a mat4. `files/shaders/lib/view/volume.glsl` and
 * `files/shaders/comp/volume/volume.slang` declare the same block: change the three together (a test compares the
 * member order).
 */
namespace Render::Volume
{
    constexpr std::uint32_t paramsVec4s = 10;
    constexpr std::uint32_t paramsFloats = paramsVec4s * 4;

    // The compute shaders work in 8 by 8 columns of froxels.
    constexpr std::uint32_t groupSizeXY = 8;

    // Task 0375: the SHAFT mode, a game pack's weather volumetric lighting (Skyrim SE: VOLI). The volume then holds
    // only the sun's light scattered by a thin even medium, which the readers ADD to the pixel. Both numbers are OURS,
    // set by eye (what the game's renderer does with the record's numbers is not known): the density makes the medium
    // let through about half the light over the grid's reach (1 - exp(-8192 * 8.5e-5) = 0.5); the scale was chosen on
    // Whiterun frames (task 0375 log): 0.01 drew nothing visible, 0.2 blew out a clear dusk (intensity 4) round the
    // sun, 0.15 gives rays and a glow toward a low sun and leaves noon as it was.
    constexpr float shaftDensityPerUnit = 8.5e-5f;
    constexpr float shaftIntensityScale = 0.15f;
    constexpr float shaftReach = maxRange;

    struct ParamsInput
    {
        GridSize grid = gridSize(Quality::Medium);
        bool enabled = true;
        float fogEnd = 7168.f; // game units: how far the grid reaches (see farDistance)
        float densityScale = 1.f;
        float heightScale = 0.f; // game units; 0 means the fog is as thick at any height
        float anisotropy = 0.5f;
        float sunGain = 0.f;
        float shadowMaxDistance = 0.f;
        float shadowFadeStart = 0.9f;
        std::uint32_t cascades = 0;
        float lampGain = 0.f;
        float shadowBias = 0.0005f;
        bool debug = false; // the fog holds the sun's shadow instead of light
        std::array<float, 3> jitter{ 0.5f, 0.5f, 0.5f };
        float historyWeight = 0.f;
        std::array<float, 16> toPreviousClip{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        // Task 0375: SHAFT mode (see shaftDensityPerUnit). `anisotropy` is then the record's phase scattering (g),
        // `shaftPhaseShare` how much of the light follows that lobe (the rest is even), and the lamps are off.
        bool shafts = false;
        float shaftIntensity = 0.f;
        float shaftPhaseShare = 0.f;
        // Task 0094 stage W5, the storm haze (stormextras.hpp): the amount 0 to 1 (0: none, the block is as before),
        // the wind's direction as one of 256 angle buckets and the stream's offset in game units (wrapped).
        float hazeAmount = 0.f;
        std::uint32_t hazeAngleBucket = 0;
        float hazeOffset = 0.f;
    };

    inline std::array<float, paramsFloats> buildParams(const ParamsInput& in)
    {
        std::array<float, paramsFloats> p{};
        const float reach = in.shafts ? shaftReach : farDistance(in.fogEnd);
        p[0] = static_cast<float>(in.grid.x);
        p[1] = static_cast<float>(in.grid.y);
        p[2] = static_cast<float>(in.grid.z);
        p[3] = in.enabled ? 1.f : 0.f;
        p[4] = nearDistance;
        p[5] = reach;
        p[6] = std::log(reach / nearDistance);
        // Task 0375, in the three floats the block left unused (range.w, fog.z, lamps.w) and the lamp gain, which
        // SHAFT mode does not read: the block's size and layout are unchanged.
        const auto finite = [](float v) { return std::isfinite(v) ? v : 0.f; };
        p[7] = in.shafts ? 1.f : 0.f;
        p[8] = std::max(in.densityScale, 0.f);
        p[9] = in.heightScale > 0.f ? 1.f / in.heightScale : 0.f;
        p[10] = in.shafts ? shaftDensityPerUnit * std::max(in.densityScale, 0.f) : 0.f;
        p[11] = std::clamp(finite(in.anisotropy), -0.99f, 0.99f);
        p[12] = in.sunGain;
        p[13] = in.shadowMaxDistance;
        p[14] = in.shadowFadeStart;
        p[15] = static_cast<float>(in.cascades);
        p[16] = in.shafts ? std::clamp(finite(in.shaftPhaseShare), 0.f, 1.f) : in.lampGain;
        p[17] = in.shadowBias;
        p[18] = in.debug ? 1.f : 0.f;
        p[19] = in.shafts ? std::max(finite(in.shaftIntensity), 0.f) * shaftIntensityScale : 0.f;
        p[20] = in.jitter[0];
        p[21] = in.jitter[1];
        p[22] = in.jitter[2];
        p[23] = std::clamp(in.historyWeight, 0.f, 1.f);
        // Task 0094 stage W5: the storm haze rides in the two slots the normal mode leaves free (fog.z and lamps.w).
        if (!in.shafts && std::isfinite(in.hazeAmount) && in.hazeAmount > 0.f)
        {
            p[10] = StormExtras::packHaze(in.hazeAmount, in.hazeAngleBucket);
            p[19] = finite(in.hazeOffset);
        }
        for (std::size_t i = 0; i < 16; ++i)
            p[24 + i] = in.toPreviousClip[i];
        return p;
    }

    // Task 0410: the volume holds nothing when the physical atmosphere's aerial perspective owns the exterior's fog
    // (the scene fog range is 1e9, so the density the fog gives the volume is about 1e-9), the weather has no shafts
    // and no storm haze. Then the build passes and the shader's volume reads are skipped. The caller adds the
    // frame-count rule (the first frames must still put the images into their layout).
    constexpr bool volumeIsIdle(bool aerialAtmosphereLive, bool shafts, float hazeAmount)
    {
        return aerialAtmosphereLive && !shafts && !(hazeAmount > 0.f);
    }

    // For views without a volume: grid.w is 0, which the readers take as "off".
    inline std::array<float, paramsFloats> disabledParams()
    {
        return {};
    }

    constexpr std::uint32_t dispatchGroups(std::uint32_t count, std::uint32_t groupSize)
    {
        return (count + groupSize - 1) / groupSize;
    }

    constexpr std::size_t volumeTexels(GridSize grid)
    {
        return static_cast<std::size_t>(grid.x) * grid.y * grid.z;
    }

    // RGBA16F: eight bytes a texel.
    constexpr std::size_t volumeBytes(GridSize grid)
    {
        return volumeTexels(grid) * 8;
    }
}

#endif
