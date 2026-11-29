#ifndef OPENMW_MWRENDER_SKYRIMMODEL_HPP
#define OPENMW_MWRENDER_SKYRIMMODEL_HPP

// Task 0110 (neutral world stage N3a-4): the second half of drawing a Skyrim SE model in the game. It lives in the host
// layer because it needs both the format (components/nifscene) and the renderer (components/pipeline, vsgutil), and the
// layer rules keep those apart below it. A FlatModel (components/nifscene/flatten.hpp: static shapes with their
// materials reduced to a key) becomes a VSG scene graph through the engine's own Pipeline::Builder: one StateGroup per
// shape (graphics pipeline from the key, a descriptor set with the diffuse texture read through the VFS and a
// material), one VertexIndexDraw with 32-bit indices, a DepthSorted wrapper for blended shapes, and the usual cull
// nodes. Skinned shapes, animation, effects and every map but the diffuse one are not part of this slice (see
// components/nifscene/flatten.hpp for the policy).
//
// Threads: pure with respect to engine state. It reads the VFS through the image options, shares objects through
// vsg::SharedObjects (thread safe) and creates pipelines through Pipeline::Builder (the same call the Morrowind reader
// makes from its loader threads), so it may run on any thread the Morrowind NIF reader runs on.

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <vsg/core/Array.h>
#include <vsg/core/Data.h>
#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/maths/mat4.h>
#include <vsg/nodes/Node.h>
#include <vsg/utils/SharedObjects.h>

#include "directionalmaterial.hpp"
#include <components/nifscene/flatten.hpp>
#include <components/nifscene/skinned.hpp>
#include <components/vsgadapters/nif/nif.hpp>

namespace Pipeline
{
    class Builder;
    class Override;
}

namespace MWRender::SkyrimEffectScroll
{
    class Driver;
}

namespace MWRender::SkyrimModel
{
    struct BuildContext
    {
        const Pipeline::Builder& mBuilder;
        vsg::ref_ptr<const vsg::Options> mImageOptions; // the texture options (VFS, "textures" search path)
        vsg::ref_ptr<vsg::SharedObjects> mSharedObjects; // may be null
        int mDepthSortedBin = 0;
        std::string mFilename; // diagnostics only
        /// Task 0136 (`[Game] neutral tree sway`): the process-wide sway uniform (SkyrimTreeSway::Driver::uniform).
        /// Null (the default) means trees do not sway and are built exactly as before.
        vsg::ref_ptr<vsg::mat4Value> mSwayUniform;
        /// Task 0146 (`[Game] neutral lip sync`): the position array of a skinned shape with the face tint shader (the
        /// NPC's head) is made DYNAMIC_DATA and handed back in BuildResult::mFaceShapes. False (the default): built as
        /// before.
        bool mMorphableFace = false;
        /// Task 0153: the pipeline override of the options a model is read with (groundcover asks for instancing and
        /// alpha testing this way, as it does for Morrowind's NIFs). Null (the default): shapes are built as before.
        const Pipeline::Override* mOverride = nullptr;
        /// Task 0359 (`[Game] neutral fire effects`): the driver that scrolls an effect shape's texture. Null (the
        /// default): such a shape is drawn still, its coordinates transformed once at the start of its animation.
        SkyrimEffectScroll::Driver* mEffectScroll = nullptr;
        /// Task 0441 (`[Game] neutral skin tint`): the colour the skin-tint shapes (BSLightingShaderType 5) of an
        /// actor's parts are multiplied by (the NPC's own skin tone). Null (the default): they draw with the file's own
        /// colour.
        const std::array<float, 3>* mSkinTint = nullptr;
        /// Task 0446 (`[Game] neutral hair colour`): the colour the hair-tint shapes (BSLightingShaderType 6: hair,
        /// brows, beards) of an actor's parts are multiplied by (the NPC's own hair colour). Null (the default): the
        /// file's own.
        const std::array<float, 3>* mHairTint = nullptr;
        /// Task 0460 (`[Game] neutral directional materials`): the directional material of the model's base (snow on
        /// the tops of rocks). Null (the default): the model's lit shapes are built as before.
        const DirectionalMaterial::Params* mDirectional = nullptr;
    };

    /// What building one model did.
    struct BuildResult
    {
        vsg::ref_ptr<vsg::Node> mNode; // null when the model draws nothing
        std::uint32_t mTexturesLoaded = 0; // shapes whose diffuse texture was read
        std::uint32_t mTexturesMissing = 0; // shapes whose diffuse texture could not be read (drawn untextured)
        std::uint32_t mDraws = 0; // StateGroups made
        /// Task 0146: with BuildContext::mMorphableFace, the position arrays of the skinned shapes that use the face
        /// tint shader (BSLightingShaderType 4), in file order.
        std::vector<vsg::ref_ptr<vsg::vec3Array>> mFaceShapes;
    };

    /// Task 0359: whether a model's BSEffectShaderProperty shapes are drawn. The spell models under meshes/magic follow
    /// `spellEffects` ([Game] neutral spell effects, task 0191), every other model follows `worldEffects` ([Game]
    /// neutral fire effects). Refraction shapes are left out by the flattener whatever this says.
    [[nodiscard]] bool effectShapesWanted(const std::string& filename, bool spellEffects, bool worldEffects);

    BuildResult buildNode(const NifScene::Flat::FlatModel& model, const BuildContext& context);

    /// The skinned shapes of a model (task 0121, N5-2): one draw per shape, each with its own Anim::Skin (bones named
    /// as the file names them) and bone matrix buffer, under a plain group. The result has NO Anim::Meta: the caller
    /// that assembles the actor puts Skins | Controllers | DynamicBounds on the root. Main thread (the bone matrix
    /// buffers and descriptor sets are the actor's own and are not shared through SharedObjects).
    BuildResult buildSkinnedNode(const NifScene::Skinned::SkinnedModel& model, const BuildContext& context);

    /// The scene reader the host hands to the renderer's NIF reader (vsgAdapters::nif::sceneReader) when the neutral
    /// world is on: accepts Skyrim SE files (header 20.2.0.7), reads them as a Nif::Scene, flattens and builds them.
    /// The references must outlive the reader (the renderer's Pipeline::Builder and the texture options).
    /// `swayUniform` (task 0136): the uniform of SkyrimTreeSway::Driver, or null for no tree sway.
    std::shared_ptr<const vsgAdapters::nif::SceneReader> makeSceneReader(const Pipeline::Builder& builder,
        vsg::ref_ptr<const vsg::Options> imageOptions, int depthSortedBin,
        vsg::ref_ptr<vsg::mat4Value> swayUniform = {}, std::shared_ptr<SkyrimEffectScroll::Driver> effectScroll = {});

    /// Process-wide totals for the log line of a neutral cell. Relaxed atomics: a count, not a synchronisation.
    struct Counters
    {
        std::atomic<std::uint64_t> mRequests{ 0 }; // objects that asked for a model (Neutral::insertObjectRendering)
        std::atomic<std::uint64_t> mModels{ 0 }; // models built from a scene (not cache hits: the cache is VSG's)
        std::atomic<std::uint64_t> mModelsEmpty{ 0 }; // of those, models that draw nothing
        std::atomic<std::uint64_t> mDraws{ 0 };
        std::atomic<std::uint64_t> mParticleSystems{ 0 }; // task 0359 stage b: analytic particle systems drawn
        std::atomic<std::uint64_t> mTriangles{ 0 };
        std::atomic<std::uint64_t> mVertices{ 0 };
        std::atomic<std::uint64_t> mTexturesLoaded{ 0 };
        std::atomic<std::uint64_t> mTexturesMissing{ 0 };
        std::atomic<std::uint64_t> mSkippedSkinned{ 0 };
        std::atomic<std::uint64_t> mSkinnedAtRest{ 0 }; // task 0136: skinned shapes of statics drawn in their rest pose
        std::atomic<std::uint64_t> mSkippedEffect{ 0 };
        std::atomic<std::uint64_t> mSkippedNoMaterial{ 0 };
        std::atomic<std::uint64_t> mSkippedHidden{ 0 };
        std::atomic<std::uint64_t> mDroppedTriangles{ 0 };
        std::atomic<std::uint64_t> mDoubleSidedShapes{ 0 };
        std::atomic<std::uint64_t> mNormalMaps{ 0 }; // task 0130: normal maps bound
        std::atomic<std::uint64_t> mGlowMaps{ 0 };
        std::atomic<std::uint64_t> mNormalMapsNoTangents{ 0 };
        std::atomic<std::uint64_t> mNormalMapsModelSpace{ 0 };
        std::atomic<std::uint64_t> mSwayShapes{ 0 }; // task 0136: shapes built with the tree sway path
        std::atomic<std::uint64_t> mScrollShapes{ 0 }; // task 0359: effect shapes whose texture scrolls
        std::atomic<std::uint64_t> mFailed{ 0 }; // models whose read threw
    };

    Counters& counters();

    /// "Skyrim models: 213 built (4 empty), 1,210 draws, ...": one line for the log.
    std::string describeCounters();
}

#endif
