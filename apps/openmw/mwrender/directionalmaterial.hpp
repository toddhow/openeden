#ifndef OPENMW_MWRENDER_DIRECTIONALMATERIAL_HPP
#define OPENMW_MWRENDER_DIRECTIONALMATERIAL_HPP

// Task 0460 (`[Game] neutral directional materials`): the material a game pack projects onto the upward facing surfaces
// of a static (Skyrim SE: STAT DNAM and MATO, the snow on rocks and mountains). Pure maths and a small registry; no
// Vulkan or VSG scene objects, so openmw-tests can check it.
//
// How it reaches the shader (default/default.frag.slang, "Task 0460"): the object shader reads no material shininess,
// so a NEGATIVE shininess marks the material (-2 - cos of the widest angle: a value in -3 to -1), the colour rides in
// the material's specular rgb, the falloff scale in the specular alpha and the falloff bias in the spare float
// (`align_dummy2`, which only a packed material map or parallax reads; a Skyrim static binds neither). Every other
// material has a shininess of 0 or more, so a model with no directional material is built exactly as before.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include <components/pipeline/material.hpp>

#include <openeden/game/directional_material_source.hpp>

namespace MWRender::DirectionalMaterial
{
    /// What the shader needs, derived from the pack's description.
    struct Params
    {
        float mCosMax = 0.f;
        float mScale = 1.f;
        float mBias = 0.f;
        float mColour[3] = { 1.f, 1.f, 1.f };

        friend bool operator==(const Params&, const Params&) = default;
    };

    /// The shininess mark of a material with a directional material: -2 - cosMax.
    inline float shininessMark(float cosMax)
    {
        return -2.f - cosMax;
    }

    inline Params paramsOf(const openeden::sdk::game::DirectionalMaterial& source)
    {
        constexpr float kPi = 3.14159265358979f;
        const float angle = std::clamp(source.maxAngleDegrees, 0.f, 180.f);
        Params p;
        p.mCosMax = std::clamp(std::cos(angle * kPi / 180.f), -1.f, 1.f);
        p.mScale = std::isfinite(source.falloffScale) ? source.falloffScale : 1.f;
        p.mBias = std::isfinite(source.falloffBias) ? source.falloffBias : 0.f;
        for (int i = 0; i < 3; ++i)
            p.mColour[i] = std::isfinite(source.colour[i]) ? std::clamp(source.colour[i], 0.f, 1.f) : 1.f;
        return p;
    }

    /// Marks a material (the descriptor of a lit shape) as carrying the directional material. A material that is
    /// not the default lit one (an effect, a foliage or glow-emissive mark) is the caller's to leave out.
    inline void apply(Pipeline::Data::Material& m, const Params& p)
    {
        m.shininess = shininessMark(p.mCosMax);
        m.specular = vsg::vec4(p.mColour[0], p.mColour[1], p.mColour[2], p.mScale);
        m.align_dummy2 = p.mBias;
    }

    /// True when the material carries a directional material (the shader's test).
    inline bool isMarked(const Pipeline::Data::Material& m)
    {
        return m.shininess < -0.5f;
    }

    /// Lower case, forward slashes, no leading "meshes/": the key a model is registered and looked up by.
    inline std::string normaliseModelPath(std::string_view path)
    {
        std::string out(path);
        for (char& c : out)
            c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        constexpr std::string_view meshes = "meshes/";
        if (out.size() > meshes.size() && out.compare(0, meshes.size(), meshes) == 0)
            out.erase(0, meshes.size());
        return out;
    }

    /// The process-wide table of models that carry a directional material. Filled on the main thread (before a model is
    /// asked for), read by the loader threads. The first registration of a path wins: two bases that share a model with
    /// different materials are not told apart (a model is built and cached once).
    class Registry
    {
    public:
        static Registry& instance()
        {
            static Registry registry;
            return registry;
        }

        void add(std::string_view model, const Params& params)
        {
            std::lock_guard lock(mMutex);
            mModels.emplace(normaliseModelPath(model), params);
        }

        [[nodiscard]] std::optional<Params> find(std::string_view model) const
        {
            std::lock_guard lock(mMutex);
            const auto it = mModels.find(normaliseModelPath(model));
            if (it == mModels.end())
                return std::nullopt;
            return it->second;
        }

        void clear()
        {
            std::lock_guard lock(mMutex);
            mModels.clear();
        }

        [[nodiscard]] std::size_t size() const
        {
            std::lock_guard lock(mMutex);
            return mModels.size();
        }

    private:
        mutable std::mutex mMutex;
        std::unordered_map<std::string, Params> mModels;
    };
}

#endif
