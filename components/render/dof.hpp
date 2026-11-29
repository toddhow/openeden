#ifndef OPENEDEN_RENDER_DOF_H
#define OPENEDEN_RENDER_DOF_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/maths/vec4.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Buffer.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/dofmath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Depth of field (task 0380; spec docs/tasks/0380-depth-of-field.md): three compute dispatches
     * (files/shaders/post/dof.slang) in a node that RenderManager puts after the TAA overlay and before the exposure
     * measure, bloom and tonemap: the focus distance (a fixed one, or the middle of the screen followed over time), the
     * circle of confusion of every pixel, and the gather. result() is the blurred scene colour, which the passes after
     * it read in place of the TAA result. Everything is on the GPU: nothing is read back and there is no clock but the
     * frame's dt.
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class DofPass
    {
    public:
        struct Settings
        {
            float focusMeters = 0.f; // 0: follow the middle of the screen
            float focalLengthMeters = 0.085f;
            float fNumber = 1.8f;
            float maxBlurFraction = 0.015f; // of the picture's height
            int taps = 32;
            float focusSpeed = 6.f; // per second
        };

        DofPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~DofPass();

        /// True if the three compute shader files are there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the images, buffer and commands for this scene colour and linear depth (both in
        /// SHADER_READ_ONLY_OPTIMAL when the pass runs). The old build goes to `retire`. False (and a log line) on
        /// failure; the pass then has no result.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            const VkExtent2D& extent, Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, linearDepth, extent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        /// The blurred scene colour; null when the build failed.
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }

        /// Main thread, once a frame before the scene is recorded. focalPixels is 0.5 * height * projection(1, 1).
        void beginFrame(float dt, float focalPixels);

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            const VkExtent2D& extent);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        Settings mSettings;
        vsg::ref_ptr<vsg::Group> mNode;
        vsg::ref_ptr<vsg::vec4Value> mPushA;
        vsg::ref_ptr<vsg::vec4Value> mPushB;
        vsg::ref_ptr<vsg::vec4Value> mPushC;
        vsg::ref_ptr<vsg::Image> mCoc, mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        VkExtent2D mExtent{};
        bool mFirstFrame = true;
        bool mTrace = false; // OPENEDEN_DOF_TRACE: log the focus the GPU picked (test aid)
        unsigned mTraceFrame = 0;
        vsg::ref_ptr<vsg::Buffer> mFocusBuffer;
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
