#ifndef OPENEDEN_RENDER_SSR_H
#define OPENEDEN_RENDER_SSR_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/ssrmath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Screen-space reflections (task 0393; spec docs/tasks/0393-screen-space-reflections.md): one compute dispatch
     * (files/shaders/post/ssr.slang) in a node that RenderManager puts right after the scene (after the physical
     * atmosphere's haze, before the velocity, occlusion and TAA passes). It reads the scene colour, the stored linear
     * depth, normal (with the roughness of the reflection in w) and the reflection output (the environment reflection
     * the surface shaders added and its weight), marches the depth along the mirror direction and, where it finds a
     * surface, replaces the environment reflection by that surface's colour. result() is the new scene colour, which
     * the passes after it read (RenderManager::sceneBaseColourView()).
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class SsrPass
    {
    public:
        struct Settings
        {
            float strength = 1.f;
            float maxDistance = 6000.f;
            float maxRoughness = 0.5f;
            float thickness = 24.f;
            int steps = 48;
        };

        SsrPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~SsrPass();

        /// True if the compute shader file is there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the images and commands for these inputs (all in SHADER_READ_ONLY_OPTIMAL when the pass runs). The
        /// old build goes to `retire`. False (and a log line) on failure; the pass then has no result.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> normal, vsg::ref_ptr<vsg::ImageView> reflection, const VkExtent2D& extent,
            Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, linearDepth, normal, reflection, extent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        /// The scene colour with the reflections; null when the build failed.
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }

        /// Main thread, once a frame before the scene is recorded: the current (unjittered) projection's scales.
        void beginFrame(float projectionX, float projectionY);

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> normal, vsg::ref_ptr<vsg::ImageView> reflection, const VkExtent2D& extent);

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
