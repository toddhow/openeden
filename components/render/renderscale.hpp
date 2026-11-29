#ifndef OPENEDEN_RENDER_RENDERSCALE_H
#define OPENEDEN_RENDER_RENDERSCALE_H

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <vsg/vk/vulkan.h>

/*
 * The extent split of the render scale (task 0408, docs/tasks/0408-render-scale.md section 4.1). Header-only, no Vulkan
 * calls. The scene and every pass that works on scene pixels run at the `render` extent; the GUI, the window-sized post
 * effects, screenshots and the swapchain stay at the `output` extent. The render extent is a pure function of the
 * output extent and the scale, so a swapchain resize needs only the output extent compared
 * (RenderManager::syncExtents).
 *
 * Stage c: a request is clamped to [0.5, 1]; at 1 render == output exactly.
 */
namespace Render::RenderScale
{
    // The smallest scale a request may take (spec question 8; stage b held it at 1 while the setting did not exist).
    constexpr float minimumScale = 0.5f;

    struct Extents
    {
        VkExtent2D render{};
        VkExtent2D output{};
        float scale = 1.f; // render width over output width
    };

    /// A request that is not a number counts as 1. A scale that rounds back to the output size on both axes is 1 (the
    /// "off" path is taken, not a same-size resolve). Each axis rounds to the nearest texel and is at least 1.
    inline Extents makeExtents(VkExtent2D output, float requestedScale)
    {
        Extents extents;
        extents.output = output;
        extents.render = output;
        float scale = std::isnan(requestedScale) ? 1.f : std::clamp(requestedScale, minimumScale, 1.f);
        if (scale < 1.f && output.width > 0 && output.height > 0)
        {
            const auto axis = [scale](std::uint32_t size) {
                return std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::floor(size * scale + 0.5f)));
            };
            extents.render = VkExtent2D{ axis(output.width), axis(output.height) };
            if (extents.render.width == output.width && extents.render.height == output.height)
                scale = 1.f;
            else
                scale = static_cast<float>(extents.render.width) / static_cast<float>(output.width);
        }
        else
            scale = 1.f;
        extents.scale = scale;
        return extents;
    }

    struct Texel
    {
        std::uint32_t x;
        std::uint32_t y;
    };

    /// The render-size texel that covers the centre of an output texel: min(size - 1, floor((out + 0.5) * render /
    /// output)). The identity when the two sizes are equal. For the passes that run at the output size and read
    /// render-size images by integer texel (task 0408 section 4.3); written in the shaders in stage c.
    inline Texel renderTexel(std::uint32_t outX, std::uint32_t outY, VkExtent2D output, VkExtent2D render)
    {
        const auto axis = [](std::uint32_t out, std::uint32_t outSize, std::uint32_t renderSize) -> std::uint32_t {
            if (renderSize == 0 || outSize == 0)
                return 0;
            const double mapped = (static_cast<double>(out) + 0.5) * renderSize / outSize;
            return std::min<std::uint32_t>(renderSize - 1, static_cast<std::uint32_t>(std::floor(mapped)));
        };
        return Texel{ axis(outX, output.width, render.width), axis(outY, output.height, render.height) };
    }

    // The length of the jitter sequence for a reduced scene (task 0408 stage d, spec 4.2 and question 10): each render
    // pixel covers 1 / scale^2 output pixels, so the sequence is lengthened until every output pixel is met by a few
    // samples. 16 at scale 1 (the sequence of task 0075, unchanged), ceil(8 / scale^2) below it (32 at 0.5), at
    // most 64. The rule of thumb is RECALLED-VERIFY; chosen once at start from the scale, so a run is deterministic.
    constexpr std::uint32_t baseJitterPeriod = 16;
    constexpr std::uint32_t maxJitterPeriod = 64;
    inline std::uint32_t jitterPeriod(float scale)
    {
        if (!(scale > 0.f))
            return maxJitterPeriod;
        if (scale >= 0.999f)
            return baseJitterPeriod;
        const double wanted = std::ceil(8.0 / (static_cast<double>(scale) * static_cast<double>(scale)));
        return static_cast<std::uint32_t>(
            std::clamp(wanted, static_cast<double>(baseJitterPeriod), static_cast<double>(maxJitterPeriod)));
    }

    /// The texture sampler's LOD bias for a scene drawn at `scale` (spec 4.5): log2(scale) (about -1 at 0.5) so the
    /// textures keep the density of the output, plus a tuning offset. Exactly 0 at scale 1 whatever the offset (the
    /// off path is untouched). A request that is not a number counts as no offset.
    inline float mipLodBias(float scale, float offset)
    {
        if (!(scale > 0.f) || scale >= 0.999f)
            return 0.f;
        const float extra = std::isnan(offset) ? 0.f : std::clamp(offset, -2.f, 2.f);
        return std::log2(scale) + extra;
    }

    /// Where, in render-image pixels (continuous, texel centres at +0.5), the temporal resolve reads the scene's colour
    /// for the output pixel `out` (also continuous, centre at +0.5): the same place in the picture, plus this frame's
    /// jitter (a content point at X was drawn at X + jitter). files/shaders/post/taa.slang repeats it.
    inline double temporalSamplePosition(
        double outPixelCentre, std::uint32_t outSize, std::uint32_t renderSize, double jitterPixels)
    {
        if (outSize == 0)
            return 0.0;
        return outPixelCentre * static_cast<double>(renderSize) / static_cast<double>(outSize) + jitterPixels;
    }
}

#endif
