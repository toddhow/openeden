#ifndef OPENEDEN_COMPONENTS_SETTINGS_WEATHERLOOK_H
#define OPENEDEN_COMPONENTS_SETTINGS_WEATHERLOOK_H

#include "categories.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace Settings
{
    // Task 0094, stage W6: `[Rendering] weather look` is a preset that picks the individual weather settings of stages
    // W1 to W5 (and the settings they need), the way `[Game] creativemotion preset` picks CreativeMotion's pieces.
    //
    //   vanilla   (the default) changes nothing: every setting keeps its own default, so the game is as before.
    //   enhanced  the look toddhow asked for: storm clouds, visible lightning, the better rain, smooth transitions,
    //             ash/blight/blizzard in the volumetric clouds and a rainbow after rain.
    //   dramatic  enhanced plus the volumetric storm haze, a heavier rain, high detail bolts and the thunder late by
    //             the distance.
    //
    // A preset only changes DEFAULTS (never the user's settings, so nothing is saved by it, as NeutralDefaults): a key
    // the user wrote in settings.cfg always wins, true or false, and so does a value another config folder's
    // settings.cfg gave (it counts as a changed default). The one place that calls it is Settings::Manager::load, after
    // the user's file is read and before the setting values are made.
    namespace WeatherLook
    {
        enum class Preset
        {
            Vanilla,
            Enhanced,
            Dramatic,
        };

        inline Preset parse(std::string_view text, bool* recognised = nullptr)
        {
            std::string name;
            for (char c : text)
                name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            const bool known = name == "vanilla" || name == "enhanced" || name == "dramatic";
            if (recognised != nullptr)
                *recognised = known;
            if (name == "enhanced")
                return Preset::Enhanced;
            if (name == "dramatic")
                return Preset::Dramatic;
            return Preset::Vanilla;
        }

        struct Entry
        {
            std::string_view mKey; // in [Rendering]
            std::string_view mEnhanced; // empty: the preset leaves the key alone
            std::string_view mDramatic;
        };

        // The first block is what the weather features need to show at all (they only work with hdr, atmosphere and the
        // volumetric clouds, and the lightning's own flash), the second the features themselves.
        inline constexpr Entry table[] = {
            { "hdr", "true", "true" },
            { "atmosphere", "true", "true" },
            { "volumetric clouds", "true", "true" },
            { "lightning", "true", "true" },
            { "volumetrics", "", "true" },
            { "weather smooth transitions", "true", "true" },
            { "storm clouds", "true", "true" },
            { "storm clouds ash", "true", "true" },
            { "storm haze", "", "true" },
            { "rain layers", "true", "true" },
            { "rain splashes", "true", "true" },
            { "rain wind direction", "true", "true" },
            { "rain strength", "", "1.3" },
            { "lightning clouds", "true", "true" },
            { "lightning bolts", "true", "true" },
            { "lightning bolt detail", "", "high" },
            { "lightning thunder delay", "", "true" },
            { "rainbow", "true", "true" },
        };

        inline std::string_view valueFor(const Entry& entry, Preset preset)
        {
            switch (preset)
            {
                case Preset::Enhanced:
                    return entry.mEnhanced;
                case Preset::Dramatic:
                    return entry.mDramatic;
                case Preset::Vanilla:
                    break;
            }
            return {};
        }

        /// The preset in force: the user's value, else the defaults' (another config folder may set it).
        inline Preset presetOf(const CategorySettingValueMap& defaults, const CategorySettingValueMap& user)
        {
            const auto key = std::make_pair(std::string_view("Rendering"), std::string_view("weather look"));
            if (const auto it = user.find(key); it != user.end())
                return parse(it->second);
            if (const auto it = defaults.find(key); it != defaults.end())
                return parse(it->second);
            return Preset::Vanilla;
        }

        /// Writes the preset's values into `defaults` (never into the user's settings) for every key the user did not
        /// write and no other config folder changed (`defaults` still holds the shipped value). Returns how many keys
        /// it set. `vanilla` returns 0 and touches nothing.
        inline std::size_t apply(CategorySettingValueMap& defaults, const CategorySettingValueMap& user,
            const CategorySettingValueMap& originalDefaults)
        {
            const Preset preset = presetOf(defaults, user);
            std::size_t changed = 0;
            for (const Entry& entry : table)
            {
                const std::string_view value = valueFor(entry, preset);
                if (value.empty())
                    continue;
                const auto key = std::make_pair(std::string_view("Rendering"), entry.mKey);
                if (user.contains(key))
                    continue;
                const auto now = defaults.find(key);
                const auto original = originalDefaults.find(key);
                if (now == defaults.end() || original == originalDefaults.end() || now->second != original->second)
                    continue;
                now->second = std::string(value);
                ++changed;
            }
            return changed;
        }
    }
}

#endif
