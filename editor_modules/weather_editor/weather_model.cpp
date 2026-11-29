#include "weather_model.hpp"

#include <components/render/weatherstate.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>

namespace weather_editor
{
    namespace
    {
        using Json = nlohmann::ordered_json;

        constexpr std::size_t kMaxFileBytes = 1024 * 1024;
        constexpr std::size_t kMaxNameLength = 64;

        const char* const kColourKindNames[ColourKindCount] = { "Sky", "Fog", "Ambient", "Sun" };
        const char* const kTimeNames[TimeOfDayCount] = { "sunrise", "day", "sunset", "night" };
        const char* const kKindNames[] = { "none", "rain", "snow", "ash", "blight", "blizzard" };

        std::string lower(std::string_view text)
        {
            std::string out(text);
            for (char& c : out)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            return out;
        }

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r'))
                text.remove_prefix(1);
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
                text.remove_suffix(1);
            return text;
        }

        /// The whole text as a finite float, or nothing.
        std::optional<float> parseFloat(std::string_view text)
        {
            text = trim(text);
            if (text.empty())
                return std::nullopt;
            float value = 0.f;
            const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
            if (result.ec != std::errc() || result.ptr != text.data() + text.size() || !std::isfinite(value))
                return std::nullopt;
            return value;
        }

        // ---- the time-of-day rule (apps/openmw/mwworld/weather.cpp, TimeOfDayInterpolator::getValue) ---------------

        template <class T, class Lerp>
        T blendAtHour(const PerTimeOfDay<T>& table, float hour, const Windows& windows, ColourKind kind, Lerp lerp)
        {
            if (!std::isfinite(hour))
                return table.night;
            hour = std::fmod(hour, 24.f);
            if (hour < 0.f)
                hour += 24.f;
            const Transition t = windows.kinds[kind];
            const float nightStart = windows.nightStart();
            const float nightEnd = windows.nightEnd();
            const float dayStart = windows.dayStart();
            const float dayEnd = windows.dayEnd();

            if (hour < nightEnd - t.preSunrise || hour > nightStart + t.postSunset)
                return table.night;
            if (hour >= nightEnd - t.preSunrise && hour <= dayStart + t.postSunrise)
            {
                const float duration = dayStart + t.postSunrise - nightEnd + t.preSunrise;
                const float middle = nightEnd - t.preSunrise + duration / 2.f;
                if (hour <= middle)
                {
                    const float factor = duration > 0.f ? (middle - hour) / duration * 2.f : 0.f;
                    return lerp(table.sunrise, table.night, factor);
                }
                const float factor = duration > 0.f ? (hour - middle) / duration * 2.f : 1.f;
                return lerp(table.sunrise, table.day, factor);
            }
            if (hour > dayStart + t.postSunrise && hour < dayEnd - t.preSunset)
                return table.day;
            if (hour >= dayEnd - t.preSunset && hour <= nightStart + t.postSunset)
            {
                const float duration = nightStart + t.postSunset - dayEnd + t.preSunset;
                const float middle = dayEnd - t.preSunset + duration / 2.f;
                if (hour <= middle)
                {
                    const float factor = duration > 0.f ? (middle - hour) / duration * 2.f : 0.f;
                    return lerp(table.sunset, table.day, factor);
                }
                const float factor = duration > 0.f ? (hour - middle) / duration * 2.f : 1.f;
                return lerp(table.sunset, table.night, factor);
            }
            return table.night;
        }

        float lerpFloat(float x, float y, float f)
        {
            return x * (1.f - f) + y * f;
        }

        WeatherColour lerpColour(const WeatherColour& x, const WeatherColour& y, float f)
        {
            return { lerpFloat(x.r, y.r, f), lerpFloat(x.g, y.g, f), lerpFloat(x.b, y.b, f) };
        }

        // ---- the file
        // ------------------------------------------------------------------------------------------------

        /// The shortest text that reads back as the same float, as a double (so nlohmann writes it shortest too).
        double shortest(float value)
        {
            if (!std::isfinite(value))
                return 0.0;
            char buffer[48];
            const auto result = std::to_chars(buffer, buffer + sizeof(buffer) - 1, value);
            *result.ptr = '\0';
            return std::strtod(buffer, nullptr);
        }

        Json colourJson(const WeatherColour& c)
        {
            Json out = Json::object();
            out["r"] = shortest(c.r);
            out["g"] = shortest(c.g);
            out["b"] = shortest(c.b);
            return out;
        }

        template <class T, class Make>
        Json perTime(const PerTimeOfDay<T>& table, Make make)
        {
            Json out = Json::object();
            out[kTimeNames[Sunrise]] = make(table.sunrise);
            out[kTimeNames[Day]] = make(table.day);
            out[kTimeNames[Sunset]] = make(table.sunset);
            out[kTimeNames[Night]] = make(table.night);
            return out;
        }

        struct Reader
        {
            std::string error;
            bool failed() const { return !error.empty(); }
            void fail(const std::string& place, const std::string& message)
            {
                if (error.empty())
                    error = place + ": " + message;
            }

            const Json* member(const Json& object, const char* key, const std::string& place)
            {
                if (!object.is_object())
                {
                    fail(place, "expected an object");
                    return nullptr;
                }
                const auto it = object.find(key);
                if (it == object.end())
                {
                    fail(place + "/" + key, "missing");
                    return nullptr;
                }
                return &*it;
            }

            float number(const Json& object, const char* key, const std::string& place, double lo, double hi)
            {
                const Json* value = member(object, key, place);
                if (value == nullptr)
                    return 0.f;
                if (!value->is_number())
                {
                    fail(place + "/" + key, "expected a number");
                    return 0.f;
                }
                const double d = value->get<double>();
                if (!std::isfinite(d) || d < lo || d > hi)
                {
                    fail(place + "/" + key,
                        "expected a number from " + std::to_string(lo) + " to " + std::to_string(hi));
                    return 0.f;
                }
                return static_cast<float>(d);
            }

            WeatherColour colour(const Json& object, const char* key, const std::string& place)
            {
                const Json* value = member(object, key, place);
                if (value == nullptr)
                    return {};
                const std::string here = place + "/" + key;
                WeatherColour c;
                c.r = number(*value, "r", here, 0.0, 1.0);
                c.g = number(*value, "g", here, 0.0, 1.0);
                c.b = number(*value, "b", here, 0.0, 1.0);
                return c;
            }

            PerTimeOfDay<WeatherColour> colours(const Json& object, const char* key, const std::string& place)
            {
                PerTimeOfDay<WeatherColour> out;
                const Json* value = member(object, key, place);
                if (value == nullptr)
                    return out;
                const std::string here = place + "/" + key;
                out.sunrise = colour(*value, kTimeNames[Sunrise], here);
                out.day = colour(*value, kTimeNames[Day], here);
                out.sunset = colour(*value, kTimeNames[Sunset], here);
                out.night = colour(*value, kTimeNames[Night], here);
                return out;
            }
        };

        constexpr double kMaxWind = 4.0;
        constexpr double kMaxFog = 4.0;
    }

    const char* colourKindName(ColourKind kind)
    {
        return kind < ColourKindCount ? kColourKindNames[kind] : "";
    }

    const char* timeOfDayName(TimeOfDay time)
    {
        return time < TimeOfDayCount ? kTimeNames[time] : "";
    }

    const char* kindName(Kind kind)
    {
        const auto index = static_cast<std::size_t>(kind);
        return index < std::size(kKindNames) ? kKindNames[index] : "none";
    }

    bool parseKind(std::string_view text, Kind& out)
    {
        for (std::size_t i = 0; i < std::size(kKindNames); ++i)
            if (text == kKindNames[i])
            {
                out = static_cast<Kind>(i);
                return true;
            }
        return false;
    }

    float valueAtHour(const PerTimeOfDay<float>& table, float hour, const Windows& windows, ColourKind kind)
    {
        return blendAtHour(table, hour, windows, kind, lerpFloat);
    }

    WeatherColour colourAtHour(
        const PerTimeOfDay<WeatherColour>& table, float hour, const Windows& windows, ColourKind kind)
    {
        return blendAtHour(table, hour, windows, kind, lerpColour);
    }

    float fogDepthAtHour(const Preset& preset, float hour)
    {
        return valueAtHour(preset.fogDepth, hour, preset.windows, Fog);
    }

    Derived derivedState(const Preset& preset)
    {
        using Render::WeatherState::Precipitation;
        Render::WeatherState::Input in;
        switch (preset.kind)
        {
            case Kind::Rain:
                in.kind = Precipitation::Rain;
                break;
            case Kind::Snow:
                in.kind = Precipitation::Snow;
                break;
            case Kind::Ash:
                in.kind = Precipitation::Ash;
                break;
            case Kind::Blight:
                in.kind = Precipitation::Blight;
                break;
            case Kind::Blizzard:
                in.kind = Precipitation::Blizzard;
                break;
            case Kind::None:
                break;
        }
        in.precipitationAlpha = preset.kind == Kind::None ? 0.f : 1.f;
        in.rainMaxRaindrops = preset.rainMaxRaindrops;
        in.thunderFrequency = preset.thunderFrequency;
        in.windSpeed = preset.windSpeed;
        const Render::WeatherState::State s = Render::WeatherState::derive(in);
        Derived out;
        out.intensity = s.intensity;
        out.storminess = s.storminess;
        out.windSpeed = s.windSpeed;
        out.cloudCoverage = s.cloud.coverage;
        out.cloudDarkness = s.cloud.darkness;
        out.cloudAnvil = s.cloud.anvil;
        return out;
    }

    std::string toJson(const Preset& preset)
    {
        Json root = Json::object();
        root["format"] = kFormatId;
        root["version"] = kFormatVersion;
        root["name"] = preset.name;
        Json colours = Json::object();
        for (std::size_t k = 0; k < ColourKindCount; ++k)
            colours[lower(kColourKindNames[k])] = perTime(preset.colours[k], colourJson);
        root["colours"] = std::move(colours);
        root["fogDepth"] = perTime(preset.fogDepth, [](float v) { return shortest(v); });
        root["sunDiscSunset"] = colourJson(preset.sunDiscSunset);
        root["windSpeed"] = shortest(preset.windSpeed);
        root["cloudSpeed"] = shortest(preset.cloudSpeed);
        root["glareView"] = shortest(preset.glareView);
        root["transitionDelta"] = shortest(preset.transitionDelta);
        root["cloudsMaximumPercent"] = shortest(preset.cloudsMaximumPercent);
        root["kind"] = kindName(preset.kind);
        root["rainMaxRaindrops"] = preset.rainMaxRaindrops;
        root["precipitationThreshold"] = shortest(preset.precipitationThreshold);
        root["thunderFrequency"] = shortest(preset.thunderFrequency);
        root["thunderThreshold"] = shortest(preset.thunderThreshold);
        Json windows = Json::object();
        windows["sunriseTime"] = shortest(preset.windows.sunriseTime);
        windows["sunsetTime"] = shortest(preset.windows.sunsetTime);
        windows["sunriseDuration"] = shortest(preset.windows.sunriseDuration);
        windows["sunsetDuration"] = shortest(preset.windows.sunsetDuration);
        Json transitions = Json::object();
        for (std::size_t k = 0; k < ColourKindCount; ++k)
        {
            const Transition& t = preset.windows.kinds[k];
            Json four = Json::array();
            for (float v : { t.preSunrise, t.postSunrise, t.preSunset, t.postSunset })
                four.push_back(shortest(v));
            transitions[lower(kColourKindNames[k])] = std::move(four);
        }
        windows["transitions"] = std::move(transitions);
        root["windows"] = std::move(windows);
        Json look = Json::object();
        for (const LookSetting& setting : lookSettings()) // catalogue order, never the map's
        {
            const auto it = preset.look.find(std::string(setting.key));
            if (it != preset.look.end())
                look[std::string(setting.key)] = it->second;
        }
        root["look"] = std::move(look);
        return root.dump(2) + "\n";
    }

    bool fromJson(std::string_view text, Preset& out, std::string& error)
    {
        if (text.empty() || text.size() > kMaxFileBytes)
        {
            error = text.empty() ? ": empty file" : ": file over 1 MiB";
            return false;
        }
        const Json root = Json::parse(text.begin(), text.end(), nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            error = ": not a JSON object";
            return false;
        }
        Reader r;
        if (!root.contains("format") || !root["format"].is_string() || root["format"].get<std::string>() != kFormatId)
            r.fail("/format", std::string("expected \"") + kFormatId + "\"");
        else if (!root.contains("version") || !root["version"].is_number_integer()
            || root["version"].get<long long>() != kFormatVersion)
            r.fail("/version", "expected " + std::to_string(kFormatVersion));
        for (const auto& [key, value] : root.items())
        {
            static const char* const known[]
                = { "format", "version", "name", "colours", "fogDepth", "sunDiscSunset", "windSpeed", "cloudSpeed",
                      "glareView", "transitionDelta", "cloudsMaximumPercent", "kind", "rainMaxRaindrops",
                      "precipitationThreshold", "thunderFrequency", "thunderThreshold", "windows", "look" };
            if (std::find(std::begin(known), std::end(known), key) == std::end(known))
                r.fail("/" + key, "unknown key");
        }
        Preset p;
        if (!r.failed())
        {
            if (const Json* name = r.member(root, "name", ""))
            {
                if (!name->is_string() || name->get<std::string>().empty()
                    || name->get<std::string>().size() > kMaxNameLength)
                    r.fail("/name", "expected a text of 1 to 64 characters");
                else
                {
                    p.name = name->get<std::string>();
                    for (char c : p.name)
                        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
                            r.fail("/name", "control character");
                }
            }
        }
        if (!r.failed())
        {
            if (const Json* colours = r.member(root, "colours", ""))
                for (std::size_t k = 0; k < ColourKindCount; ++k)
                    p.colours[k] = r.colours(*colours, lower(kColourKindNames[k]).c_str(), "/colours");
            if (const Json* fog = r.member(root, "fogDepth", ""))
            {
                p.fogDepth.sunrise = r.number(*fog, "sunrise", "/fogDepth", 0.0, kMaxFog);
                p.fogDepth.day = r.number(*fog, "day", "/fogDepth", 0.0, kMaxFog);
                p.fogDepth.sunset = r.number(*fog, "sunset", "/fogDepth", 0.0, kMaxFog);
                p.fogDepth.night = r.number(*fog, "night", "/fogDepth", 0.0, kMaxFog);
            }
            p.sunDiscSunset = r.colour(root, "sunDiscSunset", "");
            p.windSpeed = r.number(root, "windSpeed", "", 0.0, kMaxWind);
            p.cloudSpeed = r.number(root, "cloudSpeed", "", 0.0, 20.0);
            p.glareView = r.number(root, "glareView", "", 0.0, 1.0);
            p.transitionDelta = r.number(root, "transitionDelta", "", 0.0, 1.0);
            p.cloudsMaximumPercent = r.number(root, "cloudsMaximumPercent", "", 0.0, 1.0);
            if (const Json* kind = r.member(root, "kind", ""))
                if (!kind->is_string() || !parseKind(kind->get<std::string>(), p.kind))
                    r.fail("/kind", "expected none, rain, snow, ash, blight or blizzard");
            p.rainMaxRaindrops = static_cast<int>(r.number(root, "rainMaxRaindrops", "", 0.0, 100000.0));
            p.precipitationThreshold = r.number(root, "precipitationThreshold", "", 0.0, 1.0);
            p.thunderFrequency = r.number(root, "thunderFrequency", "", 0.0, 10.0);
            p.thunderThreshold = r.number(root, "thunderThreshold", "", 0.0, 1.0);
            if (const Json* w = r.member(root, "windows", ""))
            {
                p.windows.sunriseTime = r.number(*w, "sunriseTime", "/windows", 0.0, 24.0);
                p.windows.sunsetTime = r.number(*w, "sunsetTime", "/windows", 0.0, 24.0);
                p.windows.sunriseDuration = r.number(*w, "sunriseDuration", "/windows", 0.0, 12.0);
                p.windows.sunsetDuration = r.number(*w, "sunsetDuration", "/windows", 0.0, 12.0);
                if (const Json* transitions = r.member(*w, "transitions", "/windows"))
                    for (std::size_t k = 0; k < ColourKindCount; ++k)
                    {
                        const std::string key = lower(kColourKindNames[k]);
                        const Json* four = r.member(*transitions, key.c_str(), "/windows/transitions");
                        if (four == nullptr)
                            break;
                        if (!four->is_array() || four->size() != 4)
                        {
                            r.fail("/windows/transitions/" + key, "expected four numbers");
                            break;
                        }
                        float v[4];
                        for (std::size_t i = 0; i < 4; ++i)
                        {
                            const Json& item = (*four)[i];
                            const double d = item.is_number() ? item.get<double>() : -1.0;
                            if (!(d >= 0.0 && d <= 12.0))
                            {
                                r.fail("/windows/transitions/" + key + "/" + std::to_string(i),
                                    "expected a number from 0 to 12");
                                break;
                            }
                            v[i] = static_cast<float>(d);
                        }
                        p.windows.kinds[k] = { v[0], v[1], v[2], v[3] };
                    }
            }
            if (const Json* look = r.member(root, "look", ""))
            {
                if (!look->is_object())
                    r.fail("/look", "expected an object");
                else
                    for (const auto& [key, value] : look->items())
                    {
                        const LookSetting* setting = findLookSetting(key);
                        if (setting == nullptr)
                            r.fail("/look/" + key, "unknown look setting '" + key + "'");
                        else if (!value.is_string() || !validLookValue(*setting, value.get<std::string>()))
                            r.fail("/look/" + key, "not a valid value for '" + key + "'");
                        else
                            p.look[key] = value.get<std::string>();
                    }
            }
        }
        if (r.failed())
        {
            error = r.error;
            return false;
        }
        out = std::move(p);
        error.clear();
        return true;
    }

    Preset fromDescription(const openeden::sdk::game::WeatherDescription& d, const Windows& windows)
    {
        Preset p;
        p.name = d.editorId;
        p.colours[Sky] = d.sky;
        p.colours[Fog] = d.fog;
        p.colours[Ambient] = d.ambient;
        p.colours[Sun] = d.sun;
        p.fogDepth = d.fogDepth;
        p.sunDiscSunset = d.sunDiscSunset;
        p.windSpeed = d.windSpeed;
        p.cloudSpeed = d.cloudSpeed;
        p.glareView = d.glareView;
        p.transitionDelta = d.transitionDelta;
        p.cloudsMaximumPercent = d.cloudsMaximumPercent;
        p.kind = d.precipitation == openeden::sdk::game::Precipitation::Rain
            ? Kind::Rain
            : (d.precipitation == openeden::sdk::game::Precipitation::Snow ? Kind::Snow : Kind::None);
        p.precipitationThreshold = d.precipitationThreshold;
        p.thunderFrequency = d.thunderFrequency;
        p.thunderThreshold = d.thunderThreshold;
        p.windows = windows;
        return p;
    }

    openeden::sdk::game::WeatherDescription toDescription(const Preset& p)
    {
        openeden::sdk::game::WeatherDescription d;
        d.editorId = p.name;
        d.sky = p.colours[Sky];
        d.fog = p.colours[Fog];
        d.ambient = p.colours[Ambient];
        d.sun = p.colours[Sun];
        d.fogDepth = p.fogDepth;
        d.sunDiscSunset = p.sunDiscSunset;
        d.windSpeed = p.windSpeed;
        d.cloudSpeed = p.cloudSpeed;
        d.glareView = p.glareView;
        d.transitionDelta = p.transitionDelta;
        d.cloudsMaximumPercent = p.cloudsMaximumPercent;
        d.storm = p.kind == Kind::Ash || p.kind == Kind::Blight;
        d.precipitation = p.kind == Kind::Rain ? openeden::sdk::game::Precipitation::Rain
            : p.kind == Kind::Snow             ? openeden::sdk::game::Precipitation::Snow
                                               : openeden::sdk::game::Precipitation::None;
        d.precipitationThreshold = p.precipitationThreshold;
        d.thunderFrequency = p.thunderFrequency;
        d.thunderThreshold = p.thunderThreshold;
        return d;
    }

    // ---- Morrowind's fallback lines
    // ----------------------------------------------------------------------------------

    namespace
    {
        struct Line
        {
            std::string key;
            std::string value;
        };

        std::vector<Line> fallbackLines(std::string_view text)
        {
            std::vector<Line> out;
            std::size_t pos = 0;
            while (pos <= text.size())
            {
                std::size_t end = text.find('\n', pos);
                if (end == std::string_view::npos)
                    end = text.size();
                std::string_view line = trim(text.substr(pos, end - pos));
                pos = end + 1;
                constexpr std::string_view prefix = "fallback=";
                if (line.size() <= prefix.size() || lower(line.substr(0, prefix.size())) != prefix)
                    continue;
                line.remove_prefix(prefix.size());
                const std::size_t comma = line.find(',');
                if (comma == std::string_view::npos)
                    continue;
                out.push_back({ std::string(trim(line.substr(0, comma))), std::string(trim(line.substr(comma + 1))) });
            }
            return out;
        }

        /// "Weather_<Name>_<rest>" with a rest a weather has: the name, else empty.
        std::string weatherNameOf(const std::string& key)
        {
            static const char* const rests[] = { "sky_sunrise_color", "sky_day_color", "sky_sunset_color",
                "sky_night_color", "fog_sunrise_color", "fog_day_color", "fog_sunset_color", "fog_night_color",
                "ambient_sunrise_color", "ambient_day_color", "ambient_sunset_color", "ambient_night_color",
                "sun_sunrise_color", "sun_day_color", "sun_sunset_color", "sun_night_color", "sun_disc_sunset_color",
                "land_fog_day_depth", "land_fog_night_depth", "wind_speed", "cloud_speed", "glare_view",
                "clouds_maximum_percent", "transition_delta", "using_precip", "max_raindrops", "rain_threshold",
                "thunder_frequency", "thunder_threshold", "cloud_texture" };
            constexpr std::string_view prefix = "weather_";
            if (key.size() <= prefix.size() || lower(key.substr(0, prefix.size())) != prefix)
                return {};
            const std::size_t underscore = key.find('_', prefix.size());
            if (underscore == std::string::npos || underscore == prefix.size())
                return {};
            const std::string rest = lower(key.substr(underscore + 1));
            for (const char* known : rests)
                if (rest == known)
                    return key.substr(prefix.size(), underscore - prefix.size());
            return {};
        }

        std::optional<WeatherColour> parseColour(const std::string& text)
        {
            float v[3];
            std::size_t at = 0;
            for (int i = 0; i < 3; ++i)
            {
                const std::size_t comma = text.find(',', at);
                if ((comma == std::string::npos) != (i == 2))
                    return std::nullopt;
                const auto number = parseFloat(std::string_view(text).substr(at, comma - at));
                if (!number)
                    return std::nullopt;
                v[i] = std::clamp(*number / 255.f, 0.f, 1.f);
                at = comma + 1;
            }
            return WeatherColour{ v[0], v[1], v[2] };
        }
    }

    std::vector<std::string> fallbackWeatherNames(std::string_view cfgText)
    {
        std::vector<std::string> names;
        for (const Line& line : fallbackLines(cfgText))
        {
            const std::string name = weatherNameOf(line.key);
            if (name.empty())
                continue;
            const std::string folded = lower(name);
            const bool seen = std::any_of(
                names.begin(), names.end(), [&](const std::string& existing) { return lower(existing) == folded; });
            if (!seen)
                names.push_back(name);
        }
        return names;
    }

    bool importFallback(std::string_view cfgText, std::string_view weatherName, Preset& out, std::string& error)
    {
        if (weatherName.empty())
        {
            error = "no weather name given";
            return false;
        }
        const std::string wanted = lower(weatherName);
        Preset p;
        bool found = false;
        const auto lines = fallbackLines(cfgText);

        // The weather's own keys.
        for (const Line& line : lines)
        {
            const std::string name = weatherNameOf(line.key);
            if (name.empty() || lower(name) != wanted)
                continue;
            if (!found)
                p.name = name;
            found = true;
            const std::string rest = lower(line.key.substr(8 + name.size() + 1));
            // Every number is cut to the range the file format accepts, so what is imported can always be saved
            // and opened again.
            const auto assignFloat = [&](float& target, float lo, float hi) {
                if (const auto v = parseFloat(line.value))
                    target = std::clamp(*v, lo, hi);
            };
            static const char* const kinds[] = { "sky", "fog", "ambient", "sun" };
            static const char* const times[] = { "sunrise", "day", "sunset", "night" };
            bool done = false;
            for (std::size_t k = 0; k < ColourKindCount && !done; ++k)
                for (std::size_t t = 0; t < TimeOfDayCount && !done; ++t)
                    if (rest == std::string(kinds[k]) + "_" + times[t] + "_color")
                    {
                        done = true;
                        if (const auto c = parseColour(line.value))
                        {
                            WeatherColour* tableEntry = t == Sunrise ? &p.colours[k].sunrise
                                : t == Day                           ? &p.colours[k].day
                                : t == Sunset                        ? &p.colours[k].sunset
                                                                     : &p.colours[k].night;
                            *tableEntry = *c;
                        }
                    }
            if (done)
                continue;
            if (rest == "sun_disc_sunset_color")
            {
                if (const auto c = parseColour(line.value))
                    p.sunDiscSunset = *c;
            }
            else if (rest == "land_fog_day_depth")
            {
                if (const auto v = parseFloat(line.value))
                    p.fogDepth.sunrise = p.fogDepth.day = p.fogDepth.sunset = std::clamp(*v, 0.f, 4.f);
            }
            else if (rest == "land_fog_night_depth")
            {
                if (const auto v = parseFloat(line.value))
                    p.fogDepth.night = std::clamp(*v, 0.f, 4.f);
            }
            else if (rest == "wind_speed")
                assignFloat(p.windSpeed, 0.f, 4.f);
            else if (rest == "cloud_speed")
                assignFloat(p.cloudSpeed, 0.f, 20.f);
            else if (rest == "glare_view")
                assignFloat(p.glareView, 0.f, 1.f);
            else if (rest == "clouds_maximum_percent")
                assignFloat(p.cloudsMaximumPercent, 0.f, 1.f);
            else if (rest == "transition_delta")
                assignFloat(p.transitionDelta, 0.f, 1.f);
            else if (rest == "rain_threshold")
                assignFloat(p.precipitationThreshold, 0.f, 1.f);
            else if (rest == "thunder_frequency")
                assignFloat(p.thunderFrequency, 0.f, 10.f);
            else if (rest == "thunder_threshold")
                assignFloat(p.thunderThreshold, 0.f, 1.f);
            else if (rest == "max_raindrops")
            {
                if (const auto v = parseFloat(line.value))
                    p.rainMaxRaindrops = static_cast<int>(std::clamp(*v, 0.f, 100000.f));
            }
        }
        if (!found)
        {
            error = "the cfg has no fallback=Weather_" + std::string(weatherName) + "_... lines";
            return false;
        }
        if (p.name.size() > kMaxNameLength)
        {
            error = "the weather name is longer than " + std::to_string(kMaxNameLength) + " characters";
            return false;
        }

        // What falls: by name for the storms, else by Using_Precip.
        if (wanted == "ashstorm")
            p.kind = Kind::Ash;
        else if (wanted == "blight")
            p.kind = Kind::Blight;
        else if (wanted == "blizzard")
            p.kind = Kind::Blizzard;
        else if (wanted == "snow")
            p.kind = Kind::Snow;
        else
            for (const Line& line : lines)
                if (weatherNameOf(line.key).size() > 0 && lower(weatherNameOf(line.key)) == wanted
                    && lower(line.key.substr(8 + wanted.size() + 1)) == "using_precip")
                    if (const auto v = parseFloat(line.value))
                        p.kind = *v != 0.f ? Kind::Rain : Kind::None;

        // The clock, from the keys every weather shares.
        for (const Line& line : lines)
        {
            const std::string key = lower(line.key);
            const auto v = parseFloat(line.value);
            if (!v)
                continue;
            if (key == "weather_sunrise_time")
                p.windows.sunriseTime = std::clamp(*v, 0.f, 24.f);
            else if (key == "weather_sunset_time")
                p.windows.sunsetTime = std::clamp(*v, 0.f, 24.f);
            else if (key == "weather_sunrise_duration")
                p.windows.sunriseDuration = std::clamp(*v, 0.f, 12.f);
            else if (key == "weather_sunset_duration")
                p.windows.sunsetDuration = std::clamp(*v, 0.f, 12.f);
            else
                for (std::size_t k = 0; k < ColourKindCount; ++k)
                {
                    const std::string base = "weather_" + lower(kColourKindNames[k]) + "_";
                    Transition& t = p.windows.kinds[k];
                    const float c = std::clamp(*v, 0.f, 12.f);
                    if (key == base + "pre-sunrise_time")
                        t.preSunrise = c;
                    else if (key == base + "post-sunrise_time")
                        t.postSunrise = c;
                    else if (key == base + "pre-sunset_time")
                        t.preSunset = c;
                    else if (key == base + "post-sunset_time")
                        t.postSunset = c;
                }
        }
        out = std::move(p);
        error.clear();
        return true;
    }

    // ---- the look settings -----------------------------------------------------------------------------------------

    const std::vector<LookSetting>& lookSettings()
    {
        using T = LookSetting::Type;
        static const std::vector<LookSetting> table = {
            { "weather look", "Weather look preset", T::Choice, "vanilla", 0, 0, { "vanilla", "enhanced", "dramatic" },
                "restart" },
            { "weather smooth transitions", "Smooth weather transitions", T::Bool, "false", 0, 0, {}, "" },
            { "rain layers", "Rain: near and far drops", T::Bool, "false", 0, 0, {}, "" },
            { "rain splashes", "Rain: splashes on the ground", T::Bool, "false", 0, 0, {}, "" },
            { "rain wind direction", "Rain: lean with the wind", T::Bool, "false", 0, 0, {}, "" },
            { "rain strength", "Rain strength", T::Float, "1.0", 0, 2, {}, "" },
            { "rain quality", "Rain quality", T::Choice, "medium", 0, 0, { "low", "medium", "high" }, "" },
            { "storm clouds", "Storm clouds", T::Bool, "false", 0, 0, {}, "volumetric clouds" },
            { "storm clouds anvil", "Storm clouds: anvil top", T::Bool, "true", 0, 0, {}, "storm clouds" },
            { "storm clouds strength", "Storm clouds strength", T::Float, "1.0", 0, 1, {}, "storm clouds" },
            { "storm clouds ash", "Ash, blight and blizzard clouds", T::Bool, "false", 0, 0, {}, "volumetric clouds" },
            { "storm haze", "Storm haze", T::Bool, "false", 0, 0, {}, "volumetrics" },
            { "lightning", "Lightning flash", T::Bool, "false", 0, 0, {}, "hdr" },
            { "lightning strength", "Lightning strength", T::Float, "0.7", 0, 2, {}, "lightning" },
            { "lightning clouds", "Lightning: cloud glow", T::Bool, "false", 0, 0, {}, "lightning, volumetric clouds" },
            { "lightning bolts", "Lightning: bolts", T::Bool, "false", 0, 0, {}, "lightning" },
            { "lightning bolt detail", "Lightning bolt detail", T::Choice, "medium", 0, 0, { "low", "medium", "high" },
                "lightning bolts" },
            { "lightning thunder delay", "Thunder delayed by distance", T::Bool, "false", 0, 0, {}, "" },
            { "rainbow", "Rainbow after rain", T::Bool, "false", 0, 0, {}, "hdr, atmosphere" },
            { "rainbow intensity", "Rainbow intensity", T::Float, "1", 0, 2, {}, "rainbow" },
        };
        return table;
    }

    const LookSetting* findLookSetting(std::string_view key)
    {
        for (const LookSetting& s : lookSettings())
            if (s.key == key)
                return &s;
        return nullptr;
    }

    bool validLookValue(const LookSetting& setting, std::string_view value)
    {
        switch (setting.type)
        {
            case LookSetting::Type::Bool:
                return value == "true" || value == "false";
            case LookSetting::Type::Float:
            {
                // The whole text, no sign other than a leading minus, no space: what settings.cfg would read.
                if (value.empty() || value.front() == ' ' || value.back() == ' ')
                    return false;
                const auto v = parseFloat(value);
                return v && *v >= setting.min && *v <= setting.max;
            }
            case LookSetting::Type::Choice:
                return std::find(setting.choices.begin(), setting.choices.end(), value) != setting.choices.end();
        }
        return false;
    }

    std::string lookValue(const Preset& preset, const LookSetting& setting)
    {
        const auto it = preset.look.find(std::string(setting.key));
        return it != preset.look.end() ? it->second : std::string(setting.defaultText);
    }

    std::string settingsFragment(const Preset& preset)
    {
        std::string safe;
        for (char c : preset.name)
            safe += static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? '?' : c;
        std::string text = "# Weather look settings of the preset '" + safe
            + "' (Eden Studio, task 0414). Copy the lines you want into settings.cfg.\n[Rendering]\n";
        for (const LookSetting& setting : lookSettings())
        {
            const auto it = preset.look.find(std::string(setting.key));
            if (it != preset.look.end() && validLookValue(setting, it->second))
                text += std::string(setting.key) + " = " + it->second + "\n";
        }
        return text;
    }
}
