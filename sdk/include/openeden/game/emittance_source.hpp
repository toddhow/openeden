#pragma once

#include <array>

#include <openeden/game/world_model.hpp>
#include <openeden/version.hpp>

// External emittance (task 0376 stage d): some shapes of a model (Skyrim SE: shapes whose shader has the
// External_Emittance flag, the windows of town houses) take their glow colour from something ONE placement names
// (Skyrim SE: REFR XEMI, a region whose weather gives a colour by time of day, or a light). The model is shared; the
// colour is per placement and changes with the hour.
//
// ABI choice: like CellLightSource, a NEW optional interface found by dynamic_cast on the game's registered
// WorldCellSource, so the frozen world model and source are untouched. A pack that does not implement it gives no
// emittance (the engine keeps such shapes dark).
//
// Version policy: DRAFT 0.1. Additive changes (a new trailing virtual with a default body) raise the minor number.
// Threading: main thread only. Plain values only.

namespace openeden::sdk::game
{
    inline constexpr Version kEmittanceSourceVersion{ 0, 1 };

    class EmittanceSource
    {
    public:
        virtual ~EmittanceSource() = default;

        /// The emittance source a placement (WorldObject::id) names, kNoWorldId for none. Asked once per placement
        /// when it is drawn; the placement's cell has been built.
        [[nodiscard]] virtual WorldId emittanceOf(WorldId placement) = 0;

        /// The colour of `source` at `hour` (0 to 24, game time), each channel 0 to 1 in display units (the data's
        /// own colour encoding). False when the source is unknown; `rgb` is then left untouched.
        [[nodiscard]] virtual bool emittanceColour(WorldId source, float hour, std::array<float, 3>& rgb) = 0;
    };
}
