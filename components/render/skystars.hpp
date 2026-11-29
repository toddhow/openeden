#ifndef OPENEDEN_RENDER_SKYSTARS_H
#define OPENEDEN_RENDER_SKYSTARS_H

#include <string_view>

namespace Render::SkyStars
{
    /// Task 0470: Skyrim's own star sphere. `meshes/sky/stars.nif` is four spheres of radius about 16 (BSTriShape with
    /// BSSkyShaderProperty): the galaxy (the Milky Way, `skyrimgalaxy.dds`), the stars (`skystars.dds`, stars in the
    /// alpha channel) and two constellation layers. The sky draws them for a game pack's weather at night, through the
    /// night pipeline (the shader Morrowind's night dome uses), in place of Morrowind's night dome (Render::NightDome).
    inline constexpr const char* meshPath = "meshes/sky/stars.nif";
    /// The mesh is about 16 units across its radius; the sky draws it at about 960 (a dome of the sky's size).
    inline constexpr float domeScale = 60.f;

    /// The texture (relative to the texture root) a shape of stars.nif is drawn with, "" for a shape not known. The
    /// file names the textures in its BSSkyShaderProperty blocks, in the order of the shapes (the strings of the file:
    /// SkyrimConstellations01, SkyrimConstellations02, SkyrimGalaxy, SkyStars).
    [[nodiscard]] constexpr const char* textureFor(std::string_view shapeName)
    {
        if (shapeName == "SkyrimGalaxy")
            return "sky/skyrimgalaxy.dds";
        if (shapeName == "SkyrimStars:0" || shapeName == "SkyrimStars")
            return "sky/skystars.dds";
        if (shapeName == "Constellations1-6")
            return "sky/skyrimconstellations01.dds";
        if (shapeName == "Constellations7-13")
            return "sky/skyrimconstellations02.dds";
        return "";
    }

    /// The draw order: the galaxy under the stars under the constellations (-1: not drawn).
    [[nodiscard]] constexpr int drawOrder(std::string_view shapeName)
    {
        if (shapeName == "SkyrimGalaxy")
            return 0;
        if (shapeName == "SkyrimStars:0" || shapeName == "SkyrimStars")
            return 1;
        if (shapeName == "Constellations1-6")
            return 2;
        if (shapeName == "Constellations7-13")
            return 3;
        return -1;
    }

    /// Whether the star sphere is drawn: at night, for a game pack's weather, when the data has it.
    [[nodiscard]] constexpr bool shown(bool night, bool gamePackWeather, bool dataExists)
    {
        return night && gamePackWeather && dataExists;
    }
}

#endif
