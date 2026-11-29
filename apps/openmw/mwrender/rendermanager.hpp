#ifndef VSGOPENMW_MWRENDER_RENDERMANAGER_H
#define VSGOPENMW_MWRENDER_RENDERMANAGER_H

#include <components/lod/fartier.hpp>
#include <components/lod/viewlimits.hpp>
#include <components/render/renderoverlay.hpp>
#include <components/render/renderscale.hpp>

#include "distantobjectcells.hpp"
#include "lightningribbon.hpp"
#include "rain.hpp"
#include "renderinginterface.hpp"
#include "rendermode.hpp"
#include "skyrimeffectscroll.hpp"
#include "skyrimtreesway.hpp"
#include "waterripples.hpp"

#include <array>
#include <atomic>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <tuple>

#include <chrono>

#include <vsg/maths/box.h>
#include <vsg/nodes/Group.h>

#include <components/esm/refid.hpp>
#include <components/esm3/cellref.hpp>
#include <components/misc/vsgmath.hpp>
#include <components/render/aotemporal.hpp>
#include <components/render/autoexposure.hpp>
#include <components/render/capsuleshadow.hpp>
#include <components/render/cloudgpu.hpp>
#include <components/render/cloudvolumemath.hpp>
#include <components/render/contactshadow.hpp>
#include <components/render/covermath.hpp>
#include <components/render/dof.hpp>
#include <components/render/dynamiccubemap.hpp>
#include <components/render/grassbend.hpp>
#include <components/render/imagespacemath.hpp>
#include <components/render/lens.hpp>
#include <components/render/lightmodel.hpp>
#include <components/render/lightningbolt.hpp>
#include <components/render/motionblur.hpp>
#include <components/render/physicalatmosphere.hpp>
#include <components/render/physicalsun.hpp>
#include <components/render/probes.hpp>
#include <components/render/raindrops.hpp>
#include <components/render/reflectionprobes.hpp>
#include <components/render/renderscaleresolve.hpp>
#include <components/render/scenecensus.hpp>
#include <components/render/skyvisibility.hpp>
#include <components/render/ssr.hpp>
#include <components/render/stormcloudmath.hpp>
#include <components/render/stormextras.hpp>
#include <components/render/taa.hpp>
#include <components/render/tonemap.hpp>
#include <components/render/vramscaler.hpp>
#include <components/render/waterlook.hpp>
#include <components/render/weatherlook.hpp>
#include <components/render/weatherstate.hpp>
#include <components/settings/settings.hpp>

#include <components/neutralterrain/window.hpp>

namespace MWWorld
{
    class Ptr;
    class ConstPtr;
    class CellStore;
    class Cell;
    class ESMStore;
    class GroundcoverStore;
}
namespace NeutralTerrain
{
    class CellCache;
    class Storage;
}
namespace openeden::sdk::game
{
    class WorldCellSource;
}
namespace Resource
{
    class ResourceSystem;
}
namespace openeden::extension
{
    class DebugDrawFrame;
}

namespace Render
{
    class Bloom;
    class Velocity;
    class AmbientOcclusion;
    class DebugGeometry;
    class Engine;
    class FrameCapture;
    class GpuTimer;
    class HdrTarget;
    class SimpleWater;
    class Tonemap;
}
namespace vsg
{
    class Camera;
    class Context;
    class LookAt;
    class Perspective;
    class View;
    class RecordTraversal;
    class OperationThreads;
}
namespace vsgUtil
{
    class SuspendRenderPass;
    class DeferredBin;
    struct CompileOp;
    class CompileContext;
    class UpdateThreads;
}
namespace View
{
    class CollectLights;
    class LightGrid;
    class VolumeFog;
    class CloudVolume;
    struct Scene;
}
namespace ESM
{
    struct Cell;
}
namespace Terrain
{
    class Paging;
    class View;
    struct TerrainMapSettings;
}
namespace DetourNavigator
{
    struct Navigator;
    struct Settings;
}
namespace MWAnim
{
    class Object;
    struct Context;
}
namespace MWRender
{
    class LodTerrain;
    class PuddleMapRuntime;
    class LodClusters;
    class PrecipitationOccluder;
    class DistantObjects;
    class PostProcess;
    class Scene;
    class Reflect;
    class Effects;
    class WeatherEffects;
    class Groundcover;
    class NeutralGrass;
    class Projectiles;
    class FogManager;
    class Sky;
    class Player;
    class PlayerBody;
    class Pathgrid;
    class Camera;
    class Water;
    class TerrainStorage;
    class LandManager;
    class NavMesh;
    class ActorsPaths;
    class RecastMesh;
    class Shadow;
    class PointShadows;
    struct ScreenshotInterface;
    class Map;
    class WorldMap;
    class Preview;

    /*
     * Creates command graphs.
     */
    class RenderManager
    {
    public:
        RenderManager(Render::Engine& engine, vsg::ref_ptr<vsg::Node> guiRoot,
            Resource::ResourceSystem* resourceSystem /*, DetourNavigator::Navigator& navigator*/);
        ~RenderManager();

        void setStore(const MWWorld::ESMStore& store);

        /// Task 0125 (stage E2 of docs/research/0053): draws the land of a game pack's neutral world instead of
        /// Morrowind's. Builds the terrain cache and storage for `world` of `source` and points the terrain at them
        /// (the terrain, its view and its chunk cache are rebuilt: call it behind the loading screen, with the terrain
        /// preloader's views released). The same game and world again does nothing. False with `error` when the source
        /// has no terrain for the world; the terrain is then left as it was. Main thread.
        bool useNeutralTerrain(openeden::sdk::game::WorldCellSource& source, std::uint64_t world, std::string& error);
        /// Whether the terrain draws a neutral world, and which one (game id, world id).
        bool neutralTerrainActive() const { return mNeutralStorage != nullptr; }
        const std::string& neutralTerrainGame() const { return mNeutralGame; }
        std::uint64_t neutralTerrainWorld() const { return mNeutralWorld; }
        /// The land of one cell of the active neutral world (own or a parent's); null with none, or when no neutral
        /// world is active. The cell must have been in the window ensureNeutralTerrain filled.
        std::shared_ptr<const openeden::sdk::game::TerrainCell> neutralTerrainCell(
            std::int32_t x, std::int32_t y) const;
        /// Loads the cells Terrain::Paging will read for a camera at `eye` into the cache (main thread). A window the
        /// last call already filled costs a comparison.
        void ensureNeutralTerrain(const vsg::dvec3& eye);
        /// Task 0133: the baked terrain tiles of the active neutral world, when its pack exists (main thread).
        void startNeutralLodTerrain(openeden::sdk::game::WorldCellSource& source);
        /// Task 0133 stage 2: the far object clusters of a neutral world, from its own pack (see
        /// startNeutralLodTerrain).
        void startNeutralLodClusters(openeden::sdk::game::WorldCellSource& source);
        void startNeutralGrass(openeden::sdk::game::WorldCellSource& source, std::uint64_t world);
        /// The height and bounds the physics heightfield of a neutral cell needs; the world's cell size and vertices.
        float neutralTerrainCellSize() const;
        /// Task 0055: where the baked terrain tiles are (used only with `[WorldLod] enabled`). Call before setStore.
        void setLodTerrainPack(std::filesystem::path path) { mLodTerrainPack = std::move(path); }
        /// Task 0133: <user data>/openeden/lod, the folder a game pack's neutral world keeps its packs in
        /// (Lod::terrainPackPath, keyed by game and world). Used only with `[WorldLod] enabled`.
        void setLodRoot(std::filesystem::path path) { mLodRoot = std::move(path); }
        // Task 0095: where the baked puddle map is (used with `wetness puddle map`).
        void setPuddlePack(std::filesystem::path path) { mPuddlePack = std::move(path); }
        void setLodClusterPack(std::filesystem::path path) { mLodClusterPack = std::move(path); }

        RenderingInterface& getObjects();

        Resource::ResourceSystem* getResourceSystem();
        const MWAnim::Context& getAnimContext();
        double getReferenceTime() const { return 0.0; }
        Terrain::Paging* getTerrain() { return mTerrain.get(); }
        vsg::ref_ptr<vsg::OperationThreads> getOperationThreads();
        vsg::ref_ptr<vsgUtil::UpdateThreads> getUpdateThreads();
        Map* getMap() { return mMap.get(); }
        WorldMap* getWorldMap() { return mWorldMap.get(); }
        /// Debug lines drawn by the renderer (the Jolt debug draw, task 0011).
        Render::DebugGeometry& getDebugGeometry() { return *mDebugGeometry; }
        /// The navigator whose navmesh the navmesh debug draw shows; set by the world, which owns it, and cleared
        /// (nullptr) when the world is destroyed.
        void setNavigator(const DetourNavigator::Navigator* navigator) { mNavigator = navigator; }
        /// World's groundcover; null when the World goes. Groundcover is drawn only with `[Groundcover] enabled`.
        /// Task 0094 stage W1: the ray cast the rain's splashes find the ground with (main thread only).
        void setRainGroundProbe(Rain::GroundProbe probe);
        void setGroundcoverStore(const MWWorld::GroundcoverStore* store);
        /// Called by the World's destructor, while the store it owns still exists: ends the world LOD terrain, whose
        /// staleness check runs on a worker thread that reads that store (task 0060 review fixes: a bake mode quits
        /// within a second of the start and the check was still running when the store went).
        void releaseWorldLod();
        void setNavMeshMode(Settings::NavMeshRenderMode value);

        /// Task 0402: the rendering settings overlay's model (null: none). The renderer feeds it the frame times and
        /// applies the strengths it changed while the game runs (applyOverlayLive). Call right after construction.
        void setRenderOverlay(std::shared_ptr<Render::Overlay::Model> model);
        Preview* getPreview() { return mPreview.get(); }
        LandManager* getLandManager() const;
        ScreenshotInterface& getScreenshotInterface() { return *mScreenshotInterface; }

        void setNightEyeFactor(float factor);
        void setAmbientColour(const vsg::vec4& colour);
        /// Task 0037: the rain wetness (0 dry to 1 soaked) the weather manager worked out; 0 indoors. Ignored unless
        /// [Rendering] wetness took effect at start. Main thread.
        void setWetness(float wetness);

        /// Task 0094 stage W0: the weather state contract (components/render/weatherstate.hpp), once a frame by the
        /// weather manager in an exterior. Nothing reads it yet (no visible effect). Main thread.
        void setWeatherState(const Render::WeatherState::State& state);
        const Render::WeatherState::State& weatherState() const { return mWeatherState; }
        /// Task 0094 stage W6: the weather settings after the preset's tier rules (read once at start).
        const Render::WeatherLook::Effective& weatherLook() const { return mWeatherLook; }

        /// Task 0039: the snow or ash cover the weather manager worked out: the kind (0 none, 1 snow, 2 ash, as
        /// `Render::Cover::Kind`) and how much of it lies on the ground (0 to 1); 0 indoors. Ignored unless
        /// [Rendering] cover took effect at start. Main thread.
        void setCover(int kind, float amount);

        /// Task 0040: whether [Rendering] lightning took effect at start (needs hdr), its strength and the test aid
        /// age (-1: off).
        bool lightningEnabled() const { return mLightningEnabled; }
        float lightningStrength() const { return mLightningStrength; }
        float lightningDebugAge() const { return mLightningDebugAge; }
        /// Task 0040: the lightning flash's brightness this frame (0 to Render::Lightning::peakCap, added to the sun,
        /// ambient and fog colours by the weather manager) and the direction to the flash in world space. The sun's
        /// light is tilted towards the flash by its share of the light, for the shadows and the shading. 0 indoors.
        /// Ignored unless lightning took effect. Main thread.
        void setLightning(float intensity, const vsg::vec3& direction);
        /// Task 0094 stage W3: whether the strike's visible parts (cloud glow, bolt, the flash's light from the bolt's
        /// side) took effect at start. The weather manager starts a strike (`startLightningStrike`) only if so.
        bool lightningVisualsWanted() const { return mLightningEnabled && (mLightningCloudsOn || mLightningBoltsOn); }
        Render::LightningBolt::Detail lightningBoltDetail() const { return mLightningBoltDetail; }
        /// The cloud layer's base and top in metres as last used by the volumetric clouds (the vanilla layer until
        /// then).
        void cloudLayerMeters(float& baseMeters, float& topMeters) const
        {
            baseMeters = mCloudBaseMeters;
            topMeters = mCloudTopMeters;
        }
        std::uint32_t lightningStrikeSerial() const { return mStrikeActive ? mStrikeSerial : 0u; }
        unsigned lightningStrikeDistance() const { return mStrikeDistance; }
        /// A strike whose flash was shown: `place` in metres (x and y relative to `originUnits`, z absolute), the
        /// strike's serial and vanilla distance index. Builds the bolt (deterministic: seed, serial, place) and keeps
        /// it until the next strike. Main thread.
        void startLightningStrike(const Render::LightningBolt::Place& place, std::uint32_t serial, unsigned distance,
            const vsg::vec2& originUnits);
        /// Task 0127 stage W-S3: exposure, in stops, added to the tonemap's own (a game pack's image space brightness,
        /// applied by the weather manager only with [Game] neutral weather image space). 0 is no change. Clamped to
        /// +-2 stops. Needs hdr; otherwise ignored.
        void setImageSpaceStops(float stops);
        /// Task 0375 follow-up: the night lift of a game pack's exterior (`fullLiftStops` at night, `nightShare` 0 by
        /// day, 1/3 at dusk, 1 at night; both 0 anywhere else). With auto exposure on it caps the exposure's rise
        /// (Render::AutoExposure::nightCappedMax) and is not added; without it the caller adds the lift itself.
        void setNightExposure(float fullLiftStops, float nightShare);
        /// True when auto exposure runs and sets the tonemap's exposure (hdr, the setting, no technique of its own).
        [[nodiscard]] bool autoExposureActive() const { return mAutoExposure && mTonemap && !mTonemapSteppedAside; }
        /// Task 0127 stage W-S4: the rest of a game pack's image space (saturation, contrast, tint amount and colour),
        /// on the picture after the tonemap. `on` false (a weather without a grade) switches it off. Only has an effect
        /// when [Game] neutral weather image space put the grade into the tonemap's shader at start (and hdr is on).
        /// `nightShare` (task 0431, 0 by default): the weather's night share, which moves the tint scale toward
        /// [Game] neutral image space night tint scale.
        void setImageSpaceGrade(
            bool on, float saturation, float contrast, float tintAmount, const vsg::vec3& tint, float nightShare = 0.f);
        /// Task 0257: a game pack's effect on the picture (Night Eye), laid over the weather's image space with
        /// Render::ImageSpace::combine. An inactive modifier changes nothing. Needs hdr and the grade in the shader
        /// ([Game] neutral weather image space or [Game] neutral image space effects at start).
        void setImageSpaceModifier(const Render::ImageSpace::Modifier& modifier);
        /// Task 0399 (grass collision): the nearest actors, which the neutral grass's vertex stage bends away from.
        /// Called once a frame while `[Rendering] grass collision` is on, and once with `nullptr` when it goes off.
        /// Main thread, no allocation.
        void setGrassActors(const Render::GrassBend::Nearest* actors);
        void skySetDate(int day, int month);
        int skyGetMasserPhase() const;
        int skyGetSecundaPhase() const;
        void skySetMoonColour(bool red);

        void setSunDirection(const vsg::vec3& direction);
        /// The sun's height above the horizon in radians (negative at night), for the physical atmosphere.
        void setSunElevation(float radians)
        {
            mSunElevation = radians;
            mSunTableElevation = radians;
        }
        /// Task 0418: the height the colour tables are driven by (after setSunElevation, which sets both).
        void setSunTableElevation(float radians) { mSunTableElevation = radians; }
        void setSunColour(const vsg::vec4& diffuse, const vsg::vec4& specular);

        void configureAmbient(const MWWorld::Cell& cell);
        /// Task 0355 stage e: the interior's ambient cube (six 8 bit colours, +X -X +Y -Y +Z -Z), or none (null: the
        /// flat ambient). Brightened to the minimum ambient luminance as the flat ambient is. A no-op unless
        /// ambientCubeEnabled(). Call after configureAmbient.
        void setAmbientCube(const std::array<std::array<std::uint8_t, 3>, 6>* colours);
        /// True when `[Game] neutral world` and `[Game] neutral ambient cube` are on: the header buffer has room.
        bool ambientCubeEnabled() const { return mAmbientCubeEnabled; }
        /// Task 0355 stage k: the current weather's directional ambient (display colours) and the flat ambient colour
        /// it was made for; null for none (an interior, a weather without one, the setting off). An interior cube set
        /// by setAmbientCube wins over it. Main thread, once a frame.
        void setWeatherAmbientCube(const std::array<vsg::vec3, 6>* cube, const vsg::vec3& baseline);
        /// Task 0355 stage f: a game pack's interior has its own directional light: the direction toward the light
        /// (unit vector, view-independent world space) and a linear intensity multiplier of the light's colour. Call
        /// after configureAmbient. clearNeutralInteriorSun() puts the multiplier back to 1 (the direction is left to
        /// configureAmbient and the weather).
        void setNeutralInteriorSun(const vsg::vec3& towardLight, float intensity);
        /// Task 0361: the player's cell is a game pack's interior (the volumetric fog is scaled for it). Main thread.
        void setNeutralInterior(bool neutralInterior);
        /// Task 0375: a game pack weather's volumetric lighting for this frame (x intensity, y density share, z phase
        /// g, w phase share), or none (`has` false: indoors, Morrowind, the setting off). With it the volumetric fog
        /// runs in SHAFT mode. Main thread, once a frame.
        void setWeatherShafts(bool has, const vsg::vec4& volumetric);
        void clearNeutralInteriorSun();
        /// Task 0355 stage j: the lights fade out between these distances from the eye (0, 0: none), and the far clip
        /// is the cell's clip distance when it is nearer than the far plane (0: none).
        void setNeutralLightFade(float begin, float end);
        void setNeutralClipDistance(float clipDistance);
        // Task 0028: the cell's flat ambient colour in linear light, without night eye: what the light probe baker
        // assumes.
        vsg::vec3 getLinearAmbient() const;
        // Task 0028: the interior's baked light probes, if it has a file (and gi is on); disableProbes for any cell
        // without.
        void loadProbes(const MWWorld::Cell& cell);
        void disableProbes();
        // Stage d: the reflection probes of an interior (their own file), and no reflections.
        void loadReflections(const Render::Gi::CellId& id);
        void disableReflections();
        void updateProbeDebug();
        // Task 0036: the loaded exterior cells, from the scene (any thread; read in onFrame). The renderer reads each
        // cell's sky-visibility file when it is wanted and drops it when the cell is unloaded.
        /// `cellSize` is the cell's side in units and `world` the neutral world's key (task 0358): the sky-visibility
        /// field is made of 8192 unit cells whatever the game's own cells measure, and each world has its own files.
        /// The defaults are Morrowind's.
        void exteriorCellLoaded(int x, int y, int cellSize = 8192, const std::string& world = std::string());
        void exteriorCellUnloaded(int x, int y, int cellSize = 8192, const std::string& world = std::string());
        void configureFog(const MWWorld::Cell& cell);
        /// `otherColour` (task 0362 item 1; null for none) is the fog's second colour, at its far end when
        /// `otherIsEnd`, else where it starts (see FogManager::configure).
        void configureFog(float fogDepth, float underwaterFog, float dlFactor, float dlOffset, const vsg::vec4& colour,
            const vsg::vec3* otherColour = nullptr, bool otherIsEnd = false);

        void addCell(const MWWorld::CellStore* store);
        void removeCell(const MWWorld::CellStore* store);
        void changeCellGrid(const vsg::vec3& pos);
        /// Task 0060: an exterior cell's objects are queued to be built over several frames (pending) or all built.
        /// The distant objects and clusters keep covering the cell until then.
        void setCellObjectsPending(int x, int y, bool pending);
        /// The exterior cells the scene loads, which distant objects leave out.
        void setActiveGrid(int x, int y, int halfGrid);
        /// Task 0430: a neutral exterior square the live world made empty (the pack's world has no cell there, a
        /// parent lends its land): the far object clusters keep drawing it. Set when the square loads, cleared when it
        /// unloads.
        void setNeutralCellLiveEmpty(int x, int y, bool empty);
        /// For post-processing's sun position (OpenMW's RenderingManager::setNight).
        void setNight(bool night) { mPostProcessNight = night; }
        /// Post-processing, or null with `[Post Processing] enabled` off.
        PostProcess* getPostProcess() { return mPostProcess.get(); }
        void pruneCache();

        void updatePtr(const MWWorld::Ptr& old, const MWWorld::Ptr& updated);

        void rotateObject(const MWWorld::Ptr& ptr, const vsg::dquat& rot);
        void moveObject(const MWWorld::Ptr& ptr, const vsg::vec3& pos);
        void scaleObject(const MWWorld::Ptr& ptr, const vsg::vec3& scale);

        void removeObject(const MWWorld::Ptr& ptr);

        void setWaterEnabled(bool enabled);
        void setWaterHeight(float level);
        /// Task 0388: true when the height fog needs the terrain height under the player each frame.
        bool heightFogWanted() const { return mHeightFogWanted; }
        /// The terrain height under the player, or no ground (an interior or a cell with no terrain).
        void setHeightFogGround(bool valid, float height);
        /// Task 0129: a water surface bounded to one exterior grid square of a game pack's neutral world (the infinite
        /// plane is hidden while any exists).
        /// Task 0403: `look` is the water type's look for the depth look (none: the old colours).
        void setNeutralCellWater(int x, int y, float cellSize, float height,
            const std::optional<Render::WaterLook::Look>& look = std::nullopt);
        void removeNeutralCellWater(int x, int y);

        struct RayResult
        {
            bool mHit = false;
            vsg::vec3 mHitNormalWorld;
            vsg::vec3 mHitPointWorld;
            MWWorld::Ptr mHitObject;
            ESM::RefNum mHitRefnum = { 0, -1 };
            float mRatio = 0.f;
        };

        RayResult castRay(const vsg::vec3& origin, const vsg::vec3& dest, bool ignorePlayer, bool ignoreActors = false);

        /// Return the object under the mouse cursor / crosshair position, given by nX and nY normalized screen
        /// coordinates, where (0,0) is the top left corner.
        RayResult castCameraToViewportRay(
            float nX, float nY, float maxDistance, bool ignorePlayer, bool ignoreActors = false);

        /// Get the bounding box of the given object in screen coordinates as (minX, minY, maxX, maxY), with (0,0) being
        /// the top left corner.
        vsg::vec4 getScreenBounds(const vsg::dbox& worldbb);
        /// Normalized screen position of the top centre of the box, from the top left; (0.5, 0) if it is off screen.
        vsg::vec2 getScreenCoords(const vsg::dbox& bb);

        /// The sun light as OpenMW 0.51 reports it: the direction towards the sun, with w = 0.
        const vsg::vec4& getSunLightPosition() const { return mSunLightPosition; }

        bool toggleRenderMode(RenderMode mode);
        void setRenderModeActive(RenderMode mode, bool enabled);
        void setViewMode(ViewMode mode, bool enable);
        void setSkyEnabled(bool enable);
        /// Task 0401: the rays the dynamic cubemap shoots (the game's physics world), or null. Not owned; the world
        /// clears it before it goes. Main thread.
        void setReflectionRayWorld(const Render::Gi::RayWorld* world) { mDynRayWorld = world; }
        Sky* getSky();

        void spawnEffect(const std::string& model, std::string_view texture, const vsg::vec3& worldPosition,
            float scale = 1.f, bool isMagicVFX = true, std::string_view effectId = {}, bool loop = false);
        /// Removes the spawned effects with this ID (OpenMW 0.51 Lua VFX).
        void removeEffect(std::string_view effectId);

        /// Clear all savegame-specific data
        void clear();

        /// Clear all worldspace-specific data
        void notifyWorldSpaceChanged();

        void onFrame(float dt);
        void update(float dt, bool paused);

        /// The `texturemips` console command of task 0080: status, a manual level or off. Returns the line to print.
        std::string textureMipsCommand(const std::string& argument);

        MWAnim::Object* getObject(const MWWorld::Ptr& ptr);
        const MWAnim::Object* getObject(const MWWorld::ConstPtr& ptr) const;
        vsg::box getBoundingBox(const MWWorld::ConstPtr& ptr) const;

        void addWaterRippleEmitter(const MWWorld::Ptr& ptr);
        void removeWaterRippleEmitter(const MWWorld::Ptr& ptr);
        void emitWaterRipple(const vsg::vec3& pos);

        void updatePlayerPtr(const MWWorld::Ptr& ptr);

        void setupPlayer(const MWWorld::Ptr& player);
        void renderPlayer(const MWWorld::Ptr& player);

        void rebuildPtr(const MWWorld::Ptr& ptr);

        void processChangedSettings(const Settings::CategorySettingVector& settings);

        float getTerrainHeightAt(const vsg::vec3& pos, ESM::RefId worldspace);

        Camera* getCamera() { return mCamera.get(); }
        Projectiles* getProjectiles() { return mProjectiles.get(); }

        /// temporarily override the field of view with given value.
        void overrideFieldOfView(float val);
        /// reset a previous overrideFieldOfView() call, i.e. revert to field of view specified in the settings file.
        void resetFieldOfView();
        void setFieldOfView(float val);
        float getFieldOfView() const;
        float getViewDistance() const { return mViewDistance; }
        void setViewDistance(float distance, bool dummy = true);

        vsg::vec3 getHalfExtents(const MWWorld::ConstPtr& object) const;

        void exportSceneGraph(const MWWorld::Ptr& ptr, const std::filesystem::path& dir);

        bool toggleBorders();

        void updateActorPath(const MWWorld::ConstPtr& actor, const std::deque<vsg::vec3>& path,
            const vsg::vec3& halfExtents, const vsg::vec3& start, const vsg::vec3& end) const;

        void removeActorPath(const MWWorld::ConstPtr& actor) const;

        void setNavMeshNumber(const std::size_t value);

        /// The extensions' debug draw of this frame (task 0017 stage 5), drawn by the core as lines: null switches it
        /// off. The engine passes the host's frame each frame, between the Ui phase and the render update; the object
        /// stays owned by the extension host and must outlive the render manager's use of it. Main thread.
        void setExtensionDebugDraw(const openeden::extension::DebugDrawFrame* frame) { mExtensionDebugFrame = frame; }

        bool pagingEnableObject(int type, const MWWorld::ConstPtr& ptr, bool enabled);
        void pagingBlacklistObject(int type, const MWWorld::ConstPtr& ptr);
        bool pagingUnlockCache();
        void getPagedRefnums(const vsg::ivec4& activeGrid, std::set<ESM::RefNum>& out);

        void updateExtents(uint32_t w, uint32_t h);
        // Applies the swapchain's current extent to the camera, the render areas and post-processing; call once per
        // frame before recording, whatever the game state.
        void syncExtents();

        vsg::dmat4 getProjectionMatrix() const;

        /// Task 0075: the temporal state of the anti-aliasing (frame index, this frame's jitter, whether the history
        /// is valid, the matrix to the previous frame), for whatever accumulates over time; null unless
        /// [Rendering] taa took effect. Valid after onFrame.
        const Render::Taa::TemporalState* temporalState() const { return mTaa ? &mTaa->state() : nullptr; }

    private:
        vsg::ref_ptr<vsg::Node> createMapScene();
        vsg::Group::Children createCastShadowScene(bool exterior);
        /// Task 0077: the casters of the point lights' shadow faces (the same four settings, objects also indoors).
        vsg::Group::Children createPointShadowScene();
        void ensureCompiled();
        void createIntersectorScene();
        void updateSceneChildren();
        void updateNavMesh();
        void updateSceneData();
        void updateVolume();
        void updateCloudVolume();
        void updateProjectionMatrix();
        void setupScreenshotInterface();
        void setFirstPersonMode(bool enabled);
        void updateTerrain(const vsg::dvec3& pos, float dt = 0.f);

        struct Mode
        {
            bool active = true;
            bool toggled = true;
            operator bool() const { return active && toggled; }
        };
        std::vector<Mode> mRenderModes;

        Render::Engine& mEngine;
        bool mTextureDownscaleReport = false; // task 0049
        // Null unless [Rendering] gpu timing is on and the device supports it (task 0023). Owned by the Engine.
        Render::GpuTimer* mGpuTimer = nullptr;
        // Task 0402: the overlay's model, the live revision applied last and the hdr exposure setting applied last.
        std::shared_ptr<Render::Overlay::Model> mOverlay;
        std::uint64_t mOverlayLiveSeen = 0;
        float mOverlayExposureApplied = 0.f;
        std::size_t mOverlayMainPass = static_cast<std::size_t>(-1);
        void updateOverlay(float dt);
        void applyOverlayLive();

        // Task 0054 (S0): what [Rendering] frame counters reports. The cell counts are atomics because cells load on a
        // worker thread; the census is read on the main thread only (its totals are refreshed every 30 frames).
        std::atomic<int> mLoadedExteriorCells{ 0 };
        std::atomic<unsigned> mExteriorCellLoadsTotal{ 0 };
        Render::SceneCensus mCensus;
        std::uint64_t mCensusDraws = 0;
        std::uint64_t mCensusTriangles = 0;
        unsigned mCensusCountdown = 0;
        // Task 0062 stage a: the eye the census applies DistanceLOD ranges for, and the extra counters.
        vsg::dvec3 mCensusEye;
        std::uint64_t mCensusLodSkipped = 0;
        std::uint64_t mCensusObjectDraws = 0;
        std::uint64_t mCensusObjectTriangles = 0;
        static constexpr std::size_t noPass = static_cast<std::size_t>(-1);
        std::size_t mReflectPass = noPass;
        vsg::ref_ptr<vsg::StateGroup> mSceneRoot;
        vsg::ref_ptr<vsg::Group> mIntersectorScene;
        vsg::ref_ptr<vsg::Switch> mPlayerGroup;
        vsg::ref_ptr<vsg::View> mView;
        std::unique_ptr<Shadow> mShadow;
        // Task 0077: shadows of the nearest point lights (null unless [Shadows] point light shadows took effect).
        std::unique_ptr<PointShadows> mPointShadows;
        int mPointShadowSkyState = -1; // the last setSkyEnabled value the point light shadow cache saw
        std::unique_ptr<View::LightGrid> mLightGrid;
        // Task 0041: the volumetric fog; null unless `[Rendering] volumetrics` is on (and its shaders were found).
        std::unique_ptr<View::VolumeFog> mVolumeFog;
        // Task 0042: the ray-marched clouds; null unless `[Rendering] volumetric clouds` is on (and its shaders found).
        std::unique_ptr<View::CloudVolume> mCloudVolume;
        std::unique_ptr<View::Scene> mSceneData;
        vsg::ref_ptr<vsg::Node> mGui;
        vsg::ref_ptr<vsg::Camera> mSceneCamera;
        // Task 0075: with TAA the view draws with this camera, which has the jitter in its projection; mSceneCamera
        // and mProjectionMatrix stay unjittered for everything that needs the true camera. Null without TAA.
        vsg::ref_ptr<vsg::Camera> mRenderCamera;
        vsg::ref_ptr<Render::Taa::JitterOffset> mTaaJitter;
        vsg::ref_ptr<vsg::LookAt> mViewMatrix;
        vsg::ref_ptr<vsg::Perspective> mProjectionMatrix;
        vsg::ref_ptr<vsg::Group> mFirstPersonProjection;

        vsg::ref_ptr<vsg::RenderGraph> mRenderGraph;
        vsg::ref_ptr<vsg::RenderGraph> mGuiRenderGraph;
        // The linear HDR path (task 0025, [Rendering] hdr); all null with it off. mRenderGraph then draws into
        // mHdrTarget, and mTonemapGraph, a graph on the window, turns the result into the swapchain picture.
        vsg::ref_ptr<vsg::Context> mHdrContext; // before the target: it makes its images
        std::unique_ptr<Render::HdrTarget> mHdrTarget;
        // Task 0026 (F3): colour outputs of the main pass beyond the scene's own; 0 without the G-buffer.
        unsigned int mGBufferOutputs = 0;
        // Task 0028: baked light probes ([Rendering] gi). The buffer is the main view's probe descriptor; it is null
        // with gi off. Written on the main thread only.
        // Task 0029: ambient occlusion ([Rendering] ao); null without it. Read at start.
        bool mAoEnabled = false;
        std::unique_ptr<Render::AmbientOcclusion> mAmbientOcclusion;
        // Task 0076: [Rendering] ao temporal took effect (it needs ao): the accumulating compute pass replaces the
        // fragment pass above, which is then not made.
        bool mAoTemporalEnabled = false;
        std::unique_ptr<Render::AoTemporalPass> mAoTemporal;
        // Task 0364a: automatic exposure (needs hdr). mAutoStopsApplied is what the tonemap's exposure holds of it now.
        std::unique_ptr<Render::AutoExposurePass> mAutoExposure;
        // Task 0380: depth of field (needs hdr and gbuffer); sceneColourView() is its result while it exists.
        std::unique_ptr<Render::DofPass> mDof;
        // Task 0393: screen-space reflections (needs hdr, gbuffer and pbr); right after the scene (and the atmosphere's
        // haze), sceneBaseColourView() is its result while it exists.
        std::unique_ptr<Render::SsrPass> mSsr;
        bool mSsrEnabled = false;
        // Task 0400: capsule shadows (needs hdr and gbuffer); right after the reflections, sceneBaseColourView() is its
        // result while it exists.
        std::unique_ptr<Render::CapsulePass> mCapsule;
        Render::Capsule::PoseList mCapsulePoses;
        std::array<Render::Capsule::Actor, Render::Capsule::maxActors> mCapsuleActors;
        // Task 0416: contact shadows (needs hdr, gbuffer and pbr); right after the capsule shadows,
        // sceneBaseColourView() is its result while it exists. mContactEnabled also decides the G-buffer's last extra
        // output (the sun's part of the colour); mContactWithReflection says whether the reflection output comes before
        // it.
        std::unique_ptr<Render::ContactPass> mContact;
        bool mContactEnabled = false;
        bool mContactWithReflection = false;
        // Task 0381: motion blur (needs hdr and gbuffer); after depth of field, sceneColourView() is its result.
        std::unique_ptr<Render::MotionBlurPass> mMotionBlur;
        // Task 0383: lens effects (needs hdr); after motion blur, sceneColourView() is its result.
        std::unique_ptr<Render::LensPass> mLens;
        // Task 0387: raindrops on the lens (needs hdr); after the lens effects, sceneColourView() is its result.
        std::unique_ptr<Render::RaindropPass> mRaindrops;
        float mLensWet = 0.f; // how wet the lens is, followed in time
        float mLensSunVisibility = 0.f; // the sun's occlusion answer, followed in time
        vsg::mat4 mToPreviousClip; // the camera's motion over the last frame (updateVelocity), for the motion blur
        // Task 0364d1: the physical atmosphere (tables, aerial perspective on the scene); made with the setting.
        std::unique_ptr<Render::PhysicalAtmospherePass> mPhysicalAtmosphere;
        std::shared_ptr<Render::AerialShare> mAerialShare; // task 0404: the forward composition's volume (null: post)
        bool mAerialForward = false; // task 0404: composition = forward (else the volume only serves the reflections)
        float mSunTableElevation = 0.f; // radians, the colour tables' sun height (task 0418)
        float mSunElevation = 0.f; // radians, the sun's orbit (negative at night); set by the weather manager
        bool mPhysicalAtmosphereLive = false; // an exterior above water this frame
        // Task 0378 (stage D2): the sun disc's physical numbers; on only with the setting, the physical atmosphere and
        // the procedural sun. Task 0388: the height fog's reference ground (the terrain under the player, smoothed) and
        // whether it is wanted.
        bool mHeightFogWanted = false;
        bool mHeightFogHaveGround = false;
        float mHeightFogGround = 0.f;
        bool mPhysicalSunOn = false;
        bool mPhysicalSunLight = true;
        // Task 0419: the weather's sun light before the physical hue, kept for the volumetric clouds (valid when set).
        vsg::vec3 mCloudSunWeather{ 0.f, 0.f, 0.f };
        float mCloudSunClear = 1.f;
        bool mCloudSunWeatherSet = false;
        float mPhysicalSunSize = 4.f;
        float mPhysicalSunIntensity = Render::PhysicalSun::defaultIntensity;
        Render::AutoExposure::Settings mAutoExposureSettings;
        Render::AutoExposure::State mAutoExposureState;
        float mNightLiftStops = 0.f; // task 0375 follow-up, see setNightExposure
        float mNightShare = 0.f;
        float mAutoStopsApplied = 0.f;
        float mAutoPivotApplied = 0.f;
        float mAutoExposureTraceTime = 0.f;
        Render::Tonemap::AoSources aoSources() const;
        // Task 0033: subsurface scattering of skin ([Rendering] sss); off without its images. Read at start.
        bool mSssEnabled = false;
        Render::Tonemap::SssSources sssSources() const;
        vsg::ref_ptr<vsg::vec4Array> mProbeData;
        bool mGiEnabled = false;
        float mProbeStrength = 1.f;
        // Stage d: the reflection probe buffer (binding 11), null with gi off.
        vsg::ref_ptr<vsg::vec4Array> mReflectionData;
        float mReflectionStrength = 1.f;
        // `gi debug`: markers for the loaded probes, and the volume they were made from.
        std::unique_ptr<Render::DebugGeometry> mProbeGeometry;
        std::unique_ptr<Render::Gi::Volume> mLoadedVolume;
        std::unique_ptr<Render::Gi::ReflectionSet> mLoadedReflections;
        // Task 0036: the exterior sky-visibility field (bindings 12 and 13), null with gi exterior off.
        void updateSkyVisibility();
        void updatePuddleMap();
        void releasePuddleMap();
        // Stage d: the sky environment image, in the reflection probe buffer while outdoors.
        void updateSkyEnvironment();
        // Task 0401: the dynamic cubemap (a sweep of rays a frame; the finished map replaces the sky image outdoors and
        // fills an interior with no baked reflection probes).
        void updateDynamicCubemap();
        // Stage e: `gi debug` markers of the sky-visibility field around the camera.
        void updateSkyDebug();
        void updateCloudShadow();
        bool mSkyDebugDrawn = false;
        std::array<int, 4> mSkyDebugKey{};
        const Render::Gi::SkyVisField* mSkyDebugField = nullptr;
        bool mSkyEnvOwns = false;
        bool mDynCubemapEnabled = false; // task 0401
        bool mDynEnvOwns = false; // the dynamic cubemap holds the buffer in an interior
        bool mReflBaked = false; // an interior's baked reflection probes are in the buffer
        bool mSkyDrawn = false; // the last setSkyEnabled value: an exterior
        int mDynContext = -1; // 0 interior, 1 exterior: what the sweep in progress was made for
        const Render::Gi::RayWorld* mDynRayWorld = nullptr;
        std::unique_ptr<Render::DynamicCubemap::Capture> mDynCapture;
        vsg::vec3 mDynAmbientWritten{ -1.f, -1.f, -1.f };
        std::size_t mDynRaysPerFrame = 256;
        float mDynAlbedo = 0.35f;
        float mDynDistance = 20000.f;
        std::uint64_t mDynSweeps = 0;
        vsg::vec3 mSkyEnvZenith{ -1.f, -1.f, -1.f };
        vsg::vec3 mSkyEnvHorizon{ -1.f, -1.f, -1.f };
        vsg::vec3 mSkyEnvAmbient{ -1.f, -1.f, -1.f };
        bool mGiSkyEnabled = false;
        // Task 0355 stage e: the ambient cube rides at the end of the sky-visibility header buffer
        // (Render::AmbientCube).
        bool mAmbientCubeEnabled = false;
        std::optional<std::array<vsg::vec3, 6>> mAmbientCube; ///< in display colour, brightened
        std::optional<std::array<vsg::vec3, 6>> mWeatherAmbientCube; ///< the weather's, in display colour
        vsg::vec3 mWeatherAmbientBase{ 0.f, 0.f, 0.f }; ///< the flat ambient it was made for, display colour
        // Task 0037: rain wetness took effect at start (needs hdr and pbr), its strength, and the current value.
        bool mWetnessEnabled = false;
        /// Task 0376 stage b: the light model of a game pack's surfaces (read at start).
        Render::LightModel::Params mLightModel;
        // Task 0095: the terrain's puddles from the baked puddle map; the buffer the shader reads (binding 20).
        bool mPuddleMapEnabled = false;
        vsg::ref_ptr<vsg::uintArray> mPuddleMapData;
        vsg::ref_ptr<vsg::vec4Array> mGrassActorData; // task 0399
        bool mGrassActorsLive = false;
        std::filesystem::path mPuddlePack;
        float mPuddleSupply = 0.5f;
        float mPuddleAbsorption = 0.1f;
        std::uint32_t mPuddleDebug = 0;
        bool mPuddleKeepStaticNoise = true;
        bool mPuddleTopographic = false;
        float mPuddleTopographicStrength = 1.f;
        // Task 0045: parallax occlusion mapping took effect at start: 0 off, 1 low, 2 medium, 3 high.
        unsigned int mParallaxQuality = 0;
        float mWetnessStrength = 1.f;
        // Task 0038: the clouds' shadows (the data rides in mSkyVisHeader), and which grids it holds now.
        bool mCloudShadowEnabled = false;
        bool mCloudShadowDebug = false;
        float mCloudShadowStrength = 0.75f;
        bool mCloudShadowWritten = false;
        Render::Cloud::Params mCloudParamsWritten;
        const float* mCloudGridWritten[2] = { nullptr, nullptr };
        float mWetness = 0.f;
        Render::WeatherState::State mWeatherState; // task 0094 stage W0
        float mHazeAmount = 0.f; // task 0094 stage W5: the eased storm haze amount (stormextras.hpp)
        double mHazeOffset = 0.0; // the haze streaks' offset along the wind, game units, wrapped
        float mStormCloudAmount = 0.f; // task 0094 stage W2: the eased storm amount (stormcloudmath.hpp)
        bool mStormCloudAmountSet = false;
        float mStormCloudDt
            = 0.f; // the frame's time, for the easing (updateCloudVolume keeps its signature: a test reads it)
        // Task 0039: snow and ash cover took effect at start (needs hdr and pbr), its strength, and the current kind
        // and amount.
        bool mCoverEnabled = false;
        float mCoverStrength = 1.f;
        Render::Cover::Kind mCoverKind = Render::Cover::Kind::None;
        float mCoverAmount = 0.f;
        // Task 0040: lit rain and snow took effect at start, lightning took effect (needs hdr), its strength and test
        // age, and the current flash.
        bool mPrecipitationLit = false;
        Render::Rain::Look mRainLook; // task 0094 stage W1
        bool mLightningEnabled = false;
        // Task 0094 stage W3: visible lightning. The settings that took effect at start, the strike the weather manager
        // started last (its place, bolt and the origin of its coordinates) and the ribbon that draws it.
        bool mLightningCloudsOn = false;
        bool mLightningBoltsOn = false;
        Render::LightningBolt::Detail mLightningBoltDetail = Render::LightningBolt::Detail::Medium;
        bool mStrikeActive = false;
        std::uint32_t mStrikeSerial = 0;
        unsigned mStrikeDistance = 0;
        vsg::vec2 mStrikeOrigin{ 0.f, 0.f }; // game units
        Render::LightningBolt::Place mStrikePlace;
        Render::LightningBolt::Bolt mStrikeBolt;
        std::unique_ptr<LightningRibbon> mBoltRibbon;
        float mCloudBaseMeters = Render::CloudVolume::layerBaseMeters;
        float mCloudTopMeters = Render::CloudVolume::layerTopMeters;
        std::array<float, 4> mGlowInput{ 0.f, 0.f, 0.f, 0.f };
        float mGlowRadiusUnits = 0.f;
        void updateLightningVisuals();
        float mLightningStrength = 1.f;
        float mLightningDebugAge = -1.f;
        float mLightningIntensity = 0.f;
        vsg::vec3 mLightningDirection{ 0.f, 0.f, 1.f };
        float mSkyVisStrength = 1.f;
        vsg::ref_ptr<vsg::vec4Array> mSkyVisPool;
        vsg::ref_ptr<vsg::vec4Array> mSkyVisHeader;
        std::mutex mSkyVisMutex;
        // Task 0358: a field cell (world, x, y) with the number of loaded game cells inside it (up to 4 in Skyrim).
        using SkyKey = std::tuple<std::string, int, int>;
        std::map<SkyKey, int> mSkyCells;
        std::string mSkyWorldLast; // the world of the last loaded cell (the debug view's)
        bool mSkyCellsChanged = false;
        // The parsed files of the loaded cells; a null entry is a cell with no (or a bad) file.
        std::map<SkyKey, std::unique_ptr<Render::Gi::SkyVisField>> mSkyFields;
        // The sky colours the header was last written for, to write it again only when they move.
        vsg::vec3 mSkyVisLastSky{ -1.f, -1.f, -1.f };
        vsg::vec3 mSkyVisLastHorizon{ -1.f, -1.f, -1.f };
        bool mSkyVisHeaderWritten = false;
        std::unique_ptr<Render::Tonemap> mTonemap;
        std::unique_ptr<Render::Bloom> mBloom; // null unless [Rendering] hdr bloom
        // Task 0026, stage b: null unless [Rendering] gbuffer. The previous frame's camera, for its motion.
        std::unique_ptr<Render::Velocity> mVelocity;
        // Task 0075: temporal anti-aliasing; null unless [Rendering] taa took effect (it needs hdr, gbuffer and a
        // single-sampled scene). Resolves the scene before the bloom and the tonemap.
        std::unique_ptr<Render::TaaPass> mTaa;
        // Task 0075 (transparents after the resolve): with TAA the main view's depth-sorted bin only collects; the
        // overlay graph, between the resolve and the bloom, draws its elements into the resolved picture.
        vsg::ref_ptr<vsgUtil::DeferredBin> mTransparentBin;
        vsg::ref_ptr<vsg::RenderGraph> mOverlayGraph;
        // Builds the overlay graph's framebuffer over the TAA output (start and every resize).
        bool rebuildTaaOverlay();
        // What the bloom and the tonemap show: the resolved picture with TAA, else the target's colour.
        vsg::ref_ptr<vsg::ImageView> sceneColourView() const;
        /// The scene's colour before the temporal pass: the haze-applied picture with the physical atmosphere.
        vsg::ref_ptr<vsg::ImageView> sceneBaseColourView() const;
        void updatePhysicalAtmosphere(float dt);
        vsg::dmat4 mPreviousView;
        vsg::dmat4 mPreviousProjection;
        vsg::dvec3 mPreviousEye;
        bool mHavePreviousCamera = false;
        std::chrono::steady_clock::time_point mPreviousCameraTime;
        void updateVelocity();
        // Task 0364a: reads the auto exposure measurement and adapts the tonemap's exposure by dt.
        void updateAutoExposure(float dt);
        // Task 0380: the depth of field pass's push constants for the frame.
        void updateDepthOfField(float dt);
        // Task 0381: the motion blur pass's push constants for the frame.
        void updateMotionBlur(float dt);
        // Task 0383: the lens pass's sun place and visibility for the frame.
        void updateLens(float dt);
        // Task 0387: the raindrops pass wetness and clock for the frame.
        void updateRaindrops(float dt);
        // Task 0393: the projection's scales for the reflection pass.
        void updateSsr();
        // Task 0400: the people near the camera as capsules, for the capsule pass.
        void updateCapsules();
        // Task 0416: the sun's direction in view space and how much of the effect applies this frame.
        void updateContact();
        vsg::ref_ptr<vsg::ImageView> sceneColourBeforeContact() const;
        vsg::ref_ptr<vsg::ImageView> sceneColourAfterSsr() const;
        vsg::ref_ptr<vsg::ImageView> sceneColourBeforeSsr() const;
        vsg::ref_ptr<vsg::ImageView> sceneColourAfterLens() const;
        vsg::ref_ptr<vsg::ImageView> sceneColourAfterBlur() const;
        vsg::ref_ptr<vsg::ImageView> sceneColourAfterDof() const;
        vsg::ref_ptr<vsg::ImageView> sceneColourBeforeDof() const;
        float mImageSpaceStops = 0.f; // wanted (task 0127)
        bool mNeutralInterior = false; // task 0361
        bool mNeutralInteriorSunShadows = false; // task 0395: the interior's key light casts the cascades
        bool mHasWeatherShafts = false; // task 0375
        vsg::vec4 mWeatherShafts{ 0.f, 0.f, 0.f, 0.f };
        float mImageSpaceStopsApplied = 0.f; // what the tonemap's parameters hold now
        struct ImageSpaceGradeState
        {
            bool on = false;
            float saturation = 1.f;
            float contrast = 1.f;
            float tintAmount = 0.f;
            std::array<float, 3> tint{ 1.f, 1.f, 1.f };
            friend bool operator==(const ImageSpaceGradeState&, const ImageSpaceGradeState&) = default;
        };
        ImageSpaceGradeState mImageSpaceGrade; // wanted (task 0127 stage W-S4)
        Render::ImageSpace::Modifier mImageSpaceModifier; // wanted (task 0257)
        ImageSpaceGradeState mImageSpaceGradeApplied; // what the tonemap's parameters hold now
        bool mTonemapSteppedAside = false; // a post-processing technique that sets `hdr` is enabled
        vsg::ref_ptr<vsg::RenderGraph> mTonemapGraph;
        vsg::ref_ptr<vsg::CommandGraph> mCommandGraph;
        vsg::ref_ptr<vsg::RecordTraversal> mRecord;
        std::vector<vsg::ref_ptr<vsg::RecordTraversal>> mRecordShadow;
        vsg::ref_ptr<vsgUtil::CompileContext> mCompileContext;
        vsg::ref_ptr<vsg::OperationThreads> mOperationThreads;
        vsg::ref_ptr<vsgUtil::CompileOp> mCompileOp;

        Resource::ResourceSystem* mResourceSystem;

        std::unique_ptr<Reflect> mReflect;
        std::unique_ptr<Scene> mScene;
        std::unique_ptr<Water> mWater;
        std::unique_ptr<Render::SimpleWater> mSimpleWater;
        std::unique_ptr<Terrain::Paging> mTerrain;
        std::unique_ptr<TerrainStorage> mTerrainStorage;
        // Task 0125: the land of a game pack's neutral world, when the player is in one. Declared after the terrain
        // (Paging) that holds a raw pointer to the storage, so that it goes first.
        std::shared_ptr<NeutralTerrain::CellCache> mNeutralCache;
        std::unique_ptr<NeutralTerrain::Storage> mNeutralStorage;
        std::string mNeutralGame;
        std::uint64_t mNeutralWorld = 0;
        NeutralTerrain::CellWindow mNeutralWindow;
        // Task 0095: reads the pack on a worker thread; declared after the terrain storage it reads, so it goes first.
        std::unique_ptr<PuddleMapRuntime> mPuddleMap;
        std::unique_ptr<Terrain::View> mTerrainView;
        // Task 0055: baked terrain tiles for the far field, only with `[WorldLod] enabled` (declared after the
        // terrain storage it reads, so it goes first).
        std::filesystem::path mLodTerrainPack;
        std::filesystem::path mLodRoot;
        // Task 0133: a neutral world's land extent comes from its LOD pack, once that is adopted.
        bool mNeutralExtentPending = false;
        std::unique_ptr<Terrain::TerrainMapSettings> mTerrainMapsForLod;
        std::unique_ptr<LodTerrain> mLodTerrain;
        bool mLodTerrainAttached = false;
        // Task 0060, second review: how often the LOD tiles' coverage changed (each change makes the live terrain
        // rebuild its whole view, synchronously on the main thread) and what that cost at worst.
        std::uint64_t mLastCoverageVersion = 0;
        std::uint32_t mCoverageRebuilds = 0;
        double mCoverageRebuildWorstMs = 0;
        std::unique_ptr<Sky> mSky;
        std::unique_ptr<Render::DebugGeometry> mDebugGeometry;
        std::unique_ptr<Render::DebugGeometry> mNavMeshGeometry;
        // The extensions' debug draw (task 0017 stage 5): depth tested lines, and lines drawn over everything. No
        // storage is made until the first enabled frame.
        std::unique_ptr<Render::DebugGeometry> mExtensionDebugTested;
        std::unique_ptr<Render::DebugGeometry> mExtensionDebugOnTop;
        const openeden::extension::DebugDrawFrame* mExtensionDebugFrame = nullptr;
        bool mExtensionDebugActive = false;
        void updateExtensionDebug();
        std::unique_ptr<FogManager> mFog;
        std::unique_ptr<Effects> mEffects;
        std::unique_ptr<WeatherEffects> mWeatherEffects;
        std::unique_ptr<PrecipitationOccluder> mOccluder;
        bool mOccluderActive = false;
        void updateOccluder(const vsg::vec3& cameraPosition);
        std::unique_ptr<PostProcess> mPostProcess;
        // The OUTPUT extent (the window and the swapchain: the GUI, screenshots, the thumbnail). The scene's own extent
        // is mExtents.render (task 0408); they are equal while the render scale is 1.
        VkExtent2D mAppliedExtent{};
        Render::RenderScale::Extents mExtents{};
        // Task 0408 stage c: the scale chosen at start (1 when it is off, or hdr is not on), and the spatial resolve
        // that brings the scene to the output extent when it is below 1 (null at 1; no pass, image or descriptor then).
        float mRenderScale = 1.f;
        std::unique_ptr<Render::RenderScaleResolvePass> mRenderScaleResolve;
        void expectOutputExtent(const char* place, VkExtent2D used) const; // debug builds only; a one-time log
        void updatePostProcess();
        // The scene colours as the game gives them (display-encoded), for the post-processing uniforms
        // (updateSceneData).
        vsg::vec4 mDisplayFogColor{};
        vsg::vec4 mDisplayAmbient{};
        vsg::vec4 mDisplaySkyColor{};
        vsg::mat4 mPostProcessLastView;
        float mPostProcessLastTime = 0.f;
        float mPostProcessWaterHeight = 0.f;
        std::optional<float> mFarSeaLevel; // task 0428: the neutral world's sea plane (Render::FarSea::planeHeight)
        bool mNeutralWaterMode = false; // task 0129: Render_Water is on because cell-bounded surfaces exist
        bool mPostProcessNight = false;
        unsigned int mPostProcessFrame = 0;
        std::unique_ptr<DistantObjects> mDistantObjects;
        // Task 0059: baked object clusters, only with `[WorldLod] object clusters`.
        std::filesystem::path mLodClusterPack;
        std::unique_ptr<LodClusters> mLodClusters;
        // Task 0136: the wind of Skyrim trees, only with `[Game] neutral world` and `neutral tree sway`.
        std::unique_ptr<SkyrimTreeSway::Driver> mTreeSway;
        // Task 0359: scrolls the texture of Skyrim effect shapes (fire cards), only with `[Game] neutral world` and
        // `neutral fire effects`. Shared with the scene reader.
        std::shared_ptr<SkyrimEffectScroll::Driver> mEffectScroll;
        std::optional<float> mTreeWindOverride; // OPENEDEN_NEUTRAL_TREE_WIND, a developer aid
        bool mLodClustersAttached = false;
        std::uint64_t mLodClustersPushed = 0;
        ActiveCellGrid mActiveGrid;
        std::set<std::pair<int, int>> mLiveEmptyCells; // task 0430
        std::set<std::pair<int, int>> mUnbuiltCells; // task 0060: active cells whose objects are still being built
        void updateDistantObjects(const vsg::vec3& cameraPosition, float dt);
        void updateLodClusters(const vsg::vec3& cameraPosition, float dt);
        std::unique_ptr<Rain> mRain;
        Rain::Parameters mRainParameters;
        std::unique_ptr<WaterRipples> mWaterRipples;
        std::unique_ptr<Projectiles> mProjectiles;
        std::unique_ptr<Player> mPlayer;
        std::unique_ptr<PlayerBody> mPlayerBody; ///< task 0222: made on the first frame with `neutral player body` on
        std::unique_ptr<Camera> mCamera;
        std::unique_ptr<Groundcover> mGroundcover;
        std::atomic<const MWWorld::GroundcoverStore*> mGroundcoverStore{ nullptr };
        vsg::vec3 mGroundcoverPlayerPosition; // set in update(), read by updateSceneData()
        void updateGroundcover(const vsg::vec3& cameraPosition);
        /// Task 0153 (`[Game] neutral grass`): the grass of a game pack's exterior, made by useNeutralTerrain.
        std::unique_ptr<NeutralGrass> mNeutralGrass;
        void updateNeutralGrass(const vsg::vec3& cameraPosition);
        const DetourNavigator::Navigator* mNavigator = nullptr;
        vsg::ref_ptr<vsgUtil::SuspendRenderPass> mSuspend;
        // The save thumbnail's copy (owned by the render engine; null without a window).
        Render::FrameCapture* mThumbnailCapture = nullptr;
        std::unique_ptr<ScreenshotInterface> mScreenshotInterface;
        std::unique_ptr<Preview> mPreview;
        std::unique_ptr<WorldMap> mWorldMap;
        std::unique_ptr<Map> mMap;

        vsg::vec4 mAmbientColor;
        vsg::vec4 mLightDiffuse;
        vsg::vec4 mLightSpecular;
        vsg::vec3 mLightPosition;
        float mLightIntensityScale = 1.f; // task 0355 stage f: the neutral interior's directional fade
        float mNeutralClipDistance = 0.f; // task 0355 stage j: the cell's clip distance, 0 = none
        vsg::ref_ptr<View::CollectLights> mCollectLights; // task 0355 stage j
        vsg::vec4 mSunLightPosition;
        float mMinimumAmbientLuminance;
        float mNightEyeFactor = 0;

        float mNearClip;
        // Task 0066: the one view distance is four (Lod::computeViewLimits): the live paging range (mViewDistance, what
        // getViewDistance returns), the tile range, the far plane and the fog end. All equal unless `map view` is on.
        float mViewDistance = 0;
        float mTileRange = 0;
        float mFarPlane = 0;
        float mFogRange = 0;
        double mLandDiagonal = 0; // the loaded world's land reach, for `view distance = auto`
        bool mViewLimitsOverridden = false; // a script set the distance (Lua camera.setViewDistance)
        // Task 0066 stage c: the shaders were built with the aerial perspective in them (fog.settings, read at start),
        // so only then may the scene's fog scale carry its mark (View::Scene::setFogRange).
        bool mAerialShader = false;
        // Task 0066 stage e: the hardware tier of the whole-map view (only with `map view` on; otherwise inactive and
        // every number below is the setting's own).
        bool mFarTierActive = false;
        // Task 0080: the video memory scale-back. Null unless [VideoMemory] enabled (and a system that can be reduced).
        std::unique_ptr<Render::VideoMemory::Scaler> mVramScaler;
        void setupVideoMemory();
        // Task 0080 stage d: texture mip swaps (the `texture mips` system, or OPENEDEN_TEXTURE_MIPS_TEST). Null
        // otherwise.
        std::unique_ptr<class TextureMipsDriver> mTextureMips;
        vsg::ref_ptr<vsg::Group> mTextureMipsRoots; // scratch: the roots the swapper scans
        bool mTextureMipsWanted = false;
        std::string mTextureMipsScript;
        void updateTextureMips(float dt);
        bool ensureTextureMips();
        Lod::FarTier mFarTierName = Lod::FarTier::High;
        // Task 0094 stage W6: the weather look preset's result (equal to the raw settings with preset vanilla).
        Render::WeatherLook::Effective mWeatherLook;
        int mWeatherTierIndex = -1; // 0 minimal .. 3 high; -1 with preset vanilla (not worked out)
        Lod::FarTierSettings mFarTier;
        std::uint32_t mFarLevels = 0; // the highest tile and cluster level read and drawn; 0 means all
        int mFarTextureSize = 0; // longest side of far cluster pictures; 0 means no further cap
        const Lod::FarTierSettings* farTierOrNull() const { return mFarTierActive ? &mFarTier : nullptr; }
        void chooseFarTier();
        void resolveWeatherLook(); // task 0094 stage W6
        std::uint64_t farMemoryBudgetBytes() const;
        std::uint64_t farTerrainBudgetBytes() const;
        void applyViewLimits(const Lod::ViewLimits& limits, bool updateProjection);
        std::optional<float> mFieldOfViewOverride = 0;
        float mFieldOfView;

        std::size_t mNavMeshNumber = 0;
        // std::unique_ptr<ActorsPaths> mActorsPaths;
        std::unique_ptr<NavMesh> mNavMesh;
        // std::unique_ptr<RecastMesh> mRecastMesh;
        // std::unique_ptr<Pathgrid> mPathgrid;

        void operator=(const RenderManager&);
        RenderManager(const RenderManager&);
    };
}

#endif
