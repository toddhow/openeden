// Task 0451: the names of the enter and exit clips of a seat or a lean spot (pure). Moved out of the world view so a
// test can pin them. The names are files of `Skyrim - Animations.bsa` (`meshes/actors/character/animations`) whose
// root motion is in the sidecar (`animationdata/boundanims/anims_defaultmale.txt`, read by `MotionTable`).
#pragma once

#include <game_skyrimse/furniture.hpp>
#include <game_skyrimse/package_brain.hpp>

#include <string>

namespace game_skyrimse
{
    struct SeatClipNames
    {
        std::string mEnter;
        std::string mExit;
        [[nodiscard]] bool empty() const { return mEnter.empty(); }
    };

    /// A bar stool is sat on from behind: the game's `StoolBackEnter` (3 s, 28.6 units forward) and `StoolBackExit`
    /// (3 s, 38 units to the side with a turn), both files of the shared actor animation folder, one for both sexes.
    inline constexpr const char* kStoolBackEnter = "stoolbackenter";
    inline constexpr const char* kStoolBackExit = "stoolbackexit";
    /// The counter lean (`IdleBarCounterEnter`, `IdleCounterStart`): `AnimObjectCounterEnter` (1.33 s, 5 units forward,
    /// the hands go to the counter) and `AnimObjectCounterExit` (1.33 s, 5 units back). One file each, both sexes.
    inline constexpr const char* kCounterEnter = "animobjectcounterenter";
    inline constexpr const char* kCounterExit = "animobjectcounterexit";

    /// The enter and exit clips for a seat of `kind` entered from `side`. A chair (and a table bench: the chair clips
    /// are the only ones the data shows for it) uses the `chair_` clips of its side and none from behind (the actor is
    /// placed on it); a bar stool entered from behind, with `barClips` on (task 0448), uses the stool back clips; a
    /// counter lean marker uses the counter clips whatever the side.
    [[nodiscard]] inline SeatClipNames seatClipNames(SeatKind kind, Side side, bool barClips)
    {
        if (kind == SeatKind::CounterLean)
            return { kCounterEnter, kCounterExit };
        if (kind == SeatKind::BarStool && side == Side::Behind && barClips)
            return { kStoolBackEnter, kStoolBackExit };
        if (side == Side::Behind)
            return {};
        const char* name = side == Side::Front ? "front" : side == Side::Left ? "left" : "right";
        return { std::string("chair_") + name + "enter" + (side == Side::Front ? "var1" : ""),
            std::string("chair_") + name + "exit" };
    }
}
