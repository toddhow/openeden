#include "worldmodel.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <unordered_map>

#include <components/debug/debuglog.hpp>
#include <components/esm/defs.hpp>
#include <components/esm3/cellid.hpp>
#include <components/esm3/cellref.hpp>
#include <components/esm3/cellstate.hpp>
#include <components/esm3/esmreader.hpp>
#include <components/esm3/esmwriter.hpp>
#include <components/esm3/loadregn.hpp>
#include <components/esm4/loadwrld.hpp>
#include <components/misc/convert.hpp>
#include <components/misc/loadtrace.hpp>
#include <components/settings/values.hpp>

#include "../mwbase/world.hpp"
#include "../mwstate/loading.hpp"

#include "../mwbase/extensionmanager.hpp"

#include <components/worldmodel/store.hpp>

#include <openeden/game/cell_fog_source.hpp>
#include <openeden/game/world_water.hpp>

#include "cellstore.hpp"
#include "esmstore.hpp"
#include "neutralcell.hpp"
#include "neutralcellatmosphere.hpp"
#include "neutrallock.hpp"
#include "neutralstore.hpp"

#include "../mwbase/environment.hpp"
#include "../mwbase/luamanager.hpp"

namespace MWWorld
{
    namespace
    {
        const ESM::RefId draftCellId = ESM::RefId::index(ESM::REC_CSTA, 0);

        template <class T>
        CellStore& emplaceCellStore(ESM::RefId id, const T& cell, ESMStore& store, ESM::ReadersCache& readers,
            std::unordered_map<ESM::RefId, CellStore>& cells)
        {
            const auto [it, inserted] = cells.emplace(
                std::piecewise_construct, std::forward_as_tuple(id), std::forward_as_tuple(Cell(cell), store, readers));
            assert(inserted);
            return it->second;
        }

        CellStore* emplaceInteriorCellStore(std::string_view name, ESMStore& store, ESM::ReadersCache& readers,
            std::unordered_map<ESM::RefId, CellStore>& cells)
        {
            if (const ESM::Cell* cell = store.get<ESM::Cell>().search(name))
                return &emplaceCellStore(cell->mId, *cell, store, readers, cells);
            if (const ESM4::Cell* cell = store.get<ESM4::Cell>().searchCellName(name);
                cell != nullptr && !cell->isExterior())
            {
                return &emplaceCellStore(cell->mId, *cell, store, readers, cells);
            }

            return nullptr;
        }

        const ESM::Cell* createEsmCell(ESM::ExteriorCellLocation location, ESMStore& store)
        {
            ESM::Cell record = {};
            record.mData.mFlags = ESM::Cell::HasWater;
            record.mData.mX = location.mX;
            record.mData.mY = location.mY;
            record.updateId();
            return store.insert(record);
        }

        const ESM4::Cell* createEsm4Cell(ESM::ExteriorCellLocation location, ESMStore& store)
        {
            ESM4::Cell record = {};
            record.mParent = location.mWorldspace;
            record.mX = location.mX;
            record.mY = location.mY;
            return store.insert(record);
        }

        std::tuple<Cell, bool> createExteriorCell(ESM::ExteriorCellLocation location, ESMStore& store)
        {
            if (ESM::isEsm4Ext(location.mWorldspace))
            {
                if (store.get<ESM4::World>().search(location.mWorldspace) == nullptr)
                    throw std::runtime_error(
                        "Exterior ESM4 world is not found: " + location.mWorldspace.toDebugString());
                const ESM4::Cell* cell = store.get<ESM4::Cell>().searchExterior(location);
                bool created = cell == nullptr;
                if (created)
                    cell = createEsm4Cell(location, store);
                assert(cell != nullptr);
                return { MWWorld::Cell(*cell), created };
            }

            const ESM::Cell* cell = store.get<ESM::Cell>().search(location.mX, location.mY);
            bool created = cell == nullptr;
            if (created)
                cell = createEsmCell(location, store);
            assert(cell != nullptr);
            return { Cell(*cell), created };
        }

        std::optional<Cell> createCell(ESM::RefId id, const ESMStore& store)
        {
            if (const ESM4::Cell* cell = store.get<ESM4::Cell>().search(id))
                return Cell(*cell);

            if (const ESM::Cell* cell = store.get<ESM::Cell>().search(id))
                return Cell(*cell);
            return std::nullopt;
        }

        CellStore* getOrCreateExterior(const ESM::ExteriorCellLocation& location,
            std::map<ESM::ExteriorCellLocation, MWWorld::CellStore*>& exteriors, ESMStore& store,
            ESM::ReadersCache& readers, std::unordered_map<ESM::RefId, CellStore>& cells, bool triggerEvent)
        {
            if (const auto it = exteriors.find(location); it != exteriors.end())
            {
                assert(it->second != nullptr);
                return it->second;
            }
            auto [cell, created] = createExteriorCell(location, store);
            const ESM::RefId id = cell.getId();
            CellStore* const cellStore = &emplaceCellStore(id, std::move(cell), store, readers, cells);
            exteriors.emplace(location, cellStore);
            if (created && triggerEvent)
                MWBase::Environment::get().getLuaManager()->exteriorCreated(*cellStore);
            return cellStore;
        }
    }
}

MWWorld::CellStore& MWWorld::WorldModel::getOrInsertCellStore(const ESM::Cell& cell)
{
    const auto it = mCells.find(cell.mId);
    if (it != mCells.end())
        return it->second;
    return insertCellStore(cell);
}

MWWorld::CellStore& MWWorld::WorldModel::insertCellStore(const ESM::Cell& cell)
{
    CellStore& cellStore = emplaceCellStore(cell.mId, cell, mStore, mReaders, mCells);
    if (cell.mData.mFlags & ESM::Cell::Interior)
        mInteriors.emplace(cell.mName, &cellStore);
    else
        mExteriors.emplace(
            ESM::ExteriorCellLocation(cell.getGridX(), cell.getGridY(), ESM::Cell::sDefaultWorldspaceId), &cellStore);
    return cellStore;
}

void MWWorld::WorldModel::clear()
{
    mPtrRegistry.clear();
    mInteriors.clear();
    mExteriors.clear();
    mCells.clear();
    mNeutralCells.clear(); // after mCells: their Cells point into it
    mNeutralRelocations.clear(); // task 0286
    std::fill(mIdCache.begin(), mIdCache.end(), std::make_pair(ESM::RefId(), (MWWorld::CellStore*)nullptr));
    mIdCacheIndex = 0;
}

MWWorld::Ptr MWWorld::WorldModel::getPtrAndCache(const ESM::RefId& name, CellStore& cellStore)
{
    Ptr ptr = cellStore.getPtr(name);

    if (!ptr.isEmpty() && ptr.isInCell())
    {
        mIdCache[mIdCacheIndex].first = name;
        mIdCache[mIdCacheIndex].second = &cellStore;
        if (++mIdCacheIndex >= mIdCache.size())
            mIdCacheIndex = 0;
    }

    return ptr;
}

void MWWorld::WorldModel::writeCell(ESM::ESMWriter& writer, CellStore& cell) const
{
    if (cell.getState() != CellStore::State_Loaded)
        cell.load();

    ESM::CellState cellState;

    cell.saveState(cellState);

    writer.startRecord(ESM::REC_CSTA);

    writer.writeCellId(cellState.mId);
    cellState.save(writer);
    cell.writeFog(writer);
    cell.writeReferences(writer);
    writer.endRecord(ESM::REC_CSTA);
}

MWWorld::WorldModel::WorldModel(MWWorld::ESMStore& store, ESM::ReadersCache& readers)
    : mStore(store)
    , mReaders(readers)
    , mIdCache(Settings::cells().mPointersCacheSize, { ESM::RefId(), nullptr })
{
    mDraftCell.mId = draftCellId;
}

namespace MWWorld
{
    CellStore& WorldModel::getExterior(ESM::ExteriorCellLocation location, bool forceLoad) const
    {
        CellStore* cellStore = nullptr;
        if (!mNeutralWorldspaces.empty() && mNeutralWorldspaces.count(location.mWorldspace) != 0)
        {
            // Task 0125: an exterior of a game pack's neutral world.
            NeutralWorld::NeutralWorldStore* neutral
                = MWBase::Environment::get().getExtensionManager()->neutralWorldStore();
            if (neutral != nullptr)
                cellStore = findNeutralExterior(*neutral, location);
            if (cellStore == nullptr)
                throw std::runtime_error(
                    "Neutral exterior cell is not available: " + location.mWorldspace.toDebugString());
        }
        else
            cellStore = getOrCreateExterior(location, mExteriors, mStore, mReaders, mCells, true);

        if (forceLoad && cellStore->getState() != CellStore::State_Loaded)
            cellStore->load();

        return *cellStore;
    }

    NeutralWorldLookup WorldModel::findNeutralWorld(
        NeutralWorld::NeutralWorldStore& neutral, std::string_view editorId) const
    {
        NeutralWorldLookup result;
        for (const std::string& gameId : neutral.gameIds())
        {
            const openeden::sdk::game::WorldId world = neutral.findWorldByEditorId(gameId, editorId);
            if (world == openeden::sdk::game::kNoWorldId)
                continue;
            openeden::sdk::game::WorldSpaceInfo info;
            openeden::sdk::game::WorldCellSource* source = neutral.source(gameId);
            if (source == nullptr || !source->worldInfo(world, info))
            {
                result.mError = "the world '" + std::string(editorId) + "' of " + gameId
                    + " cannot be described by its game pack";
                return result;
            }
            const ESM::RefId worldspace = neutralWorldspaceId(gameId, world);
            if (worldspace.empty())
            {
                result.mError
                    = "the world '" + std::string(editorId) + "' of " + gameId + " cannot be carried by the engine";
                return result;
            }
            mNeutralWorldspaces.emplace(worldspace, NeutralWorldspace{ gameId, world });
            result.mGameId = gameId;
            result.mWorld = world;
            result.mWorldspace = worldspace;
            return result;
        }
        result.mError = "no world named '" + std::string(editorId) + "' in the loaded game";
        return result;
    }

    ESM::RefId WorldModel::registerNeutralWorldspaceText(
        NeutralWorld::NeutralWorldStore& neutral, std::string_view text) const
    {
        std::string gameId;
        openeden::sdk::game::WorldId world = openeden::sdk::game::kNoWorldId;
        if (!parseNeutralWorldspaceText(text, gameId, world))
            return ESM::RefId();
        openeden::sdk::game::WorldCellSource* source = neutral.source(gameId);
        openeden::sdk::game::WorldSpaceInfo info;
        if (source == nullptr || !source->worldInfo(world, info))
            return ESM::RefId();
        const ESM::RefId worldspace = neutralWorldspaceId(gameId, world);
        if (!worldspace.empty())
            mNeutralWorldspaces.emplace(worldspace, NeutralWorldspace{ gameId, world });
        return worldspace;
    }

    const NeutralWorldspace* WorldModel::neutralWorldspace(const ESM::RefId& worldspace) const
    {
        const auto it = mNeutralWorldspaces.find(worldspace);
        return it == mNeutralWorldspaces.end() ? nullptr : &it->second;
    }

    CellStore* WorldModel::findNeutralExterior(
        NeutralWorld::NeutralWorldStore& neutral, const ESM::ExteriorCellLocation& location) const
    {
        if (const auto known = mExteriors.find(location); known != mExteriors.end())
            return known->second;
        const NeutralWorldspace* world = neutralWorldspace(location.mWorldspace);
        if (world == nullptr)
            return nullptr;
        const std::string& gameId = world->mGameId;

        // The pack's cell for the square, or an empty cell when it has none (the world's edge, a square no plugin
        // lists).
        openeden::sdk::game::WorldCell empty;
        const openeden::sdk::game::WorldCell* cell = nullptr;
        ESM::RefId recordId;
        const openeden::sdk::game::WorldId packCell
            = neutral.findCellByGrid(gameId, world->mWorld, location.mX, location.mY);
        if (packCell != openeden::sdk::game::kNoWorldId)
        {
            std::string error;
            {
                Misc::LoadTrace::Scope trace("neutral.cell.build"); // task 0323: the pack's cell build
                cell = neutral.cell(gameId, packCell, error);
            }
            if (cell == nullptr)
                Log(Debug::Error) << "Neutral exterior (" << location.mX << ", " << location.mY << ") of " << gameId
                                  << " could not be built: " << error;
            else
                recordId = neutralCellRecordId(gameId, cell->id);
        }
        if (cell == nullptr)
        {
            empty.world = world->mWorld;
            empty.hasGrid = true;
            empty.gridX = location.mX;
            empty.gridY = location.mY;
            cell = &empty;
            recordId = neutralEmptyExteriorCellId(gameId, world->mWorld, location.mX, location.mY);
        }
        if (recordId.empty())
            return nullptr;

        CellStore* store = nullptr;
        if (const auto found = mCells.find(recordId); found != mCells.end())
            store = &found->second;
        else
        {
            Store<NeutralBase>& bases = mStore.getWritable<NeutralBase>();
            std::size_t refused = 0;
            for (const openeden::sdk::game::WorldObject& object : cell->objects)
                if (bases.addFromObject(gameId, object).mStatus == Store<NeutralBase>::Status::Refused)
                    ++refused;
            if (refused != 0)
                Log(Debug::Warning) << "Neutral exterior (" << location.mX << ", " << location.mY << "): " << refused
                                    << " objects have no usable base";
            mNeutralCells.push_back(
                makeNeutralExteriorCellRecord(recordId, neutralExteriorCellName(*cell), location.mX, location.mY));
            const ESM::Cell& record = mNeutralCells.back();
            // Task 0129: the water of the square, from the pack's optional CellWaterSource (also for an empty square:
            // the sea is there with no cell record at all).
            std::optional<float> water;
            std::optional<Render::WaterLook::Look> waterLook; // task 0403: the water type's look
            if (const auto* waterSource
                = dynamic_cast<const openeden::sdk::game::CellWaterSource*>(neutral.source(gameId)))
            {
                openeden::sdk::game::CellWater answer;
                if (waterSource->cellWater(world->mWorld, location.mX, location.mY, answer) && answer.present)
                {
                    water = answer.height;
                    if (answer.hasLook)
                        waterLook
                            = Render::WaterLook::Look{ answer.shallowColor, answer.deepColor, answer.murkDistance };
                }
            }
            Cell neutralCell(record, location.mWorldspace, water);
            neutralCell.setWaterLook(waterLook);
            const auto [it, inserted] = mCells.emplace(std::piecewise_construct, std::forward_as_tuple(recordId),
                std::forward_as_tuple(std::move(neutralCell), mStore, mReaders));
            if (!inserted)
                mNeutralCells.pop_back();
            else
            {
                it->second.setNeutralCell(gameId, *cell);
                if (water)
                    Log(Debug::Info) << "NWATER (" << location.mX << ", " << location.mY << ") water at " << *water;
            }
            store = &it->second;
        }
        mExteriors.emplace(location, store);
        return store;
    }

    namespace
    {
        // Task 0291: the pack's water for an interior cell (an optional interface of the registered source).
        std::optional<float> neutralInteriorWater(NeutralWorld::NeutralWorldStore& neutral, std::string_view gameId,
            const openeden::sdk::game::WorldCell& cell)
        {
            if (!cell.interior)
                return std::nullopt;
            const auto* source = dynamic_cast<const openeden::sdk::game::CellWaterSource*>(neutral.source(gameId));
            openeden::sdk::game::CellWater water;
            if (source == nullptr || !source->interiorWater(cell.id, water) || !water.present)
                return std::nullopt;
            return water.height;
        }
    }

    namespace
    {
        // Task 0355 (follow-up of stage d): the pack's fog power and maximum for an interior cell (an optional
        // interface of the registered source), made safe; nothing when the pack has none or the cell is linear.
        std::optional<NeutralFogCurve> neutralInteriorFogCurve(NeutralWorld::NeutralWorldStore& neutral,
            std::string_view gameId, const openeden::sdk::game::WorldCell& cell)
        {
            if (!cell.interior || !cell.lighting)
                return std::nullopt;
            auto* source = dynamic_cast<openeden::sdk::game::CellFogSource*>(neutral.source(gameId));
            double power = 1.0;
            double max = 1.0;
            if (source == nullptr || !source->fogCurveForCell(cell.id, power, max))
                return std::nullopt;
            const auto curve = neutralFogCurve(std::make_pair(power, max), Settings::game().mNeutralInteriorFog.get());
            Log(Debug::Info) << "NFOGCURVE " << cell.editorId << " data power " << power << " max " << max << " -> "
                             << (curve ? "power " + std::to_string(curve->power) + " max " + std::to_string(curve->max)
                                       : std::string("linear"));
            return curve;
        }
    }

    namespace
    {
        // Task 0362 item 1: the fog's far colour of an interior (0..1), when the pack has one and the setting is on.
        std::optional<std::array<float, 3>> neutralInteriorFogFar(NeutralWorld::NeutralWorldStore& neutral,
            std::string_view gameId, const openeden::sdk::game::WorldCell& cell)
        {
            if (!cell.interior || !cell.lighting || !Settings::game().mNeutralInteriorFog.get()
                || !Settings::game().mNeutralFogGradient.get())
                return std::nullopt;
            auto* source = dynamic_cast<openeden::sdk::game::CellFogSource*>(neutral.source(gameId));
            std::array<std::uint8_t, 3> bytes{};
            if (source == nullptr || !source->fogFarColorForCell(cell.id, bytes))
                return std::nullopt;
            Log(Debug::Info) << "NFOGFAR " << cell.editorId << " near colour " << int(cell.lighting->fogColor[0]) << ","
                             << int(cell.lighting->fogColor[1]) << "," << int(cell.lighting->fogColor[2])
                             << " far colour " << static_cast<int>(bytes[0]) << "," << static_cast<int>(bytes[1]) << ","
                             << static_cast<int>(bytes[2]);
            return std::array<float, 3>{ bytes[0] / 255.f, bytes[1] / 255.f, bytes[2] / 255.f };
        }
    }

    CellStore* WorldModel::emplaceNeutralCellStore(std::string_view gameId, const openeden::sdk::game::WorldCell& cell,
        std::string_view name, bool& reused, std::optional<float> interiorWater,
        std::optional<NeutralFogCurve> fogCurve, std::optional<std::array<float, 3>> fogFar) const
    {
        reused = false;
        // A cell built earlier, by either route, is the same store (the "come back" path).
        const ESM::RefId recordId = neutralCellRecordId(gameId, cell.id);
        if (const auto found = mCells.find(recordId); found != mCells.end())
        {
            reused = true;
            return &found->second;
        }

        // The base records first: the references of the cell point at them.
        Store<NeutralBase>& bases = mStore.getWritable<NeutralBase>();
        std::size_t refused = 0;
        std::size_t conflicts = 0;
        for (const openeden::sdk::game::WorldObject& object : cell.objects)
        {
            const auto result = bases.addFromObject(gameId, object);
            if (result.mStatus == Store<NeutralBase>::Status::Refused)
                ++refused;
            else if (result.mStatus == Store<NeutralBase>::Status::Conflict)
                ++conflicts;
        }
        if (refused != 0 || conflicts != 0)
            Log(Debug::Warning) << "Neutral cell '" << name << "': " << refused << " objects have no usable base, "
                                << conflicts << " describe a base differently from an earlier object";

        mNeutralCells.push_back(makeNeutralCellRecord(gameId, cell, interiorWater));
        const ESM::Cell& record = mNeutralCells.back();
        const auto [it, inserted] = mCells.emplace(std::piecewise_construct, std::forward_as_tuple(record.mId),
            std::forward_as_tuple(makeNeutralInteriorCell(record, cell, fogCurve, fogFar), mStore, mReaders));
        if (!inserted)
        {
            mNeutralCells.pop_back();
            return &it->second;
        }
        it->second.setNeutralCell(std::string(gameId), cell);
        return &it->second;
    }

    NeutralCellLookup WorldModel::findNeutralCell(
        NeutralWorld::NeutralWorldStore& neutral, std::string_view gameId, openeden::sdk::game::WorldId id) const
    {
        NeutralCellLookup result;
        std::string error;
        const bool knownGame = [&] {
            for (const std::string& known : neutral.gameIds())
                if (known == gameId)
                    return true;
            return false;
        }();
        if (!knownGame || id == openeden::sdk::game::kNoWorldId)
        {
            result.mError
                = !knownGame ? "no neutral world source for game '" + std::string(gameId) + "'" : "the cell id is none";
            return result;
        }
        const openeden::sdk::game::WorldCell* cell = neutral.cell(gameId, id, error);
        if (cell == nullptr)
        {
            result.mError = std::move(error);
            return result;
        }
        if (!cell->interior)
        {
            result.mStatus = NeutralCellStatus::Exterior;
            // Task 0125: an exterior of a world the pack can describe can be entered; the worldspace is registered.
            openeden::sdk::game::WorldSpaceInfo info;
            openeden::sdk::game::WorldCellSource* source = neutral.source(gameId);
            if (source != nullptr && cell->world != openeden::sdk::game::kNoWorldId
                && source->worldInfo(cell->world, info))
            {
                const ESM::RefId worldspace = neutralWorldspaceId(gameId, cell->world);
                if (!worldspace.empty())
                {
                    mNeutralWorldspaces.emplace(worldspace, NeutralWorldspace{ std::string(gameId), cell->world });
                    result.mWorldSupported = true;
                    result.mWorldspace = worldspace;
                    result.mHasGrid = cell->hasGrid;
                    result.mGridX = cell->gridX;
                    result.mGridY = cell->gridY;
                    return result;
                }
            }
            result.mError = "cell '" + cell->editorId + "' is an exterior of a world the game pack cannot describe";
            return result;
        }
        if (cell->editorId.empty())
        {
            // The scene finds an interior by its name, so a cell without one cannot be entered.
            result.mError = "the interior cell " + std::to_string(id) + " has no editor id";
            return result;
        }
        result.mStore = emplaceNeutralCellStore(gameId, *cell, cell->editorId, result.mReused,
            neutralInteriorWater(neutral, gameId, *cell), neutralInteriorFogCurve(neutral, gameId, *cell),
            neutralInteriorFogFar(neutral, gameId, *cell));
        result.mStatus = NeutralCellStatus::Found;
        // Register the store under its name, so that the lookup by name after the teleport finds this very store.
        mInteriors.emplace(cell->editorId, result.mStore);
        return result;
    }

    NeutralCellLookup WorldModel::findNeutralCell(std::string_view gameId, openeden::sdk::game::WorldId id) const
    {
        NeutralWorld::NeutralWorldStore* neutral
            = MWBase::Environment::get().getExtensionManager()->neutralWorldStore();
        if (neutral == nullptr)
        {
            NeutralCellLookup result;
            result.mError = "no neutral world is active";
            return result;
        }
        return findNeutralCell(*neutral, gameId, id);
    }

    CellStore* WorldModel::emplaceNeutralInteriorCellStore(std::string_view name) const
    {
        NeutralWorld::NeutralWorldStore* neutral
            = MWBase::Environment::get().getExtensionManager()->neutralWorldStore();
        if (neutral == nullptr)
            return nullptr;
        for (const std::string& gameId : neutral->gameIds())
        {
            const openeden::sdk::game::WorldId id = neutral->findCellByEditorId(gameId, name);
            if (id == openeden::sdk::game::kNoWorldId)
                continue;
            std::string error;
            const openeden::sdk::game::WorldCell* cell = neutral->cell(gameId, id, error);
            if (cell == nullptr)
            {
                Log(Debug::Error) << "Neutral cell '" << name << "' of " << gameId << " could not be built: " << error;
                continue;
            }
            if (!cell->interior)
            {
                Log(Debug::Error) << "Neutral cell '" << name << "' of " << gameId
                                  << " is an exterior; exterior neutral cells are not supported yet";
                return nullptr;
            }
            bool reused = false;
            return emplaceNeutralCellStore(gameId, *cell, name, reused, neutralInteriorWater(*neutral, gameId, *cell),
                neutralInteriorFogCurve(*neutral, gameId, *cell), neutralInteriorFogFar(*neutral, gameId, *cell));
        }
        return nullptr;
    }

    CellStore* WorldModel::findInterior(std::string_view name, bool forceLoad) const
    {
        const auto it = mInteriors.find(name);
        CellStore* cellStore = nullptr;

        if (it == mInteriors.end())
        {
            // A game pack's neutral cell wins over the engine's own (experimental) reading of the same plugins.
            cellStore = emplaceNeutralInteriorCellStore(name);
            if (cellStore == nullptr)
                cellStore = emplaceInteriorCellStore(name, mStore, mReaders, mCells);
            if (cellStore == nullptr)
                return cellStore;
            mInteriors.emplace(name, cellStore);
        }
        else
        {
            assert(it->second != nullptr);
            cellStore = it->second;
        }

        if (forceLoad && cellStore->getState() != CellStore::State_Loaded)
            cellStore->load();

        return cellStore;
    }

    CellStore& WorldModel::getInterior(std::string_view name, bool forceLoad) const
    {
        CellStore* const cellStore = findInterior(name, forceLoad);
        if (cellStore == nullptr)
            throw std::runtime_error("Interior cell is not found: '" + std::string(name) + "'");
        return *cellStore;
    }

    CellStore* WorldModel::findCell(ESM::RefId id, bool forceLoad) const
    {
        auto it = mCells.find(id);
        if (it != mCells.end())
        {
            CellStore& cellStore = it->second;
            if (forceLoad && cellStore.getState() != CellStore::State_Loaded)
                cellStore.load();
            return &cellStore;
        }

        if (id == draftCellId)
        {
            CellStore& cellStore = emplaceCellStore(id, Cell(mDraftCell), mStore, mReaders, mCells);
            cellStore.load();
            return &cellStore;
        }

        if (const auto* exteriorId = id.getIf<ESM::ESM3ExteriorCellRefId>())
            return &getExterior(
                ESM::ExteriorCellLocation(exteriorId->getX(), exteriorId->getY(), ESM::Cell::sDefaultWorldspaceId),
                forceLoad);

        std::optional<Cell> cell = createCell(id, mStore);
        if (!cell.has_value())
            return nullptr;

        CellStore& cellStore = emplaceCellStore(id, std::move(*cell), mStore, mReaders, mCells);

        if (cellStore.isExterior())
            mExteriors.emplace(ESM::ExteriorCellLocation(cellStore.getCell()->getGridX(),
                                   cellStore.getCell()->getGridY(), cellStore.getCell()->getWorldSpace()),
                &cellStore);
        else
            mInteriors.emplace(cellStore.getCell()->getNameId(), &cellStore);

        if (forceLoad && cellStore.getState() != CellStore::State_Loaded)
            cellStore.load();

        return &cellStore;
    }

    CellStore& WorldModel::getCell(ESM::RefId id, bool forceLoad) const
    {
        CellStore* const result = findCell(id, forceLoad);
        if (result == nullptr)
            throw std::runtime_error("Cell does not exist: " + id.toDebugString());
        return *result;
    }

    CellStore& WorldModel::getDraftCell() const
    {
        return getCell(draftCellId);
    }

    CellStore* WorldModel::findCell(std::string_view name, bool forceLoad) const
    {
        if (CellStore* const cellStore = findInterior(name, forceLoad))
            return cellStore;

        // try named exteriors
        const ESM::Cell* cell = nullptr;
        const Store<ESM::Cell>& cells = mStore.get<ESM::Cell>();
        const Store<ESM::GameSetting>& gmsts = mStore.get<ESM::GameSetting>();
        const Store<ESM::Region>& regions = mStore.get<ESM::Region>();
        static const std::string& defaultName = gmsts.find("sDefaultCellname")->mValue.getString();

        for (auto it = cells.extBegin(); it != cells.extEnd(); ++it)
        {
            std::string_view resolvedName = defaultName;
            if (!it->mName.empty())
                resolvedName = it->mName;
            else if (!it->mRegion.empty())
            {
                const ESM::Region* region = regions.search(it->mRegion);
                if (region != nullptr)
                    resolvedName = !region->mName.empty() ? region->mName : region->mId.getRefIdString();
            }

            if (Misc::StringUtils::ciEqual(resolvedName, name))
            {
                cell = &(*it);
                break;
            }
        }

        if (cell != nullptr)
            return &getExterior(
                ESM::ExteriorCellLocation(cell->getGridX(), cell->getGridY(), ESM::Cell::sDefaultWorldspaceId),
                forceLoad);

        if (const ESM4::Cell* cell4 = mStore.get<ESM4::Cell>().searchCellName(name);
            cell4 != nullptr && cell4->isExterior())
        {
            return &getExterior(cell4->getExteriorCellLocation(), forceLoad);
        }

        return nullptr;
    }

    CellStore& WorldModel::getCell(std::string_view name, bool forceLoad) const
    {
        CellStore* const result = findCell(name, forceLoad);
        if (result == nullptr)
            throw std::runtime_error(std::string("Can't find cell with name ") + std::string(name));
        return *result;
    }

    void WorldModel::registerPtr(const Ptr& ptr)
    {
        if (ptr.mRef == nullptr)
            throw std::logic_error("Ptr with nullptr mRef is not allowed to be registered");
        mPtrRegistry.insert(ptr);
        ptr.mRef->mWorldModel = this;
    }

    void WorldModel::deregisterLiveCellRef(LiveCellRefBase& ref) noexcept
    {
        mPtrRegistry.remove(ref);
        ref.mWorldModel = nullptr;
    }
}

MWWorld::Ptr MWWorld::WorldModel::getPtrByRefId(const ESM::RefId& name)
{
    for (const auto& [cachedId, cellStore] : mIdCache)
    {
        if (cachedId != name || cellStore == nullptr)
            continue;
        Ptr ptr = cellStore->getPtr(name);
        if (!ptr.isEmpty())
            return ptr;
    }

    // Then check cells that are already listed
    // Search in reverse, this is a workaround for an ambiguous chargen_plank reference in the vanilla game.
    // there is one at -22,16 and one at -2,-9, the latter should be used.
    for (auto iter = mExteriors.rbegin(); iter != mExteriors.rend(); ++iter)
    {
        Ptr ptr = getPtrAndCache(name, *iter->second);
        if (!ptr.isEmpty())
            return ptr;
    }

    for (auto iter = mInteriors.begin(); iter != mInteriors.end(); ++iter)
    {
        Ptr ptr = getPtrAndCache(name, *iter->second);
        if (!ptr.isEmpty())
            return ptr;
    }

    // Now try the other cells
    const MWWorld::Store<ESM::Cell>& cells = mStore.get<ESM::Cell>();

    for (auto iter = cells.extBegin(); iter != cells.extEnd(); ++iter)
    {
        if (mCells.contains(iter->mId))
            continue;

        Ptr ptr = getPtrAndCache(name, insertCellStore(*iter));

        if (!ptr.isEmpty())
            return ptr;
    }

    for (auto iter = cells.intBegin(); iter != cells.intEnd(); ++iter)
    {
        if (mCells.contains(iter->mId))
            continue;

        Ptr ptr = getPtrAndCache(name, insertCellStore(*iter));

        if (!ptr.isEmpty())
            return ptr;
    }

    // giving up
    return Ptr();
}

void MWWorld::WorldModel::getExteriorPtrs(const ESM::RefId& name, std::vector<MWWorld::Ptr>& out)
{
    const MWWorld::Store<ESM::Cell>& cells = mStore.get<ESM::Cell>();
    for (MWWorld::Store<ESM::Cell>::iterator iter = cells.extBegin(); iter != cells.extEnd(); ++iter)
    {
        CellStore& cellStore = getOrInsertCellStore(*iter);

        Ptr ptr = getPtrAndCache(name, cellStore);

        if (!ptr.isEmpty())
            out.push_back(ptr);
    }
}

std::vector<MWWorld::Ptr> MWWorld::WorldModel::getAll(const ESM::RefId& id)
{
    std::vector<Ptr> result;
    for (auto& [cellId, cellStore] : mCells)
    {
        if (cellStore.getState() == CellStore::State_Unloaded)
            cellStore.preload();
        if (cellStore.getState() == CellStore::State_Preloaded)
        {
            if (!cellStore.hasId(id))
                continue;
            cellStore.load();
        }
        cellStore.forEach([&](const Ptr& ptr) {
            if (ptr.getCellRef().getRefId() == id)
                result.push_back(ptr);
            return true;
        });
    }
    return result;
}

size_t MWWorld::WorldModel::countSavedGameRecords() const
{
    // A neutral cell is rebuilt from the game pack at every load; its changes go into the neutral record (task 0177)
    return std::count_if(mCells.begin(), mCells.end(),
        [this](const auto& v) { return v.second.hasState() && !isNeutralStore(v.second); });
}

void MWWorld::WorldModel::write(ESM::ESMWriter& writer, MWState::Loading& state) const
{
    for (auto& [id, cellStore] : mCells)
        if (cellStore.hasState() && !isNeutralStore(cellStore))
        {
            writeCell(writer, cellStore);
            state.advance();
        }
}

struct MWWorld::WorldModel::GetCellStoreCallback : public CellStore::GetCellStoreCallback
{
public:
    GetCellStoreCallback(WorldModel& worldModel)
        : mWorldModel(worldModel)
    {
    }

    WorldModel& mWorldModel;

    CellStore* getCellStore(const ESM::RefId& cellId) override
    {
        if (const auto* exteriorId = cellId.getIf<ESM::ESM3ExteriorCellRefId>())
        {
            ESM::ExteriorCellLocation location(exteriorId->getX(), exteriorId->getY(), ESM::Cell::sDefaultWorldspaceId);
            return getOrCreateExterior(
                location, mWorldModel.mExteriors, mWorldModel.mStore, mWorldModel.mReaders, mWorldModel.mCells, false);
        }
        return mWorldModel.findCell(cellId);
    }
};

bool MWWorld::WorldModel::readRecord(ESM::ESMReader& reader, uint32_t type)
{
    if (type == ESM::REC_CSTA)
    {
        ESM::CellState state;
        state.mId = reader.getCellId();

        GetCellStoreCallback callback(*this);

        CellStore* const cellStore = callback.getCellStore(state.mId);

        if (cellStore == nullptr)
        {
            Log(Debug::Warning) << "Dropping state for cell " << state.mId << " (cell no longer exists)";
            reader.skipRecord();
            return true;
        }

        state.load(reader);
        cellStore->loadState(state);

        if (state.mHasFogOfWar)
            cellStore->readFog(reader);

        if (cellStore->getState() != CellStore::State_Loaded)
            cellStore->load();

        cellStore->readReferences(reader, &callback);

        return true;
    }

    return false;
}

// Task 0177 (neutral world saves, stage N6). The neutral cells are rebuilt from the game pack at every load; a save
// keeps only what differs from the pack (neutralsave.hpp).
namespace MWWorld
{
    bool WorldModel::isNeutralStore(const CellStore& cell) const
    {
        if (cell.isNeutral())
            return true;
        // An empty exterior square of a neutral world has no pack cell but belongs to it all the same
        const Cell* record = cell.getCell();
        return record != nullptr && !mNeutralWorldspaces.empty() && record->isExterior()
            && mNeutralWorldspaces.count(record->getWorldSpace()) != 0;
    }

    NeutralSaveCellKey WorldModel::neutralSaveKey(const CellStore& cell) const
    {
        NeutralSaveCellKey key;
        const Cell* record = cell.getCell();
        if (record == nullptr)
            return key;
        if (const openeden::sdk::game::WorldCell* neutral = cell.neutralCell(); neutral != nullptr && neutral->interior)
        {
            key.mKind = NeutralSaveCellKey::Kind::Interior;
            key.mGameId = cell.neutralGameId();
            key.mCell = static_cast<std::uint32_t>(neutral->id);
            return key;
        }
        // An exterior, built from a pack cell or empty: its worldspace says which pack world it belongs to
        if (!record->isExterior())
            return key;
        const NeutralWorldspace* world = neutralWorldspace(record->getWorldSpace());
        if (world == nullptr)
            return key;
        key.mKind = NeutralSaveCellKey::Kind::Exterior;
        key.mGameId = world->mGameId;
        key.mWorld = static_cast<std::uint32_t>(world->mWorld);
        key.mX = record->getGridX();
        key.mY = record->getGridY();
        return key;
    }

    namespace
    {
        NeutralCreatedInfo createdInfoOf(const openeden::sdk::game::WorldObject& object)
        {
            NeutralCreatedInfo info;
            info.mBase = static_cast<std::uint32_t>(object.base);
            info.mKind = static_cast<std::uint8_t>(object.kind);
            info.mEditorId = object.baseEditorId;
            info.mModel = object.modelPath;
            info.mHasBounds = object.collision.hasBounds;
            if (info.mHasBounds)
            {
                info.mBoundsMin[0] = static_cast<float>(object.collision.boundsMin.x);
                info.mBoundsMin[1] = static_cast<float>(object.collision.boundsMin.y);
                info.mBoundsMin[2] = static_cast<float>(object.collision.boundsMin.z);
                info.mBoundsMax[0] = static_cast<float>(object.collision.boundsMax.x);
                info.mBoundsMax[1] = static_cast<float>(object.collision.boundsMax.y);
                info.mBoundsMax[2] = static_cast<float>(object.collision.boundsMax.z);
            }
            return info;
        }

        /// The object a created entry stands for: the base's description from the save, the transform from the saved
        /// angles (the state is then written over the reference exactly, so the quaternion's rounding does not matter).
        openeden::sdk::game::WorldObject createdObjectOf(std::string_view, const NeutralSavedObject& saved)
        {
            using namespace openeden::sdk::game;
            const NeutralCreatedInfo& info = *saved.mCreated;
            WorldObject object;
            object.id = saved.mPlacement;
            object.base = info.mBase;
            object.kind = static_cast<ObjectKind>(info.mKind);
            object.baseEditorId = info.mEditorId;
            object.modelPath = info.mModel;
            object.payload.handle = info.mBase;
            if (!info.mModel.empty())
                object.collision.source = CollisionSource::FromModel;
            else if (info.mHasBounds)
                object.collision.source = CollisionSource::Box;
            if (info.mHasBounds)
            {
                object.collision.hasBounds = true;
                object.collision.boundsMin = { info.mBoundsMin[0], info.mBoundsMin[1], info.mBoundsMin[2] };
                object.collision.boundsMax = { info.mBoundsMax[0], info.mBoundsMax[1], info.mBoundsMax[2] };
            }
            object.transform.position = { saved.mPos[0], saved.mPos[1], saved.mPos[2] };
            const vsg::dquat q = Misc::Convert::makeOsgQuat(saved.mRot);
            object.transform.rotation = { q.x, q.y, q.z, q.w };
            object.transform.scale = (saved.mFlags & NeutralSaveScaled) != 0 ? saved.mScale : 1.0;
            return object;
        }
    }

    void WorldModel::collectNeutralSave(NeutralSaveState& out, const CellStore* playerCell) const
    {
        out = {};
        if (playerCell != nullptr)
            out.mPlayerCell = neutralSaveKey(*playerCell);
        for (const auto& [id, store] : mCells)
        {
            if (!store.isNeutral() || store.getState() != CellStore::State_Loaded)
                continue;
            const NeutralSaveCellKey key = neutralSaveKey(store);
            if (key.mKind == NeutralSaveCellKey::Kind::None)
                continue;
            NeutralSavedCell saved;
            saved.mKey = key;
            // The pack's objects by placement id (the snapshot is not promised to be sorted by it)
            std::unordered_map<openeden::sdk::game::WorldId, const openeden::sdk::game::WorldObject*> packObjects;
            packObjects.reserve(store.neutralCell()->objects.size());
            for (const openeden::sdk::game::WorldObject& packObject : store.neutralCell()->objects)
                packObjects.emplace(packObject.id, &packObject);
            store.forEachNeutralRef([&](const LiveCellRef<NeutralBase>& live) {
                const auto placement = static_cast<openeden::sdk::game::WorldId>(live.mRef.getRefNum().mIndex);
                const auto packObject = packObjects.find(placement);
                const openeden::sdk::game::WorldObject* object
                    = packObject == packObjects.end() ? nullptr : packObject->second;
                if (object == nullptr)
                    return;
                if (store.isNeutralCreated(placement))
                {
                    // Task 0202: an object a script created is saved whole (a deleted one is left out)
                    if (live.mRef.getCount(false) == 0)
                        return;
                    // Task 0250: a summon or a raised corpse is made by the pack's magic and is not saved
                    if (object->kind == openeden::sdk::game::ObjectKind::Actor)
                        return;
                    NeutralObjectNow created;
                    created.mPosition = live.mData.getPosition();
                    created.mScale = live.mRef.getScale();
                    created.mEnabled = live.mData.isEnabled();
                    saved.mObjects.push_back(saveCreatedNeutralObject(
                        static_cast<std::uint32_t>(placement), createdInfoOf(*object), created));
                    return;
                }
                ESM::CellRef original;
                std::string error;
                if (!makeNeutralCellRef(store.neutralGameId(), *object, original, error))
                    return;
                NeutralObjectNow now;
                now.mPosition = live.mData.getPosition();
                now.mScale = live.mRef.getScale();
                now.mEnabled = live.mData.isEnabled();
                now.mDeleted = live.mRef.getCount(false) == 0;
                // A neutral actor walks by its pack's schedule and is placed again at every load: where it stands is
                // the actor system's (out of scope for this stage). That it was disabled, enabled or deleted is saved.
                if (object->kind == openeden::sdk::game::ObjectKind::Actor)
                {
                    now.mPosition = original.mPos;
                    now.mScale = original.mScale;
                }
                if (auto diff = diffNeutralObject(
                        static_cast<std::uint32_t>(placement), original, !object->initiallyDisabled, now))
                    saved.mObjects.push_back(*diff);
            });
            if (!saved.mObjects.empty())
                out.mCells.push_back(std::move(saved));
        }
        out.mUnlocked = neutralLockState().unlockedEntries();
        out.mKeys = neutralLockState().keyEntries();
        // Task 0286: placements moved into another cell, standing where they stand now
        out.mRelocations = mNeutralRelocations.collect();
        for (NeutralRelocation& moved : out.mRelocations)
        {
            const Ptr now = findLoadedNeutralObject(moved.mGameId, openeden::sdk::game::kNoWorldId,
                static_cast<openeden::sdk::game::WorldId>(moved.mPlacement));
            if (now.isEmpty())
                continue;
            const ESM::Position& at = now.getRefData().getPosition();
            for (int i = 0; i < 3; ++i)
            {
                if (std::isfinite(at.pos[i]) && std::isfinite(at.rot[i]))
                {
                    moved.mPos[i] = at.pos[i];
                    moved.mRot[i] = at.rot[i];
                }
            }
        }
        canonicaliseNeutralSave(out);
    }

    CellStore* WorldModel::findLoadedNeutralCell(
        std::string_view gameId, openeden::sdk::game::WorldId cell, const openeden::sdk::game::Vec3d& position) const
    {
        CellStore* byPosition = nullptr;
        for (auto& [id, store] : mCells)
        {
            if (!store.isNeutral() || store.getState() != CellStore::State_Loaded || store.neutralGameId() != gameId)
                continue;
            if (store.neutralCell() != nullptr && store.neutralCell()->id == cell)
                return &store;
            if (byPosition == nullptr && store.isExterior())
            {
                const ESM::ExteriorCellLocation where = ESM::positionToExteriorCellLocation(
                    static_cast<float>(position.x), static_cast<float>(position.y), store.getCell()->getWorldSpace());
                if (where.mX == store.getCell()->getGridX() && where.mY == store.getCell()->getGridY())
                    byPosition = &store;
            }
        }
        return byPosition;
    }

    LiveCellRef<NeutralBase>* WorldModel::addNeutralCreated(
        CellStore& cell, const openeden::sdk::game::WorldObject& object, bool startDisabled, std::string& error) const
    {
        error.clear();
        if (!cell.isNeutral())
        {
            error = "the cell is not a neutral cell";
            return nullptr;
        }
        Store<NeutralBase>& bases = mStore.getWritable<NeutralBase>();
        const auto result = bases.addFromObject(cell.neutralGameId(), object);
        if (result.mStatus == Store<NeutralBase>::Status::Refused)
        {
            error = result.mError;
            return nullptr;
        }
        if (result.mStatus == Store<NeutralBase>::Status::Conflict)
            Log(Debug::Warning) << result.mError;
        return cell.insertNeutralCreated(object, startDisabled, error);
    }

    Ptr WorldModel::findLoadedNeutralObject(
        std::string_view gameId, openeden::sdk::game::WorldId cell, openeden::sdk::game::WorldId placement) const
    {
        const auto inCell = [&](CellStore& store) -> Ptr {
            Ptr found;
            // Task 0286: the Ptr of the cell the placement stands in NOW (it may have been moved into another cell)
            store.forEachNeutralPtr([&](const Ptr& ptr) {
                if (found.isEmpty() && ptr.getCellRef().getRefNum().mIndex == placement)
                    found = ptr;
            });
            return found;
        };
        // the hinted cell first, then every other loaded neutral cell of the game, in a fixed order
        std::vector<CellStore*> candidates;
        for (auto& [id, store] : mCells)
        {
            if (!store.isNeutral() || store.getState() != CellStore::State_Loaded || store.neutralGameId() != gameId)
                continue;
            if (store.neutralCell() != nullptr && store.neutralCell()->id == cell)
                candidates.insert(candidates.begin(), &store);
            else
                candidates.push_back(&store);
        }
        for (CellStore* store : candidates)
        {
            const Ptr found = inCell(*store);
            if (!found.isEmpty())
                return found;
        }
        return Ptr();
    }

    CellStore* WorldModel::findNeutralSaveCell(
        NeutralWorld::NeutralWorldStore& neutral, const NeutralSaveCellKey& key, std::string& error) const
    {
        error.clear();
        try
        {
            if (key.mKind == NeutralSaveCellKey::Kind::Interior)
            {
                const NeutralCellLookup found
                    = findNeutralCell(neutral, key.mGameId, static_cast<openeden::sdk::game::WorldId>(key.mCell));
                if (found.mStatus != NeutralCellStatus::Found || found.mStore == nullptr)
                {
                    error = "the interior cell " + std::to_string(key.mCell) + " of '" + key.mGameId
                        + "' is not in the loaded game: " + found.mError;
                    return nullptr;
                }
                return found.mStore;
            }
            if (key.mKind == NeutralSaveCellKey::Kind::Exterior)
            {
                const auto world = static_cast<openeden::sdk::game::WorldId>(key.mWorld);
                openeden::sdk::game::WorldSpaceInfo info;
                openeden::sdk::game::WorldCellSource* source = neutral.source(key.mGameId);
                if (source == nullptr || !source->worldInfo(world, info))
                {
                    error = "the world " + std::to_string(key.mWorld) + " of '" + key.mGameId
                        + "' is not in the loaded game";
                    return nullptr;
                }
                const ESM::RefId worldspace = neutralWorldspaceId(key.mGameId, world);
                if (worldspace.empty())
                {
                    error = "the world " + std::to_string(key.mWorld) + " of '" + key.mGameId + "' cannot be carried";
                    return nullptr;
                }
                mNeutralWorldspaces.emplace(worldspace, NeutralWorldspace{ key.mGameId, world });
                return &getExterior(ESM::ExteriorCellLocation(key.mX, key.mY, worldspace));
            }
        }
        catch (const std::exception& e)
        {
            error = e.what();
            return nullptr;
        }
        error = "the save names no cell";
        return nullptr;
    }

    WorldModel::NeutralSaveRestore WorldModel::restoreNeutralSave(
        const NeutralSaveState& state, NeutralWorld::NeutralWorldStore& neutral) const
    {
        NeutralSaveRestore result;

        // The session's locks and keys come back first: a cell built below may consult them
        neutralLockState().clear();
        for (const auto& [game, key] : state.mKeys)
            neutralLockState().giveKey(game, static_cast<openeden::sdk::game::WorldId>(key));
        for (const auto& [game, placement] : state.mUnlocked)
            neutralLockState().unlock(game, static_cast<openeden::sdk::game::WorldId>(placement));

        for (const NeutralSavedCell& saved : state.mCells)
        {
            std::string error;
            CellStore* cell = findNeutralSaveCell(neutral, saved.mKey, error);
            if (cell == nullptr)
            {
                result.mWarnings.push_back("Dropping the saved changes of a cell: " + error);
                continue;
            }
            if (cell->getState() != CellStore::State_Loaded)
                cell->load();
            ++result.mCells;
            std::map<std::uint32_t, LiveCellRef<NeutralBase>*> byPlacement;
            cell->forEachNeutralRefMutable(
                [&](LiveCellRef<NeutralBase>& live) { byPlacement.emplace(live.mRef.getRefNum().mIndex, &live); });
            for (const NeutralSavedObject& object : saved.mObjects)
            {
                LiveCellRef<NeutralBase>* created = nullptr;
                if ((object.mFlags & NeutralSaveCreated) != 0)
                {
                    // Task 0202: an object a script created is made again from what the save says of its base
                    std::string createError;
                    created
                        = addNeutralCreated(*cell, createdObjectOf(cell->neutralGameId(), object), false, createError);
                    if (created == nullptr)
                    {
                        result.mWarnings.push_back("Dropping a created object: " + createError);
                        ++result.mMissing;
                        continue;
                    }
                    ++result.mCreated;
                }
                const auto found = byPlacement.find(object.mPlacement);
                if (created == nullptr && found == byPlacement.end())
                {
                    ++result.mMissing;
                    continue;
                }
                LiveCellRef<NeutralBase>& live = created != nullptr ? *created : *found->second;
                NeutralObjectNow now;
                now.mPosition = live.mData.getPosition();
                now.mScale = live.mRef.getScale();
                now.mEnabled = live.mData.isEnabled();
                now.mDeleted = live.mRef.getCount(false) == 0;
                applyNeutralSavedObject(object, now);
                live.mData.setPosition(now.mPosition);
                live.mRef.setScale(now.mScale);
                if (now.mEnabled)
                    live.mData.enable();
                else
                    live.mData.disable();
                if (now.mDeleted)
                    live.mRef.setCount(0);
                ++result.mObjects;
            }
        }

        // Task 0286: placements that were moved into another cell go there again, before the player's cell is entered
        mNeutralRelocations.clear();
        for (const NeutralRelocation& moved : state.mRelocations)
        {
            std::string error;
            CellStore* origin = findNeutralSaveCell(neutral, moved.mOrigin, error);
            CellStore* destination
                = origin != nullptr ? findNeutralSaveCell(neutral, moved.mDestination, error) : nullptr;
            if (origin == nullptr || destination == nullptr)
            {
                result.mWarnings.push_back("Dropping a moved placement: " + error);
                ++result.mMissing;
                continue;
            }
            if (origin->getState() != CellStore::State_Loaded)
                origin->load();
            if (destination->getState() != CellStore::State_Loaded)
                destination->load();
            Ptr ptr;
            origin->forEachNeutralRefMutable([&](LiveCellRef<NeutralBase>& live) {
                if (ptr.isEmpty() && live.mRef.getRefNum().mIndex == moved.mPlacement)
                    ptr = Ptr(&live, origin);
            });
            if (ptr.isEmpty() || origin == destination)
            {
                result.mWarnings.push_back(
                    "Dropping a moved placement: " + std::to_string(moved.mPlacement) + " is not in its cell");
                ++result.mMissing;
                continue;
            }
            const Ptr placed = origin->moveTo(ptr, destination);
            ESM::Position at = placed.getRefData().getPosition();
            for (int i = 0; i < 3; ++i)
            {
                at.pos[i] = moved.mPos[i];
                at.rot[i] = moved.mRot[i];
            }
            placed.getRefData().setPosition(at);
            mNeutralRelocations.note(
                moved.mGameId, moved.mPlacement, moved.mOrigin, moved.mDestination, moved.mPos, moved.mRot);
            ++result.mRelocated;
        }

        if (state.mPlayerCell.mKind != NeutralSaveCellKey::Kind::None)
        {
            result.mPlayerCell = findNeutralSaveCell(neutral, state.mPlayerCell, result.mError);
            if (result.mPlayerCell != nullptr && result.mPlayerCell->getState() != CellStore::State_Loaded)
                result.mPlayerCell->load();
        }
        else
            result.mError = "the save has no player cell";
        return result;
    }

    Ptr WorldModel::findNeutralObjectForMove(NeutralWorld::NeutralWorldStore& neutral, std::string_view gameId,
        openeden::sdk::game::WorldId cell, openeden::sdk::game::WorldId placement,
        const openeden::sdk::game::Vec3d* from) const
    {
        Ptr loaded = findLoadedNeutralObject(gameId, cell, placement);
        if (!loaded.isEmpty())
            return loaded;
        // Not in a loaded cell: build the cell the pack says it stands in (resident, never active) and look there
        CellStore* store = nullptr;
        try
        {
            if (cell != openeden::sdk::game::kNoWorldId)
            {
                const NeutralCellLookup found = findNeutralCell(neutral, gameId, cell);
                if (found.mStatus == NeutralCellStatus::Found)
                    store = found.mStore;
                else if (found.mStatus == NeutralCellStatus::Exterior && found.mWorldSupported)
                {
                    // where the placement stands decides (a persistent cell reports the grid (0, 0)); no place: the
                    // grid
                    if (from != nullptr)
                        store = findNeutralExterior(neutral,
                            ESM::positionToExteriorCellLocation(
                                static_cast<float>(from->x), static_cast<float>(from->y), found.mWorldspace));
                    else if (found.mHasGrid)
                        store = findNeutralExterior(
                            neutral, ESM::ExteriorCellLocation(found.mGridX, found.mGridY, found.mWorldspace));
                }
            }
            if (store == nullptr && from != nullptr)
            {
                // a persistent reference of a world: the square of its position, in the world of any neutral
                // exterior of the game that is already known
                for (const auto& [id, known] : mCells)
                {
                    if (known.isNeutral() && known.neutralGameId() == gameId && known.isExterior())
                    {
                        store = findNeutralExterior(neutral,
                            ESM::positionToExteriorCellLocation(static_cast<float>(from->x),
                                static_cast<float>(from->y), known.getCell()->getWorldSpace()));
                        break;
                    }
                }
            }
        }
        catch (const std::exception& e)
        {
            Log(Debug::Warning) << "Neutral move: the cell of the placement " << placement
                                << " cannot be built: " << e.what();
            return Ptr();
        }
        if (store == nullptr)
            return Ptr();
        if (store->getState() != CellStore::State_Loaded)
            store->load();
        Ptr found;
        store->forEachNeutralPtr([&](const Ptr& ptr) {
            if (found.isEmpty() && ptr.getCellRef().getRefNum().mIndex == placement)
                found = ptr;
        });
        if (found.isEmpty())
            Log(Debug::Info) << "Neutral move: the placement " << placement << " is not in the cell "
                             << store->getCell()->getNameId() << " (" << store->getCell()->getGridX() << ", "
                             << store->getCell()->getGridY() << ") the pack's cell " << cell << " leads to"
                             << (from != nullptr ? " (from given)" : " (no from)");
        return found;
    }

    CellStore* WorldModel::resolveNeutralDestination(NeutralWorld::NeutralWorldStore& neutral, std::string_view gameId,
        openeden::sdk::game::WorldId cell, const openeden::sdk::game::Vec3d& position, const CellStore* source,
        std::string& error) const
    {
        error.clear();
        try
        {
            CellStore* store = nullptr;
            if (cell != openeden::sdk::game::kNoWorldId)
            {
                const NeutralCellLookup found = findNeutralCell(neutral, gameId, cell);
                if (found.mStatus == NeutralCellStatus::Found)
                    store = found.mStore;
                else if (found.mStatus == NeutralCellStatus::Exterior && found.mWorldSupported)
                {
                    // The position decides: a world's persistent cell reports the grid (0, 0), and for any other
                    // exterior the position lies in its own square anyway
                    const ESM::ExteriorCellLocation where = ESM::positionToExteriorCellLocation(
                        static_cast<float>(position.x), static_cast<float>(position.y), found.mWorldspace);
                    store = findNeutralExterior(neutral, where);
                }
                else
                {
                    error = found.mError.empty() ? "the cell is an exterior of a world the engine cannot carry"
                                                 : found.mError;
                    return nullptr;
                }
            }
            else if (source != nullptr && source->isNeutral() && source->isExterior())
            {
                const ESM::RefId worldspace = source->getCell()->getWorldSpace();
                store = findNeutralExterior(neutral,
                    ESM::positionToExteriorCellLocation(
                        static_cast<float>(position.x), static_cast<float>(position.y), worldspace));
            }
            if (store == nullptr)
            {
                error = "no destination cell for the move";
                return nullptr;
            }
            if (store->getState() != CellStore::State_Loaded)
                store->load();
            return store;
        }
        catch (const std::exception& e)
        {
            error = e.what();
            return nullptr;
        }
    }

    bool WorldModel::noteNeutralRelocation(const std::string& gameId, openeden::sdk::game::WorldId placement,
        const CellStore& before, const CellStore& after, const ESM::Position& where)
    {
        const NeutralSaveCellKey from = neutralSaveKey(before);
        const NeutralSaveCellKey to = neutralSaveKey(after);
        if (from.mKind == NeutralSaveCellKey::Kind::None || to.mKind == NeutralSaveCellKey::Kind::None)
            return false;
        return mNeutralRelocations.note(gameId, static_cast<std::uint32_t>(placement), from, to, where.pos, where.rot);
    }
}
