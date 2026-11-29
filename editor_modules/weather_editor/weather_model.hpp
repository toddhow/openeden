#pragma once

// The weather editor's data (task 0414, stage I2 of the Community Shaders parity plan): one weather as plain values,
// the engine's time-of-day rule ported, the file format, the importer for Morrowind's `fallback=Weather_...` lines and
// the W1 to W6 look settings. Pure: the SDK's weather structs (header only), the standard library, nlohmann/json in
// the .cpp and, for the derived state, components/render/weatherstate.hpp (header only). No Qt, no Studio type, no
// apps/openmw type.

#include <openeden/game/weather_source.hpp>

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace weather_editor
{
    using openeden::sdk::game::PerTimeOfDay;
    using openeden::sdk::game::WeatherColour;

    inline constexpr const char* kFormatId = "openeden.weather";
    inline constexpr const char* kFileExtension = ".weather.json";
    inline constexpr int kFormatVersion = 1;

    /// The four colour tables the engine blends by time of day (the names its transition windows are keyed by).
    enum ColourKind : std::size_t
    {
        Sky = 0,
        Fog = 1,
        Ambient = 2,
        Sun = 3,
        ColourKindCount = 4
    };
    const char* colourKindName(ColourKind kind); // "Sky", "Fog", "Ambient", "Sun" (the engine's own words)

    /// The four times of day, in the order of PerTimeOfDay.
    enum TimeOfDay : std::size_t
    {
        Sunrise = 0,
        Day = 1,
        Sunset = 2,
        Night = 3,
        TimeOfDayCount = 4
    };
    const char* timeOfDayName(TimeOfDay time); // "sunrise", "day", "sunset", "night"

    /// The window a table's blend starts before and ends after each sunrise and sunset, in hours.
    struct Transition
    {
        float preSunrise = 1.f, postSunrise = 1.f, preSunset = 1.f, postSunset = 1.f;
        friend bool operator==(const Transition&, const Transition&) = default;
    };

    /// The weather manager's clock (apps/openmw/mwworld/weather.cpp, `WeatherManager`'s constructor and
    /// `TimeOfDaySettings`). The defaults are Morrowind.ini's own numbers (the `Weather_*_Time` keys of a Morrowind
    /// openmw.cfg).
    struct Windows
    {
        float sunriseTime = 6.f, sunsetTime = 18.f, sunriseDuration = 2.f, sunsetDuration = 2.f;
        std::array<Transition, ColourKindCount> kinds{ { { .5f, 1.f, 1.5f, .5f }, { .5f, 1.f, 2.f, 1.f },
            { .5f, 2.f, 1.f, 1.25f }, { 0.f, 0.f, 1.f, 1.25f } } };
        friend bool operator==(const Windows&, const Windows&) = default;

        float nightStart() const { return sunsetTime + sunsetDuration; }
        float nightEnd() const { return sunriseTime; }
        float dayStart() const { return sunriseTime + sunriseDuration; }
        float dayEnd() const { return sunsetTime; }
    };

    /// What falls. Ash, blight and blizzard are what the engine's particle effect of the weather decides; here they are
    /// chosen by hand (the importer guesses them from the weather's name).
    enum class Kind
    {
        None,
        Rain,
        Snow,
        Ash,
        Blight,
        Blizzard
    };
    const char* kindName(Kind kind);
    bool parseKind(std::string_view text, Kind& out);

    struct Preset
    {
        std::string name;
        std::array<PerTimeOfDay<WeatherColour>, ColourKindCount> colours;
        PerTimeOfDay<float> fogDepth{ .5f, .5f, .5f, .5f };
        WeatherColour sunDiscSunset{ 1.f, 1.f, 1.f };
        float windSpeed = 0.f;
        float cloudSpeed = 1.f;
        float glareView = 1.f;
        float transitionDelta = 0.015f;
        float cloudsMaximumPercent = 1.f;
        Kind kind = Kind::None;
        int rainMaxRaindrops = 0; // Morrowind's Max_Raindrops (the heaviest vanilla rain is 650)
        float precipitationThreshold = 0.5f;
        float thunderFrequency = 0.f;
        float thunderThreshold = 0.f;
        Windows windows;
        /// Look settings (`[Rendering]` key to value text), only keys of lookSettings() with valid values.
        std::map<std::string, std::string> look;
        friend bool operator==(const Preset&, const Preset&) = default;
    };

    /// The engine's TimeOfDayInterpolator (weather.cpp, `getValue`): the value of a four-point table at a game hour
    /// (any real number; it is wrapped into 0..24 first) for the transition window of \a kind.
    float valueAtHour(const PerTimeOfDay<float>& table, float hour, const Windows& windows, ColourKind kind);
    WeatherColour colourAtHour(
        const PerTimeOfDay<WeatherColour>& table, float hour, const Windows& windows, ColourKind kind);
    /// The fog depth uses the "Fog" windows (weather.cpp, `mResult.mFogDepth`).
    float fogDepthAtHour(const Preset& preset, float hour);

    /// What the renderer would be told for this weather at full precipitation (Render::WeatherState::derive).
    struct Derived
    {
        float intensity = 0.f;
        float storminess = 0.f;
        float windSpeed = 0.f;
        float cloudCoverage = 0.f;
        float cloudDarkness = 0.f;
        float cloudAnvil = 0.f;
    };
    Derived derivedState(const Preset& preset);

    // ---- the file --------------------------------------------------------------------------------------------------
    /// Canonical text of a preset: fixed key order, shortest round-trip floats, one trailing newline. Reading it and
    /// writing it again gives the same bytes.
    std::string toJson(const Preset& preset);
    /// False with a located message ("/colours/sky/day: ...") for text that is not a valid preset: wrong format or
    /// version, a value that is not finite or out of its range, an unknown look key or a bad look value, text over
    /// 1 MiB. \a out is untouched on failure.
    bool fromJson(std::string_view text, Preset& out, std::string& error);

    // ---- the SDK's description -------------------------------------------------------------------------------------
    /// The fields both have. A description's sound, cloud layer, image space, ambient cube and volumetric parts have no
    /// place in a preset and are dropped. The windows are not part of a description: the caller supplies them.
    Preset fromDescription(const openeden::sdk::game::WeatherDescription& description, const Windows& windows);
    openeden::sdk::game::WeatherDescription toDescription(const Preset& preset);

    // ---- Morrowind's fallback lines --------------------------------------------------------------------------------
    /// The weather names a cfg holds colours for ("Clear", "Cloudy", ...), in order of first appearance.
    std::vector<std::string> fallbackWeatherNames(std::string_view cfgText);
    /// Builds a preset from `fallback=Weather_<name>_...` lines (and the `Weather_*_Time` clock lines when present) of
    /// an openmw.cfg's text. Keys the weather lacks keep the Preset defaults. Names are matched case-insensitively.
    /// False with \a error when the cfg holds no key of that weather.
    bool importFallback(std::string_view cfgText, std::string_view weatherName, Preset& out, std::string& error);

    // ---- the look settings (weather plan stages W1 to W6) ----------------------------------------------------------
    struct LookSetting
    {
        enum class Type
        {
            Bool,
            Float,
            Choice
        };
        std::string_view key; // [Rendering] key
        std::string_view label;
        Type type = Type::Bool;
        std::string_view defaultText; // the value in files/settings-default.cfg
        double min = 0.0, max = 1.0;
        std::vector<std::string_view> choices;
        std::string_view needs; // the settings it needs on ("" for none), for the panel's note
    };
    const std::vector<LookSetting>& lookSettings();
    const LookSetting* findLookSetting(std::string_view key);
    /// True when \a value is a valid text for the setting (a bool is "true"/"false", a float is finite and in range, a
    /// choice is one of its names).
    bool validLookValue(const LookSetting& setting, std::string_view value);
    /// The value the preset holds, or the setting's default.
    std::string lookValue(const Preset& preset, const LookSetting& setting);

    /// A settings.cfg fragment of the preset's look settings: a comment header, `[Rendering]` and one `key = value`
    /// line for each setting the preset holds, in catalogue order. A preset with none gives the header and section
    /// only.
    std::string settingsFragment(const Preset& preset);
}
