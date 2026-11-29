#include "physicalatmosphere.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <vsg/commands/Commands.h>
#include <vsg/commands/Dispatch.h>
#include <vsg/commands/PipelineBarrier.h>
#include <vsg/io/read.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/ComputePipeline.h>
#include <vsg/state/DescriptorBuffer.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/state/Sampler.h>
#include <vsg/vk/Context.h>

#include <components/debug/debuglog.hpp>
#include <components/pipeline/viewbindings.hpp>
#include <components/render/heightfog.hpp>

namespace Render
{
    namespace
    {
        namespace PA = PhysicalAtmosphere;

        const char* const transmittancePath = "comp/physicalatmosphere/main.patransmittance.spv";
        const char* const multiScatterPath = "comp/physicalatmosphere/main.pamultiscatter.spv";
        const char* const skyViewPath = "comp/physicalatmosphere/main.paskyview.spv";
        const char* const aerialPath = "comp/physicalatmosphere/main.paaerial.spv";
        const char* const applyPath = "comp/physicalatmosphere/main.paapply.spv";
        constexpr VkFormat tableFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        // The sun's illuminance in the scene's units: the lit surfaces of the engine take the sun colour as their
        // radiance for an albedo of 1 (no 1 / pi), so a unit of the model's illuminance (which gives radiance
        // albedo / pi) is pi of them. The setting `physical atmosphere intensity` multiplies it.
        constexpr float sunIlluminance = PA::pi;
        // How strongly the weather's fog thickens the aerosols (the whole-map haze's gain, aerialmath.hpp).
        constexpr float weatherGain = 3.f;
        constexpr std::uint32_t refreshFramesAfterBuild = 3;

        vsg::ref_ptr<vsg::BindComputePipeline> createPipeline(
            vsg::ref_ptr<vsg::PipelineLayout> layout, vsg::ref_ptr<const vsg::Options> shaderOptions, const char* path)
        {
            auto module = vsg::read_cast<vsg::ShaderModule>(path, shaderOptions);
            if (!module || module->code.empty())
            {
                Log(Debug::Error) << "Physical atmosphere: the compute shader " << path
                                  << " was not found (is slangc missing from this build?)";
                return {};
            }
            auto stage = vsg::ShaderStage::create(VK_SHADER_STAGE_COMPUTE_BIT, "main", module);
            return vsg::BindComputePipeline::create(vsg::ComputePipeline::create(layout, stage));
        }

        vsg::ref_ptr<vsg::Image> createImage(VkImageType type, VkExtent3D extent)
        {
            auto image = vsg::Image::create();
            image->imageType = type;
            image->format = tableFormat;
            image->extent = extent;
            image->mipLevels = 1;
            image->arrayLayers = 1;
            image->samples = VK_SAMPLE_COUNT_1_BIT;
            image->tiling = VK_IMAGE_TILING_OPTIMAL;
            image->usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            return image;
        }

        vsg::ref_ptr<vsg::ImageView> createView(vsg::ref_ptr<vsg::Image> image)
        {
            auto view = vsg::ImageView::create(image, VK_IMAGE_ASPECT_COLOR_BIT);
            view->viewType = image->imageType == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
            return view;
        }

        vsg::ref_ptr<vsg::Sampler> createSampler()
        {
            auto sampler = vsg::Sampler::create();
            sampler->minFilter = sampler->magFilter = VK_FILTER_LINEAR;
            sampler->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampler->addressModeU = sampler->addressModeV = sampler->addressModeW
                = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            return sampler;
        }

        vsg::ref_ptr<vsg::DescriptorImage> sampledDescriptor(
            vsg::ref_ptr<vsg::ImageView> view, uint32_t binding, VkImageLayout layout)
        {
            return vsg::DescriptorImage::create(vsg::ImageInfo::create(createSampler(), view, layout), binding, 0,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        }

        // A storage image's view is not shared with the sampled one (VUID-VkWriteDescriptorSet-descriptorType-00336).
        vsg::ref_ptr<vsg::DescriptorImage> storageDescriptor(vsg::ref_ptr<vsg::Image> image, uint32_t binding)
        {
            return vsg::DescriptorImage::create(
                vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>(), createView(image), VK_IMAGE_LAYOUT_GENERAL),
                binding, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        }

        std::uint32_t groups(int size, int groupSize)
        {
            return static_cast<std::uint32_t>((size + groupSize - 1) / groupSize);
        }
    }

    AerialShare::AerialShare()
        : mImage(createImage(VK_IMAGE_TYPE_3D, { PA::apWidth, PA::apHeight, PA::apSlices }))
        , mParams(vsg::vec4Array::create(paramsVec4s))
    {
        for (auto& v : *mParams)
            v = vsg::vec4(0.f, 0.f, 0.f, 0.f);
        mParams->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
        mImageDescriptor = vsg::DescriptorImage::create(
            vsg::ImageInfo::create(createSampler(), createView(mImage), VK_IMAGE_LAYOUT_GENERAL),
            Pipeline::Descriptors::VIEW_AERIAL_BINDING, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        mParamsDescriptor = vsg::DescriptorBuffer::create(
            mParams, Pipeline::Descriptors::VIEW_AERIAL_PARAMS_BINDING, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    }

    PhysicalAtmospherePass::PhysicalAtmospherePass(vsg::ref_ptr<vsgUtil::CompileContext> compile,
        vsg::ref_ptr<const vsg::Options> shaderOptions, const Settings& settings, std::shared_ptr<AerialShare> share)
        : mCompile(std::move(compile))
        , mShaderOptions(std::move(shaderOptions))
        , mSettings(settings)
        , mShare(std::move(share))
        , mLutNode(vsg::Group::create())
        , mApplyNode(vsg::Group::create())
        , mParams(vsg::vec4Array::create(11))
    {
        for (auto& v : *mParams)
            v = vsg::vec4(0.f, 0.f, 0.f, 0.f);
        mParams->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
        mSky.a = vsg::vec4(PA::bottomRadiusKm, 0.f, 0.f, 0.f);
        mSky.b = vsg::vec4(1.f, 0.f, 0.f, 0.f);
    }

    PhysicalAtmospherePass::~PhysicalAtmospherePass() {}

    bool PhysicalAtmospherePass::shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions)
    {
        bool all = true;
        for (const char* path : { transmittancePath, multiScatterPath, skyViewPath, aerialPath, applyPath })
        {
            auto module = vsg::read_cast<vsg::ShaderModule>(path, shaderOptions);
            if (!module || module->code.empty())
            {
                Log(Debug::Error) << "Physical atmosphere: the compute shader " << path
                                  << " was not found (is slangc missing from this build?); it is off";
                all = false;
            }
        }
        return all;
    }

    bool PhysicalAtmospherePass::build(
        vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth, const VkExtent2D& extent)
    {
        mLutNode->children.clear();
        mApplyNode->children.clear();
        mFailed = false;
        if (!sceneColour || !linearDepth || extent.width == 0 || extent.height == 0 || !mCompile || !mCompile->device)
        {
            mFailed = true;
            return false;
        }
        const bool firstBuild = !mTransmittance;
        if (firstBuild)
        {
            mTransmittance = createImage(VK_IMAGE_TYPE_2D, { PA::transmittanceWidth, PA::transmittanceHeight, 1 });
            mMultiScatter = createImage(VK_IMAGE_TYPE_2D, { PA::multiScatterSize, PA::multiScatterSize, 1 });
            mSkyView = createImage(VK_IMAGE_TYPE_2D, { PA::skyViewWidth, PA::skyViewHeight, 1 });
            mAerial
                = mShare ? mShare->image() : createImage(VK_IMAGE_TYPE_3D, { PA::apWidth, PA::apHeight, PA::apSlices });
            mSkyViewSampled = sampledDescriptor(createView(mSkyView), 0, VK_IMAGE_LAYOUT_GENERAL);
        }
        // The output image of the apply pass, as large as the scene (none when the forward shaders do all of its work).
        if (applyPassNeeded())
        {
            mResult = createImage(VK_IMAGE_TYPE_2D, { extent.width, extent.height, 1 });
            mResultView = createView(mResult);
        }
        else
        {
            mResult = createImage(VK_IMAGE_TYPE_2D, { 1, 1, 1 }); // bound, never written
            mResultView = createView(mResult);
        }

        vsg::DescriptorSetLayoutBindings bindings{
            { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 10, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        };
        auto setLayout = vsg::DescriptorSetLayout::create(bindings);
        auto layout = vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{ setLayout }, vsg::PushConstantRanges{});
        auto transmittance = createPipeline(layout, mShaderOptions, transmittancePath);
        auto multiScatter = createPipeline(layout, mShaderOptions, multiScatterPath);
        auto skyView = createPipeline(layout, mShaderOptions, skyViewPath);
        auto aerial = createPipeline(layout, mShaderOptions, aerialPath);
        auto apply = createPipeline(layout, mShaderOptions, applyPath);
        if (!transmittance || !multiScatter || !skyView || !aerial || !apply)
        {
            mFailed = true;
            return false;
        }

        auto descriptorSet = vsg::DescriptorSet::create(setLayout,
            vsg::Descriptors{ vsg::DescriptorBuffer::create(mParams, 0, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
                storageDescriptor(mTransmittance, 1),
                sampledDescriptor(createView(mTransmittance), 2, VK_IMAGE_LAYOUT_GENERAL),
                storageDescriptor(mMultiScatter, 3),
                sampledDescriptor(createView(mMultiScatter), 4, VK_IMAGE_LAYOUT_GENERAL),
                storageDescriptor(mSkyView, 5), storageDescriptor(mAerial, 6),
                sampledDescriptor(createView(mAerial), 7, VK_IMAGE_LAYOUT_GENERAL),
                sampledDescriptor(sceneColour, 8, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
                sampledDescriptor(linearDepth, 9, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
                storageDescriptor(mResult, 10) });
        auto bindSet = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, descriptorSet);

        const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        // What the last frame's fragment shaders (the sky dome reads the sky view) and compute passes did with the
        // images; the tables and the volume are written whole, so their old contents are dropped.
        const VkPipelineStageFlags beforeSources = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        auto memory = [] {
            return vsg::MemoryBarrier::create(VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        };
        auto discard = [&](vsg::ref_ptr<vsg::Image> image) {
            return vsg::ImageMemoryBarrier::create(0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, range);
        };
        auto between = [] {
            return vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                vsg::MemoryBarrier::create(
                    VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));
        };

        // The three tables: only when their inputs moved.
        auto tables = vsg::Commands::create();
        tables->addChild(vsg::PipelineBarrier::create(beforeSources, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, memory(),
            discard(mTransmittance), discard(mMultiScatter), discard(mSkyView)));
        tables->addChild(transmittance);
        tables->addChild(bindSet);
        tables->addChild(
            vsg::Dispatch::create(groups(PA::transmittanceWidth, 8), groups(PA::transmittanceHeight, 8), 1));
        tables->addChild(between());
        tables->addChild(multiScatter);
        tables->addChild(vsg::Dispatch::create(groups(PA::multiScatterSize, 8), groups(PA::multiScatterSize, 8), 1));
        tables->addChild(between());
        tables->addChild(skyView);
        tables->addChild(vsg::Dispatch::create(groups(PA::skyViewWidth, 8), groups(PA::skyViewHeight, 8), 1));
        // The sky dome reads the sky view in the fragment stage; the volume reads the tables in compute.
        tables->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, vsg::MemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)));
        mRefreshSwitch = vsg::Switch::create();
        mRefreshSwitch->addChild(true, tables);

        // The aerial perspective volume: every frame (it follows the camera's direction).
        auto volume = vsg::Commands::create();
        volume->addChild(vsg::PipelineBarrier::create(
            beforeSources, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, memory(), discard(mAerial)));
        volume->addChild(aerial);
        volume->addChild(bindSet);
        volume->addChild(vsg::Dispatch::create(groups(PA::apWidth, 8), groups(PA::apHeight, 8), 1));
        volume->addChild(between());
        if (mShare)
        {
            // The forward shaders sample the volume in the scene's fragment stage.
            volume->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                vsg::MemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)));
        }

        mLutNode->addChild(mRefreshSwitch);
        if (mSettings.aerial)
            mLutNode->addChild(volume);

        if (applyPassNeeded())
        {
            // After the scene: the scene's colour with the haze, into the result image; it ends in the layout the
            // passes after it sample.
            auto commands = vsg::Commands::create();
            commands->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                vsg::MemoryBarrier::create(
                    VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT),
                discard(mResult)));
            commands->addChild(apply);
            commands->addChild(bindSet);
            commands->addChild(vsg::Dispatch::create(
                groups(static_cast<int>(extent.width), 16), groups(static_cast<int>(extent.height), 16), 1));
            commands->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                vsg::ImageMemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                    VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                    VK_QUEUE_FAMILY_IGNORED, mResult, range)));
            mApplyNode->addChild(commands);
        }

        // Compiled with the first context that is offered: a compute pipeline and its descriptors do not depend on
        // the view or the render pass.
        auto both = vsg::Group::create();
        both->addChild(mLutNode);
        both->addChild(mApplyNode);
        auto compileOnce = mCompile->clone(~vsg::Mask(0));
        bool taken = false;
        compileOnce->contextSelectionFunction = [&taken](vsg::Context&) {
            if (taken)
                return false;
            taken = true;
            return true;
        };
        if (!compileOnce->compile(both) || !taken)
        {
            Log(Debug::Error) << "Physical atmosphere: the compute commands could not be compiled";
            mLutNode->children.clear();
            mApplyNode->children.clear();
            mFailed = true;
            return false;
        }
        // The tables are rebuilt on the first frames after a build (a frame may be dropped).
        mLast.reset();
        mRefreshes = 0;
        mLive.push_back(descriptorSet);
        mLive.push_back(mResult);
        mLive.push_back(tables);
        mLive.push_back(volume);
        return true;
    }

    void PhysicalAtmospherePass::update(const Frame& frame)
    {
        auto* out = reinterpret_cast<float*>(mParams->dataPointer());
        const float radius = PA::cameraRadiusKm(frame.cameraHeightUnits, mSettings.scale);
        const float mie = PA::mieScaleFor(frame.fogDepth, mSettings.haze, weatherGain);
        mCameraRadiusKm = radius;
        mMieScale = mie;
        const float sinE = std::sin(frame.sunElevation);
        const float cosE = std::cos(frame.sunElevation);
        const float illuminance = mSettings.intensity * sunIlluminance;
        const float night = frame.active ? PA::nightWeight(frame.sunElevation) : 0.f;
        const float strength = frame.active && mSettings.aerial ? 1.f : 0.f;
        const bool forwardAerial = mSettings.forward && mSettings.aerial;

        // The camera's rotation only: the tables never need where the camera is, only its height.
        const auto rotationOnly = [](vsg::dmat4 m) {
            m(3, 0) = m(3, 1) = m(3, 2) = 0.0;
            return m;
        };
        const vsg::dmat4 inverse = vsg::inverse(frame.projection * rotationOnly(frame.view));
        const vsg::dvec4 centre = inverse * vsg::dvec4(0.0, 0.0, 0.5, 1.0);
        vsg::dvec3 forward(centre.x / centre.w, centre.y / centre.w, centre.z / centre.w);
        const double forwardLength = vsg::length(forward);
        if (forwardLength > 0.0)
            forward /= forwardLength;
        const vsg::mat4 matrix(inverse);

        const float values[]{ radius, mie, illuminance, sinE, frame.sunAzimuth.x * cosE, frame.sunAzimuth.y * cosE,
            sinE, 0.f, static_cast<float>(forward.x), static_cast<float>(forward.y), static_cast<float>(forward.z),
            static_cast<float>(mResult ? mResult->extent.width : 0), PA::kmPerUnit(mSettings.scale), strength, night,
            static_cast<float>(mResult ? mResult->extent.height : 0), frame.nightColour.x, frame.nightColour.y,
            frame.nightColour.z, 0.f };
        std::copy(std::begin(values), std::end(values), out);
        std::copy(matrix.data(), matrix.data() + 16, out + 20);
        // Task 0388: the height fog (density 0 is off: the shader skips it, so the pixels are as without).
        const float fogDensity = frame.active && mSettings.aerial && mSettings.heightFog
            ? HeightFog::groundDensity(frame.fogDepth, frame.sunElevation, mSettings.heightFogDensity)
            : 0.f;
        const float fogInvHeight = 1.f / std::max(mSettings.heightFogHeight, 1.f);
        const float fogValues[]{ fogDensity, fogInvHeight, frame.cameraHeightUnits - frame.groundHeightUnits,
            HeightFog::maxOpacity, 0.f, 0.f, 0.f, 0.f };
        std::copy(std::begin(fogValues), std::end(fogValues), out + 36);
        out[40]
            = forwardAerial ? 1.f : 0.f; // hf1.x: the apply pass leaves the aerial perspective to the forward shaders
        out[41] = mSettings.debugDepth && !forwardAerial ? 1.f : 0.f; // hf1.y: the distance debug view (stage 2)
        // hf1.z: 1 clips the air at the planet's sphere as before task 0421 (OPENEDEN_AERIAL_SPHERE_CLIP, a developer
        // aid).
        static const bool sphereClip = std::getenv("OPENEDEN_AERIAL_SPHERE_CLIP") != nullptr;
        out[42] = sphereClip ? 1.f : 0.f;
        mParams->dirty();
        if (mShare)
        {
            // A developer aid for before/after frames: OPENEDEN_NO_REFLECTION_HAZE leaves the reflections unhazed.
            static const bool noReflectionHaze = std::getenv("OPENEDEN_NO_REFLECTION_HAZE") != nullptr;
            static const bool noSkyLayerColour = std::getenv("OPENEDEN_NO_SKY_LAYER_COLOUR") != nullptr;
            auto* forwardOut = reinterpret_cast<float*>(mShare->params()->dataPointer());
            const float forwardValues[]{ PA::kmPerUnit(mSettings.scale), forwardAerial ? strength : 0.f, illuminance,
                night, frame.nightColour.x, frame.nightColour.y, frame.nightColour.z, 0.f,
                // reserved.x (task 0404 stage 3): 1 when the volume is live, so the water's reflection and the
                // screen-space reflections can take the haze themselves under `post` composition too.
                noReflectionHaze ? 0.f : strength, 0.f, 0.f, 0.f };
            std::copy(std::begin(forwardValues), std::end(forwardValues), forwardOut);
            // reserved.y (task 0404 stage 4): the sky layers take the physical sky's colour while the volume is live.
            forwardOut[9] = noSkyLayerColour ? 0.f : strength;
            mShare->params()->dirty();
        }

        mSky.a = vsg::vec4(radius, sinE, illuminance, night);
        mSky.b = vsg::vec4(frame.sunAzimuth.x, frame.sunAzimuth.y, 0.f, 0.f);

        if (!mRefreshSwitch)
            return;
        if (!frame.active)
        {
            mRefreshSwitch->setAllChildren(false);
            return;
        }
        PA::LutInputs inputs;
        inputs.sunElevation = frame.sunElevation;
        inputs.cameraRadius = radius;
        inputs.mieScale = mie;
        const bool refresh = PA::lutNeedsRefresh(mLast, inputs);
        mRefreshSwitch->setAllChildren(refresh);
        if (refresh)
        {
            // A frame that is never recorded must not leave the tables empty: the first few refreshes repeat.
            ++mRefreshes;
            if (mRefreshes >= refreshFramesAfterBuild)
            {
                mLast = inputs;
                mRefreshes = 0;
            }
        }
    }
}
