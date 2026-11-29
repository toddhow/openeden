#ifndef GAME_SKYRIMSE_EMITTANCE_H
#define GAME_SKYRIMSE_EMITTANCE_H

#include <array>

#include <openeden/game/weather_source.hpp>

#include "weather.hpp"

namespace game_skyrimse::emittance
{
    /// Task 0376 stage d: the colour of an XEMI region at an hour. The region's first weather (Skyrim SE's window
    /// regions have exactly one, VERIFIED for FXLightRegionInvertWindowWhiterun) gives its Effect Lighting colours for
    /// sunrise, day, sunset and night; which NAM0 colour the game takes for external emittance is RECALLED-VERIFY (the
    /// vanilla frames agree: windows dark at noon, amber at night).
    ///
    /// The blend over the day is OURS: night before sunrise begins and after sunset ends, day between sunrise end and
    /// sunset begin; across a window the colour goes linearly from the colour before to the window's own colour at its
    /// middle and on to the colour after at its end. Channels 0 to 1.
    [[nodiscard]] std::array<float, 3> timeOfDayColour(const std::array<Rgba8, WeatherConstants::kTimesOfDay>& colours,
        const openeden::sdk::game::TimeOfDayDescription& hours, float hour);
}

#endif
