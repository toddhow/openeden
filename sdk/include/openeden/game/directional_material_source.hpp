#pragma once

#include <openeden/game/world_model.hpp>
#include <openeden/version.hpp>

// Directional materials (task 0460): some static models (Skyrim SE: a STAT whose DNAM names a MATO) carry a second
// material that the game projects onto every surface facing a direction, the snow, ash or moss on the tops of rocks and
// mountains. The model is shared by every placement of its base, so the answer is per BASE form.
//
// ABI choice: like EmittanceSource, a NEW optional interface found by dynamic_cast on the game's registered
// WorldCellSource, so the frozen world model and source are untouched. A pack that does not implement it gives no
// directional material.
//
// Version policy: DRAFT 0.1. Additive changes (a new trailing virtual with a default body) raise the minor number.
// Threading: main thread only. Plain values only.

namespace openeden::sdk::game
{
    inline constexpr Version kDirectionalMaterialSourceVersion{ 0, 1 };

    struct DirectionalMaterial
    {
        /// The widest angle, in degrees, between a surface's normal and the projection's up direction that still takes
        /// the material (Skyrim SE: STAT DNAM, 30 to 120, 90 when the data says nothing).
        float maxAngleDegrees = 90.f;
        /// How the share of the material grows with how directly a surface faces the projection: share = clamp(facing *
        /// falloffScale + falloffBias, 0, 1) (Skyrim SE: MATO DATA, RECALLED-VERIFY).
        float falloffScale = 1.f;
        float falloffBias = 0.f;
        /// The direction the material is projected along (down for snow: 0, 0, -1); a surface facing against it is
        /// covered.
        float projection[3] = { 0.f, 0.f, -1.f };
        /// The colour the material gives the surface it covers, each channel 0 to 1.
        float colour[3] = { 1.f, 1.f, 1.f };
    };

    class DirectionalMaterialSource
    {
    public:
        virtual ~DirectionalMaterialSource() = default;

        /// The directional material of the base form `base` (WorldObject::base). False when the base has none, or the
        /// pack cannot read it; `out` is then left untouched.
        [[nodiscard]] virtual bool directionalMaterialOf(WorldId base, DirectionalMaterial& out) = 0;
    };
}
