#include "weather.hpp"

#include <components/render/physicalsun.hpp>

#include <vsg/commands/BeginQuery.h>
#include <vsg/commands/Draw.h>
#include <vsg/commands/EndQuery.h>
#include <vsg/commands/ResetQueryPool.h>
#include <vsg/io/Options.h>
#include <vsg/nodes/DepthSorted.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/state/StateSwitch.h>
#include <vsg/utils/SharedObjects.h>

#include <algorithm>
#include <cstdlib>

#include <components/animation/clone.hpp>
#include <components/animation/transform.hpp>
#include <components/debug/debuglog.hpp>
#include <components/fallback/fallback.hpp>
#include <components/misc/resourcehelpers.hpp>
#include <components/misc/rng.hpp>
#include <components/misc/vsgmath.hpp>
#include <components/pipeline/builder.hpp>
#include <components/pipeline/graphics.hpp>
#include <components/pipeline/material.hpp>
#include <components/pipeline/override.hpp>
#include <components/pipeline/sets.hpp>
#include <components/render/atmospheremath.hpp>
#include <components/render/auroramath.hpp>
#include <components/render/cirrusmath.hpp>
#include <components/render/cloudmath.hpp>
#include <components/render/cloudvolumegpu.hpp>
#include <components/render/cloudvolumemath.hpp>
#include <components/nifscene/build.hpp>
#include <components/render/nightdome.hpp>
#include <components/render/skystars.hpp>
#include <components/render/rainbowmath.hpp>
#include <components/render/stormcloudmath.hpp>
#include <components/render/stormextras.hpp>
#include <components/render/sunmath.hpp>
#include <components/resource/fallback.hpp>
#include <components/resource/resourcesystem.hpp>
#include <components/settings/settings.hpp>
#include <components/settings/values.hpp>
#include <components/vfs/manager.hpp>
#include <components/vsgutil/bc3decode.hpp>
#include <components/vsgutil/compilecontext.hpp>
#include <components/vsgutil/readimage.hpp>
#include <components/vsgutil/readnode.hpp>
#include <components/vsgutil/readshader.hpp>
#include <components/vsgutil/searchbytype.hpp>
#include <components/vsgutil/setbin.hpp>
#include <components/vsgutil/share.hpp>
#include <components/vsgutil/viewrelative.hpp>

#include "../mwworld/weather.hpp"

#include "bin.hpp"
#include "weatherdata.hpp"

namespace
{
    // OpenEden (task 0038): how long the clouds take to take on the lit look of a new weather, in seconds of game time.
    // A short fade, by eye; no source.
    constexpr float cloudShareSeconds = 3.f;

    void depthOff(Pipeline::Options& o)
    {
        o.depthTest = false;
        o.depthWrite = false;
    }

    // OpenEden (task 0038): the coarse thickness grid of a cloud picture, for the clouds' shadows. Only the 8 bit four
    // channel pictures Morrowind's skies use are read (an RGBA or BGRA .dds or .tga); anything else gives no shadow.
    std::vector<float> buildCloudGrid(const std::string& file, const vsg::Data& data)
    {
        std::vector<float> grid(Render::Cloud::gridSize * Render::Cloud::gridSize, 0.f);
        bool bgra = false;
        switch (data.properties.format)
        {
            case VK_FORMAT_R8G8B8A8_UNORM:
            case VK_FORMAT_R8G8B8A8_SRGB:
                break;
            case VK_FORMAT_B8G8R8A8_UNORM:
            case VK_FORMAT_B8G8R8A8_SRGB:
                bgra = true;
                break;
            case VK_FORMAT_BC3_UNORM_BLOCK:
            case VK_FORMAT_BC3_SRGB_BLOCK:
            {
                // Task 0409: Skyrim's cloud pictures are BC3; decoded (top mip) so the grid, the volumetric clouds'
                // coverage and the shadows see them (they read thickness 0 before).
                const std::size_t w = data.width(), h = data.height();
                std::vector<unsigned char> rgba(w * h * 4);
                vsgUtil::Bc3::decodeImage(static_cast<const std::uint8_t*>(data.dataPointer()),
                    static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), rgba.data());
                Render::Cloud::buildGrid(rgba.data(), w, h, false, grid.data());
                return grid;
            }
            default:
                Log(Debug::Warning) << "Cloud shadows: the cloud picture " << file << " has format "
                                    << static_cast<int>(data.properties.format)
                                    << ", which is not read; it casts no shadow";
                return grid;
        }
        Render::Cloud::buildGrid(
            static_cast<const unsigned char*>(data.dataPointer()), data.width(), data.height(), bgra, grid.data());
        return grid;
    }

    template <class T>
    void share(vsg::ref_ptr<T>& obj, vsg::ref_ptr<const vsg::Options> options)
    {
        vsgUtil::share_if(options->sharedObjects, obj);
    }

    static const auto sDrawQuad = vsg::Draw::create(4, 1, 0, 0);
}

namespace MWRender
{
    struct Atmosphere
    {
        static void pipelineOptions(Pipeline::Options& o)
        {
            o.shader.path = "sky/atmosphere";
            depthOff(o);
        }
    };

    class AtmosphereNight : public Anim::Transform // vsgUtil::Composite<Anim::Transform> // ToggleComposite
    {
    public:
        Pipeline::Material material;
        static void pipelineOptions(Pipeline::Options& o)
        {
            o.shader.path = "sky/night";
            depthOff(o);
            o.blend = true;
        }
    };

    class Clouds : public Anim::Transform
    {
        vsg::ref_ptr<vsg::StateSwitch> mStateSwitch;
        vsg::ref_ptr<const vsg::BindDescriptorSet> mReplaceBds;
        std::map<vsg::ref_ptr<vsg::Descriptor>, vsg::ref_ptr<vsg::BindDescriptorSet>> mTextureMap;

    public:
        Pipeline::Material material;
        Pipeline::DynamicDescriptorValue<vsg::mat4> texmat{ Pipeline::Descriptors::TEXMAT_BINDING };
        Clouds(vsg::ref_ptr<vsg::Node> node)
        {
            mStateSwitch = vsg::StateSwitch::create();

            auto replaceBds = [this](const vsg::Node& n) -> vsg::ref_ptr<vsg::Node> {
                if (auto* bds = dynamic_cast<const vsg::BindDescriptorSet*>(&n))
                {
                    if (bds->pipelineBindPoint != VK_PIPELINE_BIND_POINT_GRAPHICS)
                        return {};
                    mReplaceBds = bds;
                    mStateSwitch->slot = bds->slot;
                    return mStateSwitch;
                }
                return {};
            };
            Anim::cloneIfRequired(node, replaceBds);
            addChild(node);
        }
        static void pipelineOptions(Pipeline::Options& o)
        {
            depthOff(o);
            o.blend = true;
            o.shader.path = "sky/clouds";
            o.shader.addMode(Pipeline::Mode::DIFFUSE_MAP);
            o.shader.addMode(Pipeline::Mode::TEXMAT);
            o.shader.addMode(Pipeline::Mode::MATERIAL);
        }
        bool textureValid() const { return !mStateSwitch->children.empty(); }
        void setTexture(vsg::ref_ptr<vsg::Descriptor> texture, vsgUtil::CompileContext& compile)
        {
            if (!mReplaceBds)
                return;
            auto found = mTextureMap.find(texture);
            if (found == mTextureMap.end())
            {
                auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, mReplaceBds->layout,
                    mReplaceBds->firstSet, vsg::Descriptors{ texture, material.descriptor(), texmat.descriptor() });
                if (compile.compile(bds))
                    found = mTextureMap.emplace(texture, bds).first;
            }
            if (found != mTextureMap.end())
                mStateSwitch->children = { { vsg::MASK_ALL, found->second } };
        }
    };

    // OpenEden (task 0079): the cirrus layer, a dome drawn by the Slang-only pair `sky/cirrus`. The dome has no vertex
    // buffers: the shader builds a triangle list from the vertex index (Render::Cirrus::domeVertex), so this node is a
    // transform (the sky shaders take their modelview from one), one pipeline and one draw. The material holds
    // everything the shader needs; its layout is documented at the top of files/shaders/sky/cirrus/cirrus.slang. Owner:
    // Sky, through its switch (a vsg::ref_ptr); the material descriptor is a member by value, as the other layers'.
    class Cirrus : public Anim::Transform
    {
    public:
        struct Settings
        {
            float coverageScale = 1.f;
            float opacityScale = 1.f;
            float altitudeMeters = Render::Cirrus::defaultAltitudeKm * 1000.f;
            float windScale = 6.f;
            Render::Cirrus::Quality quality = Render::Cirrus::Quality::Medium;
            Render::Cirrus::DebugView debugView = Render::Cirrus::DebugView::None;
        };
        // What changes while the game runs.
        struct Frame
        {
            float share = 0.f;
            float driftMeters = 0.f;
            float morph = 0.f;
            float sunElevation = 0.f;
            vsg::vec3 tint{ 1.f, 1.f, 1.f };
            // Task 0419 a4: the sun's colour at the layer (Render::CloudLight::cirrusSunTint) instead of the haze
            // glow's.
            bool useSunTint = false;
            vsg::vec3 sunTint{ 1.f, 1.f, 1.f };
        };

        Pipeline::Material material;
        Settings settings;

        Cirrus(const Pipeline::Builder& builder, const Settings& settingsIn)
            : settings(settingsIn)
        {
            auto options = Pipeline::Options{ .shader = { "sky/cirrus", Pipeline::modes({ Pipeline::Mode::MATERIAL }) },
                .blend = true,
                .cullMode = VK_CULL_MODE_NONE };
            depthOff(options);
            auto pipeline = builder.graphics->getOrCreate(options);
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                Pipeline::TEXTURE_SET, vsg::Descriptors{ material.descriptor() });
            auto sg = vsg::StateGroup::create();
            sg->stateCommands = { pipeline, bds };
            sg->children = { vsg::Draw::create(Render::Cirrus::domeVertexCount, 1, 0, 0) };
            // The vanilla cloud layers are blended shapes of a model, which the renderer draws in the depth sorted bin
            // after everything drawn in order, so the cirrus is always under them (a debug view hides them instead,
            // see Sky::setWeather).
            addChild(sg);

            // The values that never change: the layer's wind direction and the pattern's cover.
            const vsg::vec2 wind = Render::Cirrus::veeredWindDirection();
            material.update(material.value().pbr,
                vsg::vec4(wind.x, wind.y, Render::Cirrus::patternCoverage(settings.coverageScale), 0.f));
            setFrame(Frame{});
        }

        void setFrame(const Frame& frame)
        {
            auto& data = material.value();
            material.update(data.ambient,
                vsg::vec4(frame.share, settings.coverageScale, settings.opacityScale, settings.altitudeMeters));
            material.update(data.diffuse, vsg::vec4(frame.tint.x, frame.tint.y, frame.tint.z, 1.f));
            material.update(data.specular,
                vsg::vec4(frame.driftMeters, frame.morph, frame.sunElevation, static_cast<float>(settings.quality)));
            const vsg::vec3 sunTint
                = frame.useSunTint ? frame.sunTint : Render::Atmosphere::sunGlowTint(frame.sunElevation);
            material.update(
                data.emissive, vsg::vec4(sunTint.x, sunTint.y, sunTint.z, static_cast<float>(settings.debugView)));
        }
    };

    // OpenEden (task 0389): the aurora, a dome drawn by the Slang-only pair `sky/aurora`, built like the cirrus dome
    // (no vertex buffers: the shader builds the triangle list from the vertex index). The material holds the share, the
    // user's intensity, the wrapped time and the night's phase seed; its layout is at the top of
    // files/shaders/sky/aurora/aurora.slang. Blend is additive. Owner: Sky, through its switch.
    class Aurora : public Anim::Transform
    {
    public:
        Pipeline::Material material;
        float intensity = 1.f;

        Aurora(const Pipeline::Builder& builder, float intensityIn)
            : intensity(intensityIn)
        {
            auto options = Pipeline::Options{ .shader = { "sky/aurora", Pipeline::modes({ Pipeline::Mode::MATERIAL }) },
                .blend = true,
                .srcBlendFactor = VK_BLEND_FACTOR_ONE,
                .dstBlendFactor = VK_BLEND_FACTOR_ONE,
                .cullMode = VK_CULL_MODE_NONE };
            depthOff(options);
            auto pipeline = builder.graphics->getOrCreate(options);
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                Pipeline::TEXTURE_SET, vsg::Descriptors{ material.descriptor() });
            auto sg = vsg::StateGroup::create();
            sg->stateCommands = { pipeline, bds };
            sg->children = { vsg::Draw::create(Render::Cirrus::domeVertexCount, 1, 0, 0) };
            addChild(sg);
            setFrame(0.f, 0.f, 0.f);
        }

        void setFrame(float share, float wrappedSeconds, float phaseSeed)
        {
            auto& data = material.value();
            material.update(data.ambient, vsg::vec4(share, intensity, 0.f, 0.f));
            material.update(data.specular, vsg::vec4(wrappedSeconds, phaseSeed, 0.f, 0.f));
        }
    };

    // OpenEden (task 0470): Skyrim's star sphere. meshes/sky/stars.nif holds four spheres (the galaxy, the stars and two
    // constellation layers; BSTriShape with a BSSkyShaderProperty each); the shapes are read through Nif::Scene and
    // drawn with the night pipeline (the shader of Morrowind's night dome: texture times alpha times the weather's
    // glare view), each with its own texture (Render::SkyStars::textureFor). Made only when the VFS has the mesh and
    // every texture; drawn for a game pack's weather at night (Sky::setWeather). The material's diffuse alpha is the
    // night fade. Owner: Sky, through its switch.
    class SkyStars : public Anim::Transform
    {
    public:
        Pipeline::Material material;

        // Returns false (and draws nothing) when the file or a texture is missing or unreadable.
        bool build(const Pipeline::Builder& builder, const VFS::Manager& vfs, vsg::ref_ptr<const vsg::Options> textureOptions)
        {
            NifScene::Scene scene;
            try
            {
                const VFS::Path::Normalized path(Render::SkyStars::meshPath);
                if (!vfs.exists(path))
                    return false;
                scene = NifScene::readScene(vfs.get(path), VFS::Path::NormalizedView(path), NifScene::SceneOptions{});
            }
            catch (const std::exception& e)
            {
                Log(Debug::Warning) << "Skyrim stars: " << Render::SkyStars::meshPath << " is not read: " << e.what();
                return false;
            }
            auto options = Pipeline::Options{ .shader = { "sky/night",
                                                  Pipeline::modes({ Pipeline::Mode::VERTEX, Pipeline::Mode::NORMAL,
                                                      Pipeline::Mode::COLOR, Pipeline::Mode::TEXCOORD,
                                                      Pipeline::Mode::MATERIAL, Pipeline::Mode::DIFFUSE_MAP }) },
                .blend = true,
                .cullMode = VK_CULL_MODE_NONE };
            depthOff(options);
            auto pipeline = builder.graphics->getOrCreate(options);
            auto sampler = builder.createSampler();
            sampler->addressModeU = sampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            std::vector<std::pair<int, vsg::ref_ptr<vsg::StateGroup>>> groups;
            for (const auto& geometry : scene.mGeometries)
            {
                const int order = Render::SkyStars::drawOrder(geometry.mName);
                const std::string texture = Render::SkyStars::textureFor(geometry.mName);
                if (order < 0 || texture.empty() || geometry.mPositions.empty() || geometry.mUV0.size() != geometry.mPositions.size()
                    || geometry.mTriangles.empty())
                    continue;
                if (!vfs.exists(VFS::Path::Normalized("textures/" + texture)))
                {
                    Log(Debug::Warning) << "Skyrim stars: textures/" << texture << " is missing; no stars";
                    return false;
                }
                auto image = vsgUtil::readImage(texture, textureOptions);
                auto vertices = vsg::vec3Array::create(static_cast<uint32_t>(geometry.mPositions.size()));
                auto normals = vsg::vec3Array::create(static_cast<uint32_t>(geometry.mPositions.size()));
                auto colours = vsg::vec4Array::create(static_cast<uint32_t>(geometry.mPositions.size()));
                auto uvs = vsg::vec2Array::create(static_cast<uint32_t>(geometry.mPositions.size()));
                for (size_t i = 0; i < geometry.mPositions.size(); ++i)
                {
                    const auto& v = geometry.mPositions[i];
                    vertices->set(static_cast<uint32_t>(i), vsg::vec3(v[0], v[1], v[2]));
                    normals->set(static_cast<uint32_t>(i), vsg::normalize(vsg::vec3(v[0], v[1], v[2])));
                    colours->set(static_cast<uint32_t>(i), vsg::vec4(1.f, 1.f, 1.f, 1.f));
                    uvs->set(static_cast<uint32_t>(i), vsg::vec2(geometry.mUV0[i][0], geometry.mUV0[i][1]));
                }
                auto indices = vsg::uintArray::create(static_cast<uint32_t>(geometry.mTriangles.size()));
                for (size_t i = 0; i < geometry.mTriangles.size(); ++i)
                    indices->set(static_cast<uint32_t>(i), geometry.mTriangles[i]);
                auto draw = vsg::VertexIndexDraw::create();
                draw->assignArrays({ vertices, normals, colours, uvs });
                draw->assignIndices(indices);
                draw->indexCount = static_cast<uint32_t>(geometry.mTriangles.size());
                draw->instanceCount = 1;
                auto descriptorImage = vsg::DescriptorImage::create(sampler, image, Pipeline::Descriptors::DIFFUSE_UNIT);
                auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                    Pipeline::TEXTURE_SET, vsg::Descriptors{ descriptorImage, material.descriptor() });
                auto sg = vsg::StateGroup::create();
                sg->stateCommands = { pipeline, bds };
                sg->children = { draw };
                groups.emplace_back(order, sg);
                Log(Debug::Verbose) << "Skyrim stars: " << geometry.mName << ", " << geometry.mPositions.size()
                                    << " vertices, " << texture;
            }
            if (groups.size() < 4)
                return false;
            std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (auto& group : groups)
                addChild(group.second);
            scale = vsg::vec3(Render::SkyStars::domeScale, Render::SkyStars::domeScale, Render::SkyStars::domeScale);
            material.setAlpha(0.f);
            return true;
        }
    };

    // OpenEden (task 0094 stage W5): the rainbow, a dome drawn by the Slang-only pair `sky/rainbow`, built like the
    // aurora dome. The material holds the share, the user's intensity and the sun's direction; its layout is at the top
    // of files/shaders/sky/rainbow/rainbow.slang. Blend is additive. Owner: Sky, through its switch.
    class Rainbow : public Anim::Transform
    {
    public:
        Pipeline::Material material;
        float intensity = 1.f;

        Rainbow(const Pipeline::Builder& builder, float intensityIn)
            : intensity(intensityIn)
        {
            auto options
                = Pipeline::Options{ .shader = { "sky/rainbow", Pipeline::modes({ Pipeline::Mode::MATERIAL }) },
                      .blend = true,
                      .srcBlendFactor = VK_BLEND_FACTOR_ONE,
                      .dstBlendFactor = VK_BLEND_FACTOR_ONE,
                      .cullMode = VK_CULL_MODE_NONE };
            depthOff(options);
            auto pipeline = builder.graphics->getOrCreate(options);
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                Pipeline::TEXTURE_SET, vsg::Descriptors{ material.descriptor() });
            auto sg = vsg::StateGroup::create();
            sg->stateCommands = { pipeline, bds };
            sg->children = { vsg::Draw::create(Render::Cirrus::domeVertexCount, 1, 0, 0) };
            addChild(sg);
            setFrame(0.f, vsg::vec3(0.f, 1.f, 0.f));
        }

        void setFrame(float share, const vsg::vec3& sunDirection)
        {
            auto& data = material.value();
            material.update(data.ambient, vsg::vec4(share, intensity, 0.f, 0.f));
            material.update(data.diffuse, vsg::vec4(sunDirection.x, sunDirection.y, sunDirection.z, 1.f));
        }
    };

    // OpenEden (task 0364d1): the physical sky, a screen-sized triangle drawn by the Slang-only pair `sky/physicalsky`
    // that shows the physical atmosphere's sky view table. It sits first among the sky layers (the vanilla dome below
    // it is covered), is made only with [Rendering] physical atmosphere, and draws once the pass hands it the table
    // (setSky). The material holds what the shader needs (the layout is at the top of
    // files/shaders/sky/physicalsky/physicalsky.slang).
    class PhysicalSky : public Anim::Transform
    {
        Pipeline::Material mMaterialValues;
        vsg::ref_ptr<vsg::BindGraphicsPipeline> mPipeline;
        vsg::ref_ptr<vsg::StateGroup> mGroup;

    public:
        PhysicalSky(const Pipeline::Builder& builder)
        {
            auto options = Pipeline::Options{ .shader
                = { "sky/physicalsky", Pipeline::modes({ Pipeline::Mode::MATERIAL, Pipeline::Mode::DIFFUSE_MAP }) },
                .cullMode = VK_CULL_MODE_NONE };
            depthOff(options);
            mPipeline = builder.graphics->getOrCreate(options);
            mGroup = vsg::StateGroup::create();
            mGroup->stateCommands = { mPipeline };
            mGroup->children = { vsg::Draw::create(3, 1, 0, 0) };
            addChild(mGroup);
        }

        // The sky view table (a sampled descriptor at binding 0), compiled with the material.
        bool setSky(vsg::ref_ptr<vsg::Descriptor> skyView, vsgUtil::CompileContext& compile)
        {
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, mPipeline->pipeline->layout,
                Pipeline::TEXTURE_SET, vsg::Descriptors{ skyView, mMaterialValues.descriptor() });
            if (!compile.compile(bds))
                return false;
            mGroup->stateCommands = { mPipeline, bds };
            return true;
        }

        void setFrame(const vsg::vec4& ambient, const vsg::vec4& diffuse)
        {
            auto& data = mMaterialValues.value();
            mMaterialValues.update(data.ambient, ambient);
            mMaterialValues.update(data.diffuse, diffuse);
        }
    };

    class CelestialBody : public Anim::Transform
    {
    public:
        Pipeline::Material material;
        CelestialBody(float scaleFactor = 1.f) { scale = vsg::vec3(450, 450, 450) * scaleFactor; }
        Pipeline::Options pipelineOptions(const std::string& shader)
        {
            auto options = Pipeline::Options{ .shader
                = { shader, Pipeline::modes({ Pipeline::Mode::MATERIAL, Pipeline::Mode::DIFFUSE_MAP }) },
                .primitiveTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                .blend = true,
                .cullMode = VK_CULL_MODE_NONE };
            depthOff(options);
            return options;
        }

        void setDirection(vsg::vec3 dir)
        {
            dir = vsg::normalize(dir);
            const float distance = 1000.0f;
            translation = dir * distance;
            setAttitude(vsg::quat(vsg::vec3(0.0f, 0.0f, 1.0f), dir));
        }
    };

    class SunGlare : public vsgUtil::Composite<vsg::StateGroup>
    {
        float mFaderMax;

    public:
        Pipeline::Material material;
        SunGlare(const Pipeline::Builder& builder)
        {
            mNode = vsg::StateGroup::create();
            auto color = Fallback::Map::getColour("Weather_Sun_Glare_Fader_Color");
            // Replicating a design flaw in MW. The color was being set on both ambient and emissive properties, which
            // multiplies the result by two, then finally gets clamped by the fixed function pipeline. With the default
            // INI settings, only the red component gets clamped, so the resulting color looks more orange than red.
            color *= 2;
            for (int i = 0; i < 3; ++i)
                color[i] = std::min(1.f, color[i]);
            mFaderMax = Fallback::Map::getFloat("Weather_Sun_Glare_Fader_Max");
            auto faderAngleMax = Fallback::Map::getFloat("Weather_Sun_Glare_Fader_Angle_Max");
            /*material.faderAngleMax*/ color.a = vsg::radians(faderAngleMax);
            material.value().emissive = color;

            auto pipelineOptions
                = Pipeline::Options{ .shader = { "sky/sunglare", Pipeline::modes({ Pipeline::Mode::MATERIAL }) },
                      .blend = true,
                      .cullMode = VK_CULL_MODE_NONE };
            depthOff(pipelineOptions);

            auto pipeline = builder.graphics->getOrCreate(pipelineOptions);
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                Pipeline::TEXTURE_SET, vsg::Descriptors{ material.descriptor() });
            mNode->stateCommands = { pipeline, bds };
            mNode->children = { sDrawQuad };
        }
        void update(float alpha) { material.setAlpha(mFaderMax * alpha); }
    };

    // Task 0047: what the Sun needs to draw itself as a computed disc ([Rendering] procedural sun and its three
    // numbers). `enabled` is only true when the setting is on, hdr is on and the Slang shader was built.
    struct ProceduralSunParams
    {
        bool enabled = false;
        float size = 1.f;
        float intensity = Render::Sun::defaultIntensity;
        float glow = 1.f;
    };

    class Sun : public CelestialBody
    {
        Pipeline::Material sunFlashMaterial;
        vsg::ref_ptr<vsg::QueryPool> mQueryPool;
        const uint32_t mQueryCount = 2;
        vsg::ref_ptr<Anim::Transform> mFlash;
        vsg::ref_ptr<vsg::Switch> mSwitch;
        std::unique_ptr<SunGlare> mGlare;
        vsg::ref_ptr<vsg::Node> mResetQueryPool;
        bool mPendingQuery = false;
        // Task 0127 stage W-S3: what a changed sun picture needs. The groups' second state command is the descriptor
        // set with the picture; it is replaced by a compiled one.
        vsg::ref_ptr<vsg::PipelineLayout> mLayout;
        vsg::ref_ptr<vsg::Sampler> mSunSampler;
        vsg::ref_ptr<vsg::Sampler> mFlashSampler;
        vsg::ref_ptr<vsg::StateGroup> mDrawGroup;
        vsg::ref_ptr<vsg::StateGroup> mQueryGroup;
        vsg::ref_ptr<vsg::StateGroup> mFlashGroup;
        bool mProcedural = false;
        float mBaseIntensity = 0.f;
        float mBaseRadius = 0.f;

    public:
        /// The picture of the sun disc (and of its occlusion query, which must count what is drawn) is replaced. False
        /// when it could not be compiled; the old picture stays.
        bool setDiscTexture(vsg::ref_ptr<vsg::Data> image, vsgUtil::CompileContext& compile)
        {
            if (!image || !mDrawGroup || !mQueryGroup)
                return false;
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout, Pipeline::TEXTURE_SET,
                vsg::Descriptors{ vsg::DescriptorImage::create(mSunSampler, image), material.descriptor() });
            if (!compile.compile(bds))
                return false;
            mDrawGroup->stateCommands[1] = bds;
            mQueryGroup->stateCommands[1] = bds;
            return true;
        }
        /// The glare picture (the quad drawn over the sun when it is seen through haze).
        bool setGlareTexture(vsg::ref_ptr<vsg::Data> image, vsgUtil::CompileContext& compile)
        {
            if (!image || !mFlashGroup)
                return false;
            auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout, Pipeline::TEXTURE_SET,
                vsg::Descriptors{ vsg::DescriptorImage::create(mFlashSampler, image), sunFlashMaterial.descriptor() });
            if (!compile.compile(bds))
                return false;
            mFlashGroup->stateCommands[1] = bds;
            return true;
        }
        float glareView = 1.f;
        float glareTimeOfDayFade = 1.f;
        float visibleRatio = 0.f;
        bool enabled = true;
        Sun(vsg::ref_ptr<const vsg::Options> textureOptions, const Pipeline::Builder& builder,
            bool occlusionQueryPrecise, const ProceduralSunParams& procedural)
        {
            if (procedural.enabled)
            {
                // The disc's numbers ride in the sun's own material (see proceduralsun.slang): the intensity, the glow
                // scale and the disc radius. The colour and alpha are set every frame, as for the textured sun.
                material.value().pbr = vsg::vec4(Render::Sun::clampIntensity(procedural.intensity),
                    std::max(0.f, procedural.glow), Render::Sun::discRadius(procedural.size), 0.f);
                mProcedural = true;
                mBaseIntensity = material.value().pbr.x;
                mBaseRadius = material.value().pbr.z;
            }
            VkQueryControlFlags queryControlFlags{};
            if (occlusionQueryPrecise)
                queryControlFlags |= VK_QUERY_CONTROL_PRECISE_BIT;
            {
                mQueryPool = vsg::QueryPool::create();
                mQueryPool->queryType = VK_QUERY_TYPE_OCCLUSION;
                mQueryPool->queryCount = mQueryCount;
                addChild(vsg::BeginQuery::create(mQueryPool, 0, queryControlFlags));
                mResetQueryPool = vsg::ResetQueryPool::create(mQueryPool);
            }

            auto sampler = builder.createSampler();
            sampler->addressModeU = sampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            share(sampler, textureOptions);

            auto sunTex = vsg::DescriptorImage::create(sampler, vsgUtil::readImage("tx_sun_05.dds", textureOptions));

            auto pipeline = builder.graphics->getOrCreate(pipelineOptions("sky/sun"));
            mLayout = pipeline->pipeline->layout;
            mSunSampler = sampler;
            auto sunBds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                Pipeline::TEXTURE_SET, vsg::Descriptors{ sunTex, material.descriptor() });
            {
                // The visible disc is the textured sun's pipeline or, with the setting, the computed one on the same
                // quad and with the same descriptor sets. The occlusion query and the flash below keep the textured
                // pipeline, so that what they count and draw is unchanged.
                auto drawPipeline
                    = procedural.enabled ? builder.graphics->getOrCreate(pipelineOptions("sky/sunproc")) : pipeline;
                auto sg = vsg::StateGroup::create();
                sg->stateCommands = { drawPipeline, sunBds };
                sg->children = { sDrawQuad };
                mDrawGroup = sg;
                addChild(sg);
            }
            addChild(vsg::EndQuery::create(mQueryPool, 0));

            auto binGroup = vsg::Group::create();
            binGroup->addChild(vsg::BeginQuery::create(mQueryPool, 1, queryControlFlags));
            {
                auto queryPipeline = builder.graphics->getOrCreate(queryOptions());
                auto sg = vsg::StateGroup::create();
                sg->stateCommands = { queryPipeline, sunBds };
                sg->children = { sDrawQuad };
                mQueryGroup = sg;
                binGroup->addChild(sg);
            }
            binGroup->addChild(vsg::EndQuery::create(mQueryPool, 1));

            mSwitch = vsg::Switch::create();
            {
                auto sg = vsg::StateGroup::create();
                auto flashTex = vsgUtil::readImage("tx_sun_flash_grey_05.dds", textureOptions);
                auto flashSampler = builder.createSampler();
                flashSampler->addressModeU = flashSampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                share(flashSampler, textureOptions);
                auto descriptorImage = vsg::DescriptorImage::create(flashSampler, flashTex);

                sunFlashMaterial.value().emissive = vsg::vec4(1, 1, 1, 1);
                auto bds = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
                    Pipeline::TEXTURE_SET, vsg::Descriptors{ descriptorImage, sunFlashMaterial.descriptor() });
                sg->stateCommands = { pipeline, bds };
                mFlashGroup = sg;
                mFlashSampler = flashSampler;
                mFlash = vsg::ref_ptr{ new Anim::Transform };
                mFlash->children = { sDrawQuad };
                sg->children = { mFlash };
                mSwitch->addChild(false, sg);
            }
            mGlare = std::make_unique<SunGlare>(builder);
            mSwitch->addChild(false, mGlare->node());
            binGroup->addChild(mSwitch);

            addChild(vsgUtil::createBinSetter(Bin_SunGlare, binGroup));
        }
        Pipeline::Options queryOptions()
        {
            auto options = pipelineOptions("sky/sun");
            options.colorWrite = false;
            options.depthTest = true;
            return options;
        }
        vsg::ref_ptr<vsg::Node> resetNode() { return mResetQueryPool; }
        void setColor(const vsg::vec4& color) { material.update(material.value().emissive, color); }
        // Task 0378: the disc's HDR intensity and radius (the pbr.x and pbr.z of its material, see
        // proceduralsun.slang); the base values of the setting come back with restoreDisc.
        void setDisc(float intensity, float radius)
        {
            material.update(material.value().pbr.x, intensity);
            material.update(material.value().pbr.z, radius);
        }
        void restoreDisc() { setDisc(mBaseIntensity, mBaseRadius); }
        bool procedural() const { return mProcedural; }
        float flareVisibility() { return enabled ? visibleRatio * material.value().diffuse.a : 0.f; }
        void updateQuery()
        {
            std::vector<uint64_t> results(mQueryCount);
            if (mQueryPool->getResults(results, 0, 0) != VK_SUCCESS)
                return;
            auto total = results[0];
            auto visible = results[1];
            visibleRatio = total > 0 ? static_cast<float>(visible) / total : 0.f;
        }
        void updateFlash()
        {
            if (visibleRatio > 0.f)
            {
                float flashScale = 2.6;
                const float fadeThreshold = 0.1;
                if (visibleRatio < fadeThreshold)
                {
                    float fade = 1.f - (fadeThreshold - visibleRatio) / fadeThreshold;
                    sunFlashMaterial.setAlpha(fade);
                }
                else if (visibleRatio < 1.f)
                {
                    sunFlashMaterial.setAlpha(1);
                    const float threshold = 0.6;
                    flashScale *= visibleRatio * (1.f - threshold) + threshold;
                }
                mFlash->setScale(flashScale);
            }
        }
        void update()
        {
            if (!enabled)
            {
                mPendingQuery = false;
                return;
            }
            if (mPendingQuery)
                updateQuery();
            mPendingQuery = true;

            auto glare = glareView * visibleRatio;
            mSwitch->setAllChildren(glare > 0.f);

            mGlare->update(glare * glareTimeOfDayFade);
            updateFlash();
        }
    };

    class Moon : public CelestialBody
    {
    public:
        enum class Type
        {
            Masser = 0,
            Secunda
        };

        // Task 0470: `skyrimTextures` draws Skyrim's own moon pictures (textures/sky/masser_<phase>.dds, secunda_<phase>.dds
        // and the disc mask moonshadow.dds) in place of Morrowind's.
        Moon(vsg::ref_ptr<const vsg::Options> options, float scaleFactor, Type type, const Pipeline::Builder& builder,
            bool skyrimTextures = false)
            : CelestialBody(scaleFactor)
            , mType(type)
            , mSkyrimTextures(skyrimTextures)
        {
            auto circleImage = vsgUtil::readImage(skyrimTextures
                    ? std::string("sky/moonshadow.dds")
                    : std::string("tx_mooncircle_full_") + (type == Type::Masser ? "m" : "s") + ".dds",
                options);
            auto sampler = builder.createSampler();
            sampler->addressModeU = sampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            share(sampler, options);

            mCircleTex = vsg::DescriptorImage::create(sampler, circleImage);

            auto po = pipelineOptions("sky/moon");
            po.shader.addMode(Pipeline::Mode::GLOW_MAP);
            auto sg = vsg::StateGroup::create();
            mPipeline = builder.graphics->getOrCreate(po);
            mStateSwitch = vsg::StateSwitch::create();
            for (uint32_t i = 0; i < static_cast<uint32_t>(MoonState::Phase::Count); ++i)
            {
                auto bds = createBindDescriptorSet(options, static_cast<MoonState::Phase>(i), builder);
                mStateSwitch->add(vsg::boolToMask(i == 0), bds);
                mStateSwitch->slot = bds->slot;
            }
            sg->stateCommands = { mPipeline, mStateSwitch };
            sg->children = { sDrawQuad };
            children = { sg };
        }
        std::string phaseName(MoonState::Phase phase)
        {
            switch (phase)
            {
                case MoonState::Phase::New:
                    return "new";
                case MoonState::Phase::WaxingCrescent:
                    return "one_wax";
                case MoonState::Phase::FirstQuarter:
                    return "half_wax";
                case MoonState::Phase::WaxingGibbous:
                    return "three_wax";
                case MoonState::Phase::WaningCrescent:
                    return "one_wan";
                case MoonState::Phase::ThirdQuarter:
                    return "half_wan";
                case MoonState::Phase::WaningGibbous:
                    return "three_wan";
                case MoonState::Phase::Full:
                    return "full";
                default:
                    return {};
            }
        }
        vsg::ref_ptr<vsg::BindDescriptorSet> createBindDescriptorSet(
            vsg::ref_ptr<const vsg::Options> options, MoonState::Phase phase, const Pipeline::Builder& builder)
        {
            std::string textureName = mSkyrimTextures ? "sky/" : "tx_";
            if (mType == Moon::Type::Secunda)
                textureName += "secunda_";
            else
                textureName += "masser_";
            textureName += phaseName(phase) + ".dds";

            auto sampler = builder.createSampler();
            sampler->addressModeU = sampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            share(sampler, options);
            auto descriptorImage = vsg::DescriptorImage::create(
                sampler, vsgUtil::readImage(textureName, options), Pipeline::Descriptors::GLOW_UNIT);

            auto descriptors = vsg::Descriptors{ descriptorImage, mCircleTex, material.descriptor() };
            return vsg::BindDescriptorSet::create(
                VK_PIPELINE_BIND_POINT_GRAPHICS, mPipeline->pipeline->layout, Pipeline::TEXTURE_SET, descriptors);
        }
        void setColor(const vsg::vec4& color)
        {
            mColour = vsg::vec3(color.x, color.y, color.z);
            material.value().emissive = vsg::vec4(color.x, color.y, color.z, material.value().emissive.a);
        }
        // `lit`: task 0127 stage W-S4. The moon shader draws the phase picture times the material's emissive colour
        // over the sky's colour, and `emissive.rgb` was never given a value (the shadow blend went into the alpha,
        // which the shader does not read for the colour): the moons were drawn black, that is, invisible at night, in
        // every game (found by drawing the quads magenta, then emissive.rgb as the colour: black). With `lit` the
        // emissive colour is the moon's colour times the shadow blend, which is what the blend is for: 0 is a solid
        // disc of the sky's colour (between moon set and rise), 1 the textured moon. Morrowind's weather does not set
        // it (its frames stay as they were; toddhow decides whether it does).
        void setState(const MoonState state, bool lit = false)
        {
            mLit = lit;
            mShadowBlend = state.mShadowBlend;
            mElevation = state.mRotationFromHorizon * static_cast<float>(Misc::VsgMath::PI) / 180.0f;
            applyEmissive();
            float radsX = ((state.mRotationFromHorizon) * static_cast<float>(Misc::VsgMath::PI)) / 180.0f;
            float radsZ = ((state.mRotationFromNorth) * static_cast<float>(Misc::VsgMath::PI)) / 180.0f;

            vsg::quat rotX(radsX, vsg::vec3(1.0f, 0.0f, 0.0f));
            vsg::quat rotZ(radsZ, vsg::vec3(0.0f, 0.0f, 1.0f));

            auto direction = rotX * rotZ * vsg::vec3(0.0f, 1.0f, 0.0f);
            setDirection(direction);

            // The moon quad is initially oriented facing down, so we need to offset its X-axis
            // rotation to rotate it to face the camera when sitting at the horizon.
            vsg::quat attX((-static_cast<float>(vsg::PI) / 2.0f) + radsX, vsg::vec3(1.0f, 0.0f, 0.0f));
            setAttitude(attX * rotZ);

            setPhase(state.mPhase);

            material.update(material.value().emissive.a, state.mShadowBlend);
            material.setAlpha(state.mMoonAlpha);
        }
        // Task 0378 stage 3: with the physical atmosphere the moon is seen through the air toward it (a low moon is
        // warm and dim). Nothing changes for a moon that is not lit (Morrowind's).
        void setPhysical(bool on, float radiusKm, float mieScale)
        {
            if (on == mPhysical && (!on || (radiusKm == mRadiusKm && mieScale == mMie)))
                return;
            mPhysical = on;
            mRadiusKm = radiusKm;
            mMie = mieScale;
            mTintValid = false;
            applyEmissive();
        }
        void applyEmissive()
        {
            if (!mLit)
                return;
            vsg::vec3 tint(1.f, 1.f, 1.f);
            if (mPhysical)
            {
                if (!mTintValid || mTintElevation != mElevation)
                {
                    mTint = Render::PhysicalSun::moonTint(mRadiusKm, mElevation, mMie);
                    mTintElevation = mElevation;
                    mTintValid = true;
                }
                tint = mTint;
            }
            material.update(material.value().emissive.r, mShadowBlend * mColour.x * tint.x);
            material.update(material.value().emissive.g, mShadowBlend * mColour.y * tint.y);
            material.update(material.value().emissive.b, mShadowBlend * mColour.z * tint.z);
        }
        unsigned int getPhaseInt() const
        {
            switch (mPhase)
            {
                case MoonState::Phase::New:
                    return 0;
                case MoonState::Phase::WaxingCrescent:
                    return 1;
                case MoonState::Phase::WaningCrescent:
                    return 1;
                case MoonState::Phase::FirstQuarter:
                    return 2;
                case MoonState::Phase::ThirdQuarter:
                    return 2;
                case MoonState::Phase::WaxingGibbous:
                    return 3;
                case MoonState::Phase::WaningGibbous:
                    return 3;
                case MoonState::Phase::Full:
                    return 4;
                default:
                    return 0;
            }
        }
        void setPhase(const MoonState::Phase& phase)
        {
            for (uint32_t i = 0; i < static_cast<uint32_t>(MoonState::Phase::Count); ++i)
                mStateSwitch->children[i].mask = vsg::boolToMask(static_cast<MoonState::Phase>(i) == phase);
        }

    private:
        vsg::ref_ptr<vsg::DescriptorImage> mCircleTex;
        vsg::ref_ptr<vsg::StateSwitch> mStateSwitch;
        vsg::ref_ptr<vsg::BindGraphicsPipeline> mPipeline;
        vsg::vec3 mColour{ 1.f, 1.f, 1.f };
        bool mLit = false;
        float mShadowBlend = 0.f;
        float mElevation = 0.5f * static_cast<float>(Misc::VsgMath::PI);
        bool mPhysical = false;
        float mRadiusKm = 0.f;
        float mMie = 1.f;
        bool mTintValid = false;
        float mTintElevation = 0.f;
        vsg::vec3 mTint{ 1.f, 1.f, 1.f };
        Type mType;
        bool mSkyrimTextures = false;
        MoonState::Phase mPhase;
    };

    Sky::Sky(Resource::ResourceSystem& resourceSystem, vsg::ref_ptr<vsgUtil::CompileContext> compile,
        bool occlusionQueryPrecise)
        : mCompile(compile)
        , mTextureOptions(resourceSystem.textureOptions)
        , mStormParticleDirection(MWWorld::Weather::defaultDirection())
        , mStormDirection(MWWorld::Weather::defaultDirection())
        , mRainRipplesEnabled(Fallback::Map::getBool("Weather_Rain_Ripples"))
        , mSnowRipplesEnabled(Fallback::Map::getBool("Weather_Snow_Ripples"))
    {
        mNode = new vsgUtil::ViewRelative;
        // OpenEden (task 0038): the lit look of the clouds (the shader's own switch is `cCloudsLit` in cloud.settings).
        mCloudsLit = Render::Cloud::useClouds(Settings::rendering().mClouds, Settings::rendering().mHdr)
            && Render::Cloud::parseLook(Settings::rendering().mCloudsLook.get()) == Render::Cloud::Look::Lit;
        mCloudShadowsOn = Render::Cloud::useShadows(
            Settings::rendering().mCloudShadows, Settings::rendering().mHdr, Settings::rendering().mAtmosphere);
        mVolumeCloudsOn = Render::CloudVolume::useVolumetricClouds(
            Settings::rendering().mVolumetricClouds, Settings::rendering().mHdr, Settings::rendering().mAtmosphere);
        mVolumeHorizon = mVolumeCloudsOn && Settings::rendering().mVolumetricCloudsHorizon;
        auto nodeOptions = vsg::Options::create(*resourceSystem.nodeOptions);
        // openeden-vsg: an unreadable sky model (the example suite's .osgt clouds and stars: an OpenSceneGraph format
        // the VSG build has no reader for) must stay empty. The world's fallback would draw the error marker, which can
        // be read now that .dae models load, with the sky's shaders around the camera, covering the view.
        for (auto& readerWriter : nodeOptions->readerWriters)
        {
            if (auto fallback = dynamic_cast<const Resource::Fallback*>(readerWriter.get()))
            {
                auto skyFallback = vsg::ref_ptr{ new Resource::Fallback(*fallback) };
                skyFallback->fallbackFiles.clear();
                readerWriter = skyFallback;
            }
        }
        auto override_ = vsg::ref_ptr{ new Pipeline::Override };
        override_->attachTo(*nodeOptions);
        mAtmosphere = std::make_unique<Atmosphere>();
        {
            override_->pipelineOptions = Atmosphere::pipelineOptions;
            mNode->addChild(vsgUtil::readNode(Settings::Manager::getString("skyatmosphere", "Models"), nodeOptions));
        }
        override_->material = {};
        mSwitch = vsg::Switch::create();
        mNode->addChild(mSwitch);
        // OpenEden (task 0364d1): the physical sky first among the layers; RenderManager hands it the table later.
        {
            const auto& rendering = Settings::rendering();
            if (rendering.mPhysicalAtmosphere && rendering.mHdr && rendering.mGBuffer)
            {
                if (!resourceSystem.builder->graphics->hasSlangShader("sky/physicalsky"))
                    Log(Debug::Warning) << "[Rendering] physical atmosphere: shaders/sky/physicalsky/main.*.spv were "
                                           "not built (this build has no slangc); the vanilla sky is drawn";
                else
                {
                    auto& slangOnly = resourceSystem.builder->graphics->slangOnlyPaths;
                    if (std::find(slangOnly.begin(), slangOnly.end(), "sky/physicalsky") == slangOnly.end())
                        slangOnly.push_back("sky/physicalsky");
                    mPhysicalSky.setup(vsg::ref_ptr{ new PhysicalSky(*resourceSystem.builder) }, mSwitch, false);
                }
            }
        }
        {
            override_->pipelineOptions = AtmosphereNight::pipelineOptions;
            auto t = vsg::ref_ptr{ new AtmosphereNight };
            override_->material = t->material.descriptor();
            vsg::ref_ptr<vsg::Node> node;
            auto night02 = Settings::Manager::getString("skynight02", "Models");
            if (resourceSystem.getVFS()->exists("meshes/" + night02))
                node = vsgUtil::readNode(night02, nodeOptions);
            else
                node = vsgUtil::readNode(Settings::Manager::getString("skynight01", "Models"), nodeOptions);
            t->children = { node };
            mAtmosphereNight.setup(t, mSwitch, false);
            override_->material = {};
        }
        // OpenEden (task 0470): Skyrim's star sphere, when the data has it.
        {
            auto stars = vsg::ref_ptr{ new SkyStars };
            if (std::getenv("OPENEDEN_NO_SKY_STARS") == nullptr
                && stars->build(*resourceSystem.builder, *resourceSystem.getVFS(), resourceSystem.textureOptions))
            {
                mSkyStars.setup(stars, mSwitch, false);
                mSkyStarsOn = true;
                Log(Debug::Info) << "Skyrim stars: " << Render::SkyStars::meshPath << " is drawn for a game pack's night";
            }
        }
        ProceduralSunParams proceduralSun;
        {
            const auto& rendering = Settings::rendering();
            if (Render::Sun::useProceduralSun(rendering.mProceduralSun, rendering.mHdr))
            {
                // The shader has no GLSL pair, so it exists only if slangc was there at build time.
                if (resourceSystem.builder->graphics->hasSlangShader("sky/sunproc"))
                {
                    auto& slangOnly = resourceSystem.builder->graphics->slangOnlyPaths;
                    if (std::find(slangOnly.begin(), slangOnly.end(), "sky/sunproc") == slangOnly.end())
                        slangOnly.push_back("sky/sunproc");
                    proceduralSun = { true, rendering.mProceduralSunSize, rendering.mProceduralSunIntensity,
                        rendering.mProceduralSunGlow };
                    Log(Debug::Info) << "Procedural sun: a computed disc in place of tx_sun_05.dds";
                }
                else
                    Log(Debug::Warning) << "[Rendering] procedural sun: shaders/sky/sunproc/main.*.spv were not built "
                                           "(this build has no slangc); the textured sun is drawn";
            }
            else if (rendering.mProceduralSun)
                Log(Debug::Warning) << "[Rendering] procedural sun needs hdr; the textured sun is drawn";
        }
        mSun.setup(vsg::ref_ptr{ new Sun(
                       resourceSystem.textureOptions, *resourceSystem.builder, occlusionQueryPrecise, proceduralSun) },
            mSwitch, true);

        // Task 0470: a game pack's weather (neutral weather) draws Skyrim's moons when the data has their pictures.
        bool skyrimMoons = false;
        if (Settings::game().mNeutralWorld.get() && Settings::game().mNeutralWeather.get()
            && std::getenv("OPENEDEN_NO_SKYRIM_MOONS") == nullptr)
        {
            skyrimMoons = true;
            for (const char* name : { "moonshadow", "masser_new", "masser_one_wax", "masser_half_wax", "masser_three_wax",
                     "masser_full", "masser_three_wan", "masser_half_wan", "masser_one_wan", "secunda_new",
                     "secunda_one_wax", "secunda_half_wax", "secunda_three_wax", "secunda_full", "secunda_three_wan",
                     "secunda_half_wan", "secunda_one_wan" })
                skyrimMoons = skyrimMoons
                    && resourceSystem.getVFS()->exists(VFS::Path::Normalized(std::string("textures/sky/") + name + ".dds"));
            if (skyrimMoons)
                Log(Debug::Info) << "Skyrim moons: textures/sky/masser_*.dds and secunda_*.dds";
        }
        mMasser.setup(
            vsg::ref_ptr{ new Moon(resourceSystem.textureOptions, Fallback::Map::getFloat("Moons_Masser_Size") / 125,
                Moon::Type::Masser, *resourceSystem.builder, skyrimMoons) },
            mSwitch, true);
        mSecunda.setup(
            vsg::ref_ptr{ new Moon(resourceSystem.textureOptions, Fallback::Map::getFloat("Moons_Secunda_Size") / 125,
                Moon::Type::Secunda, *resourceSystem.builder, skyrimMoons) },
            mSwitch, true);
        mMoonScriptColor = Fallback::Map::getColour("Moons_Script_Color");

        // OpenEden (task 0079): the cirrus layer, after the moons and before the low cloud layers. Nothing is made
        // unless the setting took effect, so with it off the sky is what it was.
        {
            const auto& rendering = Settings::rendering();
            if (rendering.mCirrus)
            {
                if (!Render::Cirrus::useCirrus(rendering.mCirrus, rendering.mHdr, rendering.mAtmosphere))
                    Log(Debug::Warning) << "[Rendering] cirrus needs hdr and atmosphere; no cirrus is drawn";
                else if (!resourceSystem.builder->graphics->hasSlangShader("sky/cirrus"))
                    Log(Debug::Warning) << "[Rendering] cirrus: shaders/sky/cirrus/main.*.spv were not built (this "
                                           "build has no slangc); no cirrus is drawn";
                else
                {
                    auto& slangOnly = resourceSystem.builder->graphics->slangOnlyPaths;
                    if (std::find(slangOnly.begin(), slangOnly.end(), "sky/cirrus") == slangOnly.end())
                        slangOnly.push_back("sky/cirrus");
                    Cirrus::Settings settings;
                    settings.coverageScale = rendering.mCirrusCoverage;
                    settings.opacityScale = rendering.mCirrusOpacity;
                    settings.altitudeMeters = rendering.mCirrusAltitude * 1000.f;
                    settings.windScale = rendering.mCirrusWindScale;
                    if (const auto quality = Render::Cirrus::parseQuality(rendering.mCirrusQuality.get()))
                        settings.quality = *quality;
                    else
                        Log(Debug::Warning) << "[Rendering] cirrus quality \"" << rendering.mCirrusQuality.get()
                                            << "\" is not low, medium or high; medium is used";
                    if (const auto view = Render::Cirrus::parseDebugView(rendering.mCirrusDebug.get()))
                        settings.debugView = *view;
                    else
                        Log(Debug::Warning)
                            << "[Rendering] cirrus debug \"" << rendering.mCirrusDebug.get()
                            << "\" is not none, density, share, light, footprint or pattern; none is used";
                    mCirrus.setup(vsg::ref_ptr{ new Cirrus(*resourceSystem.builder, settings) }, mSwitch, false);
                    mCirrusOn = true;
                    mCirrusDebugOn = settings.debugView != Render::Cirrus::DebugView::None;
                    Log(Debug::Info) << "Cirrus: a procedural high cloud layer at " << settings.altitudeMeters << " m";
                }
            }
        }

        // OpenEden (task 0389): the aurora, beside the cirrus (before the low cloud layers, so they hide it).
        {
            const auto& rendering = Settings::rendering();
            if (rendering.mAurora)
            {
                if (!(rendering.mHdr && rendering.mAtmosphere))
                    Log(Debug::Warning) << "[Rendering] aurora needs hdr and atmosphere; no aurora is drawn";
                else if (!resourceSystem.builder->graphics->hasSlangShader("sky/aurora"))
                    Log(Debug::Warning) << "[Rendering] aurora: shaders/sky/aurora/main.*.spv were not built (this "
                                           "build has no slangc); no aurora is drawn";
                else
                {
                    auto& slangOnly = resourceSystem.builder->graphics->slangOnlyPaths;
                    if (std::find(slangOnly.begin(), slangOnly.end(), "sky/aurora") == slangOnly.end())
                        slangOnly.push_back("sky/aurora");
                    mAurora.setup(vsg::ref_ptr{ new Aurora(*resourceSystem.builder, rendering.mAuroraIntensity) },
                        mSwitch, false);
                    mAuroraOn = true;
                    Log(Debug::Info) << "Aurora: a procedural night sky layer, intensity "
                                     << rendering.mAuroraIntensity.get();
                }
            }
        }

        // OpenEden (task 0094 stage W5): the rainbow, beside the aurora.
        {
            const auto& rendering = Settings::rendering();
            if (rendering.mRainbow)
            {
                if (!(rendering.mHdr && rendering.mAtmosphere))
                    Log(Debug::Warning) << "[Rendering] rainbow needs hdr and atmosphere; no rainbow is drawn";
                else if (!resourceSystem.builder->graphics->hasSlangShader("sky/rainbow"))
                    Log(Debug::Warning) << "[Rendering] rainbow: shaders/sky/rainbow/main.*.spv were not built (this "
                                           "build has no slangc); no rainbow is drawn";
                else
                {
                    auto& slangOnly = resourceSystem.builder->graphics->slangOnlyPaths;
                    if (std::find(slangOnly.begin(), slangOnly.end(), "sky/rainbow") == slangOnly.end())
                        slangOnly.push_back("sky/rainbow");
                    mRainbow.setup(vsg::ref_ptr{ new Rainbow(*resourceSystem.builder, rendering.mRainbowIntensity) },
                        mSwitch, false);
                    mRainbowOn = true;
                    Log(Debug::Info) << "Rainbow: a primary and secondary bow opposite the sun after rain, intensity "
                                     << rendering.mRainbowIntensity.get();
                }
            }
        }

        {
            override_->pipelineOptions = Clouds::pipelineOptions;
            auto node = vsgUtil::readNode(Settings::Manager::getString("skyclouds", "Models"), nodeOptions);
            mClouds.setup(vsg::ref_ptr{ new Clouds(node) }, mSwitch, false);
            mNextClouds.setup(vsg::ref_ptr{ new Clouds(node) }, mSwitch, false);
            // Task 0127 stage W-S3: the pool of extra layers, only for a game pack's weather.
            if (Settings::game().mNeutralWorld.get() && Settings::game().mNeutralWeather.get())
            {
                const std::size_t layers = static_cast<std::size_t>(std::clamp(
                    Settings::game().mNeutralWeatherCloudLayers.get(), 0, static_cast<int>(kMaxExtraCloudLayers)));
                mExtraClouds.resize(layers);
                mExtraCloudTimers.assign(layers, 0.f);
                mExtraCloudSpeeds.assign(layers, 0.f);
                for (auto& layer : mExtraClouds)
                    layer.setup(vsg::ref_ptr{ new Clouds(node) }, mSwitch, false);
            }
            // shareDescriptorSet();
        }

        // mUnderwaterSwitch = new UnderwaterSwitchCallback(skyroot);
    }

    Sky::~Sky() {}

    vsg::ref_ptr<vsg::Node> Sky::resetNode()
    {
        return mSun->resetNode();
    }

    void Sky::createRain() {}

    void Sky::destroyRain()
    {
        /*
        if (!mRainNode)
            return;

        mRootNode->removeChild(mRainNode);
        mRainNode = nullptr;
        mPlacer = nullptr;
        mCounter = nullptr;
        mRainParticleSystem = nullptr;
        mRainShooter = nullptr;
        */
    }

    int Sky::getMasserPhase() const
    {
        return mMasser->getPhaseInt();
    }

    int Sky::getSecundaPhase() const
    {
        return mSecunda->getPhaseInt();
    }

    bool Sky::hasRain() const
    {
        return !mRainEffect.empty();
    }

    float Sky::getRainIntensity() const
    {
        // OpenMW 0.51 drew rain ripples on water only for rain (Weather_Rain_Ripples) and for the snow effect
        // (Weather_Snow_Ripples), at the precipitation alpha (SkyManager::getRainRipplesEnabled, cf3dbd3aa7).
        if (hasRain())
            return mRainRipplesEnabled ? mPrecipitationAlpha : 0.f;
        if (mCurrentParticleEffect == Settings::models().mWeathersnow.get().value())
            return mSnowRipplesEnabled ? mPrecipitationAlpha : 0.f;
        return 0.f;
    }

    void Sky::update(float duration)
    {
        switchUnderwaterRain();
        updateParticleOrientation();

        /*
        if (mIsStorm && mParticleNode)
        {
            vsg::dquat quat;
            quat.makeRotate(MWWorld::Weather::defaultDirection(), mStormParticleDirection);
            // Morrowind deliberately rotates the blizzard mesh, so so should we.
            if (mCurrentParticleEffect == Settings::Manager::getString("weatherblizzard", "Models"))
                quat.makeRotate(vsg::vec3(-1,0,0), mStormParticleDirection);
            mParticleNode->setAttitude(quat);
        }
        */

        // OpenEden (task 0038): the share of the lit look the weather has moves to its target over a few seconds of
        // game time, so a change of weather does not make the clouds jump. It rides in the clouds' material
        // (specular alpha, which the cloud shader does not otherwise use); 0, as created, when the look is off.
        if (mCloudsLit || mCloudShadowsOn)
        {
            const float step = duration / cloudShareSeconds;
            mCloudShare += std::clamp(mCloudShareTarget - mCloudShare, -step, step);
        }
        if (mCloudsLit)
        {
            for (auto* clouds : { &*mClouds, &*mNextClouds })
            {
                clouds->material.setCloudShare(mCloudShare);
            }
        }

        // OpenEden (task 0042): the volume's share eases to its weather's value, and its wind blows with the weather's
        // cloud speed, in simulation time.
        if (mVolumeImage)
        {
            mVolumeShare = Render::CloudVolume::easeShare(mVolumeShare, mVolumeShareTarget, duration);
            const float step = Render::CloudVolume::windStep(mCloudSpeed, duration);
            mVolumeWind[0] += static_cast<double>(Render::CloudVolume::windDirection[0]) * step;
            mVolumeWind[1] += static_cast<double>(Render::CloudVolume::windDirection[1]) * step;
        }

        if (mCirrusOn)
            updateCirrus(duration);
        if (mAuroraOn)
            updateAurora(duration);
        if (mRainbowOn)
            updateRainbow(duration);

        // UV Scroll the clouds
        mCloudAnimationTimer += duration * mCloudSpeed * 0.003;
        vsg::mat4 texmat = vsg::translate(vsg::vec3(0, -mCloudAnimationTimer, 0));
        mClouds->texmat.value() = texmat;
        mClouds->texmat.dirty();
        if (mCloudBlendFactor > 0)
        {
            mNextClouds->texmat.value() = texmat;
            mNextClouds->texmat.dirty();
        }

        // morrowind rotates each cloud mesh independently
        vsg::dquat rotation = Misc::VsgMath::makeRotate(MWWorld::Weather::defaultDirection(), mStormDirection);
        mClouds->setAttitude(vsg::quat(rotation));
        for (std::size_t i = 0; i < mExtraClouds.size(); ++i)
        {
            mExtraCloudTimers[i] += duration * mExtraCloudSpeeds[i] * 0.003f;
            mExtraClouds[i]->texmat.value() = vsg::translate(vsg::vec3(0, -mExtraCloudTimers[i], 0));
            mExtraClouds[i]->texmat.dirty();
            mExtraClouds[i]->setAttitude(vsg::quat(rotation));
        }

        rotation = Misc::VsgMath::makeRotate(MWWorld::Weather::defaultDirection(), mNextStormDirection);
        mNextClouds->setAttitude(vsg::quat(rotation));
        if (mCloudShadowsOn)
        {
            // The same rotations as the layers above, as the shader's matrices (dome space to world).
            const vsg::dquat layerRotation[2]
                = { Misc::VsgMath::makeRotate(MWWorld::Weather::defaultDirection(), mStormDirection),
                      Misc::VsgMath::makeRotate(MWWorld::Weather::defaultDirection(), mNextStormDirection) };
            for (int layer = 0; layer < 2; ++layer)
            {
                const vsg::mat4 m = vsg::rotate(vsg::quat(layerRotation[layer]));
                for (int column = 0; column < 3; ++column)
                    for (int row = 0; row < 3; ++row)
                        mCloudRotation[layer][column * 3 + row] = m[column][row];
            }
        }

        mSun->update();
    }

    void Sky::setAtmosphereNightRoll(float roll)
    {
        mAtmosphereNight->setAttitude(vsg::quat(roll, vsg::vec3(0, 0, 1)));
        if (mSkyStarsOn)
            mSkyStars->setAttitude(vsg::quat(roll, vsg::vec3(0, 0, 1)));
    }

    void Sky::setMoonColour(bool red)
    {
        mSecunda->setColor(red ? mMoonScriptColor : vsg::vec4(1, 1, 1, 1));
    }

    void Sky::updateRainParameters()
    {
        /*
        if (mRainShooter)
        {
            float angle = -std::atan(mWindSpeed/50.f);
            mRainShooter->setVelocity(vsg::vec3(0, mRainSpeed*std::sin(angle), -mRainSpeed/std::cos(angle)));
            mRainShooter->setAngle(angle);

            vsg::vec3 rainRange = vsg::vec3(mRainDiameter, mRainDiameter, (mRainMinHeight+mRainMaxHeight)/2.f);

            mPlacer->setXRange(-rainRange.x / 2, rainRange.x / 2);
            mPlacer->setYRange(-rainRange.y / 2, rainRange.y / 2);
            mPlacer->setZRange(-rainRange.z / 2, rainRange.z / 2);

            mCounter->setNumberOfParticlesPerSecondToCreate(mRainMaxRaindrops/mRainEntranceSpeed*20);
        }
        */
    }

    void Sky::switchUnderwaterRain()
    {
        /*
        if (!mRainParticleSystem)
            return;

        bool freeze = mUnderwaterSwitch->isUnderwater();
        mRainParticleSystem->setFrozen(freeze);
        */
    }

    void Sky::setWeather(const WeatherResult& weather)
    {
        mRainEntranceSpeed = weather.mRainEntranceSpeed;
        mRainMaxRaindrops = weather.mRainMaxRaindrops;
        mRainDiameter = weather.mRainDiameter;
        mRainMinHeight = weather.mRainMinHeight;
        mRainMaxHeight = weather.mRainMaxHeight;
        mRainSpeed = weather.mRainSpeed;
        mWindSpeed = weather.mWindSpeed;
        mBaseWindSpeed = weather.mBaseWindSpeed;

        if (mRainEffect != weather.mRainEffect)
        {
            mRainEffect = weather.mRainEffect;
            if (!mRainEffect.empty())
            {
                // createRain();
            }
            else
            {
                // destroyRain();
            }
        }

        // updateRainParameters();

        mIsStorm = weather.mIsStorm;
        mStormDirection = weather.mStormDirection;

        mNextStormDirection = weather.mNextStormDirection;

        // openeden-vsg: the effect itself is drawn by WeatherEffects in the main scene (task 0012, V4a).
        mCurrentParticleEffect = weather.mParticleEffect;

        mClouds->setTexture(getOrCreateCloudTexture(weather.mCloudTexture), *mCompile);
        mClouds.setEnabled(mClouds->textureValid() && !mCirrusDebugOn);
        mCloudBlendFactor = std::clamp(weather.mCloudBlendFactor, 0.f, 1.f);
        mClouds->material.setAlpha(1.f - mCloudBlendFactor);
        mClouds->material.setTint(weather.mCloudTint);
        if (!weather.mNextCloudTexture.empty())
        {
            mNextClouds->setTexture(getOrCreateCloudTexture(weather.mNextCloudTexture), *mCompile);
            mNextClouds->material.setAlpha(mCloudBlendFactor);
            mNextClouds->material.setTint(weather.mCloudTint);
        }
        mNextClouds.setEnabled(mCloudBlendFactor > 0.f && mNextClouds->textureValid() && !mCirrusDebugOn);
        mCloudSpeed = weather.mCloudSpeed;
        applyExtraClouds(weather);
        applySunAndMoons(weather);
        if (mCloudsLit || mCloudShadowsOn)
        {
            mCloudShareTarget = Render::Cloud::weatherShare(weather.mGlareView, weather.mIsStorm);
            // The first weather (a new game or a load) starts at its share instead of fading in.
            if (!mCloudShareSet)
                mCloudShare = mCloudShareTarget;
            mCloudShareSet = true;
        }
        if (mCloudShadowsOn)
        {
            const auto gridOf = [this](const std::string& file) -> const std::vector<float>* {
                const auto found = mCloudGrids.find(file);
                return found != mCloudGrids.end() ? &found->second : nullptr;
            };
            mCloudGrid[0] = gridOf(weather.mCloudTexture);
            mCloudGrid[1] = weather.mNextCloudTexture.empty() ? nullptr : gridOf(weather.mNextCloudTexture);
        }

        if (mVolumeCloudsOn)
            applyVolumeClouds(weather);
        if (mCirrusOn)
            applyCirrus(weather);
        if (mAuroraOn)
            applyAurora(weather);
        if (mRainbowOn)
            applyRainbow(weather);

        mSkyColor = weather.mSkyColor;
        mSkyColor.a = weather.mGlareView;

        mSun->setColor(weather.mSunDiscColor);
        mSun->material.setAlpha(weather.mSunDiscColor.a);
        mSun->glareView = weather.mGlareView;
        mPhysicalSunWeatherAlpha = weather.mSunDiscColor.a;
        if (mPhysicalSunOn)
            applyPhysicalSun();

        if (weather.mNight)
            mAtmosphereNight->material.setAlpha(weather.mNightFade);
        // Task 0426: Morrowind's nebula dome is not drawn under a game pack's weather.
        mAtmosphereNight.setEnabled(Render::NightDome::shown(weather.mNight, weather.mAuroraDriven));
        // Task 0470: a game pack's weather draws Skyrim's stars instead.
        if (mSkyStarsOn)
        {
            const bool stars = Render::SkyStars::shown(weather.mNight, weather.mAuroraDriven, true);
            if (stars)
                mSkyStars->material.setAlpha(weather.mNightFade);
            mSkyStars.setEnabled(stars);
        }

        mPrecipitationAlpha = weather.mPrecipitationAlpha;
        mLightSize = 8 + (weather.mNightFade * 20);
    }

    // Task 0127 stage W-S3. The extra layers use the same cloud pipeline as the first picture; each has its alpha (the
    // game's, already scaled by a transition), tint (the game's, times the atmosphere's) and drift. With the volumetric
    // clouds on the layers are not drawn (the volume replaces the cloud dome).
    void Sky::applyExtraClouds(const WeatherResult& weather)
    {
        for (std::size_t i = 0; i < mExtraClouds.size(); ++i)
        {
            const bool used = i < weather.mExtraClouds.size() && !mCirrusDebugOn && !mVolumeCloudsOn;
            if (used)
            {
                const ExtraCloudLayer& layer = weather.mExtraClouds[i];
                mExtraClouds[i]->setTexture(getOrCreateCloudTexture(layer.mTexture), *mCompile);
                mExtraClouds[i]->material.setAlpha(std::clamp(layer.mAlpha, 0.f, 1.f));
                mExtraClouds[i]->material.setTint(vsg::vec3(layer.mTint.x * weather.mCloudTint.x,
                    layer.mTint.y * weather.mCloudTint.y, layer.mTint.z * weather.mCloudTint.z));
                mExtraCloudSpeeds[i] = layer.mSpeed;
            }
            mExtraClouds[i].setEnabled(
                used && mExtraClouds[i]->textureValid() && weather.mExtraClouds[i].mAlpha > 0.001f);
        }
    }

    // The climate's sun pictures replace the engine's when they are named (once per name), and a moon the climate does
    // not have is drawn with alpha 0.
    void Sky::applySunAndMoons(const WeatherResult& weather)
    {
        if (!weather.mSunTexture.empty() && weather.mSunTexture != mSunTextureName)
        {
            mSunTextureName = weather.mSunTexture;
            if (!mSun->setDiscTexture(vsgUtil::readImage(mSunTextureName, mTextureOptions), *mCompile))
                Log(Debug::Warning) << "Sky: the sun picture " << mSunTextureName << " could not be used";
            else
                Log(Debug::Info) << "Sky: the sun picture is " << mSunTextureName;
        }
        if (!weather.mSunGlareTexture.empty() && weather.mSunGlareTexture != mSunGlareTextureName)
        {
            mSunGlareTextureName = weather.mSunGlareTexture;
            if (!mSun->setGlareTexture(vsgUtil::readImage(mSunGlareTextureName, mTextureOptions), *mCompile))
                Log(Debug::Warning) << "Sky: the sun glare picture " << mSunGlareTextureName << " could not be used";
            else
                Log(Debug::Info) << "Sky: the sun glare picture is " << mSunGlareTextureName;
        }
        mMasserAvailable = weather.mMasserAvailable;
        mSecundaAvailable = weather.mSecundaAvailable;
        mLitMoons = weather.mLitMoons;
    }

    void Sky::sunEnable()
    {
        mSun.setEnabled(true);
        mSun->enabled = true;
    }

    void Sky::sunDisable()
    {
        mSun.setEnabled(false);
        mSun->enabled = false;
    }

    void Sky::setStormParticleDirection(const vsg::vec3& direction)
    {
        mStormParticleDirection = direction;
    }

    void Sky::getRainParameters(Rain::Parameters& out) const
    {
        out.enabled = !mRainEffect.empty();
        out.speed = mRainSpeed;
        out.diameter = mRainDiameter;
        out.minHeight = mRainMinHeight;
        out.maxHeight = mRainMaxHeight;
        out.entranceSpeed = mRainEntranceSpeed;
        out.maxRaindrops = mRainMaxRaindrops;
        out.windSpeed = mWindSpeed;
        out.alpha = mPrecipitationAlpha;
    }

    void Sky::updateParticleOrientation()
    {
        // As OpenMW's SkyManager::update: only storms turn the effect, and it keeps its last turn afterwards.
        if (!mIsStorm)
            return;
        vsg::dquat quat = Misc::VsgMath::makeRotate(MWWorld::Weather::defaultDirection(), mStormParticleDirection);
        // Morrowind deliberately rotates the blizzard mesh, so so should we.
        if (mCurrentParticleEffect == Settings::models().mWeatherblizzard.get().value())
            quat = Misc::VsgMath::makeRotate(vsg::vec3(-1, 0, 0), mStormParticleDirection);
        mParticleOrientation = vsg::quat(quat);
    }

    float Sky::getSunFlareVisibility()
    {
        return mSun ? mSun->flareVisibility() : 0.f;
    }

    void Sky::setSunDirection(const vsg::vec3& direction)
    {
        mSun->setDirection(direction);
        if (vsg::length(direction) > 1e-4f)
            mSunDirection = vsg::normalize(direction);
    }

    void Sky::setMasserState(const MoonState& state)
    {
        MoonState shown = state;
        if (!mMasserAvailable)
            shown.mMoonAlpha = 0.f;
        mMasser->setState(shown, mLitMoons);
        // mMasser.setEnabled(isBelowHorizon);
        // CullScreenSpaceQuad(
    }

    void Sky::setSecundaState(const MoonState& state)
    {
        MoonState shown = state;
        if (!mSecundaAvailable)
            shown.mMoonAlpha = 0.f;
        mSecunda->setState(shown, mLitMoons);
        // mSecunda.setEnabled(isBelowHorizon);
    }

    void Sky::setDate(int day, int month)
    {
        mDay = day;
        mMonth = month;
    }

    void Sky::setGlareTimeOfDayFade(float val)
    {
        mSun->glareTimeOfDayFade = val;
    }

    bool Sky::hasPhysicalSky() const
    {
        return mPhysicalSky.get() != nullptr;
    }

    void Sky::setPhysicalSky(vsg::ref_ptr<vsg::Descriptor> skyView)
    {
        if (!mPhysicalSky)
            return;
        mPhysicalSky.setEnabled(mPhysicalSky->setSky(std::move(skyView), *mCompile));
    }

    void Sky::setPhysicalSkyFrame(const vsg::vec4& ambient, const vsg::vec4& diffuse)
    {
        if (mPhysicalSky)
            mPhysicalSky->setFrame(ambient, diffuse);
    }

    bool Sky::hasProceduralSun() const
    {
        return mSun && mSun->procedural();
    }

    // Task 0378: the physical sun's disc. The colour and brightness come from the air between the camera and the sun
    // (Render::PhysicalSun, worked out by RenderManager each frame); a sun behind the ground has intensity 0 and is not
    // drawn. The weather's own alpha (clouds, storms) is kept.
    void Sky::setPhysicalSun(const vsg::vec3& colour, float intensity, float radius)
    {
        if (!hasProceduralSun())
            return;
        mPhysicalSunOn = true;
        mPhysicalSunColour = colour;
        mPhysicalSunIntensity = intensity;
        mPhysicalSunRadius = radius;
        applyPhysicalSun();
    }

    // Task 0419 follow-up a4: the cirrus' sun colour from the physical atmosphere (the volume clouds' rule, at the
    // layer's height). `clearCirrusSunTint` goes back to the haze glow's tint.
    void Sky::setCirrusSunTint(const vsg::vec3& tint)
    {
        mCirrusSunTintOn = true;
        mCirrusSunTint = tint;
    }

    void Sky::clearCirrusSunTint()
    {
        mCirrusSunTintOn = false;
    }

    void Sky::setPhysicalMoons(bool on, float radiusKm, float mieScale)
    {
        mMasser->setPhysical(on, radiusKm, mieScale);
        mSecunda->setPhysical(on, radiusKm, mieScale);
    }

    void Sky::clearPhysicalSun()
    {
        if (!mPhysicalSunOn)
            return;
        mPhysicalSunOn = false;
        // The weather's colour and alpha are written again by its next setWeather; the disc's own numbers are now.
        mSun->restoreDisc();
        mSun->material.setAlpha(mPhysicalSunWeatherAlpha);
    }

    void Sky::applyPhysicalSun()
    {
        mSun->setColor(
            vsg::vec4(mPhysicalSunColour.x, mPhysicalSunColour.y, mPhysicalSunColour.z, mPhysicalSunWeatherAlpha));
        mSun->setDisc(mPhysicalSunIntensity, mPhysicalSunRadius);
        mSun->material.setAlpha(mPhysicalSunIntensity > 0.f ? mPhysicalSunWeatherAlpha : 0.f);
    }

    void Sky::setVolumeClouds(vsg::ref_ptr<vsg::Descriptor> image)
    {
        mVolumeImage = std::move(image);
    }

    Sky::VolumeCloudInput Sky::getVolumeClouds() const
    {
        VolumeCloudInput input;
        input.valid = mVolumeImage != nullptr;
        input.coverage = mVolumeCoverage;
        // With the variety on the wind wraps by the large tile (a whole number of every noise tile).
        const bool variety = Settings::rendering().mVolumetricCloudsVariety || Settings::rendering().mStormClouds;
        input.windX = variety ? Render::CloudVolume::wrapWind(mVolumeWind[0], Render::CloudVolume::largeTileMeters)
                              : Render::CloudVolume::wrapWind(mVolumeWind[0]);
        input.windY = variety ? Render::CloudVolume::wrapWind(mVolumeWind[1], Render::CloudVolume::largeTileMeters)
                              : Render::CloudVolume::wrapWind(mVolumeWind[1]);
        input.share = mVolumeShare;
        return input;
    }

    // Task 0042: the weather's coverage from its cloud pictures, and the cloud dome showing the volume's picture where
    // the weather lets the volume draw. The vanilla picture stays on the second dome, fading out as the share rises.
    void Sky::applyVolumeClouds(const WeatherResult& weather)
    {
        const auto meanThickness = [this](const std::string& file) {
            const auto found = mCloudMeanThickness.find(file);
            return found != mCloudMeanThickness.end() ? found->second : 0.f;
        };
        // Task 0420: a game pack's weather (mAuroraDriven is set for pack weathers only, Morrowind's never) goes
        // through the pack thickness table, and a blank first picture takes the thickest of the other layers.
        const bool pack = weather.mAuroraDriven;
        float otherLayers = 0.f;
        if (pack)
            for (const ExtraCloudLayer& layer : weather.mExtraClouds)
            {
                getOrCreateCloudTexture(layer.mTexture); // builds the thickness grid when it is not there yet
                otherLayers = std::max(otherLayers, meanThickness(layer.mTexture));
            }
        const auto coverageOf = [&](const std::string& file) {
            float thickness = meanThickness(file);
            if (!pack)
                return Render::CloudVolume::coverageFromThickness(thickness);
            std::string lower = file;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const bool blank = lower.size() >= 9 && lower.compare(lower.size() - 9, 9, "alpha.dds") == 0;
            thickness = Render::CloudVolume::effectiveThickness(thickness, blank, otherLayers);
            return Render::CloudVolume::coverageFromThickness(Render::CloudVolume::packThickness(thickness));
        };
        const float current = coverageOf(weather.mCloudTexture);
        const float next = weather.mNextCloudTexture.empty() ? current : coverageOf(weather.mNextCloudTexture);
        mVolumeCoverage = Render::CloudVolume::blendCoverage(current, next, mCloudBlendFactor);
        {
            // Task 0094 stage W2: with the storm clouds a raining weather (the thunderstorm) takes the volume.
            Render::StormClouds::Settings storm;
            storm.enabled = Settings::rendering().mStormClouds;
            mVolumeShareTarget = Render::StormClouds::shareTarget(
                storm, weather.mIsStorm, !weather.mRainEffect.empty(), weather.mFogDepth);
            // Task 0094 stage W5: ash, blight and blizzard take the volume.
            mVolumeShareTarget = Render::StormExtras::shareTarget(
                Settings::rendering().mStormCloudsAsh, mPrecipKind, mVolumeShareTarget);
        }
        if (std::abs(mVolumeCoverage - mVolumeCoverageLogged) > 0.01f)
        {
            Log(Debug::Info) << "Volumetric clouds: coverage " << mVolumeCoverage << " (" << weather.mCloudTexture
                             << " thickness " << meanThickness(weather.mCloudTexture) << "), share target "
                             << mVolumeShareTarget;
            mVolumeCoverageLogged = mVolumeCoverage;
        }
        // The first weather (a new game or a load) starts at its share instead of fading in.
        if (!mVolumeShareSet)
            mVolumeShare = mVolumeShareTarget;
        mVolumeShareSet = true;
        if (!mVolumeImage)
            return;

        // Task 0094 stage W5: the volume's light is tinted for the wind storms (the shader multiplies by the tint).
        const bool tinted = Settings::rendering().mStormCloudsAsh && Render::StormExtras::isWindStorm(mPrecipKind);
        mClouds->material.setVolumeClouds(mVolumeShare > 0.f, mVolumeHorizon, tinted);
        if (tinted)
        {
            const auto tint = Render::StormExtras::tintAtShare(mPrecipKind, mVolumeShare);
            mClouds->material.setTint(vsg::vec3(tint[0], tint[1], tint[2]));
        }
        // Horizon mode: the dome stops 5.7 degrees above the horizon, so the volume's dome is lowered until its rim is
        // below it; the vanilla picture, when it has the dome, is not moved.
        mClouds->translation
            = vsg::vec3(0.f, 0.f, mVolumeHorizon && mVolumeShare > 0.f ? -Render::CloudVolume::domeHorizonDrop : 0.f);
        if (mVolumeShare <= 0.f)
            return;
        mClouds->setTexture(mVolumeImage, *mCompile);
        mClouds->material.setAlpha(mVolumeShare);
        mClouds.setEnabled(mClouds->textureValid());
        // The vanilla picture (the next weather's once it is more than half in) on the second dome, for the part of the
        // sky the volume does not take.
        const std::string& picture = (mCloudBlendFactor > 0.5f && !weather.mNextCloudTexture.empty())
            ? weather.mNextCloudTexture
            : weather.mCloudTexture;
        if (mVolumeShare < 1.f)
        {
            mNextClouds->setTexture(getOrCreateCloudTexture(picture), *mCompile);
            mNextClouds->material.setAlpha(1.f - mVolumeShare);
            mNextClouds->material.setTint(weather.mCloudTint);
            mNextClouds.setEnabled(mNextClouds->textureValid());
        }
        else
            mNextClouds.setEnabled(false);
    }

    // Task 0079: the cirrus's share of the sky from the weather, as the volumetric clouds' coverage is worked out: the
    // mean thickness of the cloud pictures (built whenever the cirrus is on, see getOrCreateCloudTexture) through
    // coverageFromThickness, blended by the manager's factor. The layer thins as the low clouds thicken, and is gone in
    // storms and fog. The share eases to its target in updateCirrus.
    void Sky::applyCirrus(const WeatherResult& weather)
    {
        const auto meanThickness = [this](const std::string& file) {
            const auto found = mCloudMeanThickness.find(file);
            return found != mCloudMeanThickness.end() ? found->second : 0.f;
        };
        const float current = Render::CloudVolume::coverageFromThickness(meanThickness(weather.mCloudTexture));
        const float next = weather.mNextCloudTexture.empty()
            ? current
            : Render::CloudVolume::coverageFromThickness(meanThickness(weather.mNextCloudTexture));
        const float lowCoverage = Render::CloudVolume::blendCoverage(current, next, mCloudBlendFactor);
        mCirrusShareTarget = Render::Cirrus::shareTarget(lowCoverage, weather.mIsStorm, weather.mFogDepth)
            * Render::Cirrus::dayFactor(mDay, mMonth);
        mSunElevation = weather.mSunElevation;
        mCirrusTint = weather.mCloudTint;
        if (std::abs(lowCoverage - mCirrusCoverageLogged) > 0.01f)
        {
            Log(Debug::Info) << "Cirrus: low cloud coverage " << lowCoverage << " (" << weather.mCloudTexture
                             << " thickness " << meanThickness(weather.mCloudTexture) << "), share target "
                             << mCirrusShareTarget;
            mCirrusCoverageLogged = lowCoverage;
        }
        // The first weather (a new game or a load) starts at its share instead of fading in.
        if (!mCirrusShareSet)
            mCirrusShare = mCirrusShareTarget;
        mCirrusShareSet = true;
    }

    // The share eases to its target; the wind's drift and the morph sum in simulation time (never a clock) and are
    // wrapped by the pattern's period, so the floats the shader gets stay small and the noise shows no jump.
    void Sky::updateCirrus(float duration)
    {
        mCirrusShare = Render::Cirrus::easedShare(mCirrusShare, mCirrusShareTarget, duration);
        mCirrusDrift = Render::Cirrus::wrapDrift(
            mCirrusDrift + Render::Cirrus::driftDistance(mCloudSpeed, mCirrus->settings.windScale, duration));
        // One period of the evolution coordinate is 76,800 s; the sum stays exact in a double for a whole session.
        constexpr double secondsPerPeriod
            = static_cast<double>(Render::Cirrus::morphSeconds) * Render::Cirrus::noisePeriodCells;
        mCirrusSeconds = std::fmod(mCirrusSeconds + std::max(duration, 0.f), secondsPerPeriod);

        Cirrus::Frame frame;
        frame.share = mCirrusShare;
        frame.driftMeters = static_cast<float>(mCirrusDrift);
        frame.morph = Render::Cirrus::wrapMorph(mCirrusSeconds);
        frame.sunElevation = mSunElevation;
        frame.tint = mCirrusTint;
        frame.useSunTint = mCirrusSunTintOn;
        frame.sunTint = mCirrusSunTint;
        mCirrus->setFrame(frame);
        if (mCirrusShare <= 0.f && mCirrusShareLogged)
        {
            Log(Debug::Info) << "Cirrus: the share reached 0 (the layer is not drawn)";
            mCirrusShareLogged = false;
        }
        else if (mCirrusShare > 0.f)
            mCirrusShareLogged = true;
        // Nothing to draw at a share of 0: the node leaves the traversal (the alpha falls to 0 with the share, so
        // there is no pop).
        mCirrus.setEnabled(mCirrusShare > 0.f);
    }

    // Task 0389: the aurora's share the weather and the hour allow: dark nights only (the sun's true height from the
    // atmosphere), none in storms or thick fog, a strength of the night's own by date. The night's strength and phase
    // seed are taken only while the share is 0, so the pattern never jumps while it is on.
    void Sky::applyAurora(const WeatherResult& weather)
    {
        if (mAuroraShare <= 0.f || !mAuroraNightSet)
        {
            mAuroraNightStrength = Render::Aurora::nightStrength(mDay, mMonth);
            mAuroraSeed = Render::Aurora::phaseSeed(mDay, mMonth);
            mAuroraNightSet = true;
        }
        mAuroraShareTarget = Render::Aurora::shareTarget(weather.mSunElevation, weather.mIsStorm, weather.mFogDepth,
            mAuroraNightStrength, weather.mAuroraDriven, weather.mAuroraAllowed);
        // Task 0417: Morrowind's night ends where its colour tables start the sunrise (the star fade), but the sun
        // height the share is worked out from is the tables' own mid-window height (about -14 degrees at 6:00), so the
        // curtains hung in the dawn sky. The stars' visibility is the vanilla "it is dark" measure: the aurora goes
        // with it. A pack's weather data (driven) says by itself which weathers have one: left alone.
        if (!weather.mAuroraDriven)
            mAuroraShareTarget *= std::clamp(weather.mNightFade, 0.f, 1.f);
        // The first weather of a session starts at 0 and fades in (25 s at most): nothing pops on a load.
    }

    // The share eases at a bounded rate; the time sums in simulation time (never a clock) in a double and is wrapped by
    // the period that every speed of the pattern divides, so the pattern is exactly periodic.
    void Sky::updateAurora(float duration)
    {
        mAuroraShare = Render::Aurora::easedShare(mAuroraShare, mAuroraShareTarget, duration);
        mAuroraSeconds
            = std::fmod(mAuroraSeconds + std::max(duration, 0.f), static_cast<double>(Render::Aurora::periodSeconds));
        mAurora->setFrame(mAuroraShare, Render::Aurora::wrapSeconds(mAuroraSeconds), mAuroraSeed);
        mAurora.setEnabled(mAuroraShare > 0.f);
    }

    // Task 0094 stage W5: the rainbow's share the weather and the hour allow. Wet ground, little or no rain falling,
    // the drawn sun between the horizon and 42 degrees and not hidden by cloud, no wind storm and not night.
    void Sky::applyRainbow(const WeatherResult& weather)
    {
        mRainbowStorm = weather.mIsStorm;
        mRainbowSunVisibility = weather.mNight
            ? 0.f
            : std::clamp(weather.mSunDiscColor.a, 0.f, 1.f) * (1.f - std::clamp(weather.mNightFade, 0.f, 1.f));
    }

    void Sky::updateRainbow(float duration)
    {
        const float sunElevation = std::asin(std::clamp(mSunDirection.z, -1.f, 1.f));
        const float rain = mPrecipKind == Render::WeatherState::Precipitation::Rain ? mPrecipIntensity : 0.f;
        mRainbowShareTarget
            = Render::Rainbow::shareTarget(mRainWetness, rain, sunElevation, mRainbowSunVisibility, mRainbowStorm);
        // Test aid (docs/debug-environment-variables.md): OPENEDEN_RAINBOW_FORCE shows the bow whatever the weather,
        // for frames and cost runs; the sun must still be above the horizon.
        static const bool forced = std::getenv("OPENEDEN_RAINBOW_FORCE") != nullptr;
        if (forced)
            mRainbowShareTarget = Render::Rainbow::sunFactor(sunElevation);
        if (std::abs(mRainbowShareTarget - mRainbowShareLogged) > 0.05f)
        {
            Log(Debug::Info) << "Rainbow: share target " << mRainbowShareTarget << " (wetness " << mRainWetness
                             << ", rain " << rain << ", sun elevation "
                             << sunElevation * Render::Rainbow::degreesPerRadian << " degrees, sun visibility "
                             << mRainbowSunVisibility << ", storm " << mRainbowStorm << ")";
            mRainbowShareLogged = mRainbowShareTarget;
        }
        mRainbowShare = Render::Rainbow::easedShare(mRainbowShare, mRainbowShareTarget, duration);
        mRainbow->setFrame(mRainbowShare, mSunDirection);
        mRainbow.setEnabled(mRainbowShare > 0.f);
    }

    Sky::CloudShadowInput Sky::getCloudShadow() const
    {
        CloudShadowInput input;
        if (!mCloudShadowsOn || mCloudGrid[0] == nullptr)
            return input;
        input.valid = true;
        input.grid[0] = mCloudGrid[0]->data();
        input.grid[1] = mCloudGrid[1] != nullptr && mCloudBlendFactor > 0.f ? mCloudGrid[1]->data() : nullptr;
        input.scroll = mCloudAnimationTimer;
        input.blend = input.grid[1] != nullptr ? mCloudBlendFactor : 0.f;
        input.share = mCloudShare;
        input.rotation[0] = mCloudRotation[0];
        input.rotation[1] = mCloudRotation[1];
        return input;
    }

    vsg::ref_ptr<vsg::Descriptor> Sky::getOrCreateCloudTexture(const std::string& file)
    {
        auto found = mCloudTextures.find(file);
        if (found == mCloudTextures.end())
        {
            auto data = vsgUtil::readImage(file, mTextureOptions);
            auto sampler = vsg::Sampler::create();
            share(sampler, mTextureOptions);
            auto descriptor = vsg::DescriptorImage::create(sampler, data);
            if (Render::Cirrus::needsCloudGrids(mCloudShadowsOn, mVolumeCloudsOn, mCirrusOn))
            {
                const auto grid = mCloudGrids.emplace(file, buildCloudGrid(file, *data)).first;
                // The mean thickness gives the volumetric clouds' coverage (see applyVolumeClouds).
                float sum = 0.f;
                for (float v : grid->second)
                    sum += v;
                mCloudMeanThickness[file] = grid->second.empty() ? 0.f : sum / static_cast<float>(grid->second.size());
            }
            found = mCloudTextures.emplace(file, descriptor).first;
        }
        return found->second;
    }
}
