#include "seatblend.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace HavokPack::SeatBlend
{
    namespace
    {
        constexpr std::string_view kBase = "chair_idlebasevar1";
        constexpr std::string_view kIdles[] = { "chair_idlebasevar1", "chair_idlebasevar2", "chair_idlearmscrossedvar1",
            "chair_idlearmscrossedvar2", "chair_idlelookdown", "chair_idlebasevar1shoulders",
            // task 0448: the bar stool and table clips (one file for both sexes); they have no transition clips, so a
            // change between them is the cross-fade
            "aobarstoolidle", "aobarstoolidlevar2", "aobarstoolmugloop", "aobarstoolmugloopvar1",
            "aobarstoolsaluteloop", "aobartableidle", "aobartableidlevar2", "aobartablemugloop",
            "aobartablemugloopvar1", "aobartablesaluteloop",
            // task 0451: the counter lean loops; the same cross-fade (the enter and exit clips are not idles)
            "animobjectcounteridleloopright", "animobjectcounteridleloopleft" };

        struct Pair
        {
            std::string_view mTo;
            std::string_view mClip;
        };
        // From the listing of Skyrim - Animations.bsa: male and female have the same four.
        constexpr Pair kTransitions[] = {
            { "chair_idlebasevar2", "chair_basevar1tobasevar2" },
            { "chair_idlearmscrossedvar1", "chair_basevar1tocrossedvar1" },
            { "chair_idlearmscrossedvar2", "chair_basevar1tocrossedvar2" },
            { "chair_idlelookdown", "chair_basevar1tolookdown" },
        };
    }

    bool isSeatIdle(std::string_view clip)
    {
        return std::find(std::begin(kIdles), std::end(kIdles), clip) != std::end(kIdles);
    }

    bool followsPausedClock(std::string_view clip)
    {
        return isSeatIdle(clip);
    }

    std::string_view transitionClip(std::string_view from, std::string_view to)
    {
        if (from != kBase)
            return {};
        for (const Pair& pair : kTransitions)
            if (pair.mTo == to)
                return pair.mClip;
        return {};
    }

    float fadeSecondsFor(float maxAngleDegrees, float minimumSeconds)
    {
        if (std::isnan(maxAngleDegrees) || !(maxAngleDegrees > 0.f))
            return minimumSeconds;
        const float wanted = maxAngleDegrees / kFadeDegreesPerSecond;
        return std::clamp(std::max(minimumSeconds, wanted), minimumSeconds, std::max(minimumSeconds, kMaxFadeSeconds));
    }

    float fadeWeight(float elapsed, float fade)
    {
        if (!(fade > 0.f))
            return 1.f;
        const float x = std::clamp(elapsed / fade, 0.f, 1.f);
        return x * x * (3.f - 2.f * x);
    }

    Transform blend(const Transform& a, const Transform& b, float weight)
    {
        const float w = std::clamp(weight, 0.f, 1.f);
        Transform out;
        for (int i = 0; i < 3; ++i)
        {
            out.mTranslation[i] = a.mTranslation[i] + (b.mTranslation[i] - a.mTranslation[i]) * w;
            out.mScale[i] = a.mScale[i] + (b.mScale[i] - a.mScale[i]) * w;
        }
        float dot = 0.f;
        for (int i = 0; i < 4; ++i)
            dot += a.mRotation[i] * b.mRotation[i];
        const float sign = dot < 0.f ? -1.f : 1.f;
        dot = std::min(1.f, std::abs(dot));
        float ka = 1.f - w;
        float kb = w;
        const float angle = std::acos(dot);
        const float s = std::sin(angle);
        if (s > 1e-4f)
        {
            ka = std::sin((1.f - w) * angle) / s;
            kb = std::sin(w * angle) / s;
        }
        float length = 0.f;
        for (int i = 0; i < 4; ++i)
        {
            out.mRotation[i] = a.mRotation[i] * ka + b.mRotation[i] * sign * kb;
            length += out.mRotation[i] * out.mRotation[i];
        }
        length = std::sqrt(length);
        if (length > 0.f)
            for (float& v : out.mRotation)
                v /= length;
        return out;
    }

    float angleDegrees(const Transform& a, const Transform& b)
    {
        float dot = 0.f;
        for (int i = 0; i < 4; ++i)
            dot += a.mRotation[i] * b.mRotation[i];
        dot = std::min(1.f, std::abs(dot));
        return 2.f * std::acos(dot) * 57.29578f;
    }
}
