#ifndef VSGOPENMW_MWRENDER_WATER_H
#define VSGOPENMW_MWRENDER_WATER_H

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <vsg/commands/Draw.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/Switch.h>

#include <components/misc/vsgmath.hpp>
#include <components/render/watercells.hpp>
#include <components/render/waterlook.hpp>
#include <components/vsgutil/composite.hpp>

namespace Resource
{
    class ResourceSystem;
}
namespace Anim
{
    class Transform;
}
namespace MWRender
{
    /// Task 0403: the placement of one cell surface (translation and scale, as Anim::Transform), which also carries
    /// three floats in the bottom row of its matrix (components/render/waterlook.hpp says why and how).
    class CellSurfaceTransform;

    class Water : public vsgUtil::Composite<vsg::Node>
    {
        vsg::ref_ptr<Anim::Transform> mTransform;
        // Task 0129: the infinite plane is one child of a switch, and the cell-bounded surfaces hang under a state
        // group of their own; Morrowind uses the first, a neutral exterior of a game pack the second.
        vsg::ref_ptr<vsg::Switch> mGlobal;
        vsg::ref_ptr<vsg::StateGroup> mCellGroup;
        vsg::ref_ptr<vsg::Draw> mCellDraw;
        Render::WaterCells mCells;
        struct CellNode
        {
            std::int32_t mX;
            std::int32_t mY;
            vsg::ref_ptr<CellSurfaceTransform> mTransform;
        };
        std::vector<CellNode> mCellNodes;
        // Task 0428: the far sea, the infinite plane drawn at a neutral world's default water level while the cell
        // surfaces carry the squares near the player. mHeight is what setHeight gave (the game's own water).
        std::optional<float> mFarSea;
        float mHeight = 0.f;
        void applyGlobal();
        void syncCellNode(const vsg::ref_ptr<CellSurfaceTransform>& transform);

    public:
        Water(Resource::ResourceSystem* resourceSystem);
        ~Water();

        void setHeight(float height);
        /// With cell surfaces in play the infinite plane is hidden (and shown again by setGlobalVisible(true)).
        void setGlobalVisible(bool visible);
        bool globalVisible() const { return mGlobalVisible; }
        /// Task 0428: draws the infinite plane at `level` (the sea of a neutral world) although the cell surfaces are
        /// in play, or stops (none). Cell surfaces at that level are not drawn (the plane covers them). It changes
        /// nothing of `isUnderwater`, which still follows the cell surfaces.
        void setFarSea(std::optional<float> level);
        const std::optional<float>& farSea() const { return mFarSea; }
        bool isUnderwater(const vsg::vec3& pos) const;

        /// Task 0129: a surface of `size` units over the grid square (x, y) at `height`; replaces the one there.
        /// `look` (task 0403): the water type's colours and murk for the depth look, or none.
        void setCellWater(std::int32_t x, std::int32_t y, float size, float height,
            const std::optional<Render::WaterLook::Look>& look = std::nullopt);
        void removeCellWater(std::int32_t x, std::int32_t y);
        std::size_t cellWaterCount() const { return mCells.size(); }

        /*
        /// adds an emitter, position will be tracked automatically using its scene node
        void addEmitter (const MWWorld::Ptr& ptr, float scale = 1.f, float force = 1.f);
        void removeEmitter (const MWWorld::Ptr& ptr);
        void updateEmitterPtr (const MWWorld::Ptr& old, const MWWorld::Ptr& ptr);
        void emitRipple(const vsg::vec3& pos);
        void removeCell(const MWWorld::CellStore* store); ///< remove all emitters in this cell
        void clearRipples();
        */
    private:
        bool mGlobalVisible = true;
    };
}

#endif
