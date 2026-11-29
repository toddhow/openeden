#include "dof.hpp"

#include <algorithm>
#include <cstdlib>

#include <vsg/commands/Commands.h>
#include <vsg/commands/Dispatch.h>
#include <vsg/commands/PipelineBarrier.h>
#include <vsg/io/read.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/ComputePipeline.h>
#include <vsg/state/DescriptorBuffer.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/state/PushConstants.h>
#include <vsg/state/Sampler.h>
#include <vsg/vk/Context.h>
#include <vsg/vk/DeviceMemory.h>

#include <components/debug/debuglog.hpp>

namespace Render
{
    namespace
    {
        const char* const focusPath = "post/main.doffocus.spv";
        const char* const cocPath = "post/main.dofcoc.spv";
        const char* const blurPath = "post/main.dofblur.spv";
        constexpr VkFormat imageFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        // files/shaders/post/dof.slang: cocMain and blurMain are 16 by 16 threads.
        constexpr std::uint32_t groupSize = 16;

        vsg::ref_ptr<vsg::BindComputePipeline> createPipeline(
            vsg::ref_ptr<vsg::PipelineLayout> layout, vsg::ref_ptr<const vsg::Options> shaderOptions, const char* path)
        {
            auto module = vsg::read_cast<vsg::ShaderModule>(path, shaderOptions);
            if (!module || module->code.empty())
            {
                Log(Debug::Error) << "Depth of field: the compute shader " << path
                                  << " was not found (is slangc missing from this build?)";
                return {};
            }
            auto stage = vsg::ShaderStage::create(VK_SHADER_STAGE_COMPUTE_BIT, "main", module);
            return vsg::BindComputePipeline::create(vsg::ComputePipeline::create(layout, stage));
        }

        vsg::ref_ptr<vsg::Image> createImage(const VkExtent2D& extent)
        {
            auto image = vsg::Image::create();
            image->imageType = VK_IMAGE_TYPE_2D;
            image->format = imageFormat;
            image->extent = { extent.width, extent.height, 1 };
            image->mipLevels = 1;
            image->arrayLayers = 1;
            image->samples = VK_SAMPLE_COUNT_1_BIT;
            image->tiling = VK_IMAGE_TILING_OPTIMAL;
            image->usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            return image;
        }

        vsg::ref_ptr<vsg::Sampler> createSampler(VkFilter filter)
        {
            auto sampler = vsg::Sampler::create();
            sampler->minFilter = sampler->magFilter = filter;
            sampler->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampler->addressModeU = sampler->addressModeV = sampler->addressModeW
                = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            return sampler;
        }

        vsg::ref_ptr<vsg::DescriptorImage> sampled(
            vsg::ref_ptr<vsg::ImageView> view, uint32_t binding, VkImageLayout layout, VkFilter filter)
        {
            return vsg::DescriptorImage::create(vsg::ImageInfo::create(createSampler(filter), view, layout), binding, 0,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        }

        // A storage image's view is not shared with the sampled one (VUID-VkWriteDescriptorSet-descriptorType-00336).
        vsg::ref_ptr<vsg::DescriptorImage> storage(vsg::ref_ptr<vsg::Image> image, uint32_t binding)
        {
            return vsg::DescriptorImage::create(
                vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>(),
                    vsg::ImageView::create(image, VK_IMAGE_ASPECT_COLOR_BIT), VK_IMAGE_LAYOUT_GENERAL),
                binding, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        }
    }

    DofPass::DofPass(vsg::ref_ptr<vsgUtil::CompileContext> compile, vsg::ref_ptr<const vsg::Options> shaderOptions,
        const Settings& settings)
        : mCompile(std::move(compile))
        , mShaderOptions(std::move(shaderOptions))
        , mSettings(settings)
        , mNode(vsg::Group::create())
        , mPushA(vsg::vec4Value::create(vsg::vec4(0.f, 0.f, 0.f, 0.f)))
        , mPushB(vsg::vec4Value::create(vsg::vec4(0.f, 0.f, 0.f, 0.f)))
        , mPushC(vsg::vec4Value::create(vsg::vec4(0.f, 0.f, 0.f, 0.f)))
    {
    }

    DofPass::~DofPass() {}

    bool DofPass::shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions)
    {
        bool all = true;
        for (const char* path : { focusPath, cocPath, blurPath })
        {
            auto module = vsg::read_cast<vsg::ShaderModule>(path, shaderOptions);
            if (!module || module->code.empty())
            {
                Log(Debug::Error) << "Depth of field: the compute shader " << path
                                  << " was not found (is slangc missing from this build?); it is off";
                all = false;
            }
        }
        return all;
    }

    bool DofPass::build(
        vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth, const VkExtent2D& extent)
    {
        mNode->children.clear();
        mResultView = {};
        if (!sceneColour || !linearDepth || extent.width == 0 || extent.height == 0 || !mCompile || !mCompile->device)
            return false;
        mExtent = extent;
        mFirstFrame = true;

        mCoc = createImage(extent);
        mResult = createImage(extent);
        mResultView = vsg::ImageView::create(mResult, VK_IMAGE_ASPECT_COLOR_BIT);

        // OPENEDEN_DOF_TRACE (test aid): the focus buffer is host visible so beginFrame can log what the rule picked.
        mTrace = std::getenv("OPENEDEN_DOF_TRACE") != nullptr;
        auto focusBuffer = vsg::createBufferAndMemory(mCompile->device, sizeof(vsg::vec4),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE,
            mTrace ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                   : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        mFocusBuffer = focusBuffer;
        if (!focusBuffer)
        {
            Log(Debug::Error) << "Depth of field: no memory for the focus buffer";
            mResultView = {};
            return false;
        }

        vsg::DescriptorSetLayoutBindings bindings{
            { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        };
        auto setLayout = vsg::DescriptorSetLayout::create(bindings);
        auto layout = vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{ setLayout },
            vsg::PushConstantRanges{
                { VK_SHADER_STAGE_COMPUTE_BIT, 0, static_cast<uint32_t>(3 * sizeof(vsg::vec4)) } });
        auto focus = createPipeline(layout, mShaderOptions, focusPath);
        auto coc = createPipeline(layout, mShaderOptions, cocPath);
        auto blur = createPipeline(layout, mShaderOptions, blurPath);
        if (!focus || !coc || !blur)
        {
            mResultView = {};
            return false;
        }

        auto focusDescriptor = vsg::DescriptorBuffer::create(
            vsg::BufferInfoList{ vsg::BufferInfo::create(focusBuffer, 0, sizeof(vsg::vec4)) }, 5, 0,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        auto descriptorSet = vsg::DescriptorSet::create(setLayout,
            vsg::Descriptors{ sampled(sceneColour, 0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_FILTER_LINEAR),
                sampled(linearDepth, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_FILTER_NEAREST), storage(mCoc, 2),
                sampled(vsg::ImageView::create(mCoc, VK_IMAGE_ASPECT_COLOR_BIT), 3, VK_IMAGE_LAYOUT_GENERAL,
                    VK_FILTER_LINEAR),
                storage(mResult, 4), focusDescriptor });
        auto bindSet = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, descriptorSet);

        const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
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
        const auto groups = [](std::uint32_t n) { return (n + groupSize - 1) / groupSize; };

        auto commands = vsg::Commands::create();
        // What the scene passes wrote, and what the last frame's blur read of the images and the focus buffer.
        commands->addChild(
            vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                vsg::MemoryBarrier::create(
                    VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT),
                discard(mCoc), discard(mResult)));
        // The pipeline first: a push constant is recorded against the layout of the pipeline bound last. The three
        // pipelines share one layout.
        commands->addChild(focus);
        commands->addChild(bindSet);
        commands->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT, 0, mPushA));
        commands->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT, sizeof(vsg::vec4), mPushB));
        commands->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT, 2 * sizeof(vsg::vec4), mPushC));
        commands->addChild(vsg::Dispatch::create(1, 1, 1));
        commands->addChild(between());
        commands->addChild(coc);
        commands->addChild(vsg::Dispatch::create(groups(extent.width), groups(extent.height), 1));
        commands->addChild(between());
        commands->addChild(blur);
        commands->addChild(vsg::Dispatch::create(groups(extent.width), groups(extent.height), 1));
        commands->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
            vsg::ImageMemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                VK_QUEUE_FAMILY_IGNORED, mResult, range)));

        // Compiled with the first context that is offered: a compute pipeline and its descriptors do not depend on
        // the view or the render pass.
        auto compileOnce = mCompile->clone(~vsg::Mask(0));
        bool taken = false;
        compileOnce->contextSelectionFunction = [&taken](vsg::Context&) {
            if (taken)
                return false;
            taken = true;
            return true;
        };
        mNode->children.push_back(commands);
        if (!compileOnce->compile(mNode) || !taken)
        {
            Log(Debug::Error) << "Depth of field: the compute commands could not be compiled";
            mNode->children.clear();
            mResultView = {};
            return false;
        }
        mLive.push_back(commands);
        mLive.push_back(focusBuffer);
        mLive.push_back(mCoc);
        mLive.push_back(mResult);
        return true;
    }

    void DofPass::beginFrame(float dt, float focalPixels)
    {
        const float height = static_cast<float>(mExtent.height);
        const float maxBlur = std::clamp(mSettings.maxBlurFraction, 0.f, 0.1f) * height;
        mPushA->set(vsg::vec4(mSettings.focusMeters, mSettings.focalLengthMeters, mSettings.fNumber, focalPixels));
        mPushB->set(vsg::vec4(maxBlur, static_cast<float>(Dof::clampTaps(mSettings.taps)), dt, mSettings.focusSpeed));
        mPushC->set(vsg::vec4(static_cast<float>(mExtent.width), height, mFirstFrame ? 1.f : 0.f, 0.f));
        mFirstFrame = false;
        if (mTrace && mFocusBuffer && mCompile && mCompile->device && (++mTraceFrame % 30) == 0)
        {
            if (auto memory = mFocusBuffer->getDeviceMemory(mCompile->device->deviceID))
            {
                void* mapped = nullptr;
                if (memory->map(
                        mFocusBuffer->getMemoryOffset(mCompile->device->deviceID), sizeof(vsg::vec4), 0, &mapped)
                        == VK_SUCCESS
                    && mapped)
                {
                    const auto* v = static_cast<const float*>(mapped);
                    Log(Debug::Info) << "DOFTRACE frame " << mTraceFrame << " focus " << v[0] << " m, target " << v[1]
                                     << " m, valid reads " << v[2] << " of 5, fixed " << v[3];
                    memory->unmap();
                }
            }
        }
    }
}
