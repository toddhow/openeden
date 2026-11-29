#ifndef OPENEDEN_RENDER_PHYSICALATMOSPHERE_H
#define OPENEDEN_RENDER_PHYSICALATMOSPHERE_H

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <vsg/core/Array.h>
#include <vsg/io/Options.h>
#include <vsg/maths/mat4.h>
#include <vsg/maths/vec3.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/Switch.h>
#include <vsg/state/Descriptor.h>
#include <vsg/state/Image.h>
#include <vsg/state/ImageView.h>

#include <components/render/physicalatmospheremath.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace Render
{
    /*
     * The aerial perspective volume and the parameters of the forward composition (task 0404, stage 1), made BEFORE the
     * view descriptor set so that the set can hold them (a compiled descriptor set cannot swap a descriptor), and
     * handed to PhysicalAtmospherePass, which fills the volume (compute) and the parameters (CPU). Owner:
     * RenderManager. Parameter block (3 vec4, lib/view/aerial.slang): a = { km per unit, active, illuminance scale,
     * night weight }, night = { night colour rgb, 0 }, one reserved.
     */
    class AerialShare
    {
    public:
        static constexpr std::size_t paramsVec4s = 3;

        AerialShare();

        vsg::ref_ptr<vsg::Image> image() const { return mImage; }
        vsg::ref_ptr<vsg::vec4Array> params() const { return mParams; }
        /// The view set's descriptors (binding 22: the volume sampled in GENERAL layout, binding 23: the block).
        vsg::ref_ptr<vsg::Descriptor> imageDescriptor() const { return mImageDescriptor; }
        vsg::ref_ptr<vsg::Descriptor> paramsDescriptor() const { return mParamsDescriptor; }

    private:
        vsg::ref_ptr<vsg::Image> mImage;
        vsg::ref_ptr<vsg::vec4Array> mParams;
        vsg::ref_ptr<vsg::Descriptor> mImageDescriptor;
        vsg::ref_ptr<vsg::Descriptor> mParamsDescriptor;
    };

    /*
     * The GPU half of the physical atmosphere (task 0364d1; spec docs/tasks/0364d1-physical-atmosphere.md): the lookup
     * tables of files/shaders/comp/physicalatmosphere/physicalatmosphere.slang and the pass that applies the aerial
     * perspective to the HDR scene. Two nodes for RenderManager's main command graph:
     *   lutNode()   before the scene: the transmittance, multiple scattering and sky view tables (only when
     *               Render::PhysicalAtmosphere::lutNeedsRefresh says their inputs moved) and the aerial perspective
     *               volume (every frame while it is on: it depends on where the camera looks);
     *   applyNode() right after the scene: the scene's colour with the haze applied, into result().
     * The sky dome samples skyViewDescriptor(). The images live in GENERAL layout (the tables) and result() ends each
     * frame in SHADER_READ_ONLY_OPTIMAL (what TAA, the exposure pass, bloom and the tonemap expect).
     *
     * Owner: RenderManager, main thread only. The tables are made once; a resize calls setSource again, which makes
     * the output image and the commands anew (the old ones go to `retire`).
     */
    class PhysicalAtmospherePass
    {
    public:
        struct Settings
        {
            float scale = 12.f; // the air's size of the world
            float intensity = 1.f; // the sky's brightness
            float haze = 1.f; // the aerosols
            bool aerial = true; // apply the haze to the scene
            // Task 0404: the haze is applied in the forward shaders from the AerialShare's volume; the apply pass is
            // skipped (the height fog's mist is in the volume since stage 5).
            bool forward = false;
            // Task 0404 stage 2: paint the distance used (post: the stored depth's; forward: the shaders do it).
            bool debugDepth = false;
            // Task 0388 (stage D7): near-scene exponential height fog in the apply pass.
            bool heightFog = false;
            float heightFogDensity = 1.f; // the user's multiplier of Render::HeightFog::groundDensity
            float heightFogHeight = 900.f; // game units: the density falls by e over this height
        };

        /// What changes while the game runs (RenderManager::updatePhysicalAtmosphere fills it).
        struct Frame
        {
            bool active = false; // an exterior above water: off, the volume and the apply pass do nothing
            float sunElevation = 0.f; // radians, negative below the horizon
            vsg::vec2 sunAzimuth{ 1.f, 0.f }; // the unit direction of the sun's horizontal part
            float cameraHeightUnits = 0.f;
            float fogDepth = 0.f; // the weather's linear fog depth (0 when unknown)
            float groundHeightUnits = 0.f; // the terrain's height under the camera (the height fog's reference)
            vsg::vec3 nightColour{ 0.f, 0.f, 0.f }; // the weather's fog colour, linear
            vsg::dmat4 view;
            vsg::dmat4 projection;
        };

        PhysicalAtmospherePass(vsg::ref_ptr<vsgUtil::CompileContext> compile,
            vsg::ref_ptr<const vsg::Options> shaderOptions, const Settings& settings,
            std::shared_ptr<AerialShare> share = nullptr);
        ~PhysicalAtmospherePass();

        /// True if the five compute shader files are there.
        static bool shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions);

        /// Builds the tables (once) and the commands for this scene colour and linear depth (both in
        /// SHADER_READ_ONLY_OPTIMAL when the apply pass runs). False (and a log line) on failure.
        template <typename Retire>
        bool setSource(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            const VkExtent2D& extent, Retire&& retire)
        {
            for (const auto& object : mLive)
                retire(object);
            mLive.clear();
            return build(sceneColour, linearDepth, extent);
        }

        vsg::ref_ptr<vsg::Node> lutNode() const { return mLutNode; }
        vsg::ref_ptr<vsg::Node> applyNode() const { return mApplyNode; }
        /// The haze-applied scene colour; null when the haze is off.
        vsg::ref_ptr<vsg::ImageView> result() const { return applyPassNeeded() ? mResultView : nullptr; }
        /// Task 0404: the apply pass runs unless the forward shaders apply the haze (the height fog is in the volume).
        bool applyPassNeeded() const { return mSettings.aerial && !mSettings.forward; }
        const Settings& settings() const { return mSettings; }
        /// Task 0378: what the last update worked out for the camera (the physical sun reads them): the camera's
        /// distance from the planet's centre in km and the aerosol factor.
        float cameraRadiusKm() const { return mCameraRadiusKm; }
        float mieScale() const { return mMieScale; }

        /// A sampled descriptor of the sky view (binding 0, GENERAL layout) for the sky dome's texture set.
        vsg::ref_ptr<vsg::Descriptor> skyViewDescriptor() const { return mSkyViewSampled; }

        /// The values the sky dome's material needs: x the camera's radius (km), y sin(sun elevation), z the
        /// brightness, w the night weight; and the sun's azimuth direction.
        struct SkyValues
        {
            vsg::vec4 a;
            vsg::vec4 b;
        };
        const SkyValues& skyValues() const { return mSky; }

        /// Main thread, once a frame before the scene is recorded.
        void update(const Frame& frame);

        bool failed() const { return mFailed; }

    private:
        bool build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
            const VkExtent2D& extent);

        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<const vsg::Options> mShaderOptions;
        Settings mSettings;
        std::shared_ptr<AerialShare> mShare; // null without the forward composition
        vsg::ref_ptr<vsg::Group> mLutNode;
        vsg::ref_ptr<vsg::Group> mApplyNode;
        vsg::ref_ptr<vsg::Switch> mRefreshSwitch; // the three tables
        vsg::ref_ptr<vsg::Switch> mApplySwitch;
        vsg::ref_ptr<vsg::vec4Array> mParams;
        vsg::ref_ptr<vsg::Image> mTransmittance, mMultiScatter, mSkyView, mAerial, mResult;
        vsg::ref_ptr<vsg::ImageView> mResultView;
        vsg::ref_ptr<vsg::Descriptor> mSkyViewSampled;
        std::optional<PhysicalAtmosphere::LutInputs> mLast;
        float mCameraRadiusKm = PhysicalAtmosphere::bottomRadiusKm;
        float mMieScale = 1.f;
        SkyValues mSky{};
        bool mFailed = false;
        std::uint32_t mRefreshes = 0;
        std::vector<vsg::ref_ptr<vsg::Object>> mLive;
    };
}

#endif
