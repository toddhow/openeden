#ifndef OPENEDEN_RENDER_LENS_H
#define OPENEDEN_RENDER_LENS_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/maths/vec4.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/lensmath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Lens effects (task 0383; spec docs/tasks/0383-lens-effects.md): one compute dispatch
     * (files/shaders/post/lens.slang) in a node that RenderManager puts after motion blur and before the exposure
     * measure, bloom and tonemap: a vignette, a radial colour fringe and ghosts of the sun. result() is the picture
     * the passes after it read. Everything is on the GPU; the CPU gives the sun's place and visibility once a frame.
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class LensPass
    {
    public:
        struct Settings
        {
            float vignette = 0.25f; // 0 to 1: how dark the corners get
            float aberration = 0.006f; // a fraction of the offset from the middle
            float flare = 0.4f; // a multiplier of the ghosts' brightness; 0 draws none
        };

        struct Frame
        {
            bool sunValid = false; // the sun is in front of the camera
            float sunU = 0.5f;
            float sunV = 0.5f;
            float visibility = 0.f; // 0 to 1, already followed in time
            float tintR = 1.f;
            float tintG = 1.f;
            float tintB = 1.f;
        };

        LensPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~LensPass();

        /// True if the compute shader file is there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the image and commands for this scene colour (in SHADER_READ_ONLY_OPTIMAL when the pass runs). The
        /// old build goes to `retire`. False (and a log line) on failure; the pass then has no result.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, const VkExtent2D& extent, Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, extent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        /// The picture with the effects; null when the build failed.
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }

        /// Main thread, once a frame before the scene is recorded.
        void beginFrame(const Frame& frame);

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, const VkExtent2D& extent);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        Settings mSettings;
        vsg::ref_ptr<vsg::Group> mNode;
        vsg::ref_ptr<vsg::vec4Value> mPushA;
        vsg::ref_ptr<vsg::vec4Value> mPushB;
        vsg::ref_ptr<vsg::vec4Value> mPushC;
        vsg::ref_ptr<vsg::Image> mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        VkExtent2D mExtent{};
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
