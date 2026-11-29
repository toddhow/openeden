#ifndef OPENEDEN_PIPELINE_GBUFFERBLEND_H
#define OPENEDEN_PIPELINE_GBUFFERBLEND_H

#include <cstddef>
#include <vector>

#include <vsg/state/ColorBlendState.h>

#include "options.hpp"

namespace Pipeline
{
    /// Whether a draw writes the G-buffer's outputs (task 0026): opaque, depth-writing draws of the default shader that
    /// are not particles or debug geometry (colour mode 3). The terrain always does and does not use this.
    bool writesGBuffer(const Options& key);

    /// Task 0075 (the lava flip): whether a pipeline gets the slope-scaled depth bias of the TAA overlay pass
    /// (`Render::Taa::overlayDepthBiasSlope`, set on `Graphics::overlayDepthBiasSlope`): the default shader's blended,
    /// depth-tested draws, with or without depth writes (the depth-sorted bin, drawn after the resolve with the
    /// unjittered camera against the jittered depth; the Red Mountain lava is blended with depth writes, found in
    /// the game), with a positive slope and no bias of their own already.
    bool usesOverlayDepthBias(const Options& key, float slope);

    /// Task 0408 stage d: the alpha blend factors of a blended pipeline when the transparent layer collects coverage
    /// in the alpha channel (`Graphics::layerCoverageAlpha`, render scale below 1 with TAA). The NIF's own factors
    /// leave alpha as a squared or summed value (SRC_ALPHA over ONE_MINUS_SRC_ALPHA gives a * a), which cannot be
    /// composited; a blend that adds to the destination (dst colour factor ONE: additive) leaves the coverage alone
    /// (ZERO, ONE), every other one accumulates it as an over operation would (ONE, ONE_MINUS_SRC_ALPHA). The colour
    /// factors are not touched.
    struct AlphaFactors
    {
        VkBlendFactor src;
        VkBlendFactor dst;
    };
    inline AlphaFactors coverageAlphaFactors(VkBlendFactor dstColorFactor)
    {
        if (dstColorFactor == VK_BLEND_FACTOR_ONE)
            return { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE };
        return { VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA };
    }

    /// Task 0377: whether a draw writes only the G-buffer's linear depth (attachment 2) and leaves the other outputs
    /// as the opaque scene made them: the water with Mode::WATER_DEPTH, when the G-buffer has that attachment
    /// (`gbufferOutputs` counts the extra colour attachments).
    bool waterWritesDepth(const Options& key, std::size_t gbufferOutputs);

    /// Entry 0 is `first`; entries 1..count-1 are the G-buffer's: no blending, all channels when `key` writes the
    /// G-buffer, none otherwise (the pass's attachments are then left as the opaque scene made them).
    std::vector<VkPipelineColorBlendAttachmentState> gbufferBlendAttachments(
        const VkPipelineColorBlendAttachmentState& first, const Options& key, std::size_t colorAttachmentCount);

    /*
     * A colour blend state with one entry per colour output of the HDR target's pass (task 0026): those of
     * `attachments` first, then copies of `extra`, `total` entries in all. Owned by the pipeline's state list, like
     * vsg::ColorBlendState.
     *
     * Why a fixed count and not the count of the pass being compiled for: VSG keeps one compiled pipeline per view id
     * and reuses it for any view whose merged pipeline states compare equal, and the main view shares its id (and,
     * with equal states, its pipelines) with the preview and the local map, whose passes have one colour attachment.
     * A count that depended on the pass would give whichever view compiled first its way, and the main pass could
     * draw with a one-entry blend state. A fixed count is always right for the main pass; the one-attachment passes
     * get entries for attachments they do not have, which drivers ignore (Vulkan asks for an exact match, so the
     * validation layer would warn). Trying another view id for the main, or for those two views, hung the game at
     * start (task 0026, stage a log).
     */
    class GBufferBlendState : public vsg::Inherit<vsg::ColorBlendState, GBufferBlendState>
    {
    public:
        GBufferBlendState(const vsg::ColorBlendState::ColorBlendAttachments& first,
            const VkPipelineColorBlendAttachmentState& extra, std::size_t total, bool linearDepthOnly = false);

        void apply(vsg::Context& context, VkGraphicsPipelineCreateInfo& pipelineInfo) const override;
        int compare(const vsg::Object& rhs) const override;

        VkPipelineColorBlendAttachmentState extra{};
        std::size_t total = 0;
        /// Task 0377: the extra entries write nothing but the red channel of entry 2 (the linear depth).
        bool linearDepthOnly = false;

    protected:
        ~GBufferBlendState() override;
    };
}

#endif
