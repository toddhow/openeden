#ifndef OPENEDEN_RENDER_NIGHTDOME_H
#define OPENEDEN_RENDER_NIGHTDOME_H

namespace Render::NightDome
{
    /// Task 0426: whether the sky draws Morrowind's night dome (`meshes/sky_night_01.nif` / `sky_night_02.nif`: a star
    /// field with the red and magenta Tx_Stars_Nebula pictures). It is Morrowind's art. A Skyrim session whose base
    /// configuration still lists Morrowind's archives found the meshes in the VFS and drew the nebula over the physical
    /// sky as a crimson wash that no weather record asks for (research note 0152 fault N4). A game pack's weather
    /// brings its own night sky (the physical sky's night term and the weather's night colours), so the dome is
    /// Morrowind's only.
    [[nodiscard]] constexpr bool shown(bool night, bool gamePackWeather)
    {
        return night && !gamePackWeather;
    }
}

#endif
