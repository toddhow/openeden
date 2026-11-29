#ifndef OPENEDEN_COMPONENTS_NIFSCENE_FLATTEN_HPP
#define OPENEDEN_COMPONENTS_NIFSCENE_FLATTEN_HPP

// Task 0110 (neutral world stage N3a-4): the first half of drawing a Nif::Scene (a Skyrim SE model) in the game. This
// half has no Vulkan, VSG or engine type and runs anywhere: it turns the scene into a few flat shapes that a static
// draw needs, with
//  - every node's world transform baked into the vertices (the model is static: no skinning, no controllers),
//  - the material reduced to what the engine's object shader can use (MaterialKey), and
//  - shapes with the same key merged, so a model is a few draws, not one per NiTriShape.
// Everything a hostile or odd file can do is caught here: counts are capped, non-finite or absurd numbers drop the
// triangles that use them, and nothing is ever indexed outside its array. The second half
// (apps/openmw/mwrender/skyrimmodel.hpp, host layer: it needs both this and the renderer) builds the VSG nodes from the
// result.
//
// Policy decisions, all stated by tests (apps/components_tests/nifscene/testflatten.cpp):
//  - hidden nodes (NiAVObject flag bit 0), editor markers (a name starting "EditorMarker") and their subtrees are left
//  out;
//  - skinned shapes (actors, worn armour) are left out: they need the animation system (out of scope of N3a-4);
//  - shapes with no shader property are left out (the game does not draw them either); effect shader shapes (flames,
//    glow cards, magic) are left out because they need additive blending and animation this slice does not have;
//  - vertex colours are used only when the shader says so (Vertex_Colors flag) and their alpha only with Vertex_Alpha;
//  - the shader's UV offset and scale are baked into the texture coordinates;
//  - the diffuse texture is the first slot of the shape's texture set; no normal, glow, environment or height map.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "scene.hpp"

namespace NifScene::Flat
{
    /// Skyrim's BSShaderProperty flag bits (nif.xml SkyrimShaderPropertyFlags1/2, RECALLED-VERIFY: the double sided and
    /// vertex colour bits are checked against the installed meshes by tools/neutral_session_check's counters).
    namespace ShaderFlags
    {
        constexpr std::uint32_t sVertexAlpha = 1u << 3; // flags 1
        // Task 0191: an effect shader's colour is looked up in its greyscale texture (checked on the Firebolt's shapes:
        // flags 0x80000078 and 0xC0000010 both have it).
        constexpr std::uint32_t sGreyscaleToPaletteColor = 1u << 4; // flags 1
        // Heat shimmer and glass: the Whiterun inn's fire planes carry both bits (flags 0x02418309), measured.
        // Use_Falloff (flags 1 bit 6, task 0427): the effect's opacity follows the angle between the view and the
        // surface (a light shaft is clear at its edges); measured on fxambbeamxbdustbig02.nif (SLSF1 0xE0000068).
        constexpr std::uint32_t sUseFalloff = 1u << 6; // flags 1
        // Soft_Effect (flags 1 bit 30, task 0439): the effect fades where it nears the geometry behind it; set on the
        // cobweb, dust beam and 2,582 other effect shapes of the five masters (testskyrimsesoftsurvey.cpp).
        constexpr std::uint32_t sSoftEffect = 1u << 30; // flags 1
        constexpr std::uint32_t sRefraction = 1u << 15; // flags 1
        constexpr std::uint32_t sFireRefraction = 1u << 16; // flags 1
        constexpr std::uint32_t sDoubleSided = 1u << 4; // flags 2
        // Effect_Lighting (flags 2 bit 30, task 0447): the effect takes the scene's light, by its lighting influence
        // byte; set on the cobwebs, mists, beams and splashes, never on a flame card
        // (testskyrimseeffectlightsurvey.cpp).
        constexpr std::uint32_t sEffectLighting = 1u << 30; // flags 2
        constexpr std::uint32_t sVertexColors = 1u << 5; // flags 2
        // Task 0130, each checked against the installed meshes by testskyrimmaterialsreal.cpp (see the task spec).
        constexpr std::uint32_t sSpecular = 1u << 0; // flags 1
        constexpr std::uint32_t sModelSpaceNormals = 1u << 12; // flags 1
        constexpr std::uint32_t sGlowMap = 1u << 6; // flags 2
        // Decal and Dynamic_Decal (flags 1 bits 26 and 27): a rug's pattern layer lies exactly on its carpet
        // (wrrugsmall03.nif 'WRRugSmall03:9', flags 0x8E400308, measured 2026-11-25); the game draws it nearer.
        constexpr std::uint32_t sDecal = 1u << 26; // flags 1
        constexpr std::uint32_t sDynamicDecal = 1u << 27; // flags 1
        // External_Emittance (flags 1 bit 29, task 0376 stage d): set on Whiterun's window shapes (wrhouse02.nif,
        // SLSF1 0xA2400300, measured 2026-11-25); the glow colour comes from the placement's XEMI.
        constexpr std::uint32_t sExternalEmittance = 1u << 29; // flags 1
        // ZBuffer_Write (flags 2 bit 0): set on the vanilla rugs (0x8001, 0x8021, measured 2026-11-25); a lighting
        // shape without it does not write depth.
        constexpr std::uint32_t sZBufferWrite = 1u << 0; // flags 2
        // Task 0136, checked against the installed meshes by testskyrimtreesreal.cpp: Tree_Anim (flags 2 bit 29).
        constexpr std::uint32_t sTreeAnim = 1u << 29; // flags 2
        // Task 0397: Soft_Lighting (flags 2 bit 25), set on the leaf cards of trees and plants (surveyed on the
        // installed meshes by testskyrimsefoliagesurvey.cpp: every Tree_Anim shape that is double sided and alpha
        // tested, and the static trees and plants that are too, carry it or Tree_Anim; skin tint shapes carry it too,
        // hence the type).
        constexpr std::uint32_t sSoftLighting = 1u << 25; // flags 2
    }

    /// Task 0397: a thin foliage shape, as Skyrim marks its leaf cards: a default lighting shader (type 0) that is
    /// double sided and alpha tested and says Tree_Anim or Soft_Lighting. Grass, banners and nets are double sided and
    /// tested too but carry neither flag. Pure, so a test can check it against the survey's flag combinations.
    constexpr bool isFoliageShape(std::uint32_t shaderType, std::uint32_t flags2, bool alphaTest) noexcept
    {
        return shaderType == 0 && alphaTest && (flags2 & ShaderFlags::sDoubleSided) != 0
            && (flags2 & (ShaderFlags::sTreeAnim | ShaderFlags::sSoftLighting)) != 0;
    }

    struct Limits
    {
        std::size_t mMaxNodes = 100000; // nodes walked
        std::size_t mMaxShapes = 4096; // geometries drawn
        std::size_t mMaxVertices = 4000000; // vertices of all shapes together, before merging
        std::size_t mMaxTriangles = 4000000; // triangles of all shapes together
        std::size_t mMaxMergedVertices = 262144; // a merged shape never grows beyond this
        double mMaxCoordinate = 1.0e7; // a baked coordinate beyond this (or not a number) is a bad vertex
        std::size_t mMaxPathLength = 260; // a longer texture path is ignored
        /// Task 0130 (Skyrim material mapping v1): also keep the normal map (slot 1) with per-vertex tangents, the glow
        /// map (slot 2, only with the Glow_Map flag), the specular and emissive values and the shader type in the key.
        /// Off (the default) the key and the shapes are exactly what they were before the task.
        bool mSurfaceMaps = false;
        /// Task 0136 (Skyrim tree sway): mark shapes with the Tree_Anim flag (MaterialKey::mSway) and keep the file's
        /// per-vertex alpha on them whatever the Vertex_Alpha flag says. Off (the default) nothing changes.
        bool mTreeSway = false;
        /// Task 0397: mark thin foliage shapes (MaterialKey::mFoliage) for the translucency. Off by default.
        bool mFoliage = false;
        /// Task 0136 (skinned trunks): a skinned shape of a STATIC model (a tree's trunk and branches under a
        /// BSTreeNode) is drawn as a static shape in its rest pose: each vertex is skinned by the bone nodes' world
        /// poses in the file's own node tree (sum of weight * boneWorld * bind * vertex, the influences' weights
        /// renormalised; the skin data's own transform is NOT applied). A vertex with no usable influence keeps its
        /// node's pose; a shape whose bones are missing stays out. Off (the default) skinned shapes are left out as
        /// before. Actors do not use this: their skinned shapes keep the Skinned path (skinned.hpp).
        bool mSkinnedAtRest = false;
        /// Task 0191 (visible spells): keep the shapes of a BSEffectShaderProperty (the glow cards and cones of a spell
        /// projectile) instead of leaving them out. Such a shape is drawn with its source texture, its base colour
        /// (times the scale) as the tint and the blend its NiAlphaProperty names; the palette lookup, the falloff cone,
        /// the soft depth fade and the shader's controllers are NOT played (a stand-in). Shapes that refract (heat
        /// shimmer) stay out. Particle systems are not geometry in a Nif::Scene and are never drawn. Off (the
        /// default) effect shapes are left out as before.
        bool mEffects = false;
        /// Task 0232 (door and chest sequences): nodes (indices into Scene::mNodes) that a controller sequence moves.
        /// A shape under one of them (or under a descendant of one) gets Shape::mAnimNode = the nearest such ancestor
        /// and is never merged with a shape that has another value. Positions stay baked in the model's rest frame.
        /// Empty (the default): nothing changes.
        std::vector<std::uint32_t> mAnimatedNodes;
        /// Task 0359 stage b: also collect the model particle systems (FlatModel::mParticles). Needs mEffects (a
        /// system look is its effect shader). Off (the default): none are collected and nothing changes.
        bool mParticles = false;
        /// Honour a lighting shape's cleared ZBuffer_Write flag (MaterialKey::mNoDepthWrite). Off: depth is written.
        bool mDepthWriteFlag = false;
        /// Task 0376 stage d: mark a glow-mapped lighting shape with the External_Emittance flag
        /// (MaterialKey::mExternalEmittance). Needs mSurfaceMaps (the glow map). Off: nothing changes.
        bool mExternalEmittance = false;
        /// Task 0439: keep an effect shape's Soft_Effect depth (MaterialKey::mSoftDepth). Off: nothing changes.
        bool mSoftEffects = false;
        /// Task 0447: keep an effect shape's lighting influence (MaterialKey::mLightInfluence). Off: nothing changes.
        bool mEffectLighting = false;
    };

    /// What makes two shapes drawable by one StateGroup.
    struct MaterialKey
    {
        std::string mDiffuse; // the texture set's first slot as stored ("textures\x.dds"), empty: untextured
        bool mDoubleSided = false;
        bool mVertexColors = false;
        bool mBlend = false;
        bool mTest = false;
        std::uint8_t mSourceBlend = 6; // NiAlphaProperty codes (scene.hpp)
        std::uint8_t mDestinationBlend = 7;
        std::uint8_t mTestMode = 4;
        std::uint8_t mThreshold = 128;
        bool mNoSorter = false;
        std::uint8_t mClampMode = 3; // 0 clamp/clamp, 1 clamp S wrap T, 2 wrap S clamp T, 3 wrap/wrap
        float mAlpha = 1.f;
        // Task 0130: filled only with Limits::mSurfaceMaps. Defaults are "nothing", so a key made without it is
        // unchanged.
        std::string
            mNormal; // slot 1 (tangent space), only when the shape has tangents; the shape's mTangents are then set
        std::string mGlow; // slot 2 when the shader has the Glow_Map flag
        std::array<float, 3> mSpecularColor{ 0.f, 0.f, 0.f }; // colour * strength, zero without the Specular flag
        float mGlossiness = 0.f; // Blinn-Phong exponent as stored, only with a specular colour
        std::array<float, 3> mEmissive{ 0.f, 0.f, 0.f }; // emissive colour * multiple
        std::uint32_t mShaderType = 0; // BSLightingShaderType
        /// Task 0136: a Tree_Anim shape under Limits::mTreeSway. Its Shape::mColors alpha is the file's vertex alpha
        /// (the vertex's flexibility); such a shape is never merged with a still one.
        bool mSway = false;
        /// Task 0191: a BSEffectShaderProperty shape kept under Limits::mEffects. mDiffuse is its source texture; the
        /// tint is the shader's base colour times its base colour scale (RGB) and its base alpha (A).
        bool mEffect = false;
        std::array<float, 4> mEffectColor{ 1.f, 1.f, 1.f, 1.f };
        /// The effect shader's greyscale (palette) texture when its flags say the colour comes from it, else empty. The
        /// host takes one texel of it as the tint (the lookup itself is not played).
        std::string mPalette;
        /// Task 0427: an effect shape with Use_Falloff. mFalloffParams = start angle, stop angle, start opacity, stop
        /// opacity as the shader stores them; the host hands them to the object shader (MWRender::SkyrimMaterial).
        bool mFalloff = false;
        std::array<float, 4> mFalloffParams{ 0.f, 0.f, 1.f, 1.f };
        /// Task 0359: 0, or a number that tells the shapes of different UV animations apart (the shapes of one
        /// scrolling material share it; Shape::mScroll holds the animation).
        std::uint32_t mScroll = 0;
        /// A Decal or Dynamic_Decal shape: drawn with a small depth bias, never merged with a shape without one.
        bool mDecal = false;
        /// A lighting shape whose ZBuffer_Write flag is clear: drawn without writing depth.
        bool mNoDepthWrite = false;
        /// Task 0376 stage d: a glow-mapped shape whose glow is lit by the placement's emittance
        /// (Limits::mExternalEmittance).
        bool mExternalEmittance = false;
        /// Task 0397 (only under Limits::mFoliage): a thin foliage shape (isFoliageShape); only merged with another
        /// one.
        bool mFoliage = false;
        /// Task 0439 (only under Limits::mSoftEffects): an effect shape with Soft_Effect: the depth, in game units,
        /// over which its opacity falls to 0 as it nears the scene behind it (the shader's soft falloff depth). 0: not
        /// soft.
        float mSoftDepth = 0.f;
        /// Task 0447 (only under Limits::mEffectLighting): an effect shape with Effect_Lighting: the share, 0 to 1, of
        /// the scene's light its colour is multiplied by (the shader's lighting influence byte / 255). 0: unlit.
        float mLightInfluence = 0.f;
        friend auto operator<=>(const MaterialKey&, const MaterialKey&) = default;
    };

    struct Shape
    {
        MaterialKey mKey;
        /// Task 0359: the effect shader's UV controllers when it has any (then mUV is the file's own, not baked with
        /// the shader's offset and scale: the texture matrix applies them). Null otherwise.
        std::shared_ptr<const NifScene::UvAnimation> mScroll;
        std::string mName; // the first geometry's name (diagnostics)
        std::vector<std::array<float, 3>> mPositions;
        std::vector<std::array<float, 3>> mNormals; // one per vertex, unit length
        std::vector<std::array<float, 2>> mUV; // empty, or one per vertex
        std::vector<std::array<float, 4>> mColors; // empty, or one per vertex
        std::vector<std::array<float, 4>>
            mTangents; // empty, or one per vertex (glTF-style: xyz unit, w sign); task 0130
        std::vector<std::uint32_t> mIndices; // three per triangle, all below mPositions.size()
        std::uint32_t mMergedFrom = 1; // geometries that went into this shape
        std::uint32_t mFlags1 = 0; // the first geometry's shader flag words (diagnostics; not part of the key)
        std::uint32_t mFlags2 = 0;
        /// Task 0232: the animated node (Limits::mAnimatedNodes) this shape hangs under, or 0xFFFFFFFF (none).
        std::uint32_t mAnimNode = 0xFFFFFFFFu;
    };

    /// Task 0359 stage b: a particle system placed in the model frame. The numbers of mSystem are the file's; the
    /// placement is baked here: the emitter centre and rotation, and the scales of the emitter and of the system.
    struct ParticleSystem
    {
        MaterialKey mKey; // the effect shader look, as an effect shape has (mEffect, mDiffuse, mPalette, blend)
        NifScene::ParticleSystem mSystem;
        std::array<float, 3> mCentre{ 0.f, 0.f, 0.f }; // the emitter object origin in the model frame
        std::array<float, 9> mRotation{ 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f }; // row-major, emitter axes
        float mEmitterScale = 1.f; // scales the emitter volume
        float mSystemScale = 1.f; // scales a particle size, speed and gravity
        std::array<float, 3> mGravity{ 0.f, 0.f, 0.f }; // acceleration in the model frame, scale applied
        std::array<float, 9> mGravityFrame{ 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f }; // the gravity object's axes (trace)
    };

    /// What flatten did, for logging and tests. Counts of geometries unless said otherwise.
    struct Report
    {
        std::uint32_t mGeometries = 0; // in the scene
        std::uint32_t mDrawn = 0; // geometries that contributed at least one triangle
        std::uint32_t mSkippedHidden = 0;
        std::uint32_t mSkippedSkinned = 0;
        std::uint32_t mSkippedNoMaterial = 0;
        std::uint32_t mSkippedEffect = 0;
        std::uint32_t mSkippedNoGeometry = 0; // no vertex data, no triangles, or none left
        std::uint32_t mSkippedOverCap = 0;
        std::uint32_t mBadVertices = 0; // vertices that were not a usable number after baking
        std::uint32_t mDroppedTriangles = 0; // triangles with an index outside the shape or a bad vertex
        std::uint32_t mTexturesNamed = 0; // distinct diffuse paths
        std::uint32_t mVertices = 0; // after merging
        std::uint32_t mTriangles = 0; // after merging
        bool mNodesOverCap = false;
        // Task 0130 (only counted with Limits::mSurfaceMaps), geometries:
        std::uint32_t mNormalMaps = 0; // keep a normal map and tangents
        std::uint32_t mNormalMapsNoTangents = 0; // slot 1 named but the shape has no tangents: no normal map
        std::uint32_t mNormalMapsModelSpace = 0; // slot 1 named but the shader says model space normals: not used
        std::uint32_t mGlowMaps = 0; // keep a glow map
        std::uint32_t mSkinnedAtRest
            = 0; // task 0136 (only with Limits::mSkinnedAtRest): skinned geometries drawn as static
        std::uint32_t mSwayShapes = 0; // task 0136 (only with Limits::mTreeSway): geometries marked as swaying
    };

    struct FlatModel
    {
        std::vector<Shape> mShapes;
        Report mReport;
        /// The axis-aligned bounds of all shapes (min, max); both zero when nothing is drawn.
        std::array<float, 3> mBoundsMin{ 0.f, 0.f, 0.f };
        std::array<float, 3> mBoundsMax{ 0.f, 0.f, 0.f };
        /// Task 0359 stage b: only filled under Limits::mParticles; systems with no birth rate or look are dropped.
        std::vector<ParticleSystem> mParticles;
    };

    /// Never throws for any scene; the result obeys the caps in `limits`.
    FlatModel flatten(const Scene& scene, const Limits& limits = {});

    /// Whether the first bytes of a node name mark an editor marker (case-insensitive prefix "EditorMarker").
    bool isEditorMarkerName(const std::string& name);
}

#endif
