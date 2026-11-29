#include "rain.hpp"

#include <algorithm>
#include <cmath>

#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexDraw.h>
#include <vsg/state/ArrayState.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/DescriptorImage.h>

#include <components/debug/debuglog.hpp>
#include <components/pipeline/builder.hpp>
#include <components/pipeline/graphics.hpp>
#include <components/pipeline/sets.hpp>
#include <components/render/precipitationmath.hpp>
#include <components/vsgutil/compilecontext.hpp>
#include <components/vsgutil/readimage.hpp>
#include <components/vsgutil/share.hpp>

#include <vsg/utils/SharedObjects.h>

namespace MWRender
{
    namespace
    {
        // OpenMW's rain (SkyManager::createRain, cf3dbd3aa7).
        constexpr float sDropLifetime = 1.f;
        constexpr float sMinDropSize = 5.f;
        constexpr float sMaxDropSize = 15.f;
        constexpr float sDropWidthFactor = 0.1f; // the particle alignment's X vector
        constexpr float sEmitRateFactor = 20.f; // per second: maxRaindrops / entranceSpeed * 20
        constexpr float sWindAngleDivisor = 50.f; // angle = -atan(windSpeed / 50)
        constexpr float sMaxEmitStep = 0.2f; // RainCounter caps the emission time step, as the engine's frame loop
        constexpr const char* sRaindropTexture = "textures/tx_raindrop_01.dds";
        constexpr std::size_t sVerticesPerDrop = 6;
        // Task 0094 stage W1: a splash's brightness against the rain's, the ray casts a frame that fill the ground
        // grid, and how far below the rain box a ray looks (units). Chosen by eye.
        constexpr float sSplashAlpha = 0.7f;
        constexpr int sProbesPerFrame = 8;
        constexpr float sProbeBelow = 64.f;
        // WeatherAlphaOperator scaled rain, not snow, by this ("Rain_Threshold?" in OpenMW's sky.cpp).
        constexpr float sRainAlphaFactor = 0.6f;
        // NifOsg::ParticleSystem gave every particle this normal; the material took ambient and diffuse from the
        // vertex colour, so rain is dimmed by the ambient light and the sun.
        constexpr float sParticleNormal = 0.3f;
        // The default shader's colour mode with the vertex colour as ambient and diffuse.
        constexpr uint32_t sAmbientAndDiffuseColorMode = 2;

        float wrap(float value, float range)
        {
            // OpenMW's WrapAroundOperator: keep value within [-range / 2, range / 2].
            if (!(range > 0.f))
                return 0.f; // an empty box keeps every drop at the camera, rather than NaN from fmod
            const float half = range / 2.f;
            if (value < -half)
                return half + std::fmod(value - half, range);
            if (value > half)
                return std::fmod(value + half, range) - half;
            return value;
        }

        float sizeAtAge(float age)
        {
            // osgParticle interpolates the template's size range linearly over the particle's life.
            return sMinDropSize + (sMaxDropSize - sMinDropSize) * std::clamp(age / sDropLifetime, 0.f, 1.f);
        }
    }

    Rain::Rain(const Pipeline::Builder& builder, vsg::ref_ptr<vsgUtil::CompileContext> compile,
        vsg::ref_ptr<const vsg::Options> textureOptions)
        : mBuilder(builder)
        , mCompile(std::move(compile))
        , mTextureOptions(std::move(textureOptions))
        , mRoot(vsg::Group::create())
    {
    }

    Rain::~Rain() = default;

    void Rain::create()
    {
        const std::size_t capacity = std::min(Render::Rain::capacityFor(mLook, kVanillaDrops), kMaxDrops);
        const std::size_t splashCapacity = mLook.splashes ? Render::Rain::splashCapacity(mLook.quality) : 0;
        const std::size_t vertexCount = capacity * sVerticesPerDrop;
        mSimulation = std::make_unique<RainSimulation>(capacity, 1u, splashCapacity);
        mVertices = vsg::vec3Array::create(vertexCount);
        mColors = vsg::vec4Array::create(vertexCount);
        mUvs = vsg::vec2Array::create(vertexCount);
        auto normals
            = vsg::vec3Array::create(vertexCount, vsg::vec3(sParticleNormal, sParticleNormal, sParticleNormal));
        mVertices->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
        mColors->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
        // Corners of the two triangles of each drop: (0,0) (1,0) (1,1) and (0,0) (1,1) (0,1).
        const vsg::vec2 corners[sVerticesPerDrop] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        for (std::size_t i = 0; i < vertexCount; ++i)
            (*mUvs)[i] = vsg::vec2(corners[i % sVerticesPerDrop].x, 1.f - corners[i % sVerticesPerDrop].y);

        Pipeline::Options options;
        options.shader.addMode(Pipeline::Mode::VERTEX);
        options.shader.addMode(Pipeline::Mode::NORMAL);
        options.shader.addMode(Pipeline::Mode::COLOR);
        options.shader.addMode(Pipeline::Mode::TEXCOORD);
        options.shader.addMode(Pipeline::Mode::DIFFUSE_MAP);
        options.numUvSets = 1;
        options.colorMode = sAmbientAndDiffuseColorMode;
        options.cullMode = VK_CULL_MODE_NONE;
        options.blend = true;
        if (mOcclusionMap)
            options.shader.addMode(Pipeline::Mode::PARTICLE_OCCLUSION);
        if (mLit)
            options.shader.addMode(Pipeline::Mode::PRECIPITATION_LIT);
        options.depthWrite = false;
        auto pipeline = mBuilder.graphics->getOrCreate(options);

        auto image = vsgUtil::readOptionalImage(sRaindropTexture, mTextureOptions);
        if (!image)
        {
            // Content without the raindrop texture gets no rain, rather than an exception mid-game.
            Log(Debug::Warning) << "Rain disabled: " << sRaindropTexture << " not found";
            mUnavailable = true;
            return;
        }
        auto sampler = mBuilder.createSampler();
        sampler->addressModeU = sampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vsgUtil::share_if(mTextureOptions->sharedObjects, sampler);
        auto texture = vsg::DescriptorImage::create(sampler, image);
        auto textures = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline->layout,
            Pipeline::TEXTURE_SET,
            mOcclusionMap ? vsg::Descriptors{ texture, mOcclusionMap } : vsg::Descriptors{ texture });

        mDraw = vsg::VertexDraw::create();
        mDraw->assignArrays({ mVertices, normals, mColors, mUvs });
        mDraw->vertexCount = 0;
        mDraw->instanceCount = 1;

        auto stateGroup = vsg::StateGroup::create();
        stateGroup->stateCommands = { pipeline, textures };
        // Rain takes no part in intersection tests.
        stateGroup->prototypeArrayState = vsg::NullArrayState::create();
        stateGroup->addChild(mDraw);
        mContents = stateGroup;
        mCompile->compile(mContents);

        if (splashCapacity > 0)
        {
            // Task 0094 stage W1: the splash ring is generated, not read from the game's files (toddhow's answer 8).
            constexpr int side = 64;
            auto splashImage
                = vsg::ubvec4Array2D::create(side, side, vsg::Data::Properties{ VK_FORMAT_R8G8B8A8_UNORM });
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x)
                {
                    const float a = Render::Rain::splashTexel((x + 0.5f) / side, (y + 0.5f) / side);
                    splashImage->set(x, y, vsg::ubvec4(255, 255, 255, static_cast<std::uint8_t>(a * 255.f + 0.5f)));
                }
            auto splashTexture = vsg::DescriptorImage::create(sampler, splashImage);
            auto splashTextures = vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS,
                pipeline->pipeline->layout, Pipeline::TEXTURE_SET,
                mOcclusionMap ? vsg::Descriptors{ splashTexture, mOcclusionMap } : vsg::Descriptors{ splashTexture });
            const std::size_t splashVertices = splashCapacity * sVerticesPerDrop;
            mSplashVertices = vsg::vec3Array::create(splashVertices);
            mSplashColors = vsg::vec4Array::create(splashVertices);
            auto splashUvs = vsg::vec2Array::create(splashVertices);
            auto splashNormals = vsg::vec3Array::create(splashVertices, vsg::vec3(0.f, 0.f, 1.f));
            mSplashVertices->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
            mSplashColors->properties.dataVariance = vsg::DataVariance::DYNAMIC_DATA;
            for (std::size_t i = 0; i < splashVertices; ++i)
                (*splashUvs)[i] = vsg::vec2(corners[i % sVerticesPerDrop].x, corners[i % sVerticesPerDrop].y);
            mSplashDraw = vsg::VertexDraw::create();
            mSplashDraw->assignArrays({ mSplashVertices, splashNormals, mSplashColors, splashUvs });
            mSplashDraw->vertexCount = 0;
            mSplashDraw->instanceCount = 1;
            auto splashGroup = vsg::StateGroup::create();
            splashGroup->stateCommands = { pipeline, splashTextures };
            splashGroup->prototypeArrayState = vsg::NullArrayState::create();
            splashGroup->addChild(mSplashDraw);
            mSplashContents = splashGroup;
            mCompile->compile(mSplashContents);
        }
    }

    RainSimulation::RainSimulation(std::size_t capacity, unsigned seed, std::size_t splashCapacity)
        : mDrops(capacity)
        , mSplashes(splashCapacity)
        , mRandom(seed)
    {
    }

    void RainSimulation::addSplash(const vsg::vec3& position)
    {
        if (mSplashes.empty())
            return;
        if (mSplashCount == mSplashes.size())
        {
            // The table is kept in age order, so the oldest is the first: drop it.
            std::copy(mSplashes.begin() + 1, mSplashes.end(), mSplashes.begin());
            --mSplashCount;
            ++mSplashesReplaced;
        }
        mSplashes[mSplashCount++] = Splash{ position, 0.f };
    }

    void RainSimulation::clear()
    {
        mCount = 0;
        mSplashCount = 0;
        mEmitCarry = 0.f;
    }

    void RainSimulation::step(float dt, const vsg::vec3& cameraMove, const RainParameters& parameters)
    {
        step(dt, cameraMove, parameters, StepContext());
    }

    void RainSimulation::step(
        float dt, const vsg::vec3& cameraMove, const RainParameters& parameters, const StepContext& context)
    {
        const vsg::vec3 range(
            parameters.diameter, parameters.diameter, (parameters.minHeight + parameters.maxHeight) / 2.f);
        const Render::Rain::Look& look = context.look;
        vsg::vec3 velocity;
        if (look.windDirection)
        {
            const Render::Rain::Velocity v = Render::Rain::velocity(parameters.speed, parameters.windSpeed,
                Render::Rain::horizontalDirection(context.windDirX, context.windDirY));
            velocity = vsg::vec3(v.x, v.y, v.z);
        }
        else
        {
            const float angle = -std::atan(parameters.windSpeed / sWindAngleDivisor);
            velocity = vsg::vec3(0.f, parameters.speed * std::sin(angle), -parameters.speed / std::cos(angle));
        }
        const bool splashing = look.splashes && context.ground != nullptr && !mSplashes.empty();

        // Splashes age, stay in place in the world and go when their time is up.
        {
            std::size_t kept = 0;
            for (std::size_t i = 0; i < mSplashCount; ++i)
            {
                Splash splash = mSplashes[i];
                splash.age += dt;
                if (splash.age >= Render::Rain::splashLifetime)
                    continue;
                splash.position -= cameraMove;
                mSplashes[kept++] = splash;
            }
            mSplashCount = kept;
        }

        // Age, move and wrap the living drops, keeping them in place in the world as the camera moves.
        std::size_t alive = 0;
        for (std::size_t i = 0; i < mCount; ++i)
        {
            Drop drop = mDrops[i];
            drop.age += dt;
            if (drop.age >= sDropLifetime)
                continue;
            const float previousZ = context.cameraPosition.z - cameraMove.z + drop.position.z;
            drop.position += velocity * dt - cameraMove;
            const bool wrappedZ = std::abs(drop.position.z) > range.z / 2.f;
            drop.position.x = wrap(drop.position.x, range.x);
            drop.position.y = wrap(drop.position.y, range.y);
            drop.position.z = wrap(drop.position.z, range.z);
            if (splashing && drop.splash && !wrappedZ)
            {
                const int ix = Render::Rain::GroundGrid::cellOf(context.cameraPosition.x + drop.position.x);
                const int iy = Render::Rain::GroundGrid::cellOf(context.cameraPosition.y + drop.position.y);
                float ground = 0.f;
                if (context.ground->lookup(ix, iy, context.frame, ground) == Render::Rain::GroundGrid::State::Known
                    && Render::Rain::crossedGround(previousZ, context.cameraPosition.z + drop.position.z, ground))
                {
                    addSplash(vsg::vec3(drop.position.x, drop.position.y,
                        ground + Render::Rain::splashHeightOffset - context.cameraPosition.z));
                    drop.splash = false; // one splash a drop
                }
            }
            drop.size = sizeAtAge(drop.age);
            mDrops[alive++] = drop;
        }
        mCount = alive;

        // Emit new drops at random places in the box around the camera.
        if (parameters.entranceSpeed > 0.f)
            mEmitCarry += std::min(dt, sMaxEmitStep) * parameters.maxRaindrops / parameters.entranceSpeed
                * sEmitRateFactor * Render::Rain::emissionMultiplier(look);
        const float splashShare = Render::Rain::splashFraction(context.intensity, look.quality);
        std::uniform_real_distribution<float> unit(-0.5f, 0.5f);
        while (mEmitCarry >= 1.f)
        {
            mEmitCarry -= 1.f;
            if (mCount == mDrops.size())
            {
                ++mDropped;
                continue;
            }
            Drop& drop = mDrops[mCount++];
            drop.position = vsg::vec3(unit(mRandom) * range.x, unit(mRandom) * range.y, unit(mRandom) * range.z);
            drop.age = 0.f;
            drop.size = sizeAtAge(0.f);
            drop.serial = mSerial++;
            drop.layer = Render::Rain::layerOf(drop.serial, look.layers);
            drop.splash = look.splashes && Render::Rain::splashSelected(drop.serial, splashShare);
        }
    }

    void Rain::draw(const vsg::vec3& cameraPosition, const Parameters& parameters)
    {
        const float angle = -std::atan(parameters.windSpeed / sWindAngleDivisor);
        // The particle's angle turns it about X by -angle, as RainShooter set it.
        const vsg::vec3 up(0.f, std::sin(angle), std::cos(angle));
        // Task 0094 stage W1: strength scales the brightness a little (exactly 1 at the default).
        const float baseAlpha
            = std::clamp(parameters.alpha, 0.f, 1.f) * sRainAlphaFactor * Render::Rain::alphaMultiplier(mLook);
        const vsg::vec2 corners[sVerticesPerDrop] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        const float stretch = mLit ? Render::Precipitation::streakStretch(parameters.speed) : 1.f;
        const RainSimulation& drops = *mSimulation;
        // The true wind: the streak lies along the line the drop falls (the vanilla lean is that line mirrored).
        const Render::Rain::Velocity axis
            = Render::Rain::streakAxis(parameters.windSpeed, Render::Rain::horizontalDirection(mWindDirX, mWindDirY));
        const vsg::vec3 windUp = mLook.windDirection ? vsg::vec3(axis.x, axis.y, axis.z) : up;
        for (std::size_t i = 0; i < drops.size(); ++i)
        {
            const RainSimulation::Drop& drop = drops[i];
            const vsg::vec3 centre = cameraPosition + drop.position;
            const Render::Rain::LayerLook layer
                = mLook.layers ? Render::Rain::layerLook(drop.layer) : Render::Rain::LayerLook();
            const float length = drop.size * layer.sizeScale;
            // osgParticle puts a FIXED particle's corners at centre +- alignX * size +- alignY * size, so the quad is
            // twice the size across (ParticleSystem::drawImplementation, OSG 3.6.5).
            vsg::vec3 across(sDropWidthFactor * drop.size * layer.widthScale, 0.f, 0.f);
            if (mLook.windDirection)
            {
                // Turn the quad to face the camera about its own axis, or a streak seen along X is edge on.
                const vsg::vec3 side = vsg::cross(windUp, drop.position);
                const float sideLength = vsg::length(side);
                if (sideLength > 1e-3f)
                    across = side * (sDropWidthFactor * drop.size * layer.widthScale / sideLength);
            }
            // Task 0040: lit rain is drawn longer the faster it falls, so that fast rain reads as streaks.
            const vsg::vec3 along = windUp * (length * stretch);
            const vsg::vec4 color(1.f, 1.f, 1.f, baseAlpha * layer.alphaScale);
            for (std::size_t v = 0; v < sVerticesPerDrop; ++v)
            {
                const vsg::vec2& corner = corners[v];
                (*mVertices)[i * sVerticesPerDrop + v]
                    = centre + across * (corner.x * 2.f - 1.f) + along * (corner.y * 2.f - 1.f);
                (*mColors)[i * sVerticesPerDrop + v] = color;
            }
        }
        mDraw->vertexCount = static_cast<uint32_t>(drops.size() * sVerticesPerDrop);
        mVertices->dirty();
        mColors->dirty();
    }

    void Rain::drawSplashes(const vsg::vec3& cameraPosition, const Parameters& parameters)
    {
        const vsg::vec2 corners[sVerticesPerDrop] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        const float baseAlpha = std::clamp(parameters.alpha, 0.f, 1.f) * sSplashAlpha;
        const RainSimulation& sim = *mSimulation;
        const std::size_t count = sim.splashCount();
        for (std::size_t i = 0; i < count; ++i)
        {
            const RainSimulation::Splash& splash = sim.splash(i);
            const float t = splash.age / Render::Rain::splashLifetime;
            const float size = Render::Rain::splashSize(t);
            const vsg::vec3 centre = cameraPosition + splash.position;
            const vsg::vec4 color(1.f, 1.f, 1.f, baseAlpha * Render::Rain::splashAlpha(t));
            for (std::size_t v = 0; v < sVerticesPerDrop; ++v)
            {
                const vsg::vec2& corner = corners[v];
                (*mSplashVertices)[i * sVerticesPerDrop + v]
                    = centre + vsg::vec3((corner.x * 2.f - 1.f) * size, (corner.y * 2.f - 1.f) * size, 0.f);
                (*mSplashColors)[i * sVerticesPerDrop + v] = color;
            }
        }
        mSplashDraw->vertexCount = static_cast<uint32_t>(count * sVerticesPerDrop);
        mSplashVertices->dirty();
        mSplashColors->dirty();
    }

    void Rain::probeGround(const vsg::vec3& cameraPosition, const Parameters& parameters)
    {
        // A few rays a frame fill the ground grid (no ray per drop): the cells round the camera that are unknown.
        const float halfZ = (parameters.minHeight + parameters.maxHeight) / 4.f;
        const int radius = std::clamp(
            static_cast<int>(std::ceil(parameters.diameter / 2.f / Render::Rain::GroundGrid::cellSize)), 1, 7);
        const int cx = Render::Rain::GroundGrid::cellOf(cameraPosition.x);
        const int cy = Render::Rain::GroundGrid::cellOf(cameraPosition.y);
        for (int n = 0; n < sProbesPerFrame; ++n)
        {
            int ix = 0;
            int iy = 0;
            if (!mGround.nextUnknown(cx, cy, radius, mFrame, mProbeCursor, ix, iy))
                break;
            const float x = Render::Rain::GroundGrid::centreOf(ix);
            const float y = Render::Rain::GroundGrid::centreOf(iy);
            float hit = 0.f;
            const bool found = mProbe(vsg::vec3(x, y, cameraPosition.z + halfZ),
                vsg::vec3(x, y, cameraPosition.z - halfZ - sProbeBelow), hit);
            mGround.store(ix, iy, mFrame, found, hit);
        }
    }

    void Rain::update(float dt, const vsg::vec3& cameraPosition, const Parameters& parameters, bool visible)
    {
        const vsg::vec3 cameraMove = mHasLastCameraPosition ? cameraPosition - mLastCameraPosition : vsg::vec3();
        mLastCameraPosition = cameraPosition;
        mHasLastCameraPosition = true;

        if (!parameters.enabled)
        {
            if (mSimulation)
                mSimulation->clear();
            mRoot->children.clear();
            return;
        }
        if (!mContents && !mUnavailable)
            create();
        if (!mContents)
            return;
        if (!visible)
        {
            // Frozen while hidden, as OpenMW's underwater switch froze the particle system.
            mRoot->children.clear();
            return;
        }
        if (mRoot->children.empty())
        {
            mRoot->children = { mContents };
            if (mSplashContents)
                mRoot->children.push_back(mSplashContents);
        }

        ++mFrame;
        RainSimulation::StepContext context;
        context.cameraPosition = cameraPosition;
        context.look = mLook;
        context.windDirX = mWindDirX;
        context.windDirY = mWindDirY;
        context.intensity = mIntensity;
        context.frame = mFrame;
        if (mLook.splashes && mProbe && mSplashContents)
        {
            probeGround(cameraPosition, parameters);
            context.ground = &mGround;
        }
        mSimulation->step(dt, cameraMove, parameters, context);
        if (mSimulation->dropped() > 0 && !mReportedOverflow)
        {
            Log(Debug::Warning) << "Rain: more than " << kMaxDrops << " drops alive at once; extra drops are not drawn";
            mReportedOverflow = true;
        }
        draw(cameraPosition, parameters);
        if (mSplashContents)
            drawSplashes(cameraPosition, parameters);
    }
}
