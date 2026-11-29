#include "extensionhost.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <system_error>

#include <components/debug/debugging.hpp>
#include <components/debug/debuglog.hpp>
#include <components/extension/dependency_resolver.hpp>
#include <components/extension/game_conventions.hpp>
#include <components/extension/session_content.hpp>
#include <components/gamesession/gamesession.hpp>
#include <components/misc/constants.hpp>
#include <components/misc/gameconventions.hpp>
#include <components/settings/values.hpp>

#include "extensionworld.hpp"
#include "mwbase/environment.hpp"
#include "mwbase/rotationflags.hpp"
#include "mwbase/statemanager.hpp"
#include "mwbase/world.hpp"
#include "mwphysics/physicssystem.hpp"
#include "mwrender/skyrimsequence.hpp"
#include "mwrender/transparency.hpp"
#include "mwworld/cellstore.hpp"
#include "mwworld/craftingrules.hpp"
#include "mwworld/gamerules.hpp"
#include "mwworld/neutralcell.hpp"
#include "mwworld/neutralsave.hpp"
#include "mwworld/neutralstore.hpp"
#include "mwworld/ptr.hpp"
#include "mwworld/worldmodel.hpp"
#include <components/extension/extension_loader.hpp>
#include <components/mwanimation/context.hpp>

#include <openeden/game/game_rules.hpp>
#include <openeden/logging.hpp>
#include <openeden/pack_kind.hpp>

namespace OMW
{
    namespace
    {
        constexpr std::string_view kEngineLogSource = "engine";

        // Events held while no game runs. An extension publishing every frame at the main menu must not grow without
        // end.
        constexpr std::size_t kMaxPendingLuaEvents = 1024;

        // True on a thread while a line crosses between the extension and engine logs, in either direction. The engine
        // listener runs under Log's lock, so an extension sink that logs while receiving an engine line must not reach
        // Log again: that line is dropped. And an extension's line written to the engine log must not come back to the
        // sinks.
        thread_local bool sCrossingLogs = false;

        struct CrossingLogs
        {
            CrossingLogs() { sCrossingLogs = true; }
            ~CrossingLogs() { sCrossingLogs = false; }
        };

        Debug::Level toDebugLevel(openeden::sdk::LogLevel level)
        {
            switch (level)
            {
                case openeden::sdk::LogLevel::Trace:
                    return Debug::Debug; // The engine's most detailed level, above Verbose
                case openeden::sdk::LogLevel::Debug:
                    return Debug::Verbose;
                case openeden::sdk::LogLevel::Info:
                    return Debug::Info;
                case openeden::sdk::LogLevel::Warning:
                    return Debug::Warning;
                case openeden::sdk::LogLevel::Error:
                case openeden::sdk::LogLevel::Fatal:
                    return Debug::Error;
            }
            return Debug::Info;
        }

        openeden::sdk::LogLevel toExtensionLevel(Debug::Level level)
        {
            switch (level)
            {
                case Debug::Error:
                    return openeden::sdk::LogLevel::Error;
                case Debug::Warning:
                    return openeden::sdk::LogLevel::Warning;
                case Debug::Info:
                    return openeden::sdk::LogLevel::Info;
                case Debug::Verbose:
                    return openeden::sdk::LogLevel::Debug;
                default:
                    return openeden::sdk::LogLevel::Trace;
            }
        }

        // Extension log lines to the engine log. formattedMessage already has the [extensionId] prefix.
        class EngineLogSink final : public openeden::sdk::LogSink
        {
        public:
            void log(
                std::string_view extensionId, openeden::sdk::LogLevel level, std::string_view formattedMessage) override
            {
                if (extensionId == kEngineLogSource || sCrossingLogs)
                    return;
                const CrossingLogs crossing;
                Log(toDebugLevel(level)) << formattedMessage;
            }
        };
    }

    // Engine log lines to the extensions' sinks. Debug's listener can run on any thread and outlives this host, so it
    // holds this object, not the host. The link is cut under the lock before extension libraries unload, which waits
    // for a line in flight. Nothing under the lock reaches Log, because sCrossingLogs stops it, so the lock order is
    // safe.
    struct ExtensionHost::LogBridge
    {
        std::mutex mMutex;
        openeden::extension::LoggingServiceImpl* mService = nullptr;

        void forward(Debug::Level level, std::string_view message)
        {
            if (sCrossingLogs)
                return;
            while (!message.empty() && (message.back() == '\n' || message.back() == '\r'))
                message.remove_suffix(1);
            const CrossingLogs crossing;
            const std::lock_guard lock(mMutex);
            if (mService != nullptr)
                mService->dispatch(kEngineLogSource, toExtensionLevel(level), message);
        }
    };

    ExtensionHost::ExtensionHost(const Config& config)
        : mLifecycle(mHost)
    {
        mNeutralSaves = config.neutralSaves;
        namespace extension = openeden::extension;

        mHost.settingsService().useEngineSettings();

        // The neutral world store (task 0103, stage N3a-1). Built only when [Game] neutral world asks for it; with it
        // off the service is told nobody reads sources, a pack does not register, and nothing else is made.
        if (config.neutralWorld)
        {
            mNeutralWorldStore = std::make_unique<NeutralWorld::NeutralWorldStore>();
            mStoreListener = std::make_unique<GameSession::StoreListener>(*mNeutralWorldStore);
            mHost.worldSources().setListener(mStoreListener.get());
            mHost.worldSources().setConsumerEnabled(true);
            // Task 0289: how long a placed object's animation takes (a script waits for its end). Main thread.
            mHost.worldSources().setAnimationSeconds(
                [](std::string_view gameId, openeden::sdk::game::WorldId cell, openeden::sdk::game::WorldId placement,
                    std::string_view event) -> float {
                    if (!MWBase::Environment::exists())
                        return 0.f;
                    MWWorld::WorldModel* const model = MWBase::Environment::get().getWorldModel();
                    MWBase::World* const world = MWBase::Environment::get().getWorld();
                    if (model == nullptr || world == nullptr)
                        return 0.f;
                    const MWWorld::Ptr ptr = model->findLoadedNeutralObject(std::string(gameId), cell, placement);
                    if (ptr.isEmpty())
                        return 0.f;
                    MWAnim::Object* const object = world->getAnimation(ptr);
                    const MWRender::SkyrimSequence::Instance* const instance
                        = object != nullptr ? MWRender::SkyrimSequence::findInstance(object->keepAlive) : nullptr;
                    return instance != nullptr ? instance->secondsOf(event) : 0.f;
                });
        }

        std::vector<extension::ExtensionLoadError> errors;
        const std::vector<extension::DiscoveredExtension> discovered
            = extension::discoverExtensionDirectories(config.searchDirs, &errors);

        // The session's rules are shared with Eden Studio (task 0173, stage b): components/gamesession
        const GameSession::Rules rules{ config.enabled, config.gamePackId };
        const auto isEnabled = [&](const std::string& id) { return GameSession::isEnabled(rules, id); };

        // A broken manifest has no reliable ID to check against the enable list, so it is always reported
        for (const extension::ExtensionLoadError& error : errors)
        {
            Log(Debug::Error) << "Extension '" << error.extensionId << "' failed at " << error.stage << ": "
                              << error.message;
            // Only if asked for: a broken folder the player did not enable is no reason for a message every run
            if (isEnabled(error.extensionId))
                mLoadFailures.push_back(error.extensionId + ": " + error.message);
        }

        std::vector<extension::ExtensionManifest> loadedManifests;
        std::map<std::string, std::filesystem::path> loadedData;

        std::set<std::string> seen;
        const std::vector<GameSession::ItemVerdict> verdicts = GameSession::classify(discovered, rules);
        for (std::size_t index = 0; index < discovered.size(); ++index)
        {
            const extension::DiscoveredExtension& item = discovered[index];
            const std::string& id = item.manifest.id;
            seen.insert(id);
            const GameSession::ItemVerdict& verdict = verdicts[index];
            if (verdict.mVerdict == GameSession::Verdict::Duplicate)
            {
                Log(Debug::Warning) << "Extension '" << id << "' in " << item.directory
                                    << " ignored: found earlier in another extension directory";
                continue;
            }
            if (verdict.mVerdict == GameSession::Verdict::NotEnabled)
            {
                Log(Debug::Info) << "Extension '" << id << "' is installed but not enabled";
                continue;
            }

            // One game pack per session, chosen by game= (task 0084)
            if (verdict.mVerdict == GameSession::Verdict::RefusedGamePack)
            {
                Log(Debug::Error) << "Game pack '" << id << "' not loaded: " << verdict.mReason;
                mLoadFailures.push_back(id + ": game pack not loaded, " + verdict.mReason);
                continue;
            }

            Log(Debug::Info) << "Loading extension '" << id << "' from " << item.directory;
            extension::ExtensionLoadResult result = extension::loadExtensionLibrary(item, mHost.getHostInfo());
            if (!result.success)
            {
                Log(Debug::Error) << "Extension '" << id << "' failed at " << result.error.stage << ": "
                                  << result.error.message;
                mLoadFailures.push_back(id + ": " + result.error.message);
                continue;
            }
            loadedManifests.push_back(result.extension.manifest);
            if (!result.extension.manifest.dataPath.empty())
                loadedData[id] = item.directory / result.extension.manifest.dataPath;
            mLifecycle.addExtension(std::move(result.extension.manifest), std::move(result.extension.instance),
                std::move(result.extension.library));
            mLoaded = true;
        }

        // A game pack linked into the executable stands in for one that is not installed (stage I1b)
        if (!config.gamePackId.empty() && seen.find(config.gamePackId) == seen.end())
        {
            for (const StaticPack& pack : config.staticPacks)
            {
                if (pack.manifest.id != config.gamePackId || !pack.create)
                    continue;
                Log(Debug::Info) << "Loading game pack '" << pack.manifest.id << "' (built in)";
                std::unique_ptr<openeden::sdk::Extension> instance;
                try
                {
                    instance = pack.create();
                }
                catch (const std::exception& e)
                {
                    Log(Debug::Error) << "Game pack '" << pack.manifest.id << "' failed at create: " << e.what();
                    mLoadFailures.push_back(pack.manifest.id + ": " + e.what());
                    break;
                }
                if (!instance)
                    break;
                seen.insert(pack.manifest.id);
                mGamePackBuiltIn = true;
                loadedManifests.push_back(pack.manifest);
                mLifecycle.addExtension(pack.manifest, std::move(instance), nullptr);
                mLoaded = true;
                break;
            }
        }

        for (const std::string& id : config.enabled)
        {
            if (seen.find(id) == seen.end())
                Log(Debug::Warning) << "Extension '" << id << "' is enabled but not installed";
        }
        if (!config.gamePackId.empty() && seen.find(config.gamePackId) == seen.end())
        {
            Log(Debug::Error) << "Game pack '" << config.gamePackId << "' (game=) is not installed";
            mLoadFailures.push_back(config.gamePackId + ": the game pack chosen by game= is not installed");
        }

        // The VFS is built before extensions start, and start() is where the lifecycle resolves them too. Resolving is
        // a pure function of the manifests, so both get the same order.
        const extension::ResolutionResult order
            = extension::resolveDependencies(loadedManifests, mHost.getHostInfo().sdkVersion);
        for (const std::string& id : order.loadOrder)
        {
            const auto data = loadedData.find(id);
            std::error_code ec;
            if (data != loadedData.end() && std::filesystem::is_directory(data->second, ec)
                && std::find(order.disabledExtensions.begin(), order.disabledExtensions.end(), id)
                    == order.disabledExtensions.end())
                mDataDirs.push_back({ id, data->second });
        }
    }

    void ExtensionHost::reportDataOverrides(const VFS::Manager& gameData) const
    {
        for (const openeden::extension::DataOverride& item :
            openeden::extension::findDataOverrides(gameData, mDataDirs))
        {
            if (item.overriddenExtensionId.empty())
                Log(Debug::Info) << "Extension '" << item.extensionId << "' overrides game data file " << item.path;
            else
                Log(Debug::Info) << "Extension '" << item.extensionId << "' overrides file " << item.path
                                 << " of extension '" << item.overriddenExtensionId << "'";
        }
    }

    void ExtensionHost::setLuaManager(MWBase::LuaManager* lua)
    {
        mLuaManager = lua;
    }

    void ExtensionHost::sendPendingLuaEventsNow()
    {
        if (mLuaManager == nullptr
            || MWBase::Environment::get().getStateManager()->getState() != MWBase::StateManager::State_Running)
            return;
        for (PendingLuaEvent& event : mPendingLuaEvents)
        {
            try
            {
                mLuaManager->sendExtensionEvent(event.mName, event.mFields);
            }
            catch (const std::exception& e)
            {
                Log(Debug::Warning) << "Extension event '" << event.mName << "' dropped: " << e.what();
            }
        }
        mPendingLuaEvents.clear();
    }

    std::string ExtensionHost::takeFailureReport()
    {
        std::string report;
        const auto add = [&](const std::string& line) {
            if (!report.empty())
                report += '\n';
            report += line;
        };
        for (const std::string& line : mLoadFailures)
            add(line);
        mLoadFailures.clear();

        const auto& failures = mLifecycle.getFailures();
        for (; mReportedFailures < failures.size(); ++mReportedFailures)
        {
            const auto& failure = failures[mReportedFailures];
            add(failure.extensionId + ": " + failure.reason);
        }
        return report;
    }

    namespace
    {
        // The alpha of a fading object never goes below this: the dither of the object shader then still draws a few
        // pixels, and the object is taken out of the scene by the disable at the end, not by the alpha.
        constexpr float kMinFadeAlpha = 0.02f;
        // Task 0289: how far a gate's body is lowered when it opens (units; far below any floor of a dungeon)
        constexpr float kGateSink = 4000.f;
        constexpr std::size_t kMaxPendingAnimations = 256;
        constexpr int kMaxAnimationAge = 1800; // calls (frames) a request waits for its object to be drawn
    }

    void ExtensionHost::applyNeutralObjectChanges()
    {
        if (mNeutralWorldStore == nullptr || !MWBase::Environment::exists())
            return;
        std::vector<openeden::extension::ObjectEnableChange> changes;
        const std::size_t enableCount = mHost.worldSources().takeObjectEnableChanges(changes);
        std::vector<openeden::extension::ObjectOp> ops;
        const std::size_t opCount = mHost.worldSources().takeObjectOps(ops);
        if (enableCount == 0 && opCount == 0 && mPendingAnimations.empty())
            return;
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        MWWorld::WorldModel* const model = MWBase::Environment::get().getWorldModel();
        if (world == nullptr || model == nullptr)
            return;
        // Task 0289: a script's PlayAnimation on a placed object. The first frames of a cell may ask before the object
        // is drawn (OnCellLoad's start states), so a request whose object is not there yet waits (kMaxAnimationAge
        // calls) and is tried again. An object with no such animation ignores it. A gate that opens (the "open" event
        // of an activator) gives up its collision: the body is lowered out of the way, the drawn object stays where
        // its animation puts it. True when the request is over (played, or nothing to play it on).
        const auto tryAnimate = [&](const openeden::extension::ObjectOp& op) -> bool {
            const MWWorld::Ptr ptr = model->findLoadedNeutralObject(op.gameId, op.cell, op.placement);
            if (ptr.isEmpty())
                return false;
            MWAnim::Object* const object = world->getAnimation(ptr);
            if (object == nullptr)
                return false;
            MWRender::SkyrimSequence::Instance* const instance
                = MWRender::SkyrimSequence::findInstance(object->keepAlive);
            const bool played = instance != nullptr && instance->play(op.animation);
            Log(Debug::Info) << "NANIM " << op.placement << " '" << op.animation << "' "
                             << (played ? "played"
                                        : (instance != nullptr ? "has no such animation" : "has no animation"));
            if (!played)
                return true;
            std::string lowered = op.animation;
            for (char& c : lowered)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const auto sunk = mSunkGates.find(op.placement);
            if (lowered == "open" && sunk == mSunkGates.end()
                && ptr.get<MWWorld::NeutralBase>()->mBase->mKind == openeden::sdk::game::ObjectKind::Activator)
            {
                ESM::Position pos = ptr.getRefData().getPosition();
                mSunkGates[op.placement] = pos.pos[2];
                pos.pos[2] -= kGateSink;
                ptr.getRefData().setPosition(pos);
                world->getPhysicsSystem()->updatePosition(ptr);
                Log(Debug::Info) << "NANIM " << op.placement << " collision lowered";
            }
            else if (lowered == "close" && sunk != mSunkGates.end())
            {
                ESM::Position pos = ptr.getRefData().getPosition();
                pos.pos[2] = sunk->second;
                mSunkGates.erase(sunk);
                ptr.getRefData().setPosition(pos);
                world->getPhysicsSystem()->updatePosition(ptr);
                Log(Debug::Info) << "NANIM " << op.placement << " collision restored";
            }
            return true;
        };
        for (std::size_t i = 0; i < mPendingAnimations.size();)
        {
            auto& [pending, age] = mPendingAnimations[i];
            if (tryAnimate(pending) || ++age > kMaxAnimationAge)
                mPendingAnimations.erase(mPendingAnimations.begin() + static_cast<std::ptrdiff_t>(i));
            else
                ++i;
        }
        for (const openeden::extension::ObjectEnableChange& change : changes)
        {
            // a cell that is not loaded has nothing to change: the pack builds it with its override when it loads
            const MWWorld::Ptr ptr = model->findLoadedNeutralObject(change.gameId, change.cell, change.placement);
            if (ptr.isEmpty())
                continue;
            try
            {
                if (change.enabled)
                    world->enable(ptr);
                else
                    world->disable(ptr);
                Log(Debug::Info) << "A game pack " << (change.enabled ? "enabled" : "disabled") << " the placement "
                                 << change.placement << " of '" << change.gameId << "'";
            }
            catch (const std::exception& e)
            {
                Log(Debug::Warning) << "A game pack's enable or disable of the placement " << change.placement
                                    << " failed: " << e.what();
            }
        }
        // Task 0202: the ordered operations (creations, moves, fades). The object stays in the cell it is in. A neutral
        // actor is not moved or faded here: its position is the actor system's (the pack's mover and brain), and NWLD
        // leaves it out; its enable and disable keep working as before.
        const auto isActor = [](const MWWorld::Ptr& ptr) {
            const MWWorld::NeutralBase* base = ptr.get<MWWorld::NeutralBase>()->mBase;
            return base != nullptr && base->mKind == openeden::sdk::game::ObjectKind::Actor;
        };
        const auto setAlpha = [&](const MWWorld::Ptr& ptr, float alpha) {
            if (MWAnim::Object* object = world->getAnimation(ptr))
                MWRender::setTransparency(*object, alpha);
        };
        for (const openeden::extension::ObjectOp& op : ops)
        {
            try
            {
                using Kind = openeden::extension::ObjectOp::Kind;
                if (op.kind == Kind::Place)
                {
                    const openeden::sdk::game::WorldObject& object = op.object;
                    if (object.baseEditorId.size() > MWWorld::kNeutralSaveMaxString
                        || object.modelPath.size() > MWWorld::kNeutralSaveMaxString)
                    {
                        Log(Debug::Warning) << "A game pack's new object " << object.id
                                            << " has a name too long to be saved: not placed";
                        continue;
                    }
                    MWWorld::CellStore* const cell
                        = model->findLoadedNeutralCell(op.gameId, op.cell, object.transform.position);
                    if (cell == nullptr)
                    {
                        Log(Debug::Warning) << "A game pack's new object " << object.id << " names the cell " << op.cell
                                            << " that is not loaded: not placed";
                        continue;
                    }
                    std::string error;
                    MWWorld::LiveCellRef<MWWorld::NeutralBase>* live
                        = model->addNeutralCreated(*cell, object, true, error);
                    if (live == nullptr)
                    {
                        Log(Debug::Warning) << "A game pack's new object " << object.id << " was not placed: " << error;
                        continue;
                    }
                    const MWWorld::Ptr ptr(live, cell);
                    world->enable(ptr);
                    const ESM::Position& at = ptr.getRefData().getPosition();
                    Log(Debug::Info) << "A game pack placed '" << object.baseEditorId << "' as " << object.id
                                     << " in the cell " << cell->getCell()->getDescription() << " at " << at.pos[0]
                                     << ", " << at.pos[1] << ", " << at.pos[2];
                    continue;
                }
                if (op.kind == Kind::Move && op.move.hasCell && !op.move.toOriginal)
                {
                    // Task 0286: a move INTO another cell (loaded or not): the placement keeps its identity
                    const openeden::sdk::game::Vec3d* from = op.move.hasFrom ? &op.move.from : nullptr;
                    MWWorld::Ptr mover
                        = model->findNeutralObjectForMove(*mNeutralWorldStore, op.gameId, op.cell, op.placement, from);
                    if (mover.isEmpty())
                    {
                        Log(Debug::Warning) << "A game pack's move of the placement " << op.placement
                                            << " into another cell: the placement was not found";
                        continue;
                    }
                    std::string problem;
                    MWWorld::CellStore* const destination = model->resolveNeutralDestination(
                        *mNeutralWorldStore, op.gameId, op.move.cell, op.move.position, mover.getCell(), problem);
                    if (destination == nullptr)
                    {
                        Log(Debug::Warning) << "A game pack's move of the placement " << op.placement
                                            << " into another cell: " << problem;
                        continue;
                    }
                    const MWWorld::CellStore* const origin = mover.getCell()->originOf(mover.getBase());
                    const std::string before(mover.getCell()->getCell()->getDescription());
                    const vsg::vec3 where(static_cast<float>(op.move.position.x),
                        static_cast<float>(op.move.position.y), static_cast<float>(op.move.position.z));
                    MWWorld::Ptr moved = world->moveObject(mover, destination, where, true, true);
                    if (op.move.hasRotation)
                    {
                        const std::array<float, 3> angles = MWWorld::neutralRotationAngles(op.move.rotation);
                        world->rotateObject(
                            moved, vsg::vec3(angles[0], angles[1], angles[2]), MWBase::RotationFlag_none);
                    }
                    const bool kept = model->noteNeutralRelocation(
                        op.gameId, op.placement, *origin, *destination, moved.getRefData().getPosition());
                    Log(Debug::Info) << "A game pack moved the placement " << op.placement << " from " << before
                                     << " into " << destination->getCell()->getDescription() << " at "
                                     << op.move.position.x << ", " << op.move.position.y << ", " << op.move.position.z
                                     << (kept ? "" : " (not saved)");
                    continue;
                }
                if (op.kind == Kind::Animate)
                {
                    if (!tryAnimate(op) && mPendingAnimations.size() < kMaxPendingAnimations)
                        mPendingAnimations.emplace_back(op, 0);
                    continue;
                }
                const MWWorld::Ptr ptr = model->findLoadedNeutralObject(op.gameId, op.cell, op.placement);
                if (ptr.isEmpty())
                {
                    Log(Debug::Verbose) << "A game pack's change of the placement " << op.placement << " of '"
                                        << op.gameId << "' reaches no loaded cell";
                    continue;
                }
                if (op.kind == Kind::Move && isActor(ptr))
                {
                    Log(Debug::Info) << "A game pack's move of the actor " << op.placement
                                     << " is not done: actors are placed by the actor system";
                    continue;
                }
                if (op.kind == Kind::Move)
                {
                    ESM::Position target = ptr.getRefData().getPosition();
                    bool turn = false;
                    if (op.move.toOriginal)
                    {
                        const openeden::sdk::game::WorldObject* original = ptr.getCell()->neutralObject(op.placement);
                        ESM::CellRef ref;
                        std::string error;
                        if (original == nullptr || !MWWorld::makeNeutralCellRef(op.gameId, *original, ref, error))
                            continue;
                        target = ref.mPos;
                        turn = true;
                    }
                    else
                    {
                        if (op.move.hasPosition)
                        {
                            target.pos[0] = static_cast<float>(op.move.position.x);
                            target.pos[1] = static_cast<float>(op.move.position.y);
                            target.pos[2] = static_cast<float>(op.move.position.z);
                        }
                        if (op.move.hasRotation)
                        {
                            const std::array<float, 3> angles = MWWorld::neutralRotationAngles(op.move.rotation);
                            for (std::size_t i = 0; i < 3; ++i)
                                target.rot[i] = angles[i];
                            turn = true;
                        }
                    }
                    if (!isActor(ptr))
                        world->getPhysicsSystem()->noteMovedByPack(ptr); // task 0274
                    if (op.move.hasPosition || op.move.toOriginal)
                        world->moveObject(ptr, ptr.getCell(), vsg::vec3(target.pos[0], target.pos[1], target.pos[2]));
                    if (turn)
                        world->rotateObject(
                            ptr, vsg::vec3(target.rot[0], target.rot[1], target.rot[2]), MWBase::RotationFlag_none);
                    // Task 0274: a cart is moved every frame; log the first move of a placement and then one in 240
                    const std::uint32_t seen = mMoveLogCount[op.placement]++;
                    Log(seen % 240 == 0 ? Debug::Info : Debug::Verbose)
                        << "A game pack moved the placement " << op.placement << " to " << target.pos[0] << ", "
                        << target.pos[1] << ", " << target.pos[2];
                }
                else
                {
                    const auto placement = static_cast<std::uint32_t>(op.placement);
                    const bool isEnabled = ptr.getRefData().isEnabled();
                    if (op.fadeSeconds > 0.f && isEnabled != op.enabled && !isActor(ptr)
                        && mFades.start(placement, op.enabled, op.fadeSeconds))
                    {
                        mFadeGames[placement] = op.gameId;
                        if (op.enabled)
                        {
                            world->enable(ptr);
                            setAlpha(ptr, kMinFadeAlpha);
                        }
                        Log(Debug::Info) << "A game pack started to fade the placement " << op.placement
                                         << (op.enabled ? " in" : " out") << " over " << op.fadeSeconds << " s";
                    }
                    else
                    {
                        if (mFades.cancel(placement))
                        {
                            mFadeGames.erase(placement);
                            setAlpha(ptr, 1.f);
                        }
                        if (op.enabled)
                            world->enable(ptr);
                        else
                            world->disable(ptr);
                        Log(Debug::Info) << "A game pack " << (op.enabled ? "enabled" : "disabled") << " the placement "
                                         << op.placement << " of '" << op.gameId << "'";
                    }
                }
            }
            catch (const std::exception& e)
            {
                Log(Debug::Warning) << "A game pack's change of the placement " << op.placement
                                    << " failed: " << e.what();
            }
        }
    }

    void ExtensionHost::advanceNeutralFades(float dt)
    {
        if (mFades.size() == 0 || !MWBase::Environment::exists())
            return;
        MWBase::World* const world = MWBase::Environment::get().getWorld();
        MWWorld::WorldModel* const model = MWBase::Environment::get().getWorldModel();
        if (world == nullptr || model == nullptr)
            return;
        mFadeUpdates.clear();
        mFades.advance(dt, mFadeUpdates);
        for (const MWWorld::NeutralFades::Update& update : mFadeUpdates)
        {
            const auto game = mFadeGames.find(update.mPlacement);
            const MWWorld::Ptr ptr = game == mFadeGames.end()
                ? MWWorld::Ptr()
                : model->findLoadedNeutralObject(game->second, openeden::sdk::game::kNoWorldId, update.mPlacement);
            if (!ptr.isEmpty())
            {
                try
                {
                    if (MWAnim::Object* object = world->getAnimation(ptr))
                    {
                        const float alpha = update.mFinished ? 1.f : std::max(update.mAlpha, kMinFadeAlpha);
                        MWRender::setTransparency(*object, alpha);
                    }
                    if (update.mFinished && !update.mFadeIn)
                        world->disable(ptr);
                }
                catch (const std::exception& e)
                {
                    Log(Debug::Warning) << "A fade of the placement " << update.mPlacement << " failed: " << e.what();
                }
            }
            if (update.mFinished)
            {
                mFadeGames.erase(update.mPlacement);
                Log(Debug::Info) << "The fade of the placement " << update.mPlacement << " ended "
                                 << (update.mFadeIn ? "visible" : "hidden");
            }
        }
    }

    void ExtensionHost::resetNeutralObjects(std::uint32_t nextCreatedIndex)
    {
        mHost.worldSources().clearObjectOps();
        mHost.worldSources().setNextCreatedIndex(nextCreatedIndex == 0 ? 1 : nextCreatedIndex);
        mFades.clear();
        mFadeGames.clear();
        mPendingAnimations.clear(); // task 0289
        mSunkGates.clear();
    }

    std::string ExtensionHost::savingRefusal() const
    {
        if (!mLifecycle.getSessionError().empty())
            return mLifecycle.getSessionError();
        // Task 0177: with [Game] neutral saves the engine saves the neutral world itself (the changes against the pack)
        if (mHost.worldSources().sourceCount() > 0 && !mNeutralSaves)
            return "Saving is refused: the game pack's world has no save support yet";
        return {};
    }

    bool ExtensionHost::collectGamePackSave(std::vector<std::byte>& bytes, std::string& error)
    {
        bytes.clear();
        error.clear();
        // Only a game pack has chunks (decision 0005 still holds for every other kind)
        if (!mLoaded || mLifecycle.getGamePackId().empty())
            return true;
        const openeden::extension::ChunkCollectResult collected = mHost.saveChunks().collect();
        if (!collected.ok)
        {
            error = collected.error;
            return false;
        }
        if (!collected.chunks.empty())
            bytes = openeden::extension::encodeChunks(collected.chunks);
        return true;
    }

    bool ExtensionHost::restoreGamePackSave(std::span<const std::byte> bytes, std::string& error)
    {
        error.clear();
        if (!mLoaded || mLifecycle.getGamePackId().empty())
            return true;
        // A save with no chunks restores none: what the store kept of an earlier game goes
        std::vector<openeden::extension::SavedChunk> chunks;
        if (!bytes.empty() && !openeden::extension::decodeChunks(bytes, chunks, error))
            return false;
        const openeden::extension::ChunkRestoreResult restored = mHost.saveChunks().restore(chunks);
        if (!restored.ok)
            error = restored.error;
        return restored.ok;
    }

    std::string ExtensionHost::takeSessionFault()
    {
        if (mSessionFaultTaken || mLifecycle.getSessionError().empty())
            return {};
        mSessionFaultTaken = true;
        return mLifecycle.getSessionError();
    }

    void ExtensionHost::attachWorld(MWPhysics::PhysicsSystem& physics)
    {
        // A game pack may have been started first, with the world already attached (startGamePack)
        if (!mLoaded || mWorld)
            return;
        attachWorldNow(physics);
    }

    void ExtensionHost::attachWorldNow(MWPhysics::PhysicsSystem& physics)
    {
        mPhysics = &physics;
        mWorld = std::make_unique<ExtensionWorld>(mHost, &physics);
        mHost.attachPhysicsWorld(physics.getJoltWorld(), Constants::UnitsPerMeter);
        mHost.entityManager().setWorld(mWorld.get());

        // Names for query masks, so that extensions never see the layers' bit numbers (joltlayers.hpp)
        openeden::extension::PhysicsServiceImpl& queries = *mHost.physicsService();
        queries.setEntityBodies(mWorld.get());
        queries.publishQueryMask("world", MWPhysics::Layers::WORLD);
        queries.publishQueryMask("door", MWPhysics::Layers::DOOR);
        queries.publishQueryMask("actor", MWPhysics::Layers::ACTOR);
        queries.publishQueryMask("heightmap", MWPhysics::Layers::HEIGHTMAP);
        queries.publishQueryMask("projectile", MWPhysics::Layers::PROJECTILE);
        queries.publishQueryMask("water", MWPhysics::Layers::WATER);
        queries.publishQueryMask("camera_only", MWPhysics::Layers::CAMERA_ONLY);
        queries.publishQueryMask("visual_only", MWPhysics::Layers::VISUAL_ONLY);
        queries.publishQueryMask("dynamic_world", MWPhysics::Layers::DYNAMIC_WORLD);
        queries.publishQueryMask("debris", MWPhysics::Layers::DEBRIS);
        queries.publishQueryMask("sensor", MWPhysics::Layers::SENSOR);

        physics.setContactObserver(mWorld.get());
    }

    void ExtensionHost::deliverWorldEvents()
    {
        if (mWorld && mRunning)
            mWorld->deliver();
    }

    void ExtensionHost::objectAddedToScene(const MWWorld::Ptr& ptr)
    {
        if (mWorld)
            mWorld->objectAdded(ptr);
    }

    void ExtensionHost::objectRemovedFromScene(const MWWorld::Ptr& ptr)
    {
        if (mWorld)
            mWorld->objectRemoved(ptr);
    }

    void ExtensionHost::cellLoaded(std::string_view name)
    {
        if (mWorld)
            mWorld->cellLoaded(name);
    }

    void ExtensionHost::cellUnloaded(std::string_view name)
    {
        if (mWorld)
            mWorld->cellUnloaded(name);
    }

    void ExtensionHost::cellChanged(std::string_view name)
    {
        if (mWorld)
            mWorld->cellChanged(name);
    }

    void ExtensionHost::actorDied(const MWWorld::Ptr& actor)
    {
        if (mWorld)
            mWorld->actorDied(actor);
    }

    void ExtensionHost::actorRevived(const MWWorld::Ptr& actor)
    {
        if (mWorld)
            mWorld->actorRevived(actor);
    }

    void ExtensionHost::actorHit(
        const MWWorld::Ptr& attacker, const MWWorld::Ptr& target, float damage, bool successful)
    {
        if (mWorld)
            mWorld->actorHit(attacker, target, damage, successful);
    }

    void ExtensionHost::gameLoaded()
    {
        if (mWorld)
            mWorld->gameLoaded(MWBase::Environment::get().getWorld()->getPlayerPtr());
    }

    void ExtensionHost::playerRebuilt(const MWWorld::Ptr& player)
    {
        if (mWorld)
            mWorld->playerRebuilt(player);
    }

    void ExtensionHost::gameSaved()
    {
        if (mWorld)
            mWorld->gameSaved();
    }

    void ExtensionHost::setSessionContent(
        const std::vector<std::string>& contentFiles, const Files::Collections& collections)
    {
        // Off means unchanged: with [Game] neutral world off nothing reads the list, so no file is opened.
        if (mNeutralWorldStore == nullptr)
            return;
        openeden::extension::SessionContentCollection collected
            = GameSession::collectContent(contentFiles, collections);
        for (const std::string& name : collected.missing)
            Log(Debug::Warning) << "Content file " << name
                                << " is not in any data folder; the game pack is not given it";
        for (const std::string& problem : collected.unreadable)
            Log(Debug::Warning) << "Content file not given to the game pack: " << problem;
        Log(Debug::Verbose) << "Session content for the game pack: " << collected.entries.size()
                            << " plugin headers read";
        mHost.worldSources().setSessionContent(std::move(collected.entries));
        mHost.worldSources().setContentFilter([this](const openeden::sdk::ContentHeader& header) {
            return mHost.content().findLoader(header) != nullptr;
        });
    }

    ExtensionHost::~ExtensionHost()
    {
        stop();
    }

    ExtensionHost::GamePackStartStep ExtensionHost::planGamePackStart(const GamePackStartState& state) noexcept
    {
        if (!state.mLoaded || !state.mHasGamePack)
            return GamePackStartStep::Nothing;
        // The first phase ran earlier (task 0113): only the world may still be missing
        if (state.mGamePackStarted)
            return state.mPhysicsGiven && !state.mWorldAttached ? GamePackStartStep::AttachWorldOnly
                                                                : GamePackStartStep::Nothing;
        if (state.mRunning)
            return GamePackStartStep::Nothing;
        return GamePackStartStep::Start;
    }

    bool ExtensionHost::startGamePackEarly()
    {
        // Off means unchanged: without the neutral world the Game starts the pack, as it always did
        if (mNeutralWorldStore == nullptr)
            return false;
        return startGamePack(nullptr);
    }

    bool ExtensionHost::startGamePack(MWPhysics::PhysicsSystem* physics)
    {
        // No game pack: nothing at all happens here, and start() is the single start it always was
        const GamePackStartStep step = planGamePackStart(
            { mLoaded, mLifecycle.hasGamePack(), mRunning, mGamePackStarted, physics != nullptr, mWorld != nullptr });
        if (step == GamePackStartStep::AttachWorldOnly)
        {
            // The pack started earlier, before the World existed (startGamePackEarly); it gets the world now
            attachWorldNow(*physics);
            return false;
        }
        if (step != GamePackStartStep::Start)
            return false;

        // The log bridge and the world must exist first, as they do for the single start
        beginRunning();
        mGamePackStarted = true;
        if (physics != nullptr && !mWorld)
            attachWorldNow(*physics);
        if (!mLifecycle.initializeGamePack())
            return false;
        Log(Debug::Info) << "Game pack '" << mLifecycle.getGamePackId() << "' started before the game's managers";
        installPackRules();
        return true;
    }

    void ExtensionHost::installPackRules()
    {
        // A pack that failed to start installs nothing: its objects may be half set up
        if (!mLifecycle.getSessionError().empty())
            return;
        if (openeden::sdk::game::GameRules* rules = mLifecycle.serviceLocator().find<openeden::sdk::game::GameRules>())
        {
            MWWorld::installGameRules(*rules);
            // The core owns what the pack made. A pack from a library must not leave its objects behind when the
            // library unloads; a built-in pack's code stays for the whole run.
            mRulesFromPack = !mGamePackBuiltIn;
            Log(Debug::Info) << "Game rules of '" << rules->gameId() << "' installed";
        }
    }

    void ExtensionHost::start()
    {
        if (!mLoaded || mStarted)
            return;
        mStarted = true;
        beginRunning();
        mLifecycle.initialize();
        finishStart();
    }

    void ExtensionHost::beginRunning()
    {
        if (mRunning)
            return;

        mLogBridge = std::make_shared<LogBridge>();
        mLogBridge->mService = &mHost.loggingService();
        mHost.loggingService().addSink(std::make_shared<EngineLogSink>());
        Debug::setExtraLogListener([bridge = mLogBridge](Debug::Level level, std::string_view,
                                       std::string_view message) { bridge->forward(level, message); });

        // The name scheme is in task 0016. Extension code never runs in Lua: the payload is copied here.
        mHost.eventBus().setForwardSink(
            [this](const openeden::extension::ForwardedEventRecord& record, const void* data, std::size_t size) {
                std::vector<openeden::extension::DecodedField> decoded;
                std::string error;
                if (!openeden::extension::decodeForwardedEvent(record, data, size, decoded, error))
                {
                    Log(Debug::Warning) << "Extension '" << record.extensionId << "' event '" << record.name
                                        << "' dropped: " << error;
                    return;
                }
                std::string name = "openeden_" + record.extensionId + "_" + record.name;
                std::vector<MWBase::LuaManager::ExtensionEventField> fields;
                fields.reserve(decoded.size());
                for (openeden::extension::DecodedField& field : decoded)
                    fields.push_back({ std::move(field.name), std::move(field.value) });
                // Through the queue, so that an event never overtakes one still waiting
                if (mPendingLuaEvents.size() >= kMaxPendingLuaEvents)
                {
                    if (!mPendingLuaEventsOverflowed)
                        Log(Debug::Warning) << "Extension '" << record.extensionId << "' event '" << record.name
                                            << "' dropped: too many events waiting for a game to start";
                    mPendingLuaEventsOverflowed = true;
                    return;
                }
                mPendingLuaEvents.push_back({ std::move(name), std::move(fields) });
            });

        mLifecycle.setBeforeUnload([this, bridge = mLogBridge] {
            // Stops physics threads queueing before anything they could reach goes
            if (mPhysics != nullptr)
                mPhysics->setContactObserver(nullptr);
            // Rules made by a pack in a library must not outlive it: the core owns them, but their code is the
            // library's
            if (mRulesFromPack)
            {
                MWWorld::installCraftingRules(nullptr);
                mRulesFromPack = false;
            }
            mHost.eventBus().setForwardSink(nullptr);
            mHost.vfsService().setEngineVfs(nullptr);
            const std::lock_guard lock(bridge->mMutex);
            bridge->mService = nullptr;
        });

        // The debug draw display and the profiler overlay (task 0017 stage 5), both off by default. Their storage is
        // made here, once; with both off no hook is installed and the frame is exactly as before.
        mDebugDrawShown = Settings::game().mExtensionDebugDraw;
        mProfilerShown = Settings::game().mExtensionProfiler;
        if (mDebugDrawShown)
            mDebugFrame = std::make_unique<openeden::extension::DebugDrawFrame>();
        if (mProfilerShown)
        {
            mProfilerSnapshot = std::make_unique<openeden::extension::ProfilerSnapshot>();
            mLifecycle.setPhaseTiming(true);
        }
        if (mDebugDrawShown || mProfilerShown)
            mLifecycle.setFrameEndHook(&ExtensionHost::frameEndHook, this);

        mRunning = true;
        Misc::resetGameConventions(); // a session without a pack plays with the defaults
    }

    // Main thread, inside runPhase(Phase::Ui): after the extensions' Ui callbacks and before the manager resets debug
    // draw and the profiler. The renderer draws mDebugFrame later in the same frame; the debug window formats
    // mProfilerSnapshot when it updates.
    void ExtensionHost::frameEndHook(void* host, float)
    {
        static_cast<ExtensionHost*>(host)->collectFrameEnd();
    }

    void ExtensionHost::collectFrameEnd()
    {
        if (mDebugDrawShown)
        {
            mDebugFrame->collect(mHost.debugDrawService());
            if (mDebugFrame->dropped().total() > 0 && !mReportedDebugOverflow)
            {
                mReportedDebugOverflow = true;
                const auto& dropped = mDebugFrame->dropped();
                Log(Debug::Warning) << "Extension debug draw over its caps; dropped this frame: " << dropped.points
                                    << " points, " << dropped.lines << " lines, " << dropped.boxes << " boxes, "
                                    << dropped.spheres << " spheres, " << dropped.labels << " labels (reported once)";
            }
        }
        if (mProfilerShown)
            mHost.profilerService().snapshot(*mProfilerSnapshot);
    }

    std::string ExtensionHost::profilerReport()
    {
        if (!mProfilerShown)
            return {};
        // 16 KiB holds a full snapshot (ProfilerSnapshot::MaxRows rows); the window asks a few times a second
        std::string text(16384, '\0');
        text.resize(openeden::extension::formatProfilerReport(*mProfilerSnapshot, text, true));
        return text;
    }

    void ExtensionHost::finishStart()
    {
        // The pack's data conventions go to the generic engine (task 0085, move 1). With no pack, or one that provides
        // the contract below version 1.1, the engine keeps its defaults, which are Morrowind's.
        // A pack that failed to start (session error) installs nothing: its contract may be half set up.
        if (const openeden::contracts::GameContract* game = mLifecycle.getSessionError().empty()
                ? mLifecycle.serviceLocator().find<openeden::contracts::GameContract>()
                : nullptr)
        {
            Misc::setGameConventions(openeden::extension::gameConventionsFrom(*game));
            Log(Debug::Info) << "Game conventions of '" << game->getGameId() << "' installed";
        }

        for (const std::string& id : mLifecycle.getLoadOrder())
        {
            if (mLifecycle.isExtensionActive(id))
                Log(Debug::Info) << "Extension '" << id << "' started";
        }
        for (const std::string& id : mLifecycle.getDisabledExtensions())
            Log(Debug::Error) << "Extension '" << id << "' is disabled";
    }

    void ExtensionHost::stop()
    {
        if (!mLoaded)
            return;
        mLoaded = false;
        mRunning = false;

        Log(Debug::Info) << "Stopping extensions";
        mLifecycle.shutdown();
        // Nothing of this session is drawn or shown after it ends (task 0017 stage 5): the renderer asks
        // debugDrawFrame() each frame and gets null, and no hook points at this object any more
        mLifecycle.setFrameEndHook(nullptr, nullptr);
        mDebugDrawShown = false;
        mProfilerShown = false;
        // The conventions are not reset here: workers may still be reading them while the session ends, the values are
        // copies (nothing refers to the unloaded pack), and the next session sets them again at start().

        if (mWorld)
        {
            mHost.entityManager().setWorld(nullptr);
            mHost.detachPhysicsWorld();
            mWorld.reset();
            mPhysics = nullptr;
        }
    }
}
