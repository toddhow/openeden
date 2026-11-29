#ifndef OPENEDEN_RENDER_RAINDROPS_H
#define OPENEDEN_RENDER_RAINDROPS_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/maths/vec4.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/raindropsmath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Raindrops on the camera lens (task 0387; spec docs/tasks/0387-lens-raindrops.md): one compute dispatch
     * (files/shaders/post/raindrops.slang) in a node that RenderManager puts after the lens effects and before the
     * exposure measure, bloom and tonemap. result() is the picture the passes after it read. The CPU gives the lens's
     * wetness and the simulation time once a frame.
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class RaindropPass
    {
    public:
        struct Settings
        {
            float density = 1.f; // a multiplier of the wetness the drops see
            float size = 1.f; // a multiplier of the cells' size
        };

        struct Frame
        {
            float wet = 0.f; // 0 to 1, already followed in time
            float time = 0.f; // simulation seconds
        };

        RaindropPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~RaindropPass();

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
        vsg::ref_ptr<vsg::Image> mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        VkExtent2D mExtent{};
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
