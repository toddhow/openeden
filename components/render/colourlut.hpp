#ifndef OPENEDEN_RENDER_COLOURLUT_H
#define OPENEDEN_RENDER_COLOURLUT_H

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Render::ColourLut
{
    /*
     * Task 0412 (stage A2 of the Community Shaders parity plan; ideas only): a 3D colour look-up table for the
     * tonemap's display-referred end. This file is the pure part: the reader of the Adobe/Resolve `.cube` text format,
     * the blend with the identity table that gives the strength, the CPU twin of the shader's lookup and the packing
     * for the GPU. Nothing here touches Vulkan.
     *
     * A table holds size^3 entries, red running fastest, then green, then blue (the `.cube` order, which is also the
     * x, y, z order of the 3D texture). Values are display-referred 0 to 1; the reader clamps what a file says.
     */
    constexpr int minSize = 2;
    constexpr int maxSize = 65;
    // A file larger than this is refused unread (a 65-size table with long numbers is about 12 MB).
    constexpr std::size_t maxTextBytes = 32u * 1024u * 1024u;
    constexpr std::size_t maxLineBytes = 1024;

    struct Table
    {
        int size = 0;
        std::string title;
        std::vector<float> rgb; // size^3 * 3, red fastest
        bool valid() const;
    };

    struct ParseError
    {
        std::size_t line = 0; // 1-based; 0 means the file as a whole
        std::string message;
        /// "<name>:<line>: <message>" (or "<name>: <message>" for the whole file).
        std::string describe(std::string_view name) const;
    };

    /// Reads a `.cube` file's text. Only 3D tables with the default 0 to 1 domain are supported (a 1D table or another
    /// domain is an error naming the line); the entry count must match the size exactly; numbers must be finite.
    std::optional<Table> parseCube(std::string_view text, ParseError& error);

    /// The table that maps every colour to itself.
    Table identity(int size);

    /// strength 0 gives the identity, 1 the table, between them the straight mix (trilinear sampling is linear, so the
    /// mixed table gives exactly the mix of the two lookups). strength is clamped to 0..1; NaN counts as 0.
    Table blendWithIdentity(const Table& table, float strength);

    /// The position in 0..1 along one axis of the 3D texture at which entry `colour` (0..1) is found: the texel
    /// centres lie at (i + 0.5) / size, so entry 0 and entry size-1 are the first and last centres. The shader uses the
    /// same function.
    float textureCoordinate(float colour, int size);

    /// The CPU twin of the shader's lookup: trilinear interpolation with the texture coordinate above, clamp to edge.
    std::array<float, 3> sample(const Table& table, const std::array<float, 3>& colour);

    /// RGBA with 16-bit half floats (alpha 1), size^3 * 4 words, in the texture's order.
    std::vector<std::uint16_t> toHalfRgba(const Table& table);
    std::uint16_t floatToHalf(float value);
    float halfToFloat(std::uint16_t half);
}

#endif
