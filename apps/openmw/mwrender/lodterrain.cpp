#include "lodterrain.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <optional>
#include <utility>

#include <vsg/core/Array2D.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/state/Sampler.h>

#include <components/debug/debuglog.hpp>
#include <components/files/conversion.hpp>
#include <components/lod/lodworld.hpp>
#include <components/lod/residency.hpp>
#include <components/lod/terrainfade.hpp>
#include <components/lod/texturedecode.hpp>
#include <components/lod/tilepack.hpp>
#include <components/lod/tileswap.hpp>
#include <components/misc/loadtrace.hpp>
#include <components/render/processmemory.hpp>
#include <components/terrain/builder.hpp>
#include <components/terrain/layermaps.hpp>
#include <components/vfs/manager.hpp>
#include <components/vfs/pathutil.hpp>
#include <components/vsgutil/compileop.hpp>
#include <components/vsgutil/readimage.hpp>

namespace Pipeline::Descriptors
{
#include <files/shaders/terrain/bindings.hpp>
}

namespace MWRender
{
    void StorageLandSource::sample(std::int32_t cellX, std::int32_t cellY, std::uint32_t sizeInCells, std::uint32_t lod,
        std::vector<float>& heights, std::vector<float>& normals) const
    {
        Terrain::Bounds bounds;
        bounds.size = static_cast<float>(sizeInCells);
        bounds.min = vsg::vec2(static_cast<float>(cellX), static_cast<float>(cellY));
        const Terrain::Storage::VertexData data = mStorage.getVertexData(static_cast<int>(lod), bounds);
        const std::size_t count = static_cast<std::size_t>(data.heights->width()) * data.heights->height();
        heights.assign(data.heights->data(), data.heights->data() + count);
        normals.resize(count * 3);
        for (std::size_t i = 0; i < count; ++i)
        {
            const vsg::vec4& normal = data.normals->data()[i];
            normals[3 * i] = normal.x;
            normals[3 * i + 1] = normal.y;
            normals[3 * i + 2] = normal.z;
        }
    }

    Lod::TerrainBakePlan terrainBakePlan(float cellSizeUnits, bool neutralWorld)
    {
        Lod::TerrainBakePlan plan;
        plan.mAlbedoSize = Lod::albedoSizeForCell(cellSizeUnits);
        if (neutralWorld)
            plan.mAlbedoFromLevel = 1;
        return plan;
    }

    Lod::TileBakeSettings terrainBakeSettings(std::uint32_t cellSize, std::uint32_t verticesPerCell)
    {
        Lod::TileBakeSettings settings;
        settings.mCellSize = cellSize;
        settings.mVerticesPerCell = verticesPerCell;
        return settings;
    }

    Lod::NeutralWorldFacts neutralWorldFacts(
        const openeden::sdk::game::WorldCellSource& source, const openeden::sdk::game::WorldSpaceInfo& world)
    {
        Lod::NeutralWorldFacts facts;
        facts.mGameId = std::string(source.gameId());
        facts.mWorldEditorId = world.editorId;
        facts.mCellSizeUnits = world.cellSizeUnits;
        facts.mVertsPerSide = world.vertsPerSide;
        facts.mDefaultLandHeight = world.defaultLandHeight;
        facts.mCellCount = static_cast<std::uint64_t>(source.cellCount());
        return facts;
    }

    // ---- the ground colour inputs ----

    namespace
    {
        // Maps what the readers give for a land texture to a CPU decode format.
        std::optional<Lod::SourceFormat> sourceFormatOf(VkFormat format)
        {
            switch (format)
            {
                case VK_FORMAT_R8G8B8A8_UNORM:
                case VK_FORMAT_R8G8B8A8_SRGB:
                    return Lod::SourceFormat::Rgba8;
                case VK_FORMAT_B8G8R8A8_UNORM:
                case VK_FORMAT_B8G8R8A8_SRGB:
                    return Lod::SourceFormat::Bgra8;
                case VK_FORMAT_R8G8B8_UNORM:
                case VK_FORMAT_R8G8B8_SRGB:
                    return Lod::SourceFormat::Rgb8;
                case VK_FORMAT_B8G8R8_UNORM:
                case VK_FORMAT_B8G8R8_SRGB:
                    return Lod::SourceFormat::Bgr8;
                case VK_FORMAT_R8_UNORM:
                case VK_FORMAT_R8_SRGB:
                    return Lod::SourceFormat::Grey8;
                case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
                case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
                case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
                case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
                    return Lod::SourceFormat::Bc1;
                case VK_FORMAT_BC2_UNORM_BLOCK:
                case VK_FORMAT_BC2_SRGB_BLOCK:
                    return Lod::SourceFormat::Bc2;
                case VK_FORMAT_BC3_UNORM_BLOCK:
                case VK_FORMAT_BC3_SRGB_BLOCK:
                    return Lod::SourceFormat::Bc3;
                default:
                    return std::nullopt;
            }
        }

        // The terrain's layers are read under the terrain's texture cap (components/terrain/builder.cpp).
        vsgUtil::ImageUse terrainLayerUse()
        {
            vsgUtil::ImageUse use;
            use.category = vsgUtil::TextureCap::Category::Terrain;
            use.kind = vsgUtil::TextureCap::Kind::Colour;
            return use;
        }
    }

    struct StorageAlbedoSource::Caches
    {
        bool mImagesRead = false;
        std::vector<Lod::Rgba8Image> mImages;
        std::vector<bool> mImageOk;
        std::vector<std::optional<EdenArchive::Hash>> mDigests;
    };

    StorageAlbedoSource::StorageAlbedoSource(Terrain::Storage& storage, std::vector<Terrain::LayerInfo> layers,
        vsg::ref_ptr<const vsg::Options> imageOptions, const VFS::Manager* vfs)
        : mStorage(storage)
        , mLayers(std::move(layers))
        , mImageOptions(std::move(imageOptions))
        , mVfs(vfs)
        , mCaches(std::make_unique<Caches>())
    {
        // The shader's layer array holds at most 256 layers (Terrain::Builder::setStorage).
        if (mLayers.size() > 256)
            mLayers.resize(256);
        mCaches->mDigests.resize(mLayers.size());
    }

    StorageAlbedoSource::~StorageAlbedoSource() = default;

    std::size_t StorageAlbedoSource::layerCount() const
    {
        return mLayers.size();
    }

    const Lod::Rgba8Image* StorageAlbedoSource::layerImage(std::size_t index) const
    {
        Caches& caches = *mCaches;
        if (!caches.mImagesRead)
        {
            caches.mImagesRead = true;
            caches.mImages.resize(mLayers.size());
            caches.mImageOk.assign(mLayers.size(), false);
            const std::vector<std::string> paths(mLayers.begin(), mLayers.end());
            const auto images = vsgUtil::readArrayImages(paths, mImageOptions, terrainLayerUse(), false);
            for (std::size_t i = 0; i < images.size() && i < mLayers.size(); ++i)
            {
                const vsg::ref_ptr<vsg::Data>& data = images[i];
                if (!data)
                    continue;
                const std::optional<Lod::SourceFormat> format = sourceFormatOf(data->properties.format);
                if (!format)
                    continue;
                const std::uint32_t width = data->width() * std::max<std::uint32_t>(1u, data->properties.blockWidth);
                const std::uint32_t height = data->height() * std::max<std::uint32_t>(1u, data->properties.blockHeight);
                const auto* bytes = static_cast<const std::uint8_t*>(data->dataPointer());
                if (Lod::decodeTexture(*format, width, height, std::span<const std::uint8_t>(bytes, data->dataSize()),
                        caches.mImages[i]))
                    caches.mImageOk[i] = true;
            }
        }
        if (index >= mLayers.size() || !caches.mImageOk[index])
            return nullptr;
        return &caches.mImages[index];
    }

    EdenArchive::Hash StorageAlbedoSource::layerDigest(std::size_t index) const
    {
        if (index >= mLayers.size())
            return {};
        std::optional<EdenArchive::Hash>& cached = mCaches->mDigests[index];
        if (cached)
            return *cached;
        EdenArchive::Hasher hasher;
        const std::string& name = mLayers[index];
        hasher.update(name.data(), name.size());
        std::string resolved = name;
        if (mImageOptions && mImageOptions->findFileCallback)
            resolved = mImageOptions->findFileCallback(name, mImageOptions.get()).string();
        if (mVfs != nullptr)
        {
            const VFS::Path::Normalized path(resolved);
            if (mVfs->exists(path))
            {
                const Files::IStreamPtr stream = mVfs->get(path);
                char buffer[16384];
                while (stream && *stream)
                {
                    stream->read(buffer, sizeof(buffer));
                    const std::streamsize got = stream->gcount();
                    if (got <= 0)
                        break;
                    hasher.update(buffer, static_cast<std::size_t>(got));
                }
            }
        }
        cached = hasher.finalize();
        return *cached;
    }

    std::string StorageAlbedoSource::describeLayer(std::size_t index) const
    {
        if (index >= mLayers.size())
            return "layer " + std::to_string(index) + ": no such layer";
        const std::string& name = mLayers[index];
        std::string resolved = name;
        if (mImageOptions && mImageOptions->findFileCallback)
            resolved = mImageOptions->findFileCallback(name, mImageOptions.get()).string();
        const bool exists = mVfs != nullptr && mVfs->exists(VFS::Path::Normalized(resolved));
        return "layer " + std::to_string(index) + " [" + name + "] resolves to [" + resolved + "], exists "
            + (exists ? "yes" : "no") + ", digest " + EdenArchive::toHex(layerDigest(index));
    }

    void StorageAlbedoSource::blendMap(
        std::int32_t cellX, std::int32_t cellY, std::uint32_t sizeInCells, std::vector<std::uint8_t>& indices) const
    {
        Terrain::Bounds bounds;
        bounds.size = static_cast<float>(sizeInCells);
        bounds.min = vsg::vec2(static_cast<float>(cellX), static_cast<float>(cellY));
        const vsg::ref_ptr<vsg::Data> data = mStorage.getBlendmap(bounds);
        indices.clear();
        if (!data)
            return;
        const std::size_t bytes = static_cast<std::size_t>(data->width()) * data->height() * 4;
        const auto* source = static_cast<const std::uint8_t*>(data->dataPointer());
        indices.assign(source, source + bytes);
    }

    void StorageAlbedoSource::vertexColours(
        std::int32_t cellX, std::int32_t cellY, std::uint32_t sizeInCells, std::vector<std::uint8_t>& rgb) const
    {
        Terrain::Bounds bounds;
        bounds.size = static_cast<float>(sizeInCells);
        bounds.min = vsg::vec2(static_cast<float>(cellX), static_cast<float>(cellY));
        const Terrain::Storage::VertexData data = mStorage.getVertexData(0, bounds);
        const std::size_t count = static_cast<std::size_t>(data.colors->width()) * data.colors->height();
        rgb.resize(count * 3);
        for (std::size_t i = 0; i < count; ++i)
        {
            const vsg::ubvec4& colour = data.colors->data()[i];
            rgb[3 * i] = colour.r;
            rgb[3 * i + 1] = colour.g;
            rgb[3 * i + 2] = colour.b;
        }
    }

    // ---- loading and drawing ----

    namespace
    {
        // How many of the pack's first levels the staleness check samples (see loadPackUnchecked).
        constexpr std::uint32_t checkedLevels = 2;

        struct LoadedTile
        {
            std::uint64_t mKey = 0;
            Lod::TileId mId;
            Lod::TerrainTile mData;
        };

        struct LoadResult
        {
            bool mUsable = false;
            std::string mReason;
            std::vector<LoadedTile> mTiles; // in tree order: biggest level first, then key
        };

        // Names the first field of the manifest that is not the one the data of the game gives now.
        std::string describeManifestDifference(const Lod::TileManifest& pack, const Lod::TileManifest& now)
        {
            if (pack.mLayoutVersion != now.mLayoutVersion)
                return "manifest layout version " + std::to_string(pack.mLayoutVersion) + " against "
                    + std::to_string(now.mLayoutVersion);
            if (pack.mBakerVersion != now.mBakerVersion)
                return "manifest baker version " + std::to_string(pack.mBakerVersion) + " against "
                    + std::to_string(now.mBakerVersion);
            if (pack.mGridSize != now.mGridSize)
                return "manifest grid size " + std::to_string(pack.mGridSize) + " against "
                    + std::to_string(now.mGridSize);
            if (pack.mAlbedoSize != now.mAlbedoSize)
                return "manifest albedo size " + std::to_string(pack.mAlbedoSize) + " against "
                    + std::to_string(now.mAlbedoSize);
            if (pack.mLevels != now.mLevels)
                return "manifest levels differ";
            return "manifest worldspaces differ (the land cells or the cell size)";
        }

        // Names the first tile whose written digest is not the one the data of the game gives now, with the parts the
        // digest is made of (the full-detail heights, the normals, the albedo inputs) as this machine computes them
        // and, per used land texture layer, what the file lookup said. Compare the line between two machines.
        std::string describeTileDifference(const Lod::BakedTile& tile, const std::optional<EdenArchive::Hash>& written,
            const StorageAlbedoSource& albedo)
        {
            std::string text = "tile level " + std::to_string(tile.mId.mLevel) + " (" + std::to_string(tile.mId.mX)
                + ", " + std::to_string(tile.mId.mY) + "): ";
            text += written ? "written digest " + EdenArchive::toHex(*written) : std::string("no digest written");
            text += ", digest now " + EdenArchive::toHex(tile.mSourceDigest) + "; heights "
                + EdenArchive::toHex(tile.mHeightsDigest) + ", normals " + EdenArchive::toHex(tile.mNormalsDigest);
            if (!tile.mUsedLayers.empty())
            {
                text += ", albedo inputs " + EdenArchive::toHex(tile.mAlbedoInputsDigest);
                for (const std::uint32_t index : tile.mUsedLayers)
                    text += "; " + albedo.describeLayer(index);
            }
            return text;
        }

        // Task 0133: reads the tiles of a pack that passed the neutral check (the Morrowind path below has its own
        // loop). `far levels` (maxLevel, 0: every level) caps the levels in use.
        LoadResult readPackTiles(const Lod::TilePack& pack, std::uint32_t maxLevel, LoadResult result)
        {
            std::vector<Lod::TileId> ordered = Lod::orderTilesForTree(pack.tileIds());
            if (maxLevel > 0)
            {
                ordered.erase(std::remove_if(ordered.begin(), ordered.end(),
                                  [maxLevel](const Lod::TileId& id) { return id.mLevel > maxLevel; }),
                    ordered.end());
            }
            result.mTiles.reserve(ordered.size());
            for (const Lod::TileId& id : ordered)
            {
                LoadedTile tile;
                tile.mId = id;
                tile.mKey = Lod::packTileKey(id).value_or(0);
                if (const Lod::LodError error = pack.readTile(id, tile.mData))
                {
                    result.mReason = "cannot read a tile: " + error.describe();
                    result.mTiles.clear();
                    return result;
                }
                result.mTiles.push_back(std::move(tile));
            }
            Log(Debug::Verbose) << "World LOD terrain: " << result.mTiles.size() << " tiles read; working set "
                                << (Render::processWorkingSetBytes() >> 20) << " MiB.";
            result.mUsable = true;
            return result;
        }

        LoadResult loadPackUnchecked(const std::filesystem::path& path, Terrain::Storage& live,
            const std::vector<std::pair<std::int32_t, std::int32_t>>& landCells, StorageAlbedoSource& albedo,
            const Lod::TileBakeSettings& base, const Lod::TerrainBakePlan& plan, std::uint32_t maxLevel,
            const std::string& neutralWorldspaceName)
        {
            LoadResult result;
            Lod::LodError error;
            Log(Debug::Verbose) << "World LOD terrain: checking the pack; working set "
                                << (Render::processWorkingSetBytes() >> 20) << " MiB.";
            const std::unique_ptr<Lod::TilePack> pack = Lod::TilePack::open(path, error);
            if (!pack)
            {
                result.mReason = "cannot use " + Files::pathToUnicodeString(path) + ": " + error.describe()
                    + " (make one with openmw --bake-lod-terrain)";
                return result;
            }

            // Task 0133: a game pack's neutral world. The land cannot be read again here (its cells are loaded by the
            // main thread, a window at a time), so the pack is checked against the facts of the world its name carries
            // (Lod::neutralFingerprint) and the sizes; a bake made from other plugins reaches another fingerprint.
            if (!neutralWorldspaceName.empty())
            {
                const std::string mismatch = Lod::describeNeutralPackMismatch(
                    pack->manifest(), neutralWorldspaceName, base.mCellSize, base.mGridSize, plan.mAlbedoSize);
                if (!mismatch.empty())
                {
                    result.mReason
                        = "the pack was made for another world or other settings (stale); make a new one "
                          "with openmw --bake-lod-terrain. First difference: "
                        + mismatch;
                    return result;
                }
                return readPackTiles(*pack, maxLevel, std::move(result));
            }

            // Is the pack made from the land and the land textures this game has loaded? Work out the same tiles'
            // digests (heights, and the albedo inputs without blending) and compare.
            StorageLandSource source(live);
            Lod::TileManifest manifest;
            std::vector<Lod::BakedTile> baked;
            Lod::TileBakeSettings settings = base;
            settings.mDigestOnly = true;
            // Task 0066 stage e: every level samples the whole land again (levels 5 and 6 build arrays of 4097 x 4097
            // samples), so checking all six costs ten seconds and over a gigabyte of working set. Levels 1 and 2
            // already read every land sample and, from level 2 up, every blend map, vertex colour and land texture (the
            // albedo inputs); a pack the baker made in one run holds the same land at every level. So only the first
            // levels are checked, tile by tile against the digest each tile was written with, and no more than `far
            // levels` of them. The tiles above are read without a check of their own.
            const std::uint32_t checkLimit = maxLevel > 0 ? std::min(maxLevel, checkedLevels) : checkedLevels;
            const bool limited = !plan.mLevels.empty() && checkLimit < plan.mLevels.back();
            Lod::TerrainBakePlan checkPlan = plan;
            if (limited)
            {
                checkPlan.mLevels.erase(std::remove_if(checkPlan.mLevels.begin(), checkPlan.mLevels.end(),
                                            [checkLimit](std::uint32_t level) { return level > checkLimit; }),
                    checkPlan.mLevels.end());
            }
            error
                = Lod::bakeTerrainLevels(source, &albedo, landCells, settings, checkPlan, "Morrowind", manifest, baked);
            if (error)
            {
                result.mReason = "cannot check the pack against the land: " + error.describe();
                return result;
            }
            Log(Debug::Verbose) << "World LOD terrain: the check read the land for levels up to "
                                << checkPlan.mLevels.back() << "; working set "
                                << (Render::processWorkingSetBytes() >> 20) << " MiB.";
            bool stale = false;
            // What differed first, for the message: which part of the manifest, or the first tile whose digest is not
            // the one it was written with.
            std::string detail;
            if (limited)
            {
                // Everything but the list of levels must match, and every tile that is used must carry the digest of
                // the land it is made from now.
                Lod::TileManifest expected = manifest;
                expected.mLevels = pack->manifest().mLevels;
                stale = pack->manifest() != expected;
                if (stale)
                    detail = describeManifestDifference(pack->manifest(), expected);
                for (const Lod::BakedTile& tile : baked)
                {
                    if (stale)
                    {
                        break;
                    }
                    const std::optional<EdenArchive::Hash> written = pack->tileSourceDigest(tile.mId);
                    stale = !written || *written != tile.mSourceDigest;
                    if (stale)
                        detail = describeTileDifference(tile, written, albedo);
                }
            }
            else
            {
                stale = pack->manifest() != manifest || pack->sourceDigest() != Lod::contentDigest(manifest, baked);
                if (stale)
                    detail = pack->manifest() != manifest
                        ? describeManifestDifference(pack->manifest(), manifest)
                        : "the content digest of the pack is not the one of the tiles";
            }
            if (stale)
            {
                result.mReason
                    = "the pack was made from other land, land textures or settings (stale); make a new one "
                      "with openmw --bake-lod-terrain. First difference: "
                    + detail;
                return result;
            }

            std::vector<Lod::TileId> ordered = Lod::orderTilesForTree(pack->tileIds());
            // `far levels` caps the levels in use only when a far tier set it: without map view maxLevel is 0 and every
            // level of the pack is used, as before task 0066 stage e (which dropped every tile there).
            if (limited && maxLevel > 0)
            {
                ordered.erase(std::remove_if(ordered.begin(), ordered.end(),
                                  [maxLevel](const Lod::TileId& id) { return id.mLevel > maxLevel; }),
                    ordered.end());
            }
            result.mTiles.reserve(ordered.size());
            for (const Lod::TileId& id : ordered)
            {
                LoadedTile tile;
                tile.mId = id;
                tile.mKey = Lod::packTileKey(id).value_or(0);
                error = pack->readTile(id, tile.mData);
                if (error)
                {
                    result.mReason = "cannot read a tile: " + error.describe();
                    result.mTiles.clear();
                    return result;
                }
                result.mTiles.push_back(std::move(tile));
            }
            Log(Debug::Verbose) << "World LOD terrain: " << result.mTiles.size() << " tiles read; working set "
                                << (Render::processWorkingSetBytes() >> 20) << " MiB.";
            result.mUsable = true;
            return result;
        }

        // Runs on the worker thread. An exception must not travel through the future to the main thread.
        LoadResult loadPack(const std::filesystem::path& path, Terrain::Storage& live,
            const std::vector<std::pair<std::int32_t, std::int32_t>>& landCells, StorageAlbedoSource& albedo,
            const Lod::TileBakeSettings& base, const Lod::TerrainBakePlan& plan, std::uint32_t maxLevel,
            const std::string& neutralWorldspaceName)
        {
            try
            {
                return loadPackUnchecked(path, live, landCells, albedo, base, plan, maxLevel, neutralWorldspaceName);
            }
            catch (const std::exception& e)
            {
                LoadResult failed;
                failed.mReason = std::string("an exception while loading the pack: ") + e.what();
                return failed;
            }
        }

        // The live terrain storage, except that the heights and normals of the squares that have a baked tile come
        // from the tile, and a tile with a baked albedo is drawn with it alone. Main thread only.
        class BakedStorage final : public Terrain::Storage
        {
        public:
            BakedStorage(Terrain::Storage& live, std::vector<Terrain::LayerInfo> layers,
                const std::vector<LoadedTile>& tiles, const Lod::TileBakeSettings& base, bool useAlbedo)
                : Terrain::Storage(live.cellWorldSize, live.cellVertices)
                , mLive(live)
                , mLayers(std::move(layers))
                , mTiles(tiles)
                , mBase(base)
                , mUseAlbedo(useAlbedo)
            {
                mKeys.reserve(tiles.size());
                for (std::size_t i = 0; i < tiles.size(); ++i)
                    mKeys.emplace_back(tiles[i].mKey, i);
                std::sort(mKeys.begin(), mKeys.end());
            }

            VertexData getVertexData(int lodLevel, const Terrain::Bounds& bounds) override
            {
                VertexData data = mLive.getVertexData(lodLevel, bounds);
                const LoadedTile* found = find(bounds);
                if (found == nullptr)
                    return data;
                const Lod::TerrainTile& tile = found->mData;
                if (hasAlbedo(tile))
                {
                    // The picture (getDiffuseOverride) already holds the vertex colours, whatever happens to the rest.
                    const std::size_t colours = static_cast<std::size_t>(data.colors->width()) * data.colors->height();
                    std::fill(data.colors->data(), data.colors->data() + colours, vsg::ubvec4(255, 255, 255, 255));
                }
                std::uint32_t lod = 0;
                Lod::TileBakeSettings settings = mBase;
                settings.mLevel = found->mId.mLevel;
                if (!Lod::vertexStepLod(settings, lod) || static_cast<std::uint32_t>(lodLevel) != lod)
                    return data;
                const std::size_t count = std::size_t{ tile.mGridSize } * tile.mGridSize;
                if (data.heights->width() != tile.mGridSize || data.heights->height() != tile.mGridSize
                    || tile.mHeights.size() != count || !tile.mHasNormals || tile.mNormals.size() != 2 * count)
                    return data;
                const double range = static_cast<double>(tile.mMaxHeight) - tile.mMinHeight;
                float* heights = data.heights->data();
                vsg::vec4* normals = data.normals->data();
                for (std::size_t i = 0; i < count; ++i)
                {
                    heights[i]
                        = static_cast<float>(tile.mMinHeight + static_cast<double>(tile.mHeights[i]) / 65535.0 * range);
                    float x = 0, y = 0, z = 1;
                    Lod::decodeNormal(tile.mNormals[2 * i], tile.mNormals[2 * i + 1], x, y, z);
                    normals[i] = vsg::vec4(x, y, z, 0.f);
                }
                return data;
            }

            vsg::ref_ptr<vsg::Data> getBlendmap(const Terrain::Bounds& bounds) override
            {
                return mLive.getBlendmap(bounds);
            }

            vsg::ref_ptr<vsg::Data> getDiffuseOverride(const Terrain::Bounds& bounds) override
            {
                const LoadedTile* found = find(bounds);
                if (found == nullptr || !hasAlbedo(found->mData))
                    return {};
                const Lod::TerrainTile& tile = found->mData;
                auto image = vsg::ubvec4Array2D::create(tile.mAlbedoWidth, tile.mAlbedoHeight, vsg::ubvec4(),
                    vsg::Data::Properties{ VK_FORMAT_R8G8B8A8_UNORM });
                std::copy(tile.mAlbedo.begin(), tile.mAlbedo.end(), static_cast<std::uint8_t*>(image->dataPointer()));
                return image;
            }

            std::vector<Terrain::LayerInfo> getLayers() override { return mLayers; }

            float getHeightAt(const vsg::vec3& worldPos, ESM::RefId worldspace) override
            {
                return mLive.getHeightAt(worldPos, worldspace);
            }

        private:
            bool hasAlbedo(const Lod::TerrainTile& tile) const
            {
                return mUseAlbedo && tile.mHasAlbedo && tile.mAlbedoFormat == Lod::AlbedoFormat::Rgba8
                    && tile.mAlbedo.size() == std::size_t{ tile.mAlbedoWidth } * tile.mAlbedoHeight * 4;
            }

            const LoadedTile* find(const Terrain::Bounds& bounds) const
            {
                // A square of 2^level cells: its level and its south-west cell name the tile.
                const float size = bounds.size;
                if (!(size >= 1.f) || size != std::floor(size))
                    return nullptr;
                std::uint32_t level = 0;
                while ((1u << level) < static_cast<std::uint32_t>(size) && level < Lod::maxLevel)
                    ++level;
                if ((1u << level) != static_cast<std::uint32_t>(size))
                    return nullptr;
                const std::optional<Lod::TileId> id = Lod::tileContainingCell(mBase.mWorldspace, level,
                    static_cast<std::int32_t>(std::floor(bounds.min.x)),
                    static_cast<std::int32_t>(std::floor(bounds.min.y)));
                if (!id)
                    return nullptr;
                const std::uint64_t key = Lod::packTileKey(*id).value_or(0);
                const auto found = std::lower_bound(mKeys.begin(), mKeys.end(), std::make_pair(key, std::size_t{ 0 }));
                if (found == mKeys.end() || found->first != key)
                    return nullptr;
                return &mTiles[found->second];
            }

            Terrain::Storage& mLive;
            std::vector<Terrain::LayerInfo> mLayers;
            const std::vector<LoadedTile>& mTiles;
            std::vector<std::pair<std::uint64_t, std::size_t>> mKeys;
            Lod::TileBakeSettings mBase;
            bool mUseAlbedo;
        };

        // Tiles built (and compiled) per frame: each needs a blend map or a picture.
        constexpr std::size_t maxBuildsPerFrame = 4;
        // Frames before a tile that the residency planner freed for a closer one may be drawn again (about one
        // second); the planner's swap margin keeps two tiles of about the same urgency from trading places (task 0060).
        constexpr int evictedFrames = 60;
        // Frames during which the builder's cache is pruned after a tile was removed: a removed draw is kept alive by
        // the compile context's deletion queue for a few frames (vsgUtil::DeletionQueue::sizeForPostFrameAdvance: the
        // fence ring of 3 plus 1), and the cache entry can go only after it.
        constexpr int pruneFramesAfterRemove = 8;
        // What building a tile is expected to hold before one of its level has been built, in bytes; the mean of the
        // level's built tiles replaces it after the first build. A starting value, not a measurement.
        constexpr std::uint64_t firstTileEstimate = 256ull * 1024;
        constexpr std::size_t levelSlots = 8;

        // What one tile's draw holds that is its own, in bytes (task 0060 review, finding 3), read from the draw that
        // Terrain::Builder::create made: the height, normal and colour images and the blend map (bindings
        // HEIGHTMAP_BINDING, NORMALMAP_BINDING, COLORMAP_BINDING and BLENDMAP_BINDING of the batch's descriptor set),
        // the one-layer picture array when the tile draws a baked ground picture (LAYER_BINDING; otherwise that binding
        // is the shared layer array), and the height range grid. The index buffers are shared by every draw of a size
        // (Builder::indexCache) and are not counted. System memory: the GPU holds a copy of the images as well.
        std::uint64_t batchResidentBytes(const Terrain::Builder::BatchData& data, bool hasPicture)
        {
            std::uint64_t bytes = data.heightRanges ? data.heightRanges->dataSize() : 0;
            for (const auto& command : data.stateCommands)
            {
                const auto* bind = command->cast<vsg::BindDescriptorSet>();
                if (!bind || !bind->descriptorSet)
                    continue;
                for (const auto& descriptor : bind->descriptorSet->descriptors)
                {
                    const auto* image = descriptor->cast<vsg::DescriptorImage>();
                    if (!image)
                        continue;
                    // The binding numbers are ints in the shader header shared with C++ (no signed/unsigned compare).
                    const int binding = static_cast<int>(image->dstBinding);
                    const bool own = binding == Pipeline::Descriptors::HEIGHTMAP_BINDING
                        || binding == Pipeline::Descriptors::NORMALMAP_BINDING
                        || binding == Pipeline::Descriptors::COLORMAP_BINDING
                        || binding == Pipeline::Descriptors::BLENDMAP_BINDING
                        || (hasPicture && binding == Pipeline::Descriptors::LAYER_BINDING);
                    if (!own)
                        continue;
                    for (const auto& info : image->imageInfoList)
                    {
                        if (info && info->imageView && info->imageView->image && info->imageView->image->data)
                            bytes += info->imageView->image->data->dataSize();
                    }
                }
            }
            return bytes;
        }
    }

    struct LodTerrain::State
    {
        explicit State(Setup in_setup)
            : mSetup(std::move(in_setup))
            , mRoot(vsg::Group::create())
        {
        }

        void start()
        {
            mPlan = terrainBakePlan(mSetup.mLive->cellWorldSize, !mSetup.mNeutralWorldspaceName.empty());
            mBase = terrainBakeSettings(static_cast<std::uint32_t>(mSetup.mLive->cellWorldSize),
                static_cast<std::uint32_t>(mSetup.mLive->cellVertices));
            // The worker has its own colour source (the caches are not locked) over the same live storage.
            mWorkerAlbedo = std::make_unique<StorageAlbedoSource>(
                *mSetup.mLive, mSetup.mLayers, mSetup.mImageOptions, mSetup.mVfs);
            mFuture = std::async(std::launch::async, [this]() {
                return loadPack(mSetup.mPack, *mSetup.mLive, mSetup.mLandCells, *mWorkerAlbedo, mBase, mPlan,
                    mSetup.mMaxLevel, mSetup.mNeutralWorldspaceName);
            });
        }

        // Main thread, once the worker is done.
        void adopt()
        {
            mLoaded = mFuture.get();
            Log(Debug::Verbose) << "World LOD terrain: adopted; working set "
                                << (Render::processWorkingSetBytes() >> 20) << " MiB.";
            mWorkerAlbedo.reset();
            mReady = true;
            if (!mLoaded.mUsable)
            {
                Log(Debug::Warning) << "World LOD terrain tiles are not used: " << mLoaded.mReason;
                return;
            }
            // Baked albedo pictures draw through the terrain pipeline without its maps; with the maps on, every tile
            // uses the live layers and blend map instead.
            const bool useAlbedo = !mSetup.mMapSettings.enabled();
            mStorage = std::make_unique<BakedStorage>(*mSetup.mLive, mSetup.mLayers, mLoaded.mTiles, mBase, useAlbedo);
            mBuilder = std::make_unique<Terrain::Builder>(
                mSetup.mImageOptions, mSetup.mShaderOptions, mSetup.mSampler, mSetup.mMapSettings);
            // Task 0080: the same layers and settings make the same arrays as the live terrain's, so use those (a
            // texture mod's arrays are about 1.7 GiB, and a mip swap then covers the tiles with the live terrain).
            // update() only calls adopt once the source's layers are ready, so waitForLayers inside returns at once.
            if (mSetup.mShareLayersFrom)
                mSharesLayers = mBuilder->setStorageSharingLayers(mStorage.get(), *mSetup.mShareLayersFrom);
            else
                mBuilder->setStorage(mStorage.get());
            Log(Debug::Info) << "World LOD terrain: the tiles " << (mSharesLayers ? "share" : "build their own")
                             << " layer arrays";
            // Task 0087: a tile's fade is its batch uniform, uploaded again whenever it changes.
            mBuilder->setDynamicBatchData(fading());
            mBuilder->setFarTiles(true);

            const std::size_t count = mLoaded.mTiles.size();
            std::vector<Lod::TileId> ids;
            ids.reserve(count);
            for (const LoadedTile& tile : mLoaded.mTiles)
                ids.push_back(tile.mId);
            mParents = Lod::nearestAncestors(ids);
            mChildren.assign(count, {});
            for (std::size_t i = 0; i < count; ++i)
            {
                if (mParents[i] >= 0)
                    mChildren[static_cast<std::size_t>(mParents[i])].push_back(static_cast<std::uint32_t>(i));
            }
            mReplaceable.assign(count, false);
            mStates.resize(count);
            for (std::size_t i = 0; i < count; ++i)
                mStates[i].mHasChildren = !mChildren[i].empty();
            mNodes.resize(count);
            mBatches.resize(count);
            mFlags.assign(count, 0);
            mLods.assign(count, 0);
            mFailed.assign(count, false);
            mFadeStates.assign(count, Lod::TerrainFadeState{});
            mFadeInputs.assign(count, Lod::TerrainFadeInput{});
            mFadeEvents.assign(count, Lod::TerrainFadeEvent::None);
            mFreed.assign(count, 0);
            mCooldown.assign(count, 0);
            mDrawBytes.assign(count, 0);
            mHasPicture.assign(count, false);
            mReleases.assign(count, 0);
            mMissing.assign(count, 0);
            for (std::size_t i = 0; i < count; ++i)
            {
                const Lod::TerrainTile& tile = mLoaded.mTiles[i].mData;
                // Whether its draw carries its own picture (Storage::getDiffuseOverride), and what the tile's data
                // holds once read. What the draw holds is read from the draw once it is built (batchResidentBytes).
                mHasPicture[i] = useAlbedo && tile.mHasAlbedo;
                mStats.mTileDataBytes
                    += tile.mHeights.size() * sizeof(std::uint16_t) + tile.mNormals.size() + tile.mAlbedo.size();
                Lod::TileBounds& bounds = mStates[i].mBounds;
                bounds.mOriginX = tile.mOriginX;
                bounds.mOriginY = tile.mOriginY;
                bounds.mSide = tile.mSide;
                bounds.mMinHeight = tile.mMinHeight;
                bounds.mMaxHeight = tile.mMaxHeight;
                bounds.mGeometricError = tile.mGeometricError;
                Lod::TileBakeSettings settings = mBase;
                settings.mLevel = mLoaded.mTiles[i].mId.mLevel;
                Lod::vertexStepLod(settings, mLods[i]);
            }
            mCoverage.squares.reserve(count);
            Log(Debug::Info)
                << "World LOD terrain tiles: " << count << " tiles of levels " << mPlan.mLevels.front() << " to "
                << (mSetup.mMaxLevel > 0 ? std::min(mSetup.mMaxLevel, mPlan.mLevels.back()) : mPlan.mLevels.back())
                << " loaded (layout version " << Lod::tileKeyLayoutVersion << "), threshold " << mSetup.mThreshold
                << " px, "
                << (useAlbedo ? "baked ground pictures from level 2 up" : "live layers (terrain maps are on)") << "; "
                << Lod::describeBytes(mStats.mTileDataBytes) << " of tile data held, "
                << (mSetup.mResidentBudgetBytes > 0 ? "a budget of " + Lod::describeBytes(mSetup.mResidentBudgetBytes)
                                                    : std::string("no budget"))
                << " for the drawn tiles.";
        }

        Terrain::Bounds boundsOf(std::size_t index) const
        {
            const Lod::TileId& id = mLoaded.mTiles[index].mId;
            std::int32_t cellX = 0;
            std::int32_t cellY = 0;
            Lod::tileOriginCell(id, cellX, cellY);
            Terrain::Bounds bounds;
            bounds.size = static_cast<float>(1u << id.mLevel);
            bounds.min = vsg::vec2(static_cast<float>(cellX), static_cast<float>(cellY));
            return bounds;
        }

        bool build(std::size_t index)
        {
            const Terrain::Bounds bounds = boundsOf(index);
            const auto lod = static_cast<std::uint8_t>(mLods[index]);
            Terrain::Builder::Batch batch = mBuilder->createBatch(bounds, lod);
            batch.leafGroup->addChild(mBuilder->createDraw(batch, bounds, lod, 0));
            // Task 0087: a new tile starts invisible and dithers in (cached batch data may last have held 1).
            if (fading())
                Terrain::Builder::setBatchFade(batch.data, 0.f);
            vsg::ref_ptr<vsgUtil::CompileOp> compile{ new vsgUtil::CompileOp(batch.root, mSetup.mCompile) };
            if (!compile->compile())
                return false;
            mRoot->addChild(batch.root);
            mNodes[index] = batch.root;
            mFadeStates[index] = Lod::TerrainFadeState{};
            // What this draw holds, for the planner; the level's mean becomes the estimate of tiles not built yet.
            const std::uint64_t bytes = batchResidentBytes(batch.data, mHasPicture[index]);
            mDrawBytes[index] = bytes;
            const std::size_t slot = std::min<std::size_t>(mLoaded.mTiles[index].mId.mLevel, levelSlots - 1);
            mLevelBytes[slot] += bytes;
            ++mLevelCount[slot];
            mBatches[index] = std::move(batch);
            mFlags[index] = 0;
            logSwap(index, Lod::TileSwapKind::New);
            return true;
        }

        // What building the tile is expected to hold: what it held when it was built before, else the level's mean.
        std::uint64_t estimateBytes(std::size_t index) const
        {
            if (mDrawBytes[index] > 0)
                return mDrawBytes[index];
            const std::size_t slot = std::min<std::size_t>(mLoaded.mTiles[index].mId.mLevel, levelSlots - 1);
            return mLevelCount[slot] > 0 ? mLevelBytes[slot] / mLevelCount[slot] : firstTileEstimate;
        }

        // One line per change of a tile's drawn state (task 0087, stage a): in the log at Verbose and, with
        // [Cells] load trace, as an event named lod.tile.<kind> with the level as its value, so that a pop in a video
        // can be matched to a swap. Called only when something changes, never per frame.
        void logSwap(std::size_t index, Lod::TileSwapKind kind) const
        {
            const Lod::TileId& id = mLoaded.mTiles[index].mId;
            Log(Debug::Verbose) << Lod::formatTileSwap(mFrame, id, kind);
            if (Misc::LoadTrace::enabled())
            {
                const std::int64_t now = Misc::LoadTrace::nowMicroseconds();
                Misc::LoadTrace::record(Lod::tileSwapTraceName(kind), now, now, id.mLevel);
            }
        }

        // The kind of swap when the tile at `index` stops being drawn, from why the selection no longer wants it.
        Lod::TileSwapKind removalKind(std::size_t index) const
        {
            switch (mStates[index].mChoice)
            {
                case Lod::TileChoice::Covered:
                    return Lod::TileSwapKind::Coarsened;
                case Lod::TileChoice::Live:
                    for (const std::uint32_t child : mChildren[index])
                    {
                        if (mNodes[child])
                            return Lod::TileSwapKind::Refined;
                    }
                    return Lod::TileSwapKind::ToLive;
                default:
                    return Lod::TileSwapKind::Removed;
            }
        }

        void remove(std::size_t index)
        {
            vsg::ref_ptr<vsg::Node> node = std::move(mNodes[index]);
            mNodes[index] = {};
            mBatches[index] = {};
            mFadeStates[index] = Lod::TerrainFadeState{};
            mFreed[index] = false;
            auto& children = mRoot->children;
            children.erase(std::remove(children.begin(), children.end(), node), children.end());
            mSetup.mCompile->detach(node);
            // The builder's cache still holds the draw's images (Terrain::Builder::dataCache): under a budget, prune it
            // once the detached draw has really gone, so that a freed tile frees its memory (task 0060 review, finding
            // 3). Without a budget nothing is pruned, as before the planner: a tile that comes back finds its data in
            // the cache (second review, finding 8).
            if (mSetup.mResidentBudgetBytes > 0)
                mPruneFrames = pruneFramesAfterRemove;
        }

        // Task 0087: tiles dither when the fade time is above 0; otherwise nothing of the fade code runs.
        bool fading() const { return mSetup.mFadeSeconds > 0.f; }

        // Is the tile drawn in full: has a draw and, with the fade, has finished fading in (a tile still fading in is
        // drawn over what it replaces, which must stay until it is solid)?
        bool drawnInFull(std::size_t index) const
        {
            return mNodes[index] != nullptr && (!fading() || Lod::terrainTileIsSolid(mFadeStates[index]));
        }

        // Is the tile that covers this one drawn (so that this one may go without a hole)?
        bool ancestorDrawn(std::size_t index) const
        {
            std::int32_t parent = mParents[index];
            while (parent >= 0)
            {
                const auto p = static_cast<std::size_t>(parent);
                if (mStates[p].mChoice == Lod::TileChoice::Tile)
                    return mNodes[p] != nullptr;
                parent = mParents[p];
            }
            return false;
        }

        bool liveDrawsSquare(std::size_t index, const Camera& camera) const
        {
            const Lod::TileBounds& bounds = mStates[index].mBounds;
            return Lod::squareWithinRange(
                camera.mEye.x, camera.mEye.y, bounds.mOriginX, bounds.mOriginY, bounds.mSide, camera.mPagingRange);
        }

        // May a drawn tile refined to finer ones (Live) go (task 0060, second review finding 1, third review finding
        // 2)? Yes when the live terrain draws its whole square; else by its chosen children (Lod::classifyRefinedChild,
        // Lod::refinedParentMayGo): it waits for a child that is coming (in view, wanted, not yet built), not for one
        // out of view (that is not wanted until it is seen, and waiting for it would draw the parent over its drawn
        // siblings indefinitely), and stays for good over a child that failed past the live range (`staysForGood`:
        // overlap rather than a hole). A child refined further and not drawn counts as drawn when it may go itself.
        bool refinedTileMayGo(std::size_t index, const Camera& camera, bool& staysForGood, int depth = 0) const
        {
            staysForGood = false;
            if (liveDrawsSquare(index, camera))
                return true;
            constexpr int maxDepth = 16;
            constexpr std::size_t maxChildren = 64;
            if (depth > maxDepth || mChildren[index].size() > maxChildren)
                return false;
            std::array<Lod::RefinedChild, maxChildren> children{};
            std::size_t count = 0;
            for (const std::uint32_t child : mChildren[index])
            {
                Lod::RefinedChild kind = Lod::RefinedChild::Drawn;
                if (mStates[child].mChoice == Lod::TileChoice::Tile)
                    kind = Lod::classifyRefinedChild(drawnInFull(child), liveDrawsSquare(child, camera), mFailed[child],
                        mStates[child].mVisible || (mHoldOffView && !liveDrawsSquare(child, camera)));
                else if (!drawnInFull(child))
                {
                    bool childStays = false;
                    if (!refinedTileMayGo(child, camera, childStays, depth + 1))
                        kind = childStays ? Lod::RefinedChild::Failed : Lod::RefinedChild::Coming;
                }
                children[count++] = kind;
                if (kind == Lod::RefinedChild::Failed)
                    staysForGood = true;
            }
            return Lod::refinedParentMayGo(std::span<const Lod::RefinedChild>(children.data(), count));
        }

        // Task 0088: the weakest fade of the four finer tiles that replace this one, when all four are built tiles that
        // are fading in or solid (so that together they cover its whole square); below 0 otherwise. Their fades are the
        // ones of the last frame, so the pair can double a pixel for a frame at worst, never leave one out.
        float replacementFade(std::size_t index) const
        {
            constexpr std::size_t childrenOfATile = 4;
            if (mChildren[index].size() != childrenOfATile)
                return -1.f;
            float weakest = 1.f;
            for (const std::uint32_t child : mChildren[index])
            {
                if (mNodes[child] == nullptr || mStates[child].mChoice != Lod::TileChoice::Tile)
                    return -1.f;
                const Lod::FadePhase phase = mFadeStates[child].mFade.mPhase;
                if (phase != Lod::FadePhase::FadingIn && phase != Lod::FadePhase::Solid)
                    return -1.f;
                weakest = std::min(weakest, mFadeStates[child].mFade.mFade);
            }
            return weakest;
        }

        // Task 0087: one frame of the fade machine (Lod::stepTerrainFades) in place of the removal loop of update().
        // A tile that appears dithers in over what drew its square, a replaced tile stays solid until what replaces it
        // is solid and then goes, a tile given to the live terrain dithers out over it. Returns whether a draw was
        // dropped or a tile started or stopped covering its square (the caller rebuilds the coverage).
        bool stepFades(const Camera& camera, bool keepRefinedTiles)
        {
            const std::size_t count = mNodes.size();
            for (std::size_t i = 0; i < count; ++i)
            {
                Lod::TerrainFadeInput& input = mFadeInputs[i];
                input.mBuilt = mNodes[i] != nullptr;
                input.mChoice = mStates[i].mChoice;
                input.mParent = mParents[i];
                if (mFreed[i])
                {
                    // Freed by the residency planner: the live terrain draws its square (only a replaceable tile is
                    // freed), so the tile dithers out over it whatever the selection says.
                    input.mChoice = Lod::TileChoice::Live;
                    input.mGate = Lod::RefinedGate::ToLive;
                    continue;
                }
                // Without map view a refined tile goes at once, as before; with it the tile waits for what replaces it.
                input.mGate = Lod::RefinedGate::ToLive;
                if (input.mBuilt && input.mChoice == Lod::TileChoice::Live && keepRefinedTiles
                    && !liveDrawsSquare(i, camera))
                {
                    bool staysForGood = false;
                    input.mGate = refinedTileMayGo(i, camera, staysForGood) ? Lod::RefinedGate::Covered
                                                                            : Lod::RefinedGate::Stay;
                    // Task 0088: waiting for four drawn finer tiles, the tile shows what the weakest of them drops.
                    input.mReplacementFade = replacementFade(i);
                }
            }
            mCoversBefore.resize(count);
            for (std::size_t i = 0; i < count; ++i)
                mCoversBefore[i] = coversSquare(i);
            Lod::stepTerrainFades(mFadeStates, mFadeInputs, mFadeEvents, mDeltaSeconds, mSetup.mFadeSeconds);
            bool changed = false;
            for (std::size_t i = 0; i < count; ++i)
            {
                switch (mFadeEvents[i])
                {
                    case Lod::TerrainFadeEvent::StartedLeaving:
                        logSwap(i, removalKind(i));
                        break;
                    case Lod::TerrainFadeEvent::Remove:
                        logSwap(i, removalKind(i));
                        remove(i);
                        changed = true;
                        break;
                    case Lod::TerrainFadeEvent::Finished:
                        remove(i);
                        changed = true;
                        break;
                    case Lod::TerrainFadeEvent::None:
                        break;
                }
                if (coversSquare(i) != static_cast<bool>(mCoversBefore[i]))
                    changed = true;
                if (mNodes[i])
                    Terrain::Builder::setBatchShare(
                        mBatches[i].data, mFadeStates[i].mFade.mFade, mFadeStates[i].mComplementOf);
            }
            return changed;
        }

        // Does the live terrain leave out this tile's square? Without the fade: whenever the tile is drawn. With it:
        // only while the tile is drawn in full (a tile dithering in or out has the live terrain, or the tile it
        // replaces, drawing beneath it).
        bool coversSquare(std::size_t index) const
        {
            return mNodes[index] != nullptr && (!fading() || mFadeStates[index].mCovers);
        }

        void rebuildCoverage()
        {
            mCoverage.squares.clear();
            for (std::size_t i = 0; i < mNodes.size(); ++i)
            {
                if (!coversSquare(i))
                    continue;
                Terrain::CoveredSquare square;
                square.bounds = boundsOf(i);
                square.vertexLod = mLods[i];
                mCoverage.squares.push_back(square);
            }
            ++mCoverage.version;
            // The same tiles as world-unit squares, for the cluster client's ground test.
            mGround.clear();
            for (std::size_t i = 0; i < mNodes.size(); ++i)
            {
                if (!coversSquare(i))
                    continue;
                const Lod::TileBounds& bounds = mStates[i].mBounds;
                mGround.push_back({ bounds.mOriginX, bounds.mOriginY, bounds.mSide });
            }
        }

        // A tile cannot stitch its edges to a coarser neighbour of the live terrain (those are split instead), but it
        // can to a coarser drawn tile: set each drawn tile's flags the way Paging does for live chunks.
        void updateStitching()
        {
            static const vsg::vec2 directions[4] = { { 0.f, 1.f }, { 1.f, 0.f }, { 0.f, -1.f }, { -1.f, 0.f } };
            for (std::size_t i = 0; i < mNodes.size(); ++i)
            {
                if (!mNodes[i])
                    continue;
                const Terrain::Bounds bounds = boundsOf(i);
                std::uint32_t flags = 0;
                for (std::uint32_t d = 0; d < 4; ++d)
                {
                    const vsg::vec2 point = bounds.center() + directions[d] * bounds.size;
                    for (std::size_t j = 0; j < mNodes.size(); ++j)
                    {
                        if (j == i || !mNodes[j])
                            continue;
                        const Terrain::Bounds other = boundsOf(j);
                        if (other.size > bounds.size && other.contains(point) && mLods[j] > mLods[i])
                        {
                            const std::uint32_t shift = 4 * d;
                            const std::uint32_t wanted
                                = std::max((mLods[j] - mLods[i]) << shift, flags & (15u << shift));
                            flags = (flags & ~(15u << shift)) | wanted;
                        }
                    }
                }
                if (flags == mFlags[i])
                    continue;
                const auto lod = static_cast<std::uint8_t>(mLods[i]);
                vsg::ref_ptr<vsg::Node> draw = mBuilder->createDraw(mBatches[i], bounds, lod, flags);
                vsg::ref_ptr<vsgUtil::CompileOp> compile{ new vsgUtil::CompileOp(draw, mSetup.mCompile) };
                if (!compile->compile())
                    continue;
                for (const auto& old : mBatches[i].leafGroup->children)
                    mSetup.mCompile->detach(old);
                mBatches[i].leafGroup->children = { draw };
                mFlags[i] = flags;
            }
        }

        Setup mSetup;
        Lod::TerrainBakePlan mPlan;
        Lod::TileBakeSettings mBase;

        std::unique_ptr<StorageAlbedoSource> mWorkerAlbedo;
        std::future<LoadResult> mFuture;
        LoadResult mLoaded;
        bool mReady = false;

        std::unique_ptr<BakedStorage> mStorage;
        std::unique_ptr<Terrain::Builder> mBuilder;
        std::vector<Lod::TileState> mStates;
        std::vector<std::int32_t> mParents;
        std::vector<std::vector<std::uint32_t>> mChildren; // the tiles whose nearest ancestor this one is
        std::vector<vsg::ref_ptr<vsg::Node>> mNodes;
        std::vector<Terrain::Builder::Batch> mBatches;
        std::vector<std::uint32_t> mFlags;
        std::vector<std::uint32_t> mLods;
        std::vector<bool> mFailed;
        // Task 0087: per tile, the fade machine's state, this frame's input and event (parallel to mNodes; used only
        // with a fade time above 0).
        std::vector<Lod::TerrainFadeState> mFadeStates;
        std::vector<Lod::TerrainFadeInput> mFadeInputs;
        std::vector<Lod::TerrainFadeEvent> mFadeEvents;
        // Task 0087: the residency planner freed this tile while it was wanted; it dithers out over the live terrain
        // (the planner counts it as leaving: its bytes are already gone from the committed total) and then goes.
        std::vector<char> mFreed;
        std::vector<char> mCoversBefore; // per frame: whether each tile covered its square before the step
        float mDeltaSeconds = 0; // the frame time of this update() call
        // Tiles past the live range are held out of view too (set by update() from the selection camera).
        bool mHoldOffView = false;
        // The residency planner (task 0060): its input and output are reused every frame.
        std::uint64_t mFrame = 0; // calls of update() with tiles in use, for the swap log lines (task 0087)
        std::vector<int> mCooldown; // frames before a tile the planner freed may be drawn again
        // What each tile's draw held when last built (batchResidentBytes); 0: never built.
        std::vector<std::uint64_t> mDrawBytes;
        std::vector<bool> mHasPicture; // the draw carries its own ground picture
        std::vector<std::uint64_t> mReleases; // per frame: bytes of drawn tiles that go once this one is drawn
        std::vector<std::uint32_t> mMissing; // per frame: per refined drawn tile, its chosen descendants not drawn
        std::vector<Lod::RefinementTile> mRefinement; // per frame: Lod::refinementReleases's input
        // Lod::squareReplaceable's state per tile: the live terrain draws the square (with hysteresis at the edge).
        std::vector<bool> mReplaceable;
        std::array<std::uint64_t, levelSlots> mLevelBytes{}; // sum of the bytes of the tiles built, per level
        std::array<std::uint32_t, levelSlots> mLevelCount{};
        int mPruneFrames = 0;
        bool mSharesLayers = false;
        std::vector<Lod::ResidencyItem> mItems;
        Lod::ResidencyPlan mResidencyPlan;
        bool mLoggedBudget = false;
        bool mLoggedOverBudget = false; // the last over-budget state logged
        vsg::ref_ptr<vsg::Group> mRoot;
        Terrain::Coverage mCoverage;
        std::vector<Lod::GroundSquare> mGround; // the drawn tiles in world units; rebuilt with mCoverage
        Stats mStats;
    };

    LodTerrain::LodTerrain(Setup setup)
        : mState(std::make_unique<State>(std::move(setup)))
    {
        mState->start();
    }

    LodTerrain::~LodTerrain()
    {
        // The worker reads the live storage: wait for it before anything goes.
        if (mState->mFuture.valid())
            mState->mFuture.wait();
    }

    vsg::ref_ptr<vsg::Group> LodTerrain::node() const
    {
        return mState->mRoot;
    }

    const std::vector<Lod::GroundSquare>& LodTerrain::drawnGround() const
    {
        return mState->mGround;
    }

    std::uint64_t LodTerrain::groundVersion() const
    {
        return mState->mCoverage.version;
    }

    Lod::LandExtent LodTerrain::landExtent() const
    {
        if (!mState->mReady || !mState->mLoaded.mUsable)
            return {};
        std::vector<Lod::TileId> ids;
        ids.reserve(mState->mLoaded.mTiles.size());
        for (const LoadedTile& tile : mState->mLoaded.mTiles)
            ids.push_back(tile.mId);
        return Lod::extentOfTiles(ids);
    }

    LodTerrain::Stats LodTerrain::stats() const
    {
        return mState->mStats;
    }

    void LodTerrain::setResidentBudget(std::uint64_t bytes)
    {
        mState->mSetup.mResidentBudgetBytes = bytes;
    }

    void LodTerrain::replaceArrayDescriptor(
        const vsg::Descriptor* old, const vsg::ref_ptr<vsg::Descriptor>& replacement)
    {
        if (mState->mBuilder)
            mState->mBuilder->replaceArrayDescriptor(old, replacement);
    }

    void LodTerrain::replaceBinds(
        const std::map<const vsg::BindDescriptorSet*, vsg::ref_ptr<vsg::BindDescriptorSet>>& replaced)
    {
        if (mState->mBuilder)
            mState->mBuilder->replaceBinds(replaced);
        for (auto& batch : mState->mBatches)
            for (auto& command : batch.data.stateCommands)
                if (const auto* bind = command ? command->cast<vsg::BindDescriptorSet>() : nullptr)
                    if (const auto found = replaced.find(bind); found != replaced.end())
                        command = found->second;
    }

    void LodTerrain::pruneCache()
    {
        if (mState->mBuilder)
            mState->mBuilder->pruneCache();
    }

    bool LodTerrain::sharesLayerArrays() const
    {
        return mState->mSharesLayers;
    }

    std::uint64_t LodTerrain::residentBudget() const
    {
        return mState->mSetup.mResidentBudgetBytes;
    }

    const Terrain::Coverage* LodTerrain::update(const Camera& camera)
    {
        State& state = *mState;
        if (!state.mReady)
        {
            if (!state.mFuture.valid() || state.mFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return nullptr;
            // Sharing the live layer arrays would block this thread on the live terrain's layer build: wait for it
            // to finish and adopt on a later update instead (the live terrain draws meanwhile).
            const Terrain::Builder* shareFrom = state.mSetup.mShareLayersFrom;
            if (!Terrain::mayAdoptTiles(true, shareFrom != nullptr, shareFrom == nullptr || shareFrom->layersReady()))
                return nullptr;
            state.adopt();
            state.mStats.mReady = true;
            state.mStats.mUsable = state.mLoaded.mUsable;
            state.mStats.mTiles = state.mLoaded.mTiles.size();
        }
        if (!state.mLoaded.mUsable)
            return nullptr;
        ++state.mFrame;

        Lod::SelectionCamera selection;
        selection.mX = camera.mEye.x;
        selection.mY = camera.mEye.y;
        selection.mZ = camera.mEye.z;
        selection.mForwardX = camera.mForward.x;
        selection.mForwardY = camera.mForward.y;
        selection.mForwardZ = camera.mForward.z;
        selection.mViewportHeight = camera.mViewportHeight;
        selection.mFovY = camera.mFovYDegrees * (3.14159265358979323846 / 180.0);
        selection.mAspect = camera.mAspect;
        selection.mViewDistance = camera.mViewDistance;
        // With map view the tiles reach past the live terrain, which leaves a finest tile's square past its range with
        // nothing to draw it: such a tile is drawn whatever its error (Lod::SelectionCamera::mLiveRange).
        if (camera.mViewDistance > camera.mPagingRange)
        {
            selection.mLiveRange = camera.mPagingRange;
            // And so does the ground out of view: a tile past the live range is chosen, coarse, whether or not it is in
            // view, so that turning the camera shows a coarse tile where nothing was drawn, and finer tiles then
            // replace it (the far-terrain turn gap, 2026-11-10).
            selection.mOffViewScale = Lod::offViewThresholdScale;
        }
        state.mHoldOffView = selection.mOffViewScale > 0;
        const Lod::SelectionResult result
            = Lod::selectTileTree(state.mStates, state.mParents, selection, state.mSetup.mThreshold);

        bool changed = false;
        // The residency planner decides which draws are built, and which wanted draws are freed for room (task 0060).
        // A tile the selection wants is built (by index with no budget, as before the planner; nearest first with
        // one) within the memory budget. A drawn tile the selection no longer wants is the business of the removal
        // loop below, exactly as before the planner: it waits until what replaces it is drawn, so to the planner it
        // is pinned. A wanted tile the budget cannot keep is freed only inside the live paging range, where the live
        // terrain draws its square: past it a freed tile would leave a hole, so it is not replaceable.
        const std::size_t tileCount = state.mStates.size();
        const std::uint64_t budget = state.mSetup.mResidentBudgetBytes;
        state.mItems.resize(tileCount);
        // A refined tile may stay over its drawn children only while the tiles reach past the live range (map view);
        // otherwise it goes at once, as before the planner (third review, finding 4).
        const bool keepRefinedTiles = camera.mViewDistance > camera.mPagingRange;
        if (budget > 0)
        {
            // What drawing a tile lets go (the planner subtracts it in admission and pressure, second review finding
            // 4; Lod::refinementReleases): a coarsening, the drawn tiles under it that its selection no longer
            // chooses; a refinement, a share of the drawn ancestor that goes once its chosen descendants are drawn,
            // none of one that stays for good over a failed child (third review, finding 2).
            state.mRefinement.resize(tileCount);
            for (std::size_t j = 0; j < tileCount; ++j)
            {
                Lod::RefinementTile& entry = state.mRefinement[j];
                entry.mParent = state.mParents[j];
                entry.mDrawBytes = state.mDrawBytes[j];
                entry.mDrawn = state.mNodes[j] != nullptr;
                entry.mChosen = state.mStates[j].mChoice == Lod::TileChoice::Tile;
                entry.mStays = false;
                if (keepRefinedTiles && entry.mDrawn && state.mStates[j].mChoice == Lod::TileChoice::Live)
                    state.refinedTileMayGo(j, camera, entry.mStays);
            }
            Lod::refinementReleases(state.mRefinement, state.mMissing, state.mReleases);
        }
        for (std::size_t i = 0; i < tileCount; ++i)
        {
            const Lod::TileState& tile = state.mStates[i];
            if (state.mCooldown[i] > 0)
                --state.mCooldown[i];
            const bool held = state.mNodes[i] != nullptr;
            const bool chosen = tile.mChoice == Lod::TileChoice::Tile && !state.mFailed[i];
            Lod::ResidencyItem& item = state.mItems[i];
            item = Lod::ResidencyItem{};
            item.mHeld = held;
            // A drawn tile stays wanted while the selection chooses it, seen or not; one that is not drawn is wanted
            // only when it is in view. The eviction cooldown is the planner's to apply: it holds back a replaceable
            // tile only, never one past the live range (third review, finding 1).
            // A tile past the live range has nothing else to draw its square (it is not replaceable): it is wanted
            // seen or not, so that it is already there when the camera turns (selection.mOffViewScale).
            const bool noFallback = selection.mOffViewScale > 0 && !state.liveDrawsSquare(i, camera);
            item.mWanted = chosen && (held || tile.mVisible || noFallback);
            item.mPinned = held && !item.mWanted;
            // A freed tile still dithering out (task 0087): its bytes are held but already counted as gone.
            item.mLeaving = held && state.mFreed[i] != 0;
            if (item.mLeaving)
            {
                item.mWanted = false;
                item.mPinned = false;
            }
            item.mCooldown = state.mCooldown[i];
            item.mBytes = held ? state.mDrawBytes[i] : state.estimateBytes(i);
            item.mReleasesBytes = budget > 0 ? state.mReleases[i] : 0;
            item.mPriority = static_cast<float>(Lod::distanceToTile(selection, tile.mBounds));
            // Past the live range nothing else draws the square: such a tile is never blocked or freed (the planner's
            // governing rule). The flag has hysteresis inside the range, so a camera at the edge does not flip it.
            state.mReplaceable[i] = Lod::squareReplaceable(state.mReplaceable[i], camera.mEye.x, camera.mEye.y,
                tile.mBounds.mOriginX, tile.mBounds.mOriginY, tile.mBounds.mSide, camera.mPagingRange);
            item.mReplaceable = state.mReplaceable[i];
        }
        Lod::ResidencyParams params;
        params.mBudgetBytes = budget;
        params.mKeepFrames = 0;
        params.mMaxLoadsInFlight = static_cast<std::uint32_t>(maxBuildsPerFrame);
        params.mMaxLoadsPerCall = static_cast<std::uint32_t>(maxBuildsPerFrame);
        params.mNearestFirst = budget > 0;
        Lod::planResidency(state.mItems, params, state.mResidencyPlan);
        const Lod::ResidencyPlan& plan = state.mResidencyPlan;
        state.mStats.mBlocked = plan.mBlocked;
        state.mStats.mCooling = plan.mCooling;
        if (plan.mBlocked > 0 && !state.mLoggedBudget)
        {
            state.mLoggedBudget = true;
            Log(Debug::Info) << "World LOD tiles: the memory budget of " << Lod::describeBytes(budget)
                             << " is reached: tiles inside the live range (" << static_cast<int>(camera.mPagingRange)
                             << " units) give way to the live terrain; tiles past it are drawn anyway.";
        }
        if (budget > 0 && plan.mOverBudget != state.mLoggedOverBudget)
        {
            // Once per change (second review, finding 9): an overrun the tiles with no fallback cause is not fixed with
            // holes, it is reported.
            state.mLoggedOverBudget = plan.mOverBudget;
            if (plan.mOverBudget)
                Log(Debug::Info) << "World LOD tiles: " << Lod::describeBytes(plan.mHeldAfter)
                                 << " held, over the budget of " << Lod::describeBytes(budget)
                                 << ": the tiles past the live range have nothing else to draw their ground.";
            else
                Log(Debug::Info) << "World LOD tiles: back within the budget of " << Lod::describeBytes(budget) << " ("
                                 << Lod::describeBytes(plan.mHeldAfter) << " held).";
        }
        for (const std::uint32_t index : plan.mFree)
        {
            if (!state.mNodes[index])
                continue;
            // Freed while still chosen: the live terrain draws its square, and it is not drawn again for a while.
            state.mCooldown[index] = 2 * evictedFrames;
            state.logSwap(index, Lod::TileSwapKind::Removed);
            if (state.fading())
            {
                // Task 0087: it dithers out over the live terrain (the next step starts it) and goes when finished.
                state.mFreed[index] = 1;
                continue;
            }
            state.remove(index);
            changed = true;
        }
        for (const std::uint32_t index : plan.mLoad)
        {
            if (state.build(index))
                changed = true;
            else
            {
                state.mFailed[index] = true;
                Log(Debug::Warning) << "World LOD tile " << index << " could not be compiled; the live terrain stays.";
            }
        }
        // Then the tiles that are no longer wanted, after the builds, as before the planner: a tile whose drawn
        // ancestor was built this frame goes in the same frame (no frame draws a parent over its children). A tile
        // refined to finer ones (Live) goes at once, as before, unless the tiles reach past the live range (map view):
        // then it goes once refinedTileMayGo says so (second review finding 1, third review findings 2 and 4).
        // With a fade time (task 0087) the fade machine decides instead, and a tile that goes dithers out.
        if (state.fading())
        {
            state.mDeltaSeconds = camera.mDeltaSeconds;
            if (state.stepFades(camera, keepRefinedTiles))
                changed = true;
        }
        else
        {
            for (std::size_t i = 0; i < tileCount; ++i)
            {
                if (!state.mNodes[i] || state.mStates[i].mChoice == Lod::TileChoice::Tile)
                    continue;
                if (state.mStates[i].mChoice == Lod::TileChoice::Covered && !state.ancestorDrawn(i))
                    continue;
                bool staysForGood = false;
                if (keepRefinedTiles && state.mStates[i].mChoice == Lod::TileChoice::Live
                    && !state.refinedTileMayGo(i, camera, staysForGood))
                    continue;
                state.logSwap(i, state.removalKind(i));
                state.remove(i);
                changed = true;
            }
        }
        if (state.mPruneFrames > 0)
        {
            --state.mPruneFrames;
            state.mBuilder->pruneCache();
        }
        std::uint64_t heldBytes = 0;
        for (std::size_t i = 0; i < tileCount; ++i)
        {
            if (state.mNodes[i])
                heldBytes += state.mDrawBytes[i];
        }
        state.mStats.mHeldBytes = heldBytes;
        if (changed)
        {
            state.rebuildCoverage();
            state.updateStitching();
        }

        state.mStats.mDrawn = state.mCoverage.squares.size();
        {
            std::size_t held = 0;
            for (std::size_t i = 0; i < tileCount; ++i)
                held += state.mNodes[i] != nullptr ? 1 : 0;
            state.mStats.mFading = held - std::min(held, state.mStats.mDrawn);
        }
        state.mStats.mLive = result.mLive;
        state.mStats.mSkipped = result.mSkipped;
        if (changed)
        {
            Log(Debug::Verbose) << "World LOD tiles: " << state.mStats.mDrawn << " drawn ("
                                << Lod::describeBytes(state.mStats.mHeldBytes) << "), " << result.mLive
                                << " visible tiles use the live terrain, " << result.mCovered << " covered, "
                                << result.mSkipped << " outside the view, " << result.mChanged
                                << " changed their choice.";
        }
        return &state.mCoverage;
    }
}
