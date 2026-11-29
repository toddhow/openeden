#ifndef OPENMW_MWRENDER_SKYRIMMATERIAL_HPP
#define OPENMW_MWRENDER_SKYRIMMATERIAL_HPP

// Task 0130 (Skyrim material mapping v1, decision D10): the numbers that turn a Skyrim lighting shader's values
// (NifScene::Flat::MaterialKey, only filled with [Game] neutral world materials) into the engine's material descriptor.
// Pure: no Vulkan or VSG scene objects, so openmw-tests can check it. The engine's PBR path ([Rendering] pbr) reads
// pbr.x (roughness) and pbr.z (reflectance) of the descriptor; both are "derive" markers (below zero) when a material
// says nothing, and this mapping sets them from Skyrim's glossiness and specular colour with the engine's own tier 1
// formulas (Render::Pbr), so a Skyrim surface is lit like a Morrowind surface that has a specular map of the same
// shininess and colour. Without pbr the specular values do nothing: the lit shader reads no material specular, only a
// specular map.

#include <algorithm>

#include <components/nifscene/flatten.hpp>
#include <components/pipeline/material.hpp>
#include <components/render/materialmath.hpp>

namespace MWRender::SkyrimMaterial
{
    /// Task 0375 (follow-up): the emissive alpha that tells the object shader the bound normal map's alpha is the
    /// surface's specular mask, as Skyrim's lighting shader reads it (dark on wood, so a log barely shines). Nothing
    /// else reads that alpha of a default-shader material and Morrowind's materials keep it at 1, so the mark costs no
    /// binding. Change it with `default/default.frag.slang` (`material.emissive.a < -0.5`).
    inline constexpr float specularMaskMark = -1.f;

    /// Task 0376 stage d: an emissive alpha whose size is this (sign: the specular mask above) tells the object shader
    /// that the glow map is lit by `material.specular.rgb` (the placement's emittance colour; 0 in a shared model, so
    /// a placement that names no emittance has dark windows). Change it with `default/default.frag.slang`.
    inline constexpr float externalEmittanceMark = 3.f;

    /// Task 0397: the ambient alpha of a thin foliage shape (NifScene::Flat::MaterialKey::mFoliage). The object shader
    /// reads it only with `[Rendering] translucency` (`material.ambient.a > 3.5`); a default material has 1,
    /// Morrowind's materials 1 (the NIF and COLLADA readers), and the cloud shader's own materials (2 and 3) never
    /// reach the object shader. Change it with `default/default.frag.slang`.
    inline constexpr float foliageMark = 4.f;

    /// Task 0427: the emissive alpha of an effect shape with Use_Falloff (NifScene::Flat::MaterialKey::mFalloff). The
    /// object shader then multiplies the shape's alpha by the falloff cone held in the material's specular (start
    /// angle, stop angle, start opacity, stop opacity), which an unlit effect shape never reads otherwise. Change it
    /// with `default/default.frag.slang` (`material.emissive.a`, the effect falloff block).
    inline constexpr float effectFalloffMark = 6.f;

    /// Task 0447: an effect shape that takes the scene's light (NifScene::Flat::MaterialKey::mLightInfluence) has this
    /// in its material's diffuse x and its influence in diffuse y; a default material has 1 there, and an effect shape
    /// is drawn unlit (colour mode 3), which never reads the diffuse colour. Change it with
    /// `default/default.frag.slang`
    /// (`material.diffuse.x > 1.5`).
    inline constexpr float effectLightMark = 2.f;

    /// The material descriptor for a shape. Only what the engine's lit shader reads is set: the shader's alpha, the PBR
    /// roughness and reflectance (read with [Rendering] pbr; the shader reads no material specular or shininess, only
    /// the specular map) and the emission. A key made without [Game] neutral world materials gives the default
    /// material.
    inline Pipeline::Data::Material makeMaterial(const NifScene::Flat::MaterialKey& key)
    {
        Pipeline::Data::Material m = Pipeline::Material::createDefault();
        m.diffuse.a = key.mAlpha;
        const vsg::vec3 specular(key.mSpecularColor[0], key.mSpecularColor[1], key.mSpecularColor[2]);
        const bool hasSpecular = specular.x > 0.f || specular.y > 0.f || specular.z > 0.f;
        if (hasSpecular)
        {
            // The PBR-leaning remap (decision D10): Blinn-Phong exponent to GGX roughness, specular colour to
            // reflectance.
            m.pbr.x = Render::Pbr::roughnessFromShininess(key.mGlossiness);
            m.pbr.z = Render::Pbr::reflectanceFromSpecular(
                vsg::vec3(std::min(specular.x, 1.f), std::min(specular.y, 1.f), std::min(specular.z, 1.f)));
        }
        // Task 0375 (follow-up): with a tangent-space normal map its alpha masks the specular, as in the game; without
        // one nothing is masked (the shader reads no mask then).
        float alphaMark = !key.mNormal.empty() ? specularMaskMark : 1.f;
        if (key.mExternalEmittance)
        {
            alphaMark *= externalEmittanceMark;
            m.specular = vsg::vec4(0.f, 0.f, 0.f, m.specular.a);
        }
        if (key.mFoliage)
            m.ambient.a = foliageMark;
        if (key.mEffect && key.mFalloff)
        {
            alphaMark = effectFalloffMark;
            m.specular
                = vsg::vec4(key.mFalloffParams[0], key.mFalloffParams[1], key.mFalloffParams[2], key.mFalloffParams[3]);
        }
        // Task 0439: a Soft_Effect shape: the object shader (SOFT_PARTICLE without PARTICLE) reads the fade depth here.
        if (key.mEffect && key.mSoftDepth > 0.f)
            m.ambient.a = key.mSoftDepth;
        // Task 0447: the scene lighting of an effect shape.
        if (key.mEffect && key.mLightInfluence > 0.f)
            m.diffuse = vsg::vec4(effectLightMark, key.mLightInfluence, m.diffuse.z, m.diffuse.a);
        m.emissive = vsg::vec4(key.mEmissive[0], key.mEmissive[1], key.mEmissive[2], alphaMark);
        return m;
    }
}

#endif
