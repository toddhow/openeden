#include "lightningribbon.hpp"

#include <algorithm>
#include <cmath>

#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexDraw.h>
#include <vsg/state/ArrayState.h>

#include <components/misc/constants.hpp>
#include <components/pipeline/builder.hpp>
#include <components/pipeline/graphics.hpp>
#include <components/vsgutil/compilecontext.hpp>

namespace MWRender
{
    namespace
    {
        // The default shader's unlit colour mode (files/shaders/lib/material/terms.glsl): the vertex colour is the
        // output colour, alpha included (the same as Render::DebugGeometry).
        constexpr uint32_t sUnlitColorMode = 3;
    }

    LightningRibbon::LightningRibbon(const Pipeline::Builder& builder, vsg::ref_ptr<vsgUtil::CompileContext> compile)
        : mBuilder(builder)
        , mCompile(std::move(compile))
        , mRoot(vsg::Group::create())
        , mScratch(Render::LightningBolt::maxVertices)
    {
    }

    // Built at the first bolt, not in the constructor: the views are registered with the compile manager after the
    // renderer's constructor, and a pipeline compiled before that has nothing for them to bind (a crash in
    // BindGraphicsPipeline::record; Rain and DebugGeometry also build their contents late).
    void LightningRibbon::create()
    {
        const std::size_t capacity = Render::LightningBolt::maxVertices;
        mPositions = vsg::vec3Array::create(capacity);
        mColours = vsg::vec4Array::create(capacity);
        mPositions->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
        mColours->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;

        Pipeline::Options options;
        options.shader.addMode(Pipeline::Mode::VERTEX);
        options.shader.addMode(Pipeline::Mode::COLOR);
        options.colorMode = sUnlitColorMode;
        options.primitiveTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        options.cullMode = VK_CULL_MODE_NONE;
        options.blend = true;
        // Destination alpha is left as the scene wrote it: later passes read it.
        options.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        options.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        options.depthWrite = false;
        options.depthTest = true;

        mDraw = vsg::VertexDraw::create();
        mDraw->assignArrays({ mPositions, mColours });
        mDraw->vertexCount = 0;
        mDraw->instanceCount = 1;

        auto stateGroup = vsg::StateGroup::create();
        stateGroup->stateCommands = { mBuilder.graphics->getOrCreate(options) };
        // A bolt takes no part in intersection tests.
        stateGroup->prototypeArrayState = vsg::NullArrayState::create();
        stateGroup->addChild(mDraw);
        mCompile->compile(stateGroup);
        mRoot->addChild(stateGroup);
    }

    void LightningRibbon::clear()
    {
        if (mDrawnVertices == 0 || !mDraw)
            return;
        mDrawnVertices = 0;
        mDraw->vertexCount = 0;
    }

    void LightningRibbon::update(const Render::LightningBolt::Bolt& bolt, const vsg::vec3& eyeMeters,
        const vsg::vec2& originUnits, float brightness, float scale)
    {
        const std::size_t count
            = Render::LightningBolt::buildRibbon(bolt, eyeMeters, brightness, mScratch.data(), mScratch.size());
        if (count == 0)
        {
            clear();
            return;
        }
        if (!mDraw)
            create();
        const float units = Constants::UnitsPerMeter;
        const float k = std::isfinite(scale) ? std::clamp(scale, 1e-4f, 1.f) : 1.f;
        const vsg::vec3 eye(
            originUnits.x + eyeMeters.x * units, originUnits.y + eyeMeters.y * units, eyeMeters.z * units);
        auto& positions = *mPositions;
        auto& colours = *mColours;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& v = mScratch[i];
            const vsg::vec3 world(
                originUnits.x + v.position.x * units, originUnits.y + v.position.y * units, v.position.z * units);
            positions[i] = eye + (world - eye) * k;
            colours[i] = v.colour;
        }
        mDrawnVertices = count;
        mDraw->vertexCount = static_cast<uint32_t>(count);
        mPositions->dirty();
        mColours->dirty();
    }
}
