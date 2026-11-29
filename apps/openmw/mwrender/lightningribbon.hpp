#ifndef OPENEDEN_MWRENDER_LIGHTNINGRIBBON_H
#define OPENEDEN_MWRENDER_LIGHTNINGRIBBON_H

#include <cstddef>
#include <vector>

#include <vsg/core/Array.h>
#include <vsg/maths/vec3.h>
#include <vsg/nodes/Group.h>

#include <components/render/lightningbolt.hpp>

namespace Pipeline
{
    class Builder;
}
namespace vsgUtil
{
    class CompileContext;
}
namespace vsg
{
    class VertexDraw;
}

namespace MWRender
{
    /**
     * @brief The drawing of a lightning bolt (task 0094, stage W3): one dynamic triangle list of camera facing
     * ribbons (`Render::LightningBolt::buildRibbon`) drawn with the default shader unlit and alpha blended, depth
     * tested (so hills and walls hide what is behind them) and not writing depth, like the debug geometry it is
     * modelled on. The bolt is in the depth sorted bin, so with TAA it is drawn after the resolve.
     *
     * Owner: RenderManager (a unique_ptr), whose scene graph holds node(). Storage (about 190 KB) is allocated
     * once, when the first bolt is drawn, so later `update` calls allocate nothing. Main thread only; the vertex count
     * is 0 (nothing drawn) until `update` gives a bolt a brightness above 0.
     */
    class LightningRibbon
    {
    public:
        LightningRibbon(const Pipeline::Builder& builder, vsg::ref_ptr<vsgUtil::CompileContext> compile);

        vsg::ref_ptr<vsg::Group> node() const { return mRoot; }

        /// Draws `bolt` (metres, x and y relative to `originUnits`, z absolute) seen from `eyeMeters` (the same frame)
        /// at `brightness` 0 to 1; the game units of a vertex are `originUnits + metres * unitsPerMeter` in x and y and
        /// `metres * unitsPerMeter` in z.
        /// `scale` (0 to 1) pulls the whole bolt toward the eye (every vertex's distance from the eye is multiplied by
        /// it, so the bolt keeps its angular size and shape): a strike is kilometres away and the far plane is not, so
        /// the renderer passes the share that brings the bolt inside it.
        void update(const Render::LightningBolt::Bolt& bolt, const vsg::vec3& eyeMeters, const vsg::vec2& originUnits,
            float brightness, float scale);
        /// Draws nothing.
        void clear();

        std::size_t vertexCount() const { return mDrawnVertices; }

    private:
        void create();

        const Pipeline::Builder& mBuilder;
        vsg::ref_ptr<vsgUtil::CompileContext> mCompile;
        vsg::ref_ptr<vsg::Group> mRoot;
        vsg::ref_ptr<vsg::VertexDraw> mDraw;
        vsg::ref_ptr<vsg::vec3Array> mPositions;
        vsg::ref_ptr<vsg::vec4Array> mColours;
        std::vector<Render::LightningBolt::Vertex> mScratch;
        std::size_t mDrawnVertices = 0;
    };
}

#endif
