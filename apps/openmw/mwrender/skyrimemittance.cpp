#include "skyrimemittance.hpp"

#include <cmath>

#include <vsg/core/ConstVisitor.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/DescriptorBuffer.h>
#include <vsg/state/DescriptorSet.h>

#include <components/animation/clone.hpp>
#include <components/debug/debuglog.hpp>
#include <components/pipeline/bindings.hpp>

namespace MWRender::SkyrimEmittance
{
    namespace
    {
        bool tagged(const vsg::Node& node)
        {
            bool value = false;
            return node.getValue(sTag, value) && value;
        }

        // Walks every kind of node (a CullNode and a DepthSorted hold their child outside vsg::Group).
        struct FindTagged : vsg::ConstVisitor
        {
            bool found = false;
            void apply(const vsg::Node& node) override
            {
                if (found)
                    return;
                if (tagged(node))
                    found = true;
                else
                    node.traverse(*this);
            }
        };

        bool hasTagged(const vsg::Node& node)
        {
            FindTagged finder;
            node.accept(finder);
            return finder.found;
        }
    }

    bool colourMoved(const std::array<float, 3>& a, const std::array<float, 3>& b)
    {
        for (std::size_t c = 0; c < 3; ++c)
            if (!(std::abs(a[c] - b[c]) < sColourStep))
                return true;
        return false;
    }

    vsg::ref_ptr<MaterialValue> Driver::materialFor(const MaterialValue& original, std::uint64_t source)
    {
        const auto key = std::make_pair(&original, source);
        if (const auto it = mMaterials.find(key); it != mMaterials.end())
            return it->second.second;
        if (mMaterials.size() >= sMaxMaterials)
        {
            if (mRefused++ == 0)
                Log(Debug::Warning) << "Emittance: more than " << sMaxMaterials
                                    << " window materials; further placements keep dark windows";
            return {};
        }
        auto copy = MaterialValue::create(original.value());
        copy->properties.dataVariance = vsg::DYNAMIC_DATA;
        Source& entry = mSources[source];
        copy->value().specular
            = vsg::vec4(entry.mColour[0], entry.mColour[1], entry.mColour[2], copy->value().specular.a);
        entry.mMaterials.push_back(copy);
        mMaterials.emplace(key, std::make_pair(vsg::ref_ptr<const MaterialValue>(&original), copy));
        return copy;
    }

    void Driver::write(Source& entry, const std::array<float, 3>& colour)
    {
        entry.mColour = colour;
        for (const auto& material : entry.mMaterials)
        {
            material->value().specular = vsg::vec4(colour[0], colour[1], colour[2], material->value().specular.a);
            material->dirty();
        }
    }

    std::size_t Driver::applyTo(vsg::Group& group, std::uint64_t source, const ColourOf& colourOf)
    {
        // A new source takes its colour before any material of it is made, so a clone starts right.
        if (mSources.find(source) == mSources.end())
        {
            std::array<float, 3> colour{ 0.f, 0.f, 0.f };
            if (colourOf && colourOf(source, colour))
                mSources[source].mColour = colour;
            else
                mSources[source];
        }
        std::size_t replaced = 0;
        const Anim::CloneCallback copyGroup
            = [this, source, &replaced](const vsg::Node& node) -> vsg::ref_ptr<vsg::Node> {
            const auto* stateGroup = dynamic_cast<const vsg::StateGroup*>(&node);
            if (stateGroup == nullptr || !tagged(node))
                return {};
            auto copy = vsg::StateGroup::create(*stateGroup);
            for (auto& command : copy->stateCommands)
            {
                auto* bind = dynamic_cast<vsg::BindDescriptorSet*>(command.get());
                if (bind == nullptr || !bind->descriptorSet)
                    continue;
                vsg::Descriptors descriptors = bind->descriptorSet->descriptors;
                bool swapped = false;
                for (auto& descriptor : descriptors)
                {
                    auto* buffer = dynamic_cast<vsg::DescriptorBuffer*>(descriptor.get());
                    if (buffer == nullptr || buffer->dstBinding != Pipeline::Descriptors::MATERIAL_BINDING
                        || buffer->bufferInfoList.empty())
                        continue;
                    const auto* material = dynamic_cast<const MaterialValue*>(buffer->bufferInfoList[0]->data.get());
                    if (material == nullptr)
                        continue;
                    vsg::ref_ptr<MaterialValue> own = materialFor(*material, source);
                    if (!own)
                        return {};
                    descriptor = vsg::DescriptorBuffer::create(
                        own, buffer->dstBinding, buffer->dstArrayElement, buffer->descriptorType);
                    swapped = true;
                }
                if (!swapped)
                    continue;
                auto set = vsg::DescriptorSet::create(bind->descriptorSet->setLayout, descriptors);
                command = vsg::BindDescriptorSet::create(bind->pipelineBindPoint, bind->layout, bind->firstSet, set);
                ++replaced;
            }
            return copy;
        };
        for (auto& child : group.children)
            if (child && hasTagged(*child))
                Anim::cloneIfRequired(child, copyGroup);
        return replaced;
    }

    void Driver::update(const ColourOf& colourOf)
    {
        if (!colourOf)
            return;
        for (auto& [source, entry] : mSources)
        {
            std::array<float, 3> colour = entry.mColour;
            if (colourOf(source, colour) && colourMoved(colour, entry.mColour))
                write(entry, colour);
        }
    }
}
