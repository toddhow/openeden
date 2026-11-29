#include "water.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

#include <vsg/commands/Draw.h>
#include <vsg/io/Options.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/utils/SharedObjects.h>

#include <components/animation/transform.hpp>
#include <components/pipeline/bindings.hpp>
#include <components/pipeline/builder.hpp>
#include <components/pipeline/graphics.hpp>
#include <components/pipeline/sets.hpp>
#include <components/render/farsea.hpp>
#include <components/resource/resourcesystem.hpp>
#include <components/settings/values.hpp>
#include <components/vsgutil/readimage.hpp>
#include <components/vsgutil/share.hpp>
#include <vsg/nodes/Transform.h>

namespace MWRender
{
    class CellSurfaceTransform : public vsg::Inherit<vsg::Transform, CellSurfaceTransform>
    {
    public:
        vsg::vec3 translation;
        vsg::vec3 scale{ 1.f, 1.f, 1.f };
        /// The bottom row's first three entries (an affine matrix has 0 there; the water vertex stage reads them).
        std::array<float, 3> look{};

        vsg::dmat4 transform(const vsg::dmat4& in) const override
        {
            const vsg::dmat4 matrix(scale[0], 0.0, 0.0, 0.0, 0.0, scale[1], 0.0, 0.0, 0.0, 0.0, scale[2], 0.0,
                translation[0], translation[1], translation[2], 1.0);
            vsg::dmat4 result = in * matrix;
            // The bottom row is set AFTER the product: a non-zero row in `matrix` would add the view's translation
            // times the payload to the matrix's linear part.
            result(0, 3) = look[0];
            result(1, 3) = look[1];
            result(2, 3) = look[2];
            return result;
        }
    };

    Water::Water(Resource::ResourceSystem* resourceSystem)
    {
        mTransform = new Anim::Transform;

        // Task 0377: with the physical atmosphere the surface writes its linear depth to the G-buffer (the haze applies
        // by that depth and took the sea for sky); Pipeline::Graphics drops the mode when there is no G-buffer.
        std::vector<Pipeline::Mode> modes{ Pipeline::Mode::BUMP_MAP };
        std::vector<Pipeline::Mode> cellModes{ Pipeline::Mode::BUMP_MAP, Pipeline::Mode::WATER_CELL };
        // OPENEDEN_NO_WATER_DEPTH (a developer aid, docs/debug-environment-variables.md) leaves the mode out, for
        // frames of the old behaviour from the same executable.
        if (Settings::rendering().mPhysicalAtmosphere && std::getenv("OPENEDEN_NO_WATER_DEPTH") == nullptr)
        {
            modes.push_back(Pipeline::Mode::WATER_DEPTH);
            cellModes.push_back(Pipeline::Mode::WATER_DEPTH);
        }
        Pipeline::Options pipelineOptions{ .shader = { "water", { Pipeline::modes(modes) } },
            .primitiveTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
            .depthWrite = false,
            .cullMode = VK_CULL_MODE_NONE };

        auto pipeline = resourceSystem->builder->graphics->getOrCreate(pipelineOptions);
        auto layout = pipeline->pipeline->layout;

        auto image = vsgUtil::readImage("water_nm.png", resourceSystem->textureOptions);
        auto sampler = resourceSystem->builder->createSampler();
        vsgUtil::share_if(resourceSystem->textureOptions->sharedObjects, sampler);
        auto bumpMap = vsg::DescriptorImage::create(sampler, image, Pipeline::Descriptors::BUMP_UNIT);
        auto bds = vsg::BindDescriptorSet::create(
            VK_PIPELINE_BIND_POINT_GRAPHICS, layout, Pipeline::TEXTURE_SET, vsg::Descriptors{ bumpMap });

        auto sg = vsg::StateGroup::create();
        sg->stateCommands = { pipeline, bds };
        sg->children = { vsg::Draw::create(4, 1, 0, 0) };

        mTransform->addChild(sg);

        // The cell-bounded surface: the same shader and bump map with WATER_CELL, which places a unit quad by the
        // node's transform (water/main.vert). The pipeline is made here so that it is compiled with the rest of the
        // water.
        Pipeline::Options cellOptions = pipelineOptions;
        cellOptions.shader = { "water", { Pipeline::modes(cellModes) } };
        auto cellPipeline = resourceSystem->builder->graphics->getOrCreate(cellOptions);
        auto cellBds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, cellPipeline->pipeline->layout,
            Pipeline::TEXTURE_SET, vsg::Descriptors{ bumpMap });
        mCellGroup = vsg::StateGroup::create();
        mCellGroup->stateCommands = { cellPipeline, cellBds };
        mCellDraw = vsg::Draw::create(4, 1, 0, 0);

        mGlobal = vsg::Switch::create();
        mGlobal->addChild(vsg::MASK_ALL, mTransform);
        auto root = vsg::Group::create();
        root->children = { mGlobal, mCellGroup };
        mNode = root;
    }

    Water::~Water() {}

    void Water::setHeight(float h)
    {
        mHeight = h;
        applyGlobal();
    }

    void Water::setGlobalVisible(bool visible)
    {
        mGlobalVisible = visible;
        applyGlobal();
    }

    void Water::applyGlobal()
    {
        // The game's own plane wins when it is shown; otherwise the far sea is, at its own level.
        const bool farSea = !mGlobalVisible && mFarSea.has_value();
        mTransform->translation.z = farSea ? *mFarSea : mHeight;
        mGlobal->setAllChildren(mGlobalVisible || farSea);
    }

    void Water::setFarSea(std::optional<float> level)
    {
        if (mFarSea == level)
            return;
        mFarSea = level;
        applyGlobal();
        // The cell surfaces already drawn at the new level are covered by the plane; the ones that were left out for
        // the old level are drawn again when the level goes. Cells are rebuilt by the next setCellWater.
        for (auto& node : mCellNodes)
            syncCellNode(node.mTransform);
    }

    void Water::syncCellNode(const vsg::ref_ptr<CellSurfaceTransform>& transform)
    {
        auto& children = mCellGroup->children;
        const bool covered = Render::FarSea::coveredBySea(mFarSea, transform->translation.z);
        const auto present = std::find_if(children.begin(), children.end(),
            [&](const vsg::ref_ptr<vsg::Node>& child) { return child.get() == transform.get(); });
        if (covered && present != children.end())
            children.erase(present);
        else if (!covered && present == children.end())
            mCellGroup->addChild(transform);
    }

    bool Water::isUnderwater(const vsg::vec3& pos) const
    {
        if (!mCells.empty() && !mGlobalVisible)
            return mCells.isUnderwater(pos.x, pos.y, pos.z);
        return pos.z < mTransform->translation.z;
    }

    void Water::setCellWater(
        std::int32_t x, std::int32_t y, float size, float height, const std::optional<Render::WaterLook::Look>& look)
    {
        if (!mCells.set(x, y, size, height))
            return;
        auto found = std::find_if(
            mCellNodes.begin(), mCellNodes.end(), [&](const CellNode& n) { return n.mX == x && n.mY == y; });
        if (found == mCellNodes.end())
        {
            CellNode node{ x, y, vsg::ref_ptr<CellSurfaceTransform>(new CellSurfaceTransform) };
            node.mTransform->addChild(mCellDraw);
            mCellNodes.push_back(std::move(node));
            found = mCellNodes.end() - 1;
        }
        // The unit quad's south-west corner is at the transform's translation; the scale makes it a cell.
        found->mTransform->translation = { x * size, y * size, height };
        found->mTransform->scale = { size, size, 1.f };
        found->mTransform->look = look ? Render::WaterLook::pack(*look) : std::array<float, 3>{};
        syncCellNode(found->mTransform);
    }

    void Water::removeCellWater(std::int32_t x, std::int32_t y)
    {
        if (!mCells.remove(x, y))
            return;
        const auto found = std::find_if(
            mCellNodes.begin(), mCellNodes.end(), [&](const CellNode& n) { return n.mX == x && n.mY == y; });
        if (found == mCellNodes.end())
            return;
        auto& children = mCellGroup->children;
        const vsg::Node* target = found->mTransform.get();
        children.erase(std::remove_if(children.begin(), children.end(),
                           [target](const vsg::ref_ptr<vsg::Node>& child) { return child.get() == target; }),
            children.end());
        mCellNodes.erase(found);
    }
}
