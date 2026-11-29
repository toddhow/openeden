#ifndef OPENEDEN_RENDER_FARSEA_H
#define OPENEDEN_RENDER_FARSEA_H

#include <cmath>
#include <optional>

// OpenEden (task 0428): the far sea of a game pack's neutral exterior.
//
// A neutral exterior draws water only as one quad per loaded grid square, so past the active grid the LOD terrain tiles
// show the ocean FLOOR where the ocean should be, and where the world's land data ends (Skyrim SE: the cells -64 to 63)
// the far land stops in a hard straight line against the sky. The fix is one infinite plane at the world's default
// water level under everything: the land tiles above it hide it, the ocean cells below it show it, and it runs to the
// horizon. This is the decision whether and where that plane is drawn; Water::setFarSea draws it.
namespace Render::FarSea
{
    /// The level of the far sea plane, or none. `enabled` is `[Game] neutral far sea`; the level is the world's default
    /// water (`hasDefault`, `height`); a height that is not finite, or beyond 1e7 units, is no level.
    inline std::optional<float> planeHeight(bool enabled, bool hasDefault, float height)
    {
        if (!enabled || !hasDefault || !std::isfinite(height) || std::fabs(height) > 1e7f)
            return std::nullopt;
        return height;
    }

    /// Whether a cell-bounded surface at `cellHeight` is already covered by a far sea plane at `sea`, so it need not be
    /// drawn (two blended surfaces in one plane would draw the water twice as opaque near the player).
    inline bool coveredBySea(const std::optional<float>& sea, float cellHeight)
    {
        return sea.has_value() && std::fabs(*sea - cellHeight) < 0.5f;
    }
}

#endif
