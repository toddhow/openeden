#include "motionblur.hpp"

#include <algorithm>

#include <vsg/commands/Commands.h>
#include <vsg/commands/Dispatch.h>
#include <vsg/commands/PipelineBarrier.h>
#include <vsg/io/read.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/ComputePipeline.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/state/PushConstants.h>
#include <vsg/state/Sampler.h>

#include <components/debug/debuglog.hpp>

namespace Render
{
    namespace
    {
        const char* const blurPath = "post/main.motionblur.spv";
        constexpr VkFormat imageFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        // files/shaders/post/motionblur.slang: blurMain is 16 by 16 threads.
        constexpr std::uint32_t groupSize = 16;

        vsg::ref_ptr<vsg::Sampler> createSampler(VkFilter filter)
        {
            auto sampler = vsg::Sampler::create();
            sampler->minFilter = sampler->magFilter = filter;
            sampler->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampler->addressModeU = sampler->addressModeV = sampler->addressModeW
                = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            return sampler;
        }

        vsg::ref_ptr<vsg::DescriptorImage> sampled(vsg::ref_ptr<vsg::ImageView> view, uint32_t binding, VkFilter filter)
        {
            return vsg::DescriptorImage::create(
                vsg::ImageInfo::create(createSampler(filter), view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL), binding,
                0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        }
    }

    MotionBlurPass::MotionBlurPass(vsg::ref_ptr<vsgUtil::CompileContext> compile,
        vsg::ref_ptr<const vsg::Options> shaderOptions, const Settings& settings)
        : mCompile(std::move(compile))
        , mShaderOptions(std::move(shaderOptions))
        , mSettings(settings)
        , mNode(vsg::Group::create())
        , mMatrix(vsg::mat4Value::create(vsg::mat4()))
        , mPushA(vsg::vec4Value::create(vsg::vec4(0.f, 0.f, 0.f, 0.f)))
        , mPushB(vsg::vec4Value::create(vsg::vec4(1.f, 1.f, 1.f, 1.f)))
    {
    }

    MotionBlurPass::~MotionBlurPass() {}

    bool MotionBlurPass::shadersAvailable(vsg::ref_ptr<const vsg::Options> shaderOptions)
    {
        auto module = vsg::read_cast<vsg::ShaderModule>(blurPath, shaderOptions);
        if (!module || module->code.empty())
        {
            Log(Debug::Error) << "Motion blur: the compute shader " << blurPath
                              << " was not found (is slangc missing from this build?); it is off";
            return false;
        }
        return true;
    }

    bool MotionBlurPass::build(vsg::ref_ptr<vsg::ImageView> sceneColour, vsg::ref_ptr<vsg::ImageView> linearDepth,
        vsg::ref_ptr<vsg::ImageView> velocity, const VkExtent2D& extent)
    {
        mNode->children.clear();
        mResultView = {};
        if (!sceneColour || !linearDepth || !velocity || extent.width == 0 || extent.height == 0 || !mCompile
            || !mCompile->device)
            return false;
        mExtent = extent;

        mResult = vsg::Image::create();
        mResult->imageType = VK_IMAGE_TYPE_2D;
        mResult->format = imageFormat;
        mResult->extent = { extent.width, extent.height, 1 };
        mResult->mipLevels = 1;
        mResult->arrayLayers = 1;
        mResult->samples = VK_SAMPLE_COUNT_1_BIT;
        mResult->tiling = VK_IMAGE_TILING_OPTIMAL;
        mResult->usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        mResultView = vsg::ImageView::create(mResult, VK_IMAGE_ASPECT_COLOR_BIT);

        vsg::DescriptorSetLayoutBindings bindings{
            { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
            { 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        };
        auto setLayout = vsg::DescriptorSetLayout::create(bindings);
        auto layout = vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{ setLayout },
            vsg::PushConstantRanges{
                { VK_SHADER_STAGE_COMPUTE_BIT, 0, static_cast<uint32_t>(sizeof(vsg::mat4) + 2 * sizeof(vsg::vec4)) } });
        auto module = vsg::read_cast<vsg::ShaderModule>(blurPath, mShaderOptions);
        if (!module || module->code.empty())
        {
            Log(Debug::Error) << "Motion blur: the compute shader " << blurPath << " was not found";
            mResultView = {};
            return false;
        }
        auto stage = vsg::ShaderStage::create(VK_SHADER_STAGE_COMPUTE_BIT, "main", module);
        auto pipeline = vsg::BindComputePipeline::create(vsg::ComputePipeline::create(layout, stage));

        auto resultDescriptor = vsg::DescriptorImage::create(
            vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>(),
                vsg::ImageView::create(mResult, VK_IMAGE_ASPECT_COLOR_BIT), VK_IMAGE_LAYOUT_GENERAL),
            3, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        auto descriptorSet = vsg::DescriptorSet::create(setLayout,
            vsg::Descriptors{ sampled(sceneColour, 0, VK_FILTER_LINEAR), sampled(linearDepth, 1, VK_FILTER_NEAREST),
                sampled(velocity, 2, VK_FILTER_NEAREST), resultDescriptor });
        auto bindSet = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, descriptorSet);

        const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        auto commands = vsg::Commands::create();
        // What the scene and velocity passes wrote, and what the last frame's tonemap read of the result.
        commands->addChild(
            vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                vsg::MemoryBarrier::create(
                    VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT),
                vsg::ImageMemoryBarrier::create(0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, mResult, range)));
        // The pipeline first: a push constant is recorded against the layout of the pipeline bound last.
        commands->addChild(pipeline);
        commands->addChild(bindSet);
        commands->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT, 0, mMatrix));
        commands->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT, sizeof(vsg::mat4), mPushA));
        commands->addChild(
            vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT, sizeof(vsg::mat4) + sizeof(vsg::vec4), mPushB));
        const auto groups = [](std::uint32_t n) { return (n + groupSize - 1) / groupSize; };
        commands->addChild(vsg::Dispatch::create(groups(extent.width), groups(extent.height), 1));
        commands->addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
            vsg::ImageMemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                VK_QUEUE_FAMILY_IGNORED, mResult, range)));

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
            Log(Debug::Error) << "Motion blur: the compute commands could not be compiled";
            mNode->children.clear();
            mResultView = {};
            return false;
        }
        mLive.push_back(commands);
        mLive.push_back(mResult);
        return true;
    }

    void MotionBlurPass::beginFrame(float dt, const vsg::mat4& toPreviousClip, float projectionX, float projectionY)
    {
        const float height = static_cast<float>(mExtent.height);
        const float maxBlur = std::clamp(mSettings.maxBlurFraction, 0.f, 0.2f) * height;
        mMatrix->set(toPreviousClip);
        mPushA->set(vsg::vec4(MotionBlur::shutterScale(mSettings.shutterSeconds, dt), maxBlur,
            static_cast<float>(MotionBlur::clampTaps(mSettings.taps)), 0.f));
        mPushB->set(vsg::vec4(projectionX, projectionY, static_cast<float>(mExtent.width), height));
    }
}
