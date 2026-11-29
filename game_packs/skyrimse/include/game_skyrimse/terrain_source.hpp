#ifndef OPENEDEN_GAME_SKYRIMSE_TERRAIN_SOURCE_H
#define OPENEDEN_GAME_SKYRIMSE_TERRAIN_SOURCE_H

// Skyrim SE exterior terrain for the neutral world model (task 0120, stage E1 of docs/research/0053): the load order's
// worldspaces, LAND records and ground textures, merged in load order and handed out as the SDK's plain values
// (openeden/game/world_terrain.hpp). Built on the stage E0 decoders (land.hpp, worldspace.hpp).
//
// Memory: the index keeps, per LAND record, only its place (world, cell grid, plugin, file offset); the heights,
// normals, colours and layers (about 11 KiB each, 54,000 records in the five official masters) are read and decoded
// again when buildTerrain asks for the cell. Worlds, ground textures and texture sets are small and are kept decoded.
//
// Overriding follows the load order: a later plugin's WRLD fields, LTEX, TXST and LAND replace an earlier one's for the
// same resolved id (or cell); a LAND flagged deleted removes the cell's land. The parent-world fallback is NOT done
// here (the SDK says the core walks WorldSpaceInfo::parent).
//
// Null and dangling ground textures: a stored null texture id, an id that is in no LTEX of the load order, and an LTEX
// with no usable diffuse path all become texture id 0, the game's default ground texture
// (textures\landscape\dirt02.dds; docs/tasks/0117 settled this from the data).
//
// Threading: the queries are const and read only the index and the plugin files (each read opens its own stream), so
// they may run on one thread at a time per object; the core calls them on the main thread.
// Hostile input: everything is decoded by the E0 decoders under ExteriorLimits; nothing throws.

#include "game_skyrimse/grass.hpp"
#include "game_skyrimse/worldspace.hpp"

#include <openeden/game/grass_source.hpp>
#include <openeden/game/world_terrain.hpp>
#include <openeden/game/world_water.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace game_skyrimse
{
    namespace TerrainDefaults
    {
        inline constexpr const char* kDiffuse = "textures\\landscape\\dirt02.dds";
        inline constexpr const char* kNormal = "textures\\landscape\\dirt02_n.dds";
    }

    class SkyrimTerrainIndex
    {
    public:
        struct Stats
        {
            std::size_t mPlugins = 0;
            std::size_t mWorlds = 0;
            std::size_t mLands = 0;
            std::size_t mGroundTextures = 0;
            std::uint64_t mLandReads = 0;
            std::uint64_t mRecordErrors = 0;
            std::uint64_t mUnresolvedFormIds = 0;
        };

        explicit SkyrimTerrainIndex(ExteriorLimits limits = {});
        ~SkyrimTerrainIndex();
        SkyrimTerrainIndex(const SkyrimTerrainIndex&) = delete;
        SkyrimTerrainIndex& operator=(const SkyrimTerrainIndex&) = delete;

        /// Indexes one plugin. `order` must hold the plugin and its masters, and every later call must pass a load
        /// order that extends the earlier ones. False with a located `error` for a file that cannot be opened or
        /// walked; the plugin is then not part of the index (records before a damaged place are kept when the walk
        /// reached them).
        [[nodiscard]] bool addPluginFile(const std::filesystem::path& path, const LoadOrder& order, std::string& error);
        /// The same on bytes in memory (the tests); the index keeps the bytes to read LAND records from.
        [[nodiscard]] bool addPluginBytes(
            std::string bytes, const std::string& name, const LoadOrder& order, std::string& error);

        // The SDK's terrain functions (world_source.hpp 1.1); listWorlds is the index's own (the SDK finds a world by
        // its editor id through findWorldByEditorId).
        [[nodiscard]] bool worldInfo(
            openeden::sdk::game::WorldId world, openeden::sdk::game::WorldSpaceInfo& out) const;
        std::size_t listWorlds(std::vector<openeden::sdk::game::WorldSpaceInfo>& out) const;
        /// Task 0466: a child world whose PNAM has the Land bit takes ALL its land from the parent: its own LAND records
        /// are not used where the parent has the cell (WhiterunWorld PNAM 0x7f: its own (6, -3) is 420 units below
        /// Tamriel's and the placed objects were put on Tamriel's, so cliffs and plants floated over the plain). Off by
        /// default so the index alone keeps the older "own LAND first" rule; the pack turns it on from its setting.
        void setParentLandWins(bool on) { mParentLandWins = on; }
        [[nodiscard]] bool parentLandWins() const { return mParentLandWins; }

        [[nodiscard]] openeden::sdk::game::TerrainResult buildTerrain(openeden::sdk::game::WorldId world,
            std::int32_t x, std::int32_t y, openeden::sdk::game::TerrainCell& out, std::string& error) const;
        std::size_t listGroundTextures(std::vector<openeden::sdk::game::GroundTexture>& out) const;
        /// The water of one grid square (task 0129; sdk world_water.hpp). The cell's own XCLW wins (a real height is
        /// the surface, a "no water" sentinel means none); a cell with the world-default value, no XCLW or no CELL
        /// record takes the world's default water height (WRLD DNAM, second float). A world whose PNAM has the water
        /// bit takes its parent's default; a square the world does not list is looked up in the parent when the parent
        /// lends its land (the same rule as the land). False for an unknown world.
        [[nodiscard]] bool cellWater(openeden::sdk::game::WorldId world, std::int32_t x, std::int32_t y,
            openeden::sdk::game::CellWater& out) const;
        /// Task 0403: the WATR the square's water is of: the cell's XCWT, else the world's own default (NAM2), else the
        /// parent's when the world's PNAM has the water bit. Null when none is named. False for an unknown world.
        [[nodiscard]] bool waterTypeOf(
            openeden::sdk::game::WorldId world, std::int32_t x, std::int32_t y, FormId& type) const;
        /// A decoded WATR (null for an unknown id or one with no usable DNAM).
        [[nodiscard]] const WaterRecord* waterType(FormId id) const;
        [[nodiscard]] const std::map<FormId, WaterRecord>& waterTypes() const { return mWaterTypes; }

        /// Task 0153: the grass of one grid square (grass_source.hpp). The land comes from the world itself or, where
        /// the world has none and its parent lends its land, from the parent (the same walk as the water). False for an
        /// unknown world, a square with no land or a land the pack could not read (`error` then says why).
        [[nodiscard]] bool grassForCell(openeden::sdk::game::WorldId world, std::int32_t x, std::int32_t y,
            openeden::sdk::game::GrassCell& out, std::string& error) const;
        /// The same with the placement options given (the cell source passes shippedGrassOptions(); the overload above
        /// uses GrassPlacementOptions' own defaults, which the first grass tests pin).
        [[nodiscard]] bool grassForCell(openeden::sdk::game::WorldId world, std::int32_t x, std::int32_t y,
            openeden::sdk::game::GrassCell& out, std::string& error, const GrassPlacementOptions& options) const;
        [[nodiscard]] const GrassTables& grassTables() const { return mGrassTables; }

        /// Task 0201: the land of the world map. The world whose land draws (the world itself, else the first parent
        /// that lends its land), and the grid extent of its cells. False for an unknown world or one with no land.
        [[nodiscard]] bool landExtent(openeden::sdk::game::WorldId world, openeden::sdk::game::WorldId& landWorld,
            std::int32_t& minX, std::int32_t& minY, std::int32_t& maxX, std::int32_t& maxY) const;
        /// One row (grid y) of the world map, one packed 0xRRGGBB pixel per cell of minX .. minX + width - 1 and -1 for
        /// a cell with no land: the cell's vertex colours (their mean) lit by the slope of its heights from the north
        /// west, or the water colour when the cell's water surface is above the mean height.
        [[nodiscard]] bool mapRow(openeden::sdk::game::WorldId landWorld, std::int32_t y, std::int32_t minX,
            std::int32_t width, std::vector<std::int32_t>& out) const;

        [[nodiscard]] Stats stats() const { return mStats; }
        [[nodiscard]] const std::vector<Content::Error>& errors() const { return mErrors; }

    private:
        struct PluginSource
        {
            std::string mName;
            Content::Header mHeader;
            std::function<std::unique_ptr<std::istream>()> mOpen;
        };
        struct LandPlace
        {
            std::uint32_t mPlugin = 0;
            std::uint64_t mOffset = 0;
        };
        using LandKey = std::tuple<FormId, std::int32_t, std::int32_t>;

        bool addPlugin(PluginSource source, const LoadOrder& order, std::string& error);
        void merge(ExteriorData& data, std::uint32_t pluginIndex);
        [[nodiscard]] openeden::sdk::game::WorldId mapTexture(FormId texture) const;
        [[nodiscard]] bool defaultWater(FormId world, float& height) const;
        /// Task 0403: the water type (a WATR id) of a world's own default (NAM2, inherited through the water bit).
        [[nodiscard]] FormId defaultWaterType(FormId world) const;
        void attachWaterLook(openeden::sdk::game::WorldId world, std::int32_t x, std::int32_t y,
            openeden::sdk::game::CellWater& out) const;
        [[nodiscard]] bool textureUsable(FormId texture, openeden::sdk::game::GroundTexture* out) const;

        ExteriorLimits mLimits;
        LoadOrder mOrder;
        std::vector<PluginSource> mPlugins;
        std::map<FormId, WorldSpaceRecord> mWorlds;
        std::map<LandKey, LandPlace> mLands;
        bool mParentLandWins = false;
        /// True when `world` lends its land (PNAM Land bit, a parent) and the parent chain has a LAND for this cell.
        [[nodiscard]] bool parentHasLandFor(FormId world, std::int32_t x, std::int32_t y, int depth = 0) const;
        std::map<LandKey, game_skyrimse::CellWater>
            mCellWaters; ///< by the cell's world and grid; later plugins replace
        std::map<LandKey, FormId> mCellWaterTypes; ///< XCWT by the cell's world and grid (task 0403)
        std::map<FormId, WaterRecord> mWaterTypes; ///< WATR by id; later plugins replace
        std::map<FormId, GroundTextureRecord> mGround;
        std::map<FormId, TextureSetRecord> mSets;
        GrassTables mGrassTables; ///< GRAS records by id and each ground texture's grass list, rebuilt per plugin
        std::vector<Content::Error> mErrors;
        mutable Stats mStats;
    };
}

#endif
