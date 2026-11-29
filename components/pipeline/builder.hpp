#ifndef VSGOPENMW_PIPELINE_BUILDER_H
#define VSGOPENMW_PIPELINE_BUILDER_H

#include <memory>

#include <vsg/core/ref_ptr.h>

namespace vsg
{
    class Options;
    class Sampler;
}
namespace Pipeline
{
    class Graphics;
    class Particle;

    /*
     * Builds pipeline state.
     */
    class Builder
    {
        vsg::ref_ptr<const vsg::Options> mShaderOptions;

    public:
        Builder(vsg::ref_ptr<const vsg::Options> in_shaderOptions, vsg::ref_ptr<vsg::Sampler> in_defaultSampler);
        ~Builder();
        vsg::ref_ptr<vsg::Sampler> createSampler() const;
        /// Task 0408 stage d: the LOD bias of every sampler made from now on (a scene drawn below the output's size
        /// samples textures at a lower density, spec 4.5). 0 is the sampler as it was made. Call once, at start, before
        /// the first texture is read: a sampler already copied keeps its bias.
        void setMipLodBias(float bias) const;

        const std::unique_ptr<Graphics> graphics;
        const std::unique_ptr<Particle> particle;
        vsg::ref_ptr<vsg::Sampler> defaultSampler;
    };
}

#endif
