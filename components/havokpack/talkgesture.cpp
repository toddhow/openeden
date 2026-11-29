#include "talkgesture.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace HavokPack::TalkGesture
{
    namespace
    {
        // The 14 neutral expressive clips are one per sex folder.
        constexpr std::array<std::string_view, kNeutralCount> kNeutral
            = { "dialogueneutralexpressivea", "dialogueneutralexpressiveb", "dialogueneutralexpressivec",
                  "dialogueneutralexpressived", "dialogueneutralexpressivee", "dialogueneutralexpressivef",
                  "dialogueneutralexpressiveg", "dialogueneutralexpressiveh", "dialogueneutralexpressivei",
                  "dialogueneutralexpressivej", "dialogueneutralexpressivek", "dialogueneutralexpressivel",
                  "dialogueneutralexpressivem", "dialogueneutralexpressiven" };

        struct Entry
        {
            std::string_view mName;
            bool mShared;
        };
        // IdleDialogueAngryStart without OffsetArmsCrossed (a held pose, not a gesture).
        constexpr std::array<Entry, 4> kAngry = { Entry{ "dialogueangryb", true }, Entry{ "dialogueangrye", false },
            Entry{ "dialogueresponsenegativec", true }, Entry{ "dialogueresponsenegatived", true } };
        constexpr std::array<Entry, 2> kHappy
            = { Entry{ "dialogueresponsepositivec", true }, Entry{ "dialogueresponsepositived", true } };

        std::uint64_t mix(std::uint64_t id)
        {
            std::uint64_t z = id + 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
    }

    Mood moodOf(std::uint32_t emotion)
    {
        switch (emotion)
        {
            case 1:
            case 2:
                return Mood::Angry;
            case 5:
                return Mood::Happy;
            default:
                return Mood::Neutral;
        }
    }

    Choice choose(Mood mood, std::uint64_t seed)
    {
        const std::uint64_t z = mix(seed);
        switch (mood)
        {
            case Mood::Angry:
            {
                const Entry& e = kAngry[(z >> 20) % kAngry.size()];
                return { e.mName, e.mShared };
            }
            case Mood::Happy:
            {
                const Entry& e = kHappy[(z >> 20) % kHappy.size()];
                return { e.mName, e.mShared };
            }
            case Mood::Neutral:
                break;
        }
        return { kNeutral[(z >> 20) % kNeutral.size()], false };
    }

    Choice fromEncoded(std::string_view encoded)
    {
        Choice out;
        if (!encoded.empty() && encoded.front() == '/')
        {
            out.mShared = true;
            encoded.remove_prefix(1);
        }
        if (encoded.empty() || encoded.size() > 64)
            return {};
        for (const char c : encoded)
        {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ' ';
            if (!ok)
                return {};
        }
        out.mName = encoded;
        return out;
    }

    float weight(float elapsed, float duration, float ramp)
    {
        if (!std::isfinite(elapsed) || !std::isfinite(duration) || !(duration > 0.f) || elapsed < 0.f)
            return 0.f;
        const float length = std::min(duration, kMaxSeconds);
        if (elapsed >= length)
            return 0.f;
        if (!(ramp > 0.f) || !std::isfinite(ramp))
            return 1.f;
        return std::clamp(std::min(elapsed, length - elapsed) / ramp, 0.f, 1.f);
    }
}
