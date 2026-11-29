#ifndef OPENEDEN_RENDER_RENDERSCALERESOLVE_H
#define OPENEDEN_RENDER_RENDERSCALERESOLVE_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/maths/vec4.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/renderscaleresolvemath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * The spatial resolve of the render scale (task 0408 stage c; docs/tasks/0408-render-scale.md 4.2): one compute
     * dispatch (files/shaders/post/renderscale.slang) that reads the scene colour at the RENDER extent and writes a
     * picture at the OUTPUT extent. RenderManager puts it where the temporal resolve sits (after the scene, the
     * velocity, occlusion, atmosphere, reflection and capsule passes, before depth of field); everything after it runs
     * at the output extent. result() is the picture the passes after it read.
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class RenderScaleResolvePass
    {
    public:
        struct Settings
        {
            float sharpness = 0.3f; // 0 to 1: 0 is a Catmull-Rom resample
        };

        RenderScaleResolvePass(vsg::ref_ptr<vsgUtil::CompileContext> compile,
            vsg::ref_ptr<const vsg::Options> shaderOptions, const Settings& settings);
        ~RenderScaleResolvePass();

        /// True if the compute shader file is there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the output image and the commands for this scene colour of `renderExtent`. The old build goes to
        /// `retire`. False (and a log line) on failure; the pass then has no result.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, const VkExtent2D& renderExtent,
            const VkExtent2D& outputExtent, Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, renderExtent, outputExtent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        /// The picture at the output size; null when the build failed.
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }

    private:
        bool build(
            vsg::ref_ptr<vsg::ImageView> sceneColour, const VkExtent2D& renderExtent, const VkExtent2D& outputExtent);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        Settings mSettings;
        vsg::ref_ptr<vsg::Group> mNode;
        vsg::ref_ptr<vsg::vec4Value> mPushA;
        vsg::ref_ptr<vsg::vec4Value> mPushB;
        vsg::ref_ptr<vsg::Image> mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
