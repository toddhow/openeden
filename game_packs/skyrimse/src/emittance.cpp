#include <game_skyrimse/emittance.hpp>

#include <algorithm>
#include <cmath>

namespace game_skyrimse::emittance
{
    namespace
    {
        std::array<float, 3> toFloat(const Rgba8& c)
        {
            return { c.r / 255.f, c.g / 255.f, c.b / 255.f };
        }

        std::array<float, 3> mix(const std::array<float, 3>& a, const std::array<float, 3>& b, float t)
        {
            return { a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t };
        }

        // From `before` at `begin` through `own` at the window's middle to `after` at `end`.
        std::array<float, 3> across(const std::array<float, 3>& before, const std::array<float, 3>& own,
            const std::array<float, 3>& after, float begin, float end, float hour)
        {
            const float middle = 0.5f * (begin + end);
            if (hour < middle)
                return mix(before, own, middle > begin ? (hour - begin) / (middle - begin) : 1.f);
            return mix(own, after, end > middle ? (hour - middle) / (end - middle) : 1.f);
        }
    }

    std::array<float, 3> timeOfDayColour(const std::array<Rgba8, WeatherConstants::kTimesOfDay>& colours,
        const openeden::sdk::game::TimeOfDayDescription& hours, float hour)
    {
        const std::array<float, 3> sunrise = toFloat(colours[0]);
        const std::array<float, 3> day = toFloat(colours[1]);
        const std::array<float, 3> sunset = toFloat(colours[2]);
        const std::array<float, 3> night = toFloat(colours[3]);
        if (!std::isfinite(hour))
            return night;
        hour = std::fmod(std::fmod(hour, 24.f) + 24.f, 24.f);
        if (hour < hours.sunriseBegin || hour >= hours.sunsetEnd)
            return night;
        if (hour < hours.sunriseEnd)
            return across(night, sunrise, day, hours.sunriseBegin, hours.sunriseEnd, hour);
        if (hour < hours.sunsetBegin)
            return day;
        return across(day, sunset, night, hours.sunsetBegin, hours.sunsetEnd, hour);
    }
}
