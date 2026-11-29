#ifndef OPENEDEN_COMPONENTS_HAVOKPACK_ONESHOTFADE_H
#define OPENEDEN_COMPONENTS_HAVOKPACK_ONESHOTFADE_H

// Task 0456: a one-shot clip (the standing turn of task 0454) played over the idle starts and ends as a hard cut. It is
// layered instead: its weight over the pose under it rises over the first `fadeIn` seconds and falls over the last
// `fadeOut` seconds (the smoothstep of the seat blend, task 0449). Pure; standard library only.

#include "seatblend.hpp"

#include <cmath>

namespace HavokPack::OneShotFade
{
    /// The weight of the clip at `playback` seconds of a clip that lasts `total` playback seconds. A fade of no length
    /// is no fade; a time that is not a number gives the whole clip (1).
    inline float weight(float playback, float total, float fadeIn, float fadeOut)
    {
        if (!std::isfinite(playback) || !std::isfinite(total))
            return 1.f;
        return SeatBlend::fadeWeight(playback, fadeIn) * SeatBlend::fadeWeight(total - playback, fadeOut);
    }
}

#endif
