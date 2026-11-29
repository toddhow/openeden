#ifndef OPENEDEN_RENDER_WEATHERSTATE_H
#define OPENEDEN_RENDER_WEATHERSTATE_H

// OpenEden (task 0094, stage W0): the weather state contract. No game types, no shader, no visible effect.
//
// In plain words. The weather manager (Morrowind's, or a game pack's through the same manager) knows a lot about the
// weather that is on: what falls, how hard, how windy it is, whether it thunders. The later stages of the weather plan
// (storm clouds, lightning, better rain) all need those facts in one place the renderer can read, with numbers that
// mean the same for every weather and for both games. This file is that place: one small struct, `State`, and the
// pure function `derive` that builds it from plain numbers the manager already has. Nothing here reads a clock, draws
// a random number or allocates; the manager calls `derive` once a frame and hands the result to the renderer.
//
// What each field is, and where it comes from (the table the stage log repeats):
//  - kind: what falls (none, rain, snow, ash, blight, blizzard). The manager sorts the weather's rain effect and its
//    particle effect by name, as the cover and wetness code already does.
//  - intensity (0 to 1): the weather's precipitation alpha (which fades out while a transition leaves the weather and
//    in while it arrives) times, for rain only, the share of the heaviest vanilla rain's drop count. Ash, blight, snow
//    and blizzard have no drop count that means anything, so their intensity is the alpha alone.
//  - wind: the unit direction (the ash storm's direction for a storm, else the fixed direction of the cloud wind) and
//    the speed (the weather's own wind speed, vanilla 0 to 1, blended in a transition; the vanilla gust walk around it
//    is not part of it: it changes every frame).
//  - storminess (0 to 1): thunder first (the weather's thunder frequency over the frequency of a vanilla
//    thunderstorm, times the precipitation alpha: a thunderstorm is 1), else a mix of intensity and wind that cannot
//    reach 0.6 without thunder. It is monotone in every input.
//  - lightning: how many strikes the weather has made since the game started (not saved) and the vanilla distance
//    index (0 near to 3 far) of the last one. Observed from the thunder schedule; no extra random draw.
//  - cloud targets: coverage, base height and thickness in metres, darkness and anvil, all 0 to 1 except the metres.
//    STAND-INS in W0: pure functions of storminess with the base and thickness of the vanilla layer; nothing reads
//    them yet. Stage W2 replaces the base height and the darkness with its own rules.
//
// Numbers marked RECALLED-VERIFY are from memory of Morrowind.ini and are named so that one edit changes them.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include <components/render/cloudvolumemath.hpp>

namespace Render::WeatherState
{
    enum class Precipitation : std::uint8_t
    {
        None = 0,
        Rain,
        Snow,
        Ash,
        Blight,
        Blizzard,
    };

    inline const char* precipitationName(Precipitation kind)
    {
        switch (kind)
        {
            case Precipitation::None:
                return "none";
            case Precipitation::Rain:
                return "rain";
            case Precipitation::Snow:
                return "snow";
            case Precipitation::Ash:
                return "ash";
            case Precipitation::Blight:
                return "blight";
            case Precipitation::Blizzard:
                return "blizzard";
        }
        return "none";
    }

    /// The drop count of the heaviest vanilla rain (the thunderstorm's `Weather_Thunderstorm_Max_Raindrops`).
    /// RECALLED-VERIFY.
    constexpr float heaviestRaindrops = 650.f;
    /// The thunder frequency of a vanilla thunderstorm (`Weather_Thunderstorm_Thunder_Frequency`). RECALLED-VERIFY.
    constexpr float thunderstormFrequency = 0.4f;
    /// The share of storminess that rain intensity gives without thunder, and the share the wind adds while it rains
    /// (or snows, or the ash falls): together at most 0.6.
    constexpr float intensityShare = 0.35f;
    constexpr float windShare = 0.25f;
    /// The most a wind speed counts for (the manager's wind speed is about 0 to 1 in vanilla).
    constexpr float maxWindSpeed = 4.f;
    /// The farthest vanilla thunder distance index.
    constexpr std::uint32_t farthestStrikeDistance = 3;

    /// What the weather manager hands in. Plain numbers only.
    struct Input
    {
        Precipitation kind = Precipitation::None;
        float precipitationAlpha = 0.f;
        int rainMaxRaindrops = 0;
        float thunderFrequency = 0.f;
        float windSpeed = 0.f;
        float windDirX = 0.f;
        float windDirY = 0.f;
        float windDirZ = 0.f;
        std::uint32_t strikeCounter = 0;
        std::uint32_t strikeDistance = 0;
    };

    struct CloudTargets
    {
        float coverage = 0.f;
        float baseMeters = CloudVolume::layerBaseMeters;
        float thicknessMeters = CloudVolume::layerTopMeters - CloudVolume::layerBaseMeters;
        float darkness = 0.f;
        float anvil = 0.f;
    };

    struct State
    {
        Precipitation kind = Precipitation::None;
        float intensity = 0.f;
        float windDir[3] = { CloudVolume::windDirection[0], CloudVolume::windDirection[1], 0.f };
        float windSpeed = 0.f;
        float storminess = 0.f;
        std::uint32_t strikeCounter = 0;
        std::uint32_t strikeDistance = 0;
        CloudTargets cloud;
    };

    inline float finiteOr(float value, float fallback)
    {
        return std::isfinite(value) ? value : fallback;
    }

    inline float saturate(float value)
    {
        return std::clamp(finiteOr(value, 0.f), 0.f, 1.f);
    }

    /// What falls, as a 0 to 1 strength, for a kind and the raw numbers. Rain counts its drops against the heaviest
    /// vanilla rain; the others are the alpha alone.
    inline float intensityOf(Precipitation kind, float alpha, int rainMaxRaindrops)
    {
        const float a = saturate(alpha);
        if (kind == Precipitation::None)
            return 0.f;
        if (kind != Precipitation::Rain)
            return a;
        const float drops = static_cast<float>(std::max(rainMaxRaindrops, 0));
        return a * saturate(drops / heaviestRaindrops);
    }

    /// The thunder part of storminess alone (0 to 1), also the anvil target.
    inline float thunderTerm(float thunderFrequency, float precipitationAlpha)
    {
        const float f = std::max(finiteOr(thunderFrequency, 0.f), 0.f);
        return saturate(f / thunderstormFrequency) * saturate(precipitationAlpha);
    }

    inline float storminessOf(float intensity, float windSpeed, float thunder)
    {
        const float i = saturate(intensity);
        const float w = saturate(windSpeed);
        return saturate(std::max(saturate(thunder), intensityShare * i + windShare * w * i));
    }

    /// The stand-in cloud targets for a storminess (see the file comment).
    inline CloudTargets cloudTargetsOf(float storminess, float thunder)
    {
        CloudTargets targets;
        const float s = saturate(storminess);
        targets.coverage = std::clamp(0.3f + 0.7f * s, 0.f, 1.f);
        targets.darkness = s;
        targets.anvil = saturate(thunder);
        return targets;
    }

    inline State derive(const Input& in)
    {
        State out;
        out.kind = in.kind;
        out.intensity = intensityOf(in.kind, in.precipitationAlpha, in.rainMaxRaindrops);
        out.windSpeed = std::clamp(finiteOr(in.windSpeed, 0.f), 0.f, maxWindSpeed);
        const float dx = finiteOr(in.windDirX, 0.f);
        const float dy = finiteOr(in.windDirY, 0.f);
        const float dz = finiteOr(in.windDirZ, 0.f);
        const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (length > 1e-6f && std::isfinite(length))
        {
            out.windDir[0] = dx / length;
            out.windDir[1] = dy / length;
            out.windDir[2] = dz / length;
        }
        const float thunder = thunderTerm(in.thunderFrequency, in.precipitationAlpha);
        out.storminess = storminessOf(out.intensity, out.windSpeed, thunder);
        out.strikeCounter = in.strikeCounter;
        out.strikeDistance = std::min(in.strikeDistance, farthestStrikeDistance);
        out.cloud = cloudTargetsOf(out.storminess, thunder);
        return out;
    }

    /// The wind as a vector (direction times speed).
    inline void windVector(const State& state, float out[3])
    {
        for (int i = 0; i < 3; ++i)
            out[i] = state.windDir[i] * state.windSpeed;
    }

    inline bool operator==(const State& a, const State& b)
    {
        return a.kind == b.kind && a.intensity == b.intensity && a.windDir[0] == b.windDir[0]
            && a.windDir[1] == b.windDir[1] && a.windDir[2] == b.windDir[2] && a.windSpeed == b.windSpeed
            && a.storminess == b.storminess && a.strikeCounter == b.strikeCounter
            && a.strikeDistance == b.strikeDistance && a.cloud.coverage == b.cloud.coverage
            && a.cloud.baseMeters == b.cloud.baseMeters && a.cloud.thicknessMeters == b.cloud.thicknessMeters
            && a.cloud.darkness == b.cloud.darkness && a.cloud.anvil == b.cloud.anvil;
    }
    inline bool operator!=(const State& a, const State& b)
    {
        return !(a == b);
    }

    /// Worth a log line: the kind or the strike counter changed, or intensity, storminess or wind speed moved by at
    /// least `step` since the state that was logged last.
    inline bool changedEnough(const State& logged, const State& now, float step = 0.05f)
    {
        return logged.kind != now.kind || logged.strikeCounter != now.strikeCounter
            || std::fabs(logged.intensity - now.intensity) >= step
            || std::fabs(logged.storminess - now.storminess) >= step
            || std::fabs(logged.windSpeed - now.windSpeed) >= step;
    }

    /// One line of text for the log (allocates: only used when `weather state debug` is on).
    inline std::string describe(const State& s)
    {
        auto f = [](float v) {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%.3f", static_cast<double>(v));
            return std::string(buffer);
        };
        std::string text = "kind=";
        text += precipitationName(s.kind);
        text += " intensity=" + f(s.intensity);
        text += " wind=(" + f(s.windDir[0]) + "," + f(s.windDir[1]) + "," + f(s.windDir[2]) + ")x" + f(s.windSpeed);
        text += " storminess=" + f(s.storminess);
        text += " strikes=" + std::to_string(s.strikeCounter) + " lastDistance=" + std::to_string(s.strikeDistance);
        text += " cloud{coverage=" + f(s.cloud.coverage) + " base=" + f(s.cloud.baseMeters) + "m thickness="
            + f(s.cloud.thicknessMeters) + "m darkness=" + f(s.cloud.darkness) + " anvil=" + f(s.cloud.anvil) + "}";
        return text;
    }
}

#endif
