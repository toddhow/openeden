#ifndef OPENEDEN_RENDER_MOTIONBLUR_H
#define OPENEDEN_RENDER_MOTIONBLUR_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/maths/mat4.h>
#include <vsg/maths/vec4.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/motionblurmath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Motion blur (task 0381; spec docs/tasks/0381-motion-blur.md): one compute dispatch
     * (files/shaders/post/motionblur.slang) in a node that RenderManager puts after depth of field and before the
     * exposure measure, bloom and tonemap. It reads the scene colour, the stored linear depth and the stored screen
     * motion (Render::Velocity) and gathers the colour along each pixel's motion over the shutter time. result() is
     * the blurred scene colour, which the passes after it read. Everything is on the GPU; the only clock is the frame's
     * dt.
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class MotionBlurPass
    {
    public:
        struct Settings
        {
            float shutterSeconds = 0.01f;
            float maxBlurFraction = 0.04f; // of the picture's height
            int taps = 16;
        };

        MotionBlurPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~MotionBlurPass();

        /// True if the compute shader file is there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the images and commands for this scene colour, linear depth and velocity (all in
        /// SHADER_READ_ONLY_OPTIMAL when the pass runs). The old build goes to `retire`. False (and a log line) on
        /// failure; the pass then has no result.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> velocity, const VkExtent2D& extent, Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, linearDepth, velocity, extent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        /// The blurred scene colour; null when the build failed.
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }

        /// Main thread, once a frame before the scene is recorded: `toPreviousClip` is Velocity::toPreviousClip's
        /// matrix, projectionX and Y the current projection's scales.
        void beginFrame(float dt, const vsg::mat4& toPreviousClip, float projectionX, float projectionY);

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> velocity, const VkExtent2D& extent);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        Settings mSettings;
        vsg::ref_ptr<vsg::Group> mNode;
        vsg::ref_ptr<vsg::mat4Value> mMatrix;
        vsg::ref_ptr<vsg::vec4Value> mPushA;
        vsg::ref_ptr<vsg::vec4Value> mPushB;
        vsg::ref_ptr<vsg::Image> mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        VkExtent2D mExtent{};
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
