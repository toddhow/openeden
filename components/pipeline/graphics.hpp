#ifndef VSGOPENMW_PIPELINE_GRAPHICS_H
#define VSGOPENMW_PIPELINE_GRAPHICS_H

#include <string>
#include <vector>

#include <vsg/state/GraphicsPipeline.h>

#include <components/vsgutil/cache.hpp>

#include "options.hpp"

namespace Pipeline
{
    // openeden-vsg: which alpha-to-coverage shader modes a draw gets (task 0012, V4j).
    struct CoverageModes
    {
        bool alphaToCoverage = false;
        bool adjustCoverage = false;
    };

    /// As OpenMW's ShaderVisitor: only alpha-tested, unblended draws of the default shader with a material (which holds
    /// the cutoff) get either mode, and only when its switch is on.
    CoverageModes coverageModes(const Options& key, bool alphaToCoverage, bool adjustCoverage);

    /*
     * Creates general purpose graphics pipelines.
     */
    class Graphics
    {
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        vsgUtil::RefCache<Options, vsg::BindGraphicsPipeline> mPipelineCache;
        class VertexStageOptions : public ShaderOptions
        {
        };
        class FragmentStageOptions : public ShaderOptions
        {
        };
        vsgUtil::RefCache<VertexStageOptions, vsg::ShaderStage> mVertexStageCache;
        vsgUtil::RefCache<FragmentStageOptions, vsg::ShaderStage> mFragmentStageCache;
        vsg::ref_ptr<vsg::PipelineLayout> mLayout;

    public:
        Graphics(vsg::ref_ptr<const vsg::Options> readShaderOptions);
        ~Graphics();

        // openeden-vsg: `[Shaders] antialias alpha test` (with multisampling) and `adjust coverage for alpha test`;
        // set before the first pipeline is created.
        bool alphaToCoverage = false;
        bool adjustCoverage = false;
        // OpenEden (task 0047): shader paths that exist only as Slang (no GLSL pair beside them). For these the
        // precompiled <path>/main.vert.spv and main.frag.spv are always the shader, and a missing file is an error (ask
        // `hasSlangShader` first); set before the first pipeline using it is made.
        std::vector<std::string> slangOnlyPaths;
        // True when <path>/main.vert.spv and main.frag.spv can be read (there was a slangc at build time).
        bool hasSlangShader(const std::string& path) const;
        // openeden (task 0026, F3): how many colour outputs the main pass has beyond the scene's own; 0 (the default)
        // leaves every pipeline as it was. Set by MWRender::RenderManager before the first pipeline is created.
        unsigned int gbufferOutputs = 0;
        // Task 0416: true when the LAST of those outputs is the sun's part of the colour (contact shadows; the draws
        // that write the G-buffer then define GBUFFER_SUN). Set with gbufferOutputs, before the first pipeline is made.
        bool gbufferSun = false;
        // Task 0075: with TAA on, the slope factor of the depth bias that blended, depth-tested pipelines get (see
        // Render::Taa::overlayDepthBiasSlope); 0 leaves every pipeline as it was. Set before the first pipeline is
        // made.
        float overlayDepthBiasSlope = 0.f;
        // Task 0408 stage d: true makes the blended pipelines write a coverage into the colour attachment's alpha
        // (Pipeline::coverageAlphaFactors) so that the transparent layer of a reduced scene can be composited. Set
        // before the first pipeline is made; false leaves every pipeline as it was.
        bool layerCoverageAlpha = false;
        // openeden (task 0027): 0 leaves the lighting as it was, 1 the vanilla look of physically based lighting, 2 the
        // physical look. With gbufferOutputs of 4 the draws that write the G-buffer also write the material. Set before
        // the first pipeline is created.
        unsigned int pbrLook = 0;
        // Task 0028: lit draws take their ambient light from the baked light probes (a buffer that may hold no volume).
        bool giEnabled = false;
        // Task 0036: lit draws also scale the ambient light by the exterior sky-visibility field (implies the GI
        // define).
        bool giSkyEnabled = false;
        // Task 0037: lit draws get rain wetness, with puddles, and the debug view of it (needs pbrLook above zero).
        bool wetnessEnabled = false;
        bool wetnessPuddles = false;
        bool wetnessDebug = false;
        // Task 0039: lit draws get snow and ash cover, and the debug view of it (needs pbrLook above zero).
        bool coverEnabled = false;
        bool coverDebug = false;
        // Task 0077: lit draws sample the point lights' shadow maps (needs pbrLook above zero).
        bool pointShadowEnabled = false;
        // Task 0355 follow-up: `[Shaders] force per pixel lighting`: every lit draw sums the point lights per pixel.
        bool forcePerPixelLighting = false;
        // Task 0045: parallax occlusion mapping for draws with a height file: 0 off, 1 low, 2 medium, 3 high.
        unsigned int parallaxQuality = 0;

        vsg::ref_ptr<vsg::BindGraphicsPipeline> create(const Options& key) const;
        vsg::ref_ptr<vsg::ShaderStage> create(const VertexStageOptions& key) const;
        vsg::ref_ptr<vsg::ShaderStage> create(const FragmentStageOptions& key) const;
        vsg::ref_ptr<vsg::ShaderStage> createShaderStage(const ShaderOptions& key, const std::string& suffix) const;

        /// Task 0363, stage g: there is no GLSL to draw with while a Slang set is being made: a pipeline whose stage
        /// has no twin throws std::runtime_error (vsgUtil::missingTwinText) and is not kept; the caller leaves the
        /// model out. The next object that needs the same key tries again (a set whose wait ran out may be ready by
        /// then).
        inline vsg::ref_ptr<vsg::BindGraphicsPipeline> getOrCreate(const Options& key) const
        {
            return mPipelineCache.getOrCreate(key, *this);
        }
    };
}

#endif
