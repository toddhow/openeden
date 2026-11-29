#ifndef OPENEDEN_VSGUTIL_BC3DECODE_H
#define OPENEDEN_VSGUTIL_BC3DECODE_H

// OpenEden (task 0409): decodes a BC3 (DXT5) image to 8 bit RGBA, top mip level only. The cloud thickness grid
// (apps/openmw/mwrender/weather.cpp buildCloudGrid) reads Skyrim's cloud pictures, which are BC3; before this it only
// read uncompressed pictures and gave every Skyrim weather a thickness of 0. A BC3 block is a BC4 alpha block (8
// bytes, bc4.hpp) followed by a BC1 colour block (8 bytes) that is always in its four-colour mode.

#include "bc4.hpp"

#include <cstddef>
#include <cstdint>

namespace vsgUtil::Bc3
{
    inline void decodeColourBlock(const uint8_t* block, uint8_t (&rgb)[16][3])
    {
        const unsigned c0 = block[0] | (block[1] << 8), c1 = block[2] | (block[3] << 8);
        const auto expand = [](unsigned c, uint8_t* out) {
            const unsigned r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
            out[0] = static_cast<uint8_t>((r << 3) | (r >> 2));
            out[1] = static_cast<uint8_t>((g << 2) | (g >> 4));
            out[2] = static_cast<uint8_t>((b << 3) | (b >> 2));
        };
        uint8_t palette[4][3];
        expand(c0, palette[0]);
        expand(c1, palette[1]);
        for (int k = 0; k < 3; ++k)
        {
            palette[2][k] = static_cast<uint8_t>((2 * palette[0][k] + palette[1][k]) / 3);
            palette[3][k] = static_cast<uint8_t>((palette[0][k] + 2 * palette[1][k]) / 3);
        }
        const uint32_t bits = block[4] | (block[5] << 8) | (block[6] << 16) | (static_cast<uint32_t>(block[7]) << 24);
        for (int p = 0; p < 16; ++p)
            for (int k = 0; k < 3; ++k)
                rgb[p][k] = palette[(bits >> (2 * p)) & 3][k];
    }

    /// `out` holds width * height * 4 bytes, red, green, blue, alpha; partial edge blocks are clipped.
    inline void decodeImage(const uint8_t* blocks, uint32_t width, uint32_t height, uint8_t* out)
    {
        const uint32_t blocksX = (width + 3) / 4, blocksY = (height + 3) / 4;
        for (uint32_t by = 0; by < blocksY; ++by)
            for (uint32_t bx = 0; bx < blocksX; ++bx)
            {
                const uint8_t* block = blocks + (static_cast<size_t>(by) * blocksX + bx) * 16;
                uint8_t alpha[16];
                uint8_t rgb[16][3];
                Bc4::decodeBlock(block, alpha);
                decodeColourBlock(block + 8, rgb);
                for (uint32_t y = 0; y < 4 && by * 4 + y < height; ++y)
                    for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x)
                    {
                        uint8_t* p = out + (static_cast<size_t>(by * 4 + y) * width + bx * 4 + x) * 4;
                        p[0] = rgb[y * 4 + x][0];
                        p[1] = rgb[y * 4 + x][1];
                        p[2] = rgb[y * 4 + x][2];
                        p[3] = alpha[y * 4 + x];
                    }
            }
    }
}

#endif
