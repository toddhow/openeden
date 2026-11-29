#ifndef OPENEDEN_RENDER_CAPSULESHADOW_H
#define OPENEDEN_RENDER_CAPSULESHADOW_H

#include <vector>

#include <vsg/core/Array.h>
#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/capsulemath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Capsule shadows (task 0400; spec docs/tasks/0400-capsule-shadows.md): one compute dispatch
     * (files/shaders/post/capsule.slang) in a node that RenderManager puts right after the scene, the atmosphere's haze
     * and the screen-space reflections. It reads the scene colour, the stored linear depth and normal and a small
     * uniform buffer of capsules in view space (Render::Capsule), and darkens the colour by the capsules' soft
     * occlusion. result() is the new scene colour, which the passes after it read
     * (RenderManager::sceneBaseColourView()).
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`. The
     * capsule buffer is allocated once and rewritten in place every frame (no allocation).
     */
    class CapsulePass
    {
    public:
        struct Settings
        {
            float strength = 0.5f;
        };

        CapsulePass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~CapsulePass();

        /// True if the compute shader file is there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> normal, const VkExtent2D& extent, Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, linearDepth, normal, extent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }
        /// The number of actors written for the last frame.
        int actorCount() const { return mActors; }

        /// Main thread, once a frame before the scene is recorded: the projection's scales and the actors (already in
        /// view space), at most Capsule::maxActors of them.
        void beginFrame(float projectionX, float projectionY, const Capsule::Actor* actors, int count);

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> normal, const VkExtent2D& extent);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        Settings mSettings;
        vsg::ref_ptr<vsg::Group> mNode;
        vsg::ref_ptr<vsg::vec4Value> mPushA;
        vsg::ref_ptr<vsg::vec4Value> mPushB;
        vsg::ref_ptr<vsg::vec4Array> mData;
        vsg::ref_ptr<vsg::Image> mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        VkExtent2D mExtent{};
        int mActors = 0;
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
