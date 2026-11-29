#ifndef OPENEDEN_RENDER_CONTACTSHADOW_H
#define OPENEDEN_RENDER_CONTACTSHADOW_H

#include <vector>

#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/contactshadowmath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * Contact shadows (task 0416; spec docs/tasks/0416-contact-shadows.md): one compute dispatch
     * (files/shaders/post/contact.slang) in a node that RenderManager puts right after the scene (after the physical
     * atmosphere's haze and the screen-space reflections), before the velocity, occlusion and TAA passes. It reads the
     * scene colour, the stored linear depth and normal and the sun output (the sun's own part of each lit pixel's
     * colour), marches the depth toward the sun and takes the occluded share of the sun's part out of the colour.
     * result() is the new scene colour, which the passes after it read (RenderManager::sceneBaseColourView()).
     *
     * Owner: RenderManager, main thread only. A resize calls setSource again; the old build goes to `retire`.
     */
    class ContactPass
    {
    public:
        struct Settings
        {
            float strength = 1.f;
            float length = 60.f;
            float thickness = 6.f;
            int steps = 16;
        };

        ContactPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
            const Settings& settings);
        ~ContactPass();

        /// True if the compute shader file is there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the images and commands for these inputs (all in SHADER_READ_ONLY_OPTIMAL when the pass runs). The
        /// old build goes to `retire`. False (and a log line) on failure; the pass then has no result.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> normal, vsg::ref_ptr<vsg::ImageView> sun, const VkExtent2D& extent,
            Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, linearDepth, normal, sun, extent);
        }

        vsg::ref_ptr<vsg::Node> node() const { return mNode; }
        /// The scene colour with the contact shadows; null when the build failed.
        vsg::ref_ptr<vsg::ImageView> result() const { return mResultView; }
        const Settings& settings() const { return mSettings; }

        /// Main thread, once a frame before the scene is recorded: the current (unjittered) projection's scales, the
        /// unit view-space direction to the sun and the share of the effect that applies this frame (0 turns the pass
        /// into a copy: the sun is down, or an interior has no key light).
        void beginFrame(float projectionX, float projectionY, const vsg::vec3& toSunView, float fade);

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            vsg::ref_ptr<vsg::ImageView> normal, vsg::ref_ptr<vsg::ImageView> sun, const VkExtent2D& extent);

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
