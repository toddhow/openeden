#ifndef OPENEDEN_MWRENDER_SKYRIMEMITTANCE_H
#define OPENEDEN_MWRENDER_SKYRIMEMITTANCE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#include <vsg/core/Value.h>
#include <vsg/nodes/Group.h>

#include <components/pipeline/material.hpp>

// Task 0376 stage d: external emittance. A Skyrim model's External_Emittance shapes (town windows) are built dark and
// tagged (sTag on their StateGroup, skyrimmodel.cpp); a placement that names an emittance source (REFR XEMI) gets those
// groups cloned with a material of its own whose specular colour is the source's colour at the game hour, which the
// object shader multiplies into the glow map (`default/default.frag.slang`). One material per (template material,
// source) is shared by every placement of that source, and `update` rewrites them once a frame when the colour moved.
// Main thread only. Ownership: MWRender::Scene owns one Driver; it holds every material it made (bounded by
// sMaxMaterials) for the session.

namespace MWRender::SkyrimEmittance
{
    inline constexpr const char* sTag = "openeden.emittance";
    /// No more materials are made past this (a mod list cannot grow it without bound: shapes times sources).
    inline constexpr std::size_t sMaxMaterials = 4096;
    /// A colour change below this (in 0 to 1 units, any channel) is not uploaded.
    inline constexpr float sColourStep = 1.f / 512.f;

    using MaterialValue = vsg::Value<Pipeline::Data::Material>;
    using ColourOf = std::function<bool(std::uint64_t source, std::array<float, 3>& rgb)>;

    /// True when the two colours differ by sColourStep or more in a channel.
    [[nodiscard]] bool colourMoved(const std::array<float, 3>& a, const std::array<float, 3>& b);

    class Driver
    {
    public:
        /// Replaces every tagged StateGroup under `group`'s children (cloning the path to it) by one that binds the
        /// material of `source`; `colourOf` gives the first colour. Returns the number of groups replaced.
        std::size_t applyTo(vsg::Group& group, std::uint64_t source, const ColourOf& colourOf);
        /// Asks each source's colour and writes it to its materials when it moved.
        void update(const ColourOf& colourOf);

        [[nodiscard]] std::size_t materialCount() const { return mMaterials.size(); }
        [[nodiscard]] std::size_t sourceCount() const { return mSources.size(); }
        [[nodiscard]] std::size_t refused() const { return mRefused; }

    private:
        struct Source
        {
            std::vector<vsg::ref_ptr<MaterialValue>> mMaterials;
            std::array<float, 3> mColour{ 0.f, 0.f, 0.f };
        };
        vsg::ref_ptr<MaterialValue> materialFor(const MaterialValue& original, std::uint64_t source);
        void write(Source& entry, const std::array<float, 3>& colour);

        // Keyed by the template material (held alive by the value's ref) and the source.
        std::map<std::pair<const MaterialValue*, std::uint64_t>,
            std::pair<vsg::ref_ptr<const MaterialValue>, vsg::ref_ptr<MaterialValue>>>
            mMaterials;
        std::map<std::uint64_t, Source> mSources;
        std::size_t mRefused = 0;
    };
}

#endif
